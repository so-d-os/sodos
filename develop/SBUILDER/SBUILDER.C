/* SBUILDER.C - acompanhamento de compilacao do SODOS, em modo texto (como o
 * TOP). Mostra o que esta sendo compilado (Kernel, Wine...), o andamento e
 * ONDE a compilacao roda:
 *
 *   Na VM            gcc/make no Linux do WSL. Quem olha e o VIGIA.PY, dentro
 *                    da VM: ele grava o estado em Z:\SBUILD.STA uma vez por
 *                    segundo e este programa le. O SBUILDER liga o vigia
 *                    sozinho (WSL exec sh .../VIGIA.SH) se a VM estiver ligada.
 *   Direto no SODOS  CC.EXE, NASM.EXE, KLD.EXE, MAKE.EXE na lista de
 *                    programas (k_ps). O KBUILD.BAT grava a etapa em
 *                    Z:\SBUILD.DOS ("n total fonte"), e dai vem o andamento.
 *
 * Compilar (BUILD.BAT):
 *   cc -I D:\SOURCE\SODOS\src13\c_compiler\include\ -L D:\ -o SBUILDER.EXE SBUILDER.C TELA.C
 * Uso: SBUILDER          tela (F1 ajuda, F4 religa o vigia, F10 sai)
 *      SBUILDER -l       imprime o estado e sai (WIN, saida desviada, scripts)
 *      SBUILDER -c KERNEL WINE APPS WIN PAK   pede a compilacao (o mesmo do F2)
 *      SBUILDER -d       mostra o que o deploy (F3) atualizaria */
#include "SB.H"

#define MAXB 4
#define HIST 40
#define ATUALIZA 500

struct build {
  char alvo[40], pasta[128], cmd[160], arq[128], fase[16];
  unsigned inicio, feito, total;
};
struct ultimo {
  int tem, ok;
  char alvo[40], cmd[160];
  unsigned fim, dur, feito, total;
};
struct estado_vm {
  int valido;           /* o arquivo existe e esta inteiro */
  unsigned seq, agora;
  int n;
  struct build b[MAXB];
  struct ultimo u;
};

static struct estado_vm vm;
static int vm_ligada;          /* SET WSL=1 */
static int vigia_vivo;         /* o seq andou nos ultimos 10 s */
static int vigia_visto;        /* ja lemos um seq */
static unsigned seq_ant, seq_ms, inicio_ms, liga_ms;
static int liga_n;
static char vigia_sh[200] = "/d/SOURCE/SODOS/develop/SBUILDER/VIGIA.SH";

/* compilacao direta no SODOS */
static const char* const ferramentas[] = { "CC.EXE", "NASM.EXE", "KLD.EXE", "MAKE.EXE", "LINK.EXE", "LINK64.EXE" };
#define N_FERR 6
static struct k_proc procs[512];
static int dir_ativa;          /* ha (ou houve ha menos de 3 s) ferramenta rodando */
static unsigned dir_visto_ms, dir_inicio_ms, dir_fim_ms, dir_dur_ms;
static char dir_quem[80];      /* "CC.EXE (pid 12)" */
static char dos_txt[160], dos_ini[160];
static int dos_vale;           /* o SBUILD.DOS e desta compilacao */
static unsigned dos_n, dos_tot;
static char dos_arq[128];

/* arquivos recentes */
static char hist[HIST][100];
static int hist_n;
static char hist_ult[140];

/* CPUs */
static struct k_cpu_stat cpu[16], cpu_ant[16];
static int ncpu, cpu_tem;

static void copia(char* d, const char* s, int max) {
  int i = 0;
  while (i < max - 1 && s[i]) {
    d[i] = s[i];
    i++;
  }
  d[i] = 0;
}

static unsigned num(const char* s) {
  unsigned v = 0;
  while (*s >= '0' && *s <= '9') v = v * 10u + (unsigned)(*s++ - '0');
  return v;
}

static int igual_nc(const char* a, const char* b) {
  for (; *a && *b; a++, b++) {
    int x = *a, y = *b;
    if (x >= 'a' && x <= 'z') x -= 32;
    if (y >= 'a' && y <= 'z') y -= 32;
    if (x != y) return 0;
  }
  return !*a && !*b;
}

/* "1:02:03" ou "2:05" */
static void hms(char* out, unsigned s) {
  if (s >= 3600u) sprintf(out, "%u:%02u:%02u", s / 3600u, s / 60u % 60u, s % 60u);
  else sprintf(out, "%u:%02u", s / 60u, s % 60u);
}

/* Le um arquivo pequeno inteiro; devolve o tamanho ou -1. */
static int le_arq(const char* nome, char* buf, int max) {
  FILE* f = fopen(nome, "rb");
  int n;
  if (!f) return -1;
  n = (int)fread(buf, 1, (size_t)(max - 1), f);
  fclose(f);
  if (n < 0) n = 0;
  buf[n] = 0;
  return n;
}

/* ---------- estado da VM (Z:\SBUILD.STA) ---------- */
static void campo_build(struct build* b, const char* k, const char* v) {
  if (!strcmp(k, "alvo")) copia(b->alvo, v, sizeof b->alvo);
  else if (!strcmp(k, "pasta")) copia(b->pasta, v, sizeof b->pasta);
  else if (!strcmp(k, "cmd")) copia(b->cmd, v, sizeof b->cmd);
  else if (!strcmp(k, "arq")) copia(b->arq, v, sizeof b->arq);
  else if (!strcmp(k, "fase")) copia(b->fase, v, sizeof b->fase);
  else if (!strcmp(k, "inicio")) b->inicio = num(v);
  else if (!strcmp(k, "feito")) b->feito = num(v);
  else if (!strcmp(k, "total")) b->total = num(v);
}

