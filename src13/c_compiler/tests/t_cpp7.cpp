/* C++: enumerador de classe como argumento de construtor, extern com valor,
 * ponteiro para membro de dados (M T::*, &T::campo, obj.*p, ptr->*p) e
 * strings cruas R"(...)". */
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

/* ---- enumerador de classe ---- */
template <int N> struct Arr {
  enum setBase { setNone = 0, setLower = 1, setUpper = 2 };
  int k;
  int tam;
  explicit Arr(setBase base = setNone, const char* ini = "", bool va = false) : k(base + (int)strlen(ini) * 10), tam(N) { (void)va; }
  explicit Arr(const char* ini, bool va = false) : Arr(setNone, ini, va) { k += 100; }
  Arr(setBase base, const char* ini, int size_, bool va = false) : Arr(base, ini, va) { tam = size_; }
};
using CS = Arr<8>;
struct Q { enum E { a, b }; };
struct Z { int k; Z(int x, Q::E e) : k(x + e) {} };
static int g(Q::E e) { return e; }
static int g(const char* s) { (void)s; return 7; }

/* ---- extern com valor ---- */
struct Mod { int id; const char* nome; Mod(int i, const char* n) : id(i), nome(n) {} };
extern const Mod modA(11, "a");
extern const Mod modB(22, "bb");
extern const int limite = 5;

/* ---- ponteiro para membro ---- */
struct Base { int antes; };
struct Opt : Base {
  bool fold;
  int nivel;
  bool compacto;
  Opt() : fold(false), nivel(0), compacto(false) { antes = 0; }
};
template <typename T> class Set {
  using plcob = bool T::*;
  using plcoi = int T::*;
  struct Option {
    int tipo;
    union { plcob pb; plcoi pi; };
    Option() : tipo(0), pb(nullptr) {}
    explicit Option(plcob pb_) : tipo(1), pb(pb_) {}
    Option(plcoi pi_, int) : tipo(2), pi(pi_) {}
    bool Poe(T* base, int v) const {
      if (tipo == 1) {
        bool o = v != 0;
        if ((*base).*pb != o) { (*base).*pb = o; return true; }
      }
      if (tipo == 2) {
        if (base->*pi != v) { base->*pi = v; return true; }
      }
      return false;
    }
  };
  Option ops[4];
  int n = 0;
public:
  void Def(plcob pb) { ops[n++] = Option(pb); }
  void Def(plcoi pi) { ops[n++] = Option(pi, 0); }
  bool Poe(T* base, int i, int v) { return ops[i].Poe(base, v); }
  int Tipo(int i) const { return ops[i].tipo; }
};

/* ---- vetor local de objetos; destrutor no break/continue; campo com {args};
 *      const local como tamanho; declaracao depois de case; E T::* deduzido ---- */
static int vivos, feitos;
struct S {
  int v;
  S() : v(-1) { vivos++; feitos++; }
  S(int x) : v(x) { vivos++; feitos++; }
  S(int x, int y) : v(x * y) { vivos++; feitos++; }
  S(const char* s) : v((int)strlen(s)) { vivos++; feitos++; }
  S(const S& o) : v(o.v) { vivos++; feitos++; }
  ~S() { vivos--; }
};
struct Sub { int base; explicit Sub(const char* b, int k = 3) : base(b[0] + k) {} };
struct Dono { int antes = 1; Sub sub{"A"}; Sub outro{"B", 10}; int depois{7}; Dono() : antes(2) {} Dono(int) {} };
enum class Cor : int { azul = 3, verde = 5 };
struct Op { bool liga; int n; Cor cor; };
struct Vazia {};
template <typename T> struct Soma {
  using plcoi = int T::*;
  int soma = 0;
  void Def(plcoi p, T* o) { soma += o->*p; }
  template <typename E> void Def(E T::*pe, T* o) { soma += 100 * (int)(o->*pe); }
};
static int usa(int k) {
  S a[3];
  S b[4] = { 1, "abc", {2, 5} };
  S c[] = { 7, 8 };
  int r = 0;
  if (k == 1) return a[0].v + b[0].v + b[1].v + b[2].v + b[3].v + c[1].v + (int)(sizeof(c) / sizeof(c[0]));
  for (int i = 0; i < 2; i++) {
    S d[2] = { i };
    S e;
    r += d[0].v + d[1].v;
    if (i == 0) continue;
    if (i == 1) break;
  }
  return r + vivos;
}
static int tamanhos(int v) {
  const unsigned long MAX = 100;
  const int n = 50, m = n * 2 + 1;
  char a[MAX];
  char b[m + 1] = "";
  int r = 0;
  switch (v) {
    case 1:
      int lev = v | 3 << 4;
      r = lev;
      break;
    default:
      r = (int)(sizeof(a) + sizeof(b));
  }
  return r;
}

