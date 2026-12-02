/* RECVIDEO.C - o arquivo AVI do RECVID: video MJPEG e som PCM.
 *
 * Formato (AVI 1.0, o mais simples que todo player le):
 *
 *   RIFF 'AVI '
 *     LIST 'hdrl'
 *       avih                      cabecalho geral
 *       LIST 'strl'  strh strf    video: MJPG, w x h, qps
 *       LIST 'strl'  strh strf    som: PCM 16 bits (so com microfone)
 *     JUNK                        completa o cabecalho ate 500 bytes
 *     LIST 'movi'                 comeca no byte 500; dados a partir do 512
 *       00dc ...                  um JPEG por quadro
 *       01wb ...                  pedacos de som, na ordem em que chegam
 *     idx1                        indice: um registro de 16 bytes por pedaco
 *
 * O cabecalho tem tamanho fixo (512 bytes): no fim da gravacao ele e
 * regravado no lugar com os totais (quadros, amostras, tamanhos).
 *
 * Gravacao no disco: o fopen da libc do SODOS guarda o arquivo inteiro na
 * memoria ate o fclose, o que nao serve para video. Aqui o arquivo e criado
 * com k_fsave e cresce com k_fwrite_at (procurado com k_dl_sym; sem ele, ou
 * numa unidade que nao grava no meio, o RECVID avisa e nao grava). Os dados
 * passam por um buffer de 1 MB para o disco ser chamado pouco.
 *
 * Limite: 1,9 GB por arquivo (os campos do AVI 1.0 sao de 32 bits). */
#include <stdlib.h>
#include <string.h>
#include <so.h>
#include "RECVID.H"

#define CAB_TAM   512          /* cabecalho fixo */
#define MOVI_POS  500          /* LIST 'movi' */
#define BUF_TAM   (1024 * 1024)
#define ARQ_MAX   1900000000u

static int (*k_fwrite_at)(const char*, unsigned, const char*, int, unsigned);

static char caminho[260];
static int v_w, v_h, v_qps, a_rate, a_canais;
static unsigned quadros;       /* quadros no arquivo (com os repetidos) */
static unsigned som_bytes;     /* bytes de PCM no arquivo */
static unsigned maior;         /* maior pedaco (dwSuggestedBufferSize) */
static unsigned arq_tam;       /* bytes ja no disco */
static unsigned char* buf;     /* o que ainda nao foi para o disco */
static int buf_n;
static unsigned char* idx;     /* registros do idx1 */
static unsigned idx_n, idx_cap;
static unsigned char* ultimo;  /* o ultimo JPEG, para avi_repete */
static int ultimo_n, ultimo_cap;
static const char* erro = "";

const char* avi_erro(void) { return erro; }
unsigned avi_bytes(void) { return arq_tam + (unsigned)buf_n; }

/* ---------- bytes little endian ---------- */

static void p32(unsigned char* p, unsigned v) {
  p[0] = (unsigned char)v;
  p[1] = (unsigned char)(v >> 8);
  p[2] = (unsigned char)(v >> 16);
  p[3] = (unsigned char)(v >> 24);
}

static void p16(unsigned char* p, unsigned v) {
  p[0] = (unsigned char)v;
  p[1] = (unsigned char)(v >> 8);
}

static void pcc(unsigned char* p, const char* cc) { memcpy(p, cc, 4); }

/* ---------- disco ---------- */

static int descarrega(void) {
  if (!buf_n) return 0;
  if (k_fwrite_at(caminho, arq_tam, (const char*)buf, buf_n, ~0u) != 0) {
    erro = "erro ao gravar no disco (disco cheio?)";
    return -1;
  }
  arq_tam += (unsigned)buf_n;
  buf_n = 0;
  return 0;
}

static int escreve(const unsigned char* p, int n) {
  while (n > 0) {
    int c = BUF_TAM - buf_n;
    if (c > n) c = n;
    memcpy(buf + buf_n, p, (size_t)c);
    buf_n += c;
    p += c;
    n -= c;
    if (buf_n == BUF_TAM && descarrega()) return -1;
  }
  return 0;
}

/* ---------- cabecalho ---------- */

