/* visual/eventos.c - preempcao das janelas de programa, entrada, latencia, gui_event.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ---------- preempcao das janelas de programa ----------
 * As tarefas do WIN sao cooperativas: um programa que calcula sem ceder a vez
 * (layout/JS do Firefox, por exemplo) prendia o laco do WIN, e com ele o
 * mouse, o teclado e a tela. No IRQ0, se a tarefa passou da fatia e o RIP
 * esta no codigo do proprio programa (nunca no kernel ou num driver), ela e
 * tirada da CPU como num k_yield. O estado SSE/AVX vai junto: outro programa
 * pode usa-lo enquanto esta espera. */
#define GUI_SLICE_MS 10
#define XS_MAX 4096
static volatile uint32_t task_slice_t0;
static int xs_mode = -1;      /* -1 = nao sondado, 0 = fxsave, 1 = xsave */
static uint32_t xs_lo, xs_hi; /* XCR0 */
static uint32_t gui_preempts;

/* Tarefa acordada passa na frente (task_pick) e tira a da vez depois de
 * WOKE_PREEMPT_MS em vez da fatia inteira (gui_preempt_tick). Para nao matar
 * de fome quem calcula, as escolhidas por "acordada" so passam na frente
 * enquanto somam menos de GUI_SLICE_MS e menos de WOKE_MAX_PICKS escolhas
 * seguidas (o irq_ticks e de 1 ms: uma acordada que roda microssegundos
 * somaria 0); dai uma volta normal do round-robin zera a conta (tasks_pump). */
#define WOKE_PREEMPT_MS 2
#define WOKE_MAX_PICKS 32
static uint32_t woke_ms;    /* tempo seguido das tarefas escolhidas por "acordada" */
static uint32_t woke_n;     /* ... e quantas escolhas seguidas */
static int pick_woke;       /* a ultima task_pick escolheu por "acordada" */
static uint32_t gui_woke_picks, gui_woke_preempts;

/* SET WINWOKE=0 desliga tudo isso (task_pick, a preempcao de 2 ms e o laco
 * do WIN voltam ao round-robin de antes do build 64), para comparar quando um
 * programa trava. Variavel nova numa struct com guardas (TROCA). */
static struct {
  uint64_t guarda0[4];
  volatile int off;
  uint64_t guarda1[4];
} WK;

void gui_woke_env_changed(void) {
  const char* v = env_get("WINWOKE");
  WK.off = v && v[0] == '0';
}

int gui_woke_off(void) { return WK.off; }

static int woke_budget(void) {
  return !WK.off && woke_ms < GUI_SLICE_MS && woke_n < WOKE_MAX_PICKS;
}

static int tasks_woken_other(int self) {
  int i;
  for (i = 0; i < task_n; i++)
    if (i != self && task_woken(&gtasks[i])) return 1;
  return 0;
}

/* Para o "smp": quantas vezes uma tarefa acordada foi escolhida e quantas
 * tirou a da vez antes do fim da fatia. */
void gui_woke_stats(uint32_t* picks, uint32_t* preempts) {
  if (picks) *picks = gui_woke_picks;
  if (preempts) *preempts = gui_woke_preempts;
}

static void xs_probe(void) {
  uint64_t cr4;
  uint32_t a, b, c, d;
  xs_mode = 0;
  __asm__ volatile ("mov %%cr4, %0" : "=r"(cr4));
  if (!(cr4 & (1u << 18))) return;              /* OSXSAVE */
  __asm__ volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0xD), "c"(0));
  if (b == 0 || b > XS_MAX) return;
  __asm__ volatile ("xgetbv" : "=a"(xs_lo), "=d"(xs_hi) : "c"(0));
  xs_mode = 1;
}

/* ---------- entrada esperando e latencia da entrada ----------
 * No tick (1 ms) so se olha se ha entrada esperando: o byte no 8042 ou o
 * relatorio do tablet USB do QEMU. Com entrada esperando, a tarefa GUI e
 * preemptada sem esperar o fim da fatia (gui_preempt_tick). lat_note marca
 * quando o WIN retirou o dado do hardware.
 *
 * WIN_INLAT_LOG 1: a cada 3 s vai para a serial o histograma da latencia
 * (chegada -> WIN le o dado), onde a CPU estava em cada tick (codigo do
 * programa, kernel a pedido dele, WIN) e o tempo do laco do WIN por parte.
 * Foi assim que se achou o LFB uncached (quadro de 38-197 ms). */
