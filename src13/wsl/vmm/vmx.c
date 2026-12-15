/* vmx.c - Nucleo Intel VT-x (VMX) do WSL.EXE. Ver vmm.h.
 *
 * O mesmo PC simples do nucleo AMD-V (vmm.c: carga do Linux, dispositivos,
 * CPUID, MMIO, console), com o VMCS no lugar do VMCB:
 *   - a VM entra direto em modo longo (IA-32e), com as paginas que o
 *     load_linux montou; EPT de 2 MB para a RAM (o resto vira EPT violation
 *     = MMIO); VPID quando a CPU tem, para nao esvaziar a TLB a cada saida;
 *   - todo I/O, HLT, CPUID, MSR (menos os de syscall/FS/GS/SYSENTER),
 *     XSETBV, CR8 e os bits de CR0/CR4 que o VMX prende saem para ca;
 *   - interrupcoes do host saem da VM (external-interrupt exiting) e o SODOS
 *     as atende no fim do vmx_enter; as do PIC da VM entram por injecao, com
 *     janela de interrupcao quando a VM esta com IF=0.
 *
 * Diferencas do host que o VMX exige e o SODOS nao tem:
 *   - TR: o kernel nao usa TSS (GDT so com nulo/codigo/dados) e o VM entry
 *     recusa TR 0. Na CPU da VM vai uma copia da GDT com um TSS de 64 bits;
 *     no fim a GDT original volta (o TR fica com a base antiga, sem uso: o
 *     SODOS roda so em ring 0, sem IST).
 *   - VMX fica ligado na CPU depois que a VM acaba (como o EFER.SVME no
 *     AMD): outro WSL.EXE na mesma CPU acha o VMXON feito e segue. A cada
 *     entrada o VMCS desta VM volta a ser o corrente (VMPTRLD) se outro
 *     tomou o lugar. A regiao do VMXON e o VMCS vem de memoria sem dono
 *     (k_hmalloc_shared): o kernel solta a memoria do processo quando ele
 *     sai (ou e encerrado no TOP), e a CPU continuaria usando essas paginas.
 *     A do VMXON fica para sempre (4 KB por CPU); o VMCS sai no fim normal,
 *     depois do VMCLEAR.
 *   - MSRs de syscall e KernelGSBase passam direto para a VM (o SODOS nao
 *     usa syscall/swapgs); os do host voltam no fim. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "vmm.h"
#include "vmmint.h"
#include "../wslbox.h"
#include "../sodos_api.h"

/* ---------------- MSRs e campos do VMCS ---------------- */
#define MSR_FEATURE_CONTROL 0x3Au
#define MSR_VMX_BASIC 0x480u
#define MSR_VMX_PIN 0x481u
#define MSR_VMX_PROC 0x482u
#define MSR_VMX_EXIT 0x483u
#define MSR_VMX_ENTRY 0x484u
#define MSR_VMX_CR0_F0 0x486u
#define MSR_VMX_CR0_F1 0x487u
#define MSR_VMX_CR4_F0 0x488u
#define MSR_VMX_CR4_F1 0x489u
#define MSR_VMX_PROC2 0x48Bu
#define MSR_VMX_EPT_VPID 0x48Cu
#define MSR_VMX_TRUE_PIN 0x48Du
#define MSR_VMX_TRUE_PROC 0x48Eu
#define MSR_VMX_TRUE_EXIT 0x48Fu
#define MSR_VMX_TRUE_ENTRY 0x490u
#define MSR_EFER 0xC0000080u
#define MSR_PAT 0x277u

/* 16 bits */
#define F_VPID 0x0000
#define G_ES_SEL 0x0800
#define G_CS_SEL 0x0802
#define G_SS_SEL 0x0804
#define G_DS_SEL 0x0806
#define G_FS_SEL 0x0808
#define G_GS_SEL 0x080A
#define G_LDTR_SEL 0x080C
#define G_TR_SEL 0x080E
#define H_ES_SEL 0x0C00
#define H_CS_SEL 0x0C02
#define H_SS_SEL 0x0C04
#define H_DS_SEL 0x0C06
#define H_FS_SEL 0x0C08
#define H_GS_SEL 0x0C0A
#define H_TR_SEL 0x0C0C
/* 64 bits */
#define F_IOBM_A 0x2000
#define F_IOBM_B 0x2002
#define F_MSRBM 0x2004
#define F_TSC_OFFSET 0x2010
#define F_EPTP 0x201A
#define F_GPA 0x2400
#define G_LINK 0x2800
#define G_DEBUGCTL 0x2802
#define G_PAT 0x2804
#define G_EFER 0x2806
#define H_PAT 0x2C00
#define H_EFER 0x2C02
/* 32 bits */
#define F_PIN 0x4000
#define F_PROC 0x4002
#define F_EXC_BITMAP 0x4004
#define F_PF_MASK 0x4006
#define F_PF_MATCH 0x4008
#define F_CR3_COUNT 0x400A
#define F_EXIT 0x400C
#define F_EXIT_MSR_ST 0x400E
#define F_EXIT_MSR_LD 0x4010
#define F_ENTRY 0x4012
#define F_ENTRY_MSR_LD 0x4014
#define F_ENTRY_INTR 0x4016
#define F_ENTRY_ERR 0x4018
#define F_ENTRY_LEN 0x401A
#define F_PROC2 0x401E
#define F_INSN_ERR 0x4400
#define F_EXIT_REASON 0x4402
#define F_EXIT_INTR 0x4404
#define F_IDT_INFO 0x4408
#define F_IDT_ERR 0x440A
#define F_EXIT_LEN 0x440C
#define G_ES_LIM 0x4800
#define G_CS_LIM 0x4802
#define G_SS_LIM 0x4804
#define G_DS_LIM 0x4806
#define G_FS_LIM 0x4808
#define G_GS_LIM 0x480A
#define G_LDTR_LIM 0x480C
#define G_TR_LIM 0x480E
#define G_GDTR_LIM 0x4810
#define G_IDTR_LIM 0x4812
#define G_ES_AR 0x4814
#define G_CS_AR 0x4816
#define G_SS_AR 0x4818
#define G_DS_AR 0x481A
#define G_FS_AR 0x481C
#define G_GS_AR 0x481E
#define G_LDTR_AR 0x4820
#define G_TR_AR 0x4822
#define G_INTR_STATE 0x4824
#define G_ACTIVITY 0x4826
#define G_SYSENTER_CS 0x482A
#define H_SYSENTER_CS 0x4C00
/* natural */
#define F_CR0_MASK 0x6000
#define F_CR4_MASK 0x6002
#define F_CR0_SHADOW 0x6004
#define F_CR4_SHADOW 0x6006
#define F_QUAL 0x6400
#define G_CR0 0x6800
#define G_CR3 0x6802
#define G_CR4 0x6804
#define G_ES_BASE 0x6806
#define G_CS_BASE 0x6808
#define G_SS_BASE 0x680A
#define G_DS_BASE 0x680C
#define G_FS_BASE 0x680E
#define G_GS_BASE 0x6810
#define G_LDTR_BASE 0x6812
#define G_TR_BASE 0x6814
#define G_GDTR_BASE 0x6816
#define G_IDTR_BASE 0x6818
#define G_DR7 0x681A
#define G_RSP 0x681C
#define G_RIP 0x681E
#define G_RFLAGS 0x6820
#define G_PENDING_DBG 0x6822
#define G_SYSENTER_ESP 0x6824
#define G_SYSENTER_EIP 0x6826
#define H_CR0 0x6C00
#define H_CR3 0x6C02
#define H_CR4 0x6C04
#define H_FS_BASE 0x6C06
#define H_GS_BASE 0x6C08
#define H_TR_BASE 0x6C0A
#define H_GDTR_BASE 0x6C0C
#define H_IDTR_BASE 0x6C0E
#define H_SYSENTER_ESP 0x6C10
#define H_SYSENTER_EIP 0x6C12

