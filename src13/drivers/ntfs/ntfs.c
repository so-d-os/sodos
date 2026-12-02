/*
 * ntfs.c - NTFS.DLL: leitura de NTFS, somente leitura (contrato em fs/fsdrv.h).
 *
 * O kernel so carrega este DLL quando uma unidade NTFS e montada (mount nvme,
 * mount de uma particao 0x07). Nao ha nenhuma funcao de gravacao: o ops tem
 * abi FSDRV_ABI_ENTRY e mkdir/write/remove/rename/rmdir nulos, entao o
 * drives.c trata a unidade como somente leitura.
 *
 * Le: $MFT (com $ATTRIBUTE_LIST, MFT fragmentado), pastas pelo indice $I30
 * (B+ de $INDEX_ROOT/$INDEX_ALLOCATION), $DATA residente e nao residente
 * (trechos esparsos e alem do tamanho valido viram zeros), nomes UTF-16
 * comparados pela tabela $UpCase, datas do $STANDARD_INFORMATION.
 * Recusa (read -1): $DATA comprimido (LZNT1), criptografado (EFS) e arquivos
 * com ponto de reanalise (WOF/CompactOS, symlink). Fase 2: LZNT1, junctions.
 *
 * Nomes: UTF-16 -> CP850. Um nome que nao cabe em 31 (items) ou tem caractere
 * fora do CP850 sai como apelido "PREFIXO~HEX", HEX = numero do registro no
 * MFT; a busca entende o apelido. Tamanhos acima de 4 GB saem 0xFFFFFFFF e so
 * os primeiros 4 GB sao lidos (o contrato e de 32 bits).
 *
 * O driver so cede a CPU (host->yield) com o estado consistente: entre
 * trechos de uma leitura (a posicao em uso fica marcada busy) e entre blocos
 * INDX de uma listagem (buffers da propria chamada).
 *
 * Roda no contexto do kernel: gcc -m64 -mno-sse -mno-red-zone, sem libc.
 */
#include <stdint.h>
#include "fsdrv.h"

#define NTFS_NAME "NTFS"
#define PATH_MAX 260
#define BB_BYTES (64u * 1024u)         /* buffer de passagem */
#define RUN_MAX (1024u * 1024u)        /* leitura direta: ate 1 MB por vez */
#define POS_N 8u                       /* arquivos abertos guardados */
#define RC_N 16u                       /* registros do MFT guardados */
#define PC_N 64u                       /* caminho -> registro guardados */
#define DEPTH_MAX 24
#define MFT_ROOT 5u
#define MFT_UPCASE 10u
#define MFT_BITMAP 6u
#define MFT_VOLUME 3u
#define REF_MASK 0x0000FFFFFFFFFFFFull

#define AT_STD 0x10u
#define AT_LIST 0x20u
#define AT_FNAME 0x30u
#define AT_VOLINFO 0x70u
#define AT_DATA 0x80u
#define AT_IROOT 0x90u
#define AT_IALLOC 0xA0u
#define AT_REPARSE 0xC0u
#define AT_END 0xFFFFFFFFu

struct run {
  uint64_t vcn;
  uint64_t lcn;     /* ~0 = esparso */
  uint64_t len;
};

/* Um atributo inteiro (todas as extensoes juntas). */
struct attr {
  int resident;
  uint8_t* val;     /* residente: copia (alloc) */
  uint32_t vlen;
  struct run* runs; /* nao residente (alloc) */
  uint32_t nruns;
  uint64_t size, init;
  uint16_t flags;
};

struct fpos {
  char path[PATH_MAX];
  struct attr a;
  uint32_t stamp;
  int busy;
  int valid;
};

struct rcent {
  uint64_t mft;
  uint32_t stamp;
  int valid;
  uint8_t* buf;     /* rec bytes, ja com fixup */
};

struct pcent {
  char path[PATH_MAX];
  uint64_t mft;
  int valid;
};

struct vol {
  const struct fsdrv_host* h;
  uint32_t disk, lba;               /* inicio da particao, setores de 512 */
  uint32_t csize;                   /* bytes por cluster */
  uint32_t rec;                     /* bytes por registro do MFT */
  uint32_t idx;                     /* bytes por bloco INDX */
  uint64_t nclus;
  uint64_t mft_lcn;
  struct attr mft;                  /* $DATA do $MFT */
  uint16_t* upcase;                 /* 65536 entradas; 0 = dobra simples */
  uint8_t* bb;                      /* BB_BYTES */
  uint8_t* rb;                      /* um registro */
  uint64_t free_clus;               /* ~0 = nao contado */
  struct fpos pos[POS_N];
  uint32_t pos_tick;
  struct rcent rc[RC_N];
  uint32_t rc_tick;
  struct pcent pc[PC_N];
  uint32_t pc_next;
  int dirty;
};

/* Um nome achado numa pasta. */
struct fent {
  uint64_t mft;
  uint64_t parent;
  uint64_t size;
  uint64_t mtime;
  uint32_t flags;                   /* FILE_NAME flags; 0x10000000 = pasta */
  uint8_t ns;                       /* 0 POSIX, 1 Win32, 2 DOS, 3 Win32+DOS */
  uint8_t nlen;
  uint16_t name[255];
};

