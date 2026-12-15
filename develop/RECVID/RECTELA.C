/* RECTELA.C - captura da tela para o RECVID.
 *
 * Tres jeitos de escolher o que gravar:
 *   - a tela principal inteira (padrao; k_win_primary);
 *   - um retangulo x, y, w, h (pode estar em qualquer tela da tela estendida);
 *   - uma janela pelo titulo (/J:texto). A posicao vem do comando JANELAS
 *     (k_shell_capture), que mostra as janelas como estao agora; o k_win_list
 *     guarda so a foto do ultimo Alt+Tab. A cada segundo a posicao e lida de
 *     novo: se a janela andar, a gravacao vai atras. O tamanho do video fica
 *     o do comeco (o AVI nao muda de tamanho no meio).
 *
 * Os pixels vem do k_win_shot (RGBA) e viram YCbCr 4:2:0 (BT.601, a conta do
 * JPEG). Com escala de 50% cada pixel do video e a media de 2x2 da tela (o
 * texto fica legivel); outras escalas pegam o pixel mais proximo. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <so.h>
#include "RECVID.H"

static int sx, sy, sw, sh;      /* retangulo da tela */
static int ow, oh;              /* tamanho do video */
static int tela_w, tela_h;      /* tela estendida inteira */
static int meio;                /* 1 = escala exata de 50% (media 2x2) */
static unsigned char* rgba;     /* sw * sh * 4 */
static int* mapa_x;             /* coluna da tela de cada coluna do video */
static int* mapa_y;
static char titulo[64];         /* janela seguida ("" = retangulo fixo) */
static int texto_vt;            /* 1..6: tela de texto Ctrl+F1..F6 (REC.DLL); 0 = WIN */
static unsigned ultima_busca;
static const char* erro = "";
static int com_seta;            /* 1 = desenha a seta do mouse em cada quadro */
static int (*k_win_seta_)(int*, char*, int);   /* k_: argumentos em registrador */
#define SETA_MAX (32 * 32)

const char* tela_erro(void) { return erro; }

static int prepara(int escala_pct, int* pw, int* ph);
static void poe_seta(void);

/* ---------- janelas pelo comando JANELAS ---------- */

/* Linha "[*] titulo x y largura altura". Devolve 1 e preenche se o titulo
 * contem procura (sem diferenca de maiusculas). */
static int linha_janela(const char* ln, int n, const char* procura, int* x, int* y, int* w, int* h,
                        char* tit) {
  char t[160];
  int v[4], i, k, fim;
  if (n <= 0 || n >= (int)sizeof(t)) return 0;
  memcpy(t, ln, (size_t)n);
  t[n] = 0;
  /* os 4 numeros do fim */
  fim = n;
  for (k = 3; k >= 0; k--) {
    while (fim > 0 && t[fim - 1] == ' ') fim--;
    i = fim;
    while (i > 0 && t[i - 1] >= '0' && t[i - 1] <= '9') i--;
    if (i == fim) return 0;
    v[k] = atoi(t + i);
    t[i] = 0;
    fim = i;
  }
  while (fim > 0 && t[fim - 1] == ' ') t[--fim] = 0;
  /* o titulo comeca depois do marcador de foco */
  i = 0;
  if (t[0] == '*' || t[0] == ' ') i = 1;
  while (t[i] == ' ') i++;
  if (procura) {
    const char* tt = t + i;
    int lp = (int)strlen(procura), a, b, ok = 0;
    for (a = 0; tt[a] && !ok; a++) {
      for (b = 0; b < lp; b++) {
        char c1 = tt[a + b], c2 = procura[b];
        if (c1 >= 'a' && c1 <= 'z') c1 = (char)(c1 - 32);
        if (c2 >= 'a' && c2 <= 'z') c2 = (char)(c2 - 32);
        if (!c1 || c1 != c2) break;
      }
      if (b == lp) ok = 1;
    }
    if (!ok) return 0;
  }
  *x = v[0];
  *y = v[1];
  *w = v[2];
  *h = v[3];
  if (tit) {
    strncpy(tit, t + i, 63);
    tit[63] = 0;
  }
  return 1;
}

/* Le a saida do JANELAS. procura NULL: so mostra. 0 = achou (ou mostrou).
 * Varias janelas com o mesmo titulo (Command...): fica a mais perto de
 * (px, py), o lugar onde ela estava; px < 0 = a primeira. */
