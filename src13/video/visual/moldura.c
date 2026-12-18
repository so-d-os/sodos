/* visual/moldura.c - maximizar, minimizar (botoes), tela cheia, moldura, pintura.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---- maximizar / restaurar (botao ao lado do X e duplo clique no titulo) */
static int max_bar_h(int scale) {
  return (vga_bios_font_ok ? FONT_H : 8) * scale + (gfx_h >= 400u ? 8 : 2);
}

/* Botao de maximizar: quadrado vazado; maximizada, dois quadrados (restaurar). */
static void title_max_btn(int x, int y, int s, int maxed) {
  int m = s / 4 > 2 ? s / 4 : 2;
  int t = s >= 20 ? 2 : 1;
  uint32_t fg = gui_col(UI_TTEXT);
  fill_round(x, y, s, s, ui_th.modern ? s / 2 : 5, gui_col(ui_th.tbtn));
  if (!maxed) {
    int bx = x + m, by = y + m, bw = s - 2 * m, bh = s - 2 * m;
    fill_rect(bx, by, bw, t * 2, fg);
    fill_rect(bx, by + bh - t, bw, t, fg);
    fill_rect(bx, by, t, bh, fg);
    fill_rect(bx + bw - t, by, t, bh, fg);
  } else {
    int d = s / 6 > 1 ? s / 6 : 2;
    int bw = s - 2 * m - d, bh = bw;
    int bx = x + m + d, by = y + m;
    /* de tras (so as bordas de cima e da direita aparecem) */
    fill_rect(bx, by, bw, t, fg);
    fill_rect(bx + bw - t, by, t, bh, fg);
    fill_rect(bx, by, t, d, fg);
    fill_rect(bx + bw - d, by + bh - t, d, t, fg);
    /* da frente */
    bx -= d;
    by += d;
    fill_rect(bx, by, bw, t * 2, fg);
    fill_rect(bx, by + bh - t, bw, t, fg);
    fill_rect(bx, by, t, bh, fg);
    fill_rect(bx + bw - t, by, t, bh, fg);
  }
}

/* Botao de minimizar: um traco embaixo, no mesmo fundo do maximizar. */
static void title_min_btn(int x, int y, int s) {
  int m = s / 4 > 2 ? s / 4 : 2;
  int t = s >= 20 ? 2 : 1;
  fill_round(x, y, s, s, ui_th.modern ? s / 2 : 5, gui_col(ui_th.tbtn));
  fill_rect(x + m, y + s - m - t * 2, s - 2 * m, t * 2, gui_col(UI_TTEXT));
}

/* Retangulo de "restaurar": 80% da largura e da altura da tela, centrado
 * acima da barra de tarefas. */
static void max_restore_rect(int scale, int* x, int* y, int* w, int* h) {
  int bar = max_bar_h(scale), x0, tw;
  gfx_tela_de(*x, &x0, &tw);   /* *x: um ponto da janela (o monitor dela) */
  *w = tw * 8 / 10;
  *h = (int)gfx_h * 8 / 10;
  if (*h > (int)gfx_h - bar) *h = (int)gfx_h - bar;
  *x = x0 + (tw - *w) / 2;
  *y = ((int)gfx_h - bar - *h) / 2;
  if (*y < 0) *y = 0;
}

static int gw_is_max(struct gui_win* g) {
  int x0, tw;
  gfx_tela_de(g->ox + g->cw / 2, &x0, &tw);
  return g->maxed || (g->ox <= x0 && g->oy <= 0 && g->cw >= tw);
}

/* Troca o tamanho da area do programa: novo buffer com o que cabia do
 * antigo; o programa recebe GUI_EV_RESIZE e redesenha no proximo quadro. */
