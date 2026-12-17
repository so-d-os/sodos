/* taskmgr.c - Gerenciador de Processos do SODOS (TASKMGR.EXE), com o layout
 * do EXPLORER.EXE (utils/winui.c: fonte suavizada e as cores do tema).
 *
 *   - barra de cima: Voltar / Acima / Atualizar, o caminho da visao
 *     (Este computador > Processos > PROGRAMA) e a caixa Pesquisar
 *   - barra de comandos: Enviar para CPU, Prioridade, Reservar CPU, Ver
 *     threads, Encerrar (na visao das CPUs: Preferencia, Soltar reserva)
 *   - painel da esquerda: Programas, Threads, Todas as CPUs e cada CPU
 *   - lista com colunas; clique no cabecalho ordena (de novo inverte);
 *     duplo clique (ou Enter) num programa mostra as threads dele, numa CPU
 *     as threads que estao nela
 *   - botao direito num item: o menu com os mesmos comandos
 *   - F5 atualiza, Del encerra, digitar filtra, Esc limpa / volta / fecha
 *
 * O que os comandos fazem (kernel/kthread.c, export k_sched_ctl):
 *   Enviar para CPU   afinidade do programa: as threads dele so rodam nas
 *                     CPUs escolhidas (vale para as que ele criar depois)
 *   Prioridade        maxima, alta, normal, baixa, minima: as threads dele
 *                     passam na frente (ou ficam para tras) na fila de cada
 *                     CPU e ganham fatias de 32, 16, 8, 4 ou 2 ms
 *   Reservar CPU      a CPU fica so para o programa: as threads dos outros
 *                     saem dela
 *   Preferencia       (CPU) preferida = recebe primeiro as threads novas e
 *                     as que acordam; evitada = so quando as outras estao
 *                     ocupadas
 * A thread principal de cada programa roda no "mundo" (CPU0, junto com o
 * WIN): os ajustes alcancam as threads que o programa cria. Um programa sem
 * threads fica sempre na CPU0.
 *
 * Precisa de um kernel com k_sched_ctl (2026-11-29 em diante); num kernel
 * mais antigo abre so para ver (memoria e uso das CPUs) e encerrar.
 */
#include "winui.c"

#ifndef K_SCHED_VER
struct k_sched_thr { unsigned tid, pid, cpu, state, mask, run_ms; int prio; unsigned flags; };
struct k_sched_pid { unsigned pid, mask; int prio; unsigned threads, thr_ms, world_ms, cpus, pad; };
struct k_sched_cpu { int pref; unsigned owner, flags, queue, cur_pid, cur_tid, busy_ms, idle_ms; };
#endif
#if !defined(K_SCHED_VER) || K_SCHED_VER < 2
#define K_USE_PROG 0
#define K_USE_WIN 1
#define K_USE_BKL 2
#define K_USE_KTHR 3
#define K_USE_IDLE 4
#define K_USE_N 5
struct k_sched_use { unsigned ms[K_USE_N]; unsigned pad[3]; };
#define K_PID_WIN 0xFFFFFFFFu
struct k_sched_bkl { unsigned pid, run_ms, wait_ms, blame_ms; };
#endif

/* k_: o cc so passa argumentos em registrador para nomes k_* */
static int (*k_sched)(int, unsigned, unsigned, void*, int);

#define MAXP 96
#define MAXT 1024
/* Quantas CPUs existem vem do k_cpu_count; MAXC e o teto do kernel
 * (KT_CPU_MAX). A mascara de afinidade da API (k_sched_ctl) e de 32 bits:
 * os menus e a caixa de afinidade vao ate a CPU 31 (CB), e "todas" manda 0. */
#define MAXC 64
#define MAXC_AFF 32
#define CB(i) ((unsigned)(i) < 32u ? 1u << (i) : 0u)

struct prow {
  char name[32];
  unsigned pid, mem_kb, mask, threads, ms, resv;
  int prio, pm;      /* pm: milesimos do total das CPUs */
  unsigned wait_ms, blame_ms;   /* BKL (kernel versao 2, op 9) */
  int wpm, bpm;      /* espera e "prende" o BKL, milesimos de UMA CPU (como o TOP):
                      * 900 = a CPU 0 parada 90% esperando; com o total das 16 CPUs
                      * isso virava 5,6% e nao dizia nada (16/12/2026) */
};
struct crow {
  struct k_cpu_stat s;
  struct k_sched_cpu k;
  int pm;
  int upm[K_USE_N];  /* para onde foi o tempo, milesimos desta CPU (versao 2) */
  int uok;
};
struct trow {
  struct k_sched_thr t;
  int pm;            /* milesimos de uma CPU */
};

static struct prow g_p[MAXP];
static int g_np;
static struct crow g_c[MAXC];
static int g_nc;
static struct trow g_t[MAXT];
static int g_nt;
static unsigned g_online;

/* leitura anterior, para o uso */
static unsigned pv_pid[MAXP], pv_ms[MAXP], pv_wait[MAXP], pv_blame[MAXP];
static unsigned pv_use[MAXC][K_USE_N];
/* kernel com as ops 8 e 9 (k_sched_ctl versao 2): o tempo do laco do WIN e o
 * da espera do BKL aparecem; antes a CPU0 a 100% girando no BKL deixava a
 * lista quase vazia (16/12/2026) */
static int g_v2;
static int pv_n;
static unsigned pv_busy[MAXC], pv_idle[MAXC];
static unsigned pv_tid[MAXT], pv_run[MAXT];
static int pv_nt;
static unsigned pv_time;
static int pv_ok;
static int g_total_pm;

/* ------------------------------------------------------------- visao */
#define V_PROC 0
#define V_CPUS 1
#define V_THR 2
static int g_view = V_PROC;
static int g_fpid = -1;      /* V_THR: so as threads deste pid */
static int g_fcpu = -1;      /* V_THR: so as desta CPU */
static int g_vis[MAXT];
static int g_nv;
static int g_sel = -1, g_top;
static unsigned g_selkey[3] = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
static int g_sortk[3] = {2, 10, 27};
static int g_rev[3];
static struct fld g_find;
static char g_status[200];
static int run = 1;

struct hist {
  int view, fpid, fcpu;
};
static struct hist g_hist[16];
static int g_hn;

static void set_status(const char* s) { scopy(g_status, s, (int)sizeof(g_status)); }

static const char* pid_name(unsigned pid) {
  int i;
  if (!pid) return "Kernel";
  for (i = 0; i < g_np; i++)
    if (g_p[i].pid == pid) return g_p[i].name;
  return "?";
}

static struct prow* pid_row(unsigned pid) {
  int i;
  for (i = 0; i < g_np; i++)
    if (g_p[i].pid == pid) return &g_p[i];
  return 0;
}

