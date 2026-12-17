/*
 * sig.c - CRYPT32/WINTRUST: quem assinou um arquivo (CryptQueryObject,
 * CryptMsgGetParam, CertFindCertificateInStore, CertGetNameString).
 *
 * Le o PKCS#7 de assinatura: de um pacote .msix/.appx (AppxSignature.p7x
 * dentro do ZIP) ou de um arquivo .p7b/.p7x. Devolve os certificados e o
 * assinante de verdade do arquivo, mas NAO confere a assinatura (nao ha
 * RSA/ECDSA nem autoridades raiz no WINE.DLL). Por isso so responde com
 *
 *   SET WINE_NOVERIFY=1
 *
 * e avisa na serial. Sem a variavel, CryptQueryObject e WinVerifyTrust
 * falham (TRUST_E_NOSIGNATURE) e o programa trata como arquivo nao assinado.
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"
#include "zip.h"

const uint8_t* wfile_map(const char* path, uint64_t* size, void** tofree); /* file.c */

int wine_noverify(void) {
  char v[8];
  if (k_getenv("WINE_NOVERIFY", v, (int)sizeof(v)) > 0 && v[0] == '1') return 1;
  return k_getenv("WINE_TLS_NOVERIFY", v, (int)sizeof(v)) > 0 && v[0] == '1';
}

/* ---------- DER ---------- */
struct tlv {
  uint8_t tag;
  const uint8_t* val;
  size_t len;
  const uint8_t* raw;   /* comeco do TLV */
  size_t rawlen;
};
static int der_next(const uint8_t** p, const uint8_t* end, struct tlv* t) {
  const uint8_t* s = *p;
  size_t len;
  if (end - s < 2) return 0;
  t->raw = s;
  t->tag = *s++;
  len = *s++;
  if (len & 0x80) {
    int n = (int)(len & 0x7F);
    if (n < 1 || n > 4 || end - s < n) return 0;
    len = 0;
    while (n--) len = (len << 8) | *s++;
  }
  if ((size_t)(end - s) < len) return 0;
  t->val = s;
  t->len = len;
  t->rawlen = (size_t)(s - t->raw) + len;
  *p = s + len;
  return 1;
}

/* ---------- contexto de certificado (mesmo layout do crypt.c) ---------- */
struct blob {
  DWORD cb;
  const uint8_t* pb;
};
struct algid {
  const char* oid;
  struct blob params;
};
struct bitblob {
  DWORD cb;
  const uint8_t* pb;
  DWORD unused;
};
struct cert_info {          /* CERT_INFO: 208 bytes no x64, 112 no x86 */
  DWORD version;
  struct blob serial;
  struct algid sigalg;
  struct blob issuer;
  uint64_t not_before, not_after;
  struct blob subject;
  struct algid key_alg;     /* SubjectPublicKeyInfo.Algorithm */
  struct bitblob key;       /* SubjectPublicKeyInfo.PublicKey */
  struct bitblob issuer_uid, subject_uid;
  DWORD next;
  void* exts;
};
_Static_assert(sizeof(struct cert_info) == (sizeof(void*) == 8 ? 208 : 112), "CERT_INFO"); /* x64 / x86 */

/* OID DER -> "1.2.840.113549.1.1.1" */
static void oid_str(const uint8_t* p, size_t len, char* out, int max) {
  size_t i;
  int o = 0;
  uint32_t v = 0;
  int first = 1;
  for (i = 0; i < len && o < max - 12; i++) {
    v = (v << 7) | (p[i] & 0x7Fu);
    if (p[i] & 0x80) continue;
    if (first) {
      uint32_t a = v < 80 ? v / 40 : 2, b = v < 80 ? v % 40 : v - 80;
      out[o++] = (char)('0' + a);
      out[o++] = '.';
      v = b;
      first = 0;
    } else {
      out[o++] = '.';
    }
    {
      char d[12];
      int k = 0;
      do {
        d[k++] = (char)('0' + v % 10);
        v /= 10;
      } while (v);
      while (k) out[o++] = d[--k];
    }
    v = 0;
  }
  out[o] = 0;
}
static void alg_parse(const struct tlv* seq, struct algid* a, char* oidbuf, int max) {
  const uint8_t* p = seq->val;
  const uint8_t* end = seq->val + seq->len;
  struct tlv oid, par;
  if (!der_next(&p, end, &oid) || oid.tag != 6) return;
  oid_str(oid.val, oid.len, oidbuf, max);
  a->oid = oidbuf;
  if (der_next(&p, end, &par)) {
    a->params.cb = (DWORD)par.rawlen;
    a->params.pb = par.raw;
  }
}
struct cert_ctx {
  DWORD encoding;
  uint8_t* encoded;
  DWORD length;
  struct cert_info* info;
  HANDLE store;
  int refs;
  struct cert_ctx* next;
};

/* Preenche serial/issuer/subject de um certificado DER. */
static int cert_parse(const uint8_t* der, size_t len, struct cert_info* ci, uint8_t* serial_le, size_t smax,
                      char* oids) {
  const uint8_t* p = der;
  const uint8_t* end = der + len;
  struct tlv cert, tbs, t;
  size_t i;
  if (!der_next(&p, end, &cert) || cert.tag != 0x30) return 0;
  p = cert.val;
  end = cert.val + cert.len;
  if (!der_next(&p, end, &tbs) || tbs.tag != 0x30) return 0;
  p = tbs.val;
  end = tbs.val + tbs.len;
  if (!der_next(&p, end, &t)) return 0;
  if (t.tag == 0xA0) { /* versao explicita */
    if (!der_next(&p, end, &t)) return 0;
  }
  if (t.tag != 0x02 || t.len > smax) return 0;
  /* CryptoAPI guarda o numero de serie em little-endian */
  for (i = 0; i < t.len; i++) serial_le[i] = t.val[t.len - 1 - i];
  ci->serial.cb = (DWORD)t.len;
  ci->serial.pb = serial_le;
  if (!der_next(&p, end, &t)) return 0; /* algoritmo */
  if (t.tag == 0x30) alg_parse(&t, &ci->sigalg, oids, 48);
  if (!der_next(&p, end, &t) || t.tag != 0x30) return 0;
  ci->issuer.cb = (DWORD)t.rawlen;
  ci->issuer.pb = t.raw;
  if (!der_next(&p, end, &t)) return 0; /* validade */
  if (!der_next(&p, end, &t) || t.tag != 0x30) return 0;
  ci->subject.cb = (DWORD)t.rawlen;
  ci->subject.pb = t.raw;
  ci->version = 2;
  /* SubjectPublicKeyInfo { AlgorithmIdentifier, BIT STRING } */
  if (der_next(&p, end, &t) && t.tag == 0x30) {
    const uint8_t* q = t.val;
    const uint8_t* qe = t.val + t.len;
    struct tlv alg, key;
    if (der_next(&q, qe, &alg) && alg.tag == 0x30) alg_parse(&alg, &ci->key_alg, oids + 48, 48);
    if (der_next(&q, qe, &key) && key.tag == 3 && key.len > 1) {
      ci->key.unused = key.val[0];
      ci->key.cb = (DWORD)key.len - 1;
      ci->key.pb = key.val + 1;
    }
  }
  return 1;
}

