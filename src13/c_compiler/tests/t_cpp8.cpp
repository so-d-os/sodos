/* C++ que os headers do Windows (mingw-w64) e o scintilla/win32 pediram:
 * typedef enum sem etiqueta como tipo proprio, atribuicao como lvalue,
 * namespace A::B, throw() depois dos parametros, tipo de namespace que
 * esconde funcao global, ::nome, T x{} global, static constexpr com chaves,
 * constexpr local, declaracao na condicao do if, Base<T>::campo, valor padrao
 * da declaracao em template definido fora, L"..." como wchar_t, classe de
 * dentro definida fora, tipos da segunda base, operator& da classe,
 * T x(Classe::Enum::v), vetor dentro de agregado, sobrecargas da base. */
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

/* ---- enum com typedef; atribuicao como lvalue ---- */
#define FLAGS(E) \
  inline E operator|(E a, E b) { return E(((int)a) | ((int)b)); } \
  inline E& operator|=(E& a, E b) { return (E&)(((int&)a) |= ((int)b)); } \
  inline E& operator&=(E& a, E b) { return (E&)(((int&)a) &= ((int)b)); }
extern "C" {
typedef enum { fa = 1, fb = 2, fc = 4 } FA;
typedef enum tagFB { ga = 1, gb = 2 } FB, *PFB;
}
FLAGS(FA)
FLAGS(FB)
static int qual(FA) { return 1; }
static int qual(FB) { return 2; }
static int qual(int) { return 3; }
static int& soma_em(int& x, int y) { return x |= y; }

/* ---- namespaces ---- */
extern "C" int Rectangle(int a, int b);
namespace Sc {
constexpr int Cp = 65001;
inline int dois() { return 2; }
struct Rectangle { int l, t; };
struct RF { Rectangle rc; Rectangle pg; };
}
namespace Sc::In {
template <typename T, int N> class VB { public: T* b; explicit VB(int) : b(0) {} };
constexpr int sl = 400;
class TW : public VB<wchar_t, sl> {
public:
  int t;
  TW(int cp) : VB<wchar_t, sl>(3) { if (cp == Cp) t = 1; else t = dois(); }
};
}
namespace W { namespace De {
template <typename T> class RefBase { public: T* ptr_; };
template <typename T> class Ref : public De::RefBase<T> { public: Ref(T* p) throw() { RefBase<T>::ptr_ = p; } };
} }
namespace st { class fio { public: typedef unsigned id; }; namespace este_fio { inline fio::id pega() noexcept { return 9; } } }

/* ---- globais com chaves; ::nome ---- */
struct SZ { long cx, cy; };
typedef struct H__ { int u; } *H;
constexpr SZ tam { 150, 80 };
H h1{};
int n1{7};
SZ zero{};
static int Elipse(int a, int b) { return a + b; }
struct K { static H inst; static constexpr SZ borda {3, 4}; static constexpr int n {2}; int Elipse(int a) { return ::Elipse(a, 1) + 100; } };
H K::inst {};

/* ---- constexpr local; condicao com declaracao ---- */
constexpr unsigned junta(unsigned char b, unsigned char a) noexcept {
  constexpr int sh = 24;
  return ((unsigned)a << sh) | b;
}
struct Ctx { int h; explicit Ctx(int x) : h(x) {} operator bool() const { return h != 0; } };
struct Opt { int tem, v; Opt(int a, int b) : tem(a), v(b) {} explicit operator bool() const { return tem != 0; } };
namespace op { template <class T> struct caixa { T v; int tem; caixa(T x) : v(x), tem(1) {} caixa() : v(), tem(0) {} operator bool() const { return tem != 0; } }; }
static op::caixa<unsigned long> le(int k) { if (k) return op::caixa<unsigned long>(7UL); return op::caixa<unsigned long>(); }

/* ---- valor padrao da declaracao; classe de dentro com nome de uma de fora ---- */
template <class T> struct SP {
  struct nada { int b; };
  T* p;
  SP() : p(0) {}
  template <class Y> SP(const SP<Y>& r, int extra = 5);
  int soma;
};
template <class T> template <class Y> SP<T>::SP(const SP<Y>& r, int extra) : p(r.p), soma(extra) {}

/* ---- classe de dentro definida fora; tipos da segunda base ---- */
struct Cnt { int n; Cnt() : n(1) {} };
class Loc { public: class faceta; class id; };
class Loc::faceta : public Cnt { public: int v; explicit faceta(unsigned r = 0) : v(10 + (int)r) {} int soma() const { return n + v; } };
class Loc::id { public: int x = 5; };
class CB { public: typedef unsigned long mask; static const mask sp = 1 << 0; CB() {} };
template <class C> class CT;
template <> class CT<wchar_t> : public Loc::faceta, public CB {
public:
  typedef wchar_t char_type;
  explicit CT(unsigned r = 0) : Loc::faceta(r) {}
  bool is(mask m, char_type c) const { return m == sp && c != 0; }
};

