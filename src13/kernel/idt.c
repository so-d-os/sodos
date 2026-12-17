/* idt.c - Interrupt Descriptor Table setup, GDT com TSS e pilhas IST */
#include "idt.h"
#include "troca.h"
#include "serial.h"
#include "kthread.h"

#define IDT_SEL_CODE 0x08
#define IDT_FLAGS    0x8E  /* present, ring0, interrupt gate (long mode) */

static struct idt_entry idt[256];
static struct idt_ptr   idtp;

extern void isr0_stub(void),  isr1_stub(void),  isr2_stub(void),  isr3_stub(void);
extern void isr4_stub(void),  isr5_stub(void),  isr6_stub(void),  isr7_stub(void);
extern void isr8_stub(void),  isr9_stub(void),  isr10_stub(void), isr11_stub(void);
extern void isr12_stub(void), isr13_stub(void), isr14_stub(void), isr15_stub(void);
extern void isr16_stub(void), isr17_stub(void), isr18_stub(void), isr19_stub(void);
extern void isr20_stub(void), isr21_stub(void), isr22_stub(void), isr23_stub(void);
extern void isr24_stub(void), isr25_stub(void), isr26_stub(void), isr27_stub(void);
extern void isr28_stub(void), isr29_stub(void), isr30_stub(void), isr31_stub(void);

extern void irq0_stub(void),  irq1_stub(void),  irq2_stub(void),  irq3_stub(void);
extern void irq4_stub(void),  irq5_stub(void),  irq6_stub(void),  irq7_stub(void);
extern void irq8_stub(void),  irq9_stub(void),  irq10_stub(void), irq11_stub(void);
extern void irq12_stub(void), irq13_stub(void), irq14_stub(void), irq15_stub(void);
extern void smp_ipi_stub(void);
extern void lapic_timer_stub(void);
extern void resched_ipi_stub(void);
extern void rit_irq_stub(void);
extern void tlb_ipi_stub(void);
extern void troca_ipi_stub(void);
extern void spurious_stub(void);
extern void clock_lapic_stub(void);

static void set_gate(int n, uint64_t handler, uint16_t sel, uint8_t flags) {
  idt[n].off_lo    = (uint16_t)(handler & 0xFFFFu);
  idt[n].off_mid   = (uint16_t)((handler >> 16) & 0xFFFFu);
  idt[n].off_hi    = (uint32_t)((handler >> 32) & 0xFFFFFFFFu);
  idt[n].sel       = sel;
  idt[n].ist       = 0;
  idt[n].type_attr = flags;
  idt[n].reserved  = 0;
}

