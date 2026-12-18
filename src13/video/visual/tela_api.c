/* visual/tela_api.c - captura da tela (k_win_shot), GPU, seta de hardware, API do mouse, fonte do VGA.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---------- captura da tela (k_win_shot: RECVID) ----------
 * O back buffer nem sempre e a tela: no meio da montagem de um quadro uma
 * janela de tras pode estar desenhada inteira, por cima das da frente, ate o
 * WIN as redesenhar. O k_win_shot lia o back buffer na hora e o RECVID
 * gravava esses estados (02/12/26: Commands e o Explorer de tras aparecendo e
 * sumindo por cima do Claude). Agora cada apresentacao copia o que foi
 * mostrado (as areas apresentadas, dentro do retangulo pedido) para shot_buf,
 * e o k_win_shot le dali: so quadros que foram para a tela. */
static struct {
  int x, y, w, h;
  uint32_t* buf;        /* w * h, 0x00RRGGBB como o back buffer */
  uint32_t t_req;       /* ultimo k_win_shot (irq_ticks) */
  int valid;            /* buf tem um quadro apresentado inteiro */
} shot;

static void shot_rows(int x0, int y0, int x1, int y1) {
  int y;
  if (x0 < shot.x) x0 = shot.x;
  if (y0 < shot.y) y0 = shot.y;
  if (x1 > shot.x + shot.w) x1 = shot.x + shot.w;
  if (y1 > shot.y + shot.h) y1 = shot.y + shot.h;
  if (x1 > (int)gfx_w) x1 = (int)gfx_w;
  if (y1 > (int)gfx_h) y1 = (int)gfx_h;
  for (y = y0; y < y1 && x0 < x1; y++) {
    const uint32_t* src = (const uint32_t*)(const void*)gfx_back + (uint32_t)y * gfx_w + (uint32_t)x0;
    uint32_t* dst = shot.buf + (uint32_t)(y - shot.y) * (uint32_t)shot.w + (uint32_t)(x0 - shot.x);
    uint32_t n = (uint32_t)(x1 - x0);
    __asm__ volatile ("rep movsl" : "+S"(src), "+D"(dst), "+c"(n) : : "memory");
  }
}

/* Na apresentacao: r/n = as areas mostradas (0 = a tela inteira). */
static void shot_sync(const struct gpu_rect* r, int n) {
  int i;
  if (!shot.buf) return;
  if ((uint32_t)irq_ticks() - shot.t_req > 5000u) {   /* ninguem mais captura */
    ufree(shot.buf);
    shot.buf = 0;
    shot.valid = 0;
    return;
  }
  if (!gfx_back) return;
  if (!r || n <= 0 || !shot.valid) {
    shot_rows(shot.x, shot.y, shot.x + shot.w, shot.y + shot.h);
    shot.valid = 1;
    return;
  }
  for (i = 0; i < n; i++) shot_rows(r[i].x, r[i].y, r[i].x + r[i].w, r[i].y + r[i].h);
}

/* Mostra o back buffer pela placa; se o driver cair, pela CPU. */
static int win_api_dirty;   /* definida mais abaixo */

static void sup_apos_present(const struct gpu_rect* r, int n);   /* J2, mais abaixo */
#define SUP_PRES 64
static int sup_corta(const struct gpu_rect* r, int n, struct gpu_rect* o);

static void gfx_gpu_show(const struct gpu_rect* r, int n) {
  int rc;
  struct gpu_rect rr[SUP_PRES];
  int nr;
  shot_sync(r, n);
  /* J2: o que a placa vai copiar de um BO nao sai do back buffer (la esta o
   * conteudo velho da RAM: piscaria ate a copia chegar) */
  nr = sup_corta(r, n, rr);
  if (nr < 0) rc = gpu_present(r, n);
  else rc = nr ? gpu_present(rr, nr) : 0;
  if (rc == 0) sup_apos_present(r, n);
  if (rc == 0 && rit_run) {
    /* o present pos o back buffer (sem a seta) por cima: a seta da RIT volta */
    uint64_t f = rc_take();
    if (rc_active()) {
      rc_restore();
      if (!rc_hidden) rc_draw((int)rit_x, (int)rit_y);
    }
    rc_drop(f);
  }
  if (rc != 0) {
    if (gfx_wide) {
      /* o fini do driver ja voltou o fb do GOP; o proximo quadro e inteiro */
      gfx_buf_init();
      win_api_dirty = 1;
      return;
    }
    gfx_copy_back();
    gfx_offscreen = 0;
  }
}

