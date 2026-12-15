/* CONTROLE.C - a janela de controle do RECVID (recvid sem argumentos).
 *
 *   O que gravar
 *    (1) Tela 1             1920 x 1080
 *    (2) Tela 2             1920 x 1080      (uma linha por tela do monitor)
 *    (3) Janela   <  Command (960 x 478)  >
 *    (4) Ambiente completo  3840 x 1080
 *    (5) Ambiente texto     [F1] [F2] [F3] [F4] [F5] [F6]
 *    Microfone   <  fifine Microphone  >     (Nenhum e os de MIC /L)
 *    [ ] Som do PC (o que esta tocando)      (o loopback do kernel: /PC)
 *    [x] Cursor do mouse                     (a seta: k_win_seta, build 500)
 *    [x] Metade do tamanho    [x] MKV (arquivo pequeno)
 *
 *    ( o REC )   status da gravacao
 *                D:\TEMP\RC154800.MKV  [Abrir pasta]
 *
 * REC comeca a gravar (o motor e o GRAVA.C) e o kernel acende o ponto
 * vermelho no "mostrar desktop" da barra (REC.DLL); o mesmo botao vira
 * PARAR. O microfone escolhido vira SET MIC=n ao comecar a gravar ("Nenhum"
 * grava sem som e nao mexe no SET MIC). Teclas: 1..5 escolhem, M troca o
 * microfone, P liga/desliga o som do PC, C a seta do mouse, K troca MKV
 * por AVI, Espaco ou Enter = REC/PARAR, Esc fecha (parando antes, se
 * gravando). Tudo desenhado com k_gui_fill/k_gui_text.
 * "Abrir pasta" abre o EXPLORER na pasta do arquivo, com ele marcado.
 *
 * As telas vem do k_win_size (tela estendida inteira) e do k_win_primary
 * (a primeira): a segunda e o que sobra a direita. As janelas vem do
 * comando JANELAS (so as janelas do WIN, como os Command). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <so.h>
#include "RECVID.H"

#define EV_DOWN  1
#define EV_KEY   2
#define EV_CLOSE 3

#define COR_FUNDO   0x202124
#define COR_LINHA   0x2B2D31
#define COR_SEL     0x3C4043
#define COR_TEXTO   0xE8EAED
#define COR_APAGADO 0x9AA0A6
#define COR_VERM    0xE8202A
#define COR_BOTAO   0x35363A

#define MODO_TELA     0
#define MODO_JANELA   1
#define MODO_AMBIENTE 2
#define MODO_TEXTO    3

#define MAX_TELAS   4
#define MAX_JANELAS 32
#define MAX_ALVOS   40

/* areas clicaveis, montadas a cada desenho */
#define A_TELA     100   /* + indice */
#define A_JANELA   200
#define A_JAN_ANT  201
#define A_JAN_PROX 202
#define A_AMBIENTE 300
#define A_TEXTO    400   /* + 1..6 */
#define A_MIC      500   /* o nome: o proximo */
#define A_MIC_ANT  502
#define A_MIC_PROX 503
#define A_SOMPC    504
#define A_METADE   501
#define A_MKV      505
#define A_SETA     506
#define A_REC      600
#define A_ABRIR    601

typedef struct {
  int x, y, w, h, id;
} alvo_t;

static alvo_t alvos[MAX_ALVOS];
static int n_alvos;

static int telas[MAX_TELAS][4], n_telas, amb_w, amb_h;
static tela_janela_t jans[MAX_JANELAS];
static int n_jans;