/* ------------------------------------------------------------- leitura */
static void load(void) {
  static struct k_proc ps[MAXP];
  static struct k_sched_pid kp[160];
  static struct k_sched_thr kt[MAXT];
  static struct k_sched_cpu kc[MAXC];
  static struct k_sched_use ku[MAXC];
  static struct k_sched_bkl kb[161];
  unsigned now = k_ms(), dt = now - pv_time;
  int n, i, j, nk = 0, nkc = 0, nku = 0, ncpu_on = 0;

  /* CPUs */
  n = k_cpu_count();
  if (n < 1) n = 1;
  if (n > MAXC) n = MAXC;
  if (k_sched) nkc = k_sched(7, 0, 0, kc, MAXC);
  if (g_v2) nku = k_sched(8, 0, 0, ku, MAXC);
  if (nku < 0) nku = 0;
  g_online = 0;
  g_total_pm = 0;
  for (i = 0; i < n; i++) {
    struct crow* c = &g_c[i];
    unsigned b, d;
    memset(c, 0, sizeof(*c));
    k_cpu_stat(i, &c->s);
    if (i < nkc) c->k = kc[i];
    if (c->s.online) {
      g_online |= CB(i);
      ncpu_on++;
    }
    b = c->s.busy_ms - pv_busy[i];
    d = c->s.idle_ms - pv_idle[i];
    if (pv_ok && b + d > 0 && b + d < 0x40000000u) c->pm = (int)((unsigned long long)b * 1000u / (b + d));
    else if (c->s.busy_ms + c->s.idle_ms)
      c->pm = (int)((unsigned long long)c->s.busy_ms * 1000u / (c->s.busy_ms + c->s.idle_ms));
    pv_busy[i] = c->s.busy_ms;
    pv_idle[i] = c->s.idle_ms;
    if (i < nku) {
      unsigned du[K_USE_N], sum = 0;
      int k;
      for (k = 0; k < K_USE_N; k++) {
        du[k] = pv_ok ? ku[i].ms[k] - pv_use[i][k] : ku[i].ms[k];
        if (du[k] >= 0x40000000u) du[k] = 0;
        sum += du[k];
        pv_use[i][k] = ku[i].ms[k];
      }
      for (k = 0; k < K_USE_N && sum; k++) c->upm[k] = (int)((unsigned long long)du[k] * 1000u / sum);
      c->uok = sum > 0;
    }
    if (c->s.online) g_total_pm += c->pm;
  }
  g_nc = n;
  if (ncpu_on < 1) ncpu_on = 1;
  g_total_pm /= ncpu_on;

  /* programas */
  n = k_ps(ps, MAXP);
  if (n < 0) n = 0;
  if (k_sched) nk = k_sched(6, 0, 0, kp, 160);
  if (nk < 0) nk = 0;
  g_np = 0;
  for (i = 0; i < n && g_np < MAXP; i++) {
    struct prow* p;
    if (ps[i].kind != KP_EXE || !ps[i].pid) continue;
    p = &g_p[g_np++];
    memset(p, 0, sizeof(*p));
    scopy(p->name, ps[i].name, (int)sizeof(p->name));
    p->pid = ps[i].pid;
    p->mem_kb = ps[i].image_kb + ps[i].data_kb;
  }
  for (j = 0; j < nk; j++) {
    struct prow* p = kp[j].pid ? pid_row(kp[j].pid) : 0;
    if (!p) {
      /* threads do kernel (pid 0) e de quem o k_ps nao lista */
      if (!kp[j].threads || g_np >= MAXP) continue;
      p = &g_p[g_np++];
      memset(p, 0, sizeof(*p));
      if (kp[j].pid) snprintf(p->name, sizeof(p->name), "pid %u", kp[j].pid);
      else scopy(p->name, "Kernel (threads)", (int)sizeof(p->name));
      p->pid = kp[j].pid;
    }
    p->mask = kp[j].mask;
    p->prio = kp[j].prio;
    p->threads = kp[j].threads;
    p->ms = kp[j].thr_ms + kp[j].world_ms;
  }
  n = g_v2 ? k_sched(9, 0, 0, kb, 161) : 0;
  for (j = 0; j < n; j++) {
    struct prow* p = pid_row(kb[j].pid);
    if (!p && kb[j].pid == K_PID_WIN && g_np < MAXP) {
      p = &g_p[g_np++];
      memset(p, 0, sizeof(*p));
      scopy(p->name, "La\x87o do WIN (desktop)", (int)sizeof(p->name));
      p->pid = K_PID_WIN;
    }
    if (!p) continue;
    if (kb[j].pid == K_PID_WIN) p->ms = kb[j].run_ms;
    p->wait_ms = kb[j].wait_ms;
    p->blame_ms = kb[j].blame_ms;
  }
  for (i = 0; i < g_np; i++) {
    struct prow* p = &g_p[i];
    unsigned d = 0;
    int found = 0;
    unsigned dw = 0, db = 0;
    for (j = 0; j < pv_n; j++)
      if (pv_pid[j] == p->pid) {
        d = p->ms - pv_ms[j];
        dw = p->wait_ms - pv_wait[j];
        db = p->blame_ms - pv_blame[j];
        found = 1;
        break;
      }
    if (pv_ok && found && dt > 0 && dt < 60000u) {
      unsigned long long den = (unsigned long long)dt * (unsigned)ncpu_on;
      if (d < 0x40000000u) p->pm = (int)((unsigned long long)d * 1000u / den);
      if (dw < 0x40000000u) p->wpm = (int)((unsigned long long)dw * 1000u / dt);
      if (db < 0x40000000u) p->bpm = (int)((unsigned long long)db * 1000u / dt);
    }
    if (p->pm > 1000) p->pm = 1000;
    if (p->wpm > 1000 * ncpu_on) p->wpm = 1000 * ncpu_on;
    if (p->bpm > 1000 * ncpu_on) p->bpm = 1000 * ncpu_on;
    for (j = 1; j < g_nc; j++)
      if (g_c[j].k.owner && g_c[j].k.owner == p->pid) p->resv |= CB(j);
  }
  pv_n = g_np;
  for (i = 0; i < g_np; i++) {
    pv_pid[i] = g_p[i].pid;
    pv_ms[i] = g_p[i].ms;
    pv_wait[i] = g_p[i].wait_ms;
    pv_blame[i] = g_p[i].blame_ms;
  }

  /* threads */
  g_nt = 0;
  if (k_sched) {
    n = k_sched(5, 0, 0, kt, MAXT);
    if (n < 0) n = 0;
    for (i = 0; i < n; i++) {
      struct trow* t = &g_t[i];
      unsigned d = 0;
      int found = 0;
      t->t = kt[i];
      t->pm = 0;
      if (i < pv_nt && pv_tid[i] == kt[i].tid) {
        d = kt[i].run_ms - pv_run[i];
        found = 1;
      } else
        for (j = 0; j < pv_nt; j++)
          if (pv_tid[j] == kt[i].tid) {
            d = kt[i].run_ms - pv_run[j];
            found = 1;
            break;
          }
      if (pv_ok && found && dt > 0 && dt < 60000u && d < 0x40000000u) t->pm = (int)(d * 1000u / dt);
      if (t->pm > 1000) t->pm = 1000;
    }
    g_nt = n;
    pv_nt = n;
    for (i = 0; i < n; i++) {
      pv_tid[i] = kt[i].tid;
      pv_run[i] = kt[i].run_ms;
    }
  }
  pv_time = now;
  pv_ok = 1;
}

/* ------------------------------------------------------------- textos */
static const char* prio_name(int p) {
  switch (p) {
    case 2: return "M\xc3\xa1xima";
    case 1: return "Alta";
    case -1: return "Baixa";
    case -2: return "M\xc3\xadnima";
  }
  return "Normal";
}

/* "todas" ou "0, 2, 3" */
static void mask_txt(unsigned m, char* out, int max) {
  int i, o = 0;
  m &= g_online;
  if (!m || m == g_online) {
    scopy(out, "todas", max);
    return;
  }
  out[0] = 0;
  for (i = 0; i < MAXC_AFF && o < max - 4; i++)
    if ((m >> i) & 1u) o += snprintf(out + o, (size_t)(max - o), o ? ", %d" : "%d", i);
}

static void fmt_mem(unsigned kb, char* out, int max) {
  if (!kb) scopy(out, "-", max);
  else if (kb < 1024) snprintf(out, (size_t)max, "%u KB", kb);
  else if (kb < 1024u * 1024u) snprintf(out, (size_t)max, "%u,%u MB", kb / 1024u, (kb % 1024u) * 10u / 1024u);
  else snprintf(out, (size_t)max, "%u,%u GB", kb / (1024u * 1024u), (kb % (1024u * 1024u)) * 10u / (1024u * 1024u));
}

static void fmt_pm(int pm, char* out, int max) { snprintf(out, (size_t)max, "%d,%d%%", pm / 10, pm % 10); }

static void fmt_time(unsigned ms, char* out, int max) {
  unsigned s = ms / 1000u;
  if (s >= 3600u) snprintf(out, (size_t)max, "%u:%02u:%02u", s / 3600u, s / 60u % 60u, s % 60u);
  else snprintf(out, (size_t)max, "%u:%02u,%u", s / 60u, s % 60u, ms % 1000u / 100u);
}

/* ------------------------------------------------------------- colunas */
struct col {
  const char* t;
  int w, right, key;
};
static const struct col cols_proc[] = {
  {"Nome", 0, 0, 0}, {"PID", 64, 1, 1}, {"CPU", 76, 1, 2}, {"Espera BKL", 104, 1, 7},
  {"Prende BKL", 104, 1, 8}, {"Threads", 80, 1, 3}, {"Afinidade (CPUs)", 160, 0, 4},
  {"Prioridade", 100, 0, 5}, {"Mem\xc3\xb3ria", 100, 1, 6}};
static const struct col cols_cpus[] = {
  {"Processador", 0, 0, 10}, {"Uso", 190, 0, 11}, {"Fila", 60, 1, 12}, {"Threads", 80, 1, 13},
  {"Para onde vai", 330, 0, 18}, {"Prefer\xc3\xaancia", 110, 0, 14}, {"Reservada a", 150, 0, 15},
  {"Rodando agora", 150, 0, 17}, {"Estado", 130, 0, 16}};
static const struct col cols_thr[] = {
  {"Programa", 0, 0, 20}, {"TID", 70, 1, 21}, {"PID", 60, 1, 22}, {"CPU", 56, 1, 23}, {"Estado", 104, 0, 24},
  {"Afinidade", 130, 0, 25}, {"Prioridade", 100, 0, 26}, {"Uso", 70, 1, 27}, {"Tempo de CPU", 116, 1, 28}};
static const struct col* g_cols;
static int g_ncol, g_colx[10];

static void cols_pick(void) {
  if (g_view == V_PROC) {
    g_cols = cols_proc;
    g_ncol = 9;
  } else if (g_view == V_CPUS) {
    g_cols = cols_cpus;
    g_ncol = 9;
  } else {
    g_cols = cols_thr;
    g_ncol = 9;
  }
}

static const char* thr_state(const struct k_sched_thr* t) {
  if (t->flags & 1u) return "tempo real";
  if (t->state == 1) return "rodando";
  if (t->state == 2) return "na fila";
  if (t->state == 3) return "esperando";
  return "?";
}

static const char* cpu_state(int i) {
  const struct crow* c = &g_c[i];
  if (!c->s.online) return "ausente";
  if (c->k.flags & 4u) return "estacionada";
  if (c->k.flags & 2u) return "tempo real";
  if (i == 0) return "mundo (WIN)";
  return c->s.state ? "ativa" : "parada";
}

/* "esperando o BKL 80% \xc2\xb7 programas 12% \xc2\xb7 WIN 3%": o maior primeiro,
 * sem o que ficou abaixo de 0,5%; "parada" so quando nao sobra nada */
static void use_txt(const struct crow* c, char* out, int max) {
  static const char* nm[K_USE_N] = {"programas", "WIN", "esperando o BKL", "kernel", "parada"};
  int done[K_USE_N] = {0}, k, o = 0, first = 1;
  out[0] = 0;
  if (!g_v2 || !c->s.online || !c->uok) {
    scopy(out, "-", max);
    return;
  }
  for (;;) {
    int best = -1;
    for (k = 0; k < K_USE_IDLE; k++)
      if (!done[k] && c->upm[k] >= 5 && (best < 0 || c->upm[k] > c->upm[best])) best = k;
    if (best < 0) break;
    done[best] = 1;
    o += snprintf(out + o, (size_t)(max - o), "%s%s %d%%", first ? "" : " \xc2\xb7 ", nm[best], (c->upm[best] + 5) / 10);
    first = 0;
    if (o >= max - 1) break;
  }
  if (first) scopy(out, nm[K_USE_IDLE], max);
}

/* Barra de status: a CPU 0 girando no BKL e quem o prende */
static void bkl_note(char* b, int max) {
  int i, best = -1, o = (int)strlen(b);
  char u[80];
  if (!g_v2 || !g_c[0].uok || g_c[0].upm[K_USE_BKL] < 100) return;
  for (i = 0; i < g_np; i++)
    if (g_p[i].bpm > 0 && (best < 0 || g_p[i].bpm > g_p[best].bpm)) best = i;
  o += snprintf(b + o, (size_t)(max - o), "  \xc2\xb7  CPU 0: %d%% esperando o BKL", (g_c[0].upm[K_USE_BKL] + 5) / 10);
  if (best >= 0 && o < max - 1) {
    cp_to_u8(g_p[best].name, u, (int)sizeof(u));
    snprintf(b + o, (size_t)(max - o), " (prende: %s)", u);
  }
}