static int janelas(const char* procura, int px, int py, int* x, int* y, int* w, int* h) {
  static char out[4096];
  char linha[16];
  int len = 0, i, ini, achou = 0;
  long melhor = 0;
  strcpy(linha, "janelas");
  if (k_shell_capture(linha, out, (int)sizeof(out) - 1, &len) < 0 || len <= 0) return -1;
  out[len] = 0;
  if (!procura) {
    printf("%s", out);
    return 0;
  }
  ini = 0;
  for (i = 0; i <= len; i++)
    if (i == len || out[i] == '\n') {
      int n = i - ini;
      if (n > 0 && out[ini + n - 1] == '\r') n--;
      int ax, ay, aw, ah;
      if (strncmp(out + ini, "tela ", 5) && linha_janela(out + ini, n, procura, &ax, &ay, &aw, &ah, 0)) {
        long d = px < 0 ? 0 : (long)(ax - px) * (ax - px) + (long)(ay - py) * (ay - py);
        if (!achou || d < melhor) {
          achou = 1;
          melhor = d;
          *x = ax;
          *y = ay;
          *w = aw;
          *h = ah;
        }
        if (px < 0) return 0;
      }
      ini = i + 1;
    }
  return achou ? 0 : -1;
}

/* Janelas abertas agora: titulo e retangulo de cada uma. Devolve quantas. */
int tela_janelas(tela_janela_t* out, int max) {
  static char txt[4096];
  char linha[16];
  int len = 0, i, ini, n = 0;
  strcpy(linha, "janelas");
  if (k_shell_capture(linha, txt, (int)sizeof(txt) - 1, &len) < 0 || len <= 0) return 0;
  txt[len] = 0;
  ini = 0;
  for (i = 0; i <= len && n < max; i++)
    if (i == len || txt[i] == '\n') {
      int k = i - ini;
      if (k > 0 && txt[ini + k - 1] == '\r') k--;
      if (strncmp(txt + ini, "tela ", 5) &&
          linha_janela(txt + ini, k, 0, &out[n].x, &out[n].y, &out[n].w, &out[n].h, out[n].titulo))
        n++;
      ini = i + 1;
    }
  return n;
}

void tela_lista(void) {
  int x, y, w, h;
  if (janelas(0, -1, 0, &x, &y, &w, &h) < 0) printf("o WIN nao respondeu ao JANELAS\n");
}

/* ---------- abrir ---------- */

static void limita(void) {
  if (sx < 0) sx = 0;
  if (sy < 0) sy = 0;
  if (sx + sw > tela_w) sx = tela_w - sw;
  if (sy + sh > tela_h) sy = tela_h - sh;
}

int tela_abre(const char* janela, int x, int y, int w, int h, int escala_pct, int* pw, int* ph) {
  if (k_win_size(&tela_w, &tela_h) != 0 || tela_w < 16) {
    erro = "o WIN nao esta na tela (rode o RECVID dentro do WIN)";
    return -1;
  }
  titulo[0] = 0;
  if (janela && *janela) {
    if (janelas(janela, w > 0 ? x : -1, y, &x, &y, &w, &h) < 0) {
      erro = "nenhuma janela com esse titulo (recvid /L mostra as janelas)";
      return -1;
    }
    strncpy(titulo, janela, sizeof(titulo) - 1);
    titulo[sizeof(titulo) - 1] = 0;
  } else if (w <= 0 || h <= 0) {
    x = y = 0;
    if (k_win_primary(&w, &h) != 0 || w < 16) {
      w = tela_w;
      h = tela_h;
    }
  }
  if (w > tela_w) w = tela_w;
  if (h > tela_h) h = tela_h;
  sx = x;
  sy = y;
  sw = w & ~1;
  sh = h & ~1;
  limita();
  if (sw < 16 || sh < 16) {
    erro = "area pequena demais";
    return -1;
  }
  texto_vt = 0;
  return prepara(escala_pct, pw, ph);
}

/* Tela de texto Ctrl+F1..F6: 80x25 celulas viram 640x400 no REC.DLL. */
int tela_abre_texto(int vt, int escala_pct, int* pw, int* ph) {
  if (vt < 1 || vt > 6) {
    erro = "tela de texto de F1 a F6";
    return -1;
  }
  titulo[0] = 0;
  texto_vt = vt;
  sx = sy = 0;
  sw = K_REC_TEXTO_W;
  sh = K_REC_TEXTO_H;
  if (prepara(escala_pct, pw, ph)) return -1;
  if (rec_k(K_REC_TEXTO, vt, rgba, sw * sh * 4) != 0) {   /* existe agora? */
    tela_fecha();
    erro = "essa tela de texto nao esta em uso (abra com Ctrl+F antes)";
    return -1;
  }
  return 0;
}

