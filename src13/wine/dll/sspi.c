/*
 * sspi.c - SChannel (secur32): TLS cliente pelo SSPI, sobre a biblioteca TLS
 * do SODOS (c_compiler/tls, a mesma do WinHTTP, wtls.c).
 *
 * Primeiro cliente: o atualizador do Discord (updater.node, Rust: reqwest +
 * native-tls + schannel-rs). Sem isto o AcquireCredentialsHandleA caia no
 * stub e todo HTTPS dele parava (16/12/2026).
 *
 * O SSPI e passo a passo: o programa entrega os bytes que recebeu do servidor
 * e leva os que deve mandar. A biblioteca TLS e o contrario: ela pede bytes ao
 * transporte e espera. A ponte:
 *
 *   - handshake: numa thread propria (wthread_internal). Quando a biblioteca
 *     pede bytes e a fila esta vazia, a thread passa a vez a quem chamou o
 *     InitializeSecurityContextW, que devolve o que ela escreveu (token) e
 *     SEC_I_CONTINUE_NEEDED. A proxima chamada poe os bytes novos na fila e
 *     devolve a vez. A thread termina com o handshake.
 *   - depois: EncryptMessage e DecryptMessage chamam tls_write e tls_read na
 *     thread de quem chama. Com a fila vazia o transporte responde -3, que a
 *     biblioteca devolve sem perder estado.
 *
 * Cada chamada so entrega a biblioteca registros TLS inteiros, um de cada vez
 * pelo transporte: o resto volta como SECBUFFER_EXTRA e o registro pela metade
 * como SEC_E_INCOMPLETE_MESSAGE (SECBUFFER_MISSING), como no Windows.
 * DecryptMessage decifra no lugar: o texto fica dentro do buffer de entrada.
 *
 * Certificado: a biblioteca confere nome, cadeia e assinatura pelas raizes do
 * D:\SODOS\CACERT.PEM. Sem SCH_CRED_MANUAL_CRED_VALIDATION, um certificado nao
 * conferido falha o handshake (SEC_E_UNTRUSTED_ROOT). Com ela (schannel-rs), o
 * programa confere pelo crypt32: o certificado que sai de
 * SECPKG_ATTR_REMOTE_CERT_CONTEXT leva a marca do que a biblioteca conferiu,
 * e o CertGetCertificateChain (crypt.c) monta a cadeia confiavel so com ela.
 * SET WINE_TLS_NOVERIFY=1 aceita qualquer um (wtls.c).
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"
#include "wtls.h"

struct wobj* wthread_internal(void* entry, void* arg);                  /* obj.c */
void* wcert_from_tls(const uint8_t* der, DWORD len, int verified);      /* crypt.c */

#define SEC_E_OK_ 0
#define SEC_I_CONTINUE_NEEDED_ 0x00090312
#define SEC_I_CONTEXT_EXPIRED_ 0x00090317
#define SEC_E_INVALID_HANDLE_ ((long)0x80090301u)
#define SEC_E_UNSUPPORTED_FUNCTION_ ((long)0x80090302u)
#define SEC_E_INTERNAL_ERROR_ ((long)0x80090304u)
#define SEC_E_SECPKG_NOT_FOUND_ ((long)0x80090305u)
#define SEC_E_INVALID_TOKEN_ ((long)0x80090308u)
#define SEC_E_INCOMPLETE_MESSAGE_ ((long)0x80090318u)
#define SEC_E_BUFFER_TOO_SMALL_ ((long)0x80090321u)
#define SEC_E_UNTRUSTED_ROOT_ ((long)0x80090325u)
#define SEC_E_DECRYPT_FAILURE_ ((long)0x80090330u)
#define SEC_E_INSUFFICIENT_MEMORY_ ((long)0x80090300u)
#define SEC_E_INVALID_PARAMETER_ ((long)0x8009035Du)

#define SECBUFFER_EMPTY 0
#define SECBUFFER_DATA 1
#define SECBUFFER_TOKEN 2
#define SECBUFFER_MISSING 4
#define SECBUFFER_EXTRA 5
#define SECBUFFER_STREAM_TRAILER 6
#define SECBUFFER_STREAM_HEADER 7
#define SECBUFFER_TYPE(t) ((t) & 0x0FFFFFFFu)

