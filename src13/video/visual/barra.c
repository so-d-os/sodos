/* visual/barra.c - barra de tarefas e soltar arquivos nela.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---------------------------------------------------------------------------
 * Barra de tarefas com programas (2026-11-19). Cada programa aberto ganha um
 * botao com icone; varias janelas do mesmo programa ficam empilhadas no mesmo
 * botao (como no Windows) e o clique passa de uma para a outra. Um tracinho
 * embaixo marca o que esta aberto (comprido no da frente). Botao direito
 * fixa ou desafixa o programa: os fixados ficam na barra mesmo fechados (o
 * clique abre) e vao para D:\SODOS\BARRA.CFG, um por linha. Programas do
 * proprio WIN ficam como "#Nome" (#Command, #Explorer...).
 * ------------------------------------------------------------------------- */
#define TB_MAX 16
#define TB_KEY 80
#define TB_CFG "D:\\SODOS\\BARRA.CFG"
struct tb_item {
  char key[TB_KEY];
  char nome[16];
  int fixo, n, foco;
  int nmin;   /* quantas das n estao minimizadas */
};
static struct tb_item tb[TB_MAX];
static int tb_n;
static char tb_fix[TB_MAX][TB_KEY];
static int tb_nfix, tb_fix_lido;

/* minimizar / restaurar e "mostrar desktop" (mais abaixo, depois da barra) */
static void mn_minimiza(int wm, int gw, int como);
static void mn_restaura(int wm, int gw, int sobe);
static int sd_larg(int bar_h);
static int sd_ligado(void);

static int tb_eq(const char* a, const char* b) {
  int i = 0;
  for (;; i++) {
    char x = a[i], y = b[i];
    if (x >= 'a' && x <= 'z') x = (char)(x - 32);
    if (y >= 'a' && y <= 'z') y = (char)(y - 32);
    if (x != y) return 0;
    if (!x) return 1;
  }
}

static void tb_cp(char* d, const char* o, int max) {
  int i = 0;
  while (o[i] && i < max - 1) {
    d[i] = o[i];
    i++;
  }
  d[i] = 0;
}

static void tb_fix_load(void) {
  char b[TB_MAX * TB_KEY];
  int n, i = 0;
  tb_fix_lido = 1;
  tb_nfix = 0;
  n = file_load(TB_CFG, b, (int)sizeof(b) - 1);
  if (n <= 0) return;
  b[n] = 0;
  while (i < n && tb_nfix < TB_MAX) {
    int k = 0;
    while (i < n && (b[i] == '\r' || b[i] == '\n')) i++;
    while (i < n && b[i] != '\r' && b[i] != '\n' && k < TB_KEY - 1) tb_fix[tb_nfix][k++] = b[i++];
    while (i < n && b[i] != '\n') i++;
    tb_fix[tb_nfix][k] = 0;
    if (k > 0) tb_nfix++;
  }
}

static void tb_fix_save(void) {
  char b[TB_MAX * (TB_KEY + 2)];
  int n = 0, i, k;
  for (i = 0; i < tb_nfix; i++) {
    for (k = 0; tb_fix[i][k]; k++) b[n++] = tb_fix[i][k];
    b[n++] = '\r';
    b[n++] = '\n';
  }
  (void)drives_mkdir("D:\\SODOS");
  if (file_save(TB_CFG, b, n) != 0) serial_puts("[visual] BARRA.CFG nao gravou\n");
}

/* nome curto: "D:\X\TELAS.EXE" -> "TELAS"; "#Command" -> "Command";
 * pasta fixada (com \ no fim): "D:\SOURCE\" -> "SOURCE" */
