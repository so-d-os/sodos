/* GRAVA.C - o motor da gravacao: liga a origem, o som e o arquivo e grava
 * um passo de cada vez. Quem usa: a linha de comando (MAIN.C) e a janela de
 * controle (CONTROLE.C), que chamam grava_passo no laco delas.
 *
 * Um passo:
 *   1. le o som que o microfone ja captou e grava em pedacos de ~100 ms;
 *   2. ve pelo relogio (RELOGIO.C) quantos quadros o video ja devia ter;
 *   3. se falta quadro: captura (RECTELA ou RECWEBCM), codifica (JPEG.C) e
 *      grava; se ficou para tras, repete o ultimo ate alcancar o relogio.
 *
 * Indicador REC (kernel/rec.h, REC.DLL): grava_inicia acende o ponto
 * vermelho no "mostrar desktop" da barra com k_rec(K_REC_LIGA) e o passo
 * avisa o kernel a cada segundo; grava_para apaga. Num kernel sem k_rec a
 * gravacao funciona igual, so sem o ponto (e sem as telas de texto, que
 * precisam do REC.DLL).
 *
 * Tela de texto numa thread (o "motor"): a janela de controle e uma tarefa
 * do WIN, e o WIN para as tarefas dele quando sai da tela. Quem ia para a
 * Ctrl+F1 gravar o que acontecia la parava a gravacao junto (02/12/26: 2 s
 * de video, 28 s de som). Na tela de texto o motor chama o passo numa thread
 * (outra CPU), que segue com o WIN parado; grava_passo so conta o estado.
 * O k_rec numa thread precisa do kernel build 326; num kernel anterior o
 * motor ve a recusa logo na entrada e o passo volta para quem chama. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <so.h>
#include "RECVID.H"

#define ABUF (64 * 1024)

/* O nome PRECISA comecar com k_ (RECVID.H explica). */
static int (*k_rec_)(int, int, void*, int);
static int rec_procurado, rec_ligado;

static grava_cfg cfg;
static quadro_t q;
static unsigned char *jpg, *abuf;
static int jmax, ba, pedaco_som, acum, som;
static unsigned inicio, ult_vivo, quadros, repetidos;
static int ativa;
static char erro[160];

/* motor (tela de texto numa thread) */
static int (*k_thr_create)(int (*)(void*), void*, unsigned, unsigned);
static int (*k_thr_join)(int, int*);
static int (*k_fx_wait)(volatile int*, int, int);
static int motor_tid;
static volatile int motor_parar, motor_fim, motor_r;   /* motor_fim: 1 = saiu com motor_r */
static volatile int motor_ok;                          /* 1 = rodando; -1 = o kernel recusou */
static volatile int nunca;
static int passo(void);

const char* grava_erro(void) { return erro; }
int grava_ativa(void) { return ativa; }
unsigned grava_ms(void) { return ativa ? relogio_ms() - inicio : 0; }
unsigned grava_quadros(void) { return quadros; }
unsigned grava_repetidos(void) { return repetidos; }
int grava_com_som(void) { return som; }

/* k_rec do kernel, ou -9 num kernel sem ele (antes do build 315). */
int rec_k(int op, int a, void* buf, int max) {
  if (!rec_procurado) {
    k_rec_ = (int (*)(int, int, void*, int))k_dl_sym(0, "k_rec", 0);
    rec_procurado = 1;
  }
  if (!k_rec_) return -9;
  return k_rec_(op, a, buf, max);
}

static void falha(const char* a, const char* b) {
  sprintf(erro, "%s%s%s", a, b ? ": " : "", b ? b : "");
}

/* Grava o som juntado (amostras inteiras); o resto fica no comeco. */
static int grava_som(void) {
  int n = acum - acum % ba;
  if (n <= 0) return 0;
  if (avi_som(abuf, n)) return -1;
  memmove(abuf, abuf + n, (size_t)(acum - n));
  acum -= n;
  return 0;
}

static void solta_tudo(void) {
  if (som) audio_fecha();
  som = 0;
  if (cfg.origem == ORIGEM_WEBCAM) cam_fecha();
  else tela_fecha();
  faixas_fecha();
  quadro_libera(&q);
  if (jpg) free(jpg);
  if (abuf) free(abuf);
  jpg = abuf = 0;
  if (rec_ligado) rec_k(K_REC_DESLIGA, 0, 0, 0);
  rec_ligado = 0;
}

