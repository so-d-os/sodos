/* visual/tema.c - temas (TEMAS.EXE), icones .ICN e prato de vidro.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---------------------------------------------------------------------------
 * Temas (Configuracoes > Temas, TEMAS.EXE).
 *
 * Cada tema e uma pasta \SODOS\ICONS\<NOME> com TEMA.CFG (cores, estilo) e os
 * icones NOME.ICN. A escolha do usuario fica em D:\SODOS\TEMA.CFG
 * ("tema=MODERNO"); sem esse arquivo vale CLASSICO, que e o WIN de sempre: as
 * cores abaixo sao as dele e os icones continuam desenhados pelo kernel. Chave
 * que falta no TEMA.CFG de um tema fica com o valor classico, entao um tema
 * novo so precisa dizer o que muda.
 * Em 8bpp (modo 13h) nao ha mistura: tudo fica solido e sem icones de arquivo.
 * ------------------------------------------------------------------------- */
struct ui_theme {
  uint32_t bar, panel, title_a, title_i, text, ttext, dim, accent, border;
  uint32_t hot, hot_text, close, tbtn, desk, label, label_sh;
  int bar_a, panel_a, radius, label_sh_on, icon_px;
  int modern;          /* estilo=moderno: claro, chapado, cantos maiores */
  int icons;           /* icones=arquivo: usa os .ICN da pasta */
  char plate[12];      /* prato atras dos icones do desktop (FUNDO) */
  /* widgets dos programas (GUI.DLL, k_ui_theme) */
  uint32_t w_face, w_bg, w_panel, w_text, w_dim, w_dis, w_sel, w_sel_text, w_field,
      w_border, w_accent;
  int w_radius, w_btn_h, w_row_h;
  char name[16];       /* pasta em \SODOS\ICONS */
  char dir[40];        /* "X:\SODOS\ICONS\NOME\" ou "" */
  uint32_t gen;        /* muda a cada troca: programas redesenham */
  /* 2026-12-04 (temas XP e Glasses). Zero = como antes. */
  uint32_t title_a2, title_i2, bar2;   /* fim do degrade (titulo2, tituloin2, barra2) */
  uint32_t start, start2, start_text;  /* botao Iniciar (iniciar, iniciar2, iniciartexto) */
  uint32_t bar_text, bar_dim;          /* texto da barra (barratexto, barrafraco) */
  int title_g, title_ig, bar_g, start_on, start_g, start_text_on, bar_text_on, bar_dim_on;
  int title_alpha;     /* 0 = opaco; senao 1..254 (tituloalfa / titulotransparencia) */
  char start_label[12];/* iniciarrotulo: texto dentro do botao (SODOS) em vez do "S" */
  char icon_dir[40];   /* iconesde=OUTRO: icones da pasta de outro tema */
  int glass_b;         /* bordavidro: moldura de vidro em volta da janela (px) */
  int plate_glass;     /* prato=VIDRO: prato dos icones e o fundo borrado */
  uint32_t plate_tint; /* pratocor (BRANCO se faltar) */
  int plate_tint_a;    /* 0..255; pratotransparencia em % (75% se faltar) */
  int plate_tint_on;
};

static const struct ui_theme ui_th_classic = {
  0x0B1522u, 0x101C2Bu, 0x16283Eu, 0x1B2230u, 0xE8F0FAu, 0xE8F0FAu, 0x93A8C4u,
  0x2F80D0u, 0x2E4A6Cu, 0x2F80D0u, 0xE8F0FAu, 0xC23440u, 0x3A4250u, 0, 0xFFFFFFu, 0,
  205, 230, 8, 1, 32,
  0, 0, "",
  0xC0C0C0u, 0xC0C0C0u, 0xD4D0C8u, 0x000000u, 0x404040u, 0x808080u, 0x000080u,
  0xFFFFFFu, 0xFFFFFFu, 0x808080u, 0x000080u,
  0, 0, 0,
  "CLASSICO", "", 0
};
static struct ui_theme ui_th = {
  0x0B1522u, 0x101C2Bu, 0x16283Eu, 0x1B2230u, 0xE8F0FAu, 0xE8F0FAu, 0x93A8C4u,
  0x2F80D0u, 0x2E4A6Cu, 0x2F80D0u, 0xE8F0FAu, 0xC23440u, 0x3A4250u, 0, 0xFFFFFFu, 0,
  205, 230, 8, 1, 32,
  0, 0, "",
  0xC0C0C0u, 0xC0C0C0u, 0xD4D0C8u, 0x000000u, 0x404040u, 0x808080u, 0x000080u,
  0xFFFFFFu, 0xFFFFFFu, 0x808080u, 0x000080u,
  0, 0, 0,
  "CLASSICO", "", 0
};

#define UI_BAR        ui_th.bar
#define UI_BAR_A      ui_th.bar_a
#define UI_PANEL      ui_th.panel
#define UI_PANEL_A    ui_th.panel_a
#define UI_TITLE_A    ui_th.title_a
#define UI_TITLE_I    ui_th.title_i
#define UI_TEXT       ui_th.text
#define UI_TTEXT      ui_th.ttext
#define UI_DIM        ui_th.dim
#define UI_ACCENT     ui_th.accent
#define UI_BORDER     ui_th.border
#define UI_HOT        ui_th.hot
#define UI_HOT_TEXT   ui_th.hot_text
#define UI_RADIUS     ui_th.radius

