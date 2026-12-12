/* main.c - MPLAY: player de video do SODOS (estilo VLC).
 *
 *   mplay ARQUIVO        abre e toca (MP4, MKV, AVI, WebM, MOV, TS, MP3...)
 *   mplay -i ARQUIVO     so mostra o que tem no arquivo (trilhas, codecs)
 *
 * Teclas: Espaco pausa; setas esquerda/direita voltam/avancam 10 s (PgUp/
 * PgDn 60 s); cima/baixo mudam o volume; M tira o som; F amplia a janela;
 * Home volta ao comeco; Esc ou Q fecha. Clique no video pausa; clique duplo
 * amplia.
 *
 * Esta e a thread principal: abre tudo, liga as threads (demux.c,
 * audio.c, video.c) e fica no laco de mostrar quadros e tratar eventos. So
 * ela chama k_gui_*. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <so.h>
#include <libswscale/swscale.h>
#include <libavutil/imgutils.h>
#include "player.h"

/* eventos e teclas do WIN (os mesmos numeros do gui.h) */
#define EV_DOWN   1
#define EV_KEY    2
#define EV_CLOSE  3
#define EV_UP     4
#define EV_DRAG   5
#define EV_WHEEL  6
#define EV_RESIZE 9
#define K_UP    0x101
#define K_DOWN  0x102
#define K_LEFT  0x103
#define K_RIGHT 0x104
#define K_PGUP  0x105
#define K_PGDN  0x106
#define K_HOME  0x107

static player P;

/* Este EXE e de 64 bits (BUILD.SH usa x86_64-sodos-gcc64) e o carregador o
 * abre acima de 4 GB ("[mod] MPLAY.EXE acima de 4 GB" no serial). O que
 * faltava era o HEAP: sem esta marca o malloc do port tirava tudo da arena
 * baixa (~1,5 GB, dividida com o WIN, o WINE e o Firefox, ja picada em
 * blocos de 64 KB) e um arquivo de 200 MB nao cabia.
 *
 * Com o simbolo, o lib/stdlib.c manda os blocos grandes e os pedacos de
 * 64 KB para o k_hmalloc, na RAM acima de 4 GB (cota do SET HIMEM) - a mesma
 * escolha do FIREFOX.EXE. Os buffers altos vao para o kernel sem problema:
 * o k_gui_pixels, o k_audio_write e o k_fread copiam por memcpy, e memoria
 * alta esta na identidade (o WINE ja manda superficies de la). */
const unsigned long __so_malloc_high_min = 1;

/* Um programa sem TLS (sem nenhuma variavel __thread) faz o port usar as
 * threads cooperativas, e nelas um programa carregado acima de 4 GB salta
 * para o endereco cortado em 32 bits (SIGILL/SIGFPE em 02/12/26, kernel 313).
 * Com TLS o port usa k_threads, como o Firefox: threads de verdade, em
 * varias CPUs, que e o que os decodificadores querem. */
static __thread volatile int tls_marca;
static FILE* diag;   /* mplay -v: uma linha por segundo em D:\TEMP\MPLAY.LOG */

static void diag_linha(const char* ev) {
  if (!diag) return;
  fprintf(diag, "%8.2f rel=%7.2f pv=%d pa=%d qv=%d qa=%d fila=%d mostrados=%d pulados=%d errv=%d eof=%d a_ok=%d som=%d pausa=%d %s\n",
          agora_s(), relogio(&P), P.n_pv, P.n_pa, P.n_qv, P.n_qa, P.q_n, P.n_mostrados, P.n_pulados,
          P.n_erro_v, P.eof, P.a_valido, P.som_ok, P.pausado, ev ? ev : "");
  fflush(diag);
}

/* ---------- relogio ---------- */

double agora_s(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec + ts.tv_nsec / 1e9;
}

void relogio_acerta(player* p, double pos) {
  pthread_mutex_lock(&p->mtx);
  p->rel_base = pos;
  p->rel_t0 = agora_s();
  pthread_mutex_unlock(&p->mtx);
}

/* Com som, quem manda e a placa: o pts do que ja foi entregue menos o que
 * ainda esta na fila do kernel. Sem som (ou antes do primeiro audio, ou
 * depois que ele acaba), o relogio do sistema. */
double relogio(player* p) {
  double r;
  pthread_mutex_lock(&p->mtx);
  if (p->ia >= 0 && p->som_ok && p->a_valido && !p->a_fim) {
    r = p->a_pts_fim - k_audio_pending() / (double)p->a_bps;
    /* o relogio do sistema segue o do som, para a troca no fim ser lisa */
    p->rel_base = r;
    p->rel_t0 = agora_s();
  } else if (p->pausado) {
    r = p->rel_base;
  } else {
    r = p->rel_base + (agora_s() - p->rel_t0);
  }
  pthread_mutex_unlock(&p->mtx);
  return r;
}

