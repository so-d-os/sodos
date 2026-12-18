/* visual/notepad.c - desktop antigo, NOTEPAD interno e app_* (lista de arquivos).
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
#define GFX_SESSION_VISUAL 0
#define GFX_SESSION_WIN    1

/* Desktop tipo Windows 3.1/95 (escala para 320x200 ou 1024x768). */
static void draw_win_desktop(uint32_t col_desk, uint32_t col_win, uint32_t col_title,
                             uint32_t col_bar, uint32_t col_white, uint32_t col_black,
                             uint32_t col_btn, uint32_t *text_area_y0, uint32_t *text_x0,
                             uint32_t *text_y0, uint32_t *text_x1, uint32_t *text_y1) {
  int w = (int)gfx_w;
  int h = (int)gfx_h;
  int big = (h >= 400);
  int scale = big ? 2 : 1;
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int bar_h = ch + (big ? 8 : 2);
  int icon = big ? 32 : 14;
  int win_x = big ? 80 : 36;
  int win_y = big ? 56 : 8;
  int win_w = big ? 640 : 232;
  int win_h = big ? 420 : 140;
  int title_h = ch + (big ? 4 : 2);
  int icon2_y = 12 + icon + (big ? 36 : 18);
  int title_ty = win_y + (title_h - ch) / 2;
  int bar_ty = h - bar_h + (bar_h - ch) / 2;

  if (win_x + win_w > w - 8) win_w = w - win_x - 8;
  if (win_y + win_h > h - bar_h - 4) win_h = h - bar_h - win_y - 4;

  gfx_desk_clear();

  fill_rect(12, 12, icon, icon, col_win);
  draw_string_scaled(12, 12 + icon + 2, "DOS", col_white, col_desk, scale);
  fill_rect(12, icon2_y, icon, icon, col_title);
  draw_string_scaled(12, icon2_y + icon + 2, "ARQ", col_white, col_desk, scale);

  fill_rect(win_x, win_y, win_w, win_h, col_win);
  fill_rect(win_x, win_y, win_w, title_h, col_title);
  draw_string_scaled(win_x + 4, title_ty, "Gerenciador", col_white, col_title, scale);
  fill_rect(win_x + win_w - (title_h - 2), win_y + 2, title_h - 4, title_h - 4, col_btn);
  draw_string_scaled(win_x + win_w - (title_h - 2) + 2, title_ty, "x", col_black, col_btn, scale);
  draw_string_scaled(win_x + 8, win_y + title_h + 6, sodos_version(), col_black, col_win, scale);

  fill_rect(0, h - bar_h, w, bar_h, col_bar);
  fill_rect(2, h - bar_h + 2, big ? 96 : 48, bar_h - 4, col_btn);
  draw_string_scaled(6, bar_ty, "Start", col_black, col_btn, scale);
  draw_string_scaled(big ? w - 8 * 8 * scale : w - 64, bar_ty, "ESC=DOS", col_white, col_bar, scale);

  *text_area_y0 = (uint32_t)(win_y + title_h + (big ? 8 : 4));
  *text_x0 = (uint32_t)(win_x + 8);
  *text_y0 = *text_area_y0;
  *text_x1 = (uint32_t)(win_x + win_w - 8);
  *text_y1 = (uint32_t)(win_y + win_h - 8);
}

/* Janelas do WIN (Command, Gerenciador, pastas, RUN). Eram 24: com programas
 * abertos pelo command (cada um ocupa um Command) acabavam (02/12/2026). */
#define WM_MAX 64
#define WM_MAX_TXT "64"
#define WM_KIND_MGR  0
#define WM_KIND_NOTE 1
#define WM_KIND_APP  2
#define WM_KIND_RUN  3
#define WM_KIND_DISP 4
#define WM_KIND_CMD  5
#define WM_KIND_FONT 6
#define SCANCODE_F2  0x3C

struct app_state;

struct wm_win {
  int used;
  int kind;
  int z;
  int x, y, w, h;
  char title[24];
  struct app_state* st;
  int auto_close;   /* RUN terminou com 0: o laco do WIN fecha a janela */
  int min;          /* minimizada: fora da tela e do clique, so o botao na barra
                       (1 = pelo botao "_", 2 = pelo "mostrar desktop") */
};