/* ---------- utilitarios ---------- */
static uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32(const uint8_t* p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint64_t rd64(const uint8_t* p) { return (uint64_t)rd32(p) | (uint64_t)rd32(p + 4) << 32; }

static void mcopy(void* d, const void* s, uint32_t n) {
  uint8_t* a = (uint8_t*)d;
  const uint8_t* b = (const uint8_t*)s;
  while (n--) *a++ = *b++;
}

static void mzero(void* d, uint32_t n) {
  uint8_t* a = (uint8_t*)d;
  while (n--) *a++ = 0;
}

static void scopy(char* d, const char* s, int max) {
  int i = 0;
  if (max < 1) return;
  while (s[i] && i < max - 1) {
    d[i] = s[i];
    i++;
  }
  d[i] = 0;
}

static int seq(const char* a, const char* b) {
  while (*a && *a == *b) {
    a++;
    b++;
  }
  return *a == *b;
}

/* CP850 <-> Unicode, igual ao fs/fat.c. */
static const uint16_t cp850_hi[128] = {
  0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7,
  0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
  0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9,
  0x00FF, 0x00D6, 0x00DC, 0x00F8, 0x00A3, 0x00D8, 0x00D7, 0x0192,
  0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA,
  0x00BF, 0x00AE, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
  0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x00C1, 0x00C2, 0x00C0,
  0x00A9, 0x2563, 0x2551, 0x2557, 0x255D, 0x00A2, 0x00A5, 0x2510,
  0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x00E3, 0x00C3,
  0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x00A4,
  0x00F0, 0x00D0, 0x00CA, 0x00CB, 0x00C8, 0x0131, 0x00CD, 0x00CE,
  0x00CF, 0x2518, 0x250C, 0x2588, 0x2584, 0x00A6, 0x00CC, 0x2580,
  0x00D3, 0x00DF, 0x00D4, 0x00D2, 0x00F5, 0x00D5, 0x00B5, 0x00FE,
  0x00DE, 0x00DA, 0x00DB, 0x00D9, 0x00FD, 0x00DD, 0x00AF, 0x00B4,
  0x00AD, 0x00B1, 0x2017, 0x00BE, 0x00B6, 0x00A7, 0x00F7, 0x00B8,
  0x00B0, 0x00A8, 0x00B7, 0x00B9, 0x00B3, 0x00B2, 0x25A0, 0x00A0,
};

static uint16_t oem_to_uni(unsigned char c) { return c < 0x80 ? c : cp850_hi[c - 0x80]; }

/* 0 se o caractere nao existe em CP850 (ou e controle). */
static unsigned char uni_to_oem(uint16_t u) {
  int i;
  if (u >= 0x20 && u < 0x80) return (unsigned char)u;
  if (u < 0x80) return 0;
  for (i = 0; i < 128; i++)
    if (cp850_hi[i] == u) return (unsigned char)(0x80 + i);
  return 0;
}

static uint16_t up(const struct vol* v, uint16_t u) {
  if (v->upcase) return v->upcase[u];
  if (u >= 'a' && u <= 'z') return (uint16_t)(u - 32);
  if (u >= 0xE0 && u <= 0xFE && u != 0xF7) return (uint16_t)(u - 32);
  return u;
}

/* Colacao de nomes do NTFS: maiusculas pela $UpCase, depois o tamanho. */
static int name_cmp(const struct vol* v, const uint16_t* a, uint32_t na, const uint16_t* b,
                    uint32_t nb) {
  uint32_t i, n = na < nb ? na : nb;
  for (i = 0; i < n; i++) {
    uint16_t x = up(v, a[i]), y = up(v, b[i]);
    if (x != y) return x < y ? -1 : 1;
  }
  return na == nb ? 0 : (na < nb ? -1 : 1);
}

/* 100 ns desde 1601 (UTC) -> data e hora no formato FAT. */
static void nt_time(uint64_t t, uint16_t* date, uint16_t* time) {
  static const uint8_t mdays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
  uint64_t s = t / 10000000ull;
  uint32_t days, secs, y = 1601, m = 0;
  *date = 0;
  *time = 0;
  if (s < 11960467200ull) return;        /* antes de 1980 */
  days = (uint32_t)(s / 86400u);
  secs = (uint32_t)(s % 86400u);
  for (;;) {
    uint32_t yl = ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0) ? 366 : 365;
    if (days < yl) break;
    days -= yl;
    y++;
  }
  if (y > 2107) return;
  for (m = 0; m < 12; m++) {
    uint32_t ml = mdays[m];
    if (m == 1 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) ml = 29;
    if (days < ml) break;
    days -= ml;
  }
  *date = (uint16_t)(((y - 1980) << 9) | ((m + 1) << 5) | (days + 1));
  *time = (uint16_t)(((secs / 3600) << 11) | (((secs / 60) % 60) << 5) | ((secs % 60) / 2));
}

/* ---------- disco ---------- */
/* n setores de 512 a partir do byte pos da particao (pos multiplo de 512). */
static int rd_sec(struct vol* v, uint64_t pos, uint32_t n, void* buf) {
  uint64_t lba = (uint64_t)v->lba + pos / 512u;
  if (lba + n > 0xFFFFFFFFull) return -1;  /* host->read e de 32 bits */
  return v->h->read(v->disk, (uint32_t)lba, n, buf);
}

/* Aplica a sequencia de atualizacao (um uint16 a cada 512 bytes). 0 ok. */
static int fixup(uint8_t* b, uint32_t size) {
  uint32_t off = rd16(b + 4), cnt = rd16(b + 6), i;
  uint16_t usn;
  if (cnt == 0 || off + cnt * 2u > size || (cnt - 1u) * 512u > size) return -1;
  usn = rd16(b + off);
  for (i = 1; i < cnt; i++) {
    uint8_t* e = b + i * 512u - 2u;
    if (rd16(e) != usn) return -1;
    e[0] = b[off + i * 2u];
    e[1] = b[off + i * 2u + 1u];
  }
  return 0;
}

static void attr_free(struct vol* v, struct attr* a) {
  if (a->val) v->h->free(a->val);
  if (a->runs) v->h->free(a->runs);
  mzero(a, sizeof(*a));
}

/* Le len bytes a partir de off do atributo nao residente a. Alem de init
 * (tamanho valido) e nos trechos esparsos, zeros. Quantos bytes; <0 erro. */
static int nr_read(struct vol* v, const struct attr* a, uint64_t off, uint32_t len, uint8_t* dst,
                   int may_yield) {
  uint32_t done = 0;
  while (done < len) {
    uint64_t pos = off + done, vcn, end;
    uint32_t i, n;
    const struct run* r = 0;
    if (pos >= a->init) {
      mzero(dst + done, len - done);
      return (int)len;
    }
    vcn = pos / v->csize;
    for (i = 0; i < a->nruns; i++)
      if (vcn >= a->runs[i].vcn && vcn < a->runs[i].vcn + a->runs[i].len) {
        r = &a->runs[i];
        break;
      }
    if (!r) return done ? (int)done : -1;
    end = (r->vcn + r->len) * v->csize;
    if (end > a->init) end = a->init;
    n = len - done;
    if ((uint64_t)n > end - pos) n = (uint32_t)(end - pos);
    if (n > RUN_MAX) n = RUN_MAX;
    if (r->lcn == ~0ull) {
      mzero(dst + done, n);
    } else {
      uint64_t dpos = r->lcn * v->csize + (pos - r->vcn * v->csize);
      uint32_t so = (uint32_t)(dpos % 512u);
      if (so == 0 && n >= 512u && (uintptr_t)(dst + done) >= 0x100000u) {
        n &= ~511u;
        if (rd_sec(v, dpos, n / 512u, dst + done) != 0) return done ? (int)done : -1;
      } else {
        uint32_t secs;
        if (n > BB_BYTES - so) n = BB_BYTES - so;
        secs = (so + n + 511u) / 512u;
        if (rd_sec(v, dpos - so, secs, v->bb) != 0) return done ? (int)done : -1;
        mcopy(dst + done, v->bb + so, n);
      }
    }
    done += n;
    if (may_yield) v->h->yield();
  }
  return (int)done;
}

