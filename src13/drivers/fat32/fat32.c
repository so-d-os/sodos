/*
 * fat32.c - FAT32.DLL: leitura de FAT32 (contrato em fs/fsdrv.h).
 *
 * O kernel so carrega este DLL quando acha uma unidade FAT32 (pendrive em U:,
 * mount de uma particao 0x0B/0x0C). Le pastas, arquivos e nomes longos (VFAT,
 * CP850 como o fs/fat.c). Escrita: mkdir, arquivo inteiro (write) e apagar
 * arquivo (FAT nas copias espelhadas, FSInfo, nome longo + apelido 8.3 com ~N).
 * As mudancas na FAT ficam na janela fatc (marcada suja) e vao ao disco num
 * so lote no fim de cada operacao (ou antes da janela trocar).
 *
 * Memoria por volume: um cluster (pastas e pontas de arquivo), uma janela de
 * 16 KB da FAT e a posicao do ultimo arquivo lido (k_fread em sequencia nao
 * anda a cadeia toda de novo). Trechos inteiros de clusters seguidos vao
 * direto para o buffer de quem pediu. As pastas lidas ficam num cache de ate
 * 8 MB (dc_*): stat e abertura de um caminho ja visto nao vao ao disco. Toda
 * gravacao passa por vwrite, que poe no cache o que gravou.
 *
 * O driver so cede a CPU (host->yield) entre trechos, sem ponteiro guardado
 * para os caches: outra chamada pode usar o volume nesse meio tempo.
 *
 * Mapa de livres (fsum_*): quantos clusters livres ha em cada janela de 4096
 * entradas da FAT. A busca de cluster livre pula sem ler as janelas cheias;
 * com o disco quase cheio ela lia a FAT pedaco por pedaco a cada gravacao
 * (PrtSc de 14/12/2026: ~150 ms de leitura com o BKL, o mouse parado). O mapa
 * e montado uma vez, na primeira gravacao, e o fat_set o mantem em dia.
 *
 * Roda no contexto do kernel: gcc -m64 -mno-sse -mno-red-zone, sem libc.
 */
#include <stdint.h>
#include "fsdrv.h"

/* Nome mostrado em mount/df; uma variante de teste usa -DFAT32_NAME=... */
#ifndef FAT32_NAME
#define FAT32_NAME "FAT32"
#endif

#define NAME_MAX 256
#define PATH_MAX 260
#define FATC_SECS 32u                  /* janela da FAT: 16 KB, 4096 entradas */
#define RC_N 4u                        /* janelas so de leitura para fat_next */
#define RUN_MAX (1024u * 1024u)        /* leitura direta: ate 1 MB por vez */
#define POS_N 8u                       /* posicoes de leitura guardadas */
/* Indice de cadeia (cix_*): o cluster a cada CIX_STRIDE da cadeia de um
 * arquivo, pela chave do primeiro cluster. Sem ele uma leitura ou gravacao
 * fora de sequencia andava a cadeia desde o comeco: 5 ms por leitura
 * aleatoria num arquivo de 1 GB (o disco do Windows no QEMU, 18/12/2026:
 * FREADT, 4 KB aleatorio 5 ms x sequencial 0,1 ms), e toda gravacao zera as
 * posicoes (pos_clear). Com ele o salto anda no maximo CIX_STRIDE-1 elos. */
#define CIX_N 128u                     /* cadeias com indice (o disco do QEMU tem ~110 partes) */
#define CIX_STRIDE 64u                 /* clusters entre amostras */
#define CIX_S 2048u                    /* amostras por cadeia (8 KB; 4 GB com clusters de 32 KB) */
/* Cache de pastas: sem ele cada stat/abertura relia do disco um cluster por
 * nivel do caminho, e quem vigia arquivos (o fs.watchFile do Claude Code, a
 * PONTE) deixava a luz do disco piscando sem parar. */
#define DC_BYTES (8u * 1024u * 1024u)
#define DC_MIN 16u
#define DC_MAX 1024u
#define CL_END 0x0FFFFFF8u
#define FSUM_ENT (FATC_SECS * 128u)    /* entradas da FAT por casa do mapa de livres */

struct vol {
  const struct fsdrv_host* h;
  uint32_t disk;
  uint32_t spc;        /* setores por cluster */
  uint32_t csize;      /* bytes por cluster */
  uint32_t fat_lba;    /* FAT ativa (LBA absoluto) */
  uint32_t fatsz;      /* setores de uma FAT */
  uint32_t data_lba;
  uint32_t nclus;      /* clusters de dados: 2 .. nclus+1 */
  uint32_t root;
  uint32_t free_clus;  /* 0xFFFFFFFF = ainda nao contado */
  uint32_t fat0_lba;   /* primeira FAT */
  uint32_t nfats;
  int mirror;          /* 1: grava em todas as FATs; 0: so na ativa */
  uint32_t fsinfo_lba; /* 0 = sem FSInfo */
  uint32_t next_free;  /* dica para alocar */
  uint8_t* cbuf;
  uint32_t cbuf_clus;  /* 0 = vazio */
  uint32_t* fatc;
  uint32_t fatc_first; /* primeiro setor (relativo a FAT) na janela */
  uint32_t fatc_n;     /* 0 = vazio */
  uint32_t fatc_d0, fatc_d1; /* setores sujos da janela [d0, d1); d1 = 0: limpa */
  /* ultimo arquivo lido */
  /* Onde as ultimas leituras pararam, por arquivo (POS_N, a menos usada sai):
   * com uma so, varios processos lendo arquivos diferentes (o Claude:
   * Claude.exe de 250 MB, app.asar, .pak) a jogavam fora a cada chamada e
   * cada leitura andava a cadeia desde o primeiro cluster (minutos por
   * processo no notebook). */
  struct fpos {
    char path[PATH_MAX];
    uint32_t first, size, idx, clus, stamp;
    uint32_t sidx, sclus;  /* onde a ultima leitura comecou (releitura com sobreposicao) */
    int valid;
  } pos[POS_N];
  uint32_t pos_tick;
  /* Cache so de leitura da FAT para fat_next (RC_N janelas de FATC_SECS):
   * com dois arquivos lidos alternadamente a janela unica (fatc, que recebe
   * as escritas) ia e voltava a cada chamada. Toda escrita na FAT (fat_set)
   * zera este cache. */
  struct rcwin {
    uint32_t* buf;
    uint32_t first, n, stamp;
  } rc[RC_N];
  uint32_t rc_tick;
  /* Indice de cadeia (ver CIX_N). s[k] = cluster de indice k*CIX_STRIDE,
   * valido para k < n. Liberar qualquer cadeia (chain_free) zera tudo: o
   * primeiro cluster de um arquivo apagado pode virar o de outro. Crescer
   * no fim nao muda o que ja esta no indice. */
  struct cixent {
    uint32_t first, n, stamp;
    uint32_t* s;
  } cix[CIX_N];
  uint32_t cix_tick;
  /* Cache de pastas (dc_*): clusters de pasta lidos, ate DC_BYTES. Toda
   * gravacao do volume passa por vwrite, que copia para o cache o que foi
   * para o disco; assim o cache e sempre igual ao disco. */
  struct dcent {
    uint32_t clus;     /* 0 = livre (data pode ficar para reuso) */
    uint32_t stamp;
    uint8_t* data;     /* csize bytes */
  } * dc;
  uint32_t dc_n, dc_tick;
  /* Mapa de livres: fsum[w] = clusters livres em [w*FSUM_ENT, (w+1)*FSUM_ENT).
   * Valido para w < fsum_done; pronto quando fsum_done == fsum_n. */
  uint16_t* fsum;
  uint32_t fsum_n, fsum_done;
  /* Setores lidos por motivo, para o aviso de gravacao lenta (op_log). */
  uint32_t st_fat, st_rc, st_clus;
  uint32_t st_m1, st_m2;   /* total lido ao fim da alocacao e dos dados */
};

/* Uma entrada achada numa pasta. */
struct ent {
  char lname[NAME_MAX];   /* nome longo, ou o 8.3 sem LFN */
  char sname[13];         /* 8.3 */
  uint8_t attr;
  uint32_t clus;
  uint32_t size;
  uint16_t date, time;
  /* posicao na pasta: o 8.3 e o primeiro slot (LFN, se houver); nslots no total */
  uint32_t pos_clus, pos_off, first_clus, first_off, nslots;
};

