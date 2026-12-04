/* docview.h - desenho de um doc_t (html.c) numa area de janela: fundos e
 * bordas de blocos e celulas, texto, linhas e figuras.
 *
 * O BROWSER.EXE (main.c) desenha com a GUI.DLL. O WINE.DLL (wine/dll/mshtml.c,
 * o "Internet Explorer" que os programas Windows embutem, como as paginas de
 * propriedades do FlameRobin) desenha com o GDI. Os dois usam o mesmo html.c
 * e este arquivo: o que melhorar aqui aparece nos dois. */
#ifndef DOCVIEW_H
#define DOCVIEW_H

#include "browser.h"

#define DV_BOLD  1
#define DV_ULINE 2
#define DV_NOBG  4

typedef struct {
  void* ctx;
  /* retangulo cheio, ja recortado na area */
  void (*fill)(void* ctx, int x, int y, int w, int h, unsigned rgb);
  /* n bytes do texto do documento (a codificacao que o html.c usou) a partir
   * de (x, y); ocupa n celulas. bg so vale sem DV_NOBG. */
  void (*text)(void* ctx, int x, int y, const char* s, int n, unsigned fg, unsigned bg, int flags);
  /* figura idx na caixa (x, y, w, h), visivel so em [clip_y, clip_y + clip_h).
   * 0 = nao desenhou: vira uma caixa cinza. Pode ser 0 (sem figuras). */
  int (*image)(void* ctx, int idx, int x, int y, int w, int h, int clip_y, int clip_h);
  /* campo de formulario no run r. 0 = desenha como texto. Pode ser 0. */
  int (*field)(void* ctx, const run_t* r, int x, int y, unsigned bg, int flags);
} dv_ops_t;

typedef struct {
  int x, y, w, h; /* area do documento na janela */
  int cw, ch;     /* tamanho de uma celula da grade do html.c */
  int margin;     /* da borda esquerda da area ate a coluna 0 */
  int scroll;     /* primeira linha visivel */
} dv_geom_t;

/* linhas inteiras que cabem na area (pelo menos 1) */
int dv_rows(const dv_geom_t* g);
/* maior scroll util para o documento */
int dv_max_scroll(const doc_t* d, const dv_geom_t* g);
void dv_draw(const doc_t* d, const dv_geom_t* g, const dv_ops_t* o);
/* ponto da janela -> linha e coluna do documento. 0 se fora da area. */
int dv_cell_at(const dv_geom_t* g, int px, int py, int* line, int* col);

#endif
