/* visual/winmenu.c - tecla Win, LAUNCHER, cliques no titulo, apresentar janelas.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---------------------------------------------------------------------------
 * Tecla Win: WINMENU.EXE (D:\SODOS), busca num painel transparente da metade
 * da tela para baixo. O primeiro aperto abre o programa; depois ele fica na
 * memoria parado em k_winmenu(WK_ESPERA) (sem CPU) e os apertos seguintes so
 * o acordam (wk_seq), como o WINTAB. Abrir mostra o desktop (sd_alterna);
 * apertar de novo (ou Esc no menu) fecha e devolve as janelas que ele
 * escondeu. Uma janela que aparece (programa aberto pelo menu ou pelos
 * icones, que o painel deixa clicar) fecha o menu.
 * ------------------------------------------------------------------------- */
#define WK_ESPERA 0   /* arg = seq: espera a proxima tecla (ate 60 s); -1 so le */
#define WK_FECHOU 1   /* o painel fechou; arg 1 = devolver as janelas escondidas */
#define WK_BARRA  2   /* altura da barra de tarefas */

static volatile int wk_seq;   /* +1 a cada tecla Win que abre o menu */
static int wk_escondeu;       /* este menu escondeu as janelas (fechar devolve) */
static int wk_fechando;       /* GUI_EV_CLOSE ja mandado ao painel */
static int wk_held, wk_outra; /* Win apertada; outra tecla no meio (Win+X) */
static int wk_limpo;          /* so modificadores desde o Win (Win+Shift+Enter) */
static int ce_held;           /* Ctrl+Esc apertado: repeticao nao reabre, soltar engole */
static uint32_t wk_t_abriu;   /* tique em que o WINMENU.EXE foi aberto (0 = nunca) */

/* Painel aberto do WINMENU (-1 = nenhum). */
static int wk_gid(void) {
  int g;
  if (!gwins || !wk_res_alive()) return -1;
  g = gtasks[wk_res_task].gid;
  return g >= 0 && g < GUI_MAX && gwins[g].open ? g : -1;
}

/* Painel aberto do LAUNCHER (-1 = nenhum). */
static int la_gid(void) {
  int g;
  if (!gwins || !la_res_alive()) return -1;
  g = gtasks[la_res_task].gid;
  return g >= 0 && g < GUI_MAX && gwins[g].open ? g : -1;
}

static void wk_volta(int devolve) {
  if (devolve && wk_escondeu && sd_ligado()) sd_alterna();
  wk_escondeu = 0;
}

/* A tecla Win sozinha: abre o menu (mostrando o desktop) ou fecha. */
static void wk_toca(struct wm_win* wins, int* focus, int big) {
  char exe[DESK_PATH];
  int g = wk_gid();
  if (g >= 0) {
    if (!wk_fechando) gq_push(&gwins[g], GUI_EV_CLOSE, 0, 0, 0);
    wk_fechando = 1;
    wk_volta(1);
    win_api_dirty = 1;
    return;
  }
  /* aberto ha pouco e ainda sem chegar ao k_winmenu: nao abre outro */
  if (!wk_res_alive() && wk_t_abriu && (uint32_t)irq_ticks() - wk_t_abriu < 5000u) return;
  wk_escondeu = 0;
  wk_fechando = 0;
  if (sd_vistas() > 0) {
    sd_alterna();
    wk_escondeu = 1;
  }
  wk_seq++;
  if (wk_res_alive()) {          /* ja na memoria: so acorda */
    win_api_dirty = 1;
    return;
  }
  if (desk_find("D:\\SODOS\\WINMENU.EXE", exe, (int)sizeof(exe))) {
    autostart_launch = 1;        /* nao conta como abertura do usuario */
    wm_exec(wins, focus, big, exe);
    autostart_launch = 0;
    wk_t_abriu = (uint32_t)irq_ticks() | 1u;
  } else {
    serial_puts("[visual] tecla Win: sem D:\\SODOS\\WINMENU.EXE\n");
    app_status_set("sem D:\\SODOS\\WINMENU.EXE");
  }
  win_api_dirty = 1;
}

/* A cada volta do laco: com o menu aberto, uma janela que aparece o fecha. */
static void wk_vigia(void) {
  int g;
  if (wk_res_task < 0) return;
  g = wk_gid();
  if (g < 0) {
    wk_fechando = 0;
    return;
  }
  if (!wk_fechando && sd_vistas() > 0) {
    gq_push(&gwins[g], GUI_EV_CLOSE, 0, 0, 0);
    wk_fechando = 1;
    wk_escondeu = 0;             /* as escondidas ficam minimizadas */
    win_api_dirty = 1;
  }
}