/* texto da celula (UTF-8) */
static void cell(int row, int key, char* out, int max) {
  out[0] = 0;
  if (key < 10) {
    const struct prow* p = &g_p[row];
    switch (key) {
      case 0: cp_to_u8(p->name, out, max); break;
      case 1:
        if (p->pid == K_PID_WIN) scopy(out, "-", max);
        else snprintf(out, (size_t)max, "%u", p->pid);
        break;
      case 7:
      case 8:
        if (g_v2) fmt_pm(key == 7 ? p->wpm : p->bpm, out, max);
        else scopy(out, "-", max);
        break;
      case 2:
        if (k_sched) fmt_pm(p->pm, out, max);
        else scopy(out, "-", max);
        break;
      case 3:
        if (k_sched) snprintf(out, (size_t)max, "%u", p->threads);
        else scopy(out, "-", max);
        break;
      case 4: {
        char m[40];
        if (!k_sched) {
          scopy(out, "-", max);
          break;
        }
        if (!p->threads && !p->mask) {
          scopy(out, "CPU 0 (sem threads)", max);
          break;
        }
        mask_txt(p->mask, m, (int)sizeof(m));
        if (p->resv) {
          char r[40];
          mask_txt(p->resv, r, (int)sizeof(r));
          snprintf(out, (size_t)max, "%s; reserva %s", m, r);
        } else
          scopy(out, m, max);
        break;
      }
      case 5: scopy(out, k_sched && p->pid != K_PID_WIN ? prio_name(p->prio) : "-", max); break;
      case 6: fmt_mem(p->mem_kb, out, max); break;
    }
  } else if (key < 20) {
    const struct crow* c = &g_c[row];
    switch (key) {
      case 10: snprintf(out, (size_t)max, row == 0 ? "CPU 0  (principal)" : "CPU %d", row); break;
      case 11: fmt_pm(c->pm, out, max); break;
      case 12: snprintf(out, (size_t)max, "%u", c->k.queue); break;
      case 13: snprintf(out, (size_t)max, "%u", c->s.pad[0]); break;
      case 14: scopy(out, c->k.pref > 0 ? "Preferida" : c->k.pref < 0 ? "Evitada" : "Normal", max); break;
      case 15:
        if (c->k.owner) {
          char u[80];
          cp_to_u8(pid_name(c->k.owner), u, (int)sizeof(u));
          snprintf(out, (size_t)max, "%s (%u)", u, c->k.owner);
        } else
          scopy(out, row == 0 ? "sistema" : "-", max);
        break;
      case 16: scopy(out, cpu_state(row), max); break;
      case 18: use_txt(c, out, max); break;
      case 17:
        if (c->k.cur_tid) cp_to_u8(pid_name(c->k.cur_pid), out, max);
        else scopy(out, row == 0 && c->s.state ? "mundo" : "-", max);
        break;
    }
  } else {
    const struct trow* t = &g_t[row];
    switch (key) {
      case 20: cp_to_u8(pid_name(t->t.pid), out, max); break;
      case 21: snprintf(out, (size_t)max, "%u", t->t.tid); break;
      case 22: snprintf(out, (size_t)max, "%u", t->t.pid); break;
      case 23: snprintf(out, (size_t)max, "%u", t->t.cpu); break;
      case 24: scopy(out, thr_state(&t->t), max); break;
      case 25: mask_txt(t->t.mask, out, max); break;
      case 26: scopy(out, prio_name(t->t.prio), max); break;
      case 27: fmt_pm(t->pm, out, max); break;
      case 28: fmt_time(t->t.run_ms, out, max); break;
    }
  }
}

static unsigned row_key(int row) {
  if (g_view == V_PROC) return g_p[row].pid;
  if (g_view == V_CPUS) return (unsigned)row;
  return g_t[row].t.tid;
}

/* numero da celula para ordenar; colunas de texto devolvem 0 e *txt = 1 */
static long long cell_num(int row, int key, int* txt) {
  *txt = 0;
  switch (key) {
    case 1: return g_p[row].pid;
    case 2: return g_p[row].pm;
    case 3: return g_p[row].threads;
    case 4: return g_p[row].mask ? (long long)g_p[row].mask : 0x1000;
    case 5: return g_p[row].prio;
    case 6: return g_p[row].mem_kb;
    case 7: return g_p[row].wpm;
    case 8: return g_p[row].bpm;
    case 10: return -row;
    case 11: return g_c[row].pm;
    case 12: return g_c[row].k.queue;
    case 13: return g_c[row].s.pad[0];
    case 14: return g_c[row].k.pref;
    case 15: return g_c[row].k.owner;
    case 18: return g_c[row].upm[K_USE_BKL];
    case 21: return g_t[row].t.tid;
    case 22: return g_t[row].t.pid;
    case 23: return -(long long)g_t[row].t.cpu;
    case 25: return g_t[row].t.mask;
    case 26: return g_t[row].t.prio;
    case 27: return g_t[row].pm;
    case 28: return g_t[row].t.run_ms;
  }
  *txt = 1;
  return 0;
}

static int ci_cmp(const char* a, const char* b) {
  for (;; a++, b++) {
    int x = up_ascii((unsigned char)*a), y = up_ascii((unsigned char)*b);
    if (x != y) return x < y ? -1 : 1;
    if (!x) return 0;
  }
}

/* < 0: a vem antes. Numeros: o maior primeiro; textos: de A a Z. */
static int row_cmp(int a, int b) {
  int key = g_sortk[g_view], ta, tb, r = 0;
  long long x = cell_num(a, key, &ta), y = cell_num(b, key, &tb);
  if (ta) {
    char sa[120], sb[120];
    cell(a, key, sa, (int)sizeof(sa));
    cell(b, key, sb, (int)sizeof(sb));
    r = ci_cmp(sa, sb);
  } else if (x != y)
    r = x > y ? -1 : 1;
  if (g_rev[g_view]) r = -r;
  if (!r) {
    unsigned ka = row_key(a), kb = row_key(b);
    r = ka < kb ? -1 : ka > kb ? 1 : 0;
  }
  return r;
}

static int has_sub_ci(const char* s, const char* sub) {
  int i, j;
  if (!sub[0]) return 1;
  for (i = 0; s[i]; i++) {
    for (j = 0; sub[j] && up_ascii((unsigned char)s[i + j]) == up_ascii((unsigned char)sub[j]); j++) { }
    if (!sub[j]) return 1;
  }
  return 0;
}

/* refaz g_vis: filtro, ordem e a linha marcada (pela chave) */
static void rebuild(void) {
  char f[300], nm[120];
  int i, j, n = g_view == V_PROC ? g_np : g_view == V_CPUS ? g_nc : g_nt;
  cols_pick();
  fld_get_utf8(&g_find, f, (int)sizeof(f));
  g_nv = 0;
  for (i = 0; i < n; i++) {
    if (g_view == V_THR) {
      if (g_fpid >= 0 && g_t[i].t.pid != (unsigned)g_fpid) continue;
      if (g_fcpu >= 0 && g_t[i].t.cpu != (unsigned)g_fcpu) continue;
    }
    if (f[0]) {
      cell(i, g_cols[0].key, nm, (int)sizeof(nm));
      if (!has_sub_ci(nm, f)) continue;
    }
    g_vis[g_nv++] = i;
  }
  for (i = 1; i < g_nv; i++) {
    int t = g_vis[i];
    for (j = i; j > 0 && row_cmp(t, g_vis[j - 1]) < 0; j--) g_vis[j] = g_vis[j - 1];
    g_vis[j] = t;
  }
  g_sel = -1;
  for (i = 0; i < g_nv; i++)
    if (row_key(g_vis[i]) == g_selkey[g_view]) {
      g_sel = i;
      break;
    }
}

static void sel_set(int i) {
  if (i < 0 || i >= g_nv) {
    g_sel = -1;
    g_selkey[g_view] = 0xFFFFFFFFu;
    return;
  }
  g_sel = i;
  g_selkey[g_view] = row_key(g_vis[i]);
}

/* pid do item marcado (programa, ou o dono da thread); -1 = nenhum */
static int sel_pid(void) {
  if (g_sel < 0 || g_sel >= g_nv) return -1;
  if (g_view == V_PROC) return (int)g_p[g_vis[g_sel]].pid;
  if (g_view == V_THR) return (int)g_t[g_vis[g_sel]].t.pid;
  return -1;
}

static int sel_cpu(void) {
  if (g_view != V_CPUS || g_sel < 0 || g_sel >= g_nv) return -1;
  return g_vis[g_sel];
}

static void reload(void) {
  load();
  rebuild();
}

/* ------------------------------------------------------------- navegacao */
static void view_go(int view, int fpid, int fcpu, int push) {
  if (push && g_hn < 16) {
    g_hist[g_hn].view = g_view;
    g_hist[g_hn].fpid = g_fpid;
    g_hist[g_hn].fcpu = g_fcpu;
    g_hn++;
  }
  g_view = view;
  g_fpid = fpid;
  g_fcpu = fcpu;
  g_top = 0;
  fld_set_utf8(&g_find, "");
  rebuild();
}

static void view_back(void) {
  if (!g_hn) return;
  g_hn--;
  view_go(g_hist[g_hn].view, g_hist[g_hn].fpid, g_hist[g_hn].fcpu, 0);
}

static void open_sel(void) {
  if (g_sel < 0) return;
  if (!k_sched) {
    set_status("este kernel n\xc3\xa3o lista as threads (sem k_sched_ctl)");
    return;
  }
  if (g_view == V_PROC) {
    if (g_p[g_vis[g_sel]].pid == K_PID_WIN) {
      set_status("o la\xc3\xa7o do WIN roda no mundo (CPU 0), sem threads");
      return;
    }
    view_go(V_THR, (int)g_p[g_vis[g_sel]].pid, -1, 1);
  }
  else if (g_view == V_CPUS) view_go(V_THR, -1, g_vis[g_sel], 1);
}

/* ------------------------------------------------------------- acoes */
static void say_rc(int r, const char* ok) {
  if (r == 0) set_status(ok);
  else if (r == -11) set_status("recusado: tem de sobrar uma CPU livre para os outros programas");
  else if (r == -12) set_status("recusado: tabela de programas do kernel cheia");
  else set_status("recusado pelo kernel (CPU ou programa inv\xc3\xa1lido)");
}

