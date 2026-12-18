/* visual/arraste.c - arraste rapido de janelas.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---------------------------------------------------------------------------
 * Arraste rapido. Refazer a tela a cada movimento custa dois quadros inteiros
 * (papel de parede e copia para o video). No primeiro movimento um quadro
 * normal guarda a tela sem a janela (bg) e a imagem da janela (win); depois so
 * se escreve a regiao que mudou, uma copia por pixel. O que esta atras fica
 * congelado ate soltar: o quadro inteiro pendente sai quando o arraste termina.
 *
 * Transparencia (2026-12-07): a janela e desenhada duas vezes na captura, sobre
 * preto e sobre branco. Sobre preto sai a cor ja multiplicada pelo alfa; a
 * diferenca para o branco da quanto do fundo passa. Assim win guarda cor e
 * alfa (byte alto, 255 = opaco) e a cada movimento as partes translucidas
 * (titulo, moldura de vidro, cantos, janelas k_gui_transp) misturam com o
 * fundo do lugar novo. As linhas guardam o maior trecho opaco, que continua
 * indo por copia direta. Vidro fosco: o fundo atras dos pixels meio
 * transparentes do conteudo e borrado de novo a cada posicao (como no quadro
 * normal, gv_blur).
 * ------------------------------------------------------------------------- */
#define DC_CLEAR 0x01010101u   /* canto arredondado: pixel que e do fundo (mn_*) */

static struct {
  int on;        /* bg e win prontos: use dc_present */
  int capture;   /* o proximo quadro inteiro guarda bg e win */
  int moved;     /* ha posicao nova para mostrar */
  int wm, gw;    /* janela arrastada: indice em wins ou em gwins (-1 = nao e) */
  int x, y, w, h;
  int ib;        /* moldura de vidro (bordavidro) por fora: esquerda, direita e base */
  int iw, ih;    /* imagem guardada: (x - ib, y), iw x ih */
  int cx, cy;    /* ultima posicao do cursor */
  int ylim;      /* linhas daqui para baixo sao da barra de tarefas: a janela fica atras */
  uint32_t* bg;
  uint32_t* win;  /* cor sobre preto | alfa << 24 */
  uint16_t* run;  /* por linha da imagem: [ini, fim) do maior trecho opaco */
  uint32_t* line; /* linha com cursor ou sombra: compoe aqui para nao piscar */
  /* vidro fosco: retangulo dos pixels meio transparentes do conteudo (na
   * imagem) e o fundo borrado dele na ultima posicao (na tela) */
  int gl, gx0, gy0, gx1, gy1;
  uint32_t* gb_a;
  uint32_t* gb_b;
  int bn, blx, bly, bx0, by0, bw, bh;
} dc = { .wm = -1, .gw = -1 };

static void dc_copy(volatile uint32_t* dst, const volatile uint32_t* src, uint32_t n) {
  __asm__ volatile ("rep movsl" : "+S"(src), "+D"(dst), "+c"(n) : : "memory");
}

static void dc_end(void) {
  if (dc.bg) ufree(dc.bg);
  if (dc.win) ufree(dc.win);
  if (dc.line) ufree(dc.line);
  if (dc.run) ufree(dc.run);
  if (dc.gb_a) ufree(dc.gb_a);
  if (dc.gb_b) ufree(dc.gb_b);
  dc.bg = dc.win = dc.line = dc.gb_a = dc.gb_b = 0;
  dc.run = 0;
  dc.gl = dc.bn = 0;
  dc.on = dc.capture = dc.moved = 0;
  dc.wm = dc.gw = -1;
}

/* A janela mudou de lugar. 1: dc_present cuida. 0: precisa do quadro inteiro
 * (o de captura, ou o caminho antigo se nao ha memoria para os buffers). */
