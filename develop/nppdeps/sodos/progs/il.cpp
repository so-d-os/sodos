#include <vector>
#include <string>
#include <string_view>
#include <map>
#include <algorithm>
#include <initializer_list>
#include <stdio.h>
enum class Keys { nada = 0, baixo = 300 };
constexpr Keys Key(char c) noexcept { return static_cast<Keys>(c); }
struct Cmd { Keys key; int mod; int msg; };
const Cmd MapDefault[] = { {Keys::baixo, 0, 1}, {Key('['), 2, 3}, {Key('a'), 4, 5}, {Keys::nada, 0, 0} };
constexpr unsigned KeyFromString(std::string_view s) noexcept { unsigned k = 0; for (const unsigned char uc : s) k = k * 0x100 + uc; return k; }
constexpr unsigned chaveCrLf = KeyFromString("\r\n");
constexpr double um = 1.0 / 1'000'000;
constexpr double minimo = um / 100;
static int soma(std::initializer_list<int> l) { int s = 0; for (int x : l) s += x; return s; }
struct Reg { std::vector<const char*> v; void junta(std::initializer_list<const char*> l) { for (const char* p : l) v.push_back(p); } };
int main() {
  std::vector<int> v = {5, 1, 4};
  std::vector<std::string> nomes{"um", "dois", "tres"};
  std::map<int, int> m = { {1, 10}, {2, 20} };
  Reg r;
  r.junta({ "a", "b", "c" });
  size_t menor = std::min<size_t>({ 9, 3, 7 });
  printf("%d %d %u %d %d %d %d %d %d %d %d\n", (int)MapDefault[1].key, MapDefault[2].msg, chaveCrLf, (int)(minimo * 1e9), soma({1, 2, 3}),
         (int)v.size(), v[2], (int)nomes.size() + (int)nomes[1].size(), m[2], (int)r.v.size(), (int)menor);
  return 0;
}
