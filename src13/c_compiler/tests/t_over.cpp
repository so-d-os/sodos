/* C++ etapa 1: sobrecarga, valor padrao, lista de inicializacao, virtual. */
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

/* ---- sobrecarga de funcao ---- */
int kind(int v) { return 1; }
int kind(const char* s) { return 2; }
int kind(double d) { return 3; }
int kind(int a, int b) { return 4; }
int kind() { return 5; }
int kind(unsigned char c) { return 6; }
int kind(long long v) { return 7; }

/* ---- valor padrao ---- */
int soma(int a, int b = 10, int c = 100);
int soma(int a, int b, int c) { return a + b + c; }

static int scale(int v, int k = 2) { return v * k; }

/* ---- classe com sobrecarga de metodo e de construtor ---- */
class Ponto {
public:
  int x;
  int y;
  Ponto() : x(0), y(0) {}
  Ponto(int v) : x(v), y(v) {}
  Ponto(int a, int b) : x(a), y(b) {}
  void set(int v) { x = v; y = v; }
  void set(int a, int b) { x = a; y = b; }
  int get() const { return x * 1000 + y; }
  int mais(int k = 1) const;
  int mais(const char* s) const;
};

int Ponto::mais(int k) const { return x + y + k; }
int Ponto::mais(const char* s) const { return (int)strlen(s); }

int kind(Ponto* p) { return 8; }
int area(Ponto& p) { return p.x * p.y; }

/* ---- virtual ---- */
static int mortos;

class Forma {
public:
  int id;
  Forma(int i) : id(i) {}
  virtual ~Forma() { mortos = mortos + 1; }
  virtual int area() const = 0;
  virtual int lados() const { return 0; }
  virtual int nome(int base) { return base + 1; }
  int dobro() { return area() * 2; }   /* chama o virtual pelo this */
};

class Ret : public Forma {
public:
  int w;
  int h;
  Ret(int a, int b) : Forma(1), w(a), h(b) {}
  ~Ret() { mortos = mortos + 10; }
  int area() const override { return w * h; }
  int lados() const override { return 4; }
};

class Quad : public Ret {
public:
  Quad(int l) : Ret(l, l) {}
  ~Quad() { mortos = mortos + 100; }
  int lados() const override { return 40; }
  int nome(int base) override { return Ret::nome(base) + 1000; }
};

class Tri : public Forma {
public:
  int b;
  int h;
  Tri(int bb, int hh) : Forma(2), b(bb), h(hh) {}
  int area() const override { return b * h / 2; }
  int lados() const override { return 3; }
};

static int total_area(Forma** v, int n) {
  int t = 0;
  int i;
  for (i = 0; i < n; i++) t += v[i]->area();
  return t;
}

static int por_ref(Forma& f) { return f.lados(); }

/* virtual sem construtor declarado: o cc escreve um */
class Bicho {
public:
  virtual int pes() { return 4; }
  virtual int voa() { return 0; }
};

class Ave : public Bicho {
public:
  int pes() { return 2; }       /* sem a palavra virtual: continua virtual */
  int voa() override { return 1; }
};

/* base sem virtual, derivada com: o ponteiro da vtable fica depois da base */
class Dado {
public:
  int a;
  int b;
  Dado() : a(7), b(9) {}
  int soma() { return a + b; }
};

class DadoV : public Dado {
public:
  int c;
  DadoV() : c(5) {}
  virtual int tudo() { return a + b + c; }
};

class DadoV2 : public DadoV {
public:
  int tudo() override { return DadoV::tudo() * 2; }
};

int main(void) {
  /* sobrecarga de funcao */
  CHECK(1, kind(42));
  CHECK(2, kind("oi"));
  CHECK(3, kind(1.5));
  CHECK(4, kind(1, 2));
  CHECK(5, kind());
  {
    unsigned char uc = 3;
    long long big = 1;
    short sh = 2;
    CHECK(6, kind(uc));
    CHECK(7, kind(big));
    CHECK(1, kind(sh));        /* short promove para int */
  }

  /* valor padrao */
  CHECK(111, soma(1));
  CHECK(103, soma(1, 2));
  CHECK(6, soma(1, 2, 3));
  CHECK(10, scale(5));
  CHECK(15, scale(5, 3));

  /* construtores e metodos sobrecarregados */
  {
    Ponto a;
    Ponto b(3);
    Ponto c(4, 5);
    Ponto* d = new Ponto(6, 7);
    Ponto* e = new Ponto;
    Ponto* f = new Ponto(9);
    CHECK(0, a.get());
    CHECK(3003, b.get());
    CHECK(4005, c.get());
    CHECK(6007, d->get());
    CHECK(0, e->get());
    CHECK(9009, f->get());
    a.set(2);
    CHECK(2002, a.get());
    a.set(1, 8);
    CHECK(1008, a.get());
    CHECK(10, a.mais());
    CHECK(14, a.mais(5));
    CHECK(4, a.mais("abcd"));
    CHECK(8, kind(d));
    CHECK(20, area(c));
    delete d;
    delete e;
    delete f;
  }

  /* virtual */
  {
    Ret r(3, 4);
    Tri t(6, 5);
    Quad* q = new Quad(5);
    Forma* v[3];
    Forma* p;
    v[0] = &r;
    v[1] = &t;
    v[2] = q;
    CHECK(12 + 15 + 25, total_area(v, 3));
    CHECK(4, v[0]->lados());
    CHECK(3, v[1]->lados());
    CHECK(40, v[2]->lados());
    CHECK(24, v[0]->dobro());
    CHECK(30, t.dobro());
    CHECK(6, v[0]->nome(5));      /* Forma::nome */
    CHECK(1006, v[2]->nome(5));   /* Quad::nome chama Ret::nome (o da Forma) */
    CHECK(3, por_ref(t));
    CHECK(40, por_ref(*q));
    CHECK(1, v[0]->id);
    CHECK(2, v[1]->id);
    p = q;
    mortos = 0;
    delete p;                     /* destrutor virtual: Quad, Ret, Forma */
    CHECK(111, mortos);
    mortos = 0;
  }
  CHECK(12, mortos);              /* r (Ret + Forma) e t (so Forma) sairam do bloco */

  {
    Bicho b;
    Ave a;
    Bicho* p = &a;
    Bicho* n = new Ave;
    CHECK(4, b.pes());
    CHECK(2, p->pes());
    CHECK(1, p->voa());
    CHECK(2, n->pes());
    CHECK(0, b.voa());
    delete n;
  }

  {
    DadoV d;
    DadoV2 d2;
    DadoV* p = &d2;
    Dado* base = &d2;
    CHECK(21, d.tudo());
    CHECK(42, p->tudo());
    CHECK(16, base->soma());      /* a base continua no offset 0 */
    CHECK(16, d.soma());
  }

  if (fails) {
    printf("%d de %d falharam\n", fails, count);
    return 1;
  }
  printf("ok %d\n", count);
  return 0;
}