static int th_streq(const char* a, const char* b) {
  while (*a && *a == *b) {
    a++;
    b++;
  }
  return *a == *b;
}

static void th_copy(char* d, int max, const char* s, int n) {
  int i;
  for (i = 0; i < n && s[i] && i < max - 1; i++) {
    char c = s[i];
    if (c >= 'a' && c <= 'z') c = (char)(c - 32);
    d[i] = c;
  }
  d[i] = 0;
}

static int th_hex(const char* s, int n, uint32_t* out) {
  uint32_t v = 0;
  int i;
  if (n >= 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
    s += 2;
    n -= 2;
  }
  if (n < 6) return 0;
  for (i = 0; i < 6; i++) {
    char c = s[i];
    int d;
    if (c >= '0' && c <= '9') d = c - '0';
    else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
    else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
    else return 0;
    v = v * 16u + (uint32_t)d;
  }
  *out = v;
  return 1;
}

static int th_int(const char* s, int n) {
  int v = 0, i;
  for (i = 0; i < n && s[i] >= '0' && s[i] <= '9'; i++) v = v * 10 + (s[i] - '0');
  return v;
}

/* Cor por nome, para o TEMA.SET ("SET BARRA=AZUL"). Os tons puxam para os do
 * XP e do Vista; quem quiser outro usa o hexadecimal. */
static const struct { const char* n; uint32_t c; } th_names[] = {
  {"azul", 0x245EDCu},     {"azulclaro", 0x6FA8F5u}, {"azulescuro", 0x0A246Au},
  {"verde", 0x3C9A3Cu},    {"verdeclaro", 0x7BC86Fu},{"verdeescuro", 0x24702Au},
  {"branco", 0xFFFFFFu},   {"preto", 0x000000u},     {"cinza", 0x808080u},
  {"cinzaclaro", 0xD4D0C8u},{"cinzaescuro", 0x3C3C3Cu},{"prata", 0xC0C0C0u},
  {"grafite", 0x2B2F36u},  {"vermelho", 0xE0432Bu},  {"laranja", 0xF08A24u},
  {"amarelo", 0xF2C200u},  {"bege", 0xECE9D8u},      {"roxo", 0x7B4FA0u},
  {"vidro", 0x9CC3E6u},    {"vidroescuro", 0x1E2A38u},
};

/* Hexadecimal (RRGGBB, com ou sem 0x/#) ou nome da tabela acima. */
static int th_color(const char* s, int n, uint32_t* out) {
  char low[16];
  int i, k;
  if (n > 0 && s[0] == '#') {
    s++;
    n--;
  }
  if (th_hex(s, n, out)) return 1;
  if (n <= 0 || n >= (int)sizeof(low)) return 0;
  for (i = 0, k = 0; i < n; i++) {
    char c = s[i];
    if (c == '_' || c == ' ' || c == '-') continue;
    low[k++] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
  }
  low[k] = 0;
  for (i = 0; i < (int)(sizeof(th_names) / sizeof(th_names[0])); i++)
    if (th_streq(low, th_names[i].n)) {
      *out = th_names[i].c;
      return 1;
    }
  return 0;
}

/* "30%" ou "30" -> 30 (0..100). */
static int th_pct(const char* s, int n) {
  int v = th_int(s, n);
  return v > 100 ? 100 : v;
}

static int th_find_dir(const char* name, char* out, int max);

