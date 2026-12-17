/*
 * dotnet.c - O que o runtime do .NET 8 (coreclr.dll, clrgc.dll, hostfxr) pede
 * ao kernel32, ole32 e advapi32 e o WINE.DLL ainda nao tinha. Primeiro
 * cliente: o WhatsApp Desktop (apphost self-contained com WinUI 3).
 *
 *   - timer do threadpool (CreateThreadpoolTimer...): o tiering do JIT
 *     agenda a recompilacao por ele; aqui cada timer tem uma thread propria
 *   - CONTEXT com XState (InitializeContext, CopyContext...): o SODOS nao
 *     anuncia estado AVX, entao e o CONTEXT simples de 1232 bytes
 *   - NUMA e grupos de processadores: um no, um grupo
 *   - SignalObjectAndWait, CoWaitForMultipleHandles
 *   - marshaling COM e contexto de objeto: "COM nao iniciado", que o runtime
 *     aceita (cookie de contexto 0)
 *   - log de eventos: o .NET grava ali o motivo de um erro fatal; aqui vai
 *     para a serial
 *
 * O SuspendThread continua recusado (obj.c): o GC espera cada thread chegar
 * sozinha a um ponto seguro (chamada nativa, espera).
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"

#define S_OK_ 0
#define E_NOTIMPL_ ((long)0x80004001)
#define CO_E_NOTINITIALIZED_ ((long)0x800401F0)
#define RPC_S_CALLPENDING_ ((long)0x80010115)
#define WAIT_TIMEOUT_ 258u
#define WAIT_FAILED_ 0xFFFFFFFFu
#define CTX_BYTES 1232 /* CONTEXT x64 */

uint64_t wfiletime_now(void);

#define API(var, name, type)                          \
  static __typeof__(type) var;                        \
  if (!var) var = (type)builtin_lookup(name)

/* ---------- timer do threadpool ---------- */
typedef void(WINAPI* tp_timer_cb)(void* inst, void* ctx, void* timer);
struct tptimer {
  tp_timer_cb cb;
  void* ctx;
  HANDLE ev;            /* acorda a thread: rearmado, cancelado ou fechado */
  HANDLE thread;
  volatile uint64_t due; /* GetTickCount64 do proximo disparo */
  volatile DWORD period;
  volatile int armed;
  volatile int closing;
  uint64_t inst;         /* PTP_CALLBACK_INSTANCE de mentira */
};

static uint64_t tick_ms(void) {
  API(f, "GetTickCount64", uint64_t(WINAPI*)(void));
  return f ? f() : 0;
}
static BOOL set_event(HANDLE h) {
  API(f, "SetEvent", BOOL(WINAPI*)(HANDLE));
  return f ? f(h) : 0;
}
static DWORD wait_one(HANDLE h, DWORD ms, BOOL alert) {
  API(f, "WaitForSingleObjectEx", DWORD(WINAPI*)(HANDLE, DWORD, BOOL));
  return f ? f(h, ms, alert) : WAIT_FAILED_;
}
static BOOL close_handle(HANDLE h) {
  API(f, "CloseHandle", BOOL(WINAPI*)(HANDLE));
  return f ? f(h) : 0;
}

