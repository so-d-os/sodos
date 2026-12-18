/*
 * net.c - WS2_32/MSWSOCK sobre os soquetes do SODOS (k_sock_*): TCP cliente.
 *
 * O modelo que os programas modernos usam (o runtime do Go, por exemplo) e
 * E/S sobreposta com porta de conclusao: WSARecv/WSASend/ConnectEx devolvem
 * ERROR_IO_PENDING e o resultado chega por GetQueuedCompletionStatusEx. Os
 * soquetes do SODOS nao bloqueiam e nao avisam; entao cada soquete guarda a
 * operacao pendente e wnet_poll() (chamado pelas esperas da porta, obj.c)
 * tenta de novo e posta a conclusao. Sockets bloqueantes (connect/recv/send
 * sem OVERLAPPED) esperam em laco curto.
 *
 * OVERLAPPED.Internal recebe um NTSTATUS (0 = ok), como no Windows.
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"

int wiocp_post(struct wobj* port, DWORD bytes, uintptr_t key, void* ov); /* obj.c */

/* rastro (WINEDEBUG=2): as primeiras chamadas de cada funcao de soquete */
#define NTR(nome, v) do { static int n_; if (wine_debug >= 2 && n_ < 8) { n_++; wlogx("rede> " nome " ", (uint64_t)(v)); } } while (0)
#define WSAEINTR 10004
#define WSAEFAULT 10014
#define WSAEINVAL 10022
#define WSAEWOULDBLOCK 10035
#define WSAENOTSOCK 10038
#define WSAEOPNOTSUPP 10045
#define WSAEAFNOSUPPORT 10047
#define WSAECONNRESET 10054
#define WSAENOBUFS 10055
#define WSAENOTCONN 10057
#define WSAENETUNREACH 10051
#define WSAETIMEDOUT 10060
#define WSAECONNREFUSED 10061
#define WSAHOST_NOT_FOUND 11001
#define SOCKET_ERROR (-1)

#define ST_CANCELLED 0xC0000120u
#define ST_REFUSED 0xC0000236u
#define ST_RESET 0xC000020Du
#define ST_TIMEOUT 0xC00000B5u

struct overlapped {
  uintptr_t internal, internal_high;
  DWORD off, off_high;
  HANDLE event;
};
struct wsabuf {
  uint32_t len;
  char* buf;
};
struct sockaddr_in4 {
  uint16_t family;
  uint16_t port;      /* ordem de rede */
  uint8_t addr[4];
  uint8_t zero[8];
};

/* estado do soquete, em wobj.p2 */
struct wsock {
  int k;                    /* handle do SODOS; 0 = ainda nao conectou */
  int connected, failed;
  int nonblock;
  int skip_ok;              /* FILE_SKIP_COMPLETION_PORT_ON_SUCCESS */
  /* operacoes pendentes */
  struct overlapped* c_ov;
  struct overlapped* r_ov;
  char* r_buf;
  uint32_t r_len;
  struct wsend* sq;         /* WSASend esperando espaco, na ordem */
  struct wsock* next;
  struct wobj* obj;
  /* WSAEventSelect */
  HANDLE ev;                /* 0 = sem selecao */
  long mask;                /* FD_* pedidos */
  long fired;               /* FD_* ocorridos e ainda nao lidos (WSAEnumNetworkEvents) */
  int err[10];              /* iErrorCode por bit */
  int rd_armed, wr_armed, conn_seen, close_seen;
  uint64_t rx, tx;          /* bytes (log) */
  int rx_logged;
  int last_st;              /* ultimo k_sock_poll visto pelo select (rastro) */
  int lport;                /* porta do bind (ordem do host) */
  int listening;            /* listen: k e uma porta do TCP local */
  struct waccept* aq;       /* AcceptEx esperando uma conexao, na ordem */
  int dgram;                /* UDP: existe, mas nao conecta nem troca dados (new_socket) */
};
/* Um WSASend pendente. No Windows um envio sobreposto so termina com todos os
 * bytes de todos os pedacos entregues, e o programa nao confere (a libuv manda
 * uma resposta HTTP em varios pedacos). Antes saia so o comeco do primeiro
 * pedaco, e o DeepSeek Harness recebia respostas truncadas. */
struct wsend {
  struct wsend* next;
  struct overlapped* ov;
  uint32_t nb, i, off;      /* pedacos; o que vem agora e quanto dele ja foi */
  uint32_t total;           /* bytes ja entregues */
  struct wsabuf b[1];
};
/* um AcceptEx pendente */
struct waccept {
  struct waccept* next;
  struct overlapped* ov;
  uintptr_t s;              /* soquete que o programa ja criou para a conexao */
  uint8_t* buf;
  DWORD rlen, llen;         /* bytes para dados e para o endereco local em buf */
};

/* Um IOCTL_AFD_POLL pendente (NtDeviceIoControlFile, ntio.c). O Bun 1.4.6 espera
 * os soquetes assim: um soquete auxiliar (peer), ligado a porta de conclusao,
 * recebe o pedido, que diz qual soquete e quais eventos. */
struct ntiosb {
  uintptr_t status, info;
};
struct wafd {
  struct wafd* next;
  struct wsock* peer;       /* soquete auxiliar: porta e chave da conclusao */
  struct wsock* s;          /* o soquete vigiado */
  uintptr_t h;              /* o handle dele */
  struct ntiosb* io;
  void* ctx;                /* o que sai da porta */
  uint8_t* out;             /* AFD_POLL_INFO de quem pediu */
  uint32_t want;
  int excl;
  uint64_t until;           /* wnow_ms do prazo; 0 = sem prazo */
};
struct wnet {
  struct wafd* afd;
  int trace_n;              /* rastro de dados por processo (WINEDEBUG=2) */
  struct wsock* socks;
  int started;
  int watcher;  /* thread vigia ja criada */
  volatile int poll_busy; /* uma thread por vez anda os soquetes DESTE processo */
};

static struct wnet* net_get(void) {
  struct wproc* p = wp();
  if (!p->net) p->net = wzalloc(sizeof(struct wnet));
  return (struct wnet*)p->net;
}
/* trava dos soquetes do processo (wnet.poll_busy) */
static volatile int net_nolock;
static volatile int* net_lockw(void) {
  struct wnet* n = net_get();
  return n ? &n->poll_busy : &net_nolock;
}

/* rastro do fluxo (so programas sem WSAEventSelect/overlapped: o Bun): os
 * primeiros 600 eventos de cada processo */
static void ntrace(const char* what, struct wsock* k, int64_t v) {
  struct wnet* n;
  if (wine_debug < 2 || !k || k->ev) return;
  n = net_get();
  if (!n || n->trace_n >= 600) return;
  n->trace_n++;
  wlogx(what, ((uint64_t)(uint32_t)k->k << 32) | (uint32_t)v);
}
static struct wsock* sock_of(uintptr_t s, struct wobj** obj) {
  struct wobj* o = wh_get((HANDLE)s, OBJ_SOCKET);
  if (obj) *obj = o;
  if (!o) {
    wset_lasterr(WSAENOTSOCK);
    return 0;
  }
  return (struct wsock*)o->p2;
}

/* ---------- TCP local (127.0.0.1) entre programas do Windows ----------
 * O kernel so tem soquete cliente (k_sock_connect): listen/accept nao
 * existiam e um servidor (o fbserver.exe do Firebird na porta 3050) achava
 * que escutava, nao recebia ninguem e criava threads ate acabar a memoria.
 * Aqui o servidor e o cliente sao programas do WINE: bind+listen registram a
 * porta numa tabela de memoria compartilhada (k_malloc_shared, abaixo de
 * 4 GB: vale para o WINE de 32 e de 64 bits) publicada no registro de nomes
 * do kernel ("WINELB": vale para todas as copias do WINE.DLL); connect para
 * 127.0.0.1 numa porta registrada vira uma conexao com duas filas circulares
 * (uma por sentido), e o accept tira da fila do servidor. Porta sem servidor
 * local continua indo ao kernel, como antes.
 * Handles: LB_FLAG | (conexao << 1) | lado (0 cliente, 1 servidor), ou
 * LB_FLAG | LB_LSN | porta registrada. */
void* k_svc_get(const char* name);
int k_svc_set(const char* name, void* p);
#define LB_FLAG 0x40000000
#define LB_LSN 0x20000000
#define LB_PORTS 32
#define LB_CONNS 128
#define LB_RING (32 * 1024)
#define LB_MAGIC 0x324C4E57u /* "WNL2": layout fixo (32 e 64 bits) */
struct lb_ring {
  volatile uint32_t w, r; /* contadores livres: w - r = bytes na fila */
  uint8_t d[LB_RING];
};
struct lb_conn {
  volatile int wclosed[2];   /* o lado nao envia mais (shutdown/close) */
  volatile int gone[2];      /* o lado fechou o handle */
  uint32_t kpid[2];
  uint16_t port, cport;      /* porta do servidor e "porta" do cliente */
  struct lb_ring ring[2];    /* ring[lado] = o que o lado envia */
};
struct lb_lsn {
  volatile int used;
  uint16_t port;
  uint32_t kpid;
  volatile uint32_t qh, qt;  /* fila de conexoes ainda sem accept */
  int q[32];
};
struct lb_tab {
  uint32_t magic;
  volatile int lock;
  uint16_t eph;
  struct lb_lsn L[LB_PORTS];
  uint32_t C[LB_CONNS];      /* ponteiros em 32 bits: a mesma tabela e lida pelo WINE de
                              * 32 e pelo de 64 (CRASH.LOG de 04/12/2026: com ponteiros
                              * de 8 bytes o 64 lia lixo no wnet_pid_gone) */
};
#define LBC(t, i) ((struct lb_conn*)(uintptr_t)(t)->C[i])
static struct lb_tab* lb_tab_p;
static struct lb_tab* lb_get(int create) {
  struct lb_tab* t = lb_tab_p;
  if (t) return t;
  t = (struct lb_tab*)k_svc_get("WINELB");
  if (t && (uintptr_t)t < 0xFFFFFFFFu && t->magic == LB_MAGIC) return lb_tab_p = t;
  if (!create) return 0;
  t = (struct lb_tab*)k_malloc_shared((uint32_t)sizeof(*t));
  if (!t || (uintptr_t)t >= 0xFFFFFFFFu) return 0;
  memset(t, 0, sizeof(*t));
  t->magic = LB_MAGIC;
  t->eph = 49152;
  if (k_svc_set("WINELB", t) != 0) {
    k_free_shared(t);
    return 0;
  }
  /* dois processos criando ao mesmo tempo: vale o que ficou registrado */
  lb_tab_p = (struct lb_tab*)k_svc_get("WINELB");
  if (lb_tab_p != t) k_free_shared(t);
  return lb_tab_p;
}
static int lb_is(int k) { return (k & LB_FLAG) != 0; }
static struct lb_conn* lb_conn_of(int k, int* side) {
  struct lb_tab* t = lb_get(0);
  int ci = (k & 0xFFFF) >> 1;
  if (!t || (k & LB_LSN) || ci >= LB_CONNS) return 0;
  if (side) *side = k & 1;
  return LBC(t, ci);
}
static uint32_t lb_used(const struct lb_ring* r) { return r->w - r->r; }