static int modo = MODO_TELA, tela_sel, jan_sel, vt_sel = 1;
static int metade = 1;
static int em_mkv = 1;        /* 0 = AVI (o RECVID.EXE sem MKV nem mostra a caixa) */
static int som_pc;            /* 1 = grava o som do PC (loopback), com ou sem microfone */
static int seta = 1;          /* 1 = grava a seta do mouse (tela e janela) */
static char mics[MIC_MAX][48];
static int n_mics, mic_sel;   /* mic_sel: 0 = Nenhum, n = o microfone n de MIC /L */
static int cw = 8, ch = 16, win_w, win_h;
static char status1[128], status2[160];
static char arq_ult[128];   /* o arquivo gravando ou gravado ("" = nenhum) */
static unsigned status_cor = COR_APAGADO;

/* ---------- dados ---------- */

static void le_telas(void) {
  int pw = 0, ph = 0;
  amb_w = amb_h = 0;
  n_telas = 0;
  if (k_win_size(&amb_w, &amb_h) != 0 || amb_w <= 0) return;
  if (k_win_primary(&pw, &ph) != 0 || pw <= 0 || pw > amb_w) pw = amb_w;
  if (ph <= 0 || ph > amb_h) ph = amb_h;
  telas[0][0] = 0;
  telas[0][1] = 0;
  telas[0][2] = pw;
  telas[0][3] = ph;
  n_telas = 1;
  if (pw < amb_w) {   /* tela estendida: a segunda fica a direita */
    telas[1][0] = pw;
    telas[1][1] = 0;
    telas[1][2] = amb_w - pw;
    telas[1][3] = amb_h;
    n_telas = 2;
  }
  if (tela_sel >= n_telas) tela_sel = 0;
}

static void le_mics(void) {
  int sel = 0;
  n_mics = audio_microfones(mics, MIC_MAX, &sel);
  mic_sel = sel > 0 && sel <= n_mics ? sel : 0;
}

static void le_janelas(void) {
  n_jans = tela_janelas(jans, MAX_JANELAS);
  if (jan_sel >= n_jans) jan_sel = 0;
}

/* ---------- desenho ---------- */

static void texto(int x, int y, const char* s, unsigned fg, unsigned bg) {
  k_gui_text(x, y, s, (int)strlen(s), fg, bg, 0);
}

static void alvo(int x, int y, int w, int h, int id) {
  if (n_alvos >= MAX_ALVOS) return;
  alvos[n_alvos].x = x;
  alvos[n_alvos].y = y;
  alvos[n_alvos].w = w;
  alvos[n_alvos].h = h;
  alvos[n_alvos].id = id;
  n_alvos++;
}

/* Linha de opcao: fundo realcado se escolhida, bolinha, numero e texto. */
static void opcao(int y, int alt, int sel, int num, const char* nome, const char* info, int id) {
  int x = 16, bx, by, i;
  char n[4];
  unsigned fundo = sel ? COR_SEL : COR_FUNDO;
  k_gui_fill(8, y, win_w - 16, alt, fundo);
  bx = x + 6;
  by = y + alt / 2;
  for (i = -6; i <= 6; i++) {   /* circulo de 13 px */
    int dx = 0;
    while ((dx + 1) * (dx + 1) + i * i <= 40) dx++;
    k_gui_fill(bx - dx, by + i, 2 * dx + 1, 1, sel ? COR_VERM : COR_APAGADO);
    if (!sel && i > -5 && i < 5) {
      int di = 0;
      while ((di + 1) * (di + 1) + i * i <= 20) di++;
      k_gui_fill(bx - di, by + i, 2 * di + 1, 1, fundo);
    }
  }
  sprintf(n, "%d", num);
  texto(x + 22, y + (alt - ch) / 2, n, COR_APAGADO, fundo);
  texto(x + 22 + 3 * cw, y + (alt - ch) / 2, nome, COR_TEXTO, fundo);
  if (info) texto(x + 22 + 22 * cw, y + (alt - ch) / 2, info, COR_APAGADO, fundo);
  alvo(8, y, win_w - 16, alt, id);
}

