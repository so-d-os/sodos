/* visual/icones.c - executar EXE/SOX, icones e arquivos do desktop.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
static void wm_exec_sox(struct wm_win* wins, int* focus, int big, const char* path,
                        struct wm_win* owner, int argc, char** argv) {
  int i;
  if (host_on && task_cur < 0) {
    task_spawn(wins, focus, big, path, owner, argc, argv, 0);
    return;
  }
  if (mod_depth > 0) {
    serial_puts("[visual] programa ocupado, sem outro por cima\n");
    return;
  }
  int rc;
  if (syslog_production()) {   /* sem janela: saida e codigo no Ctrl+F12 */
    kexp_set_console_hook(syslog_putc);
    gui_session(1);
    rc = mod_exec(path, argc, argv);
    if (!host_on) gui_session(0);
    kexp_set_console_hook(0);
    (void)rc;
    return;
  }
  i = wm_new_run_window(wins, big, path, owner);
  if (i < 0) return;
  kexp_set_console_hook(run_add);
  gui_session(1);
  rc = mod_exec(path, argc, argv);
  if (!host_on) gui_session(0);
  kexp_set_console_hook(0);
  run_out = 0;
  wm_run_status(&wins[i], rc);
  *focus = i;
}

/* arg != 0: arquivo passado como argv[1] (abrir com, LINKEXT). */
/* 1 enquanto o WIN abre um programa sozinho (o AIPANEL do inicio) */
static int autostart_launch;

static int desk_ext_is(const char* name, const char* ext);
static void wm_exec_arg(struct wm_win* wins, int* focus, int big, const char* path,
                        const char* arg) {
  uint8_t* bak;
  int n;
  /* primeira abertura que nao e automatica: daqui em diante nao e "inicio"
   * (KILLALL). O pid do programa sai depois, no mod_exec da tarefa. */
  if (!autostart_launch && !mod_boot_mark()) {
    serial_puts("[visual] primeira abertura pelo usuario: ");
    serial_puts(path);
    serial_puts("\n");
    mod_mark_boot();
  }
  int i;
  int rc;
  uint32_t magic[2] = {0, 0};
  struct wm_win* owner = app_win;
  if (!path) return;
  if (path_is_command(path)) {
    /* COMMAND.EXE linha (comando COMMAND, k_win_launch): a linha roda no
     * Command novo como se fosse digitada nele, com tela de texto e teclado
     * proprios para o programa (TOP, AGENT2, EDIT...). */
    i = wm_open_command(wins, focus, big);
    if (i >= 0 && arg && arg[0]) cmd_type_line(&wins[i], arg);
    return;
  }
  /* file_load le no maximo max-1 bytes (poe um NUL no fim) */
  /* SOX (x32), SOX2 (LP64), ELF dinamico ou EXE do Windows (MZ/PE, que so
   * roda com SET WINE=1): o carregador de modulos decide. */
  if (file_load(path, (char*)magic, 5) == 4 &&
      (magic[0] == SOX_MAGIC || magic[0] == SOX_MAGIC2 || magic[0] == 0x464C457Fu ||
       ((magic[0] & 0xFFFFu) == 0x5A4Du && wine_is_pe(path)))) {
    char* argv[3];
    argv[0] = (char*)path;
    argv[1] = (char*)arg;
    argv[2] = 0;
    wm_exec_sox(wins, focus, big, path, owner, arg && arg[0] ? 2 : 1, argv);
    app_win = owner;
    if (owner && owner->st && gui_focus < 0) app_status_set("executou");
    return;
  }
  /* Nao e programa do SODOS nem do Windows: decide pelo tipo. Antes tudo caia
   * no binario plano abaixo e um .BAT (texto) aberto pelo /win/launch era
   * executado como codigo: #UD no kernel. */
  if (desk_ext_is(path, "BAT")) {
    char bexe[DRV_PATH];
    char* argv[4];
    if (mod_find_exe("BAT", bexe, (int)sizeof(bexe)) != 0) {
      app_status_set("BAT.EXE nao encontrado");
      return;
    }
    argv[0] = bexe;
    argv[1] = (char*)path;
    argv[2] = (char*)arg;
    argv[3] = 0;
    wm_exec_sox(wins, focus, big, bexe, owner, arg && arg[0] ? 3 : 2, argv);
    app_win = owner;
    if (owner && owner->st && gui_focus < 0) app_status_set("executou");
    return;
  }
  if ((magic[0] & 0xFFFFu) == 0x5A4Du) { /* MZ sem PE: DOS de 16 bits */
    serial_puts("[visual] EXE do DOS (16 bits) nao roda: ");
    serial_puts(path);
    serial_puts("\n");
    app_status_set("EXE do DOS: nao suportado");
    return;
  }
  if (!desk_ext_is(path, "BIN")) {
    /* dado (texto, imagem...): o programa associado, se houver */
    if (linkext_fn && linkext_fn(path) == 0) return;
    serial_puts("[visual] nao e programa: ");
    serial_puts(path);
    serial_puts("\n");
    app_status_set("nao e programa");
    return;
  }
  /* .BIN: binario plano antigo, carregado no PROG_SLOT */
  if (mod_depth > 0) {
    serial_puts("[visual] programa ocupado, sem outro por cima\n");
    return;
  }
  bak = (uint8_t*)kmalloc(PROG_SLOT_N);
  if (!bak) {
    app_status_set("sem memoria");
    return;
  }
  wm_slot_copy(bak, PROG_SLOT);
  n = file_load(path, (char*)PROG_SLOT, (int)PROG_SLOT_N);
  if (n <= 0) {
    wm_slot_copy(PROG_SLOT, bak);
    kfree(bak);
    app_status_set("nao executou");
    return;
  }
  for (i = n; i < (int)PROG_SLOT_N; i++) PROG_SLOT[i] = 0xC3;
  i = wm_new_run_window(wins, big, path, owner);
  if (i < 0) {
    wm_slot_copy(PROG_SLOT, bak);
    kfree(bak);
    return;
  }
  rc = ((bin_fn)PROG_SLOT)(run_puts);
  wm_slot_copy(PROG_SLOT, bak);
  kfree(bak);
  run_out = 0;
  wm_run_status(&wins[i], rc);
  *focus = i;
  app_win = owner;
  if (owner && owner->st)
    app_status_set("executou");
}

static void wm_exec(struct wm_win* wins, int* focus, int big, const char* path) {
  wm_exec_arg(wins, focus, big, path, 0);
}

/* Atalho gravado em D:\... e o arquivo ficou no pendrive: procura o mesmo
 * caminho em U: e depois so o nome na raiz de U:. 1 achou (caminho em out). */
