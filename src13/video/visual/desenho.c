/* visual/desenho.c - config de video (VIDEOCFG), retangulos e cantos, moldura de vidro, sombra, buffer de tras e quadro.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---------------------------------------------------------------------------
 * Configuracao de video escolhida pelo VIDEOCFG.EXE:
 *   gfx_quality  0 = retro (como sempre foi: alfa binario, sem mistura)
 *                1 = avancado (mistura alfa em gui_pixels)
 *   desk_rgb     cor de fundo do desktop (0xRRGGBB; 0 = o teal padrao)
 *   desk_wall    papel de parede ja escalado para a tela, na ordem do LFB
 *                (palavra 0x00RRGGBB, que vira B,G,R no byte a byte)
 * ------------------------------------------------------------------------- */
static uint32_t* desk_wall;
static uint32_t desk_wall_w, desk_wall_h; /* tamanho em que desk_wall foi escalado */
static uint32_t desk_rgb;
static int gfx_quality;
/* Interface escolhida em Design (VIDEO.CFG). menu_pos: 0 esquerda, 1 centro, 2 direita. */
static int ui_menu_pos;
static int ui_glass;      /* 1 = menu Iniciar translucido */
static int ui_ia;         /* 1 = painel de IA ligado */
static int ui_ia_launch;  /* pedido de abrir o AIPANEL pendente */
/* pedido de abrir um programa no WIN (k_win_launch) */
static char launch_path[LINKEXT_PATH_MAX];
/* arquivo ou endereco (LINKEXT, ShellExecute de URL do WINE); "" = sem.
 * Enderecos de login passam de 500 caracteres: nao e o LINKEXT_PATH_MAX. */
static char launch_arg[2048];
static int launch_pending;
static void launch_drv_note(void);
/* BOX (docs/BOX.md): o pedido de abertura e o que se abre agora nascem nela.
 * *_quieto: sem tirar o foco do usuario. */
static int launch_box, launch_quieto;
static int bv_nasce, bv_quieto;
static int bv_pedido_quieto(void);
static int bv_nova(int ti, int* quieto);
static void bv_lugar(int i, int num, int th, int* x, int* y, int* w, int* h);
static void bv_poe(int i, int num, int quieto);
static void bv_abre(int num, int quieto);
static void bv_abriu(void);
static void bv_bomba(void);
static void bv_setas(void);
static int bv_seta_vista(int k, int* x, int* y, int* w, int* h);
/* Areas de trabalho virtuais (docs/AREAS.md; o codigo vem depois do minimizar) */
#define AV_N     4
#define AV_MIN0  32     /* min da janela escondida por estar noutra area */
#define AV_TODAS 0xFF   /* a janela aparece em todas (paineis, SODOS IA) */
#define AV_PRINC 0xFE   /* dois monitores: na tela da esquerda, que nao troca */
static int av_at;       /* a area que o monitor mostra (0..AV_N - 1) */
static uint8_t* av_jan(int i);   /* a area da janela i (BX_JAN) */
static int av_vista(void);
static int av_na(int i);
static int av_ve(int a);
static int av_na_a(int a);
static int av_x2(void);

/* D:\SODOS\WIN.CFG: cada linha run=<linha do prompt> abre um Command quando
 * o WIN sobe e roda a linha nele, a vista (a API e a PONTE do START.BAT, por
 * exemplo). Uma vez por boot: fechar e abrir o WIN de novo nao repete. Linhas
 * com ; ou sem run= sao ignoradas. Os Commands abrem um por quadro, na ordem. */
#define WINRUN_CFG "D:\\SODOS\\WIN.CFG"
#define WINRUN_MAX 8
#define WINRUN_LEN 200
/* Numa variavel so, com guardas nas pontas (TROCA KERNEL). */
static struct {
  uint64_t guarda0[4];
  char line[WINRUN_MAX][WINRUN_LEN];
  int n;       /* linhas run= lidas */
  int i;       /* proxima a abrir */
  int loaded;  /* o WIN.CFG ja foi lido neste boot */
  uint64_t guarda1[4];
} WR;
#define winrun_line WR.line
#define winrun_n WR.n
#define winrun_i WR.i
#define winrun_loaded WR.loaded

static void winrun_load(void) {
  static char cfg[2048];
  int n, i = 0;
  winrun_loaded = 1;
  n = file_load(WINRUN_CFG, cfg, (int)sizeof(cfg));
  if (n <= 0) return;
  if (n > (int)sizeof(cfg) - 1) n = (int)sizeof(cfg) - 1;
  cfg[n] = 0;
  while (i < n && winrun_n < WINRUN_MAX) {
    int j, k = 0;
    while (i < n && (cfg[i] == ' ' || cfg[i] == '\t')) i++;
    j = i;
    while (j < n && cfg[j] != '\n' && cfg[j] != '\r') j++;
    if (j - i > 4 && (cfg[i] == 'r' || cfg[i] == 'R') && (cfg[i + 1] == 'u' || cfg[i + 1] == 'U') &&
        (cfg[i + 2] == 'n' || cfg[i + 2] == 'N') && cfg[i + 3] == '=') {
      i += 4;
      while (i < j && cfg[i] == ' ') i++;
      while (i < j && k < WINRUN_LEN - 1) winrun_line[winrun_n][k++] = cfg[i++];
      while (k > 0 && winrun_line[winrun_n][k - 1] == ' ') k--;
      winrun_line[winrun_n][k] = 0;
      if (k > 0) {
        serial_puts("[visual] WIN.CFG run=");
        serial_puts(winrun_line[winrun_n]);
        serial_puts("\n");
        winrun_n++;
      }
    }
    i = j;
    while (i < n && (cfg[i] == '\n' || cfg[i] == '\r')) i++;
  }
}

/* Chamado a cada quadro do laco do WIN, antes de atender o pedido de abertura. */
static void winrun_service(void) {
  if (!winrun_loaded) winrun_load();
  if (winrun_i < winrun_n && !launch_pending && win_command(winrun_line[winrun_i]) == 0) winrun_i++;
}

