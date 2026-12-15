/* RECVID.H - o que as partes do RECVID dividem entre si.
 *
 * O RECVID grava a tela, uma janela ou a webcam, com o som do microfone,
 * do PC (o que a placa esta tocando) ou dos dois. Dois formatos de arquivo:
 *   MKV (o padrao): video VP9 + som Opus. Leve e sem limite de tamanho; so no
 *       RECVID.EXE de 64 bits (BUILD64.SH, que define RECVID_MKV).
 *   AVI: video MJPEG + som PCM de 16 bits. Grande, ate 1,9 GB; e o que sai
 *       do cc do SODOS (BUILD.BAT), e o /AVI do outro.
 *
 * Cada fonte cuida de uma coisa:
 *   MAIN.C      linha de comando (sem argumentos abre a janela de controle)
 *   CONTROLE.C  janela de controle: o que gravar e o botao REC
 *   GRAVA.C     o motor: liga origem, som e arquivo e grava passo a passo
 *   RECTELA.C   captura de uma tela, de um retangulo, de uma janela ou de
 *               uma tela de texto Ctrl+F1..F6 (pelo REC.DLL)
 *   RECWEBCM.C  captura da webcam USB (MJPEG direto ou YUY2 convertido)
 *   RECAUDIO.C  captura do som: microfone (k_mic_*) ou o som do PC
 *               (k_audio_capture_*, o loopback do kernel)
 *   RECVIDEO.C  o arquivo AVI: cabecalho, quadros, som e indice
 *   RECMKV.C    o arquivo MKV (so RECVID_MKV)
 *   RECVP9.C    a compressao do MKV: VP9, Opus e o MJPEG da webcam
 *   JPEG.C      codificador JPEG (o que vira cada quadro da tela no AVI)
 *   RELOGIO.C   relogio em ms pelo TSC, calibrado pelo CMOS
 *
 * Todas as funcoes do kernel que nao existem em todas as versoes sao
 * procuradas com k_dl_sym. Os ponteiros PRECISAM ter nome comecando com k_:
 * o cc do SODOS so passa argumentos em registradores (a convencao do kernel)
 * em chamadas a nomes k_*. */
#ifndef RECVID_H
#define RECVID_H

typedef unsigned long long u64;

/* ---------- quadro de video (JPEG.C) ----------
 * Planos Y (w x h) e Cb, Cr (w/2 x h/2): YCbCr 4:2:0, o formato do JPEG.
 * w e h sempre pares. */
typedef struct {
  int w, h;
  unsigned char* y;
  unsigned char* cb;
  unsigned char* cr;
} quadro_t;

int quadro_aloca(quadro_t* q, int w, int h);
void quadro_libera(quadro_t* q);

/* Codifica o quadro em JPEG baseline (qualidade 1..100). Devolve os bytes
 * escritos em out, ou -1 se nao coube em max. */
int jpeg_codifica(const quadro_t* q, int qualidade, unsigned char* out, int max);

/* O mesmo em pedacos, para codificar em faixas (FAIXAS.C): cabecalho (com
 * DRI = dri MCUs entre reinicios; 0 = sem), e os dados das linhas de MCU
 * [my0, my1), que podem rodar em varias threads. */
int jpeg_cabecalho(const quadro_t* q, int qualidade, int dri, unsigned char* out, int max);
int jpeg_faixa(const quadro_t* q, int my0, int my1, unsigned char* out, int max);
int jpeg_mcu_linhas(const quadro_t* q);
int jpeg_mcu_colunas(const quadro_t* q);

/* ---------- varias CPUs (FAIXAS.C) ---------- */
/* Threads para quadros w x h (n = 0: uma por CPU, ate 8). Devolve quantas;
 * 0 = tudo na thread principal. */
int faixas_inicia(int w, int h, int n);
void faixas_fecha(void);
int faixas_threads(void);
/* prep(q, y0, y1) converte as linhas [y0, y1) do quadro (0 = ja esta pronto). */
int faixas_codifica(quadro_t* q, int qualidade, void (*prep)(quadro_t*, int, int), unsigned char* out,
                    int max);

/* Segmento DHT com as tabelas de Huffman padrao (anexo K do JPEG), para o
 * MJPEG das webcams que vem sem ele. Devolve os bytes (420; out >= 432). */
int jpeg_dht_padrao(unsigned char* out);

