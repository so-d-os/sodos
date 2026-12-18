/* visual/command.c - o Command: unidade e pastas, cores das linhas, console, edicao, Tab, desenho.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---------- unidade e pastas de cada Command e de cada programa ----------
 * Cada Command e cada programa do WIN tem unidade e pastas proprias
 * (drives.h): o cd de um Command nao muda o dos outros, e o de um programa
 * (k_chdir, SetCurrentDirectory do WINE, o Claude) nao muda o de ninguem.
 * O programa comeca nas de quem o abriu (o Command, o desktop) e as threads
 * dele usam as dele. Em tabelas a parte, nao em struct cmd_con e struct
 * gui_task: assim o TROCA troca o kernel com Commands e programas abertos
 * (os de antes usam as em uso, como antes). Numa variavel so, com guardas
 * nas pontas (docs/TROCA.md). */
#define DV_CMDS 32
static struct {
  uint64_t guarda0[4];
  struct drives_state** task;              /* [TASK_MAX] por indice de gtasks (task_mem) */
  struct cmd_con* cmd[DV_CMDS];            /* Command de cmd_drv[i] (0 = livre) */
  struct drives_state* cmd_drv[DV_CMDS];   /* kmalloc */
  struct drives_state* launch;             /* de quem pediu a abertura (kmalloc) */
  int launch_ok;                           /* launch vale para o proximo Command ou programa */
  uint64_t guarda1[4];
} DV;

/* Pastas do Command c. Na primeira vez (Command aberto antes deste kernel)
 * comecam nas em uso. 0 = sem memoria: o Command usa as em uso. */
static struct drives_state* cmd_drv(struct cmd_con* c) {
  int i, fr = -1;
  if (!c) return 0;
  for (i = 0; i < DV_CMDS; i++) {
    if (DV.cmd[i] == c) return DV.cmd_drv[i];
    if (!DV.cmd[i] && fr < 0) fr = i;
  }
  if (fr < 0) return 0;
  DV.cmd_drv[fr] = (struct drives_state*)kmalloc(sizeof(struct drives_state));
  if (!DV.cmd_drv[fr]) return 0;
  drives_state_save(DV.cmd_drv[fr]);
  DV.cmd[fr] = c;
  return DV.cmd_drv[fr];
}

/* Solta as pastas dos Commands que ja fecharam (nenhuma janela de wins
 * aponta para eles). */
static void cmd_drv_sweep(struct wm_win* wins, int nwins) {
  int i, j;
  if (!wins) return;
  for (i = 0; i < DV_CMDS; i++) {
    if (!DV.cmd[i]) continue;
    for (j = 0; j < nwins; j++)
      if (wins[j].used && wins[j].st == (struct app_state*)DV.cmd[i]) break;
    if (j < nwins || drives_state_cur() == DV.cmd_drv[i]) continue;
    kfree(DV.cmd_drv[i]);
    DV.cmd_drv[i] = 0;
    DV.cmd[i] = 0;
  }
}

/* Pedido de abertura (win_launch, COMMAND pela API ou por um Command): o
 * Command ou programa novo comeca nas pastas de quem pediu. */
static void launch_drv_note(void) {
  if (!DV.launch) DV.launch = (struct drives_state*)kmalloc(sizeof(struct drives_state));
  DV.launch_ok = DV.launch != 0;
  if (DV.launch_ok) drives_state_save(DV.launch);
  launch_box = bv_nasce ? bv_nasce : win_box_minha();
  launch_quieto = launch_box && bv_pedido_quieto();
}

/* Copia para s as pastas de quem pediu a abertura (uma vez), ou as em uso. */
static void launch_drv_take(struct drives_state* s) {
  if (DV.launch_ok) {
    struct drives_state* prev = drives_state_use(DV.launch);
    drives_state_save(s);
    drives_state_use(prev);
    DV.launch_ok = 0;
  } else {
    drives_state_save(s);
  }
}

static struct cmd_con* cons_cap;
static int cons_painting;
static void (*cons_paint)(void);
static void cons_wipe(struct cmd_con* c);
static void cmd_push(struct cmd_con* c, const char* s);
static int in_task(void);
static int tty_emit(struct cmd_con* c, char ch);
static struct cmd_con* cons_dirty; /* Command com saida nova de uma tarefa */
static int cons_late;              /* saida que ainda nao foi para a tela */
static uint64_t cons_last;

#define CONS_GAP 30000000u   /* ciclos entre redesenhos: as linhas saem em rajada */

static uint64_t cons_tsc(void) {
  uint32_t a, d;
  __asm__ volatile ("rdtsc" : "=a"(a), "=d"(d));
  return ((uint64_t)d << 32) | a;
}

/* Mostra o que ficou para tras. O kernel chama antes de esperar uma tecla. */
static void cons_flush(void) {
  if (!cons_late || !cons_paint || cons_painting) return;
  cons_late = 0;
  cons_paint();
  cons_last = cons_tsc();
}

/* Numa tarefa o desktop redesenha quando ela ceder o turno. */
static void cons_refresh(void) {
  if (in_task()) {
    if (cons_dirty && cons_dirty != cons_cap) win_api_dirty = 1;
    cons_dirty = cons_cap;
    return;
  }
  cons_late = 1;
  if (cons_tsc() - cons_last >= CONS_GAP) cons_flush();
}

/* ---------- cores das linhas do Command ----------
 * ESC [ ... m que os programas mandam (git status colorido): o leitor ANSI
 * de cada Command (kernel.c, sgr_feed) e a cor de cada caractere das linhas
 * (CMD_ROWS x CMD_COLS bytes, umalloc_top, so quando aparece a primeira cor;
 * 0 = cor padrao da janela). Fora da struct cmd_con, que esta viva (TROCA),
 * numa variavel com guardas nas pontas. */
#define CA_N 32
static struct {
  uint64_t guarda0[4];
  struct cmd_con* cmd[CA_N];
  struct sgr sgr[CA_N];
  uint8_t* attr[CA_N];
  uint64_t guarda1[4];
} CA;

static struct wm_win* c_wins;   /* as janelas do WIN aberto (mais abaixo) */