static void tb_nome(const char* key, char* out) {
  const char* b = key;
  int i, k = 0, n = 0, pasta;
  if (key[0] == '#') {
    tb_cp(out, key + 1, 16);
    return;
  }
  while (key[n]) n++;
  pasta = n > 0 && key[n - 1] == '\\';
  if (pasta) n--;
  for (i = 0; i < n; i++)
    if (key[i] == '\\' || key[i] == '/' || key[i] == ':') b = key + i + 1;
  if (pasta) {
    if (b >= key + n) b = key; /* raiz: "D:\" -> "D:" */
    while (b + k < key + n && k < 15) {
      out[k] = b[k];
      k++;
    }
    out[k] = 0;
    return;
  }
  while (b[k] && b[k] != '.' && k < 15) {
    out[k] = b[k];
    k++;
  }
  out[k] = 0;
}

static int tb_add(const char* key, int fixo) {
  int i;
  for (i = 0; i < tb_n; i++)
    if (tb_eq(tb[i].key, key)) return i;
  if (tb_n >= TB_MAX) return -1;
  tb_cp(tb[tb_n].key, key, TB_KEY);
  tb_nome(key, tb[tb_n].nome);
  tb[tb_n].fixo = fixo;
  tb[tb_n].n = 0;
  tb[tb_n].foco = 0;
  tb[tb_n].nmin = 0;
  return tb_n++;
}

/* chave do programa de uma janela */
static void tb_key_wm(const struct wm_win* w, char* key) {
  const char* t = w->title;
  if (w->kind == WM_KIND_MGR) t = "Gerenciador";
  else if (w->kind == WM_KIND_NOTE) t = "Bloco de notas";
  else if (w->kind == WM_KIND_CMD) t = "Command";
  else if (w->kind == WM_KIND_DISP) t = "Configuracoes de tela";
  else if (w->kind == WM_KIND_FONT) t = "Fontes";
  key[0] = '#';
  tb_cp(key + 1, t, TB_KEY - 1);
}

static void tb_key_gui(int g, char* key) {
  int t;
  for (t = 0; gtasks && t < task_n; t++)
    if (gtasks[t].used && (gtasks[t].gid == g || GOWN(g) == t + 1) && gtasks[t].path[0]) {
      tb_cp(key, gtasks[t].path, TB_KEY);
      return;
    }
  key[0] = '#';
  tb_cp(key + 1, gwins[g].title, TB_KEY - 1);
}

/* fixados primeiro (na ordem do arquivo), depois os abertos */
static void tb_monta(void) {
  char key[TB_KEY];
  int i, j;
  if (!tb_fix_lido) tb_fix_load();
  tb_n = 0;
  for (i = 0; i < tb_nfix; i++) (void)tb_add(tb_fix[i], 1);
  for (i = 0; c_wins && i < WM_MAX; i++) {
    if (!c_wins[i].used || run_hidden(&c_wins[i]) || !av_na(i)) continue;
    tb_key_wm(&c_wins[i], key);
    if ((j = tb_add(key, 0)) < 0) continue;
    tb[j].n++;
    if (c_wins[i].min && c_wins[i].min != AV_MIN0) tb[j].nmin++;
    else if (gui_focus < 0 && c_focus && *c_focus == i) tb[j].foco = 1;
  }
  for (i = 0; gwins && i < GUI_MAX; i++) {
    if (!gwins[i].open || gwins[i].panel || !av_na(WM_MAX + i)) continue;
    tb_key_gui(i, key);
    if ((j = tb_add(key, 0)) < 0) continue;
    tb[j].n++;
    if (gwins[i].min && gwins[i].min != AV_MIN0) tb[j].nmin++;
    else if (gui_focus == i) tb[j].foco = 1;
  }
}

/* x do primeiro botao e lado do botao */
static int tb_x0(int w, int scale) {
  int lw = c_start_w > 0 ? c_start_w : 44, cw = FONT_W * scale;
  if (ui_menu_pos == 1) return 10;
  if (ui_th.start_label[0]) return ui_logo_x(w, lw) + lw + 16;   /* "SODOS" dentro do botao */
  return ui_logo_x(w, lw) + lw + 14 + 5 * cw + 24;
}

