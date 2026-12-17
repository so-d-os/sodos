/* launcher.c - LAUNCHER.EXE: o menu do botao SODOS (Iniciar) do WIN.
 *
 * Com a secao [Launcher] Enabled=1 em D:\SODOS\WIN.CFG o botao SODOS da
 * barra (e a tecla do Hotkey=, F1 por padrao) abre este painel no lugar do
 * menu interno do WIN:
 *
 *   [foto] Nome do usuario
 *   ( lupa  Pesquisar aplicativos e arquivos )
 *   Fixados                         (Todos os aplicativos >)
 *   [icone] [icone] [icone] [icone] [icone]      ate 3 linhas de 5
 *   ---------------------------------------------------------
 *   Recentes
 *   [ic] arquivo mais novo das pastas do usuario         Agora
 *   ---------------------------------------------------------
 *    Bloquear  |  Reiniciar  |  Desligar
 *
 * Digitar procura programas e arquivos; "Todos os aplicativos" mostra a
 * lista inteira (roda do rato, setas). Enter ou clique abre; Esc volta ou
 * fecha; clique fora fecha. Reiniciar e Desligar pedem um segundo clique.
 * Bloquear cobre a tela com a hora ate um clique ou uma tecla (o SODOS nao
 * tem senha de usuario).
 *
 * D:\SODOS\LAUNCHER.CFG (opcional):
 *   Nome=Fulano de Tal          nome no alto (padrao: USERNAME do ambiente)
 *   Foto=D:\SODOS\EU.ICN        foto redonda (.ICN como os do tema)
 *   Tema=auto | claro | escuro  auto segue o tema do WIN
 *   Fixado=Nome|alvo|ICONE      alvo: programa, .BAT, .LNK, pasta ou arquivo;
 *                               ICONE: NOME.ICN da pasta do tema (sem .ICN)
 *
 * O WIN abre o programa no primeiro clique; depois ele fica parado em
 * k_winlauncher(K_WL_ESPERA) e os cliques seguintes so o acordam. Com
 * Mode=ondemand ele sai depois de CacheTimeout segundos sem uso.
 *
 * Desenho como no WINMENU: tudo num quadro RGBA com alfa (k_gui_transp com
 * vidro fosco), texto TrueType (Inter) pelo video/wfont.c.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <so.h>

#define WFONT_LAST 255   /* Latin-1, como no WINMENU */
#include "../video/wfont.c"

#define EV_DOWN 1
#define EV_KEY 2
#define EV_CLOSE 3
#define EV_WHEEL 6
#define EV_MOVE 8
#define EV_FORA 11
#define KEY_UP 0x101
#define KEY_DOWN 0x102
#define KEY_LEFT 0x103
#define KEY_RIGHT 0x104
#define KEY_PGUP 0x105
#define KEY_PGDN 0x106
#define KEY_HOME 0x107
#define KEY_END 0x108

/* Kernel de 2026-12-15 (build 508): procurados com k_dl_sym. O nome comeca
 * com k_ para o cc passar os argumentos como numa chamada ao kernel. */
static int (*k_wl)(int, int);
static int (*k_odoc)(const char*);
static int (*k_gmenu)(int);

/* ------------------------------------------------------------- dados */

#define NPIN 15
#define NAPP 320
#define NARQ 500
#define NREC 3
#define ALVO 200

struct app {
  char nome[48];
  char alvo[ALVO];
  char icn[16];
};

struct arq {
  char nome[64];
  char path[ALVO];
  unsigned quando;   /* data FAT << 16 | hora FAT */
};

static struct app g_pin[NPIN];
static int g_npin;
static struct app g_app[NAPP];
static int g_napp;
static struct arq g_arq[NARQ];
static int g_narq;
static int g_rec[NREC], g_nrec;

static char g_nome[64];
static char g_foto[ALVO];
static int g_tema_cfg;          /* 0 auto, 1 claro, 2 escuro */
static int g_fonte = 70;        /* Fonte= do LAUNCHER.CFG: % do tamanho de base das letras */
static int g_borda = 15;        /* Borda= do LAUNCHER.CFG: % da forca da borda do painel (0 = sem) */
static int g_larg = 80;         /* Largura= do LAUNCHER.CFG: % da largura de base (720 em 1080) */

/* ------------------------------------------------------------- tela */

static int g_sw, g_sh, g_bar;
static int g_u = 1000;          /* escala: 1000 = 1080 linhas */
static int U(int v) { return v * g_u / 1000; }

static unsigned* g_frame;       /* quadro inteiro do painel (com a sombra) */
static unsigned* g_fundo;       /* sombra + vidro, sem conteudo */
static unsigned* g_base;        /* com conteudo, sem realce */
static int g_fw, g_ph;          /* largura e altura do quadro */
static int g_ry0, g_ry1;        /* recorte de linhas */
static int g_fundo_ok;

/* geometria (coordenadas do quadro) */
static int M, PX0, PY0, PW, PH, PAD;
static int L_head_y, L_av;
static int L_busca_y, L_busca_h;
static int L_tit_y, L_tit_h;
static int L_grid_y, L_cel_w, L_cel_h, L_rows;
static int L_sep1_y, L_rtit_y, L_rec_y, L_rec_h;
static int L_sep2_y, L_foot_y, L_foot_h;
static int L_area_y0, L_area_y1, L_lin_h;

/* cores do tema */
static struct {
  int escuro;
  unsigned bg;
  int bg_a;
  unsigned txt, dim, campo, borda, sep, hov, acc, pill, brilho, aviso;
  int campo_a, hov_a, pill_a, brilho_a, borda_a;
} P;

/* ------------------------------------------------------------- fontes */

struct fonte {
  int ok, px, asc, desc;
  struct wfont_glyph g[256 - 32];
};
static struct fonte F_TIT, F_NOME, F_TXT, F_PEQ, F_INI;
static struct fonte F_HORA, F_DATA;   /* so da tela de bloqueio */
static int g_ttf, g_ttf_u, g_ttf_f, g_hora_ok, g_hora_f;

/* tamanho de letra: v pixels em 1080 linhas, vezes o Fonte= (%) */
static int FP(int v) { return U(v) * g_fonte / 100; }

static void* g_keep[32];
static int g_nkeep, g_nalloc;

static void* f_alloc(uint32_t n) {
  void* p = malloc(n);
  if (++g_nalloc == 2 && p && g_nkeep < 32) g_keep[g_nkeep++] = p;
  return p;
}

static void f_free(void* p) {
  int i;
  for (i = 0; i < g_nkeep; i++)
    if (g_keep[i] == p) return;
  free(p);
}

static unsigned char* le_ttf(const char* nome, int* len) {
  static const char drv[] = "DUC";
  int d;
  for (d = 0; drv[d]; d++) {
    char path[64];
    struct k_direntl e;
    unsigned char* b;
    sprintf(path, "%c:\\SODOS\\FONTS\\%s", drv[d], nome);
    if (k_dir_entry(path, &e) != 0 || e.dir || e.size < 1024 || e.size > 8u * 1024 * 1024) continue;
    b = (unsigned char*)malloc(e.size);
    if (!b) return 0;
    if (k_fread(path, 0, (char*)b, (int)e.size) == (int)e.size) {
      *len = (int)e.size;
      return b;
    }
    free(b);
  }
  return 0;
}

static unsigned char* le_um(const char* a, const char* b, const char* c, int* len) {
  unsigned char* t = le_ttf(a, len);
  if (!t && b) t = le_ttf(b, len);
  if (!t && c) t = le_ttf(c, len);
  return t;
}

static int monta(struct fonte* f, const unsigned char* ttf, int len, int px) {
  int c;
  f->ok = 0;
  if (!ttf) return 0;
  if (px < 8) px = 8;
  g_nalloc = 0;
  if (wfont_build(ttf, len, px, f_alloc, f_free) != 0) return 0;
  for (c = 32; c < 256; c++) f->g[c - 32] = *wfont_glyph((unsigned char)c);
  f->px = px;
  f->asc = wfont_ascent();
  f->desc = wfont_height() - f->asc;
  f->ok = 1;
  return 1;
}

static void fontes(void) {
  int lr = 0, lb = 0;
  unsigned char *reg, *neg;
  if (g_ttf && g_ttf_u == g_u && g_ttf_f == g_fonte) return;
  g_ttf_u = g_u;
  g_ttf_f = g_fonte;
  reg = le_um("INTER.TTF", "ROBOTO.TTF", "DEJAVU.TTF", &lr);
  neg = le_um("INTERBD.TTF", "DEJAVUBD.TTF", 0, &lb);
  if (!neg) {
    neg = reg;
    lb = lr;
  }
  g_ttf = monta(&F_TIT, neg, lb, FP(30)) && monta(&F_NOME, reg, lr, FP(27)) &&
          monta(&F_TXT, reg, lr, FP(21)) && monta(&F_PEQ, reg, lr, FP(18)) &&
          monta(&F_INI, neg, lb, FP(26));
  if (neg != reg) free(neg);
  free(reg);
}

static void fontes_hora(void) {
  int lr = 0, lb = 0;
  unsigned char *reg, *neg;
  if (g_hora_ok && g_hora_f == g_fonte) return;
  g_hora_f = g_fonte;
  reg = le_um("INTER.TTF", "ROBOTO.TTF", "DEJAVU.TTF", &lr);
  neg = le_um("INTERBD.TTF", "DEJAVUBD.TTF", 0, &lb);
  if (!neg) {
    neg = reg;
    lb = lr;
  }
  g_hora_ok = monta(&F_HORA, neg, lb, g_sh * 15 * g_fonte / 10000) &&
              monta(&F_DATA, reg, lr, g_sh * 3 * g_fonte / 10000);
  if (neg != reg) free(neg);
  free(reg);
}

/* CP850 (teclado e arquivos do SODOS) -> Latin-1 (os glifos). */
static const unsigned char cp850_lat1[128] = {
  0xC7, 0xFC, 0xE9, 0xE2, 0xE4, 0xE0, 0xE5, 0xE7, 0xEA, 0xEB, 0xE8, 0xEF, 0xEE, 0xEC, 0xC4, 0xC5,
  0xC9, 0xE6, 0xC6, 0xF4, 0xF6, 0xF2, 0xFB, 0xF9, 0xFF, 0xD6, 0xDC, 0xF8, 0xA3, 0xD8, 0xD7, 0,
  0xE1, 0xED, 0xF3, 0xFA, 0xF1, 0xD1, 0xAA, 0xBA, 0xBF, 0xAE, 0xAC, 0xBD, 0xBC, 0xA1, 0xAB, 0xBB,
  0, 0, 0, 0, 0, 0xC1, 0xC2, 0xC0, 0xA9, 0, 0, 0, 0, 0xA2, 0xA5, 0,
  0, 0, 0, 0, 0, 0, 0xE3, 0xC3, 0, 0, 0, 0, 0, 0, 0, 0xA4,
  0xF0, 0xD0, 0xCA, 0xCB, 0xC8, 0, 0xCD, 0xCE, 0xCF, 0, 0, 0, 0, 0xA6, 0xCC, 0,
  0xD3, 0xDF, 0xD4, 0xD2, 0xF5, 0xD5, 0xB5, 0xFE, 0xDE, 0xDA, 0xDB, 0xD9, 0xFD, 0xDD, 0xAF, 0xB4,
  0xAD, 0xB1, 0, 0xBE, 0xB6, 0xA7, 0xF7, 0xB8, 0xB0, 0xA8, 0xB7, 0xB9, 0xB3, 0xB2, 0, 0xA0,
};