/* bits como o k_sock_poll: 1 ler, 2 escrever, 4 fechado/erro, 8 conectado */
static int lb_poll(int k) {
  struct lb_tab* t = lb_get(0);
  if (!t) return 4;
  if (k & LB_LSN) {
    struct lb_lsn* l = &t->L[k & 0xFF];
    return l->used && l->qh != l->qt ? 1 : 0;
  }
  {
    int side, st = 8;
    struct lb_conn* c = lb_conn_of(k, &side);
    const struct lb_ring* in;
    if (!c) return 4;
    in = &c->ring[!side];
    if (lb_used(in)) st |= 1;
    if (LB_RING - lb_used(&c->ring[side]) > 0 && !c->gone[!side]) st |= 2;
    if (c->wclosed[!side] && !lb_used(in)) st |= 1 | 4; /* o outro lado acabou: recv devolve 0 */
    return st;
  }
}
/* como o k_sock_recv: lidos, 0 fim, -1 sem dados agora, -2 erro */
static int lb_recv(int k, char* buf, int cap, int peek) {
  int side;
  struct lb_conn* c = lb_conn_of(k, &side);
  struct lb_ring* in;
  uint32_t n, i, r;
  if (!c) return -2;
  in = &c->ring[!side];
  n = lb_used(in);
  if (!n) return c->wclosed[!side] ? 0 : -1;
  if (cap <= 0) return 0;
  if (n > (uint32_t)cap) n = (uint32_t)cap;
  r = in->r;
  for (i = 0; i < n; i++) buf[i] = (char)in->d[(r + i) % LB_RING];
  if (!peek) {
    __sync_synchronize();
    in->r = r + n;
  }
  return (int)n;
}
/* como o k_sock_send: aceitos, -1 cheio, -2 erro */
static int lb_send(int k, const char* buf, int len) {
  int side;
  struct lb_conn* c = lb_conn_of(k, &side);
  struct lb_ring* out;
  uint32_t space, n, i, w;
  if (!c) return -2;
  if (c->gone[!side] || c->wclosed[side]) return -2;
  out = &c->ring[side];
  space = LB_RING - lb_used(out);
  if (!space) return -1;
  n = (uint32_t)len < space ? (uint32_t)len : space;
  w = out->w;
  for (i = 0; i < n; i++) out->d[(w + i) % LB_RING] = (uint8_t)buf[i];
  __sync_synchronize();
  out->w = w + n;
  return (int)n;
}
static void lb_free_conn_locked(struct lb_tab* t, int ci) {
  struct lb_conn* c = LBC(t, ci);
  if (!c) return;
  t->C[ci] = 0;
  k_free_shared(c);
}
static void lb_close(int k) {
  struct lb_tab* t = lb_get(0);
  if (!t) return;
  wglock(&t->lock);
  if (k & LB_LSN) {
    struct lb_lsn* l = &t->L[k & 0xFF];
    /* conexoes que ninguem aceitou: o cliente ve o fim */
    while (l->qh != l->qt) {
      int ci = l->q[l->qh % 32];
      l->qh++;
      if (t->C[ci]) {
        LBC(t, ci)->wclosed[1] = 1;
        LBC(t, ci)->gone[1] = 1;
      }
    }
    l->used = 0;
  } else {
    int ci = (k & 0xFFFF) >> 1, side = k & 1;
    struct lb_conn* c = ci < LB_CONNS ? LBC(t, ci) : 0;
    if (c) {
      c->wclosed[side] = 1;
      c->gone[side] = 1;
      if (c->gone[!side]) lb_free_conn_locked(t, ci);
    }
  }
  wgunlock(&t->lock);
}
static void lb_shutdown_send(int k) {
  int side;
  struct lb_conn* c = lb_conn_of(k, &side);
  if (c) c->wclosed[side] = 1;
}
/* listen: registra a porta (0 = escolhe uma). Devolve o handle ou 0. */
static int lb_listen(int* port) {
  struct lb_tab* t = lb_get(1);
  int i, li = -1;
  if (!t) return 0;
  wglock(&t->lock);
  if (!*port) *port = t->eph++;
  for (i = 0; i < LB_PORTS; i++) {
    if (t->L[i].used && t->L[i].port == *port) {
      wgunlock(&t->lock);
      return -1; /* WSAEADDRINUSE */
    }
    if (!t->L[i].used && li < 0) li = i;
  }
  if (li >= 0) {
    t->L[li].port = (uint16_t)*port;
    t->L[li].kpid = wp()->kpid;
    t->L[li].qh = t->L[li].qt = 0;
    t->L[li].used = 1;
  }
  wgunlock(&t->lock);
  return li < 0 ? 0 : LB_FLAG | LB_LSN | li;
}
/* connect a 127.0.0.1:port: 0 = ninguem escuta aqui (vai ao kernel) */
static int lb_connect(int port) {
  struct lb_tab* t = lb_get(0);
  struct lb_conn* c;
  int i, li = -1, ci = -1;
  if (!t) return 0;
  wglock(&t->lock);
  for (i = 0; i < LB_PORTS; i++)
    if (t->L[i].used && t->L[i].port == port) li = i;
  if (li >= 0 && t->L[li].qt - t->L[li].qh < 32)
    for (i = 0; i < LB_CONNS; i++)
      if (!t->C[i]) {
        ci = i;
        break;
      }
  if (li < 0 || ci < 0) {
    wgunlock(&t->lock);
    if (li >= 0 && wine_debug) wlogx("rede local: fila cheia, porta ", (uint64_t)port);
    return 0;
  }
  c = (struct lb_conn*)k_malloc_shared((uint32_t)sizeof(*c));
  if (!c || (uintptr_t)c >= 0xFFFFFFFFu) {
    wgunlock(&t->lock);
    return 0;
  }
  memset(c, 0, sizeof(*c));
  c->port = (uint16_t)port;
  c->cport = t->eph++;
  if (t->eph < 49152) t->eph = 49152;
  c->kpid[0] = wp()->kpid;
  t->C[ci] = (uint32_t)(uintptr_t)c;
  t->L[li].q[t->L[li].qt % 32] = ci;
  __sync_synchronize();
  t->L[li].qt++;
  wgunlock(&t->lock);
  if (wine_debug) wlogx("rede local: conectado a porta ", (uint64_t)port);
  return LB_FLAG | (ci << 1);
}
/* accept: a proxima conexao da fila, ou 0 */
static int lb_accept(int lk) {
  struct lb_tab* t = lb_get(0);
  struct lb_lsn* l;
  int ci = -1;
  if (!t) return 0;
  l = &t->L[lk & 0xFF];
  wglock(&t->lock);
  while (l->qh != l->qt && ci < 0) {
    int c = l->q[l->qh % 32];
    l->qh++;
    if (t->C[c] && !LBC(t, c)->gone[0]) ci = c;
  }
  if (ci >= 0) LBC(t, ci)->kpid[1] = wp()->kpid;
  wgunlock(&t->lock);
  return ci < 0 ? 0 : LB_FLAG | (ci << 1) | 1;
}
/* enderecos: tudo em 127.0.0.1 */
static void lb_info(int k, int* lport, int* rport) {
  struct lb_tab* t = lb_get(0);
  *lport = *rport = 0;
  if (!t) return;
  if (k & LB_LSN) {
    *lport = t->L[k & 0xFF].port;
  } else {
    int side;
    struct lb_conn* c = lb_conn_of(k, &side);
    if (!c) return;
    *lport = side ? c->port : c->cport;
    *rport = side ? c->cport : c->port;
  }
}
/* fim de um processo (wine_pid_gone): as portas e conexoes dele saem */
static void lb_gone_locked(struct lb_tab* t, uint32_t kpid);
/* Laco do WIN: trava com prazo; ocupada, o pid sai no proximo fim de processo. */
static struct wgone lb_gone;
void wnet_pid_gone(uint32_t kpid) {
  struct lb_tab* t = lb_get(0);
  uint32_t g;
  if (!t) return;
  if (!wgone_add(&lb_gone, kpid)) wlogx("net: fila de fim de processo cheia, pid ", kpid);
  if (!wglock_ms(&t->lock, WGONE_MS)) {
    wlogx("net: trava do TCP local ocupada no fim do processo (fica para o proximo), pid ", kpid);
    return;
  }
  while ((g = wgone_next(&lb_gone))) lb_gone_locked(t, g);
  wgunlock(&t->lock);
}
static void lb_gone_locked(struct lb_tab* t, uint32_t kpid) {
  int i;
  for (i = 0; i < LB_PORTS; i++)
    if (t->L[i].used && t->L[i].kpid == kpid) t->L[i].used = 0;
  for (i = 0; i < LB_CONNS; i++) {
    struct lb_conn* c = LBC(t, i);
    int s;
    if (!c) continue;
    for (s = 0; s < 2; s++)
      if (c->kpid[s] == kpid) {
        c->wclosed[s] = 1;
        c->gone[s] = 1;
      }
    if (c->gone[0] && c->gone[1]) lb_free_conn_locked(t, i);
  }
}
/* o resto do net.c chama estas no lugar do k_sock_* */
static int sk_poll(int k) { return lb_is(k) ? lb_poll(k) : k_sock_poll(k); }
static int sk_recv(int k, char* b, int n, int peek) { return lb_is(k) ? lb_recv(k, b, n, peek) : k_sock_recv(k, b, n, peek); }
static int sk_send(int k, const char* b, int n) { return lb_is(k) ? lb_send(k, b, n) : k_sock_send(k, b, n); }
static void sk_close(int k) {
  if (lb_is(k)) lb_close(k);
  else k_sock_close(k);
}

static DWORD st_to_wsa(uintptr_t st) {
  switch ((uint32_t)st) {
    case 0: return 0;
    case ST_CANCELLED: return 995;
    case ST_REFUSED: return WSAECONNREFUSED;
    case ST_RESET: return WSAECONNRESET;
    case ST_TIMEOUT: return WSAETIMEDOUT;
  }
  return WSAECONNRESET;
}

static void complete(struct wsock* s, struct overlapped* ov, uint32_t status, uint32_t bytes) {
  struct wobj* o = s->obj;
  ov->internal = status;
  ov->internal_high = bytes;
  if (o->p1 && !((uintptr_t)ov->event & 1)) wiocp_post((struct wobj*)o->p1, bytes, (uintptr_t)o->u1, ov);
  if ((uintptr_t)ov->event & ~(uintptr_t)1) {
    struct wobj* e = wh_get((HANDLE)((uintptr_t)ov->event & ~(uintptr_t)1), OBJ_EVENT);
    if (e) {
      e->signaled = 1;
      wsignal();
    }
  }
}

/* ---------- IOCTL_AFD_POLL ---------- */
#define AFD_RECEIVE 0x1u
#define AFD_SEND 0x4u
#define AFD_DISCONNECT 0x8u
#define AFD_ABORT 0x10u
#define AFD_LOCAL_CLOSE 0x20u
#define AFD_ACCEPT 0x80u
#define AFD_CONNECT_FAIL 0x100u
/* dos eventos pedidos, os que ja valem */
static uint32_t afd_ready(struct wsock* k, uint32_t want) {
  uint32_t ev = 0;
  int st;
  if (!k->k) return 0;
  st = sk_poll(k->k);
  if (k->listening) return (st & 1) ? want & AFD_ACCEPT : 0;
  if (st & 8) k->connected = 1;
  if (!k->connected) {
    if (!(st & 4)) return 0;
    k->failed = 1; /* SO_ERROR */
    return want & (AFD_CONNECT_FAIL | AFD_ABORT);
  }
  if (st & 1) ev |= AFD_RECEIVE;
  if (st & 2) ev |= AFD_SEND | 0x40u /* CONNECT */;
  if (st & 4) ev |= AFD_RECEIVE | AFD_DISCONNECT; /* recv devolve 0 ou o erro */
  ev &= want;
  if (!ev && (st & 4) && !(want & (AFD_RECEIVE | AFD_DISCONNECT))) ev = want & (AFD_ABORT | AFD_SEND);
  return ev;
}
/* termina um pedido ja fora da lista */
static void afd_done(struct wafd* a, uint32_t status, uint32_t ev, int post) {
  struct wobj* o = a->peer ? a->peer->obj : 0;
  uint32_t n = status || !ev ? 0 : 1, bytes = status ? 0 : 16 + 16 * n;
  if (status == 0x102u) *(uint32_t*)(a->out + 8) = 0; /* prazo: nenhum soquete pronto */
  if (!status) {
    *(uint32_t*)(a->out + 8) = n;
    *(uintptr_t*)(a->out + 16) = a->h;
    *(uint32_t*)(a->out + 24) = ev;
    *(uint32_t*)(a->out + 28) = (ev & AFD_CONNECT_FAIL) ? ST_REFUSED : 0;
  }
  a->io->info = bytes;
  __atomic_store_n(&a->io->status, (uintptr_t)status, __ATOMIC_RELEASE);
  if (post && o && o->p1 && a->ctx) wiocp_post((struct wobj*)o->p1, bytes, (uintptr_t)o->u1, a->ctx);
  k_free(a);
}
/* wnet_poll, com a trava dos soquetes */
static void afd_step(struct wnet* n) {
  struct wafd** pp = &n->afd;
  while (*pp) {
    struct wafd* a = *pp;
    uint32_t ev = afd_ready(a->s, a->want);
    int late = !ev && a->until && wnow_ms() >= a->until;
    if (!ev && !late) {
      pp = &a->next;
      continue;
    }
    *pp = a->next;
    afd_done(a, late ? 0x102u /* STATUS_TIMEOUT */ : 0, ev, 1);
  }
}
/* wsock_close: o soquete vigiado ou o auxiliar fechou */
static void afd_sock_gone(struct wnet* n, struct wsock* s) {
  struct wafd** pp = &n->afd;
  while (*pp) {
    struct wafd* a = *pp;
    if (a->s != s && a->peer != s) {
      pp = &a->next;
      continue;
    }
    *pp = a->next;
    if (a->peer == s) afd_done(a, ST_CANCELLED, 0, 0);
    else afd_done(a, 0, AFD_LOCAL_CLOSE, 1);
  }
}
/* 1 = atendido, status em *st; 0 = o handle nao e um soquete */
int wafd_poll(HANDLE h, struct ntiosb* io, void* ctx, const void* in, DWORD nin, void* out, DWORD nout, long* st) {
  struct wobj *po = wh_get(h, OBJ_SOCKET), *so;
  struct wsock *peer = po ? (struct wsock*)po->p2 : 0, *s;
  const uint8_t* q = (const uint8_t*)in;
  struct wnet* n = net_get();
  struct wafd* a;
  int64_t tmo;
  uint32_t ev;
  int skip;
  if (!peer || !n) return 0;
  if (!io || !in || !out || nin < 32 || nout < 32) {
    *st = (long)0xC000000Du;
    return 1;
  }
  tmo = *(const int64_t*)q;
  so = wh_get(*(HANDLE const*)(q + 16), OBJ_SOCKET);
  s = so ? (struct wsock*)so->p2 : 0;
  if (!s || *(const uint32_t*)(q + 8) != 1) {
    *st = s ? (long)0xC000000Du : (long)0xC0000008u; /* so um soquete por pedido */
    return 1;
  }
  a = (struct wafd*)wzalloc(sizeof(*a));
  if (!a) {
    *st = (long)0xC0000017u;
    return 1;
  }
  a->peer = peer;
  a->s = s;
  a->h = *(const uintptr_t*)(q + 16);
  a->io = io;
  a->ctx = ctx;
  a->out = (uint8_t*)out;
  a->want = *(const uint32_t*)(q + 24);
  a->excl = *(const uint32_t*)(q + 12) != 0;
  skip = peer->skip_ok;
  k_net_pump();
  wglock(net_lockw());
  if (a->excl) { /* um pedido exclusivo encerra os exclusivos anteriores do soquete */
    struct wafd** pp = &n->afd;
    while (*pp) {
      struct wafd* b = *pp;
      if (!b->excl || b->s != s || b->peer != peer) {
        pp = &b->next;
        continue;
      }
      *pp = b->next;
      afd_done(b, ST_CANCELLED, 0, 1);
    }
  }
  ev = afd_ready(s, a->want);
  if (ev || tmo == 0) {
    *st = ev ? 0 : 0x102;
    afd_done(a, ev ? 0 : 0x102u, ev, !skip);
    wgunlock(net_lockw());
    return 1;
  }
  if (tmo < 0) a->until = wnow_ms() + (uint64_t)(-tmo / 10000) + 1;
  io->status = 0x103;
  io->info = 0;
  a->next = n->afd;
  n->afd = a;
  wgunlock(net_lockw());
  wsignal(); /* quem espera na porta passa a vigiar a rede */
  *st = 0x103;
  return 1;
}
/* NtCancelIoFileEx: io = 0 cancela todos os do soquete auxiliar */
int wafd_cancel(HANDLE h, struct ntiosb* io) {
  struct wobj* po = wh_get(h, OBJ_SOCKET);
  struct wnet* n = (struct wnet*)wp()->net;
  struct wafd** pp;
  int hit = 0;
  if (!po || !po->p2 || !n) return 0;
  wglock(net_lockw());
  for (pp = &n->afd; *pp;) {
    struct wafd* a = *pp;
    if (a->peer != (struct wsock*)po->p2 || (io && a->io != io)) {
      pp = &a->next;
      continue;
    }
    *pp = a->next;
    afd_done(a, ST_CANCELLED, 0, 1);
    hit++;
  }
  wgunlock(net_lockw());
  return hit;
}