/* Atributo (OID DER de 3 bytes 55 04 xx) de um Name: copia em UTF-8. */
static int name_attr(const uint8_t* name, size_t len, uint8_t which, char* out, int max) {
  const uint8_t* p = name;
  const uint8_t* end = name + len;
  struct tlv seq, set, atv, oid, val;
  if (!der_next(&p, end, &seq) || seq.tag != 0x30) return 0;
  p = seq.val;
  end = seq.val + seq.len;
  while (der_next(&p, end, &set)) {
    const uint8_t* q = set.val;
    const uint8_t* qe = set.val + set.len;
    while (der_next(&q, qe, &atv)) {
      const uint8_t* r = atv.val;
      const uint8_t* re = atv.val + atv.len;
      if (!der_next(&r, re, &oid) || !der_next(&r, re, &val)) continue;
      if (oid.tag == 6 && oid.len == 3 && oid.val[0] == 0x55 && oid.val[1] == 4 && oid.val[2] == which) {
        int n = 0;
        size_t i;
        if (val.tag == 0x1E) { /* BMPString: UTF-16BE */
          for (i = 0; i + 1 < val.len && n < max - 1; i += 2) out[n++] = val.val[i] ? '?' : (char)val.val[i + 1];
        } else {
          for (i = 0; i < val.len && n < max - 1; i++) out[n++] = (char)val.val[i];
        }
        out[n] = 0;
        return n;
      }
    }
  }
  return 0;
}

/* ---------- loja + mensagem de um PKCS#7 ---------- */
struct sigmsg {
  struct cert_ctx* signer;
  struct blob issuer;
  uint8_t serial_le[40];
  DWORD serial_len;
  const uint8_t* auth;   /* conteudo de [0] authenticatedAttributes (SET OF Attribute) */
  DWORD auth_len;
  const uint8_t* unauth; /* conteudo de [1] unauthenticatedAttributes */
  DWORD unauth_len;
  struct blob enc_hash;  /* encryptedDigest */
};

static struct cert_ctx* store_add(struct wobj* store, HANDLE h, const uint8_t* der, size_t len) {
  struct cert_ctx* c = (struct cert_ctx*)wzalloc(sizeof(*c) + sizeof(struct cert_info) + 40 + 96 + len);
  uint8_t* serial;
  char* oids;
  struct cert_ctx** tail;
  if (!c) return 0;
  c->info = (struct cert_info*)(c + 1);
  serial = (uint8_t*)(c->info + 1);
  oids = (char*)serial + 40;
  c->encoded = serial + 40 + 96;
  memcpy(c->encoded, der, len);
  c->length = (DWORD)len;
  c->encoding = 0x10001;
  c->store = h;
  c->refs = 1;
  if (!cert_parse(c->encoded, len, c->info, serial, 40, oids)) {
    k_free(c);
    return 0;
  }
  for (tail = (struct cert_ctx**)&store->p1; *tail; tail = &(*tail)->next) {
  }
  *tail = c;
  return c;
}

/* PKCS#7 SignedData -> certificados na loja e o assinante em msg. */
static int pkcs7_load(const uint8_t* der, size_t len, struct wobj* store, HANDLE hstore, struct sigmsg* msg) {
  const uint8_t* p = der;
  const uint8_t* end = der + len;
  struct tlv ci, t, sd, certs, sis;
  int have_certs = 0;
  if (!der_next(&p, end, &ci) || ci.tag != 0x30) return 0;
  p = ci.val;
  end = ci.val + ci.len;
  if (!der_next(&p, end, &t) || t.tag != 6) return 0;      /* contentType */
  if (!der_next(&p, end, &t) || t.tag != 0xA0) return 0;   /* [0] content */
  p = t.val;
  end = t.val + t.len;
  if (!der_next(&p, end, &sd) || sd.tag != 0x30) return 0; /* SignedData */
  p = sd.val;
  end = sd.val + sd.len;
  if (!der_next(&p, end, &t)) return 0;                    /* version */
  if (!der_next(&p, end, &t)) return 0;                    /* digestAlgorithms */
  if (!der_next(&p, end, &t)) return 0;                    /* contentInfo */
  memset(&sis, 0, sizeof(sis));
  while (der_next(&p, end, &t)) {
    if (t.tag == 0xA0) {
      certs = t;
      have_certs = 1;
    } else if (t.tag == 0x31) {
      sis = t; /* signerInfos */
    }
  }
  if (!have_certs || !sis.val) return 0;
  {
    const uint8_t* q = certs.val;
    const uint8_t* qe = certs.val + certs.len;
    struct tlv c;
    while (der_next(&q, qe, &c))
      if (c.tag == 0x30) store_add(store, hstore, c.raw, c.rawlen);
  }
  {
    /* primeiro SignerInfo: version, issuerAndSerialNumber { issuer, serial } */
    const uint8_t* q = sis.val;
    const uint8_t* qe = sis.val + sis.len;
    struct tlv si, ias, iss, ser;
    struct cert_ctx* c;
    size_t i;
    if (!der_next(&q, qe, &si) || si.tag != 0x30) return 0;
    q = si.val;
    qe = si.val + si.len;
    if (!der_next(&q, qe, &t)) return 0;
    if (!der_next(&q, qe, &ias) || ias.tag != 0x30) return 0;
    {
      /* depois do issuerAndSerialNumber: digestAlgorithm, [0] atributos
       * autenticados, digestEncryptionAlgorithm, encryptedDigest, [1]
       * atributos nao autenticados */
      const uint8_t* r = q;
      struct tlv x;
      while (der_next(&r, qe, &x)) {
        if (x.tag == 0xA0) {
          msg->auth = x.val;
          msg->auth_len = (DWORD)x.len;
        } else if (x.tag == 0xA1) {
          msg->unauth = x.val;
          msg->unauth_len = (DWORD)x.len;
        } else if (x.tag == 0x04) {
          msg->enc_hash.cb = (DWORD)x.len;
          msg->enc_hash.pb = x.val;
        }
      }
    }
    q = ias.val;
    qe = ias.val + ias.len;
    if (!der_next(&q, qe, &iss) || !der_next(&q, qe, &ser) || ser.len > sizeof(msg->serial_le)) return 0;
    for (i = 0; i < ser.len; i++) msg->serial_le[i] = ser.val[ser.len - 1 - i];
    msg->serial_len = (DWORD)ser.len;
    msg->issuer.cb = (DWORD)iss.rawlen;
    msg->issuer.pb = iss.raw;
    for (c = (struct cert_ctx*)store->p1; c; c = c->next)
      if (c->info->serial.cb == msg->serial_len && memcmp(c->info->serial.pb, msg->serial_le, msg->serial_len) == 0 &&
          c->info->issuer.cb == msg->issuer.cb && memcmp(c->info->issuer.pb, msg->issuer.pb, msg->issuer.cb) == 0) {
        msg->signer = c;
        break;
      }
  }
  return msg->signer != 0;
}