static int dc_track(int wm, int gw, int w, int h) {
  uint32_t screen = gfx_w * gfx_h * 4u;
  if (dc.on) {
    dc.moved = 1;
    return 1;
  }
  int ib = glass_b(0), iw, ih;
  if (dc.capture || !gfx_bochs || !um_ready()) return 0;
  /* A imagem guardada e a janela inteira com a moldura de vidro
   * (dc_capture_pos a poe toda na tela para tirar a foto); maior que a tela
   * fica no caminho antigo. */
  if (ib < 0) ib = 0;
  iw = w + 2 * ib;
  ih = h + ib;
  if (iw > (int)gfx_w || ih > (int)gfx_h) return 0;
  if (w < 1 || h < 1) return 0;
  dc.bg = (uint32_t*)umalloc_owned(screen, 0);
  dc.win = (uint32_t*)umalloc_owned((uint32_t)iw * (uint32_t)ih * 4u, 0);
  dc.run = (uint16_t*)umalloc_owned((uint32_t)ih * 4u, 0);
  dc.line = (uint32_t*)umalloc_owned(gfx_w * 4u, 0);
  if (!dc.bg || !dc.win || !dc.run || !dc.line) {
    dc_end();
    return 0;
  }
  dc.wm = wm;
  dc.gw = gw;
  dc.w = w;
  dc.h = h;
  dc.ib = ib;
  dc.iw = iw;
  dc.ih = ih;
  dc.ylim = (int)gfx_h - (c_bar_h > 0 ? c_bar_h : 0);
  dc.capture = 1;
  return 0;
}

/* Onde desenhar a janela para a foto: a posicao mais perto de (x,y) com a
 * janela toda na tela. Fora dela nao ha pixel para guardar. */
static void dc_capture_pos(int x, int y, int* sx, int* sy) {
  if (x + dc.w + dc.ib > (int)gfx_w) x = (int)gfx_w - dc.w - dc.ib;
  if (y + dc.ih > (int)gfx_h) y = (int)gfx_h - dc.ih;
  if (x < dc.ib) x = dc.ib;
  if (y < 0) y = 0;
  *sx = x;
  *sy = y;
}

/* Pinta o retangulo da imagem (janela em x,y) de preto ou branco, para a
 * janela ser desenhada por cima (dc_snap_win). */
static void dc_fill_img(int x, int y, int white) {
  int r;
  for (r = 0; r < dc.ih; r++)
    fill32((volatile uint32_t*)gfx_at(x - dc.ib, y + r), white ? 0xFFFFFFFFu : 0xFF000000u,
           (uint32_t)dc.iw);
}

static void dc_snap_bg(void) {
  uint32_t y;
  for (y = 0; y < gfx_h; y++)
    dc_copy(dc.bg + y * gfx_w, (const volatile uint32_t*)gfx_at(0, (int)y), gfx_w);
}

/* A janela esta desenhada em (x,y), toda na tela, sobre o preto (pass 0) ou o
 * branco (pass 1) de dc_fill_img. pass 0 guarda a cor; pass 1 tira o alfa,
 * marca os trechos opacos e, com glass_top >= 0 (vidro fosco, conteudo a
 * partir dessa linha), o retangulo dos pixels meio transparentes dele. */