/* D:\SODOS\WIN.CFG, secao [Launcher]: o botao SODOS/Iniciar abre o
 * LAUNCHER.EXE externo em vez do menu interno. Enabled=0 (ou o arquivo sem a
 * secao) deixa o menu do WIN como sempre. Mode=ondemand inicia o launcher no
 * primeiro clique e o mantem residente por CacheTimeout segundos depois de
 * fechar o menu; Mode=resident nao deixa o processo sair. O WIN acorda a
 * mesma instancia (k_winlauncher, como o WINMENU da tecla Win). */
#define LCFG_PATH "D:\\SODOS\\WIN.CFG"
#define LCFG_DEF_EXE "D:\\SODOS\\SYSTEM\\APPS\\LAUNCHER.EXE"
#define LCFG_EXE_MAX 200
#define LCFG_CACHE_DEF 30
static struct {
  uint64_t guarda0[4];
  int enabled;
  int sempre;      /* 1 = Mode=resident/always */
  int cache_sec;   /* CacheTimeout em segundos */
  char exe[LCFG_EXE_MAX];
  uint64_t guarda1[4];
} LC;

/* Hotkey= e o pedido de Reiniciar/Desligar do launcher. A variavel fica no
 * fim do arquivo (lcx), para a troca a quente (TROCA KERNEL) nao mudar o
 * lugar das que ja existiam. */
struct lcfg_extra {
  int hk_sc;       /* Hotkey=F1..F12: scancode (0 = sem tecla) */
  int hk_mods;     /* 1 Shift, 2 Ctrl, 4 Alt (Hotkey=Ctrl+F1) */
  int hk_preso;    /* a tecla esta apertada: a repeticao nao alterna */
  int sair;        /* pedido do launcher: 1 reiniciar, 2 desligar, 3 fechar o WIN */
};
static struct lcfg_extra* lcx(void);

/* a[0..n) igual a b (sem caixa), com b inteiro. */
static int lcfg_ci(const char* a, int n, const char* b) {
  int i;
  for (i = 0; i < n; i++) {
    unsigned char x = (unsigned char)a[i], y = (unsigned char)b[i];
    if (!y) return 0;
    if (x >= 'a' && x <= 'z') x = (unsigned char)(x - 32);
    if (y >= 'a' && y <= 'z') y = (unsigned char)(y - 32);
    if (x != y) return 0;
  }
  return b[n] == 0;
}

static void lcfg_copy(char* dst, int max, const char* s, int n) {
  int i = 0;
  if (max < 1) return;
  while (i < n && i < max - 1) { dst[i] = s[i]; i++; }
  dst[i] = 0;
}

static int lcfg_bool(const char* s, int n) {
  if (n < 1) return 0;
  return s[0] == '1' || s[0] == 't' || s[0] == 'T' || s[0] == 'y' || s[0] == 'Y' ||
         s[0] == 's' || s[0] == 'S' || s[0] == 'o' || s[0] == 'O';
}

static int lcfg_int(const char* s, int n) {
  int i = 0, v = 0, any = 0;
  while (i < n && (s[i] == ' ' || s[i] == '\t')) i++;
  if (i < n && (s[i] == '-' || s[i] == '+')) i++;
  while (i < n && s[i] >= '0' && s[i] <= '9') {
    if (v < 1000000) v = v * 10 + (s[i] - '0');
    i++;
    any = 1;
  }
  return any ? v : -1;
}

/* Hotkey=F1, Ctrl+F1, Shift+Alt+F12...: scancode da tecla F e modificadores.
 * Sem tecla F valida: sem atalho. */
static void lcfg_hotkey(const char* s, int n) {
  int i = 0, sc = 0, mods = 0;
  while (i < n) {
    int a = i, b;
    while (i < n && s[i] != '+') i++;
    b = i++;
    while (a < b && (s[a] == ' ' || s[a] == '\t')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) b--;
    if (lcfg_ci(s + a, b - a, "Ctrl") || lcfg_ci(s + a, b - a, "Control")) mods |= 2;
    else if (lcfg_ci(s + a, b - a, "Shift")) mods |= 1;
    else if (lcfg_ci(s + a, b - a, "Alt")) mods |= 4;
    else if (b - a >= 2 && (s[a] == 'F' || s[a] == 'f')) {
      int f = lcfg_int(s + a + 1, b - a - 1);
      if (f >= 1 && f <= 10) sc = 0x3B + f - 1;
      else if (f == 11 || f == 12) sc = 0x57 + f - 11;
    }
  }
  lcx()->hk_sc = sc;
  lcx()->hk_mods = sc ? mods : 0;
}

static void lcfg_load(void) {
  static char buf[2048];
  int n, i = 0, insec = 0;
  const char* def = LCFG_DEF_EXE;
  int dl = 0;
  LC.enabled = 0;
  LC.sempre = 0;
  LC.cache_sec = LCFG_CACHE_DEF;
  lcx()->hk_sc = 0;
  lcx()->hk_mods = 0;
  while (def[dl] && dl < LCFG_EXE_MAX - 1) { LC.exe[dl] = def[dl]; dl++; }
  LC.exe[dl] = 0;
  n = file_load(LCFG_PATH, buf, (int)sizeof(buf));
  if (n <= 0) return;
  if (n > (int)sizeof(buf) - 1) n = (int)sizeof(buf) - 1;
  buf[n] = 0;
  while (i < n) {
    int a, b, eq, k, v;
    while (i < n && (buf[i] == '\n' || buf[i] == '\r')) i++;
    a = i;
    while (i < n && buf[i] != '\n' && buf[i] != '\r') i++;
    b = i;
    while (a < b && (buf[a] == ' ' || buf[a] == '\t')) a++;
    while (b > a && (buf[b - 1] == ' ' || buf[b - 1] == '\t' || buf[b - 1] == '\r')) b--;
    if (a >= b) continue;
    if (buf[a] == ';' || buf[a] == '#') continue;
    if (buf[a] == '[') {
      int e = a + 1;
      while (e < b && buf[e] != ']') e++;
      while (e > a + 1 && (buf[e - 1] == ' ' || buf[e - 1] == '\t')) e--;
      insec = lcfg_ci(buf + a + 1, e - (a + 1), "Launcher");
      continue;
    }
    if (!insec) continue;
    eq = a;
    while (eq < b && buf[eq] != '=') eq++;
    if (eq >= b) continue;
    k = eq;
    v = eq + 1;
    while (k > a && (buf[k - 1] == ' ' || buf[k - 1] == '\t')) k--;
    while (v < b && (buf[v] == ' ' || buf[v] == '\t')) v++;
    if (lcfg_ci(buf + a, k - a, "Enabled")) {
      LC.enabled = lcfg_bool(buf + v, b - v);
    } else if (lcfg_ci(buf + a, k - a, "Executable")) {
      if (v < b) lcfg_copy(LC.exe, LCFG_EXE_MAX, buf + v, b - v);
    } else if (lcfg_ci(buf + a, k - a, "Mode")) {
      if (lcfg_ci(buf + v, b - v, "resident") || lcfg_ci(buf + v, b - v, "always"))
        LC.sempre = 1;
      else
        LC.sempre = 0;
    } else if (lcfg_ci(buf + a, k - a, "CacheTimeout")) {
      int cv = lcfg_int(buf + v, b - v);
      if (cv >= 0) LC.cache_sec = cv > 86400 ? 86400 : cv;
    } else if (lcfg_ci(buf + a, k - a, "Hotkey")) {
      lcfg_hotkey(buf + v, b - v);
    }
  }
}

