/*
 * winhttp.c - WinHTTP: HTTP/1.1 e HTTPS de verdade (TLS do SODOS, wtls.c).
 *
 * Sessao (WinHttpOpen) -> conexao (WinHttpConnect: host e porta) -> pedido
 * (WinHttpOpenRequest). Cada um e um OBJ_HTTP com struct whttp em p1; o
 * filho segura uma referencia do pai. As conexoes TCP/TLS ociosas ficam na
 * sessao e sao reaproveitadas (keep-alive) por host:porta:seguro.
 *
 * Modo sincrono completo. WINHTTP_FLAG_ASYNC ainda roda sincrono e nao manda
 * as notificacoes de fim (etapa 3 do docs/08-winhttp-tls.md); as
 * intermediarias (conectando, enviando, recebendo, redirecionando,
 * HANDLE_CLOSING) ja saem pela notify().
 *
 * Sem proxy e sem autenticacao (como uma rede direta). Sem
 * Accept-Encoding: o servidor manda o corpo sem compressao.
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"
#include "wtls.h"

#define WH_SESSION 1
#define WH_CONNECT 2
#define WH_REQUEST 3

/* erros */
#define E_TIMEOUT 12002
#define E_INTERNAL 12004
#define E_INVALID_URL 12005
#define E_BAD_SCHEME 12006
#define E_INVALID_OPTION 12009
#define E_CANCELLED 12017
#define E_BAD_HANDLE_TYPE 12018
#define E_BAD_HANDLE_STATE 12019
#define E_CONNECTION 12030
#define E_BEFORE_SEND 12101
#define E_HEADER_NOT_FOUND 12150
#define E_BAD_RESPONSE 12152
#define E_INVALID_HEADER 12153
#define E_INVALID_QUERY 12154
#define E_HEADER_EXISTS 12155
#define E_REDIRECT 12156
#define E_SECURE_FAILURE 12175
#define E_HEADER_OVERFLOW 12182
#define E_INSUFFICIENT 122
#define E_INVALID_PARAM 87
#define E_INVALID_OPERATION 4317

/* notificacoes (WINHTTP_CALLBACK_STATUS_*; a mascara usa os mesmos bits) */
#define N_RESOLVING 0x1
#define N_RESOLVED 0x2
#define N_CONNECTING 0x4
#define N_CONNECTED 0x8
#define N_SENDING 0x10
#define N_SENT 0x20
#define N_RECEIVING 0x40
#define N_RECEIVED 0x80
#define N_HANDLE_CREATED 0x400
#define N_HANDLE_CLOSING 0x800
#define N_REDIRECT 0x4000
#define N_SECURE_FAILURE 0x10000

/* SECURITY_FLAG_* */
#define SF_SECURE 0x1
#define SF_IGNORE_UNKNOWN_CA 0x100
#define SF_IGNORE_WRONG_USAGE 0x200
#define SF_IGNORE_CN 0x1000
#define SF_IGNORE_DATE 0x2000
#define SF_STRENGTH_STRONG 0x20000000
/* WINHTTP_CALLBACK_STATUS_FLAG_* do SECURE_FAILURE */
#define CF_INVALID_CA 0x4
#define CF_DATE 0x8
#define CF_CN 0x10

typedef void(WINAPI* wh_callback)(HANDLE h, uintptr_t ctx, DWORD status, void* info, DWORD len);

struct wh_opts {
  int resolve_ms, connect_ms, send_ms, recv_ms;
  DWORD redirect_policy; /* 0 nunca, 1 nao de https para http (padrao), 2 sempre */
  DWORD max_redirects;
  DWORD disable;         /* WINHTTP_DISABLE_* (2 = redirecionamentos) */
  DWORD security_flags;  /* SECURITY_FLAG_IGNORE_* */
};

struct wconn {
  struct wconn* next;
  char host[256];
  int port, secure;
  struct wtcp tcp;
  tls_conn* tls;
  uint8_t buf[16384];
  int pos, len;
  uint64_t idle_since;
  int used; /* ja serviu um pedido (pode ter sido fechada pelo servidor) */
};

struct whttp {
  int kind;
  HANDLE self;
  struct wobj* obj;
  struct wobj* parent; /* referencia do pai */
  struct whttp* sess;
  uintptr_t ctx;
  wh_callback cb;
  DWORD cb_mask;
  struct wh_opts o;
  volatile int cancel;
  /* sessao */
  char* agent;
  DWORD open_flags;
  volatile int pool_lock;
  struct wconn* pool;
  /* conexao */
  char* host;
  int port; /* 0 = padrao do esquema */
  /* pedido */
  char* verb;
  char* path;
  char* version;
  DWORD req_flags;
  char* req_headers; /* "Nome: valor\r\n"... */
  int rh_len, rh_cap;
  char* r_host;
  int r_port, r_secure;
  struct wconn* c;
  int state;           /* 0 aberto, 1 enviado, 2 cabecalhos lidos, 3 corpo lido */
  uint8_t* body;       /* dados do SendRequest, para repetir num redirecionamento */
  DWORD body_len, total_len, written;
  DWORD cert_fail;     /* CF_* da ultima falha de certificado */
  /* resposta */
  int status;
  char* raw;           /* linha de status + campos, com \r\n, terminado em \r\n\r\n */
  int raw_len;
  int body_mode;       /* 0 sem corpo, 1 Content-Length, 2 chunked, 3 ate fechar */
  uint64_t remain;
  int chunk_state;     /* 0 tamanho, 1 dados, 2 CRLF, 3 fim */
  int eof, keep_alive, redirects;
  uint8_t* dbuf;       /* corpo ja decodificado (QueryDataAvailable) */
  int dpos, dlen;
  char* url;           /* URL atual */
};

/* ---------- utilitarios ---------- */
static char* sdup(const char* s) {
  size_t n;
  char* d;
  if (!s) return 0;
  n = strlen(s);
  d = (char*)k_malloc((unsigned)n + 1);
  if (d) memcpy(d, s, n + 1);
  return d;
}
static void sfree(char** p) {
  if (*p) k_free(*p);
  *p = 0;
}
static int wlen(const wchar16* s) {
  int n = 0;
  if (!s) return 0;
  while (s[n]) n++;
  return n;
}
/* UTF-16 (n < 0: ate o NUL) para UTF-8 */
static char* w2u(const wchar16* s, int n) {
  wchar16* t;
  char* r;
  if (!s) return 0;
  if (n < 0) return wdup16to8(s);
  t = (wchar16*)k_malloc((unsigned)(n + 1) * 2);
  if (!t) return 0;
  memcpy(t, s, (size_t)n * 2);
  t[n] = 0;
  r = wdup16to8(t);
  k_free(t);
  return r;
}
static int ieq(const char* a, const char* b, int n) {
  int i;
  for (i = 0; i < n; i++) {
    char x = a[i], y = b[i];
    if (x >= 'A' && x <= 'Z') x += 32;
    if (y >= 'A' && y <= 'Z') y += 32;
    if (x != y) return 0;
    if (!x) return 1;
  }
  return 1;
}
static int istr_eq(const char* a, const char* b) { return strlen(a) == strlen(b) && ieq(a, b, (int)strlen(a)); }
static void put_dec(char* d, uint64_t v) {
  char t[24];
  int k = 0, i;
  do {
    t[k++] = (char)('0' + v % 10);
    v /= 10;
  } while (v);
  for (i = 0; i < k; i++) d[i] = t[k - 1 - i];
  d[k] = 0;
}

/* buffer que cresce */
struct sbuf {
  char* p;
  int n, cap;
};
static int sb_add(struct sbuf* b, const char* s, int n) {
  if (n < 0) n = (int)strlen(s);
  if (b->n + n + 1 > b->cap) {
    int cap = b->cap ? b->cap * 2 : 512;
    char* np;
    while (cap < b->n + n + 1) cap *= 2;
    np = (char*)(b->p ? k_realloc(b->p, (unsigned)cap) : k_malloc((unsigned)cap));
    if (!np) return -1;
    b->p = np;
    b->cap = cap;
  }
  memcpy(b->p + b->n, s, (size_t)n);
  b->n += n;
  b->p[b->n] = 0;
  return 0;
}

/* ---------- handles ---------- */
static struct whttp* wh_of(HANDLE h, int kind, struct wobj** po) {
  struct wobj* o = wh_get(h, OBJ_HTTP);
  struct whttp* w;
  if (!o || !o->p1) {
    wset_lasterr(6); /* ERROR_INVALID_HANDLE */
    return 0;
  }
  w = (struct whttp*)o->p1;
  if (kind && w->kind != kind) {
    wset_lasterr(E_BAD_HANDLE_TYPE);
    return 0;
  }
  /* segura o objeto durante a chamada: outro thread pode fechar o handle */
  wlock();
  o->refs++;
  wunlock();
  *po = o;
  return w;
}
static void wh_done(struct wobj* o) { wobj_unref(o); }

/* Sessao assincrona: nada ate a etapa 3. O callback do OfficeSetup.exe
 * recebia RESOLVING/CONNECTING de dentro do proprio WinHttpSendRequest (aqui
 * ainda sincrono), antes de montar o estado dele, e lia um ponteiro nulo. */
static void notify(struct whttp* w, DWORD status, void* info, DWORD len) {
  if (w->sess->open_flags & 0x10000000) return;
  if (w->cb && (w->cb_mask & status)) {
    if (wine_debug) {
      wlogx("winhttp: callback status ", status);
      wlogx("  tipo ", (uint64_t)w->kind);
      wlogx("  contexto ", (uint64_t)w->ctx);
    }
    w->cb(w->self, w->ctx, status, info, len);
  }
}

