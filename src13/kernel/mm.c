/* mm.c - First-fit. Cada bloco guarda o tamanho total, inclusive o cabecalho.
 * Duas arenas: a do kernel (kmalloc, 2 MB em 0xA80000) e a alta (umalloc, a
 * maior regiao E820 abaixo de 4 GB, coberta pela identidade de kernel_entry)
 * para programas, DLLs e buffers grandes.
 *
 * Desde o boot em dois estagios o kernel fica em 0x01000000.  A arena alta e
 * escolhida a partir do mapa E820 entregue no BootInfo: nunca testamos (nem
 * escrevemos) memoria reservada e nunca comecamos antes de __bss_end.
 */
#include "kthread.h"
#include "mm.h"
#include "vspace.h"
#include "bootinfo.h"
#include "bootpak.h"
#include "serial.h"

/* O kernel fica em 0x01000000.  A FAT ocupa 0xA00000-0xA59000 e o heap do
 * kernel fica em 0xA80000-0xC7FFFF, abaixo do kernel. */
#define MM_HEAP_START 0x00A80000u
#define MM_HEAP_END   0x00C80000u
#define MM_ALIGN      16u

/* Limite da identidade montada por kernel_entry (4 GB menos uma pagina de
 * 2 MB, para que fim de arena e ponteiros caibam em 32 bits).  Sem E820 o
 * teste de RAM para em 1 GB: acima disso pode haver MMIO. */
#define UM_MAP_MAX    0xFFE00000u
#define UM_PROBE_MAX  0x40000000u
#define UM_STEP       0x00100000u
#define UM_START      0x01000000u
#define UM_MIN_SIZE   0x00400000u
#define UM_ALIGN_BIG  0x00200000u

extern char __bss_end[];

/* Blocos em sequencia fisica (mm_walk, ufree_owner e o TOP dependem disso).
 * prev = tamanho do bloco anterior (0 no primeiro): junta vizinhos livres nos
 * dois sentidos na hora do free, entao nunca ha dois livres seguidos. */
struct mm_hdr {
  uint32_t size;
  uint32_t free;
  uint32_t owner;
  uint32_t prev;
};

/* Bloco livre: os elos da lista ficam na area util (minimo 16 bytes). */
struct mm_free {
  struct mm_hdr h;
  uint32_t next;
  uint32_t prv;
};

/* Listas de livres por tamanho (potencias de 2 a partir de 32 bytes). Antes o
 * first-fit percorria a arena inteira a cada pedido: com o Firefox eram
 * milhares de blocos e ~12% da CPU carregando uma pagina. */
#define MM_NBIN 27
#define MM_MIN_BLK 32u

struct arena {
  uint32_t start;
  uint32_t end;
  int ready;
  uint32_t bin[MM_NBIN];
  uint32_t livre; /* bytes nas listas de livres: fl_insert soma, fl_remove tira */
};

static struct arena low;
static struct arena high;
static uint32_t cur_owner;

static uint32_t align_up(uint32_t n) {
  return (n + (MM_ALIGN - 1u)) & ~(MM_ALIGN - 1u);
}

static struct mm_hdr* blk_at(uint32_t addr) {
  return (struct mm_hdr*)addr;
}

static int range_ok(const struct arena* a, struct mm_hdr* h) {
  uint32_t p = (uint32_t)h;
  if (p < a->start || p >= a->end) return 0;
  if (h->size < sizeof(struct mm_hdr)) return 0;
  if (h->size > a->end - p) return 0;
  return 1;
}

static void fl_insert(struct arena* a, struct mm_hdr* h);
static int fl_check_from(struct arena* a, uint32_t need);

static void arena_init(struct arena* a, uint32_t start, uint32_t end) {
  struct mm_hdr* h = blk_at(start);
  int i;
  a->start = start;
  a->end = end;
  for (i = 0; i < MM_NBIN; i++) a->bin[i] = 0;
  a->livre = 0;
  h->size = end - start;
  h->free = 1;
  h->owner = 0;
  h->prev = 0;
  fl_insert(a, h);
  a->ready = 1;
}

/* Fallback sem E820: testa cada MB acima do kernel.  Nunca comeca em UM_START
 * puro, porque o kernel ocupa 0x01000000 em diante. */
static uint32_t probe_ram_end(uint32_t start) {
  uint32_t a;
  if (start < UM_START) start = UM_START;
  start = (start + UM_STEP - 1u) & ~(UM_STEP - 1u);
  for (a = start; a < UM_PROBE_MAX; a += UM_STEP) {
    volatile uint32_t* p = (volatile uint32_t*)(a + UM_STEP - 4u);
    uint32_t old = *p;
    *p = 0x5A3CA55Au;
    if (*p != 0x5A3CA55Au) return a;
    *p = ~0x5A3CA55Au;
    if (*p != ~0x5A3CA55Au) return a;
    *p = old;
  }
  return UM_PROBE_MAX;
}

/* Verdadeiro se [start,end) cabe inteiro em uma entrada E820 utilizavel. */
static int range_usable(const struct BootInfo* bi, uint32_t start, uint32_t end) {
  const struct BootMemEntry* map;
  uint32_t i;
  if (!bi || bi->mem_count == 0) return 0;
  map = bootinfo_mem_map(bi);
  if (!map) return 0;
  for (i = 0; i < bi->mem_count; ++i) {
    uint64_t b = map[i].base;
    uint64_t len = map[i].length;
    uint64_t e;
    if (map[i].type != BOOTINFO_MEM_USABLE || len == 0) continue;
    if (b > 0xFFFFFFFFULL) continue;
    e = b + len;
    if (e < b) e = 0x100000000ULL;
    if (b <= start && e >= end) return 1;
  }
  return 0;
}

/* Fim da memoria que o kernel ocupa: __bss_end e a verdade do link; o tamanho
 * declarado no BootInfo cobre carregadores que informem um initrd/arquivo. */
static uint32_t kernel_reserved_end(const struct BootInfo* bi) {
  uint32_t end = (uint32_t)(uintptr_t)__bss_end;
  if (bi && bi->kernel_phys <= 0xFFFFFFFFULL) {
    uint64_t kend = bi->kernel_phys + bi->kernel_size;
    if (kend > end && kend <= 0xFFFFFFFFULL) end = (uint32_t)kend;
  }
  /* SODOS.PAK do GRUB fica logo depois do kernel (bootpak_early). */
  if (bootpak_reserved_end() > end) end = bootpak_reserved_end();
  return end;
}

/* ---------------- RAM acima de 4 GB ----------------
 * kernel_entry so monta identidade ate 4 GB.  Aqui completamos o mesmo PDPT
 * (GB 4..HM_MAX_GB-1) com paginas de 2 MB, so onde o E820 diz que ha RAM, e
 * entregamos essas regioes a um alocador de 64 bits (hmalloc).  Programas
 * x32 nao enxergam esses enderecos; quem usa e o kernel. */
#define HM_MAX_GB     64u
#define HM_FIRST_GB   4u
#define HM_MAX_ARENAS 8u
#define HM_PAGE       0x200000ULL
#define HM_GB         0x40000000ULL
#define HM_USER_PCT_DEFAULT 40u

struct hm_hdr {
  uint64_t size;
  uint32_t free;
  uint32_t owner;
};

struct harena {
  uint64_t start;
  uint64_t end;
};

static uint64_t hm_pd[HM_MAX_GB - HM_FIRST_GB][512] __attribute__((aligned(4096)));
static struct harena hm_arenas[HM_MAX_ARENAS];
static uint32_t hm_count;

/* Onde a proxima busca comeca em cada arena (next-fit). Com o Firefox pondo
 * os chunks do GC aqui sao milhares de blocos; recomecar do inicio a cada
 * pedido custaria uma passada pela arena inteira. */
static struct hm_hdr* hm_rover[HM_MAX_ARENAS];
/* Bytes acima de 4 GB entregues a programas (k_hmalloc) e o teto deles. */
static uint64_t hm_user_used;
static uint64_t hm_user_quota;
static uint32_t hm_user_pct = HM_USER_PCT_DEFAULT;

/* ---- Detector de cabecalho estragado acima de 4 GB ----
 * Em 25/11/2026 a cadeia quebrou duas vezes com o Chrome aberto: o cabecalho
 * logo depois de um bloco livre virou FF (uma vez) ou zeros (outra) e a RAM
 * dali ate o fim (23 GB) sumiu ate o reboot. O alocador sozinho esta certo:
 * alguem escreve na memoria do hm depois de solta ou alem do fim. Aqui fica
 * um historico das ultimas operacoes (quem pegou e soltou o que, e de onde
 * veio a chamada) e a cadeia e conferida a cada soltura, busca, juncao, fim
 * de programa e conta (o [temp] conta a cada 10 s). Na primeira quebra o
 * serial ganha um relatorio "[mm] hm estragado" com o historico daquela
 * regiao. */
#define HM_HIST 1024u
struct hm_ev {
  uint64_t addr;  /* cabecalho do bloco */
  uint64_t size;
  uint64_t quem;  /* retorno de quem chamou hmalloc/hm_user_alloc/hfree/hm_user_free */
  uint32_t owner;
  uint32_t op;    /* 'A' pegou, 'L' soltou, 'D' solto no fim do dono */
};
static struct hm_ev hm_hist[HM_HIST];
static uint32_t hm_hist_n;       /* eventos desde o boot (indice = n % HM_HIST) */
static uint64_t hm_quem;         /* quem chamou a operacao em curso (sob o BKL) */
static uint64_t hm_bad_seen;     /* quebra ja relatada (uma vez por endereco) */
static uint32_t hm_bad_frees;    /* hfree de bloco invalido ja relatados */
const char* mod_pid_name(uint32_t pid); /* module.c */

#define HM_QUEM() (hm_quem = (uint64_t)(uintptr_t)__builtin_return_address(0))

static void hm_hex64(uint64_t v) {
  serial_hex32((uint32_t)(v >> 32));
  serial_hex32((uint32_t)v);
}

static void hm_owner_name(uint32_t owner) {
  serial_puts(owner == 0 ? "kernel" : owner == 0xFFFFFFEEu ? "estragado" : (owner >= 0xFFFFFF00u && owner <= 0xFFFFFF08u) ? "WINE-compartilhado" : mod_pid_name(owner));
}

static void hm_note(uint32_t op, const struct hm_hdr* h, uint64_t size, uint32_t owner) {
  struct hm_ev* e = &hm_hist[hm_hist_n % HM_HIST];
  e->addr = (uint64_t)(uintptr_t)h;
  e->size = size;
  e->quem = hm_quem;
  e->owner = owner;
  e->op = op;
  hm_hist_n++;
}

/* Operacoes do historico cujo bloco cobria [lo, hi), da mais nova para a
 * mais velha. */
static void hm_hist_near(uint64_t lo, uint64_t hi) {
  uint32_t k, shown = 0, n = hm_hist_n < HM_HIST ? hm_hist_n : HM_HIST;
  for (k = 0; k < n && shown < 40u; k++) {
    uint32_t seq = hm_hist_n - 1u - k;
    const struct hm_ev* e = &hm_hist[seq % HM_HIST];
    char op[2];
    if (e->addr >= hi || e->addr + e->size <= lo) continue;
    op[0] = (char)e->op;
    op[1] = 0;
    serial_puts("[mm]   #");
    serial_hex32(seq);
    serial_puts(" ");
    serial_puts(op);
    serial_puts(" bloco ");
    hm_hex64(e->addr);
    serial_puts(" tam ");
    hm_hex64(e->size);
    serial_puts(" dono ");
    serial_hex32(e->owner);
    serial_puts(" ");
    hm_owner_name(e->owner);
    serial_puts(" quem ");
    hm_hex64(e->quem);
    serial_puts("\n");
    shown++;
  }
  if (!shown) serial_puts("[mm]   (nada no historico perto dali)\n");
}

/* bad: onde devia haver um cabecalho e nao ha; prev: o ultimo bloco bom. */
static void hm_broken(const struct harena* a, const struct hm_hdr* prev, const struct hm_hdr* bad,
                      const char* onde) {
  uint64_t b = (uint64_t)(uintptr_t)bad, room = a->end - b;
  const uint8_t* raw = (const uint8_t*)bad;
  int i;
  if (b >= a->end || b == hm_bad_seen) return;
  hm_bad_seen = b;
  serial_puts("[mm] hm estragado (");
  serial_puts(onde);
  serial_puts(") em ");
  hm_hex64(b);
  serial_puts(", operacao ");
  serial_hex32(hm_hist_n);
  serial_puts(", quem ");
  hm_hex64(hm_quem);
  serial_puts("\n[mm]   bytes:");
  for (i = 0; i < 16 && (uint64_t)i < room; i++) {
    static const char hx[] = "0123456789ABCDEF";
    serial_putc(' ');
    serial_putc(hx[raw[i] >> 4]);
    serial_putc(hx[raw[i] & 15u]);
  }
  serial_puts("\n");
  if (prev) {
    serial_puts("[mm]   bloco de antes ");
    hm_hex64((uint64_t)(uintptr_t)prev);
    serial_puts(" tam ");
    hm_hex64(prev->size);
    serial_puts(prev->free ? " livre" : " usado, dono ");
    if (!prev->free) {
      serial_hex32(prev->owner);
      serial_puts(" ");
      hm_owner_name(prev->owner);
    }
    serial_puts("\n");
  }
  /* quem morou do bloco de antes ate o cabecalho estragado: o bloco de antes
   * costuma ser livre, juntado de varios soltos, e quem escreveu depois de
   * soltar (ou alem do fim) esta entre eles */
  serial_puts("[mm]   historico da regiao (bloco de antes ate o cabecalho estragado):\n");
  hm_hist_near(prev ? (uint64_t)(uintptr_t)prev : (b > 16u ? b - 16u : 0), b + 16u);
}