static int desk_find(const char* path, char* out, int max) {
  char alt[300]; /* caminho com nome longo */
  const char* leaf;
  char L;
  int i, j;
  if (!path || !path[0] || max < 4) return 0;
  if (path[1] != ':') {
    if (file_size(path) < 0) return 0;
    wm_copy_str(out, max, path);
    return 1;
  }
  L = path[0];
  if (L >= 'a' && L <= 'z') L = (char)(L - 32);
  if (drives_is_mounted(L) && file_size(path) >= 0) {
    wm_copy_str(out, max, path);
    return 1;
  }
  if (!drives_is_mounted('U') && drives_mount_usb() != 0 && L == 'U') return 0;
  if (L != 'U') {
    wm_copy_str(alt, (int)sizeof(alt), path);
    alt[0] = 'U';
    if (file_size(alt) >= 0) {
      wm_copy_str(out, max, alt);
      return 1;
    }
  }
  leaf = path + 2;
  for (i = 2; path[i]; i++)
    if (path[i] == '\\' || path[i] == '/') leaf = path + i + 1;
  if (!leaf[0]) return 0;
  /* Pasta do sistema (PATHSODOS, padrao U:\SODOS): pendrive com tudo em
   * U:\SODOS e arquivos pessoais na raiz. */
  env_sodos_path(leaf, alt, (int)sizeof(alt));
  if (file_size(alt) >= 0) {
    wm_copy_str(out, max, alt);
    return 1;
  }
  if (L == 'U' || leaf == path + 3) return 0;
  j = 0;
  alt[j++] = 'U';
  alt[j++] = ':';
  alt[j++] = '\\';
  for (i = 0; leaf[i] && j < (int)sizeof(alt) - 1; i++) alt[j++] = leaf[i];
  alt[j] = '\0';
  if (file_size(alt) < 0) return 0;
  wm_copy_str(out, max, alt);
  return 1;
}

/* Icones de D:\user\default\desktop (ou da mesma pasta em U:). Pasta termina sem barra.
 * Imagem com miniatura ao lado (NOME.THM) aparece como a propria figura. */
#define DESK_MAX 1024
#define DESK_ROOT "D:\\user\\default\\desktop\\"
#define DESK_ROOT_USB "U:\\user\\default\\desktop\\"
/* Nome longo inteiro (FAT LFN, ate 255): antes so 8.3 (nome de mais de 12
 * nem aparecia). O rotulo e encurtado so na hora de desenhar (desk_short). */
#define DESK_NAME 256
#define DESK_LABEL 12 /* letras no rotulo (= label_w do desk_place); o resto vira ".." */
#define DESK_PATH 300
struct desk_item {
  char name[DESK_NAME];
  char path[DESK_PATH];
  int image;
  int dir;
  int lnk;   /* NOME.LNK: atalho, o conteudo e o caminho do programa */
  int tw, th;
  uint8_t* px;      /* NOME.THM inteiro (cabecalho THM1 + RGBA), kmalloc */
  uint32_t* sc;     /* px reduzida ao lado ss (icn_scale), cantos arredondados */
  int ss, sw, sh;
};
static struct desk_item desk_items[DESK_MAX];
static int desk_n;
/* Icone arrastado pelo usuario (2026-11-19): fica onde foi solto, inclusive
 * na segunda tela da tela estendida; os outros seguem a grade, na primeira
 * tela. As posicoes ficam em D:\SODOS\DESKPOS.CFG ("NOME x y" por linha). */
#define DESK_POS_CFG "D:\\SODOS\\DESKPOS.CFG"
#define DESK_POS_MAX 1024
static struct { char name[DESK_NAME]; int16_t x, y; } desk_pos[DESK_POS_MAX];
static int desk_pos_n;
static int desk_press = -1;          /* icone com o botao apertado em cima */
static int desk_press_mx, desk_press_my, desk_press_ox, desk_press_oy;
static int desk_arr;                 /* 1 = passou do limiar: e arrasto */
static int desk_drag_x, desk_drag_y; /* canto do icone durante o arrasto */
static int desk_soltou = -1;         /* soltou sem arrastar: abre este */

static int desk_nome_eq(const char* a, const char* b) {
  int i = 0;
  for (;; i++) {
    char x = a[i], y = b[i];
    if (x >= 'a' && x <= 'z') x = (char)(x - 32);
    if (y >= 'a' && y <= 'z') y = (char)(y - 32);
    if (x != y) return 0;
    if (!x) return 1;
  }
}

/* posicao gravada do item i; 0 = segue a grade */
static int desk_pos_de(int i, int* x, int* y) {
  int k;
  for (k = 0; k < desk_pos_n; k++)
    if (desk_nome_eq(desk_pos[k].name, desk_items[i].name)) {
      *x = desk_pos[k].x;
      *y = desk_pos[k].y;
      return 1;
    }
  return 0;
}

/* Le os dois numeros do fim de b[s..e) (x y); e passa a apontar para o fim
 * do nome. 0 se nao achou os dois. */
static int desk_pos_nums(const char* b, int s, int* e, int v[2]) {
  int c, q = *e;
  for (c = 1; c >= 0; c--) {
    int d = 1, val = 0, any = 0;
    while (q > s && b[q - 1] == ' ') q--;
    while (q > s && b[q - 1] >= '0' && b[q - 1] <= '9') {
      val += (b[q - 1] - '0') * d;
      d *= 10;
      q--;
      any = 1;
    }
    if (!any) return 0;
    if (q > s && b[q - 1] == '-') {
      val = -val;
      q--;
    }
    v[c] = val;
  }
  while (q > s && b[q - 1] == ' ') q--;
  *e = q;
  return 1;
}

static void desk_pos_load(void) {
  static char b[DESK_POS_MAX * (DESK_NAME + 16)];
  int n = file_load(DESK_POS_CFG, b, (int)sizeof(b) - 1), i = 0;
  desk_pos_n = 0;
  if (n <= 0) return;
  b[n] = 0;
  while (i < n && desk_pos_n < DESK_POS_MAX) {
    int s, e, k, v[2] = { 0, 0 };
    while (i < n && (b[i] == '\r' || b[i] == '\n' || b[i] == ' ')) i++;
    s = i;
    while (i < n && b[i] != '\r' && b[i] != '\n') i++;
    e = i;
    if (!desk_pos_nums(b, s, &e, v) || e <= s) continue;
    for (k = 0; s + k < e && k < DESK_NAME - 1; k++) desk_pos[desk_pos_n].name[k] = b[s + k];
    desk_pos[desk_pos_n].name[k] = 0;
    desk_pos[desk_pos_n].x = (int16_t)v[0];
    desk_pos[desk_pos_n].y = (int16_t)v[1];
    desk_pos_n++;
  }
}