static void do_aff(unsigned pid, unsigned mask) {
  char m[40], u[80], s[200];
  if (!k_sched || !pid) return;
  mask &= g_online;
  if (mask == g_online) mask = 0;
  mask_txt(mask, m, (int)sizeof(m));
  cp_to_u8(pid_name(pid), u, (int)sizeof(u));
  if (mask) snprintf(s, sizeof(s), "%s agora s\xc3\xb3 roda na(s) CPU(s) %s", u, m);
  else snprintf(s, sizeof(s), "%s voltou a rodar em todas as CPUs", u);
  say_rc(k_sched(1, pid, mask, 0, 0), s);
  reload();
}

static void do_prio(unsigned pid, int p) {
  char u[80], s[200];
  if (!k_sched || !pid) return;
  cp_to_u8(pid_name(pid), u, (int)sizeof(u));
  snprintf(s, sizeof(s), "%s: prioridade %s", u, prio_name(p));
  say_rc(k_sched(2, pid, (unsigned)p, 0, 0), s);
  reload();
}

static void do_reserve(int cpu, unsigned pid) {
  char u[80], s[200];
  if (!k_sched || cpu < 1) return;
  if (pid) {
    cp_to_u8(pid_name(pid), u, (int)sizeof(u));
    snprintf(s, sizeof(s), "CPU %d reservada a %s: as threads dos outros saem dela", cpu, u);
  } else
    snprintf(s, sizeof(s), "CPU %d liberada para todos", cpu);
  say_rc(k_sched(4, (unsigned)cpu, pid, 0, 0), s);
  reload();
}

static void do_pref(int cpu, int p) {
  char s[120];
  if (!k_sched || cpu < 0) return;
  snprintf(s, sizeof(s), "CPU %d: %s", cpu, p > 0 ? "preferida" : p < 0 ? "evitada" : "normal");
  say_rc(k_sched(3, (unsigned)cpu, (unsigned)p, 0, 0), s);
  reload();
}

/* ------------------------------------------------------------- icones */
static void ico_app(int x, int y, int s, int sys) {
  fill(x, y + 1, s, s - 3, sys ? 0x7D838C : 0x2F78D0);
  fill(x + 1, y + 4, s - 2, s - 7, P.dark ? 0x20262E : 0xFFFFFF);
  fill(x + 3, y + 7, s - 8, 1, 0x9A9A9A);
  fill(x + 3, y + 10, s - 6, 1, 0x9A9A9A);
}

static void ico_chip(int x, int y, int s, unsigned c) {
  int k;
  fill(x + 3, y + 3, s - 6, s - 6, c);
  fill(x + 6, y + 6, s - 12, s - 12, P.dark ? 0x20262E : 0xFFFFFF);
  for (k = 0; k < 3; k++) {
    fill(x + 5 + k * 3, y, 1, 3, c);
    fill(x + 5 + k * 3, y + s - 3, 1, 3, c);
    fill(x, y + 5 + k * 3, 3, 1, c);
    fill(x + s - 3, y + 5 + k * 3, 3, 1, c);
  }
}

static void ico_thread(int x, int y, int s, unsigned c) {
  int k;
  for (k = 0; k < 3; k++) fill(x + 2, y + 3 + k * 4, s - 4 - (k == 1 ? 4 : 0), 2, c);
}

static void ico_arrow(int cx, int cy, int dir, unsigned c) {
  int i;
  if (dir == 2) {
    for (i = 0; i < 6; i++) fill(cx - i, cy - 5 + i, 2 * i + 1, 1, c);
    fill(cx - 1, cy, 3, 7, c);
    return;
  }
  for (i = 0; i < 6; i++) {
    int x = dir == 0 ? cx - 5 + i : cx + 5 - i;
    fill(x, cy - i, 1, 2 * i + 1, c);
  }
  fill(dir == 0 ? cx : cx - 7, cy - 1, 8, 3, c);
}

static void ico_refresh(int cx, int cy, unsigned c) {
  int x, y;
  for (y = -7; y <= 7; y++)
    for (x = -7; x <= 7; x++) {
      int d = x * x + y * y;
      if (d >= 25 && d <= 49 && !(x > 1 && y < -1)) fill(cx + x, cy + y, 1, 1, c);
    }
  for (y = 0; y < 4; y++) fill(cx + 2, cy - 7 + y, 4 - y, 1, c);
  fill(cx + 2, cy - 4, 4, 1, c);
}

static void btn_draw(int x, int y, int w, int h, const char* label, int hot, int def) {
  unsigned bg = hot ? P.btn_hot : P.btn, bd = hot || def ? P.focus : P.btn_b;
  fill(x, y, w, h, bg);
  frame(x, y, w, h, bd);
  if (def) frame(x + 1, y + 1, w - 2, h - 2, bd);
  text_draw(&f_ui, x + (w - text_w(&f_ui, label)) / 2, y + (h - f_ui.h) / 2, label, P.text);
}

/* barra de uso: verde, amarela acima de 60%, vermelha acima de 85% */
static void use_bar(int x, int y, int w, int h, int pm) {
  unsigned c = pm >= 850 ? 0xD04A4A : pm >= 600 ? 0xE0A92C : 0x3AA55A;
  int f = (w - 2) * pm / 1000;
  fill(x, y, w, h, P.sb_track);
  frame(x, y, w, h, P.list_b);
  if (f > 0) fill(x + 1, y + 1, f, h - 2, c);
}

/* ------------------------------------------------------------- regioes de clique */
#define H_BACK 1
#define H_UP 2
#define H_REF 3
#define H_SEARCH 4
#define H_CMD 5
#define H_PLACE 6
#define H_HEAD 7
#define H_ROW 8
#define H_LIST 9
#define H_SB 10
#define H_DBOX 17
#define H_DYES 18
#define H_DNO 19
#define H_DCLOSE 20
#define HR_MAX 200
struct hr {
  int x, y, w, h, id, arg;
};
static struct hr hrs[HR_MAX];
static int nhr;
static int g_mx = -1, g_my = -1;

static void hr_add(int x, int y, int w, int h, int id, int arg) {
  if (nhr >= HR_MAX) return;
  hrs[nhr].x = x;
  hrs[nhr].y = y;
  hrs[nhr].w = w;
  hrs[nhr].h = h;
  hrs[nhr].id = id;
  hrs[nhr].arg = arg;
  nhr++;
}

static int hr_find(int x, int y, int* arg) {
  int i;
  for (i = nhr - 1; i >= 0; i--)
    if (x >= hrs[i].x && y >= hrs[i].y && x < hrs[i].x + hrs[i].w && y < hrs[i].y + hrs[i].h) {
      if (arg) *arg = hrs[i].arg;
      return hrs[i].id;
    }
  return 0;
}

static int hover(int x, int y, int w, int h) {
  return g_mx >= x && g_my >= y && g_mx < x + w && g_my < y + h;
}

/* ------------------------------------------------------------- menus */
#define MN_CTX 1
#define MN_AFF 2
#define MN_PRIO 3
#define MN_RESV 4
#define MN_PREF 5
#define CM_AFF 1
#define CM_PRIO 2
#define CM_RESV 3
#define CM_THREADS 4
#define CM_KILL 5
#define CM_PREF 6
#define CM_FREE 7
#define CM_REF 8
#define ID_AFF_ALL 100
#define ID_AFF_DLG 101
#define ID_AFF_CPU 110   /* + cpu */
#define ID_PRIO 200      /* + prio + 2 */
#define ID_RESV 300      /* + cpu */
#define ID_RESV_NONE 390   /* depois de ID_RESV + MAXC */
#define ID_PREF 400      /* + pref + 1 */
static int mn_kind;
static struct mi mn_items[MAXC_AFF + 8];   /* afinidade: ate 32 CPUs + 4 */
static char mn_txt[MAXC_AFF + 8][64];
static int mn_x, mn_y, mn_hot = -1;
static unsigned mn_pid;      /* o programa do menu */
static int mn_cpu;

static int mi_enabled(int id) {
  if (id >= ID_RESV && id < ID_RESV + MAXC) {
    const struct crow* c = &g_c[id - ID_RESV];
    return !(c->k.flags & 2u) && (!c->k.owner || c->k.owner == mn_pid);
  }
  if (id == CM_FREE) return mn_cpu > 0 && g_c[mn_cpu].k.owner != 0;
  return 1;
}

static int mi_checked(int id) {
  const struct prow* p = pid_row(mn_pid);
  if (id == ID_AFF_ALL) return p && !(p->mask & g_online);
  if (id >= ID_AFF_CPU && id < ID_AFF_CPU + MAXC) return p && (p->mask & g_online) == CB(id - ID_AFF_CPU);
  if (id >= ID_PRIO && id <= ID_PRIO + 4) return p && p->prio == id - ID_PRIO - 2;
  if (id >= ID_RESV && id < ID_RESV + MAXC) return g_c[id - ID_RESV].k.owner == mn_pid && mn_pid;
  if (id >= ID_PREF && id <= ID_PREF + 2) return mn_cpu >= 0 && g_c[mn_cpu].k.pref == id - ID_PREF - 1;
  return 0;
}

static void mn_add(int* n, const char* t, const char* k, int id) {
  if (*n >= MAXC_AFF + 7) return;
  scopy(mn_txt[*n], t, 64);
  mn_items[*n].t = mn_txt[*n];
  mn_items[*n].k = k;
  mn_items[*n].id = id;
  mn_items[*n].sub = 0;
  (*n)++;
  mn_items[*n].t = 0;
}

