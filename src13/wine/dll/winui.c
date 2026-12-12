/*
 * winui.c - O que a camada nativa do WinUI 3 (Microsoft.ui.xaml.dll,
 * CoreMessagingXP, Microsoft.UI.Windowing/Input, dcompi, dwmcorei, marshal,
 * FrameworkUdk) pede ao sistema e o WINE.DLL ainda nao tinha. Cliente: o
 * WhatsApp Desktop.
 *
 * Quase tudo responde como um Windows sem o recurso (sem toque, sem ALPC,
 * sem telemetria, sem D3DKMT). O que precisa funcionar de verdade:
 *   - tabela generica do Rtl (dcompi, dwmcorei, marshal): lista ordenada
 *   - portas de conclusao pelo ntdll (CoreMessagingXP) -> as do kernel32
 *   - SRW/variavel de condicao, heap e LUID pelo ntdll
 *   - ResolveDelayLoadedAPI (carga atrasada do xaml)
 *   - __chkstk (Microsoft.UI.Input)
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"
#include "winrt.h"

#define S_OK_ 0
#define S_FALSE_ 1
#define E_NOTIMPL_ ((long)0x80004001)
#define E_POINTER_ ((long)0x80004003)
#define E_INVALIDARG_ ((long)0x80070057)
#define E_OUTOFMEMORY_ ((long)0x8007000E)
typedef uint16_t WORD;
#define ST_OK 0
#define ST_TIMEOUT 0x102
#define ST_NOT_IMPL ((long)0xC0000002)
#define ST_INVALID_PARAM ((long)0xC000000D)
#define ST_NO_MEMORY ((long)0xC0000017)
#define ST_NOT_SUPPORTED ((long)0xC00000BB)
#define ST_NOT_FOUND ((long)0xC0000225)
#define ST_BUFFER_TOO_SMALL ((long)0xC0000023)

#define API(var, name, type)                          \
  static __typeof__(type) var;                        \
  if (!var) var = (type)builtin_lookup(name)

static HANDLE new_thread(void* fn, void* arg) {
  API(f, "CreateThread", HANDLE(WINAPI*)(void*, size_t, void*, void*, DWORD, DWORD*));
  return f ? f(0, 0, fn, arg, 0, 0) : 0;
}
static BOOL close_handle(HANDLE h) {
  API(f, "CloseHandle", BOOL(WINAPI*)(HANDLE));
  return f ? f(h) : 0;
}
static DWORD wait_one(HANDLE h, DWORD ms) {
  API(f, "WaitForSingleObject", DWORD(WINAPI*)(HANDLE, DWORD));
  return f ? f(h, ms) : 0xFFFFFFFFu;
}

/* ---------- __chkstk (ms x64): rax = bytes; toca cada pagina, preserva tudo ---------- */
__asm__(".text\n"
        ".globl winui_chkstk\n"
        "winui_chkstk:\n"
        "  push %rcx\n"
        "  push %rax\n"
        "  lea 24(%rsp), %rcx\n"
        "1:\n"
        "  cmp $0x1000, %rax\n"
        "  jb 2f\n"
        "  sub $0x1000, %rcx\n"
        "  test %rcx, (%rcx)\n"
        "  sub $0x1000, %rax\n"
        "  jmp 1b\n"
        "2:\n"
        "  sub %rax, %rcx\n"
        "  test %rcx, (%rcx)\n"
        "  pop %rax\n"
        "  pop %rcx\n"
        "  ret\n");
void winui_chkstk(void);

/* ---------- tabela generica do Rtl (RTL_GENERIC_TABLE, 72 bytes) ----------
 * Aqui uma lista ligada em ordem (no lugar da splay tree): TableRoot = o
 * primeiro no. Cada no sai do AllocateRoutine do chamador, com 40 bytes de
 * cabecalho (o mesmo do Windows) antes dos dados: +0 proximo, +8 anterior. */
struct gtab {
  uint8_t* root;
  void* list[2];
  void* ordered;
  DWORD which, count;
  int(WINAPI* cmp)(struct gtab*, void*, void*);
  void*(WINAPI* alloc)(struct gtab*, DWORD);
  void(WINAPI* free_)(struct gtab*, void*);
  void* ctx;
};
#define GT_HDR 40
#define GT_NEXT(n) (*(uint8_t**)(n))
#define GT_PREV(n) (*(uint8_t**)((n) + 8))
enum { GT_LESS = 0, GT_GREATER = 1, GT_EQUAL = 2 };

static WINAPI void RtlInitializeGenericTable(struct gtab* t, void* cmp, void* alloc, void* fr, void* ctx) {
  memset(t, 0, sizeof(*t));
  t->cmp = (int(WINAPI*)(struct gtab*, void*, void*))cmp;
  t->alloc = (void*(WINAPI*)(struct gtab*, DWORD))alloc;
  t->free_ = (void(WINAPI*)(struct gtab*, void*))fr;
  t->ctx = ctx;
}
/* primeiro no >= buf; *eq = 1 se igual */
static uint8_t* gt_find(struct gtab* t, void* buf, int* eq, uint8_t** before) {
  uint8_t* n = t->root;
  uint8_t* prev = 0;
  *eq = 0;
  while (n) {
    int r = t->cmp(t, buf, n + GT_HDR);
    if (r == GT_EQUAL) {
      *eq = 1;
      break;
    }
    if (r == GT_LESS) break;
    prev = n;
    n = GT_NEXT(n);
  }
  if (before) *before = prev;
  return n;
}
static WINAPI void* RtlInsertElementGenericTable(struct gtab* t, void* buf, DWORD size, uint8_t* isnew) {
  int eq;
  uint8_t* prev;
  uint8_t* at = gt_find(t, buf, &eq, &prev);
  uint8_t* n;
  if (eq) {
    if (isnew) *isnew = 0;
    return at + GT_HDR;
  }
  n = (uint8_t*)t->alloc(t, (DWORD)(GT_HDR + size));
  if (!n) return 0;
  memset(n, 0, GT_HDR);
  memcpy(n + GT_HDR, buf, size);
  GT_NEXT(n) = at;
  GT_PREV(n) = prev;
  if (prev)
    GT_NEXT(prev) = n;
  else
    t->root = n;
  if (at) GT_PREV(at) = n;
  t->count++;
  if (isnew) *isnew = 1;
  return n + GT_HDR;
}
static WINAPI void* RtlLookupElementGenericTable(struct gtab* t, void* buf) {
  int eq;
  uint8_t* n = gt_find(t, buf, &eq, 0);
  return eq ? n + GT_HDR : 0;
}
static WINAPI uint8_t RtlDeleteElementGenericTable(struct gtab* t, void* buf) {
  int eq;
  uint8_t* n = gt_find(t, buf, &eq, 0);
  if (!eq) return 0;
  if (GT_PREV(n))
    GT_NEXT(GT_PREV(n)) = GT_NEXT(n);
  else
    t->root = GT_NEXT(n);
  if (GT_NEXT(n)) GT_PREV(GT_NEXT(n)) = GT_PREV(n);
  t->count--;
  t->free_(t, n);
  return 1;
}
static WINAPI void* RtlEnumerateGenericTableWithoutSplaying(struct gtab* t, void** restart) {
  uint8_t* n = restart && *restart ? GT_NEXT((uint8_t*)*restart) : t->root;
  if (restart) *restart = n;
  return n ? n + GT_HDR : 0;
}
static WINAPI void* RtlGetElementGenericTable(struct gtab* t, DWORD i) {
  uint8_t* n = t->root;
  while (n && i--) n = GT_NEXT(n);
  return n ? n + GT_HDR : 0;
}
static WINAPI DWORD RtlNumberGenericTableElements(struct gtab* t) { return t->count; }