/* Acha o PKCS#7 do arquivo: ZIP com AppxSignature.p7x ("PKCX" + DER) ou DER puro. */
#define R16(p) ((uint32_t)(p)[0] | ((uint32_t)(p)[1] << 8))
#define R32(p) (R16(p) | (R16((p) + 2) << 16))
static uint8_t* find_pkcs7(const uint8_t* data, uint64_t size, size_t* len) {
  size_t* len_out = len;
  struct zip z;
  struct zip_entry en;
  if (size > 4 && data[0] == 'P' && data[1] == 'K' && zip_open(&z, data, size)) {
    while (zip_next(&z, &en)) {
      if (wstreq(en.name, "AppxSignature.p7x")) {
        uint8_t* raw = zip_extract(&z, &en);
        if (!raw) return 0;
        if (en.usize > 4 && memcmp(raw, "PKCX", 4) == 0) {
          memmove(raw, raw + 4, (size_t)en.usize - 4);
          *len = (size_t)en.usize - 4;
        } else {
          *len = (size_t)en.usize;
        }
        return raw;
      }
    }
    return 0;
  }
  /* CAB assinado (o v64.cab da CDN do Office): cabecalho com reserva
   * (flags & 4); a reserva do cabecalho comeca com {0x00100000, offset do
   * PKCS#7 no arquivo, tamanho} */
  if (size > 60 && memcmp(data, "MSCF", 4) == 0 && (R16(data + 30) & 4) && R16(data + 36) >= 12) {
    uint32_t off = R32(data + 40 + 4), clen = R32(data + 40 + 8);
    uint8_t* raw;
    if (!off || clen < 16 || (uint64_t)off + clen > size || data[off] != 0x30) return 0;
    raw = (uint8_t*)k_malloc(clen);
    if (!raw) return 0;
    memcpy(raw, data + off, clen);
    *len_out = clen;
    return raw;
  }
  /* PE com Authenticode: diretorio de seguranca (indice 4) aponta, por
   * offset de arquivo, para WIN_CERTIFICATE {len, rev, tipo, PKCS#7} */
  if (size > 0x200 && data[0] == 'M' && data[1] == 'Z') {
    uint32_t pe = R32(data + 0x3C);
    if (pe + 24 + 240 < size && memcmp(data + pe, "PE\0\0", 4) == 0) {
      const uint8_t* opt = data + pe + 24;
      uint32_t dirs = R16(opt) == 0x20B ? 112 : 96;
      uint32_t off = R32(opt + dirs + 8 * 4), len = R32(opt + dirs + 8 * 4 + 4);
      if (off && len > 8 && (uint64_t)off + len <= size && R16(data + off + 6) == 2) {
        uint32_t clen = R32(data + off) - 8;
        uint8_t* raw = (uint8_t*)k_malloc(clen);
        if (!raw) return 0;
        memcpy(raw, data + off + 8, clen);
        *len_out = clen;
        return raw;
      }
    }
    return 0;
  }
  if (size > 4 && size < (8u << 20)) {
    int off = memcmp(data, "PKCX", 4) == 0 ? 4 : 0;
    uint8_t* raw;
    if (data[off] != 0x30) return 0;
    raw = (uint8_t*)k_malloc((unsigned)size);
    if (!raw) return 0;
    memcpy(raw, data + off, (size_t)size - (size_t)off);
    *len = (size_t)size - (size_t)off;
    return raw;
  }
  return 0;
}