#define WIN_INLAT_LOG 0
static volatile uint32_t in_pend_t;   /* tick em que a entrada chegou; 0 = nada */
static uint32_t prof_pump, prof_draw, prof_frames, prof_poll;
#if WIN_INLAT_LOG
static uint32_t lat_n, lat_sum, lat_max, lat_hist[8];
static volatile uint32_t st_user, st_kern, st_host;
static uint32_t lat_rep_t;

static void lat_put(const char* k, uint32_t v) {
  char num[16];
  serial_puts(k);
  int32_to_string((int32_t)v, num, (int)sizeof(num));
  serial_puts(num);
}
#endif

static int input_peek(void) {
  if (ps2in_pending()) return 1;
  if (rit_run) return rq_has();
  if (mouse_abs_mode && tablet_td && !(tablet_td->sts & (1u << 23))) return 1;
  return 0;
}

/* Byte tirado da fila: a latencia conta desde a IRQ que o trouxe. */
static void in_note(uint32_t t) {
  uint32_t p = in_pend_t;
  if (t && (!p || (int32_t)(t - p) < 0)) in_pend_t = t;
  lat_note((uint32_t)irq_ticks());
}

static void lat_note(uint32_t now) {
#if WIN_INLAT_LOG
  static const uint32_t lim[7] = {2, 5, 10, 20, 50, 100, 200};
  uint32_t t0 = in_pend_t, d;
  int b = 0;
  in_pend_t = 0;
  if (t0) {
    d = now - t0;
    while (b < 7 && d >= lim[b]) b++;
    lat_hist[b]++;
    lat_n++;
    lat_sum += d;
    if (d > lat_max) lat_max = d;
  }
  if (now - lat_rep_t < 3000) return;
  lat_rep_t = now;
  if (!lat_n) return;
  lat_put("[inlat] n=", lat_n);
  lat_put(" media=", lat_sum / lat_n);
  lat_put(" max=", lat_max);
  lat_put(" ms | <2:", lat_hist[0]);
  lat_put(" <5:", lat_hist[1]);
  lat_put(" <10:", lat_hist[2]);
  lat_put(" <20:", lat_hist[3]);
  lat_put(" <50:", lat_hist[4]);
  lat_put(" <100:", lat_hist[5]);
  lat_put(" <200:", lat_hist[6]);
  lat_put(" >=200:", lat_hist[7]);
  lat_put(" | ticks prog=", st_user);
  lat_put(" kernel=", st_kern);
  lat_put(" win=", st_host);
  lat_put(" | pump=", prof_pump);
  lat_put(" desenho=", prof_draw);
  lat_put(" quadros=", prof_frames);
  lat_put(" poll=", prof_poll);
  serial_puts("\n");
  lat_n = lat_sum = lat_max = 0;
  for (b = 0; b < 8; b++) lat_hist[b] = 0;
  st_user = st_kern = st_host = 0;
  prof_pump = prof_draw = prof_frames = prof_poll = 0;
#else
  (void)now;
  in_pend_t = 0;
#endif
}

static void gui_preempt_now(struct gui_task* t, int irq);

static void gui_preempt_tick(uint64_t rip) {
  struct gui_task* t;
  if (host_on) {
    if (!in_pend_t && input_peek()) {
      uint32_t now = (uint32_t)irq_ticks();
      in_pend_t = now ? now : 1;
    }
#if WIN_INLAT_LOG
    if (task_cur < 0) st_host++;
    else if (mod_rip_preemptible(rip)) st_user++;
    else st_kern++;
#endif
  }
  if (task_cur < 0 || !host_on || !gtasks || sched_frozen()) return;
  t = &gtasks[task_cur];
  /* WAKE_NONE e a primeira fatia (ainda nao cedeu nenhuma vez): tambem vale.
   * Antes ficava de fora, e um programa que nao cedesse nela nunca mais
   * perdia a vez. */
  if (!t->used || t->wake == WAKE_DEAD) return;
  /* Entrada esperando (tecla, mouse): o WIN precisa da CPU ja, sem esperar a
   * fatia acabar. Outra tarefa acordada por futex tambem, depois de
   * WOKE_PREEMPT_MS (e so enquanto as acordadas tem a vez, ver woke_ms). */
  {
    uint32_t ran = (uint32_t)irq_ticks() - task_slice_t0;
    int early = 0;
    if (!in_pend_t && ran < GUI_SLICE_MS) {
      if (ran < WOKE_PREEMPT_MS || !woke_budget() || !tasks_woken_other(task_cur)) return;
      early = 1;
    }
    if (!mod_rip_preemptible(rip)) return;
    if (early) gui_woke_preempts++;
  }
  gui_preempt_now(t, 1);
}

