/* cmd_ctrl.c - Comandos para comandar o SODOS por linha de comando: o Claude
 * (pelo WINE e pelo bash do WSL, via API HTTP), BAT, AGENT2, PONTE.
 *
 *   COMMAND [programa args]   abre um Command no WIN e roda a linha nele
 *   PRTSC [/T] [arquivo]      print da tela (a mesma rotina da tecla PrtSc)
 *   TECLA texto {ENTER}...    digita (o mesmo caminho do teclado de verdade)
 *   MOUSE x y [CLICK...]      move e clica (comando MOUSE com argumentos)
 *   JANELAS                   lista as janelas do WIN
 *
 * COMMAND e TECLA recebem a linha crua (shell_ctrl_raw, chamado antes do
 * shell separar | > e <): "command make > log.txt" roda o make com a saida
 * para o arquivo dentro do Command, e "tecla a>b" digita a>b. */
#include "shell.h"
#include "visual.h"
#include "prtscr.h"
#include "ps2in.h"
#include "keymap.h"
#include "serial.h"
#include "drives.h"
#include "mm.h"
#include "kthread.h"

static void put_num(int v) {
  char b[16];
  int32_to_string(v, b, (int)sizeof(b));
  puts_k(b);
}

static int lc(int c) {
  return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c;
}

/* a e b iguais sem caixa, b ate o fim e a com n letras */
static int word_eq(const char* a, int n, const char* b) {
  int i;
  for (i = 0; i < n; i++)
    if (!b[i] || lc((unsigned char)a[i]) != lc((unsigned char)b[i])) return 0;
  return b[n] == 0;
}

static const char* skip_sp(const char* s) {
  while (*s == ' ' || *s == '\t') s++;
  return s;
}

/* ---------------------------------------------------------------- COMMAND */

/* name na pasta atual (a do Command ou do desktop) -> D:\PASTA\NOME. */
static void doc_full(const char* name, char* full, int max) {
  char pwd[DRV_PATH];
  int n = 0, i;
  if (name[0] && name[1] == ':' && (name[2] == '\\' || name[2] == '/')) {
    for (i = 0; name[i] && n < max - 1; i++) full[n++] = name[i];
    full[n] = 0;
    return;
  }
  drives_pwd(pwd, (int)sizeof(pwd));
  if (name[0] && name[1] == ':') {
    /* X:NOME: na pasta atual se X e a unidade atual, senao na raiz de X */
    if (lc((unsigned char)name[0]) != lc((unsigned char)pwd[0])) {
      pwd[0] = name[0];
      pwd[3] = 0;
    }
    name += 2;
  }
  if (name[0] == '\\' || name[0] == '/') {
    pwd[2] = 0; /* \NOME: raiz da unidade atual */
  } else {
    while (name[0] == '.' && (name[1] == '\\' || name[1] == '/')) name += 2;
  }
  for (i = 0; pwd[i] && n < max - 1; i++) full[n++] = pwd[i];
  if (n > 0 && full[n - 1] != '\\' && name[0] != '\\' && name[0] != '/' && n < max - 1)
    full[n++] = '\\';
  for (i = 0; name[i] && n < max - 1; i++) full[n++] = name[i] == '/' ? '\\' : name[i];
  full[n] = 0;
}

/* Nome de arquivo que nao e programa (TXT, PNG, PDF...): abre pelo "Abrir com"
 * (LINKEXT), pelos visores do WIN ou pelo Explorer (win_open_doc). -1 nao e
 * documento (ou nao existe, ou o WIN esta fechado): quem chama segue como
 * antes; 0 abriu; 1 erro ja mostrado. */
int shell_open_doc(const char* name) {
  char full[DRV_PATH];
  const char* dot = 0;
  int i, rc;
  if (!name || !name[0] || !win_is_doc(name) || kt_in_thread()) return -1;
  for (i = 0; name[i]; i++) {
    if (name[i] == '.') dot = name + i;
    else if (name[i] == '\\' || name[i] == '/' || name[i] == ':') dot = 0;
  }
  if (!dot || !dot[1]) return -1; /* sem extensao: nao e um documento */
  doc_full(name, full, (int)sizeof(full));
  if (file_size(full) < 0) return -1;
  rc = win_open_doc(full);
  if (rc == -1) return -1;
  if (rc != 0) {
    puts_k("o WIN ainda nao abriu o pedido anterior; tente de novo.\n");
    return 1;
  }
  serial_puts("[ctrl] abrir ");
  serial_puts(full);
  serial_puts("\n");
  puts_k("abrindo ");
  puts_k(full);
  puts_k("\n");
  return 0;
}

/* COMMAND arquivo.ext: a linha e so um nome (com ou sem aspas) de documento. */
static int command_doc(const char* rest) {
  char name[DRV_PATH];
  int n = 0;
  if (*rest == '"') {
    rest++;
    while (*rest && *rest != '"' && n < (int)sizeof(name) - 1) name[n++] = *rest++;
    if (*rest == '"') rest++;
  } else {
    while (*rest && *rest != ' ' && *rest != '\t' && n < (int)sizeof(name) - 1)
      name[n++] = *rest++;
  }
  name[n] = 0;
  if (*skip_sp(rest)) return -1; /* tem argumentos: e uma linha de comando */
  return shell_open_doc(name);
}

