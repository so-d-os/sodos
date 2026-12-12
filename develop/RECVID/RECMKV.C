/* RECMKV.C - o arquivo MKV (Matroska) do RECVID: video VP9 e som Opus.
 *
 * So entra no RECVID.EXE de 64 bits (BUILD64.SH, -DRECVID_MKV). Os quadros
 * ja chegam comprimidos (RECVP9.C); aqui e so o arquivo:
 *
 *   EBML                cabecalho ("matroska", ou "webm" se o nome e .WEBM)
 *   Segment             tamanho desconhecido ate o fim da gravacao
 *     SeekHead          onde estao Info, Tracks e Cues (posto no fim)
 *     Info, Tracks      duracao (posta no fim) e as trilhas
 *     Cluster ...       ate 2 s de video e som cada um
 *     Cues              indice dos quadros-chave, para o seek
 *
 * Cada Cluster e montado na memoria e vai inteiro para o disco. Se a
 * gravacao for interrompida (queda de luz, disco cheio), o que ja foi
 * gravado toca: falta so o indice. O AVI sem o idx1 nao da isso.
 *
 * O MKV nao tem limite de tamanho. O do SODOS (k_fsize e int: 2 GB) e
 * resolvido no GRAVA.C, que continua num NOME_2.MKV. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <so.h>
#include "RECVID.H"

#define CLUSTER_MS  2000
#define CLUSTER_MAX (4 * 1024 * 1024)
#define SEEK_TAM    120          /* espaco do SeekHead no comeco */

typedef struct {
  unsigned char* p;
  int n, cap, falta;             /* falta = 1: acabou a memoria */
} saida_t;

static int (*k_fw_at)(const char*, unsigned, const char*, int, unsigned);

static char caminho[260];
static saida_t cl;               /* o Cluster em montagem */
static int cl_aberto, cl_ini;    /* cl_ini: onde comecam os dados dele em cl */
static unsigned cl_ms;
static saida_t cues;
static unsigned arq_tam;         /* bytes ja no disco */
static unsigned seg_pos;         /* o primeiro byte dentro do Segment */
static unsigned pos_info, pos_tracks, pos_dur;
static const char* erro = "";

const char* mkv_erro(void) { return erro; }
unsigned mkv_bytes(void) { return arq_tam + (unsigned)cl.n; }

/* ---------- EBML ---------- */

static void poe(saida_t* s, const void* d, int n) {
  if (s->falta) return;
  if (s->n + n > s->cap) {
    int cap = s->cap ? s->cap : 65536;
    unsigned char* p;
    while (cap < s->n + n) cap *= 2;
    p = (unsigned char*)realloc(s->p, (size_t)cap);
    if (!p) {
      s->falta = 1;
      return;
    }
    s->p = p;
    s->cap = cap;
  }
  memcpy(s->p + s->n, d, (size_t)n);
  s->n += n;
}

static void poe_be(saida_t* s, u64 v, int n) {
  unsigned char b[8];
  int i;
  for (i = 0; i < n; i++) b[i] = (unsigned char)(v >> (8 * (n - 1 - i)));
  poe(s, b, n);
}

static void poe_id(saida_t* s, unsigned id) {
  poe_be(s, id, id > 0xFFFFFF ? 4 : id > 0xFFFF ? 3 : id > 0xFF ? 2 : 1);
}

/* Os tamanhos saem sempre em 4 bytes (ate 256 MB): da para preencher depois. */
static void poe_tam(saida_t* s, unsigned n) { poe_be(s, 0x10000000u | n, 4); }

static int abre(saida_t* s, unsigned id) {
  poe_id(s, id);
  poe_tam(s, 0);
  return s->n;
}

static void fecha(saida_t* s, int ini) {
  unsigned n = 0x10000000u | (unsigned)(s->n - ini);
  int i;
  if (s->falta) return;
  for (i = 0; i < 4; i++) s->p[ini - 4 + i] = (unsigned char)(n >> (8 * (3 - i)));
}

static void el_u(saida_t* s, unsigned id, u64 v) {
  poe_id(s, id);
  poe_tam(s, 8);
  poe_be(s, v, 8);
}

static void el_b(saida_t* s, unsigned id, const void* d, int n) {
  poe_id(s, id);
  poe_tam(s, (unsigned)n);
  poe(s, d, n);
}

static void el_s(saida_t* s, unsigned id, const char* t) { el_b(s, id, t, (int)strlen(t)); }

static u64 real_bits(double d) {
  u64 v;
  memcpy(&v, &d, 8);
  return v;
}

static void el_f(saida_t* s, unsigned id, double d) { el_u(s, id, real_bits(d)); }

