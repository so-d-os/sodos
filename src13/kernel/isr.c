/* isr.c - Exception dispatch com sistema de erro detalhado (VGA direto, freestanding) */
#include <stdint.h>
#include "isr.h"
#include "irq.h"
#include "pic.h"
#include "serial.h"
#include "visual.h"
#include "trace.h"
#include "module.h"
#include "drives.h"
#include "sched.h"
#include "net.h"

#include "fbcon.h"
#include "smp.h"
#include "kthread.h"
#include "troca.h"
#include "vt.h"
void gpu_crash_text(void);   /* video/gpu.c */
#define VGA vga_text  /* 0xB8000, ou a copia do fbcon no UEFI */
#define ATTR 0x1F00  /* fundo azul, texto branco */

static void vga_putc(int row, int col, char c) {
  if (row >= 0 && row < 25 && col >= 0 && col < 80)
    VGA[row * 80 + col] = (uint16_t)(unsigned char)c | ATTR;
}

static void vga_puts_at(int row, int* col, const char* s) {
  while (*s) {
    vga_putc(row, *col, *s++);
    (*col)++;
  }
}

/* Imprime uint32_t em hex (8 dígitos) na posição (row, col); retorna col após */
static void print_hex(uint32_t v, int row, int* col) {
  static const char hex[] = "0123456789ABCDEF";
  int i;
  for (i = 7; i >= 0; i--) {
    vga_putc(row, (*col)++, hex[(v >> (i * 4)) & 0xF]);
  }
}

/* Endereco lido pelo handler sem gerar outra falta: canonico e mapeado nas
 * tabelas do CR3 (que ficam em memoria identidade abaixo de 4 GB). */
