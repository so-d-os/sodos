/* visual/rit.c - RIT (Raw Input Thread) e input_poll.
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* ===========================================================================
 * RIT - Raw Input Thread (como a do Windows: win32k!RawInputThread).
 *
 * Uma thread do kernel de tempo real, presa a ultima CPU (reservada para ela
 * com 3+ CPUs; kt_thread_create_rt), que nunca pega o BKL. Ela:
 * - acorda na hora pela IRQ1/IRQ12 (ps2in_kick) e pelo MSI do xHCI (vetor
 *   0xF5); sem MSI olha o anel do xHCI e o tablet UHCI a cada 1 ms;
 * - le o mouse (PS/2, tablet UHCI do QEMU, mouse USB) e as teclas USB (que
 *   vao para a fila do PS/2, com a repeticao);
 * - move a seta na tela ela mesma (rc_*, acima), sem esperar o mundo;
 * - poe cada evento do mouse na rq (posicao absoluta, botoes, roda, tick de
 *   chegada) e acorda o mundo (kt_world_kick; o laco do WIN preempta o
 *   programa da vez quando ha entrada, gui_preempt_tick);
 * - o mundo, ao tirar o evento (input_poll), da boost de primeiro plano as
 *   threads do programa em foco (kt_boost_pid).
 * SET RIT=0 desliga (volta o caminho antigo, o mundo le tudo); RIT mostra a
 * latencia (chegada -> o WIN recebe) e os contadores.
 * ------------------------------------------------------------------------- */
static volatile uint32_t in_pend_t;   /* definida mais abaixo (gui_preempt_tick) */
#define RQ_N 256
struct rin {
  int32_t x, y;
  uint8_t btn;
  int8_t dz;
  uint16_t pad;
  uint32_t t;       /* tick de chegada (IRQ ou leitura do relatorio) */
};
static struct rin rq[RQ_N];
static volatile uint32_t rq_head, rq_tail;    /* produtor: RIT; consumidor: mundo */
static volatile int rit_word, rit_busy;
static int rit_tid, rit_cpu = -1, rit_msi, rit_tried;
static int rit_btn;
static uint8_t rit_pkt[3];
static int rit_pkt_i;
static uint32_t rit_wakes, rit_ev, rit_drop, rit_kicks, rit_irqs, rit_usb_t;
/* latencia: chegada -> o mundo recebe (mouse e teclado), em ms */
static uint32_t rl_n[2], rl_sum[2], rl_max[2], rl_hist[2][7];
static uint32_t rit_focus_pid(void);   /* abaixo (gwins) */

static void rl_note(int k, uint32_t t) {
  static const uint32_t lim[6] = {1, 2, 5, 10, 20, 50};
  uint32_t d;
  int b = 0;
  if (!t) return;
  d = (uint32_t)irq_ticks() - t;
  if (d > 100000u) return;
  while (b < 6 && d >= lim[b]) b++;
  rl_hist[k][b]++;
  rl_n[k]++;
  rl_sum[k] += d;
  if (d > rl_max[k]) rl_max[k] = d;
}

static int rq_has(void) {
  return __atomic_load_n(&rq_head, __ATOMIC_ACQUIRE) != rq_tail;
}

/* Novo estado do mouse: posicao (ja na tela), botoes, roda. */
static void rit_emit(int32_t x, int32_t y, int btn, int dz, uint32_t t) {
  uint32_t h = rq_head;
  struct rin* e;
  if (gfx_w && x >= (int32_t)gfx_w) x = (int32_t)gfx_w - 1;
  if (gfx_h && y >= (int32_t)gfx_h) y = (int32_t)gfx_h - 1;
  if (x < 0) x = 0;
  if (y < 0) y = 0;
  rit_x = x;
  rit_y = y;
  rit_btn = btn;
  if (h - __atomic_load_n(&rq_tail, __ATOMIC_ACQUIRE) >= RQ_N) {
    rit_drop++;            /* o mundo parado ha muito: a posicao segue no rit_x */
    return;
  }
  e = &rq[h % RQ_N];
  e->x = x;
  e->y = y;
  e->btn = (uint8_t)btn;
  e->dz = (int8_t)(dz > 3 ? 3 : dz < -3 ? -3 : dz);
  e->t = t ? t : 1u;
  __atomic_store_n(&rq_head, h + 1, __ATOMIC_RELEASE);
  rit_ev++;
}

/* A seta para rit_x,rit_y, se a RIT cuida dela e o mundo nao esta
 * desenhando na tela. Ocupado (copia do quadro): o quadro a desenha. */