/* ---------- registros do MFT ---------- */
/* Registro mft para out (v->rec bytes), com fixup. 0 ok. */
static int rec_read(struct vol* v, uint64_t mft, uint8_t* out) {
  uint32_t i, best = 0;
  for (i = 0; i < RC_N; i++)
    if (v->rc[i].valid && v->rc[i].mft == mft) {
      v->rc[i].stamp = ++v->rc_tick;
      mcopy(out, v->rc[i].buf, v->rec);
      return 0;
    }
  if (nr_read(v, &v->mft, mft * v->rec, v->rec, out, 0) != (int)v->rec) return -1;
  if (rd32(out) != 0x454C4946u /* FILE */ || fixup(out, v->rec) != 0) return -1;
  if (!(rd16(out + 0x16) & 1u)) return -1;        /* registro livre */
  if (rd16(out + 0x14) >= v->rec) return -1;
  for (i = 0; i < RC_N; i++) {
    if (!v->rc[i].buf) continue;
    if (!v->rc[i].valid) {
      best = i;
      break;
    }
    if (v->rc[i].stamp < v->rc[best].stamp || !v->rc[best].buf) best = i;
  }
  if (v->rc[best].buf) {
    mcopy(v->rc[best].buf, out, v->rec);
    v->rc[best].mft = mft;
    v->rc[best].valid = 1;
    v->rc[best].stamp = ++v->rc_tick;
  }
  return 0;
}

/* Proximo atributo do registro b a partir de *off; 0 no fim. */
static const uint8_t* attr_next(const struct vol* v, const uint8_t* b, uint32_t* off) {
  const uint8_t* a;
  uint32_t len;
  if (*off + 16u > v->rec) return 0;
  a = b + *off;
  if (rd32(a) == AT_END) return 0;
  len = rd32(a + 4);
  if (len < 16u || *off + len > v->rec) return 0;
  *off += len;
  return a;
}

/* 1 se o atributo a tem o tipo e o nome (UTF-16, nlen; 0 = sem nome). */
static int attr_is(const struct vol* v, const uint8_t* a, uint32_t type, const uint16_t* name,
                   uint32_t nlen) {
  uint32_t i, an = a[9];
  const uint8_t* p = a + rd16(a + 10);
  if (rd32(a) != type || an != nlen) return 0;
  for (i = 0; i < nlen; i++)
    if (up(v, rd16(p + i * 2u)) != up(v, name[i])) return 0;
  return 1;
}

/* Acrescenta a lista de trechos do atributo nao residente x em a. 0 ok. */
static int runs_add(struct vol* v, struct attr* a, const uint8_t* x) {
  const uint8_t* p = x + rd16(x + 0x20);
  const uint8_t* end = x + rd32(x + 4);
  uint64_t vcn = rd64(x + 0x10), lcn = 0;
  uint32_t n = 0, cap;
  const uint8_t* q;
  struct run* nr;
  /* conta */
  for (q = p; q < end && *q; n++) q += 1u + (*q & 15u) + (*q >> 4);
  if (!n) return 0;
  cap = a->nruns + n;
  nr = (struct run*)v->h->alloc(cap * (uint32_t)sizeof(struct run));
  if (!nr) return -1;
  if (a->runs) {
    mcopy(nr, a->runs, a->nruns * (uint32_t)sizeof(struct run));
    v->h->free(a->runs);
  }
  a->runs = nr;
  while (p < end && *p) {
    uint32_t ls = *p & 15u, os = *p >> 4, i;
    uint64_t len = 0;
    int64_t d = 0;
    if (ls == 0 || ls > 8 || os > 8 || p + 1 + ls + os > end) return -1;
    for (i = 0; i < ls; i++) len |= (uint64_t)p[1 + i] << (8 * i);
    for (i = 0; i < os; i++) d |= (int64_t)((uint64_t)p[1 + ls + i] << (8 * i));
    if (os && os < 8 && (p[ls + os] & 0x80)) d |= (int64_t)(~0ull << (8 * os));
    a->runs[a->nruns].vcn = vcn;
    a->runs[a->nruns].len = len;
    if (os) {
      lcn = (uint64_t)((int64_t)lcn + d);
      if (lcn >= v->nclus) return -1;
      a->runs[a->nruns].lcn = lcn;
    } else {
      a->runs[a->nruns].lcn = ~0ull;
    }
    a->nruns++;
    vcn += len;
    p += 1 + ls + os;
  }
  return 0;
}

/* Junta em a a extensao x (de um registro qualquer). */
static int attr_take(struct vol* v, struct attr* a, const uint8_t* x) {
  if (!x[8]) {                                    /* residente */
    uint32_t vl = rd32(x + 0x10), vo = rd16(x + 0x14);
    if (vo + vl > rd32(x + 4)) return -1;
    if (a->resident || a->runs) return 0;         /* so o primeiro */
    a->resident = 1;
    a->val = (uint8_t*)v->h->alloc(vl ? vl : 1u);
    if (!a->val) return -1;
    mcopy(a->val, x + vo, vl);
    a->vlen = vl;
    a->size = a->init = vl;
    a->flags = rd16(x + 0x0C);
    return 0;
  }
  if (a->resident) return 0;
  if (rd64(x + 0x10) == 0) {                      /* extensao inicial: tamanhos */
    a->size = rd64(x + 0x30);
    a->init = rd64(x + 0x38);
    a->flags = rd16(x + 0x0C);
  }
  return runs_add(v, a, x);
}
/* $ATTRIBUTE_LIST do registro b (ja lido): buffer novo em *list, ou 0 se
 * nao ha lista. 0 ok; -1 erro. */
static int list_load(struct vol* v, const uint8_t* b, uint8_t** list, uint32_t* llen) {
  uint32_t off = rd16(b + 0x14);
  const uint8_t* x;
  struct attr la;
  int err = 0;
  *list = 0;
  *llen = 0;
  while ((x = attr_next(v, b, &off)) != 0)
    if (rd32(x) == AT_LIST) break;
  if (!x) return 0;
  mzero(&la, sizeof(la));
  if (attr_take(v, &la, x) != 0 || la.size > 4u * 1024u * 1024u) {
    attr_free(v, &la);
    return -1;
  }
  *llen = (uint32_t)la.size;
  if (la.resident) {
    *list = la.val;
    la.val = 0;
  } else {
    *list = (uint8_t*)v->h->alloc(*llen ? *llen : 1u);
    if (!*list || nr_read(v, &la, 0, *llen, *list, 0) != (int)*llen) err = 1;
  }
  attr_free(v, &la);
  if (err && *list) {
    v->h->free(*list);
    *list = 0;
  }
  return err ? -1 : 0;
}

/* O atributo (tipo, nome) do registro mft inteiro, seguindo a
 * $ATTRIBUTE_LIST para as extensoes em outros registros. 0 achou; -1 nao. */
