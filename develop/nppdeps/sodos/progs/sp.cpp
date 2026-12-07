#include <memory>
#include <mutex>
#include <stdio.h>
struct Img { int w; Img(int x) : w(x) {} };
struct Surf { int k; };
struct Auto { Surf* s; Auto(Surf* p) : s(p) {} Surf* operator->() const { return s; } operator Surf*() const { return s; } };
static int usa(Surf& s) { return s.k; }
struct Pos { int p, v; Pos(int a = 0, int b = 0) : p(a), v(b) {} };
struct Seg { Pos a, b; Seg(Pos x, Pos y) : a(x), b(y) {} };
struct Guarda { std::mutex mutex; int n = 0; void f() { std::unique_lock<std::mutex> guard(mutex, std::defer_lock); guard.lock(); n++; } };
int main() {
  std::shared_ptr<Img> a = std::make_shared<Img>(4);
  std::shared_ptr<Img> b;
  b = a;
  std::shared_ptr<Img> c = std::move(a);
  printf("%d %d %d\n", b->w, (int)b.use_count(), (int)(a.get() == nullptr));
  b.reset();
  printf("%d %d\n", (int)c.use_count(), (int)(b == nullptr));
  Surf su; su.k = 9;
  Auto au(&su);
  int fim = 5, esp = 2;
  const Seg faixa(Pos(fim), Pos(fim, esp));
  Guarda g; g.f();
  printf("%d %d %d\n", usa(*au), faixa.a.p + faixa.b.v, g.n);
  return 0;
}
