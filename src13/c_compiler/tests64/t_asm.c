/* t_asm.c - asm inline (GNU C, AT&T) no cc -m64: so instrucoes de modo
 * usuario, para rodar no Linux tambem; o gcc compila o mesmo para conferir. */
#include <stdio.h>
#include <string.h>

static int fails, checks;
#define CHECK(expr, want)                                                          \
  do {                                                                             \
    long long _g = (long long)(expr), _w = (long long)(want);                      \
    checks++;                                                                      \
    if (_g != _w) {                                                                \
      fails++;                                                                     \
      printf("FALHOU linha %d: %s = %lld, esperado %lld\n", __LINE__, #expr, _g, _w); \
    }                                                                              \
  } while (0)

static unsigned long long rdtsc(void) {
  unsigned int lo, hi;
  __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
  return ((unsigned long long)hi << 32) | lo;
}

static void cpuid(unsigned leaf, unsigned* a, unsigned* b, unsigned* c, unsigned* d) {
  __asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(0));
}

static unsigned long flags(void) {
  unsigned long f;
  __asm__ volatile("pushfq; popq %0" : "=r"(f));
  return f;
}

static long add3(long a, long b) {
  __asm__("addq %2, %0\n\taddq $3, %0" : "=r"(a) : "0"(a), "r"(b));
  return a;
}

static int inc_plus(int x) {
  __asm__("incl %0" : "+r"(x));
  return x;
}

static unsigned char low_byte(unsigned v) {
  unsigned char r;
  __asm__("movb %b1, %0" : "=q"(r) : "q"(v));
  return r;
}

static long g_mem = 40;
static void add_mem(long v) { __asm__ volatile("addq %1, %0" : "+m"(g_mem) : "r"(v)); }

static int imm_shift(int x) {
  __asm__("shll %1, %0" : "+r"(x) : "i"(3));
  return x;
}

static void copy_rep(void* d, const void* s, unsigned long n) {
  __asm__ volatile("cld; rep movsb" : "+D"(d), "+S"(s), "+c"(n) : : "memory");
}

static long xchg_mem(long* p, long v) {
  __asm__ volatile("xchgq %0, %1" : "+r"(v), "+m"(*p) : : "memory");
  return v;
}

static unsigned long long sum_rbx(unsigned long long x) {
  /* usa rbx (callee-saved): o cc tem que preservar */
  unsigned long long r;
  __asm__ volatile("movq %1, %%rbx\n\taddq %%rbx, %%rbx\n\tmovq %%rbx, %0" : "=r"(r) : "r"(x) : "rbx");
  return r;
}

static int named(int a, int b) {
  int r;
  __asm__("movl %[x], %[out]\n\tsubl %[y], %[out]" : [out] "=&r"(r) : [x] "r"(a), [y] "r"(b));
  return r;
}

static unsigned short hiword(unsigned v) {
  unsigned short r;
  __asm__("movl %1, %k0\n\tshrl $16, %k0" : "=r"(r) : "r"(v));
  return r;
}

int main(void) {
  unsigned a, b, c, d;
  unsigned long long t1, t2;
  char src[32] = "copiado pelo rep movsb", dst[32];
  long cell = 7;
  t1 = rdtsc();
  t2 = rdtsc();
  CHECK(t2 >= t1, 1);
  cpuid(0, &a, &b, &c, &d);
  CHECK(a > 0, 1);
  CHECK(b != 0, 1); /* "Genu"/"Auth"... */
  CHECK((flags() >> 1) & 1, 1); /* bit 1 do RFLAGS e sempre 1 */
  CHECK(add3(10, 20), 33);
  CHECK(inc_plus(41), 42);
  CHECK(low_byte(0x12345678), 0x78);
  add_mem(2);
  CHECK(g_mem, 42);
  CHECK(imm_shift(5), 40);
  memset(dst, 0, sizeof dst);
  copy_rep(dst, src, strlen(src) + 1);
  CHECK(strcmp(dst, src), 0);
  CHECK(xchg_mem(&cell, 99), 7);
  CHECK(cell, 99);
  CHECK(sum_rbx(21), 42);
  CHECK(named(50, 8), 42);
  CHECK(hiword(0xABCD1234), 0xABCD);
  __asm__ volatile("" ::: "memory");
  __asm__ volatile("pause");
  printf("%s: %d checks, %d falhas\n", fails ? "FALHOU" : "OK", checks, fails);
  return fails != 0;
}