/* controles */
#define PIN_EXTINT (1u << 0)
#define PIN_NMI (1u << 3)
#define P_INTWIN (1u << 2)
#define P_HLT (1u << 7)
#define P_MWAIT (1u << 10)
#define P_CR3_LOAD (1u << 15)
#define P_CR3_STORE (1u << 16)
#define P_CR8_LOAD (1u << 19)
#define P_CR8_STORE (1u << 20)
#define P_IOBM (1u << 25)
#define P_MSRBM (1u << 28)
#define P_MONITOR (1u << 29)
#define P_SECONDARY (1u << 31)
#define P2_EPT (1u << 1)
#define P2_RDTSCP (1u << 3)
#define P2_VPID (1u << 5)
#define P2_UNRESTRICTED (1u << 7)
#define P2_INVPCID (1u << 12)
#define X_SAVE_DBG (1u << 2)
#define X_HOST64 (1u << 9)
#define X_SAVE_PAT (1u << 18)
#define X_LOAD_PAT (1u << 19)
#define X_SAVE_EFER (1u << 20)
#define X_LOAD_EFER (1u << 21)
#define E_LOAD_DBG (1u << 2)
#define E_IA32E (1u << 9)
#define E_LOAD_PAT (1u << 14)
#define E_LOAD_EFER (1u << 15)

/* motivos de saida */
#define R_EXC_NMI 0
#define R_EXTINT 1
#define R_TRIPLE 2
#define R_INTWIN 7
#define R_CPUID 10
#define R_GETSEC 11
#define R_HLT 12
#define R_INVD 13
#define R_VMCALL 18
#define R_VMXOFF 26
#define R_VMXON 27
#define R_CR 28
#define R_IO 30
#define R_RDMSR 31
#define R_WRMSR 32
#define R_MWAIT 36
#define R_MONITOR 39
#define R_EPT_VIOL 48
#define R_EPT_MISC 49
#define R_INVEPT 50
#define R_INVVPID 53
#define R_WBINVD 54
#define R_XSETBV 55
#define R_VMFUNC 59

#define CR0_PE (1ull << 0)
#define CR0_TS (1ull << 3)
#define CR0_PG (1ull << 31)
#define CR4_VMXE (1ull << 13)
#define EFER_LME (1ull << 8)
#define EFER_LMA (1ull << 10)

/* ---------------- instrucoes ---------------- */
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
static inline uint64_t rd_cr0(void) { uint64_t v; __asm__ volatile("mov %%cr0, %0" : "=r"(v)); return v; }
static inline uint64_t rd_cr3(void) { uint64_t v; __asm__ volatile("mov %%cr3, %0" : "=r"(v)); return v; }
static inline uint64_t rd_cr4(void) { uint64_t v; __asm__ volatile("mov %%cr4, %0" : "=r"(v)); return v; }
static inline void wr_cr0(uint64_t v) { __asm__ volatile("mov %0, %%cr0" : : "r"(v) : "memory"); }
static inline void wr_cr4(uint64_t v) { __asm__ volatile("mov %0, %%cr4" : : "r"(v) : "memory"); }
#define SEL(reg) ({ uint16_t s_; __asm__ volatile("mov %%" #reg ", %0" : "=r"(s_)); s_; })

struct dtr {
  uint16_t lim;
  uint64_t base;
} __attribute__((packed));

/* 0 ok; 1 falhou (CF ou ZF) */
static inline int vmxon_(uint64_t pa) {
  uint8_t e;
  __asm__ volatile("vmxon %1; setna %0" : "=q"(e) : "m"(pa) : "cc", "memory");
  return e;
}
static inline int vmclear_(uint64_t pa) {
  uint8_t e;
  __asm__ volatile("vmclear %1; setna %0" : "=q"(e) : "m"(pa) : "cc", "memory");
  return e;
}
static inline int vmptrld_(uint64_t pa) {
  uint8_t e;
  __asm__ volatile("vmptrld %1; setna %0" : "=q"(e) : "m"(pa) : "cc", "memory");
  return e;
}
static inline uint64_t vmptrst_(void) {
  uint64_t pa = ~0ull;
  __asm__ volatile("vmptrst %0" : "=m"(pa) : : "memory");
  return pa;
}
static int g_vmwrite_err;
static inline void vw(uint64_t f, uint64_t v) {
  uint8_t e;
  __asm__ volatile("vmwrite %2, %1; setna %0" : "=q"(e) : "r"(f), "r"(v) : "cc", "memory");
  if (e && !g_vmwrite_err) g_vmwrite_err = (int)f | 0x10000;
}
static inline uint64_t vr(uint64_t f) {
  uint64_t v = 0;
  __asm__ volatile("vmread %1, %0" : "=r"(v) : "r"(f) : "cc");
  return v;
}
static inline void invept_(uint64_t type, uint64_t eptp) {
  uint64_t d[2] = {eptp, 0};
  __asm__ volatile("invept %0, %1" : : "m"(d), "r"(type) : "cc", "memory");
}
static inline void invvpid_(uint64_t type, uint16_t vpid) {
  uint64_t d[2] = {vpid, 0};
  __asm__ volatile("invvpid %0, %1" : : "m"(d), "r"(type) : "cc", "memory");
}

