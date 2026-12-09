/* dados.c - Le do kernel o que ocupa a memoria (k_ps, k_memmap) e formata. */
#include "top.h"

struct proc* procs;
static int procs_cap;
int n_procs;
int ordem = ORD_MEM;
struct resumo res;
unsigned mapa_kb[MAPA_MAX * KM_CATS];
int mapa_n;
unsigned mapa_cel_kb;

/* Tamanhos de celula que dao numeros redondos na legenda, em MB. */
static const unsigned redondos[] = {
  1, 2, 4, 5, 8, 10, 16, 20, 25, 32, 40, 50, 64, 100, 128, 200, 256, 500, 512, 1024, 2048, 4096
};

void mapa_le(int cells, unsigned pid) {
  unsigned cel = 0, span_mb;
  int i;
  if (cells > MAPA_MAX) cells = MAPA_MAX;
  /* Primeiro em potencia de 2, so para saber ate onde vai a RAM. */
  mapa_n = k_memmap(mapa_kb, cells, &cel, pid);
  if (mapa_n <= 0) {
    mapa_n = 0;
    mapa_cel_kb = 0;
    return;
  }
  span_mb = (unsigned)mapa_n * (cel >> 10);
  for (i = 0; i < (int)(sizeof redondos / sizeof redondos[0]); i++)
    if ((span_mb + redondos[i] - 1) / redondos[i] <= (unsigned)cells) break;
  if (i < (int)(sizeof redondos / sizeof redondos[0]) && (redondos[i] << 10) < cel) {
    cel = redondos[i] << 10;
    mapa_n = k_memmap(mapa_kb, cells, &cel, pid);
  }
  mapa_cel_kb = cel;
}

static void resume(void) {
  int c, k;
  memset(&res, 0, sizeof res);
  for (c = 0; c < mapa_n; c++)
    for (k = 0; k < KM_CATS; k++) res.cat_kb[k] += mapa_kb[c * KM_CATS + k];
  for (k = 0; k < KM_CATS; k++)
    if (k != KM_RESERV && k != KM_DONO) res.ram_kb += res.cat_kb[k];
  res.livre_kb = res.cat_kb[KM_LIVRE];
  res.kernel_kb = res.cat_kb[KM_KERNEL] + res.cat_kb[KM_BUFFERS];
  res.progs_kb = res.cat_kb[KM_EXE] + res.cat_kb[KM_DLL] + res.cat_kb[KM_DADOS];
  for (c = 0; c < n_procs; c++) {
    if (procs[c].k.kind == KP_EXE) res.n_exe++;
    else if (procs[c].k.kind == KP_DLL) res.n_dll++;
    else if (procs[c].k.kind == KP_SVC && procs[c].k.state == 'A') res.n_svc++;
  }
}

/* ---- atividade dos programas ----
 * O k_ps marca como 'R' so o programa que pede a lista (o proprio TOP) e
 * como 'E' todo o resto, inclusive todo EXE do Windows: a coluna nao dizia
 * nada. O escalonador (k_sched_ctl op 6, o mesmo do TASKMGR) conta as
 * threads e a CPU gasta de cada pid, por amostragem no tique. A diferenca
 * entre duas leituras e o uso agora; sem diferenca, o programa esta ocioso.
 * O tempo ocioso so conta enquanto o TOP esta aberto. */
#define ATIV_MAX 512
typedef int (*sched_fn)(int, unsigned, unsigned, void*, int);
static sched_fn k_sched;
static int sched_procurado;
static struct k_sched_pid kp[ATIV_MAX];
struct ativ_hist {
  unsigned pid, cpu_ms, mudou;
  int desde_inicio;   /* ainda nao gastou CPU desde que o TOP o viu */
};
static struct ativ_hist hist[ATIV_MAX], hist_novo[ATIV_MAX];
static int n_hist;
static unsigned ant_ms;

