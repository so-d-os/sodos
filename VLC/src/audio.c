/* audio.c - decodifica o som e entrega ao kernel; e o relogio do player.
 *
 * Todo som vira 48 kHz, estereo, 16 bits (swresample), o formato que toda
 * placa aceita, e vai para k_audio_write, que espera ter lugar na fila do
 * kernel (~200 ms). Por isso esta thread anda no ritmo da placa, e a
 * posicao do video sai daqui: o pts do fim do que foi entregue menos o que
 * ainda esta na fila (k_audio_pending).
 *
 * O volume e aplicado aqui nas amostras (nao muda o volume do sistema).
 * No seek a fila do kernel e cortada (k_audio_close(0) e abre de novo) para
 * o som velho nao tocar depois do pulo.
 *
 * Sem placa (k_audio_open falhou) o audio e descartado e o relogio passa
 * a ser o do sistema (main.c). */
#include <string.h>
#include <unistd.h>
#include <so.h>
#include <libswresample/swresample.h>
#include <libavutil/channel_layout.h>
#include "player.h"

#define TAXA 48000
#define CANAIS 2

static SwrContext* swr;
static uint8_t* sbuf;
static int sbuf_cap;

int audio_abre(player* p) {
  AVStream* st;
  const AVCodec* c;
  AVChannelLayout saida = AV_CHANNEL_LAYOUT_STEREO;
  if (p->ia < 0) return 0;
  st = p->fmt->streams[p->ia];
  c = avcodec_find_decoder(st->codecpar->codec_id);
  if (!c) {
    p->ia = -1;   /* codec de audio que nao veio no build: toca so o video */
    return 0;
  }
  p->dec_a = avcodec_alloc_context3(c);
  if (!p->dec_a || avcodec_parameters_to_context(p->dec_a, st->codecpar) < 0 ||
      avcodec_open2(p->dec_a, c, NULL) < 0) {
    p->ia = -1;
    return 0;
  }
  if (swr_alloc_set_opts2(&swr, &saida, AV_SAMPLE_FMT_S16, TAXA, &p->dec_a->ch_layout,
                          p->dec_a->sample_fmt, p->dec_a->sample_rate, 0, NULL) < 0 ||
      swr_init(swr) < 0) {
    p->ia = -1;
    return 0;
  }
  p->a_bps = TAXA * CANAIS * 2;
  p->som_ok = k_audio_open(TAXA, CANAIS, 16) == 0;
  if (p->volume <= 0) p->volume = 100;
  return 0;
}

void audio_fecha(player* p) {
  if (p->som_ok) k_audio_close(0);
  p->som_ok = 0;
  if (swr) swr_free(&swr);
  if (p->dec_a) avcodec_free_context(&p->dec_a);
  av_freep(&sbuf);
  sbuf_cap = 0;
}

void audio_volume(player* p, int v) {
  if (v < 0) v = 0;
  if (v > 150) v = 150;
  p->volume = v;
}

/* Entrega n bytes, respeitando pausa e seek. */
static void entrega(player* p, uint8_t* d, int n, int serie) {
  int16_t* s = (int16_t*)d;
  int i, v = p->volume;
  if (v != 100) {
    for (i = 0; i < n / 2; i++) {
      int x = s[i] * v / 100;
      s[i] = (int16_t)(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
    }
  }
  while (n > 0 && !p->parar && serie == p->serie) {
    int r;
    if (p->pausado) {
      usleep(20000);
      continue;
    }
    if (!p->som_ok) {   /* sem placa: anda no ritmo do relogio do sistema */
      usleep(20000);
      return;
    }
    r = k_audio_write(d, n > 16384 ? 16384 : n);
    if (r <= 0) {
      usleep(5000);
      continue;
    }
    d += r;
    n -= r;
    pthread_mutex_lock(&p->mtx);
    if (serie == p->serie) p->a_pts_fim += r / (double)p->a_bps;
    pthread_mutex_unlock(&p->mtx);
  }
}

static void converte_e_entrega(player* p, AVFrame* fr, int serie) {
  int max = swr_get_out_samples(swr, fr->nb_samples), n, bytes;
  double pts;
  AVStream* st = p->fmt->streams[p->ia];
  if (max <= 0) return;
  bytes = max * CANAIS * 2;
  if (bytes > sbuf_cap) {
    av_freep(&sbuf);
    sbuf = av_malloc(bytes);
    sbuf_cap = sbuf ? bytes : 0;
    if (!sbuf) return;
  }
  n = swr_convert(swr, &sbuf, max, (const uint8_t**)fr->extended_data, fr->nb_samples);
  if (n <= 0) return;
  pthread_mutex_lock(&p->mtx);
  if (serie == p->serie) {
    if (fr->best_effort_timestamp != AV_NOPTS_VALUE) {
      pts = fr->best_effort_timestamp * av_q2d(st->time_base) - p->inicio;
      /* o que esta na fila do swr ainda nao saiu: pts e o do comeco deste pedaco */
      if (!p->a_valido || pts > p->a_pts_fim + 0.2 || pts < p->a_pts_fim - 0.2) p->a_pts_fim = pts;
    }
    p->a_valido = 1;
  }
  pthread_mutex_unlock(&p->mtx);
  entrega(p, sbuf, n * CANAIS * 2, serie);
}

void* audio_thread(void* arg) {
  player* p = arg;
  AVFrame* fr = av_frame_alloc();
  int serie = p->serie;
  while (!p->parar && fr) {
    AVPacket* pkt = NULL;
    int r = fila_tira(&p->fa, &pkt, 50);
    if (r == 0) {
      if (p->eof && !p->a_fim) {   /* fim do arquivo: esvazia o decodificador */
        avcodec_send_packet(p->dec_a, NULL);
        while (avcodec_receive_frame(p->dec_a, fr) == 0) {
          converte_e_entrega(p, fr, serie);
          av_frame_unref(fr);
        }
        p->a_fim = 1;
      }
      continue;
    }
    if (!pkt) {   /* marca do seek */
      avcodec_flush_buffers(p->dec_a);
      swr_convert(swr, NULL, 0, NULL, 0);
      if (p->som_ok) {
        k_audio_close(0);   /* corta o som velho que estava na fila */
        p->som_ok = k_audio_open(TAXA, CANAIS, 16) == 0;
      }
      serie = p->serie;
      continue;
    }
    if (avcodec_send_packet(p->dec_a, pkt) >= 0) {
      while (avcodec_receive_frame(p->dec_a, fr) == 0) {
        p->n_qa++;
        converte_e_entrega(p, fr, serie);
        av_frame_unref(fr);
      }
    }
    av_packet_free(&pkt);
  }
  av_frame_free(&fr);
  return NULL;
}