/* k_winmenu (WINMENU.EXE). -1 = fora de uma tarefa do WIN. */
int winmenu_api(int op, int arg) {
  if (!gtasks || task_cur < 0 || !host_on || kt_in_thread()) return -1;
  if (op == WK_ESPERA) {
    wk_res_task = task_cur;
    wk_res_pid = (int)gtasks[task_cur].cpu.pid;
    if (arg >= 0 && arg == wk_seq) gui_coop_wait(&wk_seq, arg, 60000u);
    return wk_seq;
  }
  if (op == WK_FECHOU) {
    wk_volta(arg);
    wk_fechando = 0;
    win_api_dirty = 1;
    return 0;
  }
  if (op == WK_BARRA) return c_bar_h;
  return -1;
}

/* k_winlauncher (LAUNCHER.EXE). -1 = fora de uma tarefa do WIN.
 * op 0 (K_WL_ESPERA): arg -1 so registra e devolve o contador; com arg >= 0
 * espera o proximo clique do botao SODOS (ou o cache expirar, no Mode=
 * ondemand). Devolve o contador: igual ao arg = expirou; mudou = abrir.
 * op 1 (K_WL_SAIR): o programa vai sair; o WIN esquece a instancia.
 * op 2 (K_WL_BARRA): altura da barra de tarefas.
 * op 3 (K_WL_MAQUINA): arg 1 reiniciar, 2 desligar, 3 fechar o WIN; o laco
 *   do WIN faz no proximo quadro (sair_maquina, como o menu S).
 * op 4 (K_WL_BOTAO): x do botao SODOS na barra (o menu se alinha a ele). */
int winlauncher_api(int op, int arg) {
  if (!gtasks || task_cur < 0 || !host_on || kt_in_thread()) return -1;
  if (op == 0) {
    if (arg < 0) {
      if (la_res_alive() && la_res_task != task_cur) return -1;
      la_res_task = task_cur;
      la_res_pid = (int)gtasks[task_cur].cpu.pid;
      la_pedido_at = 0;
      win_api_dirty = 1;
      return la_seq;
    }
    if (la_res_task != task_cur) return -1;
    if (arg != la_seq) return la_seq;
    lcfg_load();
    if (LC.sempre) {
      while (arg == la_seq) {
        gui_coop_wait(&la_seq, arg, 60000u);
        if (!gtasks || task_cur < 0 || !host_on || kt_in_thread()) return -1;
      }
    } else if (LC.cache_sec > 0) {
      uint32_t ms = (uint32_t)LC.cache_sec * 1000u;
      gui_coop_wait(&la_seq, arg, ms);
    }
    return la_seq;
  }
  if (op == 1) {
    if (la_res_task == task_cur) {
      la_res_task = -1;
      la_res_pid = -1;
    }
    la_pedido_at = 0;
    win_api_dirty = 1;
    return 0;
  }
  if (op == 2) return c_bar_h;
  if (op == 3) {
    if (la_res_task != task_cur || arg < 1 || arg > 3) return -1;
    lcx()->sair = arg;
    win_api_dirty = 1;
    return 0;
  }
  if (op == 4) return ui_logo_x((int)gfx_w, c_start_w > 0 ? c_start_w : 44);
  return -1;
}

/* Hotkey= do [Launcher] (scancode sc, apertar ou soltar). 1 = a tecla e do
 * launcher (abriu ou fechou o menu; a repeticao e o soltar sao engolidos). So
 * le o WIN.CFG nas teclas F, entao mudar o Hotkey vale na proxima tecla. */
static int launcher_botao(struct wm_win* wins, int* focus, int big);
static int launcher_tecla(struct wm_win* wins, int* focus, int big, int sc, int e0) {
  int mods, k = sc & 0x7F;
  if (e0 || !((k >= 0x3B && k <= 0x44) || k == 0x57 || k == 0x58)) return 0;
  if (sc & 0x80) {
    if (lcx()->hk_preso && k == lcx()->hk_sc) {
      lcx()->hk_preso = 0;
      return 1;
    }
    return 0;
  }
  if (lcx()->hk_preso && k == lcx()->hk_sc) return 1;   /* repeticao */
  lcfg_load();
  if (!LC.enabled || k != lcx()->hk_sc) return 0;
  mods = (keymap_shift() ? 1 : 0) | (kbd_ctrl_down() ? 2 : 0) | (kbd_alt_down() ? 4 : 0);
  if (mods != lcx()->hk_mods) return 0;
  lcx()->hk_preso = 1;
  launcher_botao(wins, focus, big);
  return 1;
}

