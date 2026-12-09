/* nvme.c - Particao SODOSHD num SSD NVMe, por polling (ver nvme.h).
 *
 * Bem simples: uma fila de admin e uma fila de I/O com 16 entradas, um
 * comando por vez, sem interrupcoes (quem chama ja esta com cli, como no
 * ATA). Os dados passam por um buffer de 64 KB alinhado a 4 KB, entao o
 * buffer de quem chama pode estar em qualquer endereco.
 *
 * Seguranca: o SSD tem o Linux nas outras particoes. Todo acesso do D: passa
 * por nvme_io(), que soma o inicio da particao e recusa o que passa do fim
 * dela; os outros SSDs so gravam por uma janela (nvme_part_io), presa a uma
 * particao do Linux. Toda entrada publica pega a trava nv_lk (ver lk_on). */
#include "nvme.h"
#include "mm.h"
#include "serial.h"
#include "drives.h"   /* fs_panic */

extern int pci_mmio_map(uint64_t phys, uint64_t len);

#define QN 16u                 /* entradas por fila */
#define BOUNCE (64u * 1024u)   /* maior transferencia por comando */

/* Registradores do controlador */
#define R_CAP  0x00
#define R_CC   0x14
#define R_CSTS 0x1C
#define R_AQA  0x24
#define R_ASQ  0x28
#define R_ACQ  0x30

struct nv {
  volatile uint8_t* bar;
  uint32_t dstrd;              /* passo dos doorbells em bytes */
  uint8_t* asq; uint8_t* acq;  /* admin */
  uint8_t* isq; uint8_t* icq;  /* I/O (fila 1) */
  uint32_t asq_t, acq_h, acq_p;
  uint32_t isq_t, icq_h, icq_p;
  uint16_t cid;
  uint8_t* buf;                /* BOUNCE bytes, alinhado a 4 KB */
  uint64_t* prpl;              /* lista de PRP (uma pagina) */
  uint8_t* idb;                /* 4 KB para IDENTIFY e setores avulsos */
  uint32_t max_sec;            /* setores por comando */
  uint64_t ns_secs;
  uint64_t part_lba;
  uint32_t part_secs;
  char name[41];
  int state;                   /* 0 nunca tentou, 1 pronto, <0 falhou */
  int raw;                     /* 1 = namespace 1 legivel cru (nvme_raw_read) */
  uint32_t first_bdf;          /* 0x10000 | bdf do primeiro controlador que ligou */
};

static struct nv nv;           /* o SSD da SODOSHD (o D:): nome e layout fixos por causa do TROCA */

/* Os outros SSDs NVMe do PC, so leitura crua (nvme_disk_*): ligados na
 * primeira consulta, nunca gravados. O codigo do driver usa sempre N, que
 * aponta para o nv; nvme_disk_read troca o cn por um instante e devolve. */
#define NV_OUTROS 3
static struct nv outros[NV_OUTROS];
static int n_outros = -1;      /* -1 = ainda nao procurou */
static struct nv* cn = &nv;
#define N (*cn)

static inline uint32_t inl_(uint16_t port) {
  uint32_t v;
  __asm__ volatile ("inl %1, %0" : "=a"(v) : "Nd"(port));
  return v;
}
static inline void outl_(uint16_t port, uint32_t v) {
  __asm__ volatile ("outl %0, %1" : : "a"(v), "Nd"(port));
}
static uint32_t pci_rd(int bus, int dev, int fun, int off) {
  outl_(0xCF8, 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) |
               ((uint32_t)fun << 8) | ((uint32_t)off & 0xFCu));
  return inl_(0xCFC);
}
static void pci_wr(int bus, int dev, int fun, int off, uint32_t v) {
  outl_(0xCF8, 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) |
               ((uint32_t)fun << 8) | ((uint32_t)off & 0xFCu));
  outl_(0xCFC, v);
}

static inline uint32_t r32(uint32_t off) { return *(volatile uint32_t*)(N.bar + off); }
static inline void w32(uint32_t off, uint32_t v) { *(volatile uint32_t*)(N.bar + off) = v; }
static uint64_t r64(uint32_t off) { return r32(off) | ((uint64_t)r32(off + 4) << 32); }
static void w64(uint32_t off, uint64_t v) { w32(off, (uint32_t)v); w32(off + 4, (uint32_t)(v >> 32)); }

static uint64_t pa(const void* p) { return (uint64_t)(uintptr_t)p; }

static void zero(void* p, uint32_t n) {
  uint8_t* b = (uint8_t*)p;
  while (n--) *b++ = 0;
}
static void copy(void* d, const void* s, uint32_t n) {
  __asm__ volatile ("cld; rep movsb" : "+D"(d), "+S"(s), "+c"(n) : : "memory");
}

static void* amem(uint32_t n) {
  uint8_t* raw = (uint8_t*)kmalloc(n + 4096u);
  uint8_t* a;
  if (!raw) return 0;
  a = (uint8_t*)(uintptr_t)((pa(raw) + 4095u) & ~4095ull);
  zero(a, n);
  return a;
}

