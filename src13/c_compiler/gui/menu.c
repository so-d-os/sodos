/* menu.c - menus do SODOS (barra e suspensos), ver menu.h.
 *
 * Geometria e cores do NOTEPAD.EXE (utils/winui.c: pop_size, draw_pop,
 * draw_menubar): item da barra com 8 px de cada lado, suspenso com o rotulo
 * em x+32, atalho a 22 px da borda direita, realce em x+2..w-2, separador de
 * x+30 ate w-4. Paleta: pal_classic / pal_theme do winui.c.
 */
#include <so.h>
#include "menu.h"

/* ------------------------------------------------------------ paleta */
static unsigned mixc(unsigned a, unsigned b, int t) {
  unsigned r = (((a >> 16) & 255) * (unsigned)(255 - t) + ((b >> 16) & 255) * (unsigned)t) / 255;
  unsigned g = (((a >> 8) & 255) * (unsigned)(255 - t) + ((b >> 8) & 255) * (unsigned)t) / 255;
  unsigned bl = ((a & 255) * (unsigned)(255 - t) + (b & 255) * (unsigned)t) / 255;
  return (r << 16) | (g << 8) | bl;
}
static int lum(unsigned c) { return (int)((((c >> 16) & 255) * 3 + ((c >> 8) & 255) * 6 + (c & 255)) / 10); }

void mn_pal_theme(struct mn_pal* p, const k_ui_theme_t* tp) {
  k_ui_theme_t t = *tp;
  if (t.modern && (t.bg || t.panel || t.text)) {
    int dark = lum(t.bg) < 110;
    unsigned acc = t.accent ? t.accent : t.sel_bg;
    p->dark = dark;
    p->bar_bg = t.bg;
    p->bar_line = t.border;
    p->text = t.text;
    p->dis = t.text_dis;
    p->mb_hot = mixc(t.bg, acc, dark ? 45 : 30);
    p->mb_hotb = p->mb_hot;
    p->mb_open = mixc(t.bg, acc, dark ? 80 : 55);
    p->mb_openb = p->mb_open;
    p->pop_bg = t.face;
    p->pop_b = t.border;
    p->pop_hot = mixc(t.face, acc, dark ? 85 : 50);
    p->pop_sep = t.border;
    p->shadow = dark ? mixc(t.bg, 0, 120) : mixc(t.face, 0, 70);
  } else { /* Classico: o Notepad do Windows 10 */
    p->dark = 0;
    p->bar_bg = 0xFFFFFF;
    p->bar_line = 0xF0F0F0;
    p->text = 0x000000;
    p->dis = 0x8D8D8D;
    p->mb_hot = 0xE5F3FF;
    p->mb_hotb = 0xCCE8FF;
    p->mb_open = 0xCCE8FF;
    p->mb_openb = 0x99D1FF;
    p->pop_bg = 0xF2F2F2;
    p->pop_b = 0xCCCCCC;
    p->pop_hot = 0x91C9F7;
    p->pop_sep = 0xD7D7D7;
    p->shadow = 0xB4B4B4;
  }
}
#ifndef MN_NO_KERNEL
void mn_pal_get(struct mn_pal* p) {
  k_ui_theme_t t;
  int i;
  for (i = 0; i < (int)sizeof(t); i++) ((char*)&t)[i] = 0;
  k_ui_theme(0, &t);
  mn_pal_theme(p, &t);
}
#endif