/* ---------------- estado ---------------- */
static struct {
  uint32_t rev;          /* identificador do VMCS (IA32_VMX_BASIC) */
  int true_ctl;
  uint64_t ept_cap;
  uint64_t cr0_f0, cr0_f1, cr4_f0, cr4_f1;
  uint64_t cr0_mask, cr4_mask;
  uint32_t pin, proc, proc2, exitc, entryc;
  int vpid, rdtscp, invpcid, unrestricted;
  uint8_t *vmxon, *vmcs, *iobm, *msrbm;
  uint64_t eptp;
  uint64_t cr8;          /* o TPR da VM (sem APIC: so guarda) */
  uint64_t entry;
  /* GDT com TSS do host */
  uint8_t *gdt, *tss;
  struct dtr old_gdtr;
  uint16_t tr_sel;
  /* MSRs que passam direto: valor do host para devolver no fim */
  uint64_t host_msr[6];
} X;

static const uint32_t pass_msr[] = {0xC0000081u, 0xC0000082u, 0xC0000083u, 0xC0000084u,
                                    0xC0000102u, 0xC0000103u};

/* Memoria que sobrevive ao processo (ver o topo); kernel antigo: k_hmalloc. */
static void* (*p_hmalloc_shared)(uint64_t, uint64_t);
static void (*p_hfree_shared)(void*);
static void* shared_page(void) {
  void* p;
  if (!p_hmalloc_shared) {
    p_hmalloc_shared = (void* (*)(uint64_t, uint64_t))k_dl_sym(0, "k_hmalloc_shared", 0);
    p_hfree_shared = (void (*)(void*))k_dl_sym(0, "k_hfree_shared", 0);
    if (!p_hmalloc_shared || !p_hfree_shared) p_hmalloc_shared = 0, p_hfree_shared = 0;
  }
  if (!p_hmalloc_shared) return halloc(4096, 4096);
  p = p_hmalloc_shared(4096, 4096);
  if (p) memset(p, 0, 4096);
  return p;
}
static void shared_free(void* p) {
  if (p && p_hfree_shared) p_hfree_shared(p);
}

/* allowed-0 (baixo) e allowed-1 (alto) do MSR de capacidade */
static int ctl_adjust(uint32_t msr, uint32_t want, uint32_t need, uint32_t* out) {
  uint64_t v = rdmsr_(msr);
  uint32_t r = (want | (uint32_t)v) & (uint32_t)(v >> 32);
  *out = r;
  return (r & need) == need ? 0 : -1;
}

/* ---------------- checagem ---------------- */
int vmx_check(char* why, int max) {
  uint64_t fc = rdmsr_(MSR_FEATURE_CONTROL), basic, proc, proc2;
  if ((fc & 1) && !(fc & 4)) {
    snprintf(why, (size_t)max, "Intel VT-x desligado no BIOS (Intel Virtualization Technology)");
    return -1;
  }
  basic = rdmsr_(MSR_VMX_BASIC);
  if (((basic >> 50) & 0xF) != 6) {
    snprintf(why, (size_t)max, "VT-x: o VMCS nao aceita memoria write-back");
    return -1;
  }
  proc = rdmsr_(MSR_VMX_PROC);
  if (!((proc >> 32) & P_SECONDARY)) {
    snprintf(why, (size_t)max, "VT-x sem controles secundarios (CPU antiga demais)");
    return -1;
  }
  proc2 = rdmsr_(MSR_VMX_PROC2);
  if (!((proc2 >> 32) & P2_EPT)) {
    snprintf(why, (size_t)max, "VT-x sem EPT (paginacao aninhada)");
    return -1;
  }
  X.ept_cap = rdmsr_(MSR_VMX_EPT_VPID);
  if (!(X.ept_cap & (1ull << 6)) || !(X.ept_cap & (1ull << 14)) || !(X.ept_cap & (1ull << 16))) {
    snprintf(why, (size_t)max, "VT-x: a EPT nao tem 4 niveis, write-back ou paginas de 2 MB");
    return -1;
  }
  return 0;
}

/* ---------------- EPT ---------------- */
/* Igual ao NPT do vmm.c: so a RAM, em paginas de 2 MB write-back. */
static uint64_t build_ept(struct vm* vm) {
  uint64_t* pml4 = (uint64_t*)halloc(4096, 4096);
  uint64_t* pdpt = (uint64_t*)halloc(4096, 4096);
  uint64_t off;
  if (!pml4 || !pdpt) return 0;
  pml4[0] = (uint64_t)(uintptr_t)pdpt | 7;
  for (off = 0; off < vm->ram_size; off += 0x200000) {
    uint64_t gpa = off < VM_LOW_TOP ? off : off + (VM_HI_BASE - VM_LOW_TOP);
    uint32_t i = (uint32_t)(gpa >> 30), j = (uint32_t)((gpa >> 21) & 511);
    uint64_t* pd;
    if (!(pdpt[i] & 7)) {
      pd = (uint64_t*)halloc(4096, 4096);
      if (!pd) return 0;
      pdpt[i] = (uint64_t)(uintptr_t)pd | 7;
    }
    pd = (uint64_t*)(uintptr_t)(pdpt[i] & ~0xFFFull);
    pd[j] = ((uint64_t)(uintptr_t)vm->chunk[off >> vm->ch_shift] + (off & ((1ull << vm->ch_shift) - 1))) |
            7 | (6u << 3) | 0x80; /* RWX, WB, 2 MB */
  }
  return (uint64_t)(uintptr_t)pml4 | (3u << 3) | 6; /* 4 niveis, WB */
}

static void msrbm_pass(uint8_t* bm, uint32_t m) {
  uint32_t base;
  if (m < 0x2000) base = 0;
  else if (m >= 0xC0000000u && m < 0xC0002000u) base = 1024, m -= 0xC0000000u;
  else return;
  bm[base + m / 8] &= (uint8_t)~(1u << (m % 8));        /* leitura */
  bm[2048 + base + m / 8] &= (uint8_t)~(1u << (m % 8)); /* escrita */
}