static WINAPI BOOL CryptQueryObject(DWORD type, const void* obj, DWORD content, DWORD format, DWORD fl,
                                    DWORD* enc, DWORD* ctype, DWORD* ftype, HANDLE* hstore, HANDLE* hmsg,
                                    const void** ctx) {
  char path[300];
  uint64_t size = 0;
  void* tofree = 0;
  const uint8_t* data;
  uint8_t* p7;
  size_t p7len = 0;
  struct wobj* store;
  struct wobj* msg;
  struct sigmsg* sm;
  HANDLE hs;
  (void)content; (void)format; (void)fl;
  if (hstore) *hstore = 0;
  if (hmsg) *hmsg = 0;
  if (ctx) *ctx = 0;
  if (type != 1) { /* CERT_QUERY_OBJECT_FILE */
    wset_lasterr(0x80092009u);
    return 0;
  }
  wpath16((const wchar16*)obj, path, (int)sizeof(path));
  if (!wine_noverify()) {
    wlog("CryptQueryObject: assinatura nao pode ser conferida no SODOS (SET WINE_NOVERIFY=1 le o assinante sem conferir): ",
         path);
    wset_lasterr(0x800B0100u); /* TRUST_E_NOSIGNATURE */
    return 0;
  }
  {
    /* DIAGNOSTICO (SET WINE_SIGTEST=1): responde com a assinatura do proprio
     * EXE para qualquer arquivo. Serve so para saber se um instalador compara
     * a identidade do certificado; nunca use fora de teste. */
    char v[8];
    if (k_getenv("WINE_SIGTEST", v, (int)sizeof(v)) > 0 && v[0] == '1' && wp()->exe) {
      wlog("DIAGNOSTICO WINE_SIGTEST=1: assinatura do EXE devolvida no lugar da de ", path);
      strncpy(path, wp()->exe->path, sizeof(path) - 1);
    }
  }
  data = wfile_map(path, &size, &tofree);
  if (!data) {
    wset_lasterr(ERROR_FILE_NOT_FOUND);
    return 0;
  }
  p7 = find_pkcs7(data, size, &p7len);
  if (tofree) k_free(tofree);
  store = wobj_new(OBJ_MISC);
  msg = wobj_new(OBJ_MISC);
  sm = (struct sigmsg*)wzalloc(sizeof(*sm));
  if (!p7 || !store || !msg || !sm) {
    wlog("CryptQueryObject: sem assinatura PKCS#7 em ", path);
    wset_lasterr(0x80092009u); /* CRYPT_E_NO_MATCH */
    return 0;
  }
  hs = wh_new(store);
  if (!pkcs7_load(p7, p7len, store, hs, sm)) {
    wlog("CryptQueryObject: PKCS#7 invalido em ", path);
    wset_lasterr(0x80092009u);
    return 0;
  }
  /* os certificados apontam para dentro de p7 (issuer do assinante): fica */
  msg->p1 = sm;
  msg->p2 = 0;
  {
    char cn[128];
    cn[0] = 0;
    name_attr(sm->signer->info->subject.pb, sm->signer->info->subject.cb, 3, cn, (int)sizeof(cn));
    wlog("AVISO: assinatura NAO conferida (WINE_NOVERIFY=1); assinante declarado: ", cn);
    if (wine_debug) {
      uint64_t ser = 0, key = 0;
      DWORD i;
      int ncert = 0;
      struct cert_ctx* c;
      for (i = 0; i < sm->serial_len && i < 8; i++) ser |= (uint64_t)sm->serial_le[i] << (8 * i);
      for (i = 0; i < 8 && i < sm->signer->info->key.cb; i++) key = (key << 8) | sm->signer->info->key.pb[i];
      for (c = (struct cert_ctx*)store->p1; c; c = c->next) ncert++;
      wlog("  arquivo ", path);
      wlogx("  serie (8 bytes baixos) ", ser);
      wlogx("  chave publica, bytes ", sm->signer->info->key.cb);
      wlogx("  chave publica, inicio ", key);
      {
        void wsha256(const uint8_t* data, size_t len, uint8_t out[32]);
        uint8_t h[32];
        uint64_t hk = 0, hc = 0;
        char val[40];
        const uint8_t* vp = sm->signer->info->issuer.pb + sm->signer->info->issuer.cb; /* validade vem depois */
        int k;
        wsha256(sm->signer->info->key.pb, sm->signer->info->key.cb, h);
        for (i = 0; i < 8; i++) hk = (hk << 8) | h[i];
        wsha256(sm->signer->encoded, sm->signer->length, h);
        for (i = 0; i < 8; i++) hc = (hc << 8) | h[i];
        wlogx("  sha256(chave publica) ", hk);
        wlogx("  sha256(certificado) ", hc);
        /* SEQUENCE { UTCTime notBefore, UTCTime notAfter } */
        for (k = 0; k < 36 && k < (int)vp[1]; k++) val[k] = (vp[2 + k] >= 32 && vp[2 + k] < 127) ? (char)vp[2 + k] : '|';
        val[k] = 0;
        wlog("  validade ", val);
        {
          uint64_t hs = 0, hi = 0;
          const uint8_t* q = sm->signer->info->subject.pb;
          const uint8_t* qe = q + sm->signer->info->subject.cb;
          struct tlv seq, set, atv, oid, v;
          wsha256(sm->signer->info->subject.pb, sm->signer->info->subject.cb, h);
          for (i = 0; i < 8; i++) hs = (hs << 8) | h[i];
          wsha256(sm->signer->info->issuer.pb, sm->signer->info->issuer.cb, h);
          for (i = 0; i < 8; i++) hi = (hi << 8) | h[i];
          wlogx("  subject, bytes ", sm->signer->info->subject.cb);
          wlogx("  sha256(subject) ", hs);
          wlogx("  sha256(issuer) ", hi);
          /* cada RDN: OID e valor */
          if (der_next(&q, qe, &seq)) {
            q = seq.val;
            qe = seq.val + seq.len;
            while (der_next(&q, qe, &set)) {
              const uint8_t* r = set.val;
              const uint8_t* re = set.val + set.len;
              while (der_next(&r, re, &atv)) {
                const uint8_t* a = atv.val;
                const uint8_t* ae = atv.val + atv.len;
                char line[160], o2[48];
                size_t n, m;
                if (!der_next(&a, ae, &oid) || !der_next(&a, ae, &v)) continue;
                oid_str(oid.val, oid.len, o2, (int)sizeof(o2));
                strcpy(line, o2);
                strcat(line, v.tag == 0x13 ? " (Printable) = " : v.tag == 0x0C ? " (UTF8) = " : " (outro) = ");
                n = strlen(line);
                for (m = 0; m < v.len && n < sizeof(line) - 1; m++) line[n++] = (char)v.val[m];
                line[n] = 0;
                wlog("    rdn ", line);
              }
            }
          }
        }
      }
      wlogx("  certificados no PKCS#7 ", (uint64_t)ncert);
    }
  }
  if (enc) *enc = 0x10001;
  if (ctype) *ctype = 10; /* CERT_QUERY_CONTENT_PKCS7_SIGNED_EMBED */
  if (ftype) *ftype = 1;  /* BINARY */
  if (hstore) *hstore = hs;
  if (hmsg) *hmsg = wh_new(msg);
  return 1;
}

struct alg_id {
  const char* oid;
  struct blob params;
};
struct signer_info { /* CMSG_SIGNER_INFO */
  DWORD version;
  struct blob issuer;
  struct blob serial;
  struct alg_id hash_alg, enc_alg;
  struct blob enc_hash;
  struct {
    DWORD n;
    void* attrs;
  } auth, unauth;
};
/* ---------- atributos do SignerInfo (CRYPT_ATTRIBUTES) ----------
 * SET OF Attribute { OID, SET OF valor } -> CRYPT_ATTRIBUTES: os vetores de
 * CRYPT_ATTRIBUTE e de blobs primeiro (alinhados), depois os textos dos OIDs
 * e os valores (DER inteiro de cada valor, como o Windows). Com out NULL so
 * devolve o tamanho. O OfficeSetup.exe le assim os parametros de instalacao
 * de uma assinatura aninhada (1.3.6.1.4.1.311.2.4.1). */
struct cblob {
  DWORD cb;
  uint8_t* pb;
};
struct cattr {
  char* oid;
  DWORD n;
  struct cblob* v;
};
struct cattrs {
  DWORD n;
  struct cattr* a;
};
static DWORD attrs_put(const uint8_t* p, DWORD len, struct cattrs* out, uint8_t* mem) {
  const uint8_t* end = p + len;
  const uint8_t* q;
  struct tlv at, oid, set, v;
  DWORD na = 0, nv = 0, nb = 0, total;
  struct cattr* ca;
  struct cblob* cb;
  uint8_t* bytes;
  char o[80];
  /* conta */
  for (q = p; q < end && der_next(&q, end, &at);) {
    const uint8_t* r = at.val;
    const uint8_t* re = at.val + at.len;
    if (at.tag != 0x30 || !der_next(&r, re, &oid) || oid.tag != 6 || !der_next(&r, re, &set)) continue;
    oid_str(oid.val, oid.len, o, (int)sizeof(o));
    na++;
    nb += (DWORD)strlen(o) + 1;
    {
      const uint8_t* s = set.val;
      const uint8_t* se = set.val + set.len;
      while (s < se && der_next(&s, se, &v)) {
        nv++;
        nb += (DWORD)v.rawlen;
      }
    }
  }
  total = na * (DWORD)sizeof(struct cattr) + nv * (DWORD)sizeof(struct cblob) + nb;
  total = (total + (DWORD)sizeof(void*) - 1) & ~((DWORD)sizeof(void*) - 1);
  if (!out) return total;
  ca = (struct cattr*)mem;
  cb = (struct cblob*)(ca + na);
  bytes = (uint8_t*)(cb + nv);
  out->n = na;
  out->a = na ? ca : 0;
  for (q = p; q < end && der_next(&q, end, &at);) {
    const uint8_t* r = at.val;
    const uint8_t* re = at.val + at.len;
    size_t ol;
    if (at.tag != 0x30 || !der_next(&r, re, &oid) || oid.tag != 6 || !der_next(&r, re, &set)) continue;
    oid_str(oid.val, oid.len, o, (int)sizeof(o));
    ol = strlen(o) + 1;
    memcpy(bytes, o, ol);
    ca->oid = (char*)bytes;
    bytes += ol;
    ca->n = 0;
    ca->v = cb;
    {
      const uint8_t* s = set.val;
      const uint8_t* se = set.val + set.len;
      while (s < se && der_next(&s, se, &v)) {
        memcpy(bytes, v.raw, v.rawlen);
        cb->cb = (DWORD)v.rawlen;
        cb->pb = bytes;
        bytes += v.rawlen;
        cb++;
        ca->n++;
      }
    }
    ca++;
  }
  return total;
}

