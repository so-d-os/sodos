/*
 * alpc.c - ALPC (Advanced Local Procedure Call) do ntdll, dentro do processo.
 *
 * Cliente: o CoreMessagingXP do WinUI 3 (WhatsApp) cria uma porta servidora
 * com nome e esperavel (ALPC_PORTFLG_WAITABLE_PORT), conecta clientes a ela
 * no proprio processo e troca datagramas e pedidos sincronos. Aqui:
 *
 *   - cada porta e um evento de reset manual do WINE (o handle que o programa
 *     recebe): sinalizado enquanto a fila tem mensagem. O pacote de espera do
 *     winui.c (NtAssociateWaitCompletionPacket) espera nele como no Windows;
 *   - porta de conexao (servidor): recebe pedidos de conexao e tudo o que os
 *     clientes mandam; porta de comunicacao: uma por lado de cada conexao;
 *   - mensagem do cliente vai para a fila da porta de conexao, com o
 *     PortContext que o servidor deu no NtAlpcAcceptConnectPort; do servidor
 *     (pela porta de comunicacao dele) vai para a fila do cliente;
 *   - ALPC_MSGFLG_SYNC_REQUEST: o remetente espera a resposta, que e a
 *     mensagem mandada de volta com o mesmo MessageId;
 *   - atributos: so o de contexto e preenchido; o resto fica invalido.
 *
 * Os nomes valem so dentro do processo: um servidor de outro processo (o que
 * no Windows e o DWM, por exemplo) nao e achado (OBJECT_NAME_NOT_FOUND).
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"

#define ST_OK 0
#define ST_TIMEOUT 0x102
#define ST_INVALID_HANDLE ((long)0xC0000008)
#define ST_INVALID_PARAM ((long)0xC000000D)
#define ST_NO_MEMORY ((long)0xC0000017)
#define ST_BUFFER_TOO_SMALL ((long)0xC0000023)
#define ST_NAME_NOT_FOUND ((long)0xC0000034)
#define ST_NAME_COLLISION ((long)0xC0000035)
#define ST_PORT_DISCONNECTED ((long)0xC0000037)
#define ST_CONNECTION_REFUSED ((long)0xC0000041)
#define ST_NOT_SUPPORTED ((long)0xC00000BB)

#define LPC_REQUEST 1
#define LPC_REPLY 2
#define LPC_DATAGRAM 3
#define LPC_PORT_CLOSED 5
#define LPC_CONNECTION_REQUEST 10

#define MSGFLG_RELEASE 0x10000u
#define MSGFLG_SYNC_REQUEST 0x20000u

#define ATTR_SECURITY 0x80000000u
#define ATTR_VIEW 0x40000000u
#define ATTR_CONTEXT 0x20000000u
#define ATTR_HANDLE 0x10000000u
#define ATTR_TOKEN 0x08000000u
#define ATTR_DIRECT 0x04000000u
#define ATTR_WORK 0x02000000u

#define API(var, name, type)                          \
  static __typeof__(type) var;                        \
  if (!var) var = (type)builtin_lookup(name)

static HANDLE ev_new(BOOL manual) {
  API(f, "CreateEventW", HANDLE(WINAPI*)(void*, BOOL, BOOL, const wchar16*));
  return f ? f(0, manual, 0, 0) : 0;
}
static void ev_set(HANDLE h) {
  API(f, "SetEvent", BOOL(WINAPI*)(HANDLE));
  if (f) f(h);
}
static void ev_reset(HANDLE h) {
  API(f, "ResetEvent", BOOL(WINAPI*)(HANDLE));
  if (f) f(h);
}
static DWORD ev_wait(HANDLE h, DWORD ms) {
  API(f, "WaitForSingleObject", DWORD(WINAPI*)(HANDLE, DWORD));
  return f ? f(h, ms) : 0xFFFFFFFFu;
}
static void ev_close(HANDLE h) {
  API(f, "CloseHandle", BOOL(WINAPI*)(HANDLE));
  if (f && h) f(h);
}
static DWORD nt_ms(const int64_t* t) {
  uint64_t wfiletime_now(void);
  int64_t ms;
  if (!t) return 0xFFFFFFFFu;
  ms = *t < 0 ? -*t / 10000 : *t == 0 ? 0 : (*t - (int64_t)wfiletime_now()) / 10000;
  return ms < 0 ? 0 : ms > 0x7FFFFFFF ? 0x7FFFFFFFu : (DWORD)ms;
}

/* ---------- PORT_MESSAGE (x64, 0x28 bytes) ---------- */
#define PM_DATALEN(m) (*(uint16_t*)((uint8_t*)(m) + 0))
#define PM_TOTALLEN(m) (*(uint16_t*)((uint8_t*)(m) + 2))
#define PM_TYPE(m) (*(uint16_t*)((uint8_t*)(m) + 4))
#define PM_PID(m) (*(uint64_t*)((uint8_t*)(m) + 8))
#define PM_TID(m) (*(uint64_t*)((uint8_t*)(m) + 16))
#define PM_ID(m) (*(DWORD*)((uint8_t*)(m) + 24))
#define PM_HDR 0x28

