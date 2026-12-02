/* JPEG.C - codificador JPEG baseline para os quadros do RECVID.
 *
 * Entrada: quadro YCbCr 4:2:0 (quadro_t). Saida: um JPEG completo (SOI ...
 * EOI) com as tabelas de quantizacao do anexo K escaladas pela qualidade (a
 * mesma formula do libjpeg) e as tabelas de Huffman padrao. Cada quadro do
 * AVI MJPEG e um JPEG desses.
 *
 * A DCT e a direta separavel (duas passadas de 8x8 multiplicacoes com uma
 * tabela inteira de cossenos, 2^12): mais lenta que a AAN, mas simples de
 * conferir. So inteiros, nada de ponto flutuante.
 *
 * MCU de 16x16: 4 blocos de Y, 1 de Cb e 1 de Cr. As bordas que nao fecham
 * 16 pixels repetem o ultimo pixel. */
#include <stdlib.h>
#include <string.h>
#include "RECVID.H"

/* ---------- quadro ---------- */

int quadro_aloca(quadro_t* q, int w, int h) {
  memset(q, 0, sizeof(*q));
  w &= ~1;
  h &= ~1;
  if (w < 16 || h < 16) return -1;
  q->w = w;
  q->h = h;
  q->y = (unsigned char*)malloc((size_t)w * h);
  q->cb = (unsigned char*)malloc((size_t)(w / 2) * (h / 2));
  q->cr = (unsigned char*)malloc((size_t)(w / 2) * (h / 2));
  if (!q->y || !q->cb || !q->cr) {
    quadro_libera(q);
    return -1;
  }
  return 0;
}

void quadro_libera(quadro_t* q) {
  if (q->y) free(q->y);
  if (q->cb) free(q->cb);
  if (q->cr) free(q->cr);
  memset(q, 0, sizeof(*q));
}

/* ---------- tabelas ---------- */

/* posicao no bloco (linha * 8 + coluna) de cada indice da ordem zigue-zague */
static const unsigned char zz[64] = {
  0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
  12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
  35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
  58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
};

/* quantizacao do anexo K, ordem natural */
static const unsigned char q_lum[64] = {
  16, 11, 10, 16, 24,  40,  51,  61,  12, 12, 14, 19, 26,  58,  60,  55,
  14, 13, 16, 24, 40,  57,  69,  56,  14, 17, 22, 29, 51,  87,  80,  62,
  18, 22, 37, 56, 68,  109, 103, 77,  24, 35, 55, 64, 81,  104, 113, 92,
  49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99
};
static const unsigned char q_crom[64] = {
  17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99,
  24, 26, 56, 99, 99, 99, 99, 99, 47, 66, 99, 99, 99, 99, 99, 99,
  99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
  99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99
};

/* Huffman padrao (anexo K; as mesmas do src13/shell/cmd_usb.c) */
static const unsigned char bits_dc_l[16] = { 0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0 };
static const unsigned char bits_dc_c[16] = { 0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0 };
static const unsigned char bits_ac_l[16] = { 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d };
static const unsigned char bits_ac_c[16] = { 0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77 };
static const unsigned char val_dc[12] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
static const unsigned char val_ac_l[162] = {
  0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07,
  0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0,
  0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28,
  0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49,
  0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
  0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
  0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7,
  0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5,
  0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2,
  0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8,
  0xf9, 0xfa
};
static const unsigned char val_ac_c[162] = {
  0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71,
  0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0,
  0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26,
  0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48,
  0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68,
  0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87,
  0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5,
  0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3,
  0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda,
  0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8,
  0xf9, 0xfa
};

/* Escala da DCT AAN: 2^14 * s[linha] * s[coluna], s[0] = 1,
 * s[k] = cos(k pi/16) * raiz(2). A DCT rapida devolve cada coeficiente
 * multiplicado por isso (e por 8); a divisao da quantizacao desfaz. */