static void caixa(int x, int y, int marcada, const char* nome, unsigned bg, int id) {
  int s = ch - 2;
  k_gui_fill(x, y + 1, s, s, COR_APAGADO);
  k_gui_fill(x + 2, y + 3, s - 4, s - 4, marcada ? COR_VERM : bg);
  texto(x + s + 8, y, nome, COR_TEXTO, bg);
  alvo(x, y, s + 8 + (int)strlen(nome) * cw, ch + 2, id);
}

static void desenha(void) {
  int y, alt, i, x;
  char info[96];
  int gravando = grava_ativa();
  k_gui_size(&win_w, &win_h);
  k_gui_font(&cw, &ch);
  alt = ch + 14;
  n_alvos = 0;
  k_gui_fill(0, 0, win_w, win_h, COR_FUNDO);
  texto(16, 14, "O que gravar", COR_APAGADO, COR_FUNDO);
  y = 14 + ch + 10;

  for (i = 0; i < n_telas; i++) {
    char nome[16];
    sprintf(nome, "Tela %d", i + 1);
    sprintf(info, "%d x %d", telas[i][2], telas[i][3]);
    opcao(y, alt, modo == MODO_TELA && tela_sel == i, i + 1, nome, info, A_TELA + i);
    y += alt + 4;
  }

  /* janela: < titulo > */
  if (n_jans > 0)
    sprintf(info, "<  %.28s (%d x %d)  >", jans[jan_sel].titulo, jans[jan_sel].w, jans[jan_sel].h);
  else
    strcpy(info, "(nenhuma janela do WIN aberta)");
  opcao(y, alt, modo == MODO_JANELA, n_telas + 1, "Janela", info, A_JANELA);
  if (n_jans > 0) {   /* as setas: os 3 primeiros e os 3 ultimos caracteres do info */
    x = 16 + 22 + 22 * cw;
    alvo(x - 4, y, 3 * cw + 8, alt, A_JAN_ANT);
    alvo(x + ((int)strlen(info) - 3) * cw - 4, y, 3 * cw + 8, alt, A_JAN_PROX);
  }
  y += alt + 4;

  sprintf(info, "%d x %d", amb_w, amb_h);
  opcao(y, alt, modo == MODO_AMBIENTE, n_telas + 2, "Ambiente completo", info, A_AMBIENTE);
  y += alt + 4;

  opcao(y, alt, modo == MODO_TEXTO, n_telas + 3, "Ambiente texto", 0, A_TEXTO);
  x = 16 + 22 + 22 * cw;
  for (i = 1; i <= 6; i++) {   /* [F1]..[F6] */
    char f[4];
    int bw = 4 * cw, sel = modo == MODO_TEXTO && vt_sel == i;
    unsigned fundo = sel ? COR_VERM : COR_BOTAO;
    sprintf(f, "F%d", i);
    k_gui_fill(x, y + 5, bw, alt - 10, fundo);
    texto(x + cw, y + (alt - ch) / 2, f, COR_TEXTO, fundo);
    alvo(x, y, bw, alt, A_TEXTO + i);
    x += bw + 6;
  }
  y += alt + 14;

  /* Microfone  <  nome  >   (independe do som do PC: com os dois, saem juntos) */
  texto(24, y + 3, "Microfone", COR_TEXTO, COR_FUNDO);
  {
    int mx = 24 + 12 * cw, mw = 40 * cw, mh = ch + 6, lw;
    int ativo = mic_sel > 0;
    const char* nome = mic_sel > 0 ? mics[mic_sel - 1]
                       : n_mics ? (som_pc ? "Nenhum (so o som do PC)" : "Nenhum (sem som)") : "Nenhum (sem microfone USB)";
    char m[48];
    unsigned fundo = ativo ? COR_SEL : COR_BOTAO;
    k_gui_fill(mx, y, mw, mh, fundo);
    texto(mx + cw, y + 3, "<", COR_APAGADO, fundo);
    texto(mx + mw - 2 * cw, y + 3, ">", COR_APAGADO, fundo);
    sprintf(m, "%.34s", nome);
    lw = (int)strlen(m) * cw;
    texto(mx + (mw - lw) / 2, y + 3, m, ativo ? COR_TEXTO : COR_APAGADO, fundo);
    alvo(mx, y, mw, mh, A_MIC);
    alvo(mx, y, 4 * cw, mh, A_MIC_ANT);
    alvo(mx + mw - 4 * cw, y, 4 * cw, mh, A_MIC_PROX);
  }
  y += ch + 16;
  caixa(24, y, som_pc, "Som do PC (o que esta tocando)", COR_FUNDO, A_SOMPC);
  y += ch + 6;
  caixa(24, y, seta, "Cursor do mouse", COR_FUNDO, A_SETA);
  y += ch + 6;
  caixa(24, y, metade, "Metade do tamanho", COR_FUNDO, A_METADE);
  if (grava_tem_mkv()) caixa(24 + 26 * cw, y, em_mkv, "MKV (arquivo pequeno)", COR_FUNDO, A_MKV);
  y += ch + 22;

  /* REC / PARAR */
  {
    int bw = 12 * cw, bh = alt + 8, bx = 16, cx, cy, r;
    k_gui_fill(bx, y, bw, bh, gravando ? COR_VERM : COR_BOTAO);
    cx = bx + 16;
    cy = y + bh / 2;
    if (gravando) {
      k_gui_fill(cx - 6, cy - 6, 12, 12, COR_TEXTO);   /* quadrado: parar */
    } else {
      for (r = -7; r <= 7; r++) {
        int dx = 0;
        while ((dx + 1) * (dx + 1) + r * r <= 52) dx++;
        k_gui_fill(cx - dx, cy + r, 2 * dx + 1, 1, COR_VERM);
      }
    }
    texto(cx + 16, y + (bh - ch) / 2, gravando ? "PARAR" : "REC", COR_TEXTO, gravando ? COR_VERM : COR_BOTAO);
    alvo(bx, y, bw, bh, A_REC);
    texto(bx + bw + 16, y + 2, status1, status_cor, COR_FUNDO);
    x = bx + bw + 16;
    if (arq_ult[0]) {   /* o arquivo, [Abrir pasta] e o resto */
      char mostra[128];
      int cabe = (win_w - x - 8) / cw - 14, n = (int)strlen(arq_ult), aw = 13 * cw;
      if (cabe < 12) cabe = 12;
      if (n > cabe) sprintf(mostra, "...%s", arq_ult + n - (cabe - 3));
      else strcpy(mostra, arq_ult);
      texto(x, y + ch + 6, mostra, COR_TEXTO, COR_FUNDO);
      x += ((int)strlen(mostra) + 1) * cw;
      k_gui_fill(x, y + ch + 3, aw, ch + 6, COR_BOTAO);
      texto(x + cw, y + ch + 6, "Abrir pasta", COR_TEXTO, COR_BOTAO);
      alvo(x, y + ch + 3, aw, ch + 6, A_ABRIR);
      x += aw + cw;
    }
    texto(x, y + ch + 6, status2, COR_APAGADO, COR_FUNDO);
  }
  k_gui_present();
}

