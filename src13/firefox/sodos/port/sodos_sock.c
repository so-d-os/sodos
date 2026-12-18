/* sodos_sock.c - soquetes TCP/IPv4 e getaddrinfo sobre os k_sock_* do kernel.
 *
 * Descritores 4000..4999 (pipes em 2000, memoria compartilhada em 3000; a
 * posix-lite manda tudo o que e >= 2000 para sodos_pipe.c, que chega aqui).
 * O kernel faz o TCP sem esperar: connect volta EINPROGRESS e o poll() diz
 * quando conectou, como o NSPR espera. Um soquete sem O_NONBLOCK espera
 * cedendo a vez (threads cooperativas). Sem IPv6 e sem UDP: o Firefox volta
 * para IPv4 e TCP sozinho.
 *
 * UDP so de DNS (17/12/2026, rede do QEMU): com sodos_sock_udp_dns = 1 (o
 * QEMU liga), socket(SOCK_DGRAM) funciona, mas o sendto so aceita a porta
 * 53: a pergunta (tipo A) vira um k_dns e a resposta fica na fila do soquete
 * para o recvfrom. Outros tipos (AAAA...) recebem resposta vazia, e as outras
 * portas, ENETUNREACH (o kernel nao tem UDP).
 */
#if defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ == 8

#include <so.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <netinet/in.h>

#include "sodos.h"
#include "sodos_internal.h"

#ifndef EAFNOSUPPORT
#define EAFNOSUPPORT 97
#endif
#ifndef EPROTONOSUPPORT
#define EPROTONOSUPPORT 93
#endif
#ifndef EISCONN
#define EISCONN 106
#endif
#ifndef EALREADY
#define EALREADY 114
#endif
#ifndef ENETUNREACH
#define ENETUNREACH 101
#endif
#ifndef SOCK_TYPE_MASK
#define SOCK_TYPE_MASK 0xF
#endif
#define FIONREAD_K 0x541B
#define FIONBIO_K 0x5421
#define SO_TYPE_K 3
#define SO_RCVBUF_K 8
#define SO_SNDBUF_K 7

#define SOCK_BASE 4000
#define SOCK_MAX 1000   /* = KS_MAX do kernel; fds 4000..4999 (SOCK_FD em sodos_pipe.c) */

struct dnsq;

struct ssock {
  int used;
  int h;          /* handle do kernel, 0 = ainda sem connect */
  int nonblock;
  int err;        /* SO_ERROR ainda nao lido */
  int dgram;      /* UDP de DNS: respostas em q */
  struct dnsq* q;
};

/* Liga o UDP de DNS (o QEMU poe 1 antes de abrir a rede). */
int sodos_sock_udp_dns;

#define DNSQ_MAX 16
#define DNS_MAX 512
struct dnsq {
  int head, n;
  struct {
    uint32_t ip;   /* de onde "veio" (o destino da pergunta) */
    int port;
    int len;
    uint8_t d[DNS_MAX];
  } p[DNSQ_MAX];
};

static struct ssock socks[SOCK_MAX];

extern void sodos_sleep_ms(unsigned ms);

int sodos_sock_is(int fd) {
  return fd >= SOCK_BASE && fd < SOCK_BASE + SOCK_MAX && socks[fd - SOCK_BASE].used;
}

static struct ssock* get(int fd) {
  if (!sodos_sock_is(fd)) {
    errno = EBADF;
    return NULL;
  }
  return &socks[fd - SOCK_BASE];
}

static uint32_t ip_of(const struct sockaddr_in* a) {
  const uint8_t* b = (const uint8_t*)&a->sin_addr;
  return ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | b[3];
}

static void put_addr(struct sockaddr* out, socklen_t* len, uint32_t ip, int port) {
  struct sockaddr_in a;
  uint8_t* b = (uint8_t*)&a.sin_addr;
  socklen_t n;
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_port = (in_port_t)(((port & 0xFF) << 8) | ((port >> 8) & 0xFF));
  b[0] = (uint8_t)(ip >> 24);
  b[1] = (uint8_t)(ip >> 16);
  b[2] = (uint8_t)(ip >> 8);
  b[3] = (uint8_t)ip;
  if (!out || !len) return;
  n = *len < (socklen_t)sizeof(a) ? *len : (socklen_t)sizeof(a);
  memcpy(out, &a, n);
  *len = sizeof(a);
}

