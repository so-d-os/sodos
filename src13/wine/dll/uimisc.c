/*
 * uimisc.c - O resto do USER32/COMCTL32/SHELL32/UXTHEME/GDIPLUS que um
 * programa grafico "de verdade" (WinRAR.exe, por exemplo) importa.
 *
 * O que da para fazer certo sem desenho fica certo: mensagens registradas,
 * propriedades de janela, subclasses do comctl32, menus (guardados, mas ainda
 * sem barra desenhada), area de transferencia dentro do processo, ImageList
 * como lista de icones. O resto responde "nao ha" do jeito que o Windows
 * responde quando a funcao falha, para o programa seguir pelo caminho normal
 * de erro em vez de cair no stub (que encerra o processo).
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"
#include "gui_int.h"
#include "../../c_compiler/gui/menu.h"

#define E_FAIL_ 0x80004005L
#define E_NOTIMPL_ 0x80004001L
#define E_NOINTERFACE_ 0x80004002L

static int ieq16(const wchar16* a, const wchar16* b) {
  for (;; a++, b++) {
    wchar16 x = *a, y = *b;
    if (x >= 'a' && x <= 'z') x -= 32;
    if (y >= 'a' && y <= 'z') y -= 32;
    if (x != y) return 0;
    if (!x) return 1;
  }
}

/* ---------- mensagens e formatos registrados (0xC000..0xFFFF) ---------- */
static wchar16* reg_names[256];
static int reg_n;
static WINAPI DWORD RegisterWindowMessageW(const wchar16* name) {
  int i;
  DWORD r = 0;
  if (!name || !*name) return 0;
  wlock();
  for (i = 0; i < reg_n; i++)
    if (ieq16(reg_names[i], name)) r = 0xC000u + (DWORD)i;
  if (!r && reg_n < 256) {
    size_t n = (wstrlen16(name) + 1) * 2;
    /* sem dono: a tabela e de todos os processos (com k_malloc o nome sumia
     * junto com o processo que registrou e a busca lia memoria solta) */
    wchar16* d = (wchar16*)k_malloc_shared((unsigned)n);
    if (d) {
      memcpy(d, name, n);
      reg_names[reg_n] = d;
      r = 0xC000u + (DWORD)reg_n++;
    }
  }
  wunlock();
  return r;
}
static WINAPI DWORD RegisterWindowMessageA(const char* name) {
  wchar16* w = wdup8to16(name);
  DWORD r = w ? RegisterWindowMessageW(w) : 0;
  k_free(w);
  return r;
}
static WINAPI DWORD RegisterClipboardFormatW(const wchar16* name) { return RegisterWindowMessageW(name); }

/* ---------- propriedades de janela ---------- */
/* Uma lista para todos os processos: cada entrada guarda o pid do SODOS e sai
 * no fim do processo (wprops_pid_gone). Antes as entradas de um processo
 * morto ficavam ligadas com a memoria ja solta (falta no SetPropW do proximo). */
struct prop {
  struct prop* next;
  uint32_t kpid;
  HANDLE hwnd;
  uintptr_t atom;  /* nome curto (ATOM) */
  wchar16* name;
  HANDLE val;
};
static struct prop* props;
static int prop_match(struct prop* p, HANDLE h, const wchar16* name) {
  if (p->hwnd != h) return 0;
  if ((uintptr_t)name < 0x10000) return p->atom == (uintptr_t)name;
  return p->name && ieq16(p->name, name);
}
static void prop_free(struct prop* p) {
  if (p->name) k_free_shared(p->name);
  k_free_shared(p);
}
static void subs_pid_gone(uint32_t kpid);
static void menus_pid_gone(uint32_t kpid);
/* util.c (wine_pid_gone): propriedades e subclasses das janelas do processo que acabou */
void wprops_pid_gone(uint32_t kpid) {
  struct prop** pp;
  int locked = wlock_try_ms(200);
  for (pp = &props; *pp;) {
    struct prop* p = *pp;
    if (p->kpid == kpid) {
      *pp = p->next;
      prop_free(p);
    } else {
      pp = &p->next;
    }
  }
  subs_pid_gone(kpid);
  menus_pid_gone(kpid);
  if (locked) wunlock();
}
static WINAPI BOOL SetPropW(HANDLE h, const wchar16* name, HANDLE v) {
  struct prop* p;
  wlock();
  for (p = props; p; p = p->next)
    if (prop_match(p, h, name)) break;
  if (!p) {
    p = (struct prop*)k_malloc_shared(sizeof(*p));
    if (!p) {
      wunlock();
      return 0;
    }
    memset(p, 0, sizeof(*p));
    p->kpid = wp()->kpid;
    p->hwnd = h;
    if ((uintptr_t)name < 0x10000) {
      p->atom = (uintptr_t)name;
    } else {
      size_t n = (wstrlen16(name) + 1) * 2;
      p->name = (wchar16*)k_malloc_shared((unsigned)n);
      if (p->name) memcpy(p->name, name, n);
    }
    p->next = props;
    props = p;
  }
  p->val = v;
  wunlock();
  return 1;
}
static WINAPI HANDLE GetPropW(HANDLE h, const wchar16* name) {
  struct prop* p;
  HANDLE v = 0;
  wlock();
  for (p = props; p; p = p->next)
    if (prop_match(p, h, name)) {
      v = p->val;
      break;
    }
  wunlock();
  return v;
}
static WINAPI HANDLE RemovePropW(HANDLE h, const wchar16* name) {
  struct prop** pp;
  HANDLE v = 0;
  wlock();
  for (pp = &props; *pp; pp = &(*pp)->next)
    if (prop_match(*pp, h, name)) {
      struct prop* p = *pp;
      *pp = p->next;
      v = p->val;
      prop_free(p);
      break;
    }
  wunlock();
  return v;
}

/* ---------- subclasses do comctl32 (SetWindowSubclass e cia.) ---------- */
typedef intptr_t(WINAPI* subproc_fn)(HANDLE, DWORD, uintptr_t, intptr_t, uintptr_t, uintptr_t);
#define MAX_SUB 8
struct subcls {
  struct subcls* next;
  uint32_t kpid;  /* sai da lista no fim do processo (wprops_pid_gone) */
  HANDLE hwnd;
  wndproc_fn orig;
  int n;
  int depth;  /* indice da subclasse sendo chamada agora (-1 = nenhuma) */
  subproc_fn fn[MAX_SUB];
  uintptr_t id[MAX_SUB], ref[MAX_SUB];
};
static struct subcls* subs;
static void subs_pid_gone(uint32_t kpid) {
  struct subcls** sp;
    for (sp = &subs; *sp;) {
      struct subcls* x = *sp;
      if (x->kpid == kpid) {
        *sp = x->next;
        k_free_shared(x);
      } else {
        sp = &x->next;
      }
    }
}
static struct subcls* sub_find(HANDLE h) {
  struct subcls* s;
  for (s = subs; s; s = s->next)
    if (s->hwnd == h) return s;
  return 0;
}
static intptr_t sub_call(struct subcls* s, int i, HANDLE h, DWORD m, uintptr_t wp_, intptr_t lp) {
  int save = s->depth;
  intptr_t r;
  s->depth = i;
  if (i < 0) r = s->orig ? s->orig(h, m, wp_, lp) : 0;
  else r = s->fn[i](h, m, wp_, lp, s->id[i], s->ref[i]);
  s->depth = save;
  return r;
}
static WINAPI intptr_t sub_dispatch(HANDLE h, DWORD m, uintptr_t wp_, intptr_t lp) {
  struct subcls* s = sub_find(h);
  if (!s) return 0;
  return sub_call(s, s->n - 1, h, m, wp_, lp);
}
static WINAPI intptr_t DefSubclassProc(HANDLE h, DWORD m, uintptr_t wp_, intptr_t lp) {
  struct subcls* s = sub_find(h);
  if (!s) return 0;
  return sub_call(s, s->depth - 1, h, m, wp_, lp);
}
static WINAPI BOOL SetWindowSubclass(HANDLE h, subproc_fn fn, uintptr_t id, uintptr_t ref) {
  struct wwin* w = win_of(h);
  struct subcls* s;
  int i;
  if (!w || !fn) return 0;
  s = sub_find(h);
  if (!s) {
    s = (struct subcls*)k_malloc_shared(sizeof(*s));
    if (!s) return 0;
    memset(s, 0, sizeof(*s));
    s->kpid = wp()->kpid;
    s->hwnd = h;
    s->orig = w->proc;
    s->depth = -1;
    s->next = subs;
    subs = s;
    w->proc = sub_dispatch;
  }
  for (i = 0; i < s->n; i++)
    if (s->fn[i] == fn && s->id[i] == id) {
      s->ref[i] = ref;
      return 1;
    }
  if (s->n >= MAX_SUB) return 0;
  s->fn[s->n] = fn;
  s->id[s->n] = id;
  s->ref[s->n] = ref;
  s->n++;
  return 1;
}
static WINAPI BOOL RemoveWindowSubclass(HANDLE h, subproc_fn fn, uintptr_t id) {
  struct subcls* s = sub_find(h);
  int i;
  if (!s) return 0;
  for (i = 0; i < s->n; i++)
    if (s->fn[i] == fn && s->id[i] == id) {
      for (; i + 1 < s->n; i++) {
        s->fn[i] = s->fn[i + 1];
        s->id[i] = s->id[i + 1];
        s->ref[i] = s->ref[i + 1];
      }
      s->n--;
      if (s->n == 0) {
        struct wwin* w = win_of(h);
        if (w && w->proc == sub_dispatch) w->proc = s->orig;
        /* o registro fica (pode estar em uso na pilha); so fica vazio */
      }
      return 1;
    }
  return 0;
}
static WINAPI BOOL GetWindowSubclass(HANDLE h, subproc_fn fn, uintptr_t id, uintptr_t* ref) {
  struct subcls* s = sub_find(h);
  int i;
  if (s)
    for (i = 0; i < s->n; i++)
      if (s->fn[i] == fn && s->id[i] == id) {
        if (ref) *ref = s->ref[i];
        return 1;
      }
  return 0;
}

/* ---------- menus (guardados; a barra ainda nao e desenhada) ---------- */
#define MENU_MAGIC 0x554E454Du
struct mitem {
  DWORD flags, id, state;
  struct wmenu* sub;
  wchar16* text;
  uintptr_t data;
};
struct wmenu {
  DWORD magic;
  int n, cap;
  struct mitem* it;
  struct wmenu* live_next; /* lista dos menus vivos (menu_free desliga quem aponta) */
};
/* A lista e do processo (struct wgui): o WINE.DLL e um so para todos os
 * EXEs da mesma copia, e com a lista global um processo encerrado por kill
 * deixava os menus dele la; o seguinte percorria memoria ja solta e caia
 * no menu_free ao abrir (IBOConsole, 05/12/2026). */
static struct wmenu** menu_head(void) {
  struct wgui* g = gui_get();
  return g ? (struct wmenu**)&g->menu_live : 0;
}
static volatile int menu_lk;
static void menu_lock(void) {
  while (__sync_lock_test_and_set(&menu_lk, 1)) k_thread_yield();
}
static void menu_unlock(void) { __sync_lock_release(&menu_lk); }
struct menuitem_info {
  DWORD size, mask, type, state, id;
  HANDLE sub, checked, unchecked;
  uintptr_t data;
  wchar16* type_data;
  DWORD cch;
  HANDLE bmp;
};
#define MIIM_STATE 0x01
#define MIIM_ID 0x02
#define MIIM_SUBMENU 0x04
#define MIIM_DATA 0x20
#define MIIM_TYPE 0x10
#define MIIM_STRING 0x40
#define MIIM_FTYPE 0x100
#define MF_BYPOSITION 0x400
#define MF_POPUP 0x10
#define MF_SEPARATOR 0x800
#define MF_STRING 0
#define MF_OWNERDRAW 0x100
#define MF_BITMAP 4

static struct wmenu* menu_of(HANDLE h) {
  struct wmenu* m = (struct wmenu*)h;
  return (wptr_ok(m) && m->magic == MENU_MAGIC) ? m : 0;
}
static struct wmenu* menu_new(void) {
  struct wmenu* m = (struct wmenu*)wzalloc(sizeof(*m));
  if (m) {
    struct wmenu** head = menu_head();
    m->magic = MENU_MAGIC;
    if (head) {
      menu_lock();
      m->live_next = *head;
      *head = m;
      menu_unlock();
    }
  }
  return m;
}
static wchar16* dup16(const wchar16* s) {
  size_t n;
  wchar16* d;
  if (!s || (uintptr_t)s < 0x10000) return 0;
  n = (wstrlen16(s) + 1) * 2;
  d = (wchar16*)k_malloc((unsigned)n);
  if (d) memcpy(d, s, n);
  return d;
}
static struct mitem* menu_insert(struct wmenu* m, int pos) {
  if (m->n >= m->cap) {
    int nc = m->cap ? m->cap * 2 : 8;
    struct mitem* ni = (struct mitem*)wzalloc(sizeof(struct mitem) * (size_t)nc);
    if (!ni) return 0;
    if (m->it) {
      memcpy(ni, m->it, sizeof(struct mitem) * (size_t)m->n);
      k_free(m->it);
    }
    m->it = ni;
    m->cap = nc;
  }
  if (pos < 0 || pos > m->n) pos = m->n;
  memmove(&m->it[pos + 1], &m->it[pos], sizeof(struct mitem) * (size_t)(m->n - pos));
  memset(&m->it[pos], 0, sizeof(struct mitem));
  m->n++;
  return &m->it[pos];
}
/* procura por posicao ou por id (tambem nos submenus) */
static struct mitem* menu_item(struct wmenu* m, DWORD what, int bypos, struct wmenu** owner) {
  int i;
  if (!m) return 0;
  if (bypos) {
    if (owner) *owner = m;
    return what < (DWORD)m->n ? &m->it[what] : 0;
  }
  for (i = 0; i < m->n; i++) {
    if (!(m->it[i].flags & MF_POPUP) && m->it[i].id == what) {
      if (owner) *owner = m;
      return &m->it[i];
    }
    if (m->it[i].sub) {
      struct mitem* r = menu_item(m->it[i].sub, what, 0, owner);
      if (r) return r;
    }
  }
  return 0;
}
/* Solta o menu e os submenus. Antes, tira o menu da lista dos vivos e
 * desliga os itens de outros menus que apontam para ele: a VCL do Delphi
 * destroi o submenu (DestroyMenu) com o pai ainda apontando, e o
 * DestroyMenu do pai descia no submenu ja solto (IBOConsole caia ao
 * fechar: "Access violation ... at 8CE940A6", 05/12/2026). No Windows os
 * menus sao handles conferidos e isso nao quebra. */
static void menu_free(struct wmenu* m) {
  struct wmenu **pp, *o, **head;
  int i;
  if (!m || m->magic != MENU_MAGIC) return;
  m->magic = 0;
  head = menu_head();
  if (head) {
    menu_lock();
    for (pp = head; *pp; pp = &(*pp)->live_next)
      if (*pp == m) {
        *pp = m->live_next;
        break;
      }
    for (o = *head; o; o = o->live_next)
      for (i = 0; i < o->n; i++)
        if (o->it[i].sub == m) o->it[i].sub = 0;
    menu_unlock();
  }
  for (i = 0; i < m->n; i++) {
    struct wmenu* sub = m->it[i].sub;
    m->it[i].sub = 0;
    k_free(m->it[i].text);
    if (sub && sub != m) menu_free(sub);
  }
  k_free(m->it);
  k_free(m);
}
static WINAPI HANDLE CreateMenu(void) { return (HANDLE)menu_new(); }
static WINAPI HANDLE CreatePopupMenu(void) { return (HANDLE)menu_new(); }
static WINAPI BOOL DestroyMenu(HANDLE h) {
  struct wmenu* m = menu_of(h);
  if (!m) return 0;
  menu_free(m);
  return 1;
}
static void item_set(struct mitem* it, DWORD fl, uintptr_t id, const wchar16* text) {
  it->flags = fl & ~MF_BYPOSITION;
  if (fl & MF_POPUP) {
    it->sub = menu_of((HANDLE)id);
    it->id = 0xFFFFFFFFu;
  } else {
    it->id = (DWORD)id;
  }
  k_free(it->text);
  it->text = (fl & (MF_SEPARATOR | MF_OWNERDRAW | MF_BITMAP)) ? 0 : dup16(text);
  if (fl & MF_OWNERDRAW) it->data = (uintptr_t)text;
  it->state = fl & 0x0B; /* MF_GRAYED|MF_DISABLED|MF_CHECKED */
}
static WINAPI BOOL AppendMenuW(HANDLE h, DWORD fl, uintptr_t id, const wchar16* text) {
  struct wmenu* m = menu_of(h);
  struct mitem* it = m ? menu_insert(m, -1) : 0;
  if (!it) return 0;
  item_set(it, fl, id, text);
  return 1;
}
static WINAPI BOOL InsertMenuW(HANDLE h, DWORD pos, DWORD fl, uintptr_t id, const wchar16* text) {
  struct wmenu* m = menu_of(h);
  int at = -1;
  struct mitem* it;
  if (!m) return 0;
  if (fl & MF_BYPOSITION) {
    at = pos == 0xFFFFFFFFu ? -1 : (int)pos;
  } else {
    int i;
    for (i = 0; i < m->n; i++)
      if (m->it[i].id == pos) at = i;
  }
  it = menu_insert(m, at);
  if (!it) return 0;
  item_set(it, fl, id, text);
  return 1;
}
static void info_apply(struct mitem* it, const struct menuitem_info* mi) {
  if (mi->mask & (MIIM_TYPE | MIIM_FTYPE)) it->flags = mi->type;
  if (mi->mask & MIIM_STATE) it->state = mi->state;
  if (mi->mask & MIIM_ID) it->id = mi->id;
  if (mi->mask & MIIM_SUBMENU) {
    it->sub = menu_of(mi->sub);
    if (it->sub) it->flags |= MF_POPUP;
  }
  if (mi->mask & MIIM_DATA) it->data = mi->data;
  if ((mi->mask & MIIM_STRING) || ((mi->mask & MIIM_TYPE) && !(mi->type & (MF_SEPARATOR | MF_BITMAP)))) {
    k_free(it->text);
    it->text = dup16(mi->type_data);
  }
}
static WINAPI BOOL InsertMenuItemW(HANDLE h, DWORD pos, BOOL bypos, const struct menuitem_info* mi) {
  struct wmenu* m = menu_of(h);
  struct mitem* it;
  int at = -1;
  if (!m || !mi) return 0;
  if (bypos) {
    at = pos == 0xFFFFFFFFu ? -1 : (int)pos;
  } else {
    int i;
    for (i = 0; i < m->n; i++)
      if (m->it[i].id == pos) at = i;
  }
  it = menu_insert(m, at);
  if (!it) return 0;
  it->id = 0;
  info_apply(it, mi);
  return 1;
}
static WINAPI BOOL SetMenuItemInfoW(HANDLE h, DWORD what, BOOL bypos, const struct menuitem_info* mi) {
  struct mitem* it = menu_item(menu_of(h), what, bypos, 0);
  if (!it || !mi) return 0;
  info_apply(it, mi);
  return 1;
}
static WINAPI BOOL GetMenuItemInfoW(HANDLE h, DWORD what, BOOL bypos, struct menuitem_info* mi) {
  struct mitem* it = menu_item(menu_of(h), what, bypos, 0);
  if (!it || !mi) return 0;
  if (mi->mask & (MIIM_TYPE | MIIM_FTYPE)) mi->type = it->flags & ~(DWORD)MF_POPUP;
  if (mi->mask & MIIM_STATE) mi->state = it->state;
  if (mi->mask & MIIM_ID) mi->id = it->id;
  if (mi->mask & MIIM_SUBMENU) mi->sub = (HANDLE)it->sub;
  if (mi->mask & MIIM_DATA) mi->data = it->data;
  if (mi->mask & (MIIM_STRING | MIIM_TYPE)) {
    DWORD len = it->text ? (DWORD)wstrlen16(it->text) : 0;
    if (mi->type_data && mi->cch) {
      DWORD k = len < mi->cch - 1 ? len : mi->cch - 1;
      if (k) memcpy(mi->type_data, it->text, k * 2);
      mi->type_data[k] = 0;
    }
    mi->cch = len;
  }
  return 1;
}
static WINAPI BOOL DeleteMenu(HANDLE h, DWORD what, DWORD fl) {
  struct wmenu* owner = 0;
  struct mitem* it = menu_item(menu_of(h), what, (fl & MF_BYPOSITION) != 0, &owner);
  int i;
  if (!it) return 0;
  k_free(it->text);
  menu_free(it->sub);
  i = (int)(it - owner->it);
  memmove(&owner->it[i], &owner->it[i + 1], sizeof(struct mitem) * (size_t)(owner->n - i - 1));
  owner->n--;
  return 1;
}
static WINAPI BOOL RemoveMenu(HANDLE h, DWORD what, DWORD fl) {
  struct wmenu* owner = 0;
  struct mitem* it = menu_item(menu_of(h), what, (fl & MF_BYPOSITION) != 0, &owner);
  int i;
  if (!it) return 0;
  k_free(it->text);
  i = (int)(it - owner->it);
  memmove(&owner->it[i], &owner->it[i + 1], sizeof(struct mitem) * (size_t)(owner->n - i - 1));
  owner->n--;
  return 1;
}
static WINAPI DWORD CheckMenuItem(HANDLE h, DWORD what, DWORD fl) {
  struct mitem* it = menu_item(menu_of(h), what, (fl & MF_BYPOSITION) != 0, 0);
  DWORD old;
  if (!it) return 0xFFFFFFFFu;
  old = it->state & 8;
  it->state = (it->state & ~8u) | (fl & 8);
  return old;
}
static WINAPI BOOL EnableMenuItem(HANDLE h, DWORD what, DWORD fl) {
  struct mitem* it = menu_item(menu_of(h), what, (fl & MF_BYPOSITION) != 0, 0);
  DWORD old;
  if (!it) return -1;
  old = it->state & 3;
  it->state = (it->state & ~3u) | (fl & 3);
  return (BOOL)old;
}
static WINAPI BOOL CheckMenuRadioItem(HANDLE h, DWORD first, DWORD last, DWORD check, DWORD fl) {
  DWORD i;
  for (i = first; i <= last; i++) CheckMenuItem(h, i, (fl & MF_BYPOSITION) | (i == check ? 8u : 0u));
  return 1;
}
static WINAPI int GetMenuItemCount(HANDLE h) {
  struct wmenu* m = menu_of(h);
  return m ? m->n : -1;
}
static WINAPI DWORD GetMenuItemID(HANDLE h, int pos) {
  struct wmenu* m = menu_of(h);
  if (!m || pos < 0 || pos >= m->n || (m->it[pos].flags & MF_POPUP)) return 0xFFFFFFFFu;
  return m->it[pos].id;
}
static WINAPI HANDLE GetSubMenu(HANDLE h, int pos) {
  struct wmenu* m = menu_of(h);
  if (!m || pos < 0 || pos >= m->n) return 0;
  return (HANDLE)m->it[pos].sub;
}
static WINAPI DWORD GetMenuState(HANDLE h, DWORD what, DWORD fl) {
  struct mitem* it = menu_item(menu_of(h), what, (fl & MF_BYPOSITION) != 0, 0);
  if (!it) return 0xFFFFFFFFu;
  if (it->sub) return ((DWORD)it->sub->n << 8) | MF_POPUP | it->state;
  return it->state | (it->flags & MF_SEPARATOR);
}
static WINAPI int GetMenuStringW(HANDLE h, DWORD what, wchar16* buf, int n, DWORD fl) {
  struct mitem* it = menu_item(menu_of(h), what, (fl & MF_BYPOSITION) != 0, 0);
  int len;
  if (!it) return 0;
  len = it->text ? (int)wstrlen16(it->text) : 0;
  if (buf && n > 0) {
    int k = len < n - 1 ? len : n - 1;
    if (k) memcpy(buf, it->text, (size_t)k * 2);
    buf[k] = 0;
    return k;
  }
  return len;
}
static WINAPI BOOL SetMenuInfo(HANDLE h, const void* mi) {
  (void)mi;
  return menu_of(h) != 0;
}
static WINAPI BOOL GetMenuInfo(HANDLE h, void* mi) {
  (void)mi;
  return menu_of(h) != 0;
}
static WINAPI BOOL SetMenuDefaultItem(HANDLE h, DWORD a, DWORD b) {
  (void)a;
  (void)b;
  return menu_of(h) != 0;
}
static WINAPI BOOL ModifyMenuW(HANDLE h, DWORD what, DWORD fl, uintptr_t id, const wchar16* text) {
  struct mitem* it = menu_item(menu_of(h), what, (fl & MF_BYPOSITION) != 0, 0);
  if (!it) return 0;
  item_set(it, fl, id, text);
  return 1;
}