/* z maior fica na frente. gui_focus >= 0 quando a janela da frente e um .EXE. */
static int zseq;
static int gui_focus = -1;
static int gui_stole;
static int win_api_dirty;
static int run_close_pending;   /* alguma janela RUN marcada com auto_close */

static void wm_raise(struct wm_win* w) {
  w->z = ++zseq;
  w->min = 0;   /* trazer para a frente tambem restaura */
  gui_focus = -1;
  gui_stole = 0;
}

static char note_path[48];
static char note_buf[1024];
static int note_len;
static int note_scroll;
static int note_dirty;
static int note_missing;
static int note_caret;    /* cursor do texto: indice em note_buf */
static int note_anc = -1; /* inicio da marcacao; -1 = nada marcado */
static int note_file_menu;
static int note_dlg; /* 0=none 1=open 2=saveas */
static char note_dlg_name[40];
static int note_dlg_len;
static int note_dlg_caret;
static int note_dlg_sel;
static char note_dlg_drive;
static char note_list[12][48];
static int note_list_n;
static int note_list_off;
static int note_list_vis;

#define NOTE_DLG_OPEN   1
#define NOTE_DLG_SAVEAS 2

static int wm_pt(int px, int py, int x, int y, int w, int h) {
  return px >= x && py >= y && px < x + w && py < y + h;
}

static void wm_copy_str(char* dst, int max, const char* src) {
  int i = 0;
  while (src[i] && i < max - 1) {
    dst[i] = src[i];
    i++;
  }
  dst[i] = '\0';
}

static void note_load(const char* path) {
  int n;
  char L;
  wm_copy_str(note_path, (int)sizeof(note_path), path);
  L = path_letter(note_path);
  if (!drives_is_mounted(L) && (L == 'D' || L == 'd'))
    drives_mount_ram('D');
  n = file_load(note_path, note_buf, (int)sizeof(note_buf));
  if (n < 0) {
    const char* msg = "Arquivo nao encontrado";
    int i = 0;
    while (msg[i] && i < (int)sizeof(note_buf) - 1) {
      note_buf[i] = msg[i];
      i++;
    }
    note_buf[i] = '\0';
    note_len = i;
    note_missing = 1;
  } else {
    note_len = n;
    note_buf[note_len] = '\0';
    note_missing = 0;
  }
  note_dirty = 0;
  note_scroll = 0;
  note_caret = note_len;
  note_anc = -1;
}

static void note_save(void) {
  char L;
  if (note_missing && !note_dirty) return;
  note_missing = 0;
  note_buf[note_len] = '\0';
  L = path_letter(note_path);
  if (!drives_is_mounted(L) && (L == 'D' || L == 'd'))
    drives_mount_ram('D');
  if (file_save(note_path, note_buf, note_len) == 0)
    note_dirty = 0;
}

static void note_set_title(struct wm_win* w) {
  const char* s = note_path;
  const char* leaf = s;
  int i;
  if (!w) return;
  for (i = 0; s[i]; i++) {
    if (s[i] == '\\' || s[i] == '/' || s[i] == ':') leaf = s + i + 1;
  }
  if (leaf[0])
    wm_copy_str(w->title, (int)sizeof(w->title), leaf);
  else
    wm_copy_str(w->title, (int)sizeof(w->title), "Bloco de notas");
}

static void note_dlg_set_name(const char* s) {
  wm_copy_str(note_dlg_name, (int)sizeof(note_dlg_name), s ? s : "");
  note_dlg_len = 0;
  while (note_dlg_name[note_dlg_len]) note_dlg_len++;
  note_dlg_caret = note_dlg_len;
  note_dlg_sel = note_dlg_len > 0;
}

