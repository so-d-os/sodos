/* visual/box.c - BOX: desenho, icones, arrastar, criar.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---------------------------------------------------------------------------
 * BOX: areas do desktop que agrupam janelas (Win+Enter desenha).
 *
 * A tecla Win apertada e o Enter ligam o modo de desenho: o primeiro clique
 * fixa um canto, arrastar mostra o retangulo e soltar cria a BOX (minimo de
 * 160x80). Win+Shift+Enter apaga a BOX sob o rato; Esc cancela o desenho ou
 * solta a selecao. Nada passa de uma abertura do WIN para a outra: ao abrir,
 * bx_inicio apaga o que sobrou em D:\SODOS\BOX.
 *
 * A BOX e uma placa de vidro escuro com um fio de borda e um titulo, e tem
 * lugar na ordem das janelas (z): ao abrir o WIN fica atras de todas; um clique
 * nela a traz para a frente, com as janelas dela por cima, e escurece o que
 * ficou atras. O titulo arrasta a caixa (duplo clique amplia) e tem, a direita,
 * minimizar, ampliar e fechar; o canto de baixo a direita muda o tamanho.
 *
 * Elementos (bx_elo): a janela solta com o centro dentro da caixa passa a ser
 * dela; solta fora, deixa de ser. O clique na caixa tambem adota as janelas
 * soltas que estao por cima dela, dentro. Elas andam junto, sobem junto,
 * maximizam dentro da caixa e somem com ela ao minimizar (o numero da BOX fica
 * ao lado da data, na barra). Fechar a BOX desfaz tudo: as janelas ficam onde
 * estao e os atalhos dela sao apagados. Arquivo ou icone solto dentro da caixa
 * vira um atalho: D:\SODOS\BOX\boxN_NOME.lnk, com o caminho do original na
 * primeira linha. Nada aqui muda struct de janela, mas o tamanho das estaticas muda: so
 * com boot, sem TROCA.
 * ------------------------------------------------------------------------- */
#define BX_MAX    8
#define BX_MIN_W  160
#define BX_MIN_H  80
#define BX_ABA    1   /* parte da BOX sob o rato: titulo (arrasta) */
#define BX_CANTO  2   /* canto de baixo a direita (muda o tamanho) */
#define BX_DENTRO 3   /* dentro do retangulo */
#define BX_FECHA  4   /* os botoes do titulo */
#define BX_AMPLIA 5
#define BX_ESCONDE 6
#define BX_MENU  7   /* as tres linhas a esquerda do titulo */
#define BX_NOME   28  /* nome da BOX salva, com o 0 (o arquivo, com .box, fica em 31) */
#define BX_MIN0   16  /* min das janelas escondidas com a BOX num: BX_MIN0 + num */
#define BX_JAN    (WM_MAX + GUI_MAX)   /* janela i: wins[i] ou gwins[i - WM_MAX] */

struct wmbox {
  int x, y, w, h;
  int z;   /* ordem com as janelas (zseq); 0 = atras de todas */
  int hid; /* bit 0 minimizada: so o numero na barra; bit 1 noutra area */
  int max; /* ocupa a tela onde esta; rx..rh = o lugar de antes */
  int rx, ry, rw, rh;
  int num; /* o numero dela (1..8): nao muda quando outra e fechada */
  char nome[BX_NOME];   /* o do arquivo dela (menu > Salvar); vazio = nunca salva */
  int av;  /* a area em que esta */
};

/* As ultimas AV_N sao as areas vistas como uma BOX do tamanho da tela, sem
 * moldura: assim o PRTSC, as JANELAS, a TECLA e o MOUSE da BOX servem para elas.
 * O numero da area a e AV_NUM(a); bx_n nunca chega nelas (bx_de_num as preenche). */
#define AV_NUM(a) (BX_MAX + 1 + (a))
static struct wmbox bx[BX_MAX + AV_N];
static int bx_n;
static int bx_sel = -1;
static int bx_modo;          /* 0 parado; 1 desenhando; 2 arrastando; 3 tamanho;
                              * 4 atalho apertado */
static int bx_ax, bx_ay;     /* canto oposto (desenho e tamanho) */
static int bx_ox, bx_oy;     /* rato dentro da caixa ao arrastar */
static int bx_sx, bx_sy, bx_sw, bx_sh; /* geometria ao comecar a arrastar/tamanho */

static int bx_espera;        /* modo 1 sem o primeiro clique ainda */
static int bx_px, bx_py;     /* rato no ultimo aperto do botao */
static uint8_t bx_elo[BX_JAN];   /* janela -> BOX + 1 (0 = de nenhuma) */
/* As janelas da caixa quando o tamanho dela comecou a mudar (bx_marca), com as
 * distancias contadas do canto da caixa */
#define BX_A_ESQ  1   /* mantem a margem esquerda e a largura */
#define BX_A_DIR  2   /* mantem a margem direita e a largura */
#define BX_A_MEIO 3   /* a largura acompanha a da caixa */
#define BX_A_CAIXA 4  /* ocupava a caixa inteira */
static struct bx_anc {
  int tipo, x, y, w, h;
} bx_an[BX_JAN];
static int bx_refw, bx_m0, bx_m1;   /* largura da caixa; pontas das do meio */
static int bx_ix[BX_MAX][2];     /* x do numero na barra de cada tela (-1 = nao esta) */
static int bx_ilado;

struct bx_mem {
  int id;    /* janela (BX_JAN) */
  int dx, dy;
};
static struct bx_mem bx_mem[BX_JAN];
static int bx_nmem;

static void av_vai(int n);
static void av_inicio(void);
/* altura do titulo da BOX */
static int bx_th(void) { return c_scale > 1 ? 26 : 14; }

static void mn_minimiza(int wm, int gw, int como);
static void mn_restaura(int wm, int gw, int sobe);

/* inteiro decimal em d; devolve quantos caracteres escreveu */
static int bx_num(char* d, int v) {
  char t[12];
  int n = 0, i;
  if (v < 0) {
    d[0] = '-';
    return 1 + bx_num(d + 1, -v);
  }
  do {
    t[n++] = (char)('0' + v % 10);
    v /= 10;
  } while (v > 0);
  for (i = 0; i < n; i++) d[i] = t[n - 1 - i];
  return n;
}

/* cabe na tela, acima da barra, com o tamanho minimo */
static void bx_limite(struct wmbox* b, int w, int h, int bar_h) {
  int maxh = h - bar_h - 6;
  if (maxh < BX_MIN_H) maxh = BX_MIN_H;
  if (b->w < BX_MIN_W) b->w = BX_MIN_W;
  if (b->h < BX_MIN_H) b->h = BX_MIN_H;
  if (b->w > w - 8) b->w = w - 8;
  if (b->h > maxh) b->h = maxh;
  if (b->x < 4) b->x = 4;
  if (b->y < 4) b->y = 4;
  if (b->x + b->w > w - 4) b->x = w - 4 - b->w;
  if (b->y + b->h > 6 + maxh) b->y = 6 + maxh - b->h;
  if (b->x < 4) b->x = 4;
  if (b->y < 4) b->y = 4;
}