/* ------------------------------------------------------------ texto */
int mn_label(const mn_wch* s, mn_wch* out, int max, const mn_wch** accel, int* mnem) {
  int n = 0;
  if (accel) *accel = 0;
  if (mnem) *mnem = 0;
  if (!s) {
    if (max > 0) out[0] = 0;
    return 0;
  }
  for (; *s; s++) {
    if (*s == '\t') {
      if (accel) *accel = s + 1;
      break;
    }
    if (*s == '&') {
      if (s[1] == '&') {
        s++;
      } else {
        if (mnem && s[1] && !*mnem) *mnem = s[1];
        continue;
      }
    }
    if (n < max - 1) out[n++] = *s;
  }
  if (max > 0) out[n] = 0;
  return n;
}
static int wlen(const mn_wch* s) {
  int n = 0;
  while (s && s[n]) n++;
  return n;
}
static int up_ch(int c) {
  if (c >= 'a' && c <= 'z') return c - 32;
  if (c >= 0xE0 && c <= 0xFE && c != 0xF7) return c - 32; /* Latin-1 */
  return c;
}
static void frame(const struct mn_gfx* g, int x, int y, int w, int h, unsigned c) {
  g->fill(g->ctx, x, y, w, 1, c);
  g->fill(g->ctx, x, y + h - 1, w, 1, c);
  g->fill(g->ctx, x, y, 1, h, c);
  g->fill(g->ctx, x + w - 1, y, 1, h, c);
}

/* ------------------------------------------------------------ barra */
#define BAR_PAD 8
int mn_bar_h(const struct mn_gfx* g) {
  int h = g->line_h + 9;
  return h < 20 ? 20 : h;
}
static int bar_item_w(const struct mn_gfx* g, const struct mn_item* it) {
  mn_wch lab[128];
  int n;
  if (it->flags & MN_SEP) return 6;
  n = mn_label(it->text, lab, 128, 0, 0);
  return (n ? g->text_w(g->ctx, lab, n) : 16) + 2 * BAR_PAD;
}
int mn_bar_hit(const struct mn_gfx* g, const struct mn_src* src, void* menu, int x0, int x) {
  struct mn_item it[MN_MAXIT];
  int n = src->items(src->ctx, menu, it, MN_MAXIT), i, cx = x0;
  for (i = 0; i < n; i++) {
    int w = bar_item_w(g, &it[i]);
    if (x >= cx && x < cx + w) return (it[i].flags & MN_SEP) ? -1 : i;
    cx += w;
  }
  return -1;
}
static int bar_item_x(const struct mn_gfx* g, const struct mn_item* it, int n, int x0, int i, int* w) {
  int k, cx = x0;
  for (k = 0; k < n && k < i; k++) cx += bar_item_w(g, &it[k]);
  *w = i < n ? bar_item_w(g, &it[i]) : 0;
  return cx;
}
void mn_bar_draw(const struct mn_gfx* g, const struct mn_pal* p, const struct mn_src* src, void* menu, int x, int y,
                 int w, const struct mn_state* st) {
  struct mn_item it[MN_MAXIT];
  int n = src->items(src->ctx, menu, it, MN_MAXIT), i, cx = x, bh = mn_bar_h(g);
  int open = st && st->n && st->bar && st->bar_menu == menu ? st->bar_sel : -1;
  g->fill(g->ctx, x, y, w, bh - 1, p->bar_bg);
  g->fill(g->ctx, x, y + bh - 1, w, 1, p->bar_line);
  for (i = 0; i < n; i++) {
    mn_wch lab[128];
    int iw = bar_item_w(g, &it[i]), k;
    if (cx >= x + w) break;
    if (!(it[i].flags & MN_SEP)) {
      if (i == open) {
        g->fill(g->ctx, cx, y + 1, iw, bh - 3, p->mb_open);
        frame(g, cx, y + 1, iw, bh - 3, p->mb_openb);
      }
      k = mn_label(it[i].text, lab, 128, 0, 0);
      if (k) g->text(g->ctx, cx + BAR_PAD, y + (bh - 1 - g->line_h) / 2, lab, k, (it[i].flags & MN_DIS) ? p->dis : p->text);
    }
    cx += iw;
  }
}