static void count_io(struct wsock* s, int rx, int n) {
  if (n <= 0) return;
  if (rx) {
    s->rx += (uint64_t)n;
    if (wine_debug && !s->rx_logged) {
      s->rx_logged = 1;
      wlogx("rede: primeiros bytes recebidos, soquete ", (uint64_t)s->k);
    }
  } else {
    if (wine_debug && !s->tx) wlogx("rede: primeiros bytes enviados, soquete ", (uint64_t)s->k);
    s->tx += (uint64_t)n;
  }
}

/* manda o que couber dos pedacos: 1 = tudo, 0 = encheu, -1 = a conexao caiu */
static int send_some(struct wsock* s, const struct wsabuf* b, uint32_t nb, uint32_t* i, uint32_t* off,
                     uint32_t* total) {
  while (*i < nb) {
    uint32_t left = b[*i].len - *off;
    int n;
    if (!left) {
      ++*i;
      *off = 0;
      continue;
    }
    n = sk_send(s->k, (const char*)b[*i].buf + *off, (int)left);
    count_io(s, 0, n);
    if (n == -2) return -1;
    if (n <= 0) return 0;
    *off += (uint32_t)n;
    *total += (uint32_t)n;
  }
  return 1;
}
static void send_cancel(struct wsock* s, struct overlapped* ov, int* n) {
  struct wsend** pp = &s->sq;
  while (*pp) {
    struct wsend* w = *pp;
    if (ov && w->ov != ov) {
      pp = &w->next;
      continue;
    }
    *pp = w->next;
    complete(s, w->ov, ST_CANCELLED, 0);
    k_free(w);
    if (n) ++*n;
  }
}
static void put_addr(struct sockaddr_in4* a, unsigned ip, int port);
/* AcceptEx: cada conexao que chegou vai para o pedido mais antigo */
static void accept_step(struct wsock* s) {
  while (s->aq) {
    struct waccept* a = s->aq;
    struct wobj* o;
    struct wsock* n;
    struct overlapped* ov = a->ov;
    int lp, rp, ck = lb_accept(s->k);
    if (!ck) return;
    s->aq = a->next;
    o = wh_get((HANDLE)a->s, OBJ_SOCKET);
    n = o ? (struct wsock*)o->p2 : 0;
    if (!n) { /* o programa fechou o soquete que ia receber a conexao */
      lb_close(ck);
      k_free(a);
      complete(s, ov, ST_CANCELLED, 0);
      continue;
    }
    n->k = ck;
    n->connected = 1;
    if (a->buf && a->llen >= 16) {
      lb_info(ck, &lp, &rp);
      put_addr((struct sockaddr_in4*)(a->buf + a->rlen), 0x7F000001u, lp);
      put_addr((struct sockaddr_in4*)(a->buf + a->rlen + a->llen), 0x7F000001u, rp);
    }
    if (wine_debug) wlogx("rede local: conexao aceita (AcceptEx) na porta ", (uint64_t)s->lport);
    k_free(a);
    complete(s, ov, 0, 0);
  }
}
/* tira um pedido (ov = 0: todos); com a trava dos soquetes */
static int accept_cancel(struct wsock* s, struct overlapped* ov) {
  struct waccept** pp = &s->aq;
  int n = 0;
  while (*pp) {
    struct waccept* a = *pp;
    if (ov && a->ov != ov) {
      pp = &a->next;
      continue;
    }
    *pp = a->next;
    complete(s, a->ov, ST_CANCELLED, 0);
    k_free(a);
    n++;
  }
  return n;
}

/* Anda as operacoes pendentes de um soquete. */
static void sock_step(struct wsock* s) {
  int st;
  if (!s->k) return;
  st = sk_poll(s->k);
  if (s->aq) {
    if (st & 1) accept_step(s);
    return;
  }
  if (s->c_ov) {
    if (st & 8) {
      struct overlapped* ov = s->c_ov;
      s->c_ov = 0;
      s->connected = 1;
      if (wine_debug) wlogx("rede: conectado, soquete ", (uint64_t)s->k);
      complete(s, ov, 0, 0);
    } else if (st & 4) {
      struct overlapped* ov = s->c_ov;
      s->c_ov = 0;
      s->failed = 1;
      if (wine_debug) wlogx("rede: conexao recusada, soquete ", (uint64_t)s->k);
      complete(s, ov, ST_REFUSED, 0);
    }
  } else if (!s->connected && (st & 8)) {
    s->connected = 1;
  }
  if (s->r_ov && (st & (1 | 4))) {
    int n = sk_recv(s->k, s->r_buf, (int)s->r_len, 0);
    count_io(s, 1, n);
    if (n == -2 && wine_debug) wlogx("rede: conexao fechada pelo outro lado, soquete ", (uint64_t)s->k);
    if (n != -1) {
      struct overlapped* ov = s->r_ov;
      s->r_ov = 0;
      complete(s, ov, n < 0 ? ST_RESET : 0, n < 0 ? 0 : (uint32_t)n);
    }
  }
  while (s->sq && (st & (2 | 4))) {
    struct wsend* w = s->sq;
    int r = send_some(s, w->b, w->nb, &w->i, &w->off, &w->total);
    struct overlapped* ov = w->ov;
    uint32_t total = w->total;
    if (!r) break; /* sem espaco: continua depois */
    s->sq = w->next;
    k_free(w);
    complete(s, ov, r < 0 ? ST_RESET : 0, r < 0 ? 0 : total);
  }
}

#define FD_READ 1
#define FD_WRITE 2
#define FD_CONNECT 16
#define FD_CLOSE 32
static void ev_fire(struct wsock* s, long what, int bit, int err) {
  struct wobj* e;
  if (!(s->mask & what)) return;
  s->fired |= what;
  s->err[bit] = err;
  e = s->ev ? wh_get(s->ev, OBJ_EVENT) : 0;
  if (e) {
    e->signaled = 1;
    wsignal();
  }
}
/* WSAEventSelect: o estado do soquete vira FD_* no evento */
static void sock_events(struct wsock* s) {
  int st;
  if (!s->ev || !s->k) return;
  st = sk_poll(s->k);
  if (s->listening) { /* porta do TCP local: alguem esperando o accept */
    if (s->rd_armed && (st & 1)) {
      s->rd_armed = 0;
      ev_fire(s, 8 /* FD_ACCEPT */, 3, 0);
    }
    return;
  }
  if (!s->conn_seen && (st & (8 | 4))) {
    s->conn_seen = 1;
    if (wine_debug) wlogx((st & 8) ? "rede: FD_CONNECT ok, soquete " : "rede: FD_CONNECT falhou, soquete ", (uint64_t)s->k);
    if (st & 8) s->connected = 1;
    ev_fire(s, FD_CONNECT, 4, (st & 8) ? 0 : WSAECONNREFUSED);
    if (st & 8) s->wr_armed = 1;
  }
  if (!s->connected) return;
  if (s->rd_armed && (st & 1)) {
    s->rd_armed = 0;
    ev_fire(s, FD_READ, 0, 0);
  }
  if (s->wr_armed && (st & 2)) {
    s->wr_armed = 0;
    ev_fire(s, FD_WRITE, 1, 0);
  }
  if (!s->close_seen && (st & 4)) {
    s->close_seen = 1;
    ev_fire(s, FD_CLOSE, 5, 0);
  }
}

/* A trava era uma static, que no WINE.DLL e de TODOS os processos: um KILL
 * no processo de rede do Chrome no meio do poll (ele passa aqui a cada 5 ms)
 * a deixava presa, e dai em diante nenhum processo daquela copia andava os
 * soquetes. O YouTube abria do cache e o video ficava carregando para
 * sempre (30/11/2026). Agora e do processo, e os soquetes sao dele. */
void wnet_poll(void) {
  struct wnet* n = (struct wnet*)wp()->net;
  struct wsock* s;
  int pending = 0;
  if (!n || !n->socks) return;
  if (n->afd) pending = 1;
  /* uma thread por vez mexe nos soquetes */
  if (!wgtrylock(&n->poll_busy)) return;
  /* sem operacao pendente nao ha o que conferir: nada de chamar o kernel */
  for (s = n->socks; s; s = s->next)
    if (s->c_ov || s->r_ov || s->sq || s->ev || s->aq) pending = 1;
  if (pending) {
    k_net_pump();
    for (s = n->socks; s; s = s->next) {
      sock_step(s);
      sock_events(s);
    }
    afd_step(n);
  }
  wgunlock(&n->poll_busy);
}

static void poll_wait(int ms) {
  static volatile int w;
  wnet_poll();
  k_futex_wait(&w, 0, ms);
}

/* Vigia da rede do processo: quem espera um evento (WSAEventSelect ou o
 * evento de um OVERLAPPED) nao passa pela porta de conclusao, entao uma
 * thread do proprio processo anda os soquetes a cada 5 ms. */
static WINAPI DWORD net_watcher(void* arg) {
  static volatile int tick;
  (void)arg;
  for (;;) {
    wnet_poll();
    k_futex_wait(&tick, 0, 5);
  }
  return 0;
}
static void watcher_start(void) {
  typedef HANDLE(WINAPI * ct_fn)(void*, size_t, void*, void*, DWORD, DWORD*);
  struct wnet* n = net_get();
  ct_fn ct;
  if (!n || n->watcher) return;
  n->watcher = 1;
  ct = (ct_fn)builtin_lookup("CreateThread");
  if (ct) ct(0, 0, (void*)net_watcher, 0, 0, 0);
}

/* ---------- WSA*Event: eventos comuns do Windows ---------- */
typedef HANDLE(WINAPI* cev_fn)(void*, BOOL, BOOL, const wchar16*);
typedef BOOL(WINAPI* h_fn)(HANDLE);
typedef DWORD(WINAPI* wmo_fn)(DWORD, const HANDLE*, BOOL, DWORD, BOOL);
static WINAPI HANDLE WSACreateEvent(void) {
  cev_fn f = (cev_fn)builtin_lookup("CreateEventW");
  return f ? f(0, 1, 0, 0) : 0; /* manual, nao sinalizado */
}
static WINAPI BOOL WSACloseEvent(HANDLE h) {
  h_fn f = (h_fn)builtin_lookup("CloseHandle");
  return f ? f(h) : 0;
}
static WINAPI BOOL WSASetEvent(HANDLE h) {
  h_fn f = (h_fn)builtin_lookup("SetEvent");
  return f ? f(h) : 0;
}
static WINAPI BOOL WSAResetEvent(HANDLE h) {
  h_fn f = (h_fn)builtin_lookup("ResetEvent");
  return f ? f(h) : 0;
}
static WINAPI DWORD WSAWaitForMultipleEvents(DWORD n, const HANDLE* hs, BOOL all, DWORD ms, BOOL alert) {
  wmo_fn f = (wmo_fn)builtin_lookup("WaitForMultipleObjectsEx");
  return f ? f(n, hs, all, ms, alert) : 0xFFFFFFFFu;
}
static WINAPI int WSAEventSelect(uintptr_t s, HANDLE ev, long mask) {
  NTR("WSAEventSelect", s);
  struct wsock* k = sock_of(s, 0);
  if (!k) return SOCKET_ERROR;
  if (wine_debug) wlogx("rede: WSAEventSelect (evento<<16|mascara) ", ((uint64_t)(uintptr_t)ev << 16) | (uint64_t)(mask & 0xFFFF));
  k->ev = mask ? ev : 0;
  k->mask = mask;
  k->nonblock = 1; /* como no Windows */
  k->rd_armed = 1;
  if (k->connected && !k->conn_seen) k->conn_seen = 1;
  if (k->connected) k->wr_armed = 1;
  if (mask) watcher_start();
  wsignal();
  return 0;
}
struct wsanet_events { /* WSANETWORKEVENTS: o long do Windows tem 4 bytes (44 no total) */
  int32_t events;
  int32_t err[10];
};
static WINAPI int WSAEnumNetworkEvents(uintptr_t s, HANDLE ev, struct wsanet_events* out) {
  struct wsock* k = sock_of(s, 0);
  int i;
  if (wine_debug) wlogx("rede: WSAEnumNetworkEvents chamado, soquete do programa ", (uint64_t)s);
  if (wine_debug && !k) wlog("rede: WSAEnumNetworkEvents: ", "soquete invalido");
  if (!k) return SOCKET_ERROR;
  if (!out) {
    wset_lasterr(WSAEFAULT);
    return SOCKET_ERROR;
  }
  wglock(net_lockw());
  out->events = (int32_t)k->fired;
  if (wine_debug && k->fired) wlogx("rede: WSAEnumNetworkEvents (soquete<<8|FD_*) ", ((uint64_t)k->k << 8) | (uint64_t)k->fired);
  for (i = 0; i < 10; i++) out->err[i] = k->err[i];
  k->fired = 0;
  wgunlock(net_lockw());
  if (ev) WSAResetEvent(ev);
  return 0;
}

/* ---------- select / WSAPoll ----------
 * O Claude Code (Bun) chama select pela wsock32. Estado de cada soquete pelo
 * k_sock_poll (1 ler, 2 escrever, 4 erro/fechado, 8 conectado). */
