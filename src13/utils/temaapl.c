/* temaapl.c - TEMAAPL NOME: aplica o tema \SODOS\ICONS\NOME na hora, sem a
 * janela do TEMAS.EXE (bom para testar um TEMA.SET editado). Sem argumento,
 * reaplica o tema em uso (relendo o TEMA.CFG/TEMA.SET do disco). Nao grava a
 * escolha em D:\SODOS\TEMA.CFG: isso continua com o TEMAS.EXE. */
#include <stdio.h>
#include <string.h>
#include <so.h>

int main(int argc, char** argv) {
  k_ui_theme_t kt;
  char nome[16];
  memset(&kt, 0, sizeof(kt));
  k_ui_theme(0, &kt);
  if (argc > 1) {
    strncpy(nome, argv[1], sizeof(nome) - 1);
    nome[sizeof(nome) - 1] = 0;
  } else {
    strcpy(nome, kt.name[0] ? kt.name : "CLASSICO");
  }
  if (k_ui_theme(nome, 0) != 0) {
    printf("TEMAAPL: tema %s nao achado em \\SODOS\\ICONS\n", nome);
    return 1;
  }
  printf("TEMAAPL: tema %s aplicado\n", nome);
  return 0;
}
