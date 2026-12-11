/* sshcrypt.c - criptografia do SSH do git do SODOS (veja sshcrypt.h).
 *   SHA-512 (FIPS 180-4); Ed25519 (RFC 8032, no estilo TweetNaCl, de
 *   dominio publico); ChaCha20 (variante original, nonce de 64 bits) e
 *   Poly1305 (RFC 8439, limbs de 26 bits); AES (FIPS 197, so cifrar: o CTR
 *   so precisa disso); Blowfish e bcrypt_pbkdf (OpenBSD).
 * As constantes do SHA-512 e do Blowfish foram geradas (raizes dos primos e
 * digitos hexadecimais de pi), e as do Ed25519 sao calculadas no primeiro
 * uso; sshcrypt_selftest confere tudo com os vetores das RFCs. */
#include <string.h>
#include "sshcrypt.h"

/* ---------------- SHA-512 ---------------- */
static const u64 s5_k[80] = {
  0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL,
  0xe9b5dba58189dbbcULL, 0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL,
  0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL, 0xd807aa98a3030242ULL,
  0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
  0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL,
  0xc19bf174cf692694ULL, 0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL,
  0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL, 0x2de92c6f592b0275ULL,
  0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
  0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL,
  0xbf597fc7beef0ee4ULL, 0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL,
  0x06ca6351e003826fULL, 0x142929670a0e6e70ULL, 0x27b70a8546d22ffcULL,
  0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
  0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL,
  0x92722c851482353bULL, 0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL,
  0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL, 0xd192e819d6ef5218ULL,
  0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
  0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL,
  0x34b0bcb5e19b48a8ULL, 0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL,
  0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL, 0x748f82ee5defb2fcULL,
  0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
  0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL,
  0xc67178f2e372532bULL, 0xca273eceea26619cULL, 0xd186b8c721c0c207ULL,
  0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL, 0x06f067aa72176fbaULL,
  0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
  0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL,
  0x431d67c49c100d4cULL, 0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL,
  0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL,
};
static const u64 s5_h0[8] = {
  0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL,
  0xa54ff53a5f1d36f1ULL, 0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL,
  0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL,
};

#define ROR64(x, n) (((x) >> (n)) | ((x) << (64 - (n))))

static u64 ld64be(const u8* p) {
  return ((u64)p[0] << 56) | ((u64)p[1] << 48) | ((u64)p[2] << 40) | ((u64)p[3] << 32) | ((u64)p[4] << 24) |
         ((u64)p[5] << 16) | ((u64)p[6] << 8) | (u64)p[7];
}

static void st64be(u8* p, u64 v) {
  int i;
  for (i = 7; i >= 0; i--) {
    p[i] = (u8)v;
    v >>= 8;
  }
}

