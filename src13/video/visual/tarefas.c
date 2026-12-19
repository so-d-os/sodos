/* visual/tarefas.c - encerrar programas, aviso de pouca memoria, tarefas do WIN.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---------- encerrar programas a forca (KILL, KILLALL, DEL no TOP) ----------
 * Pedidos de qualquer lugar (comando, k_kill de um programa) vao para uma fila
 * e o laco do WIN atende: so ele pode fechar janelas e soltar a pilha de uma
 * tarefa que nao esta rodando. mod_kill solta a memoria do programa (heap,
 * imagem, DLLs, threads, memoria virtual, soquetes). */
#define KILLQ_MAX 16
static volatile uint32_t killq[KILLQ_MAX];
static volatile int killq_n, killq_all;
static volatile uint32_t killq_keep;   /* quem pediu o KILLALL nao morre */
static volatile uint32_t killq_req, killq_ack;
static volatile int killq_count;       /* tarefas encerradas no ultimo pedido */
/* Pedidos sem espera (isr.c: falta numa thread de programa sem entrada de
 * falhas). A thread morre na hora e o processo inteiro sai na proxima volta
 * do laco do WIN; sem isso so a thread morria e o resto do programa ficava
 * esperando por ela (ou a falha virava tela azul). Separado do killq_req para
 * nao trocar o ack de um win_kill que espera. */
static volatile uint32_t killq_async[KILLQ_MAX];

/* Do isr (IF desligado, qualquer CPU): nao espera nem chama nada. 1 se o
 * pedido ficou na fila. */
