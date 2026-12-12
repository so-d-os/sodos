/* reboot.c - Ctrl+Alt+Del, Ctrl+C e reinicio do PC (freestanding) */
#include "reboot.h"
#include "serial.h"
#include "visual.h"
#include "keymap.h"
#include "hang.h"
#include "irq.h"

static inline void outb(uint16_t port, uint8_t val) {
  __asm__ volatile ("outb %0, %1" : : "a"(val), "Nd"(port));
}
static inline uint8_t inb(uint16_t port) {
  uint8_t ret;
  __asm__ volatile ("inb %1, %0" : "=a"(ret) : "Nd"(port));
  return ret;
}

static void reboot_delay(void) {
  for (volatile int i = 0; i < 1000000; i++) { }
}

/* Espera ms milissegundos pelo TSC (IF=0: o IRQ0 nao anda). Sem calibracao
 * (VM), supoe 4 GHz: num processador mais lento so espera mais. */
static void rb_wait_ms(uint32_t ms) {
  uint64_t hz = irq_clock_hz(), t0, n;
  uint32_t lo, hi;
  if (!hz) hz = 4000000000ull;
  n = hz / 1000u * ms;
  __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi));
  t0 = ((uint64_t)hi << 32) | lo;
  for (;;) {
    __asm__ volatile ("pause; rdtsc" : "=a"(lo), "=d"(hi));
    if ((((uint64_t)hi << 32) | lo) - t0 >= n) break;
  }
}

/* ---------------------------------------------------------------- desligar
 * ACPI S5: PM1a/PM1b_CNT da FADT recebem SLP_TYP (do pacote \_S5_ do DSDT)
 * com SLP_EN. Antes, se o SCI_EN esta desligado, liga o modo ACPI pelo
 * SMI_CMD. Plataforma "hardware-reduced" (sem PM1): SLEEP_CONTROL_REG.
 * O que falta (sem RSDP, sem _S5_) cai nas portas do QEMU/Bochs, como o
 * comando shutdown. */
