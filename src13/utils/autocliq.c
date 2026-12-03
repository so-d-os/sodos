/* autocliq.c - AUTOCLIQ.EXE: roteiro em JSON que abre programas, espera
 * janelas, confere a tela e clica ou digita no WIN.
 *
 *   AUTOCLIQ [roteiro.json]     roda o roteiro (padrao D:\SODOS\AUTOCLIQ.JSON)
 *   AUTOCLIQ /janelas           lista as janelas (titulo, x, y, largura, altura)
 *   AUTOCLIQ /cor x y           cor do ponto da tela, em #RRGGBB
 *
 * Para rodar no inicio do WIN, a ultima linha do AUTOEXEC.BAT vira
 *   WIN D:\SODOS\AUTOCLIQ.EXE
 * e o roteiro abre o resto (o WIN so aceita um programa).
 *
 * O roteiro:
 *   { "nome": "...", "esconder": true, "passos": [ { "acao": "...", ... }, ... ] }
 * esconder (padrao true): antes dos passos, minimiza o Command deste programa
 * (a janela com foco no JANELAS), que senao cobre o meio da tela.
 *
 * Acoes (os campos entre colchetes sao opcionais):
 *   abrir    programa                     pede ao WIN que abra (k_win_launch)
 *   comando  linha                        uma linha do prompt (BAT, WIN prog...)
 *   esperar  ms                           pausa
 *   janela   titulo [espera_ms] [ativar]  espera uma janela cujo titulo contem
 *                                         o texto (sem caixa); ela vira a
 *                                         janela atual dos cliques relativos.
 *                                         ativar (padrao true): se ela nao tem
 *                                         o foco, clica na barra de titulo
 *   clicar   x y [relativo] [botao]       botao: esquerdo (padrao), direito,
 *                                         duplo, meio. relativo (padrao true
 *                                         depois de um "janela"): x e y contam
 *                                         do canto da janela; negativo conta
 *                                         da borda direita/de baixo
 *   mover    x y [relativo]               so move o mouse
 *   teclas   texto                        como o comando TECLA: {ENTER} {TAB}...
 *   cor      x y rgb [tol] [espera_ms] [relativo] [nao]
 *                                         espera o ponto ficar com a cor (com
 *                                         "nao": true, espera sair dela)
 *   se_cor   x y rgb [tol] [pular] [nao]  se a cor bate (ou nao bate, com
 *                                         "nao": true), pula os proximos
 *                                         "pular" passos (padrao 1)
 *   achar    rgb [x0 y0 x1 y1] [tol] [passo] [espera_ms]
 *                                         primeira linha da regiao (de cima
 *                                         para baixo) com a cor: vira o canto
 *                                         da janela atual (largura = ate onde
 *                                         a cor vai nessa linha). Serve para
 *                                         janelas que o JANELAS nao lista
 *                                         (programas graficos, WINE)
 *   maximizar [rgb] [tol]                 acha o titulo da janela com foco
 *                                         (padrao #232933) e da duplo clique
 *                                         nele ate o titulo ficar no topo; os
 *                                         passos seguintes usam coordenadas
 *                                         fixas da tela ("relativo": false)
 *   area     [igual]                    anota a area de transferencia; com
 *                                         "igual", falha se o texto difere
 *   print                                 PRTSC
 *   log      texto                        so escreve no log
 * Em todo passo: "falha": "parar" (padrao) ou "seguir", para quando a janela
 * ou a cor nao aparece no tempo.
 *
 * Log em D:\LOG\AUTOCLIQ.LOG (e na tela do programa).
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <so.h>

#define ROTEIRO_PADRAO "D:\\SODOS\\AUTOCLIQ.JSON"
#define LOG_PATH "D:\\LOG\\AUTOCLIQ.LOG"
#define MAX_PASSOS 128
#define MAX_CAMPOS 16
#define MAX_TXT 256
#define MAX_JANELAS 64

/* ------------------------------------------------------------------ log */

static FILE* g_log;

static void logf_(const char* fmt, ...) {
  char buf[512];
  va_list ap;
  unsigned s = k_ms() / 1000u;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  printf("[%u:%02u] %s\n", s / 60u, s % 60u, buf);
  if (g_log) {
    fprintf(g_log, "[%u:%02u] %s\n", s / 60u, s % 60u, buf);
    fflush(g_log);
  }
}