static int attr_get(struct vol* v, uint64_t mft, uint32_t type, const uint16_t* name,
                    uint32_t nlen, struct attr* out) {
  uint8_t* b = (uint8_t*)v->h->alloc(v->rec);
  uint8_t* b2 = 0;
  uint8_t* list = 0;
  const uint8_t* x;
  uint32_t off, llen = 0;
  int found = 0, err = 0;
  mzero(out, sizeof(*out));
  if (!b) return -1;
  if (rec_read(v, mft, b) != 0) goto done;
  if (list_load(v, b, &list, &llen) != 0) {
    err = 1;
    goto done;
  }
  if (list) {
    b2 = (uint8_t*)v->h->alloc(v->rec);
    if (!b2) {
      err = 1;
      goto done;
    }
    for (off = 0; off + 26u <= llen;) {
      const uint8_t* e = list + off;
      uint32_t elen = rd16(e + 4), i;
      uint64_t ref = rd64(e + 16) & REF_MASK;
      const uint8_t* rb;
      if (elen < 26u || off + elen > llen) break;
      off += elen;
      if (rd32(e) != type || e[6] != nlen || (uint32_t)e[7] + e[6] * 2u > elen) continue;
      for (i = 0; i < nlen; i++)
        if (up(v, rd16(e + e[7] + i * 2u)) != up(v, name[i])) break;
      if (i < nlen) continue;
      if (ref == mft) {
        rb = b;
      } else {
        if (rec_read(v, ref, b2) != 0) {
          err = 1;
          break;
        }
        rb = b2;
      }
      {
        uint32_t o2 = rd16(rb + 0x14);
        const uint8_t* y;
        while ((y = attr_next(v, rb, &o2)) != 0)
          if (attr_is(v, y, type, name, nlen) && rd16(y + 0x0E) == rd16(e + 24)) break;
        if (!y || attr_take(v, out, y) != 0) {
          err = 1;
          break;
        }
        found = 1;
      }
    }
  } else {
    off = rd16(b + 0x14);
    while ((x = attr_next(v, b, &off)) != 0)
      if (attr_is(v, x, type, name, nlen)) {
        if (attr_take(v, out, x) != 0) {
          err = 1;
          break;
        }
        found = 1;
      }
  }
done:
  if (list) v->h->free(list);
  if (b2) v->h->free(b2);
  v->h->free(b);
  if (err || !found) {
    attr_free(v, out);
    return -1;
  }
  return 0;
}

/* ---------- pastas ($I30) ---------- */
static const uint16_t I30[4] = { '$', 'I', '3', '0' };

struct dix {
  struct attr root;                 /* $INDEX_ROOT (residente) */
  struct attr alloc;                /* $INDEX_ALLOCATION; runs 0 se nao ha */
  uint32_t bsize;
  int has_alloc;
};

static void dix_close(struct vol* v, struct dix* d) {
  attr_free(v, &d->root);
  attr_free(v, &d->alloc);
}

static int dix_open(struct vol* v, uint64_t dir, struct dix* d) {
  mzero(d, sizeof(*d));
  if (attr_get(v, dir, AT_IROOT, I30, 4, &d->root) != 0) return -1;
  if (!d->root.resident || d->root.vlen < 32u) {
    dix_close(v, d);
    return -1;
  }
  d->bsize = rd32(d->root.val + 8);
  if (d->bsize < 512u || d->bsize > 65536u || (d->bsize & 511u)) d->bsize = v->idx;
  d->has_alloc = attr_get(v, dir, AT_IALLOC, I30, 4, &d->alloc) == 0 && !d->alloc.resident;
  return 0;
}

/* Bloco INDX vcn para buf (d->bsize). Devolve o cabecalho do no; 0 erro. */
static const uint8_t* dix_block(struct vol* v, struct dix* d, uint64_t vcn, uint8_t* buf) {
  uint64_t off = vcn * (d->bsize >= v->csize ? v->csize : 512u);
  if (!d->has_alloc) return 0;
  if (nr_read(v, &d->alloc, off, d->bsize, buf, 0) != (int)d->bsize) return 0;
  if (rd32(buf) != 0x58444E49u /* INDX */ || fixup(buf, d->bsize) != 0) return 0;
  return buf + 0x18;
}

/* Limites das entradas de um no (cabecalho nh dentro de [base, base+size)). */
static int node_span(const uint8_t* nh, const uint8_t* base, uint32_t size, const uint8_t** first,
                     const uint8_t** end) {
  uint32_t a = rd32(nh), b = rd32(nh + 4);
  if (a < 16u || b < a || (uint32_t)(nh - base) + b > size) return -1;
  *first = nh + a;
  *end = nh + b;
  return 0;
}

static void fent_of(const uint8_t* e, struct fent* f) {
  const uint8_t* k = e + 16;
  uint32_t i;
  f->mft = rd64(e) & REF_MASK;
  f->parent = rd64(k) & REF_MASK;
  f->mtime = rd64(k + 16);
  f->size = rd64(k + 48);
  f->flags = rd32(k + 56);
  f->nlen = k[64];
  f->ns = k[65];
  for (i = 0; i < f->nlen; i++) f->name[i] = rd16(k + 66 + i * 2u);
}

/* Entrada valida (cabe no no e tem chave FILE_NAME). */
static int ent_ok(const uint8_t* e, const uint8_t* end, uint32_t* elen) {
  uint32_t len, klen;
  if (e + 16 > end) return 0;
  len = rd16(e + 8);
  klen = rd16(e + 10);
  if (len < 16u || e + len > end) return 0;
  *elen = len;
  if (rd16(e + 12) & 2u) return 1;                  /* ultima: sem chave */
  return klen >= 66u && 16u + klen <= len && 66u + e[16 + 64] * 2u <= klen;
}

