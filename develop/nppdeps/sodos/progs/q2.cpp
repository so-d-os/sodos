#include <memory>
#include <stdio.h>
struct IDec { virtual ~IDec() {} virtual int v() { return 1; } };
struct Dec : IDec { int p; Dec(int x) : p(x) {} int v() override { return p; } };
int main() {
  std::unique_ptr<Dec> a(new Dec(5));
  std::unique_ptr<IDec> b(std::move(a));
  printf("%d %d\n", b->v(), (int)(a.get() == nullptr));
  return 0;
}