static void chrome_paint_over(void) {
  int w = (int)gfx_w;
  int h = (int)gfx_h;
  int ch = (vga_bios_font_ok ? FONT_H : 8) * c_scale;
  int bar_ty = h - c_bar_h + (c_bar_h - ch) / 2;
  struct start_menu gm;
  int mi;
  if (!chrome_menu) return;
  start_menu_geom(&gm, w, h, c_bar_h, c_menu_w, c_item_h, c_scale);
  draw_taskbar(w, h, c_bar_h, ch, c_scale, c_start_w);
  if (bxm_on()) bxm_pinta(c_scale);
  if (!*chrome_menu) return;
  {
    menu_panel(gm.x, gm.y, gm.w, gm.h);
    for (mi = 0; mi < gm.n; mi++) {
      int hot = (mi == MENU_CFG && c_cfg && *c_cfg == 1) || (mi == MENU_SAIR && c_cfg && *c_cfg == 2) ||
                ((int)sys_mx >= gm.x && (int)sys_mx < gm.x + gm.w &&
                 (int)sys_my >= gm.y + mi * gm.item_h &&
                 (int)sys_my < gm.y + (mi + 1) * gm.item_h);
      menu_row(gm.x + 1, gm.y + 2 + mi * gm.item_h, gm.w - 2, gm.item_h - 2,
               menu_labels[mi], hot, mi == MENU_CFG || mi == MENU_SAIR, c_win, c_title, c_white, c_black, c_scale);
    }
    menu_frame(gm.x, gm.y, gm.w, gm.h, c_black);
  }
  if (c_cfg && *c_cfg == 2) {
    int si = sair_item(&gm, (int)sys_mx, (int)sys_my);
    menu_panel(gm.sair_x, gm.sair_y, gm.sair_w, gm.sair_h);
    for (mi = 0; mi < SAIR_N; mi++)
      menu_row(gm.sair_x + 1, gm.sair_y + 2 + mi * gm.item_h, gm.sair_w - 2, gm.item_h - 2,
               sair_labels[mi], si == mi, 0, c_win, c_title, c_white, c_black, c_scale);
    menu_frame(gm.sair_x, gm.sair_y, gm.sair_w, gm.sair_h, c_black);
  }
  if (c_cfg && *c_cfg == 1) {
    int tela_hot = (c_tela && *c_tela) ||
                   wm_pt((int)sys_mx, (int)sys_my, gm.sub_x, gm.sub_y, gm.sub_w, gm.item_h);
    int font_hot = wm_pt((int)sys_mx, (int)sys_my, gm.sub_x, gm.sub_y + gm.item_h,
                         gm.sub_w, gm.item_h);
    int adv_hot = wm_pt((int)sys_mx, (int)sys_my, gm.sub_x, gm.sub_y + 2 * gm.item_h,
                        gm.sub_w, gm.item_h);
    int design_hot = wm_pt((int)sys_mx, (int)sys_my, gm.sub_x,
                           gm.sub_y + 3 * gm.item_h, gm.sub_w, gm.item_h);
    int menu_hot = wm_pt((int)sys_mx, (int)sys_my, gm.sub_x,
                         gm.sub_y + 4 * gm.item_h, gm.sub_w, gm.item_h);
    int lx_hot = wm_pt((int)sys_mx, (int)sys_my, gm.sub_x,
                       gm.sub_y + 5 * gm.item_h, gm.sub_w, gm.item_h);
    int th_hot = wm_pt((int)sys_mx, (int)sys_my, gm.sub_x,
                       gm.sub_y + 6 * gm.item_h, gm.sub_w, gm.item_h);
    menu_panel(gm.sub_x, gm.sub_y, gm.sub_w, gm.sub_h);
    menu_row(gm.sub_x + 1, gm.sub_y + 2, gm.sub_w - 2, gm.item_h - 2,
             "Tela", tela_hot, 1, c_win, c_title, c_white, c_black, c_scale);
    menu_row(gm.sub_x + 1, gm.sub_y + 2 + gm.item_h, gm.sub_w - 2, gm.item_h - 2,
             "Fontes", font_hot, 0, c_win, c_title, c_white, c_black, c_scale);
    menu_row(gm.sub_x + 1, gm.sub_y + 2 + 2 * gm.item_h, gm.sub_w - 2, gm.item_h - 2,
             "Fontes avancadas", adv_hot, 0, c_win, c_title, c_white, c_black, c_scale);
    menu_row(gm.sub_x + 1, gm.sub_y + 2 + 3 * gm.item_h, gm.sub_w - 2, gm.item_h - 2,
             "Design", design_hot, 0, c_win, c_title, c_white, c_black, c_scale);
    menu_row(gm.sub_x + 1, gm.sub_y + 2 + 4 * gm.item_h, gm.sub_w - 2, gm.item_h - 2,
             "Menu", menu_hot, 0, c_win, c_title, c_white, c_black, c_scale);
    menu_row(gm.sub_x + 1, gm.sub_y + 2 + 5 * gm.item_h, gm.sub_w - 2, gm.item_h - 2,
             "Abrir com", lx_hot, 0, c_win, c_title, c_white, c_black, c_scale);
    menu_row(gm.sub_x + 1, gm.sub_y + 2 + 6 * gm.item_h, gm.sub_w - 2, gm.item_h - 2,
             "Temas", th_hot, 0, c_win, c_title, c_white, c_black, c_scale);
    menu_frame(gm.sub_x, gm.sub_y, gm.sub_w, gm.sub_h, c_black);
  }
  if (c_cfg && *c_cfg == 1 && c_tela && *c_tela) {
    menu_panel(gm.mode_x, gm.mode_y, gm.mode_w, gm.mode_h);
    for (mi = 0; mi < DISP_N; mi++) {
      int mode = mi - 1;
      int hot = (int)sys_mx >= gm.mode_x && (int)sys_mx < gm.mode_x + gm.mode_w &&
                (int)sys_my >= gm.mode_y + 2 + mi * c_item_h &&
                (int)sys_my < gm.mode_y + 2 + (mi + 1) * c_item_h;
      int on = mi == 0 ? gfx_mode_sel < 0
                       : ((uint32_t)gfx_w == gfx_mode_w[mode] &&
                          (uint32_t)gfx_h == gfx_mode_h[mode]);
      menu_row(gm.mode_x + 1, gm.mode_y + 2 + mi * c_item_h, gm.mode_w - 2, c_item_h,
               mi == 0 ? "Padrao" : gfx_mode_name[mode], hot, 0,
               c_win, c_title, c_white, c_black, c_scale);
      if (on)
        draw_string_scaled(gm.mode_x + gm.mode_w - FONT_W * c_scale - 6,
                           gm.mode_y + 2 + mi * c_item_h +
                           (c_item_h - ch) / 2,
                           "*", hot ? c_white : c_black, hot ? c_title : c_win, c_scale);
    }
    menu_frame(gm.mode_x, gm.mode_y, gm.mode_w, gm.mode_h, c_black);
  }
}

