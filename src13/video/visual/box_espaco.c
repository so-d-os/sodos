/* visual/box_espaco.c - BOX como espaco de trabalho: fila, entrega, teclado e mouse.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---- a BOX como espaco de trabalho (comando BOX, docs/BOX.md) --------------
 * Um programa esta na BOX em que a janela dele esta, e com ele os programas e
 * comandos que ele roda. BOX ENTRA n liga so um programa (uma sessao do Claude
 * Code, que nao tem janela propria) a caixa n, esteja a janela onde estiver.
 *
 * Quem pede pela API (o Bash do Claude Code roda no Linux) manda os pids do
 * SODOS de quem pediu: o programa, o pai dele... (bashbox.c, SODOS_PIDS). Os
 * outros sao o programa que roda agora ou o Command em que a linha roda. */
#define BV_MAX 16
static struct {
  uint32_t pid;
  int num;   /* a caixa; 0 = BOX SAI: nenhuma, mesmo com a janela numa */
} bv_liga[BV_MAX];
static int bv_prox;
static const char* bv_quem;   /* "12,7": pedido da API; "" = sem os pids */

/* a caixa num foi fechada (0 = o WIN abriu: todas) */
static void bv_esquece(int num) {
  int i;
  for (i = 0; i < BV_MAX; i++)
    if (!num || bv_liga[i].num == num) bv_liga[i].pid = 0;
  bv_ent_zera(num);
}


static int bx_de_num(int num) {
  int k;
  if (num > BX_MAX && num <= BX_MAX + AV_N) {   /* uma area: a tela inteira */
    struct wmbox* b = &bx[k = num - 1];
    b->x = av_x2();   /* dois monitores: a area e so a tela da direita */
    b->y = -bx_th();
    b->w = (int)gfx_w - b->x;
    b->h = (int)gfx_h + bx_th();
    b->z = 0;
    b->max = 1;   /* nao adota janelas */
    b->num = num;
    b->av = k - BX_MAX;
    b->hid = b->av != av_at;
    return k;
  }
  for (k = 0; k < bx_n; k++)
    if (num > 0 && bx[k].num == num) return k;
  return -1;
}

/* a janela i e da caixa (ou da area) k */
static int bv_da(int k, int i) {
  return k < BX_MAX ? bx_elo[i] == k + 1 : *av_jan(i) == k - BX_MAX;
}

/* a caixa ou area num nao esta no monitor */
static int av_num_fora(int num) {
  int k = bx_de_num(num);
  return k >= 0 && !av_ve(bx[k].av);
}

static int bv_parente(uint32_t a, uint32_t b) {
  return a && b && (mod_chain_has(a, b) || mod_chain_has(b, a));
}

/* os pids de quem pede, do mais perto para o mais longe */
static int bv_pids(uint32_t* v, int max) {
  const char* s = bv_quem;
  int n = 0;
  if (!s) {
    v[0] = kt_in_thread() ? kt_cur_pid() : mod_current_pid();
    return v[0] ? 1 : 0;
  }
  while (*s && n < max) {
    uint32_t p = 0;
    while (*s >= '0' && *s <= '9') p = p * 10u + (uint32_t)(*s++ - '0');
    if (p) v[n++] = p;
    while (*s && (*s < '0' || *s > '9')) s++;
  }
  return n;
}

static int bv_do_command(const struct cmd_con* c) {
  int i;
  for (i = 0; c && c_wins && i < WM_MAX; i++)
    if (c_wins[i].used && c_wins[i].kind == WM_KIND_CMD &&
        c_wins[i].st == (struct app_state*)(void*)c && bx_elo[i])
      return bx[bx_elo[i] - 1].num;
  return 0;
}

/* a caixa da janela do programa pid (0 = nenhuma) */
static int bv_da_janela(uint32_t pid) {
  int i, r;
  for (i = 0; gwins && i < GUI_MAX; i++)
    if (gwins[i].open && bx_elo[WM_MAX + i] && bv_parente(pid, gwins[i].pid))
      return bx[bx_elo[WM_MAX + i] - 1].num;
  for (i = 0; gtasks && i < TASK_MAX; i++) {
    if (!gtasks[i].used || !bv_parente(pid, gtasks[i].cpu.pid)) continue;
    r = bv_do_command(gtasks[i].con);
    if (r) return r;
    if (c_wins && gtasks[i].run) {
      int w = (int)(gtasks[i].run - c_wins);
      if (w >= 0 && w < WM_MAX && bx_elo[w]) return bx[bx_elo[w] - 1].num;
    }
  }
  return 0;
}

/* httpd: de quem e o pedido da API que vai rodar. Devolve o de antes. */
const char* win_box_quem(const char* pids) {
  const char* antes = bv_quem;
  bv_quem = pids;
  return antes;
}

static int av_de_quem(const uint32_t* v, int n, const struct cmd_con* c);
/* A BOX de quem pede agora (o numero dela; AV_NUM(a) = a area a); 0 = nenhuma. */
int win_box_minha(void) {
  uint32_t v[8];
  int n, i, j, r;
  if (!c_wins) return 0;
  for (i = 0; i < bx_n; i++)
    if (!bx[i].hid) bx_adota(i, c_wins);
  n = bv_pids(v, 8);
  for (i = 0; i < n; i++)
    for (j = 0; j < BV_MAX; j++)
      if (bv_liga[j].pid == v[i]) return bx_de_num(bv_liga[j].num) < 0 ? 0 : bv_liga[j].num;
  for (i = 0; i < n; i++)
    if ((r = bv_da_janela(v[i])) != 0) return r;
  if (!n && !bv_quem && (r = bv_do_command(cons_cap)) != 0) return r;
  /* a janela dele esta numa area que o monitor nao mostra: a tela dele e ela */
  return av_de_quem(v, n, !n && !bv_quem ? cons_cap : 0);
}

/* O usuario arrastou uma janela para a caixa k: desfaz o BOX SAI dos programas
 * dela (senao o SAI valia para sempre e arrastar nao tinha efeito). */
static void bv_arrastou(int k) {
  int j;
  for (j = 0; j < BV_MAX; j++)
    if (bv_liga[j].pid && !bv_liga[j].num && bv_da_janela(bv_liga[j].pid) == bx[k].num)
      bv_liga[j].pid = 0;
}

/* BOX ENTRA num / BOX SAI (0) / BOX AUTO (-1: a da janela, sem ENTRA nem SAI).
 * 0 ok; -1 nao ha essa caixa; -2 quem pede nao e um programa (o prompt). */
int win_box_entra(int num) {
  uint32_t v[8];
  int j;
  if (num > 0 && bx_de_num(num) < 0) return -1;
  if (bv_pids(v, 8) < 1) return -2;
  for (j = 0; j < BV_MAX && bv_liga[j].pid != v[0]; j++) { }
  if (j < BV_MAX) bv_liga[j].pid = 0;
  /* sair sem estar em nenhuma so desfaz o ENTRA: o automatico volta a valer */
  if (num < 0 || (num == 0 && !win_box_minha())) return 0;
  if (j == BV_MAX)
    for (j = 0; j < BV_MAX && bv_liga[j].pid; j++) { }
  if (j == BV_MAX) /* sem vaga: a de um programa que ja fechou */
    for (j = 0; j < BV_MAX && mod_pid_vivo(bv_liga[j].pid); j++) { }
  if (j == BV_MAX) j = bv_prox++ % BV_MAX;
  bv_liga[j].pid = v[0];
  bv_liga[j].num = num;
  return 0;
}

/* a parte da caixa abaixo do titulo: a "tela" dela */
static void bv_tela(int k, int* x, int* y, int* w, int* h) {
  *x = bx[k].x;
  *y = bx[k].y + bx_th();
  *w = bx[k].w;
  *h = bx[k].h - bx_th();
  if (*x < 0) { *w += *x; *x = 0; }
  if (*y < 0) { *h += *y; *y = 0; }
  if (*x + *w > (int)gfx_w) *w = (int)gfx_w - *x;
  if (*y + *h > (int)gfx_h) *h = (int)gfx_h - *y;
}