static const unsigned short aan[64] = {
  16384, 22725, 21407, 19266, 16384, 12873,  8867,  4520,
  22725, 31521, 29692, 26722, 22725, 17855, 12299,  6270,
  21407, 29692, 27969, 25172, 21407, 16819, 11585,  5906,
  19266, 26722, 25172, 22654, 19266, 15137, 10426,  5315,
  16384, 22725, 21407, 19266, 16384, 12873,  8867,  4520,
  12873, 17855, 16819, 15137, 12873, 10114,  6967,  3552,
   8867, 12299, 11585, 10426,  8867,  6967,  4799,  2446,
   4520,  6270,  5906,  5315,  4520,  3552,  2446,  1247
};

/* codigos de Huffman montados das tabelas acima (indice = simbolo) */
typedef struct {
  unsigned short cod[256];
  unsigned char tam[256];
} huff_t;

static huff_t h_dc_l, h_dc_c, h_ac_l, h_ac_c;
static int tabelas_prontas;
static int qual_atual = -1;
static int qt_l[64], qt_c[64];   /* tabelas do DQT, ordem natural */
static int dv_l[64], dv_c[64];   /* divisores da DCT rapida (qt * aan / 2^11) */

static void huff_monta(huff_t* h, const unsigned char* bits, const unsigned char* val) {
  int i, j, k = 0, code = 0;
  memset(h, 0, sizeof(*h));
  for (i = 0; i < 16; i++) {
    for (j = 0; j < bits[i]; j++) {
      h->cod[val[k]] = (unsigned short)code;
      h->tam[val[k]] = (unsigned char)(i + 1);
      k++;
      code++;
    }
    code <<= 1;
  }
}

static void quant_monta(int qual) {
  int i, s, v;
  if (qual < 1) qual = 1;
  if (qual > 100) qual = 100;
  if (qual == qual_atual) return;
  s = qual < 50 ? 5000 / qual : 200 - qual * 2;
  for (i = 0; i < 64; i++) {
    v = (q_lum[i] * s + 50) / 100;
    qt_l[i] = v < 1 ? 1 : v > 255 ? 255 : v;
    v = (q_crom[i] * s + 50) / 100;
    qt_c[i] = v < 1 ? 1 : v > 255 ? 255 : v;
    dv_l[i] = (qt_l[i] * (int)aan[i] + 1024) >> 11;
    dv_c[i] = (qt_c[i] * (int)aan[i] + 1024) >> 11;
    if (dv_l[i] < 1) dv_l[i] = 1;
    if (dv_c[i] < 1) dv_c[i] = 1;
  }
  qual_atual = qual;
}

/* ---------- saida em bits ---------- */

typedef struct {
  unsigned char* p;
  int n, max, cheio;
  unsigned acc;
  int nbits;
} bits_t;

static void sai_byte(bits_t* b, int c) {
  if (b->n < b->max) b->p[b->n++] = (unsigned char)c;
  else b->cheio = 1;
}

static void sai_bits(bits_t* b, unsigned code, int tam) {
  b->acc = (b->acc << tam) | (code & ((1u << tam) - 1));
  b->nbits += tam;
  while (b->nbits >= 8) {
    int c = (int)((b->acc >> (b->nbits - 8)) & 0xFF);
    sai_byte(b, c);
    if (c == 0xFF) sai_byte(b, 0);   /* byte stuffing */
    b->nbits -= 8;
  }
  b->acc &= (1u << b->nbits) - 1;
}

static void sai_fim_bits(bits_t* b) {
  if (b->nbits > 0) sai_bits(b, 0x7F, 8 - b->nbits);   /* completa com 1s */
}

static void sai16(bits_t* b, int v) {
  sai_byte(b, (v >> 8) & 0xFF);
  sai_byte(b, v & 0xFF);
}

/* ---------- DCT, quantizacao e Huffman de um bloco ---------- */

/* desloca n bits para a direita arredondando, sem depender de como o
 * compilador trata o >> de numero negativo */
#define DESL(s, n) ((s) >= 0 ? ((s) + (1 << ((n) - 1))) >> (n) : -((-(s) + (1 << ((n) - 1))) >> (n)))

/* bloco 8x8 do plano (pw x ph) na posicao (x0, y0), ja menos 128; fora do
 * plano repete a ultima linha/coluna */