static int tb_lado(int bar_h) { return bar_h - 12 > 16 ? bar_h - 12 : 16; }

/* Tela estendida: x onde comeca a segunda tela (0 = uma tela so). */
static int tela2_x(void) {
  return (gfx_wide && gfx_wide_x2 && (int)gfx_wide_x2 < (int)gfx_w) ? (int)gfx_wide_x2 : 0;
}

/* Gravacao de tela (kernel/rec.h): onde comeca a segunda tela (0 = uma so). */
int win_tela2_x(void) { return tela2_x(); }

/* Os botoes param antes do relogio da tela principal. */
static int tb_lim(int w) {
  int x2 = tela2_x();
  return (x2 ? x2 : w) - 320;
}

/* botao sob (x, y); -1 = nenhum */
static int tb_em(int x, int y) {
  int w = (int)gfx_w, h = (int)gfx_h, bh = c_bar_h, s, i, x0;
  if (!c_wins || bh <= 0 || y < h - bh || y >= h || fs_ativa()) return -1;
  tb_monta();
  s = tb_lado(bh);
  x0 = tb_x0(w, c_scale > 0 ? c_scale : 1);
  for (i = 0; i < tb_n; i++) {
    int bx = x0 + i * (s + 12);
    if (x >= bx - 4 && x < bx + s + 4) return i;
  }
  return -1;
}

static void tb_icone(const struct tb_item* t, int x, int y, int s, int scale) {
  static const uint32_t cores[6] = { 0x2F6FB0, 0x7A4FB0, 0x2E8B57, 0xB06A2F, 0xA8324A, 0x3A8C99 };
  char l[3];
  uint32_t hsh = 0;
  int i, cw = FONT_W * scale, ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  if (t->key[0] != '#') {
    /* pasta ou arquivo fixado (arrastado do Explorer): icone do tipo */
    int n = 0;
    while (t->key[n]) n++;
    if (n > 0 && t->key[n - 1] == '\\') {
      if (th_desk_icon("PASTA", x, y, s)) return;
    } else if (!app_is_prog(t->key) && !desk_ext_is(t->key, "BAT")) {
      if (th_desk_icon(t->nome, x, y, s) || th_desk_icon("ARQUIVO", x, y, s)) return;
    }
  }
  if (th_desk_icon(t->nome, x, y, s)) return;
  for (i = 0; t->nome[i]; i++) hsh = hsh * 31u + (uint8_t)t->nome[i];
  fill_round(x, y, s, s, s / 5, gui_col(cores[hsh % 6u]));
  l[0] = t->nome[0] ? t->nome[0] : '?';
  if (l[0] >= 'a' && l[0] <= 'z') l[0] = (char)(l[0] - 32);
  l[1] = 0;
  draw_text_t(x + (s - cw) / 2, y + (s - ch) / 2, l, 0xFFFFFFu, scale);
}

static void tb_desenha(int w, int h, int bar_h, int scale) {
  int s = tb_lado(bar_h), x = tb_x0(w, scale), by = h - bar_h, i, lim = tb_lim(w);
  if (!c_wins) return;
  tb_monta();
  for (i = 0; i < tb_n && x + s < lim; i++, x += s + 12) {
    struct tb_item* t = &tb[i];
    int y = by + (bar_h - s) / 2 - 1;
    if (t->foco) fill_round(x - 4, by + 3, s + 8, bar_h - 6, 6, gui_col(UI_BORDER));
    if (t->n > 1) {   /* empilhadas: duas folhas atras */
      if (t->n > 2) fill_round(x + 6, y - 6, s, s, s / 5, gui_col(UI_BORDER));
      fill_round(x + 3, y - 3, s, s, s / 5, gui_col(UI_DIM));
    }
    tb_icone(t, x, y, s, scale);
    if (t->n > 0) {
      /* todas minimizadas: tracinho apagado */
      int lw = t->foco ? s / 2 : 6;
      fill_round(x + (s - lw) / 2, h - 4, lw, 3, 1,
                 gui_col(t->nmin >= t->n ? UI_DIM : UI_ACCENT));
    }
  }
}