/* Busca name na pasta dir (descida na arvore B+). 0 achou. */
static int dir_find(struct vol* v, uint64_t dir, const uint16_t* name, uint32_t n,
                    struct fent* out) {
  struct dix d;
  uint8_t* buf = 0;
  const uint8_t *nh, *base, *e, *end;
  uint32_t size, depth;
  int rc = -1;
  if (dix_open(v, dir, &d) != 0) return -1;
  nh = d.root.val + 16;
  base = d.root.val;
  size = d.root.vlen;
  for (depth = 0; depth < DEPTH_MAX; depth++) {
    uint64_t sub = ~0ull;
    uint32_t elen;
    if (node_span(nh, base, size, &e, &end) != 0) break;
    for (; ent_ok(e, end, &elen); e += elen) {
      uint16_t fl = rd16(e + 12);
      int c;
      if (fl & 2u) {
        if (fl & 1u) sub = rd64(e + elen - 8);
        break;
      }
      {
        const uint8_t* k = e + 16;
        uint16_t kn[255];
        uint32_t i, kl = k[64];
        for (i = 0; i < kl; i++) kn[i] = rd16(k + 66 + i * 2u);
        c = name_cmp(v, name, n, kn, kl);
      }
      if (c == 0) {
        fent_of(e, out);
        rc = 0;
        goto done;
      }
      if (c < 0) {
        if (fl & 1u) sub = rd64(e + elen - 8);
        break;
      }
    }
    if (sub == ~0ull) break;
    if (!buf && !(buf = (uint8_t*)v->h->alloc(d.bsize))) break;
    nh = dix_block(v, &d, sub, buf);
    if (!nh) break;
    base = buf;
    size = d.bsize;
  }
done:
  if (buf) v->h->free(buf);
  dix_close(v, &d);
  return rc;
}

typedef int (*walk_fn)(void* ctx, const struct fent* f);

/* Percorre a pasta em ordem. cb devolve 1 para parar. 0 ok; 1 parou; -1 erro. */
static int walk_node(struct vol* v, struct dix* d, const uint8_t* nh, const uint8_t* base,
                     uint32_t size, int depth, walk_fn cb, void* ctx, struct fent* f) {
  const uint8_t *e, *end;
  uint32_t elen;
  if (depth > DEPTH_MAX || node_span(nh, base, size, &e, &end) != 0) return -1;
  for (; ent_ok(e, end, &elen); e += elen) {
    uint16_t fl = rd16(e + 12);
    if (fl & 1u) {
      uint8_t* buf = (uint8_t*)v->h->alloc(d->bsize);
      const uint8_t* ch;
      int r;
      if (!buf) return -1;
      ch = dix_block(v, d, rd64(e + elen - 8), buf);
      r = ch ? walk_node(v, d, ch, buf, d->bsize, depth + 1, cb, ctx, f) : -1;
      v->h->free(buf);
      if (r != 0) return r;
      v->h->yield();
    }
    if (fl & 2u) return 0;
    fent_of(e, f);
    if (cb(ctx, f)) return 1;
  }
  return 0;
}

static int dir_walk(struct vol* v, uint64_t dir, walk_fn cb, void* ctx) {
  struct dix d;
  struct fent* f;
  int r;
  if (dix_open(v, dir, &d) != 0) return -1;
  f = (struct fent*)v->h->alloc(sizeof(struct fent));
  r = f ? walk_node(v, &d, d.root.val + 16, d.root.val, d.root.vlen, 0, cb, ctx, f) : -1;
  if (f) v->h->free(f);
  dix_close(v, &d);
  return r;
}
/* ---------- nomes ---------- */
static int hexlen(uint64_t x, char* out) {
  char t[17];
  int n = 0, i;
  do {
    uint32_t d = (uint32_t)(x & 15u);
    t[n++] = (char)(d < 10 ? '0' + d : 'A' + d - 10);
    x >>= 4;
  } while (x);
  for (i = 0; i < n; i++) out[i] = t[n - 1 - i];
  out[n] = 0;
  return n;
}

/* Nome UTF-16 para CP850 em out (max bytes). Mais de lim caracteres ou um
 * caractere fora do CP850: apelido PREFIXO~HEX (HEX = registro mft). */
static void name_out(const uint16_t* nm, uint32_t n, uint64_t mft, char* out, int max, int lim) {
  uint32_t i;
  int bad = (int)n > lim || (int)n > max - 1;
  if (lim > max - 1) lim = max - 1;
  for (i = 0; i < n && !bad; i++)
    if (!uni_to_oem(nm[i])) bad = 1;
  if (!bad) {
    for (i = 0; i < n; i++) out[i] = (char)uni_to_oem(nm[i]);
    out[n] = 0;
    return;
  }
  {
    char hx[17];
    int hl = hexlen(mft, hx), pl = lim - 1 - hl, k = 0, j;
    if (pl > (int)n) pl = (int)n;
    if (pl < 0) pl = 0;
    for (j = 0; j < pl; j++) {
      unsigned char c = uni_to_oem(nm[j]);
      out[k++] = (char)(c && c != '~' ? c : '_');
    }
    out[k++] = '~';
    for (j = 0; j < hl; j++) out[k++] = hx[j];
    out[k] = 0;
  }
}

static int oem_eq_fold(const struct vol* v, const char* a, const char* b) {
  while (*a && *b) {
    if (up(v, oem_to_uni((unsigned char)*a)) != up(v, oem_to_uni((unsigned char)*b))) return 0;
    a++;
    b++;
  }
  return *a == *b;
}

/* O FILE_NAME do registro b cujo pai e parent (o de namespace DOS so se nao
 * houver outro). 0 achou. */
static int fname_of(struct vol* v, const uint8_t* b, uint64_t parent, struct fent* f) {
  uint32_t off = rd16(b + 0x14);
  const uint8_t* x;
  int got = 0;
  while ((x = attr_next(v, b, &off)) != 0) {
    const uint8_t* k;
    uint32_t i, vl;
    if (rd32(x) != AT_FNAME || x[8]) continue;
    k = x + rd16(x + 0x14);
    vl = rd32(x + 0x10);
    if (vl < 66u || 66u + k[64] * 2u > vl) continue;
    if (parent != ~0ull && (rd64(k) & REF_MASK) != parent) continue;
    if (got && k[65] == 2) continue;
    f->mft = 0;
    f->parent = rd64(k) & REF_MASK;
    f->mtime = rd64(k + 16);
    f->size = rd64(k + 48);
    f->flags = rd32(k + 56);
    f->nlen = k[64];
    f->ns = k[65];
    for (i = 0; i < f->nlen; i++) f->name[i] = rd16(k + 66 + i * 2u);
    got = 1;
    if (f->ns != 2) return 0;
  }
  return got ? 0 : -1;
}

/* fname_of do registro mft inteiro: o $FILE_NAME pode estar num registro de
 * extensao (arquivo muito fragmentado, com $ATTRIBUTE_LIST). 0 achou. */