struct bv_txt {
  char* d;
  int n, max;
};
static void bv_s(struct bv_txt* t, const char* s) {
  while (*s && t->n < t->max - 1) t->d[t->n++] = *s++;
  t->d[t->n] = 0;
}
static void bv_n(struct bv_txt* t, int v) {
  char num[16];
  num[bx_num(num, v)] = 0;
  bv_s(t, num);
}
/* nome de arquivo ou de janela: sem caracteres de controle */
static void bv_nome(struct bv_txt* t, const char* s) {
  for (; *s && t->n < t->max - 1; s++)
    t->d[t->n++] = (unsigned char)*s < 32 ? ' ' : *s;
  t->d[t->n] = 0;
}

static void bv_arquivos(struct bv_txt* t, int k) {
  int i, n = 0;
  for (i = 0; bx_ic && i < BX_IC_MAX; i++) {
    if (bx_ic[i].num != bx[k].num) continue;
    bv_s(t, "  ");
    bv_nome(t, bx_ic[i].it.path);
    bv_s(t, bx_ic[i].it.dir ? "\\\n" : "\n");
    n++;
  }
  if (!n) bv_s(t, "  (nenhum)\n");
}

/* ---- etapa 2: o que nasce na BOX, e o teclado e o mouse dela (docs/BOX.md) --
 * Um programa aberto de dentro de uma BOX nasce nela. O que a IA abre ou clica
 * (quieto) nao tira o foco do usuario: as janelas sobem so entre as da caixa.
 *
 * TECLA e MOUSE de quem esta numa BOX nao passam pelo teclado e pelo mouse de
 * verdade: vao para uma fila (bv_q), e o laco do WIN entrega cada evento direto
 * na fila da janela (bv_bomba). gui_focus, c_focus e sys_mx/sys_my sao do
 * usuario e ficam como estao. Cada BOX tem a sua janela do teclado (jan) e a
 * sua seta, laranja. */
#define BV_Q 1024
struct bv_ev {
  uint8_t num, tipo;   /* a BOX; 0 = tecla, 1 = rato */
  uint8_t mods, ch;    /* tecla: 1 Shift 2 Ctrl 4 Alt, letra. rato: mods = botoes */
  uint16_t sc;         /* scancode (0x100 = com E0); 0 = so a letra */
  int16_t x, y;        /* rato, contados do canto da tela da BOX */
};
static struct bv_ev bv_q[BV_Q];
static uint32_t bv_qh, bv_qt;
static uint32_t bv_tmo;   /* desde quando a janela esta com a fila cheia */

static struct bv_ent {
  int usado;             /* a seta ja tem lugar */
  int jan;               /* janela do teclado + 1 (0 = a da frente) */
  int x, y, btn;         /* a seta: o que ja foi entregue */
  int lx, ly, lb;        /* ... e o ultimo pedido posto na fila */
  int cap, capb;         /* janela + 1 com o botao apertado, e qual botao */
  int arr, ox, oy;       /* arrastando a janela cap pelo titulo */
  int ic;                /* atalho + 1 apertado */
  int vis;               /* a seta aparece */
  int rato;              /* o mouse do usuario esta na caixa: ela espera */
  uint32_t t;            /* ultimo uso */
  uint32_t dono[4];      /* pids de quem pediu: a janela dele nao e alvo */
  int nd;
} bv_e[BX_MAX + 1 + AV_N];
#define BV_SETA_MS 30000u

static void bv_ent_zera(int num) {
  int i;
  for (i = 0; i <= BX_MAX + AV_N; i++)
    if (!num || i == num) gui_zero(&bv_e[i], (uint32_t)sizeof(bv_e[i]));
  if (!num) bv_qt = bv_qh;
}

static int* bv_pz(int i) {   /* o z da janela i, ou 0 se a vaga esta vazia */
  if (i < WM_MAX) return c_wins && c_wins[i].used ? &c_wins[i].z : 0;
  return gwins && gwins[i - WM_MAX].open ? &gwins[i - WM_MAX].z : 0;
}

/* Poe a janela i por cima das outras da caixa k, sem passar as de fora que
 * estao na frente da caixa (as do usuario). nova: i acabou de nascer, com o z
 * mais alto de todos. */
static void bv_sobe(int k, int i, int nova) {
  int a, ref = bx[k].z, *z, *zi = bv_pz(i);
  if (!zi) return;
  for (a = 0; a < BX_JAN; a++)
    if (a != i && bv_da(k, a) && (z = bv_pz(a)) != 0 && *z > ref) ref = *z;
  if (!nova && *zi > ref) return;
  for (a = 0; a < BX_JAN; a++)
    if (a != i && (z = bv_pz(a)) != 0 && *z > ref) ++*z;
  for (a = 0; a < bx_n; a++)
    if (bx[a].z > ref) bx[a].z++;
  *zi = ref + 1;
  zseq++;
  win_api_dirty = 1;
}

/* Tamanho e lugar de uma janela nova (h com o titulo th) dentro da BOX. */
static void bv_lugar(int i, int num, int th, int* x, int* y, int* w, int* h) {
  int k = bx_de_num(num), ax, ay, aw, ah, a, n = 0;
  if (k < 0 || k >= BX_MAX) return;   /* numa area: o lugar de sempre */
  bx_area(i, k, &ax, &ay, &aw, &ah);
  for (a = 0; a < BX_JAN; a++)
    if (a != i && bx_elo[a] == k + 1 && bv_pz(a)) n++;
  n %= 6;
  if (*w > aw * 9 / 10) *w = aw * 9 / 10;
  if (*h > ah * 9 / 10) *h = ah * 9 / 10;
  if (*w < 160) *w = 160;
  if (*h < th + 48) *h = th + 48;
  *x = ax + 12 + n * 28;
  *y = ay + 8 + n * 28;
  if (*x + *w > ax + aw) *x = ax + aw - *w;
  if (*y + *h > ay + ah) *y = ay + ah - *h;
  if (*x < ax) *x = ax;
  if (*y < ay) *y = ay;
}

/* A janela i acabou de nascer: fica na BOX num (0 = em nenhuma; a vaga podia
 * ter sido de outra). */
static void bv_poe(int i, int num, int quieto) {
  int k = bx_de_num(num), oc;
  if (i < 0 || i >= BX_JAN) return;
  bx_elo[i] = 0;
  *av_jan(i) = (uint8_t)av_at;
  if (k < 0) return;
  if (k < BX_MAX) bx_elo[i] = (uint8_t)(k + 1);
  *av_jan(i) = (uint8_t)bx[k].av;
  if (i < WM_MAX) {
    struct wm_win* w = &c_wins[i];
    bv_lugar(i, num, c_title_h, &w->x, &w->y, &w->w, &w->h);
  }
  oc = k < BX_MAX && (bx[k].hid & 1) ? BX_MIN0 + num : !av_ve(bx[k].av) ? AV_MIN0 : 0;
  if (oc && i < WM_MAX) c_wins[i].min = oc;
  else if (oc) gwins[i - WM_MAX].min = oc;
  if (quieto) {
    bv_sobe(k, i, 1);
    if (i < WM_MAX || !gwins[i - WM_MAX].panel) bv_e[num].jan = i + 1;
  }
  win_api_dirty = 1;
}

static int bv_tem_janela(uint32_t pid) {
  int i;
  for (i = 0; pid && gwins && i < GUI_MAX; i++)
    if (gwins[i].open && gwins[i].pid == pid) return 1;
  return 0;
}

/* O pedido de abertura nao veio do usuario: e da API (o Claude), do teclado ou
 * do mouse da BOX, ou de um programa em que o usuario nao esta. */
static int bv_pedido_quieto(void) {
  uint32_t v[8];
  if (bv_quieto || bv_quem) return 1;
  if (bv_pids(v, 8) < 1 || !bv_tem_janela(v[0])) return 0;
  return !(gui_focus >= 0 && gui_focus < GUI_MAX && bv_parente(v[0], gwins[gui_focus].pid));
}

