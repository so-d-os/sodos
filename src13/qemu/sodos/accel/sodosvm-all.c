/*
 * sodosvm-all.c - acelerador AMD-V (SVM) do SODOS para o QEMU: o papel do
 * KVM, sem kernel no meio. O SODOS roda tudo em ring 0 com a memoria em
 * identidade, entao a thread da vCPU executa o VMRUN ela mesma (como o
 * WSL.EXE, src13/wsl/vmm) e o endereco do host de um bloco de RAM do QEMU e o
 * endereco fisico que vai na paginacao aninhada (NPT).
 *
 * Molde: o acelerador NVMM do QEMU (target/i386/nvmm). O APIC, o IOAPIC, o
 * 8259 e todos os dispositivos sao os do QEMU (userspace); o acelerador so
 * roda a vCPU, injeta interrupcoes pelo EVENTINJ e trata as saidas:
 *   - IOIO: porta de I/O pelo address_space_io (string/rep pelo emulador);
 *   - NPF: acesso fora da RAM (MMIO) ou escrita em ROM, pelo emulador x86
 *     (target/i386/emulate, copiado do QEMU 11.1);
 *   - CPUID: o do host, filtrado (como o do WSL), com a topologia do QEMU;
 *   - MSR, HLT, XSETBV, SHUTDOWN.
 *
 * Cada vCPU e uma k_thread (modo FFTHREADS do port) presa a uma CPU do SODOS:
 * SODOSVM_CPU=n (padrao 9) e a da vCPU 0, a vCPU i fica em n-i. O servico do
 * WSL usa as ultimas CPUs (-s 6: 15 a 10). O kick e um IPI para a CPU da
 * vCPU (vetor 0xF3, o reschedule do kernel), como no WSL.
 *
 * Este arquivo e copiado pelo scripts/configure-qemu.sh para
 * vendor/qemu-*\/target/i386/sodosvm/ (patches/0004 liga no build).
 *
 * This work is licensed under the terms of the GNU GPL, version 2 or later.
 */

#include "qemu/osdep.h"
#include "cpu.h"
#include "exec/address-spaces.h"
#include "exec/ioport.h"
#include "exec/memory.h"
#include "qemu/accel.h"
#include "sysemu/accel-ops.h"
#include "sysemu/cpus.h"
#include "sysemu/runstate.h"
#include "qemu/main-loop.h"
#include "qemu/error-report.h"
#include "qemu/guest-random.h"
#include "qemu/rcu.h"
#include "qemu/timer.h"
#include "hw/boards.h"
#include "hw/i386/apic.h"
#include "emulate/x86_decode.h"
#include "emulate/x86_emu.h"
#include "emulate/x86_mmu.h"

/* ---------- API do kernel do SODOS (c_compiler/include/so.h) ---------- */
void *k_hmalloc(unsigned long long n, unsigned long long align);
void k_hfree(void *p);
int k_thread_self(void);
int k_thread_cpu(void);
int k_thread_affinity(int tid, unsigned mask);
void k_thread_yield(void);
int k_cpu_count(void);
void k_dbg(const char *s, int n);
unsigned k_ms(void);

/* ---------- VMCB (AMD APM vol. 2, apendice B) ---------- */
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
#define S_STAR 0x600
#define S_LSTAR 0x608
#define S_CSTAR 0x610
#define S_SFMASK 0x618
#define S_KGSBASE 0x620
#define S_SYSENTER_CS 0x628
#define S_SYSENTER_ESP 0x630
#define S_SYSENTER_EIP 0x638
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
#define EX_INVALID 0xFFFFFFFFFFFFFFFFull

#define HMSR_EFER 0xC0000080u
#define HMSR_VM_CR 0xC0010114u
#define HMSR_HSAVE 0xC0010117u
#define EFER_SVME (1ull << 12)

#define EVT_VALID (1ull << 31)
#define EVT_EV (1ull << 11)
#define EVT_INTR (0ull << 8)
#define EVT_NMI (2ull << 8)
#define EVT_EXC (3ull << 8)

/* ---------- estado ---------- */
/* Os mesmos deslocamentos do struct vcpu_regs do wsl/vmm/vmm.h: o
 * svm-enter.S usa eles. */
struct svm_regs {
    uint64_t gpr[16];
    uint64_t vmcb_pa;      /* +128 */
    uint64_t host_save_pa; /* +136 */
    void *guest_fpu;       /* +144 */
    void *host_fpu;        /* +152 */
    uint64_t guest_xcr0;   /* +160 */
    uint64_t host_xcr0;    /* +168 */
    uint64_t use_xsave;    /* +176 */
    uint64_t launched;     /* +184 (so o VT-x) */
    uint8_t host_gdtr[16]; /* +192 */
    uint8_t host_idtr[16]; /* +208 */
    volatile uint64_t kick; /* +224 */
    uint64_t hsave_pa;      /* +232 */
};
QEMU_BUILD_BUG_ON(offsetof(struct svm_regs, vmcb_pa) != 128);
QEMU_BUILD_BUG_ON(offsetof(struct svm_regs, use_xsave) != 176);
QEMU_BUILD_BUG_ON(offsetof(struct svm_regs, kick) != 224);
QEMU_BUILD_BUG_ON(offsetof(struct svm_regs, hsave_pa) != 232);

int sodosvm_svm_enter(struct svm_regs *r);

#define NMSR 48
struct AccelCPUState {
    struct svm_regs r;      /* primeiro (svm-enter.S) */
    uint8_t *vmcb;
    int host_cpu;           /* CPU do SODOS */
    uint32_t host_apic;     /* APIC id dela (IPI do kick) */
    volatile int in_guest;
    bool dirty;             /* o env tem o estado: vai para o VMCB antes de entrar */
    bool fpu_reset;         /* FPU/XCR0 da VM voltam ao estado inicial */
    uint8_t tpr;            /* ultimo V_TPR (CR8) visto */
    uint64_t npt_gen;
    uint64_t exits;
    uint32_t msr_id[NMSR];  /* MSRs sem efeito: a VM le o que gravou */
    uint64_t msr_val[NMSR];
    int nmsr;
    uint64_t hv_assist;     /* Hyper-V: MSR da pagina de assistencia (VP assist) */
};

#define V64(a, o) (*(volatile uint64_t *)((a)->vmcb + (o)))
#define V32(a, o) (*(volatile uint32_t *)((a)->vmcb + (o)))
#define V16(a, o) (*(volatile uint16_t *)((a)->vmcb + (o)))
#define V8(a, o) (*(volatile uint8_t *)((a)->vmcb + (o)))

static bool sodosvm_allowed;
static uint8_t *g_iopm, *g_msrpm;
static uint64_t *g_npt;             /* PML4 da NPT */
static volatile uint64_t g_npt_gen = 1;
static uint64_t g_npt_gen_begin;
static uint64_t g_host_xcr0;
static int g_use_xsave;
static int g_nrips, g_decode_assist;
static uint64_t g_tsc_offset;
static uint8_t *g_hsave[256];
static volatile uint32_t *g_hlapic;
static int g_hx2apic;
static int g_cpu_base = 9;

/* SODOSVM_STATS=1: uma linha por segundo no SERIAL.LOG com as saidas por tipo
 * (para ver onde um convidado parou). So para depurar. */
static int g_stats;
/* hv=off: tira o bit "hipervisor" do CPUID 1 (ECX 31). Sem ele, o Windows com
 * TSC invariante usa o TSC no QueryPerformanceCounter (sem saida da VM); com
 * ele, e sem as folhas do Hyper-V, desconfia do TSC e le o contador do HPET,
 * uma saida emulada por leitura (17/12/2026). */
static int g_hvbit = 1;
/* dump=on: com stats, despeja codigo e pilha da vCPU que ficou 2 s no mesmo
 * RIP (depurar um convidado parado). Separado do stats em 17/12/2026: no
 * Windows o laco ocioso repete o RIP o tempo todo e o despejo (64 KB de
 * pilha lidos, centenas de linhas no SERIAL.LOG) deixava a VM uma carroca. */
static int g_dump;
/* hyperv=on (17/12/2026): o acelerador se apresenta como Hyper-V ("Microsoft
 * Hv"), com o mesmo conjunto do KVM -cpu hv-relaxed,hv-vapic,hv-time,
 * hv-vpindex,hv-frequencies:
 *  - relogio pela pagina de TSC de referencia (o Windows le o TSC, sem saida);
 *  - "relaxed timing": o Windows nao da tela azul por vCPU atrasada;
 *  - EOI/ICR/TPR pelos MSRs 0x40000070-72 em vez do MMIO em fee00000;
 *  - frequencias do TSC e do APIC prontas (sem calibrar).
 * Precisa do bit "hipervisor" (hv=on, o padrao). Hypercalls (VMMCALL) voltam
 * HV_STATUS_INVALID_HYPERCALL_CODE: nada que o Windows use e anunciado. */
static int g_hyperv;
static uint64_t g_hv_os_id, g_hv_hypercall, g_hv_ref_tsc;
static uint64_t g_tsc_hz;        /* do host (= da VM: sem escala de TSC) */
static uint64_t g_hv_scale;      /* 2^64 * 10^7 / g_tsc_hz (unidades de 100 ns) */
static uint32_t g_hv_ncalls;
#define ST_MAX 16
static struct {
    unsigned last_ms;
    uint64_t n, intr, vintr, hlt, io, msr, npf, cpuid, outro, inj, sai, init, sipi;
    uint32_t port, last_outro, msrn;
    uint64_t gpa, last_rip, dumped_rip;
} g_sts[ST_MAX];
#define ST(cpu) g_sts[(cpu)->cpu_index & (ST_MAX - 1)]

static void svm_get_registers(CPUState *cs);