static const struct wfont_glyph* glifo(const struct fonte* f, unsigned char c) {
  if (c >= 0x80) c = cp850_lat1[c - 0x80] ? cp850_lat1[c - 0x80] : '?';
  if (c < 32) c = '?';
  return &f->g[c - 32];
}

static int txt_larg(const struct fonte* f, const char* s, int n) {
  int i, pen = 0;
  for (i = 0; i < n; i++) pen += glifo(f, (unsigned char)s[i])->adv;
  return (pen + 128) >> 8;
}

static int slarg(const struct fonte* f, const char* s) { return txt_larg(f, s, (int)strlen(s)); }

/* linha de base para o texto ficar centrado na altura em cy */
static int base_c(const struct fonte* f, int cy) { return cy + (f->asc - f->desc) / 2; }

/* ------------------------------------------------------------- desenho */

static unsigned* lin(int y) { return g_frame + (size_t)y * g_fw; }

static unsigned pk(unsigned rgb, int a) {
  return ((rgb >> 16) & 0xFFu) | (rgb & 0xFF00u) | ((rgb & 0xFFu) << 16) | ((unsigned)a << 24);
}

static unsigned over1(unsigned v, unsigned rgb, int a) {
  int da = (int)(v >> 24), oa, k;
  unsigned out;
  if (a <= 0) return v;
  if (a >= 255 || !da) return pk(rgb, a >= 255 ? 255 : a);
  oa = a + da * (255 - a) / 255;
  if (oa <= 0) return v;
  out = (unsigned)oa << 24;
  for (k = 0; k < 3; k++) {
    int s = (int)((rgb >> (16 - 8 * k)) & 0xFF), d = (int)((v >> (8 * k)) & 0xFF);
    out |= (unsigned)((s * a + d * da * (255 - a) / 255) / oa) << (8 * k);
  }
  return out;
}

static void px_over(int x, int y, unsigned rgb, int a) {
  unsigned* p;
  if (x < 0 || x >= g_fw || y < g_ry0 || y >= g_ry1 || a <= 0) return;
  p = lin(y) + x;
  *p = over1(*p, rgb, a);
}

static void span_over(int x, int y, int n, unsigned rgb, int a) {
  unsigned *p, in, out;
  int i;
  if (y < g_ry0 || y >= g_ry1 || a <= 0) return;
  if (x < 0) {
    n += x;
    x = 0;
  }
  if (x + n > g_fw) n = g_fw - x;
  if (n <= 0) return;
  p = lin(y) + x;
  in = p[0];
  out = over1(in, rgb, a);
  for (i = 0; i < n; i++) {
    if (p[i] != in) {
      in = p[i];
      out = over1(in, rgb, a);
    }
    p[i] = out;
  }
}

/* como span_over, mas troca o que esta embaixo (o vidro nao soma a sombra) */
static void span_set(int x, int y, int n, unsigned rgb, int a) {
  unsigned *p, v;
  int i;
  if (y < g_ry0 || y >= g_ry1) return;
  if (x < 0) {
    n += x;
    x = 0;
  }
  if (x + n > g_fw) n = g_fw - x;
  if (n <= 0) return;
  p = lin(y) + x;
  v = pk(rgb, a);
  for (i = 0; i < n; i++) p[i] = v;
}

static void rect(int x, int y, int w, int h, unsigned rgb, int a) {
  int j;
  for (j = y; j < y + h; j++) span_over(x, j, w, rgb, a);
}

/* Texto com a linha de base em yb; nenhuma letra passa de x_lim (0 = sem
 * limite). Devolve a largura. */
static int txt(const struct fonte* f, int x, int yb, const char* s, int n, unsigned rgb, int a, int x_lim) {
  int i, pen = x * 256, m_a = -1;
  unsigned m_in = 0, m_out = 0;
  for (i = 0; i < n; i++) {
    const struct wfont_glyph* g = glifo(f, (unsigned char)s[i]);
    int gx = ((pen + 128) >> 8) + g->left, gy = yb - g->top, r, c;
    if (x_lim && gx + g->w > x_lim) break;
    if (g->a)
      for (r = 0; r < g->h; r++) {
        int py = gy + r;
        const unsigned char* mr = g->a + r * g->w;
        unsigned* row;
        if (py < g_ry0 || py >= g_ry1) continue;
        row = lin(py);
        for (c = 0; c < g->w; c++) {
          int m = mr[c], px = gx + c, aa;
          unsigned* p;
          if (!m || px < 0 || px >= g_fw) continue;
          aa = a * m / 255;
          if (aa <= 0) continue;
          p = row + px;
          if (aa != m_a || *p != m_in) {
            m_a = aa;
            m_in = *p;
            m_out = over1(m_in, rgb, aa);
          }
          *p = m_out;
        }
      }
    pen += g->adv;
  }
  return ((pen + 128) >> 8) - x;
}

static int stxt(const struct fonte* f, int x, int yb, const char* s, unsigned rgb, int a, int x_lim) {
  return txt(f, x, yb, s, (int)strlen(s), rgb, a, x_lim);
}

/* Texto que nao cabe ate x_lim termina em "..." */
static void txt_corta(const struct fonte* f, int x, int yb, const char* s, unsigned rgb, int a, int x_lim) {
  int n = (int)strlen(s), w3 = slarg(f, "...");
  if (x + txt_larg(f, s, n) <= x_lim) {
    txt(f, x, yb, s, n, rgb, a, 0);
    return;
  }
  while (n > 0 && x + txt_larg(f, s, n) + w3 > x_lim) n--;
  x += txt(f, x, yb, s, n, rgb, a, 0);
  txt(f, x, yb, "...", 3, rgb, a, 0);
}

/* Cobertura (0..16) do pixel num retangulo de cantos redondos (WINMENU). */
static int rr_cov(int x, int y, int rx, int ry, int w, int h, int r) {
  int cx, cy, sx, sy, n = 0, r8 = r * 8;
  if (r < 1) return x >= rx && y >= ry && x < rx + w && y < ry + h ? 16 : 0;
  if (x < rx || y < ry || x >= rx + w || y >= ry + h) return 0;
  if (x >= rx + r && x < rx + w - r) return 16;
  if (y >= ry + r && y < ry + h - r) return 16;
  cx = (x < rx + r ? rx + r : rx + w - r) * 8;
  cy = (y < ry + r ? ry + r : ry + h - r) * 8;
  {
    int mx = x * 8 + 4 - cx, my = y * 8 + 4 - cy, d2 = mx * mx + my * my;
    if (r8 > 5 && d2 <= (r8 - 5) * (r8 - 5)) return 16;
    if (d2 > (r8 + 5) * (r8 + 5)) return 0;
  }
  for (sy = 0; sy < 4; sy++)
    for (sx = 0; sx < 4; sx++) {
      int dx = x * 8 + sx * 2 + 1 - cx, dy = y * 8 + sy * 2 + 1 - cy;
      if (dx * dx + dy * dy <= r8 * r8) n++;
    }
  return n;
}

/* Retangulo redondo; troca = 1 substitui o que esta embaixo no miolo. */
static void rrect_m(int x, int y, int w, int h, int r, unsigned rgb, int a, int troca) {
  int i, j, j0 = y, j1 = y + h;
  if (w <= 0 || h <= 0) return;
  if (r * 2 > h) r = h / 2;
  if (r * 2 > w) r = w / 2;
  if (j0 < g_ry0) j0 = g_ry0;
  if (j1 > g_ry1) j1 = g_ry1;
  for (j = j0; j < j1; j++) {
    if (r < 1 || (j >= y + r && j < y + h - r)) {
      if (troca) span_set(x, j, w, rgb, a);
      else span_over(x, j, w, rgb, a);
      continue;
    }
    for (i = x; i < x + r; i++) {
      int c = rr_cov(i, j, x, y, w, h, r);
      if (c) px_over(i, j, rgb, a * c / 16);
    }
    if (troca) span_set(x + r, j, w - 2 * r, rgb, a);
    else span_over(x + r, j, w - 2 * r, rgb, a);
    for (i = x + w - r; i < x + w; i++) {
      int c = rr_cov(i, j, x, y, w, h, r);
      if (c) px_over(i, j, rgb, a * c / 16);
    }
  }
}

static void rrect(int x, int y, int w, int h, int r, unsigned rgb, int a) { rrect_m(x, y, w, h, r, rgb, a, 0); }

/* Contorno de 1 px do retangulo redondo. */
static void rframe(int x, int y, int w, int h, int r, unsigned rgb, int a) {
  int i, j;
  if (w < 3 || h < 3) return;
  if (r * 2 > h) r = h / 2;
  if (r * 2 > w) r = w / 2;
  for (j = y; j < y + h; j++) {
    if (j < g_ry0 || j >= g_ry1) continue;
    if (j >= y + r && j < y + h - r && j != y && j != y + h - 1) {
      px_over(x, j, rgb, a);
      px_over(x + w - 1, j, rgb, a);
      continue;
    }
    for (i = x; i < x + r + 1 && i < x + w; i++) {
      int c = rr_cov(i, j, x, y, w, h, r) - rr_cov(i, j, x + 1, y + 1, w - 2, h - 2, r > 0 ? r - 1 : 0);
      if (c > 0) px_over(i, j, rgb, a * c / 16);
    }
    if (j == y || j == y + h - 1) span_over(x + r + 1, j, w - 2 * r - 2, rgb, a);
    for (i = x + w - r - 1; i < x + w; i++) {
      int c;
      if (i < x + r + 1) continue;
      c = rr_cov(i, j, x, y, w, h, r) - rr_cov(i, j, x + 1, y + 1, w - 2, h - 2, r > 0 ? r - 1 : 0);
      if (c > 0) px_over(i, j, rgb, a * c / 16);
    }
  }
}

/* ---- formas vetoriais (lupa, cadeado, reiniciar, desligar, setas) ----
 * Cada pixel do retangulo da forma com 4x4 amostras; as contas em oitavos
 * de pixel (sem raiz quadrada nem trigonometria). */
enum { SH_LUPA, SH_CADEADO, SH_REINICIAR, SH_DESLIGAR, SH_SETA_D, SH_SETA_E };
static int sh_cx, sh_cy, sh_r, sh_t;   /* centro e raio em oitavos, espessura em oitavos */

/* distancia ao quadrado do ponto ao segmento (oitavos) */
static int seg_d2(int px, int py, int ax, int ay, int bx, int by) {
  int dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy, t, qx, qy;
  if (l2 <= 0) {
    qx = px - ax;
    qy = py - ay;
    return qx * qx + qy * qy;
  }
  t = ((px - ax) * dx + (py - ay) * dy);
  if (t < 0) t = 0;
  if (t > l2) t = l2;
  qx = ax + (int)((long long)dx * t / l2) - px;
  qy = ay + (int)((long long)dy * t / l2) - py;
  return qx * qx + qy * qy;
}

