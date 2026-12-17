/*
 * wow64.c - Lado de 64 bits do WINE32: EXEs do Windows de 32 bits (PE32).
 * Detalhes em docs/07-32bits.md.
 *
 * O start() do main.c chama wow64_start antes de tudo. Se o EXE e i386, o
 * WINE32.BIN (este mesmo WINE.DLL compilado em i386, embutido aqui pelo
 * wow32bin.S) e copiado para a RAM baixa e relocado uma vez, a GDT ganha um
 * codigo e um dados de 32 bits (0x18 e 0x20, em todas as CPUs) e o processo
 * inteiro roda no WINE32, em modo compatibilidade. Daqui ficam:
 *   - wow64_kcall (wowk64.c, gerado): as chamadas k_* do WINE32;
 *   - wow64_<nome>: as que precisam de conversao (argv, base do FS) ou que
 *     nao servem a 32 bits (memoria virtual e heap alto, acima de 4 GB);
 *   - wow64_fault_fatal: falta da CPU no codigo de 64 bits do caminho.
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"

#define CS32 0x18
#define DS32 0x20
#define GDT_BASE 0x4000u
#define DESC_CODE32 0x00CF9B000000FFFFull
#define DESC_DATA32 0x00CF93000000FFFFull

extern const uint8_t wow32_bin_start[], wow32_bin_end[]; /* wow32bin.S */
extern const char* const wow64_knames[];                  /* wowk64.c */
extern const int wow64_knum;
uint64_t wow64_kcall(uint32_t i, const uint32_t* a);
void k_win_teb(void* teb);
void* k_win_lowmem(uint32_t addr, uint32_t size);

struct wow_hdr {
  uint32_t magic, start32, enter64, thread64, fault64, kcall32, pidgone32, dump32;
  uint64_t kcall, fatal;
  uint32_t fault32, tstart32, pad1[2];
};

static uint8_t* img;           /* WINE32 relocado (abaixo de 4 GB) */
static struct wow_hdr* hdr;
static volatile int gdt_done;  /* 1 pronta em todas as CPUs, -1 falhou */

static void say(const char* a, const char* b) {
  k_puts("wine32: ");
  k_puts(a);
  if (b) k_puts(b);
  k_puts("\n");
}

/* ---------- GDT ---------- */
struct __attribute__((packed)) dtr {
  uint16_t limit;
  uint64_t base;
};

/* A GDT do kernel (0x4000) tem 3 entradas e, logo depois, outros dados: a
 * de 5 entradas fica numa memoria sem dono (k_troca_alloc), que nunca e
 * solta (todo iretq le a GDT). Uma vez por boot: o proximo WINE.DLL acha a
 * tabela pelo sgdt e reaproveita. */
static uint64_t gdt_new;
/* 39 = as 5 entradas. A GDT do kernel com TSS (idt.c, tss_init) ja traz o
 * 0x18 e o 0x20 e segue com os TSS das CPUs: o limite dela fica. */
static uint16_t gdt_lim = 39;

static void segs_load(void) {
  uint32_t lo, hi;
  struct dtr g;
  g.limit = gdt_lim;
  g.base = gdt_new;
  __asm__ volatile("lgdt %0" ::"m"(g));
  /* DS/ES/FS com o dados de 32 bits (em modo 64 nao muda nada); o seletor do
   * FS zera a base, que volta logo depois */
  __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000100u));
  __asm__ volatile("movl %0, %%ds\n\tmovl %0, %%es\n\tmovl %0, %%fs" ::"r"(DS32));
  __asm__ volatile("wrmsr" ::"c"(0xC0000100u), "a"(lo), "d"(hi));
}

static volatile int cpus_ok;
static volatile uint32_t cpus_mask; /* bit i = a thread da CPU i carregou a GDT */
static int gdt_cpu(void* arg) {
  segs_load();
  __sync_fetch_and_or(&cpus_mask, 1u << (uint32_t)(uintptr_t)arg);
  __sync_fetch_and_add(&cpus_ok, 1);
  k_futex_wake((volatile int*)&cpus_ok, -1);
  return 0;
}

