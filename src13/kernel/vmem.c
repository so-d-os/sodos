/*
 * vmem.c - Memoria virtual de verdade para os programas do Windows (W4).
 *
 * O SODOS roda em identidade: o PML4[0] cobre os primeiros 512 GB com paginas
 * de 2 MB/1 GB e todo endereco e fisico. Programas como o V8 (Chromium,
 * Electron) reservam 4 GB, 64 GB ou mais de ENDERECOS e so usam uma parte;
 * reservar isso em RAM e impossivel.
 *
 * Aqui fica uma regiao a partir de 1 TB (PML4[2] em diante), fora da
 * identidade, com tabelas de paginas de 4 KB montadas sob demanda:
 *
 *   reserva   so separa o intervalo de enderecos (nenhuma pagina)
 *   commit    mapeia quadros fisicos zerados (de 2 MB em 2 MB do heap alto)
 *   protect   liga/desliga presente e escrita; a pagina continua do dono
 *   decommit  devolve os quadros; release devolve a reserva inteira
 *
 * O CR3 e um so (todas as CPUs e tarefas): as reservas de processos
 * diferentes ficam em intervalos diferentes e o dono (pid) e guardado para
 * soltar tudo quando o processo termina. Sem nenhuma reserva viva, quadros e
 * tabelas voltam ao heap e as entradas do PML4 sao apagadas: com o WINE
 * desligado o custo e zero.
 *
 * Bit 9 da PTE (livre para o SO) = "commitada": a pagina tem quadro mesmo
 * quando nao esta presente (PAGE_NOACCESS / PAGE_GUARD).
 */
#include <stdint.h>
#include "vmem.h"
#include "vspace.h"
#include "mm.h"
#include "kthread.h"
#include "serial.h"

#define VM_BASE 0x0000010000000000ull /* 1 TB */
#define VM_END 0x00007F0000000000ull
#define PG 0x1000ull
#define PA_MASK 0x000FFFFFFFFFF000ull
#define PTE_P 0x1ull
#define PTE_W 0x2ull
#define PTE_C 0x200ull /* commitada (software) */
#define PTE_ALIAS 0x400ull /* quadro de outro dono (vmem_alias): nao volta para a lista */
#define CHUNK (2ull << 20)

/* ---------- reservas ----------
 * Tabela unica (todos os processos), ORDENADA por base e sem buracos: achar
 * a reserva de um endereco e busca binaria, e o primeiro buraco livre sai
 * numa passada. Comeca com RES_MIN entradas e dobra ate RES_MAX.
 * 05/12/26: eram 4096 fixas e com busca n^2; 4 Claude Code (~1000 reservas
 * cada) encheram a tabela, o NetworkService do Claude nao conseguiu os 16 GB
 * de enderecos do PartitionAlloc e o Claude caiu (sem nenhum log).
 * Windows nao tem limite de quantidade; o Linux tem vm.max_map_count 65530
 * por processo. RES_PID limita um processo so, para um vazamento nao
 * derrubar os outros. */
struct vres {
  uint64_t base, size;
  uint32_t pid;
  uint32_t pad;
};
#define RES_MIN 4096
#define RES_MAX 65536 /* 1,5 MB de tabela */
#define RES_PID 16384
static struct vres* res;      /* tabela (umalloc), so existe com reservas vivas */
static int nres, res_cap;

/* ---------- quadros e tabelas ---------- */
struct chunk {
  void* raw;
  int high;
};
/* A tabela de blocos cresce (dobra) quando enche: nao ha teto fixo de quadros.
 * Quem limita e a RAM: acima de CHK_FREE blocos altos o grow(0) confere a
 * memoria livre acima de 4 GB e para quando sobraria menos que a reserva
 * (1/16 dela, minimo 1 GB), para o resto do sistema continuar abrindo. */