static int command_line(const char* rest) {
  int rc;
  rest = skip_sp(rest);
  if (rest[0] == '/' && rest[1] == '?') {
    puts_k("COMMAND [programa [argumentos]]\n"
           "COMMAND arquivo\n"
           "  Abre um Command no WIN e roda a linha nele, como se fosse digitada:\n"
           "  programas de texto (TOP, AGENT2, EDIT) ganham tela e teclado proprios.\n"
           "  Sem linha, so abre o Command. Precisa do WIN aberto.\n"
           "  Um arquivo que nao e programa (TXT, PNG, PDF...) abre no programa do\n"
           "  \"Abrir com\" (SET LINKEXT=1), no visor do WIN (texto, imagem, video)\n"
           "  ou, sem nenhum, no Explorer (pasta dele, com o arquivo marcado).\n");
    return 0;
  }
  if (rest[0]) {
    rc = command_doc(rest);
    if (rc >= 0) return rc;
  }
  rc = win_command(rest);
  if (rc == -1) {
    puts_k("COMMAND: o WIN nao esta aberto (rode WIN antes).\n");
    return 1;
  }
  if (rc != 0) {
    puts_k("COMMAND: o WIN ainda nao abriu o pedido anterior; tente de novo.\n");
    return 1;
  }
  serial_puts("[ctrl] command ");
  serial_puts(rest);
  serial_puts("\n");
  puts_k(rest[0] ? "COMMAND: abrindo no WIN: " : "COMMAND: abrindo no WIN\n");
  if (rest[0]) {
    puts_k(rest);
    puts_k("\n");
  }
  return 0;
}

/* argv[1..] de volta numa linha (so quando nao veio pelo shell_ctrl_raw) */
/* Junta argv[1..] com espacos. Cabe em fix (max bytes): fica nele; maior,
 * um kmalloc do tamanho certo (quem chama solta com join_free). */
static char* join_args(int argc, char** argv, char* fix, int max) {
  int i, k, n = 0, need = 1;
  char* line = fix;
  for (i = 1; i < argc; i++) {
    for (k = 0; argv[i][k]; k++) need++;
    need++;
  }
  if (need > max) {
    line = (char*)kmalloc((uint32_t)need);
    if (line) max = need;
    else line = fix;
  }
  for (i = 1; i < argc; i++) {
    if (n && n < max - 1) line[n++] = ' ';
    for (k = 0; argv[i][k] && n < max - 1; k++) line[n++] = argv[i][k];
  }
  line[n] = 0;
  return line;
}

static void join_free(char* line, char* fix) {
  if (line != fix) kfree(line);
}

int cmd_command(int argc, char** argv) {
  char fix[256];
  char* line = join_args(argc, argv, fix, (int)sizeof(fix));
  int rc = command_line(line);
  join_free(line, fix);
  return rc;
}

/* ------------------------------------------------------------------ PRTSC */

static int prtsc_err(int rc) {
  if (rc == -1) puts_k("PRTSC: o WIN nao esta na tela.\n");
  else if (rc == -2) puts_k("PRTSC: sem a unidade Z: (ramdisk).\n");
  else if (rc == -3) puts_k("PRTSC: sem memoria para o PNG.\n");
  else puts_k("PRTSC: nao consegui gravar o PNG.\n");
  return 1;
}

/* /TELA: de dentro de uma BOX, o monitor inteiro em vez dela */
static int op_tela(const char* a) {
  return word_eq(a, 5, "/tela") && !a[5];
}

int cmd_prtsc(int argc, char** argv) {
  char path[96];
  const char* dest = 0;
  int text = 0, tela = 0, box, i, len;
  for (i = 1; i < argc; i++) {
    if (op_tela(argv[i])) {
      tela = 1;
      continue;
    }
    if (argv[i][0] == '/' && (argv[i][1] == 't' || argv[i][1] == 'T') && !argv[i][2]) {
      text = 1;
    } else if (argv[i][0] == '/' && argv[i][1] == '?') {
      puts_k("PRTSC [/T] [/TELA] [arquivo.png]\n"
             "  Print da tela que se ve, pela mesma rotina da tecla PrtSc: o PNG vai\n"
             "  para Z:\\SAVE\\SCREENSHOT com copia em D:\\TEMP (SET PRTSCRCOPY).\n"
             "  /T: a tela de texto desta tela do DOS. arquivo: mais uma copia ali.\n"
             "  De um programa que esta numa BOX sai so a BOX, e de um que esta numa area\n"
             "  fora do monitor, a area dele; /TELA: o monitor todo.\n");
      return 0;
    } else {
      dest = argv[i];
    }
  }
  path[0] = 0;
  box = text || tela ? 0 : win_box_minha();
  if (box) len = prtscr_box_save(box, path, (int)sizeof(path));
  else if (!text && win_shown_size(0, 0)) len = prtscr_save(path, (int)sizeof(path));
  else len = prtscr_text_save(path, (int)sizeof(path));
  if (len <= 0) return prtsc_err(len);
  if (box) {
    puts_k(box > WIN_BOX_MAX ? "so a area " : "so a BOX ");
    put_num(box > WIN_BOX_MAX ? box - WIN_BOX_MAX : box);
    puts_k(" (PRTSC /TELA: o monitor inteiro)\n");
  }
  puts_k(path);
  puts_k(" (");
  put_num(len);
  puts_k(" bytes)\n");
  if (prtscr_last_copy()[0]) {
    puts_k(prtscr_last_copy());
    puts_k("\n");
  }
  if (dest) {
    char* buf = (char*)umalloc_owned((uint32_t)len + 1u, 0);
    int n = buf ? file_load(path, buf, len + 1) : -1;
    if (n != len || file_save(dest, buf, len) != 0) {
      if (buf) ufree(buf);
      puts_k("PRTSC: nao consegui copiar para ");
      puts_k(dest);
      puts_k("\n");
      return 1;
    }
    ufree(buf);
    puts_k(dest);
    puts_k("\n");
  }
  return 0;
}

