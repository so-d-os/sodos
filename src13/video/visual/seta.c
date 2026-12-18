/* visual/seta.c - PS/2 do mouse, seta da RIT (cursor), areas alteradas para o driver de placa.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
static void delay_loop(void) {
  volatile int i;
  for (i = 0; i < 500000; i++) { }
}

/* 1 se o 8042 aceita um byte; 0 se ficou ocupado (~100 ms) ou nao existe.
 * Sem limite, um PC sem 8042 (0x64 = 0xFF) ou com o buffer travado prendia o
 * WIN aqui para sempre, antes de desenhar a tela. */
static int ps2_wait_write(void) {
  uint32_t t0 = net_ms(), spins = 0;
  for (;;) {
    uint8_t st = inb(0x64);
    if (st == 0xFF) return 0;
    if (!(st & 2)) return 1;
    if (net_has_clock() ? (net_ms() - t0) >= 100u : ++spins > 2000000u) return 0;
  }
}

/* 1 se um mouse PS/2 (de verdade ou emulado pelo firmware) respondeu 0xFA ao F4.
 * Sem porta auxiliar (notebooks atuais), o F4 vai ao teclado ou some. */
static int ps2_mouse_init(void) {
  uint32_t t0, spins = 0;
  int ack = 0;
  if (inb(0x64) == 0xFF) return 0;   /* sem controlador */
  if (!ps2_wait_write()) return 0;
  outb(0x64, 0xA8);
  for (volatile int i = 0; i < 10000; i++) { }
  if (!ps2_wait_write()) return 0;
  outb(0x64, 0xD4);
  if (!ps2_wait_write()) return 0;
  outb(0x60, 0xF4);
  t0 = net_ms();
  for (;;) {
    uint8_t st = inb(0x64);
    /* O limite vale tambem com dado pendente: 0xFF ou um buffer que nunca
     * esvazia nao podem segurar o laco. */
    if (net_has_clock() ? (net_ms() - t0) >= 50u : ++spins > 2000000u) break;
    if (st == 0xFF) break;
    if (st & 1) {
      uint8_t b = inb(0x60);
      if ((st & 0x20) && b == 0xFA) ack = 1;
      continue;
    }
    if (ack) break;
  }
  return ack;
}

/* Alguns controladores deixam a porta 1 (teclado) desativada apos comandos ao auxiliar. */
static void ps2_enable_keyboard_port(void) {
  if (!ps2_wait_write()) return;
  outb(0x64, 0xAE);
}

/* Seta do Windows: B = contorno preto, W = miolo branco, espaco = transparente.
 * A ponta (canto superior esquerdo) e o hotspot e pode encostar na borda.
 * O rabinho (linhas de baixo) e torto de proposito: nao "conserte". */
/* Todas as formas tem CUR_W x CUR_H (a seta com espacos a direita); o
 * hotspot (cur_hx, cur_hy) e o ponto do mouse, em pixels da forma. As outras
 * formas o programa pede pelo k_gui_cursor (o WINE: SetCursor), 14/12/26. */