static void le_vm(void) {
  static char buf[8192];
  static struct estado_vm novo;
  char* p;
  int n, fim = 0, cab = 0;
  n = le_arq("Z:\\SBUILD.STA", buf, (int)sizeof buf);
  if (n <= 0) n = le_arq("D:\\TEMP\\SBUILD.STA", buf, (int)sizeof buf);
  if (n <= 0) {
    vm.valido = 0;
    return;
  }
  memset(&novo, 0, sizeof novo);
  novo.u.ok = -1;
  p = buf;
  while (*p) {
    char* l = p;
    char* v;
    while (*p && *p != '\n' && *p != '\r') p++;
    while (*p == '\n' || *p == '\r') *p++ = 0;
    if (!strcmp(l, "SBUILD 1")) {
      cab = 1;
      continue;
    }
    if (!strcmp(l, "FIM")) {
      fim = 1;
      break;
    }
    v = strchr(l, '=');
    if (!v) continue;
    *v++ = 0;
    if (!strcmp(l, "seq")) novo.seq = num(v);
    else if (!strcmp(l, "agora")) novo.agora = num(v);
    else if (!strcmp(l, "n")) novo.n = (int)num(v);
    else if (l[0] == 'b' && l[1] >= '0' && l[1] <= '9' && l[2] == '.') {
      int i = l[1] - '0';
      if (i < MAXB) campo_build(&novo.b[i], l + 3, v);
    } else if (l[0] == 'u' && l[1] == '.') {
      const char* k = l + 2;
      novo.u.tem = 1;
      if (!strcmp(k, "alvo")) copia(novo.u.alvo, v, sizeof novo.u.alvo);
      else if (!strcmp(k, "cmd")) copia(novo.u.cmd, v, sizeof novo.u.cmd);
      else if (!strcmp(k, "fim")) novo.u.fim = num(v);
      else if (!strcmp(k, "dur")) novo.u.dur = num(v);
      else if (!strcmp(k, "feito")) novo.u.feito = num(v);
      else if (!strcmp(k, "total")) novo.u.total = num(v);
      else if (!strcmp(k, "ok")) novo.u.ok = v[0] == '-' ? -1 : (int)num(v);
    }
  }
  /* pego no meio da gravacao: fica o que ja tinhamos */
  if (!cab || !fim) return;
  if (novo.n > MAXB) novo.n = MAXB;
  novo.valido = 1;
  memcpy(&vm, &novo, sizeof vm);
}

static void confere_vigia(void) {
  char v[8];
  unsigned agora = k_ms();
  vm_ligada = k_getenv("WSL", v, (int)sizeof v) > 0 && v[0] == '1';
  if (vm.valido) {
    if (!vigia_visto) {
      vigia_visto = 1;
      seq_ant = vm.seq;
    } else if (vm.seq != seq_ant) {
      seq_ant = vm.seq;
      seq_ms = agora;
      vigia_vivo = 1;
    }
  }
  if (vigia_vivo && agora - seq_ms > 10000u) vigia_vivo = 0;
  if (!vm_ligada) vigia_vivo = 0;
}

/* Liga o vigia na VM. O WSL exec escreve na tela: quem chama redesenha tudo. */
static void liga_vigia(void) {
  char cmd[260];
  sprintf(cmd, "WSL exec sh %s", vigia_sh);
  system(cmd);
  liga_ms = k_ms();
  liga_n++;
}

/* D:\X\Y\SBUILDER.EXE -> /d/X/Y/VIGIA.SH */
static void acha_vigia(const char* exe) {
  char t[200];
  int i, n, corte = -1;
  if (!exe || !exe[0] || exe[1] != ':') return;
  n = (int)strlen(exe);
  if (n > 150) return;
  for (i = 0; i < n; i++)
    if (exe[i] == '\\' || exe[i] == '/') corte = i;
  if (corte < 2) return;
  t[0] = '/';
  t[1] = (char)(exe[0] >= 'A' && exe[0] <= 'Z' ? exe[0] + 32 : exe[0]);
  for (i = 2; i <= corte; i++) t[i] = (char)(exe[i] == '\\' ? '/' : exe[i]);
  strcpy(t + corte + 1, "VIGIA.SH");
  /* so vale se o VIGIA.SH mora ao lado do EXE (instalado em D:\SODOS\BIN,
   * fica o caminho da pasta dos fontes) */
  {
    char w[200];
    FILE* f;
    memcpy(w, exe, (size_t)(corte + 1));
    strcpy(w + corte + 1, "VIGIA.SH");
    f = fopen(w, "rb");
    if (!f) return;
    fclose(f);
  }
  strcpy(vigia_sh, t);
}

/* ---------- pedido de compilacao (F2 -> COMPILA.SH na VM) ---------- */
struct pedido {
  int valido, rodando;
  char lista[64], atual[16], res[160];
  unsigned i, n, inicio, fim;
};
static struct pedido job;

#define N_COMP 5
#define C_WIN 3
#define C_PAK 4
static const char* const comp_nome[N_COMP] = { "KERNEL", "WINE", "APPS", "WIN", "PAK" };
static const char* const comp_desc[N_COMP] = {
  "kernel_multiboot.elf",
  "WINE.DLL (programas do Windows)",
  "c_compiler: LIBC, drivers e programas do SODOS",
  "visual: programas do WIN, temas, papeis de parede e fontes",
  "sodos.pak: pacote de boot (FAT32.DLL e DISKSYNC.EXE do Z:)",
};
static int comp_marca[N_COMP];

static void le_job(void) {
  static char buf[1024];
  struct pedido novo;
  char* p;
  int n, cab = 0, fim = 0;
  n = le_arq("Z:\\SBUILD.JOB", buf, (int)sizeof buf);
  if (n <= 0) n = le_arq("D:\\TEMP\\SBUILD.JOB", buf, (int)sizeof buf);
  if (n <= 0) {
    job.valido = 0;
    return;
  }
  memset(&novo, 0, sizeof novo);
  p = buf;
  while (*p) {
    char* l = p;
    char* v;
    while (*p && *p != '\n' && *p != '\r') p++;
    while (*p == '\n' || *p == '\r') *p++ = 0;
    if (!strcmp(l, "SBJOB 1")) {
      cab = 1;
      continue;
    }
    if (!strcmp(l, "FIM")) {
      fim = 1;
      break;
    }
    v = strchr(l, '=');
    if (!v) continue;
    *v++ = 0;
    if (!strcmp(l, "estado")) novo.rodando = !strcmp(v, "rodando");
    else if (!strcmp(l, "lista")) copia(novo.lista, v, sizeof novo.lista);
    else if (!strcmp(l, "atual")) copia(novo.atual, v, sizeof novo.atual);
    else if (!strcmp(l, "res")) copia(novo.res, v, sizeof novo.res);
    else if (!strcmp(l, "i")) novo.i = num(v);
    else if (!strcmp(l, "n")) novo.n = num(v);
    else if (!strcmp(l, "inicio")) novo.inicio = num(v);
    else if (!strcmp(l, "fim")) novo.fim = num(v);
  }
  if (!cab || !fim) return;
  novo.valido = 1;
  memcpy(&job, &novo, sizeof job);
}

/* "KERNEL:0:368 WINE:2 " -> "KERNEL ok (build 368), WINE ERRO 2" */
static void texto_res(char* out, int max, const char* res) {
  int o = 0;
  out[0] = 0;
  while (*res) {
    char nome[16], t[64];
    unsigned rc, b = 0;
    int k = 0;
    while (*res == ' ') res++;
    if (!*res) break;
    while (*res && *res != ':' && *res != ' ' && k < 15) nome[k++] = *res++;
    nome[k] = 0;
    rc = *res == ':' ? num(++res) : 0;
    while (*res && *res != ':' && *res != ' ') res++;
    if (*res == ':') b = num(++res);
    while (*res && *res != ' ') res++;
    if (rc) sprintf(t, "%s ERRO %u", nome, rc);
    else if (b) sprintf(t, "%s ok (build %u)", nome, b);
    else sprintf(t, "%s ok", nome);
    if (o + (int)strlen(t) + 3 >= max) break;
    if (o) {
      strcpy(out + o, ", ");
      o += 2;
    }
    strcpy(out + o, t);
    o += (int)strlen(t);
  }
}

