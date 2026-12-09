/*
 * crypt.c - CRYPT32: contextos de certificado, lojas em memoria e cadeias.
 *
 * O SODOS nao tem loja de autoridades raiz nem verificador de X.509 fora do
 * NSS do Firefox. Quem usa o verificador do Windows (o crypto/x509 do Go, por
 * exemplo) recebe aqui uma cadeia montada com o certificado e os
 * intermediarios que ele mesmo entregou, com o estado:
 *
 *   padrao                    CERT_TRUST_IS_UNTRUSTED_ROOT: a conexao TLS falha
 *   SET WINE_NOVERIFY=1   sem erro: o certificado NAO e conferido
 *
 * Com WINE_NOVERIFY=1 qualquer servidor passa (inclusive um impostor):
 * e uma escolha explicita de quem liga, avisada na serial a cada cadeia.
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"

struct cert_ctx {
  DWORD encoding;
  uint8_t* encoded;
  DWORD length;
  void* info;
  HANDLE store;
  /* nosso */
  int refs;
  struct cert_ctx* next;   /* na loja */
};

struct trust_status {
  DWORD error, info;
};
struct chain_elem {
  DWORD size;
  struct cert_ctx* cert;
  struct trust_status trust;
  void* revocation;
  void* issuance;
  void* application;
  const wchar16* ext_error;
};
struct simple_chain {
  DWORD size;
  struct trust_status trust;
  DWORD nelems;
  struct chain_elem** elems;
  void* trust_list;
  BOOL has_fresh;
  DWORD fresh;
};
struct chain_ctx {
  DWORD size;
  struct trust_status trust;
  DWORD nchains;
  struct simple_chain** chains;
  DWORD nlower;
  struct chain_ctx** lower;
  BOOL has_fresh;
  DWORD fresh;
  DWORD create_flags;
  uint8_t chain_id[16];
};

int wine_noverify(void); /* sig.c: SET WINE_NOVERIFY=1 */

static struct cert_ctx* ctx_new(const uint8_t* der, DWORD len, DWORD enc) {
  struct cert_ctx* c = (struct cert_ctx*)wzalloc(sizeof(*c) + len);
  if (!c) return 0;
  c->encoding = enc;
  c->encoded = (uint8_t*)(c + 1);
  c->length = len;
  c->refs = 1;
  memcpy(c->encoded, der, len);
  return c;
}

static WINAPI struct cert_ctx* CertCreateCertificateContext(DWORD enc, const uint8_t* der, DWORD len) {
  if (!der || !len) {
    wset_lasterr(ERROR_INVALID_PARAMETER);
    return 0;
  }
  return ctx_new(der, len, enc);
}
static WINAPI BOOL CertFreeCertificateContext(struct cert_ctx* c) {
  /* contextos de loja morrem com ela; os soltos, aqui */
  if (c && !c->store && --c->refs <= 0) k_free(c);
  return 1;
}
static WINAPI struct cert_ctx* CertDuplicateCertificateContext(struct cert_ctx* c) {
  if (c) c->refs++;
  return c;
}
/* ---------- loja ROOT: as autoridades raiz de D:\SODOS\CACERT.PEM ----------
 * O SODOS nao tem a loja do Windows. Quem abre a loja de sistema "ROOT" e
 * enumera (o BoringSSL do Dart/Flutter: CertOpenStore + CertEnumCertificatesInStore)
 * recebe os certificados desse arquivo PEM (a lista da Mozilla, a mesma do
 * pacote ca-certificates do Debian). Quem confere e o proprio programa; sem
 * o arquivo a loja fica vazia como antes. O app_clinica.exe (C8X) falhava
 * com CERTIFICATE_VERIFY_FAILED em todo HTTPS. */