static void note_dlg_make_path(char* out, int max) {
  int i = 0;
  int j = 0;
  int has_colon = 0;
  int has_dot = 0;
  if (!out || max < 8) return;
  while (note_dlg_name[j]) {
    if (note_dlg_name[j] == ':') has_colon = 1;
    if (note_dlg_name[j] == '.') has_dot = 1;
    j++;
  }
  if (has_colon) {
    wm_copy_str(out, max, note_dlg_name);
    return;
  }
  out[i++] = note_dlg_drive ? note_dlg_drive : 'C';
  out[i++] = ':';
  out[i++] = '\\';
  j = 0;
  while (note_dlg_name[j] && i < max - 5) {
    char c = note_dlg_name[j++];
    if (c == '/') c = '\\';
    if (c == '\\' && i > 3 && out[i - 1] == '\\') continue;
    out[i++] = c;
  }
  if (!has_dot && i < max - 4) {
    out[i++] = '.';
    out[i++] = 't';
    out[i++] = 'x';
    out[i++] = 't';
  }
  out[i] = '\0';
}

static void note_dlg_insert(char c) {
  int i;
  if (note_dlg_sel) {
    note_dlg_name[0] = '\0';
    note_dlg_len = 0;
    note_dlg_caret = 0;
    note_dlg_sel = 0;
  }
  if (note_dlg_len >= (int)sizeof(note_dlg_name) - 1) return;
  for (i = note_dlg_len; i > note_dlg_caret; i--)
    note_dlg_name[i] = note_dlg_name[i - 1];
  note_dlg_name[note_dlg_caret++] = c;
  note_dlg_len++;
  note_dlg_name[note_dlg_len] = '\0';
}

static void note_dlg_backspace(void) {
  int i;
  if (note_dlg_sel) {
    note_dlg_name[0] = '\0';
    note_dlg_len = 0;
    note_dlg_caret = 0;
    note_dlg_sel = 0;
    return;
  }
  if (note_dlg_caret <= 0) return;
  for (i = note_dlg_caret - 1; i < note_dlg_len; i++)
    note_dlg_name[i] = note_dlg_name[i + 1];
  note_dlg_caret--;
  note_dlg_len--;
  note_dlg_name[note_dlg_len] = '\0';
}

static void note_open_dlg(int kind) {
  char L;
  note_dlg = kind;
  note_file_menu = 0;
  note_list_off = 0;
  L = path_letter(note_path);
  note_dlg_drive = L ? L : 'C';
  if (kind == NOTE_DLG_SAVEAS && note_path[0] == '\0')
    note_dlg_set_name("nota.txt");
  else if (note_path[0])
    note_dlg_set_name(note_path);
  else
    note_dlg_set_name("readme.txt");
  note_list_n = drives_enum_paths(note_list, 12);
}

/* Nome sem pasta: se nao esta na raiz, abre o mesmo nome na area de trabalho. */
static void note_try_desktop(char* path, int max) {
  char alt[48];
  const char* leaf;
  const char* pre = "D:\\user\\default\\desktop\\";
  int i;
  int j;
  int slashes;
  if (!path || max < 8 || file_size(path) >= 0) return;
  if (path[0] != 'D' && path[0] != 'd') return;
  slashes = 0;
  leaf = path;
  for (i = 0; path[i]; i++) {
    if (path[i] == '\\' || path[i] == '/') {
      slashes++;
      leaf = path + i + 1;
    }
  }
  if (slashes > 1 || !leaf[0]) return;
  i = 0;
  for (j = 0; pre[j] && i < 46; j++) alt[i++] = pre[j];
  for (j = 0; leaf[j] && i < 46; j++) alt[i++] = leaf[j];
  alt[i] = '\0';
  if (file_size(alt) < 0) return;
  i = 0;
  while (alt[i] && i < max - 1) {
    path[i] = alt[i];
    i++;
  }
  path[i] = '\0';
}

static void note_dlg_apply(struct wm_win* w) {
  char path[48];
  if (note_dlg_len < 1) return;
  note_dlg_name[note_dlg_len] = '\0';
  note_dlg_make_path(path, (int)sizeof(path));
  if (note_dlg == NOTE_DLG_OPEN) {
    note_try_desktop(path, (int)sizeof(path));
    note_load(path);
    note_set_title(w);
  } else if (note_dlg == NOTE_DLG_SAVEAS) {
    wm_copy_str(note_path, (int)sizeof(note_path), path);
    note_save();
    note_set_title(w);
  }
  note_dlg = 0;
}

