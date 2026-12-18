/* visual/minimizar.c - minimizar e restaurar.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---------------------------------------------------------------------------
 * Minimizar e restaurar (2026-11-26). A janela minimizada (min != 0) sai da
 * pintura, do clique e do foco, mas fica com o botao na barra (tracinho
 * apagado). O pedido (mn_minimiza / mn_restaura) muda o estado na hora e o
 * proximo quadro inteiro faz a animacao: guarda o fundo sem as janelas,
 * desenha cada uma sozinha, tira a foto e a mostra encolhendo ate o botao
 * dela na barra (ao restaurar, crescendo do botao ate o lugar), cada vez mais
 * transparente. Sem tela em memoria ou sem memoria, so muda o estado.
 * ------------------------------------------------------------------------- */
#define MN_MAX    12
#define MN_PASSOS 10
#define MN_MS     180   /* duracao da animacao inteira */

struct mn_foto {
  int wm, gw;       /* janela: indice em c_wins ou em gwins (-1 = nao e) */
  int z;
  int x, y, w, h;   /* pedaco da janela na tela, acima da barra */
  int bx, by, bs;   /* botao do programa na barra */
  uint32_t* pix;    /* w x h, palavras do quadro; DC_CLEAR = fundo (canto redondo) */
};

static struct {
  int pede;   /* o proximo quadro inteiro anima */
  int abre;   /* 1 = restaurar (botao -> janela), 0 = minimizar */
  int n;
  struct mn_foto f[MN_MAX];
  uint32_t* bg;
} mn;

/* Foco para a janela visivel mais da frente (nenhuma: foco nenhum). Os
 * paineis (WINTAB, IA) nao entram: nao tomam o teclado sozinhos. */
static void mn_focus_top(void) {
  int i, bz = -1, bw = -1, bg = -1;
  for (i = 0; c_wins && i < WM_MAX; i++) {
    struct wm_win* w = &c_wins[i];
    if (!w->used || w->min || run_hidden(w) || w->z <= bz) continue;
    bz = w->z;
    bw = i;
    bg = -1;
  }
  for (i = 0; gwins && i < GUI_MAX; i++) {
    struct gui_win* g = &gwins[i];
    if (!g->open || g->min || g->panel || g->z <= bz) continue;
    bz = g->z;
    bg = i;
    bw = -1;
  }
  gui_focus = bg;
  gui_stole = 0;
  if (c_focus) *c_focus = bw;
  win_api_dirty = 1;
}

/* Fim do pedido: as restauradas aparecem de verdade e ganham o foco. */
static void mn_fim(void) {
  int i, abriu = 0;
  for (i = 0; i < mn.n; i++) {
    struct mn_foto* f = &mn.f[i];
    if (mn.abre) {
      if (f->wm >= 0 && c_wins && c_wins[f->wm].used) c_wins[f->wm].min = 0;
      if (f->gw >= 0 && gwins && gwins[f->gw].open) gwins[f->gw].min = 0;
      abriu = 1;
    }
    if (f->pix) ufree(f->pix);
    f->pix = 0;
  }
  if (mn.bg) ufree(mn.bg);
  mn.bg = 0;
  mn.n = 0;
  mn.pede = 0;
  if (abriu) mn_focus_top();
  win_api_dirty = 1;
}

/* Poe a janela no pedido. Pedido no outro sentido ainda sem quadro: termina
 * antes, sem animar. 0 = nao coube (quem chama muda o estado sem animar). */
static int mn_add(int wm, int gw, int abre) {
  struct mn_foto* f;
  int i;
  if (mn.pede && mn.abre != abre) mn_fim();
  for (i = 0; i < mn.n; i++)
    if (mn.f[i].wm == wm && mn.f[i].gw == gw) return 1;
  if (mn.n >= MN_MAX) return 0;
  f = &mn.f[mn.n++];
  f->wm = wm;
  f->gw = gw;
  f->pix = 0;
  mn.abre = abre;
  mn.pede = 1;
  win_api_dirty = 1;
  return 1;
}

