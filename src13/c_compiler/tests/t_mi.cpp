/* C++: heranca multipla (sem virtual nas bases extras). */
#include <stdio.h>
#include <string.h>

static int fails;
static int count;
#define CHECK(expect, e) check_ll((long long)(expect), (long long)(e), #e, __LINE__)
static void check_ll(long long want, long long got, const char* what, int line) {
  count++;
  if (want != got) {
    printf("FALHOU linha %d: %s => %lld (esperava %lld)\n", line, what, got, want);
    fails++;
  }
}

static char reg[64];
static int nreg;
static void anota(char c) {
  reg[nreg++] = c;
  reg[nreg] = 0;
}

struct A {
  int a;
  A() : a(1) { anota('a'); }
  A(int v) : a(v) { anota('a'); }
  ~A() { anota('A'); }
  int pega_a() const { return a; }
  void poe_a(int v) { a = v; }
};
struct B {
  int b1;
  int b2;
  B() : b1(2), b2(3) { anota('b'); }
  B(int x, int y) : b1(x), b2(y) { anota('b'); }
  ~B() { anota('B'); }
  int soma_b() const { return b1 + b2; }
  void poe_b(int v) { b1 = v; }
};
struct Vazia {
  int nada() const { return 7; }
};
struct C : public A, public B, private Vazia {
  int c;
  C() : c(4) { anota('c'); }
  C(int x) : A(x), B(x + 1, x + 2), c(x + 3) { anota('c'); }
  ~C() { anota('C'); }
  int tudo() const { return a + b1 + b2 + c + nada(); }
};
struct D : C {
  int d;
  D() : C(10), d(99) {}
};

static int usa_a(A& x) { return x.a * 10; }
static int usa_b(B& x) { return x.b1 * 100 + x.b2; }
static int usa_pb(B* p) { return p->b2; }
static int usa_cb(const B& x) { return x.soma_b(); }

/* par comprimido: a base vazia nao ocupa espaco */
template <class T, int I>
struct Elem {
  T v;
  Elem() : v() {}
  Elem(T x) : v(x) {}
  T& get() { return v; }
};
template <class T1, class T2>
struct Dupla : private Elem<T1, 0>, private Elem<T2, 1> {
  Dupla(T1 a, T2 b) : Elem<T1, 0>(a), Elem<T2, 1>(b) {}
  T1& um() { return static_cast<Elem<T1, 0>&>(*this).get(); }
  T2& dois() { return static_cast<Elem<T2, 1>&>(*this).get(); }
};

int main(void) {
  nreg = 0;
  {
    C c;
    CHECK(0, strcmp(reg, "abc"));
    CHECK(1, c.a);
    CHECK(2, c.b1);
    CHECK(3, c.b2);
    CHECK(4, c.c);
    CHECK(1, c.pega_a());
    CHECK(5, c.soma_b());
    CHECK(17, c.tudo());
    c.poe_a(10);
    c.poe_b(20);
    CHECK(10, c.a);
    CHECK(20, c.b1);
    CHECK(3, c.b2);
    CHECK(100, usa_a(c));
    CHECK(2003, usa_b(c));
    CHECK(3, usa_pb(&c));
    CHECK(23, usa_cb(c));
    CHECK(16, sizeof(C));
    {
      B* pb = static_cast<B*>(&c);
      A* pa = static_cast<A*>(&c);
      CHECK(20, pb->b1);
      CHECK(10, pa->a);
      CHECK(1, (char*)pb != (char*)&c);
      CHECK(1, (char*)pa == (char*)&c);
    }
  }
  CHECK(0, strcmp(reg, "abcCBA"));
  nreg = 0;
  {
    C c(5);
    D d;
    CHECK(5, c.a);
    CHECK(6, c.b1);
    CHECK(7, c.b2);
    CHECK(8, c.c);
    CHECK(10, d.a);
    CHECK(11, d.b1);
    CHECK(99, d.d);
    CHECK(1112, usa_b(d));
    {
      C copia = c;
      CHECK(6, copia.b1);
      CHECK(8, copia.c);
    }
  }
  {
    Dupla<int, char> p(42, 'z');
    CHECK(42, p.um());
    CHECK('z', p.dois());
    p.um() = 7;
    CHECK(7, p.um());
    CHECK(8, sizeof(p));
  }
  if (fails) {
    printf("%d de %d falharam\n", fails, count);
    return 1;
  }
  printf("ok %d\n", count);
  return 0;
}
