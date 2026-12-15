/* vmm.c - Nucleo AMD-V (SVM) do WSL.EXE e a parte comum aos dois nucleos
 * (carga do Linux, CPUID, MSRs, MMIO, console). O Intel VT-x esta em vmx.c.
 * Ver vmm.h.
 *
 * Fluxo: vmm_run aloca RAM da VM (acima de 4 GB, 2 MB alinhada), monta a
 * paginacao aninhada (NPT, paginas de 2 MB), carrega o bzImage pelo
 * protocolo de boot de 64 bits do Linux (boot_params, e820, linha de
 * comando, GDT e tabelas de pagina em identidade dentro da VM) e sobe uma
 * thread presa numa CPU do SODOS que faz VMRUN em laco. A thread principal
 * fica com o console: imprime a serial da VM e manda o teclado para ela. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "vmm.h"
#include "../wslbox.h"
#include "../sodos_api.h"
#include "term.h"
#include "vmmint.h"

/* deslocamentos que o svm.S e o vmx.S usam */
_Static_assert(__builtin_offsetof(struct vcpu_regs, vmcb_pa) == 128, "vcpu_regs");
_Static_assert(__builtin_offsetof(struct vcpu_regs, use_xsave) == 176, "vcpu_regs");
_Static_assert(__builtin_offsetof(struct vcpu_regs, host_idtr) == 208, "vcpu_regs");
_Static_assert(__builtin_offsetof(struct vcpu_regs, kick) == 224, "vcpu_regs");
_Static_assert(__builtin_offsetof(struct vcpu_regs, hsave_pa) == 232, "vcpu_regs");
_Static_assert(__builtin_offsetof(struct vcpu, regs) == 0, "vcpu");

/* ---------------- VMCB ---------------- */
#define C_INTERCEPT_CR 0x000
#define C_INTERCEPT_EXC 0x008
#define C_INTERCEPT1 0x00C
#define C_INTERCEPT2 0x010
#define C_IOPM 0x040
#define C_MSRPM 0x048
#define C_TSC_OFFSET 0x050
#define C_ASID 0x058
#define C_TLB_CTL 0x05C
#define C_VINTR 0x060
#define C_INT_STATE 0x068
#define C_EXITCODE 0x070
#define C_EXITINFO1 0x078
#define C_EXITINFO2 0x080
#define C_EXITINTINFO 0x088
#define C_NP_ENABLE 0x090
#define C_EVENTINJ 0x0A8
#define C_NCR3 0x0B0
#define C_CLEAN 0x0C0
#define C_NRIP 0x0C8
#define C_INSN_LEN 0x0D0
#define C_INSN 0x0D1

#define S_ES 0x400
#define S_CS 0x410
#define S_SS 0x420
#define S_DS 0x430
#define S_FS 0x440
#define S_GS 0x450
#define S_GDTR 0x460
#define S_LDTR 0x470
#define S_IDTR 0x480
#define S_TR 0x490
#define S_CPL 0x4CB
#define S_EFER 0x4D0
#define S_CR4 0x548
#define S_CR3 0x550
#define S_CR0 0x558
#define S_DR7 0x560
#define S_DR6 0x568
#define S_RFLAGS 0x570
#define S_RIP 0x578
#define S_RSP 0x5D8
#define S_RAX 0x5F8
#define S_CR2 0x640
#define S_GPAT 0x668

/* INTERCEPT1 */
#define I1_INTR (1u << 0)
#define I1_NMI (1u << 1)
#define I1_VINTR (1u << 4)
#define I1_CPUID (1u << 18)
#define I1_HLT (1u << 24)
#define I1_INVLPGA (1u << 26)
#define I1_IOIO (1u << 27)
#define I1_MSR (1u << 28)
#define I1_SHUTDOWN (1u << 31)
/* INTERCEPT2 */
#define I2_VMRUN (1u << 0)
#define I2_VMMCALL (1u << 1)
#define I2_VMLOAD (1u << 2)
#define I2_VMSAVE (1u << 3)
#define I2_STGI (1u << 4)
#define I2_CLGI (1u << 5)
#define I2_SKINIT (1u << 6)
#define I2_MONITOR (1u << 10)
#define I2_MWAIT (1u << 11)
#define I2_XSETBV (1u << 13)

#define EX_INTR 0x60
#define EX_NMI 0x61
#define EX_VINTR 0x64
#define EX_CPUID 0x72
#define EX_HLT 0x78
#define EX_INVLPGA 0x7A
#define EX_IOIO 0x7B
#define EX_MSR 0x7C
#define EX_SHUTDOWN 0x7F
#define EX_VMRUN 0x80
#define EX_VMMCALL 0x81
#define EX_VMLOAD 0x82
#define EX_VMSAVE 0x83
#define EX_STGI 0x84
#define EX_CLGI 0x85
#define EX_SKINIT 0x86
#define EX_MONITOR 0x8A
#define EX_MWAIT 0x8B
#define EX_XSETBV 0x8D
#define EX_NPF 0x400

#define MSR_EFER 0xC0000080u
#define MSR_VM_CR 0xC0010114u
#define MSR_HSAVE 0xC0010117u
#define EFER_SVME (1ull << 12)

/* v: struct vcpu (vmmint.h), um VMCB por vCPU */
#define V64(v, o) (*(volatile uint64_t*)((v)->vmcb + (o)))
#define V32(v, o) (*(volatile uint32_t*)((v)->vmcb + (o)))
#define V16(v, o) (*(volatile uint16_t*)((v)->vmcb + (o)))
#define V8(v, o) (*(volatile uint8_t*)((v)->vmcb + (o)))

/* ---------------- CPU ---------------- */
static inline void cpuid_(uint32_t leaf, uint32_t sub, uint32_t r[4]) {
  __asm__ volatile("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf), "c"(sub));
}
static inline uint64_t rdmsr_(uint32_t m) {
  uint32_t lo, hi;
  __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(m));
  return ((uint64_t)hi << 32) | lo;
}
static inline void wrmsr_(uint32_t m, uint64_t v) {
  __asm__ volatile("wrmsr" : : "c"(m), "a"((uint32_t)v), "d"((uint32_t)(v >> 32)));
}
static inline uint64_t read_cr4(void) {
  uint64_t v;
  __asm__ volatile("mov %%cr4, %0" : "=r"(v));
  return v;
}
static inline uint64_t xgetbv0(void) {
  uint32_t lo, hi;
  __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
  return ((uint64_t)hi << 32) | lo;
}

/* ---------------- log ---------------- */
void vm_log(struct vm* vm, const char* fmt, ...) {
  char b[1024];
  va_list ap;
  int n;
  (void)vm;
  va_start(ap, fmt);
  n = vsnprintf(b, sizeof b, fmt, ap);
  va_end(ap);
  if (n < 0) return;
  if (n > (int)sizeof b - 1) n = sizeof b - 1;
  k_dbg(b, n);
  printf("%s", b);
}

/* ---------------- memoria ---------------- */
void* halloc(uint64_t n, uint64_t align) {
  void* p = k_hmalloc(n, align < 4096 ? 4096 : align);
  if (p) memset(p, 0, (size_t)n);
  return p;
}

/* RAM da VM em pedacos de 1 GB; se o heap alto nao tiver blocos assim
 * (fragmentado), tenta pedacos menores, ate 64 MB. 0 ok. */
static int vm_alloc_ram(struct vm* vm) {
  uint32_t sh, i;
  for (sh = 30; sh >= 26; sh--) {
    uint64_t ch = 1ull << sh;
    uint32_t n = (uint32_t)((vm->ram_size + ch - 1) >> sh);
    if (n > VM_MAX_CHUNKS) break;
    for (i = 0; i < n; i++) {
      uint64_t sz = vm->ram_size - ((uint64_t)i << sh);
      if (sz > ch) sz = ch;
      if (!(vm->chunk[i] = (uint8_t*)halloc(sz, 0x200000))) break;
    }
    if (i == n) {
      vm->ch_shift = sh;
      vm->nch = n;
      vm->ram = vm->chunk[0];
      if (n > 1) printf("WSL: RAM da VM em %u pedacos de %u MB\n", n, (unsigned)(ch >> 20));
      return 0;
    }
    while (i) k_hfree(vm->chunk[--i]);
  }
  return -1;
}

/* copia para a RAM da VM, atravessando pedacos */
static void vm_copy_in(struct vm* vm, uint64_t gpa, const void* src, uint64_t len) {
  const uint8_t* s = (const uint8_t*)src;
  while (len) {
    uint64_t got;
    uint8_t* p = gpa_span(vm, gpa, len, &got);
    if (!p || !got) return;
    memcpy(p, s, (size_t)got);
    s += got;
    gpa += got;
    len -= got;
  }
}

/* ---------------- checagem ---------------- */
static uint32_t g_svm_feat; /* CPUID 8000000A EDX */
static int g_nrips;         /* NRIP save */
int g_vmx;                  /* 1 = Intel VT-x (vmx.c), 0 = AMD-V */

int vmm_check(char* why, int max) {
  uint32_t r[4];
  cpuid_(1, 0, r);
  if (r[2] & (1u << 5)) { /* VMX: Intel VT-x */
    g_vmx = 1;
    return vmx_check(why, max);
  }
  g_vmx = 0;
  cpuid_(0x80000000u, 0, r);
  if (r[0] < 0x8000000Au) {
    snprintf(why, (size_t)max, "a CPU nao tem AMD-V (SVM) nem Intel VT-x (VMX)");
    return -1;
  }
  cpuid_(0x80000001u, 0, r);
  if (!(r[2] & (1u << 2))) {
    snprintf(why, (size_t)max, "a CPU nao tem AMD-V (SVM) nem Intel VT-x (VMX)");
    return -1;
  }
  if (rdmsr_(MSR_VM_CR) & (1u << 4)) {
    snprintf(why, (size_t)max, "AMD-V desligado no BIOS (SVM Mode / SVMDIS)");
    return -1;
  }
  cpuid_(0x8000000Au, 0, r);
  g_svm_feat = r[3];
  if (!(r[3] & 1u)) {
    snprintf(why, (size_t)max, "a CPU nao tem paginacao aninhada (NPT)");
    return -1;
  }
  /* Sem NRIP save (o QEMU TCG): as instrucoes que saem por ele tem tamanho
   * fixo (next_rip) e o IOIO traz o proximo RIP no EXITINFO2. */
  g_nrips = (r[3] & (1u << 3)) != 0;
  return 0;
}

/* SVM ligado e area de salvamento do host na CPU corrente. */
static uint8_t* g_hsave[256];
static int svm_enable_here(void) {
  int c = k_thread_cpu();
  if (c < 0 || c >= 256) return -1;
  if (!g_hsave[c]) {
    g_hsave[c] = (uint8_t*)halloc(4096, 4096);
    if (!g_hsave[c]) return -1;
  }
  wrmsr_(MSR_EFER, rdmsr_(MSR_EFER) | EFER_SVME);
  wrmsr_(MSR_HSAVE, (uint64_t)(uintptr_t)g_hsave[c]);
  return c;
}

/* ---------------- carga do Linux ---------------- */
#define G_GDT 0x500u
#define G_STACK 0x6F00u
#define G_BOOTP 0x7000u
#define G_PML4 0x9000u
#define G_CMDLINE 0x20000u

static void e820_add(uint8_t* bp, uint64_t addr, uint64_t size, uint32_t type) {
  uint8_t n = bp[0x1E8];
  uint8_t* e = bp + 0x2D0 + n * 20;
  memcpy(e, &addr, 8);
  memcpy(e + 8, &size, 8);
  memcpy(e + 16, &type, 4);
  bp[0x1E8] = (uint8_t)(n + 1);
}

