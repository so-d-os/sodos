/*
 * vspace.c - Espaco de enderecos proprio para EXE do Windows de base fixa.
 *
 * Um EXE sem relocacoes (Firebird 2.5, quase todo EXE de 32 bits antigo) so
 * roda no ImageBase, quase sempre 0x400000. O SODOS roda em identidade com um
 * CR3 so: antes, 0x400000 era a RAM fisica 0x400000 e so um desses EXEs podia
 * rodar por vez (o fbserver.exe aberto impedia o isql.exe).
 *
 * Aqui cada processo que pede a janela baixa (k_win_lowmem, wine.c) ganha um
 * PML4 proprio. Ele espelha o global (VS_KERNEL_PML4) em tudo, menos em
 * [WINE_LOW_START, WINE_LOW_END): ali as paginas de 4 KB apontam para quadros
 * do processo, em qualquer lugar da RAM. Dois processos veem coisas
 * diferentes em 0x400000, como no Windows.
 *
 *   PML4'[1..511]  = PML4 global          PML4'[0] -> PDPT'
 *   PDPT'[1..511]  = PDPT global (GB 0..) PDPT'[0] -> PD'
 *   PD'[5..511]    = PD do GB 0 global    PD'[0..4] -> PT' (4 KB, 0..10 MB)
 *   PT'            = identidade global, menos a janela (quadros do processo)
 *
 * Quem carrega o CR3: kthread.c na troca de tarefa (cada tarefa guarda o pid
 * cujo espaco ve, task.vm_pid) e kt_vm_set, chamado pelo module.c quando a
 * tarefa corrente muda de programa (mod_exec, mod_cpu_load do WIN). Sem
 * nenhum espaco vivo nada muda: o CR3 fica o global.
 *
 * As copias das entradas globais ficam velhas quando o kernel mexe nas
 * tabelas (vmem, alias do KUSER, guarda do NULL, LFB, MMIO do xHCI). Todos
 * esses caminhos terminam no kt_tlb_shootdown, que chama vs_global_changed
 * antes de mandar as outras CPUs recarregarem o CR3.
 *
 * A janela continua sem a tela em memoria do WIN (gfx_back_move, wine.c):
 * codigo do kernel que roda com o CR3 de um espaco (IRQ, chamadas k_*) nao
 * pode achar a imagem de um programa onde esperava outra coisa.
 *
 * As tabelas de um espaco nunca voltam ao heap (32 KB por entrada, VS_MAX
 * entradas no maximo): uma CPU que ainda tem o CR3 velho carregado aponta
 * para tabelas validas. A entrada so e reusada quando nenhuma CPU a carrega.
 *
 * Janela alta (VS_HI_START..VS_HI_END, vspace.h), para EXE x64 de base fixa
 * 0x100000000 (Free Pascal). So quando o processo pede: a entrada ganha mais
 * um PD e NPT_HI PTs (136 KB, tambem nunca devolvidos), e
 *   PDPT'[4]       -> HPD'
 *   HPD'[NPT_HI..] = PD do GB 4 global   HPD'[0..NPT_HI-1] -> HPT' (a janela)
 * A RAM fisica da faixa fica fora do hm (mm.c), entao nenhum bloco do kernel
 * mora ali e codigo do kernel com o CR3 de um espaco nao se confunde.
 */
#include <stdint.h>
#include "vspace.h"
#include "mm.h"
#include "kthread.h"
#include "serial.h"
#include "wine.h"

#define PA_MASK 0x000FFFFFFFFFF000ull
#define PG 0x1000ull
#define PS 0x80ull
#define NX (1ull << 63)
#define NPT ((WINE_LOW_END + 0x1FFFFFu) >> 21) /* PTs de 4 KB: 2 MB cada */
#define VS_MAX 16
#define VS_RANGES 4
#define HI_GB ((int)(VS_HI_START >> 30))
#define NPT_HI ((int)((VS_HI_END - VS_HI_START) >> 21))
#define HI_TAB_BYTES ((uint32_t)((1 + NPT_HI + 1) * PG))

struct vrange {
  void* raw;
  int high;
  uint64_t addr, size;
};
struct vspace {
  uint32_t pid; /* 0 = livre */
  void* tab_raw;
  uint64_t* pml4;
  uint64_t* pdpt;
  uint64_t* pd;
  uint64_t* pt; /* NPT * 512 entradas: pt[va >> 12] */
  void* hi_raw; /* tabelas da janela alta (0 = nunca pedida nesta entrada) */
  uint64_t* hpd;
  uint64_t* hpt; /* NPT_HI * 512 entradas: hpt[(va - VS_HI_START) >> 12] */
  int hi_on;     /* PDPT'[HI_GB] aponta para hpd */
  struct vrange r[VS_RANGES];
};
static struct vspace vs[VS_MAX];
static volatile int vs_lk;
static volatile int vs_live;
static volatile uint64_t cpu_cr3[KT_CPU_MAX]; /* 0 = global */