/* Convidado parado no mesmo RIP: bytes da instrucao e registradores */
static void svm_stats_dump(CPUState *cpu)
{
    CPUX86State *env = cpu_env(cpu);
    AccelCPUState *a = cpu->accel;
    uint8_t ins[32];
    char b[400];
    int n, i;

    if (!a->dirty) {
        svm_get_registers(cpu);
    }
    memset(ins, 0, sizeof ins);
    x86_read_mem(cpu, ins, env->eip, sizeof ins);
    n = snprintf(b, sizeof b, "sodosvm: vcpu %d parado em %llx:", cpu->cpu_index,
                 (unsigned long long)env->eip);
    for (i = 0; i < 32 && n < (int)sizeof b - 4; i++) {
        n += snprintf(b + n, sizeof b - n, " %02x", ins[i]);
    }
    snprintf(b + n, sizeof b - n, "\n");
    k_dbg(b, (int)strlen(b));
    snprintf(b, sizeof b, "sodosvm:   rax %llx rbx %llx rcx %llx rdx %llx rsi %llx rdi %llx "
             "rsp %llx rbp %llx r8 %llx r9 %llx r10 %llx r11 %llx cr3 %llx cr8 %d rfl %llx\n",
             (unsigned long long)env->regs[R_EAX], (unsigned long long)env->regs[R_EBX],
             (unsigned long long)env->regs[R_ECX], (unsigned long long)env->regs[R_EDX],
             (unsigned long long)env->regs[R_ESI], (unsigned long long)env->regs[R_EDI],
             (unsigned long long)env->regs[R_ESP], (unsigned long long)env->regs[R_EBP],
             (unsigned long long)env->regs[8], (unsigned long long)env->regs[9],
             (unsigned long long)env->regs[10], (unsigned long long)env->regs[11],
             (unsigned long long)env->cr[3], a->tpr, (unsigned long long)env->eflags);
    k_dbg(b, (int)strlen(b));
    /* pilha: no bugcheck do Windows o codigo e os 4 parametros ficam nela */
    {
        uint64_t st[256];
        int j;
        snprintf(b, sizeof b, "sodosvm:   r12 %llx r13 %llx r14 %llx r15 %llx\n",
                 (unsigned long long)env->regs[12], (unsigned long long)env->regs[13],
                 (unsigned long long)env->regs[14], (unsigned long long)env->regs[15]);
        k_dbg(b, (int)strlen(b));
        memset(st, 0, sizeof st);
        x86_read_mem(cpu, st, env->regs[R_ESP], sizeof st);
        /* codigo em volta do RIP e de cada endereco de retorno (mesma imagem):
         * "sodosvm: cod <base> <hex>" para desmontar com objdump */
        /* depuracao do Windows 11 26100.x de 16/12: KiBugCheckData fica a
         * +0x99FA2E do laco de parada (jmp $) desta compilacao do ntoskrnl */
        if ((env->eip & 0xFFF) == 0x132) {
            uint64_t kd[16];
            memset(kd, 0, sizeof kd);
            x86_read_mem(cpu, kd, env->eip + 0x99FA2E - 0x40, sizeof kd);
            for (j = 0; j < 16; j += 4) {
                snprintf(b, sizeof b, "sodosvm:   bcd[%03x] %016llx %016llx %016llx %016llx\n",
                         j * 8, (unsigned long long)kd[j], (unsigned long long)kd[j + 1],
                         (unsigned long long)kd[j + 2], (unsigned long long)kd[j + 3]);
                k_dbg(b, (int)strlen(b));
            }
        }
        for (int reg = 0; reg < 2; reg++) {
            static uint64_t big[0x8000 / 8];
            int z;
            uint64_t sb = (env->regs[R_ESP] & ~0xFFFull) - (reg ? 0x10000 : 0);
            memset(big, 0, sizeof big);
            for (z = 0; z < (int)(sizeof big / 4096); z++) {
                x86_read_mem(cpu, (char *)big + z * 4096, sb + z * 4096, 4096);
            }
            snprintf(b, sizeof b, "sodosvm:   regiao %d: %llx\n", reg, (unsigned long long)sb);
            k_dbg(b, (int)strlen(b));
            for (z = 0; z + 4 < (int)(sizeof big / 8); z++) {
                uint32_t c = (uint32_t)big[z];
                if (((c & 0xFFFFFF00u) == 0xC0000000u && c != 0xC0000000u) || c == 0x80000003u ||
                    c == 0x80000004u || c == 0x80000002u) {
                    snprintf(b, sizeof b, "sodosvm:   rec? %llx: %016llx %016llx %016llx %016llx %016llx\n",
                             (unsigned long long)(sb + z * 8),
                             (unsigned long long)big[z], (unsigned long long)big[z + 1],
                             (unsigned long long)big[z + 2], (unsigned long long)big[z + 3],
                             (unsigned long long)big[z + 4]);
                    k_dbg(b, (int)strlen(b));
                }
            }
            /* fundo da pilha cru: o KTRAP_FRAME da primeira falha fica ali */
            for (z = reg ? 0 : 0x5800 / 8; z + 4 <= (int)(sizeof big / 8); z += 4) {
                if (!(big[z] | big[z + 1] | big[z + 2] | big[z + 3])) {
                    continue;
                }
                snprintf(b, sizeof b, "sodosvm:   pil [%04x] %016llx %016llx %016llx %016llx\n", z * 8,
                         (unsigned long long)big[z], (unsigned long long)big[z + 1],
                         (unsigned long long)big[z + 2], (unsigned long long)big[z + 3]);
                k_dbg(b, (int)strlen(b));
            }
            /* enderecos de retorno na imagem do kernel: 32 bytes antes de cada um */
            for (z = 0; z < (int)(sizeof big / 8); z++) {
                uint64_t ad = big[z];
                uint8_t cb[40];
                char hx[90];
                int l, q, dup = 0;
                if ((ad >> 28) != (env->eip >> 28) || ad < 0xFFFF800000000000ull) {
                    continue;
                }
                (void)q;
                (void)dup;
                memset(cb, 0, sizeof cb);
                x86_read_mem(cpu, cb, ad - 32, 40);
                if (cb[27] != 0xE8 && cb[26] != 0xFF && cb[25] != 0xFF && cb[30] != 0xFF) {
                    continue; /* nao vem logo depois de um call */
                }
                for (l = 0; l < 40; l++) {
                    snprintf(hx + l * 2, 3, "%02x", cb[l]);
                }
                snprintf(b, sizeof b, "sodosvm:   ret [%04x] %llx %s\n", z * 8, (unsigned long long)ad, hx);
                k_dbg(b, (int)strlen(b));
            }
        }
        for (j = -2; j < 256; j++) {
            uint64_t ad = j == -1 ? env->eip : j == -2 ? env->regs[13] : st[j];
            int dup = 0, q;
            if (j >= 0 && ad >= env->eip - 0x1000 && ad <= env->eip + 0x1000) {
                continue;
            }
            for (q = 0; q < j; q++) {
                dup |= st[q] == ad;
            }
            if (dup || (j >= 0 && ad == env->regs[13])) {
                continue;
            }
            uint8_t cb[256];
            char hx[80];
            int k, l;
            if ((ad >> 24) != (env->eip >> 24)) {
                continue;
            }
            ad -= j == -1 ? 64 : 192;
            memset(cb, 0, sizeof cb);
            x86_read_mem(cpu, cb, ad, sizeof cb);
            for (k = 0; k < 256; k += 32) {
                for (l = 0; l < 32; l++) {
                    snprintf(hx + l * 2, 3, "%02x", cb[k + l]);
                }
                snprintf(b, sizeof b, "sodosvm: cod %llx %s\n", (unsigned long long)(ad + k), hx);
                k_dbg(b, (int)strlen(b));
            }
        }
        for (j = 0; j < 256; j += 4) {
            if (!(st[j] | st[j + 1] | st[j + 2] | st[j + 3])) {
                continue;
            }
            snprintf(b, sizeof b, "sodosvm:   [rsp+%03x] %016llx %016llx %016llx %016llx\n", j * 8,
                     (unsigned long long)st[j], (unsigned long long)st[j + 1],
                     (unsigned long long)st[j + 2], (unsigned long long)st[j + 3]);
            k_dbg(b, (int)strlen(b));
        }
    }
}

static void svm_stats(CPUState *cpu, uint64_t code)
{
    AccelCPUState *a = cpu->accel;
    unsigned now = k_ms();
#define g_st ST(cpu)
    g_st.n++;
    switch (code) {
    case EX_INTR: g_st.intr++; break;
    case EX_VINTR: g_st.vintr++; break;
    case EX_HLT: g_st.hlt++; break;
    case EX_IOIO: g_st.io++; g_st.port = (uint32_t)(V64(a, C_EXITINFO1) >> 16); break;
    case EX_MSR: g_st.msr++; g_st.msrn = (uint32_t)a->r.gpr[R_ECX]; break;
    case EX_NPF: g_st.npf++; g_st.gpa = V64(a, C_EXITINFO2); break;
    case EX_CPUID: g_st.cpuid++; break;
    default: g_st.outro++; g_st.last_outro = (uint32_t)code; break;
    }
    if (now - g_st.last_ms >= 1000) {
        char b[320];
        g_st.last_ms = now;
        snprintf(b, sizeof b, "sodosvm: vcpu %d init %llu sipi %llu: %llu saidas: intr %llu vintr %llu hlt %llu io %llu "
                 "(porta %x) msr %llu (msr %x) npf %llu (gpa %llx) cpuid %llu outras %llu (%x) inj %llu "
                 "voltas %llu | rip %llx cs %x if %d ireq %x\n",
                 cpu->cpu_index, (unsigned long long)g_st.init, (unsigned long long)g_st.sipi,
                 (unsigned long long)g_st.n, (unsigned long long)g_st.intr,
                 (unsigned long long)g_st.vintr, (unsigned long long)g_st.hlt,
                 (unsigned long long)g_st.io, g_st.port, (unsigned long long)g_st.msr, g_st.msrn,
                 (unsigned long long)g_st.npf, (unsigned long long)g_st.gpa,
                 (unsigned long long)g_st.cpuid, (unsigned long long)g_st.outro, g_st.last_outro,
                 (unsigned long long)g_st.inj, (unsigned long long)g_st.sai,
                 (unsigned long long)V64(a, S_RIP), V16(a, S_CS),
                 (int)((V64(a, S_RFLAGS) >> 9) & 1), cpu->interrupt_request);
        k_dbg(b, (int)strlen(b));
        if (g_dump && V64(a, S_RIP) == g_st.last_rip && g_st.dumped_rip != g_st.last_rip) {
            g_st.dumped_rip = g_st.last_rip;
            svm_stats_dump(cpu);
        }
        g_st.last_rip = V64(a, S_RIP);
        memset(&g_st.n, 0, (char *)&g_st.init - (char *)&g_st.n);
    }
#undef g_st
}

/* ---------- registradores do host ---------- */
static inline void hcpuid(uint32_t leaf, uint32_t sub, uint32_t r[4])
{
    __asm__ volatile("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf), "c"(sub));
}
static inline uint64_t hrdmsr(uint32_t m)
{
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(m));
    return ((uint64_t)hi << 32) | lo;
}
static inline void hwrmsr(uint32_t m, uint64_t v)
{
    __asm__ volatile("wrmsr" : : "c"(m), "a"((uint32_t)v), "d"((uint32_t)(v >> 32)));
}
static inline uint64_t hrdtsc(void)
{
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}
static inline uint64_t hread_cr4(void)
{
    uint64_t v;
    __asm__ volatile("mov %%cr4, %0" : "=r"(v));
    return v;
}
static inline uint64_t hxgetbv0(void)
{
    uint32_t lo, hi;
    __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
    return ((uint64_t)hi << 32) | lo;
}

/* Log na serial do SODOS e no stderr do QEMU */
static void G_GNUC_PRINTF(1, 2) svm_log(const char *fmt, ...)
{
    char b[512];
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n < 0) {
        return;
    }
    if (n > (int)sizeof b - 1) {
        n = sizeof b - 1;
    }
    k_dbg(b, n);
    fputs(b, stderr);
}

static void *halloc(uint64_t n)
{
    void *p = k_hmalloc(n, 4096);
    if (!p) {
        svm_log("sodosvm: sem memoria (%llu bytes)\n", (unsigned long long)n);
        abort();
    }
    memset(p, 0, n);
    return p;
}

/* ---------- checagem e SVM ligado por CPU ---------- */
static int svm_check(char *why, int max)
{
    uint32_t r[4];
    hcpuid(0, 0, r);
    if (r[1] != 0x68747541u) { /* "Auth" enticAMD */
        snprintf(why, max, "a CPU nao e AMD (o sodosvm so tem o AMD-V; o VT-x fica para depois)");
        return -1;
    }
    hcpuid(0x80000001u, 0, r);
    if (!(r[2] & (1u << 2))) {
        snprintf(why, max, "a CPU nao tem AMD-V (SVM)");
        return -1;
    }
    if (hrdmsr(HMSR_VM_CR) & (1u << 4)) {
        snprintf(why, max, "AMD-V desligado no BIOS (SVM Mode / SVMDIS)");
        return -1;
    }
    hcpuid(0x8000000Au, 0, r);
    if (!(r[3] & 1u)) {
        snprintf(why, max, "a CPU nao tem paginacao aninhada (NPT)");
        return -1;
    }
    g_nrips = (r[3] & (1u << 3)) != 0;
    g_decode_assist = (r[3] & (1u << 7)) != 0;
    if (hread_cr4() & (1u << 18)) {
        g_use_xsave = 1;
        g_host_xcr0 = hxgetbv0();
    }
    return 0;
}

static int svm_enable_here(void)
{
    int c = k_thread_cpu();
    if (c < 0 || c >= 256) {
        return -1;
    }
    if (!g_hsave[c]) {
        g_hsave[c] = halloc(4096);
    }
    hwrmsr(HMSR_EFER, hrdmsr(HMSR_EFER) | EFER_SVME);
    hwrmsr(HMSR_HSAVE, (uint64_t)(uintptr_t)g_hsave[c]);
    return c;
}

/* APIC id da CPU corrente (para o IPI do kick) */
static uint32_t host_apic_here(void)
{
    uint64_t b = hrdmsr(0x1B);
    g_hx2apic = (int)((b >> 10) & 1);
    if (g_hx2apic) {
        return (uint32_t)hrdmsr(0x802);
    }
    g_hlapic = (volatile uint32_t *)(uintptr_t)(b & 0xFFFFF000ull);
    return g_hlapic[0x20 / 4] >> 24;
}

/* IPI do host para a CPU de uma vCPU dentro da VM: o VMRUN dela sai (INTR).
 * Vetor 0xF3: o reschedule do kernel (wsl/vmm/vmm.c, host_ipi). */