#define CUR_W 17
#define CUR_H 17
#define CUR_SCALE_MAX 2
static const char cur_seta[CUR_H][CUR_W + 1] = {
  "B                ",
  "BB               ",
  "BWB              ",
  "BWWB             ",
  "BWWWB            ",
  "BWWWWB           ",
  "BWWWWWB          ",
  "BWWWWWWB         ",
  "BWWWWWWWB        ",
  "BWWWWWWWWB       ",
  "BWWWWBBBBBB      ",
  "BWWBWB           ",
  "BWB BWB          ",
  "BB   BWB         ",
  "B     BWB        ",
  "       BWB       ",
  "        BB       ",
};
static const char cur_we[CUR_H][CUR_W + 1] = {
  "                 ",
  "                 ",
  "                 ",
  "                 ",
  "    B       B    ",
  "   BWB     BWB   ",
  "  BWWB     BWWB  ",
  " BWWWBBBBBBBWWWB ",
  "BWWWWWWWWWWWWWWWB",
  " BWWWBBBBBBBWWWB ",
  "  BWWB     BWWB  ",
  "   BWB     BWB   ",
  "    B       B    ",
  "                 ",
  "                 ",
  "                 ",
  "                 ",
};
static const char cur_ns[CUR_H][CUR_W + 1] = {
  "        B        ",
  "       BWB       ",
  "      BWWWB      ",
  "     BWWWWWB     ",
  "    BWWWWWWWB    ",
  "     BBBWBBB     ",
  "       BWB       ",
  "       BWB       ",
  "       BWB       ",
  "       BWB       ",
  "       BWB       ",
  "     BBBWBBB     ",
  "    BWWWWWWWB    ",
  "     BWWWWWB     ",
  "      BWWWB      ",
  "       BWB       ",
  "        B        ",
};
static const char cur_nwse[CUR_H][CUR_W + 1] = {
  " BBBBBB          ",
  "BWWWWWWB         ",
  "BWWWWWB          ",
  "BWWWWB           ",
  "BWWWWB           ",
  "BWWBBWB          ",
  "BWB  BWB         ",
  " B    BWB        ",
  "       BWB       ",
  "        BWB    B ",
  "         BWB  BWB",
  "          BWBBWWB",
  "           BWWWWB",
  "           BWWWWB",
  "          BWWWWWB",
  "         BWWWWWWB",
  "          BBBBBB ",
};
static const char cur_nesw[CUR_H][CUR_W + 1] = {
  "          BBBBBB ",
  "         BWWWWWWB",
  "          BWWWWWB",
  "           BWWWWB",
  "           BWWWWB",
  "          BWBBWWB",
  "         BWB  BWB",
  "        BWB    B ",
  "       BWB       ",
  " B    BWB        ",
  "BWB  BWB         ",
  "BWWBBWB          ",
  "BWWWWB           ",
  "BWWWWB           ",
  "BWWWWWB          ",
  "BWWWWWWB         ",
  " BBBBBB          ",
};
static const char cur_tudo[CUR_H][CUR_W + 1] = {
  "        B        ",
  "       BWB       ",
  "      BWWWB      ",
  "     BWWWWWB     ",
  "    BWWWWWWWB    ",
  "   BWBBBWBBBWB   ",
  "  BWWB BWB BWWB  ",
  " BWWWBBBWBBBWWWB ",
  "BWWWWWWWWWWWWWWWB",
  " BWWWBBBWBBBWWWB ",
  "  BWWB BWB BWWB  ",
  "   BWBBBWBBBWB   ",
  "    BWWWWWWWB    ",
  "     BWWWWWB     ",
  "      BWWWB      ",
  "       BWB       ",
  "        B        ",
};
static const char cur_ibeam[CUR_H][CUR_W + 1] = {
  "      BB BB      ",
  "     BWWBWWB     ",
  "      BBWBB      ",
  "       BWB       ",
  "       BWB       ",
  "       BWB       ",
  "       BWB       ",
  "       BWB       ",
  "       BWB       ",
  "       BWB       ",
  "       BWB       ",
  "       BWB       ",
  "       BWB       ",
  "       BWB       ",
  "      BBWBB      ",
  "     BWWBWWB     ",
  "      BB BB      ",
};
/* SETA_NADA: seta escondida sobre a janela (jogo com a mira presa: o WINE
 * pede no SetCursor(NULL)/ShowCursor(FALSE)) */
