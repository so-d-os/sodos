/* visual/areas.c - areas de trabalho virtuais, Mostrar desktop.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---------------------------------------------------------------------------
 * Areas de trabalho virtuais (2026-12-11, docs/AREAS.md): AV_N areas, e o
 * monitor mostra uma (av_at). Cada janela tem a sua (av_de); a das outras areas
 * fica com min = AV_MIN0, e assim a pintura, o clique, o foco e a placa a deixam
 * de fora, como uma minimizada. O programa continua rodando.
 *   Ctrl+Win+setas, Win+1..4   mostra outra area
 *   Win+Shift+1..4             leva a janela em foco (e a BOX dela) para la
 * Tudo estatico novo: so com boot, sem TROCA.
 * ------------------------------------------------------------------------- */
static uint8_t av_de[BX_JAN];
static int av_pede;         /* comando AREA n: n, o laco do WIN atende */
static int av_ix[2] = {-1, -1};   /* x dos quadradinhos na barra de cada tela (-1 = nao ha) */
static int av_lw;           /* largura de um */
#define AV_VAO 5

static uint8_t* av_jan(int i) { return &av_de[i]; }

/* Dois monitores (tela estendida): a tela da esquerda e a principal e nao troca
 * de area; so a da direita mostra as AV_N areas. Uma janela (ou BOX) a vista
 * com o centro na esquerda fica com AV_PRINC; levada para a direita, passa a
 * ser da area do monitor (av_reclassifica). O x onde comeca a tela das areas;
 * 0 = uma tela so, ou areas=juntas no [video] do SODOS.CFG (as duas trocam). */
static int av_x2(void) {
  int x2 = tela2_x();
#ifdef AV_TESTE_X2   /* so no teste do QEMU: finge a segunda tela na metade da direita */
  if (!x2) x2 = (int)gfx_w / 2;
#endif
  return x2 && !gpu_areas_juntas() ? x2 : 0;
}

/* a area a aparece no monitor agora */
static int av_ve(int a) { return a == av_at || a == AV_PRINC || a == AV_TODAS; }

/* a area que esta sendo pintada: a do monitor, ou a do print em curso */
static int av_vista(void) { return bx_so >= BX_MAX ? bx_so - BX_MAX : av_at; }
/* o que esta na area a entra na pintura de agora (o print de uma area nao leva
 * a tela principal) */
static int av_na_a(int a) {
  return a == AV_TODAS || a == av_vista() || (a == AV_PRINC && bx_so < BX_MAX);
}
static int av_na(int i) { return av_na_a(av_de[i]); }
/* a area (+ 1) de quem esta na tela principal e a do monitor */
static int av_um(int a) { return (a == AV_PRINC ? av_at : a) + 1; }

static void av_inicio(void) {
  int i;
  av_at = av_pede = 0;
  av_ix[0] = av_ix[1] = -1;
  for (i = 0; i < BX_JAN; i++) av_de[i] = 0;
}

/* o min da janela i (0 = a vaga esta vazia) */
static int* av_min(int i) {
  if (i < WM_MAX) return c_wins && c_wins[i].used ? &c_wins[i].min : 0;
  return gwins && gwins[i - WM_MAX].open ? &gwins[i - WM_MAX].min : 0;
}

/* a janela i some ou volta conforme a area dela */
static void av_acerta(int i) {
  int* m = av_min(i);
  if (!m || av_de[i] == AV_TODAS) return;
  if (av_de[i] == AV_PRINC) {
    if (*m == AV_MIN0) *m = 0;
    return;
  }
  if (av_de[i] != av_at) {
    if (!*m) *m = AV_MIN0;
  } else if (*m == AV_MIN0) {
    *m = 0;
  }
}

static void av_diz(const char* t, int a) {
  char s[48];
  int n = 0;
  while (*t && n < (int)sizeof(s) - 2) s[n++] = *t++;
  s[n++] = (char)('1' + a);
  s[n] = 0;
  app_status_set(s);
}

/* Dois monitores: a janela i, que nao esta numa BOX, vai para a tela das areas
 * se o centro dela esta na principal. */