static void atividade_le(void) {
  unsigned agora = k_ms(), dt = agora - ant_ms;
  int nk = 0, n_novo = 0, i, j, h;
  if (!sched_procurado) {
    k_sched = (sched_fn)k_dl_sym(0, "k_sched_ctl", 0);
    sched_procurado = 1;
  }
  if (k_sched) nk = k_sched(6, 0, 0, kp, ATIV_MAX);
  if (nk < 0) nk = 0;
  for (i = 0; i < n_procs; i++) {
    struct proc* p = &procs[i];
    p->tem_cpu = p->medido = 0;
    p->threads = p->cpu_ms = p->cpu_pm = p->ocioso_ms = 0;
    p->ocioso_desde_inicio = 0;
    if (p->k.kind != KP_EXE || !p->k.pid) continue;
    for (j = 0; j < nk; j++)
      if (kp[j].pid == p->k.pid) break;
    if (j == nk) continue;
    p->tem_cpu = 1;
    p->threads = kp[j].threads;
    p->cpu_ms = kp[j].thr_ms + kp[j].world_ms;
    for (h = 0; h < n_hist; h++)
      if (hist[h].pid == p->k.pid) break;
    /* duas leituras no mesmo ms: fica a historia de antes, sem medir */
    if (h < n_hist && !dt && p->cpu_ms >= hist[h].cpu_ms) {
      if (n_novo < ATIV_MAX) hist_novo[n_novo++] = hist[h];
      continue;
    }
    /* pid novo, ou reaproveitado por outro programa (a CPU voltou) */
    if (h == n_hist || !ant_ms || p->cpu_ms < hist[h].cpu_ms) {
      if (n_novo < ATIV_MAX) {
        hist_novo[n_novo].pid = p->k.pid;
        hist_novo[n_novo].cpu_ms = p->cpu_ms;
        hist_novo[n_novo].mudou = agora;
        hist_novo[n_novo].desde_inicio = 1;
        n_novo++;
      }
      continue;
    }
    {
      unsigned d = p->cpu_ms - hist[h].cpu_ms;
      struct ativ_hist* e = n_novo < ATIV_MAX ? &hist_novo[n_novo++] : 0;
      p->medido = 1;
      p->cpu_pm = (unsigned)((unsigned long long)d * 1000u / dt);
      if (d && !p->cpu_pm) p->cpu_pm = 1; /* gastou um pouco: nao e ocioso */
      if (e) {
        e->pid = p->k.pid;
        e->cpu_ms = p->cpu_ms;
        e->mudou = d ? agora : hist[h].mudou;
        e->desde_inicio = d ? 0 : hist[h].desde_inicio;
        p->ocioso_ms = agora - e->mudou;
        p->ocioso_desde_inicio = e->desde_inicio;
      }
    }
  }
  memcpy(hist, hist_novo, (size_t)n_novo * sizeof(hist[0]));
  n_hist = n_novo;
  ant_ms = agora;
}

void dados_le(void) {
  /* Sem limite: se o k_ps encheu o buffer, dobra e le de novo. */
  static struct k_proc* lidos;
  int i, n;
  if (!procs_cap) procs_cap = 128;
  for (;;) {
    if (!lidos) {
      lidos = (struct k_proc*)malloc((size_t)procs_cap * sizeof(*lidos));
      procs = (struct proc*)realloc(procs, (size_t)procs_cap * sizeof(*procs));
      if (!lidos || !procs) {
        n_procs = 0;
        return;
      }
    }
    n = k_ps(lidos, procs_cap);
    if (n < procs_cap || procs_cap >= 65536) break;
    free(lidos);
    lidos = 0;
    procs_cap *= 2;
  }
  n_procs = n < 0 ? 0 : n;
  for (i = 0; i < n_procs; i++) {
    procs[i].k = lidos[i];
    procs[i].total_kb = lidos[i].image_kb + lidos[i].data_kb;
  }
  atividade_le();
  /* O resumo sai do mapa: ele cobre a RAM toda, nao so o que tem dono. */
  mapa_le(1024, 0);
  resume();
  dados_ordena();
}