/* Escala, buffers e mapas para o retangulo sw x sh ja escolhido. */
static int prepara(int escala_pct, int* pw, int* ph) {
  int i;
  if (escala_pct < 10) escala_pct = 10;
  if (escala_pct > 100) escala_pct = 100;
  ow = (sw * escala_pct / 100) & ~1;
  oh = (sh * escala_pct / 100) & ~1;
  if (ow < 16) ow = 16;
  if (oh < 16) oh = 16;
  meio = ow * 2 == sw && oh * 2 == sh;
  rgba = (unsigned char*)malloc((size_t)sw * sh * 4);
  mapa_x = (int*)malloc(sizeof(int) * (size_t)ow);
  mapa_y = (int*)malloc(sizeof(int) * (size_t)oh);
  if (!rgba || !mapa_x || !mapa_y) {
    tela_fecha();
    erro = "sem memoria para a tela";
    return -1;
  }
  for (i = 0; i < ow; i++) mapa_x[i] = i * sw / ow;
  for (i = 0; i < oh; i++) mapa_y[i] = i * sh / oh;
  ultima_busca = k_ms();
  *pw = ow;
  *ph = oh;
  return 0;
}

void tela_fecha(void) {
  if (rgba) free(rgba);
  if (mapa_x) free(mapa_x);
  if (mapa_y) free(mapa_y);
  rgba = 0;
  mapa_x = mapa_y = 0;
  com_seta = 0;
}

/* ---------- capturar ---------- */

/* BT.601 em inteiros (x256) */
#define LUMA(r, g, b) ((77 * (r) + 150 * (g) + 29 * (b) + 128) >> 8)