static int gw_set_rect(struct gui_win* g, int x, int y, int cw, int ch) {
  uint32_t* np;
  int yy, cpw, cph;
  if (cw < 160) cw = 160;
  if (ch < 48) ch = 48;
  np = (uint32_t*)umalloc_owned((uint32_t)cw * (uint32_t)ch * 4u, 0);
  if (!np) return -1;
  fill32(np, 0xFFFFFFu, (uint32_t)cw * (uint32_t)ch);
  cpw = cw < g->cw ? cw : g->cw;
  cph = ch < g->ch ? ch : g->ch;
  if (g->pix)
    for (yy = 0; yy < cph; yy++) {
      int xx;
      for (xx = 0; xx < cpw; xx++) np[yy * cw + xx] = g->pix[yy * g->cw + xx];
    }
  if (g->pix) ufree(g->pix);
  g->pix = np;
  g->ox = x;
  g->oy = y;
  g->cw = cw;
  g->ch = ch;
  gq_push(g, GUI_EV_RESIZE, cw, ch, 0);
  win_api_dirty = 1;
  return 0;
}

/* BOX (mais abaixo). Janela i (wins; gwins a partir de WM_MAX) que mora numa
 * BOX: lugar novo ao pedir para maximizar. O primeiro pedido ocupa a caixa; ja
 * ocupando, devolve 0 e vale o maximizar de sempre (a tela). cheia: ela esta
 * maximizada na tela e volta para dentro da caixa. */
static int bx_lugar_max(int i, int cheia, int* x, int* y, int* w, int* h);
static int bx_ocupa(int i);   /* 1 = a janela ocupa a BOX dela inteira */

static void gw_toggle_max(struct gui_win* g) {
  int scale = g->scale > 0 ? g->scale : 1;
  int bx0, by0, bw0, bh0;
  if (gwins && bx_lugar_max(WM_MAX + (int)(g - gwins), gw_is_max(g), &bx0, &by0, &bw0, &bh0)) {
    if (gw_set_rect(g, bx0, by0, bw0, bh0 - g->title_h) == 0) g->maxed = 0;
    return;
  }
  if (gw_is_max(g)) {
    int x = g->ox + g->cw / 2, y, w, h;
    max_restore_rect(scale, &x, &y, &w, &h);
    if (gw_set_rect(g, x, y, w, h - g->title_h) == 0) g->maxed = 0;
  } else {
    int h = (int)gfx_h - max_bar_h(scale), x0, tw;
    gfx_tela_de(g->ox + g->cw / 2, &x0, &tw);
    if (gw_set_rect(g, x0, 0, tw, h - g->title_h) == 0) g->maxed = 1;
  }
}

/* k_gui_max (o WINE.DLL chama no Ctrl+Enter que o programa nao usou): o
 * pedido fica aqui e o laco do WIN troca o tamanho (gui_max_pump), porque
 * gw_set_rect troca o buffer da janela e a chamada pode vir de uma thread do
 * programa. op: 0 restaura, 1 amplia, 2 troca; < 0 so consulta. Devolve 1 se
 * a janela esta ampliada agora, 0 se nao, -1 sem janela. */
static uint8_t gui_max_req[GUI_MAX];   /* 0 = nada; senao op + 1 */
int gui_max_set(int op) {
  if (!gui_ok()) return -1;
  if (op >= 0 && op <= 2 && !gui.panel) {
    gui_max_req[gui_ix] = (uint8_t)(op + 1);
    win_api_dirty = 1;
  }
  return gw_is_max(&gui);
}

/* k_gui_full (o Firefox chama): tela cheia do F11 na janela do programa. Pede
 * pela mesma fila do gui_max_set (op 3 sai, 4 entra). op: 0 sai, 1 entra;
 * < 0 so consulta. Devolve 1 em tela cheia, 0 nao, -1 sem janela. */
static int gw_is_full(struct gui_win* g);
static void gw_toggle_full(int i);
int gui_full_set(int op) {
  if (!gui_ok()) return -1;
  if (op >= 0 && op <= 1 && !gui.panel) {
    gui_max_req[gui_ix] = (uint8_t)(op + 4);
    win_api_dirty = 1;
  }
  return gw_is_full(&gui);
}

