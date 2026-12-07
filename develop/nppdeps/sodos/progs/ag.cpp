#include <string>
#include <map>
#include <stdio.h>
namespace A::B { namespace Plat { int Tam() { return 9; } } }
using namespace A::B;
struct SizeMax { unsigned size = 0; unsigned maxValue = 0; };
static SizeMax elem(unsigned v) { unsigned i = 1; return { i, v * 2 }; }
struct Sel { std::string selection; int topLine = 0; };
struct Hist { int idx = 0; std::map<int, Sel> pilha; };
int main() {
  SizeMax a = elem(7);
  SizeMax b{3, 4};
  SizeMax c = {5};
  Hist h;
  std::string s("abc");
  h.pilha[2] = { s, 11 };
  h.pilha[3] = { "longo demais para caber no espaco curto da string", 12 };
  Sel t{ s };
  printf("%u %u %u %u %s %d %d %d %d %d\n", a.size + a.maxValue, b.maxValue, c.size, c.maxValue, h.pilha[2].selection.c_str(),
         h.pilha[2].topLine, (int)h.pilha[3].selection.size(), h.pilha[3].topLine, t.topLine + (int)t.selection.size(), Plat::Tam());
  return 0;
}