static void gfx_cur_mark(void) {
  gfx_cur_shown.x = old_mx;
  gfx_cur_shown.y = old_my;
  gfx_cur_shown.w = cursor_saved ? cur_bw : 0;
  gfx_cur_shown.h = cursor_saved ? cur_bh : 0;
}

static void gfx_gpu_frame(void) {
  const struct gpu_rect* r = 0;
  int n = 0;
  if (gfx_frame_dmg && !gfx_dmg_over && gfx_dmg_n > 0) {
    /* o quadro redesenha o cursor onde o mouse esta: as duas posicoes */
    gfx_dmg_add(gfx_cur_shown.x, gfx_cur_shown.y, gfx_cur_shown.w, gfx_cur_shown.h);
    if (cursor_saved) gfx_dmg_add(old_mx, old_my, cur_bw, cur_bh);
    if (!gfx_dmg_over) {
      r = gfx_dmg;
      n = gfx_dmg_n;
    }
  }
  gfx_cur_mark();
  gfx_dmg_n = 0;
  gfx_dmg_over = 0;
  gfx_frame_dmg = 0;
  gfx_gpu_show(r, n);
}

/* definidas mais abaixo (posicao do mouse e pedido de redesenho do WIN) */
static int32_t sys_mx, sys_my;
static int win_api_dirty;

/* Cursor da placa: so a posicao. Se o driver cair, o quadro volta a CPU e o
 * proximo quadro inteiro ja desenha o cursor por software. */
static void gfx_hwcur_move(int x, int y) {
  if (gpu_cursor_move(x, y) != 0) {
    if (gfx_wide) {
      gfx_buf_init();
      win_api_dirty = 1;
      return;
    }
    gfx_copy_back();
    gfx_offscreen = 0;
    win_api_dirty = 1;
  }
}

/* Entrega a forma da seta (cur_row, na escala da tela) ao driver. */
static int gfx_hwcur_img(void) {
  int scale = cur_scale(), w = CUR_W * scale, h = CUR_H * scale, x, y;
  uint32_t* img;
  if (!gpu_drv || !(gpu_drv->caps & GPU_CAP_CURSOR) || w > 64 || h > 64) return 0;
  img = (uint32_t*)umalloc_owned((uint32_t)(w * h) * 4u, 0);
  if (!img) return 0;
  for (y = 0; y < h; y++)
    for (x = 0; x < w; x++) {
      char c = cur_row[y / scale][x / scale];
      img[y * w + x] = c == 'W' ? 0xFFFFFFFFu : c == 'B' ? 0xFF000000u : 0u;
    }
  gpu_cursor_set(img, w, h, cur_hx * scale, cur_hy * scale);
  ufree(img);
  return 1;
}
static void gfx_hwcur_on(void) {
  if (!gfx_hwcur_img()) return;
  if (gpu_hwcur) {
    /* a seta saiu do quadro: o proximo quadro inteiro vem sem ela */
    cursor_saved = 0;
    gfx_cur_shown.w = gfx_cur_shown.h = 0;
    gfx_hwcur_move((int)sys_mx, (int)sys_my);
    win_api_dirty = 1;
  }
}

static void cursor_draw(int mx, int my, uint32_t cursor_color) {
  struct gpu_rect r[2];
  if (gpu_hwcur) {
    gfx_hwcur_move(mx, my);
    return;
  }
  cursor_restore();
  cursor_redraw_at(mx, my, cursor_color);
  /* com driver o cursor foi para o back buffer: mostra so as duas caixas */
  if (gpu_drv && gfx_offscreen) {
    r[0] = gfx_cur_shown;
    gfx_cur_mark();
    r[1] = gfx_cur_shown;
    gfx_gpu_show(r[0].w > 0 ? r : r + 1, r[0].w > 0 ? 2 : 1);
  }
}