/* como: 1 = botao "_" ou clique na barra, 2 = "mostrar desktop" */
static void mn_minimiza(int wm, int gw, int como) {
  if (wm >= 0 && c_wins && wm < WM_MAX && c_wins[wm].used && !c_wins[wm].min) {
    c_wins[wm].min = como;
  } else if (gw >= 0 && gwins && gw < GUI_MAX && gwins[gw].open && !gwins[gw].panel &&
             !gwins[gw].min) {
    gwins[gw].min = como;
  } else {
    return;
  }
  (void)mn_add(wm, gw, 0);
  mn_focus_top();
}

/* sobe: 1 = vem para a frente (clique na barra); 0 = fica onde estava na
 * pilha (o "mostrar desktop" devolvendo todas). A janela continua min ate o
 * fim da animacao: o fundo da foto e sem ela. */
static void mn_restaura(int wm, int gw, int sobe) {
  if (wm >= 0 && c_wins && wm < WM_MAX && c_wins[wm].used && c_wins[wm].min) {
    if (sobe) c_wins[wm].z = ++zseq;
    if (!mn_add(wm, -1, 1)) {
      c_wins[wm].min = 0;
      mn_focus_top();
    }
  } else if (gw >= 0 && gwins && gw < GUI_MAX && gwins[gw].open && gwins[gw].min) {
    if (sobe) gwins[gw].z = ++zseq;
    if (!mn_add(-1, gw, 1)) {
      gwins[gw].min = 0;
      mn_focus_top();
    }
  }
}

/* No quadro inteiro ja montado (sem as janelas do pedido, que estao min):
 * guarda o fundo e tira a foto de cada janela desenhada sozinha sobre ele,
 * apagando-a em seguida. A pagina em montagem termina igual ao fundo.
 * 0 = nao da para animar. */
