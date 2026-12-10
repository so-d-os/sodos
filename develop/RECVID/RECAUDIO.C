/* RECAUDIO.C - captura do som para o RECVID: microfone, som do PC ou os dois.
 *
 * Duas fontes, ligadas no audio_abre (uma, outra ou as duas somadas):
 *  - microfone (k_mic_*, src13/docs/MIC.md): SET MIC=n escolhe o aparelho
 *    (MIC /L lista), SET MIC=0 desliga. Um programa por vez.
 *  - som do PC (k_audio_capture_*, src13/docs/AUDIO.md): o loopback do
 *    kernel, o que a placa esta tocando - Firefox, WINE, o MPLAY, qualquer
 *    programa. Sai sempre 16 bits estereo a 48 kHz; o RECVID grava nessa
 *    taxa e pede o microfone nela tambem. Um programa por vez.
 *
 * O som sai em PCM de 16 bits com sinal, 1 ou 2 canais, e vai para o AVI.
 *
 * As funcoes sao procuradas com k_dl_sym: num kernel sem microfone (ou sem o
 * loopback) o RECVID grava so o video e avisa. */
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

/* Som do PC: o loopback do kernel (o que a placa toca). 48 kHz estereo 16
 * bits; kernel antes de 10/12/2026 nao tem. */
static int (*k_audio_capture_open_)(void);
static int (*k_audio_capture_read_)(void*, int, int);
static int (*k_audio_capture_rate_)(void);
static int (*k_audio_capture_close_)(void);
static int (*k_audio_capture_perdidos_)(int);

#define F_MIC 0
#define F_PC  1

static const char* erro = "";      /* a ultima recusa */
static char avisos[160];           /* o que vai para a tela (ate duas recusas) */

const char* audio_erro(void) { return avisos; }

