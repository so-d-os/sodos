/* visual/gui.c - janelas canvas (k_gui_*): abrir, pixels, present, teclas, fila, console.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
static void gui_zero(void* mem, uint32_t n) {
  uint8_t* p = (uint8_t*)mem;
  while (n--) *p++ = 0;
}

static struct drives_state* gui_thread_drv(void);

/* Fora do BSS: o nucleo tem de acabar antes do slot 0x58000. */
static int gui_ensure(void) {
  if (!gwins) {
    gwins = (struct gui_win*)kmalloc((uint32_t)sizeof(struct gui_win) * GUI_MAX);
    if (gwins) gui_zero(gwins, (uint32_t)sizeof(struct gui_win) * GUI_MAX);
  }
  if (!gui_owner) {
    gui_owner = (int*)kmalloc((uint32_t)sizeof(int) * GUI_MAX);
    if (gui_owner) gui_zero(gui_owner, (uint32_t)sizeof(int) * GUI_MAX);
  }
  if (!gui_front) {
    gui_front = (struct gui_front*)kmalloc((uint32_t)sizeof(struct gui_front) * GUI_MAX);
    if (gui_front) gui_zero(gui_front, (uint32_t)sizeof(struct gui_front) * GUI_MAX);
  }
  if (!gtasks) {
    gtasks = (struct gui_task*)task_mem(sizeof(struct gui_task) * TASK_MAX);
    if (gtasks) gui_zero(gtasks, (uint32_t)sizeof(struct gui_task) * TASK_MAX);
  }
  /* threads de programa usam as pastas do programa delas (drives.c) */
  drives_set_thread_state(gui_thread_drv);
  return gwins && gtasks;
}

static void gui_idle(void);
static void gui_clamp_pos(void);
static int gui_ok(void) {
  if (!gwins || !gtasks) return 0;
  if (gui_ix < 0 || gui_ix >= GUI_MAX || !gui.open) return 0;
  /* thread de programa: task_cur e do mundo; vale a janela do programa dela */
  if (kt_in_thread()) return gui.pid && gui.pid == kt_cur_pid();
  if (task_cur >= 0 && gtasks[task_cur].gid != gui_ix && GOWN(gui_ix) != task_cur + 1)
    return 0;
  return 1;
}

/* Thread de programa (kthread.c, outra CPU) dentro de um k_gui_*. gui_ix e
 * task_cur sao do mundo, que nessa hora pode estar rodando outro programa ou
 * o laco do WIN: os pixels da thread do compositor do Firefox iam para a
 * janela do programa da vez (conteudo de uma janela dentro de outra) ou eram
 * descartados (faixas velhas e novas misturadas, a janela piscava).
 * Aqui gui_ix passa a ser a janela aberta pelo programa da thread ate o
 * gui_thread_leave. A thread segura o BKL: o mundo so volta ao kernel depois
 * que ela soltar, entao ninguem ve o gui_ix trocado. Devolve o gui_ix a
 * repor, ou -1 (nao e thread, ou o programa nao tem janela: gui_ok recusa). */
int gui_thread_enter(void) {
  uint32_t pid;
  int i, save;
  if (!kt_in_thread() || !gwins) return -1;
  pid = kt_cur_pid();
  if (!pid) return -1;
  /* a principal antes das janelas a mais (k_gui_win_open) */
  for (i = 0; i < GUI_MAX; i++) {
    if (!gwins[i].open || gwins[i].pid != pid || GOWN(i)) continue;
    save = gui_ix;
    gui_ix = i;
    return save;
  }
  for (i = 0; i < GUI_MAX; i++) {
    if (!gwins[i].open || gwins[i].pid != pid) continue;
    save = gui_ix;
    gui_ix = i;
    return save;
  }
  return -1;
}

void gui_thread_leave(int save) {
  if (save >= 0) gui_ix = save;
}
static void (*chrome_under)(void);
static void (*chrome_over)(void);
static int (*chrome_click)(int x, int y);
static int tb_direito;   /* barra de tarefas: o clique que chega ao chrome e o direito */
static int* chrome_menu;
static int chrome_leave;

static const uint32_t gui_ega[16] = {
  0x000000, 0x0000AA, 0x00AA00, 0x008080, 0xAA0000, 0xAA00AA, 0xAA5500, 0xA8A8A8,
  0x545454, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF
};

/* cor do app -> cor do fill_rect/put_pixel (PIXA ou indice da paleta) */
static uint32_t gui_col(uint32_t rgb) {
  int i, best = 0;
  int32_t bd = 0x7FFFFFFF;
  int r = (int)((rgb >> 16) & 255), g = (int)((rgb >> 8) & 255), b = (int)(rgb & 255);
  if (gfx_bochs) return PIXA(r, g, b);
  for (i = 0; i < 16; i++) {
    int dr = r - (int)((gui_ega[i] >> 16) & 255);
    int dg = g - (int)((gui_ega[i] >> 8) & 255);
    int db = b - (int)(gui_ega[i] & 255);
    int32_t d = dr * dr + dg * dg + db * db;
    if (d < bd) {
      bd = d;
      best = i;
    }
  }
  return (uint32_t)best;
}

void gui_session(int allowed) {
  int i, save;
  gui_allowed = allowed;
  if (allowed || !gwins) return;
  save = gui_ix;
  for (i = 0; i < GUI_MAX; i++) {
    if (!gwins[i].open) continue;
    gui_ix = i;
    gui_close();
  }
  gui_ix = save;
}

/* Pedido de encaixe: a proxima gui_open nasce docada a direita. */
static int gui_dock_w;

int gui_dock_open(const char* title, int w) {
  gui_dock_w = w > 0 ? w : 360;
  return gui_open(title);
}

/* Pedido de tamanho: a proxima gui_open nasce com wpct% da largura da tela e
 * hpct% da altura acima da barra de tarefas (Explorer: 1/3 x 1/2). */
static int gui_pct_w, gui_pct_h;

int gui_open_pct(const char* title, int wpct, int hpct) {
  gui_pct_w = wpct > 0 && wpct <= 100 ? wpct : 0;
  gui_pct_h = hpct > 0 && hpct <= 100 ? hpct : 0;
  {
    int rc = gui_open(title);
    gui_pct_w = gui_pct_h = 0;
    return rc;
  }
}

