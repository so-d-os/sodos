int printf(const char*, ...);
template <class It, class F> static int conta_se(It a, It b, F f) { int n = 0; for (; a != b; ++a) if (f(*a)) n++; return n; }
template <class F> static int aplica(F f, int x) { return f(x); }
static auto dobro(int x) { return x * 2; }
struct Pt { int x, y; };
struct Caixa {
  int base;
  int soma(int k) const { return base + k; }
  int usa(int n) {
    auto f = [this, n](int v) { return soma(v) + base + n; };
    auto g = [=](int v) { return soma(v) * 2 + this->base; };
    auto h = [&](int v) { base += v; return base; };
    return f(1) + g(2) + h(10);
  }
};
int main() {
  int v[5] = {1, 5, 8, 3, 9};
  int lim = 4;
  int total = 0;
  auto maior = [lim](int x) { return x > lim; };
  auto acum = [&total](int x) { total += x; return total; };
  auto pt = [](int a, int b) -> Pt { Pt p; p.x = a; p.y = b; return p; };
  auto ini = [k = lim * 10](int x) { return x + k; };
  auto mut = [c = 0]() mutable { return ++c; };
  auto nada = [] {};
  Caixa cx; cx.base = 3;
  int a = conta_se(v, v + 5, maior);
  int b = conta_se(v, v + 5, [](int x) noexcept { return x % 2 == 1; });
  acum(4); acum(6);
  mut(); mut();
  nada();
  printf("%d %d %d %d %d %d %d %d %d\n", a, b, total, pt(2, 3).x + pt(2, 3).y, ini(1), mut(), aplica([=](int z) { return z + lim; }, 10),
         cx.usa(100), dobro(21));
  return 0;
}