/* Monta os 512 bytes do cabecalho com os totais de agora. */
static void monta_cabecalho(unsigned char* c, unsigned riff_tam, unsigned movi_tam) {
  unsigned char* p;
  int com_som = a_rate > 0;
  int ba = a_canais * 2;                       /* bytes por amostra (16 bits) */
  int strl_v = 4 + 64 + 48;                    /* strh + strf(40) */
  int strl_a = 4 + 64 + 26;                    /* strh + strf(18) */
  int hdrl = 4 + 64 + 8 + strl_v + (com_som ? 8 + strl_a : 0);
  int fim_hdrl = 12 + 8 + hdrl;

  memset(c, 0, CAB_TAM);
  pcc(c, "RIFF");
  p32(c + 4, riff_tam);
  pcc(c + 8, "AVI ");
  pcc(c + 12, "LIST");
  p32(c + 16, (unsigned)hdrl);
  pcc(c + 20, "hdrl");

  p = c + 24;                                  /* avih */
  pcc(p, "avih");
  p32(p + 4, 56);
  p32(p + 8, 1000000u / (unsigned)v_qps);      /* us por quadro */
  p32(p + 12, (unsigned)(v_w * v_h * 3 / 10 * v_qps + a_rate * ba));
  p32(p + 16, 0);
  p32(p + 20, 0x10 | 0x100);                   /* HASINDEX | ISINTERLEAVED */
  p32(p + 24, quadros);
  p32(p + 28, 0);
  p32(p + 32, com_som ? 2 : 1);
  p32(p + 36, maior);
  p32(p + 40, (unsigned)v_w);
  p32(p + 44, (unsigned)v_h);
  p += 64;

  pcc(p, "LIST");                              /* video */
  p32(p + 4, (unsigned)strl_v);
  pcc(p + 8, "strl");
  p += 12;
  pcc(p, "strh");
  p32(p + 4, 56);
  pcc(p + 8, "vids");
  pcc(p + 12, "MJPG");
  p32(p + 28, 1);                              /* scale */
  p32(p + 32, (unsigned)v_qps);                /* rate: qps = rate / scale */
  p32(p + 40, quadros);                        /* length */
  p32(p + 44, maior);
  p32(p + 48, 0xFFFFFFFFu);                    /* quality: padrao */
  p16(p + 56, 0);                              /* rcFrame: 0, 0, w, h */
  p16(p + 58, 0);
  p16(p + 60, (unsigned)v_w);
  p16(p + 62, (unsigned)v_h);
  p += 64;
  pcc(p, "strf");                              /* BITMAPINFOHEADER */
  p32(p + 4, 40);
  p32(p + 8, 40);
  p32(p + 12, (unsigned)v_w);
  p32(p + 16, (unsigned)v_h);
  p16(p + 20, 1);
  p16(p + 22, 24);
  pcc(p + 24, "MJPG");
  p32(p + 28, (unsigned)(v_w * v_h * 3));
  p += 48;

  if (com_som) {
    pcc(p, "LIST");
    p32(p + 4, (unsigned)strl_a);
    pcc(p + 8, "strl");
    p += 12;
    pcc(p, "strh");
    p32(p + 4, 56);
    pcc(p + 8, "auds");
    p32(p + 28, (unsigned)ba);                 /* scale */
    p32(p + 32, (unsigned)(a_rate * ba));      /* rate: amostras/s = rate / scale */
    p32(p + 40, som_bytes / (unsigned)ba);     /* length em amostras */
    p32(p + 44, (unsigned)(a_rate * ba));
    p32(p + 48, 0xFFFFFFFFu);
    p32(p + 52, (unsigned)ba);                 /* sampleSize */
    p += 64;
    pcc(p, "strf");                            /* WAVEFORMATEX */
    p32(p + 4, 18);
    p16(p + 8, 1);                             /* PCM */
    p16(p + 10, (unsigned)a_canais);
    p32(p + 12, (unsigned)a_rate);
    p32(p + 16, (unsigned)(a_rate * ba));
    p16(p + 20, (unsigned)ba);
    p16(p + 22, 16);
    p16(p + 24, 0);
    p += 26;
  }
  (void)p;

  /* JUNK do fim do hdrl ate o LIST 'movi' */
  pcc(c + fim_hdrl, "JUNK");
  p32(c + fim_hdrl + 4, (unsigned)(MOVI_POS - fim_hdrl - 8));
  pcc(c + MOVI_POS, "LIST");
  p32(c + MOVI_POS + 4, movi_tam);
  pcc(c + MOVI_POS + 8, "movi");
}

/* ---------- pedacos ---------- */

static int indice(const char* cc, unsigned flags, unsigned pos, unsigned n) {
  if (idx_n + 16 > idx_cap) {
    unsigned novo = idx_cap ? idx_cap * 2 : 64 * 1024;
    unsigned char* p = (unsigned char*)realloc(idx, novo);
    if (!p) {
      erro = "sem memoria para o indice";
      return -1;
    }
    idx = p;
    idx_cap = novo;
  }
  pcc(idx + idx_n, cc);
  p32(idx + idx_n + 4, flags);
  p32(idx + idx_n + 8, pos - (MOVI_POS + 8));  /* a partir do 'movi' */
  p32(idx + idx_n + 12, n);
  idx_n += 16;
  return 0;
}