static int note_menubar_h(int ch) {
  return ch + 4;
}

static int note_file_w(int scale) {
  return 4 * FONT_W * scale + 10;
}

/* Medidas desenhadas para 1024x768; em tela maior ocupam a mesma fracao. */
static int gfx_sx(int v) {
  if (v <= 0 || gfx_w <= 1024u) return v;
  return (int)(((uint32_t)v * gfx_w) / 1024u);
}

static int gfx_sy(int v) {
  if (v <= 0 || gfx_h <= 768u) return v;
  return (int)(((uint32_t)v * gfx_h) / 768u);
}

static void note_filemenu_rect(struct wm_win* w, int title_h, int ch, int big,
                               int* x, int* y, int* mw, int* mh, int* item_h) {
  *item_h = ch + (big ? 8 : 4);
  *x = w->x + 4;
  *y = w->y + title_h + note_menubar_h(ch);
  *mw = big ? gfx_sx(170) : 100;
  *mh = 4 * (*item_h) + 4;
}

static int note_dlg_rows(int list_h, int item_h) {
  int n;
  if (item_h < 1) item_h = 1;
  n = list_h / item_h;
  if (n < 1) n = 1;
  if (n > 12) n = 12;
  return n;
}

static void note_list_clamp(int vis) {
  int max;
  if (vis < 1) vis = 1;
  max = note_list_n - vis;
  if (max < 0) max = 0;
  if (note_list_off < 0) note_list_off = 0;
  if (note_list_off > max) note_list_off = max;
}

static void draw_fit(int x, int y, int max_w, const char* s,
                     uint32_t fg, uint32_t bg, int scale) {
  int cw = FONT_W * scale;
  int n = 0;
  int start = 0;
  if (cw < 1) cw = 1;
  if (!s) s = "";
  while (s[n]) n++;
  if (n * cw > max_w) {
    int fit = max_w / cw;
    if (fit < 1) fit = 1;
    start = n - fit;
  }
  draw_string_scaled(x, y, s + start, fg, bg, scale);
}

static void note_dlg_rect(int scr_w, int scr_h, int bar_h, int big,
                          int* x, int* y, int* dw, int* dh) {
  *dw = big ? gfx_sx(520) : 270;
  *dh = big ? gfx_sy(360) : 170;
  *x = (scr_w - *dw) / 2;
  *y = (scr_h - bar_h - *dh) / 2;
  if (*x < 8) *x = 8;
  if (*y < 8) *y = 8;
}

static int note_dlg_label_w(int scale) {
  return 11 * FONT_W * scale;
}

static void note_dlg_edit_geom(int dx, int dy, int dw, int dh, int ch, int scale,
                               int* ex, int* ey, int* ew, int* eh, int* btn_y) {
  *eh = ch + 10;
  *btn_y = dy + dh - ch - 14;
  *ey = *btn_y - *eh - 12;
  *ex = dx + 8 + note_dlg_label_w(scale);
  *ew = dw - 16 - note_dlg_label_w(scale);
  if (*ew < 40) *ew = 40;
}

static int note_text_lines(struct wm_win* w, int scale) {
  int cw = FONT_W * scale;
  int width = w->w - 14;
  int x = 0;
  int lines = 1;
  int i;
  if (width < cw) width = cw;
  if (note_len <= 0) return 1;
  for (i = 0; i < note_len; i++) {
    char c = note_buf[i];
    if (c == '\n') {
      lines++;
      x = 0;
      continue;
    }
    if (x + cw > width) {
      lines++;
      x = 0;
    }
    x += cw;
  }
  return lines;
}

static int note_vis_lines(struct wm_win* w, int top, int scale) {
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int y0 = w->y + top + 4;
  int y1 = w->y + w->h - 16;
  int n = (y1 - y0) / ch;
  if (n < 1) n = 1;
  return n;
}

