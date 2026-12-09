/*
 * wcab.c - arquivos .CAB da Microsoft: leitura, descompressao (nenhuma,
 * MSZIP e LZX) e o SetupIterateCabinetW da setupapi.
 *
 * O OfficeSetup.exe baixa o v64.cab (LZX, janela 2^21) da CDN e o abre com
 * SetupIterateCabinetW para tirar o v64.hash e o VersionDescriptor.xml.
 *
 * LZX como no formato CAB (o mesmo do libmspack/lzxd): fluxo de palavras de
 * 16 bits little-endian lidas do bit mais alto; blocos verbatim, aligned e
 * uncompressed; arvores de Huffman canonicas com comprimentos em delta
 * (pre-arvore de 20 simbolos); R0/R1/R2; translacao E8 por quadro de 32 KB.
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"
#include "zip.h"

const uint8_t* wfile_map(const char* path, uint64_t* size, void** tofree); /* file.c */

#define LZX_FRAME 32768

/* ---------- leitor de bits ---------- */
struct bits {
  const uint8_t* p;
  const uint8_t* end;
  uint32_t buf; /* bits validos alinhados no topo */
  int n;
};
static void b_fill(struct bits* b) {
  while (b->n <= 16) {
    uint32_t w = 0;
    if (b->p + 1 < b->end) w = (uint32_t)b->p[0] | ((uint32_t)b->p[1] << 8);
    else if (b->p < b->end) w = b->p[0];
    if (b->p < b->end) b->p += 2;
    b->buf |= w << (16 - b->n);
    b->n += 16;
  }
}
static uint32_t b_read(struct bits* b, int k) {
  uint32_t v;
  if (!k) return 0;
  if (k > 16) {
    uint32_t hi = b_read(b, 16);
    return (hi << (k - 16)) | b_read(b, k - 16);
  }
  b_fill(b);
  v = b->buf >> (32 - k);
  b->buf <<= k;
  b->n -= k;
  return v;
}
/* alinha em 16 bits (fim do quadro / bloco sem compressao) */
static void b_align(struct bits* b) {
  int r = b->n & 15;
  if (r) b_read(b, r);
}

/* ---------- Huffman canonico (decodificacao no estilo do puff) ---------- */
#define HMAX 16
struct huff {
  uint16_t count[HMAX + 1];
  uint16_t sym[720];
};
static int huff_build(struct huff* h, const uint8_t* lens, int n) {
  uint16_t offs[HMAX + 2];
  int i;
  memset(h->count, 0, sizeof(h->count));
  for (i = 0; i < n; i++) h->count[lens[i]]++;
  h->count[0] = 0;
  offs[1] = 0;
  for (i = 1; i <= HMAX; i++) offs[i + 1] = (uint16_t)(offs[i] + h->count[i]);
  for (i = 0; i < n; i++)
    if (lens[i]) h->sym[offs[lens[i]]++] = (uint16_t)i;
  return 0;
}
static int huff_dec(struct bits* b, const struct huff* h) {
  int code = 0, first = 0, index = 0, len;
  for (len = 1; len <= HMAX; len++) {
    int count = h->count[len];
    code |= (int)b_read(b, 1);
    if (code - count < first) return h->sym[index + (code - first)];
    index += count;
    first += count;
    first <<= 1;
    code <<= 1;
  }
  return -1;
}

/* ---------- LZX ---------- */
struct lzx {
  uint8_t* win;
  uint32_t wsize, wpos;
  uint32_t r0, r1, r2;
  int nslots;
  uint8_t main_len[256 + 50 * 8];
  uint8_t len_len[249];
  struct huff main_t, len_t, align_t;
  int block_type;
  uint32_t block_left;
  int header_read;
  uint32_t intel_size;
  int intel_started;
  uint32_t intel_pos;
  uint32_t frames;
  uint32_t block_len;  /* tamanho do bloco atual (o sem compressao impar tem 1 byte a mais) */
  uint32_t carry;      /* bytes de um match que passou do quadro anterior */
};
static const uint8_t extra_bits[51] = {0,  0,  0,  0,  1,  1,  2,  2,  3,  3,  4,  4,  5,  5,  6,  6,  7,
                                       7,  8,  8,  9,  9,  10, 10, 11, 11, 12, 12, 13, 13, 14, 14, 15, 15,
                                       16, 16, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17};