static int compara(const struct proc* a, const struct proc* b) {
  int d;
  switch (ordem) {
  case ORD_NOME:
    return strcmp(a->k.name, b->k.name);
  case ORD_PID:
    if (a->k.pid != b->k.pid) return a->k.pid < b->k.pid ? -1 : 1;
    return strcmp(a->k.name, b->k.name);
  case ORD_CPU:
    /* EXEs medidos primeiro: mais CPU em cima; ociosos no fim, o mais
     * antigo por ultimo (os candidatos a encerrar ficam juntos) */
    if (a->medido != b->medido) return a->medido ? -1 : 1;
    if (a->medido) {
      if (a->cpu_pm != b->cpu_pm) return a->cpu_pm > b->cpu_pm ? -1 : 1;
      if (a->ocioso_ms != b->ocioso_ms) return a->ocioso_ms < b->ocioso_ms ? -1 : 1;
    }
    if (a->total_kb != b->total_kb) return a->total_kb > b->total_kb ? -1 : 1;
    return strcmp(a->k.name, b->k.name);
  case ORD_TIPO:
    d = (int)a->k.kind - (int)b->k.kind;
    if (d) return d;
    /* no mesmo tipo, maior primeiro */
  default:
    if (a->total_kb != b->total_kb) return a->total_kb > b->total_kb ? -1 : 1;
    return strcmp(a->k.name, b->k.name);
  }
}

/* Insercao: a lista e curta. */
void dados_ordena(void) {
  int i, j;
  for (i = 1; i < n_procs; i++) {
    struct proc t = procs[i];
    for (j = i; j > 0 && compara(&t, &procs[j - 1]) < 0; j--) procs[j] = procs[j - 1];
    procs[j] = t;
  }
}

const char* nome_tipo(unsigned kind) {
  switch (kind) {
  case KP_EXE: return "EXE";
  case KP_DLL: return "DLL";
  case KP_SYS: return "sistema";
  case KP_SVC: return "servico";
  }
  return "?";
}

const char* nome_estado(unsigned state) {
  switch (state) {
  case 'R': return "rodando";
  case 'E': return "espera";
  case 'S': return "residente";
  case 'A': return "ativo";
  case 'P': return "parado";
  }
  return "?";
}

void fmt_tempo(char* out, unsigned ms) {
  unsigned s = ms / 1000u;
  if (s < 60) sprintf(out, "%u s", s);
  else if (s < 3600) sprintf(out, "%u min", s / 60);
  else sprintf(out, "%u h", s / 3600);
}

void fmt_atividade(char* out, const struct proc* p) {
  unsigned s = p->ocioso_ms / 1000u;
  if (p->k.kind != KP_EXE) {
    strcpy(out, nome_estado(p->k.state));
  } else if (!p->tem_cpu) {
    /* sem entrada no escalonador: so o 'R' do k_ps quer dizer algo */
    strcpy(out, p->k.state == 'R' ? "rodando" : "-");
  } else if (!p->medido) {
    strcpy(out, "medindo");
  } else if (p->cpu_pm >= 10) {
    sprintf(out, "CPU %u%%", p->cpu_pm / 10);
  } else if (p->cpu_pm) {
    strcpy(out, "CPU <1%");
  } else if (s < 10) {
    strcpy(out, "ocioso");
  } else if (s < 60) {
    sprintf(out, "ocioso %us", s);
  } else if (s < 3600) {
    sprintf(out, "ocioso %um", s / 60);
  } else {
    sprintf(out, "ocioso %uh", s / 3600);
  }
}

const char* nome_ordem(int o) {
  static const char* nomes[N_ORDENS] = { "memoria", "nome", "pid", "tipo", "atividade" };
  return o >= 0 && o < N_ORDENS ? nomes[o] : "?";
}

/* Uma casa decimal com virgula, so quando o numero e pequeno. */
static void fmt_un(char* out, unsigned v, unsigned un, const char* nome) {
  unsigned i = v / un, d = (v % un) * 10 / un;
  if (i < 10 && d) sprintf(out, "%u,%u %s", i, d, nome);
  else sprintf(out, "%u %s", i, nome);
}

void fmt_kb(char* out, unsigned kb) {
  if (kb < 1024) sprintf(out, "%u KB", kb);
  else if (kb < 1024u * 1024u) fmt_un(out, kb, 1024, "MB");
  else fmt_un(out, kb, 1024u * 1024u, "GB");
}

unsigned permil(unsigned kb, unsigned total) {
  if (!total) return 0;
  return (unsigned)((unsigned long long)kb * 1000u / total);
}