/* ---- strings cruas ---- */
static const char* cru1 = R"(um\n"dois")";
static const char* cru2 = R"xy(a)b)xy" " fim";
static const char* cru3 = R"(l1
l2)";
static const char* u8s = u8"ok";

int main(void) {
  {
    CS a(CS::setUpper, "A");
    CS b("B");
    CS c(CS::setLower, "CC", 0x80, true);
    CS d;
    Z z(1, Q::b);
    CHECK(12, a.k);
    CHECK(110, b.k);
    CHECK(21, c.k);
    CHECK(128, c.tam);
    CHECK(0, d.k);
    CHECK(8, d.tam);
    CHECK(2, z.k);
    CHECK(1, g(Q::b));
    CHECK(7, g("x"));
  }
  CHECK(33, modA.id + modB.id);
  CHECK(2, strlen(modB.nome));
  {
    int x = usa(1);
    int v1 = vivos, f1 = feitos;
    int y = usa(2);
    Dono d, e(0);
    Op o = { true, 4, Cor::verde };
    Soma<Op> s;
    bool Vazia::*pv = nullptr;
    s.Def(&Op::n, &o);
    s.Def(&Op::cor, &o);
    CHECK(22, x);
    CHECK(0, v1);
    CHECK(9, f1);
    CHECK(8, y);
    CHECK(0, vivos);
    CHECK(2, d.antes);
    CHECK(68, d.sub.base);
    CHECK(76, d.outro.base);
    CHECK(7, d.depois);
    CHECK(1, e.antes);
    CHECK(68, e.sub.base);
    CHECK(504, s.soma);
    CHECK(1, pv == nullptr);
    CHECK(49, tamanhos(1));
    CHECK(202, tamanhos(3));
  }
  CHECK(5, limite);
  {
    Set<Opt> s;
    Opt o;
    int Opt::*pn = &Opt::nivel;
    s.Def(&Opt::fold);
    s.Def(&Opt::nivel);
    s.Def(&Opt::compacto);
    CHECK(1, s.Poe(&o, 0, 1));
    CHECK(1, s.Poe(&o, 1, 7));
    CHECK(0, s.Poe(&o, 1, 7));
    CHECK(1, s.Poe(&o, 2, 1));
    o.*pn += 1;
    CHECK(1, o.fold);
    CHECK(8, o.nivel);
    CHECK(1, o.compacto);
    CHECK(0, o.antes);
    CHECK(1, s.Tipo(0));
    CHECK(2, s.Tipo(1));
    CHECK(0, s.Tipo(3));
    CHECK(1, pn != nullptr);
  }
  CHECK(0, strcmp(cru1, "um\\n\"dois\""));
  CHECK(0, strcmp(cru2, "a)b fim"));
  CHECK(5, strlen(cru3));
  CHECK(0, strcmp(u8s, "ok"));
  CHECK(209, __LINE__);
  if (fails) {
    printf("%d de %d falharam\n", fails, count);
    return 1;
  }
  printf("ok %d\n", count);
  return 0;
}
