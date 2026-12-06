/* zinf.c - inflate (RFC 1950/1951) que diz quantos bytes de entrada usou:
 * no pack do git os objetos vem um atras do outro, sem tamanho comprimido. */
#include "git.h"

#define HMAX 15

typedef struct {
  short count[HMAX + 1];
  short symbol[320];
} huff_t;

typedef struct {
  const unsigned char* p;
  int n;
  int i;
  unsigned buf;
  int nbit;
} bits_t;

static int need(bits_t* b, int n) {
  while (b->nbit < n) {
    if (b->i >= b->n) return -1;
    b->buf |= (unsigned)b->p[b->i++] << b->nbit;
    b->nbit += 8;
  }
  return 0;
}

static int bits_n(bits_t* b, int n) {
  int v;
  if (n == 0) return 0;
  if (need(b, n) < 0) return -1;
  v = (int)(b->buf & ((1u << n) - 1u));
  b->buf >>= n;
  b->nbit -= n;
  return v;
}

static int huff_build(huff_t* h, const int* lens, int nsym) {
  int len, sym, left, offs[HMAX + 1];
  memset(h, 0, sizeof(*h));
  for (sym = 0; sym < nsym; sym++) {
    if (lens[sym] < 0 || lens[sym] > HMAX) return -1;
    h->count[lens[sym]]++;
  }
  if (h->count[0] == nsym) return 0;
  left = 1;
  for (len = 1; len <= HMAX; len++) {
    left <<= 1;
    left -= h->count[len];
    if (left < 0) return -1;
  }
  offs[1] = 0;
  for (len = 1; len < HMAX; len++) offs[len + 1] = offs[len] + h->count[len];
  for (sym = 0; sym < nsym; sym++)
    if (lens[sym]) h->symbol[offs[lens[sym]]++] = (short)sym;
  return 0;
}

static int huff_dec(bits_t* b, const huff_t* h) {
  int len, code = 0, first = 0, index = 0;
  for (len = 1; len <= HMAX; len++) {
    int count;
    if (!b->nbit && need(b, 1) < 0) return -1;
    code |= (int)(b->buf & 1u);
    b->buf >>= 1;
    b->nbit--;
    count = h->count[len];
    if (code - count < first) return h->symbol[index + (code - first)];
    index += count;
    first = (first + count) << 1;
    code <<= 1;
  }
  return -1;
}

static const short len_base[29] = {
  3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
  35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
};
static const short len_extra[29] = {
  0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
  3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
};
static const unsigned short dist_base[30] = {
  1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
  257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
};
static const short dist_extra[30] = {
  0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
  7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
};

static huff_t fix_lit, fix_dist;
static int fix_ready;

static int codes(bits_t* b, unsigned char* dst, int n, int dlen, const huff_t* lit, const huff_t* dist) {
  for (;;) {
    int sym = huff_dec(b, lit);
    if (sym < 0) return -1;
    if (sym < 256) {
      if (n >= dlen) return -1;
      dst[n++] = (unsigned char)sym;
    } else if (sym == 256) {
      return n;
    } else if (sym <= 285) {
      int len, dsym, back, i, extra;
      extra = bits_n(b, len_extra[sym - 257]);
      if (extra < 0) return -1;
      len = len_base[sym - 257] + extra;
      dsym = huff_dec(b, dist);
      if (dsym < 0 || dsym > 29) return -1;
      extra = bits_n(b, dist_extra[dsym]);
      if (extra < 0) return -1;
      back = dist_base[dsym] + extra;
      if (back > n || n + len > dlen) return -1;
      for (i = 0; i < len; i++) dst[n + i] = dst[n - back + i];
      n += len;
    } else {
      return -1;
    }
  }
}

