/* GUARDIAN.C - GUARDIAN.EXE: vigia a memoria do SODOS e grava em log.
 *
 *   GUARDIAN            vigia, uma amostra a cada 10 s (ou SET GUARDIAN=s)
 *   GUARDIAN 5          uma amostra a cada 5 s (2..600)
 *   GUARDIAN PARA       encerra o GUARDIAN que esta rodando
 *   GUARDIAN /?         esta ajuda
 *
 * Feito para achar a causa de travamentos (01/12/2026: o sistema parou de
 * vez com o NetworkService do Claude caindo em laco e a arena baixa com
 * ~90 MB). O kernel so grava o TEMP.LOG e o SERIAL.LOG a cada 300 s
 * (LOGEVERY), e o que veio antes de um travamento se perde. O GUARDIAN
 * acrescenta uma linha ao log a cada amostra, e o ultimo registro gravado
 * mostra o momento do travamento com erro de no maximo uma amostra.
 *
 * Arquivos (horas em UTC, como o BOOT.LOG):
 *   D:\LOG\GUARDIAN\AAAAMMDD-HHMMSS.LOG   um por execucao, nome = hora de
 *                                         inicio (a ordem do nome e a do tempo)
 *   D:\LOG\GUARDIAN.LOG                   indice: uma linha por execucao e,
 *                                         ao iniciar, como terminou a anterior
 *                                         (ultimo registro, se houve REBOOT ou
 *                                         DESLIGA no BOOT.LOG ou se travou)
 *
 * Em cada amostra: RAM livre (baixa + alta), arena baixa (abaixo de 4 GB),
 * HIMEM (memoria alta dos EXEs do Windows), temperatura e carga da CPU, e se
 * o laco do WIN esta vivo. Programas que abrem e fecham saem na hora (+/-),
 * e a cada minuto a lista dos programas com a memoria de cada um.
 *
 * A coleta roda numa thread (outra CPU). A tarefa principal so marca a
 * batida do WIN a cada segundo: se o WIN parar e o kernel nao, o log mostra
 * "WIN PARADO". Se o kernel inteiro parar, o log simplesmente acaba.
 *
 * So usa a interface publica (so.h). k_hminfo e k_fwrite_at sao procurados
 * com k_dl_sym: sem eles o log sai sem HIMEM e o arquivo e regravado inteiro. */
#include <so.h>
#include <string.h>

#define DIR_LOG "D:\\LOG\\GUARDIAN"
#define INDICE "D:\\LOG\\GUARDIAN.LOG"
#define BOOTLOG "D:\\LOG\\BOOT.LOG"
#define MAXP 192
#define BUF_MAX (4 * 1024 * 1024)   /* so sem k_fwrite_at: copia do arquivo */

/* ---------- texto ---------- */

static char linha[8192];
static int ln;

static void l_ini(void) { ln = 0; linha[0] = 0; }
static void l_s(const char* s) {
  while (*s && ln < (int)sizeof(linha) - 2) linha[ln++] = *s++;
  linha[ln] = 0;
}
static void l_u(unsigned v) {
  char t[12];
  int i = 0;
  do {
    t[i++] = (char)('0' + v % 10);
    v /= 10;
  } while (v && i < 11);
  while (i > 0 && ln < (int)sizeof(linha) - 2) linha[ln++] = t[--i];
  linha[ln] = 0;
}
static void l_i(int v) {
  if (v < 0) {
    l_s("-");
    l_u((unsigned)-v);
  } else {
    l_u((unsigned)v);
  }
}
static void l_2(unsigned v) {
  if (v < 10) l_s("0");
  l_u(v);
}
/* MB como "12,3 GB" */
static void l_gb(unsigned mb) {
  l_u(mb / 1024);
  l_s(",");
  l_u(mb % 1024 * 10 / 1024);
  l_s(" GB");
}
static void l_hora(int hhmmss) {
  if (hhmmss < 0) {
    l_s("--:--:--");
    return;
  }
  l_2((unsigned)hhmmss / 10000);
  l_s(":");
  l_2((unsigned)hhmmss / 100 % 100);
  l_s(":");
  l_2((unsigned)hhmmss % 100);
}
static void l_data(int d) {
  l_u((unsigned)d / 10000);
  l_s("-");
  l_2((unsigned)d / 100 % 100);
  l_s("-");
  l_2((unsigned)d % 100);
}
static void l_dur(unsigned s) {
  l_u(s / 3600);
  l_s(":");
  l_2(s / 60 % 60);
  l_s(":");
  l_2(s % 60);
}