static WINAPI DWORD tptimer_thread(void* arg) {
  struct tptimer* t = (struct tptimer*)arg;
  while (!t->closing) {
    uint64_t now, due;
    if (!t->armed) {
      wait_one(t->ev, 0xFFFFFFFFu, 0);
      continue;
    }
    now = tick_ms();
    due = t->due;
    if (now >= due) {
      if (t->period)
        t->due = now + t->period;
      else
        t->armed = 0;
      t->cb(&t->inst, t->ctx, t);
      continue;
    }
    wait_one(t->ev, (DWORD)(due - now > 0xFFFFFFF0u ? 0xFFFFFFF0u : due - now), 0);
  }
  close_handle(t->ev);
  close_handle(t->thread);
  k_free(t);
  return 0;
}
static WINAPI void* CreateThreadpoolTimer(void* cb, void* ctx, void* env) {
  struct tptimer* t;
  API(mkev, "CreateEventW", HANDLE(WINAPI*)(void*, BOOL, BOOL, const wchar16*));
  (void)env;
  if (!cb || !mkev) return 0;
  t = (struct tptimer*)wzalloc(sizeof(*t));
  if (!t) return 0;
  t->cb = (tp_timer_cb)cb;
  t->ctx = ctx;
  t->ev = mkev(0, 0, 0, 0); /* auto-reset */
  if (!t->ev) {
    k_free(t);
    return 0;
  }
  return t;
}
/* due: nulo cancela; negativo = relativo em 100 ns; positivo = FILETIME absoluto */
static WINAPI void SetThreadpoolTimer(void* timer, const int64_t* due, DWORD period, DWORD window) {
  struct tptimer* t = (struct tptimer*)timer;
  (void)window;
  if (!t || t->closing) return;
  if (!due) {
    t->armed = 0;
    set_event(t->ev);
    return;
  }
  {
    int64_t ms;
    if (*due < 0)
      ms = -*due / 10000;
    else if (*due == 0)
      ms = 0;
    else
      ms = (*due - (int64_t)wfiletime_now()) / 10000;
    if (ms < 0) ms = 0;
    t->due = tick_ms() + (uint64_t)ms;
  }
  t->period = period;
  t->armed = 1;
  if (!t->thread) {
    API(mkth, "CreateThread", HANDLE(WINAPI*)(void*, size_t, void*, void*, DWORD, DWORD*));
    if (mkth) t->thread = mkth(0, 0, (void*)tptimer_thread, t, 0, 0);
  }
  set_event(t->ev);
}
static WINAPI BOOL IsThreadpoolTimerSet(void* timer) {
  struct tptimer* t = (struct tptimer*)timer;
  return t && t->armed;
}
static WINAPI void WaitForThreadpoolTimerCallbacks(void* timer, BOOL cancel) {
  struct tptimer* t = (struct tptimer*)timer;
  if (t && cancel) t->armed = 0;
}
static WINAPI void CloseThreadpoolTimer(void* timer) {
  struct tptimer* t = (struct tptimer*)timer;
  if (!t) return;
  t->armed = 0;
  if (!t->thread) {
    close_handle(t->ev);
    k_free(t);
    return;
  }
  t->closing = 1; /* a thread solta tudo ao sair */
  set_event(t->ev);
}

/* ---------- CONTEXT e XState ---------- */
#ifndef __i386__ /* CONTEXT de x64; o WINE32 fica sem (o .NET Framework 32 nao pede) */
static WINAPI uint64_t GetEnabledXStateFeatures(void) { return 3; } /* x87 e SSE: sem AVX no CONTEXT */
static WINAPI BOOL SetXStateFeaturesMask(void* ctx, uint64_t mask) {
  (void)ctx;
  return (mask & ~3ull) == 0;
}
static WINAPI void* LocateXStateFeature(uint8_t* ctx, DWORD id, DWORD* len) {
  if (!ctx || id > 1) return 0; /* AVX e outros: nao ha */
  if (len) *len = id == 0 ? 160 : 256;
  return ctx + 0x100 + (id == 0 ? 0 : 160); /* FltSave (XSAVE_FORMAT) */
}
/* InitializeContext: sem buffer diz o tamanho (com folga para alinhar a 16) */
static WINAPI BOOL InitializeContext(void* buf, DWORD flags, void** ctx, DWORD* len) {
  uint8_t* c;
  if (!len) return 0;
  if (!buf || *len < CTX_BYTES + 15) {
    *len = CTX_BYTES + 15;
    wset_lasterr(ERROR_INSUFFICIENT_BUFFER);
    return 0;
  }
  c = (uint8_t*)(((uintptr_t)buf + 15) & ~(uintptr_t)15);
  memset(c, 0, CTX_BYTES);
  *(DWORD*)(c + 0x30) = flags & ~0x40u; /* CONTEXT_XSTATE nao vale aqui */
  if (ctx) *ctx = c;
  return 1;
}
static WINAPI BOOL InitializeContext2(void* buf, DWORD flags, void** ctx, DWORD* len, uint64_t mask) {
  (void)mask;
  return InitializeContext(buf, flags, ctx, len);
}
static WINAPI BOOL CopyContext(uint8_t* dst, DWORD flags, const uint8_t* src) {
  if (!dst || !src) return 0;
  memcpy(dst + 0x34, src + 0x34, CTX_BYTES - 0x34); /* da ContextFlags em diante, menos as Home */
  *(DWORD*)(dst + 0x30) = flags & ~0x40u;
  return 1;
}