/* Log na COM1 e na tela: o PC real nao tem serial, e e no boot que o D:
 * pode falhar (assim o motivo aparece sem cabo). */
extern void puts_k(const char* s);
static void nlog(const char* s) {
  serial_puts(s);
  puts_k(s);
}

static void log_hex(const char* s, uint32_t v) {
  static const char hx[] = "0123456789ABCDEF";
  char b[10];
  int i;
  for (i = 0; i < 8; i++) b[i] = hx[(v >> (28 - 4 * i)) & 0xFu];
  b[8] = '\n';
  b[9] = 0;
  nlog(s);
  nlog(b);
}

/* Espera sem relogio (quem chama esta com cli): ~voltas de pause. */
static int wait_rdy(uint32_t want, uint32_t ms) {
  uint64_t n = (uint64_t)ms * 20000u;
  while ((r32(R_CSTS) & 1u) != want) {
    if (r32(R_CSTS) == 0xFFFFFFFFu || !n--) return -1;
    __asm__ volatile ("pause");
  }
  return 0;
}

/* Poe o comando c (64 bytes) na fila e espera a resposta. 0 = ok. */
static int submit(int io, uint32_t* c) {
  uint8_t* sq = io ? N.isq : N.asq;
  uint8_t* cq = io ? N.icq : N.acq;
  uint32_t* tail = io ? &N.isq_t : &N.asq_t;
  uint32_t* head = io ? &N.icq_h : &N.acq_h;
  uint32_t* ph = io ? &N.icq_p : &N.acq_p;
  uint32_t q = io ? 1u : 0u;
  volatile uint32_t* e;
  uint64_t spins = 20000ull * 10000u;  /* ~10 s */
  uint16_t cid = ++N.cid;
  uint32_t st;
  c[0] = (c[0] & 0xFFFFu) | ((uint32_t)cid << 16);
  copy(sq + *tail * 64u, c, 64u);
  *tail = (*tail + 1u) % QN;
  __asm__ volatile ("mfence" ::: "memory");
  w32(0x1000u + (2u * q) * N.dstrd, *tail);
  e = (volatile uint32_t*)(cq + *head * 16u);
  while (((e[3] >> 16) & 1u) != *ph) {
    if (!spins--) {
      log_hex("[nvme] sem resposta, opc=", c[0] & 0xFFu);
      return -1;
    }
    __asm__ volatile ("pause");
  }
  st = (e[3] >> 17) & 0x7FFFu;
  *head = (*head + 1u) % QN;
  if (*head == 0) *ph ^= 1u;
  w32(0x1000u + (2u * q + 1u) * N.dstrd, *head);
  if (st) {
    log_hex("[nvme] erro, status=", st);
    return -2;
  }
  return 0;
}

static void cmd_clear(uint32_t* c) { zero(c, 64u); }

/* PRP1/PRP2 para bytes no buffer de 64 KB. */
static void set_prp(uint32_t* c, uint8_t* b, uint32_t bytes) {
  uint64_t p1 = pa(b), p2 = 0;
  uint32_t pages = (bytes + 4095u) / 4096u, i;
  if (pages == 2) p2 = p1 + 4096u;
  else if (pages > 2) {
    for (i = 1; i < pages; i++) N.prpl[i - 1] = p1 + i * 4096ull;
    p2 = pa(N.prpl);
  }
  c[6] = (uint32_t)p1; c[7] = (uint32_t)(p1 >> 32);
  c[8] = (uint32_t)p2; c[9] = (uint32_t)(p2 >> 32);
}

static int identify(uint32_t nsid, uint32_t cns) {
  uint32_t c[16];
  cmd_clear(c);
  c[0] = 0x06;
  c[1] = nsid;
  set_prp(c, N.idb, 4096u);
  c[10] = cns;
  return submit(0, c);
}

/* Le/grava n setores do namespace 1 (lba absoluto) via buffer. */
static int raw_io(int write, uint64_t lba, uint32_t n) {
  uint32_t c[16];
  cmd_clear(c);
  c[0] = write ? 0x01 : 0x02;
  c[1] = 1;
  set_prp(c, N.buf, n * 512u);
  c[10] = (uint32_t)lba;
  c[11] = (uint32_t)(lba >> 32);
  c[12] = n - 1u;
  return submit(1, c);
}

static int flush(void) {
  uint32_t c[16];
  cmd_clear(c);
  c[0] = 0x00;
  c[1] = 1;
  return submit(1, c);
}