#define CHK_MIN 8192  /* tabela inicial: 16 GB de quadros */
#define CHK_FREE 4096 /* ate 8 GB de quadros nem olha a memoria livre */
#define CHK_STEP 64   /* depois, confere de 128 em 128 MB */
static struct chunk* chunks;
static int nchunks, chunk_cap, nhigh;
static uint64_t hm_left;  /* livre acima de 4 GB na ultima conferencia */
static int hm_left_n;     /* blocos altos ate conferir de novo */
static uint64_t hm_keep;  /* a reserva, calculada na conferencia */
static unsigned grow_logs;
static uint64_t free_frames;  /* lista: o 1o uint64 do quadro aponta o proximo */
static uint64_t free_tables;  /* idem, quadros abaixo de 4 GB (tabelas) */
static uint64_t frames_used, tables_used;

/* Memoria do kernel (dono 0): o umalloc comum fica no nome do processo atual
 * e o exec_release a soltaria (ufree_owner) antes do vmem_release_pid. */
static void* kmem(uint32_t n) { return umalloc_owned(n, 0); }

static void zero_page(uint64_t pa) {
  uint64_t* p = (uint64_t*)(uintptr_t)pa;
  int i;
  for (i = 0; i < 512; i++) p[i] = 0;
}

/* Por que o commit vai falhar: as 5 primeiras vezes e depois de 1000 em 1000
 * (o Chromium cai e reabre em laco). Devolve 0 para o grow(). */
static int grow_log(const char* why, int low) {
  uint64_t hf = 0;
  uint32_t uf = 0;
  grow_logs++;
  if (grow_logs > 5 && grow_logs % 1000) return 0;
  if (hm_ready()) hm_stats(0, 0, &hf, 0);
  um_stats(0, 0, &uf, 0);
  serial_puts("[vmem] ");
  serial_puts(why);
  serial_puts(low ? " (tabelas)" : " (quadros)");
  serial_puts(": blocos=");
  serial_hex32((uint32_t)nchunks);
  serial_puts(" altos=");
  serial_hex32((uint32_t)nhigh);
  serial_puts(" quadros em uso=");
  serial_hex32((uint32_t)(frames_used >> 32));
  serial_hex32((uint32_t)frames_used);
  serial_puts(" livre alto MB=");
  serial_hex32((uint32_t)(hf >> 20));
  serial_puts(" livre baixo MB=");
  serial_hex32(uf >> 20);
  serial_puts(" vezes=");
  serial_hex32(grow_logs);
  serial_puts("\n");
  return 0;
}

