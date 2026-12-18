/* visual/box_menu.c - BOX: menu, arquivo, reabrir programas, dialogos.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---- o menu da BOX (as tres linhas a esquerda do titulo) -------------------
 * Arquivo > (Abrir BOX, Salvar, Salvar como), Excluir e Sair. Uma BOX salva e
 * um arquivo de texto, D:\user\default\box\NOME.box: o lugar, o tamanho, os
 * atalhos e os programas dela (bxr_*). Com o menu ou um dialogo
 * aberto, o mouse e o teclado do usuario sao dele (bxm_rato, bxm_tecla). */
#define BXA_DIR  "D:\\user\\default\\box"
#define BXA_MAX  64      /* arquivos na lista do Abrir */
#define BXA_BUF  32768
#define BXM_N    3       /* Arquivo, Excluir, Sair */
#define BXM_SUB  3       /* Abrir BOX..., Salvar, Salvar como... */
#define BXD_ABRIR   1
#define BXD_SALVAR  2
#define BXD_EXCLUIR 3
#define BXD_REABRIR 4    /* a BOX aberta tinha programas: abre tambem? */
#define BXD_LINHAS  8    /* da lista, a vista */
static void menu_panel(int x, int y, int w, int h);
static int bxm_num;      /* o menu esta aberto nesta BOX (0 = fechado) */
static int bxm_sub;      /* com o submenu do Arquivo */
static int bxm_hot, bxm_shot;   /* linha marcada de cada um (-1 = nenhuma) */
static int bxd_tipo;     /* dialogo aberto (BXD_*; 0 = nenhum) */
static int bxd_num;      /* a BOX dele */
static int bxd_hot;      /* botao sob o mouse: 0 ok, 1 cancelar, -1 */
static char bxd_txt[BX_NOME];   /* o nome em edicao */
static int bxd_len, bxd_car;
static int bxd_de_novo;  /* ja existe um arquivo com esse nome: avisou */
static const char* bxd_msg;     /* aviso no dialogo */
static char (*bxd_lista)[BX_NOME];
static int bxd_ln, bxd_sel, bxd_off;

/* 1 = o menu ou um dialogo da BOX esta aberto. A BOX sumiu: fecha. */
static int bxm_on(void) {
  int k;
  if (bxm_num && ((k = bx_de_num(bxm_num)) < 0 || bx[k].hid)) bxm_num = 0;
  if (bxd_tipo && bx_de_num(bxd_num) < 0) bxd_tipo = 0;
  return bxm_num || bxd_tipo;
}

static void bxm_fecha(void) {
  bxm_num = 0;
  bxd_tipo = 0;
}

static void bxm_abre(int k) {
  bxd_tipo = 0;
  bxm_num = bx[k].num;
  bxm_sub = 0;
  bxm_hot = bxm_shot = -1;
}

/* ---- o arquivo ---- */

static void bxa_caminho(char* d, int max, const char* nome) {
  struct bv_txt t;
  t.d = d;
  t.n = 0;
  t.max = max;
  bv_s(&t, BXA_DIR "\\");
  bv_s(&t, nome);
  bv_s(&t, ".box");
}

/* um inteiro da linha, e o espaco depois dele */
static int bxa_int(const char** s) {
  int v = 0, neg = 0;
  if (**s == '-') {
    neg = 1;
    (*s)++;
  }
  while (**s >= '0' && **s <= '9') {
    if (v < 100000) v = v * 10 + (**s - '0');
    (*s)++;
  }
  while (**s == ' ') (*s)++;
  return neg ? -v : v;
}

static int bxa_comeca(const char* s, const char* p) {
  while (*p)
    if (*s++ != *p++) return 0;
  return 1;
}

/* ---- reabrir os programas ---------------------------------------------------
 * A BOX salva guarda tambem os programas que estavam nela: o que abre cada um
 * (o caminho, ou "#Command" e os outros do WIN, como nos fixados da barra) e o
 * lugar da janela, contado do canto da caixa. Ao abrir a BOX o WIN pergunta; no
 * Sim, o bxr_passo abre um por vez, sem argumentos (a tela inicial), e poe a
 * janela no lugar quando ela aparece. */
#define BXR_MAX 16
#define BXR_KEY 80       /* = TB_KEY */
#define BXR_ESPERA 120000u   /* quanto se espera a janela de um programa */
static void tb_abre(const char* key);
static int tb_interno(const char* key, int abre);
static void tb_key_wm(const struct wm_win* w, char* key);
static int tb_eq(const char* a, const char* b);
static void tb_nome(const char* key, char* out);
static struct bxr {
  char key[BXR_KEY];
  int x, y, w, h, ocupa;   /* ocupa: a janela tomava a caixa inteira */
  int est;                 /* 0 vago, 1 na fila, 2 aberto (espera a janela), 3 posta */
  int jan;                 /* est 3: a janela */
  int acerto;              /* est 3: falta conferir o lugar mais uma vez */
  uint32_t t;
} bxr[BXR_MAX];
static int bxr_num;        /* a BOX deles */
static int bxr_ativo;
static uint32_t bxr_t;     /* quando abriu o ultimo */
static uint8_t bxr_viu[BX_JAN];   /* janela que ja existia */

static int bxr_existe(int i) {
  return i < WM_MAX ? c_wins && c_wins[i].used : gwins && gwins[i - WM_MAX].open;
}

/* O programa da tarefa t: o caminho dele, ou o do .BAT que o BAT.EXE roda. */
static int bxr_tarefa(int t, char* key) {
  const char* p = gtasks[t].path;
  int n = 0, i = 0;
  while (p[n]) n++;
  for (i = n; i > 0 && p[i - 1] != '\\' && p[i - 1] != ':'; i--) { }
  if (desk_nome_eq(p + i, "BAT.EXE")) {
    p = gtasks[t].argbig ? gtasks[t].argbig : gtasks[t].args;
    if (gtasks[t].argc < 2) return 0;
    while (*p) p++;
    p++;
    for (n = 0; p[n]; n++) { }
  }
  if (n < 7 || n >= BXR_KEY || p[1] != ':' || p[2] != '\\') return 0;
  wm_copy_str(key, BXR_KEY, p);
  return file_size(key) >= 0;
}