static int anel_em(int dx, int dy, int r, int t) {
  int d2 = dx * dx + dy * dy, ro = r + t / 2, ri = r - t / 2;
  return d2 <= ro * ro && d2 >= ri * ri;
}

/* lado do ponto em relacao a reta a->b (sinal) */
static int lado(int px, int py, int ax, int ay, int bx, int by) {
  long long v = (long long)(bx - ax) * (py - ay) - (long long)(by - ay) * (px - ax);
  return v > 0 ? 1 : v < 0 ? -1 : 0;
}

static int sh_dentro(int tipo, int x, int y) {
  int dx = x - sh_cx, dy = y - sh_cy, r = sh_r, t = sh_t, h2 = (t / 2) * (t / 2);
  switch (tipo) {
    case SH_LUPA: {
      int u = dx + dy, v = dx - dy;
      if (anel_em(dx + r / 3, dy + r / 3, r * 2 / 3, t)) return 1;
      return u >= r * 2 / 10 && u <= r * 19 / 10 && v <= t * 7 / 10 && v >= -t * 7 / 10;
    }
    case SH_CADEADO: {
      /* corpo embaixo, arco em cima */
      int bx0 = -r * 8 / 10, bx1 = r * 8 / 10, by0 = 0, by1 = r * 9 / 10;
      int ar = r * 42 / 100, acy = -r * 25 / 100;
      if (dx >= bx0 && dx <= bx1 && dy >= by0 && dy <= by1) {
        /* buraco da chave */
        int kx = dx, ky = dy - r * 4 / 10;
        if (kx * kx + ky * ky <= (t * 6 / 10) * (t * 6 / 10)) return 0;
        return 1;
      }
      if (dy <= acy && anel_em(dx, dy - acy, ar, t)) return 1;
      if (dy > acy - 1 && dy < by0 + 1 && ((dx >= -ar - t / 2 && dx <= -ar + t / 2) || (dx >= ar - t / 2 && dx <= ar + t / 2)))
        return 1;
      return 0;
    }
    case SH_REINICIAR: {
      /* arco de ~300 graus com a abertura em cima a direita e a ponta da
       * seta no fim de cima, apontando para a direita */
      int ax = 0, ay = -r, s = t * 5 / 2;
      if (anel_em(dx, dy, r, t) && !(dx >= 0 && dy < 0 && -dy * 1000 > dx * 577)) return 1;
      if (lado(dx, dy, ax - s / 3, ay - s, ax + s, ay) >= 0 && lado(dx, dy, ax + s, ay, ax - s / 3, ay + s) >= 0 &&
          lado(dx, dy, ax - s / 3, ay + s, ax - s / 3, ay - s) >= 0)
        return 1;
      return 0;
    }
    case SH_DESLIGAR: {
      int adx = dx < 0 ? -dx : dx;
      if (anel_em(dx, dy, r, t) && !(dy < 0 && adx * 10 < -dy * 9)) return 1;
      return seg_d2(dx, dy, 0, -r - t / 3, 0, -r / 6) <= h2;
    }
    case SH_SETA_D:
      return seg_d2(dx, dy, -r / 2, -r, r / 2, 0) <= h2 || seg_d2(dx, dy, r / 2, 0, -r / 2, r) <= h2;
    case SH_SETA_E:
      return seg_d2(dx, dy, r / 2, -r, -r / 2, 0) <= h2 || seg_d2(dx, dy, -r / 2, 0, r / 2, r) <= h2;
  }
  return 0;
}

/* forma com centro (cx, cy) em pixels, raio r e traco t em pixels */
static void forma(int tipo, int cx, int cy, int r, int t, unsigned rgb, int a) {
  int x, y, sx, sy, e = r + t + 2;
  if (t < 1) t = 1;
  sh_cx = cx * 8 + 4;
  sh_cy = cy * 8 + 4;
  sh_r = r * 8;
  sh_t = t * 8;
  for (y = cy - e; y <= cy + e; y++)
    for (x = cx - e; x <= cx + e; x++) {
      int n = 0;
      for (sy = 0; sy < 4; sy++)
        for (sx = 0; sx < 4; sx++)
          if (sh_dentro(tipo, x * 8 + sx * 2 + 1, y * 8 + sy * 2 + 1)) n++;
      if (n) px_over(x, y, rgb, a * n / 16);
    }
}

/* ------------------------------------------------------------- icones */

/* NOME.ICN: "ICN1", u16 w, u16 h, RGBA (como o WIN). Cache por nome,
 * inclusive dos que faltam. */
#define NICN 96
struct icn {
  char nome[16];
  unsigned char* px;
  int w, h, ok;
};
static struct icn g_icn[NICN];
static int g_nicn;
static char g_icn_dir[48];

static int up(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }

static int ieq(const char* a, const char* b) {
  while (*a && *b && up(*a) == up(*b)) {
    a++;
    b++;
  }
  return !*a && !*b;
}

static int ifind(const char* s, const char* q) {
  int i, j;
  if (!q[0]) return 0;
  for (i = 0; s[i]; i++) {
    for (j = 0; q[j] && s[i + j] && up(s[i + j]) == up(q[j]); j++) {}
    if (!q[j]) return i;
  }
  return -1;
}

static int ext_is(const char* s, const char* e) {
  int n = (int)strlen(s), m = (int)strlen(e), i;
  if (n <= m || s[n - m - 1] != '.') return 0;
  for (i = 0; i < m; i++)
    if (up(s[n - m + i]) != up(e[i])) return 0;
  return 1;
}

static unsigned char* le_icn_arq(const char* path, int* w, int* h) {
  struct k_direntl e;
  unsigned char* b;
  if (k_dir_entry(path, &e) != 0 || e.dir || e.size < 9 || e.size > 8 + 256 * 256 * 4) return 0;
  b = (unsigned char*)malloc(e.size);
  if (!b) return 0;
  if (k_fread(path, 0, (char*)b, (int)e.size) != (int)e.size || b[0] != 'I' || b[1] != 'C' || b[2] != 'N' ||
      b[3] != '1') {
    free(b);
    return 0;
  }
  *w = b[4] | (b[5] << 8);
  *h = b[6] | (b[7] << 8);
  if (*w < 1 || *h < 1 || 8 + (unsigned)(*w * *h * 4) > e.size) {
    free(b);
    return 0;
  }
  return b;
}

static struct icn* icn_le(const char* nome) {
  struct icn* e;
  char path[96];
  int i;
  if (!nome || !nome[0] || strlen(nome) > 12) return 0;
  for (i = 0; i < g_nicn; i++)
    if (ieq(g_icn[i].nome, nome)) return g_icn[i].ok ? &g_icn[i] : 0;
  if (g_nicn >= NICN) return 0;
  e = &g_icn[g_nicn++];
  strcpy(e->nome, nome);
  e->ok = 0;
  if (!g_icn_dir[0]) return 0;
  sprintf(path, "%s%s.ICN", g_icn_dir, nome);
  e->px = le_icn_arq(path, &e->w, &e->h);
  if (!e->px) return 0;
  e->ok = 1;
  return e;
}

/* Desenha a imagem RGBA (w x h) reduzida em s x s (media com alfa). redondo:
 * recorta num circulo. */
static void img_desenha(const unsigned char* px, int w, int h, int x, int y, int s, int redondo) {
  int iw, ih, ox, oy, i, j;
  if (w >= h) {
    iw = s;
    ih = h * s / w;
  } else {
    ih = s;
    iw = w * s / h;
  }
  if (redondo) iw = ih = s;   /* a foto preenche o circulo */
  if (iw < 1) iw = 1;
  if (ih < 1) ih = 1;
  ox = x + (s - iw) / 2;
  oy = y + (s - ih) / 2;
  for (j = 0; j < ih; j++) {
    int y0 = j * h / ih, y1 = (j + 1) * h / ih;
    if (oy + j < g_ry0 || oy + j >= g_ry1) continue;
    if (y1 <= y0) y1 = y0 + 1;
    for (i = 0; i < iw; i++) {
      int x0 = i * w / iw, x1 = (i + 1) * w / iw, sx, sy, a, c = 16;
      unsigned ar = 0, ag = 0, ab = 0, aa = 0, n = 0;
      if (x1 <= x0) x1 = x0 + 1;
      for (sy = y0; sy < y1; sy++)
        for (sx = x0; sx < x1; sx++) {
          const unsigned char* p = px + (sy * w + sx) * 4;
          unsigned pa = p[3];
          ar += p[0] * pa;
          ag += p[1] * pa;
          ab += p[2] * pa;
          aa += pa;
          n++;
        }
      if (!aa) continue;
      a = (int)(aa / n);
      if (redondo) c = rr_cov(ox + i, oy + j, ox, oy, iw, ih, iw / 2);
      if (!c) continue;
      px_over(ox + i, oy + j, ((ar / aa) << 16) | ((ag / aa) << 8) | (ab / aa), a * c / 16);
    }
  }
}

/* Quadrado com a inicial (cor pelo nome), quando o tema nao tem o icone. */
static void icone_letra(int x, int y, int s, const char* nome) {
  static const unsigned cores[6] = { 0x2F6FB0, 0x7A4FB0, 0x2E8B57, 0xB06A2F, 0xA8324A, 0x3A8C99 };
  unsigned h = 0;
  char l[2];
  int i;
  for (i = 0; nome[i]; i++) h = h * 31u + (unsigned)up((unsigned char)nome[i]);
  rrect(x, y, s, s, s / 4, cores[h % 6u], 255);
  l[0] = (char)up((unsigned char)nome[0]);
  l[1] = 0;
  txt(&F_INI, x + (s - slarg(&F_INI, l)) / 2, base_c(&F_INI, y + s / 2), l, 1, 0xFFFFFFu, 255, 0);
}

static void icone(int x, int y, int s, const char* icn, const char* nome) {
  struct icn* e = icn_le(icn);
  if (!e) e = icn_le("PROGRAMA");
  if (e && icn && icn[0]) {
    img_desenha(e->px + 8, e->w, e->h, x, y, s, 0);
    return;
  }
  icone_letra(x, y, s, nome);
}

/* icone de um arquivo pela extensao */
static const char* icn_arq(const char* nome) {
  static const char* const img[] = { "PNG", "JPG", "JPEG", "BMP", "GIF", "WEBP", "ICO", "TGA", 0 };
  static const char* const vid[] = { "MP4", "AVI", "MKV", "WEBM", "MOV", "MPG", "MP3", "WAV", "OGG", 0 };
  static const char* const tex[] = { "TXT", "MD", "C", "H", "CFG", "INI", "LOG", "JSON", "CSV", "XML", 0 };
  int i;
  for (i = 0; img[i]; i++)
    if (ext_is(nome, img[i])) return "IMAGEM";
  for (i = 0; vid[i]; i++)
    if (ext_is(nome, vid[i])) return "VIDEO";
  for (i = 0; tex[i]; i++)
    if (ext_is(nome, tex[i])) return "NOTAS";
  return "ARQUIVO";
}