/* --------------------------------------------------------------- JSON */
/* So o necessario: objeto de topo com "passos": [ {chave: valor}, ... ].
 * Valores de passo: texto, numero, true/false/null. O resto e pulado. */

struct campo {
  char chave[24];
  char txt[MAX_TXT];
  int num;
  int tipo;  /* 1 texto, 2 numero, 3 bool */
};
struct passo {
  int n;
  struct campo c[MAX_CAMPOS];
};

static struct passo g_passos[MAX_PASSOS];
static int g_npassos;
static char g_nome[MAX_TXT];
static int g_esconder = 1;  /* minimizar o proprio Command antes dos passos */
static int js_valor(struct campo* c);

static const char* js;  /* cursor */
static int js_erro;

static void sp(void) {
  while (*js == ' ' || *js == '\t' || *js == '\r' || *js == '\n') js++;
}

static int js_str(char* out, int max) {
  int n = 0;
  sp();
  if (*js != '"') return js_erro = 1, 0;
  js++;
  while (*js && *js != '"') {
    int c = (unsigned char)*js++;
    if (c == '\\') {
      c = (unsigned char)*js++;
      if (c == 'n') c = '\n';
      else if (c == 't') c = '\t';
      else if (c == 'u') {  /* \uXXXX: so ASCII e Latin-1 */
        unsigned v = 0;
        int i;
        for (i = 0; i < 4 && *js; i++, js++) {
          int h = *js;
          v = v * 16u + (unsigned)(h <= '9' ? h - '0' : (h | 32) - 'a' + 10);
        }
        c = v < 256u ? (int)v : '?';
      } else if (!c) break;
    }
    if (n < max - 1) out[n++] = (char)c;
  }
  if (*js != '"') return js_erro = 1, 0;
  js++;
  out[n] = 0;
  return 1;
}

static void js_pular(void);

static void js_pular_lista(char fim) {
  js++;
  sp();
  if (*js == fim) {
    js++;
    return;
  }
  while (!js_erro) {
    if (fim == '}') {
      char k[64];
      if (!js_str(k, sizeof(k))) return;
      sp();
      if (*js++ != ':') {
        js_erro = 1;
        return;
      }
    }
    js_pular();
    sp();
    if (*js == ',') {
      js++;
      continue;
    }
    if (*js == fim) {
      js++;
      return;
    }
    js_erro = 1;
  }
}

static void js_pular(void) {
  char tmp[MAX_TXT];
  sp();
  if (*js == '"') js_str(tmp, sizeof(tmp));
  else if (*js == '{') js_pular_lista('}');
  else if (*js == '[') js_pular_lista(']');
  else if (*js == '-' || (*js >= '0' && *js <= '9') || *js == 't' || *js == 'f' || *js == 'n')
    while (*js && *js != ',' && *js != '}' && *js != ']' && *js != ' ' && *js != '\n' &&
           *js != '\r' && *js != '\t')
      js++;
  else
    js_erro = 1;
}

static int js_valor(struct campo* c) {
  sp();
  if (*js == '"') {
    c->tipo = 1;
    return js_str(c->txt, sizeof(c->txt));
  }
  if (*js == '-' || (*js >= '0' && *js <= '9')) {
    c->tipo = 2;
    c->num = (int)strtol(js, (char**)&js, 10);
    while (*js == '.' || (*js >= '0' && *js <= '9')) js++;  /* parte decimal: fora */
    return 1;
  }
  if (!strncmp(js, "true", 4)) {
    c->tipo = 3;
    c->num = 1;
    js += 4;
    return 1;
  }
  if (!strncmp(js, "false", 5) || !strncmp(js, "null", 4)) {
    c->tipo = 3;
    c->num = 0;
    js += *js == 'f' ? 5 : 4;
    return 1;
  }
  js_pular();  /* lista ou objeto dentro de um passo: ignorado */
  c->tipo = 0;
  return !js_erro;
}

