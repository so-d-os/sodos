/* visual/tty.c - tela de texto do programa do Command.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---------- tela de texto do programa do Command ---------- */
static void gui_yield(int wake);

void mod_exit(int code);

/* Fechar o Command encerra o programa dele, como Ctrl+C no DOS: sem janela
 * ele ficaria rodando para ninguem (TOP em laco de k_trygetc, por exemplo). */
static struct con_tty* tty_cur(void) {
  struct con_tty* y;
  if (!in_task() || kt_in_thread()) return 0;
  y = gtasks[task_cur].tty;
  if (y && y->gone && !gtasks[task_cur].cmd) mod_exit(1);
  return y;
}

static void tty_blank(struct con_tty* y) {
  int i;
  for (i = 0; i < TTY_MR * TTY_MC; i++) y->cell[i] = 0x0720;
  y->r = y->c = 0;
}

/* Primeira vez: a grade comeca com o que o Command mostrava, como no DOS. */
static void tty_start(struct con_tty* y) {
  struct cmd_con* c = gtasks[task_cur].con;
  int i, n = 0, first;
  if (y->on) return;
  y->on = 1;
  y->fit = 1;
  y->hide = 0;
  if (!y->dyn) {
    y->cols = 80;
    y->rows = 25;
  }
  tty_blank(y);
  if (!c) return;
  n = c->n < y->rows - 1 ? c->n : y->rows - 1;
  first = c->n - n;
  for (i = 0; i < n; i++) {
    const char* s = c->line[first + i];
    int k;
    for (k = 0; k < y->cols && s[k]; k++) TCELL(y, i, k) = (uint16_t)(0x0700 | (unsigned char)s[k]);
  }
  if (c->ocol > 0 && n > 0) {
    y->r = n - 1;
    y->c = c->ocol < y->cols ? c->ocol : y->cols - 1;
  } else {
    y->r = n < y->rows ? n : y->rows - 1;
  }
}

static void tty_scroll(struct con_tty* y) {
  int r, k;
  for (r = 0; r + 1 < y->rows; r++)
    for (k = 0; k < y->cols; k++) TCELL(y, r, k) = TCELL(y, r + 1, k);
  for (k = 0; k < y->cols; k++) TCELL(y, y->rows - 1, k) = 0x0720;
}

/* k_putc com a grade ligada: escreve no cursor, como o console do DOS. */
static int tty_emit(struct cmd_con* c, char ch) {
  struct con_tty* y = c->tty;
  unsigned char u = (unsigned char)ch;
  if (!y || !y->on) return 0;
  if (u == '\f') {
    tty_blank(y);
  } else if (u == '\r') {
    y->c = 0;
  } else if (u == '\n') {
    y->c = 0;
    y->r++;
  } else if (u == '\b') {
    if (y->c > 0) y->c--;
  } else if (u == '\t') {
    y->c = (y->c + 8) & ~7;
  } else if (u >= 32) {
    int s = ca_slot(c, 0);   /* cor ANSI atual do Command (cons_emit) */
    unsigned at = s >= 0 ? sgr_attr(&CA.sgr[s], 0x07) : 0x07;
    if (y->r < 0) y->r = 0;
    if (y->c < 0) y->c = 0;
    TCELL(y, y->r, y->c) = (uint16_t)((at << 8) | u);
    y->c++;
  }
  if (y->c >= y->cols) {
    y->c = 0;
    y->r++;
  }
  while (y->r >= y->rows) {
    tty_scroll(y);
    y->r--;
  }
  cons_refresh();
  return 1;
}

static int tty_vput(int row, int col, const uint16_t* cells, int n) {
  struct con_tty* y = tty_cur();
  int pos, i;
  if (!y) return -1;
  tty_start(y);
  if (!cells || row < 0 || row >= y->rows || col < 0 || col >= y->cols) return 0;
  pos = row * y->cols + col;
  if (n > y->cols * y->rows - pos) n = y->cols * y->rows - pos;
  for (i = 0; i < n; i++, pos++) TCELL(y, pos / y->cols, pos % y->cols) = cells[i];
  if (n > 0) cons_refresh();
  return 0;
}

static void tty_cursor(int row, int col) {
  struct con_tty* y = tty_cur();
  if (!y) return;
  if (row < 0 || row >= y->rows || col < 0 || col >= y->cols) {
    y->hide = 1;
  } else {
    tty_start(y);
    y->hide = 0;
    y->r = row;
    y->c = col;
  }
  if (y->on) cons_refresh();
}

static void tty_clear(void) {
  struct con_tty* y = tty_cur();
  if (!y) return;
  if (!y->on) {
    cons_emit('\f');
    return;
  }
  tty_blank(y);
  cons_refresh();
}

static int tty_font_get(int ch, uint8_t* glyph) {
  struct con_tty* y = tty_cur();
  const uint8_t* g;
  int i;
  if (ch < 0 || ch > 255 || !glyph) return -1;
  g = (y && y->font_on) ? &y->font[ch * 16] : vga_font_glyph(ch);
  for (i = 0; i < 16; i++) glyph[i] = g[i];
  return 0;
}

