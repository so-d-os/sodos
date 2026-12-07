#include <map>
#include <string>
#include <functional>
#include <stdio.h>
int main() {
  std::less<> lt;
  std::string a("a"), b("b");
  printf("%d %d %d %d\n", (int)lt(a, "b"), (int)lt("b", a), (int)lt("a", b), (int)lt(b, "a"));
  std::map<std::string, std::string, std::less<>> m;
  m["b"] = "2";
  m["a"] = "1";
  printf("%d %s %s\n", (int)m.size(), m["a"].c_str(), m["b"].c_str());
  auto i1 = m.find(a);
  printf("%d %s\n", (int)(i1 == m.end()), i1 == m.end() ? "-" : i1->second.c_str());
  auto i2 = m.find("a");
  printf("%d %s\n", (int)(i2 == m.end()), i2 == m.end() ? "-" : i2->second.c_str());
  return 0;
}