int gui_open(const char* title) {
  uint32_t bytes;
  int i, n = 0, slot = -1, tw, docada = gui_dock_w > 0, nbox = 0, quieto = 0;
  if (!gui_ensure()) return -2;
  if (!gui_allowed || !gfx_live || vt_bg() || gfx_w == 0) return -1;
  /* a janela fica ligada a tarefa do mundo (task_cur): so ele abre e fecha */
  if (kt_in_thread()) return -1;
  if (task_cur >= 0 && gtasks[task_cur].gid >= 0 && gwins[gtasks[task_cur].gid].open) {
    gui_ix = gtasks[task_cur].gid;
    gui.pid = mod_current_pid();   /* programa aninhado (k_exec) herda a janela */
    gui_title(title);
    gui.z = ++zseq;
    win_api_dirty = 1;
    if (gui.min == AV_MIN0) return 0;   /* noutra area: nao puxa o usuario para la */
    gui.min = 0;
    gui_focus = gui_ix;
    gui_stole = 1;
    return 0;
  }
  for (i = 0; i < GUI_MAX; i++) {
    if (gwins[i].open) n++;
    else if (slot < 0) slot = i;
  }
  if (slot < 0) {
    /* sem vaga: antes o programa saia calado (o Command dele fica escondido) */
    serial_puts("[visual] janelas de programa: as " GUI_MAX_TXT " estao em uso; '");
    serial_puts(title ? title : "?");
    serial_puts("' ficou sem janela\n");
    cons_puts("WIN: as " GUI_MAX_TXT " janelas de programa estao em uso. Feche uma e abra de novo.\n");
    return -1;
  }
  gui_ix = slot;
  if (task_cur >= 0) gtasks[task_cur].gid = slot;
  /* Tela estendida: o tamanho e a posicao padrao saem da primeira tela,
   * para a janela nova nao nascer cortada na segunda (2026-11-19). */
  tw = gfx_wide ? (int)gfx_wide_x2 : (int)gfx_w;
  {
    int scale = (gfx_h >= 400u) ? 2 : 1;
    int font_h = (vga_bios_font_ok ? FONT_H : 8) * scale;
    int bar = font_h + (gfx_h >= 400u ? 8 : 2);
    int margin_l = tw / 8;
    int margin_r = tw / 24;
    int margin_t = (int)gfx_h / 16;
    if (margin_l < 36) margin_l = 36;
    if (margin_r < 12) margin_r = 12;
    if (margin_t < 8) margin_t = 8;
    gui.scale = scale;
    gui.title_h = font_h + (gfx_h >= 400u ? 4 : 2);
    gui.ox = margin_l;
    gui.oy = margin_t;
    gui.cw = tw - margin_l - margin_r;
    gui.ch = (int)gfx_h - margin_t - bar - 6 - gui.title_h;
    if (gui.cw < 160 || gui.ch < 48) {
      gui.ox = 0;
      gui.oy = 0;
      gui.cw = tw;
      gui.ch = (int)gfx_h - bar - gui.title_h;
      if (gui.ch < 32) gui.ch = (int)gfx_h - gui.title_h;
    }
  }
  /* Cada janela nasce um pouco mais para baixo e para a direita, menor
   * se precisar, para a barra de titulo da anterior continuar visivel. */
  gui.ox += n * 36;
  gui.oy += n * 28;
  if (gui.ox < 0) gui.ox = 0;
  if (gui.oy < 0) gui.oy = 0;
  if (gui.ox + gui.cw > tw) gui.cw = tw - gui.ox;
  {
    int scale = gui.scale > 0 ? gui.scale : 1;
    int bar = glyph_rows() * scale + (gfx_h >= 400u ? 8 : 2);
    int limit = (int)gfx_h - bar;
    if (gui.oy + gui.title_h + gui.ch > limit)
      gui.ch = limit - gui.oy - gui.title_h;
  }
  if (gui.cw < 160 || gui.ch < 48) {
    gui.ox -= n * 36;
    gui.oy -= n * 28;
    if (gui.ox < 0) gui.ox = 0;
    if (gui.oy < 0) gui.oy = 0;
    gui_clamp_pos();
  }
  if (gui_pct_w > 0 || gui_pct_h > 0) {
    int scale = gui.scale > 0 ? gui.scale : 1;
    int bar = glyph_rows() * scale + (gfx_h >= 400u ? 8 : 2);
    int avail = (int)gfx_h - bar;
    int w = gui_pct_w > 0 ? tw * gui_pct_w / 100 : gui.cw;
    int h = gui_pct_h > 0 ? avail * gui_pct_h / 100 - gui.title_h : gui.ch;
    if (w < 360) w = 360;
    if (h < 240) h = 240;
    if (w > tw) w = tw;
    if (h > avail - gui.title_h) h = avail - gui.title_h;
    gui.cw = w;
    gui.ch = h;
    if (gui.ox + gui.cw > tw) gui.ox = tw - gui.cw;
    if (gui.oy + gui.title_h + gui.ch > avail) gui.oy = avail - gui.title_h - gui.ch;
    if (gui.ox < 0) gui.ox = 0;
    if (gui.oy < 0) gui.oy = 0;
  }
  if (gui_dock_w > 0) {
    int scale = (gfx_h >= 400u) ? 2 : 1;
    int font_h = (vga_bios_font_ok ? FONT_H : 8) * scale;
    int bar = font_h + (gfx_h >= 400u ? 8 : 2);
    int w = gui_dock_w;
    if (w < 240) w = 240;
    if (w > (int)gfx_w / 2) w = (int)gfx_w / 2;
    gui.scale = scale;
    gui.title_h = font_h + (gfx_h >= 400u ? 4 : 2);
    gui.ox = (int)gfx_w - w - 4;
    gui.oy = 4;
    gui.cw = w;
    gui.ch = (int)gfx_h - bar - gui.title_h - 8;
    gui_dock_w = 0;
  }
  /* quem abriu esta numa BOX: a janela nasce dentro dela (docs/BOX.md) */
  bv_poe(WM_MAX + slot, 0, 0);
  if (docada) *av_jan(WM_MAX + slot) = AV_TODAS;
  else nbox = bv_nova(task_cur, &quieto);
  if (nbox) {
    int th = gui.title_h + gui.ch;
    bv_lugar(WM_MAX + slot, nbox, gui.title_h, &gui.ox, &gui.oy, &gui.cw, &th);
    gui.ch = th - gui.title_h;
  }
  bytes = (uint32_t)gui.cw * (uint32_t)gui.ch * 4u;
  gui.pix = (uint32_t*)umalloc_owned(bytes, 0);
  if (!gui.pix) {
    if (task_cur >= 0 && gtasks[task_cur].gid == gui_ix) gtasks[task_cur].gid = -1;
    return -2;
  }
  fill32(gui.pix, 0xFFFFFFu, (uint32_t)gui.cw * (uint32_t)gui.ch);
  gui.open = 1;
  sys_mouse_init();
  /* o clique que abriu o programa ainda esta apertado */
  gui.prev_left = 1;
  gui.pkt_idx = 0;
  gui.shift = 0;
  gui.e0 = 0;
  gui.qn = 0;
  gui.qr = 0;
  gui.ask_close = 0;
  gui.drag = 0;
  gui.clip = 0;
  /* A vaga pode ter sido de um jogo (k_gui_raw(1)): sem zerar, o programa
   * novo recebia so scancodes crus e as teclas sumiam (Chrome e Firefox
   * abertos depois do AssaultCube, 16/12/2026). */
  gui.raw = 0;
  gui.raw_btn = 0;
  gui.maxed = 0;
  fs_g[gui_ix].w = 0;
  gui.panel = 0;
  gui.min = 0;
  gui.transp = 0;
  gui.cinza = 0;
  gui.menu = 0;
  gui.estilo = 0;
  gui.pid = mod_current_pid();
  gui.z = ++zseq;
  if (nbox) bv_poe(WM_MAX + slot, nbox, quieto);
  if (!quieto) {
    gui_focus = gui_ix;
    gui_stole = 1;
  }
  gui_title(title);
  if (!host_on) sched_set_idle(gui_idle);
  serial_puts("[visual] janela\n");
  win_api_dirty = 1;
  if (!host_on) gui_present();
  return 0;
}

