/* MONTA.C - Montar e desmontar, e a tela das unidades.
 *
 * Montar uma particao de outro SSD e o "mount nvme DISCO PART L:" do prompt
 * (somente leitura, NTFS ou FAT32). O kernel nao diz de que particao veio
 * cada letra; o SPART anota as montagens que fez em Z:\SPART.MNT (Z: e o
 * disco na RAM: some no reboot, junto com as montagens). */
#include "SPART.H"

#define ARQ_MNT "Z:\\SPART.MNT"
#define MAX_MNT 26

struct mnt {
  int letra, disco, num;
};
static struct mnt mnts[MAX_MNT];
static int n_mnts;

static int montada(int letra) {
  if (letra < 'A' || letra > 'Z') return 0;
  return (k_drive_mask() >> (letra - 'A')) & 1;
}

static void salva(void) {
  char buf[MAX_MNT * 16];
  int i, n = 0;
  for (i = 0; i < n_mnts; i++)
    n += sprintf(buf + n, "%c %d %d\n", mnts[i].letra, mnts[i].disco, mnts[i].num);
  if (n) k_fsave(ARQ_MNT, buf, n);
  else k_fdelete(ARQ_MNT);
}

void monta_le(void) {
  char buf[MAX_MNT * 16 + 1];
  int n, i = 0, mudou = 0;
  n_mnts = 0;
  n = k_fload(ARQ_MNT, buf, sizeof buf - 1);
  if (n <= 0) return;
  buf[n] = 0;
  while (buf[i] && n_mnts < MAX_MNT) {
    struct mnt m;
    char L;
    if (sscanf(buf + i, "%c %d %d", &L, &m.disco, &m.num) == 3) {
      m.letra = L;
      /* letra que sumiu (remontada por fora) sai da lista */
      if (montada(m.letra)) mnts[n_mnts++] = m;
      else mudou = 1;
    }
    while (buf[i] && buf[i] != '\n') i++;
    if (buf[i]) i++;
  }
  if (mudou) salva();
}

int monta_letra(int d, int num) {
  int i;
  for (i = 0; i < n_mnts; i++)
    if (mnts[i].disco == d && mnts[i].num == num) return mnts[i].letra;
  return 0;
}

static void esquece(int letra) {
  int i;
  for (i = 0; i < n_mnts; i++)
    if (mnts[i].letra == letra) {
      mnts[i] = mnts[--n_mnts];
      i--;
    }
}

/* Saida do comando sem as linhas vazias do fim. */
static void roda(const char* cmd, char* out, int max) {
  char linha_[128];
  int len = 0;
  strncpy(linha_, cmd, sizeof linha_ - 1);
  linha_[sizeof linha_ - 1] = 0;
  out[0] = 0;
  k_shell_capture(linha_, out, max, &len);
  len = tam(out);
  while (len > 0 && (out[len - 1] == '\n' || out[len - 1] == '\r')) out[--len] = 0;
}

int monta(int d, int num, int letra, char* msg, int max) {
  char cmd[48];
  if (montada(letra)) {
    sprintf(msg, "%c: ja esta em uso.", letra);
    return -1;
  }
  sprintf(cmd, "mount nvme %d %d %c:", d, num, letra);
  roda(cmd, msg, max);
  if (!montada(letra)) {
    if (!msg[0]) sprintf(msg, "O kernel nao montou a particao em %c:.", letra);
    return -1;
  }
  esquece(letra);
  if (n_mnts < MAX_MNT) {
    mnts[n_mnts].letra = letra;
    mnts[n_mnts].disco = d;
    mnts[n_mnts].num = num;
    n_mnts++;
  }
  salva();
  return 0;
}

