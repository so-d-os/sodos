/*
 * winrt.c - COMBASE: HSTRING e ativacao de classes do Windows Runtime.
 *
 * O SODOS nao tem as classes do WinRT. RoGetActivationFactory e
 * RoActivateInstance devolvem um objeto COM generico com o nome da classe:
 * QueryInterface aceita qualquer interface e cada metodo chamado e registrado
 * na serial com o numero do slot da vtable. Os metodos conhecidos de
 * Windows.Management.Deployment.PackageManager (instalar um pacote MSIX) sao
 * atendidos por pkg.c; os demais respondem E_NOTIMPL.
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"
#include "winrt.h"

/* ---------- HSTRING ----------
 * Layout do Windows (o mesmo do HSTRING_HEADER e do windows-rs, que monta os
 * seus sem chamar a combase): flags, tamanho, 8 bytes reservados, ponteiro
 * para o texto em +16 e, nas alocadas, a contagem de referencias em +24 com
 * o texto logo depois. O windows-rs libera as nossas com HeapFree e conta as
 * referencias ele mesmo; nos aceitamos as dele pelo mesmo layout. */
struct hstring {
  DWORD flags;   /* 1 = referencia (WindowsCreateStringReference): nada a liberar */
  DWORD len;
  DWORD magic;   /* reservado no Windows; aqui marca as nossas */
  DWORD pad;
  wchar16* buf;
  volatile int32_t count;
  wchar16 data[1];
};
#define HS_MAGIC 0x52545348u
/* texto logo depois do cabecalho: 28 no x64, 24 no i386 */
#define HS_DATA ((size_t) & ((struct hstring*)0)->data)
#define HS_REF 1u

static int hs_ok(const struct hstring* h) {
  if (!wptr_ok(h) || (uintptr_t)h <= 0x100000 || ((uintptr_t)h & (sizeof(void*) - 1))) return 0;
  if (h->magic == HS_MAGIC) return 1;
  /* de fora (windows-rs): referencia, ou alocada com o texto logo depois */
  if (h->len > 0x1000000u || !wptr_ok(h->buf)) return 0;
  if (h->flags == HS_REF) return 1;
  return h->flags == 0 && h->buf == (const wchar16*)((const uint8_t*)h + HS_DATA) && h->count > 0;
}

long WINAPI wWindowsCreateString(const wchar16* src, DWORD len, void** out) {
  struct hstring* h;
  if (!out) return E_POINTER;
  *out = 0;
  if (!len) return S_OK; /* HSTRING nulo = string vazia */
  if (!src) return E_POINTER;
  h = (struct hstring*)wzalloc(HS_DATA + ((size_t)len + 1) * 2);
  if (!h) return E_OUTOFMEMORY;
  h->flags = 0;
  h->magic = HS_MAGIC;
  h->len = len;
  h->buf = (wchar16*)((uint8_t*)h + HS_DATA);
  h->count = 1;
  memcpy(h->buf, src, (size_t)len * 2);
  *out = h;
  return S_OK;
}
static WINAPI long WindowsDeleteString(struct hstring* h) {
  if (!h || !hs_ok(h) || (h->flags & HS_REF)) return S_OK;
  if (__sync_sub_and_fetch(&h->count, 1) == 0) {
    h->magic = 0;
    k_free(h);
  }
  return S_OK;
}
const wchar16* WINAPI wWindowsGetStringRawBuffer(void* hv, DWORD* len) {
  struct hstring* h = (struct hstring*)hv;
  static const wchar16 empty[1] = {0};
  if (!h || !hs_ok(h)) {
    if (len) *len = 0;
    return empty;
  }
  if (len) *len = h->len;
  return h->buf;
}
static WINAPI DWORD WindowsGetStringLen(struct hstring* h) { return h && hs_ok(h) ? h->len : 0; }
static WINAPI long WindowsDuplicateString(struct hstring* h, void** out) {
  DWORD len = 0;
  const wchar16* b;
  if (!out) return E_POINTER;
  if (h && hs_ok(h) && !(h->flags & HS_REF)) { /* alocada: so mais uma referencia */
    __sync_add_and_fetch(&h->count, 1);
    *out = h;
    return S_OK;
  }
  b = wWindowsGetStringRawBuffer(h, &len);
  return wWindowsCreateString(b, len, out);
}

