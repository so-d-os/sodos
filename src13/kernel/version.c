/* version.c - versao do kernel (comando VER, banner, Gerenciador) e o
 * \LOG\BOOT.LOG, que diz a cada boot se o kernel mudou desde o anterior.
 *
 * A string vem de kernel/version.h, gerado por tools/mkversion.sh (ou pelo
 * BUILDNUM.EXE do kbuild). O numero de build e sequencial, guardado em
 * kernel/BUILD: cada kernel compilado soma 1. Assim da para ver no PC real
 * se o KERNEL.ELF que o GRUB carregou e mesmo o ultimo enviado. O +K
 * (SODOS_VER_LOCAL) e do esquema antigo e fica 0; os BOOT.LOG velhos com
 * "239+2" continuam sendo lidos.
 */
#include <stdint.h>
#include "version.h"
#ifndef SODOS_VER_LOCAL
#define SODOS_VER_LOCAL 0 /* version.h de antes do +K */
#endif
#include "shell.h"
#include "serial.h"
#include "smp.h"
#include "kexports.h"
#include "drives.h"
#include "vt.h"
#include "irq.h"

const char* sodos_version(void) { return SODOS_VERSION; }
int sodos_build(void) { return SODOS_VER_BUILD; }

/* Onde ficou o log deste boot ("D:\LOG\BOOT.LOG"); vazio se nao gravou. */
static char log_path[32];
/* Mensagem do boot: "kernel ATUALIZADO (build 12 -> 13)" ou "mesmo kernel". */
static char boot_note[96];
/* Para o Gerenciador do WIN: a mesma frase do VER ("" antes do log). */
const char* version_boot_note(void) { return boot_note; }

static int slen(const char* s) {
  int n = 0;
  while (s[n]) n++;
  return n;
}

static void cat(char* d, int max, const char* s) {
  int n = slen(d);
  while (*s && n < max - 1) d[n++] = *s++;
  d[n] = 0;
}

static void cat_u(char* d, int max, unsigned v, int digits) {
  char b[12];
  int i = 0;
  do {
    b[i++] = (char)('0' + v % 10);
    v /= 10;
  } while (v && i < 11);
  while (i < digits && i < 11) b[i++] = '0';
  {
    char r[12];
    int j = 0;
    while (i > 0) r[j++] = b[--i];
    r[j] = 0;
    cat(d, max, r);
  }
}

static void cat_hex64(char* d, int max, uint64_t v) {
  static const char hx[] = "0123456789ABCDEF";
  char b[19];
  int i;
  b[0] = '0';
  b[1] = 'x';
  for (i = 0; i < 16; i++) b[2 + i] = hx[(v >> (60 - 4 * i)) & 15u];
  b[18] = 0;
  cat(d, max, b);
}

/* "1996,312 MHz" */
static void cat_mhz(char* d, int max, uint64_t hz) {
  unsigned khz = (unsigned)(hz / 1000u);
  cat_u(d, max, khz / 1000u, 1);
  cat(d, max, ",");
  cat_u(d, max, khz % 1000u, 3);
  cat(d, max, " MHz");
}

/* "build N" da ultima linha de boot do log (pula as linhas de reboot);
 * -1 se nao achar. */
static int last_build_line(const char* buf, int st, int end, int* local);
static int last_build(const char* buf, int len, int* local) {
  int end = len, st, v;
  for (;;) {
    while (end > 0 && (buf[end - 1] == '\n' || buf[end - 1] == '\r')) end--;
    if (end <= 0) return -1;
    st = end;
    while (st > 0 && buf[st - 1] != '\n') st--;
    v = last_build_line(buf, st, end, local);
    if (v >= 0) return v;
    end = st;
  }
}
/* "build N" ou "build N+K": devolve N e poe K em *local (0 sem o +K). */
static int last_build_line(const char* buf, int st, int end, int* local) {
  int i;
  for (i = st; i + 6 < end; i++) {
    if (buf[i] == 'b' && buf[i + 1] == 'u' && buf[i + 2] == 'i' && buf[i + 3] == 'l' &&
        buf[i + 4] == 'd' && buf[i + 5] == ' ') {
      int v = 0, k = i + 6, n = 0, l = 0;
      while (k < end && buf[k] >= '0' && buf[k] <= '9') {
        v = v * 10 + (buf[k] - '0');
        k++;
        n++;
      }
      if (n) {
        if (k < end && buf[k] == '+') {
          k++;
          while (k < end && buf[k] >= '0' && buf[k] <= '9') {
            l = l * 10 + (buf[k] - '0');
            k++;
          }
        }
        *local = l;
        return v;
      }
    }
  }
  return -1;
}