static struct whttp* wh_new_child(struct whttp* parent, struct wobj* pobj, int kind) {
  struct wobj* o = wobj_new(OBJ_HTTP);
  struct whttp* w = (struct whttp*)wzalloc(sizeof(struct whttp));
  if (!o || !w) {
    if (o) k_free(o);
    if (w) k_free(w);
    wset_lasterr(8);
    return 0;
  }
  w->kind = kind;
  w->obj = o;
  o->p1 = w;
  if (parent) {
    w->sess = parent->sess;
    w->ctx = parent->ctx;
    w->cb = parent->cb;
    w->cb_mask = parent->cb_mask;
    w->o = parent->o;
    w->parent = pobj;
    wlock();
    pobj->refs++;
    wunlock();
  } else {
    w->sess = w;
    w->o.connect_ms = 60000;
    w->o.send_ms = 30000;
    w->o.recv_ms = 30000;
    w->o.redirect_policy = 1;
    w->o.max_redirects = 10;
  }
  w->self = wh_new(o);
  if (!w->self) {
    o->p1 = 0;
    if (w->parent) wobj_unref(w->parent);
    k_free(w);
    k_free(o);
    wset_lasterr(8);
    return 0;
  }
  return w;
}

/* ---------- conexoes ---------- */
static void conn_free(struct wconn* c) {
  if (!c) return;
  if (c->tls) {
    tls_shutdown(c->tls);
    tls_free(c->tls);
  }
  wtcp_close(&c->tcp);
  k_free(c);
}

/* motivo da recusa do certificado -> CF_*; e se as flags do pedido aceitam */
static DWORD cert_cause(const char* why) {
  if (strstr(why, "nome nao confere")) return CF_CN;
  if (strstr(why, "fora da validade")) return CF_DATE;
  return CF_INVALID_CA;
}
static int cert_ignored(DWORD cause, DWORD flags) {
  if (cause == CF_CN) return (flags & SF_IGNORE_CN) != 0;
  if (cause == CF_DATE) return (flags & SF_IGNORE_DATE) != 0;
  return (flags & SF_IGNORE_UNKNOWN_CA) != 0;
}

static int conn_err(struct wconn* c, struct whttp* r) {
  if (r->cancel) return E_CANCELLED;
  if (wtcp_timed_out(&c->tcp)) return E_TIMEOUT;
  return E_CONNECTION;
}

/* abre ou reaproveita; 0 ou erro do WinHTTP */
static int conn_open(struct whttp* r) {
  struct whttp* s = r->sess;
  struct wconn *c = 0, **pp;
  int err;
  wglock(&s->pool_lock);
  for (pp = &s->pool; *pp; pp = &(*pp)->next) {
    struct wconn* x = *pp;
    if (x->port == r->r_port && x->secure == r->r_secure && istr_eq(x->host, r->r_host)) {
      *pp = x->next;
      c = x;
      break;
    }
  }
  wgunlock(&s->pool_lock);
  if (c) {
    /* ociosa ha mais de um minuto: o servidor ja deve ter fechado */
    if (wnow_ms() - c->idle_since > 60000) {
      conn_free(c);
      c = 0;
    } else {
      c->next = 0;
      c->tcp.cancel = &r->cancel;
      c->tcp.send_ms = r->o.send_ms;
      c->tcp.recv_ms = r->o.recv_ms;
      r->c = c;
      return 0;
    }
  }
  c = (struct wconn*)wzalloc(sizeof(struct wconn));
  if (!c) return 8;
  strncpy(c->host, r->r_host, sizeof(c->host) - 1);
  c->port = r->r_port;
  c->secure = r->r_secure;
  c->tcp.cancel = &r->cancel;
  c->tcp.send_ms = r->o.send_ms;
  c->tcp.recv_ms = r->o.recv_ms;
  notify(r, N_RESOLVING, 0, 0);
  notify(r, N_CONNECTING, 0, 0);
  err = wtcp_connect(&c->tcp, c->host, c->port, r->o.resolve_ms, r->o.connect_ms);
  if (err) {
    if (err != E_CANCELLED) wlog("winhttp: nao conectou em ", c->host);
    k_free(c);
    return err;
  }
  notify(r, N_CONNECTED, 0, 0);
  if (c->secure) {
    int hr;
    c->tls = tls_new(c->host, wtcp_send, wtcp_recv, &c->tcp, wtls_roots());
    if (!c->tls) {
      conn_free(c);
      return 8;
    }
    hr = tls_handshake(c->tls);
    if (hr != 0) {
      int e = hr == -3 ? E_CANCELLED : wtcp_timed_out(&c->tcp) ? E_TIMEOUT : E_SECURE_FAILURE;
      if (e == E_SECURE_FAILURE) {
        wlog("winhttp: TLS falhou com ", c->host);
        wlog("  motivo: ", tls_conn_error(c->tls));
      }
      conn_free(c);
      return e;
    }
    if (!tls_conn_cert_ok(c->tls)) {
      const char* why = tls_conn_security(c->tls);
      DWORD cause = cert_cause(why);
      if (!cert_ignored(cause, r->o.security_flags) && wtls_noverify()) {
        wlog("winhttp: certificado ruim aceito por WINE_TLS_NOVERIFY=1: ", c->host);
      } else if (!cert_ignored(cause, r->o.security_flags)) {
        wlog("winhttp: certificado recusado: ", c->host);
        wlog("  ", why);
        r->cert_fail = cause;
        notify(r, N_SECURE_FAILURE, &r->cert_fail, sizeof(DWORD));
        conn_free(c);
        return E_SECURE_FAILURE;
      }
    }
  }
  r->c = c;
  return 0;
}

/* devolve a conexao: para a sessao se o corpo acabou e da para reaproveitar */
static void conn_release(struct whttp* r, int reuse) {
  struct wconn* c = r->c;
  struct whttp* s = r->sess;
  int n = 0;
  struct wconn* x;
  if (!c) return;
  r->c = 0;
  if (!reuse || c->pos != c->len) {
    conn_free(c);
    return;
  }
  c->tcp.cancel = 0;
  c->idle_since = wnow_ms();
  c->used = 1;
  wglock(&s->pool_lock);
  for (x = s->pool; x; x = x->next) n++;
  if (n < 8) {
    c->next = s->pool;
    s->pool = c;
    c = 0;
  }
  wgunlock(&s->pool_lock);
  if (c) conn_free(c);
}

static int conn_write(struct wconn* c, const void* d, int n) {
  int r = c->tls ? tls_write(c->tls, d, n) : wtcp_send(&c->tcp, d, n);
  return r == n ? 0 : -1;
}

/* le mais bytes; >0 lidos, 0 fim, <0 erro */
static int conn_fill(struct wconn* c) {
  int r;
  if (c->pos == c->len) c->pos = c->len = 0;
  if (c->len == (int)sizeof(c->buf)) {
    if (!c->pos) return -1; /* linha grande demais */
    memmove(c->buf, c->buf + c->pos, (size_t)(c->len - c->pos));
    c->len -= c->pos;
    c->pos = 0;
  }
  r = c->tls ? tls_read(c->tls, c->buf + c->len, (int)sizeof(c->buf) - c->len)
             : wtcp_recv(&c->tcp, c->buf + c->len, (int)sizeof(c->buf) - c->len);
  if (r > 0) c->len += r;
  return r;
}

/* uma linha sem o \r\n; devolve o tamanho, -1 erro, -2 fim antes da linha */
static int conn_line(struct wconn* c, char* out, int max) {
  for (;;) {
    int i;
    for (i = c->pos; i < c->len; i++)
      if (c->buf[i] == '\n') {
        int n = i - c->pos;
        if (n > 0 && c->buf[i - 1] == '\r') n--;
        if (n >= max) return -1;
        memcpy(out, c->buf + c->pos, (size_t)n);
        out[n] = 0;
        c->pos = i + 1;
        return n;
      }
    i = conn_fill(c);
    if (i == 0) return -2;
    if (i < 0) return -1;
  }
}

/* ---------- URL ---------- */
static char* make_url(int secure, const char* host, int port, const char* path) {
  struct sbuf b = {0, 0, 0};
  char num[12];
  sb_add(&b, secure ? "https://" : "http://", -1);
  sb_add(&b, host, -1);
  if (port != (secure ? 443 : 80)) {
    put_dec(num, (uint64_t)port);
    sb_add(&b, ":", 1);
    sb_add(&b, num, -1);
  }
  sb_add(&b, path, -1);
  return b.p;
}

/* caminho do OpenRequest: UTF-8, '/' no inicio, espacos e nao-ASCII com %XX */
static char* escape_path(const char* s, DWORD flags) {
  static const char hx[] = "0123456789ABCDEF";
  struct sbuf b = {0, 0, 0};
  const unsigned char* p = (const unsigned char*)(s ? s : "/");
  int in_query = 0;
  if (*p != '/' && *p != '*' && !(p[0] == 'h' && strstr((const char*)p, "://"))) sb_add(&b, "/", 1);
  for (; *p; p++) {
    char e[3];
    if (*p == '?') in_query = 1;
    if (*p == '#') break;
    if ((*p == ' ' || *p >= 0x80) && !(flags & 0x40) && !(in_query && (flags & 0x80))) {
      e[0] = '%';
      e[1] = hx[*p >> 4];
      e[2] = hx[*p & 15];
      sb_add(&b, e, 3);
    } else {
      sb_add(&b, (const char*)p, 1);
    }
  }
  if (!b.p) sb_add(&b, "/", 1);
  return b.p;
}