/* Tira a tarefa t (a da vez) da CPU, com o SSE/AVX dela guardado. irq: veio
 * do IRQ0 (IF=0). */
static void gui_preempt_now(struct gui_task* t, int irq) {
  uint8_t* xs;
  int i;
  if (xs_mode < 0) xs_probe();
  /* Fora da pilha do programa: a de uma thread do Firefox pode ser pequena.
   * Uma area por tarefa basta: ela so e preemptada uma vez de cada vez. */
  if (!t->xs_raw) t->xs_raw = (uint8_t*)task_mem(XS_MAX + 64);
  if (!t->xs_raw) return;
  xs = (uint8_t*)(((uintptr_t)t->xs_raw + 63) & ~(uintptr_t)63);
  if (xs_mode) {
    for (i = 512; i < 576; i++) xs[i] = 0;      /* cabecalho XSAVE */
    __asm__ volatile ("xsave %0" : "=m"(*(uint8_t(*)[XS_MAX])xs) : "a"(xs_lo), "d"(xs_hi) : "memory");
  } else {
    __asm__ volatile ("fxsave %0" : "=m"(*(uint8_t(*)[512])xs) : : "memory");
  }
  gui_preempts++;
  /* O EOI ja foi: com IF=1 o desktop roda normal. Um IRQ aqui dentro cai no
   * kernel (RIP fora do programa) e so conta o tick. */
  if (irq) __asm__ volatile ("sti");
  gui_yield(WAKE_BUSY);
  if (irq) __asm__ volatile ("cli");
  if (xs_mode) {
    __asm__ volatile ("xrstor %0" : : "m"(*(uint8_t(*)[XS_MAX])xs), "a"(xs_lo), "d"(xs_hi) : "memory");
  } else {
    __asm__ volatile ("fxrstor %0" : : "m"(*(uint8_t(*)[512])xs) : "memory");
  }
}

/* Fim de um k_* de um programa no mundo (kt_thunk_leave), com o BKL. O IRQ0
 * so tira a vez de quem esta no codigo do proprio programa: um programa que
 * vive dentro dos k_* (chamada atras de chamada, ou esperando o BKL que as
 * threads do WINE disputam) quase nunca e pego ali, e o WIN inteiro parava
 * com ele (AIPANEL, 09/12/2026). Aqui vale a mesma regra do IRQ0, com o
 * endereco de volta no lugar do RIP. */
#define API_EXEC_MS 30000u
volatile uint32_t api_exec_t0;   /* httpd.c: tick em que a API abriu a linha; 0 = nenhuma */

static uint32_t api_exec_max(void) {
  const char* v = env_get("APITEMPO");   /* segundos; 0 = sem limite */
  uint32_t n = 0;
  if (!v || v[0] < '0' || v[0] > '9') return API_EXEC_MS;
  while (*v >= '0' && *v <= '9' && n < 86400u) n = n * 10u + (uint32_t)(*v++ - '0');
  return n * 1000u;
}

void gui_world_leave(uint64_t ret) {
  struct gui_task* t;
  uint32_t now;
  uint64_t fl;
  if (!host_on) return;
  now = (uint32_t)irq_ticks();
  if (task_cur < 0) {
    /* programa que a API do SODOS abriu direto no laco do WIN: o desktop
     * espera por ele. Passou do prazo, sai como num Ctrl+C (o DISKSYNC, que
     * nunca termina, prendeu o WIN em 09/12/2026). */
    uint32_t max;
    if (!api_exec_t0 || now - api_exec_t0 < 1000u) return;
    max = api_exec_max();
    if (!max || now - api_exec_t0 < max || !mod_rip_preemptible(ret)) return;
    serial_puts("[api] programa preso no laco do WIN: encerrado\n");
    puts_k("\n*** Encerrado: segurou o WIN tempo demais. Use COMMAND (ou SET APITEMPO).\n");
    mod_exit(MOD_EXIT_BREAK);
    return;
  }
  if (!in_pend_t && now - task_slice_t0 < GUI_SLICE_MS) return;
  /* O sched_in_yield nao conta: a primeira fatia de um programa aberto pela
   * API roda com ele ligado (httpd_poll dentro do sched_yield). */
  if (!gtasks || sched_frozen() || fs_held_by_me()) return;
  t = &gtasks[task_cur];
  if (!t->used || t->wake == WAKE_DEAD) return;
  __asm__ volatile ("pushfq; popq %0" : "=r"(fl));
  if (!(fl & 0x200u) || !mod_rip_preemptible(ret)) return;
  gui_preempt_now(t, 0);
}