#endif

/* ---------- NUMA e grupos ---------- */
struct proc_number {
  uint16_t group;
  uint8_t number;
  uint8_t reserved;
};
static WINAPI void GetCurrentProcessorNumberEx(struct proc_number* p) {
  API(f, "GetCurrentProcessorNumber", DWORD(WINAPI*)(void));
  if (!p) return;
  p->group = 0;
  p->number = (uint8_t)(f ? f() : 0);
  p->reserved = 0;
}
static WINAPI BOOL GetNumaHighestNodeNumber(DWORD* n) {
  if (n) *n = 0;
  return 1;
}
static WINAPI BOOL GetNumaProcessorNodeEx(const struct proc_number* p, uint16_t* node) {
  (void)p;
  if (node) *node = 0;
  return 1;
}
static WINAPI BOOL GetProcessGroupAffinity(HANDLE h, uint16_t* count, uint16_t* groups) {
  (void)h;
  if (!count) return 0;
  if (*count < 1 || !groups) {
    *count = 1;
    wset_lasterr(ERROR_INSUFFICIENT_BUFFER);
    return 0;
  }
  *count = 1;
  groups[0] = 0;
  return 1;
}
static WINAPI BOOL GetThreadIdealProcessorEx(HANDLE h, struct proc_number* p) {
  (void)h;
  if (p) memset(p, 0, sizeof(*p));
  return 1;
}
static WINAPI BOOL SetThreadIdealProcessorEx(HANDLE h, const struct proc_number* p, struct proc_number* prev) {
  (void)h;
  (void)p;
  if (prev) memset(prev, 0, sizeof(*prev));
  return 1;
}
struct group_affinity {
  uint64_t mask;
  uint16_t group;
  uint16_t reserved[3];
};
static WINAPI BOOL SetThreadGroupAffinity(HANDLE h, const struct group_affinity* ga, struct group_affinity* prev) {
  API(f, "SetThreadAffinityMask", uintptr_t(WINAPI*)(HANDLE, uintptr_t));
  uintptr_t old = 0;
  if (!ga || ga->group) return 0;
  if (f) old = f(h, (uintptr_t)ga->mask);
  if (prev) {
    memset(prev, 0, sizeof(*prev));
    prev->mask = old ? old : ~(uint64_t)0;
  }
  return 1;
}
static WINAPI void* VirtualAllocExNuma(HANDLE proc, void* addr, size_t size, DWORD type, DWORD prot, DWORD node) {
  API(f, "VirtualAllocEx", void*(WINAPI*)(HANDLE, void*, size_t, DWORD, DWORD));
  (void)node;
  return f ? f(proc, addr, size, type, prot) : 0;
}
/* barreira de memoria do processo todo. O certo e um IPI nas CPUs com
 * threads do processo; o mfence so cobre esta thread. */
static WINAPI void FlushProcessWriteBuffers(void) { __sync_synchronize(); }
/* aviso de memoria baixa: um evento que nunca dispara */
static WINAPI HANDLE CreateMemoryResourceNotification(int type) {
  API(mkev, "CreateEventW", HANDLE(WINAPI*)(void*, BOOL, BOOL, const wchar16*));
  (void)type;
  return mkev ? mkev(0, 1, 0, 0) : 0;
}
static WINAPI BOOL QueryMemoryResourceNotification(HANDLE h, BOOL* state) {
  (void)h;
  if (state) *state = 0;
  return 1;
}