static int mapped(uint64_t va) {
  uint64_t cr3, e;
  volatile uint64_t* t;
  int sh;
  if ((uint64_t)((int64_t)(va << 16) >> 16) != va) return 0;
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

/* Para o hang.c (HANG.LOG): o mesmo teste, de fora. */
int isr_va_mapped(uint64_t va) { return mapped(va); }

static int dump_stack_words(uint64_t rsp, int row) {
  if ((rsp & 7u) || !mapped(rsp) || !mapped(rsp + 47u)) {
    int c = 0;
    vga_puts_at(row, &c, "RSP nao mapeado: pilha nao lida");
    return row + 1;
  }
  volatile uint64_t* p = (volatile uint64_t*)(uintptr_t)rsp;
  for (int i = 0; i < 6 && row < 25; i++) {
    int c = 0;
    vga_puts_at(row, &c, "RSP+");
    vga_putc(row, c++, '0' + (char)i);
    vga_puts_at(row, &c, "*8: 0x");
    print_hex((uint32_t)(p[i] >> 32), row, &c);
    print_hex((uint32_t)p[i], row, &c);
    row++;
  }
  return row;
}

/* Opcional: imprime em decimal (sem libc) */
static void print_dec(uint32_t v, int row, int* col) {
  char buf[12];
  int n = 0;
  if (v == 0) {
    buf[n++] = '0';
  } else {
    while (v > 0 && n < 11) {
      buf[n++] = (char)('0' + (v % 10));
      v /= 10;
    }
  }
  while (n > 0)
    vga_putc(row, (*col)++, buf[--n]);
}

/* ---- CRASH.LOG -------------------------------------------------------
 * O notebook nao tem COM1: antes da tela azul o handler grava o que sabe em
 * D:\CRASH.LOG (senao na unidade do .EXE, senao U:; o ramdisk Z: so se
 * nenhum desses aceitar, ver crash_save). O disco funciona
 * com interrupcoes desligadas (IDE e xHCI por polling, relogio lido do PIT);
 * o sched_freeze impede o FAT de ceder a vez a outra tarefa. Tudo roda numa
 * pilha propria: a do programa pode ser justamente o que estourou. */

static char crash_txt[16384];
static int crash_n;
static const char* crash_path;  /* unidade onde gravou, ou 0 */
static isr_frame_t* crash_f;
static uint64_t crash_cr2;
static uint8_t crash_stack[65536] __attribute__((aligned(16)));
static volatile int crash_depth;
static char crash_rip[48];  /* "QEMU.EXE+0x..." para a tela */
static int crash_prog;      /* 1: so o programa foi encerrado (isr_prog_abort) */
static const char* prog_why;     /* por que o prog_abort_ok recusou, ou 0 */
static volatile int prog_in_abort; /* 1: dentro do isr_prog_abort */
static isr_frame_t prog_f;       /* a falta que o isr_prog_abort trata */

static void lc(char c) {
  if (crash_n < (int)sizeof(crash_txt) - 1) crash_txt[crash_n++] = c;
}
static void ls(const char* s) {
  while (*s) lc(*s++);
}
static void lhex(uint64_t v, int digits) {
  static const char hex[] = "0123456789ABCDEF";
  while (digits-- > 0) lc(hex[(v >> (digits * 4)) & 0xF]);
}
static void lh64(uint64_t v) { lhex(v, 16); }
static void ldec(uint64_t v) {
  char b[21];
  int n = 0;
  do b[n++] = (char)('0' + v % 10); while ((v /= 10) && n < 20);
  while (n) lc(b[--n]);
}

static const char* vec_name(uint64_t v) {
  static const char* const n[] = {
    "#DE divisao por zero", "#DB debug", "NMI", "#BP breakpoint", "#OF overflow",
    "#BR bound", "#UD instrucao invalida", "#NM sem FPU", "#DF double fault",
    "coproc", "#TS TSS invalido", "#NP segmento ausente", "#SS falta na pilha",
    "#GP protecao geral", "#PF falta de pagina", "reservado", "#MF x87",
    "#AC alinhamento", "#MC machine check", "#XM SIMD (SSE)", "#VE virtualizacao",
    "#CP control protection" };
  return v < sizeof(n) / sizeof(n[0]) ? n[v] : "reservado";
}

/* Pid do codigo que esta nesta CPU: a thread, ou a thread principal (o
 * mod_current_pid sozinho e o do dono do BKL, talvez outra CPU). */
static uint32_t fault_pid(void) {
  return kt_in_thread() ? kt_cur_pid() : mod_world_pid();
}

extern char __bss_start[];
#define KERNEL_LOAD 0x01000000ull

/* Onde fica o endereco a: "QEMU.EXE+0x1234" ou "kernel+0x..". 0 = em nenhum. */
static int where(uint64_t a) {
  struct mod_info m;
  int i;
  if (a >= KERNEL_LOAD && a < (uint64_t)(uintptr_t)__bss_start) {
    ls("kernel+0x");
    lhex(a - KERNEL_LOAD, 6);
    return 1;
  }
  /* Kernel trocado a quente (TROCA.EXE): "troca2+0x..." = bloco da 2a troca,
   * na ordem do .text do ELF aplicado (addr2line com o endereco do .text). */
  if ((i = troca_bloco(a)) != 0) {
    ls("troca");
    ldec((uint64_t)i);
    ls("+0x");
    lhex(a - troca_bloco_lo(i), 6);
    return 1;
  }
  for (i = 0; i < MOD_MAX; i++) { /* modulos acima de 4 GB tambem (SOX2) */
    if (!mod_get(i, &m) || !m.base) continue;
    if (a >= m.base && a < (uint64_t)m.base + m.size) {
      ls(m.name);
      ls("+0x");
      lhex(a - m.base, 8);
      return 1;
    }
  }
  return 0;
}

static void crash_build(void) {
  isr_frame_t* f = crash_f;
  struct mod_info m;
  uint64_t cr0, cr3, cr4;
  int i;
  __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
  __asm__ volatile ("mov %%cr3, %0" : "=r"(cr3));
  __asm__ volatile ("mov %%cr4, %0" : "=r"(cr4));
  crash_n = 0;
  ls("SODOS CRASH.LOG\r\nuptime ");
  ldec(net_ms());
  ls(" ms  pid ");
  ldec(fault_pid());
  ls("  exe da unidade ");
  lc(mod_exe_drive() ? mod_exe_drive() : '-');
  ls(":  cpu ");
  {
    /* pelo LAPIC (o GS pode estar no meio de uma troca); ESR: erros de
     * entrega do LAPIC desta CPU (bit 6 = recebeu vetor ilegal) */
    int cpu = smp_cpu_self();
    uint32_t esr = smp_lapic_esr();
    if (cpu < 0) ls("?");
    else ldec((uint64_t)cpu);
    ls("  esr ");
    if (esr == 0xFFFFFFFFu) ls("-");
    else {
      ls("0x");
      lhex(esr, 2);
    }
  }
  ls("\r\n");
  if (crash_prog) ls("falta no codigo do programa: so ele foi encerrado, o sistema seguiu\r\n");
  if (!crash_prog && prog_in_abort) {
    ls("FALTA DENTRO DO isr_prog_abort (encerrando so o programa). A falta original:\r\n  vetor ");
    ldec(prog_f.int_no);
    ls(" RIP=");
    lh64(prog_f.eip);
    ls(" ");
    where(prog_f.eip);
    ls("\r\n");
  } else if (!crash_prog && prog_why) {
    ls("encerrar so o programa: recusado (");
    ls(prog_why);
    ls(")\r\n");
  }
  ls("\r\nvetor ");
  ldec(f->int_no);
  ls(" ");
  ls(vec_name(f->int_no));
  ls("  err=0x");
  lhex(f->err_code, 8);
  if (f->int_no == 14) {
    ls(f->err_code & 1u ? "  (protecao" : "  (pagina ausente");
    ls(f->err_code & 2u ? ", escrita" : ", leitura");
    if (f->err_code & 16u) ls(", busca de instrucao");
    if (f->err_code & 8u) ls(", bit reservado");
    ls(")");
  }
  ls("\r\nRIP=");
  lh64(f->eip);
  ls("  ");
  {
    int at = crash_n;
    if (!where(f->eip)) ls("(fora do kernel e dos modulos)");
    for (i = 0; at + i < crash_n && i < (int)sizeof(crash_rip) - 1; i++)
      crash_rip[i] = crash_txt[at + i];
    crash_rip[i] = 0;
  }
  ls("\r\nRSP=");
  lh64(f->esp_dummy);
  ls(" RBP=");
  lh64(f->ebp);
  ls(" CR2=");
  lh64(crash_cr2);
  ls("\r\nRAX=");
  lh64(f->rax);
  ls(" RBX=");
  lh64(f->rbx);
  ls(" RCX=");
  lh64(f->rcx);
  ls("\r\nRDX=");
  lh64(f->rdx);
  ls(" RSI=");
  lh64(f->rsi);
  ls(" RDI=");
  lh64(f->rdi);
  ls("\r\nR8 =");
  lh64(f->r8);
  ls(" R9 =");
  lh64(f->r9);
  ls(" R10=");
  lh64(f->r10);
  ls(" R11=");
  lh64(f->r11);
  {
    /* isr_stubs.asm: r12-r15 no momento da excecao (a ultima, de qualquer CPU) */
    extern volatile uint64_t isr_exc_r12[4];
    ls("\r\nR12=");
    lh64(isr_exc_r12[0]);
    ls(" R13=");
    lh64(isr_exc_r12[1]);
    ls(" R14=");
    lh64(isr_exc_r12[2]);
    ls(" R15=");
    lh64(isr_exc_r12[3]);
  }
  ls("\r\nCS=");
  lhex(f->cs, 4);
  ls(" SS=");
  lhex(f->ss, 4);
  ls(" RFLAGS=");
  lhex(f->eflags, 8);
  ls(" CR0=");
  lhex(cr0, 8);
  ls(" CR3=");
  lhex(cr3, 8);
  ls(" CR4=");
  lhex(cr4, 8);
  ls("\r\n");

  if (mapped(f->eip) && mapped(f->eip + 15u)) {
    volatile uint8_t* p = (volatile uint8_t*)(uintptr_t)f->eip;
    ls("bytes em RIP:");
    for (i = 0; i < 16; i++) {
      lc(' ');
      lhex(p[i], 2);
    }
    ls("\r\n");
  }

  ls("\r\nmodulos (base tamanho nome):\r\n");
  for (i = 0; i < MOD_MAX; i++) {
    if (!mod_get(i, &m)) continue;
    ls("  ");
    lhex(m.base, (m.base >> 32) ? 12 : 8);
    lc(' ');
    lhex(m.size, 8);
    lc(' ');
    ls(m.is_dll ? "DLL " : "EXE ");
    ls(m.name);
    ls("  pid ");
    ldec(m.pid);
    ls("\r\n");
  }

  ls("\r\npilha a partir de RSP");
  if ((f->esp_dummy & 7u) || !mapped(f->esp_dummy)) {
    ls(": RSP nao mapeado (pilha estourada ou corrompida?)\r\n");
  } else {
    volatile uint64_t* sp = (volatile uint64_t*)(uintptr_t)f->esp_dummy;
    ls(" (* = aponta para codigo):\r\n");
    for (i = 0; i < 64; i++) {
      uint64_t a = (uint64_t)(uintptr_t)&sp[i];
      if ((a & 0xFFFu) == 0 && !mapped(a)) {
        ls("  (fim da memoria mapeada)\r\n");
        break;
      }
      ls("  +");
      lhex((uint64_t)i * 8u, 3);
      lc(' ');
      lh64(sp[i]);
      {
        int mark = crash_n;
        ls("  * ");
        if (!where(sp[i])) crash_n = mark;
      }
      ls("\r\n");
    }
  }

  ls("\r\ncadeia de RBP:\r\n");
  {
    uint64_t bp = f->ebp;
    for (i = 0; i < 16; i++) {
      volatile uint64_t* fr;
      if ((bp & 7u) || !mapped(bp) || !mapped(bp + 15u)) {
        ls("  (RBP=");
        lh64(bp);
        ls(" fora da memoria: fim)\r\n");
        break;
      }
      fr = (volatile uint64_t*)(uintptr_t)bp;
      ls("  ret ");
      lh64(fr[1]);
      ls("  ");
      where(fr[1]);
      ls("\r\n");
      if (fr[0] <= bp) break;
      bp = fr[0];
    }
  }

  ls("\r\ntrace do kernel (mais recente por ultimo):\r\n");
  crash_n += trace_dump_text(crash_txt + crash_n, (int)sizeof(crash_txt) - 1 - crash_n);
  crash_txt[crash_n] = 0;
}

/* Ordem: D: (o disco do sistema), a unidade do .EXE, U:. O ramdisk Z: e FAT
 * como os outros, mas some no reset: antes um programa rodando do Z: levava
 * o log da tela azul para la (30/11/2026, "Log gravado em Z:\CRASH.LOG" e
 * nada depois do boot). Ele fica para a segunda volta, so se nenhum disco
 * de verdade aceitou: numa falta so do programa o sistema segue e o Z:
 * ainda serve. */
static void crash_save(int panic) {
  static char path[] = "?:\\CRASH.LOG";
  char order[3] = { 'D', mod_exe_drive(), 'U' };
  int i, k, volta;
  crash_path = 0;
  fs_panic = panic; /* tela azul: o dono da trava pode ser quem caiu */
  for (i = 0; i < 3; i++)
    if (order[i] >= 'a' && order[i] <= 'z') order[i] = (char)(order[i] - 32);
  for (volta = 0; volta < 2 && !crash_path; volta++) {
    for (i = 0; i < 3; i++) {
      char L = order[i];
      if (!L) continue;
      for (k = 0; k < i; k++) if (order[k] == L) break;
      if (k < i) continue;
      /* So disco FAT ja montado: C: e RAM e some com o reset; U: sem pendrive
       * faria o xHCI procurar de novo. */
      if (drives_kind_name(L)[0] != 'F') continue;
      if (drives_is_ramdisk(L) != volta) continue;
      path[0] = L;
      if (file_save(path, crash_txt, crash_n) >= 0) {
        crash_path = path;
        break;
      }
    }
  }
  fs_panic = 0;
}

static void crash_on_stack(void) {
  crash_build();
  serial_puts("[exc] CRASH.LOG:\n");
  serial_puts(crash_txt);
  crash_save(1);
}

/* ---- Falta no codigo do proprio programa (thread principal) ----
 * Antes virava tela azul: o Firefox sem memoria chama o MOZ_CRASH (escreve
 * no endereco 0 de proposito, CRASH.LOG de 2026-11-27) e o SODOS inteiro
 * parava. Quando a falta e no codigo de um modulo do programa corrente (o EXE
 * ou as DLLs dele, nao o kernel nem DLLs do sistema), com IF ligado e pilha
 * em ordem, o isr_common pula para isr_prog_abort como faz com a entrada de
 * falhas do programa: ela grava o CRASH.LOG com o disco normal (as outras
 * CPUs seguem) e sai pelo mod_exit, o mesmo caminho do exit(). */
extern int mod_depth;          /* modrun.asm */
void mod_exit(int code);
static uint64_t prog_cr2;
static volatile int prog_abort_busy;

static int prog_owns(uint64_t a, uint32_t pid) {
  struct mod_info m;
  int i;
  /* sem o corte em 4 GB: o EXE SOX2 pode ficar acima (o FIREFOX.EXE em
   * 0xBE2429000); com o corte, uma falha nele derrubava o sistema inteiro
   * em vez de encerrar so o programa (CRASH.LOG de 30/11/2026) */
  for (i = 0; i < MOD_MAX; i++) {
    if (!mod_get(i, &m) || !m.base || m.pid != pid) continue;
    if (a >= m.base && a < (uint64_t)m.base + m.size) return 1;
  }
  return 0;
}

/* EXE do Windows: o EXE e as DLLs dele sao do WINE.DLL, fora da tabela de
 * modulos. Vale codigo fora de qualquer modulo (imagens PE, JIT) e o proprio
 * WINE.DLL, que roda pelo processo; DLL do sistema (FAT32.DLL, drivers) ou de
 * outro programa, nao. CRASH.LOG de 01/12/2026: int3 no DllMain de uma DLL
 * importada pelo EXE de Z:, antes do WINE.DLL armar a entrada de falhas, virou
 * tela azul. */
static int pe_owns(uint64_t a, uint32_t pid) {
  struct mod_info m;
  int i;
  if (!mod_pid_is_pe(pid)) return 0;
  for (i = 0; i < MOD_MAX; i++) {
    if (!mod_get(i, &m) || !m.base) continue;
    if (a < m.base || a >= (uint64_t)m.base + m.size) continue;
    if (m.pid == pid) return 1;
    return m.name[0] == 'W' && m.name[1] == 'I' && m.name[2] == 'N' && m.name[3] == 'E' && m.name[4] == '.' &&
           m.name[5] == 'D' && m.name[6] == 'L' && m.name[7] == 'L' && !m.name[8];
  }
  return 1;
}

/* Programa nativo que pulou para a pagina 0 (ponteiro de funcao NULL, ou um
 * ret numa pilha zerada): o RIP nao fica em modulo nenhum e a falta virava
 * tela azul. CRASH.LOG de 07/12/2026: #PF RIP=0 CR2=0 RBP=0, pid 203, pilha
 * 0x69671BD0 (pthreads cooperativas LP64 cortavam o rsp em 32 bits). Nada do
 * kernel roda na pagina 0; a pilha tem que estar fora da memoria baixa do
 * kernel (imagem, pilha de boot, heap do kmalloc ficam abaixo de 16 MB), que
 * e onde o heap alto (umalloc) dos programas comeca. */
#define PROG_NULL_PAGE 0x1000u
#define PROG_HEAP_LO   0x1000000u
static int prog_null_jump(const isr_frame_t* f) {
  return f->eip < PROG_NULL_PAGE && f->esp_dummy >= PROG_HEAP_LO;
}

static int prog_abort_ok(const isr_frame_t* f) {
  uint32_t pid = mod_world_pid();
  uint64_t v = f->int_no;
#define RECUSA(s) do { prog_why = (s); return 0; } while (0)
  prog_why = 0;
  if (!pid) RECUSA("sem programa corrente");
  if (crash_depth) RECUSA("ja na tela azul");
  if (mod_depth <= 0) RECUSA("mod_depth 0");
  if (kt_in_thread()) RECUSA("thread do programa");
  /* 3 (#BP), 4 (#OF), 5 (#BR): int3/into/bound do programa (IMMEDIATE_CRASH,
   * panico do Rust/Zig) */
  if (v != 0 && v != 3 && v != 4 && v != 5 && v != 6 && v != 13 && v != 14 && v != 16 && v != 17 && v != 19)
    RECUSA("vetor fora da lista");
  if (!(f->eflags & 0x200u)) RECUSA("IF desligado");  /* cli: pode estar segurando algo */
  /* troca_texto inclui a imagem do boot: o teste dela vem antes, senao toda
   * falta no kernel saia como "kernel trocado" (CRASH.LOG de 12/12/2026) */
  if (f->eip >= KERNEL_LOAD && f->eip < (uint64_t)(uintptr_t)__bss_start) RECUSA("RIP no kernel");
  if (troca_texto(f->eip)) RECUSA("RIP no kernel trocado");
  if (!prog_owns(f->eip, pid) && !pe_owns(f->eip, pid) && !prog_null_jump(f))
    RECUSA("RIP fora dos modulos do programa");
  /* isr_prog_abort roda logo abaixo do frame */
  if (!mapped((uint64_t)(uintptr_t)f - 0x4000) || !mapped((uint64_t)(uintptr_t)f - 1)) RECUSA("pilha abaixo do frame sem mapa");
  if (__atomic_exchange_n(&prog_abort_busy, 1, __ATOMIC_ACQUIRE)) RECUSA("outro encerramento em curso");
#undef RECUSA
  return 1;
}

static void isr_prog_abort(void) __attribute__((noreturn, used));
static void isr_prog_abort(void) {
  uint32_t pid;
  prog_in_abort = 1;
  kt_bkl_enter_kernel();   /* como uma chamada k_*; o mod_exec acerta a profundidade */
  pid = mod_current_pid(); /* com o BKL: o do programa */
  crash_f = &prog_f;
  crash_cr2 = prog_cr2;
  crash_prog = 1;
  crash_build();
  crash_prog = 0;
  serial_puts("[exc] falta no programa pid=");
  serial_hex32(pid);
  serial_puts(" ");
  serial_puts(crash_rip);
  serial_puts(": programa encerrado, sistema segue. CRASH.LOG:\n");
  serial_puts(crash_txt);
  crash_save(0);
  syslog_stamp();
  syslog_puts("! falta em ");
  syslog_puts(crash_rip[0] ? crash_rip : "?");
  syslog_puts(": programa encerrado");
  if (crash_path) {
    syslog_puts(", log em ");
    syslog_puts(crash_path);
  }
  syslog_puts("\n");
  crash_f = 0;
  prog_in_abort = 0;
  __atomic_store_n(&prog_abort_busy, 0, __ATOMIC_RELEASE);
  mod_exit(MOD_EXIT_FAULT);
  for (;;) __asm__ volatile ("hlt");
}


/* ---- Chamada protegida (kguard_call) ----
 * O kernel chama codigo de fora dele no proprio contexto: o WINE.DLL no fim
 * de cada processo (wine_pid_gone) e no [wine-dump]. Uma falta ali, sem
 * programa corrente, virava tela azul (CRASH.LOG de 04/12/2026: #GP no
 * wnet_pid_gone, a tabela do TCP local lida com o layout errado). Com o
 * kguard_call, uma falta nesta CPU fora do codigo do kernel volta para quem
 * chamou (-1) e o sistema segue; falta no proprio kernel continua fatal. */
#define KG_MAX 64
static struct {
  volatile int on;
  void* jb[5];
  uint64_t rip;
  uint64_t vec;
} kg[KG_MAX];
static void kguard_resume(void) __attribute__((noreturn, used));
static void kguard_resume(void) {
  int c = kt_cpu_index();
  kg[c].on = 0;
  __builtin_longjmp(kg[c].jb, 1);
}
int kguard_call(void (*fn)(uintptr_t), uintptr_t a, uint64_t* fault_rip) {
  int c = kt_cpu_index();
  if (c < 0 || c >= KG_MAX || kg[c].on) { /* aninhada: sem protecao propria */
    fn(a);
    return 0;
  }
  if (__builtin_setjmp(kg[c].jb)) {
    if (fault_rip) *fault_rip = kg[c].rip;
    serial_puts("[kguard] falta na chamada protegida, vetor=0x");
    serial_hex32((uint32_t)kg[c].vec);
    serial_puts(" rip=0x");
    serial_hex32((uint32_t)(kg[c].rip >> 32));
    serial_hex32((uint32_t)kg[c].rip);
    serial_puts(": voltou ao kernel, sistema segue\n");
    return -1;
  }
  kg[c].on = 1;
  fn(a);
  kg[c].on = 0;
  return 0;
}
static int kguard_hit(const isr_frame_t* f) {
  int c = kt_cpu_index();
  uint64_t v = f->int_no;
  if (c < 0 || c >= KG_MAX || !kg[c].on) return 0;
  if (v != 0 && v != 3 && v != 4 && v != 5 && v != 6 && v != 13 && v != 14 && v != 16 && v != 17 && v != 19) return 0;
  if (f->eip >= KERNEL_LOAD && f->eip < (uint64_t)(uintptr_t)__bss_start) return 0; /* no kernel: fatal */
  if (troca_texto(f->eip)) return 0;
  kg[c].rip = f->eip;
  kg[c].vec = v;
  return 1;
}

/* Chama fn com RSP no topo da pilha top; volta para a pilha antiga. */
static void call_on_stack(void (*fn)(void), void* top) {
  __asm__ volatile (
    "mov %%rsp, %%rbx\n\t"
    "mov %0, %%rsp\n\t"
    "call *%1\n\t"
    "mov %%rbx, %%rsp\n\t"
    : : "r"(top), "r"(fn)
    : "rax", "rbx", "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11", "memory", "cc");
}

/* ---- Excecoes entregues ao programa (sinais sincronos) ----
 * Tudo roda em ring 0 na pilha de quem falhou, entao "entregar" e so trocar o
 * destino do iretq: o isr_common pula para a entrada registrada com rdi = o
 * frame salvo (que fica intacto acima da nova pilha) e rsi = CR2. A libc
 * (c_compiler/lib/sigfault64.c) monta siginfo/ucontext, chama o handler do
 * sigaction e retoma no contexto que ele deixou. O SpiderMonkey precisa disso:
 * os traps de WebAssembly sao ud2 e esperam SIGILL. */
static const isr_ret_t isr_ret0 = { 0, 0 };

/* A entrada e estado do processo (module.c, ao lado da tabela de programas
 * rodando), sem limite proprio: antes eram 32 vagas aqui. */
int isr_fault_set(uint64_t entry) {
  uint32_t pid = mod_current_pid();
  if (!pid) return -1;
  return mod_fault_set(pid, entry);
}

static uint64_t fault_target(const isr_frame_t* f) {
  uint32_t pid = fault_pid();
  uint64_t v = f->int_no;
  if (!pid || crash_depth) return 0;
  if (v != 0 && v != 3 && v != 6 && v != 13 && v != 14 && v != 16 && v != 17 && v != 19) return 0;
  /* int3 so vai para programas do Windows (EXCEPTION_BREAKPOINT); a libc nao
   * tem SIGTRAP e os programas do SODOS seguem como antes */
  if (v == 3 && !kt_win_teb_get()) return 0;
  /* Falta dentro do kernel (num k_* chamado pelo programa): tela de sempre.
   * Inclui o codigo de um kernel trocado a quente (troca.c). */
  if (troca_texto(f->eip)) return 0;
  /* rip baixo: so programa do Windows (chamada por ponteiro NULL vira excecao dele) */
  if (f->eip < 0x100000 && !kt_win_teb_get()) return 0;
  /* A entrada roda logo abaixo do frame: a pilha tem que existir ali. */
  if (!mapped((uint64_t)(uintptr_t)f - 0x4000) || !mapped(f->esp_dummy)) return 0;
  return mod_fault_get(pid);
}

/* ---------- amostragem de CPU (smp prof) ----------
 * Para achar onde o tempo vai no PC real (sem monitor do QEMU): a cada tique
 * do timer (LAPIC 4 ms nas outras CPUs; PIT da CPU0 1 a cada 4 ms) guarda
 * cpu, pid e o rip interrompido num anel. "smp prof save" grava o anel em
 * \LOG\PROF.BIN (uint64: cpu<<56 | (pid&0xFF)<<48 | rip). */
#define PROF_N 131072u
uint64_t prof_buf[PROF_N];
volatile uint32_t prof_i;
volatile int prof_on;
uint32_t um_owner(void);
int kt_cpu_index(void);
void* kt_cur_fn(void);   /* kthread.c: 0 no mundo e em threads de programa */
static void prof_hit(uint64_t rip) {
  uint32_t i = __atomic_fetch_add(&prof_i, 1u, __ATOMIC_RELAXED);
  prof_buf[i & (PROF_N - 1u)] = (rip & 0x0000FFFFFFFFFFFFull) | ((uint64_t)(um_owner() & 0xFFu) << 48) |
                                ((uint64_t)(kt_cpu_index() & 0xFF) << 56);
}

/* ---------- vetor 0 sem divisao ----------
 * O #DE e falta: o RIP do quadro aponta para o div/idiv que dividiu. CRASH.LOG
 * de 12/12/2026 (Claude Setup recem-aberto no WINE, VM do WSL na CPU 7): vetor
 * 0 com o RIP num "pop %r12" logo depois de um pushf no bkl_take, e o valor do
 * pushf no topo da pilha. Foi uma interrupcao que entrou pelo vetor 0, nao uma
 * divisao; virava tela azul. Agora: se no RIP nao ha divisao, registra (CPU,
 * RIP, ESR do LAPIC) e segue. Na duvida (RIP sem mapa, prefixos demais,
 * opcode de divisao) e #DE de verdade, o caminho de sempre.
 * Divisao: F6/F7 com reg 6 (div) ou 7 (idiv) no ModRM; D4 (aam, codigo de 32
 * bits). Prefixos: 66 67 F0 F2 F3, segmento, REX 40..4F (no codigo de 32 bits
 * sao inc/dec: contar como prefixo so faz achar divisao a mais, o lado seguro). */
static int rip_divides(uint64_t rip) {
  volatile const uint8_t* p;
  int i;
  if (!mapped(rip) || !mapped(rip + 15u)) return 1;
  p = (volatile const uint8_t*)(uintptr_t)rip;
  for (i = 0; i < 14; i++) {
    uint8_t b = p[i];
    if (b == 0x66 || b == 0x67 || b == 0xF0 || b == 0xF2 || b == 0xF3 || b == 0x26 || b == 0x2E ||
        b == 0x36 || b == 0x3E || b == 0x64 || b == 0x65 || (b >= 0x40 && b <= 0x4F))
      continue;
    if (b == 0xD4) return 1;
    if (b == 0xF6 || b == 0xF7) {
      uint8_t reg = (uint8_t)((p[i + 1] >> 3) & 7u);
      return reg == 6 || reg == 7;
    }
    return 0;
  }
  return 1;
}

/* Um IRQ do 8259 chegou no vetor v (de excecao, ou sem entrada no IDT)?
 * Devolve -1 (nao: excecao de verdade), -2 (sem causa: ignorado) ou 32+irq
 * (era o IRQ; o PIC ja foi refeito e quem chama trata como esse IRQ).
 * 12/12/2026, build 477 no Lenovo: o vetor 0 voltou com o Claude Setup e,
 * ignorado sem EOI, o IRQ0 parou de vez; o irq_ticks (prazos dos futex,
 * relogio do WINE) parou junto e o instalador ficou esperando timer. O
 * CRASHT pic0 reproduz no QEMU: ICW1 com ICW2 = 0 no mestre faz o IRQ0
 * chegar no vetor 0. 13/12/2026, RODACLAUDE: build 478, o mesmo ICW1 de fora
 * deixou o IMR zerado e o IRQ4 chegou no vetor 4 antes do tique (#OF falso);
 * build 479, a base virou 0xA8 e o IRQ0 caiu num vetor sem entrada no IDT
 * (#GP err 0x543). Com base B o IRQ n chega em B+n: o bit (v & 7) do ISR.
 * O 8259 so entrega na CPU0 (ExtINT pelo LINT0). Vetor 2 fica de fora: e o
 * NMI, e o bit 2 do ISR do mestre e a cascata do escravo. Vetores com codigo
 * de erro (8, 10..14, 17...) nao passam aqui: o quadro viria torto. */
static volatile uint32_t vec0_falsos, vec0_pic;
static volatile uint32_t dr7_refeito; /* definido com a vigia, mais abaixo */
static const uint32_t vet_sem_erro = 0xFFFD82FBu; /* 0..7 menos 2, 9, 15, 16, 18-31 (os do ISR_NOERR) */
/* Vetores que nenhuma instrucao levanta aqui: 9 (so no 386), 15, 20 (#VE, sem
 * EPT do kernel), 22-28 e 31 (reservados). 13/12/2026, build 481, Lenovo com o
 * Claude aberto: rajada do IRQ0 no vetor 0 (trace: isr 0x01, imr 0xEFF8) e
 * depois um vetor 5 (#BR) no ocioso da CPU0, sem bit no ISR, e o kernel parou.
 * BOUND (5) e INTO (4) sao invalidos em 64 bits (CS 0x08): la o 5 tambem so
 * vem de interrupcao. */
static const uint32_t vet_so_int = 0x9FD08200u; /* 9, 15, 20, 22-28, 31 */
/* IRQ de maior prioridade em servico no 8259 (o bit mais baixo do ISR; o 2 do
 * mestre e a cascata: o do escravo), ou -1. */
static int pic_isr_top(uint16_t isr) {
  unsigned m = isr & 0xFFu, sl = (unsigned)(isr >> 8) & 0xFFu;
  if (!m) return -1;
  if (__builtin_ctz(m) != 2) return __builtin_ctz(m);
  return sl ? 8 + __builtin_ctz(sl) : -1;
}
/* NMI_STS (porta 0x61): bit 7 SERR, bit 6 IOCHK. Um NMI de hardware marca um
 * deles; o vetor 2 de um INTA torto nao. */
static inline uint8_t nmi_sts(void) {
  uint8_t v;
  __asm__ volatile("inb $0x61, %0" : "=a"(v));
  return v;
}
/* solto: 0 vetor de excecao sem codigo de erro, 1/2 #GP de vetor sem entrada no
 * IDT (com/sem EXT), 3 vetor 2 (NMI) que nao e de parada nem do hang.c */
static int pic_irq_no_vetor(unsigned v, uint64_t rip, uint64_t rflags, uint64_t cs, int solto) {
  uint32_t n, esr;
  uint16_t isr = 0, imr = 0;
  int cpu, irq = -1, lapic = 0, direto = 0;
  unsigned b = v & 7u;
  cpu = smp_cpu_self();
  if (cpu <= 0) {
    isr = pic_in_service();
    imr = pic_masks();
    if (b != 2 && (isr & (1u << b))) irq = (int)b;
    else if (v != 2 && (isr & 4u) && ((isr >> 8) & (1u << b))) irq = 8 + (int)b; /* escravo */
    if (irq >= 0) {
      direto = 1;
    } else if (solto != 2 && (rflags & 0x200u) && !(solto == 3 && (nmi_sts() & 0xC0u))) {
      /* Qualquer vetor (build 485 no Lenovo: o 3, #BP, no ocioso; antes 0, 2,
       * 4, 5, 0xA5, 0xA6, 0xA8): com IF ligado no ponto interrompido nenhum
       * tratador de IRQ estava rodando, entao um bit em servico no ISR e do
       * INTA que trouxe este vetor. Vale antes de olhar se o vetor podia ser
       * excecao: uma excecao de verdade nao deixa bit no ISR. */
      irq = pic_isr_top(isr);
    }
    if (direto) {
      pic_reinit(0x20, 0x28);
      __atomic_add_fetch(&vec0_pic, 1u, __ATOMIC_RELAXED);
    }
  }
  if (irq < 0) {
    if (solto == 2) return -1; /* sem EXT e sem 8259: um int n do programa */
    if (solto == 3) {
      /* NMI de verdade chega com IF desligado tambem e marca a porta 0x61 */
      if (!(rflags & 0x200u) || (nmi_sts() & 0xC0u)) return -1;
    } else if (solto) {
      /* sem 8259: veio pelo LAPIC (MSI ou IPI com vetor errado); EOI se
       * ele ficou em servico, senao o LAPIC segura os de prioridade menor */
      lapic = smp_lapic_in_service(v);
      if (lapic) smp_ipi_ack();
    } else {
      /* #OF nao existe em 64 bits (INTO e invalido): vetor 4 so de interrupcao */
      if (v == 0) {
        if (rip_divides(rip)) return -1;
      } else if (v == 5) {
        if ((cs & 0xFFFFu) != 0x08u) return -1; /* BOUND existe no codigo de 32 bits */
      } else if (v != 4 && !((vet_so_int >> v) & 1u)) {
        return -1;
      }
    }
    /* E interrupcao, mas o vetor nao bate com nenhum bit do ISR. 13/12/2026,
     * build 483 no Lenovo: vetor 0xA5 com o ISR so com o IRQ0 (0x01) e o IMR
     * intacto (0xEFF8): o 8259 nao perdeu a base, o vetor do INTA e que veio
     * torto (antes 0, 4, 5, 0xA8, sempre com o bit 0 no ISR; uma vez o LAPIC
     * marcou ESR 0x40, vetor ilegal). Ignorado sem EOI, o bit do IRQ0 ficou
     * preso no ISR e segurou o relogio, o teclado (IRQ1) e o touchpad (IRQ12):
     * nada clicava e o uptime andou 53 s em 4 min. Com IF ligado no ponto
     * interrompido nenhum tratador de IRQ estava rodando: o bit em servico e
     * deste INTA. Trata como esse IRQ (o tratador manda o EOI). */
    if (!lapic && cpu <= 0 && (rflags & 0x200u) && (irq = pic_isr_top(isr)) >= 0) {
      pic_reinit(0x20, 0x28);
      __atomic_add_fetch(&vec0_pic, 1u, __ATOMIC_RELAXED);
    }
    if (irq < 0 && solto == 3) return -1; /* sem IRQ em servico: NMI de fato */
  }
  n = __atomic_add_fetch(&vec0_falsos, 1u, __ATOMIC_RELAXED);
  esr = smp_lapic_esr();
  trace_event("8259 vetor/irq/isr", v, (uint32_t)irq, (uint32_t)isr | ((uint32_t)imr << 16));
  /* Os 16 primeiros com tudo; depois 1 a cada 1024 (uma rajada nao afoga o log). */
  if (n <= 16u || (n & 1023u) == 0) {
    serial_puts(irq >= 0 ? "[exc] IRQ do 8259 num vetor errado (INTA torto ou base perdida), PIC refeito (0x20/0x28): vetor="
                         : solto ? "[exc] interrupcao num vetor sem entrada no IDT, segue: vetor="
                                 : "[exc] vetor sem causa no RIP (interrupcao?), segue: vetor=");
    serial_hex32(v);
    serial_puts(" irq=");
    serial_hex32((uint32_t)irq);
    serial_puts(" n=");
    serial_hex32(n);
    serial_puts(" cpu=");
    serial_hex32((uint32_t)cpu);
    serial_puts(" lint0=");
    serial_hex32(smp_lapic_reg(0x350));
    serial_puts(" lint1=");
    serial_hex32(smp_lapic_reg(0x360));
    serial_puts(" irr0=");
    serial_hex32(smp_lapic_reg(0x200));
    serial_puts(" dr7x=");
    serial_hex32(dr7_refeito);
    serial_puts(" pid=");
    serial_hex32(fault_pid());
    serial_puts(" rip=0x");
    serial_hex32((uint32_t)(rip >> 32));
    serial_hex32((uint32_t)rip);
    serial_puts(" rflags=0x");
    serial_hex32((uint32_t)rflags);
    serial_puts(" esr=0x");
    serial_hex32(esr);
    serial_puts(" lapic=");
    serial_hex32((uint32_t)lapic);
    serial_puts(" pic isr=0x");
    serial_hex32(isr);
    serial_puts(" imr=0x");
    serial_hex32(imr);
    serial_puts(" quer=0x");
    serial_hex32(pic_masks_wanted());
    serial_puts("\n");
  }
  /* Sem syslog aqui: a trava dele nao desliga interrupcoes e quem foi
   * interrompido pode estar com ela. O serial desliga (ser_irq_save). */
  return irq >= 0 ? 32 + irq : -2;
}

/* ---------- quem mexe no 8259? ----------
 * Breakpoints de I/O (DR0..DR3 = portas 0x20, 0x24, 0x28, 0x2C, 4 bytes cada;
 * RW = I/O, CR4.DE) em cada CPU: 0x20..0x2F e o 8259 mestre com os aliases
 * do chipset Intel (24/25, 28/29, 2C/2D; os de 0x30..0x3D ficam de fora: LEN 8
 * em I/O e indefinido no manual). Todo in/out ali da um #DB (trap,
 * depois da instrucao). Os do pic.c passam calados; os outros vao para o
 * serial e para o trace do kernel (sai no CRASH.LOG) com cpu, pid, RIP,
 * porta e valor. Se o vetor errado voltar sem nenhum destes, quem escreveu
 * nao foi codigo nesta CPU (SMM/firmware). Na CPU da VM do WSL a saida da VM
 * zera o DR7 (0x400): ali nao vale. */
/* DR7 da vigia; quem zera (a saida de uma VM do VT-x poe 0x400, um
 * SetThreadContext do WINE...) deixava a CPU sem vigia: o isr_dispatch confere
 * a cada entrada e conta as vezes que refez. */
static uint64_t pic_dr7_quer;
static volatile uint32_t dr7_refeito;
void isr_watch_pic(void) {
  uint64_t cr4, dr7 = 0x400u;
  int i;
  __asm__ volatile ("mov %%cr4, %0" : "=r"(cr4));
  if (!(cr4 & 8u)) __asm__ volatile ("mov %0, %%cr4" : : "r"(cr4 | 8u));
  __asm__ volatile ("mov %0, %%dr0" : : "r"((uint64_t)0x20));
  __asm__ volatile ("mov %0, %%dr1" : : "r"((uint64_t)0x24));
  __asm__ volatile ("mov %0, %%dr2" : : "r"((uint64_t)0x28));
  __asm__ volatile ("mov %0, %%dr3" : : "r"((uint64_t)0x2C));
  for (i = 0; i < 4; i++)
    dr7 |= (2ull << (i * 2)) /* Gi */ | (2ull << (16 + i * 4)) /* RW = I/O */ | (3ull << (18 + i * 4)) /* LEN = 4 */;
  __asm__ volatile ("mov %0, %%dr7" : : "r"(dr7));
  pic_dr7_quer = dr7;
}

static volatile uint32_t pic_io_fora;
/* 1 se o #DB era um breakpoint do 8259 (ja tratado). */
static int pic_watch_hit(const isr_frame_t* f) {
  uint64_t dr6;
  uint32_t n, port = 0xFFFFu, op = 0;
  const uint8_t* b = (const uint8_t*)(uintptr_t)f->eip;
  int ok;
  __asm__ volatile ("mov %%dr6, %0" : "=r"(dr6));
  if (!(dr6 & 0xFu)) return 0;
  __asm__ volatile ("mov %0, %%dr6" : : "r"((uint64_t)0xFFFF0FF0u));
  if (pic_io_rip(f->eip)) return 1;
  ok = f->eip >= 4 && mapped(f->eip - 4);
  if (ok) { /* out/in imm8 (E4..E7 nn) ou pela DX (EC..EF) */
    if (b[-2] >= 0xE4 && b[-2] <= 0xE7) { op = b[-2]; port = b[-1]; }
    else if (b[-1] >= 0xEC && b[-1] <= 0xEF) { op = b[-1]; port = (uint32_t)(f->rdx & 0xFFFFu); }
  }
  n = __atomic_add_fetch(&pic_io_fora, 1u, __ATOMIC_RELAXED);
  trace_event("8259 porta: rip/pid/porta-al-cpu", (uint32_t)f->eip,
              ((uint32_t)(f->eip >> 32) << 16) | (fault_pid() & 0xFFFFu),
              (port << 16) | ((uint32_t)(f->rax & 0xFFu) << 8) | ((uint32_t)smp_cpu_self() & 0xFFu));
  if (n <= 64u || (n & 1023u) == 0) {
    serial_puts("[exc] 8259 (porta 0x20..0x2F) acessado fora do pic.c: n=");
    serial_hex32(n);
    serial_puts(" cpu=");
    serial_hex32((uint32_t)smp_cpu_self());
    serial_puts(" pid=");
    serial_hex32(fault_pid());
    serial_puts(" rip=0x");
    serial_hex32((uint32_t)(f->eip >> 32));
    serial_hex32((uint32_t)f->eip);
    serial_puts(" porta=0x");
    serial_hex32(port);
    serial_puts(" op=0x");
    serial_hex32(op);
    serial_puts(" al=0x");
    serial_hex32((uint32_t)(f->rax & 0xFFu));
    serial_puts(" bytes antes:");
    if (ok) {
      int i;
      for (i = 4; i >= 1; i--) {
        serial_puts(" ");
        serial_hex32(b[-i]);
      }
    }
    serial_puts("\n");
  }
  return 1;
}

isr_ret_t isr_dispatch(isr_frame_t* f) {
  __asm__ volatile ("cli");
  if (pic_dr7_quer) {
    uint64_t d7;
    __asm__ volatile ("mov %%dr7, %0" : "=r"(d7));
    if (d7 != pic_dr7_quer) {
      isr_watch_pic();
      __atomic_add_fetch(&dr7_refeito, 1u, __ATOMIC_RELAXED);
    }
  }

  /* IRQ do 8259 num vetor errado (ou o breakpoint das portas dele): antes de
   * tudo (o fault_target entregaria um SIGFPE/#GP falso ao programa). */
  if (f->int_no == 1 && pic_watch_hit(f)) return isr_ret0;
  /* Vetor com codigo de erro (8, 10-14, 17) que chegou SEM ele: interrupcao
   * externa (INTA torto) ou int n. O isr_stubs.asm ve pelo quadro, empilha um
   * 0 e soma 0x100 ao numero. Nunca e a excecao. */
  if (f->int_no >= 0x100u && f->int_no < 0x120u) {
    int k = pic_irq_no_vetor((unsigned)(f->int_no - 0x100u), f->eip, f->eflags, f->cs, 1);
    if (k < 32) return isr_ret0;
    f->int_no = (uint64_t)k;
  }
  if (f->int_no < 32 && ((vet_sem_erro >> f->int_no) & 1u)) {
    int k = pic_irq_no_vetor((unsigned)f->int_no, f->eip, f->eflags, f->cs, 0);
    if (k == -2) return isr_ret0;
    if (k >= 32) f->int_no = (uint64_t)k; /* o IRQ: conta e manda o EOI abaixo */
  }
  /* #GP com IDT (e EXT) no codigo de erro: uma interrupcao externa chegou num
   * vetor sem entrada no IDT (err >> 3) */
  if (f->int_no == 13 && (f->err_code & 2u)) {
    /* sem EXT (o TCG do QEMU nao poe) so se o ISR do 8259 confirmar */
    int k = pic_irq_no_vetor((unsigned)(f->err_code >> 3) & 0xFFu, f->eip, f->eflags, f->cs, (f->err_code & 1u) ? 1 : 2);
    if (k != -1) {
      if (k < 32) return isr_ret0;
      f->int_no = (uint64_t)k;
    }
  }

  /* #DF e #MC sao abortos e chegam pela pilha IST desta CPU (idt.c,
   * tss_init): nada de voltar ao programa nem de encerrar so a thread (ela
   * seguiria na pilha IST). Direto para a tela azul e o CRASH.LOG. Antes do
   * TSS um #DF com a pilha ruim virava triple fault: o PC reiniciava sem
   * registro nenhum (14/12/2026 19:08, S5_RESET_STATUS bit 23). */
  if (f->int_no == 8 || f->int_no == 18) goto fatal;

  /* IPI do SMP (vetor 0xF1): so confirma no LAPIC e volta. */
  if (f->int_no == 0xF1) {
    smp_ipi_ack();
    return isr_ret0;
  }
  /* TROCA.EXE trocando o kernel a quente (troca.c): esta CPU espera aqui. */
  if (f->int_no == TROCA_VETOR) {
    smp_ipi_ack();
    troca_ipi(f->eip);
    return isr_ret0;
  }
  /* Escalonador SMP: EOI antes, porque a troca de tarefa pode demorar a
   * voltar por aqui. kt_irq_enter/leave: se a thread sair da CPU aqui, o RIP
   * dela fica guardado para a troca a quente (kthread.c, troca.c). */
  if (f->int_no == 0xF2) {
    if (prof_on) prof_hit(f->eip);
    smp_ipi_ack();
    kt_irq_enter(f->eip);
    kt_tick_lapic(SMP_TICK_MS);
    kt_irq_leave();
    return isr_ret0;
  }
  if (f->int_no == 0xF3) {
    smp_ipi_ack();
    kt_irq_enter(f->eip);
    kt_ipi_resched();
    kt_irq_leave();
    return isr_ret0;
  }
  if (f->int_no == 0xF5) {          /* MSI do xHCI: acorda a RIT */
    void rit_irq(void);
    smp_ipi_ack();
    kt_irq_enter(f->eip);
    rit_irq();
    kt_ipi_resched();
    kt_irq_leave();
    return isr_ret0;
  }
  if (f->int_no == 0xF4) {
    smp_ipi_ack();
    kt_ipi_tlb();
    return isr_ret0;
  }
  /* Relogio da CPU0 pelo timer do LAPIC (smp_clock_start): o mesmo caminho do
   * IRQ0, sem o 8259 no meio. */
  if (f->int_no == 0xF7) {
    extern volatile int irq_lapic_tick;
    smp_ipi_ack();
    irq_lapic_tick = 1;
    f->int_no = 32;
  }
  /* NMI de parada: outra CPU teve uma excecao fatal. */
  if (f->int_no == 2 && kt_stopping()) {
    for (;;) __asm__ volatile ("cli; hlt");
  }
  /* NMI do Ctrl+Alt+Del com o sistema parado (hang.c): foto desta CPU para o
   * HANG.LOG e volta (ou fica parada enquanto o log e gravado). */
  if (f->int_no == 2) {
    int hang_nmi(isr_frame_t* fr);
    if (hang_nmi(f)) return isr_ret0;
  }
  /* Vetor 2 do INTA torto (13/12/2026, build 484 no Lenovo: NMI na CPU0 com IF
   * ligado, depois dos vetores 0, 0xA5 e 0xA6 com o IRQ0 no ISR): e o IRQ em
   * servico no 8259. Vem depois do NMI de parada e do hang.c. */
  if (f->int_no == 2) {
    int k = pic_irq_no_vetor(2, f->eip, f->eflags, f->cs, 3);
    if (k >= 32) f->int_no = (uint64_t)k;
  }

  /* IRQ 32..47: enviar EOI e retornar (nao travar) */
  if (f->int_no >= 32 && f->int_no <= 47) {
    if (f->int_no == 32 && prof_on) {
      static uint32_t pit_n;
      if ((++pit_n & 3u) == 0) prof_hit(f->eip); /* 1 ms -> 4 ms, como as outras */
    }
    kt_irq_enter(f->eip);
    irq_handle(f);
    kt_irq_leave();
    return isr_ret0;
  }

  /* Falta dentro de uma chamada protegida do kernel (kguard_call): volta
   * para quem chamou. Antes da entrada de falhas: o processo cujo pid esta
   * corrente nao e quem falhou. */
  /* #PF no ECAM guardado (smp.c): so registra quem foi; o destino da falta
   * segue igual (programa, thread ou tela azul). */
  if (f->int_no == 14) {
    void ecam_guard_fault(uint64_t cr2, uint64_t rip, uint64_t err);
    uint64_t a;
    __asm__ volatile ("mov %%cr2, %0" : "=r"(a));
    ecam_guard_fault(a, f->eip, f->err_code);
  }
  if (f->int_no < 32 && kguard_hit(f)) {
    isr_ret_t r;
    __asm__ volatile ("mov %%cr2, %0" : "=r"(r.cr2));
    r.entry = (uint64_t)(uintptr_t)kguard_resume;
    return r;
  }

  /* Programa com entrada de falhas: ele decide (sinal). CR2 volta em rdx. */
  {
    isr_ret_t r;
    __asm__ volatile ("mov %%cr2, %0" : "=r"(r.cr2));
    r.entry = fault_target(f);
    if (r.entry) return r;
  }

  /* Thread de programa que falhou no codigo dele, sem entrada de falhas que
   * a trate: ela termina na hora e o processo inteiro sai na proxima volta do
   * laco do WIN (o resto dele ficava esperando por ela). Threads do proprio
   * kernel (kt_cur_fn != 0) e programas fora do WIN: so a thread. */
  if (kt_in_thread()) {
    if (!troca_texto(f->eip)) {
      uint32_t tpid = kt_cur_pid();
      int mata = tpid && !kt_cur_fn() && win_kill_async(tpid);
      serial_puts("[kt] falta na thread ");
      serial_hex32((uint32_t)kt_thread_self());
      serial_puts(" cpu=");
      serial_hex32((uint32_t)kt_cpu_index());
      serial_puts(" vetor=0x");
      serial_hex32((uint32_t)f->int_no);
      serial_puts(" rip=0x");
      serial_hex32((uint32_t)(f->eip >> 32));
      serial_hex32((uint32_t)f->eip);
      serial_puts(mata ? ": thread encerrada, processo pid=0x" : ": thread encerrada\n");
      if (mata) {
        serial_hex32(tpid);
        serial_puts(" sai pelo WIN\n");
      }
      kt_thread_fault_exit();
    }
  }
  /* Thread principal que falhou no codigo dele: so o programa termina. */
  if (prog_abort_ok(f)) {
    isr_ret_t r;
    prog_f = *f;
    __asm__ volatile ("mov %%cr2, %0" : "=r"(prog_cr2));
    r.entry = (uint64_t)(uintptr_t)isr_prog_abort;
    r.cr2 = prog_cr2;
    return r;
  }

  /* Daqui em diante e fatal: as outras CPUs param. */
fatal:
  kt_stop_others();

  /* Excecao 0..31: log, panic e halt */
  uint64_t cr2;
  __asm__ volatile ("mov %%cr2, %0" : "=r"(cr2));
  serial_puts("[exc] cpu=");
  serial_hex32((uint32_t)smp_cpu_self());
  serial_puts(" vector=0x");
  serial_hex32((uint32_t)f->int_no);
  serial_puts(" err=0x");
  serial_hex32((uint32_t)f->err_code);
  serial_puts(" rip=0x");
  serial_hex32((uint32_t)(f->eip >> 32));
  serial_hex32((uint32_t)f->eip);
  serial_puts(" rsp=0x");
  serial_hex32((uint32_t)(f->esp_dummy >> 32));
  serial_hex32((uint32_t)f->esp_dummy);
  serial_puts(" cr2=0x");
  serial_hex32((uint32_t)(cr2 >> 32));
  serial_hex32((uint32_t)cr2);
  serial_puts("\n");

  /* Falta dentro do proprio log (disco, FAT, pilha lida): a tela mostra a
   * excecao original, sem log. */
  if (crash_depth++ == 0) {
    crash_f = f;
    crash_cr2 = cr2;
    trace_freeze();
    sched_freeze();
    call_on_stack(crash_on_stack, crash_stack + sizeof(crash_stack));
  } else {
    serial_puts("[exc] falta durante o CRASH.LOG: log abandonado\n");
    f = crash_f;
  }

  /* Se estiver em modo grafico, volta a modo texto para panic ser visivel.
   * Antes, a placa volta ao layout do GOP: com a tela estendida o fbcon
   * escrevia com o pitch de uma tela e o texto nao aparecia. */
  gpu_crash_text();
  vga_force_text_mode();

  /* Limpa tela VGA */
  {
    int i;
    for (i = 0; i < 80 * 25; i++)
      VGA[i] = (uint16_t)0x1F20;
  }

  int row = 0;
  int c;

  c = 0;
  vga_puts_at(row, &c, "!!! EXCEPTION !!!  vetor ");
  print_dec((uint32_t)f->int_no, row, &c);
  vga_puts_at(row, &c, " ");
  vga_puts_at(row, &c, vec_name(f->int_no));
  row++;

  c = 0;
  vga_puts_at(row, &c, "err_code: 0x");
  print_hex((uint32_t)f->err_code, row, &c);
  vga_puts_at(row, &c, "  CR2: 0x");
  print_hex((uint32_t)(crash_cr2 >> 32), row, &c);
  print_hex((uint32_t)crash_cr2, row, &c);
  row++;

  c = 0;
  vga_puts_at(row, &c, "RIP: 0x");
  print_hex((uint32_t)(f->eip >> 32), row, &c);
  print_hex((uint32_t)f->eip, row, &c);
  vga_puts_at(row, &c, "  ");
  vga_puts_at(row, &c, crash_rip);
  row++;

  c = 0;
  vga_puts_at(row, &c, "RSP: 0x");
  print_hex((uint32_t)(f->esp_dummy >> 32), row, &c);
  print_hex((uint32_t)f->esp_dummy, row, &c);
  vga_puts_at(row, &c, "  RBP: 0x");
  print_hex((uint32_t)(f->ebp >> 32), row, &c);
  print_hex((uint32_t)f->ebp, row, &c);
  row++;

  c = 0;
  vga_puts_at(row, &c, "CS: 0x");
  print_hex((uint32_t)f->cs, row, &c);
  vga_puts_at(row, &c, "  RFLAGS: 0x");
  print_hex((uint32_t)f->eflags, row, &c);
  vga_puts_at(row, &c, "  pid ");
  print_dec(fault_pid(), row, &c);
  row++;

  if (prog_in_abort || prog_why) {
    c = 0;
    if (prog_in_abort) {
      vga_puts_at(row, &c, "Falta DENTRO do isr_prog_abort. Original: vetor ");
      print_dec((uint32_t)prog_f.int_no, row, &c);
      vga_puts_at(row, &c, " RIP 0x");
      print_hex((uint32_t)prog_f.eip, row, &c);
    } else {
      vga_puts_at(row, &c, "So o programa: recusado (");
      vga_puts_at(row, &c, prog_why);
      vga_puts_at(row, &c, ")");
    }
    row++;
  }

  c = 0;
  if (crash_path) {
    vga_puts_at(row, &c, "Log gravado em ");
    vga_puts_at(row, &c, crash_path);
  } else {
    vga_puts_at(row, &c, crash_depth > 1 ? "Log NAO gravado (falta ao gravar)"
                                         : "Log NAO gravado (sem disco FAT montado)");
  }
  row++;

  row++;
  c = 0;
  vga_puts_at(row, &c, "System halted.");

  row++;
  row = dump_stack_words(f->esp_dummy, row);

  trace_dump_vga(row);
  fbcon_sync();

  for (;;) {
    __asm__ volatile ("hlt");
  }
}

void isr_df_panic(isr_frame_t* f) {
  (void)f;
  __asm__ volatile ("cli");
  serial_puts("[exc] DOUBLE FAULT (#DF)\n");
  gpu_crash_text();
  vga_force_text_mode();
  {
    int i;
    for (i = 0; i < 80 * 25; i++)
      VGA[i] = (uint16_t)0x1F20;
  }
  int c = 0;
  int row = 0;
  vga_puts_at(row++, &c, "!!! DOUBLE FAULT (#DF) !!!");
  c = 0;
  vga_puts_at(row++, &c, "Panic stack in use. System halted.");
  fbcon_sync();
  for (;;) {
    __asm__ volatile ("hlt");
  }
}