/* Fechar um Command da kfree nele sem ca_forget (varios caminhos): a
 * entrada de quem nao tem mais janela volta a ficar livre. */
static void ca_sweep(void) {
  int i, j;
  if (!c_wins) return;
  for (i = 0; i < CA_N; i++) {
    if (!CA.cmd[i]) continue;
    for (j = 0; j < WM_MAX; j++)
      if (c_wins[j].used && c_wins[j].st == (struct app_state*)CA.cmd[i]) break;
    if (j < WM_MAX) continue;
    if (CA.attr[i]) ufree(CA.attr[i]);
    CA.attr[i] = 0;
    CA.cmd[i] = 0;
  }
}

static int ca_slot(struct cmd_con* c, int make) {
  int i, fr = -1;
  for (i = 0; i < CA_N; i++)
    if (CA.cmd[i] == c) return i;
  if (!make) return -1;
  ca_sweep();
  for (i = 0; i < CA_N && fr < 0; i++)
    if (!CA.cmd[i]) fr = i;
  if (fr < 0) return -1;
  {
    unsigned char* z = (unsigned char*)&CA.sgr[fr];
    for (i = 0; i < (int)sizeof(CA.sgr[fr]); i++) z[i] = 0;
  }
  CA.cmd[fr] = c;
  CA.attr[fr] = 0;
  return fr;
}

/* Command novo (o endereco pode ser de um que fechou) ou cls: sem cor */
static void ca_forget(struct cmd_con* c) {
  int s = ca_slot(c, 0);
  if (s < 0) return;
  if (CA.attr[s]) ufree(CA.attr[s]);
  CA.attr[s] = 0;
  CA.cmd[s] = 0;
}

/* cor (atributo do VGA: frente | fundo << 4) de line[row][col]; 0x07 e a
 * cor padrao da janela */
static void ca_set(int s, int row, int col, unsigned a) {
  if (s < 0 || row < 0 || row >= CMD_ROWS || col < 0 || col >= CMD_COLS) return;
  if (a == 0x07) a = 0;
  if (!CA.attr[s]) {
    int i;
    if (!a) return;
    CA.attr[s] = (uint8_t*)umalloc_top((uint32_t)(CMD_ROWS * CMD_COLS));
    if (!CA.attr[s]) return;
    for (i = 0; i < CMD_ROWS * CMD_COLS; i++) CA.attr[s][i] = 0;
  }
  CA.attr[s][row * CMD_COLS + col] = (uint8_t)a;
}

/* cor do caractere que acabou de ir para line[row][col] */
static void ca_put(int s, int row, int col) {
  ca_set(s, row, col, sgr_colored(&CA.sgr[s]) ? sgr_attr(&CA.sgr[s], 0x07) : 0x07);
}

/* cmd_push: as cores sobem junto com as linhas; a linha nova vem sem cor */
static void ca_push(struct cmd_con* c, int scrolled, int row) {
  int s = ca_slot(c, 0), i;
  uint8_t* a;
  if (s < 0 || !(a = CA.attr[s])) return;
  if (scrolled)
    for (i = 0; i < (CMD_ROWS - 1) * CMD_COLS; i++) a[i] = a[i + CMD_COLS];
  if (row >= 0 && row < CMD_ROWS)
    for (i = 0; i < CMD_COLS; i++) a[row * CMD_COLS + i] = 0;
}

static void cons_emit(char ch) {
  struct cmd_con* c = cons_cap;
  int s;
  if (!c) return;
  /* ESC [ ... m: muda a cor e nao vai para a tela */
  s = ca_slot(c, (unsigned char)ch == 27);
  if (s >= 0 && sgr_feed(&CA.sgr[s], (unsigned char)ch)) return;
  if (tty_emit(c, ch)) return;
  if (ch == '\f') {
    int busy = c->busy;
    struct con_tty* tty = c->tty;
    cons_wipe(c);
    c->busy = busy;
    c->tty = tty;
    cons_refresh();
    return;
  }
  if (ch == '\b') {
    /* eco do k_readline: apaga o ultimo caractere da linha */
    if (c->ocol > 0 && c->n > 0) {
      c->ocol--;
      c->line[c->n - 1][c->ocol] = '\0';
      cons_refresh();
    }
    return;
  }
  if (ch == '\r') return;
  if (ch == '\n') {
    if (c->ocol == 0) cmd_push(c, "");
    c->ocol = 0;
    cons_refresh();
    return;
  }
  if ((unsigned char)ch < 32 || (unsigned char)ch == 127) return;
  if (c->ocol == 0) cmd_push(c, "");
  if (c->n < 1) return;
  if (c->ocol >= CMD_COLS - 1) {
    c->ocol = 0;
    cmd_push(c, "");
  }
  c->line[c->n - 1][c->ocol++] = ch;
  c->line[c->n - 1][c->ocol] = '\0';
  if (s >= 0) ca_put(s, c->n - 1, c->ocol - 1);
  /* Numa tarefa so marca: um prompt sem \n aparece quando ela ceder a vez. */
  if (in_task()) cons_refresh();
}

/* k_con_color (kexports.c): a saida vai para a janela de um Command */
int cons_hook_is_cmd(void (*h)(char c)) { return h == cons_emit; }

static void cons_wipe(struct cmd_con* c) {
  unsigned char* p = (unsigned char*)c;
  int i;
  ca_forget(c);
  if (c->inbig) ufree(c->inbig); /* o Command novo zera inbig antes */
  for (i = 0; i < (int)sizeof(*c); i++) p[i] = 0;
}

static void cmd_push(struct cmd_con* c, const char* s) {
  int row, i, scrolled = 0;
  if (c->n >= CMD_ROWS) {
    /* sobe tudo uma linha (rep movsq: com 400 linhas o laco por byte pesa) */
    void* d = c->line[0];
    const void* src = c->line[1];
    uint64_t q = (uint64_t)(CMD_ROWS - 1) * CMD_COLS / 8u;
    __asm__ volatile ("rep movsq" : "+D"(d), "+S"(src), "+c"(q) : : "memory");
    c->n = CMD_ROWS - 1;
    scrolled = 1;
  } else if (c->view) {
    c->view++; /* quem esta lendo la em cima nao ve o texto andar */
  }
  c->sel = 0; /* as linhas mudam: a marcacao nao vale mais */
  row = c->n++;
  ca_push(c, scrolled, row);
  for (i = 0; i < CMD_COLS - 1 && s[i]; i++) c->line[row][i] = s[i];
  c->line[row][i] = '\0';
}

