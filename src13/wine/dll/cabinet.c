/*
 * cabinet.c - a Compression API do Windows 8 (cabinet.dll): CreateDecompressor,
 * Decompress e CloseDecompressor, com os algoritmos LZMS e XPRESS Huffman.
 *
 * O C8x_clinica.exe (lancador em Rust de um app Flutter) guarda os arquivos
 * do app no recurso C8XPAYLOAD, compactados com CreateDecompressor(LZMS) ou
 * (XPRESS_HUFF). Sem estas funcoes ele caia em "funcao nao implementada:
 * cabinet.dll!CreateDecompressor", uma vez por thread de descompactacao.
 *
 * Modo "buffer" (o normal, sem COMPRESS_RAW): os dados comecam com um
 * cabecalho de 24 bytes
 *   u32 0xC0E5510A, u16 24 (tamanho do cabecalho), u8 ?, u8 algoritmo,
 *   u64 tamanho descompactado, u64 tamanho de cada pedaco (64 KB),
 * seguido dos pedacos: u32 tamanho compactado + dados. Cada pedaco e
 * independente (estado novo). Pedaco com tamanho compactado igual ao
 * descompactado esta guardado sem compressao.
 * Com COMPRESS_RAW, a entrada inteira e um pedaco so e o tamanho da saida e
 * o do buffer.
 *
 * LZMS: nao ha especificacao publica. O formato (faixa binaria adaptativa
 * lida do comeco, Huffman adaptativo e bits extras lidos do fim, palavras de
 * 16 bits, filtro x86 no final) segue a descricao do wimlib
 * (src/lzms_decompress.c, Eric Biggers); o codigo aqui foi escrito a parte.
 * XPRESS Huffman: [MS-XCA] 2.2.
 *
 * MSZIP e XPRESS (sem Huffman) nao estao aqui: CreateDecompressor devolve
 * FALSE com ERROR_NOT_SUPPORTED e avisa no console.
 *
 * Compilado com -DCAB_TEST vira so o descompactador, para testar no Linux
 * (cab_buffer_decompress).
 */
#ifdef CAB_TEST
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define cab_alloc(n) malloc(n)
#define cab_free(p) free(p)
#else
#include <so.h>
#include <string.h>
#include "wine_int.h"
/* sem zerar: quem usa inicializa tudo */
#define cab_alloc(n) wheap_alloc(n)
#define cab_free(p) wheap_free(p)
#endif

#define ALG_MSZIP 2
#define ALG_XPRESS 3
#define ALG_XPRESS_HUFF 4
#define ALG_LZMS 5
#define COMPRESS_RAW 0x20000000u
#define CAB_MAGIC 0xC0E5510Au

static uint32_t rd16(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }
static uint32_t rd32(const uint8_t* p) { return rd16(p) | (rd16(p + 2) << 16); }
static uint64_t rd64(const uint8_t* p) { return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32); }
static void wr32(uint8_t* p, uint32_t v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
  p[2] = (uint8_t)(v >> 16);
  p[3] = (uint8_t)(v >> 24);
}

/* ======================= Huffman canonico ======================= */

#define HC_MAXSYMS 799 /* LZMS: 799 posicoes de deslocamento */
#define HC_MAXLEN 15
#define HC_FAST 10 /* bits da tabela direta; codigos maiores pelo laco */

struct hcode {
  unsigned nsyms;
  uint16_t cnt[HC_MAXLEN + 1];   /* quantos codigos de cada comprimento */
  uint16_t sorted[HC_MAXSYMS];   /* simbolos por (comprimento, simbolo) */
  uint16_t fast[1 << HC_FAST];   /* simbolo << 4 | comprimento; 0 = codigo longo */
};

/* Monta a tabela de decodificacao a partir dos comprimentos (0 = sem codigo).
 * Devolve -1 se os comprimentos nao formam um codigo valido. */