static int fname_get(struct vol* v, uint64_t mft, uint64_t parent, struct fent* f) {
  uint8_t *b = (uint8_t*)v->h->alloc(v->rec), *list = 0;
  uint32_t llen = 0, off;
  int rc = -1;
  if (!b) return -1;
  if (rec_read(v, mft, b) != 0) goto done;
  rc = fname_of(v, b, parent, f);
  if (rc == 0 && f->ns != 2) goto done;
  if (list_load(v, b, &list, &llen) != 0 || !list) goto done;
  for (off = 0; off + 26u <= llen;) {
    const uint8_t* e = list + off;
    uint32_t elen = rd16(e + 4);
    uint64_t ref = rd64(e + 16) & REF_MASK;
    if (elen < 26u || off + elen > llen) break;
    off += elen;
    if (rd32(e) != AT_FNAME || ref == mft) continue;
    if (rec_read(v, ref, b) != 0) continue;
    if (rc == 0) {                       /* ja tem o DOS: so troca por um longo */
      struct fent* g = (struct fent*)v->h->alloc(sizeof(struct fent));
      if (g && fname_of(v, b, parent, g) == 0 && g->ns != 2) mcopy(f, g, sizeof(*f));
      if (g) v->h->free(g);
    } else {
      rc = fname_of(v, b, parent, f);
    }
    if (rc == 0 && f->ns != 2) break;
  }
done:
  if (list) v->h->free(list);
  v->h->free(b);
  return rc;
}

/* Um nome do caminho (CP850) na pasta dir: busca normal e, se nao achar, o
 * apelido PREFIXO~HEX. 0 achou (mft em *out). */
static int comp_find(struct vol* v, uint64_t dir, const char* c, int cl, uint64_t* out) {
  uint16_t nm[255];
  struct fent* f;
  int i, rc = -1;
  if (cl <= 0 || cl > 255) return -1;
  for (i = 0; i < cl; i++) nm[i] = oem_to_uni((unsigned char)c[i]);
  f = (struct fent*)v->h->alloc(sizeof(struct fent));
  if (!f) return -1;
  if (dir_find(v, dir, nm, (uint32_t)cl, f) == 0) {
    *out = f->mft;
    rc = 0;
  } else {
    int t = cl - 1;
    uint64_t m = 0;
    while (t >= 0 && c[t] != '~') t--;
    if (t >= 0 && t < cl - 1 && cl - 1 - t <= 12) {
      for (i = t + 1; i < cl; i++) {
        char ch = c[i];
        uint32_t d;
        if (ch >= '0' && ch <= '9') d = (uint32_t)(ch - '0');
        else if (ch >= 'A' && ch <= 'F') d = (uint32_t)(ch - 'A' + 10);
        else if (ch >= 'a' && ch <= 'f') d = (uint32_t)(ch - 'a' + 10);
        else break;
        m = m << 4 | d;
      }
      if (i == cl && fname_get(v, m, dir, f) == 0) {
        char* al = (char*)v->h->alloc(512);
        if (al) {
          char* want = al + 256;
          for (i = 0; i < cl; i++) want[i] = c[i];
          want[cl] = 0;
          /* o apelido pode ter vindo de items (31) ou de long_name (255) */
          name_out(f->name, f->nlen, m, al, 256, 31);
          if (oem_eq_fold(v, al, want)) rc = 0;
          name_out(f->name, f->nlen, m, al, 256, 255);
          if (oem_eq_fold(v, al, want)) rc = 0;
          if (rc == 0) *out = m;
          v->h->free(al);
        }
      }
    }
  }
  v->h->free(f);
  return rc;
}

/* Caminho -> registro; *parent recebe a pasta-mae. 0 ok. */
static int resolve(struct vol* v, const char* path, uint64_t* mft, uint64_t* parent) {
  uint64_t cur = MFT_ROOT, par = MFT_ROOT;
  const char* p = path;
  uint32_t i;
  while (*p == '\\' || *p == '/') p++;
  if (!*p) {
    *mft = MFT_ROOT;
    if (parent) *parent = MFT_ROOT;
    return 0;
  }
  for (i = 0; i < PC_N; i++)
    if (v->pc[i].valid && oem_eq_fold(v, v->pc[i].path, p)) {
      /* a mae vem do registro (o cache so guarda o fim) */
      *mft = v->pc[i].mft;
      if (parent) {
        struct fent f;
        if (fname_get(v, *mft, ~0ull, &f) != 0) break;
        *parent = f.parent;
      }
      return 0;
    }
  while (*p) {
    const char* s = p;
    while (*p && *p != '\\' && *p != '/') p++;
    if (!(p - s == 1 && s[0] == '.')) {
      par = cur;
      if (comp_find(v, par, s, (int)(p - s), &cur) != 0) return -1;
    }
    while (*p == '\\' || *p == '/') p++;
  }
  *mft = cur;
  if (parent) *parent = par;
  {
    const char* q = path;
    while (*q == '\\' || *q == '/') q++;
    i = v->pc_next++ % PC_N;
    scopy(v->pc[i].path, q, PATH_MAX);
    v->pc[i].mft = cur;
    v->pc[i].valid = 1;
  }
  return 0;
}

/* Pasta? tamanho e data do registro mft. 0 ok. */
static int rec_info(struct vol* v, uint64_t mft, int* dir, uint64_t* size, uint16_t* date,
                    uint16_t* time) {
  uint32_t off;
  const uint8_t* x;
  struct attr a;
  if (rec_read(v, mft, v->rb) != 0) return -1;
  *dir = (rd16(v->rb + 0x16) & 2u) ? 1 : 0;
  *date = *time = 0;
  off = rd16(v->rb + 0x14);
  while ((x = attr_next(v, v->rb, &off)) != 0)
    if (rd32(x) == AT_STD && !x[8] && rd32(x + 0x10) >= 16u) {
      nt_time(rd64(x + rd16(x + 0x14) + 8), date, time);
      break;
    }
  *size = 0;
  if (!*dir && attr_get(v, mft, AT_DATA, 0, 0, &a) == 0) {
    *size = a.size;
    attr_free(v, &a);
  }
  return 0;
}

static uint32_t clamp32(uint64_t x) { return x > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)x; }
/* ---------- operacoes ---------- */
static int f_probe(const uint8_t* b) {
  static const char sig[8] = { 'N', 'T', 'F', 'S', ' ', ' ', ' ', ' ' };
  uint32_t i, bps = rd16(b + 11);
  for (i = 0; i < 8; i++)
    if (b[3 + i] != (uint8_t)sig[i]) return 0;
  if (b[510] != 0x55 || b[511] != 0xAA) return 0;
  if (bps < 512u || bps > 4096u || (bps & (bps - 1u))) return 0;
  return b[13] != 0;
}

static void f_umount(void* p) {
  struct vol* v = (struct vol*)p;
  const struct fsdrv_host* h;
  uint32_t i;
  if (!v) return;
  h = v->h;
  for (i = 0; i < POS_N; i++)
    if (v->pos[i].valid) attr_free(v, &v->pos[i].a);
  for (i = 0; i < RC_N; i++)
    if (v->rc[i].buf) h->free(v->rc[i].buf);
  attr_free(v, &v->mft);
  if (v->upcase) h->free(v->upcase);
  if (v->bb) h->free(v->bb);
  if (v->rb) h->free(v->rb);
  h->free(v);
}