static int sock_ready(struct wsock* k, int* rd, int* wr, int* ex) {
  int st;
  *rd = *wr = *ex = 0;
  if (!k->k) return 0; /* ainda sem conexao */
  st = sk_poll(k->k);
  if (st & 8) k->connected = 1;
  if (st != k->last_st) {
    k->last_st = st;
    ntrace("rede# select ve estado (soquete<<32|bits) ", k, st);
  }
  *rd = (st & 1) || (k->connected && (st & 4));
  *wr = (st & 2) != 0; /* so com espaco na fila de envio */
  *ex = (st & 4) && !k->connected;
  return *rd || *wr || *ex;
}
struct ws_fdset {
  uint32_t count;
  uintptr_t fd[64]; /* SOCKET: 8 no x64 (alinhado), 4 no x86 */
};
struct ws_timeval {
  int32_t sec, usec;
};
static int fdset_scan(struct ws_fdset* in, struct ws_fdset* out, int which) {
  uint32_t i;
  int n = 0;
  if (!in) return 0;
  out->count = 0;
  for (i = 0; i < in->count && i < 64; i++) {
    struct wsock* k = sock_of((uintptr_t)in->fd[i], 0);
    int rd, wr, ex, hit;
    if (!k) continue;
    sock_ready(k, &rd, &wr, &ex);
    hit = which == 0 ? rd : which == 1 ? wr : ex;
    if (hit) {
      out->fd[out->count++] = in->fd[i];
      n++;
    }
  }
  return n;
}
static void fdset_put(struct ws_fdset* d, const struct ws_fdset* src) {
  uint32_t i;
  if (!d) return;
  for (i = 0; i < src->count && i < d->count; i++) d->fd[i] = src->fd[i];
  d->count = src->count < d->count ? src->count : d->count;
}
static WINAPI int ms_select(int nfds, struct ws_fdset* r, struct ws_fdset* w, struct ws_fdset* e,
                            const struct ws_timeval* tv) {
  NTR("select r/w/e", ((r ? r->count : 0) << 8) | ((w ? w->count : 0) << 4) | (e ? e->count : 0));
  uint64_t t0 = wnow_ms(), lim = tv ? (uint64_t)tv->sec * 1000u + (uint64_t)tv->usec / 1000u : ~0ull;
  struct ws_fdset outr, outw, oute;
  (void)nfds;
  for (;;) {
    int n;
    k_net_pump();
    n = fdset_scan(r, &outr, 0) + fdset_scan(w, &outw, 1) + fdset_scan(e, &oute, 2);
    if (n || wnow_ms() - t0 >= lim) {
      /* so o contador e as entradas que voltam: o fd_set de quem chama pode
       * ser menor que 64 (o Bun usa um pequeno no topo da pilha e a copia
       * inteira passava do fim dela) */
      fdset_put(r, &outr);
      fdset_put(w, &outw);
      fdset_put(e, &oute);
      return n;
    }
    poll_wait(5);
  }
}
static WINAPI void* ms_getservbyport(int port, const char* proto) {
  (void)port; (void)proto;
  wset_lasterr(11004); /* WSANO_DATA */
  return 0;
}
struct ws_pollfd {
  uintptr_t fd;
  int16_t events, revents;
};
static WINAPI int WSAPoll(struct ws_pollfd* fds, DWORD nfds, int timeout) {
  NTR("WSAPoll", nfds);
  uint64_t t0 = wnow_ms();
  for (;;) {
    DWORD i;
    int n = 0;
    k_net_pump();
    for (i = 0; i < nfds; i++) {
      struct wsock* k = sock_of((uintptr_t)fds[i].fd, 0);
      int rd, wr, ex;
      fds[i].revents = 0;
      if (!k) {
        fds[i].revents = 0x4; /* POLLNVAL */
        n++;
        continue;
      }
      sock_ready(k, &rd, &wr, &ex);
      if (rd && (fds[i].events & 0x300)) fds[i].revents |= (int16_t)(fds[i].events & 0x300);
      if (wr && (fds[i].events & 0x10)) fds[i].revents |= 0x10;
      if (ex) fds[i].revents |= 0x1; /* POLLERR */
      if (fds[i].revents) n++;
    }
    if (n || (timeout >= 0 && wnow_ms() - t0 >= (uint64_t)timeout)) return n;
    poll_wait(5);
  }
}

/* ---------- API ---------- */
static WINAPI int WSAStartup(uint16_t ver, uint8_t* data) {
  /* wVersion = a pedida, se nao passa de 2.2 (como no Windows): a ENet do
   * AssaultCube pede 1.1 e recusa outra */
  int maj = ver & 0xFF, min = ver >> 8;
  if (maj > 2 || (maj == 2 && min > 2)) maj = min = 2;
  if (data) {
    memset(data, 0, sizeof(void*) == 8 ? 408 : 400); /* WSADATA */
    data[0] = (uint8_t)maj;
    data[1] = (uint8_t)min;
    data[2] = 2;
    data[3] = 2;
    strcpy((char*)data + 4, "SODOS Winsock");
  }
  net_get();
  return 0;
}
static WINAPI int WSACleanup(void) { return 0; }
static WINAPI int WSAGetLastError(void) { return (int)wget_lasterr(); }
static WINAPI void WSASetLastError(int e) { wset_lasterr((DWORD)e); }

static uintptr_t new_socket(int af, int type) {
  struct wnet* n = net_get();
  struct wobj* o;
  struct wsock* s;
  HANDLE h;
  /* UDP de IPv4: o kernel nao tem, mas o soquete pode existir. O .NET
   * Framework (Socket.InitializeSockets) cria um UDP de cada familia so para
   * saber se ela existe; recusado, OSSupportsIPv4 dava false, o ServicePoint
   * nao criava o soquete IPv4 e todo HttpWebRequest falhava com "Unable to
   * connect to the remote server" + NullReferenceException (ZLauncher,
   * 18/12/2026). connect e listen dele recusam; send/recv dao WSAENOTCONN. */
  int dgram = af == 2 && type == 2 /* SOCK_DGRAM */;
  if (af != 2 /* AF_INET */ || (type != 1 /* SOCK_STREAM */ && !dgram)) {
    if (wine_debug) wlogx("rede: soquete recusado (af<<8|tipo) ", (uint64_t)((af << 8) | type));
    wset_lasterr(WSAEAFNOSUPPORT);
    return (uintptr_t)-1;
  }
  o = wobj_new(OBJ_SOCKET);
  s = (struct wsock*)wzalloc(sizeof(*s));
  if (!o || !s || !n) {
    wset_lasterr(WSAENOBUFS);
    return (uintptr_t)-1;
  }
  o->p2 = s;
  s->obj = o;
  s->dgram = dgram;
  if (dgram && wine_debug) wlog("rede: soquete UDP (sem rede: so existe)", 0);
  h = wh_new(o);
  wglock(net_lockw());
  s->next = n->socks;
  n->socks = s;
  wgunlock(net_lockw());
  return (uintptr_t)h;
}
static WINAPI uintptr_t WSASocketW(int af, int type, int proto, void* info, DWORD g, DWORD fl) {
  (void)proto; (void)info; (void)g; (void)fl;
  return new_socket(af, type);
}
/* WSASocketA: o protocolo info (ANSI) nao e usado; o wget e o nc do
 * busybox-w32 criam o socket por aqui */
static WINAPI uintptr_t WSASocketA(int af, int type, int proto, void* info, DWORD g, DWORD fl) {
  return WSASocketW(af, type, proto, info, g, fl);
}
static WINAPI uintptr_t ms_socket(int af, int type, int proto) {
  (void)proto;
  return new_socket(af, type);
}
/* \Device\Afd\Mio (NtCreateFile, fill.c): o mio do Rust (tokio, reqwest) abre o
 * AFD direto e faz dele o auxiliar do IOCTL_AFD_POLL, o papel do soquete extra
 * do Bun. Aqui vira um soquete TCP sem conexao, que so leva a porta de
 * conclusao e os pedidos. O atualizador do Discord dava "Failed to open
 * \Device\Afd\Mio" em todo HTTPS (16/12/2026). */
HANDLE wafd_open(void) {
  uintptr_t h = new_socket(2, 1);
  return h == (uintptr_t)-1 ? 0 : (HANDLE)h;
}

void wsock_close(struct wobj* o) {
  struct wnet* n = (struct wnet*)wp()->net;
  struct wsock* s = (struct wsock*)o->p2;
  struct wsock** pp;
  if (!s) return;
  wglock(net_lockw());
  if (n)
    for (pp = &n->socks; *pp; pp = &(*pp)->next)
      if (*pp == s) {
        *pp = s->next;
        break;
      }
  if (n) afd_sock_gone(n, s);
  wgunlock(net_lockw());
  /* operacoes pendentes terminam canceladas */
  if (s->c_ov) complete(s, s->c_ov, ST_CANCELLED, 0);
  if (s->r_ov) complete(s, s->r_ov, ST_CANCELLED, 0);
  send_cancel(s, 0, 0);
  accept_cancel(s, 0);
  if (s->k && wine_debug) {
    wlogx("rede: fechado soquete ", (uint64_t)s->k);
    wlogx("  bytes enviados ", s->tx);
    wlogx("  bytes recebidos ", s->rx);
  }
  if (s->k) sk_close(s->k);
  k_free(s);
  o->p2 = 0;
}
static WINAPI int closesocket(uintptr_t s) {
  if (!wh_get((HANDLE)s, OBJ_SOCKET)) {
    wset_lasterr(WSAENOTSOCK);
    return SOCKET_ERROR;
  }
  wh_close((HANDLE)s);
  return 0;
}
static WINAPI int ms_shutdown(uintptr_t s, int how) {
  struct wsock* k = sock_of(s, 0);
  if (!k) return SOCKET_ERROR;
  /* SD_SEND / SD_BOTH no TCP local: o outro lado ve o fim (recv = 0) */
  if (k->k && lb_is(k->k) && (how == 1 || how == 2)) lb_shutdown_send(k->k);
  return 0;
}
static WINAPI int ms_bind(uintptr_t s, const void* addr, int len) {
  struct wsock* k = sock_of(s, 0);
  if (!k) return SOCKET_ERROR;
  if (addr && len >= 4) {
    const struct sockaddr_in4* a = (const struct sockaddr_in4*)addr;
    k->lport = (a->port >> 8) | ((a->port & 0xFF) << 8);
  }
  return 0;
}
static WINAPI int ms_setsockopt(uintptr_t s, int lvl, int opt, const char* v, int len) {
  NTR("ms_setsockopt", s);
  (void)lvl; (void)opt; (void)v; (void)len;
  return sock_of(s, 0) ? 0 : SOCKET_ERROR;
}
static WINAPI int ms_getsockopt(uintptr_t s, int lvl, int opt, char* v, int* len) {
  NTR("ms_getsockopt", s);
  struct wsock* k = sock_of(s, 0);
  if (!k) return SOCKET_ERROR;
  if (lvl == 0xFFFF && (opt == 0x2005 || opt == 0x2004)) {
    /* SO_PROTOCOL_INFOW/A: TCP em IPv4. O ProviderId fica zerado: a libuv so usa
     * o AFD com os provedores que conhece e segue no caminho lento de sempre. */
    uint8_t* e = (uint8_t*)v;
    int need = opt == 0x2005 ? 628 : 372;
    if (!v || !len || *len < need) {
      wset_lasterr(WSAEFAULT);
      return SOCKET_ERROR;
    }
    memset(e, 0, (size_t)need);
    *(DWORD*)(e + 0) = 0x20066u;
    *(DWORD*)(e + 16) = 8;
    *(DWORD*)(e + 36) = 1001;
    *(int*)(e + 40) = 1;
    *(int*)(e + 72) = 2;
    *(int*)(e + 76) = 2;  /* AF_INET */
    *(int*)(e + 80) = 16;
    *(int*)(e + 84) = 16;
    *(int*)(e + 88) = 1;  /* SOCK_STREAM */
    *(int*)(e + 92) = 6;  /* IPPROTO_TCP */
    *len = need;
    return 0;
  }
  if (v && len && *len >= 4) {
    *(int*)v = 0;
    if (opt == 0x1007 /* SO_ERROR */ && k->failed) *(int*)v = WSAECONNREFUSED;
    if (opt == 0x1008 /* SO_TYPE */) *(int*)v = k->dgram ? 2 : 1;
    *len = 4;
  }
  return 0;
}
static WINAPI int ioctlsocket(uintptr_t s, long cmd, DWORD* arg) {
  NTR("ioctlsocket", s);
  struct wsock* k = sock_of(s, 0);
  if (!k) return SOCKET_ERROR;
  if ((DWORD)cmd == 0x8004667Eu) k->nonblock = arg && *arg; /* FIONBIO */
  if ((DWORD)cmd == 0x4004667Fu && arg) {                     /* FIONREAD: quanto da para ler */
    static char peekbuf[16384];
    int n = k->k ? sk_recv(k->k, peekbuf, (int)sizeof(peekbuf), 1) : 0;
    *arg = n > 0 ? (DWORD)n : 0;
  }
  return 0;
}

static int start_connect(struct wsock* k, const struct sockaddr_in4* a) {
  unsigned ip = ((unsigned)a->addr[0] << 24) | ((unsigned)a->addr[1] << 16) | ((unsigned)a->addr[2] << 8) |
                a->addr[3];
  int port = (a->port >> 8) | ((a->port & 0xFF) << 8);
  int h;
  if (k->dgram) { /* UDP so existe (new_socket): nao ha para onde mandar */
    wset_lasterr(WSAENETUNREACH);
    return 0;
  }
  if (a->family != 2) {
    wset_lasterr(WSAEAFNOSUPPORT);
    return 0;
  }
  if (ip == 0x7F000001u || ip == 0) {
    int lk = lb_connect(port);
    if (lk) {
      k->k = lk;
      k->connected = 1;
      return 1;
    }
  }
  h = k_sock_connect(ip, port);
  if (wine_debug) wlogx("rede: conectar (ip<<16|porta) ", ((uint64_t)ip << 16) | (unsigned)port);
  if (h <= 0) {
    if (wine_debug) wlogx("rede: k_sock_connect falhou ", (uint64_t)(int64_t)h);
    wset_lasterr(WSAENOBUFS);
    return 0;
  }
  k->k = h;
  return 1;
}

