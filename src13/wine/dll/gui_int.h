/*
 * gui_int.h - Janelas, GDI e controles do WINE.DLL (user.c, gdi.c, ctl.c,
 * dlg.c, text.c).
 *
 * Cada processo Windows tem UMA janela no WIN (o "canvas"). Dentro dela o
 * WINE.DLL compoe as janelas de topo do programa: a primeira que aparece
 * ocupa o canvas sem moldura (a moldura e o titulo sao os do WIN); as outras
 * (MessageBox, um segundo dialogo) sao desenhadas por cima, centralizadas,
 * com moldura e barra de titulo proprias. Cada janela de topo tem uma
 * superficie RGBA do tamanho da area cliente; as filhas (controles) desenham
 * nela, no proprio retangulo.
 */
#pragma once
#include "wine_int.h"

/* ---------- mensagens ---------- */
#define WM_CREATE 0x0001
#define WM_DESTROY 0x0002
#define WM_MOVE 0x0003
#define WM_SIZE 0x0005
#define WM_ACTIVATE 0x0006
#define WM_SETFOCUS 0x0007
#define WM_KILLFOCUS 0x0008
#define WM_ENABLE 0x000A
#define WM_SETREDRAW 0x000B
#define WM_SETTEXT 0x000C
#define WM_GETTEXT 0x000D
#define WM_GETTEXTLENGTH 0x000E
#define WM_PAINT 0x000F
#define WM_CLOSE 0x0010
#define WM_QUIT 0x0012
#define WM_ERASEBKGND 0x0014
#define WM_SHOWWINDOW 0x0018
#define WM_SETCURSOR 0x0020
#define WM_GETMINMAXINFO 0x0024
#define WM_NEXTDLGCTL 0x0028
#define WM_DRAWITEM 0x002B
#define WM_SETFONT 0x0030
#define WM_GETFONT 0x0031
#define WM_WINDOWPOSCHANGED 0x0047
#define WM_NOTIFY 0x004E
#define WM_NCCREATE 0x0081
#define WM_NCDESTROY 0x0082
#define WM_GETDLGCODE 0x0087
#define WM_KEYDOWN 0x0100
#define WM_KEYUP 0x0101
#define WM_CHAR 0x0102
#define WM_SYSKEYDOWN 0x0104
#define WM_INITDIALOG 0x0110
#define WM_COMMAND 0x0111
#define WM_SYSCOMMAND 0x0112
#define WM_TIMER 0x0113
#define WM_HSCROLL 0x0114
#define WM_VSCROLL 0x0115
#define WM_CTLCOLOREDIT 0x0133
#define WM_CTLCOLORLISTBOX 0x0134
#define WM_CTLCOLORBTN 0x0135
#define WM_CTLCOLORDLG 0x0136
#define WM_CTLCOLORSTATIC 0x0138
#define WM_MOUSEMOVE 0x0200
#define WM_LBUTTONDOWN 0x0201
#define WM_LBUTTONUP 0x0202
#define WM_LBUTTONDBLCLK 0x0203
#define WM_RBUTTONDOWN 0x0204
#define WM_RBUTTONUP 0x0205
#define WM_MOUSEWHEEL 0x020A
#define WM_USER 0x0400

#define BN_CLICKED 0
#define EN_CHANGE 0x0300
#define LBN_SELCHANGE 1
#define CBN_SELCHANGE 1

/* estilos */
#define WS_POPUP 0x80000000u
#define WS_CHILD 0x40000000u
#define WS_VISIBLE 0x10000000u
#define WS_DISABLED 0x08000000u
#define WS_CAPTION 0x00C00000u
#define WS_BORDER 0x00800000u
#define WS_VSCROLL 0x00200000u
#define WS_GROUP 0x00020000u
#define WS_TABSTOP 0x00010000u

typedef intptr_t (WINAPI * wndproc_fn)(HANDLE, DWORD, uintptr_t, intptr_t);

