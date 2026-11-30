/* dorme.c - Programa do SODOS para o SODOSPAR.EXE (wine/tests/sodospar.c).
 *
 *   DORME.EXE ms texto [codigo]
 *
 * Escreve "texto: comeco", espera ms milissegundos cedendo a CPU (k_yield),
 * escreve 50 linhas "texto N" (a saida de dois programas capturados ao mesmo
 * tempo nao pode se misturar), a pasta atual e sai com o codigo pedido.
 * Compilar no SODOS: cc -I /d/ -L /d/ -o /d/DORME.EXE /d/.../dorme.c
 */
#include <so.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char** argv) {
  unsigned ms, t0;
  char cwd[260];
  int i;
  if (argc < 3) {
    printf("uso: DORME ms texto [codigo]\n");
    return 2;
  }
  ms = (unsigned)atoi(argv[1]);
  printf("%s: comeco\n", argv[2]);
  t0 = k_ms();
  while (k_ms() - t0 < ms) k_yield();
  for (i = 0; i < 50; i++) printf("%s %d\n", argv[2], i);
  k_pwd(cwd, (int)sizeof(cwd));
  printf("%s: pasta %s\n", argv[2], cwd);
  return argc > 3 ? atoi(argv[3]) : 0;
}
