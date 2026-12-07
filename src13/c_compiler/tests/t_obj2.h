/* t_obj2.h - segunda parte do t_obj.cpp: copia, valor e temporarios.
 * Str e dona de um buffer do malloc: qualquer copia de bytes sem construtor
 * de copia, ou destrutor a mais ou a menos, aparece em str_vivas. */
static int str_vivas;
static int str_copias;

class Str {
public:
  char* p;
  int n;
  Str() : p(0), n(0) { poe(""); str_vivas++; }
  Str(const char* s) : p(0), n(0) { poe(s); str_vivas++; }
  Str(const Str& o) : p(0), n(0) { poe(o.p); str_vivas++; str_copias++; }
  ~Str() {
    free(p);
    p = 0;
    str_vivas--;
  }
  void poe(const char* s) {
    if (p) free(p);
    n = (int)strlen(s);
    p = (char*)malloc(n + 1);
    strcpy(p, s);
  }
  Str& operator=(const Str& o) {
    if (this != &o) poe(o.p);
    return *this;
  }
  Str operator+(const Str& o) const {
    Str r;
    char* t = (char*)malloc(n + o.n + 1);
    strcpy(t, p);
    strcat(t, o.p);
    r.poe(t);
    free(t);
    return r;
  }
  bool operator==(const Str& o) const { return strcmp(p, o.p) == 0; }
  int len() const { return n; }
  operator int() const { return n; }
};

static int tam(Str s) { return s.len(); }            /* por valor */
static int tam_ref(const Str& s) { return s.len(); } /* por referencia */
static Str dobra(Str s) { return s + s; }
static Str faz(const char* a) {
  Str s(a);
  return s;
}
static Str escolhe(int qual, const Str& a, const Str& b) {
  if (qual) return a;
  return b;
}
static int soma_int(int a, int b) { return a + b; }

/* classe com objetos membro e nada declarado: copia e atribuicao do cc */
struct Pessoa {
  Str nome;
  Str cidade;
  int idade;
};

struct Grupo {
  Pessoa chefe;
  int notas[4];
  int ativo;
};

class Dupla {
public:
  Str a;
  Str b;
  Dupla(const char* x, const char* y) : a(x), b(y) {}
};

/* copia de derivada para base nao leva a vtable da derivada */
struct Animal {
  virtual int som() { return 1; }
};
struct Gato : public Animal {
  int som() override { return 2; }
};
static int som_valor(Animal a) { return a.som(); }

static void testa_copia(void) {
  CHECK(0, str_vivas);
  {
    Str a("abc");
    Str b = a;          /* construtor de copia */
    Str c(a);
    Str d;
    CHECK(4, str_vivas);
    CHECK(2, str_copias);
    CHECK(1, a.p != b.p);
    CHECK(1, b == a);
    d = a;              /* operator= */
    CHECK(1, d == c);
    CHECK(1, d.p != a.p);
    b.poe("xy");
    CHECK(3, a.len());
    CHECK(2, b.len());
  }
  CHECK(0, str_vivas);

  /* por valor e por referencia */
  {
    Str a("hello");
    str_copias = 0;
    CHECK(5, tam(a));
    CHECK(1, str_copias);
    CHECK(1, str_vivas);
    CHECK(5, tam_ref(a));
    CHECK(1, str_copias);
    CHECK(3, tam(Str("abc")));     /* temporario: vai direto, sem copia */
    CHECK(1, str_copias);
    CHECK(1, str_vivas);
    CHECK(4, tam("wxyz"));         /* conversao pelo construtor */
    CHECK(2, tam_ref("ab"));
    CHECK(1, str_vivas);
  }
  CHECK(0, str_vivas);

  /* retorno por valor */
  {
    Str a = faz("um");
    Str b = dobra(a);
    Str c = a + b;
    Str d = escolhe(1, a, b);
    Str e = escolhe(0, a, b);
    CHECK(2, a.len());
    CHECK(4, b.len());
    CHECK(6, c.len());
    CHECK(0, strcmp(c.p, "umumum"));
    CHECK(1, d == a);
    CHECK(1, e == b);
    CHECK(5, str_vivas);
    a = a + "!";                   /* temporarios dentro da expressao */
    CHECK(0, strcmp(a.p, "um!"));
    CHECK(5, str_vivas);
    CHECK(9, (a + b + "xy").len());
    CHECK(5, str_vivas);
    CHECK(8, tam(dobra(b)));
    CHECK(5, str_vivas);
    faz("solto");                  /* valor ignorado: destruido na hora */
    CHECK(5, str_vivas);
    if (faz("x") == Str("x")) CHECK(1, 1);
    else CHECK(0, 1);
    CHECK(5, str_vivas);
  }
  CHECK(0, str_vivas);

  /* temporario criado so as vezes */
  {
    Str a("a");
    int i;
    int n = 0;
    for (i = 0; i < 4; i++) {
      if (i > 1 && tam(a + "bc") == 3) n++;
      n += (i == 0) ? tam(Str("12345")) : 0;
      n += (i == 3 || faz("zz") == a) ? 100 : 0;
    }
    CHECK(2 + 5 + 100, n);
    CHECK(1, str_vivas);
    {
      const Str& r = faz("vive ate o fim do bloco");
      CHECK(23, r.len());
      CHECK(2, str_vivas);
    }
    CHECK(1, str_vivas);
  }
  CHECK(0, str_vivas);

  /* operator tipo() como argumento e retorno convertido */
  {
    Str a("12345");
    Str b = "da conversao";
    CHECK(8, soma_int(a, 3));
    CHECK(12, b.len());
  }
  CHECK(0, str_vivas);

  /* classe com objetos membro: construtor de copia do cc */
  {
    Pessoa p;
    p.nome = "Ana";
    p.cidade = "Recife";
    p.idade = 30;
    {
      Pessoa q = p;
      Dupla d("x", "yy");
      Dupla e = d;
      CHECK(8, str_vivas);
      CHECK(1, q.nome.p != p.nome.p);
      CHECK(1, q.nome == p.nome);
      CHECK(30, q.idade);
      q.nome = "Bia";
      CHECK(0, strcmp(p.nome.p, "Ana"));
      {
        Pessoa r;
        Grupo g1;
        Grupo g2;
        r = p;                     /* operator= escrito pelo cc */
        CHECK(1, r.nome.p != p.nome.p);
        CHECK(1, r.cidade == p.cidade);
        CHECK(30, r.idade);
        g1.chefe.nome = "Caio";
        g1.notas[2] = 77;
        g1.ativo = 1;
        g2 = g1;
        CHECK(1, g2.chefe.nome == g1.chefe.nome);
        CHECK(1, g2.chefe.nome.p != g1.chefe.nome.p);
        CHECK(77, g2.notas[2]);
        CHECK(1, g2.ativo);
      }
      CHECK(2, e.b.len());
      CHECK(1, e.a.p != d.a.p);
    }
    CHECK(2, str_vivas);
  }
  CHECK(0, str_vivas);

  /* copia de derivada para base */
  {
    Gato g;
    Animal a = g;
    Animal* pa = &g;
    CHECK(1, a.som());
    CHECK(2, pa->som());
    CHECK(1, som_valor(g));
  }
}