/* Olhada na fila sem esperar (k_gui_event com prazo 0) que achou a fila
 * vazia: so cede a vez depois de GUI_POLL_FREE olhadas ou GUI_POLL_FREE_MS
 * na mesma vez da tarefa. O Firefox olha a fila entre um evento do Gecko e
 * outro (nsBaseAppShell -> PumpEvents): ceder sempre custava uma volta do
 * laco do WIN (ate o proximo tique, ~1 ms) por evento, milhares por pagina.
 * Quem so fica olhando a fila em laco ainda cede logo, e a preempcao do IRQ0
 * (entrada esperando, fim da fatia) vale para o resto. A contagem recomeca a
 * cada vez (task_slice_t0 muda quando a tarefa volta a CPU). */
#define GUI_POLL_FREE 64
#define GUI_POLL_FREE_MS 2
static uint32_t poll_free_t0;
static int poll_free_n;

static int gui_event_coop(int* ev, int timeout_ms) {
  uint32_t t0 = net_ms();
  int i;
  for (i = 0; i < 4; i++) ev[i] = 0;
  if (!gui_ok()) {
    /* sem janela: quem insiste num laco nao pode prender o WIN. A volta
     * tambem repoe a janela corrente (gui_ix) da tarefa. */
    gui_yield(WAKE_POLL);
    if (!gui_ok()) return -1;
  }
  for (;;) {
    if (gui.ask_close) {
      gui.ask_close = 0;
      ev[0] = GUI_EV_CLOSE;
      return GUI_EV_CLOSE;
    }
    if (gui_q_pop(ev)) return ev[0];
    if (timeout_ms == 0) {
      if (poll_free_t0 != task_slice_t0) {
        poll_free_t0 = task_slice_t0;
        poll_free_n = 0;
      }
      if (++poll_free_n <= GUI_POLL_FREE &&
          (uint32_t)irq_ticks() - task_slice_t0 < GUI_POLL_FREE_MS)
        return GUI_EV_NONE;
      gui_yield(WAKE_POLL);
      if (!gui_ok()) return -1;
      if (gui.ask_close) {
        gui.ask_close = 0;
        ev[0] = GUI_EV_CLOSE;
        return GUI_EV_CLOSE;
      }
      if (gui_q_pop(ev)) return ev[0];
      return GUI_EV_NONE;
    }
    if (timeout_ms > 0) {
      /* WAKE_BLOCK so acorda com evento: o prazo nunca venceria */
      if ((int)(net_ms() - t0) >= timeout_ms) return GUI_EV_NONE;
      gui_yield(WAKE_POLL);
    } else {
      gui_yield(WAKE_BLOCK);
    }
    if (!gui_ok()) return -1;
  }
}