/* ---------------- host: GDT com TSS ---------------- */
static int host_tss_install(void) {
  struct dtr g, n;
  uint32_t off;
  uint64_t b, lo, hi;
  __asm__ volatile("sgdt %0" : "=m"(g));
  X.old_gdtr = g;
  if (!X.gdt) {
    X.gdt = (uint8_t*)halloc(65536 + 4096, 4096);
    X.tss = (uint8_t*)halloc(4096, 4096);
    if (!X.gdt || !X.tss) return -1;
  }
  memcpy(X.gdt, (const void*)(uintptr_t)g.base, (size_t)g.lim + 1);
  off = ((uint32_t)g.lim + 1 + 7) & ~7u;
  {
    /* Kernel com TSS (idt.c, tss_init): as pilhas IST do #DF e do #MC desta
     * CPU (a VM fica presa a ela) vem junto. Sem isto, depois da VM o TR e o
     * deste TSS, com IST 0: um #DF iria para a pilha 0 (triple fault). */
    uint16_t tr = 0;
    __asm__ volatile("str %0" : "=r"(tr));
    if (tr >= 8 && (uint32_t)tr + 15u <= (uint32_t)g.lim) {
      const uint8_t* d = (const uint8_t*)(uintptr_t)g.base + tr;
      uint64_t dl = *(const uint64_t*)d, dh = *(const uint64_t*)(d + 8);
      uint64_t tb = ((dl >> 16) & 0xFFFFFFull) | (((dl >> 56) & 0xFFull) << 24) | (dh << 32);
      memcpy(X.tss, (const void*)(uintptr_t)tb, 0x68);
    }
  }
  *(uint16_t*)(X.tss + 0x66) = 0x68; /* sem mapa de I/O */
  b = (uint64_t)(uintptr_t)X.tss;
  lo = 0x67 | ((b & 0xFFFFFFull) << 16) | (0x89ull << 40) | (((b >> 24) & 0xFF) << 56);
  hi = b >> 32;
  memcpy(X.gdt + off, &lo, 8);
  memcpy(X.gdt + off + 8, &hi, 8);
  n.lim = (uint16_t)(off + 15);
  n.base = (uint64_t)(uintptr_t)X.gdt;
  __asm__ volatile("lgdt %0" : : "m"(n) : "memory");
  X.tr_sel = (uint16_t)off;
  __asm__ volatile("ltr %0" : : "r"(X.tr_sel) : "memory");
  return 0;
}

static void host_tss_remove(void) {
  __asm__ volatile("lgdt %0" : : "m"(X.old_gdtr) : "memory");
}

/* ---------------- VMCS ---------------- */
static void vmcs_host(void) {
  struct dtr i;
  __asm__ volatile("sidt %0" : "=m"(i));
  vw(H_CR0, rd_cr0());
  vw(H_CR3, rd_cr3());
  vw(H_CR4, rd_cr4());
  vw(H_CS_SEL, SEL(cs) & 0xF8);
  vw(H_SS_SEL, SEL(ss) & 0xF8);
  vw(H_DS_SEL, SEL(ds) & 0xF8);
  vw(H_ES_SEL, SEL(es) & 0xF8);
  vw(H_FS_SEL, SEL(fs) & 0xF8);
  vw(H_GS_SEL, SEL(gs) & 0xF8);
  vw(H_TR_SEL, X.tr_sel);
  vw(H_FS_BASE, rdmsr_(0xC0000100u));
  vw(H_GS_BASE, rdmsr_(0xC0000101u));
  vw(H_TR_BASE, (uint64_t)(uintptr_t)X.tss);
  vw(H_GDTR_BASE, (uint64_t)(uintptr_t)X.gdt);
  vw(H_IDTR_BASE, i.base);
  vw(H_SYSENTER_CS, rdmsr_(0x174));
  vw(H_SYSENTER_ESP, rdmsr_(0x175));
  vw(H_SYSENTER_EIP, rdmsr_(0x176));
  vw(H_EFER, rdmsr_(MSR_EFER));
  vw(H_PAT, rdmsr_(MSR_PAT));
}

static void seg(uint32_t sel_f, uint16_t sel, uint32_t lim, uint32_t ar, uint64_t base) {
  /* seletor 0x08xx; limite 0x48xx; AR 0x48xx+0x14; base 0x68xx+6 */
  uint32_t k = (sel_f - G_ES_SEL) / 2;
  vw(sel_f, sel);
  vw(G_ES_LIM + 2 * k, lim);
  vw(G_ES_AR + 2 * k, ar);
  vw(G_ES_BASE + 2 * k, base);
}

static void vmcs_guest(struct vm* vm) {
  uint64_t cr0 = 0x80000031ull, cr4 = 0x20;
  seg(G_CS_SEL, 0x10, 0xFFFFFFFF, 0xA09B, 0);
  seg(G_DS_SEL, 0x18, 0xFFFFFFFF, 0xC093, 0);
  seg(G_ES_SEL, 0x18, 0xFFFFFFFF, 0xC093, 0);
  seg(G_SS_SEL, 0x18, 0xFFFFFFFF, 0xC093, 0);
  seg(G_FS_SEL, 0x18, 0xFFFFFFFF, 0xC093, 0);
  seg(G_GS_SEL, 0x18, 0xFFFFFFFF, 0xC093, 0);
  seg(G_LDTR_SEL, 0, 0, 0x10000, 0); /* inutilizavel */
  seg(G_TR_SEL, 0, 0x67, 0x8B, 0);   /* TSS de 64 bits ocupado */
  vw(G_GDTR_BASE, G_GDT);
  vw(G_GDTR_LIM, 0x1F);
  vw(G_IDTR_BASE, 0);
  vw(G_IDTR_LIM, 0);
  vw(F_CR0_SHADOW, cr0);
  vw(F_CR4_SHADOW, cr4);
  vw(G_CR0, (cr0 | X.cr0_f0) & X.cr0_f1);
  vw(G_CR4, (cr4 | X.cr4_f0) & X.cr4_f1);
  vw(G_CR3, G_PML4);
  vw(G_DR7, 0x400);
  vw(G_RSP, G_STACK);
  vw(G_RIP, X.entry);
  vw(G_RFLAGS, 2);
  vw(G_EFER, EFER_LME | EFER_LMA);
  vw(G_PAT, 0x0007040600070406ull);
  vw(G_DEBUGCTL, 0);
  vw(G_SYSENTER_CS, 0);
  vw(G_SYSENTER_ESP, 0);
  vw(G_SYSENTER_EIP, 0);
  vw(G_INTR_STATE, 0);
  vw(G_ACTIVITY, 0);
  vw(G_PENDING_DBG, 0);
  vw(G_LINK, ~0ull);
  vm->regs.gpr[4] = G_STACK;
  vm->regs.gpr[6] = G_BOOTP; /* rsi = boot_params */
}

static void vmcs_controls(void) {
  vw(F_PIN, X.pin);
  vw(F_PROC, X.proc);
  vw(F_PROC2, X.proc2);
  vw(F_EXIT, X.exitc);
  vw(F_ENTRY, X.entryc);
  vw(F_EXC_BITMAP, 0);
  vw(F_PF_MASK, 0);
  vw(F_PF_MATCH, 0);
  vw(F_CR3_COUNT, 0);
  vw(F_EXIT_MSR_ST, 0);
  vw(F_EXIT_MSR_LD, 0);
  vw(F_ENTRY_MSR_LD, 0);
  vw(F_ENTRY_INTR, 0);
  vw(F_TSC_OFFSET, 0);
  vw(F_IOBM_A, (uint64_t)(uintptr_t)X.iobm);
  vw(F_IOBM_B, (uint64_t)(uintptr_t)X.iobm + 4096);
  vw(F_MSRBM, (uint64_t)(uintptr_t)X.msrbm);
  vw(F_EPTP, X.eptp);
  if (X.vpid) vw(F_VPID, 1);
  vw(F_CR0_MASK, X.cr0_mask);
  vw(F_CR4_MASK, X.cr4_mask);
}