static uint64_t lock(void) {
  uint64_t f;
  __asm__ volatile("pushfq; pop %0; cli" : "=r"(f) : : "memory");
  while (__atomic_exchange_n(&vs_lk, 1, __ATOMIC_ACQUIRE))
    while (__atomic_load_n(&vs_lk, __ATOMIC_RELAXED)) __asm__ volatile("pause");
  return f;
}
static void unlock(uint64_t f) {
  __atomic_store_n(&vs_lk, 0, __ATOMIC_RELEASE);
  if (f & 0x200u) __asm__ volatile("sti" : : : "memory");
}

static uint64_t* tab(uint64_t e) { return (uint64_t*)(uintptr_t)(e & PA_MASK); }
static uint64_t cr3_read(void) {
  uint64_t v;
  __asm__ volatile("mov %%cr3, %0" : "=r"(v));
  return v;
}
static void cr3_write(uint64_t v) { __asm__ volatile("mov %0, %%cr3" : : "r"(v) : "memory"); }

/* entrada i (2 MB) do GB gb global, como entrada de PD */
static uint64_t g_pde_gb(int gb, int i) {
  uint64_t* g = (uint64_t*)(uintptr_t)VS_KERNEL_PML4;
  uint64_t e3;
  if (!(g[0] & 1u)) return 0;
  e3 = tab(g[0])[gb];
  if (!(e3 & 1u)) return 0;
  if (e3 & PS) { /* 1 GB */
    uint64_t base = e3 & 0x000FFFFFC0000000ull;
    return (base + ((uint64_t)i << 21)) | (e3 & 0x11Fu) | (e3 & 0x1000u) | (e3 & NX) | PS;
  }
  return tab(e3)[i];
}
static uint64_t g_pde(int i) { return g_pde_gb(0, i); }
/* pagina k (4 KB) da entrada de PD global pde, como PTE */
static uint64_t g_pte(uint64_t pde, int k) {
  if (!(pde & 1u)) return 0;
  if (pde & PS) {
    uint64_t base = pde & 0x000FFFFFFFE00000ull;
    return (base + ((uint64_t)k << 12)) | (pde & 0x11Fu) | ((pde & 0x1000u) ? 0x80u : 0) | (pde & NX);
  }
  return tab(pde)[k];
}
static int in_win(uint64_t va) { return va >= WINE_LOW_START && va < WINE_LOW_END; }

/* copia do global tudo que nao e a janela */
static void sync_one(struct vspace* v) {
  uint64_t* g = (uint64_t*)(uintptr_t)VS_KERNEL_PML4;
  uint64_t* gp;
  int i, k;
  for (i = 1; i < 512; i++) v->pml4[i] = g[i];
  v->pml4[0] = (uint64_t)(uintptr_t)v->pdpt | 3u | (g[0] & 4u);
  gp = tab(g[0]);
  for (i = 1; i < 512; i++) v->pdpt[i] = gp[i];
  v->pdpt[0] = (uint64_t)(uintptr_t)v->pd | 3u | (gp[0] & 4u);
  for (i = 0; i < 512; i++) {
    uint64_t pde = g_pde(i);
    if (i >= (int)NPT) {
      v->pd[i] = pde;
      continue;
    }
    for (k = 0; k < 512; k++) {
      uint64_t va = ((uint64_t)i << 21) | ((uint64_t)k << 12);
      if (!in_win(va)) v->pt[(va >> 12)] = g_pte(pde, k);
    }
    v->pd[i] = (uint64_t)(uintptr_t)(v->pt + i * 512) | 3u | (pde & 4u);
  }
  if (v->hi_on) {
    for (i = 0; i < 512; i++)
      v->hpd[i] = i < NPT_HI ? (uint64_t)(uintptr_t)(v->hpt + i * 512) | 3u | (gp[HI_GB] & 4u)
                             : g_pde_gb(HI_GB, i);
    v->pdpt[HI_GB] = (uint64_t)(uintptr_t)v->hpd | 3u | (gp[HI_GB] & 4u);
  }
}

/* entrada da tabela de paginas do espaco para va (de uma das janelas) */
static uint64_t* pte_of(struct vspace* v, uint64_t va) {
  return va >= VS_HI_START ? &v->hpt[(va - VS_HI_START) >> 12] : &v->pt[va >> 12];
}

