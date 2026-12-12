/* RECVP9.C - a compressao do MKV: video VP9 (libvpx), som Opus (libopus) e o
 * MJPEG da webcam descomprimido (FFmpeg) antes de virar VP9.
 *
 * So entra no RECVID.EXE de 64 bits (BUILD64.SH, -DRECVID_MKV). As tres
 * bibliotecas estao em develop\FFMPEG\SODOS64\OUT.
 *
 * O VP9 guarda so o que mudou de um quadro para o outro (o MJPEG guarda a
 * tela inteira todas as vezes), no modo "tela" (VP9E_CONTENT_SCREEN), bom para
 * texto e janelas. A qualidade e fixa: o /C:n do RECVID vira o quantizador. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <so.h>
#include <vpx/vpx_encoder.h>
#include <vpx/vp8cx.h>
#include <opus/opus.h>
#include <libavcodec/avcodec.h>
#include "RECVID.H"

static char erro[128];
const char* cod_erro(void) { return erro; }

/* ---------- video ---------- */

static vpx_codec_ctx_t vpx;
static vpx_image_t img;
static int vpx_ligado;

int cod_video_abre(int w, int h, int qualidade) {
  vpx_codec_enc_cfg_t c;
  int cpus = k_cpu_count(), q = 8 + (100 - qualidade) * 52 / 100;   /* 75 -> 21 */
  if (vpx_codec_enc_config_default(vpx_codec_vp9_cx(), &c, 0)) {
    strcpy(erro, "o libvpx recusou a configuracao");
    return -1;
  }
  c.g_w = (unsigned)w;
  c.g_h = (unsigned)h;
  c.g_timebase.num = 1;
  c.g_timebase.den = 1000;              /* ms */
  c.g_threads = cpus > 5 ? 4 : cpus > 2 ? 2 : 1;   /* o WIN precisa das outras */
  c.g_lag_in_frames = 0;
  c.g_error_resilient = 0;
  c.rc_end_usage = VPX_Q;
  c.rc_target_bitrate = 8000;
  c.rc_min_quantizer = (unsigned)(q > 8 ? q - 8 : 0);
  c.rc_max_quantizer = (unsigned)(q + 4 > 63 ? 63 : q + 4);
  c.rc_dropframe_thresh = 0;
  c.kf_mode = VPX_KF_AUTO;
  c.kf_min_dist = 0;
  c.kf_max_dist = 9999;                 /* quem pede quadro-chave e o GRAVA.C */
  if (vpx_codec_enc_init(&vpx, vpx_codec_vp9_cx(), &c, 0)) {
    sprintf(erro, "VP9: %.90s", vpx_codec_error(&vpx));
    return -1;
  }
  vpx_ligado = 1;
  vpx_codec_control(&vpx, VP8E_SET_CPUUSED, 8);
  vpx_codec_control(&vpx, VP8E_SET_CQ_LEVEL, (unsigned)q);
  vpx_codec_control(&vpx, VP9E_SET_ROW_MT, 1u);
  vpx_codec_control(&vpx, VP9E_SET_TILE_COLUMNS, 2);
  vpx_codec_control(&vpx, VP9E_SET_AQ_MODE, 0u);
  vpx_codec_control(&vpx, VP9E_SET_TUNE_CONTENT, VP9E_CONTENT_SCREEN);
  vpx_codec_control(&vpx, VP9E_SET_COLOR_SPACE, VPX_CS_BT_601);
  vpx_codec_control(&vpx, VP9E_SET_COLOR_RANGE, VPX_CR_STUDIO_RANGE);
  return 0;
}

/* O YCbCr do RECVID usa 0-255 (o do JPEG); o dos videos, 16-235. */
void cod_faixa_video(quadro_t* q) {
  static unsigned char ly[256], lc[256];
  int i, n = q->w * q->h;
  if (!ly[0])
    for (i = 0; i < 256; i++) {
      ly[i] = (unsigned char)(16 + (i * 219 + 127) / 255);
      lc[i] = (unsigned char)(16 + (i * 224 + 127) / 255);
    }
  for (i = 0; i < n; i++) q->y[i] = ly[q->y[i]];
  n /= 4;
  for (i = 0; i < n; i++) q->cb[i] = lc[q->cb[i]];
  for (i = 0; i < n; i++) q->cr[i] = lc[q->cr[i]];
}

/* Comprime o quadro. *p e *n: os bytes (valem ate a proxima chamada; *n = 0:
 * nada saiu). ms sempre crescente. *chave entra como pedido. */
int cod_video(const quadro_t* q, unsigned ms, int* chave, const unsigned char** p, int* n) {
  vpx_codec_iter_t it = NULL;
  const vpx_codec_cx_pkt_t* k;
  *n = 0;
  vpx_img_wrap(&img, VPX_IMG_FMT_I420, (unsigned)q->w, (unsigned)q->h, 1, q->y);
  img.planes[VPX_PLANE_Y] = q->y;
  img.planes[VPX_PLANE_U] = q->cb;
  img.planes[VPX_PLANE_V] = q->cr;
  img.stride[VPX_PLANE_Y] = q->w;
  img.stride[VPX_PLANE_U] = img.stride[VPX_PLANE_V] = q->w / 2;
  img.cs = VPX_CS_BT_601;
  img.range = VPX_CR_STUDIO_RANGE;
  if (vpx_codec_encode(&vpx, &img, (vpx_codec_pts_t)ms, 100, *chave ? VPX_EFLAG_FORCE_KF : 0, VPX_DL_REALTIME)) {
    sprintf(erro, "VP9: %.90s", vpx_codec_error(&vpx));
    return -1;
  }
  while ((k = vpx_codec_get_cx_data(&vpx, &it)) != NULL) {
    if (k->kind != VPX_CODEC_CX_FRAME_PKT) continue;
    *p = (const unsigned char*)k->data.frame.buf;
    *n = (int)k->data.frame.sz;
    *chave = (k->data.frame.flags & VPX_FRAME_IS_KEY) != 0;
  }
  return 0;
}

