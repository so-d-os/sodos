/* visual/alttab.c - Alt+Tab, chamadas do WINTAB.EXE, ordem z.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---------------------------------------------------------------------------
 * Alt+Tab. O WIN so guarda o pedido e as miniaturas; quem mostra a pilha e
 * escolhe e o WINTAB.EXE (\SODOS), que so roda enquanto o Alt esta apertado.
 * Ao apertar, cada janela e desenhada sozinha no quadro e reduzida para uma
 * miniatura (a de tras aparece inteira, sem o que a cobre); o quadro inteiro
 * sai de novo logo depois. Sem o WINTAB.EXE, Alt+Tab so passa para a proxima.
 * O primeiro Alt+Tab carrega o WINTAB.EXE; depois ele fica na memoria, parado
 * em k_alttab_wait (sem CPU), e os seguintes so o acordam (at_seq).
 * ------------------------------------------------------------------------- */
#define AT_MAX (WM_MAX + GUI_MAX)
#define AT_TW 360
#define AT_TH 240
#define AT_GUI 1000 /* id de janela de programa: AT_GUI + indice em gwins */

struct at_shot {
  int id;
  int x, y, w, h;
  int tw, th;
  char title[64];
  uint32_t* pix; /* 0xRRGGBB, tw x th */
};

static struct at_shot at_list[AT_MAX];
static int at_n;
static int at_on;        /* Alt+Tab em curso */
static int at_req;       /* o laco do WIN tira as miniaturas e chama o WINTAB */
static int at_tabs;      /* Tabs desde o Alt (Shift+Tab desconta) */
static int at_alt;       /* o Alt continua apertado */
static int at_gid = -1;  /* janela (painel) do WINTAB */
static int at_act = -1;  /* janela pedida por k_win_activate */
static uint32_t at_t0;
static int at_held;      /* Alt apertado, pelos bytes que o WIN ja leu */
static volatile int at_seq; /* +1 a cada Alt+Tab com miniaturas prontas */
static int at_res_pid = -1;

/* O WINTAB residente ainda e a mesma tarefa (nao saiu nem foi morto). */
static int at_res_alive(void) {
  struct gui_task* t;
  if (at_res_task < 0 || at_res_task >= TASK_MAX || !gtasks) return 0;
  t = &gtasks[at_res_task];
  if (!t->used || t->wake == WAKE_DEAD || (int)t->cpu.pid != at_res_pid) {
    at_res_task = -1;
    return 0;
  }
  return 1;
}

/* O WINMENU residente ainda e a mesma tarefa. */
static int wk_res_alive(void) {
  struct gui_task* t;
  if (wk_res_task < 0 || wk_res_task >= TASK_MAX || !gtasks) return 0;
  t = &gtasks[wk_res_task];
  if (!t->used || t->wake == WAKE_DEAD || (int)t->cpu.pid != wk_res_pid) {
    wk_res_task = -1;
    return 0;
  }
  return 1;
}

/* O LAUNCHER residente ainda e a mesma tarefa. */
static int la_res_alive(void) {
  struct gui_task* t;
  if (la_res_task < 0 || la_res_task >= TASK_MAX || !gtasks) return 0;
  t = &gtasks[la_res_task];
  if (!t->used || t->wake == WAKE_DEAD || (int)t->cpu.pid != la_res_pid) {
    la_res_task = -1;
    la_res_pid = -1;
    return 0;
  }
  return 1;
}

/* Tela em RAM (gfx_back, 32 bpp) com o quadro inteiro: ler dela e rapido.
 * Ler a memoria de video, como get_pixel faz fora do quadro, e lentissimo na
 * placa de verdade (GOP do notebook): o Alt+Tab levava segundos. */
static int at_back_ok(void) { return gfx_bochs && gfx_back && !gfx_dbuf; }

static void at_copy32(void* dst, const void* src, uint32_t n) {
  __asm__ volatile ("rep movsl" : "+D"(dst), "+S"(src), "+c"(n) : : "memory");
}

/* Pixel do quadro em 0xRRGGBB (get_pixel devolve no formato do PIXA). */
static uint32_t at_rgb(int x, int y) {
  uint32_t v;
  if (at_back_ok()) {
    if (x < 0 || y < 0 || (uint32_t)x >= gfx_w || (uint32_t)y >= gfx_h) return 0;
    return ((const uint32_t*)gfx_back)[(uint32_t)y * gfx_w + (uint32_t)x] & 0xFFFFFFu;
  }
  v = get_pixel(x, y);
  if (gfx_bochs) return (v & 0xFFu) << 16 | (v & 0xFF00u) | ((v >> 16) & 0xFFu);
  return gui_ega[v & 15u];
}