/* ---------- heap, SRW e condicao pelo ntdll ---------- */
static WINAPI HANDLE RtlCreateHeap(DWORD fl, void* base, size_t reserve, size_t commit, void* lock, void* params) {
  API(f, "HeapCreate", HANDLE(WINAPI*)(DWORD, size_t, size_t));
  (void)base; (void)lock; (void)params;
  return f ? f(fl & 0x5u, commit, reserve) : 0;
}
static WINAPI void* RtlAllocateHeap(HANDLE h, DWORD fl, size_t n) {
  API(f, "HeapAlloc", void*(WINAPI*)(HANDLE, DWORD, size_t));
  return f ? f(h, fl, n) : 0;
}
static WINAPI uint8_t RtlFreeHeap(HANDLE h, DWORD fl, void* p) {
  API(f, "HeapFree", BOOL(WINAPI*)(HANDLE, DWORD, void*));
  return f ? (uint8_t)(f(h, fl, p) != 0) : 0;
}
static WINAPI HANDLE RtlDestroyHeap(HANDLE h) {
  API(f, "HeapDestroy", BOOL(WINAPI*)(HANDLE));
  return f && f(h) ? 0 : h;
}
static WINAPI void RtlAcquireSRWLockExclusive(void* l) {
  API(f, "AcquireSRWLockExclusive", void(WINAPI*)(void*));
  if (f) f(l);
}
static WINAPI void RtlReleaseSRWLockExclusive(void* l) {
  API(f, "ReleaseSRWLockExclusive", void(WINAPI*)(void*));
  if (f) f(l);
}
static WINAPI void RtlWakeAllConditionVariable(void* cv) {
  API(f, "WakeAllConditionVariable", void(WINAPI*)(void*));
  if (f) f(cv);
}
static DWORD nt_timeout_ms(const int64_t* t) {
  uint64_t wfiletime_now(void);
  int64_t ms;
  if (!t) return 0xFFFFFFFFu;
  ms = *t < 0 ? -*t / 10000 : *t == 0 ? 0 : (*t - (int64_t)wfiletime_now()) / 10000;
  return ms < 0 ? 0 : ms > 0x7FFFFFFF ? 0x7FFFFFFFu : (DWORD)ms;
}
static WINAPI long RtlSleepConditionVariableSRW(void* cv, void* l, const int64_t* timeout, DWORD fl) {
  API(f, "SleepConditionVariableSRW", BOOL(WINAPI*)(void*, void*, DWORD, DWORD));
  if (!f) return ST_NOT_IMPL;
  return f(cv, l, nt_timeout_ms(timeout), fl) ? ST_OK : ST_TIMEOUT;
}

/* ---------- LUID ---------- */
static volatile uint64_t luid_next = 0x10000;
static WINAPI BOOL AllocateLocallyUniqueId(uint64_t* luid) {
  if (!luid) return 0;
  *luid = __sync_fetch_and_add(&luid_next, 1);
  return 1;
}
static WINAPI long ZwAllocateLocallyUniqueId(uint64_t* luid) { return AllocateLocallyUniqueId(luid) ? ST_OK : ST_INVALID_PARAM; }

/* ---------- portas de conclusao pelo ntdll (CoreMessagingXP) ----------
 * FILE_IO_COMPLETION_INFORMATION {chave, apc, IO_STATUS_BLOCK{status, info}}
 * tem o mesmo layout do OVERLAPPED_ENTRY do kernel32. */
static WINAPI long NtCreateIoCompletion(HANDLE* out, DWORD access, void* attr, DWORD threads) {
  API(f, "CreateIoCompletionPort", HANDLE(WINAPI*)(HANDLE, HANDLE, uintptr_t, DWORD));
  (void)access; (void)attr;
  if (!out || !f) return ST_INVALID_PARAM;
  *out = f((HANDLE)(intptr_t)-1, 0, 0, threads);
  return *out ? ST_OK : ST_NO_MEMORY;
}
static WINAPI long NtSetIoCompletionEx(HANDLE port, HANDLE reserve, uintptr_t key, void* apc, long status, uintptr_t info) {
  API(f, "PostQueuedCompletionStatus", BOOL(WINAPI*)(HANDLE, DWORD, uintptr_t, void*));
  (void)reserve; (void)status;
  return f && f(port, (DWORD)info, key, apc) ? ST_OK : ST_INVALID_PARAM;
}
static WINAPI long NtRemoveIoCompletionEx(HANDLE port, uint8_t* info, DWORD count, DWORD* removed, const int64_t* timeout,
                                          uint8_t alertable) {
  API(f, "GetQueuedCompletionStatusEx", BOOL(WINAPI*)(HANDLE, void*, DWORD, DWORD*, DWORD, BOOL));
  DWORD n = 0, i;
  if (!f || !info || !count) return ST_INVALID_PARAM;
  if (!f(port, info, count, &n, nt_timeout_ms(timeout), alertable)) {
    if (removed) *removed = 0;
    return ST_TIMEOUT;
  }
  for (i = 0; i < n; i++) {
    uint8_t* e = info + 32 * i;
    /* status (e + 16): 0, ou o do pedido feito pela ntdll (ntio.c) */
    *(uint64_t*)(e + 24) = *(DWORD*)(e + 24);          /* info: so o DWORD vale */
  }
  if (removed) *removed = n;
  return ST_OK;
}
/* reserva para o NtSetIoCompletionEx (CoreMessagingXP): basta um handle que
 * feche; aqui um evento, ja que a reserva e ignorada */
static WINAPI long NtAllocateReserveObject(HANDLE* h, void* attr, int type) {
  API(f, "CreateEventW", HANDLE(WINAPI*)(void*, BOOL, BOOL, const wchar16*));
  (void)attr; (void)type;
  if (!h) return ST_INVALID_PARAM;
  *h = f ? f(0, 0, 0, 0) : 0;
  return *h ? ST_OK : ST_NO_MEMORY;
}

/* ---------- pacote de espera (CoreMessagingXP) ----------
 * NtAssociateWaitCompletionPacket(pacote, porta, alvo, chave, apc, status,
 * info, ja_sinalizado): quando o alvo sinaliza, um pacote vai para a porta.
 * Aqui uma thread espera o alvo (em fatias, para o cancelamento) e posta. O
 * handle do pacote e um evento (fecha como qualquer handle). */