/* A thread do motor: o passo em laco ate pedirem para parar. */
static int motor(void* arg) {
  (void)arg;
  if (rec_k(K_REC_ESTADO, 0, 0, 0) < 0) {   /* kernel sem k_rec em thread */
    motor_ok = -1;
    motor_fim = 1;
    return 0;
  }
  motor_ok = 1;
  while (!motor_parar) {
    int r = passo();
    if (r != 0) {
      motor_r = r;
      break;
    }
    k_fx_wait(&nunca, 0, 4);   /* ~4 ms entre um passo e outro */
  }
  motor_fim = 1;
  return 0;
}

static void motor_liga(void) {
  motor_tid = 0;
  motor_parar = motor_fim = motor_r = motor_ok = 0;
  if (cfg.origem != ORIGEM_TEXTO) return;
  k_thr_create = (int (*)(int (*)(void*), void*, unsigned, unsigned))k_dl_sym(0, "k_thread_create", 0);
  k_thr_join = (int (*)(int, int*))k_dl_sym(0, "k_thread_join", 0);
  k_fx_wait = (int (*)(volatile int*, int, int))k_dl_sym(0, "k_futex_wait", 0);
  if (!k_thr_create || !k_thr_join || !k_fx_wait) return;
  motor_tid = k_thr_create(motor, 0, 0, 0);
  if (motor_tid <= 0) {
    motor_tid = 0;
    return;
  }
  while (!motor_ok && !motor_fim) k_fx_wait(&nunca, 0, 5);   /* entrou ou recusou */
  if (motor_ok < 0) {   /* kernel antigo: o passo fica com quem chama */
    int code;
    k_thr_join(motor_tid, &code);
    motor_tid = 0;
  }
}

static void motor_desliga(void) {
  int code;
  if (!motor_tid) return;
  motor_parar = 1;
  k_thr_join(motor_tid, &code);
  motor_tid = 0;
}

int grava_inicia(const grava_cfg* c) {
  int w = 0, h = 0, r;
  if (ativa) return 0;
  cfg = *c;
  erro[0] = 0;
  quadros = repetidos = 0;
  acum = 0;
  som = 0;
  if (cfg.qps <= 0) cfg.qps = cfg.origem == ORIGEM_WEBCAM ? 15 : 10;
  if (cfg.qps > 60) cfg.qps = 60;
  if (cfg.qualidade <= 0) cfg.qualidade = 75;
  if (cfg.hz <= 0) cfg.hz = 48000;
  if (cfg.canais != 2) cfg.canais = 1;

  /* o indicador antes da origem: as telas de texto precisam do REC.DLL */
  r = rec_k(K_REC_LIGA, 0, 0, 0);
  rec_ligado = r == 0;
  if (cfg.origem == ORIGEM_TEXTO && !rec_ligado) {
    falha(r == -9 ? "este kernel nao grava telas de texto (precisa do build 315)"
                  : "falta o REC.DLL em D:\\SODOS\\DRV", 0);
    return -1;
  }

  /* origem do video */
  if (cfg.origem == ORIGEM_WEBCAM) {
    if (cam_abre(cfg.cam_w, cfg.cam_h, &w, &h)) {
      falha(cam_erro(), 0);
      solta_tudo();
      return -1;
    }
  } else {
    int escala = cfg.escala;
    if (escala <= 0) escala = (cfg.origem == ORIGEM_TEXTO || cfg.w <= 1280) ? 100 : 50;
    if (cfg.origem == ORIGEM_TEXTO) r = tela_abre_texto(cfg.vt, escala, &w, &h);
    else r = tela_abre(cfg.origem == ORIGEM_JANELA ? cfg.janela : 0, cfg.x, cfg.y, cfg.w, cfg.h, escala, &w, &h);
    if (r) {
      falha(tela_erro(), 0);
      solta_tudo();
      return -1;
    }
  }
  jmax = w * h * 3 + 65536;
  jpg = (unsigned char*)malloc((size_t)jmax);
  abuf = (unsigned char*)malloc(ABUF);
  if (quadro_aloca(&q, w, h) || !jpg || !abuf) {
    falha("sem memoria", 0);
    solta_tudo();
    return -1;
  }
  faixas_inicia(w, h, 0);   /* uma thread de JPEG por CPU (FAIXAS.C) */

  /* som (sem fonte, grava so o video e avisa em grava_aviso) */
  cfg.aviso[0] = 0;
  if (cfg.som_mic || cfg.som_pc) {
    if (cfg.som_mic && cfg.mic > 0) audio_usa(cfg.mic);   /* o escolhido na janela de controle */
    if (audio_abre(&cfg.hz, &cfg.canais, cfg.som_mic, cfg.som_pc) == 0) som = 1;
    if (audio_erro()[0]) sprintf(cfg.aviso, "%s%s", som ? "" : "sem som: ", audio_erro());
  }
  ba = cfg.canais * 2;
  pedaco_som = cfg.hz / 10 * ba;
  if (pedaco_som > ABUF / 2) pedaco_som = ABUF / 2;

  /* arquivo */
  if (!cfg.arquivo[0]) {
    int t = k_time();
    sprintf(cfg.arquivo, "D:\\TEMP\\RC%06d.AVI", t < 0 ? 0 : t);
  }
  if (avi_abre(cfg.arquivo, w, h, cfg.qps, som ? cfg.hz : 0, cfg.canais)) {
    falha(cfg.arquivo, avi_erro());
    solta_tudo();
    return -1;
  }
  cfg.vw = w;
  cfg.vh = h;
  inicio = relogio_ms();
  ult_vivo = inicio;
  ativa = 1;
  motor_liga();
  return 0;
}

