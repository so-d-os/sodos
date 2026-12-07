#include <string>
#include <stdio.h>
int main() {
  std::string a("a"), b("b");
  const char* pb = "b";
  printf("%d %d %d %d\n", a.compare("b"), a.compare(pb), a.compare(b), (int)(a.compare(pb) < 0));
  printf("%d %d\n", (int)(a < pb), (int)(a < "b"));
  printf("%d %d\n", (int)(a == "a"), (int)(a != "a"));
  return 0;
}