/* Controles possiveis nesta CPU. 0 ok. */
static int pick_controls(char* why, int max) {
  uint64_t basic = rdmsr_(MSR_VMX_BASIC);
  uint32_t want;
  X.rev = (uint32_t)basic & 0x7FFFFFFFu;
  X.true_ctl = (basic >> 55) & 1;
  if (ctl_adjust(X.true_ctl ? MSR_VMX_TRUE_PIN : MSR_VMX_PIN, PIN_EXTINT | PIN_NMI,
                 PIN_EXTINT | PIN_NMI, &X.pin)) {
    snprintf(why, (size_t)max, "VT-x: sem saida por interrupcao externa/NMI");
    return -1;
  }
  want = P_HLT | P_MWAIT | P_MONITOR | P_IOBM | P_MSRBM | P_SECONDARY | P_CR8_LOAD | P_CR8_STORE;
  if (ctl_adjust(X.true_ctl ? MSR_VMX_TRUE_PROC : MSR_VMX_PROC, want, want, &X.proc)) {
    snprintf(why, (size_t)max, "VT-x: controles primarios insuficientes");
    return -1;
  }
  if (ctl_adjust(MSR_VMX_PROC2, P2_EPT | P2_RDTSCP | P2_VPID | P2_UNRESTRICTED | P2_INVPCID, P2_EPT,
                 &X.proc2)) {
    snprintf(why, (size_t)max, "VT-x sem EPT");
    return -1;
  }
  /* VPID so com INVVPID (uma VM nova nao pode herdar traducoes da antiga) e
   * sem saida em CR3 (o mov para CR3 emulado nao esvaziaria a TLB da VPID) */
  if ((X.proc2 & P2_VPID) && (!(X.ept_cap & (1ull << 32)) || !(X.ept_cap & ((1ull << 41) | (1ull << 42))) ||
                              (X.proc & (P_CR3_LOAD | P_CR3_STORE))))
    X.proc2 &= ~P2_VPID;
  X.vpid = (X.proc2 & P2_VPID) != 0;
  X.rdtscp = (X.proc2 & P2_RDTSCP) != 0;
  X.invpcid = (X.proc2 & P2_INVPCID) != 0;
  X.unrestricted = (X.proc2 & P2_UNRESTRICTED) != 0;
  want = X_SAVE_DBG | X_HOST64 | X_SAVE_PAT | X_LOAD_PAT | X_SAVE_EFER | X_LOAD_EFER;
  if (ctl_adjust(X.true_ctl ? MSR_VMX_TRUE_EXIT : MSR_VMX_EXIT, want,
                 X_HOST64 | X_SAVE_PAT | X_LOAD_PAT | X_SAVE_EFER | X_LOAD_EFER, &X.exitc)) {
    snprintf(why, (size_t)max, "VT-x: sem troca de EFER/PAT na saida");
    return -1;
  }
  want = E_LOAD_DBG | E_IA32E | E_LOAD_PAT | E_LOAD_EFER;
  if (ctl_adjust(X.true_ctl ? MSR_VMX_TRUE_ENTRY : MSR_VMX_ENTRY, want, E_IA32E | E_LOAD_PAT | E_LOAD_EFER,
                 &X.entryc)) {
    snprintf(why, (size_t)max, "VT-x: sem troca de EFER/PAT na entrada");
    return -1;
  }
  X.cr0_f0 = rdmsr_(MSR_VMX_CR0_F0);
  X.cr0_f1 = rdmsr_(MSR_VMX_CR0_F1);
  X.cr4_f0 = rdmsr_(MSR_VMX_CR4_F0);
  X.cr4_f1 = rdmsr_(MSR_VMX_CR4_F1);
  if (X.unrestricted) X.cr0_f0 &= ~(CR0_PE | CR0_PG);
  /* bits que o VMX prende: a VM ve a sombra, mexer neles sai para ca */
  X.cr0_mask = X.cr0_f0 | ~X.cr0_f1;
  X.cr4_mask = X.cr4_f0 | ~X.cr4_f1;
  return 0;
}

/* Batimento da VM desta CPU no ambiente (WSLVMX<cpu> = k_ms): sobrevive ao
 * processo, como o VMXON. 0 apaga. */
static void vmx_beat(int cpu, unsigned ms) {
  char n[16], v[16];
  snprintf(n, sizeof n, "WSLVMX%d", cpu);
  snprintf(v, sizeof v, "%u", ms);
  k_setenv(n, ms ? v : "");
}
static int vmx_beat_alive(int cpu) {
  char n[16], v[16];
  snprintf(n, sizeof n, "WSLVMX%d", cpu);
  if (k_getenv(n, v, (int)sizeof v) <= 0 || !v[0]) return 0;
  return k_ms() - (unsigned)strtoul(v, 0, 10) < 5000u;
}

