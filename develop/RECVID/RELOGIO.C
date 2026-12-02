/* RELOGIO.C - relogio em milissegundos para o ritmo da gravacao.
 *
 * O k_ms conta as interrupcoes do timer e atrasa quando o kernel perde
 * ticks (o PLAY mediu 3,5% a 7,8% com a VM do WSL ligada): com ele o video
 * gravado sairia mais rapido que a realidade. Aqui o ritmo vem do TSC,
 * calibrado pelas viradas de segundo do relogio do CMOS (k_time) enquanto
 * grava, como no develop\PLAY. Antes de 4 s de calibracao vale o k_ms.
 *
 * Com o microfone ligado quem manda no ritmo e o som (MAIN.C): o numero
 * de amostras captadas e o relogio mais fiel que existe. */
#include <so.h>
#include "RECVID.H"

static int seg_ant = -1;   /* ultimo segundo do CMOS visto */
static int seg0 = -1;      /* segundo da 1a virada */
static u64 tsc0;           /* TSC nessa virada */
static u64 hz;             /* ciclos do TSC por segundo; 0 = sem calibrar */
static u64 base_tsc;       /* relogio = base_ms + (tsc - base_tsc) */
static unsigned base_ms;

static u64 tsc_le(void) {
  unsigned hi = 0, lo = k_rdtsc(&hi);
  return ((u64)hi << 32) | lo;
}

static unsigned relogio_em(u64 tsc) {
  if (!hz) return k_ms();
  if (tsc < base_tsc) return base_ms;   /* TSC de outra CPU atrasado */
  return base_ms + (unsigned)((tsc - base_tsc) * (u64)1000 / hz);
}

unsigned relogio_ms(void) { return relogio_em(tsc_le()); }

void relogio_calibra(void) {
  int t = k_time(), s, ds;
  u64 tsc, novo;
  if (t < 0) return;
  s = t / 10000 * 3600 + t / 100 % 100 * 60 + t % 100;
  if (s == seg_ant) return;
  tsc = tsc_le();
  if (seg_ant < 0) {   /* o primeiro valor nao e virada */
    seg_ant = s;
    return;
  }
  seg_ant = s;
  if (seg0 < 0 || tsc <= tsc0) {
    seg0 = s;
    tsc0 = tsc;
    return;
  }
  ds = s - seg0;
  if (ds < 0) ds += 86400;
  if (ds < 4) return;
  novo = (tsc - tsc0) / (u64)ds;
  if (novo < (u64)1000000) return;
  base_ms = relogio_em(tsc);   /* sem salto: continua de onde esta */
  base_tsc = tsc;
  hz = novo;
}
