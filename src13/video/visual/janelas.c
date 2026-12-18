/* visual/janelas.c - redimensionar, Gerenciador interno, desenho das janelas wm_*, abrir janelas.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---- redimensionar por qualquer canto ---------------------------------- */
#define RS_L 1
#define RS_R 2
#define RS_T 4
#define RS_B 8
static int rs_code, rs_mx0, rs_my0, rs_x0, rs_y0, rs_w0, rs_h0;

/* Canto (RS_L|RS_T, ...) sob o rato, ou 0. k = tamanho da zona do canto. */
static int win_corner(int mx, int my, int x, int y, int w, int h, int k) {
  int c = 0;
  if (mx < x || my < y || mx >= x + w || my >= y + h) return 0;
  if (mx < x + k) c |= RS_L;
  else if (mx >= x + w - k) c |= RS_R;
  if (my < y + k) c |= RS_T;
  else if (my >= y + h - k) c |= RS_B;
  /* so cantos: precisa de um lado horizontal e um vertical */
  if (!(c & (RS_L | RS_R)) || !(c & (RS_T | RS_B))) return 0;
  return c;
}

static void rs_begin(int code, int mx, int my, int x, int y, int w, int h) {
  rs_code = code;
  rs_mx0 = mx;
  rs_my0 = my;
  rs_x0 = x;
  rs_y0 = y;
  rs_w0 = w;
  rs_h0 = h;
}

/* Novo retangulo: o canto agarrado segue o rato, o oposto fica parado. */
static void rs_apply(int mx, int my, int min_w, int min_h, int max_x, int max_y,
                     int* x, int* y, int* w, int* h) {
  int dx = mx - rs_mx0, dy = my - rs_my0;
  int x0 = rs_x0, y0 = rs_y0, x1 = rs_x0 + rs_w0, y1 = rs_y0 + rs_h0;
  if (rs_code & RS_L) {
    x0 += dx;
    if (x0 > x1 - min_w) x0 = x1 - min_w;
    if (x0 < 0) x0 = 0;
  }
  if (rs_code & RS_R) {
    x1 += dx;
    if (x1 < x0 + min_w) x1 = x0 + min_w;
    if (x1 > max_x) x1 = max_x;
  }
  if (rs_code & RS_T) {
    y0 += dy;
    if (y0 > y1 - min_h) y0 = y1 - min_h;
    if (y0 < 0) y0 = 0;
  }
  if (rs_code & RS_B) {
    y1 += dy;
    if (y1 < y0 + min_h) y1 = y0 + min_h;
    if (y1 > max_y) y1 = max_y;
  }
  *x = x0;
  *y = y0;
  *w = x1 - x0;
  *h = y1 - y0;
}

/* Gerenciador: tela principal com o basico do PC (versao do SODOS, build,
 * processador, memoria, video, temperatura, tempo ligado), para identificar
 * de relance qual kernel esta rodando e em que maquina. */
const char* version_boot_note(void); /* kernel/version.c */
int sodos_build(void);                /* kernel/version.c */
#define MGR_LINES 12  /* linhas que mgr_draw_info desenha (altura da janela) */

static char mgr_cpu_name[49];
static struct k_hwstat mgr_hw;
static int mgr_hw_ok = -2;      /* -2 nunca leu; 0 ok; -1 sem historico ainda */
static uint32_t mgr_hw_ms;

static void mgr_cat(char* d, int max, const char* s) {
  int n = 0;
  while (d[n]) n++;
  while (*s && n < max - 1) d[n++] = *s++;
  d[n] = 0;
}

static void mgr_cat_u(char* d, int max, uint32_t v) {
  char t[12];
  int n = 0;
  do {
    t[n++] = (char)('0' + v % 10u);
    v /= 10u;
  } while (v && n < 11);
  {
    char r[12];
    int i;
    for (i = 0; i < n; i++) r[i] = t[n - 1 - i];
    r[n] = 0;
    mgr_cat(d, max, r);
  }
}

