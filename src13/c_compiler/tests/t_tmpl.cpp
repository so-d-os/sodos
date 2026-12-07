/* C++ etapa 3: templates de classe e de funcao. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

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

/* ---- templates de funcao ---- */
template <typename T>
T maior(T a, T b) {
  return a > b ? a : b;
}

template <typename T>
void troca(T& a, T& b) {
  T t = a;
  a = b;
  b = t;
}

template <class T, class U>
int tamanhos(T a, U b) {
  return (int)(sizeof(a) * 100 + sizeof(b));
}

template <typename T>
T soma_vet(const T* v, int n) {
  T s = 0;
  for (int i = 0; i < n; i++) s += v[i];
  return s;
}

template <typename T, int N>
int quantos(T (&v)[N]);

template <typename T>
T converte(int v) {
  return (T)v;
}

int maior(int a, int b, int c) { return maior(maior(a, b), c); }   /* funcao comum de mesmo nome */

/* ---- template de classe ---- */
static int vivos;

template <typename T>
class Vetor {
public:
  typedef T valor;
  typedef T* iterator;
  T* d;
  int n;
  int cap;
  Vetor() : d(0), n(0), cap(0) { vivos++; }
  Vetor(const Vetor& o) : d(0), n(0), cap(0) {
    vivos++;
    for (int i = 0; i < o.n; i++) push(o.d[i]);
  }
  ~Vetor() {
    limpa();
    vivos--;
  }
  Vetor& operator=(const Vetor& o) {
    if (this != &o) {
      limpa();
      for (int i = 0; i < o.n; i++) push(o.d[i]);
    }
    return *this;
  }
  void push(const T& v);
  void limpa();
  T& operator[](int i) { return d[i]; }
  const T& operator[](int i) const { return d[i]; }
  int size() const { return n; }
  iterator begin() { return d; }
  iterator end() { return d + n; }
  T& ultimo() { return d[n - 1]; }
  int nao_usado() { return d->isto_nao_existe(); }   /* nunca chamado: nao e compilado */
  static int criados;
};

template <typename T>
int Vetor<T>::criados = 0;

template <typename T>
void Vetor<T>::push(const T& v) {
  if (n == cap) {
    int ncap = cap ? cap * 2 : 4;
    T* nd = (T*)malloc(sizeof(T) * ncap);
    memset(nd, 0, sizeof(T) * ncap);   /* sem new de posicao: o operator= parte de um objeto zerado */
    for (int i = 0; i < n; i++) nd[i] = d[i];
    if (d) free(d);
    d = nd;
    cap = ncap;
  }
  d[n] = v;
  n++;
  criados++;
}

template <typename T>
void Vetor<T>::limpa() {
  if (d) free(d);
  d = 0;
  n = 0;
  cap = 0;
}

template <class A, class B>
struct Par {
  A um;
  B dois;
  Par() : um(), dois() {}
  Par(const A& a, const B& b) : um(a), dois(b) {}
  bool operator==(const Par& o) const { return um == o.um && dois == o.dois; }
};

template <class A, class B>
Par<A, B> faz_par(A a, B b) {
  return Par<A, B>(a, b);
}

template <typename T, int N = 4>
class Fixo {
public:
  T v[N];
  int tam() const { return N; }
  T& operator[](int i) { return v[i]; }
  int bytes() const { return (int)sizeof(v); }
};

/* funcao que recebe uma instancia: T sai do argumento */
template <typename T>
T soma(Vetor<T>& v) {
  T s = 0;
  for (auto x : v) s += x;
  return s;
}

template <typename T>
int conta(const Vetor<T>& v) {
  return v.size();
}

/* classe que usa um tipo de dentro do parametro */
template <typename C>
struct Leitor {
  typename C::valor primeiro(C& c) { return c[0]; }
  typename C::iterator comeco(C& c) { return c.begin(); }
};

/* heranca de uma instancia */
template <typename T>
class Pilha : public Vetor<T> {
public:
  T pop() {
    T v = this->d[this->n - 1];
    this->n--;
    return v;
  }
  bool vazia() const { return this->n == 0; }
};

class Texto {
public:
  char s[16];
  Texto() { s[0] = 0; }
  Texto(const char* p) { strcpy(s, p); }
  bool operator>(const Texto& o) const { return strcmp(s, o.s) > 0; }
  bool operator==(const Texto& o) const { return strcmp(s, o.s) == 0; }
};

