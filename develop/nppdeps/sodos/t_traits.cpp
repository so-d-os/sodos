#include <type_traits>
#include <stdio.h>

static int fails;
static int count;
static void ck(int want, int got, int line) {
  count++;
  if (want != got) {
    printf("FALHOU linha %d: %d (esperava %d)\n", line, got, want);
    fails++;
  }
}
#define CK(w, e) ck((int)(w), (int)(e), __LINE__)

struct Vazia {};
struct Base { int x; };
struct Deriv : Base { int y; };
enum Cor { A, B };
union Uni { int a; char b; };

int main(void) {
  CK(1, (std::is_same<int, int>::value));
  CK(0, (std::is_same<int, long>::value));
  CK(1, (std::is_same<std::remove_const<const int>::type, int>::value));
  CK(1, (std::is_same<std::remove_reference<int&>::type, int>::value));
  CK(1, (std::is_same<std::remove_pointer<int*>::type, int>::value));
  CK(1, (std::is_same<std::add_pointer<int>::type, int*>::value));
  CK(1, (std::is_same<std::remove_cv<const volatile int>::type, int>::value));
  CK(1, std::is_integral<int>::value);
  CK(1, std::is_integral<unsigned char>::value);
  CK(0, std::is_integral<double>::value);
  CK(1, std::is_floating_point<double>::value);
  CK(1, std::is_pointer<int*>::value);
  CK(0, std::is_pointer<int>::value);
  CK(1, std::is_const<const int>::value);
  CK(0, std::is_const<int>::value);
  CK(1, std::is_void<void>::value);
  CK(1, std::is_array<int[3]>::value);
  CK(1, std::is_reference<int&>::value);
  CK(1, std::is_arithmetic<char>::value);
  CK(1, std::is_signed<int>::value);
  CK(1, std::is_unsigned<unsigned>::value);
  CK(4, sizeof(std::conditional<true, int, char>::type));
  CK(1, sizeof(std::conditional<false, int, char>::type));
  CK(4, sizeof(std::enable_if<true, int>::type));
  CK(1, std::is_class<Base>::value);
  CK(0, std::is_class<int>::value);
  CK(1, std::is_enum<Cor>::value);
  CK(1, std::is_union<Uni>::value);
  CK(1, (std::is_base_of<Base, Deriv>::value));
  CK(0, (std::is_base_of<Deriv, Base>::value));
  CK(1, std::is_empty<Vazia>::value);
  CK(1, (std::is_convertible<int, long>::value));
  CK(1, (std::is_same<std::decay<const int&>::type, int>::value));
  CK(1, (std::is_same<std::make_unsigned<int>::type, unsigned>::value));
  if (fails) {
    printf("%d de %d falharam\n", fails, count);
    return 1;
  }
  printf("ok %d\n", count);
  return 0;
}