/* "239" ou "239+2" */
static void cat_build(char* d, int max, unsigned b, unsigned local) {
  cat_u(d, max, b, 1);
  if (local) {
    cat(d, max, "+");
    cat_u(d, max, local, 1);
  }
}

#define LOG_MAX 12288
static char logbuf[LOG_MAX + 256];

static int try_log(char letter, const char* line) {
  char dir[8] = "X:\\LOG";
  char path[32];
  int n, ll = slen(line), prev, prev_local = 0;
  if (!drives_is_mounted(letter)) return -1;
  dir[0] = letter;
  drives_mkdir(dir); /* 0 criou, 1 ja existia; outro erro aparece no save */
  path[0] = 0;
  cat(path, (int)sizeof path, dir);
  cat(path, (int)sizeof path, "\\BOOT.LOG");
  n = file_load(path, logbuf, LOG_MAX);
  if (n < 0) n = 0;
  prev = last_build(logbuf, n, &prev_local);
  /* Mantem so o fim: corta linhas velhas ate caber a nova. */
  if (n + ll > LOG_MAX) {
    int cut = n + ll - LOG_MAX, i;
    while (cut < n && logbuf[cut - 1] != '\n') cut++;
    for (i = cut; i < n; i++) logbuf[i - cut] = logbuf[i];
    n -= cut;
  }
  {
    int i;
    for (i = 0; i < ll; i++) logbuf[n + i] = line[i];
  }
  if (file_save(path, logbuf, n + ll) != 0) return -1;
  log_path[0] = 0;
  cat(log_path, (int)sizeof log_path, path);

  boot_note[0] = 0;
  if (prev < 0) {
    cat(boot_note, (int)sizeof boot_note, "primeiro boot registrado neste disco");
  } else if (prev == SODOS_VER_BUILD && prev_local == SODOS_VER_LOCAL) {
    cat(boot_note, (int)sizeof boot_note, "MESMO kernel do boot anterior (build ");
    cat_build(boot_note, (int)sizeof boot_note, (unsigned)prev, (unsigned)prev_local);
    cat(boot_note, (int)sizeof boot_note, ")");
  } else {
    cat(boot_note, (int)sizeof boot_note, "kernel ATUALIZADO: build ");
    cat_build(boot_note, (int)sizeof boot_note, (unsigned)prev, (unsigned)prev_local);
    cat(boot_note, (int)sizeof boot_note, " -> ");
    cat_build(boot_note, (int)sizeof boot_note, (unsigned)SODOS_VER_BUILD, (unsigned)SODOS_VER_LOCAL);
  }
  return 0;
}

/* Motivo do reset anterior, do FCH da AMD (familia 17h em diante):
 * S5_RESET_STATUS em 0xFED80300 + 0xC0 (FCH::PM), o mesmo registrador que o
 * Linux mostra em "x86/amd: Previous system reset reason". Explica o reboot
 * sem linha "REBOOT pelo" no BOOT.LOG: o de 14/12/2026 19:08 foi o bit 23,
 * triple fault. So le. Vazio fora da AMD ou sem o registrador. Nomes do
 * Linux (arch/x86/kernel/cpu/amd.c); bits sem nome so no valor em hexa. */
static const char* const rst_txt[32] = {
  "pino de thermal trip", "botao de energia por 4 s", "pino de shutdown", 0,
  "power off remoto (ASF)", 0, 0, 0, 0, "limite termico da CPU", 0, 0, 0, 0, 0, 0,
  "botao Reset (pino SYS_RST)", "reset PCI por software", "0x4 em 0xCF9", "0x6 em 0xCF9",
  "0xE em 0xCF9", "troca de estado ACPI", "pino de reset do teclado",
  "triple fault (shutdown da CPU)", "falha no boot (timer)", "watchdog de hardware",
  "reset remoto (ASF)", "erro de hardware nao corrigido (sync flood)", 0,
  "FCH e MP1 sem handshake no reset", "erro de paridade", "sync flood por software"};
