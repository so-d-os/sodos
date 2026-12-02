/* PARTES.C - Tela dos discos: uma lista so, com todos os SSDs NVMe um
 * embaixo do outro (uma linha de divisao com o disco, depois as particoes e
 * os espacos livres dele). Em cima, o mapa do disco da linha escolhida.
 * Acoes: montar, desmontar, criar, apagar, renomear, trocar o tipo, gravar.
 * Criar, apagar, renomear e trocar o tipo so mexem na copia em memoria;
 * nada vai para o disco ate o F9 (Grava). */
#include "SPART.H"

#define PR 1
#define PC 0
#define PH (ROWS - 3)
#define PW (COLS - 2)
#define LINHAS (PH - 11)
#define MAX_LIN (MAX_DISCOS * (MAX_PART + 1))

static const char* const rotulos[10] = {
  "Ajuda", "Nome", "Unidade", "Monta", "Atualiz", "Desmont", "Cria", "Apaga", "Grava", "Sair"
};

/* Cores das particoes no mapa e na lista (a n-esima particao do disco). */
static const int paleta[8] = {
  VERDE_CLARO, CIANO_CLARO, AMARELO, MAGENTA_CLARO, VERMELHO_CLARO, BRANCO, VERDE, CIANO
};

/* Linhas da lista: disco e particao (-1 = a divisao com o nome do disco). */
static short lin_d[MAX_LIN], lin_p[MAX_LIN];
static int n_lin;
static int sel, topo;
static int dsel, psel;   /* disco e particao da linha escolhida */

static void monta_linhas(void) {
  int d, i;
  n_lin = 0;
  for (d = 0; d < n_discos; d++) {
    lin_d[n_lin] = (short)d;
    lin_p[n_lin++] = -1;
    for (i = 0; i < discos[d].n && n_lin < MAX_LIN; i++) {
      lin_d[n_lin] = (short)d;
      lin_p[n_lin++] = (short)i;
    }
  }
}

static void acerta_sel(void) {
  if (sel >= n_lin) sel = n_lin - 1;
  if (sel < 0) sel = 0;
  dsel = n_lin ? lin_d[sel] : 0;
  psel = n_lin ? lin_p[sel] : -1;
}

/* Depois de mudar um disco: volta a linha do setor ini (ou a divisao). */
static void refaz(int d, unsigned long long ini, int part) {
  int i;
  monta_linhas();
  for (i = 0; i < n_lin; i++) {
    if (lin_d[i] != d) continue;
    if (lin_p[i] < 0) sel = i;
    else if (discos[d].p[lin_p[i]].ini == ini &&
             (discos[d].p[lin_p[i]].tipo_linha == P_PART) == part) {
      sel = i;
      break;
    }
  }
  acerta_sel();
}

static int cor_part(const struct disco* dk, int i) {
  int j, k = 0;
  for (j = 0; j < i; j++)
    if (dk->p[j].tipo_linha == P_PART) k++;
  return paleta[k % 8];
}

static const char* nome_tipo(const struct disco* dk, const struct part* p) {
  if (p->tipo_linha == P_LIVRE) return "(livre)";
  if (dk->tabela == TAB_GPT) return nome_tipo_gpt(p->tipo);
  return nome_tipo_mbr(p->mbr_tipo);
}

