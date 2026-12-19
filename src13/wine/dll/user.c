/*
 * user.c - USER32: janelas, classes, mensagens, foco, pintura.
 *
 * O WIN da uma janela por programa (o canvas, gui_int.h). As janelas de topo
 * do processo sao compostas nele: a primeira visivel sem moldura, centrada;
 * as outras (MessageBox, dialogos por cima) com moldura e titulo desenhados
 * aqui. Os eventos do WIN (rato, teclado) sao convertidos em mensagens para
 * a janela certa: a de topo debaixo do rato e, dentro dela, a filha mais
 * funda; o teclado vai para a janela com o foco.
 *
 * Abrir e fechar a janela do WIN so a tarefa principal do processo pode
 * (video/visual.c): as threads pedem por wgui_world_service(), chamado pelo
 * laco de espera do main.c.
 */
#include <so.h>
#include <string.h>
#include "gui_int.h"

#define FRAME_TITLE 26
#define FRAME_BORDER 1

/* ---------- estado ---------- */
struct wgui* gui_get(void) {
  struct wproc* p = wp();
  struct wgui* g = (struct wgui*)p->user;
  int i;
  static const DWORD brush_col[5] = {0xFFFFFF, 0xC0C0C0, 0x808080, 0x404040, 0x000000};
  if (g) return g;
  wlock();
  g = (struct wgui*)p->user;
  if (!g) {
    g = (struct wgui*)wzalloc(sizeof(*g));
    if (g) {
      for (i = 0; i < 21; i++) {
        g->stock[i].magic = GDI_MAGIC;
        g->stock[i].stock = 1;
        g->stock[i].kind = i <= 5 ? G_BRUSH : i <= 8 ? G_PEN : G_FONT;
      }
      for (i = 0; i < 5; i++) g->stock[i].color = brush_col[i];
      g->stock[5].null = 1;          /* NULL_BRUSH */
      g->stock[6].color = 0xFFFFFF;  /* WHITE_PEN */
      g->stock[7].color = 0x000000;  /* BLACK_PEN */
      g->stock[8].null = 1;          /* NULL_PEN */
      g->stock[18].kind = G_BRUSH;   /* DC_BRUSH */
      g->stock[18].color = 0xFFFFFF;
      g->stock[19].kind = G_PEN;     /* DC_PEN (o bitmap padrao era o 19: o
                                      * GetStockObject(DC_PEN) do Office virava bitmap) */
      g->stock[19].color = 0x000000;
      g->stock[20].kind = G_BITMAP;  /* bitmap padrao do DC de memoria */
      p->user = g;
    }
  }
  wunlock();
  return g;
}

struct wwin* win_of(HANDLE h) {
  struct wwin* w = (struct wwin*)h;
  struct wgui* g = (struct wgui*)wp()->user;
  struct wwin* i;
  if (!g || !w || (uintptr_t)w < 0x10000) return 0;
  for (i = g->wins; i; i = i->next)
    if (i == w) return w->magic == WIN_MAGIC && !w->destroyed ? w : 0;
  return 0;
}

/* ---------- janelas de outros processos ----------
 * O processo GPU do Chromium desenha na janela do browser: recebe o HWND pela
 * IPC e faz GetDC + BitBlt (SoftwareOutputDeviceWin). O WINE.DLL e um so para
 * todos os processos e a memoria e um espaco so, entao o ponteiro vale em
 * qualquer um; este registro diz quais HWNDs existem e de que processo (gui)
 * sao. Antes o GetDC de um HWND alheio dava o DC da tela e a janela do Claude
 * ficava branca. Mexe-se nele com wlock(). */
#define XWIN_MAX 512
static struct {
  struct wwin* w;
  struct wgui* g;
} xwins[XWIN_MAX];
static int nxwins;
static void xwin_add_locked(struct wwin* w, struct wgui* g) {
  int i;
  for (i = 0; i < nxwins; i++)
    if (!xwins[i].w) break;
  if (i == nxwins) {
    if (nxwins >= XWIN_MAX) return;
    nxwins++;
  }
  xwins[i].w = w;
  xwins[i].g = g;
}
/* processo saindo: as janelas dele (memoria do processo) deixam de valer */
void wgui_proc_exit(void) {
  struct wgui* g = (struct wgui*)wp()->user;
  int i;
  if (!g) return;
  wlock();
  for (i = 0; i < nxwins; i++)
    if (xwins[i].g == g) xwins[i].w = 0;
  wunlock();
}
/* HWND de qualquer processo; *gp = gui do dono */
struct wwin* win_any(HANDLE h, struct wgui** gp) {
  struct wwin* w = win_of(h);
  int i;
  if (w) {
    if (gp) *gp = (struct wgui*)wp()->user;
    return w;
  }
  if (!h || (uintptr_t)h < 0x10000) return 0;
  wlock();
  for (i = 0; i < nxwins; i++)
    if (xwins[i].w == (struct wwin*)h) {
      w = xwins[i].w;
      if (w->magic != WIN_MAGIC || w->destroyed) w = 0;
      if (w && gp) *gp = xwins[i].g;
      break;
    }
  wunlock();
  return w;
}

struct wwin* win_top(struct wwin* w) {
  while (w && w->parent) w = w->parent;
  return w;
}

/* Origem do cliente de w na superficie da janela de topo dela. */
void win_abs_client(struct wwin* w, int* x, int* y) {
  int ax = 0, ay = 0;
  while (w && w->parent) {
    ax += w->x;
    ay += w->y;
    w = w->parent;
  }
  *x = ax;
  *y = ay;
}

static uintptr_t me(void) { return (uintptr_t)wteb(); }

/* ---------- classes ---------- */
static int wcs_ieq(const wchar16* a, const wchar16* b) {
  for (;; a++, b++) {
    wchar16 x = *a, y = *b;
    if (x >= 'a' && x <= 'z') x = (wchar16)(x - 32);
    if (y >= 'a' && y <= 'z') y = (wchar16)(y - 32);
    if (x != y) return 0;
    if (!x) return 1;
  }
}
static int wcs_ieq8(const wchar16* a, const char* b) {
  for (;; a++, b++) {
    wchar16 x = *a;
    char y = *b;
    if (x >= 'a' && x <= 'z') x = (wchar16)(x - 32);
    if (y >= 'a' && y <= 'z') y = (char)(y - 32);
    if (x != (wchar16)(uint8_t)y) return 0;
    if (!x) return 1;
  }
}
static wchar16* wcs_dup(const wchar16* s) {
  size_t n = (wstrlen16(s) + 1) * 2;
  wchar16* d = (wchar16*)k_malloc((unsigned)n);
  if (d) memcpy(d, s, n);
  return d;
}

/* Nome (ou atomo 0x80..0x85 dos dialogos) -> controle embutido. */
int wndclass_kind(const wchar16* name) {
  uintptr_t a = (uintptr_t)name;
  if (a < 0x10000) {
    switch (a) {
      case 0x80: return CK_BUTTON;
      case 0x81: return CK_EDIT;
      case 0x82: return CK_STATIC;
      case 0x83: return CK_LISTBOX;
      case 0x85: return CK_COMBO;
      case 0x8002: return CK_DIALOG; /* WC_DIALOG */
    }
    return CK_OTHER;
  }
  if (wcs_ieq8(name, "Button")) return CK_BUTTON;
  if (wcs_ieq8(name, "Static")) return CK_STATIC;
  if (wcs_ieq8(name, "Edit") || wcs_ieq8(name, "RichEdit20W") || wcs_ieq8(name, "RichEdit20A") ||
      wcs_ieq8(name, "RICHEDIT50W") || wcs_ieq8(name, "RichEdit"))
    return CK_EDIT;
  if (wcs_ieq8(name, "ListBox")) return CK_LISTBOX;
  if (wcs_ieq8(name, "ComboBox") || wcs_ieq8(name, "ComboBoxEx32")) return CK_COMBO;
  if (wcs_ieq8(name, "msctls_progress32")) return CK_PROGRESS;
  if (wcs_ieq8(name, "SysLink")) return CK_LINK;
  if (wcs_ieq8(name, "SysListView32")) return CK_LISTVIEW;
  if (wcs_ieq8(name, "SysTreeView32")) return CK_TREEVIEW;
  if (wcs_ieq8(name, "ToolbarWindow32")) return CK_TOOLBAR;
  if (wcs_ieq8(name, "msctls_statusbar32")) return CK_STATUS;
  if (wcs_ieq8(name, "ReBarWindow32")) return CK_REBAR;
  if (wcs_ieq8(name, "SysTabControl32")) return CK_TAB;
  if (wcs_ieq8(name, "#32770")) return CK_DIALOG;
  return CK_APP;
}

static int combo_closed_h(struct wwin* w, int cy);
static struct wclass* class_find(struct wgui* g, const wchar16* name) {
  struct wclass* c;
  if ((uintptr_t)name < 0x10000) {
    for (c = g->classes; c; c = c->next)
      if ((uintptr_t)c->name == (uintptr_t)name || (c->atom && c->atom == (uintptr_t)name)) return c;
    return 0;
  }
  for (c = g->classes; c; c = c->next)
    if ((uintptr_t)c->name >= 0x10000 && wcs_ieq(c->name, name)) return c;
  return 0;
}

/* Classe embutida, criada na primeira vez. */
static struct wclass* class_builtin(struct wgui* g, const wchar16* name) {
  struct wclass* c;
  int kind = wndclass_kind(name);
  if (kind == CK_APP) {
    /* classe comum que o programa nao registrou (SysListView32...): generica */
    static const char* const known[] = {"SysListView32", "msctls_trackbar32", "SysTabControl32",
                                        "msctls_updown32", "SysAnimate32", "ScrollBar", "SysHeader32",
                                        "tooltips_class32", "SysPager", "SysIPAddress32", "SysDateTimePick32",
                                        "SysMonthCal32", "msctls_hotkey32", "NativeFontCtl", "DirectUIHWND", 0};
    int i, hit = 0;
    if ((uintptr_t)name < 0x10000) return 0;
    for (i = 0; known[i]; i++)
      if (wcs_ieq8(name, known[i])) hit = 1;
    if (!hit) return 0;
    kind = CK_OTHER;
  }
  c = (struct wclass*)wzalloc(sizeof(*c));
  if (!c) return 0;
  c->name = (uintptr_t)name < 0x10000 ? (wchar16*)name : wcs_dup(name);
  c->kind = kind;
  c->proc = kind == CK_DIALOG ? wDefDlgProcW : ctl_proc_kind(kind);
  c->bg_sys = kind == CK_DIALOG ? 16 : 0; /* COLOR_BTNFACE + 1 */
  wlock();
  c->next = g->classes;
  g->classes = c;
  wunlock();
  return c;
}

struct wndclassexw {
  uint32_t size, style;
  wndproc_fn proc;
  int32_t cls_extra, wnd_extra;
  HANDLE inst, icon, cursor, bg;
  const wchar16* menu;
  const wchar16* name;
  HANDLE icon_sm;
};
static uint16_t atom_seq = 0xC100;
static uint16_t class_register(const wchar16* name, wndproc_fn proc, HANDLE bg, int extra, HANDLE inst,
                               const wchar16* menu, uint32_t style, HANDLE cursor) {
  struct wgui* g = gui_get();
  struct wclass* c;
  if (!g || !name) return 0;
  c = (struct wclass*)wzalloc(sizeof(*c));
  if (!c) return 0;
  c->name = (uintptr_t)name < 0x10000 ? (wchar16*)name : wcs_dup(name);
  c->proc = proc;
  c->bg = gdi_of(bg);
  c->bg_sys = (uintptr_t)bg <= 31 ? (uintptr_t)bg : 0;
  c->extra = extra;
  c->style = style;
  c->cursor = cursor;
  c->kind = CK_APP;
  c->menu_inst = inst; /* lpszMenuName: o menu das janelas de topo da classe */
  c->menu_name = (uintptr_t)menu < 0x10000 ? (wchar16*)menu : wcs_dup(menu);
  { /* subclasse de um controle embutido (o Delphi registra TButton, TEdit,
     * TPageControl... com o wndproc que o GetClassInfo deu): o tipo vem do
     * wndproc. Antes ficava CK_APP e o ctl_proc caia no controle generico
     * (caixa branca): botoes, edits e abas do Delphi nao funcionavam. */
    int k = ctl_kind_of_proc(proc);
    if (k >= 0) {
      c->kind = k;
      c->sub = 1;
    }
  }
  wlock();
  c->atom = ++atom_seq;
  c->next = g->classes;
  g->classes = c;
  wunlock();
  return c->atom;
}
static WINAPI uint16_t RegisterClassExW(const struct wndclassexw* wc) {
  return class_register(wc->name, wc->proc, wc->bg, wc->wnd_extra, wc->inst, wc->menu, wc->style, wc->cursor);
}
struct wndclassw {
  uint32_t style;
  wndproc_fn proc;
  int32_t cls_extra, wnd_extra;
  HANDLE inst, icon, cursor, bg;
  const wchar16* menu;
  const wchar16* name;
};
static WINAPI uint16_t RegisterClassW(const struct wndclassw* wc) {
  return class_register(wc->name, wc->proc, wc->bg, wc->wnd_extra, wc->inst, wc->menu, wc->style, wc->cursor);
}
static WINAPI BOOL UnregisterClassW(const wchar16* name, HANDLE inst) {
  (void)name;
  (void)inst;
  return 1;
}
static WINAPI BOOL GetClassInfoExW(HANDLE inst, const wchar16* name, struct wndclassexw* out) {
  struct wgui* g = gui_get();
  struct wclass* c = g ? class_find(g, name) : 0;
  (void)inst;
  if (!c && g) c = class_builtin(g, name);
  if (!c) {
    wset_lasterr(1411); /* ERROR_CLASS_DOES_NOT_EXIST */
    return 0;
  }
  memset((uint8_t*)out + 4, 0, sizeof(*out) - 4);
  out->proc = c->proc;
  out->name = name;
  out->wnd_extra = c->extra;
  out->bg = c->bg ? (HANDLE)c->bg : (HANDLE)c->bg_sys;
  /* controles embutidos: CS_DBLCLKS | CS_GLOBALCLASS, como no Windows (o
   * Delphi copia o estilo no CreateSubClass) */
  out->style = c->kind != CK_APP && !c->sub ? 0x4008u : c->style;
  return 1;
}
static WINAPI BOOL GetClassInfoW(HANDLE inst, const wchar16* name, void* out) {
  struct wndclassexw ex;
  ex.size = sizeof(ex);
  struct wndclassw* w = (struct wndclassw*)out;
  if (!GetClassInfoExW(inst, name, &ex)) return 0;
  /* campo a campo: no x64 o WNDCLASSW tem 4 bytes de alinhamento depois do
   * style, e a copia de &ex + 4 deixava tudo 4 bytes fora do lugar. O LCL do
   * Lazarus registra a subclasse com a estrutura que veio daqui, e o
   * lpszMenuName torto derrubava o RegisterClassW (09/12/2026). */
  w->style = ex.style;
  w->proc = ex.proc;
  w->cls_extra = ex.cls_extra;
  w->wnd_extra = ex.wnd_extra;
  w->inst = ex.inst;
  w->icon = ex.icon;
  w->cursor = ex.cursor;
  w->bg = ex.bg;
  w->menu = ex.menu;
  w->name = ex.name;
  return 1;
}
static WINAPI int GetClassNameW(HANDLE h, wchar16* buf, int n) {
  struct wwin* w = win_of(h);
  const wchar16* name;
  static const wchar16 names[][20] = {{0}, {'B', 'u', 't', 't', 'o', 'n', 0}, {'S', 't', 'a', 't', 'i', 'c', 0},
                                      {'E', 'd', 'i', 't', 0}, {'L', 'i', 's', 't', 'B', 'o', 'x', 0},
                                      {'C', 'o', 'm', 'b', 'o', 'B', 'o', 'x', 0},
                                      {'m', 's', 'c', 't', 'l', 's', '_', 'p', 'r', 'o', 'g', 'r', 'e', 's', 's', '3', '2', 0},
                                      {'#', '3', '2', '7', '7', '0', 0}, {'S', 'y', 's', 'L', 'i', 'n', 'k', 0}};
  int len;
  if (!w || n <= 0) return 0;
  name = (uintptr_t)w->cls->name < 0x10000 ? (w->cls->kind <= CK_LINK ? names[w->cls->kind] : names[0])
                                           : w->cls->name;
  len = (int)wstrlen16(name);
  if (len >= n) len = n - 1;
  memcpy(buf, name, (size_t)len * 2);
  buf[len] = 0;
  return len;
}
static WINAPI uintptr_t GetClassLongPtrW(HANDLE h, int idx) {
  struct wwin* w = win_of(h);
  if (!w) return 0;
  if (idx == -10) return (uintptr_t)(w->cls->bg ? (HANDLE)w->cls->bg : (HANDLE)w->cls->bg_sys); /* GCLP_HBRBACKGROUND */
  if (idx == -24) return (uintptr_t)w->cls->proc;                                            /* GCLP_WNDPROC */
  return 0;
}
static WINAPI uintptr_t SetClassLongPtrW(HANDLE h, int idx, uintptr_t v) {
  struct wwin* w = win_of(h);
  (void)v;
  (void)idx;
  return w ? 0 : 0;
}

/* ---------- mensagens enviadas ---------- */
/* WINEDEBUG: mensagens de estado que chegam a uma janela de topo (enviadas ou
 * tiradas da fila), para seguir um dialogo modal (ZLauncher: o OK das opcoes
 * de instalacao). como: 1 enviada, 2 da fila */
static void top_msg_log(struct wwin* w, DWORD m, uintptr_t wp_, int como) {
  if (!wine_debug || !w || w->parent) return;
  switch (m) {
    case 0x02: case 0x06: case 0x07: case 0x08: case 0x0A: case 0x10: case 0x12: case 0x18: case 0x1C: case 0x1F:
    case 0x86: case 0x100: case 0x112: case 0x201: case 0x202: case 0x215:
      wlogx(como == 1 ? "msg de topo enviada (m<<32|hwnd) " : "msg de topo da fila (m<<32|hwnd) ",
            (uint64_t)m << 32 | (uint32_t)(uintptr_t)w);
      wlogx("  wparam ", (uint64_t)wp_);
      break;
    default: break;
  }
}
intptr_t wsend(struct wwin* w, DWORD m, uintptr_t wp_, intptr_t lp) {
  struct wgui* g;
  struct sentmsg s;
  struct wproc* p;
  if (!w || w->destroyed || !w->proc) return 0;
  top_msg_log(w, m, wp_, 1);
  /* mesma thread, ou controle embutido (sem estado de thread): chama direto */
  if (w->thread == me() || (w->cls->kind != CK_APP && !w->cls->sub) || !w->thread) return w->proc(w, m, wp_, lp);
  /* outra thread: entra na fila dela e espera ela atender (no GetMessage) */
  g = gui_get();
  p = wp();
  memset(&s, 0, sizeof(s));
  s.w = w;
  s.m = m;
  s.wp = wp_;
  s.lp = lp;
  wlock();
  s.next = g->sent;
  g->sent = &s;
  wunlock();
  wsignal_global();
  wwait_begin("SendMessage (espera a thread da janela)", w, 0, 0, __builtin_return_address(0));
  /* janela destruida: so desiste se ninguem pegou a mensagem. Se a thread da
   * janela ja esta atendendo (o WM_CLOSE que chama DestroyWindow), ela ainda
   * vai gravar s.result e s.done aqui na pilha: sair antes deixava a escrita
   * cair numa pilha que ja nao existia (C2RUI.dll do Office, 14/12/2026). */
  while (!s.done && !p->exit_req && (!w->destroyed || s.taken)) k_futex_wait(&s.done, 0, 20);
  wwait_end();
  if (!s.done) { /* a janela morreu: tira da fila */
    struct sentmsg** pp;
    wlock();
    for (pp = &g->sent; *pp; pp = &(*pp)->next)
      if (*pp == &s) {
        *pp = s.next;
        break;
      }
    wunlock();
  }
  return s.result;
}

/* Atende as mensagens enviadas a janelas desta thread. */
static void serve_sent(struct wgui* g) {
  for (;;) {
    struct sentmsg* s = 0;
    struct sentmsg** pp;
    wlock();
    for (pp = &g->sent; *pp; pp = &(*pp)->next)
      if ((*pp)->w->thread == me()) {
        s = *pp;
        *pp = s->next;
        s->taken = 1;
        break;
      }
    wunlock();
    if (!s) return;
    s->result = s->w->destroyed ? 0 : s->w->proc(s->w, s->m, s->wp, s->lp);
    s->done = 1;
    k_futex_wake(&s->done, -1);
  }
}

/* ---------- canvas (a janela do WIN) ---------- */
/* Janelas a mais do WIN (k_gui_win_*): nulas num kernel antigo, e ai as
 * outras janelas de topo continuam dentro da principal, com moldura. */
static struct {
  int tried;
  int (*open)(const char*);
  int (*close)(int);
  int (*size)(int, int*, int*);
  int (*pixels)(int, int, int, int, int, const void*, int);
  int (*present)(int);
  int (*title)(int, const char*);
  int (*clip)(int, int);
  int (*event)(int, int*);
  /* janela-modelo com tamanho e estilo (kernels de 2026-12-04 em diante) */
  int (*open_ex)(const char*, int, int, int);
  int (*estilo)(int, int);
} xw;
static int xw_ok(void) {
  if (!xw.tried) {
    xw.open = (int (*)(const char*))k_dl_sym(0, "k_gui_win_open", 0);
    xw.close = (int (*)(int))k_dl_sym(0, "k_gui_win_close", 0);
    xw.size = (int (*)(int, int*, int*))k_dl_sym(0, "k_gui_win_size", 0);
    xw.pixels = (int (*)(int, int, int, int, int, const void*, int))k_dl_sym(0, "k_gui_win_pixels", 0);
    xw.present = (int (*)(int))k_dl_sym(0, "k_gui_win_present", 0);
    xw.title = (int (*)(int, const char*))k_dl_sym(0, "k_gui_win_title", 0);
    xw.clip = (int (*)(int, int))k_dl_sym(0, "k_gui_win_clip", 0);
    xw.event = (int (*)(int, int*))k_dl_sym(0, "k_gui_win_event", 0);
    xw.open_ex = (int (*)(const char*, int, int, int))k_dl_sym(0, "k_gui_win_open_ex", 0);
    xw.estilo = (int (*)(int, int))k_dl_sym(0, "k_gui_win_estilo", 0);
    xw.tried = 1;
  }
  return xw.open && xw.close && xw.size && xw.pixels && xw.present && xw.event;
}

static int world_request(struct wgui* g, int req) {
  struct wproc* p = wp();
  g->req_done = 0;
  g->req = req;
  __sync_fetch_and_add(&wine_gen, 1);
  k_futex_wake(&p->exit_req, -1);
  wwait_begin("pedido a tarefa do WINE (janela)", (void*)(uintptr_t)req, 0, 0, __builtin_return_address(0));
  while (!g->req_done && !p->exit_req) k_futex_wait(&g->req_done, 0, 20);
  wwait_end();
  return g->req_rc;
}

/* Na tarefa principal do processo (main.c). */
void wgui_world_service(void) {
  struct wgui* g = (struct wgui*)wp()->user;
  if (!g || !g->req) return;
  if (g->req == 1 && g->req_panel) {
    /* menu da bandeja: painel sem moldura do WIN no ponto do clique; um
     * clique fora dele chega como evento 11 (k_gui_menu) */
    typedef int (*menu_fn)(int);
    menu_fn mf = (menu_fn)k_dl_sym(0, "k_gui_menu", 0);
    int rc = k_gui_panel(g->req_title, g->req_x, g->req_y, g->req_w, g->req_h);
    if (rc == 0 && mf) mf(1);
    /* Painel transparente: o menu do Electron (cantos redondos e sombra, alfa
     * do UpdateLayeredWindow) aparecia sobre um retangulo claro do tamanho da
     * janela, porque o canvas do painel era opaco (sys_color 15). */
    if (rc == 0) {
      typedef int (*transp_fn)(int);
      transp_fn tf = (transp_fn)k_dl_sym(0, "k_gui_transp", 0);
      g->canvas_transp = tf && tf(1) == 0;
    }
    g->req_rc = rc;
    if (rc != 0) wlogx("k_gui_panel falhou: ", (uint64_t)(int64_t)rc);
  } else if (g->req == 1) {
    int sw = 0, sh = 0, rc, wpc, hpc;
    if (k_win_primary(&sw, &sh) != 0) k_win_size(&sw, &sh); /* % da tela principal (o WIN abre nela) */
    if (sw <= 0 || sh <= 0) {
      sw = 1024;
      sh = 768;
    }
    /* % da tela, arredondado para cima. A moldura do WIN varia com o tema:
     * se a area cliente sair menor que o pedido, reabre maior. */
    int mw = 16, mh = 48, tries;
    rc = -1;
    for (tries = 0; tries < 5; tries++) {
      int cw = 0, ch = 0;
      wpc = ((g->req_w + mw) * 100 + sw - 1) / sw;
      hpc = ((g->req_h + mh) * 100 + sh - 1) / sh;
      if (wpc < 15) wpc = 15;
      if (hpc < 15) hpc = 15;
      if (wpc > 100) wpc = 100;
      if (hpc > 100) hpc = 100;
      rc = k_gui_open_pct(g->req_title, wpc, hpc);
      if (rc != 0) break;
      k_gui_size(&cw, &ch);
      if ((cw >= g->req_w || wpc == 100) && (ch >= g->req_h || hpc == 100)) break;
      k_gui_close();
      if (cw < g->req_w) mw += g->req_w - cw + 8;
      if (ch < g->req_h) mh += g->req_h - ch + 8;
    }
    g->req_rc = rc;
    if (rc != 0) wlogx("k_gui_open falhou (o EXE foi aberto pelo WIN?): ", (uint64_t)(int64_t)rc);
    /* Ctrl+V chega como tecla (22) e o programa cola pelo clipboard do
     * Windows, que le o do SODOS (uimisc.c); sem isso o WIN digitava o texto */
    if (rc == 0) k_gui_clip(1);
  } else if (g->req == 2) {
    k_gui_close();
    g->req_rc = 0;
  } else if (g->req == 3) { /* janela a mais (so a tarefa principal abre) */
    int rc = !xw_ok() ? -1
             : xw.open_ex && g->req_w > 0 ? xw.open_ex(g->req_title, g->req_w, g->req_h, g->req_estilo)
                                          : xw.open(g->req_title);
    if (rc >= 0 && xw.clip) xw.clip(rc, 1);
    if (rc < 0) wlogx("k_gui_win_open falhou: ", (uint64_t)(int64_t)rc);
    g->req_rc = rc;
  } else if (g->req == 4) {
    g->req_rc = xw_ok() ? xw.close(g->req_id) : -1;
  }
  g->req = 0;
  g->req_done = 1;
  k_futex_wake(&g->req_done, -1);
}

static int title_850(const wchar16* t, char* o, int max); /* titulo do WIN: CP850 */
static int visible_tops(struct wgui* g, struct wwin** out, int max) {
  struct wwin* w;
  int n = 0, i, j;
  for (w = g->wins; w; w = w->next)
    if (!w->parent && w->visible && !w->destroyed && w->s.px && w->ask_w > 0 && w->ask_h > 0 && n < max) out[n++] = w;
  /* por z, de tras para frente */
  for (i = 1; i < n; i++)
    for (j = i; j > 0 && out[j - 1]->z > out[j]->z; j--) {
      struct wwin* t = out[j];
      out[j] = out[j - 1];
      out[j - 1] = t;
    }
  return n;
}

/* ---------- telas: a janela principal do WIN e as janelas a mais ----------
 * Uma tela e identificada pela janela de topo dona dela (root): 0 = a
 * principal (canvas, canvas_main); senao uma janela com vaga em g->xtra. Em
 * toda tela a dona fica em (0,0) das coordenadas de tela do programa, entao a
 * posicao de um menu na tela do programa e a posicao dele na janela do WIN. */