/* Liga o VMX nesta CPU e carrega o VMCS da VM. 0 ok. */
static int vmx_cpu_on(struct vm* vm, char* why, int max) {
  uint64_t fc = rdmsr_(MSR_FEATURE_CONTROL), cr4, cr0;
  int was_on;
  unsigned i;
  if (!(fc & 1)) wrmsr_(MSR_FEATURE_CONTROL, fc | 1 | 4); /* BIOS deixou destravado */
  cr0 = rd_cr0();
  if ((cr0 | rdmsr_(MSR_VMX_CR0_F0)) != cr0) wr_cr0(cr0 | rdmsr_(MSR_VMX_CR0_F0));
  cr4 = rd_cr4();
  was_on = (cr4 & CR4_VMXE) != 0;
  wr_cr4(cr4 | CR4_VMXE | rdmsr_(MSR_VMX_CR4_F0));
  X.vmxon = (uint8_t*)shared_page();
  if (!X.vmxon) {
    snprintf(why, (size_t)max, "sem memoria para o VMXON");
    return -1;
  }
  *(uint32_t*)X.vmxon = X.rev;
  if (vmxon_((uint64_t)(uintptr_t)X.vmxon)) {
    /* was_on: um WSL.EXE anterior ja ligou o VMX nesta CPU (com a pagina dele) */
    shared_free(X.vmxon);
    X.vmxon = 0;
    if (!was_on) {
      snprintf(why, (size_t)max, "VMXON falhou");
      return -1;
    }
  }
  /* Outra VM viva nesta CPU (o servico do SET WSL=1 e um WSL run, as duas na
   * ultima CPU): o SODOS troca de thread entre o VMPTRLD e a entrada, e uma
   * gravava o estado dela no VMCS da outra (double fault no Linux com o RSP
   * do host; no i7-13620H travou o sistema). O fim normal faz VMCLEAR e a CPU
   * fica sem VMCS corrente; com um VMCS corrente, o batimento diz se a VM
   * dona ainda roda ou se morreu sem VMCLEAR (encerrada no TOP). */
  if (was_on && vmptrst_() != ~0ull && vmx_beat_alive(k_thread_cpu())) {
    snprintf(why, (size_t)max, "outra VM roda nesta CPU (WSL restart, ou Ctrl+] nela)");
    return -1;
  }
  if (host_tss_install()) {
    snprintf(why, (size_t)max, "sem memoria para a GDT do host");
    return -1;
  }
  *(uint32_t*)X.vmcs = X.rev;
  if (vmclear_((uint64_t)(uintptr_t)X.vmcs) || vmptrld_((uint64_t)(uintptr_t)X.vmcs)) {
    host_tss_remove();
    snprintf(why, (size_t)max, "VMCLEAR/VMPTRLD falhou");
    return -1;
  }
  /* traducoes que uma VM anterior possa ter deixado */
  if (X.ept_cap & (1ull << 20)) {
    if (X.ept_cap & (1ull << 26)) invept_(2, 0);
    else if (X.ept_cap & (1ull << 25)) invept_(1, X.eptp);
  }
  if (X.vpid) {
    if (X.ept_cap & (1ull << 42)) invvpid_(2, 0);
    else invvpid_(1, 1);
  }
  for (i = 0; i < sizeof pass_msr / sizeof pass_msr[0]; i++)
    if (pass_msr[i] != 0xC0000103u || X.rdtscp) X.host_msr[i] = rdmsr_(pass_msr[i]);
  g_vmwrite_err = 0;
  vmcs_controls();
  vmcs_host();
  vmcs_guest(vm);
  if (g_vmwrite_err) {
    snprintf(why, (size_t)max, "VMWRITE recusado no campo %x", g_vmwrite_err & 0xFFFF);
    host_tss_remove();
    return -1;
  }
  return 0;
}

static void vmx_cpu_off(void) {
  unsigned i;
  for (i = 0; i < sizeof pass_msr / sizeof pass_msr[0]; i++)
    if (pass_msr[i] != 0xC0000103u || X.rdtscp) wrmsr_(pass_msr[i], X.host_msr[i]);
  vmclear_((uint64_t)(uintptr_t)X.vmcs);
  host_tss_remove();
  shared_free(X.vmcs);
  X.vmcs = 0;
}

/* ---------------- eventos ---------------- */
static void inject_exc(int vec, int has_err, uint32_t err) {
  vw(F_ENTRY_INTR, (uint32_t)vec | (3u << 8) | (has_err ? 1u << 11 : 0) | (1u << 31));
  if (has_err) vw(F_ENTRY_ERR, err);
}

static void skip_insn(void) {
  uint64_t st = vr(G_INTR_STATE);
  vw(G_RIP, vr(G_RIP) + vr(F_EXIT_LEN));
  if (st & 3) vw(G_INTR_STATE, st & ~3ull); /* sem bloqueio de STI/MOV SS depois */
}

static void set_intwin(int on) {
  uint32_t p = on ? (X.proc | P_INTWIN) : (X.proc & ~P_INTWIN);
  if (p != X.proc) {
    X.proc = p;
    vw(F_PROC, p);
  }
}

static void prepare_irq(struct vm* vm) {
  int vec;
  if (vr(F_ENTRY_INTR) & (1u << 31)) return; /* ja vai algo (reentrega ou excecao) */
  vec = pic_pending_vector(vm);
  if (vec < 0) {
    set_intwin(0);
    return;
  }
  if ((vr(G_RFLAGS) & (1u << 9)) && !(vr(G_INTR_STATE) & 3)) {
    vw(F_ENTRY_INTR, (uint32_t)vec | (1u << 31));
    pic_ack(vm, vec);
    set_intwin(0);
    return;
  }
  set_intwin(1);
}

/* evento que a saida interrompeu (entrega pela IDT da VM): entrega de novo */
static void redeliver(void) {
  uint32_t idt = (uint32_t)vr(F_IDT_INFO), type;
  if (!(idt & (1u << 31))) return;
  type = (idt >> 8) & 7;
  vw(F_ENTRY_INTR, idt & ~(1u << 12));
  if (idt & (1u << 11)) vw(F_ENTRY_ERR, vr(F_IDT_ERR));
  if (type == 4 || type == 5 || type == 6) vw(F_ENTRY_LEN, vr(F_EXIT_LEN));
}

/* ---------------- CR0/CR4/CR8 ---------------- */
static void set_cr0(uint64_t v) {
  uint64_t old = vr(F_CR0_SHADOW), efer;
  vw(F_CR0_SHADOW, v);
  vw(G_CR0, (v | X.cr0_f0) & X.cr0_f1);
  if ((v ^ old) & CR0_PG) {
    efer = vr(G_EFER);
    if ((v & CR0_PG) && (efer & EFER_LME)) {
      efer |= EFER_LMA;
      X.entryc |= E_IA32E;
    } else if (!(v & CR0_PG)) {
      efer &= ~EFER_LMA;
      X.entryc &= ~E_IA32E;
    }
    vw(G_EFER, efer);
    vw(F_ENTRY, X.entryc);
  }
}

static void set_cr4(uint64_t v) {
  vw(F_CR4_SHADOW, v);
  vw(G_CR4, (v | X.cr4_f0) & X.cr4_f1);
}

static void handle_cr(struct vm* vm) {
  uint64_t q = vr(F_QUAL), v;
  int cr = (int)(q & 15), type = (int)((q >> 4) & 3), reg = (int)((q >> 8) & 15);
  switch (type) {
  case 0: /* mov para CR */
    v = vm->regs.gpr[reg];
    if (cr == 0) set_cr0(v);
    else if (cr == 3) vw(G_CR3, v);
    else if (cr == 4) set_cr4(v);
    else if (cr == 8) X.cr8 = v & 15;
    break;
  case 1: /* mov de CR */
    v = cr == 3 ? vr(G_CR3) : cr == 8 ? X.cr8 : 0;
    vm->regs.gpr[reg] = v;
    break;
  case 2: /* clts */
    vw(F_CR0_SHADOW, vr(F_CR0_SHADOW) & ~CR0_TS);
    vw(G_CR0, vr(G_CR0) & ~CR0_TS);
    break;
  case 3: { /* lmsw: so os 4 bits de baixo, sem desligar PE */
    uint64_t src = (q >> 16) & 0xF, old = vr(F_CR0_SHADOW);
    set_cr0((old & ~0xEull) | (src & 0xF) | (old & CR0_PE));
    break;
  }
  }
  skip_insn();
}