/* ---------------- ACPI (so com -s > 1) ----------------
 * O kernel do WSL nao tem a tabela MP (CONFIG_X86_MPPARSE desligado): as
 * vCPUs vao para o Linux pela MADT. Sem IOAPIC na MADT o Linux fica no modo
 * "virtual wire": SMP com o 8259 entrando pela vCPU 0, como sem ACPI. A FADT
 * nao e "hardware reduced" (esse modo tira o 8259 e o PIT do Linux): tem o
 * PM1a em 0x600/0x604 (dev.c; SLP_EN em 0x604 desliga a VM, com o _S5 do
 * DSDT) e o SCI na IRQ 6, que ninguem usa. O IRQ dos dispositivos continua
 * pelo 8259: sem IOAPIC na MADT (e noapic na linha do kernel) e sem _PRT no
 * DSDT, o Linux usa o INTERRUPT_LINE do PCI. acpi=noirq ou pci=noacpi
 * desligariam o APIC: o kernel do WSL nao tem a tabela MP. */
static void acpi_sum(uint8_t* t, uint32_t len, uint32_t at) {
  uint8_t s = 0;
  uint32_t i;
  t[at] = 0;
  for (i = 0; i < len; i++) s = (uint8_t)(s + t[i]);
  t[at] = (uint8_t)(0 - s);
}

/* cabecalho de 36 bytes; o checksum vai depois, com a tabela pronta */
static void acpi_hdr(uint8_t* t, const char* sig, uint32_t len, uint8_t rev) {
  memcpy(t, sig, 4);
  memcpy(t + 4, &len, 4);
  t[8] = rev;
  memcpy(t + 10, "SODOS ", 6);
  memcpy(t + 16, "SODOSWSL", 8);
  t[24] = 1;
  memcpy(t + 28, "SODO", 4);
  t[32] = 1;
}

static void acpi_build(struct vm* vm, uint8_t* bp) {
  uint8_t* base = vm->ram + G_ACPI;
  const uint32_t rsdp = G_ACPI, xsdt = G_ACPI + 0x40, rsdt = G_ACPI + 0x80, facs = G_ACPI + 0xC0,
                 fadt = G_ACPI + 0x100, dsdt = G_ACPI + 0x240, madt = G_ACPI + 0x300;
  /* DSDT: Scope (\_SB) { Device (PCI0) { _HID PNP0A03, _UID 0 } } e o _S5.
   * Sem o PCI0 o Linux com ACPI nao varre o barramento PCI (pci_acpi_init).
   * Sem _CRS: pci=nocrs na linha do kernel (main.c). */
  static const uint8_t s5[] = {
      0x10, 0x1D, '\\', '_', 'S', 'B', '_',                         /* Scope (\_SB) */
      0x5B, 0x82, 0x15, 'P', 'C', 'I', '0',                           /* Device (PCI0) */
      0x08, '_', 'H', 'I', 'D', 0x0C, 0x41, 0xD0, 0x0A, 0x03,         /* EisaId PNP0A03 */
      0x08, '_', 'U', 'I', 'D', 0x00,                                 /* _UID 0 */
      0x08, '_', 'S', '5', '_', 0x12, 0x08, 0x04, 0x0A, 0x05, 0x0A, 0x05, 0x00, 0x00};
  uint8_t* t;
  uint32_t len, i, u32;
  uint64_t u64;
  int n = vm->nvcpu;
  memset(base, 0, 0x1000);
  /* MADT: APIC local em 0xFEE00000, PCAT_COMPAT (ha 8259), um APIC por vCPU */
  t = vm->ram + madt;
  len = 44 + 8u * (uint32_t)n;
  acpi_hdr(t, "APIC", len, 3);
  u32 = 0xFEE00000u; /* LAPIC_BASE */
  memcpy(t + 36, &u32, 4);
  u32 = 1;
  memcpy(t + 40, &u32, 4);
  for (i = 0; i < (uint32_t)n; i++) {
    uint8_t* e = t + 44 + 8 * i;
    e[0] = 0;          /* APIC local */
    e[1] = 8;
    e[2] = (uint8_t)i; /* ACPI processor UID */
    e[3] = (uint8_t)i; /* APIC id */
    e[4] = 1;          /* ligada */
  }
  acpi_sum(t, len, 9);
  t = vm->ram + dsdt;
  len = 36 + (uint32_t)sizeof s5;
  acpi_hdr(t, "DSDT", len, 2);
  memcpy(t + 36, s5, sizeof s5);
  acpi_sum(t, len, 9);
  /* FACS */
  t = vm->ram + facs;
  memcpy(t, "FACS", 4);
  u32 = 64;
  memcpy(t + 4, &u32, 4);
  t[32] = 2; /* versao */
  /* FADT (revisao 6, 276 bytes) */
  t = vm->ram + fadt;
  len = 276;
  acpi_hdr(t, "FACP", len, 6);
  memcpy(t + 36, &facs, 4);
  memcpy(t + 40, &dsdt, 4);
  t[46] = 6;                       /* SCI_INT */
  u32 = 0x600;
  memcpy(t + 56, &u32, 4);         /* PM1a_EVT_BLK */
  u32 = 0x604;
  memcpy(t + 64, &u32, 4);         /* PM1a_CNT_BLK */
  t[88] = 4;                       /* PM1_EVT_LEN */
  t[89] = 2;                       /* PM1_CNT_LEN */
  t[108] = 0x32;                   /* CENTURY no CMOS */
  t[109] = 0x01;                   /* IAPC_BOOT_ARCH: LEGACY_DEVICES */
  u32 = (1u << 0) | (1u << 4) | (1u << 5); /* WBINVD, sem botao de ligar nem de dormir */
  memcpy(t + 112, &u32, 4);
  t[131] = 0;                      /* versao menor */
  u64 = facs;
  memcpy(t + 132, &u64, 8);        /* X_FIRMWARE_CTRL */
  u64 = dsdt;
  memcpy(t + 140, &u64, 8);        /* X_DSDT */
  acpi_sum(t, len, 9);
  /* XSDT e RSDT: FADT e MADT */
  t = vm->ram + xsdt;
  len = 36 + 16;
  acpi_hdr(t, "XSDT", len, 1);
  u64 = fadt;
  memcpy(t + 36, &u64, 8);
  u64 = madt;
  memcpy(t + 44, &u64, 8);
  acpi_sum(t, len, 9);
  t = vm->ram + rsdt;
  len = 36 + 8;
  acpi_hdr(t, "RSDT", len, 1);
  memcpy(t + 36, &fadt, 4);
  memcpy(t + 40, &madt, 4);
  acpi_sum(t, len, 9);
  /* RSDP 2.0 em 0xF0000 (o Linux varre 0xE0000-0xFFFFF) e no boot_params */
  t = vm->ram + rsdp;
  memcpy(t, "RSD PTR ", 8);
  memcpy(t + 9, "SODOS ", 6);
  t[15] = 2;
  memcpy(t + 16, &rsdt, 4);
  u32 = 36;
  memcpy(t + 20, &u32, 4);
  u64 = xsdt;
  memcpy(t + 24, &u64, 8);
  acpi_sum(t, 20, 8);
  acpi_sum(t, 36, 32);
  u64 = rsdp;
  memcpy(bp + 0x070, &u64, 8); /* acpi_rsdp_addr */
}

int load_linux(struct vm* vm, const vmm_config* c, uint64_t* entry) {
  const uint8_t* k = c->kernel;
  uint32_t len = c->kernel_len, setup, pm_off, init_size, cl_max, hdr_end, i;
  uint16_t ver;
  uint64_t load = 0x1000000, pref;
  uint8_t* bp;
  uint64_t* pml4;
  if (len < 0x1000 || rd32(k + 0x202) != 0x53726448u) {
    vm_log(vm, "WSL: o kernel nao e um bzImage\n");
    return -1;
  }
  ver = rd16(k + 0x206);
  if (ver < 0x20C || !(k[0x236] & 1)) {
    vm_log(vm, "WSL: bzImage sem entrada de 64 bits (protocolo %x)\n", ver);
    return -1;
  }
  setup = k[0x1F1] ? k[0x1F1] : 4;
  pm_off = (setup + 1) * 512;
  pref = rd64(k + 0x258);
  init_size = rd32(k + 0x260);
  if (pref >= 0x100000 && pref + init_size < vm->ram_size) load = pref;
  if (pm_off >= len || load + init_size >= vm->ram_size || load + (len - pm_off) >= vm->ram_size) {
    vm_log(vm, "WSL: RAM da VM pequena para o kernel\n");
    return -1;
  }
  vm_copy_in(vm, load, k + pm_off, len - pm_off);

  bp = vm->ram + G_BOOTP;
  memset(bp, 0, 4096);
  hdr_end = 0x202 + k[0x201];
  if (hdr_end > 0x290) hdr_end = 0x290;
  memcpy(bp + 0x1F1, k + 0x1F1, hdr_end - 0x1F1);
  bp[0x210] = 0xFF;                /* type_of_loader: indefinido */
  bp[0x211] |= 0x01 | 0x80;         /* LOADED_HIGH | CAN_USE_HEAP */
  *(uint16_t*)(bp + 0x224) = 0xFE00;
  *(uint32_t*)(bp + 0x214) = (uint32_t)load;
  *(uint32_t*)(bp + 0x228) = G_CMDLINE;
  *(uint32_t*)(bp + 0x218) = 0; /* sem initrd */
  *(uint32_t*)(bp + 0x21C) = 0;
  if (c->initrd && c->initrd_len) {
    /* no topo da RAM, abaixo do initrd_addr_max do kernel e acima dele */
    uint64_t top = vm->ram_size, max = rd32(k + 0x22C);
    uint64_t at;
    if (!max || ver < 0x203) max = 0x37FFFFFF;
    if (top > max + 1) top = max + 1;
    if (top > 0xFFFFF000ull) top = 0xFFFFF000ull;
    at = (top - c->initrd_len) & ~0xFFFull;
    if (c->initrd_len >= top || at < load + init_size) {
      vm_log(vm, "WSL: RAM da VM pequena para o initrd\n");
      return -1;
    }
    vm_copy_in(vm, at, c->initrd, c->initrd_len);
    *(uint32_t*)(bp + 0x218) = (uint32_t)at;
    *(uint32_t*)(bp + 0x21C) = c->initrd_len;
    vm_log(vm, "WSL: initrd %u KB em %llx\n", c->initrd_len >> 10, (unsigned long long)at);
  }
  cl_max = rd32(k + 0x238);
  if (!cl_max || cl_max > 4095) cl_max = 4095;
  {
    size_t n = strlen(c->cmdline);
    if (n > cl_max) n = cl_max;
    memcpy(vm->ram + G_CMDLINE, c->cmdline, n);
    vm->ram[G_CMDLINE + n] = 0;
  }
  e820_add(bp, 0, 0x9FC00, 1);
  e820_add(bp, 0x9FC00, 0x400, 2);
  e820_add(bp, 0xF0000, 0x10000, 2);
  e820_add(bp, 0x100000, vm_low_size(vm) - 0x100000, 1);
  if (vm_hi_size(vm)) e820_add(bp, VM_HI_BASE, vm_hi_size(vm), 1);
  if (vm->nvcpu > 1) acpi_build(vm, bp);

  /* GDT: 0x10 codigo 64, 0x18 dados */
  {
    uint64_t gdt[4] = {0, 0, 0x00AF9A000000FFFFull, 0x00CF92000000FFFFull};
    memcpy(vm->ram + G_GDT, gdt, sizeof gdt);
  }
  /* paginas: 4 GB em identidade, 2 MB */
  pml4 = (uint64_t*)(vm->ram + G_PML4);
  memset(pml4, 0, 6 * 4096);
  pml4[0] = (G_PML4 + 0x1000) | 3;
  for (i = 0; i < 4; i++) {
    uint64_t* pdpt = (uint64_t*)(vm->ram + G_PML4 + 0x1000);
    uint64_t* pd = (uint64_t*)(vm->ram + G_PML4 + 0x2000 + i * 0x1000);
    uint32_t j;
    pdpt[i] = (G_PML4 + 0x2000 + i * 0x1000) | 3;
    for (j = 0; j < 512; j++) pd[j] = ((uint64_t)(i * 512 + j) << 21) | 0x83;
  }
  *entry = load + 0x200;
  vm_log(vm, "WSL: kernel %u KB carregado em %llx, protocolo %x\n", len >> 10,
         (unsigned long long)load, ver);
  return 0;
}

