/* linux_shim.c - liga objetos do cc -m64 (headers do SODOS) com a glibc,
 * para testar o gen64.c rodando no Linux da VM: os headers do SODOS chamam
 * __so_stdio/__so_errno/__so_assert em vez de usar stdin/errno direto.
 * Compilar com o gcc: gcc -c linux_shim.c */
#include <stdio.h>
#include <errno.h>
#include <stdlib.h>

FILE* __so_stdio(int which) { return which == 0 ? stdin : which == 1 ? stdout : stderr; }
int* __so_errno(void) { return &errno; }
void __so_assert(const char* e, const char* file, int line) {
  fprintf(stderr, "assert falhou: %s (%s:%d)\n", e, file, line);
  abort();
}