/* "fast-pass string": o texto fica com o chamador, o cabecalho (24 bytes) tambem */
static WINAPI long WindowsCreateStringReference(const wchar16* src, DWORD len, void* hdr, void** out) {
  struct hstring* h = (struct hstring*)hdr;
  if (!out || !hdr) return E_POINTER;
  *out = 0;
  if (!len) return S_OK;
  if (!src) return E_POINTER;
  h->flags = HS_REF;
  h->len = len;
  h->magic = HS_MAGIC;
  h->pad = 0;
  h->buf = (wchar16*)src;
  *out = h;
  return S_OK;
}
static WINAPI BOOL WindowsIsStringEmpty(struct hstring* h) { return WindowsGetStringLen(h) == 0; }
static WINAPI long WindowsCompareStringOrdinal(struct hstring* a, struct hstring* b, int* res) {
  DWORD la = 0, lb = 0, i;
  const wchar16* x = wWindowsGetStringRawBuffer(a, &la);
  const wchar16* y = wWindowsGetStringRawBuffer(b, &lb);
  int r = 0;
  if (!res) return E_POINTER;
  for (i = 0; i < la && i < lb && !r; i++) r = x[i] < y[i] ? -1 : x[i] > y[i] ? 1 : 0;
  if (!r) r = la < lb ? -1 : la > lb ? 1 : 0;
  *res = r;
  return S_OK;
}
static WINAPI long WindowsConcatString(struct hstring* a, struct hstring* b, void** out) {
  DWORD la = 0, lb = 0;
  const wchar16* x = wWindowsGetStringRawBuffer(a, &la);
  const wchar16* y = wWindowsGetStringRawBuffer(b, &lb);
  wchar16* t;
  long r;
  if (!out) return E_POINTER;
  t = (wchar16*)wzalloc(((size_t)la + lb + 1) * 2);
  if (!t) return E_OUTOFMEMORY;
  memcpy(t, x, (size_t)la * 2);
  memcpy(t + la, y, (size_t)lb * 2);
  r = wWindowsCreateString(t, la + lb, out);
  k_free(t);
  return r;
}
static WINAPI long WindowsSubstring(struct hstring* h, DWORD start, void** out) {
  DWORD len = 0;
  const wchar16* b = wWindowsGetStringRawBuffer(h, &len);
  if (start > len) return (long)0x8000000B; /* E_BOUNDS */
  return wWindowsCreateString(b + start, len - start, out);
}
static WINAPI long WindowsSubstringWithSpecifiedLength(struct hstring* h, DWORD start, DWORD n, void** out) {
  DWORD len = 0;
  const wchar16* b = wWindowsGetStringRawBuffer(h, &len);
  if (start > len || n > len - start) return (long)0x8000000B;
  return wWindowsCreateString(b + start, n, out);
}

/* HSTRING_BUFFER (WinUI 3): uma HSTRING alocada que o chamador preenche e
 * depois "promove"; aqui o buffer ja e a propria HSTRING */
static WINAPI long WindowsPreallocateStringBuffer(DWORD len, wchar16** buf, void** hbuf) {
  struct hstring* h;
  if (!buf || !hbuf) return E_POINTER;
  *buf = 0;
  *hbuf = 0;
  h = (struct hstring*)wzalloc(HS_DATA + ((size_t)len + 1) * 2);
  if (!h) return E_OUTOFMEMORY;
  h->magic = HS_MAGIC;
  h->len = len;
  h->buf = (wchar16*)((uint8_t*)h + HS_DATA);
  h->count = 1;
  *buf = h->buf;
  *hbuf = h;
  return S_OK;
}
static WINAPI long WindowsPromoteStringBuffer(struct hstring* hbuf, void** out) {
  if (!out) return E_POINTER;
  *out = 0;
  if (!hbuf) return S_OK;
  if (!hs_ok(hbuf)) return (long)0x80070057;
  if (!hbuf->len) { /* vazia e a HSTRING nula */
    WindowsDeleteString(hbuf);
    return S_OK;
  }
  *out = hbuf;
  return S_OK;
}
static WINAPI long WindowsDeleteStringBuffer(struct hstring* hbuf) { return WindowsDeleteString(hbuf); }
static WINAPI long WindowsStringHasEmbeddedNull(struct hstring* h, BOOL* has) {
  DWORD len = 0, i;
  const wchar16* b = wWindowsGetStringRawBuffer(h, &len);
  if (!has) return E_POINTER;
  *has = 0;
  for (i = 0; i < len; i++)
    if (!b[i]) *has = 1;
  return S_OK;
}
static int hs_in(const wchar16* set, DWORD n, wchar16 c) {
  DWORD i;
  for (i = 0; i < n; i++)
    if (set[i] == c) return 1;
  return 0;
}
static WINAPI long WindowsTrimStringStart(struct hstring* h, struct hstring* trim, void** out) {
  DWORD len = 0, tl = 0, i = 0;
  const wchar16* b = wWindowsGetStringRawBuffer(h, &len);
  const wchar16* t = wWindowsGetStringRawBuffer(trim, &tl);
  if (!out) return E_POINTER;
  while (i < len && hs_in(t, tl, b[i])) i++;
  return wWindowsCreateString(b + i, len - i, out);
}
static WINAPI long WindowsTrimStringEnd(struct hstring* h, struct hstring* trim, void** out) {
  DWORD len = 0, tl = 0;
  const wchar16* b = wWindowsGetStringRawBuffer(h, &len);
  const wchar16* t = wWindowsGetStringRawBuffer(trim, &tl);
  if (!out) return E_POINTER;
  while (len && hs_in(t, tl, b[len - 1])) len--;
  return wWindowsCreateString(b, len, out);
}
/* "A`2<B, C<D>>" -> A`2, B, C, D (pre-ordem); as partes saem do CoTaskMemAlloc */
static WINAPI long RoParseTypeName(struct hstring* name, DWORD* count, void*** parts) {
  typedef void*(WINAPI * alloc_fn)(size_t);
  static alloc_fn ta;
  DWORD len = 0, i, start = 0, n = 0;
  const wchar16* b = wWindowsGetStringRawBuffer(name, &len);
  void** out;
  if (!count || !parts) return E_POINTER;
  *count = 0;
  *parts = 0;
  if (!len) return (long)0x80070057;
  if (!ta) ta = (alloc_fn)builtin_lookup("CoTaskMemAlloc");
  out = ta ? (void**)ta(sizeof(void*) * (len + 1)) : 0;
  if (!out) return E_OUTOFMEMORY;
  for (i = 0; i <= len; i++) {
    if (i == len || b[i] == '<' || b[i] == ',' || b[i] == '>') {
      DWORD s = start, e = i;
      while (s < e && b[s] == ' ') s++;
      while (e > s && b[e - 1] == ' ') e--;
      if (e > s && wWindowsCreateString(b + s, e - s, &out[n]) == S_OK) n++;
      start = i + 1;
    }
  }
  *count = n;
  *parts = out;
  return S_OK;
}