/* ------------------------------------------------------------- tema */

static void tema(void) {
  k_ui_theme_t t;
  int esc = 0, ok;
  memset(&t, 0, sizeof(t));
  ok = k_ui_theme(0, &t) >= 0;
  if (g_tema_cfg == 2) esc = 1;
  else if (g_tema_cfg == 0 && ok) {
    unsigned c = t.panel ? t.panel : t.bg;
    int l = (int)(((c >> 16) & 0xFF) * 3 + ((c >> 8) & 0xFF) * 6 + (c & 0xFF)) / 10;
    esc = l < 110;
  }
  {
    char d[48];
    int i;
    if (ok && t.icons && t.dir[0]) strcpy(d, t.dir);
    else sprintf(d, "D:\\SODOS\\ICONS\\%s\\", esc ? "ESCURO" : "MODERNO");
    if (strcmp(d, g_icn_dir)) {   /* outro tema: os icones lidos nao valem mais */
      for (i = 0; i < g_nicn; i++)
        if (g_icn[i].ok) free(g_icn[i].px);
      g_nicn = 0;
      strcpy(g_icn_dir, d);
    }
  }
  P.escuro = esc;
  if (!esc) {
    P.bg = 0xF3F4F7u;
    P.bg_a = 232;
    P.txt = 0x1B1D22u;
    P.dim = 0x5F6670u;
    P.campo = 0xFFFFFFu;
    P.campo_a = 150;
    P.borda = 0xC3C8D0u;
    P.borda_a = 255;
    P.sep = 0xD3D7DDu;
    P.hov = 0x000000u;
    P.hov_a = 16;
    P.acc = 0x2F80D0u;
    P.pill = 0xFFFFFFu;
    P.pill_a = 170;
    P.brilho = 0xFFFFFFu;
    P.brilho_a = 200;
    P.aviso = 0xC0392Bu;
  } else {
    P.bg = 0x1A202Bu;
    P.bg_a = 228;
    P.txt = 0xF1F5F9u;
    P.dim = 0x9AA8B8u;
    P.campo = 0x000000u;
    P.campo_a = 70;
    P.borda = 0x3A4A5Eu;
    P.borda_a = 255;
    P.sep = 0x334155u;
    P.hov = 0xFFFFFFu;
    P.hov_a = 22;
    P.acc = 0x4FA9E6u;
    P.pill = 0xFFFFFFu;
    P.pill_a = 16;
    P.brilho = 0xFFFFFFu;
    P.brilho_a = 40;
    P.aviso = 0xFF6B5Bu;
  }
}

/* ------------------------------------------------------------- config */

static void copia(char* d, int max, const char* s, int n) {
  int i = 0;
  while (i < n && i < max - 1) {
    d[i] = s[i];
    i++;
  }
  d[i] = 0;
}

/* Fixado=Nome|alvo|ICONE */
static void fixa(const char* s, int n) {
  struct app* p;
  int a = 0, b;
  if (g_npin >= NPIN) return;
  p = &g_pin[g_npin];
  memset(p, 0, sizeof(*p));
  for (b = a; b < n && s[b] != '|'; b++) {}
  copia(p->nome, (int)sizeof(p->nome), s + a, b - a);
  if (b >= n) return;
  a = b + 1;
  for (b = a; b < n && s[b] != '|'; b++) {}
  copia(p->alvo, ALVO, s + a, b - a);
  if (b < n) copia(p->icn, (int)sizeof(p->icn), s + b + 1, n - b - 1);
  if (p->nome[0] && p->alvo[0]) g_npin++;
}

static int existe(const char* alvo) {
  struct k_direntl e;
  char p[ALVO];
  int n = (int)strlen(alvo);
  if (n < 3 || alvo[1] != ':') return 1;   /* COMMAND.EXE e afins: o WIN acha */
  strcpy(p, alvo);
  if (n > 3 && p[n - 1] == '\\') p[n - 1] = 0;
  return k_dir_entry(p, &e) == 0;
}

static const char* const pin_padrao[] = {
  "Arquivos|D:\\EXPLORER.EXE|EXPLORER",
  "Navegador|D:\\USER\\DEFAULT\\DESKTOP\\Firefox.lnk|FIREFOX",
  "Terminal|COMMAND.EXE|CMD",
  "Configura\x87\xE4" "es|D:\\VIDEOCFG.EXE|CONFIG",
  "Editor|D:\\NOTEPAD.EXE|NOTAS",
  "Fotos|D:\\USER\\DEFAULT\\IMAGES\\|IMAGEM",
  "V\xA1" "deos|D:\\USER\\DEFAULT\\VIDEOS\\|VIDEO",
  "Gerenciador|D:\\TASKMGR.EXE|GERENC",
  "Temas|D:\\TEMAS.EXE|TEMAS",
  "Monitor|D:\\TOP.EXE|TOP",
  0
};

static void le_cfg(void) {
  static char b[4096];
  int n, i = 0, k;
  g_npin = 0;
  g_nome[0] = 0;
  g_foto[0] = 0;
  g_tema_cfg = 0;
  g_fonte = 70;
  g_larg = 80;
  g_borda = 15;
  n = k_fread("D:\\SODOS\\LAUNCHER.CFG", 0, b, (int)sizeof(b) - 1);
  if (n < 0) n = 0;
  b[n] = 0;
  while (i < n) {
    int a, e, eq, v;
    while (i < n && (b[i] == '\r' || b[i] == '\n')) i++;
    a = i;
    while (i < n && b[i] != '\r' && b[i] != '\n') i++;
    e = i;
    while (a < e && (b[a] == ' ' || b[a] == '\t')) a++;
    while (e > a && (b[e - 1] == ' ' || b[e - 1] == '\t')) e--;
    if (a >= e || b[a] == ';' || b[a] == '#' || b[a] == '[') continue;
    for (eq = a; eq < e && b[eq] != '='; eq++) {}
    if (eq >= e) continue;
    v = eq + 1;
    while (v < e && (b[v] == ' ' || b[v] == '\t')) v++;
    {
      char chave[16];
      int kn = eq - a;
      while (kn > 0 && (b[a + kn - 1] == ' ' || b[a + kn - 1] == '\t')) kn--;
      copia(chave, (int)sizeof(chave), b + a, kn);
      if (ieq(chave, "Nome")) copia(g_nome, (int)sizeof(g_nome), b + v, e - v);
      else if (ieq(chave, "Foto")) copia(g_foto, ALVO, b + v, e - v);
      else if (ieq(chave, "Fonte")) {
        g_fonte = atoi(b + v);
        if (g_fonte < 25) g_fonte = 25;
        if (g_fonte > 150) g_fonte = 150;
      } else if (ieq(chave, "Borda")) {
        g_borda = atoi(b + v);
        if (g_borda < 0) g_borda = 0;
        if (g_borda > 100) g_borda = 100;
      } else if (ieq(chave, "Largura")) {
        g_larg = atoi(b + v);
        if (g_larg < 50) g_larg = 50;
        if (g_larg > 150) g_larg = 150;
      } else if (ieq(chave, "Tema")) g_tema_cfg = up(b[v]) == 'C' ? 1 : up(b[v]) == 'E' ? 2 : 0;
      else if (ieq(chave, "Fixado")) fixa(b + v, e - v);
    }
  }
  if (!g_npin)
    for (k = 0; pin_padrao[k]; k++) fixa(pin_padrao[k], (int)strlen(pin_padrao[k]));
  /* so os que existem neste disco */
  for (i = k = 0; i < g_npin; i++)
    if (existe(g_pin[i].alvo)) g_pin[k++] = g_pin[i];
  g_npin = k;
  if (!g_nome[0] && k_getenv("USERNAME", g_nome, (int)sizeof(g_nome)) <= 0 &&
      k_getenv("USER", g_nome, (int)sizeof(g_nome)) <= 0)
    strcpy(g_nome, "SODOS");
}

/* ------------------------------------------------------------- programas */

/* Nome 8.3 todo em maiusculas ("EXPLORER") vira "Explorer". */
static void bonito(char* s) {
  int i;
  for (i = 0; s[i]; i++)
    if (s[i] >= 'a' && s[i] <= 'z') return;
  for (i = 1; s[i]; i++)
    if (s[i] >= 'A' && s[i] <= 'Z') s[i] = (char)(s[i] + 32);
}

/* programas de linha de comando, testes e pecas do proprio WIN */
static const char* const fora_lista[] = {
  "WINMENU", "WINTAB", "DISKSYNC", "LAUNCHER", "MEMAVISO", "GUARDIAN", "LINK", "CC", "MAKE", "BAT", "GIT",
  "CURL", "WGET", "UNTAR", "XCOPY", "TROCA", "KUSER", "MKTHUMB", "PCILS", "GPTLS", "WSL", "CRASHT", "SIGT64",
  "SOCKT", "FAT32T", "SEH32", "TESTF", "TESTKERNEL", "EXPLTEST", "GITTEST", "SMPT", "XHELLO", "MSGBOXW",
  "HTTPD", "HTTPS", "PONTE", "DORME", "AGENT", "SODOSPAR", "INSTCHRM", "GPUACDRM", "GPURSI", "GPUTESTE",
  "GPUJAN", "HDAVERB", "SOMDIAG", "TGLIB", "TTERM", "FFLAUNCH", "SPART", "AUTOCLIQ", "LINKEXT", "RECORTE",
  "TEMAAPL", "FONTADV", 0
};

/* icone do tema para um programa sem o mesmo nome */
static const char* const apelido[] = {
  "NOTEPAD", "NOTAS", "TASKMGR", "GERENC", "COMMAND", "CMD", "VIDPLAY", "VIDEO", "BROWSER", "NAVEGA",
  "WEBCAMV", "CAMERA", "WIFI", "REDE", "MENUCFG", "MENU", "TELAS", "TELA", "PLAY", "SOM", "AIPANEL", "ACAO",
  "WIDGETS", "DESIGN", "COBRA", "JOGOS", "WINRAR", "ARQ", "7ZIP", "ARQ", 0
};

static int na_lista(const char* nome) {
  int i;
  if (ifind(nome, "HELLO") == 0) return 1;
  for (i = 0; fora_lista[i]; i++)
    if (ieq(nome, fora_lista[i])) return 1;
  return 0;
}

static void icn_de(const char* nome, char* icn) {
  int i;
  for (i = 0; apelido[i]; i += 2)
    if (ieq(nome, apelido[i])) {
      strcpy(icn, apelido[i + 1]);
      return;
    }
  for (i = 0; nome[i] && i < 8; i++) icn[i] = (char)up((unsigned char)nome[i]);
  icn[i] = 0;
}

static void app_poe(const char* nome0, const char* path) {
  struct app* p;
  char nome[48];
  int k;
  if (g_napp >= NAPP || strlen(path) >= ALVO) return;
  copia(nome, (int)sizeof(nome), nome0, (int)strlen(nome0));
  if (na_lista(nome)) return;
  for (k = 0; k < g_napp; k++)
    if (ieq(g_app[k].nome, nome) || ieq(g_app[k].alvo, path)) return;
  p = &g_app[g_napp++];
  icn_de(nome, p->icn);
  strcpy(p->alvo, path);
  bonito(nome);
  strcpy(p->nome, nome);
}

