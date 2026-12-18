/* visual/fonte.c - fonte TrueType dos titulos e rotulos, letras do VGA.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---------------------------------------------------------------------------
 * Fonte TrueType dos titulos de janela e dos rotulos do desktop (wfont.c).
 * Ao abrir o WIN procura \SODOS\FONTS em D:, U: e nas outras unidades
 * montadas; sem o arquivo (ou em 8 bits) fica a fonte de bitmap de sempre.
 * ------------------------------------------------------------------------- */
#define WF_PX_BIG   16   /* tela >= 400 linhas (escala 2 da fonte de bitmap) */
#define WF_PX_SMALL 9
static const char* const wf_files[] = { "INTER.TTF", "ROBOTO.TTF", "NOTOSANS.TTF" };
static int wf_tried_px;   /* tamanho ja procurado: nao rele o disco a cada WIN */

static void* wf_alloc(uint32_t n) { return umalloc_top(n); }
static void wf_release(void* p) { ufree(p); }

static int wf_on(void) { return gfx_bochs && wfont_ready(); }

/* A mesma fonte em tamanho menor: o nome das BOX e os numeros delas na barra */
#define WF_PX_BOX 13
static struct wfont_face* wf_box;

static void wf_box_init(const uint8_t* ttf, int sz, int scale) {
  if (!wf_box) {
    unsigned i, n = wfont_face_size();
    wf_box = (struct wfont_face*)umalloc_top(n);
    if (!wf_box) return;
    for (i = 0; i < n; i++) ((uint8_t*)wf_box)[i] = 0;
  }
  (void)wfont_face_build(wf_box, ttf, sz, scale > 1 ? WF_PX_BOX : WF_PX_SMALL, wf_alloc,
                         wf_release);
}

static int wf_box_on(void) { return gfx_bochs && wf_box && wfont_face_height(wf_box) > 0; }

static void wf_init(int scale) {
  static const char order[] = "DUCEFGHIJKLMNOPQRSTVWXYZ";
  int want = scale > 1 ? WF_PX_BIG : WF_PX_SMALL;
  int d, f;
  if (!gfx_bochs || !um_ready()) return;
  if (wfont_ready() && wfont_px() == want) return;
  if (wf_tried_px == want) return;
  wf_tried_px = want;
  for (d = 0; order[d]; d++) {
    if (order[d] != 'U' && !drives_is_mounted(order[d])) continue;
    for (f = 0; f < (int)(sizeof(wf_files) / sizeof(wf_files[0])); f++) {
      static const char dir[] = "X:\\SODOS\\FONTS\\";
      char path[40];
      int i = 0, j, sz, rc;
      uint8_t* buf;
      for (j = 0; dir[j]; j++) path[i++] = dir[j];
      for (j = 0; wf_files[f][j]; j++) path[i++] = wf_files[f][j];
      path[i] = 0;
      path[0] = order[d];
      sz = file_size(path);
      if (sz < 1024 || sz > 8 * 1024 * 1024) continue;
      buf = (uint8_t*)umalloc_owned((uint32_t)sz + 1, 0);
      if (!buf) return;
      rc = file_load(path, (char*)buf, sz + 1) == sz
             ? wfont_build(buf, sz, want, wf_alloc, wf_release) : -9;
      if (rc == 0) wf_box_init(buf, sz, scale);
      ufree(buf);
      serial_puts("[wfont] ");
      serial_puts(path);
      serial_puts(rc == 0 ? " ok\n" : " falhou\n");
      if (rc == 0) return;
    }
  }
  serial_puts("[wfont] sem \\SODOS\\FONTS: titulos com a fonte de bitmap\n");
}

/* Texto com a fonte TrueType por cima do que ja esta na tela (cor PIXA, como
 * fill_rect). (x,y) = canto de cima da linha; nenhuma letra passa de x_lim
 * (0 = sem limite). Devolve a largura desenhada. */
static int wf_text_f(const struct wfont_face* f, int x, int y, const char* s, uint32_t color,
                     int x_lim) {
  uint32_t c = pix32(color);
  uint32_t cr = (c >> 16) & 0xFFu, cg = (c >> 8) & 0xFFu, cb = c & 0xFFu;
  int pen = x * 256, base = y + (f ? wfont_face_ascent(f) : wfont_ascent());
  int xr = (int)gfx_w;
  if (x_lim > 0 && x_lim < xr) xr = x_lim;
  for (; *s; s++) {
    const struct wfont_glyph* g =
        f ? wfont_face_glyph(f, (unsigned char)*s) : wfont_glyph((unsigned char)*s);
    int gx = ((pen + 128) >> 8) + g->left, gy = base - g->top, i, j;
    if (x_lim > 0 && ((pen + g->adv + 128) >> 8) > x_lim) break;
    for (j = 0; g->a && j < g->h; j++) {
      int yy = gy + j;
      volatile uint32_t* row;
      const uint8_t* al = g->a + j * g->w;
      if (yy < 0 || yy >= (int)gfx_h) continue;
      row = (volatile uint32_t*)gfx_at(0, yy);
      for (i = 0; i < g->w; i++) {
        int xx = gx + i;
        uint32_t a = al[i], na, d;
        if (!a || xx < 0 || xx >= xr) continue;
        if (a == 255) {
          row[xx] = c;
          continue;
        }
        na = 255u - a;
        d = row[xx];
        row[xx] = (c & 0xFF000000u) |
                  (((cr * a + ((d >> 16) & 0xFFu) * na + 127u) / 255u) << 16) |
                  (((cg * a + ((d >> 8) & 0xFFu) * na + 127u) / 255u) << 8) |
                  ((cb * a + (d & 0xFFu) * na + 127u) / 255u);
      }
    }
    pen += g->adv;
  }
  return ((pen + 128) >> 8) - x;
}

static int wf_text(int x, int y, const char* s, uint32_t color, int x_lim) {
  return wf_text_f(0, x, y, s, color, x_lim);
}

static void draw_char_font(int px, int py, char c, uint32_t fg, uint32_t bg) {
  draw_char_scaled(px, py, c, fg, bg, 1);
}

static void draw_string_font(int px, int py, const char* s, uint32_t fg, uint32_t bg) {
  int step = FONT_W;
  while (*s) {
    draw_char_font(px, py, *s++, fg, bg);
    px += step;
  }
}

static void draw_string_scaled(int px, int py, const char* s, uint32_t fg, uint32_t bg, int scale) {
  if (scale < 1) scale = 1;
  while (*s) {
    draw_char_scaled(px, py, *s++, fg, bg, scale);
    px += FONT_W * scale;
  }
}