static WINAPI BOOL ConnectEx(uintptr_t s, const struct sockaddr_in4* addr, int len, void* sbuf, DWORD slen,
                             DWORD* sent, struct overlapped* ov) {
  NTR("ConnectEx", s);
  struct wsock* k = sock_of(s, 0);
  (void)len; (void)sbuf; (void)slen;
  if (!k) return 0;
  if (sent) *sent = 0;
  if (!start_connect(k, addr)) return 0;
  ov->internal = 0x103; /* STATUS_PENDING */
  if (ov->event) watcher_start();
  k->c_ov = ov;
  wsignal(); /* quem espera na porta passa a vigiar a rede */
  wset_lasterr(ERROR_IO_PENDING);
  return 0;
}
static WINAPI int ms_connect(uintptr_t s, const struct sockaddr_in4* addr, int len) {
  NTR("ms_connect", s);
  struct wsock* k = sock_of(s, 0);
  uint64_t t0 = wnow_ms();
  (void)len;
  if (!k) return SOCKET_ERROR;
  if (!start_connect(k, addr)) return SOCKET_ERROR;
  if (k->nonblock) {
    wset_lasterr(WSAEWOULDBLOCK);
    return SOCKET_ERROR;
  }
  for (;;) {
    int st;
    poll_wait(2);
    st = sk_poll(k->k);
    if (st & 8) {
      k->connected = 1;
      return 0;
    }
    if ((st & 4) || wnow_ms() - t0 > 30000) {
      k->failed = 1;
      wset_lasterr((st & 4) ? WSAECONNREFUSED : WSAETIMEDOUT);
      return SOCKET_ERROR;
    }
  }
}

/* WSAConnect: o Socket.Connect sincrono do .NET Framework chama este. Faltava,
 * o stub devolvia 0 sem conectar e o primeiro envio dava WSAENOTCONN ("Unable
 * to write data to the transport connection: 10057", ZLauncher 18/12/2026).
 * Sem dados de conexao nem QoS: so o connect. */
static WINAPI int WSAConnect(uintptr_t s, const struct sockaddr_in4* addr, int len, void* caller, void* callee,
                             void* sqos, void* gqos) {
  (void)caller; (void)gqos;
  if (callee) memset(callee, 0, sizeof(uint32_t)); /* WSABUF.len = 0: nada do outro lado */
  (void)sqos;
  return ms_connect(s, addr, len);
}
static WINAPI int WSARecv(uintptr_t s, struct wsabuf* bufs, DWORD nb, DWORD* got, DWORD* flags,
                          struct overlapped* ov, void* fn) {
  NTR("WSARecv", s);
  struct wsock* k = sock_of(s, 0);
  int n;
  (void)fn;
  if (!k) return SOCKET_ERROR;
  if (got) *got = 0;
  if (flags) *flags = 0;
  if (!nb || !k->k) {
    wset_lasterr(WSAENOTCONN);
    return SOCKET_ERROR;
  }
  k->rd_armed = 1; /* FD_READ volta a valer depois de cada recv */
  for (;;) {
    n = bufs[0].len ? sk_recv(k->k, bufs[0].buf, (int)bufs[0].len, 0) : 0;
    count_io(k, 1, n);
    if (!ov) ntrace(n >= 0 ? "rede# recv leu (soquete<<32|n) " : (k->nonblock ? "rede# recv vazio, nao bloqueia (soquete<<32|erro) " : "rede# recv vazio, BLOQUEIA (soquete<<32|erro) "), k, n);
    if (n >= 0) {
      if (got) *got = (DWORD)n;
      if (ov) {
        ov->internal = 0;
        ov->internal_high = (uintptr_t)n;
        if (!k->skip_ok) complete(k, ov, 0, (uint32_t)n);
      }
      return 0;
    }
    if (n == -2) {
      wset_lasterr(WSAECONNRESET);
      return SOCKET_ERROR;
    }
    if (ov) {
      if (ov->event) watcher_start();
      ov->internal = 0x103;
      k->r_buf = bufs[0].buf;
      k->r_len = bufs[0].len;
      k->r_ov = ov;
      wsignal();
      wset_lasterr(ERROR_IO_PENDING);
      return SOCKET_ERROR;
    }
    if (k->nonblock) {
      wset_lasterr(WSAEWOULDBLOCK);
      return SOCKET_ERROR;
    }
    poll_wait(2);
  }
}
static WINAPI int WSASend(uintptr_t s, struct wsabuf* bufs, DWORD nb, DWORD* sent, DWORD flags,
                          struct overlapped* ov, void* fn) {
  NTR("WSASend", s);
  struct wsock* k = sock_of(s, 0);
  uint32_t i = 0, off = 0, total = 0;
  int r;
  (void)fn;
  (void)flags;
  if (!k) return SOCKET_ERROR;
  if (sent) *sent = 0;
  if (!nb || !k->k) {
    wset_lasterr(WSAENOTCONN);
    return SOCKET_ERROR;
  }
  if (ov) { /* so termina com tudo entregue, na ordem dos pedidos */
    struct wsend* w;
    wglock(net_lockw());
    r = k->sq ? 0 : send_some(k, bufs, nb, &i, &off, &total);
    if (r > 0) {
      if (sent) *sent = total;
      ov->internal = 0;
      ov->internal_high = total;
      if (!k->skip_ok) complete(k, ov, 0, total);
      wgunlock(net_lockw());
      return 0;
    }
    if (r < 0) {
      wgunlock(net_lockw());
      wset_lasterr(WSAECONNRESET);
      return SOCKET_ERROR;
    }
    w = (struct wsend*)wzalloc(sizeof(*w) + (size_t)nb * sizeof(struct wsabuf));
    if (!w) {
      wgunlock(net_lockw());
      wset_lasterr(WSAENOBUFS);
      return SOCKET_ERROR;
    }
    w->ov = ov;
    w->nb = nb;
    w->i = i;
    w->off = off;
    w->total = total;
    memcpy(w->b, bufs, (size_t)nb * sizeof(struct wsabuf)); /* a lista pode sumir na volta; os dados nao */
    ov->internal = 0x103; /* STATUS_PENDING */
    {
      struct wsend** pp = &k->sq;
      while (*pp) pp = &(*pp)->next;
      *pp = w;
    }
    wgunlock(net_lockw());
    if (ov->event) watcher_start();
    wsignal();
    wset_lasterr(ERROR_IO_PENDING);
    return SOCKET_ERROR;
  }
  for (;;) {
    r = k->sq ? 0 : send_some(k, bufs, nb, &i, &off, &total);
    ntrace(total ? "rede# send aceitou (soquete<<32|n) " : "rede# send cheio (soquete<<32|pedido) ", k, total ? (int64_t)total : (int64_t)bufs[0].len);
    if (r > 0 || (!r && total && k->nonblock)) { /* tudo, ou o que coube sem bloquear */
      if (sent) *sent = total;
      return 0;
    }
    if (r < 0) {
      if (total) { /* parte foi: o proximo envio ve o erro */
        if (sent) *sent = total;
        return 0;
      }
      wset_lasterr(WSAECONNRESET);
      return SOCKET_ERROR;
    }
    if (k->nonblock) {
      if (wine_debug >= 2) wlogx("rede: send sem espaco (WOULDBLOCK), soquete ", (uint64_t)k->k);
      k->wr_armed = 1; /* FD_WRITE de novo quando houver espaco */
      wset_lasterr(WSAEWOULDBLOCK);
      return SOCKET_ERROR;
    }
    poll_wait(2);
  }
}
static WINAPI int ms_recv(uintptr_t s, char* buf, int len, int flags) {
  NTR("ms_recv", s);
  struct wsabuf b;
  DWORD got = 0, fl = 0;
  if (flags & 2) {
    /* MSG_PEEK: olha sem tirar do fluxo. O Chromium testa assim se uma
     * conexao ociosa ainda vale (recv de 1 byte com MSG_PEEK); antes o byte
     * era consumido e o registro TLS seguinte chegava quebrado: a conexao
     * caia e o claude.ai abria uma nova a cada recurso ("Couldn't finish
     * loading", erro de conexao no login). */
    struct wsock* k = sock_of(s, 0);
    int n;
    if (!k) return SOCKET_ERROR;
    if (!k->k || len <= 0) {
      wset_lasterr(WSAENOTCONN);
      return SOCKET_ERROR;
    }
    for (;;) {
      n = sk_recv(k->k, buf, len, 1);
      if (n >= 0) return n;
      if (n == -2) {
        wset_lasterr(WSAECONNRESET);
        return SOCKET_ERROR;
      }
      if (k->nonblock) {
        wset_lasterr(WSAEWOULDBLOCK);
        return SOCKET_ERROR;
      }
      poll_wait(2);
    }
  }
  b.len = (uint32_t)len;
  b.buf = buf;
  return WSARecv(s, &b, 1, &got, &fl, 0, 0) == 0 ? (int)got : SOCKET_ERROR;
}
static WINAPI int ms_send(uintptr_t s, const char* buf, int len, int flags) {
  NTR("ms_send", s);
  struct wsabuf b;
  DWORD sent = 0;
  b.len = (uint32_t)len;
  b.buf = (char*)buf;
  return WSASend(s, &b, 1, &sent, (DWORD)flags, 0, 0) == 0 ? (int)sent : SOCKET_ERROR;
}

/* ReadFile/WriteFile num soquete (file.c) */
int wsock_read(struct wobj* o, void* buf, DWORD n, DWORD* done, void* ov) {
  struct wsabuf b;
  DWORD fl = 0;
  uintptr_t h = 0;
  int i;
  for (i = 1; i < WHANDLE_MAX; i++)
    if (wp()->handles[i] == o) h = 0x200u + (unsigned)i * 4u;
  b.len = n;
  b.buf = (char*)buf;
  return WSARecv(h, &b, 1, done, &fl, (struct overlapped*)ov, 0) == 0;
}
int wsock_write(struct wobj* o, const void* buf, DWORD n, DWORD* done, void* ov) {
  struct wsabuf b;
  uintptr_t h = 0;
  int i;
  for (i = 1; i < WHANDLE_MAX; i++)
    if (wp()->handles[i] == o) h = 0x200u + (unsigned)i * 4u;
  b.len = n;
  b.buf = (char*)buf;
  return WSASend(h, &b, 1, done, 0, (struct overlapped*)ov, 0) == 0;
}

static WINAPI BOOL WSAGetOverlappedResult(uintptr_t s, struct overlapped* ov, DWORD* bytes, BOOL wait, DWORD* flags) {
  (void)s;
  (void)wait;
  if (flags) *flags = 0;
  if (ov->internal == 0x103) {
    wset_lasterr(996); /* WSA_IO_INCOMPLETE */
    return 0;
  }
  if (bytes) *bytes = (DWORD)ov->internal_high;
  if (ov->internal) {
    wset_lasterr(st_to_wsa(ov->internal));
    return 0;
  }
  return 1;
}
static WINAPI BOOL GetOverlappedResult(HANDLE h, struct overlapped* ov, DWORD* bytes, BOOL wait) {
  return WSAGetOverlappedResult((uintptr_t)h, ov, bytes, wait, 0);
}
static WINAPI BOOL CancelIoEx(HANDLE h, struct overlapped* ov) {
  struct wobj* o = wh_get(h, OBJ_SOCKET);
  {
    struct wobj* fo = wh_get(h, OBJ_FILE);
    if (fo && fo->watch_ov && (!ov || fo->watch_ov == (void*)ov) && wdir_watch_cancel(fo)) return 1;
  }
  {
    struct wobj* po = wh_get(h, OBJ_PIPE);
    if (po) {
      if (wpipe_cancel(po, ov)) return 1;
      wset_lasterr(1168); /* ERROR_NOT_FOUND */
      return 0;
    }
  }
  struct wsock* k = o ? (struct wsock*)o->p2 : 0;
  int n = 0;
  if (!k) {
    wset_lasterr(1168); /* ERROR_NOT_FOUND */
    return 0;
  }
  wglock(net_lockw());
  if (k->c_ov && (!ov || k->c_ov == ov)) {
    struct overlapped* v = k->c_ov;
    k->c_ov = 0;
    complete(k, v, ST_CANCELLED, 0);
    n++;
  }
  if (k->r_ov && (!ov || k->r_ov == ov)) {
    struct overlapped* v = k->r_ov;
    k->r_ov = 0;
    complete(k, v, ST_CANCELLED, 0);
    n++;
  }
  send_cancel(k, ov, &n);
  n += accept_cancel(k, ov);
  wgunlock(net_lockw());
  if (!n) {
    wset_lasterr(1168);
    return 0;
  }
  return 1;
}
static WINAPI BOOL CancelIo(HANDLE h) { return CancelIoEx(h, 0); }
static WINAPI BOOL SetFileCompletionNotificationModes(HANDLE h, uint8_t flags) {
  struct wobj* o = wh_get(h, OBJ_SOCKET);
  if (o && o->p2) ((struct wsock*)o->p2)->skip_ok = flags & 1;
  o = wh_get(h, OBJ_PIPE);
  if (o) { /* pipe: concluido na hora nao vai para a porta (o Mojo usa) */
    o->skip_ok = flags & 1;
    if (wine_debug >= 2) wlogx("pipe: SetFileCompletionNotificationModes ", flags);
  }
  o = wh_get(h, OBJ_FILE);
  if (o) o->skip_ok = flags & 1; /* NtReadFile/NtWriteFile (fill.c) */
  return 1;
}

static void put_addr(struct sockaddr_in4* a, unsigned ip, int port) {
  memset(a, 0, sizeof(*a));
  a->family = 2;
  a->port = (uint16_t)(((port & 0xFF) << 8) | ((port >> 8) & 0xFF));
  a->addr[0] = (uint8_t)(ip >> 24);
  a->addr[1] = (uint8_t)(ip >> 16);
  a->addr[2] = (uint8_t)(ip >> 8);
  a->addr[3] = (uint8_t)ip;
}
static int name_of(uintptr_t s, struct sockaddr_in4* a, int* len, int peer) {
  struct wsock* k = sock_of(s, 0);
  unsigned lip = 0, rip = 0;
  int lport = 0, rport = 0;
  if (!k) return SOCKET_ERROR;
  if (!len || *len < 16) {
    wset_lasterr(WSAEFAULT);
    return SOCKET_ERROR;
  }
  if (k->k && lb_is(k->k)) {
    lb_info(k->k, &lport, &rport);
    lip = rip = 0x7F000001u;
  } else if (k->k) k_sock_info(k->k, &lip, &lport, &rip, &rport);
  else if (!peer && k->lport) lport = k->lport;
  if (!k->k && peer) {
    wset_lasterr(WSAENOTCONN);
    return SOCKET_ERROR;
  }
  put_addr(a, peer ? rip : lip, peer ? rport : lport);
  *len = 16;
  return 0;
}
static WINAPI int getsockname(uintptr_t s, struct sockaddr_in4* a, int* len) { return name_of(s, a, len, 0); }
static WINAPI int getpeername(uintptr_t s, struct sockaddr_in4* a, int* len) { return name_of(s, a, len, 1); }

