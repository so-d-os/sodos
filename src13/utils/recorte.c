/* recorte.c - RECORTE.EXE: Ctrl+Shift+S do WIN, print de um pedaco da tela.
 *
 * O WIN abre este programa (D:\SODOS\RECORTE.EXE) no Ctrl+Shift+S. Ele tira
 * a tela de agora (k_win_shot), cobre a tela inteira com um painel que mostra
 * essa imagem escurecida e deixa marcar um retangulo com o rato: o que fica
 * dentro aparece claro. Ao soltar o botao o pedaco vai para o kernel
 * (k_clip_area), que grava D:\TEMP\printscreenpartial-AAAAMMDD-HHMMSS.png e
 * poe a imagem na area de transferencia (PNG e DIB): Ctrl+V cola no Claude e
 * em outros programas do Windows.
 *
 * Esc ou o botao direito desistem. Um clique sem arrastar nao marca nada.
 * Enter aceita o retangulo marcado.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <so.h>

#define EV_DOWN 1
#define EV_KEY 2
#define EV_CLOSE 3
#define EV_UP 4
#define EV_DRAG 5
#define TEXT_NOBG 1

#define C_LINE 0x3B82F6u   /* borda do retangulo */
#define C_BOX 0x0F172Au    /* fundo das etiquetas */
#define C_TEXT 0xF1F5F9u
#define C_DIM 0x94A3B8u
#define BORDA 2

static int g_sw, g_sh, g_cw, g_ch;
static int g_pw;                /* largura da tela principal (duas telas) */
static unsigned char* g_img;    /* a tela, RGBA */
static unsigned char* g_frame;  /* o que o painel mostra, RGBA */
static int g_on;                /* retangulo marcado (ou sendo marcado) */
static int g_ax, g_ay, g_bx, g_by; /* ponta fixa e ponta do rato */

struct box {
  int x0, y0, x1, y1; /* x1, y1 fora */
};

static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }

/* retangulo marcado, normalizado (x1, y1 fora) */
static struct box sel_box(void) {
  struct box b;
  b.x0 = imin(g_ax, g_bx);
  b.y0 = imin(g_ay, g_by);
  b.x1 = imax(g_ax, g_bx) + 1;
  b.y1 = imax(g_ay, g_by) + 1;
  return b;
}

static void clip_box(struct box* b) {
  if (b->x0 < 0) b->x0 = 0;
  if (b->y0 < 0) b->y0 = 0;
  if (b->x1 > g_sw) b->x1 = g_sw;
  if (b->y1 > g_sh) b->y1 = g_sh;
}

static struct box join(struct box a, struct box b) {
  struct box r;
  if (a.x1 <= a.x0 || a.y1 <= a.y0) return b;
  if (b.x1 <= b.x0 || b.y1 <= b.y0) return a;
  r.x0 = imin(a.x0, b.x0);
  r.y0 = imin(a.y0, b.y0);
  r.x1 = imax(a.x1, b.x1);
  r.y1 = imax(a.y1, b.y1);
  return r;
}

static int meets(struct box a, struct box b) {
  return a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1;
}

/* --- etiquetas: a dica no alto e o tamanho junto do retangulo --- */

static const char DICA[] = "Arraste o mouse para marcar a \xA0rea   Esc cancela";

static struct box dica_box(void) {
  struct box b;
  int w = (int)strlen(DICA) * g_cw + 24;
  b.x0 = (g_pw - w) / 2;
  b.y0 = 16;
  b.x1 = b.x0 + w;
  b.y1 = b.y0 + g_ch + 12;
  return b;
}

static void dica_draw(void) {
  struct box b = dica_box();
  k_gui_fill(b.x0, b.y0, b.x1 - b.x0, b.y1 - b.y0, C_BOX);
  k_gui_text(b.x0 + 12, b.y0 + 6, DICA, (int)strlen(DICA), C_TEXT, 0, TEXT_NOBG);
}

static void tam_texto(char* t) {
  struct box s = sel_box();
  sprintf(t, "%d x %d", s.x1 - s.x0, s.y1 - s.y0);
}

/* abaixo do retangulo; sem espaco embaixo, dentro dele no alto */
static struct box tam_box(void) {
  struct box s = sel_box(), b;
  char t[32];
  int w;
  tam_texto(t);
  w = (int)strlen(t) * g_cw + 12;
  b.x0 = s.x0;
  b.y0 = s.y1 + 4;
  if (b.y0 + g_ch + 6 > g_sh) b.y0 = s.y0 + 4;
  if (b.x0 + w > g_sw) b.x0 = g_sw - w;
  if (b.x0 < 0) b.x0 = 0;
  b.x1 = b.x0 + w;
  b.y1 = b.y0 + g_ch + 6;
  return b;
}