static int cmd_is_exit(const char* s) {
  int i;
  const char* w = "exit";
  for (i = 0; w[i]; i++) {
    char c = s[i];
    if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    if (c != w[i]) return 0;
  }
  return s[i] == '\0';
}

static int desk_refresh(void);
static int cmd_spawn(const char* path, int argc, char** argv);
static int cmd_spawn_screen(int (*cmd)(int, char**), int argc, char** argv);

/* Linha digitada: in[CMD_IN] fixo; passando disso, inbig do tamanho que
 * precisar (ate CMD_IN_BIG), que volta para o fixo quando a linha roda. */
#define CMD_IN_BIG (64 * 1024)
static char* cmd_in(struct cmd_con* c) { return c->inbig ? c->inbig : c->in; }
static int cmd_inmax(struct cmd_con* c) { return c->inbig ? c->inmax : CMD_IN; }

/* Espaco para need caracteres + NUL na linha digitada; 0 se nao deu. */
static int cmd_in_room(struct cmd_con* c, int need) {
  int m = cmd_inmax(c), i;
  char* nb;
  char* old;
  if (need + 1 <= m) return 1;
  if (need + 1 > CMD_IN_BIG) return 0;
  while (m < need + 1) m *= 2;
  if (m > CMD_IN_BIG) m = CMD_IN_BIG;
  nb = (char*)umalloc_top((uint32_t)m);
  if (!nb) return 0;
  old = cmd_in(c);
  for (i = 0; i < c->inlen && i < m - 1; i++) nb[i] = old[i];
  nb[i] = '\0';
  if (c->inbig) ufree(c->inbig);
  c->inbig = nb;
  c->inmax = m;
  return 1;
}

/* Texto de uma linha do Command (cmd_row_text): row[CMD_TXT] na pilha basta,
 * a nao ser com a linha digitada grande; ai um buffer que so cresce. */
static char* cmd_rowbig;
static int cmd_rowbig_n;
static char* cmd_rowbuf(struct cmd_con* c, char* fix, int* max) {
  int need = CMD_PMAX + c->inlen + 1;
  *max = CMD_TXT;
  if (need <= CMD_TXT) return fix;
  if (need > cmd_rowbig_n) {
    char* b = (char*)umalloc_top((uint32_t)need + 256u);
    if (!b) return fix;
    if (cmd_rowbig) ufree(cmd_rowbig);
    cmd_rowbig = b;
    cmd_rowbig_n = need + 256;
  }
  *max = cmd_rowbig_n;
  return cmd_rowbig;
}

/* Troca a linha digitada e sai da navegacao no historico (ESC, Enter). */
static void cmd_set_input(struct cmd_con* c, const char* s) {
  int i, n = 0;
  char* p;
  if (!c) return;
  while (s[n]) n++;
  if (n < CMD_IN) {
    if (c->inbig) ufree(c->inbig);
    c->inbig = 0;
    c->inmax = 0;
  } else if (!cmd_in_room(c, n)) {
    n = cmd_inmax(c) - 1;
  }
  p = cmd_in(c);
  for (i = 0; i < n; i++) p[i] = s[i];
  p[i] = '\0';
  c->inlen = i;
  c->cur = i;
  c->sel = 0;
  c->hist = 0;
}

/* Setas: dir 1 = mais antigo, -1 = mais novo. O historico e o mesmo do prompt
 * do DOS, gravado por shell_exec_line. */
static void cmd_hist(struct wm_win* w, int dir) {
  struct cmd_con* c = (struct cmd_con*)w->st;
  int n;
  if (!c || c->busy) return;
  n = c->hist + dir;
  if (n < 0 || n > history_count) return;
  cmd_set_input(c, n ? history[history_count - n] : "");
  c->hist = n;
}

static void cmd_run_in(struct cmd_con* c, char* buf);

static int cmd_enter(struct wm_win* w) {
  struct cmd_con* c = (struct cmd_con*)w->st;
  char fix[CMD_IN];
  char* buf = fix;
  char* p;
  int i;
  if (!c) return 0;
  p = cmd_in(c);
  if (cmd_is_exit(p)) return 1;
  if (c->inbig) {
    /* linha grande: o proprio inbig vai para a execucao e e solto depois */
    buf = c->inbig;
    buf[c->inlen] = '\0';
    c->inbig = 0;
    c->inmax = 0;
  } else {
    for (i = 0; i < c->inlen && i < CMD_IN - 1; i++) buf[i] = p[i];
    buf[i] = '\0';
  }
  cmd_set_input(c, "");
  cmd_run_in(c, buf);
  if (buf != fix) ufree(buf);
  return 0;
}

/* COMMAND linha: a linha chega pronta e roda como se fosse digitada (pode ser
 * maior que o campo de digitacao). Ate 255 na pilha; maior, umalloc_top. */
static void cmd_type_line(struct wm_win* w, const char* line) {
  struct cmd_con* c = (struct cmd_con*)w->st;
  char fix[256];
  char* buf = fix;
  int i, n = 0;
  if (!c || !line) return;
  while (line[n]) n++;
  if (n >= (int)sizeof(fix)) {
    buf = (char*)umalloc_top((uint32_t)n + 1u);
    if (!buf) {
      buf = fix;
      n = (int)sizeof(fix) - 1;
    }
  }
  for (i = 0; i < n; i++) buf[i] = line[i];
  buf[i] = '\0';
  serial_puts("[visual] Command roda: ");
  serial_puts(buf);
  serial_puts("\n");
  cmd_run_in(c, buf);
  if (buf != fix) ufree(buf);
}

/* As pastas do Command c passam a ser as em uso. Devolve as de antes, para
 * drives_state_use repor. */
static struct drives_state* cmd_drv_enter(struct cmd_con* c) {
  struct drives_state* s = cmd_drv(c);
  return s ? drives_state_use(s) : drives_state_cur();
}