static int hc_build(struct hcode* h, const uint8_t* len, unsigned n) {
  uint16_t offs[HC_MAXLEN + 2];
  unsigned s, l, i, k, code, left;
  h->nsyms = n;
  memset(h->cnt, 0, sizeof(h->cnt));
  for (s = 0; s < n; s++) h->cnt[len[s]]++;
  h->cnt[0] = 0;
  left = 1;
  for (l = 1; l <= HC_MAXLEN; l++) {
    left <<= 1;
    if (h->cnt[l] > left) return -1;
    left -= h->cnt[l];
  }
  offs[1] = 0;
  for (l = 1; l <= HC_MAXLEN; l++) offs[l + 1] = (uint16_t)(offs[l] + h->cnt[l]);
  for (s = 0; s < n; s++)
    if (len[s]) h->sorted[offs[len[s]]++] = (uint16_t)s;
  memset(h->fast, 0, sizeof(h->fast));
  code = 0;
  i = 0;
  for (l = 1; l <= HC_FAST; l++) {
    for (k = 0; k < h->cnt[l]; k++) {
      unsigned a = code << (HC_FAST - l), b = (code + 1) << (HC_FAST - l);
      uint16_t e = (uint16_t)((h->sorted[i++] << 4) | l);
      while (a < b) h->fast[a++] = e;
      code++;
    }
    code <<= 1;
  }
  return 0;
}

/* Simbolo para os proximos 15 bits 'v' (o primeiro bit no alto); *lp recebe o
 * comprimento. -1 se nenhum codigo casa. */
static int hc_lookup(const struct hcode* h, uint32_t v, unsigned* lp) {
  uint32_t e = h->fast[v >> (HC_MAXLEN - HC_FAST)];
  uint32_t first = 0, index = 0, l;
  if (e) {
    *lp = e & 15;
    return (int)(e >> 4);
  }
  for (l = 1; l <= HC_MAXLEN; l++) {
    uint32_t c = v >> (HC_MAXLEN - l);
    if (c - first < h->cnt[l]) {
      *lp = l;
      return h->sorted[index + c - first];
    }
    index += h->cnt[l];
    first = (first + h->cnt[l]) << 1;
  }
  return -1;
}

/* ======================= LZMS ======================= */

/* bits extras de cada posicao de deslocamento, em sequencias (bits, quantas):
 * a base da posicao i+1 e a base de i mais 1 << bits(i), a partir de 1 */
static const uint8_t lzms_off_runs[][2] = {
    {0, 8},   {2, 9},   {3, 7},   {4, 10},  {5, 15},  {6, 15},  {7, 20},
    {8, 20},  {9, 30},  {10, 33}, {11, 40}, {12, 42}, {13, 45}, {14, 60},
    {15, 73}, {16, 80}, {17, 85}, {18, 95}, {19, 105}, {20, 6}, {30, 1}};
static const uint8_t lzms_len_runs[][2] = {{0, 26}, {1, 4}, {2, 6}, {3, 4}, {4, 5}, {5, 2},
                                           {6, 1},  {7, 1}, {8, 1}, {9, 1}, {10, 1}, {16, 1}, {30, 1}};
#define LZMS_NOFF 799
#define LZMS_NLEN 54

static uint32_t lzms_off_base[LZMS_NOFF + 1];
static uint8_t lzms_off_bits[LZMS_NOFF];
static uint32_t lzms_len_base[LZMS_NLEN + 1];
static uint8_t lzms_len_bits[LZMS_NLEN];
static volatile int lzms_tables_ok;

static void lzms_slots(const uint8_t (*runs)[2], unsigned nruns, uint32_t* base, uint8_t* bits) {
  unsigned r, k, i = 0;
  base[0] = 1;
  for (r = 0; r < nruns; r++)
    for (k = 0; k < runs[r][1]; k++) {
      bits[i] = runs[r][0];
      base[i + 1] = base[i] + ((uint32_t)1 << runs[r][0]);
      i++;
    }
}

static void lzms_init_tables(void) {
  if (lzms_tables_ok) return;
  /* duas threads aqui ao mesmo tempo escrevem os mesmos valores */
  lzms_slots(lzms_off_runs, sizeof(lzms_off_runs) / 2, lzms_off_base, lzms_off_bits);
  lzms_slots(lzms_len_runs, sizeof(lzms_len_runs) / 2, lzms_len_base, lzms_len_bits);
  lzms_tables_ok = 1;
}

