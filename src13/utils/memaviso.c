/* memaviso.c - aviso de pouca memoria (MEMAVISO.EXE).
 *
 * O WIN abre este programa (D:\SODOS\MEMAVISO.EXE) quando a arena baixa, a
 * memoria abaixo de 4 GB que todos os programas dividem, cai abaixo do limite
 * (video/visual.c, mem_aviso_service; SET MEMAVISO=n em MB, 0 desliga). Sem
 * ela nada cria thread nem abre arquivo, e o desktop para.
 *
 *   - mostra quanto sobra e quem ocupa, um programa por linha (os processos
 *     de mesmo nome juntos), do que ocupa mais para o que ocupa menos
 *   - Encerrar numa linha pergunta ali mesmo e fecha o programa a forca
 *   - com memoria de volta, o aviso fica verde e pode ser fechado
 *   - argumento: o programa que o WIN deixou de abrir por falta de memoria
 *
 * Teclas: setas escolhem, Enter ou Del encerra, S ou N responde, Esc fecha.
 * Os numeros vem do k_arena (kernel/kexports.c).
 */
#include "winui.c"

#define MAXR 128
#define MAXG 64
#define MAXPID 48

struct grp {
  char name[32];
  unsigned kb;        /* na arena baixa */
  unsigned alta_mb;   /* acima de 4 GB */
  int n;              /* processos */
  unsigned pid[MAXPID];
};

/* k_: o cc so passa argumentos em registrador para nomes k_* */
static int (*k_aren)(struct k_arena_info*, struct k_arena_row*, int);
static struct k_arena_info inf;
static struct k_arena_row rows[MAXR];
static struct grp g[MAXG];
static int ng, nvis, sel, run = 1;
static char conf[32];       /* nome do programa a espera de Sim ou Nao; "" = nenhum */
static char motivo[64];     /* programa que nao abriu */
static char status[96];
static int g_mx = -1, g_my = -1;
static struct font f_tit;

/* geometria do ultimo desenho, para os cliques */
static int row_y, row_h, btn_x, btn_w, sim_x, nao_x, resp_w, fec_x, fec_y, fec_w, fec_h;

static int hover(int x, int y, int w, int h) {
  return g_mx >= x && g_mx < x + w && g_my >= y && g_my < y + h;
}

static void load(void) {
  static const char eu[] = "MEMAVISO.EXE";
  char nome[32];
  int i, j, n;
  if (ng > 0 && sel >= 0 && sel < ng) scopy(nome, g[sel].name, sizeof(nome));
  else nome[0] = 0;
  n = k_aren(&inf, rows, MAXR);
  ng = 0;
  for (i = 0; i < n; i++) {
    if (!rows[i].pid || !rows[i].name[0] || ci_eq(rows[i].name, eu)) continue;
    for (j = 0; j < ng; j++)
      if (strcmp(g[j].name, rows[i].name) == 0) break;
    if (j == ng) {
      if (ng == MAXG) continue;
      ng++;
      scopy(g[j].name, rows[i].name, sizeof(g[j].name));
      g[j].kb = g[j].alta_mb = 0;
      g[j].n = 0;
    }
    g[j].kb += rows[i].baixa_kb;
    g[j].alta_mb += rows[i].alta_mb;
    if (g[j].n < MAXPID) g[j].pid[g[j].n++] = rows[i].pid;
  }
  for (i = 1; i < ng; i++) { /* o que ocupa mais primeiro */
    struct grp t = g[i];
    for (j = i; j > 0 && g[j - 1].kb < t.kb; j--) g[j] = g[j - 1];
    g[j] = t;
  }
  while (ng > 0 && g[ng - 1].kb < 512) ng--; /* quem nao faz diferenca */
  for (i = 0; i < ng; i++)
    if (nome[0] && strcmp(g[i].name, nome) == 0) sel = i;
  sel = ng ? clampi(sel, 0, ng - 1) : 0;
  if (conf[0]) { /* o programa perguntado ja saiu */
    for (i = 0; i < ng; i++)
      if (strcmp(g[i].name, conf) == 0) break;
    if (i == ng) conf[0] = 0;
  }
}