/* Mapa do disco da linha escolhida, em w celulas. */
static void mapa(int r, int c, int w) {
  const struct disco* dk = &discos[dsel];
  static signed char dono[TMAXC];
  unsigned long long S = dk->setores;
  int i, j;
  if (!S || w <= 0) return;
  for (i = 0; i < w; i++) {
    unsigned long long a = S * (unsigned)i / (unsigned)w, b = S * (unsigned)(i + 1) / (unsigned)w;
    unsigned long long m = (a + b) / 2;
    dono[i] = -1;
    for (j = 0; j < dk->n; j++)
      if (m >= dk->p[j].ini && m <= dk->p[j].fim) {
        dono[i] = (signed char)j;
        break;
      }
  }
  /* toda particao aparece com pelo menos uma celula */
  for (j = 0; j < dk->n; j++) {
    int k;
    if (dk->p[j].tipo_linha != P_PART) continue;
    k = (int)(dk->p[j].ini * (unsigned)w / S);
    if (k >= w) k = w - 1;
    for (i = 0; i < w; i++)
      if (dono[i] == j) break;
    if (i == w) dono[k] = (signed char)j;
  }
  for (i = 0; i < w; i++) {
    int j2 = dono[i];
    if (j2 < 0) {
      poe(r, c + i, G_MAPR, COR(AZUL, ESCURO));
    } else if (dk->p[j2].tipo_linha == P_LIVRE) {
      poe(r, c + i, j2 == psel ? G_MAPB : G_MAPF, j2 == psel ? COR(AZUL, BRANCO) : COR(AZUL, CINZA));
    } else {
      int ch = j2 == psel ? G_MAPB : dk->p[j2].nova ? G_MAPH : G_MAPU;
      poe(r, c + i, ch, COR(AZUL, cor_part(dk, j2)));
    }
  }
}

#define FORMATO "%3s %-14.14s %12s %9s %-6.6s %-16.16s %-3s"

static void cabecalho(int r) {
  char buf[96];
  sprintf(buf, FORMATO, "NUM", "TIPO", "INICIO", "TAMANHO", "FS", "ROTULO / NOME", "UN");
  linha(r, PC + 1, PW - 2, ' ', C_CABECA);
  texto(r, PC + 4, buf, C_CABECA);
}

/* Linha de divisao: o disco, com o tamanho e a tabela, e um risco ate o fim. */
static void divisao(int r, int d, int marcado) {
  const struct disco* dk = &discos[d];
  char buf[128], tm[16];
  int cor = marcado ? C_SELECAO : COR(AZUL, AMARELO);
  fmt_setores(tm, dk->setores);
  sprintf(buf, " DISCO %d  NVMe %s  %s  %s%s%s ", d, dk->modelo, tm,
          dk->tabela == TAB_GPT ? "GPT" : dk->tabela == TAB_MBR ? "MBR" : "sem tabela",
          d == 0 ? "  (SSD do D:)" : "", dk->pendente ? "  * alterado" : "");
  linha(r, PC + 1, PW - 2, G_SEPH, marcado ? C_SELECAO : COR(AZUL, CIANO));
  poe(r, PC + 1, marcado ? G_ARROW : G_SEPH, marcado ? C_SELECAO : COR(AZUL, CIANO));
  if (tam(buf) > PW - 6) buf[PW - 6] = 0;
  texto(r, PC + 3, buf, cor);
}

static void item(int r, const struct disco* dk, int i, int marcado) {
  const struct part* p = &dk->p[i];
  char num[8], ini[24], tm[16], un[4], rot[40], buf[128];
  int cor;
  if (p->tipo_linha == P_LIVRE) {
    cor = marcado ? C_SELECAO : COR(AZUL, CINZA);
    strcpy(num, "");
  } else {
    cor = marcado ? C_SELECAO : COR(AZUL, p->nova || p->mudou ? AMARELO : BRANCO);
    if (p->num) sprintf(num, "%d", p->num);
    else strcpy(num, "*");
  }
  sprintf(ini, "%llu", p->ini);
  fmt_setores(tm, p->fim - p->ini + 1);
  if (p->letra) sprintf(un, "%c:", p->letra);
  else strcpy(un, "");
  if (p->rotulo[0] && p->nome[0]) sprintf(rot, "%s/%s", p->rotulo, p->nome);
  else strcpy(rot, p->rotulo[0] ? p->rotulo : p->nome);
  sprintf(buf, FORMATO, num, nome_tipo(dk, p), ini, tm, p->tipo_linha == P_LIVRE ? "" : p->fs, rot, un);
  linha(r, PC + 1, PW - 2, ' ', cor);
  poe(r, PC + 1, marcado ? G_ARROW : ' ', cor);
  if (p->tipo_linha == P_PART)
    poe(r, PC + 2, p->nova ? G_MAPH : G_MAPU,
        marcado ? COR(BRANCO, cor_part(dk, i) == BRANCO ? AZUL : cor_part(dk, i)) : COR(AZUL, cor_part(dk, i)));
  textow(r, PC + 4, buf, PW - 6, cor);
  if (p->extra[0] && PW - 6 > 78) textow(r, PC + 4 + 75, p->extra, PW - 6 - 75, marcado ? cor : COR(AZUL, CIANO));
}

