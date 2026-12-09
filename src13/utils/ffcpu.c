/* ffcpu.c - atalho do Firefox preso a uma CPU.
 *
 * Como o FFLAUNCH (fflaunch.c): vai para o desktop (D:\USER\DEFAULT\DESKTOP)
 * e pede ao WIN que abra o Firefox de verdade. Depois espera o FIREFOX.EXE
 * novo aparecer na lista de programas (k_ps) e manda as threads dele para uma
 * CPU, como o "Enviar para CPU" do TASKMGR (k_sched_ctl op 1). O ajuste vale
 * tambem para as threads que o Firefox criar depois.
 *
 * A CPU sai do nome do proprio atalho: FIREFOX.CPU3.EXE -> CPU3 (o nome antes
 * do primeiro ponto continua FIREFOX, e o desktop mostra o icone do Firefox).
 * Sem "CPU<n>" no nome, CPU3. Tambem aceita o numero como argumento.
 *
 * A thread principal do Firefox (layout, JS) roda no "mundo" (CPU0, junto com
 * o WIN) e nao sai de la: vao para a CPU escolhida as outras (compositor,
 * Mesa, rede, cache, decodificacao de video).
 */
#include <so.h>
#include <stdio.h>

#define MAXP 128
#define ESPERA_MS 20000  /* o Firefox demora a carregar do disco */
#define DEPOIS_MS 3000   /* apos o primeiro, outros FIREFOX.EXE novos */

static int (*k_sched)(int, unsigned, unsigned, void*, int);
static struct k_proc ps[MAXP];
static unsigned antes[MAXP], feitos[MAXP];
static int n_antes, n_feitos;

static int up(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }

static int eh_firefox(const char* s) {
  const char* w = "FIREFOX.EXE";
  int i;
  for (i = 0; w[i]; i++)
    if (up(s[i]) != w[i]) return 0;
  return s[i] == 0;
}

/* "...CPU3..." no nome do arquivo (sem a pasta); -1 se nao ha. */
static int cpu_do_nome(const char* path) {
  const char* leaf = path;
  int i;
  for (i = 0; path[i]; i++)
    if (path[i] == '\\' || path[i] == '/' || path[i] == ':') leaf = path + i + 1;
  for (i = 0; leaf[i]; i++)
    if (up(leaf[i]) == 'C' && up(leaf[i + 1]) == 'P' && up(leaf[i + 2]) == 'U' &&
        leaf[i + 3] >= '0' && leaf[i + 3] <= '9') {
      int n = leaf[i + 3] - '0';
      if (leaf[i + 4] >= '0' && leaf[i + 4] <= '9') n = n * 10 + leaf[i + 4] - '0';
      return n;
    }
  return -1;
}

static int achar_pids(unsigned* out, int max) {
  int n = k_ps(ps, MAXP), i, k = 0;
  for (i = 0; i < n && k < max; i++)
    if (ps[i].kind == KP_EXE && ps[i].pid && eh_firefox(ps[i].name)) out[k++] = ps[i].pid;
  return k;
}

static int na_lista(const unsigned* l, int n, unsigned pid) {
  int i;
  for (i = 0; i < n; i++)
    if (l[i] == pid) return 1;
  return 0;
}

static int abrir_firefox(void) {
  char cand[4] = {0, 'D', 'U', 0};
  char path1[] = "?:\\APPS\\FIREFOX\\FIREFOX.EXE";
  char path2[] = "?:\\FIREFOX\\FIREFOX.EXE";
  char* paths[2];
  int i, j;
  paths[0] = path1;
  paths[1] = path2;
  cand[0] = (char)k_exe_drive();
  for (j = 0; j < 2; j++)
    for (i = 0; i < 3; i++) {
      if (!cand[i] || (i > 0 && cand[i] == cand[0])) continue;
      paths[j][0] = cand[i];
      if (k_fsize(paths[j]) <= 0) continue;
      if (k_win_launch(paths[j]) == 0) return 0;
    }
  return -1;
}

int main(int argc, char** argv) {
  unsigned agora[MAXP];
  unsigned t0, fim;
  int cpu = -1, n, i, r;

  if (argc > 1 && argv[1][0] >= '0' && argv[1][0] <= '9') {
    cpu = argv[1][0] - '0';
    if (argv[1][1] >= '0' && argv[1][1] <= '9') cpu = cpu * 10 + argv[1][1] - '0';
  }
  if (cpu < 0 && argc > 0 && argv[0]) cpu = cpu_do_nome(argv[0]);
  if (cpu < 0) cpu = 3;

  k_sched = (int (*)(int, unsigned, unsigned, void*, int))k_dl_sym(0, "k_sched_ctl", 0);
  if (k_sched && k_sched(0, 0, 0, 0, 0) < 1) k_sched = 0;
  if (!k_sched) printf("Kernel sem k_sched_ctl: o Firefox abre em todas as CPUs.\n");
  else if (cpu >= k_cpu_count()) {
    printf("Nao ha CPU%d (o kernel tem %d): o Firefox abre em todas.\n", cpu, k_cpu_count());
    k_sched = 0;
  }

  n_antes = achar_pids(antes, MAXP);
  if (abrir_firefox() != 0) {
    printf("Nao achei APPS\\FIREFOX\\FIREFOX.EXE em D: nem em U:.\n");
    return 1;
  }
  if (!k_sched) return 0;

  /* O WIN abre o Firefox no proximo quadro: cede a vez e olha a lista. */
  t0 = k_ms();
  fim = t0 + ESPERA_MS;
  while ((int)(k_ms() - fim) < 0) {
    k_yield();
    n = achar_pids(agora, MAXP);
    for (i = 0; i < n; i++) {
      if (na_lista(antes, n_antes, agora[i]) || na_lista(feitos, n_feitos, agora[i])) continue;
      r = k_sched(1, agora[i], 1u << cpu, 0, 0);
      if (r != 0) {
        printf("FIREFOX.EXE pid %u: CPU%d recusada (%d).\n", agora[i], cpu, r);
        return 1;
      }
      printf("FIREFOX.EXE pid %u: threads na CPU%d.\n", agora[i], cpu);
      if (n_feitos < MAXP) feitos[n_feitos++] = agora[i];
      if (n_feitos == 1) fim = k_ms() + DEPOIS_MS;
    }
  }
  if (!n_feitos) {
    printf("O FIREFOX.EXE nao apareceu em %d s: ficou em todas as CPUs.\n", ESPERA_MS / 1000);
    return 1;
  }
  return 0;
}