static int pouca(void) { return inf.livre_kb < inf.aviso_kb; }

/* Titulo da janela: "Analisador de Memoria", com " - Pouca memoria" enquanto
 * a arena estiver abaixo do limite. tit_pouca = o que esta no titulo agora
 * (-1 = janela ainda nao aberta); ja_pouca = faltou memoria desde que abriu. */
static int tit_pouca = -1, ja_pouca;

static void titulo(char* out, int max) {
  u8_to_cp(pouca() ? "Analisador de Mem\xc3\xb3ria - Pouca mem\xc3\xb3ria" : "Analisador de Mem\xc3\xb3ria", out,
           max);
}

static void titulo_sync(void) {
  char t[64];
  if (pouca()) ja_pouca = 1;
  if (tit_pouca < 0 || tit_pouca == pouca()) return;
  tit_pouca = pouca();
  titulo(t, sizeof(t));
  k_gui_title(t);
}

/* o que se perde ao encerrar (cabe na linha da pergunta) */
static const char* aviso_de(const char* nome) {
  if (ci_eq(nome, "claude.exe")) return "As conversas abertas param.";
  if (ci_eq(nome, "WSL.EXE")) return "O Bash do Claude para.";
  if (ci_eq(nome, "DISKSYNC.EXE")) return "A c\xc3\xb3pia do disco para.";
  return "O que n\xc3\xa3o foi salvo se perde.";
}

static const char* apelido(const char* nome) {
  if (strcmp(nome, "claude.exe") == 0) return "claude.exe (sess\xc3\xb5""es do Code)";
  if (strcmp(nome, "Claude.exe") == 0) return "Claude.exe (aplicativo)";
  if (ci_eq(nome, "WSL.EXE")) return "WSL.EXE (Linux)";
  return nome;
}

static void btn(int x, int y, int w, int h, const char* t, unsigned bg, unsigned fg, unsigned bd) {
  if (hover(x, y, w, h)) bg = mixc(bg, P.dark ? 0xFFFFFF : 0x000000, 24);
  fill(x, y, w, h, bg);
  frame(x, y, w, h, bd);
  text_draw(&f_ui, x + (w - text_w(&f_ui, t)) / 2, y + (h - f_ui.h) / 2, t, fg);
}

/* triangulo de atencao; ok = disco verde com o certo */
static void sinal(int x, int y, int s, int ok) {
  int i;
  if (ok) {
    int r = s / 2, dx, dy;
    for (dy = -r; dy < r; dy++)
      for (dx = -r; dx < r; dx++)
        if (dx * dx + dy * dy < r * r) fill(x + r + dx, y + r + dy, 1, 1, 0x2E8B57);
    for (i = 0; i < s / 6; i++) fill(x + s * 28 / 100 + i, y + s / 2 + i, 3, 4, 0xFFFFFF);
    for (i = 0; i < s / 3; i++) fill(x + s * 28 / 100 + s / 6 + i, y + s / 2 + s / 6 - i, 3, 4, 0xFFFFFF);
    return;
  }
  for (i = 0; i < s; i++) fill(x + s / 2 - i / 2, y + i, i | 1, 1, 0xE0A92C);
  fill(x + s / 2 - 1, y + s * 38 / 100, 3, s * 30 / 100, 0x202020);
  fill(x + s / 2 - 1, y + s * 78 / 100, 3, 4, 0x202020);
}

#define VERMELHO 0xC4423E

