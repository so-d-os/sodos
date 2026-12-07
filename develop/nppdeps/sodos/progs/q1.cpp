#include <memory>
#include <iterator>
#include <stdio.h>
namespace Sci::Plat { namespace Platform { int Tam() { return 9; } } }
namespace Sci::Plat { int usa() { return Platform::Tam(); } }
struct IDec { virtual ~IDec() {} virtual int v() = 0; };
template <class P> struct Dec : IDec { P p; Dec(P x) : p(x) {} int v() override { return (int)p; } };
static std::unique_ptr<IDec> cria(int k) { return std::make_unique<Dec<long>>(k); }
int main() {
  char mapa[7];
  std::unique_ptr<IDec> d = cria(5);
  std::unique_ptr<const char[]> s(new char[4]());
  printf("%d %d %d %d\n", (int)std::size(mapa), d->v(), Sci::Plat::usa(), s[0]);
  return 0;
}
