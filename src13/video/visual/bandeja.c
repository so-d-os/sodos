/* visual/bandeja.c - bandeja (Shell_NotifyIconW).
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---------------------------------------------------------------------------
 * Bandeja (2026-12-02): icones que os programas do Windows poem com o
 * Shell_NotifyIconW (WINE.DLL), a esquerda da data. So com SET BANDEJA=1:
 * desligada, o k_tray recusa e o WINE.DLL nem guarda o icone. O Chrome e o
 * Claude Desktop, ao fechar a janela, continuam rodando "na bandeja"; sem o
 * icone nao havia como chegar ao menu deles (Sair) e o processo ficava na
 * memoria com a arena baixa presa. O clique vai para uma fila; o WINE.DLL do
 * programa busca (BJ_EVENTO) e manda a mensagem que o programa pediu.
 * Tudo sob o BKL (as threads do WINE entram no kernel com ele).
 * ------------------------------------------------------------------------- */
#define BJ_MAX  12
#define BJ_FILA 16
#define BJ_LIGADA 0   /* k_tray: 1 = SET BANDEJA ligado */
#define BJ_POE    1   /* poe ou troca o icone id do programa */
#define BJ_TIRA   2   /* tira o icone id */
#define BJ_LIMPA  3   /* tira todos os do programa */
#define BJ_EVENTO 4   /* proximo clique: devolve o id (0 = nenhum), ev = botao, x, y */
struct bj_item {
  int usado;
  uint32_t pid, id;
  char nome[16];   /* nome do EXE, sem .exe: icone do tema (CHROME, CLAUDE...) */
  char dica[64];   /* szTip, em CP850 */
  int x[2];        /* posicao do ultimo desenho em cada tela; -1 = nao coube */
};
static struct bj_item bj[BJ_MAX];
static struct {
  uint32_t pid, id;
  int botao, x, y;
} bj_fila[BJ_FILA];
static int bj_nfila;
static int bj_lado_px;   /* lado do icone no ultimo desenho */

static int bandeja_ligada(void) {
  const char* v = env_get("BANDEJA");
  return v && v[0] && v[0] != '0';
}

static void bj_copia(char* d, const char* s, int max) {
  int i = 0;
  if (s)
    for (; s[i] && i < max - 1; i++) d[i] = s[i];
  d[i] = 0;
}

static void bj_fila_tira(int i) {
  for (; i + 1 < bj_nfila; i++) bj_fila[i] = bj_fila[i + 1];
  bj_nfila--;
}

/* Fim do processo (module.c): os icones e os cliques dele saem. */
void bandeja_pid_gone(uint32_t pid) {
  int i, mudou = 0;
  for (i = 0; i < BJ_MAX; i++)
    if (bj[i].usado && bj[i].pid == pid) {
      bj[i].usado = 0;
      mudou = 1;
    }
  for (i = 0; i < bj_nfila;)
    if (bj_fila[i].pid == pid) bj_fila_tira(i);
    else i++;
  if (mudou) win_api_dirty = 1;
}

int bandeja_api(uint32_t pid, int op, uint32_t id, const char* nome, const char* dica, int* ev) {
  int i, livre = -1;
  if (op == BJ_LIGADA) return bandeja_ligada();
  if (!pid) return -1;
  if (op == BJ_LIMPA) {
    bandeja_pid_gone(pid);
    return 0;
  }
  if (op == BJ_EVENTO) {
    for (i = 0; i < bj_nfila; i++) {
      uint32_t r;
      if (bj_fila[i].pid != pid) continue;
      r = bj_fila[i].id;
      if (ev) {
        ev[0] = bj_fila[i].botao;
        ev[1] = bj_fila[i].x;
        ev[2] = bj_fila[i].y;
      }
      bj_fila_tira(i);
      return (int)r;
    }
    return 0;
  }
  for (i = 0; i < BJ_MAX; i++) {
    if (!bj[i].usado) {
      if (livre < 0) livre = i;
      continue;
    }
    if (bj[i].pid == pid && bj[i].id == id) break;
  }
  if (op == BJ_TIRA) {
    if (i < BJ_MAX) {
      bj[i].usado = 0;
      win_api_dirty = 1;
    }
    return 0;
  }
  if (op != BJ_POE || !bandeja_ligada() || !id) return -1;
  if (i == BJ_MAX) {
    if (livre < 0) return -1;
    i = livre;
    bj[i].usado = 1;
    bj[i].pid = pid;
    bj[i].id = id;
    bj[i].x[0] = bj[i].x[1] = -1;
    serial_puts("[bandeja] icone novo de ");
    serial_puts(nome ? nome : "?");
    serial_puts("\n");
  }
  if (nome) bj_copia(bj[i].nome, nome, (int)sizeof(bj[i].nome));
  if (dica) bj_copia(bj[i].dica, dica, (int)sizeof(bj[i].dica));
  win_api_dirty = 1;
  return 0;
}