static void rit_cursor(void) {
  uint64_t f;
  if (!rit_cur_on) return;
  if (!rc_try(&f)) {
    rc_busy++;
    return;
  }
  if (rc_active() && !rc_hidden && (!cursor_saved || old_mx != rit_x || old_my != rit_y)) {
    rc_restore();
    rc_draw((int)rit_x, (int)rit_y);
  }
  rc_drop(f);
}

/* Tablet UHCI (QEMU -device usb-tablet): o relatorio do TD, se chegou. */
static int rit_tablet(uint32_t now) {
  struct uhci_td* td = tablet_td;
  uint32_t sts;
  int n, z = 0;
  uint32_t x, y;
  if (!mouse_abs_mode || !td) return 0;
  sts = td->sts;
  __asm__ volatile ("" ::: "memory");
  if (sts & (1u << 23)) {
    if (uhci_q && !usb_ctrl_busy && (uhci_q->elem & ~0xFu) != ((uint32_t)(uintptr_t)td & ~0xFu))
      uhci_q->elem = (uint32_t)(uintptr_t)td;
    return 0;
  }
  if (sts & ((1u << 22) | (1u << 21) | (1u << 20) | (1u << 18))) {
    td->token &= ~(1u << 19);
    tablet_rearm();
    return 0;
  }
  n = (int)(sts & 0x7FFu) + 1;
  if (n < 5 || gfx_w < 2 || gfx_h < 2) {
    tablet_rearm();
    return 0;
  }
  x = (uint32_t)usb_report[1] | ((uint32_t)usb_report[2] << 8);
  y = (uint32_t)usb_report[3] | ((uint32_t)usb_report[4] << 8);
  if (x > 32767u) x = 32767u;
  if (y > 32767u) y = 32767u;
  if (n >= 6) {
    z = -(int)(int8_t)usb_report[5];
    if (z >= 120) z = 1;
    else if (z <= -120) z = -1;
  }
  rit_emit((int32_t)((x * (gfx_w - 1u)) / 32767u), (int32_t)((y * (gfx_h - 1u)) / 32767u),
           usb_report[0] & 7, z, now);
  tablet_rearm();
  return 1;
}

/* Uma volta: tudo o que chegou vira evento; a seta anda; o mundo acorda. */
static void rit_pump(void) {
  uint32_t now = (uint32_t)irq_ticks();
  uint32_t ev0 = rit_ev, t;
  uint8_t b;
  int dx, dy, dz, bt, key = ps2in_kbd_has();
  /* mouse PS/2: pacotes de 3 bytes (9 bits de deslocamento) */
  while (ps2in_aux_pop(&b, &t)) {
    if (mouse_abs_mode) continue;          /* tablet USB manda; PS/2 e eco */
    if (rit_pkt_i > 0) {
      rit_pkt[rit_pkt_i++] = b;
      if (rit_pkt_i < 3) continue;
      rit_pkt_i = 0;
      dx = (int)rit_pkt[1] - ((rit_pkt[0] & 0x10) ? 256 : 0);
      dy = (int)rit_pkt[2] - ((rit_pkt[0] & 0x20) ? 256 : 0);
      if (rit_pkt[0] & 0xC0) dx = dy = 0;  /* estouro: descarta o movimento */
      rit_emit(rit_x + dx, rit_y - dy, rit_pkt[0] & 7, 0, t);
      continue;
    }
    if (b & 0x08) {                        /* bit 3: primeiro byte */
      rit_pkt[0] = b;
      rit_pkt_i = 1;
    }
  }
  (void)rit_tablet(now);
  /* USB: relatorios do mouse; as teclas vao para a fila do PS/2 */
  while (xhci_rit_poll(&dx, &dy, &dz, &bt)) {
    rit_usb_t = now;
    rit_emit(rit_x + dx, rit_y + dy, bt, -dz, now);
  }
  /* Touchpad I2C (notebooks sem mouse PS/2): o pino do GPIO diz se ha relatorio */
  while (i2chid_poll(&dx, &dy, &dz, &bt)) {
    rit_usb_t = now;
    rit_emit(rit_x + dx, rit_y + dy, bt, -dz, now);
  }
  if (!key && ps2in_kbd_has()) key = 1;    /* tecla USB recem-chegada */
  if (rit_ev != ev0) rit_cursor();
  if (rit_ev != ev0 || key) {
    if (!in_pend_t) in_pend_t = now ? now : 1;
    rit_kicks++;
    kt_world_kick();
  }
}

/* IRQ1/IRQ12 (CPU0) e MSI do xHCI: acorda a RIT. */
static void rit_kick(void) {
  if (!rit_tid) return;
  rit_word = 1;
  kt_futex_wake(&rit_word, 1);
}
void rit_irq(void) {
  rit_irqs++;
  xhci_rit_ack();
  rit_kick();
}