/* Numero do build dentro do kernel instalado ("SODOS 1.0 build N"); 0 se nao achou. */
static unsigned build_do_boot(void) {
  static char b[65536 + 64];
  static const char marca[] = "SODOS 1.0 build ";
  FILE* f = fopen("D:\\BOOT\\KERNEL.ELF", "rb");
  int sobra = 0, n, i, m = (int)sizeof marca - 1;
  unsigned achou = 0;
  if (!f) return 0;
  while (!achou && (n = (int)fread(b + sobra, 1, 65536, f)) > 0) {
    n += sobra;
    for (i = 0; i + m + 6 < n; i++) {
      if (b[i] == 'S' && !memcmp(b + i, marca, (size_t)m) && b[i + m] >= '0' && b[i + m] <= '9') {
        b[n] = 0;
        achou = num(b + i + m);
        break;
      }
    }
    sobra = n < 48 ? n : 48;
    memmove(b, b + n - sobra, (size_t)sobra);
  }
  fclose(f);
  return achou;
}

/* O proximo build do kernel: maior entre kernel\BUILD e o do BOOT, mais 1. */
static unsigned proximo_build(void) {
  char t[32];
  unsigned a = 0, b = build_do_boot();
  if (le_arq("D:\\SOURCE\\SODOS\\src13\\kernel\\BUILD", t, (int)sizeof t) > 0) a = num(t);
  return (a > b ? a : b) + 1u;
}

/* Manda a VM compilar os componentes ("KERNEL WINE"). 0 se pediu. */
static int pede_compilacao(const char* comps) {
  char cmd[300], sh[200];
  int n = (int)strlen(vigia_sh);
  if (n < 8) return -1;
  strcpy(sh, vigia_sh);
  strcpy(sh + n - 8, "COMPILA.SH");     /* no lugar de VIGIA.SH */
  sprintf(cmd, "WSL exec sh %s %s", sh, comps);
  system(cmd);
  return 0;
}

/* ---------- deploy (F3 -> DEPLOY.SH na VM; estado em Z:\SBUILD.DEP) ---------- */
struct deploy {
  int valido;
  char id[24], estado[16], backup[100];
  int c[N_COMP];             /* 1 precisa, 0 em dia, 2 instalado mais novo, -1 nao compilado */
  char ct[N_COMP][140];
  int rtem[N_COMP], r[N_COMP];   /* resultado da troca: 0 ok */
  char rt[N_COMP][140];
};
static struct deploy dep;

static int comp_indice(const char* nome) {
  int k;
  for (k = 0; k < N_COMP; k++)
    if (igual_nc(nome, comp_nome[k])) return k;
  return -1;
}

static void le_dep(void) {
  static char buf[4096];
  static struct deploy novo;
  char* p;
  int n, cab = 0, fim = 0;
  n = le_arq("Z:\\SBUILD.DEP", buf, (int)sizeof buf);
  if (n <= 0) n = le_arq("D:\\TEMP\\SBUILD.DEP", buf, (int)sizeof buf);
  if (n <= 0) {
    dep.valido = 0;
    return;
  }
  memset(&novo, 0, sizeof novo);
  p = buf;
  while (*p) {
    char* l = p;
    char* v;
    while (*p && *p != '\n' && *p != '\r') p++;
    while (*p == '\n' || *p == '\r') *p++ = 0;
    if (!strcmp(l, "SBDEP 1")) {
      cab = 1;
      continue;
    }
    if (!strcmp(l, "FIM")) {
      fim = 1;
      break;
    }
    v = strchr(l, '=');
    if (!v) continue;
    *v++ = 0;
    if (!strcmp(l, "id")) copia(novo.id, v, sizeof novo.id);
    else if (!strcmp(l, "estado")) copia(novo.estado, v, sizeof novo.estado);
    else if (!strcmp(l, "backup")) copia(novo.backup, v, sizeof novo.backup);
    else if ((l[0] == 'c' || l[0] == 'r') && l[1] == '.') {
      int k = comp_indice(l + 2), neg = v[0] == '-', val;
      const char* t = v;
      if (k < 0) continue;
      val = (int)num(v + neg);
      if (neg) val = -val;
      while (*t && *t != ' ') t++;
      while (*t == ' ') t++;
      if (l[0] == 'c') {
        novo.c[k] = val;
        copia(novo.ct[k], t, sizeof novo.ct[0]);
      } else {
        novo.rtem[k] = 1;
        novo.r[k] = val;
        copia(novo.rt[k], t, sizeof novo.rt[0]);
      }
    }
  }
  if (!cab || !fim) return;
  novo.valido = 1;
  memcpy(&dep, &novo, sizeof dep);
}

/* Roda um script da pasta do SBUILDER na VM (o script volta na hora). */
static void roda_sh(const char* nome, const char* args) {
  char cmd[320], sh[200];
  int n = (int)strlen(vigia_sh);
  if (n < 8) return;
  strcpy(sh, vigia_sh);
  strcpy(sh + n - 8, nome);     /* no lugar de VIGIA.SH */
  sprintf(cmd, "WSL exec sh %s %s", sh, args);
  system(cmd);
}

static const char* nome_situacao(int c) {
  return c == 1 ? "PRECISA ATUALIZAR" : c == 0 ? "em dia" : c == 2 ? "instalado e mais novo" : "nao compilado";
}

/* ---------- compilacao direta no SODOS ---------- */
static void le_direto(void) {
  static char buf[200];
  unsigned agora = k_ms();
  int n = k_ps(procs, 512), i, k, achou = 0;
  char quem[80];
  quem[0] = 0;
  for (i = 0; i < n; i++) {
    for (k = 0; k < N_FERR; k++) {
      if (igual_nc(procs[i].name, ferramentas[k])) {
        if (!achou) sprintf(quem, "%s (pid %u)", ferramentas[k], procs[i].pid);
        achou++;
      }
    }
  }
  buf[0] = 0;
  le_arq("Z:\\SBUILD.DOS", buf, (int)sizeof buf);
  for (i = 0; buf[i]; i++)
    if (buf[i] == '\r' || buf[i] == '\n') buf[i] = 0;
  if (achou) {
    if (!dir_ativa) {
      dir_ativa = 1;
      dir_inicio_ms = agora;
      copia(dos_ini, buf, sizeof dos_ini);
      /* comecou agora pela etapa 1 ou 2: e o KBUILD desta vez */
      dos_vale = num(buf) >= 1u && num(buf) <= 2u;
    }
    dir_visto_ms = agora;
    copia(dir_quem, quem, sizeof dir_quem);
  } else if (dir_ativa && agora - dir_visto_ms > 3000u) {
    dir_ativa = 0;
    dir_fim_ms = dir_visto_ms;
    dir_dur_ms = dir_visto_ms - dir_inicio_ms;
  }
  if (dir_ativa) {
    if (strcmp(buf, dos_ini)) dos_vale = 1;     /* andou durante esta compilacao */
    if (strcmp(buf, dos_txt)) copia(dos_txt, buf, sizeof dos_txt);
    dos_n = dos_tot = 0;
    dos_arq[0] = 0;
    if (dos_vale) {
      const char* p = dos_txt;
      dos_n = num(p);
      while (*p && *p != ' ') p++;
      while (*p == ' ') p++;
      dos_tot = num(p);
      while (*p && *p != ' ') p++;
      while (*p == ' ') p++;
      copia(dos_arq, p, sizeof dos_arq);
    }
  }
}

