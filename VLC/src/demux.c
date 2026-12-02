/* demux.c - abre o arquivo e separa os pacotes de audio e video.
 *
 * O libavformat descobre o formato (MP4, MKV, AVI...) e acha as trilhas. A
 * thread do leitor le pacote a pacote e poe na fila de audio ou de video;
 * quando as filas estao cheias ela espera (o arquivo nao e lido inteiro na
 * memoria). O seek tambem e feito aqui: a thread principal so pede
 * (pede_seek) e o leitor pula, esvazia as filas e manda a marca de flush
 * para os decodificadores. */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "player.h"

#define MAX_BYTES_V (16 * 1024 * 1024)
#define MAX_BYTES_A (2 * 1024 * 1024)
#define MAX_PKT     400

/* ---------- fila ---------- */

void fila_init(fila_pkt* f) {
  memset(f, 0, sizeof(*f));
  pthread_mutex_init(&f->mtx, NULL);
  pthread_cond_init(&f->cond, NULL);
}

void fila_poe(fila_pkt* f, AVPacket* p) {
  pkt_no* n = av_mallocz(sizeof(*n));
  if (!n) {
    av_packet_free(&p);
    return;
  }
  n->pkt = p;
  pthread_mutex_lock(&f->mtx);
  if (f->fim) f->fim->prox = n;
  else f->ini = n;
  f->fim = n;
  f->n++;
  if (p) f->bytes += p->size;
  pthread_cond_broadcast(&f->cond);
  pthread_mutex_unlock(&f->mtx);
}

static void espera_ms(pthread_cond_t* c, pthread_mutex_t* m, int ms) {
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  ts.tv_nsec += (long)ms * 1000000L;
  ts.tv_sec += ts.tv_nsec / 1000000000L;
  ts.tv_nsec %= 1000000000L;
  pthread_cond_timedwait(c, m, &ts);
}

int fila_tira(fila_pkt* f, AVPacket** p, int ms) {
  pkt_no* n;
  pthread_mutex_lock(&f->mtx);
  if (!f->ini && ms != 0) espera_ms(&f->cond, &f->mtx, ms < 0 ? 100 : ms);
  n = f->ini;
  if (!n) {
    pthread_mutex_unlock(&f->mtx);
    return 0;
  }
  f->ini = n->prox;
  if (!f->ini) f->fim = NULL;
  f->n--;
  if (n->pkt) f->bytes -= n->pkt->size;
  pthread_cond_broadcast(&f->cond);
  pthread_mutex_unlock(&f->mtx);
  *p = n->pkt;
  av_free(n);
  return 1;
}

void fila_limpa(fila_pkt* f) {
  pkt_no* n;
  pthread_mutex_lock(&f->mtx);
  while ((n = f->ini)) {
    f->ini = n->prox;
    if (n->pkt) av_packet_free(&n->pkt);
    av_free(n);
  }
  f->fim = NULL;
  f->n = 0;
  f->bytes = 0;
  pthread_cond_broadcast(&f->cond);
  pthread_mutex_unlock(&f->mtx);
}

static int fila_cheia(player* p) {
  int cheia;
  pthread_mutex_lock(&p->fv.mtx);
  cheia = p->fv.bytes > MAX_BYTES_V || p->fv.n > MAX_PKT;
  pthread_mutex_unlock(&p->fv.mtx);
  if (cheia) return 1;
  pthread_mutex_lock(&p->fa.mtx);
  cheia = p->fa.bytes > MAX_BYTES_A || p->fa.n > MAX_PKT;
  pthread_mutex_unlock(&p->fa.mtx);
  return cheia;
}

/* ---------- abrir ---------- */

/* O FFmpeg do SODOS e compilado com --target-os=none, sem HAVE_DOS_PATHS:
 * "D:\X.MP4" seria lido como o protocolo "D". Com "file:" na frente o
 * caminho vai inteiro para o open() do port. */
void url_do_caminho(char* out, int max, const char* caminho) {
  if (caminho[0] && caminho[1] == ':') snprintf(out, max, "file:%s", caminho);
  else snprintf(out, max, "%s", caminho);
}