#define WCP_MAX 64
struct wcp {
  HANDLE h;          /* o handle do pacote */
  volatile int gen;  /* muda no cancelar/reassociar: a thread velha desiste */
};
static struct wcp wcp_tab[WCP_MAX];
struct wcp_run {
  struct wcp* p;
  int gen;
  HANDLE port, target;
  uintptr_t key, info;
  void* apc;
};
static WINAPI DWORD wcp_thread(void* arg) {
  struct wcp_run* r = (struct wcp_run*)arg;
  API(post, "PostQueuedCompletionStatus", BOOL(WINAPI*)(HANDLE, DWORD, uintptr_t, void*));
  for (;;) {
    DWORD w;
    if (r->p->gen != r->gen) break;
    w = wait_one(r->target, 50);
    if (w == 258u) continue;
    if (w == 0 && r->p->gen == r->gen && post) post(r->port, (DWORD)r->info, r->key, r->apc);
    break;
  }
  k_free(r);
  return 0;
}
static struct wcp* wcp_of(HANDLE h) {
  int i;
  for (i = 0; i < WCP_MAX; i++)
    if (wcp_tab[i].h == h && h) return &wcp_tab[i];
  return 0;
}
static WINAPI long NtCreateWaitCompletionPacket(HANDLE* out, DWORD access, void* attr) {
  API(mk, "CreateEventW", HANDLE(WINAPI*)(void*, BOOL, BOOL, const wchar16*));
  HANDLE h;
  int i;
  (void)access; (void)attr;
  if (!out || !mk) return ST_INVALID_PARAM;
  h = mk(0, 0, 0, 0);
  if (!h) return ST_NO_MEMORY;
  for (i = 0; i < WCP_MAX; i++)
    if (__sync_bool_compare_and_swap(&wcp_tab[i].h, (HANDLE)0, h)) {
      *out = h;
      return ST_OK;
    }
  wlog("NtCreateWaitCompletionPacket: tabela cheia", "");
  return ST_NO_MEMORY;
}
static WINAPI long NtAssociateWaitCompletionPacket(HANDLE pkt, HANDLE port, HANDLE target, void* key, void* apc,
                                                   long status, uintptr_t info, uint8_t* already) {
  API(post, "PostQueuedCompletionStatus", BOOL(WINAPI*)(HANDLE, DWORD, uintptr_t, void*));
  struct wcp* p = wcp_of(pkt);
  struct wcp_run* r;
  HANDLE th;
  (void)status;
  if (already) *already = 0;
  if (!p || !post) return ST_INVALID_PARAM;
  __sync_add_and_fetch(&p->gen, 1);
  if (wait_one(target, 0) == 0) { /* ja sinalizado: vai agora */
    if (already) *already = 1;
    post(port, (DWORD)info, (uintptr_t)key, apc);
    return ST_OK;
  }
  r = (struct wcp_run*)wzalloc(sizeof(*r));
  if (!r) return ST_NO_MEMORY;
  r->p = p;
  r->gen = p->gen;
  r->port = port;
  r->target = target;
  r->key = (uintptr_t)key;
  r->apc = apc;
  r->info = info;
  th = new_thread((void*)wcp_thread, r);
  if (!th) {
    k_free(r);
    return ST_NO_MEMORY;
  }
  close_handle(th);
  return ST_OK;
}
static WINAPI long NtCancelWaitCompletionPacket(HANDLE pkt, uint8_t remove_signaled) {
  struct wcp* p = wcp_of(pkt);
  (void)remove_signaled;
  if (!p) return ST_INVALID_PARAM;
  __sync_add_and_fetch(&p->gen, 1);
  return ST_OK;
}

/* ---------- contexto de ativacao: um so, o do processo ---------- */
static WINAPI void* RtlActivateActivationContextUnsafeFast(void* frame, void* ctx) {
  (void)ctx;
  return frame;
}
static WINAPI void* RtlDeactivateActivationContextUnsafeFast(void* frame) { return frame; }
/* classe 1 (ActivationContextBasicInformation): {hActCtx, dwFlags}; o ativo e
 * o padrao do processo (nulo). O CoreMessagingXP aborta se falhar. */
static WINAPI long RtlQueryInformationActiveActivationContext(int cls, void* buf, size_t len, size_t* ret) {
  if (cls != 1) {
    if (ret) *ret = 0;
    return ST_NOT_FOUND;
  }
  if (ret) *ret = 16;
  if (!buf || len < 16) return ST_BUFFER_TOO_SMALL;
  memset(buf, 0, 16);
  return ST_OK;
}
static WINAPI void RtlReleaseActivationContext(void* ctx) { (void)ctx; }

/* ---------- WNF (notificacoes do sistema): nada publicado ---------- */
static WINAPI long NtQueryWnfStateData(const void* name, const void* type, const void* scope, DWORD* stamp, void* buf,
                                       DWORD* len) {
  (void)name; (void)type; (void)scope; (void)buf;
  if (stamp) *stamp = 0;
  if (len) *len = 0;
  return ST_OK;
}
static WINAPI long RtlSubscribeWnfStateChangeNotification(void** sub, uint64_t name, DWORD stamp, void* cb, void* ctx,
                                                          const void* type, DWORD ser, DWORD fl) {
  (void)name; (void)stamp; (void)cb; (void)ctx; (void)type; (void)ser; (void)fl;
  if (sub) *sub = (void*)(uintptr_t)0x5EB0u;
  return ST_OK;
}
static WINAPI long RtlUnsubscribeWnfStateChangeNotification(void* sub) {
  (void)sub;
  return ST_OK;
}

/* caminho dos objetos nomeados: o de um processo comum (sem AppContainer).
 * O UNICODE_STRING sai do wheap (o RtlFreeUnicodeString do misc.c solta). */
static WINAPI long RtlGetAppContainerNamedObjectPath(HANDLE tok, void* sid, uint8_t relative, uint8_t* us) {
  static const char p8[] = "\\Sessions\\1\\BaseNamedObjects";
  wchar16* b;
  unsigned i, n = sizeof(p8) - 1;
  (void)tok; (void)sid; (void)relative;
  if (!us) return ST_INVALID_PARAM;
  b = (wchar16*)wheap_alloc((n + 1) * 2);
  if (!b) return ST_NO_MEMORY;
  for (i = 0; i <= n; i++) b[i] = (wchar16)p8[i];
  *(uint16_t*)us = (uint16_t)(n * 2);
  *(uint16_t*)(us + 2) = (uint16_t)((n + 1) * 2);
  *(wchar16**)(us + 8) = b;
  return ST_OK;
}

/* ---------- familia do aparelho: desktop, Windows 11 22H2 ---------- */
static WINAPI void RtlGetDeviceFamilyInfoEnum(uint64_t* uap, DWORD* family, DWORD* form) {
  if (uap) *uap = (10ull << 48) | (0ull << 32) | (22621ull << 16);
  if (family) *family = 3; /* DEVICEFAMILYINFOENUM_DESKTOP */
  if (form) *form = 0;     /* DEVICEFAMILYDEVICEFORM_UNKNOWN */
}
static WINAPI DWORD RtlConvertDeviceFamilyInfoToString(DWORD* famlen, DWORD* formlen, wchar16* fam, wchar16* form) {
  static const char f8[] = "Windows.Desktop", d8[] = "Unknown";
  DWORD nf = sizeof(f8) * 2, nd = sizeof(d8) * 2, i;
  if (!famlen || !formlen) return (DWORD)ST_INVALID_PARAM;
  if (!fam || !form || *famlen < nf || *formlen < nd) {
    *famlen = nf;
    *formlen = nd;
    return (DWORD)ST_BUFFER_TOO_SMALL;
  }
  for (i = 0; i < sizeof(f8); i++) fam[i] = (wchar16)f8[i];
  for (i = 0; i < sizeof(d8); i++) form[i] = (wchar16)d8[i];
  *famlen = nf;
  *formlen = nd;
  return 0;
}