/* ---------------- NPT ---------------- */
static uint64_t build_npt(struct vm* vm) {
  /* ate 512 GB fisicos da VM; so a RAM e mapeada (o resto vira NPF = MMIO).
   * A RAM acima de 3 GB vai para gpa 4 GB+ (vm_hi_size). */
  uint64_t* pml4 = (uint64_t*)halloc(4096, 4096);
  uint64_t* pdpt = (uint64_t*)halloc(4096, 4096);
  uint64_t off;
  if (!pml4 || !pdpt) return 0;
  pml4[0] = (uint64_t)(uintptr_t)pdpt | 7;
  for (off = 0; off < vm->ram_size; off += 0x200000) {
    uint64_t gpa = off < VM_LOW_TOP ? off : off + (VM_HI_BASE - VM_LOW_TOP);
    uint32_t i = (uint32_t)(gpa >> 30), j = (uint32_t)((gpa >> 21) & 511);
    uint64_t* pd;
    if (!(pdpt[i] & 1)) {
      pd = (uint64_t*)halloc(4096, 4096);
      if (!pd) return 0;
      pdpt[i] = (uint64_t)(uintptr_t)pd | 7;
    }
    pd = (uint64_t*)(uintptr_t)(pdpt[i] & ~0xFFFull);
    pd[j] = ((uint64_t)(uintptr_t)vm->chunk[off >> vm->ch_shift] + (off & ((1ull << vm->ch_shift) - 1))) | 0x87;
  }
  return (uint64_t)(uintptr_t)pml4;
}

static void msrpm_pass(uint8_t* pm, uint32_t msr) {
  uint32_t base;
  if (msr < 0x2000) base = 0;
  else if (msr >= 0xC0000000u && msr < 0xC0002000u) base = 0x800, msr -= 0xC0000000u;
  else if (msr >= 0xC0010000u && msr < 0xC0012000u) base = 0x1000, msr -= 0xC0010000u;
  else return;
  pm[base + msr / 4] &= (uint8_t)~(3u << ((msr % 4) * 2));
}

static void seg(struct vcpu* v, uint32_t off, uint16_t sel, uint16_t attr, uint32_t limit, uint64_t base) {
  V16(v, off) = sel;
  V16(v, off + 2) = attr;
  V32(v, off + 4) = limit;
  V64(v, off + 8) = base;
}

/* ---------------- CPUID ---------------- */
uint64_t g_host_xcr0;
int g_use_xsave;

static uint32_t xsave_size_for(uint64_t xcr0) {
  uint32_t r[4], sz = 576, i;
  for (i = 2; i < 64; i++) {
    if (!(xcr0 & (1ull << i))) continue;
    cpuid_(0xD, i, r);
    if (r[0] && r[1] + r[0] > sz) sz = r[1] + r[0];
  }
  return sz;
}

/* Tamanho no formato compactado (XSAVEC): os componentes ligados em
 * sequencia, cada um alinhado a 64 se o CPUID.(0xD,i).ECX[1] pede. */
static uint32_t xsave_compacted_for(uint64_t xcr0) {
  uint32_t r[4], sz = 576, i;
  for (i = 2; i < 64; i++) {
    if (!(xcr0 & (1ull << i))) continue;
    cpuid_(0xD, i, r);
    if (r[2] & 2) sz = (sz + 63) & ~63u;
    sz += r[0];
  }
  return sz;
}

/* cr4: o CR4 que a VM ve (OSXSAVE/OSPKE); apic: o APIC id da vCPU. Com uma
 * vCPU (o padrao) o CPUID e o de sempre: 1 processador, sem APIC. Com varias,
 * cada vCPU e um nucleo (CmpLegacy, sem SMT) com APIC id = indice, e o APIC
 * local tem o timer TSC-deadline (emulado: vale em qualquer CPU). */
void do_cpuid(struct vm* vm, struct vcpu_regs* rg, int apic, uint64_t cr4, uint32_t leaf, uint32_t sub,
              uint32_t r[4]) {
  uint32_t m[4];
  uint32_t maxstd, maxext;
  int nv = vm->nvcpu > 1 ? vm->nvcpu : 1;
  cpuid_(0, 0, m);
  maxstd = m[0] < 0xD ? m[0] : 0xD;
  cpuid_(0x80000000u, 0, m);
  maxext = m[0] < 0x80000008u ? m[0] : 0x80000008u;
  r[0] = r[1] = r[2] = r[3] = 0;
  if (leaf >= 0x40000000u && leaf < 0x80000000u) return; /* sem assinatura de hipervisor */
  if (leaf < 0x40000000u && leaf > maxstd) return;
  if (leaf >= 0x80000000u && leaf > maxext) return;
  cpuid_(leaf, sub, r);
  switch (leaf) {
  case 0:
    r[0] = maxstd;
    break;
  case 1:
    r[1] &= 0x0000FFFFu; /* APIC id 0, 1 processador logico */
    r[2] &= ~((1u << 3) | (1u << 5) | (1u << 6) | (1u << 7) | (1u << 8) | (1u << 15) |
              (1u << 18) | (1u << 21) | (1u << 24) | (1u << 27));
    if (!g_use_xsave) r[2] &= ~((1u << 26) | (1u << 28) | (1u << 12) | (1u << 29));
    if (g_use_xsave && (cr4 & (1u << 18))) r[2] |= 1u << 27; /* OSXSAVE da VM */
    r[2] |= 1u << 31;                                         /* hipervisor */
    r[3] &= ~((1u << 7) | (1u << 9) | (1u << 12) | (1u << 14) | (1u << 18) | (1u << 21) |
              (1u << 22) | (1u << 27) | (1u << 28) | (1u << 29) | (1u << 31));
    if (nv > 1) {
      r[1] |= ((uint32_t)apic << 24) | ((uint32_t)nv << 16);
      r[2] |= 1u << 24;              /* TSC-deadline */
      r[3] |= (1u << 9) | (1u << 28); /* APIC, HTT (contagem no EBX[23:16]) */
    }
    break;
  case 2: case 3:
    break;
  case 7:
    if (sub == 0) {
      r[1] &= ~((1u << 2) | (1u << 4) | (1u << 11) | (1u << 14));
      r[2] &= ~((1u << 4) | (1u << 5) | (1u << 7) | (1u << 16));
      /* So o que o XCR0 do host tem (o SODOS liga x87|SSE|AVX): PKU sem o
       * PKRU no XSAVE deixava o Linux preso no frame de sinal (WARN em
       * get_xsave_addr_user e copy_fpstate_to_sigframe repetindo: soft lockup
       * do init no i7-13620H; o QEMU aninhado nao mostra PKU). */
      if (!(g_host_xcr0 & (1ull << 9))) r[2] &= ~(1u << 3); /* PKU */
      if ((g_host_xcr0 & 0xE0) != 0xE0) {                    /* AVX-512 */
        r[1] &= ~((1u << 16) | (1u << 17) | (1u << 21) | (1u << 26) | (1u << 27) | (1u << 28) |
                  (1u << 30) | (1u << 31));
        r[2] &= ~((1u << 1) | (1u << 6) | (1u << 11) | (1u << 12) | (1u << 14));
        r[3] &= ~((1u << 2) | (1u << 3) | (1u << 8) | (1u << 23));
      }
      if ((g_host_xcr0 & 0x60000) != 0x60000) r[3] &= ~((1u << 22) | (1u << 24) | (1u << 25)); /* AMX */
      if ((r[2] & (1u << 3)) && (cr4 & (1u << 22))) r[2] |= 1u << 4; /* OSPKE */
      /* EDX 15: hibrido (Intel 12a geracao+): a VM tem 1 nucleo e nao tem a folha 1A */
      r[3] &= ~((1u << 15) | (1u << 20) | (1u << 26) | (1u << 27) | (1u << 28) | (1u << 29) | (1u << 31));
      if (!g_use_xsave) r[1] &= ~((1u << 5) | (1u << 16) | (1u << 17) | (1u << 28) | (1u << 30) | (1u << 31));
      /* RDPID: le o TSC_AUX, que e o do host (a VM nao o carrega) */
      if (nv > 1) r[2] &= ~(1u << 22);
    } else if (sub != 1) {
      r[0] = r[1] = r[2] = r[3] = 0;
    }
    break;
  case 0xD:
    if (!g_use_xsave) {
      r[0] = r[1] = r[2] = r[3] = 0;
    } else if (sub == 0) {
      r[0] &= (uint32_t)g_host_xcr0;
      r[3] &= (uint32_t)(g_host_xcr0 >> 32);
      r[1] = xsave_size_for(rg->guest_xcr0);
      r[2] = xsave_size_for(g_host_xcr0);
    } else if (sub == 1) {
      /* sem XSAVES (nem IA32_XSS); com XSAVEC o Linux usa o formato compactado
       * e confere o tamanho dele no EBX: 0 ali desligava o XSAVE (e o AVX) da VM */
      r[0] &= ~(1u << 3);
      r[1] = (r[0] & 2) ? xsave_compacted_for(rg->guest_xcr0) : 0;
      r[2] = r[3] = 0;
    } else if (sub >= 64 || !(g_host_xcr0 & (1ull << sub))) {
      r[0] = r[1] = r[2] = r[3] = 0;
    }
    break;
  case 0x80000000u:
    r[0] = maxext;
    break;
  case 0x80000001u:
    r[2] &= ~((1u << 1) | (1u << 2) | (1u << 3) | (1u << 9) | (1u << 10) | (1u << 12) |
              (1u << 13) | (1u << 15) | (1u << 22) | (1u << 23) | (1u << 24) | (1u << 26) |
              (1u << 27) | (1u << 28) | (1u << 29));
    r[3] &= ~((1u << 7) | (1u << 9) | (1u << 12) | (1u << 14));
    if (nv > 1) {
      r[2] |= 1u << 1;   /* CmpLegacy: a contagem do CPUID 1 e de nucleos */
      r[3] &= ~(1u << 27); /* RDTSCP: o TSC_AUX seria o do host */
    }
    break;
  case 0x80000002u: case 0x80000003u: case 0x80000004u:
  case 0x80000005u: case 0x80000006u:
    break;
  case 0x80000007u:
    r[0] = r[1] = r[2] = 0;
    r[3] &= 1u << 8; /* TSC invariante */
    break;
  case 0x80000008u:
    r[1] = 0;
    r[2] = 0; /* 1 nucleo */
    r[3] = 0;
    if (nv > 1) {
      uint32_t bits = 0;
      while ((1u << bits) < (uint32_t)nv) bits++;
      r[2] = (uint32_t)(nv - 1) | (bits << 12); /* NC, ApicIdCoreIdSize */
    }
    break;
  default:
    r[0] = r[1] = r[2] = r[3] = 0;
  }
}

/* ---------------- MSR ---------------- */
static struct msrtab g_msrtab; /* VT-x (uma vCPU) */

/* MSRs sem efeito: a VM le o que gravou (0 se nunca gravou). TSC e o real. */
uint64_t msrtab_read(struct msrtab* t, uint32_t m) {
  int i;
  if (m == 0x10) return rdtsc_();
  for (i = 0; i < t->n; i++)
    if (t->id[i] == m) return t->val[i];
  return 0;
}

void msrtab_write(struct msrtab* t, uint32_t m, uint64_t v) {
  int i;
  if (m == 0x10) return;
  for (i = 0; i < t->n; i++)
    if (t->id[i] == m) {
      t->val[i] = v;
      return;
    }
  if (t->n < NMSR) {
    t->id[t->n] = m;
    t->val[t->n++] = v;
  }
}

uint64_t msr_tab_read(uint32_t m) { return msrtab_read(&g_msrtab, m); }
void msr_tab_write(uint32_t m, uint64_t v) { msrtab_write(&g_msrtab, m, v); }

static void lapic_timer_mode(struct vcpu* v, uint32_t lvt);

static uint64_t msr_read(struct vcpu* v, uint32_t m) {
  switch (m) {
  case MSR_EFER: return V64(v, S_EFER) & ~EFER_SVME;
  case 0x277: return V64(v, S_GPAT);
  case 0x1B:
    if (v->lapic_on) return v->ap.base_msr;
    break;
  case 0x6E0:
    if (v->lapic_on) return v->ap.tsc_deadline;
    break;
  }
  return msrtab_read(&v->msr, m);
}

