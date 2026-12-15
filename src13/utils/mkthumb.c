/* mkthumb.c - gera a miniatura THM1 de uma imagem do desktop.
 *
 *   No Linux (make install-gerados):
 *     gcc -D__export= -idirafter include -o mkthumb img/img.c mkthumb.c
 *     mkthumb entrada.png saida.THM
 *   No SODOS (MKTHUMB.EXE, com o IMG.DLL):
 *     MKTHUMB foto.jpg [outra.png ...]   grava foto.THM ao lado de cada uma
 *   O WIN chama o MKTHUMB.EXE sozinho, sem janela, para cada imagem do desktop
 *   sem .THM (ou com a antiga, de 48 px).
 *
 * O arquivo e "THM1" + largura e altura em 16 bits + RGBA, o lado maior com
 * ate 128 px. A reducao faz a media de todos os pixels que caem em cada ponto
 * (com o alfa pre-multiplicado: borda transparente nao escurece). A versao
 * antiga pegava 1 pixel a cada N e cabia em 48: o WIN ampliava e ficava
 * serrilhado. */
#include <img.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SIDE 128

static void put16(FILE* f, int v) {
  unsigned char b[2];
  b[0] = (unsigned char)(v & 255);
  b[1] = (unsigned char)((v >> 8) & 255);
  fwrite(b, 1, 2, f);
}

/* Reduz im para ow x oh pela media de area. out: ow*oh*4 RGBA. */
static void reduz(const img_t* im, int ow, int oh, unsigned char* out) {
  int x, y;
  for (y = 0; y < oh; y++) {
    int y0 = (int)((long)y * im->h / oh), y1 = (int)((long)(y + 1) * im->h / oh);
    if (y1 <= y0) y1 = y0 + 1;
    for (x = 0; x < ow; x++) {
      int x0 = (int)((long)x * im->w / ow), x1 = (int)((long)(x + 1) * im->w / ow), sx, sy;
      unsigned long r = 0, g = 0, b = 0, a = 0, n = 0;
      unsigned char* o = out + ((size_t)y * (size_t)ow + (size_t)x) * 4;
      if (x1 <= x0) x1 = x0 + 1;
      for (sy = y0; sy < y1; sy++) {
        const unsigned char* p = im->rgba + ((size_t)sy * (size_t)im->w + (size_t)x0) * 4;
        for (sx = x0; sx < x1; sx++, p += 4) {
          unsigned long pa = p[3];
          r += p[0] * pa;
          g += p[1] * pa;
          b += p[2] * pa;
          a += pa;
          n++;
        }
      }
      if (a) {
        o[0] = (unsigned char)(r / a);
        o[1] = (unsigned char)(g / a);
        o[2] = (unsigned char)(b / a);
      } else {
        o[0] = o[1] = o[2] = 0;
      }
      o[3] = (unsigned char)(a / n);
    }
  }
}

/* Foto (sem transparencia) muito larga ou alta: fica so o meio, ate 4:3, para
 * nao virar uma faixa fina na bolha do desktop. Logo e icone com alfa ficam
 * inteiros. Corta no lugar (as linhas sobem no mesmo buffer). */
static void recorta_foto(img_t* im) {
  long i, n = (long)im->w * im->h;
  int nw = im->w, nh = im->h, x0, y0, y;
  for (i = 0; i < n; i++)
    if (im->rgba[i * 4 + 3] < 250) return;
  if (im->w * 3 > im->h * 4) nw = im->h * 4 / 3;
  else if (im->h * 3 > im->w * 4) nh = im->w * 4 / 3;
  else return;
  if (nw < 1 || nh < 1) return;
  x0 = (im->w - nw) / 2;
  y0 = (im->h - nh) / 2;
  for (y = 0; y < nh; y++)
    memmove(im->rgba + (size_t)y * (size_t)nw * 4,
            im->rgba + ((size_t)(y + y0) * (size_t)im->w + (size_t)x0) * 4, (size_t)nw * 4);
  im->w = nw;
  im->h = nh;
}

static int faz(const char* entrada, const char* saida) {
  FILE* in;
  FILE* out;
  unsigned char* buf;
  unsigned char* px;
  long n;
  img_t im;
  int ow, oh;
  in = fopen(entrada, "rb");
  if (!in) {
    fprintf(stderr, "mkthumb: nao abriu %s\n", entrada);
    return 1;
  }
  fseek(in, 0, SEEK_END);
  n = ftell(in);
  fseek(in, 0, SEEK_SET);
  if (n < 8 || n > 32L * 1024 * 1024) {
    fprintf(stderr, "mkthumb: tamanho de %s\n", entrada);
    fclose(in);
    return 1;
  }
  buf = (unsigned char*)malloc((size_t)n);
  if (!buf || (long)fread(buf, 1, (size_t)n, in) != n) {
    free(buf);
    fclose(in);
    return 1;
  }
  fclose(in);
  im.rgba = 0;
  if (img_decode(buf, (int)n, &im) != 0 || im.w < 1 || im.h < 1) {
    fprintf(stderr, "mkthumb: nao decodificou %s\n", entrada);
    free(buf);
    return 1;
  }
  free(buf);
  recorta_foto(&im);
  if (im.w <= SIDE && im.h <= SIDE) {
    ow = im.w;
    oh = im.h;
  } else if (im.w >= im.h) {
    ow = SIDE;
    oh = (int)((long)im.h * SIDE / im.w);
  } else {
    oh = SIDE;
    ow = (int)((long)im.w * SIDE / im.h);
  }
  if (ow < 1) ow = 1;
  if (oh < 1) oh = 1;
  px = (unsigned char*)malloc((size_t)ow * (size_t)oh * 4);
  if (!px) {
    img_free(&im);
    return 1;
  }
  reduz(&im, ow, oh, px);
  img_free(&im);
  out = fopen(saida, "wb");
  if (!out) {
    fprintf(stderr, "mkthumb: nao gravou %s\n", saida);
    free(px);
    return 1;
  }
  fwrite("THM1", 1, 4, out);
  put16(out, ow);
  put16(out, oh);
  fwrite(px, 1, (size_t)ow * (size_t)oh * 4, out);
  fclose(out);
  free(px);
  return 0;
}

static int termina_thm(const char* s) {
  size_t n = strlen(s);
  return n > 4 && s[n - 4] == '.' && (s[n - 3] == 'T' || s[n - 3] == 't') &&
         (s[n - 2] == 'H' || s[n - 2] == 'h') && (s[n - 1] == 'M' || s[n - 1] == 'm');
}

int main(int argc, char** argv) {
  int i, erros = 0;
  if (argc < 2) {
    fputs("uso: mkthumb imagem [imagem ...]  (grava NOME.THM ao lado)\n"
          "     mkthumb entrada saida.THM\n", stderr);
    return 1;
  }
  if (argc == 3 && termina_thm(argv[2])) return faz(argv[1], argv[2]);
  for (i = 1; i < argc; i++) {
    char thm[300];
    size_t n = strlen(argv[i]);
    int dot = -1, k;
    for (k = 0; k < (int)n; k++)
      if (argv[i][k] == '.') dot = k;
      else if (argv[i][k] == '\\' || argv[i][k] == '/') dot = -1;
    if (dot <= 0 || (size_t)dot + 5 > sizeof(thm)) {
      erros++;
      continue;
    }
    memcpy(thm, argv[i], (size_t)dot);
    memcpy(thm + dot, ".THM", 5);
    erros += faz(argv[i], thm);
  }
  return erros ? 1 : 0;
}
