/* visual/config_api.c - API de configuracao de video, sessao grafica, janela-modelo.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---------------------------------------------------------------------------
 * API de configuracao de video (exportada como k_gui_quality, k_win_bg e
 * k_win_wallpaper). Usada pelo VIDEOCFG.EXE.
 * ------------------------------------------------------------------------- */
int gui_quality_get(void) { return gfx_quality; }

int gui_quality_set(int mode) {
  int old = gfx_quality;
  gfx_quality = mode ? 1 : 0;
  win_api_dirty = 1;
  return old;
}

int win_bg_set(uint32_t rgb) {
  if (desk_wall) {
    ufree(desk_wall);
    desk_wall = 0;
  }
  desk_rgb = rgb & 0xFFFFFFu;
  win_api_dirty = 1;
  return 0;
}

/* rgba: w*h*4 (R,G,B,A). Escala para a tela e guarda como fundo. */
int ui_menu_pos_set(int pos) {
  int old = ui_menu_pos;
  ui_menu_pos = pos ? 1 : 0;
  win_api_dirty = 1;
  return old;
}

int ui_glass_set(int on) {
  int old = ui_glass;
  ui_glass = on ? 1 : 0;
  win_api_dirty = 1;
  return old;
}

/* Pedido de abrir um programa no WIN (o laco executa no proximo quadro). */
int win_launch(const char* path) {
  int i = 0;
  if (!path || !path[0]) return -1;
  while (path[i] && i < (int)sizeof(launch_path) - 1) {
    launch_path[i] = path[i];
    i++;
  }
  launch_path[i] = 0;
  launch_arg[0] = 0;
  launch_drv_note();
  launch_pending = 1;
  return 0;
}

/* COMMAND [linha] (shell, API): o WIN abre um Command novo e roda a linha
 * nele, como se fosse digitada (no proximo quadro). 0 = pedido aceito; -1 o
 * WIN nao esta aberto; -2 ja ha outro pedido de abertura na fila. */
int win_command(const char* line) {
  if (!c_wins) return -1;
  return win_launch_arg("COMMAND.EXE", line ? line : "") == 0 ? 0 : -2;
}

/* LINKEXT.DLL: abrir exe com o arquivo (o laco do WIN executa no proximo quadro). */
int win_launch_arg(const char* exe, const char* arg) {
  int i;
  if (!exe || !exe[0] || !arg) return -1;
  if (launch_pending) return -1;
  for (i = 0; exe[i] && i < (int)sizeof(launch_path) - 1; i++) launch_path[i] = exe[i];
  launch_path[i] = 0;
  for (i = 0; arg[i] && i < (int)sizeof(launch_arg) - 1; i++) launch_arg[i] = arg[i];
  launch_arg[i] = 0;
  launch_drv_note();
  launch_pending = 1;
  return 0;
}

int win_is_doc(const char* name) {
  static const char* const prog[] = {"EXE", "BAT", "CMD", "COM", "BIN", "SOX", "ELF"};
  int i;
  if (!name || !name[0]) return 0;
  for (i = 0; i < (int)(sizeof(prog) / sizeof(prog[0])); i++)
    if (desk_ext_is(name, prog[i])) return 0;
  return 1;
}

/* Mesma ordem do duplo clique no desktop (desk_activate). */
int win_open_doc(const char* path) {
  if (!c_wins) return -1;
  if (!path || !path[0] || launch_pending) return -2;
  if (linkext_fn && linkext_fn(path) == 0) return 0;
  if (launch_pending) return -2;
  if (desk_is_image(path)) return win_launch_arg("@IMAGEM", path) == 0 ? 0 : -2;
  if (desk_is_video(path)) return win_launch_arg("@VIDEO", path) == 0 ? 0 : -2;
  if (desk_is_text(path)) return win_launch_arg("@NOTEPAD", path) == 0 ? 0 : -2;
  return win_launch_arg("@EXPLORER", path) == 0 ? 0 : -2;
}

