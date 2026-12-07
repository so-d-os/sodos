/* C++ que o PowerEditor (Notepad++) e o <locale>/<filesystem> da libc++
 * pediram: especializacao explicita de funcao-template (template <> R f<T>()),
 * static local iniciado na primeira passada (valor calculado, referencia,
 * objeto com construtor), lambda generica ([](auto x)), retorno auto de
 * metodo-template usado antes do fim do arquivo, valor padrao de parametro
 * que cita os parametros do template (const A& a = A()), struct X final { }
 * e #pragma once com o mesmo arquivo por caminhos diferentes. */
#include <stdio.h>
#include "t_cpp9.h"
#include "./t_cpp9.h"
#include "../tests/t_cpp9.h"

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

/* ---- especializacao explicita de funcao ---- */
template <class T> T conv(const char* s);
template <> int conv<int>(const char* s) { return s[0] - '0'; }
template <> double conv<double>(const char* s) { return 2.5; }
template <class T> int nome(T) { return 1; }
template <> int nome<char>(char) { return 2; }
namespace ns {
template <class T> int tam() { return (int)sizeof(T); }
template <> int tam<void>() { return -1; }
}

/* ---- static local ---- */
static int calls;
static int f10() { return ++calls * 10; }
struct C9 {
  int v;
  C9(int a) : v(a) { calls += 100; }
};
static const int& ref7() {
  static int x = 7;
  return x;
}
static int g9() {
  static int a = f10();   /* uma vez so */
  static const int& r = ref7();
  static C9 c(5);
  static int k = 3;       /* constante: dado */
  k++;
  return a + r + c.v + k;
}

/* ---- lambda generica e retorno auto ---- */
template <class F> int aplica(F f, int x) { return f(x); }
struct P9 {
  double d;
};
struct Q9 {
  template <class T> auto dobro(T v) const { return v * 2; }
};

/* ---- valor padrao com parametro do template ---- */
template <class E> struct Aloc {
  int tag;
  Aloc() : tag(sizeof(E)) {}
};
template <class E, class A = Aloc<E> > int padrao(const A& a = A()) { return a.tag; }
struct S9 {
  template <class E, class A = Aloc<E> > int padrao(const A& a = A()) const { return a.tag + 100; }
};

/* ---- struct final ---- */
struct F9 final {
  int x = 4;
  int y{5};
};

int main() {
  CHECK(4, conv<int>("4"));
  CHECK(1, conv<double>("x") == 2.5);
  CHECK(1, nome(3));
  CHECK(2, nome('a'));
  CHECK(8, ns::tam<long long>());
  CHECK(-1, ns::tam<void>());

  CHECK(10 + 7 + 5 + 4, g9());
  CHECK(10 + 7 + 5 + 5, g9());
  CHECK(101, calls);

  int base = 100;
  auto dobro = [](auto v) { return v * 2; };
  CHECK(42, dobro(21));
  CHECK(1, dobro(1.5) == 3.0);
  auto soma = [base](const auto& a, auto b) { return base + a + b; };
  CHECK(103, soma(1, 2));
  CHECK(105, aplica([&](auto x) { return x + base; }, 5));
  P9 p{2.5};
  auto campo = [](const auto& o) { return o.d; };
  CHECK(1, campo(p) == 2.5);
  Q9 q;
  CHECK(1, q.dobro(1.5) == 3.0);

  CHECK(2, padrao<short>());
  S9 s9;
  CHECK(108, s9.padrao<double>());

  F9 f;
  CHECK(9, f.x + f.y);
  CHECK(3, once9());

  if (fails) {
    printf("%d de %d falharam\n", fails, count);
    return 1;
  }
  printf("ok %d\n", count);
  return 0;
}
