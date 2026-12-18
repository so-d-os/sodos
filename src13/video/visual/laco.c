/* visual/laco.c - o laco do WIN (win_wm_run_u).
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
static int win_wm_run_u(void) {
  /* estatico: com WM_MAX 64 sao ~4,6 KB, demais para a pilha do WIN; o laco
   * abaixo zera as vagas a cada vez que o WIN abre (so existe um WIN) */
  static struct wm_win wins[WM_MAX];
  int focus = 0;
  int menu_open = 0;
  int menu_cfg = 0;
  int menu_tela = 0;
  int drag = -1;
  int drag_mode = 0;
  int drag_ox = 0;
  int drag_oy = 0;
  int prev_left = 0;
  int prev_right = 0;
  int sel_drag = -1; /* Bloco de notas ou Command em que o botao marca texto */
  int pop_open = 0;
  int pop_x = 0;
  int pop_y = 0;
  int pop_hot = 0;
  int menu_row_hot = -1; /* linha do menu Iniciar sob o mouse (ver menu_hover_row) */
  int shift_on = 0;
  int kbd_e0 = 0;
  int draw_skip = 0;
  int pkt_idx = 0;
  uint32_t in_ms = 0;   /* ultimo evento de entrada */
  uint32_t pump_ms = 0; /* ultima vez que um programa ganhou a CPU */
  uint8_t packet[3];
  int32_t mx;
  int32_t my;
  int w = (int)gfx_w;
  int h = (int)gfx_h;
  int big = (h >= 400);
  int scale = big ? 2 : 1;
  int ch = (vga_bios_font_ok ? FONT_H : 8) * scale;
  int bar_h = ch + (big ? 8 : 2);
  int title_h = ch + (big ? 4 : 2);
  int start_w = (big ? 7 : 4) * FONT_W * scale + (big ? 16 : 8);
  int menu_w = 14 * FONT_W * scale + FONT_W * scale + 20;
  int menu_item_h = ch + (big ? 8 : 4);
  int icon = big ? gfx_sx(ui_th.icon_px) : 14;
  int icon_gap = big ? gfx_sy(36) : 18;
  int icon2_y = 12 + icon + icon_gap;
  int icon3_y = icon2_y + icon + icon_gap;
  int icon4_y = icon3_y + icon + icon_gap;
  uint32_t col_desk, col_win, col_title, col_bar, col_white, col_black, col_btn, col_cursor, col_inactive;
  uint32_t th_gen_seen;
  int need_draw = 1;
  int i;
  int desk_i;

  if (!gfx_bochs) {
    set_palette_color(3, 0, 32, 32);
    set_palette_color(7, 42, 42, 42);
    set_palette_color(8, 21, 21, 21);
    col_desk = 3u;
    col_win = 7u;
    col_title = 1u;
    col_bar = 8u;
    col_white = 15u;
    col_black = 0u;
    col_btn = 7u;
    col_cursor = sys_cursor_col();
    col_inactive = 8u;
  } else {
    col_desk = PIXA(0, 128, 128);
    col_win = PIXA(192, 192, 192);
    col_title = PIXA(0, 0, 128);
    col_bar = PIXA(128, 128, 128);
    col_white = PIXA(255, 255, 255);
    col_black = PIXA(0, 0, 0);
    col_btn = PIXA(192, 192, 192);
    col_cursor = sys_cursor_col();
    col_inactive = PIXA(128, 128, 128);
  }

  for (i = 0; i < WM_MAX; i++) {
    wins[i].used = 0;
    wins[i].st = 0;
    wins[i].z = 0;
    wins[i].min = 0;
  }
  mn.pede = 0;   /* pedido de minimizar de uma sessao anterior do WIN */
  mn.n = 0;
  note_dlg = 0;
  note_file_menu = 0;
  mgr_menu = 0;
  note_dlg_len = 0;
  note_dlg_caret = 0;
  note_dlg_sel = 0;
  note_dlg_name[0] = '\0';
  note_dlg_drive = 'C';
  wm_open_mgr(wins, &focus, big);

  sys_mouse_init();
  mx = sys_mx;
  my = sys_my;
  irq_set_tick_hook(gui_preempt_tick);
  desk_load();
  bx_inicio();
  wf_init(scale);   /* fonte TrueType dos titulos e rotulos (ou fica a de bitmap) */
  chrome_leave = 0;
  gui_ensure();
  chrome_bind(wins, &focus, &menu_open, &menu_cfg, &menu_tela, big, scale, bar_h, title_h,
              start_w, menu_w, menu_item_h, icon, icon2_y, icon3_y, icon4_y,
              col_desk, col_win, col_title, col_bar, col_white, col_black, col_btn, col_inactive);

  th_gen_seen = ui_th.gen;
  for (;;) {
    uint8_t data = 0;

    kt_bkl_breathe();
    if (win_rescued) {   /* voltou de um Ctrl+Alt+Del (win_rescue_vt) */
      win_rescued = 0;
      pkt_idx = 0;
      shift_on = 0;
      need_draw = 1;
    }
    if (th_gen_seen != ui_th.gen) {
      /* tema novo (TEMAS.EXE): tamanho dos icones do desktop pode mudar */
      th_gen_seen = ui_th.gen;
      icon = big ? gfx_sx(ui_th.icon_px) : 14;
      icon2_y = 12 + icon + icon_gap;
      icon3_y = icon2_y + icon + icon_gap;
      icon4_y = icon3_y + icon + icon_gap;
      chrome_bind(wins, &focus, &menu_open, &menu_cfg, &menu_tela, big, scale, bar_h, title_h,
                  start_w, menu_w, menu_item_h, icon, icon2_y, icon3_y, icon4_y, col_desk,
                  col_win, col_title, col_bar, col_white, col_black, col_btn, col_inactive);
      need_draw = 1;
    }   /* threads de programas esperando o kernel */
    if (gui_stole) {
      focus = -1;
      gui_stole = 0;
      need_draw = 1;
    }
    {
      /* Entrada primeiro: um pacote de mouse sao 3 bytes e cada volta do
       * laco dava uma fatia inteira ao programa (Firefox) antes do proximo
       * byte. Com entrada chegando, so cede a cada 30 ms. */
      uint32_t now = (uint32_t)irq_ticks();
      int pend = pkt_idx > 0 || ps2in_pending() || rq_has() || (now - in_ms) < 3;
      if ((!pend || now - pump_ms >= 30) && task_pick() >= 0) {
        pump_ms = now;
        tasks_pump();
        /* Acordadas por futex (a thread principal do Firefox esperando as
         * threads dela): rodam em seguida, sem esperar um quadro nem a volta
         * inteira do laco, por ate 2 ms. */
        if (!pend) {
          int k;
          for (k = 0; k < 16 && (uint32_t)irq_ticks() - now < 2u && tasks_woken_any(); k++) {
            kt_bkl_breathe();
            tasks_pump();
          }
        }
        prof_pump += (uint32_t)irq_ticks() - now;
      }
    }
    gui_paste_pump();
    gui_max_pump();
    bv_bomba();   /* teclado e mouse das BOX e das areas */
    av_vigia();
    gui_modelo_acima();
    seta_bomba();
    if (win_api_dirty) {
      /* 2: so janelas de programa mudaram; vira need_draw 2 se nada mais pediu */
      need_draw = win_api_dirty == 2 && need_draw != 1 ? 2 : 1;
      win_api_dirty = 0;
    }
    if (chrome_leave) {
      int leave = chrome_leave;
      chrome_leave = 0;
      if (leave == 1) {
        if (focus >= 0 && wins[focus].used && wins[focus].kind == WM_KIND_NOTE && note_dirty)
          note_save();
        win_session_free(wins);
        return 0;
      }
      chrome_unbind();
      desk_free();
      return 1;
    }
    mx = sys_mx;
    my = sys_my;
    winrun_service();
    mem_aviso_service();
    if (lcx()->sair) {
      /* Reiniciar / Desligar / fechar o WIN pedido pelo LAUNCHER.EXE */
      int s = lcx()->sair;
      lcx()->sair = 0;
      if (s == 3) {
        serial_puts("[visual] Sair (launcher)\n");
        win_session_free(wins);
        return 0;
      }
      sair_maquina(s);
    }
    if (launch_pending) {
      launch_pending = 0;
      bv_abre(launch_box, launch_quieto);
      launch_box = 0;
      launch_quieto = 0;
      if (launch_arg[0]) wm_open_with(wins, &focus, big, launch_path, launch_arg);
      else wm_exec(wins, &focus, big, launch_path);
      bv_abriu();
      DV.launch_ok = 0;   /* nao abriu Command nem programa: nao fica para o proximo */
      need_draw = 1;
    } else if (bxr_ativo) {
      bxr_passo();   /* os programas de uma BOX salva */
    }
    killq_service();
    if (run_close_pending) {
      int k;
      run_close_pending = 0;
      for (k = 0; k < WM_MAX; k++) {
        if (!wins[k].used || !wins[k].auto_close) continue;
        task_forget_win(&wins[k]);
        if (wins[k].st) {
          kfree(wins[k].st);
          wins[k].st = 0;
        }
        if (app_win == &wins[k]) app_win = 0;
        wins[k].auto_close = 0;
        wins[k].used = 0;
        if (focus == k) {
          int j;
          focus = -1;
          for (j = 0; j < WM_MAX; j++)
            if (wins[j].used) { focus = j; break; }
        }
      }
      need_draw = 1;
    }
    if (desk_dirty) {
      desk_dirty = 0;
      if (desk_refresh()) need_draw = 1;
    }
    if (ui_ia_launch) {
      ui_ia_launch = 0;
      if (!gui_raise_title("SODOS IA")) {
        autostart_launch = 1;
        host_open_ai(wins, &focus, big);
        autostart_launch = 0;
        need_draw = 1;
      }
    }
    /* Alt+Tab: miniaturas com o quadro de agora, depois o WINTAB.EXE. */
    if (at_req) {
      char exe[48];
      at_req = 0;
      at_snap(wins, title_h, scale, col_win, col_title, col_white, col_black, col_btn,
              col_inactive);
      need_draw = 1;
      if (at_n < 2) {
        at_end();
      } else if (at_res_alive()) {
        at_seq++; /* WINTAB ja na memoria: so acorda */
      } else if (desk_find("D:\\SODOS\\WINTAB.EXE", exe, (int)sizeof(exe))) {
        at_seq++;
        autostart_launch = 1; /* nao conta como abertura do usuario (KILLALL) */
        wm_exec(wins, &focus, big, exe);
        autostart_launch = 0;
      } else {
        /* sem o WINTAB: so passa para a janela de tras */
        at_act = at_list[1].id;
      }
    }
    if (at_act >= 0) {
      int id = at_act;
      at_act = -1;
      if (id >= AT_GUI && id < AT_GUI + GUI_MAX && gwins && gwins[id - AT_GUI].open) {
        gwins[id - AT_GUI].z = ++zseq;
        gwins[id - AT_GUI].min = 0;   /* Alt+Tab tambem traz a minimizada */
        gui_focus = id - AT_GUI;
        focus = -1;
      } else if (id >= 0 && id < WM_MAX && wins[id].used) {
        wm_raise(&wins[id]);
        focus = id;
      }
      at_end();
      need_draw = 1;
    }
    if (at_on && !at_req) {
      /* painel fechado (Esc ou fim do WINTAB), ou o WINTAB nunca abriu */
      if (at_gid >= 0 ? !(gwins && gwins[at_gid].open)
                      : (uint32_t)irq_ticks() - at_t0 > 1500u) {
        at_end();
        need_draw = 1;
      }
    }
    if (mgr_menu) {
      /* o menu do Gerenciador some com a janela, ou quando outra vem para a
       * frente, ou com outro menu aberto */
      int gi = wm_find_kind(wins, WM_KIND_MGR);
      if (gi < 0 || wins[gi].min || focus != gi || gui_focus >= 0 || menu_open || pop_open ||
          note_dlg || note_file_menu) {
        mgr_menu = 0;
        need_draw = 1;
      }
    }
    wm_no_partial = menu_open || pop_open || note_dlg || note_file_menu || mgr_menu || bxm_on();
    wk_vigia();   /* menu da tecla Win aberto e uma janela apareceu: fecha */
    /* Programa do Command passou a usar a tela 80x25: a janela cresce. */
    if (cons_dirty && cons_dirty->tty && cons_dirty->tty->on && cons_dirty->tty->fit) {
      int fi;
      cons_dirty->tty->fit = 0;
      for (fi = 0; fi < WM_MAX; fi++) {
        struct wm_win* fw = &wins[fi];
        int need_w = 80 * FONT_W * scale + 12;
        int need_h = title_h + 25 * glyph_rows() * scale + 6;
        if (!fw->used || fw->kind != WM_KIND_CMD || fw->st != (struct app_state*)cons_dirty) continue;
        if (wm_is_max(fw)) break;
        if (fw->w < need_w) fw->w = need_w;
        if (fw->h < need_h) fw->h = need_h;
        wm_clamp_rect(&fw->x, &fw->y, &fw->w, &fw->h, big);
        if (bx_elo[fi] && bx_elo[fi] <= bx_n) {   /* continua dentro da BOX dele */
          struct bx_jan bj;
          if (bx_janela(fi, wins, &bj)) bx_prende_uma(bx_elo[fi] - 1, &bj);
        }
        need_draw = 1;
        break;
      }
    }
    if (need_draw) {
      cons_dirty = 0; /* o quadro inteiro ja mostra */
    } else if (cons_dirty && !dc.on) {
      struct cmd_con* cd = cons_dirty;
      cons_dirty = 0;
      if (!cons_present(cd)) need_draw = 1;
    }
    /* A janela arrastada sumiu (programa fechou, por exemplo). */
    if ((dc.on || dc.capture) &&
        !(dc.wm >= 0 ? (drag == dc.wm && wins[dc.wm].used)
                     : (g_drag == dc.gw && gwins && gwins[dc.gw].open))) {
      dc_end();
      need_draw = 1;
    }
    /* Com entrada na fila, um quadro agora so mostraria uma posicao velha.
     * O limite garante um quadro mesmo com o mouse sem parar. */
    if ((need_draw || dc.moved) && (ps2in_pending() || rq_has()) && ++draw_skip < 64) {
      /* desenha depois de ler */
    } else if (dc.on) {
      draw_skip = 0;
      if (dc.moved) {
        if (dc.wm >= 0) dc_present(wins[dc.wm].x, wins[dc.wm].y, (int)mx, (int)my);
        else dc_present(gwins[dc.gw].ox, gwins[dc.gw].oy, (int)mx, (int)my);
      }
    } else if (need_draw) {
      uint32_t prof_t0 = (uint32_t)irq_ticks();
      int bar_ty = h - bar_h + (bar_h - ch) / 2;
      struct start_menu gm;
      int mi;
      start_menu_geom(&gm, w, h, bar_h, menu_w, menu_item_h, scale);
      gfx_frame_dmg = need_draw == 2;
      gfx_frame_begin();
      cursor_saved = 0;
      gfx_desk_clear();
      /* BOX sem janela atras: os icones do desktop ficam por cima. As outras
       * saem no paint_stacked, entre as janelas. */
      bx_draw_fundo(scale);
      if (!th_desk_icon("DOS", 12, 12, icon)) fill_rect(12, 12, icon, icon, col_win);
      desk_label(12, icon, 12 + icon + 2, "DOS", desk_mark == DESK_MARK_FIXED + 0, col_white,
                 col_black, scale);
      if (!th_desk_icon("ARQ", 12, icon2_y, icon))
        fill_rect(12, icon2_y, icon, icon, col_title);
      desk_label(12, icon, icon2_y + icon + 2, "ARQ", desk_mark == DESK_MARK_FIXED + 1, col_white,
                 col_black, scale);
      if (!th_desk_icon("WEB", 12, icon3_y, icon))
        draw_nav_icon(12, icon3_y, icon, col_title, col_white);
      desk_label(12, icon, icon3_y + icon + 2, "WEB", desk_mark == DESK_MARK_FIXED + 2, col_white,
                 col_black, scale);
      if (!th_desk_icon("CMD", 12, icon4_y, icon))
        draw_cmd_icon(12, icon4_y, icon, col_white, col_black);
      desk_label(12, icon, icon4_y + icon + 2, "CMD", desk_mark == DESK_MARK_FIXED + 3, col_white,
                 col_black, scale);
      desk_draw(icon, ch, scale, w, h, bar_h, col_desk, col_white, col_black);
      /* J2: com menu, popup, item levado (k_gui_dnd) ou ajuste de tamanho na
       * tela a placa nao copia as janelas com superficie na VRAM (o que esta
       * por cima delas nao entra na conta das partes visiveis). O arraste de
       * janela nao entra: o dc_present passa pelo gfx_gpu_show com a posicao
       * nova, e a janela arrastada sai das partes visiveis pelo z; so a foto
       * dele sai da RAM. Este estado so muda em quadro inteiro, e o arraste
       * rapido nao faz nenhum. */
      sup_estado(menu_open || pop_open || note_dlg || note_file_menu || mgr_menu || bxm_on() || dnd.on ||
                     g_rs >= 0 || bx_modo == 4,
                 fs_ativa() ? h : h - bar_h);
      paint_stacked(wins, title_h, scale, col_win, col_title, col_white, col_black,
                    col_btn, col_inactive);
      bv_setas();
      draw_taskbar(w, h, bar_h, ch, scale, start_w);
      if (gwins && g_rs >= 0) {
        /* contorno do novo tamanho enquanto arrasta o canto */
        uint32_t oc = gui_col(UI_ACCENT);
        fill_rect(g_rs_x, g_rs_y, g_rs_w, 2, oc);
        fill_rect(g_rs_x, g_rs_y + g_rs_h - 2, g_rs_w, 2, oc);
        fill_rect(g_rs_x, g_rs_y, 2, g_rs_h, oc);
        fill_rect(g_rs_x + g_rs_w - 2, g_rs_y, 2, g_rs_h, oc);
      }
      if (bx_modo == 4 && bx_iarr && bx_ic && bx_ip >= 0)
        dnd_desenha(wins, bx_ic[bx_ip].it.path, bx_ic[bx_ip].it.dir, -2, (int)mx, (int)my, icon,
                    ch, scale, w, h, bar_h);
      else if (dnd.on)
        dnd_desenha(wins, dnd.path, dnd.dir, dnd.src, (int)mx, (int)my, icon, ch, scale, w, h,
                    bar_h);
      else if (desk_press >= 0 && desk_press < desk_n && desk_arr &&
               (((int)my >= h - bar_h) || !z_empty(wins, (int)mx, (int)my) ||
                bx_alvo((int)mx, (int)my, 1) >= 0))
        /* icone do desktop sobre uma janela ou a barra: o desenho dele fica
         * atras, entao vai uma copia junto da seta */
        dnd_desenha(wins, desk_items[desk_press].path, desk_items[desk_press].dir, -1, (int)mx,
                    (int)my, icon, ch, scale, w, h, bar_h);
      if (menu_open) {
        menu_panel(gm.x, gm.y, gm.w, gm.h);
        for (mi = 0; mi < gm.n; mi++) {
          int hot = (mi == MENU_CFG && menu_cfg == 1) || (mi == MENU_SAIR && menu_cfg == 2) ||
                    ((int)mx >= gm.x && (int)mx < gm.x + gm.w &&
                     (int)my >= gm.y + mi * gm.item_h &&
                     (int)my < gm.y + (mi + 1) * gm.item_h);
          menu_row(gm.x + 1, gm.y + 2 + mi * gm.item_h, gm.w - 2, gm.item_h - 2,
                   menu_labels[mi], hot, mi == MENU_CFG || mi == MENU_SAIR, col_win, col_title, col_white, col_black,
                   scale);
        }
        menu_frame(gm.x, gm.y, gm.w, gm.h, col_black);
      }
      if (menu_open && menu_cfg == 2) {
        int si = sair_item(&gm, (int)mx, (int)my);
        menu_panel(gm.sair_x, gm.sair_y, gm.sair_w, gm.sair_h);
        for (mi = 0; mi < SAIR_N; mi++)
          menu_row(gm.sair_x + 1, gm.sair_y + 2 + mi * gm.item_h, gm.sair_w - 2, gm.item_h - 2,
                   sair_labels[mi], si == mi, 0, col_win, col_title, col_white, col_black, scale);
        menu_frame(gm.sair_x, gm.sair_y, gm.sair_w, gm.sair_h, col_black);
      }
      if (menu_open && menu_cfg == 1) {
        int tela_hot = menu_tela ||
                       wm_pt((int)mx, (int)my, gm.sub_x, gm.sub_y, gm.sub_w, gm.item_h);
        int font_hot = wm_pt((int)mx, (int)my, gm.sub_x, gm.sub_y + gm.item_h,
                             gm.sub_w, gm.item_h);
        int adv_hot = wm_pt((int)mx, (int)my, gm.sub_x, gm.sub_y + 2 * gm.item_h,
                            gm.sub_w, gm.item_h);
        int design_hot = wm_pt((int)mx, (int)my, gm.sub_x, gm.sub_y + 3 * gm.item_h,
                               gm.sub_w, gm.item_h);
        int menu_hot = wm_pt((int)mx, (int)my, gm.sub_x, gm.sub_y + 4 * gm.item_h,
                             gm.sub_w, gm.item_h);
        int lx_hot = wm_pt((int)mx, (int)my, gm.sub_x, gm.sub_y + 5 * gm.item_h,
                           gm.sub_w, gm.item_h);
        int th_hot = wm_pt((int)mx, (int)my, gm.sub_x, gm.sub_y + 6 * gm.item_h,
                           gm.sub_w, gm.item_h);
        menu_panel(gm.sub_x, gm.sub_y, gm.sub_w, gm.sub_h);
        menu_row(gm.sub_x + 1, gm.sub_y + 2, gm.sub_w - 2, gm.item_h - 2,
                 "Tela", tela_hot, 1, col_win, col_title, col_white, col_black, scale);
        menu_row(gm.sub_x + 1, gm.sub_y + 2 + gm.item_h, gm.sub_w - 2, gm.item_h - 2,
                 "Fontes", font_hot, 0, col_win, col_title, col_white, col_black, scale);
        menu_row(gm.sub_x + 1, gm.sub_y + 2 + 2 * gm.item_h, gm.sub_w - 2, gm.item_h - 2,
                 "Fontes avancadas", adv_hot, 0, col_win, col_title, col_white, col_black, scale);
        menu_row(gm.sub_x + 1, gm.sub_y + 2 + 3 * gm.item_h, gm.sub_w - 2, gm.item_h - 2,
                 "Design", design_hot, 0, col_win, col_title, col_white, col_black, scale);
        menu_row(gm.sub_x + 1, gm.sub_y + 2 + 4 * gm.item_h, gm.sub_w - 2, gm.item_h - 2,
                 "Menu", menu_hot, 0, col_win, col_title, col_white, col_black, scale);
        menu_row(gm.sub_x + 1, gm.sub_y + 2 + 5 * gm.item_h, gm.sub_w - 2, gm.item_h - 2,
                 "Abrir com", lx_hot, 0, col_win, col_title, col_white, col_black, scale);
        menu_row(gm.sub_x + 1, gm.sub_y + 2 + 6 * gm.item_h, gm.sub_w - 2, gm.item_h - 2,
                 "Temas", th_hot, 0, col_win, col_title, col_white, col_black, scale);
        menu_frame(gm.sub_x, gm.sub_y, gm.sub_w, gm.sub_h, col_black);
      }
      if (menu_open && menu_cfg == 1 && menu_tela) {
        menu_panel(gm.mode_x, gm.mode_y, gm.mode_w, gm.mode_h);
        for (mi = 0; mi < DISP_N; mi++) {
          int mode = mi - 1;
          int hot = (int)mx >= gm.mode_x && (int)mx < gm.mode_x + gm.mode_w &&
                    (int)my >= gm.mode_y + 2 + mi * gm.item_h &&
                    (int)my < gm.mode_y + 2 + (mi + 1) * gm.item_h;
          int on = mi == 0 ? gfx_mode_sel < 0
                           : ((uint32_t)gfx_w == gfx_mode_w[mode] &&
                              (uint32_t)gfx_h == gfx_mode_h[mode]);
          menu_row(gm.mode_x + 1, gm.mode_y + 2 + mi * gm.item_h, gm.mode_w - 2, gm.item_h,
                   mi == 0 ? "Padrao" : gfx_mode_name[mode], hot, 0,
                   col_win, col_title, col_white, col_black, scale);
          if (on)
            draw_string_scaled(gm.mode_x + gm.mode_w - FONT_W * scale - 6,
                               gm.mode_y + 2 + mi * gm.item_h +
                               (gm.item_h - (vga_bios_font_ok ? FONT_H : 8) * scale) / 2,
                               "*", hot ? col_white : col_black, hot ? col_title : col_win, scale);
        }
        menu_frame(gm.mode_x, gm.mode_y, gm.mode_w, gm.mode_h, col_black);
      }
      if (mgr_menu) {
        int gi = wm_find_kind(wins, WM_KIND_MGR);
        if (gi >= 0) {
          int fx, fy, fw, fh, ih;
          mgr_menu_rect(&wins[gi], title_h, scale, &fx, &fy, &fw, &fh, &ih);
          menu_panel(fx, fy, fw, fh);
          for (mi = 0; mi < MGR_MENU_N; mi++)
            menu_row(fx + 1, fy + 2 + mi * ih, fw - 2, ih, mgr_menu_item[mi], mgr_menu_hot == mi,
                     0, col_win, col_title, col_white, col_black, scale);
          menu_frame(fx, fy, fw, fh, col_black);
        }
      }
      {
        int ni = wm_find_kind(wins, WM_KIND_NOTE);
        if (ni >= 0 && wins[ni].used && note_file_menu) {
          int fx, fy, fw, fh, ih;
          note_filemenu_rect(&wins[ni], title_h, ch, big, &fx, &fy, &fw, &fh, &ih);
          fill_rect(fx, fy, fw, fh, col_win);
          fill_rect(fx, fy, fw, 1, col_black);
          fill_rect(fx, fy + fh - 1, fw, 1, col_black);
          fill_rect(fx, fy, 1, fh, col_black);
          fill_rect(fx + fw - 1, fy, 1, fh, col_black);
          draw_string_scaled(fx + 8, fy + 2, "Open", col_black, col_win, scale);
          draw_string_scaled(fx + 8, fy + 2 + ih, "Save", col_black, col_win, scale);
          draw_string_scaled(fx + 8, fy + 2 + 2 * ih, "Save as...", col_black, col_win, scale);
          draw_string_scaled(fx + 8, fy + 2 + 3 * ih, "Exit", col_black, col_win, scale);
        }
        if (note_dlg) {
          int dx, dy, dw, dh;
          int ex, ey, ew, eh, btn_y, list_y, li, shown;
          int item_h = ch + (big ? 4 : 2);
          int save_w = 5 * FONT_W * scale + 16;
          int cancel_w = 7 * FONT_W * scale + 12;
          uint32_t col_hi = gfx_bochs ? PIXA(0, 0, 128) : 1u;
          note_dlg_rect(w, h, bar_h, big, &dx, &dy, &dw, &dh);
          note_dlg_edit_geom(dx, dy, dw, dh, ch, scale, &ex, &ey, &ew, &eh, &btn_y);
          fill_rect(dx, dy, dw, dh, col_win);
          fill_rect(dx, dy, dw, title_h, col_title);
          draw_string_scaled(dx + 8, dy + 2,
                             note_dlg == NOTE_DLG_OPEN ? "Open" : "Save as...",
                             col_white, col_title, scale);
          list_y = dy + title_h + 8;
          fill_rect(dx + 8, list_y, dw - 16, ey - list_y - 8, col_white);
          note_list_vis = note_dlg_rows(ey - list_y - 8, item_h);
          note_list_clamp(note_list_vis);
          shown = note_list_n - note_list_off;
          if (shown > note_list_vis) shown = note_list_vis;
          if (shown < 0) shown = 0;
          for (li = 0; li < shown; li++)
            draw_fit(dx + 12, list_y + 4 + li * item_h, dw - 28,
                     note_list[note_list_off + li], col_black, col_white, scale);
          draw_string_scaled(dx + 8, ey + 4, "File name:", col_black, col_win, scale);
          fill_rect(ex - 2, ey - 2, ew + 4, eh + 4, col_black);
          if (note_dlg_sel && note_dlg_len > 0) {
            fill_rect(ex, ey, ew, eh, col_hi);
            draw_fit(ex + 4, ey + 4, ew - 8, note_dlg_name, col_white, col_hi, scale);
          } else {
            fill_rect(ex, ey, ew, eh, col_white);
            draw_fit(ex + 4, ey + 4, ew - 8, note_dlg_name, col_black, col_white, scale);
            fill_rect(ex + 4 + note_dlg_caret * FONT_W * scale, ey + 3, scale > 1 ? 2 : 1, ch, col_black);
          }
          fill_rect(dx + 8, btn_y, save_w, ch + 6, col_btn);
          draw_string_scaled(dx + 12, btn_y + 2,
                             note_dlg == NOTE_DLG_OPEN ? "Open" : "Save",
                             col_black, col_btn, scale);
          fill_rect(dx + dw - cancel_w - 8, btn_y, cancel_w, ch + 6, col_btn);
          draw_string_scaled(dx + dw - cancel_w - 4, btn_y + 2, "Cancel", col_black, col_btn, scale);
        }
      }
      if (pop_open) {
        int px, py, pw, ph;
        pop_geom(pop_x, pop_y, scale, w, h, bar_h, &px, &py, &pw, &ph);
        menu_panel(px, py, pw, ph);
        {
          int ih = (ph - 4) / pop_count(), k;
          for (k = 0; k < pop_count(); k++)
            menu_row(px + 1, py + 2 + k * ih, pw - 2, ih, pop_label(k), pop_hot == k, 0,
                     col_win, col_title, col_white, col_black, scale);
        }
        menu_frame(px, py, pw, ph, col_black);
      }
      if (bxm_on()) bxm_pinta(scale);
      if (dc.capture) {
        /* A janela pode estar meio fora da tela: a foto e tirada com ela
         * toda dentro (sx,sy) e depois dc_place a poe no lugar certo. */
        /* Duas fotos, sobre preto e sobre branco: dao a cor e o alfa. */
        int rx, ry, sx, sy, pass;
        /* vidro fosco: o conteudo comeca abaixo do titulo (gui_blit_win) */
        int gtop = dc.gw >= 0 && gwins[dc.gw].transp == 2 ? gwins[dc.gw].title_h : -1;
        dc_snap_bg();
        if (dc.wm >= 0) {
          rx = wins[dc.wm].x;
          ry = wins[dc.wm].y;
        } else {
          rx = gwins[dc.gw].ox;
          ry = gwins[dc.gw].oy;
        }
        dc_capture_pos(rx, ry, &sx, &sy);
        for (pass = 0; pass < 2; pass++) {
          dc_fill_img(sx, sy, pass);
          if (dc.wm >= 0) {
            wins[dc.wm].x = sx;
            wins[dc.wm].y = sy;
            wm_draw_window(&wins[dc.wm], 1, title_h, scale, col_win, col_title, col_white,
                           col_black, col_btn, col_inactive);
            wins[dc.wm].x = rx;
            wins[dc.wm].y = ry;
          } else {
            gwins[dc.gw].ox = sx;
            gwins[dc.gw].oy = sy;
            gui_draw_frame(&gwins[dc.gw], 1, col_title, col_white, col_black, col_btn,
                           col_inactive);
            gwins[dc.gw].ox = rx;
            gwins[dc.gw].oy = ry;
          }
          dc_snap_win(sx, sy, (int)mx, (int)my, pass, gtop);
        }
        dc_place(rx, ry);
      }
      if (mn.pede) {
        /* minimizar/restaurar: fotos sobre este quadro e a animacao (que
         * apresenta os quadros dela); o proximo quadro inteiro fecha */
        if (mn_fotos(title_h, scale, col_win, col_title, col_white, col_black, col_btn,
                     col_inactive)) {
          mn_toca((int)mx, (int)my, col_cursor);
        } else {
          cursor_redraw_at((int)mx, (int)my, col_cursor);
          gfx_frame_end();
        }
        mn_fim();
      } else {
        if (bx_modo == 1) {
          if (!bx_espera)
            bx_draw_prev(bx_ax, bx_ay, (int)mx, (int)my, scale, gui_col(UI_ACCENT), col_white);
          bx_dica(w, scale, ch, gui_col(UI_ACCENT), col_white);
        }
        cursor_redraw_at((int)mx, (int)my, col_cursor);
        gfx_frame_end();
      }
      prof_draw += (uint32_t)irq_ticks() - prof_t0;
      prof_frames++;
      need_draw = 0;
      draw_skip = 0;
    }

    {
      uint8_t scb = 0;
      int from_abs = 0;
      uint32_t prof_p0 = (uint32_t)irq_ticks();
      int kind;
      if (win_pend) {               /* a letra que sobrou do acento */
        win_syn = win_pend;
        win_pend = 0;
        kbd_e0 = 0;
        data = 0x39;                /* scancode qualquer de caractere */
        goto wm_key;
      }
      kind = input_poll(packet, &pkt_idx, &scb, &from_abs);
      prof_poll += (uint32_t)irq_ticks() - prof_p0;
      if (kind < 0) {
        vt_idle();   /* as telas do DOS ao fundo andam */
        /* Nada a fazer: empresta a CPU0 e o BKL as threads por 1 ms (o tique
         * do PIT acorda). Antes girava aqui com o BKL, e as threads dos
         * programas (o Claude no WINE: ~150) esperavam no bkl_take. */
        if (!need_draw && !win_api_dirty && !tasks_want_cpu()) kt_world_idle(1);
        else __asm__ volatile ("pause");
        continue;
      }
      in_ms = (uint32_t)irq_ticks();
      if (kind == 0) {
        int rf = gui_raw_focus(1);
        /* Janela crua (emulador): o byte vai inteiro, exceto as teclas do SO. */
        if (rf >= 0 && !win_os_key(scb) && !bxm_on()) {
          gq_push(&gwins[rf], GUI_EV_SCAN, 0, 0, scb);
          win_api_dirty = 1;
          continue;
        }
        data = scb;
        goto wm_key;
      }
      {
        int left;
        if (!from_abs)
          sys_mouse_place(mx + (int8_t)packet[1], my - (int8_t)packet[2]);
        mx = sys_mx;
        my = sys_my;
        if (bxm_on()) {   /* menu ou dialogo de uma BOX: o mouse e dele */
          int l = packet[0] & 1, r = (packet[0] >> 1) & 1;
          if (bxm_rato((int)mx, (int)my, l && !prev_left, r && !prev_right, mouse_wheel(), scale,
                       wins))
            need_draw = 1;
          prev_left = l;
          prev_right = r;
          if (!need_draw && !dc.on) cursor_draw((int)mx, (int)my, col_cursor);
          continue;
        }
        {
          int rf = gui_raw_focus(0);
          if (rf >= 0) {
            struct gui_win* g = &gwins[rf];
            int rx = (int)mx - g->ox, ry = (int)my - (g->oy + g->title_h);
            int btn = packet[0] & 7;
            int inside = rx >= 0 && ry >= 0 && rx < g->cw && ry < g->ch;
            if (inside || g->raw_btn) {
              gq_push_move(g, rx, ry, btn);
              win_api_dirty = 1;
            }
            g->raw_btn = btn && (g->raw_btn || inside);
          }
        }
        if (menu_open) {
          struct start_menu gm;
          int cfg = menu_cfg;
          int tela = menu_tela;
          int over_cfg, over_tela, over_font, over_adv, over_modes, over_main, over_sair;
          start_menu_geom(&gm, w, h, bar_h, menu_w, menu_item_h, scale);
          over_cfg = wm_pt((int)mx, (int)my, gm.x, gm.y + MENU_CFG * gm.item_h, gm.w, gm.item_h);
          over_tela = menu_cfg == 1 && wm_pt((int)mx, (int)my, gm.sub_x, gm.sub_y, gm.sub_w, gm.item_h);
          over_font = menu_cfg == 1 && wm_pt((int)mx, (int)my, gm.sub_x, gm.sub_y + gm.item_h,
                                            gm.sub_w, gm.item_h);
          over_adv = menu_cfg == 1 && wm_pt((int)mx, (int)my, gm.sub_x, gm.sub_y + 2 * gm.item_h,
                                           gm.sub_w, gm.item_h);
          over_modes = menu_tela && wm_pt((int)mx, (int)my, gm.mode_x, gm.mode_y, gm.mode_w, gm.mode_h);
          over_main = wm_pt((int)mx, (int)my, gm.x, gm.y, gm.w, gm.h);
          /* a linha do Sair, ou o proprio submenu dele ja aberto */
          over_sair = wm_pt((int)mx, (int)my, gm.x, gm.y + MENU_SAIR * gm.item_h, gm.w, gm.item_h) ||
                      (menu_cfg == 2 && sair_item(&gm, (int)mx, (int)my) >= 0);
          if (over_modes || over_tela) {
            cfg = 1;
            tela = 1;
          } else if (over_font || over_adv || over_cfg) {
            cfg = 1;
            tela = 0;
          } else if (over_sair) {
            cfg = 2;
            tela = 0;
          } else if (over_main) {
            cfg = 0;
            tela = 0;
          }
          if (cfg != menu_cfg || tela != menu_tela) {
            menu_cfg = cfg;
            menu_tela = tela;
            need_draw = 1;
          }
          {
            /* O destaque e calculado no desenho a partir do mouse: trocar de
             * linha precisa de um quadro inteiro. Sem isso so um redesenho
             * de janela de programa (need_draw 2, que com driver de placa so
             * mostra o retangulo dela) atualizava, e o menu ficava pela metade. */
            int row = -1;
            if (menu_tela && wm_pt((int)mx, (int)my, gm.mode_x, gm.mode_y, gm.mode_w, gm.mode_h))
              row = 200 + ((int)my - (gm.mode_y + 2)) / (gm.item_h > 0 ? gm.item_h : 1);
            else if (menu_cfg == 1 && wm_pt((int)mx, (int)my, gm.sub_x, gm.sub_y, gm.sub_w, gm.sub_h))
              row = 100 + ((int)my - gm.sub_y) / (gm.item_h > 0 ? gm.item_h : 1);
            else if (menu_cfg == 2 && sair_item(&gm, (int)mx, (int)my) >= 0)
              row = 300 + sair_item(&gm, (int)mx, (int)my);
            else if (over_main)
              row = ((int)my - gm.y) / (gm.item_h > 0 ? gm.item_h : 1);
            if (row != menu_row_hot) {
              menu_row_hot = row;
              need_draw = 1;
            }
          }
        }
        {
          int di = wm_find_kind(wins, WM_KIND_DISP);
          int hot = -1;
          if (di >= 0 && wins[di].used) {
            int ih = disp_row_h(scale);
            int vis = disp_vis_rows(&wins[di], title_h, scale);
            int y0 = wins[di].y + title_h + 4;
            disp_scroll_by(&wins[di], title_h, scale, 0);
            if (wm_pt((int)mx, (int)my, wins[di].x + 4, y0, wins[di].w - 8, vis * ih)) {
              hot = ((int)my - y0) / ih + disp_scroll;
              if (hot < 0 || hot >= DISP_N) hot = -1;
            }
          }
          if (hot != disp_hot) {
            disp_hot = hot;
            need_draw = 1;
          }
        }
        if (mgr_menu) {
          int gi = wm_find_kind(wins, WM_KIND_MGR);
          int hot = gi < 0 ? -1 : mgr_menu_hit(&wins[gi], title_h, scale, (int)mx, (int)my);
          if (hot != mgr_menu_hot) {
            mgr_menu_hot = hot;
            need_draw = 1;
          }
        }
        if (pop_open) {
          int px, py, pw, ph, hot;
          pop_geom(pop_x, pop_y, scale, w, h, bar_h, &px, &py, &pw, &ph);
          hot = -1;
          if (wm_pt((int)mx, (int)my, px, py, pw, ph)) {
            int ih = (ph - 4) / pop_count();
            if (ih > 0) hot = ((int)my - (py + 2)) / ih;
            if (hot < 0 || hot >= pop_count()) hot = -1;
          }
          if (hot != pop_hot) {
            pop_hot = hot;
            need_draw = 1;
          }
        }
        {
          int dz = mouse_wheel();
          int wh = -1;
          if (dz && note_dlg) {
            note_list_off += dz;
            note_list_clamp(note_list_vis > 0 ? note_list_vis : 6);
            need_draw = 1;
          } else if (dz) {
            int hk = HIT_NONE;
            int id = z_top(wins, (int)mx, (int)my, &hk);
            if (hk == HIT_WM) wh = id;
            if (hk == HIT_GUI && id >= 0) {
              /* janela de programa (navegador etc.): a roda vira evento dela */
              struct gui_win* gw = &gwins[id];
              int ry = (int)my - (gw->oy + gw->title_h);
              if (ry >= 0) gq_push(gw, GUI_EV_WHEEL, (int)mx - gw->ox, ry, dz);
            }
            if (wh >= 0) {
              if (wins[wh].kind == WM_KIND_NOTE) {
                note_scroll_by(&wins[wh], title_h + note_menubar_h(ch), scale, dz);
              } else if (wins[wh].kind == WM_KIND_CMD && wins[wh].st) {
                cmd_scroll((struct cmd_con*)wins[wh].st, dz * 3);
              } else if ((wins[wh].kind == WM_KIND_APP || wins[wh].kind == WM_KIND_RUN) &&
                         wins[wh].st) {
                app_scroll_by(wins[wh].st, app_vis_lines(&wins[wh], title_h, ch), dz);
              } else if (wins[wh].kind == WM_KIND_DISP) {
                disp_scroll_by(&wins[wh], title_h, scale, dz);
                if (disp_hot >= 0 &&
                    (disp_hot < disp_scroll ||
                     disp_hot >= disp_scroll + disp_vis_rows(&wins[wh], title_h, scale)))
                  disp_hot = -1;
              }
              need_draw = 1;
            }
          }
        }
        left = packet[0] & 1;
        /* BOX: com o modo ligado o rato e so da caixa (desenho, movimento ou
         * tamanho). Win+Enter liga o desenho; Esc cancela pelo teclado. */
        if (bx_modo && !menu_open && !note_dlg) {
          if (bx_modo == 1) {
            if (left && !prev_left) {
              bx_espera = 0;
              bx_ax = (int)mx;
              bx_ay = (int)my;
              need_draw = 1;
            } else if (bx_espera) {
              /* ainda sem o primeiro clique (o botao pode estar apertado no
               * "Novo ambiente" do menu) */
            } else if (left) {
              need_draw = 1;   /* a previa segue o rato */
            } else if (!left && prev_left) {
              bx_criar(bx_ax, bx_ay, (int)mx, (int)my, w, h, bar_h, wins);
              need_draw = 1;
            }
          } else if (bx_modo == 4) {
            /* atalho da BOX: solto no lugar, abre; arrastado, muda de lugar */
            int dx = (int)mx - bx_px, dy = (int)my - bx_py;
            if (!bx_iarr && (dx > 6 || dx < -6 || dy > 6 || dy < -6)) bx_iarr = 1;
            if (bx_iarr) need_draw = 1;
            if (!left) {
              int bi = bx_ip;
              bx_modo = 0;
              bx_ip = -1;
              if (bx_iarr) bx_ic_solta(bi, wins, (int)mx, (int)my, h, bar_h);
              else {
                /* o que abre por um atalho da BOX nasce nela */
                bv_abre(bx_ic && bi >= 0 && bi < BX_IC_MAX ? bx_ic[bi].num : 0, 0);
                bx_ic_abre(bi, wins, &focus, big);
                bv_abriu();
              }
              bx_iarr = 0;
              need_draw = 1;
            }
          } else {
            int bk = bx_sel;
            if (bk >= 0 && bk < bx_n) {
              if (bx_modo == 2) {
                int nx = (int)mx - bx_ox, ny = (int)my - bx_oy;
                if (nx < 4) nx = 4;
                if (ny < 4) ny = 4;
                if (nx + bx[bk].w > w - 4) nx = w - 4 - bx[bk].w;
                if (ny + bx[bk].h > h - bar_h - 4) ny = h - bar_h - 4 - bx[bk].h;
                if (nx != bx[bk].x || ny != bx[bk].y) {
                  bx_leva(nx, ny, wins);
                  bx[bk].x = nx;
                  bx[bk].y = ny;
                  need_draw = 1;
                }
              } else if (bx_modo == 3) {
                int nw = (int)mx - bx_ax, nh = (int)my - bx_ay;
                if (nw < BX_MIN_W) nw = BX_MIN_W;
                if (nh < BX_MIN_H) nh = BX_MIN_H;
                if (bx_ax + nw > w - 4) nw = w - 4 - bx_ax;
                if (bx_ay + nh > h - bar_h - 4) nh = h - bar_h - 4 - bx_ay;
                if (nw < BX_MIN_W) nw = BX_MIN_W;
                if (nh < BX_MIN_H) nh = BX_MIN_H;
                if (nw != bx[bk].w || nh != bx[bk].h) {
                  bx[bk].w = nw;
                  bx[bk].h = nh;
                  bx_aplica(bk, wins, 0);
                  need_draw = 1;
                }
              }
              if (!left && prev_left) {
                if (bx_modo == 3) bx_aplica(bk, wins, 1);
                bx_modo = 0;
                bx_prende(bk, wins);
                need_draw = 1;
              }
            } else {
              bx_modo = 0;
            }
          }
          prev_left = left;
          goto mouse_fim;
        }
        if ((left && !prev_left) || (((packet[0] >> 1) & 1) && !prev_right)) menu_fora((int)mx, (int)my);
        if (!left && prev_left && desk_press >= 0 && !desk_arr) {
          /* abre so no segundo clique (o soltar dos dois, perto e em ate 450 ms);
           * o primeiro so marca o icone */
          if (dbl_click(6000 + desk_press, (int)mx, (int)my)) desk_soltou = desk_press;
          desk_press = -1;
        }
        if (left && gwins && g_rs >= 0 && g_rs < GUI_MAX && gwins[g_rs].open) {
          rs_apply((int)mx, (int)my, 200, gwins[g_rs].title_h + 60, w, h - bar_h, &g_rs_x,
                   &g_rs_y, &g_rs_w, &g_rs_h);
          need_draw = 1;
        } else if (left && gwins && g_drag >= 0 && g_drag < GUI_MAX && gwins[g_drag].open) {
          struct gui_win* gd = &gwins[g_drag];
          int gcs = gd->title_h - 4;
          gd->ox = (int)mx - g_drag_ox;
          gd->oy = (int)my - g_drag_oy;
          /* pode sair da tela; a barra de titulo continua alcancavel */
          win_keep_title(&gd->ox, &gd->oy, gd->cw, gd->title_h, bar_h, TB_PAD + 2 * gcs + 4);
          if (!dc_track(-1, g_drag, gwins[g_drag].cw, gwins[g_drag].title_h + gwins[g_drag].ch))
            need_draw = 1;
        } else if (left && gwins && g_cap >= 0 && g_cap < GUI_MAX && gwins[g_cap].open) {
          gq_push(&gwins[g_cap], GUI_EV_DRAG, (int)mx - gwins[g_cap].ox,
                  (int)my - (gwins[g_cap].oy + gwins[g_cap].title_h), 1);
          /* levando um item (k_gui_dnd): ele segue a seta */
          if (dnd.on && dnd.src == g_cap && ((int)mx != dnd.x || (int)my != dnd.y)) {
            dnd.x = (int)mx;
            dnd.y = (int)my;
            need_draw = 1;
          }
        } else if (left && drag >= 0 && wins[drag].used) {
          int min_w = big ? 180 : 120;
          int min_h = big ? 100 : 70;
          if (drag_mode == 0) {
            wins[drag].x = (int)mx - drag_ox;
            wins[drag].y = (int)my - drag_oy;
          } else {
            rs_apply((int)mx, (int)my, min_w, min_h, w, h - bar_h, &wins[drag].x,
                     &wins[drag].y, &wins[drag].w, &wins[drag].h);
          }
          /* Pode sair pela esquerda, direita e por baixo (o desenho e cortado
           * nas bordas); a barra de titulo fica alcancavel. */
          win_keep_title(&wins[drag].x, &wins[drag].y, wins[drag].w, title_h, bar_h,
                         TB_PAD + 2 * (title_h - 4) + 4);
          if (drag_mode != 0 || !dc_track(drag, -1, wins[drag].w, wins[drag].h))
            need_draw = 1;
        } else if (left && prev_left && sel_drag >= 0 && wins[sel_drag].used) {
          /* arrastando: a ponta da marcacao segue o mouse */
          struct wm_win* sw = &wins[sel_drag];
          if (sw->kind == WM_KIND_NOTE) {
            int top = title_h + note_menubar_h(ch);
            int k = note_hit(sw, top, scale, (int)mx, (int)my);
            if (k != note_caret) {
              note_caret = k;
              note_follow_caret(sw, top, scale);
              need_draw = 1;
            }
          } else if (sw->kind == WM_KIND_CMD && sw->st) {
            struct cmd_con* cc = (struct cmd_con*)sw->st;
            int r, k;
            cmd_hit(sw, cc, title_h, scale, (int)mx, (int)my, &r, &k);
            if (r != cc->br || k != cc->bc) {
              cc->br = r;
              cc->bc = k;
              need_draw = 1;
            }
          }
        } else if (left && prev_left && desk_press >= 0 && desk_press < desk_n) {
          int dx = (int)mx - desk_press_mx, dy = (int)my - desk_press_my;
          if (!desk_arr && (dx > 6 || dx < -6 || dy > 6 || dy < -6)) {
            desk_arr = 1;
            pgc_limpa(); /* os pratos guardados valem ate um icone sair do lugar */
          }
          if (desk_arr) {
            int nx = (int)mx - desk_press_ox, ny = (int)my - desk_press_oy;
            if (nx < 0) nx = 0;
            if (ny < 0) ny = 0;
            if (nx > (int)w - icon) nx = (int)w - icon;
            if (ny > (int)h - bar_h - icon - ch - 6) ny = (int)h - bar_h - icon - ch - 6;
            if (nx != desk_drag_x || ny != desk_drag_y) {
              desk_drag_x = nx;
              desk_drag_y = ny;
              need_draw = 1;
            }
          }
        } else if ((left && !prev_left) || desk_soltou >= 0) {
          int handled = 0;
          int icons_on;
          if (left && !prev_left) {
            desk_kbd = 0;
            bx_px = (int)mx;
            bx_py = (int)my;
          }
          if (desk_ren >= 0) {
            desk_ren_commit();
            handled = 1;
            need_draw = 1;
          } else if (pop_open) {
            int px, py, pw, ph;
            pop_geom(pop_x, pop_y, scale, w, h, bar_h, &px, &py, &pw, &ph);
            pop_open = 0;
            if (wm_pt((int)mx, (int)my, px, py, pw, ph)) {
              int ih = (ph - 4) / pop_count();
              int item = ih > 0 ? ((int)my - (py + 2)) / ih : 0;
              if (pop_kind == 2) {
                /* atalho numa BOX: Abrir / Remover da BOX */
                if (item <= 0) {
                  bv_abre(bx_ic && pop_item >= 0 && pop_item < BX_IC_MAX ? bx_ic[pop_item].num : 0, 0);
                  bx_ic_abre(pop_item, wins, &focus, big);
                  bv_abriu();
                } else {
                  bx_ic_tira(pop_item);
                }
              } else if (pop_kind == 1) {
                /* icone: Abrir / Renomear */
                if (pop_item >= 0 && pop_item < desk_n) {
                  desk_mark_item(pop_item);
                  if (item <= 0) desk_activate(wins, &focus, big, pop_item);
                  else desk_ren_start(pop_item);
                }
              } else if (item <= 0) desk_new_folder();
              else if (item == 1) desk_new_file();
              else if (item == 2) wm_open_command(wins, &focus, big);
              else if (item == 3) wm_open_display(wins, &focus, big);
              else if (item == 5) bx_novo((int)mx, (int)my);
              else host_open_design(wins, &focus, big);
            }
            handled = 1;
            need_draw = 1;
          } else if (note_dlg) {
            int dx, dy, dw, dh;
            int ex, ey, ew, eh, btn_y, list_y, item_h, shown, li;
            int save_w = 5 * FONT_W * scale + 16;
            int cancel_w = 7 * FONT_W * scale + 12;
            int ni = wm_find_kind(wins, WM_KIND_NOTE);
            note_dlg_rect(w, h, bar_h, big, &dx, &dy, &dw, &dh);
            note_dlg_edit_geom(dx, dy, dw, dh, ch, scale, &ex, &ey, &ew, &eh, &btn_y);
            item_h = ch + (big ? 4 : 2);
            list_y = dy + title_h + 8;
            note_list_vis = note_dlg_rows(ey - list_y - 8, item_h);
            note_list_clamp(note_list_vis);
            shown = note_list_n - note_list_off;
            if (shown > note_list_vis) shown = note_list_vis;
            if (shown < 0) shown = 0;
            if (wm_pt((int)mx, (int)my, dx + 8, btn_y, save_w, ch + 6)) {
              if (ni >= 0) note_dlg_apply(&wins[ni]);
              else note_dlg = 0;
            } else if (wm_pt((int)mx, (int)my, dx + dw - cancel_w - 8, btn_y, cancel_w, ch + 6) ||
                       !wm_pt((int)mx, (int)my, dx, dy, dw, dh)) {
              note_dlg = 0;
            } else if (wm_pt((int)mx, (int)my, ex, ey, ew, eh)) {
              int col = ((int)mx - ex - 4) / (FONT_W * scale);
              if (col < 0) col = 0;
              if (col > note_dlg_len) col = note_dlg_len;
              note_dlg_caret = col;
              note_dlg_sel = 0;
            } else {
              for (li = 0; li < shown; li++) {
                if (wm_pt((int)mx, (int)my, dx + 8, list_y + 4 + li * item_h, dw - 16, item_h)) {
                  const char* row = note_list[note_list_off + li];
                  if (row[0] && row[1] == ':') note_dlg_drive = row[0];
                  note_dlg_set_name(row);
                  break;
                }
              }
            }
            handled = 1;
            need_draw = 1;
          } else if (note_file_menu) {
            int ni = wm_find_kind(wins, WM_KIND_NOTE);
            int fx, fy, fw, fh, ih;
            if (ni >= 0 && wins[ni].used) {
              note_filemenu_rect(&wins[ni], title_h, ch, big, &fx, &fy, &fw, &fh, &ih);
              if (wm_pt((int)mx, (int)my, fx, fy, fw, fh)) {
                int item = ((int)my - fy) / ih;
                note_file_menu = 0;
                if (item <= 0) note_open_dlg(NOTE_DLG_OPEN);
                else if (item == 1) {
                  note_save();
                  note_set_title(&wins[ni]);
                } else if (item == 2) note_open_dlg(NOTE_DLG_SAVEAS);
                else {
                  if (note_dirty) note_save();
                  wins[ni].used = 0;
                  focus = wm_find_kind(wins, WM_KIND_MGR);
                  if (focus < 0) focus = 0;
                }
              } else {
                note_file_menu = 0;
              }
            } else {
              note_file_menu = 0;
            }
            handled = 1;
            need_draw = 1;
          }
          if (!handled && mgr_menu) {
            int gi = wm_find_kind(wins, WM_KIND_MGR);
            int item = gi < 0 ? -1 : mgr_menu_hit(&wins[gi], title_h, scale, (int)mx, (int)my);
            mgr_menu = 0;
            if (item == 0) {
              host_open_taskmgr(wins, &focus, big);
            } else if (item == 1) {
              host_open_memaviso(wins, &focus, big);
            } else if (item == 2) {
              wins[gi].used = 0;
              focus = -1;
              mn_focus_top();   /* o foco vai para a janela de tras */
            }
            handled = 1;
            need_draw = 1;
          }
          if (handled) {
            /* ja tratado */
          } else if (!fs_ativa() &&
                     wm_pt((int)mx, (int)my, ui_logo_x(w, start_w), h - bar_h + 2, start_w, bar_h - 4)) {
            /* [Launcher] Enabled=1 no WIN.CFG: o LAUNCHER.EXE no lugar do menu */
            if (!menu_open && left && launcher_botao(wins, &focus, big)) menu_open = 0;
            else menu_open = !menu_open;
            menu_cfg = 0;
            menu_tela = 0;
            note_file_menu = 0;
            handled = 1;
            need_draw = 1;
          } else if (!menu_open && left &&
                     (av_barra_clique((int)mx, (int)my) || bx_barra_clique((int)mx, (int)my))) {
            handled = 1;
            need_draw = 1;
          } else if (!menu_open && left && bj_clique((int)mx, (int)my, 1)) {
            handled = 1;
            need_draw = 1;
          } else if (!menu_open && left && sd_clique((int)mx, (int)my)) {
            handled = 1;
            need_draw = 1;
          } else if (!menu_open && left && tb_clique((int)mx, (int)my)) {
            handled = 1;
            need_draw = 1;
          } else if (menu_open) {
            struct start_menu gm;
            start_menu_geom(&gm, w, h, bar_h, menu_w, menu_item_h, scale);
            if (menu_tela && wm_pt((int)mx, (int)my, gm.mode_x, gm.mode_y, gm.mode_w, gm.mode_h)) {
              int item = ((int)my - (gm.mode_y + 2)) / gm.item_h;
              if (item >= 0 && item < DISP_N && gfx_mode_pick(item - 1)) {
                serial_puts("[visual] tela ");
                serial_puts(item == 0 ? "padrao" : gfx_mode_name[item - 1]);
                serial_puts("\n");
                chrome_unbind();
                desk_free();
                return 1;
              }
              handled = 1;
              need_draw = 1;
            } else if (menu_cfg == 2 && sair_item(&gm, (int)mx, (int)my) >= 0) {
              int item = sair_item(&gm, (int)mx, (int)my);
              menu_open = 0;
              menu_cfg = 0;
              menu_tela = 0;
              if (item == 0) {
                serial_puts("[visual] Sair (menu)\n");
                win_session_free(wins);
                return 0;
              }
              sair_maquina(item);
              handled = 1;
              need_draw = 1;
            } else if (menu_cfg == 1 && wm_pt((int)mx, (int)my, gm.sub_x, gm.sub_y, gm.sub_w, gm.sub_h)) {
              int item = ((int)my - gm.sub_y) / gm.item_h;
              if (item <= 0) {
                menu_tela = 1;
              } else if (item == 1) {
                menu_open = 0;
                menu_cfg = 0;
                menu_tela = 0;
                wm_open_fonts(wins, &focus, big);
              } else if (item == 2) {
                menu_open = 0;
                menu_cfg = 0;
                menu_tela = 0;
                host_open_advanced(wins, &focus, big);
              } else if (item == 3) {
                menu_open = 0;
                menu_cfg = 0;
                menu_tela = 0;
                host_open_design(wins, &focus, big);
              } else if (item == 4) {
                menu_open = 0;
                menu_cfg = 0;
                menu_tela = 0;
                host_open_menu_cfg(wins, &focus, big);
              } else if (item == 5) {
                menu_open = 0;
                menu_cfg = 0;
                menu_tela = 0;
                host_open_linkext(wins, &focus, big);
              } else {
                menu_open = 0;
                menu_cfg = 0;
                menu_tela = 0;
                host_open_temas(wins, &focus, big);
              }
              handled = 1;
              need_draw = 1;
            } else if (wm_pt((int)mx, (int)my, gm.x, gm.y, gm.w, gm.h)) {
              int item = ((int)my - gm.y) / gm.item_h;
              if (item == MENU_CFG) {
                menu_cfg = 1;
                menu_tela = 0;
              } else if (item >= MENU_SAIR) {
                menu_cfg = 2;   /* submenu: Fechar ambiente, Reiniciar, Desligar */
                menu_tela = 0;
              } else {
                menu_open = 0;
                menu_cfg = 0;
                menu_tela = 0;
                if (item <= 0) wm_open_notepad(wins, &focus, big);
                else if (item == 1) wm_open_mgr(wins, &focus, big);
                else if (item == 2) wm_open_explorer(wins, &focus, big);
                else if (item == 4) wm_open_browser(wins, &focus, big);
                else if (item == 5) wm_open_command(wins, &focus, big);
              }
              handled = 1;
              need_draw = 1;
            }
          }
          /* janela na frente: os icones do fundo nao recebem o clique */
          icons_on = z_empty(wins, (int)mx, (int)my);
          if (handled) {
            /* ja tratado */
          } else if (icons_on && wm_pt((int)mx, (int)my, 12, icon4_y, icon, icon)) {
            menu_open = 0;
            menu_cfg = 0;
            menu_tela = 0;
            desk_mark_item(DESK_MARK_FIXED + 3);
            if (dbl_click(5903, (int)mx, (int)my)) wm_open_command(wins, &focus, big);
            handled = 1;
            need_draw = 1;
          } else if (icons_on && wm_pt((int)mx, (int)my, 12, icon3_y, icon, icon)) {
            menu_open = 0;
            menu_cfg = 0;
            menu_tela = 0;
            desk_mark_item(DESK_MARK_FIXED + 2);
            if (dbl_click(5902, (int)mx, (int)my)) wm_open_browser(wins, &focus, big);
            handled = 1;
            need_draw = 1;
          } else if (icons_on && wm_pt((int)mx, (int)my, 12, icon2_y, icon, icon)) {
            menu_open = 0;
            menu_cfg = 0;
            menu_tela = 0;
            desk_mark_item(DESK_MARK_FIXED + 1);
            if (dbl_click(5901, (int)mx, (int)my)) wm_open_notepad(wins, &focus, big);
            handled = 1;
            need_draw = 1;
          } else if (icons_on && wm_pt((int)mx, (int)my, 12, 12, icon, icon)) {
            menu_open = 0;
            menu_cfg = 0;
            menu_tela = 0;
            desk_mark_item(DESK_MARK_FIXED + 0);
            if (dbl_click(5900, (int)mx, (int)my)) wm_open_mgr(wins, &focus, big);
            handled = 1;
            need_draw = 1;
          } else if (icons_on && desk_soltou < 0 &&
                     (desk_i = desk_hit((int)mx, (int)my, icon, ch, scale, w, h, bar_h)) >= 0) {
            int ix = 0, iy = 0;
            menu_open = 0;
            menu_cfg = 0;
            menu_tela = 0;
            desk_mark_item(desk_i);
            (void)desk_place(desk_i, icon, ch, scale, w, h, bar_h, &ix, &iy);
            desk_press = desk_i;
            desk_press_mx = (int)mx;
            desk_press_my = (int)my;
            desk_press_ox = (int)mx - ix;
            desk_press_oy = (int)my - iy;
            desk_drag_x = ix;
            desk_drag_y = iy;
            desk_arr = 0;
            handled = 1;
            need_draw = 1;
          } else if (icons_on && desk_soltou >= 0 && desk_soltou < desk_n &&
                     (desk_i = desk_soltou) >= 0) {
            desk_soltou = -1;
            menu_open = 0;
            menu_cfg = 0;
            menu_tela = 0;
            desk_mark_item(desk_i);
            desk_activate(wins, &focus, big, desk_i);
            handled = 1;
            need_draw = 1;
          } else if (!menu_open && left && z_livre(wins, (int)mx, (int)my) &&
                     bx_clique((int)mx, (int)my, wins)) {
            handled = 1;
            need_draw = 1;
          } else {
            int hit = -1;
            int hk = HIT_NONE;
            int id = z_top(wins, (int)mx, (int)my, &hk);
            if (menu_open) {
              menu_open = 0;
              menu_cfg = 0;
              menu_tela = 0;
              need_draw = 1;
            }
            if (hk == HIT_NONE && (int)my < h - bar_h && desk_mark != -1) {
              /* clique no desktop vazio: nenhum icone fica marcado */
              desk_mark_item(-1);
              need_draw = 1;
            }
            if (hk == HIT_NONE && (int)my < h - bar_h && bx_sel >= 0) {
              /* clique fora das BOX: nenhuma fica selecionada */
              bx_sel = -1;
              need_draw = 1;
            }
            if (hk == HIT_GUI) {
              struct gui_win* gw = &gwins[id];
              int relx = (int)mx - gw->ox;
              int rely = (int)my - (gw->oy + gw->title_h);
              int close_s = gw->title_h - 4;
              gw->z = ++zseq;
              gui_focus = id;
              focus = -1;
              int rc;
              if (gw->panel) {
                gq_push(gw, GUI_EV_DOWN, relx, rely, 1);
                g_cap = id;
              } else if (wm_pt((int)mx, (int)my, gw->ox + gw->cw - close_s - TB_PAD, gw->oy + 2,
                        close_s, close_s)) {
                gq_push(gw, GUI_EV_CLOSE, 0, 0, 0);
              } else if (gw_btn_x(gw, 1) >= 0 &&
                         wm_pt((int)mx, (int)my, gw_btn_x(gw, 1), gw->oy + 2, close_s, close_s)) {
                gw_toggle_max(gw);
              } else if (gw_btn_x(gw, 2) >= 0 &&
                         wm_pt((int)mx, (int)my, gw_btn_x(gw, 2), gw->oy + 2, close_s, close_s)) {
                mn_minimiza(-1, id, 1);   /* o foco vai para a de tras (c_focus = &focus) */
              } else if (!(gw->estilo & GUI_EST_SEM_RESIZE) &&
                         (rc = win_corner((int)mx, (int)my, gw->ox, gw->oy, gw->cw,
                                          gw->title_h + gw->ch, big ? 12 : 8)) != 0) {
                /* canto: o contorno segue o rato; o buffer muda ao soltar */
                rs_begin(rc, (int)mx, (int)my, gw->ox, gw->oy, gw->cw, gw->title_h + gw->ch);
                g_rs = id;
                g_rs_x = gw->ox;
                g_rs_y = gw->oy;
                g_rs_w = gw->cw;
                g_rs_h = gw->title_h + gw->ch;
              } else if (rely < 0 && !(gw->estilo & GUI_EST_SEM_MAX) &&
                         dbl_click(1000 + id, (int)mx, (int)my)) {
                gw_toggle_max(gw);
              } else if (rely < 0) {
                g_drag = id;
                g_drag_ox = (int)mx - gw->ox;
                g_drag_oy = (int)my - gw->oy;
              } else {
                gq_push(gw, GUI_EV_DOWN, relx, rely, 1);
                g_cap = id;
              }
              need_draw = 1;
              handled = 1;
            } else if (hk == HIT_WM) {
              hit = id;
            }
            if (hit >= 0) {
              int close_s = title_h - 4;
              int close_x = wins[hit].x + wins[hit].w - close_s - TB_PAD;
              int rc = win_corner((int)mx, (int)my, wins[hit].x, wins[hit].y, wins[hit].w,
                                  wins[hit].h, big ? 12 : 8);
              int mb_h = note_menubar_h(ch);
              int fw = note_file_w(scale);
              wm_raise(&wins[hit]);
              focus = hit;
              if (wm_pt((int)mx, (int)my, close_x, wins[hit].y + 2, close_s, close_s)) {
                task_forget_win(&wins[hit]);
                if (wins[hit].st) {
                  kfree(wins[hit].st);
                  wins[hit].st = 0;
                }
                if (app_win == &wins[hit]) app_win = 0;
                wins[hit].used = 0;
                if (wins[hit].kind == WM_KIND_NOTE && note_dirty) note_save();
                note_file_menu = 0;
                note_dlg = 0;
                focus = wm_find_kind(wins, WM_KIND_MGR);
                if (focus < 0) focus = wm_find_kind(wins, WM_KIND_NOTE);
                if (focus < 0) focus = wm_find_kind(wins, WM_KIND_APP);
                if (focus < 0) focus = 0;
                if (focus >= 0 && focus < WM_MAX && wins[focus].used && !wins[focus].min)
                  wm_raise(&wins[focus]);
                else
                  mn_focus_top();   /* a escolhida esta minimizada (ou a vaga e vazia) */
              } else if (wm_pt((int)mx, (int)my, close_x - 2 * close_s - 8, wins[hit].y + 2,
                               close_s, close_s)) {
                mn_minimiza(hit, -1, 1);
              } else if (wm_pt((int)mx, (int)my, close_x - close_s - 4, wins[hit].y + 2, close_s,
                               close_s) ||
                         (wm_pt((int)mx, (int)my, wins[hit].x, wins[hit].y, wins[hit].w, title_h) &&
                          dbl_click(hit, (int)mx, (int)my))) {
                wm_toggle_max(&wins[hit], scale);
              } else if (rc) {
                drag = hit;
                drag_mode = rc;
                rs_begin(rc, (int)mx, (int)my, wins[hit].x, wins[hit].y, wins[hit].w,
                         wins[hit].h);
              } else if (wins[hit].kind == WM_KIND_APP && wins[hit].st && app_entry &&
                         wm_pt((int)mx, (int)my, wins[hit].x + 4,
                               wins[hit].y + title_h + 2, wins[hit].w - 8,
                               wins[hit].h - title_h - ch - 8)) {
                int ih = ch;
                int idx = ((int)my - (wins[hit].y + title_h + 2)) / ih;
                int cap = app_vis_lines(&wins[hit], title_h, ch);
                int row;
                app_scroll_by(wins[hit].st, cap, 0);
                row = wins[hit].st->view + idx;
                app_win = &wins[hit];
                if (idx >= 0 && idx < cap && row < wins[hit].st->nlines) {
                  wins[hit].st->click = row;
                  app_entry(WIN_MSG_CLICK, app_api_table, wins[hit].st);
                  if (app_open_req) {
                    app_open_req = 0;
                    if (linkext_fn && linkext_fn(app_open_path) == 0) {
                      /* LINKEXT.DLL abriu */
                    } else if (desk_is_video(app_open_path))
                      wm_open_video(wins, &focus, big, app_open_path);
                    else {
                      wm_open_notepad_file(wins, &focus, big, app_open_path);
                    }
                  }
                  if (app_run_req) {
                    app_run_req = 0;
                    wm_exec(wins, &focus, big, app_open_path);
                  }
                }
              } else if (wins[hit].kind == WM_KIND_NOTE &&
                         wm_pt((int)mx, (int)my, wins[hit].x + 4, wins[hit].y + title_h, fw, mb_h)) {
                note_file_menu = !note_file_menu;
                menu_open = 0;
              } else if (wins[hit].kind == WM_KIND_MGR &&
                         wm_pt((int)mx, (int)my, wins[hit].x + 4, wins[hit].y + title_h,
                               7 * FONT_W * scale + 12, mb_h)) {
                mgr_menu = 1;
                mgr_menu_hot = -1;
                menu_open = 0;
              } else if (wins[hit].kind == WM_KIND_FONT &&
                         wm_pt((int)mx, (int)my, wins[hit].x + 4,
                               font_list_y(&wins[hit], title_h, scale),
                               wins[hit].w - 8, 2 * (ch + (big ? 4 : 2)))) {
                int ih = ch + (big ? 4 : 2);
                int y0 = font_list_y(&wins[hit], title_h, scale);
                int item = ((int)my - y0) / ih;
                if (item <= 0) font_sel = vga_bios_font_ok ? 0 : 1;
                else if (item == 1) font_sel = 1;
              } else if (wins[hit].kind == WM_KIND_DISP &&
                         wm_pt((int)mx, (int)my, wins[hit].x + 4,
                               wins[hit].y + title_h + 4, wins[hit].w - 8,
                               disp_vis_rows(&wins[hit], title_h, scale) * disp_row_h(scale))) {
                int ih = disp_row_h(scale);
                int y0 = wins[hit].y + title_h + 4;
                int item = ((int)my - y0) / ih + disp_scroll;
                if (item >= 0 && item < DISP_N && gfx_mode_pick(item - 1)) {
                  serial_puts("[visual] tela ");
                  serial_puts(item == 0 ? "padrao" : gfx_mode_name[item - 1]);
                  serial_puts("\n");
                  chrome_unbind();
                  desk_free();
                  return 1;
                }
              } else if (wm_pt((int)mx, (int)my, wins[hit].x + wins[hit].w - 14,
                               wins[hit].y + wins[hit].h - 14, 14, 14)) {
                drag = hit;
                drag_mode = RS_R | RS_B;
                rs_begin(drag_mode, (int)mx, (int)my, wins[hit].x, wins[hit].y, wins[hit].w,
                         wins[hit].h);
              } else if (wm_pt((int)mx, (int)my, wins[hit].x, wins[hit].y, wins[hit].w, title_h)) {
                drag = hit;
                drag_mode = 0;
                drag_ox = (int)mx - wins[hit].x;
                drag_oy = (int)my - wins[hit].y;
              } else if (wins[hit].kind == WM_KIND_NOTE && !note_missing &&
                         wm_pt((int)mx, (int)my, wins[hit].x, wins[hit].y + title_h + mb_h,
                               wins[hit].w, wins[hit].h - title_h - mb_h)) {
                /* clicar poe o cursor e comeca a marcar; com Shift estende */
                int k = note_hit(&wins[hit], title_h + mb_h, scale, (int)mx, (int)my);
                int wa, wb;
                if (!keymap_shift()) note_anc = k;
                else if (note_anc < 0) note_anc = note_caret;
                note_caret = k;
                sel_drag = hit;
                if (dbl_click(hit, (int)mx, (int)my) &&
                    word_at(note_buf, note_len, note_dbl_pos(&wins[hit], title_h + mb_h, scale,
                                                             (int)mx, (int)my), &wa, &wb)) {
                  note_anc = wa;
                  note_caret = wb;
                  sel_drag = -1; /* arrastar nao desfaz a palavra */
                }
              } else if (wins[hit].kind == WM_KIND_CMD && wins[hit].st &&
                         wm_pt((int)mx, (int)my, wins[hit].x, wins[hit].y + title_h,
                               wins[hit].w, wins[hit].h - title_h)) {
                struct cmd_con* cc = (struct cmd_con*)wins[hit].st;
                int r, k;
                cmd_hit(&wins[hit], cc, title_h, scale, (int)mx, (int)my, &r, &k);
                if (!(keymap_shift() && cc->sel)) {
                  cc->ar = r;
                  cc->ac = k;
                }
                cc->br = r;
                cc->bc = k;
                cc->sel = 1;
                sel_drag = hit;
                if (dbl_click(hit, (int)mx, (int)my)) {
                  cmd_hit_cell(&wins[hit], cc, title_h, scale, (int)mx, (int)my, &r, &k);
                  cmd_word(cc, r, k);
                  sel_drag = -1;
                }
              }
              need_draw = 1;
              handled = 1;
            }
          }
          (void)handled;
        }
        if (!left) {
          if (desk_press >= 0 && desk_press < desk_n && desk_arr) {
            /* icone do desktop solto: na barra fixa; numa janela de programa
             * (Explorer) vai como GUI_EV_DROP; numa pasta do desktop entra
             * nela; senao fica onde soltou */
            struct desk_item* di = &desk_items[desk_press];
            int hk = HIT_NONE, id = z_top(wins, (int)mx, (int)my, &hk), alvo;
            if (bar_h > 0 && (int)my >= h - bar_h) {
              (void)dnd_pin(di->path, di->dir);
            } else if ((hk == HIT_NONE || hk == HIT_BOX) &&
                       bx_alvo((int)mx, (int)my, 1) >= 0) {
              /* dentro de uma BOX: fica um atalho la, e o icone no lugar dele */
              (void)bx_poe_icone(bx_em((int)mx, (int)my), di->path, di->dir, 0, (int)mx,
                                 (int)my);
            } else if (hk == HIT_GUI && id >= 0) {
              dnd.src = -1;
              if (!dnd_entrega(id, di->path, di->dir, (int)mx, (int)my))
                app_status_set("nao pode soltar aqui");
            } else if (hk == HIT_NONE &&
                       (alvo = desk_hit_skip((int)mx, (int)my, icon, ch, scale, w, h, bar_h,
                                             desk_press)) >= 0 &&
                       alvo < desk_n && desk_items[alvo].dir) {
              char to[DESK_PATH + DESK_NAME + 2];
              int n = 0, k, rc;
              for (k = 0; desk_items[alvo].path[k] && n < DESK_PATH; k++)
                to[n++] = desk_items[alvo].path[k];
              to[n++] = '\\';
              for (k = 0; di->name[k] && n < (int)sizeof(to) - 1; k++) to[n++] = di->name[k];
              to[n] = 0;
              rc = drives_rename(di->path, to);
              if (rc == 0) app_status_set("movido para a pasta");
              else if (rc == -3) app_status_set("ja existe um item com esse nome la");
              else app_status_set("nao foi possivel mover");
              desk_dirty = 1;
            } else if (hk == HIT_NONE) {
              desk_pos_set(desk_press, desk_drag_x, desk_drag_y);
            }
            need_draw = 1;
          }
          if (dnd.on) {
            dnd_soltar(wins, (int)mx, (int)my, icon, ch, scale, w, h, bar_h);
            need_draw = 1;
          }
          /* janela solta: se caiu numa BOX, fica presa dentro dela */
          if (drag >= 0 && drag < WM_MAX && wins[drag].used)
            bx_soltou(drag, (int)mx, (int)my, wins);
          if (g_drag >= 0 && gwins && g_drag < GUI_MAX && gwins[g_drag].open)
            bx_soltou(WM_MAX + g_drag, (int)mx, (int)my, wins);
          desk_press = -1;
          desk_arr = 0;
          desk_soltou = -1;
          if (gwins && g_rs >= 0 && g_rs < GUI_MAX && gwins[g_rs].open) {
            struct gui_win* rg = &gwins[g_rs];
            if (g_rs_x != rg->ox || g_rs_y != rg->oy || g_rs_w != rg->cw ||
                g_rs_h != rg->title_h + rg->ch) {
              if (gw_set_rect(rg, g_rs_x, g_rs_y, g_rs_w, g_rs_h - rg->title_h) == 0)
                rg->maxed = 0;
            }
            need_draw = 1;
          }
          g_rs = -1;
          if (gwins && g_cap >= 0 && g_cap < GUI_MAX && gwins[g_cap].open)
            gq_push(&gwins[g_cap], GUI_EV_UP, (int)mx - gwins[g_cap].ox,
                    (int)my - (gwins[g_cap].oy + gwins[g_cap].title_h), 1);
          g_cap = -1;
          g_drag = -1;
          drag = -1;
          sel_drag = -1;
          if (dc.on || dc.capture) {
            dc_end();
            need_draw = 1;
          }
        }
      mouse_fim:
        prev_left = left;
        {
          int right = (packet[0] >> 1) & 1;
          /* Botao direito numa janela de programa (Firefox: menu de contexto)
           * vai para ela como DOWN/UP com botao 2, como o esquerdo. */
          if (gwins && right && !prev_right && !note_dlg && !menu_open) {
            int hk = HIT_NONE;
            int id = z_top(wins, (int)mx, (int)my, &hk);
            if (hk == HIT_GUI && id >= 0 && id < GUI_MAX && gwins[id].open) {
              struct gui_win* gw = &gwins[id];
              int relx = (int)mx - gw->ox;
              int rely = (int)my - (gw->oy + gw->title_h);
              if (rely >= 0 && relx >= 0 && relx < gw->cw && rely < gw->ch) {
                gw->z = ++zseq;
                gui_focus = id;
                focus = -1;
                pop_open = 0;
                gq_push(gw, GUI_EV_DOWN, relx, rely, 2);
                g_rcap = id;
                need_draw = 1;
              }
            }
          } else if (!right && prev_right && g_rcap >= 0) {
            if (gwins && g_rcap < GUI_MAX && gwins[g_rcap].open)
              gq_push(&gwins[g_rcap], GUI_EV_UP, (int)mx - gwins[g_rcap].ox,
                      (int)my - (gwins[g_rcap].oy + gwins[g_rcap].title_h), 2);
            g_rcap = -1;
          }
          /* Botao direito num Command: copia o marcado ou cola (cmd_right_click). */
          if (right && !prev_right && !note_dlg && !menu_open && !pop_open &&
              cmd_right_click(wins, &focus, (int)mx, (int)my, title_h)) {
            need_draw = 1;
            prev_right = right;
            continue;
          }
          if (right && !prev_right && !note_dlg && !menu_open &&
              z_livre(wins, (int)mx, (int)my) &&
              bx_ic_hit(bx_em((int)mx, (int)my), (int)mx, (int)my) >= 0) {
            pop_kind = 2;
            pop_item = bx_ic_hit(bx_em((int)mx, (int)my), (int)mx, (int)my);
            pop_open = 1;
            pop_x = (int)mx;
            pop_y = (int)my;
            pop_hot = 0;
            note_file_menu = 0;
            need_draw = 1;
          } else if (right && !prev_right && !note_dlg && !menu_open &&
                     bj_clique((int)mx, (int)my, 2)) {
            need_draw = 1;
          } else if (right && !prev_right && !note_dlg && !menu_open && tb_em((int)mx, (int)my) >= 0) {
            tb_direito = 1;
            (void)tb_clique((int)mx, (int)my);
            tb_direito = 0;
            need_draw = 1;
          } else if (right && !prev_right && !note_dlg) {
            int t, on = 0;
            if (wm_pt((int)mx, (int)my, 0, h - bar_h, w, bar_h)) on = 1;
            if (menu_open) on = 1;
            if (wm_pt((int)mx, (int)my, 12, 12, icon, icon)) on = 1;
            if (wm_pt((int)mx, (int)my, 12, icon2_y, icon, icon)) on = 1;
            if (wm_pt((int)mx, (int)my, 12, icon3_y, icon, icon)) on = 1;
            if (wm_pt((int)mx, (int)my, 12, icon4_y, icon, icon)) on = 1;
            int di = -1;
            if ((di = desk_hit((int)mx, (int)my, icon, ch, scale, w, h, bar_h)) >= 0) on = 1;
            for (t = 0; t < WM_MAX && !on; t++) {
              if (wins[t].used && !wins[t].min && !run_hidden(&wins[t]) &&
                  wm_pt((int)mx, (int)my, wins[t].x, wins[t].y, wins[t].w, wins[t].h))
                on = 1;
            }
            for (t = 0; gwins && t < GUI_MAX && !on; t++) {
              if (gwins[t].open && !gwins[t].min && gw_pega(&gwins[t], (int)mx, (int)my))
                on = 1;
            }
            /* icone da pasta do desktop sem janela na frente: Abrir / Renomear */
            if (di >= 0 && !menu_open && z_empty(wins, (int)mx, (int)my)) {
              int t2, sobre = 0;
              for (t2 = 0; gwins && t2 < GUI_MAX && !sobre; t2++)
                if (gwins[t2].open && !gwins[t2].min && gw_pega(&gwins[t2], (int)mx, (int)my))
                  sobre = 1;
              if (!sobre) {
                if (desk_ren >= 0) desk_ren_commit();
                desk_mark_item(di);
                pop_kind = 1;
                pop_item = di;
                pop_open = 1;
                pop_x = (int)mx;
                pop_y = (int)my;
                pop_hot = 0;
                menu_open = 0;
                menu_cfg = 0;
                menu_tela = 0;
                note_file_menu = 0;
                need_draw = 1;
                prev_right = right;
                continue;
              }
            }
            if (!on) {
              if (desk_ren >= 0) desk_ren_commit();
              pop_kind = 0;
              pop_item = -1;
              pop_open = 1;
              pop_x = (int)mx;
              pop_y = (int)my;
              pop_hot = 0;
              menu_open = 0;
              menu_cfg = 0;
              menu_tela = 0;
              note_file_menu = 0;
              need_draw = 1;
            } else if (pop_open) {
              pop_open = 0;
              need_draw = 1;
            }
          }
          prev_right = right;
        }
        if (!need_draw && !dc.on) cursor_draw((int)mx, (int)my, col_cursor);
      }
      continue;
    }

    wm_key:
    {
      uint8_t sc = data;
      int kp = 0; /* Enter e / do teclado numerico: seguem como tecla comum */
      int syn = win_syn; /* != 0: tecla que sobrou do acento (win_pend) */
      win_syn = 0;
      int vt_to;
      /* Ctrl+F1..F12: telas do SO. Ctrl+F7 e esta. */
      vt_to = (!(sc & 0x80) && !kbd_e0 && kbd_ctrl_down()) ? vt_hotkey(sc) : -1;
      if (vt_to >= 0) {
        if (vt_to != VT_WIN) {
          win_vt_away(vt_to);
          pkt_idx = 0;
          shift_on = 0;
          need_draw = 1;
        }
        continue;
      }
      /* Ctrl+Backspace: sai do WIN e devolve a memoria do ambiente grafico.
       * Fica antes de qualquer janela, dialogo ou janela crua para nenhum
       * programa receber a combinacao. */
      if (!(sc & 0x80) && sc == 0x0E && kbd_ctrl_down()) {
        serial_puts("[visual] Ctrl+Backspace: fim do WIN\n");
        /* Antes de encerrar os programas: o que cada thread do Windows
         * espera. Quem sai pelo Ctrl+Backspace costuma ser quem viu um
         * programa parado (o Claude sem janela logo depois do boot). */
        wine_dump_waits();
        if (focus >= 0 && wins[focus].used && wins[focus].kind == WM_KIND_NOTE && note_dirty)
          note_save();
        win_session_free(wins);
        return 0;
      }
      /* PrintScreen (E0 2A E0 37): a tela inteira vai para
       * Z:\SAVE\SCREENSHOT em PNG. Alt+PrtSc (o teclado manda 54; alguns
       * mandam E0 37 com o Alt apertado): so a janela em foco, em
       * D:\TEMP\printscreenwindow-*.png e na area de transferencia
       * (prtsc_janela). Nenhuma janela recebe a tecla. */
      if (!(sc & 0x80) && ((kbd_e0 && sc == 0x37) || sc == 0x54)) {
        int alt = sc == 0x54 || at_held;
        kbd_e0 = 0;
        shift_on = 0;   /* o E0 2A da sequencia e um Shift falso */
        if (alt) prtsc_janela(wins, focus);
        else prtscr_save(0, 0);
        continue;
      }
      /* Ctrl+Shift+S: recorte. O RECORTE.EXE (\SODOS) congela a tela, o
       * usuario marca um retangulo com o rato e o pedaco vai para
       * D:\TEMP\printscreenpartial-*.png e para a area de transferencia
       * (k_clip_area). Nenhuma janela recebe a tecla. */
      if (!(sc & 0x80) && sc == 0x1F && !kbd_e0 && shift_on && kbd_ctrl_down()) {
        static uint32_t rec_t;
        char exe[DESK_PATH];
        uint32_t now = (uint32_t)irq_ticks();
        if (gui_raise_title("Recorte")) {
          need_draw = 1;
        } else if (rec_t && now - rec_t < 2000u) {
          /* aberto ha pouco, o painel ainda nao apareceu */
        } else if (desk_find("D:\\SODOS\\RECORTE.EXE", exe, (int)sizeof(exe))) {
          rec_t = now | 1u;
          autostart_launch = 1;   /* nao conta como abertura do usuario */
          wm_exec(wins, &focus, big, exe);
          autostart_launch = 0;
          need_draw = 1;
        } else {
          serial_puts("[visual] Ctrl+Shift+S: sem D:\\SODOS\\RECORTE.EXE\n");
          app_status_set("sem D:\\SODOS\\RECORTE.EXE");
        }
        continue;
      }
      /* Alt+Tab: troca de janela. O WINTAB.EXE mostra a pilha enquanto o Alt
       * esta apertado e soltar o Alt escolhe; nenhuma janela recebe o Tab. */
      if ((sc & 0x7F) == 0x38) {
        at_held = !(sc & 0x80);
        if (!at_held && at_on) at_alt = 0;
      }
      if (sc == 0x0F && !kbd_e0 && at_held) {
        if (!at_on) {
          at_on = 1;
          at_req = 1;
          at_tabs = 0;
          at_gid = -1;
          at_t0 = (uint32_t)irq_ticks();
        }
        at_alt = 1;
        at_tabs += shift_on ? -1 : 1;
        continue;
      }
      /* Tecla Win (E0 5B / E0 5C): apertar e soltar sem outra tecla no meio
       * abre ou fecha o WINMENU (wk_toca). Nenhuma janela recebe a tecla. */
      if (kbd_e0 && ((sc & 0x7F) == 0x5B || (sc & 0x7F) == 0x5C)) {
        kbd_e0 = 0;
        if (!(sc & 0x80)) {
          if (!wk_held) {
            wk_outra = 0;
            wk_limpo = 1;
          }
          wk_held = 1;
        } else {
          if (wk_held && !wk_outra) {
            wk_toca(wins, &focus, big);
            need_draw = 1;
          }
          wk_held = 0;
        }
        continue;
      }
      /* Win+Enter: nova BOX (o rato desenha o quadrado). Win+Shift+Enter:
       * apaga a BOX sob o rato. Nenhuma janela recebe a tecla. */
      if (wk_held && wk_limpo && !(sc & 0x80) && !kbd_e0 && sc == 0x1C && wk_gid() < 0 &&
          !kbd_ctrl_down() && !kbd_alt_down()) {
        wk_outra = 1;
        if (keymap_shift()) bx_apaga_sob((int)mx, (int)my);
        else bx_novo((int)mx, (int)my);
        need_draw = 1;
        continue;
      }
      /* Areas: Win+1..4, Win+Shift+1..4, Ctrl+Win+setas (com o menu da tecla Win
       * aberto ele fecha antes, devolvendo as janelas que escondeu) */
      if (wk_held && wk_limpo && !(sc & 0x80) && sc != 0xE0 && !kbd_alt_down() &&
          ((kbd_e0 && kbd_ctrl_down() && (sc == 0x4B || sc == 0x4D)) ||
           (!kbd_e0 && !kbd_ctrl_down() && sc >= 0x02 && sc < 0x02 + AV_N))) {
        wk_outra = 1;
        if (wk_gid() >= 0) wk_toca(wins, &focus, big);
        /* o Shift do teclado: o shift_on fica preso quando a soltura vai para
         * o programa do Command em foco (o Win+3 seguinte virava Win+Shift+3) */
        av_tecla(sc, keymap_shift(), prev_left);
        kbd_e0 = 0;
        need_draw = 1;
        continue;
      }
      /* Ctrl+Esc: o mesmo que a tecla Win (teclados e notebooks sem ela, ou
       * com ela presa pelo Fn). O Esc nao vai a janela nenhuma, nem o de
       * soltar: no desktop um Esc sozinho fecha o WIN. */
      if (!kbd_e0 && (sc & 0x7F) == SCANCODE_ESC && (kbd_ctrl_down() || ce_held)) {
        if (!(sc & 0x80)) {
          if (!ce_held) {
            wk_toca(wins, &focus, big);
            need_draw = 1;
          }
          ce_held = 1;
        } else {
          ce_held = 0;
        }
        continue;
      }
      /* Hotkey= do [Launcher] (WIN.CFG): abre ou fecha o LAUNCHER.EXE */
      if (launcher_tecla(wins, &focus, big, sc, kbd_e0)) {
        need_draw = 1;
        continue;
      }
      /* Shift/Ctrl/Alt nao contam para o BOX (Win+Shift+Enter), mas contam
       * como "outra tecla" para o WINMENU, como antes. */
      if (wk_held && !(sc & 0x80) && sc != 0xE0) {
        wk_outra = 1;
        if (sc != 0x2A && sc != 0x36 && sc != 0x1D && sc != 0x38) wk_limpo = 0;
      }
      /* Alt+F4: fecha a janela em foco, como o X do titulo. A de programa
       * recebe GUI_EV_CLOSE (o WINE faz dele o SC_CLOSE). Sem janela em foco
       * nao faz nada: o WIN nao fecha por aqui. */
      if (!(sc & 0x80) && sc == 0x3E && !kbd_e0 && (at_held || kbd_alt_down())) {
        if (gwins && gui_focus >= 0 && gui_focus < GUI_MAX && gwins[gui_focus].open) {
          if (!gwins[gui_focus].panel) gq_push(&gwins[gui_focus], GUI_EV_CLOSE, 0, 0, 0);
        } else if (focus >= 0 && focus < WM_MAX && wins[focus].used && !wins[focus].min) {
          int was_note = wins[focus].kind == WM_KIND_NOTE;
          task_forget_win(&wins[focus]);
          if (wins[focus].st) {
            kfree(wins[focus].st);
            wins[focus].st = 0;
          }
          if (app_win == &wins[focus]) app_win = 0;
          wins[focus].used = 0;
          if (was_note && note_dirty) note_save();
          note_file_menu = 0;
          note_dlg = 0;
          focus = -1;
          mn_focus_top();   /* o foco vai para a janela de tras */
          need_draw = 1;
        }
        continue;
      }
      /* F11 (sem Shift, Ctrl nem Alt): tela cheia na janela em foco, por cima
       * da barra de tarefas; de novo, volta ao que era. O programa nao recebe
       * a tecla. Com modificador o F11 segue para o programa, como antes. */
      if (!(sc & 0x80) && sc == 0x57 && !kbd_e0 && !kbd_alt_down() && !kbd_ctrl_down() &&
          !keymap_shift() && !note_dlg && !menu_open) {
        if (gwins && gui_focus >= 0 && gui_focus < GUI_MAX && gwins[gui_focus].open) {
          if (!gwins[gui_focus].panel && !gwins[gui_focus].min && !gwins[gui_focus].raw) {
            gw_toggle_full(gui_focus);
            need_draw = 1;
            continue;
          }
        } else if (focus >= 0 && focus < WM_MAX && wins[focus].used && !wins[focus].min) {
          wm_toggle_full(wins, focus, scale, title_h);
          need_draw = 1;
          continue;
        }
      }
      if (keymap_kp_nav(sc)) kbd_e0 = 1; /* NumLock desligado: vira seta, Home... */
      if (kbd_e0 && !(sc & 0x80)) kp = keymap_ext_char(sc);
      if (bxm_on()) {
        /* menu ou dialogo de uma BOX: o teclado e dele */
        if (sc == 0xE0) {
          kbd_e0 = 1;
          continue;
        }
        if (!(sc & 0x80) && sc != SCANCODE_LSHIFT && sc != SCANCODE_RSHIFT) {
          if (kbd_e0 && !kp) bxm_tecla(0, sc, wins);
          else bxm_tecla(syn ? syn : kp ? kp : win_keychar(sc), 0, wins);
          need_draw = 1;
        }
        kbd_e0 = 0;
        continue;
      }
      if (desk_ren >= 0) {
        /* nome de icone do desktop em edicao: o teclado e dele. Setas, Home,
         * End e Del (E0 + codigo) andam no nome; antes o E0 se perdia aqui. */
        if (sc == 0xE0) {
          kbd_e0 = 1;
          continue;
        }
        if (!(sc & 0x80) && sc != SCANCODE_LSHIFT && sc != SCANCODE_RSHIFT) {
          if (kbd_e0 && !kp) desk_ren_nav(sc);
          else desk_ren_key(syn ? syn : kp ? kp : win_keychar(sc));
          need_draw = 1;
        }
        kbd_e0 = 0;
        continue;
      }
      /* Programa rodando no Command em foco: as teclas sao dele (k_getc). */
      if (!(gwins && gui_focus >= 0 && gui_focus < GUI_MAX && gwins[gui_focus].open) &&
          focus >= 0 && wins[focus].used && wins[focus].kind == WM_KIND_CMD && wins[focus].st &&
          ((struct cmd_con*)wins[focus].st)->tty) {
        struct con_tty* ty = ((struct cmd_con*)wins[focus].st)->tty;
        if (sc == 0xE0) {
          kbd_e0 = 1;
          continue;
        }
        if (!(sc & 0x80) && sc != SCANCODE_LSHIFT && sc != SCANCODE_RSHIFT)
          tty_push(ty, syn ? syn : tty_key_of(sc, kbd_e0, kp));
        kbd_e0 = 0;
        continue;
      }
      if (kbd_e0 && !kp) {
        kbd_e0 = 0;
        if (!(sc & 0x80) && gwins && gui_focus >= 0 && gui_focus < GUI_MAX && gwins[gui_focus].open) {
          /* Setas, Home, End...: o ev[1] leva os modificadores (bit 0 Shift,
           * 1 Ctrl, 2 Alt). O WINE faz deles WM_KEYDOWN e GetKeyState: no
           * Chromium Ctrl+seta pula palavra e Shift+seta marca o texto. */
          int k = gui_key_ext(sc);
          int mods = (keymap_shift() ? 1 : 0) | (kbd_ctrl_down() ? 2 : 0) | (kbd_alt_down() ? 4 : 0);
          if (k) gq_push(&gwins[gui_focus], GUI_EV_KEY, mods, 0, k);
          continue;
        }
        if (note_dlg && !(sc & 0x80)) {
          if (sc == 0x4B && note_dlg_caret > 0) {
            note_dlg_sel = 0;
            note_dlg_caret--;
            need_draw = 1;
          } else if (sc == 0x4D && note_dlg_caret < note_dlg_len) {
            note_dlg_sel = 0;
            note_dlg_caret++;
            need_draw = 1;
          } else if (sc == 0x47) {
            note_dlg_sel = 0;
            note_dlg_caret = 0;
            need_draw = 1;
          } else if (sc == 0x4F) {
            note_dlg_sel = 0;
            note_dlg_caret = note_dlg_len;
            need_draw = 1;
          }
        } else if (!(sc & 0x80) && focus >= 0 && wins[focus].used && wins[focus].kind == WM_KIND_CMD) {
          struct cmd_con* cc = (struct cmd_con*)wins[focus].st;
          struct cmd_geo cg;
          int pg = 1;
          if (cc) {
            cmd_geom(&wins[focus], cc, title_h, scale, &cg);
            pg = cg.vis > 2 ? cg.vis - 1 : 1;
          }
          if (sc == 0x48) cmd_hist(&wins[focus], 1);
          else if (sc == 0x50) cmd_hist(&wins[focus], -1);
          else if (sc == 0x53) cmd_key(&wins[focus], 0x7f);
          else if (cc && sc == 0x49) cmd_scroll(cc, -pg);            /* PgUp */
          else if (cc && sc == 0x51) cmd_scroll(cc, pg);             /* PgDn */
          else if (cc && kbd_ctrl_down() && sc == 0x47) cmd_scroll(cc, -CMD_ROWS); /* Ctrl+Home */
          else if (cc && kbd_ctrl_down() && sc == 0x4F) cmd_scroll(cc, CMD_ROWS);  /* Ctrl+End */
          else if (cc && (sc == 0x4B || sc == 0x4D || sc == 0x47 || sc == 0x4F))
            cmd_move(cc, sc, keymap_shift());
          if (!wm_present_win(&wins[focus])) need_draw = 1;
        } else if (!(sc & 0x80) && focus >= 0 && wins[focus].used && wins[focus].kind == WM_KIND_NOTE) {
          int top = title_h + note_menubar_h(ch);
          if (sc == 0x53) {
            /* Del: apaga a marcacao ou o caractere sob o cursor */
            if (!note_del_sel() && note_caret < note_len) {
              note_anc = note_caret + 1;
              note_del_sel();
            }
          } else if (sc == 0x4B || sc == 0x4D || sc == 0x48 || sc == 0x50 ||
                     sc == 0x47 || sc == 0x4F) {
            note_move(&wins[focus], scale, sc, keymap_shift());
          }
          note_follow_caret(&wins[focus], top, scale);
          need_draw = 1;
        }
        continue;
      }
      kbd_e0 = 0;
      if (sc == 0xE0) {
        kbd_e0 = 1;
        continue;
      }
      if (sc == SCANCODE_LSHIFT || sc == SCANCODE_RSHIFT) {
        shift_on = 1;
        continue;
      }
      if (sc == (SCANCODE_LSHIFT | 0x80) || sc == (SCANCODE_RSHIFT | 0x80)) {
        shift_on = 0;
        continue;
      }
      if (sc & 0x80) continue;
      if (sc >= 128) continue;
      if (sc == SCANCODE_ESC) {
        if (bx_modo) {
          /* desenhando ou arrastando uma BOX: Esc so cancela (volta tudo) */
          bx_cancela(wins);
          app_status_set("BOX: cancelada");
          need_draw = 1;
          continue;
        }
        if (menu_open) {
          menu_open = 0;
          menu_cfg = 0;
          menu_tela = 0;
          need_draw = 1;
          continue;
        }
        if (note_dlg) {
          note_dlg = 0;
          need_draw = 1;
          continue;
        }
        if (note_file_menu) {
          note_file_menu = 0;
          need_draw = 1;
          continue;
        }
        if (mgr_menu) {
          mgr_menu = 0;
          need_draw = 1;
          continue;
        }
        if (gwins && gui_focus >= 0 && gui_focus < GUI_MAX && gwins[gui_focus].open) {
          gq_push(&gwins[gui_focus], GUI_EV_KEY, 0, 0, 27);
          continue;
        }
        if (focus >= 0 && wins[focus].used && wins[focus].kind == WM_KIND_CMD) {
          cmd_set_input((struct cmd_con*)wins[focus].st, "");
          if (!wm_present_win(&wins[focus])) need_draw = 1;
          continue;
        }
        if (focus >= 0 && wins[focus].used && wins[focus].kind == WM_KIND_NOTE && note_dirty)
          note_save();
        if (bx_sel >= 0) {
          /* no desktop, Esc solta a BOX em vez de fechar o WIN */
          bx_sel = -1;
          need_draw = 1;
          continue;
        }
        serial_puts("[visual] ESC\n");
        win_session_free(wins);
        return 0;
      }
      if (sc == SCANCODE_F2 && desk_kbd && desk_mark >= 0 && desk_mark < desk_n) {
        /* icone do desktop marcado pelo ultimo clique: F2 renomeia */
        desk_ren_start(desk_mark);
        need_draw = 1;
        continue;
      }
      if (((sc >= 0x3B && sc <= 0x44) || sc == 0x57 || sc == 0x58) && !kbd_alt_down() &&
          gwins && gui_focus >= 0 && gui_focus < GUI_MAX && gwins[gui_focus].open &&
          !note_dlg && !menu_open) {
        /* F1..F12 para o programa (GUI_KEY_F1 + n; ev[1] = Shift/Ctrl como
         * nas setas): F3 Localizar proxima e F5 Hora/Data no NOTEPAD, F2
         * renomear e F5 atualizar no Explorer. */
        int fn = sc <= 0x44 ? sc - 0x3B : 10 + (sc - 0x57);
        int mods = (keymap_shift() ? 1 : 0) | (kbd_ctrl_down() ? 2 : 0);
        gq_push(&gwins[gui_focus], GUI_EV_KEY, mods, 0, 0x111 + fn);
        continue;
      }
      if (sc == SCANCODE_F2) {
        if (focus >= 0 && wins[focus].used && wins[focus].kind == WM_KIND_NOTE) {
          note_save();
          note_set_title(&wins[focus]);
          need_draw = 1;
        }
        continue;
      }
      {
        char c = syn ? (char)syn : kp ? (char)kp : (char)win_keychar(sc);
        if (c == 27) {
          if (note_dlg) {
            note_dlg = 0;
            need_draw = 1;
            continue;
          }
          if (gwins && gui_focus >= 0 && gui_focus < GUI_MAX && gwins[gui_focus].open) {
            gq_push(&gwins[gui_focus], GUI_EV_KEY, 0, 0, 27);
            continue;
          }
          if (focus >= 0 && wins[focus].used && wins[focus].kind == WM_KIND_NOTE && note_dirty)
            note_save();
          serial_puts("[visual] ESC (map)\n");
          win_session_free(wins);
          return 0;
        }
        if (c == 0) continue;
        if (note_dlg) {
          if (c == '\b') {
            note_dlg_backspace();
            need_draw = 1;
          } else if (c == '\n' || c == '\r') {
            int ni = wm_find_kind(wins, WM_KIND_NOTE);
            if (ni >= 0) note_dlg_apply(&wins[ni]);
            else note_dlg = 0;
            need_draw = 1;
          } else if ((unsigned char)c >= 32 && (unsigned char)c != 127) {
            note_dlg_insert(c);
            need_draw = 1;
          }
          continue;
        }
        if (gwins && gui_focus >= 0 && gui_focus < GUI_MAX && gwins[gui_focus].open) {
          /* Enter chega como 13 e Ctrl+Enter como 10 (o LF do DOS): o
           * programa decide. O WINE.DLL faz dele o Ctrl+Enter do Windows
           * (quebra de linha no campo; sem campo, amplia por k_gui_max); quem
           * trata 10 como Enter (gui.c, Firefox) segue igual. */
          int k = (c == '\n') ? (kbd_ctrl_down() ? '\n' : '\r') : (unsigned char)c;
          /* Ctrl+letra chega como caractere de controle (Ctrl+C = 3), como no
           * terminal. Ctrl+V cola a area de transferencia do kernel como
           * teclas, a nao ser que o programa a trate (k_gui_clip). Ctrl+H, I,
           * J e M seriam Backspace, Tab e Enter: chegam como GUI_KEY_CTRL +
           * letra (0x148 = Ctrl+H, Substituir no NOTEPAD). Com o Ctrl, ev[1]
           * leva os modificadores (bit 0 Shift, 1 Ctrl): Ctrl+Shift+S. */
          {
            /* Enter, Tab e Backspace levam o Shift no ev[1] (bit 0), como as
             * setas: Shift+Enter quebra a linha nos programas do Windows. */
            int mods = (k == '\r' || k == '\t' || k == '\b') && keymap_shift() ? 1 : 0;
            if (kbd_ctrl_down()) {
              int l = (unsigned char)c | 0x20;
              if (l >= 'a' && l <= 'z') {
                if (l == 'v' && !gwins[gui_focus].clip) {
                  gui_paste_start(gui_focus);
                  continue;
                }
                mods = (keymap_shift() ? 1 : 0) | 2;
                k = l - 'a' + 1;
                if (l == 'h' || l == 'i' || l == 'j' || l == 'm') k = 0x140 + k;
              }
            }
            gq_push(&gwins[gui_focus], GUI_EV_KEY, mods, 0, k);
          }
          continue;
        }
        /* Ctrl+Enter numa janela do WIN: no Bloco de notas e quebra de linha
         * (segue abaixo, como o Enter); nas outras (Command no prompt,
         * gerenciador, configuracoes...) amplia ou restaura, como o botao ao
         * lado do X. Programa rodando no Command recebe a tecla (tty, acima). */
        if (c == '\n' && kbd_ctrl_down() && focus >= 0 && wins[focus].used &&
            !wins[focus].min && wins[focus].kind != WM_KIND_NOTE) {
          wm_toggle_max(&wins[focus], scale);
          need_draw = 1;
          continue;
        }
        /* Ctrl+C copia, Ctrl+X recorta, Ctrl+V cola e Ctrl+A marca tudo, no
         * Command e no Bloco de notas. A area de transferencia e a do kernel,
         * a mesma do prompt do DOS. */
        if (kbd_ctrl_down() && focus >= 0 && wins[focus].used &&
            (wins[focus].kind == WM_KIND_CMD || wins[focus].kind == WM_KIND_NOTE)) {
          int l = (unsigned char)c | 0x20;
          if (l == 'c' || l == 'x' || l == 'v' || l == 'a') {
            if (wins[focus].kind == WM_KIND_CMD && wins[focus].st) {
              struct cmd_con* cc = (struct cmd_con*)wins[focus].st;
              if (l == 'c' || l == 'x') cmd_clip_copy(cc);
              if (l == 'x' && !cc->busy) cmd_del_sel(cc);
              if (l == 'v') cmd_paste(cc);
              if (l == 'a' && !cc->busy) {
                cc->sel = 1;
                cc->ar = cc->n;
                cc->ac = cmd_plen_of(cc);
                cc->br = cc->n;
                cc->bc = cc->ac + cc->inlen;
                cc->cur = cc->inlen;
              }
            } else if (wins[focus].kind == WM_KIND_NOTE) {
              int a, b;
              if (note_missing) {
                note_buf[0] = '\0';
                note_len = 0;
                note_caret = 0;
                note_anc = -1;
                note_missing = 0;
              }
              if ((l == 'c' || l == 'x') && note_sel(&a, &b)) clip_set(note_buf + a, b - a);
              if (l == 'x') note_del_sel();
              if (l == 'v') {
                static char t[CLIP_MAX];
                int n = clip_get(t, (int)sizeof(t));
                note_del_sel();
                note_insert(t, n);
              }
              if (l == 'a') {
                note_anc = 0;
                note_caret = note_len;
              }
              note_follow_caret(&wins[focus], title_h + note_menubar_h(ch), scale);
            }
            need_draw = 1;
            continue;
          }
        }
        if (focus >= 0 && wins[focus].used && wins[focus].kind == WM_KIND_CMD) {
          if (cmd_key(&wins[focus], c)) {
            if (wins[focus].st) kfree(wins[focus].st);
            wins[focus].st = 0;
            wins[focus].used = 0;
            focus = wm_find_kind(wins, WM_KIND_MGR);
            if (focus < 0) focus = 0;
            need_draw = 1;
          } else if (c != '\n' && c != '\r' && !wm_present_win(&wins[focus])) {
            need_draw = 1; /* Enter: cmd_enter ja redesenhou */
          }
          continue;
        }
        if (!(focus >= 0 && wins[focus].used && wins[focus].kind == WM_KIND_NOTE))
          continue;
        if (note_missing) {
          note_buf[0] = '\0';
          note_len = 0;
          note_caret = 0;
          note_anc = -1;
          note_missing = 0;
        }
        if (c == '\b') {
          /* apaga a marcacao ou o caractere antes do cursor */
          if (!note_del_sel() && note_caret > 0) {
            note_anc = note_caret - 1;
            note_del_sel();
          }
          note_follow_caret(&wins[focus], title_h + note_menubar_h(ch), scale);
          need_draw = 1;
          continue;
        }
        if (c == '\n' || c == '\r') c = '\n';
        note_del_sel(); /* digitar troca o que esta marcado */
        note_insert(&c, 1);
        note_follow_caret(&wins[focus], title_h + note_menubar_h(ch), scale);
        need_draw = 1;
      }
    }
  }
}