int ui_ia_set(int on) {
  int old = ui_ia;
  ui_ia = on ? 1 : 0;
  if (ui_ia) ui_ia_launch = 1;
  win_api_dirty = 1;
  return old;
}

int ui_menu_pos_get(void) { return ui_menu_pos; }

int ui_theme_api(const char* set, struct ui_theme_info* out) {
  int rc = 0;
  if (set) rc = ui_theme_load(set);
  if (out) {
    int i;
    out->gen = ui_th.gen;
    out->modern = ui_th.modern;
    out->icons = ui_th.icons;
    for (i = 0; i < 15 && ui_th.name[i]; i++) out->name[i] = ui_th.name[i];
    out->name[i] = 0;
    {
      /* os programas usam dir para achar os .ICN: com iconesde=, a outra pasta */
      const char* d = ui_th.icon_dir[0] ? ui_th.icon_dir : ui_th.dir;
      for (i = 0; i < 39 && d[i]; i++) out->dir[i] = d[i];
      out->dir[i] = 0;
    }
    out->face = ui_th.w_face;
    out->bg = ui_th.w_bg;
    out->panel = ui_th.w_panel;
    out->text = ui_th.w_text;
    out->text_dim = ui_th.w_dim;
    out->text_dis = ui_th.w_dis;
    out->sel_bg = ui_th.w_sel;
    out->sel_text = ui_th.w_sel_text;
    out->field_bg = ui_th.w_field;
    out->border = ui_th.w_border;
    out->accent = ui_th.w_accent;
    out->radius = ui_th.w_radius;
    out->btn_h = ui_th.w_btn_h;
    out->row_h = ui_th.w_row_h;
  }
  return set ? rc : (int)ui_th.gen;
}
int ui_glass_get(void) { return ui_glass; }
int ui_ia_get(void) { return ui_ia; }

int win_wall_set(const uint8_t* rgba, int sw, int sh) {
  uint32_t* buf;
  int x, y;
  if (desk_wall) {
    ufree(desk_wall);
    desk_wall = 0;
  }
  if (!rgba || sw <= 0 || sh <= 0 || sw > 8192 || sh > 8192 || !gfx_bochs)
    return -1;
  buf = (uint32_t*)umalloc_owned((uint32_t)(gfx_w * gfx_h * 4u), 0);
  if (!buf) return -1;
  /* escala por passo fixo (16.16): sem divisao por pixel */
  for (y = 0; y < (int)gfx_h; y++) {
    uint32_t sy = (uint32_t)(((uint64_t)(uint32_t)y * (uint32_t)sh) / gfx_h);
    const uint8_t* row = rgba + (size_t)sy * (size_t)sw * 4;
    uint32_t acc = 0;
    uint32_t step = (uint32_t)(((uint64_t)(uint32_t)sw << 16) / gfx_w);
    uint32_t* out = buf + (size_t)y * (size_t)gfx_w;
    for (x = 0; x < (int)gfx_w; x++) {
      const uint8_t* p = row + (size_t)(acc >> 16) * 4u;
      out[x] = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
      acc += step;
    }
  }
  desk_wall = buf;
  desk_wall_w = gfx_w;
  desk_wall_h = gfx_h;
  win_api_dirty = 1;
  return 0;
}

/* Le D:\SODOS\VIDEO.CFG (mode=0|1, bg=RRGGBB, wall=1) e aplica.
 * O papel de parede vem de D:\SODOS\WALL.RAW: "SODW", u16 w, u16 h, RGB. */
static int cfg_hex(const char* s) {
  int v = 0, i;
  for (i = 0; i < 6; i++) {
    char c = s[i];
    int d;
    if (c >= '0' && c <= '9') d = c - '0';
    else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
    else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
    else break;
    v = v * 16 + d;
  }
  return v;
}