/* ---------------- MSR ---------------- */
static uint64_t msr_read(uint32_t m) {
  switch (m) {
  case MSR_EFER: return vr(G_EFER);
  case MSR_PAT: return vr(G_PAT);
  case 0x174: return vr(G_SYSENTER_CS);
  case 0x175: return vr(G_SYSENTER_ESP);
  case 0x176: return vr(G_SYSENTER_EIP);
  case 0xC0000100u: return vr(G_FS_BASE);
  case 0xC0000101u: return vr(G_GS_BASE);
  }
  return msr_tab_read(m);
}

static void msr_write(uint32_t m, uint64_t v) {
  switch (m) {
  case MSR_EFER:
    vw(G_EFER, (v & ~EFER_LMA) | (vr(G_EFER) & EFER_LMA));
    return;
  case MSR_PAT: vw(G_PAT, v); return;
  case 0x174: vw(G_SYSENTER_CS, v); return;
  case 0x175: vw(G_SYSENTER_ESP, v); return;
  case 0x176: vw(G_SYSENTER_EIP, v); return;
  case 0xC0000100u: vw(G_FS_BASE, v); return;
  case 0xC0000101u: vw(G_GS_BASE, v); return;
  }
  msr_tab_write(m, v);
}

/* ---------------- laco da VM ---------------- */
static int handle_ept(struct vm* vm) {
  uint64_t gpa = vr(F_GPA), rip = vr(G_RIP);
  uint8_t ib[16];
  int n;
  if (gpa_off(vm, gpa) != ~0ull) {
    vm_log(vm, "WSL: EPT violation dentro da RAM em %llx (qual %llx)\n", (unsigned long long)gpa,
           (unsigned long long)vr(F_QUAL));
    return -1;
  }
  memset(ib, 0, sizeof ib);
  n = fetch_guest(vm, vr(G_CR0), vr(G_CR3), rip + vr(G_CS_BASE), ib);
  n = mmio_emulate(vm, &vm->regs, 0, 0, gpa, ib, n, rip);
  if (n < 0) return -1;
  vw(G_RIP, rip + (uint64_t)n);
  return 0;
}

static void stop(struct vm* vm, int code, const char* fmt, unsigned long long a, unsigned long long b,
                 unsigned long long c) {
  snprintf(vm->stop_why, sizeof vm->stop_why, fmt, a, b, c);
  vm->exit_code = code;
  vm->stop = 1;
}