/* errno do kernel para um erro de envio/leitura. */
static int sock_errno(struct ssock* s) {
  int e = s->h ? k_sock_err(s->h) : ENOTCONN;
  return e ? e : ECONNRESET;
}

int socket(int domain, int type, int protocol) {
  SODOS_BIG_GUARD;
  int i;
  (void)protocol;
  if (domain != AF_INET) {
    errno = EAFNOSUPPORT;
    return -1;
  }
  if ((type & SOCK_TYPE_MASK) == SOCK_DGRAM && sodos_sock_udp_dns &&
      (protocol == 0 || protocol == IPPROTO_UDP)) {
    /* UDP so de DNS (veja o comeco do arquivo) */
  } else if ((type & SOCK_TYPE_MASK) != SOCK_STREAM) {
    errno = EPROTONOSUPPORT;
    return -1;
  }
  for (i = 0; i < SOCK_MAX; i++) {
    if (!socks[i].used) {
      memset(&socks[i], 0, sizeof(socks[i]));
      socks[i].used = 1;
      socks[i].nonblock = (type & SOCK_NONBLOCK) ? 1 : 0;
      if ((type & SOCK_TYPE_MASK) == SOCK_DGRAM) {
        socks[i].dgram = 1;
        socks[i].q = calloc(1, sizeof(struct dnsq));
        if (!socks[i].q) {
          socks[i].used = 0;
          errno = ENOMEM;
          return -1;
        }
      }
      return SOCK_BASE + i;
    }
  }
  errno = EMFILE;
  return -1;
}

int connect(int fd, const struct sockaddr* addr, socklen_t len) {
  SODOS_BIG_GUARD;
  struct ssock* s = get(fd);
  const struct sockaddr_in* a = (const struct sockaddr_in*)addr;
  int port, h;
  if (!s) return -1;
  if (s->dgram) {
    errno = EOPNOTSUPP;
    return -1;
  }
  if (!addr || len < (socklen_t)sizeof(struct sockaddr_in) || a->sin_family != AF_INET) {
    errno = EAFNOSUPPORT;
    return -1;
  }
  if (s->h) {
    int m = k_sock_poll(s->h);
    errno = (m & 8) ? EISCONN : EALREADY;
    return -1;
  }
  port = ((a->sin_port & 0xFF) << 8) | ((a->sin_port >> 8) & 0xFF);
  h = k_sock_connect(ip_of(a), port);
  if (h <= 0) {
    errno = ENETUNREACH;
    return -1;
  }
  s->h = h;
  s->err = 0;
  if (s->nonblock) {
    errno = EINPROGRESS;
    return -1;
  }
  for (;;) {
    int m = k_sock_poll(h);
    if (m & 4) {
      errno = k_sock_err(h);
      return -1;
    }
    if (m & 8) return 0;
    sodos_sleep_ms(2);
  }
}

ssize_t sodos_sock_recv(int fd, void* buf, size_t n, int flags);
ssize_t sodos_sock_send(int fd, const void* buf, size_t n, int flags);

/* Responde uma pergunta de DNS (UDP para a porta 53) com o k_dns. */
static int dns_answer(const uint8_t* q, int qlen, uint8_t* r) {
  char name[256];
  int o = 12, nl = 0, qtype, qclass, rlen, rcode = 0, an = 0;
  unsigned ip = 0;
  if (qlen < 12 || (q[2] & 0x80) || q[4] != 0 || q[5] < 1) return -1;
  for (;;) {
    int l;
    if (o >= qlen) return -1;
    l = q[o++];
    if (l == 0) break;
    if ((l & 0xC0) || o + l > qlen || nl + l + 1 >= (int)sizeof(name)) return -1;
    if (nl) name[nl++] = '.';
    memcpy(name + nl, q + o, (size_t)l);
    nl += l;
    o += l;
  }
  name[nl] = 0;
  if (o + 4 > qlen) return -1;
  qtype = (q[o] << 8) | q[o + 1];
  qclass = (q[o + 2] << 8) | q[o + 3];
  o += 4;
  if (o > DNS_MAX - 16) return -1;
  memcpy(r, q, (size_t)o); /* cabecalho e pergunta */
  if (qclass == 1 && (qtype == 1 || qtype == 255)) {
    if (nl && k_net_ready() && k_dns(name, &ip) == 0 && ip != 0) {
      an = 1;
    } else {
      rcode = 2; /* SERVFAIL: o k_dns nao separa "nao existe" de "sem resposta" */
    }
  }
  r[2] = (uint8_t)(0x80 | (q[2] & 0x79)); /* QR, opcode e RD da pergunta */
  r[3] = (uint8_t)(0x80 | rcode);         /* RA */
  r[4] = 0;
  r[5] = 1;
  r[6] = 0;
  r[7] = (uint8_t)an;
  r[8] = r[9] = r[10] = r[11] = 0;        /* sem autoridade nem EDNS */
  rlen = o;
  if (an) {
    static const uint8_t a[12] = {0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4};
    memcpy(r + rlen, a, sizeof(a));
    rlen += (int)sizeof(a);
    r[rlen++] = (uint8_t)(ip >> 24);
    r[rlen++] = (uint8_t)(ip >> 16);
    r[rlen++] = (uint8_t)(ip >> 8);
    r[rlen++] = (uint8_t)ip;
  }
  return rlen;
}

