/* MAIN.C - RECVID: grava a tela, uma janela, uma tela de texto ou a webcam,
 * com o microfone, em MKV (VP9 + Opus) ou AVI (MJPEG + PCM). LEIA.TXT tem o uso.
 *
 *   recvid               janela de controle (CONTROLE.C): escolhe e clica REC
 *   recvid [opcoes] ...  grava pela linha de comando, no Command
 *
 * A gravacao em si e do GRAVA.C; aqui so as opcoes e o laco do Command
 * (Esc ou Q para, linha de status a cada segundo). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <so.h>
#include "RECVID.H"

#ifdef RECVID_MKV
/* O malloc grande pega a memoria acima de 4 GB, e nao a arena baixa que o WIN
 * e o WINE dividem (c_compiler/lib/stdlib.c; o MPLAY faz o mesmo). */
const unsigned long __so_malloc_high_min = 1;

/* Sem nenhuma variavel __thread o port usa threads cooperativas na CPU do
 * WIN, e a compressao travaria o desktop. Com uma, cada pthread vira uma
 * k_thread em outra CPU (src13/firefox/sodos/port/sodos_thread.c). */
static __thread volatile int tls_marca;
#endif

static void uso(void) {
  printf("RECVID - grava a tela, uma janela ou a webcam, com o microfone, em %s\n\n",
         grava_tem_mkv() ? "MKV" : "AVI");
  printf("  recvid                abre a janela de controle (escolhe e clica REC)\n");
  printf("  recvid [opcoes] [ARQUIVO]\n\n");
  printf("  (sem opcao)   a tela principal inteira, reduzida a metade se for grande\n");
  printf("  /M:n          a tela n do monitor (1 = principal)\n");
  printf("  /A            o ambiente completo (todas as telas)\n");
  printf("  /J:texto      a janela cujo titulo contem texto (segue a janela)\n");
  printf("  /R:x,y,l,a    o retangulo x, y, largura, altura\n");
  printf("  /F:n          a tela de texto Ctrl+Fn (1..6), mesmo com o WIN na frente\n");
  printf("  /W            a webcam USB;  /WR:LxA escolhe o tamanho\n");
  printf("  /E:pct        escala da tela, 10..100 (padrao 50 acima de 1280 px)\n");
  printf("  /Q:n          quadros por segundo (padrao 10; webcam 15)\n");
  printf("  /C:n          qualidade da imagem, 1..100 (padrao 75)\n");
  printf("  /S:n          para depois de n segundos (senao Esc ou Q)\n");
  printf("  /T:n          espera n segundos antes de comecar\n");
  printf("  /N            sem microfone;  /HZ:n taxa do som (48000);  /ST estereo\n");
  printf("  /PC           grava tambem o som do PC (o que esta tocando); /N /PC so ele\n");
  printf("  /SETA         grava a seta do mouse (tela e janela)\n");
  if (grava_tem_mkv())
    printf("  /AVI          grava em AVI (MJPEG + PCM: grande, ate 1,9 GB) em vez de MKV\n");
  printf("  /L            lista janelas, modos da webcam e microfones\n");
  printf("  /B            mede: ms para tirar e codificar cada quadro (nada e gravado)\n\n");
  printf("  Sem ARQUIVO: D:\\TEMP\\RChhmmss.%s. Enquanto grava, o \"mostrar desktop\"\n",
         grava_tem_mkv() ? "MKV" : "AVI");
  printf("  da barra tem um ponto vermelho piscando (REC.DLL).\n");
}

static int opcao(const char* a, const char* nome, const char** valor) {
  int n = (int)strlen(nome), i;
  if (a[0] != '/' && a[0] != '-') return 0;
  for (i = 0; i < n; i++) {
    char c = a[1 + i];
    if (c >= 'a' && c <= 'z') c = (char)(c - 32);
    if (c != nome[i]) return 0;
  }
  if (a[1 + n] == 0) {
    *valor = "";
    return 1;
  }
  if (a[1 + n] == ':') {
    *valor = a + 2 + n;
    return 1;
  }
  return 0;
}