struct rect {
  int32_t left, top, right, bottom;
};
struct point {
  int32_t x, y;
};
struct msg {
  HANDLE hwnd;
  DWORD message;
  uintptr_t wparam;
  intptr_t lparam;
  DWORD time;
  struct point pt;
#ifndef __i386__
  DWORD priv; /* lPrivate: o x64 tem 48 bytes de qualquer jeito */
#endif
  /* No i386 o MSG tem 28 bytes (o Windows nao grava lPrivate). Com ele eram
   * 32: o PeekMessage apagava a palavra depois do TMsg do Delphi, que no
   * TApplication.ProcessMessages e o Self (IBOConsole: AV em [0+0xDA]). */
};

/* ---------- superficies e GDI ---------- */
/* Pixels de 32 bits: rgba = R,G,B,A (janelas); senao B,G,R,A (DIB do Windows). */
struct surf {
  uint8_t* px;
  int w, h;
  int rgba;
  int bottom_up;
  int foreign;   /* px e de uma secao (CreateDIBSection com hSection): nao solta */
};

#define DC_MAGIC 0x43445757u  /* "WWDC" */
#define GDI_MAGIC 0x44475757u /* "WWGD" */
enum { G_BRUSH = 1, G_PEN, G_BITMAP, G_FONT, G_RGN };
struct wgdi {
  DWORD magic;
  int kind;
  DWORD color;      /* COLORREF 0x00BBGGRR */
  int null;         /* NULL_BRUSH / NULL_PEN */
  int stock;
  int bold;         /* fonte */
  int height;       /* fonte: altura pedida (px) */
  int cell;         /* fonte: lfHeight > 0 (altura da celula, nao do em) */
  wchar16 face[32]; /* fonte: lfFaceName pedido (o GetObject devolve; o Chromium le o system-ui por ai) */
  struct surf s;    /* bitmap */
  void* sec;        /* DIB sobre secao: referencia (map.c), solta no DeleteObject */
  int isdib;        /* CreateDIBSection: GetObject devolve DIBSECTION */
  struct dibsh* dsh; /* DIB de 1/4/8/16/24 bits: os bits do programa (gdi.c) */
  int rl, rt, rr, rb; /* regiao (so retangulo: o que o Chromium/Skia usa) */
  int mono;         /* bitmap de 1 bit (CreateBitmap): o BitBlt converte cor <-> mono como o Windows */
};

struct wwin;
struct wdc {
  DWORD magic;
  struct wwin* win;       /* DC de janela (0 = de memoria) */
  struct wgdi* bitmap;    /* DC de memoria */
  struct wgdi* brush;
  struct wgdi* pen;
  struct wgdi* font;
  DWORD text_color, bk_color;
  int bk_mode;            /* 1 TRANSPARENT, 2 OPAQUE */
  int painting;
  int ox, oy;             /* origem (0,0 do cliente) na superficie */
  struct rect clip;       /* em coordenadas da superficie */
  int cur_x, cur_y;       /* MoveToEx */
  int worg_x, worg_y;     /* SetWindowOrgEx: ja descontada em ox/oy */
  int vorg_x, vorg_y;     /* SetViewportOrgEx: idem */
  int rop2;               /* SetROP2 (guardado, desenho sempre R2_COPYPEN) */
  DWORD align;
  struct wgui* xgui;      /* GetDC de janela de outro processo: gui do dono */
  struct wdc* saved;      /* SaveDC: pilha de copias (a do topo primeiro) */
  int nsaved;
  int memdc;              /* CreateCompatibleDC (o GetDC(0) e o CreateDC sao da tela) */
};
void dc_saved_free(struct wdc* d); /* gdi.c: solta a pilha do SaveDC */

/* ---------- janelas ---------- */
#define WIN_MAGIC 0x4E495757u /* "WWIN" */

/* classes embutidas (controles do Windows) */
enum { CK_APP = 0, CK_BUTTON, CK_STATIC, CK_EDIT, CK_LISTBOX, CK_COMBO, CK_PROGRESS, CK_DIALOG, CK_LINK,
       CK_LISTVIEW, CK_TOOLBAR, CK_STATUS, CK_REBAR, CK_TAB, CK_TREEVIEW, CK_OTHER };