/* menu de recurso (RT_MENU = 4): MENUHEADER normal ou MENUEX */
static const uint16_t* parse_menu(struct wmenu* m, const uint16_t* p, const uint16_t* end) {
  while (p < end) {
    uint16_t fl = *p++, id = 0;
    struct mitem* it;
    if (!(fl & MF_POPUP)) id = *p++;
    it = menu_insert(m, -1);
    if (!it) return end;
    it->flags = fl & ~0x80u & ~(DWORD)MF_POPUP;
    it->state = fl & 0x0B;
    it->id = id;
    if (*p) it->text = dup16((const wchar16*)p);
    else if (!(fl & MF_POPUP) && !id) it->flags |= MF_SEPARATOR;
    p += wstrlen16((const wchar16*)p) + 1;
    if (fl & MF_POPUP) {
      it->flags |= MF_POPUP;
      it->id = 0xFFFFFFFFu;
      it->sub = menu_new();
      if (it->sub) p = parse_menu(it->sub, p, end);
    }
    if (fl & 0x80) break; /* MF_END */
  }
  return p;
}
static const uint8_t* parse_menuex(struct wmenu* m, const uint8_t* p, const uint8_t* end) {
  while (p + 14 <= end) {
    DWORD type, state, id;
    uint16_t res;
    struct mitem* it;
    const wchar16* txt;
    memcpy(&type, p, 4);
    memcpy(&state, p + 4, 4);
    memcpy(&id, p + 8, 4);
    memcpy(&res, p + 12, 2);
    p += 14;
    txt = (const wchar16*)p;
    p += (wstrlen16(txt) + 1) * 2;
    p = (const uint8_t*)(((uintptr_t)p + 3) & ~(uintptr_t)3);
    it = menu_insert(m, -1);
    if (!it) return end;
    it->flags = type;
    it->state = state;
    it->id = id;
    if (*txt) it->text = dup16(txt);
    if (res & 1) {
      p += 4; /* dwHelpId */
      it->flags |= MF_POPUP;
      it->sub = menu_new();
      if (it->sub) p = parse_menuex(it->sub, p, end);
    }
    if (res & 0x80) break;
  }
  return p;
}
/* MENUHEADER (versao 0) ou MENUEX (1); sz = tamanho, se conhecido */
static HANDLE menu_from_template(const uint8_t* r, uint32_t sz) {
  struct wmenu* m;
  uint16_t ver, off;
  if (!r || sz < 4) return 0;
  m = menu_new();
  if (!m) return 0;
  memcpy(&ver, r, 2);
  memcpy(&off, r + 2, 2);
  if (ver == 1) parse_menuex(m, r + 4 + off, r + sz);
  else parse_menu(m, (const uint16_t*)(r + 4 + off), (const uint16_t*)(r + sz));
  return (HANDLE)m;
}
static WINAPI HANDLE LoadMenuW(HANDLE inst, const wchar16* name) {
  struct wmod* mod = pe_from_handle(inst);
  uint32_t sz = 0;
  /* pe_find_resource devolve o IMAGE_RESOURCE_DATA_ENTRY (rva, tamanho): o
   * menu esta em base + rva. Antes o cabecalho era lido como menu e saia um
   * menu de lixo (separador e um item marcado sem texto) */
  const uint8_t* e = mod ? pe_find_resource(mod, 4, (uintptr_t)name, &sz) : 0;
  if (!e) return 0;
  return menu_from_template(mod->base + *(const uint32_t*)e, sz);
}
static WINAPI HANDLE LoadMenuIndirectW(const void* tmpl) {
  /* sem tamanho: o MF_END do ultimo item de cima encerra */
  return menu_from_template((const uint8_t*)tmpl, 0x100000);
}

/* menu de cada janela de topo */
struct winmenu {
  struct winmenu* next;
  uint32_t kpid; /* sai no fim do processo (wprops_pid_gone) */
  HANDLE hwnd, menu;
  HANDLE sys; /* menu de sistema (GetSystemMenu), criado no primeiro pedido */
};
static struct winmenu* wmenus;
struct wscroll;
static struct wscroll* scrolls;
static void menus_pid_gone(uint32_t kpid) {
  struct winmenu** pp;
  for (pp = &wmenus; *pp;) {
    struct winmenu* x = *pp;
    if (x->kpid == kpid) {
      *pp = x->next;
      k_free_shared(x);
    } else {
      pp = &x->next;
    }
  }
  {
    void scrolls_pid_gone(uint32_t kpid);
    scrolls_pid_gone(kpid);
  }
}
static WINAPI HANDLE GetMenu(HANDLE h) {
  struct winmenu* x;
  for (x = wmenus; x; x = x->next)
    if (x->hwnd == h) return x->menu;
  return 0;
}
static WINAPI BOOL SetMenu(HANDLE h, HANDLE menu) {
  struct winmenu* x;
  if (!win_of(h)) return 0;
  wlock();
  for (x = wmenus; x; x = x->next)
    if (x->hwnd == h) break;
  if (!x) {
    x = (struct winmenu*)k_malloc_shared(sizeof(*x));
    if (x) {
      memset(x, 0, sizeof(*x));
      x->kpid = wp()->kpid;
      x->hwnd = h;
      x->next = wmenus;
      wmenus = x;
    }
  }
  if (x) x->menu = menu;
  wunlock();
  if (x) win_menu_changed(win_of(h));
  return x != 0;
}
static WINAPI BOOL DrawMenuBar(HANDLE h) {
  struct wwin* w = win_of(h);
  if (w) win_menu_changed(w);
  return w != 0;
}
/* Menu de sistema da janela, com os itens do Windows. O Electron so fecha
 * uma janela (BrowserWindow.close, app.quit) se GetMenuItemInfo(SC_CLOSE)
 * deste menu achar o item habilitado (NativeWindowViews::IsClosable): com o
 * menu vazio o fechamento era cancelado, o app.quit nao terminava e o
 * DeepSeek Harness e o Claude deixavam 4 EXEs vivos depois do Quit (11/12). */
static void sysmenu_add(struct wmenu* m, DWORD fl, DWORD id, const char* s) {
  wchar16 t[32];
  int i;
  struct mitem* it = menu_insert(m, -1);
  if (!it) return;
  for (i = 0; s && s[i] && i < 31; i++) t[i] = (wchar16)(uint8_t)s[i];
  t[i] = 0;
  item_set(it, fl, id, s ? t : 0);
}
static struct wmenu* sysmenu_new(void) {
  struct wmenu* m = menu_new();
  if (!m) return 0;
  sysmenu_add(m, 0, 0xF120, "&Restaurar");
  sysmenu_add(m, 0, 0xF010, "&Mover");
  sysmenu_add(m, 0, 0xF000, "&Tamanho");
  sysmenu_add(m, 0, 0xF020, "Mi&nimizar");
  sysmenu_add(m, 0, 0xF030, "Ma&ximizar");
  sysmenu_add(m, MF_SEPARATOR, 0, 0);
  sysmenu_add(m, 0, 0xF060, "&Fechar\tAlt+F4");
  return m;
}
static WINAPI HANDLE GetSystemMenu(HANDLE h, BOOL revert) {
  struct winmenu* x;
  uint32_t kpid = wp()->kpid;
  HANDLE r = 0, old = 0;
  if (!win_of(h)) return 0;
  wlock();
  for (x = wmenus; x; x = x->next)
    if (x->hwnd == h && x->kpid == kpid) break;
  if (!x) {
    x = (struct winmenu*)k_malloc_shared(sizeof(*x));
    if (x) {
      memset(x, 0, sizeof(*x));
      x->kpid = kpid;
      x->hwnd = h;
      x->next = wmenus;
      wmenus = x;
    }
  }
  if (x && revert) {
    old = x->sys;
    x->sys = 0;
  }
  if (x && !revert && !menu_of(x->sys)) x->sys = 0;
  r = x ? x->sys : 0;
  wunlock();
  if (old) menu_free(menu_of(old));
  if (revert) return 0; /* o Windows volta ao padrao e devolve NULL */
  if (!r) {
    struct wmenu* m = sysmenu_new();
    if (!m) return 0;
    wlock();
    if (x->sys && menu_of(x->sys)) {
      r = x->sys; /* outra thread criou antes */
    } else {
      x->sys = (HANDLE)m;
      r = (HANDLE)m;
      m = 0;
    }
    wunlock();
    if (m) menu_free(m);
  }
  return r;
}
/* ---------- barra de menus e menus suspensos ----------
 * O desenho, a geometria e o teclado/rato do menu sao os do NOTEPAD.EXE, no
 * modulo comum c_compiler/gui/menu.c. Aqui: os itens vem do struct wmenu, o
 * desenho vai para o canvas da tela (user.c chama menubar_paint e
 * menupop_paint no compose_on) e a escolha volta como WM_COMMAND. */
#define WM_INITMENU_ 0x0116
#define WM_INITMENUPOPUP_ 0x0117
#define WM_ENTERMENULOOP_ 0x0211
#define WM_EXITMENULOOP_ 0x0212
#define TPM_RETURNCMD_ 0x0100
#define TPM_NONOTIFY_ 0x0080
#define TPM_CENTERALIGN_ 0x0004
#define TPM_RIGHTALIGN_ 0x0008
#define TPM_VCENTERALIGN_ 0x0010
#define TPM_BOTTOMALIGN_ 0x0020

struct wmenu_ui {
  struct mn_state st;
  struct wwin* owner; /* recebe WM_INITMENUPOPUP e WM_COMMAND */
  struct wwin* root;  /* tela onde o menu esta aberto */
  int track;          /* TrackPopupMenu esperando */
  DWORD track_flags;
  DWORD result;
  int done;
};
static struct wmenu_ui* mui(struct wgui* g, int make) {
  if (!g) return 0;
  if (!g->menu_ui && make) g->menu_ui = wzalloc(sizeof(struct wmenu_ui));
  return (struct wmenu_ui*)g->menu_ui;
}

static DWORD mn_bgr(unsigned rgb) { return ((rgb & 0xFF) << 16) | (rgb & 0xFF00) | ((rgb >> 16) & 0xFF); }
static void mg_fill(void* c, int x, int y, int w, int h, unsigned rgb) {
  if (c && w > 0 && h > 0) surf_fill((struct surf*)c, x, y, x + w, y + h, mn_bgr(rgb));
}
static int mg_tw(void* c, const mn_wch* s, int n) {
  (void)c;
  return text_width((const wchar16*)s, n);
}
static void mg_text(void* c, int x, int y, const mn_wch* s, int n, unsigned rgb) {
  if (c) text_draw((struct surf*)c, 0, x, y, (const wchar16*)s, n, mn_bgr(rgb), 0);
}
static void mn_gfx_of(struct mn_gfx* g, struct surf* cv) {
  g->ctx = cv;
  g->fill = mg_fill;
  g->text_w = mg_tw;
  g->text = mg_text;
  g->line_h = text_height();
}

static int ms_items(void* ctx, void* menu, struct mn_item* out, int max) {
  struct wmenu* m = menu_of((HANDLE)menu);
  int i, n = 0;
  (void)ctx;
  if (!m) return 0;
  for (i = 0; i < m->n && n < max; i++) {
    struct mitem* it = &m->it[i];
    int f = 0;
    if (it->flags & MF_SEPARATOR) f |= MN_SEP;
    if (it->state & 3) f |= MN_DIS; /* MF_GRAYED | MF_DISABLED */
    if (it->state & 8) f |= (it->flags & 0x200) ? MN_RADIO : MN_CHECK; /* MFT_RADIOCHECK */
    if (it->sub) f |= MN_SUB;
    if (!it->text && !(f & MN_SEP)) f |= MN_NOTEXT;
    out[n].text = (const mn_wch*)it->text;
    out[n].flags = f;
    n++;
  }
  return n;
}
static void* ms_sub(void* ctx, void* menu, int i) {
  struct wmenu* m = menu_of((HANDLE)menu);
  (void)ctx;
  return m && i >= 0 && i < m->n ? (void*)m->it[i].sub : 0;
}
static void ms_opening(void* ctx, void* menu, int index) {
  struct wmenu_ui* u = (struct wmenu_ui*)ctx;
  /* o programa habilita/marca os itens (e as vezes os cria) agora */
  if (u && u->owner && !(u->track && (u->track_flags & TPM_NONOTIFY_)))
    wsend(u->owner, WM_INITMENUPOPUP_, (uintptr_t)menu, index & 0xFFFF);
}
static void mn_src_of(struct mn_src* s, struct wmenu_ui* u) {
  s->ctx = u;
  s->items = ms_items;
  s->sub = ms_sub;
  s->opening = ms_opening;
}
static void mn_pal_now(struct mn_pal* p) {
  k_ui_theme_t t;
  memset(&t, 0, sizeof(t));
  k_ui_theme(0, &t);
  mn_pal_theme(p, &t);
}

int menubar_h(struct wwin* w) {
  struct wmenu* m;
  struct mn_gfx g;
  if (!w || w->parent || (w->style & WS_CHILD)) return 0;
  m = menu_of(GetMenu((HANDLE)w));
  if (!m || !m->n) return 0;
  mn_gfx_of(&g, 0);
  return mn_bar_h(&g);
}

void menubar_paint(struct wgui* gu, struct surf* cv, struct wwin* w) {
  struct wmenu_ui* u = mui(gu, 0);
  HANDLE m = GetMenu((HANDLE)w);
  struct mn_gfx g;
  struct mn_src s;
  struct mn_pal p;
  if (!menu_of(m)) return;
  mn_gfx_of(&g, cv);
  mn_src_of(&s, u);
  mn_pal_now(&p);
  mn_bar_draw(&g, &p, &s, (void*)m, w->cx, w->cy - w->mb, w->s.w, u && u->owner == w ? &u->st : 0);
}

void menupop_paint(struct wgui* gu, struct surf* cv, struct wwin* root) {
  struct wmenu_ui* u = mui(gu, 0);
  struct mn_gfx g;
  struct mn_src s;
  struct mn_pal p;
  if (!u || !u->st.n || u->root != root) return;
  mn_gfx_of(&g, cv);
  mn_src_of(&s, u);
  mn_pal_now(&p);
  mn_draw(&u->st, &g, &p, &s);
}

/* fim do menu: WM_COMMAND (ou o retorno do TrackPopupMenu) */
static void mn_finish(struct wgui* gu, struct wmenu_ui* u, int r) {
  typedef BOOL(WINAPI * post_fn)(HANDLE, DWORD, uintptr_t, intptr_t);
  post_fn post = (post_fn)builtin_lookup("PostMessageW");
  DWORD id = 0;
  struct wwin* owner = u->owner;
  if (r == MN_CHOSEN) {
    struct wmenu* m = menu_of((HANDLE)u->st.chosen_menu);
    if (m && u->st.chosen >= 0 && u->st.chosen < m->n) id = m->it[u->st.chosen].id;
    if (id == 0xFFFFFFFFu) id = 0;
  }
  if (r != MN_CHOSEN && r != MN_CLOSED) return;
  if (owner && !u->track) wsend(owner, WM_EXITMENULOOP_, 0, 0);
  if (u->track) {
    u->result = id;
    u->done = 1;
    if (id && !(u->track_flags & TPM_RETURNCMD_) && post && owner) post((HANDLE)owner, WM_COMMAND, id & 0xFFFF, 0);
    if (post && owner) post((HANDLE)owner, 0, 0, 0); /* WM_NULL: acorda o laco do TrackPopupMenu */
  } else if (id && post && owner) {
    post((HANDLE)owner, WM_COMMAND, id & 0xFFFF, 0);
  }
  win_canvas_redraw(gu);
}
static void mn_after(struct wgui* gu, struct wmenu_ui* u, int r) {
  if (r != MN_NONE) win_canvas_redraw(gu);
  mn_finish(gu, u, r);
}

/* barra: abre o menu do item clicado (ou o 1o, com F10) */
static int bar_start(struct wgui* gu, struct wwin* root, struct wwin* w, struct surf* cv, int x, int y, int key) {
  struct wmenu_ui* u = mui(gu, 1);
  HANDLE m = GetMenu((HANDLE)w);
  struct mn_gfx g;
  struct mn_src s;
  int r;
  if (!u || !menu_of(m)) return 0;
  u->owner = w;
  u->root = root;
  u->track = 0;
  mn_gfx_of(&g, cv);
  mn_src_of(&s, u);
  wsend(w, WM_ENTERMENULOOP_, 0, 0);
  wsend(w, WM_INITMENU_, (uintptr_t)m, 0);
  if (key) {
    struct mn_item it[MN_MAXIT];
    int n = ms_items(0, (void*)m, it, MN_MAXIT), i;
    for (i = 0; i < n && !((it[i].flags & MN_SUB) && !(it[i].flags & MN_DIS)); i++) {
    }
    r = i < n ? mn_bar_open(&u->st, &g, &s, (void*)m, w->cx, w->cy - w->mb, w->s.w, i, 1, cv->w, cv->h) : MN_NONE;
  } else {
    r = mn_bar_down(&u->st, &g, &s, (void*)m, w->cx, w->cy - w->mb, w->s.w, x, y, cv->w, cv->h);
  }
  if (r == MN_NONE && !u->st.n) wsend(w, WM_EXITMENULOOP_, 0, 0);
  mn_after(gu, u, r);
  return 1;
}

int menu_mouse(struct wgui* gu, struct wwin* root, struct wwin* barwin, DWORD m, int x, int y, struct surf* cv) {
  struct wmenu_ui* u = mui(gu, 0);
  if (u && u->st.n) {
    struct mn_gfx g;
    struct mn_src s;
    int ev;
    if (u->owner && u->owner->destroyed) {
      mn_close(&u->st);
      mn_after(gu, u, MN_CLOSED);
      return 0;
    }
    if (m == WM_MOUSEMOVE) ev = MN_MOVE;
    else if (m == WM_LBUTTONDOWN || m == WM_RBUTTONDOWN) ev = MN_DOWN;
    else if (m == WM_LBUTTONUP || m == WM_RBUTTONUP) ev = MN_UP;
    else return 1;
    if (root != u->root) { /* clique em outra janela do WIN: fecha */
      if (ev == MN_DOWN) {
        mn_close(&u->st);
        mn_after(gu, u, MN_CLOSED);
      }
      return 1;
    }
    mn_gfx_of(&g, cv);
    mn_src_of(&s, u);
    mn_after(gu, u, mn_mouse(&u->st, &g, &s, ev, x, y));
    return 1;
  }
  if (barwin && barwin->mb) {
    if (m == WM_LBUTTONDOWN) bar_start(gu, root, barwin, cv, x, y, 0);
    return 1;
  }
  return 0;
}

int menu_key(struct wgui* gu, struct wwin* root, struct wwin* active, int code, struct surf* cv) {
  struct wmenu_ui* u = mui(gu, 0);
  if (u && u->st.n) {
    struct mn_gfx g;
    struct mn_src s;
    mn_gfx_of(&g, cv);
    mn_src_of(&s, u);
    mn_after(gu, u, mn_key(&u->st, &g, &s, code == 10 ? MN_K_ENTER : code));
    return 1;
  }
  if (code == 0x11A && active && active->mb && active->enabled) /* F10: abre a barra */
    return bar_start(gu, root, active, cv, 0, 0, 1);
  return 0;
}