static uint32_t gui_col(uint32_t rgb);   /* definido mais abaixo */

/* 0xRRGGBB -> palavra no formato que fill_rect/gfx_clear esperam */
static uint32_t rgb_to_pixa(uint32_t rgb) {
  return ((rgb & 0xFFu) << 16) | (rgb & 0xFF00u) | ((rgb >> 16) & 0xFFu) |
         (0xFFu << 24);
}

/* A tela mudou de tamanho depois do papel de parede (tela estendida: gfx_w
 * 1920 -> 3840 no gfx_tela_estende, ou de volta no gfx_tela_uma). Sem isto o
 * gfx_desk_clear lia desk_wall com a largura nova e passava do fim do buffer
 * (ruido da metade da tela para baixo). Mesma altura e largura multipla: a
 * mesma imagem em cada tela. Senao reescala. Sem memoria fica a cor. */
static void desk_wall_fit(void) {
  uint32_t* nb;
  uint32_t x, y, ow = desk_wall_w, oh = desk_wall_h;
  if (!desk_wall || (ow == gfx_w && oh == gfx_h)) return;
  nb = (ow && oh && gfx_w && gfx_h) ? (uint32_t*)umalloc_owned(gfx_w * gfx_h * 4u, 0) : 0;
  if (nb) {
    int lado = (oh == gfx_h && gfx_w > ow && gfx_w % ow == 0);
    for (y = 0; y < gfx_h; y++) {
      const uint32_t* src = desk_wall + (size_t)(lado ? y : (uint32_t)((uint64_t)y * oh / gfx_h)) * ow;
      uint32_t* dst = nb + (size_t)y * gfx_w;
      if (lado)
        for (x = 0; x < gfx_w; x++) dst[x] = src[x % ow];
      else
        for (x = 0; x < gfx_w; x++) dst[x] = src[(uint64_t)x * ow / gfx_w];
    }
  }
  ufree(desk_wall);
  desk_wall = nb;
  desk_wall_w = nb ? gfx_w : 0;
  desk_wall_h = nb ? gfx_h : 0;
}

/* Fundo do desktop: papel de parede, cor escolhida ou o teal padrao. */
static void gfx_desk_clear(void) {
  desk_wall_fit();
  if (gfx_bochs && desk_wall) {
    uint32_t y;
    for (y = 0; y < gfx_h; y++) {
      uint32_t* src = desk_wall + y * gfx_w;
      volatile uint32_t* dst = gfx_offscreen
        ? (volatile uint32_t*)(GFX_RAM + y * gfx_w * 4u)
        : (volatile uint32_t*)(gfx_lfb + (y + gfx_draw_y0) * gfx_pitch_bytes);
      uint32_t n = gfx_w;
      __asm__ volatile ("rep movsl" : "+S"(src), "+D"(dst), "+c"(n) : : "memory");
    }
    return;
  }
  if (!gfx_bochs) {
    gfx_clear(0);
    return;
  }
  gfx_clear(desk_rgb ? rgb_to_pixa(desk_rgb)
            : ui_th.desk ? rgb_to_pixa(ui_th.desk) : gui_col(0x008080));
}

static void fill_rect(int x, int y, int w, int h, uint32_t color) {
  int x1, y1, x2, y2, dy;
  if (w <= 0 || h <= 0) return;
  x1 = x;
  y1 = y;
  x2 = x + w;
  y2 = y + h;
  if (x1 < 0) x1 = 0;
  if (y1 < 0) y1 = 0;
  if (x2 > (int)gfx_w) x2 = (int)gfx_w;
  if (y2 > (int)gfx_h) y2 = (int)gfx_h;
  if (x1 >= x2 || y1 >= y2) return;
  if (gfx_bochs) {
    uint32_t w32 = pix32(color);
    uint32_t rw = (uint32_t)(x2 - x1);
    for (dy = y1; dy < y2; dy++) {
      volatile uint32_t* row = gfx_offscreen
        ? (volatile uint32_t*)(GFX_RAM + ((uint32_t)dy * gfx_w + (uint32_t)x1) * 4u)
        : (volatile uint32_t*)(gfx_lfb + ((uint32_t)dy + gfx_draw_y0) * gfx_pitch_bytes + (uint32_t)x1 * 4u);
      fill32(row, w32, rw);
    }
  } else {
    for (dy = y1; dy < y2; dy++)
      for (x1 = x; x1 < x + w; x1++)
        put_pixel(x1, dy, color);
  }
}


