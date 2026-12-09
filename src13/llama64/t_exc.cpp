// t_exc.cpp - TEXC.EXE: excecoes, RTTI, threads, TLS e iostream na libc++ do SODOS.
#include <stdio.h>
#include <atomic>
#include <map>
#include <random>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
static int ok, ruim;
#define T(n, c) do { if (c) ok++; else ruim++; printf("%-28s %s\n", n, (c) ? "ok" : "FALHOU"); } while (0)
struct base { virtual ~base() {} };
struct deriv : base { int v = 7; };
static int dtors;
struct guarda { ~guarda() { dtors++; } };
static __attribute__((noinline)) int fundo(int n) { guarda g; if (n == 0) throw std::runtime_error("la do fundo"); return fundo(n - 1) + 1; }
static thread_local int tls = 5;
int main(int argc, char** argv) {
  bool p = false; std::string m;
  try { throw 42; } catch (int v) { p = v == 42; } T("throw int", p);
  try { fundo(20); } catch (const std::exception& e) { m = e.what(); } T("pilha + dtors", m == "la do fundo" && dtors == 21);
  p = false; try { std::vector<int> v(3); v.at(9) = 1; } catch (const std::out_of_range&) { p = true; } T("vector::at", p);
  p = false; try { std::stoi("xyz"); } catch (const std::invalid_argument&) { p = true; } T("stoi", p);
  p = false; try { try { throw std::logic_error("a"); } catch (...) { throw; } } catch (const std::logic_error&) { p = true; } T("rethrow", p);
  base* b = new deriv; T("dynamic_cast", dynamic_cast<deriv*>(b) && dynamic_cast<deriv*>(b)->v == 7); delete b;
  std::atomic<int> n{0}, e{0}; std::vector<std::thread> ts;
  for (int i = 0; i < 4; i++) ts.emplace_back([&, i] { tls += i; for (int k = 0; k < 200; k++) try { fundo(k % 9); } catch (const std::runtime_error&) { n++; } if (tls != 5 + i) e++; });
  for (auto& t : ts) t.join();
  T("excecoes em 4 threads", n == 800 && e == 0 && tls == 5);
  std::ostringstream os; os << 3.5 << ' ' << 12 << " x"; T("ostringstream", os.str() == "3.5 12 x");
  std::regex re("([a-z]+)([0-9]+)"); std::smatch sm; std::string s = "abc123"; T("regex", std::regex_match(s, sm, re) && sm[2] == "123");
  std::mt19937 g(1); std::discrete_distribution<int> dd({0.0, 1.0}); T("random", dd(g) == 1);
  char buf[64]; snprintf(buf, sizeof buf, "%zu %8.2f %.*s %5s|%-6d|%lld", (size_t)7, 3.14159, 2, "abcd", "x", 12, 1234567890123LL);
  printf("[%s]\n", buf); T("snprintf", std::string(buf) == "7     3.14 ab     x|12    |1234567890123");
  size_t gb = argc > 1 ? (size_t)atoi(argv[1]) : 0; (void)gb;
  printf("TEXC: %d ok, %d falhas\n", ok, ruim);
  return ruim != 0;
}
