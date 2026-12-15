/* vmm.h - Maquina virtual do WSL.EXE, AMD-V (SVM, vmm.c) ou Intel VT-x (VMX,
 * vmx.c): roda o kernel Linux do WSL2 com o ext4.vhdx do Ubuntu (ou a imagem
 * SODOS-Debian) como disco.
 *
 * O SODOS roda tudo em ring 0 com memoria em identidade, entao o proprio
 * programa executa VMRUN. Com uma vCPU (-s 1) a VM e um PC ISA bem simples,
 * sem ACPI nem APIC (o kernel sobe com nolapic acpi=off). Com -s N (so AMD)
 * cada vCPU tem um APIC local emulado e o ACPI traz a MADT, sem IOAPIC: os
 * dispositivos continuam no 8259, pela vCPU 0 (README, "Varias vCPUs"):
 *   - 8259 PIC (mestre/escravo), 8254 PIT (tick do Linux e calibracao do TSC)
 *   - 16550 UART em 0x3F8 (IRQ 4): o console (ttyS0)
 *   - CMOS RTC (hora)
 *   - PCI tipo 1: ponte 00:00.0 e virtio-blk moderno 00:01.0 (BAR0 MMIO, INTx
 *     IRQ 5). O kernel do WSL nao tem virtio-mmio por linha de comando, mas
 *     tem VIRTIO_PCI.
 * Disco: le do vhdx (via NTFS do SSD); escritas ficam numa camada em RAM
 * (copy-on-write) e somem quando a VM termina: o disco do Windows nunca e
 * gravado. */
#ifndef WSL_VMM_H
#define WSL_VMM_H
#include <stdint.h>
#include "../wslio.h"

/* ---------- configuracao ---------- */
typedef struct {
  uint32_t ram_mb;       /* RAM da VM */
  uint32_t cow_mb;       /* teto da camada de escrita em RAM */
  const uint8_t* kernel; /* bzImage */
  uint32_t kernel_len;
  const char* cmdline;
  const uint8_t* initrd; /* initrd (0 = sem); vai para o topo da RAM da VM */
  uint32_t initrd_len;
  wsl_io disk;           /* disco virtual (vhdx ou a imagem propria D:\APPS\VM) */
  /* disco persistente: as escritas vao para ca (ctx = disk.ctx) em vez da
   * camada em RAM, e o FLUSH do virtio chama disk_flush. 0 = so leitura. */
  int (*disk_write)(void* ctx, uint64_t off, const void* buf, uint32_t len);
  int (*disk_flush)(void* ctx);
  int cpu;               /* CPU do SODOS da vCPU 0 (-1 = ultima) */
  int nvcpu;             /* -s: vCPUs (1..VM_MAX_VCPU); a vCPU i fica na CPU cpu-i */
  uint32_t timeout_s;    /* 0 = sem limite */
  const char* input;     /* digitado no console depois do boot (pode ser 0) */
  const char* input_after; /* espera este texto na saida antes de digitar */
  int verbose;
  int net;               /* 1 = placa virtio-net com NAT (nat_init ja ligou) */
  struct wslbox* box;    /* WSL=1: caixa de comandos (segunda serial) */
  int service;           /* WSL=1: sai quando SET WSL=0; ao fundo nao prende a CPU0 */
  int blk2_disk;         /* -b: SSD (1..) da particao que vira /dev/vdb; 0 = sem */
  int blk2_part;         /* -b: particao (1..) na GPT desse SSD */
  int blk2_ro;           /* -b ...r: so leitura */
} vmm_config;

/* Checa AMD-V ou Intel VT-x. 0 ok; senao preenche why. */
int vmm_check(char* why, int max);
/* Sobe a VM e fica no console ate ela parar. Codigo: 0 desligou, 1 erro. */
int vmm_run(const vmm_config* cfg);

/* ---------- interno ---------- */

/* Registradores gerais na ordem da codificacao x86 (0=rax ... 15=r15). rax e
 * rsp vivem no VMCB; o resto fica aqui (svm.S salva/restaura). */