/* ---------- CPUs ---------- */
static void le_cpu(void) {
  int i;
  if (ncpu > 0) {
    memcpy(cpu_ant, cpu, sizeof cpu);
    cpu_tem = 1;
  }
  ncpu = k_cpu_count();
  if (ncpu < 0) ncpu = 0;
  if (ncpu > 16) ncpu = 16;
  for (i = 0; i < ncpu; i++) {
    memset(&cpu[i], 0, sizeof cpu[i]);
    k_cpu_stat(i, &cpu[i]);
  }
}

static unsigned cpu_pct(int i) {
  unsigned b, t;
  if (i < 0 || i >= ncpu || !cpu_tem) return 0;
  b = cpu[i].busy_ms - cpu_ant[i].busy_ms;
  t = b + (cpu[i].idle_ms - cpu_ant[i].idle_ms);
  if (!t || t > 0x80000000u) return 0;
  return (unsigned)((unsigned long long)b * 100u / t);
}

/* ---------- arquivos recentes ---------- */
static void hist_poe(const char* alvo, const char* fase, const char* arq, unsigned n, unsigned tot) {
  char l[140], ch[140];
  int i;
  if (!arq[0]) return;
  sprintf(ch, "%s|%s", alvo, arq);
  if (!strcmp(ch, hist_ult)) return;
  copia(hist_ult, ch, sizeof hist_ult);
  if (tot) sprintf(l, "%3u/%-3u  %-10.10s %-10.10s %.60s", n, tot, alvo, fase, arq);
  else sprintf(l, "%7u  %-10.10s %-10.10s %.60s", n, alvo, fase, arq);
  if (hist_n == HIST) {
    for (i = 1; i < HIST; i++) strcpy(hist[i - 1], hist[i]);
    hist_n--;
  }
  copia(hist[hist_n++], l, sizeof hist[0]);
}

static void le_tudo(void) {
  le_vm();
  le_job();
  le_dep();
  confere_vigia();
  le_direto();
  le_cpu();
  if (vigia_vivo && vm.n > 0) {
    const struct build* b = &vm.b[0];
    hist_poe(b->alvo, b->fase, b->arq, b->feito + 1, b->total);
  } else if (dir_ativa && dos_vale) {
    hist_poe("Kernel", "direto", dos_arq, dos_n, dos_tot);
  }
}

/* ---------- tela ---------- */
#define JR 1
#define JC 0
#define JH (ROWS - 3)
#define JW (COLS - 2)
#define ROT 2            /* coluna do rotulo */
#define VAL 14           /* coluna do valor */

static const char* const rotulos[10] = {
  "Ajuda", "Iniciar", "Deploy", "Vigia", "Atualiz", "", "", "", "", "Sair"
};

static void campo(int r, const char* rot, const char* val, int cor) {
  textow(JR + r, JC + ROT, rot, VAL - ROT, C_JANELA);
  textow(JR + r, JC + VAL, val, JW - VAL - 2, cor);
}

static void andamento(int r, unsigned feito, unsigned total, unsigned seg) {
  char b[80], t[16], f[16];
  int w = JW - VAL - 22;
  if (w < 10) w = 10;
  if (w > 60) w = 60;
  textow(JR + r, JC + ROT, "Andamento", VAL - ROT, C_JANELA);
  if (total) {
    if (feito > total) feito = total;
    barra(JR + r, JC + VAL, w, feito, total);
    sprintf(b, " %u/%u  %u%%", feito, total, feito * 100u / total);
    textow(JR + r, JC + VAL + w, b, JW - VAL - w - 2, C_FORTE);
  } else {
    sprintf(b, "%u arquivo(s) (sem total: compilacao sem make)", feito);
    textow(JR + r, JC + VAL, b, JW - VAL - 2, C_FORTE);
  }
  hms(t, seg);
  if (total && feito >= 3u && feito < total) {
    hms(f, (unsigned)((unsigned long long)seg * (total - feito) / feito));
    sprintf(b, "%s   falta cerca de %s", t, f);
  } else {
    sprintf(b, "%s", t);
  }
  campo(r + 1, "Tempo", b, C_JANELA);
}

static const char* texto_estado(void) {
  if ((vigia_vivo && vm.n > 0) && dir_ativa) return "COMPILANDO (VM e SODOS)";
  if (vigia_vivo && vm.n > 0) return "COMPILANDO NA VM";
  if (dir_ativa) return "COMPILANDO NO SODOS";
  return "PARADO";
}