static int ctrl_up(int bus, int dev, int fun) {
  uint32_t bar0 = pci_rd(bus, dev, fun, 0x10);
  uint32_t bar1 = ((bar0 & 6u) == 4u) ? pci_rd(bus, dev, fun, 0x14) : 0;
  uint64_t base = ((uint64_t)bar1 << 32) | (bar0 & ~0xFu);
  uint32_t cmd = pci_rd(bus, dev, fun, 0x04), mdts, i;
  uint64_t cap;
  uint32_t c[16];
  if (!base || (bar0 & 1u)) return -1;
  /* memoria + bus master, INTx desligado (so polling) */
  pci_wr(bus, dev, fun, 0x04, (cmd & 0xFFFFu) | 0x6u | 0x400u);
  if (pci_mmio_map(base, 0x4000u) != 0) {
    log_hex("[nvme] BAR fora do alcance, alto=", bar1);
    return -1;
  }
  N.bar = (volatile uint8_t*)(uintptr_t)base;
  cap = r64(R_CAP);
  if ((cap >> 48) & 0xFu) {
    nlog("[nvme] controlador nao aceita paginas de 4 KB\n");
    return -1;
  }
  N.dstrd = 4u << ((cap >> 32) & 0xFu);
  /* Para o controlador (o firmware pode ter deixado ligado) */
  if (r32(R_CC) & 1u) {
    w32(R_CC, r32(R_CC) & ~1u);
  }
  if (wait_rdy(0, 500u * (uint32_t)(((cap >> 24) & 0xFFu) + 1u)) != 0) {
    nlog("[nvme] controlador nao parou\n");
    return -1;
  }
  N.asq = (uint8_t*)amem(4096u);
  N.acq = (uint8_t*)amem(4096u);
  N.isq = (uint8_t*)amem(4096u);
  N.icq = (uint8_t*)amem(4096u);
  N.buf = (uint8_t*)amem(BOUNCE);
  N.prpl = (uint64_t*)amem(4096u);
  N.idb = (uint8_t*)amem(4096u);
  if (!N.asq || !N.acq || !N.isq || !N.icq || !N.buf || !N.prpl || !N.idb) return -1;
  N.asq_t = N.acq_h = N.isq_t = N.icq_h = 0;
  N.acq_p = N.icq_p = 1;
  w32(R_AQA, ((QN - 1u) << 16) | (QN - 1u));
  w64(R_ASQ, pa(N.asq));
  w64(R_ACQ, pa(N.acq));
  /* IOCQES=4 (16 B), IOSQES=6 (64 B), MPS=0 (4 KB), CSS=NVM, EN */
  w32(R_CC, (4u << 20) | (6u << 16) | 1u);
  if (wait_rdy(1, 500u * (uint32_t)(((cap >> 24) & 0xFFu) + 1u)) != 0) {
    log_hex("[nvme] controlador nao ligou, CSTS=", r32(R_CSTS));
    return -1;
  }
  /* Controlador: modelo e MDTS */
  if (identify(0, 1) != 0) return -1;
  for (i = 0; i < 40; i++) N.name[i] = (char)N.idb[24 + i];
  N.name[40] = 0;
  for (i = 40; i > 0 && (N.name[i - 1] == ' ' || N.name[i - 1] == 0); i--) N.name[i - 1] = 0;
  mdts = N.idb[77];
  N.max_sec = BOUNCE / 512u;
  if (mdts && mdts < 4 && ((4096u << mdts) / 512u) < N.max_sec) N.max_sec = (4096u << mdts) / 512u;
  /* Namespace 1: tamanho e setor de 512 bytes */
  if (identify(1, 0) != 0) return -1;
  N.ns_secs = *(uint64_t*)N.idb;
  {
    uint32_t f = N.idb[26] & 0xFu;
    uint32_t lbads = N.idb[128 + f * 4 + 2];
    if (lbads != 9) {
      log_hex("[nvme] setor nao e de 512 bytes, LBADS=", lbads);
      return -1;
    }
  }
  /* Fila de I/O 1 */
  cmd_clear(c);
  c[0] = 0x05;
  c[6] = (uint32_t)pa(N.icq); c[7] = (uint32_t)(pa(N.icq) >> 32);
  c[10] = ((QN - 1u) << 16) | 1u;
  c[11] = 1u;  /* contigua, sem interrupcao */
  if (submit(0, c) != 0) return -1;
  cmd_clear(c);
  c[0] = 0x01;
  c[6] = (uint32_t)pa(N.isq); c[7] = (uint32_t)(pa(N.isq) >> 32);
  c[10] = ((QN - 1u) << 16) | 1u;
  c[11] = (1u << 16) | 1u;
  if (submit(0, c) != 0) return -1;
  return 0;
}

static int is_label(const uint8_t* b) {
  static const char want[] = "SODOSHD    ";
  int i, ok32 = 1, ok16 = 1;
  if (b[510] != 0x55 || b[511] != 0xAA) return 0;
  for (i = 0; i < 11; i++) {
    if (b[71 + i] != (uint8_t)want[i]) ok32 = 0;
    if (b[43 + i] != (uint8_t)want[i]) ok16 = 0;
  }
  return ok32 || ok16;
}

/* O Windows grava o rotulo so na entrada de volume do diretorio raiz; no
 * setor de boot (BS_VolLab) fica "NO NAME" (o E: deste PC e assim). O GRUB e
 * o Windows leem o do raiz, entao aqui tambem. FAT32 com setor de 512 bytes:
 * le ate 8 setores do primeiro cluster do raiz. N.buf tem o setor de boot. */