static struct wxtra* xtra_of(struct wgui* g, struct wwin* w) {
  int i;
  if (!w) return 0;
  for (i = 0; i < 8; i++)
    if (g->xtra[i].w == w) return &g->xtra[i];
  return 0;
}
/* Tela onde w aparece (0 = a principal). */
static struct wwin* scr_root(struct wgui* g, struct wwin* w) {
  struct wwin* h;
  if (!w) return 0;
  if (xtra_of(g, w)) return w;
  h = w->xhost;
  return h && xtra_of(g, h) ? h : 0;
}
static struct surf* scr_canvas(struct wgui* g, struct wwin* root) {
  struct wxtra* x = xtra_of(g, root);
  return x ? &x->c : &g->canvas;
}
static struct wwin* scr_main(struct wgui* g, struct wwin* root) { return root ? root : g->canvas_main; }
/* As visiveis de uma tela, de tras para frente. */
static int visible_on(struct wgui* g, struct wwin* root, struct wwin** out, int max) {
  struct wwin* v[32];
  int n = visible_tops(g, v, 32), i, k = 0;
  for (i = 0; i < n && k < max; i++)
    if (scr_root(g, v[i]) == root) out[k++] = v[i];
  return k;
}
static int scr_any(struct wgui* g) {
  int i;
  if (g->canvas_open) return 1;
  for (i = 0; i < 8; i++)
    if (g->xtra[i].w) return 1;
  return 0;
}

#define WS_EX_LAYERED 0x00080000u
#define WS_EX_NOACTIVATE 0x08000000u
/* Pop-up do programa (menu, balao, lista do omnibox, dica do Chromium): fica
 * onde ele pediu, sem moldura. So as de topo com barra de titulo (dialogos,
 * MessageBox) vao para o meio do canvas com a moldura desenhada aqui. Antes os
 * menus do Chrome apareciam no meio, com titulo e vazios. */
static int win_popup(struct wwin* w) {
  return (w->exstyle & WS_EX_LAYERED) || ((w->style & WS_POPUP) && (w->style & WS_CAPTION) != WS_CAPTION);
}
/* Ampliar (k_gui_max, build 76) e minimizar (k_gui_min, build 465) a janela
 * do WIN do programa: op 1, 0 restaura, < 0 consulta. -1 = o kernel nao tem
 * ou o programa nao tem janela. */
typedef int (*gui_op_fn)(int);
/* sem o simbolo, procura de novo a cada 3 s: o kernel pode ganhar a funcao
 * num TROCA KERNEL com o programa aberto (o IsIconic do Chromium e chamado o
 * tempo todo e guardava o "nao tem" do kernel antigo) */
static gui_op_fn gui_op_sym(const char* name, gui_op_fn* f, uint64_t* next) {
  uint64_t now;
  if (*f) return *f;
  now = wnow_ms();
  if (now < *next) return 0;
  *next = now + 3000;
  *f = (gui_op_fn)k_dl_sym(0, name, 0);
  return *f;
}
static int gui_max_op(int op) {
  static gui_op_fn f;
  static uint64_t next;
  gui_op_fn k = gui_op_sym("k_gui_max", &f, &next);
  return k ? k(op) : -1;
}
static int gui_min_op(int op) {
  static gui_op_fn f;
  static uint64_t next;
  gui_op_fn k = gui_op_sym("k_gui_min", &f, &next);
  return k ? k(op) : -1;
}
/* O menu da bandeja: pop-up sem borda de redimensionar nem botao de ampliar
 * e pequeno. A janela principal do Claude Desktop (Electron sem moldura) e
 * pop-up para o WINE, abre logo depois do clique esquerdo no (C) da bandeja e
 * ia para o painel do menu: sem a moldura e os botoes do WIN. */
static int win_menu_like(const struct wwin* w) {
  if (w->style & (0x00040000u | 0x00010000u)) return 0; /* WS_THICKFRAME, WS_MAXIMIZEBOX */
  return w->s.w < 640 || w->s.h < 400;
}
static int win_placed(struct wgui* g, struct wwin* w) {
  struct wwin* m;
  if (!w || !g || w->parent || !win_popup(w)) return 0;
  m = scr_main(g, scr_root(g, w));
  return m && w != m;
}
static struct wwin* active_after(struct wgui* g, struct wwin* w);
/* posicao pedida (w->x, w->y em coordenadas de tela = do canvas), dentro do canvas */
static void placed_pos(struct wgui* g, struct wwin* w, int* x, int* y) {
  int px = w->x, py = w->y;
  struct surf* c = scr_canvas(g, scr_root(g, w));
  if (c->w > 0 && px + w->s.w > c->w) px = c->w - w->s.w;
  if (c->h > 0 && py + w->s.h > c->h) py = c->h - w->s.h;
  if (px < 0) px = 0;
  if (py < 0) py = 0;
  *x = px;
  *y = py;
}

static void layout_on(struct wgui* g, struct wwin* root) {
  struct wwin* v[32];
  int n = visible_on(g, root, v, 32), i;
  struct surf* c = scr_canvas(g, root);
  struct wwin* m = scr_main(g, root);
  for (i = 0; i < n; i++) {
    struct wwin* w = v[i];
    int fw = w->s.w, fh = w->s.h;
    if (win_placed(g, w)) {
      w->framed = 0;
      placed_pos(g, w, &w->cx, &w->cy);
      continue;
    }
    w->framed = w != m;
    fh += w->mb;
    if (w->framed) {
      fw += 2 * FRAME_BORDER;
      fh += FRAME_TITLE + 2 * FRAME_BORDER;
    }
    w->cx = (c->w - fw) / 2;
    w->cy = (c->h - fh) / 2;
    if (w->cx < 0) w->cx = 0;
    if (w->cy < 0) w->cy = 0;
    if (w->framed) {
      w->cx += FRAME_BORDER;
      w->cy += FRAME_TITLE + FRAME_BORDER;
    }
    w->cy += w->mb; /* barra de menus entre o titulo e o cliente */
  }
}
static void layout(struct wgui* g) { layout_on(g, 0); }

/* Janela de topo com tamanho novo (a janela do WIN mudou de tamanho, ou
 * SetWindowPos/MoveWindow do programa): superficie nova com o que cabia da
 * antiga e os avisos que o programa espera do Windows (WM_WINDOWPOSCHANGED e
 * WM_SIZE). Antes so a tela do WIN mudava: o Claude Desktop (Chromium)
 * continuava desenhando no tamanho antigo, encostado no canto. */
struct winpos {
  HANDLE hwnd, after;
  int x, y, cx, cy;
  uint32_t flags;
};
static void top_resize(struct wwin* w, int cw, int ch, int maxed) {
  struct surf ns;
  struct winpos wp;
  /* a barra de menus fica acima do cliente: ch e o que cabe abaixo da barra
   * de titulo (como no Windows, onde o cy de fora inclui o menu) */
  w->mb = menubar_h(w);
  if (w->mb && ch - w->mb >= 1) ch -= w->mb;
  if (cw < 1 || ch < 1 || (cw == w->w && ch == w->h && cw == w->s.w && ch == w->s.h)) return;
  if (!surf_alloc(&ns, cw, ch, 1)) return;
  if (w->layered) memset(ns.px, 0, (size_t)cw * (size_t)ch * 4); /* transparente ate o UpdateLayeredWindow */
  else surf_fill(&ns, 0, 0, cw, ch, sys_color(15));
  if (w->s.px) {
    surf_blit(&ns, 0, 0, w->s.w < cw ? w->s.w : cw, w->s.h < ch ? w->s.h : ch, &w->s, 0, 0,
              w->s.w < cw ? w->s.w : cw, w->s.h < ch ? w->s.h : ch, 0);
    if (!w->s.foreign) k_free(w->s.px);
  }
  w->s = ns;
  w->w = cw;
  w->h = ch;
  memset(&wp, 0, sizeof(wp));
  wp.hwnd = (HANDLE)w;
  wp.cx = cw;
  wp.cy = ch;
  wp.flags = 0x0002 | 0x0004 | 0x0010; /* SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE */
  wsend(w, WM_WINDOWPOSCHANGED, 0, (intptr_t)(uintptr_t)&wp);
  wsend(w, WM_SIZE, maxed ? 2 : 0, ((intptr_t)ch << 16) | (cw & 0xFFFF)); /* SIZE_MAXIMIZED / RESTORED */
  w->dirty = 1;
  win_invalidate(w);
}

/* ---------- barra de menus (o desenho e o clique estao no uimisc.c) ---------- */
void win_canvas_redraw(struct wgui* g) {
  if (!g) return;
  g->canvas_dirty = 1;
  g->present_pending = 1;
}
struct surf* win_screen(struct wwin* w, struct wwin** root) {
  struct wgui* g = gui_get();
  struct wwin* r = g ? scr_root(g, win_top(w)) : 0;
  if (root) *root = r;
  return g ? scr_canvas(g, r) : 0;
}
/* SetMenu/DrawMenuBar: a barra apareceu, sumiu ou mudou. O cliente encolhe ou
 * cresce pela altura dela (o programa recebe WM_SIZE, como no Windows). */
void win_menu_changed(struct wwin* w) {
  struct wgui* g = gui_get();
  int old, nw;
  if (!w || w->parent || !g) return;
  old = w->mb;
  nw = menubar_h(w);
  if (nw != old) {
    if (w->s.px) {
      top_resize(w, w->s.w, w->s.h + old, 0); /* recalcula w->mb */
    } else {
      w->mb = nw;
      if (w->h + old - nw >= 1) w->h += old - nw;
    }
    layout_on(g, scr_root(g, w));
  }
  win_canvas_redraw(g);
}

/* A principal: a de baixo que nao e pop-up; so com pop-ups, a de baixo. */
static struct wwin* main_pick(struct wwin** v, int n) {
  int i;
  for (i = 0; i < n; i++)
    if (!win_popup(v[i])) return v[i];
  return v[0];
}
static void main_log(struct wwin* m) {
  char t8[96];
  int k = m->text ? wutf16_to_8(m->text, -1, t8, 95) : 0;
  t8[k] = 0;
  wlog(win_popup(m) ? "janela principal (pop-up): " : "janela principal: ", t8);
  wlogx("  largura ", (uint64_t)(uint32_t)m->s.w);
  wlogx("  altura ", (uint64_t)(uint32_t)m->s.h);
}

/* Pop-up aberto logo depois de um clique na bandeja (o menu do programa):
 * vai num painel sem moldura com o canto de baixo onde o mouse clicou,
 * dentro da tela do clique. O programa so conhece a tela principal e
 * calcula o menu por la; o painel fica no ponto do clique de qualquer
 * jeito, e scr_dx/dy mantem o GetCursorPos nas coordenadas dele. */
static void tray_menu_pos(struct wgui* g, struct wwin* main) {
  int sw = 0, sh = 0, pw = 0, ph = 0, lo, hi, x, y;
  g->req_panel = 0;
  g->canvas_panel = 0;
  g->canvas_transp = 0;
  g->scr_dx = g->scr_dy = 0;
  if (!g->tray_at || wnow_ms() - g->tray_at > 3000 || !win_popup(main) || !win_menu_like(main)) return;
  k_win_size(&sw, &sh);
  if (k_win_primary(&pw, &ph) != 0 || pw <= 0 || pw > sw) pw = sw;
  lo = g->tray_cx >= pw ? pw : 0;
  hi = g->tray_cx >= pw ? sw : pw;
  x = g->tray_cx;
  y = g->tray_cy - main->s.h;
  if (x + main->s.w > hi) x = hi - main->s.w;
  if (x < lo) x = lo;
  if (y < 0) y = 0;
  g->req_panel = 1;
  g->req_x = x;
  g->req_y = y;
  g->canvas_panel = 1;
  g->scr_dx = main->x;
  g->scr_dy = main->y;
  g->tray_at = 0;
}

/* Titulo do WIN (CP850, sem os '&' dos atalhos) em g->req_title. */
static void req_title_of(struct wgui* g, struct wwin* w) {
  int i, n8 = 0;
  if (w->text) n8 = title_850(w->text, g->req_title, (int)sizeof(g->req_title) - 1);
  g->req_title[n8] = 0;
  for (i = 0; i < n8; i++)
    if (g->req_title[i] == '&') g->req_title[i] = ' ';
}

/* Janela que ganha janela do WIN propria: de topo, de aplicativo, sem dona
 * (dialogos e MessageBox tem dona e ficam por cima da dela) e nao pop-up. */
/* Dialogo de topo: barra de titulo e classe #32770 (DialogBox, MessageBox),
 * ou formulario de aplicativo com dona sem borda de redimensionar ou com
 * WS_EX_DLGMODALFRAME (bsDialog/bsSingle do Delphi; o principal do Delphi tem
 * a mesma dona, o TApplication, mas tem WS_THICKFRAME). */
#define WS_THICKFRAME_ 0x00040000u
static int win_is_dialog(const struct wwin* w) {
  if (w->parent || win_popup((struct wwin*)w) || (w->style & WS_CAPTION) != WS_CAPTION || !w->cls) return 0;
  if (w->cls->kind == CK_DIALOG) return 1;
  return w->cls->kind == CK_APP && w->owner && (!(w->style & WS_THICKFRAME_) || (w->exstyle & 1u));
}
/* Formulario secundario do Delphi (dono = TApplication, com WS_THICKFRAME:
 * bsSizeable), como o "Table - CADASTRO" do IBOConsole. Ia desenhado dentro
 * da principal, centrado, com a moldura do WINE; agora ganha janela do WIN
 * propria como os dialogos, no tamanho dele e redimensionavel. A principal
 * do Delphi tambem casa aqui, mas e a canvas_main e o xtra_sync a pula. */
static int win_is_form(const struct wwin* w) {
  return !w->parent && !win_popup((struct wwin*)w) && (w->style & WS_CAPTION) == WS_CAPTION && w->cls &&
         w->cls->kind == CK_APP && w->owner;
}
/* O que a janela do WIN nao tem (GUI_EST_* do so.h), pelos WS_* do Windows:
 * sem WS_MAXIMIZEBOX nao maximiza, sem WS_MINIMIZEBOX nao minimiza, sem
 * WS_THICKFRAME nao muda de tamanho. */
static int win_estilo(const struct wwin* w) {
  int e = 0;
  if (!(w->style & 0x00010000u)) e |= 1; /* WS_MAXIMIZEBOX -> GUI_EST_SEM_MAX */
  if (!(w->style & 0x00020000u)) e |= 2; /* WS_MINIMIZEBOX -> GUI_EST_SEM_MIN */
  if (!(w->style & WS_THICKFRAME_)) e |= 4; /* -> GUI_EST_SEM_RESIZE */
  return e;
}
/* Janela que ganha janela do WIN propria: de topo, de aplicativo, sem dona
 * e nao pop-up; e, num kernel com k_gui_win_open_ex, os dialogos (com a
 * moldura e os botoes do SODOS, no tamanho deles, em vez de desenhados
 * dentro da principal com a moldura do WINE). */
static int wants_xtra(struct wwin* w) {
  if (!w->parent && !w->owner && !win_popup(w) && w->cls && w->cls->kind == CK_APP) return 1;
  return xw.open_ex && (win_is_dialog(w) || win_is_form(w));
}

static void xtra_close(struct wgui* g, struct wxtra* x) {
  struct wwin* w = x->w;
  uint8_t* px;
  if (!w) return;
  x->w = 0; /* pump_events e present_now param de olhar esta */
  __sync_synchronize();
  /* um present_now de outra thread pode estar compondo nesta vaga */
  while (__sync_lock_test_and_set(&g->presenting, 1)) k_futex_wait((volatile int*)&g->presenting, 1, 2);
  px = x->c.px;
  memset(&x->c, 0, sizeof(x->c));
  __sync_lock_release(&g->presenting);
  if (px) k_free(px);
  g->req_id = x->id;
  world_request(g, 4);
  if (g->cur_root == w) g->cur_root = 0;
  if (wine_debug) wlogx("janela a mais do WIN fechada: ", (uint64_t)(uint32_t)x->id);
}

static void xtra_open(struct wgui* g, struct wwin* w) {
  struct wxtra* x = 0;
  struct surf c;
  int i, id, cw = 0, ch = 0;
  for (i = 0; i < 8 && !x; i++)
    if (!g->xtra[i].w) x = &g->xtra[i];
  if (!x) return;
  req_title_of(g, w);
  g->req_w = g->req_h = g->req_estilo = 0; /* 0: o tamanho padrao do WIN */
  /* Sem WS_THICKFRAME o tamanho e o do programa: a janela do jogo do Quake3e
   * (Urban Terror) pedia 1280x720 e o WIN abria no padrao (80% da tela); o
   * OpenGL desenhava 1280x720 num canto, lixo no resto e o rato deslocado. */
  if (xw.open_ex && (win_is_dialog(w) || win_is_form(w) || !(w->style & WS_THICKFRAME_))) {
    g->req_w = w->s.w;
    g->req_h = w->s.h + w->mb;
    g->req_estilo = win_estilo(w);
  }
  id = world_request(g, 3);
  if (id < 0) return;
  xw.size(id, &cw, &ch);
  if (cw < 32 || ch < 32 || !surf_alloc(&c, cw, ch, 1)) {
    g->req_id = id;
    world_request(g, 4);
    return;
  }
  surf_fill(&c, 0, 0, cw, ch, sys_color(15));
  x->id = id;
  x->c = c;
  __sync_synchronize();
  x->w = w; /* por ultimo: a vaga passa a valer */
  w->xhost = 0;
  g->cur_root = w; /* o WIN da o foco a janela nova */
  top_resize(w, cw, ch, 0);
  if (wine_debug) wlogx("janela a mais do WIN aberta: ", (uint64_t)(uint32_t)id);
}

/* Fecha as janelas a mais cujas donas sumiram e abre para as novas. */
static void xtra_sync(struct wgui* g) {
  struct wwin* v[32];
  int i, n;
  for (i = 0; i < 8; i++) {
    struct wwin* w = g->xtra[i].w;
    if (w && (w->destroyed || !w->visible)) xtra_close(g, &g->xtra[i]);
  }
  /* so ao lado de uma principal de verdade (nao do menu da bandeja) */
  if (!xw_ok() || !g->canvas_open || g->canvas_panel || !g->canvas_main || win_popup(g->canvas_main)) return;
  n = visible_tops(g, v, 32);
  for (i = 0; i < n; i++)
    if (v[i] != g->canvas_main && !xtra_of(g, v[i]) && wants_xtra(v[i])) xtra_open(g, v[i]);
}

/* Abre, troca ou fecha a janela do WIN conforme as janelas de topo visiveis. */
static void canvas_update(struct wgui* g) {
  struct wwin* v[32];
  int n;
  xtra_sync(g);
  n = visible_on(g, 0, v, 32);
  struct wwin* main = 0;
  struct wwin* popup = 0;
  struct wwin* before = g->canvas_main;
  int i;
  if (g->canvas_main && (!g->canvas_main->visible || g->canvas_main->destroyed)) g->canvas_main = 0;
  if (!n && g->canvas_open && !g->canvas_panel) {
    /* A principal sumiu e sobrou uma janela a mais de aplicativo: ela passa a
     * principal. O Quake3e (Urban Terror) mostra o console dele primeiro (a
     * principal), a janela do jogo nasce ao lado como janela a mais e o console
     * se esconde no fim do Com_Init. So a principal tem a entrada crua
     * (k_gui_raw): na janela a mais as teclas chegavam sem scancode e sem
     * soltar, e nenhuma funcionava no jogo. */
    for (i = 0; i < 8; i++) {
      struct wwin* w = g->xtra[i].w;
      if (w && w->visible && !w->destroyed && !w->parent && !w->owner && !win_popup(w) && w->cls &&
          w->cls->kind == CK_APP) {
        xtra_close(g, &g->xtra[i]);
        world_request(g, 2); /* reabre a principal no tamanho dela */
        g->canvas_open = 0;
        n = visible_on(g, 0, v, 32);
        if (wine_debug) wlog("janela a mais virou a principal", 0);
        break;
      }
    }
  }
  if (!n) {
    if (g->canvas_open) {
      world_request(g, 2);
      g->canvas_open = 0;
    }
    g->canvas_main = 0;
    g->max_seen = 0;
    return;
  }
  /* Um pop-up so fica de principal enquanto nao ha janela de verdade. O
   * balao "Restore pages?" do Chrome aparecia antes da janela do navegador e
   * virava a principal: esticado na janela do WIN, com o titulo dele, e o
   * navegador desenhado dentro, com moldura e "x". Quando a de verdade
   * aparece, ela assume e o pop-up volta ao tamanho que o programa pediu.
   * Dialogo do proprio pop-up (MessageBox de um programa cuja janela e um
   * pop-up sem titulo) nao conta: a principal continua a mesma. */
  main = main_pick(v, n);
  if (g->canvas_main && win_popup(g->canvas_main) && !win_popup(main) && win_top(main->owner) != g->canvas_main) {
    popup = g->canvas_main;
    popup->z = ++g->zseq; /* por cima da nova principal, que cobre a janela do WIN */
    g->canvas_main = 0;
  }
  main = g->canvas_main ? g->canvas_main : main_pick(v, n);
  /* o menu da bandeja estava aberto num painel e apareceu janela de verdade */
  if (g->canvas_open && g->canvas_panel && !win_popup(main)) {
    world_request(g, 2);
    g->canvas_open = 0;
  }
  if (g->canvas_open && main != g->canvas_main &&
      (main->s.w > g->canvas.w || main->s.h > g->canvas.h || main->s.w < g->canvas.w / 2)) {
    world_request(g, 2); /* a nova principal nao cabe (ou sobra demais): reabre */
    g->canvas_open = 0;
  }
  g->canvas_main = main;
  if (wine_debug && main != before) main_log(main);
  if (popup && popup->ask_w > 0 && popup->ask_h > 0) top_resize(popup, popup->ask_w, popup->ask_h, 0);
  /* a janela do WIN continua aberta: a nova principal ocupa a area toda */
  if (popup && g->canvas_open && (main->s.w != g->canvas.w || main->s.h != g->canvas.h))
    top_resize(main, g->canvas.w, g->canvas.h, 0);
  if (!g->canvas_open) {
    int cw = 0, ch = 0;
    int i2, n8 = 0;
    g->req_w = main->s.w;
    g->req_h = main->s.h + main->mb;
    if (main->text) n8 = title_850(main->text, g->req_title, (int)sizeof(g->req_title) - 1);
    g->req_title[n8] = 0;
    for (i2 = 0; i2 < n8; i2++)
      if (g->req_title[i2] == '&') g->req_title[i2] = ' ';
    tray_menu_pos(g, main);
    if (world_request(g, 1) != 0) return;
    k_gui_size(&cw, &ch);
    if (cw < main->s.w) cw = main->s.w;
    if (ch < main->s.h + main->mb) ch = main->s.h + main->mb;
    if (g->canvas.px) k_free(g->canvas.px);
    if (!surf_alloc(&g->canvas, cw, ch, 1)) return;
    g->canvas_open = 1;
    /* a janela do WIN pode abrir maior que a pedida: a principal ocupa a
     * area toda (antes ficava no meio, com margem embaixo e dos lados) */
    /* Sem WS_THICKFRAME o programa nao espera mudar de tamanho: um jogo pelo
     * Mesa desenhava no tamanho dele num canto, com lixo no resto. */
    if ((main->style & WS_THICKFRAME_) && (main->s.w != cw || main->s.h + main->mb != ch)) top_resize(main, cw, ch, 0);
  } else if (main->text) {
    char t[96];
    int k = title_850(main->text, t, (int)sizeof(t) - 1);
    t[k] = 0;
    k_gui_title(t);
  }
  layout(g);
  for (i = 0; i < n; i++) v[i]->dirty = 1;
  g->canvas_dirty = 1;
}

/* src (RGBA pre-multiplicado, de uma janela em camadas) sobre dst em (dx,dy) */
static void surf_blend_pm(struct surf* dst, int dx, int dy, const struct surf* src) {
  int x, y, x0 = dx < 0 ? -dx : 0, y0 = dy < 0 ? -dy : 0, x1 = src->w, y1 = src->h;
  if (dx + x1 > dst->w) x1 = dst->w - dx;
  if (dy + y1 > dst->h) y1 = dst->h - dy;
  for (y = y0; y < y1; y++) {
    const uint8_t* s = src->px + ((size_t)y * (size_t)src->w + (size_t)x0) * 4;
    uint8_t* d = dst->px + ((size_t)(dy + y) * (size_t)dst->w + (size_t)(dx + x0)) * 4;
    for (x = x0; x < x1; x++, s += 4, d += 4) {
      unsigned a = s[3], k, c, j;
      if (a == 255) {
        d[0] = s[0];
        d[1] = s[1];
        d[2] = s[2];
        d[3] = 255;
      } else if (a) {
        k = 255 - a;
        for (j = 0; j < 3; j++) {
          c = s[j] + (d[j] * k + 127) / 255;
          d[j] = (uint8_t)(c > 255 ? 255 : c);
        }
        /* alfa tambem (so conta no painel transparente; no opaco fica 255) */
        c = a + (d[3] * k + 127) / 255;
        d[3] = (uint8_t)(c > 255 ? 255 : c);
      }
    }
  }
}
/* Canvas do painel transparente: composto pre-multiplicado (fundo 0), vai
 * para o k_gui_pixels com o alfa direto, como o WIN mistura. */
static void surf_unpremul(struct surf* s) {
  size_t i, n = (size_t)s->w * (size_t)s->h;
  uint8_t* p = s->px;
  for (i = 0; i < n; i++, p += 4) {
    unsigned a = p[3], j, c;
    if (a == 255 || !a) continue;
    for (j = 0; j < 3; j++) {
      c = (p[j] * 255u + a / 2) / a;
      p[j] = (uint8_t)(c > 255 ? 255 : c);
    }
  }
}