static int s_ieq(const char* a, const char* b) {
  while (*a && *b) {
    char x = *a++, y = *b++;
    if (x >= 'a' && x <= 'z') x = (char)(x - 32);
    if (y >= 'a' && y <= 'z') y = (char)(y - 32);
    if (x != y) return 0;
  }
  return *a == *b;
}
/* nome do programa sem a pasta */
static const char* folha(const char* p) {
  const char* f = p;
  while (*p) {
    if (*p == '\\' || *p == '/' || *p == ':') f = p + 1;
    p++;
  }
  return f;
}
static int eh_guardian(const char* nome) {
  const char* f = folha(nome);
  return s_ieq(f, "GUARDIAN.EXE") || s_ieq(f, "GUARDIAN");
}

/* ---------- arquivo de log ---------- */

static int (*k_fwat)(const char*, unsigned, const char*, int, unsigned);
static void (*k_hmi)(unsigned*, unsigned*, unsigned*);
/* k_hang_text (kernel build 318+): o estado do mundo, do BKL e das threads,
 * o mesmo do HANG.LOG. Gravado quando o WIN para (e de novo com 60 s), para
 * saber em que o mundo esperava mesmo sem Ctrl+Alt+Del. */
static int (*k_ht)(char*, int);
static char htxt[32768];
static int parado_fotos;   /* fotos neste "WIN PARADO" (0 com o WIN vivo) */
static char arq[96];          /* D:\LOG\GUARDIAN\AAAAMMDD-HHMMSS.LOG */
static unsigned arq_tam;      /* bytes ja gravados */
static char* copia;           /* sem k_fwrite_at: o arquivo inteiro */
static int falhas;

/* Acrescenta texto ao fim do arquivo. Grava na hora: um travamento so pode
 * levar a amostra em curso. */
static void grava(const char* s, int n) {
  int rc = -9;
  if (n <= 0) return;
  if (k_fwat && !copia) {
    rc = k_fwat(arq, arq_tam, s, n, arq_tam + (unsigned)n);
    if (rc == 0) {
      arq_tam += (unsigned)n;
      return;
    }
  }
  if (rc == -9 || copia) {
    /* unidade sem gravacao no lugar: regrava o arquivo inteiro */
    if (!copia) {
      copia = (char*)k_malloc(BUF_MAX);
      if (!copia) {
        falhas++;
        return;
      }
      if (arq_tam) k_fread(arq, 0, copia, (int)arq_tam);
    }
    if (arq_tam + (unsigned)n > BUF_MAX) {
      falhas++;
      return;
    }
    memcpy(copia + arq_tam, s, (unsigned)n);
    if (k_fsave(arq, copia, (int)(arq_tam + (unsigned)n)) >= 0) arq_tam += (unsigned)n;
    else falhas++;
    return;
  }
  falhas++;
}
static void grava_linha(void) {
  l_s("\r\n");
  grava(linha, ln);
}

/* Acrescenta uma linha a um arquivo pequeno (o indice). */
static char ibuf[65536];
static void acrescenta(const char* path, const char* s) {
  int n = k_fsize(path), m = (int)strlen(s);
  if (n < 0) n = 0;
  if (k_fwat && n > 0 && k_fwat(path, (unsigned)n, s, m, (unsigned)(n + m)) == 0) return;
  if (n > (int)sizeof(ibuf) - m - 1) {
    /* indice grande demais para a copia: fica so o fim */
    int corta = n - ((int)sizeof(ibuf) / 2);
    n = k_fread(path, (unsigned)corta, ibuf, n - corta);
  } else if (n > 0) {
    n = k_fread(path, 0, ibuf, n);
  }
  if (n < 0) n = 0;
  memcpy(ibuf + n, s, (unsigned)m);
  k_fsave(path, ibuf, n + m);
}