void gui_close(void) {
  if (gui_ix < 0 || gui_ix >= GUI_MAX) return;
  /* Um programa so fecha a propria janela. */
  if (task_cur >= 0 && gtasks[task_cur].gid != gui_ix && GOWN(gui_ix) != task_cur + 1)
    return;
  if (kt_in_thread()) return;   /* task_cur e do mundo, nao da thread */
  if (gui_owner) gui_owner[gui_ix] = 0;
  if (!host_on) sched_set_idle(0);
  gui_front_free(gui_ix);
  if (gui.pix) ufree(gui.pix);
  gui.pix = 0;
  gui.open = 0;
  gui.pid = 0;
  gui.min = 0;
  gui.transp = 0;
  gui.cinza = 0;
  gui.ask_close = 0;
  gui.drag = 0;
  gui.qn = 0;
  gui.qr = 0;
  if (gui_focus == gui_ix) gui_focus = -1;
  if (task_cur >= 0 && gtasks[task_cur].gid == gui_ix) gtasks[task_cur].gid = -1;
  win_api_dirty = 1;
}

void gui_title(const char* title) {
  if (!gui_ok()) return;
  app_copy(gui.title, (int)sizeof(gui.title), title ? title : "");
}

void gui_size(int* w, int* h) {
  int ok = gui_ok();
  if (w) *w = ok ? gui.cw : 0;
  if (h) *h = ok ? gui.ch : 0;
}

void gui_font(int* cw, int* ch) {
  if (cw) *cw = FONT_W;
  if (ch) *ch = glyph_rows();
}

void gui_pixels(int x, int y, int w, int h, const void* rgba, int stride) {
  const uint8_t* src = (const uint8_t*)rgba;
  int yy, xx;
  if (!gui_ok() || !src || w < 1 || h < 1 || stride < w * 4) return;
  for (yy = 0; yy < h; yy++) {
    int dy = y + yy;
    const uint8_t* row;
    if (dy < 0 || dy >= gui.ch) continue;
    row = src + (size_t)yy * (size_t)stride;
    for (xx = 0; xx < w; xx++) {
      int dx = x + xx;
      const uint8_t* p = row + xx * 4;
      if (dx < 0 || dx >= gui.cw) continue;
      if (gui.transp) {
        /* janela transparente: guarda o alfa (como transparencia no byte
         * alto); a mistura e com o que estiver atras, na hora de desenhar */
        gui.pix[dy * gui.cw + dx] = ((uint32_t)(255u - p[3]) << 24) |
                                    ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
        continue;
      }
      if (gfx_quality < 1 && !ui_th.modern) {
        /* retro: alfa binario (custo zero, como sempre foi) */
        if (p[3] < 128) continue;
        gui.pix[dy * gui.cw + dx] =
            ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
      } else if (p[3] >= 255) {
        gui.pix[dy * gui.cw + dx] =
            ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
      } else if (p[3]) {
        /* avancado: mistura alfa sobre o que ja esta na janela */
        uint32_t* d = &gui.pix[dy * gui.cw + dx];
        uint32_t a = p[3];
        uint32_t na = 255u - a;
        uint32_t dr = (*d >> 16) & 0xFFu, dg = (*d >> 8) & 0xFFu, db = *d & 0xFFu;
        uint32_t r = ((uint32_t)p[0] * a + dr * na) / 255u;
        uint32_t g = ((uint32_t)p[1] * a + dg * na) / 255u;
        uint32_t b = ((uint32_t)p[2] * a + db * na) / 255u;
        *d = (r << 16) | (g << 8) | b;
      }
    }
  }
}

/* k_gui_transp(1): a janela do programa vira transparente (comeca toda
 * invisivel); k_gui_pixels passa a gravar o alfa e o WIN mistura com o que
 * esta atras. k_gui_fill e k_gui_text continuam opacos. Bit 2: o que esta
 * atras da janela (a tela inteira) aparece em preto e branco. */
int gui_transp_set(int on) {
  if (!gui_ok() || kt_in_thread()) return -1;
  /* transp 2 = vidro (bit 4): atras dos pixels meio transparentes o WIN
   * borra o que esta embaixo antes de misturar (lateral do Explorer nos temas
   * Glasses). Fica no mesmo int: o struct gui_win nao muda. */
  gui.transp = (on & 1) ? ((on & 4) ? 2 : 1) : 0;
  gui.cinza = (on & 2) ? 1 : 0;
  if (gui.pix)
    fill32(gui.pix, gui.transp ? 0xFF000000u : 0u, (uint32_t)gui.cw * (uint32_t)gui.ch);
  win_api_dirty = 1;
  return 0;
}

void gui_fill(int x, int y, int w, int h, uint32_t rgb) {
  int x2 = x + w, y2 = y + h, yy;
  if (!gui_ok()) return;
  if (x < 0) x = 0;
  if (y < 0) y = 0;
  if (x2 > gui.cw) x2 = gui.cw;
  if (y2 > gui.ch) y2 = gui.ch;
  if (x >= x2 || y >= y2) return;
  for (yy = y; yy < y2; yy++) fill32(gui.pix + yy * gui.cw + x, rgb & 0xFFFFFFu, (uint32_t)(x2 - x));
}