static uint32_t pos_base[51];

static int lzx_init(struct lzx* z, int wbits) {
  static const int slots[] = {30, 32, 34, 36, 38, 42, 50}; /* janelas 2^15..2^21 */
  int i;
  if (wbits < 15 || wbits > 21) return -1;
  memset(z, 0, sizeof(*z));
  z->wsize = 1u << wbits;
  z->win = (uint8_t*)k_malloc(z->wsize);
  if (!z->win) return -1;
  memset(z->win, 0, z->wsize);
  z->nslots = slots[wbits - 15];
  z->r0 = z->r1 = z->r2 = 1;
  pos_base[0] = 0;
  for (i = 0; i < 50; i++) pos_base[i + 1] = pos_base[i] + (1u << extra_bits[i]);
  return 0;
}
static void lzx_free(struct lzx* z) {
  if (z->win) k_free(z->win);
  z->win = 0;
}

/* comprimentos lens[first..last) com a pre-arvore (delta sobre os antigos) */
static int read_lens(struct bits* b, uint8_t* lens, int first, int last) {
  uint8_t pl[20];
  struct huff pt;
  int i, x;
  for (i = 0; i < 20; i++) pl[i] = (uint8_t)b_read(b, 4);
  huff_build(&pt, pl, 20);
  for (x = first; x < last;) {
    int z = huff_dec(b, &pt), y;
    if (z < 0) return -1;
    if (z == 17) {
      y = (int)b_read(b, 4) + 4;
      while (y-- && x < last) lens[x++] = 0;
    } else if (z == 18) {
      y = (int)b_read(b, 5) + 20;
      while (y-- && x < last) lens[x++] = 0;
    } else if (z == 19) {
      y = (int)b_read(b, 1) + 4;
      z = huff_dec(b, &pt);
      if (z < 0) return -1;
      z = lens[x] - z;
      if (z < 0) z += 17;
      while (y-- && x < last) lens[x++] = (uint8_t)z;
    } else {
      z = lens[x] - z;
      if (z < 0) z += 17;
      lens[x++] = (uint8_t)z;
    }
  }
  return 0;
}

static int lzx_block_header(struct lzx* z, struct bits* b) {
  uint32_t hi, lo;
  int i;
  z->block_type = (int)b_read(b, 3);
  hi = b_read(b, 16);
  lo = b_read(b, 8);
  z->block_left = (hi << 8) | lo;
  z->block_len = z->block_left;
  switch (z->block_type) {
    case 2: { /* aligned: arvore de 8 simbolos, 3 bits cada */
      uint8_t al[8];
      for (i = 0; i < 8; i++) al[i] = (uint8_t)b_read(b, 3);
      huff_build(&z->align_t, al, 8);
    }
      /* fallthrough: o resto e igual ao verbatim */
    case 1:
      if (read_lens(b, z->main_len, 0, 256) < 0) return -1;
      if (read_lens(b, z->main_len, 256, 256 + z->nslots * 8) < 0) return -1;
      huff_build(&z->main_t, z->main_len, 256 + z->nslots * 8);
      if (z->main_len[0xE8]) z->intel_started = 1;
      if (read_lens(b, z->len_len, 0, 249) < 0) return -1;
      huff_build(&z->len_t, z->len_len, 249);
      return 0;
    case 3: { /* sem compressao: alinha, R0/R1/R2 em 32 bits LE */
      uint8_t r[12];
      z->intel_started = 1;
      /* o padding vai ate a proxima palavra; se ja estava alinhado, a palavra
       * inteira de 16 bits e descartada (como o lzxd) */
      if (b->n & 15) b_align(b);
      else b_read(b, 16);
      /* o que sobrou no buffer de bits volta para os bytes */
      b->p -= b->n / 8;
      b->buf = 0;
      b->n = 0;
      if (b->p + 12 > b->end) return -1;
      memcpy(r, b->p, 12);
      b->p += 12;
      z->r0 = (uint32_t)r[0] | ((uint32_t)r[1] << 8) | ((uint32_t)r[2] << 16) | ((uint32_t)r[3] << 24);
      z->r1 = (uint32_t)r[4] | ((uint32_t)r[5] << 8) | ((uint32_t)r[6] << 16) | ((uint32_t)r[7] << 24);
      z->r2 = (uint32_t)r[8] | ((uint32_t)r[9] << 8) | ((uint32_t)r[10] << 16) | ((uint32_t)r[11] << 24);
      return 0;
    }
  }
  return -1;
}