int desmonta(int letra, char* msg, int max) {
  int (*k_p_umount)(int letter);
  int r, pen = k_pendrive(0, 0, 0, 0);
  (void)max;
  if (letra == 'C' || letra == 'Z' || letra == 'D') {
    sprintf(msg, "%c: e do sistema e nao se desmonta.", letra);
    return -1;
  }
  if (!montada(letra)) {
    sprintf(msg, "%c: nao esta montada.", letra);
    esquece(letra);
    salva();
    return -1;
  }
  if (pen > 0 && pen == letra) {
    r = k_pendrive(3, 0, 0, 0);
    if (r == 0) {
      sprintf(msg, "Pendrive %c: solto. Ja pode tirar da porta USB.", letra);
      return 0;
    }
    strcpy(msg, "O pendrive nao estava montado.");
    return -1;
  }
  k_p_umount = (int (*)(int))k_dl_sym(0, "k_umount", 0);
  if (!k_p_umount) {
    sprintf(msg, "Este kernel nao desmonta unidades (falta k_umount).\n"
                 "%c: fica montada ate o proximo boot, ou ate montar\n"
                 "outra particao na mesma letra.", letra);
    return -1;
  }
  r = k_p_umount(letra);
  if (r != 0 || montada(letra)) {
    sprintf(msg, "O kernel recusou desmontar %c: (erro %d).", letra, r);
    return -1;
  }
  esquece(letra);
  salva();
  sprintf(msg, "%c: desmontada.", letra);
  return 0;
}

int letra_livre(void) {
  int L, pen = k_pendrive(0, 0, 0, 0);
  if (pen < 0) pen = -pen;
  for (L = 'W'; L >= 'E'; L--) {
    if (L == pen || L == 'U') continue;
    if (!montada(L)) return L;
  }
  return 0;
}

/* ---------------- tela das unidades ---------------- */

#define UR 1
#define UC 0
#define UH (ROWS - 3)
#define UW (COLS - 2)
#define ULIN (UH - 8)

static const char* const rotulos_u[10] = {
  "Ajuda", "", "Discos", "Pendrv", "Atualiz", "Desmont", "", "", "", "Sair"
};

struct unid {
  int letra;
  char desc[64];
  char origem[24];
  int tem_esp;
  unsigned total_kb, livre_kb;
};
static struct unid unids[26];
static int n_unids, sel_u;

static void le_unidades(void) {
  static char saida[4096];
  unsigned mask = k_drive_mask();
  int L, i;
  monta_le();
  roda("mount", saida, sizeof saida);
  n_unids = 0;
  for (L = 'A'; L <= 'Z'; L++) {
    struct unid* u;
    const char* p;
    if (!((mask >> (L - 'A')) & 1)) continue;
    u = &unids[n_unids++];
    memset(u, 0, sizeof *u);
    u->letra = L;
    /* a linha "X:  tipo ..." do mount sem argumentos */
    for (p = saida; *p; ) {
      if (p[0] == L && p[1] == ':' && p[2] == ' ') {
        int k = 0;
        p += 2;
        while (*p == ' ') p++;
        while (p[k] && p[k] != '\n' && k < 63) {
          u->desc[k] = p[k];
          k++;
        }
        u->desc[k] = 0;
        break;
      }
      while (*p && *p != '\n') p++;
      if (*p) p++;
    }
    for (i = 0; i < n_mnts; i++)
      if (mnts[i].letra == L) sprintf(u->origem, "NVMe %d, part. %d", mnts[i].disco, mnts[i].num);
    if (L == k_pendrive(0, 0, 0, 0)) strcpy(u->origem, "pendrive USB");
    if (k_dfree(L, &u->total_kb, &u->livre_kb) == 0 && u->total_kb) u->tem_esp = 1;
  }
  if (sel_u >= n_unids) sel_u = n_unids - 1;
  if (sel_u < 0) sel_u = 0;
}

static void fmt_kb(char* out, unsigned kb) {
  fmt_setores(out, (unsigned long long)kb * 2);
}