static struct vspace* find(uint32_t pid) {
  int s;
  if (!pid) return 0;
  for (s = 0; s < VS_MAX; s++)
    if (vs[s].pid == pid) return &vs[s];
  return 0;
}

static int loaded_somewhere(const struct vspace* v) {
  int c;
  for (c = 0; c < KT_CPU_MAX; c++)
    if (cpu_cr3[c] == (uint64_t)(uintptr_t)v->pml4) return 1;
  return 0;
}

int vs_count(void) { return vs_live; }

#define TAB_BYTES ((uint32_t)((3 + NPT + 1) * PG))

/* espaco novo (com o lock): tabelas de antes ou o bloco *spare, alocado por
 * quem chama fora do lock (que fica com ele se nao foi usado) */
static struct vspace* create(uint32_t pid, void** spare) {
  int s, i;
  for (s = 0; s < VS_MAX; s++) {
    struct vspace* v = &vs[s];
    if (v->pid || (v->tab_raw && loaded_somewhere(v))) continue;
    if (!v->tab_raw) {
      void* raw = *spare;
      uint64_t a;
      if (!raw) continue;
      *spare = 0;
      a = ((uint64_t)(uintptr_t)raw + PG - 1) & ~(PG - 1);
      v->tab_raw = raw;
      v->pml4 = (uint64_t*)(uintptr_t)a;
      v->pdpt = (uint64_t*)(uintptr_t)(a + PG);
      v->pd = (uint64_t*)(uintptr_t)(a + 2 * PG);
      v->pt = (uint64_t*)(uintptr_t)(a + 3 * PG);
    }
    for (i = 0; i < (int)(NPT * 512); i++) v->pt[i] = 0;
    for (i = 0; i < VS_RANGES; i++) v->r[i].raw = 0;
    v->hi_on = 0; /* a janela alta so entra quando pedida (vs_map) */
    sync_one(v);
    v->pid = pid;
    vs_live++;
    return v;
  }
  return 0;
}

int vs_map(uint32_t pid, uint64_t addr, uint64_t size) {
  struct vspace* v = 0;
  void* raw;
  void* spare = 0;
  void* hspare = 0;
  int high = 0, ri, s, hi, flush = 0;
  uint64_t f, a, p;
  if (!pid || (addr & 0xFFFu) || !size) return 0;
  size = (size + 0xFFFu) & ~0xFFFull;
  hi = addr >= VS_HI_START;
  if (hi ? addr >= VS_HI_END || size > VS_HI_END - addr
         : addr < WINE_LOW_START || addr >= WINE_LOW_END || size > WINE_LOW_END - addr)
    return 0;
  /* quadros fora do lock (o alocador pode demorar); acima de 4 GB se houver */
  raw = hmalloc(size + PG);
  if (raw) high = 1;
  else raw = umalloc_owned((uint32_t)(size + PG), 0);
  if (!raw) return 0;
  a = ((uint64_t)(uintptr_t)raw + PG - 1) & ~(PG - 1);
  for (p = 0; p < size; p += 8) *(uint64_t*)(uintptr_t)(a + p) = 0;
  /* tabelas novas so se nenhuma entrada livre ja tem (abaixo de 4 GB: o
   * despejo de faltas do isr.c so le ali) */
  for (s = 0; s < VS_MAX && !(vs[s].tab_raw && !vs[s].pid && !loaded_somewhere(&vs[s])); s++) {}
  if (s >= VS_MAX) spare = umalloc_owned(TAB_BYTES, 0);
  /* janela alta: tabelas dela, se a entrada ainda nao tem (sobra volta) */
  if (hi) hspare = umalloc_owned(HI_TAB_BYTES, 0);
  f = lock();
  v = find(pid);
  if (!v) v = create(pid, &spare);
  if (!v) goto fail;
  for (ri = 0; ri < VS_RANGES && v->r[ri].raw; ri++) {}
  if (ri >= VS_RANGES) goto fail;
  if (hi && !v->hi_on) {
    int i;
    if (!v->hi_raw) {
      uint64_t t;
      if (!hspare) goto fail;
      t = ((uint64_t)(uintptr_t)hspare + PG - 1) & ~(PG - 1);
      v->hi_raw = hspare;
      hspare = 0;
      v->hpd = (uint64_t*)(uintptr_t)t;
      v->hpt = (uint64_t*)(uintptr_t)(t + PG);
    }
    for (i = 0; i < NPT_HI * 512; i++) v->hpt[i] = 0;
    v->hi_on = 1;
    sync_one(v);
    /* PDPT'[4] trocou de entrada presente (o GB 4 global) para o HPD: uma
     * CPU com este CR3 pode ter a traducao velha em cache */
    flush = loaded_somewhere(v);
  }
  for (p = 0; p < size; p += PG)
    if (*pte_of(v, addr + p) & 1u) goto fail; /* ja mapeada */
  for (p = 0; p < size; p += PG) *pte_of(v, addr + p) = (a + p) | 3u;
  v->r[ri].raw = raw;
  v->r[ri].high = high;
  v->r[ri].addr = addr;
  v->r[ri].size = size;
  /* entradas novas (antes ausentes): a TLB nao guarda ausentes, sem limpeza */
  unlock(f);
  if (flush) kt_tlb_shootdown();
  if (spare) ufree(spare);
  if (hspare) ufree(hspare);
  serial_puts("[vspace] pid ");
  serial_hex32(pid);
  serial_puts(": ");
  if (addr >> 32) {
    serial_hex32((uint32_t)(addr >> 32));
    serial_puts("_");
  }
  serial_hex32((uint32_t)addr);
  serial_puts(" +");
  serial_hex32((uint32_t)size);
  serial_puts(" em espaco proprio\n");
  return 1;
fail:
  if (v && v->pid == pid && !v->r[0].raw) { /* espaco que acabou de nascer vazio */
    v->pid = 0;
    vs_live--;
  }
  unlock(f);
  if (flush) kt_tlb_shootdown();
  if (spare) ufree(spare);
  if (hspare) ufree(hspare);
  if (high) hfree(raw);
  else ufree(raw);
  serial_puts("[vspace] sem espaco proprio para o pid ");
  serial_hex32(pid);
  serial_puts("\n");
  return 0;
}