static void tam_draw(void) {
  struct box b = tam_box();
  char t[32];
  tam_texto(t);
  k_gui_fill(b.x0, b.y0, b.x1 - b.x0, b.y1 - b.y0, C_BOX);
  k_gui_text(b.x0 + 6, b.y0 + 3, t, (int)strlen(t), C_TEXT, 0, TEXT_NOBG);
}

/* tudo o que o retangulo e a etiqueta dele ocupam na tela */
static struct box area_on(void) {
  struct box s, b;
  if (!g_on) {
    b.x0 = b.y0 = b.x1 = b.y1 = 0;
    return b;
  }
  s = sel_box();
  s.x0 -= BORDA;
  s.y0 -= BORDA;
  s.x1 += BORDA;
  s.y1 += BORDA;
  b = join(s, tam_box());
  clip_box(&b);
  return b;
}

/* --- quadro --- */

/* g_frame = a tela inteira escurecida, montada uma vez so na abertura. Ao
 * arrastar nada e calculado pixel a pixel aqui (o laco do cc era o que
 * deixava o arrasto lento, 06/12/2026): o kernel copia pedacos prontos do
 * g_frame (escuro) e do g_img (claro) e a borda sao quatro k_gui_fill. */
static void escurece(void) {
  size_t n = (size_t)g_sw * g_sh, i;
  const unsigned char* src = g_img;
  unsigned char* dst = g_frame;
  for (i = 0; i < n; i++, src += 4, dst += 4) {
    dst[0] = (unsigned char)(src[0] * 2 / 5);
    dst[1] = (unsigned char)(src[1] * 2 / 5);
    dst[2] = (unsigned char)(src[2] * 2 / 5 + 10);
    dst[3] = 255;
  }
}

/* copia o pedaco r de base (g_frame ou g_img) para a janela */
static void put(const unsigned char* base, struct box r) {
  clip_box(&r);
  if (r.x1 <= r.x0 || r.y1 <= r.y0) return;
  k_gui_pixels(r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0, base + ((size_t)r.y0 * g_sw + r.x0) * 4,
               g_sw * 4);
}

/* volta o pedaco r ao escuro */
static void show(struct box r) {
  clip_box(&r);
  if (r.x1 <= r.x0 || r.y1 <= r.y0) return;
  put(g_frame, r);
  if (meets(r, dica_box())) dica_draw();
}

static void fill_box(int x0, int y0, int x1, int y1) {
  if (x0 < 0) x0 = 0;
  if (y0 < 0) y0 = 0;
  if (x1 > g_sw) x1 = g_sw;
  if (y1 > g_sh) y1 = g_sh;
  if (x1 > x0 && y1 > y0) k_gui_fill(x0, y0, x1 - x0, y1 - y0, C_LINE);
}

/* o retangulo marcado: a tela como estava, a borda e a etiqueta do tamanho */
static void sel_draw(void) {
  struct box s = sel_box();
  put(g_img, s);
  fill_box(s.x0 - BORDA, s.y0 - BORDA, s.x1 + BORDA, s.y0);
  fill_box(s.x0 - BORDA, s.y1, s.x1 + BORDA, s.y1 + BORDA);
  fill_box(s.x0 - BORDA, s.y0, s.x0, s.y1);
  fill_box(s.x1, s.y0, s.x1 + BORDA, s.y1);
  tam_draw();
}

/* Redesenha so o que mudou: escurece as faixas que o retangulo deixou (e a
 * borda e a etiqueta antigas) e desenha o retangulo de agora. */
static void update(struct box antes) {
  show(antes);
  if (g_on) sel_draw();
  k_gui_present();
}

static void full(void) {
  struct box r;
  r.x0 = r.y0 = 0;
  r.x1 = g_sw;
  r.y1 = g_sh;
  escurece();
  show(r);
  dica_draw();
  k_gui_present();
}

/* --- fim: aviso pequeno no canto --- */

static int g_aviso_r;            /* borda direita do monitor do recorte */

static void aviso(const char* l1, const char* l2) {
  int w, h, ev[4], i, t, r = g_aviso_r ? g_aviso_r : g_sw;
  int n1 = (int)strlen(l1), n2 = (int)strlen(l2);
  w = imax(n1, n2) * g_cw + 28;
  if (w > g_sw) w = g_sw;
  h = (l2[0] ? 2 : 1) * (g_ch + 4) + 20;
  if (k_gui_panel("Recorte copiado", r - w - 16, g_sh - h - 64, w, h) != 0) return;
  k_gui_fill(0, 0, w, h, C_BOX);
  k_gui_fill(0, 0, 4, h, C_LINE);
  k_gui_text(14, 10, l1, n1, C_TEXT, 0, TEXT_NOBG);
  if (l2[0]) k_gui_text(14, 10 + g_ch + 4, l2, n2, C_DIM, 0, TEXT_NOBG);
  k_gui_present();
  /* ~1,8 s ou ate um clique/tecla */
  for (i = 0; i < 18; i++) {
    t = k_gui_event(ev, 100);
    if (t == EV_DOWN || t == EV_KEY || t == EV_CLOSE || t < 0) break;
  }
  k_gui_close();
}