/* Prompt do Command (C:\PASTA> ), com a unidade e a pasta dele. */
static void cmd_prompt(struct cmd_con* c, char* out, int max) {
  struct drives_state* prev = cmd_drv_enter(c);
  drives_prompt(out, max);
  drives_state_use(prev);
}

/* Mostra prompt + linha no Command e roda a linha nele, com a unidade e a
 * pasta dele (um .EXE aberto aqui comeca nelas: task_spawn). */
/* Prompt + s[0..n) no texto do Command; o que passa de uma linha continua na
 * de baixo (antes era cortado). */
static void cmd_push_typed(struct cmd_con* c, const char* s, int n) {
  char fix[CMD_PMAX + 256];
  char* t = fix;
  char part[CMD_COLS];
  int len = 0, i = 0, k, sl = 0, tmax = (int)sizeof(fix);
  while (sl < n && s[sl]) sl++;
  if (CMD_PMAX + sl + 1 > tmax) {
    char* b = (char*)umalloc_top((uint32_t)(CMD_PMAX + sl + 1));
    if (b) {
      t = b;
      tmax = CMD_PMAX + sl + 1;
    }
  }
  cmd_prompt(c, t, CMD_PMAX);
  while (t[len]) len++;
  for (k = 0; k < sl && len < tmax - 1; k++) t[len++] = s[k];
  t[len] = '\0';
  do {
    for (k = 0; k < CMD_COLS - 1 && i < len; k++) part[k] = t[i++];
    part[k] = '\0';
    cmd_push(c, part);
  } while (i < len);
  if (t != fix) ufree(t);
}

static void cmd_run_in(struct cmd_con* c, char* buf) {
  cmd_push_typed(c, buf, 0x7fffffff);
  c->ocol = 0;
  if (buf[0]) {
    struct drives_state* dprev = cmd_drv_enter(c);
    cons_cap = c;
    shell_set_out(cons_emit);
    shell_set_exec(cmd_spawn);
    shell_set_screen_exec(cmd_spawn_screen);
    shell_set_flush(cons_flush);
    shell_exec_line(buf);
    shell_set_flush(0);
    shell_set_screen_exec(0);
    shell_set_exec(0);
    shell_set_out(0);
    drives_state_use(dprev);
    cons_cap = 0;
    /* Com cons_cap, cons_paint refaz so esta janela. O desktop so se mudou. */
    if (!desk_refresh()) cons_cap = c;
  } else {
    cons_cap = c;
  }
  cons_late = 0;
  if (cons_paint && !cons_painting) cons_paint();
  cons_cap = 0;
}

static int cmd_plen_of(struct cmd_con* c) {
  char prompt[CMD_PMAX];
  int n = 0;
  cmd_prompt(c, prompt, (int)sizeof(prompt));
  while (prompt[n]) n++;
  return n;
}

/* Texto da linha virtual r (n = prompt + linha digitada). */
static int cmd_row_text(struct cmd_con* c, int r, char* out, int max) {
  int n = 0, k;
  if (max < 1) return 0;
  if (r >= 0 && r < c->n) {
    for (k = 0; c->line[r][k] && n < max - 1; k++) out[n++] = c->line[r][k];
  } else if (r == c->n) {
    const char* in = cmd_in(c);
    cmd_prompt(c, out, max < CMD_PMAX ? max : CMD_PMAX);
    while (out[n]) n++;
    for (k = 0; k < c->inlen && n < max - 1; k++) out[n++] = in[k];
  }
  out[n] = '\0';
  return n;
}

/* Marcacao em ordem: (*r0, *c0) antes de (*r1, *c1). 0 se vazia. */
static int cmd_sel_span(struct cmd_con* c, int* r0, int* c0, int* r1, int* c1) {
  int fwd;
  if (!c->sel) return 0;
  fwd = c->ar < c->br || (c->ar == c->br && c->ac <= c->bc);
  *r0 = fwd ? c->ar : c->br;
  *c0 = fwd ? c->ac : c->bc;
  *r1 = fwd ? c->br : c->ar;
  *c1 = fwd ? c->bc : c->ac;
  return *r0 != *r1 || *c0 != *c1;
}

/* Ctrl+C: o trecho marcado vai para a area de transferencia do kernel. */
static void cmd_clip_copy(struct cmd_con* c) {
  static char out[CLIP_MAX];
  char rowfix[CMD_TXT];
  int rmax;
  char* row = cmd_rowbuf(c, rowfix, &rmax);
  int r0, c0, r1, c1, r, n = 0;
  if (!cmd_sel_span(c, &r0, &c0, &r1, &c1)) return;
  for (r = r0; r <= r1; r++) {
    int len = cmd_row_text(c, r, row, rmax);
    int a = r == r0 ? c0 : 0;
    int b = r == r1 ? c1 : len;
    if (b > len) b = len;
    while (a < b && n < CLIP_MAX - 2) out[n++] = row[a++];
    if (r < r1) out[n++] = '\n';
  }
  clip_set(out, n);
}

/* Apaga o que esta marcado dentro da linha digitada; 1 se apagou. */
static int cmd_del_sel(struct cmd_con* c) {
  int r0, c0, r1, c1, plen, a, b, i;
  if (!cmd_sel_span(c, &r0, &c0, &r1, &c1) || r0 != c->n || r1 != c->n) {
    c->sel = 0;
    return 0;
  }
  plen = cmd_plen_of(c);
  a = c0 - plen;
  b = c1 - plen;
  c->sel = 0;
  if (a < 0) a = 0;
  if (b > c->inlen) b = c->inlen;
  if (b <= a) return 0;
  {
    char* in = cmd_in(c);
    for (i = b; i <= c->inlen; i++) in[a + i - b] = in[i];
  }
  c->inlen -= b - a;
  c->cur = a;
  return 1;
}

static void cmd_insert(struct cmd_con* c, const char* s, int n) {
  int i;
  char* in;
  if (c->cur > c->inlen) c->cur = c->inlen;
  if (n <= 0) return;
  /* nao coube no in[] fixo: a linha passa para um buffer maior */
  if (!cmd_in_room(c, c->inlen + n)) n = cmd_inmax(c) - 1 - c->inlen;
  if (n <= 0) return;
  in = cmd_in(c);
  for (i = c->inlen; i >= c->cur; i--) in[i + n] = in[i];
  for (i = 0; i < n; i++) in[c->cur + i] = s[i];
  c->inlen += n;
  c->cur += n;
}