char* whstring8(void* h) { return wdup16to8(wWindowsGetStringRawBuffer(h, 0)); }
int wmem_readable(const void* p, size_t n); /* vm.c */
int whstring_is(void* h) {
  if (!wmem_readable(h, 32)) return 0;
  return h && hs_ok((const struct hstring*)h);
}
long whstring_from8(const char* s, void** out) {
  wchar16* w = wdup8to16(s ? s : "");
  long r;
  if (!w) return E_OUTOFMEMORY;
  r = wWindowsCreateString(w, (DWORD)wstrlen16(w), out);
  k_free(w);
  return r;
}

/* ---------- objeto COM generico ---------- */
static void log_guid(const char* pre, const char* name, const uint8_t* g) {
  char t[160];
  static const char hx[] = "0123456789abcdef";
  static const int order[] = {3, 2, 1, 0, -1, 5, 4, -1, 7, 6, -1, 8, 9, -1, 10, 11, 12, 13, 14, 15};
  int o = 0, i;
  for (i = 0; name[i] && o < 90; i++) t[o++] = name[i];
  t[o++] = ' ';
  t[o++] = '{';
  for (i = 0; i < (int)(sizeof(order) / sizeof(order[0])); i++) {
    if (order[i] < 0) {
      t[o++] = '-';
    } else {
      t[o++] = hx[g[order[i]] >> 4];
      t[o++] = hx[g[order[i]] & 15];
    }
  }
  t[o++] = '}';
  t[o] = 0;
  wlog(pre, t);
}

com_handler pkg_handler_for(const char* cls); /* pkg.c */
/* {00000035-0000-0000-C000-000000000046} */
static const uint8_t IID_IActivationFactory_[16] = {0x35, 0, 0, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};

/* Interfaces que o objeto generico NAO pode fingir ter: quem pergunta usa os
 * slots com outro sentido. O coreclr (WhatsApp) pergunta IReferenceTracker a
 * cada objeto WinRT e chama o slot 6 (GetReferenceTrackerManager): caia no
 * metodo 6 do objeto, que devolvia S_OK sem escrever o ponteiro. */
static int com_iid_denied(const uint8_t* g) {
  static const uint8_t deny[][16] = {
      {0x3A, 0xB1, 0xD3, 0x11, 0x0E, 0x18, 0x89, 0x47, 0xA8, 0xBE, 0x77, 0x12, 0x88, 0x28, 0x93, 0xE6}, /* IReferenceTracker */
      {0xF8, 0x43, 0xBD, 0x64, 0xEE, 0xBF, 0xC4, 0x4E, 0xB7, 0xEB, 0x29, 0x35, 0x15, 0x8D, 0xAE, 0x21}, /* IReferenceTrackerTarget */
      {0x03, 0, 0, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46},                                     /* IMarshal */
      {0x38, 0, 0, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46},                                     /* IWeakReferenceSource */
  };
  unsigned i;
  for (i = 0; g && i < sizeof(deny) / sizeof(deny[0]); i++)
    if (!memcmp(g, deny[i], 16)) return 1;
  return 0;
}