static void desenha(void) {
  char b[300], t[16], t2[16];
  int r, i, na_vm = vigia_vivo && vm.n > 0, hr, hl;

  fundo();
  menu_topo(texto_estado());
  teclas(rotulos);
  janela(JR, JC, JH, JW, " Compilacao do SODOS ");

  if (na_vm) {
    const struct build* x = &vm.b[0];
    unsigned seg = vm.agora > x->inicio ? vm.agora - x->inicio : 0;
    campo(1, "Estado", "COMPILANDO", COR(AZUL_CLARO, AMARELO));
    campo(2, "O que", x->alvo, C_FORTE);
    sprintf(b, "Na VM (Linux do WSL, na CPU %d do SODOS)", ncpu > 0 ? ncpu - 1 : 0);
    campo(3, "Onde", b, C_FORTE);
    campo(4, "Comando", x->cmd, C_JANELA);
    campo(5, "Pasta", x->pasta, C_JANELA);
    sprintf(b, "%s  (%s)", x->arq[0] ? x->arq : "-", x->fase);
    campo(6, "Arquivo", b, C_FORTE);
    andamento(7, x->total ? x->feito + 1 : x->feito + (x->arq[0] ? 1u : 0u), x->total, seg);
  } else if (dir_ativa) {
    unsigned seg = (k_ms() - dir_inicio_ms) / 1000u;
    campo(1, "Estado", "COMPILANDO", COR(AZUL_CLARO, AMARELO));
    campo(2, "O que", dos_vale ? "Kernel (KBUILD.BAT)" : "Programa (cc do SODOS)", C_FORTE);
    sprintf(b, "Direto no SODOS (%s)", dir_quem);
    campo(3, "Onde", b, C_FORTE);
    campo(4, "Comando", dos_vale ? "develop\\kbuild\\KBUILD.BAT" : dir_quem, C_JANELA);
    campo(5, "Pasta", dos_vale ? "D:\\SOURCE\\SODOS\\src13" : "-", C_JANELA);
    campo(6, "Arquivo", dos_vale && dos_arq[0] ? dos_arq : "(o SODOS nao informa o arquivo)", C_FORTE);
    if (dos_vale) {
      andamento(7, dos_n, dos_tot, seg);
    } else {
      campo(7, "Andamento", "sem etapas (so o KBUILD.BAT informa o andamento)", C_JANELA);
      hms(t, seg);
      campo(8, "Tempo", t, C_JANELA);
    }
  } else {
    campo(1, "Estado", "PARADO: nenhuma compilacao em andamento", C_FORTE);
    campo(2, "O que", "-", C_FRACO);
    campo(3, "Onde", "-", C_FRACO);
    campo(4, "Comando", "-", C_FRACO);
    campo(5, "Pasta", "-", C_FRACO);
    campo(6, "Arquivo", "-", C_FRACO);
    campo(7, "Andamento", "-", C_FRACO);
    campo(8, "Tempo", "-", C_FRACO);
  }

  separador(JR + 9, JC, JW);
  r = 10;
  /* o pedido feito pelo F2 */
  if (job.valido && vm_ligada) {
    char rs[200];
    texto_res(rs, (int)sizeof rs, job.res);
    if (job.rodando) {
      if (rs[0]) sprintf(b, "%u de %u: %s   (ja feito: %.150s)", job.i, job.n, job.atual, rs);
      else sprintf(b, "%u de %u: %s   (fila: %.60s)", job.i, job.n, job.atual, job.lista);
      campo(r++, "Pedido", b, COR(AZUL_CLARO, AMARELO));
    } else {
      hms(t, job.fim > job.inicio ? job.fim - job.inicio : 0);
      sprintf(b, "terminou em %s: %.200s", t, rs);
      campo(r++, "Pedido", b, strstr(rs, "ERRO") ? COR(AZUL_CLARO, AMARELO) : C_FORTE);
    }
  }
  /* o ultimo deploy (F3) */
  if (dep.valido && vm_ligada && !strcmp(dep.estado, "fim")) {
    int k, o = 0, ruim = 0;
    b[0] = 0;
    for (k = 0; k < N_COMP; k++) {
      if (!dep.rtem[k]) continue;
      if (dep.r[k]) ruim = 1;
      o += sprintf(b + o, "%s%s %s", o ? ", " : "", comp_nome[k], dep.r[k] ? "ERRO" : "ok");
    }
    sprintf(b + o, "   backup: %.80s", dep.backup);
    campo(r++, "Deploy", b, ruim ? COR(AZUL_CLARO, AMARELO) : C_FORTE);
  }
  /* as outras compilacoes ao mesmo tempo */
  for (i = na_vm ? 1 : 0; vigia_vivo && i < vm.n && r < 13; i++, r++) {
    const struct build* x = &vm.b[i];
    if (x->total) sprintf(b, "%.24s na VM, %u/%u, %.60s", x->alvo, x->feito + 1, x->total, x->arq);
    else sprintf(b, "%.24s na VM, %.60s", x->alvo, x->arq);
    campo(r, "Tambem", b, C_FORTE);
  }
  if (na_vm && dir_ativa) {
    if (dos_vale) sprintf(b, "Kernel direto no SODOS, %u/%u, %.60s", dos_n, dos_tot, dos_arq);
    else sprintf(b, "Direto no SODOS: %.50s", dir_quem);
    campo(r++, "Tambem", b, C_FORTE);
  }
  if (vigia_vivo && vm.u.tem) {
    hms(t, vm.u.dur);
    hms(t2, vm.agora > vm.u.fim ? vm.agora - vm.u.fim : 0);
    if (vm.u.total)
      sprintf(b, "%.24s na VM, %u/%u, levou %s, acabou ha %s%s", vm.u.alvo, vm.u.feito, vm.u.total, t, t2,
              vm.u.ok == 1 ? " (completa)" : vm.u.ok == 0 ? " (NAO chegou ao fim)" : "");
    else
      sprintf(b, "%.24s na VM, %u arquivo(s), levou %s, acabou ha %s", vm.u.alvo, vm.u.feito, t, t2);
    campo(r++, "Ult. VM", b, vm.u.ok == 0 ? COR(AZUL_CLARO, AMARELO) : C_JANELA);
  }
  if (!dir_ativa && dir_fim_ms) {
    hms(t, dir_dur_ms / 1000u);
    hms(t2, (k_ms() - dir_fim_ms) / 1000u);
    sprintf(b, "Direto no SODOS, levou %s, acabou ha %s", t, t2);
    campo(r++, "Ult. SODOS", b, C_JANELA);
  }
  if (r == 10) campo(r++, "Ultima", "nenhuma compilacao vista ainda", C_FRACO);

  /* arquivos recentes: o que sobra ate o rodape de 4 linhas */
  separador(JR + r, JC, JW);
  hr = r + 1;
  hl = JH - 5 - hr;
  if (hl > 0) {
    textow(JR + hr, JC + ROT, "  ETAPA  O QUE      FASE       ARQUIVO", JW - 4, C_CABECA);
    for (i = 0; i < hl - 1; i++) {
      int k = hist_n - (hl - 1) + i;
      if (hist_n < hl - 1) k = i;
      textow(JR + hr + 1 + i, JC + ROT, k >= 0 && k < hist_n ? hist[k] : "", JW - 4,
             k == hist_n - 1 ? C_FORTE : C_JANELA);
    }
  }

  /* rodape: VM, SODOS, CPUs */
  separador(JR + JH - 5, JC, JW);
  if (!vm_ligada) sprintf(b, "desligada (SET WSL=0): so da para ver compilacao direta no SODOS");
  else if (vigia_vivo) sprintf(b, "ligada, vigia ativo%s", vm.n > 0 ? "" : ", nenhum make/gcc rodando");
  else if (k_ms() - inicio_ms < 6000u) sprintf(b, "ligada, procurando o vigia...");
  else sprintf(b, "ligada, mas o VIGIA NAO RESPONDE (F4 liga de novo; %d tentativa(s))", liga_n);
  campo(JH - 4, "VM", b, vm_ligada && !vigia_vivo && k_ms() - inicio_ms >= 6000u ? COR(AZUL_CLARO, AMARELO) : C_JANELA);
  if (dir_ativa) sprintf(b, "%s rodando", dir_quem);
  else sprintf(b, "nenhum compilador rodando (CC, NASM, KLD, MAKE)");
  campo(JH - 3, "SODOS", b, C_JANELA);
  if (ncpu > 0) {
    sprintf(b, "CPU0 (desktop) %u%%     CPU%d (VM) %u%%", cpu_pct(0), ncpu - 1, cpu_pct(ncpu - 1));
    campo(JH - 2, "CPUs", b, C_JANELA);
  }
}

