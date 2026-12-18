/* visual/abrir.c - abrir janelas (navegador, video, imagem, fontes...), menu Iniciar.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
static void wm_open_browser(struct wm_win* wins, int* focus, int big) {
  char exe[48];
  if (gui_raise_title("Navegador")) return;
  if (desk_find("D:\\BROWSER.EXE", exe, (int)sizeof(exe)) && file_size(exe) > 0) {
    wm_exec(wins, focus, big, exe);
    return;
  }
  {
    int nw = wm_new_run_window(wins, big, "Navegador", 0);
    serial_puts("[visual] sem D:BROWSER.EXE nem U:BROWSER.EXE (make disk-files)\n");
    if (nw >= 0) {
      run_puts("BROWSER.EXE nao encontrado em D:\\ nem em U:\\.\n\n"
               "Feche o QEMU e rode no Linux/WSL:\n"
               "  make disk-files\n"
               "  make run\n");
      run_out = 0;
      *focus = nw;
    }
  }
}

static void wm_open_video(struct wm_win* wins, int* focus, int big, const char* file) {
  char* argv[3];
  char exe[48];
  if (file && desk_find("D:\\VIDPLAY.EXE", exe, (int)sizeof(exe)) && file_size(exe) > 0) {
    argv[0] = exe;
    argv[1] = (char*)file;
    argv[2] = 0;
    wm_exec_sox(wins, focus, big, argv[0], app_win, 2, argv);
    return;
  }
  {
    int nw = wm_new_run_window(wins, big, "Video", 0);
    if (nw >= 0) {
      run_puts("VIDPLAY.EXE nao encontrado em D:\\ nem em U:\\.\n\n"
               "Feche o QEMU e rode:\n"
               "  make disk-files\n"
               "  make run\n");
      run_out = 0;
      *focus = nw;
    }
  }
}

static void wm_open_image(struct wm_win* wins, int* focus, int big, const char* file) {
  char* argv[3];
  char exe[48];
  if (file && desk_find("D:\\IMAGEVW.EXE", exe, (int)sizeof(exe)) && file_size(exe) > 0) {
    argv[0] = exe;
    argv[1] = (char*)file;
    argv[2] = 0;
    wm_exec_sox(wins, focus, big, argv[0], app_win, 2, argv);
    return;
  }
  {
    int nw = wm_new_run_window(wins, big, "Imagem", 0);
    if (nw >= 0) {
      run_puts("IMAGEVW.EXE nao encontrado em D:\\ nem em U:\\.\n\n"
               "Feche o QEMU e rode:\n"
               "  make disk-files\n"
               "  make run\n");
      run_out = 0;
      *focus = nw;
    }
  }
}

/* janela preta com ">_", o atalho do prompt no desktop */
static void draw_cmd_icon(int x, int y, int s, uint32_t fg, uint32_t bg) {
  int i;
  fill_rect(x, y, s, s, bg);
  fill_rect(x, y, s, 1, fg);
  fill_rect(x, y + s - 1, s, 1, fg);
  fill_rect(x, y, 1, s, fg);
  fill_rect(x + s - 1, y, 1, s, fg);
  if (s >= FONT_W * 2 + 6) {
    int rows = glyph_rows();
    draw_string_scaled(x + 4, y + (s - rows) / 2, ">_", fg, bg, 1);
    return;
  }
  for (i = 0; i < 4 && 3 + i < s; i++) {
    put_pixel(x + 3 + i, y + s / 2 - 3 + i, fg);
    put_pixel(x + 3 + i, y + s / 2 + 3 - i, fg);
  }
}

