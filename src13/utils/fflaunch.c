/* fflaunch.c - atalho do Firefox no desktop do WIN.
 *
 * O desktop so executa .EXE que estao em D:\USER\DEFAULT\DESKTOP (ou
 * U:\USER\DEFAULT\DESKTOP no pendrive), e o Firefox precisa rodar da propria
 * pasta (os recursos ficam ao lado do executavel). Este programa vai para o
 * desktop como FIREFOX.EXE e so pede ao WIN que abra o de verdade, como o
 * GET /win/launch do httpd: primeiro na unidade do atalho, depois D: e U:.
 * O Firefox fica em \APPS\FIREFOX; \FIREFOX (o lugar antigo, na raiz) vale
 * para discos ainda nao atualizados.
 */
#include <so.h>
#include <stdio.h>

int main(void) {
  char cand[4] = {0, 'D', 'U', 0};
  char path1[] = "?:\\APPS\\FIREFOX\\FIREFOX.EXE";
  char path2[] = "?:\\FIREFOX\\FIREFOX.EXE";
  char* paths[2];
  int i, j;
  paths[0] = path1;
  paths[1] = path2;
  cand[0] = (char)k_exe_drive();
  for (j = 0; j < 2; j++) {
    for (i = 0; i < 3; i++) {
      if (!cand[i] || (i > 0 && cand[i] == cand[0])) continue;
      paths[j][0] = cand[i];
      if (k_fsize(paths[j]) <= 0) continue;
      if (k_win_launch(paths[j]) == 0) return 0;
    }
  }
  printf("Nao achei APPS\\FIREFOX\\FIREFOX.EXE em D: nem em U:.\n");
  return 1;
}