/* Nome do processador pelo CPUID (0x80000002..4), sem os espacos da frente. */
static const char* mgr_cpu(void) {
  if (!mgr_cpu_name[0]) {
    uint32_t a, b, c, d, r[12], i;
    const char* s;
    int k = 0;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000000u), "c"(0));
    if (a < 0x80000004u) {
      mgr_cat(mgr_cpu_name, (int)sizeof mgr_cpu_name, "(CPUID sem nome)");
      return mgr_cpu_name;
    }
    for (i = 0; i < 3; i++)
      __asm__ volatile("cpuid"
                       : "=a"(r[i * 4]), "=b"(r[i * 4 + 1]), "=c"(r[i * 4 + 2]), "=d"(r[i * 4 + 3])
                       : "a"(0x80000002u + i), "c"(0));
    s = (const char*)r;
    while (*s == ' ') s++;
    while (s < (const char*)r + 48 && *s && k < 48) {
      if (*s == ' ' && k && mgr_cpu_name[k - 1] == ' ') { s++; continue; }
      mgr_cpu_name[k++] = *s++;
    }
    while (k && mgr_cpu_name[k - 1] == ' ') k--;
    mgr_cpu_name[k] = 0;
  }
  return mgr_cpu_name;
}

/* "Rotulo: valor", cortado na largura da janela. */
static void mgr_row(struct wm_win* w, int y, int scale, const char* label, const char* val,
                    uint32_t fg, uint32_t bg) {
  char b[128];
  int max = (w->w - 16) / (FONT_W * scale);
  b[0] = 0;
  mgr_cat(b, (int)sizeof b, label);
  {
    /* alinha os valores numa coluna (rotulos com ate 12 letras) */
    int n = 0;
    while (b[n]) n++;
    while (n < 13) b[n++] = ' ';
    b[n] = 0;
  }
  mgr_cat(b, (int)sizeof b, val);
  if (max < 1) return;
  if (max < (int)sizeof b) b[max] = 0;
  draw_string_scaled(w->x + 8, y, b, fg, bg, scale);
}

/* Menu "Arquivo" do Gerenciador: a barra fica logo abaixo do titulo; o menu
 * aberto e desenhado pelo laco do WIN por cima de tudo, como o "File" do Bloco
 * de notas embutido. */
#define MGR_MENU_N 3
static const char* const mgr_menu_item[MGR_MENU_N] = {"Gerenciador de programas",
                                                      "Analisador de arena baixa", "Fechar"};
static int mgr_menu;            /* 1 = menu aberto */
static int mgr_menu_hot = -1;   /* linha sob o mouse */

static void mgr_bar_rect(struct wm_win* w, int title_h, int scale, int* x, int* y, int* bw,
                         int* bh) {
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  *x = w->x + 4;
  *y = w->y + title_h;
  *bw = 7 * FONT_W * scale + 12;
  *bh = note_menubar_h(ch);
}

static void mgr_menu_rect(struct wm_win* w, int title_h, int scale, int* x, int* y, int* mw,
                          int* mh, int* item_h) {
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  *item_h = ch + (scale > 1 ? 8 : 4);
  *x = w->x + 4;
  *y = w->y + title_h + note_menubar_h(ch);
  *mw = 25 * FONT_W * scale + 28 + (ui_th.icons ? *item_h * 6 / 10 + 10 : 0);
  *mh = MGR_MENU_N * (*item_h) + 4;
  if (*x + *mw > (int)gfx_w - 2) *x = (int)gfx_w - 2 - *mw;
  if (*y + *mh > (int)gfx_h - 2) *y = (int)gfx_h - 2 - *mh;
  if (*x < 2) *x = 2;
}

/* Linha do menu sob (px,py), ou -1. */
static int mgr_menu_hit(struct wm_win* w, int title_h, int scale, int px, int py) {
  int x, y, mw, mh, ih, it;
  mgr_menu_rect(w, title_h, scale, &x, &y, &mw, &mh, &ih);
  if (!wm_pt(px, py, x, y + 2, mw, MGR_MENU_N * ih)) return -1;
  it = (py - (y + 2)) / ih;
  return it < MGR_MENU_N ? it : -1;
}