/* O que abre de novo a janela i; 0 = nada. Um programa com varias janelas so
 * conta na maior. */
static int bxr_chave(int i, char* key) {
  int t, g, o;
  if (!bxr_existe(i)) return 0;
  if (i < WM_MAX) {
    const struct wm_win* w = &c_wins[i];
    if (w->kind != WM_KIND_RUN) {
      tb_key_wm(w, key);
      return tb_interno(key, 0);
    }
    for (t = 0; gtasks && t < task_n; t++)
      if (gtasks[t].used && gtasks[t].run == w) return bxr_tarefa(t, key);
    return 0;
  }
  g = i - WM_MAX;
  for (t = 0; gtasks && t < task_n; t++) {
    if (!gtasks[t].used || (gtasks[t].gid != g && GOWN(g) != t + 1)) continue;
    for (o = 0; o < GUI_MAX; o++) {
      int ao = gwins[o].cw * gwins[o].ch, ag = gwins[g].cw * gwins[g].ch;
      if (o == g || !gwins[o].open || gwins[o].panel) continue;
      if (gtasks[t].gid != o && GOWN(o) != t + 1) continue;
      if (bx_elo[WM_MAX + o] == bx_elo[i] && (ao > ag || (ao == ag && o < g))) return 0;
    }
    return bxr_tarefa(t, key);
  }
  return 0;
}

/* as linhas "janela" do arquivo, da de tras para a da frente */
static void bxr_salva(struct bv_txt* t, int k) {
  uint8_t feito[BX_JAN];
  struct bx_jan j;
  char key[BXR_KEY];
  int i, m, n = 0;
  for (i = 0; i < BX_JAN; i++) feito[i] = bx_elo[i] != k + 1 || !bx_janela(i, c_wins, &j);
  while (n < BXR_MAX) {
    int mz = 0;
    m = -1;
    for (i = 0; i < BX_JAN; i++) {
      if (feito[i] || !bx_janela(i, c_wins, &j)) continue;
      if (m < 0 || *j.z < mz) {
        m = i;
        mz = *j.z;
      }
    }
    if (m < 0) break;
    feito[m] = 1;
    if (!bxr_chave(m, key) || !bx_janela(m, c_wins, &j)) continue;
    bv_s(t, "janela ");
    bv_n(t, *j.x - bx[k].x);
    bv_s(t, " ");
    bv_n(t, *j.y - bx[k].y);
    bv_s(t, " ");
    bv_n(t, j.w);
    bv_s(t, " ");
    bv_n(t, j.h);
    bv_s(t, bx_ocupa(m) || j.cheia ? " 1 " : " 0 ");
    bv_s(t, key);
    bv_s(t, "\r\n");
    n++;
  }
}

/* uma linha "janela" do arquivo: s depois da palavra, fim = o fim dela */
static void bxr_le(const char* s, const char* fim) {
  struct bxr* r = 0;
  int i, q = 0;
  for (i = 0; i < BXR_MAX && !r; i++)
    if (!bxr[i].est) r = &bxr[i];
  if (!r) return;
  r->x = bxa_int(&s);
  r->y = bxa_int(&s);
  r->w = bxa_int(&s);
  r->h = bxa_int(&s);
  r->ocupa = bxa_int(&s);
  while (s < fim && *s != '\r' && *s != '\n' && q < BXR_KEY - 1) r->key[q++] = *s++;
  r->key[q] = 0;
  if (s < fim && *s != '\r' && *s != '\n') return;   /* caminho grande demais */
  if (r->key[0] == '#' ? !tb_interno(r->key, 0) : q < 7 || file_size(r->key) < 0) return;
  r->est = 1;
  r->jan = -1;
  r->acerto = 0;
}

/* Programa que ficou aberto no mesmo lugar (a BOX foi fechada e aberta de
 * novo): a janela dele volta a ser dela e ele nao abre outra vez. */
static void bxr_adota(int k) {
  struct bx_jan j;
  char key[BXR_KEY];
  int e, i;
  for (e = 0; e < BXR_MAX; e++) {
    struct bxr* r = &bxr[e];
    if (r->est != 1) continue;
    for (i = 0; i < BX_JAN; i++) {
      int dx, dy;
      if (bx_elo[i] || !bx_janela(i, c_wins, &j) || *j.min || j.cheia) continue;
      dx = *j.x - bx[k].x - r->x;
      dy = *j.y - bx[k].y - r->y;
      if (dx < -40 || dx > 40 || dy < -40 || dy > 40) continue;
      if (!bxr_chave(i, key) || !tb_eq(key, r->key)) continue;
      bx_elo[i] = (uint8_t)(k + 1);
      *j.z = ++zseq;
      r->est = 0;
      break;
    }
  }
}

static int bxr_quantos(void) {
  int e, n = 0;
  for (e = 0; e < BXR_MAX; e++) n += bxr[e].est == 1;
  return n;
}

/* a pergunta respondida com Sim */
static void bxr_comeca(void) {
  int i;
  for (i = 0; i < BX_JAN; i++) bxr_viu[i] = (uint8_t)bxr_existe(i);
  bxr_t = (uint32_t)irq_ticks() - 1000u;
  bxr_ativo = 1;
}