static void gui_max_pump(void) {
  int i;
  if (!gwins) return;
  for (i = 0; i < GUI_MAX; i++) {
    int op = gui_max_req[i];
    if (!op) continue;
    gui_max_req[i] = 0;
    op--;
    if (!gwins[i].open || gwins[i].panel || (gwins[i].min && gwins[i].min != AV_MIN0)) continue;
    if (op >= 3) {   /* tela cheia: 3 sai, 4 entra */
      if ((op == 4) != gw_is_full(&gwins[i]) && !gwins[i].raw) gw_toggle_full(i);
      continue;
    }
    if ((gwins[i].estilo & GUI_EST_SEM_MAX) && !gw_is_max(&gwins[i])) continue; /* sem maximizar */
    if (op == 0 && bx_ocupa(WM_MAX + i)) {   /* restaurar a que ocupa a BOX */
      int rx, ry, rw, rh;
      if (bx_lugar_max(WM_MAX + i, 1, &rx, &ry, &rw, &rh))
        (void)gw_set_rect(&gwins[i], rx, ry, rw, rh - gwins[i].title_h);
      continue;
    }
    if (op == 2 || op != gw_is_max(&gwins[i])) gw_toggle_max(&gwins[i]);
  }
}

static int wm_is_max(struct wm_win* w) {
  int x0, tw;
  gfx_tela_de(w->x + w->w / 2, &x0, &tw);
  return w->x <= x0 && w->y <= 0 && w->w >= tw;
}

static void wm_toggle_max(struct wm_win* w, int scale) {
  if (c_wins && bx_lugar_max((int)(w - c_wins), wm_is_max(w), &w->x, &w->y, &w->w, &w->h)) {
    win_api_dirty = 1;
    return;
  }
  if (wm_is_max(w)) {
    w->x += w->w / 2;
    max_restore_rect(scale, &w->x, &w->y, &w->w, &w->h);
  } else {
    int x0, tw;
    gfx_tela_de(w->x + w->w / 2, &x0, &tw);
    w->x = x0;
    w->y = 0;
    w->w = tw;
    w->h = (int)gfx_h - max_bar_h(scale);
  }
  win_api_dirty = 1;
}

/* ---- tela cheia (F11): a janela ocupa o monitor inteiro, tambem a faixa da
 * barra de tarefas. Enquanto a janela em foco esta assim (fs_ativa) a barra
 * nao e desenhada nem recebe clique; trocar de janela (Alt+Tab) traz a barra
 * de volta. A barra de titulo fica acima da tela (oy = -title_h): so o
 * conteudo aparece, e o F11 de novo devolve a janela com titulo. */
static int gw_is_full(struct gui_win* g) {
  int x0, tw;
  if (g->panel) return 0;
  gfx_tela_de(g->ox + g->cw / 2, &x0, &tw);
  return g->ox <= x0 && g->oy <= 0 && g->cw >= tw && g->oy + g->title_h + g->ch >= (int)gfx_h;
}

static int wm_is_full(struct wm_win* w) {
  return wm_is_max(w) && w->y + w->h >= (int)gfx_h;
}

static int fs_ativa(void) {
  if (gwins && gui_focus >= 0 && gui_focus < GUI_MAX && gwins[gui_focus].open)
    return !gwins[gui_focus].min && gw_is_full(&gwins[gui_focus]);
  if (c_wins && c_focus && *c_focus >= 0 && *c_focus < WM_MAX && c_wins[*c_focus].used &&
      !c_wins[*c_focus].min)
    return wm_is_full(&c_wins[*c_focus]);
  return 0;
}

