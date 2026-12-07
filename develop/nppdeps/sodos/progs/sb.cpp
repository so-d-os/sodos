#include <map>
#include <set>
#include <string>
#include <utility>
#include <stdio.h>
enum class El { a, b, c, d };
struct Pt { int x, y; };
static std::pair<int, int> par() { return {3, 4}; }
int main() {
  std::map<int, std::string> m;
  m[1] = "um"; m[2] = "dois";
  int soma = 0, letras = 0;
  for (auto &[chave, valor] : m) { soma += chave; letras += (int)valor.size(); }
  for (const auto &[k, v] : m) soma += k * 10;
  auto [p, q] = par();
  Pt pt{5, 6};
  auto &[px, py] = pt;
  px = 50;
  std::set<El> s;
  s.insert({ El::a, El::c, El::d });
  s.insert(El::c);
  printf("%d %d %d %d %d %d\n", soma, letras, p + q, pt.x + py, (int)s.size(), (int)s.count(El::b));
  return 0;
}