static WINAPI int ms_listen(uintptr_t s, int backlog) {
  struct wsock* k = sock_of(s, 0);
  int port, lk;
  (void)backlog;
  if (!k) return SOCKET_ERROR;
  if (k->dgram) {
    wset_lasterr(10045); /* WSAEOPNOTSUPP: UDP nao escuta */
    return SOCKET_ERROR;
  }
  if (k->listening) return 0;
  port = k->lport;
  lk = lb_listen(&port);
  if (lk == -1) {
    wset_lasterr(10048); /* WSAEADDRINUSE */
    return SOCKET_ERROR;
  }
  if (!lk) {
    wset_lasterr(WSAENOBUFS);
    return SOCKET_ERROR;
  }
  k->k = lk;
  k->lport = port;
  k->listening = 1;
  k->rd_armed = 1;
  wlogx("rede local: escutando na porta ", (uint64_t)port);
  return 0;
}
static WINAPI uintptr_t ms_accept(uintptr_t s, struct sockaddr_in4* a, int* len) {
  struct wsock* k = sock_of(s, 0);
  if (!k) return (uintptr_t)-1;
  if (!k->listening) {
    wset_lasterr(WSAEINVAL);
    return (uintptr_t)-1;
  }
  for (;;) {
    int ck = lb_accept(k->k);
    if (ck) {
      uintptr_t h = new_socket(2, 1);
      struct wsock* n = h != (uintptr_t)-1 ? sock_of(h, 0) : 0;
      if (!n) {
        lb_close(ck);
        return (uintptr_t)-1;
      }
      n->k = ck;
      n->connected = 1;
      if (a && len && *len >= 16) {
        int lp, rp;
        lb_info(ck, &lp, &rp);
        put_addr(a, 0x7F000001u, rp);
        *len = 16;
      }
      k->rd_armed = 1; /* FD_ACCEPT de novo */
      if (wine_debug) wlogx("rede local: conexao aceita na porta ", (uint64_t)k->lport);
      return h;
    }
    if (k->nonblock) {
      wset_lasterr(WSAEWOULDBLOCK);
      return (uintptr_t)-1;
    }
    poll_wait(5);
  }
}
static WINAPI uintptr_t WSAAccept(uintptr_t s, struct sockaddr_in4* a, int* len, void* cond, uintptr_t data) {
  (void)cond;
  (void)data;
  return ms_accept(s, a, len);
}
/* FD_ISSET */
static WINAPI int ms_WSAFDIsSet(uintptr_t fd, const struct ws_fdset* set) {
  uint32_t i;
  if (!set) return 0;
  for (i = 0; i < set->count && i < 64; i++)
    if (set->fd[i] == fd) return 1;
  return 0;
}
static WINAPI void* ms_getservbyname(const char* name, const char* proto) {
  (void)name; (void)proto;
  wset_lasterr(11004); /* WSANO_DATA: quem chama usa a porta padrao */
  return 0;
}
static WINAPI BOOL AcceptEx_stub(void) {
  wset_lasterr(WSAEOPNOTSUPP);
  return 0;
}
/* AcceptEx: a libuv (Node, Electron) so aceita conexoes por aqui. So o TCP
 * local; a conexao chega pelo wnet_poll. Os dados iniciais (rlen) nao sao
 * esperados: o pedido termina com 0 bytes e o programa le depois. */
static WINAPI BOOL AcceptEx(uintptr_t ls, uintptr_t as, void* buf, DWORD rlen, DWORD llen, DWORD alen, DWORD* got,
                            struct overlapped* ov) {
  struct wsock* k = sock_of(ls, 0);
  struct wsock* n = k ? sock_of(as, 0) : 0;
  struct waccept *a, **pp;
  (void)alen;
  if (!k || !n) return 0;
  if (!k->listening || !ov) {
    wset_lasterr(WSAEINVAL);
    return 0;
  }
  a = (struct waccept*)wzalloc(sizeof(*a));
  if (!a) {
    wset_lasterr(WSAENOBUFS);
    return 0;
  }
  if (got) *got = 0;
  a->ov = ov;
  a->s = as;
  a->buf = (uint8_t*)buf;
  a->rlen = rlen;
  a->llen = llen;
  ov->internal = 0x103; /* STATUS_PENDING */
  wglock(net_lockw());
  for (pp = &k->aq; *pp; pp = &(*pp)->next) {
  }
  *pp = a;
  wgunlock(net_lockw());
  if ((uintptr_t)ov->event & ~(uintptr_t)1) watcher_start();
  wsignal(); /* quem espera na porta passa a vigiar a rede */
  wset_lasterr(ERROR_IO_PENDING);
  return 0;
}
static WINAPI void GetAcceptExSockaddrs(void* buf, DWORD rlen, DWORD llen, DWORD alen, void** local, int* lsz,
                                        void** remote, int* rsz) {
  (void)alen;
  if (local) *local = (uint8_t*)buf + rlen;
  if (remote) *remote = (uint8_t*)buf + rlen + llen;
  if (lsz) *lsz = 16;
  if (rsz) *rsz = 16;
}
static WINAPI int WSAIoctl(uintptr_t s, DWORD code, const DWORD* in, DWORD inlen, void* out, DWORD outlen,
                           DWORD* ret, void* ov, void* fn) {
  NTR("WSAIoctl", s);
  (void)ov; (void)fn;
  /* tamanho do ponteiro da plataforma: o .NET de 32 bits passa outlen 4 e
   * ficava sem ConnectEx (TcpClient: SocketException 10045) */
  if (code == 0xC8000006u && in && out && outlen >= sizeof(void*)) { /* SIO_GET_EXTENSION_FUNCTION_POINTER */
    *(void**)out = in[0] == 0x25A207B9u   ? (void*)ConnectEx
                   : in[0] == 0xB5367DF1u ? (void*)AcceptEx
                   : in[0] == 0xB5367DF2u ? (void*)GetAcceptExSockaddrs
                                          : (void*)AcceptEx_stub;
    if (ret) *ret = sizeof(void*);
    return 0;
  }
  if (ret) *ret = 0;
  if (code == 0x98000004u) return 0; /* SIO_KEEPALIVE_VALS */
  /* FIONBIO / FIONREAD pelo WSAIoctl (o Bun usa assim): sem isto o soquete
   * ficava bloqueante e o recv sem dados parava o laco de eventos do Claude
   * Code para sempre (processo vivo, sem resposta) */
  if (code == 0x8004667Eu && in && inlen >= 4) {
    DWORD v = in[0];
    return ioctlsocket(s, (long)code, &v);
  }
  if (code == 0x4004667Fu && out && outlen >= 4) {
    int r = ioctlsocket(s, (long)code, (DWORD*)out);
    if (ret) *ret = 4;
    return r;
  }
  /* SIO_BASE_HANDLE e SIO_BSP_HANDLE(_SELECT, _POLL): o proprio (sem LSP) */
  if ((code == 0x48000022u || (code >= 0x4800001Bu && code <= 0x4800001Du)) && out && outlen >= sizeof(uintptr_t)) {
    *(uintptr_t*)out = s;
    if (ret) *ret = sizeof(uintptr_t);
    return 0;
  }
  /* SIO_ADDRESS_LIST_CHANGE e SIO_ROUTING_INTERFACE_CHANGE: avisam quando o
   * endereco ou a rota mudam, o que no SODOS nao acontece. Fica pendente para
   * sempre, como no Windows sem troca. O NetworkChange do .NET Framework pede
   * o primeiro no soquete UDP nao bloqueante e so aceita WSAEWOULDBLOCK; com
   * 10045 o inicializador estatico caia ("Startup failed: The type initializer
   * ... threw an exception", ZLauncher 18/12/2026). */
  if (code == 0x28000017u || code == 0x28000015u) {
    struct wsock* k = sock_of(s, 0);
    if (!k) return SOCKET_ERROR;
    if (ov) {
      ((struct overlapped*)ov)->internal = 0x103; /* STATUS_PENDING */
      wset_lasterr(ERROR_IO_PENDING);
    } else {
      /* bloqueante esperaria para sempre: devolve como nao bloqueante */
      wset_lasterr(WSAEWOULDBLOCK);
    }
    return SOCKET_ERROR;
  }
  if (wine_debug) wlogx("WSAIoctl sem suporte, codigo ", code);
  wset_lasterr(WSAEOPNOTSUPP);
  return SOCKET_ERROR;
}
/* WSAPROTOCOL_INFOA/W: 116 bytes de campos + szProtocol (256 CHAR ou WCHAR).
 * So TCP e UDP em IPv4, como o SODOS atende. O fbclient.dll (FlameRobin)
 * chama o A ao conectar; sem ele o processo saia com 0xC0000139. */
static int enum_protocols(const int* protos, uint8_t* buf, DWORD* len, int wide) {
  static const struct {
    int type, proto;
    DWORD flags, msg, id;
    const char* name;
  } pt[] = {{1, 6, 0x20066u, 0, 1001, "MSAFD Tcpip [TCP/IP]"}, {2, 17, 0x20609u, 65527u, 1002, "MSAFD Tcpip [UDP/IP]"}};
  int size = wide ? 116 + 512 : 116 + 256;
  int i, k, n = 0, pick[2];
  for (i = 0; i < 2; i++) {
    int ok = !protos;
    for (k = 0; protos && protos[k]; k++)
      if (protos[k] == pt[i].proto) ok = 1;
    if (ok) pick[n++] = i;
  }
  if (!len) {
    wset_lasterr(WSAEFAULT);
    return SOCKET_ERROR;
  }
  if (!buf || *len < (DWORD)(n * size)) {
    *len = (DWORD)(n * size);
    wset_lasterr(WSAENOBUFS);
    return SOCKET_ERROR;
  }
  memset(buf, 0, (size_t)(n * size));
  for (k = 0; k < n; k++) {
    uint8_t* e = buf + k * size;
    const char* s = pt[pick[k]].name;
    *(DWORD*)(e + 0) = pt[pick[k]].flags;
    *(DWORD*)(e + 16) = 8;                  /* PFL_MATCHES_PROTOCOL_ZERO */
    *(DWORD*)(e + 36) = pt[pick[k]].id;     /* dwCatalogEntryId */
    *(int*)(e + 40) = 1;                    /* ProtocolChain.ChainLen = BASE_PROTOCOL */
    *(int*)(e + 72) = 2;                    /* iVersion */
    *(int*)(e + 76) = 2;                    /* AF_INET */
    *(int*)(e + 80) = 16;                   /* iMaxSockAddr */
    *(int*)(e + 84) = 16;                   /* iMinSockAddr */
    *(int*)(e + 88) = pt[pick[k]].type;     /* iSocketType */
    *(int*)(e + 92) = pt[pick[k]].proto;    /* iProtocol */
    *(DWORD*)(e + 108) = pt[pick[k]].msg;   /* dwMessageSize */
    for (i = 0; s[i]; i++) {
      if (wide) ((wchar16*)(e + 116))[i] = (wchar16)s[i];
      else e[116 + i] = (uint8_t)s[i];
    }
  }
  return n;
}
static WINAPI int WSAEnumProtocolsW(int* protos, void* buf, DWORD* len) {
  return enum_protocols(protos, (uint8_t*)buf, len, 1);
}
static WINAPI int WSAEnumProtocolsA(int* protos, void* buf, DWORD* len) {
  return enum_protocols(protos, (uint8_t*)buf, len, 0);
}

/* ---------- nomes ---------- */
struct addrinfow {
  int flags, family, socktype, protocol;
  size_t addrlen;
  wchar16* canonname;
  struct sockaddr_in4* addr;
  struct addrinfow* next;
};

static int parse_ip(const char* s, unsigned* ip) {
  unsigned v = 0, part = 0;
  int dots = 0, digits = 0;
  for (; *s; s++) {
    if (*s >= '0' && *s <= '9') {
      part = part * 10 + (unsigned)(*s - '0');
      if (part > 255) return 0;
      digits++;
    } else if (*s == '.' && digits) {
      v = (v << 8) | part;
      part = 0;
      digits = 0;
      dots++;
    } else {
      return 0;
    }
  }
  if (dots != 3 || !digits) return 0;
  *ip = (v << 8) | part;
  return 1;
}