/* Uma linha chave=valor do TEMA.CFG da pasta do tema. */
static void th_key(struct ui_theme* t, const char* k, int kn, const char* v, int vn) {
  static const struct { const char* k; int off; } cols[] = {
#define TC(n, f) { n, (int)__builtin_offsetof(struct ui_theme, f) }
    TC("barra", bar), TC("painel", panel), TC("titulo", title_a), TC("tituloin", title_i),
    TC("texto", text), TC("textotitulo", ttext), TC("fraco", dim), TC("destaque", accent),
    TC("borda", border), TC("realce", hot), TC("realcetexto", hot_text),
    TC("fechar", close), TC("botaotitulo", tbtn), TC("desk", desk), TC("rotulo", label),
    TC("w_face", w_face), TC("w_bg", w_bg), TC("w_panel", w_panel), TC("w_texto", w_text),
    TC("w_fraco", w_dim), TC("w_desab", w_dis), TC("w_sel", w_sel),
    TC("w_seltexto", w_sel_text), TC("w_campo", w_field), TC("w_borda", w_border),
    TC("w_destaque", w_accent),
#undef TC
  };
  char key[32];
  int i, j;
  if (kn <= 0 || kn >= (int)sizeof(key)) return;
  /* minusculas; no TEMA.SET "BARRA_TRANSPARENCIA" = "barratransparencia"
   * (o "_" so fica nas chaves w_*) */
  for (i = 0, j = 0; i < kn; i++) {
    char c = k[i];
    if (c == '_' && !(j == 1 && key[0] == 'w')) continue;
    key[j++] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
  }
  key[j] = 0;
  for (i = 0; i < (int)(sizeof(cols) / sizeof(cols[0])); i++) {
    if (th_streq(key, cols[i].k)) {
      th_color(v, vn, (uint32_t*)((char*)t + cols[i].off));
      return;
    }
  }
  /* degrade, botao Iniciar e transparencias (temas XP e Glasses) */
  if (th_streq(key, "titulo2")) { t->title_g = th_color(v, vn, &t->title_a2); return; }
  if (th_streq(key, "tituloin2")) { t->title_ig = th_color(v, vn, &t->title_i2); return; }
  if (th_streq(key, "barra2")) { t->bar_g = th_color(v, vn, &t->bar2); return; }
  if (th_streq(key, "barratexto")) { t->bar_text_on = th_color(v, vn, &t->bar_text); return; }
  if (th_streq(key, "barrafraco")) { t->bar_dim_on = th_color(v, vn, &t->bar_dim); return; }
  if (th_streq(key, "iniciar")) { t->start_on = th_color(v, vn, &t->start); return; }
  if (th_streq(key, "iniciar2")) { t->start_g = th_color(v, vn, &t->start2); return; }
  if (th_streq(key, "iniciartexto")) {
    t->start_text_on = th_color(v, vn, &t->start_text);
    return;
  }
  if (th_streq(key, "iniciarrotulo")) {
    for (i = 0; i < vn && i < (int)sizeof(t->start_label) - 1; i++) t->start_label[i] = v[i];
    t->start_label[i] = 0;
    return;
  }
  if (th_streq(key, "iconesde")) {
    char nm[16];
    th_copy(nm, (int)sizeof(nm), v, vn);
    for (i = 0; nm[i]; i++)
      if (nm[i] == '\\' || nm[i] == '/' || nm[i] == ':' || nm[i] == '.') return;
    if (!th_find_dir(nm, t->icon_dir, (int)sizeof(t->icon_dir))) t->icon_dir[0] = 0;
    return;
  }
  if (th_streq(key, "bordavidro")) {
    t->glass_b = th_int(v, vn);
    if (t->glass_b > 12) t->glass_b = 12;
    return;
  }
  if (th_streq(key, "tituloalfa")) {
    t->title_alpha = th_int(v, vn);
    if (t->title_alpha >= 255) t->title_alpha = 0;
    return;
  }
  /* transparencia em %: 0 = opaco, 100 = invisivel */
  if (th_streq(key, "titulotransparencia") || th_streq(key, "barratransparencia") ||
      th_streq(key, "paineltransparencia")) {
    int a = 255 - th_pct(v, vn) * 255 / 100;
    if (a < 16) a = 16;   /* sumir de vez nao ajuda ninguem */
    if (key[0] == 't') t->title_alpha = a >= 255 ? 0 : a;
    else if (key[0] == 'b') t->bar_a = a;
    else t->panel_a = a;
    return;
  }
  if (th_streq(key, "estilo")) t->modern = vn >= 7 && (v[0] == 'm' || v[0] == 'M');
  else if (th_streq(key, "icones")) t->icons = vn >= 7 && (v[0] == 'a' || v[0] == 'A');
  else if (th_streq(key, "prato")) {
    th_copy(t->plate, (int)sizeof(t->plate), v, vn);
    t->plate_glass = th_streq(t->plate, "VIDRO");
  } else if (th_streq(key, "pratocor")) {
    t->plate_tint_on = th_color(v, vn, &t->plate_tint);
  } else if (th_streq(key, "pratotransparencia")) {
    t->plate_tint_a = 255 - th_pct(v, vn) * 255 / 100;
    if (t->plate_tint_a < 1) t->plate_tint_a = 1;
  }
  else if (th_streq(key, "rotulosombra")) {
    t->label_sh_on = th_color(v, vn, &t->label_sh);
  } else if (th_streq(key, "barraalfa")) t->bar_a = th_int(v, vn);
  else if (th_streq(key, "painelalfa")) t->panel_a = th_int(v, vn);
  else if (th_streq(key, "raio")) t->radius = th_int(v, vn);
  else if (th_streq(key, "icone")) t->icon_px = th_int(v, vn);
  else if (th_streq(key, "w_raio")) t->w_radius = th_int(v, vn);
  else if (th_streq(key, "w_btn")) t->w_btn_h = th_int(v, vn);
  else if (th_streq(key, "w_linha")) t->w_row_h = th_int(v, vn);
}

/* Le chave=valor de um arquivo de texto; ';' e '#' comecam comentario. */
static void th_parse(const char* cfg, int n, struct ui_theme* t, char* tema, int tmax) {
  int i = 0;
  while (i < n) {
    int j = i, e, kq;
    while (j < n && cfg[j] != '\n' && cfg[j] != '\r') j++;
    while (i < j && (cfg[i] == ' ' || cfg[i] == '\t')) i++;
    /* TEMA.SET: "SET CHAVE=VALOR", como no AUTOEXEC; "REM" e comentario */
    if (j - i > 4 && (cfg[i] | 32) == 's' && (cfg[i + 1] | 32) == 'e' &&
        (cfg[i + 2] | 32) == 't' && (cfg[i + 3] == ' ' || cfg[i + 3] == '\t')) {
      i += 4;
      while (i < j && (cfg[i] == ' ' || cfg[i] == '\t')) i++;
    }
    if (j - i >= 3 && (cfg[i] | 32) == 'r' && (cfg[i + 1] | 32) == 'e' &&
        (cfg[i + 2] | 32) == 'm' && (j - i == 3 || cfg[i + 3] == ' ')) i = j;
    if (i < j && cfg[i] != ';' && cfg[i] != '#') {
      for (kq = i; kq < j && cfg[kq] != '='; kq++) { }
      if (kq < j) {
        int ke = kq, vs = kq + 1;
        while (ke > i && cfg[ke - 1] == ' ') ke--;
        while (vs < j && cfg[vs] == ' ') vs++;
        e = j;
        while (e > vs && (cfg[e - 1] == ' ' || cfg[e - 1] == '\t')) e--;
        if (tema && ke - i == 4 && (cfg[i] == 't' || cfg[i] == 'T') &&
            (cfg[i + 1] == 'e' || cfg[i + 1] == 'E'))
          th_copy(tema, tmax, cfg + vs, e - vs);
        else if (t)
          th_key(t, cfg + i, ke - i, cfg + vs, e - vs);
      }
    }
    while (j < n && (cfg[j] == '\n' || cfg[j] == '\r')) j++;
    i = j;
  }
}