int zinflate(const unsigned char* src, int slen, unsigned char* dst, int dlen, int* used) {
  bits_t b;
  int nout = 0;
  if (slen < 2 || (src[0] & 15) != 8 || ((src[0] << 8) | src[1]) % 31) return -1;
  memset(&b, 0, sizeof b);
  b.p = src + 2;
  b.n = slen - 2;
  for (;;) {
    int bfinal = bits_n(&b, 1);
    int btype = bits_n(&b, 2);
    if (bfinal < 0 || btype < 0) return -1;
    if (btype == 0) {
      int len, nlen;
      b.buf = 0;
      b.nbit = 0;
      if (b.i + 4 > b.n) return -1;
      len = b.p[b.i] | (b.p[b.i + 1] << 8);
      nlen = b.p[b.i + 2] | (b.p[b.i + 3] << 8);
      b.i += 4;
      if ((len ^ 0xFFFF) != nlen || b.i + len > b.n || nout + len > dlen) return -1;
      memcpy(dst + nout, b.p + b.i, (size_t)len);
      nout += len;
      b.i += len;
    } else if (btype == 1 || btype == 2) {
      static huff_t lit, dist;
      int lens[320];
      int i;
      const huff_t* L = &lit;
      const huff_t* D = &dist;
      if (btype == 1) {
        if (!fix_ready) {
          for (i = 0; i < 288; i++) lens[i] = i <= 143 ? 8 : (i <= 255 ? 9 : (i <= 279 ? 7 : 8));
          huff_build(&fix_lit, lens, 288);
          for (i = 0; i < 30; i++) lens[i] = 5;
          huff_build(&fix_dist, lens, 30);
          fix_ready = 1;
        }
        L = &fix_lit;
        D = &fix_dist;
      } else {
        static const unsigned char order[19] = {
          16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
        };
        int nlit, ndist, nlen, clen[19];
        huff_t cl;
        nlit = bits_n(&b, 5);
        ndist = bits_n(&b, 5);
        nlen = bits_n(&b, 4);
        if (nlit < 0 || ndist < 0 || nlen < 0) return -1;
        nlit += 257;
        ndist += 1;
        nlen += 4;
        if (nlit > 286 || ndist > 30) return -1;
        memset(clen, 0, sizeof clen);
        for (i = 0; i < nlen; i++) {
          int v = bits_n(&b, 3);
          if (v < 0) return -1;
          clen[order[i]] = v;
        }
        if (huff_build(&cl, clen, 19) < 0) return -1;
        i = 0;
        while (i < nlit + ndist) {
          int s = huff_dec(&b, &cl), rep, v = 0, k;
          if (s < 0) return -1;
          if (s < 16) {
            lens[i++] = s;
            continue;
          }
          if (s == 16) {
            if (i == 0) return -1;
            rep = bits_n(&b, 2);
            if (rep < 0) return -1;
            rep += 3;
            v = lens[i - 1];
          } else if (s == 17) {
            rep = bits_n(&b, 3);
            if (rep < 0) return -1;
            rep += 3;
          } else {
            rep = bits_n(&b, 7);
            if (rep < 0) return -1;
            rep += 11;
          }
          if (i + rep > nlit + ndist) return -1;
          for (k = 0; k < rep; k++) lens[i++] = v;
        }
        if (huff_build(&lit, lens, nlit) < 0) return -1;
        if (huff_build(&dist, lens + nlit, ndist) < 0) return -1;
      }
      nout = codes(&b, dst, nout, dlen, L, D);
      if (nout < 0) return -1;
    } else {
      return -1;
    }
    if (bfinal) break;
  }
  /* bytes inteiros que sobraram no buffer de bits voltam; depois vem o adler32 */
  b.i -= b.nbit / 8;
  if (b.i + 4 > b.n) return -1;
  if (used) *used = 2 + b.i + 4;
  return nout;
}

/* zlib com blocos "stored" (BTYPE=00): os objetos soltos do .git ficam
 * legiveis por qualquer git sem precisar de um compressor aqui. */
int zstore(const unsigned char* src, int slen, unsigned char* dst) {
  unsigned a = 1, b = 0;
  int i, o = 0, p = 0;
  dst[o++] = 0x78;
  dst[o++] = 0x01;
  do {
    int n = slen - p > 65535 ? 65535 : slen - p;
    int last = p + n >= slen;
    dst[o++] = (unsigned char)(last ? 1 : 0);
    dst[o++] = (unsigned char)(n & 0xFF);
    dst[o++] = (unsigned char)(n >> 8);
    dst[o++] = (unsigned char)(~n & 0xFF);
    dst[o++] = (unsigned char)((~n >> 8) & 0xFF);
    memcpy(dst + o, src + p, (size_t)n);
    o += n;
    p += n;
  } while (p < slen);
  for (i = 0; i < slen; i++) {
    a = (a + src[i]) % 65521u;
    b = (b + a) % 65521u;
  }
  dst[o++] = (unsigned char)(b >> 8);
  dst[o++] = (unsigned char)b;
  dst[o++] = (unsigned char)(a >> 8);
  dst[o++] = (unsigned char)a;
  return o;
}

/* ---------- compressor (push) ----------
 * Deflate de um bloco so, com os codigos fixos (BTYPE=01) e LZ77 por
 * cadeias de hash (janela de 32 KB, sem "lazy"). Texto de fonte fica com
 * 1/3 do tamanho; o pack do push ia sem compressao nenhuma. */

#define ZD_HBITS 15
#define ZD_HSIZE (1 << ZD_HBITS)
#define ZD_WIN 32768
#define ZD_CHAIN 48

typedef struct {
  unsigned char* d;
  int n;
  unsigned acc;
  int nb;
} zd_out;