static WINAPI BOOL TrackPopupMenuEx(HANDLE hm, DWORD fl, int x, int y, HANDLE h, const void* tpm) {
  typedef BOOL(WINAPI * get_fn)(struct msg*, HANDLE, DWORD, DWORD);
  typedef BOOL(WINAPI * tr_fn)(const struct msg*);
  typedef intptr_t(WINAPI * disp_fn)(const struct msg*);
  typedef void(WINAPI * quit_fn)(int);
  struct wgui* gu = gui_get();
  struct wwin* w = win_of(h);
  struct wmenu* m = menu_of(hm);
  struct wmenu_ui* u = mui(gu, 1);
  get_fn get = (get_fn)builtin_lookup("GetMessageW");
  tr_fn tr = (tr_fn)builtin_lookup("TranslateMessage");
  disp_fn disp = (disp_fn)builtin_lookup("DispatchMessageW");
  quit_fn quit = (quit_fn)builtin_lookup("PostQuitMessage");
  struct wwin* root = 0;
  struct surf* cv;
  struct mn_gfx g;
  struct mn_src s;
  (void)tpm;
  if (!w || !m || !u || !get || !disp) return 0;
  if (u->st.n) { /* outro menu aberto: fecha */
    mn_close(&u->st);
    mn_finish(gu, u, MN_CLOSED);
  }
  cv = win_screen(w, &root);
  if (!cv) return 0;
  u->owner = w;
  u->root = root;
  u->track = 1;
  u->track_flags = fl;
  u->result = 0;
  u->done = 0;
  mn_gfx_of(&g, cv);
  mn_src_of(&s, u);
  if (!(fl & TPM_NONOTIFY_)) wsend(w, WM_INITMENU_, (uintptr_t)hm, 0);
  mn_popup(&u->st, &g, &s, (void*)hm, x, y, cv->w, cv->h);
  if (u->st.n && (fl & (TPM_RIGHTALIGN_ | TPM_CENTERALIGN_ | TPM_BOTTOMALIGN_ | TPM_VCENTERALIGN_))) {
    struct mn_level* L = &u->st.lv[0];
    if (fl & TPM_RIGHTALIGN_) L->x = x - L->w;
    else if (fl & TPM_CENTERALIGN_) L->x = x - L->w / 2;
    if (fl & TPM_BOTTOMALIGN_) L->y = y - L->h;
    else if (fl & TPM_VCENTERALIGN_) L->y = y - L->h / 2;
    if (L->x < 0) L->x = 0;
    if (L->y < 0) L->y = 0;
  }
  win_canvas_redraw(gu);
  /* laco modal, como o do Windows: as mensagens do programa continuam
   * (pintura, timers); o rato e o teclado vao para o menu (menu_mouse) */
  while (!u->done && u->st.n) {
    struct msg msg;
    BOOL r = get(&msg, 0, 0, 0);
    if (r <= 0) {
      if (r == 0 && quit) quit((int)msg.wparam); /* o WM_QUIT volta para o laco do programa */
      mn_close(&u->st);
      break;
    }
    if (tr) tr(&msg);
    disp(&msg);
  }
  u->track = 0;
  win_canvas_redraw(gu);
  return (fl & TPM_RETURNCMD_) ? (BOOL)u->result : u->result != 0;
}
static WINAPI BOOL TrackPopupMenu(HANDLE m, DWORD fl, int x, int y, int r, HANDLE h, const void* rc) {
  (void)r;
  (void)rc;
  return TrackPopupMenuEx(m, fl, x, y, h, 0);
}
static WINAPI HANDLE LoadAcceleratorsW(HANDLE inst, const wchar16* name) {
  struct wmod* mod = pe_from_handle(inst);
  uint32_t sz = 0;
  const uint8_t* e = mod ? pe_find_resource(mod, 9, (uintptr_t)name, &sz) : 0;
  return e ? (HANDLE)(mod->base + *(const uint32_t*)e) : 0; /* ACCEL[]: base + rva do DATA_ENTRY */
}
/* Tabela de atalhos (Ctrl+A, F5...): ACCELTABLEENTRY do recurso, 8 bytes cada
 * (fFlags, tecla, comando, enchimento), a ultima com 0x80. O
 * CreateAcceleratorTableW (api32.c) monta no mesmo formato. Tecla do atalho
 * -> WM_COMMAND (HIWORD 1) na janela, se o item do menu nao esta desabilitado. */
static WINAPI int TranslateAcceleratorW(HANDLE h, HANDLE acc, const struct msg* m) {
  typedef short(WINAPI * gks_fn)(int);
  static gks_fn gks;
  const uint16_t* e = (const uint16_t*)acc;
  int shift, ctrl, alt, i, virt;
  DWORD key;
  if (!h || !m || (uintptr_t)acc < 0x10000) return 0;
  if (m->message == WM_KEYDOWN || m->message == 0x0104) virt = 1;       /* WM_SYSKEYDOWN: com Alt */
  else if (m->message == WM_CHAR || m->message == 0x0106) virt = 0;     /* WM_SYSCHAR */
  else return 0;
  if (!gks) gks = (gks_fn)builtin_lookup("GetKeyState");
  shift = gks && gks(0x10) < 0;
  ctrl = gks && gks(0x11) < 0;
  alt = m->message == 0x0104 || m->message == 0x0106 || (gks && gks(0x12) < 0);
  key = (DWORD)m->wparam;
  for (i = 0; i < 512; i++, e += 4) {
    uint16_t fl = e[0], k = e[1], cmd = e[2];
    int match;
    if ((fl & 1) != virt) {
      if (fl & 0x80) break;
      continue;
    }
    if (virt) {
      match = k == key && !!(fl & 4) == shift && !!(fl & 8) == ctrl && !!(fl & 0x10) == alt;
    } else {
      match = k == key && !!(fl & 0x10) == alt;
    }
    if (match) {
      struct mitem* it = menu_item(menu_of(GetMenu(h)), cmd, 0, 0);
      if (it && (it->state & 3)) return 1; /* item desabilitado: a tecla e consumida, sem comando */
      if (win_of(h)) wsend(win_of(h), WM_COMMAND, ((uintptr_t)1 << 16) | cmd, 0);
      return 1;
    }
    if (fl & 0x80) break;
  }
  return 0;
}
static WINAPI BOOL DestroyAcceleratorTable(HANDLE h) {
  (void)h;
  return 1;
}

/* ---------- ganchos e eventos: aceitos, nunca chamados ---------- */
static uintptr_t hook_seq = 0x7000;
static WINAPI HANDLE SetWindowsHookExW(int id, void* fn, HANDLE mod, DWORD tid) {
  (void)id; (void)fn; (void)mod; (void)tid;
  return (HANDLE)(hook_seq += 4);
}
static WINAPI BOOL UnhookWindowsHookEx(HANDLE h) {
  (void)h;
  return 1;
}
static WINAPI intptr_t CallNextHookEx(HANDLE h, int code, uintptr_t wp_, intptr_t lp) {
  (void)h; (void)code; (void)wp_; (void)lp;
  return 0;
}
static WINAPI HANDLE SetWinEventHook(DWORD a, DWORD b, HANDLE mod, void* fn, DWORD pid, DWORD tid, DWORD fl) {
  (void)a; (void)b; (void)mod; (void)fn; (void)pid; (void)tid; (void)fl;
  return (HANDLE)(hook_seq += 4);
}
static WINAPI BOOL UnhookWinEvent(HANDLE h) {
  (void)h;
  return 1;
}

/* ---------- area de transferencia ----------
 * Texto vai e vem do clipboard do SODOS (k_clip_get/k_clip_set, o mesmo do
 * DOS, Command e Bloco de notas): Ctrl+V no Claude cola o que foi copiado no
 * SODOS e copiar no Claude vale fora dele. O texto do SODOS e lido como UTF-8
 * (Latin-1 se nao for UTF-8 valido). Outros formatos ficam so no processo.
 *
 * Imagem: o Ctrl+Shift+S (RECORTE.EXE) poe um PNG e o mesmo quadro em DIB na
 * area de transferencia do kernel (k_clip_img). Aqui ela aparece como o
 * formato registrado "PNG" (o Chromium/Electron le este primeiro) e como
 * CF_DIB, para colar no Claude. Kernels sem k_clip_img: so texto. */
#define CF_TEXT_ 1
#define CF_BITMAP_ 2
#define CF_OEMTEXT_ 7
#define CF_DIB_ 8
#define CF_UNICODETEXT_ 13
int k_clip_get(char* out, int max);
void k_clip_set(const char* s, int n);
static DWORD clip_fmt;
static void* clip_data;
static unsigned clip_data_seq;  /* k_clip_seq quando clip_data foi posto */
static int clip_open;
static void* clip_sodos;  /* copia entregue por GetClipboardData (liberada na proxima) */
static void* clip_img_p;  /* imagem entregue por GetClipboardData (wheap) */
static uint32_t clip_img_pid;
static int is_text(DWORD f) { return f == CF_TEXT_ || f == CF_OEMTEXT_ || f == CF_UNICODETEXT_; }
static int (*kc_img)(int, void*, int);
static unsigned (*kc_seq)(void);
static void kc_init(void) {
  static int done;
  if (done) return;
  kc_img = (int (*)(int, void*, int))k_dl_sym(0, "k_clip_img", 0);
  kc_seq = (unsigned (*)(void))k_dl_sym(0, "k_clip_seq", 0);
  done = 1;
}
static DWORD cf_png(void) {
  static DWORD f;
  static const wchar16 png[] = {'P', 'N', 'G', 0};
  if (!f) f = RegisterWindowMessageW(png);
  return f;
}
/* formato de imagem do kernel para o do Windows: 0 PNG, 1 DIB, -1 nenhum */
static int img_kind(DWORD f) {
  if (f == CF_DIB_) return 1;
  if (f && f == cf_png()) return 0;
  return -1;
}
static int sodos_img(void) {
  kc_init();
  return kc_img && kc_img(0, 0, 0) > 0;
}
/* o que este processo pos com SetClipboardData ainda vale: nada mudou no
 * kernel desde entao (outra copia ou um recorte troca tudo) */
static int clip_local_ok(void) {
  kc_init();
  return clip_data && (!kc_seq || kc_seq() == clip_data_seq);
}
static int sodos_text(char* buf, int max) {
  int n = k_clip_get(buf, max);
  if (n < 0) n = 0;
  if (n >= max) n = max - 1;
  buf[n] = 0;
  return n;
}
static int clip_len_sodos(void) {
  char b[8];
  int n = k_clip_get(b, (int)sizeof(b));
  return n < 0 ? 0 : n;
}
static int utf8_ok(const char* s) {
  const uint8_t* p = (const uint8_t*)s;
  while (*p) {
    int k = *p < 0x80 ? 0 : (*p & 0xE0) == 0xC0 ? 1 : (*p & 0xF0) == 0xE0 ? 2 : (*p & 0xF8) == 0xF0 ? 3 : -1;
    if (k < 0) return 0;
    p++;
    while (k--) {
      if ((*p & 0xC0) != 0x80) return 0;
      p++;
    }
  }
  return 1;
}
/* Rastro das primeiras chamadas (SERIAL.LOG, "[wine] clip ..."): o Ctrl+V do
 * Claude nao colava e nada aparecia no log. */
static int clip_trace_n;
static void clip_trace(const char* what, uint64_t v) {
  if (clip_trace_n >= 96 && !wine_debug) return;
  clip_trace_n++;
  wlogx(what, v);
}
/* O WINE.DLL e um so para todos os processos: quem abriu e guardado (TEB da
 * thread). Como no Windows, a mesma thread pode abrir de novo; aberta por
 * outra ha mais de 300 ms = esquecida aberta (processo que morreu entre o
 * Open e o Close), e a vez passa. Antes um Open sem Close travava a colagem
 * de todos para sempre. */
static uint8_t* volatile clip_owner;
static uint64_t clip_since;
static WINAPI BOOL OpenClipboard(HANDLE h) {
  uint8_t* t = wteb();
  uint64_t now = wnow_ms();
  (void)h;
  if (clip_open && clip_owner != t && now - clip_since < 300) {
    clip_trace("clip: OpenClipboard ocupado, dono teb ", (uint64_t)(uintptr_t)clip_owner);
    wset_lasterr(5); /* ERROR_ACCESS_DENIED */
    return 0;
  }
  if (clip_open && clip_owner != t) clip_trace("clip: OpenClipboard tomou de teb esquecido ", (uint64_t)(uintptr_t)clip_owner);
  clip_open = 1;
  clip_owner = t;
  clip_since = now;
  {
    /* o tamanho sai sempre que muda (o limite do rastro escondia se a copia
     * do Command tinha chegado) */
    static int last_len = -1;
    int n = clip_len_sodos();
    if (n != last_len) wlogx("clip: OpenClipboard, texto SODOS bytes (mudou) ", (uint64_t)n);
    last_len = n;
  }
  return 1;
}
static WINAPI BOOL CloseClipboard(void) {
  clip_open = 0;
  clip_owner = 0;
  return 1;
}
static WINAPI BOOL EmptyClipboard(void) {
  if (clip_data) k_free(clip_data);
  clip_data = 0;
  clip_fmt = 0;
  return 1;
}
static WINAPI HANDLE SetClipboardData(DWORD fmt, HANDLE mem) {
  /* sempre no log: gravar texto aqui troca o clipboard do SODOS inteiro */
  wlogx("clip: SetClipboardData fmt ", fmt);
  if (mem && fmt == CF_UNICODETEXT_) wlogx("clip:   caracteres ", (uint64_t)(wheap_size(mem) / 2));
  if (clip_data) k_free(clip_data);
  clip_fmt = fmt;
  clip_data = mem; /* passa a ser do sistema */
  if (mem && fmt == CF_UNICODETEXT_) {
    char* u = wdup16to8((const wchar16*)mem);
    if (u) {
      k_clip_set(u, -1);
      k_free(u);
    }
  } else if (mem && (fmt == CF_TEXT_ || fmt == CF_OEMTEXT_)) {
    k_clip_set((const char*)mem, -1);
  }
  kc_init();
  clip_data_seq = kc_seq ? kc_seq() : 0;
  return mem;
}
static WINAPI HANDLE GetClipboardData(DWORD fmt) {
  static char buf[65536];
  int n;
  clip_trace("clip: GetClipboardData fmt ", fmt);
  if (img_kind(fmt) >= 0 && sodos_img()) {
    int k = img_kind(fmt), sz = kc_img(k, 0, 0);
    void* p;
    uint32_t me = k_getpid();
    /* a copia anterior so e solta pelo mesmo processo (a de outro ja foi
     * com ele ou ainda esta em uso la) */
    if (clip_img_p && clip_img_pid == me) wheap_free(clip_img_p);
    clip_img_p = 0;
    if (sz <= 0) return 0;
    p = wheap_alloc((size_t)sz);
    if (!p) return 0;
    if (kc_img(k, p, sz) != sz) {
      wheap_free(p);
      return 0;
    }
    clip_img_p = p;
    clip_img_pid = me;
    wlogx(k ? "clip: GetClipboardData DIB bytes " : "clip: GetClipboardData PNG bytes ", (uint64_t)sz);
    return p;
  }
  if (!is_text(fmt)) return fmt == clip_fmt && clip_local_ok() ? (HANDLE)clip_data : 0;
  n = sodos_text(buf, (int)sizeof(buf));
  clip_trace("clip: GetClipboardData texto bytes ", (uint64_t)n);
  if (!n) return fmt == clip_fmt && clip_local_ok() ? (HANDLE)clip_data : 0;
  if (clip_sodos) k_free(clip_sodos);
  clip_sodos = 0;
  if (fmt == CF_UNICODETEXT_) {
    wchar16* w;
    int i, k;
    if (utf8_ok(buf)) {
      k = wutf8_to_16(buf, -1, 0, 0);
      w = (wchar16*)k_malloc((unsigned)(k + 1) * 2u);
      if (!w) return 0;
      wutf8_to_16(buf, -1, w, k);
      w[k] = 0;
    } else {
      w = (wchar16*)k_malloc((unsigned)(n + 1) * 2u);
      if (!w) return 0;
      for (i = 0; i < n; i++) w[i] = (uint8_t)buf[i];
      w[n] = 0;
    }
    clip_sodos = w;
  } else {
    char* t = (char*)k_malloc((unsigned)n + 1u);
    if (!t) return 0;
    memcpy(t, buf, (size_t)n + 1);
    clip_sodos = t;
  }
  return clip_sodos;
}
static WINAPI BOOL IsClipboardFormatAvailable(DWORD fmt) {
  char b[8];
  clip_trace("clip: IsClipboardFormatAvailable fmt ", fmt);
  if (is_text(fmt) && k_clip_get(b, (int)sizeof(b)) > 0) return 1;
  if ((img_kind(fmt) >= 0 || fmt == CF_BITMAP_) && sodos_img()) return 1;
  return clip_local_ok() && fmt == clip_fmt;
}
static WINAPI DWORD EnumClipboardFormats(DWORD fmt) {
  char b[8];
  DWORD l[6];
  int n = 0, i;
  if (k_clip_get(b, (int)sizeof(b)) > 0) {
    l[n++] = CF_UNICODETEXT_;
    l[n++] = CF_TEXT_;
  }
  if (sodos_img()) {
    l[n++] = cf_png();
    l[n++] = CF_DIB_;
  }
  if (clip_local_ok()) {
    for (i = 0; i < n && l[i] != clip_fmt; i++) {}
    if (i == n) l[n++] = clip_fmt;
  }
  if (!fmt) return n ? l[0] : 0;
  for (i = 0; i < n - 1; i++)
    if (l[i] == fmt) return l[i + 1];
  return 0;
}
/* muda quando o texto do SODOS muda (o Chromium usa para saber se a area de
 * transferencia mudou) */
static WINAPI DWORD GetClipboardSequenceNumber(void) {
  static char buf[65536];
  kc_init();
  if (kc_seq) return kc_seq() | 1u;
  int n = sodos_text(buf, (int)sizeof(buf)), i;
  DWORD hsh = 2166136261u;
  for (i = 0; i < n; i++) hsh = (hsh ^ (uint8_t)buf[i]) * 16777619u;
  return (hsh ^ (DWORD)n) | 1u;
}
static WINAPI long OleSetClipboard(void* obj) {
  (void)obj;
  return 0;
}
static WINAPI long OleGetClipboard(void** obj) {
  clip_trace("clip: OleGetClipboard (sem suporte) ", 0);
  if (obj) *obj = 0;
  return E_FAIL_;
}
static WINAPI long OleFlushClipboard(void) { return 0; }

/* ---------- arrastar e soltar ----------
 * Arquivo solto pelo WIN (GUI_EV_DROP, user.c drop_files): a janela que aceita
 * arquivos (WS_EX_ACCEPTFILES ou DragAcceptFiles) recebe WM_DROPFILES com um
 * HDROP como o do Windows: DROPFILES (20 bytes) e os nomes, terminados por um
 * nome vazio. HGLOBAL aqui e o proprio ponteiro (GlobalAlloc, sys.c). */
struct dropfiles {
  DWORD files; /* deslocamento da lista */
  int x, y;    /* ponto do soltar, no cliente */
  BOOL nc, wide;
};
static WINAPI void DragAcceptFiles(HANDLE h, BOOL on) {
  struct wwin* w = win_of(h);
  if (!w) return;
  if (on) w->exstyle |= 0x10; /* WS_EX_ACCEPTFILES */
  else w->exstyle &= ~0x10u;
}
/* i = 0xFFFFFFFF: quantos arquivos; buf 0: tamanho do nome i (sem o 0) */
static WINAPI DWORD DragQueryFileW(HANDLE d, DWORD i, wchar16* buf, DWORD n) {
  const struct dropfiles* df = (const struct dropfiles*)d;
  const uint8_t* p;
  DWORD k = 0, len, c;
  if (!df || df->files < sizeof(*df)) return 0;
  p = (const uint8_t*)df + df->files;
  for (;;) {
    if (df->wide) {
      const wchar16* s = (const wchar16*)p;
      for (len = 0; s[len]; len++) {
      }
    } else {
      for (len = 0; p[len]; len++) {
      }
    }
    if (!len) break;
    if (k == i) {
      if (!buf) return len;
      if (!n) return 0;
      for (c = 0; c < len && c < n - 1; c++) buf[c] = df->wide ? ((const wchar16*)p)[c] : (wchar16)p[c];
      buf[c] = 0;
      return c;
    }
    p += (len + 1) * (df->wide ? 2 : 1);
    k++;
  }
  return i == 0xFFFFFFFFu ? k : 0;
}
static WINAPI BOOL DragQueryPoint(HANDLE d, struct point* pt) {
  const struct dropfiles* df = (const struct dropfiles*)d;
  if (!df || !pt) return 0;
  pt->x = df->x;
  pt->y = df->y;
  return !df->nc;
}
static WINAPI void DragFinish(HANDLE d) {
  if (d) wheap_free(d);
}
/* ---------- arrastar e soltar pelo OLE ----------
 * RegisterDragDrop guarda o IDropTarget da janela. Um arquivo solto pelo WIN
 * numa janela com alvo (user.c drop_files -> mensagem interna 0x03FD, tratada
 * no DispatchMessage, na thread da janela) vira DragEnter, DragOver e Drop com
 * um IDataObject que da o arquivo como CF_HDROP, como o Explorer do Windows.
 * O WinRAR so aceita arrastar assim (nunca chama DragAcceptFiles). */
#include "winrt.h"
#define DT_MAX 32
static struct {
  HANDLE h;
  void* t;
} dt_tab[DT_MAX];
static volatile int dt_lock;
typedef unsigned long(WINAPI* dt_ref_fn)(void*);

static WINAPI long RegisterDragDrop(HANDLE h, void* t) {
  int i, free_i = -1;
  if (!win_of(h)) return (long)0x80040102; /* DRAGDROP_E_INVALIDHWND */
  if (!t) return (long)0x80004003;         /* E_INVALIDARG/E_POINTER */
  wglock(&dt_lock);
  for (i = 0; i < DT_MAX; i++) {
    if (dt_tab[i].h == h) {
      wgunlock(&dt_lock);
      return (long)0x80040101; /* DRAGDROP_E_ALREADYREGISTERED */
    }
    if (!dt_tab[i].h && free_i < 0) free_i = i;
  }
  if (free_i < 0) {
    wgunlock(&dt_lock);
    return (long)0x8007000E;
  }
  dt_tab[free_i].h = h;
  dt_tab[free_i].t = t;
  wgunlock(&dt_lock);
  ((dt_ref_fn)(*(void***)t)[1])(t); /* AddRef */
  return 0;
}
static WINAPI long RevokeDragDrop(HANDLE h) {
  int i;
  void* t = 0;
  wglock(&dt_lock);
  for (i = 0; i < DT_MAX; i++)
    if (dt_tab[i].h == h) {
      t = dt_tab[i].t;
      dt_tab[i].h = 0;
      dt_tab[i].t = 0;
      break;
    }
  wgunlock(&dt_lock);
  if (!t) return (long)0x80040100; /* DRAGDROP_E_NOTREGISTERED */
  ((dt_ref_fn)(*(void***)t)[2])(t); /* Release */
  return 0;
}
/* O IDropTarget registrado para h (0 = nenhum) */
void* wole_drop_target(HANDLE h) {
  int i;
  void* t = 0;
  wglock(&dt_lock);
  for (i = 0; i < DT_MAX; i++)
    if (dt_tab[i].h == h) t = dt_tab[i].t;
  wgunlock(&dt_lock);
  return t;
}