struct wclass {
  struct wclass* next;
  wchar16* name;
  wndproc_fn proc;
  struct wgdi* bg;        /* hbrBackground (0 = nada) */
  uintptr_t bg_sys;       /* (HBRUSH)(COLOR_x + 1) */
  int extra;              /* cbWndExtra */
  int kind;
  uint16_t atom;          /* devolvido pelo RegisterClass (MAKEINTATOM) */
  HANDLE menu_inst;       /* lpszMenuName (recurso do modulo menu_inst) */
  wchar16* menu_name;
  int sub;                /* registrada pelo programa com o wndproc de um controle
                           * embutido (subclasse: TButton do Delphi sobre Button);
                           * kind e o do controle, mas o proc e do programa */
  uint32_t style;         /* CS_*: CS_DBLCLKS decide o WM_LBUTTONDBLCLK */
  HANDLE cursor;          /* hCursor: o DefWindowProc poe no WM_SETCURSOR */
};

#define WEXTRA 128

struct wwin {
  DWORD magic;
  struct wwin* next;      /* lista de todas */
  struct wwin* parent;    /* 0 = de topo */
  struct wwin* owner;     /* de topo: dona (dialogo modal, MessageBox) */
  struct wwin* child;     /* primeira filha (ordem de criacao = de tras para frente) */
  struct wwin* sibling;
  struct wclass* cls;
  wndproc_fn proc;
  DWORD style, exstyle;
  uintptr_t id;
  int x, y, w, h;         /* filha: no cliente da mae; de topo: tamanho do cliente */
  int visible, enabled, destroyed;
  wchar16* text;
  intptr_t userdata;
  uint8_t extra[WEXTRA];  /* cbWndExtra; nos dialogos DWLP_* */
  uintptr_t thread;       /* TEB de quem criou */
  DWORD tid, pid;         /* de quem criou (GetWindowThreadProcessId) */
  struct wdc dc;
  struct wgdi* font;
  /* de topo */
  struct surf s;
  int dirty;              /* precisa repintar a arvore */
  int z;                  /* ordem no canvas */
  int cx, cy;             /* posicao do cliente no canvas */
  int framed;             /* desenhada com moldura propria */
  int layered;            /* WS_EX_LAYERED: superficie com alfa pre-multiplicado (UpdateLayeredWindow) */
  int ask_w, ask_h;       /* tamanho que o programa pediu (a principal fica no da janela do WIN) */
  struct wwin* focus;     /* filha com o foco */
  /* dialogo */
  int dlg_end;
  intptr_t dlg_result;
  int modal;
  /* controles */
  int check, pressed, hot;
  int64_t pmin, pmax, ppos;     /* progresso */
  int sel_a, sel_b;             /* edit */
  int scroll;                   /* edit/list: primeira linha */
  wchar16** items;              /* list/combo */
  intptr_t* item_data;
  int nitems, cap_items, cur;
  struct wgdi* image;           /* static SS_BITMAP */
  uintptr_t res_id;             /* titulo dado como ordinal (id de recurso) */
  int limit;
  /* janela de topo que nao tem janela do WIN propria (pop-up, dialogo): a
   * janela a mais do WIN (wgui.xtra) onde ela aparece; 0 = a principal */
  struct wwin* xhost;
  int mb;                       /* de topo: altura da barra de menus (0 = sem), acima do cliente */
};

/* ---------- estado por processo ---------- */
struct wtimer {
  struct wtimer* next;
  struct wwin* win;
  uintptr_t id;
  DWORD period;
  uint64_t due;
  void* proc;
  uintptr_t thread;
};

struct sentmsg {
  struct sentmsg* next;
  struct wwin* w;
  DWORD m;
  uintptr_t wp;
  intptr_t lp;
  intptr_t result;
  volatile int done;
  volatile int taken; /* a thread da janela ja tirou da fila e esta atendendo */
};

#define MSGQ 512
struct qmsg {
  struct msg m;
  uintptr_t thread;       /* mensagem de thread (hwnd 0) */
};