static ssize_t dgram_sendto(struct ssock* s, const void* buf, size_t n, const struct sockaddr* to,
                            socklen_t tolen) {
  const struct sockaddr_in* a = (const struct sockaddr_in*)to;
  struct dnsq* q = s->q;
  int port, slot, len;
  if (!a || tolen < (socklen_t)sizeof(struct sockaddr_in) || a->sin_family != AF_INET) {
    errno = EDESTADDRREQ;
    return -1;
  }
  port = ((a->sin_port & 0xFF) << 8) | ((a->sin_port >> 8) & 0xFF);
  if (port != 53) {
    errno = ENETUNREACH;
    return -1;
  }
  if (q->n == DNSQ_MAX) return (ssize_t)n; /* fila cheia: some, como no UDP */
  slot = (q->head + q->n) % DNSQ_MAX;
  len = dns_answer((const uint8_t*)buf, n > DNS_MAX ? DNS_MAX : (int)n, q->p[slot].d);
  if (len <= 0) return (ssize_t)n;
  q->p[slot].len = len;
  q->p[slot].ip = ip_of(a);
  q->p[slot].port = port;
  q->n++;
  return (ssize_t)n;
}

static ssize_t dgram_recvfrom(struct ssock* s, void* buf, size_t n, int flags,
                              struct sockaddr* from, socklen_t* fromlen) {
  struct dnsq* q = s->q;
  int len;
  if (q->n == 0) {
    errno = EAGAIN;
    return -1;
  }
  len = q->p[q->head].len;
  if ((size_t)len > n) len = (int)n;
  memcpy(buf, q->p[q->head].d, (size_t)len);
  put_addr(from, fromlen, q->p[q->head].ip, q->p[q->head].port);
  if (!(flags & MSG_PEEK)) {
    q->head = (q->head + 1) % DNSQ_MAX;
    q->n--;
  }
  return len;
}

int sendto(int fd, const void* buf, size_t n, int flags, const struct sockaddr* to,
           socklen_t tolen) {
  SODOS_BIG_GUARD;
  struct ssock* s = get(fd);
  if (!s) return -1;
  if (s->dgram) return (int)dgram_sendto(s, buf, n, to, tolen);
  return (int)sodos_sock_send(fd, buf, n, flags);
}

int recvfrom(int fd, void* buf, size_t n, int flags, struct sockaddr* from,
             socklen_t* fromlen) {
  SODOS_BIG_GUARD;
  struct ssock* s = get(fd);
  ssize_t r;
  if (!s) return -1;
  if (s->dgram) return (int)dgram_recvfrom(s, buf, n, flags, from, fromlen);
  r = sodos_sock_recv(fd, buf, n, flags);
  if (r >= 0 && from && fromlen) getpeername(fd, from, fromlen);
  return (int)r;
}

static ssize_t sock_send(struct ssock* s, const void* buf, size_t n) {
  if (s->dgram) {
    errno = EDESTADDRREQ;
    return -1;
  }
  for (;;) {
    int r;
    if (!s->h) {
      errno = ENOTCONN;
      return -1;
    }
    r = k_sock_send(s->h, buf, n > 0x40000000u ? 0x40000000 : (int)n);
    if (r >= 0) return r;
    if (r == -2) {
      errno = sock_errno(s);
      if (errno == ECONNRESET) errno = EPIPE;
      return -1;
    }
    if (s->nonblock) {
      errno = EAGAIN;
      return -1;
    }
    sodos_sleep_ms(2);
  }
}

