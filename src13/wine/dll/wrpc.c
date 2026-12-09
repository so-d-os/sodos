/*
 * wrpc.c - RPC local (rpcrt4, protocolo ncalrpc) entre processos do WINE.
 *
 * Cliente: o Office Click-to-Run, que entrega as tarefas da instalacao ao
 * servico ClickToRunSvc por RPC.
 *
 * Todos os processos do SODOS dividem um espaco de enderecos so, entao nada e
 * empacotado (NDR): o cliente poe na fila do servidor os mesmos argumentos que
 * recebeu, e uma thread do processo servidor chama a rotina da interface com
 * eles. Os ponteiros (textos, buffers de saida) valem dos dois lados.
 *
 * So x64, formato Oicf (NdrClientCall2) e argumentos inteiros ou ponteiros.
 * Fora: ncacn_*, context handle, pipe, RPC assincrono, ponto flutuante por
 * valor. A autenticacao sempre passa e o callback de seguranca do servidor nao
 * e chamado: no SODOS ha um usuario so.
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"

typedef int rpcst;
#define RPC_OK 0
#define RPC_INVALID_BINDING 1702
#define RPC_PROTSEQ_NOT_SUPPORTED 1703
#define RPC_INVALID_STRING_BINDING 1700
#define RPC_ALREADY_LISTENING 1713
#define RPC_NOT_LISTENING 1715
#define RPC_UNKNOWN_IF 1717
#define RPC_SERVER_UNAVAILABLE 1722
#define RPC_CALL_FAILED 1726
#define RPC_DUPLICATE_ENDPOINT 1740
#define RPC_PROCNUM_OUT_OF_RANGE 1745
#define RPC_BAD_STUB_DATA 1783
#define RPC_OUT_OF_MEMORY 14

#define EP_LEN 96
#define RPC_ARGS 32
#define BIND_MAGIC 0x42435052u

struct rcall {
  struct rcall* next;
  uint64_t args[RPC_ARGS];
  int n;
  void* fn;
  uint64_t ret;
  volatile int done; /* 1 = respondida */
  volatile int refs; /* cliente e servidor */
};
struct rsrv {
  volatile int used;
  uint32_t kpid;
  wchar16 ep[4][EP_LEN];
  int nep;
  struct {
    const uint8_t* spec; /* RPC_SERVER_INTERFACE */
    void* const* epv;    /* rotinas dadas pelo programa; 0 = as do MIDL */
  } ifs[8];
  int nif;
  volatile int listening, stop;
  volatile int lk;
  volatile int seq; /* muda a cada pedido (futex das threads do servidor) */
  volatile int idle, nthr;
  struct rcall *head, *tail;
};
/* A .bss do WINE.DLL e de todos os processos: esta tabela tambem. */
#define SRV_MAX 24
static struct rsrv srvs[SRV_MAX];
static volatile int srv_lk;

struct rbind {
  DWORD magic;
  wchar16 ep[EP_LEN];
};

static wchar16 up16(wchar16 c) { return c >= 'a' && c <= 'z' ? (wchar16)(c - 32) : c; }
static int same16(const wchar16* a, const wchar16* b) {
  while (*a && up16(*a) == up16(*b)) a++, b++;
  return !*a && !*b;
}
static int is_word16(const wchar16* s, const char* w) {
  while (*w && up16(*s) == up16((wchar16)(uint8_t)*w)) s++, w++;
  return !*w && !*s;
}
static void copy16(wchar16* d, const wchar16* s, int max) {
  int i = 0;
  for (; s && s[i] && i < max - 1; i++) d[i] = s[i];
  d[i] = 0;
}
static void log_ep(const char* what, const wchar16* ep) {
  char t[EP_LEN];
  int i = 0;
  for (; ep[i] && i < EP_LEN - 1; i++) t[i] = (char)ep[i];
  t[i] = 0;
  wlog(what, t);
}

