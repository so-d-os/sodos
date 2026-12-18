/*
 * mshtml.c - o "Internet Explorer" que os programas Windows embutem:
 * CoCreateInstance(CLSID_WebBrowser), como o wxWebView do wxWidgets (paginas
 * de propriedades do FlameRobin). Antes: "Failed to initialize IE,
 * CoCreateInstance returned an error" e o programa fechava.
 *
 * O HTML e montado e desenhado pelo navegador do SODOS: html.c (layout numa
 * grade de caracteres, tabelas, CSS), url.c e docview.c (desenho), os mesmos
 * fontes do BROWSER.EXE em c_compiler/browser, compilados aqui (Makefile,
 * br_*.o). O que melhorar no navegador aparece aqui; aqui so ha o desenho com
 * o GDI e o COM.
 *
 * Objeto WebBrowser:
 *   IWebBrowser2 e o IDispatch dele (Navigate, LocationURL, Busy, Offline...);
 *   IOleObject, IOleInPlaceObject, IOleInPlaceActiveObject, IViewObject2: o
 *     wxActiveXContainer cria a janela no DoVerb e pinta pelo Draw;
 *   IProvideClassInfo + um ITypeInfo minimo: o container procura ali a
 *     interface de eventos e liga no IConnectionPointContainer;
 *   eventos DWebBrowserEvents2: BeforeNavigate2 (cancelavel: o FlameRobin
 *     cancela e trata os links fr://), NavigateComplete2, DocumentComplete,
 *     TitleChange.
 * Documento: IHTMLDocument2 (write, close, title). Paginas: about:blank,
 * file:///... e caminhos do disco (o FlameRobin grava a pagina num arquivo
 * temporario e chama LoadURL), ou o HTML do write (SetPage).
 *
 * x64 e WINE32 (o WebBrowser do WPF no ZLauncher). Nada de static com estado: o WINE.DLL e
 * compartilhado pelos processos. Por isso o html.c usa o wbr_malloc daqui
 * (heap do processo) e nao o malloc da libc, que guarda as listas livres
 * num static.
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"
#include "../../c_compiler/browser/docview.h"

/* ---------- memoria do html.c (Makefile: -Dmalloc=wbr_malloc ...) ---------- */
void* wbr_malloc(size_t n) {
  uint8_t* raw;
  uint8_t* p;
  if (n == 0) n = 1;
  if (n > 0x7FFFFFF0u) return 0;
  raw = (uint8_t*)k_malloc((unsigned)n + 32u);
  if (!raw) return 0;
  p = (uint8_t*)(((uintptr_t)raw + 16u + 15u) & ~(uintptr_t)15u);
  ((void**)p)[-1] = raw;
  ((size_t*)p)[-2] = n;
  return p;
}
void wbr_free(void* p) {
  if (p) k_free(((void**)p)[-1]);
}
void* wbr_calloc(size_t n, size_t sz) {
  void* p;
  if (sz && n > 0x7FFFFFF0u / sz) return 0;
  p = wbr_malloc(n * sz);
  if (p) memset(p, 0, n * sz);
  return p;
}
void* wbr_realloc(void* p, size_t n) {
  void* q;
  size_t old;
  if (!p) return wbr_malloc(n);
  if (!n) {
    wbr_free(p);
    return 0;
  }
  old = ((size_t*)p)[-2];
  if (n <= old) return p;
  q = wbr_malloc(n);
  if (!q) return 0;
  memcpy(q, p, old);
  wbr_free(p);
  return q;
}
/* main.c do navegador: tamanho de figura ja vista. Aqui nunca. */
int img_hint(const char* url, int* w, int* h) {
  (void)url;
  *w = *h = 0;
  return 0;
}


#define S_OK_ 0
#define S_FALSE_ 1
#define E_NOTIMPL_ ((long)0x80004001)
#define E_NOINTERFACE_ ((long)0x80004002)
#define E_POINTER_ ((long)0x80004003)
#define E_FAIL_ ((long)0x80004005)
#define E_INVALIDARG_ ((long)0x80070057)
#define DISP_E_MEMBERNOTFOUND_ ((long)0x80020003)
#define DISP_E_UNKNOWNNAME_ ((long)0x80020006)
#define CONNECT_E_NOCONNECTION_ ((long)0x80040200)

#define VT_EMPTY 0
#define VT_I4 3
#define VT_BSTR 8
#define VT_DISPATCH 9
#define VT_BOOL 11
#define VT_VARIANT 12
#define VT_BYREF 0x4000
#define VB_TRUE ((int16_t)-1)

#define DISPID_TITLECHANGE 113
#define DISPID_BEFORENAVIGATE2 250
#define DISPID_NAVIGATECOMPLETE2 252
#define DISPID_DOCUMENTCOMPLETE 259

#define SBW 12   /* barra de rolagem */
#define MARGIN 6 /* da borda ate a coluna 0 */

struct var { /* VARIANT: 24 bytes no x64, 16 no x86 (u em +8 nos dois) */
  uint16_t vt, r1, r2, r3;
  union {
    int32_t l;
    int16_t b;
    void* p;
    wchar16* bstr;
    struct var* pv;
    int16_t* pb;
  } u;
  void* pad;
};
struct dispparams {
  struct var* arg;
  int32_t* named;
  uint32_t nargs, nnamed;
};
struct ie_rect {
  int32_t l, t, r, b;
};
struct ie_size {
  int32_t cx, cy;
};
struct ie_paint { /* PAINTSTRUCT */
  HANDLE dc;
  BOOL erase;
  struct ie_rect rc;
  BOOL restore, incupdate;
  uint8_t reserved[32];
};
struct ie_wndclass { /* WNDCLASSW */
  uint32_t style;
  void* proc;
  int32_t cls_extra, wnd_extra;
  HANDLE inst, icon, cursor, bg;
  const wchar16* menu;
  const wchar16* name;
};

/* tamanhos do Windows nos dois builds */
_Static_assert(sizeof(struct var) == (sizeof(void*) == 8 ? 24 : 16), "VARIANT");
_Static_assert(sizeof(struct ie_paint) == (sizeof(void*) == 8 ? 72 : 64), "PAINTSTRUCT");
_Static_assert(sizeof(struct ie_wndclass) == (sizeof(void*) == 8 ? 72 : 40), "WNDCLASSW");
_Static_assert(sizeof(struct dispparams) == (sizeof(void*) == 8 ? 24 : 16), "DISPPARAMS");

typedef intptr_t(WINAPI* wndproc_fn)(HANDLE, unsigned, uintptr_t, intptr_t);

/* funcoes do user32/gdi32/oleaut32 do proprio WINE, resolvidas uma vez por objeto */
struct ie_api {
  HANDLE(WINAPI* CreateWindowExW)(DWORD, const wchar16*, const wchar16*, DWORD, int, int, int, int, HANDLE,
                                  HANDLE, HANDLE, void*);
  intptr_t(WINAPI* DefWindowProcW)(HANDLE, unsigned, uintptr_t, intptr_t);
  uint16_t(WINAPI* RegisterClassW)(const struct ie_wndclass*);
  BOOL(WINAPI* GetClientRect)(HANDLE, struct ie_rect*);
  BOOL(WINAPI* InvalidateRect)(HANDLE, const struct ie_rect*, BOOL);
  BOOL(WINAPI* MoveWindow)(HANDLE, int, int, int, int, BOOL);
  BOOL(WINAPI* ShowWindow)(HANDLE, int);
  HANDLE(WINAPI* BeginPaint)(HANDLE, struct ie_paint*);
  BOOL(WINAPI* EndPaint)(HANDLE, const struct ie_paint*);
  HANDLE(WINAPI* GetDC)(HANDLE);
  int(WINAPI* ReleaseDC)(HANDLE, HANDLE);
  intptr_t(WINAPI* SetWindowLongPtrW)(HANDLE, int, intptr_t);
  intptr_t(WINAPI* GetWindowLongPtrW)(HANDLE, int);
  BOOL(WINAPI* IsWindow)(HANDLE);
  HANDLE(WINAPI* SetFocus)(HANDLE);
  HANDLE(WINAPI* SetCapture)(HANDLE);
  BOOL(WINAPI* ReleaseCapture)(void);
  HANDLE(WINAPI* LoadCursorW)(HANDLE, const wchar16*);
  HANDLE(WINAPI* SetCursor)(HANDLE);
  HANDLE(WINAPI* CreateFontW)(int, int, int, int, int, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD,
                              const wchar16*);
  HANDLE(WINAPI* SelectObject)(HANDLE, HANDLE);
  BOOL(WINAPI* DeleteObject)(HANDLE);
  DWORD(WINAPI* SetTextColor)(HANDLE, DWORD);
  int(WINAPI* SetBkMode)(HANDLE, int);
  BOOL(WINAPI* TextOutW)(HANDLE, int, int, const wchar16*, int);
  BOOL(WINAPI* GetTextExtentPoint32W)(HANDLE, const wchar16*, int, struct ie_size*);
  HANDLE(WINAPI* CreateSolidBrush)(DWORD);
  int(WINAPI* FillRect)(HANDLE, const struct ie_rect*, HANDLE);
  wchar16*(WINAPI* SysAllocString)(const wchar16*);
  void(WINAPI* SysFreeString)(wchar16*);
};

struct ie;
struct ie_doc { /* IHTMLDocument2 */
  const void* vt;
  struct ie* ie;
};
struct ie_cp { /* IConnectionPoint de DWebBrowserEvents2 */
  const void* vt;
  struct ie* ie;
};

struct ie {
  const void* vt_wb;   /* IWebBrowser2 (e IDispatch, IUnknown) */
  const void* vt_oo;   /* IOleObject */
  const void* vt_ipo;  /* IOleInPlaceObject (e IOleWindow) */
  const void* vt_ipao; /* IOleInPlaceActiveObject */
  const void* vt_vo;   /* IViewObject2 */
  const void* vt_pci;  /* IProvideClassInfo */
  const void* vt_cpc;  /* IConnectionPointContainer */
  const void* vt_oct;  /* IOleCommandTarget: o WebBrowser do WPF manda OLECMDID_STOP antes de navegar */
  struct ie_doc doc;
  struct ie_doc doc_psi; /* IPersistStreamInit do documento (NavigateToString do WPF) */
  struct ie_cp cp;
  volatile long refs;
  struct ie_api a;
  void* site;  /* IOleClientSite do container */
  void* sink;  /* IDispatch dos eventos */
  HANDLE hwnd;
  struct ie_size extent;
  int16_t offline, silent, reg_browser, reg_drop;
  /* pagina */
  char url[URL_MAX];
  char base[URL_MAX];
  char* html;
  int html_len, html_cap;
  int writing; /* write() depois do close() comeca outro documento */
  doc_t d;
  int laid, lay_cols, dirty;
  int scroll;
  int drag, drag_dy; /* arrastando o polegar da barra */
  int cw, ch;        /* celula da grade */
  HANDLE font, font_bold;
  int16_t wid[2][256]; /* largura de cada caractere (normal, negrito); 0 = nao medido */
};

