/* CHKDISK.C - CHKDISK.EXE do SODOS: verifica um volume FAT (FAT12, FAT16,
 * FAT32) e relaciona os problemas: o que falta e o que esta errado.
 *
 *   CHKDISK                  verifica o D:
 *   CHKDISK D:               o mesmo
 *   CHKDISK NVME d p         particao p do SSD NVMe d (numeros do GPTLS)
 *   CHKDISK arquivo [/P n]   imagem de disco (volume solto ou com tabela)
 *
 *   /V      le tambem todos os clusters em uso (acha setores ilegiveis)
 *   /T      mostra todas as linhas de cada problema (sem /T, 20 de cada)
 *   /L arq  grava o relatorio tambem em arq
 *   /F      correcao: AINDA NAO EXISTE. Mostra o que seria corrigido e
 *           como, sem gravar nada no disco.
 *
 * Saida (ERRORLEVEL): 0 sem problemas, 1 so avisos, 2 erros, 3 nao verificou.
 * Nada aqui grava no disco verificado. */
#include "CHKDISK.H"

#define LIMITE 20

int opt_todos, opt_verifica, calado;
static int opt_corrige;
static FILE* rel;
FILE* xp;
static int xp_erro;

static void w64le(unsigned char* p, u64 v) {
  int i;
  for (i = 0; i < 8; i++) p[i] = (unsigned char)(v >> (8 * i));
}

void exporta(u64 pos, const void* p, unsigned n) {
  unsigned char h[12];
  if (!xp || xp_erro || !n) return;
  w64le(h, pos);
  h[8] = (unsigned char)n;
  h[9] = (unsigned char)(n >> 8);
  h[10] = (unsigned char)(n >> 16);
  h[11] = (unsigned char)(n >> 24);
  if (fwrite(h, 1, 12, xp) != 12 || fwrite(p, 1, n, xp) != n) {
    xp_erro = 1;
    diz("Aviso: o arquivo do /X encheu ou falhou; a exportacao ficou incompleta.\n");
  }
}

#define G_AVISO 1
#define G_ERRO 2

static const struct {
  int grav;
  const char* nome;
  const char* corrige;   /* o que o /F faria */
} tipos[N_TIPOS] = {
  {G_ERRO, "setor de boot (BPB)", "nada automatico: o BPB errado precisa ser conferido a mao (ou refeito pela copia do setor 6, na FAT32)"},
  {G_AVISO, "copia do boot diferente", "copiar o setor de boot principal sobre a copia"},
  {G_AVISO, "FSInfo ausente ou invalido", "refazer o FSInfo com as assinaturas e os numeros contados"},
  {G_AVISO, "FSInfo com livres errado", "gravar no FSInfo o numero de livres contado"},
  {G_AVISO, "volume marcado como sujo", "limpar os bits de sujo depois de corrigir o resto"},
  {G_AVISO, "FAT[0] diferente da midia", "gravar o byte de midia em FAT[0]"},
  {G_ERRO, "copias da FAT diferentes", "copiar a FAT verificada (a ativa) sobre as outras copias"},
  {G_ERRO, "ponteiro da FAT fora do disco", "marcar a entrada como fim de cadeia (e acertar o tamanho do arquivo)"},
  {G_ERRO, "setor ilegivel nas estruturas", "nada automatico: copiar o que der e marcar os clusters como ruins"},
  {G_ERRO, "cluster em uso ilegivel (/V)", "mover o que der para um cluster novo e marcar o antigo como ruim"},
  {G_ERRO, "primeiro cluster invalido", "zerar o primeiro cluster e o tamanho (o arquivo fica vazio) ou apagar a entrada"},
  {G_ERRO, "cadeia passa por cluster livre", "marcar o cluster como fim de cadeia e acertar o tamanho"},
  {G_ERRO, "cadeia passa por cluster ruim", "cortar a cadeia antes do cluster ruim e acertar o tamanho"},
  {G_ERRO, "cadeia em laco", "cortar a cadeia no ponto do laco e acertar o tamanho"},
  {G_ERRO, "clusters cruzados", "copiar os clusters compartilhados para clusters novos de um dos arquivos"},
  {G_ERRO, "tamanho maior que a cadeia", "diminuir o tamanho para o que a cadeia tem"},
  {G_AVISO, "cadeia maior que o tamanho", "liberar os clusters depois do fim do arquivo"},
  {G_ERRO, "\".\" ou \"..\" errados", "refazer as entradas \".\" e \"..\" da pasta"},
  {G_AVISO, "nome 8.3 invalido", "renomear a entrada para um nome valido"},
  {G_AVISO, "nome longo quebrado", "apagar os pedacos de nome longo orfaos (fica o nome 8.3)"},
  {G_ERRO, "nome repetido na pasta", "renomear a segunda entrada"},
  {G_AVISO, "atributo ou campo estranho", "limpar os bits e campos invalidos da entrada"},
  {G_AVISO, "pastas fundas demais", "nada automatico: mover a pasta para mais perto da raiz"},
  {G_AVISO, "cadeias perdidas", "salvar cada cadeia em \\FOUND.000\\FILEnnnn.CHK (ou liberar os clusters)"},
};