/* ---------- servidor ---------- */
static struct rsrv* my_srv(int create) {
  uint32_t me = wp()->kpid;
  int i;
  struct rsrv* s = 0;
  wglock(&srv_lk);
  for (i = 0; i < SRV_MAX && !s; i++)
    if (srvs[i].used && srvs[i].kpid == me) s = &srvs[i];
  for (i = 0; i < SRV_MAX && !s && create; i++)
    if (!srvs[i].used) {
      s = &srvs[i];
      memset((void*)s, 0, sizeof(*s));
      s->kpid = me;
      s->used = 1;
    }
  wgunlock(&srv_lk);
  return s;
}
static struct rsrv* find_srv(const wchar16* ep) {
  int i, k;
  for (i = 0; i < SRV_MAX; i++) {
    if (!srvs[i].used) continue;
    for (k = 0; k < srvs[i].nep; k++)
      if (same16(srvs[i].ep[k], ep)) return &srvs[i];
  }
  return 0;
}
static void call_unref(struct rcall* c) {
  if (__sync_sub_and_fetch(&c->refs, 1) == 0) k_free_shared(c);
}

/* chama uma funcao ms_abi com n argumentos de 8 bytes */
uint64_t WINAPI wrpc_invoke(void* fn, const uint64_t* args, int n);
__asm__(".text\n"
        ".globl wrpc_invoke\n"
        "wrpc_invoke:\n"
        "  pushq %rbp\n"
        "  movq %rsp, %rbp\n"
        "  pushq %rsi\n"
        "  pushq %rdi\n"
        "  movq %rcx, %r10\n"
        "  movq %rdx, %rsi\n"
        "  movslq %r8d, %rcx\n"
        "  movq %rcx, %rax\n"
        "  cmpq $4, %rax\n"
        "  jae 1f\n"
        "  movl $4, %eax\n"
        "1: leaq 15(,%rax,8), %rax\n"
        "  andq $-16, %rax\n"
        "  subq %rax, %rsp\n"
        "  movq %rsp, %rdi\n"
        "  cld\n"
        "  rep movsq\n"
        "  movq 0(%rsp), %rcx\n"
        "  movq 8(%rsp), %rdx\n"
        "  movq 16(%rsp), %r8\n"
        "  movq 24(%rsp), %r9\n"
        "  callq *%r10\n"
        "  leaq -16(%rbp), %rsp\n"
        "  popq %rdi\n"
        "  popq %rsi\n"
        "  popq %rbp\n"
        "  ret\n");