/* Retangulo com alfa sobre o que ja esta na tela (alpha <= 0 = opaco). */
static void fill_rect_a(int x, int y, int w, int h, uint32_t rgb, int alpha) {
  int x1, y1, x2, y2, dy;
  uint32_t a, na, sr, sg, sb;
  if (w <= 0 || h <= 0) return;
  if (alpha >= 255) {
    fill_rect(x, y, w, h, rgb);       /* mesma convencao do fill_rect (PIXA) */
    return;
  }
  if (alpha <= 0) return;
  if (!gfx_bochs) return;
  x1 = x;
  y1 = y;
  x2 = x + w;
  y2 = y + h;
  if (x1 < 0) x1 = 0;
  if (y1 < 0) y1 = 0;
  if (x2 > (int)gfx_w) x2 = (int)gfx_w;
  if (y2 > (int)gfx_h) y2 = (int)gfx_h;
  if (x1 >= x2 || y1 >= y2) return;
  a = (uint32_t)alpha;
  na = 255u - a;
  /* rgb vem no formato PIXA (0xFF_BB_GG_RR): B no alto, R no byte baixo */
  sr = rgb & 0xFFu;
  sg = (rgb >> 8) & 0xFFu;
  sb = (rgb >> 16) & 0xFFu;
  for (dy = y1; dy < y2; dy++) {
    volatile uint32_t* row = gfx_offscreen
      ? (volatile uint32_t*)(GFX_RAM + ((uint32_t)dy * gfx_w + (uint32_t)x1) * 4u)
      : (volatile uint32_t*)(gfx_lfb + ((uint32_t)dy + gfx_draw_y0) * gfx_pitch_bytes +
                             (uint32_t)x1 * 4u);
    int dx;
    for (dx = 0; dx < x2 - x1; dx++) {
      uint32_t d = row[dx];
      uint32_t dr = (d >> 16) & 0xFFu, dg = (d >> 8) & 0xFFu, db = d & 0xFFu;
      row[dx] = (((sr * a + dr * na) / 255u) << 16) |
                (((sg * a + dg * na) / 255u) << 8) |
                ((sb * a + db * na) / 255u);
    }
  }
}

/* Retangulo de cantos arredondados (raio r), com alfa opcional. */
static void round_rect(int x, int y, int w, int h, int r, uint32_t rgb, int alpha) {
  int j, d;
  if (w <= 0 || h <= 0) return;
  if (r < 2) {
    fill_rect_a(x, y, w, h, rgb, alpha);
    return;
  }
  if (r * 2 > w) r = w / 2;
  if (r * 2 > h) r = h / 2;
  /* miolo */
  fill_rect_a(x + r, y, w - 2 * r, h, rgb, alpha);
  fill_rect_a(x, y + r, r, h - 2 * r, rgb, alpha);
  fill_rect_a(x + w - r, y + r, r, h - 2 * r, rgb, alpha);
  /* cantos: para cada linha do arco, acha o recuo d da circunferencia */
  for (j = 0; j < r; j++) {
    int dy = r - j;
    d = 0;
    while (d < r && (r - d) * (r - d) + dy * dy > r * r) d++;
    fill_rect_a(x + d, y + j, w - 2 * d, 1, rgb, alpha);
    fill_rect_a(x + d, y + h - 1 - j, w - 2 * d, 1, rgb, alpha);
  }
}

static void fill_round(int x, int y, int w, int h, int r, uint32_t rgb) {
  round_rect(x, y, w, h, r, rgb, 255);
}

/* Contorno de 1px (sem preencher o miolo). */
static void round_frame(int x, int y, int w, int h, int r, uint32_t rgb) {
  (void)r;
  if (w < 2 || h < 2) return;
  fill_rect(x + 1, y, w - 2, 1, rgb);
  fill_rect(x + 1, y + h - 1, w - 2, 1, rgb);
  fill_rect(x, y + 1, 1, h - 2, rgb);
  fill_rect(x + w - 1, y + 1, 1, h - 2, rgb);
}

/* Recuo da linha j (0 = topo) no arco de raio r. */
static int round_inset(int j, int r) {
  int dy = r - j, d = 0;
  while (d < r && (r - d) * (r - d) + dy * dy > r * r) d++;
  return d;
}

/* Retangulo opaco so com os cantos de cima arredondados. */
static void round_top(int x, int y, int w, int h, int r, uint32_t rgb) {
  int j;
  if (w <= 0 || h <= 0) return;
  if (r * 2 > w) r = w / 2;
  if (r > h) r = h;
  for (j = 0; j < r; j++) {
    int d = round_inset(j, r);
    fill_rect(x + d, y + j, w - 2 * d, 1, rgb);
  }
  fill_rect(x, y + r, w, h - r, rgb);
}

/* Mistura c1 -> c2 (0xRRGGBB) na fracao k/n. */
static uint32_t th_lerp(uint32_t c1, uint32_t c2, int k, int n) {
  uint32_t r = 0, sh;
  if (n <= 0) return c1;
  for (sh = 0; sh < 24; sh += 8) {
    int a = (int)((c1 >> sh) & 0xFFu), b = (int)((c2 >> sh) & 0xFFu);
    r |= (uint32_t)(a + (b - a) * k / n) << sh;
  }
  return r;
}

/* round_top com degrade vertical (c1 em cima, c2 embaixo; grad 0 = so c1) e
 * alfa (0 ou 255 = opaco). Cores em 0xRRGGBB: o gui_col e feito aqui. Sem
 * mistura na tela (8bpp), fica opaco. */
static void round_top_g(int x, int y, int w, int h, int r, uint32_t c1, uint32_t c2, int grad,
                        int alpha) {
  int j;
  if (w <= 0 || h <= 0) return;
  if (!gfx_bochs || alpha <= 0) alpha = 255;
  if (!grad && alpha >= 255) {
    round_top(x, y, w, h, r, gui_col(c1));
    return;
  }
  if (r * 2 > w) r = w / 2;
  if (r > h) r = h;
  for (j = 0; j < h; j++) {
    int d = j < r ? round_inset(j, r) : 0;
    uint32_t c = grad ? th_lerp(c1, c2, j, h - 1) : c1;
    fill_rect_a(x + d, y + j, w - 2 * d, 1, gui_col(c), alpha);
  }
}