/* Espera um evento ate timeout_ms (-1 = sem limite). 0 = nada aconteceu. */
int gui_event(int* ev, int timeout_ms) {
  /* Thread de programa: so tira da fila da janela dela, sem esperar (quem
   * espera e o k_gui_event, fora do gui_thread_enter). O caminho sem WIN
   * abaixo le o teclado e o mouse direto: e so do mundo. */
  if (kt_in_thread()) {
    ev[0] = ev[1] = ev[2] = ev[3] = 0;
    if (!gui_ok()) return -1;
    if (gui.ask_close) {
      gui.ask_close = 0;
      ev[0] = GUI_EV_CLOSE;
      return GUI_EV_CLOSE;
    }
    return gui_q_pop(ev);
  }
  if (host_on && task_cur >= 0) return gui_event_coop(ev, timeout_ms);
  uint32_t t0 = net_ms();
  int i;
  for (i = 0; i < 4; i++) ev[i] = 0;
  if (!gui.open) return -1;
  for (;;) {
    uint8_t scb = 0;
    int from_abs = 0;
    int kind;
    if (gui.ask_close) {
      gui.ask_close = 0;
      ev[0] = GUI_EV_CLOSE;
      return GUI_EV_CLOSE;
    }
    if (gui_q_pop(ev)) return ev[0];
    kind = input_poll(gui.pkt, &gui.pkt_idx, &scb, &from_abs);
    if (kind < 0) {
      if (timeout_ms >= 0 && (int)(net_ms() - t0) >= timeout_ms) return GUI_EV_NONE;
      __asm__ volatile ("pause");
      continue;
    }
    if (kind == 0 && gui.raw == 1) {
      ev[0] = GUI_EV_SCAN;
      ev[3] = scb;
      return GUI_EV_SCAN;
    }
    if (kind == 1) {
      int left, right, x, y;
      int dz = mouse_wheel();
      if (!from_abs)
        sys_mouse_place(sys_mx + (int8_t)gui.pkt[1], sys_my - (int8_t)gui.pkt[2]);
      if (chrome_menu && *chrome_menu) gui_present();
      else cursor_draw((int)sys_mx, (int)sys_my, sys_cursor_col());
      left = gui.pkt[0] & 1;
      right = (gui.pkt[0] >> 1) & 1;
      x = (int)sys_mx - gui.ox;
      y = (int)sys_my - (gui.oy + gui.title_h);
      ev[1] = x;
      ev[2] = y;
      if (gui.raw == 1 && !gui.drag) {
        int btn = gui.pkt[0] & 7;
        int inside = x >= 0 && y >= 0 && x < gui.cw && y < gui.ch;
        if (inside || gui.raw_btn) {
          gui.raw_btn = btn && (gui.raw_btn || inside);
          ev[0] = GUI_EV_MOVE;
          ev[3] = btn;
          return GUI_EV_MOVE;
        }
      }
      if (gui.drag) {
        if (left) {
          gui_move_to((int)sys_mx, (int)sys_my);
          gui_present();
        } else {
          gui.drag = 0;
          gui.prev_left = 0;
        }
        continue;
      }
      if ((left || right) && !gui.prev_left) {
        int close_s = gui.title_h - 4;
        int hit = 0;
        gui.prev_left = 1;
        tb_direito = right && !left;
        if (chrome_click) hit = chrome_click((int)sys_mx, (int)sys_my);
        tb_direito = 0;
        if (hit == 2) {
          ev[0] = GUI_EV_CLOSE;
          return GUI_EV_CLOSE;
        }
        if (hit == 1) {
          gui_present();
          continue;
        }
        if (wm_pt((int)sys_mx, (int)sys_my, gui.ox + gui.cw - close_s - 2, gui.oy + 2,
                  close_s, close_s)) {
          ev[0] = GUI_EV_CLOSE;
          return GUI_EV_CLOSE;
        }
        if (wm_pt((int)sys_mx, (int)sys_my, gui.ox, gui.oy, gui.cw, gui.title_h)) {
          gui.drag = 1;
          gui.drag_ox = (int)sys_mx - gui.ox;
          gui.drag_oy = (int)sys_my - gui.oy;
          continue;
        }
        if (y < 0 || x < 0 || x >= gui.cw || y >= gui.ch) continue;
        ev[0] = GUI_EV_DOWN;
        ev[3] = left ? 1 : 2;
        return GUI_EV_DOWN;
      }
      if (!left && !right && gui.prev_left) {
        gui.prev_left = 0;
        ev[0] = GUI_EV_UP;
        return GUI_EV_UP;
      }
      if (left && gui.prev_left && (from_abs || (int8_t)gui.pkt[1] || (int8_t)gui.pkt[2])) {
        ev[0] = GUI_EV_DRAG;
        return GUI_EV_DRAG;
      }
      if (dz && x >= 0 && y >= 0 && x < gui.cw && y < gui.ch) {
        ev[0] = GUI_EV_WHEEL;
        ev[3] = dz;
        return GUI_EV_WHEEL;
      }
      continue;
    }
    {
      int k = 0;
      if (!gui_key_event(scb, &k)) continue;
      ev[0] = GUI_EV_KEY;
      ev[3] = k;
      return GUI_EV_KEY;
    }
  }
}