/* a janela i no lugar e no tamanho que o programa tinha */
static void bxr_poe(int k, const struct bxr* r, int i) {
  struct bx_jan j;
  int x = bx[k].x + r->x, y = bx[k].y + r->y, w = r->w, h = r->h;
  if (!bx_janela(i, c_wins, &j)) return;
  if (w > bx[k].w - 4) w = bx[k].w - 4;
  if (h > bx[k].h - bx_th() - 4) h = bx[k].h - bx_th() - 4;
  if (w < 160) w = 160;
  if (h < 90) h = 90;
  if (r->ocupa) bx_area(i, k, &x, &y, &w, &h);
  if (i < WM_MAX) {
    c_wins[i].w = w;
    c_wins[i].h = h;
  } else {
    struct gui_win* g = &gwins[i - WM_MAX];
    if (!(g->estilo & GUI_EST_SEM_RESIZE) && g->raw != 1 && (w != j.w || h != j.h) &&
        gw_set_rect(g, x, y, w, h - g->title_h) == 0)
      g->maxed = 0;
  }
  if (!bx_janela(i, c_wins, &j)) return;
  *j.x = x;
  *j.y = y;
  if (!r->ocupa) bx_prende_uma(k, &j);
  win_api_dirty = 1;
}

/* Uma volta do laco do WIN, com programas a reabrir. */
static void bxr_passo(void) {
  uint32_t now = (uint32_t)irq_ticks();
  char key[BXR_KEY];
  int k = bx_de_num(bxr_num), e, i, falta = 0, fila = -1;
  if (k < 0) {   /* a BOX fechou no meio */
    bxr_ativo = 0;
    return;
  }
  for (i = 0; i < BX_JAN; i++) {
    int ha = bxr_existe(i);
    if (!ha && bxr_viu[i]) {
      /* fechou: se era a de abertura do programa (a "splash"), vale a outra,
       * que pode ter aparecido antes de ela fechar */
      for (e = 0; e < BXR_MAX; e++)
        if (bxr[e].est == 3 && bxr[e].jan == i) {
          int o, v;
          bxr[e].est = 2;
          bxr[e].t = now;
          for (o = 0; o < BX_JAN; o++) {
            for (v = 0; v < BXR_MAX && !(bxr[v].est == 3 && bxr[v].jan == o); v++) { }
            if (v == BXR_MAX && bx_elo[o] == k + 1 && bxr_chave(o, key) && tb_eq(key, bxr[e].key))
              bxr_viu[o] = 0;
          }
        }
      bxr_viu[i] = 0;
    }
    if (!ha || bxr_viu[i] || bx_elo[i] != k + 1) continue;
    if (i >= WM_MAX && gwins[i - WM_MAX].panel) continue;   /* menu, dica */
    bxr_viu[i] = 1;
    if (!bxr_chave(i, key)) continue;
    for (e = 0; e < BXR_MAX; e++) {
      struct bxr* r = &bxr[e];
      if (r->est != 2 || !tb_eq(r->key, key)) continue;
      r->est = 3;
      r->jan = i;
      r->t = now;
      r->acerto = 1;
      bxr_poe(k, r, i);
      break;
    }
  }
  for (e = 0; e < BXR_MAX; e++) {
    struct bxr* r = &bxr[e];
    if (r->est == 1 && fila < 0) fila = e;
    if (r->est == 3 && r->acerto && now - r->t > 800u) {
      r->acerto = 0;   /* o programa pode ter mexido nela ao comecar */
      bxr_poe(k, r, r->jan);
    }
    if (r->est == 2 && now - r->t > BXR_ESPERA) r->est = 0;   /* nao abriu janela */
    if (r->est == 3 && now - r->t > BXR_ESPERA) r->est = 0;
    if (r->est == 1 || r->est == 2 || r->est == 3) falta = 1;
  }
  if (!falta) {
    bxr_ativo = 0;
    return;
  }
  if (fila < 0 || now - bxr_t < 500u) return;
  bxr[fila].est = 2;
  bxr[fila].t = bxr_t = now;
  bv_abre(bxr_num, 0);
  if (bxr[fila].key[0] == '#') (void)tb_interno(bxr[fila].key, 1);
  else tb_abre(bxr[fila].key);
  bv_abriu();
  win_api_dirty = 1;
}

/* Grava a BOX k com o nome dado. 1 = gravou. */
static int bxa_salva(int k, const char* nome) {
  struct wmbox* b = &bx[k];
  struct bv_txt t;
  char path[120];
  int i, ok;
  t.n = 0;
  t.max = BXA_BUF;
  t.d = (char*)kmalloc(BXA_BUF);
  if (!t.d) {
    app_status_set("BOX: sem memoria");
    return 0;
  }
  bv_s(&t, "SODOS-BOX 1\r\ncaixa ");
  /* ampliada: o lugar para onde ela volta */
  bv_n(&t, b->max ? b->rx : b->x);
  bv_s(&t, " ");
  bv_n(&t, b->max ? b->ry : b->y);
  bv_s(&t, " ");
  bv_n(&t, b->max ? b->rw : b->w);
  bv_s(&t, " ");
  bv_n(&t, b->max ? b->rh : b->h);
  bv_s(&t, " ");
  bv_n(&t, b->max);
  bv_s(&t, "\r\n");
  for (i = 0; bx_ic && i < BX_IC_MAX; i++) {
    const struct bx_icone* c = &bx_ic[i];
    if (c->num != b->num) continue;
    bv_s(&t, "atalho ");
    bv_n(&t, c->x);
    bv_s(&t, " ");
    bv_n(&t, c->y);
    bv_s(&t, c->it.dir ? " 1 " : " 0 ");
    bv_nome(&t, c->it.path);
    bv_s(&t, "|");   /* nao existe em nome de arquivo */
    bv_nome(&t, c->rot);
    bv_s(&t, "\r\n");
  }
  bxr_salva(&t, k);
  (void)drives_mkdir(BXA_DIR);
  bxa_caminho(path, (int)sizeof(path), nome);
  ok = t.n < t.max - 1 && file_save(path, t.d, t.n) >= 0;
  kfree(t.d);
  if (!ok) {
    app_status_set("BOX: nao gravou");
    return 0;
  }
  wm_copy_str(b->nome, (int)sizeof(b->nome), nome);
  app_status_set("BOX salva");
  return 1;
}