static void menu_open(int kind, int x, int y) {
  int n = 0, i;
  char b[64];
  mn_items[0].t = 0;
  if (kind == MN_AFF) {
    mn_add(&n, "Todas as CPUs", "", ID_AFF_ALL);
    mn_add(&n, "-", 0, 0);
    for (i = 0; i < g_nc && i < MAXC_AFF; i++) {
      if (!g_c[i].s.online) continue;
      snprintf(b, sizeof(b), i == 0 ? "Somente a CPU 0 (a do WIN)" : "Somente a CPU %d", i);
      mn_add(&n, b, "", ID_AFF_CPU + i);
    }
    mn_add(&n, "-", 0, 0);
    mn_add(&n, "Escolher v\xc3\xa1rias...", "", ID_AFF_DLG);
  } else if (kind == MN_PRIO) {
    for (i = 2; i >= -2; i--) mn_add(&n, prio_name(i), i == 0 ? "padr\xc3\xa3o" : "", ID_PRIO + i + 2);
  } else if (kind == MN_RESV) {
    for (i = 1; i < g_nc && i < MAXC_AFF; i++) {
      if (!g_c[i].s.online) continue;
      if (g_c[i].k.flags & 2u) snprintf(b, sizeof(b), "CPU %d (tempo real)", i);
      else if (g_c[i].k.owner && g_c[i].k.owner != mn_pid) snprintf(b, sizeof(b), "CPU %d (de outro programa)", i);
      else snprintf(b, sizeof(b), "CPU %d s\xc3\xb3 para este programa", i);
      mn_add(&n, b, "", ID_RESV + i);
    }
    mn_add(&n, "-", 0, 0);
    mn_add(&n, "Soltar as reservas deste programa", "", ID_RESV_NONE);
  } else if (kind == MN_PREF) {
    mn_add(&n, "Preferida (recebe primeiro)", "", ID_PREF + 2);
    mn_add(&n, "Normal", "padr\xc3\xa3o", ID_PREF + 1);
    mn_add(&n, "Evitada (s\xc3\xb3 com as outras ocupadas)", "", ID_PREF);
  } else if (g_view == V_CPUS) {
    mn_add(&n, "Prefer\xc3\xaancia...", "", CM_PREF);
    mn_add(&n, "Soltar reserva", "", CM_FREE);
    mn_add(&n, "-", 0, 0);
    mn_add(&n, "Ver threads nesta CPU", "Enter", CM_THREADS);
  } else {
    mn_add(&n, "Enviar para CPU...", "", CM_AFF);
    mn_add(&n, "Prioridade...", "", CM_PRIO);
    mn_add(&n, "Reservar CPU...", "", CM_RESV);
    mn_add(&n, "-", 0, 0);
    if (g_view == V_PROC) mn_add(&n, "Ver threads", "Enter", CM_THREADS);
    mn_add(&n, "Encerrar programa", "Del", CM_KILL);
  }
  if (!n) return;
  mn_kind = kind;
  mn_x = x;
  mn_y = y;
  mn_hot = -1;
}

/* ------------------------------------------------------------- dialogos */
#define DK_KILL 1
#define DK_MSG 2
#define DK_AFF 3
static int dk;
static char dk_title[64];
static char dk_msg[400];
static unsigned dk_pid, dk_mask;

static void dk_open(int kind, const char* title, const char* msg) {
  dk = kind;
  scopy(dk_title, title, (int)sizeof(dk_title));
  scopy(dk_msg, msg, (int)sizeof(dk_msg));
  mn_kind = 0;
}

static void ask_kill(unsigned pid) {
  char u[80], m[300];
  if (!pid) {
    dk_open(DK_MSG, "Encerrar", "As threads do kernel fazem parte do sistema\ne n\xc3\xa3o podem ser encerradas.");
    return;
  }
  cp_to_u8(pid_name(pid), u, (int)sizeof(u));
  snprintf(m, sizeof(m), "Encerrar %s (pid %u)?\nA janela fecha e a mem\xc3\xb3ria dele volta ao sistema.", u, pid);
  dk_pid = pid;
  dk_open(DK_KILL, "Encerrar programa", m);
}

static void ask_aff(unsigned pid) {
  char u[80], m[300];
  const struct prow* p = pid_row(pid);
  cp_to_u8(pid_name(pid), u, (int)sizeof(u));
  snprintf(m, sizeof(m), "CPUs em que %s (pid %u) pode rodar:", u, pid);
  dk_pid = pid;
  dk_mask = p && (p->mask & g_online) ? (p->mask & g_online) : g_online;
  dk_open(DK_AFF, "Afinidade", m);
}

static void dk_answer(int yes) {
  int kind = dk;
  dk = 0;
  if (!yes) return;
  if (kind == DK_KILL) {
    int r = k_kill(dk_pid, 0);
    if (r == -1) dk_open(DK_MSG, "Encerrar", "O WIN n\xc3\xa3o est\xc3\xa1 aberto.");
    else if (r == -2) dk_open(DK_MSG, "Encerrar", "O WIN n\xc3\xa3o respondeu ao pedido.");
    else if (r == 0) set_status("nenhum programa encerrado (j\xc3\xa1 tinha terminado?)");
    else set_status("programa encerrado");
    reload();
  } else if (kind == DK_AFF) {
    if (!(dk_mask & g_online)) {
      dk_open(DK_MSG, "Afinidade", "Escolha pelo menos uma CPU.");
      return;
    }
    /* todas marcadas = 0: vale tambem para as CPUs acima da 31 */
    do_aff(dk_pid, (dk_mask & g_online) == g_online ? 0 : dk_mask);
  }
}

/* ------------------------------------------------------------- comandos */
static void cmd_run(int id, int x, int y) {
  int pid = mn_kind ? (int)mn_pid : sel_pid();
  int cpu = mn_kind ? mn_cpu : sel_cpu();
  int was = mn_kind;
  mn_kind = 0;
  if (!was) {
    mn_pid = pid > 0 ? (unsigned)pid : 0;
    mn_cpu = cpu;
  }
  if (id == CM_REF) {
    reload();
    set_status("lista atualizada");
    return;
  }
  if (id == CM_THREADS) {
    open_sel();
    return;
  }
  if (id == CM_KILL) {
    if (pid >= 0) ask_kill((unsigned)pid);
    return;
  }
  if (!k_sched) {
    dk_open(DK_MSG, "Gerenciador de Processos",
            "Este kernel n\xc3\xa3o tem o k_sched_ctl (afinidade e prioridade).\n"
            "Atualize o kernel (TROCA KERNEL ou reinicie com o novo).");
    return;
  }
  if (id == CM_AFF || id == CM_PRIO || id == CM_RESV) {
    if (pid < 0) return;
    if (pid == 0) {
      dk_open(DK_MSG, "Kernel", "As threads do kernel n\xc3\xa3o aceitam ajuste.");
      return;
    }
    menu_open(id == CM_AFF ? MN_AFF : id == CM_PRIO ? MN_PRIO : MN_RESV, x, y);
    return;
  }
  if (id == CM_PREF) {
    if (cpu >= 0) menu_open(MN_PREF, x, y);
    return;
  }
  if (id == CM_FREE) {
    if (cpu > 0) do_reserve(cpu, 0);
    return;
  }
  if (id == ID_AFF_ALL) do_aff(mn_pid, 0);
  else if (id == ID_AFF_DLG) ask_aff(mn_pid);
  else if (id >= ID_AFF_CPU && id < ID_AFF_CPU + MAXC) do_aff(mn_pid, CB(id - ID_AFF_CPU));
  else if (id >= ID_PRIO && id <= ID_PRIO + 4) do_prio(mn_pid, id - ID_PRIO - 2);
  else if (id == ID_RESV_NONE) {
    int i;
    for (i = 1; i < g_nc; i++)
      if (g_c[i].k.owner == mn_pid && mn_pid) do_reserve(i, 0);
  } else if (id >= ID_RESV && id < ID_RESV + MAXC) {
    int c = id - ID_RESV;
    do_reserve(c, g_c[c].k.owner == mn_pid ? 0 : mn_pid);
  } else if (id >= ID_PREF && id <= ID_PREF + 2)
    do_pref(mn_cpu, id - ID_PREF - 1);
}

/* ------------------------------------------------------------- desenho */
static int top_h, cmd_h, nav_w, stat_h, row_h, head_h;
static int lx, ly, lw, lh;
static int g_rows = 10;
static int sb_drag;

static void ui_geometry(void) {
  top_h = f_ui.h + 26;
  cmd_h = f_ui.h + 18;
  row_h = f_ui.h + 10;
  head_h = f_ui.h + 12;
  stat_h = f_ui.h + 10;
  nav_w = fbw >= 900 ? 210 : fbw >= 640 ? 180 : 0;
  lx = nav_w;
  ly = top_h + cmd_h;
  lw = fbw - nav_w;
  lh = fbh - ly - stat_h;
  if (lh < head_h + row_h) lh = head_h + row_h;
  g_rows = (lh - head_h - 2) / row_h;
  if (g_rows < 1) g_rows = 1;
}

static void crumb(char* out, int max) {
  char u[80];
  if (g_view == V_PROC) scopy(out, "Este computador  >  Processos", max);
  else if (g_view == V_CPUS) scopy(out, "Este computador  >  Processadores", max);
  else if (g_fpid >= 0) {
    cp_to_u8(pid_name((unsigned)g_fpid), u, (int)sizeof(u));
    snprintf(out, (size_t)max, "Este computador  >  Processos  >  %s (pid %d)  >  Threads", u, g_fpid);
  } else if (g_fcpu >= 0)
    snprintf(out, (size_t)max, "Este computador  >  Processadores  >  CPU %d  >  Threads", g_fcpu);
  else
    scopy(out, "Este computador  >  Threads", max);
}