/* 1 se o JPEG ja tem DHT antes do SOS. */
int jpeg_tem_dht(const unsigned char* p, int n);

/* ---------- tela (RECTELA.C) ---------- */
/* Prepara a captura. janela != NULL: a janela cujo titulo contem esse texto
 * (com w > 0, a mais perto de x, y; segue a janela se ela mudar de lugar).
 * Senao o retangulo x, y, w, h (w = 0: a tela principal). escala_pct 10..100 reduz o quadro.
 * *ow, *oh: tamanho do video. 0 ok, -1 erro (tela_erro). */
int tela_abre(const char* janela, int x, int y, int w, int h, int escala_pct, int* ow, int* oh);
/* Tela de texto vt (1..6 = Ctrl+F1..F6), 640x400, pelo REC.DLL (rec_k). */
int tela_abre_texto(int vt, int escala_pct, int* ow, int* oh);
/* Tira a tela agora e converte para o quadro. 0 ok, -1 erro. */
int tela_captura(quadro_t* q);
/* O mesmo em duas partes: tela_tira (thread principal: k_win_shot ou REC.DLL)
 * e tela_converte (linhas [y0, y1) do quadro; pode rodar em varias threads). */
int tela_tira(void);
void tela_converte(quadro_t* q, int y0, int y1);
void tela_fecha(void);
/* 1 = desenha a seta do mouse em cada quadro (o k_win_shot nao a traz); depois
 * do tela_abre. -1 = o kernel nao tem o k_win_seta (antes do build 500). */
int tela_seta(int on);
void tela_lista(void);          /* janelas abertas, para /J */
typedef struct {
  char titulo[64];
  int x, y, w, h;
} tela_janela_t;
/* Janelas abertas agora (comando JANELAS). Devolve quantas. */
int tela_janelas(tela_janela_t* out, int max);
const char* tela_erro(void);

/* ---------- webcam (RECWEBCM.C) ---------- */
/* Liga a webcam no tamanho w x h (0 = o melhor ate 1280x720), preferindo
 * MJPEG (o quadro vai direto para o AVI, sem recodificar). */
int cam_abre(int w, int h, int* ow, int* oh);
/* Quadro mais novo: 1 = JPEG pronto em jpg (*n bytes); 2 = quadro YUY2
 * convertido em q (codificar); 0 = nada novo; -1 = a webcam caiu. */
int cam_captura(quadro_t* q, unsigned char* jpg, int max, int* n);
void cam_fecha(void);
void cam_lista(void);           /* modos da webcam */
const char* cam_erro(void);

/* ---------- som (RECAUDIO.C) ---------- */
/* Liga o microfone (mic), o som do PC (pc: o loopback, o que a placa esta
 * tocando) ou os dois, somados na mesma trilha. rate e canais entram como
 * pedido e saem com o que vem mesmo (com o som do PC, sempre 48000 Hz
 * estereo); o AVI usa esses valores. 0 = ao menos uma ligou; a que falhou
 * fica no audio_erro ("" = nenhuma). */
int audio_abre(int* rate, int* canais, int mic, int pc);
/* O que ja foi captado, sem esperar (ate max bytes). <0 = a fonte parou. */
int audio_le(unsigned char* buf, int max);
/* Bytes perdidos desde a ultima chamada (o anel de 8 s encheu): silencio. */
int audio_perdidos(void);
void audio_fecha(void);
void audio_lista(void);         /* microfones e o escolhido (SET MIC) */
/* Microfones de MIC /L: nomes[i] e o numero i + 1. *sel = o do SET MIC
 * (0 = desligado). Devolve quantos (0 = nenhum ou kernel sem microfone). */
#define MIC_MAX 8
int audio_microfones(char nomes[][48], int max, int* sel);
/* SET MIC=n antes de abrir (so se mudou). 0 ok. */
int audio_usa(int n);
const char* audio_erro(void);

/* ---------- arquivo AVI (RECVIDEO.C) ---------- */
/* Cria o arquivo. rate = 0: sem som. 0 ok, -1 erro (avi_erro). */
int avi_abre(const char* path, int w, int h, int qps, int rate, int canais);
int avi_quadro(const unsigned char* jpg, int n);   /* um quadro novo */
int avi_repete(void);                              /* repete o ultimo quadro */
int avi_som(const unsigned char* pcm, int n);      /* PCM 16 bits */
int avi_fecha(void);                               /* indice e cabecalho final */
unsigned avi_bytes(void);                          /* tamanho ate agora */
const char* avi_erro(void);

