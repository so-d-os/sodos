/* visual/dnd.c - arrastar e soltar (k_gui_dnd), janelas a mais de um programa (k_gui_win_*).
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---------------------------------------------------------------------------
 * Arrastar e soltar entre janelas (2026-11-29, k_gui_dnd). O EXPLORER, com o
 * botao apertado num item e o rato longe do ponto do clique, chama
 * gui_dnd(1, caminho): o WIN desenha o item seguindo a seta (dnd_desenha) e,
 * no soltar, decide o destino (dnd_soltar): a propria janela (o programa
 * trata), outra janela de programa (GUI_EV_DROP la, com o caminho em
 * gui_dnd(3)), a barra de tarefas (o WIN fixa) ou o desktop (o programa
 * move/copia para a pasta do desktop ou para a pasta do desktop sob a seta).
 * Estado em struct com guardas nas pontas (TROCA).
 * ------------------------------------------------------------------------- */
#define DND_PATH 300
static struct {
  uint32_t g0;
  int on;              /* 1 = levando um item */
  int src;             /* janela de origem (gwins) */
  int dir;             /* o item e pasta */
  int x, y;            /* seta na tela, para redesenhar so quando muda */
  int res, res_src;    /* resultado do ultimo soltar e para quem */
  int rx, ry;          /* ponto do soltar (tela) */
  int to;              /* janela que recebeu o GUI_EV_DROP */
  int got_dir;
  char path[DND_PATH];
  char res_dir[DND_PATH];
  char got[DND_PATH];  /* o que caiu na janela to */
  uint32_t g1;
} dnd = { 0x444E4430u, 0, -1, 0, 0, 0, 0, -1, 0, 0, -1, 0, {0}, {0}, {0}, 0x444E4431u };

static void dnd_desk_pos(const char* name);

static void dnd_cp(char* d, const char* s, int max) {
  int i = 0;
  while (s && s[i] && i < max - 1) {
    d[i] = s[i];
    i++;
  }
  d[i] = 0;
}

int gui_dnd(int op, char* buf, int max) {
  int r;
  if (!gui_ok()) return -1;
  switch (op) {
    case 0:
      if (dnd.on && dnd.src == gui_ix) {
        dnd.on = 0;
        win_api_dirty = 1;
      }
      return 0;
    case 1:
      if (!buf || !buf[0]) return -1;
      if (g_cap != gui_ix) return -2; /* o botao ja soltou (ou nao e desta janela) */
      dnd_cp(dnd.path, buf, DND_PATH);
      dnd.dir = max ? 1 : 0;
      dnd.src = gui_ix;
      dnd.res = GUI_DND_NADA;
      dnd.res_src = -1;
      dnd.x = (int)sys_mx;
      dnd.y = (int)sys_my;
      dnd.on = 1;
      win_api_dirty = 1;
      return 0;
    case 2:
      if (dnd.on && dnd.src == gui_ix) return GUI_DND_NADA;
      if (dnd.res_src != gui_ix) return GUI_DND_NADA;
      if (buf && max > 0) dnd_cp(buf, dnd.res_dir, max);
      r = dnd.res;
      dnd.res = GUI_DND_NADA;
      dnd.res_src = -1;
      return r;
    case 3:
      if (dnd.to != gui_ix || !dnd.got[0]) return -1;
      if (buf && max > 0) dnd_cp(buf, dnd.got, max);
      return dnd.got_dir;
    case 4:
      if (!buf || !buf[0]) return -1;
      dnd_desk_pos(buf);
      return 0;
  }
  return -1;
}

static void task_arm(struct gui_task* t, void (*fn)(void)) {
  uintptr_t top = ((uintptr_t)t->stack + TASK_STACK) & ~(uintptr_t)15;
  uint64_t* sp = (uint64_t*)top;
  /* 8 qwords: 6 registros, o endereco de fn, e um byte de alinhamento.
   * ctx_switch desempilha 6 e da ret; rsp fica % 16 == 8. */
  sp -= 8;
  sp[0] = sp[1] = sp[2] = sp[3] = sp[4] = sp[5] = 0;
  sp[6] = (uint64_t)(uintptr_t)fn;
  t->rsp = (uint64_t)(uintptr_t)sp;
}

static void cmd_refocus(struct cmd_con* c);

/* Pastas da tarefa ti (0 = nao tem: aberta antes deste kernel, ou sem
 * memoria; usa as em uso, como antes). */
static struct drives_state* task_drv(int ti) {
  return (DV.task && ti >= 0 && ti < TASK_MAX) ? DV.task[ti] : 0;
}

/* Tarefa nova em ti: pastas proprias, copia das em uso (as do Command que a
 * abriu, as do desktop) ou das de quem pediu a abertura. */