int k_thread_create(int (*fn)(void*), void* arg, unsigned stack_size, unsigned cpu_mask);
int k_thread_detach(int tid);

static int gdt_setup(void) {
  struct dtr g;
  volatile uint64_t* d;
  int i, started = 0;
  uint32_t t0, want = 0;
  if (gdt_done) return gdt_done > 0;
  __asm__ volatile("sgdt %0" : "=m"(g));
  d = (volatile uint64_t*)(uintptr_t)g.base;
  if (g.limit >= 39 && d[3] == DESC_CODE32 && d[4] == DESC_DATA32) {
    gdt_new = g.base; /* ja feita neste boot (outra copia do WINE.DLL) ou a do kernel */
    gdt_lim = g.limit;
  } else if (g.base == GDT_BASE && g.limit == 23) {
    void* (*talloc)(unsigned) = (void* (*)(unsigned))k_dl_sym(0, "k_troca_alloc", 0);
    volatile uint64_t* t = talloc ? (volatile uint64_t*)talloc(64) : 0;
    if (!t || (uint64_t)(uintptr_t)t >> 32) {
      say("GDT: kernel sem k_troca_alloc (memoria sem dono); EXE de 32 bits recusado", 0);
      gdt_done = -1;
      return 0;
    }
    t[0] = d[0];
    t[1] = d[1];
    t[2] = d[2];
    t[3] = DESC_CODE32;
    t[4] = DESC_DATA32;
    gdt_new = (uint64_t)(uintptr_t)t;
  } else {
    say("GDT do kernel diferente da esperada (base 0x4000, 3 entradas)", 0);
    gdt_done = -1;
    return 0;
  }
  segs_load(); /* esta CPU */
  /* as outras: uma thread presa a cada CPU que existir */
  cpus_ok = 0;
  cpus_mask = 0;
  for (i = 0; i < 32; i++) {
    int tid = k_thread_create(gdt_cpu, (void*)(uintptr_t)i, 0x4000, 1u << i);
    if (tid > 0) {
      k_thread_detach(tid);
      started++;
      want |= 1u << i;
    }
  }
  /* 15 s: com o desktop ocupado a thread presa a CPU dele demorava mais de 3 s,
   * e a copia do WINE.DLL ficava recusando todo EXE de 32 bits (17/12) */
  t0 = k_ms();
  while (cpus_ok < started && k_ms() - t0 < 15000) k_futex_wait((volatile int*)&cpus_ok, cpus_ok, 50);
  if (cpus_ok < started) {
    char m[16];
    uint32_t miss = want & ~cpus_mask;
    int k;
    for (k = 0; k < 8; k++) m[k] = "0123456789abcdef"[(miss >> (28 - 4 * k)) & 15];
    m[8] = 0;
    say("GDT: nem todas as CPUs responderam; EXE de 32 bits recusado. Faltaram (mascara) 0x", m);
    /* sem marcar falha: o proximo EXE de 32 bits tenta de novo */
    return 0;
  }
  /* 0x4018 em diante (inclusive o GDTR do boot em 0x4100) e memoria que o
   * kernel reaproveita depois do boot: nada e gravado ali */
  gdt_done = 1;
  return 1;
}

/* ---------- imagem do WINE32 (ELF32 PIE com R_386_RELATIVE) ---------- */
#define RD16(p) (*(const uint16_t*)(p))
#define RD32(p) (*(const uint32_t*)(p))