static void zd_bits(zd_out* o, unsigned v, int n) {
  o->acc |= v << o->nb;
  o->nb += n;
  while (o->nb >= 8) {
    o->d[o->n++] = (unsigned char)(o->acc & 0xFF);
    o->acc >>= 8;
    o->nb -= 8;
  }
}

/* codigo de Huffman: o bit mais alto vai primeiro */
static void zd_code(zd_out* o, unsigned code, int n) {
  unsigned r = 0;
  int i;
  for (i = 0; i < n; i++) r |= ((code >> i) & 1u) << (n - 1 - i);
  zd_bits(o, r, n);
}

static void zd_sym(zd_out* o, int v) {
  if (v < 144) zd_code(o, 0x30u + (unsigned)v, 8);
  else if (v < 256) zd_code(o, 0x190u + (unsigned)(v - 144), 9);
  else if (v < 280) zd_code(o, (unsigned)(v - 256), 7);
  else zd_code(o, 0xC0u + (unsigned)(v - 280), 8);
}

static const int zd_lbase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const int zd_lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const int zd_dbase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const int zd_dext[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

static unsigned zd_hash(const unsigned char* p) {
  return ((((unsigned)p[0] << 10) ^ ((unsigned)p[1] << 5) ^ (unsigned)p[2]) * 2654435761u) >> (32 - ZD_HBITS);
}

/* Fluxo zlib comprimido de src. dst precisa de slen + slen / 8 + 64 +
 * 5 * (slen / 65535 + 1) bytes. Devolve o tamanho; quando comprimir nao
 * ajuda (binario, ja comprimido) ou falta memoria, sai o zstore. */
int zdeflate(const unsigned char* src, int slen, unsigned char* dst) {
  zd_out o;
  int* head;
  int* prev;
  int i = 0, k;
  unsigned a = 1, b = 0;
  if (slen < 16) return zstore(src, slen, dst);
  head = (int*)malloc(sizeof(int) * ZD_HSIZE);
  prev = (int*)malloc(sizeof(int) * ZD_WIN);
  if (!head || !prev) {
    free(head);
    free(prev);
    return zstore(src, slen, dst);
  }
  for (k = 0; k < ZD_HSIZE; k++) head[k] = -1;
  o.d = dst;
  o.n = 0;
  o.acc = 0;
  o.nb = 0;
  dst[o.n++] = 0x78;
  dst[o.n++] = 0x9C;
  zd_bits(&o, 1, 1); /* ultimo bloco */
  zd_bits(&o, 1, 2); /* codigos fixos */
  while (i < slen) {
    int best = 0, bdist = 0;
    if (i + 3 <= slen) {
      unsigned h = zd_hash(src + i);
      int c = head[h], chain = ZD_CHAIN, max = slen - i > 258 ? 258 : slen - i;
      while (c >= 0 && i - c < ZD_WIN && chain-- > 0) {
        if (src[c + best] == src[i + best] && src[c] == src[i]) {
          int l = 0;
          while (l < max && src[c + l] == src[i + l]) l++;
          if (l > best) {
            best = l;
            bdist = i - c;
            if (l == max) break;
          }
        }
        c = prev[c & (ZD_WIN - 1)];
      }
    }
    if (best >= 3) {
      int lc = 28, dc = 29;
      while (zd_lbase[lc] > best) lc--;
      while (zd_dbase[dc] > bdist) dc--;
      zd_sym(&o, 257 + lc);
      if (zd_lext[lc]) zd_bits(&o, (unsigned)(best - zd_lbase[lc]), zd_lext[lc]);
      zd_code(&o, (unsigned)dc, 5);
      if (zd_dext[dc]) zd_bits(&o, (unsigned)(bdist - zd_dbase[dc]), zd_dext[dc]);
    } else {
      best = 1;
      zd_sym(&o, src[i]);
    }
    for (k = 0; k < best; k++, i++) {
      if (i + 3 <= slen) {
        unsigned h = zd_hash(src + i);
        prev[i & (ZD_WIN - 1)] = head[h];
        head[h] = i;
      }
    }
  }
  zd_sym(&o, 256);
  if (o.nb) zd_bits(&o, 0, 8 - o.nb);
  free(head);
  free(prev);
  if (o.n + 4 >= slen + 6 + 5 * (slen / 65535 + 1)) return zstore(src, slen, dst);
  for (k = 0; k < slen; k++) {
    a = (a + src[k]) % 65521u;
    b = (b + a) % 65521u;
  }
  dst[o.n++] = (unsigned char)(b >> 8);
  dst[o.n++] = (unsigned char)b;
  dst[o.n++] = (unsigned char)(a >> 8);
  dst[o.n++] = (unsigned char)a;
  return o.n;
}