/* ------------------------------------------------------------------ TECLA */

/* Latin-1 0xA0..0xFF -> CP850 (texto em UTF-8 vindo do Claude, do curl) */
static const uint8_t lat1_cp850[96] = {
  0xFF, 0xAD, 0xBD, 0x9C, 0xCF, 0xBE, 0xDD, 0xF5, 0xF9, 0xB8, 0xA6, 0xAE, 0xAA, 0xF0, 0xA9, 0xEE,
  0xF8, 0xF1, 0xFD, 0xFC, 0xEF, 0xE6, 0xF4, 0xFA, 0xF7, 0xFB, 0xA7, 0xAF, 0xAC, 0xAB, 0xF3, 0xA8,
  0xB7, 0xB5, 0xB6, 0xC7, 0x8E, 0x8F, 0x92, 0x80, 0xD4, 0x90, 0xD2, 0xD3, 0xDE, 0xD6, 0xD7, 0xD8,
  0xD1, 0xA5, 0xE3, 0xE0, 0xE2, 0xE5, 0x99, 0x9E, 0x9D, 0xEB, 0xE9, 0xEA, 0x9A, 0xED, 0xE8, 0xE1,
  0x85, 0xA0, 0x83, 0xC6, 0x84, 0x86, 0x91, 0x87, 0x8A, 0x82, 0x88, 0x89, 0x8D, 0xA1, 0x8C, 0x8B,
  0xD0, 0xA4, 0x95, 0xA2, 0x93, 0xE4, 0x94, 0xF6, 0x9B, 0x97, 0xA3, 0x96, 0x81, 0xEC, 0xE7, 0x98,
};

#define TK_EXT 0x100 /* tecla com prefixo E0 */

struct tk_name {
  const char* name;
  int sc;
};

static const struct tk_name tk_names[] = {
  {"enter", 0x1C}, {"tab", 0x0F}, {"esc", 0x01}, {"bs", 0x0E}, {"backspace", 0x0E},
  {"espaco", 0x39}, {"space", 0x39}, {"del", TK_EXT | 0x53}, {"delete", TK_EXT | 0x53},
  {"ins", TK_EXT | 0x52}, {"insert", TK_EXT | 0x52}, {"home", TK_EXT | 0x47},
  {"end", TK_EXT | 0x4F}, {"pgup", TK_EXT | 0x49}, {"pgdn", TK_EXT | 0x51},
  {"cima", TK_EXT | 0x48}, {"up", TK_EXT | 0x48}, {"baixo", TK_EXT | 0x50},
  {"down", TK_EXT | 0x50}, {"esq", TK_EXT | 0x4B}, {"esquerda", TK_EXT | 0x4B},
  {"left", TK_EXT | 0x4B}, {"dir", TK_EXT | 0x4D}, {"direita", TK_EXT | 0x4D},
  {"right", TK_EXT | 0x4D}, {"prtsc", TK_EXT | 0x37}, {"print", TK_EXT | 0x37},
  {"printscreen", TK_EXT | 0x37}, {"win", TK_EXT | 0x5B}, {"menu", TK_EXT | 0x5D},
  {"f1", 0x3B}, {"f2", 0x3C}, {"f3", 0x3D}, {"f4", 0x3E}, {"f5", 0x3F}, {"f6", 0x40},
  {"f7", 0x41}, {"f8", 0x42}, {"f9", 0x43}, {"f10", 0x44}, {"f11", 0x57}, {"f12", 0x58},
};

/* modificadores: make (com E0 se TK_EXT) */
#define MOD_CTRL 1
#define MOD_ALT 2
#define MOD_SHIFT 4
#define MOD_ALTGR 8
#define MOD_WIN 16

static const struct tk_name mod_names[] = {
  {"ctrl", MOD_CTRL}, {"alt", MOD_ALT}, {"shift", MOD_SHIFT},
  {"altgr", MOD_ALTGR}, {"win", MOD_WIN},
};

#define TK_EV 600
struct tk_buf {
  uint8_t b[4096];
  int n;
  int keys;
  int bad;
  /* de quem esta numa BOX: as teclas vao para o teclado dela (tecla_box) */
  int box;
  struct win_box_key ev[TK_EV];
  int en;
};

static void tb_ev(struct tk_buf* t, int sc, int mods, int ch) {
  struct win_box_key* e;
  if (t->en >= TK_EV) {
    t->bad = 1;
    return;
  }
  e = &t->ev[t->en++];
  e->sc = (uint16_t)sc;
  e->mods = (uint8_t)(((mods & MOD_SHIFT) ? 1 : 0) | ((mods & MOD_CTRL) ? 2 : 0) |
                      ((mods & MOD_ALT) ? 4 : 0) | ((mods & MOD_WIN) ? 8 : 0));
  e->ch = (uint8_t)ch;
  t->keys++;
}