/* Acha "X:\SODOS\ICONS\<nome>\" na primeira unidade que tem a pasta. */
static int th_find_dir(const char* name, char* out, int max) {
  static const char order[] = "DUCEFGHIJKLMNOPQRSTVWXYZ";
  static const char pre[] = "X:\\SODOS\\ICONS\\";
  int d;
  for (d = 0; order[d]; d++) {
    char path[56];
    int i = 0, j;
    if (order[d] != 'U' && !drives_is_mounted(order[d])) continue;
    if (order[d] == 'U' && !drives_is_mounted('U')) continue;
    for (j = 0; pre[j]; j++) path[i++] = pre[j];
    for (j = 0; name[j] && i < 44; j++) path[i++] = name[j];
    path[i++] = '\\';
    path[i] = 0;
    path[0] = order[d];
    {
      char cfgp[64];
      int k;
      for (k = 0; path[k]; k++) cfgp[k] = path[k];
      for (j = 0; "TEMA.CFG"[j]; j++) cfgp[k++] = "TEMA.CFG"[j];
      cfgp[k] = 0;
      if (file_size(cfgp) < 0) {
        cfgp[k - 3] = 'S';   /* ou so o TEMA.SET */
        cfgp[k - 2] = 'E';
        cfgp[k - 1] = 'T';
        if (file_size(cfgp) < 0) continue;
      }
    }
    if (i >= max) return 0;
    for (j = 0; j <= i; j++) out[j] = path[j];
    return 1;
  }
  return 0;
}

static void icn_flush(void);   /* cache de icones, mais abaixo */
static int win_api_dirty;

/* Carrega o tema 'name' (pasta em \SODOS\ICONS). Sem a pasta, so CLASSICO
 * vale (as cores de sempre). 0 = trocou. */
static int ui_theme_load(const char* name) {
  struct ui_theme t = ui_th_classic;
  char nm[16];
  static char cfg[4096];   /* o TEMA.SET, com os comentarios, passa de 2 KB */
  int n;
  th_copy(nm, (int)sizeof(nm), name && name[0] ? name : "CLASSICO", 15);
  for (n = 0; nm[n]; n++)
    if (nm[n] == '\\' || nm[n] == '/' || nm[n] == ':' || nm[n] == '.') return -1;
  th_copy(t.name, (int)sizeof(t.name), nm, 15);
  if (th_find_dir(nm, t.dir, (int)sizeof(t.dir))) {
    char p[64];
    int i, j;
    for (i = 0; t.dir[i]; i++) p[i] = t.dir[i];
    for (j = 0; "TEMA.CFG"[j]; j++) p[i++] = "TEMA.CFG"[j];
    p[i] = 0;
    n = file_load(p, cfg, (int)sizeof(cfg));
    if (n > 0) th_parse(cfg, n, &t, 0, 0);
    /* TEMA.SET ("SET BARRA=AZUL", "SET BARRA_TRANSPARENCIA=30%") vem depois e
     * manda no que repetir */
    p[i - 3] = 'S';
    p[i - 2] = 'E';
    p[i - 1] = 'T';
    n = file_load(p, cfg, (int)sizeof(cfg));
    if (n > 0) th_parse(cfg, n, &t, 0, 0);
  } else if (!th_streq(nm, "CLASSICO")) {
    serial_puts("[tema] sem \\SODOS\\ICONS\\");
    serial_puts(nm);
    serial_puts("\n");
    return -1;
  }
  if (t.plate_glass) {   /* prato=VIDRO sem pratocor/pratotransparencia */
    if (!t.plate_tint_on) t.plate_tint = 0xFFFFFFu;
    if (!t.plate_tint_a) t.plate_tint_a = 64;
  }
  if (t.radius < 0 || t.radius > 20) t.radius = 8;
  if (t.icon_px < 16 || t.icon_px > 96) t.icon_px = 32;
  t.gen = ui_th.gen + 1;
  ui_th = t;
  icn_flush();
  win_api_dirty = 1;
  serial_puts("[tema] ");
  serial_puts(ui_th.name);
  serial_puts(ui_th.dir[0] ? " em " : " (interno)");
  if (ui_th.dir[0]) serial_puts(ui_th.dir);
  serial_puts("\n");
  return 0;
}

/* D:\SODOS\TEMA.CFG (escolha do usuario). */
static void ui_theme_boot(void) {
  static char cfg[256];
  char tema[16];
  int n;
  tema[0] = 0;
  n = file_load("D:\\SODOS\\TEMA.CFG", cfg, (int)sizeof(cfg));
  if (n <= 0) n = file_load("U:\\SODOS\\TEMA.CFG", cfg, (int)sizeof(cfg));
  if (n > 0) th_parse(cfg, n, 0, tema, (int)sizeof(tema));
  if (!tema[0] || ui_theme_load(tema) != 0) ui_theme_load("CLASSICO");
}