/* Abre a BOX salva com esse nome (a que ja esta aberta vem para a frente). */
static void bxa_abre(const char* nome, struct wm_win* wins) {
  struct wmbox b;
  char path[120], *d, *l;
  int n, k, i, max, outra;
  for (k = 0; k < bx_n; k++)
    if (desk_nome_eq(bx[k].nome, nome)) {
      if (bx[k].hid) bx_volta(k, wins);
      else bx_frente(k, wins);
      bx_sel = k;
      app_status_set("essa BOX ja esta aberta");
      return;
    }
  if (bx_n >= BX_MAX) {
    app_status_set("BOX: ja tem 8");
    return;
  }
  bxa_caminho(path, (int)sizeof(path), nome);
  d = (char*)kmalloc(BXA_BUF);
  if (!d) {
    app_status_set("BOX: sem memoria");
    return;
  }
  n = file_load(path, d, BXA_BUF - 1);
  if (n < 0) n = 0;
  if (n > BXA_BUF - 1) n = BXA_BUF - 1;
  d[n] = 0;
  for (l = d; *l && *l != '\n'; l++) { }
  if (!bxa_comeca(d, "SODOS-BOX 1") || !*l || !bxa_comeca(l + 1, "caixa ")) {
    kfree(d);
    app_status_set("BOX: arquivo invalido");
    return;
  }
  {
    const char* s = l + 7;
    b.x = bxa_int(&s);
    b.y = bxa_int(&s);
    b.w = bxa_int(&s);
    b.h = bxa_int(&s);
    max = bxa_int(&s);
  }
  b.hid = b.max = 0;
  b.av = av_at;
  b.rx = b.ry = b.rw = b.rh = 0;
  wm_copy_str(b.nome, (int)sizeof(b.nome), nome);
  bxr_ativo = 0;
  for (i = 0; i < BXR_MAX; i++) bxr[i].est = 0;
  do {   /* em cima de outra: um pouco para o lado */
    outra = 0;
    for (i = 0; i < bx_n; i++)
      if (bx[i].x == b.x && bx[i].y == b.y) outra = 1;
    if (outra) {
      b.x += 28;
      b.y += 28;
    }
  } while (outra);
  bx_limite(&b, (int)gfx_w, (int)gfx_h, c_bar_h);
  b.num = bx_livre();
  b.z = ++zseq;   /* acima das janelas do lugar: elas nao passam a ser dela */
  k = bx_n;
  bx[k] = b;
  bx_n++;
  bx_sel = k;
  while (*l) {
    char* p = ++l;   /* o comeco da linha */
    while (*l && *l != '\n') l++;
    if (bxa_comeca(p, "atalho ")) {
      const char* s = p + 7;
      char alvo[DESK_PATH], rot[32];
      int x = bxa_int(&s), y = bxa_int(&s), dir = bxa_int(&s), q = 0;
      while (s < l && *s != '|' && *s != '\r' && q < (int)sizeof(alvo) - 1) alvo[q++] = *s++;
      alvo[q] = 0;
      q = 0;
      if (*s == '|')
        for (s++; s < l && *s != '\r' && q < (int)sizeof(rot) - 1;) rot[q++] = *s++;
      rot[q] = 0;
      if (alvo[0])
        (void)bx_poe_icone(k, alvo, dir != 0, rot[0] ? rot : 0, bx[k].x + x + bx_ic_lado() / 2,
                           bx[k].y + y + bx_ic_lado() / 2);
    } else if (bxa_comeca(p, "janela ")) {
      bxr_le(p + 7, l);
    }
  }
  kfree(d);
  bx_frente(k, wins);
  if (max) bx_amplia(k, wins);
  bxr_num = bx[k].num;
  bxr_adota(k);
  if (bxr_quantos()) {   /* pergunta; o bxd_ok chama o bxr_comeca */
    bxd_tipo = BXD_REABRIR;
    bxd_num = bxr_num;
    bxd_hot = -1;
    bxd_msg = 0;
  }
  app_status_set("BOX aberta");
  win_api_dirty = 1;
}

/* a lista do Abrir: os NOME.box da pasta */
static void bxa_lista(void) {
  char* t;
  int n, p = 0;
  bxd_ln = 0;
  if (!bxd_lista) bxd_lista = (char (*)[BX_NOME])kmalloc((uint32_t)BXA_MAX * BX_NOME);
  t = (char*)kmalloc(BXA_BUF);
  if (!t || !bxd_lista) {
    if (t) kfree(t);
    return;
  }
  n = file_list_long(BXA_DIR "\\", t, BXA_BUF);
  while (p < n && bxd_ln < BXA_MAX) {
    int a = p, k;
    while (p < n && t[p] != '\n' && t[p] != '\r') p++;
    k = p - a;
    if (p < n) t[p++] = 0;
    if (k < 5 || k - 4 >= BX_NOME || !desk_ext_is(t + a, "BOX")) continue;
    t[a + k - 4] = 0;
    /* por ordem de nome: os maiores andam uma linha */
    for (k = bxd_ln++; k > 0; k--) {
      const char *u = bxd_lista[k - 1], *v = t + a;
      while (*u && bx_ci(*u) == bx_ci(*v)) u++, v++;
      if (bx_ci(*u) <= bx_ci(*v)) break;
      wm_copy_str(bxd_lista[k], BX_NOME, bxd_lista[k - 1]);
    }
    wm_copy_str(bxd_lista[k], BX_NOME, t + a);
  }
  kfree(t);
}

/* ---- os dialogos ---- */

static void bxd_abre(int tipo, int num) {
  int k = bx_de_num(num);
  if (k < 0) return;
  bxm_num = 0;
  bxd_tipo = tipo;
  bxd_num = num;
  bxd_hot = -1;
  bxd_msg = 0;
  bxd_de_novo = 0;
  bxd_sel = bxd_off = 0;
  bxd_len = 0;
  if (tipo == BXD_SALVAR) {
    wm_copy_str(bxd_txt, (int)sizeof(bxd_txt), bx[k].nome);
    while (bxd_txt[bxd_len]) bxd_len++;
  }
  bxd_car = bxd_len;
  bxd_txt[bxd_len] = 0;
  if (tipo == BXD_ABRIR) bxa_lista();
}