/* GUIDs (Data1..3 little-endian) */
#define GUIDB(d1, d2, d3, a, b, c, d, e, f, g, h)                                                             \
  {(d1) & 255, ((d1) >> 8) & 255, ((d1) >> 16) & 255, ((unsigned)(d1) >> 24) & 255, (d2) & 255, ((d2) >> 8) & 255, \
   (d3) & 255, ((d3) >> 8) & 255, a, b, c, d, e, f, g, h}
#define OLEGUID(d1) GUIDB(d1, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46)
static const uint8_t clsid_webbrowser[16] = GUIDB(0x8856f961, 0x340a, 0x11d0, 0xa9, 0x6b, 0x00, 0xc0, 0x4f, 0xd7, 0x05, 0xa2);
static const uint8_t iid_null[16] = {0};
static const uint8_t iid_unknown[16] = OLEGUID(0x00000000);
static const uint8_t iid_dispatch[16] = OLEGUID(0x00020400);
static const uint8_t iid_typeinfo[16] = OLEGUID(0x00020401);
static const uint8_t iid_oleobject[16] = OLEGUID(0x00000112);
static const uint8_t iid_olewindow[16] = OLEGUID(0x00000114);
static const uint8_t iid_ipo[16] = OLEGUID(0x00000113);
static const uint8_t iid_ipao[16] = OLEGUID(0x00000117);
static const uint8_t iid_viewobject[16] = OLEGUID(0x0000010d);
static const uint8_t iid_viewobject2[16] = OLEGUID(0x00000127);
static const uint8_t iid_wb[16] = GUIDB(0xeab22ac1, 0x30c1, 0x11cf, 0xa7, 0xeb, 0x00, 0x00, 0xc0, 0x5b, 0xae, 0x0b);
static const uint8_t iid_wbapp[16] = OLEGUID(0x0002df05);
static const uint8_t iid_wb2[16] = GUIDB(0xd30c1661, 0xcdaf, 0x11d0, 0x8a, 0x3e, 0x00, 0xc0, 0x4f, 0xc9, 0xe2, 0x6e);
static const uint8_t iid_pci[16] = GUIDB(0xb196b283, 0xbab4, 0x101a, 0xb6, 0x9c, 0x00, 0xaa, 0x00, 0x34, 0x1d, 0x07);
static const uint8_t iid_cpc[16] = GUIDB(0xb196b284, 0xbab4, 0x101a, 0xb6, 0x9c, 0x00, 0xaa, 0x00, 0x34, 0x1d, 0x07);
static const uint8_t iid_psi[16] = GUIDB(0x7fd52380, 0x4e07, 0x101b, 0xae, 0x2d, 0x08, 0x00, 0x2b, 0x2e, 0xc7, 0x13);
static const uint8_t iid_persist[16] = OLEGUID(0x0000010c);
static const uint8_t iid_oct[16] = GUIDB(0xb722bccb, 0x4e68, 0x101b, 0xa2, 0xbc, 0x00, 0xaa, 0x00, 0x40, 0x47, 0x70);
static const uint8_t iid_cp[16] = GUIDB(0xb196b286, 0xbab4, 0x101a, 0xb6, 0x9c, 0x00, 0xaa, 0x00, 0x34, 0x1d, 0x07);
static const uint8_t diid_events2[16] = GUIDB(0x34a715a0, 0x6587, 0x11d0, 0x92, 0x4a, 0x00, 0x20, 0xaf, 0xc7, 0xac, 0x4d);
static const uint8_t iid_htmldoc[16] = GUIDB(0x626FC520, 0xA41E, 0x11CF, 0xA7, 0x31, 0x00, 0xA0, 0xC9, 0x08, 0x26, 0x37);
static const uint8_t iid_htmldoc2[16] = GUIDB(0x332C4425, 0x26CB, 0x11D0, 0xB4, 0x83, 0x00, 0xC0, 0x4F, 0xD9, 0x01, 0x19);

static int geq(const void* a, const uint8_t* b) { return a && memcmp(a, b, 16) == 0; }

/* IUnknown comum: cada interface e um ponteiro de vtable dentro do struct ie */
#define IE_OF(p, field) ((struct ie*)((uint8_t*)(p) - __builtin_offsetof(struct ie, field)))

static void ie_free(struct ie* o);
static DWORD ie_addref(struct ie* o) { return (DWORD)__sync_add_and_fetch(&o->refs, 1); }
static DWORD ie_release(struct ie* o) {
  long r = __sync_sub_and_fetch(&o->refs, 1);
  if (r == 0) ie_free(o);
  return (DWORD)r;
}
static long ie_qi(struct ie* o, const void* iid, void** out) {
  if (!out) return E_POINTER_;
  if (geq(iid, iid_unknown) || geq(iid, iid_dispatch) || geq(iid, iid_wb) || geq(iid, iid_wbapp) ||
      geq(iid, iid_wb2))
    *out = &o->vt_wb;
  else if (geq(iid, iid_oleobject))
    *out = &o->vt_oo;
  else if (geq(iid, iid_olewindow) || geq(iid, iid_ipo))
    *out = &o->vt_ipo;
  else if (geq(iid, iid_ipao))
    *out = &o->vt_ipao;
  else if (geq(iid, iid_viewobject) || geq(iid, iid_viewobject2))
    *out = &o->vt_vo;
  else if (geq(iid, iid_pci))
    *out = &o->vt_pci;
  else if (geq(iid, iid_cpc))
    *out = &o->vt_cpc;
  else if (geq(iid, iid_oct))
    *out = &o->vt_oct;
  else {
    *out = 0;
    if (wine_debug) wlogx("IE: interface ausente, Data1 ", iid ? *(const DWORD*)iid : 0);
    return E_NOINTERFACE_;
  }
  ie_addref(o);
  return S_OK_;
}
static void com_release(void* unk) {
  typedef DWORD(WINAPI * rel_fn)(void*);
  if (unk) ((rel_fn)(*(void***)unk)[2])(unk);
}
static void com_addref(void* unk) {
  typedef DWORD(WINAPI * ar_fn)(void*);
  if (unk) ((ar_fn)(*(void***)unk)[1])(unk);
}

static WINAPI long ie_notimpl(void) { return E_NOTIMPL_; }
static WINAPI long ie_ok(void) { return S_OK_; }
/* Metodo que falta numa vtable: NIn (E_NOTIMPL) e OKn (S_OK), n = palavras de
 * 4 bytes na pilha, o this incluido (VARIANT por valor = 4). No x86 o metodo
 * e stdcall e quem e chamado tira os argumentos: com o tamanho errado a pilha
 * de quem chamou fica torta. No x64 quem chama limpa: todos sao um so. */
#ifdef __i386__
#define IE_STUB(n)                                                                                \
  struct ie_w##n {                                                                                \
    uint32_t w[n - 1];                                                                            \
  };                                                                                              \
  static WINAPI long ie_ni##n(void* t, struct ie_w##n a) { (void)t; (void)a; return E_NOTIMPL_; } \
  static WINAPI long ie_ok##n(void* t, struct ie_w##n a) { (void)t; (void)a; return S_OK_; }
static WINAPI long ie_ni1(void* t) { (void)t; return E_NOTIMPL_; }
static WINAPI long ie_ok1(void* t) { (void)t; return S_OK_; }
IE_STUB(2)
IE_STUB(3)
IE_STUB(4)
IE_STUB(5)
IE_STUB(6)
IE_STUB(7)
IE_STUB(8)
IE_STUB(9)
IE_STUB(15)
#define NIN(n) ((void*)ie_ni##n)
#define OKN(n) ((void*)ie_ok##n)
#else
#define NIN(n) ((void*)ie_notimpl)
#define OKN(n) ((void*)ie_ok)
#endif

/* ---------- texto e BSTR ---------- */
static wchar16* bstr_utf8(struct ie* o, const char* s) {
  wchar16 tmp[URL_MAX + 1];
  int n = wutf8_to_16(s ? s : "", -1, tmp, URL_MAX);
  if (n < 0) n = 0;
  if (n > URL_MAX) n = URL_MAX;
  tmp[n] = 0;
  return o->a.SysAllocString(tmp);
}
static void utf8_of(const wchar16* s, char* out, int max) {
  int n = s ? wutf16_to_8(s, -1, out, max - 1) : 0;
  if (n < 0) n = 0;
  if (n > max - 1) n = max - 1;
  out[n] = 0;
}
/* CP437 (o texto do html.c com cp437=1) -> Unicode */
static const uint16_t cp437_hi[128] = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC,
    0x00C4, 0x00C5, 0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9, 0x00FF, 0x00D6, 0x00DC, 0x00A2,
    0x00A3, 0x00A5, 0x20A7, 0x0192, 0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA, 0x00BF, 0x2310,
    0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB, 0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556,
    0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510, 0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C,
    0x255E, 0x255F, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567, 0x2568, 0x2564, 0x2565, 0x2559,
    0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580, 0x03B1, 0x00DF,
    0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4, 0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,
    0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248, 0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2,
    0x25A0, 0x00A0};
static wchar16 cp437_w(unsigned char c) { return c < 128 ? c : cp437_hi[c - 128]; }
static wchar16* bstr_cp437(struct ie* o, const char* s) {
  wchar16 tmp[256];
  int i;
  for (i = 0; s[i] && i < 255; i++) tmp[i] = cp437_w((unsigned char)s[i]);
  tmp[i] = 0;
  return o->a.SysAllocString(tmp);
}