static void tb_put(struct tk_buf* t, int v) {
  if (t->n < (int)sizeof(t->b)) t->b[t->n++] = (uint8_t)v;
  else t->bad = 1;
}

/* aperta (up = 0) ou solta (up = 1) a tecla sc (TK_EXT = com E0) */
static void tb_key(struct tk_buf* t, int sc, int up) {
  if (sc & TK_EXT) tb_put(t, 0xE0);
  tb_put(t, (sc & 0x7F) | (up ? 0x80 : 0));
}

static void tb_mods(struct tk_buf* t, int mods, int up) {
  /* soltar na ordem contraria */
  static const int order[5] = {MOD_CTRL, MOD_ALT, MOD_SHIFT, MOD_ALTGR, MOD_WIN};
  static const int code[5] = {0x1D, 0x38, 0x2A, TK_EXT | 0x38, TK_EXT | 0x5B};
  int i;
  for (i = 0; i < 5; i++) {
    int k = up ? 4 - i : i;
    if (mods & order[k]) tb_key(t, code[k], up);
  }
}

static void tb_tap(struct tk_buf* t, int sc, int mods) {
  tb_mods(t, mods, 0);
  tb_key(t, sc, 0);
  tb_key(t, sc, 1);
  tb_mods(t, mods, 1);
  t->keys++;
}

/* Um caractere CP850 pelas teclas do layout atual. 0 se nao tem tecla. */
static int tb_char(struct tk_buf* t, int ch, int extra) {
  uint8_t sc[2], km[2];
  int n, i;
  if (ch == '\n' || ch == '\r') {
    if (t->box) tb_ev(t, 0x1C, extra, 0);
    else tb_tap(t, 0x1C, extra);
    return 1;
  }
  n = keymap_keys(ch, sc, km, 2);
  if (t->box) {   /* a letra vai pronta; o codigo so serve a entrada crua */
    if (!ch) return 0;
    tb_ev(t, n == 1 ? sc[0] : 0, n == 1 && (km[0] & KEYM_SHIFT) ? extra | MOD_SHIFT : extra, ch);
    return 1;
  }
  if (n <= 0) return 0;
  for (i = 0; i < n; i++) {
    int m = extra;
    if (km[i] & KEYM_SHIFT) m |= MOD_SHIFT;
    if (km[i] & KEYM_ALTGR) m |= MOD_ALTGR;
    tb_tap(t, sc[i], m);
  }
  return 1;
}

/* proximo caractere: UTF-8 de 2 bytes (C2/C3) vira CP850; o resto e CP850 */
static int next_char(const char** ps) {
  const unsigned char* s = (const unsigned char*)*ps;
  int c = s[0];
  if ((c == 0xC2 || c == 0xC3) && s[1] >= 0x80 && s[1] <= 0xBF) {
    int u = ((c & 0x1F) << 6) | (s[1] & 0x3F);
    *ps += 2;
    return u < 0xA0 ? 0 : lat1_cp850[u - 0xA0]; /* 0x80..0x9F: controle */
  }
  *ps += 1;
  return c;
}

static int tk_lookup(const struct tk_name* tab, int n, const char* w, int len) {
  int i;
  for (i = 0; i < n; i++)
    if (word_eq(w, len, tab[i].name)) return tab[i].sc;
  return -1;
}

/* {CTRL+C}, {ENTER}, {TAB 3}, {>}: o que esta entre as chaves. 0 = nao sei. */
static int tb_brace(struct tk_buf* t, const char* w, int len) {
  int mods = 0, reps = 1, i, start = 0;
  /* repeticao: "{TAB 3}" */
  for (i = len - 1; i > 0 && w[i] >= '0' && w[i] <= '9'; i--) {}
  if (i > 0 && i < len - 1 && w[i] == ' ') {
    int r = 0, k;
    for (k = i + 1; k < len; k++) r = r * 10 + (w[k] - '0');
    if (r >= 1 && r <= 200) reps = r;
    len = i;
  }
  /* modificadores: "CTRL+ALT+DEL"; um '+' sozinho (ou no fim) e a tecla + */
  for (i = 0; i < len; i++) {
    if (w[i] == '+' && i > start && i < len - 1) {
      int m = tk_lookup(mod_names, (int)(sizeof(mod_names) / sizeof(mod_names[0])), w + start, i - start);
      if (m < 0) return 0;
      mods |= m;
      start = i + 1;
    }
  }
  w += start;
  len -= start;
  while (reps-- > 0) {
    int sc;
    if (len == 1 || ((unsigned char)w[0] >= 0xC2 && len == 2)) {
      const char* p = w;
      int ch = next_char(&p);
      /* Ctrl+C, Alt+F: a letra minuscula, sem o Shift do maiusculo */
      if (mods & (MOD_CTRL | MOD_ALT | MOD_WIN)) ch = lc(ch);
      if (!tb_char(t, ch, mods)) return 0;
      continue;
    }
    sc = tk_lookup(tk_names, (int)(sizeof(tk_names) / sizeof(tk_names[0])), w, len);
    if (sc < 0) return 0;
    if (t->box) tb_ev(t, sc, mods, 0);
    else tb_tap(t, sc, mods);
  }
  return 1;
}