/* Location: absoluta, "//host/...", "/caminho" ou relativa ao diretorio */
static int follow_location(struct whttp* r, const char* loc) {
  const char* p = loc;
  int secure = r->r_secure, port = r->r_port;
  char host[256];
  char* path;
  strncpy(host, r->r_host, sizeof(host) - 1);
  host[sizeof(host) - 1] = 0;
  if (ieq(p, "https://", 8) || ieq(p, "http://", 7) || (p[0] == '/' && p[1] == '/')) {
    const char *h, *e;
    int n;
    if (p[0] == '/') h = p + 2;
    else {
      secure = (p[4] == 's' || p[4] == 'S');
      h = p + (secure ? 8 : 7);
    }
    port = secure ? 443 : 80;
    for (e = h; *e && *e != '/' && *e != '?' && *e != '#'; e++) {
    }
    n = (int)(e - h);
    {
      const char* colon = 0;
      const char* q;
      for (q = h; q < e; q++)
        if (*q == ':') colon = q;
      if (colon) {
        port = 0;
        for (q = colon + 1; q < e && *q >= '0' && *q <= '9'; q++) port = port * 10 + (*q - '0');
        n = (int)(colon - h);
      }
    }
    if (n <= 0 || n >= (int)sizeof(host)) return E_REDIRECT;
    memcpy(host, h, (size_t)n);
    host[n] = 0;
    path = escape_path(*e ? e : "/", 0);
  } else if (p[0] == '/') {
    path = escape_path(p, 0);
  } else {
    /* relativa: troca o ultimo segmento do caminho atual */
    struct sbuf b = {0, 0, 0};
    const char* cur = r->path;
    const char* q = strchr(cur, '?');
    const char* last = q ? q : cur + strlen(cur);
    while (last > cur && last[-1] != '/') last--;
    if (last > cur) sb_add(&b, cur, (int)(last - cur));
    else sb_add(&b, "/", 1);
    sb_add(&b, p, -1);
    path = escape_path(b.p, 0);
    k_free(b.p);
  }
  if (!path) return 8;
  if (r->o.redirect_policy == 1 && r->r_secure && !secure) {
    k_free(path);
    return -1; /* https -> http: o pedido fica com a resposta 3xx */
  }
  sfree(&r->r_host);
  r->r_host = sdup(host);
  r->r_port = port;
  r->r_secure = secure;
  sfree(&r->path);
  r->path = path;
  sfree(&r->url);
  r->url = make_url(secure, host, port, path);
  return 0;
}

/* ---------- cabecalhos ---------- */
/* procura o campo n (o index-esimo) nos cabecalhos crus; *v e *vl = valor */
static int hdr_find(const char* raw, const char* name, int index, const char** v, int* vl) {
  const char* p;
  int nl = (int)strlen(name), seen = 0;
  if (!raw) return 0;
  p = strstr(raw, "\r\n");
  while (p && p[2] && !(p[2] == '\r' && p[3] == '\n')) {
    const char* line = p + 2;
    const char* end = strstr(line, "\r\n");
    const char* colon = line;
    if (!end) break;
    while (colon < end && *colon != ':') colon++;
    if (colon < end && colon - line == nl && ieq(line, name, nl)) {
      if (seen == index) {
        const char* s = colon + 1;
        const char* e = end;
        while (s < e && (*s == ' ' || *s == '\t')) s++;
        while (e > s && (e[-1] == ' ' || e[-1] == '\t')) e--;
        *v = s;
        *vl = (int)(e - s);
        return 1;
      }
      seen++;
    }
    p = end;
  }
  return 0;
}

/* cabecalhos do pedido: "Nome: valor\r\n" com ADD/REPLACE/ADD_IF_NEW/COALESCE */
static int req_has(struct whttp* r, const char* name, int nl, char** at, int* len) {
  char* p = r->req_headers;
  while (p && *p) {
    char* e = strstr(p, "\r\n");
    char* colon = p;
    if (!e) break;
    while (colon < e && *colon != ':') colon++;
    if (colon - p == nl && ieq(p, name, nl)) {
      if (at) *at = p;
      if (len) *len = (int)(e + 2 - p);
      return 1;
    }
    p = e + 2;
  }
  return 0;
}
static int req_add_line(struct whttp* r, const char* line, int n, DWORD mods) {
  const char* colon = memchr(line, ':', (size_t)n);
  int nl;
  char* at;
  int al;
  struct sbuf b;
  if (!colon) return n ? E_INVALID_HEADER : 0;
  nl = (int)(colon - line);
  while (nl > 0 && line[nl - 1] == ' ') nl--;
  if (nl <= 0) return E_INVALID_HEADER;
  b.p = r->req_headers;
  b.n = r->rh_len;
  b.cap = r->rh_cap;
  if (req_has(r, line, nl, &at, &al)) {
    if (mods & 0x10000000) return E_HEADER_EXISTS; /* ADD_IF_NEW */
    if (mods & 0x80000000) {                        /* REPLACE */
      memmove(at, at + al, strlen(at + al) + 1);
      b.n -= al;
    } else if (mods & 0x41000000) { /* COALESCE (virgula ou ponto e virgula) */
      const char* val = colon + 1;
      char* e = strstr(at, "\r\n");
      struct sbuf t = {0, 0, 0};
      while (val < line + n && *val == ' ') val++;
      sb_add(&t, b.p, (int)(e - b.p));
      sb_add(&t, (mods & 0x01000000) ? "; " : ", ", 2);
      sb_add(&t, val, (int)(line + n - val));
      sb_add(&t, e, -1);
      k_free(b.p);
      r->req_headers = t.p;
      r->rh_len = t.n;
      r->rh_cap = t.cap;
      return 0;
    }
  } else if ((mods & 0x80000000) && !(mods & 0x20000000)) {
    return 0; /* REPLACE sem ADD de um que nao existe: nada */
  }
  /* REPLACE com valor vazio so remove */
  {
    const char* val = colon + 1;
    while (val < line + n && *val == ' ') val++;
    if ((mods & 0x80000000) && val == line + n) {
      r->req_headers = b.p;
      r->rh_len = b.n;
      return 0;
    }
  }
  sb_add(&b, line, n);
  sb_add(&b, "\r\n", 2);
  r->req_headers = b.p;
  r->rh_len = b.n;
  r->rh_cap = b.cap;
  return 0;
}
static int req_add_headers(struct whttp* r, const wchar16* h, int len, DWORD mods) {
  char* s = w2u(h, len < 0 || len == 0x7FFFFFFF || (DWORD)len == 0xFFFFFFFFu ? -1 : len);
  char* p;
  int err = 0;
  if (!s) return 0;
  p = s;
  while (*p) {
    char* e = p;
    while (*e && *e != '\r' && *e != '\n') e++;
    if (e > p) err = req_add_line(r, p, (int)(e - p), mods);
    if (err) break;
    while (*e == '\r' || *e == '\n') e++;
    p = e;
  }
  k_free(s);
  return err;
}

/* ---------- pedido e resposta ---------- */
static void response_reset(struct whttp* r) {
  sfree(&r->raw);
  r->raw_len = 0;
  r->status = 0;
  r->body_mode = 0;
  r->remain = 0;
  r->chunk_state = 0;
  r->eof = 0;
  r->keep_alive = 0;
  r->dpos = r->dlen = 0;
}

static int send_once(struct whttp* r) {
  struct sbuf b = {0, 0, 0};
  char num[24];
  int err;
  err = conn_open(r);
  if (err) return err;
  sb_add(&b, r->verb, -1);
  sb_add(&b, " ", 1);
  sb_add(&b, r->path, -1);
  sb_add(&b, " ", 1);
  sb_add(&b, r->version, -1);
  sb_add(&b, "\r\n", 2);
  if (!req_has(r, "Host", 4, 0, 0)) {
    sb_add(&b, "Host: ", -1);
    sb_add(&b, r->r_host, -1);
    if (r->r_port != (r->r_secure ? 443 : 80)) {
      put_dec(num, (uint64_t)r->r_port);
      sb_add(&b, ":", 1);
      sb_add(&b, num, -1);
    }
    sb_add(&b, "\r\n", 2);
  }
  if (r->sess->agent && r->sess->agent[0] && !req_has(r, "User-Agent", 10, 0, 0)) {
    sb_add(&b, "User-Agent: ", -1);
    sb_add(&b, r->sess->agent, -1);
    sb_add(&b, "\r\n", 2);
  }
  if (r->req_headers) sb_add(&b, r->req_headers, r->rh_len);
  if ((r->total_len || istr_eq(r->verb, "POST") || istr_eq(r->verb, "PUT")) &&
      !req_has(r, "Content-Length", 14, 0, 0) && !req_has(r, "Transfer-Encoding", 17, 0, 0)) {
    put_dec(num, (uint64_t)r->total_len);
    sb_add(&b, "Content-Length: ", -1);
    sb_add(&b, num, -1);
    sb_add(&b, "\r\n", 2);
  }
  if (!req_has(r, "Connection", 10, 0, 0)) sb_add(&b, "Connection: Keep-Alive\r\n", -1);
  sb_add(&b, "\r\n", 2);
  if (!b.p) return 8;
  notify(r, N_SENDING, 0, 0);
  err = conn_write(r->c, b.p, b.n) == 0 ? 0 : conn_err(r->c, r);
  if (!err && r->body_len) err = conn_write(r->c, r->body, (int)r->body_len) == 0 ? 0 : conn_err(r->c, r);
  k_free(b.p);
  if (!err) {
    DWORD sent = (DWORD)b.n + r->body_len;
    notify(r, N_SENT, &sent, sizeof(DWORD));
  }
  return err;
}