static int rit_main(void* arg) {
  (void)arg;
  for (;;) {
    int ms;
    if (!rit_run) {
      kt_futex_wait(&rit_word, 0, 100);
      rit_word = 0;
      continue;
    }
    /* Sem MSI o anel do xHCI e o tablet so se veem olhando: 1 ms. Com MSI
     * (ou so PS/2) a interrupcao acorda; 50 ms e so rede de seguranca. */
    ms = ((!rit_msi && xhci_rit_wanted()) || mouse_abs_mode || i2chid_wanted()) ? 1 : 50;
    if (!rit_word) kt_futex_wait(&rit_word, 0, ms);
    rit_word = 0;
    __atomic_store_n(&rit_busy, 1, __ATOMIC_SEQ_CST);
    if (rit_run) {
      rit_wakes++;
      rit_pump();
    }
    __atomic_store_n(&rit_busy, 0, __ATOMIC_SEQ_CST);
  }
  return 0;
}

/* Entrada no WIN: liga (e cria, na primeira vez) a RIT. */
static void rit_start(void) {
  const char* e = env_get("RIT");
  const char* ec = env_get("RITCUR");
  int n = kt_online_count();
  if (e && e[0] == '0') return;
  if (!rit_tid && !rit_tried) {
    rit_tried = 1;
    if (n < 2) {
      serial_puts("[rit] uma CPU so: o mundo le a entrada como antes\n");
      return;
    }
    rit_cpu = n - 1;
    {
      const char* er = env_get("RITRES");   /* SET RITRES=0: CPU dividida */
      rit_tid = kt_thread_create_rt(rit_main, 0, 16384, rit_cpu, !(er && er[0] == '0'));
    }
    if (rit_tid <= 0) {
      rit_tid = 0;
      serial_puts("[rit] thread nao criada: o mundo le a entrada como antes\n");
      return;
    }
    ps2in_kick = rit_kick;
    {
      uint32_t apic = smp_apic_id(rit_cpu);
      if (apic != 0xFFFFFFFFu) rit_msi = xhci_rit_irq(apic, 0xF5);
    }
    serial_puts("[rit] RIT na CPU ");
    serial_hex32((uint32_t)rit_cpu);
    serial_puts((kt_rt_mask() >> rit_cpu) & 1u ? " (reservada)" : " (dividida)");
    serial_puts(rit_msi ? ", xHCI por MSI\n" : ", sem MSI (USB/tablet por polling de 1 ms, PS/2 pela IRQ)\n");
  }
  if (!rit_tid) return;
  rq_tail = rq_head;
  rit_pkt_i = 0;
  rit_x = sys_mx < 0 ? 0 : sys_mx;
  rit_y = sys_my < 0 ? 0 : sys_my;
  rit_cur_on = !(ec && ec[0] == '0');
  {
    uint64_t f = rc_take();
    cursor_saved = 0;          /* o que estava salvo era do mundo */
    rc_hidden = 1;             /* ate o primeiro quadro */
    rit_run = 1;
    rc_drop(f);
  }
  rit_kick();
}

/* Saida do WIN (troca de modo, volta ao DOS): a seta e do mundo de novo. */
static void rit_stop(void) {
  uint64_t f;
  uint32_t spins = 0;
  if (!rit_run) return;
  f = rc_take();
  if (rc_active() && cursor_saved) rc_restore();
  cursor_saved = 0;
  rit_run = 0;
  rc_drop(f);
  while (__atomic_load_n(&rit_busy, __ATOMIC_SEQ_CST) && spins++ < 50000000u) __builtin_ia32_pause();
}

/* Ctrl+Fn saindo do WIN (kernel/vt.c): a seta sai antes da tela de texto. */
void rit_vt_leave(void) {
  if (rit_run) rc_hide(0);
}