#define CACERT_PATH "D:\\SODOS\\CACERT.PEM"
static int b64val(int c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}
static void store_add_der(struct wobj* o, HANDLE h, const uint8_t* der, DWORD len) {
  struct cert_ctx* n = ctx_new(der, len, 0x10001); /* X509_ASN | PKCS_7_ASN */
  struct cert_ctx** tail;
  if (!n) return;
  n->store = h;
  for (tail = (struct cert_ctx**)&o->p1; *tail; tail = &(*tail)->next) {
  }
  *tail = n;
}
/* cada certificado do CACERT.PEM (tambem as raizes do TLS do WinHTTP, wtls.c) */
int wcacert_each(void (*fn)(void* u, const uint8_t* der, DWORD len), void* u) {
  static const char beg[] = "-----BEGIN CERTIFICATE-----", end[] = "-----END CERTIFICATE-----";
  int size = k_fsize(CACERT_PATH), count = 0;
  char *t, *p;
  uint8_t* der;
  if (size <= 0) {
    wlog("crypt32: loja ROOT vazia (falta " CACERT_PATH ")", 0);
    return 0;
  }
  t = (char*)k_malloc((unsigned)size + 1);
  der = (uint8_t*)k_malloc((unsigned)size);
  if (!t || !der || k_fload(CACERT_PATH, t, size + 1) != size) {
    if (t) k_free(t);
    if (der) k_free(der);
    return 0;
  }
  t[size] = 0;
  for (p = strstr(t, beg); p; p = strstr(p, beg)) {
    char* e;
    uint32_t acc = 0;
    int bits = 0;
    DWORD n = 0;
    p += sizeof(beg) - 1;
    e = strstr(p, end);
    if (!e) break;
    for (; p < e; p++) {
      int v = b64val((uint8_t)*p);
      if (v < 0) continue; /* quebras de linha e o '=' do fim */
      acc = (acc << 6) | (uint32_t)v;
      bits += 6;
      if (bits >= 8) {
        bits -= 8;
        der[n++] = (uint8_t)(acc >> bits);
      }
    }
    if (n > 16 && der[0] == 0x30) { /* SEQUENCE: um certificado DER */
      fn(u, der, n);
      count++;
    }
    p = e + sizeof(end) - 1;
  }
  k_free(t);
  k_free(der);
  return count;
}
struct root_load {
  struct wobj* o;
  HANDLE h;
};
static void root_load_one(void* u, const uint8_t* der, DWORD len) {
  struct root_load* r = (struct root_load*)u;
  store_add_der(r->o, r->h, der, len);
}
static void store_load_roots(struct wobj* o, HANDLE h) {
  struct root_load r;
  int count;
  r.o = o;
  r.h = h;
  count = wcacert_each(root_load_one, &r);
  if (wine_debug) wlogx("crypt32: loja ROOT, certificados ", (uint32_t)count);
}
/* "ROOT" em UTF-16 ou ANSI, sem diferenca de maiusculas */
static int is_root_name(const void* name, int wide) {
  static const char r[] = "ROOT";
  int i;
  if (!name) return 0;
  for (i = 0; i < 5; i++) {
    unsigned c = wide ? ((const wchar16*)name)[i] : ((const uint8_t*)name)[i];
    if (c >= 'a' && c <= 'z') c -= 32;
    if (c != (unsigned)(uint8_t)r[i]) return 0;
  }
  return 1;
}
static HANDLE store_new(int roots) {
  struct wobj* o = wobj_new(OBJ_MISC);
  HANDLE h;
  if (!o) return 0;
  h = wh_new(o);
  if (h && roots) store_load_roots(o, h);
  return h;
}
static WINAPI HANDLE CertOpenStore(uintptr_t prov, DWORD enc, HANDLE cprov, DWORD fl, const void* para) {
  int roots = 0;
  (void)enc; (void)cprov; (void)fl;
  /* CERT_STORE_PROV_SYSTEM_A (9) / _W (10), SYSTEM_REGISTRY_A (12) / _W (13) */
  if (prov == 10 || prov == 13) roots = is_root_name(para, 1);
  else if (prov == 9 || prov == 12) roots = is_root_name(para, 0);
  return store_new(roots);
}
static WINAPI HANDLE CertOpenSystemStoreW(HANDLE prov, const wchar16* name) {
  (void)prov;
  return store_new(is_root_name(name, 1));
}
static WINAPI BOOL CertCloseStore(HANDLE h, DWORD fl) {
  struct wobj* o = wh_get(h, OBJ_MISC);
  struct cert_ctx* c;
  (void)fl;
  if (!o) return 0;
  c = (struct cert_ctx*)o->p1;
  while (c) {
    struct cert_ctx* n = c->next;
    k_free(c);
    c = n;
  }
  o->p1 = 0;
  wh_close(h);
  return 1;
}
static WINAPI BOOL CertAddCertificateContextToStore(HANDLE h, const struct cert_ctx* c, DWORD disp,
                                                    struct cert_ctx** out) {
  struct wobj* o = wh_get(h, OBJ_MISC);
  struct cert_ctx* n;
  struct cert_ctx** tail;
  (void)disp;
  if (!o || !c) {
    wset_lasterr(ERROR_INVALID_PARAMETER);
    return 0;
  }
  n = ctx_new(c->encoded, c->length, c->encoding);
  if (!n) return 0;
  n->store = h;
  for (tail = (struct cert_ctx**)&o->p1; *tail; tail = &(*tail)->next) {
  }
  *tail = n;
  if (out) *out = n;
  return 1;
}
static WINAPI struct cert_ctx* CertEnumCertificatesInStore(HANDLE h, struct cert_ctx* prev) {
  struct wobj* o = wh_get(h, OBJ_MISC);
  if (wine_debug && !prev) wlog("CertEnumCertificatesInStore", 0);
  if (!o) return 0;
  return prev ? prev->next : (struct cert_ctx*)o->p1;
}