/* um bloco de 2 MB vira 512 quadros na lista escolhida */
static int grow(int low) {
  void* raw = 0;
  int high = 0;
  uint64_t a, i;
  if (!chunks) {
    chunks = (struct chunk*)kmem(sizeof(struct chunk) * CHK_MIN);
    if (!chunks) return grow_log("sem memoria para a tabela de blocos", low);
    chunk_cap = CHK_MIN;
  }
  if (!chunk_cap) { /* troca a quente: a tabela do kernel anterior tinha CHK_MIN */
    int k;
    chunk_cap = CHK_MIN;
    for (nhigh = 0, k = 0; k < nchunks; k++) nhigh += chunks[k].high != 0;
  }
  if (nchunks >= chunk_cap) {
    struct chunk* n = (struct chunk*)kmem(sizeof(struct chunk) * (uint32_t)chunk_cap * 2);
    int k;
    if (!n) return grow_log("sem memoria para crescer a tabela de blocos", low);
    for (k = 0; k < nchunks; k++) n[k] = chunks[k];
    ufree(chunks);
    chunks = n;
    chunk_cap *= 2;
  }
  if (!low) {
    if (nhigh >= CHK_FREE && hm_ready()) {
      uint64_t total = 0;
      if (hm_left_n <= 0) {
        hm_stats(&total, 0, &hm_left, 0);
        hm_left_n = CHK_STEP;
        hm_keep = total / 16;
        if (hm_keep < (1ull << 30)) hm_keep = 1ull << 30;
      }
      if (hm_left < hm_keep + CHUNK + PG) {
        hm_left_n = 0; /* confere de novo na proxima: alguem pode ter soltado */
        return grow_log("reserva de memoria do sistema atingida", low);
      }
      hm_left -= CHUNK + PG;
      hm_left_n--;
    }
    raw = hmalloc(CHUNK + PG);
    high = raw != 0;
  }
  if (!raw) raw = kmem((uint32_t)(low ? (256u << 10) + PG : CHUNK + PG));
  if (!raw) return grow_log("sem memoria para mais um bloco", low);
  chunks[nchunks].raw = raw;
  chunks[nchunks].high = high;
  nchunks++;
  nhigh += high;
  a = ((uint64_t)(uintptr_t)raw + PG - 1) & ~(PG - 1);
  for (i = 0; i < (low ? (256u << 10) : CHUNK) / PG; i++) {
    uint64_t f = a + i * PG;
    uint64_t* list = low ? &free_tables : &free_frames;
    *(uint64_t*)(uintptr_t)f = *list;
    *list = f;
  }
  return 1;
}
static uint64_t frame_get(void) {
  uint64_t f;
  if (!free_frames && !grow(0)) return 0;
  f = free_frames;
  free_frames = *(uint64_t*)(uintptr_t)f;
  zero_page(f);
  frames_used++;
  return f;
}
static void frame_put(uint64_t f) {
  *(uint64_t*)(uintptr_t)f = free_frames;
  free_frames = f;
  frames_used--;
}
/* tabelas ficam abaixo de 4 GB (o despejo de falhas do isr.c so le ali) */
static uint64_t table_get(void) {
  uint64_t f;
  if (!free_tables && !grow(1)) return 0;
  f = free_tables;
  free_tables = *(uint64_t*)(uintptr_t)f;
  zero_page(f);
  tables_used++;
  return f;
}

/* TLB desta CPU (recarrega o CR3) e das outras (IPI) */
static void tlb_flush(void) {
  uint64_t cr3;
  __asm__ volatile("mov %%cr3, %0; mov %0, %%cr3" : "=r"(cr3) : : "memory");
  kt_tlb_shootdown();
}

/* a tabela global, nao o CR3 da CPU: uma thread de EXE de base fixa roda com
 * o PML4 do espaco dela, que so espelha o global (vspace.c) */
static uint64_t* pml4(void) { return (uint64_t*)(uintptr_t)VS_KERNEL_PML4; }
/* PTE de va; create = monta as tabelas que faltarem */
static uint64_t* pte_of(uint64_t va, int create) {
  uint64_t* t = pml4();
  int sh;
  for (sh = 39; sh > 12; sh -= 9) {
    uint64_t* e = &t[(va >> sh) & 511];
    if (!(*e & PTE_P)) {
      uint64_t n;
      if (!create) return 0;
      n = table_get();
      if (!n) return 0;
      *e = n | PTE_P | PTE_W;
      if (sh == 39) vs_global_changed();   /* entrada nova no PML4: os espacos copiam */
    }
    t = (uint64_t*)(uintptr_t)(*e & PA_MASK);
  }
  return &t[(va >> 12) & 511];
}

/* 0 se va esta na regiao do vmem e a pagina nao esta presente (kthread.c:
 * nao trocar para uma thread com a pilha salva desmapeada). */
int vmem_present(uint64_t va) {
  uint64_t* e;
  if (va < VM_BASE || va >= VM_END) return 1;
  e = pte_of(va, 0);
  return e && (*e & PTE_P);
}

/* Diagnostico: [va,end) vai perder o mapeamento e tem a pilha de uma thread
 * viva (a do #DF no ctx_switch, 2026-11-27: pilha do Windows de uma thread
 * do Chrome desmapeada com ela na fila). Diz quem e quem pediu. */