/* F2: escolhe os componentes (Espaco marca, Enter inicia). 1 se pediu. */
static int escolhe(void) {
  char b[200], comps[64];
  unsigned prox = proximo_build();
  int sel = 0, i, w = 84, h = N_COMP + 9, r, c;
  if (!vm_ligada) {
    aviso(" Compilar ", "A VM esta desligada (SET WSL=0).\nLigue com SET WSL=1: a compilacao roda no Linux do WSL.");
    return 0;
  }
  if (job.valido && job.rodando) {
    aviso(" Compilar ", "Ja ha um pedido de compilacao em andamento.\nEspere terminar para pedir outro.");
    return 0;
  }
  for (;;) {
    int k, nota_win = 0;
    desenha();
    if (w > COLS - 4) w = COLS - 4;
    r = (ROWS - 1 - h) / 2;
    c = (COLS - w) / 2;
    janela(r, c, h, w, " Compilar: o que? ");
    textow(r + 1, c + 2, "Marque os componentes e inicie. Roda na VM, um depois do outro.", w - 4, C_JANELA);
    for (i = 0; i < N_COMP; i++) {
      int cor = i == sel ? C_SELECAO : C_JANELA;
      if (i == 0) sprintf(b, "%-7s %s, sobe a versao para o build %u", comp_nome[i], comp_desc[i], prox);
      else sprintf(b, "%-7s %s", comp_nome[i], comp_desc[i]);
      if (i == C_WIN && i == sel) nota_win = 1;
      linha(r + 3 + i, c + 2, w - 4, ' ', cor);
      poe(r + 3 + i, c + 3, comp_marca[i] ? G_CHKON : G_CHK, cor);
      textow(r + 3 + i, c + 5, b, w - 8, cor);
    }
    textow(r + 4 + N_COMP, c + 2,
           nota_win ? "O nucleo do WIN (video\\visual.c) vem no KERNEL: W marca os dois."
                    : "W marca o WIN inteiro: KERNEL (nucleo) e WIN (programas e temas).",
           w - 4, nota_win ? COR(AZUL_CLARO, AMARELO) : C_FRACO);
    separador(r + h - 4, c, w);
    textow(r + h - 3, c + 2, "Espaco marca/desmarca   A todos   W o WIN   Enter inicia   Esc cancela", w - 4, C_FORTE);
    textow(r + h - 2, c + 2, "So compila: nao instala no BOOT nem em D:\\SODOS.", w - 4, C_JANELA);
    k = tecla(0);
    if (k == K_UP) sel = (sel + N_COMP - 1) % N_COMP;
    else if (k == K_DOWN || k == K_TAB) sel = (sel + 1) % N_COMP;
    else if (k == ' ') comp_marca[sel] = !comp_marca[sel];
    else if (k == 'w' || k == 'W') {
      int os_dois = comp_marca[0] && comp_marca[C_WIN];
      comp_marca[0] = comp_marca[C_WIN] = !os_dois;
      sel = C_WIN;
    } else if (k == 'a' || k == 'A') {
      int todos = 1;
      for (i = 0; i < N_COMP; i++) todos = todos && comp_marca[i];
      for (i = 0; i < N_COMP; i++) comp_marca[i] = !todos;
    } else if (k == K_ESC || k == K_EOF || k == K_F(10)) {
      return 0;
    } else if (k == K_ENTER) {
      comps[0] = 0;
      for (i = 0; i < N_COMP; i++) {
        if (!comp_marca[i]) continue;
        if (comps[0]) strcat(comps, " ");
        strcat(comps, comp_nome[i]);
      }
      if (!comps[0]) {
        aviso(" Compilar ", "Nenhum componente marcado.\nMarque com a barra de espaco.");
        continue;
      }
      pede_compilacao(comps);
      if (!vigia_vivo) liga_vigia();
      tela_refaz();
      return 1;
    }
  }
}

/* Espera o DEPLOY.SH gravar o estado pedido para este id. 1 chegou, 0 desistiu. */
static int espera_dep(const char* id, const char* estado, unsigned ms, const char* msg) {
  unsigned t0 = k_ms();
  for (;;) {
    int k, w = 60, r, c;
    le_dep();
    if (dep.valido && !strcmp(dep.id, id) && !strcmp(dep.estado, estado)) return 1;
    if (k_ms() - t0 > ms) return 0;
    desenha();
    if (w > COLS - 4) w = COLS - 4;
    r = (ROWS - 1 - 5) / 2;
    c = (COLS - w) / 2;
    janela(r, c, 5, w, " Deploy ");
    textow(r + 2, c + 3, msg, w - 6, C_FORTE);
    k = tecla(300);
    if (k == K_ESC || k == K_EOF) return 0;
  }
}

/* Depois do deploy do WIN: reaplica o tema em uso relendo o disco (como o
 * TEMAAPL sem argumento; a escolha em D:\SODOS\TEMA.CFG fica) e encerra o
 * WINMENU residente, para a proxima tecla Win abrir o EXE novo. O WINTAB
 * roda so com o Alt apertado: o proximo Alt+Tab ja e o novo. */
static void recarrega_win(char* out) {
  k_ui_theme_t kt;
  char nome[16];
  int n, i, mortos = 0, rt;
  memset(&kt, 0, sizeof kt);
  k_ui_theme(0, &kt);
  copia(nome, kt.name[0] ? kt.name : "CLASSICO", sizeof nome);
  rt = k_ui_theme(nome, 0);
  n = k_ps(procs, 512);
  for (i = 0; i < n; i++)
    if (igual_nc(procs[i].name, "WINMENU.EXE") && k_kill(procs[i].pid, 0) > 0) mortos++;
  sprintf(out, "Tema %s %s.\nWINMENU residente: %s.\nProgramas abertos (EXPLORER, NOTEPAD...) ficam com o\nEXE antigo ate fechar e abrir de novo.",
          nome, rt == 0 ? "reaplicado" : "NAO reaplicado (pasta do tema nao achada)",
          mortos ? "encerrado; a proxima tecla Win abre o novo" : "nao estava aberto");
}

