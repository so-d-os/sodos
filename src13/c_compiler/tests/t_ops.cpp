/* C++ etapa 2: sobrecarga de operadores e for (x : v). */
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

struct Vec2 {
  int x;
  int y;
  Vec2() : x(0), y(0) {}
  Vec2(int a, int b) : x(a), y(b) {}
  Vec2 operator+(const Vec2& o) const { return Vec2(x + o.x, y + o.y); }
  Vec2 operator-(const Vec2& o) const { return Vec2(x - o.x, y - o.y); }
  Vec2 operator*(int k) const { return Vec2(x * k, y * k); }
  Vec2 operator-() const { return Vec2(-x, -y); }
  bool operator==(const Vec2& o) const { return x == o.x && y == o.y; }
  bool operator!=(const Vec2& o) const { return !(*this == o); }
  bool operator<(const Vec2& o) const { return x + y < o.x + o.y; }
  bool operator>(const Vec2& o) const { return o < *this; }
  bool operator!() const { return x == 0 && y == 0; }
  Vec2& operator+=(const Vec2& o) { x += o.x; y += o.y; return *this; }
  Vec2& operator*=(int k);
  Vec2& operator++() { x++; y++; return *this; }
  Vec2 operator++(int) { Vec2 old = *this; x++; y++; return old; }
  int& operator[](int i) { return i == 0 ? x : y; }
  int operator()(int a, int b) const { return x * a + y * b; }
  int soma() const { return x + y; }
};

Vec2& Vec2::operator*=(int k) {
  x *= k;
  y *= k;
  return *this;
}

/* operadores soltos */
Vec2 operator*(int k, const Vec2& v) { return Vec2(v.x * k, v.y * k); }
int operator%(const Vec2& a, const Vec2& b) { return a.x * b.x + a.y * b.y; }

/* texto com atribuicao, comparacao e indice */
class Texto {
public:
  char buf[32];
  int n;
  Texto() : n(0) { buf[0] = 0; }
  Texto(const char* s) : n(0) { poe(s); }
  void poe(const char* s) {
    n = (int)strlen(s);
    strcpy(buf, s);
  }
  Texto& operator=(const char* s) { poe(s); return *this; }
  Texto& operator+=(const char* s) { strcat(buf, s); n = (int)strlen(buf); return *this; }
  Texto& operator+=(char c) { buf[n++] = c; buf[n] = 0; return *this; }
  Texto& operator<<(const char* s) { return *this += s; }
  Texto& operator<<(int v) {
    char t[16];
    sprintf(t, "%d", v);
    return *this += t;
  }
  bool operator==(const char* s) const { return strcmp(buf, s) == 0; }
  char operator[](int i) const { return buf[i]; }
  const char* c_str() const { return buf; }
};

/* ponteiro esperto e iterador */
struct Caixa {
  int valor;
  int dobro() { return valor * 2; }
};

class Dono {
public:
  Caixa* p;
  Dono(Caixa* q) : p(q) {}
  Caixa* operator->() { return p; }
  Caixa& operator*() { return *p; }
};

class Lista {
public:
  int v[8];
  int n;
  Lista() : n(0) {}
  void poe(int x) { v[n++] = x; }
  int* begin() { return v; }
  int* end() { return v + n; }
};

/* iterador de classe: operator!=, ++ e * */
struct Passo {
  int atual;
  Passo(int a) : atual(a) {}
  bool operator!=(const Passo& o) const { return atual != o.atual; }
  Passo& operator++() { atual += 2; return *this; }
  int operator*() const { return atual; }
};

struct Pares {
  int ate;
  Pares(int a) : ate(a) {}
  Passo begin() { return Passo(0); }
  Passo end() { return Passo(ate); }
};

int main(void) {
  {
    Vec2 a(1, 2);
    Vec2 b(10, 20);
    Vec2 c = a + b;
    Vec2 d = b - a;
    Vec2 e = a * 3;
    Vec2 f = -a;
    Vec2 g = a + b + c;
    Vec2 h = 2 * a;
    Vec2 z;
    CHECK(11, c.x);
    CHECK(22, c.y);
    CHECK(9, d.x);
    CHECK(18, d.y);
    CHECK(3, e.x);
    CHECK(6, e.y);
    CHECK(-1, f.x);
    CHECK(22, g.x);
    CHECK(44, g.y);
    CHECK(2, h.x);
    CHECK(4, h.y);
    CHECK(50, a % b);
    CHECK(1, a == a);
    CHECK(0, a == b);
    CHECK(1, a != b);
    CHECK(1, a < b);
    CHECK(0, a > b);
    CHECK(1, b > a);
    CHECK(1, !z);
    CHECK(0, !a);
    CHECK(1, (a + b) == c);
    a += b;
    CHECK(11, a.x);
    a *= 2;
    CHECK(22, a.x);
    CHECK(44, a.y);
    ++a;
    CHECK(23, a.x);
    {
      Vec2 velho = a++;
      CHECK(23, velho.x);
      CHECK(24, a.x);
    }
    a[0] = 5;
    a[1] = 7;
    CHECK(5, a.x);
    CHECK(7, a[1]);
    a[0] += 10;
    CHECK(15, a.x);
    CHECK(15 * 2 + 7 * 3, a(2, 3));
    CHECK(36, (a + a + a).soma() - 30);
    if (a == b) CHECK(0, 1);
    else CHECK(1, 1);
  }
  {
    Texto t;
    Texto u("oi");
    Texto w = "ola";
    t = "abc";
    CHECK(3, t.n);
    CHECK(1, t == "abc");
    CHECK(0, t == "abd");
    CHECK('b', t[1]);
    t += "de";
    t += 'f';
    CHECK(6, t.n);
    CHECK(1, t == "abcdef");
    t << "-" << 42 << "!";
    CHECK(1, t == "abcdef-42!");
    CHECK(2, u.n);
    CHECK(1, w == "ola");
    CHECK(10, strlen(t.c_str()));
  }
  {
    Caixa cx;
    Dono d(&cx);
    cx.valor = 21;
    CHECK(21, d->valor);
    CHECK(42, d->dobro());
    d->valor = 5;
    CHECK(5, cx.valor);
    (*d).valor = 6;
    CHECK(6, cx.valor);
    CHECK(12, (*d).dobro());
  }
  {
    int vet[5] = { 1, 2, 3, 4, 5 };
    int total = 0;
    Lista l;
    Pares pares(10);
    for (int v : vet) total += v;
    CHECK(15, total);
    for (auto& r : vet) r *= 2;
    CHECK(4, vet[1]);
    CHECK(10, vet[4]);
    total = 0;
    for (auto v : vet) {
      if (v == 6) continue;
      if (v == 10) break;
      total += v;
    }
    CHECK(2 + 4 + 8, total);
    l.poe(7);
    l.poe(8);
    l.poe(9);
    total = 0;
    for (int v : l) total += v;
    CHECK(24, total);
    for (int& r : l) r = r + 1;
    CHECK(8, l.v[0]);
    CHECK(10, l.v[2]);
    total = 0;
    for (auto v : pares) total += v;   /* 0 2 4 6 8 */
    CHECK(20, total);
  }

  if (fails) {
    printf("%d de %d falharam\n", fails, count);
    return 1;
  }
  printf("ok %d\n", count);
  return 0;
}