static int root_label(uint64_t first) {
  static const char want[] = "SODOSHD    ";
  uint8_t bs[512];
  uint32_t spc, rsvd, nf, fsz, rc, s, k, n;
  uint64_t lba;
  copy(bs, N.buf, 512u);
  if (bs[510] != 0x55 || bs[511] != 0xAA) return 0;
  if (bs[11] != 0 || bs[12] != 2) return 0;
  if (bs[82] != 'F' || bs[83] != 'A' || bs[84] != 'T' || bs[85] != '3' || bs[86] != '2') return 0;
  spc = bs[13];
  rsvd = (uint32_t)bs[14] | ((uint32_t)bs[15] << 8);
  nf = bs[16];
  fsz = *(const uint32_t*)(bs + 36);
  rc = *(const uint32_t*)(bs + 44);
  if (!spc || !nf || !fsz || rc < 2) return 0;
  lba = first + rsvd + (uint64_t)nf * fsz + (uint64_t)(rc - 2u) * spc;
  n = spc > 8u ? 8u : spc;
  for (s = 0; s < n; s++) {
    if (raw_io(0, lba + s, 1) != 0) return 0;
    for (k = 0; k < 512u; k += 32u) {
      const uint8_t* e = N.buf + k;
      int i, ok = 1;
      if (e[0] == 0) return 0;                       /* fim do diretorio */
      if (e[0] == 0xE5 || e[11] == 0x0F || !(e[11] & 0x08)) continue;
      for (i = 0; i < 11; i++)
        if (e[i] != (uint8_t)want[i]) ok = 0;
      return ok;                                     /* uma so entrada de rotulo */
    }
  }
  return 0;
}

/* Procura na GPT a particao basic data com FAT rotulado SODOSHD. */
static int find_part(void) {
  static const uint8_t basic[16] = {0xA2, 0xA0, 0xD0, 0xEB, 0xE5, 0xB9, 0x33, 0x44,
                                    0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7};
  uint64_t ent_lba;
  uint32_t n_ent, ent_sz, i, j, per;
  if (raw_io(0, 1, 1) != 0) return -1;
  if (N.buf[0] != 'E' || N.buf[1] != 'F' || N.buf[2] != 'I' || N.buf[3] != ' ' ||
      N.buf[4] != 'P' || N.buf[5] != 'A' || N.buf[6] != 'R' || N.buf[7] != 'T') {
    nlog("[nvme] SSD sem GPT\n");
    return -1;
  }
  ent_lba = *(uint64_t*)(N.buf + 72);
  n_ent = *(uint32_t*)(N.buf + 80);
  ent_sz = *(uint32_t*)(N.buf + 84);
  if (ent_sz < 128 || ent_sz > 512 || (512 % ent_sz) || n_ent > 1024) return -1;
  per = 512u / ent_sz;
  for (i = 0; i < (n_ent + per - 1) / per; i++) {
    uint8_t sec[512];
    if (raw_io(0, ent_lba + i, 1) != 0) return -1;
    copy(sec, N.buf, 512u);
    for (j = 0; j < per; j++) {
      const uint8_t* e = sec + j * ent_sz;
      uint64_t first = *(const uint64_t*)(e + 32), last = *(const uint64_t*)(e + 40);
      int k, same = 1;
      for (k = 0; k < 16; k++)
        if (e[k] != basic[k]) same = 0;
      if (!same || last < first || last >= N.ns_secs) continue;
      if (last - first + 1u > 0xFFFFFFFFull) continue;
      if (raw_io(0, first, 1) != 0) return -1;
      /* BitLocker: o setor 0 vira "-FVE-FS-" e o FAT so existe decifrado
       * pelo Windows. O GRUB e o SODOS nao leem: tem de descriptografar. */
      if (N.buf[3] == '-' && N.buf[4] == 'F' && N.buf[5] == 'V' && N.buf[6] == 'E' &&
          N.buf[7] == '-' && N.buf[8] == 'F' && N.buf[9] == 'S' && N.buf[10] == '-') {
        log_hex("[nvme] particao com BitLocker (-FVE-FS-) no setor ", (uint32_t)first);
        nlog("[nvme] se for a SODOSHD: no Windows, manage-bde -off <letra>:\n");
        continue;
      }
      if (!is_label(N.buf) && !root_label(first)) continue;
      N.part_lba = first;
      N.part_secs = (uint32_t)(last - first + 1u);
      return 0;
    }
  }
  nlog("[nvme] nenhuma particao FAT com rotulo SODOSHD\n");
  return -1;
}