static void host_open_advanced(struct wm_win* wins, int* focus, int big) {
  char exe[48];
  if (gui_raise_title("Fontes avancadas")) return;
  if (!desk_find("D:\\SODOS\\FONTADV.EXE", exe, (int)sizeof(exe)))
    wm_copy_str(exe, (int)sizeof(exe), "D:\\SODOS\\FONTADV.EXE");
  wm_exec(wins, focus, big, exe);
}

static void host_open_design(struct wm_win* wins, int* focus, int big) {
  char exe[48];
  if (gui_raise_title("Configurar tela")) return;
  if (!desk_find("D:\\SODOS\\VIDEOCFG.EXE", exe, (int)sizeof(exe)) &&
      !desk_find("D:\\VIDEOCFG.EXE", exe, (int)sizeof(exe)))
    wm_copy_str(exe, (int)sizeof(exe), "D:\\SODOS\\VIDEOCFG.EXE");
  wm_exec(wins, focus, big, exe);
}

static void host_open_ai(struct wm_win* wins, int* focus, int big) {
  char exe[48];
  if (gui_raise_title("SODOS IA")) return;
  if (!desk_find("D:\\SODOS\\AIPANEL.EXE", exe, (int)sizeof(exe)) &&
      !desk_find("D:\\AIPANEL.EXE", exe, (int)sizeof(exe)))
    wm_copy_str(exe, (int)sizeof(exe), "D:\\SODOS\\AIPANEL.EXE");
  wm_exec(wins, focus, big, exe);
}

static void host_open_menu_cfg(struct wm_win* wins, int* focus, int big) {
  char exe[48];
  if (gui_raise_title("Menu")) return;
  if (!desk_find("D:\\SODOS\\MENUCFG.EXE", exe, (int)sizeof(exe)) &&
      !desk_find("D:\\MENUCFG.EXE", exe, (int)sizeof(exe)))
    wm_copy_str(exe, (int)sizeof(exe), "D:\\SODOS\\MENUCFG.EXE");
  wm_exec(wins, focus, big, exe);
}

/* Gerenciador > Arquivo > Gerenciador de programas: TASKMGR.EXE. */
static void host_open_taskmgr(struct wm_win* wins, int* focus, int big) {
  char exe[48];
  if (gui_raise_title("Gerenciador de Processos")) return;
  if (!desk_find("D:\\SODOS\\TASKMGR.EXE", exe, (int)sizeof(exe)) &&
      !desk_find("D:\\TASKMGR.EXE", exe, (int)sizeof(exe)))
    wm_copy_str(exe, (int)sizeof(exe), "D:\\TASKMGR.EXE");
  wm_exec(wins, focus, big, exe);
}

/* Gerenciador > Arquivo > Analisador de arena baixa: MEMAVISO.EXE, o mesmo
 * aviso que o mem_aviso_service abre sozinho. Os titulos vem em CP850. */
static void host_open_memaviso(struct wm_win* wins, int* focus, int big) {
  char exe[48];
  if (gui_raise_title("Analisador de Mem\xa2ria") ||
      gui_raise_title("Analisador de Mem\xa2ria - Pouca mem\xa2ria") ||
      gui_raise_title("Pouca mem\xa2ria") || ma_rodando())
    return;
  if (!desk_find("D:\\SODOS\\MEMAVISO.EXE", exe, (int)sizeof(exe)) &&
      !desk_find("D:\\MEMAVISO.EXE", exe, (int)sizeof(exe)))
    wm_copy_str(exe, (int)sizeof(exe), "D:\\SODOS\\MEMAVISO.EXE");
  wm_exec(wins, focus, big, exe);
}