/* ---------- mensagem a decodificar (CryptMsgOpenToDecode) ---------- */
struct msgdec {
  uint8_t* buf;
  DWORD len, cap;
};
static WINAPI HANDLE CryptMsgOpenToDecode(DWORD enc, DWORD fl, DWORD type, HANDLE prov, void* recip, void* stream) {
  struct wobj* o = wobj_new(OBJ_MISC);
  struct msgdec* md = (struct msgdec*)wzalloc(sizeof(struct msgdec));
  (void)enc; (void)fl; (void)type; (void)prov; (void)recip;
  if (stream) wlog("CryptMsgOpenToDecode: modo de fluxo (stream) nao implementado", 0);
  if (!o || !md) {
    wset_lasterr(8);
    return 0;
  }
  o->p1 = 0;
  o->p2 = md;
  return wh_new(o);
}
static WINAPI BOOL CryptMsgUpdate(HANDLE h, const uint8_t* data, DWORD n, BOOL final) {
  struct wobj* o = wh_get(h, OBJ_MISC);
  struct msgdec* md = o ? (struct msgdec*)o->p2 : 0;
  if (!md) {
    wset_lasterr(ERROR_INVALID_PARAMETER);
    return 0;
  }
  if (n) {
    if (md->len + n > md->cap) {
      DWORD cap = md->cap ? md->cap : 4096;
      uint8_t* nb;
      while (cap < md->len + n) cap *= 2;
      nb = (uint8_t*)(md->buf ? k_realloc(md->buf, cap) : k_malloc(cap));
      if (!nb) {
        wset_lasterr(8);
        return 0;
      }
      md->buf = nb;
      md->cap = cap;
    }
    memcpy(md->buf + md->len, data, n);
    md->len += n;
  }
  if (final) {
    /* o buffer fica com a mensagem: os certificados e atributos apontam para ele */
    struct wobj* store = wobj_new(OBJ_MISC);
    struct sigmsg* sm = (struct sigmsg*)wzalloc(sizeof(*sm));
    HANDLE hs;
    if (!store || !sm) {
      wset_lasterr(8);
      return 0;
    }
    hs = wh_new(store);
    if (!pkcs7_load(md->buf, md->len, store, hs, sm)) {
      wlog("CryptMsgUpdate: PKCS#7 que o SODOS nao le", 0);
      wset_lasterr(0x8009310Bu); /* CRYPT_E_ASN1_BADTAG */
      return 0;
    }
    o->p1 = sm;
  }
  return 1;
}

/* ---------- CryptDecodeObject: SPC_SP_OPUS_INFO ----------
 * SpcSpOpusInfo ::= SEQUENCE { programName [0] EXPLICIT SpcString OPTIONAL,
 *                              moreInfo [1] EXPLICIT SpcLink OPTIONAL }
 * SpcString ::= CHOICE { unicode [0] IMPLICIT BMPString, ascii [1] IMPLICIT IA5String }
 * O OfficeSetup.exe tira daqui "~_culture_en-us_..._productreleaseid_...". */
struct opus_info {
  wchar16* program;
  void* more_info;
  void* publisher_info;
};
static WINAPI BOOL CryptDecodeObject(DWORD enc, const char* type, const uint8_t* pb, DWORD cb, DWORD fl, void* out,
                                     DWORD* pcb) {
  int opus = (uintptr_t)type == 2007 || ((uintptr_t)type > 0xFFFF && !strcmp(type, "1.3.6.1.4.1.311.2.1.12"));
  const uint8_t* p = pb;
  const uint8_t* end = pb + cb;
  struct tlv seq, t, s;
  const uint8_t* name = 0;
  DWORD nlen = 0;
  int bmp = 0;
  DWORD need, i;
  (void)enc;
  (void)fl;
  if (!opus) {
    static volatile int said;
    if (!__sync_lock_test_and_set(&said, 1))
      wlog("CryptDecodeObject: tipo sem decodificador no SODOS: ", (uintptr_t)type > 0xFFFF ? type : "(numero)");
    wset_lasterr(ERROR_FILE_NOT_FOUND); /* o que o Windows da para um tipo sem decodificador */
    return 0;
  }
  if (!pcb || !der_next(&p, end, &seq) || seq.tag != 0x30) {
    wset_lasterr(0x8009310Bu);
    return 0;
  }
  p = seq.val;
  end = seq.val + seq.len;
  while (p < end && der_next(&p, end, &t)) {
    if (t.tag == 0xA0) { /* programName */
      const uint8_t* q = t.val;
      if (der_next(&q, t.val + t.len, &s) && (s.tag == 0x80 || s.tag == 0x81)) {
        name = s.val;
        nlen = (DWORD)s.len;
        bmp = s.tag == 0x80;
      }
    }
  }
  if (bmp) nlen /= 2;
  need = (DWORD)sizeof(struct opus_info) + (name ? (nlen + 1) * 2 : 0);
  if (!out) {
    *pcb = need;
    return 1;
  }
  if (*pcb < need) {
    *pcb = need;
    wset_lasterr(ERROR_MORE_DATA);
    return 0;
  }
  {
    struct opus_info* oi = (struct opus_info*)out;
    memset(oi, 0, sizeof(*oi));
    if (name) {
      wchar16* w = (wchar16*)(oi + 1);
      for (i = 0; i < nlen; i++) w[i] = bmp ? (wchar16)((name[2 * i] << 8) | name[2 * i + 1]) : name[i];
      w[nlen] = 0;
      oi->program = w;
    }
  }
  *pcb = need;
  return 1;
}