static void desenha_u(void) {
  int r = UR, c = UC, i;
  char buf[160], a[16], b[16];
  fundo();
  menu_topo(1);
  teclas(rotulos_u);
  sprintf(buf, " Unidades montadas (%d) ", n_unids);
  janela(r, c, UH, UW, buf);
  textow(r + 1, c + 3, "Letras que o SODOS esta usando agora, com o espaco livre de cada uma.", UW - 6, C_FORTE);
  textow(r + 2, c + 3, "Para montar a particao de um SSD, va em Discos (F3) e aperte F4 nela.", UW - 6, C_JANELA);
  separador(r + 3, c, UW);
  linha(r + 4, c + 1, UW - 2, ' ', C_CABECA);
  sprintf(buf, "%-3s %-30s %-18s %9s %9s  %s", "UN", "TIPO", "ORIGEM", "TOTAL", "LIVRE", "USO");
  texto(r + 4, c + 3, buf, C_CABECA);
  for (i = 0; i < ULIN; i++) {
    int y = r + 5 + i, cor;
    const struct unid* u;
    if (i >= n_unids) {
      linha(y, c + 1, UW - 2, ' ', C_PAINEL);
      continue;
    }
    u = &unids[i];
    cor = i == sel_u ? C_SELECAO : COR(AZUL, u->origem[0] ? CIANO_CLARO : BRANCO);
    if (u->tem_esp) {
      fmt_kb(a, u->total_kb);
      fmt_kb(b, u->livre_kb);
    } else {
      strcpy(a, "-");
      strcpy(b, "-");
    }
    sprintf(buf, "%c:  %-30.30s %-18.18s %9s %9s", u->letra, u->desc, u->origem, a, b);
    linha(y, c + 1, UW - 2, ' ', cor);
    poe(y, c + 1, i == sel_u ? G_ARROW : ' ', cor);
    texto(y, c + 3, buf, cor);
    if (u->tem_esp && UW - 80 > 4) {
      unsigned usado = u->total_kb - u->livre_kb;
      int bw = UW - 80;
      if (bw > 30) bw = 30;
      barra(y, c + 76, bw, usado, u->total_kb);
      pinta(y, c + 76, bw, i == sel_u ? COR(BRANCO, AZUL) : COR(AZUL, AMARELO));
    }
  }
  separador(r + UH - 3, c, UW);
  if (n_unids) {
    const struct unid* u = &unids[sel_u];
    if (u->origem[0]) sprintf(buf, "%c: veio de %s. F6 desmonta.", u->letra, u->origem);
    else if (u->letra == 'C' || u->letra == 'Z') sprintf(buf, "%c: e disco na RAM do sistema.", u->letra);
    else if (u->letra == 'D') strcpy(buf, "D: e o disco do sistema (SODOSHD).");
    else sprintf(buf, "%c: %s", u->letra, u->desc);
    textow(r + UH - 2, c + 3, buf, UW - 6, C_FORTE);
  }
}

static void ajuda_u(void) {
  aviso(" Ajuda: Unidades ",
        "Unidades: as letras montadas agora\n"
        "\n"
        "Setas          escolhem a unidade\n"
        "F4 ou P        procura o pendrive USB e monta\n"
        "F5 ou R        atualiza\n"
        "F6 ou Del      desmonta a unidade (pendrive: solta para tirar)\n"
        "F3 ou Tab      volta aos discos   F10 ou Esc  sai\n"
        "\n"
        "ORIGEM mostra as particoes que o SPART montou (anotadas\n"
        "em Z:\\SPART.MNT, que some no reboot junto com elas).");
}

int tela_unidades(void) {
  char msg[512];
  le_unidades();
  for (;;) {
    int k;
    desenha_u();
    k = tecla(3000);
    if (k == K_NADA || k == K_F(5) || k == 'r' || k == 'R') {
      le_unidades();
    } else if (k == K_UP) {
      if (sel_u > 0) sel_u--;
    } else if (k == K_DOWN) {
      if (sel_u < n_unids - 1) sel_u++;
    } else if (k == K_HOME) {
      sel_u = 0;
    } else if (k == K_END) {
      sel_u = n_unids - 1;
    } else if (k == K_F(1) || k == '?') {
      ajuda_u();
    } else if (k == K_F(3) || k == K_TAB || k == 'd' || k == 'D') {
      return 1;
    } else if (k == K_F(4) || k == 'p' || k == 'P') {
      int r;
      msg[0] = 0;
      r = k_pendrive(1, 0, msg, sizeof msg);
      if (r > 0) sprintf(msg + tam(msg), "%sPendrive montado em %c:", msg[0] ? "\n" : "", r);
      else if (!msg[0]) strcpy(msg, "Nenhum pendrive USB encontrado.");
      aviso(" Pendrive ", msg);
      le_unidades();
    } else if ((k == K_F(6) || k == K_DEL) && n_unids) {
      char q[64];
      int L = unids[sel_u].letra;
      sprintf(q, "Desmontar %c:?", L);
      if (pergunta(" Desmontar ", q)) {
        desmonta(L, msg, sizeof msg);
        aviso(" Desmontar ", msg);
        le_unidades();
      }
    } else if (k == K_F(10) || k == K_ESC || k == K_EOF || k == 'q' || k == 'Q') {
      return 0;
    }
  }
}