static void impersonate(int on) {
  struct wobj* t = wthread() ? wthread() : wp()->main_thread;
  if (t) t->impersonating = on;
}
static WINAPI DWORD srv_worker(void* arg);
static int srv_spawn(struct rsrv* s) {
  HANDLE(WINAPI * mk)(void*, size_t, void*, void*, DWORD, DWORD*) =
      (HANDLE(WINAPI*)(void*, size_t, void*, void*, DWORD, DWORD*))builtin_lookup("CreateThread");
  BOOL(WINAPI * cl)(HANDLE) = (BOOL(WINAPI*)(HANDLE))builtin_lookup("CloseHandle");
  HANDLE h = mk ? mk(0, 0, (void*)srv_worker, s, 0, 0) : 0;
  if (!h) return 0;
  __sync_add_and_fetch(&s->nthr, 1);
  if (cl) cl(h);
  return 1;
}
static WINAPI DWORD srv_worker(void* arg) {
  struct rsrv* s = (struct rsrv*)arg;
  while (!s->stop) {
    int q = s->seq;
    struct rcall* c;
    wglock(&s->lk);
    c = s->head;
    if (c) {
      s->head = c->next;
      if (!s->head) s->tail = 0;
    }
    wgunlock(&s->lk);
    if (!c) {
      __sync_add_and_fetch(&s->idle, 1);
      k_futex_wait(&s->seq, q, 500);
      __sync_sub_and_fetch(&s->idle, 1);
      continue;
    }
    /* a rotina pode demorar (ou chamar de volta): sempre fica uma livre */
    if (s->idle <= 0 && s->nthr < 32) srv_spawn(s);
    c->ret = wrpc_invoke(c->fn, c->args, c->n);
    impersonate(0);
    c->done = 1;
    k_futex_wake(&c->done, -1);
    call_unref(c);
  }
  __sync_sub_and_fetch(&s->nthr, 1);
  return 0;
}
static WINAPI rpcst RpcServerUseProtseqEpW(const wchar16* proto, DWORD max, const wchar16* ep, void* sd) {
  struct rsrv *s, *other;
  int k;
  (void)max; (void)sd;
  if (!proto || !is_word16(proto, "ncalrpc")) return RPC_PROTSEQ_NOT_SUPPORTED;
  if (!ep || !*ep) return RPC_INVALID_STRING_BINDING;
  other = find_srv(ep);
  s = my_srv(1);
  if (!s) return RPC_OUT_OF_MEMORY;
  if (other) return other == s ? RPC_OK : RPC_DUPLICATE_ENDPOINT;
  k = s->nep;
  if (k >= 4) return RPC_OUT_OF_MEMORY;
  copy16(s->ep[k], ep, EP_LEN);
  s->nep = k + 1;
  log_ep("rpc: servidor em ", ep);
  return RPC_OK;
}
static rpcst reg_if(const uint8_t* spec, void* const* epv, DWORD flags) {
  struct rsrv* s = my_srv(1);
  int k;
  if (!s) return RPC_OUT_OF_MEMORY;
  if (!spec) return RPC_UNKNOWN_IF;
  for (k = 0; k < s->nif; k++)
    if (!memcmp(s->ifs[k].spec + 4, spec + 4, 16)) break;
  if (k == 8) return RPC_OUT_OF_MEMORY;
  s->ifs[k].spec = spec;
  s->ifs[k].epv = epv;
  if (k == s->nif) s->nif++;
  if ((flags & 1) && s->nthr == 0) srv_spawn(s); /* RPC_IF_AUTOLISTEN */
  if (flags & 1) s->listening = 1;
  return RPC_OK;
}
static WINAPI rpcst RpcServerRegisterIf(const uint8_t* spec, const void* type, void* const* epv) {
  (void)type;
  return reg_if(spec, epv, 0);
}
static WINAPI rpcst RpcServerRegisterIfEx(const uint8_t* spec, const void* type, void* const* epv, DWORD flags,
                                          DWORD max, void* cb) {
  (void)type; (void)max; (void)cb;
  return reg_if(spec, epv, flags);
}
static WINAPI rpcst RpcServerRegisterIf2(const uint8_t* spec, const void* type, void* const* epv, DWORD flags,
                                         DWORD max, DWORD size, void* cb) {
  (void)type; (void)max; (void)size; (void)cb;
  return reg_if(spec, epv, flags);
}
static WINAPI rpcst RpcServerRegisterIf3(const uint8_t* spec, const void* type, void* const* epv, DWORD flags,
                                         DWORD max, DWORD size, void* cb, void* sd) {
  (void)type; (void)max; (void)size; (void)cb; (void)sd;
  return reg_if(spec, epv, flags);
}
static WINAPI rpcst RpcServerUnregisterIf(const uint8_t* spec, const void* type, DWORD wait) {
  struct rsrv* s = my_srv(0);
  int k;
  (void)type; (void)wait;
  if (!s) return RPC_UNKNOWN_IF;
  if (!spec) {
    s->nif = 0;
    return RPC_OK;
  }
  for (k = 0; k < s->nif; k++)
    if (s->ifs[k].spec == spec) {
      s->ifs[k] = s->ifs[s->nif - 1];
      s->nif--;
      return RPC_OK;
    }
  return RPC_UNKNOWN_IF;
}
static WINAPI rpcst RpcServerRegisterAuthInfoW(const wchar16* name, DWORD svc, void* keyfn, void* arg) {
  (void)name; (void)svc; (void)keyfn; (void)arg;
  return RPC_OK;
}
static rpcst wait_listen(struct rsrv* s) {
  while (s->listening && !s->stop) k_futex_wait(&s->listening, 1, 500);
  return RPC_OK;
}
static WINAPI rpcst RpcServerListen(DWORD min, DWORD max, DWORD dont_wait) {
  struct rsrv* s = my_srv(1);
  (void)min; (void)max;
  if (!s) return RPC_OUT_OF_MEMORY;
  if (s->listening) return RPC_ALREADY_LISTENING;
  s->stop = 0;
  if (!srv_spawn(s)) return RPC_OUT_OF_MEMORY;
  s->listening = 1;
  return dont_wait ? RPC_OK : wait_listen(s);
}
static WINAPI rpcst RpcMgmtWaitServerListen(void) {
  struct rsrv* s = my_srv(0);
  if (!s || !s->listening) return RPC_NOT_LISTENING;
  return wait_listen(s);
}
static WINAPI rpcst RpcMgmtStopServerListening(void* b) {
  struct rsrv* s = my_srv(0);
  (void)b;
  if (!s || !s->listening) return RPC_NOT_LISTENING;
  s->listening = 0;
  s->stop = 1;
  __sync_add_and_fetch(&s->seq, 1);
  k_futex_wake(&s->seq, -1);
  k_futex_wake(&s->listening, -1);
  return RPC_OK;
}
static WINAPI rpcst RpcImpersonateClient(void* b) {
  (void)b;
  impersonate(1);
  return RPC_OK;
}
static WINAPI rpcst RpcRevertToSelf(void) {
  impersonate(0);
  return RPC_OK;
}
static WINAPI rpcst RpcRevertToSelfEx(void* b) {
  (void)b;
  impersonate(0);
  return RPC_OK;
}
static WINAPI rpcst RpcBindingInqAuthClientW(void* b, void** privs, wchar16** princ, DWORD* level, DWORD* svc,
                                             DWORD* authz) {
  (void)b;
  if (privs) *privs = 0;
  if (princ) *princ = 0;
  if (level) *level = 6;  /* RPC_C_AUTHN_LEVEL_PKT_PRIVACY */
  if (svc) *svc = 10;     /* RPC_C_AUTHN_WINNT */
  if (authz) *authz = 0;
  return RPC_OK;
}
/* o MIDL poe o endereco dele na tabela de despacho; ninguem chama aqui */
static WINAPI void NdrServerCall2(void* msg) { (void)msg; }

