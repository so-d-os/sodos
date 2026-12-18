/* visual/usb_tablet.c - UHCI e o rato absoluto do QEMU (usb-tablet).
 * Parte do WIN: o video/visual.c inclui as partes em ordem, numa
 * unidade de compilacao so (os static valem entre elas). Nao compila
 * sozinha. */
/* Rato absoluto do QEMU (-usb -device usb-tablet). O relatorio HID traz X e Y
 * em 0..32767, cobrindo a janela inteira: a seta fica no mesmo pixel do mouse
 * do emulador. Sem o tablet, continua o PS/2 relativo. */
#define TD_RUN (3u << 27 | 1u << 23)

struct uhci_td {
  volatile uint32_t link;
  volatile uint32_t sts;
  volatile uint32_t token;
  volatile uint32_t buf;
};

struct uhci_qh {
  volatile uint32_t head;
  volatile uint32_t elem;
  uint32_t pad0, pad1;
};

static volatile uint32_t* uhci_frame;
static struct uhci_qh* uhci_q;
static struct uhci_td* uhci_tds;
static volatile uint8_t* usb_setup;
static volatile uint8_t* usb_data;
static volatile uint8_t* usb_report;
static struct uhci_td* tablet_td;
static int usb_low;
static int mouse_abs_mode;
static int tablet_got;
static uint8_t tablet_btn;
static int tablet_dz;

static void* usb_mem(uint32_t n, uint32_t align) {
  uint8_t* raw;
  uint32_t a;
  if (!mm_ready()) return 0;
  raw = (uint8_t*)kmalloc(n + align);
  if (!raw) return 0;
  a = ((uint32_t)raw + align - 1u) & ~(align - 1u);
  return (void*)a;
}

static void usb_sleep(uint32_t ms) {
  uint32_t t0 = net_ms();
  uint32_t spins = 0;
  if (!net_has_clock()) {
    while (spins++ < ms * 200000u) __asm__ volatile ("pause");
    return;
  }
  while ((net_ms() - t0) < ms) __asm__ volatile ("pause");
}

static uint32_t uhci_tok(uint8_t pid, int addr, int ep, int toggle, int len) {
  uint32_t maxlen = (len == 0) ? 0x7FFu : (uint32_t)(len - 1);
  return (uint32_t)pid | ((uint32_t)addr << 8) | ((uint32_t)ep << 15) |
         ((uint32_t)toggle << 19) | (maxlen << 21);
}

static int uhci_wait(struct uhci_td* td, int n) {
  uint32_t t0 = net_ms();
  uint32_t spins = 0;
  for (;;) {
    int i, busy = 0;
    for (i = 0; i < n; i++) {
      uint32_t s = td[i].sts;
      if (s & ((1u << 22) | (1u << 21) | (1u << 20) | (1u << 18) | (1u << 17)))
        return -1;
      if (s & (1u << 23)) busy = 1;
    }
    if (!busy) return 0;
    if (net_has_clock()) {
      if ((net_ms() - t0) > 300u) return -1;
    } else if (++spins > 5000000u) {
      return -1;
    }
  }
}

/* 1 enquanto uma transferencia de controle usa a fila (tablet_take nao
 * religa o tablet por cima dela) */
static volatile int usb_ctrl_busy;
static int usb_ctrl_raw(uint8_t addr, uint8_t rtype, uint8_t req,
                        uint16_t val, uint16_t idx, int len, int din);