static void desk_pos_save(void) {
  static char b[DESK_POS_MAX * (DESK_NAME + 16)];
  int n = 0, k, j;
  for (k = 0; k < desk_pos_n; k++) {
    int c;
    for (j = 0; desk_pos[k].name[j]; j++) b[n++] = desk_pos[k].name[j];
    for (c = 0; c < 2; c++) {
      int v = c ? desk_pos[k].y : desk_pos[k].x, d = 1;
      b[n++] = ' ';
      if (v < 0) {
        b[n++] = '-';
        v = -v;
      }
      while (v / d >= 10) d *= 10;
      for (; d; d /= 10) b[n++] = (char)('0' + (v / d) % 10);
    }
    b[n++] = '\r';
    b[n++] = '\n';
  }
  (void)drives_mkdir("D:\\SODOS");
  if (file_save(DESK_POS_CFG, b, n) != 0) serial_puts("[visual] DESKPOS.CFG nao gravou\n");
}

/* o item de nome name (pode ainda nao existir: arrastar e soltar) passa a
 * ficar em (x, y) */
static void desk_pos_set_nome(const char* name, int x, int y) {
  int k, j;
  for (k = 0; k < desk_pos_n; k++)
    if (desk_nome_eq(desk_pos[k].name, name)) break;
  if (k == desk_pos_n) {
    if (desk_pos_n >= DESK_POS_MAX) return;
    for (j = 0; j < DESK_NAME - 1 && name[j]; j++) desk_pos[k].name[j] = name[j];
    desk_pos[k].name[j] = 0;
    desk_pos_n++;
  }
  desk_pos[k].x = (int16_t)x;
  desk_pos[k].y = (int16_t)y;
  desk_pos_save();
}

/* o item i passa a ficar em (x, y) */
static void desk_pos_set(int i, int x, int y) { desk_pos_set_nome(desk_items[i].name, x, y); }
static volatile int desk_dirty;   /* win_desk_touch: rele no proximo quadro */
/* Renomear no desktop (depois de Nova pasta): indice, texto e nome antigo */
static int desk_ren = -1;
static char desk_ren_buf[DESK_NAME];
static int desk_ren_len;
static int desk_ren_all;   /* nome todo marcado: digitar substitui */
static int desk_ren_seln;  /* letras marcadas (o nome sem a extensao) */
static int desk_ren_caret; /* posicao do cursor no nome */
static char desk_ren_old[DESK_NAME];
/* 1 = o ultimo clique foi num icone do desktop: F2 renomeia o marcado */
static int desk_kbd;
/* Icone marcado pelo ultimo clique: so o rotulo dele tem fundo (os outros sao
 * transparentes). -1 nenhum, 0..desk_n-1 itens da pasta (desk_mark_name
 * guarda o nome para achar de novo quando a pasta e relida), DESK_MARK_FIXED
 * + 0..3 os fixos DOS/ARQ/WEB/CMD. */
#define DESK_MARK_FIXED 0x1000
static int desk_mark = -1;
static char desk_mark_name[DESK_NAME];

/* Solta a miniatura de um item (THM lido e a copia reduzida). */
static void desk_thm_solta(struct desk_item* it) {
  if (it->px) kfree(it->px);
  if (it->sc) ufree(it->sc);
  it->px = 0;
  it->sc = 0;
  it->ss = it->sw = it->sh = 0;
}

static void desk_free(void) {
  int i;
  for (i = 0; i < desk_n; i++) desk_thm_solta(&desk_items[i]);
  desk_n = 0;
}

static int desk_ext_is(const char* name, const char* ext) {
  int n = 0;
  int i;
  while (name[n]) n++;
  if (n < 4 || name[n - 4] != '.') return 0;
  for (i = 0; i < 3; i++) {
    char c = name[n - 3 + i];
    if (c >= 'a' && c <= 'z') c = (char)(c - 32);
    if (c != ext[i]) return 0;
  }
  return 1;
}

static int desk_is_image(const char* name) {
  return desk_ext_is(name, "PNG") || desk_ext_is(name, "JPG") || desk_ext_is(name, "JPE") ||
         desk_ext_is(name, "GIF") || desk_ext_is(name, "ICO") || desk_ext_is(name, "BMP");
}

static int desk_is_video(const char* name) {
  return desk_ext_is(name, "MP4") || desk_ext_is(name, "MOV") || desk_ext_is(name, "M4V") ||
         desk_ext_is(name, "AVI") || desk_ext_is(name, "MPG") || desk_ext_is(name, "MPE") ||
         desk_ext_is(name, "MJG") || desk_ext_is(name, "MJP") || desk_ext_is(name, "3GP") ||
         desk_ext_is(name, "MKV") || desk_ext_is(name, "WMV") || desk_ext_is(name, "FLV") ||
         desk_ext_is(name, "OGV");
}

/* Miniatura NOME.THM ao lado da imagem: "THM1", largura e altura (16 bits) e
 * RGBA, ate DESK_THM_MAX de lado (o MKTHUMB.EXE grava ate 128; as antigas
 * tinham 48). 0 = carregou; 1 = nao ha .THM (ou e da versao de 48 px):
 * vale pedir ao MKTHUMB; -1 = nao serve. */
#define DESK_THM_MAX 128
static int desk_load_thm(struct desk_item* it) {
  char thm[DESK_PATH];
  int i, n = 0, dot = -1, sz, w, h;
  uint8_t* b;
  it->sc = 0;
  it->ss = it->sw = it->sh = 0;
  while (it->path[n]) n++;
  for (i = 0; i < n; i++)
    if (it->path[i] == '.') dot = i;
  if (dot <= 0 || n - dot != 4 || dot + 5 > (int)sizeof(thm)) return -1;
  for (i = 0; i < dot; i++) thm[i] = it->path[i];
  thm[dot] = '.';
  thm[dot + 1] = 'T';
  thm[dot + 2] = 'H';
  thm[dot + 3] = 'M';
  thm[dot + 4] = 0;
  sz = file_size(thm);
  if (sz < 0) return 1;
  if (sz < 8 || sz > 8 + DESK_THM_MAX * DESK_THM_MAX * 4) return -1;
  b = (uint8_t*)kmalloc((uint32_t)sz + 1);
  if (!b) return -1;
  if (file_load(thm, (char*)b, sz + 1) < 8 ||
      b[0] != 'T' || b[1] != 'H' || b[2] != 'M' || b[3] != '1') {
    kfree(b);
    return -1;
  }
  w = b[4] | (b[5] << 8);
  h = b[6] | (b[7] << 8);
  if (w < 1 || h < 1 || w > DESK_THM_MAX || h > DESK_THM_MAX || 8 + w * h * 4 > sz) {
    kfree(b);
    return -1;
  }
  it->tw = w;
  it->th = h;
  it->px = b;
  /* a de 48 px do mkthumb antigo: mostra, mas pede uma nova */
  return (w == 48 || h == 48) && w <= 48 && h <= 48 ? 1 : 0;
}