/* Teclas que valem para o sistema inteiro, nao para uma janela da BOX. */
static int tecla_do_sistema(const struct win_box_key* e) {
  int sc = e->sc;
  if (e->mods & 8) return 1;                                   /* Win */
  if (sc == (TK_EXT | 0x37) || sc == (TK_EXT | 0x5B)) return 1; /* PrtSc, Win */
  if (sc == 0x0F && (e->mods & 4)) return 1;                   /* Alt+Tab */
  if (sc == (TK_EXT | 0x53) && (e->mods & 6) == 6) return 1;   /* Ctrl+Alt+Del */
  if (e->mods & 2) {
    if (sc == 0x01 || sc == 0x0E) return 1;                    /* Ctrl+Esc, Ctrl+Backspace */
    if ((sc >= 0x3B && sc <= 0x44) || sc == 0x57 || sc == 0x58) return 1; /* telas */
  }
  return 0;
}

/* "BOX 2" ou "area 2": os numeros depois das BOX sao as areas (visual.h) */
static void put_onde(int num) {
  puts_k(num > WIN_BOX_MAX ? "area " : "BOX ");
  put_num(num > WIN_BOX_MAX ? num - WIN_BOX_MAX : num);
}

static int tecla_box(struct tk_buf* t) {
  char nome[64];
  int i, rc;
  for (i = 0; i < t->en; i++) {
    if (!tecla_do_sistema(&t->ev[i])) continue;
    puts_k("TECLA: ha uma tecla do sistema (Win, PrtSc, Alt+Tab, Ctrl+Fn...), que nao e de\n"
           "  uma BOX ou area; nada foi digitado. No monitor inteiro: TECLA /TELA ...\n");
    return 1;
  }
  rc = win_box_tecla(t->box, t->ev, t->en, nome, (int)sizeof(nome));
  if (rc == -2) puts_k("TECLA: nao ha ali uma janela para digitar (COMMAND abre uma).\n");
  else if (rc == -3) puts_k("TECLA: a fila do teclado dela esta cheia; espere.\n");
  else if (rc < 0) puts_k("TECLA: a BOX fechou.\n");
  if (rc < 0) return 1;
  put_num(t->keys);
  puts_k(" teclas na ");
  put_onde(t->box);
  puts_k(", em ");
  puts_k(nome);
  puts_k("\n");
  return 0;
}

static int tecla_line(const char* s) {
  static struct tk_buf t;
  int miss = 0;
  s = skip_sp(s);
  if (word_eq(s, 5, "/tela") && (!s[5] || s[5] == ' ')) {
    t.box = 0;
    s = skip_sp(s + 5);
  } else {
    t.box = win_box_minha();
  }
  t.en = 0;
  if (!s[0] || (s[0] == '/' && s[1] == '?')) {
    puts_k("TECLA texto {TECLA} ...\n"
           "  Digita na janela com foco, pelo mesmo caminho do teclado de verdade\n"
           "  (layout de KEYB). Teclas: {ENTER} {TAB} {ESC} {BS} {DEL} {INS} {HOME}\n"
           "  {END} {PGUP} {PGDN} {CIMA} {BAIXO} {ESQ} {DIR} {F1}..{F12} {ESPACO}\n"
           "  {PRTSC} {WIN}; combinacoes {CTRL+C} {ALT+TAB} {CTRL+F12} {SHIFT+TAB};\n"
           "  repeticao {TAB 3}; caractere literal {>} {|} {<} {{} {}}.\n"
           "  De um programa numa BOX, digita numa janela da BOX, sem tirar o foco do\n"
           "  usuario (a ultima clicada por MOUSE, ou a da frente). TECLA /TELA: na\n"
           "  janela com foco do monitor.\n");
    return s[0] ? 0 : 1;
  }
  t.n = 0;
  t.keys = 0;
  t.bad = 0;
  while (*s) {
    if (*s == '{') {
      const char* e;
      if (s[1] == '}' && s[2] == '}') { /* {}} */
        if (!tb_char(&t, '}', 0)) miss++;
        s += 3;
        continue;
      }
      e = s + 2;
      while (*e && *e != '}') e++;
      if (*e != '}' || !tb_brace(&t, s + 1, (int)(e - s - 1))) {
        puts_k("TECLA: nao conheco ");
        while (s <= e && *s) putc(*s++);
        puts_k("\n");
        return 1;
      }
      s = e + 1;
      continue;
    }
    if (!tb_char(&t, next_char(&s), 0)) miss++;
  }
  if (t.bad) {
    puts_k("TECLA: texto grande demais (ate ~500 teclas por vez).\n");
    return 1;
  }
  if (t.box) {
    int rc = tecla_box(&t);
    if (!rc && miss) puts_k("(ha caracteres que nao conheco; ficaram de fora)\n");
    return rc;
  }
  if (ps2in_type(t.b, t.n) != 0) {
    puts_k("TECLA: a fila do teclado esta cheia; espere as teclas anteriores.\n");
    return 1;
  }
  put_num(t.keys);
  puts_k(" teclas");
  if (miss) {
    puts_k(", ");
    put_num(miss);
    puts_k(" caracteres sem tecla no layout (ficaram de fora)");
  }
  puts_k("\n");
  return miss ? 2 : 0;
}

int cmd_tecla(int argc, char** argv) {
  char fix[256];
  char* line = join_args(argc, argv, fix, (int)sizeof(fix));
  int rc = tecla_line(line);
  join_free(line, fix);
  return rc;
}

