#include <charconv>
#include <string_view>
#include <optional>
#include <memory>
#include <vector>
#include <stdio.h>
template <typename T> void ValueFromString(std::string_view &sv, T &value) {
  const std::from_chars_result res = std::from_chars(sv.data(), sv.data() + sv.size(), value);
  if (res.ec != std::errc{}) return;
  sv.remove_prefix(res.ptr - sv.data());
}
struct actPos { int act; size_t position; };
template <class T> static void limpa(T* ptr) { T emptyOne = {}; *ptr = std::move(emptyOne); }
struct IDec { virtual ~IDec() {} };
struct Dec : IDec { int k; };
int main() {
  std::string_view sv("123v45");
  long pos = 0; int vs = 0;
  ValueFromString(sv, pos);
  sv.remove_prefix(1);
  ValueFromString(sv, vs);
  std::optional<actPos> memory;
  memory = {3, 9};
  std::unique_ptr<int> u(new int(5)); int k = 8; int* p = &k;
  limpa(&u); limpa(&k); limpa(&p);
  std::vector<const IDec*> view;
  std::unique_ptr<Dec> d(new Dec());
  view.push_back(d.get());
  printf("%ld %d %d %d %d %d %d\n", pos, vs, (int)memory.has_value(), memory->act + (int)memory->position, (int)(u.get() == nullptr), k + (int)(p == nullptr), (int)view.size());
  return 0;
}