#define DESK_LIST 65536 /* ~250 nomes longos; os de 8.3 cabem aos milhares */
static char desk_last[DESK_LIST];
static int desk_last_n = -1;

static int desk_read_list(char* list, const char** prefix) {
  int n;
  *prefix = DESK_ROOT;
  n = drives_is_mounted('D') ? file_list_long(DESK_ROOT, list, DESK_LIST) : -1;
  if (n <= 0) {
    /* sem D: (notebook com boot pelo GRUB): a mesma pasta no pendrive */
    *prefix = DESK_ROOT_USB;
    if (!drives_is_mounted('U') && drives_mount_usb() != 0) return -1;
    n = file_list_long(*prefix, list, DESK_LIST);
  }
  return n;
}

static void desk_thm_pede(const char* path);   /* mais abaixo, junto do cmd_spawn */

static void desk_load(void) {
  static char list[DESK_LIST]; /* fora da pilha */
  int n, p;
  const char* prefix;
  int plen = 0;
  desk_free();
  desk_pos_load();
  desk_press = -1;
  desk_arr = 0;
  n = desk_read_list(list, &prefix);
  desk_last_n = n;
  for (p = 0; p < n && p < DESK_LIST; p++) desk_last[p] = list[p];
  if (n <= 0) return;
  while (prefix[plen]) plen++;
  p = 0;
  while (p < n && desk_n < DESK_MAX) {
    struct desk_item* it;
    int s = p, e, k, i, dir = 0;
    while (p < n && list[p] != '\n' && list[p] != '\r') p++;
    e = p;
    while (p < n && (list[p] == '\n' || list[p] == '\r')) p++;
    while (s < e && list[s] == ' ') s++;
    if (e > s && list[e - 1] == '\\') {
      dir = 1;
      e--;
    }
    while (e > s && list[e - 1] == ' ') e--;
    if (e <= s) continue;
    k = e - s;
    if (k >= DESK_NAME) continue;
    it = &desk_items[desk_n];
    /* nome como esta no disco (com minusculas): o 8.3 ja vem em maiusculas */
    for (i = 0; i < k; i++) it->name[i] = list[s + i];
    it->name[k] = 0;
    if (!dir && desk_ext_is(it->name, "THM")) continue;
    if (plen + k >= (int)sizeof(it->path)) continue;
    for (i = 0; i < plen; i++) it->path[i] = prefix[i];
    for (i = 0; i < k; i++) it->path[plen + i] = it->name[i];
    it->path[plen + k] = 0;
    it->dir = dir;
    it->image = 0;
    it->lnk = !dir && desk_ext_is(it->name, "LNK");
    if (!dir && desk_is_image(it->name)) it->image = 1;
    else if (!dir && desk_is_video(it->name)) it->image = 2;
    it->tw = it->th = 0;
    it->px = 0;
    it->sc = 0;
    if (it->image == 1 && desk_load_thm(it) == 1) desk_thm_pede(it->path);
    desk_n++;
  }
  desk_thm_pede(0);   /* manda os pedidos juntos ao MKTHUMB.EXE */
  if (desk_ren >= 0) {
    /* a lista mudou durante a edicao: acha o item pelo nome antigo */
    int i, j;
    desk_ren = -1;
    for (i = 0; i < desk_n; i++) {
      (void)j;
      if (desk_nome_eq(desk_items[i].name, desk_ren_old)) desk_ren = i;
    }
  }
  if (desk_mark >= 0 && desk_mark < DESK_MARK_FIXED) {
    /* o item marcado pode ter mudado de posicao (ou sumido) */
    int i, j;
    desk_mark = -1;
    for (i = 0; i < desk_n && desk_mark_name[0]; i++) {
      (void)j;
      if (desk_nome_eq(desk_items[i].name, desk_mark_name)) desk_mark = i;
    }
  }
}

/* Marca o item i da pasta (ou um fixo, i >= DESK_MARK_FIXED; -1 desmarca). */
static void desk_mark_item(int i) {
  int k = 0;
  desk_mark = i;
  desk_kbd = i >= 0 && i < desk_n;
  if (i >= 0 && i < desk_n)
    for (; desk_items[i].name[k] && k < (int)sizeof(desk_mark_name) - 1; k++)
      desk_mark_name[k] = desk_items[i].name[k];
  desk_mark_name[k] = 0;
}

/* Depois de um comando: rele as miniaturas so se a lista de arquivos mudou.
 * 1 se mudou (o desktop precisa de um quadro inteiro). */
static volatile int desk_thm_novo;   /* um .THM do desktop foi gravado */

static int desk_refresh(void) {
  static char list[DESK_LIST];
  const char* prefix;
  int n = desk_read_list(list, &prefix);
  int i;
  /* .THM regravado (o MKTHUMB trocando a de 48 px): mesma lista, outra imagem */
  if (desk_thm_novo) {
    desk_thm_novo = 0;
    desk_load();
    return 1;
  }
  if (n == desk_last_n) {
    for (i = 0; i < n && i < DESK_LIST && list[i] == desk_last[i]; i++) { }
    if (i >= n || i >= DESK_LIST) return 0;
  }
  desk_load();
  return 1;
}

/* Chamado por k_fsave/k_mkdir/k_fdelete/...: caminho com DESKTOP marca o
 * desktop para reler os icones (o laco do WIN olha desk_dirty). */
void win_desk_touch(const char* path) {
  static const char key[] = "DESKTOP";
  int i, j;
  if (!path) return;
  for (i = 0; path[i]; i++) {
    for (j = 0; key[j]; j++) {
      char c = path[i + j];
      if (c >= 'a' && c <= 'z') c = (char)(c - 32);
      if (c != key[j]) break;
    }
    if (!key[j]) {
      int n = i;
      while (path[n]) n++;
      if (n > 4 && path[n - 4] == '.' && (path[n - 3] | 32) == 't' && (path[n - 2] | 32) == 'h' &&
          (path[n - 1] | 32) == 'm')
        desk_thm_novo = 1;
      desk_dirty = 1;
      return;
    }
  }
}

static int desk_dir_ok(const char* p) {
  char buf[16];
  return file_list(p, buf, (int)sizeof(buf)) >= 0;
}

/* Pasta do desktop (D:, ou U: sem D:), criando USER\DEFAULT\DESKTOP se
 * faltar. out recebe o caminho com barra no fim. 0 = ok. */