/* ---------- leituras ---------- */

static struct k_proc ps[MAXP];
static int nps;

struct vivo {
  unsigned pid;
  char nome[32];
  unsigned kb;
  unsigned desde;   /* k_ms de quando apareceu */
};
static struct vivo vivos[MAXP], novos[MAXP];
static int nvivos, primeira = 1;

static struct k_hwstat hw;
static volatile int batida;   /* a tarefa principal soma 1 por segundo */
static volatile int parar;
static int seg = 10;

/* estatisticas da execucao */
static unsigned amostras, abriu, fechou, curtos;
static unsigned baixa_min = 0xFFFFFFFFu, livre_min = 0xFFFFFFFFu, himem_max;
static int inicio_data, inicio_hora;

static unsigned mb_de(unsigned* v) {   /* uint64 em bytes -> MB */
  return (v[1] << 12) | (v[0] >> 20);
}

/* programas (EXE do SODOS e do Windows): quem abriu e quem fechou */
static void eventos(int hora) {
  int i, j, n = 0;
  unsigned agora = k_ms();
  for (i = 0; i < nps && n < MAXP; i++) {
    if (ps[i].kind != KP_EXE || !ps[i].pid) continue;
    novos[n].pid = ps[i].pid;
    memcpy(novos[n].nome, ps[i].name, 32);
    novos[n].nome[31] = 0;
    novos[n].kb = ps[i].image_kb + ps[i].data_kb;
    novos[n].desde = agora;
    for (j = 0; j < nvivos; j++)
      if (vivos[j].pid == novos[n].pid) novos[n].desde = vivos[j].desde;
    n++;
  }
  if (!primeira) {
    for (j = 0; j < nvivos; j++) {
      int achou = 0;
      for (i = 0; i < n; i++)
        if (novos[i].pid == vivos[j].pid) achou = 1;
      if (!achou) {
        unsigned vida = (agora - vivos[j].desde) / 1000;
        fechou++;
        if (vida < 60) curtos++;
        l_ini();
        l_hora(hora);
        l_s(" - fechou pid ");
        l_u(vivos[j].pid);
        l_s(" ");
        l_s(vivos[j].nome);
        l_s(" (viveu ~");
        l_u(vida);
        l_s(" s, usava ");
        l_u(vivos[j].kb / 1024);
        l_s(" MB)");
        grava_linha();
      }
    }
    for (i = 0; i < n; i++) {
      int achou = 0;
      for (j = 0; j < nvivos; j++)
        if (vivos[j].pid == novos[i].pid) achou = 1;
      if (!achou) {
        abriu++;
        l_ini();
        l_hora(hora);
        l_s(" + abriu pid ");
        l_u(novos[i].pid);
        l_s(" ");
        l_s(novos[i].nome);
        grava_linha();
      }
    }
  }
  primeira = 0;
  memcpy(vivos, novos, sizeof(struct vivo) * (unsigned)n);
  nvivos = n;
}

/* lista dos programas, do maior para o menor */
static void lista(int hora) {
  static int ord[MAXP];
  int i, j, n = 0;
  for (i = 0; i < nps; i++)
    if (ps[i].kind != KP_DLL) ord[n++] = i;
  for (i = 1; i < n; i++) {
    int k = ord[i];
    unsigned kk = ps[k].image_kb + ps[k].data_kb;
    for (j = i; j > 0 && ps[ord[j - 1]].image_kb + ps[ord[j - 1]].data_kb < kk; j--)
      ord[j] = ord[j - 1];
    ord[j] = k;
  }
  l_ini();
  l_hora(hora);
  l_s(" programas (MB):");
  for (i = 0; i < n; i++) {
    struct k_proc* p = &ps[ord[i]];
    unsigned kb = p->image_kb + p->data_kb;
    if (kb < 1024 && p->kind != KP_SYS) continue;
    if (ln > (int)sizeof(linha) - 80) {
      l_s(" ...");
      break;
    }
    l_s(" ");
    l_s(p->name[0] ? p->name : "?");
    if (p->pid) {
      l_s("(");
      l_u(p->pid);
      l_s(")");
    }
    l_s("=");
    l_u(kb / 1024);
  }
  grava_linha();
}