static int mn_fotos(int title_h, int scale, uint32_t col_win, uint32_t col_title,
                    uint32_t col_white, uint32_t col_black, uint32_t col_btn,
                    uint32_t col_inactive) {
  uint32_t y;
  int i, j, top = -1, ok = 0;
  int ylim = (int)gfx_h - (c_bar_h > 0 ? c_bar_h : 0);
  char key[TB_KEY];
  if (!gfx_bochs || (!gfx_dbuf && !gfx_back) || !um_ready() || dc.on || dc.capture || !c_wins)
    return 0;
  mn.bg = (uint32_t*)umalloc_owned(gfx_w * gfx_h * 4u, 0);
  if (!mn.bg) return 0;
  for (y = 0; y < gfx_h; y++)
    dc_copy(mn.bg + y * gfx_w, (const volatile uint32_t*)gfx_at(0, (int)y), gfx_w);
  /* de tras para a frente: a animacao desenha nesta ordem */
  for (i = 0; i < mn.n; i++) {
    struct mn_foto* f = &mn.f[i];
    f->z = f->wm >= 0 ? c_wins[f->wm].z : gwins[f->gw].z;
    if (f->z > top) top = f->z;
  }
  for (i = 1; i < mn.n; i++) {
    struct mn_foto t = mn.f[i];
    for (j = i; j > 0 && mn.f[j - 1].z > t.z; j--) mn.f[j] = mn.f[j - 1];
    mn.f[j] = t;
  }
  for (i = 0; i < mn.n; i++) {
    struct mn_foto* f = &mn.f[i];
    int wx, wy, ww, wh, x0, y0, x1, y1, r, c;
    if (f->wm >= 0) {
      struct wm_win* w = &c_wins[f->wm];
      if (!w->used || run_hidden(w)) continue;
      wx = w->x;
      wy = w->y;
      ww = w->w;
      wh = w->h;
      wm_draw_window(w, f->z == top, title_h, scale, col_win, col_title, col_white, col_black,
                     col_btn, col_inactive);
      tb_key_wm(w, key);
    } else {
      struct gui_win* g = &gwins[f->gw];
      if (!g->open) continue;
      wx = g->ox;
      wy = g->oy;
      ww = g->cw;
      wh = g->title_h + g->ch;
      gui_draw_frame(g, f->z == top, col_title, col_white, col_black, col_btn, col_inactive);
      tb_key_gui(f->gw, key);
    }
    x0 = wx < 0 ? 0 : wx;
    y0 = wy < 0 ? 0 : wy;
    x1 = wx + ww > (int)gfx_w ? (int)gfx_w : wx + ww;
    y1 = wy + wh > ylim ? ylim : wy + wh;
    if (x1 - x0 >= 4 && y1 - y0 >= 4)
      f->pix = (uint32_t*)umalloc_owned((uint32_t)(x1 - x0) * (uint32_t)(y1 - y0) * 4u, 0);
    if (f->pix) {
      f->x = x0;
      f->y = y0;
      f->w = x1 - x0;
      f->h = y1 - y0;
      for (r = 0; r < f->h; r++) {
        const volatile uint32_t* src = (const volatile uint32_t*)gfx_at(x0, y0 + r);
        uint32_t* dst = f->pix + r * f->w;
        const uint32_t* bg = mn.bg + (uint32_t)(y0 + r) * gfx_w + (uint32_t)x0;
        dc_copy(dst, src, (uint32_t)f->w);
        /* cantos redondos da barra de titulo: ali e fundo */
        if (y0 + r - wy < UI_RADIUS)
          for (c = 0; c < f->w; c++)
            if (dst[c] == bg[c]) dst[c] = DC_CLEAR;
      }
      (void)tb_botao(key, &f->bx, &f->by, &f->bs);
      ok = 1;
    }
    /* apaga a janela (inclusive o que caiu sobre a barra) */
    if (y0 < (int)gfx_h && x0 < x1) {
      int ye = wy + wh > (int)gfx_h ? (int)gfx_h : wy + wh;
      for (r = y0; r < ye; r++)
        dc_copy((volatile uint32_t*)gfx_at(x0, r), mn.bg + (uint32_t)r * gfx_w + (uint32_t)x0,
                (uint32_t)(x1 - x0));
    }
  }
  return ok;
}

/* a e 0..256 */
static inline uint32_t mn_mist(uint32_t s, uint32_t d, uint32_t a) {
  uint32_t rb = (((s & 0xFF00FFu) * a + (d & 0xFF00FFu) * (256u - a)) >> 8) & 0xFF00FFu;
  uint32_t g = (((s & 0x00FF00u) * a + (d & 0x00FF00u) * (256u - a)) >> 8) & 0x00FF00u;
  return rb | g | (d & 0xFF000000u);
}

/* Foto f reduzida (vizinho mais perto) para rw x rh em (rx,ry), com alfa a. */
static void mn_desenha(const struct mn_foto* f, int rx, int ry, int rw, int rh, uint32_t a) {
  int r, c, r0, r1, c0, c1;
  uint64_t sx_step, sy_step;
  if (rw < 1 || rh < 1 || !f->pix) return;
  sx_step = ((uint64_t)f->w << 16) / (uint64_t)rw;
  sy_step = ((uint64_t)f->h << 16) / (uint64_t)rh;
  r0 = ry < 0 ? 0 : ry;
  r1 = ry + rh > (int)gfx_h ? (int)gfx_h : ry + rh;
  c0 = rx < 0 ? 0 : rx;
  c1 = rx + rw > (int)gfx_w ? (int)gfx_w : rx + rw;
  for (r = r0; r < r1; r++) {
    uint64_t sy = ((uint64_t)(r - ry) * sy_step) >> 16;
    const uint32_t* src = f->pix + (uint32_t)(sy < (uint64_t)f->h ? sy : (uint64_t)(f->h - 1)) * f->w;
    volatile uint32_t* out = (volatile uint32_t*)gfx_at(0, r);
    uint64_t sx = (uint64_t)(c0 - rx) * sx_step;
    for (c = c0; c < c1; c++, sx += sx_step) {
      uint32_t s = src[(sx >> 16) < (uint64_t)f->w ? (sx >> 16) : (uint64_t)(f->w - 1)];
      if (s == DC_CLEAR) continue;
      out[c] = a >= 256u ? s : mn_mist(s, out[c], a);
    }
  }
}