/* ---------- portas ---------- */
enum { P_CONNECTION = 1, P_CLIENT, P_SERVER_COMM };
struct amsg {
  struct amsg* next;
  struct aport* from;   /* porta de comunicacao que mandou (0: pedido de conexao) */
  void* ctx;            /* PortContext entregue no atributo de contexto */
  DWORD id;
  uint8_t* data;        /* PORT_MESSAGE inteira */
};
struct aport {
  HANDLE h;             /* o evento = o handle do programa */
  int kind;
  char name[96];
  struct amsg* q;       /* fila */
  struct aport* peer;   /* comunicacao: o outro lado */
  struct aport* server; /* comunicacao do cliente: a porta de conexao */
  void* ctx;            /* servidor: o PortContext do accept */
  int closed;
  uint32_t owner;       /* pid do SODOS dono */
};
/* pedido em andamento: conexao (espera o accept) ou sincrono (espera resposta) */
struct apend {
  int used;
  DWORD id;
  struct aport* waiter; /* porta de comunicacao do cliente */
  HANDLE ev;            /* auto-reset */
  uint8_t* reply;       /* resposta (ou a mensagem de conexao devolvida) */
  long status;
};
#define AP_MAX 64
#define PEND_MAX 64
static struct aport* ports[AP_MAX];
static struct apend pend[PEND_MAX];
static volatile int alock;
static volatile DWORD next_id = 1;

/* As estaticas do WINE.DLL podem ser vistas por outros processos da mesma
 * copia: a porta guarda o pid do SODOS e so o dono a acha. */
static void lk(void) {
  while (__sync_lock_test_and_set(&alock, 1)) {
  }
}
static void ulk(void) { __sync_lock_release(&alock); }

static struct aport* port_of(HANDLE h) {
  int i;
  for (i = 0; i < AP_MAX; i++)
    if (ports[i] && ports[i]->h == h && ports[i]->owner == wp()->kpid) return ports[i];
  return 0;
}
static struct aport* port_new(int kind) {
  struct aport* p = (struct aport*)wzalloc(sizeof(*p));
  int i;
  if (!p) return 0;
  p->kind = kind;
  p->owner = wp()->kpid;
  p->h = ev_new(1);
  if (!p->h) {
    k_free(p);
    return 0;
  }
  for (i = 0; i < AP_MAX; i++)
    if (!ports[i]) {
      ports[i] = p;
      return p;
    }
  ev_close(p->h);
  k_free(p);
  wlog("ALPC: tabela de portas cheia", "");
  return 0;
}
static void name8(const uint8_t* us, char* out, int max) {
  /* UNICODE_STRING: Length (bytes), MaximumLength, Buffer em +8 */
  int n = us ? *(const uint16_t*)us / 2 : 0, i;
  const wchar16* b = us ? *(wchar16* const*)(us + 8) : 0;
  for (i = 0; b && i < n && i < max - 1; i++) {
    wchar16 c = b[i];
    out[i] = c >= 'A' && c <= 'Z' ? (char)(c + 32) : c < 128 ? (char)c : '?';
  }
  out[i] = 0;
}
static void q_push(struct aport* p, struct amsg* m) {
  struct amsg** pp = &p->q;
  while (*pp) pp = &(*pp)->next;
  m->next = 0;
  *pp = m;
  ev_set(p->h);
}
static struct apend* pend_new(DWORD id, struct aport* waiter) {
  int i;
  for (i = 0; i < PEND_MAX; i++)
    if (!pend[i].used) {
      memset(&pend[i], 0, sizeof(pend[i]));
      pend[i].used = 1;
      pend[i].id = id;
      pend[i].waiter = waiter;
      pend[i].ev = ev_new(0);
      return &pend[i];
    }
  return 0;
}
static struct apend* pend_find(DWORD id) {
  int i;
  for (i = 0; i < PEND_MAX; i++)
    if (pend[i].used && pend[i].id == id) return &pend[i];
  return 0;
}
static void pend_free(struct apend* p) {
  ev_close(p->ev);
  k_free(p->reply);
  memset(p, 0, sizeof(*p));
}
static uint8_t* msg_dup(const uint8_t* m) {
  unsigned n = PM_TOTALLEN(m);
  uint8_t* d;
  if (n < PM_HDR) n = PM_HDR;
  d = (uint8_t*)k_malloc(n);
  if (d) memcpy(d, m, n);
  return d;
}