void idt_init(void) {
  uint32_t i;
  for (i = 0; i < 256; i++) {
    idt[i].off_lo    = 0;
    idt[i].sel       = 0;
    idt[i].ist       = 0;
    idt[i].type_attr = 0;
    idt[i].off_mid   = 0;
    idt[i].off_hi    = 0;
    idt[i].reserved  = 0;
  }

  set_gate(0,  (uint64_t)isr0_stub,  IDT_SEL_CODE, IDT_FLAGS);
  set_gate(1,  (uint64_t)isr1_stub,  IDT_SEL_CODE, IDT_FLAGS);
  set_gate(2,  (uint64_t)isr2_stub,  IDT_SEL_CODE, IDT_FLAGS);
  set_gate(3,  (uint64_t)isr3_stub,  IDT_SEL_CODE, IDT_FLAGS);
  set_gate(4,  (uint64_t)isr4_stub,  IDT_SEL_CODE, IDT_FLAGS);
  set_gate(5,  (uint64_t)isr5_stub,  IDT_SEL_CODE, IDT_FLAGS);
  set_gate(6,  (uint64_t)isr6_stub,  IDT_SEL_CODE, IDT_FLAGS);
  set_gate(7,  (uint64_t)isr7_stub,  IDT_SEL_CODE, IDT_FLAGS);
  set_gate(8,  (uint64_t)isr8_stub,  IDT_SEL_CODE, IDT_FLAGS);
  set_gate(9,  (uint64_t)isr9_stub,  IDT_SEL_CODE, IDT_FLAGS);
  set_gate(10, (uint64_t)isr10_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(11, (uint64_t)isr11_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(12, (uint64_t)isr12_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(13, (uint64_t)isr13_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(14, (uint64_t)isr14_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(15, (uint64_t)isr15_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(16, (uint64_t)isr16_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(17, (uint64_t)isr17_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(18, (uint64_t)isr18_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(19, (uint64_t)isr19_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(20, (uint64_t)isr20_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(21, (uint64_t)isr21_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(22, (uint64_t)isr22_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(23, (uint64_t)isr23_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(24, (uint64_t)isr24_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(25, (uint64_t)isr25_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(26, (uint64_t)isr26_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(27, (uint64_t)isr27_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(28, (uint64_t)isr28_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(29, (uint64_t)isr29_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(30, (uint64_t)isr30_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(31, (uint64_t)isr31_stub, IDT_SEL_CODE, IDT_FLAGS);

  /* IRQ 0..15 -> vetores 32..47 */
  set_gate(32, (uint64_t)irq0_stub,  IDT_SEL_CODE, IDT_FLAGS);
  set_gate(33, (uint64_t)irq1_stub,  IDT_SEL_CODE, IDT_FLAGS);
  set_gate(34, (uint64_t)irq2_stub,  IDT_SEL_CODE, IDT_FLAGS);
  set_gate(35, (uint64_t)irq3_stub,  IDT_SEL_CODE, IDT_FLAGS);
  set_gate(36, (uint64_t)irq4_stub,  IDT_SEL_CODE, IDT_FLAGS);
  set_gate(37, (uint64_t)irq5_stub,  IDT_SEL_CODE, IDT_FLAGS);
  set_gate(38, (uint64_t)irq6_stub,  IDT_SEL_CODE, IDT_FLAGS);
  set_gate(39, (uint64_t)irq7_stub,  IDT_SEL_CODE, IDT_FLAGS);
  set_gate(40, (uint64_t)irq8_stub,  IDT_SEL_CODE, IDT_FLAGS);
  set_gate(41, (uint64_t)irq9_stub,  IDT_SEL_CODE, IDT_FLAGS);
  set_gate(42, (uint64_t)irq10_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(43, (uint64_t)irq11_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(44, (uint64_t)irq12_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(45, (uint64_t)irq13_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(46, (uint64_t)irq14_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(47, (uint64_t)irq15_stub, IDT_SEL_CODE, IDT_FLAGS);

  /* IPI do SMP (acordar AP / avisar que a tarefa terminou). */
  set_gate(0xF1, (uint64_t)smp_ipi_stub, IDT_SEL_CODE, IDT_FLAGS);
  /* Escalonador SMP: timer do LAPIC, reschedule, TLB e espurio. */
  set_gate(0xF2, (uint64_t)lapic_timer_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(0xF3, (uint64_t)resched_ipi_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(0xF4, (uint64_t)tlb_ipi_stub, IDT_SEL_CODE, IDT_FLAGS);
  set_gate(0xF5, (uint64_t)rit_irq_stub, IDT_SEL_CODE, IDT_FLAGS);   /* MSI do xHCI -> RIT */
  set_gate(0xF6, (uint64_t)troca_ipi_stub, IDT_SEL_CODE, IDT_FLAGS); /* TROCA: para a CPU (troca.c) */
  set_gate(0xF7, (uint64_t)clock_lapic_stub, IDT_SEL_CODE, IDT_FLAGS); /* relogio da CPU0 (smp_clock_start) */
  set_gate(0xFF, (uint64_t)spurious_stub, IDT_SEL_CODE, IDT_FLAGS);

  idtp.limit = (uint16_t)(sizeof(idt) - 1);
  idtp.base  = (uint64_t)&idt[0];

  __asm__ volatile ("lidt %0" : : "m"(idtp));
  /* Nao dar sti aqui */
}

/* ---------- TSS por CPU e pilhas IST ----------
 * Sem TSS, uma falta com a pilha ruim (estouro, RSP torto) nao tem onde
 * empilhar o quadro: vira #DF, que tambem nao tem, e a CPU faz shutdown
 * (triple fault). O PC reinicia sem tela azul nem CRASH.LOG (14/12/2026
 * 19:08, S5_RESET_STATUS bit 23). Agora o #DF (IST1) e o #MC (IST2) trocam
 * para uma pilha propria de cada CPU e vao para a tela azul do isr.c. O NMI
 * fica na pilha corrente: o hang.c manda NMI para fotografar as CPUs, e um
 * NMI aninhado numa IST sobrescreveria o quadro do primeiro.
 *
 * A GDT nova, os TSS e as pilhas ficam num bloco do troca_alloc, fora da
 * imagem do kernel: o TROCA KERNEL nao os move. A GDT repete as 3 entradas
 * do boot (0x4000), poe o codigo e os dados de 32 bits do WINE32 em 0x18 e
 * 0x20 (o wow64.c do WINE.DLL acha os dois e reaproveita a tabela) e os TSS
 * a partir de 0x28, 16 bytes por CPU. Os APs pegam a GDT pelo sgdt do
 * smp.c (write_params) e carregam o TR no ap_main.
 *
 * A GDT e os TSS tem vaga para KT_CPU_MAX CPUs (64: 0x28 + 16*64 = 1064
 * bytes de GDT e 64*104 de TSS, no cabecalho de 12 KB). As pilhas IST, 24 KB
 * por CPU, so existem para as CPUs que a MADT anuncia: a da CPU0 vem com o
 * bloco, as dos APs do tss_prepare (smp.c, antes de acordar cada um). */
#define TSS_CPUS    ((uint32_t)KT_CPU_MAX)
#define TSS_SEL0    0x28u
#define TSS_TAB     2048u          /* TSS[] dentro do bloco, depois da GDT */
#define TSS_HDR     12288u         /* GDT + TSS[]; a pilha IST da CPU0 vem depois */
#define IST_DF_SZ   16384u
#define IST_MC_SZ   8192u
#define DESC_CODE32 0x00CF9B000000FFFFull
#define DESC_DATA32 0x00CF93000000FFFFull

struct tss64 {
  uint32_t r0;
  uint64_t rsp[3];
  uint64_t r1;
  uint64_t ist[7];
  uint64_t r2;
  uint16_t r3;
  uint16_t iomap;
} __attribute__((packed));
_Static_assert(TSS_SEL0 + 16u * TSS_CPUS <= TSS_TAB, "GDT passa do TSS_TAB");
_Static_assert(TSS_TAB + TSS_CPUS * sizeof(struct tss64) <= TSS_HDR, "TSS[] passa do TSS_HDR");

static uint64_t* tss_gdt;          /* 0 = sem TSS (o boot segue como antes) */

static void tss_stacks(uint32_t cpu, uint8_t* pilha) {
  struct tss64* t = (struct tss64*)((uint8_t*)tss_gdt + TSS_TAB) + cpu;
  t->ist[0] = (uint64_t)(uintptr_t)(pilha + IST_DF_SZ);              /* IST1: #DF */
  t->ist[1] = (uint64_t)(uintptr_t)(pilha + IST_DF_SZ + IST_MC_SZ);  /* IST2: #MC */
}

/* Pilhas IST da CPU cpu (BSP, antes de acordar o AP). 0 = pronta; -1 = sem
 * memoria: o AP nao pode subir (um #DF dele cairia sem pilha). Sem TSS
 * (tss_init falhou) nao ha IST na IDT, e o AP sobe como antes. */
int tss_prepare(int cpu) {
  struct tss64* t;
  uint8_t* pilha;
  if (!tss_gdt) return 0;
  if (cpu < 0 || (uint32_t)cpu >= TSS_CPUS) return -1;
  t = (struct tss64*)((uint8_t*)tss_gdt + TSS_TAB) + cpu;
  if (t->ist[0]) return 0;
  pilha = (uint8_t*)troca_alloc(IST_DF_SZ + IST_MC_SZ);
  if (!pilha) return -1;
  tss_stacks((uint32_t)cpu, pilha);
  return 0;
}

void tss_load(int cpu) {
  uint32_t sel;
  if (!tss_gdt || cpu < 0 || (uint32_t)cpu >= TSS_CPUS) return;
  sel = TSS_SEL0 + 16u * (uint32_t)cpu;
  /* o ltr marca o descritor como ocupado (tipo 0xB) e recusa (#GP) um ja
   * ocupado: um AP que volta ao ap_main (SIPI repetido) carrega de novo */
  tss_gdt[5u + 2u * (uint32_t)cpu] &= ~(0x2ull << 40);
  __asm__ volatile ("ltr %%ax" : : "a"(sel) : "memory");
}

void tss_init(void) {
  struct idt_ptr g;                /* mesmo formato do GDTR */
  const uint64_t* old;
  uint8_t* blk;
  struct tss64* tab;
  uint32_t i;
  __asm__ volatile ("sgdt %0" : "=m"(g));
  if (g.limit != 23u) {
    serial_puts("[idt] GDT do boot diferente da esperada (3 entradas): sem TSS\n");
    return;
  }
  blk = (uint8_t*)troca_alloc(TSS_HDR + IST_DF_SZ + IST_MC_SZ);
  if (!blk) {
    serial_puts("[idt] sem memoria para o TSS: #DF continua sem pilha propria\n");
    return;
  }
  old = (const uint64_t*)(uintptr_t)g.base;
  tab = (struct tss64*)(blk + TSS_TAB);
  ((uint64_t*)blk)[0] = old[0];
  ((uint64_t*)blk)[1] = old[1];
  ((uint64_t*)blk)[2] = old[2];
  ((uint64_t*)blk)[3] = DESC_CODE32;
  ((uint64_t*)blk)[4] = DESC_DATA32;
  for (i = 0; i < TSS_CPUS; i++) {
    struct tss64* t = &tab[i];
    uint64_t base = (uint64_t)(uintptr_t)t;
    uint64_t lim = (uint64_t)sizeof(struct tss64) - 1u;
    t->iomap = (uint16_t)sizeof(struct tss64);                           /* sem mapa de I/O */
    ((uint64_t*)blk)[5 + 2 * i] = (lim & 0xFFFFu) | ((base & 0xFFFFFFull) << 16) | (0x89ull << 40) |
                                  (((lim >> 16) & 0xFu) << 48) | (((base >> 24) & 0xFFu) << 56);
    ((uint64_t*)blk)[6 + 2 * i] = base >> 32;
  }
  g.limit = (uint16_t)(TSS_SEL0 + 16u * TSS_CPUS - 1u);
  g.base = (uint64_t)(uintptr_t)blk;
  __asm__ volatile ("lgdt %0" : : "m"(g) : "memory");
  tss_gdt = (uint64_t*)blk;
  tss_stacks(0, blk + TSS_HDR);
  tss_load(0);
  /* so agora: um #DF com IST e sem TR carregado tambem derrubaria a CPU */
  idt[8].ist = 1;
  idt[18].ist = 2;
  serial_puts("[idt] GDT com TSS em 0x");
  serial_hex32((uint32_t)(uintptr_t)blk);
  serial_puts(": #DF e #MC com pilha propria em cada CPU\n");
}