/* Reduz o retangulo (x,y,w,h) do quadro para s->tw x s->th, media de ate 3x3. */
static void at_grab(struct at_shot* s, int x, int y, int w, int h) {
  int tx, ty;
  for (ty = 0; ty < s->th; ty++) {
    int sy0 = y + ty * h / s->th, sy1 = y + (ty + 1) * h / s->th;
    if (sy1 <= sy0) sy1 = sy0 + 1;
    for (tx = 0; tx < s->tw; tx++) {
      int sx0 = x + tx * w / s->tw, sx1 = x + (tx + 1) * w / s->tw;
      uint32_t r = 0, g = 0, b = 0, n = 0;
      int dx = (sx1 - sx0 + 2) / 3, dy = (sy1 - sy0 + 2) / 3, px, py;
      if (sx1 <= sx0) sx1 = sx0 + 1;
      if (dx < 1) dx = 1;
      if (dy < 1) dy = 1;
      for (py = sy0; py < sy1; py += dy)
        for (px = sx0; px < sx1; px += dx) {
          uint32_t c = at_rgb(px, py);
          r += (c >> 16) & 0xFFu;
          g += (c >> 8) & 0xFFu;
          b += c & 0xFFu;
          n++;
        }
      if (!n) n = 1;
      s->pix[ty * s->tw + tx] = (r / n) << 16 | (g / n) << 8 | (b / n);
    }
  }
}

static void at_free(void) {
  int i;
  for (i = 0; i < at_n; i++) {
    if (at_list[i].pix) ufree(at_list[i].pix);
    at_list[i].pix = 0;
  }
  at_n = 0;
}

static void at_end(void) {
  at_free();
  at_on = 0;
  at_req = 0;
  at_alt = 0;
  at_tabs = 0;
  at_gid = -1;
}

/* Lista da frente para tras e miniaturas. Desenha por cima do quadro atual:
 * quem chama pede o quadro inteiro depois. */
static void at_snap(struct wm_win* wins, int title_h, int scale, uint32_t col_win,
                    uint32_t col_title, uint32_t col_white, uint32_t col_black,
                    uint32_t col_btn, uint32_t col_inactive) {
  int used[AT_MAX];
  int i, top = stack_top_z(wins);
  /* Cada janela e desenhada sozinha na tela em RAM e reduzida; depois a tela
   * em RAM volta como estava (nada disso chega a tela de verdade). */
  uint32_t* save = 0;
  uint32_t npx = gfx_w * gfx_h;
  int old_off = gfx_offscreen;
  uint32_t old_y0 = gfx_draw_y0;
  uint32_t t0 = (uint32_t)irq_ticks();
  if (at_back_ok()) save = (uint32_t*)umalloc_top(npx * 4u);
  if (save) {
    at_copy32(save, gfx_back, npx);
    gfx_offscreen = 1;
    gfx_draw_y0 = 0;
  }
  at_free();
  for (i = 0; i < AT_MAX; i++) used[i] = 0;
  for (;;) {
    int best = -1, bz = -1;
    struct at_shot* s;
    int x, y, w, h;
    for (i = 0; i < AT_MAX; i++) {
      int z;
      if (used[i]) continue;
      if (i < WM_MAX) {
        if (!wins[i].used || run_hidden(&wins[i]) || !av_na(i)) continue;
        z = wins[i].z;
      } else {
        struct gui_win* g = gwins ? &gwins[i - WM_MAX] : 0;
        if (!g || !g->open || g->panel || !av_na(i)) continue;
        z = g->z;
      }
      if (z > bz) {
        bz = z;
        best = i;
      }
    }
    if (best < 0 || at_n >= AT_MAX) break;
    used[best] = 1;
    s = &at_list[at_n];
    if (best < WM_MAX) {
      struct wm_win* ww = &wins[best];
      s->id = best;
      x = ww->x;
      y = ww->y;
      w = ww->w;
      h = ww->h;
      app_copy(s->title, (int)sizeof(s->title), ww->title);
      wm_draw_window(ww, ww->z == top, title_h, scale, col_win, col_title, col_white, col_black,
                     col_btn, col_inactive);
    } else {
      struct gui_win* g = &gwins[best - WM_MAX];
      s->id = AT_GUI + best - WM_MAX;
      x = g->ox;
      y = g->oy;
      w = g->cw;
      h = g->title_h + g->ch;
      app_copy(s->title, (int)sizeof(s->title), g->title);
      gui_draw_frame(g, g->z == top, col_title, col_white, col_black, col_btn, col_inactive);
    }
    s->x = x;
    s->y = y;
    s->w = w;
    s->h = h;
    /* so o pedaco na tela (a janela pode estar arrastada para fora) */
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int)gfx_w) w = (int)gfx_w - x;
    if (y + h > (int)gfx_h) h = (int)gfx_h - y;
    if (w < 8 || h < 8) continue;
    s->tw = AT_TW;
    s->th = h * AT_TW / w;
    if (s->th > AT_TH) {
      s->th = AT_TH;
      s->tw = w * AT_TH / h;
    }
    if (s->tw < 1) s->tw = 1;
    if (s->th < 1) s->th = 1;
    s->pix = (uint32_t*)umalloc_owned((uint32_t)(s->tw * s->th * 4), 0);
    if (!s->pix) continue;
    at_grab(s, x, y, w, h);
    at_n++;
  }
  if (save) {
    at_copy32(gfx_back, save, npx);
    ufree(save);
    gfx_offscreen = old_off;
    gfx_draw_y0 = old_y0;
  }
  serial_puts(save ? "[alttab] miniaturas (RAM) ms=" : "[alttab] miniaturas (video) ms=");
  {
    char num[16];
    int32_to_string((int32_t)((uint32_t)irq_ticks() - t0), num, (int)sizeof(num));
    serial_puts(num);
    serial_puts("\n");
  }
}