static void put_byte(struct lzx* z, uint8_t c, uint8_t* out, uint32_t* o) {
  z->win[z->wpos] = c;
  z->wpos = (z->wpos + 1) & (z->wsize - 1);
  out[(*o)++] = c;
}

/* decodifica um quadro de ate 32 KB (frame_len bytes) em out */
/* out tem cap bytes (o resto da pasta): um match pode passar do quadro, e o
 * excesso ja conta como saida do quadro seguinte (como o lzxd) */
static int lzx_frame(struct lzx* z, struct bits* b, uint8_t* out, uint32_t frame_len, uint32_t cap) {
  uint32_t o = z->carry;
  z->carry = 0;
  if (!z->header_read) {
    z->header_read = 1;
    if (b_read(b, 1)) {
      uint32_t hi = b_read(b, 16), lo = b_read(b, 16);
      z->intel_size = (hi << 16) | lo;
    }
  }
  while (o < frame_len) {
    uint32_t todo;
    if (!z->block_left) {
      /* bloco sem compressao de tamanho impar: um byte de enchimento */
      if (lzx_block_header(z, b) < 0) return -1;
    }
    todo = z->block_left;
    if (todo > frame_len - o) todo = frame_len - o;
    z->block_left -= todo;
    if (z->block_type == 3) {
      if ((uint32_t)(b->end - b->p) < todo) return -1;
      while (todo--) put_byte(z, *b->p++, out, &o);
      if (!z->block_left && (z->block_len & 1) && b->p < b->end) b->p++; /* enchimento */
      continue;
    }
    while (todo > 0) {
      int m = huff_dec(b, &z->main_t);
      uint32_t len, off, slot, k;
      if (m < 0) return -1;
      if (m < 256) {
        put_byte(z, (uint8_t)m, out, &o);
        todo--;
        continue;
      }
      m -= 256;
      len = (uint32_t)(m & 7);
      slot = (uint32_t)(m >> 3);
      if (len == 7) {
        int f = huff_dec(b, &z->len_t);
        if (f < 0) return -1;
        len += (uint32_t)f;
      }
      len += 2;
      if (slot == 0) {
        off = z->r0;
      } else if (slot == 1) {
        off = z->r1;
        z->r1 = z->r0;
        z->r0 = off;
      } else if (slot == 2) {
        off = z->r2;
        z->r2 = z->r0;
        z->r0 = off;
      } else {
        uint32_t extra = extra_bits[slot];
        off = pos_base[slot] - 2;
        if (z->block_type == 2) {
          if (extra > 3) {
            off += b_read(b, (int)extra - 3) << 3;
            k = (uint32_t)huff_dec(b, &z->align_t);
            off += k;
          } else if (extra == 3) {
            off += (uint32_t)huff_dec(b, &z->align_t);
          } else if (extra > 0) {
            off += b_read(b, (int)extra);
          } else {
            off = 1;
          }
        } else {
          off += b_read(b, (int)extra);
        }
        z->r2 = z->r1;
        z->r1 = z->r0;
        z->r0 = off;
      }
      if (len > todo) { /* passa do quadro: o excesso sai do bloco e fica para o proximo */
        uint32_t over = len - todo;
        if (over > z->block_left || o + len > cap) return -1;
        z->block_left -= over;
        z->carry = over;
        todo = len;
      }
      todo -= len;
      for (k = 0; k < len; k++) {
        uint8_t c = z->win[(z->wpos - off) & (z->wsize - 1)];
        put_byte(z, c, out, &o);
      }
    }
  }
  /* fim do quadro: realinha em 16 bits */
  b_align(b);
  /* translacao E8 (CALL relativo -> absoluto, desfeita aqui) */
  if (z->intel_started && z->intel_size && z->frames < 32768 && frame_len > 10) {
    uint32_t i;
    for (i = 0; i < frame_len - 10; i++) {
      if (out[i] == 0xE8) {
        int32_t cur = (int32_t)(z->intel_pos + i);
        int32_t abs_ = (int32_t)((uint32_t)out[i + 1] | ((uint32_t)out[i + 2] << 8) | ((uint32_t)out[i + 3] << 16) |
                                 ((uint32_t)out[i + 4] << 24));
        if (abs_ >= -cur && abs_ < (int32_t)z->intel_size) {
          int32_t rel = abs_ >= 0 ? abs_ - cur : abs_ + (int32_t)z->intel_size;
          out[i + 1] = (uint8_t)rel;
          out[i + 2] = (uint8_t)(rel >> 8);
          out[i + 3] = (uint8_t)(rel >> 16);
          out[i + 4] = (uint8_t)(rel >> 24);
        }
        i += 4;
      }
    }
  }
  z->intel_pos += frame_len;
  z->frames++;
  return 0;
}