static void mgr_draw_info(struct wm_win* w, int title_h, int scale, uint32_t fg, uint32_t bg) {
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int lh = ch + 2 * scale;
  int y = w->y + title_h + 8;
  int n = smp_cpu_count(), on = 0, busy = 0, i;
  uint32_t now = net_ms();
  char b[96];
  struct k_cpu_stat st;
  for (i = 0; i < n; i++)
    if (smp_cpu_stat(i, &st) == 0 && st.online) {
      on++;
      if (st.state) busy++;
    }
  /* sensores e memoria: no maximo uma leitura por segundo */
  if (mgr_hw_ok == -2 || now - mgr_hw_ms >= 1000u) {
    mgr_hw_ok = thermal_stat(&mgr_hw);
    mgr_hw_ms = now;
  }

  draw_string_scaled(w->x + 8, y, sodos_version(), fg, bg, scale);
  y += lh;
  if (version_boot_note()[0]) draw_string_scaled(w->x + 8, y, version_boot_note(), fg, bg, scale);
  y += lh + 4 * scale;

  b[0] = 0;
  mgr_cat(b, (int)sizeof b, "build ");
  mgr_cat_u(b, (int)sizeof b, (uint32_t)sodos_build());
  mgr_row(w, y, scale, "Kernel:", b, fg, bg);
  y += lh;
  mgr_row(w, y, scale, "Processador:", mgr_cpu(), fg, bg);
  y += lh;

  b[0] = 0;
  mgr_cat_u(b, (int)sizeof b, (uint32_t)on);
  mgr_cat(b, (int)sizeof b, "/");
  mgr_cat_u(b, (int)sizeof b, (uint32_t)n);
  mgr_cat(b, (int)sizeof b, " online, ");
  mgr_cat_u(b, (int)sizeof b, (uint32_t)busy);
  mgr_cat(b, (int)sizeof b, " ativas");
  if (mgr_hw_ok == 0) {
    mgr_cat(b, (int)sizeof b, ", carga ");
    mgr_cat_u(b, (int)sizeof b, (uint32_t)(mgr_hw.load_pct < 0 ? 0 : mgr_hw.load_pct));
    mgr_cat(b, (int)sizeof b, "%");
  }
  mgr_row(w, y, scale, "CPUs:", b, fg, bg);
  y += lh;

  b[0] = 0;
  if (mgr_hw_ok != -2 && mgr_hw.mem_total_mb) {
    mgr_cat_u(b, (int)sizeof b, mgr_hw.mem_total_mb);
    mgr_cat(b, (int)sizeof b, " MB, livre ");
    mgr_cat_u(b, (int)sizeof b, mgr_hw.mem_free_mb);
    mgr_cat(b, (int)sizeof b, " MB");
  } else {
    mgr_cat(b, (int)sizeof b, "(sem leitura)");
  }
  mgr_row(w, y, scale, "Memoria:", b, fg, bg);
  y += lh;

  b[0] = 0;
  mgr_cat_u(b, (int)sizeof b, gfx_w);
  mgr_cat(b, (int)sizeof b, "x");
  mgr_cat_u(b, (int)sizeof b, gfx_h);
  if (gfx_wide && gfx_wide_x2) {
    mgr_cat(b, (int)sizeof b, " (2 monitores: ");
    mgr_cat_u(b, (int)sizeof b, gfx_wide_x2);
    mgr_cat(b, (int)sizeof b, " + ");
    mgr_cat_u(b, (int)sizeof b, gfx_w - gfx_wide_x2);
    mgr_cat(b, (int)sizeof b, ")");
  }
  mgr_row(w, y, scale, "Video:", b, fg, bg);
  y += lh;

  b[0] = 0;
  if (mgr_hw_ok != -2 && mgr_hw.gpu_n > 0) {
    for (i = 0; i < mgr_hw.gpu_n && i < HW_GPUS; i++) {
      char nm[17];
      int j;
      for (j = 0; j < 16 && mgr_hw.gpu_name[i][j]; j++) nm[j] = mgr_hw.gpu_name[i][j];
      nm[j] = 0;
      if (i) mgr_cat(b, (int)sizeof b, ", ");
      mgr_cat(b, (int)sizeof b, nm[0] ? nm : "?");
    }
  } else {
    mgr_cat(b, (int)sizeof b, gfx_bochs ? "Bochs/QEMU (VBE)" : "framebuffer do boot");
  }
  mgr_row(w, y, scale, "Placa video:", b, fg, bg);
  y += lh;

  b[0] = 0;
  if (mgr_hw_ok != -2 && mgr_hw.sensor && mgr_hw.cpu_c != HW_NONE) {
    mgr_cat(b, (int)sizeof b, "CPU ");
    mgr_cat_u(b, (int)sizeof b, (uint32_t)(mgr_hw.cpu_c < 0 ? 0 : mgr_hw.cpu_c));
    mgr_cat(b, (int)sizeof b, " C");
    if (mgr_hw.ssd_c != HW_NONE) {
      mgr_cat(b, (int)sizeof b, ", SSD ");
      mgr_cat_u(b, (int)sizeof b, (uint32_t)(mgr_hw.ssd_c < 0 ? 0 : mgr_hw.ssd_c));
      mgr_cat(b, (int)sizeof b, " C");
    }
  } else {
    mgr_cat(b, (int)sizeof b, "(sem sensor)");
  }
  mgr_row(w, y, scale, "Temperatura:", b, fg, bg);
  y += lh;

  {
    uint32_t s = now / 1000u, d = s / 86400u;
    b[0] = 0;
    if (d) {
      mgr_cat_u(b, (int)sizeof b, d);
      mgr_cat(b, (int)sizeof b, "d ");
    }
    mgr_cat_u(b, (int)sizeof b, s / 3600u % 24u);
    mgr_cat(b, (int)sizeof b, "h ");
    mgr_cat_u(b, (int)sizeof b, s / 60u % 60u);
    mgr_cat(b, (int)sizeof b, "min");
  }
  mgr_row(w, y, scale, "Ligado ha:", b, fg, bg);
  y += lh + 4 * scale;

  draw_string_scaled(w->x + 8, y, "Arraste a barra. Canto = tamanho.", fg, bg, scale);
  y += lh;
  draw_string_scaled(w->x + 8, y, "X fecha. Iniciar: Bloco de notas.", fg, bg, scale);
}