static int usb_ctrl(uint8_t addr, uint8_t rtype, uint8_t req,
                    uint16_t val, uint16_t idx, int len, int din) {
  int r;
  usb_ctrl_busy = 1;
  r = usb_ctrl_raw(addr, rtype, req, val, idx, len, din);
  usb_ctrl_busy = 0;
  return r;
}
static int usb_ctrl_raw(uint8_t addr, uint8_t rtype, uint8_t req,
                        uint16_t val, uint16_t idx, int len, int din) {
  struct uhci_td* td = uhci_tds;
  int n = 0;
  int toggle = 1;
  int off = 0;
  uint32_t ls = usb_low ? (1u << 26) : 0;
  if (!uhci_q || !td || len < 0 || len > 64) return -1;
  usb_setup[0] = rtype;
  usb_setup[1] = req;
  usb_setup[2] = (uint8_t)val;
  usb_setup[3] = (uint8_t)(val >> 8);
  usb_setup[4] = (uint8_t)idx;
  usb_setup[5] = (uint8_t)(idx >> 8);
  usb_setup[6] = (uint8_t)len;
  usb_setup[7] = (uint8_t)(len >> 8);
  td[0].link = 1;
  td[0].sts = TD_RUN | ls;
  td[0].token = uhci_tok(0x2D, addr, 0, 0, 8);
  td[0].buf = (uint32_t)usb_setup;
  n = 1;
  while (off < len) {
    int chunk = len - off;
    if (chunk > 8) chunk = 8;
    if (n >= 10) return -1;
    td[n].sts = TD_RUN | ls;
    td[n].token = uhci_tok(din ? 0x69 : 0xE1, addr, 0, toggle, chunk);
    td[n].buf = (uint32_t)usb_data + (uint32_t)off;
    td[n].link = 1;
    td[n - 1].link = (uint32_t)&td[n];
    toggle ^= 1;
    off += chunk;
    n++;
  }
  if (n >= 11) return -1;
  td[n].sts = TD_RUN | ls;
  td[n].token = uhci_tok((din && len) ? 0xE1 : 0x69, addr, 0, 1, 0);
  td[n].buf = 0;
  td[n].link = 1;
  td[n - 1].link = (uint32_t)&td[n];
  n++;
  uhci_q->elem = (uint32_t)&td[0];
  if (uhci_wait(td, n) != 0) return -1;
  return 0;
}

static int uhci_find(uint16_t* out_io) {
  uint8_t dev, fun;
  for (dev = 0; dev < 32; dev++) {
    for (fun = 0; fun < 8; fun++) {
      uint32_t id = pci_cfg_read32(0, dev, fun, 0);
      uint32_t cls, bar, cmd;
      if (id == 0xFFFFFFFFu || id == 0) continue;
      cls = pci_cfg_read32(0, dev, fun, 0x08);
      if (((cls >> 8) & 0xFFFFFFu) != 0x0C0300u) continue;
      bar = pci_cfg_read32(0, dev, fun, 0x20);
      if (!(bar & 1u)) continue;
      if ((bar & ~3u) == 0) {
        pci_cfg_write32(0, dev, fun, 0x20, 0xC001u);
        bar = pci_cfg_read32(0, dev, fun, 0x20);
      }
      cmd = pci_cfg_read32(0, dev, fun, 0x04);
      pci_cfg_write32(0, dev, fun, 0x04, (cmd & 0xFFFFu) | 0x5u);
      *out_io = (uint16_t)(bar & ~3u);
      return 0;
    }
  }
  return -1;
}

static void uhci_start(uint16_t io) {
  int i;
  uint32_t qh_p = (uint32_t)uhci_q;
  outw(io, 0x0002);
  for (i = 0; i < 100000; i++)
    if (!(inw(io) & 0x0002)) break;
  outw((uint16_t)(io + 4), 0);
  uhci_q->head = 1;
  uhci_q->elem = 1;
  for (i = 0; i < 1024; i++) uhci_frame[i] = qh_p | 2u;
  outl((uint16_t)(io + 8), (uint32_t)uhci_frame);
  outw((uint16_t)(io + 6), 0);
  outw(io, 0x00C1);
}