static void detalhe(int r) {
  const struct disco* dk = &discos[dsel];
  char l1[160], l2[160], tm[16];
  if (psel < 0) {
    int np = 0, i;
    unsigned long long livre = 0;
    for (i = 0; i < dk->n; i++) {
      if (dk->p[i].tipo_linha == P_PART) np++;
      else livre += dk->p[i].fim - dk->p[i].ini + 1;
    }
    fmt_setores(tm, livre);
    sprintf(l1, "Disco %d: %s, %d particoes, %s livres", dsel, dk->modelo, np, tm);
    if (dsel == 0) strcpy(l2, "SSD do D: a tabela nao e alterada; as particoes montam so leitura.");
    else if (dk->pendente) strcpy(l2, "Ha alteracoes nao gravadas neste disco: F9 grava.");
    else strcpy(l2, "<- -> pulam de um disco para o outro.");
  } else {
    const struct part* p = &dk->p[psel];
    fmt_setores(tm, p->fim - p->ini + 1);
    if (p->tipo_linha == P_LIVRE) {
      sprintf(l1, "Espaco livre no disco %d: %s, setores %llu a %llu", dsel, tm, p->ini, p->fim);
      if (dsel == 0) strcpy(l2, "O SSD do D: nao e alterado pelo SPART.");
      else if (dk->tabela != TAB_GPT) strcpy(l2, "So discos com GPT ganham particoes novas.");
      else strcpy(l2, "F7 cria uma particao aqui.");
    } else {
      if (p->num)
        sprintf(l1, "Disco %d, particao %d: %s, %s, %s%s%s", dsel, p->num, nome_tipo(dk, p), tm, p->fs,
                p->rotulo[0] ? " rotulo " : "", p->rotulo);
      else
        sprintf(l1, "Disco %d, particao nova: %s, %s, ainda nao gravada (F9)", dsel, nome_tipo(dk, p), tm);
      if (p->letra) sprintf(l2, "Montada em %c:. %s", p->letra, p->extra);
      else if (p->extra[0]) strcpy(l2, p->extra);
      else if (!strcmp(p->fs, "NTFS") || !strcmp(p->fs, "FAT32")) strcpy(l2, "F4 monta, somente leitura.");
      else if (!strncmp(p->fs, "ext", 3) || !strcmp(p->fs, "swap"))
        sprintf(l2, "Linux: a VM do WSL liga com  WSL run -b %d:%d", dsel, p->num);
      else l2[0] = 0;
    }
  }
  textow(r, PC + 3, l1, PW - 6, C_FORTE);
  textow(r + 1, PC + 3, l2, PW - 6, C_JANELA);
}