#define ISC_REQ_ALLOCATE_MEMORY 0x100u
#define SCH_CRED_MANUAL_CRED_VALIDATION 0x8u

struct secbuf {
  DWORD cb, type;
  uint8_t* pv;
};
struct secbufdesc {
  DWORD version, n;
  struct secbuf* b;
};
struct sechandle {
  uintptr_t lower, upper;
};

#define CRED_MAGIC 0x43484353u /* "SCHC" */
#define CTX_MAGIC 0x58484353u  /* "SCHX" */

struct scred {
  uint32_t magic;
  DWORD flags; /* dwFlags do SCHANNEL_CRED / SCH_CREDENTIALS */
};

struct sctx {
  uint32_t magic;
  DWORD cred_flags;
  tls_conn* tls;
  /* entrada: registros inteiros, entregues um por vez pelo transporte */
  uint8_t* q;
  int qcap, qlen, qpos, rec_left;
  /* saida: o que a biblioteca escreveu */
  uint8_t* out;
  int ocap, olen;
  /* handshake na thread: de quem e a vez */
  volatile int turn;   /* 0 = quem chama, 1 = thread do TLS */
  int hs_thread;       /* a thread existe (parada esperando a vez) */
  int hs_done;         /* 1 = ok, -1 = falhou */
  int starved;         /* a thread parou por falta de bytes */
  int abort;           /* DeleteSecurityContext com a thread parada */
  int shutdown;        /* ApplyControlToken(SCHANNEL_SHUTDOWN) */
  int v12;             /* TLS 1.2: cabecalho de 13 bytes (nonce explicito) */
  uint8_t plain[16384 + 512];
};

/* ---------- vez entre quem chama e a thread do handshake ---------- */
static void give_turn(struct sctx* x, int who) {
  __atomic_store_n(&x->turn, who, __ATOMIC_RELEASE);
  k_futex_wake(&x->turn, 1);
}
static void wait_turn(struct sctx* x, int who) {
  while (__atomic_load_n(&x->turn, __ATOMIC_ACQUIRE) != who) k_futex_wait(&x->turn, !who, 100);
}

/* ---------- transporte da biblioteca ---------- */
static int q_send(void* u, const void* d, int n) {
  struct sctx* x = (struct sctx*)u;
  if (x->olen + n > x->ocap) {
    int cap = x->ocap ? x->ocap : 4096;
    uint8_t* b;
    while (cap < x->olen + n) cap *= 2;
    b = (uint8_t*)k_malloc((unsigned)cap);
    if (!b) return -1;
    if (x->olen) memcpy(b, x->out, (size_t)x->olen);
    if (x->out) k_free(x->out);
    x->out = b;
    x->ocap = cap;
  }
  memcpy(x->out + x->olen, d, (size_t)n);
  x->olen += n;
  return n;
}
static int q_recv(void* u, void* d, int cap) {
  struct sctx* x = (struct sctx*)u;
  int n;
  while (x->qpos >= x->qlen) {
    if (!x->hs_thread || x->hs_done) return -3; /* fora do handshake: falta registro */
    x->starved = 1;
    give_turn(x, 0);
    wait_turn(x, 1);
    if (x->abort) return -3;
  }
  if (!x->rec_left) { /* comeco de um registro (a fila so tem registros inteiros) */
    const uint8_t* h = x->q + x->qpos;
    x->rec_left = 5 + ((h[3] << 8) | h[4]);
  }
  n = x->qlen - x->qpos;
  if (n > x->rec_left) n = x->rec_left;
  if (n > cap) n = cap;
  memcpy(d, x->q + x->qpos, (size_t)n);
  x->qpos += n;
  x->rec_left -= n;
  return n;
}
/* poe n bytes (registros inteiros) na fila, que estava vazia */
static int q_put(struct sctx* x, const uint8_t* p, int n) {
  if (n > x->qcap) {
    uint8_t* b = (uint8_t*)k_malloc((unsigned)n);
    if (!b) return -1;
    if (x->q) k_free(x->q);
    x->q = b;
    x->qcap = n;
  }
  memcpy(x->q, p, (size_t)n);
  x->qlen = n;
  x->qpos = 0;
  x->rec_left = 0;
  return 0;
}
/* bytes de registros inteiros no comeco de p (0 = nem o primeiro completo);
 * *need: quanto falta para o primeiro, quando incompleto */
