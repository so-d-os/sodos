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
 * No MKV (RECVID_MKV) o passo so tira a tela, e so isso fica no laco do WIN.
 * O "obreiro", uma thread em outra CPU, le o som, converte, comprime (VP9 e
 * Opus, RECVP9.C) e grava (RECMKV.C). Cada quadro leva a sua hora no arquivo:
 * se a compressao atrasar, um quadro e pulado, sem repetir o anterior. Um
 * quadro igual ao anterior nao e gravado (so um por segundo). Perto do limite
 * de arquivo do SODOS (2 GB) a gravacao continua em NOME_2.MKV, NOME_3.MKV...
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
#ifdef RECVID_MKV
#include <pthread.h>
#endif

#define ABUF (64 * 1024)

/* O maior arquivo de cada parte do MKV: o k_fsize e int, e o MPLAY nao abre
 * um arquivo de 2 GB ou mais. */
#define PARTE_MAX 1900000000u
#define CHAVE_MS  10000u   /* um quadro-chave a cada 10 s (o pulo do MPLAY) */
#define IGUAL_MS  1000u    /* tela parada: um quadro por segundo */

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
static int usa_mkv;        /* a gravacao de agora e MKV */
static u64 total_partes;   /* MKV: bytes das partes ja fechadas */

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
int grava_mkv(void) { return usa_mkv; }

int grava_tem_mkv(void) {
#ifdef RECVID_MKV
  return 1;
#else
  return 0;
#endif
}

unsigned grava_kb(void) {
#ifdef RECVID_MKV
  if (usa_mkv) return (unsigned)((total_partes + mkv_bytes()) / 1024);
#endif
  return avi_bytes() / 1024;
}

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

#ifdef RECVID_MKV
static int mkv_som(void);
#endif

/* Grava o som juntado (amostras inteiras); o resto fica no comeco. */
static int grava_som(void) {
  int n = acum - acum % ba;
#ifdef RECVID_MKV
  if (usa_mkv) return mkv_som();
#endif
  if (n <= 0) return 0;
  if (avi_som(abuf, n)) return -1;
  memmove(abuf, abuf + n, (size_t)(acum - n));
  acum -= n;
  return 0;
}

/* Le o som que chegou e grava. O que o anel do RECAUDIO perdeu vira silencio,
 * senao o som encolhe e sai do tempo da imagem. 0 ok, -1 erro. */
static int passo_som(void) {
  int n, perdeu;
  if (!som) return 0;
  perdeu = audio_perdidos();
  perdeu -= perdeu % ba;
  while (perdeu > 0) {
    int z = ABUF - acum;
    if (z > perdeu) z = perdeu;
    memset(abuf + acum, 0, (size_t)z);
    acum += z;
    perdeu -= z;
    if (acum >= pedaco_som && grava_som()) return -1;
  }
  n = audio_le(abuf + acum, ABUF - acum);
  if (n > 0) {
    acum += n;
    if (acum >= pedaco_som && grava_som()) return -1;
  } else if (n < 0) {
    sprintf(cfg.aviso, "%s; segue so o video", audio_erro());
    audio_fecha();
    som = 0;
  }
  return 0;
}

/* ---------- MKV: o obreiro ---------- */
#ifdef RECVID_MKV

#define JOB_JPEG   1        /* jpg: um JPEG da webcam */
#define JOB_QUADRO 2        /* q: pronto (YUY2 da webcam) */
#define JOB_TELA   3        /* o rgba do RECTELA: falta o tela_converte */

static pthread_t ob_tid;
static int ob_vivo;
static volatile int job;    /* JOB_*: quem chama poe, o obreiro zera */
static volatile int ob_sair, ob_falhou;
static int job_n;
static unsigned job_ms;
static unsigned vez;        /* quadros que o relogio ja pediu */

static quadro_t qa;         /* o ultimo quadro gravado */
static int tem_qa;
static unsigned ult_ms, chave_ms, parte_ms;   /* ms da gravacao; parte_ms: o comeco da parte */
static int quer_chave, parte;
static char parte_nome[160];
static unsigned char cab_opus[19];
static int mkv_hz, preskip;
static u64 amostras;        /* de som, ja gravadas */

static int erro_mkv(const char* e) {
  falha(parte_nome, e);
  return -1;
}

/* Abre a parte (1 = o nome pedido, 2 = NOME_2...). ms = quando ela comeca. */
static int abre_parte(unsigned ms) {
  char* ponto;
  parte++;
  strcpy(parte_nome, cfg.arquivo);
  if (parte > 1) {
    ponto = strrchr(parte_nome, '.');
    if (!ponto || strchr(ponto, '\\') || strchr(ponto, '/')) ponto = parte_nome + strlen(parte_nome);
    sprintf(ponto, "_%d%s", parte, cfg.arquivo + (ponto - parte_nome));
  }
  parte_ms = ms;
  quer_chave = 1;
  if (mkv_abre(parte_nome, q.w, q.h, mkv_hz, cfg.canais, cab_opus, 19, preskip)) return erro_mkv(mkv_erro());
  return 0;
}