/* Tamanho em bytes de um campo "clusters por registro" (com sinal). */
static uint32_t rec_size(int8_t c, uint32_t csize) {
  if (c > 0) return (uint32_t)c * csize;
  if (c < 0 && c >= -20) return 1u << -c;
  return 0;
}

static void* f_mount(const struct fsdrv_host* h, uint32_t disk, uint32_t lba) {
  uint8_t* b;
  struct vol* v;
  uint32_t bps, spc, i;
  struct attr full;
  if (!h || h->abi != FSDRV_ABI) return 0;
  b = (uint8_t*)h->alloc(512);
  v = (struct vol*)h->alloc(sizeof(struct vol));
  if (!b || !v) goto fail;
  mzero(v, sizeof(struct vol));
  v->h = h;
  v->disk = disk;
  v->lba = lba;
  if (h->read(disk, lba, 1, b) != 0 || !f_probe(b)) goto fail;
  bps = rd16(b + 11);
  spc = b[13] <= 0x80 ? b[13] : (256u - b[13] <= 21u ? 1u << (256u - b[13]) : 0u);
  if (!spc || (uint64_t)bps * spc > 2u * 1024u * 1024u) goto fail;
  v->csize = bps * spc;
  v->nclus = rd64(b + 0x28) / spc;
  v->mft_lcn = rd64(b + 0x30);
  v->rec = rec_size((int8_t)b[0x40], v->csize);
  v->idx = rec_size((int8_t)b[0x44], v->csize);
  if (v->rec < 512u || v->rec > 65536u || (v->rec & 511u)) goto fail;
  if (v->idx < 512u || v->idx > 65536u || (v->idx & 511u)) v->idx = 4096u;
  if (!v->nclus || v->mft_lcn >= v->nclus) goto fail;
  v->free_clus = ~0ull;
  v->bb = (uint8_t*)h->alloc(BB_BYTES);
  v->rb = (uint8_t*)h->alloc(v->rec);
  if (!v->bb || !v->rb) goto fail;
  for (i = 0; i < RC_N; i++) v->rc[i].buf = (uint8_t*)h->alloc(v->rec); /* sem memoria: menos cache */
  /* Partida: os primeiros 16 registros do MFT sao seguidos a partir de mft_lcn;
   * com eles se le o $DATA do proprio $MFT (e a lista de atributos dele). */
  v->mft.runs = (struct run*)h->alloc(sizeof(struct run));
  if (!v->mft.runs) goto fail;
  v->mft.nruns = 1;
  v->mft.runs[0].vcn = 0;
  v->mft.runs[0].lcn = v->mft_lcn;
  v->mft.runs[0].len = (16ull * v->rec + v->csize - 1u) / v->csize;
  v->mft.size = v->mft.init = v->mft.runs[0].len * v->csize;
  if (attr_get(v, 0, AT_DATA, 0, 0, &full) != 0 || full.resident || !full.nruns) {
    h->log("[ntfs] $MFT ilegivel\n");
    goto fail;
  }
  attr_free(v, &v->mft);
  v->mft = full;
  /* $UpCase: sem ela, dobra so ASCII e Latin-1 */
  {
    struct attr up_a;
    if (attr_get(v, MFT_UPCASE, AT_DATA, 0, 0, &up_a) == 0) {
      if (up_a.size == 131072u && (v->upcase = (uint16_t*)h->alloc(131072u)) != 0) {
        int ok = up_a.resident ? (mcopy(v->upcase, up_a.val, 131072u), 1)
                               : nr_read(v, &up_a, 0, 131072u, (uint8_t*)v->upcase, 0) == 131072;
        if (!ok) {
          h->free(v->upcase);
          v->upcase = 0;
        }
      }
      attr_free(v, &up_a);
    }
  }
  if (rec_read(v, MFT_ROOT, v->rb) != 0) {
    h->log("[ntfs] raiz ilegivel\n");
    goto fail;
  }
  {
    struct attr vi;
    if (attr_get(v, MFT_VOLUME, AT_VOLINFO, 0, 0, &vi) == 0) {
      if (vi.resident && vi.vlen >= 12u && (rd16(vi.val + 10) & 1u)) v->dirty = 1;
      attr_free(v, &vi);
    }
  }
  h->free(b);
  h->log(v->dirty ? "[ntfs] volume montado (sujo: Windows hibernado ou desligado sem fechar)\n"
                  : "[ntfs] volume montado\n");
  return v;
fail:
  if (b) h->free(b);
  if (v) f_umount(v);
  return 0;
}

static int f_stat(void* p, const char* path, uint32_t* size) {
  struct vol* v = (struct vol*)p;
  uint64_t m, sz;
  uint16_t d, t;
  int dir;
  if (!v || resolve(v, path ? path : "", &m, 0) != 0) return -1;
  if (rec_info(v, m, &dir, &sz, &d, &t) != 0) return -1;
  if (dir) return 1;
  if (size) *size = clamp32(sz);
  return 0;
}

static struct fpos* pos_find(struct vol* v, const char* path) {
  uint32_t i;
  for (i = 0; i < POS_N; i++)
    if (v->pos[i].valid && seq(v->pos[i].path, path)) return &v->pos[i];
  return 0;
}

/* Lugar livre ou o mais antigo que nao esta em uso; 0 se todos em uso. */
static struct fpos* pos_victim(struct vol* v) {
  uint32_t i;
  struct fpos* best = 0;
  for (i = 0; i < POS_N; i++) {
    if (!v->pos[i].valid) return &v->pos[i];
    if (v->pos[i].busy) continue;
    if (!best || v->pos[i].stamp < best->stamp) best = &v->pos[i];
  }
  return best;
}

/* $DATA do arquivo path, pronto para ler. 0 ok. */
static int open_data(struct vol* v, const char* path, struct attr* a) {
  uint64_t m, sz;
  uint16_t d, t;
  int dir;
  if (resolve(v, path, &m, 0) != 0) return -1;
  if (rec_info(v, m, &dir, &sz, &d, &t) != 0 || dir) return -1;
  /* ponto de reanalise (WOF/CompactOS, symlink): o $DATA nao e o conteudo */
  if (attr_get(v, m, AT_REPARSE, 0, 0, a) == 0) {
    attr_free(v, a);
    v->h->log("[ntfs] arquivo com ponto de reanalise (WOF/link): nao lido\n");
    return -1;
  }
  if (attr_get(v, m, AT_DATA, 0, 0, a) != 0) return -1;
  if (a->flags & 0x00FFu) {
    v->h->log("[ntfs] arquivo comprimido (LZNT1): nao lido\n");
    attr_free(v, a);
    return -1;
  }
  if (a->flags & 0x4000u) {
    v->h->log("[ntfs] arquivo criptografado (EFS): nao lido\n");
    attr_free(v, a);
    return -1;
  }
  return 0;
}