static long com_dispatch(struct comobj* self, int slot, uintptr_t* a) {
  if (slot == 0) { /* QueryInterface(iid, out) */
    if (wine_debug) log_guid("COM QI ", self->name, (const uint8_t*)a[0]);
    if (self->handler) {
      long r = self->handler(self, 0, a);
      if (r != E_NOTIMPL) return r;
    }
    if (com_iid_denied((const uint8_t*)a[0])) {
      *(void**)a[1] = 0;
      return E_NOINTERFACE;
    }
    *(void**)a[1] = self;
    __sync_fetch_and_add(&self->refs, 1);
    return S_OK;
  }
  if (slot == 1) return __sync_add_and_fetch(&self->refs, 1);
  if (slot == 2) {
    int r = __sync_sub_and_fetch(&self->refs, 1);
    return r < 0 ? 0 : r; /* os objetos ficam ate o fim do processo */
  }
  if (self->plain) {
    /* IFileDialog, IShellItem...: o slot 3 e Show/BindToHandler, nao GetIids
     * (lido como IInspectable, o SetFileTypes(1, ...) gravava no endereco 1) */
    if (self->handler) {
      long r = self->handler(self, slot, a);
      if (r != E_NOTIMPL) return r;
    }
    goto unimpl;
  }
  if (slot == 3) { /* GetIids(count, iids) */
    *(DWORD*)a[0] = 0;
    *(void**)a[1] = 0;
    return S_OK;
  }
  if (slot == 4) { /* GetRuntimeClassName(hstring*) */
    wchar16* w = wdup8to16(self->name);
    long r = wWindowsCreateString(w, (DWORD)wstrlen16(w), (void**)a[0]);
    k_free(w);
    return r;
  }
  if (slot == 5) { /* GetTrustLevel */
    *(int*)a[0] = 0;
    return S_OK;
  }
  if (self->handler && !(slot == 6 && self->factory)) {
    long r = self->handler(self, slot, a);
    if (r != E_NOTIMPL) return r;
  }
  /* pedida como IActivationFactory, o slot 6 e ActivateInstance antes do
   * handler da classe (o do PackageManager le o 6 como AddPackageAsync) */
  if (slot == 6 && self->factory && a[0]) {
    /* IActivationFactory::ActivateInstance de uma classe que o SODOS nao tem:
     * uma instancia generica (os metodos dela respondem E_NOTIMPL). Com o
     * E_NOTIMPL aqui o C++/WinRT lancava hresult_not_implemented no construtor
     * e o geolocator_windows (Flutter) abortava o app na partida. */
    struct comobj* inst = com_new(self->name, pkg_handler_for(self->name), 0);
    wlog("WinRT: instancia generica de ", self->name);
    *(void**)a[0] = inst;
    return inst ? S_OK : E_OUTOFMEMORY;
  }
unimpl:
  {
    char t[120];
    int o = 0, i, n = slot;
    for (i = 0; self->name[i] && o < 90; i++) t[o++] = self->name[i];
    t[o++] = ' ';
    t[o++] = 's';
    t[o++] = 'l';
    t[o++] = 'o';
    t[o++] = 't';
    t[o++] = ' ';
    if (n >= 10) t[o++] = (char)('0' + n / 10);
    t[o++] = (char)('0' + n % 10);
    t[o] = 0;
    wlog("COM metodo nao implementado: ", t);
    for (i = 0; i < 5; i++) {
      if (whstring_is((void*)a[i])) {
        char* s8 = whstring8((void*)a[i]);
        wlog("    arg (HSTRING) ", s8 ? s8 : "");
        k_free(s8);
      } else {
        wlogx("    arg ", a[i]);
      }
    }
  }
  return E_NOTIMPL;
}

/* Um ponto de entrada por slot: a vtable diz qual metodo foi chamado. */
#ifndef __i386__
#define SLOT(n)                                                                                        \
  static WINAPI long com_slot##n(struct comobj* self, uintptr_t a1, uintptr_t a2, uintptr_t a3,       \
                                 uintptr_t a4, uintptr_t a5, uintptr_t a6, uintptr_t a7,              \
                                 uintptr_t a8, uintptr_t a9, uintptr_t a10) {                         \
    uintptr_t a[10];                                                                                   \
    a[0] = a1; a[1] = a2; a[2] = a3; a[3] = a4; a[4] = a5; a[5] = a6;                                  \
    a[6] = a7; a[7] = a8; a[8] = a9; a[9] = a10;                                                       \
    return com_dispatch(self, n, a);                                                                   \
  }
SLOT(0) SLOT(1) SLOT(2) SLOT(3) SLOT(4) SLOT(5) SLOT(6) SLOT(7) SLOT(8) SLOT(9)
SLOT(10) SLOT(11) SLOT(12) SLOT(13) SLOT(14) SLOT(15) SLOT(16) SLOT(17) SLOT(18) SLOT(19)
SLOT(20) SLOT(21) SLOT(22) SLOT(23) SLOT(24) SLOT(25) SLOT(26) SLOT(27) SLOT(28) SLOT(29)
SLOT(30) SLOT(31) SLOT(32) SLOT(33) SLOT(34) SLOT(35) SLOT(36) SLOT(37) SLOT(38) SLOT(39)
SLOT(40) SLOT(41) SLOT(42) SLOT(43) SLOT(44) SLOT(45) SLOT(46) SLOT(47)
#define V(n) (void*)com_slot##n
#else
/* i386: stdcall, quem e chamado tira os argumentos, e o tanto depende do
 * metodo. Cada slot e um trampolim (push n; jmp comum); o comum chama o
 * com_dispatch32 com o ponteiro para o this na pilha e tira os bytes que
 * ele disser: 4 do this mais 4 por argumento (com_argc). */