/* ---------- ntdll: o resto ---------- */
static WINAPI long NtPowerInformation(int level, void* in, DWORD inlen, void* out, DWORD outlen) {
  (void)level; (void)in; (void)inlen;
  if (out) memset(out, 0, outlen);
  return ST_OK;
}
static WINAPI long NtUnmapViewOfSection(HANDLE proc, void* base) {
  API(f, "UnmapViewOfFile", BOOL(WINAPI*)(void*));
  (void)proc;
  return f && f(base) ? ST_OK : ST_INVALID_PARAM;
}
static WINAPI DWORD DbgPrintEx(DWORD comp, DWORD level, const char* fmt, ...) {
  (void)comp; (void)level; (void)fmt;
  return 0;
}
static WINAPI DWORD DbgPrompt(const char* p, char* r, DWORD n) {
  (void)p;
  if (r && n) r[0] = 0;
  return 0;
}

/* ---------- carga atrasada pelo sistema (ResolveDelayLoadedAPI) ----------
 * IMAGE_DELAYLOAD_DESCRIPTOR: atributos, nome da DLL, handle, IAT, INT (RVAs).
 * O thunk pedido vira o endereco da funcao; se faltar, um stub que diz o nome. */
static WINAPI void* ResolveDelayLoadedAPI(uint8_t* base, const DWORD* desc, void* dllhook, void* syshook, void** thunk,
                                          DWORD fl) {
  API(ll, "LoadLibraryA", HANDLE(WINAPI*)(const char*));
  API(gpa, "GetProcAddress", void*(WINAPI*)(HANDLE, const char*));
  const char* dll = (const char*)(base + desc[1]);
  HANDLE* mod = (HANDLE*)(base + desc[2]);
  void** iat = (void**)(base + desc[3]);
  const uint64_t* in = (const uint64_t*)(base + desc[4]);
  size_t i = (size_t)(thunk - iat);
  const char* name;
  char ord[16];
  void* f = 0;
  (void)dllhook; (void)syshook; (void)fl;
  if (in[i] >> 63) {
    unsigned o = (unsigned)(in[i] & 0xFFFF);
    int k = 0, n;
    char t[8];
    ord[k++] = '#';
    n = 0;
    do {
      t[n++] = (char)('0' + o % 10);
      o /= 10;
    } while (o);
    while (n) ord[k++] = t[--n];
    ord[k] = 0;
    name = (const char*)(uintptr_t)(in[i] & 0xFFFF);
  } else {
    name = (const char*)(base + (uint32_t)in[i] + 2);
  }
  if (!*mod && ll) *mod = ll(dll);
  if (*mod && gpa) f = gpa(*mod, name);
  if (!f) {
    f = wine_make_stub(dll, (uintptr_t)name > 0xFFFF ? name : ord);
    wlog("carga atrasada sem a funcao (stub): ", (uintptr_t)name > 0xFFFF ? name : ord);
  }
  *thunk = f;
  return f;
}
static WINAPI void* DelayLoadFailureHook(const char* dll, const char* proc) {
  (void)dll; (void)proc;
  return 0;
}

/* ---------- kernel32 ---------- */
static WINAPI long AppPolicyGetWindowingModel(HANDLE tok, int* pol) {
  (void)tok;
  if (!pol) return 87;
  *pol = 2; /* AppPolicyWindowingModel_ClassicDesktop */
  return 0;
}
static WINAPI WORD FindAtomW(const wchar16* s) {
  (void)s;
  return 0;
}
static WINAPI HANDLE FindResourceExW(HANDLE mod, const wchar16* type, const wchar16* name, WORD lang) {
  API(f, "FindResourceW", HANDLE(WINAPI*)(HANDLE, const wchar16*, const wchar16*));
  (void)lang;
  return f ? f(mod, name, type) : 0;
}
static WINAPI WORD GetThreadUILanguage(void) { return 0x0409; }
static WINAPI BOOL SetProcessPreferredUILanguages(DWORD fl, const wchar16* l, DWORD* n) {
  (void)fl; (void)l;
  if (n) *n = 0;
  return 1;
}
static WINAPI DWORD OfferVirtualMemory(void* p, size_t n, int prio) {
  (void)p; (void)n; (void)prio;
  return 0;
}
static WINAPI DWORD ReclaimVirtualMemory(const void* p, size_t n) {
  (void)p; (void)n;
  return 0;
}
static WINAPI BOOL PulseEvent(HANDLE h) {
  API(se, "SetEvent", BOOL(WINAPI*)(HANDLE));
  API(re, "ResetEvent", BOOL(WINAPI*)(HANDLE));
  if (!se || !re) return 0;
  se(h);
  return re(h);
}
static WINAPI void InitOnceInitialize(void** once) {
  if (once) *once = 0;
}
static WINAPI BOOL SetWaitableTimerEx(HANDLE t, const int64_t* due, long period, void* cb, void* arg, void* ctx, DWORD tol) {
  API(f, "SetWaitableTimer", BOOL(WINAPI*)(HANDLE, const int64_t*, long, void*, void*, BOOL));
  (void)ctx; (void)tol;
  return f ? f(t, due, period, cb, arg, 0) : 0;
}
static WINAPI BOOL CallbackMayRunLong(void* inst) {
  (void)inst;
  return 1;
}
static WINAPI void TerminateProcessOnMemoryExhaustion(size_t n) {
  wlogx("TerminateProcessOnMemoryExhaustion ", n);
  wexit((int)0xC0000017);
}
/* api-ms-win-*: as que o WINE atende; ext-ms-win-*: ausentes */
static WINAPI long ApiSetQueryApiSetPresence(const void* name, uint8_t* present) {
  const uint16_t* s = (const uint16_t*)((const uint8_t*)name + 8); /* UNICODE_STRING: Length, Max, Buffer */
  const wchar16* b = *(wchar16* const*)s;
  if (!present) return ST_INVALID_PARAM;
  *present = b && b[0] == 'a';
  return ST_OK;
}
static WINAPI long IsDeveloperModeEnabled(BOOL* on) {
  if (on) *on = 0;
  return S_OK_;
}
static WINAPI long GetSystemMetadataPathForPackage(const wchar16* full, DWORD* n, wchar16* b) {
  (void)full; (void)n; (void)b;
  return 1168; /* ERROR_NOT_FOUND */
}
static WINAPI long GetEffectivePackageStatusForUserSid(const wchar16* full, void* sid, DWORD* st) {
  (void)full; (void)sid;
  if (st) *st = 0; /* PackageStatus_OK */
  return 0;
}

/* FindNLSStringEx: busca ordinal (com ou sem maiusculas) */
static wchar16 wlow(wchar16 c) { return c >= 'A' && c <= 'Z' ? (wchar16)(c + 32) : c; }
static WINAPI int FindNLSStringEx(const wchar16* loc, DWORD fl, const wchar16* src, int ns, const wchar16* val, int nv,
                                  int* found, void* ver, void* res, intptr_t h) {
  int i, k, ic = (fl & 0x11u) != 0; /* NORM_IGNORECASE / LINGUISTIC_IGNORECASE */
  int from_end = (fl & 0x00800000u) != 0, starts = (fl & 0x00100000u) != 0, ends = (fl & 0x00200000u) != 0;
  (void)loc; (void)ver; (void)res; (void)h;
  if (!src || !val) return -1;
  if (ns < 0) ns = (int)wstrlen16(src);
  if (nv < 0) nv = (int)wstrlen16(val);
  for (k = 0; k <= ns - nv; k++) {
    int at = from_end || ends ? ns - nv - k : k;
    if (starts && at != 0) break;
    if (ends && at != ns - nv) break;
    for (i = 0; i < nv; i++) {
      wchar16 a = src[at + i], b = val[i];
      if (ic) {
        a = wlow(a);
        b = wlow(b);
      }
      if (a != b) break;
    }
    if (i == nv) {
      if (found) *found = nv;
      return at;
    }
  }
  return -1;
}