static void win_load_wall(void) {
  int sz;
  uint8_t* raw;
  unsigned w, h;
  uint8_t* rgba;
  unsigned k;
  sz = file_size("D:\\SODOS\\WALL.RAW");
  if (sz < 16 || sz > (24 << 20)) return;
  /* file_load escreve um NUL no fim e le no maximo max-1: reserva +1 */
  raw = (uint8_t*)umalloc_owned((uint32_t)sz + 1u, 0);
  if (!raw) return;
  if (file_load("D:\\SODOS\\WALL.RAW", (char*)raw, sz + 1) != sz) {
    ufree(raw);
    return;
  }
  if (!(raw[0] == 'S' && raw[1] == 'O' && raw[2] == 'D' && raw[3] == 'W')) {
    ufree(raw);
    return;
  }
  w = (unsigned)raw[4] | ((unsigned)raw[5] << 8);
  h = (unsigned)raw[6] | ((unsigned)raw[7] << 8);
  if (!w || !h || w > 4096 || h > 4096 ||
      8u + w * h * 3u > (unsigned)sz) {
    ufree(raw);
    return;
  }
  rgba = (uint8_t*)umalloc_owned(w * h * 4u, 0);
  if (rgba) {
    for (k = 0; k < w * h; k++) {
      rgba[k * 4] = raw[8 + k * 3];
      rgba[k * 4 + 1] = raw[9 + k * 3];
      rgba[k * 4 + 2] = raw[10 + k * 3];
      rgba[k * 4 + 3] = 255;
    }
    win_wall_set(rgba, (int)w, (int)h);
    ufree(rgba);
  }
  ufree(raw);
}

static void win_load_cfg(void) {
  static char cfg[1024]; /* wall= com nome longo (ate 255) */
  int n, i, mode = 0, wall = 0;
  uint32_t bg = 0;
  gpu_cfg_line(0, 0);
  n = file_load("D:\\SODOS\\VIDEO.CFG", cfg, (int)sizeof(cfg) - 1);
  if (n <= 0) return;
  cfg[n] = 0;
  i = 0;
  while (i < n) {
    int j = i, k;
    while (j < n && cfg[j] != '\n' && cfg[j] != '\r') j++;
    k = i;
    if (k + 5 <= j && cfg[k] == 'm' && cfg[k + 1] == 'o' && cfg[k + 2] == 'd' &&
        cfg[k + 3] == 'e' && cfg[k + 4] == '=') {
      mode = cfg[k + 5] == '1' ? 1 : 0;
    } else if (k + 3 <= j && cfg[k] == 'b' && cfg[k + 1] == 'g' &&
               cfg[k + 2] == '=') {
      bg = (uint32_t)cfg_hex(cfg + k + 3);
    } else if (k + 5 <= j && cfg[k] == 'w' && cfg[k + 1] == 'a' &&
               cfg[k + 2] == 'l' && cfg[k + 3] == 'l' && cfg[k + 4] == '=') {
      wall = (cfg[k + 5] != 0 && cfg[k + 5] != '\r' && cfg[k + 5] != '\n');
    } else if (k + 8 <= j && cfg[k] == 'm' && cfg[k + 1] == 'e' && cfg[k + 2] == 'n' &&
               cfg[k + 3] == 'u' && cfg[k + 4] == 'p' && cfg[k + 5] == 'o' &&
               cfg[k + 6] == 's' && cfg[k + 7] == '=') {
      ui_menu_pos = (cfg[k + 8] == '1' || cfg[k + 8] == '2') ? 1 : 0;
    } else if (k + 6 <= j && cfg[k] == 'g' && cfg[k + 1] == 'l' && cfg[k + 2] == 'a' &&
               cfg[k + 3] == 's' && cfg[k + 4] == 's' && cfg[k + 5] == '=') {
      ui_glass = cfg[k + 6] == '1';
    } else if (k + 3 <= j && cfg[k] == 'i' && cfg[k + 1] == 'a' && cfg[k + 2] == '=') {
      ui_ia = cfg[k + 3] == '1';
      if (ui_ia) ui_ia_launch = 1;
    } else if (k + 4 <= j && cfg[k] == 'g' && cfg[k + 1] == 'p' && cfg[k + 2] == 'u') {
      gpu_cfg_line(cfg + k, j - k);
    }
    while (j < n && (cfg[j] == '\n' || cfg[j] == '\r')) j++;
    i = j;
  }
  gfx_quality = mode ? 1 : 0;
  desk_rgb = bg;
  if (wall) win_load_wall();
  ui_theme_boot();
  serial_puts("[visual] cfg mode=");
  serial_u16((uint16_t)(mode + 1));
  serial_puts(" bg=");
  serial_hex32(bg);
  serial_puts("\n");
}