int cmd_rit(int argc, char** argv) {
  static const char* nm[2] = {"mouse  ", "teclado"};
  static const char* bk[7] = {"<1", "<2", "<5", "<10", "<20", "<50", ">=50"};
  char num[16];
  int k, b;
  (void)argc;
  (void)argv;
  if (!rit_tid) {
    puts_k("RIT desligada (SET RIT=0, uma CPU so, ou o WIN ainda nao abriu)\n");
    return 0;
  }
  puts_k("RIT: CPU ");
  int32_to_string(rit_cpu, num, (int)sizeof num);
  puts_k(num);
  puts_k((kt_rt_mask() >> rit_cpu) & 1u ? " reservada" : " dividida");
  puts_k(rit_msi ? ", xHCI por MSI"
                 : ((xhci_rit_wanted() || mouse_abs_mode) ? ", USB/tablet por polling 1 ms"
                                                           : ", PS/2 pela IRQ"));
  puts_k(rit_run ? ", ligada" : ", parada (fora do WIN)");
  puts_k(rit_cur_on ? ", seta da RIT\n" : ", seta do mundo\n");
  {
    /* por que a seta e (ou nao e) da RIT neste modo de video */
    char m[96];
    int i = 0;
    const char* parts[9] = {gfx_live ? "" : " sem-gfx_live", gfx_bochs ? "" : " 8bits",
                            gpu_drv ? " driver-placa" : "", gpu_hwcur ? " cursor-placa" : "",
                            gfx_wide ? " tela-larga" : "", (gfx_back || gfx_dbuf) ? "" : " sem-back",
                            vt_win_fg() ? "" : " WIN-ao-fundo", rc_hidden ? " escondida" : "",
                            gfx_dbuf ? " pagina-dupla" : (gfx_back ? " back-buffer" : "")};
    int k2, j;
    m[0] = 0;
    for (k2 = 0; k2 < 9; k2++)
      for (j = 0; parts[k2][j] && i < (int)sizeof m - 1; j++) m[i++] = parts[k2][j];
    m[i] = 0;
    puts_k("  modo:");
    puts_k(m[0] ? m : " ok");
    puts_k("\n");
  }
  puts_k("  voltas=");
  int32_to_string((int32_t)rit_wakes, num, (int)sizeof num);
  puts_k(num);
  puts_k(" eventos=");
  int32_to_string((int32_t)rit_ev, num, (int)sizeof num);
  puts_k(num);
  puts_k(" perdidos=");
  int32_to_string((int32_t)rit_drop, num, (int)sizeof num);
  puts_k(num);
  puts_k(" msi=");
  int32_to_string((int32_t)rit_irqs, num, (int)sizeof num);
  puts_k(num);
  puts_k(" seta=");
  int32_to_string((int32_t)rc_draws, num, (int)sizeof num);
  puts_k(num);
  puts_k(" seta-ocupada=");
  int32_to_string((int32_t)rc_busy, num, (int)sizeof num);
  puts_k(num);
  puts_k("\n  latencia chegada -> WIN (ms):\n");
  for (k = 0; k < 2; k++) {
    puts_k("  ");
    puts_k(nm[k]);
    puts_k(" n=");
    int32_to_string((int32_t)rl_n[k], num, (int)sizeof num);
    puts_k(num);
    puts_k(" media=");
    int32_to_string(rl_n[k] ? (int32_t)(rl_sum[k] / rl_n[k]) : 0, num, (int)sizeof num);
    puts_k(num);
    puts_k(" max=");
    int32_to_string((int32_t)rl_max[k], num, (int)sizeof num);
    puts_k(num);
    puts_k(" |");
    for (b = 0; b < 7; b++) {
      puts_k(" ");
      puts_k(bk[b]);
      puts_k(":");
      int32_to_string((int32_t)rl_hist[k][b], num, (int)sizeof num);
      puts_k(num);
    }
    puts_k("\n");
  }
  if (argc > 1 && (argv[1][0] == 'z' || argv[1][0] == 'Z')) {
    for (k = 0; k < 2; k++) {
      rl_n[k] = rl_sum[k] = rl_max[k] = 0;
      for (b = 0; b < 7; b++) rl_hist[k][b] = 0;
    }
    puts_k("  (latencias zeradas)\n");
  }
  return 0;
}

/* O mundo tira um evento do mouse da RIT. Movimentos seguidos sem mudar
 * botao nem roda viram um so (a posicao mais nova). */
static int rit_take(uint8_t packet[3], int* abs_pos) {
  uint32_t tl = rq_tail, hd = __atomic_load_n(&rq_head, __ATOMIC_ACQUIRE);
  struct rin e;
  if (tl == hd) return 0;
  e = rq[tl % RQ_N];
  tl++;
  while (tl != hd && !e.dz) {
    const struct rin* n = &rq[tl % RQ_N];
    if (n->btn != e.btn || n->dz) break;
    e.x = n->x;
    e.y = n->y;
    tl++;
  }
  __atomic_store_n(&rq_tail, tl, __ATOMIC_RELEASE);
  rl_note(0, e.t);
  sys_mouse_set(e.x, e.y);
  tablet_btn = e.btn;
  tablet_got = 1;
  tablet_dz += e.dz;
  packet[0] = e.btn;
  packet[1] = 0;
  packet[2] = 0;
  *abs_pos = 1;
  kt_boost_pid(rit_focus_pid(), 100);
  return 1;
}