static int img_load(void) {
  const uint8_t* e = wow32_bin_start;
  uint32_t n = (uint32_t)(wow32_bin_end - wow32_bin_start), phoff, i, top = 0, rel = 0, relsz = 0;
  uint16_t phnum;
  uint8_t* raw;
  if (img) return 1;
  if (n < 52 || memcmp(e, "\177ELF", 4) != 0 || e[4] != 1 || RD16(e + 18) != 3) {
    say("WINE32 embutido invalido", 0);
    return 0;
  }
  phoff = RD32(e + 28);
  phnum = RD16(e + 44);
  for (i = 0; i < phnum; i++) {
    const uint8_t* ph = e + phoff + i * 32u;
    if (RD32(ph) == 1 && RD32(ph + 8) + RD32(ph + 20) > top) top = RD32(ph + 8) + RD32(ph + 20);
  }
  /* sem dono (o WINE.DLL inteiro e de todos os processos): solta com ele */
  raw = (uint8_t*)k_malloc_shared(top + 4096u);
  if (!raw) {
    say("sem memoria baixa para o WINE32", 0);
    return 0;
  }
  if ((uint64_t)(uintptr_t)raw + top + 4096u > 0xFFFFFFFFull) {
    say("WINE32 ficaria acima de 4 GB", 0);
    k_free_shared(raw);
    return 0;
  }
  img = (uint8_t*)(((uintptr_t)raw + 4095u) & ~(uintptr_t)4095u);
  memset(img, 0, top);
  for (i = 0; i < phnum; i++) {
    const uint8_t* ph = e + phoff + i * 32u;
    if (RD32(ph) == 1) memcpy(img + RD32(ph + 8), e + RD32(ph + 4), RD32(ph + 16));
    if (RD32(ph) == 2) { /* PT_DYNAMIC */
      const uint8_t* dy = e + RD32(ph + 4);
      for (; RD32(dy); dy += 8) {
        if (RD32(dy) == 17) rel = RD32(dy + 4);   /* DT_REL */
        if (RD32(dy) == 18) relsz = RD32(dy + 4); /* DT_RELSZ */
      }
    }
  }
  for (i = 0; i + 8 <= relsz; i += 8) {
    const uint8_t* r = img + rel + i;
    if ((RD32(r + 4) & 0xFF) == 8) *(uint32_t*)(img + RD32(r)) += (uint32_t)(uintptr_t)img; /* RELATIVE */
    else if ((RD32(r + 4) & 0xFF) != 0) {
      say("WINE32: relocacao desconhecida", 0);
      img = 0;
      k_free_shared(raw);
      return 0;
    }
  }
  hdr = (struct wow_hdr*)(img + RD32(e + 24)); /* e_entry = wow_hdr */
  if (hdr->magic != 0x48323357u) {
    say("WINE32: cabecalho nao achado", 0);
    img = 0;
    return 0;
  }
  hdr->kcall = (uint64_t)(uintptr_t)wow64_kcall;
  {
    __attribute__((noreturn)) void wow64_fault_fatal(const uint64_t* fr, uint64_t cr2);
    hdr->fatal = (uint64_t)(uintptr_t)wow64_fault_fatal;
  }
  return 1;
}

/* 1 se path e um PE i386 */
static int is_pe32(const char* path) {
  static uint8_t h[1024];
  uint32_t lf;
  if (k_fread(path, 0, (char*)h, sizeof(h)) < 64 || h[0] != 'M' || h[1] != 'Z') return 0;
  lf = RD32(h + 0x3C);
  if (lf + 6 > sizeof(h) || memcmp(h + lf, "PE\0\0", 4) != 0) return 0;
  return RD16(h + lf + 4) == 0x14C;
}

/* Chamada do start() do main.c: -1000 se nao e EXE de 32 bits; senao, o
 * codigo de saida do processo (rodou inteiro no WINE32). */
int wow64_start(int argc, char** argv) {
  uint32_t* blk;
  int i, rc;
  uint32_t (*enter)(uint32_t, uint32_t);
  if (argc < 1 || !argv || !argv[0] || !is_pe32(argv[0])) return -1000;
  if (!img_load() || !gdt_setup()) return 1;
  {
    uint64_t sp;
    __asm__ volatile("movq %%rsp, %0" : "=r"(sp));
    if (sp >> 32) {
      say("pilha do processo acima de 4 GB", 0);
      return 1;
    }
  }
  /* {argc, argv32[argc+1]} com as cadeias copiadas para a RAM baixa */
  blk = (uint32_t*)k_malloc((unsigned)(argc + 2) * 4u);
  if (!blk) return 1;
  blk[0] = (uint32_t)argc;
  for (i = 0; i < argc; i++) {
    size_t n = strlen(argv[i]) + 1;
    char* s = (char*)k_malloc((unsigned)n);
    if (!s) return 1;
    memcpy(s, argv[i], n);
    blk[1 + i] = (uint32_t)(uintptr_t)s;
  }
  blk[1 + argc] = 0;
  enter = (uint32_t(*)(uint32_t, uint32_t))(uintptr_t)hdr->enter64;
  rc = (int)enter(hdr->start32, (uint32_t)(uintptr_t)blk);
  /* o processo de 32 bits acabou: o GS volta ao normal desta tarefa */
  k_win_teb(0);
  return rc;
}