static void dc_snap_win(int x, int y, int cx, int cy, int pass, int glass_top) {
  int r, c;
  int ix = x - dc.ib;
  if (!pass) {
    for (r = 0; r < dc.ih; r++) {
      const volatile uint32_t* s = (const volatile uint32_t*)gfx_at(ix, y + r);
      uint32_t* dst = dc.win + r * dc.iw;
      for (c = 0; c < dc.iw; c++) dst[c] = s[c] & 0xFFFFFFu;
    }
    return;
  }
  dc.gx0 = dc.iw;
  dc.gy0 = dc.ih;
  dc.gx1 = dc.gy1 = 0;
  for (r = 0; r < dc.ih; r++) {
    const volatile uint32_t* s = (const volatile uint32_t*)gfx_at(ix, y + r);
    uint32_t* dst = dc.win + r * dc.iw;
    int best0 = 0, best1 = 0, run0 = -1;
    int gl_row = glass_top >= 0 && r >= glass_top && r < dc.h;
    for (c = 0; c < dc.iw; c++) {
      uint32_t b = dst[c], wv = s[c] & 0xFFFFFFu;
      int t = (int)((wv >> 8) & 0xFFu) - (int)((b >> 8) & 0xFFu);   /* quanto do fundo passa */
      uint32_t a;
      if (t < 0) t = 0;
      if (t > 255) t = 255;
      a = 255u - (uint32_t)t;
      dst[c] = a ? (b | a << 24) : 0;
      if (a == 255u) {
        if (run0 < 0) run0 = c;
        if (c + 1 - run0 > best1 - best0) {
          best0 = run0;
          best1 = c + 1;
        }
      } else {
        run0 = -1;
        if (a && gl_row && c >= dc.ib && c < dc.ib + dc.w) {
          if (c < dc.gx0) dc.gx0 = c;
          if (c + 1 > dc.gx1) dc.gx1 = c + 1;
          if (r < dc.gy0) dc.gy0 = r;
          dc.gy1 = r + 1;
        }
      }
    }
    dc.run[2 * r] = (uint16_t)best0;
    dc.run[2 * r + 1] = (uint16_t)best1;
  }
  dc.bn = 0;
  dc.gl = 0;
  if (glass_top >= 0 && dc.gx0 < dc.gx1 && dc.gy0 < dc.gy1) {
    uint32_t n = (uint32_t)(dc.gx1 - dc.gx0) * (uint32_t)(dc.gy1 - dc.gy0) * 4u;
    if (dc.gb_a) ufree(dc.gb_a);
    if (dc.gb_b) ufree(dc.gb_b);
    dc.gb_a = (uint32_t*)umalloc_owned(n, 0);
    dc.gb_b = (uint32_t*)umalloc_owned(n, 0);
    dc.gl = dc.gb_a && dc.gb_b;   /* sem memoria: mistura com o fundo nitido */
  }
  dc.x = x;
  dc.y = y;
  dc.cx = cx;
  dc.cy = cy;
  dc.capture = 0;
  dc.on = 1;
}

static void dc_grow(int* x0, int* y0, int* x1, int* y1, int x, int y, int w, int h) {
  if (x < *x0) *x0 = x;
  if (y < *y0) *y0 = y;
  if (x + w > *x1) *x1 = x + w;
  if (y + h > *y1) *y1 = y + h;
}

static void dc_rows(volatile uint8_t* base, uint32_t pitch, int x, int y, int x0, int y0,
                    int x1, int y1, int cx, int cy, int cur_rows);

/* janela arrastada em (x,y) com a sombra e a moldura de vidro em volta */
static void dc_grow_sh(int* x0, int* y0, int* x1, int* y1, int x, int y) {
  dc_grow(x0, y0, x1, y1, x - SH_PL, y - SH_PT, dc.w + SH_PL + SH_PR, dc.h + SH_PT + SH_PB);
  dc_grow(x0, y0, x1, y1, x - dc.ib, y, dc.iw, dc.ih);
}

/* Logo depois de dc_snap_win: a foto foi tirada com a janela toda na tela em
 * (dc.x,dc.y). Refaz, na pagina em montagem, o fundo ali e a janela na posicao
 * de verdade (x,y), meio fora da tela e atras da barra de tarefas se for o
 * caso. O cursor vem depois, com o resto do quadro. */
static void dc_place(int x, int y) {
  int x0 = x, y0 = y, x1 = x + dc.w, y1 = y + dc.h;
  volatile uint8_t* base;
  uint32_t pitch;
  dc_grow(&x0, &y0, &x1, &y1, dc.x, dc.y, dc.w, dc.h);
  dc_grow_sh(&x0, &y0, &x1, &y1, x, y);
  dc_grow_sh(&x0, &y0, &x1, &y1, dc.x, dc.y);
  if (x0 < 0) x0 = 0;
  if (y0 < 0) y0 = 0;
  if (x1 > (int)gfx_w) x1 = (int)gfx_w;
  if (y1 > (int)gfx_h) y1 = (int)gfx_h;
  dc.x = x;
  dc.y = y;
  if (x0 >= x1 || y0 >= y1) return;
  if (gfx_offscreen) {
    base = gfx_back;
    pitch = gfx_w * 4u;
  } else {
    base = gfx_lfb + gfx_draw_y0 * gfx_pitch_bytes;
    pitch = gfx_pitch_bytes;
  }
  dc_rows(base, pitch, x, y, x0, y0, x1, y1, 0, 0, 0);
}