static int av_do_prog(uint32_t pid, int ti, int so_dele);
/* A BOX (ou area) em que nasce a janela que a tarefa ti abre agora; 0 = nenhuma. */
static int bv_nova(int ti, int* quieto) {
  uint32_t pid = mod_current_pid();
  int r = 0, i;
  *quieto = 0;
  if (!c_wins || !gtasks || ti < 0 || ti >= TASK_MAX) return 0;
  r = bv_tar[ti] & 15;
  *quieto = (bv_tar[ti] & 0x80) != 0;
  if (!r) r = bv_do_command(gtasks[ti].con);
  /* outra janela do programa, ou a do programa que o abriu */
  for (i = 0; !r && gwins && i < GUI_MAX; i++)
    if (gwins[i].open && bx_elo[WM_MAX + i] && mod_chain_has(pid, gwins[i].pid))
      r = bx[bx_elo[WM_MAX + i] - 1].num;
  /* a area em que o programa (ou quem o abriu) ja tem janela */
  if (!r || r > BX_MAX) {
    i = av_do_prog(pid, ti, r != 0);
    if (i && (r || i - 1 != av_at)) r = AV_NUM(i - 1);
  }
  if (bx_de_num(r) < 0) return 0;
  /* O usuario esta no programa: a janela nova ganha o foco, como sempre. Esta em
   * outro, e o programa ja tinha janela: e a IA que mexe nele, sem tirar o foco. */
  if (gui_focus >= 0 && gui_focus < GUI_MAX && gwins[gui_focus].open) {
    if (gwins[gui_focus].pid == pid) *quieto = 0;
    else if (bv_tem_janela(pid)) *quieto = 1;
  }
  if (av_num_fora(r)) *quieto = 1;   /* noutra area: o foco fica com o usuario */
  return r;
}

/* Em volta de abrir um programa ou arquivo a pedido de quem esta na BOX num:
 * o que abrir nasce nela. quieto: o foco volta para onde estava. */
static struct {
  uint8_t antes[WM_MAX];
  int gf, f, jan;
} bv_ab;

static void bv_abre(int num, int quieto) {
  int i;
  bv_nasce = 0;
  if (!c_wins || bx_de_num(num) < 0) return;
  for (i = 0; i < WM_MAX; i++) bv_ab.antes[i] = c_wins[i].used != 0;
  bv_ab.gf = gui_focus;
  bv_ab.f = c_focus ? *c_focus : -1;
  bv_ab.jan = bv_e[num].jan;
  bv_nasce = num;
  bv_quieto = quieto || av_num_fora(num);
}

static void bv_abriu(void) {
  int i, num = bv_nasce, q = bv_quieto, jp = bv_e[num].jan;
  bv_nasce = 0;
  bv_quieto = 0;
  if (!num || !c_wins) return;
  for (i = 0; i < WM_MAX; i++)
    if (c_wins[i].used && !bv_ab.antes[i]) bv_poe(i, num, q);
  if (!q) return;
  if (jp > WM_MAX && jp != bv_ab.jan) {
    /* o programa ja abriu a janela dele: ela, e nao o Command, fica na frente */
    bv_e[num].jan = jp;
    if (bx_de_num(num) >= 0) bv_sobe(bx_de_num(num), jp - 1, 1);
  }
  gui_stole = 0;
  if (bv_ab.gf >= 0 && gwins && gwins[bv_ab.gf].open && !gwins[bv_ab.gf].min) {
    gui_focus = bv_ab.gf;
    if (c_focus) *c_focus = -1;
  } else if (bv_ab.f >= 0 && bv_ab.f < WM_MAX && c_wins[bv_ab.f].used && !c_wins[bv_ab.f].min) {
    gui_focus = -1;
    if (c_focus) *c_focus = bv_ab.f;
  }
  win_api_dirty = 1;
}

/* a janela i da BOX recebe teclas e cliques? (a minimizada junto com a BOX sim) */
static int bv_usavel(int k, int i) {
  struct bx_jan j;
  if (!bv_da(k, i) || !bx_janela(i, c_wins, &j)) return 0;
  return !*j.min || *j.min == AV_MIN0 || *j.min == BX_MIN0 + bx[k].num;
}

/* A janela que recebe o teclado da BOX: a ultima clicada por ela, ou a da
 * frente que nao e de quem pede. Com um dialogo aberto por cima, ele. -1 = nao ha. */
static int bv_alvo(int k) {
  struct bv_ent* e = &bv_e[bx[k].num];
  int i, a = e->jan - 1, m = -1, *z;
  if (a < 0 || a >= BX_JAN || !bv_usavel(k, a)) {
    a = -1;
    for (i = 0; i < BX_JAN; i++) {
      int q, meu = 0;
      if (!bv_usavel(k, i)) continue;
      for (q = 0; i >= WM_MAX && q < e->nd; q++)
        if (bv_parente(e->dono[q], gwins[i - WM_MAX].pid)) meu = 1;
      if (meu || !(z = bv_pz(i)) || (a >= 0 && *z < m)) continue;
      a = i;
      m = *z;
    }
  }
  if (a < WM_MAX) return a;
  m = -1;
  for (i = 0; gui_owner && i < GUI_MAX; i++) {
    int t = gui_owner[i] - 1;
    if (!gwins[i].open || !(gwins[i].estilo & GUI_EST_MODELO) || t < 0 || t >= TASK_MAX) continue;
    if (!gtasks[t].used || gtasks[t].gid != a - WM_MAX || i == a - WM_MAX) continue;
    if (m < 0 || gwins[i].z > gwins[m].z) m = i;
  }
  return m >= 0 ? WM_MAX + m : a;
}

static void bv_nome_jan(int a, char* d, int max) {
  wm_copy_str(d, max, a < WM_MAX ? c_wins[a].title : gwins[a - WM_MAX].title);
}

/* ---- a fila ---- */
static int bv_cabe(int n) { return (uint32_t)n <= BV_Q - (bv_qh - bv_qt); }

static void bv_por(const struct bv_ev* e) {
  bv_q[bv_qh % BV_Q] = *e;
  bv_qh++;
}

/* TECLA de quem esta na BOX num. nome: o titulo da janela que vai receber.
 * 0 ok; -1 nao ha essa caixa; -2 nao ha janela nela; -3 fila cheia. */
int win_box_tecla(int num, const struct win_box_key* v, int n, char* nome, int max) {
  int k = bx_de_num(num), a, i;
  struct bv_ev e;
  if (!c_wins || k < 0) return -1;
  if (!bx[k].hid) bx_adota(k, c_wins);
  bv_e[num].nd = bv_pids(bv_e[num].dono, 4);
  a = bv_alvo(k);
  if (a < 0) return -2;
  bv_nome_jan(a, nome, max);
  if (!bv_cabe(n)) return -3;
  e.num = (uint8_t)num;
  e.tipo = 0;
  e.x = e.y = 0;
  for (i = 0; i < n; i++) {
    e.mods = v[i].mods;
    e.ch = v[i].ch;
    e.sc = v[i].sc;
    bv_por(&e);
  }
  win_api_dirty = 1;
  return 0;
}

/* MOUSE de quem esta na BOX num: como o mouse_api_seq, com x y contados do
 * canto dela. Sem move, vale o ultimo lugar, que volta em x, y. 0 ok; -1 nao ha
 * essa caixa; -3 fila cheia; -4 fora dela. */