#define CUR_VAZIA "                 "
static const char cur_nada[CUR_H][CUR_W + 1] = {
  CUR_VAZIA, CUR_VAZIA, CUR_VAZIA, CUR_VAZIA, CUR_VAZIA, CUR_VAZIA, CUR_VAZIA, CUR_VAZIA, CUR_VAZIA,
  CUR_VAZIA, CUR_VAZIA, CUR_VAZIA, CUR_VAZIA, CUR_VAZIA, CUR_VAZIA, CUR_VAZIA, CUR_VAZIA,
};
/* SETA_*: k_gui_cursor; a ordem e a do so.h */
static const struct {
  const char (*rows)[CUR_W + 1];
  int hx, hy;
} cur_formas[] = {
  {cur_seta, 0, 0}, {cur_we, 8, 8}, {cur_ns, 8, 8}, {cur_nwse, 8, 8},
  {cur_nesw, 8, 8}, {cur_tudo, 8, 8}, {cur_ibeam, 8, 8}, {cur_nada, 0, 0},
};
#define SETA_N ((int)(sizeof(cur_formas) / sizeof(cur_formas[0])))
static const char (*cur_row)[CUR_W + 1] = cur_seta; /* a forma na tela */
static int cur_hx, cur_hy, cur_n;
static uint32_t cursor_under[CUR_W * CUR_SCALE_MAX * CUR_H * CUR_SCALE_MAX];
static int cursor_saved;
static int old_mx, old_my, cur_bw, cur_bh;

static int cur_scale(void) {
  return (gfx_h >= 400u) ? 2 : 1;
}

/* ---------------------------------------------------------------------------
 * Cursor da RIT (Raw Input Thread, mais abaixo). Com a RIT ligada no WIN, a
 * seta mora so na pagina visivel e quem a move e a RIT, na CPU dela, assim
 * que o mouse anda: o mundo pode estar desenhando, rodando um programa ou
 * esperando o BKL que a seta nao para. Regras (rc_lk protege tudo):
 * - quadro em montagem (back buffer ou a outra pagina) nao leva a seta;
 *   gfx_copy_back / a troca de pagina a desenham em rit_x,rit_y (rc_shown);
 * - fora de quadro o mundo segue o protocolo de sempre: cursor_restore antes
 *   de desenhar na tela (rc_hidden = 1), cursor_redraw_at depois;
 * - o arrasto rapido (dc_*) compoe a seta ele mesmo (rc_hidden ate o quadro).
 * So com LFB de 32 bits sem driver de placa nem tela estendida; nos outros
 * modos o cursor fica como era (o mundo desenha). SET RITCUR=0 desliga. */
static volatile int rc_lk;
static volatile int rc_hidden;          /* o mundo esta desenhando na tela */
static volatile int rit_run;            /* RIT ligada (dentro do WIN) */
static volatile int rit_cur_on;         /* a RIT move a seta (rc_ok no inicio) */
static volatile int32_t rit_x, rit_y;   /* ponta da seta agora */
static uint32_t rc_draws, rc_busy;
int vt_win_fg(void);                    /* kernel/vt.c: o WIN e a tela visivel */

static uint64_t rc_take(void) {
  uint64_t f;
  __asm__ volatile ("pushfq; popq %0; cli" : "=r"(f) :: "memory");
  while (__atomic_exchange_n(&rc_lk, 1, __ATOMIC_ACQUIRE)) __builtin_ia32_pause();
  return f;
}
static int rc_try(uint64_t* f) {
  __asm__ volatile ("pushfq; popq %0; cli" : "=r"(*f) :: "memory");
  if (!__atomic_exchange_n(&rc_lk, 1, __ATOMIC_ACQUIRE)) return 1;
  if (*f & 0x200) __asm__ volatile ("sti" ::: "memory");
  return 0;
}
static void rc_drop(uint64_t f) {
  __atomic_store_n(&rc_lk, 0, __ATOMIC_RELEASE);
  if (f & 0x200) __asm__ volatile ("sti" ::: "memory");
}

/* A RIT pode desenhar a seta neste modo de video? (com rc_lk) */
static int rc_active(void) {
  if (!(rit_run && rit_cur_on && gfx_live && gfx_bochs && gfx_lfb && gfx_w && gfx_h &&
        !gpu_hwcur && !gfx_wide && vt_win_fg()))
    return 0;
  /* driver de placa (AMDGOP): o back buffer e a tela e o present copia para
   * o LFB; sem ele: back buffer copiado ou pagina dupla do Bochs */
  if (gpu_drv) return gfx_back && !gfx_dbuf;
  return gfx_back || gfx_dbuf;
}