/* Compoe as linhas y0..y1 e colunas x0..x1 (ja dentro da tela) em base: fundo
 * guardado, janela em (x,y) cortada nas bordas e atras da barra de tarefas, e
 * cursor em (cx,cy) se cur_rows > 0. */
/* Pixel s da imagem (cor sobre preto, alfa no byte alto, nao opaco) sobre d:
 * s + d * (255 - alfa) / 255, saturado (os arredondamentos podem passar 1). */
static inline uint32_t dc_mix(uint32_t s, uint32_t d) {
  uint32_t t = 255u - (s >> 24), k = t + (t >> 7);
  uint32_t rb = (s & 0xFF00FFu) + ((((d & 0xFF00FFu) * k) >> 8) & 0xFF00FFu);
  uint32_t g = (s & 0x00FF00u) + ((((d & 0x00FF00u) * k) >> 8) & 0x00FF00u);
  if (rb & 0x01000100u) {
    if (rb & 0x100u) rb |= 0xFFu;
    if (rb & 0x1000000u) rb |= 0xFF0000u;
    rb &= 0xFF00FFu;
  }
  if (g & 0x10000u) g = 0xFF00u;
  return (d & 0xFF000000u) | rb | g;
}

/* Vidro fosco: borra o fundo guardado atras do retangulo de vidro da janela em
 * (x,y), como o gv_blur faz com a tela no quadro normal. So refaz se a janela
 * mudou de lugar. */
static void dc_glass(int x, int y) {
  int gx0 = x - dc.ib + dc.gx0, gx1 = x - dc.ib + dc.gx1;
  int gy0 = y + dc.gy0, gy1 = y + dc.gy1;
  int r, k, bw, bh;
  if (dc.bn && dc.blx == x && dc.bly == y) return;
  dc.bn = 0;
  dc.blx = x;
  dc.bly = y;
  if (gx0 < 0) gx0 = 0;
  if (gy0 < 0) gy0 = 0;
  if (gx1 > (int)gfx_w) gx1 = (int)gfx_w;
  if (gy1 > (int)gfx_h) gy1 = (int)gfx_h;
  if (gx0 >= gx1 || gy0 >= gy1) return;
  bw = gx1 - gx0;
  bh = gy1 - gy0;
  for (r = 0; r < bh; r++) {
    const uint32_t* s = dc.bg + (uint32_t)(gy0 + r) * gfx_w + (uint32_t)gx0;
    uint32_t* d = dc.gb_a + r * bw;
    int c;
    for (c = 0; c < bw; c++) d[c] = s[c] & 0xFFFFFFu;
  }
  for (k = 0; k < 2; k++) {
    pg_box(dc.gb_a, dc.gb_b, bw, 1, bh, bw, GV_R);   /* na linha */
    pg_box(dc.gb_b, dc.gb_a, bh, bw, bw, 1, GV_R);   /* na coluna */
  }
  dc.bx0 = gx0;
  dc.by0 = gy0;
  dc.bw = bw;
  dc.bh = bh;
  dc.bn = 1;
}

/* Colunas [c0,c1) da linha r da tela: imagem (src, indexada pela coluna da
 * tela) sobre o fundo bgr, em dst. dst pode ser o proprio bgr (dc.line). */