int win_box_mouse(int num, int* x, int* y, int move, const uint8_t* btn, int n) {
  int k = bx_de_num(num), i, qt = n > 0 ? n : (move ? 1 : 0), tx, ty, tw, th;
  struct bv_ent* b;
  struct bv_ev e;
  if (!c_wins || k < 0) return -1;
  bv_tela(k, &tx, &ty, &tw, &th);
  b = &bv_e[num];
  if (!b->usado) {
    b->usado = 1;
    b->lx = b->x = tw / 2;
    b->ly = b->y = th / 2;
  }
  if (move && (*x < 0 || *y < 0 || *x >= tw || *y >= th)) return -4;
  if (!bv_cabe(qt)) return -3;
  if (move) {
    b->lx = *x;
    b->ly = *y;
  }
  *x = b->lx;
  *y = b->ly;
  if (!qt) return 0;
  b->vis = 1;   /* ja: a entrega espera se a janela estiver ocupada */
  b->t = (uint32_t)irq_ticks();
  if (!bx[k].hid) bx_adota(k, c_wins);
  b->nd = bv_pids(b->dono, 4);
  e.num = (uint8_t)num;
  e.tipo = 1;
  e.ch = 0;
  e.sc = 0;
  e.x = (int16_t)b->lx;
  e.y = (int16_t)b->ly;
  for (i = 0; i < qt; i++) {
    if (n > 0) b->lb = btn[i];
    e.mods = (uint8_t)b->lb;
    bv_por(&e);
  }
  win_api_dirty = 1;
  return 0;
}

/* ---- entrega ---- */

/* letra do evento: as teclas com nome ({ENTER}, {TAB}...) vem so com o codigo */
static int bv_letra(const struct bv_ev* e) {
  if (e->ch) return e->ch;
  switch (e->sc) {
    case 0x01: return 27;
    case 0x0E: return '\b';
    case 0x0F: return '\t';
    case 0x1C: return '\n';
    case 0x39: return ' ';
  }
  return 0;
}

static int bv_fn(const struct bv_ev* e) {   /* F1..F12 = 0..11; -1 nao e */
  if (e->sc >= 0x3B && e->sc <= 0x44) return e->sc - 0x3B;
  return e->sc == 0x57 || e->sc == 0x58 ? 10 + (e->sc - 0x57) : -1;
}

/* Como o laco do WIN traduz a tecla para uma janela de programa (GUI_EV_KEY). */
static int bv_gui_tecla(const struct bv_ev* e, int* mods) {
  int c, fn = bv_fn(e);
  *mods = e->mods & 7;
  if ((e->sc & 0x100) && e->sc != 0x11C) return gui_key_ext((uint8_t)e->sc);
  *mods = e->mods & 3;
  if (fn >= 0) return 0x111 + fn;
  c = bv_letra(e);
  *mods = 0;
  if (c == 27) return 27;
  if (c == '\n' || c == '\r') c = (e->mods & 2) ? '\n' : '\r';
  if ((c == '\r' || c == '\t' || c == '\b') && (e->mods & 1)) *mods = 1;
  if (e->mods & 2) {
    int l = c | 0x20;
    if (l >= 'a' && l <= 'z') {
      *mods = e->mods & 3;
      c = l - 'a' + 1;
      if (l == 'h' || l == 'i' || l == 'j' || l == 'm') c = 0x140 + c;
    }
  }
  return c;
}

/* Ctrl+V numa janela de programa que nao trata a area de transferencia: como
 * o gui_paste_start, mas sem depender do foco do usuario. */
static char* bv_cola;   /* CLIP_MAX (kmalloc) */
static int bv_cola_n, bv_cola_i, bv_cola_jan;
static uint32_t bv_cola_t;   /* quando andou pela ultima vez */

static void bv_cola_comeca(int g) {
  int n, k, m = 0;
  if (!bv_cola) bv_cola = (char*)kmalloc(CLIP_MAX);
  if (!bv_cola) return;
  n = clip_get(bv_cola, CLIP_MAX);
  while (n > 0 && (bv_cola[n - 1] == '\n' || bv_cola[n - 1] == '\r')) n--;
  for (k = 0; k < n; k++) {
    unsigned char c = (unsigned char)bv_cola[k];
    if (c == '\n' || c == '\t') c = ' ';
    if (c >= 32 && c != 127) bv_cola[m++] = (char)c;
  }
  bv_cola_n = m;
  bv_cola_i = 0;
  bv_cola_jan = g;
  bv_cola_t = (uint32_t)irq_ticks();
}

/* 1 = ainda ha o que colar */
static int bv_cola_anda(void) {
  struct gui_win* g;
  if (bv_cola_i >= bv_cola_n) return 0;
  g = &gwins[bv_cola_jan];
  if (!g->open || (uint32_t)irq_ticks() - bv_cola_t > 5000u) {   /* fechou ou travou */
    bv_cola_n = bv_cola_i = 0;
    return 0;
  }
  if (g->qn < GUI_Q - 8) bv_cola_t = (uint32_t)irq_ticks();
  while (bv_cola_i < bv_cola_n && g->qn < GUI_Q - 8)
    gq_push(g, GUI_EV_KEY, 0, 0, (unsigned char)bv_cola[bv_cola_i++]);
  win_api_dirty = 1;
  return bv_cola_i < bv_cola_n;
}

/* Fecha a janela do WIN i, como o X do titulo. */
static void bv_fecha(int i) {
  if (c_wins[i].kind == WM_KIND_NOTE && note_dirty) note_save();
  task_forget_win(&c_wins[i]);
  if (c_wins[i].st) {
    kfree(c_wins[i].st);
    c_wins[i].st = 0;
  }
  if (app_win == &c_wins[i]) app_win = 0;
  c_wins[i].used = 0;
  bx_elo[i] = 0;
  if (c_focus && *c_focus == i) {
    *c_focus = -1;
    mn_focus_top();
  }
  win_api_dirty = 1;
}

/* Tecla para um Command. 0 = a fila do programa dele esta cheia. */
static int bv_cmd_tecla(int i, const struct bv_ev* e) {
  struct wm_win* w = &c_wins[i];
  struct cmd_con* cc = (struct cmd_con*)w->st;
  int c = bv_letra(e), ext = (e->sc & 0x100) && e->sc != 0x11C, l = c | 0x20;
  uint8_t sc = (uint8_t)e->sc;
  if (!cc) return 1;
  if (cc->tty) {
    if (cc->tty->kn >= TTY_KQ - 2) return 0;
    if (ext) c = tty_key_of(sc, 1, 0);
    else if (bv_fn(e) >= 0) c = KEY_F(bv_fn(e) + 1);
    else if ((e->mods & 2) && l >= 'a' && l <= 'z') c = l - 'a' + 1;
    tty_push(cc->tty, c);
    return 1;
  }
  if (ext) {
    if (sc == 0x48) cmd_hist(w, 1);
    else if (sc == 0x50) cmd_hist(w, -1);
    else if (sc == 0x53) (void)cmd_key(w, 0x7f);
    else if (sc == 0x49) cmd_scroll(cc, -10);
    else if (sc == 0x51) cmd_scroll(cc, 10);
    else if (sc == 0x4B || sc == 0x4D || sc == 0x47 || sc == 0x4F)
      cmd_move(cc, sc, e->mods & 1);
    return 1;
  }
  if (bv_fn(e) >= 0) return 1;
  if (c == 27) {
    cmd_set_input(cc, "");
    return 1;
  }
  if ((e->mods & 2) && l >= 'a' && l <= 'z') {
    if (l == 'c') cmd_clip_copy(cc);
    if (l == 'v') cmd_paste(cc);
    return 1;
  }
  if (c && cmd_key(w, (char)c)) bv_fecha(i);   /* EXIT */
  return 1;
}