static WINAPI BOOL CryptMsgGetParam(HANDLE hmsg, DWORD type, DWORD idx, void* data, DWORD* size) {
  struct wobj* o = wh_get(hmsg, OBJ_MISC);
  struct sigmsg* sm = o ? (struct sigmsg*)o->p1 : 0;
  (void)idx;
  if (wine_debug) wlogx("CryptMsgGetParam tipo ", type);
  if (!sm || !size) {
    wset_lasterr(ERROR_INVALID_PARAMETER);
    return 0;
  }
  if (type == 6) { /* CMSG_SIGNER_INFO_PARAM */
    DWORD na = sm->auth ? attrs_put(sm->auth, sm->auth_len, 0, 0) : 0;
    DWORD nu = sm->unauth ? attrs_put(sm->unauth, sm->unauth_len, 0, 0) : 0;
    DWORD need = (DWORD)sizeof(struct signer_info) + na + nu + sm->issuer.cb + sm->serial_len + sm->enc_hash.cb;
    struct signer_info* si = (struct signer_info*)data;
    uint8_t* m;
    if (!data) {
      *size = need;
      return 1;
    }
    if (*size < need) {
      *size = need;
      wset_lasterr(ERROR_MORE_DATA);
      return 0;
    }
    memset(si, 0, sizeof(*si));
    si->version = 1;
    m = (uint8_t*)(si + 1);
    if (sm->auth) attrs_put(sm->auth, sm->auth_len, (struct cattrs*)&si->auth, m);
    m += na;
    if (sm->unauth) attrs_put(sm->unauth, sm->unauth_len, (struct cattrs*)&si->unauth, m);
    m += nu;
    si->issuer.cb = sm->issuer.cb;
    si->issuer.pb = m;
    memcpy(m, sm->issuer.pb, sm->issuer.cb);
    m += sm->issuer.cb;
    si->serial.cb = sm->serial_len;
    si->serial.pb = m;
    memcpy(m, sm->serial_le, sm->serial_len);
    m += sm->serial_len;
    si->enc_hash.cb = sm->enc_hash.cb;
    si->enc_hash.pb = m;
    if (sm->enc_hash.cb) memcpy(m, sm->enc_hash.pb, sm->enc_hash.cb);
    si->hash_alg.oid = "2.16.840.1.101.3.4.2.1"; /* sha256 */
    si->enc_alg.oid = "1.2.840.113549.1.1.1";    /* rsa */
    *size = need;
    return 1;
  }
  if (type == 9 || type == 10) { /* CMSG_SIGNER_AUTH_ATTR_PARAM, CMSG_SIGNER_UNAUTH_ATTR_PARAM */
    const uint8_t* ap = type == 9 ? sm->auth : sm->unauth;
    DWORD alen = type == 9 ? sm->auth_len : sm->unauth_len;
    DWORD need;
    if (!ap) {
      wset_lasterr(0x8009100Du); /* CRYPT_E_ATTRIBUTES_MISSING */
      return 0;
    }
    need = (DWORD)sizeof(struct cattrs) + attrs_put(ap, alen, 0, 0);
    if (!data) {
      *size = need;
      return 1;
    }
    if (*size < need) {
      *size = need;
      wset_lasterr(ERROR_MORE_DATA);
      return 0;
    }
    attrs_put(ap, alen, (struct cattrs*)data, (uint8_t*)data + sizeof(struct cattrs));
    *size = need;
    return 1;
  }
  if (type == 5) { /* CMSG_SIGNER_COUNT_PARAM */
    if (data && *size >= 4) *(DWORD*)data = 1;
    *size = 4;
    return 1;
  }
  wset_lasterr(ERROR_INVALID_PARAMETER);
  return 0;
}
static WINAPI BOOL CryptMsgClose(HANDLE hmsg) {
  if (wh_get(hmsg, OBJ_MISC)) wh_close(hmsg);
  return 1;
}

/* Acha um certificado da loja. CERT_FIND_SUBJECT_CERT (0xB0000): pelo
 * emissor + numero de serie de um CERT_INFO. Outros tipos: o primeiro. */
static WINAPI struct cert_ctx* CertFindCertificateInStore(HANDLE hstore, DWORD enc, DWORD fl, DWORD type,
                                                          const struct cert_info* para, struct cert_ctx* prev) {
  struct wobj* o = wh_get(hstore, OBJ_MISC);
  struct cert_ctx* c;
  (void)enc;
  (void)fl;
  if (wine_debug) wlogx("CertFindCertificateInStore tipo ", type);
  if (!o) return 0;
  for (c = prev ? prev->next : (struct cert_ctx*)o->p1; c; c = c->next) {
    if (type == 0xB0000u && para && c->info) {
      if (c->info->serial.cb == para->serial.cb && memcmp(c->info->serial.pb, para->serial.pb, para->serial.cb) == 0 &&
          c->info->issuer.cb == para->issuer.cb && memcmp(c->info->issuer.pb, para->issuer.pb, para->issuer.cb) == 0)
        return c;
      continue;
    }
    return c;
  }
  wset_lasterr(0x80092004u); /* CRYPT_E_NOT_FOUND */
  return 0;
}

static DWORD put16(const char* s, wchar16* buf, DWORD n) {
  int len = wutf8_to_16(s, -1, 0, 0);
  if (!buf || !n) return (DWORD)len + 1;
  if ((DWORD)len + 1 > n) len = (int)n - 1;
  wutf8_to_16(s, len, buf, len);
  buf[len] = 0;
  return (DWORD)len + 1;
}
/* type 4 (SIMPLE_DISPLAY): CN, senao O. type 3 (ATTR): OID em para ("2.5.4.3"...).
 * O nome sai em UTF-8 em out (o W e o A so mudam a forma de devolver). */
static void cert_name(const struct cert_ctx* c, DWORD type, DWORD fl, const void* para, char* out, int max) {
  const struct blob* name;
  uint8_t which = 3;
  out[0] = 0;
  if (wine_debug) {
    wlogx("CertGetNameString tipo ", type);
    wlogx("  flags ", fl);
    if (type == 3 && para) wlog("  oid ", (const char*)para);
  }
  if (!c || !c->info) return;
  name = (fl & 1) ? &c->info->issuer : &c->info->subject; /* CERT_NAME_ISSUER_FLAG */
  if (type == 3 && para) {
    const char* oid = (const char*)para;
    if (strcmp(oid, "2.5.4.10") == 0) which = 10;
    else if (strcmp(oid, "2.5.4.11") == 0) which = 11;
    else if (strcmp(oid, "2.5.4.6") == 0) which = 6;
    else if (strcmp(oid, "2.5.4.7") == 0) which = 7;
    else if (strcmp(oid, "2.5.4.8") == 0) which = 8;
  }
  if (!name_attr(name->pb, name->cb, which, out, max) && type != 3)
    name_attr(name->pb, name->cb, 10, out, max);
  if (wine_debug) wlog("  CertGetNameString devolve ", out);
}
static WINAPI DWORD CertGetNameStringW(const struct cert_ctx* c, DWORD type, DWORD fl, const void* para, wchar16* buf,
                                       DWORD n) {
  char out[200];
  cert_name(c, type, fl, para, out, (int)sizeof(out));
  return put16(out, buf, n);
}
/* A: o SumatraPDF 3.6 chama na partida (assinante do proprio EXE); sem ele o
 * stub encerrava o processo com 0xC0000139. Os nomes de certificado sao ASCII
 * na pratica: o texto vai como esta. */
static WINAPI DWORD CertGetNameStringA(const struct cert_ctx* c, DWORD type, DWORD fl, const void* para, char* buf,
                                       DWORD n) {
  char out[200];
  DWORD len;
  cert_name(c, type, fl, para, out, (int)sizeof(out));
  len = (DWORD)strlen(out);
  if (!buf || !n) return len + 1;
  if (len + 1 > n) len = n - 1;
  memcpy(buf, out, len);
  buf[len] = 0;
  return len + 1;
}
/* "CN=..., O=..., L=..., S=..., C=..." */
static WINAPI DWORD CertNameToStrW(DWORD enc, const struct blob* name, DWORD type, wchar16* buf, DWORD n) {
  static const struct {
    uint8_t id;
    const char* key;
  } parts[] = {{3, "CN="}, {10, "O="}, {11, "OU="}, {7, "L="}, {8, "S="}, {6, "C="}};
  char out[400], v[128];
  size_t i;
  (void)enc;
  if (wine_debug) wlogx("CertNameToStr tipo ", type);
  out[0] = 0;
  for (i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
    int quote;
    if (!name_attr(name->pb, name->cb, parts[i].id, v, (int)sizeof(v))) continue;
    if (out[0]) strcat(out, ", ");
    strcat(out, parts[i].key);
    quote = strchr(v, ',') != 0;
    if (quote) strcat(out, "\"");
    strcat(out, v);
    if (quote) strcat(out, "\"");
  }
  return put16(out, buf, n);
}