/* ------------------------------------------------------------ suspenso */
static int item_h(const struct mn_gfx* g, const struct mn_item* it) {
  return (it->flags & MN_SEP) ? 9 : g->line_h + 10;
}
static void pop_size(const struct mn_gfx* g, const struct mn_item* it, int n, int* w, int* h) {
  int i, lw = 0, kw = 0, hh = 4;
  for (i = 0; i < n; i++) {
    mn_wch lab[128];
    const mn_wch* acc;
    int k;
    hh += item_h(g, &it[i]);
    if (it[i].flags & MN_SEP) continue;
    k = mn_label(it[i].text, lab, 128, &acc, 0);
    if (k && g->text_w(g->ctx, lab, k) > lw) lw = g->text_w(g->ctx, lab, k);
    if (acc && *acc && g->text_w(g->ctx, acc, wlen(acc)) > kw) kw = g->text_w(g->ctx, acc, wlen(acc));
  }
  *w = 32 + lw + (kw ? 44 + kw : 20) + 22;
  if (*w < 160) *w = 160;
  *h = hh;
}
static int pop_item_y(const struct mn_gfx* g, const struct mn_item* it, int y0, int i, int* h) {
  int k, y = y0 + 2;
  for (k = 0; k < i; k++) y += item_h(g, &it[k]);
  *h = item_h(g, &it[i]);
  return y;
}
/* -2 fora, -1 separador, senao o item */
static int pop_hit(const struct mn_gfx* g, const struct mn_item* it, int n, const struct mn_level* L, int x, int y) {
  int i;
  if (x < L->x || x >= L->x + L->w || y < L->y || y >= L->y + L->h) return -2;
  for (i = 0; i < n; i++) {
    int h, iy = pop_item_y(g, it, L->y, i, &h);
    if (y >= iy && y < iy + h) return (it[i].flags & MN_SEP) ? -1 : i;
  }
  return -1;
}

static void draw_check(const struct mn_gfx* g, int x, int y, int s, unsigned c) {
  int i;
  for (i = 0; i < s / 3; i++) g->fill(g->ctx, x + i, y + s / 2 + i - 1, 2, 2, c);
  for (i = 0; i < s - s / 3; i++) g->fill(g->ctx, x + s / 3 + i, y + s / 2 + s / 3 - i - 2, 2, 2, c);
}
static void draw_dot(const struct mn_gfx* g, int x, int y, unsigned c) {
  g->fill(g->ctx, x + 1, y, 4, 6, c);
  g->fill(g->ctx, x, y + 1, 6, 4, c);
}
static void draw_tri_right(const struct mn_gfx* g, int x, int y, int s, unsigned c) {
  int i;
  for (i = 0; i < s; i++) g->fill(g->ctx, x + i, y + i, 1, 2 * (s - i) - 1, c);
}

static void draw_level(const struct mn_state* st, int l, const struct mn_gfx* g, const struct mn_pal* p,
                       const struct mn_src* src) {
  const struct mn_level* L = &st->lv[l];
  struct mn_item it[MN_MAXIT];
  int n = src->items(src->ctx, L->menu, it, MN_MAXIT), i;
  int subidx = l + 1 < st->n ? st->lv[l].hot : -1;
  /* sombra de 3 px embaixo e a direita */
  g->fill(g->ctx, L->x + L->w, L->y + 3, 3, L->h, p->shadow);
  g->fill(g->ctx, L->x + 3, L->y + L->h, L->w - 3, 3, p->shadow);
  g->fill(g->ctx, L->x, L->y, L->w, L->h, p->pop_bg);
  frame(g, L->x, L->y, L->w, L->h, p->pop_b);
  for (i = 0; i < n; i++) {
    int h, iy = pop_item_y(g, it, L->y, i, &h), en, on, k;
    unsigned fg;
    mn_wch lab[128];
    const mn_wch* acc;
    if (it[i].flags & MN_SEP) {
      g->fill(g->ctx, L->x + 30, iy + h / 2, L->w - 34, 1, p->pop_sep);
      continue;
    }
    en = !(it[i].flags & MN_DIS);
    on = i == L->hot || i == subidx;
    if (on && en) g->fill(g->ctx, L->x + 2, iy, L->w - 4, h, p->pop_hot);
    else if (on) frame(g, L->x + 2, iy, L->w - 4, h, p->pop_hot);
    fg = en ? p->text : p->dis;
    if (it[i].flags & MN_RADIO) draw_dot(g, L->x + 12, iy + (h - 6) / 2, fg);
    else if (it[i].flags & MN_CHECK) draw_check(g, L->x + 9, iy + (h - 12) / 2, 12, fg);
    k = mn_label(it[i].text, lab, 128, &acc, 0);
    if (k) g->text(g->ctx, L->x + 32, iy + (h - g->line_h) / 2, lab, k, fg);
    if (it[i].flags & MN_SUB)
      draw_tri_right(g, L->x + L->w - 16, iy + h / 2 - 4, 4, fg);
    else if (acc && *acc)
      g->text(g->ctx, L->x + L->w - 22 - g->text_w(g->ctx, acc, wlen(acc)), iy + (h - g->line_h) / 2, acc,
              wlen(acc), fg);
  }
}
void mn_draw(const struct mn_state* st, const struct mn_gfx* g, const struct mn_pal* p, const struct mn_src* src) {
  int l;
  for (l = 0; l < st->n; l++) draw_level(st, l, g, p, src);
}