static int desk_ensure_root(char* out, int max) {
  static const char* parts[3] = {"USER", "DEFAULT", "DESKTOP"};
  char p[48];
  int i, k, n;
  char L;
  {
    /* a pasta que o desktop ja mostra (D: com itens, ou a do pendrive) */
    static char list[DESK_LIST];
    const char* pre;
    if (desk_read_list(list, &pre) > 0) {
      wm_copy_str(out, max, pre);
      return 0;
    }
  }
  L = drives_is_mounted('D') ? 'D' : 'U';
  if (L == 'U' && !drives_is_mounted('U') && drives_mount_usb() != 0) return -1;
  n = 0;
  p[n++] = L;
  p[n++] = ':';
  p[n++] = '\\';
  for (i = 0; i < 3; i++) {
    for (k = 0; parts[i][k] && n < (int)sizeof(p) - 2; k++) p[n++] = parts[i][k];
    p[n] = 0;
    if (!desk_dir_ok(p)) drives_mkdir(p);
    p[n++] = '\\';
    p[n] = 0;
  }
  if (!desk_dir_ok(p)) return -1;
  wm_copy_str(out, max, p);
  return 0;
}

/* Nome do icone em edicao: Enter grava (rename no disco), Esc cancela.
 * Como no Windows, num arquivo so o nome fica marcado (a extensao nao):
 * digitar troca "arquivo" e o ".txt" continua. desk_ren_seln = letras
 * marcadas a partir do inicio; desk_ren_caret = onde a proxima letra entra. */
static void desk_ren_start(int i) {
  int k, dot = -1;
  if (i < 0 || i >= desk_n) return;
  for (k = 0; desk_items[i].name[k] && k < DESK_NAME - 1; k++) {
    desk_ren_buf[k] = desk_items[i].name[k];
    if (desk_ren_buf[k] == '.') dot = k;
  }
  desk_ren_buf[k] = 0;
  desk_ren_len = k;
  desk_ren_all = 1;
  desk_ren_seln = (!desk_items[i].dir && dot > 0) ? dot : k;
  desk_ren_caret = desk_ren_seln;
  wm_copy_str(desk_ren_old, (int)sizeof(desk_ren_old), desk_items[i].name);
  desk_ren = i;
}

static void desk_ren_commit(void) {
  struct desk_item* it;
  char to[DESK_PATH];
  int plen, nlen, i, same = 1;
  if (desk_ren < 0 || desk_ren >= desk_n) {
    desk_ren = -1;
    return;
  }
  it = &desk_items[desk_ren];
  desk_ren = -1;
  while (desk_ren_len > 0 && (desk_ren_buf[desk_ren_len - 1] == ' ' ||
                              desk_ren_buf[desk_ren_len - 1] == '.'))
    desk_ren_len--;
  desk_ren_buf[desk_ren_len] = 0;
  if (!desk_ren_len) return;
  for (i = 0; it->name[i] || desk_ren_buf[i]; i++)
    if (it->name[i] != desk_ren_buf[i]) same = 0;
  if (same) return;
  /* so maiusculas/minusculas mudaram: o FAT acharia o proprio arquivo */
  if (desk_nome_eq(it->name, desk_ren_buf)) same = 2;
  nlen = 0;
  while (it->name[nlen]) nlen++;
  plen = 0;
  while (it->path[plen]) plen++;
  plen -= nlen;
  if (plen <= 0 || plen + desk_ren_len >= (int)sizeof(to)) return;
  for (i = 0; i < plen; i++) to[i] = it->path[i];
  for (i = 0; i < desk_ren_len; i++) to[plen + i] = desk_ren_buf[i];
  to[plen + desk_ren_len] = 0;
  if (same != 2 && (desk_dir_ok(to) || file_size(to) >= 0)) {
    app_status_set("ja existe com esse nome");
    return;
  }
  if (drives_rename(it->path, to) != 0) {
    app_status_set("nao renomeou");
    return;
  }
  desk_load();
}

/* Tira as letras [a, b) do nome em edicao. */
static void desk_ren_cut(int a, int b) {
  int i;
  if (a < 0) a = 0;
  if (b > desk_ren_len) b = desk_ren_len;
  if (a >= b) return;
  for (i = b; i <= desk_ren_len; i++) desk_ren_buf[a + i - b] = desk_ren_buf[i];
  desk_ren_len -= b - a;
  if (desk_ren_caret > b) desk_ren_caret -= b - a;
  else if (desk_ren_caret > a) desk_ren_caret = a;
}

/* Tecla durante a edicao (ASCII; 0 ignora). Setas/Home/End: desk_ren_nav. */
static void desk_ren_key(int c) {
  if (desk_ren_all && c != '\r' && c != '\n' && c != 27) {
    desk_ren_all = 0;
    if (c == 8 || (c >= 32 && c < 127)) {
      /* digitar substitui o trecho marcado (o nome, sem a extensao) */
      desk_ren_cut(0, desk_ren_seln);
      desk_ren_caret = 0;
      if (c == 8) return;
    }
  }
  if (desk_ren_caret < 0 || desk_ren_caret > desk_ren_len) desk_ren_caret = desk_ren_len;
  if (c == '\r' || c == '\n') desk_ren_commit();
  else if (c == 27) desk_ren = -1;
  else if (c == 8) {
    if (desk_ren_caret > 0) desk_ren_cut(desk_ren_caret - 1, desk_ren_caret);
  } else if (c >= 32 && c < 127 && desk_ren_len < DESK_NAME - 1 && c != '\\' && c != '/' &&
             c != ':' && c != '*' && c != '?' && c != '"' && c != '<' && c != '>' && c != '|') {
    /* nome longo: aceita espaco e minusculas (antes so 8.3 em maiusculas) */
    int i;
    for (i = desk_ren_len; i >= desk_ren_caret; i--) desk_ren_buf[i + 1] = desk_ren_buf[i];
    desk_ren_buf[desk_ren_caret++] = (char)c;
    desk_ren_len++;
  }
}

/* Setas no nome em edicao: 0x4B esquerda, 0x4D direita, 0x47 Home, 0x4F
 * End, 0x53 Del (scancodes da tecla estendida). */
static void desk_ren_nav(int sc) {
  if (desk_ren_all) {
    desk_ren_all = 0;
    if (sc == 0x53) {
      desk_ren_cut(0, desk_ren_seln);
      desk_ren_caret = 0;
      return;
    }
    if (sc == 0x4B) desk_ren_caret = 0;
    else if (sc == 0x4D) desk_ren_caret = desk_ren_seln;
  }
  if (sc == 0x4B && desk_ren_caret > 0) desk_ren_caret--;
  else if (sc == 0x4D && desk_ren_caret < desk_ren_len) desk_ren_caret++;
  else if (sc == 0x47) desk_ren_caret = 0;
  else if (sc == 0x4F) desk_ren_caret = desk_ren_len;
  else if (sc == 0x53) desk_ren_cut(desk_ren_caret, desk_ren_caret + 1);
}