/* Tela n (1..) do monitor: a primeira e o k_win_primary, a segunda o resto. */
static int tela_n(int n, grava_cfg* c) {
  int W = 0, H = 0, pw = 0, ph = 0;
  if (k_win_size(&W, &H) != 0 || W <= 0) return -1;
  if (k_win_primary(&pw, &ph) != 0 || pw <= 0 || pw > W) pw = W;
  if (ph <= 0 || ph > H) ph = H;
  if (n == 1) {
    c->x = c->y = 0;
    c->w = pw;
    c->h = ph;
    return 0;
  }
  if (n == 2 && pw < W) {
    c->x = pw;
    c->y = 0;
    c->w = W - pw;
    c->h = H;
    return 0;
  }
  return -1;
}

static int le_opcoes(int argc, char** argv, grava_cfg* c, int* espera) {
  int i;
  const char* v;
  memset(c, 0, sizeof(*c));
  c->origem = ORIGEM_TELA;
  c->som_mic = 1;
  *espera = 0;
  for (i = 1; i < argc; i++) {
    const char* a = argv[i];
    if (opcao(a, "L", &v)) {
      printf("--- janelas ---\n");
      tela_lista();
      printf("--- webcam ---\n");
      cam_lista();
      printf("--- microfone ---\n");
      audio_lista();
      return 1;
    } else if (opcao(a, "?", &v) || opcao(a, "H", &v)) {
      uso();
      return 1;
    } else if (opcao(a, "WR", &v)) {
      c->origem = ORIGEM_WEBCAM;
      c->cam_w = atoi(v);
      v = strchr(v, 'x') ? strchr(v, 'x') : strchr(v, 'X');
      c->cam_h = v ? atoi(v + 1) : 0;
    } else if (opcao(a, "W", &v)) {
      c->origem = ORIGEM_WEBCAM;
    } else if (opcao(a, "J", &v) && *v) {
      c->origem = ORIGEM_JANELA;
      strncpy(c->janela, v, sizeof(c->janela) - 1);
    } else if (opcao(a, "R", &v)) {
      if (sscanf(v, "%d,%d,%d,%d", &c->x, &c->y, &c->w, &c->h) != 4) {
        printf("/R:x,y,largura,altura\n");
        return -1;
      }
    } else if (opcao(a, "M", &v)) {
      if (tela_n(atoi(v), c)) {
        printf("RECVID: nao ha a tela %s\n", v);
        return -1;
      }
    } else if (opcao(a, "AVI", &v)) {
      c->avi = 1;
    } else if (opcao(a, "A", &v)) {
      c->x = c->y = 0;
      k_win_size(&c->w, &c->h);
    } else if (opcao(a, "F", &v)) {
      c->origem = ORIGEM_TEXTO;
      c->vt = atoi(v);
    } else if (opcao(a, "B", &v)) {
      c->origem = -1;   /* so mede (main) */
    } else if (opcao(a, "E", &v)) {
      c->escala = atoi(v);
    } else if (opcao(a, "Q", &v)) {
      c->qps = atoi(v);
    } else if (opcao(a, "C", &v)) {
      c->qualidade = atoi(v);
    } else if (opcao(a, "S", &v)) {
      c->segundos = atoi(v);
    } else if (opcao(a, "T", &v)) {
      *espera = atoi(v);
    } else if (opcao(a, "N", &v)) {
      c->som_mic = 0;
    } else if (opcao(a, "PC", &v)) {
      c->som_pc = 1;   /* o loopback do kernel, junto com o microfone */
    } else if (opcao(a, "SETA", &v)) {
      c->seta = 1;   /* desenha a seta do mouse (k_win_seta) */
    } else if (opcao(a, "HZ", &v)) {
      c->hz = atoi(v);
    } else if (opcao(a, "ST", &v)) {
      c->canais = 2;
    } else if (a[0] == '/' || a[0] == '-') {
      printf("opcao desconhecida: %s (recvid /? mostra as opcoes)\n", a);
      return -1;
    } else {
      strncpy(c->arquivo, a, sizeof(c->arquivo) - 1);
    }
  }
  if ((c->origem == ORIGEM_TELA || c->origem < 0) && c->w <= 0) tela_n(1, c);
  return 0;
}

/* /B: tira e codifica 10 quadros da origem escolhida (so tela) e mostra o
 * tempo de cada parte, com 1 thread e com as threads de faixa. */