static void gfx_session_run(int session) {
  static int shift_on;
  static int kbd_e0;
  int pkt_idx;
  uint8_t packet[3];
  int32_t mx;
  int32_t my;
  int tx;
  int ty;
  uint32_t text_area_y0;
  uint32_t text_x0;
  uint32_t text_y0;
  uint32_t text_x1;
  uint32_t text_y1;
  uint32_t col_bg;
  uint32_t col_fg;
  uint32_t col_accent;
  uint32_t col_frame;
  uint32_t col_cursor;
  int vt_to = -1;   /* tela pedida com Ctrl+Fn durante o modo grafico */

  serial_puts("[visual] enter\n");
  (void)serial_log_save();   /* PC sem serial: D:\LOG\SERIAL.LOG ate aqui */
  if (!vga_bios_font_ok)
    vga_capture_bios_font();
  shift_on = 0;
  kbd_e0 = 0;
  pkt_idx = 0;
  cursor_saved = 0;
gfx_restart:
  gfx_bochs = 0;
  gfx_gop = 0;

  if (!gop_try_mode() && !bochs_try_mode()) {
    vga_mode13h();
    gfx_w = FB13_W;
    gfx_h = FB13_H;
    gfx_pitch_bytes = FB13_W;
    set_palette_color(0, 0, 0, 0);
    set_palette_color(1, 0, 0, 42);
    set_palette_color(2, 0, 42, 0);
    set_palette_color(14, 63, 63, 0);
    set_palette_color(15, 63, 63, 63);
    col_bg = 1u;
    col_fg = 15u;
    col_accent = 14u;
    col_frame = 15u;
    col_cursor = 14u;
    text_area_y0 = 128;
    text_x0 = 16;
    text_y0 = 132;
    text_x1 = (uint32_t)gfx_w - 16u;
    text_y1 = (uint32_t)gfx_h - 10u;
  } else {
    col_bg = PIXA(0, 0, 170);
    col_fg = PIXA(255, 255, 255);
    col_accent = PIXA(255, 255, 0);
    col_frame = PIXA(255, 255, 255);
    col_cursor = PIXA(255, 255, 0);
    text_area_y0 = (gfx_h * 2u) / 3u;
    text_x0 = 40;
    text_y0 = text_area_y0 + 24;
    text_x1 = gfx_w - 40;
    text_y1 = gfx_h - 24;
  }

  gfx_buf_init();
  gfx_live = 1;
  gfx_session_on = 1;
  if (session == GFX_SESSION_WIN) {
    win_load_cfg();
    gfx_gpu_try();
  }
  fbcon_suspend(1);
  font_cell_w = FONT_W;
  font_cell_h = vga_bios_font_ok ? FONT_H : 8;

  if (session == GFX_SESSION_WIN) {
    serial_puts("[visual] win desktop\n");
  } else {
    serial_puts("[visual] gfx_clear...\n");
    gfx_clear(col_bg);
    serial_puts("[visual] gfx_clear fim\n");
    {
      int m = (int)(gfx_w > 40 ? 20 : 10);
      fill_rect(m, m, (int)gfx_w - 2 * m, 6, col_frame);
      fill_rect(m, (int)gfx_h - 14, (int)gfx_w - 2 * m, 6, col_frame);
      fill_rect(m, m, 6, (int)gfx_h - 2 * m, col_frame);
      fill_rect((int)gfx_w - 14, m, 6, (int)gfx_h - 2 * m, col_frame);
    }

    {
      int title_x = (int)(gfx_w / 2u) - 16;
      int sub_x = (int)(gfx_w / 2u) - 144;
      if (title_x < 8) title_x = 8;
      if (sub_x < 8) sub_x = 8;
      draw_string_font(title_x, 60, "SO", col_fg, col_bg);
      draw_string_font(sub_x, 100, "Modo grafico", col_accent, col_bg);
      draw_string_font(24, 140, "ESC = sair | digite na area azul", col_fg, col_bg);
    }

    fill_rect((int)text_x0 - 4, (int)text_area_y0, (int)(text_x1 - text_x0 + 8),
              (int)(gfx_h - 8 - text_area_y0), col_bg);
  }

  {
    int ps2_ok;
    ps2in_raw(1);      /* o ACK do F4 e nosso, nao da IRQ12 */
    ps2_ok = ps2_mouse_init();
    ps2_enable_keyboard_port();
    ps2in_raw(0);
    if (tablet_hw_init() != 0) (void)xhci_mouse_init(ps2_ok);
    if (!ps2_ok) (void)i2chid_init();   /* touchpad I2C (notebook sem PS/2) */
  }
  ps2in_flush();       /* sobras de antes do WIN (eco do mouse, teclas velhas) */
  delay_loop();

  serial_puts("[visual] entrada no loop (ESC sai)\n");

  /* IRQ0 (timer), IRQ1 (teclado) e IRQ12 (mouse) ligadas: teclado e mouse
   * chegam pela fila de kernel/ps2in.c. */

  if (session == GFX_SESSION_WIN) {
    if (win_wm_run()) {
      bochs_disable_if_needed();
      serial_puts("[visual] troca de tela\n");
      (void)serial_log_save();
      goto gfx_restart;
    }
    goto gfx_session_leave;
  }

  sys_mouse_init();
  mx = sys_mx;
  my = sys_my;
  tx = (int)text_x0;
  ty = (int)text_y0;
  cursor_draw((int)mx, (int)my, col_cursor);

  /* PS/2: teclado (porto 1) vs rato (porto 2). Status bit 5 = auxiliar.
   * Pacote de rato: 3 bytes; o 1º tem sempre bit 3 (0x08). A meio do pacote
   * so aceitamos bytes como rato. Caso contrario e teclado (ou byte aux sem
   * cabecalho valido = tratar como tecla, nunca descartar em loop apertado). */
  for (;;) {
    uint8_t data = 0;
    uint8_t scb = 0;
    int from_abs = 0;
    int kind = input_poll(packet, &pkt_idx, &scb, &from_abs);
    if (kind < 0) {
      __asm__ volatile ("pause");
      continue;
    }
    if (kind == 1) {
      (void)mouse_wheel();
      if (from_abs) {
        mx = sys_mx;
        my = sys_my;
      } else {
        sys_mouse_place(mx + (int8_t)packet[1], my - (int8_t)packet[2]);
        mx = sys_mx;
        my = sys_my;
      }
      cursor_draw((int)mx, (int)my, col_cursor);
      continue;
    }
    data = scb;

    {
      uint8_t sc = data;
      int kp = 0;

      /* Ctrl+F1..F12 tambem troca de tela com o "visual" aberto: sai do modo
       * grafico e so entao seleciona a tela pedida. */
      if (!(sc & 0x80) && kbd_ctrl_down() && vt_hotkey(sc) >= 0) {
        vt_to = vt_hotkey(sc);
        break;
      }
      if (kbd_e0) {
        kbd_e0 = 0;
        if (!(sc & 0x80)) kp = keymap_ext_char(sc);
        if (!kp) continue;
      }
      if (sc == 0xE0) {
        kbd_e0 = 1;
        continue;
      }
      if (sc == SCANCODE_LSHIFT || sc == SCANCODE_RSHIFT) {
        shift_on = 1;
        continue;
      }
      if (sc == (SCANCODE_LSHIFT | 0x80) || sc == (SCANCODE_RSHIFT | 0x80)) {
        shift_on = 0;
        continue;
      }
      if (sc & 0x80)
        continue;

      if (sc >= 128)
        continue;

      if (sc == SCANCODE_ESC) {
        serial_puts("[visual] ESC\n");
        break;
      }

      {
        char c = kp ? (char)kp : (char)keymap_char(sc);
        if (c == 27) {
          serial_puts("[visual] ESC (map)\n");
          break;
        }
        if (c == 0)
          continue;

        if (c == '\b') {
          if (tx > (int)text_x0) {
            cursor_restore();
            tx -= font_cell_w;
            fill_rect(tx, ty, font_cell_w, font_cell_h, col_bg);
          }
          cursor_redraw_at((int)mx, (int)my, col_cursor);
          continue;
        }
        if (c == '\n' || c == '\r') {
          tx = (int)text_x0;
          ty += font_cell_h;
          if (ty + font_cell_h > (int)text_y1) {
            cursor_restore();
            fill_rect((int)text_x0 - 4, (int)text_area_y0, (int)(text_x1 - text_x0 + 8),
                      (int)(gfx_h - 8 - text_area_y0), col_bg);
            tx = (int)text_x0;
            ty = (int)text_y0;
          }
          cursor_redraw_at((int)mx, (int)my, col_cursor);
          continue;
        }
        if (c == '\t') {
          {
            int col = (tx - (int)text_x0) / font_cell_w;
            int next_col = ((col / 4) + 1) * 4;
            tx = (int)text_x0 + next_col * font_cell_w;
          }
          if (tx > (int)text_x1 - font_cell_w) {
            tx = (int)text_x0;
            ty += font_cell_h;
            if (ty + font_cell_h > (int)text_y1) {
              cursor_restore();
              fill_rect((int)text_x0 - 4, (int)text_area_y0, (int)(text_x1 - text_x0 + 8),
                        (int)(gfx_h - 8 - text_area_y0), col_bg);
              tx = (int)text_x0;
              ty = (int)text_y0;
            }
          }
          cursor_redraw_at((int)mx, (int)my, col_cursor);
          continue;
        }

        if (tx + font_cell_w > (int)text_x1) {
          tx = (int)text_x0;
          ty += font_cell_h;
          if (ty + font_cell_h > (int)text_y1) {
            cursor_restore();
            fill_rect((int)text_x0 - 4, (int)text_area_y0, (int)(text_x1 - text_x0 + 8),
                      (int)(gfx_h - 8 - text_area_y0), col_bg);
            tx = (int)text_x0;
            ty = (int)text_y0;
          }
        }
        cursor_restore();
        draw_char_font(tx, ty, c, col_fg, col_bg);
        tx += font_cell_w;
        cursor_redraw_at((int)mx, (int)my, col_cursor);
      }
    }
  }

gfx_session_leave:
  gfx_live = 0;
  gfx_session_on = 0;
  gpu_close();
  gfx_tela_uma();
  gfx_offscreen = 0;   /* com driver ele ficava 1 entre os quadros */

  cursor_restore();
  gfx_mode_sel = -1;
  serial_puts("[visual] modo texto 80x25 + DAC\n");
  bochs_disable_if_needed();
  if (vga_legacy()) {
    vga_mode_text();
    vga_dac_restore_std16();
  } else {
    fbcon_suspend(0);
  }
  clear_screen();
  if (vt_to >= 0 && session != GFX_SESSION_WIN) {
    int to = vt_to;
    vt_to = -1;
    vt_select(to);
  }
  serial_puts("[visual] fim\n");
}