/* Esvazia a fila do controlador. O cursor acompanha cada pacote.
 * So tecla, clique novo e fechar entram na fila: o soltar do clique que
 * comecou o carregamento nao pode cancela-lo. */
static void gui_idle(void) {
  int n, moved = 0, touch = 0, dragged = 0;
  if (!gui.open || gui_painting) return;
  for (n = 0; n < 24; n++) {
    uint8_t scb = 0;
    int from_abs = 0;
    int kind = input_poll(gui.pkt, &gui.pkt_idx, &scb, &from_abs);
    if (kind < 0) break;
    if (kind == 0) {
      int key = 0;
      if (gui.raw == 1) gui_q_push(GUI_EV_SCAN, 0, 0, scb);
      else if (gui_key_event(scb, &key)) gui_q_push(GUI_EV_KEY, 0, 0, key);
      continue;
    }
    moved = 1;
    {
      int dz = mouse_wheel();
      if (!from_abs)
        sys_mouse_place(sys_mx + (int8_t)gui.pkt[1], sys_my - (int8_t)gui.pkt[2]);
      if (gui.raw == 1 && !gui.drag) {
        int rx = (int)sys_mx - gui.ox, ry = (int)sys_my - (gui.oy + gui.title_h);
        int btn = gui.pkt[0] & 7;
        int inside = rx >= 0 && ry >= 0 && rx < gui.cw && ry < gui.ch;
        if (inside || gui.raw_btn) {
          gui.raw_btn = btn && (gui.raw_btn || inside);
          gq_push_move(&gui, rx, ry, btn);
          continue;
        }
      }
      if (dz) {
        int wx = (int)sys_mx - gui.ox, wy = (int)sys_my - (gui.oy + gui.title_h);
        if (wx >= 0 && wy >= 0 && wx < gui.cw && wy < gui.ch) gui_q_push(GUI_EV_WHEEL, wx, wy, dz);
      }
    }
    {
      int left = gui.pkt[0] & 1;
      int right = (gui.pkt[0] >> 1) & 1;
      if ((left || right) && !gui.prev_left) menu_fora((int)sys_mx, (int)sys_my);
      if ((left || right) && !gui.prev_left) {
        int close_s = gui.title_h - 4;
        int x = (int)sys_mx - gui.ox;
        int y = (int)sys_my - (gui.oy + gui.title_h);
        int hit = 0;
        gui.prev_left = 1;
        tb_direito = right && !left;
        if (chrome_click) hit = chrome_click((int)sys_mx, (int)sys_my);
        tb_direito = 0;
        if (hit == 2) {
          gui_q_push(GUI_EV_CLOSE, 0, 0, 0);
          touch = 1;
        } else if (hit == 1) {
          touch = 1;
        } else if (wm_pt((int)sys_mx, (int)sys_my, gui.ox + gui.cw - close_s - 2,
                         gui.oy + 2, close_s, close_s)) {
          gui_q_push(GUI_EV_CLOSE, 0, 0, 0);
        } else if (wm_pt((int)sys_mx, (int)sys_my, gui.ox, gui.oy, gui.cw, gui.title_h)) {
          gui.drag = 1;
          gui.drag_ox = (int)sys_mx - gui.ox;
          gui.drag_oy = (int)sys_my - gui.oy;
        } else if (y >= 0 && x >= 0 && x < gui.cw && y < gui.ch) {
          gui_q_push(GUI_EV_DOWN, x, y, left ? 1 : 2);
        }
      } else if (gui.drag && left) {
        gui_move_to((int)sys_mx, (int)sys_my);
        dragged = 1;
      } else if (!left && !right) {
        gui.drag = 0;
        gui.prev_left = 0;
      }
    }
  }
  if (touch || dragged) gui_present();
  else if (moved) cursor_draw((int)sys_mx, (int)sys_my, sys_cursor_col());
}

static int g_drag = -1;
static int g_drag_ox, g_drag_oy;
/* janela de programa sendo redimensionada pelo canto (contorno g_rs_*) */
static int g_rs = -1;
static int g_rs_x, g_rs_y, g_rs_w, g_rs_h;
static int g_cap = -1;
static int g_rcap = -1; /* janela de programa que recebeu o botao direito */