static unsigned conta[N_TIPOS];

static void escreve(int tela, int arq, const char* fmt, va_list ap) {
  char linha[1400];
  vsnprintf(linha, sizeof linha, fmt, ap);
  if (tela) fputs(linha, stdout);
  if (arq && rel) fputs(linha, rel);
}

void diz(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  escreve(1, 1, fmt, ap);
  va_end(ap);
}

void progresso(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  escreve(1, 0, fmt, ap);
  va_end(ap);
  fflush(stdout);
}

void prob(int tipo, const char* fmt, ...) {
  va_list ap;
  if (calado || tipo < 0 || tipo >= N_TIPOS) return;
  conta[tipo]++;
  if (!opt_todos && conta[tipo] > LIMITE) return;
  diz("%s ", tipos[tipo].grav == G_ERRO ? "ERRO " : "AVISO");
  va_start(ap, fmt);
  escreve(1, 1, fmt, ap);
  va_end(ap);
  diz("\n");
}

static void ajuda(void) {
  printf("CHKDISK - verifica um volume FAT12/FAT16/FAT32 e lista os problemas\n"
         "(so le: nada e gravado no disco)\n\n"
         "  CHKDISK [D:]              o D: (particao SODOSHD)\n"
         "  CHKDISK NVME d p          particao p do SSD NVMe d (como no GPTLS)\n"
         "  CHKDISK arquivo [/P n]    imagem de disco; /P escolhe a particao\n\n"
         "  /V       le tambem todos os clusters em uso (acha setores ruins)\n"
         "  /T       mostra todas as linhas de cada problema (sem /T: %d)\n"
         "  /L arq   grava o relatorio tambem no arquivo arq\n"
         "  /X arq   exporta as estruturas (boot, FATs, pastas) para conferir\n"
         "           com o fsck.fat na VM (XIMG.PY); grava so em arq\n"
         "  /F       correcao: ainda nao existe; mostra o que seria feito\n\n"
         "Saida: 0 sem problemas, 1 avisos, 2 erros, 3 nao verificou.\n",
         LIMITE);
}

static int eh_opt(const char* a, const char* o) {
  return (a[0] == '/' || a[0] == '-') && !strcasecmp(a + 1, o);
}

static int numero(const char* s, int* out) {
  char* fim;
  long v = strtol(s, &fim, 10);
  if (!*s || *fim || v < 0) return -1;
  *out = (int)v;
  return 0;
}