static char rst_note[200];

/* va mapeado na tabela de paginas atual (como o mapped do isr.c) */
static int rst_mapped(uint64_t va) {
  uint64_t cr3, e;
  volatile uint64_t* t;
  int sh;
  __asm__ volatile ("mov %%cr3, %0" : "=r"(cr3));
  t = (volatile uint64_t*)(uintptr_t)(cr3 & 0x000FFFFFFFFFF000ull);
  for (sh = 39; sh >= 12; sh -= 9) {
    if ((uintptr_t)t >= 0x100000000ull) return 0;
    e = t[(va >> sh) & 511u];
    if (!(e & 1u)) return 0;
    if (sh == 12 || (sh <= 30 && (e & 0x80u))) return 1;
    t = (volatile uint64_t*)(uintptr_t)(e & 0x000FFFFFFFFFF000ull);
  }
  return 0;
}

static void reset_reason(void) {
  static const char hx[] = "0123456789ABCDEF";
  uint32_t a, b, c, d, fam, v;
  char h[11];
  int i, any = 0;
  rst_note[0] = 0;
  __asm__ volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0u), "c"(0u));
  if (b != 0x68747541u || d != 0x69746E65u || c != 0x444D4163u) return; /* AuthenticAMD */
  __asm__ volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1u), "c"(0u));
  fam = (a >> 8) & 0xFu;
  if (fam == 0xFu) fam += (a >> 20) & 0xFFu;
  if (fam < 0x17u || !rst_mapped(0xFED803C0ull)) return;
  v = *(volatile uint32_t*)(uintptr_t)0xFED803C0ull;
  if (v == 0 || v == 0xFFFFFFFFu) return;
  cat(rst_note, (int)sizeof rst_note, "reset anterior: ");
  for (i = 0; i < 32; i++) {
    if (!(v & (1u << i)) || !rst_txt[i]) continue;
    if (any) cat(rst_note, (int)sizeof rst_note, ", ");
    cat(rst_note, (int)sizeof rst_note, rst_txt[i]);
    any = 1;
  }
  if (!any) cat(rst_note, (int)sizeof rst_note, "?");
  h[0] = ' ';
  h[1] = '(';
  h[2] = '0';
  h[3] = 'x';
  h[4] = 0;
  cat(rst_note, (int)sizeof rst_note, h);
  for (i = 0; i < 8; i++) h[i] = hx[(v >> (28 - 4 * i)) & 0xFu];
  h[8] = ')';
  h[9] = 0;
  cat(rst_note, (int)sizeof rst_note, h);
}

/* Uma linha por boot: data/hora (RTC, UTC), versao e as CPUs ligadas. */
/* Data e hora deste boot, AAAAMMDD-HHMMSS (vazio sem relogio): o nome dos
 * logs por boot, o mesmo da pasta LOG/SERIAL (kernel.c, serial_log_history). */
static char boot_stamp[16];
const char* version_boot_stamp(void) { return boot_stamp; }

