/* RECWEBCM.C - captura da webcam USB (UVC) para o RECVID.
 * (O nome e RECWEBCM e nao RECWEBCAM: os fontes do develop ficam em 8.3.)
 *
 * A webcam manda quadros em MJPEG ou em YUY2 (k_cam_*, kernel build 79+,
 * procurados com k_dl_sym). O RECVID prefere MJPEG: cada quadro ja e um
 * JPEG e vai direto para o AVI, sem gastar CPU. Muitas webcams mandam o
 * MJPEG sem a tabela de Huffman (DHT); ela e posta logo depois do SOI,
 * senao nenhum player abre o quadro.
 *
 * Em YUY2 (Y0 U Y1 V, 2 bytes por pixel) o quadro vira YCbCr 4:2:0: o Y
 * passa igual e o U/V de duas linhas vira a media. Depois o JPEG.C codifica.
 *
 * O kernel desliga a webcam se ninguem pedir quadro por 5 s: o laco do
 * MAIN.C pede a cada quadro do video, bem mais que isso. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <so.h>
#include "RECVID.H"

#define FMT_MJPEG 1
#define FMT_YUY2  2

/* Os nomes PRECISAM comecar com k_ (RECVID.H explica). */
static int (*k_cam_modes_)(unsigned int*, int);
static int (*k_cam_open_)(int, int, int, int*);
static int (*k_cam_frame_)(void*, int, int*, int);
static int (*k_cam_close_)(void);

static unsigned char* bruto;     /* quadro como veio da webcam */
static int bruto_max, seq, fmt, cw, ch, ligada;
static const char* erro = "";

const char* cam_erro(void) { return erro; }

static int procura_funcoes(void) {
  k_cam_modes_ = (int (*)(unsigned int*, int))k_dl_sym(0, "k_cam_modes", 0);
  k_cam_open_ = (int (*)(int, int, int, int*))k_dl_sym(0, "k_cam_open", 0);
  k_cam_frame_ = (int (*)(void*, int, int*, int))k_dl_sym(0, "k_cam_frame", 0);
  k_cam_close_ = (int (*)(void))k_dl_sym(0, "k_cam_close", 0);
  if (!k_cam_modes_ || !k_cam_open_ || !k_cam_frame_ || !k_cam_close_) {
    erro = "o kernel nao tem o stream da webcam (precisa do build 79+)";
    return -1;
  }
  return 0;
}

void cam_lista(void) {
  unsigned int m[4 * 64];
  int n, i;
  if (procura_funcoes()) {
    printf("%s\n", erro);
    return;
  }
  n = k_cam_modes_(m, 64);
  if (n <= 0) {
    printf("nenhuma webcam USB\n");
    return;
  }
  printf("webcam: %d modos\n", n);
  for (i = 0; i < n; i++) {
    unsigned iv = m[i * 4 + 3];
    printf("  %-5s %4u x %-4u  %u q/s\n", m[i * 4] == FMT_MJPEG ? "MJPEG" : "YUY2", m[i * 4 + 1],
           m[i * 4 + 2], iv ? 10000000u / iv : 0);
  }
}

/* Escolhe o modo: tamanho pedido (MJPEG antes de YUY2) ou, com w = 0, o
 * maior MJPEG ate 1280x720; sem MJPEG, o maior YUY2 ate 640x480. */
static int escolhe(const unsigned int* m, int n, int w, int h, int* f, int* mw, int* mh) {
  int i, k, melhor = -1, area = 0;
  for (k = 0; k < 2 && melhor < 0; k++) {
    int quer = k == 0 ? FMT_MJPEG : FMT_YUY2;
    int lw = quer == FMT_MJPEG ? 1280 : 640, lh = quer == FMT_MJPEG ? 720 : 480;
    for (i = 0; i < n; i++) {
      int fw = (int)m[i * 4 + 1], fh = (int)m[i * 4 + 2];
      if ((int)m[i * 4] != quer) continue;
      if (w > 0) {
        if (fw == w && fh == h) {
          melhor = i;
          break;
        }
      } else if (fw <= lw && fh <= lh && fw * fh > area) {
        melhor = i;
        area = fw * fh;
      }
    }
  }
  if (melhor < 0) return -1;
  *f = (int)m[melhor * 4];
  *mw = (int)m[melhor * 4 + 1];
  *mh = (int)m[melhor * 4 + 2];
  return 0;
}