static void hm_add_arena(uint64_t s, uint64_t e) {
  uint32_t i;
  if (e <= s + UM_MIN_SIZE) return;
  /* Regioes vizinhas no E820 viram uma so. */
  for (i = 0; i < hm_count; ++i) {
    if (hm_arenas[i].end == s) {
      hm_arenas[i].end = e;
      return;
    }
  }
  if (hm_count >= HM_MAX_ARENAS) return;
  hm_arenas[hm_count].start = s;
  hm_arenas[hm_count].end = e;
  hm_count++;
}

/* Mapeia [s,e) (alinhados a 2 MB) na identidade; devolve 0 se nao conseguiu. */
static int hm_map(uint64_t* pdpt, uint64_t s, uint64_t e) {
  uint64_t a;
  for (a = s; a < e; a += HM_PAGE) {
    uint32_t gb = (uint32_t)(a / HM_GB);
    uint32_t idx = (uint32_t)((a % HM_GB) / HM_PAGE);
    uint64_t* pd;
    if (gb < HM_FIRST_GB || gb >= HM_MAX_GB) return 0;
    if (pdpt[gb] & 1u) {
      if (pdpt[gb] & 0x80u) continue;  /* pagina de 1 GB ja montada */
      pd = (uint64_t*)(uintptr_t)(pdpt[gb] & 0x000FFFFFFFFFF000ULL);
    } else {
      pd = hm_pd[gb - HM_FIRST_GB];
      pdpt[gb] = (uint64_t)(uintptr_t)pd | 3u;
    }
    if (!(pd[idx] & 1u)) pd[idx] = a | 0x83u;  /* P | RW | PS, write-back */
  }
  return 1;
}


/* ---- Tipo de cache da RAM acima de 4 GB ----
 * O PAT do kernel e WB, mas o tipo efetivo e o "pior" entre PAT e MTRR. Em
 * VM e sempre WB; num notebook o firmware pode deixar parte (ou tudo) acima
 * de 4 GB sem cobertura WB. Memoria UC/WT para o heap do Firefox (codigo JIT,
 * GC, wasm) deixa tudo dezenas de vezes mais lento: CPU0 a 100% e teclado e
 * mouse sem resposta. Aqui calculamos o tipo efetivo por pagina de 2 MB,
 * corrigimos pelo TOM2 da AMD quando o problema e o tipo padrao, e o que
 * continuar nao-WB fica fora das arenas. */
#define MT_UC 0u
#define MT_WC 1u
#define MT_WT 4u
#define MT_WP 5u
#define MT_WB 6u

static inline uint64_t mm_rdmsr(uint32_t msr) {
  uint32_t lo, hi;
  __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
  return ((uint64_t)hi << 32) | lo;
}
static inline void mm_wrmsr(uint32_t msr, uint64_t v) {
  __asm__ volatile("wrmsr" : : "c"(msr), "a"((uint32_t)v), "d"((uint32_t)(v >> 32)));
}
static inline void mm_cpuid(uint32_t leaf, uint32_t* a, uint32_t* b, uint32_t* c, uint32_t* d) {
  __asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(0));
}

static int mt_ok;            /* CPU tem MTRR */
static int mt_amd;           /* AMD: SYSCFG/TOM2 */
static uint64_t mt_physmask; /* bits de endereco fisico */
static uint32_t mt_vcnt;
static uint64_t mt_def;
static uint64_t mt_base[32], mt_mask[32];
static uint64_t mt_syscfg, mt_tom2;
/* Aplicado na BSP; os APs repetem em ap_cpu_setup (mm_mtrr_ap). */
static int mt_fix_tom2;
static uint64_t mt_fix_tom2_val;
static uint64_t mt_bytes[8];  /* bytes de RAM alta por tipo, antes da correcao */

static void mt_read(void) {
  uint32_t a, b, c, d, i;
  mt_ok = 0;
  mm_cpuid(0, &a, &b, &c, &d);
  mt_amd = (b == 0x68747541u); /* "Auth"enticAMD */
  mm_cpuid(1, &a, &b, &c, &d);
  if (!(d & (1u << 12))) return;
  /* Em VM o tipo efetivo e o do host (WB) e o KVM pode dar #GP nas MSRs da
   * AMD (SYSCFG/TOM2) - aqui ainda nao ha IDT: seria reset. */
  if (c & (1u << 31)) return;
  mm_cpuid(0x80000000u, &a, &b, &c, &d);
  if (a >= 0x80000008u) {
    mm_cpuid(0x80000008u, &a, &b, &c, &d);
    mt_physmask = ((a & 0xFFu) >= 64u) ? ~0ULL : ((1ULL << (a & 0xFFu)) - 1u);
  } else {
    mt_physmask = (1ULL << 36) - 1u;
  }
  mt_vcnt = (uint32_t)(mm_rdmsr(0xFE) & 0xFFu);
  if (mt_vcnt > 32u) mt_vcnt = 32u;
  mt_def = mm_rdmsr(0x2FF);
  for (i = 0; i < mt_vcnt; ++i) {
    mt_base[i] = mm_rdmsr(0x200u + 2u * i);
    mt_mask[i] = mm_rdmsr(0x201u + 2u * i);
  }
  if (mt_amd) {
    mt_syscfg = mm_rdmsr(0xC0010010u);
    mt_tom2 = (mt_syscfg & (1ULL << 21)) ? (mm_rdmsr(0xC001001Du) & 0x0000FFFFFF800000ULL) : 0;
  }
  mt_ok = 1;
}

/* Tipo efetivo do MTRR para o endereco a (>= 1 MB). */
static uint32_t mt_type(uint64_t a) {
  uint32_t i, t = 0xFFu;
  if (!mt_ok) return MT_WB;
  if (!(mt_def & (1u << 11))) return MT_UC; /* MTRRs desligados = UC */
  for (i = 0; i < mt_vcnt; ++i) {
    uint64_t m = mt_mask[i];
    uint32_t ty;
    if (!(m & (1u << 11))) continue;
    m &= mt_physmask & ~0xFFFULL;
    if ((a & m) != (mt_base[i] & m)) continue;
    ty = (uint32_t)(mt_base[i] & 0xFFu);
    if (t == 0xFFu) t = ty;
    else if (ty == MT_UC || t == MT_UC) t = MT_UC;
    else if ((ty == MT_WT && t == MT_WB) || (ty == MT_WB && t == MT_WT)) t = MT_WT;
    else if (ty != t) t = MT_UC; /* combinacao indefinida: trata como UC */
  }
  if (t != 0xFFu) return t;
  if (mt_amd && (mt_syscfg & (1ULL << 21)) && (mt_syscfg & (1ULL << 22)) && a >= 0x100000000ULL &&
      a < mt_tom2)
    return MT_WB;
  return (uint32_t)(mt_def & 0xFFu);
}

/* Pior tipo dentro de [a, a + HM_PAGE): confere inicio, fim e as bordas de
 * cada MTRR variavel (paginas de 2 MB; MTRRs tem granularidade de 4 KB). */
static uint32_t mt_type_2m(uint64_t a) {
  uint32_t t = mt_type(a), u = mt_type(a + HM_PAGE - 0x1000u);
  if (t != u) return MT_UC;
  return t;
}

/* Desliga o cache, troca, invalida (sequencia do manual para MTRR). */
static void mt_apply_tom2(uint64_t tom2) {
  uint64_t cr0, f;
  __asm__ volatile("pushfq; popq %0; cli" : "=r"(f) : : "memory");
  __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
  __asm__ volatile("mov %0, %%cr0" : : "r"((cr0 | (1ULL << 30)) & ~(1ULL << 29)) : "memory");
  __asm__ volatile("wbinvd" ::: "memory");
  mm_wrmsr(0xC001001Du, tom2);
  mm_wrmsr(0xC0010010u, mm_rdmsr(0xC0010010u) | (1ULL << 21) | (1ULL << 22));
  __asm__ volatile("wbinvd" ::: "memory");
  __asm__ volatile("mov %0, %%cr0" : : "r"(cr0) : "memory");
  if (f & 0x200) __asm__ volatile("sti" ::: "memory");
}

void mm_mtrr_ap(void) {
  if (mt_fix_tom2) mt_apply_tom2(mt_fix_tom2_val);
}

static void mt_count(uint64_t s, uint64_t e, uint64_t* by) {
  uint64_t a;
  for (a = s; a < e; a += HM_PAGE) by[mt_type_2m(a) & 7u] += HM_PAGE;
}

/* Chamado por hm_init antes de criar as arenas: le os MTRRs, registra na
 * serial quanto da RAM alta e WB/UC e, se o problema for o tipo padrao (AMD),
 * liga o TOM2 com WB. O que ainda nao for WB fica fora (hm_add_arena_wb). */
static void mt_prepare(const uint64_t* rs, const uint64_t* re, uint32_t n) {
  uint32_t i;
  uint64_t top = 0, by[8];
  int bad_default = 0, any_bad = 0;
  for (i = 0; i < 8; ++i) mt_bytes[i] = by[i] = 0;
  mt_read();
  if (!mt_ok) return;
  for (i = 0; i < n; ++i) {
    uint64_t a;
    if (re[i] > top) top = re[i];
    for (a = rs[i]; a < re[i]; a += HM_PAGE) {
      uint32_t t = mt_type_2m(a);
      mt_bytes[t & 7u] += HM_PAGE;
      if (t != MT_WB) {
        uint32_t k, hit = 0;
        any_bad = 1;
        for (k = 0; k < mt_vcnt; ++k) {
          uint64_t m = mt_mask[k];
          if (!(m & (1u << 11))) continue;
          m &= mt_physmask & ~0xFFFULL;
          if ((a & m) == (mt_base[k] & m)) hit = 1;
        }
        if (!hit) bad_default = 1; /* vem do tipo padrao, nao de um MTRR */
      }
    }
  }
  serial_puts("[mm] MTRR def=");
  serial_hex32((uint32_t)mt_def);
  serial_puts(" vcnt=");
  serial_hex32(mt_vcnt);
  if (mt_amd) {
    serial_puts(" SYSCFG=");
    serial_hex32((uint32_t)mt_syscfg);
    serial_puts(" TOM2=");
    serial_hex32((uint32_t)(mt_tom2 >> 20));
    serial_puts("MB");
  }
  serial_puts("\n[mm] RAM alta WB=");
  serial_hex32((uint32_t)(mt_bytes[MT_WB] >> 20));
  serial_puts("MB UC=");
  serial_hex32((uint32_t)(mt_bytes[MT_UC] >> 20));
  serial_puts("MB outros=");
  serial_hex32((uint32_t)((mt_bytes[MT_WC] + mt_bytes[MT_WT] + mt_bytes[MT_WP]) >> 20));
  serial_puts("MB\n");
  if (!any_bad) return;
  if (bad_default && mt_amd && top) {
    /* TOM2 cobre [4 GB, TOM2) com WB por padrao (granularidade 8 MB). */
    uint64_t t2 = (top + 0x7FFFFFULL) & ~0x7FFFFFULL;
    if (t2 < mt_tom2) t2 = mt_tom2;
    mt_fix_tom2_val = t2;
    mt_fix_tom2 = 1;
    mt_apply_tom2(t2);
    mt_read();
    for (i = 0; i < n; ++i) mt_count(rs[i], re[i], by);
    serial_puts("[mm] TOM2 -> WB: agora WB=");
    serial_hex32((uint32_t)(by[MT_WB] >> 20));
    serial_puts("MB\n");
  }
}

void mm_mtrr_info(uint64_t* wb, uint64_t* uc, uint64_t* other, int* fixed) {
  if (wb) *wb = mt_bytes[MT_WB];
  if (uc) *uc = mt_bytes[MT_UC];
  if (other) *other = mt_bytes[MT_WC] + mt_bytes[MT_WT] + mt_bytes[MT_WP];
  if (fixed) *fixed = mt_fix_tom2;
}

static void hm_add_arena_wb(uint64_t s, uint64_t e) {
  /* So as partes WB viram arena (o que sobrar fora de WB nao e usado). */
  uint64_t a = s, run = s;
  for (; a < e; a += HM_PAGE) {
    if (mt_type_2m(a) != MT_WB) {
      if (a > run) hm_add_arena(run, a);
      run = a + HM_PAGE;
    }
  }
  if (e > run) hm_add_arena(run, e);
}