/* Iniciar > Configuracoes > Abrir com: LINKEXT.EXE (associacoes). */
static void host_open_linkext(struct wm_win* wins, int* focus, int big) {
  char exe[48];
  if (gui_raise_title("Abrir com")) return;
  if (!desk_find("D:\\SODOS\\LINKEXT.EXE", exe, (int)sizeof(exe)))
    wm_copy_str(exe, (int)sizeof(exe), "D:\\SODOS\\LINKEXT.EXE");
  wm_exec(wins, focus, big, exe);
}

/* Iniciar > Configuracoes > Temas: TEMAS.EXE (\SODOS\ICONS\<tema>). */
static void host_open_temas(struct wm_win* wins, int* focus, int big) {
  char exe[48];
  if (gui_raise_title("Temas")) return;
  if (!desk_find("D:\\SODOS\\TEMAS.EXE", exe, (int)sizeof(exe)))
    wm_copy_str(exe, (int)sizeof(exe), "D:\\SODOS\\TEMAS.EXE");
  wm_exec(wins, focus, big, exe);
}

/* Botao SODOS/Iniciar: com [Launcher] Enabled=1, abre o menu externo no
 * lugar do menu do WIN. 1 = o clique foi do launcher (nao abrir o menu do
 * WIN); 0 = use o menu interno. */
static int launcher_botao(struct wm_win* wins, int* focus, int big) {
  char exe[300];
  int g;
  uint32_t now;
  lcfg_load();
  g = la_gid();
  if (!LC.enabled) {
    if (g >= 0) {
      gq_push(&gwins[g], GUI_EV_CLOSE, 0, 0, 0);
      win_api_dirty = 1;
    }
    return 0;
  }
  if (g >= 0) {                 /* o menu esta aberto: o botao fecha */
    gq_push(&gwins[g], GUI_EV_CLOSE, 0, 0, 0);
    win_api_dirty = 1;
    return 1;
  }
  if (la_res_alive()) {         /* residente em cache: acorda a mesma instancia */
    la_seq++;
    win_api_dirty = 1;
    return 1;
  }
  now = (uint32_t)irq_ticks();
  if (la_pedido_at && (uint32_t)(now - la_pedido_at) < 3000u) return 1;
  if (!desk_find(LC.exe, exe, (int)sizeof(exe))) {
    serial_puts("[visual] Launcher: executavel nao encontrado: ");
    serial_puts(LC.exe);
    serial_puts("\n");
    app_status_set("LAUNCHER.EXE nao encontrado");
    return 0;
  }
  la_seq++;
  la_pedido_at = now ? now : 1u;
  serial_puts("[visual] Launcher: abrindo ");
  serial_puts(exe);
  serial_puts("\n");
  wm_exec(wins, focus, big, exe);
  win_api_dirty = 1;
  return 1;
}

/* Pedido do LINKEXT.DLL (win_launch_arg): programa com o arquivo, ou um dos
 * visores do proprio WIN (@NOTEPAD, @IMAGEM, @VIDEO). */
static void wm_open_with(struct wm_win* wins, int* focus, int big, const char* exe,
                         const char* file) {
  if (exe[0] == '@') {
    const char* k = exe + 1;
    if ((k[0] == 'I' || k[0] == 'i') && (k[1] == 'M' || k[1] == 'm')) {
      wm_open_image(wins, focus, big, file);
    } else if ((k[0] == 'V' || k[0] == 'v') && (k[1] == 'I' || k[1] == 'i')) {
      wm_open_video(wins, focus, big, file);
    } else if ((k[0] == 'E' || k[0] == 'e') && (k[1] == 'X' || k[1] == 'x')) {
      /* @EXPLORER (win_open_doc sem programa): EXPLORER /A arquivo */
      char ex[48];
      char* argv[4];
      if (!desk_find("D:\\EXPLORER.EXE", ex, (int)sizeof(ex)) || file_size(ex) <= 0) {
        app_status_set("EXPLORER.EXE nao encontrado");
        return;
      }
      argv[0] = ex;
      argv[1] = (char*)"/A";
      argv[2] = (char*)file;
      argv[3] = 0;
      wm_exec_sox(wins, focus, big, ex, app_win, 3, argv);
    } else {
      wm_open_notepad_file(wins, focus, big, file);
    }
    return;
  }
  wm_exec_arg(wins, focus, big, exe, file);
}

static int chrome_in_browser(int x, int y) {
  return gui.open && x >= gui.ox && y >= gui.oy &&
         x < gui.ox + gui.cw && y < gui.oy + gui.title_h + gui.ch;
}