/* manda o pedido; uma conexao reaproveitada que o servidor ja fechou leva a
 * uma tentativa numa nova */
static int send_request(struct whttp* r) {
  int err;
  response_reset(r);
  r->written = r->body_len;
  err = send_once(r);
  if (err && err != E_CANCELLED && r->c && r->c->used) {
    conn_release(r, 0);
    err = send_once(r);
  }
  if (err) conn_release(r, 0);
  return err;
}

static int read_headers(struct whttp* r) {
  char* line = (char*)k_malloc(8192);
  struct sbuf b;
  int n, err = 0;
  if (!line) return 8;
  for (;;) {
    b.p = 0;
    b.n = b.cap = 0;
    n = conn_line(r->c, line, 8192);
    if (n < 0) {
      err = n == -2 ? E_CONNECTION : conn_err(r->c, r);
      break;
    }
    if (n < 12 || !ieq(line, "HTTP/", 5)) {
      err = E_BAD_RESPONSE;
      break;
    }
    sb_add(&b, line, n);
    sb_add(&b, "\r\n", 2);
    {
      const char* sp = strchr(line, ' ');
      r->status = 0;
      if (sp)
        for (sp++; *sp >= '0' && *sp <= '9'; sp++) r->status = r->status * 10 + (*sp - '0');
      r->keep_alive = ieq(line, "HTTP/1.1", 8);
    }
    for (;;) {
      n = conn_line(r->c, line, 8192);
      if (n < 0) {
        err = n == -2 ? E_CONNECTION : conn_err(r->c, r);
        break;
      }
      if (n == 0) break;
      if (b.n + n > 65536) {
        err = E_HEADER_OVERFLOW;
        break;
      }
      if ((line[0] == ' ' || line[0] == '\t') && b.n >= 2) { /* continuacao */
        b.n -= 2;
        sb_add(&b, " ", 1);
        sb_add(&b, line, n);
      } else {
        sb_add(&b, line, n);
      }
      sb_add(&b, "\r\n", 2);
    }
    if (err) break;
    sb_add(&b, "\r\n", 2);
    if (r->status >= 100 && r->status < 200 && r->status != 101) {
      k_free(b.p); /* 100 Continue e afins: a resposta de verdade vem depois */
      continue;
    }
    break;
  }
  k_free(line);
  if (err) {
    if (b.p) k_free(b.p);
    return err;
  }
  r->raw = b.p;
  r->raw_len = b.n;
  {
    const char* v;
    int vl;
    if (hdr_find(r->raw, "Connection", 0, &v, &vl)) {
      if (vl >= 5 && ieq(v, "close", 5)) r->keep_alive = 0;
      else if (vl >= 10 && ieq(v, "keep-alive", 10)) r->keep_alive = 1;
    }
    if (istr_eq(r->verb, "HEAD") || r->status == 204 || r->status == 304 || r->status < 200) {
      r->body_mode = 0;
    } else if (hdr_find(r->raw, "Transfer-Encoding", 0, &v, &vl) && vl >= 7 && ieq(v + vl - 7, "chunked", 7)) {
      r->body_mode = 2;
      r->chunk_state = 0;
    } else if (hdr_find(r->raw, "Content-Length", 0, &v, &vl)) {
      int i;
      r->remain = 0;
      for (i = 0; i < vl && v[i] >= '0' && v[i] <= '9'; i++) r->remain = r->remain * 10 + (uint64_t)(v[i] - '0');
      r->body_mode = r->remain ? 1 : 0;
    } else {
      r->body_mode = 3;
      r->keep_alive = 0;
    }
  }
  r->eof = r->body_mode == 0;
  if (r->eof) conn_release(r, r->keep_alive);
  return 0;
}

/* corpo decodificado: ate n bytes; 0 = fim; <0 = -erro */
static int body_read(struct whttp* r, uint8_t* out, int n) {
  struct wconn* c = r->c;
  int got = 0;
  while (!r->eof && got == 0) {
    int avail, k, f;
    if (!c) return -E_CONNECTION;
    if (r->body_mode == 2 && r->chunk_state != 1) {
      char line[256];
      int ln = conn_line(c, line, (int)sizeof(line));
      if (ln < 0) return ln == -2 ? -E_CONNECTION : -conn_err(c, r);
      if (r->chunk_state == 2) {
        r->chunk_state = 0; /* o CRLF depois dos dados */
        continue;
      }
      if (r->chunk_state == 3) {
        if (ln == 0) r->eof = 1; /* fim dos trailers */
        continue;
      }
      {
        uint64_t sz = 0;
        int i, d = 0;
        for (i = 0; i < ln; i++) {
          char ch = line[i];
          int v = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10
                : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
          if (v < 0) break;
          sz = sz * 16 + (uint64_t)v;
          d++;
        }
        if (!d) return -E_BAD_RESPONSE;
        r->remain = sz;
        r->chunk_state = sz ? 1 : 3;
      }
      continue;
    }
    avail = c->len - c->pos;
    if (!avail) {
      f = conn_fill(c);
      if (f == 0) {
        if (r->body_mode == 3) {
          r->eof = 1;
          break;
        }
        return -E_CONNECTION; /* fechou antes do fim */
      }
      if (f < 0) return -conn_err(c, r);
      continue;
    }
    k = avail < n ? avail : n;
    if (r->body_mode != 3 && (uint64_t)k > r->remain) k = (int)r->remain;
    memcpy(out, c->buf + c->pos, (size_t)k);
    c->pos += k;
    got = k;
    if (r->body_mode != 3) {
      r->remain -= (uint64_t)k;
      if (!r->remain) {
        if (r->body_mode == 1) r->eof = 1;
        else r->chunk_state = 2;
      }
    }
  }
  if (r->eof && r->c) conn_release(r, r->keep_alive);
  return got;
}

/* joga fora o corpo de uma resposta 3xx (ate 64 KB; acima, fecha a conexao) */
static void body_drain(struct whttp* r) {
  uint8_t tmp[4096];
  int total = 0;
  while (!r->eof && total < 65536) {
    int n = body_read(r, tmp, (int)sizeof(tmp));
    if (n <= 0) break;
    total += n;
  }
  if (r->c) conn_release(r, 0);
}

static int receive_response(struct whttp* r) {
  int err, retried = 0;
  for (;;) {
    const char* loc;
    int ll, fr;
    int reused = r->c && r->c->used;
    notify(r, N_RECEIVING, 0, 0);
    err = read_headers(r);
    if (err == E_CONNECTION && reused && !retried && r->total_len == r->body_len) {
      /* a conexao ociosa ja tinha sido fechada pelo servidor: pede de novo
       * numa nova (o Windows faz o mesmo) */
      retried = 1;
      conn_release(r, 0);
      response_reset(r);
      err = send_once(r);
      if (err) {
        conn_release(r, 0);
        return err;
      }
      continue;
    }
    if (err) {
      conn_release(r, 0);
      return err;
    }
    {
      DWORD len = (DWORD)r->raw_len;
      notify(r, N_RECEIVED, &len, sizeof(DWORD));
    }
    if (!(r->status == 301 || r->status == 302 || r->status == 303 || r->status == 307 || r->status == 308) ||
        (r->o.disable & 2) || r->o.redirect_policy == 0 || !hdr_find(r->raw, "Location", 0, &loc, &ll))
      return 0;
    if ((DWORD)r->redirects >= r->o.max_redirects) return 0;
    /* 307/308 repetem o corpo: so se ele veio todo no SendRequest */
    if ((r->status == 307 || r->status == 308) && r->total_len > r->body_len) return 0;
    {
      char* l = (char*)k_malloc((unsigned)ll + 1);
      if (!l) return 8;
      memcpy(l, loc, (size_t)ll);
      l[ll] = 0;
      body_drain(r);
      fr = follow_location(r, l);
      k_free(l);
    }
    if (fr < 0) return 0;
    if (fr) return fr;
    r->redirects++;
    if (r->status == 303 || ((r->status == 301 || r->status == 302) && istr_eq(r->verb, "POST"))) {
      sfree(&r->verb);
      r->verb = sdup("GET");
      if (r->body) k_free(r->body);
      r->body = 0;
      r->body_len = r->total_len = 0;
    }
    {
      wchar16* wu = 0;
      int n = wutf8_to_16(r->url, -1, 0, 0);
      wu = (wchar16*)k_malloc((unsigned)(n + 1) * 2);
      if (wu) {
        wutf8_to_16(r->url, -1, wu, n);
        wu[n] = 0;
        notify(r, N_REDIRECT, wu, (DWORD)n);
        k_free(wu);
      }
    }
    err = send_request(r);
    if (err) return err;
  }
}

/* ---------- API ---------- */
static WINAPI HANDLE WinHttpOpen(const wchar16* agent, DWORD type, const wchar16* proxy, const wchar16* bypass,
                                 DWORD fl) {
  struct whttp* s = wh_new_child(0, 0, WH_SESSION);
  (void)type; (void)proxy; (void)bypass;
  if (!s) return 0;
  s->agent = agent ? w2u(agent, -1) : 0;
  s->open_flags = fl;
  if (fl & 0x10000000) wlog("winhttp: sessao assincrona (WINHTTP_FLAG_ASYNC) ainda roda sincrona", 0);
  wset_lasterr(0);
  return s->self;
}