static inline void outw(uint16_t port, uint16_t val) {
  __asm__ volatile ("outw %0, %1" : : "a"(val), "Nd"(port));
}
static inline uint16_t inw(uint16_t port) {
  uint16_t ret;
  __asm__ volatile ("inw %1, %0" : "=a"(ret) : "Nd"(port));
  return ret;
}
static uint32_t po_rd32(const volatile uint8_t* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t po_rd64(const volatile uint8_t* p) {
  return (uint64_t)po_rd32(p) | ((uint64_t)po_rd32(p + 4) << 32);
}
static int po_eq(const volatile uint8_t* p, const char* s, int n) {
  int i;
  for (i = 0; i < n; i++)
    if (p[i] != (uint8_t)s[i]) return 0;
  return 1;
}
/* Pagina mapeada nas tabelas do kernel (PML4 em 0x1000), como no i2chid.c. */
static int po_mapped(uint64_t a) {
  volatile uint64_t* t = (volatile uint64_t*)0x1000;
  uint64_t e = t[(a >> 39) & 511u];
  if (!(e & 1u)) return 0;
  t = (volatile uint64_t*)(uintptr_t)(e & 0x000FFFFFFFFFF000ull);
  e = t[(a >> 30) & 511u];
  if (!(e & 1u)) return 0;
  if (e & 0x80u) return 1;
  t = (volatile uint64_t*)(uintptr_t)(e & 0x000FFFFFFFFFF000ull);
  e = t[(a >> 21) & 511u];
  if (!(e & 1u)) return 0;
  if (e & 0x80u) return 1;
  t = (volatile uint64_t*)(uintptr_t)(e & 0x000FFFFFFFFFF000ull);
  return (int)(t[(a >> 12) & 511u] & 1u);
}
static int po_range(uint64_t a, uint64_t n) {
  uint64_t p;
  if (!a) return 0;
  for (p = a & ~0xFFFull; p < a + n; p += 0x1000u)
    if (!po_mapped(p)) return 0;
  return 1;
}
static const volatile uint8_t* po_rsdp(void) {
  /* A pagina 0 pode estar desmapeada (guarda contra ponteiro nulo): ler a
   * BDA sem olhar derrubou o desligamento (CRASH.LOG de 01/12/2026, #PF em
   * CR2=0x40E). Sem ela, fica a busca em 0xE0000. */
  uintptr_t ebda = po_mapped(0x40E) ? ((uintptr_t)(*(const volatile uint16_t*)0x40E)) << 4 : 0, p;
  if (po_mapped(0x5F00) && po_eq((const volatile uint8_t*)0x5F00, "RSD PTR ", 8)) return (const volatile uint8_t*)0x5F00;
  if (ebda >= 0x80000 && ebda < 0xA0000 && po_range(ebda, 1024))
    for (p = ebda; p + 20 <= ebda + 1024; p += 16)
      if (po_eq((const volatile uint8_t*)p, "RSD PTR ", 8)) return (const volatile uint8_t*)p;
  if (po_range(0xE0000, 0x20000))
    for (p = 0xE0000; p + 20 <= 0x100000; p += 16)
      if (po_eq((const volatile uint8_t*)p, "RSD PTR ", 8)) return (const volatile uint8_t*)p;
  return 0;
}
static const volatile uint8_t* po_fadt(void) {
  const volatile uint8_t* r = po_rsdp();
  const volatile uint8_t* t;
  uint64_t x;
  uint32_t len, i;
  if (!r) return 0;
  x = (r[15] >= 2) ? po_rd64(r + 24) : 0;
  if (x && po_range(x, 36)) {
    t = (const volatile uint8_t*)(uintptr_t)x;
    len = po_rd32(t + 4);
    if (len >= 36 && po_range(x, len))
      for (i = 0; i < (len - 36) / 8; i++) {
        uint64_t e = po_rd64(t + 36 + i * 8);
        if (po_range(e, 36) && po_eq((const volatile uint8_t*)(uintptr_t)e, "FACP", 4))
          return (const volatile uint8_t*)(uintptr_t)e;
      }
  }
  x = po_rd32(r + 16);
  if (x && po_range(x, 36)) {
    t = (const volatile uint8_t*)(uintptr_t)x;
    len = po_rd32(t + 4);
    if (len >= 36 && po_range(x, len))
      for (i = 0; i < (len - 36) / 4; i++) {
        uint64_t e = po_rd32(t + 36 + i * 4);
        if (po_range(e, 36) && po_eq((const volatile uint8_t*)(uintptr_t)e, "FACP", 4))
          return (const volatile uint8_t*)(uintptr_t)e;
      }
  }
  return 0;
}
/* Um inteiro do pacote AML: 0 (ZeroOp), 1 (OneOp), 0x0A b (BytePrefix), ou
 * a constante direta. Devolve os bytes consumidos (0 = nao entendeu). */
static int po_aml_int(const volatile uint8_t* p, int* v) {
  if (p[0] == 0x00 || p[0] == 0x01) { *v = p[0]; return 1; }
  if (p[0] == 0x0A) { *v = p[1]; return 2; }
  if (p[0] == 0x0B) { *v = p[1] | (p[2] << 8); return 3; }
  if (p[0] == 0xFF) { *v = 0xFF; return 1; }
  return 0;
}
/* SLP_TYPa/b do Name(_S5_, Package(){a, b, ...}) no DSDT. 0 = achou. */
static int po_s5(const volatile uint8_t* fadt, int* a, int* b) {
  uint32_t flen = po_rd32(fadt + 4), len, i;
  uint64_t d = po_rd32(fadt + 40);
  const volatile uint8_t* t;
  if (flen >= 148 && po_rd64(fadt + 140)) d = po_rd64(fadt + 140);
  if (!po_range(d, 36)) return -1;
  t = (const volatile uint8_t*)(uintptr_t)d;
  len = po_rd32(t + 4);
  if (len <= 36 || len > 0x800000u || !po_range(d, len)) return -1;
  for (i = 36; i + 12 < len; i++) {
    const volatile uint8_t* p = t + i;
    int n;
    if (!po_eq(p, "_S5_", 4)) continue;
    /* NameOp (0x08) antes, direto ou com '\' no meio */
    if (!(p[-1] == 0x08 || (p[-1] == '\\' && p[-2] == 0x08))) continue;
    p += 4;
    if (*p != 0x12) continue;                 /* PackageOp */
    p++;
    p += ((*p >> 6) & 3) + 1;                 /* PkgLength */
    p++;                                      /* NumElements */
    n = po_aml_int(p, a);
    if (!n) continue;
    p += n;
    if (!po_aml_int(p, b)) *b = 0;
    return 0;
  }
  return -1;
}

/* --------------------------------------------------------------- reiniciar
 * Ordem do Linux (reboot=acpi,kbd...) e do Windows: o RESET_REG da FADT
 * primeiro. No Lenovo 83NS ele e a porta 0xB2 (SMI) com 0xFB: quem reinicia
 * e o firmware. O 8042 (0xFE) ia primeiro e o notebook travava: num chipset
 * Intel atual o pulso de RCIN# vira so um INIT da CPU, o firmware recomeca
 * com o resto da maquina no meio do caminho e para. Agora ele e o ultimo.
 * O FAT grava direto no disco (sem cache sujo), entao nada a descarregar. */
static void rb_acpi(void) {
  const volatile uint8_t* f = po_fadt();
  uint32_t flen;
  uint64_t a;
  uint8_t space, val;
  if (!f) {
    serial_puts("[reboot] sem FADT\n");
    return;
  }
  flen = po_rd32(f + 4);
  if (f[8] < 2 || flen < 129 || !(po_rd32(f + 112) & (1u << 10))) {
    serial_puts("[reboot] FADT sem RESET_REG\n");
    return;
  }
  space = f[116];
  a = po_rd64(f + 120);
  val = f[128];
  serial_puts("[reboot] ACPI RESET_REG espaco ");
  serial_hex32(space);
  serial_puts(" endereco ");
  serial_hex32((uint32_t)a);
  serial_puts(" valor ");
  serial_hex32(val);
  serial_puts("\n");
  if (!a) return;
  if (space == 1) {                                   /* I/O */
    if (a <= 0xFFFFu) outb((uint16_t)a, val);
  } else if (space == 0) {                            /* memoria */
    if (po_mapped(a)) *(volatile uint8_t*)(uintptr_t)a = val;
  } else if (space == 2) {                            /* PCI: barramento 0 */
    uint32_t dev = (uint32_t)(a >> 32) & 0x1Fu, fn = (uint32_t)(a >> 16) & 7u;
    uint32_t reg = (uint32_t)a & 0xFFu;
    uint32_t cf8 = 0x80000000u | (dev << 11) | (fn << 8) | (reg & 0xFCu);
    __asm__ volatile ("outl %0, %1" : : "a"(cf8), "Nd"((uint16_t)0xCF8));
    outb((uint16_t)(0xCFC + (reg & 3u)), val);
  } else {
    return;
  }
  rb_wait_ms(100);
}

void sys_reboot(void) {
  int n, k;
  serial_puts("[reboot] reiniciando\n");
  __asm__ volatile ("cli");

  /* 1) ACPI: RESET_REG da FADT. */
  rb_acpi();

  /* 2) Reset Control Register do chipset (PIIX/ICH/PCH): pede o reset e
   * depois o faz completo (FULL_RST|RST_CPU|SYS_RST = 0x0E, como o Linux;
   * 0x06 nao desliga a alimentacao e alguns firmwares param no meio). */
  serial_puts("[reboot] CF9\n");
  {
    uint8_t cf9 = (uint8_t)(inb(0xCF9) & ~0x0Eu);
    outb(0xCF9, (uint8_t)(cf9 | 0x02));
    rb_wait_ms(1);
    outb(0xCF9, (uint8_t)(cf9 | 0x0E));
    rb_wait_ms(100);
  }

  /* 3) 8042: comando 0xFE pulsa a linha de reset da CPU (duas vezes, como o
   * Linux). */
  serial_puts("[reboot] 8042\n");
  for (k = 0; k < 2; k++) {
    for (n = 0; n < 0x10000 && (inb(0x64) & 2); n++) { }
    outb(0x64, 0xFE);
    rb_wait_ms(100);
  }

  /* 4) Triple fault: IDT vazia e qualquer excecao derruba a CPU. */
  serial_puts("[reboot] triple fault\n");
  {
    struct { uint16_t limit; uint64_t base; } __attribute__((packed)) idtr = { 0, 0 };
    __asm__ volatile ("lidt %0; int3" : : "m"(idtr));
  }
  for (;;) {
    __asm__ volatile ("hlt");
  }
}

void sys_poweroff(void) {
  const volatile uint8_t* f = po_fadt();
  serial_puts("[desligar] desligando\n");
  __asm__ volatile ("cli");
  if (f) {
    uint32_t flen = po_rd32(f + 4);
    uint32_t smi = po_rd32(f + 48);
    uint8_t enable = f[52];
    uint32_t pm1a = po_rd32(f + 64), pm1b = po_rd32(f + 68);
    int ta = 0, tb = 0;
    if (!pm1a && flen >= 184 && f[172] == 1) pm1a = (uint32_t)po_rd64(f + 176);  /* X_PM1a_CNT (porta) */
    if (!pm1b && flen >= 196 && f[184] == 1) pm1b = (uint32_t)po_rd64(f + 188);
    if (po_s5(f, &ta, &tb) == 0) {
      serial_puts("[desligar] _S5_ ");
      serial_hex32((uint32_t)ta);
      serial_puts(" PM1a ");
      serial_hex32(pm1a);
      serial_puts("\n");
      if (pm1a) {
        int n;
        /* modo ACPI: SCI_EN (bit 0) desligado e ha SMI_CMD -> pede ACPI_ENABLE */
        if (!(inw((uint16_t)pm1a) & 1u) && smi && enable) {
          outb((uint16_t)smi, enable);
          for (n = 0; n < 300 && !(inw((uint16_t)pm1a) & 1u); n++) reboot_delay();
        }
        if (pm1b)
          outw((uint16_t)pm1b, (uint16_t)((inw((uint16_t)pm1b) & ~0x3C00u) |
                                          ((unsigned)tb & 7u) << 10 | 0x2000u));
        outw((uint16_t)pm1a, (uint16_t)((inw((uint16_t)pm1a) & ~0x3C00u) |
                                        ((unsigned)ta & 7u) << 10 | 0x2000u));
        reboot_delay();
        reboot_delay();
      } else if (flen >= 256 && f[244] == 1 && po_rd64(f + 248)) {
        /* hardware-reduced: SLEEP_CONTROL_REG, SLP_TYP nos bits 2-4 e SLP_EN 5 */
        outb((uint16_t)po_rd64(f + 248), (uint8_t)((((unsigned)ta & 7u) << 2) | 0x20u));
        reboot_delay();
        reboot_delay();
      }
    } else {
      serial_puts("[desligar] sem _S5_ no DSDT\n");
    }
  } else {
    serial_puts("[desligar] sem FADT\n");
  }
  /* QEMU (PIIX4) e Bochs, como o comando shutdown */
  outw(0x604, 0x2000);
  outw(0xB004, 0x2000);
  serial_puts("[desligar] a maquina nao desligou\n");
  for (;;) __asm__ volatile ("hlt");
}

/* Estado proprio: cada leitor de 0x60 (shell, WIN, mouse) tem o seu, mas
 * todos passam os bytes por aqui. Esquerdo e direito em bits separados
 * para soltar um nao zerar o outro. */
static int kw_e0;
static int kw_skip;   /* Pause: E1 1D 45 E1 9D C5 nao e Ctrl */
static uint8_t kw_ctrl;
static uint8_t kw_alt;
static int kw_break;
static int kw_armed;   /* comando do prompt rodando: no WIN Ctrl+C tambem para */
static int kw_raw;     /* k_kbd_raw: Ctrl+C e tecla comum */

/* Boot: do inicio do kmain ate o AUTOEXEC.BAT acabar (ou o WIN abrir). Um
 * Ctrl+C nesse tempo fica guardado (kbd_break_take nao o apaga): o AUTOEXEC
 * nao comeca ou para, com tudo o que ele estiver rodando. */
static int kw_boot;
static volatile int kw_boot_brk;

void kbd_boot_phase(int on) {
  kw_boot = on;
  if (on) kw_boot_brk = 0;
}

int kbd_boot_break(void) {
  return kw_boot && kw_boot_brk;
}

void kbd_raw_set(int on) {
  kw_raw = on;
  kw_break = 0;
}

int kbd_raw(void) {
  return kw_raw;
}

void kbd_break_arm(int on) {
  kw_armed = on;
}

int kbd_ctrl_down(void) {
  return kw_ctrl != 0;
}

int kbd_alt_down(void) {
  return kw_alt != 0;
}

int kbd_break_take(void) {
  int b = kw_break;
  kw_break = 0;
  return b;
}

/* Del do Ctrl+Alt+Del ja tratado: a repeticao automatica (tecla segurada) e
 * a soltura tambem sao engolidas. */
static int kw_cad;

int kbd_watch(uint8_t sc) {
  int ext = kw_e0;
  int up = sc & 0x80;
  uint8_t key = sc & 0x7F;
  uint8_t side;

  if (kw_skip) {
    kw_skip--;
    return KBW_PASS;
  }
  if (sc == 0xE0) {
    kw_e0 = 1;
    return KBW_E0;
  }
  kw_e0 = 0;
  if (sc == 0xE1) {
    kw_skip = 2;
    return KBW_PASS;
  }
  if (sc == 0xFA || sc == 0xFE)   /* ACK / resend do controlador */
    return KBW_PASS;

  side = ext ? 2 : 1;
  /* 0x53: Delete (E0 53) ou o Del do teclado numerico. Ctrl+Alt+Del nao
   * reinicia mais na hora (hang.c): fora da tela 1 leva a ela (com o HANG.LOG
   * se o sistema estava parado), na tela 1 reinicia. O Del nunca chega ao
   * programa: no Explorer ele apagaria o arquivo selecionado. */
  if (key == 0x53) {
    if (!up && kw_ctrl && kw_alt) {
      if (!kw_cad) {
        kw_cad = 1;
        hang_ctrl_alt_del();
      }
      return KBW_SWALLOW;
    }
    if (up && kw_cad) {
      kw_cad = 0;
      return KBW_SWALLOW;
    }
  }
  keymap_watch(ext, key, up);
  if (key == 0x1D) {
    if (up) kw_ctrl &= (uint8_t)~side;
    else kw_ctrl |= side;
    return KBW_PASS;
  }
  if (key == 0x38) {
    if (up) kw_alt &= (uint8_t)~side;
    else kw_alt |= side;
    return KBW_PASS;
  }
  /* 0x2E: C. E0 46: Break (Ctrl+Pause). O WIN trata Ctrl+C como tecla. */
  if (!up && kw_ctrl && ((key == 0x2E && !ext) || (key == 0x46 && ext))) {
    if (!kw_raw && (kw_armed || !win_screen_size(0, 0))) kw_break = 1;
    if (kw_boot && !kw_raw && !win_screen_size(0, 0)) kw_boot_brk = 1;
    return KBW_PASS;
  }
  /* Ctrl+F1: troca de tela pelo mundo; se o mundo estiver parado, o
   * guardiao (ps2in.c) usa o aviso para destravar ou reiniciar. */
  if (key == 0x3B && !up && !ext && kw_ctrl) kbd_emergency_note();
  return KBW_PASS;
}
