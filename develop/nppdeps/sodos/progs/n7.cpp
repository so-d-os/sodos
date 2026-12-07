#include <vector>
#include <string>
#include <stdio.h>
int main() {
  std::vector<std::string> v;
  v.push_back("abc");
  v.push_back(std::string("de"));
  printf("%d %s %s\n", (int)v.size(), v[0].c_str(), v[1].c_str());
  return 0;
}