/* ---------- disco ---------- */

static int grava(unsigned pos, const saida_t* s) {
  if (s->falta) {
    erro = "sem memoria";
    return -1;
  }
  if (k_fw_at(caminho, pos, (const char*)s->p, s->n, ~0u) != 0) {
    erro = "erro ao gravar no disco (disco cheio?)";
    return -1;
  }
  return 0;
}

static int acrescenta(saida_t* s) {
  if (!s->n) return 0;
  if (grava(arq_tam, s)) return -1;
  arq_tam += (unsigned)s->n;
  s->n = 0;
  return 0;
}

static int fecha_cluster(void) {
  if (!cl_aberto) return 0;
  fecha(&cl, cl_ini);
  cl_aberto = 0;
  return acrescenta(&cl);
}

/* ---------- interface ---------- */

int mkv_abre(const char* path, int w, int h, int rate, int canais, const unsigned char* opus, int nopus,
             int preskip) {
  saida_t s;
  int m, m2, t, i, webm, n = (int)strlen(path);
  const char* nome = "RECVID (SODOS)";
  k_fw_at = (int (*)(const char*, unsigned, const char*, int, unsigned))k_dl_sym(0, "k_fwrite_at", 0);
  if (!k_fw_at) {
    erro = "o kernel nao tem k_fwrite_at (gravar arquivo em partes)";
    return -1;
  }
  if (n >= (int)sizeof(caminho)) {
    erro = "caminho longo demais";
    return -1;
  }
  strcpy(caminho, path);
  webm = n > 5 && (path[n - 1] | 32) == 'm' && (path[n - 4] | 32) == 'w';
  memset(&s, 0, sizeof(s));
  cl.n = cues.n = 0;
  cl.falta = cues.falta = 0;
  cl_aberto = 0;

  m = abre(&s, 0x1A45DFA3);                    /* EBML */
  el_u(&s, 0x4286, 1);
  el_u(&s, 0x42F7, 1);
  el_u(&s, 0x42F2, 4);
  el_u(&s, 0x42F3, 8);
  el_s(&s, 0x4282, webm ? "webm" : "matroska");
  el_u(&s, 0x4287, 4);
  el_u(&s, 0x4285, 2);
  fecha(&s, m);

  poe_id(&s, 0x18538067);                      /* Segment, tamanho desconhecido */
  poe_be(&s, 0x01FFFFFFFFFFFFFFull, 8);
  seg_pos = (unsigned)s.n;
  m = abre(&s, 0xEC);                          /* Void: lugar do SeekHead */
  for (i = 0; i < SEEK_TAM - 5; i++) poe(&s, "", 1);
  fecha(&s, m);

  pos_info = (unsigned)s.n - seg_pos;
  m = abre(&s, 0x1549A966);                    /* Info */
  el_u(&s, 0x2AD7B1, 1000000);                 /* tempos em ms */
  el_f(&s, 0x4489, 0);                         /* Duration: posta no fim */
  pos_dur = (unsigned)s.n - 8;
  el_s(&s, 0x4D80, nome);
  el_s(&s, 0x5741, nome);
  fecha(&s, m);

  pos_tracks = (unsigned)s.n - seg_pos;
  m = abre(&s, 0x1654AE6B);                    /* Tracks */
  t = abre(&s, 0xAE);                          /* 1: video */
  el_u(&s, 0xD7, 1);
  el_u(&s, 0x73C5, 1);
  el_u(&s, 0x83, 1);
  el_u(&s, 0x9C, 0);
  el_s(&s, 0x86, "V_VP9");
  m2 = abre(&s, 0xE0);
  el_u(&s, 0xB0, (u64)w);
  el_u(&s, 0xBA, (u64)h);
  i = abre(&s, 0x55B0);                        /* BT.601, faixa 16-235 */
  el_u(&s, 0x55B1, 6);
  el_u(&s, 0x55B9, 1);
  el_u(&s, 0x55BA, 6);
  el_u(&s, 0x55BB, 6);
  fecha(&s, i);
  fecha(&s, m2);
  fecha(&s, t);
  if (rate > 0) {
    t = abre(&s, 0xAE);                        /* 2: som */
    el_u(&s, 0xD7, 2);
    el_u(&s, 0x73C5, 2);
    el_u(&s, 0x83, 2);
    el_u(&s, 0x9C, 0);
    el_s(&s, 0x86, "A_OPUS");
    el_b(&s, 0x63A2, opus, nopus);
    el_u(&s, 0x56AA, (u64)preskip * 1000000000ull / 48000);
    el_u(&s, 0x56BB, 80000000);
    m2 = abre(&s, 0xE1);
    el_f(&s, 0xB5, 48000.0);
    el_u(&s, 0x9F, (u64)canais);
    fecha(&s, m2);
    fecha(&s, t);
  }
  fecha(&s, m);

  arq_tam = (unsigned)s.n;
  if (s.falta) {
    erro = "sem memoria";
    i = -1;
  } else if (k_fsave(caminho, (const char*)s.p, s.n) < 0) {
    erro = "nao consegui criar o arquivo";
    i = -1;
  } else if (k_fw_at(caminho, arq_tam, "", 0, ~0u) != 0) {
    erro = "esta unidade nao grava arquivos em partes: use outra (D:)";
    k_fdelete(caminho);
    i = -1;
  } else {
    i = 0;
  }
  free(s.p);
  return i;
}