/* ---------- cliente ---------- */
static wchar16* put_str(wchar16* o, const wchar16* s) {
  while (s && *s) *o++ = *s++;
  return o;
}
static WINAPI rpcst RpcStringBindingComposeW(const wchar16* uuid, const wchar16* proto, const wchar16* addr,
                                             const wchar16* ep, const wchar16* opt, wchar16** out) {
  size_t n = 16;
  wchar16 *s, *o;
  if (!out) return RPC_OK;
  n += uuid ? wstrlen16(uuid) : 0;
  n += proto ? wstrlen16(proto) : 0;
  n += addr ? wstrlen16(addr) : 0;
  n += ep ? wstrlen16(ep) : 0;
  n += opt ? wstrlen16(opt) : 0;
  o = s = (wchar16*)wheap_alloc(n * 2); /* sai no RpcStringFreeW */
  *out = s;
  if (!s) return RPC_OUT_OF_MEMORY;
  if (uuid && *uuid) {
    o = put_str(o, uuid);
    *o++ = '@';
  }
  o = put_str(o, proto);
  *o++ = ':';
  o = put_str(o, addr);
  if ((ep && *ep) || (opt && *opt)) {
    *o++ = '[';
    o = put_str(o, ep);
    if (opt && *opt) {
      *o++ = ',';
      o = put_str(o, opt);
    }
    *o++ = ']';
  }
  *o = 0;
  return RPC_OK;
}
/* [uuid@]proto:[endereco][[endpoint[,opcoes]]] */
static WINAPI rpcst RpcBindingFromStringBindingW(const wchar16* s, void** out) {
  struct rbind* b;
  const wchar16* p;
  wchar16 proto[24];
  int i = 0;
  if (!out) return RPC_INVALID_BINDING;
  *out = 0;
  if (!s) return RPC_INVALID_STRING_BINDING;
  for (p = s; *p; p++)
    if (*p == '@') {
      s = p + 1;
      break;
    }
  for (; *s && *s != ':' && i < 23; s++) proto[i++] = *s;
  proto[i] = 0;
  if (*s != ':') return RPC_INVALID_STRING_BINDING;
  if (!is_word16(proto, "ncalrpc")) return RPC_PROTSEQ_NOT_SUPPORTED;
  b = (struct rbind*)wzalloc(sizeof(*b));
  if (!b) return RPC_OUT_OF_MEMORY;
  b->magic = BIND_MAGIC;
  while (*s && *s != '[') s++;
  if (*s == '[')
    for (i = 0, s++; *s && *s != ']' && *s != ',' && i < EP_LEN - 1; s++)
      if (*s != '\\') b->ep[i++] = *s;
  *out = b;
  return RPC_OK;
}
static struct rbind* as_bind(void* h) {
  struct rbind* b = (struct rbind*)h;
  return b && b->magic == BIND_MAGIC ? b : 0;
}
static WINAPI rpcst RpcBindingCopy(void* src, void** out) {
  struct rbind *b = as_bind(src), *n;
  if (!out) return RPC_INVALID_BINDING;
  *out = 0;
  if (!b) return RPC_INVALID_BINDING;
  n = (struct rbind*)wzalloc(sizeof(*n));
  if (!n) return RPC_OUT_OF_MEMORY;
  *n = *b;
  *out = n;
  return RPC_OK;
}
static WINAPI rpcst RpcBindingFree(void** h) {
  struct rbind* b = h ? as_bind(*h) : 0;
  if (!b) return RPC_INVALID_BINDING;
  b->magic = 0;
  k_free(b);
  *h = 0;
  return RPC_OK;
}
static WINAPI rpcst RpcBindingSetAuthInfoW(void* b, const wchar16* princ, DWORD level, DWORD svc, void* id, DWORD az) {
  (void)princ; (void)level; (void)svc; (void)id; (void)az;
  return as_bind(b) ? RPC_OK : RPC_INVALID_BINDING;
}
static WINAPI rpcst RpcBindingSetAuthInfoExW(void* b, const wchar16* princ, DWORD level, DWORD svc, void* id, DWORD az,
                                             void* qos) {
  (void)qos;
  return RpcBindingSetAuthInfoW(b, princ, level, svc, id, az);
}
static WINAPI rpcst RpcBindingSetOption(void* b, DWORD opt, uintptr_t v) {
  (void)opt; (void)v;
  return as_bind(b) ? RPC_OK : RPC_INVALID_BINDING;
}
static WINAPI rpcst RpcEpResolveBinding(void* b, void* spec) {
  (void)spec;
  return as_bind(b) ? RPC_OK : RPC_INVALID_BINDING;
}
static WINAPI rpcst RpcMgmtIsServerListening(void* h) {
  struct rbind* b = as_bind(h);
  struct rsrv* s = h ? b ? find_srv(b->ep) : 0 : my_srv(0);
  if (h && !b) return RPC_INVALID_BINDING;
  if (!s) return RPC_SERVER_UNAVAILABLE;
  return s->listening ? RPC_OK : RPC_NOT_LISTENING;
}