static void stack_check(const char* op, uint64_t va, uint64_t end) {
  uint32_t pid = 0;
  int tid = kt_rsp_in(va, end, &pid);
  if (!tid) return;
  serial_puts("[vmem] ");
  serial_puts(op);
  serial_puts(" na pilha de thread viva: va=");
  serial_hex32((uint32_t)(va >> 32));
  serial_hex32((uint32_t)va);
  serial_puts(" fim=");
  serial_hex32((uint32_t)(end >> 32));
  serial_hex32((uint32_t)end);
  serial_puts(" tid=");
  serial_hex32((uint32_t)tid);
  serial_puts(" pid=");
  serial_hex32(pid);
  serial_puts(" quem pid=");
  serial_hex32(um_owner());
  serial_puts(" tid=");
  serial_hex32((uint32_t)kt_thread_self());
  serial_puts("\n");
}

/* tudo solto: devolve quadros, tabelas e as entradas do PML4 */
static void drop_all(void) {
  uint64_t* t = pml4();
  int i;
  for (i = (int)(VM_BASE >> 39); i <= (int)((VM_END - 1) >> 39); i++) t[i] = 0;
  tlb_flush();
  for (i = 0; i < nchunks; i++) {
    if (chunks[i].high) hfree(chunks[i].raw);
    else ufree(chunks[i].raw);
  }
  nchunks = chunk_cap = nhigh = 0;
  hm_left_n = 0;
  free_frames = free_tables = 0;
  frames_used = tables_used = 0;
  if (chunks) ufree(chunks);
  chunks = 0;
  if (res) ufree(res);
  res = 0;
  nres = res_cap = 0;
  serial_puts("[vmem] sem reservas: quadros e tabelas devolvidos\n");
}

/* primeira posicao com base > va (0..nres) */
static int res_upper(uint64_t va) {
  int lo = 0, hi = nres;
  while (lo < hi) {
    int m = (lo + hi) >> 1;
    if (res[m].base <= va) lo = m + 1;
    else hi = m;
  }
  return lo;
}
static struct vres* res_of(uint64_t va) {
  int i = res_upper(va) - 1;
  if (i >= 0 && va < res[i].base + res[i].size) return &res[i];
  return 0;
}
static int live(void) { return nres; }

static int res_ready(void) {
  if (res) return 1;
  res = (struct vres*)kmem((uint32_t)(sizeof(struct vres) * RES_MIN));
  if (!res) return 0;
  res_cap = RES_MIN;
  nres = 0;
  return 1;
}

/* Por que nao coube: so as primeiras vezes e depois de 1000 em 1000, para
 * nao inundar o serial (o Chromium tenta de novo em laco). */
static unsigned full_logs;
static void res_full_log(const char* why, uint32_t pid, uint64_t size) {
  uint32_t top = 0;
  int i, topn = 0;
  full_logs++;
  if (full_logs > 5 && full_logs % 1000) return;
  /* quem tem mais: contagem por dono, na passada (poucos donos) */
  {
    uint32_t pids[32];
    int cnt[32], np = 0, k;
    for (i = 0; i < nres; i++) {
      for (k = 0; k < np && pids[k] != res[i].pid; k++) {
      }
      if (k == np) {
        if (np == 32) continue;
        pids[np] = res[i].pid;
        cnt[np++] = 0;
      }
      cnt[k]++;
    }
    for (k = 0; k < np; k++)
      if (cnt[k] > topn) {
        topn = cnt[k];
        top = pids[k];
      }
  }
  serial_puts("[vmem] ");
  serial_puts(why);
  serial_puts(": pid=");
  serial_hex32(pid);
  serial_puts(" tamanho=");
  serial_hex32((uint32_t)(size >> 32));
  serial_hex32((uint32_t)size);
  serial_puts(" reservas=");
  serial_hex32((uint32_t)nres);
  serial_puts(" maior dono pid=");
  serial_hex32(top);
  serial_puts(" com ");
  serial_hex32((uint32_t)topn);
  serial_puts(" vezes=");
  serial_hex32(full_logs);
  serial_puts("\n");
}