/* --- chamadas do WINTAB.EXE (k_win_*, k_alttab, k_gui_panel) --- */

int win_list_api(struct k_win_info* out, int max) {
  int i;
  if (!out || max <= 0) return at_n;
  for (i = 0; i < at_n && i < max; i++) {
    out[i].id = at_list[i].id;
    out[i].x = at_list[i].x;
    out[i].y = at_list[i].y;
    out[i].w = at_list[i].w;
    out[i].h = at_list[i].h;
    out[i].tw = at_list[i].tw;
    out[i].th = at_list[i].th;
    app_copy(out[i].title, (int)sizeof(out[i].title), at_list[i].title);
  }
  return i;
}

/* Miniatura i reduzida/ampliada para w x h, RGBA (A = 255). */
int win_thumb_api(int i, void* rgba, int w, int h) {
  struct at_shot* s;
  uint8_t* d = (uint8_t*)rgba;
  int x, y;
  if (i < 0 || i >= at_n || !d || w < 1 || h < 1) return -1;
  s = &at_list[i];
  for (y = 0; y < h; y++) {
    const uint32_t* row = s->pix + (y * s->th / h) * s->tw;
    for (x = 0; x < w; x++) {
      uint32_t c = row[x * s->tw / w];
      d[0] = (uint8_t)(c >> 16);
      d[1] = (uint8_t)(c >> 8);
      d[2] = (uint8_t)c;
      d[3] = 255;
      d += 4;
    }
  }
  return 0;
}

/* O que esta na tela agora (antes do painel abrir), RGBA. */
int win_shot_api(int x, int y, int w, int h, void* rgba) {
  uint8_t* d = (uint8_t*)rgba;
  int px, py;
  if (!gfx_live || !d || w < 1 || h < 1) return -1;
  if (at_back_ok() && x >= 0 && y >= 0 && x + w <= (int)gfx_w && y + h <= (int)gfx_h) {
    /* o ultimo quadro apresentado (shot_sync), nao o back buffer de agora */
    if (!shot.buf || shot.x != x || shot.y != y || shot.w != w || shot.h != h) {
      if (shot.buf) ufree(shot.buf);
      shot.buf = (uint32_t*)umalloc_top((uint32_t)w * (uint32_t)h * 4u);
      shot.x = x;
      shot.y = y;
      shot.w = w;
      shot.h = h;
      shot.valid = 0;
    }
    shot.t_req = (uint32_t)irq_ticks();
    if (shot.buf && !shot.valid) {   /* o primeiro: espera um quadro inteiro */
      win_api_dirty = 1;
      shot_rows(x, y, x + w, y + h);   /* o de agora, ate a proxima apresentacao */
    }
    if (shot.buf) {
      const uint32_t* s = shot.buf;
      uint32_t k, n = (uint32_t)w * (uint32_t)h;
      for (k = 0; k < n; k++) {
        uint32_t c = s[k];
        d[0] = (uint8_t)(c >> 16);
        d[1] = (uint8_t)(c >> 8);
        d[2] = (uint8_t)c;
        d[3] = 255;
        d += 4;
      }
      sup_shot_rgba(x, y, w, h, (uint8_t*)rgba);
      return 0;
    }
  }
  for (py = y; py < y + h; py++)
    for (px = x; px < x + w; px++) {
      uint32_t c = at_rgb(px, py);
      d[0] = (uint8_t)(c >> 16);
      d[1] = (uint8_t)(c >> 8);
      d[2] = (uint8_t)c;
      d[3] = 255;
      d += 4;
    }
  if (x >= 0 && y >= 0) sup_shot_rgba(x, y, w, h, (uint8_t*)rgba);
  return 0;
}