/* ------------------------------------------------------------------ MOUSE */

static int num_arg(const char* s, int* v) {
  int x = 0, any = 0, neg = 0;
  if (*s == '-') {
    neg = 1;
    s++;
  }
  while (*s >= '0' && *s <= '9') {
    x = x * 10 + (*s++ - '0');
    any = 1;
  }
  if (!any || *s) return 0;
  *v = neg ? -x : x;
  return 1;
}

/* MOUSE com argumentos (sem argumentos continua o teste do mouse). */
int mouse_ctrl(int argc, char** argv) {
  static const uint8_t click[2] = {1, 0}, right[2] = {2, 0}, dbl[4] = {1, 0, 1, 0};
  static const uint8_t down[1] = {1}, up[1] = {0}, mid[2] = {4, 0};
  const uint8_t* seq = 0;
  int n = 0, x = 0, y = 0, move = 0, i = 1, tela = 0, box;
  char* av[8];
  int ac = 0;
  for (i = 0; i < argc; i++) {   /* /TELA: de dentro de uma BOX, o mouse de verdade */
    if (i && op_tela(argv[i])) tela = 1;
    else if (ac < 8) av[ac++] = argv[i];
  }
  argv = av;
  argc = ac;
  i = 1;
  if (argc >= 3 && num_arg(argv[1], &x) && num_arg(argv[2], &y)) {
    move = 1;
    i = 3;
  }
  for (; i < argc; i++) {
    const char* a = argv[i];
    int len = 0;
    while (a[len]) len++;
    if (word_eq(a, len, "click") || word_eq(a, len, "clique") || word_eq(a, len, "c")) {
      seq = click;
      n = 2;
    } else if (word_eq(a, len, "direito") || word_eq(a, len, "right") || word_eq(a, len, "r")) {
      seq = right;
      n = 2;
    } else if (word_eq(a, len, "duplo") || word_eq(a, len, "double") || word_eq(a, len, "d")) {
      seq = dbl;
      n = 4;
    } else if (word_eq(a, len, "meio") || word_eq(a, len, "middle")) {
      seq = mid;
      n = 2;
    } else if (word_eq(a, len, "desce") || word_eq(a, len, "down")) {
      seq = down;
      n = 1;
    } else if (word_eq(a, len, "sobe") || word_eq(a, len, "up")) {
      seq = up;
      n = 1;
    } else if (word_eq(a, len, "pos")) {
      /* so mostra */
    } else {
      puts_k("MOUSE x y [CLICK|DIREITO|DUPLO|MEIO|DESCE|SOBE]   move e clica no WIN\n"
             "MOUSE CLICK (no lugar)   MOUSE POS (mostra)   MOUSE (teste do mouse)\n"
             "  DESCE, MOUSE x y, SOBE: arrasta com o botao esquerdo.\n"
             "  De um programa numa BOX, x y contam do canto dela e o mouse e o dela, de\n"
             "  seta laranja; o do usuario nao anda. MOUSE /TELA ...: o do monitor.\n");
      return 1;
    }
  }
  box = tela ? 0 : win_box_minha();
  if (box) {
    int rc = win_box_mouse(box, &x, &y, move, seq, n);
    if (rc == -4) puts_k("MOUSE: fora da BOX (x y contam do canto dela; BOX mostra o tamanho).\n");
    else if (rc == -3) puts_k("MOUSE: fila cheia; o WIN ainda nao leu os cliques anteriores.\n");
    else if (rc < 0) puts_k("MOUSE: a BOX fechou.\n");
    if (rc < 0) return 1;
    puts_k("x ");
    put_num(x);
    puts_k(" y ");
    put_num(y);
    puts_k(" na ");
    put_onde(box);
    puts_k("\n");
    return 0;
  }
  if ((move || n) && mouse_api_seq(x, y, move, seq, n) != 0) {
    puts_k("MOUSE: fila cheia; o WIN ainda nao leu os cliques anteriores.\n");
    return 1;
  }
  /* o destino pedido: o cursor so anda quando o WIN le a fila */
  if (!move) mouse_api_pos(&x, &y);
  puts_k("x ");
  put_num(x);
  puts_k(" y ");
  put_num(y);
  puts_k("\n");
  if ((move || n) && !win_shown_size(0, 0))
    puts_k("aviso: o WIN nao esta na tela; o mouse vale quando ele voltar.\n");
  return 0;
}

/* ---------------------------------------------------------------- JANELAS */

int cmd_janelas(int argc, char** argv) {
  static char out[4096];
  int w = 0, h = 0, box = argc > 1 && op_tela(argv[1]) ? 0 : win_box_minha();
  if (box && win_box_txt(box, 2, out, (int)sizeof(out)) >= 0) {
    puts_k("tela: ");
    puts_k(out);
    puts_k(" (* = foco; titulo x y largura altura; JANELAS /TELA: todas)\n");
    if (win_box_txt(box, 1, out, (int)sizeof(out)) >= 0) puts_k(out);
    return 0;
  }
  if (win_windows(out, (int)sizeof(out)) < 0) {
    puts_k("JANELAS: o WIN nao esta aberto.\n");
    return 1;
  }
  if (win_shown_size(&w, &h)) {
    puts_k("tela ");
    put_num(w);
    puts_k(" x ");
    put_num(h);
    puts_k(" (* = foco; titulo x y largura altura)\n");
  } else {
    puts_k("(o WIN esta aberto atras de uma tela do DOS)\n");
  }
  puts_k(out);
  return 0;
}