static void gui_glyph(int px, int py, unsigned char c, uint32_t fg, uint32_t bg, int flags) {
  const uint8_t* g = glyph16(c);
  int rows = glyph_rows();
  int i, x;
  for (i = 0; i < rows; i++) {
    int yy = py + i;
    uint8_t bits = g[i];
    uint32_t* row;
    if (yy < 0 || yy >= gui.ch) continue;
    if ((flags & GUI_TEXT_UNDERLINE) && i == rows - 1) bits = 0xFF;
    row = gui.pix + yy * gui.cw;
    for (x = 0; x < FONT_W; x++) {
      int xx = px + x;
      int on = (bits >> (7 - x)) & 1;
      if ((flags & GUI_TEXT_BOLD) && x > 0 && ((bits >> (8 - x)) & 1)) on = 1;
      if (xx < 0 || xx >= gui.cw) continue;
      if (on) row[xx] = fg;
      else if (!(flags & GUI_TEXT_NOBG)) row[xx] = bg;
    }
  }
}

void gui_text(int x, int y, const char* s, int n, uint32_t fg, uint32_t bg, int flags) {
  int i;
  if (!gui_ok() || !s) return;
  if (n < 0) {
    n = 0;
    while (s[n]) n++;
  }
  fg &= 0xFFFFFFu;
  bg &= 0xFFFFFFu;
  for (i = 0; i < n; i++, x += FONT_W) {
    if (x >= gui.cw) break;
    if (x + FONT_W <= 0) continue;
    gui_glyph(x, y, (unsigned char)s[i], fg, bg, flags);
  }
}

/* Copia do quadro mostrado (struct gui_front, acima). */
static void gui_front_free(int g) {
  if (!gui_front || g < 0 || g >= GUI_MAX) return;
  if (gui_front[g].pix) ufree(gui_front[g].pix);
  gui_front[g].pix = 0;
  gui_front[g].cw = gui_front[g].ch = 0;
}

/* gui_present: o quadro que o programa acabou de pintar vira o mostrado. */
static void gui_front_save(void) {
  struct gui_front* f;
  uint32_t n;
  if (!gui_front || gui_ix < 0 || gui_ix >= GUI_MAX || !gui.pix) return;
  if (gui.cw < 1 || gui.ch < 1) return;
  f = &gui_front[gui_ix];
  n = (uint32_t)gui.cw * (uint32_t)gui.ch;
  if (!f->pix || f->cw != gui.cw || f->ch != gui.ch) {
    gui_front_free(gui_ix);
    f->pix = (uint32_t*)umalloc_owned(n * 4u, 0);
    if (!f->pix) return;   /* sem memoria: o WIN usa o gui.pix, como antes */
    f->cw = gui.cw;
    f->ch = gui.ch;
  }
  {
    uint32_t* s = gui.pix;
    uint32_t* d = f->pix;
    __asm__ volatile ("rep movsl" : "+S"(s), "+D"(d), "+c"(n) : : "memory");
  }
}

/* O que o WIN copia para a tela: o quadro mostrado, se ele tem o tamanho
 * atual da janela (logo depois de mudar o tamanho, o gui.pix novo). */
static uint32_t* gui_shown_pix(struct gui_win* w) {
  int g;
  if (!gui_front || !gwins) return w->pix;
  g = (int)(w - gwins);
  if (g < 0 || g >= GUI_MAX) return w->pix;
  if (gui_front[g].pix && gui_front[g].cw == w->cw && gui_front[g].ch == w->ch)
    return gui_front[g].pix;
  return w->pix;
}

/* Vidro fosco (k_gui_transp bit 4): copia o que esta na tela atras dos pixels
 * meio transparentes da janela (o retangulo que os contem) e borra (caixa de
 * raio GV_R, duas vezes: quase gaussiano). gui_blit_win mistura a janela com
 * isso em vez da tela. Coordenadas gv_* no conteudo da janela. */
#define GV_R 14
static uint32_t* gv_a;
static uint32_t* gv_b;
static uint32_t gv_cap;
static int gv_n, gv_x0, gv_y0, gv_w, gv_h;
/* Pixel quase transparente (sombra, a <= 64) mistura com o fundo nitido: so
 * escurece, sem borrar. De 64 a 160 o fundo vai do nitido ao borrado; acima,
 * so o borrado (o vidro). a = opacidade 0..255; o byte alto de sharp fica. */
#define GV_A_LO 64u
#define GV_A_HI 160u
#define GV_T_MIN (255u - GV_A_LO - 1u)   /* transparencia do pixel que ainda borra */
static inline uint32_t gv_ramp(uint32_t sharp, uint32_t blur, uint32_t a) {
  uint32_t k;
  if (a <= GV_A_LO) return sharp;
  if (a >= GV_A_HI) return (sharp & 0xFF000000u) | (blur & 0xFFFFFFu);
  k = (a - GV_A_LO) * 256u / (GV_A_HI - GV_A_LO);
  return (sharp & 0xFF000000u) |
         ((((blur & 0xFF00FFu) * k + (sharp & 0xFF00FFu) * (256u - k)) >> 8) & 0xFF00FFu) |
         ((((blur & 0x00FF00u) * k + (sharp & 0x00FF00u) * (256u - k)) >> 8) & 0x00FF00u);
}

static void gv_blur(const uint32_t* pix, int cw, int left, int top, int x0, int x1, int y0, int y1) {
  int bx0 = x1, bx1 = x0, by0 = y1, by1 = y0, x, y, k;
  uint32_t need;
  for (y = y0; y < y1; y++) {
    const uint32_t* r = pix + y * cw;
    int seen = 0;
    for (x = x0; x < x1; x++) {
      uint32_t t = r[x] >> 24;
      if (t && t <= GV_T_MIN) {
        if (x < bx0) bx0 = x;
        seen = 1;
        break;
      }
    }
    if (!seen) continue;
    for (x = x1 - 1; x >= bx0; x--) {
      uint32_t t = r[x] >> 24;
      if (t && t <= GV_T_MIN) {
        if (x + 1 > bx1) bx1 = x + 1;
        break;
      }
    }
    if (y < by0) by0 = y;
    by1 = y + 1;
  }
  if (bx0 >= bx1 || by0 >= by1) return;
  gv_x0 = bx0;
  gv_y0 = by0;
  gv_w = bx1 - bx0;
  gv_h = by1 - by0;
  need = (uint32_t)gv_w * (uint32_t)gv_h;
  if (need > gv_cap) {
    if (gv_a) kfree(gv_a);
    if (gv_b) kfree(gv_b);
    gv_a = (uint32_t*)kmalloc(need * 4u);
    gv_b = (uint32_t*)kmalloc(need * 4u);
    gv_cap = gv_a && gv_b ? need : 0;
    if (!gv_cap) return;
  }
  for (y = 0; y < gv_h; y++) {
    volatile uint32_t* row = (volatile uint32_t*)gfx_at(left + gv_x0, top + gv_y0 + y);
    uint32_t* d = gv_a + y * gv_w;
    for (x = 0; x < gv_w; x++) d[x] = row[x] & 0xFFFFFFu;
  }
  for (k = 0; k < 2; k++) {
    pg_box(gv_a, gv_b, gv_w, 1, gv_h, gv_w, GV_R);   /* na linha */
    pg_box(gv_b, gv_a, gv_h, gv_w, gv_w, 1, GV_R);   /* na coluna */
  }
  gv_n = 1;
}