static void resumo(int hora) {
  l_ini();
  l_hora(hora);
  l_s(" resumo: amostras ");
  l_u(amostras);
  l_s(", baixa min ");
  l_u(baixa_min == 0xFFFFFFFFu ? 0 : baixa_min);
  l_s(" MB, livre min ");
  l_gb(livre_min == 0xFFFFFFFFu ? 0 : livre_min);
  l_s(", himem max ");
  l_gb(himem_max);
  l_s(", programas abertos ");
  l_u(abriu);
  l_s(" fechados ");
  l_u(fechou);
  l_s(" (");
  l_u(curtos);
  l_s(" com menos de 60 s)");
  if (falhas) {
    l_s(", falhas de gravacao ");
    l_u((unsigned)falhas);
  }
  grava_linha();
}

static int vigia(void* arg) {
  unsigned ultima_lista = 0, t0 = k_ms(), baixa_ant = 0;
  int bat_ant = batida;
  unsigned bat_t = k_ms();
  int nunca = 0;
  (void)arg;
  while (!parar) {
    int hora = k_time();
    unsigned lt = 0, lf = 0, q[2] = {0, 0}, u[2] = {0, 0}, tr[2] = {0, 0};
    unsigned agora = k_ms(), hm_u = 0, hm_q = 0;
    int b = batida;
    memset(&hw, 0, sizeof(hw));
    k_hwstat(&hw);
    k_meminfo(&lt, &lf);
    if (k_hmi) {
      k_hmi(q, u, tr);
      hm_u = mb_de(u);
      hm_q = mb_de(q);
    }
    nps = k_ps(ps, MAXP);
    if (nps < 0) nps = 0;
    amostras++;
    lf >>= 20;
    lt >>= 20;
    if (lf < baixa_min) baixa_min = lf;
    if (hw.mem_free_mb < livre_min) livre_min = hw.mem_free_mb;
    if (hm_u > himem_max) himem_max = hm_u;
    if (b != bat_ant) {
      bat_ant = b;
      bat_t = agora;
    }

    eventos(hora);

    l_ini();
    l_hora(hora);
    l_s(" up ");
    l_dur(hw.uptime_s);
    l_s(" livre ");
    l_gb(hw.mem_free_mb);
    l_s("/");
    l_gb(hw.mem_total_mb);
    l_s(" baixa ");
    l_u(lf);
    l_s("/");
    l_u(lt);
    l_s(" MB");
    if (baixa_ant && lf + 32 < baixa_ant) {
      l_s(" (-");
      l_u(baixa_ant - lf);
      l_s(")");
    }
    baixa_ant = lf;
    if (k_hmi) {
      l_s(" himem ");
      l_gb(hm_u);
      l_s("/");
      l_gb(hm_q);
    }
    if (hw.cpu_c > -1000) {
      l_s(" cpu ");
      l_i(hw.cpu_c);
      l_s("C");
    }
    l_s(" carga ");
    l_i(hw.load_pct);
    l_s("% progs ");
    l_u((unsigned)nvivos);
    if (agora - bat_t > 3000) {
      l_s(" WIN PARADO ha ");
      l_u((agora - bat_t) / 1000);
      l_s(" s");
    }
    grava_linha();
    if (agora - bat_t <= 3000) {
      parado_fotos = 0;
    } else if (k_ht && (parado_fotos == 0 || (parado_fotos == 1 && agora - bat_t >= 60000))) {
      int n = k_ht(htxt, (int)sizeof(htxt));
      parado_fotos++;
      if (n > 0) {
        l_ini();
        l_hora(hora);
        l_s(" estado do mundo (WIN PARADO):\r\n");
        grava(linha, ln);
        grava(htxt, n);
        grava("\r\n", 2);
      }
    }

    if (!ultima_lista || agora - ultima_lista >= 60000) {
      ultima_lista = agora;
      lista(hora);
      if (agora - t0 >= 60000) resumo(hora);
    }
    /* dorme: ninguem acorda, o prazo e quem termina a espera */
    {
      unsigned fim = k_ms() + (unsigned)seg * 1000u;
      while (!parar && (int)(fim - k_ms()) > 0) k_futex_wait(&nunca, 0, (int)(fim - k_ms()));
    }
  }
  return 0;
}