/* Botao direito no desktop > Novo arquivo: arquivo.txt vazio, depois
 * arquivo2.txt, arquivo3.txt... (como o "Novo Documento de Texto" do
 * Windows), ja com o nome em edicao. */
static void desk_new_file(void) {
  char root[48];
  char full[80];
  char name[24];
  int i, n, k;
  if (desk_ensure_root(root, (int)sizeof(root)) != 0) {
    app_status_set("sem pasta do desktop");
    return;
  }
  for (i = 1; i < 1000; i++) {
    n = 0;
    for (k = 0; "arquivo"[k]; k++) name[n++] = "arquivo"[k];
    if (i > 1) {
      if (i >= 100) name[n++] = (char)('0' + i / 100);
      if (i >= 10) name[n++] = (char)('0' + (i / 10) % 10);
      name[n++] = (char)('0' + i % 10);
    }
    name[n++] = '.';
    name[n++] = 't';
    name[n++] = 'x';
    name[n++] = 't';
    name[n] = 0;
    wm_copy_str(full, (int)sizeof(full), root);
    n = 0;
    while (full[n]) n++;
    wm_copy_str(full + n, (int)sizeof(full) - n, name);
    if (desk_dir_ok(full) || file_size(full) >= 0) continue;
    if (file_save(full, "", 0) < 0 || file_size(full) < 0) break;
    desk_load();
    for (k = 0; k < desk_n; k++)
      if (desk_nome_eq(desk_items[k].name, name)) {
        desk_mark_item(k);
        desk_ren_start(k);
        break;
      }
    return;
  }
  app_status_set("nao criou o arquivo");
}

/* Botao direito no desktop > Nova pasta: NOVAPASTA, NOVAP001, ... */
static void desk_new_folder(void) {
  char root[48];
  char full[64];
  int i, n;
  if (desk_ensure_root(root, (int)sizeof(root)) != 0) {
    app_status_set("sem pasta do desktop");
    return;
  }
  for (i = 0; i < 100; i++) {
    char name[12];
    if (i == 0) wm_copy_str(name, (int)sizeof(name), "NOVAPASTA");
    else {
      wm_copy_str(name, (int)sizeof(name), "NOVAP000");
      name[5] = (char)('0' + i / 100);
      name[6] = (char)('0' + (i / 10) % 10);
      name[7] = (char)('0' + i % 10);
    }
    wm_copy_str(full, (int)sizeof(full), root);
    n = 0;
    while (full[n]) n++;
    wm_copy_str(full + n, (int)sizeof(full) - n, name);
    if (desk_dir_ok(full) || file_size(full) >= 0) continue;
    if (drives_mkdir(full) == 0) {
      int k;
      desk_load();
      for (k = 0; k < desk_n; k++) {
        int j;
        for (j = 0; name[j] && desk_items[k].name[j] == name[j]; j++) { }
        if (!name[j] && !desk_items[k].name[j]) {
          desk_ren_start(k);
          break;
        }
      }
      return;
    }
  }
  app_status_set("nao criou a pasta");
}

/* Atalho .LNK: primeira linha do arquivo e o caminho do .EXE. */
static int desk_lnk_target(const char* lnk, char* out, int max) {
  char buf[300]; /* alvo com nome longo */
  int n = file_load(lnk, buf, (int)sizeof(buf));
  int i, j = 0;
  if (n <= 0) return 0;
  if (n >= (int)sizeof(buf)) n = (int)sizeof(buf) - 1;
  buf[n] = 0;
  i = 0;
  while (buf[i] == ' ' || buf[i] == '\t') i++;
  for (; buf[i] && buf[i] != '\r' && buf[i] != '\n' && j < max - 1; i++) out[j++] = buf[i];
  while (j > 0 && (out[j - 1] == ' ' || out[j - 1] == '\t')) j--;
  out[j] = 0;
  return j > 0;
}

static int desk_place(int index, int icon, int ch, int scale, int sw, int sh, int bar_h,
                      int* x, int* y) {
  int label_w = 12 * FONT_W * scale;
  int cell_w = icon + 16;
  int cell_h = icon + 6 + ch;
  int x0, cols, rows, col, row, px, py, i, slot;
  if (index == desk_press && desk_arr) {
    *x = desk_drag_x;
    *y = desk_drag_y;
    return 1;
  }
  /* posicao do usuario: so se o icone cabe na area de agora (sem a tela
   * estendida, um icone da segunda tela volta para a grade) */
  if (desk_pos_de(index, &px, &py) && px >= 0 && py >= 0 && px + icon <= sw &&
      py + icon <= sh - bar_h) {
    *x = px;
    *y = py;
    return 1;
  }
  /* a vaga na grade conta so os icones sem posicao propria */
  slot = 0;
  for (i = 0; i < index && i < desk_n; i++)
    if (!desk_pos_de(i, &px, &py) || px < 0 || py < 0 || px + icon > sw || py + icon > sh - bar_h)
      slot++;
  index = slot;
  /* tela estendida: a grade dos icones fica na primeira tela (2026-11-19) */
  if (gfx_wide && sw > (int)gfx_wide_x2) sw = (int)gfx_wide_x2;
  if (cell_w < label_w) cell_w = label_w;
  x0 = 12 + cell_w;
  cols = (sw - x0 - 4) / cell_w;
  rows = (sh - bar_h - 8) / cell_h;
  if (cols < 1) cols = 1;
  if (rows < 1) rows = 1;
  col = index % cols;
  row = index / cols;
  if (row >= rows) return 0;
  *x = x0 + col * cell_w;
  *y = 12 + row * cell_h;
  return 1;
}

static uint32_t desk_color(int r, int g, int b) {
  static const int pr[16] = {0, 0, 0, 0, 168, 168, 168, 168, 84, 84, 84, 84, 255, 255, 255, 255};
  static const int pg[16] = {0, 0, 168, 168, 0, 0, 84, 168, 84, 84, 255, 255, 84, 84, 255, 255};
  static const int pb[16] = {0, 168, 0, 168, 0, 168, 0, 168, 84, 255, 84, 255, 84, 255, 84, 255};
  int i, best = 0, bd = 1 << 30;
  if (gfx_bochs) return PIXA(r, g, b);
  for (i = 0; i < 16; i++) {
    int dr = r - pr[i], dg = g - pg[i], db = b - pb[i];
    int d = dr * dr + dg * dg + db * db;
    if (d < bd) {
      bd = d;
      best = i;
    }
  }
  return (uint32_t)best;
}

/* Cantos arredondados e lisos na miniatura reduzida (ARGB pre-multiplicada):
 * cada pixel do canto vale a fracao dele (4x4 amostras) dentro do arco. */