/* ---------- acoes ---------- */

/* EXPLORER na pasta do arquivo, com ele marcado (EXPLORER arquivo). */
static void abre_pasta(void) {
  static int (*k_wla)(const char*, const char*);   /* k_: argumentos em registrador */
  static const char* const exes[] = { "D:\\EXPLORER.EXE", "Z:\\EXPLORER.EXE", "U:\\EXPLORER.EXE" };
  int i;
  if (!arq_ult[0]) return;
  if (!k_wla) k_wla = (int (*)(const char*, const char*))k_dl_sym(0, "k_win_launch_arg", 0);
  for (i = 0; i < 3; i++)
    if (k_fsize(exes[i]) > 0) break;
  if (!k_wla || i == 3) {
    strcpy(status1, "Sem o EXPLORER.EXE");
    status_cor = COR_VERM;
    return;
  }
  if (k_wla(exes[i], arq_ult) != 0) {   /* o WIN tem outro pedido na frente */
    strcpy(status1, "O WIN esta ocupado: clique de novo");
    status_cor = COR_VERM;
  }
}

static void mostra_status(void) {
  unsigned ms = grava_ms(), s = ms / 1000;
  sprintf(status1, "Gravando  %02u:%02u   %u quadros   %u KB%s", s / 60, s % 60, grava_quadros(),
          grava_kb(), grava_com_som() ? "   com som" : "");
  status_cor = COR_VERM;
}