struct formatetc {
  uint16_t cf;
  void* ptd;
  DWORD aspect;
  int32_t lindex;
  DWORD tymed;
};
struct stgmedium {
  DWORD tymed;
  void* h;
  void* unk;
};
struct ddata {
  uint8_t* hdrop; /* a lista (DROPFILES + nomes) */
  size_t size;
  int pos;        /* IEnumFORMATETC */
};
#define CF_HDROP_ 15
#define DV_E_FORMATETC_ ((long)0x80040064)

/* IID padrao {xxxxxxxx-0000-0000-C000-000000000046} com Data1 d1 */
static int iid_std(const uint8_t* g, uint32_t d1) {
  static const uint8_t tail[12] = {0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};
  return g && *(const uint32_t*)g == d1 && !memcmp(g + 4, tail, 12);
}
static int fmt_ok(const struct formatetc* f) {
  return f && f->cf == CF_HDROP_ && (f->tymed & 1) && (f->aspect == 0 || f->aspect == 1); /* TYMED_HGLOBAL, DVASPECT_CONTENT */
}
static void fmt_fill(struct formatetc* f) {
  f->cf = CF_HDROP_;
  f->ptd = 0;
  f->aspect = 1;
  f->lindex = -1;
  f->tymed = 1;
}
static struct comobj* denum_new(struct ddata* d);
static long denum_handler(struct comobj* self, int slot, uintptr_t* a) {
  struct ddata* d = (struct ddata*)self->data;
  switch (slot) {
    case 0: /* QueryInterface: IUnknown, IEnumFORMATETC */
      if (iid_std((const uint8_t*)a[0], 0) || iid_std((const uint8_t*)a[0], 0x103)) return E_NOTIMPL;
      *(void**)a[1] = 0;
      return E_NOINTERFACE;
    case 3: { /* Next(celt, FORMATETC*, *fetched) */
      DWORD got = 0;
      if (a[0] && d->pos == 0 && a[1]) {
        fmt_fill((struct formatetc*)a[1]);
        d->pos = 1;
        got = 1;
      }
      if (a[2]) *(DWORD*)a[2] = got;
      return got == (DWORD)a[0] ? S_OK : 1;
    }
    case 4: /* Skip */
      d->pos += (int)a[0];
      return d->pos <= 1 ? S_OK : 1;
    case 5: /* Reset */
      d->pos = 0;
      return S_OK;
    case 6: /* Clone */
      if (!a[0]) return E_POINTER;
      *(void**)a[0] = denum_new(d);
      return *(void**)a[0] ? S_OK : E_OUTOFMEMORY;
  }
  return E_NOTIMPL;
}
static struct comobj* denum_new(struct ddata* src) {
  struct ddata* d = (struct ddata*)wzalloc(sizeof(*d));
  struct comobj* o;
  if (!d) return 0;
  *d = *src;
  d->pos = 0;
  o = com_new("EnumFORMATETC", denum_handler, d);
  if (o) o->plain = 1;
  return o;
}
static long dobj_handler(struct comobj* self, int slot, uintptr_t* a) {
  struct ddata* d = (struct ddata*)self->data;
  switch (slot) {
    case 0: /* QueryInterface: IUnknown, IDataObject */
      if (iid_std((const uint8_t*)a[0], 0) || iid_std((const uint8_t*)a[0], 0x10E)) return E_NOTIMPL;
      *(void**)a[1] = 0;
      return E_NOINTERFACE;
    case 3: { /* GetData(FORMATETC*, STGMEDIUM*): uma copia que o programa solta */
      struct stgmedium* m = (struct stgmedium*)a[1];
      uint8_t* c;
      if (!m) return E_POINTER;
      if (!fmt_ok((const struct formatetc*)a[0])) return DV_E_FORMATETC_;
      c = (uint8_t*)wheap_alloc(d->size);
      if (!c) return E_OUTOFMEMORY;
      memcpy(c, d->hdrop, d->size);
      m->tymed = 1;
      m->h = c;
      m->unk = 0;
      return S_OK;
    }
    case 4: /* GetDataHere */
      return DV_E_FORMATETC_;
    case 5: /* QueryGetData */
      return fmt_ok((const struct formatetc*)a[0]) ? S_OK : DV_E_FORMATETC_;
    case 6: /* GetCanonicalFormatEtc */
      if (a[1]) ((struct formatetc*)a[1])->ptd = 0;
      return (long)0x00040130; /* DATA_S_SAMEFORMATETC */
    case 7: /* SetData */
      return E_NOTIMPL_;
    case 8: /* EnumFormatEtc(dir, IEnumFORMATETC**) */
      if (!a[1]) return E_POINTER;
      if (a[0] != 1) { /* so DATADIR_GET */
        *(void**)a[1] = 0;
        return E_NOTIMPL_;
      }
      *(void**)a[1] = denum_new(d);
      return *(void**)a[1] ? S_OK : E_OUTOFMEMORY;
    case 9: case 10: case 11: /* DAdvise, DUnadvise, EnumDAdvise */
      return (long)0x80040003; /* OLE_E_ADVISENOTSUPPORTED */
  }
  return E_NOTIMPL;
}

/* Solta a lista hdrop (size bytes) no alvo OLE de h, no ponto (sx, sy) da
 * tela. 1 = o alvo aceitou (Drop chamado), 0 = recusou ou nao tem alvo. */
int wole_drop(HANDLE h, const uint8_t* hdrop, size_t size, int sx, int sy) {
  typedef long(WINAPI * enter_fn)(void*, void*, DWORD, struct point, DWORD*);
  typedef long(WINAPI * over_fn)(void*, DWORD, struct point, DWORD*);
  typedef long(WINAPI * leave_fn)(void*);
  typedef long(WINAPI * drop_fn)(void*, void*, DWORD, struct point, DWORD*);
  void* t = wole_drop_target(h);
  void** vt;
  struct ddata* d;
  struct comobj* o;
  struct point pt;
  DWORD eff;
  long r;
  if (!t) return 0;
  d = (struct ddata*)wzalloc(sizeof(*d));
  if (!d) return 0;
  d->hdrop = (uint8_t*)wheap_alloc(size);
  if (!d->hdrop) return 0;
  memcpy(d->hdrop, hdrop, size);
  d->size = size;
  o = com_new("DataObject", dobj_handler, d);
  if (!o) return 0;
  o->plain = 1;
  pt.x = sx;
  pt.y = sy;
  ((dt_ref_fn)(*(void***)t)[1])(t); /* AddRef: o alvo pode ser revogado no Drop */
  vt = *(void***)t;
  eff = 7; /* DROPEFFECT_COPY|MOVE|LINK, como o Explorer */
  r = ((enter_fn)vt[3])(t, o, 1, pt, &eff); /* MK_LBUTTON */
  if (r >= 0 && eff) {
    eff = 7;
    r = ((over_fn)vt[4])(t, 1, pt, &eff);
  }
  if (r < 0 || !eff) {
    ((leave_fn)vt[5])(t);
    ((dt_ref_fn)vt[2])(t);
    wlogx("soltar: o alvo OLE recusou, efeito ", (uint64_t)eff);
    return 0;
  }
  r = ((drop_fn)vt[6])(t, o, 0, pt, &eff);
  ((dt_ref_fn)vt[2])(t);
  wlogx("soltar: Drop do OLE, resultado ", (uint64_t)(uint32_t)r);
  return 1;
}

/* ReleaseStgMedium: HGLOBAL (o nosso e o proprio ponteiro) ou o pUnkForRelease */
static WINAPI void ReleaseStgMedium(struct stgmedium* m) {
  if (!m) return;
  if (m->unk) ((dt_ref_fn)(*(void***)m->unk)[2])(m->unk);
  else if (m->tymed == 1 && m->h) wheap_free(m->h);
  m->tymed = 0;
  m->h = 0;
  m->unk = 0;
}
/* Trava/destrava um objeto COM para ele nao sumir (o wxDropTarget do
 * FlameRobin chama ao registrar o arrastar-e-soltar). Sem arrastar-e-soltar
 * aqui nao ha o que travar: S_OK. Antes, "funcao nao implementada" (0xC0000139). */
static WINAPI long CoLockObjectExternal(void* unk, BOOL lock, BOOL last) {
  (void)unk; (void)lock; (void)last;
  return 0;
}
static WINAPI long DoDragDrop(void* a, void* b, DWORD ok, DWORD* eff) {
  (void)a; (void)b; (void)ok;
  if (eff) *eff = 0;
  return 0x00040101L; /* DRAGDROP_S_CANCEL */
}

/* ---------- barras de rolagem: guardadas por janela ---------- */
struct scrollinfo {
  DWORD size, mask;
  int min, max;
  DWORD page;
  int pos, track;
};
struct wscroll {
  struct wscroll* next;
  uint32_t kpid; /* sai no fim do processo (wprops_pid_gone) */
  HANDLE hwnd;
  int bar;
  struct scrollinfo si;
};
void scrolls_pid_gone(uint32_t kpid) {
  struct wscroll** pp;
  for (pp = &scrolls; *pp;) {
    struct wscroll* x = *pp;
    if (x->kpid == kpid) {
      *pp = x->next;
      k_free_shared(x);
    } else {
      pp = &x->next;
    }
  }
}
static struct scrollinfo* scroll_of(HANDLE h, int bar) {
  struct wscroll* s;
  for (s = scrolls; s; s = s->next)
    if (s->hwnd == h && s->bar == bar) return &s->si;
  s = (struct wscroll*)k_malloc_shared(sizeof(*s));
  if (!s) return 0;
  memset(s, 0, sizeof(*s));
  s->kpid = wp()->kpid;
  s->hwnd = h;
  s->bar = bar;
  s->si.max = 100;
  s->next = scrolls;
  scrolls = s;
  return &s->si;
}
static WINAPI int SetScrollInfo(HANDLE h, int bar, const struct scrollinfo* in, BOOL redraw) {
  struct scrollinfo* s = scroll_of(h, bar);
  (void)redraw;
  if (!s || !in) return 0;
  if (in->mask & 1) {
    s->min = in->min;
    s->max = in->max;
  }
  if (in->mask & 2) s->page = in->page;
  if (in->mask & 4) s->pos = in->pos;
  return s->pos;
}
static WINAPI BOOL GetScrollInfo(HANDLE h, int bar, struct scrollinfo* out) {
  struct scrollinfo* s = scroll_of(h, bar);
  if (!s || !out) return 0;
  if (out->mask & 1) {
    out->min = s->min;
    out->max = s->max;
  }
  if (out->mask & 2) out->page = s->page;
  if (out->mask & 4) out->pos = s->pos;
  if (out->mask & 0x10) out->track = s->pos;
  return 1;
}
static WINAPI int SetScrollPos(HANDLE h, int bar, int pos, BOOL redraw) {
  struct scrollinfo* s = scroll_of(h, bar);
  int old;
  (void)redraw;
  if (!s) return 0;
  old = s->pos;
  s->pos = pos;
  return old;
}
static WINAPI int GetScrollPos(HANDLE h, int bar) {
  struct scrollinfo* s = scroll_of(h, bar);
  return s ? s->pos : 0;
}
static WINAPI BOOL SetScrollRange(HANDLE h, int bar, int lo, int hi, BOOL redraw) {
  struct scrollinfo* s = scroll_of(h, bar);
  (void)redraw;
  if (!s) return 0;
  s->min = lo;
  s->max = hi;
  return 1;
}
static WINAPI BOOL GetScrollRange(HANDLE h, int bar, int* lo, int* hi) {
  struct scrollinfo* s = scroll_of(h, bar);
  if (!s) return 0;
  if (lo) *lo = s->min;
  if (hi) *hi = s->max;
  return 1;
}
static WINAPI BOOL ShowScrollBar(HANDLE h, int bar, BOOL show) {
  (void)h; (void)bar; (void)show;
  return 1;
}
static WINAPI BOOL EnableScrollBar(HANDLE h, DWORD bar, DWORD fl) {
  (void)h; (void)bar; (void)fl;
  return 1;
}
static WINAPI BOOL GetScrollBarInfo(HANDLE h, long obj, void* info) {
  (void)h; (void)obj; (void)info;
  return 0;
}
static WINAPI int ScrollWindowEx(HANDLE h, int dx, int dy, const void* a, const void* b, HANDLE rgn, void* upd,
                                 DWORD fl) {
  (void)dx; (void)dy; (void)a; (void)b; (void)rgn; (void)upd; (void)fl;
  { /* repinta tudo: mais simples que mover os pixels */
    typedef BOOL(WINAPI * inv_fn)(HANDLE, const void*, BOOL);
    inv_fn inv = (inv_fn)builtin_lookup("InvalidateRect");
    if (inv) inv(h, 0, 1);
  }
  return 2; /* SIMPLEREGION */
}
static WINAPI BOOL ScrollWindow(HANDLE h, int dx, int dy, const void* a, const void* b) {
  return ScrollWindowEx(h, dx, dy, a, b, 0, 0, 0) != 0;
}

/* ---------- janelas: o que faltava ---------- */
struct wplacement {
  DWORD len, flags, show;
  struct point min, max;
  struct rect normal;
};
static WINAPI BOOL GetWindowPlacement(HANDLE h, struct wplacement* p) {
  typedef BOOL(WINAPI * gwr)(HANDLE, struct rect*);
  gwr f = (gwr)builtin_lookup("GetWindowRect");
  struct wwin* w = win_of(h);
  if (!w || !p) return 0;
  memset(p, 0, sizeof(*p));
  p->len = sizeof(*p);
  /* Como no Windows: SW_SHOWMINIMIZED, SW_SHOWMAXIMIZED ou SW_SHOWNORMAL,
   * mesmo com a janela escondida. Devolver 0 (SW_HIDE) fazia quem salva e
   * restaura a posicao voltar com a janela escondida. */
  p->show = (w->style & 0x20000000u) ? 2 : (w->style & 0x01000000u) ? 3 : 1; /* WS_MINIMIZE, WS_MAXIMIZE */
  if (f) f(h, &p->normal);
  return 1;
}
static WINAPI BOOL SetWindowPlacement(HANDLE h, const struct wplacement* p) {
  typedef BOOL(WINAPI * swp)(HANDLE, HANDLE, int, int, int, int, DWORD);
  typedef BOOL(WINAPI * shw)(HANDLE, int);
  swp f = (swp)builtin_lookup("SetWindowPos");
  shw s = (shw)builtin_lookup("ShowWindow");
  if (!win_of(h) || !p) return 0;
  if (f)
    f(h, 0, p->normal.left, p->normal.top, p->normal.right - p->normal.left, p->normal.bottom - p->normal.top,
      0x14); /* SWP_NOZORDER|SWP_NOACTIVATE */
  /* O showCmd tambem vale, como no Windows: o WinRAR cria a janela principal
   * escondida e a mostra so por aqui (SW_SHOWNORMAL ou SW_SHOWMAXIMIZED).
   * Sem isso ele lia o .rar e ficava rodando sem janela nenhuma. */
  if (s) s(h, (int)p->show);
  return 1;
}
/* WindowFromPoint: em user.c (precisa do hit_top) */
static WINAPI HANDLE ChildWindowFromPointEx(HANDLE h, struct point pt, DWORD fl) {
  (void)pt;
  (void)fl;
  return h;
}
static WINAPI HANDLE GetLastActivePopup(HANDLE h) { return h; }
static WINAPI BOOL FlashWindow(HANDLE h, BOOL inv) {
  (void)h;
  (void)inv;
  return 0;
}
static WINAPI BOOL FlashWindowEx(const void* fi) {
  (void)fi;
  return 0;
}
static WINAPI void keybd_event(uint8_t vk, uint8_t sc, DWORD fl, uintptr_t x) {
  (void)vk; (void)sc; (void)fl; (void)x;
}
static WINAPI DWORD SendInput(DWORD n, void* in, int sz) {
  (void)n; (void)in; (void)sz;
  return 0;
}
static WINAPI BOOL GetComboBoxInfo(HANDLE h, void* info) {
  (void)h;
  (void)info;
  return 0;
}
typedef BOOL(WINAPI* monenum_fn)(HANDLE, HANDLE, struct rect*, intptr_t);
static WINAPI BOOL EnumDisplayMonitors(HANDLE dc, const struct rect* clip, monenum_fn fn, intptr_t lp) {
  typedef int(WINAPI * gsm)(int);
  gsm m = (gsm)builtin_lookup("GetSystemMetrics");
  struct rect r;
  (void)dc;
  (void)clip;
  r.left = r.top = 0;
  r.right = m ? m(0) : 1024;
  r.bottom = m ? m(1) : 768;
  if (fn) fn((HANDLE)(uintptr_t)0x10030, 0, &r, lp);
  return 1;
}
static WINAPI BOOL MessageBeep(DWORD t) {
  (void)t;
  return 1;
}
static WINAPI BOOL Beep(DWORD f, DWORD ms) {
  (void)f;
  (void)ms;
  return 1;
}
static WINAPI BOOL IsCharAlphaW(wchar16 c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= 0xC0 && c <= 0x24F && c != 0xD7 && c != 0xF7);
}
static WINAPI BOOL IsCharAlphaNumericW(wchar16 c) { return IsCharAlphaW(c) || (c >= '0' && c <= '9'); }

/* icones: um handle simbolico por pedido. Cada icone criado ou copiado ganha
 * um valor proprio (0x11000..0x1FFFC, fora dos fixos 0x10020..0x10046 e dos
 * handles de objeto 0x200..0x4200). Antes todos eram 0x10024: o Electron guarda
 * o icone da bandeja num ScopedHICON(CopyIcon(img)), e a segunda troca do
 * icone (o Discord muda o da bandeja logo depois do login) dava reset() com o
 * mesmo handle, CHECK de "self-reset" e abort do processo principal; a janela
 * ficava preta (16/12/2026). */
HANDLE wicon_new(void) {
  static volatile uint32_t n;
  uint32_t k = __sync_add_and_fetch(&n, 1);
  return (HANDLE)(uintptr_t)(0x11000u + (k % 0x3C00u) * 4u);
}
static WINAPI HANDLE CreateIconIndirect(const void* ii) {
  (void)ii;
  return wicon_new();
}
static WINAPI HANDLE CreateIcon(HANDLE inst, int w, int h, uint8_t pl, uint8_t bpp, const void* a, const void* x) {
  (void)inst; (void)w; (void)h; (void)pl; (void)bpp; (void)a; (void)x;
  return wicon_new();
}
/* Icones ainda sao handles fixos (0x10020/0x10024): o GetIconInfo responde
 * um 32x32 com bitmaps de verdade, que quem chama solta com DeleteObject (o
 * TIcon do Delphi le o tamanho do hbmColor; com FALSE a VCL lanca excecao). */
static WINAPI BOOL GetIconInfo(HANDLE ic, void* info) {
  typedef HANDLE(WINAPI * cb_fn)(int, int, unsigned, unsigned, const void*);
  struct {
    BOOL icon;
    DWORD xhot, yhot;
    HANDLE mask, color;
  }* ii = info;
  cb_fn cb = (cb_fn)builtin_lookup("CreateBitmap");
  if (!ii || !ic) return 0;
  memset(ii, 0, sizeof(*ii));
  ii->icon = (uintptr_t)ic != 0x10020; /* 0x10020 = cursor (LoadCursor) */
  ii->xhot = ii->yhot = ii->icon ? 16 : 0;
  if (cb) {
    ii->mask = cb(32, 32, 1, 1, 0);
    ii->color = cb(32, 32, 1, 32, 0);
  }
  return 1;
}
static WINAPI long LoadIconMetric(HANDLE inst, const wchar16* name, int metric, HANDLE* out) {
  typedef HANDLE(WINAPI * li)(HANDLE, const wchar16*);
  li f = (li)builtin_lookup("LoadIconW");
  (void)metric;
  if (!out) return E_FAIL_;
  *out = f ? f(inst, name) : 0;
  return *out ? 0 : E_FAIL_;
}
static WINAPI long LoadIconWithScaleDown(HANDLE inst, const wchar16* name, int cx, int cy, HANDLE* out) {
  (void)cx;
  (void)cy;
  return LoadIconMetric(inst, name, 0, out);
}

/* ---------- comctl32: ImageList e PropertySheet ---------- */
#define IL_MAGIC 0x4C4D4957u
/* Cada imagem e um bloco cx*cy em B,G,R,A (A = opacidade: 0 onde a mascara
 * ou a cor transparente apagou). O TSpeedButton/TBitBtn da VCL guarda o
 * glifo num TImageList (AddMasked) e desenha com ImageList_DrawEx: sem os
 * pixels os botoes do Lucrativo ficavam sem icone. Icones (HICON) ainda nao
 * tem pixels no WINE: ReplaceIcon so reserva a vaga (transparente). */
struct imagelist {
  DWORD magic;
  int cx, cy, n, cap;
  DWORD flags;
  DWORD bk; /* CLR_NONE = 0xFFFFFFFF */
  uint8_t* px;
};
#define IL_CLR_NONE 0xFFFFFFFFu
#define IL_CLR_DEFAULT 0xFF000000u
static struct imagelist* il_of(HANDLE h) {
  struct imagelist* l = (struct imagelist*)h;
  return (wptr_ok(l) && l->magic == IL_MAGIC) ? l : 0;
}
static size_t il_img(const struct imagelist* l) { return (size_t)l->cx * (size_t)l->cy * 4u; }
static uint8_t* il_at(struct imagelist* l, int i) { return l->px + (size_t)i * il_img(l); }
/* vagas para pelo menos need imagens (as novas zeradas = transparentes) */
static int il_reserve(struct imagelist* l, int need) {
  uint8_t* np;
  int cap;
  if (need <= l->cap) return 1;
  if (l->cx < 1 || l->cy < 1 || need > 65536) return 0;
  cap = l->cap ? l->cap : 4;
  while (cap < need) cap *= 2;
  np = (uint8_t*)wheap_realloc(l->px, (size_t)cap * il_img(l));
  if (!np) return 0;
  memset(np + (size_t)l->cap * il_img(l), 0, (size_t)(cap - l->cap) * il_img(l));
  l->px = np;
  l->cap = cap;
  return 1;
}
/* A imagem i recebe o trecho (ox,oy) de src (sw x sh, B,G,R,A). Opacidade:
 * o alfa do bitmap quando ele traz alfa de verdade (32 bits com meio-tom),
 * e por cima a mascara (branco = transparente) ou a cor key (COLORREF). */