static void dc_mix_span(volatile uint32_t* dst, const uint32_t* src, const uint32_t* bgr, int r,
                        int c0, int c1) {
  int c;
  const uint32_t* gb = 0;
  int g0 = 0, g1 = 0;
  if (dc.bn && r >= dc.by0 && r < dc.by0 + dc.bh) {
    gb = dc.gb_a + (r - dc.by0) * dc.bw - dc.bx0;
    g0 = dc.bx0;
    g1 = dc.bx0 + dc.bw;
  }
  for (c = c0; c < c1; c++) {
    uint32_t s = src[c], a = s >> 24, d;
    if (a == 255u) {
      dst[c] = s;
      continue;
    }
    d = bgr[c];
    if (!a) {
      dst[c] = d;
      continue;
    }
    /* vidro: o retangulo so tem conteudo; ali todo meio transparente e vidro */
    if (gb && c >= g0 && c < g1) d = gv_ramp(d, gb[c], a);
    dst[c] = dc_mix(s, d);
  }
}

static void dc_rows(volatile uint8_t* base, uint32_t pitch, int x, int y, int x0, int y0,
                    int x1, int y1, int cx, int cy, int cur_rows) {
  int scale = cur_scale();
  int ix = x - dc.ib;   /* a imagem comeca na moldura de vidro */
  int wx0 = ix < x0 ? x0 : ix;
  int wx1 = ix + dc.iw > x1 ? x1 : ix + dc.iw;
  uint32_t black = pix32(PIXA(0, 0, 0)), white = pix32(PIXA(255, 255, 255));
  int sh_on = gfx_bochs && dc.w >= 2 * UI_RADIUS && dc.h >= 2 * UI_RADIUS &&
              !(x <= 0 && y <= 0 && x + dc.w >= (int)gfx_w);
  int r;
  if (sh_on && !sh_ready) sh_init();
  if (dc.gl) dc_glass(x, y);
  for (r = y0; r < y1; r++) {
    const uint32_t* bg = dc.bg + (uint32_t)r * gfx_w;
    volatile uint32_t* out = (volatile uint32_t*)(base + (uint32_t)r * pitch);
    int in_win = r >= y && r < y + dc.ih && r < dc.ylim && wx0 < wx1;
    const uint32_t* src = 0;      /* indexado pela coluna da tela */
    int o0 = 0, o1 = 0;           /* trecho opaco visivel */
    int in_cur = r >= cy && r < cy + cur_rows;
    uint32_t ay = sh_on && r >= y - SH_PT && r < y + dc.h + SH_PB && r < dc.ylim
                    ? sh_row_a(r, y, dc.h) : 0;
    if (in_win) {
      src = dc.win + (r - y) * dc.iw - ix;
      o0 = ix + dc.run[2 * (r - y)];
      o1 = ix + dc.run[2 * (r - y) + 1];
      if (o0 < wx0) o0 = wx0;
      if (o1 > wx1) o1 = wx1;
      if (o0 > o1) o0 = o1 = wx0;
    }
    if (!ay && !in_cur) {
      /* Caso comum: cada pedaco vai direto, sem copia intermediaria. */
      if (!in_win) {
        dc_copy(out + x0, bg + x0, (uint32_t)(x1 - x0));
        continue;
      }
      if (x0 < wx0) dc_copy(out + x0, bg + x0, (uint32_t)(wx0 - x0));
      if (wx0 < o0) dc_mix_span(out, src, bg, r, wx0, o0);
      if (o0 < o1) dc_copy(out + o0, src + o0, (uint32_t)(o1 - o0));
      if (o1 < wx1) dc_mix_span(out, src, bg, r, o1, wx1);
      if (wx1 < x1) dc_copy(out + wx1, bg + wx1, (uint32_t)(x1 - wx1));
      continue;
    }
    dc_copy(dc.line + x0, bg + x0, (uint32_t)(x1 - x0));
    if (ay) {
      /* sombra: fundo escurecido, depois a janela por cima; o miolo abaixo
       * dos cantos redondos fica de fora (como em win_shadow) */
      int s0 = x - SH_PL > x0 ? x - SH_PL : x0;
      int s1 = x + dc.w + SH_PR < x1 ? x + dc.w + SH_PR : x1;
      if (r >= y + UI_RADIUS && r < y + dc.h) {
        int m0 = x < s0 ? s0 : x > s1 ? s1 : x;
        int m1 = x + dc.w < s0 ? s0 : x + dc.w > s1 ? s1 : x + dc.w;
        sh_span(dc.line, s0, m0, ay, x, x + dc.w);
        sh_span(dc.line, m1, s1, ay, x, x + dc.w);
      } else if (s0 < s1) {
        sh_span(dc.line, s0, s1, ay, x, x + dc.w);
      }
    }
    if (in_win) {
      if (wx0 < o0) dc_mix_span(dc.line, src, dc.line, r, wx0, o0);
      if (o0 < o1) dc_copy(dc.line + o0, src + o0, (uint32_t)(o1 - o0));
      if (o1 < wx1) dc_mix_span(dc.line, src, dc.line, r, o1, wx1);
    }
    if (in_cur) {
      const char* row = cur_row[(r - cy) / scale];
      int rx, ox;
      for (rx = 0; rx < CUR_W; rx++) {
        if (row[rx] == ' ') continue;
        for (ox = 0; ox < scale; ox++) {
          int px = cx + rx * scale + ox;
          if (px >= x0 && px < x1) dc.line[px] = row[rx] == 'W' ? white : black;
        }
      }
    }
    dc_copy(out + x0, dc.line + x0, (uint32_t)(x1 - x0));
  }
}