int win_kill_async(uint32_t pid) {
  int i;
  if (!pid || !host_on || !gtasks) return 0;
  for (i = 0; i < KILLQ_MAX; i++)
    if (__atomic_load_n(&killq_async[i], __ATOMIC_ACQUIRE) == pid) return 1;
  for (i = 0; i < KILLQ_MAX; i++) {
    uint32_t vazio = 0;
    if (__atomic_compare_exchange_n(&killq_async[i], &vazio, pid, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
      return 1;
  }
  return 0;
}

/* Tarefa sendo encerrada (task_force_kill): um aninhado que esta na cadeia
 * de outra tarefa fica para ela (mod_kill_tree). */
static int kill_tree_ti = -1;
static int pid_other_task(uint32_t c) {
  int j;
  for (j = 0; j < task_n; j++) {
    uint32_t p = gtasks[j].cpu.pid;
    if (j == kill_tree_ti || !gtasks[j].used || !p) continue;
    if (mod_chain_has(c, p) || mod_chain_has(p, c)) return 1;
  }
  return 0;
}

static int task_force_kill(int ti) {
  struct gui_task* t = &gtasks[ti];
  uint32_t pid = t->cpu.pid;
  if (!t->used || ti == task_cur) return 0;
  serial_puts("[visual] encerrando a forca a tarefa ");
  serial_puts(t->path);
  serial_puts("\n");
  /* com os aninhados: o EXE que um BAT rodava saia do kill so com o BAT */
  if (t->wake != WAKE_DEAD && t->wake != WAKE_NONE && pid) {
    kill_tree_ti = ti;
    mod_kill_tree(pid, pid_other_task);
    kill_tree_ti = -1;
  }
  if (t->run) { /* a janela de saida do programa fecha junto */
    t->run->auto_close = 1;
    run_close_pending = 1;
  }
  task_reap(ti);
  return 1;
}

static void killq_service(void) {
  int i, n = 0, k;
  uint32_t req = killq_req;
  /* LIMPA (shell/cmd_limpa.c): todas as tarefas, inclusive as de inicio,
   * saem ja (sem esperar o programa fechar sozinho) e o WIN fecha; o
   * vt_select do vt_win_entry recomeca as telas. */
  if (gtasks && limpa_pending() == 1) {
    for (i = 0; i < task_n; i++)
      if (gtasks[i].used && gtasks[i].cpu.pid) n += task_force_kill(i);
    (void)wine_reset_if_idle();
    serial_puts("[visual] LIMPA: tarefas encerradas: ");
    serial_hex32((uint32_t)n);
    serial_puts("; fechando o WIN\n");
    limpa_win_closing();
    chrome_leave = 1;
    n = 0;
  }
  if (gtasks) {
    int na = 0;
    for (k = 0; k < KILLQ_MAX; k++) {
      uint32_t want = __atomic_exchange_n(&killq_async[k], 0u, __ATOMIC_ACQ_REL);
      if (!want) continue;
      serial_puts("[visual] falta numa thread: encerrando o processo pid=");
      serial_hex32(want);
      serial_puts("\n");
      for (i = 0; i < task_n; i++)
        if (gtasks[i].used && gtasks[i].cpu.pid && mod_chain_has(gtasks[i].cpu.pid, want))
          na += task_force_kill(i);
    }
    if (na) (void)wine_reset_if_idle();
  }
  if (!gtasks || req == killq_ack) return;
  if (killq_all) {
    uint32_t mark;
    /* ninguem abriu nada ainda: tudo o que roda e do inicio */
    if (!mod_boot_mark()) mod_mark_boot();
    mark = mod_boot_mark();
    for (i = 0; i < task_n; i++) {
      uint32_t pid, root;
      if (!gtasks[i].used || i == task_cur) continue;
      pid = gtasks[i].cpu.pid;
      if (!pid) continue;                                /* comando interno */
      if (killq_keep && mod_chain_has(killq_keep, pid)) continue; /* quem pediu */
      root = mod_root_pid(pid);
      if (mark && root < mark) continue;                 /* programa de inicio */
      n += task_force_kill(i);
    }
  }
  for (k = 0; k < killq_n; k++) {
    uint32_t want = killq[k];
    int m = 0;
    /* want na cadeia da tarefa, ou aninhado abaixo do pid guardado nela */
    for (i = 0; i < task_n; i++)
      if (gtasks[i].used && gtasks[i].cpu.pid &&
          (mod_chain_has(gtasks[i].cpu.pid, want) || mod_chain_has(want, gtasks[i].cpu.pid)))
        m += task_force_kill(i);
    /* EXE do Windows vivo sem tarefa no WIN (o pai dele foi encerrado antes
     * deste kernel, ou aninhado abaixo do pid guardado na tarefa): so ele.
     * Se alguma tarefa o tem na cadeia, e dela: nao mexe. */
    if (!m && mod_pid_vivo(want) && mod_pid_is_pe(want) && !pid_other_task(want)) {
      m += mod_kill_one(want);
      if (m) {
        serial_puts("[visual] kill: EXE do Windows sem tarefa encerrado pid=");
        serial_hex32(want);
        serial_puts("\n");
      }
    }
    n += m;
  }
  killq_n = 0;
  killq_all = 0;
  killq_keep = 0;
  if (n) {
    (void)wine_reset_if_idle(); /* sem EXE do Windows: WINE.DLL e secoes saem */
    serial_puts("[visual] tarefas encerradas a forca: ");
    serial_hex32((uint32_t)n);
    serial_puts("\n");
  }
  killq_count = n;
  killq_ack = req;
}

/* pids das tarefas do WIN cujo programa tem esse nome (CLAUDE.EXE,
 * Claude.exe ou so CLAUDE). Quantos gravou em out. */
static int name_match(const char* path, const char* name) {
  const char* b = path;
  const char* q;
  int i;
  for (q = path; *q; q++)
    if (*q == '\\' || *q == ':' || *q == '/') b = q + 1;
  for (i = 0; name[i] && b[i]; i++) {
    char x = name[i], y = b[i];
    if (x >= 'a' && x <= 'z') x = (char)(x - 32);
    if (y >= 'a' && y <= 'z') y = (char)(y - 32);
    if (x != y) return 0;
  }
  return !name[i] && (!b[i] || b[i] == '.');
}
/* EXE do SODOS: o pid vem da tabela de modulos. A tarefa do WIN guarda o pid
 * na troca de tarefa, e um pid errado ali (26/11: o do bash do Claude na
 * tarefa do GESTURE) fazia o "kill gesture" encerrar o Claude. Pela tarefa
 * so os EXE do Windows (claude.exe), cujo pid e conferido como PE. */
int win_task_pids(const char* name, uint32_t* out, int max) {
  int i, n = 0;
  if (!host_on || !gtasks || !name) return -1;
  n = mod_pids_named(name, out, max);
  if (n > 0) return n;
  for (i = 0; i < task_n && n < max; i++) {
    uint32_t p = gtasks[i].cpu.pid;
    if (!gtasks[i].used || !p || !name_match(gtasks[i].path, name)) continue;
    if (!mod_pid_is_pe(p)) {
      serial_puts("[visual] kill: pid da tarefa nao confere com ");
      serial_puts(gtasks[i].path);
      serial_puts(" pid=");
      serial_hex32(p);
      serial_puts("\n");
      continue;
    }
    out[n++] = p;
  }
  return n;
}

/* Tarefas do WIN para o TOP (k_ps): nome do programa e pid. */
int win_task_list(char (*names)[32], uint32_t* pids, int max) {
  int i, n = 0, k;
  if (!host_on || !gtasks) return 0;
  for (i = 0; i < task_n && n < max; i++) {
    const char* b;
    const char* q;
    if (!gtasks[i].used || !gtasks[i].cpu.pid) continue;
    b = gtasks[i].path;
    for (q = b; *q; q++)
      if (*q == '\\' || *q == ':' || *q == '/') b = q + 1;
    for (k = 0; k < 31 && b[k]; k++) names[n][k] = b[k];
    names[n][k] = 0;
    pids[n++] = gtasks[i].cpu.pid;
  }
  return n;
}

/* 1 se o WIN esta aberto (na tela ou parado ao fundo). */
int win_open(void) { return host_on && gtasks; }

/* pid = 0 e all = 1: KILLALL (menos os de inicio e quem pediu).
 * Devolve quantas tarefas encerrou; -1 se o WIN nao esta aberto, -2 se nao
 * houve resposta (o WIN parado em outra tela). */
int win_kill(uint32_t pid, int all) {
  uint32_t me = mod_current_pid(), req, t0;
  if (!host_on || !gtasks) return -1;
  if (all) {
    killq_keep = me;
    killq_all = 1;
  } else if (killq_n < KILLQ_MAX) {
    killq[killq_n++] = pid;
  }
  req = killq_req + 1;
  killq_req = req;
  if (task_cur < 0 && !kt_in_thread()) { /* no laco do WIN (comando do Command) */
    killq_service();
    return killq_count;
  }
  t0 = net_ms();
  while (killq_ack != req) { /* tarefa ou thread (API HTTP): o laco atende */
    if (net_ms() - t0 > 5000) return -2;
    if (in_task()) gui_yield(WAKE_POLL);
    else if (kt_in_thread()) kt_yield_in_thread();
    else return -2; /* outra tela do mundo: o laco do WIN nao roda agora */
  }
  return killq_count;
}

static void cons_puts(const char* s) {
  while (s && *s) cons_emit(*s++);
}

static void task_entry(void) {
  struct gui_task* t = &gtasks[task_cur];
  char* av[TASK_ARGV_MAX + 1];
  char* p = t->argbig ? t->argbig : t->args;
  int rc, i;
  for (i = 0; i < t->argc; i++) {
    av[i] = p;
    while (*p) p++;
    p++;
  }
  av[i] = 0;
  console_attach(t);
  rc = t->cmd ? t->cmd(t->argc, av) : mod_exec(t->path, t->argc, av);
  console_detach(t);
  if (t->tty) {
    if (t->con && t->con->tty == t->tty) {
      if (t->tty->on) tty_to_log(t->con, t->tty);
      t->con->tty = 0;
    }
  }
  if (t->gid >= 0 && t->gid < GUI_MAX && gwins[t->gid].open) {
    gui_ix = t->gid;
    gui_close();
  }
  gui_close_extras(task_cur);
  if (t->con) {
    cons_cap = t->con;
    if (rc <= MOD_ERR_NOTFOUND && rc >= MOD_ERR_DEPTH) {
      cons_puts("Erro ao executar: ");
      cons_puts(mod_last_error());
      cons_puts("\n");
    }
    t->con->busy = 0;
    cons_cap = 0;
    win_api_dirty = 1;
  }
  /* .BAT aberto no Command: o cd do script vale para o Command, como no DOS
   * (o BAT.EXE e um programa; as pastas em uso aqui ainda sao as dele). Os
   * outros programas nao mudam a pasta de quem os abriu. */
  if (t->con && task_drv(task_cur) && name_match(t->path, "BAT")) {
    struct drives_state* cs = cmd_drv(t->con);
    if (cs) drives_state_save(cs);
  }
  if (t->run && t->run->used && t->run->st) wm_run_status(t->run, rc);
  if (t->logout && rc != 0) {
    serial_puts("[visual] producao: ");
    serial_puts(t->path);
    serial_puts(" falhou, veja Ctrl+F12\n");
  }
  t->wake = WAKE_DEAD;
  mod_cpu_load(&host_cpu);
  ctx_switch(&t->rsp, host_rsp);
  for (;;) __asm__ volatile ("hlt");
}

/* A tarefa nao herda o desvio do shell do desktop: o Command liga shell_out
 * durante shell_exec_line, e a primeira fatia do programa roda ali dentro.
 * Com ele ligado k_vput achava que a saida ia para um arquivo e recusava. */
static void task_shell_enter(struct task_shell* s, struct gui_task* t) {
  con_state_save(&s->cs);
  s->scr = shell_get_screen_exec();
  if (!t->sh_ok) {
    /* Primeira vez: so o pipe ("type x | prog") passa para o programa. */
    t->sh.cs = s->cs;
    t->sh.cs.out = 0;
    t->sh.cs.exec = 0;
    t->sh.cs.flush = 0;
    t->sh.scr = 0;
    t->sh_ok = 1;
  }
  con_state_load(&t->sh.cs);
  shell_set_screen_exec(t->sh.scr);
}

static void task_shell_leave(const struct task_shell* s, struct gui_task* t) {
  con_state_save(&t->sh.cs);
  t->sh.scr = shell_get_screen_exec();
  con_state_load(&s->cs);
  shell_set_screen_exec(s->scr);
}

static void task_switch_to(int ti) {
  struct task_shell sh;
  struct gui_task* t = &gtasks[ti];
  struct drives_state* dprev;
  if (!t->used || t->wake == WAKE_DEAD || t->wake == WAKE_NONE) return;
  mod_cpu_save(&host_cpu);
  mod_cpu_load(&t->cpu);
  task_cur = ti;
  gui_ix = (t->gid >= 0 && t->gid < GUI_MAX) ? t->gid : 0;
  task_slice_t0 = (uint32_t)irq_ticks();
  task_shell_enter(&sh, t);
  /* unidade e pastas do programa enquanto ele roda (fatia, k_yield, fim) */
  task_drv_adopt(ti);
  dprev = task_drv(ti) ? drives_state_use(task_drv(ti)) : drives_state_cur();
  ctx_switch(&host_rsp, t->rsp);
  drives_state_use(dprev);
  task_shell_leave(&sh, t);
  task_cur = -1;
  /* Volta da preempcao com IF=0 (veio do IRQ0). */
  __asm__ volatile ("sti");
  if (t->wake == WAKE_DEAD) task_reap(ti);
}

static void task_start(int ti) {
  struct gui_task* t = &gtasks[ti];
  struct task_shell sh;
  struct drives_state* dprev;
  mod_cpu_save(&host_cpu);
  task_cur = ti;
  gui_ix = 0;
  task_slice_t0 = (uint32_t)irq_ticks();
  task_shell_enter(&sh, t);
  dprev = task_drv(ti) ? drives_state_use(task_drv(ti)) : drives_state_cur();
  ctx_switch(&host_rsp, t->rsp);
  drives_state_use(dprev);
  task_shell_leave(&sh, t);
  task_cur = -1;
  __asm__ volatile ("sti");
  if (t->wake == WAKE_DEAD) task_reap(ti);
}

/* Copia o argv para t->args. Sem argv[0], usa o caminho. Linha maior que
 * args (bytes ou argumentos): t->argbig do tamanho dela. */
static void task_set_args(struct gui_task* t, int argc, char** argv) {
  int k = 0, a, total = 0, max = TASK_ARGBUF;
  char* dst = t->args;
  if (argc > TASK_ARGV_MAX) argc = TASK_ARGV_MAX;
  t->argbig = 0;
  for (a = 0; a < argc; a++) {
    const char* s = (argv && argv[a]) ? argv[a] : "";
    int n = 0;
    if (a == 0 && !s[0]) s = t->path;
    while (s[n]) n++;
    total += n + 1;
  }
  if (total > TASK_ARGBUF || argc > TASK_ARGC) {
    char* big = (char*)task_mem((uint32_t)total);
    if (big) {
      t->argbig = big;
      dst = big;
      max = total;
    } else if (argc > TASK_ARGC) {
      argc = TASK_ARGC; /* sem memoria: como antes, corta */
    }
  }
  t->argc = 0;
  for (a = 0; a < argc; a++) {
    const char* s = (argv && argv[a]) ? argv[a] : "";
    int n = 0;
    if (a == 0 && !s[0]) s = t->path;
    while (s[n]) n++;
    if (k + n + 1 > max) break;
    while (*s) dst[k++] = *s++;
    dst[k++] = '\0';
    t->argc++;
  }
  if (t->argc == 0) {
    if (t->argbig) task_free(t->argbig);
    t->argbig = 0;
    wm_copy_str(t->args, TASK_ARGBUF, t->path);
    t->argc = 1;
  }
}

/* ---------- aviso de pouca memoria (MEMAVISO.EXE) ----------
 * A arena baixa (~1,5 GB, abaixo de 4 GB) e de todos: quando acaba, nenhum
 * programa cria thread nem abre arquivo. O laco do WIN olha quanto sobra uma
 * vez por segundo (um_livre nao anda os blocos) e, abaixo do limite, abre o
 * MEMAVISO.EXE: a lista de quem ocupa, com Encerrar. Fechado o aviso, so
 * volta a avisar quando cair mais 1/4, ou depois de a memoria ter voltado.
 * SET MEMAVISO=n muda o limite (MB; 0 = nunca). */
#define MA_AVISO_MB 200u
#define MA_PESADO (32 << 20)     /* EXE do SODOS deste tamanho ou mais (Firefox) */
static uint32_t ma_t0, ma_nivel;

uint32_t win_mem_aviso_mb(void) {
  const char* v = env_get("MEMAVISO");
  uint32_t n = 0, tot = um_total() >> 20;
  if (v && v[0] >= '0' && v[0] <= '9') {
    while (*v >= '0' && *v <= '9' && n < 100000u) n = n * 10u + (uint32_t)(*v++ - '0');
    return n;
  }
  n = tot / 6u;
  return n > MA_AVISO_MB ? MA_AVISO_MB : n;
}

static const char* ma_folha(const char* p) {
  const char* b = p;
  for (; *p; p++)
    if (*p == '\\' || *p == '/' || *p == ':') b = p + 1;
  return b;
}

static int ma_rodando(void) {
  static const char nome[] = "MEMAVISO.EXE";
  int i, k;
  for (i = 0; gtasks && i < task_n; i++) {
    const char* b;
    if (!gtasks[i].used || gtasks[i].wake == WAKE_DEAD) continue;
    b = ma_folha(gtasks[i].path);
    for (k = 0; nome[k]; k++) {
      char c = b[k];
      if (c >= 'a' && c <= 'z') c = (char)(c - 32);
      if (c != nome[k]) break;
    }
    if (!nome[k] && !b[k]) return 1;
  }
  return 0;
}

static int desk_find(const char* path, char* out, int max);

/* motivo: o programa que nao abriu por falta de memoria, ou "" */
static void ma_abre(const char* motivo) {
  char exe[48];
  if (ma_rodando() || launch_pending) return;
  if (!desk_find("D:\\SODOS\\MEMAVISO.EXE", exe, (int)sizeof(exe)) &&
      !desk_find("D:\\MEMAVISO.EXE", exe, (int)sizeof(exe))) {
    app_status_set("pouca memoria: encerre algum programa");
    return;
  }
  if (motivo[0]) (void)win_launch_arg(exe, motivo);
  else (void)win_launch(exe);
}

static void mem_aviso_service(void) {
  uint32_t now = (uint32_t)irq_ticks(), lim, mb;
  if (now - ma_t0 < 1000u || !um_ready()) return;
  ma_t0 = now;
  lim = win_mem_aviso_mb();
  if (!lim) return;
  mb = um_livre() >> 20;
  if (!ma_nivel || mb > lim + lim / 2u) ma_nivel = lim;
  if (mb >= ma_nivel || launch_pending) return;
  ma_nivel = mb * 3u / 4u;
  if (!ma_nivel) ma_nivel = 1;
  serial_puts("[mem] aviso de pouca memoria: arena baixa com (MB) ");
  serial_hex32(mb);
  serial_puts("\n");
  ma_abre("");
}

/* 1 = nao abrir: programa pesado do SODOS com a arena abaixo do limite. Os
 * EXEs do Windows ficam de fora (o Claude abre os filhos por aqui). */
static int ma_barra(const char* path) {
  uint32_t lim = win_mem_aviso_mb(), magic = 0;
  if (!path || !lim || (um_livre() >> 20) >= lim) return 0;
  if (file_size(path) < MA_PESADO) return 0;
  if (file_load(path, (char*)&magic, 5) < 4 && magic == 0) return 0;
  if ((magic & 0xFFFFu) == 0x5A4Du) return 0;
  serial_puts("[mem] pouca memoria, nao abri ");
  serial_puts(path);
  serial_puts("\n");
  ma_abre(ma_folha(path));
  return 1;
}

/* 1 = o proximo task_spawn sem Command roda sem janela (MKTHUMB do desktop) */
static int task_oculto;

/* con: o Command que abriu o programa recebe a saida. Sem ele, janela propria. */
static int task_spawn(struct wm_win* wins, int* focus, int big, const char* path,
                      struct wm_win* owner, int argc, char** argv, struct cmd_con* con) {
  int ti, i = -1;
  struct gui_task* t;
  if (!gui_ensure()) return -1;
  if (!task_pending_cmd && ma_barra(path)) return -2;
  for (ti = 0; ti < task_n; ti++)
    if (!gtasks[ti].used) break;
  if (ti >= TASK_MAX) {
    serial_puts("[visual] janelas de programa cheias\n");
    return -1;
  }
  if (ti >= task_n) task_n = ti + 1;
  t = &gtasks[ti];
  t->used = 1;
  t->wake = WAKE_NONE;
  t->poll_t = 0;
  t->gid = -1;
  bv_tar[ti] = (uint8_t)(bv_nasce | (bv_quieto ? 0x80 : 0));
  t->run = 0;
  t->logout = 0;
  t->con = con;
  t->tty = 0;
  t->cmd = task_pending_cmd;
  t->sh_ok = 0;
  t->con_row = 0;
  t->con_col = 0;
  t->rsp = 0;
  t->xs_raw = 0;
  t->argbig = 0;
  /* .EXE de "PROG > arquivo" no Command (exec_redir no kernel.c) */
  t->redir = 0;
  if (con) task_redir_take(t);
  /* pastas do programa: as do Command (em uso no cmd_run_in), as de quem
   * pediu a abertura (launch_drv_note) ou as do desktop */
  task_drv_new(ti, con == 0);
  if (con) {
    t->tty = (struct con_tty*)task_mem(sizeof(struct con_tty));
    if (t->tty) {
      gui_zero(t->tty, (uint32_t)sizeof(struct con_tty));
      t->tty->cols = 80;
      t->tty->rows = 25;
      con->tty = t->tty;
    }
  }
  t->stack = (uint8_t*)task_mem(TASK_STACK);
  if (!t->stack) {
    if (t->tty) task_free(t->tty);
    if (con) con->tty = 0;
    t->tty = 0;
    task_drv_free(ti);
    if (t->redir) {               /* a linha grava o arquivo como antes */
      task_free(t->redir->buf);
      task_free(t->redir);
      t->redir = 0;
      shell_redir_task.taken = 0;
    }
    t->used = 0;
    t->con = 0;
    serial_puts("[visual] sem pilha para o programa\n");
    return -1;
  }
  wm_copy_str(t->path, (int)sizeof(t->path), path ? path : "");
  task_set_args(t, argc, argv);
  if (!con && (syslog_production() || task_oculto)) {
    /* Producao: nada de janela de saida (o WINE abre varios filhos com
     * --wine-spawn=N); o texto e o codigo de saida ficam no Ctrl+F12. */
    t->logout = 1;
  } else if (!con) {
    i = wm_new_run_window(wins, big, path, owner);
    if (i >= 0) t->run = &wins[i];
  }
  task_arm(t, task_entry);
  task_start(ti);
  if (focus && !bv_quieto) {
    if (gui_focus >= 0) *focus = -1;
    else if (i >= 0) *focus = i;
  }
  return 0;
}

static int task_has_event(int ti) {
  struct gui_task* t = &gtasks[ti];
  if (!t->used || t->wake == WAKE_DEAD || t->wake == WAKE_NONE) return 0;
  if (t->gid < 0 || t->gid >= GUI_MAX || !gwins[t->gid].open) return 0;
  if (gwins[t->gid].qn > 0) return 1;
  if (gui_owner) {
    int g;
    for (g = 0; g < GUI_MAX; g++)
      if (gui_owner[g] == ti + 1 && gwins[g].open && gwins[g].qn > 0) return 1;
  }
  return 0;
}

static int task_pick(void) {
  int i, n, best = -1, bz = -1;
  if (!gtasks || !gwins) return -1;
  for (i = 0; i < task_n; i++) {
    if (!task_has_event(i)) continue;
    if (gwins[gtasks[i].gid].z >= bz) {
      bz = gwins[gtasks[i].gid].z;
      best = i;
    }
  }
  if (best >= 0) {
    pick_woke = 0;
    return best;
  }
  /* Acordada por futex: na frente de quem calcula (ver woke_budget). */
  if (woke_budget()) {
    for (n = 0; n < task_n; n++) {
      i = (task_rr + n) % task_n;
      if (task_woken(&gtasks[i])) {
        pick_woke = 1;
        return i;
      }
    }
  }
  pick_woke = 0;
  for (n = 0; n < task_n; n++) {
    i = (task_rr + n) % task_n;
    if (!gtasks[i].used) continue;
    if (gtasks[i].wake == WAKE_BUSY || gtasks[i].wake == WAKE_POLL) return i;
    if (gtasks[i].wake == WAKE_WAIT && task_wait_ready(&gtasks[i])) return i;
  }
  return -1;
}

/* alguma tarefa acordada por futex esperando a vez (e as acordadas ainda
 * podem passar na frente)? */
static int tasks_woken_any(void) {
  return gtasks && gwins && woke_budget() && tasks_woken_other(-1);
}

/* alguma tarefa do WIN quer CPU ja (evento na fila ou calculando)? */
static int tasks_want_cpu(void) {
  int i;
  if (!gtasks || !gwins) return 0;
  for (i = 0; i < task_n; i++) {
    if (!gtasks[i].used) continue;
    if (task_has_event(i) || gtasks[i].wake == WAKE_BUSY) return 1;
  }
  return 0;
}

static void tasks_pump(void) {
  int ti = task_pick();
  int woke = pick_woke;
  uint32_t t0;
  if (ti < 0) return;
  task_rr = ti + 1;
  t0 = (uint32_t)irq_ticks();
  task_switch_to(ti);
  if (woke) {
    gui_woke_picks++;
    woke_n++;
    woke_ms += (uint32_t)irq_ticks() - t0;
  } else {
    woke_ms = 0;
    woke_n = 0;
  }
}

static void tasks_shutdown(void) {
  int i, n;
  if (!gtasks) {
    host_on = 0;
    return;
  }
  for (i = 0; i < task_n; i++) {
    if (!gtasks[i].used) continue;
    if (gtasks[i].gid >= 0 && gtasks[i].gid < GUI_MAX && gwins[gtasks[i].gid].open)
      gq_push(&gwins[gtasks[i].gid], GUI_EV_CLOSE, 0, 0, 0);
    for (n = 0; n < 256 && gtasks[i].used && gtasks[i].wake != WAKE_DEAD; n++) {
      if (gtasks[i].wake == WAKE_NONE) break;
      task_switch_to(i);
    }
    if (gtasks[i].used && gtasks[i].wake != WAKE_DEAD) {
      /* Nao terminou sozinho (o Firefox demora a fechar): o mod_exec dele
       * nunca volta, entao a memoria do programa sai aqui. */
      if (gtasks[i].wake != WAKE_NONE) mod_kill(gtasks[i].cpu.pid);
      if (gtasks[i].stack) task_free(gtasks[i].stack);
      if (gtasks[i].xs_raw) task_free(gtasks[i].xs_raw);
      if (gtasks[i].argbig) task_free(gtasks[i].argbig);
      task_drv_free(i);
      gtasks[i].used = 0;
      gtasks[i].stack = 0;
      gtasks[i].xs_raw = 0;
      gtasks[i].argbig = 0;
    } else if (gtasks[i].used) {
      task_reap(i);
    }
  }
  gui_focus = -1;
  g_drag = -1;
  g_rs = -1;
  g_cap = -1;
  g_rcap = -1;
  host_on = 0;
}

/* A janela vai sumir: o programa que escrevia nela segue sem saida. */
static void task_forget_win(struct wm_win* w) {
  int i;
  if (!gtasks || !w) return;
  for (i = 0; i < task_n; i++) {
    if (gtasks[i].run == w) gtasks[i].run = 0;
    if (w->kind == WM_KIND_CMD && w->st && gtasks[i].con == (struct cmd_con*)w->st) {
      if (gtasks[i].tty) gtasks[i].tty->gone = 1;
      ((struct cmd_con*)w->st)->tty = 0;
      gtasks[i].con = 0;
    }
  }
}

static int win_ieq(const char* a, const char* b);

/* Borda esquerda do painel de IA docado (0 se ele nao esta aberto). */
static int gui_panel_left(void) {
  int i;
  if (!gwins) return 0;
  for (i = 0; i < GUI_MAX; i++) {
    if (!gwins[i].open || !win_ieq(gwins[i].title, "SODOS IA")) continue;
    /* Arrastado para fora pela direita: o "S" fica como se o painel
     * estivesse encostado na borda (senao cai em cima do relogio). */
    if (gwins[i].ox > (int)gfx_w - gwins[i].cw) return (int)gfx_w - gwins[i].cw;
    return gwins[i].ox;
  }
  return 0;
}

static int gui_raise_title(const char* title) {
  int i;
  if (!gwins) return 0;
  for (i = 0; i < GUI_MAX; i++) {
    if (!gwins[i].open || !win_ieq(gwins[i].title, title)) continue;
    gwins[i].z = ++zseq;
    gwins[i].min = 0;
    gui_focus = i;
    gui_stole = 1;
    win_api_dirty = 1;
    return 1;
  }
  return 0;
}

/* .EXE/.DLL do cc+link (SOX): loader de modulos, saida de texto na janela. */
