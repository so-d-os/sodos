/* menu.h - menus do SODOS: barra de menus e menus suspensos (com submenus),
 * no visual do NOTEPAD.EXE (utils/winui.c) e nas cores do tema do sistema.
 *
 * O modulo nao desenha nem guarda itens por conta propria: quem usa da
 *   - um desenhista (struct mn_gfx): preencher retangulo, medir e desenhar texto
 *   - uma fonte de itens (struct mn_src): os itens de um menu (handle opaco),
 *     o submenu de um item e o aviso de "vai abrir" (WM_INITMENUPOPUP)
 * e guarda um struct mn_state. Sem estado global: serve a varios processos
 * (o WINE.DLL e compartilhado) e a varias janelas.
 *
 * Texto em UTF-16 (mn_wch): "&Abrir\tCtrl+O" = rotulo "Abrir" com o atalho
 * de teclado A e "Ctrl+O" alinhado a direita. Cores em 0xRRGGBB.
 *
 * Uso tipico:
 *   barra:     mn_bar_draw(...) no desenho da janela; clique na barra ->
 *              mn_bar_down(...)
 *   suspenso:  mn_popup(...) (menu de contexto)
 *   aberto:    eventos do rato -> mn_mouse, teclas -> mn_key; o retorno diz
 *              se redesenha, se fechou ou qual item foi escolhido; no desenho
 *              da tela, mn_draw por cima de tudo
 */
#ifndef SODOS_MENU_H
#define SODOS_MENU_H

#include <so.h> /* k_ui_theme_t */

typedef unsigned short mn_wch;

/* item, como a fonte o descreve */
#define MN_SEP 0x01   /* separador */
#define MN_DIS 0x02   /* desabilitado (cinza) */
#define MN_CHECK 0x04 /* marcado (visto) */
#define MN_RADIO 0x08 /* marcado como opcao (bolinha) */
#define MN_SUB 0x10   /* abre submenu */
#define MN_NOTEXT 0x20 /* desenhado pelo programa (owner-draw/bitmap): espaco vazio */
struct mn_item {
  const mn_wch* text;
  int flags;
};

struct mn_pal {
  unsigned bar_bg, bar_line, text, dis;
  unsigned mb_hot, mb_hotb, mb_open, mb_openb; /* item da barra */
  unsigned pop_bg, pop_b, pop_hot, pop_sep, shadow;
  int dark;
};
/* paleta do tema atual (Configuracoes > Temas): Classico = Windows 10 claro.
 * mn_pal_theme converte o que o k_ui_theme devolveu (quem nao chama o kernel
 * direto, como o WINE de 32 bits, compila com -DMN_NO_KERNEL e usa so ela). */
void mn_pal_theme(struct mn_pal* p, const k_ui_theme_t* t);
#ifndef MN_NO_KERNEL
void mn_pal_get(struct mn_pal* p);
#endif

struct mn_gfx {
  void* ctx;
  void (*fill)(void* ctx, int x, int y, int w, int h, unsigned rgb);
  int (*text_w)(void* ctx, const mn_wch* s, int n);
  void (*text)(void* ctx, int x, int y, const mn_wch* s, int n, unsigned rgb); /* y = topo da linha */
  int line_h;                                                                    /* altura da linha */
};

#define MN_MAXIT 128 /* itens lidos de um menu */
struct mn_src {
  void* ctx;
  int (*items)(void* ctx, void* menu, struct mn_item* out, int max);
  void* (*sub)(void* ctx, void* menu, int i);
  void (*opening)(void* ctx, void* menu, int index); /* antes de medir (pode mudar os itens); pode ser 0 */
};

#define MN_LEVELS 6
struct mn_level {
  void* menu;
  int x, y, w, h, hot;
};
struct mn_state {
  int n;               /* niveis abertos (0 = fechado) */
  struct mn_level lv[MN_LEVELS];
  int bar;             /* aberto pela barra */
  void* bar_menu;
  int bar_x, bar_y, bar_w, bar_sel;
  int scr_w, scr_h;    /* area onde os suspensos cabem */
  int armed, ox, oy;   /* o botao que abriu ainda nao conta como escolha */
  void* chosen_menu;   /* MN_CHOSEN: o item escolhido */
  int chosen;
};

/* retorno de mn_mouse, mn_key, mn_bar_down */
#define MN_NONE 0   /* nada mudou (evento consumido se o menu estava aberto) */
#define MN_REDRAW 1 /* redesenhar */
#define MN_CLOSED 2 /* fechou sem escolha */
#define MN_CHOSEN 3 /* escolha em st->chosen_menu / st->chosen; o menu fechou */

/* eventos do rato */
#define MN_MOVE 0
#define MN_DOWN 1
#define MN_UP 2

/* teclas */
#define MN_K_ESC 27
#define MN_K_ENTER 13
#define MN_K_UP 0x101
#define MN_K_DOWN 0x102
#define MN_K_LEFT 0x103
#define MN_K_RIGHT 0x104

/* ---- barra ---- */
int mn_bar_h(const struct mn_gfx* g);
/* desenha a barra em (x, y, w); realca o item aberto se st esta aberto nela */
void mn_bar_draw(const struct mn_gfx* g, const struct mn_pal* p, const struct mn_src* src, void* menu, int x, int y,
                 int w, const struct mn_state* st);
/* item da barra em x (-1 = nenhum) */
int mn_bar_hit(const struct mn_gfx* g, const struct mn_src* src, void* menu, int x0, int x);
/* clique na barra em (x, y): abre o item (ou escolhe, se ele nao tem submenu) */
int mn_bar_down(struct mn_state* st, const struct mn_gfx* g, const struct mn_src* src, void* menu, int bx, int by,
                int bw, int x, int y, int scr_w, int scr_h);
/* abre o item i da barra (teclado: F10, setas); hot_first marca o 1o item */
int mn_bar_open(struct mn_state* st, const struct mn_gfx* g, const struct mn_src* src, void* menu, int bx, int by,
                int bw, int i, int hot_first, int scr_w, int scr_h);

/* ---- suspenso solto (menu de contexto) em (x, y) ---- */
void mn_popup(struct mn_state* st, const struct mn_gfx* g, const struct mn_src* src, void* menu, int x, int y,
              int scr_w, int scr_h);

/* ---- com o menu aberto ---- */
int mn_mouse(struct mn_state* st, const struct mn_gfx* g, const struct mn_src* src, int ev, int x, int y);
int mn_key(struct mn_state* st, const struct mn_gfx* g, const struct mn_src* src, int key);
void mn_draw(const struct mn_state* st, const struct mn_gfx* g, const struct mn_pal* p, const struct mn_src* src);
void mn_close(struct mn_state* st);
/* (x, y) cai num suspenso aberto? */
int mn_inside(const struct mn_state* st, int x, int y);

/* ---- utilidades ---- */
/* rotulo sem '&' e sem o atalho; *accel = texto depois do '\t' (ou 0);
 * *mnem = letra depois do '&' (ou 0). Devolve o tamanho do rotulo. */
int mn_label(const mn_wch* s, mn_wch* out, int max, const mn_wch** accel, int* mnem);

#endif