void visual_run(void) {
  gfx_session_run(GFX_SESSION_VISUAL);
}

void win_run(void) {
  gfx_session_run(GFX_SESSION_WIN);
}

static void vram_name(char* d, const char* s) {
  int i;
  for (i = 0; i < 23 && s[i]; i++) d[i] = s[i];
  for (; i < 24; i++) d[i] = 0;
}

/* Para o TOP: a placa, a memoria de video e o que o modo grafico ocupa.
 * Le so o estado que ja existe; nao reprograma nada. */
int win_vram_info(struct k_vram* v) {
  uint32_t vram = 0, frame, n = 0, kb = 0;
  int i;
  if (!v) return -1;
  for (i = 0; i < (int)sizeof(*v); i++) ((uint8_t*)v)[i] = 0;
  v->lfb = pci_find_display(&v->pci_id);
  /* a placa pode estar atras de uma ponte (notebook: barramento 4) */
  if (!v->pci_id) v->pci_id = gpu_find_display();
  if (gfx_gop || (!gfx_session_on && !vga_legacy())) {
    const struct BootInfo* bi = bootinfo_get();
    vram_name(v->dev, "GOP (UEFI)");
    if (bi && bi->fb_addr) {
      v->lfb = (uint32_t)bi->fb_addr;
      /* o GOP so conta o quadro visivel; o resto da placa nao aparece */
      v->vram_kb = (uint32_t)(((uint64_t)bi->fb_pitch * bi->fb_height + 1023u) >> 10);
    }
  } else if (bochs_present()) {
    vram_name(v->dev, "Bochs VBE");
    if (bochs_vram_bytes(&vram)) v->vram_kb = vram >> 10;
  } else {
    vram_name(v->dev, "VGA");
    v->vram_kb = 256;
  }
  if (gpu_name()) {
    vram_name(v->drv, gpu_name());
    v->gpu_kb = gpu_mem_kb();
  }
  if (!gfx_session_on) {
    v->state = 0;
    /* tela de texto 80x25 (4 KB) + fonte no plano 2 (8 KB); no GOP o fbcon
     * desenha o texto no proprio framebuffer */
    if (vga_legacy()) {
      v->w = 80;
      v->h = 25;
      v->bpp = 4;
      v->pitch = 160;
      v->text_kb = 12;
    } else {
      v->front_kb = v->vram_kb;
    }
    return 0;
  }
  v->state = gfx_live ? 1 : 2;
  v->w = gfx_w;
  v->h = gfx_h;
  v->bpp = gfx_bochs ? 32 : 8;
  v->pitch = gfx_bochs ? gfx_pitch_bytes : FB13_W;
  frame = gfx_bochs ? gfx_pitch_bytes * gfx_h : FB13_W * FB13_H;
  v->front_kb = (frame + 1023u) >> 10;
  if (gfx_dbuf) v->page2_kb = v->front_kb;
  if (gfx_back) {
    v->back_addr = (uint32_t)(uintptr_t)gfx_back;
    v->back_kb = (gfx_w * gfx_h * (gfx_bochs ? 4u : 1u) + 1023u) >> 10;
  }
  if (desk_wall) v->wall_kb = (gfx_w * gfx_h * 4u + 1023u) >> 10;
  if (gwins) {
    for (i = 0; i < GUI_MAX; i++) {
      if (!gwins[i].open || !gwins[i].pix) continue;
      n++;
      kb += ((uint32_t)gwins[i].cw * (uint32_t)gwins[i].ch * 4u + 1023u) >> 10;
    }
  }
  v->win_n = n;
  v->win_kb = kb;
  return 0;
}