int demux_abre(player* p, const char* caminho) {
  int r;
  char url[600];
  snprintf(p->caminho, sizeof(p->caminho), "%s", caminho);
  url_do_caminho(url, sizeof(url), caminho);
  r = avformat_open_input(&p->fmt, url, NULL, NULL);
  if (r < 0) return r;
  r = avformat_find_stream_info(p->fmt, NULL);
  if (r < 0) return r;
  p->iv = av_find_best_stream(p->fmt, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
  p->ia = av_find_best_stream(p->fmt, AVMEDIA_TYPE_AUDIO, -1, p->iv, NULL, 0);
  if (p->iv >= 0 && (p->fmt->streams[p->iv]->disposition & AV_DISPOSITION_ATTACHED_PIC))
    p->iv = -1;   /* capa de MP3: nao e video */
  if (p->iv < 0 && p->ia < 0) return AVERROR_STREAM_NOT_FOUND;
  p->duracao = p->fmt->duration > 0 ? p->fmt->duration / (double)AV_TIME_BASE : 0;
  p->inicio = p->fmt->start_time != AV_NOPTS_VALUE ? p->fmt->start_time / (double)AV_TIME_BASE : 0;
  fila_init(&p->fa);
  fila_init(&p->fv);
  return 0;
}

void demux_fecha(player* p) {
  fila_limpa(&p->fa);
  fila_limpa(&p->fv);
  if (p->fmt) avformat_close_input(&p->fmt);
}

/* ---------- a thread ---------- */

static void faz_seek(player* p) {
  int64_t alvo;
  double s, pedido;
  pthread_mutex_lock(&p->mtx);
  s = pedido = p->seek_alvo;
  pthread_mutex_unlock(&p->mtx);
  if (s < 0) s = 0;
  if (p->duracao > 0 && s > p->duracao) s = p->duracao;
  alvo = (int64_t)(s * AV_TIME_BASE);
  if (p->fmt->start_time != AV_NOPTS_VALUE) alvo += p->fmt->start_time;
  /* o quadro-chave antes do alvo: o video recomeca limpo */
  avformat_seek_file(p->fmt, -1, INT64_MIN, alvo, alvo, 0);
  fila_limpa(&p->fa);
  fila_limpa(&p->fv);
  pthread_mutex_lock(&p->mtx);
  p->serie++;
  p->eof = 0;
  /* trilha que nao existe continua "acabada", senao o fim nunca e visto */
  p->a_fim = p->ia < 0;
  p->v_fim = p->iv < 0;
  p->a_valido = 0;
  pthread_mutex_unlock(&p->mtx);
  if (p->ia >= 0) fila_poe(&p->fa, NULL);   /* marca: esvazie o decodificador */
  if (p->iv >= 0) fila_poe(&p->fv, NULL);
  relogio_acerta(p, s);
  /* So agora o pedido sai: ate aqui eof/a_fim/v_fim ainda eram os de antes,
   * e o main.c nao pode achar que e o fim no meio do pulo. Um pedido novo
   * que chegou durante o pulo fica valendo. */
  pthread_mutex_lock(&p->mtx);
  if (p->seek_alvo == pedido) p->seek_pedido = 0;
  pthread_mutex_unlock(&p->mtx);
}

void* demux_thread(void* arg) {
  player* p = arg;
  while (!p->parar) {
    AVPacket* pkt;
    int r;
    if (p->seek_pedido) {
      faz_seek(p);
      continue;
    }
    if (p->eof || fila_cheia(p)) {
      usleep(10000);
      continue;
    }
    pkt = av_packet_alloc();
    if (!pkt) break;
    r = av_read_frame(p->fmt, pkt);
    if (r < 0) {
      av_packet_free(&pkt);
      if (r == AVERROR(EAGAIN)) continue;
      p->eof = 1;   /* fim ou erro: os decodificadores esvaziam o que tem */
      continue;
    }
    if (pkt->stream_index == p->iv) {
      p->n_pv++;
      fila_poe(&p->fv, pkt);
    } else if (pkt->stream_index == p->ia) {
      p->n_pa++;
      fila_poe(&p->fa, pkt);
    }
    else av_packet_free(&pkt);
  }
  return NULL;
}
