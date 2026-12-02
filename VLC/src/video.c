/* video.c - decodifica o video numa thread e deixa os quadros numa fila.
 *
 * O decodificador do FFmpeg usa varias threads (thread_count): com os
 * pthreads do port elas rodam em outras CPUs, e e isso que deixa H.264/HEVC
 * em HD tocar em tempo real sem placa de video.
 *
 * A fila guarda ate QUADROS quadros ja decodificados (no formato do
 * decodificador, quase sempre YUV 4:2:0). Quem converte para RGBA e no
 * tamanho da janela e a thread principal, na hora de mostrar (main.c),
 * para converter so os quadros que vao mesmo para a tela. */
#include <unistd.h>
#include "player.h"

int video_abre(player* p) {
  AVStream* st;
  const AVCodec* c;
  int i;
  if (p->iv < 0) return 0;
  st = p->fmt->streams[p->iv];
  c = avcodec_find_decoder(st->codecpar->codec_id);
  if (!c) return AVERROR_DECODER_NOT_FOUND;
  p->dec_v = avcodec_alloc_context3(c);
  if (!p->dec_v) return AVERROR(ENOMEM);
  if (avcodec_parameters_to_context(p->dec_v, st->codecpar) < 0) return AVERROR(EINVAL);
  p->dec_v->thread_count = 4;
  p->dec_v->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
  if (avcodec_open2(p->dec_v, c, NULL) < 0) return AVERROR(EINVAL);
  for (i = 0; i < QUADROS; i++) {
    p->q[i].fr = av_frame_alloc();
    if (!p->q[i].fr) return AVERROR(ENOMEM);
  }
  return 0;
}

void video_fecha(player* p) {
  int i;
  for (i = 0; i < QUADROS; i++)
    if (p->q[i].fr) av_frame_free(&p->q[i].fr);
  if (p->dec_v) avcodec_free_context(&p->dec_v);
}

quadro* video_espia(player* p) {
  quadro* q = NULL;
  pthread_mutex_lock(&p->mtx);
  if (p->q_n > 0) q = &p->q[p->q_le];
  pthread_mutex_unlock(&p->mtx);
  return q;
}

void video_solta(player* p) {
  pthread_mutex_lock(&p->mtx);
  if (p->q_n > 0) {
    av_frame_unref(p->q[p->q_le].fr);
    p->q_le = (p->q_le + 1) % QUADROS;
    p->q_n--;
    pthread_cond_broadcast(&p->cond);
  }
  pthread_mutex_unlock(&p->mtx);
}

static void esvazia_quadros(player* p) {
  pthread_mutex_lock(&p->mtx);
  while (p->q_n > 0) {
    av_frame_unref(p->q[p->q_le].fr);
    p->q_le = (p->q_le + 1) % QUADROS;
    p->q_n--;
  }
  pthread_cond_broadcast(&p->cond);
  pthread_mutex_unlock(&p->mtx);
}

/* Poe o quadro na fila, esperando lugar. */
static void guarda(player* p, AVFrame* fr, int serie) {
  AVStream* st = p->fmt->streams[p->iv];
  double pts = fr->best_effort_timestamp != AV_NOPTS_VALUE
                   ? fr->best_effort_timestamp * av_q2d(st->time_base) - p->inicio
                   : -1;
  pthread_mutex_lock(&p->mtx);
  while (p->q_n == QUADROS && !p->parar && serie == p->serie) {
    pthread_mutex_unlock(&p->mtx);
    usleep(5000);
    pthread_mutex_lock(&p->mtx);
  }
  if (!p->parar && serie == p->serie) {
    quadro* q = &p->q[p->q_esc];
    av_frame_move_ref(q->fr, fr);
    q->pts = pts;
    q->serie = serie;
    p->q_esc = (p->q_esc + 1) % QUADROS;
    p->q_n++;
  }
  pthread_mutex_unlock(&p->mtx);
  av_frame_unref(fr);
}

void* video_thread(void* arg) {
  player* p = arg;
  AVFrame* fr = av_frame_alloc();
  int serie = p->serie;
  while (!p->parar && fr) {
    AVPacket* pkt = NULL;
    int r = fila_tira(&p->fv, &pkt, 50);
    if (r == 0) {
      if (p->eof && !p->v_fim) {   /* fim: tira os quadros que o decodificador segura */
        avcodec_send_packet(p->dec_v, NULL);
        while (avcodec_receive_frame(p->dec_v, fr) == 0) guarda(p, fr, serie);
        avcodec_flush_buffers(p->dec_v);
        p->v_fim = 1;
      }
      continue;
    }
    if (!pkt) {   /* marca do seek */
      avcodec_flush_buffers(p->dec_v);
      esvazia_quadros(p);
      serie = p->serie;
      continue;
    }
    if (avcodec_send_packet(p->dec_v, pkt) >= 0) {
      while (avcodec_receive_frame(p->dec_v, fr) == 0) {
        p->n_qv++;
        guarda(p, fr, serie);
      }
    } else {
      p->n_erro_v++;
    }
    av_packet_free(&pkt);
  }
  av_frame_free(&fr);
  return NULL;
}