static void pega_bloco(const unsigned char* pl, int pw, int ph, int x0, int y0, int* blk) {
  int x, y;
  if (x0 + 8 <= pw && y0 + 8 <= ph) {
    const unsigned char* s = pl + y0 * pw + x0;
    for (y = 0; y < 8; y++, s += pw)
      for (x = 0; x < 8; x++) blk[y * 8 + x] = (int)s[x] - 128;
    return;
  }
  for (y = 0; y < 8; y++) {
    int yy = y0 + y < ph ? y0 + y : ph - 1;
    for (x = 0; x < 8; x++) {
      int xx = x0 + x < pw ? x0 + x : pw - 1;
      blk[y * 8 + x] = (int)pl[yy * pw + xx] - 128;
    }
  }
}

/* DCT 8x8 rapida (AAN, a "ifast" do libjpeg: 5 multiplicacoes por linha
 * em vez de 64) sobre p[0], p[passo], ... p[7 * passo]. A saida fica
 * multiplicada pela escala aan[] (e por 8): a quantizacao desfaz. */
#define F_0_382 98    /* 0,382683433 * 256 */
#define F_0_541 139   /* 0,541196100 * 256 */
#define F_0_707 181   /* 0,707106781 * 256 */
#define F_1_306 334   /* 1,306562965 * 256 */
#define MULT(v, c) DESL((v) * (c), 8)

static void dct8(int* p, int passo) {
  int t0, t1, t2, t3, t4, t5, t6, t7, t10, t11, t12, t13, z1, z2, z3, z4, z5, z11, z13;
  t0 = p[0] + p[7 * passo];
  t7 = p[0] - p[7 * passo];
  t1 = p[passo] + p[6 * passo];
  t6 = p[passo] - p[6 * passo];
  t2 = p[2 * passo] + p[5 * passo];
  t5 = p[2 * passo] - p[5 * passo];
  t3 = p[3 * passo] + p[4 * passo];
  t4 = p[3 * passo] - p[4 * passo];
  /* parte par */
  t10 = t0 + t3;
  t13 = t0 - t3;
  t11 = t1 + t2;
  t12 = t1 - t2;
  p[0] = t10 + t11;
  p[4 * passo] = t10 - t11;
  z1 = MULT(t12 + t13, F_0_707);
  p[2 * passo] = t13 + z1;
  p[6 * passo] = t13 - z1;
  /* parte impar */
  t10 = t4 + t5;
  t11 = t5 + t6;
  t12 = t6 + t7;
  z5 = MULT(t10 - t12, F_0_382);
  z2 = MULT(t10, F_0_541) + z5;
  z4 = MULT(t12, F_1_306) + z5;
  z3 = MULT(t11, F_0_707);
  z11 = t7 + z3;
  z13 = t7 - z3;
  p[5 * passo] = z13 + z2;
  p[3 * passo] = z13 - z2;
  p[passo] = z11 + z4;
  p[7 * passo] = z11 - z4;
}

/* DCT 2D (linhas, depois colunas) e quantizacao; sai em zigue-zague.
 * dv = divisores ja com a escala da AAN (quant_monta). */
static void dct_quant(int* blk, const int* dv, int* out) {
  int k, s;
  for (k = 0; k < 8; k++) dct8(blk + k * 8, 1);
  for (k = 0; k < 8; k++) dct8(blk + k, 8);
  for (k = 0; k < 64; k++) {
    int i = zz[k], q = dv[i];
    s = blk[i];
    out[k] = s >= 0 ? (s + q / 2) / q : -((-s + q / 2) / q);
  }
}

/* categoria (numero de bits) de um valor */
static int categoria(int v) {
  int n = 0;
  if (v < 0) v = -v;
  while (v) {
    n++;
    v >>= 1;
  }
  return n;
}

