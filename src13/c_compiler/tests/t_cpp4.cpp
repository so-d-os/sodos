/* C++: construtores herdados e delegantes, pacotes na lista do construtor,
 * parametro-template em especializacao, deducao de pacotes dentro de X<Ts...>,
 * friend com corpo, operadores que sao templates, if/switch com inicio,
 * Classe::Enum::valor, T (&a)[N], conversao por operator Classe(). */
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

template <class T> T&& fw(T& t) { return static_cast<T&&>(t); }

/* ---- using Base::Base; ---- */
struct B1 {
  int a, b;
  B1() : a(0), b(0) {}
  B1(int x) : a(x), b(1) {}
  B1(int x, int y) : a(x), b(y) {}
};
struct D1 : B1 {
  typedef B1 base;
  int k = 5;
  using base::base;
  int s() const { return a + b + k; }
};
template <class T> struct TB { T v; TB(T x) : v(x) {} };
template <class T> struct TD : TB<T> { using TB<T>::TB; };

/* ---- construtor delegante ---- */
struct Dg {
  int a, b;
  Dg(int x, int y) : a(x), b(y) {}
  Dg(int x) : Dg(x, x * 2) { a++; }
  Dg() : Dg(7) {}
};

/* ---- pacote na lista do construtor (argumentos e bases) ---- */
static int soma() { return 0; }
static int soma(int x) { return x; }
static int soma(int x, int y) { return x + y; }
struct Pk {
  int s;
  template <class... A> Pk(int k, A&&... a) : s(k + soma(fw<A>(a)...)) {}
};
template <int I, class T> struct Folha {
  T v;
  Folha() : v() {}
  Folha(T x) : v(x) {}
};
template <int... I> struct Ind {};
template <class Is, class... T> struct Impl;
template <int... I, class... T> struct Impl<Ind<I...>, T...> : Folha<I, T>... {
  template <class... U> Impl(U&&... u) : Folha<I, T>(fw<U>(u))... {}
};

/* ---- parametro que e template num padrao de especializacao ---- */
template <class... T> struct Lista { enum { n = sizeof...(T) }; };
template <class A, class B> struct Par2 { A a; B b; };
template <class T> struct Conta;
template <template <class...> class F, class... Ts> struct Conta<F<Ts...>> {
  enum { n = sizeof...(Ts) };
  typedef Lista<Ts...> lista;
};
template <class T> struct Troca;
template <template <class...> class F, class A, class B> struct Troca<F<A, B>> { typedef F<B, A> tipo; };

/* ---- pacotes tirados de X<Ts...>, valor tirado de X<N>, SFINAE no retorno ---- */
template <int N> struct K {};
template <class... A, class... B> int conta2(Lista<A...>, Lista<B...>) { return sizeof...(A) * 10 + sizeof...(B); }
template <int N> int qualk(K<N>) { return N; }
template <bool B, class T = void> struct se {};
template <class T> struct se<true, T> { typedef T type; };
template <class T> struct eh_int { static const bool value = false; };
template <> struct eh_int<int> { static const bool value = true; };
template <bool... P> struct todos { int x[4]; };
struct Sf {
  template <class... A> static auto t(Lista<A...>) -> todos<typename se<eh_int<A>::value, bool>::type{true}...>;
  static char t(...);
};

/* ---- friend com corpo; operadores que sao templates ---- */
struct Fr {
  int v;
  Fr(int x) : v(x) {}
  friend bool operator==(const Fr& a, const Fr& b) { return a.v == b.v; }
  friend int junta(const Fr& a, const Fr& b) { return a.v + b.v; }
};
template <class T> struct It {
  T* p;
  It(T* q) : p(q) {}
  friend bool operator==(const It& a, const It& b) { return a.p == b.p; }
  friend bool operator!=(const It& a, const It& b) { return a.p != b.p; }
};
template <class T> struct Cx { T v; Cx(T x) : v(x) {} };
template <class T> bool operator<(const Cx<T>& a, const Cx<T>& b) { return a.v < b.v; }
template <class T> bool operator<(const T* a, const Cx<T>& b) { return *a < b.v; }
template <class T> Cx<T> operator+(const Cx<T>& a, const Cx<T>& b) { return Cx<T>(a.v + b.v); }