static void gui_blit_win(struct gui_win* w) {
  int y, x0, x1, y0, y1;
  int top = w->oy + w->title_h;
  int left = w->ox;
  uint32_t* shown;
  if (!w->pix || w->cw < 1 || w->ch < 1) return;
  shown = gui_shown_pix(w);
  /* A janela pode estar meio fora da tela (arrastada): so copia o pedaco
   * do buffer que cai dentro do quadro. */
  x0 = left < 0 ? -left : 0;
  x1 = left + w->cw > (int)gfx_w ? (int)gfx_w - left : w->cw;
  y0 = top < 0 ? -top : 0;
  y1 = top + w->ch > (int)gfx_h ? (int)gfx_h - top : w->ch;
  if (x0 >= x1 || y0 >= y1) return;
  gv_n = 0;
  if (w->transp == 2 && gfx_bochs) gv_blur(shown, w->cw, left, top, x0, x1, y0, y1);
  for (y = y0; y < y1; y++) {
    uint32_t* src = shown + y * w->cw;
    if (w->transp && gfx_bochs) {
      /* transparente: pula o invisivel, mistura o meio-termo com o quadro
       * (vidro: com o fundo borrado por gv_blur) */
      volatile uint32_t* dst = (volatile uint32_t*)gfx_at(left + x0, y + top);
      int x;
      for (x = x0; x < x1; x++, dst++) {
        uint32_t s = src[x], t = s >> 24, a, d;
        if (t >= 255u) continue;
        if (!t) {
          *dst = s;
          continue;
        }
        a = 255u - t;
        a += a >> 7;                         /* 0..256 */
        d = *dst;
        if (gv_n && y >= gv_y0 && y < gv_y0 + gv_h && x >= gv_x0 && x < gv_x0 + gv_w)
          d = gv_ramp(d, gv_a[(y - gv_y0) * gv_w + (x - gv_x0)], 255u - t);
        *dst = ((((s & 0xFF00FFu) * a + (d & 0xFF00FFu) * (256u - a)) >> 8) & 0xFF00FFu) |
               ((((s & 0x00FF00u) * a + (d & 0x00FF00u) * (256u - a)) >> 8) & 0x00FF00u);
      }
      continue;
    }
    if (gfx_bochs) {
      uint32_t* s = src + x0;
      volatile uint32_t* dst = gfx_offscreen
        ? (volatile uint32_t*)(GFX_RAM + (uint32_t)(y + top) * gfx_w * 4u +
                               (uint32_t)(left + x0) * 4u)
        : (volatile uint32_t*)(gfx_lfb + ((uint32_t)(y + top) + gfx_draw_y0) * gfx_pitch_bytes +
                               (uint32_t)(left + x0) * 4u);
      uint32_t n = (uint32_t)(x1 - x0);
      __asm__ volatile ("rep movsl" : "+S"(s), "+D"(dst), "+c"(n) : : "memory");
    } else {
      int x;
      uint32_t last = 0xFFFFFFFFu, idx = 0;
      for (x = x0; x < x1; x++) {
        uint32_t v = src[x];
        if (w->transp) {
          if ((v >> 24) >= 128u) continue;   /* 256 cores: alfa binario */
          v &= 0xFFFFFFu;
        }
        if (v != last) {
          last = v;
          idx = gui_col(last);
        }
        put_pixel(x + left, y + top, idx);
      }
    }
  }
}

static void gui_blit(void) { gui_blit_win(&gui); }


static void gui_clamp_pos(void) {
  int scale = gui.scale > 0 ? gui.scale : 1;
  int bar = glyph_rows() * scale + (gfx_h >= 400u ? 8 : 2);
  int limit = (int)gfx_h - bar;
  if (gui.ox < 0) gui.ox = 0;
  if (gui.oy < 0) gui.oy = 0;
  if (gui.cw <= (int)gfx_w && gui.ox + gui.cw > (int)gfx_w)
    gui.ox = (int)gfx_w - gui.cw;
  if (gui.title_h + gui.ch <= limit && gui.oy + gui.title_h + gui.ch > limit)
    gui.oy = limit - gui.title_h - gui.ch;
}

/* Arrastar pela barra de titulo: a janela pode sair da tela pela esquerda,
 * pela direita e por baixo. Ficam sempre na tela WIN_KEEP px de barra livre
 * (fora dos botoes, btn_w px na ponta direita) para pegar de volta, e a barra
 * inteira fica entre o topo da tela e a barra de tarefas (bar_h). */
#define WIN_KEEP 40
static void win_keep_title(int* x, int* y, int w, int title_h, int bar_h, int btn_w) {
  int keep_l = WIN_KEEP;           /* saindo pela direita: sobra o comeco */
  int keep_r = WIN_KEEP + btn_w;   /* saindo pela esquerda: botoes + barra livre */
  int ymax = (int)gfx_h - bar_h - title_h;
  if (keep_l > w) keep_l = w;
  if (keep_r > w) keep_r = w;
  if (keep_l > (int)gfx_w) keep_l = (int)gfx_w;
  if (keep_r > (int)gfx_w) keep_r = (int)gfx_w;
  if (*x > (int)gfx_w - keep_l) *x = (int)gfx_w - keep_l;
  if (*x < keep_r - w) *x = keep_r - w;
  if (*y > ymax) *y = ymax;
  if (*y < 0) *y = 0;
}

static void gui_move_to(int x, int y) {
  int scale = gui.scale > 0 ? gui.scale : 1;
  int bar = glyph_rows() * scale + (gfx_h >= 400u ? 8 : 2);
  gui.ox = x - gui.drag_ox;
  gui.oy = y - gui.drag_oy;
  /* sem o WIN so ha o botao de fechar (gui_present) */
  win_keep_title(&gui.ox, &gui.oy, gui.cw, gui.title_h, bar, gui.title_h - 4 + 2);
}