static void av_pra_direita(int i, int x2) {
  struct bx_jan j;
  if (!x2 || bx_elo[i] || !bx_janela(i, c_wins, &j) || *j.x + j.w / 2 >= x2) return;
  *j.x += x2;
  if (*j.x + j.w > (int)gfx_w && j.w <= (int)gfx_w - x2) *j.x = (int)gfx_w - j.w;
}

/* ... e a BOX k, com as janelas dela */
static void av_box_pra_direita(int k, int x2) {
  struct bx_jan j;
  int i;
  if (!x2 || k < 0 || k >= bx_n || bx[k].x + bx[k].w / 2 >= x2) return;
  bx[k].x += x2;
  for (i = 0; i < BX_JAN; i++)
    if (bx_elo[i] == k + 1 && bx_janela(i, c_wins, &j)) *j.x += x2;
}

/* A janela em foco (BX_JAN; -1 = nenhuma) */
static int av_foco(void) {
  return gui_focus >= 0 ? WM_MAX + gui_focus : c_focus ? *c_focus : -1;
}

/* O monitor passa a mostrar a area n. Com dois monitores, so a tela da direita
 * troca: o que a area n deixou na esquerda vai para a direita, e o foco fica
 * na janela da tela principal em que o usuario esta. */
static void av_vai(int n) {
  int i, x2 = av_x2(), f;
  if (n < 0 || n >= AV_N || n == av_at || !c_wins) return;
  if (mn.pede || mn.n) mn_fim();   /* uma animacao no meio poria min = 0 depois */
  for (i = 0; x2 && i < BX_JAN; i++)
    if (av_de[i] == n) av_pra_direita(i, x2);
  for (i = 0; x2 && i < bx_n; i++)
    if (bx[i].av == n) av_box_pra_direita(i, x2);
  av_at = n;
  for (i = 0; i < BX_JAN; i++) av_acerta(i);
  for (i = 0; i < bx_n; i++) bx[i].hid = (bx[i].hid & 1) | (!av_ve(bx[i].av) ? 2 : 0);
  bx_sel = -1;
  f = av_foco();
  if (!(x2 && f >= 0 && f < BX_JAN && av_de[f] == AV_PRINC && av_min(f) && !*av_min(f)))
    mn_focus_top();
  av_diz(x2 ? "tela da direita: area " : "area ", n);
  win_api_dirty = 1;
}

/* A cada volta do laco, com dois monitores: a janela (ou BOX) a vista com o
 * centro na tela da esquerda fica na principal (AV_PRINC); com o centro na da
 * direita, na area do monitor. Uma tela so: a principal volta a ser uma area. */
static void av_reclassifica(void) {
  struct bx_jan j;
  int i, k, x2 = av_x2(), novo;
  for (k = 0; k < bx_n; k++) {
    if (bx[k].av != AV_PRINC && bx[k].av != av_at) continue;
    novo = x2 && !(bx[k].hid & 1) && bx[k].x + bx[k].w / 2 < x2 ? AV_PRINC
         : x2 && (bx[k].hid & 1) ? bx[k].av : av_at;
    if (novo == bx[k].av) continue;
    bx[k].av = novo;
    for (i = 0; i < BX_JAN; i++)
      if (bx_elo[i] == k + 1 && av_de[i] != AV_TODAS) av_de[i] = (uint8_t)novo;
    win_api_dirty = 1;
  }
  for (i = 0; i < BX_JAN; i++) {
    if (av_de[i] != AV_PRINC && av_de[i] != av_at) continue;
    if (!x2) {
      if (av_de[i] == AV_PRINC) av_de[i] = (uint8_t)av_at;
      continue;
    }
    /* a minimizada fica onde estava; a da BOX segue a BOX */
    if (bx_elo[i] || !bx_janela(i, c_wins, &j) || *j.min) continue;
    novo = *j.x + j.w / 2 < x2 ? AV_PRINC : av_at;
    if (novo != av_de[i]) {
      av_de[i] = (uint8_t)novo;
      win_api_dirty = 1;
    }
  }
}

/* Leva para a area n a janela em foco, com os dialogos do programa; a que esta
 * numa BOX vai com a BOX inteira. O monitor fica onde esta. */
