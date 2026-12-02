/* RECAUDIO.C - captura do microfone para o RECVID.
 *
 * Usa o microfone do kernel (k_mic_*, src13/docs/MIC.md): SET MIC=n escolhe
 * o aparelho (MIC /L lista), SET MIC=0 desliga. Um programa por vez.
 * O som sai em PCM de 16 bits com sinal, 1 ou 2 canais, e vai do jeito que
 * chega para o AVI.
 *
 * O anel do kernel guarda 1 s: o laco do MAIN.C precisa ler antes disso,
 * senao o atraso e descartado e o som fica com buracos. Por isso a captura
 * de tela em tamanho cheio (que pode levar mais de 1 s por quadro) e
 * reduzida por padrao (/E:50).
 *
 * As funcoes sao procuradas com k_dl_sym: num kernel sem microfone o RECVID
 * grava so o video e avisa. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <so.h>
#include "RECVID.H"

/* Os nomes PRECISAM comecar com k_ (RECVID.H explica). */
static int (*k_mic_open_)(int, int, int);
static int (*k_mic_read_)(void*, int, int);
static int (*k_mic_close_)(void);
static int (*k_mic_info_)(char*, int, int);

static int ligado;
static const char* erro = "";

const char* audio_erro(void) { return erro; }

static int procura_funcoes(void) {
  k_mic_open_ = (int (*)(int, int, int))k_dl_sym(0, "k_mic_open", 0);
  k_mic_read_ = (int (*)(void*, int, int))k_dl_sym(0, "k_mic_read", 0);
  k_mic_close_ = (int (*)(void))k_dl_sym(0, "k_mic_close", 0);
  k_mic_info_ = (int (*)(char*, int, int))k_dl_sym(0, "k_mic_info", 0);
  if (!k_mic_open_ || !k_mic_read_ || !k_mic_close_) {
    erro = "o kernel nao tem microfone (k_mic_*)";
    return -1;
  }
  return 0;
}

void audio_lista(void) {
  char out[2048];
  int n;
  if (procura_funcoes() || !k_mic_info_) {
    printf("%s\n", erro);
    return;
  }
  n = k_mic_info_(out, (int)sizeof(out) - 1, 1);
  if (n < 0) {
    printf("nenhum microfone\n");
    return;
  }
  out[sizeof(out) - 1] = 0;
  printf("%s", out);
  if (n > 0 && out[strlen(out) - 1] != '\n') printf("\n");
}

/* Linhas do MIC /L: "* 1  NOME (VVVV:PPPP)  xHCI ..." (o * marca o do
 * SET MIC); as linhas dos formatos comecam so com espacos e a taxa. */
int audio_microfones(char nomes[][48], int max, int* sel) {
  static char out[4096];
  int n = 0, i = 0, len;
  *sel = 0;
  if (procura_funcoes() || !k_mic_info_) return 0;
  len = k_mic_info_(out, (int)sizeof(out) - 1, 1);
  if (len <= 0) return 0;
  out[sizeof(out) - 1] = 0;
  while (out[i] && n < max) {
    int ini = i, num = 0, k, marcado = out[i] == '*';
    while (out[i] && out[i] != '\n') i++;
    k = ini + 1;
    while (out[k] == ' ') k++;
    if (out[k] >= '0' && out[k] <= '9') {
      while (out[k] >= '0' && out[k] <= '9') num = num * 10 + (out[k++] - '0');
      if (out[k] == ' ' && out[k + 1] == ' ' && num == n + 1) {   /* "n  NOME" */
        int a = k + 2, b = a, c = 0;
        /* o nome vai ate o " (VVVV:PPPP)" */
        while (b < i && !(out[b] == ' ' && out[b + 1] == '(' && out[b + 6] == ':')) b++;
        while (a < b && c < 47) nomes[n][c++] = out[a++];
        nomes[n][c] = 0;
        if (marcado) *sel = num;
        n++;
      }
    }
    if (out[i]) i++;
  }
  return n;
}

int audio_usa(int n) {
  char v[16], atual[16];
  if (n <= 0) return 0;
  sprintf(v, "%d", n);
  if (k_getenv("MIC", atual, (int)sizeof(atual)) > 0 && !strcmp(atual, v)) return 0;
  return k_setenv("MIC", v);
}

