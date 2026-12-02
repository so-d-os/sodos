/* ui.c - a barra de controle do MPLAY, embaixo do video.
 *
 *   [>/||]  01:23 / 45:06  [=========-----------------]  Vol [=====-] 100%
 *
 * Tudo desenhado com k_gui_fill e k_gui_text (sem DLL de widgets), na thread
 * principal. Clique no botao pausa; na barra de progresso pula (e arrastar
 * vai acompanhando); na barra de volume muda o volume.
 * Mensagens curtas ("Volume 80%", "Pausado") aparecem por cima do video. */
#include <stdio.h>
#include <string.h>
#include <so.h>
#include "player.h"

#define COR_FUNDO   0x1E1E1E
#define COR_TEXTO   0xE8E8E8
#define COR_APAGADO 0x8A8A8A
#define COR_TRILHO  0x3C3C3C
#define COR_LARANJA 0xFF8800   /* a cor do cone */

#define BTN_X 10
#define BTN_W 34
#define VOL_W 90

/* geometria calculada a cada desenho (os cliques usam a mesma) */
static int prog_x, prog_w, vol_x, barra_y;

void ui_tempo(char* out, double s) {
  int t = s < 0 ? 0 : (int)s;
  if (t >= 3600) sprintf(out, "%d:%02d:%02d", t / 3600, t / 60 % 60, t % 60);
  else sprintf(out, "%02d:%02d", t / 60, t % 60);
}

void ui_msg(tela_ui* u, const char* s) {
  snprintf(u->msg, sizeof(u->msg), "%s", s);
  u->msg_ate = k_ms() + 1500;
}

static void texto(int x, int y, const char* s, unsigned fg, unsigned bg) {
  k_gui_text(x, y, s, (int)strlen(s), fg, bg, 0);
}

void ui_desenha(player* p, tela_ui* u) {
  int cw = 8, ch = 16, y0 = u->h - BARRA_H, ty, x, tw;
  char t1[16], t2[16], linha[48];
  double pos = relogio(p), dur = p->duracao;
  k_gui_font(&cw, &ch);
  if (pos < 0) pos = 0;
  if (dur > 0 && pos > dur) pos = dur;

  k_gui_fill(0, y0, u->w, BARRA_H, COR_FUNDO);
  ty = y0 + (BARRA_H - ch) / 2;
  barra_y = y0 + BARRA_H / 2;

  /* botao tocar/pausar: triangulo ou duas barras */
  k_gui_fill(BTN_X, y0 + 6, BTN_W, BARRA_H - 12, COR_TRILHO);
  if (p->pausado) {
    int i, cx = BTN_X + 12, cy = y0 + BARRA_H / 2;
    for (i = 0; i < 12; i++) k_gui_fill(cx + i, cy - (12 - i), 1, 2 * (12 - i), COR_TEXTO);
  } else {
    k_gui_fill(BTN_X + 11, y0 + 13, 4, BARRA_H - 26, COR_TEXTO);
    k_gui_fill(BTN_X + 19, y0 + 13, 4, BARRA_H - 26, COR_TEXTO);
  }

  /* tempo */
  ui_tempo(t1, pos);
  if (dur > 0) ui_tempo(t2, dur);
  else strcpy(t2, "--:--");
  snprintf(linha, sizeof(linha), "%s / %s", t1, t2);
  x = BTN_X + BTN_W + 12;
  texto(x, ty, linha, COR_TEXTO, COR_FUNDO);
  tw = (int)strlen(linha) * cw;

  /* volume, na direita */
  snprintf(linha, sizeof(linha), "%3d%%", p->volume);
  vol_x = u->w - 12 - (int)strlen(linha) * cw - 8 - VOL_W;
  texto(vol_x - 4 * cw, ty, "Vol", COR_APAGADO, COR_FUNDO);
  k_gui_fill(vol_x, barra_y - 3, VOL_W, 6, COR_TRILHO);
  k_gui_fill(vol_x, barra_y - 3, VOL_W * (p->volume > 100 ? 100 : p->volume) / 100, 6,
             p->som_ok ? COR_LARANJA : COR_APAGADO);
  texto(vol_x + VOL_W + 8, ty, linha, COR_TEXTO, COR_FUNDO);

  /* progresso, no meio */
  prog_x = x + tw + 16;
  prog_w = vol_x - 4 * cw - 20 - prog_x;
  if (prog_w > 20) {
    int feito = dur > 0 ? (int)(prog_w * (pos / dur)) : 0;
    k_gui_fill(prog_x, barra_y - 3, prog_w, 6, COR_TRILHO);
    k_gui_fill(prog_x, barra_y - 3, feito, 6, COR_LARANJA);
    k_gui_fill(prog_x + feito - 2, barra_y - 7, 5, 14, COR_TEXTO);
  }

  /* mensagem por cima do video. Quando ela vence, a area volta a ser preta e
   * o ultimo quadro e redesenhado: a parte da mensagem que caiu na tarja
   * (fora do video) nao seria apagada por quadro nenhum. */
  if (u->msg[0]) {
    if ((int)(u->msg_ate - k_ms()) > 0) {
      texto(12, 10, u->msg, COR_TEXTO, 0x000000);
    } else {
      k_gui_fill(12, 10, (int)strlen(u->msg) * cw, ch, 0x000000);
      u->msg[0] = 0;
      if (p->iv >= 0) redesenha_quadro();
    }
  }
}

static double pos_da_barra(player* p, int x) {
  double f = (x - prog_x) / (double)prog_w;
  if (f < 0) f = 0;
  if (f > 1) f = 1;
  return f * p->duracao;
}

int ui_clique(player* p, tela_ui* u, int x, int y) {
  char m[32];
  if (y < u->h - BARRA_H) return 0;   /* no video: main.c decide */
  if (x >= BTN_X && x < BTN_X + BTN_W) {
    alterna_pausa(p);
    return 1;
  }
  if (prog_w > 20 && p->duracao > 0 && x >= prog_x - 4 && x <= prog_x + prog_w + 4) {
    pede_seek(p, pos_da_barra(p, x));
    u->arrastando = 1;
    return 1;
  }
  if (x >= vol_x - 4 && x <= vol_x + VOL_W + 4) {
    int v = (x - vol_x) * 100 / VOL_W;
    audio_volume(p, v < 0 ? 0 : v > 100 ? 100 : v);
    snprintf(m, sizeof(m), "Volume %d%%", p->volume);
    ui_msg(u, m);
    return 1;
  }
  return 1;
}

int ui_arrasta(player* p, tela_ui* u, int x, int y) {
  (void)y;
  if (!u->arrastando || p->duracao <= 0) return 0;
  pede_seek(p, pos_da_barra(p, x));
  return 1;
}
