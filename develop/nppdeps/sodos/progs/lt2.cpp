#include <string>
#include <stdio.h>
int main() {
  std::string a("a");
  const char* pb = "b";
  printf("%d %d %d\n", (int)(pb < a), (int)("b" < a), (int)(pb > a));
  return 0;
}