int pkg_argc_for(struct comobj* self, int slot); /* pkg.c */
/* argumentos depois do this; -1 = nao se sabe */
static int com_argc(struct comobj* self, int slot) {
  int n;
  if (slot == 0) return 2;                  /* QueryInterface(iid, out) */
  if (slot == 1 || slot == 2) return 0;     /* AddRef, Release */
  if (slot == 6 && self->factory) return 1; /* ActivateInstance(out) */
  n = pkg_argc_for(self, slot);
  if (n >= 0) return n;
  if (!self->plain) {
    if (slot == 3) return 2;              /* GetIids(count, iids) */
    if (slot == 4 || slot == 5) return 1; /* GetRuntimeClassName, GetTrustLevel */
  }
  return -1;
}
__attribute__((used, cdecl, noinline, noclone)) static long com_dispatch32(int slot, uintptr_t* st, int* popb) {
  struct comobj* self = (struct comobj*)st[0];
  uintptr_t a[6];
  int n = com_argc(self, slot);
  memcpy(a, st + 1, sizeof(a));
  if (n < 0) {
    char t[100];
    int o = 0, i;
    for (i = 0; self->name[i] && o < 80; i++) t[o++] = self->name[i];
    t[o] = 0;
    wlog("COM i386: aridade desconhecida (supoe 0 argumentos): ", t);
    wlogx("  slot ", (uint64_t)slot);
    n = 0;
  }
  *popb = 4 * (1 + n);
  return com_dispatch(self, slot, a);
}
__asm__(".text\n"
        "com_slot_common:\n"
        "  pushl %ebp\n"             /* pilha: ebp, slot, retorno, this, args */
        "  movl %esp, %ebp\n"
        "  subl $4, %esp\n"          /* popb em -4(%ebp) */
        "  leal -4(%ebp), %eax\n"
        "  pushl %eax\n"
        "  leal 12(%ebp), %eax\n"    /* &this */
        "  pushl %eax\n"
        "  pushl 4(%ebp)\n"          /* slot */
        "  call com_dispatch32\n"
        "  movl -4(%ebp), %ecx\n"
        "  movl %ebp, %esp\n"
        "  popl %ebp\n"              /* pilha: slot, retorno, this, args */
        "  movl 4(%esp), %edx\n"
        "  leal 8(%esp,%ecx), %esp\n"
        "  jmp *%edx\n");
#define SLOT(n) __asm__(".text\ncom_slot32_" #n ":\n  pushl $" #n "\n  jmp com_slot_common\n");
SLOT(0) SLOT(1) SLOT(2) SLOT(3) SLOT(4) SLOT(5) SLOT(6) SLOT(7) SLOT(8) SLOT(9)
SLOT(10) SLOT(11) SLOT(12) SLOT(13) SLOT(14) SLOT(15) SLOT(16) SLOT(17) SLOT(18) SLOT(19)
SLOT(20) SLOT(21) SLOT(22) SLOT(23) SLOT(24) SLOT(25) SLOT(26) SLOT(27) SLOT(28) SLOT(29)
SLOT(30) SLOT(31) SLOT(32) SLOT(33) SLOT(34) SLOT(35) SLOT(36) SLOT(37) SLOT(38) SLOT(39)
SLOT(40) SLOT(41) SLOT(42) SLOT(43) SLOT(44) SLOT(45) SLOT(46) SLOT(47)
extern char com_slot32_0[], com_slot32_1[], com_slot32_2[], com_slot32_3[], com_slot32_4[], com_slot32_5[],
    com_slot32_6[], com_slot32_7[], com_slot32_8[], com_slot32_9[], com_slot32_10[], com_slot32_11[],
    com_slot32_12[], com_slot32_13[], com_slot32_14[], com_slot32_15[], com_slot32_16[], com_slot32_17[],
    com_slot32_18[], com_slot32_19[], com_slot32_20[], com_slot32_21[], com_slot32_22[], com_slot32_23[],
    com_slot32_24[], com_slot32_25[], com_slot32_26[], com_slot32_27[], com_slot32_28[], com_slot32_29[],
    com_slot32_30[], com_slot32_31[], com_slot32_32[], com_slot32_33[], com_slot32_34[], com_slot32_35[],
    com_slot32_36[], com_slot32_37[], com_slot32_38[], com_slot32_39[], com_slot32_40[], com_slot32_41[],
    com_slot32_42[], com_slot32_43[], com_slot32_44[], com_slot32_45[], com_slot32_46[], com_slot32_47[];
#define V(n) (void*)com_slot32_##n
#endif
static void* com_vtbl[COM_SLOTS] = {V(0),  V(1),  V(2),  V(3),  V(4),  V(5),  V(6),  V(7),  V(8),  V(9),
                                    V(10), V(11), V(12), V(13), V(14), V(15), V(16), V(17), V(18), V(19),
                                    V(20), V(21), V(22), V(23), V(24), V(25), V(26), V(27), V(28), V(29),
                                    V(30), V(31), V(32), V(33), V(34), V(35), V(36), V(37), V(38), V(39),
                                    V(40), V(41), V(42), V(43), V(44), V(45), V(46), V(47)};