/* ---------- CAB ---------- */
#define R16(p) ((uint32_t)(p)[0] | ((uint32_t)(p)[1] << 8))
#define R32(p) (R16(p) | (R16((p) + 2) << 16))

struct cab_file {
  char name[260];
  uint32_t usize, uoff;
  uint16_t folder, date, time, attr;
};
struct cab {
  const uint8_t* d;
  uint64_t size;
  uint32_t nfolders, nfiles;
  uint32_t fold_off;     /* primeiro CFFOLDER */
  uint32_t fold_extra;   /* reserva por CFFOLDER */
  uint32_t data_extra;   /* reserva por CFDATA */
  uint32_t files_off;
};
static int cab_open(struct cab* c, const uint8_t* d, uint64_t size) {
  uint32_t flags, p = 36;
  memset(c, 0, sizeof(*c));
  if (size < 36 || memcmp(d, "MSCF", 4)) return -1;
  c->d = d;
  c->size = size;
  c->files_off = R32(d + 16);
  c->nfolders = R16(d + 26);
  c->nfiles = R16(d + 28);
  flags = R16(d + 30);
  if (flags & 4) {
    uint32_t hres = R16(d + 36);
    c->fold_extra = d[38];
    c->data_extra = d[39];
    p = 40 + hres;
  }
  if (flags & 1) { /* cabinet anterior: dois nomes */
    while (p < size && d[p]) p++;
    p++;
    while (p < size && d[p]) p++;
    p++;
  }
  if (flags & 2) { /* proximo */
    while (p < size && d[p]) p++;
    p++;
    while (p < size && d[p]) p++;
    p++;
  }
  c->fold_off = p;
  return c->files_off < size ? 0 : -1;
}
static int cab_file_at(const struct cab* c, uint32_t i, struct cab_file* f, uint32_t* pos) {
  uint32_t p = *pos, k = 0;
  (void)i;
  if (p + 16 > c->size) return -1;
  f->usize = R32(c->d + p);
  f->uoff = R32(c->d + p + 4);
  f->folder = (uint16_t)R16(c->d + p + 8);
  f->date = (uint16_t)R16(c->d + p + 10);
  f->time = (uint16_t)R16(c->d + p + 12);
  f->attr = (uint16_t)R16(c->d + p + 14);
  p += 16;
  while (p < c->size && c->d[p] && k < sizeof(f->name) - 1) f->name[k++] = (char)c->d[p++];
  f->name[k] = 0;
  while (p < c->size && c->d[p]) p++;
  *pos = p + 1;
  return 0;
}