/* ---------- caminhos (PathCch*) ---------- */
static long cch_copy(wchar16* out, size_t n, const wchar16* s) {
  size_t l = wstrlen16(s);
  if (l + 1 > n) {
    if (n) out[0] = 0;
    return (long)0x8007007A;
  }
  memcpy(out, s, (l + 1) * 2);
  return S_OK_;
}
static WINAPI long PathCchCombineEx(wchar16* out, size_t n, const wchar16* a, const wchar16* b, DWORD fl) {
  API(f, "PathCombineW", wchar16*(WINAPI*)(wchar16*, const wchar16*, const wchar16*));
  wchar16 t[1024];
  (void)fl;
  if (!out || !f) return E_INVALIDARG_;
  if (!f(t, a, b)) return E_INVALIDARG_;
  return cch_copy(out, n, t);
}
static WINAPI long PathCchCombine(wchar16* out, size_t n, const wchar16* a, const wchar16* b) {
  return PathCchCombineEx(out, n, a, b, 0);
}
static WINAPI long PathCchAppend(wchar16* path, size_t n, const wchar16* more) {
  return PathCchCombineEx(path, n, path, more, 0);
}

/* ---------- user32 ---------- */
#define DPI_V2 ((HANDLE)(intptr_t)-4) /* DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 */
static WINAPI BOOL IsGUIThread(BOOL convert) {
  (void)convert;
  return 1;
}
static WINAPI BOOL SendMessageCallbackW(HANDLE w, DWORD msg, uintptr_t wp, intptr_t lp, void* cb, uintptr_t data) {
  API(sm, "SendMessageW", intptr_t(WINAPI*)(HANDLE, DWORD, uintptr_t, intptr_t));
  intptr_t r;
  if (!sm) return 0;
  /* Sem callback e so um "acorde": entrega quando a thread voltar ao laco de
   * mensagens (como PostMessage), nao por dentro de quem chamou. O
   * CoreMessagingXP (WinUI 3) acorda o dispatcher assim (0x60, 5) no meio da
   * criacao da DispatcherQueue; entregue na hora, o procedimento dele achava
   * a thread ainda dentro do CoreMessaging e abortava (fail fast). */
  if (!cb) {
    API(pm, "PostMessageW", BOOL(WINAPI*)(HANDLE, DWORD, uintptr_t, intptr_t));
    return pm ? pm(w, msg, wp, lp) : 0;
  }
  r = sm(w, msg, wp, lp);
  if (cb) ((void(WINAPI*)(HANDLE, DWORD, uintptr_t, intptr_t))cb)(w, msg, data, r);
  return 1;
}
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
static WINAPI BOOL EnableMouseInPointer(BOOL on) {
  (void)on;
  wset_lasterr(120); /* ERROR_CALL_NOT_IMPLEMENTED: segue com WM_MOUSE* */
  return 0;
}
static WINAPI BOOL GetPointerInfo(DWORD id, void* info) {
  (void)id; (void)info;
  wset_lasterr(87);
  return 0;
}
static WINAPI BOOL GetPointerTouchInfo(DWORD id, void* info) {
  (void)id; (void)info;
  wset_lasterr(87);
  return 0;
}
static WINAPI BOOL GetPointerDeviceRects(HANDLE dev, void* r1, void* r2) {
  (void)dev; (void)r1; (void)r2;
  wset_lasterr(87);
  return 0;
}
static WINAPI BOOL GetPointerInputTransform(DWORD id, DWORD n, void* t) {
  (void)id; (void)n; (void)t;
  wset_lasterr(87);
  return 0;
}
static WINAPI BOOL EvaluateProximityToRect(const void* r, const void* in, void* out) {
  (void)r; (void)in; (void)out;
  return 0;
}
static WINAPI BOOL EvaluateProximityToPolygon(DWORD n, const void* p, const void* in, void* out) {
  (void)n; (void)p; (void)in; (void)out;
  return 0;
}
static WINAPI HANDLE FindWindowExA(HANDLE parent, HANDLE after, const char* cls, const char* title) {
  API(f, "FindWindowExW", HANDLE(WINAPI*)(HANDLE, HANDLE, const wchar16*, const wchar16*));
  wchar16* c = (uintptr_t)cls > 0xFFFF ? wdup8to16(cls) : (wchar16*)(uintptr_t)cls;
  wchar16* t = title ? wdup8to16(title) : 0;
  HANDLE r = f ? f(parent, after, c, t) : 0;
  if ((uintptr_t)cls > 0xFFFF) k_free(c);
  k_free(t);
  return r;
}
static WINAPI int CopyAcceleratorTableW(HANDLE h, void* dst, int n) {
  (void)h; (void)dst; (void)n;
  return 0;
}
static WINAPI BOOL IsWindowInDestroy(HANDLE w) {
  (void)w;
  return 0;
}
static WINAPI BOOL GetWindowBand(HANDLE w, DWORD* band) {
  (void)w;
  if (band) *band = 1; /* ZBID_DESKTOP */
  return 1;
}
static WINAPI BOOL SetWindowCompositionAttribute(HANDLE w, void* data) {
  (void)w; (void)data;
  return 0;
}
static WINAPI BOOL GetIconInfoExW(HANDLE icon, void* info) {
  (void)icon; (void)info;
  return 0;
}
static WINAPI BOOL ImmDisableLegacyIME(void) { return 1; }

/* ---------- gdi32 / D3DKMT: sem kernel grafico do Windows ---------- */
static WINAPI long D3DKMTOpenAdapterFromLuid(void* a) {
  wlog("sem suporte: ", "D3DKMTOpenAdapterFromLuid");
  (void)a;
  return ST_NOT_SUPPORTED;
}
static WINAPI long D3DKMTCloseAdapter(void* a) {
  (void)a;
  return ST_OK;
}
static WINAPI long D3DKMTQueryAdapterInfo(void* a) {
  wlog("sem suporte: ", "D3DKMTQueryAdapterInfo");
  (void)a;
  return ST_NOT_SUPPORTED;
}
static WINAPI long D3DKMTEscape(void* a) {
  wlog("sem suporte: ", "D3DKMTEscape");
  (void)a;
  return ST_NOT_SUPPORTED;
}
static WINAPI DWORD GdiEntry13(void) { return 0; }
static WINAPI int StartPage(HANDLE dc) {
  (void)dc;
  return 0;
}
static WINAPI int EndPage(HANDLE dc) {
  (void)dc;
  return 0;
}

