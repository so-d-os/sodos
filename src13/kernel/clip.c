/* clip.c - Area de transferencia. Fica no kernel para Ctrl+C no Command ou
 * no Bloco de notas do WIN e Ctrl+V no prompt do DOS (e o inverso). */
#include <stdint.h>
#include "clip.h"
#include "mm.h"

static char clip_buf[CLIP_MAX];
static int clip_n;
static unsigned clip_n_seq = 1;
static unsigned char* clip_png;
static int clip_png_n;
static unsigned char* clip_dib;
static int clip_dib_n;

static void clip_img_free(void) {
  if (clip_png) ufree(clip_png);
  if (clip_dib) ufree(clip_dib);
  clip_png = clip_dib = 0;
  clip_png_n = clip_dib_n = 0;
}

void clip_set(const char* s, int n) {
  int i;
  if (!s) n = 0;
  if (n < 0) {
    n = 0;
    while (s[n] && n < CLIP_MAX - 1) n++;
  }
  if (n > CLIP_MAX - 1) n = CLIP_MAX - 1;
  for (i = 0; i < n; i++) clip_buf[i] = s[i];
  clip_buf[n] = '\0';
  clip_n = n;
  clip_img_free();
  clip_n_seq++;
}

int clip_get(char* out, int max) {
  int i;
  if (!out || max < 1) return 0;
  for (i = 0; i < clip_n && i < max - 1; i++) out[i] = clip_buf[i];
  out[i] = '\0';
  return i;
}

int clip_len(void) { return clip_n; }

const char* clip_text(int* n) {
  if (n) *n = clip_n;
  return clip_buf;
}

static void put32(unsigned char* p, uint32_t v) {
  p[0] = (unsigned char)v;
  p[1] = (unsigned char)(v >> 8);
  p[2] = (unsigned char)(v >> 16);
  p[3] = (unsigned char)(v >> 24);
}

int clip_img_set(const unsigned char* png, int png_len, const unsigned char* rgb, int w, int h) {
  uint32_t stride, dn, i;
  unsigned char* pc;
  unsigned char* dc;
  int x, y;
  if (!png || png_len <= 0 || !rgb || w < 1 || h < 1) return 0;
  stride = ((uint32_t)w * 3u + 3u) & ~3u;
  dn = 40u + stride * (uint32_t)h;
  pc = (unsigned char*)umalloc_owned((uint32_t)png_len, 0);
  dc = (unsigned char*)umalloc_owned(dn, 0);
  if (!pc || !dc) {
    if (pc) ufree(pc);
    if (dc) ufree(dc);
    return 0;
  }
  for (i = 0; i < (uint32_t)png_len; i++) pc[i] = png[i];
  for (i = 0; i < 40u; i++) dc[i] = 0;
  put32(dc + 0, 40);                  /* biSize */
  put32(dc + 4, (uint32_t)w);         /* biWidth */
  put32(dc + 8, (uint32_t)h);         /* biHeight > 0: de baixo para cima */
  dc[12] = 1;                         /* biPlanes */
  dc[14] = 24;                        /* biBitCount */
  put32(dc + 20, stride * (uint32_t)h); /* biSizeImage */
  put32(dc + 24, 3780);               /* 96 dpi */
  put32(dc + 28, 3780);
  for (y = 0; y < h; y++) {
    const unsigned char* s = rgb + (uint32_t)(h - 1 - y) * (uint32_t)w * 3u;
    unsigned char* d = dc + 40u + (uint32_t)y * stride;
    for (x = 0; x < w; x++) {
      d[x * 3 + 0] = s[x * 3 + 2];
      d[x * 3 + 1] = s[x * 3 + 1];
      d[x * 3 + 2] = s[x * 3 + 0];
    }
    for (x = w * 3; x < (int)stride; x++) d[x] = 0;
  }
  clip_img_free();
  clip_png = pc;
  clip_png_n = png_len;
  clip_dib = dc;
  clip_dib_n = (int)dn;
  clip_buf[0] = '\0';
  clip_n = 0;
  clip_n_seq++;
  return 1;
}

int clip_img_get(int fmt, void* out, int max) {
  const unsigned char* s = fmt == 0 ? clip_png : fmt == 1 ? clip_dib : 0;
  int n = fmt == 0 ? clip_png_n : fmt == 1 ? clip_dib_n : 0;
  int i;
  if (!s) return 0;
  if (!out) return n;
  if (max < n) return -1;
  for (i = 0; i < n; i++) ((unsigned char*)out)[i] = s[i];
  return n;
}

unsigned clip_seq(void) { return clip_n_seq; }
