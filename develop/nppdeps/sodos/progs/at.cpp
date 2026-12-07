#include <atomic>
#include <chrono>
#include <forward_list>
#include <stdio.h>
std::atomic<bool> sair{ false };
static int soma(std::atomic<unsigned>& n) { return (int)n.fetch_add(2); }
int main() {
  std::atomic<unsigned> i = 0;
  std::atomic<int> k(5);
  soma(i); soma(i);
  k++; ++k; k += 3;
  sair = true;
  std::forward_list<int> fl;
  fl.push_front(3); fl.push_front(4);
  std::chrono::milliseconds ms(1500);
  std::chrono::seconds s = std::chrono::duration_cast<std::chrono::seconds>(ms);
  printf("%u %d %d %d %d %d\n", (unsigned)i, (int)k, (int)sair.load(), fl.front(), (int)ms.count(), (int)s.count());
  return 0;
}
