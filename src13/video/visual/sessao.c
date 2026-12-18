/* visual/sessao.c - KILL WIN, telas de texto, fim da sessao.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---------- KILL WIN (shell/cmd_kill.c) ----------
 * O WIN preso (03/12/2026, build 334: laco sem fim no umalloc_top ao voltar
 * a tela) nao atende o KILL, o KILLALL nem o LIMPA: todos pedem ao laco dele.
 * Aqui, de uma tela de texto, com o WIN parado ao fundo (Ctrl+F1 ou
 * Ctrl+Alt+Del), o WIN e desmontado sem nunca ser retomado: os programas dele
 * saem (mod_kill: memoria, threads, DLLs, soquetes), as janelas, o desktop, os
 * buffers da tela e o driver da placa sao soltos, a RIT para, o WINE.DLL sai
 * se nao sobrou EXE do Windows, e a tarefa do WIN (vt.c) e largada com a
 * pilha. O Ctrl+F7 seguinte abre um WIN novo, do zero.
 * Com o WIN na tela (o comando veio de um Command): fecha pelo laco, como o
 * menu Sair, depois de encerrar os outros programas. */
int win_kill_hard(void) {
  int i, n = 0;
  uint32_t wpid = 0, pids[64];
  uint64_t f;
  uint32_t spins = 0;
  if (!gfx_session_on && !host_on && !gtasks) return -1;
  if (kt_in_thread()) return -2;
  if (vt_cur_index() == VT_WIN) {
    if (gtasks)
      for (i = 0; i < task_n; i++)
        if (gtasks[i].used && gtasks[i].cpu.pid && i != task_cur) n += task_force_kill(i);
    (void)wine_reset_if_idle();
    chrome_leave = 1;   /* o laco sai: win_session_free e a tela de texto */
    serial_puts("[visual] KILL WIN de dentro do WIN: fechando pelo laco\n");
    return n;
  }
  if (vt_win_discard(&wpid) != 0) return -3;
  serial_puts("[visual] KILL WIN: desmontando o WIN parado\n");
  /* a RIT para de desenhar a seta (sem restaurar: a tela ja e de texto) */
  f = rc_take();
  cursor_saved = 0;
  rit_run = 0;
  rc_drop(f);
  while (__atomic_load_n(&rit_busy, __ATOMIC_SEQ_CST) && spins++ < 50000000u) __builtin_ia32_pause();
  gfx_live = 0;
  task_cur = -1;   /* o WIN pode ter parado dentro de uma tarefa */
  /* ninguem mais aponta para as janelas do gerenciador */
  if (c_wins)
    for (i = 0; i < WM_MAX; i++)
      if (c_wins[i].used) task_forget_win(&c_wins[i]);
  if (gtasks) {
    for (i = 0; i < task_n; i++) {
      struct gui_task* t = &gtasks[i];
      if (!t->used) continue;
      if (t->cpu.pid && t->wake != WAKE_DEAD && t->wake != WAKE_NONE) {
        serial_puts("[visual] KILL WIN: encerrando ");
        serial_puts(t->path);
        serial_puts("\n");
        mod_kill(t->cpu.pid);
        n++;
      }
      t->run = 0;
      task_reap(i);
    }
  }
  if (wpid) {
    serial_puts("[visual] KILL WIN: encerrando o programa do laco do WIN pid=");
    serial_hex32(wpid);
    serial_puts("\n");
    mod_kill(wpid);
    n++;
  }
  /* EXE do Windows que sobrou (filho sem tarefa do WIN) */
  {
    int k = wine_pids(pids, 64);
    for (i = 0; i < k; i++) {
      serial_puts("[visual] KILL WIN: EXE do Windows sem tarefa pid=");
      serial_hex32(pids[i]);
      serial_puts("\n");
      mod_kill(pids[i]);
      n++;
    }
  }
  dc_end();
  gui_session(0);   /* janelas de programa: pixels soltos */
  chrome_under = 0;
  chrome_over = 0;
  chrome_click = 0;
  chrome_menu = 0;
  cons_paint = 0;
  c_focus = 0;
  c_cfg = 0;
  c_tela = 0;
  if (c_wins) {
    for (i = 0; i < WM_MAX; i++) {
      if (c_wins[i].st) kfree(c_wins[i].st);
      c_wins[i].st = 0;
      c_wins[i].used = 0;
    }
  }
  c_wins = 0;
  desk_free();
  if (desk_wall) {
    ufree(desk_wall);
    desk_wall = 0;
  }
  if (gwins) {
    kfree(gwins);
    gwins = 0;
  }
  if (gtasks) {
    kfree(gtasks);
    gtasks = 0;
  }
  task_n = 0;
  run_out = 0;
  cons_cap = 0;
  app_win = 0;
  gui_focus = -1;
  g_drag = -1;
  g_rs = -1;
  g_cap = -1;
  g_rcap = -1;
  run_close_pending = 0;
  killq_n = 0;
  killq_all = 0;
  killq_keep = 0;
  killq_ack = killq_req;
  chrome_leave = 0;
  win_rescued = 0;
  host_on = 0;
  /* modo grafico: driver da placa, tela em memoria, uma tela so */
  gfx_session_on = 0;
  gpu_close();
  gfx_tela_uma();
  gfx_offscreen = 0;
  gfx_back = 0;
  if (gfx_back_heap) {
    ufree(gfx_back_heap);
    gfx_back_heap = 0;
  }
  gfx_mode_sel = -1;
  (void)wine_reset_if_idle();   /* sem EXE do Windows: WINE.DLL e secoes saem */
  if (!um_check_lists()) serial_puts("[visual] KILL WIN: arena alta tinha listas estragadas (refeitas)\n");
  serial_puts("[visual] KILL WIN: WIN desmontado, programas encerrados: ");
  serial_hex32((uint32_t)n);
  serial_puts("\n");
  return n;
}

/* Tecla que pertence ao SO e nao pode chegar a janela (nem ao guest do
 * QEMU): Ctrl+F1..F12 troca de tela e Ctrl+Backspace fecha o WIN. */
static int win_os_key(uint8_t sc) {
  uint8_t k = sc & 0x7F;
  if (!kbd_ctrl_down()) return 0;
  if (k == 0x0E) return 1;                       /* Backspace */
  return (k >= 0x3B && k <= 0x44) || k == 0x57 || k == 0x58;  /* F1..F12 */
}

static int win_wm_run_u(void);
static int win_wm_run(void) {
  int r;
  rit_start();
  r = win_wm_run_u();
  rit_stop();
  return r;
}

static uint32_t rit_focus_pid(void) {
  if (!gwins || gui_focus < 0 || gui_focus >= GUI_MAX || !gwins[gui_focus].open) return 0;
  return gwins[gui_focus].pid;
}