static void av_leva(int n) {
  struct bx_jan j;
  int i, k, dono = 0, f = av_foco(), x2 = av_x2(), princ;
  if (n < 0 || n >= AV_N || f < 0 || !bx_janela(f, c_wins, &j)) return;
  if (av_de[f] == AV_TODAS) return;
  /* dois monitores: a da tela principal vai para a da direita, na area n */
  princ = x2 && av_de[f] == AV_PRINC;
  if (n == av_at && !princ) return;
  if (mn.pede || mn.n) mn_fim();
  k = bx_elo[f] - 1;
  if (k >= 0 && k < bx_n) {
    if (princ) av_box_pra_direita(k, x2);
    bx[k].av = n;
    if (n != av_at) bx[k].hid |= 2;
    bx_sel = -1;
  } else {
    k = -1;
    for (i = 0; f >= WM_MAX && i < GUI_MAX; i++)   /* ha um dialogo: vao todas */
      if (gwins[i].open && gwins[i].pid == gwins[f - WM_MAX].pid &&
          (gwins[i].estilo & GUI_EST_MODELO))
        dono = 1;
  }
  for (i = 0; i < BX_JAN; i++) {
    if (!av_min(i) || av_de[i] == AV_TODAS) continue;
    if (i != f && !(k >= 0 && bx_elo[i] == k + 1) &&
        !(dono && i >= WM_MAX && !gwins[i - WM_MAX].panel &&
          gwins[i - WM_MAX].pid == gwins[f - WM_MAX].pid))
      continue;
    if (princ && k < 0) av_pra_direita(i, x2);
    av_de[i] = (uint8_t)n;
    av_acerta(i);
  }
  mn_focus_top();
  av_diz(k >= 0 ? (princ ? "BOX levada para a direita, area " : "BOX levada para a area ")
                : (princ ? "janela levada para a direita, area " : "janela levada para a area "),
         n);
  win_api_dirty = 1;
}

/* A cada volta do laco do WIN: a janela de outra area que alguem trouxe para a
 * frente (min 0) leva o monitor ate ela. A janela de saida de um programa segue
 * a do programa. */
static void av_vigia(void) {
  int i, t, m = -1, mz = 0;
  if (av_pede) {
    i = av_pede - 1;
    av_pede = 0;
    av_vai(i);
  }
  av_reclassifica();
  for (i = 0; i < BX_JAN; i++) {
    int z, *p;
    if (av_de[i] == AV_TODAS || !(p = av_min(i)) || (av_ve(av_de[i]) && *p != AV_MIN0)) continue;
    if (i < WM_MAX && run_hidden(&c_wins[i])) {
      for (t = 0; t < task_n; t++)
        if (gtasks[t].used && gtasks[t].run == &c_wins[i] && gtasks[t].gid >= 0 &&
            gtasks[t].gid < GUI_MAX && av_de[WM_MAX + gtasks[t].gid] != AV_TODAS)
          av_de[i] = av_de[WM_MAX + gtasks[t].gid];
      av_acerta(i);
      continue;
    }
    if (*p) {
      av_acerta(i);
      continue;
    }
    z = i < WM_MAX ? c_wins[i].z : gwins[i - WM_MAX].z;
    if (m < 0 || z > mz) {
      m = i;
      mz = z;
    }
  }
  if (m >= 0) av_vai(av_de[m]);
}

/* quantas janelas a area a tem */
static int av_quantas(int a) {
  struct bx_jan j;
  int i, n = 0;
  for (i = 0; i < BX_JAN; i++)
    if (av_de[i] == a && bx_janela(i, c_wins, &j)) n++;
  return n;
}

/* A area (+ 1) da janela do Command c. 0 = nao tem. */
static int av_do_command(const struct cmd_con* c) {
  int i;
  for (i = 0; c && c_wins && i < WM_MAX; i++)
    if (c_wins[i].used && c_wins[i].kind == WM_KIND_CMD &&
        c_wins[i].st == (struct app_state*)(void*)c)
      return av_um(av_de[i]);
  return 0;
}

/* A area (+ 1) do programa pid, na tarefa ti: a da janela dele em foco, a de
 * outra dele e, sem so_dele, a de quem o abriu. 0 = ninguem tem janela. */