/* Tecla para o Bloco de notas do WIN. */
static void bv_nota_tecla(int i, const struct bv_ev* e) {
  struct wm_win* w = &c_wins[i];
  int c = bv_letra(e), top = c_title_h + note_menubar_h(bx_ic_ch());
  uint8_t sc = (uint8_t)e->sc;
  if (note_missing) {
    note_buf[0] = 0;
    note_len = note_caret = 0;
    note_anc = -1;
    note_missing = 0;
  }
  if ((e->sc & 0x100) && e->sc != 0x11C) {
    if (sc == 0x53) {
      if (!note_del_sel() && note_caret < note_len) {
        note_anc = note_caret + 1;
        note_del_sel();
      }
    } else if (sc == 0x4B || sc == 0x4D || sc == 0x48 || sc == 0x50 || sc == 0x47 || sc == 0x4F) {
      note_move(w, c_scale, sc, e->mods & 1);
    }
  } else if (e->sc == SCANCODE_F2) {
    note_save();
    note_set_title(w);
  } else if (c == '\b') {
    if (!note_del_sel() && note_caret > 0) {
      note_anc = note_caret - 1;
      note_del_sel();
    }
  } else if (c && c != 27 && !(e->mods & 6)) {
    char ch = (char)(c == '\r' ? '\n' : c);
    note_del_sel();
    note_insert(&ch, 1);
  }
  note_follow_caret(w, top, c_scale);
}

/* 1 = entregue (ou sem quem receba); 0 = a janela ainda nao leu as de antes */
static int bv_da_tecla(int k, const struct bv_ev* e) {
  int a = bv_alvo(k);
  if (a < 0) return 1;
  if (a >= WM_MAX) {
    struct gui_win* g = &gwins[a - WM_MAX];
    int mods, t;
    if (g->qn > GUI_Q - 16) return 0;
    if (g->raw == 1) {   /* entrada crua: apertar e soltar, com os modificadores */
      static const uint8_t mk[3] = {0x2A, 0x1D, 0x38};
      int i;
      for (i = 0; i < 3; i++)
        if (e->mods & (1 << i)) gq_push(g, GUI_EV_SCAN, 0, 0, mk[i]);
      for (i = 0; i < 2 && (e->sc & 0x7F); i++) {
        if (e->sc & 0x100) gq_push(g, GUI_EV_SCAN, 0, 0, 0xE0);
        gq_push(g, GUI_EV_SCAN, 0, 0, (e->sc & 0x7F) | (i ? 0x80 : 0));
      }
      for (i = 2; i >= 0; i--)
        if (e->mods & (1 << i)) gq_push(g, GUI_EV_SCAN, 0, 0, mk[i] | 0x80);
      return 1;
    }
    if (e->sc == 0x3E && (e->mods & 4)) {   /* Alt+F4 */
      gq_push(g, GUI_EV_CLOSE, 0, 0, 0);
      return 1;
    }
    if ((e->mods & 2) && (e->ch | 0x20) == 'v' && !g->clip) {
      bv_cola_comeca(a - WM_MAX);
      return 1;
    }
    t = bv_gui_tecla(e, &mods);
    if (t) gq_push(g, GUI_EV_KEY, mods, 0, t);
    return 1;
  }
  if (c_wins[a].kind == WM_KIND_CMD) return bv_cmd_tecla(a, e);
  if (c_wins[a].kind == WM_KIND_NOTE) bv_nota_tecla(a, e);
  return 1;
}

/* a janela (ou o painel de menu) da BOX no ponto da tela; -1 = nenhuma */
static int bv_no_ponto(int k, int x, int y) {
  int i, best = -1, bz = -1, oc = BX_MIN0 + bx[k].num;
  for (i = 0; i < WM_MAX; i++) {
    struct wm_win* w = &c_wins[i];
    if (!w->used || !bv_da(k, i) || (w->min && w->min != oc && w->min != AV_MIN0) || run_hidden(w))
      continue;
    if (w->z < bz || !wm_pt(x, y, w->x, w->y, w->w, w->h)) continue;
    bz = w->z;
    best = i;
  }
  for (i = 0; gwins && i < GUI_MAX; i++) {
    struct gui_win* g = &gwins[i];
    if (!g->open || !bv_da(k, WM_MAX + i) || (g->min && g->min != oc && g->min != AV_MIN0)) continue;
    if (g->z < bz || !gw_pega(g, x, y)) continue;
    bz = g->z;
    best = WM_MAX + i;
  }
  return best;
}

/* botao esquerdo apertado na janela a */
static void bv_aperta(int k, struct bv_ent* b, int a, int x, int y) {
  struct bx_jan j;
  int s, th, jx, jy, jw;
  if (a >= WM_MAX && gwins[a - WM_MAX].panel) {
    struct gui_win* g = &gwins[a - WM_MAX];
    gq_push(g, GUI_EV_DOWN, x - g->ox, y - g->oy, 1);
    b->cap = a + 1;
    b->capb = 1;
    return;
  }
  if (!bx_janela(a, c_wins, &j)) return;
  b->jan = a + 1;
  bv_sobe(k, a, 0);
  if ((s = bv_alvo(k)) != a) bv_sobe(k, s, 0);   /* o dialogo dela continua por cima */
  jx = *j.x;
  jy = *j.y;
  jw = j.w;
  th = a < WM_MAX ? c_title_h : gwins[a - WM_MAX].title_h;
  s = th - 4;
  if (y >= jy + th) {   /* dentro */
    if (a >= WM_MAX) {
      gq_push(&gwins[a - WM_MAX], GUI_EV_DOWN, x - jx, y - jy - th, 1);
      b->cap = a + 1;
      b->capb = 1;
    }
    return;
  }
  if (wm_pt(x, y, jx + jw - s - TB_PAD, jy + 2, s, s)) {   /* X */
    if (a >= WM_MAX) gq_push(&gwins[a - WM_MAX], GUI_EV_CLOSE, 0, 0, 0);
    else bv_fecha(a);
    return;
  }
  if (a >= WM_MAX) {
    struct gui_win* g = &gwins[a - WM_MAX];
    if (gw_btn_x(g, 1) >= 0 && wm_pt(x, y, gw_btn_x(g, 1), jy + 2, s, s)) {
      gw_toggle_max(g);   /* na BOX: ocupa a caixa, e de volta */
      return;
    }
  } else if (wm_pt(x, y, jx + jw - 2 * s - TB_PAD - 4, jy + 2, s, s)) {
    wm_toggle_max(&c_wins[a], c_scale);
    return;
  }
  b->cap = a + 1;   /* o titulo arrasta */
  b->capb = 1;
  b->arr = 1;
  b->ox = x - jx;
  b->oy = y - jy;
}

/* 1 = entregue; 0 = a janela ainda nao leu os eventos de antes */
static int bv_da_rato(int k, const struct bv_ev* e) {
  struct bv_ent* b = &bv_e[bx[k].num];
  struct bx_jan j;
  struct gui_win* g = 0;
  int tx, ty, tw, th, x, y, a, i, rx, ry, ant = b->btn, agora = e->mods;
  int desce = agora & ~ant, sobe = ant & ~agora;
  bv_tela(k, &tx, &ty, &tw, &th);
  x = tx + e->x;
  y = ty + e->y;
  if (b->cap && (!bv_da(k, b->cap - 1) || !bv_pz(b->cap - 1))) b->cap = b->arr = 0;
  a = b->cap ? b->cap - 1 : bv_no_ponto(k, x, y);
  if (a >= WM_MAX) g = &gwins[a - WM_MAX];
  if (g && g->qn > GUI_Q - 8) return 0;
  b->x = e->x;
  b->y = e->y;
  b->btn = agora;
  b->t = (uint32_t)irq_ticks();
  b->vis = 1;
  rx = g ? x - g->ox : 0;
  ry = g ? y - g->oy - g->title_h : 0;
  if (b->arr) {   /* arrastando pelo titulo: nao sai da caixa */
    if (bx_janela(a, c_wins, &j)) {
      *j.x = x - b->ox;
      *j.y = y - b->oy;
      bx_prende_uma(k, &j);
    }
    if (sobe & 1) b->cap = b->arr = 0;
    return 1;
  }
  if (g && g->raw && (b->cap || (rx >= 0 && ry >= 0 && rx < g->cw && ry < g->ch)))
    gq_push_move(g, rx, ry, agora & 7);
  if (b->cap) {
    if (sobe & b->capb) {
      if (g) gq_push(g, GUI_EV_UP, rx, ry, b->capb);
      b->cap = 0;
    } else if (g && b->capb == 1) {
      gq_push(g, GUI_EV_DRAG, rx, ry, 1);
    }
    return 1;
  }
  if (b->ic) {   /* atalho: abre ao soltar em cima dele */
    if (sobe & 1) {
      i = b->ic - 1;
      b->ic = 0;
      if (bx_ic_hit(k, x, y) == i) {
        bv_abre(bx[k].num, 1);
        bx_ic_abre(i, c_wins, c_focus, c_big);
        bv_abriu();
      }
    }
    return 1;
  }
  if (desce) {   /* clique fora de um painel de menu da BOX: ele fecha */
    for (i = 0; gwins && i < GUI_MAX; i++) {
      struct gui_win* m = &gwins[i];
      if (!m->open || !m->menu || !bv_da(k, WM_MAX + i) || WM_MAX + i == a) continue;
      m->menu = 0;
      gq_push(m, GUI_EV_FORA, 0, 0, 0);
    }
  }
  if (desce & 1) {
    if (a >= 0) bv_aperta(k, b, a, x, y);
    else if ((i = bx_ic_hit(k, x, y)) >= 0) b->ic = i + 1;
  } else if ((desce & 2) && g && rx >= 0 && ry >= 0 && rx < g->cw && ry < g->ch) {
    if (!g->panel) {
      b->jan = a + 1;
      bv_sobe(k, a, 0);
    }
    gq_push(g, GUI_EV_DOWN, rx, ry, 2);
    b->cap = a + 1;
    b->capb = 2;
  }
  return 1;
}