/* ---------- eventos (DWebBrowserEvents2) ---------- */
static void fire(struct ie* o, int dispid, struct var* args, int n) {
  typedef long(WINAPI * invoke_fn)(void*, int32_t, const void*, DWORD, uint16_t, struct dispparams*, struct var*,
                                   void*, unsigned*);
  struct dispparams dp;
  void* s = o->sink;
  if (wine_debug) wlogx(s ? "IE: evento " : "IE: evento sem ninguem ligado ", (uint64_t)dispid);
  if (!s) return;
  dp.arg = args;
  dp.named = 0;
  dp.nargs = (uint32_t)n;
  dp.nnamed = 0;
  com_addref(s);
  ((invoke_fn)(*(void***)s)[6])(s, dispid, iid_null, 0, 1 /* DISPATCH_METHOD */, &dp, 0, 0, 0);
  com_release(s);
}
/* o wxActiveXEvents devolve nos argumentos lidos uma copia nova (VT_BSTR) */
static void free_args(struct ie* o, struct var* a, int n) {
  int i;
  for (i = 0; i < n; i++)
    if (a[i].vt == VT_BSTR && a[i].u.bstr) o->a.SysFreeString(a[i].u.bstr);
}
static void byref(struct var* a, struct var* target) {
  memset(a, 0, sizeof(*a));
  a->vt = VT_BYREF | VT_VARIANT;
  a->u.pv = target;
}
/* 1 = o programa cancelou */
static int fire_before(struct ie* o, const char* url) {
  struct var a[7], vurl, vflags, vtarget, vpost, vhead;
  int16_t cancel = 0;
  memset(&vurl, 0, sizeof(vurl));
  memset(&vflags, 0, sizeof(vflags));
  memset(&vtarget, 0, sizeof(vtarget));
  memset(&vpost, 0, sizeof(vpost));
  memset(&vhead, 0, sizeof(vhead));
  vurl.vt = VT_BSTR;
  vurl.u.bstr = bstr_utf8(o, url);
  vflags.vt = VT_I4;
  vtarget.vt = VT_BSTR;
  vtarget.u.bstr = bstr_utf8(o, "");
  vhead.vt = VT_BSTR;
  vhead.u.bstr = bstr_utf8(o, "");
  memset(a, 0, sizeof(a));
  a[6].vt = VT_DISPATCH;
  a[6].u.p = &o->vt_wb;
  byref(&a[5], &vurl);
  byref(&a[4], &vflags);
  byref(&a[3], &vtarget);
  byref(&a[2], &vpost);
  byref(&a[1], &vhead);
  a[0].vt = VT_BYREF | VT_BOOL;
  a[0].u.pb = &cancel;
  fire(o, DISPID_BEFORENAVIGATE2, a, 7);
  free_args(o, a, 7);
  o->a.SysFreeString(vurl.u.bstr);
  o->a.SysFreeString(vtarget.u.bstr);
  o->a.SysFreeString(vhead.u.bstr);
  return cancel != 0;
}
static void fire_url(struct ie* o, int dispid) {
  struct var a[2], vurl;
  memset(&vurl, 0, sizeof(vurl));
  vurl.vt = VT_BSTR;
  vurl.u.bstr = bstr_utf8(o, o->url);
  memset(a, 0, sizeof(a));
  a[1].vt = VT_DISPATCH;
  a[1].u.p = &o->vt_wb;
  byref(&a[0], &vurl);
  fire(o, dispid, a, 2);
  free_args(o, a, 2);
  o->a.SysFreeString(vurl.u.bstr);
}
static void fire_title(struct ie* o) {
  struct var a[1];
  memset(a, 0, sizeof(a));
  a[0].vt = VT_BSTR;
  a[0].u.bstr = bstr_cp437(o, o->d.title);
  fire(o, DISPID_TITLECHANGE, a, 1);
  free_args(o, a, 1);
}