static void gw_toggle_full(int i) {
  struct gui_win* g = &gwins[i];
  int scale = g->scale > 0 ? g->scale : 1, x0, tw;
  gfx_tela_de(g->ox + g->cw / 2, &x0, &tw);
  if (gw_is_full(g)) {
    struct fs_rect r = fs_g[i];
    fs_g[i].w = 0;
    if (r.w > 0) {
      if (gw_set_rect(g, r.x, r.y, r.w, r.h) == 0) g->maxed = r.maxed;
    } else if (gw_set_rect(g, x0, 0, tw, (int)gfx_h - max_bar_h(scale) - g->title_h) == 0) {
      g->maxed = 1;
    }
  } else {
    if (g->estilo & GUI_EST_SEM_MAX) return;   /* dialogo de tamanho fixo */
    fs_g[i].x = g->ox;
    fs_g[i].y = g->oy;
    fs_g[i].w = g->cw;
    fs_g[i].h = g->ch;
    fs_g[i].maxed = g->maxed;
    if (gw_set_rect(g, x0, -g->title_h, tw, (int)gfx_h) == 0) g->maxed = 1;
    else fs_g[i].w = 0;
  }
}

static void wm_toggle_full(struct wm_win* wins, int i, int scale, int title_h) {
  struct wm_win* w = &wins[i];
  int x0, tw;
  gfx_tela_de(w->x + w->w / 2, &x0, &tw);
  if (wm_is_full(w)) {
    if (fs_w[i].w > 0) {
      w->x = fs_w[i].x;
      w->y = fs_w[i].y;
      w->w = fs_w[i].w;
      w->h = fs_w[i].h;
    } else {
      w->y = 0;
      w->h = (int)gfx_h - max_bar_h(scale);
    }
    fs_w[i].w = 0;
  } else {
    fs_w[i].x = w->x;
    fs_w[i].y = w->y;
    fs_w[i].w = w->w;
    fs_w[i].h = w->h;
    w->x = x0;
    w->y = -title_h;   /* titulo acima da tela */
    w->w = tw;
    w->h = (int)gfx_h + title_h;
  }
  win_api_dirty = 1;
}

/* x do botao da barra de titulo: 0 fechar, 1 maximizar, 2 minimizar; -1 = a
 * janela nao tem. Os que existem ficam encostados a direita, como no Windows. */
static int gw_btn_x(const struct gui_win* g, int which) {
  int s = g->title_h - 4, x = g->ox + g->cw - s - TB_PAD;
  if (which == 0) return x;
  if (!(g->estilo & GUI_EST_SEM_MAX)) {
    x -= s + 4;
    if (which == 1) return x;
  } else if (which == 1) {
    return -1;
  }
  if (g->estilo & GUI_EST_SEM_MIN) return -1;
  return x - s - 4;
}

static void gui_draw_frame(struct gui_win* w, int active, uint32_t col_title, uint32_t col_white,
                           uint32_t col_black, uint32_t col_btn, uint32_t col_inactive) {
  int scale = w->scale > 0 ? w->scale : 1;
  int ch = glyph_rows() * scale;
  int close_s = w->title_h - 4;
  int close_x = w->ox + w->cw - close_s - TB_PAD;
  int ty = w->oy + (w->title_h - ch) / 2;
  int xoff = close_s > FONT_W * scale ? (close_s - FONT_W * scale) / 2 : 0;
  int hh = w->title_h + w->ch;
  (void)col_title;
  (void)col_inactive;
  if (w->panel || w->oy + w->title_h <= 0) {   /* tela cheia: titulo fora da tela */
    gui_blit_win(w);
    return;
  }
  int max_x = gw_btn_x(w, 1), min_x = gw_btn_x(w, 2);
  int left_x = min_x >= 0 ? min_x : max_x >= 0 ? max_x : close_x; /* o botao mais a esquerda */
  glass_title_frame(w->ox, w->oy, w->cw, hh, w->title_h, active, gw_is_max(w));
  if (wf_on())
    wf_text(w->ox + 12, w->oy + (w->title_h - wfont_height()) / 2, w->title, gui_col(UI_TTEXT),
            left_x - 6);
  else
    draw_text_t(w->ox + 12, ty, w->title, gui_col(UI_TTEXT), scale);
  fill_round(close_x, w->oy + 3, close_s, close_s, ui_th.modern ? close_s / 2 : 5,
             gui_col(ui_th.close));
  draw_text_t(close_x + xoff, ty, "x", gui_col(ui_th.modern ? 0xFFFFFFu : UI_TEXT), scale);
  if (max_x >= 0) title_max_btn(max_x, w->oy + 3, close_s, gw_is_max(w));
  if (min_x >= 0) title_min_btn(min_x, w->oy + 3, close_s);
  gui_blit_win(w);
  (void)col_black;
  glass_outline(w->ox, w->oy, w->cw, hh, w->title_h, gw_is_max(w));
}