/* ---------- arquivo MKV (RECMKV.C, RECVP9.C; so com RECVID_MKV) ---------- */
/* rate = 0: sem som. opus: o OpusHead (nopus bytes). 0 ok, -1 erro (mkv_erro). */
int mkv_abre(const char* path, int w, int h, int rate, int canais, const unsigned char* opus, int nopus,
             int preskip);
/* Um pedaco comprimido: trilha 1 = video, 2 = som; ms desde o comeco do arquivo. */
int mkv_bloco(int trilha, unsigned ms, int chave, const unsigned char* d, int n);
int mkv_fecha(unsigned dur_ms);
unsigned mkv_bytes(void);
const char* mkv_erro(void);

int cod_video_abre(int w, int h, int qualidade);
void cod_faixa_video(quadro_t* q);                 /* 0-255 -> 16-235 */
int cod_video(const quadro_t* q, unsigned ms, int* chave, const unsigned char** p, int* n);
int cod_som_taxa(int hz);                          /* 1 = o Opus aceita essa taxa */
int cod_som_abre(int hz, int canais, unsigned char* cab, int* preskip);
int cod_som(const unsigned char* pcm, int amostras, unsigned char* out, int max);
int cod_jpeg(const unsigned char* d, int n, quadro_t* q);   /* JPEG -> quadro */
void cod_fecha(void);
const char* cod_erro(void);

/* ---------- o motor (GRAVA.C) ---------- */
#define ORIGEM_TELA   0   /* retangulo x, y, w, h (uma tela ou o ambiente inteiro) */
#define ORIGEM_JANELA 1   /* janela pelo titulo */
#define ORIGEM_TEXTO  2   /* tela de texto vt = 1..6 */
#define ORIGEM_WEBCAM 3

typedef struct {
  int origem;
  int x, y, w, h;          /* ORIGEM_TELA */
  char janela[64];         /* ORIGEM_JANELA */
  int vt;                  /* ORIGEM_TEXTO */
  int cam_w, cam_h;        /* ORIGEM_WEBCAM (0 = automatico) */
  int escala;              /* 10..100; 0 = 50 acima de 1280 px, senao 100 */
  int qps, qualidade, segundos;
  int hz, canais;
  int som_mic;             /* 1 = grava o microfone */
  int som_pc;              /* 1 = grava o som do PC (loopback); com som_mic, os dois */
  int mic;                 /* 1..n: o microfone n de MIC /L (vira SET MIC); 0 = o do SET MIC */
  int avi;                 /* 1 = AVI em vez de MKV (um nome .AVI tambem vale) */
  int seta;                /* 1 = grava a seta do mouse (tela e janela) */
  char arquivo[128];       /* "" = D:\TEMP\RChhmmss.MKV (ou .AVI) */
  /* preenchidos por grava_inicia */
  int vw, vh;              /* tamanho do video */
  char aviso[192];         /* "sem som: ..." */
} grava_cfg;

int grava_inicia(const grava_cfg* c);   /* 0 ok, -1 erro (grava_erro) */
int grava_passo(void);                  /* 0 segue, 1 chegou ao /S, -1 erro */
int grava_para(void);                   /* fecha o arquivo; 0 ok */
int grava_ativa(void);
const grava_cfg* grava_atual(void);     /* a configuracao em uso (arquivo, aviso...) */
unsigned grava_ms(void);
unsigned grava_quadros(void);
unsigned grava_repetidos(void);         /* AVI: quadros repetidos; MKV: pulados */
unsigned grava_kb(void);                /* o que ja foi gravado, em KB */
int grava_tem_mkv(void);                /* 1 = este RECVID.EXE grava MKV */
int grava_mkv(void);                    /* 1 = a gravacao de agora e MKV */
int grava_com_som(void);
const char* grava_erro(void);
/* k_rec do kernel (REC.DLL); -9 num kernel sem ele (antes do build 315). */
int rec_k(int op, int a, void* buf, int max);

/* ---------- janela de controle (CONTROLE.C) ---------- */
int controle(void);

/* ---------- relogio (RELOGIO.C) ---------- */
unsigned relogio_ms(void);      /* ms desde um ponto qualquer */
void relogio_calibra(void);     /* chame a cada volta do laco */

#endif