/* o botao da esquerda do dialogo (ou Enter) */
static void bxd_ok(struct wm_win* wins) {
  int k = bx_de_num(bxd_num);
  char path[120];
  if (k < 0) {
    bxd_tipo = 0;
    return;
  }
  if (bxd_tipo == BXD_ABRIR) {
    char nome[BX_NOME];
    if (bxd_sel < 0 || bxd_sel >= bxd_ln) return;
    wm_copy_str(nome, (int)sizeof(nome), bxd_lista[bxd_sel]);
    bxd_tipo = 0;
    bxa_abre(nome, wins);
  } else if (bxd_tipo == BXD_SALVAR) {
    while (bxd_len > 0 && (bxd_txt[bxd_len - 1] == ' ' || bxd_txt[bxd_len - 1] == '.'))
      bxd_txt[--bxd_len] = 0;
    if (bxd_car > bxd_len) bxd_car = bxd_len;
    if (!bxd_len) {
      bxd_msg = "Digite um nome.";
      return;
    }
    bxa_caminho(path, (int)sizeof(path), bxd_txt);
    if (!bxd_de_novo && !desk_nome_eq(bxd_txt, bx[k].nome) && file_size(path) >= 0) {
      bxd_de_novo = 1;
      bxd_msg = "Ja existe. Salvar de novo troca.";
      return;
    }
    if (bxa_salva(k, bxd_txt)) bxd_tipo = 0;
    else bxd_msg = "Nao foi possivel gravar.";
  } else if (bxd_tipo == BXD_REABRIR) {
    bxd_tipo = 0;
    bxr_comeca();
  } else if (bxd_tipo == BXD_EXCLUIR) {
    char nome[BX_NOME];
    wm_copy_str(nome, (int)sizeof(nome), bx[k].nome);
    bxd_tipo = 0;
    if (nome[0]) {
      bxa_caminho(path, (int)sizeof(path), nome);
      if (file_size(path) >= 0 && drives_del(path) != 0) {
        app_status_set("BOX: nao apagou o arquivo");
        return;
      }
    }
    bx_apaga(k);
    app_status_set("BOX excluida");
  }
}

static int bxd_tw(const char* s, int n, int scale);

/* Texto na fonte do WIN (TrueType, se ha). Devolve a largura. */
static int bxd_texto(int x, int y, const char* s, uint32_t cor, int x_lim, int scale) {
  int n = 0;
  if (wf_on()) return wf_text(x, y, s, cor, x_lim);
  while (s[n]) n++;
  draw_text_t(x, y, s, cor, scale);
  return bxd_tw(s, n, scale);
}
static int bxd_tw(const char* s, int n, int scale) {
  (void)s;
  return n * FONT_W * scale;
}
static int bxd_ch(int scale) {
  return wf_on() ? wfont_height() : glyph_rows() * scale;
}

struct bxd_geo {
  int x, y, w, h, m;        /* o dialogo e a margem */
  int cx, cy, cw, chh;      /* o campo do nome ou a lista */
  int lh;                   /* altura de uma linha */
  int bx0, bx1, by, bw, bh; /* os dois botoes */
};
static void bxd_geom(struct bxd_geo* g, int scale) {
  int k = bx_de_num(bxd_num), ch = bxd_ch(scale), meio, topo, x0, tw;
  int corpo;
  g->m = scale > 1 ? 16 : 8;
  g->lh = ch + (scale > 1 ? 10 : 4);
  g->w = scale > 1 ? 460 : 230;
  corpo = bxd_tipo == BXD_ABRIR ? g->lh * BXD_LINHAS + 4
        : bxd_tipo == BXD_SALVAR ? g->lh + 6 : 0;
  g->bh = g->lh + 4;
  g->bw = (g->w - 3 * g->m) / 2;
  /* titulo, corpo, linha de aviso (duas no Excluir) e botoes */
  g->h = g->m + g->lh + corpo + g->lh * (bxd_tipo >= BXD_EXCLUIR ? 2 : 1) + g->bh + 2 * g->m;
  if (g->h > (int)gfx_h - 8) g->h = (int)gfx_h - 8;
  meio = k >= 0 ? bx[k].x + bx[k].w / 2 : (int)gfx_w / 2;
  topo = k >= 0 ? bx[k].y + (bx[k].h - g->h) / 2 : 0;
  gfx_tela_de(meio, &x0, &tw);
  g->x = meio - g->w / 2;
  if (g->x + g->w > x0 + tw - 4) g->x = x0 + tw - 4 - g->w;
  if (g->x < x0 + 4) g->x = x0 + 4;
  g->y = topo;
  if (g->y + g->h > (int)gfx_h - c_bar_h - 4) g->y = (int)gfx_h - c_bar_h - 4 - g->h;
  if (g->y < 4) g->y = 4;
  g->cx = g->x + g->m;
  g->cy = g->y + g->m + g->lh;
  g->cw = g->w - 2 * g->m;
  g->chh = corpo;
  g->by = g->y + g->h - g->m - g->bh;
  g->bx0 = g->x + g->m;
  g->bx1 = g->bx0 + g->bw + g->m;
}

static int bxd_botao(const struct bxd_geo* g, int x, int y) {
  if (wm_pt(x, y, g->bx0, g->by, g->bw, g->bh)) return 0;
  if (wm_pt(x, y, g->bx1, g->by, g->bw, g->bh)) return 1;
  return -1;
}

static void bxd_rola(int d) {
  bxd_off += d;
  if (bxd_off > bxd_ln - BXD_LINHAS) bxd_off = bxd_ln - BXD_LINHAS;
  if (bxd_off < 0) bxd_off = 0;
}

