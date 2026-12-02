/* FAIXAS.C - codifica o quadro em varias CPUs ao mesmo tempo.
 *
 * O quadro e cortado em faixas horizontais de linhas de MCU (16 pixels),
 * uma por thread. Cada thread converte a sua faixa para YCbCr (a funcao
 * "prepara", do RECTELA.C) e codifica (jpeg_faixa). A thread principal
 * junta: cabecalho com DRI (um reinicio a cada faixa), faixa 0, RST0,
 * faixa 1, RST1, ... e EOI. E um JPEG normal: todo decodificador entende
 * os marcadores RST, que existem para isso.
 *
 * As threads (k_thread_create) ficam vivas a gravacao inteira e esperam
 * trabalho num futex (job_seq): nao ha criacao de thread por quadro. Cada
 * uma avisa o fim pelo proprio feito[i] (o cc do SODOS nao tem operacao
 * atomica, entao ninguem soma um contador comum).
 *
 * Com uma CPU so (ou sem k_thread_create) tudo roda na thread principal. */
#include <stdlib.h>
#include <string.h>
#include <so.h>
#include "RECVID.H"

#define MAX_TRAB 8

/* Os nomes PRECISAM comecar com k_ (RECVID.H explica). */
static int (*k_thr_create)(int (*)(void*), void*, unsigned, unsigned);
static int (*k_thr_join)(int, int*);
static int (*k_fx_wait)(volatile int*, int, int);
static int (*k_fx_wake)(volatile int*, int);

typedef struct {
  int my0, my1;              /* linhas de MCU */
  unsigned char* buf;
  int cap, n;
} faixa_t;

static faixa_t fx[MAX_TRAB];
static int tid[MAX_TRAB];
static int n_trab;
static volatile int job_seq, sair;
static volatile int feito[MAX_TRAB];
static quadro_t* job_q;
static void (*job_prep)(quadro_t*, int, int);

static int trabalha(void* arg) {
  int i = (int)(long)arg, visto = 0;
  for (;;) {
    while (job_seq == visto && !sair) k_fx_wait(&job_seq, visto, 200);
    if (sair) return 0;
    visto = job_seq;
    if (fx[i].my1 > fx[i].my0) {
      int y0 = fx[i].my0 * 16, y1 = fx[i].my1 * 16;
      if (y1 > job_q->h) y1 = job_q->h;
      if (job_prep) job_prep(job_q, y0, y1);
      fx[i].n = jpeg_faixa(job_q, fx[i].my0, fx[i].my1, fx[i].buf, fx[i].cap);
    } else {
      fx[i].n = 0;
    }
    feito[i] = visto;
    k_fx_wake(&feito[i], 1);
  }
}

int faixas_threads(void) { return n_trab; }

/* Prepara as threads para quadros de w x h. n = 0: uma por CPU (ate 8). */
int faixas_inicia(int w, int h, int n) {
  int i, cpus;
  faixas_fecha();
  k_thr_create = (int (*)(int (*)(void*), void*, unsigned, unsigned))k_dl_sym(0, "k_thread_create", 0);
  k_thr_join = (int (*)(int, int*))k_dl_sym(0, "k_thread_join", 0);
  k_fx_wait = (int (*)(volatile int*, int, int))k_dl_sym(0, "k_futex_wait", 0);
  k_fx_wake = (int (*)(volatile int*, int))k_dl_sym(0, "k_futex_wake", 0);
  if (!k_thr_create || !k_thr_join || !k_fx_wait || !k_fx_wake) return 0;
  cpus = k_cpu_count();
  if (n <= 0) n = cpus;
  if (n > MAX_TRAB) n = MAX_TRAB;
  if (n < 2) return 0;   /* uma CPU: a principal faz tudo */
  sair = 0;
  job_seq = 0;
  for (i = 0; i < n; i++) {
    /* uma faixa nunca passa de h/n + 16 linhas; folga para JPEG ruim */
    fx[i].cap = w * (h / n + 32) * 3 + 4096;
    fx[i].buf = (unsigned char*)malloc((size_t)fx[i].cap);
    feito[i] = 0;
    if (!fx[i].buf) break;
    tid[i] = k_thr_create(trabalha, (void*)(long)i, 0, 0);
    if (tid[i] <= 0) {
      free(fx[i].buf);
      fx[i].buf = 0;
      break;
    }
  }
  n_trab = i;
  if (n_trab < 2) faixas_fecha();
  return n_trab;
}

void faixas_fecha(void) {
  int i, code;
  if (n_trab > 0) {
    sair = 1;
    k_fx_wake(&job_seq, -1);
    for (i = 0; i < n_trab; i++) k_thr_join(tid[i], &code);
  }
  for (i = 0; i < MAX_TRAB; i++) {
    if (fx[i].buf) free(fx[i].buf);
    fx[i].buf = 0;
  }
  n_trab = 0;
}

/* Converte (prep, pode ser 0) e codifica o quadro. Bytes ou -1. */
int faixas_codifica(quadro_t* q, int qualidade, void (*prep)(quadro_t*, int, int), unsigned char* out,
                    int max) {
  int mh, mw, por, nf, n, i;
  if (n_trab < 2) {
    if (prep) prep(q, 0, q->h);
    return jpeg_codifica(q, qualidade, out, max);
  }
  mh = jpeg_mcu_linhas(q);
  mw = jpeg_mcu_colunas(q);
  por = (mh + n_trab - 1) / n_trab;
  nf = (mh + por - 1) / por;
  n = jpeg_cabecalho(q, qualidade, mw * por, out, max);   /* monta as tabelas aqui */
  if (n < 0) return -1;
  for (i = 0; i < n_trab; i++) {
    fx[i].my0 = i < nf ? i * por : 0;
    fx[i].my1 = i < nf ? (i * por + por > mh ? mh : i * por + por) : 0;
  }
  job_q = q;
  job_prep = prep;
  job_seq++;
  k_fx_wake(&job_seq, -1);
  for (i = 0; i < n_trab; i++)
    while (feito[i] != job_seq) k_fx_wait(&feito[i], feito[i], 200);
  for (i = 0; i < nf; i++) {
    if (fx[i].n < 0 || n + fx[i].n + 4 > max) return -1;
    if (i > 0) {
      out[n++] = 0xFF;
      out[n++] = (unsigned char)(0xD0 + ((i - 1) & 7));   /* RST0..RST7 */
    }
    memcpy(out + n, fx[i].buf, (size_t)fx[i].n);
    n += fx[i].n;
  }
  out[n++] = 0xFF;   /* EOI */
  out[n++] = 0xD9;
  return n;
}