static void msr_write(struct vcpu* v, uint32_t m, uint64_t val) {
  switch (m) {
  case MSR_EFER: {
    uint64_t old = V64(v, S_EFER);
    V64(v, S_EFER) = (val & ~(1ull << 10)) | (old & (1ull << 10)) | EFER_SVME;
    return;
  }
  case 0x277: V64(v, S_GPAT) = val; return;
  case 0x1B:
    if (v->lapic_on) {
      /* so o bit de ligar (11); a base fica em 0xFEE00000, x2APIC nao existe */
      v->ap.base_msr = (v->ap.base_msr & ~0x800ull) | (val & 0x800);
      return;
    }
    break;
  case 0x6E0:
    if (v->lapic_on) {
      /* TSC-deadline: so vale com o LVT do timer nesse modo */
      if (((v->ap.lvt[0] >> 17) & 3) == 2) v->ap.tsc_deadline = val;
      return;
    }
    break;
  }
  msrtab_write(&v->msr, m, val);
}

/* ---------------- memoria da VM vista pela VM ---------------- */
/* gva -> gpa pela paginacao da VM. ~0 se nao mapeado. */
uint64_t gva_to_gpa(struct vm* vm, uint64_t cr0, uint64_t cr3, uint64_t gva) {
  uint64_t e = 0;
  int lv;
  if (!(cr0 & (1ull << 31))) return gva;
  e = cr3 & 0x000FFFFFFFFFF000ull;
  for (lv = 3; lv >= 0; lv--) {
    uint64_t idx = (gva >> (12 + 9 * lv)) & 511;
    uint8_t* p = gpa_ptr(vm, e + idx * 8, 8);
    uint64_t pte;
    if (!p) return ~0ull;
    memcpy(&pte, p, 8);
    if (!(pte & 1)) return ~0ull;
    if (lv > 0 && lv < 3 && (pte & 0x80)) {
      uint64_t mask = (1ull << (12 + 9 * lv)) - 1;
      return (pte & 0x000FFFFFFFFFF000ull & ~mask) | (gva & mask);
    }
    e = pte & 0x000FFFFFFFFFF000ull;
  }
  return e | (gva & 0xFFF);
}

static int fetch_insn(struct vcpu* v, uint8_t* out) {
  int n = V8(v, C_INSN_LEN) & 0xF, i;
  uint64_t rip;
  if (n > 0) {
    for (i = 0; i < n; i++) out[i] = V8(v, C_INSN + i);
    for (; i < 15; i++) out[i] = 0;
    return n;
  }
  rip = V64(v, S_RIP) + V64(v, S_CS + 8);
  return fetch_guest(v->vm, V64(v, S_CR0), V64(v, S_CR3), rip, out);
}

/* le ate 15 bytes da instrucao em rip (endereco linear da VM) */
int fetch_guest(struct vm* vm, uint64_t cr0, uint64_t cr3, uint64_t rip, uint8_t* out) {
  int i;
  for (i = 0; i < 15; i++) {
    uint64_t g = gva_to_gpa(vm, cr0, cr3, rip + i);
    uint8_t* p = g == ~0ull ? 0 : gpa_ptr(vm, g, 1);
    if (!p) break;
    out[i] = *p;
  }
  return i;
}

/* ---------------- decodificador de MMIO ---------------- */
struct insn {
  int len;
  int size;  /* bytes acessados */
  int dsize; /* tamanho do destino (movzx) */
  int reg;   /* registrador (-1 = imediato) */
  int hibyte; /* ah..bh */
  int write;
  int zext, sext;
  uint64_t imm;
};

static int decode(const uint8_t* b, int n, struct insn* d) {
  int i = 0, rex = 0, o16 = 0, op, modrm, mod, rm;
  memset(d, 0, sizeof *d);
  d->reg = -1;
  while (i < n) {
    uint8_t p = b[i];
    if (p == 0x66) o16 = 1;
    else if (p == 0x67 || p == 0x2E || p == 0x3E || p == 0x26 || p == 0x36 || p == 0x64 ||
             p == 0x65 || p == 0xF0 || p == 0xF2 || p == 0xF3) {
    } else break;
    i++;
  }
  if (i < n && (b[i] & 0xF0) == 0x40) rex = b[i++];
  if (i >= n) return -1;
  op = b[i++];
  if (op == 0x0F) {
    if (i >= n) return -1;
    op = 0x0F00 | b[i++];
  }
  switch (op) {
  case 0x88: d->write = 1; d->size = 1; break;
  case 0x89: d->write = 1; d->size = (rex & 8) ? 8 : o16 ? 2 : 4; break;
  case 0x8A: d->size = 1; break;
  case 0x8B: d->size = (rex & 8) ? 8 : o16 ? 2 : 4; break;
  case 0xC6: d->write = 1; d->size = 1; break;
  case 0xC7: d->write = 1; d->size = (rex & 8) ? 8 : o16 ? 2 : 4; break;
  case 0x87: d->write = 2; d->size = (rex & 8) ? 8 : o16 ? 2 : 4; break; /* xchg */
  case 0x0FB6: d->size = 1; d->zext = 1; break;
  case 0x0FB7: d->size = 2; d->zext = 1; break;
  case 0x0FBE: d->size = 1; d->sext = 1; break;
  case 0x0FBF: d->size = 2; d->sext = 1; break;
  default: return -1;
  }
  d->dsize = (d->zext || d->sext) ? ((rex & 8) ? 8 : o16 ? 2 : 4) : d->size;
  if (i >= n) return -1;
  modrm = b[i++];
  mod = modrm >> 6;
  rm = modrm & 7;
  if (mod == 3) return -1;
  if (op != 0xC6 && op != 0xC7) {
    d->reg = ((modrm >> 3) & 7) | ((rex & 4) ? 8 : 0);
    if (d->size == 1 && !rex && d->reg >= 4 && d->reg < 8 && !d->zext && !d->sext) {
      d->hibyte = 1;
      d->reg -= 4;
    }
  }
  if (rm == 4) {
    if (i >= n) return -1;
    if (mod == 0 && (b[i] & 7) == 5) i += 4;
    i++;
  } else if (mod == 0 && rm == 5) {
    i += 4;
  }
  if (mod == 1) i += 1;
  else if (mod == 2) i += 4;
  if (op == 0xC6) {
    d->imm = b[i];
    i += 1;
  } else if (op == 0xC7) {
    if (o16 && !(rex & 8)) {
      d->imm = rd16(b + i);
      i += 2;
    } else {
      d->imm = (uint64_t)(int64_t)(int32_t)rd32(b + i);
      i += 4;
    }
  }
  if (i > n) return -1;
  d->len = i;
  return 0;
}

static uint64_t reg_get(struct vcpu_regs* rg, int r) { return rg->gpr[r]; }

void reg_set_sized(struct vcpu_regs* rg, int r, int size, int hibyte, uint64_t v) {
  uint64_t* g = &rg->gpr[r];
  if (hibyte) *g = (*g & ~0xFF00ull) | ((v & 0xFF) << 8);
  else if (size == 1) *g = (*g & ~0xFFull) | (v & 0xFF);
  else if (size == 2) *g = (*g & ~0xFFFFull) | (v & 0xFFFF);
  else if (size == 4) *g = v & 0xFFFFFFFFull;
  else *g = v;
}

static int vcpu_mmio(void* ctx, uint64_t gpa, int size, int write, uint64_t* val);

static int handle_npf(struct vcpu* v) {
  struct vm* vm = v->vm;
  uint64_t gpa = V64(v, C_EXITINFO2);
  uint8_t ib[16];
  int n;
  if (gpa_off(vm, gpa) != ~0ull) {
    vm_log(vm, "WSL: NPF dentro da RAM em %llx (info %llx, vCPU %d)\n", (unsigned long long)gpa,
           (unsigned long long)V64(v, C_EXITINFO1), v->idx);
    return -1;
  }
  memset(ib, 0, sizeof ib);
  n = fetch_insn(v, ib);
  n = mmio_emulate(vm, &v->regs, vcpu_mmio, v, gpa, ib, n, V64(v, S_RIP));
  if (n < 0) return -1;
  V64(v, S_RIP) += (uint64_t)n;
  return 0;
}

/* Faz o acesso a MMIO da instrucao ib (n bytes) em gpa, com os registradores
 * rg; fn trata o acesso (0 = dev_mmio). Devolve o tamanho da instrucao (o
 * chamador avanca o RIP) ou -1 (ja dito no log). */
int mmio_emulate(struct vm* vm, struct vcpu_regs* rg, mmio_fn fn, void* ctx, uint64_t gpa, const uint8_t* ib,
                 int n, uint64_t rip) {
  struct insn d;
  uint64_t val = 0;
  if (n <= 0 || decode(ib, n, &d)) {
    vm_log(vm, "WSL: MMIO em %llx com instrucao que nao sei decodificar (rip %llx: %02x %02x %02x %02x)\n",
           (unsigned long long)gpa, (unsigned long long)rip, ib[0], ib[1], ib[2], ib[3]);
    return -1;
  }
  if (d.write) {
    uint64_t old = 0;
    if (d.reg >= 0) {
      val = reg_get(rg, d.reg);
      if (d.hibyte) val >>= 8;
    } else {
      val = d.imm;
    }
    if (d.size < 8) val &= (1ull << (d.size * 8)) - 1;
    if (d.write == 2) { /* xchg: le antes */
      if (fn) fn(ctx, gpa, d.size, 0, &old);
      else dev_mmio(vm, gpa, d.size, 0, &old);
    }
    if (fn) fn(ctx, gpa, d.size, 1, &val);
    else dev_mmio(vm, gpa, d.size, 1, &val);
    if (d.write == 2) reg_set_sized(rg, d.reg, d.size, d.hibyte, old);
  } else {
    if (fn) fn(ctx, gpa, d.size, 0, &val);
    else dev_mmio(vm, gpa, d.size, 0, &val);
    if (d.size < 8) val &= (1ull << (d.size * 8)) - 1;
    if (d.sext) {
      if (d.size == 1) val = (uint64_t)(int64_t)(int8_t)val;
      else val = (uint64_t)(int64_t)(int16_t)val;
    }
    reg_set_sized(rg, d.reg, d.dsize, d.hibyte, val);
  }
  return d.len;
}

/* ---------------- excecoes e interrupcoes ---------------- */
static void inject_exc(struct vcpu* v, int vec, int has_err, uint32_t err) {
  uint64_t e = (uint64_t)vec | (3ull << 8) | (1ull << 31);
  if (has_err) e |= (1ull << 11) | ((uint64_t)err << 32);
  V64(v, C_EVENTINJ) = e;
}

/* Proximo RIP de uma instrucao de tamanho fixo. Sem NRIP save (QEMU TCG) o
 * tamanho e o da instrucao sem prefixos, que e o que o Linux usa. */
static uint64_t next_rip(struct vcpu* v, int len) {
  return g_nrips ? V64(v, C_NRIP) : V64(v, S_RIP) + (uint64_t)len;
}

/* ---------------- trava dos dispositivos ----------------
 * Os dispositivos (dev.c, chan.c, p9.c, nat.c) rodam na thread da vCPU que
 * fez o acesso, e o disco e o 9p passam pelo BKL do kernel: a trava gira um
 * pouco e depois dorme num futex, para uma vCPU nao gastar a CPU enquanto
 * outra le o disco. A vCPU 0 so tenta (dev_trylock) a cada volta: com a
 * trava ocupada ela segue sem o 8259 e quem soltar a trava a acorda se o
 * 8259 tiver algo (dev_done). */