static void desenha(void) {
  int r = PR, c = PC, i;
  char titulo[64], buf[160];
  const struct disco* dk;
  fundo();
  menu_topo(0);
  teclas(rotulos);
  if (!n_discos) {
    janela(r, c, PH, PW, " Discos ");
    texto(r + 2, c + 3, "Nenhum SSD NVMe ligado pelo kernel.", C_FORTE);
    texto(r + 3, c + 3, "Os discos SATA ainda nao tem driver no SODOS. F3 mostra as unidades.", C_JANELA);
    return;
  }
  acerta_sel();
  dk = &discos[dsel];
  sprintf(titulo, " Discos e particoes (%d disco%s) ", n_discos, n_discos == 1 ? "" : "s");
  janela(r, c, PH, PW, titulo);
  /* o disco da linha escolhida: dados e mapa */
  sprintf(buf, "Disco %d: ", dsel);
  if (kernel_novo)
    sprintf(buf + tam(buf), "PCI %02X:%02X.%X  %llu setores  ", dk->pci >> 8, (dk->pci >> 3) & 31u, dk->pci & 7u,
            dk->setores);
  else
    sprintf(buf + tam(buf), "%llu setores  ", dk->setores);
  if (dk->tabela == TAB_GPT) sprintf(buf + tam(buf), "GPT, %u entradas%s", dk->n_ent, dk->gpt_ruim ? " (CRC ERRADO)" : "");
  else if (dk->tabela == TAB_MBR) strcat(buf, "MBR (so leitura no SPART)");
  else strcat(buf, "sem tabela de particoes");
  textow(r + 1, c + 3, buf, PW - 6 - 22, C_FORTE);
  if (dsel == 0) texto(r + 1, c + PW - 24, "SSD do D:, so leitura", COR(AZUL_CLARO, AMARELO));
  else if (dk->pendente) texto(r + 1, c + PW - 24, "alterado: F9 grava  ", COR(AZUL_CLARO, AMARELO));
  else texto(r + 1, c + PW - 24, "<- -> trocam o disco", C_FRACO);
  mapa(r + 2, c + 3, PW - 6);
  linha(r + 3, c + 1, PW - 2, ' ', C_JANELA);
  for (i = 0; i < dk->n; i++) {
    char n[8];
    int x;
    if (dk->p[i].tipo_linha != P_PART || !dk->setores) continue;
    x = (int)(dk->p[i].ini * (unsigned)(PW - 6) / dk->setores);
    sprintf(n, "%d", dk->p[i].num);
    if (!dk->p[i].num) strcpy(n, "*");
    texto(r + 3, c + 3 + x, n, COR(AZUL_CLARO, cor_part(dk, i) == BRANCO ? BRANCO : AZUL));
  }
  separador(r + 4, c, PW);
  cabecalho(r + 5);
  if (sel < topo) topo = sel;
  if (sel >= topo + LINHAS) topo = sel - LINHAS + 1;
  for (i = 0; i < LINHAS; i++) {
    int y = r + 6 + i, k = topo + i;
    if (k >= n_lin) linha(y, c + 1, PW - 2, ' ', C_PAINEL);
    else if (lin_p[k] < 0) divisao(y, lin_d[k], k == sel);
    else item(y, &discos[lin_d[k]], lin_p[k], k == sel);
  }
  separador(r + PH - 4, c, PW);
  detalhe(r + PH - 3);
}

static void ajuda(void) {
  aviso(" Ajuda: Discos ",
        "SPART: todos os discos numa lista, um embaixo do outro\n"
        "\n"
        "Setas, PgUp, PgDn  escolhem      <- ->       pulam de disco\n"
        "Enter              detalhes      F3 ou Tab   unidades montadas\n"
        "F4 ou M            monta (NTFS, FAT32: somente leitura)\n"
        "F6 ou U            desmonta      F5 ou R     le os discos de novo\n"
        "F7 ou C            cria particao no espaco livre\n"
        "F8 ou Del          apaga a particao\n"
        "F2 ou N            troca o nome  T           troca o tipo\n"
        "F9 ou G            grava a tabela do disco   F10 ou Esc  sai\n"
        "\n"
        "Criar, apagar, nome e tipo ficam so na memoria (em amarelo)\n"
        "ate o F9. Apagar uma particao nao apaga os dados: so a tira da\n"
        "tabela. O SSD do D: (disco 0) nao tem a tabela alterada.");
}

