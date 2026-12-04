/* docview.c - desenho de um doc_t (html.c) numa area de janela, pelas funcoes
 * de desenho de quem chama (docview.h). Usado pelo BROWSER.EXE (GUI.DLL) e
 * pelo WINE.DLL (GDI). Sem estado proprio: nada de static. */
#include "docview.h"

int dv_rows(const dv_geom_t* g) {
  int r = g->ch > 0 ? g->h / g->ch : 1;
  return r < 1 ? 1 : r;
}

int dv_max_scroll(const doc_t* d, const dv_geom_t* g) {
  int m = d->nlines - dv_rows(g);
  return m > 0 ? m : 0;
}

int dv_cell_at(const dv_geom_t* g, int px, int py, int* line, int* col) {
  if (px < g->x || py < g->y || px >= g->x + g->w || py >= g->y + g->h || g->cw <= 0 || g->ch <= 0) return 0;
  *line = g->scroll + (py - g->y) / g->ch;
  *col = (px - g->x - g->margin) / g->cw;
  if (px - g->x - g->margin < 0) *col = -1;
  return 1;
}

static void rects(const doc_t* d, const dv_geom_t* g, const dv_ops_t* o, int rows) {
  int i, ax1 = g->x + g->w, ay1 = g->y + g->h;
  for (i = 0; i < d->nrects; i++) {
    const doc_rect_t* q = &d->rects[i];
    int y0, y1, x0, x1, cy0, cy1, cx0, cx1;
    if (!q->flags || q->line1 < q->line0) continue;
    if (q->line1 < g->scroll || q->line0 > g->scroll + rows) continue;
    y0 = g->y + (q->line0 - g->scroll) * g->ch;
    y1 = g->y + (q->line1 + 1 - g->scroll) * g->ch;
    x0 = g->x + g->margin + q->col0 * g->cw - g->cw / 2;
    x1 = g->x + g->margin + q->col1 * g->cw + g->cw / 2;
    cy0 = y0 < g->y ? g->y : y0;
    cy1 = y1 > ay1 ? ay1 : y1;
    cx0 = x0 < g->x ? g->x : x0;
    cx1 = x1 > ax1 ? ax1 : x1;
    if (cx1 <= cx0 || cy1 <= cy0) continue;
    if (q->flags & RECT_FILL) o->fill(o->ctx, cx0, cy0, cx1 - cx0, cy1 - cy0, q->bg);
    if ((q->flags & RECT_TOP) && y0 >= cy0) o->fill(o->ctx, cx0, y0, cx1 - cx0, 1, q->border);
    if ((q->flags & RECT_BOTTOM) && y1 - 1 < cy1) o->fill(o->ctx, cx0, y1 - 1, cx1 - cx0, 1, q->border);
    if ((q->flags & RECT_LEFT) && x0 >= cx0) o->fill(o->ctx, x0, cy0, 1, cy1 - cy0, q->border);
    if ((q->flags & RECT_RIGHT) && x1 - 1 < cx1) o->fill(o->ctx, x1 - 1, cy0, 1, cy1 - cy0, q->border);
  }
}

void dv_draw(const doc_t* d, const dv_geom_t* g, const dv_ops_t* o) {
  int rows = dv_rows(g), i;
  o->fill(o->ctx, g->x, g->y, g->w, g->h, d->page_bg);
  rects(d, g, o, rows);
  for (i = doc_first_run(d, g->scroll); i < d->nruns; i++) {
    const run_t* r = &d->runs[i];
    int y, x;
    if (r->line >= g->scroll + rows) break;
    y = g->y + (r->line - g->scroll) * g->ch;
    x = g->x + g->margin + r->col * g->cw;
    if (r->flags & RUN_HR) {
      o->fill(o->ctx, x, y + g->ch / 2, r->len * g->cw, 1, 0x808080);
      continue;
    }
    if (r->flags & RUN_IMG) {
      /* uma vez por figura: na linha de cima ou na primeira visivel */
      int first = r->img_row == 0 || r->line == g->scroll;
      if (first && r->img >= 0 && r->img < d->nimgs) {
        int top = r->line - r->img_row;
        int iy = g->y + (top - g->scroll) * g->ch;
        int iw = r->len * g->cw;
        int ih = d->imgs[r->img].lines * g->ch;
        if (!o->image || !o->image(o->ctx, r->img, x, iy, iw, ih, g->y, g->h)) {
          int y0 = iy < g->y ? g->y : iy;
          int y1 = iy + ih;
          if (y1 > g->y + g->h) y1 = g->y + g->h;
          if (y1 > y0) o->fill(o->ctx, x, y0, iw, y1 - y0, 0xC0C0C0);
        }
      }
      continue;
    }
    {
      unsigned bg = 0xFFFFFF;
      int tf = DV_NOBG;
      if (r->flags & RUN_BG) {
        bg = r->bg;
        tf = 0;
      }
      if (r->flags & RUN_BOLD) tf |= DV_BOLD;
      if (r->flags & RUN_ULINE) tf |= DV_ULINE;
      if (r->field >= 0 && r->field < d->nfields && o->field && o->field(o->ctx, r, x, y, bg, tf)) continue;
      o->text(o->ctx, x, y, d->text + r->off, r->len, r->color, bg, tf);
    }
  }
}