static WINAPI BOOL CertGetCertificateChain(HANDLE engine, struct cert_ctx* leaf, const void* time, HANDLE store,
                                           const void* para, DWORD fl, void* res, struct chain_ctx** out) {
  struct wobj* o = wh_get(store, OBJ_MISC);
  struct cert_ctx* c;
  struct chain_ctx* cc;
  struct simple_chain* sc;
  struct chain_elem* el;
  DWORD n = 1, i = 0;
  int ok = wine_noverify();
  DWORD err = ok ? 0 : 0x20; /* CERT_TRUST_IS_UNTRUSTED_ROOT */
  (void)engine; (void)time; (void)para; (void)fl; (void)res;
  if (!leaf || !out) {
    wset_lasterr(ERROR_INVALID_PARAMETER);
    return 0;
  }
  for (c = o ? (struct cert_ctx*)o->p1 : 0; c; c = c->next)
    if (c != leaf && !(c->length == leaf->length && memcmp(c->encoded, leaf->encoded, c->length) == 0)) n++;
  cc = (struct chain_ctx*)wzalloc(sizeof(*cc) + sizeof(void*) + sizeof(*sc) + n * (sizeof(void*) + sizeof(*el)));
  if (!cc) return 0;
  cc->size = sizeof(*cc);
  cc->trust.error = err;
  cc->nchains = 1;
  cc->chains = (struct simple_chain**)(cc + 1);
  sc = (struct simple_chain*)(cc->chains + 1);
  cc->chains[0] = sc;
  sc->size = sizeof(*sc);
  sc->trust.error = err;
  sc->nelems = n;
  sc->elems = (struct chain_elem**)(sc + 1);
  el = (struct chain_elem*)(sc->elems + n);
  /* folha primeiro, depois os intermediarios na ordem em que chegaram */
  sc->elems[i] = &el[i];
  el[i].size = sizeof(*el);
  el[i].cert = leaf;
  i++;
  for (c = o ? (struct cert_ctx*)o->p1 : 0; c; c = c->next) {
    if (c == leaf || (c->length == leaf->length && memcmp(c->encoded, leaf->encoded, c->length) == 0)) continue;
    sc->elems[i] = &el[i];
    el[i].size = sizeof(*el);
    el[i].cert = c;
    i++;
  }
  if (ok) wlog("AVISO: certificado TLS aceito SEM verificacao (WINE_NOVERIFY=1)", 0);
  else wlog("certificado TLS recusado: sem autoridades raiz no SODOS (SET WINE_NOVERIFY=1 aceita sem conferir)", 0);
  *out = cc;
  return 1;
}
static WINAPI void CertFreeCertificateChain(struct chain_ctx* cc) {
  if (cc) k_free(cc);
}
struct policy_status {
  DWORD size, error;
  int32_t chain_index, elem_index;
  void* extra;
};
static WINAPI BOOL CertVerifyCertificateChainPolicy(uintptr_t policy, struct chain_ctx* cc, const void* para,
                                                    struct policy_status* st) {
  (void)policy;
  (void)para;
  st->error = (cc && cc->trust.error == 0) ? 0 : 0x800B0109u; /* CERT_E_UNTRUSTEDROOT */
  st->chain_index = st->error ? 0 : -1;
  st->elem_index = st->error ? 0 : -1;
  return 1;
}
static WINAPI BOOL CryptAcquireContextW(HANDLE* prov, const wchar16* cont, const wchar16* name, DWORD type, DWORD fl) {
  (void)cont; (void)name; (void)type; (void)fl;
  *prov = (HANDLE)(uintptr_t)0x10040;
  return 1;
}
static WINAPI BOOL CryptReleaseContext(HANDLE prov, DWORD fl) {
  (void)prov;
  (void)fl;
  return 1;
}
static WINAPI BOOL CryptGenRandom(HANDLE prov, DWORD n, uint8_t* buf) {
  (void)prov;
  while (n) {
    int k = n > 4096 ? 4096 : (int)n;
    k_random(buf, k);
    buf += k;
    n -= (DWORD)k;
  }
  return 1;
}