/* ---- janela-modelo com tamanho e estilo (dialogos do WINE) ----
 * k_gui_win_open_ex: abre uma janela a mais com a area do programa em cw x ch
 * (<= 0: o tamanho padrao), no meio da janela principal do programa (ou da
 * tela), e com o estilo pedido (GUI_EST_*: sem maximizar, sem minimizar, sem
 * mudar o tamanho), como os WS_* de um dialogo do Windows. Devolve o numero
 * da janela ou -1. */
int gui_win_open_ex(const char* title, int cw, int ch, int estilo) {
  int g = gui_win_open(title), g0, save, x0, tw, avail, scale, bar;
  if (g < 0 || !gwins) return g;
  save = gui_ix;
  gui_ix = g;
  gui.estilo = estilo & (GUI_EST_SEM_MAX | GUI_EST_SEM_MIN | GUI_EST_SEM_RESIZE);
  if (GOWN(g)) gui.estilo |= GUI_EST_MODELO; /* janela a mais: tem dona */
  if (cw > 0 && ch > 0) {
    uint32_t* pix;
    scale = gui.scale > 0 ? gui.scale : 1;
    bar = glyph_rows() * scale + (gfx_h >= 400u ? 8 : 2);
    avail = (int)gfx_h - bar;
    g0 = task_cur >= 0 ? gtasks[task_cur].gid : -1;
    if (g0 >= 0 && g0 < GUI_MAX && gwins[g0].open && !gwins[g0].min)
      gfx_tela_de(gwins[g0].ox + gwins[g0].cw / 2, &x0, &tw);
    else
      gfx_tela_de(gui.ox, &x0, &tw);
    if (cw < 64) cw = 64;
    if (ch < 32) ch = 32;
    if (cw > tw) cw = tw;
    if (ch > avail - gui.title_h) ch = avail - gui.title_h;
    pix = (uint32_t*)umalloc_owned((uint32_t)cw * (uint32_t)ch * 4u, 0);
    if (pix) {
      fill32(pix, 0xFFFFFFu, (uint32_t)cw * (uint32_t)ch);
      if (gui.pix) ufree(gui.pix);
      gui.pix = pix;
      gui.cw = cw;
      gui.ch = ch;
      if (g0 >= 0 && g0 < GUI_MAX && gwins[g0].open && !gwins[g0].min) {
        gui.ox = gwins[g0].ox + (gwins[g0].cw - cw) / 2;
        gui.oy = gwins[g0].oy + (gwins[g0].title_h + gwins[g0].ch - gui.title_h - ch) / 2;
      } else {
        gui.ox = x0 + (tw - cw) / 2;
        gui.oy = (avail - gui.title_h - ch) / 2;
      }
      if (gui.ox + cw > x0 + tw) gui.ox = x0 + tw - cw;
      if (gui.ox < x0) gui.ox = x0;
      if (gui.oy + gui.title_h + ch > avail) gui.oy = avail - gui.title_h - ch;
      if (gui.oy < 0) gui.oy = 0;
    }
  }
  gui_ix = save;
  win_api_dirty = 1;
  return g;
}