static void hm_init(const struct BootInfo* bi) {
  const struct BootMemEntry* map;
  uint64_t cr3;
  uint64_t* pml4;
  uint64_t* pdpt;
  uint32_t i;
  uint64_t total = 0;

  hm_count = 0;
  map = bootinfo_mem_map(bi);
  if (!bi || !map || bi->mem_count == 0) return;
  __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
  pml4 = (uint64_t*)(uintptr_t)(cr3 & 0x000FFFFFFFFFF000ULL);
  if (!(pml4[0] & 1u)) return;
  pdpt = (uint64_t*)(uintptr_t)(pml4[0] & 0x000FFFFFFFFFF000ULL);

  {
    uint64_t rs[16], re[16];
    uint32_t n = 0;
    for (i = 0; i < bi->mem_count && n < 16; ++i) {
      uint64_t b = map[i].base;
      uint64_t e = b + map[i].length;
      if (map[i].type != BOOTINFO_MEM_USABLE || map[i].length == 0) continue;
      if (e < b) continue;
      if (b < 0x100000000ULL) b = 0x100000000ULL;
      if (e > (uint64_t)HM_MAX_GB * HM_GB) e = (uint64_t)HM_MAX_GB * HM_GB;
      b = (b + HM_PAGE - 1u) & ~(HM_PAGE - 1u);
      e &= ~(HM_PAGE - 1u);
      if (e <= b) continue;
      if (!hm_map(pdpt, b, e)) continue;
      /* janela alta dos EXEs x64 de base fixa 0x100000000 (vspace.h): fica
       * mapeada, mas fora das arenas. Cada processo que pede ve ali quadros
       * proprios; nenhum bloco do kernel pode morar nessa faixa. */
      if (b < VS_HI_END) b = VS_HI_END;
      if (e <= b) continue;
      rs[n] = b;
      re[n] = e;
      n++;
    }
    __asm__ volatile("mov %0, %%cr3" : : "r"(cr3) : "memory");
    mt_prepare(rs, re, n);
    for (i = 0; i < n; ++i) hm_add_arena_wb(rs[i], re[i]);
  }

  for (i = 0; i < hm_count; ++i) {
    struct hm_hdr* h = (struct hm_hdr*)(uintptr_t)hm_arenas[i].start;
    h->size = hm_arenas[i].end - hm_arenas[i].start;
    h->free = 1;
    h->owner = 0;
    total += h->size;
  }
  for (i = 0; i < HM_MAX_ARENAS; ++i) hm_rover[i] = 0;
  serial_puts("[mm] RAM acima de 4 GB: ");
  serial_hex32((uint32_t)(total >> 20));
  serial_puts(" MB em ");
  serial_hex32(hm_count);
  serial_puts(" regioes\n");
}

/* Cabecalho valido: dentro da arena, alinhado a 16, tamanho multiplo de 16 que
 * cabe ate o fim, free so 0 ou 1 (o alocador nunca grava outro valor; lixo
 * quase nunca passa nesse teste). */
static int hm_ok(const struct harena* a, const struct hm_hdr* h) {
  uint64_t p = (uint64_t)(uintptr_t)h;
  if (p < a->start || p >= a->end || (p & (MM_ALIGN - 1u))) return 0;
  if (h->size < sizeof(struct hm_hdr) || (h->size & (MM_ALIGN - 1u))) return 0;
  if (h->size > a->end - p) return 0;
  if (h->free > 1u) return 0;
  return 1;
}

/* ---- Conserto da cadeia ----
 * Em 04/12/2026 o cabecalho de um bloco de 4 MB do Claude Desktop virou lixo
 * e os 30 GB dali ate o fim sumiram: o fim do programa (hm_free_owner), o
 * LIMPA, a busca e o TOP param no primeiro cabecalho ruim. Agora, ao achar um,
 * o kernel anda para a frente de 16 em 16 bytes ate um cabecalho cuja cadeia
 * chegue ao fim da arena e grava no lugar do ruim um bloco que vai ate ali.
 * O dono desse bloco vem do historico (se a ultima operacao naquele endereco
 * foi 'A'); senao ele fica em quarentena (HM_OWNER_BAD), usado para sempre.
 * Perde-se so o bloco atingido. Para nao confundir a busca, a juncao apaga o
 * cabecalho do bloco engolido (sem cabecalhos velhos validos no meio). */
#define HM_OWNER_BAD 0xFFFFFFEEu
#define HM_CHAIN_MIN 64u  /* cabecalhos bons seguidos que bastam sem chegar ao fim */
static uint32_t hm_fixes;

static int hm_chain_ok(const struct harena* a, const struct hm_hdr* h) {
  uint32_t n = 0;
  while (hm_ok(a, h)) {
    h = (const struct hm_hdr*)((const uint8_t*)h + h->size);
    if ((uint64_t)(uintptr_t)h == a->end) return 1;
    if (++n >= HM_CHAIN_MIN) return 1;
  }
  return 0;
}

/* Dono pela ultima operacao no endereco; HM_OWNER_BAD se ela nao e 'A' ou
 * se saiu do historico. */
static uint32_t hm_hist_owner(uint64_t addr, uint64_t size) {
  uint32_t k, n = hm_hist_n < HM_HIST ? hm_hist_n : HM_HIST;
  for (k = 0; k < n; k++) {
    const struct hm_ev* e = &hm_hist[(hm_hist_n - 1u - k) % HM_HIST];
    if (e->addr != addr) continue;
    return e->op == 'A' && e->size == size ? e->owner : HM_OWNER_BAD;
  }
  return HM_OWNER_BAD;
}

/* bad: onde devia haver um cabecalho (prev + prev->size). Devolve 1 se a cadeia
 * foi refeita ali. */
static int hm_fix(const struct harena* a, const struct hm_hdr* prev, struct hm_hdr* bad,
                  const char* onde) {
  uint64_t b = (uint64_t)(uintptr_t)bad, c;
  uint32_t owner;
  if (b < a->start || b >= a->end || (b & (MM_ALIGN - 1u))) return 0;
  if (a->end - b < 2u * sizeof(struct hm_hdr)) return 0;
  hm_broken(a, prev, bad, onde);
  for (c = b + MM_ALIGN; c + sizeof(struct hm_hdr) <= a->end; c += MM_ALIGN)
    if (hm_chain_ok(a, (const struct hm_hdr*)(uintptr_t)c)) break;
  if (c + sizeof(struct hm_hdr) > a->end) c = a->end; /* lixo ate o fim: um bloco so */
  owner = hm_hist_owner(b, c - b);
  bad->size = c - b;
  bad->free = 0;
  bad->owner = owner;
  hm_fixes++;
  serial_puts("[mm] cadeia consertada em ");
  hm_hex64(b);
  serial_puts(": bloco de ");
  serial_hex32((uint32_t)((c - b) >> 10));
  serial_puts(" KB, dono ");
  serial_hex32(owner);
  serial_puts(" ");
  hm_owner_name(owner);
  serial_puts(owner == HM_OWNER_BAD ? " (quarentena)\n" : " (pelo historico)\n");
  return 1;
}

/* hm_ok para quem percorre a cadeia: no fim da arena devolve 0; num cabecalho
 * ruim conserta e segue. */
static int hm_okr(const struct harena* a, const struct hm_hdr* prev, struct hm_hdr* h,
                  const char* onde) {
  if (hm_ok(a, h)) return 1;
  if ((uint64_t)(uintptr_t)h >= a->end) return 0;
  return hm_fix(a, prev, h, onde) && hm_ok(a, h);
}

static void hm_merge(uint32_t ai, struct hm_hdr* h) {
  const struct harena* a = &hm_arenas[ai];
  for (;;) {
    struct hm_hdr* nxt = (struct hm_hdr*)((uint8_t*)h + h->size);
    if ((uint64_t)(uintptr_t)nxt >= a->end) return;
    if (!hm_okr(a, h, nxt, "juntar")) return;
    if (!nxt->free) return;
    if (hm_rover[ai] == nxt) hm_rover[ai] = h;
    h->size += nxt->size;
    /* cabecalho engolido: apagado, para o conserto nao toma-lo por bom */
    nxt->size = 0;
    nxt->free = 0x5EADu;
    nxt->owner = 0;
  }
}

int hm_ready(void) { return hm_count != 0; }

/* Janela das imagens x64 de base fixa: EXE sem relocacoes com a base padrao
 * do link x64 (0x140000000, 5 GB) so roda ali (k_hmalloc_at, WINE.DLL). Os
 * pedidos comuns pulam a janela enquanto houver RAM fora dela; com a RAM
 * apertada ela tambem e usada. */
#define HM_WIN_START 0x140000000ULL
#define HM_WIN_END   0x150000000ULL

/* Tenta o bloco livre h: payload alinhado a align e >= lo. A sobra da frente
 * (se houver) vira um bloco livre proprio; a de tras tambem. avoid: o bloco
 * entregue nao toca a janela das imagens de base fixa. */
static void* hm_take(uint32_t ai, struct hm_hdr* h, uint64_t nbytes, uint64_t align,
                     uint32_t owner, uint64_t lo, int avoid) {
  uint64_t base = (uint64_t)(uintptr_t)h;
  uint64_t pay = base + sizeof(struct hm_hdr);
  uint64_t need;
  uint64_t lead;
  int pass;
  need = (nbytes + sizeof(struct hm_hdr) + (MM_ALIGN - 1u)) & ~(uint64_t)(MM_ALIGN - 1u);
  if (need < nbytes) return 0;
  if (pay < lo) pay = lo;
  for (pass = 0; pass < 2; pass++) {
    pay = (pay + align - 1u) & ~(align - 1u);
    lead = pay - sizeof(struct hm_hdr) - base;
    /* Folga pequena demais para um bloco livre: empurra para o proximo
     * alinhamento. */
    while (lead != 0 && lead < sizeof(struct hm_hdr) + MM_ALIGN) {
      pay += align;
      lead += align;
    }
    if (!avoid || base + lead >= HM_WIN_END || base + lead + need <= HM_WIN_START) break;
    if (pass) return 0;
    pay = HM_WIN_END + sizeof(struct hm_hdr); /* depois da janela */
  }
  if (lead + need < lead || h->size < lead + need) return 0;
  if (lead) {
    struct hm_hdr* nh = (struct hm_hdr*)(uintptr_t)(base + lead);
    nh->size = h->size - lead;
    nh->free = 1;
    nh->owner = 0;
    h->size = lead; /* continua livre */
    h = nh;
  }
  {
    uint64_t rest = h->size - need;
    if (rest >= sizeof(struct hm_hdr) + MM_ALIGN) {
      struct hm_hdr* nxt = (struct hm_hdr*)((uint8_t*)h + need);
      nxt->size = rest;
      nxt->free = 1;
      nxt->owner = 0;
      h->size = need;
      hm_rover[ai] = nxt;
    } else {
      hm_rover[ai] = h;
    }
  }
  h->free = 0;
  h->owner = owner;
  hm_note('A', h, h->size, owner);
  return (uint8_t*)h + sizeof(struct hm_hdr);
}

static void* hm_alloc_pass(uint64_t nbytes, uint64_t align, uint32_t owner, int avoid) {
  uint32_t i;
  for (i = 0; i < hm_count; ++i) {
    const struct harena* a = &hm_arenas[i];
    struct hm_hdr* first = (struct hm_hdr*)(uintptr_t)a->start;
    struct hm_hdr* r = hm_rover[i];
    struct hm_hdr* h;
    struct hm_hdr* prev = 0;
    void* p;
    if (!r || !hm_ok(a, r)) r = first;
    /* Do rover ate o fim, depois do inicio ate o rover. */
    for (h = r; hm_okr(a, prev, h, "busca"); prev = h, h = (struct hm_hdr*)((uint8_t*)h + h->size)) {
      if (!h->free) continue;
      hm_merge(i, h);
      if ((p = hm_take(i, h, nbytes, align, owner, 0, avoid)) != 0) return p;
    }
    if (prev) hm_broken(a, prev, h, "busca"); /* parou antes do fim (no fim nao relata) */
    if (r == first) continue;
    prev = 0;
    for (h = first; h != r && hm_okr(a, prev, h, "busca"); prev = h, h = (struct hm_hdr*)((uint8_t*)h + h->size)) {
      if (!h->free) continue;
      hm_merge(i, h);
      if ((p = hm_take(i, h, nbytes, align, owner, 0, avoid)) != 0) return p;
    }
    if (h != r) hm_broken(a, prev, h, "busca");
  }
  return 0;
}

static void* hm_alloc(uint64_t nbytes, uint64_t align, uint32_t owner) {
  void* p;
  if (nbytes == 0) return 0;
  if (align < MM_ALIGN) align = MM_ALIGN;
  if (align & (align - 1u)) return 0;
  p = hm_alloc_pass(nbytes, align, owner, 1);
  return p ? p : hm_alloc_pass(nbytes, align, owner, 0);
}

/* Bloco que comeca exatamente em addr (imagem de base fixa), ou 0 se ali ja
 * ha dono ou nao ha RAM. */
static void* hm_alloc_at(uint64_t addr, uint64_t nbytes, uint32_t owner) {
  uint64_t hdr = addr - sizeof(struct hm_hdr);
  uint32_t i;
  if (nbytes == 0 || (addr & (MM_ALIGN - 1u)) || addr < sizeof(struct hm_hdr)) return 0;
  for (i = 0; i < hm_count; ++i) {
    const struct harena* a = &hm_arenas[i];
    struct hm_hdr* h = (struct hm_hdr*)(uintptr_t)a->start;
    struct hm_hdr* prev = 0;
    if (hdr < a->start || hdr >= a->end) continue;
    while (hm_okr(a, prev, h, "busca fixa")) {
      uint64_t b = (uint64_t)(uintptr_t)h;
      if (b + h->size > hdr) {
        uint64_t lead = hdr - b;
        void* p;
        if (!h->free) return 0;
        hm_merge(i, h);
        if (lead != 0 && lead < sizeof(struct hm_hdr) + MM_ALIGN) return 0;
        p = hm_take(i, h, nbytes, MM_ALIGN, owner, addr, 0);
        return (uint64_t)(uintptr_t)p == addr ? p : 0;
      }
      prev = h;
      h = (struct hm_hdr*)((uint8_t*)h + h->size);
    }
    return 0;
  }
  return 0;
}