/* ---------- espera ---------- */
static WINAPI DWORD SignalObjectAndWait(HANDLE sig, HANDLE wait, DWORD ms, BOOL alert) {
  struct wobj* o = wh_get(sig, 0);
  BOOL ok = 0;
  if (!o) {
    wset_lasterr(6); /* ERROR_INVALID_HANDLE */
    return WAIT_FAILED_;
  }
  if (o->type == OBJ_EVENT) {
    ok = set_event(sig);
  } else if (o->type == OBJ_MUTEX) {
    API(f, "ReleaseMutex", BOOL(WINAPI*)(HANDLE));
    ok = f && f(sig);
  } else if (o->type == OBJ_SEM) {
    API(f, "ReleaseSemaphore", BOOL(WINAPI*)(HANDLE, long, long*));
    ok = f && f(sig, 1, 0);
  }
  if (!ok) return WAIT_FAILED_;
  return wait_one(wait, ms, alert);
}
/* COWAIT_WAITALL 1, COWAIT_ALERTABLE 2 */
static WINAPI long CoWaitForMultipleHandles(DWORD fl, DWORD ms, DWORD n, const HANDLE* hs, DWORD* index) {
  API(f, "WaitForMultipleObjectsEx", DWORD(WINAPI*)(DWORD, const HANDLE*, BOOL, DWORD, BOOL));
  DWORD r;
  if (!hs || !n || !index || !f) return (long)0x80070057; /* E_INVALIDARG */
  r = f(n, hs, (fl & 1) != 0, ms, (fl & 2) != 0);
  if (r == WAIT_TIMEOUT_) return RPC_S_CALLPENDING_;
  if (r == WAIT_FAILED_) return (long)0x80004005; /* E_FAIL */
  *index = r == 0xC0u ? n : (r >= 0x80u && r < 0x80u + n ? r - 0x80u : r);
  return S_OK_;
}

/* ---------- contexto COM ----------
 * Um contexto so para o processo todo: o CLR guarda o token como cookie do
 * RCW e, como e sempre o mesmo, nunca precisa trocar de contexto. Antes
 * respondia CO_E_NOTINITIALIZED, e o ZLauncher (WPF) caia no primeiro
 * objeto COM. IContextCallback::ContextCallback chama a funcao direto. */
struct comctx {
  void** vt;
};
typedef long(WINAPI* ctx_cb_fn)(void* data);
static const uint8_t IID_IUnknown_[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};
static const uint8_t IID_IContextCallback_[16] = {0xda, 1, 0, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};
static WINAPI long ctx_qi(struct comctx* c, const uint8_t* iid, void** out) {
  if (!out) return (long)0x80004003; /* E_POINTER */
  if (iid && (!memcmp(iid, IID_IUnknown_, 16) || !memcmp(iid, IID_IContextCallback_, 16))) {
    *out = c;
    return S_OK_;
  }
  *out = 0;
  return (long)0x80004002; /* E_NOINTERFACE */
}
static WINAPI DWORD ctx_addref(struct comctx* c) {
  (void)c;
  return 2;
}
static WINAPI DWORD ctx_release(struct comctx* c) {
  (void)c;
  return 1;
}
static WINAPI long ctx_callback(struct comctx* c, ctx_cb_fn fn, void* data, const void* iid, int method, void* unk) {
  (void)c; (void)iid; (void)method; (void)unk;
  return fn ? fn(data) : (long)0x80070057;
}
static void* ctx_vt[] = {(void*)ctx_qi, (void*)ctx_addref, (void*)ctx_release, (void*)ctx_callback};
static struct comctx the_ctx = {ctx_vt};
static WINAPI long CoGetContextToken(uintptr_t* tok) {
  if (!tok) return (long)0x80004003;
  *tok = (uintptr_t)&the_ctx;
  return S_OK_;
}
static WINAPI long CoGetObjectContext(const void* iid, void** out) {
  return ctx_qi(&the_ctx, (const uint8_t*)iid, out);
}
static WINAPI long CoGetMarshalSizeMax(DWORD* size, const void* iid, void* unk, DWORD ctx, void* pv, DWORD fl) {
  (void)iid; (void)unk; (void)ctx; (void)pv; (void)fl;
  if (size) *size = 0;
  return E_NOTIMPL_;
}
static WINAPI long CoMarshalInterface(void* stm, const void* iid, void* unk, DWORD ctx, void* pv, DWORD fl) {
  (void)stm; (void)iid; (void)unk; (void)ctx; (void)pv; (void)fl;
  return E_NOTIMPL_;
}
static WINAPI long CoUnmarshalInterface(void* stm, const void* iid, void** out) {
  (void)stm; (void)iid;
  if (out) *out = 0;
  return E_NOTIMPL_;
}
static WINAPI long CoReleaseMarshalData(void* stm) {
  (void)stm;
  return E_NOTIMPL_;
}