/* ---------- som ---------- */

static OpusEncoder* opus;

int cod_som_taxa(int hz) { return hz == 8000 || hz == 12000 || hz == 16000 || hz == 24000 || hz == 48000; }

/* cab: o OpusHead do MKV (19 bytes). *preskip em amostras de 48 kHz. */
int cod_som_abre(int hz, int canais, unsigned char* cab, int* preskip) {
  int e = 0;
  opus_int32 atraso = 0;
  opus = opus_encoder_create(hz, canais, OPUS_APPLICATION_AUDIO, &e);
  if (!opus || e != OPUS_OK) {
    opus = NULL;
    strcpy(erro, "o Opus nao abriu");
    return -1;
  }
  opus_encoder_ctl(opus, OPUS_SET_BITRATE(canais == 2 ? 112000 : 64000));
  opus_encoder_ctl(opus, OPUS_SET_COMPLEXITY(5));
  opus_encoder_ctl(opus, OPUS_GET_LOOKAHEAD(&atraso));
  *preskip = (int)atraso * (48000 / hz);
  memset(cab, 0, 19);
  memcpy(cab, "OpusHead", 8);
  cab[8] = 1;
  cab[9] = (unsigned char)canais;
  cab[10] = (unsigned char)*preskip;
  cab[11] = (unsigned char)(*preskip >> 8);
  cab[12] = (unsigned char)hz;
  cab[13] = (unsigned char)(hz >> 8);
  cab[14] = (unsigned char)(hz >> 16);
  return 0;
}

/* 20 ms de PCM 16 bits. Bytes escritos, ou -1. */
int cod_som(const unsigned char* pcm, int amostras, unsigned char* out, int max) {
  int n = opus_encode(opus, (const opus_int16*)pcm, amostras, out, max);
  if (n < 0) strcpy(erro, "o Opus falhou");
  return n;
}

/* ---------- webcam MJPEG ---------- */

/* Direto, e com a lista de codecs do FFmpeg vazia: com a de verdade o .EXE
 * traria todos os decodificadores (uns 6 MB). */
const AVCodec* av_codec_iterate(void** p) { return (void)p, NULL; }
const AVCodec* avcodec_find_decoder(enum AVCodecID id) { return (void)id, NULL; }
const AVCodec* avcodec_find_encoder(enum AVCodecID id) { return (void)id, NULL; }

extern const char ff_mjpeg_decoder[];
#define MJPEG_DEC ((const AVCodec*)(const void*)ff_mjpeg_decoder)
static AVCodecContext* jc;
static AVPacket* jp;
static AVFrame* jf;

int cod_jpeg(const unsigned char* d, int n, quadro_t* q) {
  int x, y, sub;
  if (!jc) {
    av_log_set_level(AV_LOG_QUIET);
    jc = avcodec_alloc_context3(MJPEG_DEC);
    jp = av_packet_alloc();
    jf = av_frame_alloc();
    if (!jc || !jp || !jf || avcodec_open2(jc, MJPEG_DEC, NULL) < 0) return -1;
  }
  if (av_new_packet(jp, n) < 0) return -1;
  memcpy(jp->data, d, (size_t)n);
  x = avcodec_send_packet(jc, jp);
  av_packet_unref(jp);
  if (x < 0 || avcodec_receive_frame(jc, jf) < 0) return -1;
  if (jf->format == AV_PIX_FMT_YUVJ420P || jf->format == AV_PIX_FMT_YUV420P) sub = 1;
  else if (jf->format == AV_PIX_FMT_YUVJ422P || jf->format == AV_PIX_FMT_YUV422P) sub = 2;
  else sub = 0;
  if (!sub || jf->width < q->w || jf->height < q->h) {
    av_frame_unref(jf);
    return -1;
  }
  for (y = 0; y < q->h; y++)
    memcpy(q->y + (size_t)y * q->w, jf->data[0] + y * jf->linesize[0], (size_t)q->w);
  for (y = 0; y < q->h / 2; y++) {
    const unsigned char* u = jf->data[1] + y * sub * jf->linesize[1];
    const unsigned char* v = jf->data[2] + y * sub * jf->linesize[2];
    const unsigned char* u1 = u + (sub - 1) * jf->linesize[1];   /* 4:2:2: media de duas linhas */
    const unsigned char* v1 = v + (sub - 1) * jf->linesize[2];
    unsigned char* cb = q->cb + (size_t)y * (q->w / 2);
    unsigned char* cr = q->cr + (size_t)y * (q->w / 2);
    for (x = 0; x < q->w / 2; x++) {
      cb[x] = (unsigned char)((u[x] + u1[x] + 1) >> 1);
      cr[x] = (unsigned char)((v[x] + v1[x] + 1) >> 1);
    }
  }
  av_frame_unref(jf);
  return 0;
}

void cod_fecha(void) {
  if (vpx_ligado) vpx_codec_destroy(&vpx);
  vpx_ligado = 0;
  if (opus) opus_encoder_destroy(opus);
  opus = NULL;
  avcodec_free_context(&jc);
  av_packet_free(&jp);
  av_frame_free(&jf);
}