static int uhci_reset_port(uint16_t io, int port) {
  uint16_t reg = (uint16_t)(io + 0x10 + port * 2);
  uint16_t s = inw(reg);
  if (!(s & 1)) return 0;
  outw(reg, 0x0200);
  usb_sleep(50);
  outw(reg, 0);
  usb_sleep(10);
  outw(reg, 0x000E);
  usb_sleep(20);
  s = inw(reg);
  if (!(s & 0x0004)) return 0;
  usb_low = (s & 0x0100) ? 1 : 0;
  return 1;
}

static void tablet_arm(int addr, int ep) {
  struct uhci_td* td = &uhci_tds[11];
  uint32_t ls = usb_low ? (1u << 26) : 0;
  td->link = 1;
  td->sts = TD_RUN | ls;
  td->token = uhci_tok(0x69, addr, ep, 0, 8);
  td->buf = (uint32_t)usb_report;
  uhci_q->elem = (uint32_t)td;
  tablet_td = td;
}

static void tablet_rearm(void) {
  uint32_t ls = usb_low ? (1u << 26) : 0;
  if (!tablet_td || !uhci_q) return;
  tablet_td->link = 1;
  tablet_td->sts = TD_RUN | ls;
  uhci_q->elem = (uint32_t)tablet_td;
}

static void abs_from_report(const volatile uint8_t* r) {
  uint32_t x = (uint32_t)r[1] | ((uint32_t)r[2] << 8);
  uint32_t y = (uint32_t)r[3] | ((uint32_t)r[4] << 8);
  if (x > 32767u) x = 32767u;
  if (y > 32767u) y = 32767u;
  if (gfx_w < 2 || gfx_h < 2) return;
  tablet_btn = (uint8_t)(r[0] & 7u);
  sys_mouse_place((int32_t)((x * (gfx_w - 1u)) / 32767u),
                  (int32_t)((y * (gfx_h - 1u)) / 32767u));
  tablet_got = 1;
}

static int tablet_hw_init(void) {
  uint16_t io = 0;
  int port;
  int addr = 1;
  int ep = -1;
  int total, p;
  if (mouse_abs_mode) {
    int addr;
    if (!tablet_td || !uhci_q) return 0;
    addr = (int)((tablet_td->token >> 8) & 0x7Fu);
    uhci_q->elem = 1;
    usb_sleep(2);
    if (usb_ctrl((uint8_t)addr, 0xA1, 0x01, 0x0100, 0, 8, 1) == 0)
      abs_from_report(usb_data);
    tablet_rearm();
    return 0;
  }
  if (!uhci_frame) {
    uhci_frame = (volatile uint32_t*)usb_mem(4096u, 4096u);
    uhci_q = (struct uhci_qh*)usb_mem(sizeof(struct uhci_qh), 16u);
    uhci_tds = (struct uhci_td*)usb_mem(12u * sizeof(struct uhci_td), 16u);
    usb_setup = (volatile uint8_t*)usb_mem(8u, 16u);
    usb_data = (volatile uint8_t*)usb_mem(64u, 16u);
    usb_report = (volatile uint8_t*)usb_mem(8u, 16u);
  }
  if (!uhci_frame || !uhci_q || !uhci_tds || !usb_setup || !usb_data || !usb_report)
    return -1;
  if (uhci_find(&io) != 0) {
    serial_puts("[mouse] sem UHCI, ps/2\n");
    return -1;
  }
  uhci_start(io);
  for (port = 0; port < 2; port++) {
    ep = -1;
    usb_low = 0;
    if (!uhci_reset_port(io, port)) continue;
    if (usb_ctrl(0, 0x80, 6, 0x0100, 0, 8, 1) != 0) continue;
    if (usb_ctrl(0, 0x00, 5, (uint16_t)addr, 0, 0, 0) != 0) continue;
    usb_sleep(2);
    if (usb_ctrl((uint8_t)addr, 0x80, 6, 0x0200, 0, 9, 1) != 0) continue;
    total = (int)usb_data[2] | ((int)usb_data[3] << 8);
    if (total < 9) total = 9;
    if (total > 64) total = 64;
    if (usb_ctrl((uint8_t)addr, 0x80, 6, 0x0200, 0, total, 1) != 0) continue;
    if (usb_ctrl((uint8_t)addr, 0x00, 9, usb_data[5], 0, 0, 0) != 0) continue;
    p = 0;
    while (p + 1 < total) {
      int l = usb_data[p];
      int t = usb_data[p + 1];
      if (l < 2) break;
      if (t == 5 && l >= 7 && (usb_data[p + 2] & 0x80) && (usb_data[p + 3] & 3) == 3) {
        ep = usb_data[p + 2] & 0x0F;
        break;
      }
      p += l;
    }
    if (ep < 0) continue;
    (void)usb_ctrl((uint8_t)addr, 0x21, 0x0A, 0, 0, 0, 0);
    mouse_abs_mode = 1;
    if (usb_ctrl((uint8_t)addr, 0xA1, 0x01, 0x0100, 0, 8, 1) == 0)
      abs_from_report(usb_data);
    tablet_arm(addr, ep);
    serial_puts("[mouse] tablet absoluto\n");
    return 0;
  }
  outw(io, 0);
  serial_puts("[mouse] ps/2 relativo\n");
  return -1;
}

