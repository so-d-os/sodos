#include <map>
#include <string>
#include <stdio.h>
int main() {
  std::map<std::string, std::string, std::less<>> m;
  m["b"] = "2";
  m["a"] = "1";
  auto it = m.find("a");
  printf("%d %s %s\n", (int)m.size(), it->second.c_str(), m.begin()->first.c_str());
  return 0;
}