static void draw_top(void) {
  int x = 8, y = 6, b = top_h - 12, sw, ax, aw, i;
  int en[3];
  char c[200];
  en[0] = g_hn > 0;
  en[1] = g_view != V_PROC;
  en[2] = 1;
  fill(0, 0, fbw, top_h, P.bar_bg);
  for (i = 0; i < 3; i++) {
    unsigned col = en[i] ? P.text : P.dis;
    if (en[i] && hover(x, y, b, b)) fill(x, y, b, b, P.mb_hot);
    if (i == 2) ico_refresh(x + b / 2, y + b / 2, col);
    else ico_arrow(x + b / 2, y + b / 2, i == 0 ? 0 : 2, col);
    if (en[i]) hr_add(x, y, b, b, i == 0 ? H_BACK : i == 1 ? H_UP : H_REF, 0);
    x += b + 4;
  }
  sw = fbw >= 760 ? 230 : 150;
  ax = x + 6;
  aw = fbw - ax - sw - 18;
  if (aw < 120) aw = 120;
  fill(ax, y, aw, b, P.field_bg);
  frame(ax, y, aw, b, P.field_b);
  ico_chip(ax + 7, y + b / 2 - 8, 16, P.dim);
  crumb(c, (int)sizeof(c));
  text_fit(&f_ui, ax + 30, y + (b - f_ui.h) / 2, c, aw - 38, P.text);
  {
    int sx = ax + aw + 10, k, xx, yy;
    fld_draw(&g_find, sx, y, sw, b, 1);
    if (!g_find.n) {
      int cx = sx + sw - 16, cy = y + b / 2 - 2;
      text_draw(&f_ui, sx + 8, y + (b - f_ui.h) / 2, "Pesquisar", P.dim);
      for (yy = -5; yy <= 5; yy++)
        for (xx = -5; xx <= 5; xx++) {
          int d = xx * xx + yy * yy;
          if (d >= 12 && d <= 25) fill(cx + xx, cy + yy, 1, 1, P.dim);
        }
      for (k = 0; k < 4; k++) fill(cx + 4 + k, cy + 4 + k, 2, 2, P.dim);
    }
    hr_add(sx, y, sw, b, H_SEARCH, 0);
  }
  fill(0, top_h - 1, fbw, 1, P.bar_line);
}

static void draw_cmdbar(void) {
  static const char* const lab_p[5] = {"Enviar para CPU", "Prioridade", "Reservar CPU", "Ver threads", "Encerrar"};
  static const int id_p[5] = {CM_AFF, CM_PRIO, CM_RESV, CM_THREADS, CM_KILL};
  static const char* const lab_c[3] = {"Prefer\xc3\xaancia", "Soltar reserva", "Ver threads"};
  static const int id_c[3] = {CM_PREF, CM_FREE, CM_THREADS};
  int x = 8, y = top_h + 4, h = cmd_h - 8, i, n = g_view == V_CPUS ? 3 : 5;
  int has = g_sel >= 0;
  fill(0, top_h, fbw, cmd_h, P.bar_bg);
  for (i = 0; i < n; i++) {
    const char* lab = g_view == V_CPUS ? lab_c[i] : lab_p[i];
    int id = g_view == V_CPUS ? id_c[i] : id_p[i];
    int drop = id == CM_AFF || id == CM_PRIO || id == CM_RESV || id == CM_PREF;
    int en = has, w;
    unsigned c;
    if (g_view == V_THR && id == CM_THREADS) continue;
    if (id == CM_FREE) en = has && sel_cpu() > 0 && g_c[sel_cpu()].k.owner != 0;
    w = text_w(&f_ui, lab) + 34 + (drop ? 14 : 0);
    c = en ? P.text : P.dis;
    if (en && hover(x, y, w, h)) fill(x, y, w, h, P.mb_hot);
    if (id == CM_AFF || id == CM_PREF) ico_chip(x + 6, y + h / 2 - 8, 16, en ? 0x2F78D0 : P.dis);
    else if (id == CM_PRIO) ico_arrow(x + 14, y + h / 2 - 1, 2, en ? 0x3AA55A : P.dis);
    else if (id == CM_RESV || id == CM_FREE) {
      frame(x + 7, y + h / 2 - 2, 14, 9, c);
      frame(x + 10, y + h / 2 - 7, 8, 6, c);
      fill(x + 8, y + h / 2 - 1, 12, 7, en ? 0xE0A92C : P.dis);
    } else if (id == CM_THREADS) ico_thread(x + 6, y + h / 2 - 8, 16, c);
    else {
      int k;
      for (k = 0; k < 9; k++) {
        fill(x + 9 + k, y + h / 2 - 4 + k, 2, 1, en ? 0xD04A4A : P.dis);
        fill(x + 17 - k, y + h / 2 - 4 + k, 2, 1, en ? 0xD04A4A : P.dis);
      }
    }
    text_draw(&f_ui, x + 28, y + (h - f_ui.h) / 2, lab, c);
    if (drop) draw_tri_down(x + w - 16, y + h / 2 - 1, 4, c);
    if (en) hr_add(x, y, w, h, H_CMD, id);
    x += w + 4;
  }
  fill(0, top_h + cmd_h - 1, fbw, 1, P.bar_line);
}

/* lugares do painel: tipo 0 cabecalho, 1 programas, 2 threads, 3 CPUs, 4 CPU arg */
#define NPL (5 + MAXC)   /* 5 + uma por CPU */
static char pl_lab[NPL][32];
static int pl_kind[NPL], pl_arg[NPL];
static int npl;

static void places_build(void) {
  int i;
  npl = 0;
  scopy(pl_lab[npl], "Processos", 32);
  pl_kind[npl++] = 0;
  scopy(pl_lab[npl], "Programas", 32);
  pl_kind[npl++] = 1;
  scopy(pl_lab[npl], "Threads", 32);
  pl_kind[npl++] = 2;
  scopy(pl_lab[npl], "Processadores", 32);
  pl_kind[npl++] = 0;
  scopy(pl_lab[npl], "Todas as CPUs", 32);
  pl_kind[npl++] = 3;
  for (i = 0; i < g_nc && npl < NPL; i++) {
    if (!g_c[i].s.online) continue;
    snprintf(pl_lab[npl], 32, "CPU %d", i);
    pl_kind[npl] = 4;
    pl_arg[npl++] = i;
  }
}

static void draw_nav(void) {
  int i, y = ly + 6, ih = f_ui.h + 10;
  if (!nav_w) return;
  fill(0, ly, nav_w, fbh - ly - stat_h, P.ed_bg);
  fill(nav_w - 1, ly, 1, fbh - ly - stat_h, P.bar_line);
  clip_to(0, ly, nav_w - 1, fbh - ly - stat_h);
  for (i = 0; i < npl; i++) {
    int on;
    if (pl_kind[i] == 0) {
      if (i) y += 6;
      text_draw(&f_ui, 12, y + (ih - f_ui.h) / 2, pl_lab[i], P.dim);
      y += ih;
      continue;
    }
    on = (pl_kind[i] == 1 && g_view == V_PROC) || (pl_kind[i] == 2 && g_view == V_THR && g_fcpu < 0) ||
         (pl_kind[i] == 3 && g_view == V_CPUS) || (pl_kind[i] == 4 && g_view == V_THR && g_fcpu == pl_arg[i]);
    if (on) fill(4, y, nav_w - 9, ih, P.list_sel);
    else if (hover(4, y, nav_w - 9, ih)) fill(4, y, nav_w - 9, ih, P.list_hot);
    if (pl_kind[i] == 1) ico_app(20, y + ih / 2 - 8, 16, 0);
    else if (pl_kind[i] == 2) ico_thread(20, y + ih / 2 - 8, 16, P.text);
    else ico_chip(20, y + ih / 2 - 8, 16, pl_kind[i] == 3 ? 0x2F78D0 : 0x7D838C);
    text_fit(&f_ui, 44, y + (ih - f_ui.h) / 2, pl_lab[i], nav_w - (pl_kind[i] == 4 ? 136 : 52), P.text);
    if (pl_kind[i] == 4) {
      /* uso da CPU, pequeno, na direita */
      char b[16];
      int pm = g_c[pl_arg[i]].pm;
      use_bar(nav_w - 88, y + ih / 2 - 4, 30, 8, pm);
      snprintf(b, sizeof(b), "%d%%", (pm + 5) / 10);
      text_draw(&f_ui, nav_w - 52, y + (ih - f_ui.h) / 2, b, P.dim);
    }
    hr_add(4, y, nav_w - 9, ih, H_PLACE, i);
    y += ih;
  }
  clip_all();
}