/* ---------- CryptCreateHash/HashData/GetHashParam: MD5, SHA-1, SHA-256 ----------
 * 05/12/26: o instalador do Zoom confere o pacote com o CryptoAPI; sem isto
 * os stubs devolviam 0 (falha). Incremental: arquivos grandes nao acumulam. */
#define CALG_MD5 0x8003u
#define CALG_SHA1 0x8004u
#define CALG_SHA_256 0x800Cu
struct whash {
  uint32_t magic, alg;
  uint64_t len;
  uint32_t st[8];
  uint8_t buf[64];
  unsigned nbuf;
  uint8_t out[32];
  int done;
};
#define WHASH_MAGIC 0x48534148u
static uint32_t rol32(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }
static uint32_t ror32(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
static void md5_block(uint32_t* s, const uint8_t* p) {
  static const uint32_t K[64] = {
      0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
      0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
      0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
      0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
      0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
      0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
      0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
      0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
  static const int R[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9, 14, 20, 5, 9,
                            14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                            4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
  uint32_t m[16], a = s[0], b = s[1], c = s[2], d = s[3];
  int i;
  for (i = 0; i < 16; i++) m[i] = p[i * 4] | p[i * 4 + 1] << 8 | p[i * 4 + 2] << 16 | (uint32_t)p[i * 4 + 3] << 24;
  for (i = 0; i < 64; i++) {
    uint32_t f;
    int g;
    if (i < 16) { f = (b & c) | (~b & d); g = i; }
    else if (i < 32) { f = (d & b) | (~d & c); g = (5 * i + 1) & 15; }
    else if (i < 48) { f = b ^ c ^ d; g = (3 * i + 5) & 15; }
    else { f = c ^ (b | ~d); g = (7 * i) & 15; }
    f += a + K[i] + m[g];
    a = d; d = c; c = b;
    b += rol32(f, R[i]);
  }
  s[0] += a; s[1] += b; s[2] += c; s[3] += d;
}
static void sha1_block(uint32_t* s, const uint8_t* p) {
  uint32_t w[80], a = s[0], b = s[1], c = s[2], d = s[3], e = s[4];
  int i;
  for (i = 0; i < 16; i++) w[i] = (uint32_t)p[i * 4] << 24 | p[i * 4 + 1] << 16 | p[i * 4 + 2] << 8 | p[i * 4 + 3];
  for (; i < 80; i++) w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
  for (i = 0; i < 80; i++) {
    uint32_t f, k, t;
    if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
    else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
    else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
    else { f = b ^ c ^ d; k = 0xCA62C1D6; }
    t = rol32(a, 5) + f + e + k + w[i];
    e = d; d = c; c = rol32(b, 30); b = a; a = t;
  }
  s[0] += a; s[1] += b; s[2] += c; s[3] += d; s[4] += e;
}
static void sha256_block(uint32_t* s, const uint8_t* p) {
  static const uint32_t K[64] = {
      0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
      0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
      0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
      0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
      0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
      0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
      0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
      0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
  uint32_t w[64], v[8];
  int i;
  for (i = 0; i < 16; i++) w[i] = (uint32_t)p[i * 4] << 24 | p[i * 4 + 1] << 16 | p[i * 4 + 2] << 8 | p[i * 4 + 3];
  for (; i < 64; i++) {
    uint32_t s0 = ror32(w[i - 15], 7) ^ ror32(w[i - 15], 18) ^ (w[i - 15] >> 3);
    uint32_t s1 = ror32(w[i - 2], 17) ^ ror32(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  for (i = 0; i < 8; i++) v[i] = s[i];
  for (i = 0; i < 64; i++) {
    uint32_t S1 = ror32(v[4], 6) ^ ror32(v[4], 11) ^ ror32(v[4], 25);
    uint32_t ch = (v[4] & v[5]) ^ (~v[4] & v[6]);
    uint32_t t1 = v[7] + S1 + ch + K[i] + w[i];
    uint32_t S0 = ror32(v[0], 2) ^ ror32(v[0], 13) ^ ror32(v[0], 22);
    uint32_t mj = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
    uint32_t t2 = S0 + mj;
    v[7] = v[6]; v[6] = v[5]; v[5] = v[4]; v[4] = v[3] + t1;
    v[3] = v[2]; v[2] = v[1]; v[1] = v[0]; v[0] = t1 + t2;
  }
  for (i = 0; i < 8; i++) s[i] += v[i];
}
static unsigned hash_size(uint32_t alg) { return alg == CALG_MD5 ? 16 : alg == CALG_SHA1 ? 20 : 32; }
static void hash_block(struct whash* h, const uint8_t* p) {
  if (h->alg == CALG_MD5) md5_block(h->st, p);
  else if (h->alg == CALG_SHA1) sha1_block(h->st, p);
  else sha256_block(h->st, p);
}
static void hash_feed(struct whash* h, const uint8_t* p, size_t n) {
  h->len += n;
  while (n) {
    unsigned k = 64 - h->nbuf;
    if (k > n) k = (unsigned)n;
    memcpy(h->buf + h->nbuf, p, k);
    h->nbuf += k;
    p += k;
    n -= k;
    if (h->nbuf == 64) {
      hash_block(h, h->buf);
      h->nbuf = 0;
    }
  }
}
static void hash_finish(struct whash* h) {
  uint64_t bits = h->len * 8;
  uint8_t pad = 0x80, z = 0, lb[8];
  unsigned i, words = h->alg == CALG_MD5 ? 4 : h->alg == CALG_SHA1 ? 5 : 8;
  if (h->done) return;
  hash_feed(h, &pad, 1);
  while (h->nbuf != 56) hash_feed(h, &z, 1);
  for (i = 0; i < 8; i++) lb[i] = h->alg == CALG_MD5 ? (uint8_t)(bits >> (8 * i)) : (uint8_t)(bits >> (56 - 8 * i));
  hash_feed(h, lb, 8);
  for (i = 0; i < words; i++) {
    uint32_t x = h->st[i];
    if (h->alg == CALG_MD5) {
      h->out[i * 4] = (uint8_t)x; h->out[i * 4 + 1] = (uint8_t)(x >> 8);
      h->out[i * 4 + 2] = (uint8_t)(x >> 16); h->out[i * 4 + 3] = (uint8_t)(x >> 24);
    } else {
      h->out[i * 4] = (uint8_t)(x >> 24); h->out[i * 4 + 1] = (uint8_t)(x >> 16);
      h->out[i * 4 + 2] = (uint8_t)(x >> 8); h->out[i * 4 + 3] = (uint8_t)x;
    }
  }
  h->done = 1;
}
static WINAPI BOOL CryptCreateHash(HANDLE prov, DWORD alg, HANDLE key, DWORD fl, HANDLE* out) {
  static const uint32_t md5i[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
  static const uint32_t sha1i[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
  static const uint32_t s256i[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                    0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  struct whash* h;
  (void)prov; (void)key; (void)fl;
  if (!out || (alg != CALG_MD5 && alg != CALG_SHA1 && alg != CALG_SHA_256)) {
    wlogx("CryptCreateHash: algoritmo nao suportado ", alg);
    wset_lasterr(0x80090008u); /* NTE_BAD_ALGID */
    return 0;
  }
  h = (struct whash*)wzalloc(sizeof(*h));
  if (!h) return 0;
  h->magic = WHASH_MAGIC;
  h->alg = alg;
  memcpy(h->st, alg == CALG_MD5 ? md5i : alg == CALG_SHA1 ? sha1i : s256i,
         (alg == CALG_MD5 ? 4 : alg == CALG_SHA1 ? 5 : 8) * sizeof(uint32_t));
  *out = (HANDLE)h;
  return 1;
}
static struct whash* hash_of(HANDLE x) {
  struct whash* h = (struct whash*)x;
  return h && h->magic == WHASH_MAGIC ? h : 0;
}
static WINAPI BOOL CryptHashData(HANDLE x, const uint8_t* p, DWORD n, DWORD fl) {
  struct whash* h = hash_of(x);
  (void)fl;
  if (!h || h->done) return 0;
  if (n) hash_feed(h, p, n);
  return 1;
}
static WINAPI BOOL CryptGetHashParam(HANDLE x, DWORD param, uint8_t* data, DWORD* len, DWORD fl) {
  struct whash* h = hash_of(x);
  unsigned sz;
  (void)fl;
  if (!h || !len) return 0;
  sz = hash_size(h->alg);
  if (param == 1 || param == 4) { /* HP_ALGID, HP_HASHSIZE */
    DWORD v = param == 1 ? h->alg : sz;
    if (data && *len >= 4) memcpy(data, &v, 4);
    *len = 4;
    return 1;
  }
  if (param != 2) return 0; /* HP_HASHVAL */
  if (!data) {
    *len = sz;
    return 1;
  }
  if (*len < sz) {
    *len = sz;
    wset_lasterr(234); /* ERROR_MORE_DATA */
    return 0;
  }
  hash_finish(h);
  memcpy(data, h->out, sz);
  *len = sz;
  return 1;
}
static WINAPI BOOL CryptDestroyHash(HANDLE x) {
  struct whash* h = hash_of(x);
  if (!h) return 0;
  h->magic = 0;
  k_free(h);
  return 1;
}

/* ---------- BCrypt: hash e HMAC (MD5, SHA-1, SHA-256) ----------
 * O .NET (WhatsApp) chama BCryptHash com os pseudo-handles do bcrypt.h
 * (BCRYPT_SHA256_ALG_HANDLE = 0x41...); o FrameworkUdk do WinUI abre o
 * provedor e faz CreateHash/HashData/FinishHash. */
#define ST_OK_ 0
#define ST_INVALID_ ((long)0xC000000D)
#define ST_NOMEM_ ((long)0xC0000017)
#define ST_NOTSUP_ ((long)0xC00000BB)
#define ST_NOTFOUND_ ((long)0xC0000225)
#define ST_SMALL_ ((long)0xC0000023)
struct bcalg {
  uint32_t magic, alg;
  int hmac;
};
struct bchash {
  uint32_t magic;
  struct whash in;
  uint8_t okey[64];
  int hmac;
};
#define BCALG_MAGIC 0x474C4342u
#define BCHASH_MAGIC 0x48484342u
static void whash_init(struct whash* h, uint32_t alg) {
  static const uint32_t md5i[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
  static const uint32_t sha1i[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
  static const uint32_t s256i[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                    0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  memset(h, 0, sizeof(*h));
  h->magic = WHASH_MAGIC;
  h->alg = alg;
  memcpy(h->st, alg == CALG_MD5 ? md5i : alg == CALG_SHA1 ? sha1i : s256i,
         (alg == CALG_MD5 ? 4 : alg == CALG_SHA1 ? 5 : 8) * sizeof(uint32_t));
}
/* handle de verdade ou pseudo-handle (0x21 MD5, 0x31 SHA1, 0x41 SHA256; +0x70 = HMAC) */
static int bc_alg(void* h, uint32_t* alg, int* hmac) {
  uintptr_t v = (uintptr_t)h;
  if (v && v < 0x1000) {
    *hmac = v == 0x91 || v == 0xa1 || v == 0xb1;
    switch (*hmac ? v - 0x70 : v) {
      case 0x21: *alg = CALG_MD5; return 1;
      case 0x31: *alg = CALG_SHA1; return 1;
      case 0x41: *alg = CALG_SHA_256; return 1;
      default: return 0;
    }
  }
  if (!h || ((struct bcalg*)h)->magic != BCALG_MAGIC) return 0;
  *alg = ((struct bcalg*)h)->alg;
  *hmac = ((struct bcalg*)h)->hmac;
  return 1;
}
static int wname_is(const wchar16* w, const char* s) {
  while (*s && *w == (wchar16)(uint8_t)*s) {
    w++;
    s++;
  }
  return !*s && !*w;
}
static WINAPI long BCryptOpenAlgorithmProvider(void** h, const wchar16* name, const wchar16* impl, DWORD fl) {
  struct bcalg* a;
  uint32_t alg;
  (void)impl;
  if (!h || !name) return ST_INVALID_;
  *h = 0;
  if (wname_is(name, "MD5")) alg = CALG_MD5;
  else if (wname_is(name, "SHA1")) alg = CALG_SHA1;
  else if (wname_is(name, "SHA256")) alg = CALG_SHA_256;
  else {
    char* s = wdup16to8(name);
    wlog("BCryptOpenAlgorithmProvider: algoritmo que o WINE nao tem: ", s ? s : "?");
    k_free(s);
    return ST_NOTFOUND_;
  }
  a = (struct bcalg*)wzalloc(sizeof(*a));
  if (!a) return ST_NOMEM_;
  a->magic = BCALG_MAGIC;
  a->alg = alg;
  a->hmac = (fl & 8u) != 0; /* BCRYPT_ALG_HANDLE_HMAC_FLAG */
  *h = a;
  return ST_OK_;
}
static WINAPI long BCryptCloseAlgorithmProvider(void* h, DWORD fl) {
  (void)fl;
  if (h && (uintptr_t)h >= 0x1000 && ((struct bcalg*)h)->magic == BCALG_MAGIC) {
    ((struct bcalg*)h)->magic = 0;
    k_free(h);
  }
  return ST_OK_;
}
static WINAPI long BCryptGetProperty(void* h, const wchar16* prop, uint8_t* out, DWORD n, DWORD* res, DWORD fl) {
  uint32_t alg = CALG_SHA_256, v;
  int hmac;
  (void)fl;
  if (!prop) return ST_INVALID_;
  if (!bc_alg(h, &alg, &hmac) && h && ((struct bchash*)h)->magic == BCHASH_MAGIC) alg = ((struct bchash*)h)->in.alg;
  if (wname_is(prop, "ObjectLength")) v = (uint32_t)sizeof(struct bchash);
  else if (wname_is(prop, "HashDigestLength")) v = hash_size(alg);
  else if (wname_is(prop, "BlockLength") || wname_is(prop, "HashBlockLength")) v = 64;
  else return ST_NOTSUP_;
  if (res) *res = 4;
  if (!out) return ST_OK_;
  if (n < 4) return ST_SMALL_;
  memcpy(out, &v, 4);
  return ST_OK_;
}
static WINAPI long BCryptCreateHash(void* ah, void** out, uint8_t* obj, DWORD objn, const uint8_t* key, DWORD kn,
                                    DWORD fl) {
  struct bchash* h;
  uint32_t alg;
  int hmac;
  (void)obj; (void)objn; (void)fl;
  if (!out || !bc_alg(ah, &alg, &hmac)) return ST_INVALID_;
  h = (struct bchash*)wzalloc(sizeof(*h));
  if (!h) return ST_NOMEM_;
  h->magic = BCHASH_MAGIC;
  whash_init(&h->in, alg);
  if (hmac || (key && kn)) {
    uint8_t k[64], ipad[64];
    unsigned i;
    memset(k, 0, sizeof(k));
    if (kn > 64) {
      struct whash t;
      whash_init(&t, alg);
      hash_feed(&t, key, kn);
      hash_finish(&t);
      memcpy(k, t.out, hash_size(alg));
    } else if (key && kn) {
      memcpy(k, key, kn);
    }
    for (i = 0; i < 64; i++) {
      ipad[i] = k[i] ^ 0x36;
      h->okey[i] = k[i] ^ 0x5c;
    }
    hash_feed(&h->in, ipad, 64);
    h->hmac = 1;
  }
  *out = h;
  return ST_OK_;
}
static struct bchash* bchash_of(void* x) {
  struct bchash* h = (struct bchash*)x;
  return h && h->magic == BCHASH_MAGIC ? h : 0;
}
static WINAPI long BCryptHashData(void* x, const uint8_t* p, DWORD n, DWORD fl) {
  struct bchash* h = bchash_of(x);
  (void)fl;
  if (!h || h->in.done) return ST_INVALID_;
  if (n) hash_feed(&h->in, p, n);
  return ST_OK_;
}
static WINAPI long BCryptFinishHash(void* x, uint8_t* out, DWORD n, DWORD fl) {
  struct bchash* h = bchash_of(x);
  unsigned sz;
  (void)fl;
  if (!h || !out) return ST_INVALID_;
  sz = hash_size(h->in.alg);
  if (n != sz) return ST_INVALID_;
  hash_finish(&h->in);
  if (h->hmac) {
    struct whash o;
    whash_init(&o, h->in.alg);
    hash_feed(&o, h->okey, 64);
    hash_feed(&o, h->in.out, sz);
    hash_finish(&o);
    memcpy(out, o.out, sz);
  } else {
    memcpy(out, h->in.out, sz);
  }
  return ST_OK_;
}
static WINAPI long BCryptDestroyHash(void* x) {
  struct bchash* h = bchash_of(x);
  if (!h) return ST_INVALID_;
  h->magic = 0;
  k_free(h);
  return ST_OK_;
}
static WINAPI long BCryptDuplicateHash(void* x, void** out, uint8_t* obj, DWORD objn, DWORD fl) {
  struct bchash* h = bchash_of(x);
  struct bchash* d;
  (void)obj; (void)objn; (void)fl;
  if (!h || !out) return ST_INVALID_;
  d = (struct bchash*)wzalloc(sizeof(*d));
  if (!d) return ST_NOMEM_;
  *d = *h;
  *out = d;
  return ST_OK_;
}
static WINAPI long BCryptHash(void* ah, const uint8_t* key, DWORD kn, const uint8_t* in, DWORD inn, uint8_t* out,
                              DWORD outn) {
  void* h = 0;
  long r = BCryptCreateHash(ah, &h, 0, 0, key, kn, 0);
  if (r) return r;
  r = BCryptHashData(h, in, inn, 0);
  if (!r) r = BCryptFinishHash(h, out, outn, 0);
  BCryptDestroyHash(h);
  return r;
}

/* ---------- DPAPI (CryptProtectData) ----------
 * O Chromium guarda a chave dos cookies e senhas (os_crypt / safeStorage)
 * protegida pela DPAPI. O SODOS nao tem conta de usuario nem chave mestra:
 * aqui o dado so ganha um cabecalho e um XOR fixo. NAO e protecao de verdade
 * (fica registrado no plano: safeStorage sem seguranca real no SODOS). */
struct data_blob {
  DWORD n;
  uint8_t* p;
};
static const uint8_t dp_magic[8] = {'S', 'O', 'D', 'O', 'S', 'D', 'P', '1'};
typedef void*(WINAPI* dp_la_fn)(DWORD, size_t);
static uint8_t* dp_alloc(size_t n) {
  dp_la_fn f = (dp_la_fn)builtin_lookup("LocalAlloc");
  return f ? (uint8_t*)f(0x40, n) : 0; /* o programa solta com LocalFree */
}
static WINAPI BOOL CryptProtectData(const struct data_blob* in, const wchar16* desc, const struct data_blob* ent,
                                    void* res, void* prompt, DWORD fl, struct data_blob* out) {
  DWORD i;
  (void)desc; (void)ent; (void)res; (void)prompt; (void)fl;
  if (!in || !out) {
    wset_lasterr(87);
    return 0;
  }
  out->p = dp_alloc((size_t)in->n + 8);
  if (!out->p) {
    wset_lasterr(8);
    return 0;
  }
  memcpy(out->p, dp_magic, 8);
  for (i = 0; i < in->n; i++) out->p[8 + i] = in->p[i] ^ (uint8_t)(0x5A + i);
  out->n = in->n + 8;
  return 1;
}
static WINAPI BOOL CryptUnprotectData(const struct data_blob* in, wchar16** desc, const struct data_blob* ent,
                                      void* res, void* prompt, DWORD fl, struct data_blob* out) {
  DWORD i;
  (void)ent; (void)res; (void)prompt; (void)fl;
  if (desc) *desc = 0;
  if (!in || !out || in->n < 8 || memcmp(in->p, dp_magic, 8) != 0) {
    wset_lasterr(13); /* ERROR_INVALID_DATA: protegido em outro Windows */
    return 0;
  }
  out->p = dp_alloc(in->n - 8 + 1);
  if (!out->p) {
    wset_lasterr(8);
    return 0;
  }
  for (i = 0; i < in->n - 8; i++) out->p[i] = in->p[8 + i] ^ (uint8_t)(0x5A + i);
  out->n = in->n - 8;
  return 1;
}
/* memoria do proprio processo: um processo so ve a si mesmo, nada a fazer */
static WINAPI BOOL CryptProtectMemory(void* p, DWORD n, DWORD fl) {
  (void)p; (void)n; (void)fl;
  return 1;
}
static WINAPI BOOL CryptUnprotectMemory(void* p, DWORD n, DWORD fl) {
  (void)p; (void)n; (void)fl;
  return 1;
}

#define S(n) {#n, (void*)n}
const struct wine_sym crypt_syms[] = {
    S(CryptProtectData), S(CryptUnprotectData), S(CryptProtectMemory), S(CryptUnprotectMemory),
    S(CertCreateCertificateContext), S(CertFreeCertificateContext), S(CertDuplicateCertificateContext),
    S(CertOpenStore), S(CertOpenSystemStoreW), S(CertCloseStore), S(CertAddCertificateContextToStore),
    S(CertEnumCertificatesInStore), S(CertGetCertificateChain), S(CertFreeCertificateChain),
    S(CertVerifyCertificateChainPolicy), S(CryptAcquireContextW), S(CryptReleaseContext),
    S(CryptGenRandom), S(CryptCreateHash), S(CryptHashData), S(CryptGetHashParam), S(CryptDestroyHash),
    S(BCryptOpenAlgorithmProvider), S(BCryptCloseAlgorithmProvider), S(BCryptGetProperty), S(BCryptCreateHash),
    S(BCryptHashData), S(BCryptFinishHash), S(BCryptDestroyHash), S(BCryptDuplicateHash), S(BCryptHash),
    {0, 0}};