void version_boot_log(void) {
  static const char order[] = {'D', 'U', 'Z'};
  char line[400];
  int d = rtc_date(), t = rtc_time();
  int ncpu = smp_cpu_count(), on = 0, i;
  struct k_cpu_stat st;
  for (i = 0; i < ncpu; i++)
    if (smp_cpu_stat(i, &st) == 0 && st.online) on++;

  boot_stamp[0] = 0;
  if (d > 0 && t >= 0) {
    cat_u(boot_stamp, (int)sizeof boot_stamp, (unsigned)d, 8);
    cat(boot_stamp, (int)sizeof boot_stamp, "-");
    cat_u(boot_stamp, (int)sizeof boot_stamp, (unsigned)t, 6);
  }
  line[0] = 0;
  if (d > 0) {
    cat_u(line, (int)sizeof line, (unsigned)(d / 10000), 4);
    cat(line, (int)sizeof line, "-");
    cat_u(line, (int)sizeof line, (unsigned)(d / 100 % 100), 2);
    cat(line, (int)sizeof line, "-");
    cat_u(line, (int)sizeof line, (unsigned)(d % 100), 2);
  } else {
    cat(line, (int)sizeof line, "sem data RTC");
  }
  cat(line, (int)sizeof line, " ");
  if (t >= 0) {
    cat_u(line, (int)sizeof line, (unsigned)(t / 10000), 2);
    cat(line, (int)sizeof line, ":");
    cat_u(line, (int)sizeof line, (unsigned)(t / 100 % 100), 2);
    cat(line, (int)sizeof line, ":");
    cat_u(line, (int)sizeof line, (unsigned)(t % 100), 2);
  }
  cat(line, (int)sizeof line, " UTC  ");
  cat(line, (int)sizeof line, SODOS_VERSION);
  cat(line, (int)sizeof line, "  cpus ");
  cat_u(line, (int)sizeof line, (unsigned)on, 1);
  cat(line, (int)sizeof line, "/");
  cat_u(line, (int)sizeof line, (unsigned)ncpu, 1);
  if (smp_madt_count() > ncpu) {      /* MADT com mais CPUs que o SMP_MAX */
    cat(line, (int)sizeof line, " (MADT ");
    cat_u(line, (int)sizeof line, (unsigned)smp_madt_count(), 1);
    cat(line, (int)sizeof line, ")");
  }
  {
    struct irq_clock ck;
    irq_clock_info(&ck);
    if (ck.tsc) {
      cat(line, (int)sizeof line, "  relogio tsc ");
      cat_u(line, (int)sizeof line, (unsigned)(ck.hz / 1000u), 1);
      cat(line, (int)sizeof line, " kHz");
    } else {
      cat(line, (int)sizeof line, "  relogio irq0");
    }
  }
  reset_reason();
  if (rst_note[0]) {
    cat(line, (int)sizeof line, "  ");
    cat(line, (int)sizeof line, rst_note);
  }
  cat(line, (int)sizeof line, "\r\n");

  serial_puts("[ver] ");
  serial_puts(line);
  for (i = 0; i < (int)sizeof order; i++)
    if (try_log(order[i], line) == 0) break;
  if (!log_path[0]) {
    boot_note[0] = 0;
    cat(boot_note, (int)sizeof boot_note, "BOOT.LOG nao gravado (sem D:, U: ou Z:)");
  }
  serial_puts("[ver] ");
  serial_puts(boot_note);
  serial_puts("\n");
}

/* Banner antes do primeiro prompt e saida do VER. */
void version_print(int full) {
  puts_k(SODOS_VERSION);
  puts_k("\n");
  if (boot_note[0]) {
    puts_k("  ");
    puts_k(boot_note);
    if (log_path[0]) {
      puts_k("  [");
      puts_k(log_path);
      puts_k("]");
    }
    puts_k("\n");
  }
  if (rst_note[0]) {
    puts_k("  ");
    puts_k(rst_note);
    puts_k("\n");
  }
  if (full) {
    int ncpu = smp_cpu_count(), on = 0, i;
    struct k_cpu_stat st;
    for (i = 0; i < ncpu; i++)
      if (smp_cpu_stat(i, &st) == 0 && st.online) on++;
    puts_k("  CPUs online: ");
    {
      char b[16];
      b[0] = 0;
      cat_u(b, (int)sizeof b, (unsigned)on, 1);
      cat(b, (int)sizeof b, "/");
      cat_u(b, (int)sizeof b, (unsigned)ncpu, 1);
      puts_k(b);
    }
    puts_k(" (SMP; 'smp' mostra o uso de cada uma)\n");
    {
      struct irq_clock ck;
      char b[120];
      irq_clock_info(&ck);
      b[0] = 0;
      if (ck.tsc) {
        cat(b, (int)sizeof b, "  Relogio: TSC ");
        cat_mhz(b, (int)sizeof b, ck.hz);
        cat(b, (int)sizeof b, ", ");
        cat_u(b, (int)sizeof b, (unsigned)ck.lost, 1);
        cat(b, (int)sizeof b, " ms recuperados ('relogio' detalha)\n");
      } else {
        cat(b, (int)sizeof b, "  Relogio: contagem do IRQ0 (");
        cat(b, (int)sizeof b, ck.why);
        cat(b, (int)sizeof b, ")\n");
      }
      puts_k(b);
    }
  }
}