/* ---------- pagina ---------- */
static void html_set(struct ie* o, const char* s, int n) {
  if (n + 1 > o->html_cap) {
    int cap = n + 1 + 4096;
    char* p = (char*)k_malloc((unsigned)cap);
    if (!p) return;
    if (o->html) k_free(o->html);
    o->html = p;
    o->html_cap = cap;
  }
  if (n) memcpy(o->html, s, (size_t)n);
  o->html[n] = 0;
  o->html_len = n;
  o->dirty = 1;
}
static void html_append(struct ie* o, const char* s, int n) {
  if (o->html_len + n + 1 > o->html_cap) {
    int cap = (o->html_len + n + 1) * 2 + 4096;
    char* p = (char*)k_malloc((unsigned)cap);
    if (!p) return;
    if (o->html_len) memcpy(p, o->html, (size_t)o->html_len);
    if (o->html) k_free(o->html);
    o->html = p;
    o->html_cap = cap;
  }
  memcpy(o->html + o->html_len, s, (size_t)n);
  o->html_len += n;
  o->html[o->html_len] = 0;
  o->dirty = 1;
}
static void invalidate(struct ie* o) {
  if (o->hwnd) o->a.InvalidateRect(o->hwnd, 0, 0);
}
static int client_w(struct ie* o) {
  struct ie_rect r;
  if (!o->hwnd || !o->a.GetClientRect(o->hwnd, &r)) return 640;
  return r.r - r.l;
}
static int client_h(struct ie* o) {
  struct ie_rect r;
  if (!o->hwnd || !o->a.GetClientRect(o->hwnd, &r)) return 480;
  return r.b - r.t;
}
/* celula da grade pela fonte da interface: media das letras e algarismos */
static void cell_metrics(struct ie* o, HANDLE dc) {
  static const char sample[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
  wchar16 w[64];
  struct ie_size sz;
  int i, n = (int)sizeof(sample) - 1;
  if (o->cw) return;
  for (i = 0; i < n; i++) w[i] = (wchar16)sample[i];
  o->cw = 7;
  o->ch = 16;
  if (dc && o->a.GetTextExtentPoint32W(dc, w, n, &sz) && sz.cx > 0) {
    o->cw = (sz.cx + n - 1) / n;
    if (sz.cy + 3 > o->ch) o->ch = sz.cy + 3;
  }
  if (o->cw < 5) o->cw = 5;
}
static int layout_cols(struct ie* o) {
  int c = (client_w(o) - SBW - 2 * MARGIN) / (o->cw ? o->cw : 7);
  return c < 20 ? 20 : c;
}
static void relayout(struct ie* o) {
  int cols = layout_cols(o);
  if (o->laid && !o->dirty && cols == o->lay_cols) return;
  if (o->laid) doc_free(&o->d);
  /* cp437 = 1: como o navegador na janela (figuras com caixa reservada) */
  doc_layout(&o->d, o->html ? o->html : "", o->html_len, cols, o->base, 0, 1, 0, 0);
  o->laid = 1;
  o->dirty = 0;
  o->lay_cols = cols;
}
static int max_scroll(struct ie* o) {
  int rows = (client_h(o)) / (o->ch ? o->ch : 16), m;
  if (rows < 1) rows = 1;
  m = o->d.nlines - rows;
  return m > 0 ? m : 0;
}
static void clamp_scroll(struct ie* o) {
  int m = max_scroll(o);
  if (o->scroll > m) o->scroll = m;
  if (o->scroll < 0) o->scroll = 0;
}

/* "file:///D:/x/y.html" ou "D:\x\y.html" -> "D:\x\y.html"; 0 se nao e arquivo */
static int file_path(const char* url, char* out, int max) {
  const char* s = url;
  int o = 0;
  if (strncmp(s, "file:", 5) == 0 || strncmp(s, "FILE:", 5) == 0) {
    s += 5;
    while (*s == '/') s++;
  } else if (!(((s[0] | 32) >= 'a' && (s[0] | 32) <= 'z') && s[1] == ':')) {
    return 0;
  }
  for (; *s && o < max - 1; s++) {
    char c = *s;
    if (c == '%' && s[1] && s[2]) {
      int h = 0, k;
      for (k = 1; k <= 2; k++) {
        char d = s[k];
        h = h * 16 + (d >= '0' && d <= '9' ? d - '0' : (d | 32) >= 'a' && (d | 32) <= 'f' ? (d | 32) - 'a' + 10 : 0);
      }
      c = (char)h;
      s += 2;
    }
    if (c == '?' || c == '#') break;
    out[o++] = c == '/' ? '\\' : c;
  }
  out[o] = 0;
  return o > 2;
}

static long navigate(struct ie* o, const char* url) {
  char path[URL_MAX];
  if (!url || !url[0]) url = "about:blank";
  if (wine_debug) wlog("IE: navega para ", url);
  if (fire_before(o, url)) return S_OK_; /* o programa cancelou (links fr://) */
  if (file_path(url, path, (int)sizeof(path))) {
    int n = k_fsize(path);
    char* buf = n >= 0 ? (char*)k_malloc((unsigned)n + 1u) : 0;
    if (buf && k_fload(path, buf, n + 1) == n) {
      html_set(o, buf, n);
    } else {
      static const char msg[] = "<html><body><p>Arquivo nao encontrado.</p></body></html>";
      html_set(o, msg, (int)sizeof(msg) - 1);
    }
    if (buf) k_free(buf);
    strncpy(o->base, path, sizeof(o->base) - 1);
  } else if (strncmp(url, "about:", 6) == 0) {
    html_set(o, "", 0);
    strncpy(o->base, url, sizeof(o->base) - 1);
  } else {
    /* http e outros: o navegador do SODOS busca; aqui so pagina local */
    if (wine_debug) wlog("IE: endereco que nao e local: ", url);
    return S_OK_;
  }
  strncpy(o->url, url, sizeof(o->url) - 1);
  o->writing = 0;
  o->scroll = 0;
  relayout(o);
  invalidate(o);
  fire_url(o, DISPID_NAVIGATECOMPLETE2);
  fire_url(o, DISPID_DOCUMENTCOMPLETE);
  if (o->d.title[0]) fire_title(o);
  return S_OK_;
}

/* ---------- desenho (docview.c) ---------- */
struct ie_pctx {
  struct ie* o;
  HANDLE dc;
  HANDLE brush;
  DWORD brush_color;
  int bold;
};
static DWORD rgb_of(unsigned c) { return ((c >> 16) & 0xFF) | (c & 0xFF00) | ((c & 0xFF) << 16); }
static void pc_fill(void* c, int x, int y, int w, int h, unsigned rgb) {
  struct ie_pctx* p = (struct ie_pctx*)c;
  struct ie_rect r;
  DWORD col = rgb_of(rgb);
  if (w <= 0 || h <= 0) return;
  if (!p->brush || p->brush_color != col) {
    if (p->brush) p->o->a.DeleteObject(p->brush);
    p->brush = p->o->a.CreateSolidBrush(col);
    p->brush_color = col;
  }
  r.l = x;
  r.t = y;
  r.r = x + w;
  r.b = y + h;
  p->o->a.FillRect(p->dc, &r, p->brush);
}
static int char_w(struct ie_pctx* p, unsigned char c, wchar16 w) {
  struct ie* o = p->o;
  int16_t* slot = &o->wid[p->bold][c];
  if (!*slot) {
    struct ie_size sz;
    *slot = (int16_t)(o->a.GetTextExtentPoint32W(p->dc, &w, 1, &sz) && sz.cx > 0 ? sz.cx : o->cw);
  }
  return *slot;
}
static void pc_text(void* c, int x, int y, const char* s, int n, unsigned fg, unsigned bg, int flags) {
  struct ie_pctx* p = (struct ie_pctx*)c;
  struct ie* o = p->o;
  wchar16 w[512];
  int i, total = 0, ty;
  if (n <= 0) return;
  if (n > 512) n = 512;
  if (!(flags & DV_NOBG)) pc_fill(c, x, y, n * o->cw, o->ch, bg);
  p->bold = (flags & DV_BOLD) ? 1 : 0;
  if (o->font) o->a.SelectObject(p->dc, p->bold && o->font_bold ? o->font_bold : o->font);
  o->a.SetTextColor(p->dc, rgb_of(fg));
  for (i = 0; i < n; i++) {
    w[i] = cp437_w((unsigned char)s[i]);
    total += char_w(p, (unsigned char)s[i], w[i]);
  }
  ty = y + 1;
  if (total <= n * o->cw) {
    o->a.TextOutW(p->dc, x, ty, w, n);
  } else {
    /* texto mais largo que as celulas (MAIUSCULAS): uma letra por celula */
    for (i = 0; i < n; i++) {
      int cw = char_w(p, (unsigned char)s[i], w[i]);
      if (w[i] != ' ') o->a.TextOutW(p->dc, x + i * o->cw + (o->cw - cw) / 2, ty, &w[i], 1);
    }
  }
  if (flags & DV_ULINE) pc_fill(c, x, y + o->ch - 2, n * o->cw, 1, fg);
}
static void line(struct ie_pctx* p, int x0, int y0, int x1, int y1, unsigned rgb) {
  /* Bresenham com pontinhos de 2x2 */
  int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y0 - y1 : y1 - y0;
  int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, e = dx + dy;
  for (;;) {
    pc_fill(p, x0, y0, 2, 2, rgb);
    if (x0 == x1 && y0 == y1) break;
    {
      int e2 = 2 * e;
      if (e2 >= dy) {
        e += dy;
        x0 += sx;
      }
      if (e2 <= dx) {
        e += dx;
        y0 += sy;
      }
    }
  }
}
/* Figuras: o navegador ainda nao le SVG. Os icones das paginas do FlameRobin
 * (ok, ok2, redx, drop, view, compute) viram desenhos simples; o resto fica
 * com a caixa cinza do docview. */
static int pc_image(void* c, int idx, int x, int y, int w, int h, int clip_y, int clip_h) {
  struct ie_pctx* p = (struct ie_pctx*)c;
  const char* u = p->o->d.imgs[idx].url;
  const char* f = u;
  const char* q;
  int s = w < h ? w : h, cx, cy;
  for (q = u; *q; q++)
    if (*q == '/' || *q == '\\') f = q + 1;
  if (y < clip_y || y + h > clip_y + clip_h) return 1; /* meio fora: nao desenha */
  s = s > 16 ? 16 : s;
  cx = x + (w - s) / 2;
  cy = y + (h - s) / 2;
  if (!strncmp(f, "ok2", 3)) {
    line(p, cx + 1, cy + s / 2, cx + s / 3, cy + s - 3, 0x008000);
    line(p, cx + s / 3, cy + s - 3, cx + s - 2, cy + 2, 0x008000);
    pc_fill(p, cx + s - 4, cy + s - 4, 3, 3, 0x008000);
  } else if (!strncmp(f, "ok", 2)) {
    line(p, cx + 1, cy + s / 2, cx + s / 3, cy + s - 3, 0x008000);
    line(p, cx + s / 3, cy + s - 3, cx + s - 2, cy + 2, 0x008000);
  } else if (!strncmp(f, "redx", 4)) {
    line(p, cx + 2, cy + 2, cx + s - 3, cy + s - 3, 0xC00000);
    line(p, cx + s - 3, cy + 2, cx + 2, cy + s - 3, 0xC00000);
  } else if (!strncmp(f, "drop", 4)) {
    pc_fill(p, cx + 2, cy + s / 2 - 1, s - 4, 3, 0xC00000);
  } else if (!strncmp(f, "view", 4)) {
    pc_fill(p, cx + 2, cy + s / 2 - 3, s - 4, 6, 0x3060C0);
    pc_fill(p, cx + s / 2 - 2, cy + s / 2 - 2, 4, 4, 0xFFFFFF);
  } else if (!strncmp(f, "compute", 7)) {
    pc_fill(p, cx + 3, cy + 3, s - 6, s - 6, 0x707070);
    pc_fill(p, cx + s / 2 - 2, cy + s / 2 - 2, 4, 4, 0xFFFFFF);
  } else {
    return 0;
  }
  return 1;
}
static void thumb(struct ie* o, int h, int* ty, int* th) {
  int rows = h / o->ch, total = o->d.nlines > rows ? o->d.nlines : rows, m = max_scroll(o);
  if (rows < 1) rows = 1;
  *th = total ? h * rows / total : h;
  if (*th < 20) *th = 20;
  if (*th > h) *th = h;
  *ty = m ? (h - *th) * o->scroll / m : 0;
}
static void paint(struct ie* o, HANDLE dc) {
  struct ie_pctx p;
  dv_geom_t g;
  dv_ops_t ops;
  int w = client_w(o), h = client_h(o), ty, th;
  if (!o->font) {
    static const wchar16 face[] = {'S', 'e', 'g', 'o', 'e', ' ', 'U', 'I', 0};
    o->font = o->a.CreateFontW(-12, 0, 0, 0, 400, 0, 0, 0, 0, 0, 0, 0, 0, face);
    o->font_bold = o->a.CreateFontW(-12, 0, 0, 0, 700, 0, 0, 0, 0, 0, 0, 0, 0, face);
  }
  if (o->font) o->a.SelectObject(dc, o->font);
  cell_metrics(o, dc);
  relayout(o);
  clamp_scroll(o);
  memset(&p, 0, sizeof(p));
  p.o = o;
  p.dc = dc;
  o->a.SetBkMode(dc, 1 /* TRANSPARENT */);
  g.x = 0;
  g.y = 0;
  g.w = w - SBW;
  g.h = h;
  g.cw = o->cw;
  g.ch = o->ch;
  g.margin = MARGIN;
  g.scroll = o->scroll;
  ops.ctx = &p;
  ops.fill = pc_fill;
  ops.text = pc_text;
  ops.image = pc_image;
  ops.field = 0;
  dv_draw(&o->d, &g, &ops);
  /* barra de rolagem, como a do navegador */
  pc_fill(&p, w - SBW, 0, SBW, h, 0xE0E0E0);
  if (max_scroll(o)) {
    thumb(o, h, &ty, &th);
    pc_fill(&p, w - SBW + 2, ty, SBW - 4, th, 0x909090);
  }
  if (p.brush) o->a.DeleteObject(p.brush);
}

/* ---------- janela ---------- */
static const wchar16 view_class[] = {'S', 'O', 'D', 'O', 'S', '_', 'I', 'E', 'V', 'i', 'e', 'w', 0};

static void scroll_to(struct ie* o, int s) {
  int old = o->scroll;
  o->scroll = s;
  clamp_scroll(o);
  if (o->scroll != old) invalidate(o);
}
static int link_at(struct ie* o, int x, int y, char* out, int max) {
  dv_geom_t g;
  int line, col, k;
  memset(&g, 0, sizeof(g));
  g.w = client_w(o) - SBW;
  g.h = client_h(o);
  g.cw = o->cw ? o->cw : 7;
  g.ch = o->ch ? o->ch : 16;
  g.margin = MARGIN;
  g.scroll = o->scroll;
  if (!o->laid || !dv_cell_at(&g, x, y, &line, &col) || col < 0) return 0;
  k = doc_link_at(&o->d, line, col);
  if (k < 0 || k >= o->d.nlinks || !o->d.links[k]) return 0;
  strncpy(out, o->d.links[k], (size_t)max - 1);
  out[max - 1] = 0;
  return 1;
}
static WINAPI intptr_t view_proc(HANDLE h, unsigned msg, uintptr_t wp, intptr_t lp) {
  typedef intptr_t(WINAPI * gwl_fn)(HANDLE, int);
  /* enderecos do proprio WINE.DLL: iguais em todos os processos desta copia */
  static gwl_fn gwl;
  static wndproc_fn dwp;
  struct ie* o;
  int x = (int)(int16_t)(lp & 0xFFFF), y = (int)(int16_t)((lp >> 16) & 0xFFFF);
  if (!gwl) gwl = (gwl_fn)builtin_lookup("GetWindowLongPtrW");
  if (!dwp) dwp = (wndproc_fn)builtin_lookup("DefWindowProcW");
  o = (struct ie*)gwl(h, -21);
  if (!o) return dwp(h, msg, wp, lp);
  switch (msg) {
    case 0x000F: { /* WM_PAINT */
      struct ie_paint ps;
      HANDLE dc = o->a.BeginPaint(h, &ps);
      if (dc) paint(o, dc);
      o->a.EndPaint(h, &ps);
      return 0;
    }
    case 0x0014: /* WM_ERASEBKGND: o paint cobre tudo */
      return 1;
    case 0x0005: /* WM_SIZE */
      invalidate(o);
      break;
    case 0x0002: /* WM_DESTROY */
      o->hwnd = 0;
      o->a.SetWindowLongPtrW(h, -21, 0);
      break;
    case 0x020A: { /* WM_MOUSEWHEEL */
      int d = (int)(int16_t)((wp >> 16) & 0xFFFF);
      scroll_to(o, o->scroll - d / 120 * 3);
      return 0;
    }
    case 0x0100: /* WM_KEYDOWN */
      switch (wp) {
        case 0x26: scroll_to(o, o->scroll - 1); return 0;                          /* cima */
        case 0x28: scroll_to(o, o->scroll + 1); return 0;                          /* baixo */
        case 0x21: scroll_to(o, o->scroll - client_h(o) / o->ch + 1); return 0;    /* PgUp */
        case 0x22: case 0x20: scroll_to(o, o->scroll + client_h(o) / o->ch - 1); return 0; /* PgDn, espaco */
        case 0x24: scroll_to(o, 0); return 0;                                      /* Home */
        case 0x23: scroll_to(o, max_scroll(o)); return 0;                          /* End */
      }
      break;
    case 0x0201: { /* WM_LBUTTONDOWN */
      int w = client_w(o);
      o->a.SetFocus(h);
      if (x >= w - SBW && max_scroll(o)) {
        int ty, th;
        thumb(o, client_h(o), &ty, &th);
        if (y >= ty && y < ty + th) {
          o->drag = 1;
          o->drag_dy = y - ty;
          o->a.SetCapture(h);
        } else {
          int page = client_h(o) / o->ch - 1;
          scroll_to(o, o->scroll + (y < ty ? -page : page));
        }
      }
      return 0;
    }
    case 0x0200: /* WM_MOUSEMOVE */
      if (o->drag) {
        int hh = client_h(o), ty, th, m = max_scroll(o);
        thumb(o, hh, &ty, &th);
        if (hh > th && m) scroll_to(o, (y - o->drag_dy) * m / (hh - th));
        return 0;
      } else {
        char tmp[16];
        if (link_at(o, x, y, tmp, (int)sizeof(tmp))) o->a.SetCursor(o->a.LoadCursorW(0, (const wchar16*)(uintptr_t)32649));
      }
      return 0;
    case 0x0020: /* WM_SETCURSOR: a seta, menos em cima de link (WM_MOUSEMOVE) */
      if ((lp & 0xFFFF) == 1) {
        o->a.SetCursor(o->a.LoadCursorW(0, (const wchar16*)(uintptr_t)32512));
        return 1;
      }
      break;
    case 0x0202: /* WM_LBUTTONUP */
      if (o->drag) {
        o->drag = 0;
        o->a.ReleaseCapture();
        return 0;
      }
      if (x < client_w(o) - SBW) {
        char url[URL_MAX];
        if (link_at(o, x, y, url, (int)sizeof(url))) {
          ie_addref(o); /* o programa pode fechar a janela no evento */
          navigate(o, url);
          ie_release(o);
        }
      }
      return 0;
  }
  return o->a.DefWindowProcW(h, msg, wp, lp);
}
static void make_window(struct ie* o, HANDLE parent, const struct ie_rect* r) {
  struct ie_wndclass wc;
  int x = 0, y = 0, w = 300, h = 200;
  if (o->hwnd || !parent) return;
  memset(&wc, 0, sizeof(wc));
  wc.proc = (void*)view_proc;
  wc.cursor = o->a.LoadCursorW(0, (const wchar16*)(uintptr_t)32512);
  wc.name = view_class;
  o->a.RegisterClassW(&wc); /* falha se ja existe: tudo bem */
  if (r) {
    x = r->l;
    y = r->t;
    w = r->r - r->l;
    h = r->b - r->t;
  }
  o->hwnd = o->a.CreateWindowExW(0, view_class, view_class + 6, 0x40000000u | 0x10000000u | 0x04000000u, x, y,
                                 w > 0 ? w : 1, h > 0 ? h : 1, parent, 0, 0, 0);
  if (o->hwnd) o->a.SetWindowLongPtrW(o->hwnd, -21, (intptr_t)o);
  else wlog("IE: CreateWindowEx da vista falhou", 0);
}

/* ---------- IWebBrowser2 ---------- */
#define WB(p) IE_OF(p, vt_wb)
static WINAPI long wb_qi(void* p, const void* iid, void** out) { return ie_qi(WB(p), iid, out); }
static WINAPI DWORD wb_addref(void* p) { return ie_addref(WB(p)); }
static WINAPI DWORD wb_release(void* p) { return ie_release(WB(p)); }
static WINAPI long wb_ticount(void* p, unsigned* n) {
  (void)p;
  if (n) *n = 0;
  return S_OK_;
}
/* nomes do IDispatch que o wxAutomationObject usa */
static const struct {
  const char* name;
  int32_t id;
} wb_names[] = {{"Navigate", 104},     {"Navigate2", 500},    {"Stop", 106},          {"Refresh", -550},
                {"GoBack", 100},       {"GoForward", 101},    {"Document", 203},      {"LocationURL", 211},
                {"LocationName", 210}, {"Busy", 212},         {"ReadyState", -525},   {"Offline", 550},
                {"Silent", 551},       {"RegisterAsBrowser", 552}, {"RegisterAsDropTarget", 553},
                {"Visible", 402},      {"HWND", -515},        {0, 0}};
static int name_eq(const wchar16* w, const char* s) {
  for (; *w && *s; w++, s++)
    if ((*w | 32) != (*s | 32)) return 0;
  return !*w && !*s;
}
static WINAPI long wb_ids(void* p, const void* riid, wchar16** names, unsigned n, DWORD lcid, int32_t* ids) {
  unsigned i;
  int k;
  long rc = S_OK_;
  (void)p; (void)riid; (void)lcid;
  for (i = 0; i < n; i++) {
    ids[i] = -1;
    if (i > 0) {
      rc = DISP_E_UNKNOWNNAME_;
      continue;
    }
    for (k = 0; wb_names[k].name; k++)
      if (name_eq(names[i], wb_names[k].name)) ids[i] = wb_names[k].id;
    if (ids[i] == -1) {
      char nm[64];
      utf8_of(names[i], nm, (int)sizeof(nm));
      wlog("IE: IDispatch sem o nome ", nm);
      rc = DISP_E_UNKNOWNNAME_;
    }
  }
  return rc;
}
static const wchar16* arg_bstr(const struct var* v) {
  while (v && v->vt == (VT_BYREF | VT_VARIANT)) v = v->u.pv;
  return v && v->vt == VT_BSTR ? v->u.bstr : 0;
}
static void set_bool(struct var* r, int b) {
  if (!r) return;
  memset(r, 0, sizeof(*r));
  r->vt = VT_BOOL;
  r->u.b = b ? VB_TRUE : 0;
}
static int arg_bool(const struct dispparams* dp) {
  const struct var* v = dp && dp->nargs ? &dp->arg[0] : 0;
  while (v && v->vt == (VT_BYREF | VT_VARIANT)) v = v->u.pv;
  return v && ((v->vt == VT_BOOL && v->u.b) || (v->vt == VT_I4 && v->u.l));
}
static WINAPI long wb_invoke(void* p, int32_t id, const void* riid, DWORD lcid, uint16_t flags,
                             struct dispparams* dp, struct var* res, void* ex, unsigned* argerr) {
  struct ie* o = WB(p);
  int put = (flags & 4) != 0; /* DISPATCH_PROPERTYPUT */
  (void)riid; (void)lcid; (void)ex; (void)argerr;
  switch (id) {
    case 104:
    case 500: {
      char url[URL_MAX];
      utf8_of(dp && dp->nargs ? arg_bstr(&dp->arg[dp->nargs - 1]) : 0, url, (int)sizeof(url));
      return navigate(o, url);
    }
    case 106:
    case 100:
    case 101:
      return S_OK_;
    case -550:
      o->dirty = 1;
      invalidate(o);
      return S_OK_;
    case 203:
      if (res) {
        memset(res, 0, sizeof(*res));
        res->vt = VT_DISPATCH;
        res->u.p = &o->doc;
        ie_addref(o);
      }
      return S_OK_;
    case 211:
    case 210:
      if (res) {
        memset(res, 0, sizeof(*res));
        res->vt = VT_BSTR;
        res->u.bstr = id == 211 ? bstr_utf8(o, o->url) : bstr_cp437(o, o->d.title);
      }
      return S_OK_;
    case 212:
      set_bool(res, 0);
      return S_OK_;
    case -525:
      if (res) {
        memset(res, 0, sizeof(*res));
        res->vt = VT_I4;
        res->u.l = 4; /* READYSTATE_COMPLETE */
      }
      return S_OK_;
    case 550:
    case 551:
    case 552:
    case 553: {
      int16_t* f = id == 550 ? &o->offline : id == 551 ? &o->silent : id == 552 ? &o->reg_browser : &o->reg_drop;
      if (put) *f = (int16_t)(arg_bool(dp) ? VB_TRUE : 0);
      else set_bool(res, *f);
      return S_OK_;
    }
    case 402:
      if (!put) set_bool(res, 1);
      return S_OK_;
    case -515:
      if (res) {
        memset(res, 0, sizeof(*res));
        res->vt = VT_I4;
        res->u.l = (int32_t)(intptr_t)o->hwnd;
      }
      return S_OK_;
  }
  return DISP_E_MEMBERNOTFOUND_;
}
static WINAPI long wb_navigate(void* p, const wchar16* url, void* a, void* b, void* c, void* d) {
  char u[URL_MAX];
  (void)a; (void)b; (void)c; (void)d;
  utf8_of(url, u, (int)sizeof(u));
  return navigate(WB(p), u);
}
static WINAPI long wb_navigate2(void* p, struct var* url, void* a, void* b, void* c, void* d) {
  char u[URL_MAX];
  (void)a; (void)b; (void)c; (void)d;
  utf8_of(arg_bstr(url), u, (int)sizeof(u));
  return navigate(WB(p), u);
}
static WINAPI long wb_refresh(void* p) {
  WB(p)->dirty = 1;
  invalidate(WB(p));
  return S_OK_;
}
static WINAPI long wb_refresh2(void* p, void* level) {
  (void)level;
  return wb_refresh(p);
}
static WINAPI long wb_self(void* p, void** out) {
  if (!out) return E_POINTER_;
  *out = p;
  ie_addref(WB(p));
  return S_OK_;
}
static WINAPI long wb_document(void* p, void** out) {
  if (!out) return E_POINTER_;
  *out = &WB(p)->doc;
  ie_addref(WB(p));
  return S_OK_;
}
static WINAPI long wb_false(void* p, int16_t* out) {
  (void)p;
  if (out) *out = 0;
  return S_OK_;
}
static WINAPI long wb_true(void* p, int16_t* out) {
  (void)p;
  if (out) *out = VB_TRUE;
  return S_OK_;
}
static WINAPI long wb_type(void* p, wchar16** out) {
  if (out) *out = bstr_utf8(WB(p), "HTML Document");
  return S_OK_;
}
static WINAPI long wb_locname(void* p, wchar16** out) {
  if (out) *out = bstr_cp437(WB(p), WB(p)->d.title);
  return S_OK_;
}
static WINAPI long wb_locurl(void* p, wchar16** out) {
  if (out) *out = bstr_utf8(WB(p), WB(p)->url);
  return S_OK_;
}
static WINAPI long wb_hwnd(void* p, intptr_t* out) {
  if (out) *out = (intptr_t)WB(p)->hwnd;
  return S_OK_;
}
static WINAPI long wb_readystate(void* p, int* out) {
  (void)p;
  if (out) *out = 4;
  return S_OK_;
}
static WINAPI long wb_get_offline(void* p, int16_t* out) {
  if (out) *out = WB(p)->offline;
  return S_OK_;
}
static WINAPI long wb_put_offline(void* p, int16_t v) {
  WB(p)->offline = v;
  return S_OK_;
}
static WINAPI long wb_get_silent(void* p, int16_t* out) {
  if (out) *out = WB(p)->silent;
  return S_OK_;
}
static WINAPI long wb_put_silent(void* p, int16_t v) {
  WB(p)->silent = v;
  return S_OK_;
}
static WINAPI long wb_get_regb(void* p, int16_t* out) {
  if (out) *out = WB(p)->reg_browser;
  return S_OK_;
}
static WINAPI long wb_put_regb(void* p, int16_t v) {
  WB(p)->reg_browser = v;
  return S_OK_;
}
static WINAPI long wb_get_regd(void* p, int16_t* out) {
  if (out) *out = WB(p)->reg_drop;
  return S_OK_;
}
static WINAPI long wb_put_regd(void* p, int16_t v) {
  WB(p)->reg_drop = v;
  return S_OK_;
}
static const void* const wb_vt[71] = {
    (void*)wb_qi, (void*)wb_addref, (void*)wb_release, (void*)wb_ticount, NIN(4) /* GetTypeInfo */,
    (void*)wb_ids, (void*)wb_invoke,
    /* IWebBrowser 7: GoBack, GoForward, GoHome, GoSearch, Navigate, Refresh, Refresh2, Stop */ OKN(1), OKN(1),
    OKN(1), OKN(1), (void*)wb_navigate, (void*)wb_refresh, (void*)wb_refresh2, OKN(1),
    /* 15 get_Application, Parent, Container, Document */ (void*)wb_self, (void*)wb_self, (void*)wb_self,
    (void*)wb_document,
    /* 19 TopLevelContainer, Type, Left/Top/Width/Height (8) */ (void*)wb_true, (void*)wb_type, NIN(2), OKN(2),
    NIN(2), OKN(2), NIN(2), OKN(2), NIN(2), OKN(2),
    /* 29 LocationName, LocationURL, Busy */ (void*)wb_locname, (void*)wb_locurl, (void*)wb_false,
    /* IWebBrowserApp 32: Quit, ClientToWindow, PutProperty(BSTR, VARIANT), GetProperty, Name, HWND, FullName,
     * Path */
    OKN(1), NIN(3), NIN(6), NIN(3), NIN(2), (void*)wb_hwnd, NIN(2), NIN(2),
    /* 40 Visible, StatusBar, StatusText, ToolBar, MenuBar, FullScreen (get/put) */ (void*)wb_true, OKN(2),
    (void*)wb_false, OKN(2), NIN(2), OKN(2), NIN(2), OKN(2), (void*)wb_false, OKN(2), (void*)wb_false, OKN(2),
    /* IWebBrowser2 52: Navigate2, QueryStatusWB, ExecWB, ShowBrowserBar, ReadyState */ (void*)wb_navigate2,
    NIN(3), OKN(5), OKN(4), (void*)wb_readystate,
    /* 57 Offline, Silent, RegisterAsBrowser, RegisterAsDropTarget */ (void*)wb_get_offline,
    (void*)wb_put_offline, (void*)wb_get_silent, (void*)wb_put_silent, (void*)wb_get_regb, (void*)wb_put_regb,
    (void*)wb_get_regd, (void*)wb_put_regd,
    /* 65 TheaterMode, AddressBar, Resizable */ (void*)wb_false, OKN(2), (void*)wb_false, OKN(2), (void*)wb_true,
    OKN(2)};

/* ---------- IOleObject ---------- */
#define OO(p) IE_OF(p, vt_oo)
static WINAPI long oo_qi(void* p, const void* iid, void** out) { return ie_qi(OO(p), iid, out); }
static WINAPI DWORD oo_addref(void* p) { return ie_addref(OO(p)); }
static WINAPI DWORD oo_release(void* p) { return ie_release(OO(p)); }
static WINAPI long oo_setsite(void* p, void* site) {
  struct ie* o = OO(p);
  if (site) com_addref(site);
  if (o->site) com_release(o->site);
  o->site = site;
  return S_OK_;
}
static WINAPI long oo_getsite(void* p, void** out) {
  struct ie* o = OO(p);
  if (!out) return E_POINTER_;
  *out = o->site;
  if (o->site) com_addref(o->site);
  return S_OK_;
}
static WINAPI long oo_doverb(void* p, int verb, void* msg, void* site, int idx, HANDLE parent,
                             const struct ie_rect* r) {
  struct ie* o = OO(p);
  (void)msg; (void)site; (void)idx;
  if (wine_debug) {
    wlogx("IE: DoVerb ", (uint64_t)(int64_t)verb);
    wlogx("  janela mae ", (uint64_t)(uintptr_t)parent);
    if (r) wlogx("  largura<<32|altura ", ((uint64_t)(uint32_t)(r->r - r->l) << 32) | (uint32_t)(r->b - r->t));
  }
  if (verb == -5 || verb == -4 || verb == -1 || verb == 0) { /* INPLACEACTIVATE, UIACTIVATE, SHOW, PRIMARY */
    make_window(o, parent, r);
    if (o->hwnd) o->a.ShowWindow(o->hwnd, 5);
  } else if (verb == -3 && o->hwnd) { /* HIDE */
    o->a.ShowWindow(o->hwnd, 0);
  }
  return S_OK_;
}
static WINAPI long oo_classid(void* p, void* id) {
  (void)p;
  if (id) memcpy(id, clsid_webbrowser, 16);
  return S_OK_;
}
static WINAPI long oo_setextent(void* p, DWORD aspect, const struct ie_size* s) {
  (void)aspect;
  if (s) OO(p)->extent = *s;
  return S_OK_;
}
static WINAPI long oo_getextent(void* p, DWORD aspect, struct ie_size* s) {
  (void)aspect;
  if (s) *s = OO(p)->extent;
  return S_OK_;
}
static WINAPI long oo_advise(void* p, void* sink, DWORD* cookie) {
  (void)p; (void)sink;
  if (cookie) *cookie = 1;
  return S_OK_;
}
static WINAPI long oo_misc(void* p, DWORD aspect, DWORD* st) {
  (void)p; (void)aspect;
  /* OLEMISC_SETCLIENTSITEFIRST | ACTIVATEWHENVISIBLE | INSIDEOUT | CANTLINKINSIDE | RECOMPOSEONRESIZE */
  if (st) *st = 0x20000u | 0x100u | 0x80u | 0x10u | 0x1u;
  return S_OK_;
}
static const void* const oo_vt[24] = {
    (void*)oo_qi, (void*)oo_addref, (void*)oo_release, (void*)oo_setsite, (void*)oo_getsite,
    OKN(3) /* SetHostNames */, OKN(2) /* Close */, NIN(3) /* SetMoniker */, NIN(4) /* GetMoniker */,
    NIN(4) /* InitFromData */, NIN(3) /* GetClipboardData */, (void*)oo_doverb, NIN(2) /* EnumVerbs */,
    OKN(1) /* Update */, OKN(1) /* IsUpToDate */, (void*)oo_classid, NIN(3) /* GetUserType */, (void*)oo_setextent,
    (void*)oo_getextent, (void*)oo_advise, OKN(2) /* Unadvise */, NIN(2) /* EnumAdvise */, (void*)oo_misc,
    OKN(2) /* SetColorScheme */};

/* ---------- IOleInPlaceObject / IOleInPlaceActiveObject ---------- */
#define IPO(p) IE_OF(p, vt_ipo)
#define IPAO(p) IE_OF(p, vt_ipao)
static WINAPI long ipo_qi(void* p, const void* iid, void** out) { return ie_qi(IPO(p), iid, out); }
static WINAPI DWORD ipo_addref(void* p) { return ie_addref(IPO(p)); }
static WINAPI DWORD ipo_release(void* p) { return ie_release(IPO(p)); }
static long get_window(struct ie* o, HANDLE* out) {
  if (!out) return E_POINTER_;
  *out = o->hwnd;
  return o->hwnd ? S_OK_ : E_FAIL_;
}
static WINAPI long ipo_window(void* p, HANDLE* out) { return get_window(IPO(p), out); }
static WINAPI long ipo_rects(void* p, const struct ie_rect* pos, const struct ie_rect* clip) {
  struct ie* o = IPO(p);
  (void)clip;
  if (o->hwnd && pos) o->a.MoveWindow(o->hwnd, pos->l, pos->t, pos->r - pos->l, pos->b - pos->t, 1);
  return S_OK_;
}
static const void* const ipo_vt[9] = {(void*)ipo_qi,     (void*)ipo_addref,
                                      (void*)ipo_release, (void*)ipo_window,
                                      NIN(2) /* ContextSensitiveHelp */, OKN(1) /* InPlaceDeactivate */,
                                      OKN(1) /* UIDeactivate */, (void*)ipo_rects,
                                      NIN(1) /* ReactivateAndUndo */};
static WINAPI long ipao_qi(void* p, const void* iid, void** out) { return ie_qi(IPAO(p), iid, out); }
static WINAPI DWORD ipao_addref(void* p) { return ie_addref(IPAO(p)); }
static WINAPI DWORD ipao_release(void* p) { return ie_release(IPAO(p)); }
static WINAPI long ipao_window(void* p, HANDLE* out) { return get_window(IPAO(p), out); }
static WINAPI long ipao_accel(void* p, void* msg) {
  (void)p; (void)msg;
  return S_FALSE_; /* nao tratou: a tecla segue para a janela */
}
static const void* const ipao_vt[10] = {(void*)ipao_qi, (void*)ipao_addref, (void*)ipao_release,
                                        (void*)ipao_window, NIN(2) /* ContextSensitiveHelp */, (void*)ipao_accel,
                                        OKN(2) /* OnFrameWindowActivate */, OKN(2) /* OnDocWindowActivate */,
                                        OKN(4) /* ResizeBorder */, OKN(2) /* EnableModeless */};

/* ---------- IViewObject2: o wxActiveXContainer pinta por aqui ---------- */
#define VO(p) IE_OF(p, vt_vo)
static WINAPI long vo_qi(void* p, const void* iid, void** out) { return ie_qi(VO(p), iid, out); }
static WINAPI DWORD vo_addref(void* p) { return ie_addref(VO(p)); }
static WINAPI DWORD vo_release(void* p) { return ie_release(VO(p)); }
static WINAPI long vo_draw(void* p, DWORD aspect, int idx, void* pv, void* td, HANDLE tdev, HANDLE dc,
                           const void* bounds, const void* wbounds, void* cont, uintptr_t arg) {
  struct ie* o = VO(p);
  (void)aspect; (void)idx; (void)pv; (void)td; (void)tdev; (void)bounds; (void)wbounds; (void)cont; (void)arg;
  if (dc && o->hwnd) paint(o, dc);
  return S_OK_;
}
static WINAPI long vo_extent(void* p, DWORD aspect, int idx, void* td, struct ie_size* s) {
  (void)aspect; (void)idx; (void)td;
  if (s) *s = VO(p)->extent;
  return S_OK_;
}
static const void* const vo_vt[10] = {(void*)vo_qi, (void*)vo_addref, (void*)vo_release, (void*)vo_draw,
                                      NIN(7) /* GetColorSet */, OKN(5) /* Freeze */, OKN(2) /* Unfreeze */,
                                      OKN(4) /* SetAdvise */, NIN(4) /* GetAdvise */, (void*)vo_extent};

/* ---------- ITypeInfo minimo (somente leitura: vale para todos) ---------- */
struct ie_ti {
  const void* vt;
  int kind; /* 0 coclass, 1 IWebBrowser2, 2 DWebBrowserEvents2 */
};
static const struct ie_ti ti_objs[3];
static WINAPI long ti_qi(void* p, const void* iid, void** out) {
  if (!out) return E_POINTER_;
  if (geq(iid, iid_unknown) || geq(iid, iid_typeinfo)) {
    *out = p;
    return S_OK_;
  }
  *out = 0;
  return E_NOINTERFACE_;
}
static WINAPI DWORD ti_ref(void* p) {
  (void)p;
  return 1;
}
static WINAPI long ti_attr(void* p, uint8_t** out) {
  const struct ie_ti* t = (const struct ie_ti*)p;
  uint8_t* a;
  if (!out) return E_POINTER_;
  a = (uint8_t*)k_malloc(96);
  if (!a) return (long)0x8007000E;
  memset(a, 0, 96);
  memcpy(a, t->kind == 0 ? clsid_webbrowser : t->kind == 1 ? iid_wb2 : diid_events2, 16);
  *(int32_t*)(a + 24) = -1;                 /* memidConstructor */
  *(int32_t*)(a + 28) = -1;                 /* memidDestructor */
  /* depois do lpstrSchema (ponteiro, +32) tudo vem 4 bytes antes no x86 */
#define TA(o) (a + (o) - (8 - (int)sizeof(void*)))
  *(int32_t*)TA(44) = t->kind == 0 ? 5 : 4;   /* TKIND_COCLASS : TKIND_DISPATCH */
  *(uint16_t*)TA(52) = t->kind == 0 ? 2 : 0;  /* cImplTypes */
  *(uint16_t*)TA(54) = 7 * sizeof(void*);     /* cbSizeVft */
  *(uint16_t*)TA(56) = sizeof(void*);         /* cbAlignment */
  *(uint16_t*)TA(60) = 1;                     /* versao 1.1 */
  *(uint16_t*)TA(62) = 1;
#undef TA
  *out = a;
  return S_OK_;
}
static WINAPI long ti_reftype(void* p, unsigned i, DWORD* href) {
  const struct ie_ti* t = (const struct ie_ti*)p;
  if (t->kind != 0 || i > 1 || !href) return E_INVALIDARG_;
  *href = i + 1;
  return S_OK_;
}
static WINAPI long ti_implflags(void* p, unsigned i, int* fl) {
  const struct ie_ti* t = (const struct ie_ti*)p;
  if (t->kind != 0 || i > 1 || !fl) return E_INVALIDARG_;
  *fl = i == 0 ? 1 : 3; /* FDEFAULT; FDEFAULT | FSOURCE (eventos) */
  return S_OK_;
}
static WINAPI long ti_reftypeinfo(void* p, DWORD href, void** out) {
  (void)p;
  if (!out) return E_POINTER_;
  if (href != 1 && href != 2) return E_INVALIDARG_;
  *out = (void*)&ti_objs[href];
  return S_OK_;
}
static WINAPI void ti_relattr(void* p, void* a) {
  (void)p;
  if (a) k_free(a);
}
static WINAPI void ti_relnone(void* p, void* a) { (void)p; (void)a; }
static const void* const ti_vt[22] = {
    (void*)ti_qi, (void*)ti_ref, (void*)ti_ref, (void*)ti_attr, NIN(2) /* GetTypeComp */, NIN(3) /* GetFuncDesc */,
    NIN(3) /* GetVarDesc */, NIN(5) /* GetNames */, (void*)ti_reftype, (void*)ti_implflags,
    NIN(4) /* GetIDsOfNames */, NIN(8) /* Invoke */, NIN(6) /* GetDocumentation */, NIN(6) /* GetDllEntry */,
    (void*)ti_reftypeinfo, NIN(4) /* AddressOfMember */, NIN(4) /* CreateInstance */, NIN(3) /* GetMops */,
    NIN(3) /* GetContainingTypeLib */, (void*)ti_relattr, (void*)ti_relnone, (void*)ti_relnone};
static const struct ie_ti ti_objs[3] = {{ti_vt, 0}, {ti_vt, 1}, {ti_vt, 2}};

/* ---------- IProvideClassInfo, IConnectionPointContainer, IConnectionPoint ---------- */
#define PCI(p) IE_OF(p, vt_pci)
static WINAPI long pci_qi(void* p, const void* iid, void** out) { return ie_qi(PCI(p), iid, out); }
static WINAPI DWORD pci_addref(void* p) { return ie_addref(PCI(p)); }
static WINAPI DWORD pci_release(void* p) { return ie_release(PCI(p)); }
static WINAPI long pci_classinfo(void* p, void** out) {
  (void)p;
  if (!out) return E_POINTER_;
  *out = (void*)&ti_objs[0];
  return S_OK_;
}
static const void* const pci_vt[4] = {(void*)pci_qi, (void*)pci_addref, (void*)pci_release, (void*)pci_classinfo};

#define CPC(p) IE_OF(p, vt_cpc)
static WINAPI long cpc_qi(void* p, const void* iid, void** out) { return ie_qi(CPC(p), iid, out); }
static WINAPI DWORD cpc_addref(void* p) { return ie_addref(CPC(p)); }
static WINAPI DWORD cpc_release(void* p) { return ie_release(CPC(p)); }
static WINAPI long cpc_find(void* p, const void* iid, void** out) {
  struct ie* o = CPC(p);
  if (!out) return E_POINTER_;
  *out = 0;
  if (!geq(iid, diid_events2)) return CONNECT_E_NOCONNECTION_;
  *out = &o->cp;
  ie_addref(o);
  return S_OK_;
}
static const void* const cpc_vt[5] = {(void*)cpc_qi, (void*)cpc_addref, (void*)cpc_release,
                                      NIN(2) /* EnumConnectionPoints */, (void*)cpc_find};

#define CPO(p) (((struct ie_cp*)(p))->ie)
static WINAPI long cp_qi(void* p, const void* iid, void** out) {
  if (!out) return E_POINTER_;
  if (geq(iid, iid_unknown) || geq(iid, iid_cp)) {
    *out = p;
    ie_addref(CPO(p));
    return S_OK_;
  }
  *out = 0;
  return E_NOINTERFACE_;
}
static WINAPI DWORD cp_addref(void* p) { return ie_addref(CPO(p)); }
static WINAPI DWORD cp_release(void* p) { return ie_release(CPO(p)); }
static WINAPI long cp_iface(void* p, void* iid) {
  (void)p;
  if (iid) memcpy(iid, diid_events2, 16);
  return S_OK_;
}
static WINAPI long cp_container(void* p, void** out) {
  struct ie* o = CPO(p);
  if (!out) return E_POINTER_;
  *out = &o->vt_cpc;
  ie_addref(o);
  return S_OK_;
}
static WINAPI long cp_advise(void* p, void* unk, DWORD* cookie) {
  typedef long(WINAPI * qi_fn)(void*, const void*, void**);
  struct ie* o = CPO(p);
  void* d = 0;
  if (!unk || !cookie) return E_POINTER_;
  if (((qi_fn)(*(void***)unk)[0])(unk, diid_events2, &d) != 0 || !d)
    if (((qi_fn)(*(void***)unk)[0])(unk, iid_dispatch, &d) != 0 || !d) return (long)0x80040202; /* CONNECT_E_CANNOTCONNECT */
  if (o->sink) com_release(o->sink);
  o->sink = d;
  *cookie = 1;
  return S_OK_;
}
static WINAPI long cp_unadvise(void* p, DWORD cookie) {
  struct ie* o = CPO(p);
  (void)cookie;
  if (o->sink) com_release(o->sink);
  o->sink = 0;
  return S_OK_;
}
static const void* const cp_vt[8] = {(void*)cp_qi,        (void*)cp_addref, (void*)cp_release, (void*)cp_iface,
                                     (void*)cp_container, (void*)cp_advise, (void*)cp_unadvise,
                                     NIN(2) /* EnumConnections */};

/* ---------- IOleCommandTarget ----------
 * O WebBrowser do WPF (DoNavigate) faz Exec(OLECMDID_STOP) antes de cada
 * Navigate e consulta comandos de edicao: nada a fazer, sem comando ligado. */
#define OCT(p) IE_OF(p, vt_oct)
static WINAPI long oct_qi(void* p, const void* iid, void** out) { return ie_qi(OCT(p), iid, out); }
static WINAPI DWORD oct_addref(void* p) { return ie_addref(OCT(p)); }
static WINAPI DWORD oct_release(void* p) { return ie_release(OCT(p)); }
static WINAPI long oct_query(void* p, const void* group, uint32_t n, uint32_t* cmds, void* text) {
  uint32_t i;
  (void)p; (void)group; (void)text;
  for (i = 0; cmds && i < n; i++) cmds[2 * i + 1] = 0; /* OLECMD {cmdID, cmdf}: nao suportado */
  return S_OK_;
}
static WINAPI long oct_exec(void* p, const void* group, DWORD id, DWORD opt, struct var* in, struct var* out) {
  (void)p; (void)group; (void)opt; (void)in;
  if (wine_debug) wlogx("IE: IOleCommandTarget.Exec ", id);
  if (out) memset(out, 0, sizeof(*out));
  return S_OK_;
}
static const void* const oct_vt[5] = {(void*)oct_qi, (void*)oct_addref, (void*)oct_release, (void*)oct_query,
                                      (void*)oct_exec};

/* ---------- IHTMLDocument2 ---------- */
#define DOC(p) (((struct ie_doc*)(p))->ie)
static WINAPI long doc_qi(void* p, const void* iid, void** out) {
  if (!out) return E_POINTER_;
  if (geq(iid, iid_unknown) || geq(iid, iid_dispatch) || geq(iid, iid_htmldoc) || geq(iid, iid_htmldoc2)) {
    *out = &DOC(p)->doc;
    ie_addref(DOC(p));
    return S_OK_;
  }
  if (geq(iid, iid_psi) || geq(iid, iid_persist)) {
    *out = &DOC(p)->doc_psi;
    ie_addref(DOC(p));
    return S_OK_;
  }
  *out = 0;
  if (wine_debug) wlogx("IE: documento sem a interface, Data1 ", iid ? *(const DWORD*)iid : 0);
  return E_NOINTERFACE_;
}
static WINAPI DWORD doc_addref(void* p) { return ie_addref(DOC(p)); }
static WINAPI DWORD doc_release(void* p) { return ie_release(DOC(p)); }
static WINAPI long doc_ids(void* p, const void* riid, wchar16** names, unsigned n, DWORD lcid, int32_t* ids) {
  unsigned i;
  (void)p; (void)riid; (void)names; (void)lcid;
  for (i = 0; i < n; i++) ids[i] = -1;
  return DISP_E_UNKNOWNNAME_;
}
static WINAPI long doc_invoke(void* p, int32_t id, const void* riid, DWORD lcid, uint16_t flags, void* dp, void* res,
                              void* ex, unsigned* argerr) {
  (void)p; (void)id; (void)riid; (void)lcid; (void)flags; (void)dp; (void)res; (void)ex; (void)argerr;
  return DISP_E_MEMBERNOTFOUND_;
}
static WINAPI long doc_null(void* p, void** out) {
  (void)p;
  if (out) *out = 0;
  return E_NOTIMPL_;
}
static WINAPI long doc_title(void* p, wchar16** out) {
  if (out) *out = bstr_cp437(DOC(p), DOC(p)->d.title);
  return S_OK_;
}
static WINAPI long doc_readystate(void* p, wchar16** out) {
  if (out) *out = bstr_utf8(DOC(p), "complete");
  return S_OK_;
}
static WINAPI long doc_url(void* p, wchar16** out) {
  if (out) *out = bstr_utf8(DOC(p), DOC(p)->url);
  return S_OK_;
}
/* write(SAFEARRAY de VARIANT): o texto vai para a pagina; o primeiro write
 * depois de um close (ou de navegar) comeca outra pagina */
static WINAPI long doc_write(void* p, const uint8_t* sa) {
  struct ie* o = DOC(p);
  const struct var* v;
  uint32_t n, i;
  if (!sa) return E_INVALIDARG_;
  if (!o->writing) {
    html_set(o, "", 0);
    o->writing = 1;
    o->scroll = 0;
  }
#ifdef __i386__
  v = *(const struct var* const*)(sa + 12); /* pvData */
  n = *(const uint32_t*)(sa + 16);         /* rgsabound[0].cElements */
#else
  v = *(const struct var* const*)(sa + 16); /* pvData */
  n = *(const uint32_t*)(sa + 24);         /* rgsabound[0].cElements */
#endif
  for (i = 0; v && i < n; i++) {
    const wchar16* s = arg_bstr(&v[i]);
    int len, k;
    char* tmp;
    if (!s) continue;
    len = (int)wstrlen16(s);
    tmp = (char*)k_malloc((unsigned)len * 3u + 4u);
    if (!tmp) continue;
    k = wutf16_to_8(s, len, tmp, len * 3 + 3);
    if (k > 0) html_append(o, tmp, k);
    k_free(tmp);
  }
  invalidate(o);
  return S_OK_;
}
static WINAPI long doc_close(void* p) {
  struct ie* o = DOC(p);
  o->writing = 0;
  relayout(o);
  invalidate(o);
  if (o->d.title[0]) fire_title(o);
  return S_OK_;
}
static WINAPI long doc_clear(void* p) {
  html_set(DOC(p), "", 0);
  invalidate(DOC(p));
  return S_OK_;
}
static WINAPI long doc_query(void* p, const wchar16* cmd, int16_t* out) {
  (void)p; (void)cmd;
  if (out) *out = 0;
  return S_OK_;
}
static WINAPI long doc_exec(void* p, const wchar16* cmd, int16_t ui, struct var v, int16_t* out) {
  (void)p; (void)cmd; (void)ui; (void)v;
  if (out) *out = 0;
  return S_OK_;
}
/* IPersistStreamInit do documento: o NavigateToString do WebBrowser do WPF
 * navega para about:blank e, no DocumentComplete, carrega o HTML por
 * Load(IStream). UTF-8 (com ou sem BOM) ou UTF-16 com BOM. */
static WINAPI long psi_qi(void* p, const void* iid, void** out) { return doc_qi(p, iid, out); }
static WINAPI DWORD psi_addref(void* p) { return ie_addref(DOC(p)); }
static WINAPI DWORD psi_release(void* p) { return ie_release(DOC(p)); }
static WINAPI long psi_classid(void* p, void* id) {
  static const uint8_t clsid_htmldoc[16] =
      GUIDB(0x25336920, 0x03f9, 0x11cf, 0x8f, 0xd0, 0x00, 0xaa, 0x00, 0x68, 0x6f, 0x13);
  (void)p;
  if (!id) return E_POINTER_;
  memcpy(id, clsid_htmldoc, 16);
  return S_OK_;
}
static WINAPI long psi_load(void* p, void* stm) {
  typedef long(WINAPI * read_fn)(void*, void*, uint32_t, uint32_t*);
  struct ie* o = DOC(p);
  char* buf = 0;
  int n = 0, cap = 0, k;
  if (!stm) return E_POINTER_;
  for (;;) {
    uint32_t got = 0;
    long hr;
    if (cap - n < 65536) {
      char* nb = (char*)k_malloc((unsigned)cap + 131072u);
      if (!nb) break;
      if (buf) {
        memcpy(nb, buf, (size_t)n);
        k_free(buf);
      }
      buf = nb;
      cap += 131072;
    }
    hr = ((read_fn)(*(void***)stm)[3])(stm, buf + n, (uint32_t)(cap - n - 1), &got);
    if (hr < 0 || got == 0) break;
    n += (int)got;
  }
  if (wine_debug) wlogx("IE: documento carregado do IStream, bytes ", (uint64_t)n);
  if (!buf) return (long)0x8007000E;
  if (n >= 2 && (uint8_t)buf[0] == 0xFF && (uint8_t)buf[1] == 0xFE) { /* UTF-16LE */
    int len = (n - 2) / 2;
    char* u8 = (char*)k_malloc((unsigned)len * 3u + 4u);
    k = u8 ? wutf16_to_8((const wchar16*)(buf + 2), len, u8, len * 3 + 3) : -1;
    html_set(o, u8 && k > 0 ? u8 : "", u8 && k > 0 ? k : 0);
    if (u8) k_free(u8);
  } else if (n >= 3 && (uint8_t)buf[0] == 0xEF && (uint8_t)buf[1] == 0xBB && (uint8_t)buf[2] == 0xBF) {
    html_set(o, buf + 3, n - 3);
  } else {
    html_set(o, buf, n);
  }
  k_free(buf);
  o->writing = 0;
  o->scroll = 0;
  relayout(o);
  invalidate(o);
  if (o->d.title[0]) fire_title(o);
  return S_OK_;
}
static WINAPI long psi_isdirty(void* p) {
  (void)p;
  return S_FALSE_; /* nada a gravar */
}
static const void* const psi_vt[9] = {(void*)psi_qi,   (void*)psi_addref, (void*)psi_release,
                                      (void*)psi_classid, (void*)psi_isdirty, (void*)psi_load,
                                      NIN(3) /* Save */, NIN(2) /* GetSizeMax */, OKN(1) /* InitNew */};

static const void* doc_vt[116];
static void doc_vt_fill(void) {
  /* vtable montada uma vez (o conteudo e o mesmo em todos os processos) */
  int i;
  if (doc_vt[0]) return;
  /* o que nao esta abaixo: get_/put_ de 1 argumento; os put_on* e os put_*Color
   * levam VARIANT por valor */
  for (i = 0; i < 116; i++) doc_vt[i] = NIN(2);
  for (i = 26; i <= 34; i += 2) doc_vt[i] = NIN(5);
  for (i = 73; i <= 105; i += 2) doc_vt[i] = NIN(5);
  doc_vt[110] = doc_vt[112] = NIN(5);
  doc_vt[4] = NIN(4);    /* GetTypeInfo */
  doc_vt[71] = NIN(3);   /* execCommandShowHelp */
  doc_vt[72] = NIN(3);   /* createElement */
  doc_vt[107] = NIN(4);  /* elementFromPoint */
  doc_vt[115] = NIN(4);  /* createStyleSheet */
  doc_vt[1] = (void*)doc_addref;
  doc_vt[2] = (void*)doc_release;
  doc_vt[3] = (void*)wb_ticount;
  doc_vt[5] = (void*)doc_ids;
  doc_vt[6] = (void*)doc_invoke;
  for (i = 7; i <= 15; i++) doc_vt[i] = (void*)doc_null; /* Script, all, body, activeElement, images... */
  doc_vt[16] = OKN(2);                                     /* put_title */
  doc_vt[17] = (void*)doc_title;
  doc_vt[18] = (void*)doc_null; /* scripts */
  doc_vt[19] = OKN(2);          /* put_designMode */
  doc_vt[21] = (void*)doc_null; /* selection */
  doc_vt[22] = (void*)doc_readystate;
  doc_vt[23] = (void*)doc_null; /* frames */
  doc_vt[40] = (void*)doc_url;
  doc_vt[58] = (void*)doc_title; /* nameProp */
  doc_vt[59] = (void*)doc_write;
  doc_vt[60] = (void*)doc_write; /* writeln */
  doc_vt[61] = NIN(15);          /* open(url, 3 VARIANT, IDispatch**) */
  doc_vt[62] = (void*)doc_close;
  doc_vt[63] = (void*)doc_clear;
  for (i = 64; i <= 69; i++) doc_vt[i] = (void*)doc_query; /* queryCommand* */
  doc_vt[70] = (void*)doc_exec;
  __sync_synchronize();
  doc_vt[0] = (void*)doc_qi;
}

/* ---------- criar e liberar ---------- */
static void ie_free(struct ie* o) {
  if (o->hwnd && o->a.IsWindow(o->hwnd)) o->a.SetWindowLongPtrW(o->hwnd, -21, 0);
  if (o->sink) com_release(o->sink);
  if (o->site) com_release(o->site);
  if (o->laid) doc_free(&o->d);
  if (o->html) k_free(o->html);
  if (o->font) o->a.DeleteObject(o->font);
  if (o->font_bold) o->a.DeleteObject(o->font_bold);
  k_free(o);
}
static int api_load(struct ie_api* a) {
#define L(n) ((*(void**)&a->n = builtin_lookup(#n)) != 0)
  return L(CreateWindowExW) && L(DefWindowProcW) && L(RegisterClassW) && L(GetClientRect) && L(InvalidateRect) &&
         L(MoveWindow) && L(ShowWindow) && L(BeginPaint) && L(EndPaint) && L(GetDC) && L(ReleaseDC) &&
         L(SetWindowLongPtrW) && L(GetWindowLongPtrW) && L(IsWindow) && L(SetFocus) && L(SetCapture) &&
         L(ReleaseCapture) && L(LoadCursorW) && L(SetCursor) && L(CreateFontW) && L(SelectObject) &&
         L(DeleteObject) && L(SetTextColor) && L(SetBkMode) && L(TextOutW) && L(GetTextExtentPoint32W) &&
         L(CreateSolidBrush) && L(FillRect) && L(SysAllocString) && L(SysFreeString);
#undef L
}
/* sys.c (CoCreateInstance): 1 = criado */
int wie_cocreate(const void* clsid, const void* iid, void** out) {
  struct ie* o;
  if (!geq(clsid, clsid_webbrowser)) return 0;
  o = (struct ie*)k_malloc(sizeof(*o));
  if (!o) return 0;
  memset(o, 0, sizeof(*o));
  if (!api_load(&o->a)) {
    wlog("IE: falta funcao do user32/gdi32 no WINE", 0);
    k_free(o);
    return 0;
  }
  doc_vt_fill();
  o->vt_wb = wb_vt;
  o->vt_oo = oo_vt;
  o->vt_ipo = ipo_vt;
  o->vt_ipao = ipao_vt;
  o->vt_vo = vo_vt;
  o->vt_pci = pci_vt;
  o->vt_cpc = cpc_vt;
  o->vt_oct = oct_vt;
  o->doc.vt = doc_vt;
  o->doc.ie = o;
  o->doc_psi.vt = psi_vt;
  o->doc_psi.ie = o;
  o->cp.vt = cp_vt;
  o->cp.ie = o;
  strcpy(o->url, "about:blank");
  strcpy(o->base, "about:blank");
  o->extent.cx = o->extent.cy = 5000;
  if (ie_qi(o, iid ? iid : iid_unknown, out) != 0) {
    k_free(o);
    return 0;
  }
  wlog("IE: WebBrowser criado (paginas pelo html.c do navegador do SODOS)", 0);
  return 1;
}

/* ---------- ole32 que o wxActiveXContainer chama ---------- */
static WINAPI long OleRun(void* unk) {
  (void)unk;
  return S_OK_;
}
static WINAPI long OleSetContainedObject(void* unk, BOOL contained) {
  (void)unk; (void)contained;
  return S_OK_;
}
static WINAPI long OleLockRunning(void* unk, BOOL lock, BOOL last) {
  (void)unk; (void)lock; (void)last;
  return S_OK_;
}

/* urlmon: recursos do IE (FEATURE_*) que o wxWebView liga. Sem o urlmon o
 * wxWidgets mostrava "Failed to load shared library 'urlmon.dll'". */
static WINAPI long CoInternetSetFeatureEnabled(int feature, DWORD flags, BOOL on) {
  (void)feature; (void)flags; (void)on;
  return S_OK_;
}
static WINAPI long CoInternetIsFeatureEnabled(int feature, DWORD flags) {
  (void)feature; (void)flags;
  return S_FALSE_;
}

#define S(n) {#n, (void*)n}
const struct wine_sym mshtml_syms[] = {S(OleRun), S(OleSetContainedObject), S(OleLockRunning),
                                       S(CoInternetSetFeatureEnabled), S(CoInternetIsFeatureEnabled), {0, 0}};

