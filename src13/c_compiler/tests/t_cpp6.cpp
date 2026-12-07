/* C++17: dobras, auto [a, b], funcao constexpr com argumentos, global que nao
 * e constante iniciado antes do main, f<T> como ponteiro de funcao, template
 * mais especifico no empate, conversoes de objeto para numero/ponteiro,
 * funcao com namespace no nome, parametro = {}. */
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

/* ---- dobras ---- */
template <typename T, typename... Args> constexpr bool AnyOf(T t, Args... args) noexcept { return ((t == args) || ...); }
template <typename... A> int soma(A... a) { return (a + ...); }
template <typename... A> int soma1(A... a) { return (100 + ... + a); }
template <typename... A> bool todos(A... a) { return (... && (a > 0)); }

/* ---- auto [a, b] ---- */
struct Pt { int x, y; };
struct Par { int primeiro; const char* segundo; };
static Par par() { Par p; p.primeiro = 3; p.segundo = "abcd"; return p; }
static int soma_pts(Pt* v, int n) {
  int s = 0;
  Pt lista[2];
  lista[0] = v[0];
  lista[1] = v[n - 1];
  for (auto& [a, b] : lista) s += a * b;
  for (const auto& [a, b] : lista) s += a + b;
  return s;
}

/* ---- constexpr com argumentos; global que nao e constante ---- */
enum class Keys { nada = 0, baixo = 300 };
constexpr Keys Key(char c) noexcept { return static_cast<Keys>(c); }
constexpr int dobro(int x) { return x * 2; }
struct Cmd { Keys key; int mod; };
const Cmd mapa[] = { {Keys::baixo, 0}, {Key('['), 2}, {Key('a'), 4} };
static int tab[dobro(3) + 1];
static unsigned conta(const char* s) { unsigned k = 0; while (*s) k = k * 0x100 + (unsigned char)*s++; return k; }
const unsigned chave = conta("\r\n");
constexpr double um = 1.0 / 1'000'000;
const double minimo = um / 100;

/* ---- f<T> como ponteiro de funcao; o mais especifico no empate ---- */
struct Res { const char* ptr; int ec; };
template <class T> Res mede(const char* a, const char* b, T& v) { v = (T)(b - a); Res r; r.ptr = b; r.ec = 0; return r; }
template <class It, class T, class Fn> Res comb(It first, It last, T& value, Fn f) {
  unsigned x;
  auto r = f(first, last, x);
  value = (T)x;
  return {r.ptr, 7};
}
template <class T> Res sinal(const char* a, const char* b, T& v) { return comb(a, b, v, mede<unsigned>); }
template <class T> int qual(T a, T b, T& r) { r = a + b; return 1; }
template <class T, class U> int qual(T a, U b, T& r) { return qual(a, static_cast<T>(b), r) + 10; }

/* ---- conversoes de objeto ---- */
struct Cont { int v; Cont(int x) : v(x) {} operator int() const { return v; } };
struct Surf { int k; };
struct Auto { Surf* s; Auto(Surf* p) : s(p) {} Surf* operator->() const { return s; } operator Surf*() const { return s; } };
static int usa(Surf& s) { return s.k; }
struct Pos { int p, v; Pos(int a = 0, int b = 0) : p(a), v(b) {} };
struct Seg { Pos a, b; Seg(Pos x, Pos y) : a(x), b(y) {} };
struct Trava { int fechada; Trava() : fechada(0) {} };
struct Guia { Trava* t; Guia(Trava& x, int) : t(&x) { t->fechada++; } };
struct Dono { Trava trava; int f() { Guia guia(trava, 0); return trava.fechada; } };

/* ---- funcao com namespace no nome; parametro = {} ---- */
namespace Um::Dois { int f(); struct K { int m() const; }; }
int Um::Dois::f() { return 5; }
int Um::Dois::K::m() const { return 6; }
struct Opc { int tem; int v; Opc() : tem(0), v(0) {} Opc(int x) : tem(1), v(x) {} };
static int com_opc(int a, Opc o = {}) { return a + (o.tem ? o.v : 100); }

int main(void) {
  CHECK(1, AnyOf('\n', '\n', '\r'));
  CHECK(0, AnyOf(3, 1, 2));
  CHECK(6, soma(1, 2, 3));
  CHECK(103, soma1(1, 2));
  CHECK(1, todos(1, 2));
  CHECK(0, todos(1, 0));
  {
    Pt v[3] = {{1, 2}, {9, 9}, {3, 4}};
    auto [p, q] = par();
    Pt pt{5, 6};
    auto& [px, py] = pt;
    px = 50;
    CHECK(24, soma_pts(v, 3));
    CHECK(7, p + (int)strlen(q));
    CHECK(56, pt.x + py);
  }
  CHECK(91, (int)mapa[1].key);
  CHECK(4, mapa[2].mod);
  CHECK(7, sizeof(tab) / sizeof(tab[0]));
  CHECK(3338, chave);
  CHECK(10, (int)(minimo * 1e9 + 0.5));
  {
    long v = 0;
    int r = 0;
    Res r1 = sinal("abcd", "abcd" + 4, v);
    (void)r1;
    CHECK(7, r1.ec);
    CHECK(1, qual(2, 3, r));
    CHECK(5, r);
    CHECK(11, qual(2, 3L, r));
  }
  {
    Cont c(42);
    Surf su;
    Auto au(&su);
    int fim = 5, esp = 2;
    const Seg faixa(Pos(fim), Pos(fim, esp));
    Dono d;
    Um::Dois::K k;
    su.k = 9;
    CHECK(42, (int)c);
    CHECK(43, (long)c + 1);
    CHECK(9, usa(*au));
    CHECK(7, faixa.a.p + faixa.b.v);
    CHECK(1, d.f());
    CHECK(5, Um::Dois::f());
    CHECK(6, k.m());
    CHECK(101, com_opc(1));
    CHECK(8, com_opc(1, 7));
  }
  if (fails) {
    printf("%d de %d falharam\n", fails, count);
    return 1;
  }
  printf("ok %d\n", count);
  return 0;
}