static void wm_draw_inner(struct wm_win* w, int focus, int title_h, int scale,
                          uint32_t col_win, uint32_t col_title, uint32_t col_white,
                          uint32_t col_black, uint32_t col_btn, uint32_t col_inactive) {
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int close_s = title_h - 4;
  int close_x = w->x + w->w - close_s - TB_PAD;
  uint32_t tc = focus ? col_title : col_inactive;
  int ty = w->y + (title_h - ch) / 2;
  /* barra de titulo de vidro, cantos de cima arredondados; nos cantos aparece
     o que esta atras da janela. Tela cheia (F11): o titulo fica acima da
     tela e nao e desenhado. */
  int sem_titulo = w->y + title_h <= 0;
  if (!sem_titulo) glass_title_frame(w->x, w->y, w->w, w->h, title_h, focus, wm_is_max(w));
  fill_rect(w->x, w->y + title_h, w->w, w->h - title_h, col_win);
  if (sem_titulo)
    ;
  else if (wf_on())
    wf_text(w->x + 12, w->y + (title_h - wfont_height()) / 2, w->title, gui_col(UI_TTEXT),
            close_x - 2 * close_s - 14);
  else
    draw_text_t(w->x + 12, ty, w->title, gui_col(UI_TTEXT), scale);
  if (!sem_titulo) {
    fill_round(close_x, w->y + 3, close_s, close_s, ui_th.modern ? close_s / 2 : 5,
               gui_col(ui_th.close));
    draw_text_t(close_x + (close_s > FONT_W * scale ? (close_s - FONT_W * scale) / 2 : 0),
                ty, "x", gui_col(ui_th.modern ? 0xFFFFFFu : UI_TEXT), scale);
    title_max_btn(close_x - close_s - 4, w->y + 3, close_s, wm_is_max(w));
    title_min_btn(close_x - 2 * close_s - 8, w->y + 3, close_s);
  }
  fill_rect(w->x + w->w - 12, w->y + w->h - 12, 10, 10, col_black);
  fill_rect(w->x + w->w - 11, w->y + w->h - 11, 8, 8, col_btn);
  if (w->kind == WM_KIND_NOTE) {
    int mb_h = note_menubar_h(ch);
    int fw = note_file_w(scale);
    uint32_t file_bg = note_file_menu ? col_title : col_win;
    uint32_t file_fg = note_file_menu ? col_white : col_black;
    fill_rect(w->x, w->y + title_h, w->w, mb_h, col_win);
    fill_rect(w->x + 4, w->y + title_h + 1, fw, mb_h - 2, file_bg);
    draw_string_scaled(w->x + 8, w->y + title_h + 2, "File", file_fg, file_bg, scale);
    draw_note_text(w, title_h + mb_h, col_black, col_win, scale);
  } else if ((w->kind == WM_KIND_APP || w->kind == WM_KIND_RUN) && w->st) {
    int ih = ch;
    int y0 = w->y + title_h + 2;
    int vis = app_vis_lines(w, title_h, ch);
    int li;
    int top;
    struct app_state* st = w->st;
    app_scroll_by(st, vis, 0);
    top = st->view;
    if (vis > st->nlines - top) vis = st->nlines - top;
    if (vis < 0) vis = 0;
    for (li = 0; li < vis; li++) {
      int src = top + li;
      int ry = y0 + li * ih;
      if (w->kind == WM_KIND_APP && src == st->sel) {
        fill_rect(w->x + 4, ry, w->w - 8, ih, col_title);
        draw_string_scaled(w->x + 8, ry + 1, st->lines[src], col_white, col_title, scale);
      } else {
        draw_string_scaled(w->x + 8, ry + 1, st->lines[src], col_black, col_win, scale);
      }
    }
    draw_string_scaled(w->x + 6, w->y + w->h - ch - 2, st->status, col_black, col_win, scale);
  } else if (w->kind == WM_KIND_CMD && w->st) {
    cmd_draw(w, focus, title_h, scale, col_white, col_black);
  } else if (w->kind == WM_KIND_DISP) {
    disp_draw(w, title_h, scale, disp_hot, col_win, col_title, col_white, col_black);
  } else if (w->kind == WM_KIND_FONT) {
    font_draw(w, title_h, scale, col_win, col_title, col_white, col_black);
  } else if (w->kind == WM_KIND_MGR) {
    int mbx, mby, mbw, mbh;
    uint32_t mbg = mgr_menu ? gui_col(UI_HOT) : col_win;
    mgr_bar_rect(w, title_h, scale, &mbx, &mby, &mbw, &mbh);
    fill_rect(mbx, mby + 1, mbw, mbh - 2, mbg);
    draw_string_scaled(mbx + 6, mby + 2, "Arquivo", mgr_menu ? gui_col(UI_HOT_TEXT) : col_black, mbg,
                       scale);
    fill_rect(w->x, mby + mbh - 1, w->w, 1, gui_col(UI_DIM));
    mgr_draw_info(w, title_h + mbh, scale, col_black, col_win);
  } else {
    mgr_draw_info(w, title_h, scale, col_black, col_win);
  }
}