struct wgui {
  struct wclass* classes;
  struct wwin* wins;
  struct wtimer* timers;
  struct sentmsg* sent;
  struct qmsg q[MSGQ];
  int qhead, qn;
  int quit_code;
  uintptr_t quit_thread;
  int quit_posted;
  int zseq;
  /* canvas: a janela do WIN */
  struct surf canvas;
  int canvas_open;
  struct wwin* canvas_main;   /* desenhada sem moldura em (0,0) */
  int canvas_dirty;
  uint64_t present_at;
  uint32_t present_cost;
  int present_pending;
  volatile int presenting;    /* present_now em andamento (uma thread por vez) */
  volatile int req, req_done;
  int req_rc, req_w, req_h;
  int req_estilo;             /* GUI_EST_* da janela pedida (k_gui_win_open_ex) */
  char req_title[96];
  /* entrada */
  struct wwin* capture;
  int capture_expl;            /* 1 = pedida pelo programa (SetCapture); 0 = a do botao apertado */
  struct wwin* active;
  int mouse_down;
  volatile uintptr_t pump_owner; /* thread que esta tirando eventos do WIN (pump_events) */
  int pump_depth;
  uint64_t pump_since;
  struct wgdi stock[21]; /* 0..19 do GetStockObject (18 DC_BRUSH, 19 DC_PEN); 20 = bitmap padrao do DC de memoria */
  struct wgdi sysbrush[31];
  /* bandeja (Shell_NotifyIconW, so com SET BANDEJA=1): id no kernel = indice + 1 */
  struct wtray {
    int used, version, has_guid;
    struct wwin* w;
    uint32_t uid, cbmsg;
    uint8_t guid[16];
  } tray[8];
  int tray_n;
  uint64_t tray_next;   /* proxima busca de cliques (k_tray BJ_EVENTO) */
  uint64_t tray_at;     /* hora do ultimo clique na bandeja */
  int tray_cx, tray_cy; /* onde foi (tela do WIN) */
  /* menu da bandeja: painel sem moldura do WIN no ponto do clique */
  int canvas_panel;
  int canvas_transp;    /* o painel e transparente (k_gui_transp): o canvas leva o alfa */
  int scr_dx, scr_dy;   /* canvas (0,0) em coordenadas de tela do programa */
  int req_panel, req_x, req_y;
  /* Janelas a mais do WIN (k_gui_win_*, kernel de 2026-12-03 em diante): cada
   * janela de topo de verdade alem da principal (sem dona, nao pop-up:
   * segunda janela do Chrome, Ctrl+N) ganha a sua, com os pop-ups e dialogos
   * dela por cima. w = 0: vaga livre. */
  struct wxtra {
    struct wwin* volatile w;
    int id;            /* numero da janela no kernel */
    struct surf c;     /* composicao (como o canvas da principal) */
  } xtra[8];
  struct wwin* cur_root; /* janela a mais do ultimo clique/tecla (0 = a principal) */
  int req_id;
  void* menu_ui;         /* menu aberto (uimisc.c, c_compiler/gui/menu.c) */
  void* menu_live;       /* menus vivos deste processo (uimisc.c menu_free) */
  /* entrada crua (jogos OpenGL: ogl.c pede): scancodes com apertar e soltar
   * e os botoes do rato no MOVE (k_gui_raw(1) na janela principal) */
  volatile int raw_want, raw_on;
  int scan_e0, raw_btns;
  int warp_dx, warp_dy;  /* SetCursorPos: diferenca para o cursor do WIN (user.c) */
  /* quadro OpenGL escalado (ogl.c, SwapBuffers): a imagem do jogo (sw x sh)
   * aparece em w x h a partir de (ox, oy) do cliente de glm_win. O rato vai
   * ao jogo nas coordenadas dele (user.c glm_client). 0 = sem escala. */
  struct wwin* glm_win;
  int glm_ox, glm_oy, glm_w, glm_h, glm_sw, glm_sh;
  /* seta do processo (user.c wset_cursor): contador do ShowCursor (< 0
   * esconde), a ultima forma mandada ao WIN + 1 (0 = nenhuma ainda) e o
   * SetCursor(NULL) pedido */
  int show_cnt, cur_sent, cur_null;
  /* SetCursorPos que moveu a seta do WIN de verdade (k_gui_warp): de P para
   * C. Movimentos que o WIN ja tinha na fila ainda vem da base antiga (perto
   * de P) e sao trazidos para perto de C ate rb_until (ms). */
  int rb_px, rb_py, rb_cx, rb_cy;
  uint64_t rb_until;
  volatile int max_want; /* ChangeDisplaySettings: 1 maximizar, 2 restaurar (no pump_scr) */
  unsigned char scan_down[256];
  int max_seen; /* a janela do WIN ja foi ampliada: o pop-up principal nao a reabre mais pelo SetWindowPos */
  int foco_win;      /* k_gui_foco: 0 sem leitura, 1 a frente do WIN e nossa, 2 nao e (user.c foco_poll) */
  uint64_t foco_at;  /* ultima leitura (a cada 100 ms) */
};
void wgui_want_raw(void); /* user.c: o processo e um jogo (teclas apertadas/soltas de verdade) */

