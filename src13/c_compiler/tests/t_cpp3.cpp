/* C++: pacotes de parametros de funcao, metodos-template chamados num objeto,
 * templates de variavel, inicializacao com chaves, constexpr em metodo,
 * classes de dentro de instancias diferentes, try/catch provisorio. */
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

/* ---- pacotes de parametros de funcao ---- */
template <class... A> int quantos(A... a) { return sizeof...(a) * 10 + sizeof...(A); }
static int soma3(int a, int b, int c) { return a + b + c; }
template <class... A> int repassa(A... a) { return soma3(a...); }
template <class T> T&& passa(T& t) { return static_cast<T&&>(t); }
template <class... A> int repassa2(A&&... a) { return soma3(passa<A>(a)...); }

/* ---- metodo-template chamado num objeto; o metodo comum concorre ---- */
struct Base {
  int k;
  Base() : k(1) {}
  template <class T> int dobro(T x) { return (int)x * 2 + k; }
};
struct Vet : Base {
  int n;
  Vet() : n(0) {}
  void poe(int c, int v) { n += c * v; }
  template <class It> void poe(It a, It b) {
    for (; a != b; ++a) n += *a;
  }
  template <class T> T como() const { return (T)n; }
  template <int K> int mais() const { return n + K; }
  int interno() { return dobro(3) + mais<1>(); }   /* sem this-> */
};

/* ---- template de variavel ---- */
template <class T> struct e_ptr { static const bool value = false; };
template <class T> struct e_ptr<T*> { static const bool value = true; };
template <class T> constexpr bool e_ptr_v = e_ptr<T>::value;
template <class T, class U> constexpr unsigned tam_v = sizeof(T) + sizeof(U);
template <bool B, class T = void> struct se {};
template <class T> struct se<true, T> { typedef T type; };
template <class T> typename se<e_ptr_v<T>, int>::type qual(T) { return 1; }
template <class T> typename se<!e_ptr_v<T>, int>::type qual(T) { return 2; }
template <class T> struct Vazio { explicit Vazio() = default; };
template <class T> constexpr Vazio<T> vazio_v{};
template <class T> static int pega(Vazio<T>) { return (int)sizeof(T); }

/* ---- chaves chamando o construtor ---- */
struct P {
  int a, b;
  P() : a(1), b(2) {}
  P(int x, int y) : a(x), b(y) {}
  struct Marca { explicit Marca() = default; };
  P(Marca, int k) : a(k), b(k) {}
  int s() const { return a + b; }
};
P g1{7, 8};
P g2{};
P g3{P::Marca{}, 5};
template <class T> struct Caixa {
  T v;
  Caixa() : v() {}
  Caixa(T x) : v(x) {}
};
struct Q {
  int a;
  P p;
  int z[2];
  Q() : a{4}, p{1, 1}, z{} {}
  template <class T> Q(T t) : a{(int)t}, p{}, z{} { a++; }
};

/* ---- metodo constexpr nao e static ---- */
template <class C> struct Visao {
  typedef const C& ref;
  constexpr Visao(const C* s, unsigned n) : dados(s), tam(n) {}
  constexpr unsigned size() const noexcept { return tam; }
  constexpr ref operator[](unsigned i) const noexcept { return ((void)0), dados[i]; }
  constexpr ref front() const noexcept { return ((void)0), dados[0]; }
private:
  const C* dados;
  unsigned tam;
};
static int usa_visao(Visao<char> a) { return a[1] + a.front() + (int)a.size(); }

/* ---- a classe de dentro de cada instancia e outra ---- */
template <class C> struct Guarda {
  struct Rep { C v[4]; };
  Rep r;
  Rep& rep() { return r; }
  C* dois() { return &rep().v[2]; }
};

/* ---- destrutor chamado pelo nome, new com chaves, new[] zerado ---- */
static int mortos;
struct Morre { int v; Morre(int x) : v(x) {} ~Morre() { mortos += v; } };
template <class T> static void destroi(T* p) { p->~T(); }