static void note_scroll_by(struct wm_win* w, int top, int scale, int dz) {
  int total = note_text_lines(w, scale);
  int vis = note_vis_lines(w, top, scale);
  int max = total - vis;
  if (max < 0) max = 0;
  note_scroll += dz;
  if (note_scroll < 0) note_scroll = 0;
  if (note_scroll > max) note_scroll = max;
}

/* Colunas por linha do texto: a mesma conta de quebra de note_text_lines. */
static int note_cols(struct wm_win* w, int scale) {
  int cw = FONT_W * scale;
  int n = cw > 0 ? (w->w - 14) / cw : 1;
  return n < 1 ? 1 : n;
}

/* Linha (sem rolagem) e coluna do cursor posto antes de note_buf[idx]. */
static void note_rc(struct wm_win* w, int scale, int idx, int* r, int* c) {
  int cols = note_cols(w, scale);
  int line = 0, col = 0, i;
  for (i = 0; i < idx && i < note_len; i++) {
    if (note_buf[i] == '\n') {
      line++;
      col = 0;
      continue;
    }
    if (col >= cols) {
      line++;
      col = 0;
    }
    col++;
  }
  if (col >= cols && idx < note_len && note_buf[idx] != '\n') {
    line++;
    col = 0;
  }
  *r = line;
  *c = col;
}

/* Indice mais perto da linha tl, coluna tc. */
static int note_at_rc(struct wm_win* w, int scale, int tl, int tc) {
  int cols = note_cols(w, scale);
  int line = 0, col = 0, i, best = -1;
  if (tl < 0) return 0;
  for (i = 0; i <= note_len; i++) {
    int r = line, c = col;
    if (c >= cols && i < note_len && note_buf[i] != '\n') {
      r++;
      c = 0;
    }
    if (r > tl) break;
    if (r == tl && c <= tc) best = i;
    if (i == note_len) break;
    if (note_buf[i] == '\n') {
      line++;
      col = 0;
    } else {
      if (col >= cols) {
        line++;
        col = 0;
      }
      col++;
    }
  }
  return best < 0 ? note_len : best;
}

/* Indice do texto sob o ponto (mx, my) da tela; top = barra de titulo + menu. */
static int note_hit(struct wm_win* w, int top, int scale, int mx, int my) {
  int cw = FONT_W * scale;
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int dy = my - (w->y + top + 4);
  int tl = note_scroll + (dy < 0 ? -1 : dy / ch);
  int tc = (mx - (w->x + 6) + cw / 2) / cw;
  if (tl < note_scroll) tl = note_scroll;
  if (tc < 0) tc = 0;
  return note_at_rc(w, scale, tl, tc);
}

/* Caractere sob o mouse (sem arredondar para a borda mais perto). */
static int note_dbl_pos(struct wm_win* w, int top, int scale, int mx, int my) {
  return note_hit(w, top, scale, mx - FONT_W * scale / 2, my);
}

/* Rola so o necessario para o cursor aparecer. */
static void note_follow_caret(struct wm_win* w, int top, int scale) {
  int r, c;
  int vis = note_vis_lines(w, top, scale);
  note_rc(w, scale, note_caret, &r, &c);
  if (r < note_scroll) note_scroll = r;
  if (r >= note_scroll + vis) note_scroll = r - vis + 1;
  note_scroll_by(w, top, scale, 0);
}

/* Trecho marcado [*a, *b); 0 se nada esta marcado. */
static int note_sel(int* a, int* b) {
  if (note_anc < 0 || note_anc > note_len || note_anc == note_caret) return 0;
  *a = note_anc < note_caret ? note_anc : note_caret;
  *b = note_anc < note_caret ? note_caret : note_anc;
  return 1;
}

/* Apaga o trecho marcado; 0 se nao havia. */
static int note_del_sel(void) {
  int a, b, i;
  if (!note_sel(&a, &b)) {
    note_anc = -1;
    return 0;
  }
  for (i = b; i <= note_len; i++) note_buf[a + i - b] = note_buf[i];
  note_len -= b - a;
  note_caret = a;
  note_anc = -1;
  note_dirty = 1;
  return 1;
}