/* ---------- energia, telemetria, recursos do shcore ---------- */
static WINAPI DWORD PowerSettingRegisterNotification(const void* guid, DWORD fl, void* rcpt, void** h) {
  (void)guid; (void)fl; (void)rcpt;
  if (h) *h = (void*)(uintptr_t)0x9E0u;
  return 0;
}
static WINAPI DWORD PowerSettingUnregisterNotification(void* h) {
  (void)h;
  return 0;
}
static WINAPI DWORD RegisterTraceGuidsW(void* cb, void* ctx, const void* guid, DWORD n, void* reg, const wchar16* a,
                                        const wchar16* b, uint64_t* h) {
  (void)cb; (void)ctx; (void)guid; (void)n; (void)reg; (void)a; (void)b;
  if (h) *h = 0x7E0;
  return 0;
}
static WINAPI DWORD UnregisterTraceGuids(uint64_t h) {
  (void)h;
  return 0;
}
static WINAPI DWORD TraceEvent(uint64_t h, void* ev) {
  (void)h; (void)ev;
  return 0;
}
static WINAPI DWORD TraceMessage(uint64_t h, DWORD fl, const void* guid, WORD num, ...) {
  (void)h; (void)fl; (void)guid; (void)num;
  return 0;
}
static WINAPI uint64_t GetTraceLoggerHandle(void* buf) {
  (void)buf;
  wset_lasterr(87);
  return (uint64_t)-1;
}
static WINAPI DWORD GetTraceEnableFlags(uint64_t h) {
  (void)h;
  return 0;
}
static WINAPI uint8_t GetTraceEnableLevel(uint64_t h) {
  (void)h;
  return 0;
}
static WINAPI long RegOpenKeyW(uintptr_t key, const wchar16* sub, uintptr_t* out) {
  API(f, "RegOpenKeyExW", long(WINAPI*)(uintptr_t, const wchar16*, DWORD, DWORD, uintptr_t*));
  return f ? f(key, sub, 0, 0x2001Fu /* KEY_READ|KEY_WRITE */, out) : 2;
}
static WINAPI int GetFeatureEnabledState(DWORD id, int stage) {
  (void)id; (void)stage;
  return 0; /* FEATURE_ENABLED_STATE_DEFAULT */
}
static WINAPI void RecordFeatureUsage(DWORD id, DWORD kind, DWORD add, const char* origin) {
  (void)id; (void)kind; (void)add; (void)origin;
}
static WINAPI void SubscribeFeatureStateChangeNotification(void** sub, void* cb, void* ctx) {
  (void)cb; (void)ctx;
  if (sub) *sub = (void*)(uintptr_t)0xFEA0u;
}
static WINAPI void UnsubscribeFeatureStateChangeNotification(void* sub) { (void)sub; }

/* ---------- COM, URL, tema, acessibilidade: ausentes ---------- */
static WINAPI long CoImpersonateClient(void) {
  wthread_impersonate(1);
  return S_OK_;
}
static WINAPI long CoRevertToSelf(void) {
  wthread_impersonate(0);
  return S_OK_;
}
static WINAPI void* CoTaskMemRealloc(void* p, size_t n) { return wheap_realloc(p, n); }
static WINAPI long CreateBindCtx(DWORD r, void** out) {
  (void)r;
  if (out) *out = 0;
  return E_NOTIMPL_;
}
static WINAPI long SHGetIDListFromObject(void* unk, void** out) {
  (void)unk;
  if (out) *out = 0;
  return E_NOTIMPL_;
}
static WINAPI long PathCreateFromUrlW(const wchar16* url, wchar16* path, DWORD* n, DWORD r) {
  (void)url; (void)path; (void)n; (void)r;
  return E_INVALIDARG_;
}
static WINAPI long UrlCanonicalizeW(const wchar16* url, wchar16* out, DWORD* n, DWORD fl) {
  (void)fl;
  if (!url || !out || !n) return E_INVALIDARG_;
  if (cch_copy(out, *n, url) != S_OK_) {
    *n = (DWORD)wstrlen16(url) + 1;
    return E_POINTER_;
  }
  *n = (DWORD)wstrlen16(url);
  return S_OK_;
}
static WINAPI long UrlCombineW(const wchar16* base, const wchar16* rel, wchar16* out, DWORD* n, DWORD fl) {
  (void)base; (void)fl;
  return UrlCanonicalizeW(rel, out, n, 0);
}
static WINAPI long UrlCreateFromPathW(const wchar16* path, wchar16* url, DWORD* n, DWORD r) {
  (void)path; (void)url; (void)n; (void)r;
  return E_INVALIDARG_;
}
static WINAPI long CreateIUriBuilder(void* uri, DWORD fl, uintptr_t r, void** out) {
  (void)uri; (void)fl; (void)r;
  if (out) *out = 0;
  return E_NOTIMPL_;
}
static WINAPI long CreateURLMonikerEx(void* ctx, const wchar16* url, void** out, DWORD fl) {
  (void)ctx; (void)url; (void)fl;
  if (out) *out = 0;
  return E_NOTIMPL_;
}
static WINAPI long RegisterBindStatusCallback(void* bc, void* cb, void** prev, DWORD r) {
  (void)bc; (void)cb; (void)r;
  if (prev) *prev = 0;
  return E_NOTIMPL_;
}
static WINAPI long DrawThemeTextEx(HANDLE t, HANDLE dc, int p, int s, const wchar16* txt, int n, DWORD fl, void* r,
                                   const void* o) {
  (void)t; (void)dc; (void)p; (void)s; (void)txt; (void)n; (void)fl; (void)r; (void)o;
  return E_NOTIMPL_;
}
static WINAPI long SetWindowThemeAttribute(HANDLE w, int type, void* attr, DWORD n) {
  (void)w; (void)type; (void)attr; (void)n;
  return S_OK_;
}
static WINAPI long GetThemeAnimationProperty(HANDLE t, int sb, int tg, int prop, void* v, DWORD n, DWORD* out) {
  (void)t; (void)sb; (void)tg; (void)prop; (void)v; (void)n;
  if (out) *out = 0;
  return E_NOTIMPL_;
}
static WINAPI long GetThemeAnimationTransform(HANDLE t, int sb, int tg, DWORD i, void* tr, DWORD n, DWORD* out) {
  (void)t; (void)sb; (void)tg; (void)i; (void)tr; (void)n;
  if (out) *out = 0;
  return E_NOTIMPL_;
}
static WINAPI long GetThemeTimingFunction(HANDLE t, int id, void* f, DWORD n, DWORD* out) {
  (void)t; (void)id; (void)f; (void)n;
  if (out) *out = 0;
  return E_NOTIMPL_;
}
static WINAPI BOOL UiaClientsAreListening(void) { return 0; }
static WINAPI int UiaLookupId(int type, const void* guid) {
  (void)type; (void)guid;
  return 0;
}
static WINAPI long UiaRaiseNotificationEvent(void* p, int k, int pr, void* a, void* b) {
  (void)p; (void)k; (void)pr; (void)a; (void)b;
  return S_OK_;
}
static WINAPI long UiaRaiseTextEditTextChangedEvent(void* p, int t, void* a) {
  (void)p; (void)t; (void)a;
  return S_OK_;
}
static WINAPI long IsErrorPropagationEnabled(void) { return 0; }
static WINAPI long RoReportFailedDelegate(void* d, void* info) {
  (void)d; (void)info;
  return S_OK_;
}
static WINAPI long Windowing_DllGetActivationFactory(void* cls, void** out) {
  (void)cls;
  if (out) *out = 0;
  return (long)0x80040111; /* CLASS_E_CLASSNOTAVAILABLE */
}

/* ---------- marshaler livre de threads: o objeto agregado so responde ao
 * IMarshal, usado quando o objeto passa entre apartamentos (o SODOS nao tem) */
static WINAPI long CoCreateFreeThreadedMarshaler(void* outer, void** out) {
  struct comobj* o;
  (void)outer;
  if (!out) return E_POINTER_;
  o = com_new("FreeThreadedMarshaler", 0, 0);
  if (!o) return E_OUTOFMEMORY_;
  o->plain = 1;
  *out = o;
  return S_OK_;
}

