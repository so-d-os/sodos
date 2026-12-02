/* SPART.C - SPART do SODOS: particionador e montador de discos.
 * Duas telas, no padrao do TOP: Discos (mapa e particoes de cada SSD NVMe,
 * criar, apagar, nome, tipo, gravar a GPT, montar) e Unidades (as letras
 * montadas, espaco livre, desmontar, pendrive). F3 ou Tab troca de tela.
 * Fora da tela de texto (WIN, saida desviada) ou com -l imprime a lista. */
#include "SPART.H"

static void lista(void) {
  int d, i;
  if (!n_discos) {
    printf("SPART: nenhum SSD NVMe ligado pelo kernel\n");
    return;
  }
  for (d = 0; d < n_discos; d++) {
    const struct disco* dk = &discos[d];
    char a[16];
    fmt_setores(a, dk->setores);
    printf("%s== NVMe %d: %s, %s, %s%s\n", d ? "\n" : "", d, dk->modelo, a,
           dk->tabela == TAB_GPT ? "GPT" : dk->tabela == TAB_MBR ? "MBR" : "sem tabela",
           dk->gpt_ruim ? " (CRC ERRADO)" : "");
    printf("NUM TIPO           INICIO       TAMANHO   FS     ROTULO / NOME     UN\n");
    for (i = 0; i < dk->n; i++) {
      const struct part* p = &dk->p[i];
      char n[8], un[4];
      fmt_setores(a, p->fim - p->ini + 1);
      if (p->tipo_linha == P_LIVRE) {
        printf("    %-14s %12llu %9s\n", "(livre)", p->ini, a);
        continue;
      }
      sprintf(n, "%d", p->num);
      if (p->letra) sprintf(un, "%c:", p->letra);
      else un[0] = 0;
      printf("%3s %-14.14s %12llu %9s %-6.6s %-17.17s %s\n", n,
             dk->tabela == TAB_GPT ? nome_tipo_gpt(p->tipo) : nome_tipo_mbr(p->mbr_tipo), p->ini, a,
             p->fs, p->rotulo[0] ? p->rotulo : p->nome, un);
    }
  }
}

int main(int argc, char** argv) {
  int aba = 0;
  monta_le();
  disco_inicia();
  if ((argc > 1 && (!strcmp(argv[1], "-l") || !strcmp(argv[1], "-L"))) || tela_inicia() != 0) {
    lista();
    return 0;
  }
  for (;;) {
    int r = aba == 0 ? tela_partes() : tela_unidades();
    if (!r) break;
    aba = !aba;
  }
  tela_fim();
  return 0;
}