static int pedaco(const char* cc, unsigned flags, const unsigned char* d, int n) {
  unsigned char h[8];
  unsigned pos = avi_bytes();
  if (pos + (unsigned)n + 8 + idx_n + 64 > ARQ_MAX) {
    erro = "o arquivo chegou a 1,9 GB (limite do AVI)";
    return -2;
  }
  pcc(h, cc);
  p32(h + 4, (unsigned)n);
  if (escreve(h, 8) || escreve(d, n)) return -1;
  if (n & 1) {
    h[0] = 0;
    if (escreve(h, 1)) return -1;
  }
  if ((unsigned)n > maior) maior = (unsigned)n;
  return indice(cc, flags, pos, (unsigned)n);
}

/* ---------- interface ---------- */

int avi_abre(const char* path, int w, int h, int qps, int rate, int canais) {
  unsigned char cab[CAB_TAM];
  k_fwrite_at = (int (*)(const char*, unsigned, const char*, int, unsigned))k_dl_sym(0, "k_fwrite_at", 0);
  if (!k_fwrite_at) {
    erro = "o kernel nao tem k_fwrite_at (gravar arquivo em partes)";
    return -1;
  }
  if (strlen(path) >= sizeof(caminho)) {
    erro = "caminho longo demais";
    return -1;
  }
  strcpy(caminho, path);
  v_w = w;
  v_h = h;
  v_qps = qps;
  a_rate = rate;
  a_canais = canais < 1 ? 1 : canais;
  quadros = som_bytes = maior = 0;
  arq_tam = 0;
  buf_n = 0;
  idx_n = 0;
  ultimo_n = 0;
  if (!buf) buf = (unsigned char*)malloc(BUF_TAM);
  if (!buf) {
    erro = "sem memoria";
    return -1;
  }
  monta_cabecalho(cab, 0, 4);
  if (k_fsave(caminho, (const char*)cab, CAB_TAM) < 0) {
    erro = "nao consegui criar o arquivo";
    return -1;
  }
  /* a unidade grava no meio do arquivo? (Z: em RAM e unidades antigas nao) */
  if (k_fwrite_at(caminho, CAB_TAM, "", 0, ~0u) != 0) {
    erro = "esta unidade nao grava arquivos em partes: use outra (D:)";
    k_fdelete(caminho);
    return -1;
  }
  arq_tam = CAB_TAM;
  return 0;
}

int avi_quadro(const unsigned char* jpg, int n) {
  int r;
  if (n > ultimo_cap) {
    unsigned char* p = (unsigned char*)realloc(ultimo, (size_t)n);
    if (!p) {
      erro = "sem memoria";
      return -1;
    }
    ultimo = p;
    ultimo_cap = n;
  }
  memcpy(ultimo, jpg, (size_t)n);
  ultimo_n = n;
  r = pedaco("00dc", 0x10, jpg, n);   /* 0x10 = AVIIF_KEYFRAME: todo JPEG e */
  if (!r) quadros++;
  return r;
}

int avi_repete(void) {
  int r;
  if (!ultimo_n) return 0;
  r = pedaco("00dc", 0x10, ultimo, ultimo_n);
  if (!r) quadros++;
  return r;
}

int avi_som(const unsigned char* pcm, int n) {
  int r;
  if (a_rate <= 0 || n <= 0) return 0;
  r = pedaco("01wb", 0x10, pcm, n);
  if (!r) som_bytes += (unsigned)n;
  return r;
}

int avi_fecha(void) {
  unsigned char cab[CAB_TAM], h[8];
  unsigned movi_fim;
  int r = 0;
  if (!buf) return -1;
  movi_fim = avi_bytes();
  pcc(h, "idx1");
  p32(h + 4, idx_n);
  if (escreve(h, 8) || escreve(idx, (int)idx_n) || descarrega()) r = -1;
  monta_cabecalho(cab, arq_tam - 8, movi_fim - (MOVI_POS + 8));
  if (k_fwrite_at(caminho, 0, (const char*)cab, CAB_TAM, ~0u) != 0) {
    erro = "erro ao gravar o cabecalho";
    r = -1;
  }
  free(buf);
  buf = 0;
  if (idx) free(idx);
  idx = 0;
  idx_cap = idx_n = 0;
  if (ultimo) free(ultimo);
  ultimo = 0;
  ultimo_cap = ultimo_n = 0;
  return r;
}