/* O som juntado, em pedacos de 20 ms. */
static int mkv_som(void) {
  unsigned char out[4000];
  int i = 0, n;
  while (acum - i >= pedaco_som) {
    unsigned ms = (unsigned)(amostras * 1000 / (unsigned)cfg.hz);
    n = cod_som(abuf + i, pedaco_som / ba, out, (int)sizeof(out));
    if (n < 0) return erro_mkv(cod_erro());
    if (ms >= parte_ms && mkv_bloco(2, ms - parte_ms, 1, out, n)) return erro_mkv(mkv_erro());
    amostras += (unsigned)(pedaco_som / ba);
    i += pedaco_som;
  }
  memmove(abuf, abuf + i, (size_t)(acum - i));
  acum -= i;
  return 0;
}

static int igual(void) {
  size_t n = (size_t)q.w * q.h;
  return tem_qa && !memcmp(q.y, qa.y, n) && !memcmp(q.cb, qa.cb, n / 4) && !memcmp(q.cr, qa.cr, n / 4);
}

/* Converte, comprime e grava o quadro do job. */
static int mkv_quadro(void) {
  const unsigned char* p = 0;
  quadro_t t;
  int n = 0, chave, ig;
  if (job == JOB_TELA) tela_converte(&q, 0, q.h);
  else if (job == JOB_JPEG && cod_jpeg(jpg, job_n, &q)) return 0;   /* quadro estragado */
  cod_faixa_video(&q);
  quadros++;
  ig = igual();
  if (ig && job_ms - ult_ms < IGUAL_MS) return 0;
  if (tem_qa && job_ms <= ult_ms) return 0;
  if (mkv_bytes() > PARTE_MAX) {
    total_partes += mkv_bytes();
    if (mkv_fecha(job_ms - parte_ms)) return erro_mkv(mkv_erro());
    if (abre_parte(job_ms)) return -1;
  }
  chave = quer_chave || (!ig && job_ms - chave_ms >= CHAVE_MS);
  if (cod_video(&q, job_ms, &chave, &p, &n)) return erro_mkv(cod_erro());
  if (n > 0) {
    if (mkv_bloco(1, job_ms - parte_ms, chave, p, n)) return erro_mkv(mkv_erro());
    if (chave) {
      chave_ms = job_ms;
      quer_chave = 0;
    }
  }
  ult_ms = job_ms;
  tem_qa = 1;
  t = qa;      /* este vira o anterior */
  qa = q;
  q = t;
  return 0;
}

static void* obreiro(void* arg) {
  (void)arg;
  for (;;) {
    int fim = ob_sair;     /* antes do job: o ultimo quadro ainda entra */
    if (!ob_falhou && passo_som()) ob_falhou = 1;
    if (job) {
      if (!ob_falhou && mkv_quadro()) ob_falhou = 1;
      __sync_synchronize();
      job = 0;
    } else if (fim) {
      break;
    } else {
      k_futex_wait(&job, 0, 10);
    }
  }
  if (!ob_falhou && acum > 0) {   /* o resto do som, completado com silencio */
    int z = pedaco_som - acum % pedaco_som;
    if (acum % pedaco_som && acum + z <= ABUF) {
      memset(abuf + acum, 0, (size_t)z);
      acum += z;
    }
    if (mkv_som()) ob_falhou = 1;
  }
  return 0;
}

static int obreiro_liga(void) {
  pthread_attr_t a;
  job = ob_sair = ob_falhou = 0;
  vez = 0;
  pthread_attr_init(&a);
  pthread_attr_setstacksize(&a, 2 * 1024 * 1024);   /* o Opus usa bastante pilha */
  ob_vivo = pthread_create(&ob_tid, &a, obreiro, 0) == 0;
  pthread_attr_destroy(&a);
  return ob_vivo ? 0 : -1;
}

static void obreiro_desliga(void) {
  if (!ob_vivo) return;
  ob_sair = 1;
  k_futex_wake(&job, 1);
  pthread_join(ob_tid, 0);
  ob_vivo = 0;
}

/* O passo do MKV: so tira o quadro e entrega ao obreiro. */
static int passo_mkv(void) {
  unsigned agora, devidos;
  if (ob_falhou) return -1;
  agora = relogio_ms() - inicio;
  devidos = (unsigned)((u64)agora * (unsigned)cfg.qps / 1000) + 1;
  if (vez < devidos && !job) {
    int tipo = JOB_TELA, n = 0;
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
    if (tipo) {   /* 0 = a webcam nao tem quadro novo: tenta de novo */
      if (vez) repetidos += devidos - vez - 1;
      vez = devidos;
      job_n = n;
      job_ms = agora;
      __sync_synchronize();
      job = tipo;
      k_futex_wake(&job, 1);
    }
  }
  return 0;
}
#endif