struct comobj* com_new(const char* name, com_handler h, void* data) {
  struct comobj* o = (struct comobj*)wzalloc(sizeof(*o));
  if (!o) return 0;
  o->vtbl = com_vtbl;
  o->refs = 1;
  strncpy(o->name, name, sizeof(o->name) - 1);
  o->handler = h;
  o->data = data;
  return o;
}

com_handler pkg_handler_for(const char* cls); /* pkg.c */

/* ---------- TSF: CLSID_TF_InputProcessorProfiles ----------
 * O super_native_extensions (Flutter, arrastar e soltar) cria o objeto para
 * saber quando o layout do teclado muda e faz unwrap() no CoCreateInstance:
 * com REGDB_E_CLASSNOTREG o app_clinica.exe abortava (panic em
 * keyboard_layout.rs). Basta o objeto e o QueryInterface (ITfSource); o
 * AdviseSink responde E_NOTIMPL e o plugin segue sem o aviso. */
#ifndef __i386__
/* {33C53A50-F456-4884-B049-85FD643ECFED} */
static const uint8_t CLSID_TF_InputProcessorProfiles_[16] = {0x50, 0x3A, 0xC5, 0x33, 0x56, 0xF4, 0x84, 0x48,
                                                             0xB0, 0x49, 0x85, 0xFD, 0x64, 0x3E, 0xCF, 0xED};
/* i386: stub32.c (os metodos do TSF nao tem aridade conhecida em com_argc) */
int wtsf_cocreate(const void* clsid, void** out) {
  struct comobj* o;
  if (memcmp(clsid, CLSID_TF_InputProcessorProfiles_, 16)) return 0;
  o = com_new("TF_InputProcessorProfiles", 0, 0);
  if (!o) return 0;
  o->plain = 1; /* COM classico: os slots 3+ sao os metodos, nao IInspectable */
  *out = o;
  return 1;
}
#endif

/* ---------- WinRT sem registro (pacote MSIX) ----------
 * No Windows a classe de um pacote (o app ou um framework como o
 * WindowsAppRuntime) vem do AppxManifest: <InProcessServer><Path>X.dll</Path>
 * <ActivatableClass ActivatableClassId="..."/>. A combase carrega X.dll e
 * chama o DllGetActivationFactory. Aqui: o AppxManifest.xml da pasta do EXE e
 * os .xml da subpasta Frameworks (os manifests dos frameworks copiados ali).
 * Sem manifest, o nome da classe: "A.B.C.Classe" tenta A.B.C.dll, A.B.dll... */
static int manifest_find(const char* file, const char* cls, char* dll, int max) {
  int fsz = k_fsize(file), found = 0;
  size_t cl = strlen(cls);
  char* t;
  const char* p;
  const char* path = 0;
  int plen = 0;
  if (fsz <= 0 || fsz > (16 << 20)) return 0;
  t = (char*)k_malloc((unsigned)fsz + 1u);
  if (!t) return 0;
  if (k_fload(file, t, fsz + 1) != fsz) {
    k_free(t);
    return 0;
  }
  t[fsz] = 0;
  for (p = t; *p; p++) {
    if (*p != '<' && *p != 'A') continue;
    if (!strncmp(p, "<Path>", 6)) {
      path = p + 6;
      for (plen = 0; path[plen] && path[plen] != '<'; plen++) {
      }
    } else if (!strncmp(p, "ActivatableClassId=\"", 20) && !strncmp(p + 20, cls, cl) && p[20 + cl] == '"' && path &&
               plen > 0 && plen < max) {
      memcpy(dll, path, (size_t)plen);
      dll[plen] = 0;
      found = 1;
      break;
    }
  }
  k_free(t);
  return found;
}

const char* wine_dir(const char* rel); /* file.c */
/* Windows.*: a DLL do sistema em /d//WINE//SYSTEM32 com o maior prefixo do
 * nome (Windows.Storage.ApplicationData -> Windows.Storage.dll), como o
 * registro do Windows faz. As que nao sao nucleo ficam ali (sysdll/). */
static int winrt_sys_dll_for(const char* cls, char* dll, int max) {
  char f[200], full[400];
  const char* sys = wine_dir("SYSTEM32");
  if (strlen(cls) + 5 >= sizeof(f)) return 0;
  strcpy(f, cls);
  for (;;) {
    char* dot = strrchr(f, '.');
    if (!dot || dot == f) return 0;
    *dot = 0;
    if (strlen(sys) + strlen(f) + 6 >= sizeof(full) || (int)(strlen(sys) + strlen(f) + 6) > max) return 0;
    strcpy(full, sys);
    strcat(full, "\\");
    strcat(full, f);
    strcat(full, ".dll");
    if (k_fsize(full) > 0) {
      strcpy(dll, full);
      return 1;
    }
  }
}