/* ---- icones do tema (NOME.ICN: "ICN1", u16 w, u16 h, RGBA) --------------
 * Cache por nome (inclusive os que faltam, para nao reler o disco a cada
 * quadro) e uma copia ja reduzida, em alfa pre-multiplicado, no ultimo
 * tamanho pedido. Memoria do alto (umalloc_top): sai na troca de tema. */
#define ICN_MAX 96
struct icn_ent {
  char name[12];
  uint8_t* src;     /* arquivo inteiro (cabecalho + RGBA) */
  int w, h;
  uint32_t* sc;     /* reduzida: 0xAARRGGBB pre-multiplicada */
  int ss, sw, sh;   /* lado pedido e tamanho real da reduzida; com miss, ss
                     * guarda o irq_ticks da ultima tentativa (sc e 0, entao
                     * o icn_scale nao o le; o tamanho fica, por causa do TROCA) */
  int miss;         /* 1 = nao carregou, tenta de novo; 2 = arquivo invalido */
};
static struct icn_ent icn_tab[ICN_MAX];
static int icn_n;

static void icn_flush(void) {
  int i;
  for (i = 0; i < icn_n; i++) {
    if (icn_tab[i].src) ufree(icn_tab[i].src);
    if (icn_tab[i].sc) ufree(icn_tab[i].sc);
    icn_tab[i].src = 0;
    icn_tab[i].sc = 0;
  }
  icn_n = 0;
}

/* Falha de leitura (disco ocupado por outra tarefa, memoria do alto cheia)
 * nao fica no cache para sempre: o menu Iniciar perdia NOTAS, GERENC, CONFIG
 * etc. ate a proxima troca de tema. Tenta de novo depois de ICN_RETRY_MS;
 * so o arquivo que nao existe (miss = 2) nao e relido. */
#define ICN_RETRY_MS 2000u
static void icn_fail(struct icn_ent* e, const char* why, int miss) {
  if (e->miss != miss) {   /* uma linha por mudanca, nao a cada quadro */
    serial_puts("[tema] icone ");
    serial_puts(e->name);
    serial_puts(": ");
    serial_puts(why);
    serial_puts("\n");
  }
  e->miss = miss;
  e->ss = (int)(uint32_t)irq_ticks();
}

static struct icn_ent* icn_get(const char* name) {
  struct icn_ent* e;
  char path[64];
  int i, j, sz, w, h, rd;
  uint8_t* b;
  if (!ui_th.icons || !ui_th.dir[0] || !gfx_bochs || !um_ready() || !name || !name[0])
    return 0;
  /* O nome guardado esta em maiusculas (th_copy, 11 letras): compara assim.
   * Com o th_streq, "Pasta" ou "arquivo" do desktop e "Claude" da barra nunca
   * achavam a propria entrada e criavam outra a cada quadro; as 96 enchiam e
   * os icones do menu Iniciar pedidos depois (NOTAS, GERENC...) ficavam sem. */
  {
    char up_name[12];
    th_copy(up_name, (int)sizeof(up_name), name, 11);
    for (i = 0; i < icn_n; i++)
      if (th_streq(icn_tab[i].name, up_name)) break;
  }
  if (i < icn_n) {
    e = &icn_tab[i];
    if (!e->miss) return e;
    if (e->miss == 2 || (uint32_t)irq_ticks() - (uint32_t)e->ss < ICN_RETRY_MS) return 0;
  } else {
    if (icn_n >= ICN_MAX) return 0;
    e = &icn_tab[icn_n++];
    th_copy(e->name, (int)sizeof(e->name), name, 11);
    e->miss = 0;
    e->src = 0;
    e->sc = 0;
    e->ss = 0;
  }
  {
    const char* d = ui_th.icon_dir[0] ? ui_th.icon_dir : ui_th.dir;   /* iconesde= */
    for (i = 0; d[i] && i < 40; i++) path[i] = d[i];
  }
  for (j = 0; e->name[j]; j++) path[i++] = e->name[j];
  path[i++] = '.';
  path[i++] = 'I';
  path[i++] = 'C';
  path[i++] = 'N';
  path[i] = 0;
  sz = file_size(path);
  if (sz < 0) {
    icn_fail(e, "sem arquivo ou leitura falhou", 1);
    return 0;
  }
  if (sz < 9 || sz > 8 + 128 * 128 * 4) {
    icn_fail(e, "tamanho invalido", 2);
    return 0;
  }
  b = (uint8_t*)umalloc_top((uint32_t)sz + 1);
  if (!b) {
    icn_fail(e, "sem memoria", 1);
    return 0;
  }
  rd = file_load(path, (char*)b, sz + 1);
  if (rd != sz) {
    ufree(b);
    icn_fail(e, "leitura curta", 1);
    return 0;
  }
  if (b[0] != 'I' || b[1] != 'C' || b[2] != 'N' || b[3] != '1') {
    ufree(b);
    icn_fail(e, "nao e ICN1", 2);
    return 0;
  }
  w = b[4] | (b[5] << 8);
  h = b[6] | (b[7] << 8);
  if (w < 1 || h < 1 || w > 128 || h > 128 || 8 + w * h * 4 > sz) {
    ufree(b);
    icn_fail(e, "cabecalho invalido", 2);
    return 0;
  }
  if (e->miss) serial_puts("[tema] icone carregado na nova tentativa\n");
  e->src = b;
  e->w = w;
  e->h = h;
  e->miss = 0;
  return e;
}