/* Poe n bytes de s no cursor (o que nao cabe no buffer fica de fora). */
static void note_insert(const char* s, int n) {
  int room = (int)sizeof(note_buf) - 1 - note_len;
  int i;
  if (n > room) n = room;
  if (n <= 0) return;
  for (i = note_len; i >= note_caret; i--) note_buf[i + n] = note_buf[i];
  for (i = 0; i < n; i++) note_buf[note_caret + i] = s[i] == '\r' ? '\n' : s[i];
  note_len += n;
  note_caret += n;
  note_dirty = 1;
}

/* Setas, Home e End (scancode sem E0). Com Shift a marcacao acompanha. */
static void note_move(struct wm_win* w, int scale, uint8_t sc, int shift) {
  int r, c;
  if (shift) {
    if (note_anc < 0) note_anc = note_caret;
  } else {
    note_anc = -1;
  }
  note_rc(w, scale, note_caret, &r, &c);
  if (sc == 0x4B && note_caret > 0) note_caret--;
  else if (sc == 0x4D && note_caret < note_len) note_caret++;
  else if (sc == 0x48) note_caret = r > 0 ? note_at_rc(w, scale, r - 1, c) : 0;
  else if (sc == 0x50) note_caret = note_at_rc(w, scale, r + 1, c);
  else if (sc == 0x47) note_caret = note_at_rc(w, scale, r, 0);
  else if (sc == 0x4F) note_caret = note_at_rc(w, scale, r, 0x7FFF);
}

static void draw_note_text(struct wm_win* w, int title_h, uint32_t fg, uint32_t bg, int scale) {
  int cw = FONT_W * scale;
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int cx = w->x + 6;
  int cy = w->y + title_h + 4;
  int x1 = w->x + w->w - 8;
  int y1 = w->y + w->h - 16;
  int x = cx;
  int y = cy;
  int line = 0;
  int skip;
  int i;
  int sa = 0, sb = 0;
  int cr, cc;
  note_scroll_by(w, title_h, scale, 0);
  skip = note_scroll;
  note_sel(&sa, &sb);
  for (i = 0; i < note_len; i++) {
    char c = note_buf[i];
    if (c == '\n') {
      x = cx;
      line++;
      if (line > skip) {
        y += ch;
        if (y + ch > y1) break;
      }
      continue;
    }
    if (x + cw > x1) {
      x = cx;
      line++;
      if (line > skip) {
        y += ch;
        if (y + ch > y1) break;
      }
    }
    if (line >= skip) {
      /* trecho marcado em video invertido */
      if (i >= sa && i < sb) draw_char_scaled(x, y, c, bg, fg, scale);
      else draw_char_scaled(x, y, c, fg, bg, scale);
    }
    x += cw;
  }
  /* cursor: barra fina antes do caractere */
  note_rc(w, scale, note_caret, &cr, &cc);
  cr -= skip;
  if (cr >= 0 && cy + (cr + 1) * ch <= y1) {
    int px = cx + cc * cw;
    if (px > x1 - 2) px = x1 - 2;
    fill_rect(px, cy + cr * ch, scale > 1 ? 2 : 1, ch, fg);
  }
}

#define APP_LINES 48
#define APP_COLS  28
#define WIN_MSG_INIT  1
#define WIN_MSG_CLICK 2
#define PROG_SLOT ((uint8_t*)0x58000u)
#define PROG_SLOT_N 0x8000u

/* Mesmo layout que explorer.asm le em esi. Nao inserir campo antes de idx. */
struct app_state {
  int click;
  int drive;
  int sel;
  char name[32];
  int idx;
  char lines[APP_LINES][APP_COLS];
  int nlines;
  char status[40];
  int view;
};
typedef char app_layout_ok[(__builtin_offsetof(struct app_state, idx) == 44) ? 1 : -1];

static char app_open_path[48];
static int app_open_req;
static int app_run_req;
static struct wm_win* app_win;
static struct app_state* run_out;
static int run_row;
static int run_col;

typedef int (*win_app_fn)(int msg, void* api, void* arg);
typedef int (*bin_fn)(void (*puts_fn)(const char*));
static win_app_fn app_entry;