static void il_put(struct imagelist* l, int i, const uint8_t* src, int sw, int sh, int ox, int oy,
                   const uint8_t* mask, int mw, int mh, int use_key, DWORD key, int src_alpha) {
  uint8_t* d = il_at(l, i);
  int x, y;
  uint8_t kr = (uint8_t)key, kg = (uint8_t)(key >> 8), kb = (uint8_t)(key >> 16);
  for (y = 0; y < l->cy; y++)
    for (x = 0; x < l->cx; x++) {
      int sx = ox + x, sy = oy + y;
      uint8_t* p = d + ((size_t)y * (size_t)l->cx + (size_t)x) * 4u;
      const uint8_t* s;
      if (sx >= sw || sy >= sh) {
        memset(p, 0, 4);
        continue;
      }
      s = src + ((size_t)sy * (size_t)sw + (size_t)sx) * 4u;
      p[0] = s[0];
      p[1] = s[1];
      p[2] = s[2];
      p[3] = src_alpha ? s[3] : 255;
      if (mask && sx < mw && sy < mh) {
        const uint8_t* m = mask + ((size_t)sy * (size_t)mw + (size_t)sx) * 4u;
        if (m[0] + m[1] + m[2] > 3 * 127) p[3] = 0;
      }
      if (use_key && s[2] == kr && s[1] == kg && s[0] == kb) p[3] = 0;
    }
}
/* o bitmap traz alfa de verdade? (algum pixel entre 1 e 254) */
static int il_has_alpha(const uint8_t* px, int w, int h) {
  size_t i, n = (size_t)w * (size_t)h;
  for (i = 0; i < n; i++)
    if (px[i * 4 + 3] && px[i * 4 + 3] != 255) return 1;
  return 0;
}
/* Lista de 32 bits (ILC_COLOR32): como o comctl32 6, vale o alfa quando ha
 * pixels com alfa 0 e outros com alfa (so 0 e 255 tambem: o glifo que o
 * Delphi monta com TransparentBlt num bitmap novo fica com alfa 0 no fundo e
 * saia como quadrado preto na barra do Lucrativo, 05/12/26). Bitmap todo 0
 * ou todo 255 continua opaco. Nas outras listas so o alfa com meio-tom. */
static int il_use_alpha(const struct imagelist* l, const uint8_t* px, int w, int h) {
  size_t i, n = (size_t)w * (size_t)h;
  int zero = 0, some = 0;
  if (il_has_alpha(px, w, h)) return 1;
  if ((l->flags & 0xFE) != 0x20) return 0;
  for (i = 0; i < n && !(zero && some); i++) {
    if (px[i * 4 + 3]) some = 1;
    else zero = 1;
  }
  return zero && some;
}
/* bmp cortado em fatias de cx (como o comctl32): imagens a partir de at
 * (at < 0 = no fim); devolve o indice da primeira ou -1 */
static int il_dbg_n; /* DEPURACAO IBO: tirar */
static void il_dbg(const char* what, uint64_t a, uint64_t b) {
  if (il_dbg_n++ >= 120) return;
  wlogx(what, a);
  wlogx("    ", b);
}
static int il_add_bmp(struct imagelist* l, int at, HANDLE bmp, HANDLE mask, int use_key, DWORD key) {
  uint8_t *src = 0, *msk = 0;
  int sw, sh, mw = 0, mh = 0, k, cnt, first;
  if (wine_debug) wlogx("IL add: lista<<32 | em<<16 | n ", (uint64_t)(uint32_t)(uintptr_t)l << 32 | ((uint32_t)at & 0xFFFF) << 16 | (uint32_t)l->n);
  if (!gdi_bitmap_bgra(bmp, &src, &sw, &sh)) { il_dbg("IL add: bitmap desconhecido, cx ", (uint64_t)l->cx, 0); return -1; }
  il_dbg("IL add: sw<<16|sh ", ((uint64_t)sw << 16) | (uint64_t)sh, ((uint64_t)(mask != 0) << 40) | ((uint64_t)use_key << 32) | key);
  if (mask && !gdi_bitmap_bgra(mask, &msk, &mw, &mh)) msk = 0;
  if (use_key && key == IL_CLR_DEFAULT) /* CLR_DEFAULT: a cor do canto de cima, a esquerda */
    key = (DWORD)src[2] | (DWORD)src[1] << 8 | (DWORD)src[0] << 16;
  cnt = at >= 0 ? 1 : (sw / l->cx > 0 ? sw / l->cx : 1);
  first = at >= 0 ? at : l->n;
  if (!il_reserve(l, first + cnt)) {
    k_free(src);
    if (msk) k_free(msk);
    return -1;
  }
  for (k = 0; k < cnt; k++)
    il_put(l, first + k, src, sw, sh, k * l->cx, 0, msk, mw, mh, use_key, key, !use_key && il_use_alpha(l, src, sw, sh));
  if (il_dbg_n < 120) { /* DEPURACAO glifos do Lucrativo: transparentes na 1a imagem, mascara branca */
    const uint8_t* p0 = il_at(l, first);
    uint64_t tr = 0, mw1 = 0, i2;
    for (i2 = 0; i2 < (uint64_t)l->cx * (uint64_t)l->cy; i2++) tr += p0[i2 * 4 + 3] == 0;
    if (msk)
      for (i2 = 0; i2 < (uint64_t)mw * (uint64_t)mh; i2++) mw1 += msk[i2 * 4] + msk[i2 * 4 + 1] + msk[i2 * 4 + 2] > 381;
    il_dbg("IL add: transparentes<<32|brancos na mascara ", tr << 32 | mw1,
           (uint64_t)src[2] << 16 | (uint64_t)src[1] << 8 | src[0]); /* cor do canto (RGB) */
  }
  if (at < 0) l->n += cnt;
  k_free(src);
  if (msk) k_free(msk);
  return first;
}
static WINAPI HANDLE ImageList_Create(int cx, int cy, DWORD fl, int init, int grow) {
  struct imagelist* l = (struct imagelist*)wzalloc(sizeof(*l));
  (void)grow;
  if (!l) return 0;
  l->magic = IL_MAGIC;
  l->cx = cx;
  l->cy = cy;
  l->flags = fl;
  l->bk = IL_CLR_NONE;
  if (init > 0 && init < 4096) il_reserve(l, init);
  return (HANDLE)l;
}
static WINAPI BOOL ImageList_Destroy(HANDLE h) {
  struct imagelist* l = il_of(h);
  if (!l) return 0;
  l->magic = 0;
  if (l->px) wheap_free(l->px);
  k_free(l);
  return 1;
}
static WINAPI int ImageList_ReplaceIcon(HANDLE h, int i, HANDLE ic) {
  struct imagelist* l = il_of(h);
  (void)ic;
  if (!l) return -1;
  if (i < 0 || i >= l->n) {
    if (!il_reserve(l, l->n + 1)) return -1;
    memset(il_at(l, l->n), 0, il_img(l));
    return l->n++;
  }
  return i;
}
static WINAPI int ImageList_Add(HANDLE h, HANDLE bmp, HANDLE mask) {
  struct imagelist* l = il_of(h);
  int r;
  if (!l) return -1;
  r = il_add_bmp(l, -1, bmp, mask, 0, 0);
  if (r < 0) { /* bitmap que o WINE nao conhece: guarda a vaga, como antes */
    if (!il_reserve(l, l->n + 1)) return -1;
    memset(il_at(l, l->n), 0, il_img(l));
    r = l->n++;
  }
  return r;
}
static WINAPI int ImageList_AddMasked(HANDLE h, HANDLE bmp, DWORD key) {
  struct imagelist* l = il_of(h);
  int r;
  if (!l) return -1;
  r = il_add_bmp(l, -1, bmp, 0, key != IL_CLR_NONE, key);
  return r >= 0 ? r : ImageList_Add(h, 0, 0);
}
static WINAPI BOOL ImageList_Remove(HANDLE h, int i) {
  struct imagelist* l = il_of(h);
  if (wine_debug) wlogx("IL remove: lista<<32 | i<<16 | n ", (uint64_t)(uint32_t)(uintptr_t)h << 32 | ((uint32_t)i & 0xFFFF) << 16 | (l ? (uint32_t)l->n : 0xFFFF));
  if (!l) return 0;
  if (i < 0) l->n = 0;
  else if (i < l->n) {
    if (i + 1 < l->n) memmove(il_at(l, i), il_at(l, i + 1), (size_t)(l->n - i - 1) * il_img(l));
    l->n--;
  }
  return 1;
}
static WINAPI int ImageList_GetImageCount(HANDLE h) {
  struct imagelist* l = il_of(h);
  return l ? l->n : 0;
}
static WINAPI BOOL ImageList_SetImageCount(HANDLE h, DWORD n) {
  struct imagelist* l = il_of(h);
  if (!l || !il_reserve(l, (int)n)) return 0;
  if ((int)n > l->n) memset(il_at(l, l->n), 0, (size_t)((int)n - l->n) * il_img(l));
  l->n = (int)n;
  return 1;
}
static WINAPI BOOL ImageList_GetIconSize(HANDLE h, int* cx, int* cy) {
  struct imagelist* l = il_of(h);
  if (!l) return 0;
  if (cx) *cx = l->cx;
  if (cy) *cy = l->cy;
  return 1;
}
static WINAPI BOOL ImageList_SetIconSize(HANDLE h, int cx, int cy) {
  struct imagelist* l = il_of(h);
  if (!l) return 0;
  if (l->px) wheap_free(l->px);
  l->px = 0;
  l->cap = 0;
  l->cx = cx;
  l->cy = cy;
  l->n = 0;
  return 1;
}
/* ILD_*: 0x10 ILD_MASK (desenha a mascara em preto), 0x4/0x2 BLEND (meio tom) */
static WINAPI BOOL ImageList_DrawEx(HANDLE h, int i, HANDLE dc, int x, int y, int dx, int dy, DWORD bg, DWORD fg,
                                    DWORD st) {
  struct imagelist* l = il_of(h);
  int w, hh;
  (void)fg;
  if (wine_debug >= 2) {
    wlogx("IL draw: lista<<32 | i<<16 | n ", (uint64_t)(uint32_t)(uintptr_t)h << 32 | ((uint32_t)i & 0xFFFF) << 16 | (l ? (uint32_t)l->n : 0xFFFF));
    wlogx("    estilo<<32 | fundo ", (uint64_t)st << 32 | bg);
  }
  if (!l || i < 0 || i >= l->n || !l->px) return 0;
  w = dx > 0 && dx < l->cx ? dx : l->cx;
  hh = dy > 0 && dy < l->cy ? dy : l->cy;
  if (st & 0x10) { /* ILD_MASK: onde ha imagem fica preto */
    uint8_t* tmp = (uint8_t*)k_malloc(il_img(l));
    size_t k;
    if (!tmp) return 0;
    memcpy(tmp, il_at(l, i), il_img(l));
    for (k = 0; k < il_img(l); k += 4) {
      uint8_t a = tmp[k + 3];
      tmp[k] = tmp[k + 1] = tmp[k + 2] = a ? 0 : 255;
      tmp[k + 3] = 255;
    }
    gdi_draw_bgra(dc, x, y, tmp, w, hh, l->cx);
    k_free(tmp);
    return 1;
  }
  if (bg == IL_CLR_DEFAULT) bg = l->bk;
  if (bg != IL_CLR_NONE) { /* fundo opaco onde a imagem e transparente */
    typedef BOOL(WINAPI * pb)(HANDLE, int, int, int, int, DWORD);
    struct {
      long l, t, r, b;
    } rc;
    typedef HANDLE(WINAPI * cb)(DWORD);
    typedef int(WINAPI * fr)(HANDLE, const void*, HANDLE);
    typedef BOOL(WINAPI * dobj)(HANDLE);
    cb mk = (cb)builtin_lookup("CreateSolidBrush");
    fr fill = (fr)builtin_lookup("FillRect");
    dobj del = (dobj)builtin_lookup("DeleteObject");
    (void)sizeof(pb);
    if (mk && fill) {
      HANDLE br = mk(bg);
      rc.l = x;
      rc.t = y;
      rc.r = x + w;
      rc.b = y + hh;
      if (br) {
        fill(dc, &rc, br);
        if (del) del(br);
      }
    }
  }
  if (st & 0x6) { /* ILD_BLEND25/50: meio transparente */
    uint8_t* tmp = (uint8_t*)k_malloc(il_img(l));
    size_t k;
    if (!tmp) return 0;
    memcpy(tmp, il_at(l, i), il_img(l));
    for (k = 0; k < il_img(l); k += 4) tmp[k + 3] = (uint8_t)(tmp[k + 3] / 2);
    gdi_draw_bgra(dc, x, y, tmp, w, hh, l->cx);
    k_free(tmp);
    return 1;
  }
  gdi_draw_bgra(dc, x, y, il_at(l, i), w, hh, l->cx);
  return 1;
}
static WINAPI BOOL ImageList_Draw(HANDLE h, int i, HANDLE dc, int x, int y, DWORD st) {
  return ImageList_DrawEx(h, i, dc, x, y, 0, 0, IL_CLR_DEFAULT, IL_CLR_DEFAULT, st);
}
static WINAPI DWORD ImageList_SetBkColor(HANDLE h, DWORD c) {
  struct imagelist* l = il_of(h);
  DWORD old;
  if (!l) return IL_CLR_NONE;
  old = l->bk;
  l->bk = c;
  return old;
}
static WINAPI HANDLE ImageList_GetIcon(HANDLE h, int i, DWORD fl) {
  (void)i;
  (void)fl;
  return il_of(h) ? wicon_new() : 0;
}
static WINAPI HANDLE ImageList_Duplicate(HANDLE h) {
  struct imagelist* l = il_of(h);
  struct imagelist* d;
  if (!l) return 0;
  d = (struct imagelist*)ImageList_Create(l->cx, l->cy, l->flags, 0, 0);
  if (!d) return 0;
  d->bk = l->bk;
  if (l->n && il_reserve(d, l->n)) {
    memcpy(d->px, l->px, (size_t)l->n * il_img(l));
    d->n = l->n;
  }
  return (HANDLE)d;
}
/* ImageList_Read(IStream*): o formato do comctl32 (o TImageList da VCL
 * guarda assim no .dfm). ILHEAD de 28 bytes ("IL", versao, quantas, max,
 * grow, cx, cy, cor de fundo, flags, 4 overlays) e um BMP com as imagens em
 * grade de 4 colunas; com ILC_MASK, outro BMP (1 bit) da mascara. */
typedef long(WINAPI* istream_read_fn)(void* self, void* pv, DWORD cb, DWORD* got);
static int is_read(void* stm, void* buf, DWORD n) {
  istream_read_fn rd = (istream_read_fn)(*(void***)stm)[3];
  DWORD got = 0;
  return rd(stm, buf, n, &got) >= 0 && got == n;
}
/* um BMP do stream como bitmap do GDI (0 se nao deu). O bfSize que o
 * comctl32 grava so cobre os cabecalhos: o tamanho dos pixels sai do
 * BITMAPINFOHEADER. */
static HANDLE is_read_bmp(void* stm, int* ok) {
  uint8_t fh[14];
  uint8_t* buf;
  uint32_t hs, comp, used, colors, stride, img, total;
  int32_t w, h;
  uint16_t bpp;
  uint8_t ih[124];
  HANDLE r;
  *ok = 0;
  if (!is_read(stm, fh, 14) || fh[0] != 'B' || fh[1] != 'M') {
    wlogx("ImageList_Read: BMP comeca com ", *(const uint64_t*)fh);
    return 0;
  }
  if (!is_read(stm, ih, 4)) return 0;
  hs = *(const uint32_t*)ih;
  if (hs < 40 || hs > sizeof(ih) || !is_read(stm, ih + 4, hs - 4)) return 0;
  w = *(const int32_t*)(ih + 4);
  h = *(const int32_t*)(ih + 8);
  bpp = *(const uint16_t*)(ih + 14);
  comp = *(const uint32_t*)(ih + 16);
  img = *(const uint32_t*)(ih + 20);
  used = *(const uint32_t*)(ih + 32);
  colors = used ? used : bpp <= 8 ? 1u << bpp : 0;
  stride = (((uint32_t)w * bpp + 31) / 32) * 4;
  if (comp == 0 || comp == 3) img = stride * (uint32_t)(h < 0 ? -h : h);
  total = hs + colors * 4 + (comp == 3 && hs == 40 ? 12 : 0) + img;
  if (w <= 0 || total > (64u << 20)) return 0;
  buf = (uint8_t*)k_malloc(total);
  if (!buf) return 0;
  memcpy(buf, ih, hs);
  if (!is_read(stm, buf + hs, total - hs)) {
    k_free(buf);
    return 0;
  }
  *ok = 1;
  /* so 0 (BI_RGB) vira imagem; o resto o stream fica no lugar e as imagens sem pixels */
  r = (comp == 0 && (bpp == 1 || bpp == 4 || bpp == 8 || bpp == 24 || bpp == 32)) ? (HANDLE)bitmap_from_dib(buf, 0) : 0;
  if (r && bpp == 32) { /* 32 bits: o alfa do arquivo (o bitmap_from_dib poe 255) */
    struct wgdi* g = (struct wgdi*)r;
    int ah = h < 0 ? -h : h, x, y;
    const uint8_t* bits = buf + hs + colors * 4;
    for (y = 0; y < ah && y < g->s.h; y++) {
      const uint8_t* s = bits + (size_t)stride * (size_t)(h > 0 ? ah - 1 - y : y);
      for (x = 0; x < w && x < g->s.w; x++) g->s.px[((size_t)y * (size_t)g->s.w + (size_t)x) * 4u + 3] = s[x * 4 + 3];
    }
  }
  k_free(buf);
  return r;
}
static WINAPI HANDLE ImageList_Read(void* stm) {
  typedef BOOL(WINAPI * dobj)(HANDLE);
  dobj del = (dobj)builtin_lookup("DeleteObject");
  uint8_t hd[28];
  struct imagelist* l;
  uint16_t flags, cnt;
  HANDLE bmp, msk = 0;
  int ok;
  if (!stm || !is_read(stm, hd, 28) || hd[0] != 'I' || hd[1] != 'L') {
    wlog("ImageList_Read: stream sem cabecalho IL", "");
    return 0;
  }
  flags = *(const uint16_t*)(hd + 18);
  cnt = *(const uint16_t*)(hd + 4);
  il_dbg("IL read: flags<<16|cnt ", ((uint64_t)flags << 16) | cnt, *(const uint32_t*)(hd + 14));
  bmp = is_read_bmp(stm, &ok);
  if (ok && (flags & 1)) msk = is_read_bmp(stm, &ok);
  if (!ok) {
    wlog("ImageList_Read: BMP do stream invalido", "");
    if (bmp && del) del(bmp);
    return 0;
  }
  l = (struct imagelist*)ImageList_Create(*(const uint16_t*)(hd + 10), *(const uint16_t*)(hd + 12), flags, 0, 0);
  if (l) {
    l->bk = *(const uint32_t*)(hd + 14);
    if (il_reserve(l, cnt)) {
      uint8_t *src = 0, *m = 0;
      int sw = 0, sh = 0, mw = 0, mh = 0, i;
      int alpha;
      if (bmp) gdi_bitmap_bgra(bmp, &src, &sw, &sh);
      if (msk) gdi_bitmap_bgra(msk, &m, &mw, &mh);
      /* 32 bits com alfa (ILC_COLOR32 do comctl32 6): a transparencia esta no
       * alfa e a mascara pode vir toda opaca (os icones dos modulos do
       * Lucrativo saiam com os cantos pretos) */
      alpha = src && il_has_alpha(src, sw, sh);
      for (i = 0; i < cnt; i++) {
        if (src)
          il_put(l, i, src, sw, sh, (i % 4) * l->cx, (i / 4) * l->cy, m, mw, mh, 0, 0, alpha);
        else
          memset(il_at(l, i), 0, il_img(l));
      }
      l->n = cnt;
      if (src) k_free(src);
      if (m) k_free(m);
    }
  }
  if (bmp && del) del(bmp);
  if (msk && del) del(msk);
  return (HANDLE)l;
}
static WINAPI long ImageList_ReadEx(DWORD fl, void* stm, const void* iid, void** out) {
  (void)fl; (void)iid;
  if (out) *out = ImageList_Read(stm);
  return out && *out ? 0 : (long)0x80004005;
}
typedef long(WINAPI* istream_write_fn)(void* self, const void* pv, DWORD cb, DWORD* put);
/* ImageList_Write: cabecalho e um BMP de 32 bits com as imagens em grade de
 * 4 colunas (o alfa leva a transparencia) */