/* quantas posicoes de deslocamento um pedaco de n bytes usa */
static unsigned lzms_num_off_slots(uint32_t n) {
  unsigned s = 0;
  if (n < 2) return 0;
  while (s + 1 < LZMS_NOFF && lzms_off_base[s + 1] <= n - 1) s++;
  return s + 1;
}

/* faixa binaria: le palavras de 16 bits do comeco para a frente */
struct lzms_rd {
  uint32_t range, code;
  const uint8_t *next, *end;
};
/* probabilidade adaptativa: zeros entre os ultimos 64 bits decididos ali */
struct lzms_prob {
  uint32_t zeros;
  uint64_t recent;
};
/* bits de Huffman e extras: palavras de 16 bits do fim para o comeco */
struct lzms_bits {
  uint64_t buf;
  unsigned n;
  const uint8_t *next, *begin;
};
/* codigo de Huffman adaptativo: refeito a cada 'freq' simbolos */
struct lzms_code {
  struct hcode h;
  uint32_t freqs[HC_MAXSYMS];
  unsigned left, rebuild;
};

struct lzms_state {
  struct lzms_prob p_main[16], p_match[32], p_lz[64], p_delta[64], p_lzrep[2][64], p_deltarep[2][64];
  struct lzms_code literal, lz_off, length, delta_off, delta_pow;
  /* espaco da montagem do codigo */
  uint32_t keys[HC_MAXSYMS];
  uint32_t nodes[HC_MAXSYMS];
  uint8_t lens[HC_MAXSYMS + 1];
  int32_t last_target[65536]; /* filtro x86 */
};

static int lzms_bit(struct lzms_rd* r, uint32_t* state, uint32_t nstates, struct lzms_prob* tab) {
  struct lzms_prob* p = &tab[*state];
  uint32_t pr = p->zeros, bound;
  int bit;
  if (pr == 0) pr = 1;
  else if (pr == 64) pr = 63;
  if (r->range < 0x10000) {
    r->range <<= 16;
    r->code <<= 16;
    if (r->next != r->end) {
      r->code |= rd16(r->next);
      r->next += 2;
    }
  }
  bound = (r->range >> 6) * pr;
  if (r->code < bound) {
    r->range = bound;
    bit = 0;
  } else {
    r->range -= bound;
    r->code -= bound;
    bit = 1;
  }
  p->zeros += (uint32_t)(p->recent >> 63) - (uint32_t)bit;
  p->recent = (p->recent << 1) | (uint64_t)bit;
  *state = ((*state << 1) | (uint32_t)bit) & (nstates - 1);
  return bit;
}

static void lzms_need(struct lzms_bits* b, unsigned k) {
  while (b->n < k) {
    uint32_t w = 0;
    if (b->next > b->begin) {
      b->next -= 2;
      w = rd16(b->next);
    }
    b->buf |= (uint64_t)w << (48 - b->n);
    b->n += 16;
  }
}
static uint32_t lzms_read(struct lzms_bits* b, unsigned k) {
  uint32_t v;
  if (!k) return 0;
  lzms_need(b, k);
  v = (uint32_t)(b->buf >> (64 - k));
  b->buf <<= k;
  b->n -= k;
  return v;
}

/* ordena chaves (frequencia << 10 | simbolo), todas diferentes */
static void sort_keys(uint32_t* a, unsigned n) {
  static const unsigned gaps[] = {701, 301, 132, 57, 23, 10, 4, 1};
  unsigned g, i, j;
  for (g = 0; g < sizeof(gaps) / sizeof(gaps[0]); g++) {
    unsigned d = gaps[g];
    for (i = d; i < n; i++) {
      uint32_t v = a[i];
      for (j = i; j >= d && a[j - d] > v; j -= d) a[j] = a[j - d];
      a[j] = v;
    }
  }
}

/*
 * Comprimentos do codigo de Huffman das frequencias, do jeito que o LZMS
 * exige: arvore classica (sempre os dois nos de menor frequencia; no empate,
 * a folha antes do no interno), e os comprimentos dados em ordem decrescente
 * aos simbolos ordenados por (frequencia, simbolo).
 */