static void app_copy(char* dst, int max, const char* src) {
  int i = 0;
  if (!dst || max < 1) return;
  if (!src) src = "";
  while (src[i] && i < max - 1) {
    dst[i] = src[i];
    i++;
  }
  dst[i] = '\0';
}

static struct app_state* app_st(void) {
  if (!app_win) return 0;
  return app_win->st;
}

static void app_zero(struct app_state* st) {
  unsigned char* p;
  int i;
  if (!st) return;
  p = (unsigned char*)st;
  for (i = 0; i < (int)sizeof(*st); i++) p[i] = 0;
  st->sel = -1;
  st->drive = 67;
}

static void app_set_title(const char* s) {
  if (app_win) app_copy(app_win->title, (int)sizeof(app_win->title), s);
}

static void app_clear(void) {
  struct app_state* st = app_st();
  int i;
  if (!st) return;
  st->nlines = 0;
  st->sel = -1;
  st->view = 0;
  for (i = 0; i < APP_LINES; i++) st->lines[i][0] = '\0';
}

static int app_vis_lines(struct wm_win* w, int title_h, int ch) {
  int vis = (w->h - title_h - ch - 10) / ch;
  if (vis < 1) vis = 1;
  return vis;
}

static void app_scroll_by(struct app_state* st, int vis, int dz) {
  int max;
  if (!st) return;
  if (vis < 1) vis = 1;
  max = st->nlines - vis;
  if (max < 0) max = 0;
  st->view += dz;
  if (st->view < 0) st->view = 0;
  if (st->view > max) st->view = max;
}

static int app_add(const char* s) {
  struct app_state* st = app_st();
  int row;
  if (!st || st->nlines >= APP_LINES) return -1;
  row = st->nlines++;
  app_copy(st->lines[row], APP_COLS, s);
  return row;
}

static int app_files(int letter) {
  char names[24][32];
  return drives_names((char)letter, names, 24);
}

static int app_fname(int letter, int index, char* dst, int n) {
  char names[24][32];
  int c;
  int i;
  c = drives_names((char)letter, names, 24);
  if (!dst || n < 2 || index < 0 || index >= c) return -1;
  i = 0;
  while (names[index][i] && i < n - 1) {
    dst[i] = names[index][i];
    i++;
  }
  dst[i] = '\0';
  return 0;
}

static void app_status_set(const char* s) {
  struct app_state* st = app_st();
  if (!st) return;
  app_copy(st->status, (int)sizeof(st->status), s);
}

static void app_select(int index) {
  struct app_state* st = app_st();
  if (!st) return;
  if (index < 0 || index >= st->nlines) st->sel = -1;
  else st->sel = index;
}

static int app_selected(void) {
  struct app_state* st = app_st();
  if (!st) return -1;
  return st->sel;
}

static int app_drive_ok(int letter) {
  return drives_is_mounted((char)letter);
}

static int app_fold(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A' + 'a';
  return (unsigned char)c;
}

static int app_is_prog(const char* name) {
  int n = 0;
  const char* ext;
  if (!name) return 0;
  while (name[n]) n++;
  if (n < 4 || name[n - 4] != '.') return 0;
  ext = name + n - 3;
  if (app_fold(ext[0]) == 'b' && app_fold(ext[1]) == 'i' && app_fold(ext[2]) == 'n')
    return 1;
  if (app_fold(ext[0]) == 'e' && app_fold(ext[1]) == 'x' && app_fold(ext[2]) == 'e')
    return 1;
  return 0;
}

static void app_open_file(int letter, int index) {
  char names[24][32];
  int c;
  int i;
  int j;
  char L;
  c = drives_names((char)letter, names, 24);
  if (index < 0 || index >= c) {
    app_status_set("arquivo invalido");
    return;
  }
  L = (char)letter;
  if (L >= 'a' && L <= 'z') L = (char)(L - 32);
  app_open_path[0] = L;
  app_open_path[1] = ':';
  app_open_path[2] = '\\';
  j = 3;
  for (i = 0; names[index][i] && j < (int)sizeof(app_open_path) - 1; i++)
    app_open_path[j++] = names[index][i];
  app_open_path[j] = '\0';
  app_open_req = 0;
  app_run_req = 0;
  if (app_is_prog(names[index])) app_run_req = 1;
  else app_open_req = 1;
  app_status_set(names[index]);
}