/* Barra de titulo do tema: cor, degrade (titulo2/tituloin2) e alfa. */
static void title_bar(int x, int y, int w, int h, int active) {
  if (active)
    round_top_g(x, y, w, h, UI_RADIUS, ui_th.title_a, ui_th.title_a2, ui_th.title_g,
                ui_th.title_alpha);
  else
    round_top_g(x, y, w, h, UI_RADIUS, ui_th.title_i, ui_th.title_i2, ui_th.title_ig,
                ui_th.title_alpha);
}

/* Contorno de 1px que acompanha o round_top. */
static void round_top_frame(int x, int y, int w, int h, int r, uint32_t rgb) {
  int j, prev = 0;
  if (w < 2 || h < 2) return;
  if (r * 2 > w) r = w / 2;
  if (r > h) r = h;
  for (j = 0; j < r; j++) {
    int d = round_inset(j, r);
    /* no arco, a borda vai de d ate onde a linha de cima comecava */
    int len = j == 0 ? w - 2 * d : (prev - d > 1 ? prev - d : 1);
    if (j == 0) {
      fill_rect(x + d, y, len, 1, rgb);
    } else {
      fill_rect(x + d, y + j, len, 1, rgb);
      fill_rect(x + w - d - len, y + j, len, 1, rgb);
    }
    prev = d;
  }
  fill_rect(x, y + r, 1, h - r, rgb);
  fill_rect(x + w - 1, y + r, 1, h - r, rgb);
  fill_rect(x, y + h - 1, w, 1, rgb);
}

/* ---------------------------------------------------------------------------
 * Moldura de vidro (bordavidro=N, temas Glasses, 2026-12-04). A janela continua
 * com o mesmo retangulo (clique, tamanho e coordenadas dos programas nao
 * mudam): a moldura fica POR FORA dele. A barra de titulo cresce N px para
 * cada lado e as laterais e a base ganham uma faixa de N px, na cor do fim do
 * degrade do titulo e com a mesma transparencia. Maximizada: sem moldura.
 * ------------------------------------------------------------------------- */
static int glass_b(int maxed) {
  return !maxed && gfx_bochs ? ui_th.glass_b : 0;
}

static void glass_title_frame(int x, int y, int w, int h, int title_h, int active, int maxed) {
  int b = glass_b(maxed), a;
  uint32_t c;
  if (b <= 0) {
    title_bar(x, y, w, title_h, active);
    return;
  }
  title_bar(x - b, y, w + 2 * b, title_h, active);
  c = active ? (ui_th.title_g ? ui_th.title_a2 : ui_th.title_a)
             : (ui_th.title_ig ? ui_th.title_i2 : ui_th.title_i);
  a = ui_th.title_alpha ? ui_th.title_alpha : 255;
  if (h > title_h) {
    fill_rect_a(x - b, y + title_h, b, h - title_h + b, gui_col(c), a);
    fill_rect_a(x + w, y + title_h, b, h - title_h + b, gui_col(c), a);
  }
  fill_rect_a(x, y + h, w, b, gui_col(c), a);
}

/* Contorno: por fora da moldura e, com ela, um fio por dentro, onde o
 * conteudo da janela comeca (como no Vista). */
static void glass_outline(int x, int y, int w, int h, int title_h, int maxed) {
  int b = glass_b(maxed);
  uint32_t bc = gui_col(UI_BORDER);
  if (b <= 0) {
    round_top_frame(x, y, w, h, UI_RADIUS, bc);
    return;
  }
  round_top_frame(x - b, y, w + 2 * b, h + b, UI_RADIUS, bc);
  if (h > title_h + 1) {
    fill_rect_a(x - 1, y + title_h, 1, h - title_h + 1, bc, 160);
    fill_rect_a(x + w, y + title_h, 1, h - title_h + 1, bc, 160);
    fill_rect_a(x, y + h, w, 1, bc, 160);
  }
}

/* ---------------------------------------------------------------------------
 * Sombra das janelas: caixa desfocada, deslocada um pouco para baixo, bem
 * clara (estilo macOS). Ela escurece o que ja esta na tela (multiplica), entao
 * so pode ser desenhada uma vez sobre um fundo recem-pintado.
 * ------------------------------------------------------------------------- */
#define SH_R    18   /* raio do desfoque */
#define SH_DY   5    /* deslocamento para baixo */
#define SH_A    96   /* opacidade no miolo (0..255) */
#define SH_PL   SH_R
#define SH_PR   SH_R
#define SH_PT   (SH_R - SH_DY)
#define SH_PB   (SH_R + SH_DY)

static uint8_t sh_tab[2 * SH_R + 1];
static int sh_ready;

/* Perfil da borda: indice 0 = SH_R para dentro (cheio), 2*SH_R = fora (zero).
 * Smoothstep vezes (1 + s)/2: perto da borda ~metade, cauda longa e macia. */
static void sh_init(void) {
  int k;
  for (k = 0; k <= 2 * SH_R; k++) {
    int s = (2 * SH_R - k) * 1024 / (2 * SH_R);          /* 1024 = 1.0 */
    int v = s * s / 1024 * (3072 - 2 * s) / 1024;        /* smoothstep */
    v = v * (1024 + s) / 2048;
    sh_tab[k] = (uint8_t)(v * 255 / 1024);
  }
  sh_ready = 1;
}

/* Fator (0..255) na coordenada p para a caixa [b0,b1). */
static inline uint32_t sh_f(int p, int b0, int b1) {
  int t = b0 - p;
  if (p - (b1 - 1) > t) t = p - (b1 - 1);
  t += SH_R;
  if (t <= 0) return sh_tab[0];
  if (t >= 2 * SH_R) return 0;
  return sh_tab[t];
}