static int f_read(void* p, const char* path, uint32_t off, void* buf, uint32_t len) {
  struct vol* v = (struct vol*)p;
  struct fpos* ps;
  struct attr tmp;
  const struct attr* a;
  int r;
  if (!v || !path || !buf) return -1;
  mzero(&tmp, sizeof(tmp));
  ps = pos_find(v, path);
  if (!ps) {
    if (open_data(v, path, &tmp) != 0) return -1;
    ps = pos_victim(v);
    if (ps) {
      if (ps->valid) attr_free(v, &ps->a);
      scopy(ps->path, path, PATH_MAX);
      ps->a = tmp;
      ps->valid = 1;
      ps->busy = 0;
      mzero(&tmp, sizeof(tmp));
    }
  }
  a = ps ? &ps->a : &tmp;
  if (ps) {
    ps->stamp = ++v->pos_tick;
    ps->busy++;
  }
  if ((uint64_t)off >= a->size || len == 0) {
    r = 0;
  } else {
    if ((uint64_t)len > a->size - off) len = (uint32_t)(a->size - off);
    if (a->resident) {
      mcopy(buf, a->val + off, len);
      r = (int)len;
    } else {
      r = nr_read(v, a, off, len, (uint8_t*)buf, 1);
    }
  }
  if (ps) ps->busy--;
  else attr_free(v, &tmp);
  return r;
}

struct items_ctx {
  struct vol* v;
  uint64_t dir;
  struct fsdrv_item* out;
  int n, max;
};

static int items_cb(void* ctx, const struct fent* f) {
  struct items_ctx* c = (struct items_ctx*)ctx;
  struct fsdrv_item* it;
  if (c->n >= c->max) return 1;
  if (f->ns == 2 || f->mft == c->dir || !f->nlen) return 0;     /* nome DOS, "." */
  if (c->dir == MFT_ROOT && f->mft < 24u && f->name[0] == '$') return 0;   /* $MFT... */
  it = &c->out[c->n];
  name_out(f->name, f->nlen, f->mft, it->name, (int)sizeof(it->name), 31);
  it->dir = (f->flags & 0x10000000u) ? 1 : 0;
  it->size = it->dir ? 0 : clamp32(f->size);
  nt_time(f->mtime, &it->date, &it->time);
  c->n++;
  return 0;
}

static int f_items(void* p, const char* path, struct fsdrv_item* out, int max) {
  struct vol* v = (struct vol*)p;
  struct items_ctx c;
  uint64_t m, sz;
  uint16_t d, t;
  int dir;
  if (!v || !out || max <= 0) return -1;
  if (resolve(v, path ? path : "", &m, 0) != 0) return -1;
  if (rec_info(v, m, &dir, &sz, &d, &t) != 0 || !dir) return -1;
  c.v = v;
  c.dir = m;
  c.out = out;
  c.n = 0;
  c.max = max;
  if (dir_walk(v, m, items_cb, &c) < 0 && c.n == 0) return -1;
  return c.n;
}

/* Nome do ultimo componente de path (ate lim caracteres). 0 ok. */
static int last_name(struct vol* v, const char* path, char* out, int max, uint64_t* mft) {
  uint64_t m, par;
  struct fent* f;
  int rc = -1;
  if (resolve(v, path, &m, &par) != 0) return -1;
  if (m == MFT_ROOT) return -1;
  f = (struct fent*)v->h->alloc(sizeof(struct fent));
  if (!f) return -1;
  if (fname_get(v, m, par, f) == 0) {
    name_out(f->name, f->nlen, m, out, max, max - 1);
    rc = 0;
  }
  v->h->free(f);
  if (mft) *mft = m;
  return rc;
}

static int f_long_name(void* p, const char* path, char* out, int max) {
  struct vol* v = (struct vol*)p;
  if (!v || !out || max < 2 || !path || !path[0]) return -1;
  return last_name(v, path, out, max, 0);
}

static int f_entry(void* p, const char* path, struct fsdrv_entry* out) {
  struct vol* v = (struct vol*)p;
  uint64_t m, sz;
  int dir;
  if (!v || !out || !path || !path[0]) return -1;
  if (last_name(v, path, out->name, (int)sizeof(out->name), &m) != 0) return -1;
  if (rec_info(v, m, &dir, &sz, &out->date, &out->time) != 0) return -1;
  out->dir = (uint8_t)dir;
  out->size = dir ? 0 : clamp32(sz);
  return 0;
}

static int f_space(void* p, uint32_t* total_kb, uint32_t* free_kb) {
  struct vol* v = (struct vol*)p;
  if (!v) return -1;
  if (v->free_clus == ~0ull) {
    /* $Bitmap: um bit por cluster, contado uma vez (nada muda: so leitura) */
    struct attr bm;
    uint8_t* chunk;
    uint64_t c = 0, used = 0, bytes = (v->nclus + 7u) / 8u, o;
    if (attr_get(v, MFT_BITMAP, AT_DATA, 0, 0, &bm) != 0) return -1;
    chunk = (uint8_t*)v->h->alloc(BB_BYTES);
    if (!chunk) {
      attr_free(v, &bm);
      return -1;
    }
    if (bytes > bm.size) bytes = bm.size;
    for (o = 0; o < bytes; o += BB_BYTES) {
      uint32_t n = bytes - o > BB_BYTES ? BB_BYTES : (uint32_t)(bytes - o), i;
      if (bm.resident) mcopy(chunk, bm.val + o, n);
      else if (nr_read(v, &bm, o, n, chunk, 1) != (int)n) break;
      for (i = 0; i < n && c < v->nclus; i++) {
        uint8_t x = chunk[i];
        uint32_t k;
        for (k = 0; k < 8 && c < v->nclus; k++, c++) used += (x >> k) & 1u;
      }
    }
    v->h->free(chunk);
    attr_free(v, &bm);
    if (o < bytes) return -1;
    v->free_clus = v->nclus - used;
  }
  if (total_kb) *total_kb = clamp32(v->nclus * v->csize / 1024u);
  if (free_kb) *free_kb = clamp32(v->free_clus * v->csize / 1024u);
  return 0;
}

/* Sem mkdir/write/remove/rename/rmdir/write_at: o kernel trata como somente leitura. */
static const struct fsdrv_ops ops = {
  FSDRV_ABI_ENTRY, NTFS_NAME, f_probe, f_mount, f_umount, f_stat, f_read, f_items, f_long_name,
  f_space, 0, 0, 0, 0, 0, f_entry, 0, 0,
};

const struct fsdrv_ops* fs_driver(void) { return &ops; }