/* Reduz para caber em s x s (media da area; para cima, vizinho mais perto). */
static int icn_scale(struct icn_ent* e, int s) {
  int iw, ih, x, y;
  const uint8_t* px;
  if (s < 1) return 0;
  if (e->sc && e->ss == s) return 1;
  if (e->sc) ufree(e->sc);
  e->sc = 0;
  if (e->w >= e->h) {
    iw = s;
    ih = e->h * s / e->w;
  } else {
    ih = s;
    iw = e->w * s / e->h;
  }
  if (iw < 1) iw = 1;
  if (ih < 1) ih = 1;
  e->sc = (uint32_t*)umalloc_top((uint32_t)(iw * ih * 4));
  if (!e->sc) return 0;
  px = e->src + 8;
  for (y = 0; y < ih; y++) {
    int y0 = y * e->h / ih, y1 = (y + 1) * e->h / ih;
    if (y1 <= y0) y1 = y0 + 1;
    for (x = 0; x < iw; x++) {
      int x0 = x * e->w / iw, x1 = (x + 1) * e->w / iw, sx, sy;
      uint32_t ar = 0, ag = 0, ab = 0, aa = 0, n = 0;
      if (x1 <= x0) x1 = x0 + 1;
      for (sy = y0; sy < y1; sy++)
        for (sx = x0; sx < x1; sx++) {
          const uint8_t* p = px + (sy * e->w + sx) * 4;
          uint32_t a = p[3];
          ar += p[0] * a;
          ag += p[1] * a;
          ab += p[2] * a;
          aa += a;
          n++;
        }
      ar /= 255u * n;
      ag /= 255u * n;
      ab /= 255u * n;
      aa /= n;
      e->sc[y * iw + x] = (aa << 24) | (ar << 16) | (ag << 8) | ab;
    }
  }
  e->ss = s;
  e->sw = iw;
  e->sh = ih;
  return 1;
}

/* Desenha centrado no quadrado (x,y,s), misturando com o que ja esta na tela. */
static void icn_draw(struct icn_ent* e, int x, int y, int s) {
  int ox, oy, r;
  if (!e || !icn_scale(e, s)) return;
  ox = x + (s - e->sw) / 2;
  oy = y + (s - e->sh) / 2;
  for (r = 0; r < e->sh; r++) {
    int dy = oy + r, c0 = 0, c1 = e->sw, c;
    const uint32_t* src = e->sc + r * e->sw;
    volatile uint32_t* row;
    if (dy < 0 || dy >= (int)gfx_h) continue;
    if (ox < 0) c0 = -ox;
    if (ox + c1 > (int)gfx_w) c1 = (int)gfx_w - ox;
    if (c0 >= c1) continue;
    row = gfx_offscreen
      ? (volatile uint32_t*)(GFX_RAM + ((uint32_t)dy * gfx_w + (uint32_t)ox) * 4u)
      : (volatile uint32_t*)(gfx_lfb + ((uint32_t)dy + gfx_draw_y0) * gfx_pitch_bytes +
                             (uint32_t)ox * 4u);
    for (c = c0; c < c1; c++) {
      uint32_t p = src[c], a = p >> 24, k, d;
      if (!a) continue;
      if (a == 255) {
        row[c] = p & 0xFFFFFFu;
        continue;
      }
      k = 255u - a;
      d = row[c];
      row[c] = ((((d >> 16) & 0xFFu) * k / 255u + ((p >> 16) & 0xFFu)) << 16) |
               ((((d >> 8) & 0xFFu) * k / 255u + ((p >> 8) & 0xFFu)) << 8) |
               ((d & 0xFFu) * k / 255u + (p & 0xFFu));
    }
  }
}

/* ---------------------------------------------------------------------------
 * Prato de vidro (prato=VIDRO, 2026-12-04): no lugar do FUNDO.ICN, o mesmo
 * circulo (centro em 29/64, raio 25/64 do icone) com o que esta atras BORRADO,
 * como o vidro do iPhone: desfoque (caixa 2x nos dois eixos, quase gaussiano),
 * cor um pouco mais viva, um veu da pratocor, brilho em cima, um fio de luz na
 * borda (mais forte nas diagonais) e sombra macia embaixo. Le a tela: so serve
 * logo depois de pintar o fundo (desktop, barra), e e o que acontece; redesenhar
 * por cima dele mesmo borraria de novo.
 * ------------------------------------------------------------------------- */
#define PG_MAX 160
static uint32_t pg_a[PG_MAX * PG_MAX], pg_b[PG_MAX * PG_MAX];

static volatile uint32_t* pg_row(int y) {
  return gfx_offscreen
           ? (volatile uint32_t*)(GFX_RAM + (uint32_t)y * gfx_w * 4u)
           : (volatile uint32_t*)(gfx_lfb + ((uint32_t)y + gfx_draw_y0) * gfx_pitch_bytes);
}