struct wgui* gui_get(void);
/* barra de menus e menus suspensos (uimisc.c, com c_compiler/gui/menu.c) */
int menubar_h(struct wwin* w);
void menubar_paint(struct wgui* g, struct surf* cv, struct wwin* w);
void menupop_paint(struct wgui* g, struct surf* cv, struct wwin* root);
int menu_mouse(struct wgui* g, struct wwin* root, struct wwin* barwin, DWORD m, int x, int y, struct surf* cv);
int menu_key(struct wgui* g, struct wwin* root, struct wwin* active, int code, struct surf* cv);
/* user.c: a barra mudou (SetMenu, DrawMenuBar); tela e canvas de uma janela; redesenhar */
void win_menu_changed(struct wwin* w);
struct surf* win_screen(struct wwin* w, struct wwin** root);
void win_canvas_redraw(struct wgui* g);
struct wwin* win_of(HANDLE h);
struct wwin* win_any(HANDLE h, struct wgui** gp); /* HWND de qualquer processo */
void wgui_proc_exit(void);
BOOL wtray_notify(DWORD msg, const void* data); /* Shell_NotifyIconW */
struct wwin* win_top(struct wwin* w);
intptr_t wsend(struct wwin* w, DWORD m, uintptr_t wp, intptr_t lp);
void win_invalidate(struct wwin* w);
struct wwin* win_create(DWORD ex, const wchar16* cls, const wchar16* title, DWORD style, int x, int y, int cw,
                        int ch, struct wwin* parent, uintptr_t id, void* param);
void win_destroy(struct wwin* w);
void win_show(struct wwin* w, int show);
void win_set_text(struct wwin* w, const wchar16* t);
int win_get_text(struct wwin* w, wchar16* buf, int n);
void win_set_focus(struct wwin* w);
void win_abs_client(struct wwin* w, int* x, int* y); /* origem do cliente na superficie */
int win_child_rects(struct wwin* w, struct rect* out, int max); /* gdi.c: filhas visiveis, na superficie */
int message_pump_one(int wait);                     /* dlg.c: um ciclo do laco */
BOOL WINAPI wGetMessageW(struct msg* m, HANDLE h, DWORD lo, DWORD hi);
intptr_t WINAPI wDispatchMessageW(const struct msg* m);
BOOL WINAPI wIsDialogMessageW(HANDLE h, struct msg* m);
BOOL WINAPI wEnableWindow(HANDLE h, BOOL en);
int wndclass_kind(const wchar16* name);

/* gdi.c */
DWORD sys_color(int i);
struct wgdi* gdi_of(HANDLE h);
struct wdc* dc_of(HANDLE h);
struct surf* dc_surf(struct wdc* d);
int gdi_bitmap_bgra(HANDLE bmp, uint8_t** out, int* w, int* h);                   /* ImageList: pixels do bitmap */
void gdi_draw_bgra(HANDLE dc, int x, int y, const uint8_t* px, int w, int h, int stride); /* ImageList_Draw */
void dc_prepare(struct wdc* d, struct wwin* w);     /* origem e recorte da janela */
DWORD brush_color(HANDLE brush, int* null);
void dc_fill(struct wdc* d, int l, int t, int r, int b, DWORD c);
void dc_frame(struct wdc* d, int l, int t, int r, int b, DWORD c);
void dc_line(struct wdc* d, int x0, int y0, int x1, int y1, DWORD c);
int surf_alloc(struct surf* s, int w, int h, int rgba);
void surf_fill(struct surf* s, int l, int t, int r, int b, DWORD c);
struct wgdi* bitmap_from_dib(const uint8_t* bih, const uint8_t* bits);
void surf_blit(struct surf* dst, int dx, int dy, int dw, int dh, const struct surf* src, int sx, int sy, int sw, int sh,
               const struct rect* clip);
