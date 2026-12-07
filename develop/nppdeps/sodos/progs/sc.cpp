#include <string>
#include <functional>
#include <map>
#include <stdio.h>
int main() {
  std::string a("a"), b("b");
  printf("%d %d %d %d %d\n", (int)(a < b), (int)(b < a), (int)(a == a), (int)(a.compare(b) < 0), (int)(a < "b"));
  std::less<> lt;
  std::less<std::string> ls;
  printf("%d %d %d %d\n", (int)lt(a, b), (int)lt(b, a), (int)ls(a, b), (int)ls(b, a));
  std::map<std::string, int> m;
  m["b"] = 2; m["a"] = 1; m["c"] = 3;
  printf("%d %s %d %d\n", (int)m.size(), m.begin()->first.c_str(), m["a"], m.find("c")->second);
  for (auto& kv : m) printf("%s=%d ", kv.first.c_str(), kv.second);
  printf("\n");
  return 0;
}
