/* pic.c - 8259 PIC (freestanding) */
#include "pic.h"
#include <stdint.h>

/* noinline: todo acesso do kernel ao 8259 sai destas duas funcoes, e o
 * breakpoint de I/O da porta 0x21 (isr.c) reconhece o RIP delas. */
static __attribute__((noinline)) void outb(uint16_t port, uint8_t val) {
  __asm__ volatile ("outb %0, %1" : : "a"(val), "Nd"(port));
}
static __attribute__((noinline)) uint8_t inb(uint16_t port) {
  uint8_t ret;
  __asm__ volatile ("inb %1, %0" : "=a"(ret) : "Nd"(port));
  return ret;
}

int pic_io_rip(uint64_t rip) {
  uint64_t o = (uint64_t)(uintptr_t)outb, i = (uint64_t)(uintptr_t)inb;
  return (rip >= o && rip < o + 32) || (rip >= i && rip < i + 32);
}

#define PIC1         0x20
#define PIC2         0xA0
#define PIC1_COMMAND PIC1
#define PIC1_DATA    (PIC1+1)
#define PIC2_COMMAND PIC2
#define PIC2_DATA    (PIC2+1)

#define ICW1_INIT    0x10
#define ICW1_ICW4    0x01
#define ICW4_8086    0x01

/* Mascaras que o kernel quer (mestre 0..7, escravo 8..15). O pic_reinit volta
 * a elas: depois de um ICW1 de fora o IMR do 8259 nao vale mais nada (13/12/2026,
 * Lenovo: o IRQ4 ficou desmascarado, chegou no vetor 4 e deu um #OF falso). */
static volatile uint16_t pic_want = 0xFFFF;

/* Uma CPU por vez nas portas do 8259. Sem isto um pic_unmask de outra CPU (o
 * ps2in.c, por exemplo) podia cair no meio dos ICW do pic_reinit na CPU0: o
 * byte da mascara virava o ICW2 (a base) e o resto da sequencia andava uma
 * casa (ICW4 sem o bit 8086: o 8259 responde o INTA no modo 8080, vetores
 * 0, 4, 8...). Com IF desligado: o tratador de IRQ tambem entra aqui. */
static volatile int pic_lk;
static uint64_t pic_lock(void) {
  uint64_t fl;
  __asm__ volatile ("pushf; pop %0; cli" : "=r"(fl) : : "memory");
  while (__atomic_exchange_n(&pic_lk, 1, __ATOMIC_ACQUIRE)) __asm__ volatile ("pause");
  return fl;
}
static void pic_unlock(uint64_t fl) {
  __atomic_store_n(&pic_lk, 0, __ATOMIC_RELEASE);
  if (fl & 0x200) __asm__ volatile ("sti");
}

static void pic_load_masks(void) {
  uint16_t m = pic_want;
  outb(PIC1_DATA, (uint8_t)m);
  outb(PIC2_DATA, (uint8_t)(m >> 8));
}

void pic_mask_all(void) {
  uint64_t fl = pic_lock();
  pic_want = 0xFFFF;
  pic_load_masks();
  pic_unlock(fl);
}

void pic_unmask(uint8_t irq) {
  uint64_t fl = pic_lock();
  pic_want = (uint16_t)(pic_want & ~(1u << (irq & 15)));
  pic_load_masks();
  pic_unlock(fl);
}

void pic_mask_irq(uint8_t irq) {
  uint64_t fl = pic_lock();
  pic_want = (uint16_t)(pic_want | (1u << (irq & 15)));
  pic_load_masks();
  pic_unlock(fl);
}

void pic_send_eoi(uint8_t irq) {
  uint64_t fl = pic_lock();
  if (irq >= 8) outb(PIC2_COMMAND, 0x20);
  outb(PIC1_COMMAND, 0x20);
  pic_unlock(fl);
}

static void pic_io_wait(void) {
  __asm__ volatile ("outb %%al, $0x80" : : "a"((uint8_t)0));
}

static void pic_icw(uint8_t offset1, uint8_t offset2) {
  /* Mascara tudo antes dos ICW. Sem isto o IRQ0 do BIOS continua no vetor 8,
   * que no IDT e #DF (com error code). O iret sai para lixo e da #UD. */
  outb(PIC1_DATA, 0xFF);
  outb(PIC2_DATA, 0xFF);
  pic_io_wait();

  outb(PIC1_COMMAND, ICW1_INIT | ICW1_ICW4);
  pic_io_wait();
  outb(PIC2_COMMAND, ICW1_INIT | ICW1_ICW4);
  pic_io_wait();

  outb(PIC1_DATA, offset1);
  pic_io_wait();
  outb(PIC2_DATA, offset2);
  pic_io_wait();

  outb(PIC1_DATA, 4);
  pic_io_wait();
  outb(PIC2_DATA, 2);
  pic_io_wait();

  outb(PIC1_DATA, ICW4_8086);
  pic_io_wait();
  outb(PIC2_DATA, ICW4_8086);
  pic_io_wait();
}

void pic_remap(uint8_t offset1, uint8_t offset2) {
  uint64_t fl = pic_lock();
  pic_icw(offset1, offset2);
  pic_want = 0xFFFF;
  pic_load_masks();
  pic_unlock(fl);
}

/* OCW3 0x0B: a proxima leitura da porta de comando e o ISR; 0x0A volta ao
 * IRR (o padrao). */
uint16_t pic_in_service(void) {
  uint8_t m, s;
  uint64_t fl = pic_lock();
  outb(PIC1_COMMAND, 0x0B);
  m = inb(PIC1_COMMAND);
  outb(PIC1_COMMAND, 0x0A);
  outb(PIC2_COMMAND, 0x0B);
  s = inb(PIC2_COMMAND);
  outb(PIC2_COMMAND, 0x0A);
  pic_unlock(fl);
  return (uint16_t)(m | (s << 8));
}

uint16_t pic_masks(void) {
  uint64_t fl = pic_lock();
  uint16_t v = (uint16_t)(inb(PIC1_DATA) | (inb(PIC2_DATA) << 8));
  pic_unlock(fl);
  return v;
}

uint16_t pic_masks_wanted(void) { return pic_want; }

/* Base dos vetores perdida (ICW1 de fora: um IRQ chegou num vetor de excecao,
 * ver isr.c): ICW de novo e as mascaras que o kernel quer. */
void pic_reinit(uint8_t offset1, uint8_t offset2) {
  uint64_t fl = pic_lock();
  pic_icw(offset1, offset2);
  pic_load_masks();
  pic_unlock(fl);
}