/* Caixa de raio br ao longo de um eixo: n pontos de passo st, m linhas de passo ls. */
static void pg_box(const uint32_t* src, uint32_t* dst, int n, int st, int m, int ls, int br) {
  int l, i;
  for (l = 0; l < m; l++) {
    const uint32_t* s = src + l * ls;
    uint32_t* d = dst + l * ls;
    uint32_t sr = 0, sg = 0, sb = 0, cnt = (uint32_t)(2 * br + 1);
    for (i = -br; i <= br; i++) {
      uint32_t p = s[(i < 0 ? 0 : i >= n ? n - 1 : i) * st];
      sr += (p >> 16) & 0xFFu;
      sg += (p >> 8) & 0xFFu;
      sb += p & 0xFFu;
    }
    for (i = 0; i < n; i++) {
      uint32_t pin, pout;
      int a = i + br + 1, b = i - br;
      d[i * st] = ((sr / cnt) << 16) | ((sg / cnt) << 8) | (sb / cnt);
      pin = s[(a >= n ? n - 1 : a) * st];
      pout = s[(b < 0 ? 0 : b) * st];
      sr += ((pin >> 16) & 0xFFu) - ((pout >> 16) & 0xFFu);
      sg += ((pin >> 8) & 0xFFu) - ((pout >> 8) & 0xFFu);
      sb += (pin & 0xFFu) - (pout & 0xFFu);
    }
  }
}

static uint32_t pg_isqrt(uint32_t v) {
  uint32_t r = 0, b = 1u << 30;
  while (b > v) b >>= 2;
  while (b) {
    if (v >= r + b) {
      v -= r + b;
      r = (r >> 1) + b;
    } else {
      r >>= 1;
    }
    b >>= 2;
  }
  return r;
}

static uint32_t pg_mix(uint32_t c, uint32_t w, uint32_t a) {   /* a: 0..256 */
  uint32_t r = ((c >> 16) & 0xFFu) * (256u - a) + ((w >> 16) & 0xFFu) * a;
  uint32_t g = ((c >> 8) & 0xFFu) * (256u - a) + ((w >> 8) & 0xFFu) * a;
  uint32_t b = (c & 0xFFu) * (256u - a) + (w & 0xFFu) * a;
  return ((r >> 8) << 16) | ((g >> 8) << 8) | (b >> 8);
}

/* Cache do prato pronto (definido no fim do arquivo, por causa da TROCA). */
static int pgc_hit(int x, int y, int s, int bx0, int by0, int bw, int bh, uint64_t hsh);
static void pgc_put(int x, int y, int s, int bx0, int by0, int bw, int bh, uint64_t hsh);
static void pgc_limpa(void);
static void th_glass_draw(int bx0, int by0, int bw, int bh, int br, int r, int r4, int cx,
                          int cy, int cx4, int cy4, uint32_t tint, uint32_t ta);

/* 1 = desenhou o prato de vidro do icone (x,y,s) */
static int th_glass_plate(int x, int y, int s) {
  int cx4 = x * 4 + s * 29 / 16, cy4 = y * 4 + s * 29 / 16, r4 = s * 25 / 16;
  int r = r4 / 4, cx = cx4 / 4, cy = cy4 / 4, br, bx0, by0, bx1, by1, bw, bh, px, py;
  uint32_t tint = ui_th.plate_tint, ta = (uint32_t)ui_th.plate_tint_a;
  if (!gfx_bochs || r < 4) return 0;
  br = r / 3;
  if (br < 2) br = 2;
  if (br > 12) br = 12;
  bx0 = cx - r - br - 2;
  by0 = cy - r - br - 2;
  bx1 = cx + r + br + 3;
  by1 = cy + r + br + 6;
  if (bx0 < 0) bx0 = 0;
  if (by0 < 0) by0 = 0;
  if (bx1 > (int)gfx_w) bx1 = (int)gfx_w;
  if (by1 > (int)gfx_h) by1 = (int)gfx_h;
  bw = bx1 - bx0;
  bh = by1 - by0;
  if (bw <= 0 || bh <= 0 || bw > PG_MAX || bh > PG_MAX) return 0;
  {
    /* O prato so depende do fundo sob ele, da posicao e do veu do tema: com
     * o mesmo fundo, o pgc devolve o retangulo pronto e pula o desfoque. */
    uint64_t hsh = 1469598103934665603ull ^ ((uint64_t)tint << 9) ^ ta;
    for (py = 0; py < bh; py++) {
      volatile uint32_t* row = pg_row(by0 + py) + bx0;
      for (px = 0; px < bw; px++) {
        uint32_t v = row[px] & 0xFFFFFFu;
        pg_a[py * bw + px] = v;
        hsh = (hsh ^ v) * 1099511628211ull;
      }
    }
    if (pgc_hit(x, y, s, bx0, by0, bw, bh, hsh)) return 1;
    th_glass_draw(bx0, by0, bw, bh, br, r, r4, cx, cy, cx4, cy4, tint, ta);
    pgc_put(x, y, s, bx0, by0, bw, bh, hsh);
  }
  return 1;
}