struct Caixa {
  Vetor<int> nums;
  Par<int, Texto> rotulo;
};

/* ---- especializacao e const no tipo ---- */
template <class T> struct tira_const { typedef T tipo; enum { tinha = 0 }; };
template <class T> struct tira_const<const T> { typedef T tipo; enum { tinha = 1 }; };

template <class T, class U> struct iguais { enum { valor = 0 }; };
template <class T> struct iguais<T, T> { enum { valor = 1 }; };

template <class T> struct e_ponteiro { enum { valor = 0 }; };
template <class T> struct e_ponteiro<T*> { enum { valor = 1 }; typedef T alvo; };

template <class T> struct e_ref { enum { valor = 0 }; };
template <class T> struct e_ref<T&> { enum { valor = 1 }; };

template <bool B, class T = void> struct se {};
template <class T> struct se<true, T> { typedef T tipo; };

template <class T> struct e_inteiro { enum { valor = 0 }; };
template <> struct e_inteiro<char> { enum { valor = 1 }; };
template <> struct e_inteiro<signed char> { enum { valor = 2 }; };
template <> struct e_inteiro<unsigned char> { enum { valor = 3 }; };
template <> struct e_inteiro<wchar_t> { enum { valor = 4 }; };
template <> struct e_inteiro<int> { enum { valor = 5 }; };
template <> struct e_inteiro<long> { enum { valor = 6 }; };

template <class A, class B> struct Dois { int qual() { return 0; } };
template <class A> struct Dois<A, int> { int qual() { return 1; } };
template <class B> struct Dois<int, B> { int qual() { return 2; } };
template <class A> struct Dois<A, A*> { int qual() { return 3; } };
template <class A> struct Dois<Vetor<A>, A> { int qual() { return 4; } };

int tipo_de(char* p) { return 1; }
int tipo_de(const char* p) { return 2; }
int tipo_ref(int& v) { return 1; }
int tipo_ref(const int& v) { return 2; }
int letra(char c) { return 1; }
int letra(signed char c) { return 2; }
int letra(unsigned char c) { return 3; }
int letra(wchar_t c) { return 4; }
int letra(unsigned short c) { return 5; }

/* ---- pacotes, template como parametro, templates dentro de classe ---- */
template <class... Ts> struct Quantos { enum { n = sizeof...(Ts) }; };
template <class T, class... R> struct Primeiro { typedef T tipo; enum { resto = sizeof...(R) }; };
template <class... Ts> struct Lista {};
template <class T> struct Tam { enum { n = -1 }; };
template <class... Ts> struct Tam<Lista<Ts...> > { enum { n = sizeof...(Ts) }; };
template <class T, class... R> struct Tam<Par<T, Lista<R...> > > { enum { n = 100 + sizeof...(R) }; };
template <template <class...> class F, class... A> struct Aplica { typedef F<A...> tipo; };
template <class... Ts> struct Repassa { typedef Lista<Ts*...> pont; typedef Quantos<int, Ts...> mais; };

struct Meta {
  template <class A, class B> using Prim = A;
  template <class U> struct Guarda { U v; typedef U* pont; };
};
template <bool> struct Sel;
template <> struct Sel<true> { template <class A, class B> using Esc = A; };
template <> struct Sel<false> { template <class A, class B> using Esc = B; };
template <class T> struct Aloc {
  typedef T valor;
  template <class U> struct rebind { typedef Aloc<U> outro; };
};

static void testa_pacotes(void) {
  Primeiro<char, int, long>::tipo a = 1;
  Aplica<Par, int, char>::tipo par(7, 'x');
  Meta::Prim<char, int> m1 = 2;
  Meta::Guarda<int> g;
  Meta::Guarda<char>::pont gp = 0;
  Sel<true>::Esc<char, int> e1 = 3;
  Sel<false>::Esc<char, int> e2 = 4;
  Aloc<int>::rebind<char>::outro al;
  Aloc<int>::rebind<char>::outro::valor av = 5;
  g.v = 9;
  CHECK(0, (Quantos<>::n));
  CHECK(1, (Quantos<int>::n));
  CHECK(3, (Quantos<int, char, long>::n));
  CHECK(1, sizeof(a));
  CHECK(2, (Primeiro<char, int, long>::resto));
  CHECK(-1, (Tam<int>::n));
  CHECK(0, (Tam<Lista<> >::n));
  CHECK(2, (Tam<Lista<int, int> >::n));
  CHECK(103, (Tam<Par<int, Lista<char, char, char> > >::n));
  CHECK(7, par.um);
  CHECK('x', par.dois);
  CHECK(4, (Repassa<int, char, long>::mais::n));
  CHECK(1, sizeof(m1));
  CHECK(9, g.v);
  CHECK(0, gp == 0 ? 0 : 1);
  CHECK(1, sizeof(e1));
  CHECK(4, sizeof(e2));
  CHECK(1, sizeof(av));
  CHECK(7, e1 + e2 + (int)sizeof(al) * 0);
}