/* ---------- utilidades ---------- */
static uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32(const uint8_t* p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void mcopy(void* d, const void* s, uint32_t n) {
  uint8_t* a = (uint8_t*)d;
  const uint8_t* b = (const uint8_t*)s;
  while (n--) *a++ = *b++;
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

static int slen(const char* s) {
  int n = 0;
  while (s[n]) n++;
  return n;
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

static char uni_to_oem(uint16_t u) {
  int i;
  if (u < 0x80) return (char)u;
  for (i = 0; i < 128; i++)
    if (cp850_hi[i] == u) return (char)(0x80 + i);
  return '_';
}

static uint16_t uni_fold(uint16_t u) {
  if (u >= 'a' && u <= 'z') return (uint16_t)(u - 32);
  if (u >= 0xE0 && u <= 0xFE && u != 0xF7) return (uint16_t)(u - 32);
  if (u == 0xFF) return 0x178;
  return u;
}

static int name_eq_fold(const char* a, const char* b) {
  while (*a && *b) {
    if (uni_fold(oem_to_uni((unsigned char)*a)) != uni_fold(oem_to_uni((unsigned char)*b)))
      return 0;
    a++;
    b++;
  }
  return *a == *b;
}

/* 8.3 do disco para texto, com as minusculas do NT (byte 12). */
static void short_name(const uint8_t* e, char* out) {
  int i = 0, j;
  uint8_t nt = e[12];
  for (j = 0; j < 8; j++) {
    unsigned char c = e[j];
    if (c == ' ') continue;
    if (j == 0 && c == 0x05) c = 0xE5;
    if ((nt & 0x08) && c >= 'A' && c <= 'Z') c = (unsigned char)(c + 32);
    out[i++] = (char)c;
  }
  if (e[8] != ' ') {
    out[i++] = '.';
    for (j = 8; j < 11; j++) {
      unsigned char c = e[j];
      if (c == ' ') continue;
      if ((nt & 0x10) && c >= 'A' && c <= 'Z') c = (unsigned char)(c + 32);
      out[i++] = (char)c;
    }
  }
  out[i] = 0;
}

static uint8_t sum11(const uint8_t* p) {
  uint8_t s = 0;
  int i;
  for (i = 0; i < 11; i++) s = (uint8_t)(((s & 1u) << 7) + (s >> 1) + p[i]);
  return s;
}

/* Posicao do k-esimo caractere UCS-2 numa entrada LFN. */
static const uint8_t lfn_off[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };

/* ---------- disco ---------- */
static int valid_clus(const struct vol* v, uint32_t c) { return c >= 2 && c < v->nclus + 2; }

static uint32_t clus_lba(const struct vol* v, uint32_t c) {
  return v->data_lba + (c - 2) * v->spc;
}

static int vwrite(struct vol* v, uint32_t lba, uint32_t n, const void* buf);

/* Setores sujos da janela vao para a FAT ativa (e as copias, se espelhadas).
 * 0 ok. */
static int fat_flush(struct vol* v) {
  uint32_t i, d0 = v->fatc_d0, d1 = v->fatc_d1;
  int rc = 0;
  if (!d1 || !v->fatc_n) {
    v->fatc_d1 = 0;
    return 0;
  }
  for (i = 0; i < v->nfats; i++) {
    uint32_t base = v->fat0_lba + i * v->fatsz;
    if (!v->mirror && base != v->fat_lba) continue;
    if (vwrite(v, base + d0, d1 - d0, v->fatc + (d0 - v->fatc_first) * 128u) != 0)
      rc = -1;
  }
  v->fatc_d1 = 0;
  return rc;
}

/* Janela da FAT com o setor sec (relativo a FAT). 0 ja estava, 1 leu, -1 erro. */
static int fat_win(struct vol* v, uint32_t sec) {
  uint32_t first, n;
  if (sec >= v->fatsz) return -1;
  if (v->fatc_n && sec >= v->fatc_first && sec < v->fatc_first + v->fatc_n) return 0;
  if (fat_flush(v) != 0) return -1;
  first = sec - sec % FATC_SECS;
  n = v->fatsz - first;
  if (n > FATC_SECS) n = FATC_SECS;
  v->fatc_n = 0;
  v->st_fat += n;
  if (v->h->read(v->disk, v->fat_lba + first, n, v->fatc) != 0) return -1;
  v->fatc_first = first;
  v->fatc_n = n;
  return 1;
}

/* Proximo cluster da cadeia; 0 se acabou ou e invalido. */
static void rc_clear(struct vol* v) {
  uint32_t i;
  for (i = 0; i < RC_N; i++) v->rc[i].n = 0;
}
/* Entrada c da FAT: da janela de escrita se ela tem o setor (pode estar suja),
 * senao do cache de leitura. ~0u se nao deu para ler. */
static uint32_t fat_peek(struct vol* v, uint32_t c) {
  uint32_t sec = c / 128u, i, best = 0, first, n;   /* 128 entradas por setor */
  struct rcwin* w;
  if (v->fatc_n && sec >= v->fatc_first && sec < v->fatc_first + v->fatc_n)
    return v->fatc[c - v->fatc_first * 128u];
  if (sec >= v->fatsz) return ~0u;
  for (i = 0; i < RC_N; i++) {
    w = &v->rc[i];
    if (w->buf && w->n && sec >= w->first && sec < w->first + w->n) {
      w->stamp = ++v->rc_tick;
      return w->buf[c - w->first * 128u];
    }
    if (!w->n || w->stamp < v->rc[best].stamp) best = i;
  }
  w = &v->rc[best];
  if (!w->buf) { /* sem memoria para o cache: a janela de escrita */
    if (fat_win(v, sec) < 0) return ~0u;
    return v->fatc[c - v->fatc_first * 128u];
  }
  first = sec - sec % FATC_SECS;
  n = v->fatsz - first;
  if (n > FATC_SECS) n = FATC_SECS;
  w->n = 0;
  v->st_rc += n;
  if (v->h->read(v->disk, v->fat_lba + first, n, w->buf) != 0) return ~0u;
  w->first = first;
  w->n = n;
  w->stamp = ++v->rc_tick;
  return w->buf[c - first * 128u];
}

static uint32_t fat_next(struct vol* v, uint32_t c) {
  uint32_t n;
  if (!valid_clus(v, c)) return 0;
  n = fat_peek(v, c);
  if (n == ~0u) return 0;
  n &= 0x0FFFFFFFu;
  if (n >= CL_END || !valid_clus(v, n)) return 0;
  return n;
}

/* Cluster inteiro em cbuf. 0 ok. */
static int load_clus(struct vol* v, uint32_t c) {
  if (v->cbuf_clus == c) return 0;
  v->cbuf_clus = 0;
  if (!valid_clus(v, c)) return -1;
  v->st_clus += v->spc;
  if (v->h->read(v->disk, clus_lba(v, c), v->spc, v->cbuf) != 0) return -1;
  v->cbuf_clus = c;
  return 0;
}

/* ---------- cache de pastas ---------- */
static void qcopy(void* d, const void* s, uint32_t n) {   /* n multiplo de 8 */
  uint64_t* a = (uint64_t*)d;
  const uint64_t* b = (const uint64_t*)s;
  n /= 8u;
  while (n--) *a++ = *b++;
}

static struct dcent* dc_find(struct vol* v, uint32_t c) {
  uint32_t i;
  if (!v->dc) return 0;
  for (i = 0; i < v->dc_n; i++)
    if (v->dc[i].clus == c && v->dc[i].data) return &v->dc[i];
  return 0;
}

/* Guarda o cluster c (conteudo em src, igual ao disco). Sem memoria, nada. */
static void dc_put(struct vol* v, uint32_t c, const uint8_t* src) {
  struct dcent* e;
  uint32_t i, best = 0;
  if (!v->dc) return;
  e = dc_find(v, c);
  if (!e) {
    for (i = 0; i < v->dc_n; i++) {
      if (!v->dc[i].clus) {
        best = i;
        break;
      }
      if (v->dc[i].stamp < v->dc[best].stamp) best = i;
    }
    e = &v->dc[best];
    e->clus = 0;
    if (!e->data) e->data = (uint8_t*)v->h->alloc(v->csize);
    if (!e->data) return;
  }
  qcopy(e->data, src, v->csize);
  e->clus = c;
  e->stamp = ++v->dc_tick;
}

/* Depois de gravar n setores em lba (ok = a gravacao deu certo): o cache
 * fica com o que foi para o disco; se falhou, esquece os clusters tocados. */
static void dc_written(struct vol* v, uint32_t lba, uint32_t n, const uint8_t* buf, int ok) {
  uint64_t a = lba, b = (uint64_t)lba + n;
  uint32_t i;
  if (!v->dc || !n || b <= v->data_lba) return;
  for (i = 0; i < v->dc_n; i++) {
    struct dcent* e = &v->dc[i];
    uint64_t el, s, t;
    if (!e->clus || !e->data) continue;
    el = clus_lba(v, e->clus);
    s = a > el ? a : el;
    t = b < el + v->spc ? b : el + v->spc;
    if (s >= t) continue;
    if (!ok) {
      e->clus = 0;
      continue;
    }
    qcopy(e->data + (s - el) * 512u, buf + (s - a) * 512u, (uint32_t)(t - s) * 512u);
  }
}

/* Toda gravacao do volume passa por aqui (o cache de pastas acompanha). */
static int vwrite(struct vol* v, uint32_t lba, uint32_t n, const void* buf) {
  int rc = v->h->write(v->disk, lba, n, buf);
  dc_written(v, lba, n, (const uint8_t*)buf, rc == 0);
  return rc;
}

/* Cluster de pasta em cbuf: do cache se estiver la, senao do disco (e entra
 * no cache). 0 ok. */
static int load_dir(struct vol* v, uint32_t c) {
  struct dcent* e;
  if (v->cbuf_clus == c) return 0;
  e = dc_find(v, c);
  if (e && valid_clus(v, c)) {
    qcopy(v->cbuf, e->data, v->csize);
    v->cbuf_clus = c;
    e->stamp = ++v->dc_tick;
    return 0;
  }
  if (load_clus(v, c) != 0) return -1;
  dc_put(v, c, v->cbuf);
  return 0;
}

static void dc_free(struct vol* v) {
  uint32_t i;
  if (!v->dc) return;
  for (i = 0; i < v->dc_n; i++)
    if (v->dc[i].data) v->h->free(v->dc[i].data);
  v->h->free(v->dc);
  v->dc = 0;
  v->dc_n = 0;
}

/* ---------- pastas ---------- */
/* Chama fn para cada arquivo/pasta (sem . e .., sem rotulo). fn devolvendo
 * nao zero para; scan devolve esse valor (0 no fim, -1 erro de disco). */
typedef int (*scan_fn)(void* ctx, const struct ent* e);

/* Um 0x00 so encerra a pasta se nada vivo vem depois. Antes o dir_scan parava
 * no primeiro 0x00, mas o dir_add trata 0x00 como livre e segue ate o fim:
 * com um 0x00 solto no meio, o arquivo novo ia para depois dele, a busca nao o
 * via, e cada gravacao criava outra entrada com o mesmo nome (e o mesmo ~1).
 * Em 18/12/2026 a pasta das conversas do Claude Code tinha um 0x00 no slot
 * 1386 e 4005 entradas para 336 nomes. Agora o 0x00 conta como livre e a
 * varredura vai ate o fim da cadeia; o primeiro 0x00 com vida depois vai ao
 * log, para achar quem o grava. */
static uint32_t z_logged;   /* cluster ja avisado (um aviso por pasta) */
static char* z_dec(char* p, uint32_t x) {
  char t[10];
  int n = 0;
  do {
    t[n++] = (char)('0' + x % 10u);
    x /= 10u;
  } while (x);
  while (n) *p++ = t[--n];
  return p;
}
static void z_log(struct vol* v, uint32_t clus, uint32_t off) {
  char m[80], *p = m;
  const char* s = "[fat32] 0x00 no meio da pasta: cluster ";
  if (z_logged == clus) return;
  z_logged = clus;
  while (*s) *p++ = *s++;
  p = z_dec(p, clus);
  for (s = " slot "; *s;) *p++ = *s++;
  p = z_dec(p, off / 32u);
  *p++ = '\n';
  *p = 0;
  v->h->log(m);
}

static int dir_scan(struct vol* v, uint32_t clus, scan_fn fn, void* ctx, struct ent* e) {
  int need = 0, done = 0, len = 0, total = 0;
  uint8_t sum = 0;
  uint32_t guard = 0, lclus = 0, loff = 0, zclus = 0, zoff = 0;
  while (valid_clus(v, clus)) {
    uint32_t off;
    if (++guard > v->nclus) return -1;   /* cadeia em laco */
    if (load_dir(v, clus) != 0) return -1;
    for (off = 0; off < v->csize; off += 32) {
      const uint8_t* d = v->cbuf + off;
      uint8_t attr = d[11];
      int r;
      if (d[0] == 0x00) {
        if (!zclus) {
          zclus = clus;
          zoff = off;
        }
        need = done = 0;
        continue;
      }
      if (zclus) {
        z_log(v, zclus, zoff);
        zclus = 0;
      }
      if (d[0] == 0xE5) {
        need = done = 0;
        continue;
      }
      if ((attr & 0x3F) == 0x0F) {
        int ord = d[0] & 0x1F, k, base;
        if (d[0] & 0x40) {
          if (ord < 1 || ord > 20) {
            need = done = 0;
            continue;
          }
          need = ord;
          total = ord;
          lclus = clus;
          loff = off;
          sum = d[13];
          len = ord * 13;
          if (len > NAME_MAX - 1) len = NAME_MAX - 1;
        } else if (!need || ord != need || d[13] != sum) {
          need = done = 0;
          continue;
        }
        base = (ord - 1) * 13;
        for (k = 0; k < 13; k++) {
          uint16_t u = rd16(d + lfn_off[k]);
          if (u == 0) {
            if (base + k < len) len = base + k;
            break;
          }
          if (base + k < NAME_MAX - 1) e->lname[base + k] = uni_to_oem(u);
        }
        need--;
        done = need == 0;
        continue;
      }
      if (attr & 0x08) {   /* rotulo do volume */
        need = done = 0;
        continue;
      }
      short_name(d, e->sname);
      e->pos_clus = e->first_clus = clus;
      e->pos_off = e->first_off = off;
      e->nslots = 1;
      if (done && len > 0 && sum11(d) == sum) {
        e->lname[len] = 0;
        e->first_clus = lclus;
        e->first_off = loff;
        e->nslots = (uint32_t)total + 1;
      } else {
        scopy(e->lname, e->sname, NAME_MAX);
      }
      need = done = 0;
      if (e->sname[0] == '.' && (!e->sname[1] || (e->sname[1] == '.' && !e->sname[2])))
        continue;
      e->attr = attr;
      e->clus = (uint32_t)rd16(d + 20) << 16 | rd16(d + 26);
      e->size = rd32(d + 28);
      e->time = rd16(d + 22);
      e->date = rd16(d + 24);
      r = fn(ctx, e);
      if (r) return r;
    }
    clus = fat_next(v, clus);
  }
  return 0;
}

struct find_ctx {
  const char* want;
};

static int find_cb(void* ctx, const struct ent* e) {
  const char* w = ((struct find_ctx*)ctx)->want;
  return name_eq_fold(e->lname, w) || name_eq_fold(e->sname, w);
}

/* Acha path. 0 ok (e preenchido; raiz = pasta com clus = root), -1 nao. */
static int lookup(struct vol* v, const char* path, struct ent* e) {
  char comp[NAME_MAX];
  struct find_ctx fc;
  uint32_t dir = v->root;
  int pos = 0;
  e->attr = 0x10;
  e->clus = v->root;
  e->size = 0;
  e->date = e->time = 0;
  e->lname[0] = e->sname[0] = 0;
  for (;;) {
    int n = 0;
    while (path[pos] == '\\' || path[pos] == '/') pos++;
    if (!path[pos]) return 0;
    if (!(e->attr & 0x10)) return -1;   /* arquivo no meio do caminho */
    while (path[pos] && path[pos] != '\\' && path[pos] != '/') {
      if (n < NAME_MAX - 1) comp[n++] = path[pos];
      pos++;
    }
    comp[n] = 0;
    fc.want = comp;
    if (dir_scan(v, dir, find_cb, &fc, e) != 1) return -1;
    dir = e->clus;
    if ((e->attr & 0x10) && !dir) dir = v->root;   /* ".." da raiz */
    if (e->attr & 0x10) e->clus = dir;
  }
}

/* ---------- operacoes ---------- */
static int f_probe(const uint8_t* b) {
  if (b[0] != 0xEB && b[0] != 0xE9) return 0;
  if (rd16(b + 11) != 512 || b[13] == 0 || (b[13] & (b[13] - 1)) || b[16] == 0) return 0;
  if (rd16(b + 14) == 0 || rd16(b + 22) != 0 || rd32(b + 36) == 0) return 0;
  return rd32(b + 44) >= 2 && (rd16(b + 19) || rd32(b + 32));
}

static void f_umount(void* p) {
  struct vol* v = (struct vol*)p;
  const struct fsdrv_host* h;
  if (!v) return;
  h = v->h;
  dc_free(v);
  if (v->fsum) h->free(v->fsum);
  h->free(v->cbuf);
  h->free(v->fatc);
  {
    uint32_t i;
    for (i = 0; i < RC_N; i++)
      if (v->rc[i].buf) h->free(v->rc[i].buf);
    for (i = 0; i < CIX_N; i++)
      if (v->cix[i].s) h->free(v->cix[i].s);
  }
  h->free(v);
}

static void* f_mount(const struct fsdrv_host* h, uint32_t disk, uint32_t lba) {
  uint8_t* b;
  struct vol* v;
  uint32_t res, nfats, fatsz, total, active, fsinfo, i;
  if (!h || h->abi != FSDRV_ABI) return 0;
  b = (uint8_t*)h->alloc(512);
  v = (struct vol*)h->alloc(sizeof(struct vol));
  if (!b || !v) goto fail;
  for (i = 0; i < sizeof(struct vol); i++) ((uint8_t*)v)[i] = 0;
  v->h = h;
  if (h->read(disk, lba, 1, b) != 0 || !f_probe(b)) goto fail;
  res = rd16(b + 14);
  nfats = b[16];
  fatsz = rd32(b + 36);
  total = rd16(b + 19) ? rd16(b + 19) : rd32(b + 32);
  if (total <= res + nfats * fatsz) goto fail;
  v->disk = disk;
  v->spc = b[13];
  v->csize = v->spc * 512u;
  v->fatsz = fatsz;
  /* ExtFlags bit 7: so uma FAT ativa (bits 0-3); senao todas iguais, usa a 0 */
  active = (rd16(b + 40) & 0x80) ? (rd16(b + 40) & 0x0Fu) : 0;
  if (active >= nfats) active = 0;
  v->fat_lba = lba + res + active * fatsz;
  v->fat0_lba = lba + res;
  v->nfats = nfats;
  v->mirror = (rd16(b + 40) & 0x80) ? 0 : 1;
  v->data_lba = lba + res + nfats * fatsz;
  v->nclus = (total - res - nfats * fatsz) / v->spc;
  /* a FAT tem que caber as entradas */
  if ((uint64_t)v->nclus + 2 > (uint64_t)fatsz * 128u) v->nclus = fatsz * 128u - 2;
  v->root = rd32(b + 44);
  if (!valid_clus(v, v->root)) goto fail;
  v->free_clus = 0xFFFFFFFFu;
  fsinfo = rd16(b + 48);
  if (fsinfo && fsinfo < res && h->read(disk, lba + fsinfo, 1, b) == 0 &&
      rd32(b) == 0x41615252u && rd32(b + 484) == 0x61417272u) {
    v->fsinfo_lba = lba + fsinfo;
    if (rd32(b + 488) <= v->nclus) v->free_clus = rd32(b + 488);
    v->next_free = rd32(b + 492);
  }
  if (!valid_clus(v, v->next_free)) v->next_free = 2;
  v->cbuf = (uint8_t*)h->alloc(v->csize);
  v->fatc = (uint32_t*)h->alloc(FATC_SECS * 512u);
  if (!v->cbuf || !v->fatc) goto fail;
  {
    uint32_t i; /* cache de leitura da FAT: sem memoria, fica sem */
    for (i = 0; i < RC_N; i++) v->rc[i].buf = (uint32_t*)h->alloc(FATC_SECS * 512u);
  }
#ifndef FAT32_NODC   /* -DFAT32_NODC: sem cache (teste de comparacao) */
  {
    /* cache de pastas: a tabela agora, cada cluster quando entra; sem
     * memoria, fica sem (tudo do disco, como antes) */
    uint32_t n = DC_BYTES / v->csize;
    if (n < DC_MIN) n = DC_MIN;
    if (n > DC_MAX) n = DC_MAX;
    v->dc = (struct dcent*)h->alloc(n * (uint32_t)sizeof(struct dcent));
    if (v->dc) {
      for (i = 0; i < n * (uint32_t)sizeof(struct dcent); i++) ((uint8_t*)v->dc)[i] = 0;
      v->dc_n = n;
    }
  }
#endif
  h->free(b);
  h->log(v->dc ? "[fat32] volume montado (cache de pastas)\n" : "[fat32] volume montado\n");
  return v;
fail:
  if (b) h->free(b);
  if (v) {
    if (v->cbuf) h->free(v->cbuf);
    if (v->fatc) h->free(v->fatc);
    h->free(v);
  }
  return 0;
}

static int f_stat(void* p, const char* path, uint32_t* size) {
  struct vol* v = (struct vol*)p;
  struct ent e;
  if (!v || lookup(v, path ? path : "", &e) != 0) return -1;
  if (e.attr & 0x10) return 1;
  if (size) *size = e.size;
  return 0;
}

/* posicoes guardadas (struct vol pos[]) */
static void pos_clear(struct vol* v) {
  uint32_t i;
  for (i = 0; i < POS_N; i++) v->pos[i].valid = 0;
}
static struct fpos* pos_find(struct vol* v, const char* path) {
  uint32_t i;
  for (i = 0; i < POS_N; i++)
    if (v->pos[i].valid && seq(v->pos[i].path, path)) return &v->pos[i];
  return 0;
}
static struct fpos* pos_victim(struct vol* v) {
  uint32_t i, best = 0;
  for (i = 0; i < POS_N; i++) {
    if (!v->pos[i].valid) return &v->pos[i];
    if (v->pos[i].stamp < v->pos[best].stamp) best = i;
  }
  return &v->pos[best];
}

/* ---------- indice de cadeia (struct vol cix[]) ---------- */
static void cix_clear(struct vol* v) {
  uint32_t i;
  for (i = 0; i < CIX_N; i++) {
    v->cix[i].first = 0;
    v->cix[i].n = 0;
  }
}
static struct cixent* cix_find(struct vol* v, uint32_t first) {
  uint32_t i;
  for (i = 0; i < CIX_N; i++)
    if (v->cix[i].first == first && v->cix[i].n) return &v->cix[i];
  return 0;
}
/* Entrada da cadeia que comeca em first (cria, tirando a menos usada); 0 sem
 * memoria. */
static struct cixent* cix_get(struct vol* v, uint32_t first) {
  struct cixent* c = cix_find(v, first);
  uint32_t i, best = 0;
  if (c) {
    c->stamp = ++v->cix_tick;
    return c;
  }
  if (!valid_clus(v, first)) return 0;
  for (i = 0; i < CIX_N; i++) {
    if (!v->cix[i].n) {
      best = i;
      break;
    }
    if (v->cix[i].stamp < v->cix[best].stamp) best = i;
  }
  c = &v->cix[best];
  if (!c->s) c->s = (uint32_t*)v->h->alloc(CIX_S * 4u);
  if (!c->s) return 0;
  c->first = first;
  c->s[0] = first;
  c->n = 1;
  c->stamp = ++v->cix_tick;
  return c;
}
/* Ponto de partida para chegar ao indice idx: troca (*clus, *steps) por uma
 * amostra mais perto, se houver. */
static void cix_seek(struct vol* v, uint32_t first, uint32_t idx, uint32_t* clus, uint32_t* steps) {
  struct cixent* c = cix_get(v, first);
  uint32_t k;
  if (!c) return;
  k = idx / CIX_STRIDE;
  if (k >= c->n) k = c->n - 1;
  if (k * CIX_STRIDE > *steps || !valid_clus(v, *clus)) {
    *clus = c->s[k];
    *steps = k * CIX_STRIDE;
  }
}
/* Andou ate o indice idx (cluster clus) a partir de um ponto certo da cadeia
 * de first: guarda a amostra se for a proxima. */
static void cix_note(struct vol* v, uint32_t first, uint32_t idx, uint32_t clus) {
  struct cixent* c;
  if (idx % CIX_STRIDE || !valid_clus(v, clus)) return;
  c = cix_find(v, first);
  if (c && idx / CIX_STRIDE == c->n && c->n < CIX_S) c->s[c->n++] = clus;
}

static int f_read(void* p, const char* path, uint32_t off, void* buf, uint32_t len) {
  struct vol* v = (struct vol*)p;
  uint8_t* dst = (uint8_t*)buf;
  uint32_t first, size, idx, clus, done = 0, steps = 0;
  struct fpos* ps;
  uint32_t sidx, sclus;
  if (!v || !path || !buf) return -1;
  ps = pos_find(v, path);
  if (ps) {
    first = ps->first;
    size = ps->size;
  } else {
    struct ent e;
    if (lookup(v, path, &e) != 0 || (e.attr & 0x10)) return -1;
    first = e.clus;
    size = e.size;
  }
  if (off >= size || len == 0) return 0;
  if (len > size - off) len = size - off;
  /* cluster que contem off: da posicao guardada se der, senao do comeco */
  idx = off / v->csize;
  if (ps && ps->idx <= idx && valid_clus(v, ps->clus)) {
    clus = ps->clus;
    steps = ps->idx;
  } else if (ps && ps->sidx <= idx && valid_clus(v, ps->sclus)) {
    clus = ps->sclus;
    steps = ps->sidx;
  } else {
    clus = first;
  }
  if (idx - steps >= CIX_STRIDE) cix_seek(v, first, idx, &clus, &steps);
  while (steps < idx && clus) {
    clus = fat_next(v, clus);
    steps++;
    cix_note(v, first, steps, clus);
  }
  if (!valid_clus(v, clus)) return -1;
  sidx = idx;
  sclus = clus;
  while (done < len) {
    uint32_t co = off % v->csize;
    uint32_t left = len - done;
    if (co == 0 && left >= v->csize && (uintptr_t)dst >= 0x100000u) {
      /* clusters inteiros e seguidos: direto para o buffer */
      uint32_t n = 1, c = clus, nx;
      while ((n + 1) * v->csize <= left && (n + 1) * v->csize <= RUN_MAX &&
             (nx = fat_next(v, c)) == c + 1) {
        c = nx;
        n++;
      }
      if (v->h->read(v->disk, clus_lba(v, clus), n * v->spc, dst + done) != 0) return done ? (int)done : -1;
      done += n * v->csize;
      off += n * v->csize;
      idx += n;
      clus = fat_next(v, c);
    } else {
      uint32_t k = v->csize - co;
      if (k > left) k = left;
      if (load_clus(v, clus) != 0) return done ? (int)done : -1;
      mcopy(dst + done, v->cbuf + co, k);
      done += k;
      off += k;
      if (co + k == v->csize) {
        clus = fat_next(v, clus);
        idx++;
      }
    }
    if (done < len && !clus) break;   /* cadeia menor que o tamanho */
    v->h->yield();
  }
  /* posicao para a proxima leitura (k_fread em sequencia) */
  if (!ps) {
    ps = pos_victim(v);
    scopy(ps->path, path, PATH_MAX);
  }
  ps->first = first;
  ps->size = size;
  ps->idx = idx;
  ps->clus = clus;
  ps->valid = clus != 0;
  if (!ps->valid) {
    ps->idx = 0;
    ps->clus = first;
    ps->valid = valid_clus(v, first);
  }
  ps->sidx = sidx;
  ps->sclus = sclus;
  ps->stamp = ++v->pos_tick;
  return (int)done;
}

struct items_ctx {
  struct fsdrv_item* out;
  int n, max;
};

static int items_cb(void* ctx, const struct ent* e) {
  struct items_ctx* c = (struct items_ctx*)ctx;
  struct fsdrv_item* it;
  if (c->n >= c->max) return 1;
  it = &c->out[c->n];
  /* nome longo se couber (k_dirent tem 32 bytes); senao o 8.3, que abre igual */
  scopy(it->name, slen(e->lname) > 31 ? e->sname : e->lname, (int)sizeof(it->name));
  if (!it->name[0]) return 0;
  it->dir = (e->attr & 0x10) ? 1 : 0;
  it->size = it->dir ? 0 : e->size;
  it->date = e->date;
  it->time = e->time;
  c->n++;
  return 0;
}

static int f_items(void* p, const char* path, struct fsdrv_item* out, int max) {
  struct vol* v = (struct vol*)p;
  struct ent e;
  struct items_ctx c;
  if (!v || !out || max <= 0) return -1;
  if (lookup(v, path ? path : "", &e) != 0 || !(e.attr & 0x10)) return -1;
  c.out = out;
  c.n = 0;
  c.max = max;
  if (dir_scan(v, e.clus, items_cb, &c, &e) < 0 && c.n == 0) return -1;
  return c.n;
}

struct items_long_ctx {
  struct fsdrv_entry* out;
  int n, max;
};

static int items_long_cb(void* ctx, const struct ent* e) {
  struct items_long_ctx* c = (struct items_long_ctx*)ctx;
  struct fsdrv_entry* it;
  if (c->n >= c->max) return 1;
  it = &c->out[c->n];
  scopy(it->name, e->lname[0] ? e->lname : e->sname, (int)sizeof(it->name));
  if (!it->name[0]) return 0;
  it->dir = (e->attr & 0x10) ? 1 : 0;
  it->size = it->dir ? 0 : e->size;
  it->date = e->date;
  it->time = e->time;
  c->n++;
  return 0;
}

/* Lista a pasta inteira com o nome longo completo numa varredura so. */
static int f_items_long(void* p, const char* path, struct fsdrv_entry* out, int max) {
  struct vol* v = (struct vol*)p;
  struct ent e;
  struct items_long_ctx c;
  if (!v || !out || max <= 0) return -1;
  if (lookup(v, path ? path : "", &e) != 0 || !(e.attr & 0x10)) return -1;
  c.out = out;
  c.n = 0;
  c.max = max;
  if (dir_scan(v, e.clus, items_long_cb, &c, &e) < 0 && c.n == 0) return -1;
  return c.n;
}

static int f_long_name(void* p, const char* path, char* out, int max) {
  struct vol* v = (struct vol*)p;
  struct ent e;
  if (!v || !out || max < 2 || !path || !path[0]) return -1;
  if (lookup(v, path, &e) != 0) return -1;
  scopy(out, e.lname, max);
  return 0;
}

static int f_entry(void* p, const char* path, struct fsdrv_entry* out) {
  struct vol* v = (struct vol*)p;
  struct ent e;
  if (!v || !out || !path || !path[0]) return -1;
  if (lookup(v, path, &e) != 0) return -1;
  scopy(out->name, e.lname[0] ? e.lname : e.sname, (int)sizeof(out->name));
  out->dir = (e.attr & 0x10) ? 1 : 0;
  out->size = out->dir ? 0 : e.size;
  out->date = e.date;
  out->time = e.time;
  return 0;
}

static int f_space(void* p, uint32_t* total_kb, uint32_t* free_kb) {
  struct vol* v = (struct vol*)p;
  if (!v) return -1;
  if (v->free_clus == 0xFFFFFFFFu) {
    /* sem FSInfo: conta a FAT uma vez (somente leitura, nao muda) */
    uint32_t c, free_n = 0;
    for (c = 2; c < v->nclus + 2; c++) {
      uint32_t sec = c / 128u;
      int w = fat_win(v, sec);
      if (w < 0) return -1;
      if (w > 0) {
        v->h->yield();
        /* outra chamada pode ter trocado a janela no yield: le de novo */
        if (sec < v->fatc_first || sec >= v->fatc_first + v->fatc_n) {
          c--;
          continue;
        }
      }
      if ((v->fatc[c - v->fatc_first * 128u] & 0x0FFFFFFFu) == 0) free_n++;
    }
    v->free_clus = free_n;
  }
  if (total_kb) *total_kb = (uint32_t)((uint64_t)v->nclus * v->csize / 1024u);
  if (free_kb) *free_kb = (uint32_t)((uint64_t)v->free_clus * v->csize / 1024u);
  return 0;
}


/* ---------- escrita (mkdir) ---------- */
static void wr16(uint8_t* p, uint16_t x) {
  p[0] = (uint8_t)x;
  p[1] = (uint8_t)(x >> 8);
}
static void wr32(uint8_t* p, uint32_t x) {
  wr16(p, (uint16_t)x);
  wr16(p + 2, (uint16_t)(x >> 16));
}
static void mzero(void* d, uint32_t n) {
  uint8_t* a = (uint8_t*)d;
  while (n--) *a++ = 0;
}

/* Entrada crua da FAT ativa (pela janela fatc). 0 ok. */
static int fat_get(struct vol* v, uint32_t c, uint32_t* out) {
  if (!valid_clus(v, c) || fat_win(v, c / 128u) < 0) return -1;
  *out = v->fatc[c - v->fatc_first * 128u] & 0x0FFFFFFFu;
  return 0;
}

/* val (28 bits, preserva os 4 de cima) na janela; vai ao disco no fat_flush.
 * sbuf nao e mais usado (fica pela assinatura antiga). 0 ok. */
static int fat_set(struct vol* v, uint32_t c, uint32_t val, uint8_t* sbuf) {
  uint32_t sec = c / 128u;
  uint32_t* e;
  (void)sbuf;
  if (!valid_clus(v, c) || fat_win(v, sec) < 0) return -1;
  rc_clear(v);
  e = &v->fatc[c - v->fatc_first * 128u];
  if (v->fsum && c / FSUM_ENT < v->fsum_done) {
    uint32_t w = c / FSUM_ENT;
    int was_free = (*e & 0x0FFFFFFFu) == 0, now_free = (val & 0x0FFFFFFFu) == 0;
    if (was_free && !now_free && v->fsum[w]) v->fsum[w]--;
    else if (!was_free && now_free && v->fsum[w] < FSUM_ENT) v->fsum[w]++;
  }
  *e = (*e & 0xF0000000u) | (val & 0x0FFFFFFFu);
  if (!v->fatc_d1) {
    v->fatc_d0 = sec;
    v->fatc_d1 = sec + 1;
  } else {
    if (sec < v->fatc_d0) v->fatc_d0 = sec;
    if (sec + 1 > v->fatc_d1) v->fatc_d1 = sec + 1;
  }
  return 0;
}

/* FSInfo com o contador e a dica atuais (falha aqui nao desfaz nada). */
static void fsinfo_save(struct vol* v, uint8_t* sbuf) {
  fat_flush(v);
  if (!v->fsinfo_lba || v->h->read(v->disk, v->fsinfo_lba, 1, sbuf) != 0) return;
  if (rd32(sbuf) != 0x41615252u || rd32(sbuf + 484) != 0x61417272u) return;
  wr32(sbuf + 488, v->free_clus);
  wr32(sbuf + 492, v->next_free);
  vwrite(v, v->fsinfo_lba, 1, sbuf);
}

/* Aviso na serial quando uma gravacao le mais de 1 MB do disco (o PrtSc de
 * 14/12/2026 lia 31 MB para gravar 1,7 MB): quanto foi de janelas da FAT,
 * do cache de leitura da FAT e de clusters (pastas). */
static void op_start(struct vol* v) { v->st_fat = v->st_rc = v->st_clus = v->st_m1 = v->st_m2 = 0; }
static uint32_t op_read(const struct vol* v) { return v->st_fat + v->st_rc + v->st_clus; }
static char* put_dec(char* p, uint32_t x) {
  char d[10];
  int n = 0;
  do {
    d[n++] = (char)('0' + x % 10u);
    x /= 10u;
  } while (x);
  while (n) *p++ = d[--n];
  return p;
}
static void op_log(struct vol* v, const char* what, const char* path) {
  char m[200];
  char* p = m;
  const char* s;
  uint32_t kb = (v->st_fat + v->st_rc + v->st_clus) / 2u;
  int i;
  if (kb < 1024u) return;
  for (s = "[fat32] "; *s;) *p++ = *s++;
  for (s = what; *s;) *p++ = *s++;
  *p++ = ' ';
  for (i = 0; path[i] && i < 60; i++) *p++ = path[i];
  for (s = ": leu "; *s;) *p++ = *s++;
  p = put_dec(p, kb);
  for (s = " KB (FAT "; *s;) *p++ = *s++;
  p = put_dec(p, v->st_fat / 2u);
  for (s = ", FAT leitura "; *s;) *p++ = *s++;
  p = put_dec(p, v->st_rc / 2u);
  for (s = ", clusters "; *s;) *p++ = *s++;
  p = put_dec(p, v->st_clus / 2u);
  if (v->st_m2) {
    for (s = " KB; alocar "; *s;) *p++ = *s++;
    p = put_dec(p, v->st_m1 / 2u);
    for (s = ", dados "; *s;) *p++ = *s++;
    p = put_dec(p, (v->st_m2 - v->st_m1) / 2u);
    for (s = ", entrada "; *s;) *p++ = *s++;
    p = put_dec(p, (op_read(v) - v->st_m2) / 2u);
  }
  for (s = " KB)\n"; *s;) *p++ = *s++;
  *p = 0;
  v->h->log(m);
}

/* Monta o mapa de livres (uma vez por montagem; sem memoria, fica sem e a
 * busca le a FAT como antes). Le a FAT inteira pela janela fatc e cede a CPU
 * entre as janelas: chamado no comeco de uma gravacao, antes de ela guardar
 * qualquer estado. Uma janela ja contada acompanha as mudancas (fat_set);
 * as que faltam sao lidas como estiverem na hora. Acerta free_clus. */
static void fsum_build(struct vol* v) {
  uint32_t w, total = 0;
  if (!v->fsum) {
    if (v->fsum_n) return;   /* ja tentou: sem memoria ou erro de disco */
    v->fsum_n = (v->nclus + 2u + FSUM_ENT - 1u) / FSUM_ENT;
    v->fsum = (uint16_t*)v->h->alloc(v->fsum_n * 2u);
    if (!v->fsum) return;
    v->fsum_done = 0;
  }
  while (v->fsum_done < v->fsum_n) {
    uint32_t c, c0, c1, n = 0;
    w = v->fsum_done;
    if (fat_win(v, w * FATC_SECS) < 0) {
      v->h->free(v->fsum);   /* erro de disco: sem mapa */
      v->fsum = 0;
      return;
    }
    c0 = w * FSUM_ENT;
    c1 = c0 + FSUM_ENT;
    if (c0 < 2u) c0 = 2u;
    if (c1 > v->nclus + 2u) c1 = v->nclus + 2u;
    for (c = c0; c < c1; c++)
      if ((v->fatc[c - v->fatc_first * 128u] & 0x0FFFFFFFu) == 0) n++;
    v->fsum[w] = (uint16_t)n;
    v->fsum_done = w + 1;
    v->h->yield();
  }
  for (w = 0; w < v->fsum_n; w++) total += v->fsum[w];
  v->free_clus = total;
  {
    char m[96];
    char* p = m;
    const char* s;
    for (s = "[fat32] mapa de livres pronto: "; *s;) *p++ = *s++;
    p = put_dec(p, v->fsum_n);
    for (s = " janelas, "; *s;) *p++ = *s++;
    p = put_dec(p, total);
    for (s = " clusters livres\n"; *s;) *p++ = *s++;
    *p = 0;
    v->h->log(m);
  }
}

static int fsum_ok(const struct vol* v) { return v->fsum && v->fsum_done == v->fsum_n; }

/* Primeiro cluster livre a partir da dica (sem marcar). 0 = cheio/erro. Com o
 * mapa pronto, janela sem livre e pulada sem ler a FAT. */
static uint32_t clus_free_find(struct vol* v, int* err) {
  uint32_t c = v->next_free, n = 0, val, end = v->nclus + 2u;
  if (!valid_clus(v, c)) c = 2;
  while (n < v->nclus) {
    if (fsum_ok(v) && v->fsum[c / FSUM_ENT] == 0) {
      uint32_t nx = (c / FSUM_ENT + 1u) * FSUM_ENT;
      if (nx >= end) {
        n += end - c;
        c = 2;
      } else {
        n += nx - c;
        c = nx;
      }
      continue;
    }
    if (fat_get(v, c, &val) != 0) {
      *err = -3;
      return 0;
    }
    if (val == 0) return c;
    n++;
    if (++c >= end) c = 2;
  }
  *err = -2;
  return 0;
}

/* Cluster novo, zerado no disco e marcado como fim de cadeia; prev != 0 e
 * ligado a ele. 0 se nao ha espaco ou erro (*err = -2 cheio, -3 disco). */
static uint32_t clus_alloc(struct vol* v, uint32_t prev, uint8_t* sbuf, int* err) {
  uint32_t c = clus_free_find(v, err);
  if (!c) return 0;
  /* zera antes de ligar: uma pasta nunca aponta para lixo */
  mzero(v->cbuf, v->csize);
  v->cbuf_clus = 0;
  if (vwrite(v, clus_lba(v, c), v->spc, v->cbuf) != 0) {
    *err = -3;
    return 0;
  }
  v->cbuf_clus = c;
  if (fat_set(v, c, 0x0FFFFFFFu, sbuf) != 0 || (prev && fat_set(v, prev, c, sbuf) != 0)) {
    *err = -3;
    return 0;
  }
  if (v->free_clus != 0xFFFFFFFFu && v->free_clus) v->free_clus--;
  v->next_free = c + 1 < v->nclus + 2 ? c + 1 : 2;
  return c;
}

/* Grava 32 bytes na posicao (clus, off) de uma pasta e anda para a proxima. */
static int slot_put(struct vol* v, uint32_t* clus, uint32_t* off, const uint8_t* e) {
  if (load_clus(v, *clus) != 0) return -1;
  mcopy(v->cbuf + *off, e, 32);
  if (vwrite(v, clus_lba(v, *clus) + *off / 512u, 1, v->cbuf + (*off & ~511u)) != 0) {
    v->cbuf_clus = 0;
    return -1;
  }
  *off += 32;
  if (*off >= v->csize) {
    *off = 0;
    *clus = fat_next(v, *clus);
  }
  return 0;
}

/* Caractere valido num nome 8.3 (ja em maiuscula). */
static int sfn_ok(unsigned char c) {
  if (c >= 0x80) return 1;
  if (c >= 'A' && c <= 'Z') return 1;
  if (c >= '0' && c <= '9') return 1;
  return c == '$' || c == '%' || c == '\'' || c == '-' || c == '_' || c == '@' || c == '~' ||
         c == '`' || c == '!' || c == '(' || c == ')' || c == '{' || c == '}' || c == '^' ||
         c == '#' || c == '&';
}

static unsigned char oem_upper(unsigned char c) {
  return (unsigned char)uni_to_oem(uni_fold(oem_to_uni(c)));
}

/* Nome aceito para criar: sem \ / : * ? " < > | nem controle, nao so pontos. */
static int lfn_ok(const char* n) {
  int i, dots = 1;
  for (i = 0; n[i]; i++) {
    unsigned char c = (unsigned char)n[i];
    if (c < 0x20 || c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' || c == '"' ||
        c == '<' || c == '>' || c == '|')
      return 0;
    if (c != '.') dots = 0;
  }
  return i > 0 && i < NAME_MAX && !dots && n[i - 1] != ' ' && n[i - 1] != '.';
}

/* Monta o 8.3 de name em n11. Devolve 0 se o nome e um 8.3 exato (com nt =
 * bits de minuscula do NT, sem LFN), 1 se precisa de LFN e ~N (base/ext
 * prontas em n11, sem o ~N), 2 se precisa de LFN mas n11 serve sem ~N
 * (caixa misturada). */
static int sfn_make(const char* name, uint8_t* n11, uint8_t* nt) {
  int i, dot = -1, bl = 0, el = 0, lossy = 0, lo[2] = { 0, 0 }, up[2] = { 0, 0 };
  int len = slen(name);
  for (i = 0; i < 11; i++) n11[i] = ' ';
  *nt = 0;
  for (i = len - 1; i > 0; i--)
    if (name[i] == '.') {
      dot = i;
      break;
    }
  for (i = 0; i < len; i++) {
    unsigned char c = (unsigned char)name[i], u;
    int part = dot >= 0 && i > dot;
    if (i == dot) continue;
    if (c == ' ' || (c == '.' && !part && i != dot)) {
      lossy = 1;   /* espacos e pontos extras somem */
      continue;
    }
    u = oem_upper(c);
    if (u != c) lo[part] = 1;
    else if (c >= 'A' && c <= 'Z') up[part] = 1;
    if (!sfn_ok(u)) {
      u = '_';
      lossy = 1;
    }
    if (!part) {
      if (bl < 8) n11[bl] = u;
      else lossy = 1;
      bl++;
    } else {
      if (el < 3) n11[8 + el] = u;
      else lossy = 1;
      el++;
    }
  }
  if (bl == 0) {
    n11[0] = '_';
    lossy = 1;
  }
  if (n11[0] == 0xE5) n11[0] = 0x05;
  if (lossy) return 1;
  if ((lo[0] && up[0]) || (lo[1] && up[1])) return 2;
  if (lo[0]) *nt |= 0x08;
  if (lo[1]) *nt |= 0x10;
  return 0;
}

struct sfn_ctx {
  char want[13];
};

static int sfn_cb(void* ctx, const struct ent* e) {
  return name_eq_fold(e->sname, ((struct sfn_ctx*)ctx)->want);
}

/* 1 se ja existe na pasta um 8.3 igual a n11; -1 erro. */
static int sfn_used(struct vol* v, uint32_t dir, const uint8_t* n11, struct ent* tmp) {
  struct sfn_ctx c;
  uint8_t e[32];
  mzero(e, 32);
  mcopy(e, n11, 11);
  short_name(e, c.want);
  return dir_scan(v, dir, sfn_cb, &c, tmp);
}

/* Poe ~N na base do 8.3 (base ate 8-len("~N")). */
static void sfn_tail(uint8_t* n11, const uint8_t* base, uint32_t num) {
  char t[8];
  int tl = 0, bl = 0, i;
  uint32_t x = num;
  char d[8];
  int dn = 0;
  while (x) {
    d[dn++] = (char)('0' + x % 10u);
    x /= 10u;
  }
  t[tl++] = '~';
  while (dn) t[tl++] = d[--dn];
  while (bl < 8 && base[bl] != ' ') bl++;
  if (bl > 8 - tl) bl = 8 - tl;
  for (i = 0; i < 8; i++) n11[i] = ' ';
  for (i = 0; i < bl; i++) n11[i] = base[i];
  for (i = 0; i < tl; i++) n11[bl + i] = (uint8_t)t[i];
}

/* Numeros ~N ja usados na pasta por esta base (um bit por N < SFN_MAPN).
 * Antes o dir_add tentava ~1, ~2, ... varrendo a pasta inteira a cada um: com
 * 1373 printscreen-*.png no /d/\TEMP eram 1374 varreduras e 31 MB lidos da FAT
 * para gravar um print (14/12/2026). Agora uma varredura marca os usados. */
#define SFN_MAPN 65536u
struct sfn_map_ctx {
  const uint8_t* base;
  uint8_t* bits;
};

static int sfn_map_cb(void* ctx, const struct ent* e) {
  struct sfn_map_ctx* m = (struct sfn_map_ctx*)ctx;
  const char* s = e->sname;
  uint32_t num = 0;
  int i = 0, nd = 0;
  uint8_t n11[11], raw[32];
  char want[13];
  while (s[i] && s[i] != '~') i++;
  if (s[i] != '~') return 0;
  i++;
  while (s[i] >= '0' && s[i] <= '9' && nd < 6) {
    num = num * 10u + (uint32_t)(s[i] - '0');
    i++;
    nd++;
  }
  if (!nd || (s[i] && s[i] != '.') || num == 0 || num >= SFN_MAPN) return 0;
  /* o 8.3 que sfn_tail daria a este N tem que ser exatamente o da entrada */
  mcopy(n11, m->base, 11);
  sfn_tail(n11, m->base, num);
  mzero(raw, 32);
  mcopy(raw, n11, 11);
  short_name(raw, want);
  if (name_eq_fold(e->sname, want)) m->bits[num >> 3] |= (uint8_t)(1u << (num & 7u));
  return 0;
}

/* Separa path em pai (*parent: "" na raiz, ou par cortado na barra) e ultimo
 * nome (*leaf, dentro de par). 0 ok; -1 caminho invalido. */
static int split_path(const char* path, char* par, const char** parent, const char** leaf) {
  int len, i, s = -1;
  len = slen(path);
  while (len > 0 && (path[len - 1] == '\\' || path[len - 1] == '/')) len--;
  if (len <= 0 || len >= PATH_MAX) return -1;
  for (i = 0; i < len; i++) {
    par[i] = path[i];
    if (path[i] == '\\' || path[i] == '/') s = i;
  }
  par[len] = 0;
  *leaf = par + s + 1;
  if (!lfn_ok(*leaf)) return -1;
  if (s >= 0) par[s] = 0;
  *parent = s >= 0 ? par : "";
  return 0;
}

/* Cria em dir as entradas de leaf (LFN se precisar + 8.3). tpl traz os 32
 * bytes do 8.3 sem o nome (atributo, datas, cluster, tamanho). 0 ok; -1
 * nome; -2 pasta/disco cheio; -3 disco. */
static int dir_add(struct vol* v, uint32_t dir, const char* leaf, const uint8_t* tpl,
                   uint8_t* sbuf) {
  struct ent e;
  uint8_t n11[11], base[11], nt, sum, ent[32];
  uint32_t nl, need, clus, off, run_clus = 0, run_off = 0, run = 0, last = 0, newc, guard = 0;
  int kind, err = -3, r = 0;

  /* nome: 8.3 exato ou LFN + apelido */
  kind = sfn_make(leaf, n11, &nt);
  if (kind == 2 && (r = sfn_used(v, dir, n11, &e)) != 0) kind = 1;
  if (r < 0) return -3;
  if (kind == 1) {
    uint32_t num = 0;
    uint8_t* bits;
    mcopy(base, n11, 11);
    /* o menor ~N livre pelo mapa (uma varredura) e uma conferencia */
    bits = (uint8_t*)v->h->alloc(SFN_MAPN / 8u);
    if (bits) {
      struct sfn_map_ctx m;
      mzero(bits, SFN_MAPN / 8u);
      m.base = base;
      m.bits = bits;
      r = dir_scan(v, dir, sfn_map_cb, &m, &e);
      if (r >= 0)
        for (num = 1; num < SFN_MAPN && ((bits[num >> 3] >> (num & 7u)) & 1u); num++) {
        }
      v->h->free(bits);
      if (r < 0) return -3;
      if (num >= SFN_MAPN) num = 0;
      if (num) {
        sfn_tail(n11, base, num);
        r = sfn_used(v, dir, n11, &e);
        if (r < 0) return -3;
        if (r != 0) num = 0;   /* o mapa errou: do jeito antigo */
      }
    }
    if (!num) {
      for (num = 1; num < 1000000u; num++) {
        sfn_tail(n11, base, num);
        r = sfn_used(v, dir, n11, &e);
        if (r < 0) return -3;
        if (r == 0) break;
      }
      if (num >= 1000000u) return -1;
    }
    r = 0;
  }
  nl = kind ? (uint32_t)(slen(leaf) + 12) / 13u : 0;
  need = nl + 1;

  /* need entradas livres seguidas na pasta (estende se faltar) */
  clus = dir;
  while (valid_clus(v, clus)) {
    if (++guard > v->nclus) return -3;
    if (load_dir(v, clus) != 0) return -3;
    for (off = 0; off < v->csize; off += 32) {
      uint8_t b0 = v->cbuf[off];
      if (b0 == 0x00 || b0 == 0xE5) {
        if (!run) {
          run_clus = clus;
          run_off = off;
        }
        if (++run >= need) goto found;
      } else {
        run = 0;
      }
    }
    last = clus;
    clus = fat_next(v, clus);
  }
  while (run < need) {
    if ((guard + 1) * (v->csize / 32u) > 65536u) return -2;   /* pasta no limite */
    newc = clus_alloc(v, last, sbuf, &err);
    if (!newc) return err;
    guard++;
    if (!run) {
      run_clus = newc;
      run_off = 0;
    }
    run += v->csize / 32u;
    last = newc;
  }
found:
  /* a FAT (cluster do conteudo, pasta estendida) antes da entrada que aponta */
  if (fat_flush(v) != 0) return -3;
  /* LFN (do ultimo pedaco para o primeiro) e o 8.3 */
  sum = sum11(n11);
  clus = run_clus;
  off = run_off;
  for (r = (int)nl; r >= 1; r--) {
    int k, base_i = (r - 1) * 13, ended = 0;
    mzero(ent, 32);
    ent[0] = (uint8_t)(r | (r == (int)nl ? 0x40 : 0));
    ent[11] = 0x0F;
    ent[13] = sum;
    for (k = 0; k < 13; k++) {
      uint16_t u;
      int ci = base_i + k;
      if (ended) u = 0xFFFF;
      else if (ci < slen(leaf)) u = oem_to_uni((unsigned char)leaf[ci]);
      else {
        u = 0;
        ended = 1;
      }
      wr16(ent + lfn_off[k], u);
    }
    if (!valid_clus(v, clus) || slot_put(v, &clus, &off, ent) != 0) return -3;
  }
  mcopy(ent, tpl, 32);
  mcopy(ent, n11, 11);
  ent[12] = kind == 0 ? nt : 0;
  if (!valid_clus(v, clus) || slot_put(v, &clus, &off, ent) != 0) return -3;
  return 0;
}

/* 8.3 sem nome: atributo, datas, primeiro cluster e tamanho. */
static void ent_tpl(uint8_t* ent, uint8_t attr, uint16_t date, uint16_t time, uint32_t clus,
                    uint32_t size) {
  int i;
  mzero(ent, 32);
  for (i = 0; i < 11; i++) ent[i] = ' ';
  ent[11] = attr;
  wr16(ent + 14, time);
  wr16(ent + 16, date);
  wr16(ent + 18, date);
  wr16(ent + 22, time);
  wr16(ent + 24, date);
  wr16(ent + 20, (uint16_t)(clus >> 16));
  wr16(ent + 26, (uint16_t)clus);
  wr32(ent + 28, size);
}

static int f_mkdir(void* p, const char* path, uint16_t date, uint16_t time) {
  struct vol* v = (struct vol*)p;
  struct ent e;
  struct find_ctx fc;
  char par[PATH_MAX];
  const char* leaf;
  const char* parent;
  uint8_t ent[32];
  uint8_t* sbuf;
  uint32_t dir, newc, i;
  int err = -3, r;
  if (!v || !path || split_path(path, par, &parent, &leaf) != 0) return -1;
  if (!fsum_ok(v)) fsum_build(v);   /* antes de guardar estado: ele cede a CPU */
  if (lookup(v, parent, &e) != 0 || !(e.attr & 0x10)) return -1;
  dir = e.clus;
  fc.want = leaf;
  r = dir_scan(v, dir, find_cb, &fc, &e);
  if (r < 0) return -3;
  if (r == 1) return (e.attr & 0x10) ? 1 : -1;

  sbuf = (uint8_t*)v->h->alloc(512);
  if (!sbuf) return -3;
  /* a pasta nova: cluster zerado com . e .. */
  newc = clus_alloc(v, 0, sbuf, &err);
  if (!newc) goto out;
  if (load_clus(v, newc) != 0) goto out;
  ent_tpl(ent, 0x10, date, time, newc, 0);
  ent[0] = '.';
  mcopy(v->cbuf, ent, 32);
  ent[1] = '.';
  i = dir == v->root ? 0 : dir;
  wr16(ent + 20, (uint16_t)(i >> 16));
  wr16(ent + 26, (uint16_t)i);
  mcopy(v->cbuf + 32, ent, 32);
  if (vwrite(v, clus_lba(v, newc), 1, v->cbuf) != 0) {
    v->cbuf_clus = 0;
    goto out;
  }
  ent_tpl(ent, 0x10, date, time, newc, 0);
  err = dir_add(v, dir, leaf, ent, sbuf);
  if (err != 0) {
    fat_set(v, newc, 0, sbuf);   /* devolve o cluster da pasta */
    if (v->free_clus != 0xFFFFFFFFu) v->free_clus++;
  }
out:
  fsinfo_save(v, sbuf);
  v->h->free(sbuf);
  pos_clear(v);
  return err;
}

/* Libera a cadeia que comeca em c (na janela; quem chama faz o flush). */
static void chain_free(struct vol* v, uint32_t c, uint8_t* sbuf) {
  uint32_t guard = 0;
  cix_clear(v);
  while (valid_clus(v, c) && guard++ <= v->nclus) {
    uint32_t nx = 0;
    if (fat_get(v, c, &nx) != 0 || nx == 0) break;   /* ja livre: cadeia estranha, para */
    if (fat_set(v, c, 0, sbuf) != 0) break;
    if (v->free_clus != 0xFFFFFFFFu) v->free_clus++;
    if (c < v->next_free) v->next_free = c;
    c = nx >= CL_END ? 0 : nx;
  }
}

static int f_write(void* p, const char* path, const void* data, uint32_t len, uint16_t date,
                   uint16_t time) {
  struct vol* v = (struct vol*)p;
  const uint8_t* src = (const uint8_t*)data;
  struct ent e;
  struct find_ctx fc;
  char par[PATH_MAX];
  const char* leaf;
  const char* parent;
  uint8_t ent[32];
  uint8_t* sbuf;
  uint32_t dir, nclus, first = 0, prev = 0, i, c, done;
  int err = -3, r, exists;
  if (!v || !path || (len && !data) || split_path(path, par, &parent, &leaf) != 0) return -1;
  if (!fsum_ok(v)) fsum_build(v);   /* antes de guardar estado: ele cede a CPU */
  op_start(v);
  if (lookup(v, parent, &e) != 0 || !(e.attr & 0x10)) return -1;
  dir = e.clus;
  fc.want = leaf;
  r = dir_scan(v, dir, find_cb, &fc, &e);
  if (r < 0) return -3;
  exists = r == 1;
  if (exists && (e.attr & 0x10)) return -1;
  if (exists && (e.attr & 0x01)) return -1;   /* somente leitura */

  sbuf = (uint8_t*)v->h->alloc(512);
  if (!sbuf) return -3;
  v->cbuf_clus = 0;
  pos_clear(v);

  /* 1) cadeia nova inteira na FAT (marcada na janela) */
  nclus = (len + v->csize - 1) / v->csize;
  if (v->free_clus != 0xFFFFFFFFu && nclus > v->free_clus) {
    err = -2;
    goto out;
  }
  for (i = 0; i < nclus; i++) {
    c = clus_free_find(v, &err);
    if (!c) goto undo;
    if (fat_set(v, c, 0x0FFFFFFFu, sbuf) != 0) goto undo;
    if (prev && fat_set(v, prev, c, sbuf) != 0) goto undo;
    if (!first) first = c;
    prev = c;
    if (v->free_clus != 0xFFFFFFFFu && v->free_clus) v->free_clus--;
    v->next_free = c + 1 < v->nclus + 2 ? c + 1 : 2;
  }
  if (fat_flush(v) != 0) goto undo;
  v->st_m1 = op_read(v);

  /* 2) dados: trechos de clusters seguidos direto do buffer; a ponta pelo cbuf */
  c = first;
  done = 0;
  while (done < len && valid_clus(v, c)) {
    uint32_t left = len - done;
    if (left >= v->csize && (uintptr_t)(src + done) >= 0x100000u) {
      uint32_t n = 1, cc = c, nx;
      while ((n + 1) * v->csize <= left && (n + 1) * v->csize <= RUN_MAX &&
             (nx = fat_next(v, cc)) == cc + 1) {
        cc = nx;
        n++;
      }
      if (vwrite(v, clus_lba(v, c), n * v->spc, src + done) != 0) goto undo;
      done += n * v->csize;
      c = fat_next(v, cc);
    } else {
      uint32_t k = left < v->csize ? left : v->csize;
      mcopy(v->cbuf, src + done, k);
      if (k < v->csize) mzero(v->cbuf + k, v->csize - k);
      if (vwrite(v, clus_lba(v, c), v->spc, v->cbuf) != 0) goto undo;
      v->cbuf_clus = 0;
      done += k;
      c = fat_next(v, c);
    }
    v->h->yield();
    v->cbuf_clus = 0;
  }
  if (done < len) goto undo;
  v->st_m2 = op_read(v);

  /* 3) entrada: troca no lugar ou cria; so depois solta a cadeia antiga */
  if (exists) {
    uint32_t old = e.clus;
    if (load_clus(v, e.pos_clus) != 0) goto undo;
    {
      uint8_t* d = v->cbuf + e.pos_off;
      d[11] = (uint8_t)((d[11] & 0x06) | 0x20);
      wr16(d + 18, date);
      wr16(d + 22, time);
      wr16(d + 24, date);
      wr16(d + 20, (uint16_t)(first >> 16));
      wr16(d + 26, (uint16_t)first);
      wr32(d + 28, len);
    }
    if (vwrite(v, clus_lba(v, e.pos_clus) + e.pos_off / 512u, 1,
                    v->cbuf + (e.pos_off & ~511u)) != 0) {
      v->cbuf_clus = 0;
      goto undo;
    }
    if (valid_clus(v, old) && old != first) chain_free(v, old, sbuf);
    err = 0;
  } else {
    ent_tpl(ent, 0x20, date, time, first, len);
    err = dir_add(v, dir, leaf, ent, sbuf);
    if (err != 0) goto undo_keep;
  }
  goto out;
undo:
  err = err == -2 ? -2 : -3;
undo_keep:
  if (first) chain_free(v, first, sbuf);
out:
  fsinfo_save(v, sbuf);
  v->h->free(sbuf);
  pos_clear(v);
  op_log(v, "gravar", path);
  return err;
}

/* Grava len bytes em off no arquivo que ja existe, no lugar (sem copiar o
 * resto), e deixa o tamanho em nsize (~0u: o maior entre o atual e off+len).
 * A cadeia cresce ou encolhe; a entrada da pasta so e regravada quando o
 * tamanho ou o primeiro cluster mudam. off nao pode passar do tamanho atual
 * e off+len nao pode passar de nsize. Bytes novos que a escrita nao cobre
 * (nsize > off+len) ficam zerados. 0 ok; -1 invalido/nao existe; -2 disco
 * cheio; -3 erro de disco. */
static int f_write_at(void* p, const char* path, uint32_t off, const void* data, uint32_t len,
                      uint32_t nsize, uint16_t date, uint16_t time) {
  struct vol* v = (struct vol*)p;
  const uint8_t* src = (const uint8_t*)data;
  struct ent e;
  uint8_t* sbuf;
  uint32_t size, end, fin, nc, wc0, wc1, idx, clus, prev = 0, first, old_nc, walk;
  int err = 0, fat_changed = 0;
  if (!v || !path || (len && !data)) return -1;
  if (!fsum_ok(v)) fsum_build(v);   /* antes de guardar estado: ele cede a CPU */
  if (lookup(v, path, &e) != 0 || (e.attr & 0x10) || (e.attr & 0x01)) return -1;
  size = e.size;
  first = e.clus;
  end = off + len;
  if (end < off || off > size) return -1;
  fin = nsize == ~0u ? (end > size ? end : size) : nsize;
  if (fin < end) return -1;
  nc = (fin + v->csize - 1) / v->csize;
  old_nc = (size + v->csize - 1) / v->csize;
  if (len) {
    wc0 = off / v->csize;
    wc1 = (end - 1) / v->csize;
  } else {
    wc0 = 1;
    wc1 = 0;  /* nada a gravar */
  }
  sbuf = (uint8_t*)v->h->alloc(512);
  if (!sbuf) return -3;
  pos_clear(v);
  /* ate onde andar: o fim da escrita, e o fim da cadeia se o tamanho muda */
  walk = len ? wc1 + 1 : 0;
  if (fin != size && nc > walk) walk = nc;
  if (fin != size && old_nc > walk) walk = old_nc;
  clus = valid_clus(v, first) ? first : 0;
  idx = 0;
  /* Comeca na amostra do indice antes do primeiro cluster gravado: os
   * clusters antes de wc0 que ja existiam nao mudam (z0 >= size). A amostra
   * tem de ser um cluster que ja existe, para prev ficar certo. */
  if (clus && len && wc0 >= CIX_STRIDE && old_nc) {
    uint32_t want = wc0 < old_nc ? wc0 : old_nc - 1, steps = 0;
    cix_seek(v, first, want, &clus, &steps);
    idx = steps;
  }
  for (; idx < walk && idx < nc; idx++) {
    if (idx && !fat_changed) cix_note(v, first, idx, clus);
    int fresh = 0;
    if (!clus) {
      /* cluster novo no fim da cadeia (sem zerar: e preenchido abaixo) */
      clus = clus_free_find(v, &err);
      if (!clus) goto fail;
      if (fat_set(v, clus, 0x0FFFFFFFu, sbuf) != 0 || (prev && fat_set(v, prev, clus, sbuf) != 0)) {
        err = -3;
        goto fail;
      }
      if (!prev) first = clus;
      if (v->free_clus != 0xFFFFFFFFu && v->free_clus) v->free_clus--;
      v->next_free = clus + 1 < v->nclus + 2 ? clus + 1 : 2;
      fresh = 1;
      fat_changed = 1;
    }
    {
      uint32_t cs = idx * v->csize, ce = cs + v->csize;
      /* W: o que a escrita cobre neste cluster; Z: bytes que passam a existir
       * sem dado (entre o tamanho antigo e nsize) e precisam ficar zerados */
      uint32_t w0 = 0, w1 = 0, z0, z1;
      if (idx >= wc0 && idx <= wc1) {
        w0 = off > cs ? off : cs;
        w1 = end < ce ? end : ce;
      }
      z0 = size > end ? size : end;
      if (z0 < cs) z0 = cs;
      z1 = fin < ce ? fin : ce;
      if (w0 == cs && w1 == ce && (uintptr_t)(src + (cs - off)) >= 0x100000u) {
        /* cluster inteiro: direto do buffer (e os seguidos de uma vez) */
        uint32_t n = 1, c = clus, nx;
        while (idx + n <= wc1 && (idx + n + 1) * v->csize <= end && n * v->csize < RUN_MAX &&
               (nx = fat_next(v, c)) == c + 1) {
          c = nx;
          n++;
        }
        if (vwrite(v, clus_lba(v, clus), n * v->spc, src + (cs - off)) != 0) {
          err = -3;
          goto fail;
        }
        v->cbuf_clus = 0;
        idx += n - 1;
        clus = c;
      } else if (fresh || w1 > w0 || z1 > z0) {
        if (fresh) {
          mzero(v->cbuf, v->csize);
          v->cbuf_clus = 0;
        } else if (load_clus(v, clus) != 0) {
          err = -3;
          goto fail;
        }
        if (z1 > z0) mzero(v->cbuf + (z0 - cs), z1 - z0);
        if (w1 > w0) mcopy(v->cbuf + (w0 - cs), src + (w0 - off), w1 - w0);
        if (vwrite(v, clus_lba(v, clus), v->spc, v->cbuf) != 0) {
          v->cbuf_clus = 0;
          err = -3;
          goto fail;
        }
        v->cbuf_clus = clus;
      }
    }
    prev = clus;
    clus = fat_next(v, clus);
    v->h->yield();
  }
  /* encolheu: corta a cadeia depois do ultimo cluster que fica */
  if (fin < size) {
    if (nc == 0) {
      if (valid_clus(v, first)) chain_free(v, first, sbuf);
      first = 0;
    } else if (prev && clus) {
      if (fat_set(v, prev, 0x0FFFFFFFu, sbuf) != 0) {
        err = -3;
        goto fail;
      }
      chain_free(v, clus, sbuf);
    }
    fat_changed = 1;
  }
  if (fat_changed && fat_flush(v) != 0) {
    err = -3;
    goto fail;
  }
  if (fin != size || first != e.clus) {
    if (load_clus(v, e.pos_clus) != 0) {
      err = -3;
      goto fail;
    }
    {
      uint8_t* d = v->cbuf + e.pos_off;
      d[11] = (uint8_t)((d[11] & 0x06) | 0x20);
      if (date) {
        wr16(d + 18, date);
        wr16(d + 22, time);
        wr16(d + 24, date);
      }
      wr16(d + 20, (uint16_t)(first >> 16));
      wr16(d + 26, (uint16_t)first);
      wr32(d + 28, fin);
    }
    if (vwrite(v, clus_lba(v, e.pos_clus) + e.pos_off / 512u, 1,
                    v->cbuf + (e.pos_off & ~511u)) != 0) {
      v->cbuf_clus = 0;
      err = -3;
      goto fail;
    }
  }
fail:
  /* Um erro no meio deixa o que ja foi gravado (como um write() do Unix que
   * para no meio); a FAT suja vai ao disco para nao vazar clusters. */
  fat_flush(v);
  if (fat_changed) fsinfo_save(v, sbuf);
  v->h->free(sbuf);
  pos_clear(v);
  return err;
}

/* Marca como livres as entradas de e (LFN + 8.3). 0 ok; -5 erro de disco. */
static int ent_unlink(struct vol* v, const struct ent* e) {
  uint32_t clus = e->first_clus, off = e->first_off, i;
  for (i = 0; i < e->nslots && valid_clus(v, clus); i++) {
    if (load_clus(v, clus) != 0) return -5;
    v->cbuf[off] = 0xE5;
    if (vwrite(v, clus_lba(v, clus) + off / 512u, 1, v->cbuf + (off & ~511u)) != 0) {
      v->cbuf_clus = 0;
      return -5;
    }
    off += 32;
    if (off >= v->csize) {
      off = 0;
      clus = fat_next(v, clus);
    }
  }
  return 0;
}

static int f_remove(void* p, const char* path) {
  struct vol* v = (struct vol*)p;
  struct ent e;
  uint8_t* sbuf;
  int err;
  if (!v || !path || !path[0]) return -1;
  if (lookup(v, path, &e) != 0) return -1;
  if (e.attr & 0x10) return -3;
  if (e.attr & 0x01) return -4;
  sbuf = (uint8_t*)v->h->alloc(512);
  if (!sbuf) return -5;
  /* LFN + 8.3 marcados como livres; depois a cadeia */
  err = ent_unlink(v, &e);
  if (!err && valid_clus(v, e.clus)) chain_free(v, e.clus, sbuf);
  fsinfo_save(v, sbuf);
  v->h->free(sbuf);
  pos_clear(v);
  return err;
}

/* Acha leaf na pasta de path (*dir = cluster dela). 1 achou (e preenchido),
 * 0 nao existe, -1 a pasta nao existe, -2 nome invalido, -4 erro de disco.
 * par e de quem chama: leaf aponta para dentro dele. */
static int find_in_parent(struct vol* v, const char* path, char* par, const char** leaf,
                          uint32_t* dir, struct ent* e) {
  struct find_ctx fc;
  const char* parent;
  int r;
  if (split_path(path, par, &parent, leaf) != 0) return -2;
  if (lookup(v, parent, e) != 0 || !(e->attr & 0x10)) return -1;
  *dir = e->clus;
  fc.want = *leaf;
  r = dir_scan(v, *dir, find_cb, &fc, e);
  return r < 0 ? -4 : r;
}

/* Cluster do ".." da pasta que comeca em c (0 = a raiz). 0xFFFFFFFF: nao deu
 * para ler ou a pasta nao tem "..". */
static uint32_t dotdot_of(struct vol* v, uint32_t c) {
  const uint8_t* d;
  if (load_dir(v, c) != 0) return 0xFFFFFFFFu;
  d = v->cbuf + 32;
  if (d[0] != '.' || d[1] != '.' || !(d[11] & 0x10)) return 0xFFFFFFFFu;
  return (uint32_t)rd16(d + 20) << 16 | rd16(d + 26);
}

/* 1 se a pasta dir e a pasta c ou fica dentro dela (subindo pelos ".."). */
static int dir_inside(struct vol* v, uint32_t dir, uint32_t c) {
  uint32_t guard = 0;
  while (valid_clus(v, dir) && dir != v->root) {
    if (dir == c) return 1;
    if (++guard > 4096u) return 1;   /* laco nos "..": melhor recusar */
    dir = dotdot_of(v, dir);
    if (dir == 0xFFFFFFFFu) return 1;
  }
  return 0;
}

/* A pasta c mudou de pasta-mae: o ".." dela passa a apontar para parent
 * (0 na raiz, como o FAT pede). 0 ok; -1 erro de disco. */
static int dotdot_set(struct vol* v, uint32_t c, uint32_t parent) {
  uint8_t* d;
  if (parent == v->root) parent = 0;
  if (load_dir(v, c) != 0) return -1;
  d = v->cbuf + 32;
  if (d[0] != '.' || d[1] != '.') return 0;   /* sem "..": nada a acertar */
  wr16(d + 20, (uint16_t)(parent >> 16));
  wr16(d + 26, (uint16_t)parent);
  if (vwrite(v, clus_lba(v, c), 1, v->cbuf) != 0) {
    v->cbuf_clus = 0;
    return -1;
  }
  return 0;
}

/* Troca o nome e/ou a pasta sem copiar: uma entrada nova aponta para a mesma
 * cadeia e a antiga some. Pasta para outra pasta: o ".." dela passa a apontar
 * para a nova mae (o Claude Desktop move a pasta da sessao ao trocar de
 * projeto; com -7 ela ficava para tras). Pasta para dentro dela mesma: -2.
 * Codigos em fsdrv.h (os de drives_rename). */
static int f_rename(void* p, const char* from, const char* to) {
  struct vol* v = (struct vol*)p;
  struct ent src, dst;
  char par[PATH_MAX];
  const char* leaf;
  uint8_t tpl[32];
  uint8_t* sbuf;
  uint32_t sdir = 0, dir = 0;
  int r, exists, same, err = 0;
  if (!v || !from || !to) return -2;
  if (!fsum_ok(v)) fsum_build(v);   /* antes de guardar estado: ele cede a CPU */
  r = find_in_parent(v, from, par, &leaf, &sdir, &src);
  if (r <= 0) return r == 0 ? -1 : r;
  r = find_in_parent(v, to, par, &leaf, &dir, &dst);
  if (r < 0) return r;
  if ((src.attr & 0x10) && dir != sdir && dir_inside(v, dir, src.clus)) return -2;
  exists = r == 1;
  same = exists && dst.pos_clus == src.pos_clus && dst.pos_off == src.pos_off;  /* so muda a caixa */
  if (exists && !same) {
    if ((dst.attr & 0x10) || (src.attr & 0x10)) return -3;
    if (dst.attr & 0x01) return -4;
  }
  /* o 8.3 da origem vira o molde: atributo, datas, cluster e tamanho */
  if (load_clus(v, src.pos_clus) != 0) return -4;
  mcopy(tpl, v->cbuf + src.pos_off, 32);
  sbuf = (uint8_t*)v->h->alloc(512);
  if (!sbuf) return -4;
  pos_clear(v);
  /* O nome que sai da pasta de destino sai antes, para o novo poder usar o
   * mesmo 8.3: o arquivo substituido, ou a propria origem se so muda a caixa. */
  if (exists && ent_unlink(v, same ? &src : &dst) != 0) {
    err = -4;
    goto out;
  }
  r = dir_add(v, dir, leaf, tpl, sbuf);
  if (r == 0 && !same && ent_unlink(v, &src) != 0) r = -3;
  if (r == 0 && (src.attr & 0x10) && dir != sdir && valid_clus(v, src.clus) && dotdot_set(v, src.clus, dir) != 0)
    r = -3;
  if (r != 0) err = r == -3 ? -4 : -2;
  /* o substituido ja saiu da pasta: a cadeia dele volta para o disco */
  if (exists && !same && valid_clus(v, dst.clus) && dst.clus != src.clus)
    chain_free(v, dst.clus, sbuf);
out:
  fsinfo_save(v, sbuf);
  v->h->free(sbuf);
  pos_clear(v);
  return err;
}

/* Remove uma pasta vazia. 0 ok; -1 nao existe (ou e a raiz); -2 nao esta
 * vazia; -3 e arquivo; -4 somente leitura ou erro de disco. Os codigos sao os
 * de fat_rmdir. Sem isto as travas do Claude Code (pasta "x.lock": mkdir para
 * pegar, rmdir para soltar) ficavam para sempre no D: do notebook e o segundo
 * claude.exe tentava sem parar. */
static int any_cb(void* ctx, const struct ent* e) {
  (void)ctx;
  (void)e;
  return 1;
}

static int f_rmdir(void* p, const char* path) {
  struct vol* v = (struct vol*)p;
  struct ent e, tmp;
  uint8_t* sbuf;
  int r, err;
  if (!v || !path || !path[0]) return -1;
  if (lookup(v, path, &e) != 0) return -1;
  if (!e.lname[0] && !e.sname[0]) return -1;   /* a raiz */
  if (!(e.attr & 0x10)) return -3;
  if (e.attr & 0x01) return -4;
  if (!valid_clus(v, e.clus) || e.clus == v->root) return -1;
  r = dir_scan(v, e.clus, any_cb, 0, &tmp);
  if (r < 0) return -4;
  if (r) return -2;
  sbuf = (uint8_t*)v->h->alloc(512);
  if (!sbuf) return -4;
  err = ent_unlink(v, &e);
  if (!err) chain_free(v, e.clus, sbuf);
  fsinfo_save(v, sbuf);
  v->h->free(sbuf);
  pos_clear(v);
  return err ? -4 : 0;
}

static const struct fsdrv_ops ops = {
  FSDRV_ABI_ENTRY, FAT32_NAME, f_probe, f_mount, f_umount, f_stat, f_read, f_items, f_long_name,
  f_space, f_mkdir, f_write, f_remove, f_rename, f_rmdir, f_entry, FSDRV_EXT_ITEMSLONG, f_write_at,
  f_items_long,
};

const struct fsdrv_ops* fs_driver(void) { return &ops; }
