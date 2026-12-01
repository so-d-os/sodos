/*
 * mic.h - Microfone do SODOS (docs/MIC.md).
 *
 * SET MIC=1 liga o primeiro microfone de MIC /L, SET MIC=2 o segundo...;
 * SET MIC=0 (ou sem a variavel) desliga: nenhum programa abre o microfone e
 * o que estava gravando para na hora.
 *
 * Hoje os microfones sao os USB (USB Audio Class 1 e 2: headsets, microfones
 * USB, o microfone das webcams), pelo xHCI (kernel/xhci.c, secao
 * "microfone"). Uma thread do kernel recebe os pacotes isocronos e poe as
 * amostras, em 16 bits com sinal e 1 ou 2 canais na taxa do aparelho, num
 * anel (struct mic_src). O lado dos programas (kernel/mic.c) le desse anel e
 * converte para a taxa, os canais e os bits que o programa pediu.
 *
 * Um programa por vez (como o som); o fim do programa solta o microfone, e
 * sem ninguem lendo por 5 s a thread desliga o aparelho sozinha.
 */
#pragma once
#include <stdint.h>

/* Anel do aparelho (escrito pela thread do xHCI, lido pelo mic.c). */
struct mic_src {
  int16_t* ring;               /* cap quadros de ch amostras */
  uint32_t cap;
  volatile uint64_t wpos;      /* quadros escritos desde o open */
  uint32_t rate;               /* taxa do aparelho */
  int ch;                      /* 1 ou 2 */
  volatile int seq;            /* futex: muda a cada pacote */
  volatile int run;            /* 1 = transmitindo */
  volatile uint32_t last_read; /* ms do ultimo k_mic_read (a thread desliga sem leitor) */
  uint32_t peak;               /* maior amostra (absoluta) desde o ultimo MIC */
};

/* ---- xhci.c ---- */
/* Uma linha por microfone USB: numero, nome, porta, formatos; '*' no n
 * escolhido (sel). Bytes escritos. */
int xhci_mic_list(char* out, int max, int sel);
/* Quantos microfones USB ha (sem ler descritores: aparelhos com interface de
 * audio). */
int xhci_mic_count(void);
/* Liga o n-esimo (1..). 0 ok; -5 nao ha esse; -3 o aparelho recusou; -6 USB
 * ocupado. err recebe o motivo. */
int xhci_mic_start(int n, char* err, int emax);
/* Desliga (espera a thread, ate 1,5 s). */
void xhci_mic_stop(void);
/* O anel (sempre o mesmo ponteiro). */
struct mic_src* xhci_mic_src(void);
/* Estado em texto: aparelho, formato, pacotes, perdas. Bytes escritos. */
int xhci_mic_state(char* out, int max);
/* Volume do microfone no aparelho (Feature Unit), 0..100; pct < 0 so le.
 * -1 sem controle de volume ou desligado. */
int xhci_mic_volume(int pct);

/* ---- mic.c ---- */
/* env.c: MIC mudou. */
void mic_env_changed(void);
/* module.c: fim de um processo (solta o microfone dele). */
void mic_pid_gone(uint32_t pid);

/* Exports (kexports.c, so.h). */
/* Abre: rate 8000..192000, channels 1 ou 2, bits 8 (sem sinal) ou 16 (com
 * sinal). 0 ok; -1 parametros; -2 outro programa esta com o microfone;
 * -3 o aparelho recusou; -4 MIC desligado (SET MIC=0); -5 nenhum microfone. */
int k_mic_open(int rate, int channels, int bits);
/* Ate bytes (multiplo do quadro) do que ja foi captado; espera ate
 * timeout_ms se nao houver nada. Bytes lidos; 0 = nada no tempo; <0 sem open
 * ou o aparelho parou. */
int mic_read(void* buf, int bytes, int timeout_ms);   /* export k_mic_read (kexports.c) */
/* Bytes prontos para ler (no formato do open). */
int k_mic_avail(void);
int k_mic_close(void);
/* Estado (sem o /L) ou lista (list != 0), em texto. */
int k_mic_info(char* out, int max, int list);
/* Volume 0..100; pct < 0 so le. */
int k_mic_volume(int pct);
/* 0 = MIC desligado; senao o numero escolhido (SET MIC=n), negativo se nao
 * ha nenhum microfone ligado ao PC. */
int k_mic_state(void);