/* ---------- inicio ---------- */

/* Le o fim de um arquivo (ate max-1 bytes) em buf. */
static int le_fim(const char* path, char* buf, int max) {
  int n = k_fsize(path), off = 0, r;
  if (n <= 0) return 0;
  if (n > max - 1) off = n - (max - 1);
  r = k_fread(path, (unsigned)off, buf, n - off);
  if (r < 0) r = 0;
  buf[r] = 0;
  return r;
}

static int eh_dig(char c) { return c >= '0' && c <= '9'; }

/* "AAAAMMDD-HHMMSS.LOG" */
static int nome_sessao(const char* s) {
  int i;
  for (i = 0; i < 8; i++)
    if (!eh_dig(s[i])) return 0;
  if (s[8] != '-') return 0;
  for (i = 9; i < 15; i++)
    if (!eh_dig(s[i])) return 0;
  return s_ieq(s + 15, ".LOG");
}

static struct k_direntl dl[256];
static char tbuf[65536];

/* Como terminou a execucao anterior (a de nome maior antes desta). */
static void anterior(const char* atual) {
  char ant[32], path[96], ultimo[16], quando[24], fim_boot[160], res[256];
  char* rp = 0;
  int i, n = k_dir_long(DIR_LOG, dl, 256), r;
  char* p;
  ant[0] = 0;
  for (i = 0; i < n; i++) {
    if (dl[i].dir || !nome_sessao(dl[i].name)) continue;
    if (strcmp(dl[i].name, atual) >= 0) continue;
    if (!ant[0] || strcmp(dl[i].name, ant) > 0) {
      memcpy(ant, dl[i].name, 19);
      ant[19] = 0;
    }
  }
  if (!ant[0]) return;
  strcpy(path, DIR_LOG "\\");
  strcat(path, ant);
  r = le_fim(path, tbuf, 16384);
  /* ultimo registro: ultima linha que comeca com HH:MM:SS; resumo e FIM */
  ultimo[0] = 0;
  p = tbuf;
  while (p < tbuf + r) {
    char* e = p;
    while (e < tbuf + r && *e != '\n') e++;
    if (e - p >= 8 && eh_dig(p[0]) && eh_dig(p[1]) && p[2] == ':' && eh_dig(p[3]) && p[5] == ':') {
      memcpy(ultimo, p, 8);
      ultimo[8] = 0;
      if (e - p > 18 && !strncmp(p + 8, " resumo:", 8)) rp = p + 9;
    }
    p = e + 1;
  }
  /* copia: o tbuf vai receber o BOOT.LOG logo abaixo (02/12/26: o resumo
   * apontava para dentro dele e o indice ganhou 8 KB do BOOT.LOG) */
  res[0] = 0;
  if (rp) {
    int k = 0;
    while (rp + k < tbuf + r && rp[k] && rp[k] != '\r' && rp[k] != '\n' && k < (int)sizeof(res) - 1) {
      res[k] = rp[k];
      k++;
    }
    res[k] = 0;
  }
  /* BOOT.LOG: REBOOT ou DESLIGA depois do inicio da anterior? */
  quando[0] = 0;
  memcpy(quando, ant, 4);
  quando[4] = '-';
  memcpy(quando + 5, ant + 4, 2);
  quando[7] = '-';
  memcpy(quando + 8, ant + 6, 2);
  quando[10] = ' ';
  memcpy(quando + 11, ant + 9, 2);
  quando[13] = ':';
  memcpy(quando + 14, ant + 11, 2);
  quando[16] = ':';
  memcpy(quando + 17, ant + 13, 2);
  quando[19] = 0;
  fim_boot[0] = 0;
  r = le_fim(BOOTLOG, tbuf, (int)sizeof(tbuf));
  p = tbuf;
  while (p < tbuf + r) {
    char* e = p;
    while (e < tbuf + r && *e != '\n') e++;
    if (e - p > 20 && strncmp(p, quando, 19) > 0) {
      char sv = *e;
      *e = 0;
      if (strstr(p, "REBOOT") || strstr(p, "DESLIGA")) {
        int k = (int)(e - p);
        if (k > (int)sizeof(fim_boot) - 1) k = (int)sizeof(fim_boot) - 1;
        memcpy(fim_boot, p, (unsigned)k);
        fim_boot[k] = 0;
        if (k && fim_boot[k - 1] == '\r') fim_boot[k - 1] = 0;
      }
      *e = sv;
      if (fim_boot[0]) break;
    }
    p = e + 1;
  }
  l_ini();
  l_s("  anterior ");
  l_s(ant);
  l_s(": ultimo registro ");
  l_s(ultimo[0] ? ultimo : "nenhum");
  if (fim_boot[0]) {
    l_s("; terminou: ");
    l_s(fim_boot);
  } else {
    l_s("; SEM REBOOT/DESLIGA no BOOT.LOG depois dela: TRAVOU ou foi desligada no botao");
  }
  l_s("\r\n");
  if (res[0]) {
    l_s("    ");
    l_s(res);
    l_s("\r\n");
  }
  acrescenta(INDICE, linha);
}

