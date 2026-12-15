/* smp.h - descoberta de CPUs e bring-up dos APs. */
#ifndef SMP_H
#define SMP_H

#include <stdint.h>

/* Le o ACPI (MADT), liga o LAPIC do BSP e acorda os APs.
 * Sem ACPI/LAPIC ou com qualquer falha, fica em 1 CPU (a BSP) e so registra. */
void smp_init(void);

/* Quantas CPUs foram encontradas no MADT (inclui a BSP). */
int smp_cpu_count(void);
/* Quantas a MADT anuncia, mesmo as que passam do SMP_MAX e ficam paradas. */
int smp_madt_count(void);

/* Estado de uma CPU (0 = BSP) para o TOP. Mesmo layout de struct k_cpu_stat
 * em c_compiler/include/so.h. busy_ms/idle_ms: desde o boot. */
struct k_cpu_stat {
  unsigned id;       /* APIC id */
  unsigned index;    /* 0 = BSP */
  unsigned online;   /* 1 = a CPU subiu */
  unsigned state;    /* 0 = hlt/parada, 1 = ativa */
  unsigned busy_ms;  /* tempo trabalhando */
  unsigned idle_ms;  /* tempo parada (hlt) */
  unsigned pad[2];
};
int smp_cpu_stat(int i, struct k_cpu_stat* out);

/* Executa fn(arg) numa CPU (1..N-1) e espera terminar. 0 = ok.
 * O "mundo" (shell/WIN) muda para aquela CPU enquanto fn roda; a CPU0 fica
 * com as threads (ou em hlt). Teclado, tela e rede continuam sendo de uma
 * CPU por vez: quem tem o mundo. */
int smp_run(int cpu, void (*fn)(void*), void* arg);

/* IPIs (vetores do kthread.c: 0xF3 reschedule, 0xF4 TLB). */
void smp_send_ipi(int cpu, uint8_t vec);
uint32_t smp_apic_id(int cpu);
void smp_ipi_others(uint8_t vec);
void smp_nmi_others(void);
/* Indice da CPU corrente pelo LAPIC (vale dentro de um NMI); -1 = nao achou. */
int smp_cpu_self(void);
/* Timer local da CPU corrente (LAPIC, periodico, vetor 0xF2). */
void smp_timer_start(void);
#define SMP_TICK_MS 4

/* Confirma o IPI no LAPIC (chamado pelo isr_dispatch). */
void smp_ipi_ack(void);
/* ESR do LAPIC desta CPU (erros de entrega, vetor ilegal); 0xFFFFFFFF sem LAPIC. */
uint32_t smp_lapic_esr(void);
uint32_t smp_lapic_reg(uint32_t off); /* registro cru do LAPIC desta CPU */
/* 1 se o vetor v esta em servico no LAPIC desta CPU. */
int smp_lapic_in_service(unsigned v);

#endif