/* O kernel avisa o fim de um processo so ao WINE.DLL de 64 bits
 * (wine_pid_gone, util.c), que repassa aqui: o WINE32 tem o seu proprio
 * estado (trava global, pipes, registro de threads) e um processo de 32 bits
 * morto com a trava na mao parava os proximos. Roda na tarefa de quem chamou,
 * com o FS num TEB vazio (o wlog do WINE32 le fs:0x18). */
static uint8_t* gone_teb;
void wow64_pid_gone(uint32_t kpid) {
  uint32_t (*enter)(uint32_t, uint32_t);
  uint32_t lo, hi;
  uint64_t sp;
  if (!img || !hdr || !hdr->pidgone32) return;
  __asm__ volatile("movq %%rsp, %0" : "=r"(sp));
  if (sp >> 32) return;
  if (!gone_teb) {
    uint8_t* b = (uint8_t*)k_malloc_shared(0x4000 + 64);
    if (!b) return;
    gone_teb = (uint8_t*)(((uintptr_t)b + 63) & ~(uintptr_t)63);
    memset(gone_teb, 0, 0x4000);
  }
  __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000100u));
  __asm__ volatile("wrmsr" ::"c"(0xC0000100u), "a"((uint32_t)(uintptr_t)(gone_teb + 0x2000)), "d"(0u));
  enter = (uint32_t(*)(uint32_t, uint32_t))(uintptr_t)hdr->enter64;
  enter(hdr->pidgone32, kpid);
  __asm__ volatile("wrmsr" ::"c"(0xC0000100u), "a"(lo), "d"(hi));
}

/* [wine-dump] (smp wine, REBOOT): as esperas das threads de 32 bits tambem */
void wow64_dump(void) {
  uint32_t (*enter)(uint32_t, uint32_t);
  uint32_t lo, hi;
  uint64_t sp;
  if (!img || !hdr || !hdr->dump32) return;
  __asm__ volatile("movq %%rsp, %0" : "=r"(sp));
  if (sp >> 32) return;
  if (!gone_teb) {
    uint8_t* b = (uint8_t*)k_malloc_shared(0x4000 + 64);
    if (!b) return;
    gone_teb = (uint8_t*)(((uintptr_t)b + 63) & ~(uintptr_t)63);
    memset(gone_teb, 0, 0x4000);
  }
  __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000100u));
  __asm__ volatile("wrmsr" ::"c"(0xC0000100u), "a"((uint32_t)(uintptr_t)(gone_teb + 0x2000)), "d"(0u));
  enter = (uint32_t(*)(uint32_t, uint32_t))(uintptr_t)hdr->enter64;
  enter(hdr->dump32, 0);
  __asm__ volatile("wrmsr" ::"c"(0xC0000100u), "a"(lo), "d"(hi));
}

/* ---------- chamadas que o lado de 64 bits trata ---------- */
uint64_t wow64_kmissing(uint32_t i) {
  if ((int)i < wow64_knum) say("funcao do kernel ausente: ", wow64_knames[i]);
  return (uint64_t)-1;
}

/* GS = bloco do TEB (TEB64, o kernel le ali); FS = TEB32, em +0x2000 */
void wow64_win_teb(void* blk) {
  uint64_t fs = blk ? (uint64_t)(uintptr_t)blk + 0x2000u : 0;
  k_win_teb(blk);
  __asm__ volatile("wrmsr" ::"c"(0xC0000100u), "a"((uint32_t)fs), "d"((uint32_t)(fs >> 32)));
}