/* espaco para mais uma entrada (dobra a tabela) e o limite por processo */
static int res_room(uint32_t pid, uint64_t size) {
  int i, mine = 0;
  for (i = 0; i < nres; i++) mine += res[i].pid == pid;
  if (pid && mine >= RES_PID) {
    res_full_log("limite de reservas do processo", pid, size);
    return 0;
  }
  if (nres < res_cap) return 1;
  if (res_cap >= RES_MAX) {
    res_full_log("tabela de reservas cheia", pid, size);
    return 0;
  }
  {
    int ncap = res_cap * 2 > RES_MAX ? RES_MAX : res_cap * 2;
    struct vres* n = (struct vres*)kmem((uint32_t)(sizeof(struct vres) * (unsigned)ncap));
    if (!n) {
      res_full_log("sem memoria para crescer a tabela de reservas", pid, size);
      return 0;
    }
    for (i = 0; i < nres; i++) n[i] = res[i];
    ufree(res);
    res = n;
    res_cap = ncap;
    serial_puts("[vmem] tabela de reservas cresceu para ");
    serial_hex32((uint32_t)ncap);
    serial_puts("\n");
  }
  return 1;
}

/* poe na posicao i (mantem a ordem) */
static void res_insert(int i, uint64_t base, uint64_t size, uint32_t pid) {
  int k;
  for (k = nres; k > i; k--) res[k] = res[k - 1];
  res[i].base = base;
  res[i].size = size;
  res[i].pid = pid;
  res[i].pad = 0;
  nres++;
}
static void res_remove(int i) {
  for (; i + 1 < nres; i++) res[i] = res[i + 1];
  nres--;
}

uint64_t vmem_reserve(uint64_t size, uint64_t align, uint32_t pid) {
  uint64_t a;
  int i;
  if (!size) return 0;
  if (align < 0x10000) align = 0x10000;
  size = (size + 0xFFFF) & ~0xFFFFull;
  if (!res_ready()) return 0;
  if (!res_room(pid, size)) return 0;
  /* primeiro buraco: a tabela esta em ordem, uma passada basta */
  a = (VM_BASE + align - 1) & ~(align - 1);
  for (i = 0; i < nres; i++) {
    if (a + size <= res[i].base && a + size > a) break;
    if (res[i].base + res[i].size > a) a = (res[i].base + res[i].size + align - 1) & ~(align - 1);
  }
  if (a + size > VM_END || a + size < a) {
    res_full_log("sem enderecos livres", pid, size);
    return 0;
  }
  res_insert(i, a, size, pid);
  return a;
}

/* reserva num endereco pedido (dentro da regiao, sem sobrepor outra) */
uint64_t vmem_reserve_at(uint64_t va, uint64_t size, uint32_t pid) {
  int i;
  if (!size || (va & 0xFFFF) || va < VM_BASE || va + size > VM_END || va + size < va) return 0;
  size = (size + 0xFFFF) & ~0xFFFFull;
  if (!res_ready()) return 0;
  i = res_upper(va); /* res[i-1].base <= va < res[i].base */
  if (i > 0 && res[i - 1].base + res[i - 1].size > va) return 0;
  if (i < nres && res[i].base < va + size) return 0;
  if (!res_room(pid, size)) return 0;
  res_insert(i, va, size, pid);
  return va;
}

/* pid dono da reserva de va (0 = nenhuma) */
uint32_t vmem_owner(uint64_t va) {
  struct vres* r = (va >= VM_BASE && va < VM_END && res) ? res_of(va) : 0;
  return r ? r->pid : 0;
}

int vmem_owns(uint64_t va) { return va >= VM_BASE && va < VM_END && res && res_of(va) != 0; }

static uint64_t prot_bits(int prot) {
  if (prot == VMEM_NOACCESS) return 0;
  if (prot == VMEM_READ) return PTE_P;
  return PTE_P | PTE_W;
}