const grava_cfg* grava_atual(void) { return &cfg; }

/* 0 = segue, 1 = chegou ao limite de tempo, -1 = erro (grava_erro).
 * Com o motor ligado so diz como ele esta. */
int grava_passo(void) {
  if (!ativa) return -1;
  if (motor_tid) return motor_fim ? motor_r : 0;
  return passo();
}

static int passo(void) {
  unsigned agora, devidos;
  int n, r;
  if (!ativa) return -1;
  relogio_calibra();

  /* 1. som. O que o anel do RECAUDIO perdeu vira silencio, senao o som
   * encolhe e sai do tempo da imagem. */
  if (som) {
    int perdeu = audio_perdidos();
    perdeu -= perdeu % ba;
    while (perdeu > 0) {
      int z = ABUF - acum;
      if (z > perdeu) z = perdeu;
      memset(abuf + acum, 0, (size_t)z);
      acum += z;
      perdeu -= z;
      if (acum >= pedaco_som && grava_som()) {
        falha(avi_erro(), 0);
        return -1;
      }
    }
    n = audio_le(abuf + acum, ABUF - acum);
    if (n > 0) {
      acum += n;
      if (acum >= pedaco_som && grava_som()) {
        falha(avi_erro(), 0);
        return -1;
      }
    } else if (n < 0) {
      sprintf(cfg.aviso, "%s; segue so o video", audio_erro());
      audio_fecha();
      som = 0;
    }
  }

  /* 2 e 3. video */
  agora = relogio_ms() - inicio;
  devidos = (unsigned)((u64)agora * (unsigned)cfg.qps / 1000) + 1;
  if (quadros < devidos) {
    int tipo = 2;
    n = 0;
    if (cfg.origem == ORIGEM_WEBCAM) {
      tipo = cam_captura(&q, jpg, jmax, &n);
      if (tipo < 0) {
        falha(cam_erro(), 0);
        return -1;
      }
    } else if (tela_tira()) {
      falha(tela_erro(), 0);
      return -1;
    }
    /* a conversao (tela) e o JPEG rodam em faixas, nas varias CPUs */
    if (cfg.origem != ORIGEM_WEBCAM) n = faixas_codifica(&q, cfg.qualidade, tela_converte, jpg, jmax);
    else if (tipo == 2) n = faixas_codifica(&q, cfg.qualidade, 0, jpg, jmax);
    if (tipo == 0 || n <= 0) r = quadros ? avi_repete() : 0;   /* nada novo: repete */
    else r = avi_quadro(jpg, n);
    if (r) {
      falha(avi_erro(), 0);
      return -1;
    }
    if (tipo != 0 || quadros) quadros++;
    agora = relogio_ms() - inicio;
    devidos = (unsigned)((u64)agora * (unsigned)cfg.qps / 1000) + 1;
    while (quadros && quadros < devidos) {   /* o quadro demorou */
      if (avi_repete()) {
        falha(avi_erro(), 0);
        return -1;
      }
      quadros++;
      repetidos++;
    }
  }

  /* o kernel apaga o ponto REC se o programa parar de avisar */
  if (rec_ligado && relogio_ms() - ult_vivo >= 1000) {
    ult_vivo = relogio_ms();
    rec_k(K_REC_VIVO, 0, 0, 0);
  }
  if (cfg.segundos > 0 && agora >= (unsigned)cfg.segundos * 1000) return 1;
  return 0;
}

/* Fecha o arquivo (indice e cabecalho). 0 ok, -1 erro (grava_erro). */
int grava_para(void) {
  int r = 0;
  if (!ativa) return 0;
  motor_desliga();   /* antes de tudo: o motor usa o que vai ser solto */
  ativa = 0;
  if (acum && grava_som()) r = -1;   /* o resto do som */
  solta_tudo();
  if (avi_fecha()) {
    falha(avi_erro(), 0);
    r = -1;
  }
  return r;
}