/* Escurece n pixels de row; a da coluna c = ay * sh_f(c) / 256. */
static void sh_span(volatile uint32_t* row, int c0, int c1, uint32_t ay, int bx0, int bx1) {
  int c;
  for (c = c0; c < c1; c++) {
    uint32_t a = (ay * sh_f(c, bx0, bx1)) >> 8;
    uint32_t k, p;
    if (!a) continue;
    k = 256u - a;
    p = row[c];
    row[c] = ((((p & 0xFF00FFu) * k) >> 8) & 0xFF00FFu) |
             ((((p & 0x00FF00u) * k) >> 8) & 0x00FF00u) | (p & 0xFF000000u);
  }
}

/* Alfa da linha r (ja vezes SH_A) para a janela em y com altura h. */
static inline uint32_t sh_row_a(int r, int y, int h) {
  return SH_A * sh_f(r, y + SH_DY, y + SH_DY + h) / 255u;
}

/* Sombra da janela (x,y,w,h), so dentro do retangulo de corte [cx0,cx1) x
 * [cy0,cy1). O miolo da janela (abaixo dos cantos redondos) fica de fora: ela
 * e pintada por cima. Linhas a partir de ylim (barra de tarefas) ficam sem. */
static void win_shadow(int x, int y, int w, int h, int cx0, int cy0, int cx1, int cy1,
                       int ylim) {
  int r, r0, r1, c0, c1;
  if (!gfx_bochs || w < 2 * UI_RADIUS || h < 2 * UI_RADIUS) return;
  if (!sh_ready) sh_init();
  /* maximizada (ocupa a tela): sombra nenhuma aparece */
  if (x <= 0 && y <= 0 && x + w >= (int)gfx_w) return;
  if (cx0 < 0) cx0 = 0;
  if (cy0 < 0) cy0 = 0;
  if (cx1 > (int)gfx_w) cx1 = (int)gfx_w;
  if (cy1 > (int)gfx_h) cy1 = (int)gfx_h;
  if (cy1 > ylim) cy1 = ylim;
  r0 = y - SH_PT > cy0 ? y - SH_PT : cy0;
  r1 = y + h + SH_PB < cy1 ? y + h + SH_PB : cy1;
  c0 = x - SH_PL > cx0 ? x - SH_PL : cx0;
  c1 = x + w + SH_PR < cx1 ? x + w + SH_PR : cx1;
  if (r0 >= r1 || c0 >= c1) return;
  for (r = r0; r < r1; r++) {
    volatile uint32_t* row = (volatile uint32_t*)gfx_at(0, r);
    uint32_t ay = sh_row_a(r, y, h);
    if (!ay) continue;
    if (r >= y + UI_RADIUS && r < y + h) {
      /* so as laterais: o meio e da janela */
      sh_span(row, c0, x < c1 ? (x > c0 ? x : c0) : c1, ay, x, x + w);
      sh_span(row, x + w > c0 ? (x + w < c1 ? x + w : c1) : c0, c1, ay, x, x + w);
    } else {
      sh_span(row, c0, c1, ay, x, x + w);
    }
  }
}

static int gfx_ram_ok(void) {
  uint32_t bytes = gfx_w * gfx_h * (gfx_bochs ? 4u : 1u);
  volatile uint32_t* p = (volatile uint32_t*)GFX_BACK_PHYS;
  volatile uint32_t* q;
  if (bytes < 8u) return 0;
  q = (volatile uint32_t*)(GFX_BACK_PHYS + bytes - 4u);
  uint32_t a = *p;
  uint32_t b = *q;
  int ok;
  *p = 0xA5A5A5A5u;
  *q = 0x5A5A5A5Au;
  ok = (*p == 0xA5A5A5A5u && *q == 0x5A5A5A5Au);
  *p = a;
  *q = b;
  return ok;
}

static int cursor_saved;             /* com o cursor, mais abaixo */
static volatile int rc_hidden;
static void rc_shown(void);
static int rc_active(void);
static uint64_t rc_take(void);
static void rc_drop(uint64_t f);
static int rc_copy_ok(void);
static void rc_copy_rect(int x0, int y0, int x1, int y1);
static volatile int rit_run;

static void gfx_copy_back_raw(void);
static void gfx_copy_back(void) {
  uint64_t f;
  if (!rit_run) {
    gfx_copy_back_raw();
    return;
  }
  /* A seta da RIT entra na copia, linha a linha (rc_copy_rect): a tela nao
   * fica nem um instante sem ela. Antes a copia (a tela inteira, 9 MB)
   * apagava a seta e so no fim rc_shown a punha de volta; com um programa
   * animando (o Claude: ~10 quadros/s com o mouse parado) o mouse piscava. */
  f = rc_take();
  if (rc_copy_ok()) {
    rc_copy_rect(0, 0, (int)gfx_w, (int)gfx_h);
  } else {
    gfx_copy_back_raw();
    if (rc_active()) rc_shown();
  }
  rc_drop(f);
}

static void gfx_copy_back_raw(void) {
  uint32_t y;
  if (gfx_bochs) {
    for (y = 0; y < gfx_h; y++) {
      uint32_t* src = (uint32_t*)(gfx_back + y * gfx_w * 4u);
      volatile uint32_t* dst = (volatile uint32_t*)(gfx_lfb + (y + gfx_front_y) * gfx_pitch_bytes);
      uint32_t n = gfx_w;
      __asm__ volatile ("rep movsl" : "+S"(src), "+D"(dst), "+c"(n) : : "memory");
    }
  } else {
    uint8_t* src = gfx_back;
    volatile uint8_t* dst = fb13;
    uint32_t n = gfx_w * gfx_h;
    __asm__ volatile ("rep movsb" : "+S"(src), "+D"(dst), "+c"(n) : : "memory");
  }
}

/* A tela em memoria mora na RAM de 1 MB a ~10 MB. Um EXE do Windows sem
 * relocacoes precisa carregar em 0x400000, bem ali (kernel/wine.c). Enquanto
 * um deles roda, a tela em memoria vai para o heap alto (gfx_back_heap) e a
 * faixa baixa fica com o programa; quando ele sai, volta. Sem EXE desses,
 * nada muda e nada e alocado. Chamado com o BKL, pela tarefa do mundo. */
static uint8_t* gfx_back_heap;
static int gfx_low_claimed;
static void gfx_gpu_try(void);