struct vcpu_regs {
  uint64_t gpr[16];
  uint64_t vmcb_pa;      /* +128 */
  uint64_t host_save_pa; /* +136 */
  void* guest_fpu;       /* +144 */
  void* host_fpu;        /* +152 */
  uint64_t guest_xcr0;   /* +160 */
  uint64_t host_xcr0;    /* +168 */
  uint64_t use_xsave;    /* +176 */
  /* so o VT-x (vmx.S): */
  uint64_t launched;     /* +184: 0 = VMLAUNCH, 1 = VMRESUME */
  uint8_t host_gdtr[16]; /* +192: sgdt do host (a saida deixa o limite em 0xFFFF) */
  uint8_t host_idtr[16]; /* +208 */
  /* so o AMD-V (svm.S): */
  volatile uint64_t kick; /* +224: != 0 = nao entra (algo novo para a vCPU); volta 1 */
  uint64_t hsave_pa;      /* +232: MSR VM_HSAVE_PA desta CPU (gravado a cada entrada) */
};
/* 0 = a VM rodou e saiu; 1 = nao entrou (kick) */
int svm_enter(struct vcpu_regs* r);
/* 0 = a VM rodou e saiu; 1 = VMLAUNCH/VMRESUME falhou (erro no VMCS) */
int vmx_enter(struct vcpu_regs* r);

/* Dispositivos (dev.c) */
struct vm;
void dev_init(struct vm* vm);
/* Liga a placa virtio-net ao NAT (nat_init ja deu certo). */
void dev_net_enable(struct vm* vm);
/* Porta de I/O. size 1/2/4. */
uint32_t dev_in(struct vm* vm, uint16_t port, int size);
void dev_out(struct vm* vm, uint16_t port, int size, uint32_t val);
/* MMIO fora da RAM. 1 tratado. */
int dev_mmio(struct vm* vm, uint64_t gpa, int size, int write, uint64_t* val);
/* Relogios e entrada; chamada a cada saida da VM. */
void dev_poll(struct vm* vm, uint64_t tsc);
/* TSC do proximo evento dos dispositivos (~0 = nenhum). */
uint64_t dev_next_event(struct vm* vm);
/* PIC: proximo vetor a injetar (-1 nenhum) e confirmacao da entrega. */
int pic_pending_vector(struct vm* vm);
void pic_ack(struct vm* vm, int vector);
void pic_set_irq(struct vm* vm, int irq, int level);

#define UART_RING 65536
#define VM_MAX_CHUNKS 1024 /* 64 GB em pedacos de 64 MB */
#define VM_MAX_VCPU 8      /* KT_CPU_MAX do kernel; a CPU0 e do WIN */
struct vcpu;
struct vm {
  /* memoria */
  uint8_t* ram;   /* host (== fisico): o pedaco 0 (gpa 0...) */
  uint64_t ram_size;
  /* A RAM vem em pedacos de 2^ch_shift bytes (o heap alto nem sempre tem um
   * bloco contiguo do tamanho todo); o NPT junta os pedacos. */
  uint32_t ch_shift, nch;
  uint8_t* chunk[VM_MAX_CHUNKS];
  uint64_t tsc_hz;
  /* VT-x: os registradores da unica vCPU. O AMD-V usa vcpu[] (vmmint.h). */
  struct vcpu_regs regs;
  int nvcpu;
  struct vcpu* vcpu[VM_MAX_VCPU];
  /* Trava dos dispositivos (dev_*, pic_*, chan_*, p9, NAT): 0 livre, 1 presa,
   * 2 presa com quem espera (futex). So o AMD-V com varias vCPUs disputa. */
  volatile int devlk;
  volatile int stop;       /* 1 = parar (pedido ou desligou) */
  int exit_code;
  char stop_why[96];
  int verbose;
  /* console: saida (vcpu -> principal) e entrada (principal -> vcpu) */
  volatile uint32_t tx_head, tx_tail;
  uint8_t tx[UART_RING];
  volatile uint32_t rx_head, rx_tail;
  uint8_t rx[4096];
  /* disco */
  wsl_io disk;
  int (*disk_write)(void* ctx, uint64_t off, const void* buf, uint32_t len);
  int (*disk_flush)(void* ctx);
  uint64_t disk_bytes;
  uint32_t cow_max_chunks;
  /* segundo disco (-b): particao de outro SSD, direto pelo kernel, sem camada */
  int blk2_h;            /* janela do k_nvme_part_open; -1 = sem */
  int blk2_ro;
  uint64_t blk2_bytes;
  void* dev; /* estado dos dispositivos (dev.c) */
};