static void tb_icone(const struct tb_item* t, int x, int y, int s, int scale);

/* Desenha os icones da direita (xr) para a esquerda, sem passar de xmin, na
 * tela (0 = principal, 1 = segunda). Devolve o x que sobra. */
static int bj_desenha(int xr, int xmin, int by, int bar_h, int scale, int tela) {
  int i, s = tb_lado(bar_h) - 4;
  if (s < 14) s = 14;
  bj_lado_px = s;
  for (i = BJ_MAX - 1; i >= 0; i--) {
    struct tb_item t;
    if (!bj[i].usado) continue;
    bj[i].x[tela] = -1;
    if (xr - s < xmin) continue;
    xr -= s;
    {
      char* z = (char*)&t;
      unsigned k;
      for (k = 0; k < sizeof(t); k++) z[k] = 0;
    }
    t.key[0] = '#';
    bj_copia(t.nome, bj[i].nome[0] ? bj[i].nome : "?", (int)sizeof(t.nome));
    tb_icone(&t, xr, by + (bar_h - s) / 2, s, scale);
    bj[i].x[tela] = xr;
    xr -= 8;
  }
  return xr;
}

/* Clique na bandeja: botao 1 = esquerdo, 2 = direito. 1 = era um icone. */
static int bj_clique(int x, int y, int botao) {
  int i, bh = c_bar_h, s = bj_lado_px;
  if (bh <= 0 || y < (int)gfx_h - bh || y >= (int)gfx_h || fs_ativa()) return 0;
  for (i = 0; i < BJ_MAX; i++) {
    int k, em = 0;
    if (!bj[i].usado) continue;
    for (k = 0; k < 2; k++)
      if (bj[i].x[k] >= 0 && x >= bj[i].x[k] - 3 && x < bj[i].x[k] + s + 3) em = 1;
    if (!em) continue;
    if (bj_nfila == BJ_FILA) bj_fila_tira(0);
    bj_fila[bj_nfila].pid = bj[i].pid;
    bj_fila[bj_nfila].id = bj[i].id;
    bj_fila[bj_nfila].botao = botao;
    bj_fila[bj_nfila].x = x;
    bj_fila[bj_nfila].y = y;
    bj_nfila++;
    if (bj[i].dica[0]) app_status_set(bj[i].dica);
    return 1;
  }
  return 0;
}

/* BOX minimizadas: um quadrado com o numero de cada uma, a esquerda da data.
 * Devolve o x que sobra para a bandeja. */
static int bx_barra(int xr, int xmin, int by, int bar_h, int scale, int tela) {
  int k, s = tb_lado(bar_h) - 4;
  if (s < 14) s = 14;
  bx_ilado = s;
  for (k = 0; k < BX_MAX; k++) bx_ix[k][tela] = -1;
  for (k = bx_n - 1; k >= 0; k--) {
    char num[2];
    int y = by + (bar_h - s) / 2, tw;
    if (!(bx[k].hid & 1) || !av_na_a(bx[k].av) || xr - s < xmin) continue;
    xr -= s;
    bx_ix[k][tela] = xr;
    num[0] = (char)('0' + bx[k].num);
    num[1] = 0;
    fill_round(xr, y, s, s, 5, gui_col(UI_ACCENT));
    fill_round(xr + 2, y + 2, s - 4, s - 4, 4, gui_col(UI_PANEL));
    if (wf_box_on()) {
      tw = (wfont_face_glyph(wf_box, (unsigned char)num[0])->adv + 128) >> 8;
      wf_text_f(wf_box, xr + (s - tw) / 2, y + (s - wfont_face_height(wf_box)) / 2, num,
                gui_col(UI_TEXT), 0);
    } else {
      draw_text_t(xr + (s - FONT_W) / 2, y + (s - glyph_rows()) / 2, num, gui_col(UI_TEXT), 1);
    }
    (void)scale;
    xr -= 8;
  }
  return xr;
}