/* 0 = o navegador trata o clique. 1 = o desktop consumiu. 2 = fechar o .EXE. */
static int chrome_on_click(int x, int y) {
  struct start_menu gm;
  int w = (int)gfx_w;
  int h = (int)gfx_h;
  if (!c_wins || !chrome_menu || !c_focus) return 0;
  start_menu_geom(&gm, w, h, c_bar_h, c_menu_w, c_item_h, c_scale);
  if (*chrome_menu && c_tela && *c_tela &&
      wm_pt(x, y, gm.mode_x, gm.mode_y, gm.mode_w, gm.mode_h)) {
    int item = (y - (gm.mode_y + 2)) / c_item_h;
    if (item >= 0 && item < DISP_N && gfx_mode_pick(item - 1)) {
      serial_puts("[visual] tela ");
      serial_puts(item == 0 ? "padrao" : gfx_mode_name[item - 1]);
      serial_puts("\n");
      chrome_leave = 2;
      return 2;
    }
    return 1;
  }
  if (*chrome_menu && c_cfg && *c_cfg == 2 && sair_item(&gm, x, y) >= 0) {
    int item = sair_item(&gm, x, y);
    *chrome_menu = 0;
    *c_cfg = 0;
    *c_tela = 0;
    if (item == 0) {
      serial_puts("[visual] Sair (menu)\n");
      chrome_leave = 1;
      return 2;
    }
    sair_maquina(item);
    return 1;
  }
  if (*chrome_menu && c_cfg && *c_cfg == 1 &&
      wm_pt(x, y, gm.sub_x, gm.sub_y, gm.sub_w, gm.sub_h)) {
    int item = (y - gm.sub_y) / c_item_h;
    if (item <= 0) {
      *c_tela = 1;
    } else if (item == 1) {
      *chrome_menu = 0;
      *c_cfg = 0;
      *c_tela = 0;
      wm_open_fonts(c_wins, c_focus, c_big);
    } else if (item == 2) {
      *chrome_menu = 0;
      *c_cfg = 0;
      *c_tela = 0;
      host_open_advanced(c_wins, c_focus, c_big);
    } else if (item == 3) {
      *chrome_menu = 0;
      *c_cfg = 0;
      *c_tela = 0;
      host_open_design(c_wins, c_focus, c_big);
    } else if (item == 4) {
      *chrome_menu = 0;
      *c_cfg = 0;
      *c_tela = 0;
      host_open_menu_cfg(c_wins, c_focus, c_big);
    } else if (item == 5) {
      *chrome_menu = 0;
      *c_cfg = 0;
      *c_tela = 0;
      host_open_linkext(c_wins, c_focus, c_big);
    } else {
      *chrome_menu = 0;
      *c_cfg = 0;
      *c_tela = 0;
      host_open_temas(c_wins, c_focus, c_big);
    }
    return 1;
  }
  if (*chrome_menu && wm_pt(x, y, gm.x, gm.y, gm.w, gm.h)) {
    int item = (y - gm.y) / c_item_h;
    if (item == MENU_CFG) {
      *c_cfg = 1;
      *c_tela = 0;
    } else if (item >= MENU_SAIR) {
      *c_cfg = 2;   /* submenu: Fechar ambiente, Reiniciar, Desligar */
      *c_tela = 0;
    } else {
      *chrome_menu = 0;
      *c_cfg = 0;
      *c_tela = 0;
      if (item <= 0) wm_open_notepad(c_wins, c_focus, c_big);
      else if (item == 1) wm_open_mgr(c_wins, c_focus, c_big);
      else if (item == 2) wm_open_explorer(c_wins, c_focus, c_big);
      else if (item == 4) wm_open_browser(c_wins, c_focus, c_big);
      else if (item == 5) wm_open_command(c_wins, c_focus, c_big);
    }
    return 1;
  }
  if (!fs_ativa() && wm_pt(x, y, ui_logo_x(w, c_start_w), h - c_bar_h + 2, c_start_w, c_bar_h - 4)) {
    *chrome_menu = !*chrome_menu;
    *c_cfg = 0;
    *c_tela = 0;
    return 1;
  }
  if (!*chrome_menu && !tb_direito && (av_barra_clique(x, y) || bx_barra_clique(x, y))) return 1;
  if (!*chrome_menu && bj_clique(x, y, tb_direito ? 2 : 1)) return 1;
  if (!*chrome_menu && tb_clique(x, y)) return 1;
  if (*chrome_menu) {
    *chrome_menu = 0;
    *c_cfg = 0;
    *c_tela = 0;
    return 1;
  }
  if (z_empty(c_wins, x, y)) {
    if (wm_pt(x, y, 12, c_icon4_y, c_icon, c_icon)) {
      desk_mark_item(DESK_MARK_FIXED + 3);
      wm_open_command(c_wins, c_focus, c_big);
      return 1;
    }
    if (wm_pt(x, y, 12, c_icon3_y, c_icon, c_icon)) {
      desk_mark_item(DESK_MARK_FIXED + 2);
      wm_open_browser(c_wins, c_focus, c_big);
      return 1;
    }
    if (wm_pt(x, y, 12, c_icon2_y, c_icon, c_icon)) {
      desk_mark_item(DESK_MARK_FIXED + 1);
      wm_open_notepad(c_wins, c_focus, c_big);
      return 1;
    }
    if (wm_pt(x, y, 12, 12, c_icon, c_icon)) {
      desk_mark_item(DESK_MARK_FIXED + 0);
      wm_open_mgr(c_wins, c_focus, c_big);
      return 1;
    }
  }
  if (!chrome_in_browser(x, y)) return 1;
  return 0;
}

