/* C++: lambdas, retorno auto, vetor de objetos como membro, base com metodos
 * virtuais que nao e a primeira, agregados com construtor implicito, campos
 * de bits (largura ignorada), objetos globais em namespace, classes de mesmo
 * nome em namespaces diferentes, if (Classe x = v). */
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

/* ---- lambdas e retorno auto ---- */
template <class It, class F> static int conta_se(It a, It b, F f) {
  int n = 0;
  for (; a != b; ++a)
    if (f(*a)) n++;
  return n;
}
template <class F> static int aplica(F f, int x) { return f(x); }
static auto dobro(int x) { return x * 2; }
struct Pt { int x, y; };
struct Caixa {
  int base;
  int soma(int k) const { return base + k; }
  int usa(int n) {
    auto f = [this, n](int v) { return soma(v) + base + n; };
    auto g = [=](int v) { return soma(v) * 2 + this->base; };
    int a = f(1);
    int b = g(2);
    auto h = [&](int v) { base += v; return base; };
    return a + b + h(10);
  }
};

/* ---- vetor de objetos como membro ---- */
static int vivos, feitos;
struct C { int v; C() : v(7) { vivos++; feitos++; } ~C() { vivos--; } };
struct T { int a; C tab[3]; C m[2][2]; };
struct U { C tab[2]; int k; U() : k(1) {} ~U() { k = 0; } };

/* ---- base com metodos virtuais que nao e a primeira ---- */
struct Linha { int li; Linha() : li(1) {} virtual ~Linha() {} virtual int Ini() = 0; };
struct IDoc { virtual int Versao() const = 0; virtual int Tam(int a, int b) const = 0; };
struct ILoad { int carga; ILoad() : carga(5) {} virtual int Solta() = 0; virtual int Soma(const int& a) { return a + carga; } };
struct Doc : Linha, public IDoc, public ILoad {
  int v;
  Doc() : v(40) {}
  int Ini() override { return v + 1; }
  int Versao() const override { return v + 2; }
  int Tam(int a, int b) const override { return v + a * b; }
  int Solta() override { return v + carga; }
};
struct Doc2 : Doc { int Solta() override { return 1000 + v; } };
static int usa(IDoc* d) { return d->Versao() * 1000 + d->Tam(2, 3); }
static int usa2(ILoad& l) { return l.Solta() * 100 + l.Soma(4); }

/* ---- agregados, campos de bits, globais em namespace ---- */
namespace Sci::Int {
constexpr int maximo = 255;
struct Cor {
  int r, g, b;
  constexpr Cor(int x, int y, int z) : r(x), g(y), b(z) {}
  Cor() : r(1), g(1), b(1) {}
};
constexpr Cor branco(maximo, maximo, maximo);
Cor cinza{maximo / 2, 0, 0};
struct Bits { unsigned tipo : 4; unsigned outro : 4; bool f : 1; };
int soma_cor() { return branco.r + cinza.r; }
namespace Plat { int Tam() { return 9; } }
}
using namespace Sci::Int;
struct SizeMax { unsigned size = 0; unsigned maxValue = 0; };
static SizeMax elem(unsigned v) { unsigned i = 1; return { i, v * 2 }; }
struct Sp { int a, b, c; };
struct Vet {
  Sp v[4];
  int n = 0;
  void poe(const Sp& s) { v[n++] = s; }
};
template <class X> static int zera(X* p) { X vazio = {}; *p = vazio; return 1; }

/* ---- classes de mesmo nome em namespaces diferentes ---- */
namespace um { struct Erro { virtual ~Erro(); virtual int q() const; }; }
namespace um { Erro::~Erro() = default; int Erro::q() const { return 1; } }
namespace um { namespace dois {
class Erro : public um::Erro { public: Erro() {} virtual ~Erro(); int q() const override; };
Erro::~Erro() = default;
int Erro::q() const { return 2; }
}}

/* ---- if (Classe x = valor) ---- */
struct Talvez {
  int v;
  Talvez(int x) : v(x) {}
  explicit operator bool() const { return v > 0; }
};
static Talvez pega(int k) { return Talvez(k); }
static int cond(int k) {
  if (Talvez t = pega(k)) return t.v * 2;
  return -1;
}

int main(void) {
  {
    int v[5] = {1, 5, 8, 3, 9};
    int lim = 4;
    int total = 0;
    auto maior = [lim](int x) { return x > lim; };
    auto acum = [&total](int x) { total += x; return total; };
    auto pt = [](int a, int b) -> Pt { Pt p; p.x = a; p.y = b; return p; };
    auto ini = [k = lim * 10](int x) { return x + k; };
    auto mut = [c = 0]() mutable { return ++c; };
    auto nada = [] {};
    Caixa cx;
    cx.base = 3;
    CHECK(3, conta_se(v, v + 5, maior));
    CHECK(4, conta_se(v, v + 5, [](int x) noexcept { return x % 2 == 1; }));
    acum(4);
    acum(6);
    mut();
    mut();
    nada();
    CHECK(10, total);
    CHECK(5, pt(2, 3).x + pt(2, 3).y);
    CHECK(41, ini(1));
    CHECK(3, mut());
    CHECK(14, aplica([=](int z) { return z + lim; }, 10));
    CHECK(133, cx.usa(100));
    CHECK(42, dobro(21));
  }
  {
    {
      T t;
      U u;
      CHECK(7, t.tab[2].v);
      CHECK(7, t.m[1][1].v);
      CHECK(9, vivos);
      CHECK(8, u.tab[1].v + u.k);
    }
    CHECK(0, vivos);
    CHECK(9, feitos);
  }
  {
    Doc d;
    Doc2 e;
    Linha* pl = &d;
    CHECK(41, pl->Ini());
    CHECK(42046, usa(&d));
    CHECK(4509, usa2(d));
    CHECK(104009, usa2(e));
    CHECK(42, d.Versao());
    CHECK(1, (char*)(ILoad*)&d - (char*)&d > 0);
  }
  {
    constexpr Cor local(1, 2, 3);
    Cor c = {4, 5, 6};
    Cor d;
    Bits b;
    SizeMax a = elem(7);
    SizeMax s2{3, 4};
    SizeMax s3 = {5};
    Vet vt;
    int k = 77;
    int z[3]{};
    b.tipo = 5;
    b.outro = 2;
    b.f = true;
    d = {};
    zera(&k);
    c = {7, 8, 9};
    vt.poe({ 4, 5, 6 });
    CHECK(382, soma_cor());
    CHECK(3, local.b);
    CHECK(8, c.g);
    CHECK(1, d.r);
    CHECK(8, b.tipo + b.outro + b.f);
    CHECK(0, k);
    CHECK(255, branco.g);
    CHECK(15, a.size + a.maxValue);
    CHECK(4, s2.maxValue);
    CHECK(5, s3.size);
    CHECK(0, s3.maxValue);
    CHECK(5, vt.v[0].b);
    CHECK(0, z[2]);
    CHECK(9, Plat::Tam());
  }
  {
    um::Erro a;
    um::dois::Erro b;
    um::Erro* p = &b;
    CHECK(1, a.q());
    CHECK(2, p->q());
    CHECK(8, cond(4));
    CHECK(-1, cond(0));
  }
  if (fails) {
    printf("%d de %d falharam\n", fails, count);
    return 1;
  }
  printf("ok %d\n", count);
  return 0;
}