static char* ip_text(uint32_t net, char* out) { /* endereco em ordem de rede */
  const uint8_t* b = (const uint8_t*)&net;
  int i, o = 0;
  for (i = 0; i < 4; i++) {
    unsigned v = b[i];
    if (v >= 100) out[o++] = (char)('0' + v / 100);
    if (v >= 10) out[o++] = (char)('0' + v / 10 % 10);
    out[o++] = (char)('0' + v % 10);
    if (i < 3) out[o++] = '.';
  }
  out[o] = 0;
  return out;
}
static WINAPI int GetAddrInfoW(const wchar16* node, const wchar16* service, const struct addrinfow* hints,
                               struct addrinfow** res) {
  char host[256];
  unsigned ip = 0;
  int port = 0, n;
  struct addrinfow* ai;
  *res = 0;
  if (hints && hints->family == 23) return 11004; /* AF_INET6: WSANO_DATA */
  n = node ? wutf16_to_8(node, -1, host, (int)sizeof(host) - 1) : 0;
  if (n > 0 && !host[n - 1]) n--; /* o -1 conta o terminador */
  host[n] = 0;
  if (service) {
    const wchar16* q;
    for (q = service; *q >= '0' && *q <= '9'; q++) port = port * 10 + (*q - '0');
    if (*q) {
      /* nome de servico, como no \etc\services do Windows. O fbclient do
       * Firebird 3+ (FlameRobin) pede "gds_db"; antes virava a porta 0 e a
       * conexao falhava ("Failed to establish a connection"). */
      static const struct {
        const char* name;
        int port;
      } svc[] = {{"gds_db", 3050}, {"http", 80}, {"https", 443}, {"ftp", 21}, {"ssh", 22}, {"smtp", 25},
                 {"pop3", 110}, {"imap", 143}, {"domain", 53}, {"ms-sql-s", 1433}, {"mysql", 3306},
                 {"postgresql", 5432}, {0, 0}};
      char sn[32];
      int i, k = wutf16_to_8(service, -1, sn, (int)sizeof(sn) - 1);
      if (k > 0 && !sn[k - 1]) k--;
      sn[k < 0 ? 0 : k] = 0;
      for (i = 0; svc[i].name && !wstreq(sn, svc[i].name); i++) {
      }
      if (!svc[i].name) return 10109; /* WSATYPE_NOT_FOUND (EAI_SERVICE) */
      port = svc[i].port;
    }
  }
  if (!n) {
    ip = (hints && (hints->flags & 1)) ? 0 : 0x7F000001u; /* AI_PASSIVE */
  } else if (wstreq(host, "localhost")) {
    ip = 0x7F000001u;
  } else if (!parse_ip(host, &ip)) {
    /* Uma consulta por vez e ate 3 tentativas: com duas threads do Network
     * Service resolvendo juntas uma falhava (claude.ai na partida), e o
     * Chromium mostra isso como erro de conexao. */
    static volatile int dns_lock;
    int tries, rc = -1;
    for (tries = 0; tries < 3 && rc != 0; tries++) {
      wglock(&dns_lock);
      rc = k_dns(host, &ip);
      wgunlock(&dns_lock);
      if (rc != 0 && wine_debug) wlog("DNS falhou (tenta de novo): ", host);
    }
    if (rc != 0) {
      if (wine_debug) wlog("DNS falhou: ", host);
      return WSAHOST_NOT_FOUND;
    }
    if (wine_debug) {
      char t[16];
      wlog("DNS ok: ", host);
      wlog("  -> ", ip_text(__builtin_bswap32(ip), t));
    }
  }
  ai = (struct addrinfow*)wzalloc(sizeof(*ai) + sizeof(struct sockaddr_in4));
  if (!ai) return 8;
  ai->family = 2;
  ai->socktype = hints && hints->socktype ? hints->socktype : 1;
  ai->protocol = hints && hints->protocol ? hints->protocol : 6;
  ai->addrlen = 16;
  ai->addr = (struct sockaddr_in4*)(ai + 1);
  put_addr(ai->addr, ip, port);
  *res = ai;
  return 0;
}
static WINAPI void FreeAddrInfoW(struct addrinfow* ai) {
  while (ai) {
    struct addrinfow* n = ai->next;
    k_free(ai);
    ai = n;
  }
}
static WINAPI int ms_gethostname(char* buf, int len) {
  if (len < 6) return SOCKET_ERROR;
  strcpy(buf, "SODOS");
  return 0;
}
static WINAPI uint16_t ms_htons(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }
static WINAPI uint32_t ms_htonl(uint32_t v) { return __builtin_bswap32(v); }

/* iphlpapi: FIXED_INFO com o nome da maquina e sem DNS conhecido. O
 * IPGlobalProperties do .NET (HostName, DomainName) le daqui. */
struct ip_addr_string {
  struct ip_addr_string* next;
  char addr[16];
  char mask[16];
  DWORD ctx;
};
struct fixed_info {
  char host[132];
  char domain[132];
  struct ip_addr_string* cur_dns;
  struct ip_addr_string dns;
  DWORD node_type;
  char scope[260];
  DWORD routing, proxy, dns_on;
};
static WINAPI DWORD GetNetworkParams(struct fixed_info* fi, DWORD* len) {
  if (!len) return 87; /* ERROR_INVALID_PARAMETER */
  if (!fi || *len < sizeof(*fi)) {
    *len = sizeof(*fi);
    return 111; /* ERROR_BUFFER_OVERFLOW */
  }
  memset(fi, 0, sizeof(*fi));
  strcpy(fi->host, "SODOS");
  strcpy(fi->dns.addr, "127.0.0.1");
  strcpy(fi->dns.mask, "255.255.255.255");
  fi->node_type = 1; /* BROADCAST_NODETYPE */
  return 0;
}
/* iphlpapi: uma placa Ethernet "SODOS Ethernet", ligada, sem endereco IP
 * listado (o kernel nao expoe o IP nem o MAC da placa). O MAC e administrado
 * localmente (bit 0x02), sorteado uma vez e guardado no registro
 * (HKLM\SOFTWARE\SODOS, MacAddress): o mesmo em toda execucao. Antes nao havia
 * placa nenhuma e o login do ZLauncher (Point Blank) dizia "Falha ao obter o
 * endereco MAC" (NetworkInterface do .NET -> GetAdaptersAddresses). */
static void net_mac(uint8_t mac[6]) {
  static uint8_t m[6];
  static int ok;
  typedef long(WINAPI * create_fn)(HANDLE, const wchar16*, DWORD, wchar16*, DWORD, DWORD, void*, HANDLE*, DWORD*);
  typedef long(WINAPI * query_fn)(HANDLE, const wchar16*, DWORD*, DWORD*, uint8_t*, DWORD*);
  typedef long(WINAPI * set_fn)(HANDLE, const wchar16*, DWORD, DWORD, const uint8_t*, DWORD);
  typedef long(WINAPI * close_fn)(HANDLE);
  static const wchar16 key[] = {'S', 'O', 'F', 'T', 'W', 'A', 'R', 'E', '\\', 'S', 'O', 'D', 'O', 'S', 0};
  static const wchar16 val[] = {'M', 'a', 'c', 'A', 'd', 'd', 'r', 'e', 's', 's', 0};
  if (!ok) {
    create_fn cr = (create_fn)builtin_lookup("RegCreateKeyExW");
    query_fn q = (query_fn)builtin_lookup("RegQueryValueExW");
    set_fn st = (set_fn)builtin_lookup("RegSetValueExW");
    close_fn cl = (close_fn)builtin_lookup("RegCloseKey");
    HANDLE k = 0;
    DWORD type = 0, n = 6, disp = 0;
    int have = 0;
    if (cr && cr((HANDLE)(uintptr_t)0x80000002u, key, 0, 0, 0, 0xF003F, 0, &k, &disp) == 0) {
      if (q && q(k, val, 0, &type, m, &n) == 0 && type == 3 && n == 6) have = 1;
      if (!have) {
        uint64_t t = wnow_ms() * 6364136223846793005ull + (uint64_t)(uintptr_t)&t + __builtin_ia32_rdtsc();
        int i;
        for (i = 0; i < 6; i++) {
          t = t * 6364136223846793005ull + 1442695040888963407ull;
          m[i] = (uint8_t)(t >> 56);
        }
        m[0] = (uint8_t)((m[0] & 0xFC) | 0x02); /* administrado localmente, unicast */
        if (st) st(k, val, 0, 3 /* REG_BINARY */, m, 6);
        have = 1;
      }
      if (cl) cl(k);
    }
    if (!have) { /* sem registro: fixo */
      static const uint8_t def[6] = {0x02, 0x53, 0x4F, 0x44, 0x4F, 0x53};
      memcpy(m, def, 6);
    }
    ok = 1;
  }
  memcpy(mac, m, 6);
}
typedef uint64_t u64a __attribute__((aligned(8)));
struct sock_address {
  void* sa;
  int len;
};
/* IP_ADAPTER_ADDRESSES (LH) com o alinhamento do MSVC (64 bits alinhados em 8
 * tambem no i386) */
struct ip_adapter_addresses {
  u64a head; /* Length | IfIndex << 32 */
  struct ip_adapter_addresses* next;
  char* adapter_name;
  void *unicast, *anycast, *multicast, *dns;
  wchar16 *dns_suffix, *description, *friendly;
  uint8_t phys[8];
  DWORD phys_len, flags, mtu, if_type;
  int oper_status;
  DWORD ipv6_ifindex;
  DWORD zone[16];
  void* first_prefix;
  u64a tx_speed, rx_speed;
  void *wins, *gateway;
  DWORD ipv4_metric, ipv6_metric;
  u64a luid;
  struct sock_address dhcp4;
  DWORD compartment;
  uint8_t guid[16];
  int conn_type, tunnel_type;
  struct sock_address dhcp6;
  uint8_t duid[130];
  DWORD duid_len, iaid;
  void* first_dns_suffix;
};
static const char nic_guid[] = "{534F444F-532D-4E49-4300-000000000001}";
static WINAPI DWORD GetAdaptersAddresses(DWORD fam, DWORD fl, void* r, void* buf, DWORD* len) {
  static const wchar16 desc[] = {'S', 'O', 'D', 'O', 'S', ' ', 'E', 't', 'h', 'e', 'r', 'n', 'e', 't', 0};
  static const wchar16 fr[] = {'E', 't', 'h', 'e', 'r', 'n', 'e', 't', 0};
  struct ip_adapter_addresses* a = (struct ip_adapter_addresses*)buf;
  size_t need = sizeof(*a) + sizeof(nic_guid) + 2 + sizeof(desc) + sizeof(fr) + 8;
  uint8_t* p;
  (void)fl;
  (void)r;
  if (!len) return 87;
  if (fam != 0 && fam != 2) { /* so IPv6: nada */
    *len = 0;
    return 232; /* ERROR_NO_DATA */
  }
  if (!buf || *len < need) {
    *len = (DWORD)need;
    return 111; /* ERROR_BUFFER_OVERFLOW */
  }
  memset(a, 0, need);
  a->head = (uint64_t)sizeof(*a) | (uint64_t)2 << 32; /* IfIndex 2 */
  p = (uint8_t*)(a + 1);
  memcpy(p, nic_guid, sizeof(nic_guid));
  a->adapter_name = (char*)p;
  p += sizeof(nic_guid);
  p = (uint8_t*)(((uintptr_t)p + 1) & ~(uintptr_t)1);
  a->dns_suffix = (wchar16*)p; /* vazio */
  p += 2;
  memcpy(p, desc, sizeof(desc));
  a->description = (wchar16*)p;
  p += sizeof(desc);
  memcpy(p, fr, sizeof(fr));
  a->friendly = (wchar16*)p;
  net_mac(a->phys);
  a->phys_len = 6;
  a->flags = 0x04 | 0x80; /* DHCP_ENABLED | IPV4_ENABLED */
  a->mtu = 1500;
  a->if_type = 6;     /* IF_TYPE_ETHERNET_CSMACD */
  a->oper_status = 1; /* IfOperStatusUp */
  a->tx_speed = a->rx_speed = 1000000000ull;
  a->ipv4_metric = 25;
  a->luid = (uint64_t)6 << 48 | (uint64_t)2 << 24; /* IfType 6, NetLuidIndex 2 */
  a->compartment = 1;
  memcpy(a->guid, "\x4F\x44\x4F\x53\x2D\x53\x49\x4E\x43\x00\x00\x00\x00\x00\x00\x01", 16);
  a->conn_type = 1; /* NET_IF_CONNECTION_DEDICATED */
  return 0;
}
/* IP_ADAPTER_INFO (o time_t do MSVC tem 64 bits, alinhado em 8 tambem no i386) */
struct ip_adapter_info {
  struct ip_adapter_info* next;
  DWORD combo;
  char name[260];
  char desc[132];
  uint32_t addr_len;
  uint8_t addr[8];
  DWORD index;
  uint32_t type, dhcp;
  struct ip_addr_string* cur;
  struct ip_addr_string ip, gw, dhcp_srv;
  BOOL wins;
  struct ip_addr_string wins1, wins2;
  u64a lease_got, lease_exp;
};
static WINAPI DWORD GetAdaptersInfo(struct ip_adapter_info* a, DWORD* len) {
  if (!len) return 87;
  if (!a || *len < sizeof(*a)) {
    *len = sizeof(*a);
    return 111; /* ERROR_BUFFER_OVERFLOW */
  }
  memset(a, 0, sizeof(*a));
  a->combo = 2;
  strcpy(a->name, nic_guid);
  strcpy(a->desc, "SODOS Ethernet");
  a->addr_len = 6;
  net_mac(a->addr);
  a->index = 2;
  a->type = 6; /* MIB_IF_TYPE_ETHERNET */
  a->dhcp = 1;
  strcpy(a->ip.addr, "0.0.0.0");
  strcpy(a->ip.mask, "0.0.0.0");
  strcpy(a->gw.addr, "0.0.0.0");
  strcpy(a->gw.mask, "0.0.0.0");
  return 0;
}

/* iphlpapi: tabela de IPs com so o 127.0.0.1. O Quake3e (Urban Terror) chama
 * ao subir a rede para mostrar os IPs locais; sem ela o processo caia em
 * "funcao nao implementada: IPHLPAPI.DLL!GetIpAddrTable" (0xC0000139).
 * MIB_IPADDRTABLE: dwNumEntries + MIB_IPADDRROW de 24 bytes (enderecos na
 * ordem da rede). */
static WINAPI DWORD GetIpAddrTable(void* tab, DWORD* size, BOOL order) {
  uint32_t* t = (uint32_t*)tab;
  (void)order;
  if (!size) return 87;                 /* ERROR_INVALID_PARAMETER */
  if (!tab || *size < 28) {
    *size = 28;
    return 122;                         /* ERROR_INSUFFICIENT_BUFFER */
  }
  t[0] = 1;                             /* dwNumEntries */
  t[1] = 0x0100007Fu;                   /* dwAddr 127.0.0.1 */
  t[2] = 1;                             /* dwIndex */
  t[3] = 0x000000FFu;                   /* dwMask 255.0.0.0 */
  t[4] = 1;                             /* dwBCastAddr */
  t[5] = 65535;                         /* dwReasmSize */
  t[6] = 0x00010000u;                   /* unused1 = 0, wType = MIB_IPADDR_PRIMARY */
  *size = 28;
  return 0;
}