static void coleta_progs(const char* dir, int lnk) {
  struct k_direntl* e;
  int n, i;
  e = (struct k_direntl*)malloc(sizeof(struct k_direntl) * 256);
  if (!e) return;
  n = k_dir_long(dir, e, 256);
  for (i = 0; i < n; i++) {
    char nome[48], path[ALVO];
    int len = (int)strlen(e[i].name);
    if (e[i].dir) continue;
    if (!(ext_is(e[i].name, "EXE") || (lnk && ext_is(e[i].name, "LNK")))) continue;
    if (len - 4 <= 0 || len - 4 >= (int)sizeof(nome)) continue;
    copia(nome, (int)sizeof(nome), e[i].name, len - 4);
    if ((int)(strlen(dir) + len + 2) >= ALVO) continue;
    sprintf(path, "%s%s%s", dir, dir[strlen(dir) - 1] == '\\' ? "" : "\\", e[i].name);
    app_poe(nome, path);
  }
  free(e);
}

static int nome_cmp(const char* a, const char* b) {
  while (*a && up((unsigned char)*a) == up((unsigned char)*b)) {
    a++;
    b++;
  }
  return up((unsigned char)*a) - up((unsigned char)*b);
}

static void coleta_apps(void) {
  int i, j;
  g_napp = 0;
  coleta_progs("D:\\USER\\DEFAULT\\DESKTOP", 1);
  coleta_progs("D:\\SODOS\\SYSTEM\\APPS", 1);
  coleta_progs("D:\\SODOS", 0);
  coleta_progs("D:\\", 0);
  /* ordem alfabetica (insercao) */
  for (i = 1; i < g_napp; i++) {
    struct app t = g_app[i];
    for (j = i; j > 0 && nome_cmp(g_app[j - 1].nome, t.nome) > 0; j--) g_app[j] = g_app[j - 1];
    g_app[j] = t;
  }
}

/* ------------------------------------------------------------- arquivos */

static int arq_mostra(const char* nome) {
  static const char* const nao[] = { "LNK", "THM", "EXE", "BAT", "DLL", "SYS", "TMP", "SAV", "ICN", 0 };
  int i;
  if (nome[0] == '.' || nome[0] == '~') return 0;
  for (i = 0; nao[i]; i++)
    if (ext_is(nome, nao[i])) return 0;
  return 1;
}

static void coleta_arq_pasta(const char* dir) {
  struct k_direntl* e;
  int n, i;
  e = (struct k_direntl*)malloc(sizeof(struct k_direntl) * 256);
  if (!e) return;
  n = k_dir_long(dir, e, 256);
  for (i = 0; i < n && g_narq < NARQ; i++) {
    struct arq* a;
    if (e[i].dir || !arq_mostra(e[i].name)) continue;
    if ((int)(strlen(dir) + strlen(e[i].name) + 2) >= ALVO) continue;
    a = &g_arq[g_narq++];
    copia(a->nome, (int)sizeof(a->nome), e[i].name, (int)strlen(e[i].name));
    sprintf(a->path, "%s\\%s", dir, e[i].name);
    a->quando = ((unsigned)e[i].date << 16) | e[i].time;
  }
  free(e);
}

static void coleta_arqs(void) {
  int i, j;
  g_narq = 0;
  coleta_arq_pasta("D:\\USER\\DEFAULT\\DESKTOP");
  coleta_arq_pasta("D:\\USER\\DEFAULT\\DOCUMENTS");
  coleta_arq_pasta("D:\\USER\\DEFAULT\\DOWNLOADS");
  coleta_arq_pasta("D:\\USER\\DEFAULT\\IMAGES");
  coleta_arq_pasta("D:\\USER\\DEFAULT\\VIDEOS");
  /* os NREC mais novos */
  g_nrec = 0;
  for (i = 0; i < g_narq; i++) {
    for (j = g_nrec; j > 0 && g_arq[g_rec[j - 1]].quando < g_arq[i].quando; j--)
      if (j < NREC) g_rec[j] = g_rec[j - 1];
    if (j < NREC) {
      g_rec[j] = i;
      if (g_nrec < NREC) g_nrec++;
    }
  }
}