/* globo: circulo, equador e um meridiano, para o icone WEB do desktop */
static void draw_nav_icon(int x, int y, int s, uint32_t bg, uint32_t fg) {
  int cx, cy, r, i, j;
  fill_rect(x, y, s, s, bg);
  fill_rect(x, y, s, 1, fg);
  fill_rect(x, y + s - 1, s, 1, fg);
  fill_rect(x, y, 1, s, fg);
  fill_rect(x + s - 1, y, 1, s, fg);
  cx = x + s / 2;
  cy = y + s / 2;
  r = s / 2 - (s > 20 ? 4 : 2);
  if (r < 2) return;
  for (j = -r; j <= r; j++) {
    for (i = -r; i <= r; i++) {
      int d = i * i + j * j;
      int rim = d <= r * r && d >= (r - 1) * (r - 1);
      int eq = (j == 0) && d <= r * r;
      int mer = 0;
      if (d <= r * r) {
        int e = i * i * 4 + j * j;
        int inner = r > 2 ? (r - 2) * (r - 2) : 0;
        mer = e <= r * r && e >= inner;
      }
      if (rim || eq || mer) put_pixel(cx + i, cy + j, fg);
    }
  }
}

static void wm_open_app(struct wm_win* wins, int* focus, int big) {
  int i = wm_alloc(wins);
  struct app_state* st;
  if (i < 0) return;
  st = (struct app_state*)kmalloc(sizeof(struct app_state));
  if (!st) return;
  app_zero(st);
  wins[i].kind = WM_KIND_APP;
  wins[i].st = st;
  wm_place(&wins[i], wins, big, WM_KIND_APP);
  wins[i].used = 1;
  app_win = &wins[i];
  app_api_init();
  if (asm_build("explorer.asm") != 0) {
    app_set_title("Explorer");
    app_add("nao montou explorer.asm");
    app_status_set("asm explorer.asm no DOS");
    wm_raise(&wins[i]);
    *focus = i;
    return;
  }
  app_entry = (win_app_fn)PROG_SLOT;
  app_entry(WIN_MSG_INIT, app_api_table, st);
  wm_raise(&wins[i]);
  *focus = i;
}

/* Menu Iniciar: EXPLORER.EXE; sem ele no disco, o explorer.asm embutido. */
static void wm_open_explorer(struct wm_win* wins, int* focus, int big) {
  char exe[48];
  if (gui_raise_title("Explorer")) return;
  if (desk_find("D:\\EXPLORER.EXE", exe, (int)sizeof(exe)) && file_size(exe) > 0) {
    wm_exec(wins, focus, big, exe);
    return;
  }
  serial_puts("[visual] sem D:EXPLORER.EXE nem U:EXPLORER.EXE; usando explorer.asm\n");
  wm_open_app(wins, focus, big);
}

/* Clique numa pasta do desktop: Explorer em "visao de pasta" (EXPLORER /P
 * caminho). 0 se nao achou o EXPLORER.EXE (quem chama mostra a listagem). */
static int wm_open_folder(struct wm_win* wins, int* focus, int big, const char* path) {
  char exe[48];
  char* argv[4];
  if (!desk_find("D:\\EXPLORER.EXE", exe, (int)sizeof(exe)) || file_size(exe) <= 0) return 0;
  argv[0] = exe;
  argv[1] = (char*)"/P";
  argv[2] = (char*)path;
  argv[3] = 0;
  wm_exec_sox(wins, focus, big, exe, app_win, 3, argv);
  return 1;
}

static void wm_open_mgr(struct wm_win* wins, int* focus, int big) {
  int i = wm_find_kind(wins, WM_KIND_MGR);
  if (i < 0) i = wm_alloc(wins);
  if (i < 0) return;
  if (!wins[i].used) {
    wins[i].used = 1;
    wins[i].kind = WM_KIND_MGR;
    int scale = big ? 2 : 1;
    int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
    int title_h = ch + (big ? 4 : 2);
    int mx0, mw;
    wins[i].x = big ? gfx_sx(80) : 36;
    wins[i].y = big ? gfx_sy(56) : 8;
    /* largura: metade do monitor da esquerda (com dois monitores, so o 1o) */
    gfx_tela_de(0, &mx0, &mw);
    wins[i].w = big ? mw / 2 : 220;
    /* altura: a barra do menu e as MGR_LINES linhas, mais os dois respiros */
    wins[i].h = title_h + note_menubar_h(ch) + 8 + MGR_LINES * (ch + 2 * scale) + 8 * scale + 8;
    wm_clamp_rect(&wins[i].x, &wins[i].y, &wins[i].w, &wins[i].h, big);
    wm_copy_str(wins[i].title, (int)sizeof(wins[i].title), "Gerenciador");
  }
  wm_raise(&wins[i]);
  *focus = i;
}