static void wm_draw_window(struct wm_win* w, int focus, int title_h, int scale,
                           uint32_t col_win, uint32_t col_title, uint32_t col_white,
                           uint32_t col_black, uint32_t col_btn, uint32_t col_inactive) {
  wm_draw_inner(w, focus, title_h, scale, col_win, col_title, col_white, col_black, col_btn,
                col_inactive);
  if (w->y + title_h > 0) glass_outline(w->x, w->y, w->w, w->h, title_h, wm_is_max(w));
}

static int disp_row_h(int scale) {
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  return ch + (scale > 1 ? 4 : 2);
}

#define DISP_N (GFX_MODE_N + 1)

static int disp_vis_rows(struct wm_win* w, int title_h, int scale) {
  int ih = disp_row_h(scale);
  int vis = (w->h - title_h - 12) / ih;
  if (vis < 1) vis = 1;
  if (vis > DISP_N) vis = DISP_N;
  return vis;
}

static void disp_scroll_by(struct wm_win* w, int title_h, int scale, int dz) {
  int vis = disp_vis_rows(w, title_h, scale);
  int max = DISP_N - vis;
  if (max < 0) max = 0;
  disp_scroll += dz;
  if (disp_scroll < 0) disp_scroll = 0;
  if (disp_scroll > max) disp_scroll = max;
}

/* Lista de resolucoes da janela Configuracoes de tela. */
static void disp_draw(struct wm_win* w, int title_h, int scale, int hot,
                      uint32_t col_win, uint32_t col_title, uint32_t col_white, uint32_t col_black) {
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int ih = disp_row_h(scale);
  int mi;
  int row = 0;
  int y0 = w->y + title_h + 4;
  int y1 = w->y + w->h - 4;
  disp_scroll_by(w, title_h, scale, 0);
  for (mi = disp_scroll; mi < DISP_N; mi++) {
    int mode = mi - 1;
    int ry = y0 + row * ih;
    int on = mi == 0 ? gfx_mode_sel < 0
                     : ((uint32_t)gfx_w == gfx_mode_w[mode] && (uint32_t)gfx_h == gfx_mode_h[mode]);
    int hi = (mi == hot);
    uint32_t bg = hi ? col_title : col_win;
    uint32_t fg = hi ? col_white : col_black;
    const char* name = mi == 0 ? "Padrao" : gfx_mode_name[mode];
    if (ry + ih > y1) break;
    fill_rect(w->x + 4, ry, w->w - 8, ih, bg);
    draw_string_scaled(w->x + 10, ry + (ih - ch) / 2, name, fg, bg, scale);
    if (on)
      draw_string_scaled(w->x + w->w - FONT_W * scale - 12, ry + (ih - ch) / 2,
                         "*", fg, bg, scale);
    row++;
  }
}