static WINAPI HANDLE WinHttpConnect(HANDLE hs, const wchar16* server, uint16_t port, DWORD res) {
  struct wobj* so;
  struct whttp* s = wh_of(hs, WH_SESSION, &so);
  struct whttp* c;
  (void)res;
  if (!s) return 0;
  if (!server || !server[0]) {
    wh_done(so);
    wset_lasterr(E_INVALID_URL);
    return 0;
  }
  c = wh_new_child(s, so, WH_CONNECT);
  if (c) {
    c->host = w2u(server, -1);
    c->port = port;
    notify(s, N_HANDLE_CREATED, &c->self, sizeof(HANDLE));
  }
  wh_done(so);
  if (c) wset_lasterr(0);
  return c ? c->self : 0;
}

static WINAPI HANDLE WinHttpOpenRequest(HANDLE hc, const wchar16* verb, const wchar16* object,
                                        const wchar16* version, const wchar16* referrer,
                                        const wchar16** accept, DWORD flags) {
  struct wobj* co;
  struct whttp* c = wh_of(hc, WH_CONNECT, &co);
  struct whttp* r;
  char* obj;
  if (!c) return 0;
  r = wh_new_child(c, co, WH_REQUEST);
  if (!r) {
    wh_done(co);
    return 0;
  }
  r->verb = verb && verb[0] ? w2u(verb, -1) : sdup("GET");
  obj = object ? w2u(object, -1) : 0;
  r->path = escape_path(obj, flags);
  if (obj) k_free(obj);
  r->version = version && version[0] ? w2u(version, -1) : sdup("HTTP/1.1");
  r->req_flags = flags;
  r->r_secure = (flags & 0x00800000) != 0;
  r->r_port = c->port ? c->port : (r->r_secure ? 443 : 80);
  r->r_host = sdup(c->host);
  r->url = make_url(r->r_secure, r->r_host, r->r_port, r->path);
  if (referrer && referrer[0]) {
    char* v = w2u(referrer, -1);
    struct sbuf b = {0, 0, 0};
    sb_add(&b, "Referer: ", -1);
    sb_add(&b, v, -1);
    req_add_line(r, b.p, b.n, 0x20000000);
    k_free(b.p);
    k_free(v);
  }
  if (accept && accept[0]) {
    struct sbuf b = {0, 0, 0};
    int i;
    sb_add(&b, "Accept: ", -1);
    for (i = 0; accept[i]; i++) {
      char* v = w2u(accept[i], -1);
      if (i) sb_add(&b, ", ", 2);
      if (v) {
        sb_add(&b, v, -1);
        k_free(v);
      }
    }
    req_add_line(r, b.p, b.n, 0x20000000);
    k_free(b.p);
  }
  if (!r->verb || !r->path || !r->version || !r->r_host) {
    wh_done(co);
    wh_close(r->self);
    wset_lasterr(8);
    return 0;
  }
  notify(c, N_HANDLE_CREATED, &r->self, sizeof(HANDLE));
  wh_done(co);
  wset_lasterr(0);
  return r->self;
}

static WINAPI BOOL WinHttpAddRequestHeaders(HANDLE h, const wchar16* headers, DWORD len, DWORD mods) {
  struct wobj* o;
  struct whttp* r = wh_of(h, WH_REQUEST, &o);
  int err;
  if (!r) return 0;
  err = headers ? req_add_headers(r, headers, (int)len, mods ? mods : 0x20000000) : E_INVALID_PARAM;
  wh_done(o);
  wset_lasterr((uint32_t)err);
  return err == 0;
}

static WINAPI BOOL WinHttpSendRequest(HANDLE h, const wchar16* headers, DWORD hlen, void* opt, DWORD olen,
                                      DWORD total, uintptr_t ctx) {
  struct wobj* o;
  struct whttp* r = wh_of(h, WH_REQUEST, &o);
  int err = 0;
  if (!r) return 0;
  if (headers && hlen) err = req_add_headers(r, headers, (int)hlen, 0x20000000);
  if (!err) {
    /* 0 mantem o contexto do CONTEXT_VALUE: o OfficeSetup.exe poe o contexto
     * por WinHttpSetOption e manda o SendRequest com 0; o callback dele usa o
     * contexto como ponteiro */
    if (ctx) r->ctx = ctx;
    if (r->c) conn_release(r, 0);
    if (r->body) k_free(r->body);
    r->body = 0;
    r->body_len = 0;
    if (opt && olen) {
      r->body = (uint8_t*)k_malloc(olen);
      if (r->body) {
        memcpy(r->body, opt, olen);
        r->body_len = olen;
      } else {
        err = 8;
      }
    }
    r->total_len = total > olen ? total : olen;
    r->redirects = 0;
  }
  if (!err) err = send_request(r);
  r->state = err ? 0 : 1;
  wh_done(o);
  wset_lasterr((uint32_t)err);
  return err == 0;
}

static WINAPI BOOL WinHttpWriteData(HANDLE h, const void* buf, DWORD n, DWORD* written) {
  struct wobj* o;
  struct whttp* r = wh_of(h, WH_REQUEST, &o);
  int err = 0;
  if (written) *written = 0;
  if (!r) return 0;
  if (r->state != 1 || !r->c) err = E_BAD_HANDLE_STATE;
  else if (n && conn_write(r->c, buf, (int)n) != 0) err = conn_err(r->c, r);
  if (!err) {
    r->written += n;
    if (written) *written = n;
  }
  wh_done(o);
  wset_lasterr((uint32_t)err);
  return err == 0;
}

static WINAPI BOOL WinHttpReceiveResponse(HANDLE h, void* res) {
  struct wobj* o;
  struct whttp* r = wh_of(h, WH_REQUEST, &o);
  int err;
  (void)res;
  if (!r) return 0;
  if (r->state != 1) err = r->state == 0 ? E_BAD_HANDLE_STATE : 0;
  else {
    if (!r->c) err = E_CONNECTION;
    else err = receive_response(r);
    if (!err) r->state = 2;
  }
  wh_done(o);
  wset_lasterr((uint32_t)err);
  return err == 0;
}

static WINAPI BOOL WinHttpQueryDataAvailable(HANDLE h, DWORD* avail) {
  struct wobj* o;
  struct whttp* r = wh_of(h, WH_REQUEST, &o);
  int err = 0;
  if (avail) *avail = 0;
  if (!r) return 0;
  if (r->state < 2) err = E_BAD_HANDLE_STATE;
  else if (r->dpos >= r->dlen && !r->eof) {
    if (!r->dbuf) r->dbuf = (uint8_t*)k_malloc(16384);
    if (!r->dbuf) err = 8;
    else {
      int n = body_read(r, r->dbuf, 16384);
      if (n < 0) err = -n;
      else {
        r->dpos = 0;
        r->dlen = n;
      }
    }
  }
  if (!err && avail) *avail = (DWORD)(r->dlen - r->dpos);
  wh_done(o);
  wset_lasterr((uint32_t)err);
  return err == 0;
}

static WINAPI BOOL WinHttpReadData(HANDLE h, void* buf, DWORD n, DWORD* got) {
  struct wobj* o;
  struct whttp* r = wh_of(h, WH_REQUEST, &o);
  int err = 0;
  DWORD done = 0;
  if (got) *got = 0;
  if (!r) return 0;
  if (r->state < 2) err = E_BAD_HANDLE_STATE;
  else if (n) {
    if (r->dpos < r->dlen) {
      DWORD k = (DWORD)(r->dlen - r->dpos);
      if (k > n) k = n;
      memcpy(buf, r->dbuf + r->dpos, k);
      r->dpos += (int)k;
      done = k;
    } else {
      int k = body_read(r, (uint8_t*)buf, n > 0x40000000u ? 0x40000000 : (int)n);
      if (k < 0) err = -k;
      else done = (DWORD)k;
    }
  }
  if (!err && got) *got = done;
  wh_done(o);
  wset_lasterr((uint32_t)err);
  return err == 0;
}

/* ---------- QueryHeaders ---------- */
static const char* const known_hdr[] = {
    "MIME-Version", "Content-Type", "Content-Transfer-Encoding", "Content-ID", "Content-Description",
    "Content-Length", "Content-Language", "Allow", "Public", "Date", "Expires", "Last-Modified",
    "Message-ID", "URI", "Derived-From", "Cost", "Link", "Pragma", 0 /*18 VERSION*/, 0 /*19 STATUS_CODE*/,
    0 /*20 STATUS_TEXT*/, 0 /*21 RAW_HEADERS*/, 0 /*22 RAW_HEADERS_CRLF*/, "Connection", "Accept",
    "Accept-Charset", "Accept-Encoding", "Accept-Language", "Authorization", "Content-Encoding", "Forwarded",
    "From", "If-Modified-Since", "Location", "Orig-URI", "Referer", "Retry-After", "Server", "Title",
    "User-Agent", "WWW-Authenticate", "Proxy-Authenticate", "Accept-Ranges", "Set-Cookie", "Cookie",
    0 /*45 REQUEST_METHOD*/, "Refresh", "Content-Disposition", "Age", "Cache-Control", "Content-Base",
    "Content-Location", "Content-MD5", "Content-Range", "ETag", "Host", "If-Match", "If-None-Match",
    "If-Range", "If-Unmodified-Since", "Max-Forwards", "Proxy-Authorization", "Range", "Transfer-Encoding",
    "Upgrade", "Vary", "Via", "Warning", "Expect", "Proxy-Connection", "Unless-Modified-Since"};