static int whole_records(const uint8_t* p, int n, int* need) {
  int k = 0;
  *need = 0;
  while (n - k >= 5) {
    int r = 5 + ((p[k + 3] << 8) | p[k + 4]);
    if (n - k < r) {
      if (!k) *need = r - (n - k);
      return k;
    }
    k += r;
  }
  if (!k) *need = 5 - n;
  return k;
}

static DWORD WINAPI hs_thread(void* p) {
  struct sctx* x = (struct sctx*)p;
  int r;
  wait_turn(x, 1);
  r = x->abort ? -1 : tls_handshake(x->tls);
  x->hs_done = r == 0 ? 1 : -1;
  x->hs_thread = 0;
  give_turn(x, 0);
  return 0;
}

/* ---------- handles ---------- */
static struct scred* cred_of(const struct sechandle* h) {
  struct scred* c = h ? (struct scred*)h->lower : 0;
  return c && h->upper == CRED_MAGIC && c->magic == CRED_MAGIC ? c : 0;
}
static struct sctx* ctx_of(const struct sechandle* h) {
  struct sctx* x = h ? (struct sctx*)h->lower : 0;
  return x && h->upper == CTX_MAGIC && x->magic == CTX_MAGIC ? x : 0;
}

/* pacote: so o SChannel ("Microsoft Unified Security Protocol Provider", "Schannel", ...) */
static int is_schannel(const void* name, int wide) {
  char a[80];
  int i;
  if (!name) return 0;
  for (i = 0; i < 79; i++) {
    unsigned c = wide ? ((const wchar16*)name)[i] : ((const uint8_t*)name)[i];
    if (!c) break;
    if (c >= 'a' && c <= 'z') c -= 32;
    a[i] = (char)(c < 128 ? c : '?');
  }
  a[i] = 0;
  return strstr(a, "UNIFIED") || strstr(a, "SCHANNEL") || strstr(a, "SSL") || strstr(a, "TLS");
}
static long acquire(const void* pkg, int wide, DWORD use, const void* auth, struct sechandle* out, int64_t* exp) {
  struct scred* c;
  if (!out) return SEC_E_INVALID_PARAMETER_;
  if (!is_schannel(pkg, wide)) return SEC_E_SECPKG_NOT_FOUND_;
  if (!(use & 2)) return SEC_E_UNSUPPORTED_FUNCTION_; /* so SECPKG_CRED_OUTBOUND (cliente) */
  c = (struct scred*)wzalloc(sizeof(*c));
  if (!c) return SEC_E_INSUFFICIENT_MEMORY_;
  c->magic = CRED_MAGIC;
  if (auth) {
    /* dwFlags depois dos ponteiros: SCHANNEL_CRED tem 5 deles antes (72 no
     * x64, 48 no x86), SCH_CREDENTIALS 4 (52 e 32) */
    DWORD ver = *(const DWORD*)auth;
    int p = (int)sizeof(void*);
    if (ver == 4) c->flags = *(const DWORD*)((const uint8_t*)auth + (p == 8 ? 72 : 48));      /* SCHANNEL_CRED */
    else if (ver == 5) c->flags = *(const DWORD*)((const uint8_t*)auth + (p == 8 ? 52 : 32)); /* SCH_CREDENTIALS */
  }
  out->lower = (uintptr_t)c;
  out->upper = CRED_MAGIC;
  if (exp) *exp = 0x7FFFFFFFFFFFFFFFll;
  if (wine_debug) wlogx("schannel: credencial, flags ", c->flags);
  return SEC_E_OK_;
}
static WINAPI long AcquireCredentialsHandleA(const char* principal, const char* pkg, DWORD use, void* logon,
                                             const void* auth, void* getkey, void* getkeyarg,
                                             struct sechandle* out, int64_t* exp) {
  (void)principal; (void)logon; (void)getkey; (void)getkeyarg;
  return acquire(pkg, 0, use, auth, out, exp);
}
static WINAPI long AcquireCredentialsHandleW(const wchar16* principal, const wchar16* pkg, DWORD use, void* logon,
                                             const void* auth, void* getkey, void* getkeyarg,
                                             struct sechandle* out, int64_t* exp) {
  (void)principal; (void)logon; (void)getkey; (void)getkeyarg;
  return acquire(pkg, 1, use, auth, out, exp);
}
static WINAPI long FreeCredentialsHandle(struct sechandle* h) {
  struct scred* c = cred_of(h);
  if (!c) return SEC_E_INVALID_HANDLE_;
  c->magic = 0;
  k_free(c);
  return SEC_E_OK_;
}