static int wm_find_kind(struct wm_win* wins, int kind) {
  int i;
  for (i = 0; i < WM_MAX; i++)
    if (wins[i].used && wins[i].kind == kind) return i;
  return -1;
}

static int wm_alloc(struct wm_win* wins) {
  int i;
  for (i = 0; i < WM_MAX; i++)
    if (!wins[i].used) {
      /* vaga de uma janela RUN que fechou sem passar pelo laco do auto_close:
       * a marca velha fecharia a janela nova no proximo programa que acabar */
      wins[i].auto_close = 0;
      wins[i].min = 0;
      *av_jan(i) = (uint8_t)av_at;
      return i;
    }
  serial_puts("[visual] janelas do WIN: as " WM_MAX_TXT " estao em uso; a nova nao abriu\n");
  return -1;
}

static int gfx_bar_h(int big) {
  int scale = big ? 2 : 1;
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  return ch + (big ? 8 : 2);
}

/* Mantem a janela dentro da resolucao escolhida (640x480 ate 1024x768). */
static void wm_clamp_rect(int* x, int* y, int* w, int* h, int big) {
  int limit_h = (int)gfx_h - gfx_bar_h(big) - 4;
  /* tela estendida: no maximo a largura de uma tela */
  int limit_w = (gfx_wide ? (int)gfx_wide_x2 : (int)gfx_w) - 8;
  if (limit_w < 40) limit_w = (int)gfx_w;
  if (limit_h < 40) limit_h = (int)gfx_h;
  if (*w > limit_w) *w = limit_w;
  if (*h > limit_h) *h = limit_h;
  if (*w < 40) *w = limit_w < 40 ? limit_w : 40;
  if (*h < 40) *h = limit_h < 40 ? limit_h : 40;
  if (*x < 0) *x = 0;
  if (*y < 0) *y = 0;
  if (*x + *w > (int)gfx_w) *x = (int)gfx_w - *w;
  if (*y + *h > limit_h) *y = limit_h - *h;
  if (*x < 0) *x = 0;
  if (*y < 0) *y = 0;
}

/* Bloco de notas do proprio WIN (sem o NOTEPAD.EXE no disco). */
static void wm_open_note_win(struct wm_win* wins, int* focus, int big) {
  int i = wm_find_kind(wins, WM_KIND_NOTE);
  if (i < 0) i = wm_alloc(wins);
  if (i < 0) return;
  if (!wins[i].used) {
    wins[i].used = 1;
    wins[i].kind = WM_KIND_NOTE;
    wins[i].x = big ? gfx_sx(160) : 20;
    wins[i].y = big ? gfx_sy(70) : 6;
    wins[i].w = big ? gfx_sx(620) : 260;
    wins[i].h = big ? gfx_sy(400) : 130;
    wm_clamp_rect(&wins[i].x, &wins[i].y, &wins[i].w, &wins[i].h, big);
    note_load("C:\\readme.txt");
    note_set_title(&wins[i]);
    note_file_menu = 0;
    note_dlg = 0;
  }
  wm_raise(&wins[i]);
  *focus = i;
}

static void wm_open_notepad_file(struct wm_win* wins, int* focus, int big, const char* file);
/* Iniciar > Bloco de notas, icone fixo, barra de tarefas: o NOTEPAD.EXE vazio. */
static void wm_open_notepad(struct wm_win* wins, int* focus, int big) {
  wm_open_notepad_file(wins, focus, big, 0);
}

static int wm_count_kind(struct wm_win* wins, int kind) {
  int i;
  int n = 0;
  for (i = 0; i < WM_MAX; i++)
    if (wins[i].used && wins[i].kind == kind) n++;
  return n;
}