static int dev_trylock(struct vm* vm) {
  int z = 0;
  return __atomic_compare_exchange_n(&vm->devlk, &z, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}

static void dev_lock(struct vm* vm) {
  int i;
  for (i = 0; i < 4000; i++) {
    if (vm->devlk == 0 && dev_trylock(vm)) return;
    __asm__ volatile("pause");
  }
  while (__atomic_exchange_n(&vm->devlk, 2, __ATOMIC_ACQUIRE) != 0) k_futex_wait(&vm->devlk, 2, 5);
}

static void dev_unlock(struct vm* vm) {
  if (__atomic_exchange_n(&vm->devlk, 0, __ATOMIC_RELEASE) == 2) k_futex_wake(&vm->devlk, 1);
}

static void vcpu_kick(struct vcpu* t);

/* Fim de um acesso a dispositivo pela vCPU v (com a trava): solta a trava e
 * acorda a vCPU 0 se o 8259 ficou com uma interrupcao (a IRQ do virtio que
 * terminou nesta thread). */
static void dev_done(struct vcpu* v) {
  struct vm* vm = v->vm;
  int irq = v->idx != 0 && pic_pending_vector(vm) >= 0;
  dev_unlock(vm);
  if (irq) vcpu_kick(vm->vcpu[0]);
}

/* ---------------- acordar uma vCPU ---------------- */
static volatile uint32_t* g_hlapic; /* APIC local do host (xAPIC, em identidade) */
static int g_hx2apic;

static void host_apic_init(void) {
  uint64_t b = rdmsr_(0x1B);
  g_hx2apic = (int)((b >> 10) & 1);
  g_hlapic = (volatile uint32_t*)(uintptr_t)(b & 0xFFFFF000ull);
}

/* IPI do host para a CPU de uma vCPU que esta dentro da VM: faz o VMRUN dela
 * sair (INTR). O vetor e o 0xF3, o reschedule do kernel: no maximo troca de
 * thread naquela CPU. Interrupcoes desligadas entre as duas escritas no ICR,
 * para nada nesta CPU mandar outro IPI no meio. */
static void host_ipi(uint32_t apic) {
  uint64_t fl;
  __asm__ volatile("pushfq; pop %0; cli" : "=r"(fl) : : "memory");
  if (g_hx2apic) {
    wrmsr_(0x830, ((uint64_t)apic << 32) | 0xF3);
  } else if (g_hlapic) {
    int n = 0;
    while ((g_hlapic[0x300 / 4] & (1u << 12)) && n++ < 100000) __asm__ volatile("pause");
    g_hlapic[0x310 / 4] = apic << 24;
    g_hlapic[0x300 / 4] = 0xF3;
  }
  if (fl & 0x200) __asm__ volatile("sti" : : : "memory");
}

/* Algo novo para a vCPU t (interrupcao, INIT, SIPI): o kick faz o svm_enter
 * dela nao entrar (ou o IPI a tira da VM) e o futex a acorda do hlt. */
static void vcpu_kick(struct vcpu* t) {
  __atomic_store_n(&t->regs.kick, 1, __ATOMIC_SEQ_CST);
  if (t->idx == 0) {
    if (__atomic_load_n(&t->sleeping, __ATOMIC_SEQ_CST)) k_futex_wake(&g_wake, -1);
  } else {
    __atomic_add_fetch(&t->seq, 1, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&t->sleeping, __ATOMIC_SEQ_CST)) k_futex_wake(&t->seq, -1);
  }
  if (__atomic_load_n(&t->in_guest, __ATOMIC_SEQ_CST) && t->cpu != k_thread_cpu()) host_ipi(t->host_apic);
}

/* Dorme ate um kick ou ms. A vCPU 0 dorme no g_wake (a caixa de comandos e o
 * console acordam por ele; um kick perdido custa no maximo ms); as APs no seq
 * delas, sem perder kick. */
static void vcpu_wait(struct vcpu* v, int ms) {
  int s;
  __atomic_store_n(&v->sleeping, 1, __ATOMIC_SEQ_CST);
  s = __atomic_load_n(&v->seq, __ATOMIC_SEQ_CST);
  if (!v->vm->stop && !__atomic_load_n(&v->regs.kick, __ATOMIC_SEQ_CST)) {
    if (v->idx == 0) k_futex_wait(&g_wake, 0, ms);
    else k_futex_wait(&v->seq, s, ms);
  }
  __atomic_store_n(&v->sleeping, 0, __ATOMIC_SEQ_CST);
}

/* ---------------- APIC local (so com -s > 1) ----------------
 * xAPIC em 0xFEE00000 (o NPT nao mapeia: cada acesso sai em NPF e o
 * decodificador de MMIO chega aqui). O x2APIC nao serve: sem remapeamento de
 * IRQ e sem assinatura de hipervisor o Linux volta ao xAPIC. Sem IOAPIC: o
 * 8259 entra pela vCPU 0 (LINT0 em ExtINT, o "virtual wire"). O relogio do
 * timer e o TSC (dividido pelo TDCR); o Linux usa o modo TSC-deadline (MSR
 * 0x6E0). IRR e escrito por outras vCPUs (IPI), por isso atomico. */
#define LAPIC_BASE 0xFEE00000ull

static int vec_hi(const volatile uint32_t* a) {
  int i;
  for (i = 7; i >= 0; i--) {
    uint32_t w = a[i];
    if (w) return i * 32 + 31 - __builtin_clz(w);
  }
  return -1;
}

static void lapic_reset(struct vcpu* v) {
  struct lapic* a = &v->ap;
  uint64_t base = a->base_msr;
  int i;
  memset((void*)a, 0, sizeof *a);
  a->base_msr = base ? base : (LAPIC_BASE | 0x800 | (v->idx == 0 ? 0x100u : 0));
  a->dfr = 0xFFFFFFFFu;
  a->svr = 0xFF;
  for (i = 0; i < 6; i++) a->lvt[i] = 0x10000;
}

static int lapic_enabled(struct vcpu* v) {
  return v->lapic_on && (v->ap.base_msr & 0x800) && (v->ap.svr & 0x100);
}

static uint32_t lapic_ppr(struct vcpu* v) {
  int isrv = vec_hi(v->ap.isr);
  uint32_t tpr = v->ap.tpr & 0xFF;
  if (isrv < 0) isrv = 0;
  return (tpr >> 4) >= ((uint32_t)isrv >> 4) ? tpr : ((uint32_t)isrv & 0xF0);
}

/* vetor do APIC pronto para entrar; -1 nenhum */
static int lapic_pending(struct vcpu* v) {
  int vec;
  if (!lapic_enabled(v)) return -1;
  vec = vec_hi(v->ap.irr);
  if (vec < 16 || (uint32_t)(vec & 0xF0) <= (lapic_ppr(v) & 0xF0)) return -1;
  return vec;
}

static void lapic_accept(struct vcpu* v, int vec) {
  __atomic_and_fetch(&v->ap.irr[vec >> 5], ~(1u << (vec & 31)), __ATOMIC_SEQ_CST);
  v->ap.isr[vec >> 5] |= 1u << (vec & 31);
}

static void lapic_set_irr(struct vcpu* t, int vec) {
  if (vec < 16) return;
  __atomic_or_fetch(&t->ap.irr[vec >> 5], 1u << (vec & 31), __ATOMIC_SEQ_CST);
}

static void lapic_eoi(struct vcpu* v) {
  int vec = vec_hi(v->ap.isr);
  if (vec >= 0) v->ap.isr[vec >> 5] &= ~(1u << (vec & 31));
}

/* O 8259 entra pela vCPU 0: com o APIC desligado (o comeco do boot, e sempre
 * com -s 1) ou pelo LINT0 desmascarado em ExtINT. */
static int pic_route(struct vcpu* v) {
  if (v->idx != 0) return 0;
  if (!lapic_enabled(v)) return 1;
  return (v->ap.lvt[3] & 0x10700u) == 0x700u;
}

static uint64_t lapic_div(struct vcpu* v) {
  uint32_t d = ((v->ap.tdcr >> 1) & 4) | (v->ap.tdcr & 3);
  return d == 7 ? 1 : 2ull << d;
}

static void lapic_timer_poll(struct vcpu* v, uint64_t now) {
  struct lapic* a = &v->ap;
  uint32_t mode = (a->lvt[0] >> 17) & 3;
  int fire = 0;
  if (mode == 2) {
    if (a->tsc_deadline && now >= a->tsc_deadline) {
      a->tsc_deadline = 0;
      fire = 1;
    }
  } else if (a->t_next && now >= a->t_next) {
    fire = 1;
    if (mode == 1 && a->t_period) {
      a->t_next += a->t_period;
      if (a->t_next <= now) a->t_next = now + a->t_period; /* atrasou: nao acumula */
    } else {
      a->t_next = 0;
    }
  }
  if (fire && !(a->lvt[0] & 0x10000)) lapic_set_irr(v, (int)(a->lvt[0] & 0xFF));
}

static uint64_t lapic_timer_next(struct vcpu* v) {
  if (!v->lapic_on) return ~0ull;
  if (((v->ap.lvt[0] >> 17) & 3) == 2) return v->ap.tsc_deadline ? v->ap.tsc_deadline : ~0ull;
  return v->ap.t_next ? v->ap.t_next : ~0ull;
}

/* trocar o modo do timer desarma o que estava contando */
static void lapic_timer_mode(struct vcpu* v, uint32_t lvt) {
  if (((v->ap.lvt[0] ^ lvt) >> 17) & 3) {
    v->ap.tsc_deadline = 0;
    v->ap.t_next = 0;
  }
}

static int lapic_match(struct vcpu* t, uint32_t dest, int logical) {
  uint32_t ldr = t->ap.ldr >> 24;
  if (!logical) return dest == 0xFF || dest == (uint32_t)t->idx;
  if ((t->ap.dfr >> 28) == 0xF) return (ldr & dest) != 0;          /* flat */
  return (dest >> 4) == (ldr >> 4) && (dest & ldr & 0xF) != 0;     /* cluster */
}

/* ICR: IPI fixo (reschedule, TLB, chamada de funcao), INIT e SIPI (subida
 * das APs). NMI e SMI ficam de fora. */
static void lapic_ipi(struct vcpu* v, uint32_t lo, uint32_t hi) {
  struct vm* vm = v->vm;
  int mode = (int)((lo >> 8) & 7), sh = (int)((lo >> 18) & 3), logical = (int)((lo >> 11) & 1), i;
  uint32_t dest = hi >> 24;
  for (i = 0; i < vm->nvcpu; i++) {
    struct vcpu* t = vm->vcpu[i];
    int hit = sh == 0 ? lapic_match(t, dest, logical) : sh == 1 ? t == v : sh == 2 ? 1 : t != v;
    if (!hit) continue;
    switch (mode) {
    case 0:
    case 1:
      lapic_set_irr(t, (int)(lo & 0xFF));
      if (t != v) vcpu_kick(t);
      break;
    case 5: /* INIT; o "deassert" (nivel, sem assert) nao faz nada */
      if ((lo & 0xC000u) == 0x8000u || !t->idx) break;
      t->state = VC_WAIT_SIPI;
      t->init = 1;
      vcpu_kick(t);
      break;
    case 6: /* SIPI: a AP comeca em modo real em vetor << 12 */
      if (t->idx && t->state == VC_WAIT_SIPI && !t->sipi) {
        t->sipi = 0x100 | (int)(lo & 0xFF);
        vcpu_kick(t);
      }
      break;
    default: {
      static int warned;
      if (!warned++) vm_log(vm, "\nWSL: IPI de modo %d ignorado (vCPU %d)\n", mode, v->idx);
    }
    }
    if (mode == 1) break; /* prioridade mais baixa: uma so */
  }
}

static uint32_t lapic_read(struct vcpu* v, uint32_t off) {
  struct lapic* a = &v->ap;
  if (off >= 0x100 && off < 0x180) return a->isr[(off - 0x100) >> 4];
  if (off >= 0x200 && off < 0x280) return a->irr[(off - 0x200) >> 4];
  if (off >= 0x320 && off < 0x380) return a->lvt[(off - 0x320) >> 4];
  switch (off) {
  case 0x20: return (uint32_t)v->idx << 24;
  case 0x30: return 0x00050014u; /* versao 0x14, 6 LVTs */
  case 0x80: return a->tpr;
  case 0xA0: return lapic_ppr(v);
  case 0xD0: return a->ldr;
  case 0xE0: return a->dfr;
  case 0xF0: return a->svr;
  case 0x280: return a->esr;
  case 0x300: return a->icr_lo & ~(1u << 12); /* entregue na hora */
  case 0x310: return a->icr_hi;
  case 0x380: return a->tmict;
  case 0x390: {
    uint64_t now = rdtsc_();
    if (!a->t_next || ((a->lvt[0] >> 17) & 3) == 2 || now >= a->t_next) return 0;
    return (uint32_t)((a->t_next - now) / lapic_div(v));
  }
  case 0x3E0: return a->tdcr;
  }
  return 0;
}

