#include <map>
#include <string>
#include <stdio.h>
int main() {
  std::map<int, int> m;
  m[2] = 20; m[1] = 10; m[3] = 30;
  std::map<int, int>::iterator it = m.begin();
  printf("a %d\n", it->first);
  ++it;
  printf("b %d\n", it->first);
  it++;
  printf("c %d %d\n", it->first, (int)(it != m.end()));
  ++it;
  printf("d %d\n", (int)(it == m.end()));
  for (std::map<int, int>::iterator i = m.begin(); i != m.end(); ++i) printf("%d=%d ", i->first, i->second);
  printf("\n");
  for (auto& kv : m) printf("%d=%d ", kv.first, kv.second);
  printf("\n");
  std::map<int, std::string> s;
  s[1] = "um";
  std::string& r = s[2];
  r = "dois";
  printf("%d %s %s\n", (int)s.size(), s[1].c_str(), s.find(2)->second.c_str());
  return 0;
}