static char** argv64(int argc, void* a32) {
  const uint32_t* a = (const uint32_t*)a32;
  char** v;
  int i;
  if (argc < 0 || !a) return 0;
  v = (char**)k_malloc((unsigned)(argc + 1) * 8u);
  if (!v) return 0;
  for (i = 0; i < argc; i++) v[i] = (char*)(uintptr_t)a[i];
  v[argc] = 0;
  return v;
}
int wow64_exec(void* path, int argc, void* argv) {
  char** v = argv64(argc, argv);
  int r;
  if (argv && !v) return -1;
  r = k_exec((const char*)path, argc, v);
  if (v) k_free(v);
  return r;
}
int wow64_exec_capture(void* path, int argc, void* argv, void* out, int max, void* len) {
  char** v = argv64(argc, argv);
  int r;
  if (argv && !v) return -1;
  r = k_exec_capture((const char*)path, argc, v, (char*)out, max, (int*)len);
  if (v) k_free(v);
  return r;
}
/* o ponteiro de 64 bits nao serve ao WINE32: so diz se existe (wow.c devolve
 * o stub de 32 bits) */
void* wow64_dl_sym(int h, void* name, void* caller) {
  return k_dl_sym(h, (const char*)name, caller) ? (void*)1 : 0;
}
/* acima de 4 GB ou memoria virtual (acima de 1 TB): o vm.c cai na RAM baixa */
void* wow64_hmalloc(uint64_t n, uint64_t a) { (void)n; (void)a; return 0; }
void* wow64_hmalloc_shared(uint64_t n, uint64_t a) { (void)n; (void)a; return 0; }
void wow64_hfree(void* p) { (void)p; }
void wow64_hfree_shared(void* p) { (void)p; }
uint64_t wow64_vm_reserve(uint64_t s, uint64_t a, uint64_t at) { (void)s; (void)a; (void)at; return 0; }
int wow64_vm_commit(uint64_t v, uint64_t s, int p) { (void)v; (void)s; (void)p; return 0; }
int wow64_vm_decommit(uint64_t v, uint64_t s) { (void)v; (void)s; return 0; }
int wow64_vm_release(uint64_t v) { (void)v; return 0; }
int wow64_vm_protect(uint64_t v, uint64_t s, int p, void* o) { (void)v; (void)s; (void)p; (void)o; return 0; }
int wow64_vm_query(uint64_t v, void* o) { (void)v; (void)o; return 0; }
int wow64_vm_alias(uint64_t v, uint64_t ph, uint64_t s, int p) { (void)v; (void)ph; (void)s; (void)p; return 0; }
void* wow64_win_lowmem(unsigned addr, unsigned size) { return k_win_lowmem(addr, size); }
/* Registro de nomes do kernel para o WINE32: so devolve o que um programa de
 * 32 bits consegue usar (abaixo de 4 GB; o TCP local guarda la a tabela). */
void* k_svc_get(const char* name);
void* wow64_svc_get(void* name, void* out, int max) {
  void* p;
  (void)out;
  (void)max;
  p = name ? k_svc_get((const char*)name) : 0;
  return (uintptr_t)p < 0x100000000ull ? p : 0;
}

/* Falta da CPU no codigo de 64 bits do WINE32 (wowk64.c, trampolins): nao ha
 * CONTEXT de 32 bits para entregar ao programa. Diz onde e encerra. */
__attribute__((noreturn)) void wow64_fault_fatal(const uint64_t* fr, uint64_t cr2) {
  /* sem wlog: o GS aqui e o TEB64 do processo de 32 bits, sem wproc */
  static const char hx[] = "0123456789ABCDEF";
  char b[80];
  const uint64_t v[3] = {fr[11], fr[13], cr2};
  int i, j, n = 0;
  const char* t = "wine32: falta da CPU no lado de 64 bits: vetor/rip/cr2";
  while (*t) b[n++] = *t++;
  b[n] = 0;
  k_puts(b);
  for (i = 0; i < 3; i++) {
    n = 0;
    b[n++] = ' ';
    for (j = 60; j >= 0; j -= 4) b[n++] = hx[(v[i] >> j) & 15];
    b[n] = 0;
    k_puts(b);
  }
  k_puts("\n");
  k_thread_exit(-1);
  k_exit(-1);
  for (;;) {
  }
}