static int vmx_thread(void* arg) {
  struct run_ctx* rc = (struct run_ctx*)arg;
  struct vm* vm = rc->vm;
  int cpu = k_thread_cpu(), halted = 0;
  unsigned t0 = k_ms();
  uint64_t nexits = 0, vmcs_pa = (uint64_t)(uintptr_t)X.vmcs;
  uint32_t nr[64];
  unsigned td = k_ms(), tb = 0;
  char why[96];
  memset(nr, 0, sizeof nr);
  if (vmx_cpu_on(vm, why, sizeof why)) {
    snprintf(vm->stop_why, sizeof vm->stop_why, "%s (CPU %d)", why, cpu);
    vm->exit_code = 1;
    vm->stop = 1;
    return 0;
  }
  while (!vm->stop) {
    uint32_t reason;
    uint64_t host_dr7;
    int enter_rc;
    if (k_thread_cpu() != cpu) {
      stop(vm, 1, "a thread da VM mudou de CPU (%llu -> %llu)", (unsigned long long)cpu,
           (unsigned long long)k_thread_cpu(), 0);
      break;
    }
    if (vmptrst_() != vmcs_pa) vmptrld_(vmcs_pa); /* outro WSL.EXE usou esta CPU */
    if (k_ms() - tb >= 1000u) vmx_beat(cpu, tb = k_ms() | 1u); /* viva (vmx_cpu_on de outra VM) */
    if (rc->cfg->timeout_s && k_ms() - t0 > rc->cfg->timeout_s * 1000u) {
      stop(vm, 0, "tempo limite (%llu s)", rc->cfg->timeout_s, 0, 0);
      break;
    }
    dev_poll(vm, rdtsc_());
    if (vm->verbose && k_ms() - td >= 2000) {
      /* -v: o que a VM fez nos ultimos 2 s */
      char b[200];
      int k, o = 0;
      td = k_ms();
      for (k = 0; k < 64; k++)
        if (nr[k] && o < (int)sizeof b - 16) o += snprintf(b + o, sizeof b - (size_t)o, " %d:%u", k, nr[k]);
      b[o] = 0;
      vm_log(vm, "WSL: vmx rip %llx if %d hlt %d irq %d rx %u st %llx proc %x |%s\n",
             (unsigned long long)vr(G_RIP), (int)((vr(G_RFLAGS) >> 9) & 1), halted, pic_pending_vector(vm),
             vm->rx_head - vm->rx_tail, (unsigned long long)vr(G_INTR_STATE), X.proc, b);
      memset(nr, 0, sizeof nr);
    }
    if (halted) {
      if (!(vr(G_RFLAGS) & (1u << 9))) {
        stop(vm, 0, "a VM parou (hlt com interrupcoes desligadas)", 0, 0, 0);
        break;
      }
      if (pic_pending_vector(vm) < 0) {
        uint64_t now = rdtsc_(), next = dev_next_event(vm), q = vm->tsc_hz / 4000;
        if (next > now + q) k_futex_wait(&g_wake, 0, 1);
        else __asm__ volatile("pause");
        continue;
      }
      halted = 0;
    }
    prepare_irq(vm);
    vw(G_RSP, vm->regs.gpr[4]);
    /* a saida da VM poe DR7 = 0x400: a vigia das portas do 8259 que o kernel
     * arma nesta CPU (isr_watch_pic) sumia justo enquanto o VMM roda */
    __asm__ volatile("mov %%dr7, %0" : "=r"(host_dr7));
    enter_rc = vmx_enter(&vm->regs);
    __asm__ volatile("mov %0, %%dr7" : : "r"(host_dr7));
    if (enter_rc) {
      /* erro 7/8: controles ou estado do host invalidos (SDM vol. 3, 31.4) */
      snprintf(vm->stop_why, sizeof vm->stop_why, "%s falhou (erro %llu do VMX)",
               vm->regs.launched ? "VMRESUME" : "VMLAUNCH", (unsigned long long)vr(F_INSN_ERR));
      vm->exit_code = 1;
      vm->stop = 1;
      break;
    }
    vm->regs.launched = 1;
    vm->regs.gpr[4] = vr(G_RSP);
    nexits++;
    reason = (uint32_t)vr(F_EXIT_REASON);
    nr[reason & 63]++;
    if (reason & (1u << 31)) {
      stop(vm, 1, "a entrada na VM falhou (motivo %llu, qualificacao %llx)", reason & 0xFFFF, vr(F_QUAL), 0);
      break;
    }
    redeliver();
    switch (reason & 0xFFFF) {
    case R_EXC_NMI: {
      uint32_t info = (uint32_t)vr(F_EXIT_INTR);
      if (((info >> 8) & 7) == 2) __asm__ volatile("int $2"); /* NMI do host */
      else {
        stop(vm, 1, "excecao %llu na VM (rip %llx)", info & 0xFF, vr(G_RIP), 0);
      }
      break;
    }
    case R_EXTINT:
      break;
    case R_INTWIN:
      set_intwin(0);
      break;
    case R_CPUID: {
      uint32_t r[4], leaf = (uint32_t)vm->regs.gpr[0], sub = (uint32_t)vm->regs.gpr[1];
      do_cpuid(vm, &vm->regs, 0, vr(F_CR4_SHADOW), leaf, sub, r);
      if (leaf == 7 && sub == 0 && !X.invpcid) r[1] &= ~(1u << 10);
      if (leaf == 0x80000001u && !X.rdtscp) r[3] &= ~(1u << 27);
      vm->regs.gpr[0] = r[0];
      vm->regs.gpr[3] = r[1];
      vm->regs.gpr[1] = r[2];
      vm->regs.gpr[2] = r[3];
      skip_insn();
      break;
    }
    case R_HLT:
      skip_insn();
      halted = 1;
      break;
    case R_INVD:
    case R_WBINVD:
    case R_MWAIT:
    case R_MONITOR:
      skip_insn();
      break;
    case R_CR:
      handle_cr(vm);
      break;
    case R_IO: {
      uint64_t q = vr(F_QUAL);
      uint16_t port = (uint16_t)(q >> 16);
      int size = (int)(q & 7) + 1;
      if (q & 16) {
        static int warned;
        if (!warned++) vm_log(vm, "WSL: I/O de string na porta %x ignorado\n", port);
      } else if (q & 8) {
        uint32_t v = dev_in(vm, port, size);
        if (size == 4) vm->regs.gpr[0] = v;
        else reg_set_sized(&vm->regs, 0, size, 0, v);
      } else {
        uint32_t v = (uint32_t)vm->regs.gpr[0];
        if (size == 1) v &= 0xFF;
        else if (size == 2) v &= 0xFFFF;
        dev_out(vm, port, size, v);
      }
      skip_insn();
      break;
    }
    case R_RDMSR: {
      uint64_t v = msr_read((uint32_t)vm->regs.gpr[1]);
      vm->regs.gpr[0] = v & 0xFFFFFFFFull;
      vm->regs.gpr[2] = v >> 32;
      skip_insn();
      break;
    }
    case R_WRMSR:
      msr_write((uint32_t)vm->regs.gpr[1], (vm->regs.gpr[0] & 0xFFFFFFFFull) | (vm->regs.gpr[2] << 32));
      skip_insn();
      break;
    case R_XSETBV: {
      uint64_t v = (vm->regs.gpr[0] & 0xFFFFFFFFull) | (vm->regs.gpr[2] << 32);
      if ((uint32_t)vm->regs.gpr[1] != 0 || !(v & 1) || (v & ~g_host_xcr0) || ((v & 4) && !(v & 2))) {
        inject_exc(13, 1, 0);
      } else {
        vm->regs.guest_xcr0 = v;
        skip_insn();
      }
      break;
    }
    case R_EPT_VIOL:
      if (handle_ept(vm))
        stop(vm, 1, "acesso a memoria nao tratado em %llx", vr(F_GPA), 0, 0);
      break;
    case R_EPT_MISC:
      stop(vm, 1, "EPT mal configurada em %llx", vr(F_GPA), 0, 0);
      break;
    case R_GETSEC:
    case R_VMCALL: case 19: case 20: case 21: case 22: case 23: case 24: case 25:
    case R_VMXOFF: case R_VMXON: case R_INVEPT: case R_INVVPID: case R_VMFUNC:
      inject_exc(6, 0, 0); /* #UD: sem VMX aninhado */
      break;
    case R_TRIPLE:
      stop(vm, 0, "a VM reiniciou (triple fault, rip %llx)", vr(G_RIP), 0, 0);
      break;
    default:
      stop(vm, 1, "saida %llu inesperada (qualificacao %llx, rip %llx)", reason & 0xFFFF, vr(F_QUAL),
           vr(G_RIP));
    }
  }
  vmx_cpu_off();
  vmx_beat(cpu, 0);
  if (vm->verbose) vm_log(vm, "WSL: %llu saidas da VM\n", (unsigned long long)nexits);
  return 0;
}

int vmx_run(struct vm* vm, const vmm_config* cfg, uint64_t entry) {
  char why[96];
  unsigned i;
  if (pick_controls(why, sizeof why)) {
    printf("WSL: %s\n", why);
    return 1;
  }
  X.entry = entry;
  X.vmcs = (uint8_t*)shared_page();
  X.iobm = (uint8_t*)halloc(8192, 4096);
  X.msrbm = (uint8_t*)halloc(4096, 4096);
  if (!X.vmcs || !X.iobm || !X.msrbm) {
    printf("WSL: sem memoria para o VMCS\n");
    return 1;
  }
  X.eptp = build_ept(vm);
  if (!X.eptp) {
    printf("WSL: sem memoria para a EPT\n");
    return 1;
  }
  memset(X.iobm, 0xFF, 8192);
  memset(X.msrbm, 0xFF, 4096);
  for (i = 0; i < sizeof pass_msr / sizeof pass_msr[0]; i++)
    if (pass_msr[i] != 0xC0000103u || X.rdtscp) msrbm_pass(X.msrbm, pass_msr[i]);
  vm_log(vm, "WSL: Intel VT-x ok (EPT%s%s), TSC %llu MHz, %s\n", X.vpid ? ", VPID" : "",
         X.unrestricted ? ", unrestricted" : "", (unsigned long long)(vm->tsc_hz / 1000000),
         g_use_xsave ? "XSAVE" : "FXSAVE");
  return vmm_start(vm, cfg, vmx_thread, 1, 0);
}
