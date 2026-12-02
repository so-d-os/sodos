/*
 * rec.c - REC.DLL: a parte da gravacao de tela que roda no kernel
 * (kernel/rec.h).
 *
 * So entra na memoria enquanto um programa grava (k_rec(K_REC_LIGA)) e sai
 * com K_REC_DESLIGA. Faz tres coisas:
 *   - fase: o ritmo do ponto vermelho do indicador REC (500 ms aceso, 500 ms
 *     apagado); o WIN desenha o ponto e redesenha a barra quando a fase muda;
 *   - REC_TELAS: o retangulo de cada tela do monitor (tela estendida);
 *   - REC_TEXTO: uma tela de texto Ctrl+F1..F6 (80x25) desenhada em RGBA
 *     640x400 com a fonte dela e as 16 cores do VGA, para gravar uma tela de
 *     texto que esta ao fundo enquanto o WIN esta na frente.
 * Roda no contexto do kernel: sem libc, sem SSE, sem importar KERNEL; tudo
 * vem em rec_host.
 */
#include <stdint.h>
#include "rec.h"

static const uint32_t vga16[16] = {
  0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
  0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF,
};

static int fase(const struct rec_host* h) { return (h->ms() / 500u) % 2u == 0; }

/* x, y, w, h de cada tela: a principal comeca em 0; com tela estendida a
 * segunda comeca em x2 e vai ate o fim. */
static int telas(const struct rec_host* h, int* out, int max) {
  int w = 0, hh = 0, x2 = 0;
  h->telas(&w, &hh, &x2);
  if (w <= 0 || hh <= 0) return 0;
  if (x2 > 0 && x2 < w) {
    if (max < 8 * (int)sizeof(int)) return -1;
    out[0] = 0;  out[1] = 0; out[2] = x2;     out[3] = hh;
    out[4] = x2; out[5] = 0; out[6] = w - x2; out[7] = hh;
    return 2;
  }
  if (max < 4 * (int)sizeof(int)) return -1;
  out[0] = 0;
  out[1] = 0;
  out[2] = w;
  out[3] = hh;
  return 1;
}

/* Tela de texto i (0..5): cada celula vira 8x16 pixels. */
static int texto(const struct rec_host* h, int i, uint8_t* out, int max) {
  const uint16_t* cel = h->vt_celulas(i);
  const uint8_t* fonte = h->vt_fonte(i);
  int lin, col, y, x;
  if (!cel || !fonte || max < REC_TEXTO_BYTES) return -1;
  for (lin = 0; lin < 25; lin++)
    for (col = 0; col < 80; col++) {
      uint16_t c = cel[lin * 80 + col];
      const uint8_t* g = fonte + (c & 0xFF) * 16;
      uint32_t fg = vga16[(c >> 8) & 0x0F], bg = vga16[(c >> 12) & 0x0F];
      for (y = 0; y < 16; y++) {
        uint8_t* p = out + ((uint32_t)(lin * 16 + y) * REC_TEXTO_W + (uint32_t)col * 8) * 4;
        uint8_t bits = g[y];
        for (x = 0; x < 8; x++, p += 4) {
          uint32_t cor = (bits & (0x80 >> x)) ? fg : bg;
          p[0] = (uint8_t)(cor >> 16);
          p[1] = (uint8_t)(cor >> 8);
          p[2] = (uint8_t)cor;
          p[3] = 255;
        }
      }
    }
  return 0;
}

static int op(const struct rec_host* h, int o, int a, void* buf, int max) {
  if (!buf) return -1;
  if (o == REC_TELAS) return telas(h, (int*)buf, max);
  if (o == REC_TEXTO) {
    if (a < 1 || a > 6) return -1;
    return texto(h, a - 1, (uint8_t*)buf, max);
  }
  return -1;
}

static const struct rec_ops ops = { REC_ABI, fase, op };

const struct rec_ops* rec_driver(void) { return &ops; }