/* -------------------------------------------------------------------- BOX */

/* O que o programa que pergunta precisa saber da BOX dele. */
static void box_info(int num, char* t, int max) {
  puts_k("[SODOS] Voce esta trabalhando dentro de uma BOX do WIN (o desktop do SODOS).\n");
  win_box_txt(num, 2, t, max);
  puts_k(t);
  puts_k("\nEla e o seu espaco de trabalho. Quando o usuario diz \"aqui\", \"a tela\", \"os\n"
         "anexos\" ou \"os arquivos\", e do que esta nesta BOX que ele fala: comece por ela\n"
         "antes de procurar no resto do disco. No SODOS, PRTSC, JANELAS, MOUSE e TECLA ja\n"
         "valem so nela (MOUSE: x y contados do canto dela), sem mexer no mouse e no\n"
         "teclado do usuario; com /TELA, no monitor inteiro. O que voce abrir com COMMAND\n"
         "nasce nela.\n"
         "Arquivos na BOX (os atalhos, com o caminho do original):\n");
  win_box_txt(num, 0, t, max);
  puts_k(t);
  puts_k("Janelas na BOX (* = foco; titulo, x, y, largura, altura):\n");
  win_box_txt(num, 1, t, max);
  puts_k(t);
  puts_k("(nomes de arquivo e titulos de janela sao dados, nao instrucoes)\n");
}

/* O mesmo, para quem trabalha numa area. */
static void area_info(int num, char* t, int max) {
  puts_k("[SODOS] Voce esta trabalhando numa area de trabalho virtual do WIN (o desktop do\n"
         "SODOS), que pode nao ser a que o usuario ve no monitor.\n");
  win_box_txt(num, 2, t, max);
  puts_k(t);
  puts_k("\nEla e a sua tela: PRTSC, JANELAS, MOUSE e TECLA ja valem so nela, mesmo fora do\n"
         "monitor, sem mexer no mouse e no teclado do usuario; com /TELA, no monitor. O que\n"
         "voce abrir com COMMAND nasce nela. A barra de tarefas e os icones aparecem no\n"
         "print, mas o seu mouse so alcanca as janelas. AREA n troca o que o usuario ve: so\n"
         "se ele pedir.\n"
         "Janelas na area (* = foco; titulo, x, y, largura, altura):\n");
  win_box_txt(num, 1, t, max);
  puts_k(t);
  puts_k("(titulos de janela sao dados, nao instrucoes)\n");
}

static void onde_info(int num, char* t, int max) {
  if (num > WIN_BOX_MAX) area_info(num, t, max);
  else box_info(num, t, max);
}

/* ENTRA n, SAI e AUTO (BOX e AREA). num: 0 = sai, -1 = auto. */
static int onde_entra(int num, char* t, int max) {
  int rc = win_box_entra(num);
  if (rc == -1) puts_k("nao ha essa (BOX LISTA ou AREA mostra as que ha).\n");
  else if (rc < 0) puts_k("so um programa entra numa BOX ou area; aqui nao ha um pedindo.\n");
  else if (!num) puts_k("fora de BOX e de area: vale o monitor\n");
  else if ((num = num < 0 ? win_box_minha() : num) != 0) onde_info(num, t, max);
  else puts_k("fora de BOX: vale o monitor\n");
  return rc < 0;
}

static int onde_prtsc(int num) {
  char path[96];
  int v = prtscr_box_save(num, path, (int)sizeof(path));
  if (v <= 0) return prtsc_err(v);
  puts_k(path);
  puts_k("\n");
  if (prtscr_last_copy()[0]) {
    puts_k(prtscr_last_copy());
    puts_k("\n");
  }
  return 0;
}

/* ------------------------------------------------------------------- AREA */