/* O prato em si: desfoque do fundo (ja em pg_a), veu, brilho e sombra. */
static void th_glass_draw(int bx0, int by0, int bw, int bh, int br, int r, int r4, int cx,
                          int cy, int cx4, int cy4, uint32_t tint, uint32_t ta) {
  int bx1 = bx0 + bw, by1 = by0 + bh, px, py, k;
  for (k = 0; k < 2; k++) {
    pg_box(pg_a, pg_b, bw, 1, bh, bw, br);   /* na linha */
    pg_box(pg_b, pg_a, bh, bw, bw, 1, br);   /* na coluna */
  }
  for (py = cy - r - 2; py <= cy + r + 5; py++) {
    volatile uint32_t* row;
    if (py < by0 || py >= by1) continue;
    row = pg_row(py);
    for (px = cx - r - 3; px <= cx + r + 3; px++) {
      int dx4, dy4, d4, cov;
      uint32_t o, c, L, cr, cg, cb;
      if (px < bx0 || px >= bx1) continue;
      dx4 = px * 4 + 2 - cx4;
      dy4 = py * 4 + 2 - cy4;
      d4 = (int)pg_isqrt((uint32_t)(dx4 * dx4 + dy4 * dy4));
      o = row[px];
      if (d4 > r4 + 2) {
        /* sombra macia, 2 px abaixo, so fora do prato */
        int sy4 = dy4 - 8, e = (int)pg_isqrt((uint32_t)(dx4 * dx4 + sy4 * sy4));
        if (e < r4 + 14) {
          uint32_t a = (uint32_t)(r4 + 14 - e) * 40u / 14u;
          row[px] = pg_mix(o, 0, a);
        }
        continue;
      }
      c = pg_a[(py - by0) * bw + (px - bx0)];
      /* cor mais viva (saturacao x1,3) */
      cr = (c >> 16) & 0xFFu;
      cg = (c >> 8) & 0xFFu;
      cb = c & 0xFFu;
      L = (cr * 77u + cg * 150u + cb * 29u) >> 8;
      {
        int v[3] = {(int)cr, (int)cg, (int)cb}, j;
        for (j = 0; j < 3; j++) {
          v[j] = (int)L + (v[j] - (int)L) * 13 / 10;
          if (v[j] < 0) v[j] = 0;
          if (v[j] > 255) v[j] = 255;
        }
        c = ((uint32_t)v[0] << 16) | ((uint32_t)v[1] << 8) | (uint32_t)v[2];
      }
      c = pg_mix(c, tint, ta);                           /* veu */
      {
        int t = (py - (cy - r)) * 256 / (2 * r + 1);     /* 0 em cima, 256 embaixo */
        if (t < 0) t = 0;
        if (t > 256) t = 256;
        c = pg_mix(c, 0xFFFFFFu, (uint32_t)(48 * (256 - t) / 256));   /* brilho de cima */
      }
      {
        int e = r4 - d4;                                  /* ate a borda, em 1/4 px */
        if (e < 7) {
          int hh = dx4 + dy4;
          if (hh < 0) hh = -hh;
          hh = d4 > 0 ? hh * 181 / d4 : 0;                /* 0..256: forte nas diagonais */
          if (hh > 256) hh = 256;
          c = pg_mix(c, 0xFFFFFFu, (uint32_t)((60 + hh * 150 / 256) * (7 - (e < 0 ? 0 : e)) / 7));
        }
      }
      cov = (r4 + 2 - d4) * 64;                           /* borda lisa (1 px) */
      if (cov > 256) cov = 256;
      if (cov < 0) cov = 0;
      row[px] = pg_mix(o & 0xFFFFFFu, c, (uint32_t)cov);
    }
  }
}

/* Icone do desktop no tema: prato (FUNDO) e o glifo no centro dele.
 * O prato do mkicons.py tem o circulo centrado em 29/64. 1 = desenhou. */
static int th_desk_icon(const char* name, int x, int y, int s) {
  struct icn_ent* g = icn_get(name);
  struct icn_ent* p;
  if (!g) return 0;
  if (ui_th.plate_glass && th_glass_plate(x, y, s)) {
    int gs = s * 54 / 100, c = s * 29 / 64;
    icn_draw(g, x + c - gs / 2, y + c - gs / 2, gs);
    return 1;
  }
  p = ui_th.plate[0] && !ui_th.plate_glass ? icn_get(ui_th.plate) : 0;
  if (p) {
    int gs = s * 54 / 100, c = s * 29 / 64;
    icn_draw(p, x, y, s);
    icn_draw(g, x + c - gs / 2, y + c - gs / 2, gs);
  } else {
    icn_draw(g, x, y, s);
  }
  return 1;
}

/* Icone de uma linha de menu, pelo texto dela. */
static const char* th_menu_icon(const char* label) {
  static const char* const map[][2] = {
    {"Bloco de notas", "NOTAS"}, {"Gerenciador", "GERENC"}, {"Explorer", "EXPLORER"},
    {"Configuracoes", "CONFIG"}, {"Navegador", "NAVEGA"}, {"Command", "COMMAND"},
    {"Sair", "SAIR"}, {"Tela", "TELA"}, {"Fontes", "FONTES"},
    {"Fontes avancadas", "FONTADV"}, {"Design", "DESIGN"}, {"Menu", "MENU"},
    {"Abrir com", "ABRIRCOM"}, {"Temas", "TEMAS"}, {"Nova pasta", "PASTA"},
    {"Console", "CMD"}, {"Configuracoes de tela", "TELA"}, {"Novo arquivo", "ARQUIVO"},
    {"Fechar ambiente", "ATALHO"}, {"Reiniciar", "REINIC"}, {"Desligar", "SAIR"},
    {"Gerenciador de programas", "GERENC"}, {"Analisador de arena baixa", "TOP"},
    {"Fechar", "SAIR"},
    {"Novo ambiente", "AMBIENTE"},
  };
  int i;
  for (i = 0; i < (int)(sizeof(map) / sizeof(map[0])); i++)
    if (th_streq(map[i][0], label)) return map[i][1];
  return 0;
}