static void wm_open_display(struct wm_win* wins, int* focus, int big) {
  int scale = big ? 2 : 1;
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int ih = ch + (big ? 4 : 2);
  int title_h = ch + (big ? 4 : 2);
  int i = wm_find_kind(wins, WM_KIND_DISP);
  if (i < 0) i = wm_alloc(wins);
  if (i < 0) return;
  if (!wins[i].used) {
    wins[i].used = 1;
    wins[i].kind = WM_KIND_DISP;
    wins[i].st = 0;
    wins[i].w = (gfx_gop ? 21 : 12) * FONT_W * scale + 48;  /* GOP: "(reinicie)" */
    wins[i].h = title_h + 8 + DISP_N * ih + 8;
    wins[i].x = big ? gfx_sx(160) : 40;
    wins[i].y = big ? gfx_sy(80) : 16;
    wm_clamp_rect(&wins[i].x, &wins[i].y, &wins[i].w, &wins[i].h, big);
    wm_copy_str(wins[i].title, (int)sizeof(wins[i].title), "Configuracoes de tela");
  }
  disp_hot = -1;
  disp_scroll = 0;
  wm_raise(&wins[i]);
  *focus = i;
}

static int font_sample_h(int scale) {
  if (scale < 1) scale = 1;
  return FONT_H * scale;
}

static int font_list_y(struct wm_win* w, int title_h, int scale) {
  return w->y + title_h + 8 + font_sample_h(scale) + 8;
}

static void font_blit(int px, int py, int max_x, const char* s, int which, int scale,
                      uint32_t fg, uint32_t bg) {
  int rows = (which == 0 && vga_bios_font_ok) ? FONT_H : 8;
  if (scale < 1) scale = 1;
  while (*s) {
    unsigned char c = (unsigned char)*s++;
    const uint8_t* g;
    int i, x;
    if (px + FONT_W * scale > max_x) break;
    if (which == 0 && vga_bios_font_ok)
      g = &vga_bios_font[(uint32_t)c * 32u];
    else if (c >= 32 && c <= 126)
      g = font8x8_basic[c - 32];
    else
      g = font8x8_basic['?' - 32];
    for (i = 0; i < rows; i++) {
      uint8_t bits = g[i];
      for (x = 0; x < FONT_W; x++) {
        uint32_t col = (bits & (uint8_t)(1u << (7 - x))) ? fg : bg;
        if (scale == 1)
          put_pixel(px + x, py + i, col);
        else
          fill_rect(px + x * scale, py + i * scale, scale, scale, col);
      }
    }
    px += FONT_W * scale;
  }
}

static void font_draw(struct wm_win* w, int title_h, int scale,
                      uint32_t col_win, uint32_t col_title, uint32_t col_white, uint32_t col_black) {
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int ih = ch + (scale > 1 ? 4 : 2);
  int y0 = font_list_y(w, title_h, scale);
  int which = (font_sel == 0 && vga_bios_font_ok) ? 0 : 1;
  int i;
  font_blit(w->x + 8, w->y + title_h + 8, w->x + w->w - 4,
            "Exemplo de fonte digitada", which, scale, col_black, col_win);
  for (i = 0; i < 2; i++) {
    int on = (i == which);
    int ry = y0 + i * ih;
    const char* name = i == 0 ? "VGA" : "8x8";
    fill_rect(w->x + 4, ry, w->w - 8, ih, col_win);
    draw_string_scaled(w->x + 10, ry + (ih - ch) / 2, name, col_black, col_win, scale);
    if (on)
      draw_string_scaled(w->x + w->w - FONT_W * scale - 12, ry + (ih - ch) / 2,
                         "*", col_black, col_win, scale);
  }
  (void)col_title;
  (void)col_white;
}