/* A particao da linha escolhida, ou 0 (divisao ou espaco livre). */
static struct part* part_sel(void) {
  if (psel < 0) return 0;
  return &discos[dsel].p[psel];
}

static void detalhes(void) {
  const struct disco* dk = &discos[dsel];
  const struct part* p;
  char msg[1024], tm[16];
  int n;
  if (psel < 0) {
    fmt_setores(tm, dk->setores);
    sprintf(msg, "Disco %d: %s\n%s, %llu setores\nPCI %02X:%02X.%X\n%s", dsel, dk->modelo, tm, dk->setores,
            dk->pci >> 8, (dk->pci >> 3) & 31u, dk->pci & 7u,
            dk->tabela == TAB_GPT ? "Tabela GPT" : dk->tabela == TAB_MBR ? "Tabela MBR" : "Sem tabela");
    aviso(" Disco ", msg);
    return;
  }
  p = &dk->p[psel];
  fmt_setores(tm, p->fim - p->ini + 1);
  n = sprintf(msg, "%s, %s\nSetores %llu a %llu (%llu)\n", nome_tipo(dk, p), tm, p->ini, p->fim, p->fim - p->ini + 1);
  if (p->tipo_linha == P_PART) {
    n += sprintf(msg + n, "Disco %d, numero na tabela: %d\nSistema de arquivos: %s\n", dsel, p->num, p->fs);
    if (p->rotulo[0]) n += sprintf(msg + n, "Rotulo: %s\n", p->rotulo);
    if (p->nome[0]) n += sprintf(msg + n, "Nome na GPT: %s\n", p->nome);
    if (dk->tabela == TAB_GPT && !p->nova) {
      const unsigned char* g = p->guid;
      n += sprintf(msg + n, "GUID: %08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X\n", r32(g), r16(g + 4), r16(g + 6),
                   g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]);
    }
    if (dk->tabela == TAB_MBR) n += sprintf(msg + n, "Tipo MBR: %02X\n", p->mbr_tipo);
    if (p->extra[0]) n += sprintf(msg + n, "%s\n", p->extra);
    if (p->letra) n += sprintf(msg + n, "Montada em %c:\n", p->letra);
  }
  if (n && msg[n - 1] == '\n') msg[n - 1] = 0;
  aviso(p->tipo_linha == P_PART ? " Particao " : " Espaco livre ", msg);
}

/* Pode mudar a tabela deste disco? Mostra o motivo quando nao. */
static int editavel(void) {
  const struct disco* dk = &discos[dsel];
  if (dsel == 0) {
    aviso(" SPART ", "A tabela do SSD do D: (disco 0) nao e alterada:\no SODOS roda dele.");
    return 0;
  }
  if (dk->tabela != TAB_GPT) {
    aviso(" SPART ", "So discos com GPT podem ser alterados.\nEste tem MBR ou nenhuma tabela.");
    return 0;
  }
  if (dk->gpt_ruim) {
    aviso(" SPART ", "A GPT deste disco tem CRC errado.\nO SPART nao altera uma tabela estragada.");
    return 0;
  }
  return 1;
}

