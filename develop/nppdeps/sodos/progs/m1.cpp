#include <iterator>
#include <algorithm>
#include <stdio.h>
static const int tab[] = {1, 5, 9, 12};
static bool menor(const char* a, const char* b) { return a[0] < b[0]; }
int main() {
  const int* e = std::end(tab);
  const int* p = std::lower_bound(tab, std::end(tab), 6);
  const char* w[3] = {"c", "a", "b"};
  std::sort(w, w + 3, menor);
  printf("%d %d %s%s%s\n", (int)(e - tab), *p, w[0], w[1], w[2]);
  return 0;
}