static int js_passo(struct passo* p) {
  sp();
  if (*js != '{') return js_erro = 1, 0;
  js++;
  sp();
  p->n = 0;
  if (*js == '}') {
    js++;
    return 1;
  }
  while (!js_erro) {
    struct campo lixo;
    struct campo* c = p->n < MAX_CAMPOS ? &p->c[p->n] : &lixo;
    memset(c, 0, sizeof(*c));
    if (!js_str(c->chave, sizeof(c->chave))) return 0;
    sp();
    if (*js++ != ':') return js_erro = 1, 0;
    if (!js_valor(c)) return 0;
    if (c != &lixo) p->n++;
    sp();
    if (*js == ',') {
      js++;
      continue;
    }
    if (*js == '}') {
      js++;
      return 1;
    }
    js_erro = 1;
  }
  return 0;
}

static int js_roteiro(const char* texto) {
  js = texto;
  js_erro = 0;
  g_npassos = 0;
  sp();
  if (*js != '{') return 0;
  js++;
  while (!js_erro) {
    char k[64];
    sp();
    if (*js == '}') return 1;
    if (!js_str(k, sizeof(k))) break;
    sp();
    if (*js++ != ':') break;
    if (!strcmp(k, "passos")) {
      sp();
      if (*js != '[') break;
      js++;
      sp();
      if (*js == ']') js++;
      else
        while (!js_erro) {
          struct passo lixo;
          struct passo* p = g_npassos < MAX_PASSOS ? &g_passos[g_npassos] : &lixo;
          if (!js_passo(p)) break;
          if (p != &lixo) g_npassos++;
          sp();
          if (*js == ',') {
            js++;
            continue;
          }
          if (*js == ']') {
            js++;
            break;
          }
          js_erro = 1;
        }
    } else if (!strcmp(k, "nome")) {
      js_str(g_nome, sizeof(g_nome));
    } else if (!strcmp(k, "esconder")) {
      struct campo c;
      memset(&c, 0, sizeof(c));
      js_valor(&c);
      g_esconder = c.num;
    } else {
      js_pular();
    }
    sp();
    if (*js == ',') js++;
  }
  return !js_erro;
}

static const struct campo* campo(const struct passo* p, const char* k) {
  int i;
  for (i = 0; i < p->n; i++)
    if (!strcmp(p->c[i].chave, k)) return &p->c[i];
  return 0;
}
static const char* ctxt(const struct passo* p, const char* k) {
  const struct campo* c = campo(p, k);
  return c && c->tipo == 1 ? c->txt : 0;
}
static int cnum(const struct passo* p, const char* k, int padrao) {
  const struct campo* c = campo(p, k);
  if (!c) return padrao;
  if (c->tipo == 2 || c->tipo == 3) return c->num;
  if (c->tipo == 1) return atoi(c->txt);
  return padrao;
}

/* ------------------------------------------------------------- tela */

static k_win_t g_jan;   /* janela atual (do ultimo passo "janela") */
static int g_tem_jan;