typedef int (*clip_area_fn)(const void*, int, int, char*, int);

static void entrega(struct box s) {
  int w = s.x1 - s.x0, h = s.y1 - s.y0, y, r;
  unsigned char* out = (unsigned char*)malloc((size_t)w * h * 4);
  clip_area_fn k_area = (clip_area_fn)k_dl_sym(0, "k_clip_area", 0);
  char path[160], l1[64];
  path[0] = 0;
  g_aviso_r = (s.x0 + s.x1) / 2 < g_pw ? g_pw : g_sw;
  if (!out) {
    aviso("Recorte: sem mem\xA2ria", "");
    return;
  }
  for (y = 0; y < h; y++)
    memcpy(out + (size_t)y * w * 4, g_img + ((size_t)(s.y0 + y) * g_sw + s.x0) * 4, (size_t)w * 4);
  /* o painel grande ja fechou: o PNG demora um pouco e a tela volta antes */
  free(g_frame);
  g_frame = 0;
  free(g_img);
  g_img = 0;
  if (!k_area) {
    free(out);
    aviso("Recorte: este kernel n\xC6o tem k_clip_area", "");
    return;
  }
  r = k_area(out, w, h, path, (int)sizeof(path));
  free(out);
  if (r < 0) {
    sprintf(l1, "Recorte falhou (%d)", r);
    aviso(l1, path);
    return;
  }
  sprintf(l1, "Copiado %d x %d  (Ctrl+V cola)", w, h);
  aviso(l1, path[0] ? path : "n\xC6o gravou em D:\\TEMP");
}

int main(void) {
  int ev[4], t, fim = 0;
  int pend = 0, pev[4];   /* evento lido adiante ao juntar os de arrasto */
  struct box s;
  if (k_win_size(&g_sw, &g_sh) != 0 || g_sw < 1 || g_sh < 1) return 1;
  k_gui_font(&g_cw, &g_ch);
  if (g_cw < 1) g_cw = 8;
  if (g_ch < 1) g_ch = 16;
  {
    int ph = 0;
    if (k_win_primary(&g_pw, &ph) != 0 || g_pw < 1 || g_pw > g_sw) g_pw = g_sw;
  }
  g_img = (unsigned char*)malloc((size_t)g_sw * g_sh * 4);
  g_frame = (unsigned char*)malloc((size_t)g_sw * g_sh * 4);
  if (!g_img || !g_frame) return 1;
  /* a tela antes do painel abrir */
  if (k_win_shot(0, 0, g_sw, g_sh, g_img) != 0) return 1;
  if (k_gui_panel("Recorte", 0, 0, g_sw, g_sh) != 0) return 1;
  full();
  while (!fim) {
    struct box antes;
    if (pend) {
      t = pend;
      memcpy(ev, pev, sizeof(ev));
      pend = 0;
    } else {
      t = k_gui_event(ev, 1000);
    }
    if (t < 0 || t == EV_CLOSE) break;
    if (t == EV_KEY) {
      if (ev[3] == 27) break;
      if ((ev[3] == '\r' || ev[3] == '\n') && g_on) {
        s = sel_box();
        clip_box(&s);
        if (s.x1 - s.x0 >= 2 && s.y1 - s.y0 >= 2) fim = 1;
      }
      continue;
    }
    if (t == EV_DOWN) {
      if (ev[3] == 2) break; /* botao direito: desiste */
      antes = area_on();
      g_on = 1;
      g_ax = g_bx = ev[1];
      g_ay = g_by = ev[2];
      update(antes);
    } else if (t == EV_DRAG && g_on) {
      /* varios arrastos na fila: so o ultimo vale; o que vier depois (soltar,
       * tecla) fica guardado para a proxima volta */
      for (;;) {
        int t2 = k_gui_event(pev, 0);
        if (t2 == EV_DRAG) {
          memcpy(ev, pev, sizeof(ev));
          continue;
        }
        if (t2 != 0) pend = t2;
        break;
      }
      antes = area_on();
      g_bx = imax(0, imin(g_sw - 1, ev[1]));
      g_by = imax(0, imin(g_sh - 1, ev[2]));
      update(antes);
    } else if (t == EV_UP && g_on) {
      antes = area_on();
      g_bx = imax(0, imin(g_sw - 1, ev[1]));
      g_by = imax(0, imin(g_sh - 1, ev[2]));
      s = sel_box();
      clip_box(&s);
      if (s.x1 - s.x0 >= 3 && s.y1 - s.y0 >= 3) {
        fim = 1;
      } else {
        g_on = 0; /* clique sem arrastar: marca de novo */
        show(antes);
        k_gui_present();
      }
    }
  }
  k_gui_close();
  if (fim) entrega(s);
  return 0;
}
