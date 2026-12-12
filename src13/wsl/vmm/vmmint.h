/* vmmint.h - O que o nucleo AMD-V (vmm.c) e o Intel VT-x (vmx.c) dividem:
 * carga do Linux, CPUID e MSRs da VM, emulacao de MMIO, console e a subida
 * da thread da VM. */
#ifndef WSL_VMMINT_H
#define WSL_VMMINT_H
#include <stdint.h>
#include "vmm.h"

struct run_ctx {
  struct vm* vm;
  const vmm_config* cfg;
  int cpu;
};

extern int g_vmx;           /* 1 = Intel VT-x */
extern uint64_t g_host_xcr0;
extern int g_use_xsave;
extern volatile int g_wake; /* acorda a thread da VM e o console */

void* halloc(uint64_t n, uint64_t align);
uint64_t measure_tsc(void);
int load_linux(struct vm* vm, const vmm_config* c, uint64_t* entry);
void do_cpuid(struct vm* vm, uint64_t cr4, uint32_t leaf, uint32_t sub, uint32_t r[4]);
uint64_t msr_tab_read(uint32_t m);
void msr_tab_write(uint32_t m, uint64_t v);
uint64_t gva_to_gpa(struct vm* vm, uint64_t cr0, uint64_t cr3, uint64_t gva);
int fetch_guest(struct vm* vm, uint64_t cr0, uint64_t cr3, uint64_t rip, uint8_t* out);
int mmio_emulate(struct vm* vm, uint64_t gpa, const uint8_t* ib, int n, uint64_t rip);
void reg_set_sized(struct vm* vm, int r, int size, int hibyte, uint64_t v);
void console_loop(struct vm* vm, const vmm_config* cfg);
int vmm_start(struct vm* vm, const vmm_config* cfg, int (*fn)(void*));

/* vmx.c */
int vmx_check(char* why, int max);
int vmx_run(struct vm* vm, const vmm_config* cfg, uint64_t entry);

/* Layout do load_linux (vmm.c) */
#define G_GDT 0x500u
#define G_STACK 0x6F00u
#define G_BOOTP 0x7000u
#define G_PML4 0x9000u

#endif