static void* app_api_table[10];

static void app_api_init(void) {
  app_api_table[0] = (void*)app_set_title;
  app_api_table[1] = (void*)app_clear;
  app_api_table[2] = (void*)app_add;
  app_api_table[3] = (void*)app_files;
  app_api_table[4] = (void*)app_fname;
  app_api_table[5] = (void*)app_status_set;
  app_api_table[6] = (void*)app_select;
  app_api_table[7] = (void*)app_selected;
  app_api_table[8] = (void*)app_drive_ok;
  app_api_table[9] = (void*)app_open_file;
}

static int disp_hot = -1;
static int disp_scroll;
static int font_sel;

static void disp_draw(struct wm_win* w, int title_h, int scale, int hot,
                      uint32_t col_win, uint32_t col_title, uint32_t col_white, uint32_t col_black);
static void font_draw(struct wm_win* w, int title_h, int scale,
                      uint32_t col_win, uint32_t col_title, uint32_t col_white, uint32_t col_black);

/* Prompt de comando: varias janelas, fundo preto, texto claro. */
/* Linhas guardadas (a roda do mouse e PgUp/PgDn rolam por elas). */
#define CMD_ROWS 400
#define CMD_COLS 80
#define CMD_IN 128
#define CMD_PMAX 128                 /* prompt: pasta + "> " */
#define CMD_TXT (CMD_PMAX + CMD_IN)  /* prompt + linha digitada */

/* Tela de texto de um programa que roda no Command: k_vput, k_cursor e k_getc
 * dele vem para ca (kexp_set_textscr). Pertence a tarefa; a janela so mostra.
 * E 80x25 ate o programa perguntar k_textsize: dai a grade segue o tamanho da
 * janela (cols x rows) e cada mudanca chega como a tecla KEY_RESIZE. As celulas
 * ficam sempre com o passo TTY_MC, para mudar de tamanho sem copiar nada. */
#define TTY_KQ 64
#define TTY_MC 256
#define TTY_MR 96
#define TCELL(y, r, k) ((y)->cell[(r) * TTY_MC + (k)])
struct con_tty {
  uint16_t cell[TTY_MR * TTY_MC];
  int cols, rows; /* tamanho que o programa ve */
  int dyn;        /* perguntou k_textsize: a grade acompanha a janela */
  int wcols, wrows; /* quanto cabe na janela agora (o desenho mede) */
  int on;      /* o programa usou a tela de celulas: a janela mostra a grade */
  int fit;     /* a janela ainda nao cresceu para caber 80x25 */
  int r, c;    /* cursor (onde k_putc escreve) */
  int hide;
  int font_on; /* o programa trocou glifos: font vale */
  uint8_t font[256 * 16];
  int kq[TTY_KQ];
  int kr, kn;
  int gone;    /* a janela fechou: k_getc devolve -1 */
};

struct cmd_con {
  struct con_tty* tty; /* programa rodando aqui (da tarefa), ou 0 */
  char line[CMD_ROWS][CMD_COLS];
  int n;
  char in[CMD_IN];
  int inlen;
  int ocol;
  int busy; /* um .EXE digitado aqui ainda roda: sem prompt */
  int hist; /* posicao no historico: 0 = linha nova, 1 = comando mais recente */
  int cur;  /* cursor na linha digitada */
  /* Marcacao de (ar, ac) ate (br, bc): linha virtual (0..n-1 = line[], n = a do
   * prompt) e coluna; na linha do prompt a coluna conta o prompt e depois in[]. */
  int sel;
  int ar, ac, br, bc;
  int view; /* linhas roladas para cima (roda/PgUp); 0 = o fim, com o prompt */
  /* Linha digitada maior que in[] (colar um comando grande): vai para inbig
   * (umalloc_top, inmax bytes) e volta para in[] no Enter. cmd_in() da a
   * que vale. */
  char* inbig;
  int inmax;
};