/* ---- trava do driver ----
 * O cn (o SSD que o codigo de baixo usa) e um so para todos. Uma CPU com o
 * cn num SSD de fora (WSL.EXE gravando no Linux) e outra gravando o D: ao
 * mesmo tempo mandariam os dados do D: para o disco errado. Toda entrada
 * publica pega esta trava com as interrupcoes desligadas e devolve o cn ao
 * nv antes de soltar. Na tela azul (fs_panic) a CPU que caiu pode ser a dona
 * da trava e as outras estao paradas: grava sem ela, com o cn no nv. */
static volatile int nv_lk;

static uint64_t lk_on(void) {
  uint64_t f;
  __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory");
  if (!fs_panic)
    while (__atomic_exchange_n(&nv_lk, 1, __ATOMIC_ACQUIRE))
      while (nv_lk) __asm__ volatile ("pause");
  cn = &nv;
  return f;
}

static void lk_off(uint64_t f) {
  cn = &nv;
  if (!fs_panic) __atomic_store_n(&nv_lk, 0, __ATOMIC_RELEASE);
  if (f & 0x200u) __asm__ volatile ("sti" ::: "memory");
}

static int init_u(void) {
  int bus, dev, fun;
  if (N.state == 1) return 0;
  if (N.state < 0) return N.state;
  N.state = -1;
  if (!mm_ready()) return -1;
  N.raw = 0;
  for (bus = 0; bus < 256; bus++) {
    for (dev = 0; dev < 32; dev++) {
      int nf = 1;
      for (fun = 0; fun < nf; fun++) {
        uint32_t id = pci_rd(bus, dev, fun, 0);
        if (id == 0xFFFFFFFFu || id == 0) continue;
        if (fun == 0 && (pci_rd(bus, dev, 0, 0x0C) & 0x00800000u)) nf = 8;
        if ((pci_rd(bus, dev, fun, 0x08) >> 8) != 0x010802u) continue;
        log_hex("[nvme] controlador ", (uint32_t)((bus << 8) | (dev << 3) | fun));
        if (ctrl_up(bus, dev, fun) != 0) continue;
        nlog("[nvme] ");
        nlog(N.name);
        nlog("\n");
        if (!N.first_bdf) N.first_bdf = 0x10000u | (uint32_t)((bus << 8) | (dev << 3) | fun);
        if (find_part() != 0) continue;
        nlog("[nvme] ");
        nlog(N.name);
        log_hex(": particao SODOSHD no setor ", (uint32_t)N.part_lba);
        N.state = 1;
        N.raw = 1;
        return 0;
      }
    }
  }
  /* Sem SODOSHD: o primeiro SSD ainda serve para leitura crua (WSL). */
  if (N.first_bdf) {
    uint32_t b = N.first_bdf & 0xFFFFu;
    if (ctrl_up((int)(b >> 8), (int)((b >> 3) & 31u), (int)(b & 7u)) == 0) {
      N.raw = 1;
      nlog("[nvme] sem SODOSHD; SSD so para leitura crua\n");
    }
  }
  nlog("[nvme] nada encontrado\n");
  return -1;
}

int nvme_init(void) {
  uint64_t f = lk_on();
  int r = init_u();
  lk_off(f);
  return r;
}

/* ---- leitura crua do namespace 1 inteiro (so leitura, nunca grava) ----
 * Para o WSL.EXE ler o NTFS do Windows. Inicializa o driver se preciso. */
static int raw_read_cn(uint64_t lba, uint32_t count, uint8_t* p) {
  if (!N.raw || !p || count == 0) return -2;
  if (lba >= N.ns_secs || count > N.ns_secs - lba) return -1;
  while (count) {
    uint32_t k = count > N.max_sec ? N.max_sec : count;
    if (raw_io(0, lba, k) != 0) return -3;
    copy(p, N.buf, k * 512u);
    p += k * 512u;
    lba += k;
    count -= k;
  }
  return 0;
}

int nvme_raw_read(uint64_t lba, uint32_t count, void* buf) {
  uint64_t f = lk_on();
  int r;
  if (!N.raw && N.state == 0) init_u();
  r = raw_read_cn(lba, count, (uint8_t*)buf);
  lk_off(f);
  return r;
}

uint64_t nvme_raw_sectors(void) {
  uint64_t f = lk_on();
  uint64_t r;
  if (!N.raw && N.state == 0) init_u();
  r = N.raw ? N.ns_secs : 0;
  lk_off(f);
  return r;
}

/* ---- os outros SSDs ----
 * Liga cada controlador NVMe que nao e o do nv (comparando o BAR, porque o
 * nv nao guarda o barramento) com a mesma ctrl_up. O ctrl_up desliga e
 * religa o controlador: so serve para SSDs que o SODOS nao usa, e e o caso,
 * porque o D: fica no nv. Chamar com a trava. */