/* A chamada. Cabecalho de um procedimento no formato Oicf:
 *   tipo do handle (0 = explicito), Oi_flags, [rpc_flags, 4 bytes se Oi_flags & 8],
 *   numero (2), pilha (2), [handle explicito: tipo, flags, posicao (2), ...] */
static rpcst do_call(const uint8_t* const* desc, const uint8_t* fmt, const uint64_t* args, uint64_t* ret) {
  const uint8_t* spec = desc[0]; /* RPC_CLIENT_INTERFACE */
  const uint8_t* p = fmt + 2;
  unsigned proc, slots, hpos = 0xFFFF;
  void* h = 0;
  struct rbind* b;
  struct rsrv* s;
  struct rcall* c;
  void* fn;
  uint32_t kpid;
  int k;
  if (fmt[1] & 8) p += 4;
  proc = p[0] | p[1] << 8;
  slots = (unsigned)(p[2] | p[3] << 8) / 8;
  p += 4;
  if (slots > RPC_ARGS) return RPC_BAD_STUB_DATA;
  if (fmt[0] == 0) {
    if (p[0] != 0x32) { /* so FC_BIND_PRIMITIVE */
      wlogx("rpc: tipo de handle sem suporte ", p[0]);
      return RPC_BAD_STUB_DATA;
    }
    hpos = (unsigned)(p[2] | p[3] << 8) / 8;
    if (hpos >= RPC_ARGS) return RPC_BAD_STUB_DATA;
    h = (void*)(uintptr_t)args[hpos];
    if (p[1] & 0x80 && h) h = *(void**)h; /* HANDLE_PARAM_IS_VIA_PTR */
  } else if (fmt[0] == 0x32 || fmt[0] == 0x33) { /* implicito: MIDL_STUB_DESC.IMPLICIT_HANDLE_INFO */
    void* const* ph = (void* const*)desc[3];
    h = ph ? *ph : 0;
  } else return RPC_BAD_STUB_DATA;
  b = as_bind(h);
  if (!b) return RPC_INVALID_BINDING;
  s = find_srv(b->ep);
  if (!s || !s->listening) return RPC_SERVER_UNAVAILABLE;
  kpid = s->kpid;
  for (k = 0; k < s->nif; k++)
    if (!memcmp(s->ifs[k].spec + 4, spec + 4, 16)) break;
  if (k >= s->nif) return RPC_UNKNOWN_IF;
  {
    const uint8_t* sv = s->ifs[k].spec; /* RPC_SERVER_INTERFACE: +0x30 tabela, +0x48 epv, +0x50 MIDL_SERVER_INFO */
    const uint8_t* dt = *(const uint8_t* const*)(sv + 0x30);
    void* const* const* info = *(void* const* const* const*)(sv + 0x50);
    void* const* epv = s->ifs[k].epv;
    if (dt && proc >= *(const DWORD*)dt) return RPC_PROCNUM_OUT_OF_RANGE;
    if (!epv) epv = *(void* const* const*)(sv + 0x48);
    if (!epv && info) epv = info[1];
    fn = epv ? epv[proc] : 0;
  }
  if (!fn) return RPC_PROCNUM_OUT_OF_RANGE;
  c = (struct rcall*)k_malloc_shared((uint32_t)sizeof(*c));
  if (!c) return RPC_OUT_OF_MEMORY;
  memset(c, 0, sizeof(*c));
  memcpy(c->args, args, (size_t)slots * 8);
  c->n = (int)slots;
  c->fn = fn;
  c->refs = 2;
  if (wine_debug) wlogx("rpc: chamada do procedimento ", proc);
  wglock(&s->lk);
  if (s->tail) s->tail->next = c;
  else s->head = c;
  s->tail = c;
  wgunlock(&s->lk);
  __sync_add_and_fetch(&s->seq, 1);
  k_futex_wake(&s->seq, 1);
  while (!c->done) {
    k_futex_wait(&c->done, 0, 500);
    if (!c->done && (!s->used || s->kpid != kpid)) { /* o servidor acabou no meio */
      wlogx("rpc: o servidor acabou durante a chamada ", proc);
      return RPC_CALL_FAILED; /* c fica: a thread dele podia estar usando */
    }
  }
  *ret = c->ret;
  if (wine_debug) wlogx("rpc: resposta ", c->ret);
  call_unref(c);
  return RPC_OK;
}
void* wrpc_raise; /* RaiseException */
__attribute__((used)) WINAPI uint64_t wrpc_client_call(const uint8_t* const* desc, const uint8_t* fmt,
                                                       const uint64_t* args, int* status) {
  uint64_t ret = 0;
  rpcst r = do_call(desc, fmt, args, &ret);
  if (r) {
    if (!wrpc_raise) wrpc_raise = builtin_lookup("RaiseException");
    if (wine_debug) wlogx("rpc: chamada falhou, erro ", (uint64_t)r);
  }
  *status = r;
  return ret;
}
/* NdrClientCall2(desc, formato, ...): os argumentos comecam no lugar do r8.
 * O erro vira uma excecao SEH com o codigo dele, saindo direto do quadro do
 * programa (as funcoes do WINE.DLL nao tem .pdata para desempilhar). */