static void lzms_lengths(struct lzms_state* st, const uint32_t* freq, unsigned n) {
  uint32_t* key = st->keys;
  uint32_t* node = st->nodes; /* frequencia do no interno; depois, o pai e a profundidade */
  uint8_t* len = st->lens;
  unsigned m = 0, s, i, b, e, l, k;
  unsigned lc[HC_MAXLEN + 2];
  for (s = 0; s < n; s++) {
    len[s] = 0;
    if (freq[s]) key[m++] = (freq[s] << 10) | s;
  }
  if (m == 0) return;
  sort_keys(key, m);
  if (m == 1) {
    s = key[0] & 1023;
    len[s] = 1;
    len[s ? 0 : 1] = 1; /* o codigo 0 vai ao simbolo menor */
    return;
  }
  /* nos internos em ordem de criacao: node_f e o pai de cada um */
  {
    uint32_t nf[HC_MAXSYMS];
    i = 0; /* proxima folha */
    b = 0; /* proximo no interno sem pai */
    for (e = 0; e < m - 1; e++) {
      uint32_t f = 0;
      int t;
      for (t = 0; t < 2; t++) {
        if (i < m && (b == e || (key[i] >> 10) <= nf[b])) {
          f += key[i] >> 10;
          i++;
        } else {
          f += nf[b];
          node[b] = e; /* pai */
          b++;
        }
      }
      nf[e] = f;
    }
  }
  /* profundidades: a raiz (m-2) tem 0; cada no vem antes do pai */
  for (l = 0; l <= HC_MAXLEN + 1; l++) lc[l] = 0;
  lc[1] = 2;
  node[m - 2] = 0;
  for (k = m - 2; k-- > 0;) {
    unsigned d = node[node[k]] + 1;
    unsigned dl = d;
    node[k] = d;
    if (dl >= HC_MAXLEN) { /* nao acontece no LZMS; limite como o wimlib */
      dl = HC_MAXLEN;
      do dl--;
      while (lc[dl] == 0);
    }
    lc[dl]--;
    lc[dl + 1] += 2;
  }
  i = 0;
  for (l = HC_MAXLEN; l >= 1; l--)
    for (k = 0; k < lc[l]; k++) len[key[i++] & 1023] = (uint8_t)l;
}

static void lzms_code_build(struct lzms_state* st, struct lzms_code* c) {
  unsigned n = c->h.nsyms;
  lzms_lengths(st, c->freqs, n);
  /* um simbolo so: o segundo codigo (len[1]) fica de fora da tabela */
  hc_build(&c->h, st->lens, n);
  c->left = c->rebuild;
}

static void lzms_code_init(struct lzms_state* st, struct lzms_code* c, unsigned n, unsigned rebuild) {
  unsigned s;
  c->h.nsyms = n;
  c->rebuild = rebuild;
  for (s = 0; s < n; s++) c->freqs[s] = 1;
  lzms_code_build(st, c);
}

static int lzms_sym(struct lzms_state* st, struct lzms_bits* b, struct lzms_code* c) {
  unsigned l = 0, s;
  int sym;
  lzms_need(b, HC_MAXLEN);
  sym = hc_lookup(&c->h, (uint32_t)(b->buf >> (64 - HC_MAXLEN)), &l);
  if (sym < 0 || (unsigned)sym >= c->h.nsyms) return -1;
  b->buf <<= l;
  b->n -= l;
  c->freqs[sym]++;
  if (--c->left == 0) {
    lzms_code_build(st, c);
    for (s = 0; s < c->h.nsyms; s++) c->freqs[s] = (c->freqs[s] >> 1) + 1;
  }
  return sym;
}