static void host_ipi(uint32_t apic)
{
    uint64_t fl;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(fl) : : "memory");
    if (g_hx2apic) {
        hwrmsr(0x830, ((uint64_t)apic << 32) | 0xF3);
    } else if (g_hlapic) {
        int n = 0;
        while ((g_hlapic[0x300 / 4] & (1u << 12)) && n++ < 100000) {
            __asm__ volatile("pause");
        }
        g_hlapic[0x310 / 4] = apic << 24;
        g_hlapic[0x300 / 4] = 0xF3;
    }
    if (fl & 0x200) {
        __asm__ volatile("sti" : : : "memory");
    }
}

/* ---------- NPT ---------- */
#define NPT_P 1ull
#define NPT_RW 2ull
#define NPT_US 4ull
#define NPT_PS 0x80ull
#define NPT_ADDR 0x000FFFFFFFFFF000ull
#define NPT_ADDR2M 0x000FFFFFFFE00000ull
#define NPT_TABLE (NPT_P | NPT_RW | NPT_US)

/* Entrada do nivel lvl (0 = PT, 1 = PD) para gpa, criando tabelas e
 * dividindo a pagina de 2 MB que estiver no caminho. */
static uint64_t *npt_pte(uint64_t gpa, int lvl_want)
{
    uint64_t *t = g_npt;
    int lvl;
    for (lvl = 3; lvl > lvl_want; lvl--) {
        uint64_t *e = &t[(gpa >> (12 + 9 * lvl)) & 511];
        if (!(*e & NPT_P)) {
            uint64_t *n = halloc(4096);
            *e = (uint64_t)(uintptr_t)n | NPT_TABLE;
        } else if (*e & NPT_PS) {
            /* so o PD (lvl 1) tem paginas grandes aqui */
            uint64_t *n = halloc(4096);
            uint64_t base = *e & NPT_ADDR2M, fl = *e & 7;
            int i;
            for (i = 0; i < 512; i++) {
                n[i] = (base + ((uint64_t)i << 12)) | fl;
            }
            *e = (uint64_t)(uintptr_t)n | NPT_TABLE;
        }
        t = (uint64_t *)(uintptr_t)(*e & NPT_ADDR);
    }
    return &t[(gpa >> (12 + 9 * lvl_want)) & 511];
}

static void npt_map(uint64_t gpa, uint64_t hpa, uint64_t size, bool ro)
{
    uint64_t fl = NPT_P | NPT_US | (ro ? 0 : NPT_RW);
    while (size) {
        if (!((gpa | hpa) & 0x1FFFFF) && size >= 0x200000) {
            /* uma PT que estivesse aqui fica perdida (raro: so remapeamento) */
            *npt_pte(gpa, 1) = hpa | fl | NPT_PS;
            gpa += 0x200000;
            hpa += 0x200000;
            size -= 0x200000;
        } else {
            *npt_pte(gpa, 0) = hpa | fl;
            gpa += 4096;
            hpa += 4096;
            size -= 4096;
        }
    }
}

static void npt_unmap(uint64_t gpa, uint64_t size)
{
    while (size) {
        if (!(gpa & 0x1FFFFF) && size >= 0x200000) {
            *npt_pte(gpa, 1) = 0;
            gpa += 0x200000;
            size -= 0x200000;
        } else {
            *npt_pte(gpa, 0) = 0;
            gpa += 4096;
            size -= 4096;
        }
    }
}

static void svm_process_section(MemoryRegionSection *section, int add)
{
    MemoryRegion *mr = section->mr;
    hwaddr start = section->offset_within_address_space;
    uint64_t size = int128_get64(section->size);
    uint64_t delta;
    uintptr_t hva;
    bool ro;

    if (!memory_region_is_ram(mr)) {
        return;
    }
    delta = (4096 - (start & 4095)) & 4095;
    if (delta > size) {
        return;
    }
    start += delta;
    size -= delta;
    size &= ~4095ull;
    if (!size) {
        return;
    }
    hva = (uintptr_t)memory_region_get_ram_ptr(mr) + section->offset_within_region + delta;
    if (hva & 4095) {
        svm_log("sodosvm: RAM '%s' fora do alinhamento (hva %lx)\n", mr->name, (unsigned long)hva);
        return;
    }
    ro = memory_region_is_rom(mr) || mr->readonly || section->readonly;
    if (add) {
        npt_map(start, (uint64_t)hva, size, ro);
    } else {
        npt_unmap(start, size);
    }
    g_npt_gen++;
}

static void svm_region_add(MemoryListener *l, MemoryRegionSection *section)
{
    memory_region_ref(section->mr);
    svm_process_section(section, 1);
}

static void svm_region_del(MemoryListener *l, MemoryRegionSection *section)
{
    svm_process_section(section, 0);
    memory_region_unref(section->mr);
}

static void svm_begin(MemoryListener *l)
{
    g_npt_gen_begin = g_npt_gen;
}

static void svm_commit(MemoryListener *l)
{
    CPUState *cpu;
    if (g_npt_gen == g_npt_gen_begin) {
        return;
    }
    /* as vCPUs limpam o TLB (gen novo) na proxima entrada */
    CPU_FOREACH(cpu) {
        if (cpu->accel) {
            qemu_cpu_kick(cpu);
        }
    }
}

/* A VM escreve direto na RAM (sem marcar sujo): a tela inteira e redesenhada */
static void svm_log_sync(MemoryListener *l, MemoryRegionSection *section)
{
    MemoryRegion *mr = section->mr;
    if (!memory_region_is_ram(mr)) {
        return;
    }
    memory_region_set_dirty(mr, section->offset_within_region, int128_get64(section->size));
}

static MemoryListener svm_memory_listener = {
    .name = "sodosvm",
    .begin = svm_begin,
    .commit = svm_commit,
    .region_add = svm_region_add,
    .region_del = svm_region_del,
    .log_sync = svm_log_sync,
    .priority = MEMORY_LISTENER_PRIORITY_ACCEL,
};

/* ---------- registradores: env <-> VMCB ---------- */
static void seg_to_vmcb(AccelCPUState *a, uint32_t off, const SegmentCache *s)
{
    V16(a, off) = s->selector;
    V16(a, off + 2) = ((s->flags >> 8) & 0xFF) | ((s->flags >> 12) & 0xF00);
    V32(a, off + 4) = s->limit;
    V64(a, off + 8) = s->base;
}

static void seg_from_vmcb(AccelCPUState *a, uint32_t off, SegmentCache *s)
{
    uint32_t at = V16(a, off + 2);
    s->selector = V16(a, off);
    s->flags = ((at & 0xFF) << 8) | ((at & 0xF00) << 12);
    s->limit = V32(a, off + 4);
    s->base = V64(a, off + 8);
    /* O AMD nao guarda o bit G no VMCB (o limite ja vem expandido): refaz
     * pelo limite, como o svm_get_segment do KVM. Sem isso o emulador via o
     * segmento plano de 4 GB com limite 0xFFFFF e dava #GP no BIOS. */
    if (s->limit > 0xFFFFF) {
        s->flags |= DESC_G_MASK;
    } else {
        s->flags &= ~DESC_G_MASK;
    }
}

static const uint32_t seg_off[6] = { S_ES, S_CS, S_SS, S_DS, S_FS, S_GS };

static void fpu_init(AccelCPUState *a)
{
    memset(a->r.guest_fpu, 0, 16384);
    *(uint16_t *)a->r.guest_fpu = 0x37F;
    *(uint32_t *)((uint8_t *)a->r.guest_fpu + 24) = 0x1F80;
    a->r.guest_xcr0 = 1;
}

static void svm_set_registers(CPUState *cs)
{
    CPUX86State *env = cpu_env(cs);
    AccelCPUState *a = cs->accel;
    int i;

    for (i = 0; i < 16; i++) {
        a->r.gpr[i] = env->regs[i];
    }
    V64(a, S_RIP) = env->eip;
    V64(a, S_RFLAGS) = env->eflags | 2;
    for (i = 0; i < 6; i++) {
        seg_to_vmcb(a, seg_off[i], &env->segs[i]);
    }
    seg_to_vmcb(a, S_LDTR, &env->ldt);
    seg_to_vmcb(a, S_TR, &env->tr);
    V32(a, S_GDTR + 4) = env->gdt.limit;
    V64(a, S_GDTR + 8) = env->gdt.base;
    V32(a, S_IDTR + 4) = env->idt.limit;
    V64(a, S_IDTR + 8) = env->idt.base;
    V8(a, S_CPL) = (env->segs[R_SS].flags >> DESC_DPL_SHIFT) & 3;
    if (!(env->cr[0] & CR0_PE_MASK)) {
        V8(a, S_CPL) = 0;
    }
    V64(a, S_CR0) = env->cr[0];
    V64(a, S_CR2) = env->cr[2];
    V64(a, S_CR3) = env->cr[3];
    V64(a, S_CR4) = env->cr[4];
    V64(a, S_EFER) = env->efer | EFER_SVME;
    V64(a, S_DR6) = env->dr[6];
    V64(a, S_DR7) = env->dr[7];
    V64(a, S_STAR) = env->star;
    V64(a, S_LSTAR) = env->lstar;
    V64(a, S_CSTAR) = env->cstar;
    V64(a, S_SFMASK) = env->fmask;
    V64(a, S_KGSBASE) = env->kernelgsbase;
    V64(a, S_SYSENTER_CS) = env->sysenter_cs;
    V64(a, S_SYSENTER_ESP) = env->sysenter_esp;
    V64(a, S_SYSENTER_EIP) = env->sysenter_eip;
    V64(a, S_GPAT) = env->pat;
    V64(a, C_INT_STATE) = (env->hflags & HF_INHIBIT_IRQ_MASK) ? 1 : 0;
    if (a->fpu_reset) {
        fpu_init(a);
        a->fpu_reset = false;
    } else if (env->xcr0 & 1) {
        a->r.guest_xcr0 = env->xcr0 & (g_host_xcr0 | 1);
    }
    V32(a, C_CLEAN) = 0;
}

static void svm_get_registers(CPUState *cs)
{
    CPUX86State *env = cpu_env(cs);
    AccelCPUState *a = cs->accel;
    int i;

    for (i = 0; i < 16; i++) {
        env->regs[i] = a->r.gpr[i];
    }
    env->eip = V64(a, S_RIP);
    env->eflags = V64(a, S_RFLAGS);
    for (i = 0; i < 6; i++) {
        seg_from_vmcb(a, seg_off[i], &env->segs[i]);
    }
    seg_from_vmcb(a, S_LDTR, &env->ldt);
    seg_from_vmcb(a, S_TR, &env->tr);
    env->gdt.limit = V32(a, S_GDTR + 4);
    env->gdt.base = V64(a, S_GDTR + 8);
    env->idt.limit = V32(a, S_IDTR + 4);
    env->idt.base = V64(a, S_IDTR + 8);
    env->cr[0] = V64(a, S_CR0);
    env->cr[2] = V64(a, S_CR2);
    env->cr[3] = V64(a, S_CR3);
    env->cr[4] = V64(a, S_CR4);
    env->efer = V64(a, S_EFER) & ~EFER_SVME;
    env->dr[6] = V64(a, S_DR6);
    env->dr[7] = V64(a, S_DR7);
    env->star = V64(a, S_STAR);
    env->lstar = V64(a, S_LSTAR);
    env->cstar = V64(a, S_CSTAR);
    env->fmask = V64(a, S_SFMASK);
    env->kernelgsbase = V64(a, S_KGSBASE);
    env->sysenter_cs = V64(a, S_SYSENTER_CS);
    env->sysenter_esp = V64(a, S_SYSENTER_ESP);
    env->sysenter_eip = V64(a, S_SYSENTER_EIP);
    env->pat = V64(a, S_GPAT);
    env->xcr0 = a->r.guest_xcr0;
    x86_update_hflags(env);
    if (V64(a, C_INT_STATE) & 1) {
        env->hflags |= HF_INHIBIT_IRQ_MASK;
    } else {
        env->hflags &= ~HF_INHIBIT_IRQ_MASK;
    }
}

/* ---------- CPUID: o do host, filtrado (como o do WSL), topologia do QEMU ---------- */
static uint32_t xsave_size_for(uint64_t xcr0)
{
    uint32_t r[4], sz = 576, i;
    for (i = 2; i < 64; i++) {
        if (!(xcr0 & (1ull << i))) {
            continue;
        }
        hcpuid(0xD, i, r);
        if (r[0] && r[1] + r[0] > sz) {
            sz = r[1] + r[0];
        }
    }
    return sz;
}