static int av_do_prog(uint32_t pid, int ti, int so_dele) {
  int i, volta, r;
  for (volta = 0; gwins && pid && volta < (so_dele ? 2 : 3); volta++)
    for (i = 0; i < GUI_MAX; i++) {
      if (!gwins[i].open || gwins[i].panel || av_de[WM_MAX + i] == AV_TODAS) continue;
      if (volta == 0 && (i != gui_focus || gwins[i].pid != pid)) continue;
      if (volta == 1 && gwins[i].pid != pid) continue;
      if (volta == 2 && !mod_chain_has(pid, gwins[i].pid)) continue;
      return av_um(av_de[WM_MAX + i]);
    }
  if (so_dele) return 0;
  r = av_do_command(gtasks[ti].con);
  if (!r && gtasks[ti].run && c_wins) r = av_um(av_de[gtasks[ti].run - c_wins]);
  return r;
}

/* Quem pede (pids v, ou o Command c) tem janela so em areas que o monitor nao
 * mostra: o numero (AV_NUM) da area dele. 0 = esta no monitor, ou nao tem. */
static int av_de_quem(const uint32_t* v, int n, const struct cmd_con* c) {
  int i, q, r = av_do_command(c);
  for (q = 0; !r && q < n; q++) {
    for (i = 0; gwins && i < GUI_MAX; i++) {
      if (!gwins[i].open || gwins[i].panel || !bv_parente(v[q], gwins[i].pid)) continue;
      if (av_ve(av_de[WM_MAX + i])) return 0;
      r = av_de[WM_MAX + i] + 1;
    }
    for (i = 0; !r && gtasks && i < task_n; i++)
      if (gtasks[i].used && gtasks[i].con && bv_parente(v[q], gtasks[i].cpu.pid))
        r = av_do_command(gtasks[i].con);
  }
  return r && r - 1 != av_at && r <= AV_N ? AV_NUM(r - 1) : 0;
}

/* Os quadradinhos das areas na barra, a esquerda da data: cheio = a que o
 * monitor mostra; claro = tem janelas. Devolve o x que sobra. */
static int av_barra(int xr, int xmin, int by, int bar_h, int tela) {
  int a, w = tb_lado(bar_h) * 5 / 8, h, y;
  if (w < 8) w = 8;
  h = w * 11 / 16;
  y = by + (bar_h - h) / 2;
  av_lw = w;
  av_ix[tela] = -1;
  /* dois monitores: a tela principal nao troca, os quadradinhos so na direita */
  if (tela == 0 && av_x2()) return xr;
  if (xr - AV_N * (w + AV_VAO) < xmin) return xr;
  xr -= AV_N * (w + AV_VAO) - AV_VAO;
  av_ix[tela] = xr;
  for (a = 0; a < AV_N; a++) {
    int x = xr + a * (w + AV_VAO), b = w > 12 ? 2 : 1, q = av_quantas(a);
    uint32_t c = gui_col(a == av_vista() ? UI_ACCENT : q ? UI_TEXT : UI_DIM);
    if (a == av_vista()) {
      fill_round(x, y, w, h, 2, c);
      continue;
    }
    fill_rect(x, y, w, b, c);
    fill_rect(x, y + h - b, w, b, c);
    fill_rect(x, y, b, h, c);
    fill_rect(x + w - b, y, b, h, c);
    if (q) fill_rect(x + w / 4, y + h / 3, w / 2, h / 3, c);   /* uma janelinha dentro */
  }
  return xr;
}

/* Clique num quadradinho da barra. 1 = era um. */
static int av_barra_clique(int x, int y) {
  int t, d, bh = c_bar_h;
  if (!c_wins || bh <= 0 || y < (int)gfx_h - bh || y >= (int)gfx_h || fs_ativa()) return 0;
  for (t = 0; t < 2; t++) {
    if (av_ix[t] < 0) continue;
    d = x - av_ix[t] + AV_VAO / 2;
    if (d < 0 || d >= AV_N * (av_lw + AV_VAO)) continue;
    av_vai(d / (av_lw + AV_VAO));
    return 1;
  }
  return 0;
}

/* Comando AREA. op 0: a area do monitor (1..AV_N); 1: mostra a area n; 2:
 * quantas janelas a area n tem. -1 = nao ha essa area, ou o WIN nao abriu. */