int cmd_ver(int argc, char** argv) {
  (void)argc;
  (void)argv;
  version_print(1);
  return 0;
}

/* RELOGIO: de onde vem o k_ms (irq.c) e quantos ticks o TSC recuperou.
 *   RELOGIO            estado
 *   RELOGIO TSC        acerta pelo TSC (calibra se preciso; vale ate numa VM)
 *   RELOGIO IRQ0       volta a so contar o IRQ0 (como antes)
 *   RELOGIO TESTE [ms] segura o IRQ0 (cli) por ms e mostra quanto o k_ms andou */
static int str_ieq(const char* a, const char* b) {
  while (*a && *b) {
    char x = *a++, y = *b++;
    if (x >= 'a' && x <= 'z') x = (char)(x - 32);
    if (y >= 'a' && y <= 'z') y = (char)(y - 32);
    if (x != y) return 0;
  }
  return *a == *b;
}

static void clock_ago(char* b, int max, uint64_t now, uint64_t at) {
  cat(b, max, "ha ");
  cat_u(b, max, (unsigned)((now - at) / 1000u), 1);
  cat(b, max, " s");
}

int cmd_relogio(int argc, char** argv) {
  struct irq_clock ck;
  char b[160];
  if (argc > 1 && str_ieq(argv[1], "tsc")) {
    if (irq_clock_set(1) != 0) {
      puts_k("RELOGIO: nao deu para calibrar o TSC contra o PIT\n");
      return 1;
    }
  } else if (argc > 1 && str_ieq(argv[1], "irq0")) {
    irq_clock_set(0);
  } else if (argc > 1 && str_ieq(argv[1], "teste")) {
    uint32_t ms = 200;
    uint64_t got;
    if (argc > 2) {
      const char* p = argv[2];
      ms = 0;
      while (*p >= '0' && *p <= '9') ms = ms * 10u + (uint32_t)(*p++ - '0');
      if (ms < 2) ms = 2;
      if (ms > 2000) ms = 2000;
    }
    if (irq_clock_test(ms, &got) != 0) {
      puts_k("RELOGIO TESTE: TSC nao calibrado\n");
      return 1;
    }
    b[0] = 0;
    cat(b, (int)sizeof b, "IRQ0 segurado ");
    cat_u(b, (int)sizeof b, ms, 1);
    cat(b, (int)sizeof b, " ms (cli): o relogio andou ");
    cat_u(b, (int)sizeof b, (unsigned)got, 1);
    cat(b, (int)sizeof b, " ms");
    cat(b, (int)sizeof b, got + 2u >= ms ? " (ok)\n" : " (ticks perdidos)\n");
    puts_k(b);
    return 0;
  } else if (argc > 1) {
    puts_k("Uso: RELOGIO [TSC | IRQ0 | TESTE [ms]]\n");
    return 1;
  }
  irq_clock_info(&ck);
  b[0] = 0;
  cat(b, (int)sizeof b, "Relogio (k_ms): ");
  if (ck.tsc) {
    cat(b, (int)sizeof b, "IRQ0 acertado pelo TSC, ");
    cat_mhz(b, (int)sizeof b, ck.hz);
    cat(b, (int)sizeof b, " (desvio da calibracao ");
    cat_u(b, (int)sizeof b, ck.spread_ppm, 1);
    cat(b, (int)sizeof b, " ppm; ");
    cat(b, (int)sizeof b, ck.why);
    cat(b, (int)sizeof b, ")\n");
  } else {
    cat(b, (int)sizeof b, "so a contagem do IRQ0 (");
    cat(b, (int)sizeof b, ck.why);
    cat(b, (int)sizeof b, ")\n");
  }
  puts_k(b);
  if (!ck.tsc) {
    b[0] = 0;
    cat(b, (int)sizeof b, ck.hz ? "  TSC calibrado; 'relogio tsc' liga o acerto. No ar ha "
                                : "  'relogio tsc' calibra o TSC e liga o acerto. No ar ha ");
    cat_u(b, (int)sizeof b, (unsigned)(ck.now / 1000u), 1);
    cat(b, (int)sizeof b, ",");
    cat_u(b, (int)sizeof b, (unsigned)(ck.now % 1000u), 3);
    cat(b, (int)sizeof b, " s\n");
    puts_k(b);
    if (!ck.lost) return 0;
  }
  b[0] = 0;
  cat(b, (int)sizeof b, "  recuperados ");
  cat_u(b, (int)sizeof b, (unsigned)ck.lost, 1);
  cat(b, (int)sizeof b, " ms em ");
  cat_u(b, (int)sizeof b, (unsigned)(ck.now / 1000u), 1);
  cat(b, (int)sizeof b, ",");
  cat_u(b, (int)sizeof b, (unsigned)(ck.now % 1000u), 3);
  cat(b, (int)sizeof b, " s; IRQ0 parado >= 2 ms: ");
  cat_u(b, (int)sizeof b, ck.stalls, 1);
  cat(b, (int)sizeof b, " vezes");
  if (ck.stalls) {
    cat(b, (int)sizeof b, ", a ultima ");
    clock_ago(b, (int)sizeof b, ck.now, ck.last_at);
  }
  cat(b, (int)sizeof b, "\n");
  puts_k(b);
  if (ck.max_ms) {
    b[0] = 0;
    cat(b, (int)sizeof b, "  maior parada: ");
    cat_u(b, (int)sizeof b, ck.max_ms + 1u, 1);
    cat(b, (int)sizeof b, " ms, ");
    clock_ago(b, (int)sizeof b, ck.now, ck.max_at);
    cat(b, (int)sizeof b, " (rip ");
    cat_hex64(b, (int)sizeof b, ck.max_rip);
    cat(b, (int)sizeof b, "); ticks segurados (PIT adiantado): ");
    cat_u(b, (int)sizeof b, (unsigned)ck.held, 1);
    cat(b, (int)sizeof b, "\n");
    puts_k(b);
  }
  if (ck.nlog) {
    uint32_t i;
    puts_k("  ultimas paradas >= 5 ms (o rip e onde o IRQ0 voltou):\n");
    for (i = 0; i < ck.nlog; i++) {
      b[0] = 0;
      cat(b, (int)sizeof b, "    ");
      cat_u(b, (int)sizeof b, ck.log[i].ms, 1);
      cat(b, (int)sizeof b, " ms  ");
      clock_ago(b, (int)sizeof b, ck.now, ck.log[i].at);
      cat(b, (int)sizeof b, "  rip ");
      cat_hex64(b, (int)sizeof b, ck.log[i].rip);
      cat(b, (int)sizeof b, "\n");
      puts_k(b);
    }
  }
  return 0;
}