/* ---------- a thread de captura ----------
 * O kernel guarda so 1 s do microfone. Ler entre um quadro e outro perdia
 * o som sempre que o quadro demorava (02/12/26: 44,5 s de video com 9,3 s
 * de som). Agora uma thread le a cada ~20 ms para um anel de ANEL_S
 * segundos; audio_le so tira do anel. Se o anel encher (o programa parou
 * de tirar), o que nao coube e contado em perdidos: o GRAVA.C poe silencio
 * no lugar, e o som nao sai do tempo. */
#define ANEL_S 8

static int (*k_thr_create)(int (*)(void*), void*, unsigned, unsigned);
static int (*k_thr_join)(int, int*);

static unsigned char* anel;
static int anel_cap;
static volatile int anel_esc, anel_le;   /* so a thread mexe no esc, so o programa no le */
static volatile int rodando, parou;
static volatile int perdidos;            /* bytes que nao couberam (so a thread soma) */
static int perdidos_lidos;
static int thr;

static int captura(void* arg) {
  static unsigned char tmp[16384];
  (void)arg;
  while (rodando) {
    int n = k_mic_read_(tmp, (int)sizeof(tmp), 20), i, livre;
    if (n < 0) {
      parou = 1;
      break;
    }
    livre = anel_cap - 1 - ((anel_esc - anel_le + anel_cap) % anel_cap);
    if (n > livre) {
      perdidos += n - livre;
      n = livre & ~3;
    }
    for (i = 0; i < n; i++) anel[(anel_esc + i) % anel_cap] = tmp[i];
    anel_esc = (anel_esc + n) % anel_cap;
  }
  return 0;
}

int audio_abre(int rate, int canais) {
  int r;
  if (procura_funcoes()) return -1;
  r = k_mic_open_(rate, canais, 16);
  if (r != 0) {
    erro = r == -2   ? "o microfone esta em uso por outro programa"
           : r == -4 ? "o microfone esta desligado (SET MIC=0; MIC /L lista)"
           : r == -5 ? "nenhum microfone"
           : r == -1 ? "o microfone nao aceita essa taxa ou canais"
                     : "o microfone recusou";
    return -1;
  }
  ligado = 1;
  anel_esc = anel_le = 0;
  perdidos = perdidos_lidos = 0;
  parou = 0;
  thr = 0;
  k_thr_create = (int (*)(int (*)(void*), void*, unsigned, unsigned))k_dl_sym(0, "k_thread_create", 0);
  k_thr_join = (int (*)(int, int*))k_dl_sym(0, "k_thread_join", 0);
  anel_cap = rate * canais * 2 * ANEL_S;
  anel = k_thr_create && k_thr_join ? (unsigned char*)malloc((size_t)anel_cap) : 0;
  if (anel) {
    rodando = 1;
    thr = k_thr_create(captura, 0, 0, 0);
    if (thr <= 0) {   /* sem thread: le direto, como antes */
      rodando = 0;
      thr = 0;
      free(anel);
      anel = 0;
    }
  }
  return 0;
}

int audio_le(unsigned char* buf, int max) {
  int r, n = 0;
  if (!ligado) return 0;
  if (!anel) {   /* sem thread */
    r = k_mic_read_(buf, max & ~3, 0);
    if (r < 0) erro = "o microfone parou";
    return r;
  }
  while (n < (max & ~3) && anel_le != anel_esc) {
    buf[n++] = anel[anel_le];
    anel_le = (anel_le + 1) % anel_cap;
  }
  if (!n && parou) {
    erro = "o microfone parou";
    return -1;
  }
  return n;
}

/* Bytes de som perdidos desde a ultima chamada (o anel encheu). */
int audio_perdidos(void) {
  int p = perdidos, d = p - perdidos_lidos;
  perdidos_lidos = p;
  return d;
}

void audio_fecha(void) {
  int code;
  if (thr) {
    rodando = 0;
    k_thr_join(thr, &code);
    thr = 0;
  }
  if (anel) free(anel);
  anel = 0;
  if (ligado) k_mic_close_();
  ligado = 0;
}
