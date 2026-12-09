/*
 * wtls.c - o cliente TLS do SODOS (c_compiler/tls, o mesmo da TLS.DLL)
 * dentro do WINE.DLL, para o WinHTTP (winhttp.c).
 *
 *  - memoria do motor no heap do processo (tls_port_*): o static e o malloc
 *    da libc do WINE.DLL sao de todos os processos;
 *  - raizes: as do D:\SODOS\CACERT.PEM (a loja ROOT do crypt.c), numa
 *    x509_store por processo;
 *  - transporte: TCP sobre k_sock_*, com os tempos do WinHTTP e cancelamento.
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"
#include "wtls.h"

/* ---------- memoria do motor ---------- */
void* tls_port_malloc(size_t n) { return k_malloc((unsigned)n); }
void* tls_port_realloc(void* p, size_t n) {
  return p ? k_realloc(p, (unsigned)n) : k_malloc((unsigned)n);
}
void tls_port_free(void* p) {
  if (p) k_free(p);
}

/* ---------- raizes ---------- */
static void add_root(void* u, const uint8_t* der, DWORD len) {
  x509_store_add((x509_store*)u, der, (int)len);
}
const x509_store* wtls_roots(void) {
  struct wproc* p = wp();
  if (p->tls_roots) return (const x509_store*)p->tls_roots;
  wglock(&p->tls_roots_lock);
  if (!p->tls_roots) {
    x509_store* s = x509_store_new();
    if (s) {
      wcacert_each(add_root, s);
      if (!x509_store_count(s)) wlog("winhttp: sem raizes para o TLS (falta D:\\SODOS\\CACERT.PEM?)", 0);
      else if (wine_debug) wlogx("winhttp: raizes do TLS ", (uint64_t)x509_store_count(s));
    }
    p->tls_roots = s;
  }
  wgunlock(&p->tls_roots_lock);
  return (const x509_store*)p->tls_roots;
}

/* So o WINE_TLS_NOVERIFY. O WINE_NOVERIFY (sig.c, crypt.c) existe porque
 * aquelas assinaturas nao tem como ser conferidas, e o AUTOEXEC o liga para
 * o sistema todo; aqui o certificado e conferido de verdade, e seguir a
 * variavel geral desligaria o HTTPS de todo programa sem ninguem pedir. */
int wtls_noverify(void) {
  char v[8];
  return k_getenv("WINE_TLS_NOVERIFY", v, (int)sizeof(v)) > 0 && v[0] == '1';
}

/* ---------- TCP ---------- */
static void net_wait(int ms) {
  static volatile int w;
  k_net_pump();
  k_futex_wait(&w, 0, ms);
}

static int parse_ip4(const char* s, unsigned* ip) {
  unsigned v = 0, part = 0;
  int dots = 0, digits = 0;
  for (;; s++) {
    if (*s >= '0' && *s <= '9') {
      part = part * 10 + (unsigned)(*s - '0');
      if (part > 255 || ++digits > 3) return 0;
    } else if (*s == '.' || !*s) {
      if (!digits) return 0;
      v = (v << 8) | part;
      part = 0;
      digits = 0;
      if (!*s) break;
      if (++dots > 3) return 0;
    } else {
      return 0;
    }
  }
  if (dots != 3) return 0;
  *ip = v;
  return 1;
}

/* uma consulta por vez e ate 3 tentativas, como o getaddrinfo do net.c */
static int resolve(const char* host, unsigned* ip) {
  static volatile int dns_lock;
  int tries, rc = -1;
  if (parse_ip4(host, ip)) return 0;
  if (strcmp(host, "localhost") == 0) {
    *ip = 0x7F000001u;
    return 0;
  }
  for (tries = 0; tries < 3 && rc != 0; tries++) {
    wglock(&dns_lock);
    rc = k_dns(host, ip);
    wgunlock(&dns_lock);
  }
  return rc;
}

static int cancelled(const struct wtcp* t) { return t->cancel && *t->cancel; }

int wtcp_connect(struct wtcp* t, const char* host, int port, int resolve_ms, int connect_ms) {
  unsigned ip;
  uint64_t t0;
  (void)resolve_ms; /* o k_dns tem o tempo dele */
  t->k = 0;
  t->timed_out = 0;
  if (resolve(host, &ip) != 0) return 12007; /* ERROR_WINHTTP_NAME_NOT_RESOLVED */
  if (cancelled(t)) return 12017;
  t->k = k_sock_connect(ip, port);
  if (t->k <= 0) {
    t->k = 0;
    return 12029; /* ERROR_WINHTTP_CANNOT_CONNECT */
  }
  t0 = wnow_ms();
  for (;;) {
    int st = k_sock_poll(t->k);
    if (st & 8) return 0;
    if (st & 4) break;
    if (cancelled(t)) {
      wtcp_close(t);
      return 12017; /* ERROR_WINHTTP_OPERATION_CANCELLED */
    }
    if (connect_ms > 0 && wnow_ms() - t0 > (uint64_t)connect_ms) {
      wtcp_close(t);
      return 12002; /* ERROR_WINHTTP_TIMEOUT */
    }
    net_wait(2);
  }
  wtcp_close(t);
  return 12029;
}

int wtcp_send(void* u, const void* data, int len) {
  struct wtcp* t = (struct wtcp*)u;
  const char* p = (const char*)data;
  int left = len;
  uint64_t t0 = wnow_ms();
  t->timed_out = 0;
  if (!t->k) return -1;
  while (left > 0) {
    int r = k_sock_send(t->k, p, left);
    if (r > 0) {
      p += r;
      left -= r;
      t0 = wnow_ms();
      continue;
    }
    if (r != -1) return -1; /* -2: erro */
    if (cancelled(t)) return -3;
    if (t->send_ms > 0 && wnow_ms() - t0 > (uint64_t)t->send_ms) {
      t->timed_out = 1;
      return -1;
    }
    net_wait(1);
  }
  return len;
}

int wtcp_recv(void* u, void* data, int cap) {
  struct wtcp* t = (struct wtcp*)u;
  uint64_t t0 = wnow_ms();
  t->timed_out = 0;
  if (!t->k) return -1;
  for (;;) {
    int r = k_sock_recv(t->k, data, cap, 0);
    if (r >= 0) return r; /* 0: o outro lado fechou */
    if (r != -1) return -1;
    if (cancelled(t)) return -3;
    if (t->recv_ms > 0 && wnow_ms() - t0 > (uint64_t)t->recv_ms) {
      t->timed_out = 1;
      return -1;
    }
    net_wait(1);
  }
}

void wtcp_close(struct wtcp* t) {
  if (t->k) k_sock_close(t->k);
  t->k = 0;
}

int wtcp_timed_out(const struct wtcp* t) { return t->timed_out; }