static void render(void) {
  char b[160];
  int W = fbw, H = fbh, m = 20, y = 18, i, pm, cx, bot;
  int ic = f_tit.h + 8;
  unsigned cor = pouca() ? VERMELHO : 0x2E8B57;

  clip_all();
  fill(0, 0, W, H, P.ed_bg);

  /* o que esta acontecendo */
  sinal(m, y, ic, !pouca());
  text_fit(&f_tit, m + ic + 12, y + (ic - f_tit.h) / 2,
           pouca() ? "A mem\xc3\xb3ria est\xc3\xa1 acabando"
           : ja_pouca ? "A mem\xc3\xb3ria voltou ao normal" : "A mem\xc3\xb3ria est\xc3\xa1 normal",
           W - 2 * m - ic - 12, P.text);
  y += ic + 10;
  if (motivo[0] && pouca()) {
    snprintf(b, sizeof(b), "O %s n\xc3\xa3o foi aberto: falta mem\xc3\xb3ria para ele.", motivo);
    text_fit(&f_ui, m, y, b, W - 2 * m, VERMELHO);
    y += f_ui.h + 4;
  }
  if (pouca()) {
    text_fit(&f_ui, m, y, "Se ela acabar, os programas e at\xc3\xa9 o mouse e o teclado podem parar.",
             W - 2 * m, P.text);
    y += f_ui.h + 2;
    text_fit(&f_ui, m, y, "Encerre um dos programas abaixo para liberar espa\xc3\xa7o.", W - 2 * m, P.text);
  } else if (ja_pouca) {
    text_fit(&f_ui, m, y, "J\xc3\xa1 d\xc3\xa1 para fechar este aviso.", W - 2 * m, P.text);
  } else {
    text_fit(&f_ui, m, y, "Quem ocupa a arena baixa, a mem\xc3\xb3ria abaixo de 4 GB que todos os programas dividem.",
             W - 2 * m, P.text);
  }
  y += f_ui.h + 12;

  /* barra: quanto esta ocupado */
  pm = inf.total_kb ? (int)((unsigned long long)(inf.total_kb - inf.livre_kb) * 1000u / inf.total_kb) : 0;
  fill(m, y, W - 2 * m, 14, P.sb_track);
  fill(m, y, (int)((long long)(W - 2 * m) * pm / 1000), 14, cor);
  frame(m, y, W - 2 * m, 14, P.list_b);
  y += 14 + 5;
  snprintf(b, sizeof(b), "Livres: %u MB de %u MB", inf.livre_kb >> 10, inf.total_kb >> 10);
  text_draw(&f_ui, m, y, b, P.text);
  snprintf(b, sizeof(b), "Sistema: %u MB", (inf.kernel_kb + inf.wine_kb) >> 10);
  text_draw(&f_ui, W - m - text_w(&f_ui, b), y, b, P.dim);
  y += f_ui.h + 14;

  /* a lista */
  row_h = f_ui.h + 16;
  btn_w = text_w(&f_ui, "Encerrar") + 28;
  resp_w = text_w(&f_ui, "N\xc3\xa3o") + 32;
  btn_x = W - m - 8 - btn_w;
  nao_x = W - m - 8 - resp_w;
  sim_x = nao_x - 8 - resp_w;
  fec_h = f_ui.h + 14;
  fec_w = text_w(&f_ui, "Agora n\xc3\xa3o") + 36;
  fec_x = W - m - fec_w;
  fec_y = H - 14 - fec_h;
  bot = fec_y - 12;
  row_y = y;
  nvis = (bot - y) / row_h;
  if (nvis > ng) nvis = ng;
  if (nvis < 0) nvis = 0;
  if (sel >= nvis) sel = nvis ? nvis - 1 : 0;
  frame(m, y - 1, W - 2 * m, nvis * row_h + 2, P.list_b);
  for (i = 0; i < nvis; i++) {
    int ry = y + i * row_h, ty = ry + (row_h - f_ui.h) / 2, pergunta = strcmp(conf, g[i].name) == 0 && conf[0];
    unsigned bg = i == sel ? P.list_sel : hover(m, ry, W - 2 * m, row_h) ? P.list_hot : P.list_bg;
    if (pergunta) bg = mixc(P.list_bg, VERMELHO, 40);
    fill(m + 1, ry, W - 2 * m - 2, row_h, bg);
    if (i) fill(m + 1, ry, W - 2 * m - 2, 1, P.list_b);
    if (pergunta) {
      snprintf(b, sizeof(b), "Encerrar %s? %s", g[i].name, aviso_de(g[i].name));
      text_fit(&f_ui, m + 12, ty, b, sim_x - m - 24, P.text);
      btn(sim_x, ry + 4, resp_w, row_h - 8, "Sim", VERMELHO, 0xFFFFFF, VERMELHO);
      btn(nao_x, ry + 4, resp_w, row_h - 8, "N\xc3\xa3o", P.btn, P.text, P.btn_b);
      continue;
    }
    cx = btn_x - 16;
    snprintf(b, sizeof(b), "%u MB", (g[i].kb + 512) >> 10);
    text_draw(&f_ui, cx - text_w(&f_ui, b), ty, b, P.text);
    cx -= text_w(&f_ui, "0000 MB") + 16;
    if (g[i].n > 1) {
      snprintf(b, sizeof(b), "%d processos", g[i].n);
      text_draw(&f_ui, cx - text_w(&f_ui, b), ty, b, P.dim);
    }
    cx -= text_w(&f_ui, "00 processos") + 16;
    text_fit(&f_ui, m + 12, ty, apelido(g[i].name), cx - m - 12, P.text);
    btn(btn_x, ry + 4, btn_w, row_h - 8, "Encerrar", P.btn, P.text, i == sel ? P.focus : P.btn_b);
  }
  if (!ng) text_draw(&f_ui, m + 12, y + 8, "Nenhum programa ocupa mem\xc3\xb3ria que fa\xc3\xa7""a diferen\xc3\xa7""a.", P.dim);

  text_fit(&f_ui, m, fec_y + (fec_h - f_ui.h) / 2, status, fec_x - m - 12, P.dim);
  btn(fec_x, fec_y, fec_w, fec_h, pouca() ? "Agora n\xc3\xa3o" : "Fechar", P.btn, P.text, P.btn_b);

  gui_pixels(0, 0, fbw, fbh, fb, fbw * 4);
  gui_present();
}