int vmem_commit(uint64_t va, uint64_t size, int prot) {
  struct vres* r;
  uint64_t a, end;
  if (!res) return 0;
  r = res_of(va);
  end = (va + size + PG - 1) & ~(PG - 1);
  va &= ~(PG - 1);
  if (!r || end > r->base + r->size) return 0;
  if (prot == VMEM_NOACCESS) stack_check("commit sem acesso", va, end);
  for (a = va; a < end; a += PG) {
    uint64_t* e = pte_of(a, 1);
    if (!e) return 0;
    if (*e & PTE_C) {
      /* ja commitada: so a protecao muda (como no Windows) */
      *e = (*e & ~(PTE_P | PTE_W)) | prot_bits(prot);
      continue;
    }
    {
      uint64_t f = frame_get();
      if (!f) return 0;
      *e = f | PTE_C | prot_bits(prot);
    }
  }
  tlb_flush();
  return 1;
}

/* Liga [va, va+size) de uma reserva a memoria fisica ja existente (phys, que
 * aqui e o proprio endereco: a memoria baixa e mapeada 1:1). Para a segunda
 * vista de uma secao no mesmo processo (MapViewOfFile): no Windows cada vista
 * tem endereco proprio, e o Chromium indexa os mapeamentos pelo endereco. */
int vmem_alias(uint64_t va, uint64_t phys, uint64_t size, int prot) {
  struct vres* r;
  uint64_t a, end;
  if (!res || (va & (PG - 1)) || (phys & (PG - 1))) return 0;
  r = res_of(va);
  end = (va + size + PG - 1) & ~(PG - 1);
  if (!r || end > r->base + r->size) return 0;
  for (a = va; a < end; a += PG) {
    uint64_t* e = pte_of(a, 1);
    uint64_t src = phys + (a - va), frame = src;
    if (!e || *e) return 0;
    if (src >= VM_BASE && src < VM_END) {
      /* a origem tambem e memoria virtual (VirtualAlloc vai primeiro para ca):
       * o quadro e o da PTE dela, nao o endereco. Antes a PTE recebia um
       * "fisico" de 1 TB, acima do limite da CPU, e todo acesso a segunda vista
       * dava falha de pagina (renderer do Claude: ACCESS_VIOLATION). */
      uint64_t* se = res_of(src) ? pte_of(src, 1) : 0;
      if (!se) return 0;
      if (!(*se & PTE_C)) { /* reservada sem commit: commita para as duas */
        uint64_t f = frame_get();
        if (!f) return 0;
        *se = f | PTE_C | prot_bits(2);
      }
      if (*se & PTE_ALIAS) return 0; /* alias de alias: nao */
      frame = *se & PA_MASK;
    }
    *e = frame | PTE_C | PTE_ALIAS | prot_bits(prot);
  }
  tlb_flush();
  return 1;
}

int vmem_decommit(uint64_t va, uint64_t size) {
  struct vres* r;
  uint64_t a, end;
  if (!res) return 0;
  r = res_of(va);
  if (!r) return 0;
  if (!size) {
    va = r->base;
    end = r->base + r->size;
  } else {
    end = (va + size + PG - 1) & ~(PG - 1);
    va &= ~(PG - 1);
    if (end > r->base + r->size) return 0;
  }
  stack_check("decommit", va, end);
  for (a = va; a < end; a += PG) {
    uint64_t* e = pte_of(a, 0);
    if (!e) {
      a = (a | 0x1FFFFF) + 1 - PG; /* sem tabela: pula o trecho de 2 MB */
      continue;
    }
    if ((*e & PTE_C) && (*e & PTE_ALIAS)) {
      /* so a ligacao some: o quadro e de quem o emprestou */
    } else if ((*e & PTE_C) && (*e & PA_MASK) < (1ull << 40)) {
      frame_put(*e & PA_MASK);
    } else if (*e) {
      serial_puts("[vmem] PTE estranha em ");
      serial_hex32((uint32_t)(a >> 32));
      serial_hex32((uint32_t)a);
      serial_puts(" = ");
      serial_hex32((uint32_t)(*e >> 32));
      serial_hex32((uint32_t)*e);
      serial_puts("\n");
    }
    *e = 0;
  }
  tlb_flush();
  return 1;
}

