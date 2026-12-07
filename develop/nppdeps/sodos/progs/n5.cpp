#include <memory>
#include <stdio.h>
int main() {
  printf("a\n");
  std::unique_ptr<int> p(new int(7));
  printf("b %d\n", *p);
  std::unique_ptr<int> p2 = std::make_unique<int>(8);
  printf("c %d\n", *p2);
  std::unique_ptr<char[]> q(new char[10]);
  q[0] = 'x';
  printf("d %c\n", q[0]);
  auto r = std::make_unique<char[]>(10);
  r[0] = 'y';
  printf("e %c\n", r[0]);
  return 0;
}