/* ---------- Hyper-V (hyperv=on) ---------- */
#define HV_TIME_REF_COUNT_AVAILABLE (1u << 1)
#define HV_APIC_ACCESS_AVAILABLE    (1u << 4)
#define HV_HYPERCALL_AVAILABLE      (1u << 5)
#define HV_VP_INDEX_AVAILABLE       (1u << 6)
#define HV_REFERENCE_TSC_AVAILABLE  (1u << 9)
#define HV_ACCESS_FREQUENCY_MSRS    (1u << 11)
#define HV_FREQUENCY_MSRS_AVAILABLE (1u << 8)   /* EDX do 0x40000003 */
#define HV_APIC_ACCESS_RECOMMENDED  (1u << 3)   /* EAX do 0x40000004 */
#define HV_RELAXED_TIMING_RECOMMENDED (1u << 5)
#define HV_MSR_GUEST_OS_ID   0x40000000u
#define HV_MSR_HYPERCALL     0x40000001u
#define HV_MSR_VP_INDEX      0x40000002u
#define HV_MSR_TIME_REF      0x40000020u
#define HV_MSR_REF_TSC       0x40000021u
#define HV_MSR_TSC_FREQ      0x40000022u
#define HV_MSR_APIC_FREQ     0x40000023u
#define HV_MSR_EOI           0x40000070u
#define HV_MSR_ICR           0x40000071u
#define HV_MSR_TPR           0x40000072u
#define HV_MSR_ASSIST        0x40000073u
#define HV_STATUS_INVALID_HYPERCALL_CODE 2

/* Acessos ao Hyper-V vao ao SERIAL.LOG: cada folha ou MSR uma vez, para
 * ver o que o Windows ligou (GUEST_OS_ID, HYPERCALL, REF_TSC, ASSIST...). */
static uint32_t g_hv_noted[64];
static int g_hv_nnoted; /* zera no reset da VM: o boot seguinte volta ao log */

static void hv_note(const char *o, uint32_t id, uint64_t v)
{
    CPUState *cs = current_cpu;
    int i;
    for (i = 0; i < g_hv_nnoted; i++) {
        if (g_hv_noted[i] == id) {
            return;
        }
    }
    if (g_hv_nnoted == 64) {
        return;
    }
    g_hv_noted[g_hv_nnoted++] = id;
    svm_log("sodosvm: Hyper-V vcpu %d %s %x (%llx) rip %llx\n", cs ? cs->cpu_index : -1, o,
            id, (unsigned long long)v, (unsigned long long)(cs ? V64(cs->accel, S_RIP) : 0));
}

static void hv_cpuid(CPUState *cs, uint32_t leaf, int nv, uint32_t r[4])
{
    switch (leaf) {
    case 0x40000000u:
        r[0] = 0x40000005u;
        memcpy(&r[1], "Micr", 4);
        memcpy(&r[2], "osof", 4);
        memcpy(&r[3], "t Hv", 4);
        break;
    case 0x40000001u:
        memcpy(&r[0], "Hv#1", 4);
        break;
    case 0x40000002u: /* a mesma versao que o QEMU/KVM anuncia (10.0.14393) */
        r[0] = 0x3839;
        r[1] = 0x000A0000u;
        break;
    case 0x40000003u:
        r[0] = HV_TIME_REF_COUNT_AVAILABLE | HV_APIC_ACCESS_AVAILABLE | HV_HYPERCALL_AVAILABLE |
               HV_VP_INDEX_AVAILABLE | HV_REFERENCE_TSC_AVAILABLE | HV_ACCESS_FREQUENCY_MSRS;
        r[3] = HV_FREQUENCY_MSRS_AVAILABLE;
        break;
    case 0x40000004u:
        r[0] = HV_APIC_ACCESS_RECOMMENDED | HV_RELAXED_TIMING_RECOMMENDED;
        r[1] = 0xFFFFFFFFu; /* nunca avisar spinlock longo (seria hypercall) */
        break;
    case 0x40000005u:
        r[0] = (uint32_t)nv;
        r[1] = (uint32_t)nv;
        break;
    }
    if (leaf < 0x40000010u) { /* o SeaBIOS varre 0x40000000..0x4000ff00 */
        hv_note("cpuid", leaf, ((uint64_t)r[1] << 32) | r[0]);
    }
}

/* Escreve na RAM da VM (pagina de hypercall, pagina de TSC de referencia). */
static void hv_guest_write(uint64_t gpa, const void *buf, int len)
{
    bql_lock();
    address_space_write(&address_space_memory, gpa, MEMTXATTRS_UNSPECIFIED, buf, len);
    bql_unlock();
}

/* Tempo de referencia (100 ns) a partir do TSC da VM */
static uint64_t hv_ref_time(AccelCPUState *a)
{
    uint64_t tsc = hrdtsc() + V64(a, C_TSC_OFFSET);
    return (uint64_t)(((unsigned __int128)tsc * g_hv_scale) >> 64);
}

/* Registrador do APIC do QEMU pelo MMIO (o APIC da vCPU corrente) */
static uint32_t hv_apic_rd(uint32_t off)
{
    uint32_t v;
    bql_lock();
    v = address_space_ldl(&address_space_memory, 0xFEE00000u + off, MEMTXATTRS_UNSPECIFIED, NULL);
    bql_unlock();
    return v;
}

static void hv_apic_wr(uint32_t off, uint32_t v)
{
    bql_lock();
    address_space_stl(&address_space_memory, 0xFEE00000u + off, v, MEMTXATTRS_UNSPECIFIED, NULL);
    bql_unlock();
}

/* 1 = tratado (val preenchido) */
static int hv_rdmsr(CPUState *cs, uint32_t m, uint64_t *val)
{
    AccelCPUState *a = cs->accel;
    hv_note("le MSR", m, 0);
    switch (m) {
    case HV_MSR_GUEST_OS_ID: *val = g_hv_os_id; return 1;
    case HV_MSR_HYPERCALL:   *val = g_hv_hypercall; return 1;
    case HV_MSR_VP_INDEX:    *val = (uint64_t)cs->cpu_index; return 1;
    case HV_MSR_TIME_REF:    *val = hv_ref_time(a); return 1;
    case HV_MSR_REF_TSC:     *val = g_hv_ref_tsc; return 1;
    case HV_MSR_TSC_FREQ:    *val = g_tsc_hz; return 1;
    case HV_MSR_APIC_FREQ:   *val = 1000000000ull; return 1; /* timer do APIC do QEMU: 1 ns */
    case HV_MSR_EOI:         *val = 0; return 1;
    case HV_MSR_ICR:
        *val = ((uint64_t)hv_apic_rd(0x310) << 32) | hv_apic_rd(0x300);
        return 1;
    case HV_MSR_TPR:         *val = (uint64_t)(V64(a, C_VINTR) & 0xF) << 4; return 1;
    case HV_MSR_ASSIST:      *val = a->hv_assist; return 1;
    }
    return 0;
}

static int hv_wrmsr(CPUState *cs, uint32_t m, uint64_t val)
{
    AccelCPUState *a = cs->accel;
    X86CPU *x86 = X86_CPU(cs);
    hv_note("grava MSR", m | 0x10000u, val);
    switch (m) {
    case HV_MSR_GUEST_OS_ID:
        g_hv_os_id = val;
        return 1;
    case HV_MSR_HYPERCALL:
        g_hv_hypercall = val;
        if (val & 1) {
            /* AMD: vmmcall; ret */
            static const uint8_t page[4] = { 0x0F, 0x01, 0xD9, 0xC3 };
            hv_guest_write(val & ~0xFFFull, page, sizeof page);
        }
        return 1;
    case HV_MSR_REF_TSC:
        g_hv_ref_tsc = val;
        if (val & 1) {
            /* TscSequence, reservado, TscScale, TscOffset: tempo = (tsc * scale >> 64) + offset */
            uint8_t page[24];
            uint32_t seq = 1, z = 0;
            int64_t off = 0;
            memcpy(page, &seq, 4);
            memcpy(page + 4, &z, 4);
            memcpy(page + 8, &g_hv_scale, 8);
            memcpy(page + 16, &off, 8);
            hv_guest_write(val & ~0xFFFull, page, sizeof page);
        }
        return 1;
    case HV_MSR_EOI:
        hv_apic_wr(0xB0, 0);
        return 1;
    case HV_MSR_ICR:
        hv_apic_wr(0x310, (uint32_t)(val >> 32));
        hv_apic_wr(0x300, (uint32_t)val);
        return 1;
    case HV_MSR_TPR: {
        uint8_t tpr = (uint8_t)((val >> 4) & 0xF);
        bql_lock();
        cpu_set_apic_tpr(x86->apic_state, tpr);
        bql_unlock();
        a->tpr = tpr;
        V64(a, C_VINTR) = (V64(a, C_VINTR) & ~0xFull) | tpr;
        return 1;
    }
    case HV_MSR_ASSIST:
        a->hv_assist = val;
        return 1;
    case HV_MSR_VP_INDEX: case HV_MSR_TIME_REF: case HV_MSR_TSC_FREQ: case HV_MSR_APIC_FREQ:
        return 1; /* so leitura: ignora */
    }
    return 0;
}

/* Frequencia do TSC: P0 do AMD (o TSC conta no P0 desde o Zen), conferida com
 * o relogio do sistema; se nao bater, vale a medida. */
static void hv_tsc_calibrate(void)
{
    uint64_t p0 = hrdmsr(0xC0010064u), hz_p0 = 0, hz_med, t0, c0, t1, c1;
    uint32_t fid = (uint32_t)(p0 & 0xFF), dfs = (uint32_t)((p0 >> 8) & 0x3F);
    if ((p0 >> 63) && dfs) {
        hz_p0 = (uint64_t)fid * 200000000ull / dfs;
    }
    t0 = get_clock();
    c0 = hrdtsc();
    do {
        t1 = get_clock();
    } while (t1 - t0 < 200000000ull); /* 200 ms */
    c1 = hrdtsc();
    hz_med = (uint64_t)((unsigned __int128)(c1 - c0) * 1000000000ull / (t1 - t0));
    g_tsc_hz = hz_med;
    if (hz_p0 && hz_p0 / 50 > (hz_p0 > hz_med ? hz_p0 - hz_med : hz_med - hz_p0)) {
        g_tsc_hz = hz_p0; /* dentro de 2%: o P0 e exato */
    }
    g_hv_scale = (uint64_t)(((unsigned __int128)10000000ull << 64) / g_tsc_hz);
    svm_log("sodosvm: Hyper-V ligado: TSC %llu Hz (P0 %llu, medido %llu)\n",
            (unsigned long long)g_tsc_hz, (unsigned long long)hz_p0, (unsigned long long)hz_med);
}