/* dias desde 1970-01-01 (data civil) */
static int dias(int y, int m, int d) {
  int era, yoe, doy, doe;
  y -= m <= 2;
  era = (y >= 0 ? y : y - 399) / 400;
  yoe = y - era * 400;
  doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

/* agora em minutos, no relogio do CMOS: o mesmo do relogio da barra e o que
 * o FAT grava nos arquivos (fat_now), entao sem somar fuso */
static int agora_min(int* dia) {
  int dt = k_date(), tm = k_time(), m;
  if (dt <= 0 || tm < 0) return -1;
  m = dias(dt / 10000, dt / 100 % 100, dt % 100) * 1440 + (tm / 10000) * 60 + tm / 100 % 100;
  if (dia) *dia = m / 1440;
  return m;
}

static void quando_txt(unsigned q, char* out) {
  int fd = (int)(q >> 16), ft = (int)(q & 0xFFFF);
  int y = 1980 + (fd >> 9), mo = (fd >> 5) & 15, d = fd & 31, h = ft >> 11, mi = (ft >> 5) & 63;
  int hoje, agora = agora_min(&hoje), qd, qm, dif;
  if (mo < 1 || mo > 12 || d < 1) {
    out[0] = 0;
    return;
  }
  qd = dias(y, mo, d);
  qm = qd * 1440 + h * 60 + mi;
  if (agora < 0) {
    sprintf(out, "%02d/%02d/%04d", d, mo, y);
    return;
  }
  dif = agora - qm;
  if (dif < 1) strcpy(out, "Agora");
  else if (dif < 60) sprintf(out, "H\xA0 %d min", dif);
  else if (qd == hoje) sprintf(out, "H\xA0 %d h", dif / 60);
  else if (qd == hoje - 1) strcpy(out, "Ontem");
  else if (qd > hoje - 7) sprintf(out, "H\xA0 %d dias", hoje - qd);
  else sprintf(out, "%02d/%02d/%04d", d, mo, y);
}

/* ------------------------------------------------------------- zonas */

enum { Z_PIN = 1, Z_TODOS, Z_VOLTAR, Z_REC, Z_APP, Z_RES_APP, Z_RES_ARQ, Z_BLOQ, Z_REIN, Z_DESL };
struct zona {
  int x, y, w, h, r, tipo, idx;
};
#define ZMAX 96
static struct zona g_z[ZMAX];
static int g_nz;

static void zona(int x, int y, int w, int h, int r, int tipo, int idx) {
  if (g_nz >= ZMAX) return;
  g_z[g_nz].x = x;
  g_z[g_nz].y = y;
  g_z[g_nz].w = w;
  g_z[g_nz].h = h;
  g_z[g_nz].r = r;
  g_z[g_nz].tipo = tipo;
  g_z[g_nz].idx = idx;
  g_nz++;
}

static int zona_de(int tipo, int idx) {
  int i;
  for (i = 0; i < g_nz; i++)
    if (g_z[i].tipo == tipo && g_z[i].idx == idx) return i;
  return -1;
}

static int zona_em(int x, int y) {
  int i;
  for (i = 0; i < g_nz; i++)
    if (x >= g_z[i].x && y >= g_z[i].y && x < g_z[i].x + g_z[i].w && y < g_z[i].y + g_z[i].h) return i;
  return -1;
}

/* ------------------------------------------------------------- estado */

enum { V_INICIO, V_TODOS, V_BUSCA };
static int g_vista;
static char g_q[64];
static int g_nq;
static int g_rol;                       /* primeira linha da lista de todos */
static int g_hot_t, g_hot_i;            /* zona sob o rato (tipo, idx); tipo 0 = nenhuma */
static int g_sel_t, g_sel_i;            /* zona do teclado */
static int g_conf;                      /* Z_REIN / Z_DESL esperando o segundo clique */
static int g_res_app[12], g_nres_app;
static int g_res_arq[12], g_nres_arq;

/* ------------------------------------------------------------- geometria */

static void geometria(void) {
  int rows = (g_npin + 4) / 5;
  if (rows < 1) rows = 1;
  if (rows > 3) rows = 3;
  M = U(22);
  PAD = U(36);
  PW = U(720) * g_larg / 100;
  PX0 = M;
  PY0 = M;
  L_av = U(60);
  L_head_y = PY0 + U(26);
  L_busca_y = L_head_y + L_av + U(18);
  L_busca_h = U(54);
  L_tit_y = L_busca_y + L_busca_h + U(24);
  L_tit_h = U(46);
  L_grid_y = L_tit_y + L_tit_h + U(8);
  L_cel_w = (PW - 2 * PAD) / 5;
  L_cel_h = U(132);
  L_rows = rows;
  L_sep1_y = L_grid_y + rows * L_cel_h + U(12);
  L_rtit_y = L_sep1_y + U(14);
  L_rec_y = L_rtit_y + L_tit_h + U(2);
  L_rec_h = U(52);
  L_sep2_y = L_rec_y + NREC * L_rec_h + U(12);
  L_foot_y = L_sep2_y + U(4);
  L_foot_h = U(70);
  PH = L_foot_y + L_foot_h + U(8) - PY0;
  L_area_y0 = L_tit_y + L_tit_h + U(6);
  L_area_y1 = L_sep2_y - U(6);
  L_lin_h = U(54);
  g_fw = PW + 2 * M;
  g_ph = PH + 2 * M;
}

/* ------------------------------------------------------------- pintura */

/* Sombra e vidro: so mudam com a geometria e o tema (g_fundo). */
static void fundo(void) {
  int k, r = U(20), n = 7;
  size_t tam = (size_t)g_fw * g_ph;
  g_ry0 = 0;
  g_ry1 = g_ph;
  memset(g_frame, 0, tam * 4);
  for (k = n; k >= 1; k--) {
    int s = M * k / n;
    rrect(PX0 - s, PY0 - s + U(6), PW + 2 * s, PH + 2 * s - U(6), r + s, 0x000000u, P.escuro ? 14 : 9);
  }
  rrect_m(PX0, PY0, PW, PH, r, P.bg, P.bg_a, 1);
  if (g_borda > 0) {
    rframe(PX0, PY0, PW, PH, r, P.escuro ? 0x55657Au : 0x9AA3AFu, (P.escuro ? 200 : 150) * g_borda / 100);
    rframe(PX0 + 1, PY0 + 1, PW - 2, PH - 2, r - 1, P.brilho, P.brilho_a * g_borda / 100);
  }
  memcpy(g_fundo, g_frame, tam * 4);
  g_fundo_ok = 1;
}

static void separador(int y) {
  span_over(PX0 + PAD, y, PW - 2 * PAD, P.sep, 255);
}

static void cabecalho(void) {
  int nw = slarg(&F_NOME, g_nome), gw = L_av + U(18) + nw, x0 = PX0 + PW - PAD - gw, y = L_head_y;
  int cy = y + L_av / 2;
  if (x0 < PX0 + PAD) x0 = PX0 + PAD;
  /* foto: .ICN redondo, senao as iniciais num circulo */
  {
    int w, h;
    unsigned char* f = g_foto[0] ? le_icn_arq(g_foto, &w, &h) : 0;
    rrect(x0 - 2, y - 2, L_av + 4, L_av + 4, L_av / 2 + 2, P.escuro ? 0x000000u : 0xFFFFFFu, 200);
    if (f) {
      img_desenha(f + 8, w, h, x0, y, L_av, 1);
      free(f);
    } else {
      char ini[3];
      int i, n = 0;
      ini[n++] = (char)up((unsigned char)g_nome[0]);
      for (i = 1; g_nome[i] && n < 2; i++)
        if (g_nome[i - 1] == ' ' && g_nome[i] != ' ') ini[n++] = (char)up((unsigned char)g_nome[i]);
      ini[n] = 0;
      rrect(x0, y, L_av, L_av, L_av / 2, P.acc, 255);
      txt(&F_INI, x0 + (L_av - txt_larg(&F_INI, ini, n)) / 2, base_c(&F_INI, cy), ini, n, 0xFFFFFFu, 255, 0);
    }
  }
  txt_corta(&F_NOME, x0 + L_av + U(18), base_c(&F_NOME, cy), g_nome, P.txt, 255, PX0 + PW - PAD);
}

static void caixa_busca(void) {
  int x = PX0 + PAD, w = PW - 2 * PAD, y = L_busca_y, h = L_busca_h, cy = y + h / 2;
  int lx = x + U(32), tx = x + U(60);
  rrect(x, y, w, h, h / 2, P.campo, P.campo_a);
  rframe(x, y, w, h, h / 2, g_nq ? P.acc : P.borda, P.borda_a);
  if (g_nq) rframe(x + 1, y + 1, w - 2, h - 2, h / 2 - 1, P.acc, 120);
  forma(SH_LUPA, lx, cy, U(11), U(2) < 2 ? 2 : U(2), P.txt, 230);
  if (g_nq) {
    int ini = 0, tw, fim = x + w - U(28);
    while (ini < g_nq && tx + txt_larg(&F_TXT, g_q + ini, g_nq - ini) > fim) ini++;
    tw = txt(&F_TXT, tx, base_c(&F_TXT, cy), g_q + ini, g_nq - ini, P.txt, 255, 0);
    rect(tx + tw + U(3), cy - F_TXT.asc * 6 / 10, U(2) < 2 ? 2 : U(2), F_TXT.asc * 12 / 10, P.acc, 255);
  } else {
    rect(tx - U(2), cy - F_TXT.asc * 6 / 10, U(2) < 2 ? 2 : U(2), F_TXT.asc * 12 / 10, P.acc, 200);
    stxt(&F_TXT, tx + U(6), base_c(&F_TXT, cy), "Pesquisar aplicativos e arquivos", P.dim, 255, x + w - U(20));
  }
}

static void titulo(const char* s, int y) {
  stxt(&F_TIT, PX0 + PAD, base_c(&F_TIT, y + L_tit_h / 2), s, P.txt, 255, 0);
}

/* Botao redondo com texto e seta (dir 1 >, -1 <) junto a direita xr. */
static void pilula(const char* s, int dir, int xr, int cy, int tipo) {
  int h = U(40), tw = slarg(&F_PEQ, s), w = tw + U(56), x = xr - w, y = cy - h / 2, sr = U(5);
  rrect(x, y, w, h, h / 2, P.pill, P.pill_a);
  rframe(x, y, w, h, h / 2, P.borda, 230);
  if (dir > 0) {
    stxt(&F_PEQ, x + U(20), base_c(&F_PEQ, cy), s, P.txt, 255, 0);
    forma(SH_SETA_D, x + w - U(22), cy, sr, U(2) < 2 ? 2 : U(2), P.txt, 255);
  } else {
    forma(SH_SETA_E, x + U(22), cy, sr, U(2) < 2 ? 2 : U(2), P.txt, 255);
    stxt(&F_PEQ, x + U(36), base_c(&F_PEQ, cy), s, P.txt, 255, 0);
  }
  zona(x, y, w, h, h / 2, tipo, 0);
}

static void grade_fixados(void) {
  int i, is = U(64);
  for (i = 0; i < g_npin && i < L_rows * 5; i++) {
    const struct app* p = &g_pin[i];
    int cx = PX0 + PAD + (i % 5) * L_cel_w, cy = L_grid_y + (i / 5) * L_cel_h;
    int lw = slarg(&F_TXT, p->nome), lx = cx + (L_cel_w - lw) / 2;
    icone(cx + (L_cel_w - is) / 2, cy + U(14), is, p->icn, p->nome);
    if (lw > L_cel_w - U(8)) lx = cx + U(4);
    txt_corta(&F_TXT, lx, cy + U(14) + is + U(14) + F_TXT.asc, p->nome, P.txt, 255, cx + L_cel_w - U(4));
    zona(cx + U(4), cy + U(2), L_cel_w - U(8), L_cel_h - U(4), U(14), Z_PIN, i);
  }
  if (!g_npin)
    stxt(&F_TXT, PX0 + PAD, L_grid_y + U(40), "Nenhum programa fixado (D:\\SODOS\\LAUNCHER.CFG)", P.dim, 255, 0);
}

/* linha de arquivo: icone, nome e (a direita) a data ou a pasta */
static void linha_arq(const struct arq* a, int y, int h, int tipo, int idx, int pasta) {
  int x = PX0 + PAD - U(10), w = PW - 2 * PAD + U(20), is = U(34), cy = y + h / 2, dw;
  char d[ALVO];
  if (pasta) {
    int k;
    strcpy(d, a->path);
    for (k = (int)strlen(d); k > 0 && d[k - 1] != '\\'; k--) {}
    if (k > 0) d[k - 1] = 0;
    if (strlen(d) > 3 && ifind(d, "D:\\USER\\DEFAULT\\") == 0) memmove(d, d + 16, strlen(d + 16) + 1);
  } else {
    quando_txt(a->quando, d);
  }
  dw = slarg(&F_PEQ, d);
  icone(x + U(12), cy - is / 2, is, icn_arq(a->nome), a->nome);
  stxt(&F_PEQ, x + w - U(12) - dw, base_c(&F_PEQ, cy), d, P.dim, 255, 0);
  txt_corta(&F_TXT, x + U(12) + is + U(20), base_c(&F_TXT, cy), a->nome, P.txt, 255, x + w - U(12) - dw - U(20));
  zona(x, y + U(2), w, h - U(4), U(10), tipo, idx);
}

/* linha de programa: icone e nome */
static void linha_app(const struct app* p, int y, int h, int tipo, int idx) {
  int x = PX0 + PAD - U(10), w = PW - 2 * PAD + U(20), is = U(36), cy = y + h / 2;
  icone(x + U(12), cy - is / 2, is, p->icn, p->nome);
  txt_corta(&F_TXT, x + U(12) + is + U(20), base_c(&F_TXT, cy), p->nome, P.txt, 255, x + w - U(12));
  zona(x, y + U(2), w, h - U(4), U(10), tipo, idx);
}

static void recentes(void) {
  int i;
  titulo("Recentes", L_rtit_y);
  for (i = 0; i < g_nrec; i++) {
    linha_arq(&g_arq[g_rec[i]], L_rec_y + i * L_rec_h, L_rec_h, Z_REC, i, 0);
    if (i + 1 < g_nrec) separador(L_rec_y + (i + 1) * L_rec_h);
  }
  if (!g_nrec) stxt(&F_TXT, PX0 + PAD, base_c(&F_TXT, L_rec_y + L_rec_h / 2), "Nenhum arquivo recente", P.dim, 255, 0);
}

static void rodape(void) {
  static const char* const rot[3] = { "Bloquear", "Reiniciar", "Desligar" };
  static const int tipo[3] = { Z_BLOQ, Z_REIN, Z_DESL };
  static const int sh[3] = { SH_CADEADO, SH_REINICIAR, SH_DESLIGAR };
  int i, x0 = PX0 + PAD - U(10), cw = (PW - 2 * PAD + U(20)) / 3, cy = L_foot_y + L_foot_h / 2;
  int ir = U(12), it = U(2) < 2 ? 2 : U(2);
  for (i = 0; i < 3; i++) {
    const char* s = rot[i];
    unsigned cor = P.txt;
    int tw, gw, gx;
    if (g_conf == tipo[i]) {
      s = tipo[i] == Z_REIN ? "Reiniciar agora?" : "Desligar agora?";
      cor = P.aviso;
    }
    tw = slarg(&F_TXT, s);
    gw = ir * 2 + U(16) + tw;
    gx = x0 + i * cw + (cw - gw) / 2;
    forma(sh[i], gx + ir, cy, ir, it, cor, 255);
    stxt(&F_TXT, gx + ir * 2 + U(16), base_c(&F_TXT, cy), s, cor, 255, 0);
    if (i > 0) rect(x0 + i * cw, cy - L_foot_h / 4, U(1) < 1 ? 1 : U(1), L_foot_h / 2, P.sep, 255);
    zona(x0 + i * cw + U(6), L_foot_y + U(6), cw - U(12), L_foot_h - U(12), U(12), tipo[i], 0);
  }
}

static int lista_cabe(void) { return (L_area_y1 - L_area_y0) / L_lin_h; }

static void vista_todos(void) {
  int i, n = lista_cabe(), y = L_area_y0;
  titulo("Todos os aplicativos", L_tit_y);
  pilula("Voltar", -1, PX0 + PW - PAD, L_tit_y + L_tit_h / 2, Z_VOLTAR);
  if (g_rol > g_napp - n) g_rol = g_napp - n;
  if (g_rol < 0) g_rol = 0;
  for (i = g_rol; i < g_napp && i < g_rol + n; i++, y += L_lin_h) linha_app(&g_app[i], y, L_lin_h, Z_APP, i);
  /* barra de rolagem */
  if (g_napp > n) {
    int ah = n * L_lin_h, bh = ah * n / g_napp, by = L_area_y0 + (ah - bh) * g_rol / (g_napp - n);
    int bx = PX0 + PW - U(14);
    if (bh < U(30)) bh = U(30);
    rrect(bx, L_area_y0, U(5), ah, U(3), P.sep, 160);
    rrect(bx, by, U(5), bh, U(3), P.dim, 220);
  }
}

/* resultados da busca */
static void busca(void) {
  int i, j, pos[NAPP], ord[NAPP], n = 0, cap, ca, cf;
  g_nres_app = g_nres_arq = 0;
  for (i = 0; i < g_napp; i++) {
    int p = ifind(g_app[i].nome, g_q);
    if (p < 0) continue;
    pos[n] = p == 0 ? 0 : 1;
    ord[n] = i;
    n++;
  }
  /* comeca com o texto antes; dentro disso a ordem alfabetica ja vem */
  for (i = 1; i < n; i++) {
    int pp = pos[i], oo = ord[i];
    for (j = i; j > 0 && pos[j - 1] > pp; j--) {
      pos[j] = pos[j - 1];
      ord[j] = ord[j - 1];
    }
    pos[j] = pp;
    ord[j] = oo;
  }
  cap = (L_sep2_y - U(6) - L_tit_y - 2 * U(34)) / L_rec_h;
  if (cap > 12) cap = 12;
  {
    int nf = 0;
    for (i = 0; i < g_narq; i++)
      if (ifind(g_arq[i].nome, g_q) >= 0) nf++;
    cf = nf < cap / 3 ? nf : cap / 3;
    ca = n < cap - cf ? n : cap - cf;
    cf = nf < cap - ca ? nf : cap - ca;
  }
  for (i = 0; i < ca; i++) g_res_app[g_nres_app++] = ord[i];
  for (i = 0; i < g_narq && g_nres_arq < cf; i++)
    if (ifind(g_arq[i].nome, g_q) >= 0) g_res_arq[g_nres_arq++] = i;
}

static void vista_busca(void) {
  int y = L_tit_y, i, sh = U(34);
  if (!g_nres_app && !g_nres_arq) {
    char m[96];
    sprintf(m, "Nada encontrado para \"%s\"", g_q);
    txt_corta(&F_TXT, PX0 + PAD, base_c(&F_TXT, y + U(30)), m, P.dim, 255, PX0 + PW - PAD);
    return;
  }
  if (g_nres_app) {
    stxt(&F_PEQ, PX0 + PAD, base_c(&F_PEQ, y + sh / 2), "Aplicativos", P.dim, 255, 0);
    y += sh;
    for (i = 0; i < g_nres_app; i++, y += L_rec_h) linha_app(&g_app[g_res_app[i]], y, L_rec_h, Z_RES_APP, i);
  }
  if (g_nres_arq) {
    stxt(&F_PEQ, PX0 + PAD, base_c(&F_PEQ, y + sh / 2), "Arquivos", P.dim, 255, 0);
    y += sh;
    for (i = 0; i < g_nres_arq; i++, y += L_rec_h) linha_arq(&g_arq[g_res_arq[i]], y, L_rec_h, Z_RES_ARQ, i, 1);
  }
}

/* realce de uma zona por cima do conteudo */
static void realce(int z) {
  struct zona* q = &g_z[z];
  int sel = q->tipo == g_sel_t && q->idx == g_sel_i, hot = q->tipo == g_hot_t && q->idx == g_hot_i;
  if (sel) {
    rrect(q->x, q->y, q->w, q->h, q->r, P.acc, P.escuro ? 60 : 40);
    rframe(q->x, q->y, q->w, q->h, q->r, P.acc, 230);
  } else if (hot) {
    rrect(q->x, q->y, q->w, q->h, q->r, P.hov, P.hov_a);
  }
}

/* desenha tudo de novo e manda o quadro inteiro */
static void desenha(void) {
  size_t tam = (size_t)g_fw * g_ph;
  int i;
  if (!g_fundo_ok) fundo();
  memcpy(g_frame, g_fundo, tam * 4);
  g_ry0 = 0;
  g_ry1 = g_ph;
  g_nz = 0;
  cabecalho();
  caixa_busca();
  if (g_vista == V_INICIO) {
    titulo("Fixados", L_tit_y);
    pilula("Todos os aplicativos", 1, PX0 + PW - PAD, L_tit_y + L_tit_h / 2, Z_TODOS);
    grade_fixados();
    separador(L_sep1_y);
    recentes();
  } else if (g_vista == V_TODOS) {
    vista_todos();
  } else {
    vista_busca();
  }
  separador(L_sep2_y);
  rodape();
  memcpy(g_base, g_frame, tam * 4);
  for (i = 0; i < g_nz; i++) realce(i);
  k_gui_pixels(0, 0, g_fw, g_ph, g_frame, g_fw * 4);
  k_gui_present();
}

/* so a zona z: volta o conteudo sem realce, poe o realce de agora e manda */
static void zona_refaz(int z) {
  struct zona* q;
  int y;
  if (z < 0 || z >= g_nz) return;
  q = &g_z[z];
  for (y = q->y; y < q->y + q->h; y++)
    memcpy(lin(y) + q->x, g_base + (size_t)y * g_fw + q->x, (size_t)q->w * 4);
  realce(z);
  k_gui_pixels(q->x, q->y, q->w, q->h, lin(q->y) + q->x, g_fw * 4);
}

static void muda_realce(int ht, int hi, int st, int si) {
  int a = zona_de(g_hot_t, g_hot_i), b = zona_de(g_sel_t, g_sel_i), c, d;
  if (ht == g_hot_t && hi == g_hot_i && st == g_sel_t && si == g_sel_i) return;
  g_hot_t = ht;
  g_hot_i = hi;
  g_sel_t = st;
  g_sel_i = si;
  c = zona_de(ht, hi);
  d = zona_de(st, si);
  zona_refaz(a);
  if (b != a) zona_refaz(b);
  if (c != a && c != b) zona_refaz(c);
  if (d != a && d != b && d != c) zona_refaz(d);
  k_gui_present();
}

/* ------------------------------------------------------------- acoes */

static void fecha(void) { k_gui_close(); }

/* Primeira linha de um .LNK: o alvo. */
static int le_lnk(const char* lnk, char* out) {
  char b[ALVO];
  int n = k_fread(lnk, 0, b, ALVO - 1), i;
  if (n <= 0) return 0;
  b[n] = 0;
  for (i = 0; b[i] && b[i] != '\r' && b[i] != '\n'; i++) {}
  b[i] = 0;
  while (i > 0 && (b[i - 1] == ' ' || b[i - 1] == '\t')) b[--i] = 0;
  if (!b[0]) return 0;
  strcpy(out, b);
  return 1;
}

static int e_pasta(const char* p) {
  struct k_direntl e;
  char t[ALVO];
  int n = (int)strlen(p);
  if (n > 0 && p[n - 1] == '\\') return 1;
  if (n < 3 || p[1] != ':') return 0;
  strcpy(t, p);
  return k_dir_entry(t, &e) == 0 && e.dir;
}

/* abre programa, .BAT, .LNK, pasta (Explorer) ou documento */
static int abre_alvo(const char* alvo0) {
  char alvo[ALVO];
  int i;
  strcpy(alvo, alvo0);
  for (i = 0; i < 3 && ext_is(alvo, "LNK"); i++)
    if (!le_lnk(alvo, alvo)) return -1;
  if (e_pasta(alvo)) return k_win_launch_arg("D:\\EXPLORER.EXE", alvo);
  if (ext_is(alvo, "EXE") || ext_is(alvo, "BAT") || ext_is(alvo, "COM") || ext_is(alvo, "CMD"))
    return k_win_launch(alvo);
  if (k_odoc) return k_odoc(alvo);
  if (!strcmp(icn_arq(alvo), "IMAGEM")) return k_win_launch_arg("@IMAGEM", alvo);
  if (!strcmp(icn_arq(alvo), "VIDEO")) return k_win_launch_arg("@VIDEO", alvo);
  if (!strcmp(icn_arq(alvo), "NOTAS")) return k_win_launch_arg("@NOTEPAD", alvo);
  return k_win_launch_arg("@EXPLORER", alvo);
}

static int bloqueia(void);

/* 1 = o menu fechou */
static int acao(int tipo, int idx) {
  switch (tipo) {
    case Z_PIN:
      abre_alvo(g_pin[idx].alvo);
      fecha();
      return 1;
    case Z_APP:
      abre_alvo(g_app[idx].alvo);
      fecha();
      return 1;
    case Z_RES_APP:
      abre_alvo(g_app[g_res_app[idx]].alvo);
      fecha();
      return 1;
    case Z_REC:
      abre_alvo(g_arq[g_rec[idx]].path);
      fecha();
      return 1;
    case Z_RES_ARQ:
      abre_alvo(g_arq[g_res_arq[idx]].path);
      fecha();
      return 1;
    case Z_TODOS:
      g_vista = V_TODOS;
      g_rol = 0;
      g_sel_t = g_hot_t = 0;
      desenha();
      return 0;
    case Z_VOLTAR:
      g_vista = V_INICIO;
      g_sel_t = g_hot_t = 0;
      desenha();
      return 0;
    case Z_BLOQ:
      fecha();
      bloqueia();
      return 1;
    case Z_REIN:
    case Z_DESL:
      if (g_conf != tipo) {
        g_conf = tipo;
        desenha();
        return 0;
      }
      fecha();
      if (k_wl) k_wl(K_WL_MAQUINA, tipo == Z_REIN ? 1 : 2);
      return 1;
  }
  return 0;
}

/* ------------------------------------------------------------- bloqueio */

static const char* const dsem[7] = { "quinta-feira", "sexta-feira", "s\xA0" "bado", "domingo",
                                     "segunda-feira", "ter\x87" "a-feira", "quarta-feira" };
static const char* const meses[12] = { "janeiro", "fevereiro", "mar\x87o", "abril", "maio", "junho",
                                       "julho", "agosto", "setembro", "outubro", "novembro", "dezembro" };

static void desenha_bloqueio(int am) {
  int cx = g_fw / 2, cy = g_ph * 40 / 100, hw, i;
  char h[8], d[64];
  int dia = am / 1440, mi = am % 1440, y, m, dd;
  /* data civil do dia (inverso de dias) */
  {
    int z = dia + 719468, era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097;
    int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy, mp;
    y = yoe + era * 400;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    dd = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    y += m <= 2;
  }
  g_ry0 = 0;
  g_ry1 = g_ph;
  for (i = 0; i < g_ph; i++) span_set(0, i, g_fw, 0x0B1220u, 150);
  sprintf(h, "%02d:%02d", mi / 60, mi % 60);
  hw = slarg(&F_HORA, h);
  stxt(&F_HORA, cx - hw / 2, cy, h, 0xFFFFFFu, 255, 0);
  sprintf(d, "%s, %d de %s", dsem[((dia % 7) + 7) % 7], dd, meses[(m - 1) % 12]);
  stxt(&F_DATA, cx - slarg(&F_DATA, d) / 2, cy + F_DATA.px * 2, d, 0xE6EDF5u, 255, 0);
  (void)y;
  {
    int av = U(110), ax = cx - av / 2, ay = g_ph * 68 / 100;
    char ini[2];
    rrect(ax, ay, av, av, av / 2, P.acc, 255);
    ini[0] = (char)up((unsigned char)g_nome[0]);
    ini[1] = 0;
    txt(&F_TIT, ax + (av - slarg(&F_TIT, ini)) / 2, base_c(&F_TIT, ay + av / 2), ini, 1, 0xFFFFFFu, 255, 0);
    stxt(&F_NOME, cx - slarg(&F_NOME, g_nome) / 2, ay + av + U(50), g_nome, 0xFFFFFFu, 255, 0);
    stxt(&F_PEQ, cx - slarg(&F_PEQ, "Clique ou aperte uma tecla para desbloquear") / 2, ay + av + U(100),
         "Clique ou aperte uma tecla para desbloquear", 0xC8D3E0u, 255, 0);
  }
  k_gui_pixels(0, 0, g_fw, g_ph, g_frame, g_fw * 4);
  k_gui_present();
}

/* Tela cheia com a hora ate um clique ou uma tecla. */
static int bloqueia(void) {
  unsigned* sf = g_frame;
  int sw = g_fw, sh = g_ph, ult = -1;
  fontes_hora();
  if (!g_hora_ok) return -1;
  g_frame = (unsigned*)malloc((size_t)g_sw * g_sh * 4);
  if (!g_frame) {
    g_frame = sf;
    return -1;
  }
  g_fw = g_sw;
  g_ph = g_sh;
  if (k_gui_panel("Bloqueado", 0, 0, g_sw, g_sh) == 0) {
    k_gui_transp(1 | K_TRANSP_VIDRO);
    for (;;) {
      int ev[4], t, am = agora_min(0);
      if (am / 1 != ult) {
        ult = am;
        desenha_bloqueio(am < 0 ? 0 : am);
      }
      t = k_gui_event(ev, 1000);
      if (t == 0) continue;
      if (t < 0 || t == EV_CLOSE || t == EV_DOWN || t == EV_KEY) break;
    }
    k_gui_close();
  }
  free(g_frame);
  g_frame = sf;
  g_fw = sw;
  g_ph = sh;
  g_fundo_ok = 0;
  return 0;
}

/* ------------------------------------------------------------- teclado */

/* zona mais perto na direcao (dx, dy) */
static int vizinha(int z, int dx, int dy) {
  int i, best = -1, bs = 0x7FFFFFFF, cx, cy;
  if (z < 0) return g_nz > 0 ? 0 : -1;
  cx = g_z[z].x + g_z[z].w / 2;
  cy = g_z[z].y + g_z[z].h / 2;
  for (i = 0; i < g_nz; i++) {
    int ox = g_z[i].x + g_z[i].w / 2 - cx, oy = g_z[i].y + g_z[i].h / 2 - cy, p, s, sc;
    if (i == z) continue;
    p = dx ? ox * dx : oy * dy;
    s = dx ? oy : ox;
    if (s < 0) s = -s;
    if (p <= 0) continue;
    sc = p + s * 3;
    if (sc < bs) {
      bs = sc;
      best = i;
    }
  }
  return best;
}

static void sel_zona(int z) {
  if (z < 0) return;
  muda_realce(g_hot_t, g_hot_i, g_z[z].tipo, g_z[z].idx);
}

/* teclado: 1 = o menu fechou */
static int tecla(int k) {
  int z = zona_de(g_sel_t, g_sel_i);
  if (k == 27) {
    if (g_nq) {
      g_nq = 0;
      g_q[0] = 0;
      g_vista = V_INICIO;
      g_sel_t = 0;
      desenha();
      return 0;
    }
    if (g_vista == V_TODOS) return acao(Z_VOLTAR, 0);
    fecha();
    return 1;
  }
  if (k == '\r' || k == '\n') {
    if (z >= 0) return acao(g_z[z].tipo, g_z[z].idx);
    if (g_vista == V_BUSCA && g_nres_app) return acao(Z_RES_APP, 0);
    if (g_vista == V_BUSCA && g_nres_arq) return acao(Z_RES_ARQ, 0);
    return 0;
  }
  if (g_vista == V_TODOS && (k == KEY_UP || k == KEY_DOWN || k == KEY_PGUP || k == KEY_PGDN || k == KEY_HOME ||
                             k == KEY_END)) {
    int i = g_sel_t == Z_APP ? g_sel_i : g_rol - 1, n = lista_cabe();
    if (k == KEY_UP) i--;
    else if (k == KEY_DOWN) i++;
    else if (k == KEY_PGUP) i -= n;
    else if (k == KEY_PGDN) i += n;
    else if (k == KEY_HOME) i = 0;
    else i = g_napp - 1;
    if (i < 0) i = 0;
    if (i >= g_napp) i = g_napp - 1;
    if (i < 0) return 0;
    if (i < g_rol || i >= g_rol + n) {
      g_rol = i < g_rol ? i : i - n + 1;
      g_sel_t = Z_APP;
      g_sel_i = i;
      desenha();
    } else {
      muda_realce(g_hot_t, g_hot_i, Z_APP, i);
    }
    return 0;
  }
  if (k == KEY_UP) sel_zona(z < 0 ? 0 : vizinha(z, 0, -1));
  else if (k == KEY_DOWN) sel_zona(z < 0 ? 0 : vizinha(z, 0, 1));
  else if (k == KEY_LEFT) sel_zona(z < 0 ? 0 : vizinha(z, -1, 0));
  else if (k == KEY_RIGHT) sel_zona(z < 0 ? 0 : vizinha(z, 1, 0));
  else if (k == 9) sel_zona(g_nz ? (z + 1) % g_nz : -1);
  else if (k == 8 || k == 127) {
    if (!g_nq) return 0;
    g_q[--g_nq] = 0;
    g_vista = g_nq ? V_BUSCA : V_INICIO;
    if (g_nq) busca();
    g_sel_t = 0;
    if (g_nq && (g_nres_app || g_nres_arq)) {
      g_sel_t = g_nres_app ? Z_RES_APP : Z_RES_ARQ;
      g_sel_i = 0;
    }
    desenha();
  } else if (k >= 32 && k < 256 && k != 127 && g_nq < (int)sizeof(g_q) - 1) {
    g_q[g_nq++] = (char)k;
    g_q[g_nq] = 0;
    g_vista = V_BUSCA;
    g_conf = 0;
    busca();
    g_sel_t = 0;
    if (g_nres_app || g_nres_arq) {
      g_sel_t = g_nres_app ? Z_RES_APP : Z_RES_ARQ;
      g_sel_i = 0;
    }
    desenha();
  }
  return 0;
}

/* ------------------------------------------------------------- sessao */

/* Uma abertura do menu: do clique no botao ate fechar. */
static void sessao(void) {
  int sw, sh, x, y, bx, pos, u0, ant_fw = g_fw, ant_ph = g_ph;
  if (k_win_primary(&sw, &sh) != 0 && k_win_size(&sw, &sh) != 0) return;
  g_sw = sw;
  g_sh = sh;
  g_bar = k_wl ? k_wl(K_WL_BARRA, 0) : 40;
  if (g_bar <= 0) g_bar = 40;
  le_cfg();
  tema();
  /* escala: 1080 linhas = 1000; menor se nao couber acima da barra */
  g_u = sh * 1000 / 1080;
  if (g_u < 500) g_u = 500;
  geometria();
  u0 = g_u;
  if (g_ph > sh - g_bar) {
    g_u = g_u * (sh - g_bar) / g_ph;
    geometria();
  }
  if (g_u != u0 && g_ph > sh - g_bar) return;
  fontes();
  if (!g_ttf) return;
  if (!g_frame || g_fw != ant_fw || g_ph != ant_ph) {
    free(g_frame);
    free(g_fundo);
    free(g_base);
    g_frame = (unsigned*)malloc((size_t)g_fw * g_ph * 4);
    g_fundo = (unsigned*)malloc((size_t)g_fw * g_ph * 4);
    g_base = (unsigned*)malloc((size_t)g_fw * g_ph * 4);
    if (!g_frame || !g_fundo || !g_base) {
      free(g_frame);
      free(g_fundo);
      free(g_base);
      g_frame = g_fundo = g_base = 0;
      return;
    }
  }
  g_fundo_ok = 0;
  coleta_apps();
  coleta_arqs();
  g_vista = V_INICIO;
  g_nq = 0;
  g_q[0] = 0;
  g_rol = 0;
  g_hot_t = g_sel_t = 0;
  g_conf = 0;
  /* junto ao botao SODOS (ou no meio, com o menu centrado) */
  pos = k_ui_menu_pos(-1);
  bx = k_wl ? k_wl(K_WL_BOTAO, 0) : 6;
  if (pos == 1) x = (sw - g_fw) / 2;
  else if (pos == 2) x = sw - g_fw;
  else x = bx - M + U(2);
  if (x > sw - g_fw) x = sw - g_fw;
  if (x < 0) x = 0;
  y = sh - g_bar - g_ph;
  if (y < 0) y = 0;
  if (k_gui_panel("Launcher", x, y, g_fw, g_ph) != 0) return;
  /* Vidro fosco so no kernel com o k_winlauncher (build 509 em diante): ali a
   * sombra (pixels quase transparentes) nao borra o que esta atras. No kernel
   * antigo o vidro borrava a faixa da sombra: so mistura, e o painel fica
   * opaco (meio transparente ele mostrava um resto do menu anterior). */
  if (k_wl) {
    k_gui_transp(1 | K_TRANSP_VIDRO);
  } else {
    k_gui_transp(1);
    if (P.bg_a < 255) {
      P.bg_a = 255;
      g_fundo_ok = 0;
    }
  }
  if (k_gmenu) k_gmenu(1);   /* clique fora: GUI_EV_FORA */
  k_gui_raw(2);              /* movimento do rato: realce */
  desenha();
  for (;;) {
    int ev[4], t, z;
    t = k_gui_event(ev, 1000);
    if (t == 0) continue;
    if (t < 0 || t == EV_CLOSE || t == EV_FORA) {
      fecha();
      break;
    }
    if (t == EV_MOVE) {
      z = zona_em(ev[1], ev[2]);
      if (z >= 0) muda_realce(g_z[z].tipo, g_z[z].idx, g_sel_t, g_sel_i);
      else muda_realce(0, 0, g_sel_t, g_sel_i);
      if (g_conf && (z < 0 || g_z[z].tipo != g_conf)) {
        g_conf = 0;
        desenha();
      }
      continue;
    }
    if (t == EV_WHEEL) {
      if (g_vista == V_TODOS) {
        g_rol += ev[3] * 3;
        g_hot_t = 0;
        desenha();
      }
      continue;
    }
    if (t == EV_DOWN) {
      int px = ev[1], py = ev[2];
      if (px < PX0 || py < PY0 || px >= PX0 + PW || py >= PY0 + PH) {
        fecha();   /* na sombra: fora do menu */
        break;
      }
      z = zona_em(px, py);
      if (z >= 0 && acao(g_z[z].tipo, g_z[z].idx)) break;
      continue;
    }
    if (t == EV_KEY && tecla(ev[3])) break;
  }
}

int main(void) {
  int seq, s;
  k_wl = (int (*)(int, int))k_dl_sym(0, "k_winlauncher", 0);
  k_odoc = (int (*)(const char*))k_dl_sym(0, "k_win_open_doc", 0);
  k_gmenu = (int (*)(int))k_dl_sym(0, "k_gui_menu", 0);
  /* Kernel sem o k_winlauncher (antes do build 508) ou aberto a mao: mostra
   * o menu uma vez e sai (sem Reiniciar/Desligar, que sao pedidos ao WIN). */
  seq = k_wl ? k_wl(K_WL_ESPERA, -1) : -1;
  if (seq < 0) {
    k_wl = 0;
    sessao();
    return 0;
  }
  for (;;) {
    sessao();
    s = k_wl(K_WL_ESPERA, seq);
    if (s < 0 || s == seq) break;   /* CacheTimeout sem uso: sai */
    seq = s;
  }
  k_wl(K_WL_SAIR, 0);
  return 0;
}