/* desfaz a troca de enderecos relativos por absolutos em codigo x86 */
static void lzms_x86_undo(uint8_t* d, int32_t size, int32_t* last) {
  int32_t last_x86 = -1024, pos = 1, tail = size - 16, i;
  if (size <= 17) return;
  for (i = 0; i < 65536; i++) last[i] = -65536;
  while (pos < tail) {
    uint8_t c = d[pos];
    int32_t nb, maxoff = 1023;
    uint8_t* p;
    uint16_t t16;
    if (c == 0xE8) { /* call rel32 */
      nb = 1;
      maxoff >>= 1;
    } else if (c == 0xE9) { /* jmp rel32: pulado de proposito */
      pos += 5;
      continue;
    } else if (c == 0xFF && d[pos + 1] == 0x15) { /* call [rip+x] */
      nb = 2;
    } else if (c == 0xF0 && d[pos + 1] == 0x83 && d[pos + 2] == 0x05) { /* lock add [rip+x] */
      nb = 3;
    } else if ((c == 0x48 || c == 0x4C) && (d[pos + 2] & 7) == 5 &&
               (d[pos + 1] == 0x8D || (d[pos + 1] == 0x8B && !(c & 4) && !(d[pos + 2] & 0xF0)))) {
      nb = 3; /* lea/mov reg, [rip+x] */
    } else {
      pos++;
      continue;
    }
    i = pos;
    p = d + pos + nb;
    if (i - last_x86 <= maxoff) wr32(p, rd32(p) - (uint32_t)i);
    t16 = (uint16_t)((uint32_t)i + rd16(p));
    i += nb + 3;
    if (i - last[t16] <= 65535) last_x86 = i;
    last[t16] = i;
    pos += nb + 4;
  }
}

static int lzms_decompress(struct lzms_state* st, const uint8_t* in, uint32_t inlen, uint8_t* out, uint32_t outlen) {
  struct lzms_rd rd;
  struct lzms_bits bs;
  uint32_t lz_rep[4], o = 0, i;
  uint64_t delta_rep[4];
  uint32_t s_main = 0, s_match = 0, s_lz = 0, s_delta = 0, s_lzrep[2] = {0, 0}, s_deltarep[2] = {0, 0};
  unsigned prev = 0; /* item anterior: 0 literal, 1 LZ, 2 delta (atraso da fila) */
  struct lzms_prob* pp;
  unsigned np;

  if ((inlen & 1) || inlen < 4) return -1;
  lzms_init_tables();
  rd.range = 0xFFFFFFFFu;
  rd.code = (rd16(in) << 16) | rd16(in + 2);
  rd.next = in + 4;
  rd.end = in + inlen;
  bs.buf = 0;
  bs.n = 0;
  bs.next = in + inlen;
  bs.begin = in;
  pp = &st->p_main[0];
  np = (unsigned)(sizeof(st->p_main) + sizeof(st->p_match) + sizeof(st->p_lz) + sizeof(st->p_delta) +
                  sizeof(st->p_lzrep) + sizeof(st->p_deltarep)) /
       (unsigned)sizeof(struct lzms_prob);
  for (i = 0; i < np; i++) {
    pp[i].zeros = 48;
    pp[i].recent = 0x0000000055555555ull;
  }
  {
    unsigned noff = lzms_num_off_slots(outlen);
    lzms_code_init(st, &st->literal, 256, 1024);
    lzms_code_init(st, &st->lz_off, noff, 1024);
    lzms_code_init(st, &st->length, LZMS_NLEN, 512);
    lzms_code_init(st, &st->delta_off, noff, 1024);
    lzms_code_init(st, &st->delta_pow, 8, 512);
  }
  for (i = 0; i < 4; i++) {
    lz_rep[i] = i + 1;
    delta_rep[i] = i + 1;
  }

  while (o < outlen) {
    int sym;
    uint32_t len, off;
    if (!lzms_bit(&rd, &s_main, 16, st->p_main)) {
      sym = lzms_sym(st, &bs, &st->literal);
      if (sym < 0) return -1;
      out[o++] = (uint8_t)sym;
      prev = 0;
      continue;
    }
    if (!lzms_bit(&rd, &s_match, 32, st->p_match)) {
      /* LZ */
      if (!lzms_bit(&rd, &s_lz, 64, st->p_lz)) {
        sym = lzms_sym(st, &bs, &st->lz_off);
        if (sym < 0) return -1;
        off = lzms_off_base[sym] + lzms_read(&bs, lzms_off_bits[sym]);
        lz_rep[3] = lz_rep[2];
        lz_rep[2] = lz_rep[1];
        lz_rep[1] = lz_rep[0];
      } else {
        unsigned d = prev & 1, r;
        if (!lzms_bit(&rd, &s_lzrep[0], 64, st->p_lzrep[0])) r = 0;
        else if (!lzms_bit(&rd, &s_lzrep[1], 64, st->p_lzrep[1])) r = 1;
        else r = 2;
        off = lz_rep[r + d];
        lz_rep[r + d] = lz_rep[r];
        for (; r > 0; r--) lz_rep[r] = lz_rep[r - 1];
      }
      lz_rep[0] = off;
      prev = 1;
      sym = lzms_sym(st, &bs, &st->length);
      if (sym < 0) return -1;
      len = lzms_len_base[sym] + lzms_read(&bs, lzms_len_bits[sym]);
      if (off > o || len > outlen - o) return -1;
      {
        const uint8_t* src = out + o - off;
        uint8_t* dst = out + o;
        o += len;
        while (len--) *dst++ = *src++;
      }
    } else {
      /* delta */
      uint64_t pair;
      uint32_t power, raw, span;
      if (!lzms_bit(&rd, &s_delta, 64, st->p_delta)) {
        sym = lzms_sym(st, &bs, &st->delta_pow);
        if (sym < 0) return -1;
        power = (uint32_t)sym;
        sym = lzms_sym(st, &bs, &st->delta_off);
        if (sym < 0) return -1;
        raw = lzms_off_base[sym] + lzms_read(&bs, lzms_off_bits[sym]);
        pair = ((uint64_t)power << 32) | raw;
        delta_rep[3] = delta_rep[2];
        delta_rep[2] = delta_rep[1];
        delta_rep[1] = delta_rep[0];
      } else {
        unsigned d = prev >> 1, r;
        if (!lzms_bit(&rd, &s_deltarep[0], 64, st->p_deltarep[0])) r = 0;
        else if (!lzms_bit(&rd, &s_deltarep[1], 64, st->p_deltarep[1])) r = 1;
        else r = 2;
        pair = delta_rep[r + d];
        delta_rep[r + d] = delta_rep[r];
        for (; r > 0; r--) delta_rep[r] = delta_rep[r - 1];
        power = (uint32_t)(pair >> 32);
        raw = (uint32_t)pair;
      }
      delta_rep[0] = pair;
      prev = 2;
      sym = lzms_sym(st, &bs, &st->length);
      if (sym < 0) return -1;
      len = lzms_len_base[sym] + lzms_read(&bs, lzms_len_bits[sym]);
      span = (uint32_t)1 << power;
      off = raw << power;
      if ((off >> power) != raw || off + span < off || off + span > o || len > outlen - o) return -1;
      {
        uint8_t* dst = out + o;
        const uint8_t* m = dst - off;
        o += len;
        while (len--) {
          *dst = (uint8_t)(*m + *(dst - span) - *(m - span));
          dst++;
          m++;
        }
      }
    }
  }
  lzms_x86_undo(out, (int32_t)outlen, st->last_target);
  return 0;
}