static void wm_open_fonts(struct wm_win* wins, int* focus, int big) {
  int scale = big ? 2 : 1;
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int ih = ch + (big ? 4 : 2);
  int title_h = ch + (big ? 4 : 2);
  int i = wm_find_kind(wins, WM_KIND_FONT);
  if (i < 0) i = wm_alloc(wins);
  if (i < 0) return;
  if (!wins[i].used) {
    wins[i].used = 1;
    wins[i].kind = WM_KIND_FONT;
    wins[i].st = 0;
    wins[i].w = 26 * FONT_W * scale + 24;
    wins[i].h = title_h + 8 + font_sample_h(scale) + 8 + 2 * ih + 8;
    wins[i].x = big ? gfx_sx(180) : 36;
    wins[i].y = big ? gfx_sy(90) : 18;
    wm_clamp_rect(&wins[i].x, &wins[i].y, &wins[i].w, &wins[i].h, big);
    wm_copy_str(wins[i].title, (int)sizeof(wins[i].title), "Fontes");
  }
  wm_raise(&wins[i]);
  *focus = i;
}

/* Texto que o bloco de notas abre sozinho (sem LINKEXT; a mesma lista do
 * @NOTEPAD do LINKEXT.CFG de exemplo). */
static int desk_is_text(const char* name) {
  static const char* const ext[] = {"TXT", "MD", "LOG", "INI", "CFG", "C", "H", "CSV"};
  int n = 0, dot = -1, i, k;
  while (name[n]) n++;
  for (i = 0; i < n; i++)
    if (name[i] == '.') dot = i;
  if (dot <= 0) return 0;
  for (k = 0; k < (int)(sizeof(ext) / sizeof(ext[0])); k++) {
    const char* e = ext[k];
    for (i = 0; e[i] && dot + 1 + i < n; i++) {
      char c = name[dot + 1 + i];
      if (c >= 'a' && c <= 'z') c = (char)(c - 32);
      if (c != e[i]) break;
    }
    if (!e[i] && dot + 1 + i == n) return 1;
  }
  return 0;
}

/* NOTEPAD.EXE (programa proprio: \SODOS ou a PATH). 0 = nao esta no disco. */
static int notepad_exe(char* out, int max) {
  if (desk_find("D:\\SODOS\\NOTEPAD.EXE", out, max)) return 1;
  return mod_find_exe("NOTEPAD", out, max) == 0;
}

/* Bloco de notas com o arquivo (file 0 = documento novo): o NOTEPAD.EXE,
 * uma janela por chamada como no Windows; sem ele, o do proprio WIN. */
static void wm_open_notepad_file(struct wm_win* wins, int* focus, int big, const char* file) {
  char exe[DRV_PATH];
  int ni;
  if (notepad_exe(exe, (int)sizeof(exe))) {
    wm_exec_arg(wins, focus, big, exe, file && file[0] ? file : 0);
    return;
  }
  wm_open_note_win(wins, focus, big);
  if (!file || !file[0]) return;
  note_load(file);
  ni = wm_find_kind(wins, WM_KIND_NOTE);
  if (ni >= 0) note_set_title(&wins[ni]);
}