void pede_seek(player* p, double pos) {
  pthread_mutex_lock(&p->mtx);
  p->seek_alvo = pos;
  p->seek_pedido = 1;
  p->no_fim = 0;   /* pulou: ja nao esta parado no fim */
  pthread_mutex_unlock(&p->mtx);
}

void alterna_pausa(player* p) {
  double pos;
  if (p->pausado && p->no_fim) {   /* play no fim do arquivo: recomeca do inicio */
    pede_seek(p, 0);
    p->pausado = 0;
    return;
  }
  pos = relogio(p);
  relogio_acerta(p, pos);   /* congela (ou recomeca) o relogio do sistema aqui */
  p->pausado = !p->pausado;
}

/* ---------- desenho do quadro ---------- */

static struct SwsContext* sws;
static uint8_t* rgba;
static int rgba_cap;
static int ult_x, ult_y, ult_w, ult_h;   /* onde o ultimo quadro foi posto */

static void mostra(AVFrame* fr, tela_ui* u) {
  int dw, dh, dx, dy;
  double ar = fr->width / (double)fr->height;
  AVRational sar = fr->sample_aspect_ratio;
  uint8_t* dst[4];
  int ls[4];
  if (sar.num > 0 && sar.den > 0) ar *= av_q2d(sar);
  dw = u->vw;
  dh = (int)(dw / ar);
  if (dh > u->vh) {
    dh = u->vh;
    dw = (int)(dh * ar);
  }
  dw &= ~1;
  dh &= ~1;
  if (dw < 2 || dh < 2) return;
  dx = (u->vw - dw) / 2;
  dy = (u->vh - dh) / 2;
  if (dx != ult_x || dy != ult_y || dw != ult_w || dh != ult_h) {
    k_gui_fill(0, 0, u->w, u->vh, 0x000000);   /* tarjas pretas */
    ult_x = dx;
    ult_y = dy;
    ult_w = dw;
    ult_h = dh;
  }
  if (dw * dh * 4 > rgba_cap) {
    av_freep(&rgba);
    rgba = av_malloc((size_t)dw * dh * 4);
    rgba_cap = rgba ? dw * dh * 4 : 0;
    if (!rgba) return;
  }
  sws = sws_getCachedContext(sws, fr->width, fr->height, fr->format, dw, dh, AV_PIX_FMT_RGBA,
                             SWS_BILINEAR, NULL, NULL, NULL);
  if (!sws) return;
  av_image_fill_arrays(dst, ls, rgba, AV_PIX_FMT_RGBA, dw, dh, 1);
  sws_scale(sws, (const uint8_t* const*)fr->data, fr->linesize, 0, fr->height, dst, ls);
  k_gui_pixels(dx, dy, dw, dh, rgba, dw * 4);
}

/* O rgba ainda guarda o ultimo quadro, no tamanho e no lugar em que foi
 * posto (ult_*): serve para repor o video por cima de uma mensagem que sumiu,
 * mesmo pausado. */
void redesenha_quadro(void) {
  if (rgba && ult_w > 0 && ult_h > 0 && ult_w * ult_h * 4 <= rgba_cap)
    k_gui_pixels(ult_x, ult_y, ult_w, ult_h, rgba, ult_w * 4);
}

/* Tela de quem so tem som: o nome do arquivo no meio. */
static void tela_som(tela_ui* u) {
  const char* nome = strrchr(P.caminho, '\\');
  int cw = 8, ch = 16, n;
  if (!nome) nome = strrchr(P.caminho, '/');
  nome = nome ? nome + 1 : P.caminho;
  k_gui_font(&cw, &ch);
  k_gui_fill(0, 0, u->w, u->vh, 0x000000);
  n = (int)strlen(nome);
  k_gui_text((u->w - n * cw) / 2, u->vh / 2 - ch, nome, n, 0xE8E8E8, 0x000000, 0);
  k_gui_text((u->w - 5 * cw) / 2, u->vh / 2 + 4, "(som)", 5, 0x8A8A8A, 0x000000, 0);
}

/* ---------- -i: o que tem no arquivo ---------- */

/* A mensagem de abertura, com o caso do arquivo de 2 GB ou mais explicado:
 * o k_fsize do SODOS devolve int, entao o tamanho "da a volta" e o arquivo
 * parece nao existir. */
static void erro_abrir(const char* caminho, int r) {
  char e[128];
  if (r == AVERROR(EFBIG)) {
    printf("mplay: %s: arquivo com 2 GB ou mais (o k_fsize do SODOS devolve int)\n", caminho);
    return;
  }
  av_strerror(r, e, sizeof(e));
  printf("mplay: %s: %s\n", caminho, e);
}