static void lapic_write(struct vcpu* v, uint32_t off, uint32_t val) {
  struct lapic* a = &v->ap;
  if (off >= 0x320 && off < 0x380) {
    int i = (int)((off - 0x320) >> 4);
    if (!(a->svr & 0x100)) val |= 0x10000; /* desligado por software: mascarado */
    if (i == 0) lapic_timer_mode(v, val);
    a->lvt[i] = val;
    return;
  }
  switch (off) {
  case 0x80: a->tpr = val & 0xFF; break;
  case 0xB0: lapic_eoi(v); break;
  case 0xD0: a->ldr = val & 0xFF000000u; break;
  case 0xE0: a->dfr = val | 0x0FFFFFFFu; break;
  case 0xF0: {
    int i;
    a->svr = val & 0x3FF;
    if (!(val & 0x100))
      for (i = 0; i < 6; i++) a->lvt[i] |= 0x10000;
    break;
  }
  case 0x280: a->esr = 0; break;
  case 0x300:
    a->icr_lo = val;
    lapic_ipi(v, val, a->icr_hi);
    break;
  case 0x310: a->icr_hi = val; break;
  case 0x380:
    a->tmict = val;
    if (((a->lvt[0] >> 17) & 3) == 2) break;
    a->t_period = (uint64_t)val * lapic_div(v);
    a->t_next = val ? rdtsc_() + a->t_period : 0;
    break;
  case 0x3E0: a->tdcr = val & 0xB; break;
  }
}

/* MMIO de uma vCPU: o APIC local dela, ou os dispositivos (com a trava) */
static int vcpu_mmio(void* ctx, uint64_t gpa, int size, int write, uint64_t* val) {
  struct vcpu* v = (struct vcpu*)ctx;
  int r;
  if (v->lapic_on && gpa >= LAPIC_BASE && gpa < LAPIC_BASE + 0x1000) {
    uint32_t off = (uint32_t)(gpa - LAPIC_BASE) & 0xFF0u;
    if (write) lapic_write(v, off, (uint32_t)*val);
    else *val = lapic_read(v, off);
    return 1;
  }
  dev_lock(v->vm);
  r = dev_mmio(v->vm, gpa, size, write, val);
  dev_done(v);
  return r;
}

/* Pende uma interrupcao: a do APIC local, ou a do 8259 (so a vCPU 0, e so
 * com a trava dos dispositivos: got). 1 se ela ja entra agora. */
static int prepare_irq(struct vcpu* v, int got) {
  uint64_t eii = V64(v, C_EXITINTINFO);
  int vec, pic = 0;
  if (V64(v, C_EVENTINJ) & (1ull << 31)) return 0; /* ja tem algo (excecao, ou o kick) */
  if (eii & (1ull << 31)) {
    /* evento que a saida interrompeu: entrega de novo */
    V64(v, C_EVENTINJ) = eii;
    return 0;
  }
  vec = lapic_pending(v);
  if (vec < 0 && got && pic_route(v)) {
    vec = pic_pending_vector(v->vm);
    pic = 1;
  }
  if (vec < 0) {
    V64(v, C_VINTR) &= ~(1ull << 8);
    V32(v, C_INTERCEPT1) &= ~I1_VINTR;
    return 0;
  }
  if ((V64(v, S_RFLAGS) & (1u << 9)) && !(V64(v, C_INT_STATE) & 1)) {
    V64(v, C_EVENTINJ) = (uint64_t)vec | (1ull << 31);
    if (pic) pic_ack(v->vm, vec);
    else lapic_accept(v, vec);
    V64(v, C_VINTR) &= ~(1ull << 8);
    V32(v, C_INTERCEPT1) &= ~I1_VINTR;
    return 1;
  }
  /* janela de interrupcao: V_IRQ + intercepta VINTR */
  V64(v, C_VINTR) |= (1ull << 8) | (0xFull << 16) | (1ull << 20);
  V32(v, C_INTERCEPT1) |= I1_VINTR;
  return 0;
}

/* Tem algo para acordar do hlt? (o 8259 lido sem a trava: so uma olhada) */
static int vcpu_has_irq(struct vcpu* v) {
  if (lapic_pending(v) >= 0) return 1;
  return pic_route(v) && pic_pending_vector(v->vm) >= 0;
}

/* ---------------- subida das APs ---------------- */
/* Estado depois do SIPI: modo real, CS:IP = vetor << 8 : 0 */
static void vcpu_realmode(struct vcpu* v, int vec) {
  seg(v, S_CS, (uint16_t)(vec << 8), 0x9B, 0xFFFF, (uint64_t)vec << 12);
  seg(v, S_DS, 0, 0x93, 0xFFFF, 0);
  seg(v, S_ES, 0, 0x93, 0xFFFF, 0);
  seg(v, S_SS, 0, 0x93, 0xFFFF, 0);
  seg(v, S_FS, 0, 0x93, 0xFFFF, 0);
  seg(v, S_GS, 0, 0x93, 0xFFFF, 0);
  seg(v, S_GDTR, 0, 0, 0xFFFF, 0);
  seg(v, S_IDTR, 0, 0, 0xFFFF, 0);
  seg(v, S_LDTR, 0, 0x82, 0xFFFF, 0);
  seg(v, S_TR, 0, 0x8B, 0xFFFF, 0);
  V8(v, S_CPL) = 0;
  V64(v, S_EFER) = EFER_SVME;
  V64(v, S_CR0) = 0x10;
  V64(v, S_CR3) = 0;
  V64(v, S_CR4) = 0;
  V64(v, S_DR6) = 0xFFFF0FF0ull;
  V64(v, S_DR7) = 0x400;
  V64(v, S_RFLAGS) = 2;
  V64(v, S_RIP) = 0;
  V64(v, S_GPAT) = 0x0007040600070406ull;
  V64(v, C_EVENTINJ) = 0;
  V64(v, C_EXITINTINFO) = 0;
  V64(v, C_INT_STATE) = 0;
  V64(v, C_VINTR) = 1ull << 24;
  V32(v, C_INTERCEPT1) &= ~I1_VINTR;
  V8(v, C_TLB_CTL) = 1;
  memset(v->regs.gpr, 0, sizeof v->regs.gpr);
  v->regs.guest_xcr0 = 1;
  memset(v->regs.guest_fpu, 0, 16384);
  *(uint16_t*)v->regs.guest_fpu = 0x37F;
  *(uint32_t*)((uint8_t*)v->regs.guest_fpu + 24) = 0x1F80;
  v->halted = 0;
}

/* AP fora da VM: INIT, SIPI e a espera por eles. 0 = pode rodar. */
static int ap_idle(struct vcpu* v) {
  __atomic_store_n(&v->regs.kick, 0, __ATOMIC_SEQ_CST);
  if (v->init) {
    v->init = 0;
    lapic_reset(v);
    v->halted = 0;
  }
  if (v->state == VC_RUN) return 0;
  if (v->sipi) {
    vcpu_realmode(v, v->sipi & 0xFF);
    v->sipi = 0;
    v->state = VC_RUN;
    return 0;
  }
  vcpu_wait(v, 50);
  return 1;
}

/* ---------------- laco da VM ---------------- */
volatile int g_wake;

static void vm_stop(struct vm* vm, int code, const char* why) {
  if (!vm->stop) snprintf(vm->stop_why, sizeof vm->stop_why, "%s", why);
  if (code) vm->exit_code = code;
  vm->stop = 1;
}

/* Uma thread por vCPU, presa a uma CPU do SODOS. A vCPU 0 tambem cuida dos
 * relogios e da rede (dev_poll) e e a unica que recebe o 8259. */