/* Com driver de placa o back buffer nunca tem a seta e e o que a tela
 * mostra: o fundo da seta vem dele (sem copia guardada). */
static int rc_from_back(void) {
  return gpu_drv && gfx_back;
}

/* Pixel da pagina visivel, no formato de put_pixel/get_pixel. */
static volatile uint8_t* rc_px(int x, int y) {
  return gfx_lfb + ((uint32_t)y + gfx_front_y) * gfx_pitch_bytes + (uint32_t)x * 4u;
}
static void rc_put(int x, int y, uint32_t c) {
  volatile uint8_t* p;
  if (x < 0 || y < 0 || (uint32_t)x >= gfx_w || (uint32_t)y >= gfx_h) return;
  p = rc_px(x, y);
  p[0] = (uint8_t)((c >> 16) & 0xFFu);
  p[1] = (uint8_t)((c >> 8) & 0xFFu);
  p[2] = (uint8_t)(c & 0xFFu);
  p[3] = (uint8_t)((c >> 24) & 0xFFu);
}
static uint32_t rc_get(int x, int y) {
  volatile uint8_t* p;
  if (x < 0 || y < 0 || (uint32_t)x >= gfx_w || (uint32_t)y >= gfx_h) return 0;
  p = rc_px(x, y);
  return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | (uint32_t)p[2] | (uint32_t)p[3] << 24;
}

/* Tira a seta da pagina visivel (repoe o que estava embaixo). */
static void rc_restore(void) {
  int k = 0, dy, dx;
  if (!cursor_saved) return;
  if (rc_from_back()) {
    for (dy = 0; dy < cur_bh; dy++) {
      int y = old_my + dy;
      if (y < 0 || (uint32_t)y >= gfx_h) continue;
      for (dx = 0; dx < cur_bw; dx++) {
        int x = old_mx + dx;
        if (x < 0 || (uint32_t)x >= gfx_w) continue;
        *(volatile uint32_t*)rc_px(x, y) = *(const uint32_t*)(gfx_back + ((uint32_t)y * gfx_w + (uint32_t)x) * 4u);
      }
    }
    cursor_saved = 0;
    return;
  }
  for (dy = 0; dy < cur_bh; dy++)
    for (dx = 0; dx < cur_bw; dx++)
      rc_put(old_mx + dx, old_my + dy, cursor_under[k++]);
  cursor_saved = 0;
}

/* Desenha a seta em (mx,my) na pagina visivel, guardando o fundo. */
static void rc_draw(int mx, int my) {
  int scale = cur_scale();
  int bw = CUR_W * scale, bh = CUR_H * scale;
  int k = 0, dy, dx, ry, rx, oy, ox;
  uint32_t black = PIXA(0, 0, 0), white = PIXA(255, 255, 255);
  mx -= cur_hx * scale; /* a caixa comeca antes do ponto do mouse */
  my -= cur_hy * scale;
  if (mx < 0) mx = 0;
  if (my < 0) my = 0;
  if ((uint32_t)mx >= gfx_w) mx = (int)gfx_w - 1;
  if ((uint32_t)my >= gfx_h) my = (int)gfx_h - 1;
  if (mx + bw > (int)gfx_w) bw = (int)gfx_w - mx;
  if (my + bh > (int)gfx_h) bh = (int)gfx_h - my;
  if (bw < 0) bw = 0;
  if (bh < 0) bh = 0;
  old_mx = mx;
  old_my = my;
  cur_bw = bw;
  cur_bh = bh;
  if (!rc_from_back())
    for (dy = 0; dy < bh; dy++)
      for (dx = 0; dx < bw; dx++)
        cursor_under[k++] = rc_get(mx + dx, my + dy);
  for (ry = 0; ry < CUR_H; ry++)
    for (rx = 0; rx < CUR_W; rx++) {
      char c = cur_row[ry][rx];
      if (c == ' ') continue;
      for (oy = 0; oy < scale; oy++)
        for (ox = 0; ox < scale; ox++)
          rc_put(mx + rx * scale + ox, my + ry * scale + oy, c == 'W' ? white : black);
    }
  cursor_saved = 1;
  rc_draws++;
}