void* hmalloc(uint64_t nbytes) {
  HM_QUEM();
  return hm_alloc(nbytes, MM_ALIGN, 0);
}

/* Devolve o tamanho do bloco solto (0 se ptr nao e um bloco usado daqui). */
static uint64_t hm_release(void* ptr) {
  uint32_t i;
  uint64_t p;
  if (!ptr) return 0;
  p = (uint64_t)(uintptr_t)ptr - sizeof(struct hm_hdr);
  for (i = 0; i < hm_count; ++i) {
    const struct harena* a = &hm_arenas[i];
    struct hm_hdr* h = (struct hm_hdr*)(uintptr_t)p;
    struct hm_hdr* nxt;
    uint64_t sz;
    if (p < a->start || p >= a->end) continue;
    if (!hm_ok(a, h) || h->free) {
      /* soltura dupla ou ponteiro que nao e de bloco: o proprio cabecalho
       * pode ter sido pisado. Os primeiros vao para o serial. */
      if (hm_bad_frees++ < 20u) {
        serial_puts("[mm] hfree de bloco invalido ou ja solto ");
        hm_hex64(p);
        serial_puts(" quem ");
        hm_hex64(hm_quem);
        serial_puts(hm_ok(a, h) ? " (ja livre)\n" : " (cabecalho estragado)\n");
      }
      return 0;
    }
    /* o vizinho de depois ainda e um cabecalho? Aqui o bloco ainda tem dono:
     * se ele escreveu alem do fim, o relatorio diz quem. */
    nxt = (struct hm_hdr*)((uint8_t*)h + h->size);
    if ((uint64_t)(uintptr_t)nxt < a->end) (void)hm_okr(a, h, nxt, "hfree, vizinho");
    sz = h->size;
    hm_note('L', h, sz, h->owner);
    h->free = 1;
    h->owner = 0;
    hm_merge(i, h);
    return sz;
  }
  return 0;
}

void hfree(void* ptr) {
  HM_QUEM();
  (void)hm_release(ptr);
}

/* ---- RAM acima de 4 GB para programas (64 bits: Firefox) ----
 * Teto = hm_user_pct% de toda a RAM do PC (abaixo + acima de 4 GB), limitado
 * ao que existe acima de 4 GB. O kernel quase nao usa essa RAM (so o Z:), entao
 * o teto fica de fato disponivel para o programa. SET HIMEM=<pct> muda. */
static uint64_t hm_total_ram(void) {
  uint64_t t = 0;
  uint32_t i;
  for (i = 0; i < hm_count; ++i) t += hm_arenas[i].end - hm_arenas[i].start;
  if (high.ready) t += high.end - high.start;
  return t;
}

static void hm_quota_update(void) {
  uint64_t q = 0;
  uint32_t i;
  uint64_t hi = 0;
  for (i = 0; i < hm_count; ++i) hi += hm_arenas[i].end - hm_arenas[i].start;
  if (hm_user_pct) q = hm_total_ram() / 100u * hm_user_pct;
  if (q > hi) q = hi;
  hm_user_quota = q;
}

void hm_set_user_pct(uint32_t pct) {
  if (pct > 95u) pct = 95u;
  hm_user_pct = pct;
  hm_quota_update();
}

void* hm_user_alloc(uint64_t nbytes, uint64_t align, uint32_t owner) {
  void* p;
  uint64_t need = (nbytes + sizeof(struct hm_hdr) + (MM_ALIGN - 1u)) & ~(uint64_t)(MM_ALIGN - 1u);
  HM_QUEM();
  if (!hm_count || need < nbytes) return 0;
  if (hm_user_used + need > hm_user_quota) return 0;
  p = hm_alloc(nbytes, align, owner ? owner : 1u);
  if (p) hm_user_used += ((struct hm_hdr*)((uint8_t*)p - sizeof(struct hm_hdr)))->size;
  return p;
}

void* hm_user_alloc_at(uint64_t addr, uint64_t nbytes, uint32_t owner) {
  void* p;
  uint64_t need = (nbytes + sizeof(struct hm_hdr) + (MM_ALIGN - 1u)) & ~(uint64_t)(MM_ALIGN - 1u);
  HM_QUEM();
  if (!hm_count || need < nbytes) return 0;
  if (hm_user_used + need > hm_user_quota) return 0;
  p = hm_alloc_at(addr, nbytes, owner ? owner : 1u);
  if (p) hm_user_used += ((struct hm_hdr*)((uint8_t*)p - sizeof(struct hm_hdr)))->size;
  return p;
}

void hm_user_free(void* ptr) {
  uint64_t sz;
  HM_QUEM();
  sz = hm_release(ptr);
  if (sz <= hm_user_used) hm_user_used -= sz;
  else hm_user_used = 0;
}

/* Fim do programa: solta o que ele pegou acima de 4 GB. */
void hm_free_owner(uint32_t owner) {
  uint32_t i;
  if (owner == 0) return;
  HM_QUEM();
  for (i = 0; i < hm_count; ++i) {
    const struct harena* a = &hm_arenas[i];
    struct hm_hdr* h = (struct hm_hdr*)(uintptr_t)a->start;
    struct hm_hdr* prev = 0;
    while (hm_okr(a, prev, h, "fim do dono")) {
      if (!h->free && h->owner == owner) {
        if (h->size <= hm_user_used) hm_user_used -= h->size;
        else hm_user_used = 0;
        hm_note('D', h, h->size, owner);
        h->free = 1;
        h->owner = 0;
        hm_merge(i, h);
      }
      prev = h;
      h = (struct hm_hdr*)((uint8_t*)h + h->size);
    }
    hm_broken(a, prev, h, "fim do dono"); /* no fim da arena nao relata */
  }
}

void hm_user_info(uint64_t* quota, uint64_t* used, uint64_t* total_ram) {
  if (quota) *quota = hm_user_quota;
  if (used) *used = hm_user_used;
  if (total_ram) *total_ram = hm_total_ram();
}

void hm_stats(uint64_t* total, uint64_t* used, uint64_t* free_bytes, uint64_t* largest) {
  uint64_t t = 0, u = 0, f = 0, big = 0;
  uint32_t i;
  for (i = 0; i < hm_count; ++i) {
    const struct harena* a = &hm_arenas[i];
    struct hm_hdr* h = (struct hm_hdr*)(uintptr_t)a->start;
    struct hm_hdr* prev = 0;
    t += a->end - a->start;
    while (hm_okr(a, prev, h, "conta")) {
      if (h->free) {
        f += h->size;
        if (h->size > big) big = h->size;
      } else {
        u += h->size;
      }
      prev = h;
      h = (struct hm_hdr*)((uint8_t*)h + h->size);
    }
    hm_broken(a, prev, h, "conta"); /* o [temp] conta a cada 10 s */
  }
  if (total) *total = t;
  if (used) *used = u;
  if (free_bytes) *free_bytes = f;
  if (largest) *largest = big;
}

uint32_t hm_regions(void) { return hm_count; }
uint64_t hm_region_start(uint32_t i) { return i < hm_count ? hm_arenas[i].start : 0; }
uint64_t hm_region_end(uint32_t i) { return i < hm_count ? hm_arenas[i].end : 0; }

void mm_init(void) {
  const struct BootInfo* bi = bootinfo_get();
  const struct BootMemEntry* map;
  uint32_t kend = kernel_reserved_end(bi);
  uint32_t start;
  uint32_t i;

  low.ready = 0;
  high.ready = 0;

  if (kend < UM_START) kend = UM_START;
  start = (kend + UM_ALIGN_BIG - 1u) & ~(UM_ALIGN_BIG - 1u);

  map = bootinfo_mem_map(bi);
  if (bi && map && bi->mem_count != 0) {
    /* A maior regiao livre ate UM_MAP_MAX: firmwares de notebook deixam
     * buracos reservados que cortariam a primeira regiao. */
    uint64_t best_s = 0, best_e = 0;
    for (i = 0; i < bi->mem_count; ++i) {
      uint64_t b = map[i].base;
      uint64_t len = map[i].length;
      uint64_t e;
      uint64_t s;
      if (map[i].type != BOOTINFO_MEM_USABLE || len == 0) continue;
      if (b > 0xFFFFFFFFULL) continue;
      e = b + len;
      if (e < b) e = 0x100000000ULL;
      if (e > UM_MAP_MAX) e = UM_MAP_MAX;
      if (e <= start) continue;
      s = (b > start) ? b : start;
      s = (s + UM_ALIGN_BIG - 1u) & ~(uint64_t)(UM_ALIGN_BIG - 1u);
      if (e > s + UM_MIN_SIZE && e - s > best_e - best_s) {
        best_s = s;
        best_e = e;
      }
    }
    if (best_e) arena_init(&high, (uint32_t)best_s, (uint32_t)best_e);
    /* A arena baixa e fixa; so a habilitamos se o E820 disser que e RAM. */
    if (kend >= MM_HEAP_END && range_usable(bi, MM_HEAP_START, MM_HEAP_END))
      arena_init(&low, MM_HEAP_START, MM_HEAP_END);
    hm_init(bi);
    hm_quota_update();
  } else {
    uint32_t top = probe_ram_end(start);
    if (top >= start + UM_MIN_SIZE)
      arena_init(&high, start, top);
    if (top >= MM_HEAP_END && kend >= MM_HEAP_END)
      arena_init(&low, MM_HEAP_START, MM_HEAP_END);
  }
}

int mm_ready(void) { return low.ready; }
uint32_t mm_heap_start(void) { return MM_HEAP_START; }
uint32_t mm_heap_end(void) { return MM_HEAP_END; }

static int bin_of(uint32_t size) {
  int b = 31 - __builtin_clz(size) - 5;
  if (b < 0) b = 0;
  if (b >= MM_NBIN) b = MM_NBIN - 1;
  return b;
}

static struct mm_free* fb(uint32_t addr) { return (struct mm_free*)addr; }

static void fl_insert(struct arena* a, struct mm_hdr* h) {
  int b = bin_of(h->size);
  struct mm_free* f = (struct mm_free*)h;
  f->prv = 0;
  f->next = a->bin[b];
  if (f->next) fb(f->next)->prv = (uint32_t)h;
  a->bin[b] = (uint32_t)h;
  a->livre += h->size;
}

static int link_ok(const struct arena* a, uint32_t x);
static void arena_rebuild(struct arena* a);

/* Elo ruim visto ao tirar um bloco da lista: alguem escreveu num bloco livre
 * (depois do free). Em 26/11/2026 o prv de um livre da arena alta virou 1 e o
 * fl_remove escreveu em 0x11: #PF em arena_alloc (CRASH.LOG, WINE.DLL na
 * pilha, duas vezes no build 68). Agora cada elo e conferido; ruim, nao se
 * escreve por ele, o log mostra o bloco e a operacao termina refazendo as
 * listas pela sequencia fisica (fl_conserta). */
static int fl_ruim;

static void fl_ruim_log(const struct mm_hdr* h, const char* qual, uint32_t elo) {
  const uint32_t* w = (const uint32_t*)((uint32_t)h + (uint32_t)sizeof(struct mm_hdr));
  fl_ruim = 1;
  serial_puts("[mm] elo ");
  serial_puts(qual);
  serial_puts(" ruim ao tirar o livre ");
  serial_hex32((uint32_t)h);
  serial_puts(" tam ");
  serial_hex32(h->size);
  serial_puts(" elo ");
  serial_hex32(elo);
  serial_puts(" dados ");
  serial_hex32(w[0]);
  serial_puts(" ");
  serial_hex32(w[1]);
  serial_puts(" ");
  serial_hex32(w[2]);
  serial_puts(" ");
  serial_hex32(w[3]);
  serial_puts("\n");
}

/* Fim de uma operacao que tirou blocos da lista: elo ruim, listas de novo. */
static void fl_conserta(struct arena* a) {
  if (!fl_ruim) return;
  fl_ruim = 0;
  serial_puts("[mm] listas de livres refeitas\n");
  arena_rebuild(a);
}

/* Antes de mudar h->size: a lista e escolhida pelo tamanho. Numa lista sa,
 * o de tras aponta para h, o da frente volta para h e so a cabeca tem prv 0. */
static void fl_remove(struct arena* a, struct mm_hdr* h) {
  struct mm_free* f = (struct mm_free*)h;
  int b = bin_of(h->size);
  a->livre -= h->size;
  if (f->prv) {
    if (link_ok(a, f->prv) && fb(f->prv)->next == (uint32_t)h) fb(f->prv)->next = f->next;
    else fl_ruim_log(h, "prv", f->prv);
  } else if (a->bin[b] == (uint32_t)h) {
    a->bin[b] = f->next;
  } else {
    fl_ruim_log(h, "cabeca", a->bin[b]);
  }
  if (f->next) {
    if (link_ok(a, f->next) && fb(f->next)->prv == (uint32_t)h) fb(f->next)->prv = f->prv;
    else fl_ruim_log(h, "next", f->next);
  }
}