/* F3: mostra o que precisa atualizar, marca com Espaco, Enter faz o backup e troca. */
static void deploy_tela(void) {
  char id[24], b[260], comps[64];
  int marca[N_COMP], sel = 0, i, w = 96, h = N_COMP * 2 + 9, r, c;
  const char* nota = "";
  if (!vm_ligada) {
    aviso(" Deploy ", "A VM esta desligada (SET WSL=0).\nLigue com SET WSL=1: a conferencia e a copia rodam no Linux do WSL.");
    return;
  }
  if (job.valido && job.rodando) {
    aviso(" Deploy ", "Ha uma compilacao pedida em andamento.\nEspere terminar para instalar.");
    return;
  }
  sprintf(id, "%u", k_ms());
  sprintf(b, "--ve %s", id);
  roda_sh("DEPLOY.SH", b);
  tela_refaz();
  if (!espera_dep(id, "visto", 60000u, "Conferindo o que precisa atualizar...")) {
    aviso(" Deploy ", "A VM nao respondeu a conferencia.\nVeja se o WSL esta ligado (WSL status).");
    return;
  }
  for (i = 0; i < N_COMP; i++) marca[i] = dep.c[i] == 1;
  for (;;) {
    int k, n = 0;
    desenha();
    if (w > COLS - 4) w = COLS - 4;
    r = (ROWS - 1 - h) / 2;
    if (r < 1) r = 1;
    c = (COLS - w) / 2;
    janela(r, c, h, w, " Deploy: instalar o que foi compilado ");
    textow(r + 1, c + 2, "O que esta instalado hoje vai para um backup antes de ser trocado.", w - 4, C_JANELA);
    for (i = 0; i < N_COMP; i++) {
      int cor = i == sel ? C_SELECAO : C_JANELA;
      int rr = r + 3 + i * 2;
      linha(rr, c + 2, w - 4, ' ', cor);
      poe(rr, c + 3, marca[i] ? G_CHKON : G_CHK, cor);
      textow(rr, c + 5, comp_nome[i], 8, cor);
      textow(rr, c + 13, nome_situacao(dep.c[i]), w - 16,
             i == sel ? cor : dep.c[i] == 1 ? COR(AZUL_CLARO, AMARELO) : C_FRACO);
      textow(rr + 1, c + 13, dep.ct[i], w - 16, C_JANELA);
      if (marca[i]) n++;
    }
    separador(r + h - 5, c, w);
    textow(r + h - 4, c + 2, nota, w - 4, COR(AZUL_CLARO, AMARELO));
    textow(r + h - 3, c + 2, "Espaco marca/desmarca   Enter instala os marcados   Esc cancela", w - 4, C_FORTE);
    textow(r + h - 2, c + 2, "Backup em D:\\BACKUP\\SBUILD\\<data-hora>, com RESTAURA.BAT para desfazer.", w - 4, C_JANELA);
    k = tecla(0);
    nota = "";
    if (k == K_UP) sel = (sel + N_COMP - 1) % N_COMP;
    else if (k == K_DOWN || k == K_TAB) sel = (sel + 1) % N_COMP;
    else if (k == ' ') {
      if (dep.c[sel] == 1) marca[sel] = !marca[sel];
      else nota = dep.c[sel] == 0 ? "Este ja esta em dia: nao ha o que instalar."
                  : dep.c[sel] == 2 ? "O instalado e mais novo que o compilado: compile de novo (F2) antes."
                  : "Este ainda nao foi compilado: use o F2 antes.";
    } else if (k == K_ESC || k == K_EOF || k == K_F(10)) {
      return;
    } else if (k == K_ENTER) {
      char res[1000];
      int o = 0;
      if (!n) {
        nota = "Nada marcado. So da para marcar o que precisa atualizar.";
        continue;
      }
      comps[0] = 0;
      for (i = 0; i < N_COMP; i++) {
        if (!marca[i]) continue;
        if (comps[0]) strcat(comps, " ");
        strcat(comps, comp_nome[i]);
      }
      sprintf(b, "Instalar: %s\nOs arquivos de hoje vao para D:\\BACKUP\\SBUILD\\<data-hora>.\nKERNEL e PAK so passam a valer no proximo reboot.%s", comps,
              marca[C_WIN] ? "\nWIN: o TEMA.CFG (tema escolhido) nao e tocado." : "");
      if (!pergunta(" Deploy: confirmar ", b)) continue;
      sprintf(id, "%u", k_ms());
      sprintf(b, "--faz %s %s", id, comps);
      roda_sh("DEPLOY.SH", b);
      tela_refaz();
      if (!espera_dep(id, "fim", 300000u, "Fazendo o backup e trocando os arquivos...")) {
        aviso(" Deploy ", "Nao vi o fim da copia.\nConfira D:\\TEMP\\SBDEPLOY.LOG e a pasta D:\\BACKUP\\SBUILD.");
        return;
      }
      for (i = 0; i < N_COMP; i++) {
        if (!dep.rtem[i]) continue;
        o += sprintf(res + o, "%s: %s%.110s\n", comp_nome[i], dep.r[i] ? "ERRO - " : "", dep.rt[i]);
      }
      sprintf(res + o, "\nBackup: %.90s\nPara desfazer: RESTAURA.BAT nessa pasta.", dep.backup);
      desenha();
      aviso(" Deploy feito ", res);
      if (dep.rtem[C_WIN] && !dep.r[C_WIN] && strncmp(dep.rt[C_WIN], "nada", 4) &&
          pergunta(" Recarregar o WIN ",
                   "Aplicar agora o que foi instalado do WIN?\n"
                   "Reaplica o tema em uso (relendo os arquivos) e fecha o\n"
                   "WINMENU residente, para a tecla Win abrir o novo.")) {
        char rr[300];
        recarrega_win(rr);
        desenha();
        aviso(" WIN recarregado ", rr);
      }
      return;
    }
  }
}

static void ajuda(void) {
  aviso(" SBUILDER ",
        "Mostra o que esta sendo compilado, o andamento e onde roda.\n"
        "\n"
        "Na VM: make/gcc no Linux do WSL. Um vigia dentro da VM (VIGIA.PY)\n"
        "olha os processos e grava o estado em Z:\\SBUILD.STA. O total de\n"
        "etapas vem de um make -n; sem make, so conta os arquivos.\n"
        "\n"
        "Direto no SODOS: CC.EXE, NASM.EXE, KLD.EXE ou MAKE.EXE rodando.\n"
        "O andamento so aparece no KBUILD.BAT (kernel), que grava a etapa\n"
        "em Z:\\SBUILD.DOS.\n"
        "\n"
        "F2 escolhe o que compilar (KERNEL, WINE, APPS, WIN, PAK) e inicia\n"
        "na VM. WIN = programas do visual, temas e icones; o nucleo do\n"
        "WIN esta no KERNEL (W no F2 marca os dois). PAK = sodos.pak,\n"
        "o pacote de boot (vai para D:\\BOOT\\SODOS.PAK no F3).\n"
        "F3 instala o que foi compilado: mostra o que precisa atualizar,\n"
        "faz backup do que esta instalado e troca pelos novos. No WIN\n"
        "instala tambem temas novos e reaplica o tema em uso.\n"
        "F4 liga o vigia de novo   F5 atualiza   F10 ou ESC sai");
}

