#include <string_view>
#include <array>
#include <stdio.h>
int main() {
  constexpr std::string_view todos("Ayfi"
    " !abc");
  std::array<double, todos.length()> pos {};
  printf("%d %d\n", (int)pos.size(), (int)todos.size());
  return 0;
}