static struct mm_hdr* next_blk(const struct arena* a, struct mm_hdr* h) {
  uint32_t n = (uint32_t)h + h->size;
  return n < a->end ? blk_at(n) : 0;
}

static struct mm_hdr* prev_blk(const struct arena* a, struct mm_hdr* h) {
  uint32_t p;
  if (!h->prev || h->prev > (uint32_t)h - a->start) return 0;
  p = (uint32_t)h - h->prev;
  return blk_at(p);
}

static void fix_next_prev(const struct arena* a, struct mm_hdr* h) {
  struct mm_hdr* n = next_blk(a, h);
  if (n) n->prev = h->size;
}

/* Cabecalho que parece de verdade: cabe na arena, free 0 ou 1, e o seguinte
 * (se houver) tambem cabe e guarda o tamanho deste no prev. */
static int hdr_encadeia(const struct arena* a, uint32_t q) {
  struct mm_hdr* h = blk_at(q);
  struct mm_hdr* n;
  if (!range_ok(a, h) || h->free > 1u || (h->size & (MM_ALIGN - 1u))) return 0;
  if (q + h->size == a->end) return 1;
  n = blk_at(q + h->size);
  return range_ok(a, n) && n->free <= 1u && n->prev == h->size;
}

/* Cabecalho estragado em p (dentro da arena): procura adiante o proximo que
 * encadeia e marca [p, q) como um bloco ocupado sem dono que ninguem solta.
 * Antes o arena_rebuild parava em p e tudo dali ao fim sumia das listas: em
 * 03/12/2026 (build 331), depois de o Firefox cair, a arena baixa perdeu
 * ~800 MB ate o reboot e o app do Claude nao abria mais. 0 = nada adiante. */
static struct mm_hdr* rebuild_pula(struct arena* a, uint32_t p) {
  uint32_t q;
  struct mm_hdr* h = blk_at(p);
  for (q = p + MM_ALIGN; q < a->end; q += MM_ALIGN)
    if (hdr_encadeia(a, q)) break;
  if (q >= a->end) q = a->end;
  if (q - p < (uint32_t)sizeof(struct mm_hdr)) return 0;
  h->size = q - p;
  h->free = 0;
  h->owner = MM_OWNER_PERDIDO;
  serial_puts("[mm] rebuild: cabecalho estragado em ");
  serial_hex32(p);
  serial_puts(", pulou ");
  serial_hex32(q - p);
  serial_puts(" bytes ate ");
  serial_hex32(q);
  serial_puts("\n");
  return h;
}

/* Refaz prev e as listas a partir da sequencia fisica, juntando livres
 * vizinhos. Para ufree_owner e para quando um elo de lista sai da arena (um
 * programa escreveu alem do bloco dele, dentro de um bloco livre). */
static void arena_rebuild(struct arena* a) {
  struct mm_hdr* h;
  uint32_t prev = 0;
  int i;
  for (i = 0; i < MM_NBIN; i++) a->bin[i] = 0;
  a->livre = 0;
  h = blk_at(a->start);
  while ((uint32_t)h < a->end) {
    if (!range_ok(a, h) || h->free > 1u) {
      h = rebuild_pula(a, (uint32_t)h);
      if (!h) break;
    }
    h->prev = prev;
    if (h->free) {
      struct mm_hdr* n;
      while ((n = next_blk(a, h)) && hdr_encadeia(a, (uint32_t)n) && n->free == 1u) h->size += n->size;
      h->free = 1;
      h->owner = 0;
      fl_insert(a, h);
    }
    prev = h->size;
    h = blk_at((uint32_t)h + h->size);
  }
}

static int link_ok(const struct arena* a, uint32_t x) {
  struct mm_hdr* h = blk_at(x);
  return x >= a->start && x < a->end && !(x & (MM_ALIGN - 1u)) && range_ok(a, h) && h->free == 1;
}

/* Bloco livre (fora da lista): junta com os vizinhos e entra na lista. */
static struct mm_hdr* coalesce(struct arena* a, struct mm_hdr* h) {
  struct mm_hdr* n = next_blk(a, h);
  struct mm_hdr* p;
  if (n && range_ok(a, n) && n->free) {
    fl_remove(a, n);
    h->size += n->size;
  }
  p = prev_blk(a, h);
  if (p && range_ok(a, p) && p->free) {
    fl_remove(a, p);
    p->size += h->size;
    h = p;
  }
  h->free = 1;
  h->owner = 0;
  fix_next_prev(a, h);
  fl_insert(a, h);
  return h;
}

/* h ocupado com size >= need: a sobra (se der um bloco) volta livre. O vizinho
 * seguinte de um bloco que estava livre nunca e livre. */
static void split(struct arena* a, struct mm_hdr* h, uint32_t need) {
  uint32_t rest = h->size - need;
  if (rest >= MM_MIN_BLK) {
    struct mm_hdr* t = blk_at((uint32_t)h + need);
    t->size = rest;
    t->free = 1;
    t->owner = 0;
    t->prev = need;
    h->size = need;
    fix_next_prev(a, t);
    fl_insert(a, t);
  } else {
    fix_next_prev(a, h);
  }
}

static uint32_t blk_need(uint32_t nbytes) {
  uint32_t need = align_up(nbytes + (uint32_t)sizeof(struct mm_hdr));
  if (need < nbytes) return 0;
  return need < MM_MIN_BLK ? MM_MIN_BLK : need;
}

/* Primeiro livre que cabe, da lista do tamanho para cima. */
static struct mm_hdr* find_fit(struct arena* a, uint32_t need) {
  int b, tries;
  for (tries = 0; tries < 2; tries++) {
    int bad = 0;
    uint32_t holder = 0, badx = 0;
    for (b = bin_of(need); b < MM_NBIN && !bad; b++) {
      uint32_t x, px = 0;
      for (x = a->bin[b]; x; px = x, x = fb(x)->next) {
        if (!link_ok(a, x)) {
          bad = 1;
          holder = px;
          badx = x;
          break;
        }
        if (blk_at(x)->size >= need) return blk_at(x);
      }
    }
    if (!bad) return 0;
    serial_puts("[mm] lista de livres corrompida: refazendo\n");
    /* Quem estragou: o bloco livre cujo elo ficou ruim (escrita depois do
     * free) ou o bloco ocupado logo antes dele (escrita alem do fim). */
    serial_puts("[mm]   elo ruim ");
    serial_hex32(badx);
    if (holder) {
      struct mm_hdr* hh = blk_at(holder);
      struct mm_hdr* pv = prev_blk(a, hh);
      const uint32_t* w = (const uint32_t*)(uintptr_t)(holder + (uint32_t)sizeof(struct mm_hdr));
      serial_puts(" no livre ");
      serial_hex32(holder);
      serial_puts(" tam ");
      serial_hex32(hh->size);
      serial_puts(" dados ");
      serial_hex32(w[0]);
      serial_puts(" ");
      serial_hex32(w[1]);
      serial_puts(" ");
      serial_hex32(w[2]);
      serial_puts(" ");
      serial_hex32(w[3]);
      if (pv && range_ok(a, pv)) {
        serial_puts(" | antes: bloco ");
        serial_hex32((uint32_t)(uintptr_t)pv);
        serial_puts(" tam ");
        serial_hex32(pv->size);
        serial_puts(" dono ");
        serial_hex32(pv->owner);
        serial_puts(pv->free ? " livre" : " ocupado");
      }
    } else {
      serial_puts(" (cabeca da lista)");
    }
    /* cabecalho em x e o bloco que fisicamente cobre x-1 (andando a arena
     * desde o inicio: o prev de x pode estar estragado) */
    if (badx >= a->start && badx < a->end) {
      const uint32_t* hw = (const uint32_t*)(uintptr_t)badx;
      struct mm_hdr* h = blk_at(a->start);
      struct mm_hdr* last = 0;
      serial_puts(" | em x: ");
      serial_hex32(hw[0]);
      serial_puts(" ");
      serial_hex32(hw[1]);
      serial_puts(" ");
      serial_hex32(hw[2]);
      serial_puts(" ");
      serial_hex32(hw[3]);
      while (range_ok(a, h) && (uint32_t)(uintptr_t)h < badx) {
        last = h;
        h = blk_at((uint32_t)(uintptr_t)h + h->size);
      }
      if (last) {
        serial_puts(" | bloco antes ");
        serial_hex32((uint32_t)(uintptr_t)last);
        serial_puts(" tam ");
        serial_hex32(last->size);
        serial_puts(" dono ");
        serial_hex32(last->owner);
        serial_puts(last->free ? " livre" : " ocupado");
        serial_puts((uint32_t)(uintptr_t)last + last->size == badx ? " (encostado)" : " (NAO encosta: x no meio)");
      }
    }
    serial_puts("\n");
    arena_rebuild(a);
  }
  return 0;
}

/* ---------- memoria baixa para programas Windows de 32 bits ----------
 * O Windows da a um EXE de 32 bits sem LARGEADDRESSAWARE enderecos abaixo de
 * 2 GB, e os heaps ficam bem embaixo. Programas Delphi com {$Q+} somam
 * ponteiros como Integer: o IBObjects do IBOConsole fazia A + B - C com dois
 * ponteiros 0xB... e dava "Integer overflow" ao abrir os dados de uma tabela
 * (05/12/2026). A arena alta comeca em ~160 MB, mas o find_fit devolve o
 * primeiro da lista, em qualquer lugar. Para o dono marcado (k_mem_low, do
 * WINE32) cada pedido tenta abaixo de 1 GB, depois de 2 GB e so entao em
 * qualquer lugar. fail[] lembra o menor pedido que nao coube em cada faixa
 * ate o proximo free abaixo de 2 GB (low_epoch), para nao andar as listas
 * inteiras a cada malloc com a faixa cheia. */
#define LOWPREF_MAX 16
static struct {
  uint32_t owner, epoch, fail[2];
} lowpref[LOWPREF_MAX];
static uint32_t low_epoch = 1;
static const uint32_t low_tier[2] = {0x40000000u, 0x80000000u};

static int lowpref_of(uint32_t owner) {
  int i;
  if (!owner) return -1;
  for (i = 0; i < LOWPREF_MAX; i++)
    if (lowpref[i].owner == owner) return i;
  return -1;
}

/* on = 1 liga para o dono, 0 desliga. 1 = feito. */
int um_low_pref(uint32_t owner, int on) {
  int i = lowpref_of(owner);
  if (!owner) return 0;
  if (!on) {
    if (i >= 0) lowpref[i].owner = 0;
    return 1;
  }
  if (i >= 0) return 1;
  for (i = 0; i < LOWPREF_MAX; i++)
    if (!lowpref[i].owner) {
      lowpref[i].owner = owner;
      lowpref[i].epoch = 0;
      return 1;
    }
  return 0;
}

static int fl_check_from(struct arena* a, uint32_t need);

/* primeiro livre que cabe inteiro abaixo de lim */
static struct mm_hdr* fit_below(struct arena* a, uint32_t need, uint32_t lim) {
  int b;
  for (b = bin_of(need); b < MM_NBIN; b++) {
    uint32_t x;
    for (x = a->bin[b]; x; x = fb(x)->next)
      if (blk_at(x)->size >= need && x + need <= lim && x + need > x) return blk_at(x);
  }
  return 0;
}

/* h = o que o find_fit achou; troca por um mais baixo se o dono pede */
static struct mm_hdr* low_pick(struct arena* a, struct mm_hdr* h, uint32_t need, uint32_t owner) {
  int k = lowpref_of(owner), t, checked = 0;
  if (k < 0) return h;
  if (lowpref[k].epoch != low_epoch) {
    lowpref[k].epoch = low_epoch;
    lowpref[k].fail[0] = lowpref[k].fail[1] = 0xFFFFFFFFu;
  }
  for (t = 0; t < 2; t++) {
    struct mm_hdr* l;
    if ((uint32_t)h + need <= low_tier[t]) return h;
    if (need >= lowpref[k].fail[t]) continue;
    if (!checked) {
      checked = 1;
      if (!fl_check_from(a, need)) return h; /* listas refeitas: h continua livre */
    }
    l = fit_below(a, need, low_tier[t]);
    if (l) return l;
    lowpref[k].fail[t] = need;
  }
  return h;
}

/* ---------- o fim da arena e do kernel ----------
 * Os ultimos 24 MB da arena baixa so atendem o kernel (dono 0 e kmalloc):
 * disco, rede, janelas e o proprio WIN. Antes um programa levava tudo: em
 * 09/12/2026 o Firefox abriu com 40 MB livres, a arena zerou em um segundo e
 * o mouse e o teclado pararam com ela. Agora o programa recebe "sem memoria"
 * e o sistema segue de pe. Arena pequena (QEMU): 1/32 dela. */
#define UM_RESERVA (24u << 20)
static uint32_t um_nrec, um_nrec_log;
static uint32_t um_isento; /* pid que tambem usa a reserva: o aviso de pouca memoria */

void um_isenta(uint32_t owner) { um_isento = owner; }

static uint32_t um_reserva(void) {
  uint32_t r = (high.end - high.start) / 32u;
  return r > UM_RESERVA ? UM_RESERVA : r;
}