/* Clique num numero de BOX na barra: traz a caixa de volta. 1 = era um. */
static int bx_barra_clique(int x, int y) {
  int k, t, bh = c_bar_h;
  if (!c_wins || bh <= 0 || y < (int)gfx_h - bh || y >= (int)gfx_h || fs_ativa()) return 0;
  for (k = 0; k < bx_n; k++)
    for (t = 0; t < 2; t++)
      if ((bx[k].hid & 1) && av_ve(bx[k].av) && bx_ix[k][t] >= 0 && x >= bx_ix[k][t] - 3 &&
          x < bx_ix[k][t] + bx_ilado + 3) {
        bx_volta(k, c_wins);
        return 1;
      }
  return 0;
}

static int av_barra(int xr, int xmin, int by, int bar_h, int tela);
static int av_barra_clique(int x, int y);
/* Fim de uma tela na barra (xr = borda direita): "mostrar desktop", hora,
 * data e bandeja, da direita para a esquerda, sem passar de xmin. */
static void bar_direita(int xr, int xmin, int by, int bar_h, int ty, int cw, int scale, int tela) {
  static const char* mon[12] = {"JAN", "FEV", "MAR", "ABR", "MAI", "JUN",
                                "JUL", "AGO", "SET", "OUT", "NOV", "DEZ"};
  int t, d, x = xr - sd_larg(bar_h) - 10 - 5 * cw;
  char clk[8];
  char dat[12];
  t = rtc_time();
  if (t >= 0 && t <= 235959) {
    int hh = t / 10000, mm = (t / 100) % 100;
    clk[0] = (char)('0' + (hh / 10) % 10);
    clk[1] = (char)('0' + hh % 10);
    clk[2] = ':';
    clk[3] = (char)('0' + (mm / 10) % 10);
    clk[4] = (char)('0' + mm % 10);
    clk[5] = 0;
    draw_text_t(x, ty, clk, gui_col(UI_TEXT), scale);
    d = rtc_date();
    if (d > 0) {
      int dd = d % 100, mo = (d / 100) % 100, n = 0;
      if (dd >= 10) dat[n++] = (char)('0' + dd / 10);
      dat[n++] = (char)('0' + dd % 10);
      dat[n++] = ' ';
      if (mo >= 1 && mo <= 12) {
        dat[n++] = mon[mo - 1][0];
        dat[n++] = mon[mo - 1][1];
        dat[n++] = mon[mo - 1][2];
      }
      dat[n] = 0;
      x -= 14 + n * cw;
      draw_text_t(x, ty, dat, gui_col(UI_DIM), scale);
    }
  }
  /* bandeja (SET BANDEJA=1), a esquerda da data */
  x = av_barra(x - 14, xmin, by, bar_h, tela);
  x = bx_barra(x - 14, xmin, by, bar_h, scale, tela);
  (void)bj_desenha(x, xmin, by, bar_h, scale, tela);
  {
    /* "Mostrar desktop" no canto direito: separador e uma telinha; aceso
     * enquanto as janelas estao escondidas por ele (estado 1). */
    int sw = sd_larg(bar_h), sx = xr - sw, on = sd_ligado();
    int gw = sw - 12 < 10 ? 10 : sw - 12, gh = gw * 2 / 3, t2 = scale > 1 ? 2 : 1;
    int gx = sx + (sw - gw) / 2, gy = by + (bar_h - gh) / 2 - 2;
    uint32_t c = gui_col(on ? UI_ACCENT : UI_DIM);
    fill_rect(sx, by + 6, 1, bar_h - 12, gui_col(UI_BORDER));
    if (on) fill_round(sx + 3, by + 4, sw - 6, bar_h - 8, 5, gui_col(UI_BORDER));
    fill_rect(gx, gy, gw, t2, c);
    fill_rect(gx, gy + gh - t2, gw, t2, c);
    fill_rect(gx, gy, t2, gh, c);
    fill_rect(gx + gw - t2, gy, t2, gh, c);
    if (on) fill_rect(gx + t2, gy + t2, gw - 2 * t2, gh - 2 * t2, gui_col(UI_ACCENT));
    fill_rect(gx + gw / 3, gy + gh + 2, gw - 2 * (gw / 3), t2, c);
    if (rec_ponto == 1) {
      /* gravando (kernel/rec.h): ponto vermelho no canto esquerdo de cima */
      int d = 4 * t2 + 2;
      fill_round(gx - d / 2, gy - d / 2, d, d, d / 2, gui_col(0xE8202A));   /* 0xRRGGBB -> tela */
    }
  }
}