/* ======================= XPRESS Huffman ======================= */

struct xh_bits {
  uint32_t buf;
  unsigned n;
  const uint8_t *next, *end;
};
static void xh_need(struct xh_bits* b, unsigned k) {
  if (b->n >= k) return;
  if (b->end - b->next < 2) {
    b->n = 32; /* fim: zeros */
    return;
  }
  b->buf |= rd16(b->next) << (16 - b->n);
  b->next += 2;
  b->n += 16;
}
static uint32_t xh_pop(struct xh_bits* b, unsigned k) {
  uint32_t v;
  if (!k) return 0;
  v = b->buf >> (32 - k);
  b->buf <<= k;
  b->n -= k;
  return v;
}

/* Um ou mais blocos de 64 KB de saida, cada um com a sua tabela. */
static int xhuff_decompress(struct hcode* h, const uint8_t* in, uint32_t inlen, uint8_t* out, uint32_t outlen) {
  const uint8_t* ip = in;
  const uint8_t* iend = in + inlen;
  uint32_t o = 0;
  uint8_t lens[512];
  while (o < outlen) {
    struct xh_bits b;
    uint32_t bend = outlen - o > 65536 ? o + 65536 : outlen;
    unsigned k;
    if (iend - ip < 256) return -1;
    for (k = 0; k < 256; k++) {
      lens[2 * k] = ip[k] & 15;
      lens[2 * k + 1] = ip[k] >> 4;
    }
    if (hc_build(h, lens, 512)) return -1;
    b.buf = 0;
    b.n = 0;
    b.next = ip + 256;
    b.end = iend;
    while (o < bend) {
      unsigned l = 0;
      int sym;
      uint32_t len, off;
      xh_need(&b, 15);
      sym = hc_lookup(h, b.buf >> 17, &l);
      if (sym < 0) return -1;
      b.buf <<= l;
      b.n -= l;
      if (sym < 256) {
        out[o++] = (uint8_t)sym;
        continue;
      }
      len = (uint32_t)sym & 15;
      k = ((unsigned)sym >> 4) & 15;
      xh_need(&b, 16);
      off = ((uint32_t)1 << k) | xh_pop(&b, k);
      if (len == 15) {
        if (b.next >= b.end) return -1;
        len += *b.next++;
        if (len == 15 + 255) {
          if (b.end - b.next < 2) return -1;
          len = rd16(b.next);
          b.next += 2;
          if (len == 0) {
            if (b.end - b.next < 4) return -1;
            len = rd32(b.next);
            b.next += 4;
          }
        }
      }
      len += 3;
      if (off > o || len > outlen - o) return -1;
      {
        const uint8_t* src = out + o - off;
        uint8_t* dst = out + o;
        o += len;
        while (len--) *dst++ = *src++;
      }
    }
    ip = b.next; /* proxima tabela onde a leitura parou */
  }
  return 0;
}

