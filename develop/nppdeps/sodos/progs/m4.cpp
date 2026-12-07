#include <map>
#include <stdio.h>
template <class T> struct Mostra;
int main() {
  std::map<int, int> m;
  m[2] = 20;
  m[1] = 10;
  std::map<int, int>::iterator it = m.find(1);
  printf("%d\n", (int)m.size());
  printf("%d\n", (*it).second);
  printf("%d\n", it.operator->()->second);
  printf("%d\n", it->second);
  return 0;
}