/* ultima linha do BOOT.LOG (build do kernel) */
static void boot_atual(char* out, int max) {
  int r = le_fim(BOOTLOG, tbuf, 1024), i, k = 0;
  char* p;
  out[0] = 0;
  while (r > 0 && (tbuf[r - 1] == '\n' || tbuf[r - 1] == '\r')) tbuf[--r] = 0;
  for (i = r - 1; i >= 0 && tbuf[i] != '\n'; i--)
    ;
  p = tbuf + i + 1;
  while (p[k] && k < max - 1) {
    out[k] = p[k];
    k++;
  }
  out[k] = 0;
}

/* pid do GUARDIAN que ja roda (0 = nenhum) */
static unsigned outro(void) {
  int i;
  unsigned eu = (unsigned)k_getpid();   /* aberto por um Command, o estado nao e 'R' */
  nps = k_ps(ps, MAXP);
  for (i = 0; i < nps; i++)
    if (ps[i].kind == KP_EXE && ps[i].state != 'R' && ps[i].pid != eu && eh_guardian(ps[i].name))
      return ps[i].pid;
  return 0;
}

static void ajuda(void) {
  k_puts("GUARDIAN - vigia a memoria do SODOS e grava em log.\n"
         "  GUARDIAN        uma amostra a cada 10 s (ou SET GUARDIAN=s)\n"
         "  GUARDIAN s      uma amostra a cada s segundos (2..600)\n"
         "  GUARDIAN PARA   encerra o GUARDIAN que esta rodando\n"
         "Logs: D:\\LOG\\GUARDIAN\\AAAAMMDD-HHMMSS.LOG (um por execucao)\n"
         "      D:\\LOG\\GUARDIAN.LOG (indice e como terminou a anterior)\n"
         "No AUTOEXEC.BAT:  WIN D:\\GUARDIAN.EXE  (abre o WIN com ele)\n");
}

static int num(const char* s) {
  int v = 0;
  if (!s || !eh_dig(*s)) return -1;
  while (eh_dig(*s)) v = v * 10 + (*s++ - '0');
  return *s ? -1 : v;
}