/* Ctrl+V: cola na linha digitada; quebras de linha viram espaco. */
static void cmd_paste(struct cmd_con* c) {
  static char t[CLIP_MAX];
  int n = clip_get(t, (int)sizeof(t));
  int k, m = 0;
  if (c->busy) return;
  cmd_del_sel(c);
  while (n > 0 && (t[n - 1] == '\n' || t[n - 1] == '\r')) n--;
  for (k = 0; k < n; k++) {
    char ch = t[k];
    if (ch == '\n' || ch == '\t') ch = ' ';
    if ((unsigned char)ch < 32 || (unsigned char)ch == 127) continue;
    t[m++] = ch;
  }
  cmd_insert(c, t, m);
  c->hist = 0;
}

/* Botao direito no Command: cola linha por linha. Cada linha terminada em
 * quebra roda como se viesse do Enter; a seguinte espera o Command voltar ao
 * prompt (um .EXE da linha anterior acabar). A ultima, sem quebra no fim,
 * fica digitada esperando o Enter. Fora de struct cmd_con (TROCA). */
static char cpaste[CLIP_MAX];
static int cpaste_n, cpaste_i;
static struct cmd_con* cpaste_con;

static void cmd_paste_lines(struct cmd_con* c) {
  int n, k, m = 0;
  if (!c || c->busy) return;
  n = clip_get(cpaste, (int)sizeof(cpaste));
  for (k = 0; k < n; k++) {
    char ch = cpaste[k];
    if (ch == '\r') {
      if (k + 1 < n && cpaste[k + 1] == '\n') continue;
      ch = '\n';
    }
    if (ch == '\t') ch = ' ';
    if (ch != '\n' && ((unsigned char)ch < 32 || (unsigned char)ch == 127)) continue;
    cpaste[m++] = ch;
  }
  cmd_del_sel(c);
  c->sel = 0;
  cpaste_n = m;
  cpaste_i = 0;
  cpaste_con = m > 0 ? c : 0;
}

/* Uma linha da colagem por volta do laco; 1 se mudou algo na tela. */
static int cmd_paste_pump(struct wm_win* wins) {
  struct cmd_con* c = cpaste_con;
  struct wm_win* w = 0;
  int i, a, enter;
  if (!c || !wins) return 0;
  for (i = 0; i < WM_MAX; i++)
    if (wins[i].used && wins[i].kind == WM_KIND_CMD && wins[i].st == (void*)c) w = &wins[i];
  if (!w || cpaste_i >= cpaste_n) {
    cpaste_con = 0;
    return 0;
  }
  if (c->busy) return 0;
  a = cpaste_i;
  while (cpaste_i < cpaste_n && cpaste[cpaste_i] != '\n') cpaste_i++;
  enter = cpaste_i < cpaste_n;
  cmd_insert(c, cpaste + a, cpaste_i - a);
  if (enter) cpaste_i++;
  c->hist = 0;
  c->view = 0;
  if (cpaste_i >= cpaste_n) cpaste_con = 0;
  /* exit colado fica digitado: fechar a janela e com o Enter de verdade */
  if (enter && !cmd_is_exit(cmd_in(c))) {
    cmd_enter(w);
  } else if (enter) {
    cpaste_con = 0;
  }
  return 1;
}

/* Setas, Home e End (sem E0) na linha digitada; com Shift marcam. */
static void cmd_move(struct cmd_con* c, uint8_t sc, int shift) {
  int plen;
  if (c->busy) return;
  c->view = 0;
  plen = cmd_plen_of(c);
  if (shift && !(c->sel && c->ar == c->n)) {
    c->sel = 1;
    c->ar = c->n;
    c->ac = plen + c->cur;
  }
  if (sc == 0x4B && c->cur > 0) c->cur--;
  else if (sc == 0x4D && c->cur < c->inlen) c->cur++;
  else if (sc == 0x47) c->cur = 0;
  else if (sc == 0x4F) c->cur = c->inlen;
  if (shift) {
    c->br = c->n;
    c->bc = plen + c->cur;
  } else {
    c->sel = 0;
  }
}

/* Tab: completa o que esta antes do cursor (comando, arquivo, pasta), como no
 * prompt do DOS. Com varios candidatos a linha vai para o log e a lista embaixo. */
static char tab_out[2048];
static int tab_outn;
static void tab_cap(char ch) {
  if (tab_outn < (int)sizeof(tab_out) - 1) tab_out[tab_outn++] = ch;
}

static void cmd_tab(struct cmd_con* c) {
  char buf_fix[CMD_IN];
  char tail_fix[CMD_IN];
  char* buf = buf_fix;
  char* tail = tail_fix;
  char* in = cmd_in(c);
  /* o nome completado pode crescer ate CMD_IN alem do que ja esta digitado */
  int cap = c->inlen + CMD_IN;
  int len, tl, i;
  if (c->cur > c->inlen) c->cur = c->inlen;
  len = c->cur;
  tl = c->inlen - c->cur;
  if (c->inlen >= CMD_IN / 2) {
    buf = (char*)umalloc_top((uint32_t)cap * 2u);
    if (!buf) return;
    tail = buf + cap;
  } else {
    cap = CMD_IN;
  }
  for (i = 0; i < len; i++) buf[i] = in[i];
  buf[len] = '\0';
  for (i = 0; i < tl; i++) tail[i] = in[c->cur + i];
  tail[tl] = '\0';
  tab_outn = 0;
  {
    struct drives_state* dprev = cmd_drv_enter(c);   /* nomes da pasta dele */
    shell_set_out(tab_cap);
    shell_complete(buf, &len, cap - tl);
    shell_set_out(0);
    drives_state_use(dprev);
  }
  tab_out[tab_outn] = '\0';
  if (tab_outn > 0) {
    /* varios: mostra a linha como estava e a lista, igual ao DOS */
    cmd_push_typed(c, in, c->inlen);
    {
      struct cmd_con* saved = cons_cap;
      cons_cap = c;
      c->ocol = 0;
      for (i = 0; i < tab_outn; i++) cons_emit(tab_out[i]);
      if (c->ocol) cons_emit('\n');
      c->ocol = 0;
      cons_cap = saved;
    }
  }
  if (len + tl <= cap - 1 && cmd_in_room(c, len + tl)) {
    in = cmd_in(c);
    for (i = 0; i < len; i++) in[i] = buf[i];
    for (i = 0; i < tl; i++) in[len + i] = tail[i];
    c->inlen = len + tl;
    in[c->inlen] = '\0';
    c->cur = len;
    c->sel = 0;
  }
  if (buf != buf_fix) ufree(buf);
}