/* k_gui_win_estilo: troca o estilo de uma janela do programa (a principal
 * tambem). Devolve 0, ou -1 se a janela nao e de quem chama. */
int gui_win_estilo(int g, int estilo) {
  int s = gui_win_enter(g);
  if (s == -2) return -1;
  gui.estilo = (gui.estilo & GUI_EST_MODELO) | (estilo & (GUI_EST_SEM_MAX | GUI_EST_SEM_MIN | GUI_EST_SEM_RESIZE));
  gui_win_leave(s);
  win_api_dirty = 1;
  return 0;
}

/* Janela-modelo por cima da principal do programa, como as janelas com dona
 * do Windows. O clique na barra, o Alt+Tab e o clique na principal so sobem a
 * principal: o login do IBOConsole (modal) ficava escondido atras dela e o
 * programa parecia travado (05/12/2026). Roda a cada volta do laco do WIN;
 * sobe na ordem de z de agora, para dialogo de dialogo ficar por cima. O foco
 * da principal passa para o dialogo (num modal a principal nao aceita nada). */
static void gui_modelo_acima(void) {
  int g, t, g0, best;
  if (!gwins || !gtasks || !gui_owner) return;
  for (;;) {
    best = -1;
    for (g = 0; g < GUI_MAX; g++) {
      if (!gwins[g].open || gwins[g].min || !(gwins[g].estilo & GUI_EST_MODELO)) continue;
      t = gui_owner[g] - 1;
      if (t < 0 || t >= TASK_MAX || !gtasks[t].used) continue;
      g0 = gtasks[t].gid;
      if (g0 < 0 || g0 >= GUI_MAX || g0 == g || !gwins[g0].open) continue;
      if (gwins[g0].z < gwins[g].z) continue;
      if (best < 0 || gwins[g].z < gwins[best].z) best = g;
    }
    if (best < 0) return;
    t = gui_owner[best] - 1;
    g0 = gtasks[t].gid;
    gwins[best].z = ++zseq;
    if (gui_focus == g0) gui_focus = best;
    win_api_dirty = 1;
  }
}