/* O assinante declarado de um arquivo (sem conferir): so com WINE_NOVERIFY. */
static struct cert_ctx* signer_of_file(const char* path, struct wobj** st_out) {
  uint64_t size = 0;
  void* tofree = 0;
  const uint8_t* data = wfile_map(path, &size, &tofree);
  uint8_t* p7;
  size_t p7len = 0;
  struct wobj* store;
  struct sigmsg* sm;
  if (!data) return 0;
  p7 = find_pkcs7(data, size, &p7len);
  if (tofree) k_free(tofree);
  store = wobj_new(OBJ_MISC);
  sm = (struct sigmsg*)wzalloc(sizeof(*sm));
  if (!p7 || !store || !sm) return 0;
  /* store, sm e p7 ficam: o certificado aponta para dentro deles */
  if (!pkcs7_load(p7, p7len, store, wh_new(store), sm)) return 0;
  if (st_out) *st_out = store;
  return sm->signer;
}

/* WTD_STATEACTION_VERIFY: o programa pega o assinante pelos WTHelper* (o
 * instalador do Zoom confere o nome assim, 05/12/26): CRYPT_PROVIDER_DATA,
 * CRYPT_PROVIDER_SGNR e CRYPT_PROVIDER_CERT com os deslocamentos abaixo. */
#define WVT_CHAIN 6
/* deslocamentos do Windows x64 / x86 (o WINE32 tinha os do x64 e o
 * OfficeSetup.exe nao achava o assinante do v64.cab: "Office signature not
 * found") */
#define WP8 (sizeof(void*) == 8)
#define WTD_UNION (WP8 ? 32 : 20)       /* WINTRUST_DATA.dwUnionChoice */
#define WTD_FILE (WP8 ? 40 : 24)        /* .pFile */
#define WTD_ACTION (WP8 ? 48 : 28)      /* .dwStateAction */
#define WTD_STATE (WP8 ? 56 : 32)       /* .hWVTStateData */
#define WFI_PATH (WP8 ? 8 : 4)          /* WINTRUST_FILE_INFO.pcwszFilePath */
#define CPD_SIZE (WP8 ? 240 : 132)      /* CRYPT_PROVIDER_DATA.cbStruct */
#define CPD_WTD (WP8 ? 8 : 4)           /* .pWintrustData */
#define CPD_CSSIGNERS (WP8 ? 120 : 64)  /* .csSigners */
#define CPD_PASSIGNERS (WP8 ? 128 : 68) /* .pasSigners */
#define SGNR_SIZE (WP8 ? 64 : 44)       /* CRYPT_PROVIDER_SGNR */
#define SGNR_CSCHAIN 12
#define SGNR_PASCHAIN 16
#define CERT_SIZE (WP8 ? 88 : 60)       /* CRYPT_PROVIDER_CERT */
#define CERT_PCERT (WP8 ? 8 : 4)
#define CERT_TRUSTEDROOT (WP8 ? 20 : 12)
#define CERT_SELFSIGNED (WP8 ? 24 : 16)
struct wvt_state {
  uint8_t data[256];             /* CRYPT_PROVIDER_DATA */
  uint8_t sgnr[64];              /* CRYPT_PROVIDER_SGNR */
  uint8_t cert[WVT_CHAIN][88];   /* CRYPT_PROVIDER_CERT: assinante, intermediarias, raiz */
};
static int blob_eq(const struct blob* a, const struct blob* b) {
  return a->cb == b->cb && a->cb && memcmp(a->pb, b->pb, a->cb) == 0;
}
/* Cadeia com os certificados que vieram na propria assinatura: o emissor de
 * cada um e quem tem o subject igual ao issuer dele (como o Windows monta,
 * sem a loja de raizes; o instalador do Zoom confere o nome da raiz). */
static int chain_build(struct cert_ctx* leaf, struct wobj* store, struct cert_ctx** out) {
  int n = 0;
  struct cert_ctx* c = leaf;
  while (c && n < WVT_CHAIN) {
    struct cert_ctx* up;
    out[n++] = c;
    if (blob_eq(&c->info->issuer, &c->info->subject)) break; /* auto-assinado */
    for (up = store ? (struct cert_ctx*)store->p1 : 0; up; up = up->next)
      if (up != c && blob_eq(&up->info->subject, &c->info->issuer)) break;
    c = up;
  }
  return n;
}
static void* wvt_state_new(const void* wtd, struct cert_ctx** chain, int n) {
  struct wvt_state* s = (struct wvt_state*)wzalloc(sizeof(*s));
  void* p;
  int i;
  if (!s) return 0;
  *(DWORD*)(s->data + 0) = CPD_SIZE;
  memcpy(s->data + CPD_WTD, &wtd, sizeof(wtd));
  *(DWORD*)(s->data + CPD_CSSIGNERS) = 1;
  p = s->sgnr;
  memcpy(s->data + CPD_PASSIGNERS, &p, sizeof(p));
  *(DWORD*)(s->sgnr + 0) = SGNR_SIZE;
  *(DWORD*)(s->sgnr + SGNR_CSCHAIN) = (DWORD)n;
  p = s->cert;
  memcpy(s->sgnr + SGNR_PASCHAIN, &p, sizeof(p));
  for (i = 0; i < n; i++) {
    uint8_t* c = (uint8_t*)s->cert + CERT_SIZE * i; /* vetor com o passo do Windows */
    *(DWORD*)(c + 0) = CERT_SIZE;
    memcpy(c + CERT_PCERT, &chain[i], sizeof(chain[i]));
    if (i == n - 1 && n > 1) *(DWORD*)(c + CERT_TRUSTEDROOT) = 1;
    if (blob_eq(&chain[i]->info->issuer, &chain[i]->info->subject)) *(DWORD*)(c + CERT_SELFSIGNED) = 1;
  }
  return s;
}