static void comeca(void) {
  grava_cfg c;
  memset(&c, 0, sizeof(c));
  c.som_pc = som_pc;
  c.som_mic = mic_sel > 0;
  c.mic = mic_sel;
  c.escala = metade ? 50 : 100;
  c.avi = !em_mkv;
  c.seta = seta;
  if (modo == MODO_TELA && n_telas > 0) {
    c.origem = ORIGEM_TELA;
    c.x = telas[tela_sel][0];
    c.y = telas[tela_sel][1];
    c.w = telas[tela_sel][2];
    c.h = telas[tela_sel][3];
  } else if (modo == MODO_AMBIENTE) {
    c.origem = ORIGEM_TELA;
    c.w = amb_w;
    c.h = amb_h;
  } else if (modo == MODO_JANELA) {
    if (n_jans <= 0) {
      strcpy(status1, "Nenhuma janela para gravar");
      status_cor = COR_VERM;
      return;
    }
    c.origem = ORIGEM_JANELA;
    strncpy(c.janela, jans[jan_sel].titulo, sizeof(c.janela) - 1);
    c.x = jans[jan_sel].x;
    c.y = jans[jan_sel].y;
    c.w = jans[jan_sel].w;
    c.h = jans[jan_sel].h;
  } else {
    c.origem = ORIGEM_TEXTO;
    c.vt = vt_sel;
    c.escala = 100;   /* 640x400: ja e pequena */
  }
  if (grava_inicia(&c)) {
    sprintf(status1, "Nao gravou: %.90s", grava_erro());
    status_cor = COR_VERM;
    status2[0] = 0;
    arq_ult[0] = 0;
    return;
  }
  mostra_status();
  strncpy(arq_ult, grava_atual()->arquivo, sizeof(arq_ult) - 1);
  arq_ult[sizeof(arq_ult) - 1] = 0;
  sprintf(status2, "%d x %d  %.60s", grava_atual()->vw, grava_atual()->vh, grava_atual()->aviso);
}

static void para(void) {
  char arq[128];
  unsigned s = grava_ms() / 1000, kb;
  strcpy(arq, grava_atual()->arquivo);
  if (grava_para()) {
    sprintf(status1, "Erro ao fechar: %.90s", grava_erro());
    status_cor = COR_VERM;
    return;
  }
  kb = grava_kb();
  sprintf(status1, "Gravado: %02u:%02u, %u KB", s / 60, s % 60, kb);
  strcpy(arq_ult, arq);
  status2[0] = 0;
  status_cor = COR_TEXTO;
}

static void alterna(void) {
  if (grava_ativa()) para();
  else comeca();
}