static void compose_on(struct wgui* g, struct wwin* root) {
  struct wwin* v[32];
  int n, i;
  struct surf* cv = scr_canvas(g, root);
  int clear = !root && g->canvas_panel && g->canvas_transp;
  if (root ? !xtra_of(g, root) : !g->canvas_open) return;
  if (!cv->px) return;
  n = visible_on(g, root, v, 32);
  layout_on(g, root);
  /* Fundo cinza so se a principal nao cobre o canvas todo (o Claude e
   * outros apps ocupam a tela toda: pintar de cinza e cobrir de novo
   * custava uma copia a mais por quadro). No painel transparente (menu da
   * bandeja) o fundo e invisivel: aparece o desktop atras. */
  if (clear)
    memset(cv->px, 0, (size_t)cv->w * (size_t)cv->h * 4u);
  else if (!n || v[0] != scr_main(g, root) || v[0]->cx > 0 || v[0]->cy > 0 || v[0]->cx + v[0]->s.w < cv->w ||
           v[0]->cy + v[0]->s.h < cv->h)
    surf_fill(cv, 0, 0, cv->w, cv->h, sys_color(15));
  for (i = 0; i < n; i++) {
    struct wwin* w = v[i];
    if (w->framed) {
      int l = w->cx - FRAME_BORDER, t = w->cy - w->mb - FRAME_TITLE - FRAME_BORDER;
      int r = w->cx + w->s.w + FRAME_BORDER, b = w->cy + w->s.h + FRAME_BORDER;
      struct rect tr = {l + 10, t + 1, r - 34, t + FRAME_TITLE};
      wchar16 x[2] = {'x', 0};
      struct rect xr = {r - 34, t + 1, r - 1, t + FRAME_TITLE};
      surf_fill(cv, l + 4, t + 4, r + 4, b + 4, 0x909090); /* sombra */
      surf_fill(cv, l, t, r, b, 0xFFFFFF);
      surf_fill(cv, l, t, r, t + 1, 0x707070);
      surf_fill(cv, l, b - 1, r, b, 0x707070);
      surf_fill(cv, l, t, l + 1, b, 0x707070);
      surf_fill(cv, r - 1, t, r, b, 0x707070);
      if (w->text) text_box(cv, 0, &tr, w->text, -1, 0, 0, DT_SINGLELINE | DT_VCENTER);
      text_box(cv, 0, &xr, x, 1, 0x404040, 0, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    }
    if (w->layered) surf_blend_pm(cv, w->cx, w->cy, &w->s);
    else surf_blit(cv, w->cx, w->cy, w->s.w, w->s.h, &w->s, 0, 0, w->s.w, w->s.h, 0);
    if (w->mb) menubar_paint(g, cv, w);
  }
  menupop_paint(g, cv, root); /* menu aberto por cima de tudo */
  if (clear) surf_unpremul(cv);
  if (!root) g->canvas_dirty = 0;
}

/* Mandar para a tela recompoe o desktop com a trava do kernel: limitado a
 * ~1/4 do tempo (se custou 40 ms, a proxima so sai 120 ms depois); o que
 * chegar antes sai pelo laco de mensagens. */
/* Um present por vez: o Chromium tem varias threads com laco de mensagens
 * e todas chamam paint_dirty/present. Duas juntas = uma pintava o canvas de
 * cinza (compose) enquanto a outra mandava o mesmo canvas para a tela: o
 * Claude piscava com faixas cinza (#F0F0F0) no lugar do conteudo. Quem chega
 * com outro present em andamento so marca present_pending (sai na proxima
 * volta do laco). */
static void present_now(struct wgui* g) {
  uint64_t t0;
  if (__sync_lock_test_and_set(&g->presenting, 1)) {
    g->present_pending = 1;
    return;
  }
  t0 = wnow_ms();
  g->present_pending = 0;
  if (g->canvas_open && g->canvas.px) {
    compose_on(g, 0);
    k_gui_pixels(0, 0, g->canvas.w, g->canvas.h, g->canvas.px, g->canvas.w * 4);
    k_gui_present();
  }
  {
    int i;
    for (i = 0; i < 8; i++) {
      struct wxtra* x = &g->xtra[i];
      if (!x->w || !x->c.px) continue;
      compose_on(g, x->w);
      xw.pixels(x->id, 0, 0, x->c.w, x->c.h, x->c.px, x->c.w * 4);
      xw.present(x->id);
    }
  }
  g->present_cost = (uint32_t)(wnow_ms() - t0);
  g->present_at = wnow_ms();
  __sync_lock_release(&g->presenting);
}
static uint64_t present_next(struct wgui* g) {
  uint32_t gap = g->present_cost * 3u;
  if (gap < 30) gap = 30;
  if (gap > 1000) gap = 1000;
  return g->present_at + gap;
}
static void present(struct wgui* g) {
  if (!scr_any(g)) return;
  if (wnow_ms() < present_next(g)) {
    g->present_pending = 1;
    return;
  }
  present_now(g);
}

/* w = 0: so recompor/apresentar (algo foi desenhado direto num DC). */
void win_invalidate(struct wwin* w) {
  struct wgui* g = gui_get();
  struct wwin* t = win_top(w);
  if (!g) return;
  if (t) t->dirty = 1;
  else g->present_pending = 1;
  wsignal_global();
}

/* ---------- pintura ---------- */
static void paint_tree(struct wwin* w) {
  struct wwin* c;
  if (!w->visible || w->destroyed) return;
  if (wine_debug >= 2) {
    static int n;
    if (n < 400) {
      char t8[48];
      int k = w->cls && (uintptr_t)w->cls->name >= 0x10000 ? wutf16_to_8(w->cls->name, -1, t8, 47) : 0;
      t8[k] = 0;
      n++;
      wlog("pinta ", t8);
    }
  }
#ifdef __i386__
  if (wine_debug && w->cls && (uintptr_t)w->cls->name >= 0x10000 &&
      (wcs_ieq8(w->cls->name, "TEdit") || wcs_ieq8(w->cls->name, "TPageControl"))) {
    static int spied;
    if (spied++ < 2) { /* SET WINE32TRACE=2: as chamadas do desenho dele no log */
      extern volatile int pe_trace_spy;
      wlog("WM_PAINT espiado: ", w->cls->name[1] == 'E' ? "TEdit" : "TPageControl");
      pe_trace_spy = 1;
      wsend(w, WM_PAINT, 0, 0);
      pe_trace_spy = 0;
      wlog("fim do WM_PAINT espiado", 0);
    } else {
      wsend(w, WM_PAINT, 0, 0);
    }
  } else
#endif
  wsend(w, WM_PAINT, 0, 0);
  for (c = w->child; c; c = c->sibling) paint_tree(c);
}
static void paint_dirty(struct wgui* g) {
  struct wwin* v[32];
  int n = visible_tops(g, v, 32), i, any = 0;
  for (i = 0; i < n; i++)
    if (v[i]->dirty && v[i]->thread == me()) {
      v[i]->dirty = 0;
      paint_tree(v[i]);
      any = 1;
    }
  if (any || g->present_pending || g->canvas_dirty) present(g);
}

/* ---------- criacao ---------- */
struct wwin* win_create(DWORD ex, const wchar16* cls, const wchar16* title, DWORD style, int x, int y, int cw,
                        int ch, struct wwin* parent, uintptr_t id, void* param) {
  struct wgui* g = gui_get();
  struct wclass* c;
  struct wwin* w;
  int zero = 0;
  struct {
    void* param;
    HANDLE inst, menu, parent;
    int cy, cx, y, x;
    int32_t style;
    const wchar16* name;
    const wchar16* cls;
    DWORD ex;
  } cs;
  if (!g || !cls) {
    wlogx(!g ? "CreateWindow: sem GUI nesta thread, classe " : "CreateWindow: sem classe ", (uintptr_t)cls);
    return 0;
  }
  c = class_find(g, cls);
  if (!c) c = class_builtin(g, cls);
  if (!c) {
    if (wine_debug && (uintptr_t)cls >= 0x10000) {
      char n8[64];
      int k = wutf16_to_8(cls, -1, n8, 63);
      n8[k] = 0;
      wlog("CreateWindow: classe desconhecida ", n8);
    }
    if (wine_debug && (uintptr_t)cls < 0x10000) wlogx("CreateWindow: atomo de classe desconhecido ", (uintptr_t)cls);
    wset_lasterr(1407); /* ERROR_CANNOT_FIND_WND_CLASS */
    return 0;
  }
  w = (struct wwin*)wzalloc(sizeof(*w));
  if (!w) return 0;
  w->magic = WIN_MAGIC;
  w->cls = c;
  w->proc = c->proc;
  w->style = style;
  w->exstyle = ex;
  w->id = id;
  w->enabled = !(style & WS_DISABLED);
  w->thread = me();
  w->tid = (DWORD) * (uintptr_t*)(wteb() + TEB_TID);
  w->pid = (DWORD) * (uintptr_t*)(wteb() + TEB_PID);
  w->cur = -1;
  w->pmax = 100;
  /* De topo pedida com tamanho 0 (nao CW_USEDEFAULT): no Windows nao aparece.
   * A janela do TApplication do Delphi nasce assim (0x0 no meio da tela) e
   * aqui virava a principal, 640x480 e em branco, no lugar do formulario. */
  if (!(parent && (style & WS_CHILD)) && cw != (int)0x80000000 && (cw <= 0 || ch <= 0)) {
    zero = 1;
    cw = 1;
    ch = 1;
  }
  if (cw == (int)0x80000000 || cw <= 0) cw = parent ? 0 : 640;
  if (ch == (int)0x80000000 || ch <= 0) ch = parent ? 0 : 480;
  if (x == (int)0x80000000) x = 0;
  if (y == (int)0x80000000) y = 0;
  w->x = x;
  w->y = y;
  w->w = cw;
  w->h = combo_closed_h(w, ch);
  if (title && (uintptr_t)title >= 0x10000) w->text = wcs_dup(title);
  else if (title) w->res_id = (uintptr_t)title; /* ordinal: recurso (icone/bitmap do static) */
  w->dc.magic = DC_MAGIC;
  w->dc.win = w;
  w->dc.brush = &g->stock[0];
  w->dc.pen = &g->stock[7];
  w->dc.font = &g->stock[17];
  w->dc.bk_color = 0xFFFFFF;
  w->dc.bk_mode = 2;
  if (parent && (style & WS_CHILD)) {
    struct wwin** pp;
    w->parent = parent;
    wlock();
    for (pp = &parent->child; *pp; pp = &(*pp)->sibling) {
    }
    *pp = w;
    w->next = g->wins;
    g->wins = w;
    xwin_add_locked(w, g);
    wunlock();
  } else {
    /* de topo: janelas normais de aplicativo tem moldura do Windows no tamanho */
    if (c->kind == CK_APP && (style & WS_CAPTION) == WS_CAPTION) {
      w->w = cw - 16 > 80 ? cw - 16 : cw;
      w->h = ch - 39 > 60 ? ch - 39 : ch;
    }
    w->ask_w = zero ? 0 : w->w;
    w->ask_h = zero ? 0 : w->h;
    w->owner = parent;
    w->z = ++g->zseq;
    if (!surf_alloc(&w->s, w->w, w->h, 1)) {
      wlogx("CreateWindow: sem memoria para a superficie, largura ", (uint64_t)(uint32_t)w->w);
      wlogx("  altura ", (uint64_t)(uint32_t)w->h);
      k_free(w);
      return 0;
    }
    if (ex & WS_EX_LAYERED) { /* no Windows so aparece quando ganha pixels (UpdateLayeredWindow) */
      w->layered = 1;
      memset(w->s.px, 0, (size_t)w->s.w * (size_t)w->s.h * 4);
    } else {
      surf_fill(&w->s, 0, 0, w->s.w, w->s.h, sys_color(15));
    }
    wlock();
    w->next = g->wins;
    g->wins = w;
    xwin_add_locked(w, g);
    wunlock();
  }
  /* menu da janela de topo: o hMenu do CreateWindowEx ou o lpszMenuName da
   * classe (o WinRAR, o Bloco de Notas do Windows...) */
  if (!(parent && (style & WS_CHILD))) {
    typedef BOOL(WINAPI * setmenu_fn)(HANDLE, HANDLE);
    typedef HANDLE(WINAPI * loadmenu_fn)(HANDLE, const wchar16*);
    setmenu_fn sm = (setmenu_fn)builtin_lookup("SetMenu");
    loadmenu_fn lm = (loadmenu_fn)builtin_lookup("LoadMenuW");
    HANDLE menu = (HANDLE)id;
    if (!menu && c->menu_name && lm) menu = lm(c->menu_inst, c->menu_name);
    if (menu && sm) sm((HANDLE)w, menu);
  }
  memset(&cs, 0, sizeof(cs));
  cs.param = param;
  cs.parent = parent;
  cs.cx = w->w;
  cs.cy = w->h;
  cs.x = x;
  cs.y = y;
  cs.style = (int32_t)style;
  cs.name = title;
  cs.cls = cls;
  cs.ex = ex;
  if (wine_debug && !parent && w->text) {
    char t8[96];
    int k = wutf16_to_8(w->text, -1, t8, 95);
    t8[k] = 0;
    wlog("CreateWindow ", t8);
  }
  if (wine_debug >= 3 && parent && (uintptr_t)cls >= 0x10000) { /* filhas: classe, tipo, posicao */
    char t8[64];
    int k = wutf16_to_8(cls, -1, t8, 63);
    t8[k] = 0;
    wlog("CreateWindow filha da classe ", t8);
    wlogx("  tipo ", (uint64_t)c->kind);
    wlogx("  estilo ", style);
    wlogx("  x<<32|y ", (uint64_t)(uint32_t)x << 32 | (uint32_t)y);
    wlogx("  cx<<32|cy ", (uint64_t)(uint32_t)w->w << 32 | (uint32_t)w->h);
  }
  if (!wsend(w, WM_NCCREATE, 0, (intptr_t)&cs) || wsend(w, WM_CREATE, 0, (intptr_t)&cs) == -1) {
    if (wine_debug) wlogx("CreateWindow: o programa recusou no WM_NCCREATE/WM_CREATE, estilo ", style);
    win_destroy(w);
    return 0;
  }
  /* Como o Windows: depois do WM_CREATE a filha recebe WM_SIZE e WM_MOVE. O
   * Delphi so reorganiza os filhos (Realign/AlignControls) no WM_SIZE; o
   * caderno de paginas do Inno Setup (TNewNotebook) nasce ja no tamanho final
   * e, sem isto, a pagina ativa ficava 0x0: a licenca, o "I accept" e o
   * resto da pagina nao apareciam. (As de topo recebem no win_show.) */
  if (w->parent) {
    wsend(w, WM_SIZE, 0, ((intptr_t)w->h << 16) | (w->w & 0xFFFF));
    wsend(w, WM_MOVE, 0, ((intptr_t)w->y << 16) | (w->x & 0xFFFF));
  }
  if (style & WS_VISIBLE) {
    w->visible = 0;
    win_show(w, 1);
  }
  return w;
}

void win_destroy(struct wwin* w) {
  struct wgui* g = gui_get();
  struct wtimer** tp;
  struct wwin* c;
  if (!w || w->destroyed) return;
  /* filhas primeiro */
  for (c = w->child; c; c = c->sibling) win_destroy(c);
  if (wine_debug && !w->parent) wlogx("janela de topo destruida, hwnd ", (uint64_t)(uintptr_t)w);
  wsend(w, WM_DESTROY, 0, 0);
  wsend(w, WM_NCDESTROY, 0, 0);
  w->destroyed = 1;
  w->visible = 0;
  wlock();
  {
    int i;
    for (i = 0; i < nxwins; i++)
      if (xwins[i].w == w) xwins[i].w = 0;
  }
  for (tp = &g->timers; *tp;) {
    if ((*tp)->win == w) {
      struct wtimer* t = *tp;
      *tp = t->next;
      k_free(t);
    } else {
      tp = &(*tp)->next;
    }
  }
  if (w->parent) {
    struct wwin** pp;
    for (pp = &w->parent->child; *pp; pp = &(*pp)->sibling)
      if (*pp == w) {
        *pp = w->sibling;
        break;
      }
    if (win_top(w)->focus == w) win_top(w)->focus = 0;
  }
  if (g->capture == w) {
    g->capture = 0;
    g->capture_expl = 0;
  }
  if (g->active == w) g->active = active_after(g, w);
  /* A superficie (largura x altura x 4 na arena baixa) ficava ate o fim do
   * processo: o navegador do Chrome cria e destroi pop-ups o tempo todo
   * (dicas, cartao da aba, balao de status, menus) e a arena acabava depois
   * de um tempo de video; ai nem thread nova ele conseguia criar e fechava
   * (30/11/2026). A estrutura da janela fica (HWND velho continua
   * reconhecivel como destruido); sem px, dc_surf/surf_* nao desenham. */
  {
    uint8_t* px = w->s.foreign ? 0 : w->s.px;
    if (px) {
      w->s.px = 0;
      w->s.w = 0;
      w->s.h = 0;
    }
    wunlock();
    if (px) k_free(px);
  }
  if (!w->parent) {
    /* a dona volta a valer (modal) */
    canvas_update(g);
    win_invalidate(0);
  } else {
    win_invalidate(w->parent);
  }
}

/* Quem fica ativa (recebe o teclado) quando w some: a dona, senao a principal. */
static struct wwin* active_after(struct wgui* g, struct wwin* w) {
  struct wwin* o = w->owner ? win_top(w->owner) : 0;
  if (o && o != w && o->visible && !o->destroyed) return o;
  return g->canvas_main && g->canvas_main != w && !g->canvas_main->destroyed ? g->canvas_main : 0;
}

/* activate = 0: SW_SHOWNOACTIVATE/SW_SHOWNA/SWP_NOACTIVATE. Os pop-ups do
 * Chromium (menu, lista do omnibox, balao) aparecem assim e com
 * WS_EX_NOACTIVATE: antes viravam a janela ativa e o teclado ia para eles
 * (digitar na barra de enderecos parava ao abrir a lista). */
static void win_show_ex(struct wwin* w, int show, int activate) {
  struct wgui* g = gui_get();
  int was = w->visible;
  w->visible = show != 0;
  if (w->visible == was) return;
  if (wine_debug && !w->parent) {
    char t8[64];
    int k = w->cls && w->cls->name ? wutf16_to_8(w->cls->name, -1, t8, 63) : 0;
    t8[k] = 0;
    wlog(show ? "janela de topo aparece: " : "janela de topo some: ", t8);
  }
  wsend(w, WM_SHOWWINDOW, (uintptr_t)w->visible, 0);
  if (!w->parent) {
    if (w->visible) {
      struct wwin* o = w->owner ? win_top(w->owner) : 0;
      w->z = ++g->zseq;
      /* pop-up ou dialogo: na tela da dona, senao na do ultimo clique */
      w->xhost = o && o != w ? scr_root(g, o) : g->cur_root;
      if (activate && !(w->exstyle & WS_EX_NOACTIVATE)) g->active = w;
      wsend(w, WM_SIZE, 0, ((intptr_t)w->h << 16) | (w->w & 0xFFFF));
      /* Janela de programa que aparece ativa: WM_NCACTIVATE e WM_SETFOCUS,
       * como no Windows. O winit (WordCraft, egui) so se acha com foco com
       * os dois; sem eles o cursor de texto nunca acendia. Fora: pop-ups,
       * dialogos e janela que ja tem um filho com o foco. */
      if (g->active == w && w->proc && w->cls && w->cls->kind == CK_APP && !win_popup(w) &&
          !win_is_dialog(w) && !w->focus) {
        wsend(w, 0x0086, 1, 0); /* WM_NCACTIVATE */
        wsend(w, WM_SETFOCUS, 0, 0);
      }
    } else if (g->active == w) {
      g->active = active_after(g, w);
    }
    canvas_update(g);
    /* pop-up ou dialogo novo desenhado na janela do WIN minimizada (o menu da
     * bandeja do Electron com a janela minimizada): ficava invisivel; a janela
     * volta, como no Windows, onde o pop-up aparece de qualquer jeito. Pop-up
     * so logo depois de um clique na bandeja: a dica "Minimize" do Chromium
     * aparece no mesmo clique do "_" e desfazia o minimizar. */
    if (w->visible && w != g->canvas_main && g->canvas_open && !g->canvas_panel && !xtra_of(g, w) &&
        !scr_root(g, w) && (!win_popup(w) || (g->tray_at && wnow_ms() - g->tray_at < 3000)) &&
        gui_min_op(-1) == 1)
      gui_min_op(0);
  }
  win_invalidate(w->parent ? w->parent : w);
}
void win_show(struct wwin* w, int show) { win_show_ex(w, show, 1); }

void win_set_text(struct wwin* w, const wchar16* t) {
  wchar16* old = w->text;
  w->text = t ? wcs_dup(t) : 0;
  if (old) k_free(old);
  if (!w->parent) {
    struct wgui* g = gui_get();
    if (g->canvas_main == w && g->canvas_open && w->text) {
      char t8[96];
      int k = title_850(w->text, t8, 95);
      t8[k] = 0;
      k_gui_title(t8);
    } else if (w->text && xtra_of(g, w) && xw.title) {
      char t8[96];
      int k = title_850(w->text, t8, 95);
      t8[k] = 0;
      xw.title(xtra_of(g, w)->id, t8);
    }
    g->canvas_dirty = 1;
  }
  win_invalidate(w);
}

int win_get_text(struct wwin* w, wchar16* buf, int n) {
  int len = w->text ? (int)wstrlen16(w->text) : 0;
  if (!buf || n <= 0) return 0;
  if (len >= n) len = n - 1;
  if (len) memcpy(buf, w->text, (size_t)len * 2);
  buf[len] = 0;
  return len;
}

void win_set_focus(struct wwin* w) {
  struct wwin* t = win_top(w);
  struct wwin* old;
  if (!t) return;
  old = t->focus;
  if (old == w) return;
  t->focus = w == t ? 0 : w;
  if (old && !old->destroyed) {
    wsend(old, WM_KILLFOCUS, (uintptr_t)w, 0);
    win_invalidate(old);
  }
  if (w) {
    wsend(w, WM_SETFOCUS, (uintptr_t)old, 0);
    win_invalidate(w);
  }
}

/* ---------- API de janelas ---------- */
static WINAPI HANDLE CreateWindowExW(DWORD ex, const wchar16* cls, const wchar16* title, DWORD style, int x, int y,
                                     int cw, int ch, HANDLE parent, HANDLE menu, HANDLE inst, void* param) {
  struct wwin* pw = win_of(parent);
  (void)inst;
  if (parent == (HANDLE)(intptr_t)-3) { /* HWND_MESSAGE */
    /* Janela so de mensagens: no Windows nunca aparece. O Flutter cria a
     * FLUTTERVIEW assim (WS_CHILD | WS_VISIBLE) e o runner a poe dentro da
     * janela principal com SetParent. Antes ela aparecia sozinha como janela
     * de topo (e virava a principal do WIN) e a do app ficava vazia ao lado.
     * O WS_VISIBLE fica so no estilo: o SetParent a mostra na mae. */
    struct wwin* w = win_create(ex, cls, title, style & ~WS_VISIBLE, x, y, cw, ch, 0, 0, param);
    if (w && (style & WS_VISIBLE)) w->style |= WS_VISIBLE;
    return w;
  }
  return win_create(ex, cls, title, style, x, y, cw, ch, pw, (style & WS_CHILD) ? (uintptr_t)menu : 0, param);
}
static WINAPI HANDLE CreateWindowExA(DWORD ex, const char* cls, const char* title, DWORD style, int x, int y, int cw,
                                     int ch, HANDLE parent, HANDLE menu, HANDLE inst, void* param) {
  wchar16* c = (uintptr_t)cls < 0x10000 ? (wchar16*)cls : wdup8to16(cls);
  wchar16* t = title ? wdup8to16(title) : 0;
  HANDLE h = CreateWindowExW(ex, c, t, style, x, y, cw, ch, parent, menu, inst, param);
  if ((uintptr_t)cls >= 0x10000) k_free(c);
  k_free(t);
  return h;
}
static WINAPI BOOL DestroyWindow(HANDLE h) {
  struct wwin* w = win_of(h);
  if (!w) return 0;
  win_destroy(w);
  return 1;
}
static WINAPI BOOL ShowWindow(HANDLE h, int cmd) {
  struct wwin* w = win_of(h);
  int was;
  if (!w) return 0;
  was = w->visible;
  if (wine_debug && !w->parent) wlogx("ShowWindow de topo, cmd ", (uint64_t)(uint32_t)cmd);
  {
    /* Minimizar e restaurar a principal (a que tem a janela do WIN): o "_" e
     * o restaurar que o Electron sem moldura desenha no titulo chegam aqui
     * pelo WM_SYSCOMMAND. A janela continua visivel para o programa. */
    struct wgui* g = gui_get();
    if (g && w == g->canvas_main && g->canvas_open && !g->canvas_panel) {
      if (cmd == 2 || cmd == 6 || cmd == 7 || cmd == 11) { /* SW_SHOWMINIMIZED, MINIMIZE, SHOWMINNOACTIVE, FORCEMINIMIZE */
        gui_min_op(1);
        return was;
      }
      if ((cmd == 1 || cmd == 5 || cmd == 10) && gui_min_op(-1) == 1) {
        /* SW_SHOWNORMAL, SW_SHOW, SW_SHOWDEFAULT na minimizada: o show() do
         * Electron ("Open" no menu da bandeja) traz a janela de volta */
        gui_min_op(0);
      } else if (cmd == 9) { /* SW_RESTORE: da minimizada volta; da ampliada, tamanho normal */
        if (gui_min_op(-1) == 1) {
          gui_min_op(0);
        } else if (gui_max_op(-1) == 1) {
          gui_max_op(0);
          w->style &= ~0x01000000u; /* WS_MAXIMIZE */
        }
      } else if (cmd == 3) {
        /* so a janela do WIN amplia (o WIN manda o tamanho novo, que vira
         * WM_SIZE SIZE_MAXIMIZED). O SetWindowPos de baixo, num pop-up
         * principal, fechava e reabria a janela do WIN no tamanho da tela. */
        if (gui_min_op(-1) == 1) gui_min_op(0);
        g->max_seen = 1; /* antes do pedido: o WM_SIZE e o SetWindowPos vem logo */
        if (gui_max_op(1) >= 0) {
          w->style |= 0x01000000u; /* WS_MAXIMIZE */
          win_show_ex(w, 1, 1);
          return was;
        }
      }
    }
  }
  if (cmd == 3 && !w->parent && !(w->style & WS_CHILD)) {
    /* SW_SHOWMAXIMIZED: ocupa a area de trabalho. O form principal do
     * Lucrativo (Delphi, WindowState = wsMaximized) nao tem tamanho proprio e
     * ficava 0x0, visivel e ativo mas sem nada na tela. */
    typedef BOOL(WINAPI * swp_fn)(HANDLE, HANDLE, int, int, int, int, DWORD);
    typedef int(WINAPI * gsm_fn)(int);
    swp_fn swp = (swp_fn)builtin_lookup("SetWindowPos");
    gsm_fn gsm = (gsm_fn)builtin_lookup("GetSystemMetrics");
    if (swp && gsm) {
      w->style |= 0x01000000u; /* WS_MAXIMIZE */
      swp(h, 0, 0, 0, gsm(0), gsm(1) - 40, 0x14); /* SWP_NOZORDER|SWP_NOACTIVATE; 40 = barra do WIN, como o SPI_GETWORKAREA */
    }
    /* A janela do WIN do programa tambem amplia: o SetWindowPos nao muda o
     * tamanho da principal (quem muda e o usuario, pela janela do WIN). O
     * form principal do Lucrativo herdava a janela do WIN da tela de abertura
     * (614x312) quando ela ainda estava aberta e ficava preso nesse tamanho.
     * k_gui_max e do build 76: em kernel antigo nao faz nada. */
    if (w->cls && w->cls->kind == CK_APP && !win_is_dialog(w)) {
      typedef int (*gui_max_fn)(int);
      static gui_max_fn gmax;
      static int gmax_tried;
      if (!gmax_tried) {
        gmax_tried = 1;
        gmax = (gui_max_fn)k_dl_sym(0, "k_gui_max", 0);
      }
      if (gmax) gmax(1);
    }
  }
  /* SW_HIDE = 0; SW_SHOWMINNOACTIVE 7, SW_SHOWNA 8, SW_SHOWNOACTIVATE 4 nao ativam */
  win_show_ex(w, cmd != 0, cmd != 4 && cmd != 7 && cmd != 8);
  return was;
}
static WINAPI BOOL UpdateWindow(HANDLE h) {
  struct wwin* w = win_of(h);
  struct wgui* g = gui_get();
  if (!w || !g) return 0;
  serve_sent(g);
  paint_dirty(g);
  return 1;
}
static WINAPI BOOL InvalidateRect(HANDLE h, const struct rect* r, BOOL erase) {
  struct wwin* w = win_of(h);
  (void)r;
  (void)erase;
  if (!h) {
    struct wgui* g = gui_get();
    struct wwin* i;
    for (i = g ? g->wins : 0; i; i = i->next)
      if (!i->parent) i->dirty = 1;
    wsignal_global();
    return 1;
  }
  if (!w) return 0;
  win_invalidate(w);
  return 1;
}
static WINAPI BOOL ValidateRect(HANDLE h, const struct rect* r) {
  (void)h;
  (void)r;
  return 1;
}
static WINAPI BOOL RedrawWindow(HANDLE h, const struct rect* r, HANDLE rgn, DWORD fl) {
  (void)rgn;
  InvalidateRect(h, r, 1);
  if (fl & 0x100) UpdateWindow(h); /* RDW_UPDATENOW */
  return 1;
}
static WINAPI BOOL IsWindow(HANDLE h) { return win_any(h, 0) != 0; }
static WINAPI BOOL IsWindowVisible(HANDLE h) {
  struct wwin* w = win_of(h);
  for (; w; w = w->parent)
    if (!w->visible) return 0;
  return win_of(h) != 0;
}
static WINAPI BOOL IsWindowEnabled(HANDLE h) {
  struct wwin* w = win_of(h);
  return w && w->enabled;
}
static void capture_set(struct wgui* g, struct wwin* nw);
BOOL WINAPI wEnableWindow(HANDLE h, BOOL en) {
  struct wwin* w = win_of(h);
  int was;
  if (!w) return 0;
  was = !w->enabled;
  if (wine_debug && !w->parent && w->enabled != (en != 0))
    wlogx(en ? "EnableWindow de topo: habilita " : "EnableWindow de topo: desabilita ", (uint64_t)(uintptr_t)h);
  if (w->enabled != (en != 0)) {
    struct wgui* g = gui_get();
    /* desabilitar tira a captura do rato dela (WM_CANCELMODE), como o Windows */
    if (!en && g && g->capture && (g->capture == w || win_top(g->capture) == w)) {
      wsend(w, 0x001F /* WM_CANCELMODE */, 0, 0);
      if (g->capture && (g->capture == w || win_top(g->capture) == w)) capture_set(g, 0);
    }
    w->enabled = en != 0;
    if (en) w->style &= ~WS_DISABLED;
    else w->style |= WS_DISABLED;
    wsend(w, WM_ENABLE, (uintptr_t)en, 0);
    win_invalidate(w);
  }
  return was;
}
static WINAPI BOOL GetClientRect(HANDLE h, struct rect* r) {
  struct wwin* w = win_any(h, 0); /* o processo GPU pergunta o da janela do browser */
  if (!w) return 0;
  r->left = r->top = 0;
  r->right = w->w;
  r->bottom = w->h;
  return 1;
}
/* Coordenadas de "tela" = do canvas. Pop-up: a posicao pedida (o Chromium
 * le o GetWindowRect antes de cada UpdateLayeredWindow; com o cx/cy do
 * layout, ainda 0 antes de aparecer, o menu pularia para o canto). */
static void to_screen(struct wwin* w, int* x, int* y) {
  int ax = 0, ay = 0, px, py;
  struct wwin* t = win_top(w);
  struct wgui* g = gui_get();
  win_abs_client(w, &ax, &ay);
  if (t && win_placed(g, t)) {
    placed_pos(g, t, &px, &py);
    *x += ax + px;
    *y += ay + py;
    return;
  }
  *x += ax + (t ? t->cx : 0);
  *y += ay + (t ? t->cy : 0);
}
/* De topo de aplicativo com barra de titulo e dona (formularios e dialogos do
 * Delphi): o CreateWindow e o SetWindowPos tiram 16x39 do tamanho pedido (a
 * moldura do Windows 10); o GetWindowRect tem de devolver o tamanho com ela.
 * Antes devolvia so o cliente, e o Delphi, que le Width pelo GetWindowRect e
 * grava pelo SetWindowPos, encolhia o formulario 16x39 a cada SetBounds (o
 * "Register Server" do IBOConsole abria cortado, 240x247 em vez de 318x376).
 * Sem dona (a principal do Chromium) fica como estava. Em camada
 * (WS_EX_LAYERED) tambem: o CreateWindow e o SetWindowPos descontam a moldura
 * de qualquer janela com titulo, e o form do Delphi com AlphaBlend=True (login
 * do Lucrativo, 05/12/26) encolhia 16x39 a cada SetBounds, de 574x430 a 478x235. */
static int win_nc_std(const struct wwin* w) {
  return !w->parent && w->owner && w->cls && w->cls->kind == CK_APP && (w->style & WS_CAPTION) == WS_CAPTION &&
         w->w + 16 > 80 + 16 && w->h + 39 > 60 + 39;
}
static WINAPI BOOL GetWindowRect(HANDLE h, struct rect* r) {
  struct wwin* w = win_of(h);
  int x = 0, y = 0;
  if (!w) return 0;
  to_screen(w, &x, &y);
  r->left = x;
  r->top = y;
  r->right = x + w->w;
  r->bottom = y + w->h;
  if (win_nc_std(w)) { /* o mesmo que o AdjustWindowRectEx, mais a barra de menus */
    r->left -= 8;
    r->right += 8;
    r->top -= 31 + w->mb;
    r->bottom += 8;
  }
  return 1;
}
static WINAPI BOOL ClientToScreen(HANDLE h, struct point* p) {
  struct wwin* w = win_of(h);
  int x = p->x, y = p->y;
  if (!w) return 0;
  to_screen(w, &x, &y);
  p->x = x;
  p->y = y;
  return 1;
}
static WINAPI BOOL ScreenToClient(HANDLE h, struct point* p) {
  struct wwin* w = win_of(h);
  int x = 0, y = 0;
  if (!w) return 0;
  to_screen(w, &x, &y);
  p->x -= x;
  p->y -= y;
  return 1;
}
static WINAPI int MapWindowPoints(HANDLE from, HANDLE to, struct point* pts, DWORD n) {
  int fx = 0, fy = 0, tx = 0, ty = 0;
  DWORD i;
  struct wwin* a = win_of(from);
  struct wwin* b = win_of(to);
  if (a) to_screen(a, &fx, &fy);
  if (b) to_screen(b, &tx, &ty);
  for (i = 0; i < n; i++) {
    pts[i].x += fx - tx;
    pts[i].y += fy - ty;
  }
  return ((fy - ty) << 16) | ((fx - tx) & 0xFFFF);
}
/* ComboBox fechado (CBS_DROPDOWN/DROPDOWNLIST): no Windows a altura da janela
 * e a da caixa; o cy do CreateWindow/SetWindowPos e o da lista aberta. Sem
 * isso o WinRAR media 220 px no combo de endereco e o rebar ficava enorme. */
static int combo_closed_h(struct wwin* w, int cy) {
  if (w->cls && w->cls->kind == CK_COMBO && (w->style & 3) != 1 && cy > text_height() + 8) return text_height() + 8;
  return cy;
}
static WINAPI BOOL SetWindowPos(HANDLE h, HANDLE after, int x, int y, int cx, int cy, DWORD fl) {
  struct wwin* w = win_of(h);
  (void)after;
  if (!w) return 0;
  if (wine_debug && !w->parent && !(fl & 1)) { /* de topo com tamanho: quem dimensiona a janela principal */
    wlogx("SetWindowPos de topo (cx<<32|cy) ", (uint64_t)(uint32_t)cx << 32 | (uint32_t)cy);
    wlogx("  de ", (uint64_t)(uintptr_t)__builtin_return_address(0));
  }
  if (!w->parent && !(fl & 2)) { /* de topo: a posicao vale para os pop-ups (win_placed) */
    struct wgui* g0 = gui_get();
    w->x = x;
    w->y = y;
    if (g0) g0->canvas_dirty = 1;
  }
  if (w->parent) {
    if (!(fl & 2)) { /* SWP_NOMOVE */
      w->x = x;
      w->y = y;
    }
    if (!(fl & 1) && cx >= 0 && cy >= 0) { /* SWP_NOSIZE */
      w->w = cx;
      w->h = cy = combo_closed_h(w, cy);
      wsend(w, WM_SIZE, 0, ((intptr_t)cy << 16) | (cx & 0xFFFF));
    }
  } else if (!(fl & 1) && (cx > 0 || cy > 0)) {
    /* de topo: o tamanho vale (a principal fica no maximo do tamanho da
     * janela do WIN; as outras, como pedido) */
    struct wgui* g = gui_get();
    /* Medida zerada: o Windows poe o minimo (SM_CXMINTRACK/SM_CYMINTRACK)
     * em vez de recusar. A VCL muda Width e Height em dois SetWindowPos,
     * cada um com a outra medida relida da janela: o form principal do
     * Lucrativo (sem tamanho proprio) pedia 1920x0 e depois 0x1160, e com
     * os dois recusados ficava 0x0 para sempre, sem nada na tela. */
    if (cx < 1) cx = (w->style & WS_CAPTION) == WS_CAPTION ? 136 : 1;
    if (cy < 1) cy = (w->style & WS_CAPTION) == WS_CAPTION ? 39 : 1;
    /* cx/cy do Windows incluem a moldura; aqui a de topo e so o cliente
     * (como no CreateWindow) */
    if (w->cls && w->cls->kind == CK_APP && (w->style & WS_CAPTION) == WS_CAPTION) {
      if (cx - 16 > 80) cx -= 16;
      if (cy - 39 > 60) cy -= 39;
    }
    w->ask_w = cx;
    w->ask_h = cy;
    /* a principal ocupa sempre a janela do WIN inteira (quem muda o tamanho
     * dela e o usuario, pela janela do WIN): o pedido do programa so vale
     * para as outras. O Chromium tira a moldura no WM_NCCALCSIZE e pede o
     * tamanho de fora: sobrava uma faixa vazia embaixo e a direita. */
    /* ampliada pelo WIN (o "[]" do Electron sem moldura): o Chromium pede o
     * tamanho de fora, maior que a janela do WIN, e o reabrir desfazia o
     * ampliar e jogava a janela para o outro monitor */
    if (w == g->canvas_main && g->canvas_open && win_popup(w) && !g->canvas_panel &&
        !g->max_seen && !(w->style & 0x01000000u) && gui_max_op(-1) != 1 &&
        (cx > g->canvas.w || cy > g->canvas.h || cx + 64 < g->canvas.w || cy + 64 < g->canvas.h)) {
      /* pop-up que e a principal (o GTK desenha a propria moldura) e mudou de
       * tamanho: a janela do WIN tinha aberto com o primeiro palpite do
       * programa (o Inkscape pedia 752x291 e depois o tamanho de verdade, e a
       * tela de boas-vindas ficava cortada). Reabre no tamanho novo. */
      world_request(g, 2);
      g->canvas_open = 0;
      top_resize(w, cx, cy, 0);
      canvas_update(g);
      cx = g->canvas_open ? g->canvas.w : cx;
      cy = g->canvas_open ? g->canvas.h : cy;
    } else if (w == g->canvas_main && g->canvas_open) {
      cx = g->canvas.w;
      cy = g->canvas.h;
    } else if (xtra_of(g, w) && xtra_of(g, w)->c.px) { /* idem numa janela a mais */
      cx = xtra_of(g, w)->c.w;
      cy = xtra_of(g, w)->c.h;
    }
    top_resize(w, cx, cy, 0);
    if (!w->parent) g->canvas_dirty = 1;
  }
  if (fl & 0x40) win_show_ex(w, 1, !(fl & 0x10)); /* SWP_SHOWWINDOW; SWP_NOACTIVATE */
  if (fl & 0x80) win_show(w, 0);  /* SWP_HIDEWINDOW */
  win_invalidate(w->parent ? w->parent : w);
  return 1;
}
static WINAPI BOOL MoveWindow(HANDLE h, int x, int y, int cx, int cy, BOOL rep) {
  (void)rep;
  return SetWindowPos(h, 0, x, y, cx, cy, 0);
}
static WINAPI HANDLE GetParent(HANDLE h) {
  struct wwin* w = win_of(h);
  if (!w) return 0;
  return w->parent ? (HANDLE)w->parent : (HANDLE)w->owner;
}
static WINAPI HANDLE GetAncestor(HANDLE h, DWORD how) {
  struct wwin* w = win_of(h);
  if (!w) return 0;
  if (how == 1) return w->parent; /* GA_PARENT */
  return win_top(w);
}
/* Muda a mae (o runner do Flutter: SetParent(FLUTTERVIEW, janela principal)).
 * De topo -> filha: sai do canvas (deixa de ser a principal ou a janela a
 * mais do WIN), a superficie propria e solta (filha desenha na da janela de
 * topo, dc_surf) e aparece na mae se tinha WS_VISIBLE. Filha -> outra mae:
 * troca de lista. Filha -> de topo (p = 0) nao e feito. */
static WINAPI HANDLE SetParent(HANDLE h, HANDLE p) {
  struct wgui* g = gui_get();
  struct wwin* w = win_of(h);
  struct wwin* np = win_of(p);
  struct wwin* old;
  struct wwin* a;
  struct wwin** pp;
  uint8_t* px = 0;
  int was_top;
  if (!w) return 0;
  old = w->parent;
  if (!g || !np || np == old) return (HANDLE)old;
  for (a = np; a; a = a->parent)
    if (a == w) return 0; /* a mae nao pode ser filha dela */
  was_top = !old;
  wlock();
  if (old) {
    for (pp = &old->child; *pp; pp = &(*pp)->sibling)
      if (*pp == w) {
        *pp = w->sibling;
        break;
      }
    if (win_top(old)->focus == w) win_top(old)->focus = 0;
  }
  w->sibling = 0;
  w->parent = np;
  w->owner = 0;
  for (pp = &np->child; *pp; pp = &(*pp)->sibling) {
  }
  *pp = w;
  if (was_top) {
    w->style |= WS_CHILD;
    w->xhost = 0;
    if (!w->s.foreign && w->s.px) {
      px = w->s.px;
      w->s.px = 0;
      w->s.w = 0;
      w->s.h = 0;
    }
  }
  wunlock();
  if (px) k_free(px);
  if (was_top) {
    if (g->canvas_main == w) g->canvas_main = 0;
    if (g->active == w) g->active = win_top(np);
    if (w->style & WS_VISIBLE) w->visible = 1;
    canvas_update(g);
  } else {
    win_invalidate(old);
  }
  win_invalidate(np);
  return (HANDLE)old;
}
static WINAPI BOOL IsChild(HANDLE p, HANDLE h) {
  struct wwin* w = win_of(h);
  for (w = w ? w->parent : 0; w; w = w->parent)
    if (w == (struct wwin*)p) return 1;
  return 0;
}
static WINAPI HANDLE GetWindow(HANDLE h, DWORD cmd) {
  struct wwin* w = win_of(h);
  struct wwin* c;
  if (!w) return 0;
  switch (cmd) {
    case 5: return w->child;          /* GW_CHILD */
    case 2: return w->sibling;        /* GW_HWNDNEXT */
    case 4: return w->owner;          /* GW_OWNER */
    case 3:                           /* GW_HWNDPREV */
      if (!w->parent) return 0;
      for (c = w->parent->child; c; c = c->sibling)
        if (c->sibling == w) return c;
      return 0;
    case 0:                           /* GW_HWNDFIRST */
      return w->parent ? (HANDLE)w->parent->child : (HANDLE)w;
    case 1:                           /* GW_HWNDLAST */
      if (!w->parent) return w;
      for (c = w->parent->child; c && c->sibling; c = c->sibling) {
      }
      return c;
  }
  return 0;
}
static WINAPI HANDLE GetTopWindow(HANDLE h) {
  struct wwin* w = win_of(h);
  return w ? (HANDLE)w->child : 0;
}
static WINAPI int GetDlgCtrlID(HANDLE h) {
  struct wwin* w = win_of(h);
  return w ? (int)w->id : 0;
}
static WINAPI BOOL SetWindowTextW(HANDLE h, const wchar16* t) {
  struct wwin* w = win_of(h);
  if (!w) return 0;
  wsend(w, WM_SETTEXT, 0, (intptr_t)t);
  return 1;
}
/* Janela com procedimento do programa (Delphi ANSI: a TApplication do Inno
 * Setup 5.3): ele espera texto ANSI no WM_SETTEXT/WM_GETTEXT e passa ao
 * DefWindowProcA, que converte. Com UTF-16 o titulo "Setup" ficava "S" e o
 * GetWindowTextA lia lixo: a caixa do fim da instalacao saia com "S??". */
static int win_proc_is_app(struct wwin* w) {
  return w && w->proc && !wine_proc_own(w->proc); /* thunk do Delphi tambem e do programa */
}
static WINAPI BOOL SetWindowTextA(HANDLE h, const char* t) {
  struct wwin* ww = win_of(h);
  if (win_proc_is_app(ww)) {
    wsend(ww, WM_SETTEXT, 0, (intptr_t)(t ? t : ""));
    return 1;
  }
  wchar16* w = wdup8to16(t ? t : "");
  BOOL r = SetWindowTextW(h, w);
  k_free(w);
  return r;
}
static WINAPI int GetWindowTextW(HANDLE h, wchar16* buf, int n) {
  struct wwin* w = win_of(h);
  if (!w || !buf || n <= 0) return 0;
  return (int)wsend(w, WM_GETTEXT, (uintptr_t)n, (intptr_t)buf);
}
/* GetWindowTextA de janela do programa: o buffer ANSI vai direto (o
 * DefWindowProcA do programa grava ANSI). Outras: 0, e o api32.c converte. */
int wget_text_a_app(HANDLE h, char* buf, int n) {
  struct wwin* w = win_of(h);
  if (!win_proc_is_app(w) || !buf || n <= 0) return -1;
  buf[0] = 0;
  wsend(w, WM_GETTEXT, (uintptr_t)n, (intptr_t)buf);
  buf[n - 1] = 0;
  return (int)strlen(buf);
}
static WINAPI int GetWindowTextLengthW(HANDLE h) {
  struct wwin* w = win_of(h);
  return w ? (int)wsend(w, WM_GETTEXTLENGTH, 0, 0) : 0;
}
static WINAPI intptr_t SetWindowLongPtrW(HANDLE h, int idx, intptr_t v) {
  struct wwin* w = win_of(h);
  intptr_t old = 0;
  if (!w) return 0;
  switch (idx) {
    case -21: old = w->userdata; w->userdata = v; break;      /* GWLP_USERDATA */
    case -4: old = (intptr_t)w->proc; w->proc = (wndproc_fn)v; break; /* GWLP_WNDPROC */
    case -16: old = w->style; w->style = (DWORD)v; win_invalidate(w); break;
    case -20: old = w->exstyle; w->exstyle = (DWORD)v; break;
    case -12: old = (intptr_t)w->id; w->id = (uintptr_t)v; break; /* GWLP_ID */
    default:
      if (idx >= 0 && idx + 8 <= WEXTRA - 8) {
        memcpy(&old, w->extra + idx, sizeof(old));
        memcpy(w->extra + idx, &v, sizeof(v));
      }
  }
  return old;
}
static WINAPI intptr_t GetWindowLongPtrW(HANDLE h, int idx) {
  struct wwin* w = win_of(h);
  intptr_t v = 0;
  if (!w) return 0;
  switch (idx) {
    case -21: return w->userdata;
    case -4: return (intptr_t)w->proc;
    case -16: return (intptr_t)(w->style | (w->visible ? WS_VISIBLE : 0) | (w->enabled ? 0 : WS_DISABLED));
    case -20: return w->exstyle;
    case -12: return (intptr_t)w->id;
    case -8: return (intptr_t)w->parent;
    case -6: return 0x400000; /* GWLP_HINSTANCE */
  }
  if (idx >= 0 && idx + 8 <= WEXTRA - 8) memcpy(&v, w->extra + idx, sizeof(v));
  return v;
}
static WINAPI long SetWindowLongW(HANDLE h, int idx, long v) {
  struct wwin* w = win_of(h);
  if (w && idx >= 0 && idx + 4 <= WEXTRA - 8) {
    long old;
    memcpy(&old, w->extra + idx, 4);
    memcpy(w->extra + idx, &v, 4);
    return old;
  }
  return (long)SetWindowLongPtrW(h, idx, v);
}
static WINAPI long GetWindowLongW(HANDLE h, int idx) {
  struct wwin* w = win_of(h);
  if (w && idx >= 0 && idx + 4 <= WEXTRA - 8) {
    long v;
    memcpy(&v, w->extra + idx, 4);
    return v;
  }
  return (long)GetWindowLongPtrW(h, idx);
}
/* Dono da janela. O Chromium (gfx::GetWindowUserData) ignora a janela se o
 * pid nao for o dele, e o WindowImpl::Init da CHECK. Antes a resposta era
 * sempre 0x100 (o primeiro programa do Windows do boot): o Chrome aberto
 * depois do Claude caia ao criar a primeira janela. Handle que nao e janela
 * do WINE (area de trabalho...): como antes. */
static WINAPI DWORD GetWindowThreadProcessId(HANDLE h, DWORD* pid) {
  struct wwin* w = win_any(h, 0);
  if (w && w->pid) {
    if (pid) *pid = w->pid;
    return w->tid;
  }
  if (pid) *pid = 0x100;
  return (DWORD) * (uintptr_t*)(wteb() + TEB_TID);
}
static WINAPI HANDLE SetFocus(HANDLE h) {
  struct wwin* w = win_of(h);
  struct wwin* t;
  HANDLE old;
  if (!w) return 0;
  t = win_top(w);
  old = t->focus;
  if (wine_debug && !w->parent) { /* DIAG-FOCO */
    struct wmod* mm = pe_from_addr((uintptr_t)__builtin_return_address(0));
    wlogx("SetFocus de topo, hwnd ", (uint64_t)(uintptr_t)h);
    wlog("  chamado por ", mm ? mm->name : "?");
  }
  win_set_focus(w);
  return old;
}
static WINAPI HANDLE GetFocus(void) {
  struct wgui* g = gui_get();
  struct wwin* a = g ? g->active : 0;
  if (!a) return 0;
  return a->focus ? (HANDLE)a->focus : (HANDLE)a;
}
static WINAPI HANDLE GetActiveWindow(void) {
  struct wgui* g = gui_get();
  return g ? g->active : 0;
}
static WINAPI HANDLE SetActiveWindow(HANDLE h) {
  struct wgui* g = gui_get();
  struct wwin* w = win_of(h);
  HANDLE old = g ? g->active : 0;
  if (wine_debug) wlogx("SetActiveWindow/Foreground, hwnd ", (uint64_t)(uintptr_t)h); /* DIAG-FOCO */
  if (w && g) {
    g->active = win_top(w);
    g->active->z = ++g->zseq;
    g->canvas_dirty = 1;
  }
  return old;
}
static WINAPI BOOL SetForegroundWindow(HANDLE h) {
  SetActiveWindow(h);
  return 1;
}
static WINAPI BOOL BringWindowToTop(HANDLE h) {
  SetActiveWindow(h);
  return 1;
}
static WINAPI HANDLE GetForegroundWindow(void) { return GetActiveWindow(); }
static WINAPI HANDLE GetDesktopWindow(void) { return (HANDLE)(uintptr_t)0x10010; }
static WINAPI HANDLE GetShellWindow(void) { return (HANDLE)(uintptr_t)0x10014; }
/* A principal responde pelo estado da janela do WIN (o usuario tambem
 * amplia e minimiza por ela); o Electron decide pelo IsZoomed se o botao do
 * titulo amplia ou restaura. As outras pelo WS_MAXIMIZE do ShowWindow. */
static int win_is_canvas_main(struct wwin* w) {
  struct wgui* g = w ? gui_get() : 0;
  return g && w == g->canvas_main && g->canvas_open && !g->canvas_panel;
}
static WINAPI BOOL IsIconic(HANDLE h) {
  struct wwin* w = win_of(h);
  return w && win_is_canvas_main(w) && gui_min_op(-1) == 1;
}
static WINAPI BOOL IsZoomed(HANDLE h) {
  struct wwin* w = win_of(h);
  int r;
  if (!w || w->parent) return 0;
  if (win_is_canvas_main(w) && (r = gui_max_op(-1)) >= 0) return r == 1;
  return (w->style & 0x01000000u) != 0; /* WS_MAXIMIZE */
}
static WINAPI HANDLE FindWindowExW(HANDLE parent, HANDLE after, const wchar16* cls, const wchar16* title) {
  struct wgui* g = gui_get();
  struct wwin* w;
  (void)parent;
  (void)after;
  for (w = g ? g->wins : 0; w; w = w->next) {
    if (w->destroyed || w->parent) continue;
    if (title && (!w->text || !wcs_ieq(w->text, title))) continue;
    if (cls && (uintptr_t)cls >= 0x10000 && (uintptr_t)w->cls->name >= 0x10000 && !wcs_ieq(w->cls->name, cls)) continue;
    return w;
  }
  return 0;
}
static WINAPI HANDLE FindWindowW(const wchar16* cls, const wchar16* title) { return FindWindowExW(0, 0, cls, title); }
typedef BOOL (WINAPI * enum_fn)(HANDLE, intptr_t);
static WINAPI BOOL EnumChildWindows(HANDLE p, enum_fn fn, intptr_t lp) {
  struct wwin* w = win_of(p);
  struct wwin* c;
  if (!w) return 0;
  for (c = w->child; c; c = c->sibling)
    if (!fn(c, lp)) break;
  return 1;
}
static WINAPI BOOL EnumWindows(enum_fn fn, intptr_t lp) {
  struct wgui* g = gui_get();
  struct wwin* w;
  for (w = g ? g->wins : 0; w; w = w->next)
    if (!w->parent && !w->destroyed && !fn(w, lp)) break;
  return 1;
}
static WINAPI HANDLE GetCapture(void) {
  struct wgui* g = gui_get();
  return g ? g->capture : 0;
}
/* Troca a captura do rato e avisa quem perdeu (WM_CAPTURECHANGED, lParam =
 * a nova), como o Windows. O WPF so larga a captura dele com esse aviso: sem
 * ele, o botao INSTALL do ZLauncher (Point Blank) seguia "apertado" depois de
 * abrir o contrato, pedia SetCapture de novo a cada clique, e o OK do
 * contrato soltava o botao no INSTALL: um contrato novo por OK. */
static void capture_set(struct wgui* g, struct wwin* nw) {
  struct wwin* old;
  wlock();
  old = g->capture;
  g->capture = nw;
  g->capture_expl = nw != 0;
  wunlock();
  if (old && old != nw && !old->destroyed) wsend(old, 0x0215 /* WM_CAPTURECHANGED */, 0, (intptr_t)(uintptr_t)nw);
}
static WINAPI HANDLE SetCapture(HANDLE h) {
  struct wgui* g = gui_get();
  HANDLE old = g ? g->capture : 0;
  if (g) capture_set(g, win_of(h));
  if (wine_debug) wlogx("SetCapture ", (uint64_t)(uintptr_t)h); /* DIAG-FOCO */
  return old;
}
static WINAPI BOOL ReleaseCapture(void) {
  struct wgui* g = gui_get();
  if (g && wine_debug && g->capture) wlogx("ReleaseCapture, estava em ", (uint64_t)(uintptr_t)g->capture); /* DIAG-FOCO */
  if (g) capture_set(g, 0);
  return 1;
}
/* As de topo da thread (o ShowDialog do WPF desabilita todas assim antes de
 * abrir o modal; antes era um esboco que nao chamava ninguem e a dona ficava
 * habilitada, recebendo os cliques do dialogo). */
typedef BOOL (WINAPI * enum_thr_fn)(HANDLE, intptr_t);
static WINAPI BOOL EnumThreadWindows(DWORD tid, enum_thr_fn fn, intptr_t lp) {
  struct wgui* g = gui_get();
  struct wwin* v[256];
  struct wwin* w;
  int n = 0, i;
  if (!g || !fn) return 0;
  wlock();
  for (w = g->wins; w && n < 256; w = w->next)
    if (!w->parent && !w->destroyed && w->tid == tid) v[n++] = w;
  wunlock();
  for (i = 0; i < n; i++)
    if (!v[i]->destroyed && !fn(v[i], lp)) break;
  return n > 0;
}

/* ---------- entrada: eventos do WIN -> mensagens ---------- */
static int q_push(struct wgui* g, struct wwin* w, DWORD m, uintptr_t wp_, intptr_t lp, uintptr_t thread) {
  struct qmsg* e;
  wlock();
  if (g->qn == MSGQ) {
    wunlock();
    return 0;
  }
  e = &g->q[(g->qhead + g->qn) % MSGQ];
  memset(e, 0, sizeof(*e));
  e->m.hwnd = w;
  e->m.message = m;
  e->m.wparam = wp_;
  e->m.lparam = lp;
  e->m.time = k_ms();
  e->thread = w ? w->thread : thread;
  g->qn++;
  wunlock();
  wsignal_global();
  return 1;
}

/* Filha visivel e habilitada mais funda em (x, y) do cliente de w. */
static struct wwin* hit_child(struct wwin* w, int x, int y, int* ox, int* oy) {
  struct wwin* c;
  struct wwin* best = 0;
  for (c = w->child; c; c = c->sibling) {
    if (!c->visible || c->destroyed) continue;
    if (x >= c->x && x < c->x + c->w && y >= c->y && y < c->y + c->h) best = c; /* a ultima ganha (por cima) */
  }
  if (!best) {
    *ox = x;
    *oy = y;
    return w;
  }
  if ((best->style & 0xF) == 7 && best->cls->kind == CK_BUTTON) { /* BS_GROUPBOX nao pega o rato */
    *ox = x;
    *oy = y;
    return w;
  }
  return hit_child(best, x - best->x, y - best->y, ox, oy);
}

/* Janela de topo em (x, y) do canvas; *title = 1 na barra de titulo, 2 no X. */
static struct wwin* hit_top(struct wgui* g, struct wwin* root, int x, int y, int* title) {
  struct wwin* v[32];
  int n = visible_on(g, root, v, 32), i;
  *title = 0;
  for (i = n - 1; i >= 0; i--) {
    struct wwin* w = v[i];
    if (x >= w->cx && x < w->cx + w->s.w && y >= w->cy && y < w->cy + w->s.h) return w;
    if (w->mb && x >= w->cx && x < w->cx + w->s.w && y >= w->cy - w->mb && y < w->cy) {
      *title = 3; /* barra de menus */
      return w;
    }
    if (w->framed && x >= w->cx - FRAME_BORDER && x < w->cx + w->s.w + FRAME_BORDER &&
        y >= w->cy - w->mb - FRAME_TITLE - FRAME_BORDER && y < w->cy - w->mb) {
      *title = x >= w->cx + w->s.w - 34 ? 2 : 1;
      return w;
    }
    if (w->framed) return 0; /* fora da caixa de cima: nada (modal) */
  }
  return 0;
}

/* Quem recebe teclado, roda do rato e o fechar do WIN: a ativa, se visivel;
 * senao a de cima. Os pop-ups que nao ativam (menu, lista do omnibox) ficam
 * por cima sem tirar o teclado da janela onde se digita. */
static struct wwin* top_active(struct wgui* g, struct wwin* root) {
  struct wwin* v[32];
  int n = visible_on(g, root, v, 32), i;
  for (i = 0; i < n; i++)
    if (v[i] == g->active) return v[i];
  return n ? v[n - 1] : 0;
}

/* Estado das teclas (GetKeyState): o Windows atualiza quando a mensagem de
 * teclado sai da fila; o Chromium pergunta o Ctrl ao tratar o WM_KEYDOWN do
 * V (Ctrl+V colar). Um por WINE.DLL: o teclado e um so. */
static volatile uint8_t key_down[256];
/* Ultimo ponto do rato, em coordenadas de tela (= do canvas): GetCursorPos e
 * WindowFromPoint. */
static volatile int mouse_sx, mouse_sy;
/* Os botoes do rato tambem (VK_LBUTTON 1, VK_RBUTTON 2, VK_MBUTTON 4,
 * VK_XBUTTON1/2 5 e 6): o WPF confere o estado do botao pelo GetKeyState ao
 * receber o WM_LBUTTONDOWN e, com ele "solto", nenhum botao respondia ao
 * clique (ZLauncher, 18/12/2026; o teclado funcionava). */
static void keystate_track(const struct msg* m) {
  uint32_t mm = m->message;
  if (mm == WM_KEYDOWN && m->wparam < 256) key_down[m->wparam] = 1;
  else if (mm == WM_KEYUP && m->wparam < 256) key_down[m->wparam] = 0;
  else if ((mm >= 0x0201 && mm <= 0x020D) || (mm >= 0x00A1 && mm <= 0x00AD)) {
    /* cliente 0x201..0x20D e moldura 0xA1..0xAD, na mesma ordem */
    uint32_t k = mm >= 0x0201 ? mm - 0x0201 : mm - 0x00A1;
    int vk = 0, down = 0;
    switch (k) {
      case 0: case 2: vk = 1; down = 1; break; /* LBUTTONDOWN, LBUTTONDBLCLK */
      case 1: vk = 1; break;                   /* LBUTTONUP */
      case 3: case 5: vk = 2; down = 1; break; /* RBUTTON */
      case 4: vk = 2; break;
      case 6: case 8: vk = 4; down = 1; break; /* MBUTTON */
      case 7: vk = 4; break;
      case 10: case 12: down = 1; /* XBUTTONDOWN/DBLCLK */
        /* fall through */
      case 11: vk = ((m->wparam >> 16) & 0xFFFF) == 2 ? 6 : 5; break;
      default: break;
    }
    if (vk) key_down[vk] = (uint8_t)down;
  }
}

/* O WIN manda as teclas em CP850 (a fonte dele): ç = 0x87, é = 0x82, ã =
 * 0xC6. Os programas do Windows esperam Unicode no WM_CHAR. */
static const unsigned short cp850_uni_tab[128] = {
  0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7,
  0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
  0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9,
  0x00FF, 0x00D6, 0x00DC, 0x00F8, 0x00A3, 0x00D8, 0x00D7, 0x0192,
  0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA,
  0x00BF, 0x00AE, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
  0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x00C1, 0x00C2, 0x00C0,
  0x00A9, 0x2563, 0x2551, 0x2557, 0x255D, 0x00A2, 0x00A5, 0x2510,
  0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x00E3, 0x00C3,
  0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x00A4,
  0x00F0, 0x00D0, 0x00CA, 0x00CB, 0x00C8, 0x0131, 0x00CD, 0x00CE,
  0x00CF, 0x2518, 0x250C, 0x2588, 0x2584, 0x00A6, 0x00CC, 0x2580,
  0x00D3, 0x00DF, 0x00D4, 0x00D2, 0x00F5, 0x00D5, 0x00B5, 0x00FE,
  0x00DE, 0x00DA, 0x00DB, 0x00D9, 0x00FD, 0x00DD, 0x00AF, 0x00B4,
  0x00AD, 0x00B1, 0x2017, 0x00BE, 0x00B6, 0x00A7, 0x00F7, 0x00B8,
  0x00B0, 0x00A8, 0x00B7, 0x00B9, 0x00B3, 0x00B2, 0x25A0, 0x00A0,
};
/* UTF-16 -> CP850 (a fonte do WIN): antes ia UTF-8 e o titulo "OCORRENCIA" (com acento) saia com "??". Fora da tabela: '?'. */
static int title_850(const wchar16* t, char* o, int max) {
  int n = 0, i;
  for (; t && *t && n < max; t++) {
    unsigned c = *t;
    if (c < 0x80) {
      o[n++] = (char)c;
      continue;
    }
    for (i = 0; i < 128 && cp850_uni_tab[i] != c; i++) {
    }
    o[n++] = i < 128 ? (char)(0x80 + i) : '?';
  }
  return n;
}
static int cp850_uni(int k) {
  return (k >= 0x80 && k <= 0xFF) ? cp850_uni_tab[k - 0x80] : k;
}

static int vk_of(int key, int* ch) {
  *ch = 0;
  switch (key) {
    case 0x101: return 0x26;
    case 0x102: return 0x28;
    case 0x103: return 0x25;
    case 0x104: return 0x27;
    case 0x105: return 0x21;
    case 0x106: return 0x22;
    case 0x107: return 0x24;
    case 0x108: return 0x23;
    case 0x109: return 0x2E;
    case '\r': *ch = '\r'; return 0x0D;
    case '\n': *ch = '\r'; return 0x0D;
    case 27: *ch = 27; return 0x1B;
    case 8: *ch = 8; return 0x08;
    case 9: *ch = 9; return 0x09;
  }
  if (key >= 32 && key < 256) {
    /* Codigo virtual da tecla que produz o caractere (teclado US). Antes o
     * ASCII ia como VK: '.' (0x2E) e VK_DELETE, '!' e VK_PRIOR, '-' e
     * VK_INSERT... o Chromium tratava como tecla de edicao e o ponto nao
     * entrava no campo de e-mail do login. Acentuados: so o WM_CHAR. */
    static const char shifted_digits[] = ")!@#$%^&*(";
    const char* d;
    *ch = key;
    if (key >= 'a' && key <= 'z') return key - 32;
    if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9') || key == ' ') return key;
    if (key < 128 && (d = strchr(shifted_digits, key)) != 0) return '0' + (int)(d - shifted_digits);
    switch (key) {
      case ';': case ':': return 0xBA;  /* VK_OEM_1 */
      case '=': case '+': return 0xBB;  /* VK_OEM_PLUS */
      case ',': case '<': return 0xBC;  /* VK_OEM_COMMA */
      case '-': case '_': return 0xBD;  /* VK_OEM_MINUS */
      case '.': case '>': return 0xBE;  /* VK_OEM_PERIOD */
      case '/': case '?': return 0xBF;  /* VK_OEM_2 */
      case '`': case '~': return 0xC0;  /* VK_OEM_3 */
      case '[': case '{': return 0xDB;  /* VK_OEM_4 */
      case '\\': case '|': return 0xDC; /* VK_OEM_5 */
      case ']': case '}': return 0xDD;  /* VK_OEM_6 */
      case '\'': case '"': return 0xDE; /* VK_OEM_7 */
    }
    return 0; /* acentuados e outros: so o caractere */
  }
  return 0;
}

/* Jogo OpenGL com o quadro escalado (ogl.c, SwapBuffers): ele conta o rato
 * no tamanho em que desenha (1024x768), e o WIN o da no da janela
 * (maximizada, 1920x1040). Ponto do cliente de w -> ponto da imagem do jogo.
 * 0 se w nao e a janela escalada. */
static int glm_client(struct wgui* g, struct wwin* w, int* x, int* y) {
  if (!g || !w || g->glm_win != w || g->glm_w <= 0 || g->glm_h <= 0) return 0;
  *x = (int)((int64_t)(*x - g->glm_ox) * g->glm_sw / g->glm_w);
  *y = (int)((int64_t)(*y - g->glm_oy) * g->glm_sh / g->glm_h);
  return 1;
}
/* GetCursorPos/SetCursorPos: o mesmo, num ponto de tela, enquanto a janela
 * escalada e a ativa (com a mira presa o rato de verdade sai dela; a conta
 * segue valendo do lado de fora, sem salto na borda). */
static void glm_screen(struct wgui* g, int* px, int* py) {
  struct wwin* w = g ? g->glm_win : 0;
  int ax = 0, ay = 0, x, y, gx, gy;
  if (!w || w != g->active || w->destroyed) return;
  win_abs_client(w, &ax, &ay);
  x = gx = *px - w->cx - ax;
  y = gy = *py - w->cy - ay;
  if (!glm_client(g, w, &gx, &gy)) return;
  *px += gx - x;
  *py += gy - y;
}

/* O contrario do glm_screen: ponto da tela do jogo -> ponto da tela real. */
static void glm_unscreen(struct wgui* g, int* px, int* py) {
  struct wwin* w = g ? g->glm_win : 0;
  int ax = 0, ay = 0, gx, gy;
  if (!w || w != g->active || w->destroyed || g->glm_sw <= 0 || g->glm_sh <= 0) return;
  win_abs_client(w, &ax, &ay);
  gx = *px - w->cx - ax;
  gy = *py - w->cy - ay;
  *px = w->cx + ax + g->glm_ox + (int)((int64_t)gx * g->glm_w / g->glm_sw);
  *py = w->cy + ay + g->glm_oy + (int)((int64_t)gy * g->glm_h / g->glm_sh);
}

/* Movimento que o WIN pos na fila antes de um k_gui_warp: ainda vem da base
 * antiga. Mais perto de P que de C = antigo: leva para a base nova. */
static void mouse_rebase(struct wgui* g, int* ev) {
  int64_t dp, dc;
  if (!g->rb_until || wnow_ms() > g->rb_until) return;
  dp = (int64_t)(ev[1] - g->rb_px) * (ev[1] - g->rb_px) + (int64_t)(ev[2] - g->rb_py) * (ev[2] - g->rb_py);
  dc = (int64_t)(ev[1] - g->rb_cx) * (ev[1] - g->rb_cx) + (int64_t)(ev[2] - g->rb_cy) * (ev[2] - g->rb_cy);
  if (dp >= dc) return;
  ev[1] += g->rb_cx - g->rb_px;
  ev[2] += g->rb_cy - g->rb_py;
}

static void mouse_msg(struct wgui* g, struct wwin* root, DWORD m, int key, int cxp, int cyp) {
  int title, x, y;
  struct wwin* t;
  struct wwin* target;
  /* movimento sem captura: WM_SETCURSOR antes (a forma da seta); fora de
   * uma area de cliente volta a seta */
  int sc = m == WM_MOUSEMOVE && !(g->capture && !g->capture->destroyed);
  {
    /* menu aberto: o rato e dele; clique na barra de menus abre */
    int tt = 0;
    struct wwin* bw = hit_top(g, root, cxp, cyp, &tt);
    if (menu_mouse(g, root, tt == 3 && !g->capture ? bw : 0, m, cxp, cyp, scr_canvas(g, root))) {
      if (sc) wset_cursor((HANDLE)(uintptr_t)WCUR_SETA);
      return;
    }
  }
  if (g->capture && !g->capture->destroyed) {
    int ax = 0, ay = 0;
    struct wwin* ct = win_top(g->capture);
    win_abs_client(g->capture, &ax, &ay);
    target = g->capture;
    x = cxp - ct->cx - ax;
    y = cyp - ct->cy - ay;
  } else {
    t = hit_top(g, root, cxp, cyp, &title);
    if (!t || title) {
      if (sc) wset_cursor((HANDLE)(uintptr_t)WCUR_SETA);
    }
    if (!t) return;
    if (title) {
      if (title == 3) return;
      if (title == 2 && m == WM_LBUTTONUP) q_push(g, t, WM_SYSCOMMAND, 0xF060, 0, 0); /* SC_CLOSE */
      return;
    }
    if (!t->enabled) return; /* dona de um dialogo modal */
    target = hit_child(t, cxp - t->cx, cyp - t->cy, &x, &y);
    if (!target->enabled) return;
    if (m == WM_LBUTTONDOWN && g->active != t) {
      if (!(t->exstyle & WS_EX_NOACTIVATE)) g->active = t; /* clicar num menu nao ativa */
      t->z = ++g->zseq;
      g->canvas_dirty = 1;
    }
  }
  if (m == WM_LBUTTONDOWN) {
    static struct wwin* last;
    static uint64_t last_ms;
    static int lx, ly;
    uint64_t now = wnow_ms();
    /* duplo clique: controle embutido, ou classe do programa com CS_DBLCLKS
     * (o TListView do Delphi e subclasse: o DblClick das acoes do IBOConsole
     * nunca chegava) */
    if (target == last && now - last_ms < 500 && x - lx < 5 && lx - x < 5 && y - ly < 5 && ly - y < 5 &&
        target->cls &&
        ((target->cls->kind != CK_APP && !target->cls->sub && target->cls->kind != CK_DIALOG) ||
         (target->cls->style & 0x0008u /* CS_DBLCLKS */))) {
      m = WM_LBUTTONDBLCLK;
      last = 0;
    } else {
      last = target;
      last_ms = now;
      lx = x;
      ly = y;
    }
  }
  if (wine_debug && (m == WM_LBUTTONDOWN || m == WM_LBUTTONUP)) { /* para onde vai o clique (ZLauncher: OK do contrato) */
    struct wwin* tt = win_top(target);
    wlogx(m == WM_LBUTTONDOWN ? "clique: desce em hwnd " : "clique: sobe em hwnd ", (uint64_t)(uintptr_t)target);
    wlogx("  captura antes ", (uint64_t)(uintptr_t)g->capture);
    if (tt && tt->cls && tt->cls->name) {
      char t8[64];
      int k = wutf16_to_8(tt->cls->name, -1, t8, 63);
      t8[k > 0 ? k : 0] = 0;
      wlog("  janela de topo da classe ", t8);
    }
  }
  /* Botao apertado: a janela fica com o rato ate ele soltar (captura do
   * botao). A captura pedida pelo programa (SetCapture) so sai quando ele
   * chama ReleaseCapture, como no Windows: antes o botao solto a apagava em
   * silencio, e se o programa tinha pedido a captura um instante antes (o
   * WPF, ao tratar o WM_LBUTTONDOWN) o ReleaseCapture dele ja nao achava
   * captura e o WM_CAPTURECHANGED nao saia. O WPF so larga a captura dele com
   * esse aviso: o campo ou o botao seguia "com o rato", os cliques seguintes
   * nao pegavam e cada clique no dialogo de Login do ZLauncher soltava o
   * START de novo (um Login novo por clique). */
  wlock();
  if ((m == WM_LBUTTONDOWN || m == WM_LBUTTONDBLCLK) && g->capture != target) {
    g->capture = target;
    g->capture_expl = 0;
  }
  if (m == WM_LBUTTONUP && !g->capture_expl) g->capture = 0;
  wunlock();
  if (sc) q_push(g, target, WM_SETCURSOR, (uintptr_t)target, 1 | (intptr_t)WM_MOUSEMOVE << 16, 0);
  glm_client(g, target, &x, &y); /* jogo OpenGL escalado: o ponto da imagem dele */
  q_push(g, target, m, (uintptr_t)key, ((intptr_t)(y & 0xFFFF) << 16) | (x & 0xFFFF), 0);
}

/* ---------- bandeja (Shell_NotifyIconW) ----------
 * Com SET BANDEJA=1 o icone vai para a barra do WIN (k_tray, visual.c) e o
 * clique volta como a mensagem que o programa pediu (uCallbackMessage). O
 * Chrome e o Claude Desktop continuam rodando "na bandeja" depois de fechar
 * a janela: sem o icone nao havia como chegar ao Sair deles, e o processo
 * ficava na memoria. Sem o SET (ou em kernel sem k_tray) finge que pos,
 * como antes. Deslocamentos no NOTIFYICONDATAW (64 e 32 bits). */
#if UINTPTR_MAX > 0xFFFFFFFFu
#define NI_HWND 8
#define NI_UID 16
#define NI_FLAGS 20
#define NI_CBMSG 24
#define NI_TIP 40
#define NI_VERSION 816
#define NI_GUID 952
#else
#define NI_HWND 4
#define NI_UID 8
#define NI_FLAGS 12
#define NI_CBMSG 16
#define NI_TIP 24
#define NI_VERSION 800
#define NI_GUID 936
#endif
typedef int (*tray_fn)(int op, uint32_t id, const char* nome, const char* dica, int* ev);
static tray_fn tray_k;
static int tray_k_tried;
static tray_fn tray_kernel(void) {
  if (!tray_k_tried) {
    tray_k = (tray_fn)k_dl_sym(0, "k_tray", 0);
    tray_k_tried = 1;
  }
  return tray_k;
}

static int tray_find(struct wgui* g, const uint8_t* d, DWORD cb, DWORD fl) {
  int i, guid = cb >= NI_GUID + 16 && (fl & 0x20);
  for (i = 0; i < 8; i++) {
    struct wtray* t = &g->tray[i];
    if (!t->used) continue;
    if (guid) {
      if (t->has_guid && !memcmp(t->guid, d + NI_GUID, 16)) return i;
    } else if ((uintptr_t)t->w == *(const uintptr_t*)(d + NI_HWND) && t->uid == *(const uint32_t*)(d + NI_UID)) {
      return i;
    }
  }
  return -1;
}

/* nome do EXE em maiusculas, sem .exe: o WIN usa o icone do tema com esse nome */
static void tray_nome(char* o, int max) {
  struct wmod* e = wp()->exe;
  const char* n = e ? e->name : "?";
  int i;
  for (i = 0; n[i] && n[i] != '.' && i < max - 1; i++) o[i] = (n[i] >= 'a' && n[i] <= 'z') ? (char)(n[i] - 32) : n[i];
  o[i] = 0;
}

BOOL wtray_notify(DWORD msg, const void* data) {
  const uint8_t* d = (const uint8_t*)data;
  tray_fn k = tray_kernel();
  struct wgui* g;
  DWORD cb, fl;
  int i;
  char nome[16], dica[64];
  if (!d) return 0;
  if (!k || k(0, 0, 0, 0, 0) != 1) return 1; /* bandeja desligada: finge que pos */
  g = gui_get();
  if (!g) return 1;
  cb = *(const DWORD*)d;
  fl = *(const DWORD*)(d + NI_FLAGS);
  wlock();
  i = tray_find(g, d, cb, fl);
  if (msg == 4) { /* NIM_SETVERSION */
    if (i >= 0 && cb >= NI_VERSION + 4) g->tray[i].version = (int)*(const DWORD*)(d + NI_VERSION);
    wunlock();
    return i >= 0;
  }
  if (msg == 2) { /* NIM_DELETE */
    if (i >= 0) {
      g->tray[i].used = 0;
      g->tray_n--;
    }
    wunlock();
    if (i >= 0) k(2, (uint32_t)i + 1, 0, 0, 0);
    return i >= 0;
  }
  if (msg == 3) { /* NIM_SETFOCUS */
    wunlock();
    return 1;
  }
  if (msg == 0) { /* NIM_ADD */
    if (i >= 0) {
      wunlock();
      return 0;
    }
    for (i = 0; i < 8 && g->tray[i].used; i++) {
    }
    if (i == 8) {
      wunlock();
      return 0;
    }
    memset(&g->tray[i], 0, sizeof(g->tray[i]));
    g->tray[i].used = 1;
    g->tray[i].w = (struct wwin*)*(const uintptr_t*)(d + NI_HWND);
    g->tray[i].uid = *(const uint32_t*)(d + NI_UID);
    if (cb >= NI_GUID + 16 && (fl & 0x20)) {
      g->tray[i].has_guid = 1;
      memcpy(g->tray[i].guid, d + NI_GUID, 16);
    }
    g->tray_n++;
  } else if (msg != 1 || i < 0) { /* NIM_MODIFY de icone que nao existe */
    wunlock();
    return 0;
  }
  if (fl & 1) g->tray[i].cbmsg = *(const uint32_t*)(d + NI_CBMSG);
  wunlock();
  tray_nome(nome, (int)sizeof(nome));
  dica[0] = 0;
  if (fl & 4) {
    int n = title_850((const wchar16*)(d + NI_TIP), dica, (int)sizeof(dica) - 1);
    dica[n] = 0;
  }
  if (k(1, (uint32_t)i + 1, nome, (fl & 4) ? dica : 0, 0) != 0) wlogx("bandeja: o WIN recusou o icone ", (uint64_t)i);
  return 1;
}

static void tray_send(struct wgui* g, struct wwin* w, const struct wtray* t, DWORD m, int x, int y) {
  if (t->version >= 4)
    q_push(g, w, t->cbmsg, (uintptr_t)((uint32_t)(x & 0xFFFF) | ((uint32_t)(y & 0xFFFF) << 16)),
           (intptr_t)((m & 0xFFFF) | ((t->uid & 0xFFFF) << 16)), 0);
  else
    q_push(g, w, t->cbmsg, (uintptr_t)t->uid, (intptr_t)m, 0);
}

/* Cliques na bandeja (a cada 30 ms, mesmo sem janela aberta): como no
 * Windows, botao descendo e subindo; na versao 4 tambem o WM_CONTEXTMENU
 * (direito) ou o NIN_SELECT (esquerdo). */
static void tray_pump(struct wgui* g) {
  tray_fn k = tray_kernel();
  uint64_t now = wnow_ms();
  int n, ev[3];
  if (!k || now < g->tray_next) return;
  g->tray_next = now + 30;
  for (n = 0; n < 4; n++) {
    struct wtray t;
    struct wwin* w;
    int id = k(4, 0, 0, 0, ev), dir;
    if (id <= 0 || id > 8) break;
    wlock();
    t = g->tray[id - 1];
    wunlock();
    if (!t.used || !t.cbmsg) continue;
    w = win_of((HANDLE)t.w);
    if (!w) continue;
    dir = ev[0] == 2;
    {
      /* o menu do programa abre onde o mouse clicou (tray_menu_pos); o
       * GetCursorPos responde o clique, na tela principal que ele conhece */
      int sw = 0, sh = 0, pw = 0, ph = 0;
      k_win_size(&sw, &sh);
      if (k_win_primary(&pw, &ph) != 0 || pw <= 0) pw = sw;
      g->tray_cx = ev[1];
      g->tray_cy = ev[2];
      g->tray_at = wnow_ms();
      g->scr_dx = g->scr_dy = 0;
      mouse_sx = ev[1] >= pw ? ev[1] - pw : ev[1];
      mouse_sy = ev[2];
      ev[1] = mouse_sx;
    }
    tray_send(g, w, &t, dir ? WM_RBUTTONDOWN : WM_LBUTTONDOWN, ev[1], ev[2]);
    tray_send(g, w, &t, dir ? WM_RBUTTONUP : WM_LBUTTONUP, ev[1], ev[2]);
    if (t.version >= 4) tray_send(g, w, &t, dir ? 0x007B : 0x0400, ev[1], ev[2]);
  }
}

/* ---------- entrada crua (jogos) ----------
 * Sem ela o WIN so avisa "tecla digitada" e cada tecla vira KEYDOWN+KEYUP no
 * mesmo instante: segurar W num jogo nao andava. Com k_gui_raw(1) chegam os
 * scancodes (set 1) de apertar e soltar e o rato com os botoes no MOVE. O
 * ogl.c pede (wglMakeCurrent): quem usa OpenGL e jogo. */
void wgui_want_raw(void) {
  struct wgui* g = gui_get();
  if (g) g->raw_want = 1;
}
/* Tela cheia de um jogo (ChangeDisplaySettings com CDS_FULLSCREEN, fill.c):
 * maximiza a janela do WIN; a imagem do OpenGL e escalada para ela (ogl.c) */
void wgui_want_max(int on) {
  struct wgui* g = gui_get();
  if (g) g->max_want = on ? 1 : 2;
}
/* scancode set 1 -> VK (sem E0) */
static const uint8_t scan_vk[0x59] = {
    0,    0x1B, '1',  '2',  '3',  '4',  '5',  '6',  '7',  '8',  '9',  '0',  0xBD, 0xBB, 0x08, 0x09,
    'Q',  'W',  'E',  'R',  'T',  'Y',  'U',  'I',  'O',  'P',  0xDB, 0xDD, 0x0D, 0x11, 'A',  'S',
    'D',  'F',  'G',  'H',  'J',  'K',  'L',  0xBA, 0xDE, 0xC0, 0x10, 0xDC, 'Z',  'X',  'C',  'V',
    'B',  'N',  'M',  0xBC, 0xBE, 0xBF, 0x10, 0x6A, 0x12, 0x20, 0x14, 0x70, 0x71, 0x72, 0x73, 0x74,
    0x75, 0x76, 0x77, 0x78, 0x79, 0x90, 0x91, 0x67, 0x68, 0x69, 0x6D, 0x64, 0x65, 0x66, 0x6B, 0x61,
    0x62, 0x63, 0x60, 0x6E, 0,    0,    0xE2, 0x7A, 0x7B};
static int scan_to_vk(int sc, int ext) {
  if (ext) switch (sc) {
      case 0x1C: return 0x0D; /* Enter do teclado numerico */
      case 0x1D: return 0x11;
      case 0x35: return 0x6F;
      case 0x38: return 0x12;
      case 0x47: return 0x24; /* Home */
      case 0x48: return 0x26; /* setas */
      case 0x4B: return 0x25;
      case 0x4D: return 0x27;
      case 0x50: return 0x28;
      case 0x49: return 0x21;
      case 0x51: return 0x22;
      case 0x4F: return 0x23;
      case 0x52: return 0x2D;
      case 0x53: return 0x2E;
      case 0x5B: return 0x5B;
      case 0x5C: return 0x5C;
      case 0x5D: return 0x5D;
      default: return 0;
    }
  return sc < (int)sizeof(scan_vk) ? scan_vk[sc] : 0;
}
/* caractere do WM_CHAR (teclado americano: o scancode nao diz o layout) */
static int scan_char(int sc, int shift, int ctrl, int caps) {
  static const char lo[0x3A] = "\0\033" "1234567890-=\b\tqwertyuiop[]\r\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
  static const char hi[0x3A] = "\0\033" "!@#$%^&*()_+\b\tQWERTYUIOP{}\r\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
  int c;
  if (sc >= 0x3A) return 0;
  c = (unsigned char)(shift ? hi[sc] : lo[sc]);
  if (caps && c >= 'a' && c <= 'z') c -= 32;
  else if (caps && c >= 'A' && c <= 'Z') c += 32;
  if (ctrl && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) c = (c | 32) - 'a' + 1;
  return c;
}
static void raw_scan(struct wgui* g, struct wwin* root, int b) {
  struct wwin* a = top_active(g, root);
  struct wwin* f;
  int up, sc, ext, vk, id, rep;
  intptr_t lp;
  if (b == 0xE0) {
    g->scan_e0 = 1;
    return;
  }
  if (b == 0xE1) return; /* Pause */
  up = (b & 0x80) != 0;
  sc = b & 0x7F;
  ext = g->scan_e0;
  g->scan_e0 = 0;
  if (ext && sc == 0x2A) return; /* Shift falso do PrtSc */
  id = sc | (ext ? 0x80 : 0);
  rep = !up && g->scan_down[id];
  g->scan_down[id] = (unsigned char)!up;
  vk = scan_to_vk(sc, ext);
  if (!vk || !a || !a->enabled) {
    static int nlost;
    if (nlost++ < 10) wlogx("cru: tecla sem destino (vk<<8|ativa) ", (uint64_t)vk << 8 | (a ? (a->enabled ? 3 : 1) : 0));
    return;
  }
  f = a->focus && !a->focus->destroyed ? a->focus : a;
  lp = 1 | ((intptr_t)sc << 16) | (ext ? (1 << 24) : 0);
  if (up) lp |= (intptr_t)0xC0000000;
  else if (rep) lp |= 0x40000000;
  /* Alt: WM_SYSKEY*, como no Windows (F10 tambem) */
  {
    int alt = g->scan_down[0x38] || g->scan_down[0xB8];
    DWORD m = up ? WM_KEYUP : WM_KEYDOWN;
    if (alt || vk == 0x12 || vk == 0x79) m = up ? 0x0105 : 0x0104; /* WM_SYSKEYUP / WM_SYSKEYDOWN */
    q_push(g, f, m, (uintptr_t)vk, lp, 0);
  }
  if (!up && !ext) {
    int shift = g->scan_down[0x2A] || g->scan_down[0x36];
    int ctrl = g->scan_down[0x1D] || g->scan_down[0x9D];
    int ch = scan_char(sc, shift, ctrl, 0);
    if (ch) q_push(g, f, WM_CHAR, (uintptr_t)ch, lp, 0);
  } else if (!up && ext && sc == 0x1C) {
    q_push(g, f, WM_CHAR, '\r', lp, 0);
  }
}
/* botoes do rato no MOVE cru: bit 0 esq, 1 dir, 2 meio */
static void raw_buttons(struct wgui* g, struct wwin* root, int nb, int x, int y) {
  static const DWORD dn[3] = {WM_LBUTTONDOWN, WM_RBUTTONDOWN, 0x0207 /* WM_MBUTTONDOWN */};
  static const DWORD upm[3] = {WM_LBUTTONUP, WM_RBUTTONUP, 0x0208 /* WM_MBUTTONUP */};
  static const int mk[3] = {1, 2, 0x10}; /* MK_LBUTTON, MK_RBUTTON, MK_MBUTTON */
  int i;
  for (i = 0; i < 3; i++) {
    int bit = 1 << i;
    if ((nb & bit) == (g->raw_btns & bit)) continue;
    mouse_sx = x;
    mouse_sy = y;
    if (nb & bit) {
      g->mouse_down = 1;
      g->cur_root = root;
      mouse_msg(g, root, dn[i], mk[i], x, y);
    } else {
      g->mouse_down = (nb & 7) != 0;
      mouse_msg(g, root, upm[i], 0, x, y);
    }
  }
  g->raw_btns = nb & 7;
}

/* Eventos de uma tela: root = 0 a janela principal do WIN (k_gui_event, que
 * cede a vez ao WIN quando nao ha nada), senao a janela a mais id. */
/* GUI_EV_DROP (10): o WIN soltou um arquivo ou pasta do Explorer ou do desktop
 * em (x, y) do canvas; o caminho (CP850) vem de k_gui_dnd(3). Vai como
 * WM_DROPFILES, com um HDROP (uimisc.c DragQueryFileW), para a janela sob o
 * ponto que aceita arquivos (WS_EX_ACCEPTFILES / DragAcceptFiles), subindo das
 * filhas para a mae. Antes o evento se perdia e arrastar para o WinRAR nao
 * fazia nada. */
#define WM_OLEDROP_ 0x03FD /* interna (livre no Windows): soltar pelo OLE */
void* wole_drop_target(HANDLE h);                                   /* uimisc.c */
int wole_drop(HANDLE h, const uint8_t* hdrop, size_t size, int sx, int sy); /* uimisc.c */
static void drop_files(struct wgui* g, struct wwin* root, int x, int y) {
  typedef int (*dnd_fn)(int, char*, int);
  typedef void*(WINAPI * galloc_fn)(DWORD, size_t);
  static dnd_fn dnd;
  static int tried;
  char path[320];
  struct wwin* t;
  struct wwin* w;
  int title, cx, cy, len, i;
  uint8_t* h;
  wchar16* s;
  galloc_fn galloc = (galloc_fn)builtin_lookup("GlobalAlloc");
  if (!tried) {
    tried = 1;
    dnd = (dnd_fn)k_dl_sym(0, "k_gui_dnd", 0);
  }
  if (!dnd || !galloc) return;
  path[0] = 0;
  if (dnd(3, path, (int)sizeof(path) - 1) < 0 || !path[0]) return;
  path[sizeof(path) - 1] = 0;
  len = (int)strlen(path);
  if (len > 3 && path[len - 1] == '\\') path[--len] = 0; /* pasta: sem a barra do fim */
  t = hit_top(g, root, x, y, &title);
  if (!t || title || !t->enabled) {
    wlog("soltar: nenhuma janela no ponto para ", path);
    return;
  }
  w = hit_child(t, x - t->cx, y - t->cy, &cx, &cy);
  /* a primeira, das filhas para a mae, com alvo OLE (RegisterDragDrop) ou
   * WS_EX_ACCEPTFILES */
  while (w && !wole_drop_target(w) && !(w->exstyle & 0x10)) { /* WS_EX_ACCEPTFILES */
    if (!w->parent) {
      w = 0;
      break;
    }
    cx += w->x;
    cy += w->y;
    w = w->parent;
  }
  if (!w) {
    wlog("soltar: a janela nao aceita arquivos: ", path);
    return;
  }
  /* DROPFILES (20 bytes) + nome em UTF-16 + 0 + 0 final da lista */
  h = (uint8_t*)galloc(0x42, 20 + (size_t)(len + 2) * 2); /* GMEM_MOVEABLE|GMEM_ZEROINIT */
  if (!h) return;
  ((DWORD*)h)[0] = 20;
  ((int32_t*)h)[1] = cx;
  ((int32_t*)h)[2] = cy;
  ((DWORD*)h)[3] = 0; /* fNC */
  ((DWORD*)h)[4] = 1; /* fWide */
  s = (wchar16*)(h + 20);
  for (i = 0; i < len; i++) s[i] = (wchar16)cp850_uni((uint8_t)path[i]);
  s[len] = 0;
  s[len + 1] = 0;
  if (wole_drop_target(w)) {
    /* OLE: DragEnter/Drop na thread da janela, pelo DispatchMessage */
    wlog("soltar: IDropTarget ", path);
    if (!q_push(g, w, WM_OLEDROP_, (uintptr_t)h, ((intptr_t)(cy & 0xFFFF) << 16) | (cx & 0xFFFF), 0)) wheap_free(h);
    return;
  }
  wlog("soltar: WM_DROPFILES ", path);
  if (!q_push(g, w, 0x0233, (uintptr_t)h, 0, 0)) wheap_free(h); /* WM_DROPFILES */
}

/* Tamanho de um HDROP nosso: DROPFILES + nomes UTF-16 + o 0 final */
static size_t hdrop_size(const uint8_t* h) {
  const wchar16* s = (const wchar16*)(h + ((const DWORD*)h)[0]);
  size_t n = 0;
  while (s[n] || s[n + 1]) n++;
  return ((const DWORD*)h)[0] + (n + 2) * 2;
}

/* WM_OLEDROP_ (drop_files): entrega ao IDropTarget da janela; se ele recusar
 * e a janela aceitar arquivos, vai como WM_DROPFILES. */
static void ole_drop_msg(struct wwin* w, uint8_t* h, intptr_t lp) {
  struct point p;
  p.x = (int16_t)(lp & 0xFFFF);
  p.y = (int16_t)((lp >> 16) & 0xFFFF);
  ClientToScreen(w, &p);
  if (wole_drop(w, h, hdrop_size(h), p.x, p.y)) {
    wheap_free(h);
    return;
  }
  if ((w->exstyle & 0x10) && w->proc) {
    w->proc(w, 0x0233, (uintptr_t)h, 0); /* WM_DROPFILES: o programa faz DragFinish */
    return;
  }
  wheap_free(h);
}

/* Foco do WIN: quando o usuario troca de janela no WIN, o programa nao recebe
 * evento nenhum. A cada 100 ms pergunta ao kernel (k_gui_foco, build 499) se
 * a janela da frente e dele e, na troca, manda WM_KILLFOCUS/WM_NCACTIVATE(0)
 * ou WM_NCACTIVATE(1)/WM_SETFOCUS a janela ativa, como o Windows. So para as
 * janelas que o win_show_ex ja ativa assim (CK_APP de topo, nao pop-up nem
 * dialogo, sem filho com o foco): o winit do WordCraft apaga o cursor de
 * texto. Kernel sem k_gui_foco: nada muda. */
static void foco_poll(struct wgui* g) {
  typedef int (*foco_fn)(void);
  static foco_fn ff;
  static uint64_t ff_try;
  uint64_t now = wnow_ms();
  struct wwin* a;
  int on, was;
  if (!g->canvas_open || now - g->foco_at < 100) return;
  g->foco_at = now;
  if (!ff) {
    if (ff_try && now - ff_try < 3000) return;
    ff_try = now;
    ff = (foco_fn)k_dl_sym(0, "k_gui_foco", 0);
    if (!ff) return;
  }
  on = ff() ? 1 : 2;
  was = g->foco_win;
  if (on == was) return;
  g->foco_win = on;
  if (!was) return; /* primeira leitura: o win_show_ex ja mandou o WM_SETFOCUS */
  a = g->active;
  if (!a || a->destroyed || a->parent || !a->proc || !a->cls || a->cls->kind != CK_APP || win_popup(a) ||
      win_is_dialog(a) || a->focus)
    return;
  if (on == 1) {
    q_push(g, a, 0x0086, 1, 0, 0); /* WM_NCACTIVATE */
    q_push(g, a, WM_SETFOCUS, 0, 0, 0);
  } else {
    q_push(g, a, WM_KILLFOCUS, 0, 0, 0);
    q_push(g, a, 0x0086, 0, 0, 0);
  }
}

static void pump_scr(struct wgui* g, struct wwin* root, int id) {
  int ev[4], n;
  if (!root) foco_poll(g);
  if (!root && g->raw_want && !g->raw_on && g->canvas_open) {
    g->raw_on = 1;
    k_gui_raw(1);
    wlog("entrada crua ligada (jogo OpenGL): teclas com apertar e soltar", 0);
  }
  if (!root && g->max_want && g->canvas_open) {
    typedef int (*gui_max_fn)(int);
    gui_max_fn gmax = (gui_max_fn)k_dl_sym(0, "k_gui_max", 0);
    int on = g->max_want == 1;
    g->max_want = 0;
    if (gmax) gmax(on);
    wlog(on ? "tela cheia: janela maximizada" : "tela cheia: janela restaurada", 0);
  }
  for (n = 0; n < 32; n++) {
    int t;
    if (root && (!xtra_of(g, root) || xtra_of(g, root)->id != id)) break; /* fechou */
    t = root ? xw.event(id, ev) : k_gui_event(ev, 0);
    if (t <= 0) break;
    if (t == 1 || t == 2 || t == 6) g->cur_root = root;
    if (!root && (t == 1 || t == 4 || t == 5 || t == 8)) mouse_rebase(g, ev); /* depois de um k_gui_warp */
    switch (t) {
      case 1: /* DOWN */
        mouse_sx = ev[1];
        mouse_sy = ev[2];
        g->mouse_down = 1;
        mouse_msg(g, root, ev[3] == 2 ? WM_RBUTTONDOWN : WM_LBUTTONDOWN, ev[3] == 2 ? 2 : 1, ev[1], ev[2]);
        break;
      case 4: /* UP */
        mouse_sx = ev[1];
        mouse_sy = ev[2];
        g->mouse_down = 0;
        mouse_msg(g, root, ev[3] == 2 ? WM_RBUTTONUP : WM_LBUTTONUP, 0, ev[1], ev[2]);
        break;
      case 5: /* DRAG */
      case 8: /* MOVE */
        mouse_sx = ev[1];
        mouse_sy = ev[2];
        if (t == 8 && !root && g->raw_on) {
          /* cru: os botoes vem no MOVE (os cliques nao chegam como DOWN/UP) */
          if ((ev[3] & 7) != g->raw_btns) raw_buttons(g, root, ev[3] & 7, ev[1], ev[2]);
          mouse_msg(g, root, WM_MOUSEMOVE, g->raw_btns & 1, ev[1], ev[2]);
          break;
        }
        mouse_msg(g, root, WM_MOUSEMOVE, g->mouse_down ? 1 : 0, ev[1], ev[2]);
        break;
      case 7: /* SCAN (entrada crua) */
        if (!root && g->raw_on) raw_scan(g, root, ev[3] & 0xFF);
        break;
      case 6: { /* WHEEL */
        /* Vai para a janela debaixo do rato, com o ponto em coordenadas de
         * tela no lParam (o WIN manda x, y do canvas). Antes ia para o foco
         * com lParam 0: o Chromium (RerouteMouseWheel) pergunta o
         * WindowFromPoint do ponto, recebia 0 e descartava a roda; e o
         * evento caia no canto (0, 0) da pagina, nao na conversa. */
        struct wwin* a = top_active(g, root);
        struct wwin* f = a && a->focus ? a->focus : a;
        struct wwin* t;
        int title, x, y;
        uintptr_t mk = (key_down[0x10] ? 4 : 0) | (key_down[0x11] ? 8 : 0); /* MK_SHIFT, MK_CONTROL */
        mouse_sx = ev[1];
        mouse_sy = ev[2];
        t = hit_top(g, root, ev[1], ev[2], &title);
        if (t && !title && t->enabled) {
          struct wwin* c = hit_child(t, ev[1] - t->cx, ev[2] - t->cy, &x, &y);
          if (c && c->enabled) f = c;
        }
        if (f)
          q_push(g, f, WM_MOUSEWHEEL, ((uintptr_t)(uint16_t)(-ev[3] * 120) << 16) | mk,
                 ((intptr_t)(ev[2] & 0xFFFF) << 16) | (ev[1] & 0xFFFF), 0);
        break;
      }
      case 2: { /* KEY */
        struct wwin* a = top_active(g, root);
        struct wwin* f;
        int ch, vk = vk_of(cp850_uni(ev[3]), &ch);
        if (menu_key(g, root, a, ev[3] < 0x80 || ev[3] > 0xFF ? ev[3] : cp850_uni(ev[3]), scr_canvas(g, root))) break;
        if (!a || !a->enabled) break;
        f = a->focus && !a->focus->destroyed ? a->focus : a;
        /* Ctrl+Enter (o WIN manda 10; o Enter e 13): como no Windows, Ctrl
         * apertado, VK_RETURN e WM_CHAR 0x0A. Antes ia como Enter puro, sem o
         * Ctrl: o "Ctrl+Enter to queue" do Claude enviava. O campo
         * multilinha quebra a linha (ctl.c); quem nao usa a tecla cai no
         * DefWindowProc, que amplia ou restaura a janela do WIN. */
        if (ev[3] == 10) {
          q_push(g, f, WM_KEYDOWN, 0x11, 1, 0);
          q_push(g, f, WM_KEYDOWN, 0x0D, 1, 0);
          q_push(g, f, WM_CHAR, '\n', 1, 0);
          q_push(g, f, WM_KEYUP, 0x0D, (intptr_t)0xC0000001, 0);
          q_push(g, f, WM_KEYUP, 0x11, (intptr_t)0xC0000001, 0);
          break;
        }
        /* Ctrl+letra (o WIN manda 1..26; com k_gui_clip(1) o Ctrl+V tambem):
         * Ctrl, letra, solta letra, solta Ctrl. 8/9/10/13 sao Backspace/Tab/
         * Enter (vk_of). */
        /* F1..F12 (o WIN manda 0x111 + n, com Shift/Ctrl no ev[1]) e
         * Ctrl+H/I/J/M (0x148, 0x149, 0x14A, 0x14D: sem virar Backspace, Tab
         * e Enter): VK de verdade, com os modificadores em volta. Antes o
         * vk_of nao conhecia estes codigos e o F8 do Inkscape nao chegava. */
        if ((ev[3] >= 0x111 && ev[3] <= 0x11C) || (ev[3] >= 0x141 && ev[3] <= 0x15A)) {
          int sh = ev[1] & 1, ct = (ev[1] & 2) || ev[3] >= 0x141;
          int v = ev[3] <= 0x11C ? 0x70 + (ev[3] - 0x111) : 'A' + (ev[3] - 0x141);
          if (sh) q_push(g, f, WM_KEYDOWN, 0x10, 1, 0);
          if (ct) q_push(g, f, WM_KEYDOWN, 0x11, 1, 0);
          q_push(g, f, WM_KEYDOWN, (uintptr_t)v, 1, 0);
          q_push(g, f, WM_KEYUP, (uintptr_t)v, (intptr_t)0xC0000001, 0);
          if (ct) q_push(g, f, WM_KEYUP, 0x11, (intptr_t)0xC0000001, 0);
          if (sh) q_push(g, f, WM_KEYUP, 0x10, (intptr_t)0xC0000001, 0);
          break;
        }
        if (ev[3] >= 1 && ev[3] <= 26 && ev[3] != 8 && ev[3] != 9 && ev[3] != 10 && ev[3] != 13) {
          int L = 'A' + ev[3] - 1;
          int sh = ev[1] & 1; /* Ctrl+Shift+letra: o WIN manda o Shift no ev[1] */
          static int ctrl_trace;
          if (ctrl_trace < 32 || wine_debug) {
            ctrl_trace++;
            wlogx("clip: tecla Ctrl+letra do WIN (22 = Ctrl+V), hwnd foco ", (uint64_t)(uintptr_t)f);
            wlogx("clip:   codigo ", (uint64_t)ev[3]);
          }
          if (sh) q_push(g, f, WM_KEYDOWN, 0x10, 1, 0);
          q_push(g, f, WM_KEYDOWN, 0x11, 1, 0);
          q_push(g, f, WM_KEYDOWN, (uintptr_t)L, 1, 0);
          q_push(g, f, WM_KEYUP, (uintptr_t)L, (intptr_t)0xC0000001, 0);
          q_push(g, f, WM_KEYUP, 0x11, (intptr_t)0xC0000001, 0);
          if (sh) q_push(g, f, WM_KEYUP, 0x10, (intptr_t)0xC0000001, 0);
          break;
        }
        /* Setas, Home, End, PgUp/PgDn, Del: o WIN (build 77) manda no ev[1]
         * o Shift (bit 0) e o Ctrl (bit 1) que estavam apertados. Como no
         * Windows: o modificador desce antes e sobe depois, e o GetKeyState
         * o ve quando a tecla sai da fila (o Chromium faz Ctrl+seta pular
         * palavra e Shift+seta marcar). Tecla estendida: bit 24 do lParam. */
        if (ev[3] >= 0x101 && ev[3] <= 0x109 && vk) {
          int sh = ev[1] & 1, ct = ev[1] & 2;
          intptr_t lp = 1 | (1 << 24);
          if (sh) q_push(g, f, WM_KEYDOWN, 0x10, 1, 0);
          if (ct) q_push(g, f, WM_KEYDOWN, 0x11, 1, 0);
          q_push(g, f, WM_KEYDOWN, (uintptr_t)vk, lp, 0);
          q_push(g, f, WM_KEYUP, (uintptr_t)vk, lp | (intptr_t)0xC0000000, 0);
          if (ct) q_push(g, f, WM_KEYUP, 0x11, (intptr_t)0xC0000001, 0);
          if (sh) q_push(g, f, WM_KEYUP, 0x10, (intptr_t)0xC0000001, 0);
          break;
        }
        {
          /* Shift+Enter, Shift+Tab e Shift+Backspace: o WIN manda o Shift no
           * ev[1] (bit 0). Sem ele o Shift+Enter chegava como Enter puro e o
           * Claude enviava a mensagem em vez de quebrar a linha. */
          int sh = (ev[3] == 13 || ev[3] == 9 || ev[3] == 8) && (ev[1] & 1);
          /* Acentuados (vk 0): VK_PACKET antes do WM_CHAR, como o SendInput
           * com KEYEVENTF_UNICODE do Windows. O winit (WordCraft) descarta o
           * WM_CHAR sem WM_KEYDOWN antes, achando que e do IME: a, e, c com
           * acento nao entravam. */
          if (!vk && ch >= 0x80) vk = 0xE7;
          if (sh) q_push(g, f, WM_KEYDOWN, 0x10, 1, 0);
          if (vk) q_push(g, f, WM_KEYDOWN, (uintptr_t)vk, 1, 0);
          if (ch) q_push(g, f, WM_CHAR, (uintptr_t)ch, 1, 0);
          if (vk) q_push(g, f, WM_KEYUP, (uintptr_t)vk, (intptr_t)0xC0000001, 0);
          if (sh) q_push(g, f, WM_KEYUP, 0x10, (intptr_t)0xC0000001, 0);
        }
        break;
      }
      case 3: { /* CLOSE */
        struct wwin* a = top_active(g, root);
        if (a && a->enabled) q_push(g, a, WM_SYSCOMMAND, 0xF060, 0, 0);
        else if (scr_main(g, root)) q_push(g, scr_main(g, root), WM_SYSCOMMAND, 0xF060, 0, 0);
        break;
      }
      case 10: /* DROP: arquivo solto pelo WIN */
        drop_files(g, root, ev[1], ev[2]);
        break;
      case 11: { /* FORA: clique fora do painel do menu (k_gui_menu) */
        struct wwin* c;
        if (root) break;
        c = g->capture ? g->capture : g->canvas_main;
        g->capture = 0;
        g->capture_expl = 0;
        if (c) q_push(g, c, 0x0215, 0, 0, 0);                      /* WM_CAPTURECHANGED */
        if (g->canvas_main) q_push(g, g->canvas_main, 0x001F, 0, 0, 0); /* WM_CANCELMODE */
        if (g->canvas_main) q_push(g, g->canvas_main, 0x001C, 0, 0, 0); /* WM_ACTIVATEAPP, sai */
        break;
      }
      case 9: /* RESIZE */
        if (root) {
          struct wxtra* x = xtra_of(g, root);
          struct surf ns;
          uint8_t* old;
          if (!x || ev[1] <= 0 || ev[2] <= 0 || (ev[1] == x->c.w && ev[2] == x->c.h)) break;
          if (!surf_alloc(&ns, ev[1], ev[2], 1)) break;
          while (__sync_lock_test_and_set(&g->presenting, 1)) k_futex_wait((volatile int*)&g->presenting, 1, 2);
          old = x->c.px;
          x->c = ns;
          __sync_lock_release(&g->presenting);
          if (old) k_free(old);
          top_resize(root, ev[1], ev[2], 0);
          g->present_pending = 1;
          break;
        }
        if (ev[1] > 0 && ev[2] > 0 && (ev[1] != g->canvas.w || ev[2] != g->canvas.h)) {
          struct surf ns;
          if (surf_alloc(&ns, ev[1], ev[2], 1)) {
            /* SIZE_MAXIMIZED pelo estado da janela do WIN (o Electron troca o
             * icone de ampliar pelo de restaurar com ele); kernel sem
             * k_gui_max: ampliada se cresceu */
            int big = gui_max_op(-1);
            if (big < 0) big = ev[1] > g->canvas.w || ev[2] > g->canvas.h;
            if (big) g->max_seen = 1; /* ampliada tambem pelo botao do WIN */
            if (g->canvas_main && !g->canvas_main->destroyed) {
              if (big) g->canvas_main->style |= 0x01000000u; /* WS_MAXIMIZE */
              else g->canvas_main->style &= ~0x01000000u;
            }
            k_free(g->canvas.px);
            g->canvas = ns;
            /* a janela principal ocupa a tela toda do WIN: acompanha o tamanho */
            if (g->canvas_main && !g->canvas_main->destroyed)
              top_resize(g->canvas_main, ev[1], ev[2], big);
            layout(g);
            g->canvas_dirty = 1;
          }
        }
        break;
    }
  }
}

/* Uma thread por vez tira os eventos do WIN. Toda thread com laco de mensagens
 * chega aqui (next_message); com duas ao mesmo tempo, uma pegava o apertar e
 * a outra o soltar do mesmo clique e os dois entravam na fila trocados
 * (WM_LBUTTONUP antes do WM_LBUTTONDOWN): o clique nao valia. No ZLauncher
 * (WPF + CEF num processo so) o INSTALL e o X falhavam assim, uma vez em
 * poucas. A mesma thread pode reentrar (laco modal dentro de uma mensagem
 * enviada daqui); dona parada ha mais de 1 s (laco modal, thread morta) perde
 * a vez. */
static void pump_events(struct wgui* g) {
  uintptr_t self = me();
  int i;
  if (g->pump_owner != self) {
    if (!__sync_bool_compare_and_swap(&g->pump_owner, 0, self)) {
      uintptr_t o = g->pump_owner;
      if (!o || wnow_ms() - g->pump_since < 1000) return;
      if (!__sync_bool_compare_and_swap(&g->pump_owner, o, self)) return;
    }
    g->pump_depth = 0;
    g->pump_since = wnow_ms();
  }
  g->pump_depth++;
  if (g->tray_n) tray_pump(g);
  if (g->canvas_open) pump_scr(g, 0, -1);
  for (i = 0; i < 8; i++) {
    struct wwin* w = g->xtra[i].w;
    if (w) pump_scr(g, w, g->xtra[i].id);
  }
  if (g->pump_owner == self && --g->pump_depth <= 0) {
    g->pump_depth = 0;
    __sync_bool_compare_and_swap(&g->pump_owner, self, 0);
  }
}

/* ---------- laco de mensagens ---------- */
struct wtimer;
/* Faixa de mensagens do GetMessage/PeekMessage (lo = hi = 0: todas). O
 * Chromium, ao tratar o WM_KEYDOWN, faz PeekMessage(WM_CHAR..WM_DEADCHAR,
 * PM_REMOVE) para juntar o caractere: sem o filtro ele tirava da fila (e
 * descartava) o WM_KEYDOWN do V que vinha depois do Ctrl, e o Ctrl+V do
 * Claude nao colava. WM_QUIT sai sempre, como no Windows. */
static int msg_in_range(DWORD msg, DWORD lo, DWORD hi) {
  if (!lo && !hi) return 1;
  return msg >= lo && msg <= hi;
}
static int next_message(struct wgui* g, struct msg* m, HANDLE filter, int remove, uint64_t* wait_until,
                        DWORD lo, DWORD hi) {
  struct wtimer* t;
  uint64_t now = wnow_ms();
  int i;
  (void)filter;
  *wait_until = now + 15; /* reconfere os eventos do WIN */
  serve_sent(g);
  pump_events(g);
  wlock();
  for (i = 0; i < g->qn; i++) {
    struct qmsg* e = &g->q[(g->qhead + i) % MSGQ];
    if (e->thread != me() && e->thread) continue;
    if (!msg_in_range(e->m.message, lo, hi)) continue;
    *m = e->m;
    if (remove) {
      int j;
      keystate_track(m);
      for (j = i; j > 0; j--) g->q[(g->qhead + j) % MSGQ] = g->q[(g->qhead + j - 1) % MSGQ];
      g->qhead = (g->qhead + 1) % MSGQ;
      g->qn--;
    }
    wunlock();
    return 1;
  }
  wunlock();
  if (g->quit_posted && (!g->quit_thread || g->quit_thread == me())) {
    memset(m, 0, sizeof(*m));
    m->message = WM_QUIT;
    m->wparam = (uintptr_t)g->quit_code;
    if (remove) g->quit_posted = 0;
    if (wine_debug && remove) wlog("WM_QUIT entregue (o laco de mensagens termina)", 0);
    return 1;
  }
  paint_dirty(g);
  for (t = g->timers; t; t = t->next) {
    if (t->thread != me()) continue;
    if (!msg_in_range(WM_TIMER, lo, hi)) break;
    if (now >= t->due) {
      memset(m, 0, sizeof(*m));
      m->hwnd = t->win;
      m->message = WM_TIMER;
      m->wparam = t->id;
      m->lparam = (intptr_t)t->proc;
      if (remove) t->due = now + (t->period ? t->period : 1);
      return 1;
    }
    if (t->due < *wait_until) *wait_until = t->due;
  }
  if (g->present_pending && scr_any(g)) {
    uint64_t nx = present_next(g);
    if (now >= nx) present_now(g);
    else if (nx < *wait_until) *wait_until = nx;
  }
  return 0;
}

BOOL WINAPI wGetMessageW(struct msg* m, HANDLE h, DWORD lo, DWORD hi) {
  struct wgui* g = gui_get();
  struct wproc* p = wp();
  int marked = 0;
  if (!g) return -1;
  for (;;) {
    uint64_t until, now;
    int gen = wine_gen;
    if (next_message(g, m, h, 1, &until, lo, hi)) {
      if (marked) wwait_end();
      return m->message != WM_QUIT;
    }
    if (!marked) {
      marked = 1;
      wwait_begin("GetMessage (fila de mensagens)", h, 0, 0, __builtin_return_address(0));
    }
    now = wnow_ms();
    if (p->exit_req) k_thread_exit(0);
    k_futex_wait(&wine_gen, gen, until > now ? (int)(until - now) : 1);
  }
}
static WINAPI BOOL PeekMessageW(struct msg* m, HANDLE h, DWORD lo, DWORD hi, DWORD remove) {
  struct wgui* g = gui_get();
  uint64_t until;
  if (!g) return 0;
  return next_message(g, m, h, remove & 1, &until, lo, hi);
}
static WINAPI BOOL WaitMessage(void) {
  struct wgui* g = gui_get();
  struct msg m;
  uint64_t until, now;
  int gen = wine_gen;
  if (!g || next_message(g, &m, 0, 0, &until, 0, 0)) return 1;
  now = wnow_ms();
  wwait_begin("WaitMessage", 0, 0, 0, __builtin_return_address(0));
  k_futex_wait(&wine_gen, gen, until > now ? (int)(until - now) : 1);
  wwait_end();
  return 1;
}
static WINAPI BOOL TranslateMessage(const struct msg* m) {
  (void)m;
  return 0; /* o WM_CHAR ja vem junto do WM_KEYDOWN */
}
intptr_t WINAPI wDispatchMessageW(const struct msg* m) {
  struct wwin* w = win_of(m->hwnd);
  if (m->message == WM_TIMER && m->lparam) {
    typedef void (WINAPI * timer_fn)(HANDLE, DWORD, uintptr_t, DWORD);
    ((timer_fn)m->lparam)(m->hwnd, WM_TIMER, m->wparam, k_ms());
    return 0;
  }
  if (!w) return 0;
  if (m->message == WM_OLEDROP_) { /* interna: arquivo solto (drop_files) */
    ole_drop_msg(w, (uint8_t*)m->wparam, m->lparam);
    return 0;
  }
  top_msg_log(w, m->message, m->wparam, 2);
  return w->proc ? w->proc(w, m->message, m->wparam, m->lparam) : 0;
}
static WINAPI BOOL PostMessageW(HANDLE h, DWORD m, uintptr_t wp_, intptr_t lp) {
  struct wgui* g = gui_get();
  if (!g) return 0;
  if (h == (HANDLE)(intptr_t)0xFFFF) h = g->canvas_main; /* HWND_BROADCAST: so as nossas */
  if (h && !win_of(h)) {
    wset_lasterr(1400); /* ERROR_INVALID_WINDOW_HANDLE */
    return 0;
  }
  return q_push(g, (struct wwin*)h, m, wp_, lp, me());
}
static WINAPI BOOL PostThreadMessageW(DWORD tid, DWORD m, uintptr_t wp_, intptr_t lp) {
  struct wgui* g = gui_get();
  (void)tid;
  return g ? q_push(g, 0, m, wp_, lp, 0) : 0;
}
static WINAPI void PostQuitMessage(int code) {
  struct wgui* g = gui_get();
  if (!g) return;
  g->quit_code = code;
  g->quit_thread = me();
  g->quit_posted = 1;
  if (wine_debug) wlogx("PostQuitMessage, codigo ", (uint64_t)(uint32_t)code);
  wsignal_global();
}
static WINAPI intptr_t SendMessageW(HANDLE h, DWORD m, uintptr_t wp_, intptr_t lp) {
  struct wwin* w = win_of(h);
  return w ? wsend(w, m, wp_, lp) : 0;
}
static WINAPI intptr_t SendMessageTimeoutW(HANDLE h, DWORD m, uintptr_t wp_, intptr_t lp, DWORD fl, DWORD ms,
                                           uintptr_t* res) {
  intptr_t r;
  (void)fl;
  (void)ms;
  r = SendMessageW(h, m, wp_, lp);
  if (res) *res = (uintptr_t)r;
  return 1;
}
static WINAPI BOOL SendNotifyMessageW(HANDLE h, DWORD m, uintptr_t wp_, intptr_t lp) {
  return PostMessageW(h, m, wp_, lp);
}
static WINAPI intptr_t CallWindowProcW(wndproc_fn f, HANDLE h, DWORD m, uintptr_t wp_, intptr_t lp) {
  return f ? f(h, m, wp_, lp) : 0;
}
static DWORD msgwait_in(DWORD n, const HANDLE* hs, DWORD ms, DWORD mask, DWORD fl);
int wapc_run(void); /* obj.c */
static WINAPI DWORD MsgWaitForMultipleObjectsEx(DWORD n, const HANDLE* hs, DWORD ms, DWORD mask, DWORD fl) {
  DWORD r;
  if (!ms) return msgwait_in(n, hs, ms, mask, fl);
  wwait_begin(n ? "MsgWaitForMultipleObjects (objetos + mensagens)" : "MsgWaitForMultipleObjects (mensagens)",
              n ? wh_get(hs[0], 0) : 0, 0, 0, __builtin_return_address(0));
  r = msgwait_in(n, hs, ms, mask, fl);
  wwait_end();
  return r;
}
static DWORD msgwait_in(DWORD n, const HANDLE* hs, DWORD ms, DWORD mask, DWORD fl) {
  struct wgui* g = gui_get();
  struct wproc* p = wp();
  uint64_t t0 = wnow_ms();
  (void)mask;
  for (;;) {
    struct msg m;
    uint64_t until;
    int gen = wine_gen;
    DWORD i;
    /* MWMO_ALERTABLE: as APCs da thread (QueueUserAPC) rodam aqui e a espera
     * devolve WAIT_IO_COMPLETION. Sem isso o discord_voice.node mandava
     * trabalho por APC a uma thread parada aqui, a inicializacao da voz
     * esperava para sempre e o watchdog reiniciava o Discord (16/12/2026). */
    if ((fl & 2) && wapc_run()) return 0xC0;
    for (i = 0; i < n; i++) {
      struct wobj* o = wh_get(hs[i], 0);
      if (o && wwait(1, &o, 0, 0) == 0) return i;
    }
    if (g && next_message(g, &m, 0, 0, &until, 0, 0)) return n;
    if (ms != INFINITE && wnow_ms() - t0 >= ms) return WAIT_TIMEOUT;
    if (p->exit_req) k_thread_exit(0);
    k_futex_wait(&wine_gen, gen, 10);
  }
}
static WINAPI DWORD MsgWaitForMultipleObjects(DWORD n, const HANDLE* hs, BOOL all, DWORD ms, DWORD mask) {
  (void)all;
  return MsgWaitForMultipleObjectsEx(n, hs, ms, mask, 0);
}
static WINAPI DWORD GetQueueStatus(DWORD fl) {
  struct wgui* g = gui_get();
  (void)fl;
  return g && g->qn ? 0x00040004u : 0;
}

/* ---------- pintura (BeginPaint) e DefWindowProc ---------- */
struct paintstruct {
  HANDLE hdc;
  BOOL erase;
  struct rect paint;
  BOOL restore, inc_update;
  uint8_t reserved[32];
};
static WINAPI HANDLE BeginPaint(HANDLE h, struct paintstruct* ps) {
  struct wwin* w = win_of(h);
  struct wgui* g = gui_get();
  if (!w) return 0;
  memset(ps, 0, sizeof(*ps));
  if (!w->dc.brush) w->dc.brush = &g->stock[0];
  if (!w->dc.pen) w->dc.pen = &g->stock[7];
  if (!w->dc.font) w->dc.font = &g->stock[17];
  dc_saved_free(&w->dc); /* pintura nova: sem SaveDC pendente nem origem velha */
  w->dc.worg_x = w->dc.worg_y = w->dc.vorg_x = w->dc.vorg_y = 0;
  dc_prepare(&w->dc, w);
  w->dc.painting = 1;
  wsend(w, WM_ERASEBKGND, (uintptr_t)&w->dc, 0);
  ps->hdc = &w->dc;
  ps->paint.right = w->w;
  ps->paint.bottom = w->h;
  return &w->dc;
}
static WINAPI BOOL EndPaint(HANDLE h, const struct paintstruct* ps) {
  struct wwin* w = win_of(h);
  (void)ps;
  if (w) w->dc.painting = 0;
  return 1;
}

intptr_t WINAPI wDefWindowProcW(HANDLE h, DWORD m, uintptr_t wp_, intptr_t lp) {
  struct wwin* w = win_of(h);
  if (!w) return 0;
  switch (m) {
    case WM_NCCREATE: return 1;
    case WM_CLOSE:
      win_destroy(w);
      return 0;
    case WM_SYSCOMMAND:
      /* o Chromium manda os botoes do titulo desenhado por ele (Claude
       * Desktop, DeepSeek Harness) por aqui: Minimize() = SC_MINIMIZE,
       * Maximize() = SC_MAXIMIZE, Restore() = SC_RESTORE */
      switch (wp_ & 0xFFF0) {
        case 0xF060: wsend(w, WM_CLOSE, 0, 0); break;  /* SC_CLOSE */
        case 0xF020: ShowWindow(w, 6); break;          /* SC_MINIMIZE -> SW_MINIMIZE */
        case 0xF030: ShowWindow(w, 3); break;          /* SC_MAXIMIZE -> SW_SHOWMAXIMIZED */
        case 0xF120: ShowWindow(w, 9); break;          /* SC_RESTORE -> SW_RESTORE */
      }
      return 0;
    case WM_MOUSEWHEEL:
      /* como no Windows: a filha que nao trata a roda passa para a mae */
      if (w->parent && !w->parent->destroyed) return wsend(w->parent, m, wp_, lp);
      return 0;
    case WM_KEYDOWN:
      /* Ctrl+Enter que o programa nao usou (fora de campo de texto): amplia
       * ou restaura a janela do WIN, como nas janelas do proprio WIN. O
       * k_gui_max e do build 76: em kernel antigo nao faz nada. */
      if (wp_ == 0x0D && key_down[0x11]) {
        typedef int (*gui_max_fn)(int);
        static gui_max_fn gmax;
        static int gmax_tried;
        if (!gmax_tried) {
          gmax_tried = 1;
          gmax = (gui_max_fn)k_dl_sym(0, "k_gui_max", 0);
        }
        if (gmax) gmax(2);
      }
      return 0;
    case WM_PAINT: {
      struct paintstruct ps;
      BeginPaint(w, &ps);
      EndPaint(w, &ps);
      return 0;
    }
    case WM_ERASEBKGND: {
      struct wdc* d = dc_of((HANDLE)wp_);
      if (d && (w->cls->bg || w->cls->bg_sys)) {
        int null;
        DWORD c = brush_color(w->cls->bg ? (HANDLE)w->cls->bg : (HANDLE)w->cls->bg_sys, &null);
        if (!null) dc_fill(d, 0, 0, w->w, w->h, c);
      }
      return 1;
    }
    case WM_SETTEXT:
      win_set_text(w, (const wchar16*)lp);
      return 1;
    case WM_GETTEXT:
      return win_get_text(w, (wchar16*)lp, (int)wp_);
    case WM_GETTEXTLENGTH:
      return w->text ? (intptr_t)wstrlen16(w->text) : 0;
    case WM_SETFONT:
      w->font = gdi_of((HANDLE)wp_);
      if (lp) win_invalidate(w);
      return 0;
    case WM_GETFONT:
      return (intptr_t)w->font;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLORDLG:
      return 0;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
      return 0;
    case WM_SETCURSOR:
      /* a mae decide primeiro (TRUE = ja pos); senao o cursor da classe */
      if ((w->style & WS_CHILD) && w->parent && wsend(w->parent, WM_SETCURSOR, wp_, lp)) return 1;
      if ((lp & 0xFFFF) == 1) { /* HTCLIENT */
        HANDLE c = w->cls ? w->cls->cursor : 0;
        if (!c && w->cls && w->cls->kind == CK_EDIT && !w->cls->sub) c = WCUR_FORMA(6);
        wset_cursor(c ? c : (HANDLE)(uintptr_t)WCUR_SETA);
      }
      return 0;
  }
  return 0;
}

/* ---------- timers ---------- */
static WINAPI uintptr_t SetTimer(HANDLE h, uintptr_t id, DWORD ms, void* proc) {
  struct wgui* g = gui_get();
  struct wwin* w = win_of(h);
  struct wtimer* t;
  static uintptr_t seq = 0x7000;
  if (!g) return 0;
  wlock();
  for (t = g->timers; t; t = t->next)
    if (t->win == w && t->id == id && id) break;
  if (!t) {
    wunlock();
    t = (struct wtimer*)wzalloc(sizeof(*t));
    if (!t) return 0;
    wlock();
    t->win = w;
    t->id = id ? id : ++seq;
    t->next = g->timers;
    g->timers = t;
  }
  t->thread = w ? w->thread : me();
  t->period = ms < 1 ? 1 : ms;
  t->due = wnow_ms() + t->period;
  t->proc = proc;
  wunlock();
  wsignal_global();
  return t->id;
}
static WINAPI BOOL KillTimer(HANDLE h, uintptr_t id) {
  struct wgui* g = gui_get();
  struct wwin* w = win_of(h);
  struct wtimer** tp;
  if (!g) return 0;
  wlock();
  for (tp = &g->timers; *tp; tp = &(*tp)->next)
    if ((*tp)->win == w && (*tp)->id == id) {
      struct wtimer* t = *tp;
      *tp = t->next;
      wunlock();
      k_free(t);
      return 1;
    }
  wunlock();
  return 0;
}

/* ---------- metricas e miudezas ---------- */
int k_win_primary(int* w, int* h);
static WINAPI int GetSystemMetrics(int i) {
  int sw = 0, sh = 0, pw = 0, ph = 0;
  k_win_size(&sw, &sh);
  if (sw <= 0) {
    sw = 1024;
    sh = 768;
  }
  /* como no Windows: SCREEN = monitor principal, VIRTUALSCREEN = todos */
  if (k_win_primary(&pw, &ph) != 0 || pw <= 0) {
    pw = sw;
    ph = sh;
  }
  switch (i) {
    case 0: case 16: return pw;
    case 1: case 17: return ph;
    case 78: return sw;
    case 79: return sh;
    case 2: case 3: return 17;      /* CXVSCROLL, CYHSCROLL */
    case 4: return 23;              /* CYCAPTION */
    case 5: case 6: return 1;       /* CXBORDER */
    case 7: case 8: return 3;       /* CXFIXEDFRAME */
    case 11: case 12: return 32;    /* CXICON */
    case 13: case 14: return 32;    /* CXCURSOR */
    case 15: return 20;             /* CYMENU */
    case 32: case 33: return 4;     /* CXFRAME */
    case 49: case 50: return 16;    /* CXSMICON */
    case 80: return 1;              /* CMONITORS */
  }
  return 0;
}
static WINAPI int GetSystemMetricsForDpi(int i, DWORD dpi) {
  (void)dpi;
  return GetSystemMetrics(i);
}
static WINAPI DWORD GetDpiForSystem(void) { return 96; }
static WINAPI DWORD GetDpiForWindow(HANDLE h) {
  (void)h;
  return 96;
}
#define DPI_V2 ((HANDLE)(intptr_t)-4) /* DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 */
static WINAPI HANDLE GetThreadDpiAwarenessContext(void) { return DPI_V2; }
static WINAPI HANDLE SetThreadDpiAwarenessContext(HANDLE c) {
  (void)c;
  return DPI_V2;
}
static WINAPI HANDLE GetWindowDpiAwarenessContext(HANDLE w) {
  (void)w;
  return DPI_V2;
}
static WINAPI BOOL AreDpiAwarenessContextsEqual(HANDLE a, HANDLE b) {
  intptr_t x = (intptr_t)a, y = (intptr_t)b;
  if (x == -3 || x == -4) x = -4;
  if (y == -3 || y == -4) y = -4;
  return x == y;
}
static WINAPI int GetAwarenessFromDpiAwarenessContext(HANDLE c) {
  intptr_t x = (intptr_t)c;
  return x == -1 ? 0 : x == -2 ? 1 : x == -3 || x == -4 ? 2 : -1;
}
static WINAPI BOOL SetProcessDPIAware(void) { return 1; }
/* filtro de mensagens entre niveis de integridade (UIPI): nao ha niveis aqui */
static WINAPI BOOL ChangeWindowMessageFilterEx(void* w, DWORD msg, DWORD act, void* st) {
  (void)w; (void)msg; (void)act;
  if (st) ((DWORD*)st)[1] = 0; /* CHANGEFILTERSTRUCT.ExtStatus = MSGFLTINFO_NONE */
  return 1;
}
static WINAPI DWORD GetCaretBlinkTime(void) { return 530; } /* padrao do Windows, ms */
static WINAPI BOOL ChangeWindowMessageFilter(DWORD msg, DWORD act) {
  (void)msg; (void)act;
  return 1;
}
static WINAPI BOOL SetProcessDpiAwarenessContext(HANDLE c) {
  (void)c;
  return 1;
}
static WINAPI long SetProcessDpiAwareness(int v) {
  (void)v;
  return 0;
}
static WINAPI BOOL AdjustWindowRectEx(struct rect* r, DWORD st, BOOL menu, DWORD ex) {
  (void)menu;
  (void)ex;
  if ((st & WS_CAPTION) == WS_CAPTION) {
    r->left -= 8;
    r->right += 8;
    r->top -= 31;
    r->bottom += 8;
  }
  return 1;
}
static WINAPI BOOL AdjustWindowRect(struct rect* r, DWORD st, BOOL menu) { return AdjustWindowRectEx(r, st, menu, 0); }
/* So ha 96 dpi aqui. O LCL do Lazarus (Free Pascal) chama esta e a
 * GetWindowInfo ao posicionar a janela principal; com 0 + erro 120 ele dava
 * RaiseLastOSError e a IDE caia logo depois de criar a janela (09/12/26). */
static WINAPI BOOL AdjustWindowRectExForDpi(struct rect* r, DWORD st, BOOL menu, DWORD ex, DWORD dpi) {
  (void)dpi;
  return AdjustWindowRectEx(r, st, menu, ex);
}
static WINAPI BOOL IsProcessDPIAware(void) { return 1; }
/* WINDOWINFO: cbSize, rcWindow, rcClient (tela), dwStyle, dwExStyle,
 * dwWindowStatus, cxWindowBorders, cyWindowBorders, atomWindowType,
 * wCreatorVersion (60 bytes) */
struct winfo {
  DWORD cb;
  struct rect win, cli;
  DWORD style, exstyle, status;
  DWORD cxb, cyb;
  uint16_t atom, ver;
};
static WINAPI BOOL GetWindowInfo(HANDLE h, struct winfo* wi) {
  struct wwin* w = win_of(h);
  int x = 0, y = 0;
  if (!w || !wi) return 0;
  if (!GetWindowRect(h, &wi->win)) return 0;
  to_screen(w, &x, &y);
  wi->cli.left = x;
  wi->cli.top = y;
  wi->cli.right = x + w->w;
  wi->cli.bottom = y + w->h;
  wi->style = (DWORD)GetWindowLongPtrW(h, -16);
  wi->exstyle = (DWORD)w->exstyle;
  wi->status = GetActiveWindow() == h ? 1 : 0; /* WS_ACTIVECAPTION */
  wi->cxb = (DWORD)(wi->cli.left - wi->win.left);
  wi->cyb = (DWORD)(wi->win.bottom - wi->cli.bottom);
  wi->atom = 0;
  wi->ver = 0x0400;
  return 1;
}
/* Fonte de interface do NONCLIENTMETRICS. No Windows o CSS `system-ui` do
 * Chromium e a fonte do menu (lfMenuFont); com o nome vazio ele pulava
 * para o proximo da lista do Claude ("Segoe UI" e recusado porque a face
 * que o dwrite.c devolve se chama Inter) e caia em Roboto. Padrao: DejaVu
 * Sans, a mesma do Claude no Linux; SET WINEUIFONT=<familia> troca. Se a
 * familia nao estiver em \SODOS\FONTS o Chromium segue a lista como antes. */
static void ncm_fonts(uint8_t* p, uint32_t sz) {
  /* LOGFONTW (92 bytes) dentro do NONCLIENTMETRICSW: caption, smcaption, menu, status, message */
  static const uint32_t at[] = {24, 124, 224, 316, 408};
  char name[64];
  int i, k, n;
  if (k_getenv("WINEUIFONT", name, (int)sizeof(name)) <= 0) strcpy(name, "DejaVu Sans");
  n = (int)strlen(name);
  if (n > 31) n = 31;
  for (i = 0; i < 5; i++) {
    uint8_t* lf = p + at[i];
    wchar16* face = (wchar16*)(lf + 28);
    if (at[i] + 92 > sz) break;
    *(int32_t*)lf = -12;          /* lfHeight: 9 pt a 96 dpi */
    *(int32_t*)(lf + 16) = 400;   /* lfWeight: FW_NORMAL */
    lf[23] = 1;                   /* lfCharSet: DEFAULT_CHARSET */
    for (k = 0; k < n; k++) face[k] = (uint8_t)name[k];
    face[n] = 0;
  }
}
static WINAPI BOOL SystemParametersInfoW(DWORD a, DWORD b, void* p, DWORD f) {
  (void)b;
  (void)f;
  if (a == 0x30 && p) { /* SPI_GETWORKAREA */
    struct rect* r = (struct rect*)p;
    r->left = r->top = 0;
    r->right = GetSystemMetrics(0);
    r->bottom = GetSystemMetrics(1) - 40;
    return 1;
  }
  if (a == 0x29 && p) { /* SPI_GETNONCLIENTMETRICS: medidas zeradas, fontes com o nome da fonte de interface */
    uint32_t sz = *(uint32_t*)p;
    memset((uint8_t*)p + 4, 0, sz > 4 ? sz - 4 : 0);
    ncm_fonts((uint8_t*)p, sz);
    return 1;
  }
  /* Suavizacao de fontes. O Chromium (gfx::FontRenderParams) so liga o
   * antialias do texto se SPI_GETFONTSMOOTHING der TRUE; sem isso o Skia
   * pedia DWRITE_RENDERING_MODE_ALIASED e dwrite.c entregava glifos em
   * preto e branco (texto serrilhado no Claude). Tipo STANDARD = tons de
   * cinza: dwrite.c nao faz ClearType de verdade. */
  /* Linhas (e colunas) por giro da roda: o padrao do Windows, 3. Antes caia
   * no "zerado" abaixo, e o Chromium multiplica o giro por isso: o
   * WM_MOUSEWHEEL chegava e a pagina rolava 0 pixels. */
  if ((a == 0x68 || a == 0x6C) && p) { /* SPI_GETWHEELSCROLLLINES / CHARS */
    *(uint32_t*)p = 3;
    return 1;
  }
  if (a == 0x4A && p) { /* SPI_GETFONTSMOOTHING */
    *(BOOL*)p = 1;
    return 1;
  }
  if (a == 0x200A && p) { /* SPI_GETFONTSMOOTHINGTYPE: FE_FONTSMOOTHINGSTANDARD */
    *(uint32_t*)p = 1;
    return 1;
  }
  if (a == 0x200C && p) { /* SPI_GETFONTSMOOTHINGCONTRAST: padrao do Windows */
    *(uint32_t*)p = 1400;
    return 1;
  }
  if (a == 0x2012 && p) { /* SPI_GETFONTSMOOTHINGORIENTATION: FE_FONTSMOOTHINGORIENTATIONRGB */
    *(uint32_t*)p = 1;
    return 1;
  }
  if (p) {
    /* Valores padrao do Windows 10 para o que o WPF (SystemParameters) le:
     * com FALSE ele lanca Win32Exception (ZLauncher: o ToolTipService caia
     * no SPI_GETMOUSEHOVERTIME). */
    uint32_t* u = (uint32_t*)p;
    switch (a) {
      case 0x0003: u[0] = 6; u[1] = 10; u[2] = 1; return 1; /* SPI_GETMOUSE */
      case 0x0005: u[0] = 1; return 1;    /* SPI_GETBORDER */
      case 0x000A: u[0] = 31; return 1;   /* SPI_GETKEYBOARDSPEED */
      case 0x000E: u[0] = 600; return 1;  /* SPI_GETSCREENSAVETIMEOUT */
      case 0x0016: u[0] = 1; return 1;    /* SPI_GETKEYBOARDDELAY */
      case 0x0019: u[0] = 1; return 1;    /* SPI_GETICONTITLEWRAP */
      case 0x001B: u[0] = 0; return 1;    /* SPI_GETMENUDROPALIGNMENT */
      case 0x001F: /* SPI_GETICONTITLELOGFONT: LOGFONTW da fonte de interface */
        memset(p, 0, 92);
        {
          uint8_t tmp[500];
          memset(tmp, 0, sizeof(tmp));
          ncm_fonts(tmp, sizeof(tmp));
          memcpy(p, tmp + 24, 92);
        }
        return 1;
      case 0x0026: u[0] = 1; return 1;    /* SPI_GETDRAGFULLWINDOWS */
      case 0x002D: /* SPI_GETICONMETRICS */
        if (u[0] >= 16) {
          u[1] = 75;
          u[2] = 75;
          u[3] = 1;
        }
        return 1;
      case 0x0032: case 0x0034: case 0x0036: case 0x003A: case 0x003C: case 0x003E:
      case 0x0042: case 0x0048: case 0x002B: case 0x0044:
        /* FILTERKEYS, TOGGLEKEYS, MOUSEKEYS, STICKYKEYS, ACCESSTIMEOUT,
         * SERIALKEYS, HIGHCONTRAST, ANIMATION, MINIMIZEDMETRICS (cbSize na
         * frente): tudo desligado. KEYBOARDPREF (0x44): BOOL */
        if (a == 0x0044) u[0] = 0;
        else if (u[0] > 4 && u[0] <= 256) memset(u + 1, 0, u[0] - 4);
        return 1;
      case 0x0038: case 0x0046: case 0x005E: case 0x005F: u[0] = 0; return 1; /* SHOWSOUNDS, SCREENREADER, MOUSETRAILS, SNAPTODEFBUTTON */
      case 0x0064: case 0x0065: u[0] = 4; return 1;   /* SPI_GETMOUSEHOVERWIDTH / HEIGHT */
      case 0x0066: u[0] = 400; return 1;               /* SPI_GETMOUSEHOVERTIME */
      case 0x006A: u[0] = 400; return 1;               /* SPI_GETMENUSHOWDELAY */
      case 0x0070: u[0] = 10; return 1;                /* SPI_GETMOUSESPEED */
      case 0x2000: u[0] = 200000; return 1; /* SPI_GETFOREGROUNDLOCKTIMEOUT */
      case 0x2002: u[0] = 0; return 1;      /* SPI_GETACTIVEWNDTRKTIMEOUT */
      case 0x2004: u[0] = 3; return 1;      /* SPI_GETFOREGROUNDFLASHCOUNT */
      case 0x2006: case 0x200E: case 0x2010: u[0] = 1; return 1; /* CARETWIDTH, FOCUSBORDERWIDTH/HEIGHT */
      case 0x2008: u[0] = 1200; return 1;   /* SPI_GETMOUSECLICKLOCKTIME */
      case 0x2016: u[0] = 5; return 1;      /* SPI_GETMESSAGEDURATION */
    }
    if (a >= 0x1000 && a < 0x2000 && !(a & 1)) {
      /* SPI_GET* de BOOL (efeitos visuais): os ligados no Windows 10 */
      switch (a) {
        case 0x1002: case 0x1004: case 0x1006: case 0x1008: case 0x100E: case 0x1012:
        case 0x1014: case 0x1016: case 0x1018: case 0x101A: case 0x1020: case 0x1024:
        case 0x103E: case 0x1042: case 0x1048:
          *(BOOL*)p = 1;
          break;
        default:
          *(BOOL*)p = 0;
      }
      return 1;
    }
  }
  {
    static volatile int nlog;
    if (__sync_fetch_and_add(&nlog, 1) < 16) wlogx("SystemParametersInfo sem resposta: ", a);
  }
  if (p) memset(p, 0, 4);
  return 0;
}
/* Cursores do sistema (IDC_*) com forma no WIN; os outros e os dos
 * recursos do programa ficam a seta. */
static HANDLE cursor_sys(uintptr_t id) {
  switch (id) {
    case 32644: return WCUR_FORMA(1); /* IDC_SIZEWE */
    case 32645: return WCUR_FORMA(2); /* IDC_SIZENS */
    case 32642: return WCUR_FORMA(3); /* IDC_SIZENWSE */
    case 32643: return WCUR_FORMA(4); /* IDC_SIZENESW */
    case 32646: return WCUR_FORMA(5); /* IDC_SIZEALL */
    case 32513: return WCUR_FORMA(6); /* IDC_IBEAM */
  }
  return (HANDLE)(uintptr_t)WCUR_SETA;
}
static WINAPI HANDLE LoadCursorW(HANDLE inst, const wchar16* name) {
  if (!inst && (uintptr_t)name < 0x10000) return cursor_sys((uintptr_t)name);
  return (HANDLE)(uintptr_t)WCUR_SETA;
}
static WINAPI HANDLE LoadIconW(HANDLE inst, const wchar16* name) {
  (void)inst;
  (void)name;
  return (HANDLE)(uintptr_t)0x10024;
}
HANDLE wicon_new(void); /* uimisc.c */
HANDLE WINAPI wLoadBitmapW(HANDLE inst, const wchar16* name);
static WINAPI HANDLE LoadImageW(HANDLE inst, const wchar16* name, DWORD type, int cx, int cy, DWORD fl) {
  (void)cx;
  (void)cy;
  if (type == 0 && !(fl & 0x10)) { /* IMAGE_BITMAP, sem LR_LOADFROMFILE */
    struct wmod* m = pe_from_handle(inst);
    uint32_t size = 0;
    const uint8_t* e = m ? pe_find_resource(m, 2, (uintptr_t)name, &size) : 0;
    if (e) return bitmap_from_dib(m->base + *(const uint32_t*)e, 0);
    return 0;
  }
  if (type == 2 && !inst && (uintptr_t)name < 0x10000) return cursor_sys((uintptr_t)name); /* OCR_* = IDC_* */
  if (type == 1 && !(fl & 0x8000)) return wicon_new(); /* icone sem LR_SHARED: um por pedido */
  return (HANDLE)(uintptr_t)(type == 2 ? 0x10020 : 0x10024);
}
static WINAPI BOOL DestroyIcon(HANDLE h) {
  (void)h;
  return 1;
}
static WINAPI HANDLE CopyImage(HANDLE h, DWORD type, int cx, int cy, DWORD fl) {
  (void)cx; (void)cy; (void)fl;
  if (type == 1 && h) return wicon_new(); /* IMAGE_ICON: handle novo (ver wicon_new) */
  return h;
}
static WINAPI BOOL DrawIconEx(HANDLE dc, int x, int y, HANDLE icon, int cx, int cy, DWORD step, HANDLE br, DWORD fl) {
  (void)dc; (void)x; (void)y; (void)icon; (void)cx; (void)cy; (void)step; (void)br; (void)fl;
  return 1;
}
static WINAPI BOOL DrawIcon(HANDLE dc, int x, int y, HANDLE icon) { return DrawIconEx(dc, x, y, icon, 0, 0, 0, 0, 3); }
/* A forma vai para o WIN (k_gui_cursor, build 497); kernel antigo: nada
 * muda na tela. SetCursor(0) e ShowCursor(FALSE) escondem a seta (SETA_NADA,
 * build 523; antes vira a seta): a SDL dos jogos com a mira presa esconde e
 * recentraliza, e a seta do WIN andando solta por cima confundia a mira e
 * o menu do AssaultCube. O WIN so aplica a forma na janela com foco. */
#define WSETA_NADA 7
static HANDLE cur_now = (HANDLE)(uintptr_t)WCUR_SETA;
static void cur_send(struct wgui* g, uintptr_t v) {
  typedef int (*kc_fn)(int);
  static kc_fn kc;
  static int tried;
  int n = v > 0x10040u && v <= 0x10046u ? (int)(v - 0x10040u) : 0;
  if (g && (g->cur_null || g->show_cnt < 0)) n = WSETA_NADA;
  if (!tried) {
    kc = (kc_fn)k_dl_sym(0, "k_gui_cursor", 0);
    tried = 1;
  }
  if (!kc || (g && g->cur_sent == n + 1)) return;
  /* so guarda o que o kernel aceitou: a SDL esconde a seta antes de a janela
   * existir (k_gui_cursor -1) e, guardado, o pedido nunca mais ia */
  {
    int r = kc(n);
    if (g && r == 0) g->cur_sent = n + 1;
  }
}
HANDLE wset_cursor(HANDLE c) {
  struct wgui* g = gui_get();
  HANDLE old = cur_now;
  if (g) g->cur_null = !c;
  if (c) cur_now = c;
  cur_send(g, (uintptr_t)cur_now);
  return old;
}
static WINAPI HANDLE SetCursor(HANDLE c) { return wset_cursor(c); }
static WINAPI HANDLE GetCursor(void) { return cur_now; }
static WINAPI BOOL GetCursorPos(struct point* p) {
  struct wgui* g = (struct wgui*)wp()->user;
  int x = mouse_sx, y = mouse_sy;
  glm_screen(g, &x, &y);
  p->x = x + (g ? g->scr_dx + g->warp_dx : 0);
  p->y = y + (g ? g->scr_dy + g->warp_dy : 0);
  return 1;
}
/* SetCursorPos: o kernel nao move o cursor do WIN, entao o processo guarda
 * a diferenca e o GetCursorPos passa a responder a posicao pedida (andando
 * junto com o rato de verdade). Antes era um "nao faz nada": a SDL 1.2 com o
 * rato preso (mira do AssaultCube) le o cursor, ve que nao esta no centro,
 * gera movimento e centraliza com SetCursorPos; sem efeito, cada
 * SDL_PollEvent gerava outro evento e o jogo nunca saia do laco de eventos
 * (travava ao clicar/atirar). */
/* Com a seta longe do ponto pedido (mais de 1/4 da janela), ela tambem vai
 * para la de verdade (k_gui_warp, build 523): sem isso a seta do WIN, solta,
 * chegava a borda da tela e a mira parava de virar. So de vez em quando, nao
 * a cada SetCursorPos: os movimentos que ja estavam na fila do WIN vem da
 * posicao antiga (mouse_rebase conserta). */
static void cur_recenter(struct wgui* g, int x, int y) {
  typedef int (*kw_fn)(int, int);
  static kw_fn kw;
  static int tried;
  struct wwin* w = g->active;
  int rx = x - g->scr_dx, ry = y - g->scr_dy, lim;
  if (!tried) {
    kw = (kw_fn)k_dl_sym(0, "k_gui_warp", 0);
    tried = 1;
  }
  if (!kw || g->cur_root || !w || w->destroyed || !g->raw_on) return;
  glm_unscreen(g, &rx, &ry);
  lim = (w->w < w->h ? w->w : w->h) / 4;
  if (lim < 16) lim = 16;
  if (rx - mouse_sx < lim && mouse_sx - rx < lim && ry - mouse_sy < lim && mouse_sy - ry < lim) return;
  if (kw(rx, ry) != 0) return;
  g->rb_px = mouse_sx;
  g->rb_py = mouse_sy;
  g->rb_cx = rx;
  g->rb_cy = ry;
  g->rb_until = wnow_ms() + 150;
  mouse_sx = rx;
  mouse_sy = ry;
}
static WINAPI BOOL SetCursorPos(int x, int y) {
  struct wgui* g = gui_get();
  int mx, my;
  if (!g) return 0;
  cur_recenter(g, x, y);
  mx = mouse_sx;
  my = mouse_sy;
  glm_screen(g, &mx, &my);
  g->warp_dx = x - (mx + g->scr_dx);
  g->warp_dy = y - (my + g->scr_dy);
  return 1;
}
/* Janela mais funda no ponto (tela = canvas). O Chromium a pergunta para cada
 * WM_MOUSEWHEEL; com 0 ele descartava a roda. */
static WINAPI HANDLE WindowFromPoint(struct point pt) {
  struct wgui* g = gui_get();
  struct wwin* t;
  int title, x, y;
  if (!g) return 0;
  t = hit_top(g, g->cur_root, pt.x, pt.y, &title);
  if (!t) return 0;
  if (title) return t;
  return hit_child(t, pt.x - t->cx, pt.y - t->cy, &x, &y);
}
/* contador como no Windows: comeca em 0 (com rato), a seta some abaixo de 0 */
static WINAPI int ShowCursor(BOOL s) {
  struct wgui* g = gui_get();
  if (!g) return s ? 1 : 0;
  g->show_cnt += s ? 1 : -1;
  cur_send(g, (uintptr_t)cur_now);
  return g->show_cnt;
}
static WINAPI short GetKeyState(int vk) {
  if (vk == 0x10 || vk == 0xA0 || vk == 0xA1) vk = key_down[0x10] ? 0x10 : vk; /* Shift */
  if (vk == 0xA2 || vk == 0xA3) vk = 0x11;                                   /* Ctrl esq/dir */
  /* como o Windows: apertada = 0xFF80 (ha codigo que testa 0x8000 e codigo
   * que testa 0x80) */
  return vk >= 0 && vk < 256 && key_down[vk] ? (short)0xFF80 : 0;
}
static WINAPI short GetAsyncKeyState(int vk) { return GetKeyState(vk); }
static WINAPI HANDLE MonitorFromWindow(HANDLE h, DWORD f) {
  (void)h;
  (void)f;
  return (HANDLE)(uintptr_t)0x10030;
}
static WINAPI HANDLE MonitorFromPoint(int64_t pt, DWORD f) {
  (void)pt;
  (void)f;
  return (HANDLE)(uintptr_t)0x10030;
}
static WINAPI BOOL GetMonitorInfoW(HANDLE m, DWORD* mi) {
  struct rect r;
  (void)m;
  r.left = r.top = 0;
  r.right = GetSystemMetrics(0);
  r.bottom = GetSystemMetrics(1);
  memcpy(mi + 1, &r, sizeof(r));
  r.bottom -= 40;
  memcpy(mi + 5, &r, sizeof(r));
  mi[9] = 1; /* MONITORINFOF_PRIMARY */
  if (mi[0] >= 104) { /* MONITORINFOEXW: o GDK casa o szDevice com o EnumDisplayDevicesW */
    static const char dev[] = "\\\\.\\DISPLAY1";
    wchar16* d = (wchar16*)(mi + 10);
    int i;
    for (i = 0; dev[i]; i++) d[i] = (wchar16)dev[i];
    d[i] = 0;
  }
  return 1;
}
static WINAPI BOOL MessageBeep(DWORD t) {
  (void)t;
  return 1;
}
static WINAPI BOOL SetUserObjectInformationW(HANDLE h, int i, void* p, DWORD n) {
  (void)h; (void)i; (void)p; (void)n;
  return 1;
}
static WINAPI DWORD WaitForInputIdle(HANDLE h, DWORD ms) {
  (void)h;
  (void)ms;
  return 0;
}
static WINAPI BOOL SetProcessDefaultLayout(DWORD l) {
  (void)l;
  return 1;
}
static WINAPI BOOL FlashWindowEx(void* p) {
  (void)p;
  return 0;
}
static WINAPI BOOL IsWindowUnicode(HANDLE h) {
  (void)h;
  return 1;
}
/* ---------- retangulos ---------- */
static WINAPI BOOL SetRect(struct rect* r, int l, int t, int ri, int b) {
  r->left = l;
  r->top = t;
  r->right = ri;
  r->bottom = b;
  return 1;
}
static WINAPI BOOL SetRectEmpty(struct rect* r) { return SetRect(r, 0, 0, 0, 0); }
static WINAPI BOOL CopyRect(struct rect* d, const struct rect* s) {
  *d = *s;
  return 1;
}
static WINAPI BOOL OffsetRect(struct rect* r, int dx, int dy) {
  r->left += dx;
  r->right += dx;
  r->top += dy;
  r->bottom += dy;
  return 1;
}
static WINAPI BOOL InflateRect(struct rect* r, int dx, int dy) {
  r->left -= dx;
  r->right += dx;
  r->top -= dy;
  r->bottom += dy;
  return 1;
}
static WINAPI BOOL PtInRect(const struct rect* r, int64_t pt) {
  int x = (int)(int32_t)pt, y = (int)(int32_t)(pt >> 32);
  return x >= r->left && x < r->right && y >= r->top && y < r->bottom;
}
static WINAPI BOOL IsRectEmpty(const struct rect* r) { return r->right <= r->left || r->bottom <= r->top; }
static WINAPI BOOL EqualRect(const struct rect* a, const struct rect* b) {
  return a->left == b->left && a->top == b->top && a->right == b->right && a->bottom == b->bottom;
}
static WINAPI BOOL IntersectRect(struct rect* d, const struct rect* a, const struct rect* b) {
  d->left = a->left > b->left ? a->left : b->left;
  d->top = a->top > b->top ? a->top : b->top;
  d->right = a->right < b->right ? a->right : b->right;
  d->bottom = a->bottom < b->bottom ? a->bottom : b->bottom;
  if (d->right <= d->left || d->bottom <= d->top) {
    SetRectEmpty(d);
    return 0;
  }
  return 1;
}
static WINAPI BOOL UnionRect(struct rect* d, const struct rect* a, const struct rect* b) {
  d->left = a->left < b->left ? a->left : b->left;
  d->top = a->top < b->top ? a->top : b->top;
  d->right = a->right > b->right ? a->right : b->right;
  d->bottom = a->bottom > b->bottom ? a->bottom : b->bottom;
  return 1;
}

/* ---------- janelas em camadas (WS_EX_LAYERED) ----------
 * O Chromium desenha menus, baloes, a lista do omnibox e os dialogos dele
 * num bitmap (secao compartilhada com o processo GPU) e manda para a janela
 * com UpdateLayeredWindow(hwnd, 0, &pos, &tam, dc_do_bitmap, &origem, 0,
 * &blend, ULW_ALPHA): BGRA pre-multiplicado. Os pixels vao para a superficie
 * da janela (RGBA, com o alfa) e o compose mistura com o que esta atras.
 * Antes era um esboco que nao copiava nada: os menus ficavam vazios. */
struct blendfn {
  uint8_t op, flags, const_alpha, alpha_fmt;
};
static WINAPI BOOL UpdateLayeredWindow(HANDLE h, HANDLE dd, const struct point* pt, const int32_t* sz, HANDLE ds,
                                       const struct point* sp, DWORD key, const struct blendfn* bl, DWORD fl) {
  struct wgui* g = gui_get();
  struct wwin* w = win_of(h);
  struct wdc* d = ds ? dc_of(ds) : 0;
  struct surf* src = d ? dc_surf(d) : 0;
  int pm = (fl & 2) && bl && (bl->alpha_fmt & 1); /* ULW_ALPHA com AC_SRC_ALPHA */
  unsigned ca = (fl & 2) && bl ? bl->const_alpha : 255;
  int x, y, sx = sp ? sp->x : 0, sy = sp ? sp->y : 0;
  (void)dd;
  (void)key;
  if (!w || w->parent || !g) {
    wset_lasterr(87); /* ERROR_INVALID_PARAMETER */
    return 0;
  }
  if (pt) {
    w->x = pt->x;
    w->y = pt->y;
  }
  w->layered = 1;
  if (sz && sz[0] > 0 && sz[1] > 0) {
    w->ask_w = sz[0];
    w->ask_h = sz[1];
  }
  if (sz && sz[0] > 0 && sz[1] > 0 && (sz[0] != w->s.w || sz[1] != w->s.h)) top_resize(w, sz[0], sz[1], 0);
  if (src && src->px && w->s.px) {
    /* as filhas (o WebBrowser do WPF, num HwndHost) ficam por cima do
     * bitmap, como na composicao do Windows 8+: os pixels delas nao mudam */
    struct rect kids[8];
    int nk = win_child_rects(w, kids, 8), k;
    for (y = 0; y < w->s.h; y++) {
      int yy = sy + y;
      const uint8_t* srow;
      uint8_t* o = w->s.px + (size_t)y * (size_t)w->s.w * 4;
      int kl = 0, kr = 0; /* uma faixa de filha nesta linha (a primeira) */
      for (k = 0; k < nk; k++)
        if (y >= kids[k].top && y < kids[k].bottom) {
          kl = kids[k].left;
          kr = kids[k].right;
          break;
        }
      if (yy < 0 || yy >= src->h) {
        memset(o, 0, (size_t)w->s.w * 4);
        continue;
      }
      srow = src->px + (size_t)(src->bottom_up ? src->h - 1 - yy : yy) * (size_t)src->w * 4;
      for (x = 0; x < w->s.w; x++, o += 4) {
        int xx = sx + x;
        const uint8_t* p;
        unsigned a;
        if (x >= kl && x < kr) continue;
        if (xx < 0 || xx >= src->w) {
          o[0] = o[1] = o[2] = o[3] = 0;
          continue;
        }
        p = srow + (size_t)xx * 4;
        a = pm ? p[3] : 255;
        if (src->rgba) {
          o[0] = p[0];
          o[1] = p[1];
          o[2] = p[2];
        } else { /* DIB: B,G,R,A */
          o[0] = p[2];
          o[1] = p[1];
          o[2] = p[0];
        }
        o[3] = (uint8_t)a;
        if (ca < 255) { /* SourceConstantAlpha: tudo (ja pre-multiplicado) vezes ca */
          o[0] = (uint8_t)(o[0] * ca / 255);
          o[1] = (uint8_t)(o[1] * ca / 255);
          o[2] = (uint8_t)(o[2] * ca / 255);
          o[3] = (uint8_t)(o[3] * ca / 255);
        }
      }
    }
  }
  /* so recompor: um WM_PAINT aqui faria o Chromium desenhar de novo, em laco */
  g->canvas_dirty = 1;
  g->present_pending = 1;
  wsignal_global();
  return 1;
}

/* UpdateLayeredWindowIndirect: o mesmo, com os argumentos numa estrutura (e o
 * retangulo sujo, que aqui nao poupa nada). O WPF usa esta nas janelas com
 * AllowsTransparency; sem ela o milcore dava UCEERR_RENDERTHREADFAILURE
 * (0x88980406) e o ZLauncher caia ao abrir o dialogo do CHECK. */
struct ulw_info {
  DWORD size;
  HANDLE dst;
  const struct point* pt;
  const int32_t* sz;
  HANDLE src;
  const struct point* sp;
  DWORD key;
  const struct blendfn* bl;
  DWORD flags;
  const struct rect* dirty;
};
static WINAPI BOOL UpdateLayeredWindowIndirect(HANDLE h, const struct ulw_info* i) {
  if (!i) {
    wset_lasterr(87);
    return 0;
  }
  return UpdateLayeredWindow(h, i->dst, i->pt, i->sz, i->src, i->sp, i->key, i->bl, i->flags);
}
/* Janela em camadas pintada pelo WM_PAINT (alfa constante ou cor-chave):
 * aqui opaca, como uma janela comum. */
static WINAPI BOOL SetLayeredWindowAttributes(HANDLE h, DWORD key, uint8_t a, DWORD fl) {
  struct wwin* w = win_of(h);
  struct wgui* g = gui_get();
  (void)key;
  (void)a;
  (void)fl;
  if (!w) return 0;
  if (w->layered && !w->parent) {
    w->layered = 0;
    surf_fill(&w->s, 0, 0, w->s.w, w->s.h, sys_color(15));
    w->dirty = 1;
    if (g) g->canvas_dirty = 1;
  }
  return 1;
}

#define S(n) {#n, (void*)n}
const struct wine_sym gui_syms[] = {
    S(RegisterClassExW), S(RegisterClassW), S(UnregisterClassW), S(GetClassInfoExW), S(GetClassInfoW),
    S(GetClassNameW), S(GetClassLongPtrW), S(SetClassLongPtrW), S(CreateWindowExW), S(CreateWindowExA),
    S(DestroyWindow), S(ShowWindow), S(UpdateWindow), S(InvalidateRect), S(ValidateRect), S(RedrawWindow),
    S(IsWindow), S(IsWindowVisible), S(IsWindowEnabled), {"EnableWindow", (void*)wEnableWindow}, S(GetClientRect),
    S(GetWindowRect), S(ClientToScreen), S(ScreenToClient), S(MapWindowPoints), S(SetWindowPos), S(MoveWindow),
    S(GetParent), S(GetAncestor), S(SetParent), S(IsChild), S(GetWindow), S(GetTopWindow), S(GetDlgCtrlID),
    S(SetWindowTextW), S(SetWindowTextA), S(GetWindowTextW), S(GetWindowTextLengthW), S(SetWindowLongPtrW),
    S(GetWindowLongPtrW), S(SetWindowLongW), S(GetWindowLongW), S(GetWindowThreadProcessId), S(SetFocus),
    S(GetFocus), S(GetActiveWindow), S(SetActiveWindow), S(SetForegroundWindow), S(BringWindowToTop),
    S(GetForegroundWindow), S(GetDesktopWindow), S(GetShellWindow), S(IsIconic), S(IsZoomed), S(FindWindowExW),
    S(FindWindowW), S(EnumChildWindows), S(EnumWindows), S(GetCapture), S(SetCapture), S(ReleaseCapture), S(EnumThreadWindows),
    {"GetMessageW", (void*)wGetMessageW}, S(PeekMessageW), S(WaitMessage), S(TranslateMessage),
    {"DispatchMessageW", (void*)wDispatchMessageW}, S(PostMessageW), S(PostThreadMessageW), S(PostQuitMessage),
    S(SendMessageW), S(SendMessageTimeoutW), S(SendNotifyMessageW), S(CallWindowProcW),
    S(MsgWaitForMultipleObjectsEx), S(MsgWaitForMultipleObjects), S(GetQueueStatus), S(BeginPaint), S(EndPaint),
    {"DefWindowProcW", (void*)wDefWindowProcW}, S(SetTimer), S(KillTimer), S(GetSystemMetrics),
    S(GetSystemMetricsForDpi), S(GetDpiForSystem), S(GetDpiForWindow), S(GetThreadDpiAwarenessContext), S(SetThreadDpiAwarenessContext), S(GetWindowDpiAwarenessContext), S(AreDpiAwarenessContextsEqual), S(GetAwarenessFromDpiAwarenessContext), S(SetProcessDPIAware), S(ChangeWindowMessageFilterEx), S(ChangeWindowMessageFilter), S(GetCaretBlinkTime),
    S(SetProcessDpiAwarenessContext), S(SetProcessDpiAwareness), S(AdjustWindowRectEx), S(AdjustWindowRect),
    S(AdjustWindowRectExForDpi), S(IsProcessDPIAware), S(GetWindowInfo),
    S(SystemParametersInfoW), S(LoadCursorW), S(LoadIconW), S(LoadImageW), S(DestroyIcon), S(CopyImage),
    S(DrawIconEx), S(DrawIcon), S(SetCursor), S(GetCursor), S(GetCursorPos), S(SetCursorPos), S(WindowFromPoint), S(ShowCursor), S(GetKeyState), S(GetAsyncKeyState),
    S(MonitorFromWindow), S(MonitorFromPoint), S(GetMonitorInfoW), S(MessageBeep), S(SetUserObjectInformationW),
    S(WaitForInputIdle), S(SetProcessDefaultLayout), S(FlashWindowEx),
    S(IsWindowUnicode), S(SetRect), S(SetRectEmpty), S(CopyRect), S(OffsetRect), S(InflateRect), S(PtInRect),
    S(IsRectEmpty), S(EqualRect), S(IntersectRect), S(UnionRect), S(UpdateLayeredWindow), S(UpdateLayeredWindowIndirect),
    S(SetLayeredWindowAttributes),
    {0, 0}};

/* [wine-dump] (smp wine): as janelas de um processo. So le; roda na tarefa do
 * mundo, sem a trava (lista pode mudar no meio: limita a 300). */
char* wd_cat(char* o, char* end, const char* s);
char* wd_dec(char* o, char* end, uint64_t v);
char* wd_hex(char* o, char* end, uint64_t v);
static char* wd_w16(char* o, char* end, const wchar16* s, int max) {
  int k;
  for (k = 0; s && k < max && s[k] && o < end; k++) *o++ = s[k] < 128 && s[k] >= 32 ? (char)s[k] : '?';
  return o;
}
void wgui_dump(struct wproc* p, uint32_t pid) {
  struct wgui* g = p ? (struct wgui*)p->user : 0;
  struct wwin* w;
  int n = 0;
  if (!g) return;
  for (w = g->wins; w && n < 300; w = w->next, n++) {
    char line[300], *o = line, *end = line + sizeof(line) - 2;
    if (w->magic != WIN_MAGIC) break;
    o = wd_cat(o, end, "[wine-dump] pid ");
    o = wd_dec(o, end, pid);
    o = wd_cat(o, end, w->parent ? "   janela " : " JANELA ");
    o = wd_hex(o, end, (uint64_t)(uintptr_t)w);
    o = wd_cat(o, end, " mae ");
    o = wd_hex(o, end, (uint64_t)(uintptr_t)w->parent);
    o = wd_cat(o, end, " classe '");
    if (w->cls) o = wd_w16(o, end, w->cls->name, 40);
    o = wd_cat(o, end, "' texto '");
    o = wd_w16(o, end, w->text, 40);
    o = wd_cat(o, end, "' estilo ");
    o = wd_hex(o, end, w->style);
    o = wd_cat(o, end, "/");
    o = wd_hex(o, end, w->exstyle);
    o = wd_cat(o, end, w->visible ? " vis" : " oculta");
    if (!w->enabled) o = wd_cat(o, end, " desab");
    if (w->destroyed) o = wd_cat(o, end, " DESTRUIDA");
    if (w->modal) o = wd_cat(o, end, " modal");
    if (w->dirty) o = wd_cat(o, end, " suja");
    if (w == g->canvas_main) o = wd_cat(o, end, " PRINCIPAL");
    if (w == g->active) o = wd_cat(o, end, " ativa");
    o = wd_cat(o, end, " ");
    o = wd_dec(o, end, (uint64_t)(int64_t)w->x);
    o = wd_cat(o, end, ",");
    o = wd_dec(o, end, (uint64_t)(int64_t)w->y);
    o = wd_cat(o, end, " ");
    o = wd_dec(o, end, (uint64_t)(int64_t)w->w);
    o = wd_cat(o, end, "x");
    o = wd_dec(o, end, (uint64_t)(int64_t)w->h);
    if (!w->parent) {
      o = wd_cat(o, end, " z ");
      o = wd_dec(o, end, (uint64_t)(int64_t)w->z);
      o = wd_cat(o, end, w->framed ? " moldura" : "");
    }
    *o++ = '\n';
    k_dbg(line, (int)(o - line));
  }
}