static int satura(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

/* Tira a tela agora para o rgba (so a thread principal: o k_win_shot e do
 * mundo). Janela seguida: a cada segundo confere se ela andou. */
int tela_tira(void) {
  if (!rgba) return -1;
  if (titulo[0] && k_ms() - ultima_busca >= 1000) {   /* a janela andou? */
    int x, y, w, h;
    ultima_busca = k_ms();
    if (janelas(titulo, sx, sy, &x, &y, &w, &h) == 0) {
      sx = x;
      sy = y;
      limita();
    }
  }
  if (texto_vt) {
    if (rec_k(K_REC_TEXTO, texto_vt, rgba, sw * sh * 4) != 0) {
      erro = "a tela de texto nao esta em uso";
      return -1;
    }
  } else if (k_win_shot(sx, sy, sw, sh, rgba) != 0) {
    erro = "k_win_shot falhou (o WIN saiu da tela?)";
    return -1;
  } else if (com_seta) {
    poe_seta();
  }
  return 0;
}

/* ---------- seta do mouse ----------
 * O k_win_shot le o back buffer, que nunca tem a seta (ela vive so na tela,
 * desenhada por cima). Com a opcao ligada, o k_win_seta (build 500) da a
 * posicao e a forma de agora, e a seta e desenhada no rgba como o WIN a
 * desenha: 'B' preto, 'W' branco, cada ponto escala x escala. */

int tela_seta(int on) {
  com_seta = 0;
  if (!on) return 0;
  if (!k_win_seta_) k_win_seta_ = (int (*)(int*, char*, int))k_dl_sym(0, "k_win_seta", 0);
  if (!k_win_seta_) return -1;
  com_seta = 1;
  return 0;
}

static void poe_seta(void) {
  static char forma[SETA_MAX];
  int v[7], fw, fh, e, x0, y0, fx, fy, ox, oy;
  if (k_win_seta_(v, forma, SETA_MAX) != 0) return;
  fw = v[4];
  fh = v[5];
  e = v[6];
  if (fw <= 0 || fh <= 0 || fw * fh > SETA_MAX || e < 1 || e > 4) return;
  x0 = v[0] - v[2] * e - sx;   /* o canto da forma, no rgba */
  y0 = v[1] - v[3] * e - sy;
  if (x0 >= sw || y0 >= sh || x0 + fw * e <= 0 || y0 + fh * e <= 0) return;   /* fora do que grava */
  for (fy = 0; fy < fh; fy++)
    for (fx = 0; fx < fw; fx++) {
      char c = forma[fy * fw + fx];
      unsigned char cor;
      if (c != 'B' && c != 'W') continue;
      cor = c == 'W' ? 255 : 0;
      for (oy = 0; oy < e; oy++) {
        int y = y0 + fy * e + oy;
        if (y < 0 || y >= sh) continue;
        for (ox = 0; ox < e; ox++) {
          int x = x0 + fx * e + ox;
          unsigned char* p;
          if (x < 0 || x >= sw) continue;
          p = rgba + ((size_t)y * sw + x) * 4;
          p[0] = p[1] = p[2] = cor;
        }
      }
    }
}

/* rgba -> YCbCr 4:2:0 nas linhas [y0, y1) do quadro (y0 par). So le o rgba
 * e escreve as proprias linhas: varias threads podem rodar ao mesmo tempo.
 * Cada 2x2 do video: 4 Y e um Cb/Cr da media. A 50%, cada pixel do video ja
 * e a media de 2x2 da tela; nas outras escalas, o pixel mais proximo. */
void tela_converte(quadro_t* q, int y0, int y1) {
  int ox, oy, k, cw2 = ow / 2;
  int r[4], g[4], b[4];
  if (y1 > oh) y1 = oh;
  for (oy = y0 & ~1; oy < y1; oy += 2) {
    unsigned char* py = q->y + oy * ow;
    unsigned char* pcb = q->cb + (oy / 2) * cw2;
    unsigned char* pcr = q->cr + (oy / 2) * cw2;
    const unsigned char *l0, *l1;
    if (meio) {
      l0 = rgba + (size_t)(oy * 2) * sw * 4;   /* 4 linhas da tela */
      l1 = l0 + (size_t)sw * 8;
    } else {
      l0 = rgba + (size_t)mapa_y[oy] * sw * 4;
      l1 = rgba + (size_t)mapa_y[oy + 1] * sw * 4;
    }
    for (ox = 0; ox < ow; ox += 2) {
      int rr, gg, bb;
      if (meio) {
        const unsigned char* a = l0 + ox * 8;          /* linha 0 e 1 da tela */
        const unsigned char* c = a + sw * 4;
        const unsigned char* d = l1 + ox * 8;          /* linha 2 e 3 */
        const unsigned char* e = d + sw * 4;
        r[0] = (a[0] + a[4] + c[0] + c[4] + 2) >> 2;
        g[0] = (a[1] + a[5] + c[1] + c[5] + 2) >> 2;
        b[0] = (a[2] + a[6] + c[2] + c[6] + 2) >> 2;
        r[1] = (a[8] + a[12] + c[8] + c[12] + 2) >> 2;
        g[1] = (a[9] + a[13] + c[9] + c[13] + 2) >> 2;
        b[1] = (a[10] + a[14] + c[10] + c[14] + 2) >> 2;
        r[2] = (d[0] + d[4] + e[0] + e[4] + 2) >> 2;
        g[2] = (d[1] + d[5] + e[1] + e[5] + 2) >> 2;
        b[2] = (d[2] + d[6] + e[2] + e[6] + 2) >> 2;
        r[3] = (d[8] + d[12] + e[8] + e[12] + 2) >> 2;
        g[3] = (d[9] + d[13] + e[9] + e[13] + 2) >> 2;
        b[3] = (d[10] + d[14] + e[10] + e[14] + 2) >> 2;
      } else {
        const unsigned char* a = l0 + mapa_x[ox] * 4;
        const unsigned char* c = l0 + mapa_x[ox + 1] * 4;
        const unsigned char* d = l1 + mapa_x[ox] * 4;
        const unsigned char* e = l1 + mapa_x[ox + 1] * 4;
        r[0] = a[0]; g[0] = a[1]; b[0] = a[2];
        r[1] = c[0]; g[1] = c[1]; b[1] = c[2];
        r[2] = d[0]; g[2] = d[1]; b[2] = d[2];
        r[3] = e[0]; g[3] = e[1]; b[3] = e[2];
      }
      py[ox] = (unsigned char)LUMA(r[0], g[0], b[0]);
      py[ox + 1] = (unsigned char)LUMA(r[1], g[1], b[1]);
      py[ow + ox] = (unsigned char)LUMA(r[2], g[2], b[2]);
      py[ow + ox + 1] = (unsigned char)LUMA(r[3], g[3], b[3]);
      rr = (r[0] + r[1] + r[2] + r[3] + 2) >> 2;
      gg = (g[0] + g[1] + g[2] + g[3] + 2) >> 2;
      bb = (b[0] + b[1] + b[2] + b[3] + 2) >> 2;
      /* +32896 = 128 * 256 + 128: a soma nunca fica negativa (o >> de
       * negativo depende do compilador) e ja sai somada de 128 */
      k = ox / 2;
      pcb[k] = (unsigned char)satura((-43 * rr - 85 * gg + 128 * bb + 32896) >> 8);
      pcr[k] = (unsigned char)satura((128 * rr - 107 * gg - 21 * bb + 32896) >> 8);
    }
  }
}

int tela_captura(quadro_t* q) {
  if (tela_tira()) return -1;
  tela_converte(q, 0, oh);
  return 0;
}