static void svm_cpuid(CPUState *cs, uint32_t leaf, uint32_t sub, uint32_t r[4])
{
    CPUX86State *env = cpu_env(cs);
    AccelCPUState *a = cs->accel;
    uint32_t m[4], q[4];
    uint32_t maxstd, maxext;
    uint64_t cr4 = V64(a, S_CR4);
    int nv = current_machine->smp.cpus;

    hcpuid(0, 0, m);
    maxstd = m[0] < 0xD ? m[0] : 0xD;
    hcpuid(0x80000000u, 0, m);
    maxext = m[0] < 0x80000008u ? m[0] : 0x80000008u;
    r[0] = r[1] = r[2] = r[3] = 0;
    if (leaf >= 0x40000000u && leaf < 0x80000000u) {
        if (g_hyperv && g_hvbit) {
            hv_cpuid(cs, leaf, nv, r);
        }
        return; /* sem hyperv=on: sem assinatura de hipervisor */
    }
    if (leaf < 0x40000000u && leaf > maxstd) {
        return;
    }
    if (leaf >= 0x80000000u && leaf > maxext) {
        return;
    }
    hcpuid(leaf, sub, r);
    switch (leaf) {
    case 0:
        r[0] = maxstd;
        break;
    case 1:
        cpu_x86_cpuid(env, 1, 0, &q[0], &q[1], &q[2], &q[3]);
        r[1] = (r[1] & 0x0000FFFFu) | (q[1] & 0xFFFF0000u); /* APIC id e contagem do QEMU */
        /* fora: MONITOR, VMX, SMX, EST, TM2, PDCM, x2APIC, TSC-deadline, OSXSAVE (abaixo) */
        r[2] &= ~((1u << 3) | (1u << 5) | (1u << 6) | (1u << 7) | (1u << 8) | (1u << 15) |
                  (1u << 18) | (1u << 21) | (1u << 24) | (1u << 27));
        if (!g_use_xsave) {
            r[2] &= ~((1u << 26) | (1u << 28) | (1u << 12) | (1u << 29));
        }
        if (g_use_xsave && (cr4 & (1u << 18))) {
            r[2] |= 1u << 27; /* OSXSAVE da VM */
        }
        /* x2APIC so com -cpu ...,+x2apic (17/12/2026): o EOI e os IPIs viram
         * WRMSR (svm_wrmsr -> apic_msr_write), sem a saida NPF e a emulacao
         * da instrucao do MMIO em fee00000 */
        r[2] |= q[2] & (1u << 21);
        if (g_hvbit) {
            r[2] |= 1u << 31; /* hipervisor (hv=off tira) */
        }
        /* fora: PSN, DS, ACPI, TM, PBE; HTT vem do QEMU. MCE e MCA ficam: o Windows
         * 11 exige os dois (bugcheck 0x5D no KiInitializeKernel); MCG_CAP = 0 bancos */
        r[3] &= ~((1u << 18) | (1u << 21) | (1u << 22) | (1u << 27) | (1u << 28) | (1u << 29) |
                  (1u << 31));
        r[3] |= (1u << 7) | (1u << 14);
        r[3] |= q[3] & (1u << 28);
        r[3] |= 1u << 9; /* APIC (o do QEMU) */
        break;
    case 2: case 3:
        break;
    case 7:
        if (sub == 0) {
            r[1] &= ~((1u << 2) | (1u << 4) | (1u << 11) | (1u << 14));
            r[2] &= ~((1u << 4) | (1u << 5) | (1u << 7) | (1u << 16) | (1u << 22));
            if (!(g_host_xcr0 & (1ull << 9))) {
                r[2] &= ~(1u << 3); /* PKU */
            }
            if ((g_host_xcr0 & 0xE0) != 0xE0) { /* AVX-512 */
                r[1] &= ~((1u << 16) | (1u << 17) | (1u << 21) | (1u << 26) | (1u << 27) | (1u << 28) |
                          (1u << 30) | (1u << 31));
                r[2] &= ~((1u << 1) | (1u << 6) | (1u << 11) | (1u << 12) | (1u << 14));
                r[3] &= ~((1u << 2) | (1u << 3) | (1u << 8) | (1u << 23));
            }
            if ((g_host_xcr0 & 0x60000) != 0x60000) {
                r[3] &= ~((1u << 22) | (1u << 24) | (1u << 25)); /* AMX */
            }
            if ((r[2] & (1u << 3)) && (cr4 & (1u << 22))) {
                r[2] |= 1u << 4; /* OSPKE */
            }
            r[3] &= ~((1u << 15) | (1u << 20) | (1u << 26) | (1u << 27) | (1u << 28) | (1u << 29) |
                      (1u << 31));
            if (!g_use_xsave) {
                r[1] &= ~((1u << 5) | (1u << 16) | (1u << 17) | (1u << 28) | (1u << 30) | (1u << 31));
            }
        } else {
            r[0] = r[1] = r[2] = r[3] = 0;
        }
        break;
    case 0xB:
        cpu_x86_cpuid(env, leaf, sub, &r[0], &r[1], &r[2], &r[3]);
        break;
    case 0xD:
        if (!g_use_xsave) {
            r[0] = r[1] = r[2] = r[3] = 0;
        } else if (sub == 0) {
            r[0] &= (uint32_t)g_host_xcr0;
            r[3] &= (uint32_t)(g_host_xcr0 >> 32);
            r[1] = xsave_size_for(a->r.guest_xcr0);
            r[2] = xsave_size_for(g_host_xcr0);
        } else if (sub == 1) {
            /* so XSAVEOPT: sem XSAVEC/XSAVES (o formato fica o padrao) */
            r[0] &= 1u;
            r[1] = r[2] = r[3] = 0;
        } else if (sub >= 64 || !(g_host_xcr0 & (1ull << sub))) {
            r[0] = r[1] = r[2] = r[3] = 0;
        }
        break;
    case 0x80000000u:
        r[0] = maxext;
        break;
    case 0x80000001u:
        /* fora: CmpLegacy (vem do QEMU), SVM, ExtApicSpace, IBS, SKINIT, WDT,
         * TOPOEXT, PerfCtr...; RDTSCP (o TSC_AUX seria o do host) */
        r[2] &= ~((1u << 1) | (1u << 2) | (1u << 3) | (1u << 9) | (1u << 10) | (1u << 12) |
                  (1u << 13) | (1u << 15) | (1u << 22) | (1u << 23) | (1u << 24) | (1u << 26) |
                  (1u << 27) | (1u << 28) | (1u << 29));
        r[3] &= ~((1u << 7) | (1u << 14) | (1u << 27));
        if (nv > 1) {
            r[2] |= 1u << 1; /* CmpLegacy: a contagem do CPUID 1 e de nucleos */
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
        r[1] &= 0; /* sem IBPB/SSBD anunciados: os MSRs nao vao ao host */
        r[2] = 0;
        r[3] = 0;
        if (nv > 1) {
            uint32_t bits = 0;
            while ((1u << bits) < (uint32_t)nv) {
                bits++;
            }
            r[2] = (uint32_t)(nv - 1) | (bits << 12);
        }
        break;
    default:
        r[0] = r[1] = r[2] = r[3] = 0;
    }
}

/* ---------- MSR ---------- */
static uint64_t *msr_slot(AccelCPUState *a, uint32_t m, bool create)
{
    int i;
    for (i = 0; i < a->nmsr; i++) {
        if (a->msr_id[i] == m) {
            return &a->msr_val[i];
        }
    }
    if (!create || a->nmsr >= NMSR) {
        return NULL;
    }
    a->msr_id[a->nmsr] = m;
    a->msr_val[a->nmsr] = 0;
    return &a->msr_val[a->nmsr++];
}

static void msr_unknown(uint32_t m, int write, uint64_t v)
{
    static uint32_t seen[128];
    static int nseen;
    int i;
    for (i = 0; i < nseen; i++) {
        if (seen[i] == m) {
            return;
        }
    }
    if (nseen < 128) {
        seen[nseen++] = m;
    }
    svm_log("sodosvm: MSR %x %s (%llx): sem efeito\n", m, write ? "gravado" : "lido",
            (unsigned long long)v);
}

/* 0 = ok; -1 = #GP */
static int svm_rdmsr(CPUState *cs, uint32_t m, uint64_t *val)
{
    AccelCPUState *a = cs->accel;
    X86CPU *x86 = X86_CPU(cs);
    uint64_t *p;

    if (g_hyperv && (m >> 16) == 0x4000 && hv_rdmsr(cs, m, val)) {
        return 0;
    }
    switch (m) {
    case MSR_IA32_TSC:
        *val = hrdtsc() + V64(a, C_TSC_OFFSET);
        return 0;
    case MSR_IA32_APICBASE:
        bql_lock();
        *val = cpu_get_apic_base(x86->apic_state);
        bql_unlock();
        return 0;
    case MSR_EFER:
        *val = V64(a, S_EFER) & ~EFER_SVME;
        return 0;
    case MSR_PAT:
        *val = V64(a, S_GPAT);
        return 0;
    case MSR_MTRRcap:
        *val = 0x508; /* WC, MTRR fixos, 8 variaveis (sem efeito: vale o do host) */
        return 0;
    case MSR_MCG_CAP:
    case MSR_MCG_STATUS:
    case 0x8B: /* versao do microcodigo */
        *val = 0;
        return 0;
    case HMSR_VM_CR:
        *val = 1u << 4; /* SVMDIS: sem SVM aninhado */
        return 0;
    }
    if (m >= MSR_APIC_START && m <= MSR_APIC_END) {
        /* x2APIC: o APIC do QEMU (recusa fora do modo x2APIC -> #GP) */
        int r;
        bql_lock();
        r = apic_msr_read((int)(m - MSR_APIC_START), val);
        bql_unlock();
        return r < 0 ? -1 : 0;
    }
    p = msr_slot(a, m, false);
    if (!p) {
        msr_unknown(m, 0, 0);
        *val = 0;
        return 0;
    }
    *val = *p;
    return 0;
}

static int svm_wrmsr(CPUState *cs, uint32_t m, uint64_t val)
{
    AccelCPUState *a = cs->accel;
    X86CPU *x86 = X86_CPU(cs);
    uint64_t *p;

    if (g_hyperv && (m >> 16) == 0x4000 && hv_wrmsr(cs, m, val)) {
        return 0;
    }
    switch (m) {
    case MSR_IA32_TSC:
        V64(a, C_TSC_OFFSET) = val - hrdtsc();
        V32(a, C_CLEAN) = 0;
        return 0;
    case MSR_IA32_APICBASE:
        bql_lock();
        cpu_set_apic_base(x86->apic_state, val);
        bql_unlock();
        return 0;
    case MSR_EFER:
        V64(a, S_EFER) = (val & ~(1ull << 10)) | (V64(a, S_EFER) & (1ull << 10)) | EFER_SVME;
        V32(a, C_CLEAN) = 0;
        return 0;
    case MSR_PAT:
        V64(a, S_GPAT) = val;
        V32(a, C_CLEAN) = 0;
        return 0;
    case 0x49: /* PRED_CMD */
        return 0;
    }
    if (m >= MSR_APIC_START && m <= MSR_APIC_END) {
        int r;
        bql_lock();
        r = apic_msr_write((int)(m - MSR_APIC_START), val);
        bql_unlock();
        return r < 0 ? -1 : 0;
    }
    p = msr_slot(a, m, true);
    if (!p) {
        msr_unknown(m, 1, val);
        return 0;
    }
    if (!*p && val) {
        msr_unknown(m, 1, val);
    }
    *p = val;
    return 0;
}

/* ---------- eventos ---------- */
static void inject_exc(AccelCPUState *a, int vec, int has_err, uint32_t err)
{
    uint64_t e = (uint64_t)vec | EVT_EXC | EVT_VALID;
    if (has_err) {
        e |= EVT_EV | ((uint64_t)err << 32);
    }
    V64(a, C_EVENTINJ) = e;
}

static bool exc_has_error(int vec)
{
    return vec == 8 || (vec >= 10 && vec <= 14) || vec == 17 || vec == 21 || vec == 29 || vec == 30;
}

/* ---------- emulador (MMIO, ROM, I/O de string) ---------- */
static void emu_read_segment_descriptor(CPUState *cpu, struct x86_segment_descriptor *desc,
                                        enum X86Seg seg)
{
    CPUX86State *env = cpu_env(cpu);
    SegmentCache *s = seg == R_LDTR ? &env->ldt : seg == R_TR ? &env->tr : &env->segs[seg];
    uint32_t at = ((s->flags >> 8) & 0xFF) | ((s->flags >> 12) & 0xF00);
    uint32_t limit = s->limit;

    memset(desc, 0, sizeof *desc);
    if (at & 0x800) { /* G: o descritor guarda o limite em paginas */
        limit >>= 12;
    }
    x86_set_segment_limit(desc, limit);
    x86_set_segment_base(desc, (uint32_t)s->base);
    desc->type = at & 15;
    desc->s = (at >> 4) & 1;
    desc->dpl = (at >> 5) & 3;
    desc->p = (at >> 7) & 1;
    desc->avl = (at >> 8) & 1;
    desc->l = (at >> 9) & 1;
    desc->db = (at >> 10) & 1;
    desc->g = (at >> 11) & 1;
}

static void emu_handle_io(CPUState *cpu, uint16_t port, void *buffer, int direction, int size, int count)
{
    uint8_t *ptr = buffer;
    int i;
    for (i = 0; i < count; i++) {
        address_space_rw(&address_space_io, port, MEMTXATTRS_UNSPECIFIED, ptr, size, direction);
        ptr += size;
    }
}

static target_ulong emu_read_cr(CPUState *cpu, int cr)
{
    CPUX86State *env = cpu_env(cpu);
    if (cr == 8) {
        return cpu->accel->tpr;
    }
    return env->cr[cr];
}

static bool emu_rdmsr(CPUState *cs)
{
    CPUX86State *env = cpu_env(cs);
    uint64_t v;
    if (svm_rdmsr(cs, (uint32_t)env->regs[R_ECX], &v)) {
        x86_emul_raise_exception(env, EXCP0D_GPF, 0);
        return 1;
    }
    env->regs[R_EAX] = (uint32_t)v;
    env->regs[R_EDX] = (uint32_t)(v >> 32);
    return 0;
}

static bool emu_wrmsr(CPUState *cs)
{
    CPUX86State *env = cpu_env(cs);
    uint64_t v = ((uint64_t)(uint32_t)env->regs[R_EDX] << 32) | (uint32_t)env->regs[R_EAX];
    if (svm_wrmsr(cs, (uint32_t)env->regs[R_ECX], v)) {
        x86_emul_raise_exception(env, EXCP0D_GPF, 0);
        return 1;
    }
    return 0;
}

static bool emu_is_protected_mode(CPUState *cpu)
{
    return cpu_env(cpu)->cr[0] & CR0_PE_MASK;
}

static bool emu_is_long_mode(CPUState *cpu)
{
    return cpu_env(cpu)->efer & MSR_EFER_LMA;
}

static bool emu_is_user_mode(CPUState *cpu)
{
    return (cpu_env(cpu)->hflags & HF_CPL_MASK) == 3;
}

static const struct x86_emul_ops svm_emul_ops = {
    .read_segment_descriptor = emu_read_segment_descriptor,
    .handle_io = emu_handle_io,
    .read_cr = emu_read_cr,
    .simulate_rdmsr = emu_rdmsr,
    .simulate_wrmsr = emu_wrmsr,
    .is_protected_mode = emu_is_protected_mode,
    .is_long_mode = emu_is_long_mode,
    .is_user_mode = emu_is_user_mode,
};

/* Emula a instrucao em RIP (a que saiu por NPF ou I/O de string). 0 ok. */
static int svm_emulate(CPUState *cs)
{
    CPUX86State *env = cpu_env(cs);
    AccelCPUState *a = cs->accel;
    struct x86_decode decode = { 0 };
    uint64_t rip0;

    svm_get_registers(cs);
    rip0 = env->eip;
    env->exception_injected = 0;
    decode_instruction(env, &decode);
    if (env->exception_injected) {
        goto exc;
    }
    if (!exec_instruction(env, &decode)) {
        svm_log("sodosvm: instrucao nao emulada em %llx (cmd %d, %02x %02x %02x %02x)\n",
                (unsigned long long)rip0, decode.cmd, decode.opcode[0], decode.opcode[1],
                decode.opcode[2], decode.opcode[3]);
        return -1;
    }
exc:
    if (env->exception_injected) {
        int vec = env->exception_nr;
        env->exception_injected = 0;
        env->eip = rip0;
        if (vec == EXCP0E_PAGE) {
            /* o emulador poe o endereco no cr[2] (leitura) ou no payload (escrita) */
            if (env->exception_has_payload) {
                env->cr[2] = env->exception_payload;
                env->exception_has_payload = 0;
            }
        }
        svm_set_registers(cs);
        inject_exc(a, vec, exc_has_error(vec), env->error_code);
        return 0;
    }
    svm_set_registers(cs);
    return 0;
}

/* ---------- laco da vCPU ---------- */
static void svm_vcpu_pre_run(CPUState *cpu)
{
    CPUX86State *env = cpu_env(cpu);
    AccelCPUState *a = cpu->accel;
    X86CPU *x86 = X86_CPU(cpu);
    uint64_t eii;

    bql_lock();
    a->tpr = cpu_get_apic_tpr(x86->apic_state) & 0xF;
    V64(a, C_VINTR) = (V64(a, C_VINTR) & ~0xFull) | a->tpr;

    if (cpu->interrupt_request & (CPU_INTERRUPT_INIT | CPU_INTERRUPT_TPR)) {
        cpu->exit_request = 1;
    }
    if (cpu->interrupt_request & CPU_INTERRUPT_SMI) {
        cpu->interrupt_request &= ~CPU_INTERRUPT_SMI;
    }

    eii = V64(a, C_EXITINTINFO);
    if (V64(a, C_EVENTINJ) & EVT_VALID) {
        /* ja tem um evento (excecao do emulador, ou um que nao entrou) */
    } else if (eii & EVT_VALID) {
        /* evento que a saida interrompeu: entrega de novo */
        V64(a, C_EVENTINJ) = eii;
        V64(a, C_EXITINTINFO) = 0;
    } else if (cpu->interrupt_request & CPU_INTERRUPT_NMI) {
        cpu->interrupt_request &= ~CPU_INTERRUPT_NMI;
        V64(a, C_EVENTINJ) = 2 | EVT_NMI | EVT_VALID;
    } else if (cpu->interrupt_request & CPU_INTERRUPT_HARD) {
        if ((V64(a, S_RFLAGS) & IF_MASK) && !(V64(a, C_INT_STATE) & 1)) {
            int vec;
            cpu->interrupt_request &= ~CPU_INTERRUPT_HARD;
            vec = cpu_get_pic_interrupt(env);
            if (vec >= 0) {
                V64(a, C_EVENTINJ) = (uint64_t)(vec & 0xFF) | EVT_INTR | EVT_VALID;
                ST(cpu).inj++;
            }
            V64(a, C_VINTR) &= ~(1ull << 8);
            V32(a, C_INTERCEPT1) &= ~I1_VINTR;
        } else {
            /* janela de interrupcao: V_IRQ e sai em VINTR quando a VM aceitar */
            V64(a, C_VINTR) |= (1ull << 8) | (0xFull << 16) | (1ull << 20);
            V32(a, C_INTERCEPT1) |= I1_VINTR;
        }
    }
    bql_unlock();
}

static void svm_vcpu_post_run(CPUState *cpu)
{
    CPUX86State *env = cpu_env(cpu);
    AccelCPUState *a = cpu->accel;
    X86CPU *x86 = X86_CPU(cpu);
    uint8_t tpr;

    a->r.gpr[R_EAX] = V64(a, S_RAX);
    a->r.gpr[R_ESP] = V64(a, S_RSP);
    env->eflags = V64(a, S_RFLAGS);
    tpr = V64(a, C_VINTR) & 0xF;
    if (tpr != a->tpr) {
        a->tpr = tpr;
        bql_lock();
        cpu_set_apic_tpr(x86->apic_state, tpr);
        bql_unlock();
    }
}

static uint64_t next_rip(AccelCPUState *a, int len)
{
    /* Pular a instrucao encerra a sombra do STI/MOV SS: sem isso o "sti; hlt"
     * do SeaBIOS ficava com a sombra ligada e nenhuma IRQ entrava. */
    V64(a, C_INT_STATE) &= ~1ull;
    if (g_nrips) {
        return V64(a, C_NRIP);
    }
    return V64(a, S_RIP) + len;
}

static int svm_handle_halted(CPUState *cpu)
{
    int ret = 0;
    bql_lock();
    if (!((cpu->interrupt_request & CPU_INTERRUPT_HARD) && (cpu_env(cpu)->eflags & IF_MASK)) &&
        !(cpu->interrupt_request & CPU_INTERRUPT_NMI)) {
        cpu->exception_index = EXCP_HLT;
        cpu->halted = true;
        ret = 1;
    }
    bql_unlock();
    return ret;
}

static int svm_handle_io(CPUState *cpu)
{
    AccelCPUState *a = cpu->accel;
    uint64_t i1 = V64(a, C_EXITINFO1);
    uint16_t port = (uint16_t)(i1 >> 16);
    int size = (i1 & 0x10) ? 1 : (i1 & 0x20) ? 2 : 4;

    if (i1 & 4) { /* INS/OUTS (com ou sem REP): pelo emulador */
        return svm_emulate(cpu);
    }
    if (i1 & 1) {
        uint32_t val = 0;
        address_space_rw(&address_space_io, port, MEMTXATTRS_UNSPECIFIED, &val, size, false);
        if (size == 4) {
            a->r.gpr[R_EAX] = val;
        } else if (size == 2) {
            a->r.gpr[R_EAX] = (a->r.gpr[R_EAX] & ~0xFFFFull) | (val & 0xFFFF);
        } else {
            a->r.gpr[R_EAX] = (a->r.gpr[R_EAX] & ~0xFFull) | (val & 0xFF);
        }
    } else {
        uint32_t val = (uint32_t)a->r.gpr[R_EAX];
        address_space_rw(&address_space_io, port, MEMTXATTRS_UNSPECIFIED, &val, size, true);
    }
    V64(a, S_RIP) = V64(a, C_EXITINFO2);
    return 0;
}

static void svm_dump(CPUState *cpu, const char *why)
{
    AccelCPUState *a = cpu->accel;
    svm_log("sodosvm: %s (vCPU %d): saida %llx info %llx %llx rip %llx cs %x:%llx cr0 %llx cr3 %llx "
            "cr4 %llx efer %llx rflags %llx\n",
            why, cpu->cpu_index, (unsigned long long)V64(a, C_EXITCODE),
            (unsigned long long)V64(a, C_EXITINFO1), (unsigned long long)V64(a, C_EXITINFO2),
            (unsigned long long)V64(a, S_RIP), V16(a, S_CS), (unsigned long long)V64(a, S_CS + 8),
            (unsigned long long)V64(a, S_CR0), (unsigned long long)V64(a, S_CR3),
            (unsigned long long)V64(a, S_CR4), (unsigned long long)V64(a, S_EFER),
            (unsigned long long)V64(a, S_RFLAGS));
}

/* 0 = segue no laco; 1 = sai para o QEMU; -1 = erro fatal */
static int svm_handle_exit(CPUState *cpu)
{
    AccelCPUState *a = cpu->accel;
    uint64_t code = V64(a, C_EXITCODE);
    int ret = 0;

    switch (code) {
    case EX_INTR:
    case EX_NMI:
        break;
    case EX_VINTR:
        V64(a, C_VINTR) &= ~(1ull << 8);
        V32(a, C_INTERCEPT1) &= ~I1_VINTR;
        break;
    case EX_CPUID: {
        uint32_t r[4];
        svm_cpuid(cpu, (uint32_t)a->r.gpr[R_EAX], (uint32_t)a->r.gpr[R_ECX], r);
        a->r.gpr[R_EAX] = r[0];
        a->r.gpr[R_EBX] = r[1];
        a->r.gpr[R_ECX] = r[2];
        a->r.gpr[R_EDX] = r[3];
        V64(a, S_RIP) = next_rip(a, 2);
        break;
    }
    case EX_HLT:
        V64(a, S_RIP) = next_rip(a, 1);
        cpu_env(cpu)->hflags &= ~HF_INHIBIT_IRQ_MASK;
        ret = svm_handle_halted(cpu);
        break;
    case EX_IOIO:
        if (svm_handle_io(cpu)) {
            svm_dump(cpu, "I/O nao emulado");
            ret = -1;
        }
        break;
    case EX_MSR: {
        uint32_t m = (uint32_t)a->r.gpr[R_ECX];
        int bad;
        if (V64(a, C_EXITINFO1) & 1) {
            bad = svm_wrmsr(cpu, m, (a->r.gpr[R_EAX] & 0xFFFFFFFFull) | (a->r.gpr[R_EDX] << 32));
        } else {
            uint64_t v = 0;
            bad = svm_rdmsr(cpu, m, &v);
            if (!bad) {
                a->r.gpr[R_EAX] = v & 0xFFFFFFFFull;
                a->r.gpr[R_EDX] = v >> 32;
            }
        }
        if (bad) {
            static int nbad;
            if (g_stats && nbad++ < 80) {
                char b[160];
                snprintf(b, sizeof b, "sodosvm: vcpu %d MSR %x recusado (%s %llx) rip %llx\n",
                         cpu->cpu_index, m, (V64(a, C_EXITINFO1) & 1) ? "wr" : "rd",
                         (unsigned long long)((a->r.gpr[R_EAX] & 0xFFFFFFFFull) | (a->r.gpr[R_EDX] << 32)),
                         (unsigned long long)V64(a, S_RIP));
                k_dbg(b, (int)strlen(b));
            }
            inject_exc(a, 13, 1, 0);
        } else {
            V64(a, S_RIP) = next_rip(a, 2);
        }
        break;
    }
    case EX_XSETBV: {
        uint64_t val = (a->r.gpr[R_EAX] & 0xFFFFFFFFull) | (a->r.gpr[R_EDX] << 32);
        if ((uint32_t)a->r.gpr[R_ECX] != 0 || !(val & 1) || (val & ~g_host_xcr0) ||
            ((val & 4) && !(val & 2))) {
            inject_exc(a, 13, 1, 0);
        } else {
            a->r.guest_xcr0 = val;
            V64(a, S_RIP) = next_rip(a, 3);
        }
        break;
    }
    case EX_NPF:
        if (V64(a, C_EXITINFO1) & (1ull << 33)) {
            svm_dump(cpu, "NPF na tabela de paginas da VM (fora da RAM)");
            ret = -1;
            break;
        }
        if (svm_emulate(cpu)) {
            svm_dump(cpu, "MMIO nao emulado");
            ret = -1;
        }
        break;
    case EX_SHUTDOWN:
        svm_dump(cpu, "triple fault: reinicia a VM");
        qemu_system_reset_request(SHUTDOWN_CAUSE_GUEST_RESET);
        cpu->exception_index = EXCP_INTERRUPT;
        ret = 1;
        break;
    case EX_VMMCALL:
        if (g_hyperv) {
            /* hypercall do Hyper-V (RCX = codigo): nenhuma esta anunciada */
            if (g_stats && g_hv_ncalls < 40) {
                svm_log("sodosvm: vcpu %d hypercall %llx\n", cpu->cpu_index,
                        (unsigned long long)a->r.gpr[R_ECX]);
            }
            g_hv_ncalls++;
            a->r.gpr[R_EAX] = HV_STATUS_INVALID_HYPERCALL_CODE;
            V64(a, S_RIP) = next_rip(a, 3);
            break;
        }
        inject_exc(a, 6, 0, 0); /* #UD */
        break;
    case EX_MONITOR: case EX_MWAIT:
    case EX_VMRUN: case EX_VMLOAD: case EX_VMSAVE:
    case EX_STGI: case EX_CLGI: case EX_SKINIT: case EX_INVLPGA:
        inject_exc(a, 6, 0, 0); /* #UD */
        break;
    case EX_INVALID:
        svm_dump(cpu, "VMRUN recusou o estado da VM");
        ret = -1;
        break;
    default:
        if (code >= 0x40 && code < 0x60) {
            /* stats=on: excecao do convidado interceptada; anota e devolve */
            static int nexc;
            int vec = (int)code - 0x40;
            uint32_t err = (uint32_t)V64(a, C_EXITINFO1);
            if (nexc++ < 60) {
                CPUX86State *env = cpu_env(cpu);
                uint8_t ins[16];
                char b[200];
                if (!a->dirty) {
                    svm_get_registers(cpu);
                }
                memset(ins, 0, sizeof ins);
                x86_read_mem(cpu, ins, env->segs[R_CS].base + env->eip, sizeof ins);
                snprintf(b, sizeof b, "sodosvm: vcpu %d excecao %d err %x rip %llx rcx %llx: "
                         "%02x %02x %02x %02x %02x %02x %02x %02x %02x %02x\n", cpu->cpu_index,
                         vec, err, (unsigned long long)env->eip,
                         (unsigned long long)env->regs[R_ECX], ins[0], ins[1], ins[2], ins[3],
                         ins[4], ins[5], ins[6], ins[7], ins[8], ins[9]);
                k_dbg(b, (int)strlen(b));
            }
            if (vec == 3 || vec == 4) { /* INT3/INTO: o convidado espera o RIP seguinte */
                V64(a, S_RIP) = V64(a, C_NRIP);
            }
            if (vec == 7 && nexc < 60) { /* #NM e comum (FPU preguicosa): nao conta */
                nexc--;
            }
            inject_exc(a, vec, exc_has_error(vec), err);
            break;
        }
        svm_dump(cpu, "saida inesperada");
        ret = -1;
    }
    return ret;
}

static int svm_vcpu_loop(CPUState *cpu)
{
    AccelCPUState *a = cpu->accel;
    X86CPU *x86 = X86_CPU(cpu);
    CPUX86State *env = &x86->env;
    int ret = 0;

    if (cpu->interrupt_request & CPU_INTERRUPT_INIT) {
        if (!a->dirty) {
            svm_get_registers(cpu);
            a->dirty = true;
        }
        do_cpu_init(x86);
        ST(cpu).init++;
        a->fpu_reset = true;
        V64(a, C_EVENTINJ) = 0;
        V64(a, C_EXITINTINFO) = 0;
    }
    if (cpu->interrupt_request & CPU_INTERRUPT_POLL) {
        cpu->interrupt_request &= ~CPU_INTERRUPT_POLL;
        apic_poll_irq(x86->apic_state);
    }
    if (((cpu->interrupt_request & CPU_INTERRUPT_HARD) && (env->eflags & IF_MASK)) ||
        (cpu->interrupt_request & CPU_INTERRUPT_NMI)) {
        cpu->halted = false;
    }
    if (cpu->interrupt_request & CPU_INTERRUPT_SIPI) {
        if (!a->dirty) {
            svm_get_registers(cpu);
            a->dirty = true;
        }
        do_cpu_sipi(x86);
        ST(cpu).sipi++;
    }
    if (cpu->interrupt_request & CPU_INTERRUPT_TPR) {
        cpu->interrupt_request &= ~CPU_INTERRUPT_TPR;
        if (!a->dirty) {
            svm_get_registers(cpu);
            a->dirty = true;
        }
        apic_handle_tpr_access_report(x86->apic_state, env->eip, env->tpr_access_type);
    }
    if (cpu->halted) {
        cpu->exception_index = EXCP_HLT;
        qatomic_set(&cpu->exit_request, false);
        return 0;
    }

    bql_unlock();
    cpu_exec_start(cpu);

    do {
        int c = k_thread_cpu();
        if (c != a->host_cpu) {
            /* nao devia: a thread esta presa. Liga o SVM onde ela estiver. */
            if (svm_enable_here() < 0) {
                ret = -1;
                break;
            }
            a->host_cpu = c;
            a->host_apic = host_apic_here();
            V8(a, C_TLB_CTL) = 1;
        }
        a->r.hsave_pa = (uint64_t)(uintptr_t)g_hsave[c];
        if (a->dirty) {
            svm_set_registers(cpu);
            a->dirty = false;
        }
        svm_vcpu_pre_run(cpu);
        if (a->npt_gen != g_npt_gen) {
            a->npt_gen = g_npt_gen;
            V8(a, C_TLB_CTL) = 1;
        }
        V64(a, S_RAX) = a->r.gpr[R_EAX];
        V64(a, S_RSP) = a->r.gpr[R_ESP];

        __atomic_store_n(&a->in_guest, 1, __ATOMIC_SEQ_CST);
        __atomic_store_n(&a->r.kick, 0, __ATOMIC_SEQ_CST);
        if (qatomic_read(&cpu->exit_request)) {
            __atomic_store_n(&a->in_guest, 0, __ATOMIC_SEQ_CST);
            cpu->exception_index = EXCP_INTERRUPT;
            ret = 1;
            break;
        }
        if (sodosvm_svm_enter(&a->r)) {
            /* kick: nem entrou */
            __atomic_store_n(&a->in_guest, 0, __ATOMIC_SEQ_CST);
            cpu->exception_index = EXCP_INTERRUPT;
            ret = 1;
            break;
        }
        __atomic_store_n(&a->in_guest, 0, __ATOMIC_SEQ_CST);
        a->exits++;
        V8(a, C_TLB_CTL) = 0;
        V32(a, C_CLEAN) = 0; /* tudo sujo: o C mexe em qualquer campo entre as entradas */
        V64(a, C_EVENTINJ) = 0;
        svm_vcpu_post_run(cpu);
        if (g_stats) {
            svm_stats(cpu, V64(a, C_EXITCODE));
        }
        ret = svm_handle_exit(cpu);
    } while (ret == 0);
    ST(cpu).sai++;

    cpu_exec_end(cpu);
    bql_lock();
    qatomic_set(&cpu->exit_request, false);
    return ret < 0;
}

/* ---------- vCPU: criacao ---------- */
static void svm_vmcb_init(AccelCPUState *a, int idx)
{
    V32(a, C_INTERCEPT1) = I1_INTR | I1_NMI | I1_CPUID | I1_HLT | I1_INVLPGA | I1_IOIO | I1_MSR |
                           I1_SHUTDOWN;
    V32(a, C_INTERCEPT2) = I2_VMRUN | I2_VMMCALL | I2_VMLOAD | I2_VMSAVE | I2_STGI | I2_CLGI |
                           I2_SKINIT | I2_MONITOR | I2_MWAIT | I2_XSETBV;
    if (g_stats) { /* #UD #DF #SS #GP #AC #XM: anotados no SERIAL.LOG */
        V32(a, C_INTERCEPT_EXC) = (1u << 0) | (1u << 1) | (1u << 3) | (1u << 4) | (1u << 6) |
                                  (1u << 7) | (1u << 8) | (1u << 10) | (1u << 11) | (1u << 12) |
                                  (1u << 13) | (1u << 16) | (1u << 17) | (1u << 18) | (1u << 19);
    }
    V64(a, C_IOPM) = (uint64_t)(uintptr_t)g_iopm;
    V64(a, C_MSRPM) = (uint64_t)(uintptr_t)g_msrpm;
    V64(a, C_TSC_OFFSET) = g_tsc_offset;
    V32(a, C_ASID) = 0x20 + idx; /* o WSL usa o 1 */
    V8(a, C_TLB_CTL) = 1;
    V64(a, C_VINTR) = 1ull << 24; /* V_INTR_MASKING */
    V64(a, C_NP_ENABLE) = 1;
    V64(a, C_NCR3) = (uint64_t)(uintptr_t)g_npt;
    V32(a, C_CLEAN) = 0;
}

static int svm_pick_cpu(int idx)
{
    /* -accel sodosvm,cpu=N (o shell do SODOS nao passa ambiente; o getenv do
     * port le o /d/\\SODOS\\ENV.TXT, que vale para todos os programas) */
    char *s = getenv("SODOSVM_CPU");
    int ncpu = k_cpu_count(), c;
    if (s && *s) {
        g_cpu_base = atoi(s);
    }
    c = g_cpu_base - idx;
    if (c < 1 || c >= ncpu) {
        return -1;
    }
    return c;
}

static int sodosvm_init_vcpu(CPUState *cpu)
{
    AccelCPUState *a = halloc(sizeof(AccelCPUState));
    int want = svm_pick_cpu(cpu->cpu_index), tid, i;

    if (want < 0) {
        svm_log("sodosvm: sem CPU do SODOS para a vCPU %d (SODOSVM_CPU=%d, %d CPUs)\n",
                cpu->cpu_index, g_cpu_base, k_cpu_count());
        return -1;
    }
    tid = k_thread_self();
    if (tid <= 0 || k_thread_affinity(tid, 1u << want) < 0) {
        svm_log("sodosvm: a vCPU %d nao e uma k_thread (falta SET FFTHREADS=1?)\n", cpu->cpu_index);
        return -1;
    }
    for (i = 0; i < 1000 && k_thread_cpu() != want; i++) {
        k_thread_yield();
    }
    if (k_thread_cpu() != want) {
        svm_log("sodosvm: a vCPU %d nao foi para a CPU %d\n", cpu->cpu_index, want);
        return -1;
    }
    if (svm_enable_here() < 0) {
        return -1;
    }
    a->host_cpu = want;
    a->host_apic = host_apic_here();
    a->vmcb = halloc(4096);
    a->r.guest_fpu = halloc(16384);
    a->r.host_fpu = halloc(16384);
    a->r.host_save_pa = (uint64_t)(uintptr_t)halloc(4096);
    a->r.vmcb_pa = (uint64_t)(uintptr_t)a->vmcb;
    a->r.use_xsave = (uint64_t)g_use_xsave;
    a->r.host_xcr0 = g_host_xcr0;
    a->r.hsave_pa = (uint64_t)(uintptr_t)g_hsave[want];
    fpu_init(a);
    svm_vmcb_init(a, cpu->cpu_index);
    a->dirty = true;
    cpu_env(cpu)->emu_mmio_buf = g_new(char, 4096);
    cpu->accel = a;
    svm_log("sodosvm: vCPU %d na CPU %d do SODOS (APIC %u)\n", cpu->cpu_index, want, a->host_apic);
    return 0;
}

static int sodosvm_vcpu_exec(CPUState *cpu)
{
    int ret, fatal;
    while (1) {
        if (cpu->exception_index >= EXCP_INTERRUPT) {
            ret = cpu->exception_index;
            cpu->exception_index = -1;
            break;
        }
        fatal = svm_vcpu_loop(cpu);
        if (fatal) {
            error_report("sodosvm: a vCPU %d parou (detalhes acima e na serial)", cpu->cpu_index);
            qemu_system_guest_panicked(NULL);
            cpu->exception_index = EXCP_HLT;
            cpu->halted = true;
            ret = EXCP_HLT;
            break;
        }
    }
    return ret;
}

/* ---------- sincronizacao com o env (monitor, reset, INIT) ---------- */
static void do_svm_synchronize_state(CPUState *cpu, run_on_cpu_data arg)
{
    svm_get_registers(cpu);
    cpu->accel->dirty = true;
}

static void do_svm_synchronize_post_reset(CPUState *cpu, run_on_cpu_data arg)
{
    AccelCPUState *a = cpu->accel;
    a->fpu_reset = true;
    V64(a, C_EVENTINJ) = 0;
    V64(a, C_EXITINTINFO) = 0;
    /* Reset da VM (o Reiniciar do Windows, o reinicio de uma atualizacao):
     * o TSC volta a zero e a pagina de assistencia do Hyper-V se desliga,
     * como numa maquina que acabou de ligar (sodosvm_cpu_synchronize_post_reset). */
    a->hv_assist = 0;
    V64(a, C_TSC_OFFSET) = g_tsc_offset;
    svm_set_registers(cpu);
    a->dirty = false;
}

static void do_svm_synchronize_post_init(CPUState *cpu, run_on_cpu_data arg)
{
    svm_set_registers(cpu);
    cpu->accel->dirty = false;
}

static void do_svm_synchronize_pre_loadvm(CPUState *cpu, run_on_cpu_data arg)
{
    cpu->accel->dirty = true;
}

static void sodosvm_cpu_synchronize_state(CPUState *cpu)
{
    if (cpu->accel && !cpu->accel->dirty) {
        run_on_cpu(cpu, do_svm_synchronize_state, RUN_ON_CPU_NULL);
    }
}

/* 18/12/2026: um Windows que reiniciava dentro do mesmo QEMU (o reinicio de
 * uma atualizacao) parava no logo, sem ler o disco: o estado do Hyper-V do
 * boot anterior (pagina de hypercall, TSC de referencia, VP assist) seguia
 * ligado e o TSC nao voltava a zero. A vCPU 0 vem primeiro no
 * cpu_synchronize_all_post_reset: ela zera o que e da VM inteira, e cada vCPU
 * pega o TSC novo no do_svm_synchronize_post_reset. */
static void sodosvm_cpu_synchronize_post_reset(CPUState *cpu)
{
    if (cpu->cpu_index == 0) {
        g_tsc_offset = -hrdtsc();
        if (g_hyperv && (g_hv_os_id || g_hv_hypercall || g_hv_ref_tsc)) {
            svm_log("sodosvm: reset da VM: Hyper-V desligado (os %llx hypercall %llx ref_tsc %llx), TSC em zero\n",
                    (unsigned long long)g_hv_os_id, (unsigned long long)g_hv_hypercall,
                    (unsigned long long)g_hv_ref_tsc);
        }
        g_hv_os_id = 0;
        g_hv_hypercall = 0;
        g_hv_ref_tsc = 0;
        g_hv_nnoted = 0;
    }
    run_on_cpu(cpu, do_svm_synchronize_post_reset, RUN_ON_CPU_NULL);
}

static void sodosvm_cpu_synchronize_post_init(CPUState *cpu)
{
    run_on_cpu(cpu, do_svm_synchronize_post_init, RUN_ON_CPU_NULL);
}

static void sodosvm_cpu_synchronize_pre_loadvm(CPUState *cpu)
{
    run_on_cpu(cpu, do_svm_synchronize_pre_loadvm, RUN_ON_CPU_NULL);
}

/* ---------- thread da vCPU ---------- */
static void *sodosvm_cpu_thread_fn(void *arg)
{
    CPUState *cpu = arg;
    int r;

    rcu_register_thread();
    bql_lock();
    qemu_thread_get_self(cpu->thread);
    cpu->thread_id = qemu_get_thread_id();
    current_cpu = cpu;

    r = sodosvm_init_vcpu(cpu);
    if (r < 0) {
        error_report("sodosvm: a vCPU %d nao subiu", cpu->cpu_index);
        exit(1);
    }
    cpu_thread_signal_created(cpu);
    qemu_guest_random_seed_thread_part2(cpu->random_seed);

    do {
        if (cpu_can_run(cpu)) {
            r = sodosvm_vcpu_exec(cpu);
            if (r == EXCP_DEBUG) {
                cpu_handle_guest_debug(cpu);
            }
        }
        while (cpu_thread_is_idle(cpu)) {
            qemu_cond_wait_bql(cpu->halt_cond);
        }
        qemu_wait_io_event_common(cpu);
    } while (!cpu->unplug || cpu_can_run(cpu));

    cpu_thread_signal_destroyed(cpu);
    bql_unlock();
    rcu_unregister_thread();
    return NULL;
}

static void sodosvm_start_vcpu_thread(CPUState *cpu)
{
    char name[VCPU_THREAD_NAME_SIZE];
    snprintf(name, sizeof name, "CPU %d/SODOSVM", cpu->cpu_index);
    qemu_thread_create(cpu->thread, name, sodosvm_cpu_thread_fn, cpu, QEMU_THREAD_JOINABLE);
}

/* Tira a vCPU da VM: o kick faz o svm-enter nao entrar e o IPI a tira de la. */
static void sodosvm_kick_vcpu_thread(CPUState *cpu)
{
    AccelCPUState *a = cpu->accel;
    qatomic_set(&cpu->exit_request, 1);
    smp_mb();
    if (!a) {
        return;
    }
    __atomic_store_n(&a->r.kick, 1, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&a->in_guest, __ATOMIC_SEQ_CST) && a->host_cpu != k_thread_cpu()) {
        host_ipi(a->host_apic);
    }
}