/* 1 se a posicao, os botoes ou a roda mudaram. sys_mx/sys_my e tablet_btn ja atualizados.
 * Byte 5 segue o HID: positivo = roda para cima. tablet_dz guarda o contrario
 * (positivo desce), que e o que as janelas usam para rolar. */
static void lat_note(uint32_t now);   /* medida da latencia, mais abaixo */
static void in_note(uint32_t t);      /* idem, com o tick de chegada da IRQ */

static int tablet_take(void) {
  struct uhci_td* td = tablet_td;
  uint32_t sts;
  int n, old_x, old_y, old_btn, was, z;
  if (!mouse_abs_mode || !td) return 0;
  sts = td->sts;
  __asm__ volatile ("" ::: "memory");
  if (sts & (1u << 23)) {
    /* TD do tablet ativo mas fora da fila: uma transferencia de controle
     * (usb_ctrl) usou a mesma QH e, no fim, a controladora deixou elem = T.
     * O mouse ficava parado para sempre (VM do Claude: captcha sem mouse). */
    if (uhci_q && !usb_ctrl_busy && (uhci_q->elem & ~0xFu) != ((uint32_t)(uintptr_t)td & ~0xFu))
      uhci_q->elem = (uint32_t)(uintptr_t)td;
    return 0;
  }
  lat_note((uint32_t)irq_ticks());
  if (sts & ((1u << 22) | (1u << 21) | (1u << 20) | (1u << 18))) {
    td->token &= ~(1u << 19);
    tablet_rearm();
    return 0;
  }
  n = (int)(sts & 0x7FFu) + 1;
  if (n < 5) {
    tablet_rearm();
    return 0;
  }
  old_x = (int)sys_mx;
  old_y = (int)sys_my;
  old_btn = (int)tablet_btn;
  was = tablet_got;
  abs_from_report(usb_report);
  z = 0;
  if (n >= 6) {
    z = -(int)(int8_t)usb_report[5];
    if (z >= 120) z = 1;
    else if (z <= -120) z = -1;
    else if (z > 3) z = 3;
    else if (z < -3) z = -3;
    tablet_dz += z;
  }
  tablet_rearm();
  if (!was) return 1;
  return z != 0 || old_x != (int)sys_mx || old_y != (int)sys_my || old_btn != (int)tablet_btn;
}

/* Um passo da roda por evento. Positivo desce, negativo sobe. */
static int mouse_wheel(void) {
  int z = tablet_dz;
  tablet_dz = 0;
  return z;
}

/* Devolve 1 com pacote de rato em packet[3] (*abs=1 se a posicao ja e absoluta).
 * Devolve 0 e o scancode em *sc. Devolve -1 se nao ha nada.
 * Byte de teclado tem prioridade para nao perder tecla enquanto o rato anda. */