int cam_abre(int w, int h, int* ow, int* oh) {
  unsigned int m[4 * 64];
  int n, r;
  if (procura_funcoes()) return -1;
  n = k_cam_modes_(m, 64);
  if (n <= 0) {
    erro = "nenhuma webcam USB";
    return -1;
  }
  if (escolhe(m, n, w, h, &fmt, &cw, &ch)) {
    erro = "a webcam nao tem esse tamanho (recvid /L mostra os modos)";
    return -1;
  }
  r = k_cam_open_(fmt, cw, ch, &bruto_max);
  if (r != 0) {
    erro = r == -2 ? "a webcam esta em uso por outro programa" : "a webcam nao ligou";
    return -1;
  }
  bruto = (unsigned char*)malloc((size_t)bruto_max);
  if (!bruto) {
    k_cam_close_();
    erro = "sem memoria";
    return -1;
  }
  seq = 0;
  ligada = 1;
  *ow = cw & ~1;
  *oh = ch & ~1;
  return 0;
}

void cam_fecha(void) {
  if (ligada) k_cam_close_();
  ligada = 0;
  if (bruto) free(bruto);
  bruto = 0;
}

/* MJPEG da webcam -> JPEG completo em jpg */
static int monta_jpeg(const unsigned char* p, int n, unsigned char* jpg, int max) {
  int extra = 0;
  if (n < 4 || p[0] != 0xFF || p[1] != 0xD8) return 0;   /* quadro estragado */
  if (!jpeg_tem_dht(p, n)) {
    if (n + 440 > max) return 0;
    jpg[0] = 0xFF;
    jpg[1] = 0xD8;
    extra = jpeg_dht_padrao(jpg + 2);
    memcpy(jpg + 2 + extra, p + 2, (size_t)(n - 2));
    return n + extra;
  }
  if (n > max) return 0;
  memcpy(jpg, p, (size_t)n);
  return n;
}

/* YUY2 -> 4:2:0 */
static void yuy2_para_quadro(const unsigned char* p, quadro_t* q) {
  int x, y, w = q->w, h = q->h, passo = cw * 2;
  for (y = 0; y < h; y += 2) {
    const unsigned char* l0 = p + (size_t)y * passo;
    const unsigned char* l1 = l0 + passo;
    unsigned char* y0 = q->y + y * w;
    unsigned char* y1 = y0 + w;
    unsigned char* cb = q->cb + (y / 2) * (w / 2);
    unsigned char* cr = q->cr + (y / 2) * (w / 2);
    for (x = 0; x < w; x += 2) {
      y0[x] = l0[x * 2];
      y0[x + 1] = l0[x * 2 + 2];
      y1[x] = l1[x * 2];
      y1[x + 1] = l1[x * 2 + 2];
      cb[x / 2] = (unsigned char)((l0[x * 2 + 1] + l1[x * 2 + 1] + 1) >> 1);
      cr[x / 2] = (unsigned char)((l0[x * 2 + 3] + l1[x * 2 + 3] + 1) >> 1);
    }
  }
}

int cam_captura(quadro_t* q, unsigned char* jpg, int max, int* n) {
  int r;
  if (!ligada) return -1;
  r = k_cam_frame_(bruto, bruto_max, &seq, 0);
  if (r < 0) {
    erro = "a webcam desligou";
    return -1;
  }
  if (r == 0) return 0;
  if (fmt == FMT_MJPEG) {
    *n = monta_jpeg(bruto, r, jpg, max);
    return *n > 0 ? 1 : 0;
  }
  if (r < cw * ch * 2) return 0;   /* quadro incompleto */
  yuy2_para_quadro(bruto, q);
  return 2;
}