/* Alt+PrtSc: so a janela em foco (a de cima entre wins[focus] e
 * gwins[gui_focus], com titulo e moldura) vira
 * D:\TEMP\printscreenwindow-AAAAMMDD-HHMMSS.png e vai para a area de
 * transferencia, como o Ctrl+Shift+S. Sem janela em foco: a tela inteira,
 * como o PrtSc. */
static void prtsc_janela(struct wm_win* wins, int focus) {
  int x = 0, y = 0, w = 0, h = 0, z = -1, px, py, r;
  uint8_t* rgba;
  uint8_t* d;
  if (wins && focus >= 0 && focus < WM_MAX && wins[focus].used && !wins[focus].min &&
      !run_hidden(&wins[focus])) {
    x = wins[focus].x;
    y = wins[focus].y;
    w = wins[focus].w;
    h = wins[focus].h;
    z = wins[focus].z;
  }
  if (gwins && gui_focus >= 0 && gui_focus < GUI_MAX) {
    struct gui_win* g = &gwins[gui_focus];
    if (g->open && !g->min && !g->panel && g->z > z) {
      x = g->ox;
      y = g->oy;
      w = g->cw;
      h = g->title_h + g->ch;
      z = g->z;
    }
  }
  /* so o pedaco na tela (a janela pode estar arrastada para fora) */
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (x + w > (int)gfx_w) w = (int)gfx_w - x;
  if (y + h > (int)gfx_h) h = (int)gfx_h - y;
  if (z < 0 || w < 1 || h < 1) {
    prtscr_save(0, 0);
    return;
  }
  rgba = (uint8_t*)umalloc_owned((uint32_t)w * (uint32_t)h * 4u, 0);
  if (!rgba) {
    serial_puts("[prtscr] Alt+PrtSc: sem memoria\n");
    return;
  }
  d = rgba;
  for (py = y; py < y + h; py++)
    for (px = x; px < x + w; px++) {
      uint32_t c = at_rgb(px, py);
      d[0] = (uint8_t)(c >> 16);
      d[1] = (uint8_t)(c >> 8);
      d[2] = (uint8_t)c;
      d[3] = 255;
      d += 4;
    }
  sup_shot_rgba(x, y, w, h, rgba);   /* janela com BO: o que a placa mostra */
  r = prtscr_area_as(rgba, w, h, "printscreenwindow-", 0, 0);
  ufree(rgba);
  if (r < 0) serial_puts("[prtscr] Alt+PrtSc falhou\n");
}

/* O laco do WIN poe a janela na frente (ele tem o foco das janelas internas). */
int win_activate_api(int id) {
  at_act = id;
  win_api_dirty = 1;
  return 0;
}

int alttab_api(int* tabs) {
  if (tabs) *tabs = at_tabs;
  return at_on && at_alt;
}

/* WINTAB residente: marca a tarefa e espera at_seq sair de seq (ou ms).
 * Devolve at_seq; -1 fora de uma tarefa do WIN (ai o WINTAB sai). */
int alttab_wait_api(int seq, int ms) {
  if (!gtasks || task_cur < 0 || !host_on || kt_in_thread()) return -1;
  at_res_task = task_cur;
  at_res_pid = (int)gtasks[task_cur].cpu.pid;
  if (seq == at_seq && ms > 0) gui_coop_wait(&at_seq, seq, (uint32_t)ms);
  return at_seq;
}

/* Janela sem barra de titulo nem moldura, no retangulo pedido (painel). */
/* k_gui_menu: o painel do programa vira menu (ou deixa de ser). */
int gui_menu_set(int on) {
  if (!gui_ok()) return -1;
  gui.menu = on ? 1 : 0;
  return 0;
}

/* Clique novo em (x, y) da tela: cada painel de menu aberto que nao foi
 * clicado recebe GUI_EV_FORA (uma vez so) e o programa fecha o menu. */