/* Gravacao de tela (kernel/rec.h): 0 = sem gravacao, 1 = ponto REC aceso,
 * 2 = apagado (pisca). Desligada, rec_win_fn e 0 e so o teste roda. Fica
 * aqui, no input_poll (chamado a cada volta do laco do WIN), e nao no laco:
 * o laco nunca volta, e um TROCA KERNEL so troca as funcoes que ele chama. */
static int rec_ponto;

static void rec_vigia(void) {
  int rf;
  if (!rec_win_fn && !rec_ponto) return;
  rf = rec_win_fn ? rec_win_fn() : 0;
  if (rf != rec_ponto) {
    rec_ponto = rf;
    win_api_dirty = 1;   /* o laco redesenha a barra */
  }
}

static int input_poll(uint8_t packet[3], int* pkt_idx, uint8_t* sc, int* abs_pos) {
  uint8_t data;
  rec_vigia();
  *abs_pos = 0;
  {
    /* A placa de rede no maximo uma vez por tick (1 ms): cada volta do laco
     * passa por aqui, e no QEMU (NE2000 por portas de I/O) o nic_poll era
     * mais da metade do tempo do WIN. Cada chamada esvazia ate 64 quadros. */
    static uint32_t net_t;
    uint32_t now = (uint32_t)irq_ticks();
    if (now != net_t) {
      net_t = now;
      net_poll();
    }
  }
  if (api_bt != __atomic_load_n(&api_bh, __ATOMIC_ACQUIRE)) {
    uint32_t t = api_bt % API_BQ;
    sys_mouse_place(api_qx[t], api_qy[t]);
    packet[0] = api_bq[t];
    packet[1] = 0;
    packet[2] = 0;
    *abs_pos = 1;
    __atomic_store_n(&api_bt, api_bt + 1, __ATOMIC_RELEASE);
    return 1;
  }
  {
    /* Bytes ja tirados do 8042 pela IRQ1/IRQ12 (kernel/ps2in.c), com o tick
     * de chegada. Teclado primeiro: uma tecla nunca espera o mouse, e um
     * byte de teclado nao entra mais no meio de um pacote do mouse. */
    uint32_t t;
    if (ps2in_kbd(&data, &t)) {
      if (rit_run) {
        rl_note(1, t);
        kt_boost_pid(rit_focus_pid(), 100);
      }
      in_note(t);
      *sc = data;
      return 0;
    }
    if (rit_run) {
      /* RIT: o mouse ja foi lido, posto na tela e enfileirado por ela. O que
       * pode esperar comando do xHCI (endpoint parado, portas) fica aqui. */
      static uint32_t maint_t;
      uint32_t now = (uint32_t)irq_ticks();
      if (now - maint_t >= 100u) {
        maint_t = now;
        xhci_mouse_maint();
      }
      if (rit_take(packet, abs_pos)) {
        in_note(0);
        return 1;
      }
      return -1;
    }
    /* Pacote inteiro de uma vez se os 3 bytes ja chegaram. */
    while (ps2in_aux(&data, &t)) {
      in_note(t);
      if (mouse_abs_mode) continue;          /* tablet USB manda; PS/2 e eco */
      if (*pkt_idx > 0) {
        packet[(*pkt_idx)++] = data;
        if (*pkt_idx < 3) continue;
        *pkt_idx = 0;
        return 1;
      }
      if (data & 0x08) {                     /* bit 3: primeiro byte */
        packet[0] = data;
        *pkt_idx = 1;
      }
      /* sem o bit 3: fora de sincronia, descarta ate achar o inicio */
    }
    if (*pkt_idx > 0) return -1;             /* resto do pacote ainda vem */
  }
  if (mouse_abs_mode && tablet_take()) {
    packet[0] = tablet_btn;
    packet[1] = 0;
    packet[2] = 0;
    *abs_pos = 1;
    return 1;
  }
  {
    /* Mouse USB no xHCI (PC de verdade): relativo, ja aplicado aqui como o tablet. */
    int dx, dy, dz, b;
    if (xhci_mouse_poll(&dx, &dy, &dz, &b) || i2chid_poll(&dx, &dy, &dz, &b)) {
      sys_mouse_place(sys_mx + dx, sys_my + dy);
      dz = -dz;
      if (dz > 3) dz = 3;
      if (dz < -3) dz = -3;
      tablet_dz += dz;
      packet[0] = (uint8_t)b;
      packet[1] = 0;
      packet[2] = 0;
      *abs_pos = 1;
      return 1;
    }
  }
  return -1;
}