static void procura_outros(void) {
  int bus, dev, fun;
  if (n_outros >= 0) return;
  if (!nv.raw && nv.state == 0) init_u();
  n_outros = 0;
  if (!mm_ready()) return;
  for (bus = 0; bus < 256; bus++) {
    for (dev = 0; dev < 32; dev++) {
      int nf = 1;
      for (fun = 0; fun < nf; fun++) {
        uint32_t id = pci_rd(bus, dev, fun, 0), bar0, bar1;
        uint64_t base;
        struct nv* o;
        if (id == 0xFFFFFFFFu || id == 0) continue;
        if (fun == 0 && (pci_rd(bus, dev, 0, 0x0C) & 0x00800000u)) nf = 8;
        if ((pci_rd(bus, dev, fun, 0x08) >> 8) != 0x010802u) continue;
        bar0 = pci_rd(bus, dev, fun, 0x10);
        bar1 = ((bar0 & 6u) == 4u) ? pci_rd(bus, dev, fun, 0x14) : 0;
        base = ((uint64_t)bar1 << 32) | (bar0 & ~0xFu);
        if (nv.raw && (uint64_t)(uintptr_t)nv.bar == base) continue;
        if (n_outros >= NV_OUTROS) {
          nlog("[nvme] mais SSDs do que cabem em outros[]\n");
          return;
        }
        o = &outros[n_outros];
        zero(o, sizeof *o);
        log_hex("[nvme] outro SSD, PCI ", (uint32_t)((bus << 8) | (dev << 3) | fun));
        cn = o;
        if (ctrl_up(bus, dev, fun) == 0) {
          N.raw = 1;
          N.state = -1;              /* sem particao do SODOS: nada de nvme_read/write */
          N.first_bdf = 0x10000u | (uint32_t)((bus << 8) | (dev << 3) | fun);
          nlog("[nvme] ");
          nlog(N.name);
          nlog("\n");
          n_outros++;
        }
        cn = &nv;
      }
    }
  }
}

int nvme_disk_count(void) {
  uint64_t f = lk_on();
  int r;
  procura_outros();
  r = 1 + n_outros;
  lk_off(f);
  return r;
}

int nvme_disk_read(int disk, uint64_t lba, uint32_t count, void* buf) {
  uint64_t f = lk_on();
  int r = -2;
  procura_outros();
  if (disk == 0) {
    if (!N.raw && N.state == 0) init_u();
    r = raw_read_cn(lba, count, (uint8_t*)buf);
  } else if (disk >= 1 && disk <= n_outros) {
    cn = &outros[disk - 1];
    r = raw_read_cn(lba, count, (uint8_t*)buf);
  }
  lk_off(f);
  return r;
}

int nvme_disk_info(int disk, nvme_disk_info_t* out) {
  uint64_t f;
  struct nv* d;
  int i, r;
  if (!out) return -1;
  f = lk_on();
  procura_outros();
  if (disk == 0) {
    if (!nv.raw && nv.state == 0) init_u();
    d = &nv;
  } else if (disk >= 1 && disk <= n_outros) {
    d = &outros[disk - 1];
  } else {
    lk_off(f);
    return -1;
  }
  out->sectors = d->raw ? d->ns_secs : 0;
  out->part_lba = disk == 0 && d->state == 1 ? d->part_lba : 0;
  out->part_secs = disk == 0 && d->state == 1 ? d->part_secs : 0;
  out->pci = d->first_bdf & 0xFFFFu;
  for (i = 0; i < 40; i++) out->name[i] = d->name[i];
  out->name[40] = 0;
  r = d->raw ? 0 : -2;
  lk_off(f);
  return r;
}

/* ---- janelas: uma particao de um SSD de fora, para a VM do WSL ----
 * A particao vem da GPT do proprio SSD (o programa so diz o numero). Gravar
 * so em particao do Linux (dados ou swap), nunca no SSD do D: (disco 0), e
 * cada acesso e relativo a particao e recusado se passa do fim dela. As
 * gravacoes nao fazem flush sozinhas: o virtio-blk manda o FLUSH dele, que
 * vira nvme_part_flush. */
/* Cada programa que abre ganha a sua janela, com o pid dele: uma VM nunca
 * usa nem fecha a de outra. A mesma particao so pode estar aberta por mais
 * de um se ninguem grava nela (duas montagens rw do mesmo ext4 o
 * corrompem). O numero devolvido e slot + NV_GEN * geracao: um numero velho
 * de um slot que foi reaproveitado nao vale mais. Quem sai sem fechar tem as
 * janelas fechadas por nvme_part_release_pid (kexp_release_pid). Nome novo
 * (janelas2) porque o layout mudou: o TROCA da memoria nova a ela. */
#define NV_JANELAS 4
#define NV_GEN 16
struct janela {
  int on, disk, part, rw;
  uint64_t lba, secs;
  uint32_t pid;                /* dono (mod_current_pid de quem abriu) */
  uint32_t gen;                /* muda a cada abertura do slot */
};
static struct janela janelas2[NV_JANELAS];
static uint32_t janela_gen;

/* Slot da janela h, ou -1 se h nao e uma janela aberta agora. */
static int jslot(int h) {
  int i;
  if (h < 0) return -1;
  i = h % NV_GEN;
  if (i >= NV_JANELAS || !janelas2[i].on || (uint32_t)(h / NV_GEN) != janelas2[i].gen) return -1;
  return i;
}