/* 1 = o pedido pode sair; 0 = invadiria a reserva do kernel */
static int um_cabe(const struct arena* a, uint32_t need, uint32_t owner) {
  uint32_t r;
  if (a != &high || !owner || KM_IS(owner) || owner == um_isento) return 1;
  r = um_reserva();
  if (a->livre >= r && a->livre - r >= need) return 1;
  um_nrec++;
  if (um_nrec == 1 || um_nrec >= um_nrec_log) {
    um_nrec_log = um_nrec * 4u;
    serial_puts("[mm] arena baixa no fim: pedido de ");
    serial_hex32(need);
    serial_puts(" bytes do pid ");
    serial_hex32(owner);
    serial_puts(" recusado (livre ");
    serial_hex32(a->livre);
    serial_puts(", reserva do kernel ");
    serial_hex32(r);
    serial_puts(")\n");
  }
  return 0;
}

/* Bytes livres / total / reserva da arena baixa, sem andar os blocos. */
uint32_t um_livre(void) { return high.ready ? high.livre : 0; }
uint32_t um_total(void) { return high.ready ? high.end - high.start : 0; }
uint32_t um_reservado(void) { return high.ready ? um_reserva() : 0; }

static void* arena_alloc(struct arena* a, uint32_t nbytes, uint32_t owner) {
  struct mm_hdr* h;
  uint32_t need;
  if (!a->ready || nbytes == 0) return 0;
  need = blk_need(nbytes);
  if (!need || !um_cabe(a, need, owner)) return 0;
  h = find_fit(a, need);
  if (!h) return 0;
  if (a == &high) h = low_pick(a, h, need, owner);
  fl_remove(a, h);
  h->free = 0;
  h->owner = owner;
  split(a, h, need);
  fl_conserta(a);
  return (uint8_t*)h + sizeof(struct mm_hdr);
}

static struct mm_hdr* arena_hdr(const struct arena* a, void* ptr) {
  uint32_t p;
  struct mm_hdr* h;
  if (!a->ready || !ptr) return 0;
  p = (uint32_t)ptr - (uint32_t)sizeof(struct mm_hdr);
  if (p < a->start || p >= a->end) return 0;
  h = blk_at(p);
  if (!range_ok(a, h) || h->free) return 0;
  return h;
}

static void arena_free(struct arena* a, void* ptr) {
  struct mm_hdr* h = arena_hdr(a, ptr);
  if (!h) return;
  if (a == &high && (uint32_t)h < low_tier[1]) low_epoch++; /* faixa baixa ganhou espaco */
  coalesce(a, h);
  fl_conserta(a);
}

static void arena_stats(const struct arena* a, uint32_t* total, uint32_t* used,
                        uint32_t* free_bytes, uint32_t* largest) {
  struct mm_hdr* h;
  uint32_t t = 0, u = 0, f = 0, big = 0;
  if (a->ready) {
    t = a->end - a->start;
    h = blk_at(a->start);
    while (range_ok(a, h)) {
      if (h->free) {
        f += h->size;
        if (h->size > big) big = h->size;
      } else {
        u += h->size;
      }
      h = blk_at((uint32_t)h + h->size);
    }
  }
  if (total) *total = t;
  if (used) *used = u;
  if (free_bytes) *free_bytes = f;
  if (largest) *largest = big;
}

/* kmalloc: o dono do bloco guarda quem chamou (KM_TAG + deslocamento a partir
 * do proprio kmalloc, que vale tambem num kernel trocado em outro endereco).
 * Pedidos de KM_BIG (16 KB) ou mais vao direto para a arena alta; os menores
 * so sobem quando os 2 MB do heap do kernel nao tem lugar. Mesma marca nas
 * duas: o TOP (aba Kernel) mostra o que esta em cada uma e por quem.
 * O kfree so solta na arena alta um bloco com a marca: um kfree errado num
 * bloco de programa continua sem efeito, como antes. */
static uint32_t km_spills, km_fails, km_spill_log, km_alta, km_diretos;

uint32_t km_alta_bytes(void) { return km_alta; }

static void km_dec(uint32_t v) {
  char b[11];
  int i = 10;
  b[i] = 0;
  do b[--i] = (char)('0' + v % 10u); while ((v /= 10u) && i);
  serial_puts(b + i);
}

static uint32_t km_tag(uintptr_t caller) {
  int64_t d = (int64_t)caller - (int64_t)(uintptr_t)kmalloc;
  if (d < -(int64_t)KM_BIAS || d >= (int64_t)KM_BIAS) return KM_TAG; /* fora do kernel */
  return KM_TAG + (uint32_t)(d + (int64_t)KM_BIAS);
}

/* Na arena alta, do fim (umalloc_top, como os caches do kernel): nao pica o
 * comeco, onde os programas pedem blocos grandes e contiguos. */
static void* km_alta_alloc(uint32_t nbytes, uint32_t tag) {
  void* p = umalloc_top(nbytes);
  struct mm_hdr* h = arena_hdr(&high, p);
  if (!h) return 0;
  h->owner = tag;
  km_alta += h->size;
  return p;
}

void* kmalloc(uint32_t nbytes) {
  uint32_t tag = km_tag((uintptr_t)__builtin_return_address(0));
  void* p;
  if (!nbytes) return 0;
  /* buffers grandes (telas, janelas, DIR, filas de DMA PCIe) nao picam os
   * 2 MB: vao direto para a alta, que tambem fica abaixo de 4 GB com o mapa
   * de identidade. Nenhum usuario do kmalloc faz DMA ISA (< 16 MB). */
  if (nbytes >= KM_BIG && high.ready) {
    p = km_alta_alloc(nbytes, tag);
    if (p) {
      km_diretos++;
      return p;
    }
  }
  p = arena_alloc(&low, nbytes, tag);
  if (p) return p;
  p = km_alta_alloc(nbytes, tag);
  if (!p) {
    km_fails++;
    return 0;
  }
  km_spills++;
  if (km_spills == 1 || km_spills >= km_spill_log) {
    km_spill_log = km_spills * 2u;
    serial_puts("[kheap] cheio: kmalloc de ");
    km_dec(nbytes);
    serial_puts(" bytes foi para a arena alta (chamador +");
    serial_hex32(tag - KM_TAG);
    serial_puts("), ");
    km_dec(km_spills);
    serial_puts(" vezes desde o boot\n");
  }
  return p;
}

void kfree(void* ptr) {
  uint32_t p = (uint32_t)(uintptr_t)ptr;
  struct mm_hdr* h;
  if (p >= MM_HEAP_START && p < MM_HEAP_END) {
    arena_free(&low, ptr);
    return;
  }
  h = arena_hdr(&high, ptr);
  if (h && KM_IS(h->owner)) {
    km_alta -= h->size < km_alta ? h->size : km_alta;
    arena_free(&high, ptr);
  }
}

/* Soma os blocos do kmalloc por chamador, nas duas arenas (aba Kernel do TOP).
 * rows ordenadas do maior para o menor; devolve quantas gravou. */
static struct km_row km_tab[KM_MAXROWS];
static uint32_t km_n;

static void km_add(uint32_t tag, int alta, uint32_t size) {
  uint32_t i;
  for (i = 0; i < km_n; i++)
    if (km_tab[i].tag == tag) break;
  if (i == km_n) {
    if (km_n < KM_MAXROWS - 1) {
      km_tab[km_n++].tag = tag;
    } else { /* tabela cheia: a ultima linha junta os demais */
      i = KM_MAXROWS - 1;
      if (km_n < KM_MAXROWS) km_n = KM_MAXROWS;
      km_tab[i].tag = KM_OUTROS;
    }
  }
  if (alta) km_tab[i].high_n++, km_tab[i].high_bytes += size;
  else km_tab[i].low_n++, km_tab[i].low_bytes += size;
}

static void km_walk_arena(const struct arena* a, int alta) {
  struct mm_hdr* h;
  if (!a->ready) return;
  h = blk_at(a->start);
  while (range_ok(a, h)) {
    if (!h->free && (!alta || KM_IS(h->owner))) km_add(KM_IS(h->owner) ? h->owner : 0, alta, h->size);
    h = blk_at((uint32_t)h + h->size);
  }
}

int km_report(struct km_info* info, struct km_row* rows, int max) {
  uint32_t i, j;
  for (i = 0; i < KM_MAXROWS; i++) {
    km_tab[i].tag = 0;
    km_tab[i].low_n = km_tab[i].high_n = 0;
    km_tab[i].low_bytes = km_tab[i].high_bytes = 0;
  }
  km_n = 0;
  km_walk_arena(&low, 0);
  km_walk_arena(&high, 1);
  /* maior total primeiro */
  for (i = 1; i < km_n; i++) {
    struct km_row t = km_tab[i];
    uint32_t tt = t.low_bytes + t.high_bytes;
    for (j = i; j > 0 && km_tab[j - 1].low_bytes + km_tab[j - 1].high_bytes < tt; j--) km_tab[j] = km_tab[j - 1];
    km_tab[j] = t;
  }
  if (info) {
    arena_stats(&low, &info->low_total, &info->low_used, &info->low_free, &info->low_largest);
    info->high_used = info->high_blocks = 0;
    for (i = 0; i < km_n; i++) info->high_used += km_tab[i].high_bytes, info->high_blocks += km_tab[i].high_n;
    info->spills = km_spills;
    info->fails = km_fails;
    info->anchor = (uint64_t)(uintptr_t)kmalloc;
    info->callers = km_n;
    info->diretos = km_diretos;
  }
  if (!rows || max <= 0) return 0;
  for (i = 0; i < km_n && (int)i < max; i++) rows[i] = km_tab[i];
  return (int)i;
}

void mm_stats(uint32_t* total, uint32_t* used, uint32_t* free_bytes, uint32_t* largest) {
  arena_stats(&low, total, used, free_bytes, largest);
}

int um_ready(void) { return high.ready; }
uint32_t um_start(void) { return high.start; }
uint32_t um_end(void) { return high.end; }

void um_set_owner(uint32_t owner) { cur_owner = owner; }
uint32_t um_owner(void) { return cur_owner; }

void* umalloc(uint32_t nbytes) { return arena_alloc(&high, nbytes, cur_owner); }
void* umalloc_owned(uint32_t nbytes, uint32_t owner) { return arena_alloc(&high, nbytes, owner); }

/* Do fim do ultimo bloco livre que cabe: caches do kernel que ficam (buffers
 * de soquete, cache de pastas do FAT) nao picam o comeco da arena, onde os
 * programas pedem blocos grandes e contiguos (o JIT do Firefox reserva 2 GB). */
/* O bloco livre mais baixo que comeca em min ou acima (pilhas de threads:
 * acima da pilha principal do programa, ver kthread.c). 0 se nao houver. */
void* umalloc_above_owned(uint32_t nbytes, uint32_t min, uint32_t owner) {
  struct arena* a = &high;
  struct mm_hdr* best = 0;
  uint32_t need;
  int b;
  if (!a->ready || nbytes == 0) return 0;
  need = blk_need(nbytes);
  if (!need || !um_cabe(a, need, owner)) return 0;
  if (!find_fit(a, need) || !fl_check_from(a, need)) return 0;  /* valida as listas inteiras */
  for (b = bin_of(need); b < MM_NBIN; b++) {
    uint32_t x;
    for (x = a->bin[b]; x; x = fb(x)->next) {
      struct mm_hdr* h = blk_at(x);
      if (h->size < need || (uint32_t)h < min) continue;
      if (!best || h < best) best = h;
    }
  }
  if (!best) return 0;
  fl_remove(a, best);
  best->free = 0;
  best->owner = owner;
  split(a, best, need);
  fl_conserta(a);
  return (uint8_t*)best + sizeof(struct mm_hdr);
}

/* Os pedidos que escolhem entre todos os livres (umalloc_top, _above,
 * _aligned) andam as listas inteiras, nao so ate o primeiro que cabe como o
 * find_fit. Em 03/12/2026 (build 334) um elo estragado alem do primeiro que
 * cabia (0x903CEB00, fora da arena) levou o umalloc_top para fora da arena e
 * a um laco sem fim: o WIN parou no icn_scale ao voltar a tela, e o LIMPA (que
 * depende do laco do WIN) tambem. Aqui cada elo e conferido antes: dentro da
 * arena, livre, e o prv do seguinte volta para ele (um ciclo quebra isso);
 * no maximo um passo por bloco possivel. Ruim: log e listas refeitas pela
 * sequencia fisica. 1 = listas boas (refeitas ou nao). */
static int fl_check_from(struct arena* a, uint32_t need) {
  int tries, b;
  uint32_t cap = (a->end - a->start) / MM_MIN_BLK + 1u;
  for (tries = 0; tries < 2; tries++) {
    uint32_t steps = 0, bad = 0, badpx = 0;
    for (b = bin_of(need); b < MM_NBIN && !bad; b++) {
      uint32_t x, px = 0;
      for (x = a->bin[b]; x; px = x, x = fb(x)->next) {
        if (!link_ok(a, x) || fb(x)->prv != px || ++steps > cap) {
          bad = x;
          badpx = px;
          break;
        }
      }
    }
    if (!bad) return 1;
    serial_puts("[mm] lista de livres com elo ruim ");
    serial_hex32(bad);
    serial_puts(" depois de ");
    serial_hex32(badpx);
    serial_puts(steps > cap ? " (ciclo)" : "");
    serial_puts(": refazendo\n");
    arena_rebuild(a);
  }
  return 0;
}