static int info(const char* caminho) {
  AVFormatContext* f = NULL;
  leitor_arq ler;
  unsigned i;
  int r;
  r = formato_abre(&f, caminho, &ler);
  if (r >= 0) r = avformat_find_stream_info(f, NULL);
  if (r < 0) {
    erro_abrir(caminho, r);
    formato_fecha(&f);
    return 1;
  }
  printf("%s: %s, %.1f s\n", caminho, f->iformat->long_name ? f->iformat->long_name : f->iformat->name,
         f->duration > 0 ? f->duration / (double)AV_TIME_BASE : 0.0);
  for (i = 0; i < f->nb_streams; i++) {
    AVCodecParameters* c = f->streams[i]->codecpar;
    const AVCodec* d = avcodec_find_decoder(c->codec_id);
    printf("  trilha %u: %s %s", i, av_get_media_type_string(c->codec_type), avcodec_get_name(c->codec_id));
    if (c->codec_type == AVMEDIA_TYPE_VIDEO) printf(" %dx%d", c->width, c->height);
    if (c->codec_type == AVMEDIA_TYPE_AUDIO) printf(" %d Hz %d canais", c->sample_rate, c->ch_layout.nb_channels);
    printf("%s\n", d ? "" : "  (sem decodificador neste build)");
  }
  formato_fecha(&f);
  return 0;
}

/* ---------- o laco ---------- */

static void tecla(int k, tela_ui* u) {
  char m[48];
  double pos = relogio(&P);
  switch (k) {
    case ' ': alterna_pausa(&P); ui_msg(u, P.pausado ? "Pausado" : "Tocando"); break;
    case K_LEFT: pede_seek(&P, pos - 10); ui_msg(u, "-10 s"); break;
    case K_RIGHT: pede_seek(&P, pos + 10); ui_msg(u, "+10 s"); break;
    case K_PGUP: pede_seek(&P, pos - 60); ui_msg(u, "-60 s"); break;
    case K_PGDN: pede_seek(&P, pos + 60); ui_msg(u, "+60 s"); break;
    case K_HOME:
      pede_seek(&P, 0);
      if (P.pausado) alterna_pausa(&P);
      break;
    case K_UP:
    case K_DOWN:
      audio_volume(&P, P.volume + (k == K_UP ? 10 : -10));
      snprintf(m, sizeof(m), "Volume %d%%", P.volume);
      ui_msg(u, m);
      break;
    case 'm': case 'M': {
      static int antes = 100;
      if (P.volume) { antes = P.volume; audio_volume(&P, 0); ui_msg(u, "Sem som"); }
      else { audio_volume(&P, antes); ui_msg(u, "Com som"); }
      break;
    }
    case 'f': case 'F': k_gui_max(2); break;
    default: break;
  }
}