/* StringFromCLSID: "{XXXXXXXX-...}" em maiusculas, do CoTaskMemAlloc */
static WINAPI long StringFromCLSID(const uint8_t* g, wchar16** out) {
  static const char hx[] = "0123456789ABCDEF";
  static const int order[] = {3, 2, 1, 0, -1, 5, 4, -1, 7, 6, -1, 8, 9, -1, 10, 11, 12, 13, 14, 15};
  wchar16* s;
  int i, o = 0;
  if (!g || !out) return E_INVALIDARG_;
  s = (wchar16*)wheap_alloc(39 * 2);
  if (!s) return E_OUTOFMEMORY_;
  s[o++] = '{';
  for (i = 0; i < (int)(sizeof(order) / sizeof(order[0])); i++) {
    if (order[i] < 0) {
      s[o++] = '-';
    } else {
      s[o++] = (wchar16)hx[g[order[i]] >> 4];
      s[o++] = (wchar16)hx[g[order[i]] & 15];
    }
  }
  s[o++] = '}';
  s[o] = 0;
  *out = s;
  return S_OK_;
}
static WINAPI long CreateUri(const wchar16* uri, DWORD fl, uintptr_t r, void** out) {
  (void)uri; (void)fl; (void)r;
  if (out) *out = 0;
  return E_NOTIMPL_;
}

/* ---------- rpcrt4: UUID em texto (minusculas, como o Windows) ---------- */
static WINAPI long UuidToStringW(const uint8_t* g, wchar16** out) {
  static const char hx[] = "0123456789abcdef";
  static const int order[] = {3, 2, 1, 0, -1, 5, 4, -1, 7, 6, -1, 8, 9, -1, 10, 11, 12, 13, 14, 15};
  wchar16* s;
  int i, o = 0;
  if (!g || !out) return 87;
  s = (wchar16*)wheap_alloc(37 * 2);
  if (!s) return 14; /* RPC_S_OUT_OF_MEMORY */
  for (i = 0; i < (int)(sizeof(order) / sizeof(order[0])); i++) {
    if (order[i] < 0) {
      s[o++] = '-';
    } else {
      s[o++] = (wchar16)hx[g[order[i]] >> 4];
      s[o++] = (wchar16)hx[g[order[i]] & 15];
    }
  }
  s[o] = 0;
  *out = s;
  return 0;
}
static WINAPI long RpcStringFreeW(wchar16** s) {
  if (s && *s) {
    wheap_free(*s);
    *s = 0;
  }
  return 0;
}

/* ---------- CRT (ms_abi) ---------- */
static WCDECL void u_invoke_watson(const wchar16* e, const wchar16* f, const wchar16* file, unsigned line, uintptr_t r) {
  (void)e; (void)f; (void)file; (void)line; (void)r;
  wlog("_invoke_watson: parametro invalido na CRT", "");
  wexit((int)0xC0000409);
}
static WCDECL void* u_recalloc(void* p, size_t c, size_t n) {
  API(rl, "realloc", void*(WCDECL*)(void*, size_t));
  API(ms, "_msize", size_t(WCDECL*)(void*));
  size_t old = p && ms ? ms(p) : 0, sz = c * n;
  uint8_t* q;
  if ((c && sz / c != n) || (p && !ms)) return 0;
  q = rl ? (uint8_t*)rl(p, sz) : 0;
  if (q && sz > old) memset(q + old, 0, sz - old);
  return q;
}
static WCDECL double u_wtof(const wchar16* s) {
  API(f, "wcstod", double(WCDECL*)(const wchar16*, wchar16**));
  return f ? f(s, 0) : 0;
}
static WCDECL float u_wcstof(const wchar16* s, wchar16** end) {
  API(f, "wcstod", double(WCDECL*)(const wchar16*, wchar16**));
  return f ? (float)f(s, end) : 0;
}
static WCDECL int u_ultow_s(unsigned long v, wchar16* b, size_t n, int radix) {
  char t[40];
  int k = 0;
  size_t i;
  if (!b || radix < 2 || radix > 36) return 22; /* EINVAL */
  do {
    unsigned d = (unsigned)(v % (unsigned)radix);
    t[k++] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
    v /= (unsigned)radix;
  } while (v);
  if ((size_t)k + 1 > n) {
    if (n) b[0] = 0;
    return 34; /* ERANGE */
  }
  for (i = 0; k; i++) b[i] = (wchar16)t[--k];
  b[i] = 0;
  return 0;
}
static WCDECL int u_wsplitpath_s(const wchar16* p, wchar16* drv, size_t nd, wchar16* dir, size_t ndir, wchar16* fn,
                                 size_t nf, wchar16* ext, size_t ne) {
  size_t len, i, d0 = 0, slash = 0, dot;
  int has_slash = 0;
  if (!p) return 22;
  len = wstrlen16(p);
  if (len >= 2 && p[1] == ':') d0 = 2;
  for (i = d0; i < len; i++)
    if (p[i] == '\\' || p[i] == '/') {
      slash = i + 1;
      has_slash = 1;
    }
  if (!has_slash) slash = d0;
  dot = len;
  for (i = len; i > slash; i--)
    if (p[i - 1] == '.') {
      dot = i - 1;
      break;
    }
#define PART(dst, n, s, e)                         \
  if (dst) {                                       \
    if ((size_t)((e) - (s)) + 1 > (n)) return 34; \
    memcpy(dst, p + (s), ((e) - (s)) * 2);         \
    (dst)[(e) - (s)] = 0;                          \
  }
  PART(drv, nd, 0, d0);
  PART(dir, ndir, d0, slash);
  PART(fn, nf, slash, dot);
  PART(ext, ne, dot, len);
#undef PART
  return 0;
}
static WCDECL short u_fdclass(float f) {
  uint32_t u;
  memcpy(&u, &f, 4);
  if ((u & 0x7F800000u) == 0x7F800000u) return (u & 0x7FFFFFu) ? 2 : 1; /* FP_NAN : FP_INFINITE */
  if (!(u & 0x7FFFFFFFu)) return 0;                                    /* FP_ZERO */
  return (u & 0x7F800000u) ? -1 : -2;                                  /* FP_NORMAL : FP_SUBNORMAL */
}
static WCDECL short u_ldclass(double d) {
  uint64_t u;
  memcpy(&u, &d, 8);
  if ((u & 0x7FF0000000000000ull) == 0x7FF0000000000000ull) return (u & 0xFFFFFFFFFFFFFull) ? 2 : 1;
  if (!(u & 0x7FFFFFFFFFFFFFFFull)) return 0;
  return (u & 0x7FF0000000000000ull) ? -1 : -2;
}
static WCDECL float u_fmaxf(float a, float b) { return a != a ? b : b != b ? a : a > b ? a : b; }
static WCDECL float u_fminf(float a, float b) { return a != a ? b : b != b ? a : a < b ? a : b; }
static WCDECL float u_nextafterf(float x, float y) {
  uint32_t u;
  if (x != x || y != y) return x + y;
  if (x == y) return y;
  if (x == 0) {
    u = 1;
    memcpy(&x, &u, 4);
    return y > 0 ? x : -x;
  }
  memcpy(&u, &x, 4);
  if ((x < y) == (x > 0)) u++;
  else u--;
  memcpy(&x, &u, 4);
  return x;
}

/* __stdio_common_vswscanf: o texto e o formato em UTF-8 e o sscanf estreito.
 * Serve para numeros (%d %x %f...); %s, %c e %[ escreveriam texto estreito
 * num buffer largo: esses nao. */