static WINAPI BOOL ImageList_Write(HANDLE h, void* stm) {
  struct imagelist* l = il_of(h);
  istream_write_fn wr;
  uint8_t hd[28], bh[14 + 40];
  DWORD put = 0;
  int cols, rows, bw, bhh, i, y;
  uint8_t* row;
  if (!l || !stm) return 0;
  wr = (istream_write_fn)(*(void***)stm)[4];
  cols = 4;
  rows = l->n ? (l->n + 3) / 4 : 1;
  bw = l->cx * cols;
  bhh = l->cy * rows;
  memset(hd, 0, sizeof(hd));
  hd[0] = 'I';
  hd[1] = 'L';
  *(uint16_t*)(hd + 2) = 0x101;
  *(uint16_t*)(hd + 4) = (uint16_t)l->n;
  *(uint16_t*)(hd + 6) = (uint16_t)(l->n > 4 ? l->n : 4);
  *(uint16_t*)(hd + 8) = 4;
  *(uint16_t*)(hd + 10) = (uint16_t)l->cx;
  *(uint16_t*)(hd + 12) = (uint16_t)l->cy;
  *(uint32_t*)(hd + 14) = l->bk;
  *(uint16_t*)(hd + 18) = (uint16_t)((l->flags & ~1u) | 0x20); /* ILC_COLOR32, sem mascara */
  for (i = 0; i < 4; i++) *(int16_t*)(hd + 20 + 2 * i) = -1;
  memset(bh, 0, sizeof(bh));
  bh[0] = 'B';
  bh[1] = 'M';
  *(uint32_t*)(bh + 2) = sizeof(bh);
  *(uint32_t*)(bh + 10) = sizeof(bh);
  *(uint32_t*)(bh + 14) = 40;
  *(int32_t*)(bh + 18) = bw;
  *(int32_t*)(bh + 22) = bhh; /* de baixo para cima */
  *(uint16_t*)(bh + 26) = 1;
  *(uint16_t*)(bh + 28) = 32;
  if (wr(stm, hd, 28, &put) < 0 || wr(stm, bh, sizeof(bh), &put) < 0) return 0;
  row = (uint8_t*)k_malloc((unsigned)bw * 4u);
  if (!row) return 0;
  for (y = bhh - 1; y >= 0; y--) {
    int c;
    memset(row, 0, (size_t)bw * 4u);
    for (c = 0; c < cols; c++) {
      int idx = (y / l->cy) * 4 + c;
      if (idx < l->n) memcpy(row + (size_t)c * (size_t)l->cx * 4u, il_at(l, idx) + (size_t)(y % l->cy) * (size_t)l->cx * 4u, (size_t)l->cx * 4u);
    }
    if (wr(stm, row, (DWORD)bw * 4u, &put) < 0) {
      k_free(row);
      return 0;
    }
  }
  k_free(row);
  return 1;
}
static WINAPI BOOL ImageList_GetImageInfo(HANDLE h, int i, int32_t* info) {
  struct imagelist* l = il_of(h);
  if (!l || !info || i < 0 || i >= l->n) return 0;
  memset(info, 0, 2 * sizeof(HANDLE) + 2 * 4 + 16); /* IMAGEINFO */
  ((int32_t*)((uint8_t*)info + 2 * sizeof(HANDLE) + 8))[0] = i * l->cx; /* rcImage */
  ((int32_t*)((uint8_t*)info + 2 * sizeof(HANDLE) + 8))[2] = (i + 1) * l->cx;
  ((int32_t*)((uint8_t*)info + 2 * sizeof(HANDLE) + 8))[3] = l->cy;
  return 1;
}
/* ImageList_Copy: ILCF_SWAP (1) troca, senao copia a imagem s/is para d/id */
static WINAPI HANDLE ImageList_Copy_ok(HANDLE d, int id, HANDLE s, int is, DWORD fl) {
  struct imagelist* ld = il_of(d);
  struct imagelist* ls = il_of(s);
  if (!ld || !ls || id < 0 || id >= ld->n || is < 0 || is >= ls->n || ld->cx != ls->cx || ld->cy != ls->cy) return d;
  if (fl & 1) {
    uint8_t* tmp = (uint8_t*)k_malloc(il_img(ld));
    if (!tmp) return d;
    memcpy(tmp, il_at(ld, id), il_img(ld));
    memcpy(il_at(ld, id), il_at(ls, is), il_img(ld));
    memcpy(il_at(ls, is), tmp, il_img(ld));
    k_free(tmp);
  } else if (ld != ls || id != is) {
    memmove(il_at(ld, id), il_at(ls, is), il_img(ld));
  }
  return d;
}
static WINAPI BOOL ImageList_Replace(HANDLE h, int i, HANDLE bmp, HANDLE mask) {
  struct imagelist* l = il_of(h);
  if (wine_debug) wlogx("IL replace: lista<<32 | i<<16 | n ", (uint64_t)(uint32_t)(uintptr_t)h << 32 | (uint32_t)i << 16 | (l ? (uint32_t)l->n : 0xFFFF));
  if (!l || i < 0 || i >= l->n) return 0;
  il_add_bmp(l, i, bmp, mask, 0, 0);
  return 1;
}
static WINAPI BOOL ImageList_SetOverlayImage(HANDLE h, int i, int ov) {
  (void)i; (void)ov;
  return il_of(h) != 0;
}
static WINAPI DWORD ImageList_GetBkColor(HANDLE h) {
  struct imagelist* l = il_of(h);
  return l ? l->bk : IL_CLR_NONE;
}
static WINAPI BOOL il_true(void) { return 1; }

static WINAPI HANDLE CreateStatusWindowW(long style, const wchar16* text, HANDLE parent, DWORD id) {
  typedef HANDLE(WINAPI * cw)(DWORD, const wchar16*, const wchar16*, DWORD, int, int, int, int, HANDLE, HANDLE,
                              HANDLE, void*);
  static const wchar16 cls[] = {'m', 's', 'c', 't', 'l', 's', '_', 's', 't', 'a', 't', 'u', 's', 'b',
                                'a', 'r', '3', '2', 0};
  cw f = (cw)builtin_lookup("CreateWindowExW");
  return f ? f(0, cls, text, (DWORD)style, 0, 0, 0, 0, parent, (HANDLE)(uintptr_t)id, 0, 0) : 0;
}

/* ---------- comdlg32: ainda sem dialogos de arquivo/fonte ---------- */
static WINAPI BOOL GetOpenFileNameW(void* ofn) {
  (void)ofn;
  return 0; /* cancelado */
}
static WINAPI BOOL GetSaveFileNameW(void* ofn) {
  (void)ofn;
  return 0;
}
static WINAPI BOOL ChooseFontW(void* cf) {
  (void)cf;
  return 0;
}
static WINAPI BOOL ChooseColorW(void* cc) {
  (void)cc;
  return 0;
}
static WINAPI DWORD CommDlgExtendedError(void) { return 0; }

/* ---------- uxtheme: sem temas (desenho classico) ---------- */
static WINAPI HANDLE OpenThemeData(HANDLE h, const wchar16* cls) {
  (void)h;
  (void)cls;
  return 0;
}
static WINAPI long CloseThemeData(HANDLE t) {
  (void)t;
  return 0;
}
static WINAPI BOOL IsThemeActive(void) { return 0; }
static WINAPI BOOL IsAppThemed(void) { return 0; }
static WINAPI long SetWindowTheme(HANDLE h, const wchar16* a, const wchar16* b) {
  (void)h; (void)a; (void)b;
  return 0;
}
static WINAPI long GetThemePartSize(HANDLE t, HANDLE dc, int part, int st, const void* r, int ts, void* sz) {
  (void)t; (void)dc; (void)part; (void)st; (void)r; (void)ts; (void)sz;
  return E_FAIL_;
}
static WINAPI long DrawThemeBackground(HANDLE t, HANDLE dc, int part, int st, const void* r, const void* clip) {
  (void)t; (void)dc; (void)part; (void)st; (void)r; (void)clip;
  return E_FAIL_;
}
/* O resto que o wxWidgets (FlameRobin) chama mesmo sem tema aberto: sem
 * elas o processo caia em "funcao nao implementada: UxTheme.dll!GetThemeColor"
 * (0xC0000139). Tudo responde "sem tema" (E_FAIL) e ele desenha no classico. */
static WINAPI long GetThemeColor(HANDLE t, int part, int st, int prop, DWORD* c) {
  (void)t; (void)part; (void)st; (void)prop; (void)c;
  return E_FAIL_;
}
static WINAPI long GetThemeFont(HANDLE t, HANDLE dc, int part, int st, int prop, void* lf) {
  (void)t; (void)dc; (void)part; (void)st; (void)prop; (void)lf;
  return E_FAIL_;
}
static WINAPI long GetThemeInt(HANDLE t, int part, int st, int prop, int* v) {
  (void)t; (void)part; (void)st; (void)prop; (void)v;
  return E_FAIL_;
}
static WINAPI long GetThemeMargins(HANDLE t, HANDLE dc, int part, int st, int prop, const void* r, void* m) {
  (void)t; (void)dc; (void)part; (void)st; (void)prop; (void)r; (void)m;
  return E_FAIL_;
}
static WINAPI long GetThemeBackgroundContentRect(HANDLE t, HANDLE dc, int part, int st, const void* r, void* out) {
  (void)t; (void)dc; (void)part; (void)st; (void)r; (void)out;
  return E_FAIL_;
}
static WINAPI long DrawThemeText(HANDLE t, HANDLE dc, int part, int st, const wchar16* s, int n, DWORD f, DWORD f2,
                                 const void* r) {
  (void)t; (void)dc; (void)part; (void)st; (void)s; (void)n; (void)f; (void)f2; (void)r;
  return E_FAIL_;
}
static WINAPI long DrawThemeParentBackground(HANDLE h, HANDLE dc, const void* r) {
  (void)h; (void)dc; (void)r;
  return E_FAIL_;
}
static WINAPI BOOL IsThemeBackgroundPartiallyTransparent(HANDLE t, int part, int st) {
  (void)t; (void)part; (void)st;
  return 0;
}
static WINAPI BOOL IsThemePartDefined(HANDLE t, int part, int st) {
  (void)t; (void)part; (void)st;
  return 0;
}
static WINAPI DWORD GetThemeAppProperties(void) { return 0; }
static WINAPI DWORD GetThemeSysColor(HANDLE t, int idx) {
  typedef DWORD(WINAPI * gsc_fn)(int);
  static gsc_fn f;
  (void)t;
  if (!f) f = (gsc_fn)builtin_lookup("GetSysColor");
  return f ? f(idx) : 0;
}
/* Buffered paint (Vista+): o WM_PAINT do Delphi XE+ com DoubleBuffered pinta
 * so dentro de um BeginBufferedPaint e nao tem outro caminho; com o stub (0)
 * TEdit, TPageControl e cia. ficavam vazios. Aqui o "buffer" e o proprio DC
 * de destino: o desenho vai direto para a janela e o End nao copia nada. */
static WINAPI long BufferedPaintInit(void) { return 0; }
static WINAPI long BufferedPaintUnInit(void) { return 0; }
static WINAPI HANDLE BeginBufferedPaint(HANDLE dc, const void* rc, DWORD fmt, const void* params, HANDLE* out) {
  (void)rc; (void)fmt; (void)params;
  if (!dc || !out) return 0;
  *out = dc;
  return dc;
}
static WINAPI long EndBufferedPaint(HANDLE h, BOOL upd) {
  (void)h; (void)upd;
  return 0;
}
static WINAPI long BufferedPaintSetAlpha(HANDLE h, const void* rc, uint8_t a) {
  (void)h; (void)rc; (void)a;
  return 0;
}
static WINAPI long BufferedPaintClear(HANDLE h, const void* rc) {
  (void)h; (void)rc;
  return 0;
}
static WINAPI long GetBufferedPaintBits(HANDLE h, void** bits, int* row) {
  (void)h;
  if (bits) *bits = 0;
  if (row) *row = 0;
  return E_FAIL_;
}
static WINAPI HANDLE GetBufferedPaintDC(HANDLE h) { return h; }
static WINAPI HANDLE GetBufferedPaintTargetDC(HANDLE h) { return h; }
static WINAPI long EnableThemeDialogTexture(HANDLE h, DWORD fl) {
  (void)h;
  (void)fl;
  return 0;
}

/* ---------- shell32 ---------- */
/* Bandeja: o WIN mostra o icone ao lado do relogio (SET BANDEJA=1); sem o
 * SET, finge que pos (como antes). Ver wtray_notify em user.c. */
static WINAPI BOOL Shell_NotifyIconW(DWORD msg, void* data) { return wtray_notify(msg, data); }
static WINAPI void SHAddToRecentDocs(DWORD fl, const void* pv) {
  (void)fl;
  (void)pv;
}
static WINAPI long SHGetFolderLocation(HANDLE w, int csidl, HANDLE tok, DWORD r, void** out) {
  typedef long(WINAPI * sfl)(HANDLE, int, void**);
  sfl f = (sfl)builtin_lookup("SHGetSpecialFolderLocation");
  (void)tok;
  (void)r;
  return f ? f(w, csidl, out) : E_FAIL_;
}
static WINAPI long SHGetStockIconInfo(int id, DWORD fl, void* info) {
  (void)id; (void)fl; (void)info;
  return E_NOTIMPL_;
}
static WINAPI DWORD SHRestricted(DWORD what) {
  (void)what;
  return 0;
}
/* AssocQueryStringW: proc.c (LINKEXT.CFG) */
/* comparacao "natural": numeros pelo valor, o resto sem caixa */
static WINAPI int StrCmpLogicalW(const wchar16* a, const wchar16* b) {
  while (*a && *b) {
    if (*a >= '0' && *a <= '9' && *b >= '0' && *b <= '9') {
      uint64_t x = 0, y = 0;
      while (*a >= '0' && *a <= '9') x = x * 10 + (uint64_t)(*a++ - '0');
      while (*b >= '0' && *b <= '9') y = y * 10 + (uint64_t)(*b++ - '0');
      if (x != y) return x < y ? -1 : 1;
    } else {
      wchar16 x = *a++, y = *b++;
      if (x >= 'a' && x <= 'z') x -= 32;
      if (y >= 'a' && y <= 'z') y -= 32;
      if (x != y) return x < y ? -1 : 1;
    }
  }
  return *a ? 1 : *b ? -1 : 0;
}
/* QITAB: { const IID* iid; DWORD offset; } terminada em iid 0 */
struct qitab {
  const uint8_t* iid;
  DWORD off;
};
static WINAPI long QISearch(void* self, const struct qitab* tab, const uint8_t* riid, void** out) {
  static const uint8_t unk[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};
  int i;
  if (!out) return E_FAIL_;
  *out = 0;
  for (i = 0; tab && tab[i].iid; i++)
    if (memcmp(tab[i].iid, riid, 16) == 0 || (memcmp(riid, unk, 16) == 0 && i == 0)) {
      void** obj = (void**)((uint8_t*)self + tab[i].off);
      typedef DWORD(WINAPI * addref_fn)(void*);
      ((addref_fn)((void**)*obj)[1])(obj);
      *out = obj;
      return 0;
    }
  return E_NOINTERFACE_;
}

/* ---------- gdi32: o que faltava ---------- */
static WINAPI int GetMapMode(HANDLE dc) {
  (void)dc;
  return 1; /* MM_TEXT */
}
static WINAPI int SetMapMode(HANDLE dc, int m) {
  (void)dc;
  (void)m;
  return 1;
}
static WINAPI BOOL DPtoLP(HANDLE dc, void* pts, int n) {
  (void)dc; (void)pts; (void)n;
  return 1; /* MM_TEXT: iguais */
}
static WINAPI BOOL LPtoDP(HANDLE dc, void* pts, int n) {
  (void)dc; (void)pts; (void)n;
  return 1;
}
static WINAPI int ExcludeClipRect(HANDLE dc, int l, int t, int r, int b) {
  (void)dc; (void)l; (void)t; (void)r; (void)b;
  return 2; /* SIMPLEREGION (o recorte fica como estava) */
}
static WINAPI int IntersectClipRect(HANDLE dc, int l, int t, int r, int b) {
  (void)dc; (void)l; (void)t; (void)r; (void)b;
  return 2;
}
static WINAPI BOOL GradientFill(HANDLE dc, void* v, DWORD nv, void* m, DWORD nm, DWORD mode) {
  (void)dc; (void)v; (void)nv; (void)m; (void)nm; (void)mode;
  return 1;
}

/* ---------- gdiplus: GdiplusStartup ja falha; isto so evita o stub ---------- */
#define GP_FAIL 1 /* GenericError */
#define GP0(n) \
  static WINAPI int n(void* a, void* b, void* c, void* d, void* e, void* f) { \
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return GP_FAIL; }
/* as que devolvem um objeto: zera a saida (ultimo ponteiro) */
#define GPOUT(n, k) \
  static WINAPI int n(void* a, void* b, void* c, void* d, void* e, void* f) { \
    void* v[6] = {a, b, c, d, e, f}; if (v[k]) *(void**)v[k] = 0; return GP_FAIL; }
GP0(GdipAddPathArc) GP0(GdipAddPathLine)
GPOUT(GdipCloneBrush, 1) GP0(GdipClosePathFigure)
GPOUT(GdipCreateFromHDC, 1) GPOUT(GdipCreatePath, 1)
GPOUT(GdipCreatePen1, 3) GPOUT(GdipCreateSolidFill, 1) GP0(GdipDeleteBrush) GP0(GdipDeleteGraphics)
GP0(GdipDeletePath) GP0(GdipDeletePen) GP0(GdipDrawEllipse) GP0(GdipDrawLine) GP0(GdipDrawLineI)
GP0(GdipDrawPath) GP0(GdipDrawRectangle) GP0(GdipFillEllipse) GP0(GdipFillPath) GP0(GdipFillPolygon)
GP0(GdipFillRectangle) GP0(GdipSetPenEndCap) GP0(GdipSetPenLineJoin) GP0(GdipSetPenStartCap)
GP0(GdipSetSmoothingMode)
/* As do SumatraPDF 3.6 (texto, caneta e miniatura dos recentes). No stub
 * generico elas devolviam 0 (Ok) sem preencher a saida, e o Sumatra caia: o
 * GdipGetImageEncodersSize deixava lixo no tamanho (HeapAlloc de 1,7 GB nulo,
 * 0xC0000005 logo depois de abrir o PDF). */
GP0(GdipFillRectangleI) GP0(GdipSetSolidFillColor) GP0(GdipDrawString) GP0(GdipDeleteFont)
GP0(GdipSetStringFormatFlags) GP0(GdipSetStringFormatLineAlign) GP0(GdipSetStringFormatTrimming)
GP0(GdipDeleteStringFormat) GP0(GdipSetCompositingMode) GP0(GdipSetCompositingQuality) GP0(GdipSetPageUnit)
GP0(GdipSetTextRenderingHint) GP0(GdipSaveImageToFile) GP0(GdipMeasureString)
GPOUT(GdipCreateFontFromLogfontA, 2) GPOUT(GdipCreateFontFromLogfontW, 2) GPOUT(GdipStringFormatGetGenericDefault, 0)
GPOUT(GdipCloneStringFormat, 1) GPOUT(GdipCreateStringFormat, 2) GPOUT(GdipCreatePen2, 3)
GPOUT(GdipGetImageGraphicsContext, 1) GPOUT(GdipCreateBitmapFromScan0, 5)
/* sem codificadores: 0 codificadores, 0 bytes (o Sumatra nao salva a miniatura) */
static WINAPI int GdipGetImageEncodersSize(DWORD* num, DWORD* size) {
  if (num) *num = 0;
  if (size) *size = 0;
  return GP_FAIL;
}
GP0(GdipGetImageEncoders)
/* shlwapi: le um valor do registro. Sem a funcao, o stub devolvia 0
 * (ERROR_SUCCESS) sem preencher nada; aqui "nao achou" (o SumatraPDF procura
 * a instalacao e o leitor padrao). */
static WINAPI DWORD SHGetValueW(HANDLE key, const wchar16* sub, const wchar16* val, DWORD* type, void* data,
                               DWORD* cb) {
  (void)key; (void)sub; (void)val; (void)data;
  if (type) *type = 0;
  if (cb) *cb = 0;
  return 2; /* ERROR_FILE_NOT_FOUND */
}
static WINAPI DWORD SHGetValueA(HANDLE key, const char* sub, const char* val, DWORD* type, void* data, DWORD* cb) {
  (void)key; (void)sub; (void)val; (void)data;
  if (type) *type = 0;
  if (cb) *cb = 0;
  return 2;
}

/* ---------- GDI+ de imagens: PNG -> bitmap -> HBITMAP ----------
 * O que o WinRAR faz com os icones da barra (PNG nos recursos):
 * CreateStreamOnHGlobal, GdipCreateBitmapFromStream e
 * GdipCreateHBITMAPFromBitmap, que vai para a ImageList. O desenho (caminhos,
 * elipses) continua devolvendo erro acima. Os pixels ficam em ARGB sem
 * pre-multiplicar, como a ImageList daqui mistura (gdi_draw_bgra). */
#include "zip.h"
#define GPBM_MAGIC 0x4D425047u /* "GPBM" */
struct gpbitmap {
  uint32_t magic;
  int w, h;
  uint32_t* px; /* 0xAARRGGBB, linha a linha de cima para baixo */
};
static struct gpbitmap* gpbm_of(void* p) {
  struct gpbitmap* b = (struct gpbitmap*)p;
  return (wptr_ok(b) && b->magic == GPBM_MAGIC) ? b : 0;
}
static struct gpbitmap* gpbm_new(int w, int h) {
  struct gpbitmap* b;
  if (w < 1 || h < 1 || (int64_t)w * h > 64 * 1024 * 1024) return 0;
  b = (struct gpbitmap*)wzalloc(sizeof(*b));
  if (!b) return 0;
  b->px = (uint32_t*)wheap_alloc((size_t)w * (size_t)h * 4u);
  if (!b->px) {
    wheap_free(b);
    return 0;
  }
  b->magic = GPBM_MAGIC;
  b->w = w;
  b->h = h;
  return b;
}

