/* player.h - o que as partes do MPLAY dividem.
 *
 * MPLAY: player de video do SODOS no estilo do VLC. Abre os formatos comuns
 * (MP4, MKV, AVI, WebM, TS, MOV, FLV, OGG, MP3, FLAC, WAV...) pelo FFmpeg
 * compilado para o SODOS 64 bits (develop/FFMPEG/SODOS64) e mostra numa
 * janela do WIN, com som.
 *
 * Threads (pthreads do port, que viram k_threads em outras CPUs):
 *   leitor  (demux.c)  le o arquivo e separa os pacotes de audio e video
 *   audio   (audio.c)  decodifica, converte para 48 kHz estereo 16 bits e
 *                      entrega ao som do kernel (k_audio_write); e o relogio
 *   video   (video.c)  decodifica e deixa os quadros numa fila curta
 *   principal (main.c) mostra cada quadro na hora certa (escala com o
 *                      swscale), desenha os controles (ui.c) e trata
 *                      teclado e rato. So ela chama k_gui_*.
 */
#ifndef PLAYER_H
#define PLAYER_H

#include <pthread.h>
#include <stdint.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>

/* ---------- fila de pacotes (demux.c) ---------- */
typedef struct pkt_no {
  AVPacket* pkt;          /* NULL = marca de "esvazie o decodificador" (seek) */
  struct pkt_no* prox;
} pkt_no;

typedef struct {
  pkt_no *ini, *fim;
  int n;
  int64_t bytes;
  int serie;              /* sobe a cada seek: pacotes velhos sao jogados fora */
  pthread_mutex_t mtx;
  pthread_cond_t cond;
} fila_pkt;

void fila_init(fila_pkt* f);
void fila_poe(fila_pkt* f, AVPacket* p);         /* p NULL = marca de flush */
/* Tira um pacote, esperando ate ms (-1 = sem limite). 1 ok (*p NULL = flush),
 * 0 = nada no tempo, -1 = parando. */
int fila_tira(fila_pkt* f, AVPacket** p, int ms);
void fila_limpa(fila_pkt* f);

/* ---------- quadro decodificado (video.c) ---------- */
#define QUADROS 4
typedef struct {
  AVFrame* fr;
  double pts;             /* segundos */
  int serie;
} quadro;

/* ---------- o player ---------- */
typedef struct {
  /* arquivo */
  char caminho[512];
  AVFormatContext* fmt;
  int iv, ia;                   /* indices das trilhas (-1 = nao tem) */
  double duracao;               /* segundos (0 = desconhecida) */

  /* estado comum */
  volatile int parar;           /* fecha tudo */
  volatile int pausado;
  volatile int eof;             /* o leitor chegou ao fim */
  volatile int no_fim;          /* parou porque o arquivo acabou: o play recomeca */
  volatile int serie;           /* sobe a cada seek */
  volatile int seek_pedido;
  double seek_alvo;             /* segundos */
  pthread_mutex_t mtx;          /* relogio, seek e fila de quadros */
  pthread_cond_t cond;

  fila_pkt fa, fv;              /* pacotes de audio e de video */

  /* audio */
  AVCodecContext* dec_a;
  int som_ok;                   /* o kernel abriu a placa */
  int volume;                   /* 0..100 */
  double a_pts_fim;             /* pts do fim do que ja foi entregue */
  volatile int a_valido;        /* a_pts_fim vale (some no seek ate o 1o audio) */
  double inicio;                /* start_time do arquivo, segundos */
  int a_bps;                    /* bytes por segundo na placa */
  volatile int a_fim;           /* o audio acabou */

  /* video */
  AVCodecContext* dec_v;
  quadro q[QUADROS];
  int q_le, q_esc, q_n;
  volatile int v_fim;

  /* relogio sem audio (ou depois que o audio acaba) */
  double rel_base;              /* posicao em segundos */
  double rel_t0;                /* tempo do sistema nesse ponto */

  pthread_t t_leitor, t_audio, t_video;

  /* contadores para o diagnostico (mplay -v) */
  volatile int n_pv, n_pa;      /* pacotes lidos de video e de audio */
  volatile int n_qv, n_qa;      /* quadros de video e de audio decodificados */
  volatile int n_mostrados, n_pulados, n_erro_v;
} player;

/* demux.c */
int demux_abre(player* p, const char* caminho);
void url_do_caminho(char* out, int max, const char* caminho);
void* demux_thread(void* arg);
void demux_fecha(player* p);

/* audio.c */
int audio_abre(player* p);
void* audio_thread(void* arg);
void audio_fecha(player* p);
void audio_volume(player* p, int v);

/* video.c */
int video_abre(player* p);
void* video_thread(void* arg);
void video_fecha(player* p);
/* Quadro mais antigo da fila (NULL se vazia) e o descarte dele. */
quadro* video_espia(player* p);
void video_solta(player* p);

/* relogio (main.c): posicao atual em segundos */
double relogio(player* p);
double agora_s(void);           /* tempo do sistema, segundos */
void relogio_acerta(player* p, double pos);

/* ui.c */
#define BARRA_H 44
typedef struct {
  int w, h;                     /* janela */
  int vw, vh;                   /* area do video (h - BARRA_H) */
  int arrastando;               /* arrastando a barra de progresso */
  unsigned msg_ate;             /* mostra msg ate este k_ms */
  char msg[96];
} tela_ui;

void ui_desenha(player* p, tela_ui* u);
/* Clique em (x, y): 1 = tratado. */
int ui_clique(player* p, tela_ui* u, int x, int y);
int ui_arrasta(player* p, tela_ui* u, int x, int y);
void ui_msg(tela_ui* u, const char* s);
void ui_tempo(char* out, double s);

/* main.c: pede um seek para pos (segundos); pausa ou continua */
void pede_seek(player* p, double pos);
void alterna_pausa(player* p);
void redesenha_quadro(void);    /* poe de novo na tela o ultimo quadro mostrado */

#endif