/* ---- atalhos dentro da BOX ------------------------------------------------ */
#define BX_IC_MAX 64
#define BX_DIR "D:\\SODOS\\BOX"
struct bx_icone {
  int num;             /* numero da BOX (0 = vaga) */
  int x, y;            /* canto do icone, contado do canto da caixa */
  char rot[32];        /* o nome embaixo dele */
  char lnk[128];       /* o arquivo .lnk */
  struct desk_item it; /* o original */
};
static struct bx_icone* bx_ic;   /* BX_IC_MAX, no heap */
static int bx_ip = -1, bx_iarr;  /* modo 4: atalho apertado; passou a arrastar */
static int bx_idx, bx_idy;       /* rato dentro do icone */

static int dnd_pin(const char* path, int dir);
static int bx_em(int x, int y);
static int bxm_num;   /* menu da BOX, mais abaixo */
static void bxm_abre(int k);
static void bxm_fecha(void);
static int bxr_ativo;
static void bv_esquece(int num);
static void bv_arrastou(int k);
static void bv_ent_zera(int num);
static void mn_focus_top(void);

static int bx_ic_lado(void) { return c_icon > 0 ? c_icon : 32; }
static int bx_ic_ch(void) { return (vga_bios_font_ok ? FONT_H : 8) * c_scale; }