static int mede(grava_cfg* c) {
  quadro_t q;
  unsigned char* jpg;
  int w, h, jmax, i, n = 0, rodada, esc = c->escala;
  if (esc <= 0) esc = c->w > 1280 ? 50 : 100;
  if (tela_abre(0, c->x, c->y, c->w, c->h, esc, &w, &h)) {
    printf("RECVID: %s\n", tela_erro());
    return 1;
  }
  jmax = w * h * 3 + 65536;
  jpg = (unsigned char*)malloc((size_t)jmax);
  if (quadro_aloca(&q, w, h) || !jpg) {
    printf("RECVID: sem memoria\n");
    return 1;
  }
  printf("RECVID /B: %d x %d da tela %dx%d, qualidade %d\n", w, h, c->w, c->h, c->qualidade ? c->qualidade : 75);
  for (rodada = 0; rodada < 2; rodada++) {
    unsigned t_tira = 0, t_cod = 0, t0;
    int thr = rodada ? faixas_inicia(w, h, 0) : 0;
    for (i = 0; i < 10; i++) {
      t0 = relogio_ms();
      tela_tira();
      t_tira += relogio_ms() - t0;
      t0 = relogio_ms();
      n = faixas_codifica(&q, c->qualidade ? c->qualidade : 75, tela_converte, jpg, jmax);
      t_cod += relogio_ms() - t0;
    }
    printf("  %d thread(s): tirar %u ms, converter+JPEG %u ms por quadro (%d KB) -> ate %u q/s\n",
           thr ? thr : 1, t_tira / 10, t_cod / 10, n / 1024, 10000u / (t_tira + t_cod + 1));
    faixas_fecha();
  }
  tela_fecha();
  quadro_libera(&q);
  free(jpg);
  return 0;
}

static void status(void) {
  unsigned s = grava_ms() / 1000;
  printf("\r  %02u:%02u  %u quadros (%u %s)  %u KB%s   ", s / 60, s % 60, grava_quadros(),
         grava_repetidos(), grava_mkv() ? "pulados" : "repetidos", grava_kb(), grava_com_som() ? "  com som" : "");
  fflush(stdout);
}

int main(int argc, char** argv) {
  grava_cfg c;
  const grava_cfg* g;
  int r, espera, parar = 0, falhou = 0;
  unsigned ult = 0;

#ifdef RECVID_MKV
  tls_marca = 1;
#endif
  if (argc < 2) return controle();
  r = le_opcoes(argc, argv, &c, &espera);
  if (r) return r < 0 ? 1 : 0;
  if (c.origem < 0) return mede(&c);

  if (espera > 0) {   /* antes de ligar: nada e gravado na espera */
    unsigned fim = k_ms() + (unsigned)espera * 1000;
    printf("RECVID: comeca em %d s...\n", espera);
    while ((int)(fim - k_ms()) > 0) k_yield();
  }
  if (grava_inicia(&c)) {
    printf("RECVID: %s\n", grava_erro());
    return 1;
  }
  g = grava_atual();
  if (g->aviso[0]) printf("RECVID: %s\n", g->aviso);
  printf("RECVID: %s, %d x %d, %d q/s, qualidade %d%s\n", grava_mkv() ? "MKV (VP9)" : "AVI (MJPEG)", g->vw,
         g->vh, g->qps, g->qualidade,
         grava_com_som() ? ", com som" : ", sem som");
  printf("  -> %s   (Esc ou Q para)\n", g->arquivo);

  while (!parar) {
    int k;
    r = grava_passo();
    if (r < 0) {
      falhou = 1;
      break;
    }
    if (r > 0) break;
    k = k_trygetc();
    if (k == 27 || k == 'q' || k == 'Q') parar = 1;
    if (k_ms() - ult >= 1000) {
      ult = k_ms();
      status();
    }
    k_yield();
  }
  if (falhou) printf("\nRECVID: %s\n", grava_erro());
  status();
  printf("\n");
  if (grava_para()) {
    printf("RECVID: %s\n", grava_erro());
    return 1;
  }
  printf("RECVID: gravado %s (%u KB)\n", g->arquivo, grava_kb());
  return falhou;
}