/* Abre um item: do desktop ou um atalho de dentro de uma BOX. */
static void desk_abre(struct wm_win* wins, int* focus, int big,
                      const struct desk_item* it) {
  if (it->dir &&
      wm_open_folder(wins, focus, big, it->path)) {
    /* aberta no Explorer (visao de pasta) */
  } else if (it->dir) {
    char listing[512];
    int nw = wm_new_run_window(wins, big, it->name, 0);
    if (nw >= 0) {
      run_puts("Pasta ");
      run_puts(it->path);
      run_puts("\n");
      if (file_list(it->path, listing, (int)sizeof(listing)) > 0)
        run_puts(listing);
      else run_puts("(vazio)\n");
      run_out = 0;
      *focus = nw;
    }
  } else if (it->lnk) {
    char tgt[DESK_PATH];
    char exe[DESK_PATH];
    if (desk_lnk_target(it->path, tgt, (int)sizeof(tgt))) {
      /* atalho para uma pasta (a Lixeira: D:\USER\DEFAULT\Trash\): abre no
       * Explorer, como uma pasta do desktop */
      int tl = 0;
      char lst[8];
      while (tgt[tl]) tl++;
      if (tl > 3 && tgt[tl - 1] != '\\' && tl < (int)sizeof(tgt) - 1 && file_size(tgt) < 0) {
        tgt[tl++] = '\\';
        tgt[tl] = 0;
      }
      if (tl > 3 && tgt[tl - 1] == '\\' && file_list(tgt, lst, (int)sizeof(lst)) >= 0 &&
          wm_open_folder(wins, focus, big, tgt)) {
        desk_kbd = 0;
        return;
      }
      if (tl > 3 && tgt[tl - 1] == '\\') tgt[--tl] = 0;
      if (!desk_find(tgt, exe, (int)sizeof(exe)))
        wm_copy_str(exe, (int)sizeof(exe), tgt);
      wm_exec(wins, focus, big, exe);
    } else
      app_status_set("atalho vazio");
  } else if (linkext_fn && !app_is_prog(it->name) &&
             linkext_fn(it->path) == 0) {
    /* LINKEXT.DLL achou o programa da extensao (abre no proximo quadro) */
  } else if (it->image == 1)
    wm_open_image(wins, focus, big, it->path);
  else if (it->image == 2)
    wm_open_video(wins, focus, big, it->path);
  else if (app_is_prog(it->name)) {
    char exe[DESK_PATH];
    if (!desk_find(it->path, exe, (int)sizeof(exe)))
      wm_copy_str(exe, (int)sizeof(exe), it->path);
    wm_exec(wins, focus, big, exe);
  }
  else if (desk_is_text(it->name))
    wm_open_notepad_file(wins, focus, big, it->path);
  else {
    int nw = wm_new_run_window(wins, big, it->name, 0);
    if (nw >= 0) {
      run_puts(it->name);
      run_puts("\n");
      run_out = 0;
      *focus = nw;
    }
  }
  desk_kbd = 0;
}

/* Abre o icone i da pasta do desktop (clique, ou Abrir no botao direito). */
static void desk_activate(struct wm_win* wins, int* focus, int big, int i) {
  desk_abre(wins, focus, big, &desk_items[i]);
}

/* Menu de contexto do desktop. pop_kind 0 (fundo): Nova pasta, Novo arquivo,
 * Console, Configuracoes de tela, Design, Novo ambiente (BOX). pop_kind 1 (botao direito num
 * icone da pasta do desktop, pop_item): Abrir, Renomear. pop_kind 2 (atalho
 * de dentro de uma BOX): Abrir, Remover da BOX. */
#define POP_N 6
#define POP_ICON_N 2
static int pop_kind;
static int pop_item = -1;
static int pop_count(void) { return pop_kind ? POP_ICON_N : POP_N; }
static const char* pop_label(int i) {
  static const char* const fundo[POP_N] = {"Nova pasta", "Novo arquivo", "Console",
                                           "Configuracoes de tela", "Design",
                                           "Novo ambiente"};
  static const char* const icone[POP_ICON_N] = {"Abrir", "Renomear"};
  static const char* const atalho[POP_ICON_N] = {"Abrir", "Remover da BOX"};
  if (pop_kind == 2 && i >= 0 && i < POP_ICON_N) return atalho[i];
  if (i < 0 || i >= pop_count()) return "";
  return pop_kind ? icone[i] : fundo[i];
}
static void pop_geom(int ax, int ay, int scale, int scr_w, int scr_h, int bar_h,
                     int* x, int* y, int* rw, int* rh) {
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int item_h = ch + (scale > 1 ? 8 : 4);
  *rw = (pop_kind ? 16 : 22) * FONT_W * scale + 16;
  if (ui_th.icons) *rw += item_h * 6 / 10 + 10;   /* o icone do menu_row */
  *rh = item_h * pop_count() + 4;
  *x = ax;
  *y = ay;
  if (*x + *rw > scr_w - 2) *x = scr_w - 2 - *rw;
  if (*y + *rh > scr_h - bar_h - 2) *y = scr_h - bar_h - 2 - *rh;
  if (*x < 2) *x = 2;
  if (*y < 2) *y = 2;
}

static int ui_logo_x(int w, int lw);   /* definido junto da barra de tarefas */

