/* bench.c - medida grosseira do codigo do cc -m64: lacos de inteiros,
 * ponteiros, structs e chamadas, como o kernel faz. Imprime um checksum
 * (tem que ser o mesmo em qualquer compilador) e o tempo de cada parte. */
#include <stdio.h>
#include <string.h>
#include <time.h>

static double agora(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec + t.tv_nsec / 1e9;
}

#define N 2000000
static unsigned char crivo[N];
static unsigned int px[640 * 480];

struct item { int chave; int valor; struct item* prox; };
static struct item itens[4096];

static int primos(void) {
  int i, j, n = 0;
  memset(crivo, 0, sizeof crivo);
  for (i = 2; i < N; i++) {
    if (crivo[i]) continue;
    n++;
    for (j = i + i; j < N; j += i) crivo[j] = 1;
  }
  return n;
}

/* como o visual.c: preencher e misturar pixels */
static unsigned int pixels(void) {
  int x, y, k;
  unsigned int s = 0;
  for (k = 0; k < 20; k++) {
    for (y = 0; y < 480; y++) {
      unsigned int* lin = px + y * 640;
      for (x = 0; x < 640; x++) {
        unsigned int c = (unsigned int)(x * 3 + y * 5 + k);
        unsigned int a = lin[x];
        lin[x] = ((a & 0xFEFEFE) >> 1) + ((c & 0xFEFEFE) >> 1);
      }
    }
  }
  for (k = 0; k < 640 * 480; k++) s = s * 31 + px[k];
  return s;
}

static unsigned int hash(const char* s) {
  unsigned int h = 2166136261u;
  while (*s) h = (h ^ (unsigned char)*s++) * 16777619u;
  return h;
}

static int lista(void) {
  int i, r, soma = 0;
  for (i = 0; i < 4096; i++) {
    itens[i].chave = (i * 2654435761u) % 10007;
    itens[i].valor = i;
    itens[i].prox = i + 1 < 4096 ? &itens[i + 1] : 0;
  }
  for (r = 0; r < 3000; r++) {
    struct item* p;
    for (p = itens; p; p = p->prox)
      if (p->chave % 7 == r % 7) soma += p->valor;
  }
  return soma;
}

static unsigned int textos(void) {
  char buf[64];
  unsigned int s = 0;
  int i;
  for (i = 0; i < 300000; i++) {
    sprintf(buf, "item%d", i % 1000);
    s += hash(buf);
  }
  return s;
}

int main(void) {
  double t0, t1, t2, t3, t4;
  unsigned int ck;
  int a, d;
  unsigned int b, c;
  t0 = agora();
  a = primos();
  t1 = agora();
  b = pixels();
  t2 = agora();
  d = lista();
  t3 = agora();
  c = textos();
  t4 = agora();
  ck = (unsigned int)a ^ b ^ (unsigned int)d ^ c;
  printf("checksum %08x\n", ck);
  printf("primos %.3f  pixels %.3f  lista %.3f  textos %.3f  total %.3f s\n", t1 - t0, t2 - t1,
         t3 - t2, t4 - t3, t4 - t0);
  return 0;
}