/* Onde fica o botao do programa key na barra (a animacao de minimizar vai
 * ate ele). 0 = nao esta a vista: o meio da barra. */
static int tb_botao(const char* key, int* bx, int* by, int* bs) {
  int w = (int)gfx_w, h = (int)gfx_h, bh = c_bar_h > 0 ? c_bar_h : 24, i;
  int s = tb_lado(bh), x = tb_x0(w, c_scale > 0 ? c_scale : 1);
  *bs = s;
  *by = h - bh + (bh - s) / 2 - 1;
  tb_monta();
  for (i = 0; i < tb_n && x + s < tb_lim(w); i++, x += s + 12)
    if (tb_eq(tb[i].key, key)) {
      *bx = x;
      return 1;
    }
  *bx = (w - s) / 2;
  return 0;
}

/* Abre o fixado key (caminho): pasta (com \ no fim) no Explorer, programa
 * pelo wm_exec, o resto pelo programa associado, como no desktop. */
static void tb_abre(const char* key) {
  int n = 0;
  while (key[n]) n++;
  if (n > 0 && key[n - 1] == '\\') {
    if (!wm_open_folder(c_wins, c_focus, c_big, key)) app_status_set("nao achei o EXPLORER.EXE");
  } else if (app_is_prog(key) || desk_ext_is(key, "BAT"))
    wm_exec(c_wins, c_focus, c_big, key);
  else if (linkext_fn && linkext_fn(key) == 0) {
    /* LINKEXT.DLL achou o programa da extensao */
  } else if (desk_is_image(key))
    wm_open_image(c_wins, c_focus, c_big, key);
  else if (desk_is_video(key))
    wm_open_video(c_wins, c_focus, c_big, key);
  else if (desk_is_text(key))
    wm_open_notepad_file(c_wins, c_focus, c_big, key);
  else
    app_status_set("nao sei abrir este arquivo");
}

/* Os programas do proprio WIN (#Command...). 1 = conhece; abre: abre tambem. */
static int tb_interno(const char* key, int abre) {
  static const char* const nome[] = {"#Command", "#Bloco de notas", "#Gerenciador", "#Explorer",
                                     "#Navegador", "#Configuracoes de tela", "#Fontes"};
  int i, n = (int)(sizeof(nome) / sizeof(nome[0]));
  for (i = 0; i < n && !tb_eq(key, nome[i]); i++) { }
  if (i == n) return 0;
  if (!abre) return 1;
  if (i == 0) wm_open_command(c_wins, c_focus, c_big);
  else if (i == 1) wm_open_notepad(c_wins, c_focus, c_big);
  else if (i == 2) wm_open_mgr(c_wins, c_focus, c_big);
  else if (i == 3) wm_open_explorer(c_wins, c_focus, c_big);
  else if (i == 4) wm_open_browser(c_wins, c_focus, c_big);
  else if (i == 5) wm_open_display(c_wins, c_focus, c_big);
  else wm_open_fonts(c_wins, c_focus, c_big);
  return 1;
}

/* Clique num botao da barra. 1 = tratado. Esquerdo: abre o fixado fechado
 * ou traz para a frente a proxima janela do programa. Direito (tb_direito):
 * fixa ou desafixa. */
