// t_vf.cpp - TVF.EXE ARQUIVO [MB]: confere o sodos_vf (crc de faixas, leitura
// desalinhada, linhas sob demanda) e mede a velocidade de leitura.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include "sodos_vf.h"
extern "C" unsigned k_ms(void);

static unsigned crc(const unsigned char* p, size_t n) {
  unsigned c = ~0u;
  while (n--) {
    c ^= *p++;
    for (int b = 0; b < 8; b++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
  }
  return ~c;
}

int main(int argc, char** argv) {
  if (argc < 2) return 1;
  sodos_vf* f = sodos_vf_open(argv[1]);
  if (!f) { printf("TVF: %s\n", sodos_vf_error()); return 1; }
  printf("tamanho %llu\n", (unsigned long long)sodos_vf_size(f));
  std::vector<unsigned char> a(3 << 20), b(3 << 20);
  uint64_t sz = sodos_vf_size(f), st = 12345;
  int bad = 0;
  char* base = (char*)sodos_lazy_map(f);
  for (int i = 0; i < 60; i++) {
    st = st * 6364136223846793005ull + 1442695040888963407ull;
    size_t n = 1 + (size_t)((st >> 40) % 200000);
    uint64_t o = (st >> 20) % (sz - n);
    if (sodos_vf_read(f, a.data(), n, o)) { printf("erro: %s\n", sodos_vf_error()); return 1; }
    // a mesma faixa em dois pedacos, pelo mapa sob demanda e pelo cache
    size_t k = n / 3;
    memcpy(b.data(), sodos_lazy_row(base + o, k), k);
    memcpy(b.data() + k, sodos_lazy_row(base + o + k, n - k), n - k);
    if (memcmp(a.data(), b.data(), n)) bad++;
    if (sodos_vf_read_cached(f, b.data(), n, o) || memcmp(a.data(), b.data(), n)) bad++;
  }
  printf("faixas diferentes: %d (espera 0); e mapa: %d\n", bad, sodos_is_lazy(base));
  for (uint64_t o : {(uint64_t)0, (uint64_t)123457, sz - 100003}) {
    sodos_vf_read(f, a.data(), 100003, o);
    printf("crc %llu 100003 = %08x\n", (unsigned long long)o, crc(a.data(), 100003));
  }
  int mb = argc > 2 ? atoi(argv[2]) : 0;
  unsigned t0 = k_ms();
  for (int i = 0; i < mb; i++)
    if (sodos_vf_read(f, a.data(), 1 << 20, ((uint64_t)i << 20) % (sz - (1 << 20)))) { printf("erro: %s\n", sodos_vf_error()); return 1; }
  if (mb) printf("%d MB em %u ms\n", mb, k_ms() - t0);
  return bad != 0;
}