/* Quadro novo na tela (copia do back buffer ou troca de pagina): a seta
 * velha sumiu com ele; desenha na posicao de agora. Com rc_lk. */
static void rc_shown(void) {
  cursor_saved = 0;
  if (!rc_hidden) rc_draw((int)rit_x, (int)rit_y);
}

/* Pixel do back buffer (o formato do LFB) <-> o de put_pixel/rc_put: os
 * bytes 0 e 2 trocados. A troca e a propria inversa. */
static uint32_t rc_swap02(uint32_t v) {
  return (v & 0xFF00FF00u) | ((v >> 16) & 0xFFu) | ((v & 0xFFu) << 16);
}

static void rc_movs(volatile uint32_t* dst, const uint32_t* src, uint32_t n) {
  __asm__ volatile ("rep movsl" : "+S"(src), "+D"(dst), "+c"(n) : : "memory");
}

/* A copia do back buffer para a tela pode levar a seta junto (rc_copy_rect)?
 * So com back buffer em RAM, sem pagina dupla nem driver de placa. Com rc_lk. */
static int rc_copy_ok(void) {
  return rc_active() && gfx_back && !gfx_dbuf && !gpu_drv;
}

/* Copia o retangulo [x0,x1) x [y0,y1) do back buffer para a pagina visivel
 * com a seta da RIT ja composta nas linhas dela: cada linha vai para a tela
 * uma vez, pronta, e a seta nunca some (o que sumia era a seta apagada pela
 * copia ate o rc_shown do fim). O fundo da seta sai do proprio back buffer.
 * Com rc_lk e rc_copy_ok(). */