/* ---------- log de eventos: vai para a serial ---------- */
static WINAPI HANDLE RegisterEventSourceW(const wchar16* server, const wchar16* source) {
  (void)server;
  (void)source;
  return (HANDLE)(uintptr_t)0x4556; /* nao e um objeto; so nao nulo */
}
static WINAPI HANDLE RegisterEventSourceA(const char* server, const char* source) {
  (void)server;
  (void)source;
  return (HANDLE)(uintptr_t)0x4556;
}
static WINAPI BOOL DeregisterEventSource(HANDLE h) {
  (void)h;
  return 1;
}
static WINAPI BOOL ReportEventW(HANDLE h, uint16_t type, uint16_t cat, DWORD id, void* sid, uint16_t n, DWORD size,
                                const wchar16** strs, void* data) {
  char line[600];
  uint16_t i;
  (void)h; (void)cat; (void)sid; (void)size; (void)data;
  wlogx("ReportEvent (log de eventos), id ", id);
  for (i = 0; strs && i < n && i < 8; i++) {
    const wchar16* s = strs[i];
    int k = 0;
    if (!s) continue;
    /* uma linha da serial por linha do texto */
    while (*s) {
      int m = 0;
      while (s[k] && s[k] != '\n' && m < (int)sizeof(line) - 8) m += wutf16_to_8(&s[k++], 1, line + m, 4);
      line[m] = 0;
      wlog(type == 1 ? "  [erro] " : "  ", line);
      if (s[k] == '\n') k++;
      s += k;
      k = 0;
    }
  }
  return 1;
}

/* MEM_WRITE_WATCH: o GC (concorrente) do .NET Framework pergunta que
 * paginas foram escritas. Sem rastreio aqui: responde todas, o que so o faz
 * olhar mais do que precisa. O stub "devolve 0" dizia sucesso sem preencher
 * a lista, e o GC lia lixo como enderecos. */
static WINAPI DWORD GetWriteWatch(DWORD fl, void* base, size_t size, void** addrs, uintptr_t* count, DWORD* gran) {
  uintptr_t i, n, max;
  (void)fl;
  if (!base || !count || (!addrs && *count)) return 87;
  n = (size + 0xFFF) / 0x1000;
  max = *count;
  if (n > max) n = max;
  for (i = 0; i < n; i++) addrs[i] = (uint8_t*)base + i * 0x1000;
  *count = n;
  if (gran) *gran = 0x1000;
  return 0;
}
static WINAPI DWORD ResetWriteWatch(void* base, size_t size) {
  (void)base;
  (void)size;
  return 0;
}

#define S(n) {#n, (void*)n}
const struct wine_sym dotnet_syms[] = {
    S(CreateThreadpoolTimer), S(SetThreadpoolTimer), S(IsThreadpoolTimerSet), S(WaitForThreadpoolTimerCallbacks),
    S(CloseThreadpoolTimer),
#ifndef __i386__
    S(GetEnabledXStateFeatures), S(SetXStateFeaturesMask), S(LocateXStateFeature),
    S(InitializeContext), S(InitializeContext2), S(CopyContext),
#endif
    S(GetCurrentProcessorNumberEx),
    S(GetNumaHighestNodeNumber), S(GetNumaProcessorNodeEx), S(GetProcessGroupAffinity), S(GetThreadIdealProcessorEx),
    S(SetThreadIdealProcessorEx), S(SetThreadGroupAffinity), S(VirtualAllocExNuma), S(FlushProcessWriteBuffers),
    S(CreateMemoryResourceNotification), S(QueryMemoryResourceNotification), S(SignalObjectAndWait),
    S(CoWaitForMultipleHandles), S(CoGetContextToken), S(CoGetObjectContext), S(CoGetMarshalSizeMax),
    S(CoMarshalInterface), S(CoUnmarshalInterface), S(CoReleaseMarshalData), S(RegisterEventSourceW),
    S(RegisterEventSourceA), S(DeregisterEventSource), S(ReportEventW), S(GetWriteWatch), S(ResetWriteWatch),
    {0, 0}};