void vs_free(uint32_t pid) {
  struct vspace* v;
  struct vrange r[VS_RANGES];
  uint64_t f;
  int i, me;
  if (!vs_live || !pid) return;
  f = lock();
  v = find(pid);
  if (!v) {
    unlock(f);
    return;
  }
  v->pid = 0;
  vs_live--;
  for (i = 0; i < VS_RANGES; i++) {
    r[i] = v->r[i];
    v->r[i].raw = 0;
  }
  for (i = 0; i < (int)(NPT * 512); i++)
    if (in_win((uint64_t)i << 12)) v->pt[i] = 0;
  if (v->hi_on)
    for (i = 0; i < NPT_HI * 512; i++) v->hpt[i] = 0;
  /* esta CPU sai do espaco agora; as outras saem na proxima troca de tarefa
   * (o vm_pid delas nao acha mais o espaco) e ja nao veem os quadros depois
   * da limpeza da TLB abaixo */
  me = kt_cpu_index();
  if (me >= 0 && me < KT_CPU_MAX && cpu_cr3[me] == (uint64_t)(uintptr_t)v->pml4) {
    cr3_write(VS_KERNEL_PML4);
    cpu_cr3[me] = 0;
  } else if (me >= 0 && me < KT_CPU_MAX && cpu_cr3[me]) {
    cr3_write(cr3_read());
  }
  unlock(f);
  kt_tlb_shootdown();
  for (i = 0; i < VS_RANGES; i++) {
    if (!r[i].raw) continue;
    if (r[i].high) hfree(r[i].raw);
    else ufree(r[i].raw);
  }
  serial_puts("[vspace] pid ");
  serial_hex32(pid);
  serial_puts(": espaco proprio solto\n");
}

void vs_switch(int cpu, uint32_t pid) {
  uint64_t want = 0, f;
  struct vspace* v;
  if (cpu < 0 || cpu >= KT_CPU_MAX) return;
  if (!vs_live && !cpu_cr3[cpu]) return; /* o caso comum: ninguem tem espaco */
  f = lock();
  if (pid && (v = find(pid)) != 0) want = (uint64_t)(uintptr_t)v->pml4;
  if (cpu_cr3[cpu] != want) {
    cr3_write(want ? want : VS_KERNEL_PML4);
    cpu_cr3[cpu] = want;
  }
  unlock(f);
}

void vs_global_changed(void) {
  uint64_t f;
  int s, me;
  if (!vs_live) return;
  f = lock();
  for (s = 0; s < VS_MAX; s++)
    if (vs[s].pid) sync_one(&vs[s]);
  me = kt_cpu_index();
  if (me >= 0 && me < KT_CPU_MAX && cpu_cr3[me]) cr3_write(cr3_read());
  unlock(f);
}