/* ======================= modo buffer ======================= */

struct cab_dec {
  uint32_t magic; /* 'CABD' */
  uint32_t alg;   /* algoritmo, com COMPRESS_RAW */
};
#define CABD_MAGIC 0x44424143u

/* Um pedaco: 0 certo, -1 dados invalidos, -2 sem memoria. *ws e o espaco de
 * trabalho do algoritmo, alocado no primeiro pedaco (quem chama solta). */
static int cab_chunk(unsigned alg, void** ws, const uint8_t* in, uint32_t inlen, uint8_t* out, uint32_t outlen) {
  if (alg == ALG_LZMS) {
    if (!*ws && !(*ws = cab_alloc(sizeof(struct lzms_state)))) return -2;
    return lzms_decompress((struct lzms_state*)*ws, in, inlen, out, outlen);
  }
  if (alg == ALG_XPRESS_HUFF) {
    if (!*ws && !(*ws = cab_alloc(sizeof(struct hcode)))) return -2;
    return xhuff_decompress((struct hcode*)*ws, in, inlen, out, outlen);
  }
  return -1;
}

/*
 * Descompacta no modo buffer. *need recebe o tamanho descompactado (mesmo
 * quando out e pequeno). Devolve 0, -1 (dados invalidos), -2 (sem memoria)
 * ou -3 (buffer pequeno).
 */
#ifndef CAB_TEST
static
#endif
int cab_buffer_decompress(unsigned alg, const uint8_t* in, size_t inlen, uint8_t* out, size_t outcap, size_t* need) {
  uint64_t total, chunk, done = 0;
  size_t pos;
  unsigned halg;
  void* ws = 0;
  int r = 0;
  *need = 0;
  if (inlen < 24 || rd32(in) != CAB_MAGIC || rd16(in + 4) < 24) return -1;
  halg = in[7];
  if (halg == ALG_LZMS || halg == ALG_XPRESS_HUFF) alg = halg;
  total = rd64(in + 8);
  chunk = rd64(in + 16);
  pos = rd16(in + 4);
  if (total > (uint64_t)(size_t)-1) return -1;
  *need = (size_t)total;
  if (!out || outcap < total) return -3;
  if (total && (chunk == 0 || chunk > 0x40000000u)) return -1;
  while (done < total && r == 0) {
    uint32_t us = (uint32_t)(total - done < chunk ? total - done : chunk), cs;
    if (pos > inlen || inlen - pos < 4) {
      r = -1;
      break;
    }
    cs = rd32(in + pos);
    pos += 4;
    if (cs > inlen - pos) {
      r = -1;
      break;
    }
    if (cs == us)
      memcpy(out + done, in + pos, us);
    else
      r = cab_chunk(alg, &ws, in + pos, cs, out + done, us);
    pos += cs;
    done += us;
  }
  if (ws) cab_free(ws);
  return r;
}

#ifndef CAB_TEST
/* ======================= API ======================= */

