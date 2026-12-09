// sodos_vf.cpp - ver sodos_vf.h.
#include "sodos_vf.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <atomic>
#include <mutex>
#include <string>
#include <vector>

extern "C" {
int k_fsize(const char*);
int k_fread(const char*, unsigned, char*, int);
int k_thread_affinity(int, unsigned);
int k_thread_self(void);
void* k_hmalloc(unsigned long, unsigned long);
void k_hfree(void*);
int k_nvme_disk_read(int, uint32_t, uint32_t, uint32_t, void*);
}

struct vf_ext { uint64_t off, lba, len; };
struct sodos_vf {
  std::string path;
  uint64_t size = 0;
  int disk = -1;               // -1 = arquivo comum
  std::vector<vf_ext> ext;
  std::mutex mu;               // do cache
  std::vector<char> cache;
  uint64_t c_off = 0;
  size_t c_len = 0;
};

static thread_local char t_err[200];
const char* sodos_vf_error(void) { return t_err; }

#define SECS 128u              /* 64 KB por pedido: o driver fica sem IRQ durante um */

static int raw_secs(int disk, uint64_t lba, uint32_t n, void* dst) {
  for (int t = 0; t < 3; t++)
    if (k_nvme_disk_read(disk, (uint32_t)lba, (uint32_t)(lba >> 32), n, dst) == 0) return 0;
  snprintf(t_err, sizeof t_err, "SSD %d: erro lendo o setor %llu", disk, (unsigned long long)lba);
  return -1;
}

static int map_read(sodos_vf* f, char* dst, size_t n, uint64_t off) {
  alignas(16) char tmp[4096];
  size_t lo = 0, hi = f->ext.size();
  while (hi - lo > 1) {
    size_t m = (lo + hi) / 2;
    if (f->ext[m].off <= off) lo = m; else hi = m;
  }
  for (size_t i = lo; n; ) {
    if (i >= f->ext.size() || off < f->ext[i].off) {
      snprintf(t_err, sizeof t_err, "%s: buraco no mapa", f->path.c_str());
      return -1;
    }
    const vf_ext& e = f->ext[i];
    uint64_t in = off - e.off;
    if (in >= e.len) { i++; continue; }
    uint64_t left = e.len - in, lba = e.lba + in / 512;
    size_t k = n < left ? n : (size_t)left;
    if (in % 512 == 0 && k >= 512) {
      uint32_t s = (uint32_t)(k / 512 < SECS ? k / 512 : SECS);
      if (raw_secs(f->disk, lba, s, dst)) return -1;
      k = (size_t)s * 512;
    } else {
      size_t skip = in % 512;
      uint64_t want = (skip + k + 511) / 512;
      uint32_t s = want > sizeof tmp / 512 ? (uint32_t)(sizeof tmp / 512) : (uint32_t)want;
      if (raw_secs(f->disk, lba, s, tmp)) return -1;
      if (k > s * 512u - skip) k = s * 512u - skip;
      memcpy(dst, tmp + skip, k);
    }
    dst += k;
    off += k;
    n -= k;
  }
  return 0;
}

int sodos_vf_read(sodos_vf* f, void* dst, size_t n, uint64_t off) {
  if (off > f->size || n > f->size - off) {
    snprintf(t_err, sizeof t_err, "%s: leitura depois do fim", f->path.c_str());
    return -1;
  }
  if (f->disk >= 0) return map_read(f, (char*)dst, n, off);
  char* d = (char*)dst;
  while (n) {
    int k = n > (1u << 20) ? 1 << 20 : (int)n;
    int r = k_fread(f->path.c_str(), (unsigned)off, d, k);
    if (r <= 0) {
      snprintf(t_err, sizeof t_err, "%s: erro de leitura (%d)", f->path.c_str(), r);
      return -1;
    }
    d += r;
    off += (unsigned)r;
    n -= (size_t)r;
  }
  return 0;
}

int sodos_vf_read_cached(sodos_vf* f, void* dst, size_t n, uint64_t off) {
  std::lock_guard<std::mutex> g(f->mu);
  char* d = (char*)dst;
  if (f->cache.empty()) f->cache.resize(1 << 20);
  while (n) {
    if (off < f->c_off || off >= f->c_off + f->c_len) {
      if (off >= f->size) return -1;
      uint64_t b = off & ~(uint64_t)4095;
      size_t k = f->cache.size();
      if (k > f->size - b) k = (size_t)(f->size - b);
      f->c_len = 0;
      if (sodos_vf_read(f, f->cache.data(), k, b)) return -1;
      f->c_off = b;
      f->c_len = k;
    }
    size_t k = (size_t)(f->c_off + f->c_len - off);
    if (k > n) k = n;
    memcpy(d, f->cache.data() + (off - f->c_off), k);
    d += k;
    off += k;
    n -= k;
  }
  return 0;
}