/* Com paint_only, paint_stacked so desenha o que esta da janela paint_z para
 * cima e encosta no retangulo: o resto da tela nao muda. */
static int paint_only, paint_z, paint_x, paint_y, paint_w, paint_h;
static int paint_body;   /* paint_only so do corpo (titulo translucido) */

static int paint_skip(int z, int x, int y, int w, int h) {
  if (!paint_only) return 0;
  /* a sombra de uma janela da frente pode cair no retangulo sem a janela */
  x -= SH_PL;
  y -= SH_PT;
  w += SH_PL + SH_PR;
  h += SH_PT + SH_PB;
  return z < paint_z || x >= paint_x + paint_w || x + w <= paint_x ||
         y >= paint_y + paint_h || y + h <= paint_y;
}

/* Sombra antes de pintar a janela de nivel z. No quadro inteiro o fundo acabou
 * de ser pintado. Com paint_only so o retangulo da janela paint_z foi refeito
 * (e sem os cantos redondos de cima, que sao fundo velho, ja com sombra):
 * corta ali, senao a sombra escurece de novo a cada redesenho. */
static void paint_shadow(int z, int x, int y, int w, int h) {
  int px0 = paint_x, py0 = paint_y, px1 = paint_x + paint_w, py1 = paint_y + paint_h;
  if (!paint_only) {
    win_shadow(x, y, w, h, 0, 0, (int)gfx_w, (int)gfx_h, (int)gfx_h);
    return;
  }
  if (z == paint_z) return;
  if (paint_body) {   /* so o corpo, todo refeito: sem cantos de fundo velho */
    win_shadow(x, y, w, h, px0, py0, px1, py1, (int)gfx_h);
    return;
  }
  win_shadow(x, y, w, h, px0, py0 + UI_RADIUS, px1, py1, (int)gfx_h);
  win_shadow(x, y, w, h, px0 + UI_RADIUS, py0, px1 - UI_RADIUS, py0 + UI_RADIUS, (int)gfx_h);
}

/* O que ja esta no quadro vira preto e branco (luminancia 0,30 R + 0,59 G +
 * 0,11 B). Na pintura parcial so o retangulo dela; cinza de cinza e o mesmo
 * cinza, entao refazer um pedaco nao muda nada. 256 cores: nao faz. */
static void paint_cinza(void) {
  int x0 = 0, y0 = 0, x1 = (int)gfx_w, y1 = (int)gfx_h, y;
  if (!gfx_bochs) return;
  if (paint_only) {
    x0 = paint_x < 0 ? 0 : paint_x;
    y0 = paint_y < 0 ? 0 : paint_y;
    if (paint_x + paint_w < x1) x1 = paint_x + paint_w;
    if (paint_y + paint_h < y1) y1 = paint_y + paint_h;
  }
  for (y = y0; y < y1; y++) {
    volatile uint32_t* p = (volatile uint32_t*)gfx_at(x0, y);
    int x;
    for (x = x0; x < x1; x++, p++) {
      uint32_t c = *p;
      uint32_t l = (((c >> 16) & 0xFFu) * 77u + ((c >> 8) & 0xFFu) * 150u + (c & 0xFFu) * 29u) >> 8;
      *p = (c & 0xFF000000u) | (l << 16) | (l << 8) | l;
    }
  }
}