/* A seta da BOX sai enquanto o mouse do usuario esta na caixa (sem uma janela
 * de fora na frente) e volta, no lugar dela, quando ele sai. */
static void bv_rato(void) {
  int k, x = (int)sys_mx, y = (int)sys_my, hk = HIT_NONE, a = z_top(c_wins, x, y, &hk);
  int em = bx_em(x, y);
  for (k = 0; k < bx_n; k++) {
    struct bv_ent* b = &bv_e[bx[k].num];
    int d = k == em;
    if (hk == HIT_WM && bx_elo[a] != k + 1) d = 0;
    if (hk == HIT_GUI && bx_elo[WM_MAX + a] != k + 1) d = 0;
    if (d == b->rato) continue;
    b->rato = d;
    if (!b->usado) continue;
    if (!d) {   /* saiu: a seta volta, mesmo apagada pelo tempo */
      b->vis = 1;
      b->t = (uint32_t)irq_ticks();
    }
    win_api_dirty = 1;
  }
}

/* Uma volta do laco do WIN: entrega o que houver na fila. */
static void bv_bomba(void) {
  uint32_t now = (uint32_t)irq_ticks();
  int n, i;
  if (bx_n) bv_rato();
  for (i = 1; i <= BX_MAX + AV_N; i++)
    if (bv_e[i].vis && now - bv_e[i].t > BV_SETA_MS) {
      bv_e[i].vis = 0;   /* parada ha um tempo: a seta some */
      win_api_dirty = 1;
    }
  if (bv_cola_anda()) return;
  for (n = 0; n < 32 && bv_qt != bv_qh; n++) {
    struct bv_ev e = bv_q[bv_qt % BV_Q];
    int k = bx_de_num(e.num), ok = 1, fim = 0;
    bv_qt++;   /* antes: a entrega pode rodar um comando que poe mais na fila */
    if (k >= 0) {
      int a = e.tipo ? -1 : bv_alvo(k);
      fim = a >= 0 && a < WM_MAX && c_wins[a].kind == WM_KIND_CMD && bv_letra(&e) == '\n';
      bv_quieto = 1;
      ok = e.tipo ? bv_da_rato(k, &e) : bv_da_tecla(k, &e);
      bv_quieto = 0;
    }
    if (!ok) {
      bv_qt--;
      if (!bv_tmo) bv_tmo = now | 1u;
      else if (now - bv_tmo > 5000u) {   /* o programa nao le: desiste */
        serial_puts("[visual] BOX: a janela nao le a entrada; descartada\n");
        bv_qt = bv_qh;
        bv_tmo = 0;
      }
      return;
    }
    bv_tmo = 0;
    win_api_dirty = 1;
    if (fim || bv_cola_i < bv_cola_n) return;   /* o programa do Command abre antes do resto */
  }
}

/* A seta da BOX bx[k] aparece agora? 1 e o lugar dela na tela, 0 se nao, -1
 * se nao ha essa caixa. Uma janela de fora que cobre a BOX a esconde. */
static int bv_seta_vista(int k, int* x, int* y, int* w, int* h) {
  const struct bv_ent* b;
  int s = cur_scale(), tx, ty, tw, th;
  if (k < 0 || k >= bx_n + AV_N || !c_wins) return -1;
  if (k >= bx_n) {   /* depois das BOX, as areas */
    k = bx_de_num(AV_NUM(k - bx_n));
    b = &bv_e[bx[k].num];
    if (!b->vis || (bx_so < 0 ? bx[k].hid : k != bx_so)) return 0;
    *x = b->x;
    *y = b->y;
    *w = CUR_W * s;
    *h = CUR_H * s;
    return 1;
  }
  b = &bv_e[bx[k].num];
  if (!b->vis || (bx_so < 0 ? bx[k].hid || b->rato : bx_fora(k))) return 0;
  bv_tela(k, &tx, &ty, &tw, &th);
  *x = tx + b->x;
  *y = ty + b->y;
  *w = CUR_W * s;
  *h = CUR_H * s;
  if (bx_so < 0) {
    int hk = HIT_NONE, a = z_top(c_wins, *x, *y, &hk);
    if (hk == HIT_WM && bx_elo[a] != k + 1) return 0;
    if (hk == HIT_GUI && bx_elo[WM_MAX + a] != k + 1) return 0;
  }
  return 1;
}

/* As setas das BOX, por cima das janelas. */
static void bv_setas(void) {
  int k, r, s = cur_scale(), dx, dy, x, y, w, h;
  for (k = 0; (r = bv_seta_vista(k, &x, &y, &w, &h)) >= 0; k++) {
    if (!r) continue;
    for (dy = 0; dy < h; dy++)
      for (dx = 0; dx < w; dx++) {
        char c = cur_row[dy / s][dx / s];
        if (c == ' ' || x + dx >= (int)gfx_w || y + dy >= (int)gfx_h) continue;
        put_pixel(x + dx, y + dy, gui_col(c == 'W' ? 0xFF9A3Cu : 0x000000u));
      }
  }
}

/* da frente para tras; posicao contada do canto da tela da caixa */
static void bv_janelas(struct bv_txt* t, int k) {
  uint8_t feito[BX_JAN];
  struct bx_jan j;
  int i, m, n = 0, tx, ty, tw, th, alvo;
  bv_tela(k, &tx, &ty, &tw, &th);
  bv_e[bx[k].num].nd = bv_pids(bv_e[bx[k].num].dono, 4);
  alvo = bv_alvo(k);
  for (i = 0; i < BX_JAN; i++) feito[i] = !bv_da(k, i) || !bx_janela(i, c_wins, &j);
  for (;;) {
    int mz = -1;
    m = -1;
    for (i = 0; i < BX_JAN; i++) {
      if (feito[i] || !bx_janela(i, c_wins, &j)) continue;
      if (m < 0 || *j.z > mz) {
        m = i;
        mz = *j.z;
      }
    }
    if (m < 0) break;
    feito[m] = 1;
    n++;
    (void)bx_janela(m, c_wins, &j);
    bv_s(t, (m < WM_MAX ? c_focus && *c_focus == m : gui_focus == m - WM_MAX) ? " *" : "  ");
    bv_nome(t, m < WM_MAX ? c_wins[m].title : gwins[m - WM_MAX].title);
    bv_s(t, " ");
    bv_n(t, *j.x - tx);
    bv_s(t, " ");
    bv_n(t, *j.y - ty);
    bv_s(t, " ");
    bv_n(t, j.w);
    bv_s(t, " ");
    bv_n(t, j.h);
    if (*j.min && *j.min != BX_MIN0 + bx[k].num && *j.min != AV_MIN0) bv_s(t, " (minimizada)");
    if (m == alvo) bv_s(t, k < BX_MAX ? " (teclado da BOX)" : " (teclado da area)");
    bv_s(t, "\n");
  }
  if (!n) bv_s(t, "  (nenhuma)\n");
}

