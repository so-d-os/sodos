/* t_basic.c - teste do cc -m64 (gen64.c): cada CHECK compara com o valor
 * esperado; o gcc compila o mesmo arquivo para conferir o teste em si.
 * Roda no Linux (ligado pelo gcc) e no SODOS (ligado pelo link64). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

static int fails, checks;
#define CHECK(expr, want)                                                        \
  do {                                                                           \
    long long _g = (long long)(expr), _w = (long long)(want);                    \
    checks++;                                                                    \
    if (_g != _w) {                                                              \
      fails++;                                                                   \
      printf("FALHOU linha %d: %s = %lld, esperado %lld\n", __LINE__, #expr, _g, _w); \
    }                                                                            \
  } while (0)

/* ---- inteiros e conversoes ---- */
static int add(int a, int b) { return a + b; }
static long mul_l(long a, long b) { return a * b; }
static unsigned char uc(int x) { return (unsigned char)x; }
static signed char sc(int x) { return (signed char)x; }
static short sh(int x) { return (short)x; }

/* ---- muitos argumentos (7o em diante na pilha) ---- */
static long many(long a, int b, short c, char d, long e, int f, long g, int h, long i) {
  return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8 + i * 9;
}

/* ---- float/double ---- */
static double dsum(double a, float b, int c, double d) { return a + b + c + d; }
static float fhalf(float x) { return x / 2; }
static double many_d(double a, double b, double c, double d, double e, double f, double g,
                     double h, double i, double j) {
  return a + b + c + d + e + f + g + h + i * 2 + j * 3;
}

/* ---- structs por valor ---- */
struct P2 { int x, y; };                     /* 8: 1 INTEGER */
struct P3 { long a; int b; };                /* 16: 2 INTEGER */
struct F2 { double x, y; };                  /* 16: 2 SSE */
struct M { double d; long l; };              /* 16: SSE + INTEGER */
struct Big { long a, b, c, d; };             /* 32: memoria */
struct C3 { char a, b, c; };                 /* 3 bytes */

static struct P2 mk_p2(int x, int y) { struct P2 p; p.x = x; p.y = y; return p; }
static int sum_p2(struct P2 p) { return p.x * 10 + p.y; }
static struct P3 mk_p3(long a, int b) { struct P3 p; p.a = a; p.b = b; return p; }
static long sum_p3(struct P3 p) { return p.a + p.b; }
static struct F2 mk_f2(double x, double y) { struct F2 f; f.x = x; f.y = y; return f; }
static double sum_f2(struct F2 f) { return f.x - f.y; }
static struct M mk_m(double d, long l) { struct M m; m.d = d; m.l = l; return m; }
static double sum_m(struct M m) { return m.d + m.l; }
static struct Big mk_big(long a) { struct Big b; b.a = a; b.b = a + 1; b.c = a + 2; b.d = a + 3; return b; }
static long sum_big(struct Big b) { return b.a + b.b * 10 + b.c * 100 + b.d * 1000; }
static struct C3 mk_c3(void) { struct C3 c; c.a = 1; c.b = 2; c.c = 3; return c; }
static int sum_c3(struct C3 c) { return c.a * 100 + c.b * 10 + c.c; }
/* struct na pilha porque acabaram os registradores */
static long tail_p3(long a, long b, long c, long d, long e, struct P3 p) { return a + b + c + d + e + p.a + p.b; }

/* ---- variadicas ---- */
static long vsum(int n, ...) {
  va_list ap;
  long s = 0;
  int i;
  va_start(ap, n);
  for (i = 0; i < n; i++) s += va_arg(ap, long);
  va_end(ap);
  return s;
}
static double vdsum(int n, ...) {
  va_list ap;
  double s = 0;
  int i;
  va_start(ap, n);
  for (i = 0; i < n; i++) s += va_arg(ap, double);
  va_end(ap);
  return s;
}
static int my_snprintf(char* buf, int n, const char* fmt, ...) {
  va_list ap;
  int r;
  va_start(ap, fmt);
  r = vsnprintf(buf, (size_t)n, fmt, ap);
  va_end(ap);
  return r;
}

/* ---- ponteiros, arrays, globais ---- */
static int garr[5] = {10, 20, 30, 40, 50};
static int* gptr = &garr[2];
static const char* names[] = {"zero", "um", "dois"};
struct S { char c; long l; short s; int* p; };
static struct S gs = {'x', 123456789012L, -5, &garr[4]};
long glong = -1;
unsigned long gulong;

static int cmp_int(const void* a, const void* b) { return *(const int*)a - *(const int*)b; }

static int fib(int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }

