/* vmmint.h - O que o nucleo AMD-V (vmm.c) e o Intel VT-x (vmx.c) dividem:
 * carga do Linux, CPUID e MSRs da VM, emulacao de MMIO, console e a subida
 * das threads da VM. */
#ifndef WSL_VMMINT_H
#define WSL_VMMINT_H
#include <stdint.h>
#include "vmm.h"

/* MSRs sem efeito: a VM le o que gravou. Uma tabela por vCPU (AMD-V); o
 * VT-x usa a global (msr_tab_read/msr_tab_write). */
#define NMSR 64
struct msrtab {
  uint32_t id[NMSR];
  uint64_t val[NMSR];
  int n;
};
uint64_t msrtab_read(struct msrtab* t, uint32_t m);
void msrtab_write(struct msrtab* t, uint32_t m, uint64_t v);

/* APIC local emulado (xAPIC por MMIO em 0xFEE00000), so com -s > 1. */
struct lapic {
  uint32_t tpr, ldr, dfr, svr, esr, icr_lo, icr_hi, tdcr, tmict;
  uint32_t lvt[6];          /* 0x320 timer, 0x330 termico, 0x340 perf, 0x350 LINT0, 0x360 LINT1, 0x370 erro */
  volatile uint32_t irr[8]; /* outras vCPUs poem bits (IPI): atomico */
  uint32_t isr[8];
  uint64_t base_msr;        /* IA32_APIC_BASE */
  uint64_t tsc_deadline;    /* MSR 0x6E0; 0 = desarmado */
  uint64_t t_next, t_period; /* modos one-shot/periodico (TSC) */
};

/* Estado de uma vCPU do AMD-V */
#define VC_RUN 0
#define VC_WAIT_SIPI 1
struct vcpu {
  struct vcpu_regs regs; /* primeiro: o svm.S usa os deslocamentos */
  struct vm* vm;
  uint8_t* vmcb;
  int idx;               /* 0 = BSP; tambem o APIC id */
  int cpu;               /* CPU do SODOS */
  uint32_t host_apic;    /* APIC id dessa CPU (IPI que tira a vCPU da VM) */
  volatile int state;    /* VC_RUN ou VC_WAIT_SIPI */
  volatile int seq;      /* futex de acordar (APs; a vCPU 0 usa g_wake) */
  volatile int sleeping; /* 1 = dormindo no futex */
  volatile int in_guest; /* 1 = entre o kick=0 e a saida da VM */
  volatile int sipi;     /* 0x100 | vetor do SIPI pendente; 0 = nenhum */
  volatile int init;     /* INIT pendente */
  int halted;
  int lapic_on;          /* -s > 1 */
  struct lapic ap;
  struct msrtab msr;
  uint64_t nexits;
};

struct run_ctx {
  struct vm* vm;
  const vmm_config* cfg;
  int cpu;
  struct vcpu* v; /* AMD-V; 0 no VT-x */
};

extern int g_vmx;           /* 1 = Intel VT-x */
extern uint64_t g_host_xcr0;
extern int g_use_xsave;
extern volatile int g_wake; /* acorda a vCPU 0 e o console */

void* halloc(uint64_t n, uint64_t align);
uint64_t measure_tsc(void);
int load_linux(struct vm* vm, const vmm_config* c, uint64_t* entry);
/* apic: APIC id da vCPU; o numero de vCPUs vem de vm->nvcpu */
void do_cpuid(struct vm* vm, struct vcpu_regs* rg, int apic, uint64_t cr4, uint32_t leaf, uint32_t sub,
              uint32_t r[4]);
uint64_t msr_tab_read(uint32_t m);
void msr_tab_write(uint32_t m, uint64_t v);
uint64_t gva_to_gpa(struct vm* vm, uint64_t cr0, uint64_t cr3, uint64_t gva);
int fetch_guest(struct vm* vm, uint64_t cr0, uint64_t cr3, uint64_t rip, uint8_t* out);
/* Acesso de MMIO: fn(ctx, ...) trata o acesso (0 = dev_mmio direto). */
typedef int (*mmio_fn)(void* ctx, uint64_t gpa, int size, int write, uint64_t* val);
int mmio_emulate(struct vm* vm, struct vcpu_regs* rg, mmio_fn fn, void* ctx, uint64_t gpa, const uint8_t* ib,
                 int n, uint64_t rip);
void reg_set_sized(struct vcpu_regs* rg, int r, int size, int hibyte, uint64_t v);
void console_loop(struct vm* vm, const vmm_config* cfg);
/* Sobe n threads fn(&rc[i]), cada uma na CPU rc[i].cpu, e fica no console. */
int vmm_start(struct vm* vm, const vmm_config* cfg, int (*fn)(void*), int n, struct run_ctx* rc);

/* vmx.c */
int vmx_check(char* why, int max);
int vmx_run(struct vm* vm, const vmm_config* cfg, uint64_t entry);

/* Layout do load_linux (vmm.c) */
#define G_GDT 0x500u
#define G_STACK 0x6F00u
#define G_BOOTP 0x7000u
#define G_PML4 0x9000u
#define G_ACPI 0xF0000u /* tabelas ACPI (-s > 1): na area reservada do e820 */

#endif