void gui_present(void) {
  int scale, ch, close_s, close_x, ty, xoff;
  uint32_t title_bg = gui_col(0x000080), white = gui_col(0xFFFFFF), btn = gui_col(0xC0C0C0);
  uint32_t edge = gui_col(0x000000);
  /* Thread de programa: so marca a janela dela. Com o mundo no laco do WIN
   * (task_cur < 0) ela cairia no desenho sem WIN, que limpa a tela inteira. */
  if (kt_in_thread()) {
    if (!host_on || !gui_ok()) return;
    gui_front_save();      /* minimizada tambem: o print da BOX e a volta dela usam */
    if (gui.min) return;   /* nada a mostrar ate restaurar */
    win_api_dirty |= 2;
    if (gpu_drv) gfx_dmg_add(gui.ox, gui.oy, gui.cw, gui.title_h + gui.ch);
    return;
  }
  if (host_on && task_cur >= 0) {
    gui_front_save();      /* minimizada tambem: o print da BOX e a volta dela usam */
    if (gui.min) return;   /* nada a mostrar ate restaurar */
    /* 2 = so o conteudo desta janela mudou; qualquer outro "= 1" vence */
    win_api_dirty |= 2;
    if (gpu_drv) gfx_dmg_add(gui.ox, gui.oy, gui.cw, gui.title_h + gui.ch);
    return;
  }
  if (!gui.open || gui_painting) return;
  gui_painting = 1;
  scale = gui.scale > 0 ? gui.scale : 1;
  ch = glyph_rows() * scale;
  close_s = gui.title_h - 4;
  close_x = gui.ox + gui.cw - close_s - 2;
  ty = gui.oy + (gui.title_h - ch) / 2;
  xoff = close_s > FONT_W * scale ? (close_s - FONT_W * scale) / 2 : 0;
  gfx_frame_begin();
  cursor_saved = 0;
  if (chrome_under) chrome_under();
  else gfx_desk_clear();
  fill_rect(gui.ox, gui.oy, gui.cw, gui.title_h, title_bg);
  draw_string_scaled(gui.ox + 4, ty, gui.title, white, title_bg, scale);
  fill_rect(close_x, gui.oy + 2, close_s, close_s, btn);
  draw_string_scaled(close_x + xoff, ty, "x", gui_col(0), btn, scale);
  gui_blit();
  fill_rect(gui.ox, gui.oy, gui.cw, 1, edge);
  fill_rect(gui.ox, gui.oy + gui.title_h + gui.ch - 1, gui.cw, 1, edge);
  fill_rect(gui.ox, gui.oy, 1, gui.title_h + gui.ch, edge);
  fill_rect(gui.ox + gui.cw - 1, gui.oy, 1, gui.title_h + gui.ch, edge);
  if (chrome_over) chrome_over();
  cursor_redraw_at((int)sys_mx, (int)sys_my, sys_cursor_col());
  gfx_frame_end();
  gui_painting = 0;
}

static int gui_key_ext(uint8_t sc) {
  switch (sc) {
    case 0x48: return GUI_KEY_UP;
    case 0x50: return GUI_KEY_DOWN;
    case 0x4B: return GUI_KEY_LEFT;
    case 0x4D: return GUI_KEY_RIGHT;
    case 0x49: return GUI_KEY_PGUP;
    case 0x51: return GUI_KEY_PGDN;
    case 0x47: return GUI_KEY_HOME;
    case 0x4F: return GUI_KEY_END;
    case 0x53: return GUI_KEY_DEL;
  }
  return 0;
}

/* 1 se ha tecla, clique ou fechar esperando. Movimento do rato nao conta, nem
 * o soltar do botao: no duplo clique num link, o soltar do segundo clique
 * ficava na fila e interrompia de novo cada conexao (a pagina parava em 5%). */
int gui_input_pending(void) {
  int k;
  if (!gui_ok()) return 0;
  if (gui.ask_close) return 1;
  for (k = 0; k < gui.qn; k++) {
    int t = gui.qt[(gui.qr + k) % GUI_Q];
    if (t == GUI_EV_KEY || t == GUI_EV_DOWN || t == GUI_EV_CLOSE) return 1;
  }
  return 0;
}

static void gq_push(struct gui_win* w, int type, int x, int y, int key) {
  int i;
  if (!w || !w->open) return;
  if (w->qn >= GUI_Q) {
    w->qr = (w->qr + 1) % GUI_Q;
    w->qn--;
  }
  i = (w->qr + w->qn) % GUI_Q;
  w->qt[i] = type;
  w->qx[i] = x;
  w->qy[i] = y;
  w->qk[i] = key;
  w->qn++;
}

/* on 1: teclado em scancodes e movimento cru (emuladores). on 2: so o
 * movimento do rato (GUI_EV_MOVE) com a janela em foco, o teclado e os
 * cliques seguem normais: realce de menu sob o rato (NOTEPAD). */
int gui_raw_set(int on) {
  if (!gui_ok()) return -1;
  gui.raw = on == 2 ? 2 : on ? 1 : 0;
  gui.raw_btn = 0;
  return 0;
}

int gui_clip_set(int on) {
  if (!gui_ok()) return -1;
  gui.clip = on ? 1 : 0;
  return 0;
}

/* Janela com foco em modo cru, ou -1. teclado 1: so o cru de verdade
 * (k_gui_raw(1)); 0: tambem a de so movimento (k_gui_raw(2)). */
static int gui_raw_focus(int teclado) {
  if (!gwins || gui_focus < 0 || gui_focus >= GUI_MAX) return -1;
  if (!gwins[gui_focus].open || !gwins[gui_focus].raw) return -1;
  if (teclado && gwins[gui_focus].raw != 1) return -1;
  return gui_focus;
}

/* k_gui_cursor: a forma que cada janela de programa quer (0 = seta), valida
 * enquanto o pid for o mesmo. Vale com o mouse na area dela e a janela com
 * foco, ou com um botao apertado que comecou nela (arrasto). */
static uint8_t gwin_seta[GUI_MAX];
static uint32_t gwin_seta_pid[GUI_MAX];
int gui_cursor_set(int n) {
  if (!gui_ok() || gui_ix < 0 || gui_ix >= GUI_MAX) return -1;
  if (n < 0 || n >= SETA_N) n = 0;
  gwin_seta[gui_ix] = (uint8_t)n;
  gwin_seta_pid[gui_ix] = gui.pid;
  return 0;
}
/* k_gui_warp: poe a seta em (x, y) do cliente da janela do programa, que
 * precisa estar com o foco (o SetCursorPos dos jogos com a mira presa: a
 * SDL recentraliza o cursor a cada movimento e le a diferenca). */