int main(int argc, char** argv) {
  char nome[32], env[16], boot[200];
  int d, h, tid, i;
  unsigned pid;
  if (argc > 1 && (!strcmp(argv[1], "/?") || s_ieq(argv[1], "-h") || s_ieq(argv[1], "AJUDA"))) {
    ajuda();
    return 0;
  }
  pid = outro();
  if (argc > 1 && s_ieq(argv[1], "PARA")) {
    if (!pid) {
      k_puts("GUARDIAN: nenhum rodando.\n");
      return 1;
    }
    i = k_kill(pid, 0);
    k_puts(i > 0 ? "GUARDIAN encerrado.\n" : "GUARDIAN: nao consegui encerrar (sem o WIN?).\n");
    if (i > 0) {
      /* marca o fim no log mais novo, para o indice nao contar travamento */
      int n = k_dir_long(DIR_LOG, dl, 256);
      char ult[32], path[96], fim[64];
      ult[0] = 0;
      for (i = 0; i < n; i++)
        if (!dl[i].dir && nome_sessao(dl[i].name) && (!ult[0] || strcmp(dl[i].name, ult) > 0)) {
          memcpy(ult, dl[i].name, 19);
          ult[19] = 0;
        }
      if (ult[0]) {
        strcpy(path, DIR_LOG "\\");
        strcat(path, ult);
        l_ini();
        l_hora(k_time());
        l_s(" FIM: GUARDIAN PARA\r\n");
        memcpy(fim, linha, (unsigned)ln + 1);
        acrescenta(path, fim);
        l_ini();
        l_s("  ");
        l_s(ult);
        l_s(" encerrado com GUARDIAN PARA as ");
        l_hora(k_time());
        l_s("\r\n");
        acrescenta(INDICE, linha);
      }
    }
    return i > 0 ? 0 : 1;
  }
  if (pid) {
    k_puts("GUARDIAN ja esta rodando (GUARDIAN PARA encerra).\n");
    return 1;
  }
  if (k_getenv("GUARDIAN", env, (int)sizeof(env)) > 0 && num(env) > 0) seg = num(env);
  if (argc > 1 && num(argv[1]) > 0) seg = num(argv[1]);
  if (seg < 2) seg = 2;
  if (seg > 600) seg = 600;

  k_fwat = (int (*)(const char*, unsigned, const char*, int, unsigned))k_dl_sym(0, "k_fwrite_at", 0);
  k_hmi = (void (*)(unsigned*, unsigned*, unsigned*))k_dl_sym(0, "k_hminfo", 0);
  k_ht = (int (*)(char*, int))k_dl_sym(0, "k_hang_text", 0);

  d = k_date();
  h = k_time();
  if (d <= 0 || h < 0) {
    d = 19800101;
    h = 0;
  }
  inicio_data = d;
  inicio_hora = h;
  k_mkdir("D:\\LOG");
  k_mkdir(DIR_LOG);
  l_ini();
  l_u((unsigned)d);
  l_s("-");
  l_2((unsigned)h / 10000);
  l_2((unsigned)h / 100 % 100);
  l_2((unsigned)h % 100);
  l_s(".LOG");
  memcpy(nome, linha, (unsigned)ln + 1);
  strcpy(arq, DIR_LOG "\\");
  strcat(arq, nome);

  anterior(nome);
  boot_atual(boot, (int)sizeof(boot));

  l_ini();
  l_data(d);
  l_s(" ");
  l_hora(h);
  l_s(" UTC GUARDIAN inicio, amostra a cada ");
  l_u((unsigned)seg);
  l_s(" s, log GUARDIAN\\");
  l_s(nome);
  l_s("\r\n");
  acrescenta(INDICE, linha);

  l_ini();
  l_s("GUARDIAN ");
  l_data(d);
  l_s(" ");
  l_hora(h);
  l_s(" UTC, amostra a cada ");
  l_u((unsigned)seg);
  l_s(" s\r\nboot: ");
  l_s(boot);
  l_s("\r\nlinha: hora up livre(baixa+alta)/total baixa(<4GB) livre/total himem(EXEs do Windows) usado/cota cpu carga progs\r\n");
  if (!k_hmi) l_s("(este kernel nao tem k_hminfo: sem a coluna himem)\r\n");
  if (k_fsave(arq, linha, ln) < 0) {
    k_puts("GUARDIAN: nao consegui criar o log em D:\\LOG\\GUARDIAN\n");
    return 1;
  }
  arq_tam = (unsigned)ln;
  k_puts("GUARDIAN rodando: ");
  k_puts(arq);
  k_puts("\n");

  tid = k_thread_create(vigia, 0, 0, 0);
  if (tid <= 0) {
    /* sem threads: coleta aqui mesmo (para se o WIN parar) */
    vigia(0);
    return 0;
  }
  /* batida do WIN: a tarefa so acorda se o laco do WIN estiver vivo */
  {
    int nunca = 0;
    for (;;) {
      k_futex_wait(&nunca, 0, 1000);
      batida++;
    }
  }
  return 0;
}