static void solta_tudo(void) {
#ifdef RECVID_MKV
  obreiro_desliga();
  cod_fecha();
  quadro_libera(&qa);
#endif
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
  usa_mkv = 0;
#ifdef RECVID_MKV
  r = (int)strlen(cfg.arquivo);
  if (r > 4 && cfg.arquivo[r - 4] == '.' && (cfg.arquivo[r - 3] | 32) == 'a' &&
      (cfg.arquivo[r - 2] | 32) == 'v' && (cfg.arquivo[r - 1] | 32) == 'i')
    cfg.avi = 1;
  usa_mkv = !cfg.avi;
  if (usa_mkv && !cod_som_taxa(cfg.hz)) cfg.hz = 48000;
  total_partes = amostras = 0;
  parte = tem_qa = mkv_hz = preskip = 0;
  ult_ms = chave_ms = 0;
#endif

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
#ifdef RECVID_MKV
  if (usa_mkv && quadro_aloca(&qa, w, h)) {
    falha("sem memoria", 0);
    solta_tudo();
    return -1;
  }
  if (usa_mkv && cod_video_abre(w, h, cfg.qualidade)) {
    falha(cod_erro(), 0);
    solta_tudo();
    return -1;
  }
#endif
  if (!usa_mkv) faixas_inicia(w, h, 0);   /* uma thread de JPEG por CPU (FAIXAS.C) */

  /* som (sem fonte, grava so o video e avisa em grava_aviso) */
  cfg.aviso[0] = 0;
  if (cfg.som_mic || cfg.som_pc) {
    if (cfg.som_mic && cfg.mic > 0) audio_usa(cfg.mic);   /* o escolhido na janela de controle */
    if (audio_abre(&cfg.hz, &cfg.canais, cfg.som_mic, cfg.som_pc) == 0) som = 1;
    if (audio_erro()[0]) sprintf(cfg.aviso, "%s%s", som ? "" : "sem som: ", audio_erro());
  }
  if (cfg.seta && cfg.origem != ORIGEM_WEBCAM && cfg.origem != ORIGEM_TEXTO && tela_seta(1)) {
    int n = (int)strlen(cfg.aviso);
    snprintf(cfg.aviso + n, sizeof(cfg.aviso) - (size_t)n, "%ssem a seta do mouse (kernel antes do build 500)",
             n ? "; " : "");
  }
  ba = cfg.canais * 2;
  pedaco_som = cfg.hz / 10 * ba;
  if (pedaco_som > ABUF / 2) pedaco_som = ABUF / 2;
  if (usa_mkv) pedaco_som = cfg.hz / 50 * ba;   /* o Opus vai de 20 em 20 ms */

  /* arquivo */
  if (!cfg.arquivo[0]) {
    int t = k_time();
    sprintf(cfg.arquivo, "D:\\TEMP\\RC%06d.%s", t < 0 ? 0 : t, usa_mkv ? "MKV" : "AVI");
  }
#ifdef RECVID_MKV
  if (usa_mkv) {
    if (som) {
      if (cod_som_abre(cfg.hz, cfg.canais, cab_opus, &preskip)) {
        falha(cod_erro(), 0);
        solta_tudo();
        return -1;
      }
      mkv_hz = cfg.hz;
    }
    if (abre_parte(0)) {
      solta_tudo();
      return -1;
    }
  } else
#endif
  if (avi_abre(cfg.arquivo, w, h, cfg.qps, som ? cfg.hz : 0, cfg.canais)) {
    falha(cfg.arquivo, avi_erro());
    solta_tudo();
    return -1;
  }
  cfg.vw = w;
  cfg.vh = h;
  inicio = relogio_ms();
  ult_vivo = inicio;
#ifdef RECVID_MKV
  if (usa_mkv && obreiro_liga()) {
    falha("nao consegui criar a thread de gravacao", 0);
    mkv_fecha(0);
    solta_tudo();
    return -1;
  }
#endif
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

#ifdef RECVID_MKV
  if (usa_mkv) {
    if (passo_mkv()) return -1;
    goto vivo;
  }
#endif

  /* 1. som */
  if (passo_som()) {
    falha(avi_erro(), 0);
    return -1;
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

#ifdef RECVID_MKV
vivo:
#endif
  agora = relogio_ms() - inicio;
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
#ifdef RECVID_MKV
  unsigned dur;
#endif
  if (!ativa) return 0;
  motor_desliga();   /* antes de tudo: o motor usa o que vai ser solto */
  ativa = 0;
#ifdef RECVID_MKV
  if (usa_mkv) {
    dur = relogio_ms() - inicio;
    obreiro_desliga();              /* o ultimo quadro e o resto do som */
    if (ob_falhou) r = -1;
    solta_tudo();
    if (mkv_fecha(dur - parte_ms)) r = erro_mkv(mkv_erro());
    return r;
  }
#endif
  if (acum && grava_som()) r = -1;   /* o resto do som */
  solta_tudo();
  if (avi_fecha()) {
    falha(avi_erro(), 0);
    r = -1;
  }
  return r;
}