static inline uint64_t rdtsc_(void) {
  uint32_t lo, hi;
  __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
  return ((uint64_t)hi << 32) | lo;
}

/* RAM da VM no espaco fisico dela: ate 3 GB em [0, 3 GB); o resto em
 * [4 GB, ...), pulando o buraco dos BARs (0xE0000000) e do APIC. No host e
 * um bloco so: o gpa alto fica 1 GB abaixo dele (gpa - 1 GB). */
#define VM_LOW_TOP (3ull << 30)
#define VM_HI_BASE (4ull << 30)
static inline uint64_t vm_low_size(const struct vm* vm) {
  return vm->ram_size < VM_LOW_TOP ? vm->ram_size : VM_LOW_TOP;
}
static inline uint64_t vm_hi_size(const struct vm* vm) {
  return vm->ram_size > VM_LOW_TOP ? vm->ram_size - VM_LOW_TOP : 0;
}
/* gpa -> deslocamento no bloco do host; ~0 se nao e RAM */
static inline uint64_t gpa_off(const struct vm* vm, uint64_t gpa) {
  if (gpa < vm_low_size(vm)) return gpa;
  if (gpa >= VM_HI_BASE && gpa - VM_HI_BASE < vm_hi_size(vm)) return gpa - (VM_HI_BASE - VM_LOW_TOP);
  return ~0ull;
}

/* Ponteiro do host para gpa e quantos bytes seguidos dali estao no mesmo
 * pedaco (ate len). 0 se gpa nao e RAM. */
static inline uint8_t* gpa_span(struct vm* vm, uint64_t gpa, uint64_t len, uint64_t* got) {
  uint64_t lim, off, in, room;
  if (gpa < vm_low_size(vm)) lim = vm_low_size(vm);
  else if (gpa >= VM_HI_BASE && gpa - VM_HI_BASE < vm_hi_size(vm)) lim = VM_HI_BASE + vm_hi_size(vm);
  else return 0;
  off = gpa_off(vm, gpa);
  in = off & ((1ull << vm->ch_shift) - 1);
  room = (1ull << vm->ch_shift) - in;
  if (room > lim - gpa) room = lim - gpa;
  *got = len < room ? len : room;
  return vm->chunk[off >> vm->ch_shift] + in;
}

/* RAM da VM: ponteiro do host para gpa (0 se fora, se cruza o buraco ou a
 * divisa entre dois pedacos). */
static inline uint8_t* gpa_ptr(struct vm* vm, uint64_t gpa, uint64_t len) {
  uint64_t got;
  uint8_t* p = gpa_span(vm, gpa, len, &got);
  return p && got == len ? p : 0;
}

void vm_log(struct vm* vm, const char* fmt, ...);
/* -b: abre a particao no kernel (antes do dev_init). 0 ok; <0 erro ja dito. */
int dev_blk2_open(struct vm* vm, int disk, int part, int ro);
void dev_blk2_close(struct vm* vm);

/* Segmento de uma cadeia do virtio (dev.c) */
struct seg {
  uint8_t* p;
  uint32_t len;
  int w;
};
/* Servidor 9P2000.L (p9.c): as unidades do SODOS no Linux. */
int p9_init(void);
uint32_t p9_request(const struct seg* sg, int n, uint8_t** resp);

/* Canal de comandos (chan.c): segunda serial (0x2F8, IRQ 3) <-> wslbox. */
struct wslbox;
void chan_attach(struct wslbox* box);
void chan_poll(struct vm* vm);
int chan_pending(void);
uint8_t chan_uart_in(struct vm* vm, int r);
void chan_uart_out(struct vm* vm, int r, uint8_t v);

#endif