/* REBOOT [motivo]: registra no BOOT.LOG, no TEMP.LOG e no SERIAL.LOG e
 * reinicia como o Ctrl+Alt+Del (sys_reboot). Assim, num desligamento sem
 * explicacao, da para ver se o boot anterior terminou por este comando. */
#include "reboot.h"
uint32_t net_ms(void);
int serial_log_save(void);
void thermal_note(const char* line);
void wine_dump_waits(void);
void puts_k(const char* s);

/* "AAAA-MM-DD hh:mm:ss UTC  REBOOT <motivo>, no ar ha N min S s" no BOOT.LOG
 * (D:, U:, Z:) e no TEMP.LOG, como o comando REBOOT. Ctrl+Alt+Del (hang.c).
 * Quem chama segura o BKL (ou o sistema ja parou: fs_panic). */
void version_reboot_note(const char* motivo) {
  static const char order[] = {'D', 'U', 'Z'};
  char line[200];
  int d = rtc_date(), t = rtc_time(), i;
  uint32_t up = net_ms() / 1000u;
  line[0] = 0;
  if (d > 0) {
    cat_u(line, (int)sizeof line, (unsigned)(d / 10000), 4);
    cat(line, (int)sizeof line, "-");
    cat_u(line, (int)sizeof line, (unsigned)(d / 100 % 100), 2);
    cat(line, (int)sizeof line, "-");
    cat_u(line, (int)sizeof line, (unsigned)(d % 100), 2);
  } else {
    cat(line, (int)sizeof line, "sem data RTC");
  }
  cat(line, (int)sizeof line, " ");
  if (t >= 0) {
    cat_u(line, (int)sizeof line, (unsigned)(t / 10000), 2);
    cat(line, (int)sizeof line, ":");
    cat_u(line, (int)sizeof line, (unsigned)(t / 100 % 100), 2);
    cat(line, (int)sizeof line, ":");
    cat_u(line, (int)sizeof line, (unsigned)(t % 100), 2);
  }
  cat(line, (int)sizeof line, " UTC  REBOOT ");
  cat(line, (int)sizeof line, motivo ? motivo : "");
  cat(line, (int)sizeof line, ", no ar ha ");
  cat_u(line, (int)sizeof line, up / 60u, 1);
  cat(line, (int)sizeof line, " min ");
  cat_u(line, (int)sizeof line, up % 60u, 2);
  cat(line, (int)sizeof line, " s\r\n");
  serial_puts("[reboot] ");
  serial_puts(line);
  for (i = 0; i < (int)sizeof order; i++)
    if (try_log(order[i], line) == 0) break;
  thermal_note(line + 11);
}