static void cria(void) {
  struct disco* dk = &discos[dsel];
  struct part* l = psel >= 0 ? &dk->p[psel] : 0;
  struct part np;
  char buf[48], msg[160], tm[16];
  unsigned long long cap, mb;
  int t;
  if (!l || l->tipo_linha != P_LIVRE) {
    aviso(" Criar ", "Escolha uma linha (livre) para criar a particao nela.");
    return;
  }
  if (!editavel()) return;
  cap = l->fim - l->ini + 1;
  fmt_setores(tm, cap);
  sprintf(buf, "%llu", cap / MIB);
  sprintf(msg, "Tamanho em MB (este espaco tem %s, %llu MB).\nEnter com o numero inteiro usa o espaco todo.", tm, cap / MIB);
  if (!entrada(" Criar particao ", msg, buf, 16)) return;
  mb = 0;
  for (t = 0; buf[t] >= '0' && buf[t] <= '9' && t < 15; t++) mb = mb * 10 + (unsigned)(buf[t] - '0');
  if (!mb) return;
  t = escolhe(" Tipo da particao ", tipos_nome, N_TIPOS, 0);
  if (t < 0) return;
  memset(&np, 0, sizeof np);
  np.tipo_linha = P_PART;
  np.slot = -1;
  np.nova = 1;
  np.ini = l->ini;
  np.fim = mb >= cap / MIB ? l->fim : l->ini + mb * MIB - 1;
  memcpy(np.tipo, tipos_guid[t], 16);
  strcpy(np.nome, t == 0 ? "Linux" : t == 1 ? "Dados" : t == 2 ? "swap" : t == 3 ? "EFI" : "home");
  if (!entrada(" Nome na GPT ", "Nome da particao (ate 36 letras, sem acento):", np.nome, 37)) return;
  strcpy(np.fs, "-");
  strcpy(np.extra, "nova: sem sistema de arquivos ate formatar");
  if (dk->n >= MAX_PART) return;
  dk->p[dk->n++] = np;
  dk->pendente = 1;
  disco_refaz_livres(dk);
  refaz(dsel, np.ini, 1);
}

static void apaga(void) {
  struct disco* dk = &discos[dsel];
  struct part* p = part_sel();
  char msg[256], tm[16];
  unsigned long long ini;
  if (!p || p->tipo_linha != P_PART) return;
  if (!editavel()) return;
  if (p->letra) {
    sprintf(msg, "A particao esta montada em %c:.\nDesmonte antes (F6).", p->letra);
    aviso(" Apagar ", msg);
    return;
  }
  fmt_setores(tm, p->fim - p->ini + 1);
  if (p->nova) sprintf(msg, "Desfazer a particao nova de %s?", tm);
  else
    sprintf(msg, "Apagar a particao %d do disco %d (%s, %s, %s)?\n"
                 "Ela sai da tabela quando voce gravar (F9).\n"
                 "Sem ela na tabela, os dados ficam inacessiveis.", p->num, dsel, nome_tipo(dk, p), tm, p->fs);
  if (!pergunta(" Apagar particao ", msg)) return;
  if (!p->nova) dk->apagadas++;
  ini = p->ini;
  p->tipo_linha = P_LIVRE;   /* disco_refaz_livres tira e recalcula o espaco */
  dk->pendente = 1;
  disco_refaz_livres(dk);
  refaz(dsel, ini - ini % MIB, 0);
}

static void renomeia(void) {
  struct disco* dk = &discos[dsel];
  struct part* p = part_sel();
  char buf[40];
  if (!p || p->tipo_linha != P_PART || !editavel()) return;
  strcpy(buf, p->nome);
  if (!entrada(" Nome na GPT ", "Nome da particao (ate 36 letras, sem acento):", buf, 37)) return;
  if (!strcmp(buf, p->nome)) return;
  strcpy(p->nome, buf);
  p->mudou = 1;
  dk->pendente = 1;
}

static void troca_tipo(void) {
  struct disco* dk = &discos[dsel];
  struct part* p = part_sel();
  int t, i, atual = 0;
  if (!p || p->tipo_linha != P_PART || !editavel()) return;
  if (p->letra) {
    aviso(" Tipo ", "Desmonte a particao antes de trocar o tipo.");
    return;
  }
  for (i = 0; i < N_TIPOS; i++)
    if (!memcmp(p->tipo, tipos_guid[i], 16)) atual = i;
  t = escolhe(" Tipo da particao ", tipos_nome, N_TIPOS, atual);
  if (t < 0 || !memcmp(p->tipo, tipos_guid[t], 16)) return;
  memcpy(p->tipo, tipos_guid[t], 16);
  p->mudou = 1;
  dk->pendente = 1;
}