HANDLE WINAPI wSelectObject(HANDLE dc, HANDLE obj);
HANDLE WINAPI wGetStockObject(int i);

/* text.c: fonte da interface (TrueType do WIN) */
int text_ready(void);
int text_height(void);       /* altura da linha */
int text_ascent(void);
int text_width(const wchar16* s, int n);
/* Desenha s (n < 0: ate o 0) com o topo da linha em y. Devolve a largura. */
int text_draw(struct surf* s, const struct rect* clip, int x, int y, const wchar16* str, int n, DWORD color, int bold);
/* Texto com quebra de linha dentro de r; DT_* do Windows. Devolve a altura. */
int text_box(struct surf* s, const struct rect* clip, const struct rect* r, const wchar16* str, int n, DWORD color,
             int bold, DWORD fmt);
/* Fonte de um lfHeight do programa (0 ou sem espaco: a da interface, F = 0)
 * e as mesmas funcoes com ela. */
struct tfont;
const struct tfont* text_font(int lfh);
int text_height_f(const struct tfont* F);
int text_ascent_f(const struct tfont* F);
int text_width_f(const struct tfont* F, const wchar16* s, int n);
int text_draw_f(const struct tfont* F, struct surf* s, const struct rect* clip, int x, int y, const wchar16* str,
                int n, DWORD color, int bold);
int text_box_f(const struct tfont* F, struct surf* s, const struct rect* clip, const struct rect* r,
               const wchar16* str, int n, DWORD color, int bold, DWORD fmt);

#define MAKELONG_(a, b) ((intptr_t)(((DWORD)(a) & 0xFFFF) | (((DWORD)(b) & 0xFFFF) << 16)))
/* comctl.c */
intptr_t comctl_proc(struct wwin* w, int kind, DWORD m, uintptr_t wp, intptr_t lp);
int comboex_msg(struct wwin* w, DWORD m, uintptr_t wp, intptr_t lp, intptr_t* res);
/* ctl.c */
intptr_t WINAPI ctl_proc(HANDLE h, DWORD m, uintptr_t wp, intptr_t lp);
wndproc_fn ctl_proc_kind(int kind);   /* ctl.c: wndproc proprio de cada tipo de controle */
int ctl_kind_of_proc(wndproc_fn p);   /* o tipo daquele wndproc, ou -1 */
/* dlg.c */
intptr_t WINAPI wDefDlgProcW(HANDLE h, DWORD m, uintptr_t wp, intptr_t lp);
intptr_t WINAPI wDefWindowProcW(HANDLE h, DWORD m, uintptr_t wp, intptr_t lp);
/* Cursores (user.c): LoadCursorW(0, IDC_*) da WCUR_SETA + forma (SETA_* do
 * so.h); wset_cursor muda a seta do WIN sobre a janela do programa. */
#define WCUR_SETA 0x10020u
#define WCUR_FORMA(n) ((HANDLE)(uintptr_t)((n) ? 0x10040u + (n) : WCUR_SETA))
HANDLE wset_cursor(HANDLE c);
int dlg_units_x(int du);
int dlg_units_y(int du);

/* DT_* */
#define DT_CENTER 0x1
#define DT_RIGHT 0x2
#define DT_VCENTER 0x4
#define DT_BOTTOM 0x8
#define DT_WORDBREAK 0x10
#define DT_SINGLELINE 0x20
#define DT_CALCRECT 0x400
#define DT_NOPREFIX 0x800
#define DT_END_ELLIPSIS 0x8000