/* ---------- atributos de mensagem ----------
 * ALPC_MESSAGE_ATTRIBUTES {Allocated, Valid} e depois um bloco por atributo,
 * do bit mais alto para o mais baixo. */
static unsigned attr_size(DWORD bit) {
  switch (bit) {
    case ATTR_SECURITY: return 0x18;
    case ATTR_VIEW: return 0x20;
    case ATTR_CONTEXT: return 0x20;
    case ATTR_HANDLE: return 0x18;
    case ATTR_TOKEN: return 0x18;
    case ATTR_DIRECT: return 8;
    case ATTR_WORK: return 8;
  }
  return 0;
}
static unsigned attrs_total(DWORD fl) {
  unsigned n = 8;
  DWORD b;
  for (b = 0x80000000u; b >= ATTR_WORK; b >>= 1)
    if (fl & b) n += attr_size(b);
  return n;
}
static WINAPI long AlpcInitializeMessageAttribute(DWORD fl, uint8_t* buf, size_t len, size_t* need) {
  unsigned n = attrs_total(fl);
  if (need) *need = n;
  if (!buf || len < n) return ST_BUFFER_TOO_SMALL;
  memset(buf, 0, n);
  *(DWORD*)buf = fl;
  return ST_OK;
}
static WINAPI void* AlpcGetMessageAttribute(uint8_t* buf, DWORD bit) {
  DWORD al, b;
  unsigned off = 8;
  if (!buf) return 0;
  al = *(DWORD*)buf;
  if (!(al & bit)) return 0;
  for (b = 0x80000000u; b > bit; b >>= 1)
    if (al & b) off += attr_size(b);
  return buf + off;
}
/* na recepcao: so o contexto vale */
static void attrs_fill(uint8_t* attrs, const struct amsg* m) {
  uint8_t* c;
  if (!attrs) return;
  *(DWORD*)(attrs + 4) = 0; /* ValidAttributes */
  c = (uint8_t*)AlpcGetMessageAttribute(attrs, ATTR_CONTEXT);
  if (c) {
    memset(c, 0, 0x20);
    *(void**)c = m->ctx;           /* PortContext */
    *(DWORD*)(c + 16) = m->id;     /* Sequence */
    *(DWORD*)(c + 20) = m->id;     /* MessageId */
    *(DWORD*)(attrs + 4) |= ATTR_CONTEXT;
  }
}

