/* C++ etapa 2: struct com metodo, static, enum class, using, auto, casts,
 * namespace aninhado, extern "C", referencia de retorno, operadores. */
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

extern "C" {
int c_soma(int a, int b);
}
extern "C" int c_dobro(int a);
int c_soma(int a, int b) { return a + b; }
int c_dobro(int a) { return a * 2; }

/* ---- enum class, enum com tipo, using, constexpr ---- */
enum class Cor { Vermelho, Verde = 5, Azul };
enum class Tam : unsigned char { P = 1, M = P + 1, G = 200 };
enum Solto { S_A = 3, S_B };

using Inteiro = int;
using PChar = const char*;
constexpr int LIMITE = 12;
static int tabela[LIMITE];

constexpr int quadrado(int v) { return v * v; }

/* ---- struct com metodo, static, nome de struct como tipo ---- */
struct Par {
  int a;
  int b;
  Par() : a(1), b(2) {}
  Par(int x, int y) : a(x), b(y) {}
  int soma() const { return a + b; }
  static int feitos;
  static int conta() { return feitos; }
  static const int MAX = 40;
  static Par maior(Par& x, Par& y) { return x.soma() > y.soma() ? x : y; }
};
int Par::feitos = 7;

struct Puro {
  int x;
  int y;
};

class Conta {
public:
  typedef int Valor;
  enum Estado { Aberta = 10, Fechada = 20 };
  static int total;
  static void zera();
  Valor saldo;
  Conta(Valor v) : saldo(v) { total += v; }
  Valor& ref() { return saldo; }
  Conta& mais(int v) { saldo += v; return *this; }
};
int Conta::total = 0;
void Conta::zera() { total = 0; }

/* ---- namespace aninhado, using ---- */
namespace fora {
int um() { return 1; }
namespace dentro {
int dois() { return um() + 1; }
int tres() { return dois() + 1; }
}
namespace {
int escondido() { return 99; }
}
}
namespace outro {
int dez() { return 10; }
int vinte() { return 20; }
}
using namespace outro;
using fora::dentro::tres;

/* ---- referencias ---- */
static int g_cel[4];
int& cel(int i) { return g_cel[i]; }
int vezes2(const int& v) { return v * 2; }
long passa(const long& v) { return v + 1; }
int troca(int&& v) { return v + 100; }

int main(void) {
  /* extern "C" */
  CHECK(7, c_soma(3, 4));
  CHECK(10, c_dobro(5));

  /* enum class */
  {
    Cor c = Cor::Azul;
    Tam t = Tam::G;
    Solto s = S_B;
    CHECK(6, (int)c);
    CHECK(0, (int)Cor::Vermelho);
    CHECK(5, (int)Cor::Verde);
    CHECK(200, (int)t);
    CHECK(2, (int)Tam::M);
    CHECK(1, sizeof(Tam));
    CHECK(4, s);
    CHECK(3, Solto::S_A);
    CHECK(1, c == Cor::Azul);
    switch (c) {
      case Cor::Verde: CHECK(0, 1); break;
      case Cor::Azul: CHECK(1, 1); break;
      default: CHECK(0, 1);
    }
  }

  /* using, constexpr, bool */
  {
    Inteiro i = 5;
    PChar p = "abc";
    constexpr int local = 3;
    int vet[local];
    bool sim = true;
    bool nao = false;
    CHECK(5, i);
    CHECK(3, strlen(p));
    CHECK(12 * sizeof(int), sizeof(tabela));
    CHECK(3 * sizeof(int), sizeof(vet));
    CHECK(49, quadrado(7));
    CHECK(1, sim);
    CHECK(0, nao);
    CHECK(1, sizeof(sim));
  }

  /* casts */
  {
    double d = 3.9;
    long long big = 0x1234567890LL;
    unsigned char uc = static_cast<unsigned char>(300);
    const char* s = "xyz";
    char* m = const_cast<char*>(s);
    void* v = static_cast<void*>(m);
    CHECK(3, static_cast<int>(d));
    CHECK(0x67890, static_cast<int>(big) & 0xFFFFF);
    CHECK(44, uc);
    CHECK('y', reinterpret_cast<char*>(v)[1]);
    CHECK(3, int(d));
    CHECK(7, int(3.5 * 2));
    CHECK(65, char(65));
    CHECK(1, bool(42));
  }

  /* auto */
  {
    auto a = 5;
    auto b = 2.5;
    auto p = "texto";
    auto big = 1LL << 40;
    int v = 9;
    auto* pv = &v;
    auto& rv = v;
    Par par(3, 4);
    auto copia = par;
    auto pp = &par;
    rv = 11;
    CHECK(4, sizeof(a));
    CHECK(8, sizeof(b));
    CHECK(5, strlen(p));
    CHECK(8, sizeof(big));
    CHECK(11, *pv);
    CHECK(11, v);
    CHECK(7, copia.soma());
    CHECK(7, pp->soma());
    for (auto i = 0; i < 3; i++) a += i;
    CHECK(8, a);
  }

  /* struct com metodo e static */
  {
    Par p;
    Par q(10, 20);
    Puro pu = { 4, 5 };
    Par m = Par::maior(p, q);
    CHECK(3, p.soma());
    CHECK(30, q.soma());
    CHECK(30, m.soma());
    CHECK(9, pu.x + pu.y);
    CHECK(7, Par::feitos);
    CHECK(7, Par::conta());
    CHECK(7, p.conta());
    Par::feitos = 8;
    CHECK(8, q.feitos);
    CHECK(40, Par::MAX);
    CHECK(8, sizeof(Par));
  }
  {
    Conta::Valor v = 3;
    Conta c(50);
    Conta d(25);
    CHECK(75, Conta::total);
    CHECK(10, Conta::Aberta);
    CHECK(20, Conta::Fechada);
    c.ref() = 70;
    CHECK(70, c.saldo);
    c.ref() += v;
    CHECK(73, c.saldo);
    c.mais(1).mais(2).mais(3);
    CHECK(79, c.saldo);
    Conta::zera();
    CHECK(0, Conta::total);
    CHECK(25, d.saldo);
  }

  /* namespaces */
  CHECK(1, fora::um());
  CHECK(2, fora::dentro::dois());
  CHECK(3, fora::dentro::tres());
  CHECK(3, tres());
  CHECK(99, fora::escondido());
  CHECK(10, dez());
  CHECK(20, outro::vinte());
  CHECK(20, vinte());

  /* referencias */
  cel(2) = 42;
  cel(1) = cel(2) + 1;
  CHECK(42, g_cel[2]);
  CHECK(43, g_cel[1]);
  cel(1)++;
  CHECK(44, g_cel[1]);
  CHECK(10, vezes2(5));
  CHECK(88, vezes2(g_cel[1]));
  CHECK(8, passa(7));
  CHECK(105, troca(5));

  if (fails) {
    printf("%d de %d falharam\n", fails, count);
    return 1;
  }
  printf("ok %d\n", count);
  return 0;
}
