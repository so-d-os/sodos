/*
 * gdi.c - GDI32: DCs, pinceis, canetas, fontes, bitmaps e desenho em
 * superficies de 32 bits (a das janelas e as dos bitmaps).
 *
 * DC de janela: origem e recorte vem da posicao da janela dentro da sua
 * janela de topo (dc_prepare). DC de memoria: desenha no bitmap selecionado.
 */
#include <so.h>
#include <string.h>
#include "gui_int.h"

/* ---------- cores do sistema (tema claro do Windows 10) ---------- */
DWORD sys_color(int i) {
  static const DWORD c[31] = {
      0xC8C8C8, /* 0 SCROLLBAR */       0x000000, /* 1 BACKGROUND */  0xD1B499, /* 2 ACTIVECAPTION */
      0xDBCDBF, /* 3 INACTIVECAPTION */ 0xF0F0F0, /* 4 MENU */        0xFFFFFF, /* 5 WINDOW */
      0x646464, /* 6 WINDOWFRAME */     0x000000, /* 7 MENUTEXT */    0x000000, /* 8 WINDOWTEXT */
      0x000000, /* 9 CAPTIONTEXT */     0xB4B4B4, /* 10 ACTIVEBORDER */ 0xFCF7F4, /* 11 INACTIVEBORDER */
      0xABABAB, /* 12 APPWORKSPACE */   0xD77800, /* 13 HIGHLIGHT */  0xFFFFFF, /* 14 HIGHLIGHTTEXT */
      0xF0F0F0, /* 15 BTNFACE */        0xA0A0A0, /* 16 BTNSHADOW */  0x6D6D6D, /* 17 GRAYTEXT */
      0x000000, /* 18 BTNTEXT */        0x000000, /* 19 INACTIVECAPTIONTEXT */ 0xFFFFFF, /* 20 BTNHIGHLIGHT */
      0x696969, /* 21 3DDKSHADOW */     0xE3E3E3, /* 22 3DLIGHT */    0x000000, /* 23 INFOTEXT */
      0xE1FFFF, /* 24 INFOBK */         0x000000, /* 25 */            0xCC6600, /* 26 HOTLIGHT */
      0xEAD1B9, /* 27 GRADIENTACTIVECAPTION */ 0xF2E4D7, /* 28 GRADIENTINACTIVECAPTION */
      0xFF9933, /* 29 MENUHILIGHT */    0xF0F0F0, /* 30 MENUBAR */
  };
  return (i >= 0 && i < 31) ? c[i] : 0;
}

struct wgdi* gdi_of(HANDLE h) {
  struct wgdi* o = (struct wgdi*)h;
  return wptr_ok(o) && o->magic == GDI_MAGIC ? o : 0;
}
struct wdc* dc_of(HANDLE h) {
  struct wdc* d = (struct wdc*)h;
  return wptr_ok(d) && d->magic == DC_MAGIC ? d : 0;
}

/* Cor de um pincel; aceita (HBRUSH)(COLOR_x + 1). */
DWORD brush_color(HANDLE brush, int* null) {
  struct wgdi* b = gdi_of(brush);
  if (null) *null = 0;
  if (b) {
    if (null) *null = b->null;
    return b->color;
  }
  if ((uintptr_t)brush > 0 && (uintptr_t)brush <= 31) return sys_color((int)(uintptr_t)brush - 1);
  if (null) *null = 1;
  return 0;
}

/* ---------- superficies ---------- */
int surf_alloc(struct surf* s, int w, int h, int rgba) {
  if (w < 1) w = 1;
  if (h < 1) h = 1;
  s->px = (uint8_t*)k_malloc((unsigned)w * (unsigned)h * 4u);
  if (!s->px) return 0;
  s->w = w;
  s->h = h;
  s->rgba = rgba;
  s->bottom_up = 0;
  memset(s->px, rgba ? 255 : 0, (size_t)w * (size_t)h * 4u);
  return 1;
}
static inline uint8_t* surf_row(const struct surf* s, int y) {
  return s->px + (size_t)(s->bottom_up ? s->h - 1 - y : y) * (size_t)s->w * 4u;
}
static inline void put_px(const struct surf* s, uint8_t* p, DWORD c) {
  uint8_t r = (uint8_t)c, g = (uint8_t)(c >> 8), b = (uint8_t)(c >> 16);
  if (s->rgba) {
    p[0] = r;
    p[2] = b;
  } else {
    p[0] = b;
    p[2] = r;
  }
  p[1] = g;
  p[3] = 255;
}
void surf_fill(struct surf* s, int l, int t, int r, int b, DWORD c) {
  int x, y;
  if (!s || !s->px) return;
  if (l < 0) l = 0;
  if (t < 0) t = 0;
  if (r > s->w) r = s->w;
  if (b > s->h) b = s->h;
  for (y = t; y < b; y++) {
    uint8_t* row = surf_row(s, y);
    for (x = l; x < r; x++) put_px(s, row + x * 4, c);
  }
}