/* ---------- criar, conectar, aceitar ---------- */
static WINAPI long NtAlpcCreatePort(HANDLE* out, const uint8_t* oa, const uint8_t* attrs) {
  struct aport* p;
  char n[96] = "";
  int i;
  (void)attrs;
  if (!out) return ST_INVALID_PARAM;
  if (oa && *(void* const*)(oa + 0x10)) name8(*(const uint8_t* const*)(oa + 0x10), n, (int)sizeof(n));
  lk();
  for (i = 0; n[0] && i < AP_MAX; i++)
    if (ports[i] && ports[i]->kind == P_CONNECTION && !ports[i]->closed && ports[i]->owner == wp()->kpid &&
        !strcmp(ports[i]->name, n)) {
      ulk();
      return ST_NAME_COLLISION;
    }
  p = port_new(P_CONNECTION);
  if (p) strcpy(p->name, n);
  ulk();
  if (!p) return ST_NO_MEMORY;
  wlog("ALPC: porta criada ", n[0] ? n : "(sem nome)");
  *out = p->h;
  return ST_OK;
}

static WINAPI long NtAlpcConnectPort(HANDLE* out, const uint8_t* name, void* oa, void* pattrs, DWORD fl, void* sid,
                                     uint8_t* msg, size_t* len, void* outattrs, void* inattrs, const int64_t* timeout) {
  API(gpid, "GetCurrentProcessId", DWORD(WINAPI*)(void));
  API(gtid, "GetCurrentThreadId", DWORD(WINAPI*)(void));
  char n[96];
  struct aport* srv = 0;
  struct aport* cli;
  struct amsg* m;
  struct apend* pe;
  DWORD id, w;
  long st;
  int i;
  (void)oa; (void)pattrs; (void)fl; (void)sid; (void)outattrs; (void)inattrs;
  if (!out) return ST_INVALID_PARAM;
  *out = 0;
  name8(name, n, (int)sizeof(n));
  lk();
  for (i = 0; i < AP_MAX; i++)
    if (ports[i] && ports[i]->kind == P_CONNECTION && !ports[i]->closed && ports[i]->owner == wp()->kpid &&
        !strcmp(ports[i]->name, n))
      srv = ports[i];
  if (!srv) {
    ulk();
    wlog("ALPC: conexao a porta que nao existe neste processo: ", n);
    return ST_NAME_NOT_FOUND;
  }
  cli = port_new(P_CLIENT);
  m = (struct amsg*)wzalloc(sizeof(*m));
  id = __sync_fetch_and_add(&next_id, 1);
  pe = cli && m ? pend_new(id, cli) : 0;
  if (!pe) {
    ulk();
    k_free(m);
    return ST_NO_MEMORY;
  }
  cli->server = srv;
  { /* a mensagem de conexao (ou so o cabecalho) */
    uint8_t hdr[PM_HDR];
    const uint8_t* src = msg;
    if (!src) {
      memset(hdr, 0, sizeof(hdr));
      PM_TOTALLEN(hdr) = PM_HDR;
      src = hdr;
    }
    m->data = msg_dup(src);
  }
  if (!m->data) {
    pend_free(pe);
    ulk();
    k_free(m);
    return ST_NO_MEMORY;
  }
  PM_TYPE(m->data) = LPC_CONNECTION_REQUEST;
  PM_ID(m->data) = id;
  PM_PID(m->data) = gpid ? gpid() : 0;
  PM_TID(m->data) = gtid ? gtid() : 0;
  m->id = id;
  m->from = cli;
  q_push(srv, m);
  ulk();
  w = ev_wait(pe->ev, nt_ms(timeout));
  lk();
  if (w != 0) {
    st = ST_TIMEOUT;
  } else {
    st = pe->status;
    if (st == ST_OK && msg && pe->reply) {
      unsigned n2 = PM_TOTALLEN(pe->reply);
      if (len && *len && n2 > *len) n2 = (unsigned)*len;
      memcpy(msg, pe->reply, n2);
    }
  }
  pend_free(pe);
  ulk();
  if (st == ST_OK) *out = cli->h;
  else cli->closed = 1;
  wlog(st == ST_OK ? "ALPC: conectado a " : "ALPC: conexao recusada ou sem resposta: ", n);
  return st;
}