static int lc(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

static int contem(const char* s, const char* sub) {
  int i, j;
  if (!sub[0]) return 1;
  for (i = 0; s[i]; i++) {
    for (j = 0; sub[j] && s[i + j] && lc((unsigned char)s[i + j]) == lc((unsigned char)sub[j]); j++)
      ;
    if (!sub[j]) return 1;
  }
  return 0;
}

/* As janelas pelo comando JANELAS (o k_win_list so tem dados durante o
 * Alt+Tab). Linha: "[*] titulo x y largura altura"; o id fica 1 na que tem
 * o foco e 0 nas outras. Devolve quantas. */
static int lista_janelas_txt(k_win_t* out, int max) {
  static char buf[4096];
  char cmd[16];
  char* l;
  int n = 0, len = 0;
  strcpy(cmd, "janelas");
  if (k_shell_capture(cmd, buf, (int)sizeof(buf), &len) != 0) return 0;
  for (l = buf; *l && n < max;) {
    char* fim = strchr(l, '\n');
    char* p;
    int v[4], k, ok = 1;
    if (fim) *fim = 0;
    if (strncmp(l, "tela ", 5) && (l[0] == '*' || l[0] == ' ')) {
      /* os 4 numeros do fim */
      p = l + strlen(l);
      for (k = 3; k >= 0 && ok; k--) {
        while (p > l && p[-1] == ' ') p--;
        while (p > l && p[-1] >= '0' && p[-1] <= '9') p--;
        if (p > l && p[-1] == '-') p--;
        v[k] = atoi(p);
        ok = p > l && (p[0] == '-' || (p[0] >= '0' && p[0] <= '9'));
      }
      if (ok) {
        k_win_t* w = &out[n++];
        int t = 0;
        char* s = l + 1;
        while (*s == ' ') s++;
        while (p > s && p[-1] == ' ') p--;
        while (s < p && t < (int)sizeof(w->title) - 1) w->title[t++] = *s++;
        w->title[t] = 0;
        w->id = l[0] == '*';
        w->x = v[0];
        w->y = v[1];
        w->w = v[2];
        w->h = v[3];
        w->tw = w->th = 0;
      }
    }
    if (!fim) break;
    l = fim + 1;
  }
  return n;
}

static int acha_janela(const char* titulo, k_win_t* out) {
  static k_win_t lista[MAX_JANELAS];
  int n = lista_janelas_txt(lista, MAX_JANELAS), i;
  for (i = 0; i < n; i++)
    if (contem(lista[i].title, titulo)) {
      *out = lista[i];
      return 1;
    }
  return 0;
}

/* Coordenada do passo na tela: relativa a janela atual (negativo = da borda
 * direita/de baixo) ou absoluta. */
static void ponto(const struct passo* p, int* x, int* y) {
  int rel = cnum(p, "relativo", g_tem_jan);
  *x = cnum(p, "x", 0);
  *y = cnum(p, "y", 0);
  if (rel && g_tem_jan) {
    *x = (*x < 0 ? g_jan.x + g_jan.w + *x : g_jan.x + *x);
    *y = (*y < 0 ? g_jan.y + g_jan.h + *y : g_jan.y + *y);
  }
}

static int le_cor(int x, int y, unsigned* rgb) {
  unsigned char px[4];
  if (k_win_shot(x, y, 1, 1, px) != 0) return 0;
  *rgb = ((unsigned)px[0] << 16) | ((unsigned)px[1] << 8) | px[2];
  return 1;
}

static unsigned rgb_txt(const char* s) {
  if (!s) return 0;
  if (*s == '#') s++;
  return (unsigned)strtoul(s, 0, 16);
}

static int cor_bate(unsigned a, unsigned b, int tol) {
  int d0 = (int)((a >> 16) & 255) - (int)((b >> 16) & 255);
  int d1 = (int)((a >> 8) & 255) - (int)((b >> 8) & 255);
  int d2 = (int)(a & 255) - (int)(b & 255);
  if (d0 < 0) d0 = -d0;
  if (d1 < 0) d1 = -d1;
  if (d2 < 0) d2 = -d2;
  return d0 <= tol && d1 <= tol && d2 <= tol;
}

static int shell(const char* fmt, ...) {
  char linha[300];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(linha, sizeof(linha), fmt, ap);
  va_end(ap);
  return __so_shell(linha);
}

/* A libc nao tem usleep: futex que ninguem acorda, ate o tempo acabar. */
static void dorme(int ms) {
  static volatile int nunca;
  unsigned t0 = k_ms();
  while (ms > 0 && (int)(k_ms() - t0) < ms)
    if (k_futex_wait(&nunca, 0, ms - (int)(k_ms() - t0)) != -110) k_yield();
}

/* ----------------------------------------------------------- passos */

/* 1 = seguiu, 0 = falhou; *pular = passos a saltar depois deste */
static int executa(const struct passo* p, int* pular) {
  const char* acao = ctxt(p, "acao");
  *pular = 0;
  if (!acao) {
    logf_("passo sem \"acao\"");
    return 0;
  }
  if (!strcmp(acao, "abrir")) {
    const char* prog = ctxt(p, "programa");
    if (!prog) return logf_("abrir: falta \"programa\""), 0;
    logf_("abrir %s", prog);
    return k_win_launch(prog) == 0 || (logf_("abrir: o WIN recusou %s", prog), 0);
  }
  if (!strcmp(acao, "comando")) {
    const char* l = ctxt(p, "linha");
    if (!l) return logf_("comando: falta \"linha\""), 0;
    logf_("comando %s", l);
    shell("%s", l);
    return 1;
  }
  if (!strcmp(acao, "esperar")) {
    int ms = cnum(p, "ms", 1000);
    logf_("esperar %d ms", ms);
    dorme(ms);
    return 1;
  }
  if (!strcmp(acao, "janela")) {
    const char* t = ctxt(p, "titulo");
    int espera = cnum(p, "espera_ms", 60000);
    unsigned t0 = k_ms();
    if (!t) return logf_("janela: falta \"titulo\""), 0;
    logf_("janela \"%s\" (ate %d ms)", t, espera);
    for (;;) {
      if (acha_janela(t, &g_jan)) {
        g_tem_jan = 1;
        /* Sem foco: clique no meio da barra de titulo (nao ha chamada de
         * foco fora do Alt+Tab). */
        if (cnum(p, "ativar", 1) && !g_jan.id) {
          shell("mouse %d %d click", g_jan.x + g_jan.w / 2, g_jan.y + 8);
          dorme(400);
          acha_janela(t, &g_jan);  /* posicao depois de vir para a frente */
        }
        logf_("  achou \"%s\" em %d,%d %dx%d", g_jan.title, g_jan.x, g_jan.y, g_jan.w, g_jan.h);
        return 1;
      }
      if ((int)(k_ms() - t0) >= espera) break;
      dorme(500);
    }
    logf_("  nao apareceu");
    return 0;
  }
  if (!strcmp(acao, "clicar") || !strcmp(acao, "mover")) {
    int x, y;
    const char* b = ctxt(p, "botao");
    const char* modo = "click";
    ponto(p, &x, &y);
    if (!strcmp(acao, "mover")) modo = "";
    else if (b && !strcmp(b, "direito")) modo = "direito";
    else if (b && !strcmp(b, "duplo")) modo = "duplo";
    else if (b && !strcmp(b, "meio")) modo = "meio";
    logf_("%s %d,%d %s", acao, x, y, modo);
    shell("mouse %d %d %s", x, y, modo);
    dorme(cnum(p, "depois_ms", 300));
    return 1;
  }
  if (!strcmp(acao, "teclas")) {
    const char* t = ctxt(p, "texto");
    if (!t) return logf_("teclas: falta \"texto\""), 0;
    logf_("teclas %s", t);
    shell("tecla %s", t);
    dorme(cnum(p, "depois_ms", 200));
    return 1;
  }
  if (!strcmp(acao, "cor") || !strcmp(acao, "se_cor")) {
    int x, y, tol = cnum(p, "tol", 40);
    unsigned quer = rgb_txt(ctxt(p, "rgb")), tem = 0;
    ponto(p, &x, &y);
    if (!strcmp(acao, "se_cor")) {
      int bate = le_cor(x, y, &tem) && cor_bate(tem, quer, tol);
      if (cnum(p, "nao", 0)) bate = !bate;
      logf_("se_cor %d,%d tem #%06X quer #%06X: %s", x, y, tem, quer, bate ? "pula" : "segue");
      if (bate) *pular = cnum(p, "pular", 1);
      return 1;
    }
    {
      int espera = cnum(p, "espera_ms", 10000);
      unsigned t0 = k_ms();
      int nao = cnum(p, "nao", 0);
      for (;;) {
        if (le_cor(x, y, &tem) && cor_bate(tem, quer, tol) != nao) {
          logf_("cor %d,%d = #%06X%s", x, y, tem, nao ? " (saiu da cor)" : "");
          return 1;
        }
        if ((int)(k_ms() - t0) >= espera) break;
        dorme(250);
      }
      logf_("cor %d,%d ficou #%06X, queria #%06X", x, y, tem, quer);
      return 0;
    }
  }
  if (!strcmp(acao, "achar")) {
    /* primeira linha (de cima para baixo) com a cor; vira o canto da janela
     * atual. Le uma linha da tela por vez. */
    static unsigned char linha[4 * 3840];
    int x0 = cnum(p, "x0", 0), y0 = cnum(p, "y0", 0);
    int x1 = cnum(p, "x1", 1920), y1 = cnum(p, "y1", 1080);
    int passo = cnum(p, "passo", 2), tol = cnum(p, "tol", 4);
    int espera = cnum(p, "espera_ms", 5000);
    unsigned quer = rgb_txt(ctxt(p, "rgb"));
    unsigned t0 = k_ms();
    if (x1 - x0 > 3840) x1 = x0 + 3840;
    if (passo < 1) passo = 1;
    logf_("achar #%06X em %d,%d-%d,%d", quer, x0, y0, x1, y1);
    for (;;) {
      int y, x;
      for (y = y0; y < y1; y++) {
        if (k_win_shot(x0, y, x1 - x0, 1, linha) != 0) break;
        for (x = 0; x < x1 - x0; x += passo) {
          unsigned c = ((unsigned)linha[4 * x] << 16) | ((unsigned)linha[4 * x + 1] << 8) |
                       linha[4 * x + 2];
          if (cor_bate(c, quer, tol)) {
            int ult = x;
            int k;
            for (k = x; k < x1 - x0; k++) {
              unsigned d = ((unsigned)linha[4 * k] << 16) | ((unsigned)linha[4 * k + 1] << 8) |
                           linha[4 * k + 2];
              if (cor_bate(d, quer, tol)) ult = k;
            }
            g_jan.x = x0 + x;
            g_jan.y = y;
            g_jan.w = ult - x + 1;
            g_jan.h = 1;
            g_jan.id = 1;
            g_jan.title[0] = 0;
            g_tem_jan = 1;
            logf_("  achou em %d,%d (a cor vai ate x=%d)", g_jan.x, g_jan.y, x0 + ult);
            return 1;
          }
        }
      }
      if ((int)(k_ms() - t0) >= espera) break;
      dorme(500);
    }
    logf_("  nao achou");
    return 0;
  }
  if (!strcmp(acao, "maximizar")) {
    /* A janela com foco tem o titulo nesta cor (tema do WIN). Duplo clique
     * no titulo maximiza; maximizada, o titulo fica no topo da tela e as
     * coordenadas dos passos seguintes viram fixas. */
    struct passo q;
    int pulo, tentativa;
    const char* cor = ctxt(p, "rgb") ? ctxt(p, "rgb") : "#232933";
    memset(&q, 0, sizeof(q));
    strcpy(q.c[0].chave, "acao");
    strcpy(q.c[0].txt, "achar");
    q.c[0].tipo = 1;
    strcpy(q.c[1].chave, "rgb");
    snprintf(q.c[1].txt, sizeof(q.c[1].txt), "%s", cor);
    q.c[1].tipo = 1;
    strcpy(q.c[2].chave, "tol");
    q.c[2].num = cnum(p, "tol", 2);
    q.c[2].tipo = 2;
    strcpy(q.c[3].chave, "y1");
    q.c[3].num = 1000;
    q.c[3].tipo = 2;
    strcpy(q.c[4].chave, "espera_ms");
    q.c[4].num = cnum(p, "espera_ms", 5000);
    q.c[4].tipo = 2;
    q.n = 5;
    for (tentativa = 0; tentativa < 2; tentativa++) {
      if (!executa(&q, &pulo)) return 0;
      if (g_jan.y <= 4) {
        logf_("maximizada: titulo em y=%d", g_jan.y);
        g_tem_jan = 0; /* maximizada: os passos seguintes usam a tela */
        return 1;
      }
      logf_("maximizar: duplo clique em %d,%d", g_jan.x + 30, g_jan.y + 4);
      shell("mouse %d %d duplo", g_jan.x + 30, g_jan.y + 4);
      dorme(cnum(p, "depois_ms", 1000));
    }
    if (!executa(&q, &pulo)) return 0;
    logf_("maximizar: o titulo ficou em y=%d", g_jan.y);
    if (g_jan.y <= 4) g_tem_jan = 0;
    return g_jan.y <= 4;
  }
  if (!strcmp(acao, "area")) {
    static char buf[2048];
    const char* quer = ctxt(p, "igual");
    int n = k_clip_get(buf, (int)sizeof(buf) - 1);
    if (n < 0) n = 0;
    buf[n] = 0;
    while (n > 0 && (buf[n - 1] == '\r' || buf[n - 1] == '\n')) buf[--n] = 0;
    logf_("area de transferencia (%d): \"%s\"", n, buf);
    if (quer) {
      int ok = !strcmp(buf, quer);
      logf_("  %s \"%s\"", ok ? "IGUAL a" : "DIFERENTE de", quer);
      return ok;
    }
    return 1;
  }
  if (!strcmp(acao, "print")) {
    logf_("print");
    shell("prtsc");
    return 1;
  }
  if (!strcmp(acao, "log")) {
    logf_("%s", ctxt(p, "texto") ? ctxt(p, "texto") : "");
    return 1;
  }
  logf_("acao desconhecida: %s", acao);
  return 0;
}

static char* le_arquivo(const char* path) {
  FILE* f = fopen(path, "rb");
  long n;
  char* buf;
  if (!f) return 0;
  fseek(f, 0, SEEK_END);
  n = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (n <= 0 || n > 1 << 20) {
    fclose(f);
    return 0;
  }
  buf = (char*)malloc((size_t)n + 1);
  if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) {
    free(buf);
    buf = 0;
  }
  fclose(f);
  if (buf) buf[n] = 0;
  return buf;
}