/* ---- operator& da classe; T x(Classe::Enum::v); agregado com vetor ---- */
struct Alvo { int v; };
struct RefAlvo { Alvo** pp; operator Alvo**() { return pp; } };
struct Dono { Alvo* a; Dono() : a(0) {} RefAlvo operator&() { RefAlvo r; r.pp = &a; return r; } };
static int cria(Alvo** out) { static Alvo um; um.v = 6; *out = &um; return 1; }
static int cria(const char* nome, Alvo** out) { (void)nome; *out = 0; return 2; }
struct Ev { enum class Tipo { um, dois }; Tipo t; Ev(Tipo x) : t(x) {} };
struct Par { char chars[2]{}; };
struct Pt3 { int v[2]{}; int k = 0; };

/* ---- metodo da derivada e template da base; sobrecargas da base ---- */
struct IU {
  virtual int QI(int id, void** pp) = 0;
  template <class Q> int QI(Q** pp) { return QI(7, (void**)pp); }
};
struct IE : IU { virtual int Next() = 0; };
struct FE : IE {
  int QI(int id, void** pp) override { *pp = this; return id; }
  int Next() override { return 1; }
};
struct P0 { float w; };
struct P1 { float w; int k; };
struct F0 {
  virtual int Cria(const P0* p, int n) { (void)p; return 10 + n; }
  int Cria(const P0& p, int n) { return Cria(&p, n); }
};
struct F1 : F0 {
  virtual int Cria(const P1* p, int n) { (void)p; return 20 + n; }
  using F0::Cria;
  int Cria(const P1& p, int n) { return Cria(&p, n); }
};
static int mede(const wchar_t* s) { int n = 0; while (s[n]) n++; return n; }
static int mede(const unsigned short* s) { (void)s; return -1; }

int main(void) {
  {
    FA e = fa;
    FB g = ga;
    FA& r = (e |= fc);
    int i = 0, x = 1;
    int v[3] = {1, 2, 3};
    int& rx = soma_em(x, 4);
    r |= fb;
    e &= FA(6);
    g |= gb;
    (v[i++] += 10) += 5;
    soma_em(rx, 2);
    CHECK(6, (int)e);
    CHECK(3, (int)g);
    CHECK(16, v[0]);
    CHECK(1, i);
    CHECK(7, x);
    CHECK(1, qual(e));
    CHECK(2, qual(g));
    CHECK(3, qual(5));
  }
  {
    Sc::RF rf;
    Sc::In::TW w(65001), w2(1);
    int x = 0;
    W::De::Ref<int> q(&x);
    rf.rc.l = 4;
    CHECK(4, rf.rc.l);
    CHECK(1, w.t);
    CHECK(2, w2.t);
    CHECK(1, q.ptr_ == &x);
    CHECK(9, st::este_fio::pega());
  }
  {
    K k;
    CHECK(230, tam.cx + tam.cy);
    CHECK(1, h1 == 0);
    CHECK(7, n1);
    CHECK(0, zero.cx);
    CHECK(1, K::inst == 0);
    CHECK(7, K::borda.cx + K::borda.cy);
    CHECK(2, K::n);
    CHECK(103, k.Elipse(2));
  }
  {
    constexpr unsigned v = junta(1, 2);
    constexpr int k = 3;
    char buf[k];
    int r = 0, z = 5;
    if (Ctx c{ 9 }) r = c.h;
    if (Ctx c{ 0 }) z = 1;
    if (op::caixa<unsigned long> b = le(1)) r += (int)b.v;
    if (op::caixa<unsigned long> b = le(0)) r += 100;
    if (Opt o{1, 30}) r += o.v;
    CHECK(0x02000001, v);
    CHECK(3, sizeof(buf));
    CHECK(46, r);
    CHECK(5, z);
  }
  {
    SP<int> a;
    SP<const int> b(a);
    SP<const int> c(a, 8);
    Loc::faceta f;
    Loc::id id;
    CT<wchar_t> ct(2);
    CHECK(5, b.soma);
    CHECK(8, c.soma);
    CHECK(11, f.soma());
    CHECK(5, id.x);
    CHECK(1, ct.is(1, L'a'));
    CHECK(13, ct.soma());
  }
  {
    Dono d;
    Ev ev(Ev::Tipo::dois);
    const char c1 = 'a', c2 = 'b';
    const Par par{ c1, c2 };
    Pt3 p{ {1, 2}, 3 };
    FE fe;
    FE* pf = &fe;
    IE* pi = pf;
    IE* pe = 0;
    void* pv = 0;
    F1 f1;
    F1* pf1 = &f1;
    P0 a = {1};
    P1 b = {1, 2};
    CHECK(1, cria(&d));
    CHECK(6, d.a->v);
    CHECK(2, cria("x", &d));
    CHECK(1, (int)ev.t);
    CHECK('b', par.chars[1]);
    CHECK(5, p.v[1] + p.k);
    CHECK(3, pf->QI(3, &pv));
    CHECK(7, pi->QI(&pe));
    CHECK(1, pe == pf);
    CHECK(11, pf1->Cria(a, 1));
    CHECK(22, pf1->Cria(b, 2));
  }
  CHECK(3, mede(L"abc"));
  CHECK(0x2019, (int)L'’');
  CHECK(0xC3, (int)(unsigned char)"é"[0]);
  if (fails) {
    printf("%d de %d falharam\n", fails, count);
    return 1;
  }
  printf("ok %d\n", count);
  return 0;
}