static int fb_alloc(void) {
  int w = 0, h = 0;
  unsigned* n;
  k_gui_size(&w, &h);
  if (w < 64) w = 64;
  if (h < 64) h = 64;
  if (fb && w == fbw && h == fbh) return 1;
  n = (unsigned*)malloc((size_t)w * (size_t)h * 4);
  if (!n) return 0;
  if (fb) free(fb);
  fb = n;
  fbw = w;
  fbh = h;
  clip_all();
  return 1;
}

static int wait_ev(gui_event_t* ev, int ms) {
  int raw[4];
  int t = k_gui_event(raw, ms);
  ev->type = -1;
  if (t < 0) return -1;
  ev->type = raw[0];
  ev->x = raw[1];
  ev->y = raw[2];
  ev->key = raw[3];
  return ev->type;
}

/* todos os processos com este nome */
static void encerra(const char* nome_) {
  char nome[32];
  unsigned antes = inf.livre_kb;
  int volta, i, j, r = 0, achou;
  scopy(nome, nome_, sizeof(nome));
  conf[0] = 0;
  snprintf(status, sizeof(status), "Encerrando %s...", nome);
  render();
  /* um filho pode nascer enquanto o pai fecha: ate tres voltas */
  for (volta = 0; volta < 3; volta++) {
    achou = 0;
    for (i = 0; i < ng; i++) {
      unsigned pid[MAXPID];
      int n;
      if (strcmp(g[i].name, nome) != 0) continue;
      achou = 1;
      n = g[i].n;
      for (j = 0; j < n; j++) pid[j] = g[i].pid[j];
      for (j = 0; j < n; j++) {
        r = k_kill(pid[j], 0);
        if (r == -1) break;
      }
      break;
    }
    if (!achou || r == -1) break;
    {
      unsigned t = k_ms();
      while (k_ms() - t < 150u) k_yield();
    }
    load();
  }
  load();
  if (r == -1) snprintf(status, sizeof(status), "O WIN n\xc3\xa3o atendeu o pedido.");
  else if (inf.livre_kb > antes)
    snprintf(status, sizeof(status), "%s encerrado: %u MB de volta.", nome, (inf.livre_kb - antes + 512) >> 10);
  else snprintf(status, sizeof(status), "%s encerrado.", nome);
}

static void pergunta(int i) {
  if (i < 0 || i >= nvis) return;
  sel = i;
  scopy(conf, g[i].name, sizeof(conf));
  status[0] = 0;
}