static int bx_ci(char c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

/* tira o atalho i da caixa e apaga o .lnk (o original fica) */
static void bx_ic_tira(int i) {
  if (!bx_ic || i < 0 || i >= BX_IC_MAX || !bx_ic[i].num) return;
  desk_thm_solta(&bx_ic[i].it);
  bx_ic[i].num = 0;
  (void)drives_del(bx_ic[i].lnk);
}

/* Ao abrir o WIN: nenhuma BOX, e nada do que uma sessao anterior deixou. So
 * apaga os boxN_*.lnk da pasta e o BOXES.CFG dos kernels ate o 440. */
static void bx_inicio(void) {
  char* lista;
  int n, p = 0, i;
  bx_n = 0;
  bx_sel = -1;
  bx_modo = 0;
  bx_nmem = 0;
  bx_ip = -1;
  bxm_fecha();
  bxr_ativo = 0;
  bv_esquece(0);
  av_inicio();
  for (i = 0; i < BX_JAN; i++) {
    bx_elo[i] = 0;
    bx_an[i].tipo = 0;
  }
  for (i = 0; i < BX_MAX; i++) bx_ix[i][0] = bx_ix[i][1] = -1;
  for (i = 0; bx_ic && i < BX_IC_MAX; i++) bx_ic_tira(i);
  if (!drives_is_mounted('D')) return;
  if (file_size("D:\\SODOS\\BOXES.CFG") >= 0) (void)drives_del("D:\\SODOS\\BOXES.CFG");
  lista = (char*)kmalloc(16384);
  if (!lista) return;
  n = file_list_long(BX_DIR "\\", lista, 16384);
  while (p < n) {
    char path[300];
    int a = p, q = 0, k;
    while (p < n && lista[p] != '\n' && lista[p] != '\r') p++;
    k = p - a;
    while (p < n && (lista[p] == '\n' || lista[p] == '\r')) p++;
    if (k < 9 || k > 255 || bx_ci(lista[a]) != 'b' || bx_ci(lista[a + 1]) != 'o' ||
        bx_ci(lista[a + 2]) != 'x' || lista[a + 3] < '1' || lista[a + 3] > '8' ||
        lista[a + 4] != '_')
      continue;
    for (i = 0; (BX_DIR "\\")[i]; i++) path[q++] = (BX_DIR "\\")[i];
    for (i = 0; i < k; i++) path[q++] = lista[a + i];
    path[q] = 0;
    if (desk_ext_is(path, "LNK")) (void)drives_del(path);
  }
  kfree(lista);
}

/* o ultimo nome de um caminho (a \ do fim nao conta) */
static void bx_folha(const char* path, char* out, int max) {
  int n = 0, a, i = 0;
  while (path[n]) n++;
  if (n > 0 && path[n - 1] == '\\') n--;
  for (a = n; a > 0 && path[a - 1] != '\\' && path[a - 1] != ':'; a--) { }
  for (; a < n && i < max - 1; a++) out[i++] = path[a];
  out[i] = 0;
}

/* canto do atalho na tela, sempre dentro da caixa */
static void bx_ic_lugar(int k, const struct bx_icone* c, int* x, int* y) {
  int s = bx_ic_lado(), xm = bx[k].w - s - 6, ym = bx[k].h - s - bx_ic_ch() - 10;
  *x = c->x > xm ? xm : c->x;
  *y = c->y > ym ? ym : c->y;
  if (*x < 6) *x = 6;
  if (*y < bx_th() + 4) *y = bx_th() + 4;
  *x += bx[k].x;
  *y += bx[k].y;
}

/* atalho da caixa k no ponto (-1 = nenhum) */
static int bx_ic_hit(int k, int mx, int my) {
  int i, x, y, s = bx_ic_lado();
  for (i = BX_IC_MAX - 1; bx_ic && k >= 0 && i >= 0; i--) {
    if (bx_ic[i].num != bx[k].num) continue;
    bx_ic_lugar(k, &bx_ic[i], &x, &y);
    if (wm_pt(mx, my, x, y, s, s + 2 + bx_ic_ch())) return i;
  }
  return -1;
}

static void bx_ic_pinta(int k, int scale) {
  int i, j, n, x, y, s = bx_ic_lado();
  for (i = 0; bx_ic && i < BX_IC_MAX; i++) {
    struct bx_icone* c = &bx_ic[i];
    char t[16];
    if (c->num != bx[k].num) continue;
    bx_ic_lugar(k, c, &x, &y);
    for (j = 0; c->rot[j] && c->rot[j] != '.' && j < 11; j++) t[j] = c->rot[j];
    t[j] = 0;
    if (c->it.px && c->it.tw > 0) desk_thm_draw(&c->it, x, y, s);
    else if (ui_th.icons && (th_desk_icon(t, x, y, s) || desk_theme_icon(&c->it, x, y, s)))
      ;   /* icone do tema */
    else fill_round(x, y, s, s, s / 5, gui_col(c->it.dir ? 0xD9A534u : 0x5A7FB0u));
    for (n = 0; c->rot[n]; n++) { }
    for (j = 0; j < (n > DESK_LABEL ? DESK_LABEL - 2 : n); j++) t[j] = c->rot[j];
    if (n > DESK_LABEL) {
      t[j++] = '.';
      t[j++] = '.';
    }
    t[j] = 0;
    desk_label(x, s, y + s + 2, t, 0, gui_col(0xFFFFFF), gui_col(0x000000), scale);
  }
}

/* Guarda em D:\SODOS\BOX um atalho para path e poe o icone na caixa k, com o
 * rato em (x, y). De um .LNK, o atalho vai para o alvo dele. rot: o nome do
 * icone (0 = o do arquivo). 1 = posto. */
static int bx_poe_icone(int k, const char* path, int dir, const char* rot, int x, int y) {
  struct bx_icone* c = 0;
  char alvo[DESK_PATH], nome[DESK_NAME], base[48], corpo[DESK_PATH + 4];
  int i, n, t, d;
  if (k < 0 || k >= bx_n || !path || !path[0]) return 0;
  if (!bx_ic) {
    bx_ic = (struct bx_icone*)umalloc_top((uint32_t)sizeof(struct bx_icone) * BX_IC_MAX);
    if (!bx_ic) {
      app_status_set("BOX: sem memoria");
      return 0;
    }
    for (i = 0; i < BX_IC_MAX; i++) {
      bx_ic[i].num = 0;
      bx_ic[i].it.px = 0;
      bx_ic[i].it.sc = 0;
    }
  }
  for (i = 0; i < BX_IC_MAX; i++)
    if (!bx_ic[i].num) c = &bx_ic[i];
  if (!c) {
    app_status_set("BOX: atalhos demais");
    return 0;
  }
  /* o alvo */
  bx_folha(path, nome, (int)sizeof(nome));
  if (!dir && desk_ext_is(path, "LNK")) {
    if (!desk_lnk_target(path, alvo, (int)sizeof(alvo))) {
      app_status_set("atalho vazio");
      return 0;
    }
    for (n = 0; nome[n]; n++) { }
    nome[n - 4] = 0;   /* sem o .LNK */
    for (n = 0; alvo[n]; n++) { }
    if (n > 3 && alvo[n - 1] == '\\') {
      dir = 1;
      alvo[n - 1] = 0;
    } else if (n > 2 && n < (int)sizeof(alvo) - 2 && alvo[1] == ':' && file_size(alvo) < 0) {
      /* pasta sem a \ no fim */
      char lst[8];
      alvo[n] = '\\';
      alvo[n + 1] = 0;
      if (file_list(alvo, lst, (int)sizeof(lst)) >= 0) dir = 1;
      alvo[n] = 0;
    }
  } else {
    wm_copy_str(alvo, (int)sizeof(alvo), path);
    for (n = 0; alvo[n]; n++) { }
    if (n > 3 && alvo[n - 1] == '\\') alvo[n - 1] = 0;
  }
  if (!nome[0]) bx_folha(alvo, nome, (int)sizeof(nome));
  for (i = 0; i < BX_IC_MAX; i++)
    if (bx_ic[i].num == bx[k].num && desk_nome_eq(bx_ic[i].it.path, alvo)) {
      app_status_set("ja esta na BOX");
      return 0;
    }
  /* box1_arquivo.lnk: o nome sem a extensao, e _2, _3... se ja houver */
  d = -1;
  for (i = 0; nome[i]; i++)
    if (nome[i] == '.' && i > 0) d = i;
  for (n = 0; nome[n] && n < (int)sizeof(base) - 1 && (dir || d < 0 || n < d); n++)
    base[n] = nome[n];
  base[n] = 0;
  (void)drives_mkdir(BX_DIR);
  for (t = 1; t < 100; t++) {
    char* q = c->lnk;
    for (i = 0; (BX_DIR "\\box")[i]; i++) *q++ = (BX_DIR "\\box")[i];
    *q++ = (char)('0' + bx[k].num);
    *q++ = '_';
    for (i = 0; base[i]; i++) *q++ = base[i];
    if (t > 1) {
      *q++ = '_';
      q += bx_num(q, t);
    }
    for (i = 0; ".lnk"[i]; i++) *q++ = ".lnk"[i];
    *q = 0;
    if (file_size(c->lnk) < 0) break;
  }
  for (n = 0; alvo[n]; n++) corpo[n] = alvo[n];
  if (dir) corpo[n++] = '\\';   /* pasta: com a \ no fim, como no Lixeira.LNK */
  corpo[n++] = '\r';
  corpo[n++] = '\n';
  if (t == 100 || file_save(c->lnk, corpo, n) < 0) {
    app_status_set("BOX: nao gravou o atalho");
    return 0;
  }
  bx_folha(alvo, c->it.name, (int)sizeof(c->it.name));
  wm_copy_str(c->it.path, (int)sizeof(c->it.path), alvo);
  wm_copy_str(c->rot, (int)sizeof(c->rot), rot ? rot : nome);
  c->it.dir = dir;
  c->it.lnk = 0;
  c->it.image = dir ? 0 : desk_is_image(alvo) ? 1 : desk_is_video(alvo) ? 2 : 0;
  c->it.tw = c->it.th = 0;
  c->it.px = 0;
  if (c->it.image == 1 && desk_load_thm(&c->it) == 1) {
    desk_thm_pede(c->it.path);
    desk_thm_pede(0);
  }
  c->x = x - bx[k].x - bx_ic_lado() / 2;
  c->y = y - bx[k].y - bx_ic_lado() / 2;
  c->num = bx[k].num;
  app_status_set("atalho posto na BOX");
  win_api_dirty = 1;
  return 1;
}

/* Abre o original do atalho i. */
static void bx_ic_abre(int i, struct wm_win* wins, int* focus, int big) {
  struct desk_item* it;
  if (!bx_ic || i < 0 || i >= BX_IC_MAX || !bx_ic[i].num) return;
  it = &bx_ic[i].it;
  if (!it->dir && it->path[0] && it->path[1] == ':' && file_size(it->path) < 0) {
    app_status_set("o arquivo original nao existe mais");
    return;
  }
  desk_abre(wins, focus, big, it);
}

/* Onde um item solto em (x, y) vira atalho: a BOX do ponto, ou -1. desk: e um
 * icone do desktop; arrastado dentro da propria area da caixa ele so anda. */
static int bx_alvo(int x, int y, int desk) {
  int k = bx_em(x, y);
  return k >= 0 && desk && k == bx_em(bx_px, bx_py) ? -1 : k;
}

/* Soltou o atalho i em (mx, my): na mesma caixa muda de lugar; em outra, passa
 * para ela; na barra, fixa; no desktop, sai da caixa. */
static void bx_ic_solta(int i, struct wm_win* wins, int mx, int my, int h, int bar_h) {
  struct bx_icone* c;
  int hk = HIT_NONE, k;
  if (!bx_ic || i < 0 || i >= BX_IC_MAX || !bx_ic[i].num) return;
  c = &bx_ic[i];
  (void)z_top(wins, mx, my, &hk);
  if (bar_h > 0 && my >= h - bar_h) {
    (void)dnd_pin(c->it.path, c->it.dir);
    return;
  }
  if (hk != HIT_NONE && hk != HIT_BOX) {
    app_status_set("nao pode soltar aqui");
    return;
  }
  k = bx_em(mx, my);
  if (k < 0) {
    bx_ic_tira(i);
    app_status_set("atalho tirado da BOX");
  } else if (bx[k].num == c->num) {
    c->x = mx - bx_idx - bx[k].x;
    c->y = my - bx_idy - bx[k].y;
  } else if (bx_poe_icone(k, c->it.path, c->it.dir, c->rot, mx, my)) {
    bx_ic_tira(i);
  }
}

/* a caixa k nao e pintada agora (no monitor, ou no print em curso) */
static int bx_fora(int k) {
  if (bx_so < 0) return bx[k].hid != 0;
  if (bx_so >= BX_MAX) return bx[k].av != bx_so - BX_MAX || (bx[k].hid & 1);
  return k != bx_so;
}

/* a BOX i, para quem corta por ela (sup_visiveis); 0 = acabou */
static int bx_rect(int i, int* z, int* x, int* y, int* w, int* h) {
  if (i < 0 || i >= bx_n) return 0;
  *z = bx_fora(i) ? -1 : bx[i].z;
  *x = bx[i].x;
  *y = bx[i].y;
  *w = bx[i].w;
  *h = bx[i].h;
  return 1;
}

static int bx_z(int k) { return bx[k].z; }

static int bx_some(int i, int min) {
  if (bx_so < 0) return min != 0;
  if (min == AV_MIN0) min = 0;
  if (bx_so >= BX_MAX) return !av_na(i) || min;
  return bx_elo[i] != bx_so + 1 || (min && min != BX_MIN0 + bx[bx_so].num);
}

/* a BOX mais da frente no ponto (-1 = nenhuma) */
static int bx_em(int x, int y) {
  int k, best = -1;
  for (k = 0; k < bx_n; k++) {
    if (bx[k].hid || !wm_pt(x, y, bx[k].x, bx[k].y, bx[k].w, bx[k].h)) continue;
    if (best < 0 || bx[k].z >= bx[best].z) best = k;
  }
  return best;
}

static int bx_cruza(const struct wmbox* b, int x, int y, int w, int h) {
  return x < b->x + b->w && x + w > b->x && y < b->y + b->h && y + h > b->y;
}

/* 1 = ha uma BOX na frente de z neste retangulo: refazer so a janela (o
 * wm_present_win) perderia o vidro por cima dela */
static int bx_cobre(int z, int x, int y, int w, int h) {
  int k;
  for (k = 0; k < bx_n; k++)
    if (!bx[k].hid && bx[k].z > z && bx_cruza(&bx[k], x, y, w, h)) return 1;
  return 0;
}

/* 1 = nenhuma janela atras da BOX: ela e pintada com o papel de parede, antes
 * dos icones do desktop, que assim ficam por cima do vidro */
static int bx_no_fundo(int k) {
  const struct wmbox* b = &bx[k];
  int i;
  for (i = 0; c_wins && i < WM_MAX; i++) {
    const struct wm_win* w = &c_wins[i];
    if (!w->used || bx_some(i, w->min) || run_hidden(&c_wins[i]) || w->z >= b->z) continue;
    if (bx_cruza(b, w->x, w->y, w->w, w->h)) return 0;
  }
  for (i = 0; gwins && i < GUI_MAX; i++) {
    const struct gui_win* g = &gwins[i];
    if (!g->open || bx_some(WM_MAX + i, g->min) || g->z >= b->z) continue;
    if (bx_cruza(b, g->ox, g->oy, g->cw, g->title_h + g->ch)) return 0;
  }
  return 1;
}

/* vidro escuro: o que ja esta no quadro fica com 3/4 do brilho */
static void bx_vidro(int x, int y, int w, int h) {
  int x1 = x + w, y1 = y + h;
  if (!gfx_bochs) return;
  if (x < 0) x = 0;
  if (y < 0) y = 0;
  if (x1 > (int)gfx_w) x1 = (int)gfx_w;
  if (y1 > (int)gfx_h) y1 = (int)gfx_h;
  for (; y < y1; y++) {
    volatile uint32_t* p = (volatile uint32_t*)gfx_at(x, y);
    int n = x1 - x;
    for (; n > 1; n -= 2, p += 2) {   /* dois pixels de cada vez */
      uint64_t c = *(volatile uint64_t*)p;
      *(volatile uint64_t*)p =
          ((c >> 1) & 0x007F7F7F007F7F7Full) + ((c >> 2) & 0x003F3F3F003F3F3Full);
    }
    for (; n > 0; n--, p++) {
      uint32_t c = *p;
      *p = ((c >> 1) & 0x7F7F7Fu) + ((c >> 2) & 0x3F3F3Fu);
    }
  }
}

/* fio de 1 px em volta, misturado com o fundo (256 cores: opaco) */
static void bx_borda(int x, int y, int w, int h, uint32_t cor, int a) {
  if (!gfx_bochs) a = 255;
  fill_rect_a(x, y, w, 1, cor, a);
  fill_rect_a(x, y + h - 1, w, 1, cor, a);
  fill_rect_a(x, y + 1, 1, h - 2, cor, a);
  fill_rect_a(x + w - 1, y + 1, 1, h - 2, cor, a);
}

/* botao do titulo: 0 fechar, 1 ampliar, 2 minimizar, da direita para a esquerda */
static void bx_btn(const struct wmbox* b, int qual, int* x, int* y, int* s) {
  *s = bx_th() - 8;
  *x = b->x + b->w - 5 - *s - qual * (*s + 5);
  *y = b->y + 4;
}

/* o botao do menu, na ponta esquerda do titulo */
static void bx_btn_menu(const struct wmbox* b, int* x, int* y, int* s) {
  *s = bx_th() - 8;
  *x = b->x + 6;
  *y = b->y + 4;
}

/* titulo: o menu (tres linhas), o nome em letra pequena e os tres botoes, numa
 * faixa mais escura */
static void bx_titulo(int k, int scale) {
  struct wmbox* b = &bx[k];
  uint32_t texto = gui_col(0xE8EDF2), fg = gui_col(ui_th.modern ? 0xFFFFFFu : UI_TEXT);
  int th = bx_th(), x, y, s, m, i, q;
  int tx, e = scale > 1 ? 2 : 1;
  char nome[12 + BX_NOME];
  fill_rect_a(b->x + 1, b->y + 1, b->w - 2, th - 1, gui_col(0x000000), gfx_bochs ? 130 : 255);
  fill_rect_a(b->x + 1, b->y + th - 1, b->w - 2, 1, gui_col(0xFFFFFF), gfx_bochs ? 36 : 255);
  nome[0] = 'B';
  nome[1] = 'O';
  nome[2] = 'X';
  nome[3] = ' ';
  nome[4] = (char)('0' + b->num);
  nome[5] = 0;
  if (b->nome[0]) {
    nome[5] = nome[7] = ' ';
    nome[6] = '-';
    wm_copy_str(nome + 8, BX_NOME, b->nome);
  }
  bx_btn_menu(b, &x, &y, &s);
  if (bxm_num == b->num)
    fill_rect_a(x - 2, y - 1, s + 4, s + 2, gui_col(0xFFFFFF), gfx_bochs ? 50 : 255);
  for (i = -1; i <= 1; i++)
    fill_rect(x + 1, y + s / 2 - e / 2 + i * (s / 4 + 1), s - 2, e, texto);
  tx = x + s + 8;
  bx_btn(b, 2, &x, &y, &s);
  if (wf_box_on())
    wf_text_f(wf_box, tx, b->y + (th - wfont_face_height(wf_box)) / 2, nome, texto, x - 6);
  else if (wf_on())
    wf_text(tx, b->y + (th - wfont_height()) / 2, nome, texto, x - 6);
  else
    draw_text_t(tx, b->y + (th - glyph_rows()) / 2, nome, texto, 1);
  title_min_btn(x, y, s);
  bx_btn(b, 1, &x, &y, &s);
  title_max_btn(x, y, s, b->max);
  bx_btn(b, 0, &x, &y, &s);
  fill_round(x, y, s, s, ui_th.modern ? s / 2 : 4, gui_col(ui_th.close));
  m = s / 3;
  q = s - 2 * m;
  for (i = 0; i < q; i++) {
    fill_rect(x + m + i, y + m + i, scale > 1 ? 2 : 1, 1, fg);
    fill_rect(x + m + i, y + m + q - 1 - i, scale > 1 ? 2 : 1, 1, fg);
  }
}

static void bx_pinta(int k, int scale) {
  struct wmbox* b = &bx[k];
  uint32_t branco = gui_col(0xFFFFFF);
  if (b->w < 4 || b->h < 4) return;
  bx_vidro(b->x, b->y, b->w, b->h);
  bx_titulo(k, scale);
  if (k == bx_sel) bx_borda(b->x, b->y, b->w, b->h, gui_col(UI_ACCENT), 220);
  else bx_borda(b->x, b->y, b->w, b->h, branco, 70);
  bx_ic_pinta(k, scale);
  if (!b->max) {
    /* canto que muda o tamanho */
    fill_rect_a(b->x + b->w - 12, b->y + b->h - 4, 9, 1, branco, gfx_bochs ? 120 : 255);
    fill_rect_a(b->x + b->w - 4, b->y + b->h - 12, 1, 8, branco, gfx_bochs ? 120 : 255);
  }
}

/* as BOX com z em [z0, z1), da de tras para a da frente; fundo: so as que vao
 * com o papel de parede (1) ou so as outras (0) */
static void bx_draw_z(int z0, int z1, int fundo, int scale) {
  int feito[BX_MAX], k, m;
  for (k = 0; k < bx_n; k++)
    feito[k] = bx_fora(k) || bx[k].z < z0 || bx[k].z >= z1 || bx_no_fundo(k) != fundo;
  for (;;) {
    m = -1;
    for (k = 0; k < bx_n; k++)
      if (!feito[k] && (m < 0 || bx[k].z < bx[m].z)) m = k;
    if (m < 0) return;
    feito[m] = 1;
    bx_pinta(m, scale);
  }
}

/* paint_stacked: as BOX entre duas janelas. Na pintura parcial nao ha BOX na
 * frente da janela refeita (wm_present_win confere com bx_cobre). */
static void bx_draw_faixa(int z0, int z1, int scale) {
  if (bx_n && !paint_only) bx_draw_z(z0, z1, 0, scale);
}

/* as BOX sem janela atras: no papel de parede, antes dos icones */
static void bx_draw_fundo(int scale) {
  int i;
  if (!bx_n) return;
  /* vaga de janela fechada: a proxima janela dali nao herda a BOX */
  for (i = 0; i < BX_JAN; i++)
    if (bx_elo[i] && !(i < WM_MAX ? c_wins && c_wins[i].used
                                  : gwins && gwins[i - WM_MAX].open))
      bx_elo[i] = 0;
  bx_draw_z(-1, 0x7FFFFFFF, 1, scale);
}

/* o retangulo que esta sendo desenhado (por cima de tudo, com o tamanho) */
static void bx_draw_prev(int x0, int y0, int x1, int y1, int scale, uint32_t cor,
                         uint32_t texto) {
  int x, y, w, h, p = 0;
  char sz[24];
  if (x0 <= x1) {
    x = x0;
    w = x1 - x0;
  } else {
    x = x1;
    w = x0 - x1;
  }
  if (y0 <= y1) {
    y = y0;
    h = y1 - y0;
  } else {
    y = y1;
    h = y0 - y1;
  }
  if (w < 1 || h < 1) return;
  bx_vidro(x, y, w, h);
  bx_borda(x, y, w, h, cor, 220);
  p += bx_num(sz + p, w);
  sz[p++] = 'x';
  p += bx_num(sz + p, h);
  sz[p] = 0;
  draw_text_t(x + 6, y + 3, sz, texto, scale);
}

/* aviso de que o Win+Enter armou o desenho (some quando a BOX nasce) */
static void bx_dica(int w, int scale, int ch, uint32_t cor, uint32_t texto) {
  const char* dica = "BOX: clique e arraste; Esc cancela";
  int n = 0, x, y = 8, pad = 6, tw;
  while (dica[n]) n++;
  tw = n * FONT_W * scale + 2 * pad;
  x = (w - tw) / 2;
  if (x < 4) x = 4;
  if (gfx_bochs) fill_rect_a(x, y, tw, ch + 8, cor, 215);
  else fill_rect(x, y, tw, ch + 8, cor);
  draw_text_t(x + pad, y + 4, dica, texto, scale);
}

/* BOX sob o ponto (-1 = nenhuma). parte diz o que foi pego. */
static int bx_hit(int x, int y, int* parte) {
  static const int botao[3] = {BX_FECHA, BX_AMPLIA, BX_ESCONDE};
  int k = bx_em(x, y), q;
  *parte = BX_DENTRO;
  if (k < 0) return -1;
  if (y < bx[k].y + bx_th()) {
    *parte = BX_ABA;
    for (q = 0; q < 3; q++) {
      int px, py, s;
      bx_btn(&bx[k], q, &px, &py, &s);
      if (wm_pt(x, y, px - 2, py - 3, s + 4, s + 6)) *parte = botao[q];
    }
    {
      int px, py, s;
      bx_btn_menu(&bx[k], &px, &py, &s);
      if (wm_pt(x, y, px - 4, py - 3, s + 8, s + 6)) *parte = BX_MENU;
    }
  } else if (!bx[k].max && x >= bx[k].x + bx[k].w - 16 && y >= bx[k].y + bx[k].h - 16) {
    *parte = BX_CANTO;
  }
  return k;
}

/* janela i do WIN: 0 = vaga vazia ou painel. cheia: maximizada na tela */
struct bx_jan {
  int *x, *y, *z, *min;
  int w, h, cheia;
};
static int bx_janela(int i, struct wm_win* wins, struct bx_jan* j) {
  if (i < WM_MAX) {
    struct wm_win* w;
    if (!wins) return 0;
    w = &wins[i];
    if (!w->used || run_hidden(w)) return 0;
    j->x = &w->x;
    j->y = &w->y;
    j->z = &w->z;
    j->min = &w->min;
    j->w = w->w;
    j->h = w->h;
    j->cheia = wm_is_max(w);
  } else {
    struct gui_win* g;
    if (!gwins) return 0;
    g = &gwins[i - WM_MAX];
    if (!g->open || g->panel) return 0;
    j->x = &g->ox;
    j->y = &g->oy;
    j->z = &g->z;
    j->min = &g->min;
    j->w = g->cw;
    j->h = g->title_h + g->ch;
    j->cheia = gw_is_max(g);
  }
  return 1;
}

/* a parte da BOX k que a janela i ocupa ao maximizar nela */
static void bx_area(int i, int k, int* x, int* y, int* w, int* h) {
  int b = glass_b(0);   /* a moldura de vidro fica por fora da janela */
  *x = bx[k].x + 1 + b;
  *y = bx[k].y + bx_th();
  *w = bx[k].w - 2 - 2 * b;
  *h = bx[k].h - bx_th() - 1 - b;
  if (i >= WM_MAX && gwins) {   /* os minimos do gw_set_rect */
    if (*w < 160) *w = 160;
    if (*h < 48 + gwins[i - WM_MAX].title_h) *h = 48 + gwins[i - WM_MAX].title_h;
  }
}

static int bx_ocupa(int i) {
  struct bx_jan j;
  int k = bx_elo[i] - 1, x, y, w, h;
  if (k < 0 || k >= bx_n || !bx_janela(i, c_wins, &j)) return 0;
  bx_area(i, k, &x, &y, &w, &h);
  return *j.x == x && *j.y == y && j.w == w && j.h == h;
}

static int bx_lugar_max(int i, int cheia, int* x, int* y, int* w, int* h) {
  int k = bx_elo[i] - 1, ax, ay, aw, ah;
  if (k < 0 || k >= bx_n || bx[k].hid) return 0;
  if (!cheia && bx_ocupa(i)) {
    if (!bv_quieto) return 0;   /* o clique da IA (bv_bomba) nao sai da caixa */
    cheia = 1;
  }
  bx_area(i, k, &ax, &ay, &aw, &ah);
  *x = ax;
  *y = ay;
  *w = aw;
  *h = ah;
  if (cheia) {   /* de volta: 80% da caixa, no meio dela */
    *w = aw * 8 / 10;
    *h = ah * 8 / 10;
    *x = ax + (aw - *w) / 2;
    *y = ay + (ah - *h) / 2;
  }
  return 1;
}

/* A caixa vai mudar de tamanho: guarda onde esta cada janela dela e como ela
 * acompanha. A que tem outra de cada lado (na mesma altura), ou esta sozinha no
 * meio, e do meio; as outras sao da margem mais perto. */
static void bx_marca(int k, struct wm_win* wins) {
  struct wmbox* b = &bx[k];
  struct bx_jan j;
  int i, o;
  bx_refw = b->w;
  bx_m0 = b->w;
  bx_m1 = 0;
  for (i = 0; i < BX_JAN; i++) {
    struct bx_anc* a = &bx_an[i];
    a->tipo = 0;
    if (bx_elo[i] != k + 1 || !bx_janela(i, wins, &j) || j.cheia) continue;
    a->tipo = bx_ocupa(i) ? BX_A_CAIXA : BX_A_ESQ;
    a->x = *j.x - b->x;
    a->y = *j.y - b->y;
    a->w = j.w;
    a->h = j.h;
  }
  for (i = 0; i < BX_JAN; i++) {
    struct bx_anc* a = &bx_an[i];
    int esq = 0, dir = 0, dif;
    if (!a->tipo || a->tipo == BX_A_CAIXA) continue;
    for (o = 0; o < BX_JAN; o++) {
      const struct bx_anc* v = &bx_an[o];
      int folga;
      if (o == i || !v->tipo || v->tipo == BX_A_CAIXA) continue;
      if (v->y >= a->y + a->h || v->y + v->h <= a->y) continue;   /* outra altura */
      folga = (v->w < a->w ? v->w : a->w) / 5;   /* podem se cobrir um pouco */
      if (v->x < a->x && v->x + v->w <= a->x + folga) esq = 1;
      if (v->x + v->w > a->x + a->w && v->x >= a->x + a->w - folga) dir = 1;
    }
    dif = a->x - (b->w - a->x - a->w);   /* margem esquerda - margem direita */
    if ((esq && dir) || (!esq && !dir && dif <= b->w / 10 && dif >= -(b->w / 10))) {
      a->tipo = BX_A_MEIO;
      if (a->x < bx_m0) bx_m0 = a->x;
      if (a->x + a->w > bx_m1) bx_m1 = a->x + a->w;
    } else {
      a->tipo = dif > 0 ? BX_A_DIR : BX_A_ESQ;
    }
  }
}

/* Poe as janelas no lugar delas na caixa de agora. fim 0: no meio do arrasto
 * (a janela de programa so muda de largura no fim: troca o buffer dela). */
static void bx_aplica(int k, struct wm_win* wins, int fim) {
  struct wmbox* b = &bx[k];
  struct bx_jan j;
  int i, mw = bx_m1 - bx_m0, mn2 = b->w - bx_m0 - (bx_refw - bx_m1);
  if (mw < 1) mw = 1;
  if (mn2 < 1) mn2 = 1;
  for (i = 0; i < BX_JAN; i++) {
    const struct bx_anc* a = &bx_an[i];
    int x = b->x + a->x, y = b->y + a->y, w = a->w, h = a->h;
    if (!a->tipo || bx_elo[i] != k + 1 || !bx_janela(i, wins, &j)) continue;
    if (a->tipo == BX_A_CAIXA) {
      bx_area(i, k, &x, &y, &w, &h);
    } else if (a->tipo == BX_A_DIR) {
      x += b->w - bx_refw;
    } else if (a->tipo == BX_A_MEIO) {
      int vaga = a->w * mn2 / mw;
      x = b->x + bx_m0 + (a->x - bx_m0) * mn2 / mw;
      if (i >= WM_MAX && (gwins[i - WM_MAX].estilo & GUI_EST_SEM_RESIZE)) {
        x += (vaga - w) / 2;   /* tamanho fixo: so fica no meio */
      } else {
        w = vaga < 160 ? 160 : vaga;
      }
    }
    *j.x = x;
    *j.y = y;
    if (w == j.w && h == j.h) continue;
    if (i < WM_MAX) {
      wins[i].w = w;
      wins[i].h = h;
    } else if (fim) {
      struct gui_win* g = &gwins[i - WM_MAX];
      (void)gw_set_rect(g, x, y, w, h - g->title_h);
    }
  }
}

/* A janela e grande demais para morar na caixa (maior nos dois lados) */
static int bx_nao_cabe(int k, const struct bx_jan* j) {
  return j->w > bx[k].w && j->h > bx[k].h;
}

/* As janelas soltas que estao por cima da caixa, com o centro nela, passam a
 * ser dela. Na caixa ampliada nao: ali qualquer janela da tela cairia. */
static void bx_adota(int k, struct wm_win* wins) {
  struct bx_jan j;
  int i;
  if (bx[k].max) return;
  for (i = 0; i < BX_JAN; i++) {
    if (bx_elo[i] || !bx_janela(i, wins, &j)) continue;
    if (*j.min || j.cheia || *j.z <= bx[k].z || bx_nao_cabe(k, &j)) continue;
    if (wm_pt(*j.x + j.w / 2, *j.y + j.h / 2, bx[k].x, bx[k].y, bx[k].w, bx[k].h))
      bx_elo[i] = (uint8_t)(k + 1);
  }
}

/* as janelas a vista da caixa (as que andam junto) */
static void bx_grupo(int k, struct wm_win* wins) {
  struct bx_jan j;
  int i;
  bx_nmem = 0;
  for (i = 0; i < BX_JAN; i++) {
    if (bx_elo[i] != k + 1 || !bx_janela(i, wins, &j) || *j.min || j.cheia) continue;
    bx_mem[bx_nmem].id = i;
    bx_mem[bx_nmem].dx = *j.x - bx[k].x;
    bx_mem[bx_nmem].dy = *j.y - bx[k].y;
    bx_nmem++;
  }
}

/* A BOX vem para a frente como uma janela: ela acima de todas e as janelas
 * dela acima, na ordem em que estavam. A mais da frente ganha o foco. */
static void bx_frente(int k, struct wm_win* wins) {
  struct bx_jan j;
  int i, m, mz, topo = -1;
  if (k < 0 || k >= bx_n || !wins) return;
  bx_adota(k, wins);
  bx_grupo(k, wins);
  bx[k].z = ++zseq;
  for (;;) {
    m = -1;
    mz = 0;
    for (i = 0; i < bx_nmem; i++) {
      if (!bx_janela(bx_mem[i].id, wins, &j) || *j.z > bx[k].z) continue;   /* ja subiu */
      if (m < 0 || *j.z < mz) {
        m = i;
        mz = *j.z;
      }
    }
    if (m < 0) break;
    (void)bx_janela(bx_mem[m].id, wins, &j);
    *j.z = ++zseq;
    topo = bx_mem[m].id;
  }
  if (topo < 0) return;
  gui_stole = 0;
  gui_focus = topo >= WM_MAX ? topo - WM_MAX : -1;
  if (c_focus) *c_focus = topo >= WM_MAX ? -1 : topo;
}

/* leva as janelas do grupo junto com a caixa */
static void bx_leva(int nx, int ny, struct wm_win* wins) {
  struct bx_jan j;
  int i;
  for (i = 0; i < bx_nmem; i++) {
    if (!bx_janela(bx_mem[i].id, wins, &j)) continue;
    *j.x = nx + bx_mem[i].dx;
    *j.y = ny + bx_mem[i].dy;
  }
}

/* poe a janela dentro da caixa, abaixo do titulo. No lado em que nao cabe so
 * e puxada se o centro ficou de fora. */
static void bx_prende_uma(int k, struct bx_jan* j) {
  struct wmbox* b = &bx[k];
  int th = bx_th(), cx = *j->x + j->w / 2, cy = *j->y + j->h / 2;
  if (j->cheia) return;
  if (j->w + 4 <= b->w) {
    if (*j->x < b->x + 2) *j->x = b->x + 2;
    if (*j->x + j->w > b->x + b->w - 2) *j->x = b->x + b->w - 2 - j->w;
  } else if (cx < b->x || cx >= b->x + b->w) {
    *j->x = b->x + 2;
  }
  if (j->h + th + 2 <= b->h) {
    if (*j->y < b->y + th) *j->y = b->y + th;
    if (*j->y + j->h > b->y + b->h - 2) *j->y = b->y + b->h - 2 - j->h;
  } else if (cy < b->y || cy >= b->y + b->h) {
    *j->y = b->y + th;
  }
}

/* as janelas da caixa ficam dentro dela (depois de mudar o tamanho) */
static void bx_prende(int k, struct wm_win* wins) {
  struct bx_jan j;
  int i;
  for (i = 0; i < BX_JAN; i++)
    if (bx_elo[i] == k + 1 && bx_janela(i, wins, &j)) bx_prende_uma(k, &j);
}

/* Esc no meio de um arrasto/tamanho: volta a caixa e as janelas ao que eram */
static void bx_cancela(struct wm_win* wins) {
  int k = bx_sel;
  if ((bx_modo == 2 || bx_modo == 3) && k >= 0 && k < bx_n) {
    bx[k].x = bx_sx;
    bx[k].y = bx_sy;
    bx[k].w = bx_sw;
    bx[k].h = bx_sh;
    if (bx_modo == 2) bx_leva(bx_sx, bx_sy, wins);   /* os dx/dy sao do inicio */
  }
  if (bx_modo == 3 && k >= 0 && k < bx_n) bx_aplica(k, wins, 1);
  bx_modo = 0;
  bx_sel = -1;
  bx_ip = -1;
}

/* Amplia a caixa para a tela (monitor) onde ela esta, ou a devolve ao lugar. */
static void bx_amplia(int k, struct wm_win* wins) {
  struct wmbox* b = &bx[k];
  bx_marca(k, wins);
  if (!b->max) {
    int x0, tw;
    gfx_tela_de(b->x + b->w / 2, &x0, &tw);
    b->rx = b->x;
    b->ry = b->y;
    b->rw = b->w;
    b->rh = b->h;
    b->x = x0;
    b->y = 0;
    b->w = tw;
    b->h = (int)gfx_h - c_bar_h;
    b->max = 1;
  } else {
    b->x = b->rx;
    b->y = b->ry;
    b->w = b->rw;
    b->h = b->rh;
    b->max = 0;
  }
  bx_aplica(k, wins, 1);
  bx_prende(k, wins);
  win_api_dirty = 1;
}

/* Minimiza: a caixa e as janelas dela somem; fica o numero ao lado da data. */
static void bx_esconde(int k, struct wm_win* wins) {
  struct bx_jan j;
  int i;
  bx[k].hid = 1;
  bx_sel = -1;
  for (i = 0; i < BX_JAN; i++) {
    if (bx_elo[i] != k + 1 || !bx_janela(i, wins, &j) || *j.min) continue;
    if (i < WM_MAX) mn_minimiza(i, -1, BX_MIN0 + bx[k].num);
    else mn_minimiza(-1, i - WM_MAX, BX_MIN0 + bx[k].num);
  }
  app_status_set("BOX minimizada: o numero ao lado da data traz de volta");
  win_api_dirty = 1;
}

/* Clique no numero da barra: a caixa volta, na frente, com as janelas que
 * sumiram com ela, na ordem em que estavam. */
static void bx_volta(int k, struct wm_win* wins) {
  struct bx_jan j;
  if (k < 0 || k >= bx_n || !wins) return;
  if (!av_ve(bx[k].av)) av_vai(bx[k].av);   /* ela esta noutra area */
  if (!bx[k].hid) {
    bx_frente(k, wins);
    return;
  }
  bx[k].hid = 0;
  bx_frente(k, wins);
  for (;;) {
    int i, m = -1, mz = 0;
    for (i = 0; i < BX_JAN; i++) {
      if (!bx_janela(i, wins, &j) || *j.min != BX_MIN0 + bx[k].num || *j.z > bx[k].z) continue;
      if (m < 0 || *j.z < mz) {
        m = i;
        mz = *j.z;
      }
    }
    if (m < 0) break;
    (void)bx_janela(m, wins, &j);
    if (m < WM_MAX) mn_restaura(m, -1, 1);
    else mn_restaura(-1, m - WM_MAX, 1);
    if (*j.z <= bx[k].z) break;   /* nao subiu: nao ficar em laco */
  }
  win_api_dirty = 1;
}

/* Desfaz a caixa: nenhuma janela fica ligada a ela, todas ficam onde estao, e
 * os atalhos dela (os .lnk, nao os originais) sao apagados. */
static void bx_apaga(int k) {
  struct bx_jan j;
  int i;
  if (k < 0 || k >= bx_n) return;
  for (i = 0; i < BX_JAN; i++) {
    if (bx_elo[i] == k + 1) bx_elo[i] = 0;
    else if (bx_elo[i] > k + 1) bx_elo[i]--;
    if (bx_janela(i, c_wins, &j) && *j.min == BX_MIN0 + bx[k].num) *j.min = 1;
  }
  for (i = 0; bx_ic && i < BX_IC_MAX; i++)
    if (bx_ic[i].num == bx[k].num) bx_ic_tira(i);
  bv_esquece(bx[k].num);
  for (i = k; i < bx_n - 1; i++) bx[i] = bx[i + 1];
  bx_n--;
  bx_sel = -1;
  bx_modo = 0;
  bx_ip = -1;
  app_status_set("BOX fechada: janelas soltas");
}

/* clique na caixa: vem para a frente; o titulo arrasta, o canto muda o tamanho
 * e os botoes fecham, ampliam e minimizam */
static int bx_clique(int x, int y, struct wm_win* wins) {
  int k, parte = BX_DENTRO;
  k = bx_hit(x, y, &parte);
  if (k < 0) return 0;
  if (parte == BX_FECHA) {
    bx_apaga(k);
    return 1;
  }
  bx_sel = k;
  bx_frente(k, wins);
  if (parte == BX_MENU) {
    bxm_abre(k);
    return 1;
  }
  if (parte == BX_ESCONDE) {
    bx_esconde(k, wins);
    return 1;
  }
  if (parte == BX_AMPLIA || (parte == BX_ABA && dbl_click(3000 + bx[k].num, x, y))) {
    bx_amplia(k, wins);
    return 1;
  }
  if (parte == BX_DENTRO) {
    int i = bx_ic_hit(k, x, y);
    if (i >= 0) {   /* atalho: abre ao soltar, ou anda se for arrastado */
      int px, py;
      bx_ic_lugar(k, &bx_ic[i], &px, &py);
      bx_modo = 4;
      bx_ip = i;
      bx_iarr = 0;
      bx_idx = x - px;
      bx_idy = y - py;
      return 1;
    }
  }
  if (bx[k].max) return 1;   /* ampliada: nao anda */
  bx_sx = bx[k].x;
  bx_sy = bx[k].y;
  bx_sw = bx[k].w;
  bx_sh = bx[k].h;
  if (parte == BX_ABA) {
    bx_modo = 2;
    bx_ox = x - bx[k].x;
    bx_oy = y - bx[k].y;
    bx_grupo(k, wins);
    app_status_set("BOX: arraste para mover");
  } else if (parte == BX_CANTO) {
    bx_modo = 3;
    bx_ax = bx[k].x;
    bx_ay = bx[k].y;
    bx_marca(k, wins);
    app_status_set("BOX: arraste para o tamanho");
  }
  return 1;
}

static void bx_novo(int mx, int my) {
  if (bx_n >= BX_MAX) {
    app_status_set("BOX: ja tem 8");
    return;
  }
  bx_modo = 1;
  bx_espera = 1;
  bx_ax = mx;
  bx_ay = my;
  bx_sel = -1;
  app_status_set("BOX: arraste o rato; Esc cancela");
}

/* o menor numero de BOX livre */
static int bx_livre(void) {
  int num = 0, i;
  do {
    num++;
    for (i = 0; i < bx_n && bx[i].num != num; i++) { }
  } while (i < bx_n && num < BX_MAX);
  return num;
}

static void bx_criar(int x0, int y0, int x1, int y1, int w, int h, int bar_h,
                     struct wm_win* wins) {
  struct wmbox b;
  if (x0 <= x1) {
    b.x = x0;
    b.w = x1 - x0;
  } else {
    b.x = x1;
    b.w = x0 - x1;
  }
  if (y0 <= y1) {
    b.y = y0;
    b.h = y1 - y0;
  } else {
    b.y = y1;
    b.h = y0 - y1;
  }
  bx_modo = 0;
  if (b.w < BX_MIN_W || b.h < BX_MIN_H) {
    app_status_set("BOX: pequena demais");
    return;
  }
  b.z = b.hid = b.max = 0;
  b.av = av_at;
  b.rx = b.ry = b.rw = b.rh = 0;
  bx_limite(&b, w, h, bar_h);
  if (bx_n >= BX_MAX) {
    app_status_set("BOX: ja tem 8");
    return;
  }
  b.num = bx_livre();
  b.nome[0] = 0;
  bx[bx_n] = b;
  bx_sel = bx_n;
  bx_n++;
  bx_frente(bx_sel, wins);
  app_status_set("BOX criada: o menu dela salva");
  serial_puts("[visual] BOX criada\n");
}

static void bx_apaga_sob(int x, int y) {
  int k, parte = BX_DENTRO;
  k = bx_hit(x, y, &parte);
  if (k < 0) {
    app_status_set("BOX: nenhuma aqui");
    return;
  }
  bx_apaga(k);
}

/* Janela i solta depois de arrastada, com o rato em (mx, my): com o centro numa
 * caixa passa a ser dela, e fica presa dentro; fora de todas, fica solta. Um
 * clique sem arrastar e a maximizada na tela nao mudam nada. */
static void bx_soltou(int i, int mx, int my, struct wm_win* wins) {
  struct bx_jan j;
  int k, mudou, dx = mx - bx_px, dy = my - bx_py;
  if (dx > -4 && dx < 4 && dy > -4 && dy < 4) return;
  if (!bx_janela(i, wins, &j) || j.cheia) return;
  k = bx_em(*j.x + j.w / 2, *j.y + j.h / 2);
  if (k >= 0 && bx_nao_cabe(k, &j)) k = -1;
  mudou = bx_elo[i] != k + 1;
  bx_elo[i] = (uint8_t)(k + 1);
  if (k < 0) return;
  bx_sel = k;
  bx_prende_uma(k, &j);
  if (mudou) bv_arrastou(k);
}