static void testa_espec(void) {
  tira_const<const int>::tipo a = 1;
  tira_const<int>::tipo b = 2;
  e_ponteiro<char*>::alvo c = 'x';
  se<true, int>::tipo d = 4;
  Dois<char, char> d0;
  Dois<char, int> d1;
  Dois<int, char> d2;
  Dois<char, char*> d3;
  Dois<Vetor<char>, char> d4;
  char buf[4];
  const char* cp = "x";
  int i = 0;
  const int ci = 0;
  signed char sc = 1;
  unsigned char uc = 1;
  wchar_t wc = 1;
  unsigned short us = 1;
  buf[0] = 0;
  a = 5;
  CHECK(5, a + b - 2);
  CHECK(1, tira_const<const int>::tinha);
  CHECK(0, tira_const<int>::tinha);
  CHECK(4, sizeof(a));
  CHECK(1, (iguais<int, int>::valor));
  CHECK(0, (iguais<int, long>::valor));
  CHECK(0, (iguais<int, const int>::valor));
  CHECK(1, (iguais<Vetor<int>, Vetor<int> >::valor));
  CHECK(0, (iguais<char, signed char>::valor));
  CHECK(1, e_ponteiro<int*>::valor);
  CHECK(0, e_ponteiro<int>::valor);
  CHECK(1, e_ponteiro<const char*>::valor);
  CHECK(1, sizeof(c));
  CHECK(1, e_ref<int&>::valor);
  CHECK(0, e_ref<int>::valor);
  CHECK(4, d);
  CHECK(1, e_inteiro<char>::valor);
  CHECK(2, e_inteiro<signed char>::valor);
  CHECK(3, e_inteiro<unsigned char>::valor);
  CHECK(4, e_inteiro<wchar_t>::valor);
  CHECK(5, e_inteiro<int>::valor);
  CHECK(6, e_inteiro<long>::valor);
  CHECK(0, e_inteiro<double>::valor);
  CHECK(0, d0.qual());
  CHECK(1, d1.qual());
  CHECK(2, d2.qual());
  CHECK(3, d3.qual());
  CHECK(4, d4.qual());
  CHECK(1, tipo_de(buf));
  CHECK(2, tipo_de(cp));
  CHECK(2, tipo_de("abc") + 0 * tipo_de(buf));
  CHECK(1, tipo_ref(i));
  CHECK(2, tipo_ref(ci));
  CHECK(2, tipo_ref(5));
  CHECK(1, letra('a'));
  CHECK(2, letra(sc));
  CHECK(3, letra(uc));
  CHECK(4, letra(wc));
  CHECK(5, letra(us));
  CHECK(4, letra(L'a'));
}