/* Barra de tarefas: logo "S" (abre o menu), marca, programas e data/hora. */
static void draw_taskbar(int w, int h, int bar_h, int ch, int scale, int start_w) {
  int by = h - bar_h;
  int ty = by + (bar_h - ch) / 2;
  int lw = start_w > 0 ? start_w : 44;
  int cw = FONT_W * scale;

  int lx = ui_logo_x(w, lw);
  int ba = ui_th.modern && gfx_bochs && UI_BAR_A < 255 ? UI_BAR_A : 255;
  uint32_t stc = ui_th.start_text_on ? ui_th.start_text
                                     : ui_th.modern ? 0xFFFFFFu : UI_TEXT;
  if (fs_ativa()) return;   /* janela em tela cheia (F11) em foco: sem barra */
  if (ui_th.bar_g && gfx_bochs) {
    int j;   /* barra2: degrade de cima para baixo, como a do XP */
    for (j = 0; j < bar_h; j++)
      fill_rect_a(0, by + j, w, 1, gui_col(th_lerp(UI_BAR, ui_th.bar2, j, bar_h - 1)), ba);
  } else if (ba < 255) {
    fill_rect_a(0, by, w, bar_h, gui_col(UI_BAR), ba);
  } else {
    fill_rect(0, by, w, bar_h, gui_col(UI_BAR));
  }
  fill_rect(0, by, w, 1, gui_col(UI_BORDER));
  if (ui_th.start_on && ui_th.start_g && gfx_bochs) {
    /* iniciar/iniciar2: botao em degrade, cantos redondos (o verde do XP) */
    int bh = bar_h - 10, j, r = UI_RADIUS * 2 > bh ? bh / 2 : UI_RADIUS;
    for (j = 0; j < bh; j++) {
      int d = j < r ? round_inset(j, r) : j >= bh - r ? round_inset(bh - 1 - j, r) : 0;
      fill_rect(lx + d, by + 5 + j, lw - 2 * d, 1,
                gui_col(th_lerp(ui_th.start, ui_th.start2, j, bh - 1)));
    }
  } else {
    fill_round(lx, by + 5, lw, bar_h - 10, UI_RADIUS,
               gui_col(ui_th.start_on ? ui_th.start : UI_ACCENT));
  }
  if (ui_th.start_label[0]) {
    /* iniciarrotulo=SODOS: o nome vai dentro do botao, como o "Iniciar" do XP */
    const char* s = ui_th.start_label;
    int n = 0;
    while (s[n]) n++;
    if (wf_on())
      wf_text(lx + (lw - wfont_width(s)) / 2, by + (bar_h - wfont_height()) / 2, s,
              gui_col(stc), lx + lw - 2);
    else
      draw_text_t(lx + (lw - n * cw) / 2, ty, s, gui_col(stc), scale);
  } else {
    draw_text_t(lx + (lw - cw) / 2, by + (bar_h - ch) / 2, "S", gui_col(stc), scale);
    if (ui_menu_pos == 1)
      draw_text_t(lx - 14 - 5 * cw, ty, "SODOS", gui_col(UI_TEXT), scale);
    else
      draw_text_t(lx + lw + 14, ty, "SODOS", gui_col(UI_TEXT), scale);
  }

  {
    /* barratexto/barrafraco: a barra azul do XP pede texto claro, e o menu
     * (painel branco) continua com o texto escuro. So durante a barra. */
    uint32_t sv_text = UI_TEXT, sv_dim = UI_DIM;
    if (ui_th.bar_text_on) UI_TEXT = ui_th.bar_text;
    if (ui_th.bar_dim_on) UI_DIM = ui_th.bar_dim;
    {
      /* Tela estendida: relogio, bandeja e "mostrar desktop" no fim de cada tela */
      int x2 = tela2_x();
      if (x2) bar_direita(x2, x2 / 2, by, bar_h, ty, cw, scale, 0);
      bar_direita(w, x2 ? x2 + (w - x2) / 2 : w / 2, by, bar_h, ty, cw, scale, x2 ? 1 : 0);
    }
    tb_desenha(w, h, bar_h, scale);
    UI_TEXT = sv_text;
    UI_DIM = sv_dim;
  }
}