/* ---------- modo lista ---------- */
static void lista(void) {
  char t[16], t2[16];
  unsigned t0 = k_ms();
  int i;
  le_tudo();
  /* o vigia grava a cada 1 s (3 s parado): espera o seq andar */
  while (vm_ligada && !vigia_vivo && k_ms() - t0 < 3600u) {
    unsigned t1 = k_ms();
    while (k_ms() - t1 < 200u) k_yield();
    le_vm();
    confere_vigia();
  }
  le_direto();
  printf("SBUILDER: %s\n", texto_estado());
  if (!vm_ligada) printf("VM: desligada (SET WSL=0)\n");
  else if (!vigia_vivo) printf("VM: ligada, vigia parado (ligue com: WSL exec sh %s)\n", vigia_sh);
  else printf("VM: ligada, vigia ativo, %d compilacao(oes)\n", vm.n);
  for (i = 0; vigia_vivo && i < vm.n; i++) {
    const struct build* x = &vm.b[i];
    hms(t, vm.agora > x->inicio ? vm.agora - x->inicio : 0);
    printf("  %s na VM: etapa %u de %u, %s (%s), ha %s\n    %s\n    %s\n", x->alvo, x->feito + 1, x->total,
           x->arq, x->fase, t, x->cmd, x->pasta);
  }
  if (vigia_vivo && vm.u.tem) {
    hms(t, vm.u.dur);
    hms(t2, vm.agora > vm.u.fim ? vm.agora - vm.u.fim : 0);
    printf("  ultima na VM: %s, %u/%u, levou %s, acabou ha %s%s\n", vm.u.alvo, vm.u.feito, vm.u.total, t, t2,
           vm.u.ok == 1 ? " (completa)" : vm.u.ok == 0 ? " (nao chegou ao fim)" : "");
  }
  if (job.valido && vm_ligada) {
    char rs[200];
    texto_res(rs, (int)sizeof rs, job.res);
    if (job.rodando) printf("Pedido: %u de %u, %s (fila: %s)%s%s\n", job.i, job.n, job.atual, job.lista,
                            rs[0] ? "; ja feito: " : "", rs);
    else printf("Pedido: terminou: %s\n", rs);
  }
  if (dir_ativa) {
    if (dos_vale) printf("SODOS: Kernel (KBUILD.BAT) direto no SODOS, etapa %u de %u, %s\n", dos_n, dos_tot, dos_arq);
    else printf("SODOS: compilando direto no SODOS, %s\n", dir_quem);
  } else {
    printf("SODOS: nenhum compilador rodando\n");
  }
}

int main(int argc, char** argv) {
  int so_lista = argc > 1 && (!strcmp(argv[1], "-l") || !strcmp(argv[1], "-L"));
  if (argc > 0) acha_vigia(argv[0]);
  inicio_ms = k_ms();
  /* SBUILDER -d: so mostra o que precisa atualizar (nao troca nada; trocar e
   * pelo F3, com a confirmacao) */
  if (argc > 1 && (!strcmp(argv[1], "-d") || !strcmp(argv[1], "-D"))) {
    char id[24], a[40];
    unsigned t0 = k_ms();
    int k, veio = 0;
    le_tudo();
    if (!vm_ligada) {
      printf("SBUILDER: a VM esta desligada (SET WSL=1 liga)\n");
      return 1;
    }
    sprintf(id, "%u", t0);
    sprintf(a, "--ve %s", id);
    roda_sh("DEPLOY.SH", a);
    while (!veio && k_ms() - t0 < 60000u) {
      /* le de 250 em 250 ms: lendo sem parar, o 9p da VM nao consegue a vez */
      unsigned t1 = k_ms();
      while (k_ms() - t1 < 250u) k_yield();
      le_dep();
      veio = dep.valido && !strcmp(dep.id, id) && !strcmp(dep.estado, "visto");
    }
    if (!veio) {
      printf("SBUILDER: a VM nao respondeu a conferencia\n");
      return 1;
    }
    for (k = 0; k < N_COMP; k++)
      printf("%-7s %-22s %s\n", comp_nome[k], nome_situacao(dep.c[k]), dep.ct[k]);
    printf("Para instalar: SBUILDER, F3 (faz backup em D:\\BACKUP\\SBUILD e troca).\n");
    return 0;
  }
  /* SBUILDER -c KERNEL WINE APPS: pede a compilacao e sai (o mesmo do F2) */
  if (argc > 2 && (!strcmp(argv[1], "-c") || !strcmp(argv[1], "-C"))) {
    char comps[64];
    int i, k;
    comps[0] = 0;
    for (i = 2; i < argc; i++) {
      for (k = 0; k < N_COMP; k++)
        if (igual_nc(argv[i], comp_nome[k])) break;
      if (k == N_COMP) {
        printf("SBUILDER: componente desconhecido: %s (use KERNEL, WINE, APPS, WIN, PAK)\n", argv[i]);
        return 1;
      }
      if (comps[0]) strcat(comps, " ");
      strcat(comps, comp_nome[k]);
    }
    le_tudo();
    if (!vm_ligada) {
      printf("SBUILDER: a VM esta desligada (SET WSL=1 liga)\n");
      return 1;
    }
    if (job.valido && job.rodando) {
      printf("SBUILDER: ja ha um pedido em andamento (%s)\n", job.lista);
      return 1;
    }
    if (strstr(comps, "KERNEL")) printf("KERNEL: a versao sobe para o build %u\n", proximo_build());
    pede_compilacao(comps);
    {
      char cmd[260];
      sprintf(cmd, "WSL exec sh %s", vigia_sh);
      system(cmd);
    }
    return 0;
  }
  if (so_lista || tela_inicia() != 0) {
    lista();
    return 0;
  }
  le_tudo();
  for (;;) {
    int k;
    unsigned agora = k_ms();
    /* VM ligada e vigia calado: liga (na entrada, e de novo a cada 30 s) */
    if (vm_ligada && !vigia_vivo && agora - inicio_ms > 4000u && (!liga_n || agora - liga_ms > 30000u)) {
      liga_vigia();
      tela_refaz();
    }
    desenha();
    k = tecla(ATUALIZA);
    if (k == K_NADA || k == K_F(5) || k == 'r' || k == 'R') {
      le_tudo();
    } else if (k == K_F(1) || k == '?') {
      ajuda();
    } else if (k == K_F(2) || k == 'c' || k == 'C') {
      if (escolhe()) le_tudo();
    } else if (k == K_F(3) || k == 'd' || k == 'D') {
      deploy_tela();
      le_tudo();
    } else if (k == K_F(4) || k == 'v' || k == 'V') {
      if (vm_ligada) {
        liga_vigia();
        tela_refaz();
      } else {
        aviso(" Vigia ", "A VM esta desligada (SET WSL=0).\nLigue com SET WSL=1 e tente de novo.");
      }
    } else if (k == K_F(10) || k == K_ESC || k == K_EOF || k == 'q' || k == 'Q') {
      break;
    }
  }
  tela_fim();
  return 0;
}
