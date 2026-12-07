#include <string>
#include <vector>
#include <stdio.h>
int main(void) {
  std::string s("abc");
  std::vector<int> v;
  s += "def";
  v.push_back(3);
  v.push_back(4);
  printf("%s %d %d %d\n", s.c_str(), (int)s.size(), (int)v.size(), v[0] + v[1]);
  return 0;
}