static void huff_bloco(bits_t* b, const int* c, int* dc_ant, const huff_t* hdc, const huff_t* hac) {
  int diff = c[0] - *dc_ant, cat, k, run = 0;
  *dc_ant = c[0];
  cat = categoria(diff);
  sai_bits(b, hdc->cod[cat], hdc->tam[cat]);
  if (cat) sai_bits(b, (unsigned)(diff < 0 ? diff - 1 : diff), cat);
  for (k = 1; k < 64; k++) {
    int v = c[k];
    if (!v) {
      run++;
      continue;
    }
    while (run > 15) {
      sai_bits(b, hac->cod[0xF0], hac->tam[0xF0]);   /* ZRL: 16 zeros */
      run -= 16;
    }
    cat = categoria(v);
    sai_bits(b, hac->cod[(run << 4) | cat], hac->tam[(run << 4) | cat]);
    sai_bits(b, (unsigned)(v < 0 ? v - 1 : v), cat);
    run = 0;
  }
  if (run) sai_bits(b, hac->cod[0], hac->tam[0]);   /* EOB */
}

/* ---------- cabecalhos ---------- */

static int dht_tabela(unsigned char* o, int n, int tc, const unsigned char* bits, const unsigned char* val) {
  int i, cnt = 0;
  o[n++] = (unsigned char)tc;
  for (i = 0; i < 16; i++) {
    o[n++] = bits[i];
    cnt += bits[i];
  }
  for (i = 0; i < cnt; i++) o[n++] = val[i];
  return n;
}

int jpeg_dht_padrao(unsigned char* o) {
  int n = 4;
  o[0] = 0xFF;
  o[1] = 0xC4;
  n = dht_tabela(o, n, 0x00, bits_dc_l, val_dc);
  n = dht_tabela(o, n, 0x10, bits_ac_l, val_ac_l);
  n = dht_tabela(o, n, 0x01, bits_dc_c, val_dc);
  n = dht_tabela(o, n, 0x11, bits_ac_c, val_ac_c);
  o[2] = (unsigned char)((n - 2) >> 8);
  o[3] = (unsigned char)((n - 2) & 0xFF);
  return n;
}

int jpeg_tem_dht(const unsigned char* p, int n) {
  int i = 2;
  while (i + 4 <= n) {
    int m;
    if (p[i] != 0xFF) return 0;
    m = p[i + 1];
    if (m == 0xC4) return 1;
    if (m == 0xDA || m == 0xD9) return 0;
    if (m == 0xFF || (m >= 0xD0 && m <= 0xD7) || m == 0x01) {
      i += m == 0xFF ? 1 : 2;
      continue;
    }
    i += 2 + ((p[i + 2] << 8) | p[i + 3]);
  }
  return 0;
}

/* ---------- o quadro inteiro ---------- */

static void bloco(bits_t* b, const unsigned char* pl, int pw, int ph, int x0, int y0, const int* dv,
                  int* dc, const huff_t* hdc, const huff_t* hac) {
  int blk[64], c[64];
  pega_bloco(pl, pw, ph, x0, y0, blk);
  dct_quant(blk, dv, c);
  huff_bloco(b, c, dc, hdc, hac);
}

/* Cabecalho (SOI, DQT, SOF0, DHT, DRI se dri > 0, SOS). Monta as tabelas da
 * qualidade: chame na thread principal, antes de mandar as faixas. */