static void rc_copy_rect(int x0, int y0, int x1, int y1) {
  int scale = cur_scale();
  int show = !rc_hidden;
  int nx = 0, ny = 0, bw = 0, bh = 0, keep = 0, r;
  uint32_t white = rc_swap02(PIXA(255, 255, 255)), black = rc_swap02(PIXA(0, 0, 0));
  if (x0 < 0) x0 = 0;
  if (y0 < 0) y0 = 0;
  if (x1 > (int)gfx_w) x1 = (int)gfx_w;
  if (y1 > (int)gfx_h) y1 = (int)gfx_h;
  if (x0 >= x1 || y0 >= y1) return;
  if (show) {
    /* a mesma caixa de rc_draw */
    nx = (int)rit_x - cur_hx * scale;
    ny = (int)rit_y - cur_hy * scale;
    if (nx < 0) nx = 0;
    if (ny < 0) ny = 0;
    if ((uint32_t)nx >= gfx_w) nx = (int)gfx_w - 1;
    if ((uint32_t)ny >= gfx_h) ny = (int)gfx_h - 1;
    bw = CUR_W * scale;
    bh = CUR_H * scale;
    if (nx + bw > (int)gfx_w) bw = (int)gfx_w - nx;
    if (ny + bh > (int)gfx_h) bh = (int)gfx_h - ny;
    if (bw < 0) bw = 0;
    if (bh < 0) bh = 0;
  }
  if (cursor_saved) {
    if (show && nx == old_mx && ny == old_my && bw == cur_bw && bh == cur_bh)
      keep = 1;          /* mesma caixa: fora do retangulo a seta ja esta la */
    else if (old_mx >= x0 && old_my >= y0 && old_mx + cur_bw <= x1 && old_my + cur_bh <= y1)
      cursor_saved = 0;  /* a copia cobre a seta velha inteira */
    else
      rc_restore();
  }
  for (r = y0; r < y1; r++) {
    const uint32_t* src = (const uint32_t*)(gfx_back + (uint32_t)r * gfx_w * 4u);
    volatile uint32_t* dst = (volatile uint32_t*)(gfx_lfb + ((uint32_t)r + gfx_front_y) * gfx_pitch_bytes);
    int a, b, x, dy;
    if (!show || r < ny || r >= ny + bh || nx >= x1 || nx + bw <= x0) {
      rc_movs(dst + x0, src + x0, (uint32_t)(x1 - x0));
      continue;
    }
    a = nx > x0 ? nx : x0;
    b = nx + bw < x1 ? nx + bw : x1;
    dy = r - ny;
    if (a > x0) rc_movs(dst + x0, src + x0, (uint32_t)(a - x0));
    for (x = a; x < b; x++) {
      int dx = x - nx;
      uint32_t bg = src[x];
      char c = cur_row[dy / scale][dx / scale];
      cursor_under[dy * bw + dx] = rc_swap02(bg);
      dst[x] = c == ' ' ? bg : c == 'W' ? white : black;
    }
    if (x1 > b) rc_movs(dst + b, src + b, (uint32_t)(x1 - b));
  }
  if (!show) return;
  if (!keep) {
    /* pedaco da caixa fora do retangulo: o fundo e o que a tela tem */
    int dy, dx;
    for (dy = 0; dy < bh; dy++)
      for (dx = 0; dx < bw; dx++) {
        int x = nx + dx, y = ny + dy;
        char c;
        if (x >= x0 && x < x1 && y >= y0 && y < y1) continue;
        cursor_under[dy * bw + dx] = rc_get(x, y);
        c = cur_row[dy / scale][dx / scale];
        if (c != ' ') rc_put(x, y, c == 'W' ? PIXA(255, 255, 255) : PIXA(0, 0, 0));
      }
  }
  old_mx = nx;
  old_my = ny;
  cur_bw = bw;
  cur_bh = bh;
  cursor_saved = 1;
  rc_draws++;
}

/* 1 se o mundo esta desenhando direto na pagina visivel (fora de quadro). */
static int rc_world_on_front(void) {
  return !gfx_offscreen && gfx_draw_y0 == gfx_front_y;
}

/* Arrasto rapido e saida da tela do WIN: a seta sai e a RIT para de
 * desenhar ate o proximo quadro (cursor_redraw_at). keep = so marca. */
static void rc_hide(int keep) {
  uint64_t f = rc_take();
  if (rc_active()) {
    if (!keep) rc_restore();
    else cursor_saved = 0;
    rc_hidden = 1;
  }
  rc_drop(f);
}

static void cursor_restore(void) {
  int k = 0;
  int dy, dx;
  if (rit_run) {
    uint64_t f = rc_take();
    if (rc_active()) {
      /* em quadro a seta nao esta no back buffer: nada a tirar */
      if (rc_world_on_front()) {
        rc_restore();
        rc_hidden = 1;
      }
      rc_drop(f);
      return;
    }
    rc_drop(f);
  }
  if (!cursor_saved) return;
  for (dy = 0; dy < cur_bh; dy++)
    for (dx = 0; dx < cur_bw; dx++)
      put_pixel(old_mx + dx, old_my + dy, cursor_under[k++]);
  cursor_saved = 0;
}

/* Apaga o cursor na ultima posicao (repoe cursor_under) e desenha-o em (mx,my).
 * Para o rato: restore + redesenho. Para teclado: chamar cursor_restore ANTES de
 * desenhar texto na zona do cursor; depois so cursor_redraw_at (sem restore no inicio). */
static void gfx_hwcur_move(int x, int y);   /* abaixo */