static void bxd_anda(int d) {
  bxd_sel += d;
  if (bxd_sel >= bxd_ln) bxd_sel = bxd_ln - 1;
  if (bxd_sel < 0) bxd_sel = 0;
  if (bxd_sel < bxd_off) bxd_off = bxd_sel;
  if (bxd_sel >= bxd_off + BXD_LINHAS) bxd_off = bxd_sel - BXD_LINHAS + 1;
}

static void bxd_pinta(int scale) {
  static const char* const titulo[5] = {"", "Abrir BOX", "Salvar BOX como", "Excluir a BOX",
                                        "Reabrir os programas desta BOX?"};
  static const char* const botao[5] = {"", "Abrir", "Salvar", "Excluir", "Sim"};
  struct bxd_geo g;
  uint32_t texto = gui_col(UI_TEXT), fraco = gui_col(UI_DIM);
  int i, xl, ch = bxd_ch(scale), k = bx_de_num(bxd_num);
  if (k < 0) return;
  bxd_geom(&g, scale);
  xl = g.x + g.w - g.m;
  fill_round(g.x, g.y, g.w, g.h, UI_RADIUS, gui_col(UI_PANEL));
  menu_frame(g.x, g.y, g.w, g.h, 0);
  (void)bxd_texto(g.cx, g.y + g.m, titulo[bxd_tipo], texto, xl, scale);
  if (bxd_tipo == BXD_ABRIR) {
    bx_borda(g.cx, g.cy, g.cw, g.chh, gui_col(UI_BORDER), 255);
    if (!bxd_ln)
      (void)bxd_texto(g.cx + 8, g.cy + 2 + (g.lh - ch) / 2, "Nenhuma BOX salva.", fraco, xl, scale);
    for (i = 0; i < BXD_LINHAS && bxd_off + i < bxd_ln; i++) {
      int y = g.cy + 2 + i * g.lh, s = bxd_off + i == bxd_sel;
      if (s) fill_round(g.cx + 2, y, g.cw - 4, g.lh, 4, gui_col(UI_HOT));
      (void)bxd_texto(g.cx + 10, y + (g.lh - ch) / 2, bxd_lista[bxd_off + i],
                      gui_col(s ? UI_HOT_TEXT : UI_TEXT), xl - 8, scale);
    }
    if (bxd_ln > BXD_LINHAS) {   /* barra: quanto da lista esta a vista */
      int tam = (g.chh - 4) * BXD_LINHAS / bxd_ln;
      int pos = (g.chh - 4 - tam) * bxd_off / (bxd_ln - BXD_LINHAS);
      fill_rect(g.cx + g.cw - 5, g.cy + 2 + pos, 3, tam, fraco);
    }
  } else if (bxd_tipo == BXD_SALVAR) {
    char c = bxd_txt[bxd_car];
    int y = g.cy + (g.chh - ch) / 2, x = g.cx + 8, p;
    bx_borda(g.cx, g.cy, g.cw, g.chh, gui_col(UI_ACCENT), 255);
    bxd_txt[bxd_car] = 0;
    p = bxd_car ? bxd_texto(x, y, bxd_txt, texto, xl - 4, scale) : 0;
    bxd_txt[bxd_car] = c;
    if (bxd_car < bxd_len) (void)bxd_texto(x + p, y, bxd_txt + bxd_car, texto, xl - 4, scale);
    fill_rect(x + p, y, scale > 1 ? 2 : 1, ch, texto);
  } else if (bxd_tipo == BXD_EXCLUIR) {
    struct bv_txt t;
    char l[80];
    t.d = l;
    t.n = 0;
    t.max = (int)sizeof(l);
    bv_s(&t, bx[k].nome[0] ? "Apagar o arquivo salvo \"" : "Desfazer a BOX ");
    if (bx[k].nome[0]) {
      bv_s(&t, bx[k].nome);
      bv_s(&t, "\"?");
    } else {
      bv_n(&t, bx[k].num);
      bv_s(&t, "?");
    }
    (void)bxd_texto(g.cx, g.cy, l, texto, xl, scale);
    (void)bxd_texto(g.cx, g.cy + g.lh, "As janelas e os originais ficam.", fraco, xl, scale);
  }
  if (bxd_tipo == BXD_REABRIR) {
    struct bv_txt t;
    char l[160], nm[16];
    t.d = l;
    t.n = 0;
    t.max = (int)sizeof(l);
    l[0] = 0;
    for (i = 0; i < BXR_MAX; i++) {
      if (bxr[i].est != 1) continue;
      if (t.n) bv_s(&t, ", ");
      tb_nome(bxr[i].key, nm);
      bv_s(&t, nm);
    }
    (void)bxd_texto(g.cx, g.cy, l, texto, xl, scale);
    (void)bxd_texto(g.cx, g.cy + g.lh, "Eles abrem na tela inicial.", fraco, xl, scale);
  }
  if (bxd_msg) (void)bxd_texto(g.cx, g.cy + g.chh + 4, bxd_msg, fraco, xl, scale);
  for (i = 0; i < 2; i++) {
    int x = i ? g.bx1 : g.bx0, v = bxd_hot == i;
    uint32_t f = i ? UI_PANEL : bxd_tipo == BXD_EXCLUIR ? ui_th.close : UI_ACCENT;
    fill_round(x, g.by, g.bw, g.bh, 6, gui_col(v && i ? UI_HOT : f));
    bx_borda(x, g.by, g.bw, g.bh, gui_col(v ? UI_TEXT : UI_BORDER), i ? 255 : v ? 255 : 0);
    (void)bxd_texto(x + g.m, g.by + (g.bh - ch) / 2, !i ? botao[bxd_tipo] : bxd_tipo == BXD_REABRIR ? "Nao" : "Cancelar",
                    i ? gui_col(v ? UI_HOT_TEXT : UI_TEXT) : gui_col(0xFFFFFF), x + g.bw, scale);
  }
}