/* Troca a forma da seta na tela (SETA_*). A caixa guardada (fundo) nao
 * depende da forma: tira a velha e desenha a nova no mesmo lugar. */
static void seta_forma(int n) {
  uint64_t f;
  if (n < 0 || n >= SETA_N) n = 0;
  if (n == cur_n) return;
  if (gpu_hwcur) {
    cur_row = cur_formas[n].rows;
    cur_hx = cur_formas[n].hx;
    cur_hy = cur_formas[n].hy;
    cur_n = n;
    gfx_hwcur_img();
    gfx_hwcur_move((int)sys_mx, (int)sys_my);
    return;
  }
  f = rc_take();
  if (rit_run && rc_active()) {
    rc_restore();
    cur_row = cur_formas[n].rows;
    cur_hx = cur_formas[n].hx;
    cur_hy = cur_formas[n].hy;
    cur_n = n;
    if (!rc_hidden) rc_draw((int)rit_x, (int)rit_y);
    rc_drop(f);
    return;
  }
  rc_drop(f);
  if (cursor_saved) cursor_restore();
  cur_row = cur_formas[n].rows;
  cur_hx = cur_formas[n].hx;
  cur_hy = cur_formas[n].hy;
  cur_n = n;
  cursor_draw((int)sys_mx, (int)sys_my, 0);
}

/* Uma so posicao para o desktop e para a janela canvas (navegador). */
static int32_t sys_mx = -1, sys_my = -1;

/* A ponta da seta pode ir ate o ultimo pixel. O desenho que sair da tela e cortado. */
static void sys_mouse_set(int32_t x, int32_t y) {
  if (x < 0) x = 0;
  if (y < 0) y = 0;
  if (gfx_w > 0 && x >= (int32_t)gfx_w) x = (int32_t)gfx_w - 1;
  if (gfx_h > 0 && y >= (int32_t)gfx_h) y = (int32_t)gfx_h - 1;
  sys_mx = x;
  sys_my = y;
}
/* O mundo pondo o ponteiro num lugar (mouse_api, centralizar): a RIT segue
 * dali. Os eventos da propria RIT entram por sys_mouse_set. */
static void sys_mouse_place(int32_t x, int32_t y) {
  sys_mouse_set(x, y);
  if (rit_run) {
    rit_x = sys_mx;
    rit_y = sys_my;
  }
}

static void sys_mouse_init(void) {
  if (sys_mx >= 0) {
    sys_mouse_place(sys_mx, sys_my);
    return;
  }
  sys_mouse_place((int32_t)(gfx_w / 2u), (int32_t)(gfx_h / 2u));
}

/* Mouse pela API e pelo comando MOUSE: uma fila de pacotes (posicao e
 * estado dos botoes: bit 0 esquerdo, 1 direito, 2 meio), um por volta do
 * laco do WIN, para cada aperto e cada soltar virarem evento no lugar certo
 * mesmo com varios pedidos seguidos (um BAT). O ultimo estado dos botoes
 * vale para o proximo: MOUSE DESCE, MOUSE x y, MOUSE SOBE arrasta. */
#define API_BQ 32
static uint8_t api_bq[API_BQ];
static int32_t api_qx[API_BQ], api_qy[API_BQ];
static volatile uint32_t api_bh, api_bt;
static uint8_t api_last;        /* botoes do ultimo pacote posto na fila */
static int32_t api_lx, api_ly;  /* posicao do ultimo pacote posto na fila */

