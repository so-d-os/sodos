int printf(const char*, ...);
template <typename T, typename... Args> constexpr bool AnyOf(T t, Args... args) noexcept { return ((t == args) || ...); }
template <typename... A> int soma(A... a) { return (a + ...); }
template <typename... A> int soma1(A... a) { return (100 + ... + a); }
template <typename... A> bool todos(A... a) { return (... && (a > 0)); }
namespace Um::Dois { int f(); struct K { int m() const; }; }
int Um::Dois::f() { return 5; }
int Um::Dois::K::m() const { return 6; }
int main() { Um::Dois::K k; printf("%d %d %d %d %d %d %d %d\n", (int)AnyOf('\n', '\n', '\r'), (int)AnyOf(3, 1, 2), soma(1, 2, 3), soma1(1, 2), (int)todos(1, 2), (int)todos(1, 0), Um::Dois::f(), k.m()); return 0; }