/* ---- if/switch com inicio; Classe::Enum::valor; tipo da classe nos parametros ---- */
struct Sc {
  enum class Tr { nada, baixo };
  int f(Tr t, int k) const;
};
int Sc::f(Tr t, int k) const {
  if (int j = k * 2; j > 4) return j + (t == Tr::baixo ? 100 : 0);
  else return -j;
}
static int sw(int v) {
  switch (int w = v + 1; w) {
    case 2: return 20;
    default: return w;
  }
}

/* ---- T (&a)[N]; valor padrao que usa um nome da classe ---- */
template <class T, unsigned N> T* fim(T (&a)[N]) { return a + N; }
struct Vis {
  static const unsigned fimv = 99;
  unsigned corta(unsigned ini = 0, unsigned n = fimv) const { return ini + n; }
};

/* ---- conversao por operator Classe() ---- */
struct Vista { const char* p; Vista(const char* s) : p(s) {} };
struct Texto {
  const char* s;
  Texto(const char* x) : s(x) {}
  operator Vista() const { return Vista(s); }
};
static int tam(Vista v) { return (int)strlen(v.p); }

/* ---- rotulo seguido de declaracao; Ref(valor) ---- */
static int rot(int n) {
  int total = 0;
de_novo:
  int passo = n * 2;
  total += passo;
  if (--n > 0) goto de_novo;
  return total;
}
typedef int& RefInt;

int main(void) {
  {
    D1 d0;
    D1 d1(3);
    D1 d2(3, 4);
    TD<long> t(9);
    CHECK(5, d0.s());
    CHECK(9, d1.s());
    CHECK(12, d2.s());
    CHECK(9, t.v);
  }
  {
    Dg p;
    Dg q(3);
    CHECK(8, p.a);
    CHECK(14, p.b);
    CHECK(4, q.a);
    CHECK(6, q.b);
  }
  {
    Pk b0(1);
    Pk b1(1, 5);
    Pk b2(1, 5, 6);
    Impl<Ind<0, 1>, int, char> im(40, 'x');
    CHECK(1, b0.s);
    CHECK(6, b1.s);
    CHECK(12, b2.s);
    CHECK(40, (static_cast<Folha<0, int>&>(im).v));
    CHECK('x', (static_cast<Folha<1, char>&>(im).v));
  }
  {
    Troca<Par2<char, int> >::tipo p;
    p.a = 5;
    CHECK(3, ((int)Conta<Lista<int, char, long> >::n));
    CHECK(2, ((int)Conta<Par2<int, char> >::n));
    CHECK(2, ((int)Conta<Par2<int, char> >::lista::n));
    CHECK(4, sizeof(p.a));
  }
  {
    Lista<int, char> a;
    Lista<long> b;
    Lista<> c;
    Lista<int, int> ii;
    K<7> k;
    CHECK(21, conta2(a, b));
    CHECK(2, conta2(c, a));
    CHECK(7, qualk(k));
    CHECK(16, sizeof(Sf::t(ii)));
    CHECK(1, sizeof(Sf::t(a)));
  }
  {
    Fr a(3), b(3), c(4);
    int x, y;
    It<int> i(&x), j(&x), k(&y);
    Cx<int> m(2), n(5);
    int tres = 3;
    CHECK(1, a == b);
    CHECK(0, a == c);
    CHECK(7, junta(a, c));
    CHECK(1, i == j);
    CHECK(0, i == k);
    CHECK(1, i != k);
    CHECK(1, m < n);
    CHECK(0, n < m);
    CHECK(1, &tres < n);
    CHECK(7, (m + n).v);
  }
  {
    Sc s;
    CHECK(106, s.f(Sc::Tr::baixo, 3));
    CHECK(-2, s.f(Sc::Tr::nada, 1));
    CHECK(20, sw(1));
    CHECK(6, sw(5));
  }
  {
    int v[5] = {1, 2, 3, 4, 5};
    Vis vs;
    Texto t("abcd");
    int z = 5;
    CHECK(5, fim(v) - v);
    CHECK(99, vs.corta());
    CHECK(3, vs.corta(1, 2));
    CHECK(4, tam(t));
    CHECK(4, tam(Vista(t)));
    CHECK(12, rot(3));
    RefInt(z) = 8;
    CHECK(8, z);
  }
  if (fails) {
    printf("%d de %d falharam\n", fails, count);
    return 1;
  }
  printf("ok %d\n", count);
  return 0;
}