static int tb_clique(int x, int y) {
  int i = tb_em(x, y), k, prox = -1, prox_gui = 0, achou_foco = 0, prim = -1, prim_gui = 0;
  char key[TB_KEY];
  struct tb_item* t;
  if (i < 0) return 0;
  t = &tb[i];
  if (tb_direito) {
    for (k = 0; k < tb_nfix; k++)
      if (tb_eq(tb_fix[k], t->key)) break;
    if (k < tb_nfix) {
      for (; k + 1 < tb_nfix; k++) tb_cp(tb_fix[k], tb_fix[k + 1], TB_KEY);
      tb_nfix--;
      app_status_set("removido da barra");
    } else if (tb_nfix < TB_MAX) {
      tb_cp(tb_fix[tb_nfix++], t->key, TB_KEY);
      app_status_set("fixado na barra");
    }
    tb_fix_save();
    win_api_dirty = 1;
    return 1;
  }
  if (t->n == 0) {
    if (t->key[0] != '#') tb_abre(t->key);
    else if (!tb_interno(t->key, 1)) app_status_set("nao sei abrir este atalho");
    win_api_dirty = 1;
    return 1;
  }
  /* a janela seguinte do programa, depois da que esta na frente */
  for (k = 0; k < WM_MAX + GUI_MAX; k++) {
    int g = k >= WM_MAX, ix = g ? k - WM_MAX : k, eh_foco;
    if (!av_na(k)) continue;
    if (g) {
      if (!gwins || !gwins[ix].open || gwins[ix].panel) continue;
      tb_key_gui(ix, key);
      eh_foco = gui_focus == ix && !gwins[ix].min;
    } else {
      if (!c_wins[ix].used || run_hidden(&c_wins[ix])) continue;
      tb_key_wm(&c_wins[ix], key);
      eh_foco = gui_focus < 0 && c_focus && *c_focus == ix && !c_wins[ix].min;
    }
    if (!tb_eq(key, t->key)) continue;
    if (prim < 0) {
      prim = ix;
      prim_gui = g;
    }
    if (achou_foco && prox < 0) {
      prox = ix;
      prox_gui = g;
    }
    if (eh_foco) achou_foco = 1;
  }
  if (prox < 0) {
    prox = prim;
    prox_gui = prim_gui;
  }
  if (prox < 0) return 1;
  /* uma janela so, e ela e a da frente: o clique minimiza (como no Windows) */
  if (t->n == 1 && achou_foco) {
    mn_minimiza(prim_gui ? -1 : prim, prim_gui ? prim : -1, 1);
    return 1;
  }
  /* minimizada: volta, crescendo do botao ate o lugar dela */
  if (prox_gui ? gwins[prox].min : c_wins[prox].min) {
    mn_restaura(prox_gui ? -1 : prox, prox_gui ? prox : -1, 1);
    return 1;
  }
  if (prox_gui) {
    gwins[prox].z = ++zseq;
    gui_focus = prox;
    gui_stole = 1;
  } else {
    wm_raise(&c_wins[prox]);
    if (c_focus) *c_focus = prox;
  }
  win_api_dirty = 1;
  return 1;
}

/* ---- arrastar e soltar (o comeco do bloco esta junto do g_cap) ---- */

/* Fixa path na barra (arrastado do Explorer ou do desktop). Atalho .LNK vira
 * o programa dele; pasta fica com \ no fim (o clique abre no Explorer). */
static int dnd_pin(const char* path, int dir) {
  char key[TB_KEY];
  int k, n = 0;
  if (!tb_fix_lido) tb_fix_load();
  if (!dir && desk_ext_is(path, "LNK")) {
    if (!desk_lnk_target(path, key, TB_KEY)) {
      app_status_set("atalho vazio");
      return 0;
    }
  } else {
    while (path[n]) n++;
    if (n == 0 || n >= TB_KEY - 2) {
      app_status_set("caminho longo demais para a barra");
      return 0;
    }
    tb_cp(key, path, TB_KEY);
    if (dir && key[n - 1] != '\\') {
      key[n] = '\\';
      key[n + 1] = 0;
    }
  }
  for (k = 0; k < tb_nfix; k++)
    if (tb_eq(tb_fix[k], key)) {
      app_status_set("ja esta na barra");
      return 1;
    }
  if (tb_nfix >= TB_MAX) {
    app_status_set("barra cheia");
    return 0;
  }
  tb_cp(tb_fix[tb_nfix++], key, TB_KEY);
  tb_fix_save();
  app_status_set("fixado na barra");
  win_api_dirty = 1;
  return 1;
}

