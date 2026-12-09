/* demux.c - abre o arquivo e separa os pacotes de audio e video.
 *
 * O libavformat descobre o formato (MP4, MKV, AVI...) e acha as trilhas. A
 * thread do leitor le pacote a pacote e poe na fila de audio ou de video;
 * quando as filas estao cheias ela espera (o arquivo nao e lido inteiro na
 * memoria). O seek tambem e feito aqui: a thread principal so pede
 * (pede_seek) e o leitor pula, esvazia as filas e manda a marca de flush
 * para os decodificadores. */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <so.h>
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

/* ---------- abrir: o arquivo e lido em pedacos ----------
 *
 * O open() do POSIX.DLL (e o fopen da libc) guardam o arquivo INTEIRO na
 * memoria: posix.c faz o->data = malloc(tamanho) e k_fload. Num AVI de
 * 200 MB isso pedia um bloco contiguo de 200 MB na arena baixa (~1,5 GB,
 * dividida com o WIN, o WINE e o Firefox e picada em blocos de 64 KB);
 * quando o maior bloco livre nao chegava, o malloc devolvia ENOMEM e o
 * player morria com "Memoria insuficiente", antes de abrir a janela.
 *
 * Aqui o FFmpeg le por um AVIOContext proprio: io_ler chama k_fread em
 * blocos de IO_BLOCO e io_seek so mexe num contador. O custo fixo e o
 * buffer do AVIO (512 KB), independente do tamanho do video. Vale para o
 * que o k_fsize (int) enxerga: ate 2 GB, e o k_fread usa offset de 32 bits
 * (o AVI 1.0 do RECVID ja para em 1,9 GB). */

#define IO_BLOCO (512 * 1024)   /* bytes por k_fread; a FAT32 le em sequencia */

static int io_ler(void* op, uint8_t* buf, int n) {
  leitor_arq* a = (leitor_arq*)op;
  int r;
  if (a->pos >= a->tam) return AVERROR_EOF;
  if ((long long)n > a->tam - a->pos) n = (int)(a->tam - a->pos);
  if (n <= 0) return AVERROR_EOF;
  r = k_fread(a->caminho, (unsigned)a->pos, (char*)buf, n);
  if (r < 0) return AVERROR(EIO);   /* -1: nao achou; -2: unidade fora */
  if (r == 0) return AVERROR_EOF;
  a->pos += r;
  return r;
}

static int64_t io_seek(void* op, int64_t off, int whence) {
  leitor_arq* a = (leitor_arq*)op;
  int64_t p;
  if (whence & AVSEEK_SIZE) return a->tam;
  whence &= ~AVSEEK_FORCE;
  if (whence == SEEK_SET) p = off;
  else if (whence == SEEK_CUR) p = a->pos + off;
  else if (whence == SEEK_END) p = a->tam + off;
  else return AVERROR(EINVAL);
  if (p < 0) return AVERROR(EINVAL);
  a->pos = p;   /* pode passar do fim: a proxima leitura devolve EOF */
  return p;
}

int formato_abre(AVFormatContext** pf, const char* caminho, leitor_arq* a) {
  AVFormatContext* f;
  AVIOContext* io;
  unsigned char* buf;
  int tam, r;

  memset(a, 0, sizeof(*a));
  snprintf(a->caminho, sizeof(a->caminho), "%s", caminho);
  tam = k_fsize(caminho);
  if (tam <= 0) {
    /* O k_fsize devolve int: no FAT um arquivo de 2 GB ou mais volta
     * negativo (ou 0, quando o tamanho de 32 bits da a volta); no EXT ele
     * satura em 0x7FFFFFFF e o arquivo entra truncado. Sondar 1 byte separa
     * "nao existe" de "existe e e grande demais" - sem isso o mplay diria
     * "Arquivo nao encontrado" de um arquivo que esta la. */
    char um;
    int e = k_fread(caminho, 0, &um, 1);
    if (e == 0) return AVERROR_INVALIDDATA;   /* arquivo vazio */
    if (e == -2) return AVERROR(EIO);         /* unidade fora (disco removido) */
    if (e < 0) return AVERROR(ENOENT);        /* nao achou */
    return AVERROR(EFBIG);                    /* passou de 2 GB */
  }
  a->tam = tam;
  buf = (unsigned char*)av_malloc(IO_BLOCO);
  if (!buf) return AVERROR(ENOMEM);
  io = avio_alloc_context(buf, IO_BLOCO, 0, a, io_ler, NULL, io_seek);
  if (!io) {
    av_free(buf);
    return AVERROR(ENOMEM);
  }
  io->seekable = AVIO_SEEKABLE_NORMAL;   /* idx1 do AVI, moov do MP4: ha seek */
  f = avformat_alloc_context();
  if (!f) {
    av_free(buf);
    avio_context_free(&io);
    return AVERROR(ENOMEM);
  }
  f->pb = io;
  f->flags |= AVFMT_FLAG_CUSTOM_IO;   /* o AVIOContext e nosso: nao fechar */
  /* O nome vai so para o s->url (log do FFmpeg): com o pb setado, o
   * avformat nao abre protocolo nenhum por ele. */
  r = avformat_open_input(&f, caminho, NULL, NULL);
  if (r < 0) {
    /* Com AVFMT_FLAG_CUSTOM_IO o FFmpeg libera o AVFormatContext mas nao
     * fecha o pb: o buffer e o AVIOContext sao nossos, entao saem aqui. */
    av_free(io->buffer);
    avio_context_free(&io);
    return r;
  }
  *pf = f;
  return 0;
}

void formato_fecha(AVFormatContext** pf) {
  AVIOContext* io;
  if (!pf || !*pf) return;
  io = (*pf)->pb;
  avformat_close_input(pf);
  if (io) {
    av_free(io->buffer);        /* o buffer do AVIO e do chamador */
    avio_context_free(&io);
  }
}

int demux_abre(player* p, const char* caminho) {
  int r;
  snprintf(p->caminho, sizeof(p->caminho), "%s", caminho);
  r = formato_abre(&p->fmt, caminho, &p->ler);
  if (r < 0) return r;
  r = avformat_find_stream_info(p->fmt, NULL);
  if (r < 0) {
    formato_fecha(&p->fmt);
    return r;
  }
  p->iv = av_find_best_stream(p->fmt, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
  p->ia = av_find_best_stream(p->fmt, AVMEDIA_TYPE_AUDIO, -1, p->iv, NULL, 0);
  if (p->iv >= 0 && (p->fmt->streams[p->iv]->disposition & AV_DISPOSITION_ATTACHED_PIC))
    p->iv = -1;   /* capa de MP3: nao e video */
  if (p->iv < 0 && p->ia < 0) {
    formato_fecha(&p->fmt);
    return AVERROR_STREAM_NOT_FOUND;
  }
  p->duracao = p->fmt->duration > 0 ? p->fmt->duration / (double)AV_TIME_BASE : 0;
  p->inicio = p->fmt->start_time != AV_NOPTS_VALUE ? p->fmt->start_time / (double)AV_TIME_BASE : 0;
  fila_init(&p->fa);
  fila_init(&p->fv);
  return 0;
}

void demux_fecha(player* p) {
  fila_limpa(&p->fa);
  fila_limpa(&p->fv);
  formato_fecha(&p->fmt);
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