static ssize_t sock_recv(struct ssock* s, void* buf, size_t n, int peek) {
  if (s->dgram) return dgram_recvfrom(s, buf, n, peek ? MSG_PEEK : 0, NULL, NULL);
  for (;;) {
    int r;
    if (!s->h) {
      errno = ENOTCONN;
      return -1;
    }
    r = k_sock_recv(s->h, buf, n > 0x40000000u ? 0x40000000 : (int)n, peek);
    if (r >= 0) return r;
    if (r == -2) {
      errno = sock_errno(s);
      return -1;
    }
    if (s->nonblock) {
      errno = EAGAIN;
      return -1;
    }
    sodos_sleep_ms(2);
  }
}

ssize_t sodos_sock_read(int fd, void* buf, size_t n) {
  SODOS_BIG_GUARD;
  struct ssock* s = get(fd);
  return s ? sock_recv(s, buf, n, 0) : -1;
}

ssize_t sodos_sock_write(int fd, const void* buf, size_t n) {
  SODOS_BIG_GUARD;
  struct ssock* s = get(fd);
  return s ? sock_send(s, buf, n) : -1;
}

ssize_t sodos_sock_recv(int fd, void* buf, size_t n, int flags) {
  SODOS_BIG_GUARD;
  struct ssock* s = get(fd);
  int saved;
  ssize_t r;
  if (!s) return -1;
  saved = s->nonblock;
  if (flags & MSG_DONTWAIT) s->nonblock = 1;
  r = sock_recv(s, buf, n, (flags & MSG_PEEK) != 0);
  s->nonblock = saved;
  return r;
}

ssize_t sodos_sock_send(int fd, const void* buf, size_t n, int flags) {
  SODOS_BIG_GUARD;
  struct ssock* s = get(fd);
  int saved;
  ssize_t r;
  if (!s) return -1;
  saved = s->nonblock;
  if (flags & MSG_DONTWAIT) s->nonblock = 1;
  r = sock_send(s, buf, n);
  s->nonblock = saved;
  return r;
}

int sodos_sock_close(int fd) {
  SODOS_BIG_GUARD;
  struct ssock* s = get(fd);
  if (!s) return -1;
  if (s->h) k_sock_close(s->h);
  free(s->q);
  s->q = NULL;
  s->dgram = 0;
  s->used = 0;
  s->h = 0;
  return 0;
}

int sodos_sock_fcntl(int fd, int cmd, long arg) {
  SODOS_BIG_GUARD;
  struct ssock* s = get(fd);
  if (!s) return -1;
  switch (cmd) {
    case F_GETFL:
      return O_RDWR | (s->nonblock ? O_NONBLOCK : 0);
    case F_SETFL:
      s->nonblock = (arg & O_NONBLOCK) != 0;
      return 0;
    default:
      return 0; /* F_GETFD/F_SETFD (FD_CLOEXEC): nao ha exec */
  }
}

short sodos_sock_poll(int fd, short events) {
  SODOS_BIG_GUARD;
  struct ssock* s = get(fd);
  short ev = 0;
  int m;
  if (!s) return POLLNVAL;
  if (s->dgram) return (short)((POLLOUT & events) | ((s->q->n && (events & POLLIN)) ? POLLIN : 0));
  if (!s->h) return (short)(POLLOUT & events) | POLLHUP;
  m = k_sock_poll(s->h);
  if (m & 4) {
    s->err = 1;
    ev |= POLLERR;
    if (events & POLLIN) ev |= POLLIN;
    if (events & POLLOUT) ev |= POLLOUT;
    return ev;
  }
  if ((m & 1) && (events & POLLIN)) ev |= POLLIN;
  if ((m & 2) && (events & POLLOUT)) ev |= POLLOUT;
  return ev;
}

int getsockopt(int fd, int level, int opt, void* val, socklen_t* len) {
  SODOS_BIG_GUARD;
  struct ssock* s = get(fd);
  int v = 0;
  if (!s) return -1;
  if (level == SOL_SOCKET && opt == SO_ERROR) {
    v = 0;
    if (s->h && (k_sock_poll(s->h) & 4)) v = k_sock_err(s->h);
  } else if (level == SOL_SOCKET && opt == SO_TYPE_K) {
    v = s->dgram ? SOCK_DGRAM : SOCK_STREAM;
  } else if (level == SOL_SOCKET && (opt == SO_RCVBUF_K || opt == SO_SNDBUF_K)) {
    v = 65536;
  }
  if (val && len && *len >= (socklen_t)sizeof(int)) {
    memcpy(val, &v, sizeof(int));
    *len = sizeof(int);
  }
  return 0;
}