void ndr_client_call2(void);
void rpc_raise_exception(void);
__asm__(".text\n"
        ".globl ndr_client_call2\n"
        "ndr_client_call2:\n"
        "  movq %rcx, 8(%rsp)\n"
        "  movq %rdx, 16(%rsp)\n"
        "  movq %r8, 24(%rsp)\n"
        "  movq %r9, 32(%rsp)\n"
        "  subq $0x38, %rsp\n"
        "  leaq 0x50(%rsp), %r8\n"
        "  leaq 0x28(%rsp), %r9\n"
        "  movl $0, 0x28(%rsp)\n"
        "  movabsq $wrpc_client_call, %rax\n"
        "  callq *%rax\n"
        "  movl 0x28(%rsp), %ecx\n"
        "  addq $0x38, %rsp\n"
        "  testl %ecx, %ecx\n"
        "  jne 1f\n"
        "  ret\n"
        ".globl rpc_raise_exception\n"
        "rpc_raise_exception:\n"
        "1: xorl %edx, %edx\n"
        "  xorl %r8d, %r8d\n"
        "  xorl %r9d, %r9d\n"
        "  movabsq $wrpc_raise, %rax\n"
        "  movq (%rax), %rax\n"
        "  jmpq *%rax\n");
/* util.c, wine_pid_gone: o processo acabou (o kernel chama; sem wp()) */
void wrpc_pid_gone(uint32_t kpid) {
  int i;
  for (i = 0; i < SRV_MAX; i++)
    if (srvs[i].used && srvs[i].kpid == kpid) {
      srvs[i].used = 0;
      srvs[i].listening = 0;
      srvs[i].nep = 0;
      srvs[i].head = srvs[i].tail = 0;
      srvs[i].lk = 0;
    }
}

#define S(n) {#n, (void*)n}
const struct wine_sym wrpc_syms[] = {
    S(RpcServerUseProtseqEpW), S(RpcServerRegisterIf), S(RpcServerRegisterIfEx), S(RpcServerRegisterIf2),
    S(RpcServerRegisterIf3), S(RpcServerUnregisterIf), S(RpcServerRegisterAuthInfoW), S(RpcServerListen),
    S(RpcMgmtWaitServerListen), S(RpcMgmtStopServerListening), S(RpcImpersonateClient), S(RpcRevertToSelf),
    S(RpcRevertToSelfEx), S(RpcBindingInqAuthClientW), S(NdrServerCall2), S(RpcStringBindingComposeW),
    S(RpcBindingFromStringBindingW), S(RpcBindingCopy), S(RpcBindingFree), S(RpcBindingSetAuthInfoW),
    S(RpcBindingSetAuthInfoExW), S(RpcBindingSetOption), S(RpcEpResolveBinding), S(RpcMgmtIsServerListening),
    {"NdrClientCall2", (void*)ndr_client_call2},
    {0, 0}};