static WINAPI long NtAlpcAcceptConnectPort(HANDLE* out, HANDLE conn, DWORD fl, void* oa, void* pattrs, void* ctx,
                                           uint8_t* req, void* reqattrs, uint8_t accept) {
  struct apend* pe;
  struct aport* srv;
  struct aport* sc = 0;
  (void)fl; (void)oa; (void)pattrs; (void)reqattrs;
  if (out) *out = 0;
  if (!req) return ST_INVALID_PARAM;
  lk();
  srv = port_of(conn);
  pe = pend_find(PM_ID(req));
  if (!srv || !pe || !pe->waiter) {
    ulk();
    return ST_PORT_DISCONNECTED;
  }
  if (accept) {
    sc = port_new(P_SERVER_COMM);
    if (!sc) {
      ulk();
      return ST_NO_MEMORY;
    }
    sc->ctx = ctx;
    sc->server = srv;
    sc->peer = pe->waiter;
    pe->waiter->peer = sc;
    pe->status = ST_OK;
    pe->reply = msg_dup(req); /* o servidor pode ter escrito dados de volta */
  } else {
    pe->status = ST_CONNECTION_REFUSED;
  }
  ev_set(pe->ev);
  ulk();
  if (out && sc) *out = sc->h;
  return ST_OK;
}

static WINAPI long NtAlpcDisconnectPort(HANDLE h, DWORD fl) {
  struct aport* p;
  (void)fl;
  lk();
  p = port_of(h);
  if (p) {
    p->closed = 1;
    if (p->peer) {
      p->peer->closed = 1;
      ev_set(p->peer->h); /* quem espera no outro lado acorda e ve a porta fechada */
    }
  }
  ulk();
  return p ? ST_OK : ST_INVALID_HANDLE;
}

/* ---------- mandar e receber ---------- */
static long deliver(struct aport* p, DWORD fl, const uint8_t* msg, DWORD* outid) {
  API(gpid, "GetCurrentProcessId", DWORD(WINAPI*)(void));
  API(gtid, "GetCurrentThreadId", DWORD(WINAPI*)(void));
  struct apend* pe = pend_find(PM_ID(msg));
  struct amsg* m;
  struct aport* dst;
  DWORD id;
  /* resposta a um pedido sincrono pendente */
  if (pe && pe->waiter && PM_ID(msg) && !(fl & MSGFLG_SYNC_REQUEST)) {
    if (fl & MSGFLG_RELEASE && PM_TOTALLEN(msg) <= PM_HDR) return ST_OK;
    k_free(pe->reply);
    pe->reply = msg_dup(msg);
    if (pe->reply) PM_TYPE(pe->reply) = LPC_REPLY;
    pe->status = ST_OK;
    ev_set(pe->ev);
    return ST_OK;
  }
  if (fl & MSGFLG_RELEASE) return ST_OK; /* so solta a mensagem recebida */
  if (p->closed) return ST_PORT_DISCONNECTED;
  /* cliente -> porta de conexao do servidor; servidor -> cliente */
  dst = p->kind == P_CLIENT ? p->server : p->kind == P_SERVER_COMM ? p->peer : 0;
  if (!dst || dst->closed) return ST_PORT_DISCONNECTED;
  m = (struct amsg*)wzalloc(sizeof(*m));
  if (!m || !(m->data = msg_dup(msg))) {
    k_free(m);
    return ST_NO_MEMORY;
  }
  id = __sync_fetch_and_add(&next_id, 1);
  PM_ID(m->data) = id;
  PM_TYPE(m->data) = (fl & MSGFLG_SYNC_REQUEST) ? LPC_REQUEST : LPC_DATAGRAM;
  PM_PID(m->data) = gpid ? gpid() : 0;
  PM_TID(m->data) = gtid ? gtid() : 0;
  m->id = id;
  m->from = p;
  m->ctx = p->kind == P_CLIENT && p->peer ? p->peer->ctx : 0; /* o PortContext do accept */
  if (outid) *outid = id;
  q_push(dst, m);
  return ST_OK;
}
/* tira a primeira mensagem para buf; BUFFER_TOO_SMALL deixa na fila */
static long take(struct aport* p, uint8_t* buf, size_t* len, uint8_t* attrs) {
  struct amsg* m = p->q;
  unsigned n;
  if (!m) return ST_TIMEOUT;
  n = PM_TOTALLEN(m->data);
  if (len && *len && n > *len) {
    *len = n;
    return ST_BUFFER_TOO_SMALL;
  }
  memcpy(buf, m->data, n);
  if (len) *len = n;
  attrs_fill(attrs, m);
  p->q = m->next;
  if (!p->q) ev_reset(p->h);
  k_free(m->data);
  k_free(m);
  return ST_OK;
}