/* KILL WIN (video/visual.c): as listas da arena alta inteiras conferidas e,
 * se preciso, refeitas. 1 = estavam boas. */
int um_check_lists(void) {
  struct arena* a = &high;
  int b, ok = 1;
  uint32_t cap, steps = 0;
  if (!a->ready) return 1;
  cap = (a->end - a->start) / MM_MIN_BLK + 1u;
  for (b = 0; b < MM_NBIN && ok; b++) {
    uint32_t x, px = 0;
    for (x = a->bin[b]; x; px = x, x = fb(x)->next)
      if (!link_ok(a, x) || fb(x)->prv != px || bin_of(blk_at(x)->size) != b || ++steps > cap) {
        ok = 0;
        break;
      }
  }
  if (ok) return 1;
  serial_puts("[mm] KILL WIN: listas da arena alta estragadas, refazendo\n");
  arena_rebuild(a);
  return 0;
}

void* umalloc_top_owned(uint32_t nbytes, uint32_t owner) {
  void* p = um_cabe(&high, blk_need(nbytes), owner) ? umalloc_top(nbytes) : 0;
  struct mm_hdr* h = arena_hdr(&high, p);
  if (h) h->owner = owner;
  return p;
}

void* umalloc_top(uint32_t nbytes) {
  struct arena* a = &high;
  struct mm_hdr* best = 0;
  uint32_t need;
  int b;
  if (!a->ready || nbytes == 0) return 0;
  need = blk_need(nbytes);
  if (!need) return 0;
  if (!find_fit(a, need) || !fl_check_from(a, need)) return 0;  /* valida as listas inteiras */
  for (b = bin_of(need); b < MM_NBIN; b++) {
    uint32_t x;
    for (x = a->bin[b]; x; x = fb(x)->next)
      if (blk_at(x)->size >= need && blk_at(x) > best) best = blk_at(x);
  }
  if (!best) return 0;
  fl_remove(a, best);
  if (best->size - need >= MM_MIN_BLK) {
    struct mm_hdr* top = blk_at((uint32_t)best + best->size - need);
    best->size -= need;
    top->size = need;
    top->free = 0;
    top->owner = 0;
    top->prev = best->size;
    fix_next_prev(a, top);
    fl_insert(a, best);
    fl_conserta(a);
    return (uint8_t*)top + sizeof(struct mm_hdr);
  }
  best->free = 0;
  best->owner = 0;
  fl_conserta(a);
  return (uint8_t*)best + sizeof(struct mm_hdr);
}
/* Bloco cujo endereco util e multiplo de align (potencia de 2, >= 16). O
 * mmap anonimo do port do Firefox pedia len + 2 MB para alinhar sozinho: um
 * chunk de 1 MB do GC custava 3 MB e o heap acabava (OOM no Nursery). Aqui a
 * folga antes do endereco alinhado volta a ser um bloco livre. */
void* umalloc_aligned(uint32_t nbytes, uint32_t align) {
  return umalloc_aligned_owned(nbytes, align, cur_owner);
}
void* umalloc_aligned_owned(uint32_t nbytes, uint32_t align, uint32_t owner) {
  struct arena* a = &high;
  uint32_t need;
  const uint32_t hs = (uint32_t)sizeof(struct mm_hdr);
  int b, t;
  if (align <= MM_ALIGN) return umalloc_owned(nbytes, owner);
  if (!a->ready || nbytes == 0 || (align & (align - 1u))) return 0;
  need = blk_need(nbytes);
  if (!need || !um_cabe(a, need, owner)) return 0;
  if (!find_fit(a, need) || !fl_check_from(a, need)) return 0;  /* valida as listas inteiras */
  /* dono com memoria baixa (k_mem_low): abaixo de 1 GB, de 2 GB, qualquer */
  for (t = lowpref_of(owner) >= 0 ? 0 : 2; t < 3; t++) {
  uint32_t lim = t < 2 ? low_tier[t] : 0xFFFFFFFFu;
  for (b = bin_of(need); b < MM_NBIN; b++) {
    uint32_t x;
    for (x = a->bin[b]; x; x = fb(x)->next) {
      struct mm_hdr* h = blk_at(x);
      uint32_t start = x;
      uint32_t end = start + h->size;
      uint32_t p;
      struct mm_hdr* n;
      if (h->size < need || start >= lim) continue;
      p = (start + hs + align - 1u) & ~(align - 1u);
      /* A folga da frente precisa caber como bloco livre valido. */
      if (p - hs != start && p - hs - start < MM_MIN_BLK) p += align;
      if (!(p > start && p - hs >= start && p - hs <= end && end - (p - hs) >= need)) continue;
      if (t < 2 && (uint64_t)(p - hs) + need > lim) continue;
      fl_remove(a, h);
      n = blk_at(p - hs);
      if ((uint32_t)n != start) {
        h->size = (uint32_t)n - start; /* cabeca continua livre */
        n->size = end - (uint32_t)n;
        n->prev = h->size;
        fl_insert(a, h);
      }
      n->free = 0;
      n->owner = owner;
      split(a, n, need);
      fl_conserta(a);
      return (uint8_t*)n + hs;
    }
  }
  }
  return 0;
}

/* Bloco num endereco escolhido (addr multiplo de 16), se a faixa estiver
 * livre. Para a pagina KUSER_SHARED_DATA dos programas Windows (wine.c). */
void* umalloc_at(uint32_t addr, uint32_t nbytes, uint32_t owner) {
  struct arena* a = &high;
  const uint32_t hs = (uint32_t)sizeof(struct mm_hdr);
  uint32_t need;
  int b;
  if (!a->ready || nbytes == 0 || (addr & (MM_ALIGN - 1u))) return 0;
  if (addr - hs < a->start || addr >= a->end) return 0;
  need = blk_need(nbytes);
  if (!need) return 0;
  if (!find_fit(a, MM_MIN_BLK)) return 0;  /* valida as listas */
  for (b = 0; b < MM_NBIN; b++) {
    uint32_t x;
    for (x = a->bin[b]; x; x = fb(x)->next) {
      struct mm_hdr* h = blk_at(x);
      uint32_t start = x, end = start + h->size;
      struct mm_hdr* n;
      if (addr - hs < start || addr - hs + need > end) continue;
      /* a folga da frente precisa caber como bloco livre valido */
      if (addr - hs != start && addr - hs - start < MM_MIN_BLK) return 0;
      fl_remove(a, h);
      n = blk_at(addr - hs);
      if ((uint32_t)n != start) {
        h->size = (uint32_t)n - start;
        n->size = end - (uint32_t)n;
        n->prev = h->size;
        fl_insert(a, h);
      }
      n->free = 0;
      n->owner = owner;
      split(a, n, need);
      fl_conserta(a);
      return (uint8_t*)n + hs;
    }
  }
  return 0;
}

void ufree(void* ptr) { arena_free(&high, ptr); }

/* Troca o dono de um bloco da arena alta (0 = kernel: o ufree_owner do
 * programa nao o leva). 0 se ptr nao e um bloco em uso. */
int uset_owner(void* ptr, uint32_t owner) {
  struct mm_hdr* h = arena_hdr(&high, ptr);
  if (!h) return 0;
  h->owner = owner;
  return 1;
}

uint32_t usize(void* ptr) {
  struct mm_hdr* h = arena_hdr(&high, ptr);
  if (!h) return 0;
  return h->size - (uint32_t)sizeof(struct mm_hdr);
}

void* urealloc(void* ptr, uint32_t nbytes) {
  uint32_t old, need;
  uint8_t* n;
  uint32_t i;
  struct mm_hdr* h;
  struct mm_hdr* nx;
  if (!ptr) return umalloc(nbytes);
  if (nbytes == 0) {
    ufree(ptr);
    return 0;
  }
  h = arena_hdr(&high, ptr);
  if (!h) return 0;
  old = h->size - (uint32_t)sizeof(struct mm_hdr);
  if (old >= nbytes) return ptr;
  need = blk_need(nbytes);
  if (!need) return 0;
  /* cresce no lugar se o vizinho livre cobre */
  nx = next_blk(&high, h);
  if (nx && range_ok(&high, nx) && nx->free && h->size + nx->size >= need &&
      um_cabe(&high, need - h->size, h->owner)) {
    fl_remove(&high, nx);
    h->size += nx->size;
    split(&high, h, need);
    fl_conserta(&high);
    return ptr;
  }
  n = (uint8_t*)arena_alloc(&high, nbytes, h->owner);
  if (!n) return 0;
  for (i = 0; i < old; i++) n[i] = ((uint8_t*)ptr)[i];
  arena_free(&high, ptr);
  return n;
}

void ufree_owner(uint32_t owner) {
  struct mm_hdr* h;
  int any = 0;
  if (!high.ready || owner == 0) return;
  um_low_pref(owner, 0); /* o pid pode voltar em outro programa */
  if (um_isento == owner) um_isento = 0;
  low_epoch++;
  h = blk_at(high.start);
  while (range_ok(&high, h)) {
    if (!h->free && h->owner == owner) {
      h->free = 1;
      h->owner = 0;
      any = 1;
    }
    h = blk_at((uint32_t)h + h->size);
  }
  if (any) arena_rebuild(&high);
}

void um_stats(uint32_t* total, uint32_t* used, uint32_t* free_bytes, uint32_t* largest) {
  arena_stats(&high, total, used, free_bytes, largest);
}

static void arena_walk(const struct arena* a, int area, mm_walk_fn fn, void* arg) {
  struct mm_hdr* h;
  if (!a->ready) return;
  h = blk_at(a->start);
  while (range_ok(a, h)) {
    fn(arg, area, (uint32_t)h, h->size, !h->free, h->free ? 0 : h->owner);
    h = blk_at((uint32_t)h + h->size);
  }
}

void mm_walk(mm_walk_fn fn, void* arg) {
  uint32_t i;
  if (!fn) return;
  arena_walk(&low, 0, fn, arg);
  arena_walk(&high, 1, fn, arg);
  for (i = 0; i < hm_count; ++i) {
    const struct harena* a = &hm_arenas[i];
    struct hm_hdr* h = (struct hm_hdr*)(uintptr_t)a->start;
    struct hm_hdr* prev = 0;
    while (hm_okr(a, prev, h, "mapa")) {
      /* com o dono (antes 0): o k_ps soma a memoria alta de cada EXE do
       * Windows ao programa (TOP, GUARDIAN), e nao so ao MEM>4GB */
      fn(arg, 2, (uint64_t)(uintptr_t)h, h->size, !h->free, h->free ? 0 : h->owner);
      prev = h;
      h = (struct hm_hdr*)((uint8_t*)h + h->size);
    }
  }
}

/* Copia o que ha em stop (o cabecalho que parou o percurso), sem passar do fim. */
static void chk_raw(struct mm_chk* c) {
  uint64_t room = c->end - c->stop;
  int i;
  c->bad_len = room < sizeof(c->bad_raw) ? (int)room : (int)sizeof(c->bad_raw);
  for (i = 0; i < c->bad_len; i++) c->bad_raw[i] = ((const uint8_t*)(uintptr_t)c->stop)[i];
}

int mm_check(int area, struct mm_chk* c) {
  uint32_t i;
  if (!c) return 0;
  for (i = 0; i < sizeof(*c); i++) ((uint8_t*)c)[i] = 0;
  if (area == 0 || area == 1) {
    const struct arena* a = area ? &high : &low;
    struct mm_hdr* h;
    if (!a->ready) return 0;
    c->start = a->start;
    c->end = a->end;
    h = blk_at(a->start);
    while (range_ok(a, h)) {
      c->blocks++;
      c->last = (uint32_t)(uintptr_t)h;
      c->last_size = h->size;
      c->last_free = h->free;
      c->last_owner = h->owner;
      h = blk_at((uint32_t)(uintptr_t)h + h->size);
    }
    c->stop = (uint32_t)(uintptr_t)h;
    if (c->stop >= c->end) return 1;
    chk_raw(c);
    if (c->bad_len >= (int)sizeof(struct mm_hdr)) {
      c->bad_size = h->size;
      c->bad_free = h->free;
      c->bad_owner = h->owner;
    }
    return -1;
  }
  if (area < 2 || (uint32_t)(area - 2) >= hm_count) return 0;
  {
    const struct harena* a = &hm_arenas[area - 2];
    struct hm_hdr* h = (struct hm_hdr*)(uintptr_t)a->start;
    c->start = a->start;
    c->end = a->end;
    while (hm_ok(a, h)) {
      c->blocks++;
      c->last = (uint64_t)(uintptr_t)h;
      c->last_size = h->size;
      c->last_free = h->free;
      c->last_owner = h->owner;
      h = (struct hm_hdr*)((uint8_t*)h + h->size);
    }
    c->stop = (uint64_t)(uintptr_t)h;
    if (c->stop >= c->end) return 1;
    chk_raw(c);
    if (c->bad_len >= (int)sizeof(struct hm_hdr)) {
      c->bad_size = h->size;
      c->bad_free = h->free;
      c->bad_owner = h->owner;
    }
    return -1;
  }
}