/* -- PNG: todos os tipos de cor, 1 a 16 bits, tRNS, Adam7 -- */
static uint32_t png_be32(const uint8_t* p) {
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static int png_paeth(int a, int b, int c) {
  int p = a + b - c, pa = p > a ? p - a : a - p, pb = p > b ? p - b : b - p, pc = p > c ? p - c : c - p;
  return (pa <= pb && pa <= pc) ? a : pb <= pc ? b : c;
}
/* amostra x (canal ch) de uma linha ja sem filtro, em 16 bits */
static unsigned png_sample(const uint8_t* row, int x, int ch, int nch, int depth) {
  if (depth == 8) return row[x * nch + ch];
  if (depth == 16) return (unsigned)row[(x * nch + ch) * 2] << 8 | row[(x * nch + ch) * 2 + 1];
  {
    int bit = x * depth; /* depth < 8: so 1 canal (cinza ou paleta) */
    return (row[bit >> 3] >> (8 - depth - (bit & 7))) & ((1u << depth) - 1);
  }
}
static struct gpbitmap* png_decode(const uint8_t* buf, size_t n) {
  static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
  static const int ax[7] = {0, 4, 0, 2, 0, 1, 0}, ay[7] = {0, 0, 4, 0, 2, 0, 1};
  static const int dx[7] = {8, 8, 4, 4, 2, 2, 1}, dy[7] = {8, 8, 8, 4, 4, 2, 2};
  uint32_t w = 0, h = 0, pal[256];
  int depth = 0, ct = -1, il = 0, npal = 0, nch, bpp, pass, npass, have_key = 0, ok = 0;
  unsigned key[3] = {0, 0, 0};
  uint8_t* idat = 0;
  size_t ni = 0, capi = 0, need = 0, p = 8, off;
  uint8_t* raw = 0;
  struct gpbitmap* b = 0;
  int i;
  if (n < 8 || memcmp(buf, sig, 8)) return 0;
  for (i = 0; i < 256; i++) pal[i] = 0xFF000000u;
  while (p + 12 <= n) {
    uint32_t len = png_be32(buf + p);
    const uint8_t* t = buf + p + 4;
    const uint8_t* d = buf + p + 8;
    if (len > n - p - 12) break;
    if (!memcmp(t, "IHDR", 4) && len >= 13) {
      w = png_be32(d);
      h = png_be32(d + 4);
      depth = d[8];
      ct = d[9];
      il = d[12];
    } else if (!memcmp(t, "PLTE", 4)) {
      for (npal = 0; npal < 256 && (uint32_t)npal * 3 + 2 < len; npal++)
        pal[npal] = 0xFF000000u | (uint32_t)d[npal * 3] << 16 | (uint32_t)d[npal * 3 + 1] << 8 | d[npal * 3 + 2];
    } else if (!memcmp(t, "tRNS", 4)) {
      if (ct == 3) {
        for (i = 0; i < 256 && (uint32_t)i < len; i++) pal[i] = (pal[i] & 0xFFFFFFu) | (uint32_t)d[i] << 24;
      } else if (ct == 0 && len >= 2) {
        key[0] = (unsigned)d[0] << 8 | d[1];
        have_key = 1;
      } else if (ct == 2 && len >= 6) {
        for (i = 0; i < 3; i++) key[i] = (unsigned)d[i * 2] << 8 | d[i * 2 + 1];
        have_key = 1;
      }
    } else if (!memcmp(t, "IDAT", 4)) {
      if (ni + len > capi) {
        size_t nc = capi ? capi * 2 : 65536;
        uint8_t* q;
        while (nc < ni + len) nc *= 2;
        q = (uint8_t*)wheap_realloc(idat, nc);
        if (!q) goto out;
        idat = q;
        capi = nc;
      }
      memcpy(idat + ni, d, len);
      ni += len;
    } else if (!memcmp(t, "IEND", 4)) {
      break;
    }
    p += 12 + (size_t)len;
  }
  nch = ct == 0 ? 1 : ct == 2 ? 3 : ct == 3 ? 1 : ct == 4 ? 2 : ct == 6 ? 4 : 0;
  if (!nch || !w || !h || !idat || ni < 3 || (idat[0] & 0x0F) != 8 || (idat[1] & 0x20)) goto out;
  if (!(depth == 8 || depth == 16 || ((ct == 0 || ct == 3) && (depth == 1 || depth == 2 || depth == 4)))) goto out;
  if (ct == 3 && depth == 16) goto out;
  b = gpbm_new((int)w, (int)h);
  if (!b) goto out;
  bpp = (nch * depth + 7) / 8; /* bytes por pixel para o filtro (>= 1) */
  npass = il ? 7 : 1;
  for (pass = 0; pass < npass; pass++) {
    uint32_t pw = il ? (w > (uint32_t)ax[pass] ? (w - ax[pass] + dx[pass] - 1) / dx[pass] : 0) : w;
    uint32_t ph = il ? (h > (uint32_t)ay[pass] ? (h - ay[pass] + dy[pass] - 1) / dy[pass] : 0) : h;
    if (pw && ph) need += (size_t)ph * (1 + ((size_t)pw * nch * depth + 7) / 8);
  }
  raw = (uint8_t*)wheap_alloc(need + 16);
  if (!raw || zip_inflate(idat + 2, ni - 2, raw, need + 16) < (long)need) goto out;
  off = 0;
  for (pass = 0; pass < npass; pass++) {
    uint32_t pw = il ? (w > (uint32_t)ax[pass] ? (w - ax[pass] + dx[pass] - 1) / dx[pass] : 0) : w;
    uint32_t ph = il ? (h > (uint32_t)ay[pass] ? (h - ay[pass] + dy[pass] - 1) / dy[pass] : 0) : h;
    size_t rb = ((size_t)pw * nch * depth + 7) / 8;
    uint8_t* prev = 0;
    uint32_t y, x;
    if (!pw || !ph) continue;
    for (y = 0; y < ph; y++) {
      uint8_t ft = raw[off];
      uint8_t* r = raw + off + 1;
      size_t k;
      for (k = 0; k < rb; k++) {
        int a = k >= (size_t)bpp ? r[k - bpp] : 0, up = prev ? prev[k] : 0, c = prev && k >= (size_t)bpp ? prev[k - bpp] : 0;
        switch (ft) {
          case 1: r[k] = (uint8_t)(r[k] + a); break;
          case 2: r[k] = (uint8_t)(r[k] + up); break;
          case 3: r[k] = (uint8_t)(r[k] + ((a + up) >> 1)); break;
          case 4: r[k] = (uint8_t)(r[k] + png_paeth(a, up, c)); break;
        }
      }
      for (x = 0; x < pw; x++) {
        uint32_t px, ox = il ? ax[pass] + x * dx[pass] : x, oy = il ? ay[pass] + y * dy[pass] : y;
        unsigned s0 = png_sample(r, (int)x, 0, nch, depth);
        if (ct == 3) {
          px = s0 < 256 ? pal[s0] : 0;
        } else {
          unsigned v[4], A = 255;
          int c2;
          for (c2 = 0; c2 < nch; c2++) {
            unsigned s = c2 ? png_sample(r, (int)x, c2, nch, depth) : s0;
            v[c2] = depth == 16 ? s >> 8 : depth == 8 ? s : s * 255u / ((1u << depth) - 1);
          }
          if (ct == 0 || ct == 4) {
            if (ct == 4) A = v[1];
            else if (have_key && s0 == key[0]) A = 0;
            px = (uint32_t)A << 24 | (uint32_t)v[0] << 16 | (uint32_t)v[0] << 8 | v[0];
          } else {
            if (ct == 6) A = v[3];
            else if (have_key && s0 == key[0] && png_sample(r, (int)x, 1, nch, depth) == key[1] &&
                     png_sample(r, (int)x, 2, nch, depth) == key[2])
              A = 0;
            px = (uint32_t)A << 24 | (uint32_t)v[0] << 16 | (uint32_t)v[1] << 8 | v[2];
          }
        }
        b->px[(size_t)oy * w + ox] = px;
      }
      prev = r;
      off += 1 + rb;
    }
  }
  ok = 1;
out:
  if (idat) wheap_free(idat);
  if (raw) wheap_free(raw);
  if (!ok && b) {
    wheap_free(b->px);
    b->magic = 0;
    wheap_free(b);
    b = 0;
  }
  return b;
}

/* -- IStream de memoria (CreateStreamOnHGlobal) -- */
struct mstream {
  uint8_t* buf;
  size_t size, cap, pos;
};
static struct comobj* mstream_new(uint8_t* buf, size_t size, size_t cap, size_t pos);
static long mstream_handler(struct comobj* self, int slot, uintptr_t* a) {
  struct mstream* m = (struct mstream*)self->data;
  switch (slot) {
    case 0: /* IUnknown, IStream {0000000C}, ISequentialStream {0C733A30} */
      if (iid_std((const uint8_t*)a[0], 0) || iid_std((const uint8_t*)a[0], 0x0C) ||
          (a[0] && *(const uint32_t*)a[0] == 0x0C733A30u))
        return E_NOTIMPL; /* o proprio objeto */
      *(void**)a[1] = 0;
      return E_NOINTERFACE;
    case 3: { /* Read(pv, cb, *read) */
      size_t k = (size_t)(uint32_t)a[1];
      if (m->pos >= m->size) k = 0;
      else if (k > m->size - m->pos) k = m->size - m->pos;
      if (k) memcpy((void*)a[0], m->buf + m->pos, k);
      m->pos += k;
      if (a[2]) *(DWORD*)a[2] = (DWORD)k;
      return k == (size_t)(uint32_t)a[1] ? S_OK : 1;
    }
    case 4: { /* Write(pv, cb, *written) */
      size_t k = (size_t)(uint32_t)a[1], end = m->pos + k;
      if (end > m->cap) {
        size_t nc = m->cap ? m->cap * 2 : 4096;
        uint8_t* q;
        while (nc < end) nc *= 2;
        q = (uint8_t*)wheap_realloc(m->buf, nc);
        if (!q) return (long)0x80030008; /* STG_E_INSUFFICIENTMEMORY */
        m->buf = q;
        m->cap = nc;
      }
      if (m->pos > m->size) memset(m->buf + m->size, 0, m->pos - m->size);
      memcpy(m->buf + m->pos, (const void*)a[0], k);
      m->pos = end;
      if (end > m->size) m->size = end;
      if (a[2]) *(DWORD*)a[2] = (DWORD)k;
      return S_OK;
    }
#ifdef __i386__
    case 5: /* Seek: no x86 o LARGE_INTEGER ocupa a[0] e a[1] */
    {
      int64_t mv = (int64_t)((uint64_t)(uint32_t)a[0] | (uint64_t)(uint32_t)a[1] << 32);
      DWORD org = (DWORD)a[2];
      uint64_t* np = (uint64_t*)a[3];
#else
    case 5: /* Seek(LARGE_INTEGER, origin, ULARGE_INTEGER*) */
    {
      int64_t mv = (int64_t)a[0];
      DWORD org = (DWORD)a[1];
      uint64_t* np = (uint64_t*)a[2];
#endif
      int64_t base = org == 0 ? 0 : org == 1 ? (int64_t)m->pos : (int64_t)m->size;
      if (org > 2 || base + mv < 0) return (long)0x80030001; /* STG_E_INVALIDFUNCTION */
      m->pos = (size_t)(base + mv);
      if (np) *np = m->pos;
      return S_OK;
    }
    case 6: /* SetSize */
      m->size = (size_t)a[0] <= m->cap ? (size_t)a[0] : m->size;
      return (size_t)a[0] <= m->cap ? S_OK : (long)0x80030008;
    case 8: case 9: /* Commit, Revert */
      return S_OK;
    case 10: case 11: /* LockRegion, UnlockRegion */
      return (long)0x80030001;
    case 12: { /* Stat(STATSTG*, flag): so o tamanho e o tipo (STGTY_STREAM) */
      struct {
        void* name;
        DWORD type;
        uint64_t size;
      }* st = (void*)a[0];
      if (!st) return E_POINTER;
      memset((void*)a[0], 0, sizeof(void*) == 8 ? 80 : 72); /* sizeof(STATSTG) */
      st->type = 2;
      st->size = m->size;
      return S_OK;
    }
    case 13: /* Clone */
      if (!a[0]) return E_POINTER;
      *(void**)a[0] = mstream_new(m->buf, m->size, m->cap, m->pos);
      return *(void**)a[0] ? S_OK : E_OUTOFMEMORY;
  }
  return E_NOTIMPL;
}
static struct comobj* mstream_new(uint8_t* buf, size_t size, size_t cap, size_t pos) {
  struct mstream* m = (struct mstream*)wzalloc(sizeof(*m));
  struct comobj* o;
  if (!m) return 0;
  m->buf = buf;
  m->size = size;
  m->cap = cap;
  m->pos = pos;
  o = com_new("Stream", mstream_handler, m);
  if (o) o->plain = 1;
  return o;
}
/* HGLOBAL daqui e o proprio ponteiro (GlobalAlloc, sys.c): o tamanho e o do
 * bloco (GlobalSize). h 0: um bloco novo que cresce com o Write. */
static WINAPI long CreateStreamOnHGlobal(void* h, BOOL del, void** out) {
  size_t n = h ? wheap_size(h) : 0;
  (void)del;
  if (!out) return E_POINTER;
  *out = mstream_new((uint8_t*)h, n, n, 0);
  return *out ? S_OK : E_OUTOFMEMORY;
}

/* Le o IStream (de quem for) da posicao atual ao fim */
static uint8_t* stream_read_all(void* st, size_t* n) {
#ifdef __i386__
  typedef long(WINAPI * seek_fn)(void*, uint32_t, uint32_t, DWORD, uint64_t*);
#else
  typedef long(WINAPI * seek_fn)(void*, int64_t, DWORD, uint64_t*);
#endif
  typedef long(WINAPI * read_fn)(void*, void*, DWORD, DWORD*);
  void** vt = *(void***)st;
  uint64_t cur = 0, end = 0;
  size_t cap, got = 0;
  uint8_t* b;
#ifdef __i386__
  if (((seek_fn)vt[5])(st, 0, 0, 1, &cur) >= 0 && ((seek_fn)vt[5])(st, 0, 0, 2, &end) >= 0)
    ((seek_fn)vt[5])(st, (uint32_t)cur, (uint32_t)(cur >> 32), 0, 0);
#else
  if (((seek_fn)vt[5])(st, 0, 1, &cur) >= 0 && ((seek_fn)vt[5])(st, 0, 2, &end) >= 0)
    ((seek_fn)vt[5])(st, (int64_t)cur, 0, 0);
#endif
  cap = end > cur && end - cur < 256u * 1024 * 1024 ? (size_t)(end - cur) : 65536;
  b = (uint8_t*)wheap_alloc(cap);
  for (;;) {
    DWORD k = 0;
    if (!b) return 0;
    if (got == cap) {
      uint8_t* q = (uint8_t*)wheap_realloc(b, cap * 2);
      if (!q) break;
      b = q;
      cap *= 2;
    }
    if (((read_fn)vt[3])(st, b + got, (DWORD)(cap - got), &k) < 0 || !k) break;
    got += k;
  }
  *n = got;
  return b;
}


/* wic.c (WindowsCodecs): o mesmo leitor de PNG e a mesma leitura de IStream.
 * Pixels em B,G,R,A sem pre-multiplicar, de cima para baixo (wheap_free). */
uint32_t* wpng_decode(const uint8_t* buf, size_t n, int* w, int* h) {
  struct gpbitmap* b = png_decode(buf, n);
  uint32_t* px;
  if (!b) return 0;
  px = b->px;
  *w = b->w;
  *h = b->h;
  b->magic = 0;
  wheap_free(b);
  return px;
}
uint8_t* wstream_read_all(void* st, size_t* n) { return stream_read_all(st, n); }
static WINAPI int gp_hook(uintptr_t* token) {
  if (token) *token = 1;
  return 0;
}
static WINAPI void gp_unhook(uintptr_t token) { (void)token; }
/* Ok: as imagens funcionam; o desenho segue com GenericError. out: os ganchos
 * do SuppressBackgroundThread. */
static WINAPI int GdiplusStartup_(uintptr_t* token, const void* in, void** out) {
  (void)in;
  if (token) *token = 1;
  if (out) {
    out[0] = (void*)gp_hook;
    out[1] = (void*)gp_unhook;
  }
  return 0;
}
static WINAPI int GdipCreateBitmapFromStream(void* st, struct gpbitmap** out) {
  size_t n = 0;
  uint8_t* b;
  if (!out) return 2;
  *out = 0;
  if (!st) return 2;
  b = stream_read_all(st, &n);
  if (!b) return 3;
  *out = png_decode(b, n);
  wheap_free(b);
  if (!*out) wlogx("GDI+: imagem nao e PNG (ou PNG que nao li), bytes ", (uint64_t)n);
  return *out ? 0 : 13; /* UnknownImageFormat */
}
static WINAPI int GdipCreateBitmapFromFile(const wchar16* name, struct gpbitmap** out) {
  typedef HANDLE(WINAPI * cf_fn)(const wchar16*, DWORD, DWORD, void*, DWORD, DWORD, HANDLE);
  typedef DWORD(WINAPI * gs_fn)(HANDLE, DWORD*);
  typedef BOOL(WINAPI * rf_fn)(HANDLE, void*, DWORD, DWORD*, void*);
  typedef BOOL(WINAPI * ch_fn)(HANDLE);
  cf_fn cf = (cf_fn)builtin_lookup("CreateFileW");
  gs_fn gs = (gs_fn)builtin_lookup("GetFileSize");
  rf_fn rf = (rf_fn)builtin_lookup("ReadFile");
  ch_fn ch = (ch_fn)builtin_lookup("CloseHandle");
  HANDLE f;
  DWORD n, got = 0;
  uint8_t* b;
  if (!out) return 2;
  *out = 0;
  if (!name || !cf || !gs || !rf || !ch) return 2;
  f = cf(name, 0x80000000u, 1, 0, 3, 0, 0); /* GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING */
  if (f == (HANDLE)(intptr_t)-1) return 10; /* FileNotFound */
  n = gs(f, 0);
  b = n && n != 0xFFFFFFFFu ? (uint8_t*)wheap_alloc(n) : 0;
  if (b && !rf(f, b, n, &got, 0)) got = 0;
  ch(f);
  if (!b) return 3;
  *out = png_decode(b, got);
  wheap_free(b);
  return *out ? 0 : 13;
}
static WINAPI int GdipCreateBitmapFromHBITMAP(HANDLE hbm, HANDLE pal, struct gpbitmap** out) {
  uint8_t* src = 0;
  int w, h, i;
  struct gpbitmap* b;
  (void)pal;
  if (!out) return 2;
  *out = 0;
  if (!gdi_bitmap_bgra(hbm, &src, &w, &h)) return 2;
  b = gpbm_new(w, h);
  if (b)
    for (i = 0; i < w * h; i++) /* PixelFormat32bppRGB: o alfa do HBITMAP nao vale */
      b->px[i] = 0xFF000000u | (uint32_t)src[i * 4 + 2] << 16 | (uint32_t)src[i * 4 + 1] << 8 | src[i * 4];
  k_free(src);
  *out = b;
  return b ? 0 : 3;
}
/* DIB de 32 bits de cima para baixo com o alfa da imagem. Fundo com alfa:
 * os pixels transparentes ficam sobre ele (como o GDI+). */
static WINAPI int GdipCreateHBITMAPFromBitmap(void* img, HANDLE* out, uint32_t bg) {
  typedef HANDLE(WINAPI * cds_fn)(HANDLE, const void*, DWORD, void**, HANDLE, DWORD);
  cds_fn cds = (cds_fn)builtin_lookup("CreateDIBSection");
  struct gpbitmap* b = gpbm_of(img);
  struct {
    DWORD size;
    int32_t w, h;
    uint16_t planes, bits;
    DWORD comp, isize;
    int32_t xppm, yppm;
    DWORD used, important;
  } bih;
  uint32_t* bits = 0;
  size_t i, n;
  if (!out) return 2;
  *out = 0;
  if (!b || !cds) return 2;
  memset(&bih, 0, sizeof(bih));
  bih.size = 40;
  bih.w = b->w;
  bih.h = -b->h;
  bih.planes = 1;
  bih.bits = 32;
  *out = cds(0, &bih, 0, (void**)&bits, 0, 0);
  if (!*out || !bits) return 3;
  n = (size_t)b->w * (size_t)b->h;
  for (i = 0; i < n; i++) {
    uint32_t p = b->px[i], a = p >> 24, ba = bg >> 24;
    if (ba && a < 255) { /* sobre o fundo */
      uint32_t r = ((p >> 16 & 255) * a + (bg >> 16 & 255) * (255 - a)) / 255;
      uint32_t g = ((p >> 8 & 255) * a + (bg >> 8 & 255) * (255 - a)) / 255;
      uint32_t bl = ((p & 255) * a + (bg & 255) * (255 - a)) / 255;
      uint32_t na = a + ba * (255 - a) / 255;
      p = na << 24 | r << 16 | g << 8 | bl;
    }
    bits[i] = p;
  }
  return 0;
}
static WINAPI int GdipBitmapGetPixel(void* img, int x, int y, uint32_t* c) {
  struct gpbitmap* b = gpbm_of(img);
  if (!b || !c || x < 0 || y < 0 || x >= b->w || y >= b->h) return 2;
  *c = b->px[(size_t)y * b->w + x];
  return 0;
}
static WINAPI int GdipBitmapSetPixel(void* img, int x, int y, uint32_t c) {
  struct gpbitmap* b = gpbm_of(img);
  if (!b || x < 0 || y < 0 || x >= b->w || y >= b->h) return 2;
  b->px[(size_t)y * b->w + x] = c;
  return 0;
}
static WINAPI int GdipCloneImage(void* img, void** out) {
  struct gpbitmap* b = gpbm_of(img);
  struct gpbitmap* c;
  if (!out) return 2;
  *out = 0;
  if (!b) return 2;
  c = gpbm_new(b->w, b->h);
  if (!c) return 3;
  memcpy(c->px, b->px, (size_t)b->w * (size_t)b->h * 4u);
  *out = c;
  return 0;
}
static WINAPI int GdipDisposeImage(void* img) {
  struct gpbitmap* b = gpbm_of(img);
  if (!b) return 2;
  b->magic = 0;
  wheap_free(b->px);
  wheap_free(b);
  return 0;
}
static WINAPI int GdipGetImageWidth(void* img, DWORD* v) {
  struct gpbitmap* b = gpbm_of(img);
  if (!b || !v) return 2;
  *v = (DWORD)b->w;
  return 0;
}
static WINAPI int GdipGetImageHeight(void* img, DWORD* v) {
  struct gpbitmap* b = gpbm_of(img);
  if (!b || !v) return 2;
  *v = (DWORD)b->h;
  return 0;
}
static WINAPI int GdipGetImagePixelFormat(void* img, int* f) {
  if (!gpbm_of(img) || !f) return 2;
  *f = 0x26200A; /* PixelFormat32bppARGB */
  return 0;
}

/* ---------- kernel32/ole32: o que o WinRAR.exe ainda pedia ---------- */
static WINAPI int MulDiv(int a, int b, int c) {
  int64_t r;
  if (!c) return -1;
  r = (int64_t)a * b;
  r = (r >= 0) == (c > 0) ? (r + (c > 0 ? c : -c) / 2) / c : (r - (c > 0 ? c : -c) / 2) / c;
  if (r > 0x7FFFFFFF || r < -0x7FFFFFFF - 1) return -1;
  return (int)r;
}
static WINAPI size_t GlobalSize(void* p) { return wheap_size(p); }
static WINAPI DWORD GetCompressedFileSizeW(const wchar16* name, DWORD* hi) {
  char* n = wdup16to8(name);
  char path[300];
  long s = -1;
  if (n) {
    wpath(n, path, (int)sizeof(path));
    s = k_fsize(path);
    k_free(n);
  }
  if (hi) *hi = 0;
  if (s < 0) {
    wset_lasterr(ERROR_FILE_NOT_FOUND);
    return 0xFFFFFFFFu;
  }
  return (DWORD)s;
}
static WINAPI BOOL GetPhysicallyInstalledSystemMemory(uint64_t* kb) {
  if (!kb) return 0;
  {
    uint64_t t = 0;
    wmem_info(&t, 0);
    *kb = t >> 10; /* a RAM da maquina, como o GlobalMemoryStatusEx */
  }
  return 1;
}
struct cpinfoex {
  DWORD max_char;
  uint8_t def_char[2], lead[12];
  wchar16 uni_def;
  DWORD cp;
  wchar16 name[260];
};
static WINAPI BOOL GetCPInfoExW(DWORD cp, DWORD fl, struct cpinfoex* i) {
  static const char nm[] = "65001 (UTF-8)";
  int k;
  (void)fl;
  if (!i) return 0;
  memset(i, 0, sizeof(*i));
  i->max_char = (cp == 65001 || cp == 0 || cp == 3) ? 4 : 1;
  i->def_char[0] = '?';
  i->uni_def = '?';
  i->cp = cp ? cp : 65001;
  for (k = 0; nm[k]; k++) i->name[k] = (wchar16)nm[k];
  return 1;
}
static WINAPI DWORD GetActiveProcessorGroupCount(void) { return 1; }
static WINAPI DWORD GetActiveProcessorCount(uint16_t group) {
  typedef void(WINAPI * gsi)(void*);
  uint8_t si[64];
  gsi f = (gsi)builtin_lookup("GetSystemInfo");
  (void)group;
  if (!f) return 1;
  f(si);
  return *(DWORD*)(si + (sizeof(void*) == 8 ? 32 : 20)); /* dwNumberOfProcessors */
}
static WINAPI DWORD GetMaximumProcessorGroupCount(void) { return 1; }
static WINAPI long AppPolicyGetProcessTerminationMethod(HANDLE tok, int* m) {
  (void)tok;
  if (m) *m = 0; /* ExitProcess */
  return 0;
}
static WINAPI HANDLE OpenSemaphoreW(DWORD acc, BOOL inh, const wchar16* name) {
  (void)acc; (void)inh;
  return wnamed_open(name, OBJ_SEM); /* obj.c: tabela de nomes */
}
static WINAPI HANDLE CreateNamedPipeW(const wchar16* n, DWORD om, DWORD pm, DWORD mx, DWORD ob, DWORD ib, DWORD to,
                                      void* sa) {
  (void)n; (void)om; (void)pm; (void)mx; (void)ob; (void)ib; (void)to; (void)sa;
  wset_lasterr(ERROR_NOT_SUPPORTED);
  return (HANDLE)(intptr_t)-1;
}
static WINAPI BOOL ConnectNamedPipe(HANDLE h, void* ov) {
  (void)h;
  (void)ov;
  wset_lasterr(ERROR_NOT_SUPPORTED);
  return 0;
}
static WINAPI BOOL DisconnectNamedPipe(HANDLE h) {
  (void)h;
  return 0;
}
static WINAPI BOOL WaitNamedPipeW(const wchar16* n, DWORD ms) {
  (void)n;
  (void)ms;
  wset_lasterr(ERROR_FILE_NOT_FOUND);
  return 0;
}
static WINAPI BOOL PeekNamedPipe(HANDLE h, void* b, DWORD n, DWORD* rd, DWORD* av, DWORD* left) {
  (void)h; (void)b; (void)n;
  if (rd) *rd = 0;
  if (av) *av = 0;
  if (left) *left = 0;
  wset_lasterr(ERROR_NOT_SUPPORTED);
  return 0;
}
static WINAPI HANDLE FindFirstChangeNotificationW(const wchar16* p, BOOL sub, DWORD fl) {
  (void)p; (void)sub; (void)fl;
  wset_lasterr(ERROR_NOT_SUPPORTED);
  return (HANDLE)(intptr_t)-1;
}
static WINAPI BOOL FindNextChangeNotification(HANDLE h) {
  (void)h;
  return 0;
}
static WINAPI BOOL FindCloseChangeNotification(HANDLE h) {
  (void)h;
  return 1;
}
static WINAPI HANDLE BeginUpdateResourceW(const wchar16* f, BOOL del) {
  (void)f;
  (void)del;
  wset_lasterr(ERROR_NOT_SUPPORTED);
  return 0;
}
static WINAPI BOOL UpdateResourceW(HANDLE h, const void* t, const void* n, uint16_t l, void* d, DWORD sz) {
  (void)h; (void)t; (void)n; (void)l; (void)d; (void)sz;
  return 0;
}
static WINAPI BOOL EndUpdateResourceW(HANDLE h, BOOL discard) {
  (void)h;
  (void)discard;
  return 0;
}
static WINAPI BOOL EnumResourceNamesW(HANDLE m, const void* t, void* fn, intptr_t lp) {
  (void)m; (void)t; (void)fn; (void)lp;
  wset_lasterr(1813); /* ERROR_RESOURCE_TYPE_NOT_FOUND */
  return 0;
}
static WINAPI BOOL EnumResourceLanguagesW(HANDLE m, const void* t, const void* n, void* fn, intptr_t lp) {
  typedef BOOL(WINAPI * cb)(HANDLE, const void*, const void*, uint16_t, intptr_t);
  struct wmod* mod = pe_from_handle(m);
  uint32_t sz = 0;
  if (!mod || !pe_find_resource(mod, (uintptr_t)t, (uintptr_t)n, &sz)) {
    wset_lasterr(1814); /* ERROR_RESOURCE_NAME_NOT_FOUND */
    return 0;
  }
  if (fn) ((cb)fn)(m, t, n, 0x409, lp);
  return 1;
}
static WINAPI void DebugBreak(void) { wsay("DebugBreak ignorado", ""); }
static WINAPI void FreeLibraryAndExitThread(HANDLE m, DWORD code) {
  typedef void(WINAPI * et_fn)(DWORD);
  et_fn et = (et_fn)builtin_lookup("ExitThread");
  (void)m;
  if (et) et(code);
}
static WINAPI long CoSetProxyBlanket(void* p, DWORD a, DWORD b, void* c, DWORD d, DWORD e, void* f, DWORD g) {
  (void)p; (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g;
  return 0;
}


/* ---------- o que o Claude.exe (Chromium) pediu depois do W4 ---------- */
static WINAPI DWORD FormatMessageA(DWORD fl, const void* src, DWORD id, DWORD lang, char* buf, DWORD n, void* args) {
  char txt[64];
  int i = 0, k = 0;
  char num[12];
  DWORD v = id, len;
  const char* pre = "Erro do Windows ";
  (void)src; (void)lang; (void)args;
  wlogx("FormatMessageA do erro ", id);
  for (; pre[k]; k++) txt[i++] = pre[k];
  k = 0;
  do {
    num[k++] = (char)('0' + v % 10);
    v /= 10;
  } while (v);
  while (k) txt[i++] = num[--k];
  txt[i++] = '.';
  txt[i] = 0;
  len = (DWORD)i;
  if (fl & 0x100) { /* FORMAT_MESSAGE_ALLOCATE_BUFFER (LocalFree solta) */
    typedef void*(WINAPI * la_fn)(DWORD, size_t);
    la_fn la = (la_fn)builtin_lookup("LocalAlloc");
    char* out = la ? (char*)la(0, len + 1) : 0;
    if (!out) return 0;
    memcpy(out, txt, len + 1);
    *(char**)buf = out;
    return len;
  }
  if (!buf || len + 1 > n) {
    wset_lasterr(ERROR_INSUFFICIENT_BUFFER);
    return 0;
  }
  memcpy(buf, txt, len + 1);
  return len;
}
static int wname_is(const wchar16* a, const char* b) {
  if (!a) return 0;
  for (; *a && *b; a++, b++) {
    wchar16 x = *a, y = (wchar16)*b;
    if (x >= 'A' && x <= 'Z') x += 32;
    if (y >= 'A' && y <= 'Z') y += 32;
    if (x != y) return 0;
  }
  return !*a && !*b;
}
static WINAPI DWORD LocaleNameToLCID(const wchar16* name, DWORD fl) {
  (void)fl;
  if (!name || !*name || wname_is(name, "en-US") || wname_is(name, "en")) return 0x409;
  if (wname_is(name, "pt-BR")) return 0x416;
  /* "x-none" (cultura neutra do Office) nao e localidade: com 0x409 o Click-to-Run
   * baixava o i641033.cab no lugar do i640.cab */
  if ((name[0] | 32) == 'x' && name[1] == '-') {
    wset_lasterr(87); /* ERROR_INVALID_PARAMETER */
    return 0;
  }
  return 0x409;
}
static WINAPI int LCIDToLocaleName(DWORD lcid, wchar16* out, int n, DWORD fl) {
  static const wchar16 en[] = {'e', 'n', '-', 'U', 'S', 0};
  static const wchar16 pt[] = {'p', 't', '-', 'B', 'R', 0};
  const wchar16* s = lcid == 0x416 ? pt : en;
  (void)fl;
  if (!out || n <= 0) return 6;
  if (n < 6) {
    wset_lasterr(ERROR_INSUFFICIENT_BUFFER);
    return 0;
  }
  memcpy(out, s, 12);
  return 6;
}
static WINAPI BOOL IsValidLocaleName(const wchar16* name) {
  return wname_is(name, "en-US") || wname_is(name, "en") || wname_is(name, "pt-BR") || (name && !*name);
}
typedef BOOL(WINAPI* locenum_fn)(wchar16*, DWORD, intptr_t);
static WINAPI BOOL EnumSystemLocalesEx(locenum_fn fn, DWORD fl, intptr_t lp, void* res) {
  wchar16 en[] = {'e', 'n', '-', 'U', 'S', 0};
  (void)fl;
  (void)res;
  if (fn) fn(en, 2 /* LOCALE_SPECIFICDATA */, lp);
  return 1;
}
/* uma thread por item (o pool do Windows reaproveita threads; o efeito e o mesmo) */
static WINAPI BOOL QueueUserWorkItem(void* fn, void* ctx, DWORD fl) {
  typedef HANDLE(WINAPI * ct_fn)(void*, size_t, void*, void*, DWORD, DWORD*);
  typedef BOOL(WINAPI * ch_fn)(HANDLE);
  ct_fn ct = (ct_fn)builtin_lookup("CreateThread");
  ch_fn ch = (ch_fn)builtin_lookup("CloseHandle");
  HANDLE h;
  (void)fl;
  if (!ct || !fn) return 0;
  h = ct(0, 0, fn, ctx, 0, 0);
  if (!h) return 0;
  if (ch) ch(h);
  return 1;
}
static WINAPI long NtQueryInformationFile(HANDLE h, void* iosb, void* buf, DWORD len, int cls) {
  (void)h; (void)iosb; (void)buf; (void)len;
  wlogx("NtQueryInformationFile: classe ainda nao suportada ", (uint32_t)cls);
  return (long)0xC0000003; /* STATUS_INVALID_INFO_CLASS */
}
static WINAPI long NtDeviceIoControlFile(HANDLE h, HANDLE ev, void* apc, void* ctx, void* iosb, DWORD code,
                                         void* in, DWORD nin, void* out, DWORD nout) {
  (void)h; (void)ev; (void)apc; (void)ctx; (void)iosb; (void)in; (void)nin; (void)out; (void)nout;
  { static int n_; if (wine_debug >= 2 && n_ < 12) { n_++; wlogx("NtDeviceIoControlFile (nao suportado), codigo ", code); wlogx("  handle ", (uint64_t)(uintptr_t)h); } }
  return (long)0xC00000BB; /* STATUS_NOT_SUPPORTED */
}

static WINAPI long LoadRegTypeLib(const void* guid, uint16_t maj, uint16_t min, DWORD lcid, void** out);
static WINAPI long LoadTypeLib(const wchar16* file, void** out);
static WINAPI long LoadTypeLibEx(const wchar16* file, int kind, void** out);
static WINAPI long RegisterTypeLib(void* tl, const wchar16* path, const wchar16* help);
#define S(n) {#n, (void*)n}
const struct wine_sym uimisc_syms[] = {
    S(LoadRegTypeLib), S(LoadTypeLib), S(LoadTypeLibEx), S(RegisterTypeLib),
    S(FormatMessageA), S(LocaleNameToLCID), S(LCIDToLocaleName), S(IsValidLocaleName),
    S(EnumSystemLocalesEx), S(NtDeviceIoControlFile), S(NtQueryInformationFile), S(QueueUserWorkItem),
    S(RegisterWindowMessageW), S(RegisterWindowMessageA), S(RegisterClipboardFormatW), S(SetPropW), S(GetPropW),
    S(RemovePropW), S(SetWindowSubclass), S(RemoveWindowSubclass), S(GetWindowSubclass), S(DefSubclassProc),
    S(CreateMenu), S(CreatePopupMenu), S(DestroyMenu), S(AppendMenuW), S(InsertMenuW), S(InsertMenuItemW),
    S(SetMenuItemInfoW), S(GetMenuItemInfoW), S(DeleteMenu), S(RemoveMenu), S(CheckMenuItem), S(EnableMenuItem),
    S(CheckMenuRadioItem), S(GetMenuItemCount), S(GetMenuItemID), S(GetSubMenu), S(GetMenuState),
    S(GetMenuStringW), S(SetMenuInfo), S(GetMenuInfo), S(SetMenuDefaultItem), S(ModifyMenuW), S(LoadMenuW),
    S(LoadMenuIndirectW), S(GetMenu), S(SetMenu), S(DrawMenuBar), S(GetSystemMenu), S(TrackPopupMenu),
    S(TrackPopupMenuEx), S(LoadAcceleratorsW), S(TranslateAcceleratorW), S(DestroyAcceleratorTable),
    S(SetWindowsHookExW), S(UnhookWindowsHookEx), S(CallNextHookEx), S(SetWinEventHook), S(UnhookWinEvent),
    S(OpenClipboard), S(CloseClipboard), S(EmptyClipboard), S(SetClipboardData), S(GetClipboardData),
    S(IsClipboardFormatAvailable), S(EnumClipboardFormats), S(GetClipboardSequenceNumber), S(OleSetClipboard),
    S(OleGetClipboard), S(OleFlushClipboard), S(DragAcceptFiles), S(DragQueryFileW), S(DragQueryPoint), S(DragFinish),
    S(RegisterDragDrop), S(RevokeDragDrop), S(ReleaseStgMedium), S(DoDragDrop), S(CoLockObjectExternal), S(SetScrollInfo), S(GetScrollInfo), S(SetScrollPos),
    S(GetScrollPos), S(SetScrollRange), S(GetScrollRange), S(ShowScrollBar), S(EnableScrollBar),
    S(GetScrollBarInfo), S(ScrollWindowEx), S(ScrollWindow), S(GetWindowPlacement), S(SetWindowPlacement),
    S(ChildWindowFromPointEx), S(GetLastActivePopup), S(FlashWindow), S(FlashWindowEx),
    S(keybd_event), S(SendInput), S(GetComboBoxInfo), S(EnumDisplayMonitors), S(MessageBeep), S(Beep),
    S(IsCharAlphaW), S(IsCharAlphaNumericW), S(CreateIconIndirect), S(CreateIcon), S(GetIconInfo),
    S(LoadIconMetric), S(LoadIconWithScaleDown), S(ImageList_Create), S(ImageList_Destroy),
    S(ImageList_ReplaceIcon), S(ImageList_Add), S(ImageList_AddMasked), S(ImageList_Remove),
    S(ImageList_GetImageCount), S(ImageList_SetImageCount), S(ImageList_GetIconSize), S(ImageList_SetIconSize),
    S(ImageList_Draw), S(ImageList_DrawEx), S(ImageList_Read), S(ImageList_ReadEx), S(ImageList_Write),
    S(ImageList_GetImageInfo), {"ImageList_Copy", (void*)ImageList_Copy_ok}, S(ImageList_Replace),
    S(ImageList_SetOverlayImage), S(ImageList_GetBkColor), S(ImageList_SetBkColor), S(ImageList_GetIcon), S(ImageList_Duplicate),
    S(CreateStatusWindowW), S(GetOpenFileNameW), S(GetSaveFileNameW), S(ChooseFontW),
    S(ChooseColorW), S(CommDlgExtendedError), S(OpenThemeData), S(CloseThemeData), S(IsThemeActive),
    S(IsAppThemed), S(SetWindowTheme), S(GetThemePartSize), S(DrawThemeBackground), S(EnableThemeDialogTexture),
    S(GetThemeColor), S(GetThemeFont), S(GetThemeInt), S(GetThemeMargins), S(GetThemeBackgroundContentRect),
    S(DrawThemeText), S(DrawThemeParentBackground), S(IsThemeBackgroundPartiallyTransparent), S(IsThemePartDefined),
    S(GetThemeAppProperties), S(GetThemeSysColor),
    S(BufferedPaintInit), S(BufferedPaintUnInit), S(BeginBufferedPaint), S(EndBufferedPaint), S(BufferedPaintSetAlpha),
    S(BufferedPaintClear), S(GetBufferedPaintBits), S(GetBufferedPaintDC), S(GetBufferedPaintTargetDC),
    S(Shell_NotifyIconW), S(SHAddToRecentDocs), S(SHGetFolderLocation),
    S(SHGetStockIconInfo), S(SHRestricted),S(StrCmpLogicalW), S(QISearch), S(GetMapMode),
    S(SetMapMode), S(DPtoLP), S(LPtoDP), S(ExcludeClipRect), S(IntersectClipRect), S(GradientFill),
    S(GdipAddPathArc), S(GdipAddPathLine), S(GdipBitmapGetPixel), S(GdipBitmapSetPixel), S(GdipCloneBrush),
    S(GdipClosePathFigure), S(GdipCreateBitmapFromFile), S(GdipCreateBitmapFromHBITMAP), S(GdipCreateFromHDC),
    {"GdiplusStartup", (void*)GdiplusStartup_}, S(CreateStreamOnHGlobal), S(GdipCreateBitmapFromStream),
    S(GdipCreateHBITMAPFromBitmap), S(GdipCloneImage), S(GdipDisposeImage), S(GdipGetImageWidth), S(GdipGetImageHeight),
    S(GdipGetImagePixelFormat),
    S(GdipCreatePath), S(GdipCreatePen1), S(GdipCreateSolidFill), S(GdipDeleteBrush), S(GdipDeleteGraphics),
    S(GdipDeletePath), S(GdipDeletePen), S(GdipDrawEllipse), S(GdipDrawLine), S(GdipDrawLineI), S(GdipDrawPath),
    S(GdipDrawRectangle), S(GdipFillEllipse), S(GdipFillPath), S(GdipFillPolygon), S(GdipFillRectangle),
    S(GdipSetPenEndCap), S(GdipSetPenLineJoin), S(GdipSetPenStartCap), S(GdipSetSmoothingMode),
    S(GdipFillRectangleI), S(GdipSetSolidFillColor), S(GdipDrawString), S(GdipDeleteFont),
    S(GdipSetStringFormatFlags), S(GdipSetStringFormatLineAlign), S(GdipSetStringFormatTrimming),
    S(GdipDeleteStringFormat), S(GdipSetCompositingMode), S(GdipSetCompositingQuality), S(GdipSetPageUnit),
    S(GdipSetTextRenderingHint), S(GdipSaveImageToFile), S(GdipMeasureString), S(GdipCreateFontFromLogfontA),
    S(GdipCreateFontFromLogfontW), S(GdipStringFormatGetGenericDefault), S(GdipCloneStringFormat),
    S(GdipCreateStringFormat), S(GdipCreatePen2), S(GdipGetImageGraphicsContext), S(GdipCreateBitmapFromScan0),
    S(GdipGetImageEncodersSize), S(GdipGetImageEncoders), S(SHGetValueW), S(SHGetValueA), S(MulDiv),
    S(GlobalSize), S(GetCompressedFileSizeW), S(GetPhysicallyInstalledSystemMemory), S(GetCPInfoExW),
    S(GetActiveProcessorGroupCount), S(GetActiveProcessorCount), S(GetMaximumProcessorGroupCount),
    S(AppPolicyGetProcessTerminationMethod), S(OpenSemaphoreW), S(CreateNamedPipeW), S(ConnectNamedPipe),
    S(DisconnectNamedPipe), S(WaitNamedPipeW), S(PeekNamedPipe), S(FindFirstChangeNotificationW),
    S(FindNextChangeNotification), S(FindCloseChangeNotification), S(BeginUpdateResourceW), S(UpdateResourceW),
    S(EndUpdateResourceW), S(EnumResourceNamesW), S(EnumResourceLanguagesW), S(DebugBreak),
    S(FreeLibraryAndExitThread), S(CoSetProxyBlanket), {0, 0}};


/* ---------- uxtheme por ordinal: modo escuro (sem nome publico) ----------
 * 104 RefreshImmersiveColorPolicyState, 132 ShouldAppsUseDarkMode,
 * 133 AllowDarkModeForWindow, 135 SetPreferredAppMode, 136 FlushMenuThemes,
 * 137 IsDarkModeAllowedForWindow, 138 ShouldSystemUseDarkMode,
 * 139 IsDarkModeAllowedForApp. O SODOS desenha claro: tudo "nao". */
static WINAPI void ux_void(void) {}
static WINAPI BOOL ux_false(void) { return 0; }
static WINAPI BOOL ux_allow_dark(HANDLE w, BOOL on) {
  (void)w;
  (void)on;
  return 0;
}
static WINAPI int ux_preferred_mode(int mode) {
  (void)mode;
  return 0; /* modo anterior: Default */
}

/* ---------- oleaut32: bibliotecas de tipos nao registradas ---------- */
#define TYPE_E_LIBNOTREGISTERED ((long)0x8002801D)
static WINAPI long LoadRegTypeLib(const void* guid, uint16_t maj, uint16_t min, DWORD lcid, void** out) {
  (void)guid; (void)maj; (void)min; (void)lcid;
  if (out) *out = 0;
  return TYPE_E_LIBNOTREGISTERED;
}
static WINAPI long LoadTypeLib(const wchar16* file, void** out) {
  (void)file;
  if (out) *out = 0;
  return TYPE_E_LIBNOTREGISTERED;
}
static WINAPI long LoadTypeLibEx(const wchar16* file, int kind, void** out) {
  (void)kind;
  return LoadTypeLib(file, out);
}
static WINAPI long RegisterTypeLib(void* tl, const wchar16* path, const wchar16* help) {
  (void)tl; (void)path; (void)help;
  return 0;
}

/* ordinais: comctl32 e shell32 */
void* uimisc_ordinal(const char* dll, unsigned ord) {
  if (strncmp(dll, "comctl32", 8) == 0) switch (ord) {
      case 380: return (void*)LoadIconMetric;
      case 381: return (void*)LoadIconWithScaleDown;
      case 410: return (void*)SetWindowSubclass;
      case 411: return (void*)GetWindowSubclass;
      case 412: return (void*)RemoveWindowSubclass;
      case 413: return (void*)DefSubclassProc;
      case 17: return 0; /* InitCommonControls: ja por nome */
    }
  if (strncmp(dll, "shell32", 7) == 0 && ord == 100) return (void*)SHRestricted;
  if (strncmp(dll, "uxtheme", 7) == 0) switch (ord) {
      case 104: case 136: return (void*)ux_void;
      case 132: case 137: case 138: case 139: return (void*)ux_false;
      case 133: return (void*)ux_allow_dark;
      case 135: return (void*)ux_preferred_mode;
    }
  if (strncmp(dll, "oleaut32", 8) == 0) switch (ord) {
      case 161: return (void*)LoadTypeLib;
      case 162: return (void*)LoadRegTypeLib;
      case 163: return (void*)RegisterTypeLib;
      case 183: return (void*)LoadTypeLibEx;
    }
  if (strncmp(dll, "shlwapi", 7) == 0 && ord == 219) return (void*)QISearch;
  return 0;
}