static void task_drv_new(int ti, int from_launch) {
  struct drives_state* s;
  if (!DV.task) {
    DV.task = (struct drives_state**)task_mem(sizeof(struct drives_state*) * TASK_MAX);
    if (!DV.task) return;
    gui_zero(DV.task, (uint32_t)(sizeof(struct drives_state*) * TASK_MAX));
  }
  s = DV.task[ti];
  if (!s) s = (struct drives_state*)task_mem(sizeof(struct drives_state));
  DV.task[ti] = s;
  if (!s) {
    serial_puts("[visual] sem memoria para as pastas do programa: usa as em uso\n");
    return;
  }
  if (from_launch) launch_drv_take(s);
  else drives_state_save(s);
}

/* Programa que ja rodava quando o kernel foi trocado (TROCA): nasceu sem
 * pastas proprias e o cd dele (o do Claude no WINE, a cada comando) mudava
 * as do desktop, e o das threads dele as de quem estivesse rodando. Na
 * proxima fatia ganha as suas, copia das em uso. Sem memoria, tenta de novo
 * na outra fatia, calado. */
static void task_drv_adopt(int ti) {
  struct drives_state* s;
  if (task_drv(ti)) return;
  if (!DV.task) {
    DV.task = (struct drives_state**)task_mem(sizeof(struct drives_state*) * TASK_MAX);
    if (!DV.task) return;
    gui_zero(DV.task, (uint32_t)(sizeof(struct drives_state*) * TASK_MAX));
  }
  s = (struct drives_state*)task_mem(sizeof(struct drives_state));
  if (!s) return;
  drives_state_save(s);
  DV.task[ti] = s;
  drives_set_thread_state(gui_thread_drv);   /* sem gui_ensure desde a troca */
}

/* Solta as pastas da tarefa ti. Se o mundo ainda as usasse (nao deveria: a
 * tarefa so sai pelo laco do WIN), volta para as da tela em vez de ficar
 * apontando para memoria livre. */
static void task_drv_free(int ti) {
  struct drives_state* s = task_drv(ti);
  if (!s) return;
  if (drives_state_cur() == s) {
    serial_puts("[visual] pastas da tarefa ainda em uso ao sair\n");
    drives_state_use(0);
  }
  DV.task[ti] = 0;
  task_free(s);
}

/* Thread de programa (outra CPU): a unidade e as pastas do programa dela.
 * O mundo pode estar no laco do WIN ou em outro programa nessa hora (as
 * threads do Claude no WINE trocavam a pasta de um Command qualquer). A
 * thread segura o BKL: gtasks nao muda enquanto isto roda. */
static struct drives_state* gui_thread_drv(void) {
  uint32_t pid = kt_cur_pid();
  int i;
  if (!pid || !host_on || !gtasks || !DV.task) return 0;
  for (i = 0; i < task_n; i++) {
    struct gui_task* t = &gtasks[i];
    uint32_t tp;
    if (!t->used || !DV.task[i] || t->wake == WAKE_DEAD) continue;
    tp = i == task_cur ? mod_current_pid() : t->cpu.pid;
    if (tp && mod_chain_has(tp, pid)) return DV.task[i];
  }
  return 0;
}

/* ---------- janelas a mais de um programa (k_gui_win_*) ----------
 * O WIN da uma janela por tarefa (gtasks[].gid). Um programa com varias
 * janelas de topo (Firefox: Ctrl+N) abre as outras com gui_win_open: cada
 * uma tem o seu retangulo, a sua fila e o seu botao na barra; o programa le a
 * fila de cada uma (gui_win_event, sem esperar) e desenha em cada uma pelo
 * numero (o mesmo da principal em gui_win_id). Fecham com o programa. */

/* A janela g e do programa que chama (o mundo ou uma thread dele)? */
static int gui_win_mine(int g) {
  if (!gwins || !gtasks || g < 0 || g >= GUI_MAX || !gwins[g].open) return 0;
  if (kt_in_thread()) return gwins[g].pid && gwins[g].pid == kt_cur_pid();
  if (task_cur < 0) return 0;
  return gtasks[task_cur].gid == g || GOWN(g) == task_cur + 1;
}

/* A janela corrente passa a ser g. Devolve o que gui_win_leave repoe, ou -2
 * se a janela nao e de quem chama. A thread segura o BKL, como no
 * gui_thread_enter: ninguem ve o gui_ix trocado. */
int gui_win_enter(int g) {
  int save;
  if (!gui_win_mine(g)) return -2;
  save = gui_ix;
  gui_ix = g;
  return save;
}

void gui_win_leave(int save) {
  if (save != -2) gui_ix = save;
}

/* Numero da janela principal de quem chama (-1: sem janela). */
int gui_win_id(void) {
  int g;
  if (!gwins || !gtasks) return -1;
  if (kt_in_thread()) {
    g = gui_thread_enter();
    if (g == -1) return -1;
    {
      int me = gui_ix;
      gui_thread_leave(g);
      return me;
    }
  }
  if (task_cur < 0) return -1;
  g = gtasks[task_cur].gid;
  return g >= 0 && g < GUI_MAX && gwins[g].open ? g : -1;
}