/* Linhas do menu Iniciar. */
#define MENU_N 7
#define MENU_CFG 3    /* abre o submenu Configuracoes */
#define MENU_SAIR 6   /* abre o submenu do Sair */
static const char* const menu_labels[MENU_N] = {
  "Bloco de notas", "Gerenciador", "Explorer", "Configuracoes", "Navegador", "Command", "Sair"
};

struct start_menu {
  int x, y, w, h, item_h, n;
  int sub_x, sub_y, sub_w, sub_h;
  int mode_x, mode_y, mode_w, mode_h;
  int sair_x, sair_y, sair_w, sair_h;   /* submenu do Sair (menu_cfg == 2) */
};

/* Submenu do Sair: menu_cfg (e *c_cfg no desktop vivo) vale 1 para o de
 * Configuracoes e 2 para este. */
#define SAIR_N 3
static const char* const sair_labels[SAIR_N] = { "Fechar ambiente", "Reiniciar", "Desligar" };
int cmd_reboot(int argc, char** argv);     /* kernel/version.c */
int cmd_desligar(int argc, char** argv);

/* Reiniciar (1) ou Desligar (2) pelo menu S: registra nos logs e nao volta. */
static void sair_maquina(int item) {
  char* av[2];
  av[0] = item == 1 ? "reboot" : "desligar";
  av[1] = "(menu S do WIN)";
  serial_puts(item == 1 ? "[visual] Reiniciar (menu)\n" : "[visual] Desligar (menu)\n");
  if (item == 1) cmd_reboot(2, av);
  else cmd_desligar(2, av);
}

static void start_menu_geom(struct start_menu* m, int scr_w, int scr_h, int bar_h,
                            int menu_w, int menu_item_h, int scale) {
  m->n = MENU_N;
  if (ui_th.icons) menu_w += menu_item_h * 6 / 10 + 10;
  {
    int big = scr_h >= 400;
    int lw = (big ? 7 : 4) * FONT_W * scale + (big ? 16 : 8);
    m->x = ui_logo_x(scr_w, lw);
    if (m->x + menu_w > scr_w - 2) m->x = scr_w - menu_w - 2;
    if (m->x < 2) m->x = 2;
  }
  m->w = menu_w;
  m->item_h = menu_item_h;
  m->h = menu_item_h * m->n + 4;
  m->y = scr_h - bar_h - m->h;
  m->sub_w = 18 * FONT_W * scale + 16 + (ui_th.icons ? menu_item_h * 6 / 10 + 10 : 0);
  m->sub_h = menu_item_h * 7 + 4;
  m->sub_x = m->x + m->w - 4;
  m->sub_y = m->y + MENU_CFG * menu_item_h;
  if (m->sub_x + m->sub_w > scr_w - 2)
    m->sub_x = m->x - m->sub_w + 4;
  if (m->sub_y + m->sub_h > scr_h - bar_h)
    m->sub_y = scr_h - bar_h - m->sub_h;
  m->mode_w = (gfx_gop ? 21 : 10) * FONT_W * scale + 16;  /* GOP: "(reinicie)" */
  m->mode_h = DISP_N * menu_item_h + 4;
  m->mode_x = m->sub_x + m->sub_w - 4;
  m->mode_y = m->sub_y;
  if (m->mode_x + m->mode_w > scr_w - 2)
    m->mode_x = m->sub_x - m->mode_w + 4;
  if (m->mode_y + m->mode_h > scr_h - bar_h)
    m->mode_y = scr_h - bar_h - m->mode_h;
  if (m->mode_y < 2) m->mode_y = 2;
  m->sair_w = m->sub_w;
  m->sair_h = menu_item_h * SAIR_N + 4;
  m->sair_x = m->x + m->w - 4;
  m->sair_y = m->y + MENU_SAIR * menu_item_h;
  if (m->sair_x + m->sair_w > scr_w - 2)
    m->sair_x = m->x - m->sair_w + 4;
  if (m->sair_y + m->sair_h > scr_h - bar_h)
    m->sair_y = scr_h - bar_h - m->sair_h;
}