/* ---- o menu ---- */

static void bxm_geom(int scale, int* x, int* y, int* w, int* ih, int* sx, int* sy, int* sw) {
  int k = bx_de_num(bxm_num), cw = FONT_W * scale, x0, tw, h;
  *ih = glyph_rows() * scale + (scale > 1 ? 8 : 4);
  *w = 14 * cw + 16;
  *sw = 18 * cw + 16;
  h = *ih * BXM_N + 4;
  *x = k >= 0 ? bx[k].x + 4 : 4;
  *y = k >= 0 ? bx[k].y + bx_th() : 4;
  gfx_tela_de(k >= 0 ? bx[k].x + bx_th() : 0, &x0, &tw);
  if (*x + *w > x0 + tw - 2) *x = x0 + tw - 2 - *w;
  if (*x < x0 + 2) *x = x0 + 2;
  if (*y + h > (int)gfx_h - c_bar_h - 2) *y = (int)gfx_h - c_bar_h - 2 - h;
  if (*y < 2) *y = 2;
  *sx = *x + *w - 4;
  *sy = *y;
  if (*sx + *sw > x0 + tw - 2) *sx = *x - *sw + 4;
  if (*sx < x0 + 2) *sx = x0 + 2;
}

static void bxm_pinta(int scale) {
  static const char* const linha[BXM_N] = {"Arquivo", "Excluir", "Sair"};
  static const char* const sub[BXM_SUB] = {"Abrir BOX...", "Salvar", "Salvar como..."};
  int x, y, w, ih, sx, sy, sw, i;
  if (bxd_tipo) {
    bxd_pinta(scale);
    return;
  }
  bxm_geom(scale, &x, &y, &w, &ih, &sx, &sy, &sw);
  menu_panel(x, y, w, ih * BXM_N + 4);
  for (i = 0; i < BXM_N; i++)
    menu_row(x + 1, y + 2 + i * ih, w - 2, ih, linha[i], bxm_hot == i || (!i && bxm_sub), i == 0,
             0, 0, 0, 0, scale);
  menu_frame(x, y, w, ih * BXM_N + 4, 0);
  if (!bxm_sub) return;
  menu_panel(sx, sy, sw, ih * BXM_SUB + 4);
  for (i = 0; i < BXM_SUB; i++)
    menu_row(sx + 1, sy + 2 + i * ih, sw - 2, ih, sub[i], bxm_shot == i, 0, 0, 0, 0, 0, scale);
  menu_frame(sx, sy, sw, ih * BXM_SUB + 4, 0);
}

/* escolheu a linha (sub 1: do submenu) */
static void bxm_faz(int sub, int item) {
  int num = bxm_num, k = bx_de_num(num);
  if (k < 0) {
    bxm_num = 0;
    return;
  }
  if (!sub && item == 0) {   /* Arquivo */
    bxm_sub = 1;
    return;
  }
  bxm_num = 0;
  if (!sub) {
    if (item == 1) bxd_abre(BXD_EXCLUIR, num);
    else bx_apaga(k);   /* Sair: como o X; o arquivo salvo fica */
  } else if (item == 0) {
    bxd_abre(BXD_ABRIR, num);
  } else if (item == 1 && bx[k].nome[0]) {
    (void)bxa_salva(k, bx[k].nome);
  } else {
    bxd_abre(BXD_SALVAR, num);
  }
}

/* Mouse do usuario com o menu ou o dialogo aberto. clique: o botao esquerdo
 * acabou de descer; dir: o direito. 1 = redesenhar. */
static int bxm_rato(int mx, int my, int clique, int dir, int roda, int scale,
                    struct wm_win* wins) {
  int x, y, w, ih, sx, sy, sw, hot, shot = -1, sub;
  if (bxd_tipo) {
    struct bxd_geo g;
    int b, red = 0;
    bxd_geom(&g, scale);
    b = bxd_botao(&g, mx, my);
    if (b != bxd_hot) {
      bxd_hot = b;
      red = 1;
    }
    if (roda && bxd_tipo == BXD_ABRIR) {
      bxd_rola(roda);
      red = 1;
    }
    if (dir || !clique) return red;
    if (b == 0) {
      bxd_ok(wins);
    } else if (b == 1 || !wm_pt(mx, my, g.x, g.y, g.w, g.h)) {
      bxd_tipo = 0;
    } else if (bxd_tipo == BXD_ABRIR && wm_pt(mx, my, g.cx, g.cy + 2, g.cw, g.lh * BXD_LINHAS)) {
      int i = bxd_off + (my - g.cy - 2) / g.lh;
      if (i < bxd_ln) {
        bxd_sel = i;
        if (dbl_click(3100 + i, mx, my)) bxd_ok(wins);
      }
    }
    return 1;
  }
  bxm_geom(scale, &x, &y, &w, &ih, &sx, &sy, &sw);
  sub = bxm_sub;
  hot = wm_pt(mx, my, x, y + 2, w, ih * BXM_N) ? (my - y - 2) / ih : -1;
  if (sub && wm_pt(mx, my, sx, sy + 2, sw, ih * BXM_SUB)) {
    shot = (my - sy - 2) / ih;
    hot = -1;
  }
  if (hot >= 0) sub = hot == 0;   /* parar no Arquivo abre o submenu */
  if (clique || dir) {
    if (shot >= 0) bxm_faz(1, shot);
    else if (hot >= 0) bxm_faz(0, hot);
    else bxm_num = 0;
    return 1;
  }
  if (hot == bxm_hot && shot == bxm_shot && sub == bxm_sub) return 0;
  bxm_hot = hot;
  bxm_shot = shot;
  bxm_sub = sub;
  return 1;
}

/* Tecla do usuario: c = o caractere, ou 0 e ext = o codigo da tecla estendida
 * (setas, Home, End, Del). */