static int wm_no_partial; /* menu ou dialogo aberto: ficam sobre a janela */

/* Refaz so a janela w e o que esta na frente dela, e copia so esse retangulo
 * para a pagina visivel. 0: nao da, precisa do quadro inteiro. O quadro de tras
 * fica com o retangulo novo, sem problema: o proximo quadro inteiro refaz tudo. */
static int wm_present_win(struct wm_win* w) {
  int x0 = w->x, y0 = w->y, x1 = w->x + w->w, y1 = w->y + w->h;
  int over, r, rcm;
  if (w->min) return 1;   /* minimizada: nada aparece */
  if (!gfx_bochs || !c_wins || wm_no_partial || dc.on || dc.capture) return 0;
  if (!gfx_dbuf && !gfx_back) return 0;
  if (chrome_menu && *chrome_menu) return 0;
  /* Fora da area livre (sobre a barra de tarefas, por exemplo). */
  if (x0 < 0 || y0 < 0 || x1 > (int)gfx_w || y1 > (int)gfx_h - c_bar_h) return 0;
  if (bx_cobre(w->z, x0, y0, w->w, w->h)) return 0;   /* sob o vidro de uma BOX */
  for (r = 0;; r++) {   /* com a seta de uma BOX em cima: so o quadro inteiro a pinta */
    int sx, sy, sw, sh, v = bv_seta_vista(r, &sx, &sy, &sw, &sh);
    if (v < 0) break;
    if (v && sx < x1 && sx + sw > x0 && sy < y1 && sy + sh > y0) return 0;
  }
  /* Seta da RIT: fica na tela enquanto a janela e pintada no back buffer, e a
   * copia a compoe (rc_copy_rect). Tirar antes fazia a seta sumir durante a
   * pintura inteira: piscava a cada tecla no Command. */
  rcm = rit_run && rc_copy_ok();
  over = !rcm && cursor_saved && old_mx < x1 && old_mx + cur_bw > x0 &&
         old_my < y1 && old_my + cur_bh > y0;
  if (over) cursor_restore();
  /* Titulo translucido: o retangulo refeito nao tem o fundo de baixo, entao a
   * barra misturaria de novo sobre ela mesma e ficaria mais opaca a cada
   * redesenho. So o corpo da janela e copiado; a barra fica como estava. */
  if (ui_th.title_alpha && gfx_bochs && c_title_h > 0 && c_title_h < w->h) {
    y0 += c_title_h;
    paint_body = 1;
  }
  gfx_frame_begin();
  paint_only = 1;
  paint_z = w->z;
  paint_x = x0;
  paint_y = y0;
  paint_w = w->w;
  paint_h = y1 - y0;
  paint_stacked(c_wins, c_title_h, c_scale, c_win, c_title, c_white, c_black, c_btn, c_inactive);
  paint_only = 0;
  paint_body = 0;
  if (rcm) {
    uint64_t f = rc_take();
    if (rc_copy_ok()) {
      rc_copy_rect(x0, y0, x1, y1);
      rcm = 2;
    }
    rc_drop(f);
  }
  if (rcm != 2)
    for (r = y0; r < y1; r++)
      dc_copy((volatile uint32_t*)(gfx_lfb + ((uint32_t)r + gfx_front_y) * gfx_pitch_bytes + (uint32_t)x0 * 4u),
              (const volatile uint32_t*)gfx_at(x0, r), (uint32_t)(x1 - x0));
  gfx_offscreen = 0;
  gfx_draw_y0 = gfx_front_y;
  if (over) cursor_redraw_at(old_mx, old_my, sys_cursor_col());
  return 1;
}

static int cons_present(struct cmd_con* c) {
  int i;
  for (i = 0; c_wins && i < WM_MAX; i++)
    if (c_wins[i].used && c_wins[i].kind == WM_KIND_CMD && c_wins[i].st == (struct app_state*)c)
      return wm_present_win(&c_wins[i]);
  return 0;
}

static void cons_redraw(void) {
  if (!c_wins || cons_painting) return;
  cons_painting = 1;
  if (!cons_cap || !cons_present(cons_cap)) {
    gfx_frame_begin();
    cursor_saved = 0;
    chrome_paint_under();
    chrome_paint_over();
    cursor_redraw_at((int)sys_mx, (int)sys_my, sys_cursor_col());
    gfx_frame_end();
  }
  cons_painting = 0;
}

