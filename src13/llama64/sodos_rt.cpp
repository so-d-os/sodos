// sodos_rt.cpp - cola entre o crt0 do SODOS e a libc++abi do LLVM (excecoes).
// Substitui o firefox/sodos/cxx/cxx_runtime.cpp, que e sem excecoes.
#include <stddef.h>

extern "C" {
void* __dso_handle = nullptr;

// O programa sai por k_exit sem rodar destrutores globais (as threads do ggml
// ainda podem usar os objetos, e o kernel devolve a memoria sozinho).
int __cxa_atexit(void (*)(void*), void*, void*) { return 0; }
void __cxa_finalize(void*) {}
int __cxa_thread_atexit(void (*)(void*), void*, void*) { return 0; }

void k_exit(int);
void k_write(const char*, int);
void __stack_chk_fail(void) {
  static const char m[] = "\n[stack smashing]\n";
  k_write(m, sizeof(m) - 1);
  k_exit(5);
}
}

// O que falta na libc do SODOS.
extern "C" {
double exp(double);
double expm1(double);
double fabs(double);
float expm1f(float x) { return (float)expm1(x); }
double erf(double x) {
  double a = fabs(x), s = 1;
  if (a > 6) return x < 0 ? -1 : 1;
  if (a < 2.5) {  // serie de Taylor
    double t = x, r = x;
    for (int n = 1; n < 60; n++) { t *= -x * x / n; r += t / (2 * n + 1); }
    return r * 1.1283791670955126;
  }
  if (x < 0) s = -1;
  double f = 0;   // fracao continuada do erfc
  for (int n = 60; n > 0; n--) f = n / 2.0 / (a + f);
  return s * (1 - exp(-a * a) / ((a + f) * 1.7724538509055159));
}
float erff(float x) { return (float)erf(x); }
int execlp(const char*, const char*, ...) { return -1; }
}