/* Tela estendida (docs/GPU.md, etapa M; telas=estendida no SODOS.CFG): o
 * driver de placa mostra uma imagem 2x mais larga nas duas telas. O quadro
 * em memoria vai para o heap alto (3840x1080 = 16,6 MB nao cabe na faixa de
 * 1 MB) e gfx_w passa a ser a largura das duas. Ao suspender, parar o driver
 * ou sair do WIN, volta a uma tela (o driver volta o fb do GOP). */
static int gfx_wide;
static uint32_t gfx_wide_x2;          /* onde a segunda tela comeca */
static uint32_t gfx_uma_w, gfx_uma_pitch;
static volatile uint8_t* gfx_uma_lfb;

/* Volta as variaveis de uma tela. O quadro largo (gfx_back_heap) fica: quem
 * chama remonta o quadro (gfx_buf_init) ou usa o largo, que tambem serve. */
static void gfx_tela_uma(void) {
  if (!gfx_wide) return;
  gfx_wide = 0;
  gfx_wide_x2 = 0;
  gfx_w = gfx_uma_w;
  gfx_pitch_bytes = gfx_uma_pitch;
  gfx_lfb = gfx_uma_lfb;
  serial_puts("[visual] uma tela de novo\n");
}

/* Monitor de um ponto: x0 e largura da tela onde x cai. */
static void gfx_tela_de(int x, int* x0, int* w) {
  if (gfx_wide && x >= (int)gfx_wide_x2) {
    *x0 = (int)gfx_wide_x2;
    *w = (int)gfx_w - (int)gfx_wide_x2;
  } else {
    *x0 = 0;
    *w = gfx_wide ? (int)gfx_wide_x2 : (int)gfx_w;
  }
}

static uint32_t gfx_back_bytes(void) { return gfx_w * gfx_h * (gfx_bochs ? 4u : 1u); }

int gfx_back_move(int to_heap) {
  uint32_t bytes = gfx_back_bytes(), i;
  if (to_heap) {
    gfx_low_claimed = 1;
    if (gfx_back == (uint8_t*)GFX_BACK_PHYS && bytes) {
      uint8_t* p = (uint8_t*)umalloc_top(bytes);
      if (!p) {
        gfx_low_claimed = 0;
        return -1;
      }
      gpu_suspend();   /* o driver da placa guarda o ponteiro do back buffer */
      for (i = 0; i < bytes; i++) p[i] = gfx_back[i];
      gfx_back = p;
      gfx_back_heap = p;
      if (gpu_suspended()) gfx_gpu_try();
      serial_puts("[visual] tela em memoria movida para o heap (EXE de base fixa)\n");
    }
    return 0;
  }
  gfx_low_claimed = 0;
  if (gfx_back_heap && !gfx_wide) {
    if (gfx_back == gfx_back_heap) {
      gpu_suspend();
      for (i = 0; i < bytes; i++) ((uint8_t*)GFX_BACK_PHYS)[i] = gfx_back_heap[i];
      gfx_back = (uint8_t*)GFX_BACK_PHYS;
      if (gpu_suspended()) gfx_gpu_try();
    }
    ufree(gfx_back_heap);
    gfx_back_heap = 0;
    serial_puts("[visual] tela em memoria de volta a 1 MB\n");
  }
  return 0;
}

/* Desenha o quadro inteiro fora da tela e so depois troca a pagina visivel. */
static void gfx_buf_init_u(void);
static void gfx_buf_init(void) {
  uint64_t f;
  if (!rit_run) {
    gfx_buf_init_u();
    return;
  }
  f = rc_take();               /* a RIT nao desenha no meio da troca */
  cursor_saved = 0;
  rc_hidden = 1;
  gfx_buf_init_u();
  rc_drop(f);
}
static void gfx_buf_init_u(void) {
  gfx_tela_uma();
  gfx_draw_y0 = 0;
  gfx_front_y = 0;
  gfx_offscreen = 0;
  gfx_dbuf = 0;
  gfx_back = 0;
  if (gfx_back_heap) {
    ufree(gfx_back_heap);
    gfx_back_heap = 0;
  }
  if (gfx_bochs && !gfx_gop && !gfx_for_gpu) {
    uint32_t vram = 0;
    uint32_t frame = gfx_w * gfx_h * 4u;
    uint16_t vh = bochs_vbe_read(VBE_DISPI_INDEX_VIRT_HEIGHT);
    int vram_known = bochs_vram_bytes(&vram);
    /* Pagina dupla so com altura virtual exatamente 2*h. Valor maior estica a janela. */
    if (vram_known && vram >= frame * 2u && vh == (uint16_t)(gfx_h * 2u)) {
      gfx_dbuf = 1;
      bochs_vbe_write(VBE_DISPI_INDEX_Y_OFFSET, 0);
      serial_puts("[visual] tela dupla\n");
      return;
    }
  }
  if (gfx_low_claimed) {
    /* troca de modo com a faixa baixa cedida a um EXE do Windows */
    gfx_back_heap = (uint8_t*)umalloc_top(gfx_back_bytes());
    gfx_back = gfx_back_heap;
    return;
  }
  if (gfx_ram_ok()) {
    gfx_back = (uint8_t*)GFX_BACK_PHYS;
    serial_puts("[visual] tela em memoria\n");
  }
}

static void gfx_frame_begin(void) {
  gfx_offscreen = 0;
  if (gfx_dbuf) {
    gfx_draw_y0 = gfx_front_y ? 0u : gfx_h;
    return;
  }
  if (gfx_back) {
    gfx_offscreen = 1;
    gfx_draw_y0 = 0;
  }
}

static void gfx_gpu_frame(void);   /* abaixo, depois do cursor */
static void shot_sync(const struct gpu_rect* r, int n);   /* captura (k_win_shot), abaixo */