/* descomprime a pasta inteira; devolve o buffer (k_free) e o tamanho */
static uint8_t* cab_folder(const struct cab* c, uint32_t fi, uint32_t* out_len) {
  const uint8_t* f = c->d + c->fold_off + fi * (8 + c->fold_extra);
  uint32_t doff = R32(f), ndata = R16(f + 4), type = R16(f + 6);
  uint32_t i, total = 0, p;
  uint8_t* out;
  uint8_t* comp = 0;
  uint32_t clen = 0;
  struct lzx z;
  memset(&z, 0, sizeof(z));
  /* tamanho total e os dados comprimidos em sequencia */
  for (p = doff, i = 0; i < ndata; i++) {
    uint32_t cb, ub;
    if (p + 8 > c->size) return 0;
    cb = R16(c->d + p + 4);
    ub = R16(c->d + p + 6);
    total += ub;
    clen += cb;
    p += 8 + c->data_extra + cb;
  }
  out = (uint8_t*)k_malloc(total ? total : 1);
  if (!out) return 0;
  if ((type & 15) == 3) {
    comp = (uint8_t*)k_malloc(clen + 4);
    if (!comp || lzx_init(&z, (int)((type >> 8) & 31)) < 0) {
      if (comp) k_free(comp);
      k_free(out);
      return 0;
    }
  }
  {
    uint32_t o = 0, cpos = 0;
    for (p = doff, i = 0; i < ndata; i++) {
      uint32_t cb = R16(c->d + p + 4), ub = R16(c->d + p + 6);
      const uint8_t* src = c->d + p + 8 + c->data_extra;
      if (src + cb > c->d + c->size) goto fail;
      switch (type & 15) {
        case 0: /* sem compressao */
          memcpy(out + o, src, cb < ub ? cb : ub);
          break;
        case 1: /* MSZIP: deflate com o dicionario do bloco anterior (ainda nao) */
          wlog("cab: MSZIP ainda nao implementado", 0);
          goto fail;
        case 3: { /* LZX: o fluxo continua entre os blocos; um quadro por CFDATA */
          struct bits b;
          memcpy(comp + cpos, src, cb);
          b.p = comp + cpos;
          b.end = comp + cpos + cb;
          b.buf = 0;
          b.n = 0;
          if (lzx_frame(&z, &b, out + o, ub, total - o) < 0) goto fail;
          cpos += cb;
          break;
        }
        default:
          goto fail;
      }
      o += ub;
      p += 8 + c->data_extra + cb;
    }
  }
  if (comp) k_free(comp);
  lzx_free(&z);
  *out_len = total;
  return out;
fail:
  wlogx("cab: falha descomprimindo a pasta (tipo) ", type);
  if (comp) k_free(comp);
  lzx_free(&z);
  k_free(out);
  return 0;
}

/* ---------- SetupIterateCabinetW ---------- */
typedef unsigned(WINAPI* sp_cb)(void* ctx, unsigned notif, uintptr_t p1, uintptr_t p2);
struct cabinet_info_w {
  const wchar16* path;
  const wchar16* file;
  const wchar16* disk;
  uint16_t set_id, number;
};
struct file_in_cab_w {
  const wchar16* name;
  DWORD size, err;
  uint16_t date, time, attr;
  wchar16 target[260];
};
struct filepaths_w {
  const wchar16* target;
  const wchar16* source;
  unsigned err;
  DWORD flags;
};