static int av_quantas(int a);
/* Texto sobre a BOX num: 0 = os arquivos; 1 = as janelas; 2 = uma linha (numero,
 * tamanho, lugar). Devolve o tamanho; -1 nao ha essa caixa. */
int win_box_txt(int num, int que, char* out, int max) {
  struct bv_txt t;
  int k = bx_de_num(num), x, y, w, h, i;
  if (!out || max < 2) return -1;
  out[0] = 0;
  if (!c_wins || k < 0) return -1;
  t.d = out;
  t.n = 0;
  t.max = max;
  if (!bx[k].hid) bx_adota(k, c_wins);
  if (que == 0) {
    bv_arquivos(&t, k);
  } else if (que == 1) {
    bv_janelas(&t, k);
  } else if (k >= BX_MAX) {
    bv_tela(k, &x, &y, &w, &h);
    bv_s(&t, "AREA ");
    bv_n(&t, k - BX_MAX + 1);
    bv_s(&t, ": ");
    bv_n(&t, w);
    bv_s(&t, "x");
    bv_n(&t, h);
    bv_s(&t, " pixels, ");
    i = av_quantas(k - BX_MAX);
    bv_n(&t, i);
    bv_s(&t, i == 1 ? " janela" : " janelas");
    bv_s(&t, bx[k].hid ? "" : ", no monitor agora");
  } else {
    bv_tela(k, &x, &y, &w, &h);
    bv_s(&t, "BOX ");
    bv_n(&t, num);
    bv_s(&t, ": ");
    bv_n(&t, w);
    bv_s(&t, "x");
    bv_n(&t, h);
    bv_s(&t, " pixels, em ");
    bv_n(&t, x);
    bv_s(&t, ",");
    bv_n(&t, y);
    bv_s(&t, " do monitor");
    if (bx[k].hid & 1) bv_s(&t, ", minimizada");
    if (bx[k].hid & 2) {
      bv_s(&t, ", na area ");
      bv_n(&t, bx[k].av + 1);
    }
  }
  return t.n;
}

static void draw_taskbar(int w, int h, int bar_h, int ch, int scale, int start_w);
/* Print da BOX num: so a caixa e as janelas dela, mesmo com outras por cima ou
 * com ela minimizada. Pinta tudo num quadro so do print (gfx_alvo); o do monitor
 * nao muda. Sem memoria para ele, sai o que o monitor mostra ali. *rgb (3 bytes por pixel) e de quem chama
 * (ufree). 0 ok; -1 sem essa caixa ou o WIN fora da tela; -3 sem memoria. */
int win_box_rgb(int num, uint8_t** rgb, int* pw, int* ph) {
  int k = bx_de_num(num), x, y, w, h, px, py, ant_only = paint_only, ant_off = gfx_offscreen;
  uint32_t ant_y0 = gfx_draw_y0, npx = gfx_w * gfx_h;
  uint32_t* quadro = 0;
  uint8_t *d, *linha;
  if (!c_wins || k < 0 || !win_shown_size(0, 0)) return -1;
  if (!bx[k].hid) bx_adota(k, c_wins);
  bv_tela(k, &x, &y, &w, &h);
  if (w < 1 || h < 1) return -1;
  linha = (uint8_t*)kmalloc(gfx_w * 3u);
  d = (uint8_t*)umalloc_owned((uint32_t)w * (uint32_t)h * 3u, 0);
  if (gfx_bochs) quadro = (uint32_t*)umalloc_top(npx * 4u);
  if (!linha || !d || (!quadro && bx[k].hid)) {
    if (linha) kfree(linha);
    if (d) ufree(d);
    if (quadro) ufree(quadro);
    return -3;
  }
  if (quadro) {
    bx_so = k;
    gfx_alvo = (uint8_t*)quadro;
    gfx_offscreen = 1;
    gfx_draw_y0 = 0;
    paint_only = 0;
    chrome_paint_under();
    if (k >= BX_MAX) {   /* uma area: com a barra de tarefas dela */
      draw_taskbar((int)gfx_w, (int)gfx_h, c_bar_h, (vga_bios_font_ok ? FONT_H : 8) * c_scale,
                   c_scale, c_start_w);
      win_api_dirty = 1;   /* os botoes da barra voltam a ser os do monitor */
    }
    sup_shot_prepara();   /* as janelas dela que estao na VRAM */
  } else {
    win_shot_vram(1);
  }
  for (py = 0; py < h; py++) {
    uint8_t* o = d + (uint32_t)py * (uint32_t)w * 3u;
    if (quadro) {
      for (px = x; px < x + w; px++) {
        uint32_t c = quadro[(uint32_t)(y + py) * gfx_w + (uint32_t)px];   /* 0xRRGGBB */
        linha[px * 3] = (uint8_t)c;
        linha[px * 3 + 1] = (uint8_t)(c >> 8);
        linha[px * 3 + 2] = (uint8_t)(c >> 16);
      }
      sup_shot_linha(y + py, linha, (int)gfx_w);
    } else {
      (void)win_screen_bgr(y + py, linha, (int)gfx_w);
    }
    for (px = 0; px < w; px++, o += 3) {
      o[0] = linha[(x + px) * 3 + 2];
      o[1] = linha[(x + px) * 3 + 1];
      o[2] = linha[(x + px) * 3];
    }
  }
  win_shot_vram(0);
  bx_so = -1;
  if (quadro) {
    gfx_alvo = 0;
    ufree(quadro);
    gfx_offscreen = ant_off;
    gfx_draw_y0 = ant_y0;
    paint_only = ant_only;
  }
  kfree(linha);
  *rgb = d;
  *pw = w;
  *ph = h;
  return 0;
}

static void chrome_unbind(void) {
  dc_end();
  tasks_shutdown();
  gui_session(0);
  chrome_under = 0;
  chrome_over = 0;
  chrome_click = 0;
  chrome_menu = 0;
  cons_paint = 0;
  c_wins = 0;
  c_focus = 0;
  c_cfg = 0;
  c_tela = 0;
}

static int win_ieq(const char* a, const char* b) {
  if (!a || !b) return 0;
  while (*a && *b) {
    char ca = *a;
    char cb = *b;
    if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
    if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
    if (ca != cb) return 0;
    a++;
    b++;
  }
  return *a == *b;
}

/* Botao direito em (x,y): se cai no texto de um Command, ele vem para a
 * frente com o foco e copia o que esta marcado ou, sem marcacao, cola a area
 * de transferencia linha por linha (cmd_paste_lines). 1 se tratou o clique. */
static int cmd_right_click(struct wm_win* wins, int* focus, int x, int y, int title_h) {
  int hk = HIT_NONE;
  int id = z_top(wins, x, y, &hk);
  struct cmd_con* cc;
  if (hk != HIT_WM || id < 0 || wins[id].kind != WM_KIND_CMD || !wins[id].st) return 0;
  if (y < wins[id].y + title_h) return 0; /* barra de titulo: o de sempre */
  cc = (struct cmd_con*)wins[id].st;
  wins[id].z = ++zseq;
  if (focus) *focus = id;
  gui_focus = -1;
  if (cc->sel) {
    cmd_clip_copy(cc);
    cc->sel = 0;
  } else {
    cmd_paste_lines(cc);
  }
  return 1;
}

/* .EXE digitado no Command: vira tarefa e escreve nesta janela, que fica sem
 * prompt ate ele acabar. O desktop e os outros programas seguem rodando. */