/* Glifos trocados valem so nesta janela; o desktop segue com a fonte dele. */
static int tty_font_set(int ch, const uint8_t* glyph) {
  struct con_tty* y = tty_cur();
  int i, k;
  if (!y || ch < 0 || ch > 255 || !glyph || !vga_bios_font_ok) return -1;
  if (!y->font_on) {
    for (k = 0; k < 256; k++)
      for (i = 0; i < 16; i++) y->font[k * 16 + i] = vga_bios_font[k * 32 + i];
    y->font_on = 1;
  }
  for (i = 0; i < 16; i++) y->font[ch * 16 + i] = glyph[i];
  if (y->on) cons_refresh();
  return 0;
}

static void tty_font_reset(void) {
  struct con_tty* y = tty_cur();
  if (!y) return;
  y->font_on = 0;
  if (y->on) cons_refresh();
}

/* Tecla da fila que o WIN enche. Vazia: cede a vez ao desktop (que desenha). */
static int tty_key(int wait) {
  for (;;) {
    struct con_tty* y = tty_cur();
    int k;
    if (!y) return -1;
    if (y->kn > 0) {
      k = y->kq[y->kr];
      y->kr = (y->kr + 1) % TTY_KQ;
      y->kn--;
      gtasks[task_cur].poll_t = 0;
      return k;
    }
    if (y->gone) return -1;
    gui_yield(WAKE_POLL);
    if (!wait) {
      y = tty_cur();
      if (!y || y->kn == 0) {
        /* sem tecla: um k_yield logo em seguida e espera, nao calculo */
        gtasks[task_cur].poll_t = (uint32_t)irq_ticks() + 1u;
        return (y && !y->gone) ? 0 : -1;
      }
    }
  }
}

/* k_textsize: quem pergunta passa a ter a grade do tamanho da janela. Antes de
 * a janela crescer para o programa (fit) vale 80x25, como no DOS. */
static void tty_size(int* cols, int* rows) {
  struct con_tty* y = tty_cur();
  if (!y) return;
  if (!y->dyn) {
    y->dyn = 1;
    if (!y->on) {
      y->cols = 80;
      y->rows = 25;
    }
    if (!y->fit && y->wcols > 0 && (y->wcols != y->cols || y->wrows != y->rows)) {
      int r, k;
      for (r = 0; r < y->wrows; r++)
        for (k = (r < y->rows ? y->cols : 0); k < y->wcols; k++) TCELL(y, r, k) = 0x0720;
      y->cols = y->wcols;
      y->rows = y->wrows;
    }
  }
  if (cols) *cols = y->cols;
  if (rows) *rows = y->rows;
}

static const struct kexp_textscr tty_ops = {
  tty_vput, tty_cursor, tty_clear, tty_font_get, tty_font_set, tty_font_reset, tty_key, tty_size
};

static void tty_push(struct con_tty* y, int k) {
  if (!y || !k || y->kn >= TTY_KQ) return;
  y->kq[(y->kr + y->kn) % TTY_KQ] = k;
  y->kn++;
}

/* Scancode (sem 0x80) para o valor de k_getc, como get_key do kernel. */
static int tty_key_of(uint8_t sc, int e0, int kp) {
  if (kp) return kp;
  if (e0) {
    switch (sc) {
      case 0x48: return KEY_UP;
      case 0x50: return KEY_DOWN;
      case 0x4B: return KEY_LEFT;
      case 0x4D: return KEY_RIGHT;
      case 0x49: return KEY_PGUP;
      case 0x51: return KEY_PGDN;
      case 0x47: return KEY_HOME;
      case 0x4F: return KEY_END;
      case 0x53: return KEY_DEL;
      case 0x52: return KEY_INS;
    }
    return 0;
  }
  if (sc >= 0x3B && sc <= 0x44) return KEY_F(sc - 0x3A);
  if (sc == 0x57 || sc == 0x58) return KEY_F(sc - 0x57 + 11);
  {
    int c = win_keychar(sc);
    if (c && kbd_ctrl_down()) {
      int l = c | 0x20;
      if (l >= 'a' && l <= 'z') return l - 'a' + 1;
    }
    return c;
  }
}

/* O programa acabou: o que ficou na grade vira o texto do Command, com a cor
 * de cada celula (o git status colorido nao fica branco no fim). */
static void tty_to_log(struct cmd_con* c, struct con_tty* y) {
  int r, k, sl = -1, last = y->c > 0 ? y->r : y->r - 1;
  int busy = c->busy;
  for (r = 0; r < y->rows; r++)
    for (k = 0; k < y->cols; k++) {
      unsigned char u = (unsigned char)(TCELL(y, r, k) & 0xFF);
      if (u > 32 && r > last) last = r;
    }
  cons_wipe(c);
  c->busy = busy;
  if (last - CMD_ROWS + 1 > 0) r = last - CMD_ROWS + 1; else r = 0;
  for (; r <= last && r < y->rows; r++) {
    char s[CMD_COLS];
    int n = 0;
    for (k = 0; k < y->cols && k < CMD_COLS - 1; k++) {
      unsigned char u = (unsigned char)(TCELL(y, r, k) & 0xFF);
      s[k] = (u >= 32 && u <= 126) ? (char)u : ' ';
      if (s[k] != ' ') n = k + 1;
    }
    s[n] = '\0';
    cmd_push(c, s);
    for (k = 0; k < n; k++) {
      unsigned a = (unsigned)(TCELL(y, r, k) >> 8) & 0xFFu;
      if (a == 0x07) continue;
      if (sl < 0) sl = ca_slot(c, 1);
      ca_set(sl, c->n - 1, k, a);
    }
  }
}