/* Entrega path a janela de programa id como GUI_EV_DROP em (x, y) da tela. */
static int dnd_entrega(int id, const char* path, int dir, int x, int y) {
  struct gui_win* gw;
  int ry;
  if (!gwins || id < 0 || id >= GUI_MAX || !gwins[id].open || gwins[id].panel) return 0;
  gw = &gwins[id];
  ry = y - (gw->oy + gw->title_h);
  if (ry < 0) return 0; /* na barra de titulo */
  dnd_cp(dnd.got, path, DND_PATH);
  dnd.got_dir = dir ? 1 : 0;
  dnd.to = id;
  gq_push(gw, GUI_EV_DROP, x - gw->ox, ry, dnd.got_dir);
  win_api_dirty = 1;
  return 1;
}

/* gui_dnd(4): o item novo name do desktop fica no ponto do ultimo soltar */
static void dnd_desk_pos(const char* name) {
  int s = c_icon > 0 ? c_icon : 48, x = dnd.rx - s / 2, y = dnd.ry - s / 2;
  if (x < 0) x = 0;
  if (y < 0) y = 0;
  desk_pos_set_nome(name, x, y);
  desk_dirty = 1;
}

/* O que fica sob (x, y) se soltar agora: GUI_DND_* e, para o desktop, o item
 * pasta sob a seta (*di, -1 nenhum). id: janela de programa. */
#define GUI_DND_BOX 6   /* so aqui no WIN: vira atalho na BOX do ponto */
static int dnd_alvo(struct wm_win* wins, int src, int x, int y, int icon, int ch, int scale, int w,
                    int h, int bar_h, int* id, int* di) {
  int hk = HIT_NONE, i;
  *id = -1;
  *di = -1;
  if (bar_h > 0 && y >= h - bar_h) return GUI_DND_BARRA;
  i = z_top(wins, x, y, &hk);
  /* src -2: um atalho tirado de uma BOX (bx_ic_solta) */
  if (src == -2 && hk != HIT_NONE && hk != HIT_BOX) return GUI_DND_RECUSA;
  if ((hk == HIT_NONE || hk == HIT_BOX) && bx_alvo(x, y, src == -1) >= 0) return GUI_DND_BOX;
  if (src == -2) return GUI_DND_PASTA;
  if (hk == HIT_GUI && i >= 0) {
    *id = i;
    if (i == src) return GUI_DND_PROPRIA;
    if (gwins[i].panel || y < gwins[i].oy + gwins[i].title_h) return GUI_DND_RECUSA;
    return GUI_DND_JANELA;
  }
  if (hk != HIT_NONE) return GUI_DND_RECUSA;
  i = desk_hit(x, y, icon, ch, scale, w, h, bar_h);
  if (i >= 0 && i < desk_n && desk_items[i].dir) *di = i;
  return GUI_DND_PASTA;
}

/* Soltou o item do gui_dnd(1) em (x, y). O resultado fica para a janela de
 * origem ler com gui_dnd(2) quando o GUI_EV_UP chegar la. */