/* Linha do submenu do Sair sob (x,y), ou -1. */
static int sair_item(const struct start_menu* m, int x, int y) {
  int it;
  if (!wm_pt(x, y, m->sair_x, m->sair_y, m->sair_w, m->sair_h)) return -1;
  it = (y - m->sair_y - 2) / (m->item_h > 0 ? m->item_h : 1);
  if (it < 0) it = 0;
  if (it >= SAIR_N) it = SAIR_N - 1;
  return it;
}

static void menu_row(int x, int y, int w, int h, const char* label, int hot, int arrow,
                     uint32_t col_win, uint32_t col_title, uint32_t col_white,
                     uint32_t col_black, int scale) {
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int ty = y + (h - ch) / 2;
  (void)col_win;
  (void)col_black;
  (void)col_title;
  (void)col_white;
  const char* ic = th_menu_icon(label);
  struct icn_ent* ie = ic ? icn_get(ic) : 0;
  int tx = x + 12;
  if (hot) fill_round(x + 2, y, w - 4, h, ui_th.modern ? 8 : 6, gui_col(UI_HOT));
  if (ie) {
    int is = h * 6 / 10;
    icn_draw(ie, x + 12, y + (h - is) / 2, is);
    tx += is + 10;
  }
  draw_text_t(tx, ty, label, gui_col(hot ? UI_HOT_TEXT : UI_TEXT), scale);
  if (arrow)
    draw_text_t(x + w - FONT_W * scale - 14, ty, ">", gui_col(UI_DIM), scale);
}

static void menu_frame(int x, int y, int w, int h, uint32_t edge) {
  (void)edge;
  round_frame(x, y, w, h, UI_RADIUS, gui_col(UI_BORDER));
}

/* Desktop vivo enquanto um .EXE (o navegador) ocupa o processador. */
static struct wm_win* c_wins;
static int* c_focus;
static int* c_cfg;
static int* c_tela;
static int c_big, c_scale, c_bar_h, c_title_h, c_start_w, c_menu_w, c_item_h;
static int c_icon, c_icon2_y, c_icon3_y, c_icon4_y;
static uint32_t c_desk, c_win, c_title, c_bar, c_white, c_black, c_btn, c_inactive;

/* A janela de texto do .EXE fica escondida enquanto a janela grafica dele esta aberta. */
static int at_res_alive(void);
static int at_res_task = -1; /* WINTAB.EXE residente, esperando o proximo Alt+Tab */
static int wk_res_alive(void);
static int wk_res_task = -1; /* WINMENU.EXE residente, esperando a proxima tecla Win */
static int wk_res_pid = -1;
static int la_res_alive(void);
static int la_res_task = -1; /* LAUNCHER.EXE residente, esperando o botao SODOS */
static int la_res_pid = -1;
static volatile int la_seq;  /* +1 a cada abertura pedida pelo botao SODOS */
static uint32_t la_pedido_at;

static int run_hidden(struct wm_win* w) {
  int i;
  if (!w || !gtasks || !gwins || w->kind != WM_KIND_RUN) return 0;
  for (i = 0; i < task_n; i++) {
    if (!gtasks[i].used || gtasks[i].run != w) continue;
    if (i == at_res_task && at_res_alive()) return 1; /* WINTAB parado: sem janela */
    if (i == wk_res_task && wk_res_alive()) return 1; /* WINMENU idem */
    if (i == la_res_task && la_res_alive()) return 1; /* LAUNCHER residente idem */
    if (gtasks[i].gid >= 0 && gtasks[i].gid < GUI_MAX && gwins[gtasks[i].gid].open) return 1;
  }
  return 0;
}

static int bx_some(int i, int min);
static int stack_top_z(struct wm_win* wins) {
  int i, top = 0;
  if (wins) {
    for (i = 0; i < WM_MAX; i++)
      if (wins[i].used && !bx_some(i, wins[i].min) && !run_hidden(&wins[i]) && wins[i].z > top)
        top = wins[i].z;
  }
  if (gwins) for (i = 0; i < GUI_MAX; i++)
    if (gwins[i].open && !bx_some(WM_MAX + i, gwins[i].min) && gwins[i].z > top) top = gwins[i].z;
  return top;
}