static int month_of(const char* m) {
  static const char ms[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
  int i;
  for (i = 0; i < 12; i++)
    if (ieq(m, ms + i * 3, 3)) return i + 1;
  return 0;
}
/* "Wed, 09 Dec 2026 13:41:25 GMT" -> SYSTEMTIME */
static int parse_http_date(const char* v, int vl, uint16_t st[8]) {
  int d = 0, y = 0, h = 0, mi = 0, s = 0, mo, i = 0;
  while (i < vl && v[i] != ',') i++;
  if (i >= vl) return 0;
  i++;
  while (i < vl && v[i] == ' ') i++;
  while (i < vl && v[i] >= '0' && v[i] <= '9') d = d * 10 + (v[i++] - '0');
  while (i < vl && v[i] == ' ') i++;
  if (i + 3 > vl) return 0;
  mo = month_of(v + i);
  i += 3;
  while (i < vl && v[i] == ' ') i++;
  while (i < vl && v[i] >= '0' && v[i] <= '9') y = y * 10 + (v[i++] - '0');
  while (i < vl && v[i] == ' ') i++;
  while (i < vl && v[i] >= '0' && v[i] <= '9') h = h * 10 + (v[i++] - '0');
  if (i < vl && v[i] == ':') i++;
  while (i < vl && v[i] >= '0' && v[i] <= '9') mi = mi * 10 + (v[i++] - '0');
  if (i < vl && v[i] == ':') i++;
  while (i < vl && v[i] >= '0' && v[i] <= '9') s = s * 10 + (v[i++] - '0');
  if (!mo || !d || !y) return 0;
  memset(st, 0, 16);
  st[0] = (uint16_t)y;
  st[1] = (uint16_t)mo;
  {
    /* dia da semana (Zeller para o gregoriano; 0 = domingo) */
    int yy = y, mm = mo;
    if (mm < 3) {
      mm += 12;
      yy--;
    }
    st[2] = (uint16_t)((d + 13 * (mm + 1) / 5 + yy + yy / 4 - yy / 100 + yy / 400 + 6) % 7);
  }
  st[3] = (uint16_t)d;
  st[4] = (uint16_t)h;
  st[5] = (uint16_t)mi;
  st[6] = (uint16_t)s;
  return 1;
}

/* devolve texto UTF-8 n bytes em buf (UTF-16) com as regras de tamanho do WinHTTP */
static int out_text(const char* s, int n, void* buf, DWORD* blen) {
  int wl = wutf8_to_16(s, n, 0, 0);
  DWORD need = (DWORD)(wl + 1) * 2;
  if (!buf || *blen < need) {
    *blen = need;
    return E_INSUFFICIENT;
  }
  wutf8_to_16(s, n, (wchar16*)buf, wl);
  ((wchar16*)buf)[wl] = 0;
  *blen = (DWORD)wl * 2;
  return 0;
}

static WINAPI BOOL WinHttpQueryHeaders(HANDLE h, DWORD level, const wchar16* name, void* buf, DWORD* blen,
                                       DWORD* index) {
  struct wobj* o;
  struct whttp* r = wh_of(h, WH_REQUEST, &o);
  DWORD id = level & 0xFFFF, mods = level & 0xFFFF0000u;
  int err = 0, idx = index ? (int)*index : 0;
  const char* v = 0;
  int vl = 0;
  char tmp[32];
  struct sbuf b = {0, 0, 0};
  if (!r) return 0;
  if (!blen) {
    err = E_INVALID_PARAM;
    goto out;
  }
  if (mods & 0x80000000u) { /* WINHTTP_QUERY_FLAG_REQUEST_HEADERS */
    char* nm = 0;
    char* at;
    int al;
    if (id == 65535 && name) nm = w2u(name, -1);
    else if (id < sizeof(known_hdr) / sizeof(known_hdr[0]) && known_hdr[id]) nm = sdup(known_hdr[id]);
    if (id == 22 || id == 21) {
      v = r->req_headers ? r->req_headers : "";
      vl = (int)strlen(v);
    } else if (!nm || !req_has(r, nm, (int)strlen(nm), &at, &al)) {
      err = E_HEADER_NOT_FOUND;
    } else {
      v = strchr(at, ':') + 1;
      while (*v == ' ') v++;
      vl = (int)(at + al - 2 - v);
    }
    if (nm) k_free(nm);
    if (err) goto out;
  } else {
    if (r->state < 2 || !r->raw) {
      err = E_BEFORE_SEND;
      goto out;
    }
    if (id == 19) { /* STATUS_CODE */
      put_dec(tmp, (uint64_t)r->status);
      v = tmp;
      vl = (int)strlen(tmp);
    } else if (id == 20 || id == 18) { /* STATUS_TEXT, VERSION */
      const char* sp = strchr(r->raw, ' ');
      const char* e = strstr(r->raw, "\r\n");
      if (id == 18) {
        v = r->raw;
        vl = sp ? (int)(sp - r->raw) : 0;
      } else {
        const char* t = sp ? strchr(sp + 1, ' ') : 0;
        v = t && t < e ? t + 1 : e;
        vl = (int)(e - v);
      }
    } else if (id == 22) { /* RAW_HEADERS_CRLF */
      v = r->raw;
      vl = r->raw_len;
    } else if (id == 21) { /* RAW_HEADERS: cada linha terminada em NUL */
      const char* p = r->raw;
      while (*p) {
        const char* e = strstr(p, "\r\n");
        if (!e || e == p) break;
        sb_add(&b, p, (int)(e - p));
        sb_add(&b, "\n", 1); /* vira NUL abaixo */
        p = e + 2;
      }
      sb_add(&b, "\n", 1);
      v = b.p;
      vl = b.n;
    } else if (id == 45) { /* REQUEST_METHOD */
      v = r->verb;
      vl = (int)strlen(v);
    } else {
      char* nm = 0;
      if (id == 65535) nm = name ? w2u(name, -1) : 0;
      else if (id < sizeof(known_hdr) / sizeof(known_hdr[0]) && known_hdr[id]) nm = sdup(known_hdr[id]);
      if (!nm) {
        err = id == 65535 ? E_INVALID_PARAM : E_INVALID_QUERY;
        goto out;
      }
      if (!hdr_find(r->raw, nm, idx, &v, &vl)) err = E_HEADER_NOT_FOUND;
      k_free(nm);
      if (err) goto out;
    }
  }
  if (mods & 0x40000000u) { /* SYSTEMTIME */
    uint16_t st[8];
    if (!parse_http_date(v, vl, st)) {
      err = E_INVALID_QUERY;
      goto out;
    }
    if (!buf || *blen < 16) {
      *blen = 16;
      err = E_INSUFFICIENT;
      goto out;
    }
    memcpy(buf, st, 16);
    *blen = 16;
  } else if (mods & (0x20000000u | 0x08000000u)) { /* NUMBER, NUMBER64 */
    uint64_t n = 0;
    int i, sz = (mods & 0x08000000u) ? 8 : 4;
    for (i = 0; i < vl && v[i] == ' '; i++) {
    }
    for (; i < vl && v[i] >= '0' && v[i] <= '9'; i++) n = n * 10 + (uint64_t)(v[i] - '0');
    if (!buf || *blen < (DWORD)sz) {
      *blen = (DWORD)sz;
      err = E_INSUFFICIENT;
      goto out;
    }
    if (sz == 8) memcpy(buf, &n, 8);
    else {
      DWORD d = (DWORD)n;
      memcpy(buf, &d, 4);
    }
    *blen = (DWORD)sz;
  } else {
    err = out_text(v, vl, buf, blen);
    if (!err && id == 21) {
      wchar16* w = (wchar16*)buf;
      DWORD i;
      for (i = 0; i < *blen / 2; i++)
        if (w[i] == '\n') w[i] = 0;
    }
  }
  if (!err && index && id != 19 && id != 20 && id != 21 && id != 22) (*index)++;
out:
  if (b.p) k_free(b.p);
  wh_done(o);
  wset_lasterr((uint32_t)err);
  return err == 0;
}

/* ---------- opcoes ---------- */
static int put_dword(void* buf, DWORD* len, DWORD v) {
  if (!buf || *len < 4) {
    *len = 4;
    return E_INSUFFICIENT;
  }
  memcpy(buf, &v, 4);
  *len = 4;
  return 0;
}
static int put_ptr(void* buf, DWORD* len, uintptr_t v) {
  if (!buf || *len < sizeof(v)) {
    *len = sizeof(v);
    return E_INSUFFICIENT;
  }
  memcpy(buf, &v, sizeof(v));
  *len = sizeof(v);
  return 0;
}
static int opt_seen(int opt) {
  static volatile uint32_t seen[8]; /* bit por opcao < 256: avisa uma vez */
  uint32_t bit;
  if (opt < 0 || opt >= 256) return 1;
  bit = 1u << (opt & 31);
  if (seen[opt >> 5] & bit) return 1;
  __sync_fetch_and_or(&seen[opt >> 5], bit);
  return 0;
}

static WINAPI BOOL WinHttpQueryOption(HANDLE h, DWORD opt, void* buf, DWORD* len) {
  struct wobj* o;
  struct whttp* w = wh_of(h, 0, &o);
  int err = 0;
  if (!w) return 0;
  if (!len) {
    wh_done(o);
    wset_lasterr(E_INVALID_PARAM);
    return 0;
  }
  switch (opt) {
    case 9: /* HANDLE_TYPE */
      err = put_dword(buf, len, (DWORD)w->kind);
      break;
    case 45: /* CONTEXT_VALUE */
      err = put_ptr(buf, len, w->ctx);
      break;
    case 21: /* PARENT_HANDLE */
      err = put_ptr(buf, len, w->parent && w->parent->p1 ? (uintptr_t)((struct whttp*)w->parent->p1)->self : 0);
      break;
    case 2: err = put_dword(buf, len, (DWORD)w->o.resolve_ms); break;
    case 3: err = put_dword(buf, len, (DWORD)w->o.connect_ms); break;
    case 5: err = put_dword(buf, len, (DWORD)w->o.send_ms); break;
    case 6:
    case 7: err = put_dword(buf, len, (DWORD)w->o.recv_ms); break;
    case 4: err = put_dword(buf, len, 5); break;             /* CONNECT_RETRIES */
    case 24: err = put_dword(buf, len, 0); break;            /* EXTENDED_ERROR */
    case 36: err = put_dword(buf, len, 128); break;          /* SECURITY_KEY_BITNESS */
    case 88: err = put_dword(buf, len, w->o.redirect_policy); break;
    case 89: err = put_dword(buf, len, w->o.max_redirects); break;
    case 134: err = put_dword(buf, len, 0); break;           /* HTTP_PROTOCOL_USED: HTTP/1.1 */
    case 84: err = put_dword(buf, len, 0x800 | 0x2000); break; /* SECURE_PROTOCOLS: TLS 1.2 e 1.3 */
    case 31: { /* SECURITY_FLAGS */
      DWORD f = w->o.security_flags;
      if (w->kind == WH_REQUEST && w->r_secure) f |= SF_SECURE | SF_STRENGTH_STRONG;
      err = put_dword(buf, len, f);
      break;
    }
    case 34: /* URL */
      if (w->kind != WH_REQUEST) err = E_BAD_HANDLE_TYPE;
      else err = out_text(w->url, -1, buf, len);
      break;
    case 41: /* USER_AGENT */
      err = out_text(w->sess->agent ? w->sess->agent : "", -1, buf, len);
      break;
    case 78: { /* SERVER_CERT_CONTEXT */
      typedef void*(WINAPI * ccc_fn)(DWORD, const uint8_t*, DWORD);
      const unsigned char* der;
      int dl = 0;
      ccc_fn ccc = (ccc_fn)builtin_lookup("CertCreateCertificateContext");
      void* ctx;
      if (w->kind != WH_REQUEST) {
        err = E_BAD_HANDLE_TYPE;
        break;
      }
      der = w->c && w->c->tls ? tls_peer_cert(w->c->tls, &dl) : 0;
      if (!der || !ccc) {
        err = E_BAD_HANDLE_STATE;
        break;
      }
      if (!buf || *len < sizeof(void*)) {
        *len = sizeof(void*);
        err = E_INSUFFICIENT;
        break;
      }
      ctx = ccc(1, der, (DWORD)dl);
      if (!ctx) {
        err = E_INTERNAL;
        break;
      }
      memcpy(buf, &ctx, sizeof(void*));
      *len = sizeof(void*);
      break;
    }
    default:
      if (!opt_seen((int)opt)) wlogx("winhttp: QueryOption sem implementacao ", opt);
      err = E_INVALID_OPTION;
  }
  wh_done(o);
  wset_lasterr((uint32_t)err);
  return err == 0;
}

static WINAPI BOOL WinHttpSetOption(HANDLE h, DWORD opt, const void* buf, DWORD len) {
  struct wobj* o = 0;
  struct whttp* w = h ? wh_of(h, 0, &o) : 0;
  DWORD d = 0;
  int err = 0;
  if (h && !w) return 0;
  if (buf && len >= 4) memcpy(&d, buf, 4);
  if (!w) {
    /* opcoes globais (handle NULL) */
    if (!opt_seen((int)opt)) wlogx("winhttp: SetOption global ignorada ", opt);
    wset_lasterr(0);
    return 1;
  }
  switch (opt) {
    case 45: { /* CONTEXT_VALUE */
      uintptr_t v = 0;
      if (buf && len >= sizeof(v)) memcpy(&v, buf, sizeof(v));
      else if (buf && len >= 4) v = d;
      w->ctx = v;
      break;
    }
    case 2: w->o.resolve_ms = (int)d; break;
    case 3: w->o.connect_ms = (int)d; break;
    case 5: w->o.send_ms = (int)d; break;
    case 6:
    case 7: w->o.recv_ms = (int)d; break;
    case 31: w->o.security_flags = d; break;
    case 88: w->o.redirect_policy = d; break;
    case 89: w->o.max_redirects = d; break;
    case 63: w->o.disable |= d; break; /* DISABLE_FEATURE */
    case 79: break;                    /* ENABLE_FEATURE */
    case 41: /* USER_AGENT */
      if (w->kind == WH_SESSION) {
        sfree(&w->agent);
        w->agent = buf ? w2u((const wchar16*)buf, (int)len) : 0;
      }
      break;
    default:
      /* aceita (decompressao, protocolos, HTTP/2, buffers, prioridade...):
       * o comportamento daqui e o de um Windows com a opcao no padrao */
      if (!opt_seen((int)opt)) wlogx("winhttp: SetOption aceita sem efeito ", opt);
      break;
  }
  wh_done(o);
  wset_lasterr((uint32_t)err);
  return err == 0;
}

static WINAPI BOOL WinHttpSetTimeouts(HANDLE h, int resolve, int conn, int send, int recv) {
  struct wobj* o;
  struct whttp* w = wh_of(h, 0, &o);
  if (!w) return 0;
  if (resolve < -1 || conn < -1 || send < -1 || recv < -1) {
    wh_done(o);
    wset_lasterr(E_INVALID_PARAM);
    return 0;
  }
  w->o.resolve_ms = resolve > 0 ? resolve : 0;
  w->o.connect_ms = conn > 0 ? conn : 0;
  w->o.send_ms = send > 0 ? send : 0;
  w->o.recv_ms = recv > 0 ? recv : 0;
  wh_done(o);
  wset_lasterr(0);
  return 1;
}

static WINAPI void* WinHttpSetStatusCallback(HANDLE h, void* cb, DWORD mask, uintptr_t res) {
  struct wobj* o;
  struct whttp* w = wh_of(h, 0, &o);
  void* old;
  (void)res;
  if (!w) return (void*)(intptr_t)-1; /* WINHTTP_INVALID_STATUS_CALLBACK */
  old = (void*)w->cb;
  w->cb = (wh_callback)cb;
  w->cb_mask = cb ? mask : 0;
  wh_done(o);
  wset_lasterr(0);
  return old;
}

static WINAPI BOOL WinHttpQueryAuthSchemes(HANDLE h, DWORD* supported, DWORD* first, DWORD* target) {
  (void)h;
  if (supported) *supported = 0;
  if (first) *first = 0;
  if (target) *target = 0;
  wset_lasterr(E_INVALID_OPERATION); /* nenhum desafio de autenticacao */
  return 0;
}
static WINAPI BOOL WinHttpSetCredentials(HANDLE h, DWORD target, DWORD scheme, const wchar16* user,
                                         const wchar16* pass, void* params) {
  (void)h; (void)target; (void)scheme; (void)user; (void)pass; (void)params;
  wset_lasterr(0);
  return 1;
}

static WINAPI BOOL WinHttpCloseHandle(HANDLE h) {
  struct wobj* o = wh_get(h, OBJ_HTTP);
  if (!o || !o->p1) {
    wset_lasterr(6);
    return 0;
  }
  ((struct whttp*)o->p1)->cancel = 1; /* quem espera nesta conexao volta */
  wh_close(h);
  wset_lasterr(0);
  return 1;
}

/* ultima referencia do OBJ_HTTP (obj.c) */
void whttp_close(struct wobj* o) {
  struct whttp* w = (struct whttp*)o->p1;
  if (!w) return;
  o->p1 = 0;
  notify(w, N_HANDLE_CLOSING, &w->self, sizeof(HANDLE));
  if (w->c) conn_free(w->c);
  while (w->pool) {
    struct wconn* c = w->pool;
    w->pool = c->next;
    conn_free(c);
  }
  sfree(&w->agent);
  sfree(&w->host);
  sfree(&w->verb);
  sfree(&w->path);
  sfree(&w->version);
  sfree(&w->req_headers);
  sfree(&w->r_host);
  sfree(&w->raw);
  sfree(&w->url);
  if (w->body) k_free(w->body);
  if (w->dbuf) k_free(w->dbuf);
  if (w->parent) wobj_unref(w->parent);
  k_free(w);
}

/* ---------- CrackUrl ---------- */
/* URL_COMPONENTS: ponteiros de 4 ou 8 bytes conforme o WINE (32 ou 64) */
struct url_components {
  DWORD size;
  wchar16* scheme;
  DWORD scheme_len;
  int nscheme;
  wchar16* host;
  DWORD host_len;
  uint16_t port;
  wchar16* user;
  DWORD user_len;
  wchar16* pass;
  DWORD pass_len;
  wchar16* path;
  DWORD path_len;
  wchar16* extra;
  DWORD extra_len;
};
static int crack_part(wchar16** dst, DWORD* dlen, const wchar16* s, int n) {
  if (!*dlen && !*dst) return 0; /* nao pediu */
  if (!*dst) {                   /* ponteiro para dentro da URL */
    *dst = (wchar16*)s;
    *dlen = (DWORD)n;
    return 0;
  }
  if (*dlen < (DWORD)n + 1) {
    *dlen = (DWORD)n + 1;
    return E_INSUFFICIENT;
  }
  memcpy(*dst, s, (size_t)n * 2);
  (*dst)[n] = 0;
  *dlen = (DWORD)n;
  return 0;
}
static WINAPI BOOL WinHttpCrackUrl(const wchar16* url, DWORD len, DWORD flags, struct url_components* uc) {
  const wchar16 *end, *sch_e, *auth, *auth_e, *host, *host_e, *path, *extra;
  int n, err = 0, nscheme;
  uint16_t port = 0;
  (void)flags;
  if (!url || !uc) {
    wset_lasterr(E_INVALID_PARAM);
    return 0;
  }
  n = len ? (int)len : wlen(url);
  end = url + n;
  for (sch_e = url; sch_e < end && *sch_e != ':'; sch_e++) {
  }
  if (sch_e + 2 >= end || sch_e[1] != '/' || sch_e[2] != '/') {
    wset_lasterr(E_INVALID_URL);
    return 0;
  }
  if (sch_e - url == 5 && (url[4] == 's' || url[4] == 'S') && (url[0] | 32) == 'h') nscheme = 2;
  else if (sch_e - url == 4 && (url[0] | 32) == 'h') nscheme = 1;
  else {
    wset_lasterr(E_BAD_SCHEME);
    return 0;
  }
  auth = sch_e + 3;
  for (auth_e = auth; auth_e < end && *auth_e != '/' && *auth_e != '?' && *auth_e != '#'; auth_e++) {
  }
  host = auth;
  {
    const wchar16* at = 0;
    const wchar16* q;
    for (q = auth; q < auth_e; q++)
      if (*q == '@') at = q;
    if (at) {
      const wchar16* colon = auth;
      while (colon < at && *colon != ':') colon++;
      err |= crack_part(&uc->user, &uc->user_len, auth, (int)(colon - auth));
      err |= crack_part(&uc->pass, &uc->pass_len, colon < at ? colon + 1 : at, colon < at ? (int)(at - colon - 1) : 0);
      host = at + 1;
    } else {
      err |= crack_part(&uc->user, &uc->user_len, auth, 0);
      err |= crack_part(&uc->pass, &uc->pass_len, auth, 0);
    }
  }
  for (host_e = host; host_e < auth_e && *host_e != ':'; host_e++) {
  }
  if (host_e < auth_e) {
    const wchar16* q;
    unsigned v = 0;
    for (q = host_e + 1; q < auth_e && *q >= '0' && *q <= '9'; q++) v = v * 10 + (unsigned)(*q - '0');
    port = (uint16_t)v;
  } else {
    port = nscheme == 2 ? 443 : 80;
  }
  path = auth_e;
  for (extra = path; extra < end && *extra != '?' && *extra != '#'; extra++) {
  }
  err |= crack_part(&uc->scheme, &uc->scheme_len, url, (int)(sch_e - url));
  err |= crack_part(&uc->host, &uc->host_len, host, (int)(host_e - host));
  err |= crack_part(&uc->path, &uc->path_len, path, (int)(extra - path));
  err |= crack_part(&uc->extra, &uc->extra_len, extra, (int)(end - extra));
  uc->nscheme = nscheme;
  uc->port = port;
  if (err) {
    wset_lasterr(E_INSUFFICIENT);
    return 0;
  }
  wset_lasterr(0);
  return 1;
}

/* ---------- WinINet: InternetCrackUrl ----------
 * Mesmo URL_COMPONENTS; so o esquema muda (INTERNET_SCHEME_HTTP = 3, HTTPS =
 * 4). O OfficeSetup.exe valida assim a URL da CDN antes de baixar. */
static WINAPI BOOL InternetCrackUrlW(const wchar16* url, DWORD len, DWORD flags, struct url_components* uc) {
  if (!WinHttpCrackUrl(url, len, flags, uc)) return 0;
  uc->nscheme = uc->nscheme == 2 ? 4 : 3;
  return 1;
}
/* versao A: a URL e ASCII, entao o indice de cada parte e o mesmo */
struct url_components_a {
  DWORD size;
  char* scheme;
  DWORD scheme_len;
  int nscheme;
  char* host;
  DWORD host_len;
  uint16_t port;
  char* user;
  DWORD user_len;
  char* pass;
  DWORD pass_len;
  char* path;
  DWORD path_len;
  char* extra;
  DWORD extra_len;
};
static int crack_a_part(char** dst, DWORD* dlen, const char* url, const wchar16* wbase, const wchar16* wpart,
                        DWORD wn) {
  if (!*dlen && !*dst) return 0;
  if (!*dst) {
    *dst = (char*)url + (wpart - wbase);
    *dlen = wn;
    return 0;
  }
  if (*dlen < wn + 1) {
    *dlen = wn + 1;
    return E_INSUFFICIENT;
  }
  memcpy(*dst, url + (wpart - wbase), wn);
  (*dst)[wn] = 0;
  *dlen = wn;
  return 0;
}
static WINAPI BOOL InternetCrackUrlA(const char* url, DWORD len, DWORD flags, struct url_components_a* ua) {
  struct url_components w;
  wchar16* wu;
  DWORD n, i;
  int err = 0;
  if (!url || !ua) {
    wset_lasterr(E_INVALID_PARAM);
    return 0;
  }
  n = len ? len : (DWORD)strlen(url);
  wu = (wchar16*)k_malloc((n + 1) * 2);
  if (!wu) {
    wset_lasterr(8);
    return 0;
  }
  for (i = 0; i < n; i++) wu[i] = (uint8_t)url[i];
  wu[n] = 0;
  memset(&w, 0, sizeof(w));
  w.size = sizeof(w);
  w.scheme_len = w.host_len = w.user_len = w.pass_len = w.path_len = w.extra_len = 1; /* ponteiros */
  if (!InternetCrackUrlW(wu, n, flags, &w)) {
    k_free(wu);
    return 0;
  }
  err |= crack_a_part(&ua->scheme, &ua->scheme_len, url, wu, w.scheme, w.scheme_len);
  err |= crack_a_part(&ua->host, &ua->host_len, url, wu, w.host, w.host_len);
  err |= crack_a_part(&ua->user, &ua->user_len, url, wu, w.user, w.user_len);
  err |= crack_a_part(&ua->pass, &ua->pass_len, url, wu, w.pass, w.pass_len);
  err |= crack_a_part(&ua->path, &ua->path_len, url, wu, w.path, w.path_len);
  err |= crack_a_part(&ua->extra, &ua->extra_len, url, wu, w.extra, w.extra_len);
  ua->nscheme = w.nscheme;
  ua->port = w.port;
  k_free(wu);
  if (err) {
    wset_lasterr(E_INSUFFICIENT);
    return 0;
  }
  wset_lasterr(0);
  return 1;
}

/* ---------- proxy: rede direta ---------- */
static WINAPI BOOL WinHttpGetIEProxyConfigForCurrentUser(void* cfg) {
  memset(cfg, 0, sizeof(int) + 3 * sizeof(void*)); /* fAutoDetect + 3 ponteiros */
  return 1;
}
static WINAPI BOOL WinHttpGetProxyForUrl(HANDLE h, const wchar16* url, void* opt, void* info) {
  (void)h; (void)url; (void)opt;
  if (info) memset(info, 0, 3 * sizeof(void*));
  wset_lasterr(12180); /* ERROR_WINHTTP_AUTODETECTION_FAILED */
  return 0;
}
static WINAPI BOOL WinHttpDetectAutoProxyConfigUrl(DWORD fl, wchar16** url) {
  (void)fl;
  if (url) *url = 0;
  wset_lasterr(12180);
  return 0;
}
/* WINHTTP_PROXY_INFO: dwAccessType, lpszProxy, lpszProxyBypass */
static WINAPI BOOL WinHttpGetDefaultProxyConfiguration(void* info) {
  if (!info) {
    wset_lasterr(E_INVALID_PARAM);
    return 0;
  }
  memset(info, 0, 3 * sizeof(void*));
  *(DWORD*)info = 1; /* WINHTTP_ACCESS_TYPE_NO_PROXY */
  return 1;
}
static WINAPI BOOL WinHttpSetDefaultProxyConfiguration(void* info) {
  (void)info;
  return 1;
}
static WINAPI BOOL WinHttpCheckPlatform(void) { return 1; }

#define S(n) {#n, (void*)n}
const struct wine_sym winhttp_syms[] = {
    S(WinHttpOpen), S(WinHttpConnect), S(WinHttpOpenRequest), S(WinHttpAddRequestHeaders),
    S(WinHttpSendRequest), S(WinHttpWriteData), S(WinHttpReceiveResponse), S(WinHttpQueryDataAvailable),
    S(WinHttpReadData), S(WinHttpQueryHeaders), S(WinHttpQueryOption), S(WinHttpSetOption),
    S(WinHttpSetTimeouts), S(WinHttpSetStatusCallback), S(WinHttpQueryAuthSchemes), S(WinHttpSetCredentials),
    S(WinHttpCloseHandle), S(WinHttpCrackUrl), S(WinHttpGetIEProxyConfigForCurrentUser),
    S(WinHttpGetProxyForUrl), S(WinHttpDetectAutoProxyConfigUrl), S(WinHttpGetDefaultProxyConfiguration),
    S(WinHttpSetDefaultProxyConfiguration), S(WinHttpCheckPlatform), S(InternetCrackUrlW), S(InternetCrackUrlA),
    {0, 0}};