static int lista_janelas(void) {
  static k_win_t lista[MAX_JANELAS];
  int n = lista_janelas_txt(lista, MAX_JANELAS), i;
  for (i = 0; i < n; i++)
    printf("%c %-40s %5d %5d %5d %5d\n", lista[i].id ? '*' : ' ', lista[i].title, lista[i].x,
           lista[i].y, lista[i].w, lista[i].h);
  return 0;
}

int main(int argc, char** argv) {
  const char* path = ROTEIRO_PADRAO;
  char* texto;
  int i, ok = 1;
  if (argc >= 2 && (!strcmp(argv[1], "/janelas") || !strcmp(argv[1], "/JANELAS")))
    return lista_janelas();
  if (argc >= 4 && (!strcmp(argv[1], "/cor") || !strcmp(argv[1], "/COR"))) {
    unsigned rgb;
    int x = atoi(argv[2]), y = atoi(argv[3]);
    if (!le_cor(x, y, &rgb)) return printf("nao li a tela em %d,%d\n", x, y), 1;
    printf("%d,%d #%06X\n", x, y, rgb);
    return 0;
  }
  if (argc >= 2 && argv[1] && argv[1][0]) path = argv[1];
  g_log = fopen(LOG_PATH, "a");
  texto = le_arquivo(path);
  if (!texto) {
    logf_("nao li o roteiro %s", path);
    return 1;
  }
  if (!js_roteiro(texto)) {
    logf_("roteiro %s: JSON invalido perto de \"%.20s\"", path, js ? js : "");
    return 1;
  }
  logf_("=== %s: %s (%d passos)", path, g_nome[0] ? g_nome : "sem nome", g_npassos);
  /* O Command deste programa abre no meio da tela, com o foco, e cobriria o
   * que os passos olham e clicam: minimiza (botao a 100 px da borda direita,
   * 18 px abaixo do topo, na geometria do JANELAS). */
  if (g_esconder) {
    static k_win_t lista[MAX_JANELAS];
    int n = lista_janelas_txt(lista, MAX_JANELAS), j;
    for (j = 0; j < n; j++)
      if (lista[j].id && contem(lista[j].title, "Command")) {
        logf_("minimiza o proprio Command em %d,%d", lista[j].x + lista[j].w - 100, lista[j].y + 18);
        shell("mouse %d %d click", lista[j].x + lista[j].w - 100, lista[j].y + 18);
        dorme(600);
        break;
      }
  }
  for (i = 0; i < g_npassos; i++) {
    int pular = 0;
    const char* falha = ctxt(&g_passos[i], "falha");
    if (!executa(&g_passos[i], &pular)) {
      if (falha && !strcmp(falha, "seguir")) {
        logf_("  passo %d falhou; segue", i + 1);
        continue;
      }
      logf_("  passo %d falhou; roteiro parado", i + 1);
      ok = 0;
      break;
    }
    i += pular;
  }
  if (ok) logf_("=== fim");
  if (g_log) fclose(g_log);
  free(texto);
  return ok ? 0 : 1;
}