/* ---- = default fora da classe, try/catch sem excecao ---- */
struct D { int v; D(); ~D(); };
D::D() = default;
D::~D() = default;
static int tenta(int x) {
  try {
    if (x < 0) throw 5;
    return x * 2;
  } catch (int e) {
    return -1;
  } catch (...) {
    return -2;
  }
}

/* ---- T& nao aceita objeto convertido; nullptr_t so aceita nullptr ---- */
struct Num { int v; Num(int x) : v(x) {} };
static int troca(Num& a, Num& b) { return 1; }
static int troca(int& a, int& b) { return 2; }
typedef decltype(nullptr) nulo_t;
static int qualp(nulo_t) { return 1; }
static int qualp(char* p) { return 2; }

/* ---- o tipo de retorno no fim enxerga os parametros ---- */
struct Tem { int f() { return 3; } };
template <class T> auto chama(T& t) -> decltype(t.f()) { return t.f(); }

int main(void) {
  CHECK(0, quantos());
  CHECK(33, quantos(1, 'a', 2.5));
  CHECK(6, repassa(1, 2, 3));
  CHECK(9, repassa2(2, 3, 4));
  {
    int a[3] = {1, 2, 3};
    Vet v;
    Vet* p = &v;
    v.poe(2, 5);
    v.poe(a, a + 3);
    p->poe(a, a + 1);
    CHECK(17, v.n);
    CHECK(17, v.como<char>());
    CHECK(27, p->mais<10>());
    CHECK(9, v.dobro(4L));
    CHECK(25, v.interno());
  }
  {
    int x = 0;
    CHECK(0, e_ptr_v<int>);
    CHECK(1, e_ptr_v<char*>);
    CHECK(5, (tam_v<int, char>));
    CHECK(1, qual(&x));
    CHECK(2, qual(x));
    CHECK(2, pega(vazio_v<short>));
  }
  {
    P a{3, 4};
    P b{};
    P* c = new P{10, 20};
    Caixa<int> w{9};
    Q q;
    Q r(7L);
    CHECK(15, g1.s());
    CHECK(3, g2.s());
    CHECK(10, g3.s());
    CHECK(7, a.s());
    CHECK(3, b.s());
    CHECK(30, c->s());
    CHECK(11, (P{5, 6}.s()));
    CHECK(13, Caixa<int>{4}.v + w.v);
    CHECK(0, int{});
    CHECK(4, q.a);
    CHECK(2, q.p.s());
    CHECK(8, r.a);
    CHECK(3, r.p.s());
    CHECK(0, r.z[1]);
  }
  {
    Visao<char> v("hello", 5);
    CHECK('e' + 'h' + 5, usa_visao(v));
    CHECK('o', v[4]);
  }
  {
    Guarda<char> a;
    Guarda<int> b;
    CHECK(2, (char*)a.dois() - (char*)&a);
    CHECK(8, (char*)b.dois() - (char*)&b);
  }
  {
    char mem[sizeof(Morre)];
    Morre* m = new (mem) Morre{4};
    int i = 3;
    int* z = new int[4]();
    destroi(m);
    destroi(&i);
    CHECK(4, mortos);
    CHECK(0, z[0] + z[3]);
  }
  {
    D d;
    Num n1(1), n2(2);
    int i1 = 1, i2 = 2;
    char c = 0;
    Tem t;
    d.v = 4;
    CHECK(4, d.v);
    CHECK(8, tenta(4));
    CHECK(1, troca(n1, n2));
    CHECK(2, troca(i1, i2));
    CHECK(1, qualp(nullptr));
    CHECK(2, qualp(&c));
    CHECK(3, chama(t));
  }
  if (fails) {
    printf("%d de %d falharam\n", fails, count);
    return 1;
  }
  printf("ok %d\n", count);
  return 0;
}