static void grava(void) {
  struct disco* dk = &discos[dsel];
  char msg[512], conf[16];
  int i, novas = 0, mud = 0;
  if (!dk->pendente) {
    aviso(" Gravar ", "Nada mudou neste disco.");
    return;
  }
  if (!editavel()) return;
  for (i = 0; i < dk->n; i++) {
    if (dk->p[i].tipo_linha != P_PART) continue;
    if (dk->p[i].nova) novas++;
    else if (dk->p[i].mudou) mud++;
  }
  sprintf(msg, "Gravar a tabela de particoes do disco %d (%s)?\n\n"
               "  particoes novas:     %d\n"
               "  particoes apagadas:  %d\n"
               "  nome ou tipo trocado: %d\n\n"
               "Escreva GRAVAR para confirmar.", dsel, dk->modelo, novas, dk->apagadas, mud);
  conf[0] = 0;
  if (!entrada(" Gravar no disco ", msg, conf, sizeof conf)) return;
  if (strcmp(conf, "GRAVAR") && strcmp(conf, "gravar")) {
    aviso(" Gravar ", "Nao confirmado. Nada foi gravado.");
    return;
  }
  i = grava_gpt(dsel, msg, sizeof msg);
  aviso(i == 0 ? " Gravado " : " Erro ", msg);
  if (i == 0) {
    monta_le();
    disco_le(dsel);
    refaz(dsel, 0, 0);
  }
}

static void monta_sel(void) {
  struct disco* dk = &discos[dsel];
  struct part* p = part_sel();
  char buf[8], msg[1024];
  int L;
  if (!p || p->tipo_linha != P_PART) return;
  if (p->letra) {
    sprintf(msg, "Ja esta montada em %c:.", p->letra);
    aviso(" Montar ", msg);
    return;
  }
  if (p->nova || dk->pendente) {
    aviso(" Montar ", "Grave a tabela (F9) antes de montar.");
    return;
  }
  if (!strncmp(p->fs, "ext", 3) || !strcmp(p->fs, "swap")) {
    if (dsel == 0)
      sprintf(msg, "O SODOS nao le %s direto. Quem monta e a VM do WSL,\n"
                   "e no SSD do D: so para leitura:\n\n"
                   "  WSL run -b 0:%dr\n\n"
                   "e dentro da VM:  mount -o ro,noload /dev/vdb /mnt/linux", p->fs, p->num);
    else
      sprintf(msg, "O SODOS nao le %s direto. Quem monta e a VM do WSL:\n\n"
                   "  WSL run -b %d:%dr     so leitura\n"
                   "  WSL run -b %d:%d      leitura e gravacao\n\n"
                   "e dentro da VM:  mount /dev/vdb /mnt/linux\n"
                   "Riscos e detalhes: src13/docs/DISCOS.md", p->fs, dsel, p->num, dsel, p->num);
    aviso(" Montar ", msg);
    return;
  }
  if (strcmp(p->fs, "NTFS") && strcmp(p->fs, "FAT32")) {
    sprintf(msg, "O SODOS so monta NTFS e FAT32 de uma particao.\nEsta tem: %s", p->fs);
    aviso(" Montar ", msg);
    return;
  }
  L = letra_livre();
  if (!L) {
    aviso(" Montar ", "Nao sobrou letra livre de E: a W:.");
    return;
  }
  sprintf(buf, "%c:", L);
  if (!entrada(" Montar ", "Letra da unidade (somente leitura):", buf, 4)) return;
  L = buf[0];
  if (L >= 'a' && L <= 'z') L -= 32;
  if (L < 'A' || L > 'Z' || L == 'C' || L == 'D' || L == 'Z') {
    aviso(" Montar ", "Letra invalida (C:, D: e Z: sao do sistema).");
    return;
  }
  if (monta(dsel, p->num, L, msg, sizeof msg) == 0) p->letra = L;
  else if (dsel == 0 && !msg[0])
    strcpy(msg, "O kernel recusou. Kernels mais velhos nao\nmontam particoes do SSD do D:.");
  aviso(p->letra ? " Montado " : " Erro ao montar ", msg);
}