/* Um pedaco comprimido: trilha 1 = video, 2 = som; ms a partir do comeco. */
int mkv_bloco(int trilha, unsigned ms, int chave, const unsigned char* d, int n) {
  unsigned char c[4];
  int rel;
  if (cl_aberto && ((trilha == 1 && chave) || (int)(ms - cl_ms) > CLUSTER_MS || cl.n > CLUSTER_MAX) &&
      fecha_cluster())
    return -1;
  if (!cl_aberto) {
    cl_ini = abre(&cl, 0x1F43B675);            /* Cluster */
    cl_aberto = 1;
    cl_ms = ms;
    el_u(&cl, 0xE7, ms);
  }
  if (trilha == 1 && chave) {                  /* Cues: so os quadros-chave */
    int a = abre(&cues, 0xBB), b;
    el_u(&cues, 0xB3, ms);
    b = abre(&cues, 0xB7);
    el_u(&cues, 0xF7, 1);
    el_u(&cues, 0xF1, arq_tam - seg_pos);      /* o Cluster vai para o fim do arquivo */
    fecha(&cues, b);
    fecha(&cues, a);
  }
  rel = (int)(ms - cl_ms);                     /* o som pode vir um pouco antes */
  if (rel < -32000) rel = -32000;
  c[0] = (unsigned char)(0x80 | trilha);
  c[1] = (unsigned char)((unsigned)rel >> 8);
  c[2] = (unsigned char)rel;
  c[3] = chave ? 0x80 : 0;
  poe_id(&cl, 0xA3);                           /* SimpleBlock */
  poe_tam(&cl, (unsigned)n + 4);
  poe(&cl, c, 4);
  poe(&cl, d, n);
  if (cl.falta) {
    erro = "sem memoria";
    return -1;
  }
  return 0;
}

static void seek(saida_t* s, unsigned id, unsigned pos) {
  int a = abre(s, 0x4DBB);
  poe_id(s, 0x53AB);
  poe_tam(s, 4);
  poe_be(s, id, 4);
  el_u(s, 0x53AC, pos);
  fecha(s, a);
}

/* Indice, duracao e tamanhos. */
int mkv_fecha(unsigned dur_ms) {
  saida_t s;
  unsigned pos_cues = 0;
  int r = 0, m;
  memset(&s, 0, sizeof(s));
  if (fecha_cluster()) r = -1;
  if (!r && cues.n && !cues.falta) {
    pos_cues = arq_tam - seg_pos;
    poe_id(&s, 0x1C53BB6B);
    poe_tam(&s, (unsigned)cues.n);
    poe(&s, cues.p, cues.n);
    if (acrescenta(&s)) {
      r = -1;
      pos_cues = 0;
    }
  }
  s.n = 0;                                     /* tamanho do Segment */
  poe_be(&s, ((u64)1 << 56) | (arq_tam - seg_pos), 8);
  if (grava(seg_pos - 8, &s)) r = -1;
  s.n = 0;
  poe_be(&s, real_bits((double)dur_ms), 8);    /* duracao */
  if (grava(pos_dur, &s)) r = -1;
  s.n = 0;
  m = abre(&s, 0x114D9B74);                    /* SeekHead + o resto em Void */
  seek(&s, 0x1549A966, pos_info);
  seek(&s, 0x1654AE6B, pos_tracks);
  if (pos_cues) seek(&s, 0x1C53BB6B, pos_cues);
  fecha(&s, m);
  if (s.n + 5 <= SEEK_TAM) {
    m = abre(&s, 0xEC);
    while (s.n < SEEK_TAM && !s.falta) poe(&s, "", 1);
    fecha(&s, m);
    if (grava(seg_pos, &s)) r = -1;
  }
  free(s.p);
  free(cl.p);
  free(cues.p);
  memset(&cl, 0, sizeof(cl));
  memset(&cues, 0, sizeof(cues));
  return r;
}
