/* t_opt.c - casos de borda das otimizacoes do gen64 (fase 1): operando
 * direto, comparacao ligada ao salto, shift no lugar de mul/div e o
 * peephole. O gcc compila o mesmo arquivo para conferir os valores. */
#include <stdio.h>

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

struct pt { char c; short s; int i; long l; unsigned u; struct { int a, b; } in; };
static struct pt gp = {1, -2, 3, -4, 5u, {6, 7}};
static long gl = -5;
static unsigned long gul = 0xFFFFFFFF00000000UL;
static int garr[8] = {1, 2, 3, 4, 5, 6, 7, 8};

static int sdiv(int x, int d) { return x / d; }
static int f_cmp(int a, int b) { return (a < b) + 2 * (a <= b) + 4 * (a == b) + 8 * (a != b); }
static int calls;
static int bump(int v) { calls++; return v; }

int main(void) {
  int i, n, s;
  long l;
  unsigned u;
  unsigned long ul;
  char c = -3;
  short sh = -300;
  unsigned char uc = 250;
  struct pt lp = gp;
  int* p = garr;
  int* nulo = 0;

  /* divisao/resto/mul por potencia de 2, com sinal e sem */
  for (i = -9; i <= 9; i++) {
    CHECK(i / 4, sdiv(i, 4));
    CHECK(i / 2, sdiv(i, 2));
    CHECK(i % 4, i - sdiv(i, 4) * 4);
    CHECK(i * 8, i << 3);
  }
  CHECK(-7 / 8, 0);
  CHECK((-2147483647 - 1) / 2, -1073741824);
  l = -9;
  CHECK(l / 4, -2);
  CHECK(l / 1024, 0);
  CHECK(l * 16, -144);
  u = 4000000000u;
  CHECK(u / 16, 250000000);
  CHECK(u % 16, 0);
  CHECK((u + 7) % 8, 7);
  ul = 0xFFFFFFFFFFFFFFFFUL;
  CHECK(ul / 0x100000000UL, 0xFFFFFFFFUL);
  CHECK(ul % 0x100000000UL, 0xFFFFFFFFUL);
  CHECK(ul >> 60, 15);
  CHECK((long)ul >> 60, -1);
  i = -1;
  CHECK((unsigned)i >> 28, 15);
  CHECK(i >> 28, -1);
  CHECK(i / -2147483647, 0);
  CHECK(7 / (-2147483647 - 1), 0);

  /* constante que nao cabe em 32 bits: vai para registrador */
  l = 3;
  CHECK(l * 0x100000001L, 0x300000003L);
  ul = 2;
  CHECK(ul * 0xFFFFFFFF00UL, 0x1FFFFFFFE00UL);
  CHECK(ul + 0x123456789UL, 0x12345678BUL);
  CHECK(ul & 0xF00000000UL, 0);

  /* comparacoes com constantes e variaveis, com e sem sinal */
  CHECK(f_cmp(1, 2), 1 + 2 + 8);
  CHECK(f_cmp(2, 2), 2 + 4);
  CHECK(f_cmp(3, 2), 8);
  u = 3000000000u;
  CHECK(u > 2000000000u, 1);
  CHECK(u > 2000000000, 1);   /* int -> unsigned */
  CHECK((int)u < 0, 1);
  CHECK(gl < 0, 1);
  CHECK(gl < -4, 1);
  CHECK(gl <= -5, 1);
  CHECK(gl > 5000000000L, 0);
  CHECK(gul > 0xFFFFFFFE00000000UL, 1);
  CHECK(gul == 0xFFFFFFFF00000000UL, 1);
  CHECK(gul != 0, 1);
  CHECK(c < 0, 1);
  CHECK(uc > 200, 1);
  CHECK(sh == -300, 1);
  CHECK(nulo == 0, 1);
  CHECK(p != 0, 1);
  CHECK(!(gl < 0), 0);
  CHECK(!(gl > 0), 1);

  /* && || ! em if, while, ?: e como valor, com curto-circuito */
  calls = 0;
  s = 0;
  if (bump(0) && bump(1)) s = 1;
  CHECK(s, 0);
  CHECK(calls, 1);
  if (bump(1) || bump(0)) s = 2;
  CHECK(s, 2);
  CHECK(calls, 2);
  if (!(bump(1) && bump(0)) && (gl < 0 || bump(9))) s = 3;
  CHECK(s, 3);
  CHECK(calls, 4);
  CHECK((gl < 0 && gp.i == 3) ? 10 : 20, 10);
  CHECK((gl > 0 || gp.i != 3) ? 10 : 20, 20);
  CHECK(gl < 0 && gp.i == 3, 1);
  CHECK(gl > 0 || gp.i == 4, 0);
  n = 0;
  i = 0;
  while (i < 10 && !(i == 7)) {
    n += i;
    i++;
  }
  CHECK(n, 21);
  n = 0;
  i = 10;
  do {
    n++;
  } while (--i > 0 && i != 3);
  CHECK(n, 7);
  for (i = 0, n = 0; !(i >= 5) || i == 6; i++) n++;
  CHECK(n, 5);

  /* campos de struct local e global, direto */
  CHECK(lp.c + lp.s + lp.i + lp.l + (long)lp.u + lp.in.a + lp.in.b, 16);
  lp.in.b = 70;
  lp.s = -20000;
  lp.c = 'z';
  CHECK(lp.in.b, 70);
  CHECK(lp.s, -20000);
  CHECK(lp.c, 'z');
  gp.in.a += 10;
  gp.l *= 3;
  CHECK(gp.in.a, 16);
  CHECK(gp.l, -12);
  CHECK(gp.in.b, 7);

  /* gravar e reler a mesma variavel (peephole) */
  c = 200;          /* char com sinal: -56 */
  CHECK(c, -56);
  uc = 300;         /* 44 */
  CHECK(uc, 44);
  sh = 40000;       /* -25536 */
  CHECK(sh, -25536);
  i = 5;
  l = i;            /* int -> long com sinal */
  i = -5;
  l = i;
  CHECK(l, -5);
  u = 0xFFFFFFFFu;
  l = u;
  CHECK(l, 4294967295L);
  i = 1;
  i = i + i * 2 - 1;
  CHECK(i, 2);
  s = garr[3] + garr[i] * 4 - p[7];
  CHECK(s, 4 + 12 - 8);
  CHECK(garr[i + 1] == 4 && garr[0] < garr[7], 1);

  printf("%s: %d checks, %d falhas\n", fails ? "FALHOU" : "OK", checks, fails);
  return fails != 0;
}