static void ctx_free(struct sctx* x) {
  if (x->hs_thread) { /* a thread esta parada no transporte: acorda e espera ela sair */
    x->abort = 1;
    give_turn(x, 1);
    wait_turn(x, 0);
  }
  if (x->tls) tls_free(x->tls);
  if (x->q) k_free(x->q);
  if (x->out) k_free(x->out);
  x->magic = 0;
  k_free(x);
}

/* devolve o que a biblioteca escreveu no buffer TOKEN de saida */
static long put_token(struct sctx* x, DWORD req, struct secbufdesc* out) {
  struct secbuf* t = 0;
  DWORD i;
  if (out) /* o TOKEN; sem ele, o primeiro EMPTY vira o token (o schannel-rs manda assim) */
    for (i = 0; i < out->n; i++) {
      DWORD ty = SECBUFFER_TYPE(out->b[i].type);
      if (ty == SECBUFFER_TOKEN) {
        t = &out->b[i];
        break;
      }
      if (ty == SECBUFFER_EMPTY && !t) t = &out->b[i];
    }
  if (t) t->type = SECBUFFER_TOKEN;
  if (!t) {
    x->olen = 0;
    return SEC_E_OK_;
  }
  if (!x->olen) {
    t->cb = 0;
    if (req & ISC_REQ_ALLOCATE_MEMORY) t->pv = 0;
    return SEC_E_OK_;
  }
  if (req & ISC_REQ_ALLOCATE_MEMORY) {
    t->pv = (uint8_t*)k_malloc((unsigned)x->olen);
    if (!t->pv) return SEC_E_INSUFFICIENT_MEMORY_;
  } else if (!t->pv || t->cb < (DWORD)x->olen) {
    return SEC_E_BUFFER_TOO_SMALL_;
  }
  memcpy(t->pv, x->out, (size_t)x->olen);
  t->cb = (DWORD)x->olen;
  x->olen = 0;
  return SEC_E_OK_;
}
/* o buffer de entrada com os dados (TOKEN) e o segundo, para EXTRA/MISSING */
static struct secbuf* in_token(struct secbufdesc* in, struct secbuf** spare) {
  struct secbuf* t = 0;
  DWORD i;
  *spare = 0;
  if (!in) return 0;
  for (i = 0; i < in->n; i++) {
    DWORD ty = SECBUFFER_TYPE(in->b[i].type);
    if (!t && ty == SECBUFFER_TOKEN) t = &in->b[i];
    else if (!*spare && ty == SECBUFFER_EMPTY) *spare = &in->b[i];
  }
  return t;
}