static int winrt_dll_for(const char* cls, char* dll, int max) {
  struct wproc* p = wp();
  char dir[300], f[400];
  int i, n;
  struct k_direntl* ents;
  if (!strncmp(cls, "Windows.", 8)) return winrt_sys_dll_for(cls, dll, max);
  if (!p->exe || !p->exe->path[0] || strlen(p->exe->path) >= sizeof(dir)) return 0;
  strcpy(dir, p->exe->path);
  for (i = (int)strlen(dir) - 1; i >= 0 && dir[i] != '\\'; i--) {
  }
  dir[i + 1] = 0;
  strcpy(f, dir);
  strcat(f, "AppxManifest.xml");
  if (manifest_find(f, cls, dll, max)) return 1;
  strcpy(f, dir);
  strcat(f, "Frameworks");
  ents = (struct k_direntl*)k_malloc((unsigned)(sizeof(*ents) * 32u));
  if (ents) {
    n = k_dir_long(f, ents, 32);
    for (i = 0; i < n; i++) {
      size_t l = strlen(ents[i].name);
      if (ents[i].dir || l < 5 || strlen(dir) + 11 + l >= sizeof(f)) continue;
      if (!wstreq(ents[i].name + l - 4, ".xml")) continue;
      strcpy(f, dir);
      strcat(f, "Frameworks\\");
      strcat(f, ents[i].name);
      if (manifest_find(f, cls, dll, max)) {
        k_free(ents);
        return 1;
      }
    }
    k_free(ents);
  }
  /* pelo nome, como o C++/WinRT faz sem registro */
  if (strlen(cls) + 5 < sizeof(f)) {
    strcpy(f, cls);
    for (;;) {
      char* dot = strrchr(f, '.');
      if (!dot || dot == f) break;
      *dot = 0;
      {
        char full[400];
        if ((int)strlen(f) + 5 > max || strlen(dir) + strlen(f) + 5 >= sizeof(full)) break;
        strcpy(full, dir);
        strcat(full, f);
        strcat(full, ".dll");
        if (k_fsize(full) > 0) {
          strcpy(dll, f);
          strcat(dll, ".dll");
          return 1;
        }
      }
    }
  }
  return 0;
}

/* fabrica de verdade, da DLL do pacote; S_OK so se deu */
static long winrt_real_factory(struct hstring* cls, const char* name, const uint8_t* iid, void** out) {
  typedef long(WINAPI * dgaf_fn)(void*, void**);
  typedef long(WINAPI * qi_fn)(void*, const uint8_t*, void**);
  typedef unsigned long(WINAPI * rel_fn)(void*);
  char dll[400];
  struct wmod* m;
  dgaf_fn f;
  void* fac = 0;
  long r;
  if (!winrt_dll_for(name, dll, (int)sizeof(dll))) return E_NOTIMPL;
  m = pe_load(dll, 0);
  f = m ? (dgaf_fn)pe_getproc(m, "DllGetActivationFactory") : 0;
  if (!f) {
    wlog("WinRT: DLL da classe nao carregou ou sem DllGetActivationFactory: ", dll);
    return E_NOTIMPL;
  }
  r = f(cls, &fac);
  if (r < 0 || !fac) {
    wlog("WinRT: DllGetActivationFactory recusou: ", name);
    wlogx("  hresult ", (uint64_t)(uint32_t)r);
    return E_NOTIMPL;
  }
  if (wine_debug) wlog("WinRT: fabrica de verdade de ", name);
  if (!iid || !memcmp(iid, IID_IActivationFactory_, 16)) {
    *out = fac;
    return S_OK;
  }
  r = ((qi_fn)(*(void***)fac)[0])(fac, iid, out);
  ((rel_fn)(*(void***)fac)[2])(fac);
  return r;
}

#ifdef __i386__
/* i386: o objeto generico nao serve para classe sem handler (os metodos dela
 * nao tem aridade em com_argc e o stdcall desalinharia a pilha): "classe
 * nao registrada", que o programa trata (o OfficeSetup.exe com UISettings) */
static long winrt_not_registered(char* name, void** out) {
  wlog("WinRT: classe indisponivel no WINE32: ", name ? name : "?");
  k_free(name);
  *out = 0;
  return (long)0x80040154; /* REGDB_E_CLASSNOTREG */
}
#endif
/* IID de uma interface generica do WinRT (IIterable<T>...): o Windows monta
 * a assinatura pelo IRoMetaDataLocator e tira um GUID v5. Aqui nao ha
 * metadados do WinRT: recusa com a pilha certa (stdcall de 5 argumentos; o
 * stub generico do WINE32 voltava com ret 0 e o clr.dll do .NET Framework
 * caia logo depois). */