typedef char* msva;
static WCDECL int u_vswscanf(uint64_t opt, const wchar16* in, size_t len, const wchar16* fmt, void* loc, msva ap) {
  API(f, "__stdio_common_vsscanf", int(WCDECL*)(uint64_t, const char*, size_t, const char*, void*, msva));
  wchar16* tin = 0;
  char *i8, *f8;
  const wchar16* p;
  int r = -1;
  for (p = fmt; p && *p; p++)
    if (*p == '%') {
      const wchar16* q = p + 1;
      while (*q && (*q == '*' || (*q >= '0' && *q <= '9') || *q == 'l' || *q == 'h' || *q == 'L' || *q == 'I' ||
                    *q == 'z' || *q == 'j' || *q == 't'))
        q++;
      if (*q == 's' || *q == 'c' || *q == '[' || *q == 'S' || *q == 'C') {
        wlog("swscanf: conversao de texto que o WINE nao faz", "");
        return 0;
      }
      if (*q == '%') p = q;
    }
  if (!f || !in || !fmt) return -1;
  if (len != (size_t)-1) {
    tin = (wchar16*)k_malloc((unsigned)(len + 1) * 2);
    if (!tin) return -1;
    memcpy(tin, in, len * 2);
    tin[len] = 0;
    in = tin;
  }
  i8 = wdup16to8(in);
  f8 = wdup16to8(fmt);
  if (i8 && f8) r = f(opt, i8, (size_t)-1, f8, loc, ap);
  k_free(i8);
  k_free(f8);
  k_free(tin);
  return r;
}

#define S(n) {#n, (void*)n}
#define N(name, fn) {name, (void*)fn}
const struct wine_sym winui_syms[] = {
    S(NtCreateWaitCompletionPacket), S(NtAssociateWaitCompletionPacket), S(NtCancelWaitCompletionPacket),
    S(StringFromCLSID), S(CreateUri), S(RtlGetAppContainerNamedObjectPath), N("__stdio_common_vswscanf", u_vswscanf),
    N("__chkstk", winui_chkstk),
    S(RtlInitializeGenericTable), S(RtlInsertElementGenericTable), S(RtlLookupElementGenericTable),
    S(RtlDeleteElementGenericTable), S(RtlEnumerateGenericTableWithoutSplaying), S(RtlGetElementGenericTable),
    S(RtlNumberGenericTableElements), S(RtlCreateHeap), S(RtlAllocateHeap), S(RtlFreeHeap), S(RtlDestroyHeap),
    S(RtlAcquireSRWLockExclusive), S(RtlReleaseSRWLockExclusive), S(RtlWakeAllConditionVariable),
    S(RtlSleepConditionVariableSRW), S(AllocateLocallyUniqueId), S(ZwAllocateLocallyUniqueId),
    S(NtCreateIoCompletion), S(NtSetIoCompletionEx), S(NtRemoveIoCompletionEx), S(NtAllocateReserveObject),
    S(RtlActivateActivationContextUnsafeFast),
    S(RtlDeactivateActivationContextUnsafeFast), S(RtlQueryInformationActiveActivationContext),
    S(RtlReleaseActivationContext), S(NtQueryWnfStateData), S(RtlSubscribeWnfStateChangeNotification),
    S(RtlUnsubscribeWnfStateChangeNotification), S(RtlGetDeviceFamilyInfoEnum), S(RtlConvertDeviceFamilyInfoToString),
    S(NtPowerInformation), S(NtUnmapViewOfSection), S(DbgPrintEx), S(DbgPrompt), S(ResolveDelayLoadedAPI),
    S(DelayLoadFailureHook), S(AppPolicyGetWindowingModel), S(FindAtomW), S(FindResourceExW), S(GetThreadUILanguage),
    S(SetProcessPreferredUILanguages), S(OfferVirtualMemory), S(ReclaimVirtualMemory), S(PulseEvent),
    S(InitOnceInitialize), S(SetWaitableTimerEx), S(CallbackMayRunLong), S(TerminateProcessOnMemoryExhaustion),
    S(ApiSetQueryApiSetPresence), S(IsDeveloperModeEnabled), S(GetSystemMetadataPathForPackage),
    S(GetEffectivePackageStatusForUserSid), S(FindNLSStringEx), S(PathCchCombineEx), S(PathCchCombine),
    S(PathCchAppend), S(IsGUIThread), S(SendMessageCallbackW), S(GetThreadDpiAwarenessContext),
    S(SetThreadDpiAwarenessContext), S(GetWindowDpiAwarenessContext), S(AreDpiAwarenessContextsEqual),
    S(GetAwarenessFromDpiAwarenessContext), S(EnableMouseInPointer), S(GetPointerInfo), S(GetPointerTouchInfo),
    S(GetPointerDeviceRects), S(GetPointerInputTransform), S(EvaluateProximityToRect), S(EvaluateProximityToPolygon),
    S(FindWindowExA), S(CopyAcceleratorTableW), S(IsWindowInDestroy), S(GetWindowBand),
    S(SetWindowCompositionAttribute), S(GetIconInfoExW), S(ImmDisableLegacyIME), S(D3DKMTOpenAdapterFromLuid),
    S(D3DKMTCloseAdapter), S(D3DKMTQueryAdapterInfo), S(D3DKMTEscape), S(GdiEntry13), S(StartPage), S(EndPage),
    S(PowerSettingRegisterNotification), S(PowerSettingUnregisterNotification), S(RegisterTraceGuidsW),
    S(UnregisterTraceGuids), S(TraceEvent), S(TraceMessage), S(GetTraceLoggerHandle), S(GetTraceEnableFlags),
    S(GetTraceEnableLevel), S(RegOpenKeyW), S(GetFeatureEnabledState), S(RecordFeatureUsage),
    S(SubscribeFeatureStateChangeNotification), S(UnsubscribeFeatureStateChangeNotification), S(CoImpersonateClient),
    S(CoRevertToSelf), S(CoTaskMemRealloc), S(CreateBindCtx), S(SHGetIDListFromObject), S(PathCreateFromUrlW),
    S(UrlCanonicalizeW), S(UrlCombineW), S(UrlCreateFromPathW), S(CreateIUriBuilder), S(CreateURLMonikerEx),
    S(RegisterBindStatusCallback), S(DrawThemeTextEx), S(SetWindowThemeAttribute), S(GetThemeAnimationProperty),
    S(GetThemeAnimationTransform), S(GetThemeTimingFunction), S(UiaClientsAreListening), S(UiaLookupId),
    S(UiaRaiseNotificationEvent), S(UiaRaiseTextEditTextChangedEvent),
   
    S(IsErrorPropagationEnabled), S(RoReportFailedDelegate),
    S(Windowing_DllGetActivationFactory), S(UuidToStringW), S(RpcStringFreeW), S(CoCreateFreeThreadedMarshaler),
   
   
   
    N("_invoke_watson", u_invoke_watson), N("_recalloc", u_recalloc), N("_wtof", u_wtof), N("wcstof", u_wcstof),
    N("_ultow_s", u_ultow_s), N("_wsplitpath_s", u_wsplitpath_s), N("_fdclass", u_fdclass), N("_ldclass", u_ldclass),
    N("fmaxf", u_fmaxf), N("fminf", u_fminf), N("nextafterf", u_nextafterf),
    {0, 0}};