static uint32_t crc32(const unsigned char* p, size_t n) {
  uint32_t c = ~0u;
  for (size_t i = 0; i < n; i++) {
    c ^= p[i];
    for (int b = 0; b < 8; b++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
  }
  return ~c;
}

sodos_vf* sodos_vf_open(const char* path) {
  char head[16] = {0};
  int sz = k_fsize(path);
  if (sz <= 0) {
    snprintf(t_err, sizeof t_err, "nao achei %s", path);
    errno = ENOENT;
    return nullptr;
  }
  if (k_fread(path, 0, head, 9) != 9) {
    snprintf(t_err, sizeof t_err, "nao li %s", path);
    errno = EIO;
    return nullptr;
  }
  sodos_vf* f = new sodos_vf;
  f->path = path;
  f->size = (uint64_t)sz;
  if (memcmp(head, "SODOSMAP1", 9) != 0) return f;

  std::string txt((size_t)sz, 0);
  if (sodos_vf_read(f, &txt[0], txt.size(), 0)) { delete f; return nullptr; }
  struct chk { uint64_t off; uint32_t crc; };
  std::vector<chk> chks;
  for (size_t p = 0; p < txt.size(); ) {
    size_t q = txt.find('\n', p);
    if (q == std::string::npos) q = txt.size();
    std::string l = txt.substr(p, q - p);
    unsigned long long a = 0, b = 0, c = 0;
    if (sscanf(l.c_str(), "size %llu", &a) == 1) f->size = a;
    else if (sscanf(l.c_str(), "disk %llu", &a) == 1) f->disk = (int)a;
    else if (sscanf(l.c_str(), "crc %llu %llu", &a, &b) == 2) chks.push_back({a, (uint32_t)b});
    else if (sscanf(l.c_str(), "ext %llu %llu %llu", &a, &b, &c) == 3) f->ext.push_back({a, b, c});
    p = q + 1;
  }
  if (f->disk < 0 || f->ext.empty()) {
    snprintf(t_err, sizeof t_err, "%s: mapa invalido", path);
    delete f;
    return nullptr;
  }
  // O arquivo pode ter sido movido ou apagado no Linux depois do mapa.
  std::vector<unsigned char> blk(4096);
  for (const chk& k : chks) {
    if (sodos_vf_read(f, blk.data(), blk.size(), k.off)) { delete f; return nullptr; }
    if (crc32(blk.data(), blk.size()) != k.crc) {
      snprintf(t_err, sizeof t_err, "%s: o arquivo mudou de lugar no SSD; gere o mapa de novo (mapa.py)", path);
      delete f;
      errno = EIO;
      return nullptr;
    }
  }
  return f;
}

void sodos_vf_close(sodos_vf* f) { delete f; }
uint64_t sodos_vf_size(const sodos_vf* f) { return f->size; }

// ---- mapas sob demanda: cada arquivo ganha 1 TB a partir de 0x600000000000
static sodos_vf* lazy_f[16];
static std::atomic<int> lazy_n{0};

void* sodos_lazy_map(sodos_vf* f) {
  int i, n = lazy_n;
  for (i = 0; i < n; i++)
    if (lazy_f[i] == f) break;
  if (i == n) {
    if (n >= 16) return nullptr;
    lazy_f[n] = f;
    lazy_n = n + 1;
  }
  return (void*)((6ull << 44) + ((uint64_t)i << 40));
}

const void* sodos_lazy_row(const void* p, size_t n) {
  static thread_local char* buf;
  static thread_local size_t cap;
  uint64_t a = (uint64_t)(uintptr_t)p - (6ull << 44);
  int i = (int)(a >> 40);
  if (n > cap) {
    free(buf);
    buf = (char*)malloc(n + 64);
    cap = n;
  }
  if (i >= lazy_n || !buf || sodos_vf_read(lazy_f[i], buf, n, a & ((1ull << 40) - 1))) {
    fprintf(stderr, "leitura sob demanda falhou: %s\n", t_err);
    abort();
  }
  return buf;
}

// ---- memoria: os 16 bytes antes do bloco guardam o original e de onde veio
void* sodos_aligned_malloc(size_t n, size_t align) {
  if (align < 64) align = 64;
  bool hi = n >= (1u << 20);
  char* raw = hi ? (char*)k_hmalloc(n + align + 64, 4096) : (char*)malloc(n + align + 64);
  if (!raw) return nullptr;
  char* p = (char*)(((uintptr_t)raw + 64 + align - 1) & ~(uintptr_t)(align - 1));
  ((void**)p)[-1] = raw;
  ((uintptr_t*)p)[-2] = hi;
  return p;
}

void sodos_aligned_free(void* p) {
  if (!p) return;
  if (((uintptr_t*)p)[-2]) k_hfree(((void**)p)[-1]);
  else free(((void**)p)[-1]);
}

void sodos_set_affinity(const bool* mask, int n) {
  unsigned m = 0;
  for (int i = 0; i < n && i < 32; i++)
    if (mask[i]) m |= 1u << i;
  if (m && k_thread_self() > 0) k_thread_affinity(k_thread_self(), m);
}

int sodos_big_thread(pthread_t* th, const void*, void* (*fn)(void*), void* arg) {
  pthread_attr_t a;
  pthread_attr_init(&a);
  pthread_attr_setstacksize(&a, 2u << 20);
  return pthread_create(th, &a, fn, arg);
}