static WINAPI long RoGetParameterizedTypeInstanceIID(DWORD n, const wchar16** names, const void* locator,
                                                     uint8_t* iid, void** extra) {
  (void)n;
  (void)names;
  (void)locator;
  if (iid) memset(iid, 0, 16);
  if (extra) *extra = 0;
  return (long)0x80004001; /* E_NOTIMPL */
}
static WINAPI void RoFreeParameterizedTypeExtra(void* extra) { (void)extra; }
static WINAPI long RoGetActivationFactory(struct hstring* cls, const uint8_t* iid, void** out) {
  char* name = whstring8(cls);
  struct comobj* o;
  if (!out) return E_POINTER;
  if (wine_debug || __sync_fetch_and_add(&wp()->ro_trace, 1) < 64) log_guid("RoGetActivationFactory ", name ? name : "?", iid);
  if (name && winrt_real_factory(cls, name, iid, out) == S_OK) {
    k_free(name);
    return S_OK;
  }
#ifdef __i386__
  if (!pkg_handler_for(name ? name : "")) return winrt_not_registered(name, out);
#endif
  o = com_new(name ? name : "?", pkg_handler_for(name ? name : ""), 0);
  k_free(name);
  if (o && iid && !memcmp(iid, IID_IActivationFactory_, 16)) o->factory = 1;
  *out = o;
  return o ? S_OK : E_OUTOFMEMORY;
}
static WINAPI long RoActivateInstance(struct hstring* cls, void** out) {
  char* name = whstring8(cls);
  struct comobj* o;
  if (!out) return E_POINTER;
  if (wine_debug || __sync_fetch_and_add(&wp()->ro_trace, 1) < 64) wlog("RoActivateInstance ", name ? name : "?");
  {
    void* fac = 0;
    if (name && winrt_real_factory(cls, name, IID_IActivationFactory_, &fac) == S_OK) {
      typedef long(WINAPI * act_fn)(void*, void**);
      typedef unsigned long(WINAPI * rel_fn)(void*);
      long r = ((act_fn)(*(void***)fac)[6])(fac, out);
      ((rel_fn)(*(void***)fac)[2])(fac);
      k_free(name);
      return r;
    }
  }
#ifdef __i386__
  if (!pkg_handler_for(name ? name : "")) return winrt_not_registered(name, out);
#endif
  o = com_new(name ? name : "?", pkg_handler_for(name ? name : ""), 0);
  k_free(name);
  *out = o;
  return o ? S_OK : E_OUTOFMEMORY;
}
static WINAPI long RoGetErrorReportingFlags(DWORD* f) {
  if (f) *f = 0;
  return S_OK;
}
static WINAPI long RoOriginateError(long hr, void* msg) {
  (void)msg;
  return hr;
}
/* "{XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX}"; nulo = GUID zero. O nome de uma
 * classe (ProgID) continua sendo recusado. Antes recusava tudo: as tarefas da
 * instalacao do Office ficavam todas com o GUID zero e nada andava. */
static int guid_parse(const wchar16* s, uint8_t* out) {
  static const uint8_t pos[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
  uint8_t g[16];
  int i = 0, k;
  memset(g, 0, 16);
  if (*s++ != '{') return 0;
  for (k = 0; k < 32; k++, s++) {
    int c, v;
    if (k == 8 || k == 12 || k == 16 || k == 20)
      if (*s++ != '-') return 0;
    c = *s;
    v = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
    if (v < 0) return 0;
    i = pos[k / 2];
    g[i] = (uint8_t)(g[i] << 4 | v);
  }
  if (s[0] != '}' || s[1]) return 0;
  memcpy(out, g, 16);
  return 1;
}
static WINAPI long CLSIDFromString(const wchar16* s, uint8_t* out) {
  if (!out) return (long)0x80070057;
  memset(out, 0, 16);
  if (!s || guid_parse(s, out)) return 0;
  return (long)0x800401F3; /* CO_E_CLASSSTRING */
}
static WINAPI long IIDFromString(const wchar16* s, uint8_t* out) {
  if (!out) return (long)0x80070057;
  memset(out, 0, 16);
  if (!s || guid_parse(s, out)) return 0;
  return (long)0x80070057; /* E_INVALIDARG */
}
static WINAPI long ProgIDFromCLSID(const void* clsid, wchar16** out) {
  (void)clsid;
  if (out) *out = 0;
  return (long)0x80040154; /* REGDB_E_CLASSNOTREG */
}

#define S(n) {#n, (void*)n}
const struct wine_sym winrt_syms[] = {{"WindowsCreateString", (void*)wWindowsCreateString},
                                      S(WindowsDeleteString),
                                      {"WindowsGetStringRawBuffer", (void*)wWindowsGetStringRawBuffer},
                                      S(WindowsGetStringLen),
                                      S(WindowsDuplicateString),
                                      S(WindowsCreateStringReference),
                                      S(WindowsIsStringEmpty),
                                      S(WindowsCompareStringOrdinal),
                                      S(WindowsConcatString),
                                      S(WindowsSubstring),
                                      S(WindowsSubstringWithSpecifiedLength),
                                      S(WindowsPreallocateStringBuffer),
                                      S(WindowsPromoteStringBuffer),
                                      S(WindowsDeleteStringBuffer),
                                      S(WindowsStringHasEmbeddedNull),
                                      S(WindowsTrimStringStart),
                                      S(WindowsTrimStringEnd),
                                      S(RoParseTypeName),
                                      S(RoGetActivationFactory), S(RoGetParameterizedTypeInstanceIID), S(RoFreeParameterizedTypeExtra),
                                      S(RoActivateInstance),
                                      S(RoGetErrorReportingFlags),
                                      S(RoOriginateError),
                                      S(CLSIDFromString), S(IIDFromString), S(ProgIDFromCLSID),
                                      {0, 0}};