static void cursor_redraw_at(int mx, int my, uint32_t cursor_color) {
  int scale = cur_scale();
  /* cursor da placa (docs/GPU.md, etapa 4): fica fora do quadro */
  if (gpu_hwcur) {
    gfx_hwcur_move(mx, my);
    return;
  }
  int bw = CUR_W * scale;
  int bh = CUR_H * scale;
  int k = 0;
  int dy, dx, ry, rx, oy, ox;
  uint32_t black = gfx_bochs ? PIXA(0, 0, 0) : 0u;
  if (rit_run) {
    uint64_t f = rc_take();
    if (rc_active()) {
      /* a seta vai na posicao da RIT (a de agora, nao a do evento); em
       * quadro, quem desenha e gfx_copy_back / a troca de pagina */
      if (rc_world_on_front()) {
        rc_restore();
        rc_hidden = 0;
        rc_draw((int)rit_x, (int)rit_y);
      } else {
        rc_hidden = 0;
      }
      rc_drop(f);
      return;
    }
    rc_drop(f);
  }
  uint32_t white = gfx_bochs ? PIXA(255, 255, 255) : 15u;
  (void)cursor_color;
  mx -= cur_hx * scale;
  my -= cur_hy * scale;
  if (mx < 0) mx = 0;
  if (my < 0) my = 0;
  if ((uint32_t)mx >= gfx_w) mx = (int)gfx_w - 1;
  if ((uint32_t)my >= gfx_h) my = (int)gfx_h - 1;
  if (mx + bw > (int)gfx_w) bw = (int)gfx_w - mx;
  if (my + bh > (int)gfx_h) bh = (int)gfx_h - my;
  if (bw < 0) bw = 0;
  if (bh < 0) bh = 0;
  old_mx = mx;
  old_my = my;
  cur_bw = bw;
  cur_bh = bh;
  for (dy = 0; dy < bh; dy++)
    for (dx = 0; dx < bw; dx++)
      cursor_under[k++] = get_pixel(mx + dx, my + dy);
  for (ry = 0; ry < CUR_H; ry++) {
    for (rx = 0; rx < CUR_W; rx++) {
      char c = cur_row[ry][rx];
      uint32_t col;
      if (c == ' ') continue;
      col = (c == 'W') ? white : black;
      for (oy = 0; oy < scale; oy++)
        for (ox = 0; ox < scale; ox++)
          put_pixel(mx + rx * scale + ox, my + ry * scale + oy, col);
    }
  }
  cursor_saved = 1;
}

/* ---------------------------------------------------------------------------
 * Areas alteradas para o driver de placa (docs/GPU.md, etapa 3). So sao
 * gravadas com driver ativo; sem ele nada aqui roda alem dos testes listados
 * na tabela de custo. Com driver, gfx_offscreen fica 1 entre os quadros: o
 * back buffer e a tela, e o que se desenha fora de um quadro (cursor,
 * arrasto) vai para ele e e apresentado so naquele retangulo.
 * ------------------------------------------------------------------------- */
#define GFX_DMG_MAX 10
static struct gpu_rect gfx_dmg[GFX_DMG_MAX];
static int gfx_dmg_n, gfx_dmg_over;
/* 1 = o quadro em montagem so mudou nas areas de gfx_dmg (need_draw == 2) */
static int gfx_frame_dmg;
/* cursor na tela pela ultima apresentacao */
static struct gpu_rect gfx_cur_shown;

static void gfx_dmg_add(int x, int y, int w, int h) {
  if (x < 0) {
    w += x;
    x = 0;
  }
  if (y < 0) {
    h += y;
    y = 0;
  }
  if (x + w > (int)gfx_w) w = (int)gfx_w - x;
  if (y + h > (int)gfx_h) h = (int)gfx_h - y;
  if (w <= 0 || h <= 0) return;
  if (gfx_dmg_n >= GFX_DMG_MAX) {
    gfx_dmg_over = 1;
    return;
  }
  gfx_dmg[gfx_dmg_n].x = x;
  gfx_dmg[gfx_dmg_n].y = y;
  gfx_dmg[gfx_dmg_n].w = w;
  gfx_dmg[gfx_dmg_n].h = h;
  gfx_dmg_n++;
}