static int guid_eq(const uint8_t* a, const uint8_t* b) {
  int i;
  for (i = 0; i < 16; i++)
    if (a[i] != b[i]) return 0;
  return 1;
}

/* Linux filesystem data 0FC63DAF-8483-4772-8E79-3D69D8477DE4 e
 * Linux swap 0657FD6D-A4AB-43C4-84E5-0933C84B4F4F, na ordem do disco. */
static const uint8_t g_linux[16] = {0xAF, 0x3D, 0xC6, 0x0F, 0x83, 0x84, 0x72, 0x47,
                                    0x8E, 0x79, 0x3D, 0x69, 0xD8, 0x47, 0x7D, 0xE4};
static const uint8_t g_swap[16] = {0x6D, 0xFD, 0x57, 0x06, 0xAB, 0xA4, 0xC4, 0x43,
                                   0x84, 0xE5, 0x09, 0x33, 0xC8, 0x4B, 0x4F, 0x4F};

/* SSD da janela: 0 = o do D: (so leitura), 1.. = outros[]. Com a trava.
 * 0 se o disco nao existe. */
static struct nv* disco_nv(int disk) {
  if (disk == 0) {
    if (!nv.raw && nv.state == 0) init_u();
    return nv.raw ? &nv : 0;
  }
  if (disk >= 1 && disk <= n_outros) return &outros[disk - 1];
  return 0;
}

/* Acha a entrada part (1..) da GPT do SSD em cn. 0 ok. */
static int gpt_part(int part, uint64_t* first, uint64_t* last, uint8_t* tipo) {
  uint8_t h[512], s[512];
  uint64_t el;
  uint32_t n, esz, i;
  if (part < 1 || raw_read_cn(1, 1, h) != 0) return -1;
  if (h[0] != 'E' || h[1] != 'F' || h[2] != 'I' || h[3] != ' ' || h[4] != 'P' || h[5] != 'A' ||
      h[6] != 'R' || h[7] != 'T')
    return -1;
  el = *(uint64_t*)(h + 72);
  n = *(uint32_t*)(h + 80);
  esz = *(uint32_t*)(h + 84);
  if (esz < 128 || esz > 512 || (512u % esz) || (uint32_t)part > n) return -1;
  i = (uint32_t)part - 1u;
  if (raw_read_cn(el + (i * esz) / 512u, 1, s) != 0) return -1;
  copy(tipo, s + (i * esz) % 512u, 16u);
  *first = *(uint64_t*)(s + (i * esz) % 512u + 32);
  *last = *(uint64_t*)(s + (i * esz) % 512u + 40);
  if (!*first || *last < *first || *last >= N.ns_secs) return -1;
  return 0;
}

int nvme_part_open(int disk, int part, int rw, uint32_t pid, nvme_part_info_t* out) {
  uint64_t f = lk_on(), first = 0, last = 0;
  uint8_t tipo[16];
  int h, livre = -1, r;
  struct janela* j;
  procura_outros();
  /* o SSD do D: (disco 0): so leitura, e nunca a propria SODOSHD */
  if ((disk == 0 && rw) || !disco_nv(disk)) {
    r = -1;
    goto fim;
  }
  cn = disco_nv(disk);
  if (gpt_part(part, &first, &last, tipo) != 0) {
    r = -2;
    goto fim;
  }
  if (disk == 0 && nv.state == 1 && first < nv.part_lba + nv.part_secs &&
      last >= nv.part_lba) {
    r = -1;
    goto fim;
  }
  if (rw && !guid_eq(tipo, g_linux) && !guid_eq(tipo, g_swap)) {
    r = -3;                            /* NTFS, EFI...: so leitura */
    goto fim;
  }
  for (h = 0; h < NV_JANELAS; h++) {
    j = &janelas2[h];
    if (!j->on) {
      if (livre < 0) livre = h;
      continue;
    }
    /* mesma particao aberta por outro: so se ninguem grava */
    if (j->disk == disk && j->part == part && (rw || j->rw)) {
      log_hex("[nvme] janela recusada: particao em uso com gravacao, pid ", j->pid);
      r = -5;
      goto fim;
    }
  }
  if (livre < 0) {
    r = -4;
    goto fim;
  }
  j = &janelas2[livre];
  janela_gen = janela_gen % 0x7FFFFFu + 1u;
  j->on = 1;
  j->disk = disk;
  j->part = part;
  j->rw = rw ? 1 : 0;
  j->lba = first;
  j->secs = last - first + 1u;
  j->pid = pid;
  j->gen = janela_gen;
  if (out) {
    out->lba = first;
    out->secs = last - first + 1u;
  }
  log_hex(rw ? "[nvme] janela de GRAVACAO, disco/particao " : "[nvme] janela so leitura, disco/particao ",
          ((uint32_t)disk << 16) | (uint32_t)part);
  r = livre + (int)(NV_GEN * j->gen);
fim:
  lk_off(f);
  return r;
}