static void gq_push(struct gui_win* w, int type, int x, int y, int key);
static void menu_fora(int x, int y) {
  int i;
  for (i = 0; gwins && i < GUI_MAX; i++) {
    struct gui_win* g = &gwins[i];
    if (!g->open || !g->menu) continue;
    if (wm_pt(x, y, g->ox, g->oy, g->cw, g->title_h + g->ch)) continue;
    g->menu = 0;
    gq_push(g, GUI_EV_FORA, 0, 0, 0);
  }
}

int gui_panel_open(const char* title, int x, int y, int w, int h) {
  int rc = gui_open(title);
  uint32_t* pix;
  if (rc != 0) return rc;
  if (w < 16) w = 16;
  if (h < 16) h = 16;
  if (w > (int)gfx_w) w = (int)gfx_w;
  if (h > (int)gfx_h) h = (int)gfx_h;
  pix = (uint32_t*)umalloc_owned((uint32_t)w * (uint32_t)h * 4u, 0);
  if (!pix) {
    gui_close();
    return -2;
  }
  ufree(gui.pix);
  gui.pix = pix;
  fill32(gui.pix, 0, (uint32_t)w * (uint32_t)h);
  gui.ox = x;
  gui.oy = y;
  gui.cw = w;
  gui.ch = h;
  gui.title_h = 0;
  gui.panel = 1;
  gui.menu = 0;
  if (av_ve(*av_jan(WM_MAX + gui_ix))) *av_jan(WM_MAX + gui_ix) = AV_TODAS;
  if (at_on) at_gid = gui_ix;
  win_api_dirty = 1;
  return 0;
}

#define HIT_NONE 0
#define HIT_WM   1
#define HIT_GUI  2
#define HIT_BOX  3   /* vidro de uma BOX na frente de uma janela */

/* O ponto (x,y) da tela pega na janela g? Numa transparente (k_gui_transp),
 * pixel invisivel nao pega: o clique vai para o que esta atras (icones). */
static int gw_pega(const struct gui_win* g, int x, int y) {
  int px, py;
  if (!wm_pt(x, y, g->ox, g->oy, g->cw, g->title_h + g->ch)) return 0;
  if (!g->transp || !g->pix) return 1;
  px = x - g->ox;
  py = y - g->oy - g->title_h;
  if (py < 0) return 1;
  return (g->pix[py * g->cw + px] >> 24) < 255u;
}

static int bx_em(int x, int y);
static int bx_z(int k);

static int z_top(struct wm_win* wins, int x, int y, int* kind) {
  int i, best = -1, bk = HIT_NONE, bz = -1;
  /* A barra de tarefas fica na frente: a parte de uma janela arrastada para
   * baixo dela nao recebe clique nem roda. */
  if (c_wins && c_bar_h > 0 && y >= (int)gfx_h - c_bar_h && !fs_ativa()) {
    if (kind) *kind = HIT_NONE;
    return -1;
  }
  for (i = 0; i < WM_MAX; i++) {
    if (!wins[i].used || wins[i].min || run_hidden(&wins[i])) continue;
    if (!wm_pt(x, y, wins[i].x, wins[i].y, wins[i].w, wins[i].h)) continue;
    if (wins[i].z >= bz) {
      bz = wins[i].z;
      best = i;
      bk = HIT_WM;
    }
  }
  for (i = 0; gwins && i < GUI_MAX; i++) {
    struct gui_win* w = &gwins[i];
    if (!w->open || w->min) continue;
    if (!gw_pega(w, x, y)) continue;
    if (w->z >= bz) {
      bz = w->z;
      best = i;
      bk = HIT_GUI;
    }
  }
  /* BOX na frente da janela: o clique e dela. Sobre o papel de parede segue
   * HIT_NONE (os icones do desktop continuam clicaveis dentro da BOX). */
  if (bk != HIT_NONE) {
    i = bx_em(x, y);
    if (i >= 0 && bx_z(i) > bz) {
      bk = HIT_BOX;
      best = -1;
    }
  }
  if (kind) *kind = bk;
  return best;
}

/* 1 = nenhuma janela no ponto: o clique pode chegar aos icones do desktop. */
static int z_empty(struct wm_win* wins, int x, int y) {
  int hk = HIT_NONE;
  z_top(wins, x, y, &hk);
  return hk == HIT_NONE;
}

/* 1 = o clique chega a uma BOX, se houver uma no ponto (nenhuma janela na
 * frente dela) */
static int z_livre(struct wm_win* wins, int x, int y) {
  int hk = HIT_NONE;
  z_top(wins, x, y, &hk);
  return hk == HIT_NONE || hk == HIT_BOX;
}