static void bxm_tecla(int c, int ext, struct wm_win* wins) {
  int i;
  if (c == 27) {
    if (bxm_num && bxm_sub) {
      bxm_sub = 0;
      bxm_hot = 0;
      bxm_shot = -1;
    } else {
      bxm_fecha();
    }
    return;
  }
  if (bxm_num) {
    int* p = bxm_sub ? &bxm_shot : &bxm_hot;
    int n = bxm_sub ? BXM_SUB : BXM_N;
    if (ext == 0x50) *p = (*p + 1) % n;
    else if (ext == 0x48) *p = (*p <= 0 ? n : *p) - 1;
    else if (ext == 0x4D && !bxm_sub && bxm_hot <= 0) {
      bxm_sub = 1;
      bxm_hot = -1;
      bxm_shot = 0;
    } else if (ext == 0x4B && bxm_sub) {
      bxm_sub = 0;
      bxm_hot = 0;
      bxm_shot = -1;
    } else if ((c == '\r' || c == '\n') && *p >= 0) {
      int s = bxm_sub;
      bxm_faz(s, *p);
      if (!s && bxm_num && bxm_sub) bxm_shot = 0;
    }
    return;
  }
  if (c == '\r' || c == '\n') {
    bxd_ok(wins);
    return;
  }
  if (bxd_tipo == BXD_ABRIR) {
    if (ext == 0x50) bxd_anda(1);
    else if (ext == 0x48) bxd_anda(-1);
    else if (ext == 0x51) bxd_anda(BXD_LINHAS);
    else if (ext == 0x49) bxd_anda(-BXD_LINHAS);
    else if (ext == 0x47) bxd_anda(-bxd_ln);
    else if (ext == 0x4F) bxd_anda(bxd_ln);
    return;
  }
  if (bxd_tipo == BXD_REABRIR) {
    if (c == 's' || c == 'S') bxd_ok(wins);
    else if (c == 'n' || c == 'N') bxd_tipo = 0;
    return;
  }
  if (bxd_tipo != BXD_SALVAR) return;
  if (ext == 0x4B) {
    if (bxd_car > 0) bxd_car--;
  } else if (ext == 0x4D) {
    if (bxd_car < bxd_len) bxd_car++;
  } else if (ext == 0x47) {
    bxd_car = 0;
  } else if (ext == 0x4F) {
    bxd_car = bxd_len;
  } else if (c == 8 || ext == 0x53) {
    int a = c == 8 ? bxd_car - 1 : bxd_car;
    if (a < 0 || a >= bxd_len) return;
    for (i = a; i < bxd_len; i++) bxd_txt[i] = bxd_txt[i + 1];
    bxd_len--;
    bxd_car = a;
  } else if (c >= 32 && c < 127 && bxd_len < BX_NOME - 1 && c != '\\' && c != '/' && c != ':' &&
             c != '*' && c != '?' && c != '"' && c != '<' && c != '>' && c != '|' &&
             !(c == ' ' && !bxd_len)) {
    for (i = bxd_len; i >= bxd_car; i--) bxd_txt[i + 1] = bxd_txt[i];
    bxd_txt[bxd_car++] = (char)c;
    bxd_len++;
  } else {
    return;
  }
  bxd_msg = 0;
  bxd_de_novo = 0;
}

static void chrome_paint_under(void) {
  int w = (int)gfx_w;
  int h = (int)gfx_h;
  gfx_desk_clear();
  if (!c_wins) return;
  bx_draw_fundo(c_scale);
  if (!th_desk_icon("DOS", 12, 12, c_icon)) fill_rect(12, 12, c_icon, c_icon, c_win);
  desk_label(12, c_icon, 12 + c_icon + 2, "DOS", desk_mark == DESK_MARK_FIXED + 0, c_white, c_black,
             c_scale);
  if (!th_desk_icon("ARQ", 12, c_icon2_y, c_icon))
    fill_rect(12, c_icon2_y, c_icon, c_icon, c_title);
  desk_label(12, c_icon, c_icon2_y + c_icon + 2, "ARQ", desk_mark == DESK_MARK_FIXED + 1, c_white,
             c_black, c_scale);
  if (!th_desk_icon("WEB", 12, c_icon3_y, c_icon))
    draw_nav_icon(12, c_icon3_y, c_icon, c_title, c_white);
  desk_label(12, c_icon, c_icon3_y + c_icon + 2, "WEB", desk_mark == DESK_MARK_FIXED + 2, c_white,
             c_black, c_scale);
  if (!th_desk_icon("CMD", 12, c_icon4_y, c_icon))
    draw_cmd_icon(12, c_icon4_y, c_icon, c_white, c_black);
  desk_label(12, c_icon, c_icon4_y + c_icon + 2, "CMD", desk_mark == DESK_MARK_FIXED + 3, c_white,
             c_black, c_scale);
  desk_draw(c_icon, (vga_bios_font_ok ? FONT_H : 8) * c_scale, c_scale, w, h, c_bar_h,
            c_desk, c_white, c_black);
  paint_stacked(c_wins, c_title_h, c_scale, c_win, c_title, c_white, c_black, c_btn, c_inactive);
  bv_setas();
}

/* Fundo dos menus: opaco ou translucido conforme a opcao "glass". */
static void menu_panel(int x, int y, int w, int h) {
  round_rect(x, y, w, h, UI_RADIUS, gui_col(UI_PANEL), ui_glass ? 215 : 255);
}

/* X do botao "S" na barra: 0 = esquerda, 1 = junto ao painel (lateral direita). */
static int gui_panel_left(void);
static int sd_larg(int bar_h);   /* "mostrar desktop", no canto direito da barra */

static int ui_logo_x(int w, int lw) {
  if (ui_menu_pos == 1) {
    int px = gui_panel_left();
    if (px > lw + 40) return px - lw - 10;
    return w - lw - 8 - sd_larg(c_bar_h);   /* o canto e do "mostrar desktop" */
  }
  return 6;
}