static int vcpu_thread(void* arg) {
  struct run_ctx* rc = (struct run_ctx*)arg;
  struct vm* vm = rc->vm;
  struct vcpu* v = rc->v;
  int cur = -1;
  unsigned t0 = k_ms();
  char why[128];
  while (!vm->stop) {
    uint64_t code, now;
    int c = k_thread_cpu(), got = 0;
    if (c != cur) {
      struct k_cpu_stat st;
      if (svm_enable_here() < 0) {
        snprintf(why, sizeof why, "falhou ao ligar SVM na CPU %d", c);
        vm_stop(vm, 1, why);
        break;
      }
      v->regs.hsave_pa = (uint64_t)(uintptr_t)g_hsave[c];
      memset(&st, 0, sizeof st);
      if (k_cpu_stat(c, &st) == 0) v->host_apic = st.id;
      v->cpu = c;
      if (cur >= 0) V8(v, C_TLB_CTL) = 1;
      cur = c;
    }
    if (v->idx == 0 && rc->cfg->timeout_s && k_ms() - t0 > rc->cfg->timeout_s * 1000u) {
      snprintf(why, sizeof why, "tempo limite (%u s)", rc->cfg->timeout_s);
      vm_stop(vm, 0, why);
      break;
    }
    if (v->idx && ap_idle(v)) continue;
    now = rdtsc_();
    if (v->lapic_on) lapic_timer_poll(v, now);
    if (v->idx == 0 && (got = dev_trylock(vm)) != 0) dev_poll(vm, now);
    if (v->halted) {
      if (!(V64(v, S_RFLAGS) & (1u << 9))) {
        if (got) dev_unlock(vm);
        if (v->idx == 0) {
          vm_stop(vm, 0, "a VM parou (hlt com interrupcoes desligadas)");
          break;
        }
        /* AP parada de vez (CPU desligada pelo Linux): so um INIT a tira */
        v->state = VC_WAIT_SIPI;
        continue;
      }
      __atomic_store_n(&v->regs.kick, 0, __ATOMIC_SEQ_CST);
      if (!vcpu_has_irq(v)) {
        uint64_t next = lapic_timer_next(v), q = vm->tsc_hz / 4000;
        if (v->idx == 0) {
          uint64_t d = dev_next_event(vm);
          if (d < next) next = d;
        }
        if (got) dev_unlock(vm);
        /* Dorme se o proximo evento esta a mais de 0,25 ms. A vCPU 0 dorme
         * 1 ms por vez (antes o limite era 2 ms, mas com a rede ligada o NAT
         * agenda uma leitura a cada 1 ms e a thread girava em pause com o
         * Linux ocioso: CPU da VM a ~91%, 04/12/2026). */
        if (next > now + q) {
          int ms = 1;
          if (v->idx) {
            ms = 20;
            if (next != ~0ull) {
              uint64_t t = (next - now) * 1000ull / vm->tsc_hz;
              if (t < (uint64_t)ms) ms = t ? (int)t : 1;
            }
          }
          vcpu_wait(v, ms);
        } else {
          __asm__ volatile("pause");
        }
        continue;
      }
      v->halted = 0;
    }
    __atomic_store_n(&v->in_guest, 1, __ATOMIC_SEQ_CST);
    __atomic_store_n(&v->regs.kick, 0, __ATOMIC_SEQ_CST);
    prepare_irq(v, got);
    if (got) dev_unlock(vm);
    V64(v, S_RAX) = v->regs.gpr[0];
    V64(v, S_RSP) = v->regs.gpr[4];
    if (svm_enter(&v->regs)) {
      /* kick: nem entrou; o evento ja pendido no EVENTINJ fica para a volta */
      __atomic_store_n(&v->in_guest, 0, __ATOMIC_SEQ_CST);
      continue;
    }
    __atomic_store_n(&v->in_guest, 0, __ATOMIC_SEQ_CST);
    v->regs.gpr[0] = V64(v, S_RAX);
    v->regs.gpr[4] = V64(v, S_RSP);
    V8(v, C_TLB_CTL) = 0;
    v->nexits++;
    code = V64(v, C_EXITCODE);
    /* evento injetado foi entregue (ou volta em EXITINTINFO) */
    V64(v, C_EVENTINJ) = 0;
    switch (code) {
    case EX_INTR:
    case EX_NMI:
      break;
    case EX_VINTR:
      V64(v, C_VINTR) &= ~(1ull << 8);
      V32(v, C_INTERCEPT1) &= ~I1_VINTR;
      break;
    case EX_CPUID: {
      uint32_t r[4];
      do_cpuid(vm, &v->regs, v->idx, V64(v, S_CR4), (uint32_t)v->regs.gpr[0], (uint32_t)v->regs.gpr[1], r);
      v->regs.gpr[0] = r[0];
      v->regs.gpr[3] = r[1];
      v->regs.gpr[1] = r[2];
      v->regs.gpr[2] = r[3];
      V64(v, S_RIP) = next_rip(v, 2);
      break;
    }
    case EX_HLT:
      V64(v, S_RIP) = next_rip(v, 1);
      v->halted = 1;
      break;
    case EX_IOIO: {
      uint64_t i1 = V64(v, C_EXITINFO1);
      uint16_t port = (uint16_t)(i1 >> 16);
      int size = (i1 & 0x10) ? 1 : (i1 & 0x20) ? 2 : 4;
      dev_lock(vm);
      if (i1 & 4) {
        static int warned;
        if (!warned++) vm_log(vm, "WSL: I/O de string na porta %x ignorado\n", port);
      } else if (i1 & 1) {
        uint32_t val = dev_in(vm, port, size);
        if (size == 4) v->regs.gpr[0] = val;
        else reg_set_sized(&v->regs, 0, size, 0, val);
      } else {
        uint32_t val = (uint32_t)v->regs.gpr[0];
        if (size == 1) val &= 0xFF;
        else if (size == 2) val &= 0xFFFF;
        dev_out(vm, port, size, val);
      }
      dev_done(v);
      V64(v, S_RIP) = V64(v, C_EXITINFO2);
      break;
    }
    case EX_MSR: {
      uint32_t m = (uint32_t)v->regs.gpr[1];
      if (V64(v, C_EXITINFO1) & 1) {
        msr_write(v, m, (v->regs.gpr[0] & 0xFFFFFFFFull) | (v->regs.gpr[2] << 32));
      } else {
        uint64_t val = msr_read(v, m);
        v->regs.gpr[0] = val & 0xFFFFFFFFull;
        v->regs.gpr[2] = val >> 32;
      }
      V64(v, S_RIP) = next_rip(v, 2);
      break;
    }
    case EX_XSETBV: {
      uint64_t val = (v->regs.gpr[0] & 0xFFFFFFFFull) | (v->regs.gpr[2] << 32);
      if ((uint32_t)v->regs.gpr[1] != 0 || !(val & 1) || (val & ~g_host_xcr0) ||
          ((val & 4) && !(val & 2))) {
        inject_exc(v, 13, 1, 0);
      } else {
        v->regs.guest_xcr0 = val;
        V64(v, S_RIP) = next_rip(v, 3);
      }
      break;
    }
    case EX_NPF:
      if (handle_npf(v)) {
        snprintf(why, sizeof why, "acesso a memoria nao tratado em %llx (vCPU %d)",
                 (unsigned long long)V64(v, C_EXITINFO2), v->idx);
        vm_stop(vm, 1, why);
      }
      break;
    case EX_MONITOR:
    case EX_MWAIT:
      V64(v, S_RIP) = next_rip(v, 3);
      break;
    case EX_VMRUN: case EX_VMMCALL: case EX_VMLOAD: case EX_VMSAVE:
    case EX_STGI: case EX_CLGI: case EX_SKINIT: case EX_INVLPGA:
      inject_exc(v, 6, 0, 0); /* #UD: sem SVM aninhado */
      break;
    case EX_SHUTDOWN:
      snprintf(why, sizeof why, "a VM reiniciou (triple fault na vCPU %d, rip %llx)", v->idx,
               (unsigned long long)V64(v, S_RIP));
      vm_stop(vm, 0, why);
      break;
    default:
      snprintf(why, sizeof why, "saida %llx inesperada na vCPU %d (info %llx %llx, rip %llx)",
               (unsigned long long)code, v->idx, (unsigned long long)V64(v, C_EXITINFO1),
               (unsigned long long)V64(v, C_EXITINFO2), (unsigned long long)V64(v, S_RIP));
      vm_stop(vm, 1, why);
    }
  }
  /* as outras vCPUs podem estar dormindo: acordam e veem o stop */
  {
    int i;
    for (i = 0; i < vm->nvcpu; i++)
      if (vm->vcpu[i] != v) vcpu_kick(vm->vcpu[i]);
  }
  if (vm->verbose) vm_log(vm, "WSL: vCPU %d: %llu saidas da VM\n", v->idx, (unsigned long long)v->nexits);
  return 0;
}

uint64_t measure_tsc(void) {
  unsigned t0 = k_ms(), t1;
  uint64_t a, b;
  while ((t1 = k_ms()) == t0) {
  }
  a = rdtsc_();
  while (k_ms() - t1 < 200) k_yield();
  b = rdtsc_();
  t0 = k_ms();
  return (b - a) * 1000ull / (uint64_t)(t0 - t1);
}

/* ---------------- console ---------------- */
static void rx_push(struct vm* vm, const char* s, int n) {
  int i;
  for (i = 0; i < n; i++) {
    uint32_t h = vm->rx_head;
    if (h - vm->rx_tail >= sizeof vm->rx) return;
    vm->rx[h % sizeof vm->rx] = (uint8_t)s[i];
    vm->rx_head = h + 1;
  }
}

static void term_reply(void* arg, const char* s) { rx_push((struct vm*)arg, s, (int)strlen(s)); }

/* Teclas especiais do SODOS (shell.h) -> sequencias do TERM=linux */
static const char* key_seq(int ch) {
  switch (ch) {
  case 0x100: return "\033[A";
  case 0x101: return "\033[B";
  case 0x102: return "\033[D";
  case 0x103: return "\033[C";
  case 0x104: return "\033[5~";
  case 0x105: return "\033[6~";
  case 0x106: return "\033[1~";
  case 0x107: return "\033[4~";
  case 0x108: return "\033[3~";
  case 0x109: return "\033[2~";
  case 0x141: return "\033[[A";
  case 0x142: return "\033[[B";
  case 0x143: return "\033[[C";
  case 0x144: return "\033[[D";
  case 0x145: return "\033[[E";
  case 0x146: return "\033[17~";
  case 0x147: return "\033[18~";
  case 0x148: return "\033[19~";
  case 0x149: return "\033[20~";
  case 0x14A: return "\033[21~";
  case 0x14B: return "\033[23~";
  case 0x14C: return "\033[24~";
  }
  return 0;
}

void console_loop(struct vm* vm, const vmm_config* cfg) {
  char line[512];
  int ln = 0;
  size_t want = cfg->input_after ? strlen(cfg->input_after) : 0;
  size_t matched = 0;
  int typed = cfg->input ? 0 : 1;
  const char* inp = cfg->input;
  unsigned env_t = k_ms();
  term_init(term_reply, vm);
  k_kbd_raw(1); /* Ctrl+C e Ctrl+letra vao para o Linux */
  while (!vm->stop || vm->tx_tail != vm->tx_head) {
    int any = 0, ch;
    if (cfg->box) cfg->box->beat = k_ms();
    if (cfg->service && !vm->stop && k_ms() - env_t > 500) {
      /* SET WSL=0: desliga */
      char v[8];
      env_t = k_ms();
      if (k_getenv("WSL", v, (int)sizeof v) <= 0 || v[0] != '1') {
        snprintf(vm->stop_why, sizeof vm->stop_why, "SET WSL=0");
        vm->stop = 1;
      }
    }
    while (vm->tx_tail != vm->tx_head) {
      uint8_t c = vm->tx[vm->tx_tail % UART_RING];
      vm->tx_tail++;
      any = 1;
      term_write(&c, 1);
      line[ln++] = (char)c;
      if (c == '\n' || ln == (int)sizeof line) {
        k_dbg(line, ln);
        ln = 0;
      }
      if (!typed && want) {
        if (c == (uint8_t)cfg->input_after[matched]) {
          if (++matched == want) {
            typed = -1; /* pode digitar */
          }
        } else {
          matched = c == (uint8_t)cfg->input_after[0] ? 1 : 0;
        }
      }
    }
    if (typed == -1 || (!typed && !want)) {
      /* digita a entrada pedida (-x) */
      while (*inp) {
        uint32_t h = vm->rx_head;
        if (h - vm->rx_tail >= sizeof vm->rx) break;
        vm->rx[h % sizeof vm->rx] = (uint8_t)(*inp == '\n' ? '\r' : *inp);
        vm->rx_head = h + 1;
        inp++;
      }
      if (!*inp) typed = 1;
    }
    if (any) term_flush();
    while ((ch = k_trygetc()) > 0) {
      const char* seq = key_seq(ch);
      if (ch == 0x1D) { /* Ctrl+] */
        snprintf(vm->stop_why, sizeof vm->stop_why, "Ctrl+] no console");
        vm->stop = 1;
        break;
      }
      if (seq) rx_push(vm, seq, (int)strlen(seq));
      else if (ch < 0x100) {
        char b = (char)ch;
        if (ch == '\n') b = '\r';
        else if (ch == 8) b = 0x7F;
        rx_push(vm, &b, 1);
      }
      any = 1;
    }
    /* Ao fundo (Ctrl+F10 escondida) o k_trygetc ja cedeu a vez ate o proximo
     * tick; esperar aqui prenderia a tela visivel. */
    if (!any && !k_vt_bg()) k_futex_wait(&g_wake, 0, 10);
  }
  k_kbd_raw(0);
  term_end();
  if (ln) k_dbg(line, ln);
}

/* Controles do VMCB (iguais em todas as vCPUs) */
static void vmcb_controls(struct vcpu* v, uint8_t* iopm, uint8_t* msrpm, uint64_t npt) {
  V32(v, C_INTERCEPT1) = I1_INTR | I1_NMI | I1_CPUID | I1_HLT | I1_INVLPGA | I1_IOIO | I1_MSR |
                         I1_SHUTDOWN;
  V32(v, C_INTERCEPT2) = I2_VMRUN | I2_VMMCALL | I2_VMLOAD | I2_VMSAVE | I2_STGI | I2_CLGI |
                         I2_SKINIT | I2_MONITOR | I2_MWAIT | I2_XSETBV;
  V64(v, C_IOPM) = (uint64_t)(uintptr_t)iopm;
  V64(v, C_MSRPM) = (uint64_t)(uintptr_t)msrpm;
  V64(v, C_TSC_OFFSET) = 0;
  V32(v, C_ASID) = 1;
  V8(v, C_TLB_CTL) = 1;
  V64(v, C_VINTR) = 1ull << 24; /* V_INTR_MASKING */
  V64(v, C_NP_ENABLE) = 1;
  V64(v, C_NCR3) = npt;
  V32(v, C_CLEAN) = 0;
}

/* Uma vCPU do AMD-V: VMCB, area do host, FPU. 0 = sem memoria. */
static struct vcpu* vcpu_new(struct vm* vm, int idx) {
  struct vcpu* v = (struct vcpu*)halloc(sizeof(struct vcpu), 4096);
  uint8_t* hs;
  if (!v) return 0;
  v->vm = vm;
  v->idx = idx;
  v->lapic_on = vm->nvcpu > 1;
  v->vmcb = (uint8_t*)halloc(4096, 4096);
  hs = (uint8_t*)halloc(4096, 4096);
  v->regs.guest_fpu = halloc(16384, 4096);
  v->regs.host_fpu = halloc(16384, 4096);
  if (!v->vmcb || !hs || !v->regs.guest_fpu || !v->regs.host_fpu) return 0;
  v->regs.host_save_pa = (uint64_t)(uintptr_t)hs;
  v->regs.vmcb_pa = (uint64_t)(uintptr_t)v->vmcb;
  v->regs.use_xsave = (uint64_t)g_use_xsave;
  v->regs.host_xcr0 = g_host_xcr0;
  v->regs.guest_xcr0 = 1;
  /* FPU da VM no estado inicial: FCW 0x37F, MXCSR 0x1F80 */
  *(uint16_t*)v->regs.guest_fpu = 0x37F;
  *(uint32_t*)((uint8_t*)v->regs.guest_fpu + 24) = 0x1F80;
  lapic_reset(v);
  v->state = idx ? VC_WAIT_SIPI : VC_RUN;
  return v;
}