int main(int argc, char** argv) {
  tela_ui u;
  char titulo[160];
  const char* nome;
  int ev[4], r, i, sair = 0, ult_clique = 0, tem_audio = 0, tem_video = 0;
  unsigned ult_ui = 0, ult_diag = 0;

  tls_marca = 1;   /* usa a variavel: o --gc-sections nao tira o TLS */
  av_log_set_level(AV_LOG_ERROR);
  if (argc >= 3 && !strcmp(argv[1], "-i")) return info(argv[2]);
  if (argc >= 3 && !strcmp(argv[1], "-v")) {   /* diagnostico */
    diag = fopen("D:\\TEMP\\MPLAY.LOG", "w");
    argv++;
    argc--;
  }
  if (argc < 2) {
    printf("MPLAY - player de video do SODOS\n\n");
    printf("  mplay ARQUIVO      toca (MP4, MKV, AVI, WebM, MOV, TS, FLV, MP3, FLAC...)\n");
    printf("  mplay -i ARQUIVO   mostra as trilhas e os codecs\n\n");
    printf("  Espaco pausa, setas pulam 10 s e mudam o volume, F amplia, Esc fecha.\n");
    return 0;
  }

  memset(&P, 0, sizeof(P));
  P.iv = P.ia = -1;
  P.volume = 100;
  pthread_mutex_init(&P.mtx, NULL);
  pthread_cond_init(&P.cond, NULL);

  r = demux_abre(&P, argv[1]);
  if (r < 0) {
    erro_abrir(argv[1], r);
    return 1;
  }
  r = video_abre(&P);
  if (r < 0) {
    printf("mplay: o video deste arquivo (%s) nao tem decodificador neste build\n",
           avcodec_get_name(P.fmt->streams[P.iv]->codecpar->codec_id));
    if (P.ia < 0) return 1;
    P.iv = -1;
  }
  audio_abre(&P);

  nome = strrchr(argv[1], '\\');
  if (!nome) nome = strrchr(argv[1], '/');
  nome = nome ? nome + 1 : argv[1];
  snprintf(titulo, sizeof(titulo), "%s - MPLAY", nome);
  if (k_gui_open(titulo) != 0) {
    printf("mplay: abra pelo WIN (Explorer ou Command)\n");
    return 1;
  }
  memset(&u, 0, sizeof(u));
  k_gui_size(&u.w, &u.h);
  u.vw = u.w;
  u.vh = u.h - BARRA_H;
  k_gui_fill(0, 0, u.w, u.h, 0x000000);
  if (P.iv < 0) tela_som(&u);
  relogio_acerta(&P, 0);

  diag_linha("abriu");
  pthread_create(&P.t_leitor, NULL, demux_thread, &P);
  if (P.ia >= 0) tem_audio = pthread_create(&P.t_audio, NULL, audio_thread, &P) == 0;
  else P.a_fim = 1;
  if (P.iv >= 0) tem_video = pthread_create(&P.t_video, NULL, video_thread, &P) == 0;
  else P.v_fim = 1;
  if (!P.som_ok && P.ia >= 0) ui_msg(&u, "Sem placa de som (SET AUDIO): so o video");

  while (!sair) {
    int t, desenhou = 0;
    quadro* q;

    /* eventos (espera pouco: o laco tambem marca o ritmo dos quadros) */
    t = k_gui_event(ev, 4);
    if (t == EV_CLOSE || t < 0) break;
    if (t == EV_KEY) {
      if (ev[3] == 27 || ev[3] == 'q' || ev[3] == 'Q') break;
      tecla(ev[3], &u);
    } else if (t == EV_DOWN) {
      if (!ui_clique(&P, &u, ev[1], ev[2])) {
        unsigned agora = k_ms();
        if (agora - (unsigned)ult_clique < 400) {   /* clique duplo: amplia */
          alterna_pausa(&P);   /* desfaz a pausa do 1o clique */
          k_gui_max(2);
        } else {
          alterna_pausa(&P);
        }
        ult_clique = (int)agora;
      }
    } else if (t == EV_DRAG) {
      ui_arrasta(&P, &u, ev[1], ev[2]);
    } else if (t == EV_UP) {
      u.arrastando = 0;
    } else if (t == EV_WHEEL) {
      tecla(ev[3] > 0 ? K_DOWN : K_UP, &u);
    } else if (t == EV_RESIZE) {
      k_gui_size(&u.w, &u.h);
      u.vw = u.w;
      u.vh = u.h - BARRA_H;
      ult_w = 0;   /* redesenha as tarjas */
      k_gui_fill(0, 0, u.w, u.h, 0x000000);
      if (P.iv < 0) tela_som(&u);
      desenhou = 1;
    }

    /* video: mostra o quadro quando o relogio chega nele */
    for (i = 0; i < QUADROS && (q = video_espia(&P)); i++) {
      double atraso;
      if (q->serie != P.serie) {   /* de antes de um seek */
        video_solta(&P);
        continue;
      }
      atraso = relogio(&P) - q->pts;
      if (q->pts >= 0 && atraso < -0.005) {   /* ainda nao e hora */
        if (atraso < -2.0 && P.ia < 0) relogio_acerta(&P, q->pts);   /* buraco no video */
        break;
      }
      if (atraso > 0.15 && P.q_n > 1 && !P.pausado) {   /* atrasado: pula */
        P.n_pulados++;
        video_solta(&P);
        continue;
      }
      mostra(q->fr, &u);
      P.n_mostrados++;
      video_solta(&P);
      desenhou = 1;
      break;
    }

    /* fim: para no ultimo quadro */
    if (P.eof && P.a_fim && P.v_fim && !video_espia(&P) && !P.pausado && !P.seek_pedido) {
      if (P.duracao <= 0 || relogio(&P) >= P.duracao - 0.5 || P.iv < 0 || P.ia < 0) {
        alterna_pausa(&P);
        P.no_fim = 1;   /* o proximo play recomeca do inicio */
        ui_msg(&u, "Fim (play recomeca)");
      }
    }

    /* controles: 5 vezes por segundo, ou junto com um quadro */
    if (desenhou || k_ms() - ult_ui >= 200) {
      ui_desenha(&P, &u);
      ult_ui = k_ms();
      desenhou = 1;
    }
    if (desenhou) k_gui_present();
    if (diag && k_ms() - ult_diag >= 1000) {
      ult_diag = k_ms();
      diag_linha(NULL);
    }
  }
  diag_linha("fim");
  if (diag) fclose(diag);

  P.parar = 1;
  pthread_join(P.t_leitor, NULL);
  if (tem_audio) pthread_join(P.t_audio, NULL);
  if (tem_video) pthread_join(P.t_video, NULL);
  audio_fecha(&P);
  video_fecha(&P);
  demux_fecha(&P);
  if (sws) sws_freeContext(sws);
  av_freep(&rgba);
  k_gui_close();
  return 0;
}