int setsockopt(int fd, int level, int opt, const void* val, socklen_t len) {
  SODOS_BIG_GUARD;
  (void)level;
  (void)opt;
  (void)val;
  (void)len;
  return get(fd) ? 0 : -1;
}

int getsockname(int fd, struct sockaddr* addr, socklen_t* len) {
  SODOS_BIG_GUARD;
  struct ssock* s = get(fd);
  unsigned lip = 0;
  int lport = 0;
  if (!s) return -1;
  if (s->h) k_sock_info(s->h, &lip, &lport, NULL, NULL);
  put_addr(addr, len, lip, lport);
  return 0;
}

int getpeername(int fd, struct sockaddr* addr, socklen_t* len) {
  SODOS_BIG_GUARD;
  struct ssock* s = get(fd);
  unsigned rip = 0;
  int rport = 0;
  if (!s) return -1;
  if (!s->h || !(k_sock_poll(s->h) & 8)) {
    errno = ENOTCONN;
    return -1;
  }
  k_sock_info(s->h, NULL, NULL, &rip, &rport);
  put_addr(addr, len, rip, rport);
  return 0;
}

int shutdown(int fd, int how) {
  SODOS_BIG_GUARD;
  (void)how;
  return get(fd) ? 0 : -1;
}

int ioctl(int fd, unsigned long req, ...) {
  SODOS_BIG_GUARD;
  va_list ap;
  void* arg;
  struct ssock* s;
  va_start(ap, req);
  arg = va_arg(ap, void*);
  va_end(ap);
  if (!sodos_sock_is(fd)) {
    errno = ENOSYS;
    return -1;
  }
  s = get(fd);
  if (req == FIONBIO_K) {
    s->nonblock = arg && *(int*)arg;
    return 0;
  }
  if (req == FIONREAD_K) {
    static char peekbuf[16384];
    int n = 0;
    if (s->dgram) {
      if (arg) *(int*)arg = s->q->n ? s->q->p[s->q->head].len : 0;
      return 0;
    }
    if (s->h) n = k_sock_recv(s->h, peekbuf, (int)sizeof(peekbuf), 1);
    if (arg) *(int*)arg = n > 0 ? n : 0;
    return 0;
  }
  errno = EINVAL;
  return -1;
}

/* ---- nomes --------------------------------------------------------------- */

static int parse_ipv4(const char* s, uint32_t* out) {
  uint32_t v = 0;
  int parts = 0;
  while (parts < 4) {
    int n = 0, digits = 0;
    while (*s >= '0' && *s <= '9') {
      n = n * 10 + (*s - '0');
      s++;
      if (++digits > 3 || n > 255) return 0;
    }
    if (!digits) return 0;
    v = (v << 8) | (uint32_t)n;
    parts++;
    if (parts < 4) {
      if (*s != '.') return 0;
      s++;
    }
  }
  if (*s) return 0;
  *out = v;
  return 1;
}

int getaddrinfo(const char* node, const char* service, const struct addrinfo* hints,
                struct addrinfo** res) {
  struct addrinfo* ai;
  struct sockaddr_in* sa;
  uint32_t ip = 0;
  int port = 0;
  int family = hints ? hints->ai_family : AF_UNSPEC;
  int socktype = hints ? hints->ai_socktype : 0;
  if (!res) return EAI_FAIL;
  *res = NULL;
  if (family != AF_UNSPEC && family != AF_INET) return EAI_FAMILY;
  if (socktype && socktype != SOCK_STREAM) return EAI_SOCKTYPE;
  if (service && *service) {
    char* end;
    long p = strtol(service, &end, 10);
    if (*end || p < 0 || p > 65535) return EAI_SERVICE;
    port = (int)p;
  }
  if (!node || !*node) {
    ip = (hints && (hints->ai_flags & AI_PASSIVE)) ? 0 : 0x7F000001u;
  } else if (!parse_ipv4(node, &ip)) {
    unsigned got = 0;
    if (hints && (hints->ai_flags & AI_NUMERICHOST)) return EAI_NONAME;
    if (strcmp(node, "localhost") == 0) {
      ip = 0x7F000001u;
    } else {
      int rc = k_net_ready() ? k_dns(node, &got) : -99;
      if (rc != 0 || got == 0) return EAI_NONAME;
      ip = got;
    }
  }
  ai = (struct addrinfo*)calloc(1, sizeof(*ai) + sizeof(*sa));
  if (!ai) return EAI_MEMORY;
  sa = (struct sockaddr_in*)(ai + 1);
  {
    socklen_t n = sizeof(*sa);
    put_addr((struct sockaddr*)sa, &n, ip, port);
  }
  ai->ai_family = AF_INET;
  ai->ai_socktype = SOCK_STREAM;
  ai->ai_protocol = IPPROTO_TCP;
  ai->ai_addrlen = sizeof(*sa);
  ai->ai_addr = (struct sockaddr*)sa;
  if (hints && (hints->ai_flags & AI_CANONNAME) && node) ai->ai_canonname = strdup(node);
  *res = ai;
  return 0;
}