/* 1 se a janela da frente do WIN (gui_focus) e de quem chama: a principal ou
 * uma a mais, do mesmo pid. O WINE.DLL pergunta para mandar WM_KILLFOCUS e
 * WM_SETFOCUS quando o usuario troca de janela no WIN (o winit do WordCraft
 * apaga o cursor de texto sem o foco). */
int gui_foco_meu(void) {
  int me = gui_win_id();
  if (me < 0 || gui_focus < 0 || gui_focus >= GUI_MAX || !gwins[gui_focus].open) return 0;
  return gwins[gui_focus].pid == gwins[me].pid;
}

/* Abre mais uma janela para a tarefa (so o mundo). Devolve o numero dela. */
int gui_win_open(const char* title) {
  int g0, save, rc, g;
  if (!gui_ensure() || !gui_owner || kt_in_thread() || task_cur < 0) return -1;
  g0 = gtasks[task_cur].gid;
  if (g0 < 0 || g0 >= GUI_MAX || !gwins[g0].open) {
    /* sem a principal: esta vira a principal */
    rc = gui_open(title);
    return rc == 0 ? gui_ix : -1;
  }
  save = gui_ix;
  gtasks[task_cur].gid = -1;   /* o gui_open nao reaproveita a principal */
  rc = gui_open(title);
  g = gui_ix;
  gtasks[task_cur].gid = g0;
  gui_ix = save;
  if (rc != 0 || g == g0 || g < 0 || g >= GUI_MAX) return -1;
  gui_owner[g] = task_cur + 1;
  serial_puts("[visual] janela a mais\n");
  return g;
}

/* Fecha uma janela a mais (a principal fecha com k_gui_close). */
int gui_win_close(int g) {
  int save, g0;
  if (kt_in_thread() || task_cur < 0 || !gwins || g < 0 || g >= GUI_MAX) return -1;
  if (GOWN(g) != task_cur + 1 || !gwins[g].open) return -1;
  save = gui_ix;
  gui_ix = g;
  gui_close();
  gui_ix = save;
  /* o foco volta para a principal, nao para o desktop */
  g0 = gtasks[task_cur].gid;
  if (gui_focus < 0 && g0 >= 0 && g0 < GUI_MAX && gwins[g0].open && !gwins[g0].min) {
    gui_focus = g0;
    gwins[g0].z = ++zseq;
  }
  win_api_dirty = 1;
  return 0;
}

/* Proximo evento da janela g, sem esperar: 0 = nada, -1 = nao e dela. */
int gui_win_event(int g, int* ev) {
  int s, r;
  ev[0] = ev[1] = ev[2] = ev[3] = 0;
  s = gui_win_enter(g);
  if (s == -2) return -1;
  if (gui.ask_close) {
    gui.ask_close = 0;
    ev[0] = GUI_EV_CLOSE;
    r = GUI_EV_CLOSE;
  } else {
    r = gui_q_pop(ev);
  }
  gui_win_leave(s);
  return r;
}

/* Fecha as janelas a mais da tarefa ti (o programa saiu). */
static void gui_close_extras(int ti) {
  int g, save;
  if (!gui_owner || !gwins) return;
  for (g = 0; g < GUI_MAX; g++) {
    if (gui_owner[g] != ti + 1) continue;
    if (gwins[g].open) {
      /* gui_close so fecha janela da tarefa corrente: passa a ser dela */
      if (task_cur >= 0) gui_owner[g] = task_cur + 1;
      save = gui_ix;
      gui_ix = g;
      gui_close();
      gui_ix = save;
    }
    gui_owner[g] = 0;
  }
}

static void task_reap(int ti) {
  struct gui_task* t = &gtasks[ti];
  task_redir_save(t);
  if (t->gid >= 0 && t->gid < GUI_MAX && gwins[t->gid].open) {
    int save = gui_ix;
    gui_ix = t->gid;
    gui_close();
    gui_ix = save;
  }
  gui_close_extras(ti);
  if (t->con) cmd_refocus(t->con);
  if (t->stack) task_free(t->stack);
  t->stack = 0;
  if (t->xs_raw) task_free(t->xs_raw);
  t->xs_raw = 0;
  if (t->argbig) task_free(t->argbig);
  t->argbig = 0;
  if (t->tty) {
    if (t->con && t->con->tty == t->tty) t->con->tty = 0;
    task_free(t->tty);
  }
  t->tty = 0;
  task_drv_free(ti);
  t->run = 0;
  t->con = 0;
  t->used = 0;
  t->wake = WAKE_NONE;
  t->gid = -1;
}