/* Toca a animacao (bloqueia uns MN_MS ms). Cada passo: fundo guardado, as
 * fotos no tamanho do passo, cursor, apresentar. */
static void mn_toca(int mx, int my, uint32_t col_cursor) {
  int k, i, bx0 = (int)gfx_w, by0 = (int)gfx_h, bx1 = 0, by1 = 0;
  uint32_t t0 = (uint32_t)irq_ticks();
  for (i = 0; i < mn.n; i++) {
    struct mn_foto* f = &mn.f[i];
    if (!f->pix) continue;
    dc_grow(&bx0, &by0, &bx1, &by1, f->x, f->y, f->w, f->h);
    dc_grow(&bx0, &by0, &bx1, &by1, f->bx, f->by, f->bs, f->bs);
  }
  if (bx0 < 0) bx0 = 0;
  if (by0 < 0) by0 = 0;
  if (bx1 > (int)gfx_w) bx1 = (int)gfx_w;
  if (by1 > (int)gfx_h) by1 = (int)gfx_h;
  if (bx0 >= bx1 || by0 >= by1) return;
  for (k = 0; k <= MN_PASSOS; k++) {
    int p = k * 256 / MN_PASSOS;
    int e = p * p * (768 - 2 * p) / 65536;   /* suave no comeco e no fim, 0..256 */
    uint32_t a, y;
    if (mn.abre) e = 256 - e;                /* 0 = janela, 256 = botao */
    a = (uint32_t)(256 - e * 3 / 4);
    gfx_frame_begin();
    /* Os dois primeiros quadros refazem a tela toda: com pagina dupla a
     * outra pagina ainda tem o quadro de antes do pedido. */
    if (k <= 1) {
      for (y = 0; y < gfx_h; y++)
        dc_copy((volatile uint32_t*)gfx_at(0, (int)y), mn.bg + y * gfx_w, gfx_w);
    } else {
      for (y = (uint32_t)by0; y < (uint32_t)by1; y++)
        dc_copy((volatile uint32_t*)gfx_at(bx0, (int)y), mn.bg + y * gfx_w + (uint32_t)bx0,
                (uint32_t)(bx1 - bx0));
    }
    for (i = 0; i < mn.n; i++) {
      const struct mn_foto* f = &mn.f[i];
      int tw = f->bs, th = f->bs, cx, cy;
      if (!f->pix) continue;
      /* no botao, mantendo a proporcao da janela */
      if (f->w >= f->h) th = f->bs * f->h / f->w;
      else tw = f->bs * f->w / f->h;
      if (tw < 2) tw = 2;
      if (th < 2) th = 2;
      cx = f->bx + (f->bs - tw) / 2;
      cy = f->by + (f->bs - th) / 2;
      mn_desenha(f, f->x + (cx - f->x) * e / 256, f->y + (cy - f->y) * e / 256,
                 f->w + (tw - f->w) * e / 256, f->h + (th - f->h) * e / 256, a);
    }
    if (gpu_drv) {
      /* os dois primeiros saem inteiros (o quadro do pedido pode ter vindo
       * com need_draw == 2 e so as areas sujas); depois so o retangulo */
      gfx_frame_dmg = k > 1;
      if (k > 1) gfx_dmg_add(bx0, by0, bx1 - bx0, by1 - by0);
    }
    cursor_saved = 0;
    cursor_redraw_at(mx, my, col_cursor);
    gfx_frame_end();
    while ((uint32_t)irq_ticks() - t0 < (uint32_t)(MN_MS * (k + 1) / (MN_PASSOS + 1)))
      __asm__ volatile("pause");
  }
}