/* Acento que nao combina (~ e x): o keymap devolve o ~ e guarda o x em
 * keymap_pending(). No WIN o x vira uma tecla a mais no proximo giro do laco
 * (win_pend). Antes ele sumia aqui e reaparecia depois no prompt do DOS. */
static int win_pend, win_syn;
static int win_keychar(uint8_t sc) {
  int c = keymap_char(sc), p = keymap_pending();
  if (p) win_pend = p;
  return c;
}

static int cmd_key(struct wm_win* w, char ch) {
  struct cmd_con* c = (struct cmd_con*)w->st;
  if (!c || c->busy) return 0;
  c->view = 0; /* digitar volta para o prompt */
  if (ch == '\t') {
    cmd_tab(c);
    return 0;
  }
  c->hist = 0; /* editou a linha: as setas recomecam do mais recente */
  if (ch == '\b' || ch == 0x7f) {
    /* com algo marcado na linha, apaga a marcacao; senao o anterior (Del: o seguinte) */
    if (cmd_del_sel(c)) return 0;
    if (ch == 0x7f) {
      if (c->cur < c->inlen) {
        c->cur++;
        ch = '\b';
      } else {
        return 0;
      }
    }
    if (c->cur > 0) {
      int i;
      char* in = cmd_in(c);
      for (i = c->cur - 1; i < c->inlen; i++) in[i] = in[i + 1];
      c->inlen--;
      c->cur--;
    }
    return 0;
  }
  if (ch == '\n' || ch == '\r') return cmd_enter(w);
  /* ASCII e o CP850 de 0x80 em diante (ç é ã...): a fonte do WIN e CP850 */
  if ((unsigned char)ch >= 32 && (unsigned char)ch != 127) {
    cmd_del_sel(c);
    cmd_insert(c, &ch, 1);
  }
  return 0;
}

/* Onde cada coisa fica na janela do Command (desenho e mouse usam a mesma conta). */
struct cmd_geo {
  int ih, y0, x0, cell;
  int start;      /* primeira linha de line[] mostrada */
  int prompt_row; /* linha da tela com o prompt */
  int maxc;       /* colunas que cabem */
  int plen;       /* tamanho do prompt */
  int pr;         /* linhas da tela que o prompt + linha digitada ocupam */
  int poff;       /* primeira dessas linhas mostrada (linha maior que a janela) */
  int vis;        /* linhas que cabem */
};

static void cmd_geom(struct wm_win* w, struct cmd_con* c, int title_h, int scale,
                     struct cmd_geo* g) {
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int vis, tot, cr, inl, cur;
  g->ih = ch;
  g->y0 = w->y + title_h;
  g->x0 = w->x + 6;
  vis = (w->h - title_h) / ch;
  if (vis < 1) vis = 1;
  g->vis = vis;
  g->cell = FONT_W * scale;
  g->maxc = g->cell > 0 ? (w->w - 12) / g->cell : 40;
  if (g->maxc < 8) g->maxc = 8;
  if (g->maxc > CMD_COLS - 1) g->maxc = CMD_COLS - 1;
  g->plen = cmd_plen_of(c);
  /* Prompt + linha digitada quebram na largura da janela, como no DOS. O
   * cursor no fim de uma linha cheia ja fica no comeco da de baixo. */
  inl = c->busy ? 0 : c->inlen;
  cur = c->busy ? 0 : (c->cur < inl ? c->cur : inl);
  tot = (g->plen + inl) / g->maxc + 1;
  cr = (g->plen + cur) / g->maxc;
  g->poff = 0;
  g->pr = tot;
  if (tot > vis) {
    g->pr = vis;
    g->poff = cr - (vis - 1);
    if (g->poff < 0) g->poff = 0;
    if (g->poff > tot - vis) g->poff = tot - vis;
  }
  /* Nasce no topo. Desce com o texto. So fica no rodape quando a janela enche.
   * Rolado (view > 0), o prompt fica abaixo da janela (prompt_row >= vis). */
  if (c->n + g->pr <= vis) {
    c->view = 0;
    g->start = 0;
    g->prompt_row = c->n;
  } else {
    int maxv = c->n + g->pr - vis;
    if (c->view > maxv) c->view = maxv;
    if (c->view < 0) c->view = 0;
    g->start = c->n + g->pr - vis - c->view;
    g->prompt_row = vis - g->pr + c->view;
  }
}

/* Rola o texto do Command: dz > 0 desce (para o prompt), < 0 sobe. */
static void cmd_scroll(struct cmd_con* c, int dz) {
  if (!c || (c->tty && c->tty->on)) return;
  c->view -= dz;
  if (c->view < 0) c->view = 0;
  if (c->view > c->n) c->view = c->n; /* cmd_geom corta pelo tamanho da janela */
}

/* Linha virtual e coluna sob o ponto (mx, my). */
/* Letra de palavra para o duplo clique: letras, digitos, _ e acentos. */
static int word_ch(unsigned char ch) {
  return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
         ch == '_' || ch >= 128;
}

/* Palavra em s[0..n) que contem k (ou termina em k): [*a, *b). 0 se nao ha. */
static int word_at(const char* s, int n, int k, int* a, int* b) {
  if (k > n) k = n;
  if (k >= n || !word_ch((unsigned char)s[k])) {
    if (k > 0 && word_ch((unsigned char)s[k - 1])) k--;
    else return 0;
  }
  *a = k;
  *b = k;
  while (*a > 0 && word_ch((unsigned char)s[*a - 1])) (*a)--;
  while (*b < n && word_ch((unsigned char)s[*b])) (*b)++;
  return 1;
}

