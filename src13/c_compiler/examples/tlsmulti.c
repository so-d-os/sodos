/* tlsmulti.c - teste da interface reentrante da TLS.DLL: varias conexoes
 * abertas ao mesmo tempo, sobre k_sock_* (nao sobre o k_tcp unico), com as
 * respostas lidas intercaladas. cc tlsmulti.c tls.dll
 * Uso: tlsmulti [host[:porta] ...]   (padrao: alguns sites) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <so.h>
#include <tls.h>

#define MAXC 8
#define TIMEOUT_MS 20000

typedef struct {
  const char* host;
  char name[200];
  int port;
  int sock;
  tls_conn* tls;
  int total;
  int done;
  char status[64];
} conn;

static int wait_sock(int h, int bits) {
  unsigned t0 = k_ms();
  for (;;) {
    int st = k_sock_poll(h);
    if (st & 4) return -1;
    if (st & bits) return 0;
    if (k_ms() - t0 > TIMEOUT_MS) return -1;
    k_net_pump();
    k_yield();
  }
}

static int io_send(void* u, const void* data, int len) {
  conn* c = (conn*)u;
  const char* p = (const char*)data;
  int left = len;
  while (left > 0) {
    int r = k_sock_send(c->sock, p, left);
    if (r == -1) {
      if (wait_sock(c->sock, 2) < 0) return -1;
      continue;
    }
    if (r < 0) return -1;
    p += r;
    left -= r;
  }
  return len;
}

static int io_recv(void* u, void* data, int cap) {
  conn* c = (conn*)u;
  for (;;) {
    int r = k_sock_recv(c->sock, data, cap, 0);
    if (r >= 0) return r;
    if (r != -1) return -1;
    if (wait_sock(c->sock, 1) < 0) {
      /* pode ter fechado: mais uma leitura decide */
      r = k_sock_recv(c->sock, data, cap, 0);
      return r >= 0 ? r : -1;
    }
  }
}

int main(int argc, char** argv) {
  static const char* defs[] = { "example.com", "www.microsoft.com", "officecdn.microsoft.com",
                                "www.google.com" };
  conn cs[MAXC];
  int n = 0, i, left, ok = 0;
  unsigned char rnd[16];
  const x509_store* roots = x509_default_roots();
  memset(cs, 0, sizeof(cs));
  for (i = 1; i < argc && n < MAXC; i++) cs[n++].host = argv[i];
  if (!n)
    for (i = 0; i < 4; i++) cs[n++].host = defs[i];

  tls_random(rnd, 16);
  printf("tls_random:");
  for (i = 0; i < 16; i++) printf(" %02x", rnd[i]);
  printf("\nraizes: %d\n", x509_store_count(roots));

  /* conecta e faz o handshake de todas; as anteriores continuam abertas */
  for (i = 0; i < n; i++) {
    conn* c = &cs[i];
    unsigned ip;
    unsigned t0 = k_ms();
    char* colon;
    strncpy(c->name, c->host, sizeof(c->name) - 1);
    colon = strchr(c->name, ':');
    c->port = 443;
    if (colon) {
      *colon = 0;
      c->port = atoi(colon + 1);
    }
    c->host = c->name;
    if (k_dns(c->host, &ip) != 0) {
      printf("%s: DNS falhou\n", c->host);
      c->done = 1;
      continue;
    }
    c->sock = k_sock_connect(ip, c->port);
    if (c->sock <= 0 || wait_sock(c->sock, 8) < 0) {
      printf("%s: TCP falhou\n", c->host);
      c->done = 1;
      continue;
    }
    c->tls = tls_new(c->host, io_send, io_recv, c, roots);
    if (!c->tls || tls_handshake(c->tls) != 0) {
      printf("%s: TLS falhou: %s\n", c->host, c->tls ? tls_conn_error(c->tls) : "sem memoria");
      c->done = 1;
      continue;
    }
    {
      int cl = 0;
      tls_peer_cert(c->tls, &cl);
      printf("%s: TLS %s em %u ms, %s, certificado %d bytes\n", c->host,
             tls_conn_version(c->tls) == 0x0304 ? "1.3" : "1.2", k_ms() - t0,
             tls_conn_security(c->tls), cl);
    }
  }

  /* manda os pedidos de todas antes de ler qualquer resposta */
  for (i = 0; i < n; i++) {
    char req[300];
    conn* c = &cs[i];
    if (c->done) continue;
    snprintf(req, sizeof(req),
             "GET / HTTP/1.1\r\nHost: %s\r\nUser-Agent: SO-tlsmulti/1.0\r\nConnection: close\r\n\r\n",
             c->host);
    if (tls_write(c->tls, req, (int)strlen(req)) < 0) {
      printf("%s: envio falhou: %s\n", c->host, tls_conn_error(c->tls));
      c->done = 1;
    }
  }

  /* le em rodizio, um pedaco de cada vez */
  do {
    left = 0;
    for (i = 0; i < n; i++) {
      conn* c = &cs[i];
      char buf[2048];
      int r;
      if (c->done) continue;
      r = tls_read(c->tls, buf, (int)sizeof(buf) - 1);
      if (r > 0) {
        if (!c->total) {
          char* e;
          buf[r] = 0;
          e = strstr(buf, "\r\n");
          if (e) *e = 0;
          strncpy(c->status, buf, sizeof(c->status) - 1);
        }
        c->total += r;
        left = 1;
      } else {
        if (r < 0) printf("%s: leitura falhou: %s\n", c->host, tls_conn_error(c->tls));
        c->done = 1;
      }
    }
  } while (left);

  for (i = 0; i < n; i++) {
    conn* c = &cs[i];
    if (c->tls) {
      if (c->total) {
        printf("%s: \"%s\", %d bytes\n", c->host, c->status, c->total);
        ok++;
      }
      tls_shutdown(c->tls);
      tls_free(c->tls);
    }
    if (c->sock > 0) k_sock_close(c->sock);
  }
  printf("%d de %d responderam\n", ok, n);
  return ok == n ? 0 : 1;
}