uint32_t mm_kernel_end(void) { return kernel_reserved_end(bootinfo_get()); }

/* Marca [phys, phys+size) como write-combining (PAT 1: PWT=1, PCD=0, que o
 * kernel_entry programa no MSR do PAT). Para o LFB que o WIN acha depois do
 * boot (Bochs VBE do QEMU/VirtualBox em 0xFD000000): o mapeamento padrao e
 * write-back, mas o MTRR do SeaBIOS deixa o buraco PCI como UC, e UC vence WB.
 * Com o PAT WC, a copia do quadro deixa de ser uncached (era 40-200 MB/s).
 * So mexe em paginas de 2 MB ja presentes; devolve quantas mudou. */
int mm_map_wc(uint64_t phys, uint64_t size) {
  uint64_t cr3, a, end = phys + size;
  uint64_t* pml4;
  uint64_t* pdpt;
  int n = 0;
  if (!size) return 0;
  /* a tabela global, nao o CR3 da CPU (pode ser o de um EXE de base fixa) */
  cr3 = VS_KERNEL_PML4;
  pml4 = (uint64_t*)(uintptr_t)cr3;
  if (!(pml4[0] & 1u)) return 0;
  pdpt = (uint64_t*)(uintptr_t)(pml4[0] & 0x000FFFFFFFFFF000ULL);
  for (a = phys & ~(HM_PAGE - 1u); a < end; a += HM_PAGE) {
    uint32_t gb = (uint32_t)(a / HM_GB);
    uint64_t* pd;
    uint64_t* e;
    if (gb >= 512 || !(pdpt[gb] & 1u) || (pdpt[gb] & 0x80u)) continue;
    pd = (uint64_t*)(uintptr_t)(pdpt[gb] & 0x000FFFFFFFFFF000ULL);
    e = &pd[(a % HM_GB) / HM_PAGE];
    if ((*e & 0x81u) != 0x81u) continue;           /* presente e de 2 MB */
    *e = (*e & ~(0x10ULL | 0x1000ULL)) | 0x08ULL;  /* PCD=0, PAT=0, PWT=1 */
    n++;
  }
  if (n) {
    __asm__ volatile("mov %%cr3, %0; mov %0, %%cr3" : "=r"(cr3) : : "memory");
    kt_tlb_shootdown();   /* as outras CPUs tambem tinham o mapeamento velho */
  }
  return n;
}

/* ---- Uma pagina de 4 KB "emprestada" num endereco fixo ----
 * O kernel mapeia tudo na identidade com paginas de 2 MB/1 GB. A pagina
 * KUSER_SHARED_DATA dos programas Windows tem endereco fixo (0x7FFE0000) e,
 * num PC com UEFI, esse endereco pode ser do firmware ou estar fora do heap.
 * Aqui a pagina de 2 MB (ou 1 GB) que o contem vira uma tabela de paginas de
 * 4 KB, igual a identidade, menos `va`, que passa a apontar para `pa`.
 * Um alias por vez; mm_alias_undo devolve o mapeamento original. */
static uint64_t alias_pt[512] __attribute__((aligned(4096)));
static uint64_t alias_pd[512] __attribute__((aligned(4096)));
static uint64_t* alias_pdpt_e;   /* entrada do PDPT trocada (pagina de 1 GB) */
static uint64_t alias_pdpt_old;
static uint64_t* alias_pd_e;     /* entrada do PD trocada */
static uint64_t alias_pd_old;
static uint64_t* alias_pt_e;     /* entrada de 4 KB trocada (ja havia tabela) */
static uint64_t alias_pt_old;
#define PG_ADDR 0x000FFFFFFFFFF000ULL
#define PG_NX (1ULL << 63)

static void alias_flush(void) {
  uint64_t cr3;
  __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
  __asm__ volatile("mov %0, %%cr3" : : "r"(cr3) : "memory");
  kt_tlb_shootdown();
}

int mm_alias_page(uint64_t va, uint64_t pa) {
  uint64_t cr3, *pml4, *pdpt, *pd, pde;
  uint32_t gi = (uint32_t)(va >> 30), pi = (uint32_t)((va >> 21) & 511), ti = (uint32_t)((va >> 12) & 511);
  uint32_t i;
  if (alias_pd_e || alias_pt_e || va >= (512ULL << 30) || (va & 0xFFF) || (pa & 0xFFF)) return 0;
  cr3 = VS_KERNEL_PML4;   /* a tabela global (vspace.h) */
  pml4 = (uint64_t*)(uintptr_t)(cr3 & PG_ADDR);
  if (!(pml4[0] & 1u)) return 0;
  pdpt = (uint64_t*)(uintptr_t)(pml4[0] & PG_ADDR);
  if (!(pdpt[gi] & 1u)) return 0;
  if (pdpt[gi] & 0x80u) { /* 1 GB: vira 512 paginas de 2 MB */
    uint64_t e = pdpt[gi], base = e & 0x000FFFFFC0000000ULL;
    uint64_t fl = (e & 0x11Fu) | (e & 0x1000u) | (e & PG_NX) | 0x80u;
    for (i = 0; i < 512; i++) alias_pd[i] = (base + ((uint64_t)i << 21)) | fl;
    alias_pdpt_e = &pdpt[gi];
    alias_pdpt_old = e;
    pdpt[gi] = (uint64_t)(uintptr_t)alias_pd | (e & 7u);
  }
  pd = (uint64_t*)(uintptr_t)(pdpt[gi] & PG_ADDR);
  pde = pd[pi];
  if (!(pde & 1u)) {
    if (alias_pdpt_e) {
      *alias_pdpt_e = alias_pdpt_old;
      alias_pdpt_e = 0;
    }
    return 0;
  }
  if (!(pde & 0x80u)) { /* ja e tabela de 4 KB: troca so a entrada */
    uint64_t* pt = (uint64_t*)(uintptr_t)(pde & PG_ADDR);
    alias_pt_e = &pt[ti];
    alias_pt_old = pt[ti];
    pt[ti] = pa | 3u | (pt[ti] & (0x100u | PG_NX));
  } else {
    uint64_t base = pde & 0x000FFFFFFFE00000ULL;
    uint64_t fl = (pde & 0x11Fu) | ((pde & 0x1000u) ? 0x80u : 0) | (pde & PG_NX);
    for (i = 0; i < 512; i++) alias_pt[i] = (base + ((uint64_t)i << 12)) | fl;
    alias_pt[ti] = pa | 3u | (pde & PG_NX); /* write-back, presente, escrita */
    alias_pd_e = &pd[pi];
    alias_pd_old = pde;
    pd[pi] = (uint64_t)(uintptr_t)alias_pt | (pde & 7u);
  }
  alias_flush();
  return 1;
}

void mm_alias_undo(void) {
  if (alias_pt_e) {
    *alias_pt_e = alias_pt_old;
    alias_pt_e = 0;
  }
  if (alias_pd_e) {
    *alias_pd_e = alias_pd_old;
    alias_pd_e = 0;
  }
  if (alias_pdpt_e) {
    *alias_pdpt_e = alias_pdpt_old;
    alias_pdpt_e = 0;
  }
  alias_flush();
}

/* ---- Pagina 0 sem mapeamento enquanto roda programa do Windows ----
 * No Windows os primeiros 64 KB nao existem: ponteiro NULL falha na hora. Aqui
 * o endereco 0 e RAM (tabela de interrupcoes da BIOS) e um NULL lido ou
 * escrito por engano vira lixo ou estraga memoria. Com o guarda ligado, os
 * primeiros 4 KB ficam fora do mapa (a pagina de 2 MB/1 GB que os contem vira
 * tabela de 4 KB) e o acesso vira falta, entregue ao programa. O kernel so le
 * essa area durante o boot (EBDA em smp.c). */
static uint64_t null_pt[512] __attribute__((aligned(4096)));
static uint64_t null_pd[512] __attribute__((aligned(4096)));
static uint64_t null_pdpt_old, null_pd_old, null_pt_old;
static uint64_t* null_pt_e;
static int null_on, null_split_pdpt, null_split_pd;

void mm_null_guard(int on) {
  uint64_t cr3, *pml4, *pdpt, *pd;
  uint32_t i;
  if (on == null_on) return;
  cr3 = VS_KERNEL_PML4;   /* a tabela global (vspace.h) */
  pml4 = (uint64_t*)(uintptr_t)(cr3 & PG_ADDR);
  if (!(pml4[0] & 1u)) return;
  pdpt = (uint64_t*)(uintptr_t)(pml4[0] & PG_ADDR);
  if (on) {
    if (!(pdpt[0] & 1u)) return;
    null_split_pdpt = null_split_pd = 0;
    null_pt_e = 0;
    if (pdpt[0] & 0x80u) { /* 1 GB -> 512 x 2 MB */
      uint64_t e = pdpt[0], fl = (e & 0x11Fu) | (e & 0x1000u) | (e & PG_NX) | 0x80u;
      for (i = 0; i < 512; i++) null_pd[i] = ((e & 0x000FFFFFC0000000ULL) + ((uint64_t)i << 21)) | fl;
      null_pdpt_old = e;
      pdpt[0] = (uint64_t)(uintptr_t)null_pd | (e & 7u);
      null_split_pdpt = 1;
    }
    pd = (uint64_t*)(uintptr_t)(pdpt[0] & PG_ADDR);
    if (pd[0] & 0x80u) { /* 2 MB -> 512 x 4 KB, a primeira ausente */
      uint64_t e = pd[0], fl = (e & 0x11Fu) | ((e & 0x1000u) ? 0x80u : 0) | (e & PG_NX);
      for (i = 0; i < 512; i++) null_pt[i] = ((e & 0x000FFFFFFFE00000ULL) + ((uint64_t)i << 12)) | fl;
      null_pt[0] = 0;
      null_pd_old = e;
      pd[0] = (uint64_t)(uintptr_t)null_pt | (e & 7u);
      null_split_pd = 1;
    } else if (pd[0] & 1u) { /* ja e tabela de 4 KB */
      uint64_t* pt = (uint64_t*)(uintptr_t)(pd[0] & PG_ADDR);
      null_pt_e = &pt[0];
      null_pt_old = pt[0];
      pt[0] = 0;
    }
  } else {
    pd = (uint64_t*)(uintptr_t)(pdpt[0] & PG_ADDR);
    if (null_pt_e) *null_pt_e = null_pt_old;
    if (null_split_pd) pd[0] = null_pd_old;
    if (null_split_pdpt) pdpt[0] = null_pdpt_old;
    null_pt_e = 0;
    null_split_pd = null_split_pdpt = 0;
  }
  null_on = on;
  alias_flush();
}

/* Mapeia [phys, phys+size) na identidade, write-combining, para o BAR de uma
 * placa de video acima de 512 GB (RX 570 com Resizable BAR: 4 GB de VRAM em
 * 0xF9_0000_0000; docs/GPU.md, etapa G2a). O kernel_entry so mapeia 64 MB do
 * framebuffer, pelo pdpt_fb. Aqui:
 * - GB que ja tem diretorio de 2 MB (o do framebuffer): completa as entradas;
 * - GB vazio, inteiro dentro da faixa: pagina de 1 GB (sem memoria nova);
 * - pagina de 1 GB ja montada: fica.
 * So mexe onde o PML4 global ja aponta (o PDPT e compartilhado com os espacos
 * dos EXEs de base fixa); um GB vazio pela metade nao e mapeado. Devolve os
 * bytes mapeados a partir de phys, sem buracos (0 = nada). */
uint64_t mm_map_bar_wc(uint64_t phys, uint64_t size) {
  uint64_t* pml4 = (uint64_t*)(uintptr_t)VS_KERNEL_PML4;
  uint64_t a = phys & ~(HM_PAGE - 1u), end = phys + size, cr3;
  int mudou = 0;
  if (!size || end < phys || end > 0x0001000000000000ULL) return 0;
  while (a < end) {
    uint32_t i4 = (uint32_t)(a >> 39), gb = (uint32_t)((a >> 30) & 511u);
    uint64_t* pdpt;
    uint64_t* pd;
    if (!(pml4[i4] & 1u) || (pml4[i4] & 0x80u)) break;
    pdpt = (uint64_t*)(uintptr_t)(pml4[i4] & 0x000FFFFFFFFFF000ULL);
    if (pdpt[gb] & 1u) {
      if (pdpt[gb] & 0x80u) {          /* 1 GB ja montado */
        a = (a | (HM_GB - 1u)) + 1u;
        continue;
      }
      pd = (uint64_t*)(uintptr_t)(pdpt[gb] & 0x000FFFFFFFFFF000ULL);
      if (!(pd[(a >> 21) & 511u] & 1u)) {
        pd[(a >> 21) & 511u] = a | 0x8Bu;   /* P | RW | PWT | PS: PAT 1 = WC */
        mudou = 1;
      }
      a += HM_PAGE;
      continue;
    }
    if ((a & (HM_GB - 1u)) || end - a < HM_GB) break;
    pdpt[gb] = a | 0x8Bu;                 /* 1 GB, WC */
    mudou = 1;
    a += HM_GB;
  }
  if (mudou) {
    __asm__ volatile("mov %%cr3, %0; mov %0, %%cr3" : "=r"(cr3) : : "memory");
    kt_tlb_shootdown();
  }
  if (a <= phys) return 0;
  return (a < end ? a : end) - phys;
}