static void desk_thm_cantos(uint32_t* px, int w, int h, int rad) {
  int y, x;
  if (rad < 2) return;
  if (rad * 2 > w) rad = w / 2;
  if (rad * 2 > h) rad = h / 2;
  for (y = 0; y < h; y++) {
    int cy = y < rad ? rad : y >= h - rad ? h - rad : -1;
    if (cy < 0) continue;
    for (x = 0; x < w; x++) {
      int cx = x < rad ? rad : x >= w - rad ? w - rad : -1, a, b, in = 0;
      uint32_t p, k;
      if (cx < 0) continue;
      /* centro do arco em (cx, cy); amostras no meio de cada quarto de pixel */
      for (a = 0; a < 4; a++)
        for (b = 0; b < 4; b++) {
          int dx = (x * 4 + b) * 2 + 1 - cx * 8, dy = (y * 4 + a) * 2 + 1 - cy * 8;
          if (dx * dx + dy * dy <= rad * rad * 64) in++;
        }
      if (in == 16) continue;
      p = px[y * w + x];
      k = (uint32_t)in;
      px[y * w + x] = ((((p >> 24) & 0xFFu) * k / 16u) << 24) |
                      ((((p >> 16) & 0xFFu) * k / 16u) << 16) |
                      ((((p >> 8) & 0xFFu) * k / 16u) << 8) | ((p & 0xFFu) * k / 16u);
    }
  }
}

/* Miniatura (.THM) de uma imagem no quadrado (x, y, s) do icone. Com o prato
 * do tema (a bolha), vai dentro dela do tamanho dos outros icones e logos
 * (54%); sem prato, ocupa o quadrado. Reduz com media (icn_scale, a
 * mesma dos icones do tema) e mistura o alfa; a copia reduzida fica no item
 * ate o tamanho mudar. */
static void desk_thm_draw(struct desk_item* it, int x, int y, int s) {
  struct icn_ent e;
  int gs = s, ox = x, oy = y, prato = 0, nova;
  if (!it->px || it->tw < 1 || it->th < 1 || s < 1) return;
  if (ui_th.icons && ui_th.plate[0]) {
    if (ui_th.plate_glass) {
      prato = th_glass_plate(x, y, s);
    } else {
      struct icn_ent* p = icn_get(ui_th.plate);
      if (p) {
        icn_draw(p, x, y, s);
        prato = 1;
      }
    }
  }
  if (prato) {
    int c = s * 29 / 64;   /* centro do circulo do prato */
    gs = s * 54 / 100;   /* o tamanho do glifo e dos logos (th_desk_icon) */
    ox = x + c - gs / 2;
    oy = y + c - gs / 2;
  }
  e.src = it->px;
  e.w = it->tw;
  e.h = it->th;
  e.sc = it->sc;
  e.ss = it->ss;
  e.sw = it->sw;
  e.sh = it->sh;
  e.miss = 0;
  nova = !e.sc || e.ss != gs;
  if (!icn_scale(&e, gs)) {
    it->sc = e.sc;
    return;
  }
  if (nova) desk_thm_cantos(e.sc, e.sw, e.sh, (e.sw < e.sh ? e.sw : e.sh) / 5);
  it->sc = e.sc;
  it->ss = e.ss;
  it->sw = e.sw;
  it->sh = e.sh;
  icn_draw(&e, ox, oy, gs);
}

/* Rotulo de icone do desktop: letras com sombra direto sobre o fundo (cor ou
 * papel de parede aparecem); so o icone marcado ganha a faixa de selecao. */
/* iw = largura do icone: o rotulo fica centralizado embaixo dele. */
static void desk_label(int x, int iw, int y, const char* s, int marked, uint32_t fg,
                       uint32_t shadow, int scale) {
  int n = 0;
  {
    int tw;
    while (s[n]) n++;
    tw = wf_on() ? wfont_width(s) : n * FONT_W * scale;
    n = 0;
    /* prato do tema: o circulo tem o centro em 29/64 do icone */
    if (ui_th.icons && ui_th.plate[0] && (ui_th.plate_glass || icn_get(ui_th.plate)))
      iw = iw * 58 / 64;
    x += (iw - tw) / 2;
    if (x < 2) x = 2;
  }
  /* cores do tema so sobre o fundo do tema; com papel de parede ou cor do
   * usuario fica o rotulo claro com sombra de sempre */
  if (ui_th.modern && !desk_wall && !desk_rgb) {
    fg = gui_col(marked ? 0xFFFFFFu : ui_th.label);
    shadow = gui_col(ui_th.label_sh);
    if (!ui_th.label_sh_on && !marked) {
      if (wf_on()) {
        wf_text(x, y + 1, s, fg, 0);
        return;
      }
      draw_text_t(x, y, s, fg, scale);
      return;
    }
  }
  if (wf_on()) {
    if (marked)
      fill_round(x - 3, y, wfont_width(s) + 6, wfont_height() + 2, ui_th.modern ? 5 : 0,
                 ui_th.modern ? gui_col(UI_ACCENT) : desk_color(32, 96, 200));
    else
      wf_text(x + 1, y + 2, s, shadow, 0);
    wf_text(x, y + 1, s, fg, 0);
    return;
  }
  while (s[n]) n++;
  if (marked)
    fill_rect(x - 1, y - 1, n * FONT_W * scale + 2, glyph_rows() * scale + 2,
              desk_color(32, 96, 200));
  else
    draw_text_t(x + 1, y + 1, s, shadow, scale);
  draw_text_t(x, y, s, fg, scale);
}

/* Icone do tema para um item do desktop: o do proprio programa (FIREFOX.EXE
 * -> FIREFOX.ICN, CHROME.LNK -> CHROME.ICN), senao o do tipo. So programa e
 * atalho: um claude.txt nao ganha o logo do Claude. */
static int desk_theme_icon(const struct desk_item* it, int x, int y, int s) {
  char base[12];
  const char* kind;
  int i;
  for (i = 0; it->name[i] && it->name[i] != '.' && i < 11; i++) base[i] = it->name[i];
  base[i] = 0;
  if (!it->dir && (it->lnk || desk_ext_is(it->name, "EXE") || desk_ext_is(it->name, "BAT") ||
                   desk_ext_is(it->name, "COM")) &&
      th_desk_icon(base, x, y, s))
    return 1;
  if (it->dir) kind = "PASTA";
  else if (it->image == 1) kind = "IMAGEM";
  else if (it->image == 2) kind = "VIDEO";
  else if (it->lnk) kind = "ATALHO";
  else if (desk_ext_is(it->name, "EXE") || desk_ext_is(it->name, "BAT")) kind = "PROGRAMA";
  else kind = "ARQUIVO";
  return th_desk_icon(kind, x, y, s);
}