static WINAPI long NtAlpcSendWaitReceivePort(HANDLE h, DWORD fl, const uint8_t* smsg, void* sattrs, uint8_t* rmsg,
                                             size_t* rlen, uint8_t* rattrs, const int64_t* timeout) {
  struct aport* p;
  long st = ST_OK;
  DWORD id = 0, ms = nt_ms(timeout);
  struct apend* pe = 0;
  (void)sattrs;
  lk();
  p = port_of(h);
  if (!p) {
    ulk();
    return ST_INVALID_HANDLE;
  }
  if (smsg) {
    /* o pedido e a espera sao registrados sob a trava: a resposta (que tambem
     * passa pela trava) nao chega antes */
    st = deliver(p, fl, smsg, &id);
    if (st == ST_OK && (fl & MSGFLG_SYNC_REQUEST) && id) {
      pe = pend_new(id, p);
      if (!pe) st = ST_NO_MEMORY;
    }
  }
  if (st != ST_OK || !rmsg) {
    ulk();
    return st;
  }
  if (pe) { /* pedido sincrono: espera a resposta com o mesmo id */
    DWORD w;
    ulk();
    w = ev_wait(pe->ev, ms);
    lk();
    if (w != 0) {
      st = ST_TIMEOUT;
    } else if (pe->status == ST_OK && pe->reply) {
      unsigned n = PM_TOTALLEN(pe->reply);
      if (rlen && *rlen && n > *rlen) {
        *rlen = n;
        st = ST_BUFFER_TOO_SMALL;
      } else {
        struct amsg m;
        memset(&m, 0, sizeof(m));
        m.id = id;
        memcpy(rmsg, pe->reply, n);
        if (rlen) *rlen = n;
        attrs_fill(rattrs, &m);
      }
    } else {
      st = pe->status ? pe->status : ST_PORT_DISCONNECTED;
    }
    pend_free(pe);
    ulk();
    return st;
  }
  /* so receber */
  for (;;) {
    DWORD w;
    st = take(p, rmsg, rlen, rattrs);
    if (st != ST_TIMEOUT) break;
    if (p->closed) {
      st = ST_PORT_DISCONNECTED;
      break;
    }
    if (!ms) break;
    ulk();
    w = ev_wait(p->h, ms);
    lk();
    if (w != 0) {
      st = ST_TIMEOUT;
      break;
    }
  }
  ulk();
  return st;
}

static WINAPI long NtAlpcQueryInformation(HANDLE h, int cls, uint8_t* buf, DWORD len, DWORD* ret) {
  struct aport* p = port_of(h);
  if (!p) return ST_INVALID_HANDLE;
  if (cls != 0) return ST_NOT_SUPPORTED; /* so AlpcBasicInformation */
  if (ret) *ret = 0x10;
  if (!buf || len < 0x10) return ST_BUFFER_TOO_SMALL;
  memset(buf, 0, 0x10);
  *(DWORD*)(buf + 4) = 1;   /* SequenceNo */
  *(void**)(buf + 8) = p->ctx;
  return ST_OK;
}
static WINAPI long NtAlpcImpersonateClientOfPort(HANDLE h, void* msg, void* r) {
  (void)h; (void)msg; (void)r;
  wthread_impersonate(1); /* um usuario so: o token e o do processo (sec.c) */
  return ST_OK;
}

#define S(n) {#n, (void*)n}
const struct wine_sym alpc_syms[] = {
    S(NtAlpcCreatePort), S(NtAlpcConnectPort), S(NtAlpcAcceptConnectPort), S(NtAlpcDisconnectPort),
    S(NtAlpcSendWaitReceivePort), S(NtAlpcQueryInformation), S(NtAlpcImpersonateClientOfPort),
    S(AlpcInitializeMessageAttribute), S(AlpcGetMessageAttribute),
    {0, 0}};