static void draw_list(void) {
  int x = lx, y = ly, w = lw, h = lh, i, k, sbw = 14, iw, fixed = 0, cx;
  char b[200];
  fill(x, y, w, h, P.ed_bg);
  iw = w - (g_nv > g_rows ? sbw : 0);
  cols_pick();
  /* em janela estreita somem as colunas da direita */
  for (k = 1; k < g_ncol; k++) fixed += g_cols[k].w;
  while (g_ncol > 2 && iw - fixed < 190) fixed -= g_cols[--g_ncol].w;
  cx = x + iw - 8;
  for (k = g_ncol - 1; k >= 1; k--) {
    cx -= g_cols[k].w;
    g_colx[k] = cx;
  }
  g_colx[0] = x + 8;
  /* cabecalho */
  for (k = 0; k < g_ncol; k++) {
    int x0 = g_colx[k], x1 = k + 1 < g_ncol ? g_colx[k + 1] : x + iw, tw = text_w(&f_ui, g_cols[k].t);
    int tx = k == 0 ? x0 + 26 : g_cols[k].right ? x1 - 14 - tw : x0;
    if (hover(x0 - 6, y, x1 - x0, head_h)) fill(x0 - 6, y, x1 - x0, head_h, P.list_hot);
    if (k) fill(x0 - 7, y + 4, 1, head_h - 8, P.list_b);
    text_draw(&f_ui, tx, y + (head_h - f_ui.h) / 2, g_cols[k].t, P.head);
    if (g_sortk[g_view] == g_cols[k].key) {
      if (g_rev[g_view]) draw_tri_up(tx + tw / 2 - 4, y + 1, 4, P.dim);
      else draw_tri_down(tx + tw / 2 - 4, y + 1, 4, P.dim);
    }
    hr_add(x0 - 6, y, x1 - x0, head_h, H_HEAD, g_cols[k].key);
  }
  fill(x, y + head_h - 1, w, 1, P.list_b);
  y += head_h;
  h -= head_h;
  hr_add(x, y, iw, h, H_LIST, 0);
  if (g_top > g_nv - g_rows) g_top = g_nv - g_rows;
  if (g_top < 0) g_top = 0;
  clip_to(x, y, iw, h);
  for (i = 0; i < g_rows + 1 && g_top + i < g_nv; i++) {
    int idx = g_top + i, row = g_vis[idx], iy = y + 1 + i * row_h, ty = iy + (row_h - f_ui.h) / 2;
    if (idx == g_sel) {
      fill(x + 2, iy, iw - 4, row_h, P.list_sel);
      if (P.dark == 0) frame(x + 2, iy, iw - 4, row_h, mixc(P.list_sel, P.focus, 70));
    } else if (hover(x + 2, iy, iw - 4, row_h))
      fill(x + 2, iy, iw - 4, row_h, P.list_hot);
    if (g_view == V_PROC) ico_app(x + 10, iy + row_h / 2 - 8, 16, g_p[row].pid == 0 || g_p[row].pid == K_PID_WIN);
    else if (g_view == V_CPUS) ico_chip(x + 10, iy + row_h / 2 - 8, 16, g_c[row].s.online ? 0x2F78D0 : P.dis);
    else ico_thread(x + 10, iy + row_h / 2 - 8, 16, g_t[row].t.state == 1 ? 0x3AA55A : P.dim);
    for (k = 0; k < g_ncol; k++) {
      int x0 = g_colx[k], x1 = k + 1 < g_ncol ? g_colx[k + 1] : x + iw, key = g_cols[k].key;
      cell(row, key, b, (int)sizeof(b));
      if (k == 0) text_fit(&f_ui, x + 34, ty, b, x1 - (x + 34) - 12, P.text);
      else if (key == 11) {
        use_bar(x0, iy + row_h / 2 - 5, 110, 10, g_c[row].pm);
        text_draw(&f_ui, x0 + 118, ty, b, P.text);
      } else if (g_cols[k].right) {
        unsigned c = P.dim;
        /* BKL: 20% de uma CPU ja trava o WIN; 50%, vermelho */
        if (key == 7 || key == 8) {
          int v = key == 7 ? g_p[row].wpm : g_p[row].bpm;
          if (v >= 500) c = 0xD04A4A;
          else if (v >= 200) c = 0xE0A92C;
        }
        text_draw(&f_ui, x1 - 14 - text_w(&f_ui, b), ty, b, c);
      } else {
        unsigned c = P.dim;
        /* ajustes fora do padrao chamam a atencao */
        if ((key == 5 && g_p[row].prio) || (key == 4 && (g_p[row].mask || g_p[row].resv)) ||
            (key == 14 && g_c[row].k.pref) || (key == 15 && g_c[row].k.owner) || (key == 26 && g_t[row].t.prio))
          c = P.focus;
        text_fit(&f_ui, x0, ty, b, x1 - x0 - 10, c);
      }
    }
    hr_add(x + 2, iy, iw - 4, row_h, H_ROW, idx);
  }
  clip_all();
  if (g_nv == 0)
    text_draw(&f_ui, x + 34, y + row_h + 8,
              g_find.n ? "Nenhum item corresponde \xc3\xa0 pesquisa."
              : g_view == V_THR ? (k_sched ? "Nenhuma thread aqui: o programa roda s\xc3\xb3 na CPU 0 (thread principal)."
                                           : "Este kernel n\xc3\xa3o lista as threads.")
              : "Nada para mostrar.",
              P.dim);
  if (g_nv > g_rows) {
    int tx = x + w - sbw, tl = h * g_rows / g_nv, tp;
    if (tl < 24) tl = 24;
    tp = (h - tl) * g_top / (g_nv - g_rows);
    fill(tx, y, sbw, h, P.sb_track);
    fill(tx + 3, y + tp + 2, sbw - 6, tl - 4, sb_drag ? P.sb_drag : hover(tx, y + tp, sbw, tl) ? P.sb_hot : P.sb_thumb);
    hr_add(tx, y, sbw, h, H_SB, 0);
  }
}

static void draw_status(void) {
  int y = fbh - stat_h, w;
  char b[200];
  fill(0, y, fbw, stat_h, P.stat_bg);
  fill(0, y, fbw, 1, P.stat_line);
  if (g_view == V_PROC) snprintf(b, sizeof(b), "%d programa%s", g_nv, g_nv == 1 ? "" : "s");
  else if (g_view == V_CPUS) snprintf(b, sizeof(b), "%d CPUs", g_nv);
  else snprintf(b, sizeof(b), "%d thread%s", g_nv, g_nv == 1 ? "" : "s");
  w = text_draw(&f_ui, 12, y + (stat_h - f_ui.h) / 2, b, P.text);
  fill(12 + w + 12, y + 5, 1, stat_h - 10, P.stat_line);
  snprintf(b, sizeof(b), "Uso das CPUs %d%%", (g_total_pm + 5) / 10);
  bkl_note(b, (int)sizeof(b));
  w += 24 + text_draw(&f_ui, 12 + w + 24, y + (stat_h - f_ui.h) / 2, b, P.text);
  if (!k_sched) scopy(b, "kernel sem k_sched_ctl: s\xc3\xb3 ver e encerrar", (int)sizeof(b));
  else scopy(b, g_status, (int)sizeof(b));
  if (b[0]) {
    int sw = text_w(&f_ui, b);
    if (sw > fbw - (12 + w + 40)) sw = fbw - (12 + w + 40);
    if (sw > 20) text_fit(&f_ui, fbw - 12 - sw, y + (stat_h - f_ui.h) / 2, b, sw, P.dim);
  }
}

static void draw_dialog(void) {
  int nl = 1, mw = 0, k, w, h, x, y, th = f_ui.h + 14, by, bw = 96, bh = f_ui.h + 14;
  int box_h = dk == DK_AFF ? ((g_nc < MAXC_AFF ? g_nc : MAXC_AFF) + 3) / 4 * (f_ui.h + 14) + 8 : 0;   /* 4 CPUs por linha */
  char line[200];
  int j, n = 0;
  if (!dk) return;
  for (j = 0;; j++) {
    if (dk_msg[j] == '\n' || !dk_msg[j]) {
      line[n] = 0;
      if (text_w(&f_ui, line) > mw) mw = text_w(&f_ui, line);
      if (!dk_msg[j]) break;
      nl++;
      n = 0;
    } else if (n < 199)
      line[n++] = dk_msg[j];
  }
  w = mw + 60;
  if (w < 420) w = 420;
  if (w > fbw - 20) w = fbw - 20;
  h = th + 24 + nl * (f_ui.h + 4) + box_h + 24 + bh + 18;
  x = (fbw - w) / 2;
  y = (fbh - h) / 3;
  shadow(x, y, w, h, 6);
  fill(x, y, w, h, P.dlg_bg);
  fill(x, y, w, th, P.dlg_title);
  frame(x, y, w, h, P.dlg_frame);
  text_draw(&f_ui, x + 12, y + (th - f_ui.h) / 2, dk_title, P.text);
  {
    int bx = x + w - 46, on = hover(bx, y, 45, th - 1), cx = bx + 22, cy = y + th / 2;
    if (on) fill(bx, y + 1, 45, th - 2, 0xE81123);
    for (k = -5; k <= 5; k++) {
      fill(cx + k, cy + k, 1, 1, on ? 0xFFFFFF : P.text);
      fill(cx + k, cy - k, 1, 1, on ? 0xFFFFFF : P.text);
    }
    hr_add(bx, y, 45, th, H_DCLOSE, 0);
  }
  fill(x + 1, y + th, w - 2, h - th - bh - 26, P.dlg_body);
  n = 0;
  {
    int ly2 = y + th + 22;
    for (j = 0;; j++) {
      if (dk_msg[j] == '\n' || !dk_msg[j]) {
        line[n] = 0;
        text_draw(&f_ui, x + 24, ly2, line, dk == DK_KILL ? P.ask : P.text);
        ly2 += f_ui.h + 4;
        n = 0;
        if (!dk_msg[j]) break;
      } else if (n < 199)
        line[n++] = dk_msg[j];
    }
    if (dk == DK_AFF) {
      /* caixas de marcar: 4 CPUs por linha */
      int c, col = 0, bx = x + 24, byy = ly2 + 8, cw = (w - 48) / 4, s = f_ui.h + 2;
      for (c = 0; c < g_nc && c < MAXC_AFF; c++) {
        char t[24];
        int on;
        if (!g_c[c].s.online) continue;
        on = (dk_mask >> c) & 1u;
        fill(bx, byy, s, s, P.field_bg);
        frame(bx, byy, s, s, hover(bx, byy, cw - 6, s) ? P.focus : P.field_b);
        if (on) draw_check(bx + 3, byy + 2, s - 6, P.focus);
        snprintf(t, sizeof(t), "CPU %d", c);
        text_draw(&f_ui, bx + s + 8, byy + 1, t, P.text);
        hr_add(bx, byy, cw - 6, s, H_DBOX, c);
        bx += cw;
        if (++col == 4) {
          col = 0;
          bx = x + 24;
          byy += f_ui.h + 14;
        }
      }
    }
  }
  by = y + h - bh - 13;
  if (dk == DK_MSG) {
    btn_draw(x + w - 12 - bw, by, bw, bh, "OK", hover(x + w - 12 - bw, by, bw, bh), 1);
    hr_add(x + w - 12 - bw, by, bw, bh, H_DYES, 0);
  } else {
    const char* yes = dk == DK_AFF ? "OK" : "Sim";
    const char* no = dk == DK_AFF ? "Cancelar" : "N\xc3\xa3o";
    btn_draw(x + w - 12 - bw - 8 - bw, by, bw, bh, yes, hover(x + w - 12 - bw - 8 - bw, by, bw, bh), 1);
    hr_add(x + w - 12 - bw - 8 - bw, by, bw, bh, H_DYES, 0);
    btn_draw(x + w - 12 - bw, by, bw, bh, no, hover(x + w - 12 - bw, by, bw, bh), 0);
    hr_add(x + w - 12 - bw, by, bw, bh, H_DNO, 0);
  }
  /* o dialogo e o unico que recebe clique */
  {
    int i, keep = 0;
    for (i = 0; i < nhr; i++)
      if (hrs[i].id >= H_DBOX) hrs[keep++] = hrs[i];
    nhr = keep;
  }
}

static void render(void) {
  nhr = 0;
  clip_all();
  ui_geometry();
  fill(0, 0, fbw, fbh, P.ed_bg);
  draw_top();
  draw_cmdbar();
  draw_nav();
  draw_list();
  draw_status();
  if (mn_kind) {
    struct pg g;
    pop_geom(mn_items, mn_x, mn_y, &g);
    draw_pop(mn_items, &g, mn_hot, -1);
  }
  draw_dialog();
  clip_all();
}