static void s5_block(sha512_ctx* c, const u8* p) {
  u64 w[80], a, b, cc, d, e, f, g, h, t1, t2;
  int i;
  for (i = 0; i < 16; i++) w[i] = ld64be(p + 8 * i);
  for (i = 16; i < 80; i++) {
    u64 s0 = ROR64(w[i - 15], 1) ^ ROR64(w[i - 15], 8) ^ (w[i - 15] >> 7);
    u64 s1 = ROR64(w[i - 2], 19) ^ ROR64(w[i - 2], 61) ^ (w[i - 2] >> 6);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  a = c->h[0];
  b = c->h[1];
  cc = c->h[2];
  d = c->h[3];
  e = c->h[4];
  f = c->h[5];
  g = c->h[6];
  h = c->h[7];
  for (i = 0; i < 80; i++) {
    t1 = h + (ROR64(e, 14) ^ ROR64(e, 18) ^ ROR64(e, 41)) + ((e & f) ^ (~e & g)) + s5_k[i] + w[i];
    t2 = (ROR64(a, 28) ^ ROR64(a, 34) ^ ROR64(a, 39)) + ((a & b) ^ (a & cc) ^ (b & cc));
    h = g;
    g = f;
    f = e;
    e = d + t1;
    d = cc;
    cc = b;
    b = a;
    a = t1 + t2;
  }
  c->h[0] += a;
  c->h[1] += b;
  c->h[2] += cc;
  c->h[3] += d;
  c->h[4] += e;
  c->h[5] += f;
  c->h[6] += g;
  c->h[7] += h;
}

void sha512_init(sha512_ctx* c) {
  int i;
  for (i = 0; i < 8; i++) c->h[i] = s5_h0[i];
  c->len = 0;
  c->n = 0;
}

void sha512_update(sha512_ctx* c, const void* data, int len) {
  const u8* p = (const u8*)data;
  c->len += (u64)len;
  while (len > 0) {
    int k = 128 - c->n;
    if (k > len) k = len;
    memcpy(c->buf + c->n, p, (size_t)k);
    c->n += k;
    p += k;
    len -= k;
    if (c->n == 128) {
      s5_block(c, c->buf);
      c->n = 0;
    }
  }
}

void sha512_final(sha512_ctx* c, u8 out[64]) {
  u64 bits = c->len * 8;
  int i;
  c->buf[c->n++] = 0x80;
  if (c->n > 112) {
    while (c->n < 128) c->buf[c->n++] = 0;
    s5_block(c, c->buf);
    c->n = 0;
  }
  while (c->n < 120) c->buf[c->n++] = 0;
  st64be(c->buf + 120, bits);
  s5_block(c, c->buf);
  for (i = 0; i < 8; i++) st64be(out + 8 * i, c->h[i]);
}

void sha512(const void* data, int len, u8 out[64]) {
  sha512_ctx c;
  sha512_init(&c);
  sha512_update(&c, data, len);
  sha512_final(&c, out);
}

/* ---------------- Ed25519 ---------------- */
typedef long long i64;
typedef i64 gf[16];

static const gf gf0 = { 0 };
static const gf gf1 = { 1 };
/* calculadas em ed_consts: d, 2d, sqrt(-1) e o ponto base (x, y) */
static gf ed_D, ed_D2, ed_I, ed_X, ed_Y;
static int ed_ready;

static const i64 ed_L[32] = { 0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7,
                              0xa2, 0xde, 0xf9, 0xde, 0x14, 0,    0,    0,    0,    0,    0,
                              0,    0,    0,    0,    0,    0,    0,    0,    0,    0x10 };

static void gset(gf r, const gf a) {
  int i;
  for (i = 0; i < 16; i++) r[i] = a[i];
}

static void car(gf o) {
  int i;
  i64 c;
  for (i = 0; i < 16; i++) {
    o[i] += 65536;
    c = o[i] >> 16;
    if (i < 15) o[i + 1] += c - 1;
    else o[0] += 38 * (c - 1);
    o[i] -= c * 65536;
  }
}

static void sel(gf p, gf q, int b) {
  i64 t, c = ~(i64)(b - 1);
  int i;
  for (i = 0; i < 16; i++) {
    t = c & (p[i] ^ q[i]);
    p[i] ^= t;
    q[i] ^= t;
  }
}

static void gpack(u8* o, const gf n) {
  int i, j, b;
  gf m, t;
  for (i = 0; i < 16; i++) t[i] = n[i];
  car(t);
  car(t);
  car(t);
  for (j = 0; j < 2; j++) {
    m[0] = t[0] - 0xffed;
    for (i = 1; i < 15; i++) {
      m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
      m[i - 1] &= 0xffff;
    }
    m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
    b = (int)((m[15] >> 16) & 1);
    m[14] &= 0xffff;
    sel(t, m, 1 - b);
  }
  for (i = 0; i < 16; i++) {
    o[2 * i] = (u8)(t[i] & 0xff);
    o[2 * i + 1] = (u8)(t[i] >> 8);
  }
}

static int gneq(const gf a, const gf b) {
  u8 c[32], d[32];
  gpack(c, a);
  gpack(d, b);
  return memcmp(c, d, 32) != 0;
}

static int gpar(const gf a) {
  u8 d[32];
  gpack(d, a);
  return d[0] & 1;
}

static void gunpack(gf o, const u8* n) {
  int i;
  for (i = 0; i < 16; i++) o[i] = n[2 * i] + ((i64)n[2 * i + 1] << 8);
  o[15] &= 0x7fff;
}

static void gA(gf o, const gf a, const gf b) {
  int i;
  for (i = 0; i < 16; i++) o[i] = a[i] + b[i];
}

static void gZ(gf o, const gf a, const gf b) {
  int i;
  for (i = 0; i < 16; i++) o[i] = a[i] - b[i];
}

static void gM(gf o, const gf a, const gf b) {
  i64 t[31];
  int i, j;
  for (i = 0; i < 31; i++) t[i] = 0;
  for (i = 0; i < 16; i++) {
    i64 ai = a[i];
    for (j = 0; j < 16; j++) t[i + j] += ai * b[j];
  }
  for (i = 0; i < 15; i++) t[i] += 38 * t[i + 16];
  for (i = 0; i < 16; i++) o[i] = t[i];
  car(o);
  car(o);
}

static void gS(gf o, const gf a) { gM(o, a, a); }

/* o = a^e, e de 256 bits little-endian */
static void gpow(gf o, const gf a, const u8 e[32]) {
  gf c;
  int i;
  gset(c, gf1);
  for (i = 255; i >= 0; i--) {
    gS(c, c);
    if ((e[i >> 3] >> (i & 7)) & 1) gM(c, c, a);
  }
  gset(o, c);
}

static void ginv(gf o, const gf in) {
  gf c;
  int a;
  gset(c, in);
  for (a = 253; a >= 0; a--) {
    gS(c, c);
    if (a != 2 && a != 4) gM(c, c, in);
  }
  gset(o, c);
}

static void gpow2523(gf o, const gf in) {
  gf c;
  int a;
  gset(c, in);
  for (a = 250; a >= 0; a--) {
    gS(c, c);
    if (a != 1) gM(c, c, in);
  }
  gset(o, c);
}

static void padd(gf p[4], gf q[4]) {
  gf a, b, c, d, t, e, f, g, h;
  gZ(a, p[1], p[0]);
  gZ(t, q[1], q[0]);
  gM(a, a, t);
  gA(b, p[0], p[1]);
  gA(t, q[0], q[1]);
  gM(b, b, t);
  gM(c, p[3], q[3]);
  gM(c, c, ed_D2);
  gM(d, p[2], q[2]);
  gA(d, d, d);
  gZ(e, b, a);
  gZ(f, d, c);
  gA(g, d, c);
  gA(h, b, a);
  gM(p[0], e, f);
  gM(p[1], h, g);
  gM(p[2], g, f);
  gM(p[3], e, h);
}

static void pswap(gf p[4], gf q[4], int b) {
  int i;
  for (i = 0; i < 4; i++) sel(p[i], q[i], b);
}

static void ppack(u8* r, gf p[4]) {
  gf tx, ty, zi;
  ginv(zi, p[2]);
  gM(tx, p[0], zi);
  gM(ty, p[1], zi);
  gpack(r, ty);
  r[31] ^= (u8)(gpar(tx) << 7);
}

static void pmul(gf p[4], gf q[4], const u8* s) {
  int i;
  gset(p[0], gf0);
  gset(p[1], gf1);
  gset(p[2], gf1);
  gset(p[3], gf0);
  for (i = 255; i >= 0; i--) {
    int b = (s[i / 8] >> (i & 7)) & 1;
    pswap(p, q, b);
    padd(q, p);
    padd(p, p);
    pswap(p, q, b);
  }
}

static void pbase(gf p[4], const u8* s) {
  gf q[4];
  gset(q[0], ed_X);
  gset(q[1], ed_Y);
  gset(q[2], gf1);
  gM(q[3], ed_X, ed_Y);
  pmul(p, q, s);
}

/* -P a partir do y comprimido; -1 se nao e ponto da curva */
static int punpackneg(gf r[4], const u8 p[32]) {
  gf t, chk, num, den, den2, den4, den6;
  gset(r[2], gf1);
  gunpack(r[1], p);
  gS(num, r[1]);
  gM(den, num, ed_D);
  gZ(num, num, r[2]);
  gA(den, r[2], den);
  gS(den2, den);
  gS(den4, den2);
  gM(den6, den4, den2);
  gM(t, den6, num);
  gM(t, t, den);
  gpow2523(t, t);
  gM(t, t, num);
  gM(t, t, den);
  gM(t, t, den);
  gM(r[0], t, den);
  gS(chk, r[0]);
  gM(chk, chk, den);
  if (gneq(chk, num)) gM(r[0], r[0], ed_I);
  gS(chk, r[0]);
  gM(chk, chk, den);
  if (gneq(chk, num)) return -1;
  if (gpar(r[0]) == (p[31] >> 7)) gZ(r[0], gf0, r[0]);
  gM(r[3], r[0], r[1]);
  return 0;
}

static void ed_consts(void) {
  static const gf k121665 = { 0xDB41, 1 }, k121666 = { 0xDB42, 1 }, k4 = { 4 }, k5 = { 5 }, k2 = { 2 };
  u8 e[32], y[32];
  gf t, q[4];
  if (ed_ready) return;
  /* d = -121665/121666 */
  ginv(t, k121666);
  gM(t, t, k121665);
  gZ(ed_D, gf0, t);
  gA(ed_D2, ed_D, ed_D);
  /* sqrt(-1) = 2^((p-1)/4) = 2^(2^253 - 5) */
  memset(e, 0xff, 32);
  e[0] = 0xfb;
  e[31] = 0x1f;
  gpow(ed_I, k2, e);
  /* y = 4/5; x par */
  ginv(t, k5);
  gM(ed_Y, t, k4);
  gpack(y, ed_Y);
  punpackneg(q, y);
  gZ(ed_X, gf0, q[0]);
  ed_ready = 1;
}

static void modL(u8* r, i64 x[64]) {
  i64 carry;
  int i, j;
  for (i = 63; i >= 32; --i) {
    carry = 0;
    for (j = i - 32; j < i - 12; ++j) {
      x[j] += carry - 16 * x[i] * ed_L[j - (i - 32)];
      carry = (x[j] + 128) >> 8;
      x[j] -= carry * 256;
    }
    x[j] += carry;
    x[i] = 0;
  }
  carry = 0;
  for (j = 0; j < 32; j++) {
    x[j] += carry - (x[31] >> 4) * ed_L[j];
    carry = x[j] >> 8;
    x[j] &= 255;
  }
  for (j = 0; j < 32; j++) x[j] -= carry * ed_L[j];
  for (i = 0; i < 32; i++) {
    x[i + 1] += x[i] >> 8;
    r[i] = (u8)(x[i] & 255);
  }
}

static void reduce(u8* r) {
  i64 x[64];
  int i;
  for (i = 0; i < 64; i++) x[i] = (i64)r[i];
  for (i = 0; i < 64; i++) r[i] = 0;
  modL(r, x);
}

void ed25519_pub(u8 pk[32], const u8 seed[32]) {
  u8 d[64];
  gf p[4];
  ed_consts();
  sha512(seed, 32, d);
  d[0] &= 248;
  d[31] &= 127;
  d[31] |= 64;
  pbase(p, d);
  ppack(pk, p);
  memset(d, 0, sizeof(d));
}

void ed25519_sign(u8 sig[64], const u8* m, int n, const u8 seed[32], const u8 pk[32]) {
  u8 d[64], h[64], r[64];
  i64 x[64];
  gf p[4];
  sha512_ctx c;
  int i, j;
  ed_consts();
  sha512(seed, 32, d);
  d[0] &= 248;
  d[31] &= 127;
  d[31] |= 64;
  sha512_init(&c);
  sha512_update(&c, d + 32, 32);
  sha512_update(&c, m, n);
  sha512_final(&c, r);
  reduce(r);
  pbase(p, r);
  ppack(sig, p);
  sha512_init(&c);
  sha512_update(&c, sig, 32);
  sha512_update(&c, pk, 32);
  sha512_update(&c, m, n);
  sha512_final(&c, h);
  reduce(h);
  for (i = 0; i < 64; i++) x[i] = 0;
  for (i = 0; i < 32; i++) x[i] = (i64)r[i];
  for (i = 0; i < 32; i++)
    for (j = 0; j < 32; j++) x[i + j] += h[i] * (i64)d[j];
  modL(sig + 32, x);
  memset(d, 0, sizeof(d));
  memset(r, 0, sizeof(r));
}

int ed25519_verify(const u8 sig[64], const u8* m, int n, const u8 pk[32]) {
  u8 t[32], h[64];
  gf p[4], q[4];
  sha512_ctx c;
  int i;
  ed_consts();
  /* S < L (sem maleabilidade) */
  for (i = 31; i >= 0; i--) {
    if (sig[32 + i] < ed_L[i]) break;
    if (sig[32 + i] > ed_L[i]) return -1;
    if (i == 0) return -1;
  }
  if (punpackneg(q, pk)) return -1;
  sha512_init(&c);
  sha512_update(&c, sig, 32);
  sha512_update(&c, pk, 32);
  sha512_update(&c, m, n);
  sha512_final(&c, h);
  reduce(h);
  pmul(p, q, h);
  pbase(q, sig + 32);
  padd(p, q);
  ppack(t, p);
  return memcmp(t, sig, 32) ? -1 : 0;
}

/* ---------------- ChaCha20 ---------------- */
static u32 ld32le(const u8* p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }

static void st32le(u8* p, u32 v) {
  p[0] = (u8)v;
  p[1] = (u8)(v >> 8);
  p[2] = (u8)(v >> 16);
  p[3] = (u8)(v >> 24);
}

#define ROL32(x, n) (((x) << (n)) | ((x) >> (32 - (n))))
#define QR(a, b, c, d) \
  a += b;              \
  d ^= a;              \
  d = ROL32(d, 16);    \
  c += d;              \
  b ^= c;              \
  b = ROL32(b, 12);    \
  a += b;              \
  d ^= a;              \
  d = ROL32(d, 8);     \
  c += d;              \
  b ^= c;              \
  b = ROL32(b, 7)

static void chacha_block(const u32 in[16], u8 out[64]) {
  u32 x[16];
  int i;
  for (i = 0; i < 16; i++) x[i] = in[i];
  for (i = 0; i < 10; i++) {
    QR(x[0], x[4], x[8], x[12]);
    QR(x[1], x[5], x[9], x[13]);
    QR(x[2], x[6], x[10], x[14]);
    QR(x[3], x[7], x[11], x[15]);
    QR(x[0], x[5], x[10], x[15]);
    QR(x[1], x[6], x[11], x[12]);
    QR(x[2], x[7], x[8], x[13]);
    QR(x[3], x[4], x[9], x[14]);
  }
  for (i = 0; i < 16; i++) st32le(out + 4 * i, x[i] + in[i]);
}

void chacha20_xor(const u8 key[32], const u8 nonce[8], u64 counter, const u8* in, u8* out, int n) {
  u32 s[16];
  u8 ks[64];
  int i, k;
  s[0] = 0x61707865;
  s[1] = 0x3320646e;
  s[2] = 0x79622d32;
  s[3] = 0x6b206574;
  for (i = 0; i < 8; i++) s[4 + i] = ld32le(key + 4 * i);
  s[14] = ld32le(nonce);
  s[15] = ld32le(nonce + 4);
  while (n > 0) {
    s[12] = (u32)counter;
    s[13] = (u32)(counter >> 32);
    chacha_block(s, ks);
    k = n < 64 ? n : 64;
    for (i = 0; i < k; i++) out[i] = in[i] ^ ks[i];
    in += k;
    out += k;
    n -= k;
    counter++;
  }
}

/* ---------------- Poly1305 ---------------- */
void poly1305(u8 tag[16], const u8* m, int n, const u8 key[32]) {
  u32 r0, r1, r2, r3, r4, s1, s2, s3, s4;
  u32 h0 = 0, h1 = 0, h2 = 0, h3 = 0, h4 = 0, c, g0, g1, g2, g3, g4, mask;
  u64 d0, d1, d2, d3, d4, f;
  u8 blk[16];
  r0 = ld32le(key) & 0x3ffffff;
  r1 = (ld32le(key + 3) >> 2) & 0x3ffff03;
  r2 = (ld32le(key + 6) >> 4) & 0x3ffc0ff;
  r3 = (ld32le(key + 9) >> 6) & 0x3f03fff;
  r4 = (ld32le(key + 12) >> 8) & 0x00fffff;
  s1 = r1 * 5;
  s2 = r2 * 5;
  s3 = r3 * 5;
  s4 = r4 * 5;
  while (n > 0) {
    u32 hibit = 1u << 24;
    const u8* b = m;
    if (n < 16) {
      memset(blk, 0, 16);
      memcpy(blk, m, (size_t)n);
      blk[n] = 1;
      hibit = 0;
      b = blk;
    }
    h0 += ld32le(b) & 0x3ffffff;
    h1 += (ld32le(b + 3) >> 2) & 0x3ffffff;
    h2 += (ld32le(b + 6) >> 4) & 0x3ffffff;
    h3 += (ld32le(b + 9) >> 6) & 0x3ffffff;
    h4 += (ld32le(b + 12) >> 8) | hibit;
    d0 = (u64)h0 * r0 + (u64)h1 * s4 + (u64)h2 * s3 + (u64)h3 * s2 + (u64)h4 * s1;
    d1 = (u64)h0 * r1 + (u64)h1 * r0 + (u64)h2 * s4 + (u64)h3 * s3 + (u64)h4 * s2;
    d2 = (u64)h0 * r2 + (u64)h1 * r1 + (u64)h2 * r0 + (u64)h3 * s4 + (u64)h4 * s3;
    d3 = (u64)h0 * r3 + (u64)h1 * r2 + (u64)h2 * r1 + (u64)h3 * r0 + (u64)h4 * s4;
    d4 = (u64)h0 * r4 + (u64)h1 * r3 + (u64)h2 * r2 + (u64)h3 * r1 + (u64)h4 * r0;
    c = (u32)(d0 >> 26);
    h0 = (u32)d0 & 0x3ffffff;
    d1 += c;
    c = (u32)(d1 >> 26);
    h1 = (u32)d1 & 0x3ffffff;
    d2 += c;
    c = (u32)(d2 >> 26);
    h2 = (u32)d2 & 0x3ffffff;
    d3 += c;
    c = (u32)(d3 >> 26);
    h3 = (u32)d3 & 0x3ffffff;
    d4 += c;
    c = (u32)(d4 >> 26);
    h4 = (u32)d4 & 0x3ffffff;
    h0 += c * 5;
    c = h0 >> 26;
    h0 &= 0x3ffffff;
    h1 += c;
    m += 16;
    n -= 16;
  }
  c = h1 >> 26;
  h1 &= 0x3ffffff;
  h2 += c;
  c = h2 >> 26;
  h2 &= 0x3ffffff;
  h3 += c;
  c = h3 >> 26;
  h3 &= 0x3ffffff;
  h4 += c;
  c = h4 >> 26;
  h4 &= 0x3ffffff;
  h0 += c * 5;
  c = h0 >> 26;
  h0 &= 0x3ffffff;
  h1 += c;
  g0 = h0 + 5;
  c = g0 >> 26;
  g0 &= 0x3ffffff;
  g1 = h1 + c;
  c = g1 >> 26;
  g1 &= 0x3ffffff;
  g2 = h2 + c;
  c = g2 >> 26;
  g2 &= 0x3ffffff;
  g3 = h3 + c;
  c = g3 >> 26;
  g3 &= 0x3ffffff;
  g4 = h4 + c - (1u << 26);
  mask = (g4 >> 31) - 1;
  g0 &= mask;
  g1 &= mask;
  g2 &= mask;
  g3 &= mask;
  g4 &= mask;
  mask = ~mask;
  h0 = (h0 & mask) | g0;
  h1 = (h1 & mask) | g1;
  h2 = (h2 & mask) | g2;
  h3 = (h3 & mask) | g3;
  h4 = (h4 & mask) | g4;
  h0 = h0 | (h1 << 26);
  h1 = (h1 >> 6) | (h2 << 20);
  h2 = (h2 >> 12) | (h3 << 14);
  h3 = (h3 >> 18) | (h4 << 8);
  f = (u64)h0 + ld32le(key + 16);
  h0 = (u32)f;
  f = (u64)h1 + ld32le(key + 20) + (f >> 32);
  h1 = (u32)f;
  f = (u64)h2 + ld32le(key + 24) + (f >> 32);
  h2 = (u32)f;
  f = (u64)h3 + ld32le(key + 28) + (f >> 32);
  h3 = (u32)f;
  st32le(tag, h0);
  st32le(tag + 4, h1);
  st32le(tag + 8, h2);
  st32le(tag + 12, h3);
}

/* ---------------- AES ---------------- */
static u8 aes_sbox[256];
static int aes_ready;

static u8 rotl8(u8 x, int s) { return (u8)((x << s) | (x >> (8 - s))); }

static void aes_tables(void) {
  u8 p = 1, q = 1;
  if (aes_ready) return;
  /* 3 gera o grupo multiplicativo de GF(2^8): p anda por ele e q = 1/p */
  do {
    p = (u8)(p ^ (p << 1) ^ ((p & 0x80) ? 0x1B : 0));
    q ^= (u8)(q << 1);
    q ^= (u8)(q << 2);
    q ^= (u8)(q << 4);
    if (q & 0x80) q ^= 0x09;
    aes_sbox[p] = (u8)(q ^ rotl8(q, 1) ^ rotl8(q, 2) ^ rotl8(q, 3) ^ rotl8(q, 4) ^ 0x63);
  } while (p != 1);
  aes_sbox[0] = 0x63;
  aes_ready = 1;
}

static u8 xtime(u8 x) { return (u8)((x << 1) ^ ((x & 0x80) ? 0x1B : 0)); }

void aes_init(aes_ctx* c, const u8* key, int bits) {
  int nk = bits / 32, i, total;
  u8 rcon = 1, t[4];
  aes_tables();
  c->nr = nk + 6;
  total = 4 * (c->nr + 1);
  memcpy(c->rk, key, (size_t)(nk * 4));
  for (i = nk; i < total; i++) {
    memcpy(t, c->rk + 4 * (i - 1), 4);
    if (i % nk == 0) {
      u8 k = t[0];
      t[0] = (u8)(aes_sbox[t[1]] ^ rcon);
      t[1] = aes_sbox[t[2]];
      t[2] = aes_sbox[t[3]];
      t[3] = aes_sbox[k];
      rcon = xtime(rcon);
    } else if (nk > 6 && i % nk == 4) {
      t[0] = aes_sbox[t[0]];
      t[1] = aes_sbox[t[1]];
      t[2] = aes_sbox[t[2]];
      t[3] = aes_sbox[t[3]];
    }
    c->rk[4 * i] = (u8)(c->rk[4 * (i - nk)] ^ t[0]);
    c->rk[4 * i + 1] = (u8)(c->rk[4 * (i - nk) + 1] ^ t[1]);
    c->rk[4 * i + 2] = (u8)(c->rk[4 * (i - nk) + 2] ^ t[2]);
    c->rk[4 * i + 3] = (u8)(c->rk[4 * (i - nk) + 3] ^ t[3]);
  }
}

void aes_block(const aes_ctx* c, const u8 in[16], u8 out[16]) {
  u8 s[16], t[16];
  int r, i;
  for (i = 0; i < 16; i++) s[i] = (u8)(in[i] ^ c->rk[i]);
  for (r = 1; r <= c->nr; r++) {
    /* SubBytes + ShiftRows (coluna i, linha j: s[4i + j]) */
    for (i = 0; i < 4; i++) {
      t[4 * i] = aes_sbox[s[4 * i]];
      t[4 * i + 1] = aes_sbox[s[4 * ((i + 1) & 3) + 1]];
      t[4 * i + 2] = aes_sbox[s[4 * ((i + 2) & 3) + 2]];
      t[4 * i + 3] = aes_sbox[s[4 * ((i + 3) & 3) + 3]];
    }
    if (r < c->nr) {
      for (i = 0; i < 4; i++) {
        u8 a0 = t[4 * i], a1 = t[4 * i + 1], a2 = t[4 * i + 2], a3 = t[4 * i + 3];
        u8 all = (u8)(a0 ^ a1 ^ a2 ^ a3);
        s[4 * i] = (u8)(a0 ^ all ^ xtime((u8)(a0 ^ a1)));
        s[4 * i + 1] = (u8)(a1 ^ all ^ xtime((u8)(a1 ^ a2)));
        s[4 * i + 2] = (u8)(a2 ^ all ^ xtime((u8)(a2 ^ a3)));
        s[4 * i + 3] = (u8)(a3 ^ all ^ xtime((u8)(a3 ^ a0)));
      }
    } else {
      memcpy(s, t, 16);
    }
    for (i = 0; i < 16; i++) s[i] ^= c->rk[16 * r + i];
  }
  memcpy(out, s, 16);
}

void aes_ctr(const aes_ctx* c, u8 ctr[16], const u8* in, u8* out, int n) {
  u8 ks[16];
  int i;
  while (n >= 16) {
    aes_block(c, ctr, ks);
    for (i = 0; i < 16; i++) out[i] = (u8)(in[i] ^ ks[i]);
    for (i = 15; i >= 0; i--)
      if (++ctr[i]) break;
    in += 16;
    out += 16;
    n -= 16;
  }
}

/* ---------------- Blowfish e bcrypt_pbkdf ---------------- */
/* digitos hexadecimais de pi (gerado por python, formula de Machin):
 * P[18] e depois S[4][256] do Blowfish */
static const unsigned bf_pi[1042] = {
  0x243f6a88, 0x85a308d3, 0x13198a2e, 0x03707344, 0xa4093822, 0x299f31d0,
  0x082efa98, 0xec4e6c89, 0x452821e6, 0x38d01377, 0xbe5466cf, 0x34e90c6c,
  0xc0ac29b7, 0xc97c50dd, 0x3f84d5b5, 0xb5470917, 0x9216d5d9, 0x8979fb1b,
  0xd1310ba6, 0x98dfb5ac, 0x2ffd72db, 0xd01adfb7, 0xb8e1afed, 0x6a267e96,
  0xba7c9045, 0xf12c7f99, 0x24a19947, 0xb3916cf7, 0x0801f2e2, 0x858efc16,
  0x636920d8, 0x71574e69, 0xa458fea3, 0xf4933d7e, 0x0d95748f, 0x728eb658,
  0x718bcd58, 0x82154aee, 0x7b54a41d, 0xc25a59b5, 0x9c30d539, 0x2af26013,
  0xc5d1b023, 0x286085f0, 0xca417918, 0xb8db38ef, 0x8e79dcb0, 0x603a180e,
  0x6c9e0e8b, 0xb01e8a3e, 0xd71577c1, 0xbd314b27, 0x78af2fda, 0x55605c60,
  0xe65525f3, 0xaa55ab94, 0x57489862, 0x63e81440, 0x55ca396a, 0x2aab10b6,
  0xb4cc5c34, 0x1141e8ce, 0xa15486af, 0x7c72e993, 0xb3ee1411, 0x636fbc2a,
  0x2ba9c55d, 0x741831f6, 0xce5c3e16, 0x9b87931e, 0xafd6ba33, 0x6c24cf5c,
  0x7a325381, 0x28958677, 0x3b8f4898, 0x6b4bb9af, 0xc4bfe81b, 0x66282193,
  0x61d809cc, 0xfb21a991, 0x487cac60, 0x5dec8032, 0xef845d5d, 0xe98575b1,
  0xdc262302, 0xeb651b88, 0x23893e81, 0xd396acc5, 0x0f6d6ff3, 0x83f44239,
  0x2e0b4482, 0xa4842004, 0x69c8f04a, 0x9e1f9b5e, 0x21c66842, 0xf6e96c9a,
  0x670c9c61, 0xabd388f0, 0x6a51a0d2, 0xd8542f68, 0x960fa728, 0xab5133a3,
  0x6eef0b6c, 0x137a3be4, 0xba3bf050, 0x7efb2a98, 0xa1f1651d, 0x39af0176,
  0x66ca593e, 0x82430e88, 0x8cee8619, 0x456f9fb4, 0x7d84a5c3, 0x3b8b5ebe,
  0xe06f75d8, 0x85c12073, 0x401a449f, 0x56c16aa6, 0x4ed3aa62, 0x363f7706,
  0x1bfedf72, 0x429b023d, 0x37d0d724, 0xd00a1248, 0xdb0fead3, 0x49f1c09b,
  0x075372c9, 0x80991b7b, 0x25d479d8, 0xf6e8def7, 0xe3fe501a, 0xb6794c3b,
  0x976ce0bd, 0x04c006ba, 0xc1a94fb6, 0x409f60c4, 0x5e5c9ec2, 0x196a2463,
  0x68fb6faf, 0x3e6c53b5, 0x1339b2eb, 0x3b52ec6f, 0x6dfc511f, 0x9b30952c,
  0xcc814544, 0xaf5ebd09, 0xbee3d004, 0xde334afd, 0x660f2807, 0x192e4bb3,
  0xc0cba857, 0x45c8740f, 0xd20b5f39, 0xb9d3fbdb, 0x5579c0bd, 0x1a60320a,
  0xd6a100c6, 0x402c7279, 0x679f25fe, 0xfb1fa3cc, 0x8ea5e9f8, 0xdb3222f8,
  0x3c7516df, 0xfd616b15, 0x2f501ec8, 0xad0552ab, 0x323db5fa, 0xfd238760,
  0x53317b48, 0x3e00df82, 0x9e5c57bb, 0xca6f8ca0, 0x1a87562e, 0xdf1769db,
  0xd542a8f6, 0x287effc3, 0xac6732c6, 0x8c4f5573, 0x695b27b0, 0xbbca58c8,
  0xe1ffa35d, 0xb8f011a0, 0x10fa3d98, 0xfd2183b8, 0x4afcb56c, 0x2dd1d35b,
  0x9a53e479, 0xb6f84565, 0xd28e49bc, 0x4bfb9790, 0xe1ddf2da, 0xa4cb7e33,
  0x62fb1341, 0xcee4c6e8, 0xef20cada, 0x36774c01, 0xd07e9efe, 0x2bf11fb4,
  0x95dbda4d, 0xae909198, 0xeaad8e71, 0x6b93d5a0, 0xd08ed1d0, 0xafc725e0,
  0x8e3c5b2f, 0x8e7594b7, 0x8ff6e2fb, 0xf2122b64, 0x8888b812, 0x900df01c,
  0x4fad5ea0, 0x688fc31c, 0xd1cff191, 0xb3a8c1ad, 0x2f2f2218, 0xbe0e1777,
  0xea752dfe, 0x8b021fa1, 0xe5a0cc0f, 0xb56f74e8, 0x18acf3d6, 0xce89e299,
  0xb4a84fe0, 0xfd13e0b7, 0x7cc43b81, 0xd2ada8d9, 0x165fa266, 0x80957705,
  0x93cc7314, 0x211a1477, 0xe6ad2065, 0x77b5fa86, 0xc75442f5, 0xfb9d35cf,
  0xebcdaf0c, 0x7b3e89a0, 0xd6411bd3, 0xae1e7e49, 0x00250e2d, 0x2071b35e,
  0x226800bb, 0x57b8e0af, 0x2464369b, 0xf009b91e, 0x5563911d, 0x59dfa6aa,
  0x78c14389, 0xd95a537f, 0x207d5ba2, 0x02e5b9c5, 0x83260376, 0x6295cfa9,
  0x11c81968, 0x4e734a41, 0xb3472dca, 0x7b14a94a, 0x1b510052, 0x9a532915,
  0xd60f573f, 0xbc9bc6e4, 0x2b60a476, 0x81e67400, 0x08ba6fb5, 0x571be91f,
  0xf296ec6b, 0x2a0dd915, 0xb6636521, 0xe7b9f9b6, 0xff34052e, 0xc5855664,
  0x53b02d5d, 0xa99f8fa1, 0x08ba4799, 0x6e85076a, 0x4b7a70e9, 0xb5b32944,
  0xdb75092e, 0xc4192623, 0xad6ea6b0, 0x49a7df7d, 0x9cee60b8, 0x8fedb266,
  0xecaa8c71, 0x699a17ff, 0x5664526c, 0xc2b19ee1, 0x193602a5, 0x75094c29,
  0xa0591340, 0xe4183a3e, 0x3f54989a, 0x5b429d65, 0x6b8fe4d6, 0x99f73fd6,
  0xa1d29c07, 0xefe830f5, 0x4d2d38e6, 0xf0255dc1, 0x4cdd2086, 0x8470eb26,
  0x6382e9c6, 0x021ecc5e, 0x09686b3f, 0x3ebaefc9, 0x3c971814, 0x6b6a70a1,
  0x687f3584, 0x52a0e286, 0xb79c5305, 0xaa500737, 0x3e07841c, 0x7fdeae5c,
  0x8e7d44ec, 0x5716f2b8, 0xb03ada37, 0xf0500c0d, 0xf01c1f04, 0x0200b3ff,
  0xae0cf51a, 0x3cb574b2, 0x25837a58, 0xdc0921bd, 0xd19113f9, 0x7ca92ff6,
  0x94324773, 0x22f54701, 0x3ae5e581, 0x37c2dadc, 0xc8b57634, 0x9af3dda7,
  0xa9446146, 0x0fd0030e, 0xecc8c73e, 0xa4751e41, 0xe238cd99, 0x3bea0e2f,
  0x3280bba1, 0x183eb331, 0x4e548b38, 0x4f6db908, 0x6f420d03, 0xf60a04bf,
  0x2cb81290, 0x24977c79, 0x5679b072, 0xbcaf89af, 0xde9a771f, 0xd9930810,
  0xb38bae12, 0xdccf3f2e, 0x5512721f, 0x2e6b7124, 0x501adde6, 0x9f84cd87,
  0x7a584718, 0x7408da17, 0xbc9f9abc, 0xe94b7d8c, 0xec7aec3a, 0xdb851dfa,
  0x63094366, 0xc464c3d2, 0xef1c1847, 0x3215d908, 0xdd433b37, 0x24c2ba16,
  0x12a14d43, 0x2a65c451, 0x50940002, 0x133ae4dd, 0x71dff89e, 0x10314e55,
  0x81ac77d6, 0x5f11199b, 0x043556f1, 0xd7a3c76b, 0x3c11183b, 0x5924a509,
  0xf28fe6ed, 0x97f1fbfa, 0x9ebabf2c, 0x1e153c6e, 0x86e34570, 0xeae96fb1,
  0x860e5e0a, 0x5a3e2ab3, 0x771fe71c, 0x4e3d06fa, 0x2965dcb9, 0x99e71d0f,
  0x803e89d6, 0x5266c825, 0x2e4cc978, 0x9c10b36a, 0xc6150eba, 0x94e2ea78,
  0xa5fc3c53, 0x1e0a2df4, 0xf2f74ea7, 0x361d2b3d, 0x1939260f, 0x19c27960,
  0x5223a708, 0xf71312b6, 0xebadfe6e, 0xeac31f66, 0xe3bc4595, 0xa67bc883,
  0xb17f37d1, 0x018cff28, 0xc332ddef, 0xbe6c5aa5, 0x65582185, 0x68ab9802,
  0xeecea50f, 0xdb2f953b, 0x2aef7dad, 0x5b6e2f84, 0x1521b628, 0x29076170,
  0xecdd4775, 0x619f1510, 0x13cca830, 0xeb61bd96, 0x0334fe1e, 0xaa0363cf,
  0xb5735c90, 0x4c70a239, 0xd59e9e0b, 0xcbaade14, 0xeecc86bc, 0x60622ca7,
  0x9cab5cab, 0xb2f3846e, 0x648b1eaf, 0x19bdf0ca, 0xa02369b9, 0x655abb50,
  0x40685a32, 0x3c2ab4b3, 0x319ee9d5, 0xc021b8f7, 0x9b540b19, 0x875fa099,
  0x95f7997e, 0x623d7da8, 0xf837889a, 0x97e32d77, 0x11ed935f, 0x16681281,
  0x0e358829, 0xc7e61fd6, 0x96dedfa1, 0x7858ba99, 0x57f584a5, 0x1b227263,
  0x9b83c3ff, 0x1ac24696, 0xcdb30aeb, 0x532e3054, 0x8fd948e4, 0x6dbc3128,
  0x58ebf2ef, 0x34c6ffea, 0xfe28ed61, 0xee7c3c73, 0x5d4a14d9, 0xe864b7e3,
  0x42105d14, 0x203e13e0, 0x45eee2b6, 0xa3aaabea, 0xdb6c4f15, 0xfacb4fd0,
  0xc742f442, 0xef6abbb5, 0x654f3b1d, 0x41cd2105, 0xd81e799e, 0x86854dc7,
  0xe44b476a, 0x3d816250, 0xcf62a1f2, 0x5b8d2646, 0xfc8883a0, 0xc1c7b6a3,
  0x7f1524c3, 0x69cb7492, 0x47848a0b, 0x5692b285, 0x095bbf00, 0xad19489d,
  0x1462b174, 0x23820e00, 0x58428d2a, 0x0c55f5ea, 0x1dadf43e, 0x233f7061,
  0x3372f092, 0x8d937e41, 0xd65fecf1, 0x6c223bdb, 0x7cde3759, 0xcbee7460,
  0x4085f2a7, 0xce77326e, 0xa6078084, 0x19f8509e, 0xe8efd855, 0x61d99735,
  0xa969a7aa, 0xc50c06c2, 0x5a04abfc, 0x800bcadc, 0x9e447a2e, 0xc3453484,
  0xfdd56705, 0x0e1e9ec9, 0xdb73dbd3, 0x105588cd, 0x675fda79, 0xe3674340,
  0xc5c43465, 0x713e38d8, 0x3d28f89e, 0xf16dff20, 0x153e21e7, 0x8fb03d4a,
  0xe6e39f2b, 0xdb83adf7, 0xe93d5a68, 0x948140f7, 0xf64c261c, 0x94692934,
  0x411520f7, 0x7602d4f7, 0xbcf46b2e, 0xd4a20068, 0xd4082471, 0x3320f46a,
  0x43b7d4b7, 0x500061af, 0x1e39f62e, 0x97244546, 0x14214f74, 0xbf8b8840,
  0x4d95fc1d, 0x96b591af, 0x70f4ddd3, 0x66a02f45, 0xbfbc09ec, 0x03bd9785,
  0x7fac6dd0, 0x31cb8504, 0x96eb27b3, 0x55fd3941, 0xda2547e6, 0xabca0a9a,
  0x28507825, 0x530429f4, 0x0a2c86da, 0xe9b66dfb, 0x68dc1462, 0xd7486900,
  0x680ec0a4, 0x27a18dee, 0x4f3ffea2, 0xe887ad8c, 0xb58ce006, 0x7af4d6b6,
  0xaace1e7c, 0xd3375fec, 0xce78a399, 0x406b2a42, 0x20fe9e35, 0xd9f385b9,
  0xee39d7ab, 0x3b124e8b, 0x1dc9faf7, 0x4b6d1856, 0x26a36631, 0xeae397b2,
  0x3a6efa74, 0xdd5b4332, 0x6841e7f7, 0xca7820fb, 0xfb0af54e, 0xd8feb397,
  0x454056ac, 0xba489527, 0x55533a3a, 0x20838d87, 0xfe6ba9b7, 0xd096954b,
  0x55a867bc, 0xa1159a58, 0xcca92963, 0x99e1db33, 0xa62a4a56, 0x3f3125f9,
  0x5ef47e1c, 0x9029317c, 0xfdf8e802, 0x04272f70, 0x80bb155c, 0x05282ce3,
  0x95c11548, 0xe4c66d22, 0x48c1133f, 0xc70f86dc, 0x07f9c9ee, 0x41041f0f,
  0x404779a4, 0x5d886e17, 0x325f51eb, 0xd59bc0d1, 0xf2bcc18f, 0x41113564,
  0x257b7834, 0x602a9c60, 0xdff8e8a3, 0x1f636c1b, 0x0e12b4c2, 0x02e1329e,
  0xaf664fd1, 0xcad18115, 0x6b2395e0, 0x333e92e1, 0x3b240b62, 0xeebeb922,
  0x85b2a20e, 0xe6ba0d99, 0xde720c8c, 0x2da2f728, 0xd0127845, 0x95b794fd,
  0x647d0862, 0xe7ccf5f0, 0x5449a36f, 0x877d48fa, 0xc39dfd27, 0xf33e8d1e,
  0x0a476341, 0x992eff74, 0x3a6f6eab, 0xf4f8fd37, 0xa812dc60, 0xa1ebddf8,
  0x991be14c, 0xdb6e6b0d, 0xc67b5510, 0x6d672c37, 0x2765d43b, 0xdcd0e804,
  0xf1290dc7, 0xcc00ffa3, 0xb5390f92, 0x690fed0b, 0x667b9ffb, 0xcedb7d9c,
  0xa091cf0b, 0xd9155ea3, 0xbb132f88, 0x515bad24, 0x7b9479bf, 0x763bd6eb,
  0x37392eb3, 0xcc115979, 0x8026e297, 0xf42e312d, 0x6842ada7, 0xc66a2b3b,
  0x12754ccc, 0x782ef11c, 0x6a124237, 0xb79251e7, 0x06a1bbe6, 0x4bfb6350,
  0x1a6b1018, 0x11caedfa, 0x3d25bdd8, 0xe2e1c3c9, 0x44421659, 0x0a121386,
  0xd90cec6e, 0xd5abea2a, 0x64af674e, 0xda86a85f, 0xbebfe988, 0x64e4c3fe,
  0x9dbc8057, 0xf0f7c086, 0x60787bf8, 0x6003604d, 0xd1fd8346, 0xf6381fb0,
  0x7745ae04, 0xd736fccc, 0x83426b33, 0xf01eab71, 0xb0804187, 0x3c005e5f,
  0x77a057be, 0xbde8ae24, 0x55464299, 0xbf582e61, 0x4e58f48f, 0xf2ddfda2,
  0xf474ef38, 0x8789bdc2, 0x5366f9c3, 0xc8b38e74, 0xb475f255, 0x46fcd9b9,
  0x7aeb2661, 0x8b1ddf84, 0x846a0e79, 0x915f95e2, 0x466e598e, 0x20b45770,
  0x8cd55591, 0xc902de4c, 0xb90bace1, 0xbb8205d0, 0x11a86248, 0x7574a99e,
  0xb77f19b6, 0xe0a9dc09, 0x662d09a1, 0xc4324633, 0xe85a1f02, 0x09f0be8c,
  0x4a99a025, 0x1d6efe10, 0x1ab93d1d, 0x0ba5a4df, 0xa186f20f, 0x2868f169,
  0xdcb7da83, 0x573906fe, 0xa1e2ce9b, 0x4fcd7f52, 0x50115e01, 0xa70683fa,
  0xa002b5c4, 0x0de6d027, 0x9af88c27, 0x773f8641, 0xc3604c06, 0x61a806b5,
  0xf0177a28, 0xc0f586e0, 0x006058aa, 0x30dc7d62, 0x11e69ed7, 0x2338ea63,
  0x53c2dd94, 0xc2c21634, 0xbbcbee56, 0x90bcb6de, 0xebfc7da1, 0xce591d76,
  0x6f05e409, 0x4b7c0188, 0x39720a3d, 0x7c927c24, 0x86e3725f, 0x724d9db9,
  0x1ac15bb4, 0xd39eb8fc, 0xed545578, 0x08fca5b5, 0xd83d7cd3, 0x4dad0fc4,
  0x1e50ef5e, 0xb161e6f8, 0xa28514d9, 0x6c51133c, 0x6fd5c7e7, 0x56e14ec4,
  0x362abfce, 0xddc6c837, 0xd79a3234, 0x92638212, 0x670efa8e, 0x406000e0,
  0x3a39ce37, 0xd3faf5cf, 0xabc27737, 0x5ac52d1b, 0x5cb0679e, 0x4fa33742,
  0xd3822740, 0x99bc9bbe, 0xd5118e9d, 0xbf0f7315, 0xd62d1c7e, 0xc700c47b,
  0xb78c1b6b, 0x21a19045, 0xb26eb1be, 0x6a366eb4, 0x5748ab2f, 0xbc946e79,
  0xc6a376d2, 0x6549c2c8, 0x530ff8ee, 0x468dde7d, 0xd5730a1d, 0x4cd04dc6,
  0x2939bbdb, 0xa9ba4650, 0xac9526e8, 0xbe5ee304, 0xa1fad5f0, 0x6a2d519a,
  0x63ef8ce2, 0x9a86ee22, 0xc089c2b8, 0x43242ef6, 0xa51e03aa, 0x9cf2d0a4,
  0x83c061ba, 0x9be96a4d, 0x8fe51550, 0xba645bd6, 0x2826a2f9, 0xa73a3ae1,
  0x4ba99586, 0xef5562e9, 0xc72fefd3, 0xf752f7da, 0x3f046f69, 0x77fa0a59,
  0x80e4a915, 0x87b08601, 0x9b09e6ad, 0x3b3ee593, 0xe990fd5a, 0x9e34d797,
  0x2cf0b7d9, 0x022b8b51, 0x96d5ac3a, 0x017da67d, 0xd1cf3ed6, 0x7c7d2d28,
  0x1f9f25cf, 0xadf2b89b, 0x5ad6b472, 0x5a88f54c, 0xe029ac71, 0xe019a5e6,
  0x47b0acfd, 0xed93fa9b, 0xe8d3c48d, 0x283b57cc, 0xf8d56629, 0x79132e28,
  0x785f0191, 0xed756055, 0xf7960e44, 0xe3d35e8c, 0x15056dd4, 0x88f46dba,
  0x03a16125, 0x0564f0bd, 0xc3eb9e15, 0x3c9057a2, 0x97271aec, 0xa93a072a,
  0x1b3f6d9b, 0x1e6321f5, 0xf59c66fb, 0x26dcf319, 0x7533d928, 0xb155fdf5,
  0x03563482, 0x8aba3cbb, 0x28517711, 0xc20ad9f8, 0xabcc5167, 0xccad925f,
  0x4de81751, 0x3830dc8e, 0x379d5862, 0x9320f991, 0xea7a90c2, 0xfb3e7bce,
  0x5121ce64, 0x774fbe32, 0xa8b6e37e, 0xc3293d46, 0x48de5369, 0x6413e680,
  0xa2ae0810, 0xdd6db224, 0x69852dfd, 0x09072166, 0xb39a460a, 0x6445c0dd,
  0x586cdecf, 0x1c20c8ae, 0x5bbef7dd, 0x1b588d40, 0xccd2017f, 0x6bb4e3bb,
  0xdda26a7e, 0x3a59ff45, 0x3e350a44, 0xbcb4cdd5, 0x72eacea8, 0xfa6484bb,
  0x8d6612ae, 0xbf3c6f47, 0xd29be463, 0x542f5d9e, 0xaec2771b, 0xf64e6370,
  0x740e0d8d, 0xe75b1357, 0xf8721671, 0xaf537d5d, 0x4040cb08, 0x4eb4e2cc,
  0x34d2466a, 0x0115af84, 0xe1b00428, 0x95983a1d, 0x06b89fb4, 0xce6ea048,
  0x6f3f3b82, 0x3520ab82, 0x011a1d4b, 0x277227f8, 0x611560b1, 0xe7933fdc,
  0xbb3a792b, 0x344525bd, 0xa08839e1, 0x51ce794b, 0x2f32c9b7, 0xa01fbac9,
  0xe01cc87e, 0xbcc7d1f6, 0xcf0111c3, 0xa1e8aac7, 0x1a908749, 0xd44fbd9a,
  0xd0dadecb, 0xd50ada38, 0x0339c32a, 0xc6913667, 0x8df9317c, 0xe0b12b4f,
  0xf79e59b7, 0x43f5bb3a, 0xf2d519ff, 0x27d9459c, 0xbf97222c, 0x15e6fc2a,
  0x0f91fc71, 0x9b941525, 0xfae59361, 0xceb69ceb, 0xc2a86459, 0x12baa8d1,
  0xb6c1075e, 0xe3056a0c, 0x10d25065, 0xcb03a442, 0xe0ec6e0e, 0x1698db3b,
  0x4c98a0be, 0x3278e964, 0x9f1f9532, 0xe0d392df, 0xd3a0342b, 0x8971f21e,
  0x1b0a7441, 0x4ba3348c, 0xc5be7120, 0xc37632d8, 0xdf359f8d, 0x9b992f2e,
  0xe60b6f47, 0x0fe3f11d, 0xe54cda54, 0x1edad891, 0xce6279cf, 0xcd3e7e6f,
  0x1618b166, 0xfd2c1d05, 0x848fd2c5, 0xf6fb2299, 0xf523f357, 0xa6327623,
  0x93a83531, 0x56cccd02, 0xacf08162, 0x5a75ebb5, 0x6e163697, 0x88d273cc,
  0xde966292, 0x81b949d0, 0x4c50901b, 0x71c65614, 0xe6c6c7bd, 0x327a140a,
  0x45e1d006, 0xc3f27b9a, 0xc9aa53fd, 0x62a80f00, 0xbb25bfe2, 0x35bdd2f6,
  0x71126905, 0xb2040222, 0xb6cbcf7c, 0xcd769c2b, 0x53113ec0, 0x1640e3d3,
  0x38abbd60, 0x2547adf0, 0xba38209c, 0xf746ce76, 0x77afa1c5, 0x20756060,
  0x85cbfe4e, 0x8ae88dd8, 0x7aaaf9b0, 0x4cf9aa7e, 0x1948c25c, 0x02fb8a8c,
  0x01c36ae4, 0xd6ebe1f9, 0x90d4f869, 0xa65cdea0, 0x3f09252d, 0xc208e69f,
  0xb74e6132, 0xce77e25b, 0x578fdfe3, 0x3ac372e6,
};

typedef struct {
  u32 P[18];
  u32 S[4][256];
} blf_ctx;

#define BF_F(c, x) ((((c)->S[0][(x) >> 24] + (c)->S[1][((x) >> 16) & 0xff]) ^ (c)->S[2][((x) >> 8) & 0xff]) + (c)->S[3][(x)&0xff])

static void bf_enc(const blf_ctx* c, u32* xl, u32* xr) {
  u32 l = *xl, r = *xr;
  int i;
  l ^= c->P[0];
  for (i = 1; i <= 16; i += 2) {
    r ^= BF_F(c, l) ^ c->P[i];
    l ^= BF_F(c, r) ^ c->P[i + 1];
  }
  *xl = r ^ c->P[17];
  *xr = l;
}

static u32 bf_word(const u8* d, int n, int* j) {
  u32 w = 0;
  int i;
  for (i = 0; i < 4; i++) {
    w = (w << 8) | d[*j];
    *j = (*j + 1) % n;
  }
  return w;
}

static void bf_init(blf_ctx* c) {
  memcpy(c->P, bf_pi, sizeof(c->P));
  memcpy(c->S, bf_pi + 18, sizeof(c->S));
}

/* data == 0: o expand0state */
static void bf_expand(blf_ctx* c, const u8* data, int dn, const u8* key, int kn) {
  u32 l = 0, r = 0;
  int i, k, j = 0;
  for (i = 0; i < 18; i++) c->P[i] ^= bf_word(key, kn, &j);
  j = 0;
  for (i = 0; i < 18; i += 2) {
    if (data) {
      l ^= bf_word(data, dn, &j);
      r ^= bf_word(data, dn, &j);
    }
    bf_enc(c, &l, &r);
    c->P[i] = l;
    c->P[i + 1] = r;
  }
  for (i = 0; i < 4; i++)
    for (k = 0; k < 256; k += 2) {
      if (data) {
        l ^= bf_word(data, dn, &j);
        r ^= bf_word(data, dn, &j);
      }
      bf_enc(c, &l, &r);
      c->S[i][k] = l;
      c->S[i][k + 1] = r;
    }
}

static void bcrypt_hash(const u8 pass[64], const u8 salt[64], u8 out[32]) {
  static const char magic[33] = "OxychromaticBlowfishSwatDynamite";
  static blf_ctx st; /* 4 KB: fora da pilha */
  u32 cd[8];
  int i, k, j = 0;
  bf_init(&st);
  bf_expand(&st, salt, 64, pass, 64);
  for (i = 0; i < 64; i++) {
    bf_expand(&st, 0, 0, salt, 64);
    bf_expand(&st, 0, 0, pass, 64);
  }
  for (i = 0; i < 8; i++) cd[i] = bf_word((const u8*)magic, 32, &j);
  for (i = 0; i < 64; i++)
    for (k = 0; k < 8; k += 2) bf_enc(&st, &cd[k], &cd[k + 1]);
  for (i = 0; i < 8; i++) st32le(out + 4 * i, cd[i]);
  memset(&st, 0, sizeof(st));
}

void bcrypt_pbkdf(const char* pass, int plen, const u8* salt, int slen, u8* key, int klen, int rounds) {
  u8 sp[64], ss[64], out[32], tmp[32], cs[4];
  int stride, amt, origk = klen, i, j;
  u32 count;
  sha512_ctx c;
  stride = (klen + 31) / 32;
  amt = (klen + stride - 1) / stride;
  sha512(pass, plen, sp);
  for (count = 1; klen > 0; count++) {
    cs[0] = (u8)(count >> 24);
    cs[1] = (u8)(count >> 16);
    cs[2] = (u8)(count >> 8);
    cs[3] = (u8)count;
    sha512_init(&c);
    sha512_update(&c, salt, slen);
    sha512_update(&c, cs, 4);
    sha512_final(&c, ss);
    bcrypt_hash(sp, ss, tmp);
    memcpy(out, tmp, 32);
    for (i = 1; i < rounds; i++) {
      sha512(tmp, 32, ss);
      bcrypt_hash(sp, ss, tmp);
      for (j = 0; j < 32; j++) out[j] ^= tmp[j];
    }
    if (amt > klen) amt = klen;
    for (i = 0; i < amt; i++) {
      int dest = i * stride + (int)(count - 1);
      if (dest >= origk) break;
      key[dest] = out[i];
    }
    klen -= i;
  }
  memset(sp, 0, sizeof(sp));
  memset(out, 0, sizeof(out));
}

/* ---------------- autoteste ---------------- */
static int unhex(const char* h, u8* out) {
  int n = 0;
  while (h[0] && h[1]) {
    int a = h[0] <= '9' ? h[0] - '0' : (h[0] | 32) - 'a' + 10;
    int b = h[1] <= '9' ? h[1] - '0' : (h[1] | 32) - 'a' + 10;
    out[n++] = (u8)(a * 16 + b);
    h += 2;
  }
  return n;
}

static int same(const u8* a, const char* hex) {
  u8 b[128];
  int n = unhex(hex, b);
  return memcmp(a, b, (size_t)n) == 0;
}

int sshcrypt_selftest(void) {
  u8 k[64], o[64], m[64], sig[64], pk[32];
  aes_ctx a;
  /* SHA-512("abc") */
  sha512("abc", 3, o);
  if (!same(o, "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
               "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f"))
    return 1;
  /* AES-256 (FIPS 197 C.3) */
  unhex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", k);
  unhex("00112233445566778899aabbccddeeff", m);
  aes_init(&a, k, 256);
  aes_block(&a, m, o);
  if (!same(o, "8ea2b7ca516745bfeafc49904b496089")) return 2;
  /* AES-128 (FIPS 197 C.1) */
  aes_init(&a, k, 128);
  aes_block(&a, m, o);
  if (!same(o, "69c4e0d86a7b0430d8cdb78070b4c55a")) return 3;
  /* Poly1305 (RFC 8439 2.5.2) */
  unhex("85d6be7857556d337f4452fe42d506a80103808afb0db2fd4abff6af4149f51b", k);
  poly1305(o, (const u8*)"Cryptographic Forum Research Group", 34, k);
  if (!same(o, "a8061dc1305136c6c22b8baf0c0127a9")) return 4;
  /* Ed25519 (RFC 8032 7.1, teste 1: mensagem vazia) */
  unhex("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60", k);
  ed25519_pub(pk, k);
  if (!same(pk, "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a")) return 5;
  ed25519_sign(sig, m, 0, k, pk);
  if (!same(sig, "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555"
                 "fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b"))
    return 6;
  if (ed25519_verify(sig, m, 0, pk) != 0) return 7;
  sig[10] ^= 1;
  if (ed25519_verify(sig, m, 0, pk) == 0) return 8;
  /* ChaCha20 (RFC 8439 2.3.2: contador 1, nonce 00000009 0000004a 00000000) */
  unhex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", k);
  unhex("0000004a00000000", m);
  memset(o, 0, 64);
  chacha20_xor(k, m, 1 + ((u64)0x09000000 << 32), o, o, 64);
  if (!same(o, "10f1e7e4d13b5915500fdd1fa32071c4c7d1f4c733c068030422aa9ac3d46c4e")) return 9;
  return 0;
}