int main(void) {
  char buf[64];
  int i;
  long l;
  unsigned u;
  int arr[6] = {5, 3, 9, 1, 7, 2};
  int* p;
  long long ll;

  CHECK(add(2, 3), 5);
  CHECK(mul_l(100000, 100000), 10000000000L);
  CHECK(uc(300), 44);
  CHECK(sc(200), -56);
  CHECK(sh(70000), 4464);
  CHECK(-7 / 2, -3);
  CHECK(-7 % 2, -1);
  CHECK(7u / 2u, 3);
  CHECK((unsigned)-1 / 2u, 2147483647);
  CHECK((-1L) >> 60, -1);
  CHECK((unsigned long)-1 >> 60, 15);
  CHECK(1L << 40, 1099511627776L);
  CHECK(sizeof(long), 8);
  CHECK(sizeof(void*), 8);
  CHECK(sizeof(int), 4);
  CHECK(sizeof(struct S), 32);
  l = -5;
  u = (unsigned)l;
  CHECK(u, 4294967291u);
  i = -1;
  l = i;
  CHECK(l, -1);
  u = 0xFFFFFFFFu;
  l = u;
  CHECK(l, 4294967295L);
  ll = 0x123456789LL;
  CHECK((int)ll, 0x23456789);
  CHECK(i < 0u, 0);           /* -1 vira unsigned */
  CHECK((long)i < 0L, 1);
  CHECK(many(1, 2, 3, 4, 5, 6, 7, 8, 9), 1 + 4 + 9 + 16 + 25 + 36 + 49 + 64 + 81);

  CHECK(dsum(1.5, 2.5f, 3, 4.25) * 100, 1125);
  CHECK(fhalf(5.0f) * 10, 25);
  CHECK(many_d(1, 2, 3, 4, 5, 6, 7, 8, 9, 10), 36 + 18 + 30);
  CHECK((int)3.99, 3);
  CHECK((int)-3.99, -3);
  CHECK((unsigned long)1e19 / 1000000000000L, 10000000);
  CHECK((double)(unsigned long)-1 > 1e19, 1);
  CHECK(0.1 + 0.2 == 0.3, 0);
  CHECK(1.0 / 4 == 0.25, 1);
  CHECK(2.0f < 3.0f, 1);
  CHECK(-2.0 >= -2.0, 1);

  CHECK(sum_p2(mk_p2(3, 4)), 34);
  CHECK(sum_p3(mk_p3(1000000000000L, 7)), 1000000000007L);
  CHECK(sum_f2(mk_f2(5.5, 1.25)) * 100, 425);
  CHECK(sum_m(mk_m(0.5, 41)) * 10, 415);
  CHECK(sum_big(mk_big(1)), 1 + 20 + 300 + 4000);
  CHECK(sum_c3(mk_c3()), 123);
  CHECK(tail_p3(1, 2, 3, 4, 5, mk_p3(100, 6)), 121);
  {
    struct P3 a = mk_p3(9, 9), b;
    b = a;
    b.b = 1;
    CHECK(a.b + b.b + b.a, 19);
  }

  CHECK(vsum(4, 1L, 2L, 3L, 4000000000000L), 4000000000006L);
  CHECK(vsum(8, 1L, 2L, 3L, 4L, 5L, 6L, 7L, 8L), 36);
  CHECK(vdsum(3, 0.5, 1.5, 2.0) * 10, 40);
  CHECK(vdsum(10, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0), 10);
  my_snprintf(buf, sizeof buf, "%d-%s-%ld-%.2f", 42, "ok", 1234567890123L, 2.5);
  CHECK(strcmp(buf, "42-ok-1234567890123-2.50"), 0);

  CHECK(*gptr, 30);
  CHECK(gptr[1], 40);
  CHECK(gptr - garr, 2);
  CHECK(strcmp(names[2], "dois"), 0);
  CHECK(gs.c, 'x');
  CHECK(gs.l, 123456789012L);
  CHECK(gs.s, -5);
  CHECK(*gs.p, 50);
  CHECK(glong, -1);
  gulong = ~0UL;
  CHECK(gulong == 18446744073709551615UL, 1);
  p = arr;
  qsort(arr, 6, sizeof(int), cmp_int);
  CHECK(arr[0] * 100000 + arr[1] * 10000 + arr[2] * 1000 + arr[3] * 100 + arr[4] * 10 + arr[5], 123579);
  CHECK(p[-0] + *(p + 5), 10);
  {
    char* s = (char*)malloc(100);
    strcpy(s, "abc");
    strcat(s, "def");
    CHECK(strlen(s), 6);
    free(s);
  }
  CHECK(fib(20), 6765);
  {
    int (*fp)(int, int) = add;
    CHECK(fp(40, 2), 42);
  }
  switch (glong) {
    case -1: i = 1; break;
    case 5: i = 2; break;
    default: i = 3;
  }
  CHECK(i, 1);
  switch (fib(5)) {
    case 4: i = 4; break;
    case 5: i = 5; break;
  }
  CHECK(i, 5);

  printf("%s: %d checks, %d falhas\n", fails ? "FALHOU" : "OK", checks, fails);
  return fails != 0;
}