int gui_warp_set(int x, int y) {
  if (!gui_ok() || gui_ix != gui_focus || gui.min) return -1;
  if (x < 0 || y < 0 || x >= gui.cw || y >= gui.ch) return -1;
  sys_mouse_place(gui.ox + x, gui.oy + gui.title_h + y);
  win_api_dirty = 1;
  return 0;
}
static int seta_quer(void) {
  int rf = gui_raw_focus(0), rx, ry;
  struct gui_win* g;
  if (rf < 0 || !gwin_seta[rf] || gwin_seta_pid[rf] != gwins[rf].pid) return 0;
  g = &gwins[rf];
  if (g->min) return 0;
  if (g->raw_btn) return gwin_seta[rf];
  rx = (int)sys_mx - g->ox;
  ry = (int)sys_my - (g->oy + g->title_h);
  return rx >= 0 && ry >= 0 && rx < g->cw && ry < g->ch ? gwin_seta[rf] : 0;
}
/* Uma vez por volta do laco do WIN, entre quadros. */
static void seta_bomba(void) {
  int n;
  if (!gfx_live || !vt_win_fg()) return;
  n = seta_quer();
  if (n != cur_n) seta_forma(n);
}

/* Movimento cru: junta com o anterior se os botoes nao mudaram. */
static void gq_push_move(struct gui_win* w, int x, int y, int btn) {
  if (w->qn > 0) {
    int last = (w->qr + w->qn - 1) % GUI_Q;
    if (w->qt[last] == GUI_EV_MOVE && w->qk[last] == btn) {
      w->qx[last] = x;
      w->qy[last] = y;
      return;
    }
  }
  gq_push(w, GUI_EV_MOVE, x, y, btn);
}

/* Injeta uma tecla (ASCII) na janela GUI com foco. Usado pelo httpd, para
 * automatizar testes de digito sem teclado fisico. */
int win_api_key(int ch) {
  if (!gwins || gui_focus < 0 || gui_focus >= GUI_MAX || !gwins[gui_focus].open)
    return -1;
  gq_push(&gwins[gui_focus], GUI_EV_KEY, 0, 0, ch);
  win_api_dirty = 1;
  return 0;
}

/* Ctrl+V numa janela de programa que nao trata a area de transferencia: o
 * texto entra como teclas, aos poucos, porque a fila so tem GUI_Q lugares.
 * Quebras de linha e Tab viram espaco (Enter enviaria o campo no meio). */
static char gpaste[CLIP_MAX];
static int gpaste_n, gpaste_i;
static int gpaste_win = -1;

static void gui_paste_pump(void) {
  struct gui_win* w;
  /* a colagem do botao direito no Command anda junto (uma linha por volta) */
  if (cmd_paste_pump(c_wins)) win_api_dirty = 1;
  if (gpaste_win < 0) return;
  if (!gwins || gpaste_win != gui_focus || !gwins[gpaste_win].open) {
    gpaste_win = -1;
    return;
  }
  w = &gwins[gpaste_win];
  if (w->qn >= GUI_Q - 4) return;
  while (gpaste_i < gpaste_n && w->qn < GUI_Q - 4)
    gq_push(w, GUI_EV_KEY, 0, 0, (unsigned char)gpaste[gpaste_i++]);
  if (gpaste_i >= gpaste_n) gpaste_win = -1;
  win_api_dirty = 1;
}

static void gui_paste_start(int gid) {
  int n = clip_get(gpaste, (int)sizeof(gpaste));
  int k, m = 0;
  while (n > 0 && (gpaste[n - 1] == '\n' || gpaste[n - 1] == '\r')) n--;
  for (k = 0; k < n; k++) {
    unsigned char ch = (unsigned char)gpaste[k];
    if (ch == '\r') continue;
    if (ch == '\n' || ch == '\t') ch = ' ';
    if (ch < 32 || ch == 127) continue;
    gpaste[m++] = (char)ch;
  }
  gpaste_n = m;
  gpaste_i = 0;
  gpaste_win = m > 0 ? gid : -1;
  gui_paste_pump();
}


static void gui_q_push(int type, int x, int y, int key) {
  gq_push(&gui, type, x, y, key);
}

static int gui_q_pop(int* ev) {
  int i;
  if (gui.qn <= 0) return 0;
  i = gui.qr;
  ev[0] = gui.qt[i];
  ev[1] = gui.qx[i];
  ev[2] = gui.qy[i];
  ev[3] = gui.qk[i];
  gui.qr = (gui.qr + 1) % GUI_Q;
  gui.qn--;
  return ev[0];
}

/* 1 se o scancode vira uma tecla para o programa. */
static int gui_key_event(uint8_t data, int* key) {
  if (data == 0xE0) {
    gui.e0 = 1;
    return 0;
  }
  if (data == SCANCODE_LSHIFT || data == SCANCODE_RSHIFT) {
    gui.shift = 1;
    return 0;
  }
  if (data == (SCANCODE_LSHIFT | 0x80) || data == (SCANCODE_RSHIFT | 0x80)) {
    gui.shift = 0;
    return 0;
  }
  if (data & 0x80) {
    gui.e0 = 0;
    return 0;
  }
  {
    int was_e0 = gui.e0;
    int k = (was_e0 || keymap_kp_nav(data)) ? gui_key_ext(data) : 0;
    gui.e0 = 0;
    if (!k) {
      int c = was_e0 ? keymap_ext_char(data) : win_keychar(data);
      k = c;
      if (c == '\n') k = '\r';
    }
    if (!k) return 0;
    *key = k;
    return 1;
  }
}

/* run_row e run_col sao do programa que esta rodando: cada tarefa guarda os seus. */
static void console_detach(struct gui_task* t) {
  if (t && !t->con && run_out) {
    t->con_row = run_row;
    t->con_col = run_col;
  }
  kexp_set_console_hook(0);
  kexp_set_textscr(0);
  run_out = 0;
  cons_cap = 0;
}

/* "PROG > arquivo" no Command: a saida da tarefa vai para buf e o arquivo e
 * gravado quando ela acaba (task_reap). */
#define TASK_REDIR_MAX (256u * 1024u)
struct task_redir {
  char* buf;
  uint32_t len;
  int full, discard;
  char name[DRV_PATH];
};
static void cons_puts(const char* s);

static void task_redir_putc(char c) {
  struct task_redir* r;
  if (!gtasks || task_cur < 0 || c == '\f') return;
  r = gtasks[task_cur].redir;
  if (!r) return;
  if (r->len < TASK_REDIR_MAX) r->buf[r->len++] = c;
  else r->full = 1;
}

/* Fim de uma tarefa com "> arquivo": grava o que ela escreveu. */
static void task_redir_save(struct gui_task* t) {
  struct task_redir* r = t->redir;
  int bad = 0;
  if (!r) return;
  t->redir = 0;
  if (!r->discard && file_save(r->name, r->buf, (int)r->len) < 0) bad = 1;
  serial_puts(bad ? "[visual] redirecao: nao gravou " : "[visual] redirecao gravada: ");
  serial_puts(r->name);
  serial_puts("\n");
  if (t->con && (bad || r->full)) {
    struct cmd_con* save = cons_cap;
    cons_cap = t->con;
    if (r->full) cons_puts("redirecao: saida cortada em 256 KB\n");
    if (bad) {
      cons_puts("redirecao: nao gravou ");
      cons_puts(r->name);
      cons_puts("\n");
    }
    cons_cap = save;
  }
  task_free(r->buf);
  task_free(r);
}