int nvme_part_io(int h, int write, uint64_t lba, uint32_t count, void* buf) {
  uint64_t f;
  uint8_t* p = (uint8_t*)buf;
  struct janela* j;
  int r = 0;
  int i;
  if (!p || count == 0) return -2;
  f = lk_on();
  i = jslot(h);
  j = i >= 0 ? &janelas2[i] : 0;
  if (!j || !disco_nv(j->disk)) {
    r = -2;
  } else if (write && (!j->rw || j->disk == 0)) {
    r = -4;
  } else if (lba >= j->secs || count > j->secs - lba) {
    r = -1;
  } else {
    cn = disco_nv(j->disk);
    lba += j->lba;
    while (count) {
      uint32_t k = count > N.max_sec ? N.max_sec : count;
      if (write) copy(N.buf, p, k * 512u);
      if (raw_io(write, lba, k) != 0) {
        r = -3;
        break;
      }
      if (!write) copy(p, N.buf, k * 512u);
      p += k * 512u;
      lba += k;
      count -= k;
    }
  }
  lk_off(f);
  return r;
}

/* Flush do SSD da janela no slot i. Chamar com a trava. */
static int flush_slot(int i) {
  struct janela* j = &janelas2[i];
  if (!j->on || j->disk < 1 || j->disk > n_outros) return -2;
  cn = &outros[j->disk - 1];
  return flush() == 0 ? 0 : -3;
}

int nvme_part_flush(int h) {
  uint64_t f = lk_on();
  int i = jslot(h);
  int r = i >= 0 ? flush_slot(i) : -2;
  lk_off(f);
  return r;
}

/* Fecha a janela h, so se for de pid (0 = qualquer dono). Grava o cache do
 * SSD antes. */
void nvme_part_close(int h, uint32_t pid) {
  uint64_t f = lk_on();
  int i = jslot(h);
  if (i >= 0 && (!pid || janelas2[i].pid == pid)) {
    if (janelas2[i].rw) flush_slot(i);
    janelas2[i].on = 0;
  }
  lk_off(f);
}

/* O programa pid saiu: fecha as janelas dele (com flush). */
void nvme_part_release_pid(uint32_t pid) {
  uint64_t f;
  int i;
  if (!pid) return;
  f = lk_on();
  for (i = 0; i < NV_JANELAS; i++) {
    if (!janelas2[i].on || janelas2[i].pid != pid) continue;
    if (janelas2[i].rw) flush_slot(i);
    janelas2[i].on = 0;
    log_hex("[nvme] janela fechada na saida do pid ", pid);
  }
  lk_off(f);
}

/* Temperatura do SSD (log SMART 02h, bytes 1-2 em kelvin), graus C; -1000
 * sem SSD ou se o controlador recusou. Usa o buffer do identify (so no init). */
int nvme_temp_c(void) {
  uint32_t c[16];
  unsigned k;
  uint64_t f = lk_on();
  int r = -1000;
  if (!N.raw && N.state != 1) goto fim;
  cmd_clear(c);
  c[0] = 0x02;                       /* Get Log Page */
  c[1] = 0xFFFFFFFFu;                /* todos os namespaces */
  set_prp(c, N.idb, 512u);
  c[10] = 0x02u | ((512u / 4u - 1u) << 16);
  if (submit(0, c) != 0) goto fim;
  k = (unsigned)N.idb[1] | ((unsigned)N.idb[2] << 8);
  if (k >= 200u && k <= 400u) r = (int)k - 273;
fim:
  lk_off(f);
  return r;
}

/* Sem trava: so leem campos do nv que nao mudam depois do init. */
uint32_t nvme_sectors(void) { return nv.state == 1 ? nv.part_secs : 0; }
uint64_t nvme_part_lba(void) { return nv.part_lba; }
const char* nvme_name(void) { return nv.name; }

static int nvme_io(int write, uint32_t lba, uint32_t count, uint8_t* p) {
  uint64_t f;
  int r = 0;
  if (!p || count == 0) return -2;
  f = lk_on();
  if (N.state != 1) {
    r = -2;
  } else if (lba >= N.part_secs || count > N.part_secs - lba) {
    r = -1;
  } else {
    while (count) {
      uint32_t k = count > N.max_sec ? N.max_sec : count;
      if (write) copy(N.buf, p, k * 512u);
      if (raw_io(write, N.part_lba + lba, k) != 0) {
        r = -3;
        break;
      }
      if (!write) copy(p, N.buf, k * 512u);
      p += k * 512u;
      lba += k;
      count -= k;
    }
    if (!r && write && flush() != 0) r = -3;
  }
  lk_off(f);
  return r;
}

int nvme_read(uint32_t lba, uint32_t count, void* buf) {
  return nvme_io(0, lba, count, (uint8_t*)buf);
}

int nvme_write(uint32_t lba, uint32_t count, const void* buf) {
  return nvme_io(1, lba, count, (uint8_t*)(uintptr_t)buf);
}