/* Copia com escala (vizinho mais proximo), recortando em clip (no destino). */
void surf_blit(struct surf* d, int dx, int dy, int dw, int dh, const struct surf* s, int sx, int sy, int sw, int sh,
               const struct rect* clip) {
  int x, y, cl = 0, ct = 0, cr = d->w, cb = d->h;
  if (!d->px || !s->px || dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;
  if (clip) {
    if (clip->left > cl) cl = clip->left;
    if (clip->top > ct) ct = clip->top;
    if (clip->right < cr) cr = clip->right;
    if (clip->bottom < cb) cb = clip->bottom;
  }
  for (y = 0; y < dh; y++) {
    int ty = dy + y, fy = sy + (int)((int64_t)y * sh / dh);
    uint8_t* drow;
    const uint8_t* srow;
    if (ty < ct || ty >= cb || fy < 0 || fy >= s->h) continue;
    drow = surf_row(d, ty);
    srow = surf_row(s, fy);
    for (x = 0; x < dw; x++) {
      int tx = dx + x, fx = sx + (int)((int64_t)x * sw / dw);
      const uint8_t* sp;
      uint8_t* dp;
      if (tx < cl || tx >= cr || fx < 0 || fx >= s->w) continue;
      sp = srow + fx * 4;
      dp = drow + tx * 4;
      if (d->rgba == s->rgba) {
        dp[0] = sp[0];
        dp[2] = sp[2];
      } else {
        dp[0] = sp[2];
        dp[2] = sp[0];
      }
      dp[1] = sp[1];
      dp[3] = 255;
    }
  }
}

/* ---------- DIB de 1, 4, 8, 16 e 24 bits ----------
 * O GDI daqui so desenha em 32 bits. O programa escreve nos bits no formato
 * que pediu (a VCL guarda as imagens em 24 bits); a superficie de 32 e uma
 * sombra. Para cima (bits -> sombra) quando o bitmap e usado num DC e os
 * bits mudaram desde a ultima vez (comparados com uma copia); para baixo
 * (sombra -> bits) no GdiFlush (a VCL chama antes do ScanLine), no GetObject
 * e no GetDIBits, quando o bitmap sai de um DC e quando o DC e apagado. */
struct dibsh {
  struct dibsh* next;
  uint32_t kpid;   /* sai da lista no fim do processo (wdib_pid_gone) */
  struct wgdi* owner;
  uint8_t* bits;   /* formato do programa, linhas alinhadas a 4 */
  uint8_t* snap;   /* bits na ultima conversao */
  int bpp, stride, ncol, dirty;
  uint32_t mask[3];
  uint32_t pal[256]; /* B,G,R,0 */
  size_t size;
  int sec_bits;      /* bits dentro de uma secao (CreateFileMapping): nao sao do k_malloc */
};
static struct dibsh* dib_list;
/* Com wnokill (wglock): antes uma thread morta com a dib_lk na mao deixava a
 * trava presa, e o wdib_pid_gone do laco do WIN girava nela para sempre. */
static volatile int dib_lk;
static struct wgone dib_gone; /* fim de processo com a trava ocupada */
static void dib_purge_locked(uint32_t kpid) {
  struct dibsh** pp;
  for (pp = &dib_list; *pp;) {
    if ((*pp)->kpid == kpid) *pp = (*pp)->next;
    else pp = &(*pp)->next;
  }
}
/* os bitmaps de quem acabou saem antes de alguem andar na lista: a memoria
 * deles ja foi solta */
static void dib_gone_locked(void) {
  uint32_t g;
  while ((g = wgone_next(&dib_gone))) dib_purge_locked(g);
}
static void dib_lock(void) {
  wglock(&dib_lk);
  if (wgone_any(&dib_gone)) dib_gone_locked();
}
static void dib_unlock(void) { wgunlock(&dib_lk); }

static int mask_shift(uint32_t m) {
  int s = 0;
  if (!m) return 0;
  while (!(m & 1)) {
    m >>= 1;
    s++;
  }
  return s;
}
static int mask_bits(uint32_t m) {
  int n = 0;
  m >>= mask_shift(m);
  while (m & 1) {
    m >>= 1;
    n++;
  }
  return n;
}
static uint8_t mask_get(uint32_t v, uint32_t m) {
  int s = mask_shift(m), n = mask_bits(m);
  uint32_t x = (v & m) >> s;
  if (!n) return 0;
  return (uint8_t)(n >= 8 ? x >> (n - 8) : (x << (8 - n)) | (x >> (2 * n - 8 > 0 ? 2 * n - 8 : 0)));
}
static uint32_t mask_put(uint8_t c, uint32_t m) {
  int s = mask_shift(m), n = mask_bits(m);
  return n ? (((uint32_t)c >> (8 - (n > 8 ? 8 : n))) << s) & m : 0;
}
static void dib_up(struct wgdi* b) {
  struct dibsh* h = b->dsh;
  int x, y;
  for (y = 0; y < b->s.h; y++) {
    const uint8_t* sp = h->bits + (size_t)y * (size_t)h->stride;
    uint8_t* dp = b->s.px + (size_t)y * (size_t)b->s.w * 4u;
    for (x = 0; x < b->s.w; x++, dp += 4) {
      uint32_t c;
      switch (h->bpp) {
        case 24: dp[0] = sp[3 * x]; dp[1] = sp[3 * x + 1]; dp[2] = sp[3 * x + 2]; break;
        case 16: {
          uint32_t v = sp[2 * x] | (uint32_t)sp[2 * x + 1] << 8;
          dp[0] = mask_get(v, h->mask[2]);
          dp[1] = mask_get(v, h->mask[1]);
          dp[2] = mask_get(v, h->mask[0]);
          break;
        }
        default:
          c = h->bpp == 8 ? sp[x] : h->bpp == 4 ? (sp[x >> 1] >> (x & 1 ? 0 : 4)) & 15 : (sp[x >> 3] >> (7 - (x & 7))) & 1;
          c = h->pal[c];
          dp[0] = (uint8_t)c;
          dp[1] = (uint8_t)(c >> 8);
          dp[2] = (uint8_t)(c >> 16);
          break;
      }
      dp[3] = 255;
    }
  }
  memcpy(h->snap, h->bits, h->size);
}
static int pal_near(const struct dibsh* h, const uint8_t* p) {
  int i, best = 0;
  long bd = 1L << 30;
  for (i = 0; i < h->ncol; i++) {
    int db = (int)(h->pal[i] & 255) - p[0], dg = (int)((h->pal[i] >> 8) & 255) - p[1],
        dr = (int)((h->pal[i] >> 16) & 255) - p[2];
    long d = (long)db * db + (long)dg * dg + (long)dr * dr;
    if (d < bd) {
      bd = d;
      best = i;
      if (!d) break;
    }
  }
  return best;
}
static void dib_down(struct wgdi* b) {
  struct dibsh* h = b->dsh;
  int x, y, last = -1, lastc = 0;
  uint32_t lastp = 0;
  for (y = 0; y < b->s.h; y++) {
    uint8_t* dp = h->bits + (size_t)y * (size_t)h->stride;
    const uint8_t* sp = b->s.px + (size_t)y * (size_t)b->s.w * 4u;
    for (x = 0; x < b->s.w; x++, sp += 4) {
      switch (h->bpp) {
        case 24: dp[3 * x] = sp[0]; dp[3 * x + 1] = sp[1]; dp[3 * x + 2] = sp[2]; break;
        case 16: {
          uint32_t v = mask_put(sp[2], h->mask[0]) | mask_put(sp[1], h->mask[1]) | mask_put(sp[0], h->mask[2]);
          dp[2 * x] = (uint8_t)v;
          dp[2 * x + 1] = (uint8_t)(v >> 8);
          break;
        }
        default: {
          uint32_t px = sp[0] | (uint32_t)sp[1] << 8 | (uint32_t)sp[2] << 16;
          int c = (last >= 0 && px == lastp) ? lastc : pal_near(h, sp);
          last = 1;
          lastp = px;
          lastc = c;
          if (h->bpp == 8) dp[x] = (uint8_t)c;
          else if (h->bpp == 4) dp[x >> 1] = (uint8_t)(x & 1 ? (dp[x >> 1] & 0xF0) | c : (dp[x >> 1] & 0x0F) | (c << 4));
          else dp[x >> 3] = (uint8_t)((dp[x >> 3] & ~(0x80 >> (x & 7))) | (c ? 0x80 >> (x & 7) : 0));
          break;
        }
      }
    }
  }
  memcpy(h->snap, h->bits, h->size);
  h->dirty = 0;
}
/* O bitmap do DC pode ja ter sido apagado (DeleteObject com ele ainda
 * selecionado): o SumatraPDF 3.6 faz isso, e o DeleteDC seguinte lia a
 * memoria solta (0xC0000005 no DeleteDC ao abrir um PDF). gdi_of confere o
 * magic. */
static struct wgdi* dc_bitmap(struct wdc* d) {
  if (d->bitmap && !gdi_of(d->bitmap)) d->bitmap = 0;
  return d->bitmap;
}
/* antes de o GDI usar o bitmap */
static void dib_sync_up(struct wgdi* b) {
  if (!b || !gdi_of(b) || !b->dsh) return;
  if (memcmp(b->dsh->bits, b->dsh->snap, b->dsh->size) != 0) dib_up(b);
  b->dsh->dirty = 1;
}
/* antes de o programa ler os bits */
static void dib_sync_down(struct wgdi* b) {
  if (b && gdi_of(b) && b->dsh && b->dsh->dirty) dib_down(b);
}
/* util.c (wine_pid_gone): a memoria dos bitmaps do processo ja vai embora */
void wdib_pid_gone(uint32_t kpid) {
  if (!wgone_add(&dib_gone, kpid)) wlogx("gdi: fila de fim de processo cheia, pid ", kpid);
  /* laco do WIN: com prazo; ocupada, o proximo dib_lock limpa */
  if (!wglock_ms(&dib_lk, WGONE_MS)) {
    wlogx("gdi: trava dos DIBs ocupada no fim do processo (fica para o proximo uso), pid ", kpid);
    return;
  }
  dib_gone_locked();
  dib_unlock();
}
static WINAPI BOOL GdiFlush(void) {
  struct dibsh* h;
  uint32_t me = wp()->kpid;
  dib_lock();
  for (h = dib_list; h; h = h->next)
    if (h->dirty && h->kpid == me) dib_down(h->owner);
  dib_unlock();
  return 1;
}
static void dib_free(struct wgdi* b) {
  struct dibsh **pp, *h = b->dsh;
  if (!h) return;
  dib_lock();
  for (pp = &dib_list; *pp; pp = &(*pp)->next)
    if (*pp == h) {
      *pp = h->next;
      break;
    }
  dib_unlock();
  b->dsh = 0;
  if (!h->sec_bits) k_free(h->bits);
  k_free(h->snap);
  k_free(h);
}
/* bitmap com bits no formato do BITMAPINFO (bpp != 32); 0 sem memoria.
 * Com sec (CreateDIBSection sobre um CreateFileMapping), os bits ficam na
 * secao: o SumatraPDF pede assim as paginas que o MuPDF desenha (24 bits) e
 * antes a criacao falhava (pagina preta). */
static struct dibsh* dib_new(struct wgdi* b, const uint8_t* bmi, int w, int ah, int bpp, DWORD usage, HANDLE sec,
                             DWORD off) {
  struct dibsh* h = (struct dibsh*)wzalloc(sizeof(*h));
  DWORD comp = *(const DWORD*)(bmi + 16), used = *(const DWORD*)(bmi + 32), hs = *(const DWORD*)bmi;
  int i;
  if (!h) return 0;
  h->bpp = bpp;
  h->stride = ((w * bpp + 31) / 32) * 4;
  h->size = (size_t)h->stride * (size_t)ah;
  if (sec) {
    uint8_t* wsection_ptr(HANDLE sec, uint64_t off, uint64_t need, void** ref); /* map.c */
    h->bits = wsection_ptr(sec, off, h->size, &b->sec);
    h->sec_bits = 1;
  } else {
    h->bits = (uint8_t*)wzalloc(h->size);
  }
  h->snap = (uint8_t*)wzalloc(h->size);
  if (!h->bits || !h->snap) {
    if (h->bits && !h->sec_bits) k_free(h->bits);
    if (h->snap) k_free(h->snap);
    k_free(h);
    return 0;
  }
  if (bpp == 16) {
    if (comp == 3) { /* BI_BITFIELDS: mascaras logo depois do cabecalho */
      for (i = 0; i < 3; i++) h->mask[i] = *(const uint32_t*)(bmi + (hs < 40 ? 40 : hs) + 4 * i);
    } else {
      h->mask[0] = 0x7C00;
      h->mask[1] = 0x03E0;
      h->mask[2] = 0x001F;
    }
  } else if (bpp <= 8) {
    h->ncol = used && used <= (1u << bpp) ? (int)used : 1 << bpp;
    for (i = 0; i < h->ncol; i++) {
      /* DIB_RGB_COLORS: RGBQUAD; DIB_PAL_COLORS (indices da paleta): cinza */
      h->pal[i] = usage == 0 ? *(const uint32_t*)(bmi + (hs ? hs : 40) + 4 * i) & 0xFFFFFF
                             : (uint32_t)(i * 255 / (h->ncol > 1 ? h->ncol - 1 : 1)) * 0x010101u;
    }
  }
  h->owner = b;
  h->kpid = wp()->kpid;
  dib_lock();
  h->next = dib_list;
  dib_list = h;
  dib_unlock();
  return h;
}

/* ---------- DCs ---------- */
struct surf* dc_surf(struct wdc* d) {
  if (d->win) {
    struct wwin* t = win_top(d->win);
    return t && t->s.px ? &t->s : 0;
  }
  if (dc_bitmap(d) && d->bitmap->dsh) dib_sync_up(d->bitmap);
  return d->bitmap && d->bitmap->s.px ? &d->bitmap->s : 0;
}

void dc_prepare(struct wdc* d, struct wwin* w) {
  struct wwin* t = win_top(w);
  struct wwin* p;
  int x = 0, y = 0;
  win_abs_client(w, &x, &y);
  d->ox = x;
  d->oy = y;
  d->clip.left = x;
  d->clip.top = y;
  d->clip.right = x + w->w;
  d->clip.bottom = y + w->h;
  /* recorta pelas maes */
  for (p = w->parent; p; p = p->parent) {
    int px = 0, py = 0;
    win_abs_client(p, &px, &py);
    if (d->clip.left < px) d->clip.left = px;
    if (d->clip.top < py) d->clip.top = py;
    if (d->clip.right > px + p->w) d->clip.right = px + p->w;
    if (d->clip.bottom > py + p->h) d->clip.bottom = py + p->h;
  }
  if (t && t->s.px) {
    if (d->clip.right > t->s.w) d->clip.right = t->s.w;
    if (d->clip.bottom > t->s.h) d->clip.bottom = t->s.h;
  }
}

static void dc_clipped(struct wdc* d, int* l, int* t, int* r, int* b) {
  *l += d->ox;
  *r += d->ox;
  *t += d->oy;
  *b += d->oy;
  if (d->win) {
    if (*l < d->clip.left) *l = d->clip.left;
    if (*t < d->clip.top) *t = d->clip.top;
    if (*r > d->clip.right) *r = d->clip.right;
    if (*b > d->clip.bottom) *b = d->clip.bottom;
  }
}
void dc_fill(struct wdc* d, int l, int t, int r, int b, DWORD c) {
  struct surf* s = dc_surf(d);
  if (!s) return;
  dc_clipped(d, &l, &t, &r, &b);
  surf_fill(s, l, t, r, b, c);
}
void dc_frame(struct wdc* d, int l, int t, int r, int b, DWORD c) {
  dc_fill(d, l, t, r, t + 1, c);
  dc_fill(d, l, b - 1, r, b, c);
  dc_fill(d, l, t, l + 1, b, c);
  dc_fill(d, r - 1, t, r, b, c);
}
void dc_line(struct wdc* d, int x0, int y0, int x1, int y1, DWORD c) {
  int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
  int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx - dy, n = 0;
  while (n++ < 10000) {
    dc_fill(d, x0, y0, x0 + 1, y0 + 1, c);
    if (x0 == x1 && y0 == y1) break;
    {
      int e2 = 2 * err;
      if (e2 > -dy) {
        err -= dy;
        x0 += sx;
      }
      if (e2 < dx) {
        err += dx;
        y0 += sy;
      }
    }
  }
}
static struct rect dc_clip_abs(struct wdc* d) {
  struct rect r;
  struct surf* s = dc_surf(d);
  if (d->win) return d->clip;
  r.left = r.top = 0;
  r.right = s ? s->w : 0;
  r.bottom = s ? s->h : 0;
  return r;
}

/* Retangulos das filhas visiveis diretas de w, na superficie da janela de
 * topo. Ate max. */
int win_child_rects(struct wwin* w, struct rect* out, int max) {
  struct wwin* c;
  int n = 0;
  for (c = w ? w->child : 0; c && n < max; c = c->sibling) {
    int x = 0, y = 0;
    if (!c->visible || c->destroyed || c->w <= 0 || c->h <= 0) continue;
    win_abs_client(c, &x, &y);
    out[n].left = x;
    out[n].top = y;
    out[n].right = x + c->w;
    out[n].bottom = y + c->h;
    n++;
  }
  return n;
}

/* clip menos as filhas da janela do DC, quando ela tem WS_CLIPCHILDREN: a mae
 * nao pinta por cima delas, como no Windows. Antes a copia da janela inteira
 * (o WPF apresenta o quadro todo de uma vez) cobria a filha: o WebBrowser do
 * contrato do ZLauncher (Point Blank) aparecia no redimensionar e sumia. Ate
 * max pedacos; 0 = nada a desenhar. */
#define CLIP_PIECES 24
static int dc_clip_pieces(struct wdc* d, struct rect clip, struct rect* out, int max) {
  struct rect kids[8];
  int nk, n = 1, i, k;
  out[0] = clip;
  if (clip.left >= clip.right || clip.top >= clip.bottom) return 0;
  if (!d->win || !(d->win->style & 0x02000000u /* WS_CLIPCHILDREN */)) return 1;
  nk = win_child_rects(d->win, kids, 8);
  for (k = 0; k < nk; k++) {
    struct rect c = kids[k];
    struct rect tmp[CLIP_PIECES];
    int m = 0;
    for (i = 0; i < n; i++) {
      struct rect a = out[i];
      if (c.right <= a.left || c.left >= a.right || c.bottom <= a.top || c.top >= a.bottom) {
        if (m < CLIP_PIECES) tmp[m++] = a;
        continue;
      }
      /* em cima, embaixo, esquerda, direita da filha */
      if (c.top > a.top && m < CLIP_PIECES) tmp[m++] = (struct rect){a.left, a.top, a.right, c.top};
      if (c.bottom < a.bottom && m < CLIP_PIECES) tmp[m++] = (struct rect){a.left, c.bottom, a.right, a.bottom};
      {
        int t = c.top > a.top ? c.top : a.top, b = c.bottom < a.bottom ? c.bottom : a.bottom;
        if (c.left > a.left && m < CLIP_PIECES) tmp[m++] = (struct rect){a.left, t, c.left, b};
        if (c.right < a.right && m < CLIP_PIECES) tmp[m++] = (struct rect){c.right, t, a.right, b};
      }
    }
    n = m < max ? m : max;
    memcpy(out, tmp, sizeof(struct rect) * (size_t)n);
  }
  return n;
}

static struct wdc* dc_new(void) {
  struct wgui* g = gui_get();
  struct wdc* d = (struct wdc*)wzalloc(sizeof(*d));
  if (!d || !g) return 0;
  d->magic = DC_MAGIC;
  d->brush = &g->stock[0];
  d->pen = &g->stock[7];
  d->font = &g->stock[17];
  d->bk_color = 0xFFFFFF;
  d->bk_mode = 2;
  return d;
}

static WINAPI HANDLE GetDC(HANDLE h) {
  struct wwin* w = win_of(h);
  if (w) {
    if (!w->dc.magic) {
      w->dc.magic = DC_MAGIC;
      w->dc.win = w;
    }
    if (!w->dc.brush) w->dc.brush = &gui_get()->stock[0];
    if (!w->dc.pen) w->dc.pen = &gui_get()->stock[7];
    if (!w->dc.font) w->dc.font = &gui_get()->stock[17];
    dc_prepare(&w->dc, w);
    return &w->dc;
  }
  {
    /* janela de outro processo (processo GPU do Chromium -> janela do
     * browser): DC proprio, que desenha na superficie do dono */
    struct wgui* xg = 0;
    struct wwin* xw = h ? win_any(h, &xg) : 0;
    if (xw && xg) {
      struct wdc* d = dc_new();
      static int said;
      if (!d) return 0;
      d->win = xw;
      d->xgui = xg;
      dc_prepare(d, xw);
      if (!said && wine_debug) {
        said = 1;
        wlogx("GetDC: janela de outro processo ", (uint64_t)(uintptr_t)h);
      }
      return d;
    }
  }
  /* DC da tela: referencia para CreateCompatibleDC/GetDeviceCaps */
  return dc_new();
}
static WINAPI HANDLE GetWindowDC(HANDLE h) { return GetDC(h); }
/* CreateDC("DISPLAY"/\\.\DISPLAY1): o Chromium pede para medir a tela
 * (GetDeviceCaps); um DC da tela como o GetDC(0). Antes devolvia 0. */
static WINAPI HANDLE CreateDCW(const wchar16* drv, const wchar16* dev, const wchar16* out, const void* init) {
  (void)drv; (void)dev; (void)out; (void)init;
  return dc_new();
}
static WINAPI HANDLE CreateDCA(const char* drv, const char* dev, const char* out, const void* init) {
  (void)drv; (void)dev; (void)out; (void)init;
  return dc_new();
}
static WINAPI int ReleaseDC(HANDLE h, HANDLE dc) {
  struct wwin* w = win_of(h);
  struct wdc* d = dc_of(dc);
  if (w && d == &w->dc) {
    dc_saved_free(d);
    if (!d->painting) win_invalidate(0); /* mostra o que foi desenhado */
    return 1;
  }
  if (d && d->xgui) {
    /* desenho na janela de outro processo: o dono apresenta (o laco de
     * mensagens dele olha present_pending) */
    static volatile int nx;
    int k = __sync_add_and_fetch(&nx, 1);
    if (wine_debug >= 2 && (k <= 5 || k % 50 == 0)) wlogx("ReleaseDC de janela alheia, quadros ", (uint64_t)k);
    d->xgui->present_pending = 1;
    dc_saved_free(d);
    d->magic = 0;
    k_free(d);
    wsignal_global();
    return 1;
  }
  if (d && !d->win && !d->bitmap) {
    dc_saved_free(d);
    d->magic = 0;
    k_free(d);
  }
  return 1;
}
static WINAPI HANDLE CreateCompatibleDC(HANDLE ref) {
  struct wdc* d;
  (void)ref;
  d = (struct wdc*)dc_new();
  if (d) d->memdc = 1;
  return d;
}
static WINAPI BOOL DeleteDC(HANDLE dc) {
  struct wdc* d = dc_of(dc);
  if (!d || d->win) return 0;
  dib_sync_down(dc_bitmap(d));
  dc_saved_free(d);
  d->magic = 0;
  k_free(d);
  return 1;
}
/* SaveDC/RestoreDC: copia do estado (origem, recorte, objetos, cores). A
 * VCL pinta cada TLabel com SaveDC + MoveWindowOrg + RestoreDC; sem
 * restaurar, cada rotulo herdava a origem do anterior (IBOConsole: rotulos
 * do "Register Server" deslocados e cortados). */
void dc_saved_free(struct wdc* d) {
  while (d && d->saved) {
    struct wdc* s = d->saved;
    d->saved = s->saved;
    k_free(s);
  }
  if (d) d->nsaved = 0;
}
static WINAPI int SaveDC(HANDLE dc) {
  struct wdc* d = dc_of(dc);
  struct wdc* s;
  if (!d) return 0;
  s = (struct wdc*)k_malloc(sizeof(*s));
  if (!s) return 0;
  *s = *d;
  s->saved = d->saved;
  d->saved = s;
  return ++d->nsaved;
}
static WINAPI BOOL RestoreDC(HANDLE dc, int n) {
  struct wdc* d = dc_of(dc);
  struct wdc* s;
  DWORD magic;
  struct wwin* win;
  struct wgui* xgui;
  int painting;
  if (!d) return 0;
  if (n < 0) n = d->nsaved + 1 + n;
  if (n < 1 || n > d->nsaved) return 0;
  while (d->nsaved > n) {
    s = d->saved;
    d->saved = s->saved;
    k_free(s);
    d->nsaved--;
  }
  s = d->saved;
  magic = d->magic;
  win = d->win;
  xgui = d->xgui;
  painting = d->painting;
  *d = *s; /* s->saved e o resto da pilha; s->nsaved = n - 1 */
  d->magic = magic;
  d->win = win;
  d->xgui = xgui;
  d->painting = painting;
  k_free(s);
  return 1;
}

/* ---------- objetos ---------- */
static struct wgdi* obj_new(int kind) {
  struct wgdi* o = (struct wgdi*)wzalloc(sizeof(*o));
  if (!o) return 0;
  o->magic = GDI_MAGIC;
  o->kind = kind;
  return o;
}
static WINAPI HANDLE CreateSolidBrush(DWORD color) {
  struct wgdi* b = obj_new(G_BRUSH);
  if (b) b->color = color & 0xFFFFFF;
  return b;
}
static WINAPI HANDLE CreateBrushIndirect(const DWORD* lb) {
  struct wgdi* b = obj_new(G_BRUSH);
  if (b) {
    b->color = lb[1] & 0xFFFFFF;
    b->null = lb[0] == 1; /* BS_NULL */
  }
  return b;
}
static WINAPI HANDLE GetSysColorBrush(int i) {
  struct wgui* g = gui_get();
  if (!g || i < 0 || i >= 31) return 0;
  g->sysbrush[i].magic = GDI_MAGIC;
  g->sysbrush[i].kind = G_BRUSH;
  g->sysbrush[i].stock = 1;
  g->sysbrush[i].color = sys_color(i);
  return &g->sysbrush[i];
}
static WINAPI DWORD GetSysColor(int i) { return sys_color(i); }
static WINAPI HANDLE CreatePen(int style, int width, DWORD color) {
  struct wgdi* b = obj_new(G_PEN);
  (void)width;
  if (b) {
    b->color = color & 0xFFFFFF;
    b->null = style == 5; /* PS_NULL */
  }
  return b;
}
/* LOGPEN {UINT style; POINT width; COLORREF color} */
static WINAPI HANDLE CreatePenIndirect(const int32_t* lp) { return lp ? CreatePen(lp[0], lp[1], (DWORD)lp[3]) : 0; }
static WINAPI HANDLE ExtCreatePen(DWORD style, DWORD width, const DWORD* lb, DWORD n, const DWORD* st) {
  (void)n; (void)st;
  return CreatePen((int)(style & 0xF), (int)width, lb ? lb[1] : 0); /* LOGBRUSH.lbColor */
}
static void font_face_set(struct wgdi* f, const wchar16* face) {
  int k;
  for (k = 0; face && k < 31 && face[k]; k++) f->face[k] = face[k];
  f->face[k] = 0;
}
static WINAPI HANDLE CreateFontIndirectW(const int32_t* lf) {
  struct wgdi* f = obj_new(G_FONT);
  if (f) {
    f->height = lf[0] < 0 ? -lf[0] : lf[0];
    f->cell = lf[0] > 0;
    f->bold = lf[4] >= 600;
    font_face_set(f, (const wchar16*)((const uint8_t*)lf + 28)); /* lfFaceName */
  }
  return f;
}
static WINAPI HANDLE CreateFontW(int h, int w, int e, int o, int wt, DWORD i, DWORD u, DWORD so, DWORD cs, DWORD op,
                                 DWORD cp, DWORD q, DWORD pf, const wchar16* face) {
  struct wgdi* f = obj_new(G_FONT);
  (void)w; (void)e; (void)o; (void)i; (void)u; (void)so; (void)cs; (void)op; (void)cp; (void)q; (void)pf;
  if (f) {
    f->height = h < 0 ? -h : h;
    f->cell = h > 0;
    f->bold = wt >= 600;
    font_face_set(f, face);
  }
  return f;
}
HANDLE WINAPI wGetStockObject(int i) {
  struct wgui* g = gui_get();
  if (!g || i < 0 || i >= 20) return 0;
  return &g->stock[i];
}
HANDLE WINAPI wSelectObject(HANDLE dc, HANDLE obj) {
  struct wdc* d = dc_of(dc);
  struct wgdi* o = gdi_of(obj);
  struct wgdi* old = 0;
  struct wgui* g = gui_get();
  if (!d || !o) return 0;
  switch (o->kind) {
    case G_BRUSH:
      old = d->brush;
      d->brush = o;
      break;
    case G_PEN:
      old = d->pen;
      d->pen = o;
      break;
    case G_BITMAP:
      if (d->win) return 0;
      if (dc_bitmap(d) != o) dib_sync_down(d->bitmap); /* sai do DC: o programa pode ler os bits */
      old = d->bitmap ? d->bitmap : &g->stock[20];
      d->bitmap = o == &g->stock[20] ? 0 : o;
      break;
    case G_FONT:
      old = d->font ? d->font : &g->stock[17];
      d->font = o;
      break;
  }
  return old;
}
/* DC_BRUSH / DC_PEN: a cor e do objeto de estoque (uma por processo, nao
 * por DC); devolvem a anterior ou CLR_INVALID */
static WINAPI DWORD SetDCBrushColor(HANDLE dc, DWORD c) {
  struct wgui* g = gui_get();
  DWORD old;
  if (!dc_of(dc) || !g) return 0xFFFFFFFFu;
  old = g->stock[18].color;
  g->stock[18].color = c & 0xFFFFFF;
  return old;
}
static WINAPI DWORD SetDCPenColor(HANDLE dc, DWORD c) {
  struct wgui* g = gui_get();
  DWORD old;
  if (!dc_of(dc) || !g) return 0xFFFFFFFFu;
  old = g->stock[19].color;
  g->stock[19].color = c & 0xFFFFFF;
  return old;
}
static WINAPI DWORD GetDCBrushColor(HANDLE dc) {
  struct wgui* g = gui_get();
  return dc_of(dc) && g ? g->stock[18].color : 0xFFFFFFFFu;
}
static WINAPI DWORD GetDCPenColor(HANDLE dc) {
  struct wgui* g = gui_get();
  return dc_of(dc) && g ? g->stock[19].color : 0xFFFFFFFFu;
}
static WINAPI BOOL DeleteObject(HANDLE obj) {
  struct wgdi* o = gdi_of(obj);
  if (!o || o->stock) return o != 0;
  if (o->dsh) dib_free(o);
  if (o->s.px && !o->s.foreign) k_free(o->s.px);
  if (o->sec) {
    void wsection_release(void* ref); /* map.c */
    void* r = o->sec;
    o->sec = 0;
    o->s.px = 0;
    wsection_release(r);
  }
  o->magic = 0;
  k_free(o);
  return 1;
}
struct bitmap_info {
  int32_t type, width, height, width_bytes;
  uint16_t planes, bpp;
  void* bits;
};
static WINAPI int GetObjectW(HANDLE h, int n, void* out) {
  struct wgdi* o = gdi_of(h);
  if (!o) return 0;
  if (o->kind == G_BITMAP) {
    struct bitmap_info* b = (struct bitmap_info*)out;
    if (!out) return (int)sizeof(*b);
    if (n < (int)sizeof(*b)) return 0;
    dib_sync_down(o);
    memset(b, 0, sizeof(*b));
    b->width = o->s.w;
    b->height = o->s.h;
    b->width_bytes = o->dsh ? o->dsh->stride : o->s.w * 4;
    b->planes = 1;
    b->bpp = (uint16_t)(o->dsh ? o->dsh->bpp : 32);
    /* bmBits so numa DIB section, como no Windows (num DDB e NULL). O
     * TBitmap.SetHandle do Delphi trata como DIB todo bitmap com bmBits; com
     * o ponteiro de um DDB ele gravava o bitmap com o BITMAPINFOHEADER zerado
     * e sem pixels, e ao reler dava "Bitmap image is not valid" (IBOConsole,
     * ao logar e a cada clique na arvore). */
    b->bits = !o->isdib ? 0 : o->dsh ? o->dsh->bits : o->s.px;
    /* DIBSECTION: BITMAP + BITMAPINFOHEADER + 3 mascaras + secao + deslocamento
     * (a VCL acha os bits e o formato por aqui) */
    if (o->isdib && n >= (int)(sizeof(*b) + 40 + 12 + sizeof(void*) + 4)) {
      uint8_t* ih = (uint8_t*)out + sizeof(*b);
      memset(ih, 0, 40 + 12 + sizeof(void*) + 4);
      *(DWORD*)ih = 40;
      *(int32_t*)(ih + 4) = o->s.w;
      *(int32_t*)(ih + 8) = o->s.bottom_up ? o->s.h : -o->s.h;
      *(uint16_t*)(ih + 12) = 1;
      *(uint16_t*)(ih + 14) = b->bpp;
      *(DWORD*)(ih + 16) = o->dsh && o->dsh->bpp == 16 ? 3 : 0;
      *(DWORD*)(ih + 20) = (DWORD)b->width_bytes * (DWORD)o->s.h;
      *(DWORD*)(ih + 32) = o->dsh ? (DWORD)o->dsh->ncol : 0;
      if (o->dsh && o->dsh->bpp == 16) memcpy(ih + 40, o->dsh->mask, 12);
      {
        /* sizeof(DIBSECTION): com o fim alinhado ao ponteiro (dshSection).
         * x86: 84; x64: 96 + 8 de enchimento = 104. O wxWidgets (FlameRobin)
         * exige GetObject == sizeof(DIBSECTION) no GetRawData; com 96 ele
         * recebia bits nulos e escrevia no endereco 2 ao montar os icones. */
        /* BITMAP, BITMAPINFOHEADER (40), dsBitfields (12), [alinha] dshSection,
         * dsOffset (4), [alinha]: x64 32+40+12=84 -> 88, +8 = 96, +4 = 100 -> 104 */
        const int pa = (int)sizeof(void*);
        int raw = (int)(sizeof(*b) + 40 + 12 + sizeof(void*) + 4);
        int sec = ((int)sizeof(*b) + 40 + 12 + pa - 1) & ~(pa - 1);
        int full = (sec + pa + 4 + pa - 1) & ~(pa - 1);
        if (n >= full) {
          memset((uint8_t*)out + sizeof(*b) + 52, 0, (size_t)(full - (int)sizeof(*b) - 52)); /* secao e deslocamento: nulos */
          return full;
        }
        return raw;
      }
    }
    return (int)sizeof(*b);
  }
  if (o->kind == G_FONT && out && n >= 92) {
    memset(out, 0, (size_t)n);
    ((int32_t*)out)[0] = o->cell ? o->height : -(o->height ? o->height : 12);
    ((int32_t*)out)[4] = o->bold ? 700 : 400;
    ((uint8_t*)out)[23] = 1; /* DEFAULT_CHARSET */
    memcpy((uint8_t*)out + 28, o->face, sizeof(o->face)); /* lfFaceName (gfx::win::GetSystemFont) */
    return 92;
  }
  if (out && n >= 12) memset(out, 0, (size_t)n);
  return 0;
}
static WINAPI DWORD GetObjectType(HANDLE h) {
  struct wgdi* o = gdi_of(h);
  if (dc_of(h)) return 3; /* OBJ_DC */
  if (!o) return 0;
  return o->kind == G_BRUSH ? 2 : o->kind == G_PEN ? 1 : o->kind == G_BITMAP ? 7 : 6;
}
static WINAPI HANDLE GetCurrentObject(HANDLE dc, DWORD type) {
  struct wdc* d = dc_of(dc);
  if (!d) return 0;
  switch (type) {
    case 1: return d->pen;
    case 2: return d->brush;
    case 6: return d->font;
    case 7: return d->bitmap;
  }
  return 0;
}

static WINAPI int SetBkMode(HANDLE dc, int mode) {
  struct wdc* d = dc_of(dc);
  int old;
  if (!d) return 0;
  old = d->bk_mode;
  d->bk_mode = mode;
  return old;
}
static WINAPI DWORD SetBkColor(HANDLE dc, DWORD c) {
  struct wdc* d = dc_of(dc);
  DWORD old;
  if (!d) return 0xFFFFFFFFu;
  old = d->bk_color;
  d->bk_color = c & 0xFFFFFF;
  return old;
}
static WINAPI DWORD SetTextColor(HANDLE dc, DWORD c) {
  struct wdc* d = dc_of(dc);
  DWORD old;
  if (!d) return 0xFFFFFFFFu;
  old = d->text_color;
  d->text_color = c & 0xFFFFFF;
  return old;
}
static WINAPI DWORD GetTextColor(HANDLE dc) {
  struct wdc* d = dc_of(dc);
  return d ? d->text_color : 0;
}
static WINAPI DWORD SetTextAlign(HANDLE dc, DWORD a) {
  struct wdc* d = dc_of(dc);
  DWORD old;
  if (!d) return 0;
  old = d->align;
  d->align = a;
  return old;
}
static WINAPI int SetStretchBltMode(HANDLE dc, int mode) {
  (void)dc;
  (void)mode;
  return 1;
}
static WINAPI int SetMapMode(HANDLE dc, int mode) {
  (void)dc;
  (void)mode;
  return 1;
}
static WINAPI BOOL SetBrushOrgEx(HANDLE dc, int x, int y, struct point* old) {
  (void)dc; (void)x; (void)y;
  if (old) old->x = old->y = 0;
  return 1;
}
static WINAPI int GetDeviceCaps(HANDLE dc, int i) {
  int sw = 0, sh = 0;
  (void)dc;
  { int k_win_primary(int* w, int* h); if (k_win_primary(&sw, &sh) != 0) k_win_size(&sw, &sh); }
  switch (i) {
    case 8: return sw > 0 ? sw : 1024;  /* HORZRES */
    case 10: return sh > 0 ? sh : 768;  /* VERTRES */
    case 12: return 32;                 /* BITSPIXEL */
    case 14: return 1;                  /* PLANES */
    case 24: return -1;                 /* NUMCOLORS */
    case 88: case 90: return 96;        /* LOGPIXELSX/Y */
  }
  return 0;
}
static WINAPI int IntersectClipRect(HANDLE dc, int l, int t, int r, int b) {
  (void)dc; (void)l; (void)t; (void)r; (void)b;
  return 2; /* SIMPLEREGION */
}
static WINAPI int SelectClipRgn(HANDLE dc, HANDLE rgn) {
  (void)dc;
  (void)rgn;
  return 2;
}


/* ---------- regioes (retangulares) e transformacao do mundo ----------
 * O Skia (InitializeDC) liga GM_ADVANCED e poe a identidade; o Chromium
 * recorta com regioes retangulares. Regiao aqui e so o retangulo. */
#define NULLREGION 1
#define SIMPLEREGION 2
static int rgn_kind(const struct wgdi* r) { return r->rr > r->rl && r->rb > r->rt ? SIMPLEREGION : NULLREGION; }
static WINAPI HANDLE CreateRectRgn(int l, int t, int r, int b) {
  struct wgdi* o = obj_new(G_RGN);
  if (!o) return 0;
  o->rl = l < r ? l : r;
  o->rr = l < r ? r : l;
  o->rt = t < b ? t : b;
  o->rb = t < b ? b : t;
  return o;
}
static WINAPI HANDLE CreateRectRgnIndirect(const int32_t* r) { return r ? CreateRectRgn(r[0], r[1], r[2], r[3]) : 0; }
static WINAPI BOOL SetRectRgn(HANDLE h, int l, int t, int r, int b) {
  struct wgdi* o = gdi_of(h);
  if (!o || o->kind != G_RGN) return 0;
  o->rl = l; o->rt = t; o->rr = r; o->rb = b;
  return 1;
}
static WINAPI int GetRgnBox(HANDLE h, int32_t* r) {
  struct wgdi* o = gdi_of(h);
  if (!o || o->kind != G_RGN || !r) return 0;
  r[0] = o->rl; r[1] = o->rt; r[2] = o->rr; r[3] = o->rb;
  return rgn_kind(o);
}
/* RGNDATA: cabecalho (32 bytes) + os retangulos (aqui 0 ou 1). O GDK le a
 * regiao invalida assim no WM_PAINT; sem isto o cairo caia com dados vazios. */
static WINAPI DWORD GetRegionData(HANDLE h, DWORD size, uint8_t* d) {
  struct wgdi* o = gdi_of(h);
  DWORD n, need;
  if (!o || o->kind != G_RGN) return 0;
  n = rgn_kind(o) == SIMPLEREGION ? 1 : 0;
  need = 32 + n * 16;
  if (!d) return need;
  if (size < need) return 0;
  memset(d, 0, need);
  ((DWORD*)d)[0] = 32;     /* dwSize */
  ((DWORD*)d)[1] = 1;      /* RDH_RECTANGLES */
  ((DWORD*)d)[2] = n;      /* nCount */
  ((DWORD*)d)[3] = n * 16; /* nRgnSize */
  ((int32_t*)d)[4] = o->rl;
  ((int32_t*)d)[5] = o->rt;
  ((int32_t*)d)[6] = o->rr;
  ((int32_t*)d)[7] = o->rb;
  if (n) memcpy(d + 32, d + 16, 16);
  return need;
}
static WINAPI int CombineRgn(HANDLE dst, HANDLE a, HANDLE b, int mode) {
  struct wgdi* d = gdi_of(dst);
  struct wgdi* x = gdi_of(a);
  struct wgdi* y = gdi_of(b);
  int l, t, r, bt;
  if (!d || !x || d->kind != G_RGN || x->kind != G_RGN) return 0;
  l = x->rl; t = x->rt; r = x->rr; bt = x->rb;
  if (mode != 5 && y && y->kind == G_RGN) { /* 5 = RGN_COPY */
    if (mode == 1) { /* RGN_AND */
      if (y->rl > l) l = y->rl;
      if (y->rt > t) t = y->rt;
      if (y->rr < r) r = y->rr;
      if (y->rb < bt) bt = y->rb;
    } else if (mode == 2 || mode == 3) { /* RGN_OR / RGN_XOR: caixa que cobre os dois */
      if (rgn_kind(y) == SIMPLEREGION) {
        if (rgn_kind(x) == NULLREGION) {
          l = y->rl; t = y->rt; r = y->rr; bt = y->rb;
        } else {
          if (y->rl < l) l = y->rl;
          if (y->rt < t) t = y->rt;
          if (y->rr > r) r = y->rr;
          if (y->rb > bt) bt = y->rb;
        }
      }
    } /* 4 = RGN_DIFF: fica a (aproximacao) */
  }
  d->rl = l; d->rt = t; d->rr = r > l ? r : l; d->rb = bt > t ? bt : t;
  return rgn_kind(d);
}
static WINAPI BOOL EqualRgn(HANDLE a, HANDLE b) {
  struct wgdi* x = gdi_of(a);
  struct wgdi* y = gdi_of(b);
  return x && y && x->rl == y->rl && x->rt == y->rt && x->rr == y->rr && x->rb == y->rb;
}
static WINAPI int ExtSelectClipRgn(HANDLE dc, HANDLE rgn, int mode) {
  (void)mode;
  return SelectClipRgn(dc, rgn);
}
static WINAPI int GetClipBox(HANDLE dc, int32_t* r) {
  struct wdc* d = dc_of(dc);
  if (!d || !r) return 0;
  if (d->bitmap) {
    r[0] = 0; r[1] = 0; r[2] = d->bitmap->s.w; r[3] = d->bitmap->s.h;
  } else if (d->win) {
    r[0] = 0; r[1] = 0; r[2] = d->clip.right - d->clip.left; r[3] = d->clip.bottom - d->clip.top;
  } else {
    r[0] = r[1] = 0; r[2] = r[3] = 1;
  }
  return SIMPLEREGION;
}
static WINAPI int GetClipRgn(HANDLE dc, HANDLE rgn) {
  (void)dc;
  (void)rgn;
  return 0; /* sem regiao de recorte propria */
}
static WINAPI int SetGraphicsMode(HANDLE dc, int mode) {
  (void)dc;
  (void)mode;
  return 1; /* GM_COMPATIBLE era o anterior */
}
static WINAPI BOOL SetWorldTransform(HANDLE dc, const float* x) {
  (void)dc;
  (void)x;
  return 1; /* so a identidade e usada (Skia) */
}
static WINAPI BOOL ModifyWorldTransform(HANDLE dc, const float* x, DWORD mode) {
  (void)dc; (void)x; (void)mode;
  return 1;
}
static WINAPI BOOL GetWorldTransform(HANDLE dc, float* x) {
  (void)dc;
  if (!x) return 0;
  x[0] = 1; x[1] = 0; x[2] = 0; x[3] = 1; x[4] = 0; x[5] = 0;
  return 1;
}
/* Paleta para GetDIBits em 1/4/8 bits: a da DIB section quando ela tem o
 * mesmo numero de bits; senao as cores do bitmap, se couberem; senao uma
 * fixa (preto e branco, as 16 da VGA, ou cubo 6x6x6 + cinzas). B,G,R,0. */
static int gdib_pal(struct wgdi* b, int bpp, uint32_t* pal) {
  static const uint32_t vga[16] = {0x000000, 0x000080, 0x008000, 0x008080, 0x800000, 0x800080, 0x808000, 0xC0C0C0,
                                   0x808080, 0x0000FF, 0x00FF00, 0x00FFFF, 0xFF0000, 0xFF00FF, 0xFFFF00, 0xFFFFFF};
  int max = 1 << bpp, n = 0, x, y, i;
  if (b->dsh && b->dsh->bpp == bpp && b->dsh->ncol > 0) {
    for (i = 0; i < b->dsh->ncol; i++) pal[i] = b->dsh->pal[i];
    return b->dsh->ncol;
  }
  for (y = 0; y < b->s.h && n <= max; y++) {
    const uint8_t* p = surf_row(&b->s, y);
    for (x = 0; x < b->s.w && n <= max; x++, p += 4) {
      uint32_t c = b->s.rgba ? (uint32_t)p[2] | (uint32_t)p[1] << 8 | (uint32_t)p[0] << 16
                             : (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16;
      for (i = 0; i < n && pal[i] != c; i++) {}
      if (i == n) {
        if (n < max) pal[n] = c;
        n++;
      }
    }
  }
  if (n <= max) return n ? n : 1;
  if (bpp == 1) {
    pal[0] = 0;
    pal[1] = 0xFFFFFF;
    return 2;
  }
  if (bpp == 4) {
    for (i = 0; i < 16; i++) pal[i] = vga[i];
    return 16;
  }
  for (i = 0; i < 216; i++) pal[i] = (uint32_t)(i % 6 * 51) | (uint32_t)(i / 6 % 6 * 51) << 8 | (uint32_t)(i / 36 * 51) << 16;
  for (; i < 256; i++) pal[i] = (uint32_t)((i - 216) * 255 / 39) * 0x010101u;
  return 256;
}
static int gdib_near(const uint32_t* pal, int n, uint32_t c) {
  int i, best = 0;
  long bd = 1L << 30;
  for (i = 0; i < n; i++) {
    int db = (int)(pal[i] & 255) - (int)(c & 255), dg = (int)((pal[i] >> 8) & 255) - (int)((c >> 8) & 255),
        dr = (int)((pal[i] >> 16) & 255) - (int)((c >> 16) & 255);
    long d = (long)db * db + (long)dg * dg + (long)dr * dr;
    if (d < bd) {
      bd = d;
      best = i;
      if (!d) break;
    }
  }
  return best;
}
/* GetDIBits(dc, bmp, inicio, linhas, bits, BITMAPINFO, uso): no formato que o
 * BITMAPINFO pede (biBitCount 1/4/8/16/24/32; a paleta vai depois do
 * cabecalho). Antes gravava sempre 32 bits por pixel: o TBitmap do Delphi
 * pede o formato do proprio bitmap (4 ou 8 bits com paleta) e o buffer dele
 * estourava; o stream que o Delphi guardava do bitmap saia estragado e a
 * volta dava "Bitmap image is not valid" (IBOConsole, 05/12/2026). Sem bits
 * e com biBitCount 0: so o cabecalho, no formato do bitmap. */
static WINAPI int GetDIBits(HANDLE dc, HANDLE bmp, DWORD start, DWORD lines, void* bits, uint8_t* bmi, DWORD use) {
  struct wgdi* b = gdi_of(bmp);
  uint32_t pal[256], mk[3] = {0x7C00, 0x03E0, 0x001F};
  int bpp, nbpp, ncol = 0, h, H, stride, x, i, raw, ow, cw;
  DWORD hs, comp, y;
  (void)dc;
  if (!b || b->kind != G_BITMAP || !bmi) return 0;
  dib_sync_down(b);
  hs = *(const DWORD*)bmi;
  if (hs < 40) return 0; /* BITMAPCOREHEADER: nao */
  H = b->s.h;
  nbpp = b->dsh ? b->dsh->bpp : b->mono ? 1 : 32;
  bpp = *(const uint16_t*)(bmi + 14);
  if (!bits && !bpp) { /* so o cabecalho, no formato do bitmap */
    *(int32_t*)(bmi + 4) = b->s.w;
    *(int32_t*)(bmi + 8) = H;
    *(uint16_t*)(bmi + 12) = 1;
    *(uint16_t*)(bmi + 14) = (uint16_t)nbpp;
    *(DWORD*)(bmi + 16) = nbpp == 16 && b->dsh ? 3 : 0;
    *(DWORD*)(bmi + 20) = (DWORD)(((b->s.w * nbpp + 31) / 32) * 4 * H);
    *(DWORD*)(bmi + 32) = b->dsh && nbpp <= 8 ? (DWORD)b->dsh->ncol : 0;
    *(DWORD*)(bmi + 36) = 0;
    if (nbpp == 16 && b->dsh) memcpy(bmi + 40, b->dsh->mask, 12);
    return H;
  }
  if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) return 0;
  comp = *(const DWORD*)(bmi + 16);
  if (bpp == 16 && comp == 3) memcpy(mk, bmi + hs, 12);
  /* Com bits, a largura de saida e a do BITMAPINFO (o Windows converte para
   * a DIB pedida). O LCL do Lazarus pede 1 pixel (biWidth := 1) num Cardinal
   * da pilha para descobrir se a DIB section e de cima para baixo; gravar a
   * linha inteira (450 pixels) pisava o endereco de retorno e a IDE voltava
   * para 0xFFF4EED7FFF4EED7, a cor do fundo (09/12/2026). */
  ow = bits ? *(const int32_t*)(bmi + 4) : 0;
  if (ow <= 0) ow = b->s.w;
  cw = ow < b->s.w ? ow : b->s.w;
  stride = ((ow * bpp + 31) / 32) * 4;
  if (bpp <= 8) {
    ncol = gdib_pal(b, bpp, pal);
    for (i = ncol; i < (1 << bpp); i++) pal[i] = 0;
    if (use == 0) memcpy(bmi + hs, pal, (size_t)(1 << bpp) * 4u); /* DIB_RGB_COLORS */
    *(DWORD*)(bmi + 32) = 0;
  }
  if (!bits) *(int32_t*)(bmi + 4) = b->s.w;
  if (!*(const int32_t*)(bmi + 8)) *(int32_t*)(bmi + 8) = H;
  *(uint16_t*)(bmi + 12) = 1;
  *(DWORD*)(bmi + 20) = (DWORD)(stride * H);
  if (!bits) return H;
  h = *(const int32_t*)(bmi + 8);
  /* DIB section no mesmo formato e mesma paleta: os bits como estao */
  raw = b->dsh && b->dsh->bpp == bpp && (bpp != 16 || !memcmp(b->dsh->mask, mk, 12)) &&
        (bpp > 8 || (b->dsh->ncol == ncol && !memcmp(b->dsh->pal, pal, (size_t)ncol * 4u)));
  for (y = 0; y < lines && (int)(start + y) < H; y++) {
    int t = h < 0 ? (int)(start + y) : H - 1 - (int)(start + y); /* linha pedida, de cima */
    uint8_t* dp = (uint8_t*)bits + (size_t)y * (size_t)stride;
    const uint8_t* sp;
    if (raw) {
      int mem = b->s.bottom_up ? H - 1 - t : t;
      memcpy(dp, b->dsh->bits + (size_t)mem * (size_t)b->dsh->stride,
             (size_t)(stride < b->dsh->stride ? stride : b->dsh->stride));
      continue;
    }
    sp = surf_row(&b->s, t);
    if (bpp <= 8 || cw < ow) memset(dp, 0, (size_t)stride);
    for (x = 0; x < cw; x++, sp += 4) {
      uint8_t B = b->s.rgba ? sp[2] : sp[0], G = sp[1], R = b->s.rgba ? sp[0] : sp[2];
      switch (bpp) {
        case 32: dp[4 * x] = B; dp[4 * x + 1] = G; dp[4 * x + 2] = R; dp[4 * x + 3] = sp[3]; break;
        case 24: dp[3 * x] = B; dp[3 * x + 1] = G; dp[3 * x + 2] = R; break;
        case 16: {
          uint32_t v = mask_put(R, mk[0]) | mask_put(G, mk[1]) | mask_put(B, mk[2]);
          dp[2 * x] = (uint8_t)v;
          dp[2 * x + 1] = (uint8_t)(v >> 8);
          break;
        }
        default: {
          int c = gdib_near(pal, ncol, (uint32_t)B | (uint32_t)G << 8 | (uint32_t)R << 16);
          if (bpp == 8) dp[x] = (uint8_t)c;
          else if (bpp == 4) dp[x >> 1] |= (uint8_t)(x & 1 ? c : c << 4);
          else if (c) dp[x >> 3] |= (uint8_t)(0x80 >> (x & 7));
          break;
        }
      }
    }
  }
  return (int)y;
}
static WINAPI int SetDIBits(HANDLE dc, HANDLE bmp, DWORD start, DWORD lines, const void* bits, const uint8_t* bmi,
                            DWORD use) {
  struct wgdi* b = gdi_of(bmp);
  DWORD y;
  int h, w;
  (void)dc; (void)use;
  if (!b || b->kind != G_BITMAP || !bmi || !bits || *(const uint16_t*)(bmi + 14) != 32) return 0;
  dib_sync_up(b); /* a sombra vai mudar: depois desce para os bits */
  h = *(const int32_t*)(bmi + 8);
  w = *(const int32_t*)(bmi + 4) < b->s.w ? *(const int32_t*)(bmi + 4) : b->s.w;
  for (y = 0; y < lines && (int)(start + y) < b->s.h; y++) {
    int sy = h < 0 ? (int)(start + y) : b->s.h - 1 - (int)(start + y);
    memcpy(surf_row(&b->s, sy), (const uint8_t*)bits + (size_t)y * (size_t)(*(const int32_t*)(bmi + 4)) * 4u,
           (size_t)w * 4u);
  }
  return (int)y;
}

/* ---------- desenho ---------- */
static WINAPI BOOL Rectangle(HANDLE dc, int l, int t, int r, int b) {
  struct wdc* d = dc_of(dc);
  if (!d) return 0;
  if (d->brush && !d->brush->null) dc_fill(d, l, t, r, b, d->brush->color);
  if (d->pen && !d->pen->null) dc_frame(d, l, t, r, b, d->pen->color);
  return 1;
}
static WINAPI int FillRect(HANDLE dc, const struct rect* r, HANDLE brush) {
  struct wdc* d = dc_of(dc);
  int null;
  DWORD c = brush_color(brush, &null);
  if (!d || null) return 0;
  dc_fill(d, r->left, r->top, r->right, r->bottom, c);
  return 1;
}
static WINAPI int FrameRect(HANDLE dc, const struct rect* r, HANDLE brush) {
  struct wdc* d = dc_of(dc);
  int null;
  DWORD c = brush_color(brush, &null);
  if (!d || null) return 0;
  dc_frame(d, r->left, r->top, r->right, r->bottom, c);
  return 1;
}
static WINAPI BOOL DrawFocusRect(HANDLE dc, const struct rect* r) {
  struct wdc* d = dc_of(dc);
  if (d) dc_frame(d, r->left, r->top, r->right, r->bottom, 0x808080);
  return 1;
}
static WINAPI BOOL DrawEdge(HANDLE dc, struct rect* r, DWORD edge, DWORD flags) {
  struct wdc* d = dc_of(dc);
  (void)edge;
  (void)flags;
  if (d) dc_frame(d, r->left, r->top, r->right, r->bottom, 0xA0A0A0);
  return 1;
}
static WINAPI BOOL PatBlt(HANDLE dc, int x, int y, int w, int h, DWORD rop) {
  struct wdc* d = dc_of(dc);
  if (!d) return 0;
  dc_fill(d, x, y, x + w, y + h,
          rop == 0x42 ? 0 : rop == 0xFF0062 ? 0xFFFFFF : d->brush ? d->brush->color : 0);
  return 1;
}
static WINAPI BOOL MoveToEx(HANDLE dc, int x, int y, struct point* old) {
  struct wdc* d = dc_of(dc);
  if (!d) return 0;
  if (old) {
    old->x = d->cur_x;
    old->y = d->cur_y;
  }
  d->cur_x = x;
  d->cur_y = y;
  return 1;
}
/* Origens de janela e viewport (mapeamento MM_TEXT): o ponto logico (x,y)
 * vai para (x - worg + vorg) no dispositivo; guardado direto em ox/oy, que
 * todo desenho ja soma. A VCL usa no PaintControls (MoveWindowOrg). */
static WINAPI BOOL SetWindowOrgEx(HANDLE dc, int x, int y, struct point* old) {
  struct wdc* d = dc_of(dc);
  if (!d) return 0;
  if (old) {
    old->x = d->worg_x;
    old->y = d->worg_y;
  }
  d->ox += d->worg_x - x;
  d->oy += d->worg_y - y;
  d->worg_x = x;
  d->worg_y = y;
  return 1;
}
static WINAPI BOOL GetWindowOrgEx(HANDLE dc, struct point* p) {
  struct wdc* d = dc_of(dc);
  if (!d || !p) return 0;
  p->x = d->worg_x;
  p->y = d->worg_y;
  return 1;
}
static WINAPI BOOL OffsetWindowOrgEx(HANDLE dc, int dx, int dy, struct point* old) {
  struct wdc* d = dc_of(dc);
  if (!d) return 0;
  return SetWindowOrgEx(dc, d->worg_x + dx, d->worg_y + dy, old);
}
static WINAPI BOOL SetViewportOrgEx(HANDLE dc, int x, int y, struct point* old) {
  struct wdc* d = dc_of(dc);
  if (!d) return 0;
  if (old) {
    old->x = d->vorg_x;
    old->y = d->vorg_y;
  }
  d->ox += x - d->vorg_x;
  d->oy += y - d->vorg_y;
  d->vorg_x = x;
  d->vorg_y = y;
  return 1;
}
static WINAPI BOOL GetViewportOrgEx(HANDLE dc, struct point* p) {
  struct wdc* d = dc_of(dc);
  if (!d || !p) return 0;
  p->x = d->vorg_x;
  p->y = d->vorg_y;
  return 1;
}
static WINAPI BOOL OffsetViewportOrgEx(HANDLE dc, int dx, int dy, struct point* old) {
  struct wdc* d = dc_of(dc);
  if (!d) return 0;
  return SetViewportOrgEx(dc, d->vorg_x + dx, d->vorg_y + dy, old);
}
/* MM_TEXT so: extensoes aceitas e ignoradas */
static WINAPI BOOL SetWindowExtEx(HANDLE dc, int x, int y, struct point* old) {
  (void)dc; (void)x; (void)y;
  if (old) old->x = old->y = 1;
  return 1;
}
static WINAPI BOOL SetViewportExtEx(HANDLE dc, int x, int y, struct point* old) { return SetWindowExtEx(dc, x, y, old); }
static WINAPI BOOL GetCurrentPositionEx(HANDLE dc, struct point* p) {
  struct wdc* d = dc_of(dc);
  if (!d || !p) return 0;
  p->x = d->cur_x;
  p->y = d->cur_y;
  return 1;
}
static WINAPI int SetROP2(HANDLE dc, int rop) {
  struct wdc* d = dc_of(dc);
  int old;
  if (!d) return 0;
  old = d->rop2 ? d->rop2 : 13; /* R2_COPYPEN */
  d->rop2 = rop;
  return old;
}
static WINAPI int GetROP2(HANDLE dc) {
  struct wdc* d = dc_of(dc);
  return d && d->rop2 ? d->rop2 : 13;
}
static WINAPI DWORD GetBkColor(HANDLE dc) {
  struct wdc* d = dc_of(dc);
  return d ? d->bk_color : 0xFFFFFF;
}
static WINAPI BOOL UnrealizeObject(HANDLE h) {
  (void)h;
  return 1;
}
/* paleta so em DIB de 8 bits ou menos: as nossas sao de 32 */
static WINAPI unsigned GetDIBColorTable(HANDLE dc, unsigned start, unsigned n, void* colors) {
  (void)dc; (void)start; (void)n; (void)colors;
  return 0;
}
static WINAPI unsigned SetDIBColorTable(HANDLE dc, unsigned start, unsigned n, const void* colors) {
  (void)dc; (void)start; (void)colors;
  return n;
}
static WINAPI BOOL LineTo(HANDLE dc, int x, int y);
static WINAPI BOOL Polyline(HANDLE dc, const struct point* p, int n) {
  int i;
  struct wdc* d = dc_of(dc);
  int sx, sy;
  if (!d || !p || n < 2) return 0;
  sx = d->cur_x;
  sy = d->cur_y;
  MoveToEx(dc, p[0].x, p[0].y, 0);
  for (i = 1; i < n; i++) LineTo(dc, p[i].x, p[i].y);
  d->cur_x = sx;
  d->cur_y = sy;
  return 1;
}
static WINAPI BOOL PolylineTo(HANDLE dc, const struct point* p, unsigned n) {
  unsigned i;
  for (i = 0; p && i < n; i++) LineTo(dc, p[i].x, p[i].y);
  return 1;
}
/* poligono: preenche com o pincel por linhas (par-impar) e contorna com a caneta */
static WINAPI BOOL Polygon(HANDLE dc, const struct point* p, int n) {
  struct wdc* d = dc_of(dc);
  int y, ymin, ymax, i;
  if (!d || !p || n < 2) return 0;
  if (d->brush && !d->brush->null && n >= 3) {
    ymin = ymax = p[0].y;
    for (i = 1; i < n; i++) {
      if (p[i].y < ymin) ymin = p[i].y;
      if (p[i].y > ymax) ymax = p[i].y;
    }
    for (y = ymin; y < ymax && y - ymin < 4096; y++) {
      int xs[64], k = 0, a, b;
      for (i = 0; i < n && k < 64; i++) {
        const struct point* u = &p[i];
        const struct point* v = &p[(i + 1) % n];
        if ((u->y <= y && v->y > y) || (v->y <= y && u->y > y))
          xs[k++] = u->x + (int)((long long)(y - u->y) * (v->x - u->x) / (v->y - u->y));
      }
      for (a = 1; a < k; a++)
        for (b = a; b > 0 && xs[b - 1] > xs[b]; b--) {
          int t = xs[b];
          xs[b] = xs[b - 1];
          xs[b - 1] = t;
        }
      for (a = 0; a + 1 < k; a += 2) dc_fill(d, xs[a], y, xs[a + 1], y + 1, d->brush->color);
    }
  }
  if (d->pen && !d->pen->null) {
    Polyline(dc, p, n);
    dc_line(d, p[n - 1].x, p[n - 1].y, p[0].x, p[0].y, d->pen->color);
  }
  return 1;
}
static WINAPI BOOL PolyPolyline(HANDLE dc, const struct point* p, const DWORD* cnt, DWORD n) {
  DWORD i;
  for (i = 0; p && cnt && i < n; p += cnt[i], i++) Polyline(dc, p, (int)cnt[i]);
  return 1;
}
/* Linha com SetROP2 que inverte (R2_NOT 6, R2_XORPEN 7, R2_NOTXORPEN 10): o
 * grid do Delphi desenha a guia de redimensionar coluna duas vezes em XOR
 * (a segunda apaga). Com a copia simples ficava um rastro de linhas. */
static void dc_line_xor(struct wdc* d, int x0, int y0, int x1, int y1, DWORD c, int rop) {
  struct surf* s = dc_surf(d);
  struct rect clip;
  int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
  int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx - dy, n = 0;
  if (!s) return;
  clip = dc_clip_abs(d);
  if (rop == 6) c = 0xFFFFFF;
  else if (rop == 10) c = ~c & 0xFFFFFF;
  while (n++ < 10000) {
    int px = x0 + d->ox, py = y0 + d->oy;
    if (px >= clip.left && px < clip.right && py >= clip.top && py < clip.bottom && px >= 0 && py >= 0 &&
        px < s->w && py < s->h) {
      uint8_t* p = surf_row(s, py) + px * 4;
      DWORD cur = s->rgba ? (DWORD)p[0] | (DWORD)p[1] << 8 | (DWORD)p[2] << 16
                          : (DWORD)p[2] | (DWORD)p[1] << 8 | (DWORD)p[0] << 16;
      put_px(s, p, (cur ^ c) & 0xFFFFFF);
      p[3] = 255;
    }
    if (x0 == x1 && y0 == y1) break;
    {
      int e2 = 2 * err;
      if (e2 > -dy) {
        err -= dy;
        x0 += sx;
      }
      if (e2 < dx) {
        err += dx;
        y0 += sy;
      }
    }
  }
}
/* Sem paleta toda cor e exata. Antes era stub (0): o DBGrid do Delphi so
 * usa o TextRect direto quando GetNearestColor(cor) = cor; senao desenha
 * por um bitmap a parte, que saia em branco (grades sem titulos nem dados
 * no Lucrativo, 05/12/26). */
static WINAPI DWORD GetNearestColor(HANDLE dc, DWORD c) {
  (void)dc;
  return c & 0xFFFFFF;
}
static WINAPI BOOL LineTo(HANDLE dc, int x, int y) {
  struct wdc* d = dc_of(dc);
  if (!d) return 0;
  if (d->pen && !d->pen->null && (d->rop2 == 6 || d->rop2 == 7 || d->rop2 == 10))
    dc_line_xor(d, d->cur_x, d->cur_y, x, y, d->pen->color, d->rop2);
  else if (d->pen && !d->pen->null) dc_line(d, d->cur_x, d->cur_y, x, y, d->pen->color);
  d->cur_x = x;
  d->cur_y = y;
  return 1;
}
static WINAPI DWORD SetPixel(HANDLE dc, int x, int y, DWORD c) {
  struct wdc* d = dc_of(dc);
  if (d) dc_fill(d, x, y, x + 1, y + 1, c);
  return c;
}
/* Antes era stub (CLR_INVALID): o TBitmap do Delphi acha a cor transparente
 * do glifo lendo o pixel de baixo a esquerda; com o invalido a mascara saia
 * vazia e o fundo dos botoes do Lucrativo aparecia (05/12/26). */
static WINAPI DWORD GetPixel(HANDLE dc, int x, int y) {
  struct wdc* d = dc_of(dc);
  struct surf* s = d ? dc_surf(d) : 0;
  const uint8_t* p;
  if (!s) return 0xFFFFFFFFu; /* CLR_INVALID */
  x += d->ox;
  y += d->oy;
  if (x < 0 || y < 0 || x >= s->w || y >= s->h) return 0xFFFFFFFFu;
  p = surf_row(s, y) + x * 4;
  if (!d->win && d->bitmap && d->bitmap->mono) return p[0] + p[1] + p[2] > 381 ? 0xFFFFFF : 0;
  return s->rgba ? (DWORD)p[0] | (DWORD)p[1] << 8 | (DWORD)p[2] << 16
                 : (DWORD)p[2] | (DWORD)p[1] << 8 | (DWORD)p[0] << 16;
}
static WINAPI BOOL Ellipse(HANDLE dc, int l, int t, int r, int b) { return Rectangle(dc, l, t, r, b); }
static WINAPI BOOL RoundRect(HANDLE dc, int l, int t, int r, int b, int w, int h) {
  (void)w;
  (void)h;
  return Rectangle(dc, l, t, r, b);
}

static void stretch_blt_in(struct wdc* dd, struct wdc* sd, struct surf* d, struct surf* s, int dx, int dy, int dw,
                           int dh, int sx, int sy, int sw, int sh, DWORD rop, struct rect clip);
static WINAPI BOOL StretchBlt(HANDLE ddc, int dx, int dy, int dw, int dh, HANDLE sdc, int sx, int sy, int sw, int sh,
                              DWORD rop) {
  struct wdc* dd = dc_of(ddc);
  struct wdc* sd = dc_of(sdc);
  struct surf* d = dd ? dc_surf(dd) : 0;
  struct surf* s = sd ? dc_surf(sd) : 0;
  struct rect pc[CLIP_PIECES];
  int np, i;
  if (!d || !s) return 0;
  np = dc_clip_pieces(dd, dc_clip_abs(dd), pc, CLIP_PIECES);
  for (i = 0; i < np; i++) stretch_blt_in(dd, sd, d, s, dx, dy, dw, dh, sx, sy, sw, sh, rop, pc[i]);
  return 1;
}
static void stretch_blt_in(struct wdc* dd, struct wdc* sd, struct surf* d, struct surf* s, int dx, int dy, int dw,
                           int dh, int sx, int sy, int sw, int sh, DWORD rop, struct rect clip) {
  int smono, dmono;
  smono = !sd->win && sd->bitmap && sd->bitmap->mono;
  dmono = !dd->win && dd->bitmap && dd->bitmap->mono;
  /* Operacao de raster (ROP3) e cor <-> mono, como o Windows. Antes toda
   * copia era SRCCOPY e sem conversao: a mascara do TBitmap do Delphi
   * (BitBlt colorido -> mono com o fundo = cor transparente) saia colorida e
   * os icones da barra do IBOConsole ficavam com o fundo roxo. So sem esticar. */
  if ((rop != 0xCC0020 || smono != dmono) && dw == sw && dh == sh && dw > 0 && dh > 0) {
    unsigned idx = (rop >> 16) & 0xFF;
    DWORD pc = dd->brush && !dd->brush->null ? dd->brush->color : 0;
    DWORD sbk = sd->bk_color, dbk = dd->bk_color, dtx = dd->text_color;
    int x, y, x0 = dx + dd->ox, y0 = dy + dd->oy, sx0 = sx + sd->ox, sy0 = sy + sd->oy;
    for (y = 0; y < dh; y++) {
      int ty = y0 + y, ssy = sy0 + y;
      uint8_t *drow, *srow;
      if (ty < clip.top || ty >= clip.bottom || ty < 0 || ty >= d->h || ssy < 0 || ssy >= s->h) continue;
      drow = surf_row(d, ty);
      srow = surf_row(s, ssy);
      for (x = 0; x < dw; x++) {
        int tx = x0 + x, ssx = sx0 + x, c;
        uint8_t* dp;
        const uint8_t* sp;
        DWORD sc, dc_, res = 0;
        if (tx < clip.left || tx >= clip.right || tx < 0 || tx >= d->w || ssx < 0 || ssx >= s->w) continue;
        dp = drow + tx * 4;
        sp = srow + ssx * 4;
        sc = s->rgba ? (DWORD)sp[0] | (DWORD)sp[1] << 8 | (DWORD)sp[2] << 16
                     : (DWORD)sp[2] | (DWORD)sp[1] << 8 | (DWORD)sp[0] << 16;
        dc_ = d->rgba ? (DWORD)dp[0] | (DWORD)dp[1] << 8 | (DWORD)dp[2] << 16
                      : (DWORD)dp[2] | (DWORD)dp[1] << 8 | (DWORD)dp[0] << 16;
        if (smono && !dmono) /* bit 1 (branco) -> cor de fundo do destino; 0 -> cor do texto */
          sc = (sp[0] + sp[1] + sp[2] > 381) ? dbk : dtx;
        else if (!smono && dmono) /* a cor de fundo da origem vira branco; o resto, preto */
          sc = (sc & 0xFFFFFF) == (sbk & 0xFFFFFF) ? 0xFFFFFF : 0;
        for (c = 0; c < 8; c++)
          if ((idx >> c) & 1)
            res |= ((c & 4) ? pc : ~pc) & ((c & 2) ? sc : ~sc) & ((c & 1) ? dc_ : ~dc_);
        res &= 0xFFFFFF;
        if (dmono) res = ((res & 0xFF) + ((res >> 8) & 0xFF) + ((res >> 16) & 0xFF) > 381) ? 0xFFFFFF : 0;
        put_px(d, dp, res);
        dp[3] = 255;
      }
    }
    return;
  }
  surf_blit(d, dx + dd->ox, dy + dd->oy, dw, dh, s, sx + sd->ox, sy + sd->oy, sw, sh, &clip);
}
/* WINEDEBUG=2: desenho que vai para uma janela (1o e depois 1 a cada 200) */
static void blit_note(const char* what, HANDLE dc, int w, int h) {
  static volatile int n;
  struct wdc* d = dc_of(dc);
  int k;
  if (wine_debug < 2 || !d || !d->win) return;
  k = __sync_fetch_and_add(&n, 1);
  if (k % 200) return;
  wlogx(what, (uint64_t)(uint32_t)w << 32 | (uint32_t)h);
}
static WINAPI BOOL BitBlt(HANDLE ddc, int dx, int dy, int w, int h, HANDLE sdc, int sx, int sy, DWORD rop) {
  struct wdc* sd = dc_of(sdc);
  blit_note("BitBlt na janela (larg<<32|alt) ", ddc, w, h);
  if (!sd) return PatBlt(ddc, dx, dy, w, h, rop);
  return StretchBlt(ddc, dx, dy, w, h, sdc, sx, sy, w, h, rop);
}
/* AlphaBlend e TransparentBlt pixel a pixel (esticando pelo vizinho mais
 * proximo). Antes as duas eram um StretchBlt simples: o fundo da cor
 * transparente e o alfa dos bitmaps de 32 bits saiam como quadrados
 * coloridos (glifos da barra do Comercial do Lucrativo, 05/12/26).
 * mode 0: TransparentBlt (key = COLORREF que nao e copiada);
 * mode 1: AlphaBlend (key = BLENDFUNCTION: alfa constante no byte 2,
 * AC_SRC_ALPHA no byte 3; o pixel da origem ja vem pre-multiplicado). */
static BOOL blend_blt(HANDLE ddc, int dx, int dy, int dw, int dh, HANDLE sdc, int sx, int sy, int sw, int sh,
                      int mode, DWORD key) {
  struct wdc* dd = dc_of(ddc);
  struct wdc* sd = dc_of(sdc);
  struct surf* d = dd ? dc_surf(dd) : 0;
  struct surf* s = sd ? dc_surf(sd) : 0;
  struct rect clip;
  int x, y, x0, y0, sx0, sy0;
  unsigned ca = (key >> 16) & 0xFF;
  int src_alpha = mode == 1 && ((key >> 24) & 1);
  if (!d || !s || dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return 0;
  clip = dc_clip_abs(dd);
  x0 = dx + dd->ox;
  y0 = dy + dd->oy;
  sx0 = sx + sd->ox;
  sy0 = sy + sd->oy;
  for (y = 0; y < dh; y++) {
    int ty = y0 + y, ssy = sy0 + (int)((int64_t)y * sh / dh);
    uint8_t *drow, *srow;
    if (ty < clip.top || ty >= clip.bottom || ty < 0 || ty >= d->h || ssy < 0 || ssy >= s->h) continue;
    drow = surf_row(d, ty);
    srow = surf_row(s, ssy);
    for (x = 0; x < dw; x++) {
      int tx = x0 + x, ssx = sx0 + (int)((int64_t)x * sw / dw);
      const uint8_t* sp;
      uint8_t* dp;
      unsigned r, g, b;
      if (tx < clip.left || tx >= clip.right || tx < 0 || tx >= d->w || ssx < 0 || ssx >= s->w) continue;
      sp = srow + ssx * 4;
      dp = drow + tx * 4;
      if (s->rgba) {
        r = sp[0];
        g = sp[1];
        b = sp[2];
      } else {
        r = sp[2];
        g = sp[1];
        b = sp[0];
      }
      if (mode == 0) {
        if ((r | g << 8 | b << 16) == (key & 0xFFFFFF)) continue;
        put_px(d, dp, r | g << 8 | b << 16);
        dp[3] = 255;
      } else {
        unsigned a = src_alpha ? sp[3] * ca / 255 : ca, dr, dg, db, inv;
        if (!a) continue;
        if (!src_alpha) { /* sem alfa por pixel: mistura comum */
          r = r * ca / 255;
          g = g * ca / 255;
          b = b * ca / 255;
        } else if (ca != 255) {
          r = r * ca / 255;
          g = g * ca / 255;
          b = b * ca / 255;
        }
        if (d->rgba) {
          dr = dp[0];
          dg = dp[1];
          db = dp[2];
        } else {
          dr = dp[2];
          dg = dp[1];
          db = dp[0];
        }
        inv = 255 - a;
        r += dr * inv / 255;
        g += dg * inv / 255;
        b += db * inv / 255;
        put_px(d, dp, (r > 255 ? 255 : r) | (g > 255 ? 255 : g) << 8 | (b > 255 ? 255 : b) << 16);
        dp[3] = 255;
      }
    }
  }
  return 1;
}
static WINAPI BOOL AlphaBlend(HANDLE ddc, int dx, int dy, int dw, int dh, HANDLE sdc, int sx, int sy, int sw, int sh,
                              DWORD fn) {
  return blend_blt(ddc, dx, dy, dw, dh, sdc, sx, sy, sw, sh, 1, fn);
}
static WINAPI BOOL TransparentBlt(HANDLE ddc, int dx, int dy, int dw, int dh, HANDLE sdc, int sx, int sy, int sw, int sh,
                                  DWORD key) {
  return blend_blt(ddc, dx, dy, dw, dh, sdc, sx, sy, sw, sh, 0, key);
}

/* ImageList (uimisc.c): copia os pixels de um bitmap em B,G,R,A, de cima
 * para baixo, num bloco novo (k_malloc; quem chama solta). 0 se nao e bitmap. */
int gdi_bitmap_bgra(HANDLE bmp, uint8_t** out, int* w, int* h) {
  struct wgdi* b = gdi_of(bmp);
  int x, y;
  uint8_t* p;
  if (!b || b->kind != G_BITMAP || !b->s.px || b->s.w < 1 || b->s.h < 1) return 0;
  dib_sync_up(b);
  p = (uint8_t*)k_malloc((unsigned)b->s.w * (unsigned)b->s.h * 4u);
  if (!p) return 0;
  for (y = 0; y < b->s.h; y++) {
    const uint8_t* sp = surf_row(&b->s, y);
    uint8_t* dp = p + (size_t)y * (size_t)b->s.w * 4u;
    for (x = 0; x < b->s.w; x++, sp += 4, dp += 4) {
      dp[0] = b->s.rgba ? sp[2] : sp[0];
      dp[1] = sp[1];
      dp[2] = b->s.rgba ? sp[0] : sp[2];
      dp[3] = sp[3];
    }
  }
  *out = p;
  *w = b->s.w;
  *h = b->s.h;
  return 1;
}
/* ImageList_Draw: pixels B,G,R,A (A = opacidade; 0 nao desenha) em (x,y) do
 * DC, com a origem e o recorte dele. stride em pixels. */
void gdi_draw_bgra(HANDLE dc, int x, int y, const uint8_t* px, int w, int h, int stride) {
  struct wdc* d = dc_of(dc);
  struct surf* s = d ? dc_surf(d) : 0;
  struct rect c;
  int i, j, cl = 0, ct = 0, cr, cb;
  if (!s || !s->px || !px) return;
  c = dc_clip_abs(d);
  cr = s->w;
  cb = s->h;
  if (c.left > cl) cl = c.left;
  if (c.top > ct) ct = c.top;
  if (c.right < cr) cr = c.right;
  if (c.bottom < cb) cb = c.bottom;
  x += d->ox;
  y += d->oy;
  for (j = 0; j < h; j++) {
    int ty = y + j;
    uint8_t* row;
    const uint8_t* sp = px + (size_t)j * (size_t)stride * 4u;
    if (ty < ct || ty >= cb) continue;
    row = surf_row(s, ty);
    for (i = 0; i < w; i++, sp += 4) {
      int tx = x + i;
      unsigned a = sp[3];
      uint8_t* dp;
      uint8_t r = sp[2], g = sp[1], b = sp[0];
      if (!a || tx < cl || tx >= cr) continue;
      dp = row + tx * 4;
      if (a < 255) {
        uint8_t dr = s->rgba ? dp[0] : dp[2], db = s->rgba ? dp[2] : dp[0];
        r = (uint8_t)((r * a + dr * (255u - a)) / 255u);
        g = (uint8_t)((g * a + dp[1] * (255u - a)) / 255u);
        b = (uint8_t)((b * a + db * (255u - a)) / 255u);
      }
      dp[0] = s->rgba ? r : b;
      dp[1] = g;
      dp[2] = s->rgba ? b : r;
      dp[3] = 255;
    }
  }
}

/* ---------- bitmaps ---------- */
struct wgdi* bitmap_from_dib(const uint8_t* bih, const uint8_t* bits) {
  int32_t w = *(const int32_t*)(bih + 4), h = *(const int32_t*)(bih + 8);
  int bpp = *(const uint16_t*)(bih + 14);
  uint32_t hsz = *(const uint32_t*)bih, ncol = *(const uint32_t*)(bih + 32);
  const uint8_t* pal = bih + hsz;
  struct wgdi* b;
  int x, y, ah = h < 0 ? -h : h, stride;
  if (w <= 0 || !h || w > 8192 || ah > 8192) return 0;
  if (bpp <= 8 && !ncol) ncol = 1u << bpp;
  if (!bits) bits = pal + (bpp <= 8 ? ncol * 4 : 0) + (*(const uint32_t*)(bih + 16) == 3 ? 12 : 0);
  b = obj_new(G_BITMAP);
  if (!b || !surf_alloc(&b->s, w, ah, 0)) return 0;
  stride = ((w * bpp + 31) / 32) * 4;
  for (y = 0; y < ah; y++) {
    const uint8_t* src = bits + (size_t)stride * (size_t)(h > 0 ? ah - 1 - y : y);
    uint8_t* dst = b->s.px + (size_t)y * (size_t)w * 4u;
    for (x = 0; x < w; x++) {
      const uint8_t* c;
      uint8_t idx;
      switch (bpp) {
        case 32: c = src + x * 4; break;
        case 24: c = src + x * 3; break;
        case 8: idx = src[x]; c = pal + 4 * idx; break;
        case 4: idx = (uint8_t)((src[x / 2] >> ((x & 1) ? 0 : 4)) & 15); c = pal + 4 * idx; break;
        case 1: idx = (uint8_t)((src[x / 8] >> (7 - (x & 7))) & 1); c = pal + 4 * idx; break;
        default: c = 0;
      }
      if (!c) continue;
      dst[x * 4 + 0] = c[0];
      dst[x * 4 + 1] = c[1];
      dst[x * 4 + 2] = c[2];
      dst[x * 4 + 3] = 255;
    }
  }
  return b;
}
static WINAPI HANDLE CreateDIBSection(HANDLE dc, const uint8_t* bmi, DWORD usage, void** bits, HANDLE sec, DWORD off) {
  struct wgdi* b = obj_new(G_BITMAP);
  int w = *(const int32_t*)(bmi + 4), h = *(const int32_t*)(bmi + 8);
  int bpp = *(const uint16_t*)(bmi + 14);
  (void)dc;
  if (b) b->isdib = 1;
  if (b && w > 0 && h && (bpp == 1 || bpp == 4 || bpp == 8 || bpp == 16 || bpp == 24)) {
    struct dibsh* nd = 0;
    if (!surf_alloc(&b->s, w, h < 0 ? -h : h, 0) ||
        !(nd = dib_new(b, bmi, w, h < 0 ? -h : h, bpp, usage, sec, off))) {
      static int said;
      if (!said) {
        said = 1;
        wlogx("CreateDIBSection: sem memoria ou secao pequena, bpp ", (uint64_t)bpp);
        wlogx("  largura<<32|altura ", ((uint64_t)(uint32_t)w << 32) | (uint32_t)h);
        wlogx("  secao ", (uint64_t)(uintptr_t)sec);
      }
      if (b->s.px) k_free(b->s.px);
      if (b->sec) {
        void wsection_release(void* ref); /* map.c */
        wsection_release(b->sec);
        b->sec = 0;
      }
      b->magic = 0;
      k_free(b);
      if (bits) *bits = 0;
      wset_lasterr(ERROR_NOT_ENOUGH_MEMORY);
      return 0;
    }
    b->dsh = nd;
    b->s.bottom_up = h > 0;
    dib_up(b);
    if (bits) *bits = b->dsh->bits;
    return b;
  }
  if (!b || bpp != 32 || w <= 0 || !h) {
    static int said;
    if (wine_debug || !said) {
      said = 1;
      wlogx("CreateDIBSection: formato nao suportado, bpp ", (uint64_t)bpp);
      wlogx("  largura<<32|altura ", ((uint64_t)(uint32_t)w << 32) | (uint32_t)h);
    }
    if (bits) *bits = 0;
    return 0;
  }
  if (sec) {
    /* pixels dentro da secao (memoria compartilhada): o compositor do
     * Chromium desenha la e o BitBlt daqui le o mesmo lugar */
    uint8_t* wsection_ptr(HANDLE sec, uint64_t off, uint64_t need, void** ref); /* map.c */
    int ah = h < 0 ? -h : h;
    uint8_t* px = wsection_ptr(sec, off, (uint64_t)w * (uint64_t)ah * 4u, &b->sec);
    if (!px) {
      if (wine_debug) wlogx("CreateDIBSection: secao invalida ou pequena ", (uint64_t)(uintptr_t)sec);
      if (bits) *bits = 0;
      return 0;
    }
    b->s.px = px;
    b->s.w = w;
    b->s.h = ah;
    b->s.rgba = 0;
    b->s.foreign = 1;
    b->s.bottom_up = h > 0;
    if (bits) *bits = px;
    return b;
  }
  if (!surf_alloc(&b->s, w, h < 0 ? -h : h, 0)) return 0;
  b->s.bottom_up = h > 0;
  if (bits) *bits = b->s.px;
  return b;
}
static WINAPI HANDLE CreateCompatibleBitmap(HANDLE dc, int w, int h) {
  struct wgdi* b = obj_new(G_BITMAP);
  struct wdc* d = dc_of(dc);
  if (!b || !surf_alloc(&b->s, w, h, 0)) return 0;
  /* DC de bitmap mono sai mono; DC de memoria ainda com o bitmap de estoque
   * (1x1 monocromatico no Windows) tambem. O TBitmap do Delphi monta a mascara
   * dos glifos assim: saia colorida, a conversao para mono nao acontecia e o
   * fundo (cor transparente) dos botoes do Lucrativo aparecia (05/12/26). */
  if (d && !d->win && (d->bitmap ? d->bitmap->mono : d->memdc)) b->mono = 1;
  return b;
}
/* CreateDIBitmap(dc, cabecalho, CBM_INIT, bits, BITMAPINFO, uso): uma DIB
 * section no formato dos bits (1/4/8/16/24/32, com a paleta), com os bits
 * copiados. O TBitmap do Delphi carrega assim as imagens dos formularios; com
 * o stub (0, erro 120) o COMERCIAL parava em "Error reading
 * Image1.Picture.Data". RLE: bitmap vazio do tamanho pedido. */
static WINAPI HANDLE CreateDIBitmap(HANDLE dc, const uint8_t* bih, DWORD init, const void* bits, const uint8_t* bmi,
                                    DWORD use) {
  int w, h, bw, bh, bpp;
  DWORD comp;
  void* px = 0;
  struct wgdi* b;
  size_t stride;
  if (!bih) {
    wset_lasterr(ERROR_INVALID_PARAMETER);
    return 0;
  }
  w = *(const int32_t*)(bih + 4);
  h = *(const int32_t*)(bih + 8);
  if (h < 0) h = -h;
  if (w <= 0 || h <= 0) return CreateCompatibleBitmap(dc, 1, 1);
  if (!(init & 4) || !bits || !bmi) return CreateCompatibleBitmap(dc, w, h); /* CBM_INIT */
  bw = *(const int32_t*)(bmi + 4);
  bh = *(const int32_t*)(bmi + 8);
  bpp = *(const uint16_t*)(bmi + 14);
  comp = *(const DWORD*)(bmi + 16);
  if (bw <= 0 || !bh || (comp != 0 && comp != 3)) { /* BI_RGB, BI_BITFIELDS */
    if (wine_debug) wlogx("CreateDIBitmap: compressao nao suportada ", comp);
    return CreateCompatibleBitmap(dc, w, h);
  }
  b = (struct wgdi*)CreateDIBSection(dc, bmi, use, &px, 0, 0);
  if (!b || !px) return CreateCompatibleBitmap(dc, w, h);
  stride = (((size_t)bw * (size_t)bpp + 31u) / 32u) * 4u;
  memcpy(px, bits, stride * (size_t)(bh < 0 ? -bh : bh));
  if (b->dsh) dib_up(b);
  return b;
}
static WINAPI HANDLE CreateBitmap(int w, int h, DWORD planes, DWORD bpp, const void* bits) {
  struct wgdi* b = obj_new(G_BITMAP);
  if (!b || !surf_alloc(&b->s, w, h, 0)) return 0;
  if (bits && bpp == 32) memcpy(b->s.px, bits, (size_t)w * (size_t)h * 4u);
  if (bpp == 1 && planes == 1) { /* monocromatico: linhas de 16 bits, bit 1 = branco */
    int x, y;
    b->mono = 1;
    for (y = 0; y < b->s.h; y++) {
      const uint8_t* row = bits ? (const uint8_t*)bits + (size_t)y * (size_t)(((w + 15) / 16) * 2) : 0;
      for (x = 0; x < b->s.w; x++) {
        uint8_t v = row && ((row[x >> 3] >> (7 - (x & 7))) & 1) ? 255 : 0;
        uint8_t* p = b->s.px + ((size_t)y * (size_t)b->s.w + (size_t)x) * 4u;
        p[0] = p[1] = p[2] = v;
        p[3] = 255;
      }
    }
  }
  return b;
}
static WINAPI int SetDIBitsToDevice(HANDLE dc, int dx, int dy, DWORD w, DWORD h, int sx, int sy, DWORD start,
                                    DWORD lines, const void* bits, const uint8_t* bmi, DWORD use) {
  struct wdc* d = dc_of(dc);
  struct wgdi* b;
  struct surf* ds;
  (void)start;
  blit_note("SetDIBitsToDevice na janela ", dc, (int)w, (int)h);
  (void)use;
  if (!d || !(ds = dc_surf(d))) return 0;
  b = bitmap_from_dib(bmi, (const uint8_t*)bits);
  if (!b) return 0;
  {
    struct rect pc[CLIP_PIECES];
    int np = dc_clip_pieces(d, dc_clip_abs(d), pc, CLIP_PIECES), i;
    for (i = 0; i < np; i++) surf_blit(ds, dx + d->ox, dy + d->oy, (int)w, (int)h, &b->s, sx, sy, (int)w, (int)h, &pc[i]);
  }
  DeleteObject(b);
  return (int)lines;
}
static WINAPI int StretchDIBits(HANDLE dc, int dx, int dy, int dw, int dh, int sx, int sy, int sw, int sh,
                                const void* bits, const uint8_t* bmi, DWORD use, DWORD rop) {
  struct wdc* d = dc_of(dc);
  struct wgdi* b;
  struct surf* ds;
  (void)use;
  blit_note("StretchDIBits na janela ", dc, dw, dh);
  (void)rop;
  if (!d || !(ds = dc_surf(d))) return 0;
  b = bitmap_from_dib(bmi, (const uint8_t*)bits);
  if (!b) return 0;
  {
    struct rect pc[CLIP_PIECES];
    int np = dc_clip_pieces(d, dc_clip_abs(d), pc, CLIP_PIECES), i;
    for (i = 0; i < np; i++) surf_blit(ds, dx + d->ox, dy + d->oy, dw, dh, &b->s, sx, sy, sw, sh, &pc[i]);
  }
  DeleteObject(b);
  return dh;
}
static WINAPI HANDLE LoadBitmapW(HANDLE inst, const wchar16* name) {
  struct wmod* m = pe_from_handle(inst);
  uint32_t size = 0;
  const uint8_t* e = m ? pe_find_resource(m, 2, (uintptr_t)name, &size) : 0; /* RT_BITMAP */
  if (!e) return 0;
  return bitmap_from_dib(m->base + *(const uint32_t*)e, 0);
}

/* ---------- texto ---------- */
static int font_bold(struct wdc* d) { return d->font && d->font->bold; }
/* fonte criada pelo programa (CreateFont): mede e desenha no tamanho dela;
 * as de estoque (altura 0) ficam na da interface */
static const struct tfont* dc_tfont(struct wdc* d) {
  struct wgdi* f = d ? d->font : 0;
  if (!f || f->stock || !f->height) return 0;
  return text_font(f->cell ? f->height : -f->height);
}

static WINAPI BOOL ExtTextOutW(HANDLE dc, int x, int y, DWORD opt, const struct rect* r, const wchar16* s, DWORD n,
                               const int* dx) {
  struct wdc* d = dc_of(dc);
  struct surf* su;
  struct rect clip;
  int w;
  const struct tfont* F;
  DWORD i;
  if (!d || !(su = dc_surf(d))) return 0;
  if (r && (opt & 2)) dc_fill(d, r->left, r->top, r->right, r->bottom, d->bk_color); /* ETO_OPAQUE */
  if (!s || !n) return 1;
  F = dc_tfont(d);
  if (dx) { /* lpDx: avanco de cada caractere (SynEdit, grades: celulas fixas) */
    for (w = 0, i = 0; i < n; i++) w += dx[(opt & 0x2000) ? i * 2 : i]; /* ETO_PDY: pares x,y */
  } else {
    w = text_width_f(F, s, (int)n);
  }
  if (d->align & 6) x -= (d->align & 2) ? w : w / 2; /* TA_RIGHT / TA_CENTER */
  if (d->bk_mode == 2 && !(opt & 2)) dc_fill(d, x, y, x + w, y + text_height_f(F), d->bk_color);
  clip = dc_clip_abs(d);
  if (r && (opt & 4)) { /* ETO_CLIPPED */
    struct rect c2 = {r->left + d->ox, r->top + d->oy, r->right + d->ox, r->bottom + d->oy};
    if (c2.left > clip.left) clip.left = c2.left;
    if (c2.top > clip.top) clip.top = c2.top;
    if (c2.right < clip.right) clip.right = c2.right;
    if (c2.bottom < clip.bottom) clip.bottom = c2.bottom;
  }
  if (dx) {
    int cx = x;
    for (i = 0; i < n; i++) {
      /* a fonte daqui e proporcional: centrada na celula, "I" e "l" nao
       * deixam buraco do lado direito ("CODI GO") */
      int adv = dx[(opt & 0x2000) ? i * 2 : i], gw = text_width_f(F, s + i, 1), off = 0;
      if (gw < adv) off = (adv - gw) / 2;
      text_draw_f(F, su, &clip, cx + off + d->ox, y + d->oy, s + i, 1, d->text_color, font_bold(d));
      cx += adv;
    }
    return 1;
  }
  text_draw_f(F, su, &clip, x + d->ox, y + d->oy, s, (int)n, d->text_color, font_bold(d));
  return 1;
}
static WINAPI BOOL TextOutW(HANDLE dc, int x, int y, const wchar16* s, int n) {
  return ExtTextOutW(dc, x, y, 0, 0, s, (DWORD)n, 0);
}
/* Versoes A: o texto e ANSI (Latin-1, um byte por caractere, como o a2w), nao
 * UTF-8; o lpDx tem uma entrada por byte, que aqui e um caractere. Sem a
 * ExtTextOutA o SynEdit do IBOConsole (Delphi 6) nao pintava nada: a aba
 * Metadata ficava com barras cinzas no lugar das linhas. */
static wchar16* gdi_a2w(const char* s, int n, wchar16* buf, int cap) {
  wchar16* w = n < cap ? buf : (wchar16*)k_malloc((unsigned)(n + 1) * 2u);
  int i;
  if (!w) return 0;
  for (i = 0; i < n; i++) w[i] = (uint8_t)s[i];
  w[n] = 0;
  return w;
}
static WINAPI BOOL ExtTextOutA(HANDLE dc, int x, int y, DWORD opt, const struct rect* r, const char* s, DWORD n,
                               const int* dx) {
  wchar16 buf[512];
  wchar16* w;
  BOOL ok;
  if (!s || !n) return ExtTextOutW(dc, x, y, opt, r, 0, 0, dx);
  w = gdi_a2w(s, (int)n, buf, 512);
  if (!w) return 0;
  ok = ExtTextOutW(dc, x, y, opt & ~0x10u /* ETO_GLYPH_INDEX */, r, w, n, dx);
  if (w != buf) k_free(w);
  return ok;
}
static WINAPI BOOL TextOutA(HANDLE dc, int x, int y, const char* s, int n) {
  if (n < 0) n = s ? (int)strlen(s) : 0;
  return ExtTextOutA(dc, x, y, 0, 0, s, (DWORD)n, 0);
}
static WINAPI int DrawTextW(HANDLE dc, const wchar16* s, int n, struct rect* r, DWORD fmt) {
  struct wdc* d = dc_of(dc);
  struct surf* su;
  struct rect rr, clip;
  int h;
  if (!d || !s) return 0;
  su = dc_surf(d);
  rr.left = r->left + d->ox;
  rr.right = r->right + d->ox;
  rr.top = r->top + d->oy;
  rr.bottom = r->bottom + d->oy;
  if (fmt & DT_CALCRECT) {
    int len = n < 0 ? (int)wstrlen16(s) : n;
    h = text_box_f(dc_tfont(d), 0, 0, &rr, s, n, 0, 0, fmt);
    if (fmt & DT_SINGLELINE || !(fmt & DT_WORDBREAK)) r->right = r->left + text_width_f(dc_tfont(d), s, len);
    r->bottom = r->top + h;
    return h;
  }
  if (!su) return 0;
  clip = dc_clip_abs(d);
  if (d->bk_mode == 2) dc_fill(d, r->left, r->top, r->right, r->bottom, d->bk_color);
  return text_box_f(dc_tfont(d), su, &clip, &rr, s, n, d->text_color, font_bold(d), fmt);
}
static WINAPI int DrawTextExW(HANDLE dc, wchar16* s, int n, struct rect* r, DWORD fmt, void* p) {
  (void)p;
  return DrawTextW(dc, s, n, r, fmt);
}
struct size {
  int32_t cx, cy;
};
static WINAPI BOOL GetTextExtentPoint32W(HANDLE dc, const wchar16* s, int n, struct size* sz) {
  const struct tfont* F = dc_tfont(dc_of(dc));
  sz->cx = text_width_f(F, s, n);
  sz->cy = text_height_f(F);
  return 1;
}
/* GetTextExtentPoint (sem 32): o mesmo calculo */
static WINAPI BOOL GetTextExtentPointW(HANDLE dc, const wchar16* s, int n, struct size* sz) {
  return GetTextExtentPoint32W(dc, s, n, sz);
}
/* RectVisible: o retangulo (logico) cai dentro do recorte do DC? A VCL so
 * pinta um controle grafico (TLabel, TImage...) se der verdadeiro. */
static WINAPI BOOL RectVisible(HANDLE dc, const struct rect* r) {
  struct wdc* d = dc_of(dc);
  struct rect c;
  if (!d || !r) return 0;
  c = dc_clip_abs(d);
  return r->left + d->ox < c.right && r->right + d->ox > c.left && r->top + d->oy < c.bottom &&
         r->bottom + d->oy > c.top;
}
static WINAPI BOOL PtVisible(HANDLE dc, int x, int y) {
  struct rect r;
  r.left = x;
  r.top = y;
  r.right = x + 1;
  r.bottom = y + 1;
  return RectVisible(dc, &r);
}
static WINAPI BOOL GetTextExtentExPointW(HANDLE dc, const wchar16* s, int n, int max, int* fit, int* dx,
                                         struct size* sz) {
  int i, w = 0;
  const struct tfont* F = dc_tfont(dc_of(dc));
  for (i = 0; i < n; i++) {
    int cw = text_width_f(F, s + i, 1);
    if (fit && w + cw > max && *fit == 0) *fit = i;
    w += cw;
    if (dx) dx[i] = w;
  }
  if (fit && (*fit == 0 || w <= max)) *fit = w <= max ? n : *fit;
  sz->cx = w;
  sz->cy = text_height_f(F);
  return 1;
}
static WINAPI BOOL GetTextMetricsW(HANDLE dc, int32_t* tm) {
  const struct tfont* F = dc_tfont(dc_of(dc));
  memset(tm, 0, 60);
  tm[0] = text_height_f(F);          /* tmHeight */
  tm[1] = text_ascent_f(F);          /* tmAscent */
  tm[2] = text_height_f(F) - text_ascent_f(F); /* tmDescent */
  tm[5] = 6;                         /* tmAveCharWidth */
  tm[6] = 12;                        /* tmMaxCharWidth */
  if (F) {
    static const wchar16 x[] = {'x'}, mw[] = {'W'};
    tm[5] = text_width_f(F, x, 1);
    tm[6] = text_width_f(F, mw, 1);
  }
  tm[7] = 400;                       /* tmWeight */
  return 1;
}
static WINAPI int GetTextFaceW(HANDLE dc, int n, wchar16* buf) {
  static const wchar16 face[] = {'S', 'e', 'g', 'o', 'e', ' ', 'U', 'I', 0};
  (void)dc;
  if (buf && n >= 9) memcpy(buf, face, sizeof(face));
  return 8;
}

/* ---------- GDI+ : GdiplusStartup e as imagens (PNG) em uimisc.c ---------- */
static WINAPI void GdiplusShutdown(uintptr_t token) { (void)token; }
static WINAPI int GdipNotImplemented(void) { return 6; } /* NotImplemented */
static WINAPI void* GdipAlloc(size_t n) { return k_malloc((unsigned)(n ? n : 1)); }
static WINAPI void GdipFree(void* p) {
  if (p) k_free(p);
}

#define S(n) {#n, (void*)n}
const struct wine_sym gdi_syms[] = {
    S(CreateRectRgn), S(CreateRectRgnIndirect), S(SetRectRgn), S(GetRgnBox), S(GetRegionData), S(CombineRgn), S(EqualRgn),
    S(ExtSelectClipRgn), S(GetClipBox), S(GetClipRgn), S(SetGraphicsMode), S(SetWorldTransform),
    S(ModifyWorldTransform), S(GetWorldTransform), S(GetDIBits), S(SetDIBits), {"GdiAlphaBlend", (void*)AlphaBlend},
    S(GetDC), S(GetWindowDC), S(CreateDCW), S(CreateDCA), S(ReleaseDC), S(CreateCompatibleDC), S(DeleteDC), S(SaveDC), S(RestoreDC),
    S(CreateSolidBrush), S(CreateBrushIndirect), S(GetSysColorBrush), S(GetSysColor), S(CreatePen),
    S(CreateFontIndirectW), S(CreateFontW), {"GetStockObject", (void*)wGetStockObject}, S(SetDCBrushColor), S(SetDCPenColor), S(GetDCBrushColor), S(GetDCPenColor),
    S(GdiFlush), {"SelectObject", (void*)wSelectObject}, S(DeleteObject), S(GetObjectW), S(GetObjectType), S(GetCurrentObject),
    S(SetBkMode), S(SetBkColor), S(SetTextColor), S(GetTextColor), S(SetTextAlign), S(SetStretchBltMode),
    S(SetMapMode), S(SetBrushOrgEx), S(GetDeviceCaps), S(IntersectClipRect), S(SelectClipRgn), S(Rectangle),
    S(FillRect), S(FrameRect), S(DrawFocusRect), S(DrawEdge), S(PatBlt), S(MoveToEx), S(LineTo), S(GetTextExtentPointW), S(RectVisible), S(PtVisible), S(SetWindowOrgEx), S(GetWindowOrgEx), S(OffsetWindowOrgEx), S(SetViewportOrgEx),
    S(GetViewportOrgEx), S(OffsetViewportOrgEx), S(SetWindowExtEx), S(SetViewportExtEx), S(GetCurrentPositionEx),
    S(SetROP2), S(GetROP2), S(GetBkColor), S(UnrealizeObject), S(GetDIBColorTable), S(SetDIBColorTable), S(Polyline),
    S(PolylineTo), S(Polygon), S(PolyPolyline), S(CreatePenIndirect), S(ExtCreatePen), S(SetPixel), S(GetPixel), S(GetNearestColor),
    S(Ellipse), S(RoundRect), S(StretchBlt), S(BitBlt), S(AlphaBlend), S(TransparentBlt), S(CreateDIBSection),
    S(CreateCompatibleBitmap), S(CreateDIBitmap), S(CreateBitmap), S(SetDIBitsToDevice), S(StretchDIBits), S(LoadBitmapW),
    S(ExtTextOutW), S(ExtTextOutA), S(TextOutW), S(TextOutA), S(DrawTextW), S(DrawTextExW), S(GetTextExtentPoint32W),
    S(GetTextExtentExPointW), S(GetTextMetricsW), S(GetTextFaceW), S(GdiplusShutdown), S(GdipAlloc), /* o resto do GDI+: uimisc.c */
    S(GdipFree),
    {0, 0}};