/* Dois cliques na mesma janela, perto e em ate 450 ms. O terceiro clique
 * recomeca a contagem. */
static uint32_t dbl_t;
static int dbl_w = -1, dbl_x, dbl_y;

static int dbl_click(int win, int x, int y) {
  uint32_t now = (uint32_t)irq_ticks();
  int dx = x - dbl_x, dy = y - dbl_y;
  int hit = win == dbl_w && now - dbl_t < 450u && dx >= -4 && dx <= 4 && dy >= -4 && dy <= 4;
  dbl_t = now;
  dbl_w = hit ? -1 : win;
  dbl_x = x;
  dbl_y = y;
  return hit;
}

/* Duplo clique no Command: marca a palavra da linha r sob a coluna k. */
static void cmd_word(struct cmd_con* c, int r, int k) {
  char rowfix[CMD_TXT];
  int rmax;
  char* row = cmd_rowbuf(c, rowfix, &rmax);
  int len = cmd_row_text(c, r, row, rmax);
  int a, b;
  if (!word_at(row, len, k, &a, &b)) return;
  c->sel = 1;
  c->ar = c->br = r;
  c->ac = a;
  c->bc = b;
  if (r == c->n && !c->busy) {
    int plen = cmd_plen_of(c);
    if (b >= plen) c->cur = b - plen;
  }
}

static void cmd_hit(struct wm_win* w, struct cmd_con* c, int title_h, int scale, int mx, int my,
                    int* r, int* col) {
  struct cmd_geo g;
  int li, k;
  cmd_geom(w, c, title_h, scale, &g);
  li = my < g.y0 ? 0 : (my - g.y0) / g.ih;
  k = (mx - g.x0 + g.cell / 2) / (g.cell > 0 ? g.cell : 1);
  if (k < 0) k = 0;
  if (li >= g.prompt_row) {
    int sub = g.poff + li - g.prompt_row;
    if (sub > g.poff + g.pr - 1) sub = g.poff + g.pr - 1;
    if (k > g.maxc) k = g.maxc;
    *r = c->n;
    k += sub * g.maxc;
    if (k > g.plen + c->inlen) k = g.plen + c->inlen;
  } else {
    *r = g.start + li;
  }
  *col = k;
}

/* Como cmd_hit, mas a coluna e a da celula sob o mouse. */
static void cmd_hit_cell(struct wm_win* w, struct cmd_con* c, int title_h, int scale, int mx,
                         int my, int* r, int* col) {
  struct cmd_geo g;
  cmd_geom(w, c, title_h, scale, &g);
  cmd_hit(w, c, title_h, scale, mx - g.cell / 2, my, r, col);
}

/* Cores da VGA em modo texto. */
static const uint32_t tty_pal[16] = {
  0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
  0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF
};

static void tty_push(struct con_tty* y, int k);

/* A janela mudou de tamanho: a grade de quem perguntou k_textsize muda junto.
 * O que aparece de novo vem em branco; o programa redesenha com KEY_RESIZE. */
static void tty_fit_window(struct con_tty* y, int ncol, int nrow) {
  int r, k;
  if (ncol > TTY_MC) ncol = TTY_MC;
  if (nrow > TTY_MR) nrow = TTY_MR;
  if (ncol < 20) ncol = 20;
  if (nrow < 5) nrow = 5;
  y->wcols = ncol;
  y->wrows = nrow;
  if (!y->dyn || y->fit || (ncol == y->cols && nrow == y->rows)) return;
  for (r = 0; r < nrow; r++)
    for (k = (r < y->rows ? y->cols : 0); k < ncol; k++) TCELL(y, r, k) = 0x0720;
  y->cols = ncol;
  y->rows = nrow;
  if (y->r >= nrow) y->r = nrow - 1;
  if (y->c >= ncol) y->c = ncol - 1;
  tty_push(y, KEY_RESIZE);
}

/* Grade do programa. O bit 7 do atributo e fundo claro (sem piscar). */
static void tty_draw(struct wm_win* w, struct con_tty* y, int focus, int title_h, int scale) {
  int rows = glyph_rows();
  int cw = FONT_W * (scale < 1 ? 1 : scale);
  int chh = rows * (scale < 1 ? 1 : scale);
  int x0 = w->x + 6, y0 = w->y + title_h + 2;
  int ncol = (w->w - 12) / cw, nrow = (w->h - title_h - 4) / chh;
  int r, k, i, x;
  uint32_t pal[16];
  if (scale < 1) scale = 1;
  tty_fit_window(y, ncol, nrow);
  if (ncol > y->cols) ncol = y->cols;
  if (nrow > y->rows) nrow = y->rows;
  for (i = 0; i < 16; i++) pal[i] = gui_col(tty_pal[i]);
  fill_rect(w->x, w->y + title_h, w->w, w->h - title_h, pal[0]);
  for (r = 0; r < nrow; r++) {
    for (k = 0; k < ncol; k++) {
      uint16_t v = TCELL(y, r, k);
      unsigned char chr = (unsigned char)(v & 0xFF);
      uint32_t fg = pal[(v >> 8) & 15], bg = pal[(v >> 12) & 15];
      const uint8_t* g = y->font_on ? &y->font[chr * 16] : glyph16(chr);
      int px = x0 + k * cw, py = y0 + r * chh;
      for (i = 0; i < rows; i++) {
        uint8_t bits = g[i];
        if (scale == 1) {
          for (x = 0; x < FONT_W; x++)
            put_pixel(px + x, py + i, (bits & (uint8_t)(0x80 >> x)) ? fg : bg);
        } else {
          for (x = 0; x < FONT_W; x++)
            fill_rect(px + x * scale, py + i * scale, scale, scale,
                      (bits & (uint8_t)(0x80 >> x)) ? fg : bg);
        }
      }
    }
  }
  if (focus && !y->hide && y->r >= 0 && y->r < nrow && y->c >= 0 && y->c < ncol) {
    uint16_t v = TCELL(y, y->r, y->c);
    fill_rect(x0 + y->c * cw, y0 + y->r * chh + chh - 2 * scale, cw, 2 * scale,
              pal[(v >> 8) & 15] == pal[(v >> 12) & 15] ? pal[7] : pal[(v >> 8) & 15]);
  }
}