static void chrome_bind(struct wm_win* wins, int* focus, int* menu, int* cfg, int* tela,
                        int big, int scale, int bar_h, int title_h, int start_w,
                        int menu_w, int item_h, int icon, int icon2, int icon3, int icon4,
                        uint32_t desk, uint32_t win, uint32_t title, uint32_t bar,
                        uint32_t white, uint32_t black, uint32_t btn, uint32_t inactive) {
  c_wins = wins;
  c_focus = focus;
  chrome_menu = menu;
  c_cfg = cfg;
  c_tela = tela;
  c_big = big;
  c_scale = scale;
  c_bar_h = bar_h;
  c_title_h = title_h;
  c_start_w = start_w;
  c_menu_w = menu_w;
  c_item_h = item_h;
  c_icon = icon;
  c_icon2_y = icon2;
  c_icon3_y = icon3;
  c_icon4_y = icon4;
  c_desk = desk;
  c_win = win;
  c_title = title;
  c_bar = bar;
  c_white = white;
  c_black = black;
  c_btn = btn;
  c_inactive = inactive;
  chrome_under = chrome_paint_under;
  chrome_over = chrome_paint_over;
  chrome_click = chrome_on_click;
  cons_paint = cons_redraw;
  host_on = 1;
  gui_session(1);
  sched_set_idle(0);
}

/* 0 = voltar ao DOS. 1 = aplicar outra resolucao e redesenhar o desktop. */
/* Ctrl+F1..F12 no WIN: a tela volta ao modo texto da tela do SO pedida.
 * O WIN fica parado ate alguem voltar a ele (Ctrl+F7); ai o modo grafico
 * e reprogramado e o quadro inteiro e desenhado de novo. */
static void win_vt_away(int to) {
  serial_puts("[visual] WIN sai para a tela de texto\n");
  cursor_restore();
  gfx_live = 0;
  gpu_suspend();
  gfx_tela_uma();
  if (gfx_gop) {
    fbcon_suspend(0);
  } else {
    if (gfx_bochs) {
      bochs_vbe_write(VBE_DISPI_INDEX_X_OFFSET, 0);
      bochs_vbe_write(VBE_DISPI_INDEX_Y_OFFSET, 0);
      bochs_vbe_write(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_DISABLED);
    }
    vga_mode_text();
    vga_dac_restore_std16();
  }

  vt_select(to);

  serial_puts("[visual] WIN volta a tela\n");
  if (gfx_gop) {
    fbcon_suspend(1);
    gfx_gpu_try();
  } else if (gfx_bochs) {
    if (!bochs_program((uint16_t)gfx_w, (uint16_t)gfx_h))
      serial_puts("[visual] modo grafico nao voltou\n");
    gfx_buf_init();
    gfx_gpu_try();
  } else {
    vga_mode13h();
    set_palette_color(0, 0, 0, 0);
    set_palette_color(1, 0, 0, 42);
    set_palette_color(2, 0, 42, 0);
    set_palette_color(3, 0, 32, 32);
    set_palette_color(7, 42, 42, 42);
    set_palette_color(8, 21, 21, 21);
    set_palette_color(14, 63, 63, 0);
    set_palette_color(15, 63, 63, 63);
  }
  gfx_live = 1;
  cursor_saved = 0;
  win_api_dirty = 1;
}

/* Ctrl+Alt+Del com o WIN preso (hang.c, pelo IRQ0 da CPU0): o mesmo caminho
 * do Ctrl+F1, so que de onde o WIN parou. Quando alguem voltar ao WIN
 * (Ctrl+F7) o laco dele redesenha tudo (win_rescued). */
static volatile int win_rescued;
void win_rescue_vt(int to) {
  serial_puts("[visual] Ctrl+Alt+Del: WIN sai a forca para a tela de texto\n");
  win_vt_away(to);
  win_rescued = 1;
}

/* Fim do WIN (Esc, menu Sair ou Ctrl+Backspace): desfaz o ambiente grafico e
 * devolve a memoria. As janelas, as tarefas, o papel de parede, o driver da
 * placa e os buffers do desktop saem agora; a tarefa do WIN em vt.c fica
 * marcada como fechada e o Ctrl+F7 cria outra. */
static void win_session_free(struct wm_win* wins) {
  int i;
  if (wins) {
    for (i = 0; i < WM_MAX; i++) {
      if (!wins[i].used) continue;
      task_forget_win(&wins[i]);   /* ninguem mais aponta para esta janela */
    }
  }
  chrome_unbind();   /* fecha janelas canvas e encerra as tarefas */
  if (wins) {
    for (i = 0; i < WM_MAX; i++) {
      if (wins[i].st) kfree(wins[i].st);
      wins[i].st = 0;
      wins[i].used = 0;
    }
  }
  desk_free();
  if (desk_wall) {
    ufree(desk_wall);
    desk_wall = 0;
  }
  /* As tabelas do desktop sao pequenas, mas tambem sao do ambiente grafico. */
  if (gwins) {
    kfree(gwins);
    gwins = 0;
  }
  if (gtasks) {
    kfree(gtasks);
    gtasks = 0;
  }
  run_out = 0;
  cons_cap = 0;
  app_win = 0;
  gui_focus = -1;
  win_api_dirty = 1;
}

int win_was_rescued(void) { return win_rescued; }