#define ERROR_INVALID_HANDLE_ 6
#define ERROR_NOT_ENOUGH_MEMORY_ 8
#define ERROR_INVALID_DATA_ 13
#define ERROR_BAD_COMPRESSION_BUFFER 605

static WINAPI BOOL CreateDecompressor(DWORD alg, void* alloc_routines, void** handle) {
  unsigned a = alg & ~COMPRESS_RAW;
  struct cab_dec* d;
  (void)alloc_routines;
  if (!handle) {
    wset_lasterr(ERROR_INVALID_PARAMETER);
    return 0;
  }
  *handle = 0;
  if (a != ALG_LZMS && a != ALG_XPRESS_HUFF) {
    char t[2] = {(char)('0' + (a % 10)), 0};
    wsay("cabinet: CreateDecompressor sem o algoritmo ", t);
    wset_lasterr(a == ALG_MSZIP || a == ALG_XPRESS ? ERROR_NOT_SUPPORTED : ERROR_INVALID_PARAMETER);
    return 0;
  }
  d = (struct cab_dec*)cab_alloc(sizeof(*d));
  if (!d) {
    wset_lasterr(ERROR_NOT_ENOUGH_MEMORY_);
    return 0;
  }
  d->magic = CABD_MAGIC;
  d->alg = alg;
  *handle = d;
  return 1;
}

static WINAPI BOOL CloseDecompressor(void* handle) {
  struct cab_dec* d = (struct cab_dec*)handle;
  if (!d || d->magic != CABD_MAGIC) {
    wset_lasterr(ERROR_INVALID_HANDLE_);
    return 0;
  }
  d->magic = 0;
  cab_free(d);
  return 1;
}

static WINAPI BOOL Decompress(void* handle, const void* in, size_t inlen, void* out, size_t outcap, size_t* outlen) {
  struct cab_dec* d = (struct cab_dec*)handle;
  size_t need = 0;
  int r;
  if (!d || d->magic != CABD_MAGIC) {
    wset_lasterr(ERROR_INVALID_HANDLE_);
    return 0;
  }
  if (!in && inlen) {
    wset_lasterr(ERROR_INVALID_PARAMETER);
    return 0;
  }
  if (d->alg & COMPRESS_RAW) {
    /* sem cabecalho: a saida tem o tamanho do buffer */
    if (outcap > 0xFFFFFFFFu || inlen > 0xFFFFFFFFu) {
      wset_lasterr(ERROR_INVALID_PARAMETER);
      return 0;
    }
    void* ws = 0;
    need = outcap;
    if (!outcap) r = 0;
    else if (!out) r = -1;
    else r = cab_chunk(d->alg & ~COMPRESS_RAW, &ws, (const uint8_t*)in, (uint32_t)inlen, (uint8_t*)out, (uint32_t)outcap);
    if (ws) cab_free(ws);
  } else {
    r = cab_buffer_decompress(d->alg, (const uint8_t*)in, inlen, (uint8_t*)out, outcap, &need);
  }
  if (outlen) *outlen = r == -1 || r == -2 ? 0 : need;
  if (r == 0) return 1;
  wset_lasterr(r == -3 ? ERROR_INSUFFICIENT_BUFFER : r == -2 ? ERROR_NOT_ENOUGH_MEMORY_ : ERROR_BAD_COMPRESSION_BUFFER);
  return 0;
}

/* informacao do descompactador: nada a ajustar */
static WINAPI BOOL SetDecompressorInformation(void* h, int cls, const void* info, size_t n) {
  (void)h;
  (void)cls;
  (void)info;
  (void)n;
  return 1;
}
static WINAPI BOOL QueryDecompressorInformation(void* h, int cls, void* info, size_t n) {
  (void)h;
  (void)cls;
  if (info && n) memset(info, 0, n);
  return 1;
}
static WINAPI BOOL ResetDecompressor(void* h) {
  (void)h;
  return 1;
}

#define S(n) {#n, (void*)n}
const struct wine_sym cabinet_syms[] = {S(CreateDecompressor), S(Decompress), S(CloseDecompressor),
                                        S(SetDecompressorInformation), S(QueryDecompressorInformation),
                                        S(ResetDecompressor), {0, 0}};
#endif