int win_area(int op, int n) {
  if (!c_wins) return -1;
  if (op == 0) return av_at + 1;
  if (n < 1 || n > AV_N) return -1;
  if (op == 2) return av_quantas(n - 1);
  av_pede = n;
  win_api_dirty = 1;
  return 0;
}

/* Win+1..4, Win+Shift+1..4 e Ctrl+Win+setas (sc = o scancode). preso: o botao do
 * mouse esta apertado (um arrasto no meio segura a troca). */
static void av_tecla(uint8_t sc, int shift, int preso) {
  if (preso || note_dlg || bxd_tipo) return;
  if (sc == 0x4B || sc == 0x4D) av_vai(av_at + (sc == 0x4D ? 1 : -1));
  else if (shift) av_leva(sc - 0x02);
  else av_vai(sc - 0x02);
}

/* ---- "Mostrar desktop" (canto direito da barra) --------------------------- */
static int sd_larg(int bar_h) {
  int s = bar_h * 3 / 4;
  return s < 14 ? 14 : s;
}

static int sd_vistas(void) {
  int i, n = 0;
  for (i = 0; c_wins && i < WM_MAX; i++)
    if (c_wins[i].used && !c_wins[i].min && !run_hidden(&c_wins[i])) n++;
  for (i = 0; gwins && i < GUI_MAX; i++)
    if (gwins[i].open && !gwins[i].min && !gwins[i].panel) n++;
  return n;
}

static int sd_escondidas(void) {
  int i, n = 0;
  for (i = 0; c_wins && i < WM_MAX; i++)
    if (c_wins[i].used && c_wins[i].min == 2 && av_na(i)) n++;
  for (i = 0; gwins && i < GUI_MAX; i++)
    if (gwins[i].open && gwins[i].min == 2 && av_na(WM_MAX + i)) n++;
  return n;
}

/* Estado 1: nenhuma janela a vista e ha janelas que o botao escondeu. */
static int sd_ligado(void) { return sd_vistas() == 0 && sd_escondidas() > 0; }

/* Estado 0 -> 1: esconde todas as janelas a vista (as que ele escondeu antes
 * e ninguem trouxe de volta viram minimizadas comuns). 1 -> 0: devolve as que
 * ele escondeu, na mesma ordem da pilha. */
static void sd_alterna(void) {
  int i;
  if (sd_vistas() > 0) {
    for (i = 0; c_wins && i < WM_MAX; i++)
      if (c_wins[i].used && c_wins[i].min == 2 && av_na(i)) c_wins[i].min = 1;
    for (i = 0; gwins && i < GUI_MAX; i++)
      if (gwins[i].open && gwins[i].min == 2 && av_na(WM_MAX + i)) gwins[i].min = 1;
    for (i = 0; c_wins && i < WM_MAX; i++)
      if (c_wins[i].used && !c_wins[i].min && !run_hidden(&c_wins[i])) mn_minimiza(i, -1, 2);
    for (i = 0; gwins && i < GUI_MAX; i++)
      if (gwins[i].open && !gwins[i].min && !gwins[i].panel) mn_minimiza(-1, i, 2);
    serial_puts("[visual] mostrar desktop: 1\n");
  } else {
    for (i = 0; c_wins && i < WM_MAX; i++)
      if (c_wins[i].used && c_wins[i].min == 2 && av_na(i)) mn_restaura(i, -1, 0);
    for (i = 0; gwins && i < GUI_MAX; i++)
      if (gwins[i].open && gwins[i].min == 2 && av_na(WM_MAX + i)) mn_restaura(-1, i, 0);
    serial_puts("[visual] mostrar desktop: 0\n");
  }
  win_api_dirty = 1;
}

/* Clique esquerdo no canto da barra. 1 = era o botao. */
static int sd_clique(int x, int y) {
  int bh = c_bar_h;
  int x2 = tela2_x();
  if (!c_wins || bh <= 0 || y < (int)gfx_h - bh || fs_ativa()) return 0;
  if (x < (int)gfx_w - sd_larg(bh) && !(x2 && x >= x2 - sd_larg(bh) && x < x2)) return 0;
  sd_alterna();
  return 1;
}