static void desmonta_sel(void) {
  struct part* p = part_sel();
  char msg[512];
  if (!p || p->tipo_linha != P_PART || !p->letra) {
    aviso(" Desmontar ", "Esta particao nao esta montada.");
    return;
  }
  if (p->letra == 'D') {
    aviso(" Desmontar ", "D: e o disco do sistema.");
    return;
  }
  if (desmonta(p->letra, msg, sizeof msg) == 0) p->letra = 0;
  aviso(" Desmontar ", msg);
}

/* As letras podem ter mudado na aba Unidades ou por fora. */
static void letras(void) {
  int d, i;
  monta_le();
  for (d = 0; d < n_discos; d++)
    for (i = 0; i < discos[d].n; i++) {
      struct part* p = &discos[d].p[i];
      if (p->tipo_linha != P_PART || p->letra == 'D') continue;
      p->letra = p->nova ? 0 : monta_letra(d, p->num);
    }
}

/* Pula para a divisao do disco anterior (dir < 0) ou do proximo. */
static void pula_disco(int dir) {
  int d = dsel + (dir < 0 ? n_discos - 1 : 1), i;
  /* <- numa particao: primeiro volta a divisao do proprio disco */
  if (dir < 0 && psel >= 0) d = dsel;
  d %= n_discos;
  for (i = 0; i < n_lin; i++)
    if (lin_d[i] == d && lin_p[i] < 0) {
      sel = i;
      topo = i;
      break;
    }
}

int tela_partes(void) {
  letras();
  monta_linhas();
  for (;;) {
    int k;
    desenha();
    k = tecla(0);
    if (k == K_NADA) continue;
    if (k == K_UP) sel--;
    else if (k == K_DOWN) sel++;
    else if (k == K_PGUP) sel -= LINHAS;
    else if (k == K_PGDN) sel += LINHAS;
    else if (k == K_HOME) sel = 0;
    else if (k == K_END) sel = n_lin - 1;
    else if (k == K_F(1) || k == '?') ajuda();
    else if (k == K_F(3) || k == K_TAB) return 1;
    else if (k == K_F(10) || k == K_ESC || k == K_EOF || k == 'q' || k == 'Q') {
      int d, p = 0;
      for (d = 0; d < n_discos; d++) p |= discos[d].pendente;
      if (!p || pergunta(" Sair ", "Ha alteracoes nao gravadas.\nSair e perder essas alteracoes?")) return 0;
    }
    if (!n_discos) continue;
    acerta_sel();
    if (k == K_LEFT || k == K_RIGHT) {
      pula_disco(k == K_LEFT ? -1 : 1);
    } else if (k == K_F(5) || k == 'r' || k == 'R') {
      int d, p = 0;
      for (d = 0; d < n_discos; d++) p |= discos[d].pendente;
      if (!p || pergunta(" Alteracoes nao gravadas ", "Ha alteracoes nao gravadas.\nDescartar e ler os discos de novo?")) {
        monta_le();
        for (d = 0; d < n_discos; d++) disco_le(d);
        monta_linhas();
      }
    } else if (k == K_ENTER) detalhes();
    else if (k == K_F(4) || k == 'm' || k == 'M') monta_sel();
    else if (k == K_F(6) || k == 'u' || k == 'U') desmonta_sel();
    else if (k == K_F(7) || k == 'c' || k == 'C') cria();
    else if (k == K_F(8) || k == K_DEL) apaga();
    else if (k == K_F(2) || k == 'n' || k == 'N') renomeia();
    else if (k == 't' || k == 'T') troca_tipo();
    else if (k == K_F(9) || k == 'g' || k == 'G') grava();
    acerta_sel();
  }
}