static int procura_mic(void) {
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

static int procura_pc(void) {
  k_audio_capture_open_ = (int (*)(void))k_dl_sym(0, "k_audio_capture_open", 0);
  k_audio_capture_read_ = (int (*)(void*, int, int))k_dl_sym(0, "k_audio_capture_read", 0);
  k_audio_capture_rate_ = (int (*)(void))k_dl_sym(0, "k_audio_capture_rate", 0);
  k_audio_capture_close_ = (int (*)(void))k_dl_sym(0, "k_audio_capture_close", 0);
  k_audio_capture_perdidos_ = (int (*)(int))k_dl_sym(0, "k_audio_capture_perdidos", 0);
  if (!k_audio_capture_open_ || !k_audio_capture_read_ || !k_audio_capture_close_) {
    erro = "este kernel nao tem o som do PC (atualize o kernel)";
    return -1;
  }
  return 0;
}

void audio_lista(void) {
  char out[2048];
  int n;
  if (procura_mic() || !k_mic_info_) {
    printf("%s\n", erro);
  } else {
    n = k_mic_info_(out, (int)sizeof(out) - 1, 1);
    if (n < 0) {
      printf("nenhum microfone\n");
    } else {
      out[sizeof(out) - 1] = 0;
      printf("%s", out);
      if (n > 0 && out[strlen(out) - 1] != '\n') printf("\n");
    }
  }
  printf("som do PC (o que a placa toca): %s\n",
         procura_pc() == 0 ? "disponivel (recvid /PC; SET AUDIODESK=0 desliga)" : erro);
}

/* Linhas do MIC /L: "* 1  NOME (VVVV:PPPP)  xHCI ..." (o * marca o do
 * SET MIC); as linhas dos formatos comecam so com espacos e a taxa. */
int audio_microfones(char nomes[][48], int max, int* sel) {
  static char out[4096];
  int n = 0, i = 0, len;
  *sel = 0;
  if (procura_mic() || !k_mic_info_) return 0;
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

/* ---------- as threads de captura ----------
 * O kernel guarda so 1 s do microfone. Ler entre um quadro e outro perdia
 * o som sempre que o quadro demorava (02/12/26: 44,5 s de video com 9,3 s
 * de som). Agora cada fonte ligada tem uma thread que le a cada ~20 ms para
 * um anel de ANEL_S segundos; audio_le so tira dos aneis. Microfone e som do
 * PC podem estar ligados juntos: audio_le soma os dois.
 *
 * So o microfone: se o anel encher (o programa parou de tirar), o que nao
 * coube e contado em perdidos e o GRAVA.C poe silencio no lugar. Com o som
 * do PC quem cuida disso e a conta pelo relogio, abaixo. */
#define ANEL_S 8

typedef struct {
  unsigned char* anel;
  int cap;
  volatile int esc, le;          /* so a thread mexe no esc, so o programa no le */
  volatile int parou;            /* a fonte caiu: o anel ainda tem o resto */
  volatile int perdidos;         /* bytes que nao couberam (so a thread soma) */
  int perdidos_lidos;
  int ligada, thr;
  unsigned char tmp[16384];
} fonte_t;

static int (*k_thr_create)(int (*)(void*), void*, unsigned, unsigned);
static int (*k_thr_join)(int, int*);

static fonte_t fon[2];           /* F_MIC e F_PC */
static volatile int rodando;
static int pelo_relogio;         /* o som do PC esta ligado: as trilhas seguem o relogio */
static int bytes_s;              /* bytes por segundo da trilha */
static unsigned t0_som;          /* o instante zero das duas trilhas */

/* A leitura de cada fonte. Sao chamadas diretas porque o cc so passa os
 * argumentos em registrador pelo nome k_ (RECVID.H). */
static int le_fonte(int i, unsigned char* buf, int max, int ms) {
  if (i == F_PC) return k_audio_capture_read_(buf, max, ms);
  return k_mic_read_(buf, max, ms);
}

static int no_anel(fonte_t* f) { return (f->esc - f->le + f->cap) % f->cap; }

/* Poe n bytes no anel; buf = 0 poe silencio. Devolve quantos couberam. So a
 * thread da fonte chama. */
static int poe(fonte_t* f, const unsigned char* buf, int n) {
  int i, livre = (f->cap - 1 - no_anel(f)) & ~3;
  if (n > livre) {
    f->perdidos += n - livre;
    n = livre;
  }
  for (i = 0; i < n; i++) f->anel[(f->esc + i) % f->cap] = buf ? buf[i] : 0;
  f->esc = (f->esc + n) % f->cap;
  return n;
}

/* ---------- silencio no som do PC ----------
 * Com nada tocando o loopback nao entrega amostra nenhuma: sem por silencio
 * no lugar, a trilha encolheria e sairia do tempo do video.
 *
 * O loopback entrega o som quando o programa escreve, ANTES de ele sair da
 * fila da placa (ate 200 ms). Uma falta de amostras menor que a fila nao e
 * silencio: a placa ainda toca o que ja veio. Por isso a conta e pelo
 * relogio: `posto` e o que a trilha ja tem, e so entra silencio quando ela
 * esta atras do tempo gravado. (10/12/26: com silencio a cada 20 ms sem
 * amostra, o mesmo tempo entrava duas vezes, como som e como silencio: 24 s
 * gravados deram 25,6 s de som.)
 *
 *  - nada ha QUIETO_MS (mais que a fila): parou mesmo, completa ate o relogio;
 *  - som vindo, mas a trilha segue mais de ATRASO_MS atras por FIRME_MS: houve
 *    um silencio curto que o caso acima nao viu, ou amostras perdidas.
 *    Completa tambem. A espera separa isso de um programa que so engasgou e
 *    ja vai escrever o resto.
 *
 * Com os dois ligados o microfone segue a mesma conta: as duas trilhas
 * comecam em t0_som e andam com o mesmo relogio, e a soma fica no tempo. */
#define QUIETO_MS 250
#define ATRASO_MS 100
#define FIRME_MS  500

static int captura(void* arg) {
  int i = (int)(long)arg, atrasada = 0;
  fonte_t* f = &fon[i];
  unsigned ult_som = t0_som - QUIETO_MS, desde = 0;
  u64 posto = 0;                     /* bytes que a trilha ja tem */
  while (rodando) {
    int n = le_fonte(i, f->tmp, 16384, 20);
    if (n < 0) {
      f->parou = 1;
      break;
    }
    if (pelo_relogio) {
      unsigned agora = relogio_ms();
      u64 devia = (u64)(agora - t0_som) * (u64)(unsigned)bytes_s / (u64)1000;
      u64 tem = posto + (u64)n;
      int falta = 0, teto;
      /* parado, ate 170 ms por volta: um salto do relogio nao enche a trilha */
      teto = n > 0 ? bytes_s * 2 : 32768;
      if (devia > tem) falta = devia - tem > (u64)teto ? teto : (int)(devia - tem);
      falta &= ~3;
      if (n > 0) {
        ult_som = agora;
        if (falta <= bytes_s / 1000 * ATRASO_MS) {
          atrasada = 0;
          falta = 0;
        } else if (!atrasada) {
          atrasada = 1;
          desde = agora;
          falta = 0;
        } else if ((int)(agora - desde) < FIRME_MS) {
          falta = 0;
        } else {
          atrasada = 0;
        }
      } else if ((int)(agora - ult_som) < QUIETO_MS) {
        falta = 0;                   /* a placa ainda toca a fila */
      }
      if (falta > 0) posto += (u64)poe(f, 0, falta);
    }
    if (n > 0) posto += (u64)poe(f, f->tmp, n);
  }
  return 0;
}

static void fecha_fonte(int i) {
  if (!fon[i].ligada) return;
  if (i == F_PC) k_audio_capture_close_();
  else k_mic_close_();
  fon[i].ligada = 0;
}

/* O anel e a thread de uma fonte ja aberta. Sem k_thread_create (kernel
 * antigo) fica sem anel: audio_le le direto, so uma fonte. */
static void abre_anel(int i, int rate, int canais) {
  fonte_t* f = &fon[i];
  f->esc = f->le = 0;
  f->perdidos = f->perdidos_lidos = 0;
  f->parou = 0;
  f->thr = 0;
  f->cap = rate * canais * 2 * ANEL_S;
  f->anel = k_thr_create && k_thr_join ? (unsigned char*)malloc((size_t)f->cap) : 0;
  if (!f->anel) return;
  f->thr = k_thr_create(captura, (void*)(long)i, 0, 0);
  if (f->thr <= 0) {
    f->thr = 0;
    free(f->anel);
    f->anel = 0;
  }
}

/* Junta os avisos (as duas fontes podem falhar). */
static void avisa(const char* s) {
  int n = (int)strlen(avisos);
  sprintf(avisos + n, "%s%.70s", n ? "; " : "", s);
}

static int abre_pc(void) {
  int r;
  if (procura_pc()) return -1;
  r = k_audio_capture_open_();
  if (r == 0) return 0;
  erro = r == -2   ? "o som do PC esta sendo gravado por outro programa"
         : r == -3 ? "sem memoria para o anel do som do PC"
         : r == -4 ? "o som do PC esta desligado (SET AUDIODESK=0 ou SET AUDIO=0)"
                   : "o som do PC recusou";
  return -1;
}

static int abre_mic(int rate, int canais) {
  int r;
  if (procura_mic()) return -1;
  r = k_mic_open_(rate, canais, 16);
  if (r == 0) return 0;
  erro = r == -2   ? "o microfone esta em uso por outro programa"
         : r == -4 ? "o microfone esta desligado (SET MIC=0; MIC /L lista)"
         : r == -5 ? "nenhum microfone"
         : r == -1 ? "o microfone nao aceita essa taxa ou canais"
                   : "o microfone recusou";
  return -1;
}

int audio_abre(int* rate, int* canais, int mic, int pc) {
  avisos[0] = 0;
  fon[F_MIC].ligada = fon[F_PC].ligada = 0;
  if (pc) {
    if (abre_pc() == 0) {
      fon[F_PC].ligada = 1;
      /* o loopback e sempre estereo; o microfone vem no mesmo formato */
      *rate = k_audio_capture_rate_ ? k_audio_capture_rate_() : 48000;
      *canais = 2;
    } else {
      avisa(erro);
    }
  }
  if (mic) {
    if (abre_mic(*rate, *canais) == 0) fon[F_MIC].ligada = 1;
    else avisa(erro);
  }
  if (!fon[F_MIC].ligada && !fon[F_PC].ligada) return -1;

  k_thr_create = (int (*)(int (*)(void*), void*, unsigned, unsigned))k_dl_sym(0, "k_thread_create", 0);
  k_thr_join = (int (*)(int, int*))k_dl_sym(0, "k_thread_join", 0);
  pelo_relogio = fon[F_PC].ligada;
  bytes_s = *rate * *canais * 2;
  rodando = 1;
  t0_som = relogio_ms();
  if (fon[F_PC].ligada) abre_anel(F_PC, *rate, *canais);
  if (fon[F_MIC].ligada) abre_anel(F_MIC, *rate, *canais);
  /* somar precisa dos dois aneis; sem um deles fica a fonte que deu certo */
  if (fon[F_PC].ligada && fon[F_MIC].ligada && (!fon[F_PC].anel || !fon[F_MIC].anel)) {
    int i = fon[F_PC].anel ? F_MIC : F_PC;
    fecha_fonte(i);
    avisa(i == F_MIC ? "sem memoria para o microfone" : "sem memoria para o som do PC");
  }
  return 0;
}

static int amostra(const unsigned char* p) {
  int v = p[0] | (p[1] << 8);
  return (v & 0x8000) ? v - 65536 : v;
}

/* Tira n bytes dos dois aneis e poe a soma em buf. */
static void mistura(unsigned char* buf, int n) {
  fonte_t* a = &fon[F_MIC];
  fonte_t* b = &fon[F_PC];
  int i;
  for (i = 0; i < n; i += 2) {
    int v = amostra(a->anel + a->le) + amostra(b->anel + b->le);
    if (v > 32767) v = 32767;      /* os dois altos juntos: corta no limite */
    if (v < -32768) v = -32768;
    buf[i] = (unsigned char)(v & 255);
    buf[i + 1] = (unsigned char)((v >> 8) & 255);
    a->le = (a->le + 2) % a->cap;
    b->le = (b->le + 2) % b->cap;
  }
}

int audio_le(unsigned char* buf, int max) {
  int mic = fon[F_MIC].ligada, pc = fon[F_PC].ligada, n = 0, i;
  fonte_t* f;
  max &= ~3;
  /* a que caiu e ja esvaziou sai: segue so com a outra */
  if (mic && pc) {
    if (fon[F_MIC].parou && no_anel(&fon[F_MIC]) < 4) mic = 0;
    else if (fon[F_PC].parou && no_anel(&fon[F_PC]) < 4) pc = 0;
  }
  if (mic && pc) {
    int a = no_anel(&fon[F_MIC]), b = no_anel(&fon[F_PC]);
    n = a < b ? a : b;
    if (n > max) n = max;
    n &= ~3;
    if (n > 0) mistura(buf, n);
    return n;
  }
  if (!mic && !pc) return 0;
  i = pc ? F_PC : F_MIC;
  f = &fon[i];
  if (!f->anel) {   /* sem thread */
    n = le_fonte(i, buf, max, 0);
  } else {
    while (n < max && f->le != f->esc) {
      buf[n++] = f->anel[f->le];
      f->le = (f->le + 1) % f->cap;
    }
    if (!n && f->parou) n = -1;
  }
  if (n < 0) {
    avisos[0] = 0;
    avisa(i == F_PC ? "o som do PC parou" : "o microfone parou");
  }
  return n;
}

/* Bytes de som perdidos desde a ultima chamada (o anel encheu). So o
 * microfone sozinho: com o som do PC as trilhas seguem o relogio, e o que
 * faltar ja entra como silencio na captura. */
int audio_perdidos(void) {
  fonte_t* f = &fon[F_MIC];
  int p = f->perdidos, d = p - f->perdidos_lidos;
  f->perdidos_lidos = p;
  return f->ligada && !pelo_relogio ? d : 0;
}

void audio_fecha(void) {
  int i, code;
  rodando = 0;
  for (i = 0; i < 2; i++) {
    fonte_t* f = &fon[i];
    if (f->thr) k_thr_join(f->thr, &code);
    f->thr = 0;
    if (f->anel) free(f->anel);
    f->anel = 0;
    fecha_fonte(i);
  }
}