static void desk_draw(int icon, int ch, int scale, int sw, int sh, int bar_h,
                      uint32_t col_desk, uint32_t col_white, uint32_t col_black) {
  int i;
  (void)col_desk;   /* rotulos sem fundo (desk_label) */
  for (i = 0; i < desk_n; i++) {
    int x, y;
    struct desk_item* it = &desk_items[i];
    if (!desk_place(i, icon, ch, scale, sw, sh, bar_h, &x, &y)) break;
    if (it->px && it->tw > 0) {
      desk_thm_draw(it, x, y, icon);
    } else if (ui_th.icons && desk_theme_icon(it, x, y, icon)) {
      /* icone do tema */
    } else if (it->image == 2) {
      uint32_t bg = desk_color(24, 24, 28);
      uint32_t fg = desk_color(220, 48, 48);
      int s = icon / 5;
      int h1, h2;
      if (s < 2) s = 2;
      h1 = icon - 2 * s;
      h2 = icon - 3 * s;
      if (h1 < 1) h1 = 1;
      if (h2 < 1) h2 = 1;
      fill_rect(x, y, icon, icon, bg);
      fill_rect(x, y, icon, 1, col_black);
      fill_rect(x, y + icon - 1, icon, 1, col_black);
      fill_rect(x, y, 1, icon, col_black);
      fill_rect(x + icon - 1, y, 1, icon, col_black);
      fill_rect(x + s, y + s, s / 2 > 1 ? s / 2 : 1, h1, fg);
      fill_rect(x + s + s / 2, y + s + s / 2, s, h2, fg);
    } else if (it->dir) {
      int tab = icon / 3;
      int top = icon / 5;
      uint32_t yel = desk_color(220, 176, 32);
      if (tab < 4) tab = 4;
      if (top < 3) top = 3;
      fill_rect(x, y + top, tab, top, yel);
      fill_rect(x, y + top * 2, icon, icon - top * 2, yel);
      fill_rect(x, y + top * 2, icon, 1, col_black);
      fill_rect(x, y + icon - 1, icon, 1, col_black);
      fill_rect(x, y + top * 2, 1, icon - top * 2, col_black);
      fill_rect(x + icon - 1, y + top * 2, 1, icon - top * 2, col_black);
    } else {
      fill_rect(x, y, icon, icon, col_white);
      fill_rect(x, y, icon, 1, col_black);
      fill_rect(x, y + icon - 1, icon, 1, col_black);
      fill_rect(x, y, 1, icon, col_black);
      fill_rect(x + icon - 1, y, 1, icon, col_black);
      if (it->lnk) {
        /* seta de atalho no canto de baixo, a esquerda */
        int a = icon / 3;
        int t = a / 6 > 1 ? a / 6 : 1;
        int k;
        uint32_t blue = desk_color(32, 96, 200);
        if (a < 6) a = 6;
        fill_rect(x + 1, y + icon - 1 - a, a, a, col_white);
        fill_rect(x + 1, y + icon - 1 - a, a, 1, col_black);
        fill_rect(x + a, y + icon - 1 - a, 1, a, col_black);
        for (k = 0; k < a - 4; k++)
          fill_rect(x + 3 + k, y + icon - 4 - k - t, t, t, blue);
        fill_rect(x + a - 1 - a / 2, y + icon - a + 1, a / 2, t, blue);
        fill_rect(x + a - 2, y + icon - a + 1, t, a / 2, blue);
      }
    }
    if (i == desk_ren) {
      int bw = 12 * FONT_W * scale + 8;
      int bh = (vga_bios_font_ok ? FONT_H : 8) * scale + 4;
      /* caixa de 12 letras: nome maior rola, mostrando o cursor; marcado
       * (o nome sem a extensao) em azul */
      int cw1 = FONT_W * scale;
      int car = desk_ren_caret < 0 || desk_ren_caret > desk_ren_len ? desk_ren_len : desk_ren_caret;
      int v0 = 0, k2, nvis;
      char seg[16];
      if (car > 12) v0 = car - 12;
      if (desk_ren_all && desk_ren_seln <= 12) v0 = 0;
      nvis = desk_ren_len - v0;
      if (nvis > 12) nvis = 12;
      fill_rect(x - 2, y + icon, bw, bh, col_black);
      fill_rect(x - 1, y + icon + 1, bw - 2, bh - 2, col_white);
      for (k2 = 0; k2 < nvis; k2++) {
        int p = v0 + k2, on = desk_ren_all && p < desk_ren_seln;
        uint32_t sel = desk_color(32, 96, 200);
        seg[0] = desk_ren_buf[p];
        seg[1] = 0;
        if (on) fill_rect(x + 2 + k2 * cw1, y + icon + 2, cw1, bh - 4, sel);
        draw_string_scaled(x + 2 + k2 * cw1, y + icon + 2, seg, on ? col_white : col_black,
                           on ? sel : col_white, scale);
      }
      if (!desk_ren_all || desk_ren_seln >= desk_ren_len)
        fill_rect(x + 2 + (car - v0) * cw1, y + icon + 2, scale > 1 ? 2 : 1, bh - 4, col_black);
    } else {
      /* rotulo: o .LNK sem a extensao; nome longo encurtado com ".." para
       * nao invadir os vizinhos (o nome inteiro continua no item) */
      char lab[24];
      int k = 0, n = 0, last = -1;
      while (it->name[n]) n++;
      if (it->lnk)
        for (k = 0; k < n; k++)
          if (it->name[k] == '.') last = k;
      if (last > 0) n = last;
      if (n > DESK_LABEL) {
        for (k = 0; k < DESK_LABEL - 2; k++) lab[k] = it->name[k];
        lab[k++] = '.';
        lab[k++] = '.';
      } else {
        for (k = 0; k < n; k++) lab[k] = it->name[k];
      }
      lab[k] = 0;
      desk_label(x, icon, y + icon + 2, lab, i == desk_mark, col_white, col_black, scale);
    }
  }
}

/* icone sob (mx, my), sem contar o pulado (o que esta sendo arrastado) */
static int desk_hit_skip(int mx, int my, int icon, int ch, int scale, int sw, int sh, int bar_h,
                         int skip) {
  int i;
  for (i = 0; i < desk_n; i++) {
    int x, y;
    if (!desk_place(i, icon, ch, scale, sw, sh, bar_h, &x, &y)) break;
    if (i != skip && wm_pt(mx, my, x, y, icon, icon + 2 + ch)) return i;
  }
  return -1;
}

static int desk_hit(int mx, int my, int icon, int ch, int scale, int sw, int sh, int bar_h) {
  return desk_hit_skip(mx, my, icon, ch, scale, sw, sh, bar_h, -1);
}