static void wm_place(struct wm_win* w, struct wm_win* wins, int big, int kind) {
  int n = wm_count_kind(wins, kind);
  w->x = (big ? gfx_sx(28) : 4) + (n % 4) * (big ? gfx_sx(26) : 12);
  w->y = (big ? gfx_sy(28) : 2) + (n % 4) * (big ? gfx_sy(22) : 8);
  w->w = big ? gfx_sx(420) : 300;
  w->h = big ? gfx_sy(460) : 170;
  wm_clamp_rect(&w->x, &w->y, &w->w, &w->h, big);
}

static void run_scroll(struct app_state* st) {
  int r;
  int c;
  for (r = 1; r < APP_LINES; r++)
    for (c = 0; c < APP_COLS; c++) st->lines[r - 1][c] = st->lines[r][c];
  st->lines[APP_LINES - 1][0] = '\0';
  run_row = APP_LINES - 1;
}

static void run_add(char ch) {
  struct app_state* st = run_out;
  if (!st) return;
  if (in_task()) win_api_dirty = 1;
  if (ch == '\r') return;
  if (ch == '\b') {
    if (run_col > 0) st->lines[run_row][--run_col] = '\0';
    return;
  }
  if (ch == '\n' || run_col >= APP_COLS - 1) {
    st->lines[run_row][run_col] = '\0';
    st->nlines = run_row + 1;
    run_row++;
    run_col = 0;
    if (run_row >= APP_LINES) run_scroll(st);
    st->lines[run_row][0] = '\0';
    if (ch == '\n') return;
  }
  st->lines[run_row][run_col++] = ch;
  st->lines[run_row][run_col] = '\0';
  st->nlines = run_row + 1;
}

static void run_puts(const char* s) {
  if (!s) return;
  while (*s) run_add(*s++);
}

static void wm_slot_copy(uint8_t* dst, const uint8_t* src) {
  uint32_t i;
  for (i = 0; i < PROG_SLOT_N; i++) dst[i] = src[i];
}

/* Janela de saida para um programa; -1 se nao deu. */
static int wm_new_run_window(struct wm_win* wins, int big, const char* path,
                             struct wm_win* owner) {
  const char* base;
  const char* p;
  int i = wm_alloc(wins);
  if (i < 0) {
    app_status_set("sem janela");
    return -1;
  }
  wins[i].st = (struct app_state*)kmalloc(sizeof(struct app_state));
  if (!wins[i].st) {
    app_status_set("sem memoria");
    return -1;
  }
  app_zero(wins[i].st);
  wins[i].kind = WM_KIND_RUN;
  {
    int nrun = wm_count_kind(wins, WM_KIND_RUN);
    wins[i].x = (owner && owner->used ? owner->x : (big ? gfx_sx(40) : 8)) + nrun * (big ? gfx_sx(18) : 8);
    wins[i].y = (owner && owner->used ? owner->y : (big ? gfx_sy(40) : 8)) + nrun * (big ? gfx_sy(16) : 8);
  }
  wins[i].w = big ? gfx_sx(420) : 280;
  wins[i].h = big ? gfx_sy(300) : 120;
  wm_clamp_rect(&wins[i].x, &wins[i].y, &wins[i].w, &wins[i].h, big);
  wins[i].used = 1;
  wins[i].auto_close = 0;
  base = path;
  for (p = path; *p; p++)
    if (*p == '\\' || *p == ':') base = p + 1;
  app_copy(wins[i].title, (int)sizeof(wins[i].title), base);
  wm_raise(&wins[i]);
  run_out = wins[i].st;
  run_row = 0;
  run_col = 0;
  wins[i].st->lines[0][0] = '\0';
  return i;
}

static void wm_run_status(struct wm_win* w, int rc) {
  char num[16];
  char msg[40];
  int k = 0;
  int j = 0;
  if (rc <= MOD_ERR_NOTFOUND && rc >= MOD_ERR_DEPTH) {
    app_copy(w->st->status, (int)sizeof(w->st->status), mod_last_error());
    return;
  }
  if (rc == 0) {   /* terminou bem: a janela some sozinha */
    w->auto_close = 1;
    run_close_pending = 1;
    win_api_dirty = 1;
  }
  app_copy(msg, (int)sizeof(msg), "retornou ");
  int32_to_string(rc, num, (int)sizeof(num));
  while (msg[k]) k++;
  while (num[j] && k < (int)sizeof(msg) - 1) msg[k++] = num[j++];
  msg[k] = '\0';
  app_copy(w->st->status, (int)sizeof(w->st->status), msg);
}