/* abre o nivel l com o menu m: (x, y) a direita/embaixo, altx = canto para
 * abrir a esquerda quando nao cabe */
static void open_level(struct mn_state* st, const struct mn_gfx* g, const struct mn_src* src, int l, void* m,
                       int index, int x, int y, int altx) {
  struct mn_item it[MN_MAXIT];
  struct mn_level* L;
  int n, w, h;
  if (l >= MN_LEVELS || !m) return;
  if (src->opening) src->opening(src->ctx, m, index);
  n = src->items(src->ctx, m, it, MN_MAXIT);
  pop_size(g, it, n, &w, &h);
  if (st->scr_w > 0 && x + w > st->scr_w - 2) x = altx >= 0 ? altx - w : st->scr_w - 2 - w;
  if (st->scr_h > 0 && y + h > st->scr_h - 2) y = st->scr_h - 2 - h;
  if (x < 0) x = 0;
  if (y < 0) y = 0;
  L = &st->lv[l];
  L->menu = m;
  L->x = x;
  L->y = y;
  L->w = w;
  L->h = h;
  L->hot = -1;
  st->n = l + 1;
}

/* primeiro item que da para marcar, de cur no sentido dir */
static int next_item(const struct mn_item* it, int n, int cur, int dir) {
  int k, i = cur;
  for (k = 0; k < n; k++) {
    i = i < 0 ? (dir > 0 ? 0 : n - 1) : (i + dir + n) % n;
    if (!(it[i].flags & MN_SEP)) return i;
  }
  return -1;
}

void mn_close(struct mn_state* st) {
  st->n = 0;
  st->bar = 0;
  st->bar_menu = 0;
}

int mn_inside(const struct mn_state* st, int x, int y) {
  int l;
  for (l = 0; l < st->n; l++) {
    const struct mn_level* L = &st->lv[l];
    if (x >= L->x && x < L->x + L->w && y >= L->y && y < L->y + L->h) return 1;
  }
  return 0;
}

static int choose(struct mn_state* st, void* m, int i) {
  st->chosen_menu = m;
  st->chosen = i;
  mn_close(st);
  return MN_CHOSEN;
}

int mn_bar_open(struct mn_state* st, const struct mn_gfx* g, const struct mn_src* src, void* menu, int bx, int by,
                int bw, int i, int hot_first, int scr_w, int scr_h) {
  struct mn_item it[MN_MAXIT];
  int n = src->items(src->ctx, menu, it, MN_MAXIT), x, w;
  void* sub;
  if (i < 0 || i >= n || (it[i].flags & (MN_SEP | MN_DIS))) return MN_NONE;
  sub = (it[i].flags & MN_SUB) ? src->sub(src->ctx, menu, i) : 0;
  if (!sub) return choose(st, menu, i); /* item da barra sem submenu: e um comando */
  x = bar_item_x(g, it, n, bx, i, &w);
  st->bar = 1;
  st->bar_menu = menu;
  st->bar_x = bx;
  st->bar_y = by;
  st->bar_w = bw;
  st->bar_sel = i;
  st->scr_w = scr_w;
  st->scr_h = scr_h;
  open_level(st, g, src, 0, sub, i, x, by + mn_bar_h(g) - 1, -1);
  if (hot_first && st->n) {
    struct mn_item si[MN_MAXIT];
    int sn = src->items(src->ctx, sub, si, MN_MAXIT);
    st->lv[0].hot = next_item(si, sn, -1, 1);
  }
  return MN_REDRAW;
}