int main(int argc, char** argv) {
  const char* alvo = 0;
  const char* larq = 0;
  const char* xarq = 0;
  int nvme = 0, disco = -1, part = 0, i, r, erros = 0, avisos = 0;
  char msg[200];

  for (i = 1; i < argc; i++) {
    const char* a = argv[i];
    if (eh_opt(a, "?") || eh_opt(a, "h") || eh_opt(a, "-help")) {
      ajuda();
      return 0;
    } else if (eh_opt(a, "v")) opt_verifica = 1;
    else if (eh_opt(a, "t")) opt_todos = 1;
    else if (eh_opt(a, "f")) opt_corrige = 1;
    else if (eh_opt(a, "l")) {
      if (++i >= argc) {
        printf("Falta o arquivo do /L.\n");
        return 3;
      }
      larq = argv[i];
    } else if (eh_opt(a, "x")) {
      if (++i >= argc) {
        printf("Falta o arquivo do /X.\n");
        return 3;
      }
      xarq = argv[i];
    } else if (eh_opt(a, "p")) {
      if (++i >= argc || numero(argv[i], &part) || part < 1) {
        printf("/P pede o numero da particao (1..).\n");
        return 3;
      }
    } else if (a[0] == '/' && a[1] && !a[2]) {
      printf("Opcao desconhecida: %s (CHKDISK /? mostra as opcoes)\n", a);
      return 3;
    } else if (!alvo && !strcasecmp(a, "NVME")) {
      nvme = 1;
      alvo = a;
      if (i + 2 >= argc || numero(argv[i + 1], &disco) || numero(argv[i + 2], &part) || part < 1) {
        printf("Use: CHKDISK NVME disco particao   (ex.: CHKDISK NVME 1 3; veja o GPTLS)\n");
        return 3;
      }
      i += 2;
    } else if (!alvo) {
      alvo = a;
    } else {
      printf("Sobrou o argumento %s (CHKDISK /? mostra as opcoes)\n", a);
      return 3;
    }
  }

  if (nvme) r = fonte_abre_nvme(disco, part, msg, sizeof msg);
  else if (!alvo || !strcasecmp(alvo, "D:") || !strcasecmp(alvo, "D:\\")) r = fonte_abre_d(msg, sizeof msg);
  else if (alvo[0] && alvo[1] == ':' && (alvo[2] == 0 || (alvo[2] == '\\' && alvo[3] == 0))) {
    printf("A unidade %c: nao tem leitura de setores pelo kernel; o CHKDISK le o D:,\n"
           "particoes de SSD NVMe (CHKDISK NVME d p) e imagens de disco.\n",
           alvo[0] & ~0x20);
    return 3;
  } else r = fonte_abre_arq(alvo, part, msg, sizeof msg);
  if (r) {
    printf("CHKDISK: %s\n", msg);
    return 3;
  }

  if (larq) {
    rel = fopen(larq, "w");
    if (!rel) printf("Aviso: nao abriu %s para o relatorio; segue so na tela.\n", larq);
  }

  if (xarq) {
    xp = fopen(xarq, "wb");
    if (!xp) {
      printf("CHKDISK: nao abriu %s para o /X\n", xarq);
      fonte_fecha();
      if (rel) fclose(rel);
      return 3;
    }
  }

  diz("CHKDISK - %s\n", fonte.nome);
  if (fonte.setores) diz("Particao: %llu setores de 512 bytes\n", fonte.setores);
  if (fonte.em_uso)
    diz("Atencao: este volume e o D: em uso. O que o sistema grava durante a\n"
        "verificacao pode aparecer como problema; rode de novo para confirmar.\n");
  diz("Somente leitura: nada sera gravado.\n\n");

  r = verifica();
  fonte_fecha();

  diz("\n");
  for (i = 0; i < N_TIPOS; i++) {
    if (!conta[i]) continue;
    if (tipos[i].grav == G_ERRO) erros += conta[i];
    else avisos += conta[i];
  }
  if (r) diz("A verificacao nao foi ate o fim.\n");
  if (!erros && !avisos) {
    diz("Nenhum problema encontrado.\n");
  } else {
    diz("Resumo dos problemas:\n");
    for (i = 0; i < N_TIPOS; i++) {
      if (!conta[i]) continue;
      diz("  %-5s %6u  %s%s\n", tipos[i].grav == G_ERRO ? "ERRO" : "AVISO", conta[i], tipos[i].nome,
          !opt_todos && conta[i] > LIMITE ? "  (use /T para ver todos)" : "");
    }
    diz("%u erros, %u avisos.\n", erros, avisos);
    if (opt_corrige) {
      diz("\n/F: a correcao ainda nao foi implementada. Nada foi gravado.\n"
          "Quando existir, o /F fara isto:\n");
      for (i = 0; i < N_TIPOS; i++)
        if (conta[i]) diz("  - %s: %s\n", tipos[i].nome, tipos[i].corrige);
    } else {
      diz("Para ver o que a correcao faria: CHKDISK ... /F (ainda so mostra, nao grava).\n");
    }
  }
  if (xp) {
    fclose(xp);
    printf("Estruturas exportadas em %s%s\n", xarq, xp_erro ? " (INCOMPLETO)" : "");
  }
  if (rel) {
    fclose(rel);
    printf("Relatorio gravado em %s\n", larq);
  }
  if (r) return 3;
  return erros ? 2 : avisos ? 1 : 0;
}
