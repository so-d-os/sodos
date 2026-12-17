/* serial.c - UART 16550 COM1; saida capturada por qemu -serial file:... */
#include <stdint.h>
#include "serial.h"

#define COM1 0x3F8u

static inline void outb(uint16_t port, uint8_t v) {
  __asm__ volatile ("outb %0, %1" : : "a"(v), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
  uint8_t v;
  __asm__ volatile ("inb %1, %0" : "=a"(v) : "Nd"(port));
  return v;
}

void serial_init(void) {
  outb(COM1 + 1, 0x00);
  outb(COM1 + 3, 0x80);
  outb(COM1 + 0, 0x01);
  outb(COM1 + 1, 0x00);
  outb(COM1 + 3, 0x03);
  outb(COM1 + 2, 0xC7);
  outb(COM1 + 4, 0x0B);
}

static int tx_ready(void) {
  return (int)(inb(COM1 + 5) & 0x20u);
}

/* Ha UART na COM1? O registrador de rascunho (COM1+7) guarda o que se
 * escreve; sem UART a porta le 0xFF, e o inb/outb de cada caractere so
 * gastaria tempo. Na primeira chamada, e nao no serial_init, para valer
 * tambem depois de uma troca a quente. 0 = nao testado, 1 = ha, 2 = nao. */
static volatile int uart_state;
static int uart_present(void) {
  int s = uart_state;
  if (s) return s == 1;
  outb(COM1 + 7, 0x5A);
  s = inb(COM1 + 7) == 0x5A;
  outb(COM1 + 7, 0xA5);
  s = s && inb(COM1 + 7) == 0xA5;
  uart_state = s ? 1 : 2;
  return s;
}

/* Copia de tudo o que sai na COM1, para o \LOG\SERIAL.LOG: o PC real nao tem
 * serial. Guarda os primeiros 192 KB do boot (o diagnostico de hardware esta
 * no comeco) e, num anel, o ultimo 1 MB (onde o programa que falhou deixou o
 * log: o Claude/WINE no notebook passava dos 192 KB antes da falha). */
#define SLOG_MAX (192u * 1024u)
#define STAIL_MAX (1024u * 1024u)
static char slog[SLOG_MAX];
static volatile uint32_t slog_n;
static char stail[STAIL_MAX];
static volatile uint32_t stail_n; /* total escrito depois da cabeca */

const char* serial_log(uint32_t* n) {
  uint32_t v = slog_n;
  if (n) *n = v > SLOG_MAX ? SLOG_MAX : v;
  return slog;
}

/* Final do log em ordem, depois da cabeca: copia ate max bytes em out.
 * *skipped = bytes que ficaram entre a cabeca e este final (sobrescritos). */
uint32_t serial_log_tail(char* out, uint32_t max, uint32_t* skipped) {
  uint32_t total = stail_n, have = total > STAIL_MAX ? STAIL_MAX : total, i, start;
  if (have > max) have = max;
  start = total - have;
  for (i = 0; i < have; i++) out[i] = stail[(start + i) % STAIL_MAX];
  if (skipped) *skipped = start;
  return have;
}

/* Estado cru do log, para a gravacao incremental (kernel.c serial_log_save):
 * *head = bytes que ja foram para a cabeca ou alem (passa de SLOG_MAX quando
 * ela encheu), devolve o total escrito no anel depois da cabeca. */
uint32_t serial_log_pos(uint32_t* head) {
  if (head) *head = slog_n;
  return stail_n;
}

/* Anel a partir da posicao from (contada como stail_n) ate o fim atual, no
 * maximo max bytes. Devolve quantos copiou; ~0u se from ja foi sobrescrito ou
 * esta no futuro (quem chama grava o arquivo inteiro de novo). */
uint32_t serial_log_from(uint32_t from, char* out, uint32_t max) {
  uint32_t total = stail_n, n, i;
  if (from > total || total - from > STAIL_MAX) return ~0u;
  n = total - from;
  if (n > max) n = max;
  for (i = 0; i < n; i++) out[i] = stail[(from + i) % STAIL_MAX];
  return n;
}

/* Bytes que ja passaram pelo log (cabeca + anel): muda = ha algo novo. */
uint32_t serial_log_total(void) {
  return slog_n + stail_n;
}

/* Saida para a UART sem esperar: a 115200 baud cada caractere leva ~87 us,
 * e quem escreve costuma estar com o BKL (os [wine] CreateFile do Claude:
 * metade do tempo da CPU0 era o laco do WIN esperando o BKL, 30/11/2026).
 * O caractere vai para um anel; o anel esvazia no FIFO de 16 bytes da UART
 * quando ele esta vazio (aqui e a cada tique do PIT, serial_drain). Anel
 * cheio: a UART perde o caractere, o SERIAL.LOG (slog/stail) nao. Com o
 * sistema congelado (excecao fatal, sched_frozen) espera como antes. */
#define TXQ_MAX 16384u
static char txq[TXQ_MAX];
static volatile uint32_t txq_head, txq_tail;   /* head = proximo a sair */
static volatile int txq_lock;
int sched_frozen(void);

static inline uint64_t ser_irq_save(void) {
  uint64_t fl;
  __asm__ volatile ("pushfq; pop %0; cli" : "=r"(fl) :: "memory");
  return fl;
}
static inline void ser_irq_restore(uint64_t fl) {
  if (fl & 0x200u) __asm__ volatile ("sti" ::: "memory");
}

/* txq_lock seguro: FIFO vazio (THRE) -> ate 16 bytes. */
static void txq_push_out(void) {
  int k;
  if (txq_head == txq_tail || !tx_ready()) return;
  for (k = 0; k < 16 && txq_head != txq_tail; k++) {
    outb(COM1, (uint8_t)txq[txq_head % TXQ_MAX]);
    txq_head++;
  }
}

void serial_drain(void) {
  uint64_t fl;
  if (uart_state != 1 || txq_head == txq_tail) return;
  fl = ser_irq_save();
  if (!__atomic_exchange_n(&txq_lock, 1, __ATOMIC_ACQUIRE)) {
    txq_push_out();
    __atomic_store_n(&txq_lock, 0, __ATOMIC_RELEASE);
  }
  ser_irq_restore(fl);
}

void serial_putc(char c) {
  uint64_t fl;
  if (c != '\r') {
    uint32_t i = __atomic_fetch_add(&slog_n, 1u, __ATOMIC_RELAXED);
    if (i < SLOG_MAX) slog[i] = c;
    else {
      uint32_t j = __atomic_fetch_add(&stail_n, 1u, __ATOMIC_RELAXED);
      stail[j % STAIL_MAX] = c;
    }
  }
  if (!uart_present()) return;
  if (sched_frozen()) {
    volatile int spin = 100000;
    while (txq_head != txq_tail) {   /* o que estava no anel sai antes */
      spin = 100000;
      while (!tx_ready() && --spin > 0) { }
      outb(COM1, (uint8_t)txq[txq_head % TXQ_MAX]);
      txq_head++;
    }
    spin = 100000;
    while (!tx_ready() && --spin > 0) { }
    outb(COM1, (uint8_t)c);
    return;
  }
  fl = ser_irq_save();
  while (__atomic_exchange_n(&txq_lock, 1, __ATOMIC_ACQUIRE)) __asm__ volatile ("pause");
  if (txq_tail - txq_head < TXQ_MAX) {
    txq[txq_tail % TXQ_MAX] = c;
    txq_tail++;
  }
  txq_push_out();
  __atomic_store_n(&txq_lock, 0, __ATOMIC_RELEASE);
  ser_irq_restore(fl);
}

void serial_puts(const char* s) {
  if (!s) return;
  while (*s) {
    if (*s == '\n')
      serial_putc('\r');
    serial_putc(*s++);
  }
}

void serial_hex32(uint32_t v) {
  static const char hex[] = "0123456789ABCDEF";
  for (int i = 7; i >= 0; i--)
    serial_putc(hex[(v >> (i * 4)) & 0xF]);
}