/* Registra "REBOOT/DESLIGA pelo comando ..." como o REBOOT sempre fez. */
static void parada_log(const char* acao, int argc, char** argv) {
  static const char order[] = {'D', 'U', 'Z'};
  char line[200];
  int d = rtc_date(), t = rtc_time(), i;
  uint32_t up = net_ms() / 1000u;
  line[0] = 0;
  if (d > 0) {
    cat_u(line, (int)sizeof line, (unsigned)(d / 10000), 4);
    cat(line, (int)sizeof line, "-");
    cat_u(line, (int)sizeof line, (unsigned)(d / 100 % 100), 2);
    cat(line, (int)sizeof line, "-");
    cat_u(line, (int)sizeof line, (unsigned)(d % 100), 2);
  } else {
    cat(line, (int)sizeof line, "sem data RTC");
  }
  cat(line, (int)sizeof line, " ");
  if (t >= 0) {
    cat_u(line, (int)sizeof line, (unsigned)(t / 10000), 2);
    cat(line, (int)sizeof line, ":");
    cat_u(line, (int)sizeof line, (unsigned)(t / 100 % 100), 2);
    cat(line, (int)sizeof line, ":");
    cat_u(line, (int)sizeof line, (unsigned)(t % 100), 2);
  }
  cat(line, (int)sizeof line, " UTC  ");
  cat(line, (int)sizeof line, acao);
  cat(line, (int)sizeof line, " pelo comando, no ar ha ");
  cat_u(line, (int)sizeof line, up / 60u, 1);
  cat(line, (int)sizeof line, " min ");
  cat_u(line, (int)sizeof line, up % 60u, 2);
  cat(line, (int)sizeof line, " s");
  if (argc > 1) {
    cat(line, (int)sizeof line, ":");
    for (i = 1; i < argc; i++) {
      cat(line, (int)sizeof line, " ");
      cat(line, (int)sizeof line, argv[i]);
    }
  }
  cat(line, (int)sizeof line, "\r\n");
  serial_puts("[reboot] ");
  serial_puts(line);
  for (i = 0; i < (int)sizeof order; i++)
    if (try_log(order[i], line) == 0) break;
  thermal_note(line + 11);              /* sem a data: o TEMP.LOG so tem hora */
  wine_dump_waits();                    /* [wine-dump]: esperas do Claude etc. */
  syslog_stamp();
  {
    const char* r = line;                /* so "REBOOT ...": o log ja poe a hora */
    while (*r && !(r[0] == acao[0] && r[1] == acao[1] && r[2] == acao[2])) r++;
    syslog_puts(*r ? r : line);
  }
  syslog_save_now();                    /* SET SYSTEMLOG=1: CONSOLE.LOG ja */
  (void)serial_log_save();
}

int cmd_reboot(int argc, char** argv) {
  puts_k("Registrando e reiniciando...\n");
  parada_log("REBOOT", argc, argv);
  sys_reboot();
}

/* Desligar do menu S do WIN: registra como o REBOOT e desliga (ACPI S5). */
int cmd_desligar(int argc, char** argv) {
  puts_k("Registrando e desligando...\n");
  parada_log("DESLIGA", argc, argv);
  sys_poweroff();
}