static void escolhe(int id) {
  if (id == A_ABRIR) {   /* tambem gravando: o arquivo ja existe */
    abre_pasta();
    return;
  }
  if (grava_ativa() && id != A_REC) return;   /* gravando: so o PARAR */
  if (id >= A_TELA && id < A_TELA + MAX_TELAS) {
    modo = MODO_TELA;
    tela_sel = id - A_TELA;
  } else if (id == A_JANELA || id == A_JAN_ANT || id == A_JAN_PROX) {
    if (modo != MODO_JANELA) le_janelas();
    modo = MODO_JANELA;
    if (n_jans > 0 && id == A_JAN_ANT) jan_sel = (jan_sel + n_jans - 1) % n_jans;
    if (n_jans > 0 && id == A_JAN_PROX) jan_sel = (jan_sel + 1) % n_jans;
  } else if (id == A_AMBIENTE) {
    modo = MODO_AMBIENTE;
  } else if (id >= A_TEXTO && id <= A_TEXTO + 6) {
    modo = MODO_TEXTO;
    if (id > A_TEXTO) vt_sel = id - A_TEXTO;
  } else if (id == A_MIC || id == A_MIC_PROX) {
    mic_sel = (mic_sel + 1) % (n_mics + 1);   /* Nenhum, 1, 2, ..., Nenhum */
  } else if (id == A_MIC_ANT) {
    mic_sel = (mic_sel + n_mics) % (n_mics + 1);
  } else if (id == A_SOMPC) {
    som_pc = !som_pc;
  } else if (id == A_SETA) {
    seta = !seta;
  } else if (id == A_METADE) {
    metade = !metade;
  } else if (id == A_MKV) {
    em_mkv = !em_mkv;
  } else if (id == A_REC) {
    alterna();
  }
}

/* O alvo mais especifico: as setas e os F1..F6 vem depois da linha deles. */
static int alvo_em(int x, int y) {
  int i, id = -1;
  for (i = 0; i < n_alvos; i++)
    if (x >= alvos[i].x && x < alvos[i].x + alvos[i].w && y >= alvos[i].y && y < alvos[i].y + alvos[i].h)
      id = alvos[i].id;
  return id;
}

int controle(void) {
  int ev[4], t, sair = 0;
  unsigned ult = 0;
  if (k_gui_open_pct("Gravador de tela", 30, 40) != 0) {
    printf("RECVID: abra pelo WIN (Explorer ou Command)\n");
    return 1;
  }
  le_telas();
  le_janelas();
  le_mics();
  strcpy(status1, "Pronto");
  desenha();
  while (!sair) {
    t = k_gui_event(ev, grava_ativa() ? 1 : 100);
    if (t == EV_CLOSE || t < 0) break;
    if (t == EV_KEY) {
      int k = ev[3];
      if (k == 27) sair = 1;
      else if (k == ' ' || k == '\r' || k == '\n') alterna();
      else if (!grava_ativa() && (k == 'm' || k == 'M')) escolhe(A_MIC);
      else if (!grava_ativa() && (k == 'p' || k == 'P')) escolhe(A_SOMPC);
      else if (!grava_ativa() && (k == 'c' || k == 'C')) escolhe(A_SETA);
      else if (!grava_ativa() && grava_tem_mkv() && (k == 'k' || k == 'K')) escolhe(A_MKV);
      else if (!grava_ativa() && k >= '1' && k <= '0' + n_telas + 3) {
        int n = k - '1';
        if (n < n_telas) escolhe(A_TELA + n);
        else if (n == n_telas) escolhe(A_JANELA);
        else if (n == n_telas + 1) escolhe(A_AMBIENTE);
        else escolhe(A_TEXTO);
      }
      desenha();
    } else if (t == EV_DOWN) {
      int id = alvo_em(ev[1], ev[2]);
      if (id >= 0) escolhe(id);
      desenha();
    }
    if (grava_ativa()) {
      int r = grava_passo();
      if (r != 0) {
        if (r < 0) {
          char e[160];
          strcpy(e, grava_erro());
          para();
          sprintf(status1, "Parou: %.100s", e);
          status_cor = COR_VERM;
        } else {
          para();
        }
        desenha();
      } else if (k_ms() - ult >= 500) {
        ult = k_ms();
        mostra_status();
        desenha();
      }
    }
  }
  if (grava_ativa()) para();
  k_gui_close();
  return 0;
}