static void cmd_draw(struct wm_win* w, int focus, int title_h, int scale,
                     uint32_t col_white, uint32_t col_black) {
  struct cmd_con* c = (struct cmd_con*)w->st;
  struct cmd_geo g;
  char rowfix[CMD_TXT];
  char* row;
  int rmax;
  int r0 = 0, c0 = 0, r1 = 0, c1 = 0;
  int has;
  int li, k, last;
  const uint8_t* attr;
  if (c->tty && c->tty->on) {
    tty_draw(w, c->tty, focus, title_h, scale);
    return;
  }
  row = cmd_rowbuf(c, rowfix, &rmax);
  has = cmd_sel_span(c, &r0, &c0, &r1, &c1);
  cmd_geom(w, c, title_h, scale, &g);
  fill_rect(w->x, g.y0, w->w, w->h - title_h, col_black);
  {
    int s = ca_slot(c, 0);
    attr = s >= 0 ? CA.attr[s] : 0;   /* cores ANSI das linhas (ca_put) */
  }
  last = c->busy ? g.prompt_row - 1 : g.prompt_row + g.pr - 1;
  if (last > g.vis - 1) last = g.vis - 1;
  for (li = 0; li <= last; li++) {
    int r = li >= g.prompt_row ? c->n : g.start + li;
    /* o prompt + linha digitada ocupa g.pr linhas; base = 1o caractere desta */
    int base = li >= g.prompt_row ? (g.poff + li - g.prompt_row) * g.maxc : 0;
    int len, py = g.y0 + li * g.ih;
    if (r > c->n || (r == c->n && li < g.prompt_row)) break;
    len = cmd_row_text(c, r, row, rmax);
    for (k = 0; k < g.maxc; k++) {
      int src = base + k;
      int on = has && (r > r0 || (r == r0 && src >= c0)) && (r < r1 || (r == r1 && src < c1));
      int px = g.x0 + k * g.cell;
      char chr = src < len ? row[src] : ' ';
      uint32_t fg = col_white, bg = col_black;
      if (src >= len && !on) break;
      if (attr && r < c->n && src < CMD_COLS) {
        uint8_t a = attr[r * CMD_COLS + src];
        if (a) {
          fg = gui_col(tty_pal[a & 15]);
          if (a >> 4) bg = gui_col(tty_pal[a >> 4]);
        }
      }
      if (on) draw_char_scaled(px, py, chr, col_black, col_white, scale);
      else draw_char_scaled(px, py, chr, fg, bg, scale);
    }
    if (r == c->n && focus && (g.plen + c->cur) / g.maxc == g.poff + li - g.prompt_row) {
      int px = g.x0 + (g.plen + c->cur) % g.maxc * g.cell;
      fill_rect(px, py, g.cell > 0 ? g.cell : FONT_W, g.ih > 2 ? g.ih - 2 : g.ih, col_white);
      if (c->cur < c->inlen)
        draw_char_scaled(px, py, cmd_in(c)[c->cur], col_black, col_white, scale);
    }
  }
}

static int path_is_command(const char* path) {
  const char* b = path;
  const char* p;
  const char* want = "command.exe";
  int i;
  if (!path) return 0;
  for (p = path; *p; p++)
    if (*p == '\\' || *p == '/') b = p + 1;
  for (i = 0; want[i]; i++) {
    char c = b[i];
    if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    if (c != want[i]) return 0;
  }
  return b[i] == '\0';
}

static int wm_alloc(struct wm_win* wins);
static int wm_count_kind(struct wm_win* wins, int kind);
static void wm_clamp_rect(int* x, int* y, int* w, int* h, int big);

static int wm_open_command(struct wm_win* wins, int* focus, int big) {
  int i = wm_alloc(wins);
  int n;
  struct cmd_con* c;
  if (i < 0) return -1;
  c = (struct cmd_con*)kmalloc(sizeof(struct cmd_con));
  if (!c) return -1;
  c->inbig = 0; /* kmalloc nao zera: cons_wipe soltaria lixo */
  cons_wipe(c);
  /* Comeca nas pastas em uso (as do desktop) ou nas de quem pediu o Command
   * (COMMAND digitado num Command, launch_drv_note). Antes, as dos Commands
   * que ja fecharam saem; a deste endereco, se havia, e de um Command velho. */
  cmd_drv_sweep(wins, WM_MAX);
  {
    struct drives_state* s = cmd_drv(c);
    if (s) launch_drv_take(s);
  }
  cmd_push(c, "SO DOS Command");
  cmd_push(c, "Mesmos comandos do DOS. HELP lista.");
  n = wm_count_kind(wins, WM_KIND_CMD);
  wins[i].used = 1;
  wins[i].kind = WM_KIND_CMD;
  wins[i].st = (struct app_state*)c;
  wins[i].x = (big ? gfx_sx(70) : 12) + n * (big ? gfx_sx(28) : 12);
  wins[i].y = (big ? gfx_sy(36) : 8) + n * (big ? gfx_sy(24) : 10);
  /* metade da largura do monitor onde abre (com dois monitores, de um so) */
  {
    int mx0, mw;
    gfx_tela_de(wins[i].x, &mx0, &mw);
    wins[i].w = big ? mw / 2 : 280;
  }
  wins[i].h = big ? gfx_sy(340) : 150;
  wm_clamp_rect(&wins[i].x, &wins[i].y, &wins[i].w, &wins[i].h, big);
  wm_copy_str(wins[i].title, (int)sizeof(wins[i].title), "Command");
  wm_raise(&wins[i]);
  *focus = i;
  return i;
}

static void title_max_btn(int x, int y, int s, int maxed);
static void title_min_btn(int x, int y, int s);
static int wm_is_max(struct wm_win* w);
/* X e maximizar ficam TB_PAD pixels longe da borda direita: o canto de cima
 * a direita fica livre para redimensionar. */
#define TB_PAD 10