static void dnd_soltar(struct wm_win* wins, int x, int y, int icon, int ch, int scale, int w,
                       int h, int bar_h) {
  int id, di, r = dnd_alvo(wins, dnd.src, x, y, icon, ch, scale, w, h, bar_h, &id, &di);
  dnd.on = 0;
  dnd.rx = x;
  dnd.ry = y;
  dnd.res_dir[0] = 0;
  dnd.res_src = dnd.src;
  if (r == GUI_DND_BOX) {
    /* para o programa de origem e como ir para outra janela: nao move nada */
    r = bx_poe_icone(bx_em(x, y), dnd.path, dnd.dir, 0, x, y) ? GUI_DND_JANELA : GUI_DND_RECUSA;
  } else if (r == GUI_DND_BARRA) {
    if (!dnd_pin(dnd.path, dnd.dir)) r = GUI_DND_RECUSA;
  } else if (r == GUI_DND_JANELA) {
    if (!dnd_entrega(id, dnd.path, dnd.dir, x, y)) r = GUI_DND_RECUSA;
  } else if (r == GUI_DND_PASTA) {
    if (di >= 0) {
      int n = 0;
      dnd_cp(dnd.res_dir, desk_items[di].path, DND_PATH - 2);
      while (dnd.res_dir[n]) n++;
      if (n > 0 && dnd.res_dir[n - 1] != '\\') {
        dnd.res_dir[n] = '\\';
        dnd.res_dir[n + 1] = 0;
      }
    } else if (desk_ensure_root(dnd.res_dir, DND_PATH) == 0)
      r = GUI_DND_PASTA | GUI_DND_DESK;
    else
      r = GUI_DND_RECUSA;
  }
  dnd.res = r;
  win_api_dirty = 1;
}

/* O item levado (path, de src: janela, -1 = desktop), junto da seta, com o
 * que acontece se soltar ali. */
static void dnd_desenha(struct wm_win* wins, const char* path, int dir, int src, int mx, int my,
                        int icon, int ch, int scale, int w, int h, int bar_h) {
  const char* nome = path;
  const char* kind;
  const char* dica = 0;
  char linha[96];
  int i, n, s = icon > 36 ? icon * 2 / 3 : 24, x = mx + 14, y = my + 12, id, di, cw, tw;
  int r = dnd_alvo(wins, src, mx, my, icon, ch, scale, w, h, bar_h, &id, &di);
  for (i = 0; path[i]; i++)
    if ((path[i] == '\\' || path[i] == ':') && path[i + 1]) nome = path + i + 1;
  if (dir) kind = "PASTA";
  else if (desk_ext_is(path, "LNK")) kind = "ATALHO";
  else if (app_is_prog(path) || desk_ext_is(path, "BAT")) kind = "PROGRAMA";
  else if (desk_is_image(path)) kind = "IMAGEM";
  else kind = "ARQUIVO";
  if (x + s > w) x = mx - 14 - s;
  if (y + s + ch + 8 > h) y = my - 12 - s - ch - 8;
  if (!th_desk_icon(kind, x, y, s))
    fill_round(x, y, s, s, s / 5, gui_col(dir ? 0xD9A534u : 0x5A7FB0u));
  if (r == GUI_DND_BARRA) dica = "Fixar na barra";
  else if (r == GUI_DND_BOX) dica = src == -2 ? "Na BOX" : "Atalho na BOX";
  else if (r == GUI_DND_PASTA && src == -2) dica = "Tirar da BOX";
  else if (r == GUI_DND_JANELA) dica = "Soltar na janela";
  else if (r == GUI_DND_RECUSA) dica = "Nao pode soltar aqui";
  else if (r == GUI_DND_PASTA && di >= 0) dica = "Mover para a pasta";
  else if (r == GUI_DND_PASTA) dica = "Area de trabalho";
  n = 0;
  for (i = 0; nome[i] && nome[i] != '\\' && n < 40; i++) linha[n++] = nome[i];
  if (dica) {
    const char* sep = "  > ";
    for (i = 0; sep[i]; i++) linha[n++] = sep[i];
    for (i = 0; dica[i] && n < (int)sizeof(linha) - 1; i++) linha[n++] = dica[i];
  }
  linha[n] = 0;
  cw = FONT_W * scale;
  tw = n * cw + 12;
  {
    int lx = x, ly = y + s + 4;
    if (lx + tw > w) lx = w - tw;
    if (lx < 0) lx = 0;
    fill_round(lx, ly, tw, ch + 6, 4, gui_col(r == GUI_DND_RECUSA ? 0xA8324Au : UI_ACCENT));
    draw_text_t(lx + 6, ly + 3, linha, 0xFFFFFFu, scale);
  }
}