int mouse_api_seq(int x, int y, int move, const uint8_t* btn, int n) {
  int i, k = n > 0 ? n : 1;
  uint32_t h = api_bh;
  if ((uint32_t)k > API_BQ - (h - api_bt)) return -1;
  if (h == api_bt) {            /* fila vazia: parte de onde o cursor esta */
    api_lx = sys_mx;
    api_ly = sys_my;
  }
  if (move) {
    if (h == api_bt) sys_mouse_place(x, y); /* MOUSE POS ja mostra o lugar novo */
    api_lx = x;
    api_ly = y;
  }
  for (i = 0; i < k; i++) {
    if (n > 0) api_last = btn[i];
    api_bq[(h + (uint32_t)i) % API_BQ] = api_last;
    api_qx[(h + (uint32_t)i) % API_BQ] = api_lx;
    api_qy[(h + (uint32_t)i) % API_BQ] = api_ly;
  }
  __atomic_store_n(&api_bh, h + (uint32_t)k, __ATOMIC_RELEASE);
  win_api_dirty = 1;
  return 0;
}

void mouse_api(int x, int y, int click) {
  static const uint8_t c[2] = {1, 0};
  mouse_api_seq(x, y, 1, c, click ? 2 : 0);
}

int mouse_api_busy(void) {
  return (int)(api_bh - api_bt);
}

void mouse_api_pos(int* x, int* y) {
  if (x) *x = sys_mx < 0 ? 0 : (int)sys_mx;
  if (y) *y = sys_my < 0 ? 0 : (int)sys_my;
}

/* A seta agora, para quem grava a tela (RECVID, k_win_seta): o k_win_shot
 * le o back buffer, que nunca tem a seta. v[0..6] = x, y (o ponto do mouse
 * na tela estendida), hx, hy (o ponto dentro da forma), largura e altura da
 * forma, escala (cada pixel da forma vira escala x escala na tela). forma:
 * largura * altura caracteres, linha a linha: 'B' preto, 'W' branco, ' '
 * transparente (max menor que isso: so v). -1 = o WIN nao esta na tela. */
int win_seta_api(int* v, char* forma, int max) {
  const char (*rows)[CUR_W + 1] = cur_row;
  int ry, rx;
  if (!v || !gfx_live || sys_mx < 0) return -1;
  v[0] = (int)sys_mx;
  v[1] = (int)sys_my;
  v[2] = cur_hx;
  v[3] = cur_hy;
  v[4] = CUR_W;
  v[5] = CUR_H;
  v[6] = cur_scale();
  if (forma && max >= CUR_W * CUR_H)
    for (ry = 0; ry < CUR_H; ry++)
      for (rx = 0; rx < CUR_W; rx++) forma[ry * CUR_W + rx] = rows[ry][rx];
  return 0;
}

int win_screen_size(int* w, int* h) {
  /* Uma tela do DOS rodando ao fundo do WIN nao esta no WIN. */
  if (!gfx_live || !gfx_w || !gfx_h || vt_bg()) return 0;
  if (w) *w = (int)gfx_w;
  if (h) *h = (int)gfx_h;
  return 1;
}

/* PRTSC: o WIN e a tela que se ve agora, mesmo pedido de outra tela (PONTE,
 * HTTP numa tela do DOS ao fundo). O win_screen_size responde pela tela de
 * quem chama: de uma tela do DOS ao fundo dizia "sem WIN" e o print falhava. */
int win_shown_size(int* w, int* h) {
  if (!gfx_live || !gfx_w || !gfx_h || !vt_win_fg()) return 0;
  if (w) *w = (int)gfx_w;
  if (h) *h = (int)gfx_h;
  return 1;
}

/* Tela principal (a primeira, com a tela estendida): o que o Windows chama de
 * SM_CXSCREEN. Programas do Windows dimensionam e centralizam a janela por ela;
 * com 3840 o Claude (Electron) nao abria janela no PC de duas telas. */
int win_primary_size(int* w, int* h) {
  if (!win_screen_size(w, h)) return 0;
  if (gfx_wide && gfx_wide_x2 && w) *w = (int)gfx_wide_x2;
  return 1;
}

/* vga_bios_font e a fonte em uso: a saida do modo grafico e o fbcon leem dela. */
const uint8_t* vga_font_glyph(int ch) {
  return vga_bios_font_ok ? &vga_bios_font[ch * 32] : font8x16_cp850[ch];
}