static void sodosvm_accel_ops_class_init(ObjectClass *oc, void *data)
{
    AccelOpsClass *ops = ACCEL_OPS_CLASS(oc);
    ops->create_vcpu_thread = sodosvm_start_vcpu_thread;
    ops->kick_vcpu_thread = sodosvm_kick_vcpu_thread;
    ops->synchronize_post_reset = sodosvm_cpu_synchronize_post_reset;
    ops->synchronize_post_init = sodosvm_cpu_synchronize_post_init;
    ops->synchronize_state = sodosvm_cpu_synchronize_state;
    ops->synchronize_pre_loadvm = sodosvm_cpu_synchronize_pre_loadvm;
}

static const TypeInfo sodosvm_accel_ops_type = {
    .name = ACCEL_OPS_NAME("sodosvm"),
    .parent = TYPE_ACCEL_OPS,
    .class_init = sodosvm_accel_ops_class_init,
    .abstract = true,
};

/* ---------- acelerador ---------- */
static void msrpm_pass(uint8_t *pm, uint32_t msr)
{
    uint32_t base;
    if (msr < 0x2000) {
        base = 0;
    } else if (msr >= 0xC0000000u && msr < 0xC0002000u) {
        base = 0x800, msr -= 0xC0000000u;
    } else if (msr >= 0xC0010000u && msr < 0xC0012000u) {
        base = 0x1000, msr -= 0xC0010000u;
    } else {
        return;
    }
    pm[base + msr / 4] &= (uint8_t)~(3u << ((msr % 4) * 2));
}