static WINAPI long WinVerifyTrust(HANDLE w, const void* action, void* data) {
  (void)w; (void)action;
  if (wine_noverify()) {
    /* WINTRUST_DATA x64: dwUnionChoice 32, pFile 40, dwStateAction 48,
     * hWVTStateData 56; WINTRUST_FILE_INFO: pcwszFilePath 8 */
    uint8_t* wtd = (uint8_t*)data;
    DWORD act = wtd ? *(DWORD*)(wtd + WTD_ACTION) : 0;
    if (wtd && act == 2) { /* WTD_STATEACTION_CLOSE */
      void* st = *(void**)(wtd + WTD_STATE);
      if (st) k_free(st);
      *(void**)(wtd + WTD_STATE) = 0;
      return 0;
    }
    wlog("AVISO: WinVerifyTrust respondeu OK SEM conferir a assinatura (WINE_NOVERIFY=1)", 0);
    if (wtd && *(DWORD*)(wtd + WTD_UNION) == 1 && *(void**)(wtd + WTD_FILE)) { /* WTD_CHOICE_FILE */
      const wchar16* fp = *(const wchar16**)(*(uint8_t**)(wtd + WTD_FILE) + WFI_PATH);
      if (fp) {
        char path[300];
        struct cert_ctx* c;
        struct wobj* store = 0;
        struct cert_ctx* chain[WVT_CHAIN];
        int nch;
        wpath16(fp, path, (int)sizeof(path));
        c = signer_of_file(path, &store);
        if (!c) {
          wlog("WinVerifyTrust: arquivo sem assinatura: ", path);
          return (long)0x800B0100; /* TRUST_E_NOSIGNATURE */
        }
        {
          char cn[128];
          cn[0] = 0;
          name_attr(c->info->subject.pb, c->info->subject.cb, 3, cn, (int)sizeof(cn));
          wlog("  WinVerifyTrust: arquivo ", path);
          wlog("  WinVerifyTrust: assinante declarado ", cn);
          wlogx("  WinVerifyTrust: acao ", act);
        }
        nch = chain_build(c, store, chain);
        {
          char cn[128];
          cn[0] = 0;
          name_attr(chain[nch - 1]->info->subject.pb, chain[nch - 1]->info->subject.cb, 3, cn, (int)sizeof(cn));
          wlogx("  WinVerifyTrust: certificados na cadeia ", nch);
          wlog("  WinVerifyTrust: topo da cadeia ", cn);
        }
        if (act == 1) *(void**)(wtd + WTD_STATE) = wvt_state_new(data, chain, nch); /* WTD_STATEACTION_VERIFY */
      }
    }
    return 0;
  }
  wlog("WinVerifyTrust: assinatura nao conferida (sem Authenticode no SODOS; SET WINE_NOVERIFY=1 aceita)", 0);
  return (long)0x800B0100; /* TRUST_E_NOSIGNATURE */
}
static WINAPI long WinVerifyTrustEx(HANDLE w, const void* action, void* data) { return WinVerifyTrust(w, action, data); }
static WINAPI void* WTHelperProvDataFromStateData(HANDLE s) { return (void*)s; }
static WINAPI void* WTHelperGetProvSignerFromChain(void* prov, DWORD idx, BOOL counter, DWORD cidx) {
  (void)cidx;
  if (!prov || counter || idx >= *(DWORD*)((uint8_t*)prov + CPD_CSSIGNERS)) return 0;
  return *(uint8_t**)((uint8_t*)prov + CPD_PASSIGNERS) + SGNR_SIZE * idx;
}
static WINAPI void* WTHelperGetProvCertFromChain(void* sgnr, DWORD idx) {
  if (!sgnr || idx >= *(DWORD*)((uint8_t*)sgnr + SGNR_CSCHAIN)) return 0;
  return *(uint8_t**)((uint8_t*)sgnr + SGNR_PASCHAIN) + CERT_SIZE * idx;
}

/* ---------- CertGetEnhancedKeyUsage ----------
 * Extensao extKeyUsage (2.5.29.37) do certificado -> CERT_ENHKEY_USAGE
 * { cUsageIdentifier, rgpszUsageIdentifier } com os OIDs em texto. Sem a
 * extensao: CRYPT_E_NOT_FOUND (vale para todos os usos). O OfficeSetup.exe
 * confere aqui o uso do assinante do v64.cab. */
struct enhkey_usage {
  DWORD n;
  char** oids;
};
static WINAPI BOOL CertGetEnhancedKeyUsage(const struct cert_ctx* c, DWORD fl, struct enhkey_usage* u, DWORD* size) {
  static const uint8_t eku_oid[5] = {0x06, 0x03, 0x55, 0x1D, 0x25};
  const uint8_t* p;
  const uint8_t* end;
  const uint8_t* hit = 0;
  struct tlv t, seq, oid;
  DWORD n = 0, bytes = 0, need, i;
  char o[80];
  (void)fl;
  if (!c || !size || !c->encoded) {
    wset_lasterr(ERROR_INVALID_PARAMETER);
    return 0;
  }
  end = c->encoded + c->length;
  for (p = c->encoded; p + 5 <= end; p++)
    if (!memcmp(p, eku_oid, 5)) {
      hit = p + 5;
      break;
    }
  if (!hit) {
    wset_lasterr(0x80092004u); /* CRYPT_E_NOT_FOUND */
    return 0;
  }
  p = hit;
  if (!der_next(&p, end, &t)) goto bad;
  if (t.tag == 0x01 && !der_next(&p, end, &t)) goto bad; /* critical */
  if (t.tag != 0x04) goto bad;
  p = t.val;
  if (!der_next(&p, t.val + t.len, &seq) || seq.tag != 0x30) goto bad;
  for (p = seq.val; p < seq.val + seq.len && der_next(&p, seq.val + seq.len, &oid);)
    if (oid.tag == 6) {
      oid_str(oid.val, oid.len, o, (int)sizeof(o));
      n++;
      bytes += (DWORD)strlen(o) + 1;
    }
  need = (DWORD)sizeof(struct enhkey_usage) + n * (DWORD)sizeof(char*) + bytes;
  if (!u) {
    *size = need;
    return 1;
  }
  if (*size < need) {
    *size = need;
    wset_lasterr(ERROR_MORE_DATA);
    return 0;
  }
  {
    char** arr = (char**)(u + 1);
    char* str = (char*)(arr + n);
    u->n = n;
    u->oids = n ? arr : 0;
    i = 0;
    for (p = seq.val; p < seq.val + seq.len && der_next(&p, seq.val + seq.len, &oid);)
      if (oid.tag == 6) {
        size_t l;
        oid_str(oid.val, oid.len, o, (int)sizeof(o));
        l = strlen(o) + 1;
        memcpy(str, o, l);
        arr[i++] = str;
        str += l;
      }
  }
  *size = need;
  return 1;
bad:
  wset_lasterr(0x8009310Bu); /* CRYPT_E_ASN1_BADTAG */
  return 0;
}

#define S(n) {#n, (void*)n}
const struct wine_sym sig_syms[] = {S(CryptQueryObject), S(CryptMsgGetParam), S(CryptMsgClose),
                                    S(CryptMsgOpenToDecode), S(CryptMsgUpdate), S(CryptDecodeObject), S(CertGetEnhancedKeyUsage),
                                    S(CertFindCertificateInStore), S(CertGetNameStringW), S(CertGetNameStringA), S(CertNameToStrW),
                                    S(WinVerifyTrust), S(WinVerifyTrustEx), S(WTHelperProvDataFromStateData),
                                    S(WTHelperGetProvSignerFromChain), S(WTHelperGetProvCertFromChain), {0, 0}};
