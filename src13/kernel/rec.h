/*
 * rec.h - Gravacao de tela: o indicador REC do WIN e as capturas que so o
 * kernel enxerga (telas do monitor e telas de texto F1..F6).
 *
 * Desligado nao pesa nada: rec_win_fn e 0, nenhum DLL na memoria, e o laco
 * do WIN so testa o ponteiro. Quem liga e o programa que grava (RECVID):
 * k_rec(REC_LIGA) carrega o REC.DLL de PATHSODOS\DRV (depois D:\SODOS\DRV e
 * Z:\SODOS\DRV), e k_rec(REC_DESLIGA) descarrega. O DLL roda no contexto do
 * kernel (como o LINKEXT.DLL: -m64, sem SSE, sem libc, sem importar KERNEL);
 * tudo vem em rec_host.
 *
 * Indicador: enquanto grava, o "mostrar desktop" da barra de tarefas ganha
 * um ponto vermelho piscando no canto esquerdo de cima. O programa precisa
 * chamar k_rec ao menos a cada REC_VIVO_MS (qualquer operacao vale): se ele
 * morrer sem REC_DESLIGA, o ponto some sozinho e o DLL sai da memoria.
 */
#pragma once
#include <stdint.h>

#define REC_ABI 1
#define REC_SYM "rec_driver"
#define REC_PATH_MAX 128
#define REC_VIVO_MS 3000u

/* Operacoes do k_rec(op, a, buf, max) */
#define REC_LIGA     1   /* carrega o DLL e acende o ponto. 0 ok; -1 sem REC.DLL */
#define REC_DESLIGA  2   /* apaga o ponto e descarrega o DLL */
#define REC_VIVO     3   /* so avisa que o programa segue gravando */
#define REC_TELAS    4   /* buf = int[4 * n] (x, y, w, h) das telas do monitor; devolve n */
#define REC_TEXTO    5   /* a = 1..6 (Ctrl+F1..F6): buf = RGBA 640x400 (80x25, fonte 8x16);
                          * devolve 0, ou -1 se a tela nao existe ou max < REC_TEXTO_BYTES */
#define REC_ESTADO   6   /* 1 = ligado (DLL carregado), 0 = desligado; nao precisa do DLL */

#define REC_TEXTO_W 640
#define REC_TEXTO_H 400
#define REC_TEXTO_BYTES (REC_TEXTO_W * REC_TEXTO_H * 4)

struct rec_host {
  uint32_t abi;
  uint32_t (*ms)(void);                       /* relogio em ms */
  /* Telas do monitor: a tela estendida inteira (w x h) e o x da segunda (0 = so uma). */
  void (*telas)(int* w, int* h, int* x2);
  /* Tela de texto i (0..5 = Ctrl+F1..F6): celulas 80x25 (caractere | cor << 8)
   * e a fonte dela (256 x 16 bytes). 0 se a tela nao esta em uso. */
  const uint16_t* (*vt_celulas)(int i);
  const uint8_t* (*vt_fonte)(int i);
  void (*log)(const char* s);                 /* serial */
};

struct rec_ops {
  uint32_t abi;                               /* REC_ABI */
  /* Fase do ponto agora: 1 = aceso, 0 = apagado (pisca a cada 500 ms). */
  int (*fase)(const struct rec_host* h);
  /* REC_TELAS e REC_TEXTO (as outras o kernel resolve). */
  int (*op)(const struct rec_host* h, int op, int a, void* buf, int max);
};

typedef const struct rec_ops* (*rec_entry_fn)(void);

/* ---- lado do kernel (kernel/rec.c) ---- */
/* 0 quando desligado. Ligado: 0 = sem ponto, 1 = ponto aceso, 2 = apagado
 * (pisca). O WIN redesenha a barra quando o valor muda. */
extern int (*rec_win_fn)(void);
/* Export k_rec dos programas. */
int rec_api(int op, int a, void* buf, int max);
/* WIN (visual.c): o x da segunda tela (0 = so uma). */
int win_tela2_x(void);
/* Tela de texto (vt.c): celulas e fonte da tela i (0..5); 0 se nao existe. */
const uint16_t* vt_text_cells(int i);
const uint8_t* vt_text_font(int i);