static void on_down(int x, int y) {
  int i;
  if (x >= fec_x && x < fec_x + fec_w && y >= fec_y && y < fec_y + fec_h) {
    run = 0;
    return;
  }
  if (y < row_y || y >= row_y + nvis * row_h) return;
  i = (y - row_y) / row_h;
  if (conf[0] && strcmp(conf, g[i].name) == 0) {
    if (x >= sim_x && x < sim_x + resp_w) encerra(conf);
    else if (x >= nao_x && x < nao_x + resp_w) conf[0] = 0;
    return;
  }
  conf[0] = 0;
  sel = i;
  if (x >= btn_x && x < btn_x + btn_w) pergunta(i);
}

static void on_key(int k) {
  if (conf[0]) {
    if (k == '\r' || k == '\n' || k == 's' || k == 'S') encerra(conf);
    else if (k == 27 || k == 'n' || k == 'N') conf[0] = 0;
    return;
  }
  if (k == 27) run = 0;
  else if (k == GUI_KEY_UP) sel = clampi(sel - 1, 0, nvis ? nvis - 1 : 0);
  else if (k == GUI_KEY_DOWN) sel = clampi(sel + 1, 0, nvis ? nvis - 1 : 0);
  else if (k == '\r' || k == '\n' || k == GUI_KEY_DEL) pergunta(sel);
}

int main(int argc, char** argv) {
  gui_event_t ev;
  char tit[64];
  int (*k_hov)(int);
  int sw = 0, sh = 0, need = 1;
  unsigned t0;

  k_aren = (int (*)(struct k_arena_info*, struct k_arena_row*, int))k_dl_sym(0, "k_arena", 0);
  if (!k_aren) {
    printf("MEMAVISO: este kernel nao tem k_arena (2026-12-09 em diante)\n");
    return 1;
  }
  if (argc > 1) scopy(motivo, argv[1], sizeof(motivo));
  load(); /* o titulo depende de quanto sobra */
  titulo(tit, sizeof(tit));
  if (gui_open_pct(tit, 36, 58) != 0) {
    printf("MEMAVISO: nao abriu a janela (rode pelo WIN)\n");
    return 1;
  }
  k_hov = (int (*)(int))k_dl_sym(0, "k_gui_hover", 0);
  if (k_hov) k_hov(1);
  k_win_size(&sw, &sh);
  pal_sync();
  ui_font_init(sh >= 1000 ? 24 : sh >= 700 ? 21 : 18);
  f_tit = f_ui;
  f_ui.mem = 0; /* as mascaras ficam com a f_tit */
  ui_font_init(sh >= 1000 ? 16 : sh >= 700 ? 15 : 13);
  if (!fb_alloc()) {
    gui_close();
    return 1;
  }
  tit_pouca = pouca();
  load();
  t0 = k_ms();
  while (run) {
    int t;
    titulo_sync();
    if (need) render();
    need = 0;
    t = wait_ev(&ev, 500);
    if (t < 0) break;
    if (pal_sync()) need = 1;
    if (k_ms() - t0 >= 2000u) {
      load();
      t0 = k_ms();
      need = 1;
    }
    while (t > 0 && run) {
      if (ev.type == GUI_EV_CLOSE) run = 0;
      else if (ev.type == GUI_EV_RESIZE) fb_alloc();
      else if (ev.type == GUI_EV_MOVE || ev.type == GUI_EV_DRAG) {
        g_mx = ev.x;
        g_my = ev.y;
      } else if (ev.type == GUI_EV_DOWN && ev.key == 1) {
        g_mx = ev.x;
        g_my = ev.y;
        on_down(ev.x, ev.y);
      } else if (ev.type == GUI_EV_KEY) on_key(ev.key);
      need = 1;
      t = wait_ev(&ev, 0);
      if (t < 0) run = 0;
    }
  }
  gui_close();
  return 0;
}

/* menus do winui.c: este programa nao tem */
static int mi_enabled(int id) { (void)id; return 0; }
static int mi_checked(int id) { (void)id; return 0; }