static WINAPI long InitializeSecurityContextW(struct sechandle* cred, struct sechandle* ctx, const wchar16* target,
                                              DWORD req, DWORD r1, DWORD rep, struct secbufdesc* in, DWORD r2,
                                              struct sechandle* newctx, struct secbufdesc* out, DWORD* attrs,
                                              int64_t* exp) {
  struct sctx* x = ctx_of(ctx);
  struct secbuf *tok, *spare;
  long st;
  int whole = 0, need = 0, rest;
  (void)r1; (void)rep; (void)r2;
  if (attrs) *attrs = req | 0x8000u /* ISC_RET_STREAM */;
  if (exp) *exp = 0x7FFFFFFFFFFFFFFFll;
  if (!x) { /* primeira chamada: ClientHello */
    struct scred* c = cred_of(cred);
    char host[256];
    int i;
    if (ctx && ctx->lower) return SEC_E_INVALID_HANDLE_;
    if (!c) return SEC_E_INVALID_HANDLE_;
    for (i = 0; target && target[i] && i < 255; i++) host[i] = (char)(target[i] < 128 ? target[i] : '?');
    host[i] = 0;
    x = (struct sctx*)wzalloc(sizeof(*x));
    if (!x) return SEC_E_INSUFFICIENT_MEMORY_;
    x->magic = CTX_MAGIC;
    x->cred_flags = c->flags;
    x->tls = tls_new(host, q_send, q_recv, x, wtls_roots());
    if (!x->tls) {
      k_free(x);
      return SEC_E_INTERNAL_ERROR_;
    }
    x->hs_thread = 1;
    x->turn = 1;
    if (!wthread_internal((void*)hs_thread, x)) {
      x->hs_thread = 0;
      ctx_free(x);
      return SEC_E_INSUFFICIENT_MEMORY_;
    }
    if (wine_debug) wlog("schannel: handshake com ", host);
    wait_turn(x, 0);
    if (newctx) {
      newctx->lower = (uintptr_t)x;
      newctx->upper = CTX_MAGIC;
    }
  } else if (x->shutdown) { /* depois do ApplyControlToken: o close_notify */
    x->shutdown = 0;
    x->olen = 0;
    tls_shutdown(x->tls);
    st = put_token(x, req, out);
    return st;
  } else {
    if (newctx && newctx != ctx) *newctx = *ctx;
    if (x->hs_done) return SEC_E_OK_;
    tok = in_token(in, &spare);
    if (!tok || !tok->pv) return SEC_E_INVALID_TOKEN_;
    whole = whole_records(tok->pv, (int)tok->cb, &need);
    if (!whole) {
      if (spare) {
        spare->type = SECBUFFER_MISSING;
        spare->cb = (DWORD)need;
      }
      return SEC_E_INCOMPLETE_MESSAGE_;
    }
    if (q_put(x, tok->pv, whole) < 0) return SEC_E_INSUFFICIENT_MEMORY_;
    x->starved = 0;
    give_turn(x, 1);
    wait_turn(x, 0);
  }
  /* o que sobrou da entrada (registros nao lidos + o pedaco do fim) */
  rest = x->qlen - x->qpos;
  if (x->rec_left) rest = 0; /* parou no meio de um registro: nao acontece com registros inteiros */
  if (in && whole) {
    tok = in_token(in, &spare);
    rest += (int)tok->cb - whole;
    if (spare && rest > 0) {
      spare->type = SECBUFFER_EXTRA;
      spare->cb = (DWORD)rest;
      spare->pv = tok->pv + tok->cb - rest;
    }
  }
  x->qlen = x->qpos = 0;
  x->rec_left = 0;
  if (x->hs_done < 0) {
    wlog("schannel: handshake falhou: ", tls_conn_error(x->tls));
    x->olen = 0;
    return SEC_E_INTERNAL_ERROR_;
  }
  st = put_token(x, req, out);
  if (st != SEC_E_OK_) return st;
  if (!x->hs_done) return SEC_I_CONTINUE_NEEDED_;
  x->v12 = tls_conn_version(x->tls) == 0x0303;
  if (!tls_conn_cert_ok(x->tls) && !(x->cred_flags & SCH_CRED_MANUAL_CRED_VALIDATION) && !wtls_noverify()) {
    wlog("schannel: certificado recusado: ", tls_conn_security(x->tls));
    return SEC_E_UNTRUSTED_ROOT_;
  }
  if (wine_debug) wlog("schannel: pronto, ", tls_conn_security(x->tls));
  return SEC_E_OK_;
}
static WINAPI long AcceptSecurityContext(void* a, void* b, void* c, DWORD d, DWORD e, void* f, void* g, DWORD* h,
                                         int64_t* i) {
  (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i;
  return SEC_E_UNSUPPORTED_FUNCTION_; /* servidor TLS: nao */
}
static WINAPI long DeleteSecurityContext(struct sechandle* h) {
  struct sctx* x = ctx_of(h);
  if (!x) return SEC_E_INVALID_HANDLE_;
  ctx_free(x);
  return SEC_E_OK_;
}
static WINAPI long FreeContextBuffer(void* p) {
  if (p) k_free(p);
  return SEC_E_OK_;
}
static WINAPI long ApplyControlToken(struct sechandle* h, struct secbufdesc* in) {
  struct sctx* x = ctx_of(h);
  DWORD i;
  if (!x) return SEC_E_INVALID_HANDLE_;
  for (i = 0; in && i < in->n; i++)
    if (in->b[i].pv && in->b[i].cb >= 4 && *(const DWORD*)in->b[i].pv == 1 /* SCHANNEL_SHUTDOWN */) {
      x->shutdown = 1;
      return SEC_E_OK_;
    }
  return SEC_E_UNSUPPORTED_FUNCTION_;
}

static WINAPI long QueryContextAttributesW(struct sechandle* h, DWORD attr, void* buf) {
  struct sctx* x = ctx_of(h);
  if (!x) return SEC_E_INVALID_HANDLE_;
  if (!buf) return SEC_E_INVALID_PARAMETER_;
  switch (attr) {
    case 4: { /* SECPKG_ATTR_STREAM_SIZES */
      DWORD* s = (DWORD*)buf;
      s[0] = x->v12 ? 13 : 5;  /* cabecalho (+ nonce explicito no 1.2) */
      s[1] = x->v12 ? 16 : 17; /* etiqueta GCM (+ tipo interno no 1.3) */
      s[2] = 16384;
      s[3] = 4;
      s[4] = 1;
      return SEC_E_OK_;
    }
    case 0x53: { /* SECPKG_ATTR_REMOTE_CERT_CONTEXT */
      int len = 0;
      const unsigned char* der = tls_peer_cert(x->tls, &len);
      void* c;
      if (!der || len <= 0) return SEC_E_INTERNAL_ERROR_;
      c = wcert_from_tls(der, (DWORD)len, tls_conn_cert_ok(x->tls));
      if (!c) return SEC_E_INSUFFICIENT_MEMORY_;
      *(void**)buf = c;
      return SEC_E_OK_;
    }
    case 0x5a: { /* SECPKG_ATTR_CONNECTION_INFO */
      DWORD* s = (DWORD*)buf;
      s[0] = x->v12 ? 0x800u : 0x2000u; /* SP_PROT_TLS1_2_CLIENT / TLS1_3_CLIENT */
      s[1] = 0x660Eu;                   /* CALG_AES_128 */
      s[2] = 128;
      s[3] = 0;                         /* AEAD: sem hash separado */
      s[4] = 0;
      s[5] = 0xAE06u;                   /* CALG_ECDH_EPHEM */
      s[6] = 256;
      return SEC_E_OK_;
    }
    case 0x23: /* SECPKG_ATTR_APPLICATION_PROTOCOL: sem ALPN */
      memset(buf, 0, 264);
      return SEC_E_OK_;
  }
  if (wine_debug) wlogx("schannel: QueryContextAttributesW sem suporte ", attr);
  return SEC_E_UNSUPPORTED_FUNCTION_;
}

static struct secbuf* find_buf(struct secbufdesc* m, DWORD type) {
  DWORD i;
  for (i = 0; m && i < m->n; i++)
    if (SECBUFFER_TYPE(m->b[i].type) == type) return &m->b[i];
  return 0;
}
static WINAPI long EncryptMessage(struct sechandle* h, DWORD qop, struct secbufdesc* m, DWORD seq) {
  struct sctx* x = ctx_of(h);
  struct secbuf *hd, *dt, *tr;
  int hl, tl;
  (void)qop; (void)seq;
  if (!x || x->hs_done != 1) return SEC_E_INVALID_HANDLE_;
  hd = find_buf(m, SECBUFFER_STREAM_HEADER);
  dt = find_buf(m, SECBUFFER_DATA);
  tr = find_buf(m, SECBUFFER_STREAM_TRAILER);
  if (!hd || !dt || !tr || dt->cb > 16384) return SEC_E_INVALID_PARAMETER_;
  hl = x->v12 ? 13 : 5;
  tl = x->v12 ? 16 : 17;
  if (hd->cb < (DWORD)hl || tr->cb < (DWORD)tl) return SEC_E_BUFFER_TOO_SMALL_;
  x->olen = 0;
  if (tls_write(x->tls, dt->pv, (int)dt->cb) != (int)dt->cb || x->olen != hl + (int)dt->cb + tl) {
    x->olen = 0;
    return SEC_E_INTERNAL_ERROR_;
  }
  /* o registro: cabecalho | dados cifrados | etiqueta, cada pedaco no seu buffer */
  memcpy(hd->pv, x->out, (size_t)hl);
  memcpy(dt->pv, x->out + hl, dt->cb);
  memcpy(tr->pv, x->out + hl + dt->cb, (size_t)tl);
  hd->cb = (DWORD)hl;
  tr->cb = (DWORD)tl;
  x->olen = 0;
  return SEC_E_OK_;
}
static WINAPI long DecryptMessage(struct sechandle* h, struct secbufdesc* m, DWORD seq, DWORD* qop) {
  struct sctx* x = ctx_of(h);
  struct secbuf* dt;
  struct secbuf* slot[4];
  uint8_t* p;
  int n, need, rec, got, hl, k;
  DWORD i;
  long st = SEC_E_OK_;
  (void)seq;
  if (qop) *qop = 0;
  if (!x || x->hs_done != 1) return SEC_E_INVALID_HANDLE_;
  dt = find_buf(m, SECBUFFER_DATA);
  if (!dt || !dt->pv) return SEC_E_INVALID_PARAMETER_;
  p = dt->pv;
  n = (int)dt->cb;
  rec = whole_records(p, n, &need);
  if (!rec) {
    struct secbuf* e = find_buf(m, SECBUFFER_EMPTY);
    if (e) {
      e->type = SECBUFFER_MISSING;
      e->cb = (DWORD)need;
    }
    return SEC_E_INCOMPLETE_MESSAGE_;
  }
  rec = 5 + ((p[3] << 8) | p[4]); /* so o primeiro registro */
  if (q_put(x, p, rec) < 0) return SEC_E_INSUFFICIENT_MEMORY_;
  got = tls_read(x->tls, x->plain, (int)sizeof(x->plain));
  x->qlen = x->qpos = 0;
  x->rec_left = 0;
  if (got == -3) got = 0; /* registro sem dados (NewSessionTicket, KeyUpdate) */
  else if (got == 0) st = SEC_I_CONTEXT_EXPIRED_; /* close_notify */
  else if (got < 0) {
    wlog("schannel: DecryptMessage falhou: ", tls_conn_error(x->tls));
    return SEC_E_DECRYPT_FAILURE_;
  }
  hl = x->v12 ? 13 : 5;
  if (got > rec - hl) return SEC_E_INTERNAL_ERROR_;
  memcpy(p + hl, x->plain, (size_t)got); /* no lugar, como o Windows */
  /* os quatro buffers: cabecalho, dados, resto do registro, e o que veio depois */
  for (i = 0, k = 0; m && i < m->n && k < 4; i++) slot[k++] = &m->b[i];
  if (k < 4) return SEC_E_INVALID_PARAMETER_;
  slot[0]->type = SECBUFFER_STREAM_HEADER;
  slot[0]->pv = p;
  slot[0]->cb = (DWORD)hl;
  slot[1]->type = SECBUFFER_DATA;
  slot[1]->pv = p + hl;
  slot[1]->cb = (DWORD)got;
  slot[2]->type = SECBUFFER_STREAM_TRAILER;
  slot[2]->pv = p + hl + got;
  slot[2]->cb = (DWORD)(rec - hl - got);
  if (n > rec) {
    slot[3]->type = SECBUFFER_EXTRA;
    slot[3]->pv = p + rec;
    slot[3]->cb = (DWORD)(n - rec);
  } else {
    slot[3]->type = SECBUFFER_EMPTY;
    slot[3]->pv = 0;
    slot[3]->cb = 0;
  }
  return st;
}

/* SecPkgInfoW do SChannel (solto com FreeContextBuffer): fCapabilities,
 * wVersion, wRPCID, cbMaxToken, Name, Comment */
static long pkg_info(const void* name, int wide, void** out, int ansi) {
  static const char nm[] = "Microsoft Unified Security Protocol Provider";
  static const char cm[] = "Schannel Security Package";
  size_t ln = sizeof(nm), lc = sizeof(cm), cs = ansi ? 1 : 2, i;
  /* Name e Comment: no x64 em 16 e 24 (alinhados), no x86 em 12 e 16 */
  size_t pn = sizeof(void*) == 8 ? 16 : 12, hd = 32;
  uint8_t* b;
  if (!out) return SEC_E_INVALID_PARAMETER_;
  *out = 0;
  if (!is_schannel(name, wide)) return SEC_E_SECPKG_NOT_FOUND_;
  b = (uint8_t*)k_malloc((unsigned)(hd + (ln + lc) * cs));
  if (!b) return SEC_E_INSUFFICIENT_MEMORY_;
  memset(b, 0, hd);
  *(DWORD*)b = 0x107B3;          /* INTEGRITY|PRIVACY|CONNECTION|MULTI_REQUIRED|EXTENDED_ERROR|IMPERSONATION|ACCEPT_WIN32_NAME|STREAM|MUTUAL_AUTH */
  *(uint16_t*)(b + 4) = 1;       /* wVersion */
  *(uint16_t*)(b + 6) = 0xE;     /* wRPCID: UNISP_RPC_ID */
  *(DWORD*)(b + 8) = 0x6000;     /* cbMaxToken */
  *(void**)(b + pn) = b + hd;
  *(void**)(b + pn + sizeof(void*)) = b + hd + ln * cs;
  for (i = 0; i < ln; i++) {
    if (ansi) b[hd + i] = (uint8_t)nm[i];
    else ((uint16_t*)(b + hd))[i] = (uint8_t)nm[i];
  }
  for (i = 0; i < lc; i++) {
    if (ansi) b[hd + ln + i] = (uint8_t)cm[i];
    else ((uint16_t*)(b + hd + ln * 2))[i] = (uint8_t)cm[i];
  }
  *out = b;
  return SEC_E_OK_;
}
static WINAPI long QuerySecurityPackageInfoW(const wchar16* name, void** out) { return pkg_info(name, 1, out, 0); }
static WINAPI long QuerySecurityPackageInfoA(const char* name, void** out) { return pkg_info(name, 0, out, 1); }
static WINAPI long EnumerateSecurityPackagesW(DWORD* n, void** out) {
  static const wchar16 nm[] = {'S', 'c', 'h', 'a', 'n', 'n', 'e', 'l', 0};
  long r = pkg_info(nm, 1, out, 0);
  if (n) *n = r == SEC_E_OK_ ? 1 : 0;
  return r;
}
static WINAPI long sspi_notsup(void) { return SEC_E_UNSUPPORTED_FUNCTION_; }
/* InitSecurityInterfaceW: a tabela de funcoes do SSPI (SecurityFunctionTableW,
 * versao 1). O libcurl pede na inicializacao (Curl_sspi_global_init) e, sem
 * ela, o curl_global_init devolvia CURLE_FAILED_INIT: o crate curl do
 * discord_dispatch.node entra em panic (assert left == right, 2 x 0) e o
 * renderer do Discord abortava logo depois do login (16/12/2026). */
static void* sspi_table[28];
static WINAPI void* InitSecurityInterfaceW(void) {
  void** t = sspi_table;
  if (!t[3]) {
    int i;
    for (i = 1; i < 28; i++) t[i] = (void*)sspi_notsup;
    t[0] = (void*)(uintptr_t)1; /* dwVersion */
    t[1] = (void*)EnumerateSecurityPackagesW;
    t[3] = (void*)AcquireCredentialsHandleW;
    t[4] = (void*)FreeCredentialsHandle;
    t[5] = 0;
    t[6] = (void*)InitializeSecurityContextW;
    t[7] = (void*)AcceptSecurityContext;
    t[9] = (void*)DeleteSecurityContext;
    t[10] = (void*)ApplyControlToken;
    t[11] = (void*)QueryContextAttributesW;
    t[16] = (void*)FreeContextBuffer;
    t[17] = (void*)QuerySecurityPackageInfoW;
    t[18] = t[19] = 0;
    t[25] = (void*)EncryptMessage;
    t[26] = (void*)DecryptMessage;
  }
  return t;
}
static WINAPI void* InitSecurityInterfaceA(void) { return InitSecurityInterfaceW(); }

#define S(n) {#n, (void*)n}
const struct wine_sym sspi_syms[] = {
    S(QuerySecurityPackageInfoW), S(QuerySecurityPackageInfoA), S(EnumerateSecurityPackagesW),
    S(InitSecurityInterfaceW), S(InitSecurityInterfaceA),
    S(AcquireCredentialsHandleA), S(AcquireCredentialsHandleW), S(FreeCredentialsHandle),
    S(InitializeSecurityContextW), S(AcceptSecurityContext), S(DeleteSecurityContext),
    S(FreeContextBuffer), S(ApplyControlToken), S(QueryContextAttributesW),
    S(EncryptMessage), S(DecryptMessage), {0, 0}};