int mn_bar_down(struct mn_state* st, const struct mn_gfx* g, const struct mn_src* src, void* menu, int bx, int by,
                int bw, int x, int y, int scr_w, int scr_h) {
  int i = mn_bar_hit(g, src, menu, bx, x);
  (void)bw;
  if (i < 0) return MN_NONE;
  if (st->n && st->bar && st->bar_menu == menu && st->bar_sel == i) {
    mn_close(st);
    return MN_CLOSED;
  }
  st->armed = 0;
  st->ox = x;
  st->oy = y;
  return mn_bar_open(st, g, src, menu, bx, by, bw, i, 0, scr_w, scr_h);
}

void mn_popup(struct mn_state* st, const struct mn_gfx* g, const struct mn_src* src, void* menu, int x, int y,
              int scr_w, int scr_h) {
  st->bar = 0;
  st->bar_menu = 0;
  st->scr_w = scr_w;
  st->scr_h = scr_h;
  st->armed = 0;
  st->ox = x;
  st->oy = y;
  open_level(st, g, src, 0, menu, 0, x, y, x);
}

/* marca o item i do nivel l; abre o submenu dele */
static int set_hot(struct mn_state* st, const struct mn_gfx* g, const struct mn_src* src, int l, int i) {
  struct mn_level* L = &st->lv[l];
  struct mn_item it[MN_MAXIT];
  int n, h, iy;
  if (L->hot == i) return MN_NONE; /* o mesmo item: o submenu dele continua aberto */
  L->hot = i;
  st->n = l + 1;
  if (i < 0) return MN_REDRAW;
  n = src->items(src->ctx, L->menu, it, MN_MAXIT);
  if (i < n && (it[i].flags & MN_SUB) && !(it[i].flags & MN_DIS)) {
    void* sub = src->sub(src->ctx, L->menu, i);
    iy = pop_item_y(g, it, L->y, i, &h);
    if (sub) open_level(st, g, src, l + 1, sub, i, L->x + L->w - 2, iy - 2, L->x + 2);
  }
  return MN_REDRAW;
}

/* Enter ou clique no item i do nivel l */
static int activate(struct mn_state* st, const struct mn_gfx* g, const struct mn_src* src, int l, int i, int key) {
  struct mn_item it[MN_MAXIT];
  int n = src->items(src->ctx, st->lv[l].menu, it, MN_MAXIT);
  if (i < 0 || i >= n || (it[i].flags & (MN_SEP | MN_DIS))) return MN_NONE;
  if (it[i].flags & MN_SUB) {
    int r = set_hot(st, g, src, l, i);
    if (key && st->n > l + 1) {
      struct mn_item si[MN_MAXIT];
      int sn = src->items(src->ctx, st->lv[l + 1].menu, si, MN_MAXIT);
      st->lv[l + 1].hot = next_item(si, sn, -1, 1);
      r = MN_REDRAW;
    }
    return r;
  }
  return choose(st, st->lv[l].menu, i);
}