static int cmd_spawn(const char* path, int argc, char** argv) {
  struct cmd_con* c = cons_cap;
  int i;
  if (!host_on || task_cur >= 0 || !c_wins || !c) return 0;
  c->busy = 1;
  i = task_spawn(c_wins, c_focus, c_big, path, 0, argc, argv, c);
  if (i != 0) {
    c->busy = 0;
    puts_k(i == -2 ? "Pouca memoria: encerre algum programa antes.\n"
                   : "Sem vaga para outro programa.\n");
  }
  return 1;
}

/* Miniaturas do desktop: imagem sem .THM (ou com a antiga de 48 px) vai para
 * o D:\MKTHUMB.EXE, sem janela, todas de uma vez: desk_thm_pede(path) junta,
 * desk_thm_pede(0) manda. Cada imagem e pedida uma vez por boot (se nao
 * decodificar, nao fica pedindo de novo). Quando o .THM aparece, a lista da
 * pasta muda e o desk_refresh rele as miniaturas. */
#define DESK_THM_EXE "D:\\MKTHUMB.EXE"
#define DESK_THM_PEDIDOS 64
#define DESK_THM_LOTE 16
static char desk_thm_ja[DESK_THM_PEDIDOS][DESK_PATH];
static int desk_thm_nja;
static char desk_thm_lote[DESK_THM_LOTE][DESK_PATH];
static int desk_thm_nlote;

static void desk_thm_pede(const char* path) {
  char* argv[DESK_THM_LOTE + 1];
  int i, r;
  if (path) {
    for (i = 0; i < desk_thm_nja; i++)
      if (desk_nome_eq(desk_thm_ja[i], path)) return;
    if (desk_thm_nja >= DESK_THM_PEDIDOS || desk_thm_nlote >= DESK_THM_LOTE) return;
    wm_copy_str(desk_thm_ja[desk_thm_nja++], DESK_PATH, path);
    wm_copy_str(desk_thm_lote[desk_thm_nlote++], DESK_PATH, path);
    return;
  }
  if (!desk_thm_nlote) return;
  if (!host_on || task_cur >= 0 || !c_wins || file_size(DESK_THM_EXE) <= 0) {
    /* nao deu para mandar agora (WIN subindo...): fica para a proxima leitura */
    desk_thm_nja -= desk_thm_nlote;
    desk_thm_nlote = 0;
    return;
  }
  argv[0] = (char*)DESK_THM_EXE;
  for (i = 0; i < desk_thm_nlote; i++) argv[i + 1] = desk_thm_lote[i];
  task_oculto = 1;
  r = task_spawn(c_wins, 0, c_big, DESK_THM_EXE, 0, desk_thm_nlote + 1, argv, 0);
  task_oculto = 0;
  serial_puts(r == 0 ? "[desk] MKTHUMB pedido\n" : "[desk] MKTHUMB nao rodou\n");
  desk_thm_nlote = 0;
}

/* Comando interno de tela cheia (EDIT): tarefa como um .EXE, com a tela da janela. */
static int cmd_spawn_screen(int (*cmd)(int, char**), int argc, char** argv) {
  struct cmd_con* c = cons_cap;
  if (!host_on || task_cur >= 0 || !c_wins || !c) return 0;
  c->busy = 1;
  task_pending_cmd = cmd;
  if (task_spawn(c_wins, c_focus, c_big, argv && argv[0] ? argv[0] : "EDIT", 0, argc, argv, c) != 0) {
    task_pending_cmd = 0;
    c->busy = 0;
    return 0;
  }
  task_pending_cmd = 0;
  return 1;
}

/* O programa do Command acabou e nada tem foco: o teclado volta para o Command. */
static void cmd_refocus(struct cmd_con* c) {
  int i;
  if (!c_wins || !c_focus || *c_focus >= 0 || gui_focus >= 0) return;
  for (i = 0; i < WM_MAX; i++) {
    if (!c_wins[i].used || c_wins[i].kind != WM_KIND_CMD) continue;
    if (c_wins[i].st != (struct app_state*)c) continue;
    if (c_wins[i].min) return;   /* minimizada: continua na barra */
    wm_raise(&c_wins[i]);
    *c_focus = i;
    win_api_dirty = 1;
    return;
  }
}

int win_windows(char* out, int max) {
  int i, n = 0, pos = 0;
  if (!out || max < 2) return -1;
  out[0] = 0;
  if (!c_wins) return -1;
  for (i = 0; i < WM_MAX; i++) {
    int k;
    char num[16];
    if (!c_wins[i].used) continue;
    if (c_focus && *c_focus == i && pos < max - 1) out[pos++] = '*';
    if (pos < max - 1) out[pos++] = ' ';
    for (k = 0; c_wins[i].title[k] && pos < max - 2; k++) out[pos++] = c_wins[i].title[k];
    int32_to_string(c_wins[i].x, num, (int)sizeof(num));
    if (pos < max - 1) out[pos++] = ' ';
    for (k = 0; num[k] && pos < max - 2; k++) out[pos++] = num[k];
    int32_to_string(c_wins[i].y, num, (int)sizeof(num));
    if (pos < max - 1) out[pos++] = ' ';
    for (k = 0; num[k] && pos < max - 2; k++) out[pos++] = num[k];
    int32_to_string(c_wins[i].w, num, (int)sizeof(num));
    if (pos < max - 1) out[pos++] = ' ';
    for (k = 0; num[k] && pos < max - 2; k++) out[pos++] = num[k];
    int32_to_string(c_wins[i].h, num, (int)sizeof(num));
    if (pos < max - 1) out[pos++] = ' ';
    for (k = 0; num[k] && pos < max - 2; k++) out[pos++] = num[k];
    if (!av_ve(*av_jan(i))) {
      const char* z = " (area ";
      for (k = 0; z[k] && pos < max - 4; k++) out[pos++] = z[k];
      if (pos < max - 4) out[pos++] = (char)('1' + *av_jan(i));
      if (pos < max - 4) out[pos++] = ')';
    }
    if (pos < max - 1) out[pos++] = '\n';
    n++;
  }
  /* as de programa (Claude, Explorer, SODOS IA...) */
  {
    struct bv_txt t;
    t.d = out;
    t.n = pos;
    t.max = max;
    for (i = 0; gwins && i < GUI_MAX; i++) {
      const struct gui_win* g = &gwins[i];
      if (!g->open || g->panel) continue;
      bv_s(&t, gui_focus == i ? "* " : " ");
      bv_nome(&t, g->title);
      bv_s(&t, " ");
      bv_n(&t, g->ox);
      bv_s(&t, " ");
      bv_n(&t, g->oy);
      bv_s(&t, " ");
      bv_n(&t, g->cw);
      bv_s(&t, " ");
      bv_n(&t, g->title_h + g->ch);
      if (!av_ve(*av_jan(WM_MAX + i))) {
        bv_s(&t, " (area ");
        bv_n(&t, *av_jan(WM_MAX + i) + 1);
        bv_s(&t, ")");
      }
      bv_s(&t, g->min && g->min != AV_MIN0 ? " (minimizada)\n" : "\n");
      n++;
    }
    pos = t.n;
  }
  if (n == 0 && pos < max - 1) {
    const char* z = "nenhuma\n";
    for (i = 0; z[i] && pos < max - 1; i++) out[pos++] = z[i];
  }
  out[pos] = 0;
  return n;
}

int win_close(const char* name) {
  int i;
  if (!c_wins || !name || !name[0]) return -1;
  for (i = 0; i < WM_MAX; i++) {
    int j;
    if (!c_wins[i].used || !win_ieq(c_wins[i].title, name)) continue;
    task_forget_win(&c_wins[i]);
    if (c_wins[i].st) {
      kfree(c_wins[i].st);
      c_wins[i].st = 0;
    }
    c_wins[i].used = 0;
    if (c_focus && *c_focus == i) {
      *c_focus = -1;
      for (j = 0; j < WM_MAX; j++)
        if (c_wins[j].used) { *c_focus = j; break; }
    }
    win_api_dirty = 1;
    return 0;
  }
  return -1;
}