/* gethostbyname*_r do glibc (devolvem int). O NSPR do Firefox usa estes:
 * sem IPv6 (o socket AF_INET6 falha) ele nem chama o getaddrinfo. */
extern int h_errno;
#define HOST_NOT_FOUND_K 1
#define NO_RECOVERY_K 3

static int host_lookup(const char* name, uint32_t* ip) {
  unsigned got = 0;
  if (!name || !*name) return -1;
  if (parse_ipv4(name, ip)) return 0;
  if (strcmp(name, "localhost") == 0) {
    *ip = 0x7F000001u;
    return 0;
  }
  if (!k_net_ready() || k_dns(name, &got) != 0 || got == 0) return -1;
  *ip = got;
  return 0;
}

/* Monta o hostent em buf: endereco, lista de enderecos, aliases vazios, nome. */
static int fill_hostent(const char* name, uint32_t ip, struct hostent* he, char* buf,
                        size_t len) {
  size_t nlen = strlen(name) + 1;
  char** list;
  char** aliases;
  uint8_t* addr;
  uintptr_t p = ((uintptr_t)buf + 7u) & ~(uintptr_t)7u;
  size_t need = (p - (uintptr_t)buf) + 3 * sizeof(char*) + 8 + nlen;
  if (need > len) return -1;
  list = (char**)p;
  aliases = list + 2;
  addr = (uint8_t*)(aliases + 1);
  addr[0] = (uint8_t)(ip >> 24);
  addr[1] = (uint8_t)(ip >> 16);
  addr[2] = (uint8_t)(ip >> 8);
  addr[3] = (uint8_t)ip;
  list[0] = (char*)addr;
  list[1] = NULL;
  aliases[0] = NULL;
  memcpy(addr + 8, name, nlen);
  he->h_name = (char*)(addr + 8);
  he->h_aliases = aliases;
  he->h_addrtype = AF_INET;
  he->h_length = 4;
  he->h_addr_list = list;
  return 0;
}

int gethostbyname2_r(const char* name, int af, struct hostent* ret, char* buf, size_t buflen,
                     struct hostent** result, int* herr) {
  uint32_t ip;
  *result = NULL;
  if (af != AF_INET) {
    if (herr) *herr = HOST_NOT_FOUND_K;
    return EAFNOSUPPORT;
  }
  if (host_lookup(name, &ip) != 0) {
    if (herr) *herr = HOST_NOT_FOUND_K;
    return ENOENT;
  }
  if (fill_hostent(name, ip, ret, buf, buflen) != 0) {
    if (herr) *herr = NO_RECOVERY_K;
    return ERANGE;
  }
  if (herr) *herr = 0;
  *result = ret;
  return 0;
}

int gethostbyname_r(const char* name, struct hostent* ret, char* buf, size_t buflen,
                     struct hostent** result, int* herr) {
  return gethostbyname2_r(name, AF_INET, ret, buf, buflen, result, herr);
}

struct hostent* gethostbyname2(const char* name, int af) {
  SODOS_BIG_GUARD;
  static struct hostent he;
  static char buf[512];
  struct hostent* r = NULL;
  int err = 0;
  gethostbyname2_r(name, af, &he, buf, sizeof(buf), &r, &err);
  h_errno = err;
  return r;
}

struct hostent* gethostbyname(const char* name) { return gethostbyname2(name, AF_INET); }

void freeaddrinfo(struct addrinfo* ai) {
  while (ai) {
    struct addrinfo* next = ai->ai_next;
    free(ai->ai_canonname);
    free(ai);
    ai = next;
  }
}

const char* gai_strerror(int e) {
  switch (e) {
    case EAI_NONAME: return "nome nao encontrado";
    case EAI_FAMILY: return "familia de endereco nao suportada (so IPv4)";
    case EAI_MEMORY: return "sem memoria";
    default: return "erro de getaddrinfo";
  }
}

#endif /* LP64 */