int mn_mouse(struct mn_state* st, const struct mn_gfx* g, const struct mn_src* src, int ev, int x, int y) {
  int l, i = -2;
  if (!st->n) return MN_NONE;
  if (x - st->ox > 3 || st->ox - x > 3 || y - st->oy > 3 || st->oy - y > 3) st->armed = 1;
  for (l = st->n - 1; l >= 0; l--) {
    struct mn_item it[MN_MAXIT];
    int n = src->items(src->ctx, st->lv[l].menu, it, MN_MAXIT);
    i = pop_hit(g, it, n, &st->lv[l], x, y);
    if (i != -2) break;
  }
  if (l < 0 && st->bar && x >= st->bar_x && x < st->bar_x + st->bar_w && y >= st->bar_y &&
      y < st->bar_y + mn_bar_h(g)) {
    int b = mn_bar_hit(g, src, st->bar_menu, st->bar_x, x);
    if (ev == MN_DOWN) {
      if (b == st->bar_sel) {
        mn_close(st);
        return MN_CLOSED;
      }
      if (b >= 0) return mn_bar_open(st, g, src, st->bar_menu, st->bar_x, st->bar_y, st->bar_w, b, 0, st->scr_w, st->scr_h);
    } else if (ev == MN_MOVE && b >= 0 && b != st->bar_sel) {
      return mn_bar_open(st, g, src, st->bar_menu, st->bar_x, st->bar_y, st->bar_w, b, 0, st->scr_w, st->scr_h);
    }
    return MN_NONE;
  }
  switch (ev) {
    case MN_MOVE:
      if (l < 0) return MN_NONE;
      /* sobre o item que abriu o submenu aberto: deixa como esta */
      return set_hot(st, g, src, l, i >= 0 ? i : -1);
    case MN_DOWN:
      st->armed = 1;
      if (l < 0) {
        mn_close(st);
        return MN_CLOSED;
      }
      return i >= 0 ? set_hot(st, g, src, l, i) : MN_NONE;
    case MN_UP:
      if (l < 0 || i < 0 || !st->armed) return MN_NONE;
      return activate(st, g, src, l, i, 0);
  }
  return MN_NONE;
}

int mn_key(struct mn_state* st, const struct mn_gfx* g, const struct mn_src* src, int key) {
  struct mn_item it[MN_MAXIT];
  int l, n, hot;
  if (!st->n) return MN_NONE;
  l = st->n - 1;
  /* nivel com a marca: o ultimo aberto; se ele ainda nao tem marca e veio de
   * um submenu aberto pelo rato, as setas valem nele */
  n = src->items(src->ctx, st->lv[l].menu, it, MN_MAXIT);
  hot = st->lv[l].hot;
  switch (key) {
    case MN_K_ESC:
      if (l > 0) {
        st->n = l;
        return MN_REDRAW;
      }
      mn_close(st);
      return MN_CLOSED;
    case MN_K_UP:
    case MN_K_DOWN:
      st->lv[l].hot = next_item(it, n, hot, key == MN_K_DOWN ? 1 : -1);
      return MN_REDRAW;
    case MN_K_LEFT:
      if (l > 0) {
        st->n = l;
        return MN_REDRAW;
      }
      if (st->bar) {
        struct mn_item bi[MN_MAXIT];
        int bn = src->items(src->ctx, st->bar_menu, bi, MN_MAXIT), b = st->bar_sel, k;
        for (k = 0; k < bn; k++) {
          b = (b - 1 + bn) % bn;
          if ((bi[b].flags & MN_SUB) && !(bi[b].flags & MN_DIS)) break;
        }
        return mn_bar_open(st, g, src, st->bar_menu, st->bar_x, st->bar_y, st->bar_w, b, 1, st->scr_w, st->scr_h);
      }
      return MN_NONE;
    case MN_K_RIGHT:
      if (hot >= 0 && hot < n && (it[hot].flags & MN_SUB)) return activate(st, g, src, l, hot, 1);
      if (st->bar) {
        struct mn_item bi[MN_MAXIT];
        int bn = src->items(src->ctx, st->bar_menu, bi, MN_MAXIT), b = st->bar_sel, k;
        for (k = 0; k < bn; k++) {
          b = (b + 1) % bn;
          if ((bi[b].flags & MN_SUB) && !(bi[b].flags & MN_DIS)) break;
        }
        return mn_bar_open(st, g, src, st->bar_menu, st->bar_x, st->bar_y, st->bar_w, b, 1, st->scr_w, st->scr_h);
      }
      return MN_NONE;
    case MN_K_ENTER:
    case '\n':
    case ' ':
      return activate(st, g, src, l, hot, 1);
  }
  /* letra de atalho (&X) */
  if (key > ' ') {
    int i, k = up_ch(key);
    for (i = 0; i < n; i++) {
      mn_wch lab[128];
      int m;
      if (it[i].flags & MN_SEP) continue;
      mn_label(it[i].text, lab, 128, 0, &m);
      if (m && up_ch(m) == k) return activate(st, g, src, l, i, 1);
    }
  }
  return MN_NONE;
}
