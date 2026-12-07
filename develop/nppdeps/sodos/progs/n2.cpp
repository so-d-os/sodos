#include <vector>
#include <memory>
#include <stdio.h>
void f(std::string &string, int n);
int main() {
  int a[3] = {1, 2, 3};
  std::vector<int> v;
  v.assign(a, a + 3);
  std::unique_ptr<int> p = std::make_unique<int>(7);
  auto q = std::make_unique<char[]>(10);
  q[0] = 'x';
  printf("%d %d %d %c\n", (int)v.size(), v[2], *p, q[0]);
  return 0;
}