/* Escreve fundo, janela e cursor na pagina visivel, so na regiao que mudou. Sem
 * trocar de pagina: a outra volta no quadro inteiro, ao soltar. */
static void dc_present(int x, int y, int cx, int cy) {
  int scale = cur_scale();
  int cw = CUR_W * scale, chh = CUR_H * scale;
  int x0 = x, y0 = y, x1 = x + dc.w, y1 = y + dc.h;
  volatile uint8_t* base = gfx_lfb + gfx_front_y * gfx_pitch_bytes;
  uint32_t pitch = gfx_pitch_bytes;
  int cur_rows = gpu_hwcur ? 0 : chh;   /* cursor da placa: nao entra na imagem */
  if (rit_run) rc_hide(1);              /* a seta vai na imagem do arrasto */
  dc_grow(&x0, &y0, &x1, &y1, dc.x, dc.y, dc.w, dc.h);
  dc_grow_sh(&x0, &y0, &x1, &y1, x, y);
  dc_grow_sh(&x0, &y0, &x1, &y1, dc.x, dc.y);
  dc_grow(&x0, &y0, &x1, &y1, dc.cx, dc.cy, cw, chh);
  dc_grow(&x0, &y0, &x1, &y1, cx, cy, cw, chh);
  if (x0 < 0) x0 = 0;
  if (y0 < 0) y0 = 0;
  if (x1 > (int)gfx_w) x1 = (int)gfx_w;
  if (y1 > (int)gfx_h) y1 = (int)gfx_h;
  dc.moved = 0;
  cursor_saved = 0;
  dc.x = x;
  dc.y = y;
  dc.cx = cx;
  dc.cy = cy;
  if (x0 >= x1 || y0 >= y1) return;
  /* com driver a tela e o back buffer; sem ele, a pagina visivel do LFB */
  if (gpu_drv && gfx_offscreen) {
    base = gfx_back;
    pitch = gfx_w * 4u;
  }
  dc_rows(base, pitch, x, y, x0, y0, x1, y1, cx, cy, cur_rows);
  if (gpu_drv && gfx_offscreen) {
    struct gpu_rect d;
    d.x = x0;
    d.y = y0;
    d.w = x1 - x0;
    d.h = y1 - y0;
    gfx_cur_shown.x = cx;
    gfx_cur_shown.y = cy;
    gfx_cur_shown.w = cur_rows ? cw : 0;
    gfx_cur_shown.h = cur_rows;
    gfx_gpu_show(&d, 1);
    if (gpu_hwcur) gfx_hwcur_move(cx, cy);
  }
}