int vmm_run(const vmm_config* cfg) {
  struct vm* vm;
  struct vcpu* v;
  static struct run_ctx rc[VM_MAX_VCPU];
  char why[128];
  uint64_t entry, npt;
  uint8_t *iopm, *msrpm;
  int nv = cfg->nvcpu > 0 ? cfg->nvcpu : 1, ncpu, base, i;
  if (vmm_check(why, sizeof why)) {
    printf("WSL: %s\n", why);
    return 1;
  }
  if (nv > VM_MAX_VCPU) {
    printf("WSL: -s vai ate %d\n", VM_MAX_VCPU);
    return 1;
  }
  if (nv > 1 && g_vmx) {
    printf("WSL: -s maior que 1 ainda so no AMD-V (o VT-x tem uma vCPU)\n");
    return 1;
  }
  /* A vCPU i fica na CPU base-i do SODOS: a vCPU 0 na mesma de sempre (-p
   * ou a ultima) e as APs abaixo dela. A CPU0 e do WIN (o "mundo"). */
  ncpu = k_cpu_count();
  base = cfg->cpu >= 0 && cfg->cpu < ncpu ? cfg->cpu : ncpu - 1;
  if (nv > 1 && base - (nv - 1) < 1) {
    printf("WSL: -s %d nao cabe: as vCPUs iriam da CPU %d ate a %d do SODOS, e a CPU0 e do WIN "
           "(o SODOS tem %d CPUs)\n", nv, base, base - (nv - 1), ncpu);
    return 1;
  }
  vm = (struct vm*)halloc(sizeof *vm, 4096);
  if (!vm) {
    printf("WSL: sem memoria (SET HIMEM?)\n");
    return 1;
  }
  vm->verbose = cfg->verbose;
  vm->nvcpu = nv;
  vm->ram_size = (uint64_t)cfg->ram_mb << 20;
  if (vm->ram_size < (128ull << 20) || vm->ram_size > (64ull << 30)) {
    printf("WSL: RAM da VM deve ficar entre 128 MB e 65536 MB\n");
    return 1;
  }
  vm->ram_size &= ~0x1FFFFFull; /* o NPT mapeia de 2 MB em 2 MB */
  if (vm_alloc_ram(vm)) {
    printf("WSL: nao consegui %u MB acima de 4 GB para a VM (use -m menor ou SET HIMEM=)\n",
           cfg->ram_mb);
    return 1;
  }
  vm->disk = cfg->disk;
  vm->disk_write = cfg->disk_write;
  vm->disk_flush = cfg->disk_flush;
  vm->disk_bytes = cfg->disk.size;
  vm->cow_max_chunks = cfg->cow_mb * 256u;

  g_use_xsave = (read_cr4() & (1u << 18)) != 0;
  g_host_xcr0 = g_use_xsave ? xgetbv0() : 1;
  if (g_vmx) {
    vm->regs.use_xsave = (uint64_t)g_use_xsave;
    vm->regs.host_xcr0 = g_host_xcr0;
    vm->regs.guest_xcr0 = 1;
    vm->regs.guest_fpu = halloc(16384, 4096);
    vm->regs.host_fpu = halloc(16384, 4096);
    if (!vm->regs.guest_fpu || !vm->regs.host_fpu) {
      printf("WSL: sem memoria para a FPU da VM\n");
      return 1;
    }
    *(uint16_t*)vm->regs.guest_fpu = 0x37F;
    *(uint32_t*)((uint8_t*)vm->regs.guest_fpu + 24) = 0x1F80;
    vm->tsc_hz = measure_tsc();
    if (load_linux(vm, cfg, &entry)) return 1;
    return vmx_run(vm, cfg, entry);
  }
  iopm = (uint8_t*)halloc(12288, 4096);
  msrpm = (uint8_t*)halloc(8192, 4096);
  for (i = 0; i < nv; i++) {
    if (!(vm->vcpu[i] = vcpu_new(vm, i))) break;
    vm->vcpu[i]->cpu = base - i;
  }
  if (i < nv || !iopm || !msrpm) {
    printf("WSL: sem memoria para o VMCB\n");
    return 1;
  }
  v = vm->vcpu[0];
  host_apic_init();

  vm->tsc_hz = measure_tsc();
  vm_log(vm, "WSL: AMD-V ok (decode assists %s, NRIP save %s), TSC %llu MHz, %s\n",
         (g_svm_feat & (1u << 7)) ? "sim" : "nao", g_nrips ? "sim" : "nao",
         (unsigned long long)(vm->tsc_hz / 1000000), g_use_xsave ? "XSAVE" : "FXSAVE");

  if (load_linux(vm, cfg, &entry)) return 1;
  npt = build_npt(vm);
  if (!npt) {
    printf("WSL: sem memoria para a NPT\n");
    return 1;
  }
  memset(iopm, 0xFF, 12288);
  memset(msrpm, 0xFF, 8192);
  {
    static const uint32_t pass[] = {0xC0000081u, 0xC0000082u, 0xC0000083u, 0xC0000084u,
                                    0xC0000100u, 0xC0000101u, 0xC0000102u, 0x174, 0x175, 0x176};
    unsigned k;
    for (k = 0; k < sizeof pass / sizeof pass[0]; k++) msrpm_pass(msrpm, pass[k]);
  }
  for (i = 0; i < nv; i++) vmcb_controls(vm->vcpu[i], iopm, msrpm, npt);

  /* estado da vCPU 0: modo longo, paginas em identidade. As APs esperam o
   * INIT/SIPI do Linux (vcpu_realmode). */
  seg(v, S_CS, 0x10, 0xA9B, 0xFFFFFFFF, 0);
  seg(v, S_DS, 0x18, 0xC93, 0xFFFFFFFF, 0);
  seg(v, S_ES, 0x18, 0xC93, 0xFFFFFFFF, 0);
  seg(v, S_SS, 0x18, 0xC93, 0xFFFFFFFF, 0);
  seg(v, S_FS, 0x18, 0xC93, 0xFFFFFFFF, 0);
  seg(v, S_GS, 0x18, 0xC93, 0xFFFFFFFF, 0);
  seg(v, S_GDTR, 0, 0, 0x1F, G_GDT);
  seg(v, S_IDTR, 0, 0, 0, 0);
  seg(v, S_LDTR, 0, 0x82, 0, 0);
  seg(v, S_TR, 0, 0x8B, 0x67, 0);
  V8(v, S_CPL) = 0;
  V64(v, S_EFER) = (1ull << 8) | (1ull << 10) | EFER_SVME;
  V64(v, S_CR0) = 0x80000031ull;
  V64(v, S_CR3) = G_PML4;
  V64(v, S_CR4) = 0x20;
  V64(v, S_DR6) = 0xFFFF0FF0ull;
  V64(v, S_DR7) = 0x400;
  V64(v, S_RFLAGS) = 2;
  V64(v, S_RIP) = entry;
  V64(v, S_GPAT) = 0x0007040600070406ull;
  v->regs.gpr[4] = G_STACK;
  v->regs.gpr[6] = G_BOOTP; /* rsi = boot_params */
  for (i = 0; i < nv; i++) {
    rc[i].vm = vm;
    rc[i].cfg = cfg;
    rc[i].cpu = vm->vcpu[i]->cpu;
    rc[i].v = vm->vcpu[i];
  }
  return vmm_start(vm, cfg, vcpu_thread, nv, rc);
}

/* Parte comum aos dois nucleos depois do estado inicial da VM: dispositivos,
 * as threads da VM (fn, uma por vCPU) presas cada uma a sua CPU do SODOS,
 * console ate a VM parar. rc = 0: uma thread so, na CPU do -p (ou a ultima). */
int vmm_start(struct vm* vm, const vmm_config* cfg, int (*fn)(void*), int n, struct run_ctx* rc) {
  struct run_ctx one;
  int tid[VM_MAX_VCPU], ncpu, i;
  vm->blk2_h = -1;
  if (cfg->blk2_disk > 0 && dev_blk2_open(vm, cfg->blk2_disk, cfg->blk2_part, cfg->blk2_ro) != 0) {
    /* No servico o bash do Claude Code depende da VM: sobe sem o /dev/vdb */
    if (!cfg->service) return 1;
    printf("WSL: servico segue sem o /dev/vdb\n");
  }
  dev_init(vm);
  if (vm->dev && cfg->net) dev_net_enable(vm);
  if (!vm->dev) {
    printf("WSL: sem memoria para os dispositivos\n");
    dev_blk2_close(vm);
    return 1;
  }

  ncpu = k_cpu_count();
  if (!rc) {
    one.vm = vm;
    one.cfg = cfg;
    one.cpu = cfg->cpu >= 0 && cfg->cpu < ncpu ? cfg->cpu : ncpu - 1;
    one.v = 0;
    rc = &one;
    n = 1;
  }
  if (n > 1)
    vm_log(vm, "WSL: VM com %u MB, disco %llu MB, %d vCPUs nas CPUs %d a %d do SODOS; Ctrl+] encerra\n",
           cfg->ram_mb, (unsigned long long)(vm->disk_bytes >> 20), n, rc[n - 1].cpu, rc[0].cpu);
  else
    vm_log(vm, "WSL: VM com %u MB, disco %llu MB, CPU %d do SODOS; Ctrl+] encerra\n", cfg->ram_mb,
           (unsigned long long)(vm->disk_bytes >> 20), rc[0].cpu);
  vm_log(vm, "WSL: linha de comando: %s\n", cfg->cmdline);
  if (vm->blk2_h >= 0)
    vm_log(vm, "WSL: /dev/vdb = SSD %d particao %d, %llu MB, %s (grava direto no SSD)\n",
           cfg->blk2_disk, cfg->blk2_part, (unsigned long long)(vm->blk2_bytes >> 20),
           vm->blk2_ro ? "so leitura" : "LEITURA E GRAVACAO");
  if (cfg->box) {
    /* WSL=1: a caixa de comandos vai pela segunda serial (chan.c) */
    cfg->box->wake = &g_wake;
    cfg->box->ready = 0;
    chan_attach(cfg->box);
    cfg->box->beat = k_ms();
    cfg->box->alive = 1;
  }
  for (i = 0; i < n; i++) {
    tid[i] = k_thread_create(fn, &rc[i], 1u << 20, 1u << rc[i].cpu);
    if (tid[i] <= 0) {
      printf("WSL: nao consegui criar a thread da vCPU %d\n", i);
      vm->stop = 1;
      while (i > 0) {
        i--;
        if (rc[i].v) vcpu_kick(rc[i].v);
        k_thread_join(tid[i], 0);
      }
      dev_blk2_close(vm);
      return 1;
    }
  }
  console_loop(vm, cfg);
  for (i = 0; i < n; i++) {
    if (rc[i].v) vcpu_kick(rc[i].v);
    k_thread_join(tid[i], 0);
  }
  dev_blk2_close(vm); /* flush e fecha a janela no kernel */
  if (cfg->box) {
    /* quem esperava um comando recebe 255 */
    struct wslbox* b = cfg->box;
    b->alive = 0;
    b->ready = 0;
    chan_attach(0);
    for (i = 0; i < WSLB_SLOTS; i++) {
      struct wslb_slot* s = &b->slot[i];
      if (s->state == SL_POSTED || s->state == SL_SENT) {
        s->exit_code = 255;
        s->state = SL_DONE;
        s->seq++;
        k_futex_wake(&s->seq, -1);
      }
    }
  }
  vm_log(vm, "\nWSL: VM encerrada: %s\n", vm->stop_why[0] ? vm->stop_why : "?");
  /* a RAM da VM fica com o programa e e solta quando ele sai */
  return vm->exit_code;
}
