#include <utility>
#include <stdio.h>
struct P { int v; P(int x) : v(x) {} };
int main(void) {
  std::pair<int, char> a(3, 'x');
  std::pair<int, char> b = std::make_pair(4, 'y');
  std::pair<int, P> c(1, P(9));
  int x = 1, y = 2;
  std::swap(x, y);
  std::pair<int, char> d = a;
  d.first = 10;
  printf("%d %c %d %c %d %d %d %d %d %d\n", a.first, a.second, b.first, b.second, c.second.v, x, y, d.first,
         (int)(a < b), (int)(a == d));
  printf("%d\n", std::move(x) + std::forward<int>(y));
  return 0;
}