static int sodosvm_accel_init(MachineState *ms)
{
    char why[160];
    static const uint32_t pass[] = { 0xC0000081u, 0xC0000082u, 0xC0000083u, 0xC0000084u,
                                     0xC0000100u, 0xC0000101u, 0xC0000102u, 0x174, 0x175, 0x176 };
    unsigned k;

    /* Sem o kvmvapic: a ROM dele remenda os acessos ao TPR pela porta 0x7E e
     * conta com o TCG/KVM; aqui ficava em laco nessa porta (o V_TPR do SVM ja
     * cuida do TPR). Mesmo efeito de -global apic-common.vapic=off. */
    object_register_sugar_prop("apic-common", "vapic", "off", false);

    if (svm_check(why, sizeof why)) {
        error_report("sodosvm: %s", why);
        return -ENODEV;
    }
    g_npt = halloc(4096);
    g_iopm = halloc(12288);
    g_msrpm = halloc(8192);
    memset(g_iopm, 0xFF, 12288);
    memset(g_msrpm, 0xFF, 8192);
    for (k = 0; k < ARRAY_SIZE(pass); k++) {
        msrpm_pass(g_msrpm, pass[k]);
    }
    g_tsc_offset = -hrdtsc();
    if (g_hyperv && g_hvbit) {
        hv_tsc_calibrate();
    } else {
        g_hyperv = 0;
    }
    init_decoder();
    init_emu(&svm_emul_ops);
    memory_listener_register(&svm_memory_listener, &address_space_memory);
    svm_log("sodosvm: AMD-V pronto (NPT, decode assists %s, NRIP %s, XCR0 %llx)\n",
            g_decode_assist ? "sim" : "nao", g_nrips ? "sim" : "nao",
            (unsigned long long)g_host_xcr0);
    return 0;
}