int main(void) {
  testa_espec();
  testa_pacotes();
  /* funcoes */
  CHECK(7, maior(3, 7));
  CHECK(9, maior(9, 2));
  CHECK(1, maior(2.5, 1.5) == 2.5);
  CHECK(8, maior<long long>(3, 8));
  CHECK(9, maior(4, 9, 6));
  {
    int a = 1, b = 2;
    double x = 1.5, y = 2.5;
    const char* p = "p";
    const char* q = "q";
    Texto t1("abc"), t2("abd");
    int vi[4] = { 1, 2, 3, 4 };
    double vd[3] = { 0.5, 1.5, 2.0 };
    troca(a, b);
    troca(x, y);
    troca(p, q);
    CHECK(2, a);
    CHECK(1, b);
    CHECK(1, x == 2.5);
    CHECK('q', p[0]);
    CHECK(1, maior(t1, t2) == t2);
    CHECK(108, tamanhos('a', 1.0));
    CHECK(401, tamanhos(1, 'a'));
    CHECK(10, soma_vet(vi, 4));
    CHECK(4, (int)soma_vet(vd, 3));
    CHECK(44, converte<unsigned char>(300));
    CHECK(300, converte<int>(300));
  }

  /* classe */
  {
    Vetor<int> v;
    Vetor<double> vd;
    Vetor<const char*> vs;
    int i;
    for (i = 0; i < 10; i++) v.push(i * i);
    vd.push(1.5);
    vd.push(2.5);
    vs.push("um");
    vs.push("dois");
    CHECK(10, v.size());
    CHECK(81, v[9]);
    CHECK(16, v[4]);
    v[4] = 5;
    CHECK(5, v[4]);
    CHECK(81, v.ultimo());
    CHECK(4, (int)(vd[0] + vd[1]));
    CHECK(4, strlen(vs[1]));
    CHECK(10, Vetor<int>::criados);
    CHECK(2, Vetor<double>::criados);
    CHECK(285 - 16 + 5, soma(v));
    CHECK(4, (int)soma(vd));
    CHECK(2, conta(vs));
    {
      Vetor<int> c = v;          /* construtor de copia da instancia */
      Vetor<int> e;
      Vetor<int>::iterator it = c.begin();
      Vetor<int>::valor um = 1;
      c[0] = 100;
      CHECK(0, v[0]);
      CHECK(100, *it);
      CHECK(1, um);
      e = c;
      CHECK(10, e.size());
      CHECK(100, e[0]);
      CHECK(5, vivos);
    }
    CHECK(3, vivos);
    {
      int total = 0;
      for (int x : v) total += x;
      CHECK(285 - 16 + 5, total);
      for (auto& x : v) x = 1;
      CHECK(10, soma(v));
    }
  }
  CHECK(0, vivos);

  /* dois parametros, valor como parametro, instancias aninhadas */
  {
    Par<int, double> p(3, 4.5);
    Par<int, Texto> q(7, "sete");
    Par<int, int> r = faz_par(1, 2);
    Par<Par<int, int>, int> s(r, 9);
    Fixo<int> f4;
    Fixo<char, 10> f10;
    Fixo<double, 2> f2;
    Vetor<Vetor<int>> vv;
    Vetor<int> linha;
    CHECK(3, p.um);
    CHECK(4, (int)p.dois);
    CHECK(7, q.um);
    CHECK(0, strcmp(q.dois.s, "sete"));
    CHECK(1, r.um);
    CHECK(2, r.dois);
    CHECK(1, r == faz_par(1, 2));
    CHECK(0, r == faz_par(1, 3));
    CHECK(2, s.um.dois);
    CHECK(9, s.dois);
    CHECK(4, f4.tam());
    CHECK(16, f4.bytes());
    CHECK(10, f10.tam());
    CHECK(10, sizeof(f10));
    CHECK(16, sizeof(f2));
    f4[3] = 33;
    CHECK(33, f4.v[3]);
    linha.push(1);
    linha.push(2);
    vv.push(linha);
    linha.push(3);
    vv.push(linha);
    CHECK(2, vv.size());
    CHECK(2, vv[0].size());
    CHECK(3, vv[1].size());
    CHECK(3, vv[1][2]);
    CHECK(1, vv[0].d != vv[1].d);
  }
  CHECK(0, vivos);

  /* tipo de dentro do parametro, heranca, objeto com membros de template */
  {
    Vetor<int> v;
    Leitor<Vetor<int>> l;
    Pilha<int> p;
    Caixa cx;
    v.push(42);
    CHECK(42, l.primeiro(v));
    CHECK(42, *l.comeco(v));
    p.push(1);
    p.push(2);
    p.push(3);
    CHECK(3, p.size());
    CHECK(3, p.pop());
    CHECK(2, p.pop());
    CHECK(0, p.vazia());
    CHECK(1, p.pop());
    CHECK(1, p.vazia());
    cx.nums.push(5);
    cx.rotulo.um = 8;
    {
      Caixa outra = cx;
      outra.nums.push(6);
      CHECK(1, cx.nums.size());
      CHECK(2, outra.nums.size());
      CHECK(8, outra.rotulo.um);
    }
  }
  CHECK(0, vivos);

  if (fails) {
    printf("%d de %d falharam\n", fails, count);
    return 1;
  }
  printf("ok %d\n", count);
  return 0;
}