static int fb_alloc(void) {
  int w = 0, h = 0;
  unsigned* n;
  k_gui_size(&w, &h);
  if (w < 64) w = 64;
  if (h < 64) h = 64;
  if (fb && w == fbw && h == fbh) return 1;
  n = (unsigned*)malloc((size_t)w * (size_t)h * 4);
  if (!n) return 0;
  if (fb) free(fb);
  fb = n;
  fbw = w;
  fbh = h;
  clip_all();
  return 1;
}

static int wait_ev(gui_event_t* ev, int ms) {
  int raw[4];
  int t = k_gui_event(raw, ms);
  if (t < 0) {
    ev->type = -1;
    return -1;
  }
  ev->type = raw[0];
  ev->x = raw[1];
  ev->y = raw[2];
  ev->key = raw[3];
  return ev->type;
}

/* ------------------------------------------------------------- entrada */
static unsigned last_ms;
static int last_row = -1;

static void scroll_to_sel(void) {
  if (g_sel < 0) return;
  if (g_sel < g_top) g_top = g_sel;
  if (g_sel >= g_top + g_rows) g_top = g_sel - g_rows + 1;
}

static void sb_to(int y) {
  int h = lh - head_h, y0 = ly + head_h, max = g_nv - g_rows;
  if (max <= 0 || h <= 0) return;
  g_top = clampi((y - y0) * g_nv / h - g_rows / 2, 0, max);
}

static void on_down(int x, int y, int button) {
  int arg = 0, id;
  if (mn_kind) {
    struct pg g;
    int h;
    pop_geom(mn_items, mn_x, mn_y, &g);
    h = pop_hit(mn_items, &g, x, y);
    if (h >= 0) {
      if (mi_enabled(mn_items[h].id)) cmd_run(mn_items[h].id, mn_x, mn_y);
    } else
      mn_kind = 0;
    return;
  }
  id = hr_find(x, y, &arg);
  if (dk) {
    if (id == H_DYES) dk_answer(1);
    else if (id == H_DNO || id == H_DCLOSE) dk_answer(0);
    else if (id == H_DBOX) dk_mask ^= CB(arg);
    return;
  }
  if (button == 2) {
    if (id == H_ROW) {
      sel_set(arg);
      mn_pid = sel_pid() > 0 ? (unsigned)sel_pid() : 0;
      mn_cpu = sel_cpu();
      if (g_view != V_CPUS && sel_pid() <= 0) return;   /* threads do kernel, laco do WIN */
      menu_open(MN_CTX, x, y);
    }
    return;
  }
  switch (id) {
    case H_BACK: view_back(); break;
    case H_UP: view_go(V_PROC, -1, -1, 1); break;
    case H_REF:
      reload();
      set_status("lista atualizada");
      break;
    case H_CMD: {
      int i;
      mn_kind = 0;
      for (i = 0; i < nhr; i++)
        if (hrs[i].id == H_CMD && hrs[i].arg == arg) cmd_run(arg, hrs[i].x, hrs[i].y + hrs[i].h);
      break;
    }
    case H_PLACE:
      if (pl_kind[arg] == 1) view_go(V_PROC, -1, -1, 1);
      else if (pl_kind[arg] == 2) view_go(V_THR, -1, -1, 1);
      else if (pl_kind[arg] == 3) view_go(V_CPUS, -1, -1, 1);
      else if (pl_kind[arg] == 4) view_go(V_THR, -1, pl_arg[arg], 1);
      break;
    case H_HEAD:
      if (g_sortk[g_view] == arg) g_rev[g_view] = !g_rev[g_view];
      else {
        g_sortk[g_view] = arg;
        g_rev[g_view] = 0;
      }
      rebuild();
      break;
    case H_ROW: {
      unsigned now = k_ms();
      sel_set(arg);
      if (last_row == arg && now - last_ms < 450u) {
        open_sel();
        last_row = -1;
      } else {
        last_row = arg;
        last_ms = now;
      }
      break;
    }
    case H_LIST: sel_set(-1); break;
    case H_SB:
      sb_drag = 1;
      sb_to(y);
      break;
  }
}

static void menu_key(int k) {
  int n = 0, i;
  while (mn_items[n].t) n++;
  if (k == 27) {
    mn_kind = 0;
    return;
  }
  if (k == GUI_KEY_DOWN || k == GUI_KEY_UP) {
    int d = k == GUI_KEY_DOWN ? 1 : -1;
    i = mn_hot;
    do {
      i = (i + d + n) % n;
    } while (n > 1 && mn_items[i].t[0] == '-' && !mn_items[i].t[1]);
    mn_hot = i;
    return;
  }
  if ((k == '\r' || k == '\n') && mn_hot >= 0 && mn_hot < n && mi_enabled(mn_items[mn_hot].id))
    cmd_run(mn_items[mn_hot].id, mn_x, mn_y);
}

static int on_key(int k, int mods) {
  if (dk) {
    if (k == 27 || ((k == 'n' || k == 'N') && dk == DK_KILL)) dk_answer(dk == DK_MSG);
    else if (k == '\r' || k == '\n' || ((k == 's' || k == 'S') && dk == DK_KILL)) dk_answer(1);
    else if (dk == DK_AFF) {          /* 0-9 e A-V: CPU 0 a 31 */
      int c = k >= '0' && k <= '9' ? k - '0' : k >= 'a' && k <= 'v' ? k - 'a' + 10 : k >= 'A' && k <= 'V' ? k - 'A' + 10 : -1;
      if (c >= 0 && c < g_nc && c < MAXC_AFF && g_c[c].s.online) dk_mask ^= CB(c);
    }
    return 0;
  }
  if (mn_kind) {
    menu_key(k);
    return 0;
  }
  if (k == GUI_KEY_F1 + 4) {
    reload();
    set_status("lista atualizada");
    return 0;
  }
  if (k == GUI_KEY_UP || k == GUI_KEY_DOWN || k == GUI_KEY_PGUP || k == GUI_KEY_PGDN ||
      (g_find.n == 0 && (k == GUI_KEY_HOME || k == GUI_KEY_END))) {
    int s = g_sel;
    if (k == GUI_KEY_UP) s = s < 0 ? 0 : s - 1;
    else if (k == GUI_KEY_DOWN) s++;
    else if (k == GUI_KEY_PGUP) s -= g_rows;
    else if (k == GUI_KEY_PGDN) s += g_rows;
    else if (k == GUI_KEY_HOME) s = 0;
    else s = g_nv - 1;
    sel_set(clampi(s, 0, g_nv - 1));
    scroll_to_sel();
    return 0;
  }
  if (k == '\r' || k == '\n') {
    open_sel();
    return 0;
  }
  if (k == GUI_KEY_DEL && g_find.n == 0) {
    if (sel_pid() >= 0) ask_kill((unsigned)sel_pid());
    return 0;
  }
  if (k == 27) {
    if (g_find.n) {
      fld_set_utf8(&g_find, "");
      rebuild();
    } else if (g_hn) view_back();
    else return 1;
    return 0;
  }
  if (k == 8 && g_find.n == 0) {
    view_back();
    return 0;
  }
  if (fld_key(&g_find, k, mods)) {
    g_top = 0;
    rebuild();
    if (g_sel < 0 && g_nv) sel_set(0);
  }
  return 0;
}

int main(void) {
  gui_event_t ev;
  int scr_w = 0, scr_h = 0, need = 1;
  int (*k_hov)(int) = 0;
  unsigned last_load;

  if (gui_open_pct("Gerenciador de Processos", 72, 68) != 0) {
    printf("TASKMGR: nao abriu a janela (rode pelo WIN)\n");
    return 1;
  }
  k_hov = (int (*)(int))k_dl_sym(0, "k_gui_hover", 0);
  if (k_hov) k_hov(1);
  k_sched = (int (*)(int, unsigned, unsigned, void*, int))k_dl_sym(0, "k_sched_ctl", 0);
  if (k_sched && k_sched(0, 0, 0, 0, 0) < 1) k_sched = 0;
  g_v2 = k_sched && k_sched(0, 0, 0, 0, 0) >= 2;
  k_win_size(&scr_w, &scr_h);
  pal_sync();
  ui_font_init(scr_h >= 1000 ? 16 : scr_h >= 700 ? 15 : 13);
  if (!fb_alloc()) {
    gui_close();
    return 1;
  }
  fld_set_utf8(&g_find, "");
  load();
  places_build();
  rebuild();
  last_load = k_ms();

  while (run) {
    int t;
    if (need) {
      render();
      gui_pixels(0, 0, fbw, fbh, fb, fbw * 4);
      gui_present();
      need = 0;
    }
    t = wait_ev(&ev, 250);
    if (t < 0) break;
    if (pal_sync()) need = 1;
    /* a lista se atualiza a cada segundo (parada com menu ou dialogo aberto) */
    if (k_ms() - last_load >= 1000u && !mn_kind && !dk && !sb_drag) {
      reload();
      places_build();
      last_load = k_ms();
      need = 1;
    }
    if (t == GUI_EV_NONE) continue;
    do {
      if (ev.type == GUI_EV_CLOSE) {
        run = 0;
      } else if (ev.type == GUI_EV_RESIZE) {
        fb_alloc();
      } else if (ev.type == GUI_EV_MOVE || ev.type == GUI_EV_DRAG) {
        g_mx = ev.x;
        g_my = ev.y;
        if (sb_drag) sb_to(ev.y);
        if (mn_kind) {
          struct pg g;
          int h;
          pop_geom(mn_items, mn_x, mn_y, &g);
          h = pop_hit(mn_items, &g, ev.x, ev.y);
          if (h != -2) mn_hot = h;
        }
      } else if (ev.type == GUI_EV_UP) {
        sb_drag = 0;
      } else if (ev.type == GUI_EV_DOWN) {
        g_mx = ev.x;
        g_my = ev.y;
        on_down(ev.x, ev.y, ev.key);
      } else if (ev.type == GUI_EV_WHEEL) {
        if (!mn_kind && !dk) g_top = clampi(g_top + ev.key * 3, 0, g_nv - g_rows > 0 ? g_nv - g_rows : 0);
      } else if (ev.type == GUI_EV_KEY) {
        if (on_key(ev.key, ev.x)) run = 0;
      }
      if (!run) break;
      t = wait_ev(&ev, 0);
      if (t < 0) run = 0;
    } while (t > 0);
    need = 1;
  }
  gui_close();
  return 0;
}