static WINAPI BOOL SetupIterateCabinetW(const wchar16* cabfile, DWORD res, sp_cb cb, void* ctx) {
  char path[300];
  uint64_t size = 0;
  void* tofree = 0;
  const uint8_t* d;
  struct cab c;
  uint32_t i, pos;
  uint32_t cur_folder = 0xFFFFFFFFu, flen = 0;
  uint8_t* fdata = 0;
  BOOL ok = 1;
  (void)res;
  if (!cabfile || !cb) {
    wset_lasterr(87);
    return 0;
  }
  wpath16(cabfile, path, (int)sizeof(path));
  d = wfile_map(path, &size, &tofree);
  if (!d || cab_open(&c, d, size) < 0) {
    if (tofree) k_free(tofree);
    wlog("SetupIterateCabinetW: nao e um CAB: ", path);
    wset_lasterr(d ? 13 : 2); /* ERROR_INVALID_DATA / FILE_NOT_FOUND */
    return 0;
  }
  {
    struct cabinet_info_w ci;
    const wchar16* slash = cabfile;
    const wchar16* q;
    for (q = cabfile; *q; q++)
      if (*q == '\\' || *q == '/') slash = q + 1;
    memset(&ci, 0, sizeof(ci));
    ci.path = cabfile;
    ci.file = slash;
    ci.disk = (const wchar16*)L"";
    ci.set_id = (uint16_t)R16(d + 32);
    ci.number = (uint16_t)R16(d + 34);
    cb(ctx, 0x10, (uintptr_t)&ci, 0); /* SPFILENOTIFY_CABINETINFO */
  }
  pos = c.files_off;
  for (i = 0; i < c.nfiles && ok; i++) {
    struct cab_file f;
    struct file_in_cab_w fi;
    wchar16 wname[260];
    unsigned r;
    int n;
    if (cab_file_at(&c, i, &f, &pos) < 0) break;
    n = wutf8_to_16(f.name, -1, wname, 259);
    wname[n < 0 ? 0 : n] = 0;
    memset(&fi, 0, sizeof(fi));
    fi.name = wname;
    fi.size = f.usize;
    fi.date = f.date;
    fi.time = f.time;
    fi.attr = f.attr;
    r = cb(ctx, 0x11, (uintptr_t)&fi, (uintptr_t)cabfile); /* SPFILENOTIFY_FILEINCABINET */
    if (r == 0) { /* FILEOP_ABORT */
      ok = 0;
      break;
    }
    if (r != 1) continue; /* FILEOP_SKIP */
    if (f.folder != cur_folder) {
      if (fdata) k_free(fdata);
      fdata = cab_folder(&c, f.folder, &flen);
      cur_folder = f.folder;
    }
    {
      char tgt[300];
      struct filepaths_w fp;
      unsigned err = 0;
      wpath16(fi.target, tgt, (int)sizeof(tgt));
      if (!fdata || (uint64_t)f.uoff + f.usize > flen) err = 13;
      else if (k_fsave(tgt, (const char*)fdata + f.uoff, (int)f.usize) < 0) err = 29; /* ERROR_WRITE_FAULT */
      if (wine_debug || err) wlog(err ? "SetupIterateCabinetW: falhou ao extrair " : "SetupIterateCabinetW: extraido ", tgt);
      memset(&fp, 0, sizeof(fp));
      fp.target = fi.target;
      fp.source = cabfile;
      fp.err = err;
      if (cb(ctx, 0x13, (uintptr_t)&fp, 0) != 0) ok = 0; /* SPFILENOTIFY_FILEEXTRACTED */
      if (err) ok = 0;
    }
  }
  if (fdata) k_free(fdata);
  if (tofree) k_free(tofree);
  if (!ok) wset_lasterr(13);
  return ok;
}

#define S(n) {#n, (void*)n}
const struct wine_sym wcab_syms[] = {S(SetupIterateCabinetW), {0, 0}};