/* Na abertura da tarefa: a linha do Command tinha "> arquivo"? */
static void task_redir_take(struct gui_task* t) {
  struct task_redir* r;
  if (!shell_redir_task.name || shell_redir_task.taken) return;
  r = (struct task_redir*)task_mem(sizeof(struct task_redir));
  if (!r) return;
  r->buf = (char*)task_mem(TASK_REDIR_MAX + 1u);
  if (!r->buf) {
    task_free(r);
    return;
  }
  r->len = 0;
  r->full = 0;
  r->discard = shell_redir_task.discard;
  wm_copy_str(r->name, (int)sizeof(r->name), shell_redir_task.name);
  if (shell_redir_task.append && !r->discard) {
    int had = file_load(r->name, r->buf, (int)TASK_REDIR_MAX + 1);
    if (had > 0) r->len = (uint32_t)(had > (int)TASK_REDIR_MAX ? (int)TASK_REDIR_MAX : had);
  }
  t->redir = r;
  shell_redir_task.taken = 1;
}

static void console_attach(struct gui_task* t) {
  if (!t) return;
  if (t->redir) {
    /* saida para o arquivo; sem tela de texto (como o "> arq" fora do WIN) */
    cons_cap = 0;
    kexp_set_console_hook(task_redir_putc);
  } else if (t->con) {
    cons_cap = t->con;
    kexp_set_console_hook(cons_emit);
    if (t->tty) kexp_set_textscr(&tty_ops);
  } else if (t->tty) {
    /* O Command fechou: a saida se perde e k_getc devolve -1 (fim). */
    cons_cap = 0;
    kexp_set_console_hook(cons_emit);
    kexp_set_textscr(&tty_ops);
  } else if (t->run && t->run->used && t->run->st) {
    run_out = t->run->st;
    run_row = t->con_row;
    run_col = t->con_col;
    kexp_set_console_hook(run_add);
  } else if (t->logout) {
    kexp_set_console_hook(syslog_putc);
  }
}

/* O programa fica parado nesta funcao ate o desktop retomar a tarefa.
 * Sem janela propria, gid fica -1: herdar gui_ix fazia o gui_open dele
 * tomar a janela de outro programa. */
static void gui_yield(int wake) {
  struct gui_task* t;
  /* Thread de programa (outra CPU): nao troca a tarefa do WIN, so cede. */
  if (kt_in_thread()) {
    kt_yield_in_thread();
    return;
  }
  if (task_cur < 0 || !host_on) return;
  t = &gtasks[task_cur];
  /* Trocar de tarefa sem o BKL guarda o pid de quem esta com ele (uma thread
   * de outro programa). Um k_* EXP_NOLOCK que espera no mundo sem pegar o
   * BKL (k_cam_frame ate 26/11) cai aqui: avisa uma vez por programa. */
  if (kt_bkl_depth() == 0) {
    static uint32_t warned;
    if (warned != t->cpu.pid + 1u) {
      warned = t->cpu.pid + 1u;
      serial_puts("[visual] gui_yield sem o BKL: ");
      serial_puts(t->path);
      serial_puts("\n");
    }
  }
  t->wake = wake;
  console_detach(t);
  mod_cpu_save(&t->cpu);
  mod_cpu_load(&host_cpu);
  ctx_switch(&t->rsp, host_rsp);
  console_attach(&gtasks[task_cur]);
}

/* k_yield de uma tarefa do WIN. Logo depois de um k_trygetc vazio (mesmo
 * tick ou o seguinte) e um programa esperando tecla em laco (TOP): cede como
 * WAKE_POLL, e o laco do WIN pode emprestar a CPU0 (hlt) em vez de girar.
 * Quem calcula entre um e outro (mais de 1 ms) continua WAKE_BUSY. */
int gui_coop_pause(void) {
  struct gui_task* t;
  int wake = WAKE_BUSY;
  if (task_cur < 0 || !host_on || kt_in_thread()) return 0;
  t = &gtasks[task_cur];
  if (t->poll_t && (uint32_t)irq_ticks() + 1u - t->poll_t <= 1u) wake = WAKE_POLL;
  t->poll_t = 0;
  gui_yield(wake);
  return 1;
}

/* Espera de futex de uma tarefa do WIN (world_wait no kthread.c): cede como
 * WAKE_WAIT ate *addr != val ou ms passarem. Antes cedia como WAKE_BUSY, e
 * cada processo do WINE (o laco do start() espera o ExitProcess de 20 em
 * 20 ms) contava como "calculando": o laco do WIN nunca chegava ao hlt e a
 * CPU0 ficava em 100% com o Claude parado (~15 W, ~82 C no notebook). */
int gui_coop_wait(volatile int* addr, int val, uint32_t ms) {
  struct gui_task* t;
  if (task_cur < 0 || !host_on || kt_in_thread()) return 0;
  t = &gtasks[task_cur];
  t->poll_t = 0;
  t->wait_addr = addr;
  t->wait_val = val;
  t->wait_until = (uint32_t)irq_ticks() + (ms ? ms : 1u);
  gui_yield(WAKE_WAIT);
  t = &gtasks[task_cur];
  t->wait_addr = 0;
  return 1;
}

/* HANG.LOG (kt_hang_text): onde o WIN estava quando o mundo parou. */
void gui_hang_state(int* tc, int* ho, int* wake, const char** path) {
  *tc = task_cur;
  *ho = host_on;
  if (gtasks && task_cur >= 0 && task_cur < TASK_MAX) {
    *wake = gtasks[task_cur].wake;
    *path = gtasks[task_cur].path;
  }
}

/* WAKE_WAIT pronta: o valor mudou ou o prazo venceu */
static int task_wait_ready(const struct gui_task* t) {
  if (!t->wait_addr) return 1;
  if (*t->wait_addr != t->wait_val) return 1;
  return (int32_t)((uint32_t)irq_ticks() - t->wait_until) >= 0;
}

/* WAKE_WAIT acordada: o valor mudou (alguem chamou o futex_wake), nao foi o
 * prazo. Quem espera assim e a thread principal de um programa esperando as
 * threads dele (Firefox: rede, DNS, cache), e cada volta pelo laco do WIN
 * custava ate uma fatia inteira de outra tarefa: ~8 ms medidos com o
 * PINGPONG.EXE num Command, contra microssegundos fora do WIN (2026-11-26). */
static int task_woken(const struct gui_task* t) {
  return t->used && t->wake == WAKE_WAIT && t->wait_addr && *t->wait_addr != t->wait_val;
}