int sodosvm_enabled(void);
int sodosvm_enabled(void)
{
    return sodosvm_allowed;
}

/* Opcoes: -accel sodosvm,cpu=9,stats=on */
static char *sodosvm_get_cpu(Object *obj, Error **errp)
{
    return g_strdup_printf("%d", g_cpu_base);
}

static void sodosvm_set_cpu(Object *obj, const char *v, Error **errp)
{
    g_cpu_base = atoi(v);
}

static bool sodosvm_get_stats(Object *obj, Error **errp)
{
    return g_stats;
}

static void sodosvm_set_stats(Object *obj, bool v, Error **errp)
{
    g_stats = v;
}

static bool sodosvm_get_hv(Object *obj, Error **errp)
{
    return g_hvbit;
}

static void sodosvm_set_hv(Object *obj, bool v, Error **errp)
{
    g_hvbit = v;
}

static bool sodosvm_get_hyperv(Object *obj, Error **errp)
{
    return g_hyperv;
}

static void sodosvm_set_hyperv(Object *obj, bool v, Error **errp)
{
    g_hyperv = v;
}

static bool sodosvm_get_dump(Object *obj, Error **errp)
{
    return g_dump;
}

static void sodosvm_set_dump(Object *obj, bool v, Error **errp)
{
    g_dump = v;
}

static void sodosvm_accel_class_init(ObjectClass *oc, void *data)
{
    AccelClass *ac = ACCEL_CLASS(oc);
    ac->name = "SODOSVM";
    ac->init_machine = sodosvm_accel_init;
    ac->allowed = &sodosvm_allowed;
    object_class_property_add_str(oc, "cpu", sodosvm_get_cpu, sodosvm_set_cpu);
    object_class_property_set_description(oc, "cpu",
        "CPU do SODOS da vCPU 0 (a vCPU i fica na cpu-i; padrao 9)");
    object_class_property_add_bool(oc, "stats", sodosvm_get_stats, sodosvm_set_stats);
    object_class_property_set_description(oc, "stats",
        "Uma linha por segundo no SERIAL.LOG com as saidas da VM");
    object_class_property_add_bool(oc, "hv", sodosvm_get_hv, sodosvm_set_hv);
    object_class_property_set_description(oc, "hv",
        "Bit 'hipervisor' no CPUID (off: o Windows usa o TSC no relogio)");
    object_class_property_add_bool(oc, "dump", sodosvm_get_dump, sodosvm_set_dump);
    object_class_property_set_description(oc, "dump",
        "Com stats: codigo e pilha da vCPU parada no mesmo RIP (lento)");
    object_class_property_add_bool(oc, "hyperv", sodosvm_get_hyperv, sodosvm_set_hyperv);
    object_class_property_set_description(oc, "hyperv",
        "Extensoes do Hyper-V: relogio pelo TSC, EOI/ICR por MSR, relaxed timing");
}

static const TypeInfo sodosvm_accel_type = {
    .name = ACCEL_CLASS_NAME("sodosvm"),
    .parent = TYPE_ACCEL,
    .class_init = sodosvm_accel_class_init,
};

static void sodosvm_type_init(void)
{
    type_register_static(&sodosvm_accel_type);
    type_register_static(&sodosvm_accel_ops_type);
}
type_init(sodosvm_type_init);