int jpeg_cabecalho(const quadro_t* q, int qualidade, int dri, unsigned char* out, int max) {
  bits_t b;
  int i;
  unsigned char dht[440];
  int ndht;

  if (!tabelas_prontas) {
    huff_monta(&h_dc_l, bits_dc_l, val_dc);
    huff_monta(&h_dc_c, bits_dc_c, val_dc);
    huff_monta(&h_ac_l, bits_ac_l, val_ac_l);
    huff_monta(&h_ac_c, bits_ac_c, val_ac_c);
    tabelas_prontas = 1;
  }
  quant_monta(qualidade);

  memset(&b, 0, sizeof(b));
  b.p = out;
  b.max = max;

  sai16(&b, 0xFFD8);                        /* SOI */

  sai16(&b, 0xFFDB);                        /* DQT: as duas tabelas */
  sai16(&b, 2 + 65 * 2);
  sai_byte(&b, 0);
  for (i = 0; i < 64; i++) sai_byte(&b, qt_l[zz[i]]);
  sai_byte(&b, 1);
  for (i = 0; i < 64; i++) sai_byte(&b, qt_c[zz[i]]);

  sai16(&b, 0xFFC0);                        /* SOF0: 3 componentes, Y 2x2 */
  sai16(&b, 17);
  sai_byte(&b, 8);
  sai16(&b, q->h);
  sai16(&b, q->w);
  sai_byte(&b, 3);
  sai_byte(&b, 1); sai_byte(&b, 0x22); sai_byte(&b, 0);
  sai_byte(&b, 2); sai_byte(&b, 0x11); sai_byte(&b, 1);
  sai_byte(&b, 3); sai_byte(&b, 0x11); sai_byte(&b, 1);

  ndht = jpeg_dht_padrao(dht);              /* DHT */
  for (i = 0; i < ndht; i++) sai_byte(&b, dht[i]);

  if (dri > 0) {                            /* DRI: um RST a cada dri MCUs */
    sai16(&b, 0xFFDD);
    sai16(&b, 4);
    sai16(&b, dri);
  }

  sai16(&b, 0xFFDA);                        /* SOS */
  sai16(&b, 12);
  sai_byte(&b, 3);
  sai_byte(&b, 1); sai_byte(&b, 0x00);
  sai_byte(&b, 2); sai_byte(&b, 0x11);
  sai_byte(&b, 3); sai_byte(&b, 0x11);
  sai_byte(&b, 0); sai_byte(&b, 63); sai_byte(&b, 0);
  return b.cheio ? -1 : b.n;
}

int jpeg_mcu_linhas(const quadro_t* q) { return (q->h + 15) / 16; }
int jpeg_mcu_colunas(const quadro_t* q) { return (q->w + 15) / 16; }

/* Os dados das linhas de MCU [my0, my1): os preditores de DC comecam em 0
 * e o fim completa o byte com 1s, como pede um RST. Pode rodar em varias
 * threads ao mesmo tempo (so le as tabelas). Bytes, ou -1 se nao coube. */
int jpeg_faixa(const quadro_t* q, int my0, int my1, unsigned char* out, int max) {
  bits_t b;
  int mx, my, mw, cw, ch;
  int dc_y = 0, dc_cb = 0, dc_cr = 0;
  memset(&b, 0, sizeof(b));
  b.p = out;
  b.max = max;
  mw = (q->w + 15) / 16;
  cw = q->w / 2;
  ch = q->h / 2;
  for (my = my0; my < my1 && !b.cheio; my++)
    for (mx = 0; mx < mw; mx++) {
      int x0 = mx * 16, y0 = my * 16;
      bloco(&b, q->y, q->w, q->h, x0, y0, dv_l, &dc_y, &h_dc_l, &h_ac_l);
      bloco(&b, q->y, q->w, q->h, x0 + 8, y0, dv_l, &dc_y, &h_dc_l, &h_ac_l);
      bloco(&b, q->y, q->w, q->h, x0, y0 + 8, dv_l, &dc_y, &h_dc_l, &h_ac_l);
      bloco(&b, q->y, q->w, q->h, x0 + 8, y0 + 8, dv_l, &dc_y, &h_dc_l, &h_ac_l);
      bloco(&b, q->cb, cw, ch, mx * 8, my * 8, dv_c, &dc_cb, &h_dc_c, &h_ac_c);
      bloco(&b, q->cr, cw, ch, mx * 8, my * 8, dv_c, &dc_cr, &h_dc_c, &h_ac_c);
    }
  sai_fim_bits(&b);
  return b.cheio ? -1 : b.n;
}

/* O quadro inteiro numa thread so (webcam em YUY2, testes). */
int jpeg_codifica(const quadro_t* q, int qualidade, unsigned char* out, int max) {
  int n = jpeg_cabecalho(q, qualidade, 0, out, max), m;
  if (n < 0) return -1;
  m = jpeg_faixa(q, 0, jpeg_mcu_linhas(q), out + n, max - n - 2);
  if (m < 0) return -1;
  n += m;
  out[n++] = 0xFF;                          /* EOI */
  out[n++] = 0xD9;
  return n;
}
