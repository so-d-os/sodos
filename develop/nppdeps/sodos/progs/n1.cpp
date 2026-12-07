#include <string_view>
#include <string>
#include <stdio.h>
static bool eq(std::string_view a, std::string_view b) {
  if (a.length() != b.length()) return false;
  for (size_t i = 0; i < a.length(); i++) if (a[i] != b[i]) return false;
  return true;
}
int main() {
  std::string_view v("hello");
  printf("%d %d %c %c\n", (int)v.size(), (int)eq(v, "hello"), v.front(), v[1]);
  return 0;
}