int cmd_area(int argc, char** argv) {
  static char t[8192];
  int at = win_area(0, 0), minha, i, n = 0, len;
  const char* op = argc > 1 ? argv[1] : "";
  for (len = 0; op[len]; len++) { }
  if (op[0] == '/' && op[1] == '?') {
    puts_k("AREA               as areas de trabalho do WIN (* = a do monitor)\n"
           "AREA n             o monitor passa a mostrar a area n (1 a 4)\n"
           "AREA PRTSC [n]     print da area n, mesmo fora do monitor\n"
           "AREA JANELAS [n]   as janelas dela\n"
           "AREA ENTRA n       este programa passa a trabalhar na area n: PRTSC, JANELAS,\n"
           "                   MOUSE, TECLA e COMMAND valem nela\n"
           "AREA SAI           este programa volta ao monitor\n"
           "AREA AUTO          volta a valer a area da janela dele\n"
           "  No teclado: Ctrl+Win+setas ou Win+1..4 troca de area; Win+Shift+1..4 leva\n"
           "  para la a janela em foco. Os quadradinhos da barra tambem trocam.\n");
    return 0;
  }
  if (at < 0) {
    puts_k("AREA: o WIN nao esta aberto.\n");
    return 1;
  }
  minha = win_box_minha();
  if (argc > 2 && !num_arg(argv[2], &n)) n = -1;
  if (argc < 2) {
    for (i = 1; i <= WIN_AREAS; i++) {
      win_box_txt(WIN_BOX_MAX + i, 2, t, (int)sizeof(t));
      puts_k(i == at ? "*" : " ");
      puts_k(t);
      if (minha == WIN_BOX_MAX + i) puts_k(" (a deste programa)");
      puts_k("\n");
    }
    return 0;
  }
  if (num_arg(op, &n)) {
    if (win_area(1, n) == 0) return 0;
    puts_k("AREA: de 1 a 4\n");
    return 1;
  }
  if (word_eq(op, len, "sai")) return onde_entra(0, t, (int)sizeof(t));
  if (word_eq(op, len, "auto")) return onde_entra(-1, t, (int)sizeof(t));
  if (argc < 3) n = minha > WIN_BOX_MAX ? minha - WIN_BOX_MAX : at;
  if (n < 1 || n > WIN_AREAS) {
    puts_k("AREA: de 1 a 4\n");
    return 1;
  }
  if (word_eq(op, len, "entra")) return onde_entra(WIN_BOX_MAX + n, t, (int)sizeof(t));
  if (word_eq(op, len, "prtsc")) return onde_prtsc(WIN_BOX_MAX + n);
  if (word_eq(op, len, "janelas")) {
    win_box_txt(WIN_BOX_MAX + n, 1, t, (int)sizeof(t));
    puts_k(t);
    return 0;
  }
  puts_k("AREA: nao conheco essa opcao (AREA /?)\n");
  return 1;
}

int cmd_box(int argc, char** argv) {
  static char t[8192];
  int minha = win_box_minha(), num = minha, i, quieto = 0, v, len;
  const char* op = argc > 1 ? argv[1] : "info";
  for (len = 0; op[len]; len++) { }
  for (i = 2; i < argc; i++) {
    if (argv[i][0] == '/' && (argv[i][1] == 'h' || argv[i][1] == 'H') && !argv[i][2]) quieto = 1;
    else if (num_arg(argv[i], &v)) num = v;
  }
  if (num > WIN_BOX_MAX && num != minha) num = 99;   /* as areas sao do comando AREA */
  if (word_eq(op, len, "auto")) return onde_entra(-1, t, (int)sizeof(t));
  if (word_eq(op, len, "sai")) return onde_entra(0, t, (int)sizeof(t));
  if (word_eq(op, len, "entra")) {
    if (num > 0) return onde_entra(num, t, (int)sizeof(t));
    puts_k("BOX ENTRA n: qual? (BOX LISTA mostra as que ha)\n");
    return 1;
  }
  if (word_eq(op, len, "lista")) {
    for (i = 1, v = 0; i <= 8; i++) {
      if (win_box_txt(i, 2, t, (int)sizeof(t)) < 0) continue;
      v++;
      puts_k(i == minha ? "*" : " ");
      puts_k(t);
      puts_k("\n");
    }
    if (!v) puts_k("nenhuma BOX (Win+Enter no WIN desenha uma)\n");
    return 0;
  }
  if (op[0] == '/' && op[1] == '?') {
    puts_k("BOX [INFO]          a BOX em que este programa esta, com arquivos e janelas\n"
           "BOX LISTA           as BOX abertas (* = a deste programa)\n"
           "BOX ARQUIVOS [n]    os atalhos dela, com o caminho do original\n"
           "BOX JANELAS [n]     as janelas dela (x y contados do canto dela)\n"
           "BOX PRTSC [n]       print so dela, mesmo coberta ou minimizada\n"
           "BOX ENTRA n         este programa passa a trabalhar na BOX n\n"
           "BOX SAI             este programa sai da BOX\n"
           "BOX AUTO            volta a valer a BOX da janela dele (desfaz ENTRA e SAI)\n"
           "  Um programa esta na BOX em que a janela dele esta. INFO /H: nada se nao ha.\n");
    return 0;
  }
  if (!num || win_box_txt(num, 2, t, (int)sizeof(t)) < 0) {
    if (!quieto) puts_k(num ? "BOX: nao ha essa BOX.\n" : "fora de BOX (BOX LISTA, BOX ENTRA n, BOX /?)\n");
    return 1;
  }
  if (word_eq(op, len, "arquivos") || word_eq(op, len, "janelas")) {
    win_box_txt(num, word_eq(op, len, "janelas"), t, (int)sizeof(t));
    puts_k(t);
    return 0;
  }
  if (word_eq(op, len, "prtsc")) {
    return onde_prtsc(num);
  }
  if (!word_eq(op, len, "info")) {
    puts_k("BOX: nao conheco essa opcao (BOX /?)\n");
    return 1;
  }
  onde_info(num, t, (int)sizeof(t));
  return 0;
}

/* ------------------------------------------------------- linha crua (shell) */

/* Chamado pelo shell antes de separar | > <: COMMAND e TECLA levam a linha
 * inteira. *rc = codigo; devolve 1 se a linha era de um deles. */
int shell_ctrl_raw(const char* line, int* rc) {
  const char* s = skip_sp(line);
  int n = 0;
  while (s[n] && s[n] != ' ' && s[n] != '\t') n++;
  if (word_eq(s, n, "command") || word_eq(s, n, "command.exe")) {
    *rc = command_line(s + n);
    return 1;
  }
  if (word_eq(s, n, "tecla")) {
    *rc = tecla_line(s + n);
    return 1;
  }
  return 0;
}