/* A saida da plane 2 sublinha o cursor: k_cursor pode te-lo escondido. */
static void vga_font_load(int ch) {
  volatile uint8_t* vga = (volatile uint8_t*)0xA0000;
  uint8_t start;
  int i;
  if (!vga_legacy() || gfx_live) return;
  outb(0x3D4, 0x0A);
  start = inb(0x3D5);
  if (ch < 0) {
    vga_restore_bios_font();
  } else {
    vga_font_plane_enter();
    for (i = 0; i < 16; i++) vga[ch * 32 + i] = vga_bios_font[ch * 32 + i];
    vga_font_plane_leave();
  }
  outb(0x3D4, 0x0A);
  outb(0x3D5, start);
}

/* Modo do controlador de atributos, como em vga_mode_text. O fbcon sempre usa
 * o fundo claro: nada a fazer no UEFI. */
static int text_blink = 1;

int vga_text_blink_get(void) { return text_blink; }

void vga_text_blink(int on) {
  if (!vga_legacy() || gfx_live) return;
  text_blink = on ? 1 : 0;
  (void)inb(0x3DA);
  outb(0x3C0, 0x30);
  outb(0x3C0, on ? 0x0C : 0x04);
}

int vga_font_get(int ch, uint8_t* glyph) {
  const uint8_t* g;
  int i;
  if (ch < 0 || ch > 255 || !glyph) return -1;
  g = vga_font_glyph(ch);
  for (i = 0; i < 16; i++) glyph[i] = g[i];
  return 0;
}

int vga_font_set(int ch, const uint8_t* glyph) {
  int i;
  if (ch < 0 || ch > 255 || !glyph || gfx_live || !vga_bios_font_ok) return -1;
  for (i = 0; i < 16; i++) vga_bios_font[ch * 32 + i] = glyph[i];
  vga_font_load(ch);
  fbcon_font_changed(ch);
  return 0;
}

void vga_font_reset(void) {
  font_load_builtin();
  vga_font_load(-1);
  fbcon_font_changed(-1);
}

/* Uma linha BGR (BMP), y a partir do topo. max e em pixels. */
static void sup_shot_linha(int y, uint8_t* dst, int n);   /* J2: VRAM no print, abaixo */

int win_screen_bgr(int y, uint8_t* dst, int max) {
  int x, n;
  uint8_t* dst0 = dst;
  if (!gfx_live || !dst || y < 0 || (uint32_t)y >= gfx_h) return -1;
  n = (int)gfx_w;
  if (n > max) n = max;
  for (x = 0; x < n; x++) {
    const uint8_t* p;
    if (gfx_bochs) {
      if (gfx_dbuf && gfx_lfb)
        p = (const uint8_t*)(gfx_lfb + ((uint32_t)y + gfx_front_y) * gfx_pitch_bytes + (uint32_t)x * 4u);
      else if (gfx_back)
        p = gfx_back + ((uint32_t)y * gfx_w + (uint32_t)x) * 4u;
      else if (gfx_lfb)
        p = (const uint8_t*)(gfx_lfb + (uint32_t)y * gfx_pitch_bytes + (uint32_t)x * 4u);
      else
        return -1;
      dst[0] = p[0];
      dst[1] = p[1];
      dst[2] = p[2];
    } else {
      uint8_t ix = fb13[(uint32_t)y * gfx_w + (uint32_t)x];
      uint8_t r, g, b;
      outb(0x3C7, ix);
      r = (uint8_t)(inb(0x3C9) << 2);
      g = (uint8_t)(inb(0x3C9) << 2);
      b = (uint8_t)(inb(0x3C9) << 2);
      dst[0] = b;
      dst[1] = g;
      dst[2] = r;
    }
    dst += 3;
  }
  if (gfx_bochs) sup_shot_linha(y, dst0, n);
  return n;
}

/* amarelo, igual a bolinha do desktop */
static uint32_t sys_cursor_col(void) {
  return gfx_bochs ? PIXA(255, 255, 0) : 14u;
}