int vmem_release(uint64_t va) {
  struct vres* r;
  if (!res) return 0;
  r = res_of(va);
  if (!r || r->base != va) return 0;
  vmem_decommit(r->base, r->size);
  res_remove((int)(r - res));
  if (!live()) drop_all();
  return 1;
}

int vmem_protect(uint64_t va, uint64_t size, int prot, int* old) {
  struct vres* r;
  uint64_t a, end;
  int first = 1;
  if (!res) return 0;
  r = res_of(va);
  end = (va + size + PG - 1) & ~(PG - 1);
  va &= ~(PG - 1);
  if (!r || end > r->base + r->size) return 0;
  if (prot == VMEM_NOACCESS) stack_check("protect sem acesso", va, end);
  for (a = va; a < end; a += PG) {
    uint64_t* e = pte_of(a, 0);
    if (!e || !(*e & PTE_C)) return 0; /* Windows: so paginas commitadas */
    if (first && old) *old = !(*e & PTE_P) ? VMEM_NOACCESS : (*e & PTE_W) ? VMEM_RW : VMEM_READ;
    first = 0;
    *e = (*e & ~(PTE_P | PTE_W)) | prot_bits(prot);
  }
  tlb_flush();
  return 1;
}

/* Estado de va e o tamanho do trecho igual a partir dele (VirtualQuery). */
int vmem_query(uint64_t va, struct vmem_info* out) {
  struct vres* r;
  uint64_t a, st0 = 0, end;
  int first = 1;
  if (!res || !out) return 0;
  r = res_of(va);
  if (!r) return 0;
  va &= ~(PG - 1);
  out->alloc_base = r->base;
  out->base = va;
  end = r->base + r->size;
  for (a = va; a < end;) {
    uint64_t* e = pte_of(a, 0);
    uint64_t st = e ? (*e & (PTE_C | PTE_P | PTE_W)) : 0;
    if (!(st & PTE_C)) st = 0;
    if (first) {
      st0 = st;
      first = 0;
    } else if (st != st0) {
      break;
    }
    /* sem tabela: o trecho de 2 MB inteiro esta so reservado */
    a = e ? a + PG : (a | 0x1FFFFF) + 1;
  }
  if (a > end) a = end;
  out->size = a - va;
  out->committed = (st0 & PTE_C) != 0;
  out->prot = !out->committed ? VMEM_NOACCESS
              : !(st0 & PTE_P) ? VMEM_NOACCESS
              : (st0 & PTE_W) ? VMEM_RW
                              : VMEM_READ;
  return 1;
}

void vmem_release_pid(uint32_t pid) {
  int i, j = 0, n = 0;
  if (!res) return;
  /* primeiro os quadros (o vmem_decommit acha a reserva por busca binaria:
   * a tabela tem de estar intacta), depois compacta mantendo a ordem */
  for (i = 0; i < nres; i++)
    if (res[i].pid == pid) {
      vmem_decommit(res[i].base, res[i].size);
      n++;
    }
  for (i = 0; n && i < nres; i++) {
    if (res[i].pid == pid) continue;
    if (j != i) res[j] = res[i];
    j++;
  }
  if (n) nres = j;
  if (n) {
    serial_puts("[vmem] fim do pid ");
    serial_hex32(pid);
    serial_puts(": reservas soltas ");
    serial_hex32((uint32_t)n);
    serial_puts("\n");
  }
  if (n && !live()) drop_all();
}

void vmem_stats(uint64_t* reserved, uint64_t* committed) {
  int i;
  uint64_t r = 0;
  for (i = 0; res && i < nres; i++) r += res[i].size;
  if (reserved) *reserved = r;
  if (committed) *committed = frames_used * PG;
}