static void gfx_frame_end(void) {
  if (gfx_dbuf) {
    uint64_t f = 0;
    if (rit_run) f = rc_take();
    bochs_vbe_write(VBE_DISPI_INDEX_Y_OFFSET, (uint16_t)gfx_draw_y0);
    gfx_front_y = gfx_draw_y0;
    gfx_draw_y0 = gfx_front_y;
    if (rit_run) {
      if (rc_active()) rc_shown();
      rc_drop(f);
    }
    return;
  }
  if (gfx_offscreen) {
    /* driver de placa: o unico teste dele por quadro (docs/GPU.md) */
    if (gpu_drv) {
      gfx_gpu_frame();
      return;
    }
    shot_sync(0, 0);
    gfx_copy_back();
    gfx_offscreen = 0;
  }
}

/* Na troca de modo do WIN: se ha placa com driver (ou gpudrv= no
 * VIDEO.CFG), monta o quadro em RAM e tenta o driver. Se nao der, volta a
 * escolha de sempre. Sem placa conhecida, so gpu_wanted() roda. */
static void gfx_hwcur_on(void);   /* com o cursor, mais abaixo */

/* Com o driver ativo e telas=estendida: pede ao driver a imagem larga e
 * passa a desenhar nela. Qualquer falha deixa uma tela. */
static void gfx_tela_estende(void) {
  struct gpu_telas t;
  struct gpu_mode mm;
  uint8_t* nb;
  uint32_t bytes, y, i;
  if (gfx_wide || !gpu_drv || !gfx_back || !gpu_telas_cfg()) return;
  if (gpu_telas(GPU_TELAS_CONSULTA, &t, 0) != 0 || t.n < 2 || t.h != gfx_h || t.w <= gfx_w) return;
  bytes = t.w * t.h * 4u;
  nb = (uint8_t*)umalloc_top(bytes);
  if (!nb) {
    serial_puts("[visual] sem memoria para a tela estendida\n");
    return;
  }
  /* a tela de agora na esquerda, a direita preta (o WIN redesenha tudo) */
  for (y = 0; y < gfx_h; y++) {
    uint32_t* d = (uint32_t*)(nb + y * t.w * 4u);
    const uint32_t* o = (const uint32_t*)(gfx_back + y * gfx_w * 4u);
    for (i = 0; i < gfx_w; i++) d[i] = o[i];
    for (; i < t.w; i++) d[i] = 0;
  }
  mm.w = t.w;
  mm.h = t.h;
  mm.pitch = t.w * 4u;
  mm.back = nb;
  mm.fb = t.fb;
  mm.fb_pitch = t.fb_pitch;
  mm.pci_id = mm.pci_bus = mm.pci_dev = mm.pci_fun = 0;
  if (gpu_telas(GPU_TELAS_ESTENDE, &t, &mm) != 0) {
    ufree(nb);
    serial_puts("[visual] o driver nao estendeu a tela\n");
    return;
  }
  gfx_uma_w = gfx_w;
  gfx_uma_pitch = gfx_pitch_bytes;
  gfx_uma_lfb = gfx_lfb;
  if (gfx_back_heap) ufree(gfx_back_heap);
  gfx_back_heap = nb;
  gfx_back = nb;
  gfx_w = t.w;
  gfx_pitch_bytes = t.fb_pitch;
  gfx_lfb = t.fb;
  gfx_wide = 1;
  gfx_wide_x2 = t.x2;
  serial_puts("[visual] tela estendida nas duas telas\n");
}

static void gfx_gpu_try(void) {
  struct gpu_mode m;
  int volta = gpu_suspended();
  if (!gfx_bochs || (!volta && !gpu_wanted())) return;
  if (gfx_dbuf || !gfx_back) {
    gfx_for_gpu = 1;
    gfx_buf_init();
    gfx_for_gpu = 0;
  }
  if (gfx_back) {
    m.w = gfx_w;
    m.h = gfx_h;
    m.pitch = gfx_w * 4u;
    m.back = gfx_back;
    m.fb = gfx_lfb;
    m.fb_pitch = gfx_pitch_bytes;
    m.pci_id = m.pci_bus = m.pci_dev = m.pci_fun = 0;
    if (volta ? gpu_resume(&m) == 0 : gpu_start(&m) == 0) {
      gfx_tela_estende();
      gfx_hwcur_on();
      return;
    }
  } else {
    serial_puts("[gpu] sem quadro em RAM: driver nao entra\n");
    gpu_stop("sem quadro em RAM");
  }
  gfx_buf_init();
}

static const uint8_t* glyph16(unsigned char c) {
  if (vga_bios_font_ok)
    return &vga_bios_font[(uint32_t)c * 32u];
  if (c >= 32 && c <= 126)
    return font8x8_basic[c - 32];
  return font8x8_basic['?' - 32];
}

static int glyph_rows(void) {
  return vga_bios_font_ok ? FONT_H : 8;
}

static void draw_char_scaled(int px, int py, char c, uint32_t fg, uint32_t bg, int scale) {
  const uint8_t* g = glyph16((unsigned char)c);
  int rows = glyph_rows();
  if (scale < 1) scale = 1;
  for (int i = 0; i < rows; i++) {
    uint8_t bits = g[i];
    for (int x = 0; x < FONT_W; x++) {
      uint32_t col = (bits & (uint8_t)(1 << (7 - x))) ? fg : bg;
      if (scale == 1)
        put_pixel(px + x, py + i, col);
      else
        fill_rect(px + x * scale, py + i * scale, scale, scale, col);
    }
  }
}

/* Texto sem pintar o fundo do glifo: para desenhar sobre vidro/papel. */
static void draw_char_t(int px, int py, char c, uint32_t fg, int scale) {
  const uint8_t* g = glyph16((unsigned char)c);
  int rows = glyph_rows();
  int i, x;
  if (scale < 1) scale = 1;
  for (i = 0; i < rows; i++) {
    uint8_t bits = g[i];
    for (x = 0; x < FONT_W; x++)
      if (bits & (uint8_t)(1 << (7 - x)))
        fill_rect(px + x * scale, py + i * scale, scale, scale, fg);
  }
}

static void draw_text_t(int px, int py, const char* s, uint32_t fg, int scale) {
  if (scale < 1) scale = 1;
  while (*s) {
    draw_char_t(px, py, *s++, fg, scale);
    px += FONT_W * scale;
  }
}