/* ---------- enderecos e nomes (ws2_32): o que o Chromium e o FETCH pedem ---------- */
static WINAPI uint32_t ms_inet_addr(const char* s) {
  unsigned ip;
  if (!s || !parse_ip(s, &ip)) return 0xFFFFFFFFu; /* INADDR_NONE */
  return __builtin_bswap32(ip);
}
static WINAPI char* ms_inet_ntoa(uint32_t net) {
  static char buf[16];
  return ip_text(net, buf);
}
static WINAPI int ms_inet_pton(int fam, const char* src, void* dst) {
  unsigned ip;
  if (fam != 2) return -1; /* so IPv4 */
  if (!src || !parse_ip(src, &ip)) return 0;
  *(uint32_t*)dst = __builtin_bswap32(ip);
  return 1;
}
static WINAPI const char* ms_inet_ntop(int fam, const void* src, char* dst, size_t n) {
  char tmp[16];
  if (fam != 2 || !src || !dst) return 0;
  ip_text(*(const uint32_t*)src, tmp);
  if (strlen(tmp) + 1 > n) return 0;
  strcpy(dst, tmp);
  return dst;
}
static WINAPI int InetPtonW(int fam, const wchar16* src, void* dst) {
  char* s = wdup16to8(src);
  int r = ms_inet_pton(fam, s, dst);
  k_free(s);
  return r;
}
static WINAPI const wchar16* InetNtopW(int fam, const void* src, wchar16* dst, size_t n) {
  char tmp[16];
  int i;
  if (!ms_inet_ntop(fam, src, tmp, sizeof(tmp)) || strlen(tmp) + 1 > n) return 0;
  for (i = 0; tmp[i]; i++) dst[i] = (wchar16)tmp[i];
  dst[i] = 0;
  return dst;
}
/* WSAAddressToString: "1.2.3.4:porta" ou "[v6%escopo]:porta" (sem a porta se 0).
 * O app_clinica.exe (Flutter) chamava numa thread de rede e saia com
 * "funcao nao implementada: WS2_32.dll!WSAAddressToStringW". */
static int addr_text(const uint8_t* sa, DWORD salen, char* o) {
  static const char hx[] = "0123456789abcdef";
  unsigned port, i;
  char* p = o;
  if (!sa || salen < 4) return -1;
  port = ((unsigned)sa[2] << 8) | sa[3];
  if (sa[0] == 2 && sa[1] == 0) { /* AF_INET */
    if (salen < 8) return -1;
    ip_text(*(const uint32_t*)(sa + 4), p);
    p += strlen(p);
  } else if (sa[0] == 23 && sa[1] == 0) { /* AF_INET6 */
    uint16_t w[8];
    int best = -1, blen = 0, run, j;
    uint32_t scope;
    if (salen < 28) return -1;
    for (i = 0; i < 8; i++) w[i] = (uint16_t)((sa[8 + 2 * i] << 8) | sa[9 + 2 * i]);
    for (i = 0; i < 8; i++) { /* maior sequencia de zeros (>= 2) vira "::" */
      for (run = 0; i + run < 8 && w[i + run] == 0; run++) {
      }
      if (run > blen && run >= 2) {
        best = (int)i;
        blen = run;
      }
    }
    if (port) *p++ = '[';
    for (i = 0; i < 8; i++) {
      if ((int)i == best) {
        *p++ = ':';
        if (i == 0) *p++ = ':';
        i += blen - 1;
        continue;
      }
      for (j = 12; j > 0 && !((w[i] >> j) & 15); j -= 4) {
      }
      for (; j >= 0; j -= 4) *p++ = hx[(w[i] >> j) & 15];
      if (i < 7) *p++ = ':';
    }
    scope = (uint32_t)sa[24] | ((uint32_t)sa[25] << 8) | ((uint32_t)sa[26] << 16) | ((uint32_t)sa[27] << 24);
    if (scope) {
      char d[12];
      int k = 0;
      *p++ = '%';
      do d[k++] = (char)('0' + scope % 10);
      while ((scope /= 10) && k < 11);
      while (k) *p++ = d[--k];
    }
    if (port) *p++ = ']';
  } else {
    return -1;
  }
  if (port) {
    char d[6];
    int k = 0;
    *p++ = ':';
    do d[k++] = (char)('0' + port % 10);
    while ((port /= 10) && k < 5);
    while (k) *p++ = d[--k];
  }
  *p = 0;
  return (int)(p - o);
}
static WINAPI int WSAAddressToStringA(const void* sa, DWORD salen, void* info, char* out, DWORD* outlen) {
  char t[80];
  int n = addr_text((const uint8_t*)sa, salen, t);
  (void)info;
  if (n < 0 || !outlen) {
    wset_lasterr(WSAEINVAL);
    return -1;
  }
  if (!out || *outlen < (DWORD)n + 1) {
    *outlen = (DWORD)n + 1;
    wset_lasterr(WSAEFAULT);
    return -1;
  }
  memcpy(out, t, (size_t)n + 1);
  *outlen = (DWORD)n + 1;
  return 0;
}
static WINAPI int WSAAddressToStringW(const void* sa, DWORD salen, void* info, wchar16* out, DWORD* outlen) {
  char t[80];
  int n = addr_text((const uint8_t*)sa, salen, t), i;
  (void)info;
  if (n < 0 || !outlen) {
    wset_lasterr(WSAEINVAL);
    return -1;
  }
  if (!out || *outlen < (DWORD)n + 1) {
    *outlen = (DWORD)n + 1;
    wset_lasterr(WSAEFAULT);
    return -1;
  }
  for (i = 0; i <= n; i++) out[i] = (wchar16)(uint8_t)t[i];
  *outlen = (DWORD)n + 1;
  return 0;
}
/* getaddrinfo (A): mesmo layout do ADDRINFOW, so o canonname e char* */
static WINAPI int ms_getaddrinfo(const char* node, const char* service, const struct addrinfow* hints,
                                 struct addrinfow** res) {
  wchar16* wn = node ? wdup8to16(node) : 0;
  wchar16* ws = service ? wdup8to16(service) : 0;
  int r = GetAddrInfoW(wn, ws, hints, res);
  k_free(wn);
  k_free(ws);
  return r;
}
/* ADDRINFOEXW: flags, family, socktype, protocol, addrlen, canonname, addr, blob, bloblen, provider, next */
struct addrinfoexw {
  int flags, family, socktype, protocol;
  size_t addrlen;
  wchar16* canonname;
  struct sockaddr_in4* addr;
  void* blob;
  size_t bloblen;
  void* provider;
  struct addrinfoexw* next;
};
static WINAPI int GetAddrInfoExW(const wchar16* name, const wchar16* service, DWORD ns, void* nsid,
                                 const struct addrinfoexw* hints, struct addrinfoexw** res, void* timeout,
                                 void* ov, void* done_cb, HANDLE* cancel) {
  struct addrinfow h, *r = 0;
  struct addrinfoexw* e;
  int rc;
  (void)ns; (void)nsid; (void)timeout; (void)done_cb;
  memset(&h, 0, sizeof(h));
  if (hints) {
    h.flags = hints->flags;
    h.family = hints->family;
    h.socktype = hints->socktype;
    h.protocol = hints->protocol;
  }
  if (cancel) *cancel = 0;
  rc = GetAddrInfoW(name, service, hints ? &h : 0, &r);
  *res = 0;
  if (rc) return rc;
  e = (struct addrinfoexw*)wzalloc(sizeof(*e) + sizeof(struct sockaddr_in4));
  if (!e) {
    FreeAddrInfoW(r);
    return 8;
  }
  e->flags = r->flags;
  e->family = r->family;
  e->socktype = r->socktype;
  e->protocol = r->protocol;
  e->addrlen = r->addrlen;
  e->addr = (struct sockaddr_in4*)(e + 1);
  memcpy(e->addr, r->addr, sizeof(struct sockaddr_in4));
  FreeAddrInfoW(r);
  *res = e;
  (void)ov; /* resolvido na hora: devolve NO_ERROR mesmo com OVERLAPPED */
  return 0;
}
static WINAPI void FreeAddrInfoExW(struct addrinfoexw* ai) {
  while (ai) {
    struct addrinfoexw* n = ai->next;
    k_free(ai);
    ai = n;
  }
}
static WINAPI int GetAddrInfoExCancel(HANDLE* h) {
  (void)h;
  return 0;
}
/* getnameinfo: so a forma numerica */
static WINAPI int ms_getnameinfo(const struct sockaddr_in4* sa, int salen, char* host, DWORD hl, char* serv,
                                 DWORD sl, int fl) {
  char tmp[16];
  (void)salen;
  (void)fl;
  if (!sa || sa->family != 2) return 10047; /* WSAEAFNOSUPPORT */
  if (host && hl) {
    ip_text(*(const uint32_t*)sa->addr, tmp);
    if (strlen(tmp) + 1 > hl) return 10014;
    strcpy(host, tmp);
  }
  if (serv && sl) {
    unsigned port = ((unsigned)(sa->port & 0xFF) << 8) | (sa->port >> 8);
    char p[8];
    int o = 0, k;
    char t[8];
    int n = 0;
    do {
      t[n++] = (char)('0' + port % 10);
      port /= 10;
    } while (port);
    for (k = n - 1; k >= 0; k--) p[o++] = t[k];
    p[o] = 0;
    if ((DWORD)o + 1 > sl) return 10014;
    strcpy(serv, p);
  }
  return 0;
}
static WINAPI int GetNameInfoW(const struct sockaddr_in4* sa, int salen, wchar16* host, DWORD hl, wchar16* serv,
                               DWORD sl, int fl) {
  char h[64], s8[16];
  int r = ms_getnameinfo(sa, salen, host ? h : 0, host ? sizeof(h) : 0, serv ? s8 : 0, serv ? sizeof(s8) : 0, fl);
  int i;
  if (r) return r;
  if (host) {
    if (strlen(h) + 1 > hl) return 10014;
    for (i = 0; h[i]; i++) host[i] = (wchar16)h[i];
    host[i] = 0;
  }
  if (serv) {
    if (strlen(s8) + 1 > sl) return 10014;
    for (i = 0; s8[i]; i++) serv[i] = (wchar16)s8[i];
    serv[i] = 0;
  }
  return 0;
}
/* gethostbyname: um endereco IPv4, numa estrutura fixa (como no Windows, por thread) */
struct hostent_ {
  char* name;
  char** aliases;
  short addrtype, length;
  char** addr_list;
};
static WINAPI struct hostent_* ms_gethostbyname(const char* name) {
  static struct hostent_ he;
  static char* none[1];
  static char* list[2];
  static uint32_t addr;
  static char nm[128];
  struct addrinfow* r = 0;
  wchar16* wn = name ? wdup8to16(name) : 0;
  int rc = GetAddrInfoW(wn, 0, 0, &r);
  k_free(wn);
  if (rc || !r) {
    wset_lasterr(11001); /* WSAHOST_NOT_FOUND */
    return 0;
  }
  memcpy(&addr, r->addr->addr, 4);
  FreeAddrInfoW(r);
  strncpy(nm, name ? name : "", sizeof(nm) - 1);
  he.name = nm;
  he.aliases = none;
  he.addrtype = 2;
  he.length = 4;
  list[0] = (char*)&addr;
  list[1] = 0;
  he.addr_list = list;
  return &he;
}

#define S(n) {#n, (void*)n}
const struct wine_sym net_syms[] = {
    S(WSACreateEvent), S(WSACloseEvent), S(WSASetEvent), S(WSAResetEvent), S(WSAWaitForMultipleEvents),
    S(WSAEventSelect), S(WSAEnumNetworkEvents), {"select", (void*)ms_select}, S(WSAPoll), {"getservbyport", (void*)ms_getservbyport},
    {"inet_addr", (void*)ms_inet_addr}, {"inet_ntoa", (void*)ms_inet_ntoa}, {"inet_pton", (void*)ms_inet_pton},
    {"inet_ntop", (void*)ms_inet_ntop}, S(InetPtonW), S(InetNtopW), S(WSAAddressToStringA), S(WSAAddressToStringW), {"getaddrinfo", (void*)ms_getaddrinfo},
    {"freeaddrinfo", (void*)FreeAddrInfoW}, S(GetAddrInfoExW), S(FreeAddrInfoExW), S(GetAddrInfoExCancel),
    {"getnameinfo", (void*)ms_getnameinfo}, S(GetNameInfoW), {"gethostbyname", (void*)ms_gethostbyname},
    S(WSAStartup), S(WSACleanup), S(WSAGetLastError), S(WSASetLastError), S(WSASocketW), S(WSASocketA),
    {"socket", (void*)ms_socket}, S(closesocket), {"shutdown", (void*)ms_shutdown},
    {"bind", (void*)ms_bind}, {"setsockopt", (void*)ms_setsockopt},
    {"getsockopt", (void*)ms_getsockopt}, S(ioctlsocket), S(ConnectEx), S(AcceptEx), S(GetAcceptExSockaddrs),
    {"connect", (void*)ms_connect}, S(WSAConnect), S(WSARecv), S(WSASend), {"recv", (void*)ms_recv},
    {"send", (void*)ms_send}, S(WSAGetOverlappedResult), S(GetOverlappedResult), S(CancelIoEx),
    S(CancelIo), S(SetFileCompletionNotificationModes), S(getsockname), S(getpeername),
    S(WSAIoctl), S(WSAEnumProtocolsW), S(WSAEnumProtocolsA),S(GetAddrInfoW), S(FreeAddrInfoW),
    {"gethostname", (void*)ms_gethostname}, {"htons", (void*)ms_htons},
    {"ntohs", (void*)ms_htons}, {"htonl", (void*)ms_htonl}, {"ntohl", (void*)ms_htonl},
    S(GetAdaptersAddresses), S(GetAdaptersInfo), S(GetNetworkParams), S(GetIpAddrTable), {"listen", (void*)ms_listen}, {"accept", (void*)ms_accept}, S(WSAAccept),
    {"__WSAFDIsSet", (void*)ms_WSAFDIsSet}, {"getservbyname", (void*)ms_getservbyname},
    {0, 0}};
