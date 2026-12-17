/* kthread.c - escalonador SMP: filas por CPU, threads de programas, futex,
 * balanceamento e o lock grande do kernel (BKL). Ver kthread.h.
 *
 * Regras de lock (sempre com IRQs desligadas enquanto se segura um spinlock):
 *   fx_lock (futex)  ->  rq lock de uma CPU
 *   dois rq locks: em ordem de indice (move_one)
 * O BKL e outra coisa: e pego com IRQs ligadas, gira (cedendo a CPU a outras
 * threads se houver) e nunca e segurado por quem dorme.
 *
 * Troca de contexto: ctx_switch (modrun.asm) salva rbx/rbp/r12-r15 na pilha
 * da tarefa; o resto do estado (FPU/SSE/AVX por xsave, base do FS) e salvo
 * aqui. A preempcao acontece dentro do handler do timer: o frame da
 * interrupcao fica na pilha da thread e o iretq sai quando ela volta.
 * on_cpu impede que outra CPU retome uma tarefa antes de a CPU dela terminar
 * de salvar o rsp (finish_switch zera o on_cpu da anterior).
 */
#include <stdint.h>
#include "kthread.h"
#include "vmem.h"
#include "smp.h"
#include "serial.h"
#include "mm.h"
#include "module.h"
#include "irq.h"
#include "sched.h"
#include "vt.h"
#include "vspace.h"
int fs_held_by_me(void); /* kexports.c */

void con_break_poll(void);
void mod_exit(int code);

enum { T_FREE = 0, T_RUNNING, T_READY, T_BLOCKED, T_DEAD };
enum { K_WORLD = 1, K_IDLE, K_THREAD };

#define SLICE_MS     8      /* fatia de uma thread antes do round-robin */
#define BAL_MS       50     /* balanceamento periodico (puxar) */
#define LEND_MS      10     /* o mundo empresta a CPU no maximo isto por vez */
#define PIT_STALL_MS 20u    /* irq_ticks parado: as APs vencem os prazos (pit_watch) */
#define XS_MAX       4096
#define STACK_DEF    (256u * 1024u)
#define STACK_MIN    (16u * 1024u)

#define E_AGAIN     -11
#define E_TIMEDOUT  -110
#define E_SRCH      -3
#define E_INVAL     -22
#define E_NOMEM     -12
#define E_DEADLK    -35

struct spin { volatile int v; };

struct task {
  uint64_t rsp;
  uint8_t* xs;              /* area do xsave/fxsave (alinhada a 64); 0 = idle */
  uint8_t* xs_raw;          /* bloco do kmalloc de xs (so threads de programa) */
  uint64_t fs;
  volatile int state;
  volatile int on_cpu;
  volatile int cpu;
  volatile int migrate_to;  /* >= 0: vai para essa CPU ao sair desta */
  volatile kt_mask_t mask;  /* afinidade */
  int bkl_depth;
  int kind;
  int tid;
  uint64_t last_exp;        /* ultimo k_* chamado pelo thunk (if_guard) */
  uint32_t pid;
  char drive;
  struct task* qnext;
  volatile int* fw_addr;
  struct task* fw_next;
  uint32_t fw_deadline;     /* irq_ticks; 0 = sem limite */
  volatile int fw_woken;
  volatile int fw_listed;
  volatile int killed;
  volatile int exited;      /* palavra do join */
  int exit_code;
  int detached;
  uint8_t* stack;
  int (*fn)(void*);
  void* arg;
  uint32_t slice_ms;
  struct mod_tsave msave;
  uint64_t teb;             /* TEB do Windows (WINE.DLL); 0 = nao e thread Windows */
  int rt;                   /* tempo real (a RIT): fila na frente, CPU propria */
  uint64_t irq_rip;         /* RIP do tique que a tirou da CPU (troca.c); 0 = nenhum */
  uint32_t vm_pid;          /* espaco de enderecos que ela ve (vspace.c); 0 = o global */
  volatile int bkl_spin;    /* girando no bkl_take: o tique conta como espera do BKL */
  int io_nokill;            /* > 0: no meio de I/O de disco sem o BKL (kt_bkl_out_io);
                             * nao morre ao retomar o BKL (FAT pela metade) */
};

/* self e curr nos offsets 0 e 0x18: lidos com um mov %gs:N (atomico frente a
 * preempcao, como o "current" do Linux).
 *
 * Thread do Windows (task.teb != 0, WINE.DLL): o codigo dela le o TEB direto
 * pelo gs (gs:8 StackBase, gs:0x10 StackLimit, gs:0x30, gs:0x58, e o Go ate
 * gs:0x1480+n), entao enquanto ela roda a base do GS e o TEB, tambem dentro
 * do kernel. Para o kernel continuar achando a CPU e a tarefa, TEB+0
 * (ExceptionList, sem uso em x64) recebe a struct cpu e TEB+0x18
 * (SubSystemTib, sem uso em x64) a task a cada troca (gs_load). TEB+8 e +0x10
 * ficam com os limites da pilha (o V8 confere o rsp contra o StackBase).
 * Sem thread Windows nada disso roda: o GS fica sempre na struct cpu. */
struct cpu {
  struct cpu* self;
  uint64_t unused8;         /* no TEB: StackBase */
  uint64_t gs_now;          /* base do GS carregada nesta CPU */
  struct task* volatile curr; /* offset 0x18 */
  int index;
  volatile int online;
  struct spin lock;
  struct task* idle;
  struct task* qhead;
  struct task* qtail;
  volatile int nr;
  volatile int need_resched;
  struct task* last;
  volatile uint32_t busy_ms, idle_ms;
  uint32_t bal_ms;
  volatile uint32_t tlb_ack;
  uint32_t switches;
  /* AP: irq_ticks visto no ultimo tique e ha quantos ms ele nao anda (a CPU0
   * sem IRQ0). Ver pit_watch: os prazos dos futex vencem mesmo assim. */
  uint64_t pit_last;
  volatile uint32_t pit_still;
  /* Para onde foi o tempo desta CPU (ks_tick, TASKMGR): KC_* abaixo */
  volatile uint32_t cat_ms[5];
};
/* KC_PROG programas (threads e a thread principal no mundo), KC_WIN o laco
 * do WIN sem programa na vez (desenho, vidro, kernel na CPU0), KC_BKL girando
 * a espera do BKL (de qualquer um), KC_KTHR threads do kernel, KC_IDLE parada */
enum { KC_PROG, KC_WIN, KC_BKL, KC_KTHR, KC_IDLE, KC_N };

static struct cpu cpus[KT_CPU_MAX];
static volatile kt_mask_t online_mask = 1;
static volatile int n_online = 1;
/* 1 + o maior indice de CPU online: os lacos quentes (pick_cpu, find_idle)
 * nao passam pelas vagas de cpus[] que esta maquina nao tem. */
static volatile int cpu_hi = 1;
/* Limite termico (kt_set_cpu_cap): CPUs de indice >= cpu_cap ficam
 * "estacionadas" em hlt, sem threads. A CPU0 (o mundo) nunca para. */
static volatile int cpu_cap = KT_CPU_MAX;
static inline int parked(const struct cpu* c) { return c->index != 0 && c->index >= cpu_cap; }
/* CPUs reservadas a tarefas de tempo real (a RIT, video/visual.c): as
 * outras threads saem delas, para que a RIT nunca espere uma thread que
 * esta no kernel com o BKL (que nao e preemptavel). */
static volatile kt_mask_t rt_mask;
/* Boost do primeiro plano (como o do Windows): threads do programa que
 * acabou de receber entrada passam na frente por boost_until. */
static volatile uint32_t boost_pid, boost_until;
static volatile int world_idle_word;   /* kt_world_idle / kt_world_kick */
static inline int boosted(const struct task* t) {
  return boost_pid && t->pid == boost_pid && (int32_t)(boost_until - (uint32_t)irq_ticks()) > 0;
}
/* Travas globais do WINE.DLL. Uma copia so do WINE.DLL serve todos os
 * processos do Claude, e as travas dele (wlock, map_lock, spawn_lock...) sao
 * palavras na memoria do DLL. O fim de um processo (kt_release_pid) matava
 * as threads dele em qualquer ponto: uma que estivesse com uma dessas travas
 * a deixava presa, e os outros processos paravam nela para sempre (26/11/2026:
 * o Claude na tela de carregamento logo depois de um renderer sair, todas as
 * threads esperando; acontecia em ~metade das aberturas). O WINE.DLL soma 1
 * neste int do TEB antes de pegar uma trava global e tira 1 depois de soltar
 * (wine/dll/wine_int.h, TEB_NOKILL). Com ele > 0 a thread nao morre nos
 * pontos implicitos (tique, BKL, futex) e morre no primeiro deles depois de
 * soltar. kt_thread_exit e a falha (kt_thread_fault_exit) matam do mesmo jeito. */
#define KT_TEB_NOKILL 0x1900
/* TEB estragado: em 30/11/2026 (build 287+) uma thread do WINE que acordava
 * de um futex com killed=1 achou t->teb = 4C00000B72850FC0 (nao canonico) e
 * o #GP na leitura do NOKILL derrubou o SODOS inteiro (CRASH.LOG). Quem ja
 * vai morrer, morre: o kt_die nao carrega mais o GS dela. Fica no serial. */
static int teb_bad(const struct task* t) {
  static int told;
  uint64_t v = t->teb;
  if (v >= 0x1000u && (uint64_t)((int64_t)(v << 16) >> 16) == v && v < (1ull << 47)) return 0;
  if (told++ < 8) {
    serial_puts("[kt] TEB estragado: pid ");
    serial_hex32(t->pid);
    serial_puts(" task ");
    serial_hex32((uint32_t)((uint64_t)(uintptr_t)t >> 32));
    serial_hex32((uint32_t)(uintptr_t)t);
    serial_puts(" teb ");
    serial_hex32((uint32_t)(v >> 32));
    serial_hex32((uint32_t)v);
    serial_puts("\n");
  }
  return 1;
}
static inline int may_die(const struct task* t) {
  if (t->io_nokill > 0) return 0;
  return !t->teb || teb_bad(t) || *(volatile const int*)(uintptr_t)(t->teb + KT_TEB_NOKILL) <= 0;
}
static inline int must_die(const struct task* t) { return t->killed && may_die(t); }
static struct cpu* pick_cpu(kt_mask_t mask);
static struct task world;
static struct task idle_t[KT_CPU_MAX];
static struct task kts[KT_MAX];
/* ---------- gerente de processos (k_sched_ctl, TASKMGR.EXE) ----------
 * Afinidade e prioridade por programa (pid), preferencia e reserva por CPU,
 * e o tempo de CPU de cada programa. Fica numa tabela a parte, com guardas
 * nas pontas, e nao em struct task / struct cpu: a troca a quente (troca.c)
 * nao aceita campo novo em struct que ja esta viva.
 *   prio: -2 minima, -1 baixa, 0 normal, 1 alta, 2 maxima. Muda a ordem na
 *     fila da CPU (a maior primeiro; 1 volta em 8 e da cabeca da fila, para
 *     ninguem ficar sem CPU) e a fatia: 2, 4, 8, 16 ou 32 ms.
 *   mask: CPUs em que as threads do programa rodam (0 = todas). Vale tambem
 *     para as threads que ele criar depois.
 *   cpu_pref: 1 = preferida (recebe primeiro as threads novas e as que
 *     acordam), -1 = evitada (so quando as outras estao ocupadas).
 *   cpu_owner: pid dono da CPU; as threads dos outros programas saem dela.
 * A thread principal de cada programa roda no mundo (CPU0, cooperativa no
 * WIN): afinidade e prioridade so alcancam as threads criadas por
 * k_thread_create (e as do Windows, pelo WINE.DLL). */
#define KS_PIDS 128
struct ks_pid {
  uint32_t used, pid;
  kt_mask_t mask;
  int prio;
  volatile uint32_t thr_ms;    /* CPU gasta pelas threads */
  volatile uint32_t world_ms;  /* CPU gasta no mundo (thread principal) */
  volatile uint32_t bkl_wait_ms;   /* girando a espera do BKL (fora de thr/world) */
  volatile uint32_t bkl_blame_ms;  /* CPU dos outros girando enquanto ele tinha o BKL */
};
/* O laco do WIN (mundo sem programa na vez) nao tem entrada de pid. */
static volatile uint32_t ks_win_ms, ks_win_wait_ms, ks_win_blame_ms;
static struct {
  uint32_t g0;
  struct spin lock;            /* entradas novas na tabela de pids */
  volatile int active;         /* ha prioridade diferente de 0 */
  struct ks_pid pid[KS_PIDS];
  kt_mask_t want[KT_MAX];      /* afinidade pedida na criacao / k_thread_affinity */
  uint32_t run[KT_MAX];        /* ms de CPU da thread */
  short slot[KT_MAX];          /* indice + 1 em pid[]; 0 = nenhum */
  signed char prio[KT_MAX];
  signed char cpu_pref[KT_CPU_MAX];
  uint32_t cpu_owner[KT_CPU_MAX];
  uint32_t picks[KT_CPU_MAX];
  uint32_t g1;
} ks = { .g0 = 0x4B534730u, .g1 = 0x4B534731u };
static inline int t_prio(const struct task* t) {
  return t->kind == K_THREAD ? ks.prio[t - kts] : 0;
}
static uint8_t world_xs[XS_MAX] __attribute__((aligned(64)));
static uint8_t idle0_stack[16384] __attribute__((aligned(16)));
static struct spin fx_lock;
static struct task* fx_head;
static volatile int bkl_lock;
static volatile int bkl_waiters;   /* threads girando no BKL */
static struct task* volatile bkl_owner;
static int kt_up;
static volatile int stopping;
static volatile int stop_cpu = -1;
static int next_tid = 1;
static int kt_create_kernel;  /* kt_thread_create_rt: a thread e do kernel, nao do programa */
static volatile uint32_t tlb_gen;
static int xs_mode;               /* 0 = fxsave, 1 = xsave */
static uint32_t xs_lo, xs_hi, xs_size = 512;
static int fsgs;
/* Contadores para o comando smp (diagnostico). */
static volatile uint32_t st_bkl_spin, st_lend, st_fx_wait, st_fx_timeout, st_world_bkl_ms;

/* ---------- primitivas ---------- */
static inline void cpu_pause(void) { __asm__ volatile ("pause" ::: "memory"); }
static inline struct cpu* this_cpu(void);
static inline int stop_here(void);
static inline uint64_t irq_save(void) {
  uint64_t f;
  __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory");
  return f;
}
static inline void irq_restore(uint64_t f) {
  if (f & 0x200u) __asm__ volatile ("sti" ::: "memory");
}
static inline void spin_lock(struct spin* l) {
  while (__atomic_exchange_n(&l->v, 1, __ATOMIC_ACQUIRE))
    while (l->v) cpu_pause();
}
static inline void spin_unlock(struct spin* l) { __atomic_store_n(&l->v, 0, __ATOMIC_RELEASE); }

static inline struct cpu* this_cpu(void) {
  struct cpu* c;
  if (!kt_up) return &cpus[0];
  __asm__ volatile ("mov %%gs:0, %0" : "=r"(c));
  return c;
}
static inline struct task* cur(void) {
  struct task* t;
  if (!kt_up) return &world;
  __asm__ volatile ("mov %%gs:0x18, %0" : "=r"(t));
  return t;
}

/* Excecao fatal em outra CPU: esta para (a que trata a falha continua). */
static inline int stop_here(void) { return stopping && this_cpu()->index != stop_cpu; }

static void gs_write(uint64_t v);
/* Base do GS da tarefa t nesta CPU (interrupcoes desligadas). */
static inline void gs_load(struct cpu* c, struct task* t) {
  uint64_t v = (uint64_t)(uintptr_t)c;
  if (t->teb) {
    uint64_t* tb = (uint64_t*)(uintptr_t)t->teb;
    tb[0] = (uint64_t)(uintptr_t)c;
    tb[3] = (uint64_t)(uintptr_t)t; /* TEB+0x18 */
    v = t->teb;
  }
  if (c->gs_now != v) {
    c->gs_now = v;
    gs_write(v);
  }
}

static uint64_t fs_read(void) {
  uint32_t lo, hi;
  if (fsgs) {
    uint64_t v;
    __asm__ volatile ("rdfsbase %0" : "=r"(v));
    return v;
  }
  __asm__ volatile ("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000100));
  return ((uint64_t)hi << 32) | lo;
}
static void fs_write(uint64_t v) {
  if (fsgs) {
    __asm__ volatile ("wrfsbase %0" :: "r"(v) : "memory");
    return;
  }
  __asm__ volatile ("wrmsr" :: "c"(0xC0000100), "a"((uint32_t)v), "d"((uint32_t)(v >> 32)));
}

static void fpu_save(struct task* t) {
  if (!t->xs) return;
  if (xs_mode) __asm__ volatile ("xsave64 (%0)" :: "r"(t->xs), "a"(xs_lo), "d"(xs_hi) : "memory");
  else __asm__ volatile ("fxsave64 (%0)" :: "r"(t->xs) : "memory");
}
static void fpu_restore(struct task* t) {
  if (!t->xs) return;
  if (xs_mode) __asm__ volatile ("xrstor64 (%0)" :: "r"(t->xs), "a"(xs_lo), "d"(xs_hi) : "memory");
  else __asm__ volatile ("fxrstor64 (%0)" :: "r"(t->xs) : "memory");
}
/* Estado inicial: x87 com FCW 0x37F, MXCSR 0x1F80, XSTATE_BV 0 (o resto
 * volta ao estado de reset no xrstor). */
static void fpu_init_area(uint8_t* xs) {
  uint32_t i;
  for (i = 0; i < xs_size; i++) xs[i] = 0;
  *(uint16_t*)xs = 0x037F;
  *(uint32_t*)(xs + 24) = 0x1F80;
  *(uint32_t*)(xs + 28) = 0xFFFF;   /* MXCSR_MASK (ignorado no restore) */
}

static void xs_probe(void) {
  uint64_t cr4;
  uint32_t a, b, c, d;
  __asm__ volatile ("mov %%cr4, %0" : "=r"(cr4));
  fsgs = (cr4 >> 16) & 1;
  xs_mode = 0;
  xs_size = 512;
  if (!(cr4 & (1u << 18))) return;              /* OSXSAVE */
  __asm__ volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0xD), "c"(0));
  if (b < 576 || b > XS_MAX) return;
  __asm__ volatile ("xgetbv" : "=a"(xs_lo), "=d"(xs_hi) : "c"(0));
  xs_mode = 1;
  xs_size = b;
}

static void put_dec(uint32_t v) {
  char b[12];
  int i = 0;
  if (!v) {
    serial_putc('0');
    return;
  }
  while (v && i < 11) {
    b[i++] = (char)('0' + v % 10u);
    v /= 10u;
  }
  while (i > 0) serial_putc(b[--i]);
}

/* ---------- fila por CPU (com o lock dela) ---------- */
static void rq_push(struct cpu* c, struct task* t) {
  t->qnext = 0;
  if (c->qtail) c->qtail->qnext = t;
  else c->qhead = t;
  c->qtail = t;
  c->nr++;
  t->cpu = c->index;
}

static void rq_remove(struct cpu* c, struct task* t) {
  struct task* p = 0;
  struct task* q = c->qhead;
  while (q && q != t) {
    p = q;
    q = q->qnext;
  }
  if (!q) return;
  if (p) p->qnext = t->qnext;
  else c->qhead = t->qnext;
  if (c->qtail == t) c->qtail = p;
  t->qnext = 0;
  c->nr--;
}

/* O mundo (shell/WIN) primeiro: e quem atende teclado, mouse e tela. Depois
 * a tempo real (RIT) e as threads do programa com boost de primeiro plano. */
static struct task* rq_pick(struct cpu* c) {
  struct task* t;
  for (t = c->qhead; t; t = t->qnext)
    if (t->kind == K_WORLD) break;
  if (!t)
    for (t = c->qhead; t; t = t->qnext)
      if (t->rt) break;
  if (!t && boost_pid)
    for (t = c->qhead; t; t = t->qnext)
      if (boosted(t)) break;
  /* prioridade do gerente de processos: a maior da fila; 1 volta em 8 fica
   * com a cabeca, para as de prioridade baixa nao pararem de vez */
  if (!t && ks.active && (++ks.picks[c->index] & 7u) != 0 && c->qhead) {
    struct task* q;
    int bp;
    t = c->qhead;
    bp = t_prio(t);
    for (q = t->qnext; q; q = q->qnext)
      if (t_prio(q) > bp) {
        t = q;
        bp = t_prio(q);
      }
  }
  if (!t) t = c->qhead;
  if (t) rq_remove(c, t);
  return t;
}

static int load_of(const struct cpu* c) {
  return c->nr + (c->curr != c->idle ? 1 : 0);
}

static void resched_cpu(struct cpu* c) {
  c->need_resched = 1;
  if (c != this_cpu() && c->online) smp_send_ipi(c->index, 0xF3);
}

/* ---------- troca de contexto ---------- */
static void finish_switch(struct cpu* c) {
  struct task* last = c->last;
  c->last = 0;
  if (!last) return;
  if (last->migrate_to >= 0) {
    struct cpu* d = &cpus[last->migrate_to];
    last->migrate_to = -1;
    __atomic_store_n(&last->on_cpu, 0, __ATOMIC_RELEASE);
    spin_lock(&d->lock);
    rq_push(d, last);
    spin_unlock(&d->lock);
    resched_cpu(d);
  } else {
    __atomic_store_n(&last->on_cpu, 0, __ATOMIC_RELEASE);
  }
}

static int first_cpu(kt_mask_t mask) {
  int i;
  for (i = 0; i < cpu_hi; i++)
    if (((mask & online_mask) >> i) & 1u) return i;
  return 0;
}

/* Pilha salva desmapeada (pilha do Windows solta no vmem com a thread viva
 * na fila): o ctx_switch dava #PF sem pilha e #DF da maquina inteira
 * (CRASH.LOG de 2026-11-27, thread do Chrome). So ela morre, sem rodar.
 * Chamado com c->lock. */
static int stack_ok(struct task* t) {
  if (t->kind != K_THREAD) return 1;
  if (vmem_present(t->rsp) && vmem_present(t->rsp + 63u)) return 1;
  serial_puts("[kt] pilha desmapeada: tid=");
  put_dec((uint32_t)t->tid);
  serial_puts(" pid=");
  put_dec(t->pid);
  serial_puts(" rsp=");
  serial_hex32((uint32_t)(t->rsp >> 32));
  serial_hex32((uint32_t)t->rsp);
  serial_puts(": thread encerrada sem rodar\n");
  t->killed = 1;
  t->state = T_DEAD;
  t->exited = 1;
  return 0;
}

int kt_rsp_in(uint64_t lo, uint64_t hi, uint32_t* pid) {
  uint64_t me;
  int i;
  __asm__ volatile ("mov %%rsp, %0" : "=r"(me));
  if (kt_up && me >= lo && me < hi) {
    *pid = cur()->pid;
    return cur()->tid ? cur()->tid : -1;
  }
  for (i = 0; i < KT_MAX; i++) {
    const struct task* t = &kts[i];
    if (t->state == T_FREE || t->state == T_DEAD || t->kind != K_THREAD || t->on_cpu) continue;
    if (t->rsp >= lo && t->rsp < hi) {
      *pid = t->pid;
      return t->tid ? t->tid : -1;
    }
  }
  return 0;
}

/* on_cpu preso (HANG.LOG de 30/11/2026, build 275): a CPU2 ficou para sempre
 * na espera do kt_schedule, com as IRQs desligadas, pela thread dona do BKL;
 * nenhuma CPU rodava a thread, mas o on_cpu dela ficou 1 (alguma troca nao
 * passou pelo finish_switch). O mundo parava no bkl_take e o WIN congelava.
 * Agora a espera longa vai a serial com o estado da CPU de onde a thread veio.
 * Se nenhuma CPU tem a thread como atual nem como anterior (c->last) por
 * ONCPU_SPIN_FREE voltas, o on_cpu vazou: zera e segue. */
#define ONCPU_SPIN_LOG  (1u << 24)  /* ~0,05-0,5 s de pause */
#define ONCPU_SPIN_FREE (1u << 27)  /* ~0,4-4 s */
static uint32_t oncpu_leaks;
static __attribute__((noinline)) int oncpu_stuck(struct cpu* c, struct task* prev, struct task* next,
                                                 int old_cpu, uint32_t n) {
  int i, held = -1;
  for (i = 0; i < KT_CPU_MAX; i++) {
    if (&cpus[i] == c || !cpus[i].online) continue;
    if (cpus[i].curr == next || cpus[i].last == next) held = i;
  }
  serial_puts("[kt] on_cpu preso: cpu");
  put_dec((uint32_t)c->index);
  serial_puts(" quer tid=");
  put_dec((uint32_t)next->tid);
  serial_puts(" pid=");
  put_dec(next->pid);
  serial_puts(" bkl=");
  put_dec((uint32_t)next->bkl_depth);
  serial_puts(" veio da cpu");
  put_dec((uint32_t)old_cpu);
  if (old_cpu >= 0 && old_cpu < KT_CPU_MAX) {
    struct cpu* o = &cpus[old_cpu];
    serial_puts(" (atual tid=");
    put_dec(o->curr ? (uint32_t)o->curr->tid : 0u);
    serial_puts(" anterior tid=");
    put_dec(o->last ? (uint32_t)o->last->tid : 0u);
    serial_puts(")");
  }
  serial_puts(" saindo tid=");
  put_dec((uint32_t)prev->tid);
  serial_puts(" migrate_to=");
  put_dec((uint32_t)(next->migrate_to + 1));
  serial_puts(" state=");
  put_dec((uint32_t)next->state);
  if (held < 0) serial_puts(" nenhuma CPU com ela");
  else {
    serial_puts(" ainda na cpu");
    put_dec((uint32_t)held);
  }
  serial_puts(" voltas=");
  put_dec(n);
  serial_puts("\n");
  if (held < 0 && n >= ONCPU_SPIN_FREE) {
    oncpu_leaks++;
    serial_puts("[kt] on_cpu vazou (nenhuma CPU tem a thread): zerado, vazamentos=");
    put_dec(oncpu_leaks);
    serial_puts("\n");
    __atomic_store_n(&next->on_cpu, 0, __ATOMIC_RELEASE);
    return 1;
  }
  return 0;
}

static void kt_schedule(void) {
  uint64_t fl = irq_save();
  struct cpu* c = this_cpu();
  struct task* prev = c->curr;
  struct task* next;

  if (stop_here()) {
    for (;;) __asm__ volatile ("cli; hlt");
  }
  if (parked(c) && prev->kind == K_THREAD && !prev->rt && prev->migrate_to < 0 &&
      (prev->state == T_RUNNING || prev->state == T_READY)) {
    struct cpu* d = pick_cpu(prev->mask);
    if (d != c && !parked(d)) prev->migrate_to = d->index;
  }
  spin_lock(&c->lock);
  c->need_resched = 0;
  if (prev->kind != K_IDLE && prev->migrate_to < 0 &&
      (prev->state == T_RUNNING || prev->state == T_READY)) {
    prev->state = T_READY;
    if (!((prev->mask >> c->index) & 1u)) prev->migrate_to = first_cpu(prev->mask);
    else rq_push(c, prev);
  } else if (prev->migrate_to >= 0 && prev->state == T_RUNNING) {
    prev->state = T_READY;
  }
  do next = rq_pick(c);
  while (next && next != prev && !stack_ok(next));
  if (!next) next = c->idle;
  if (next == prev) {
    prev->state = T_RUNNING;
    prev->slice_ms = 0;
    spin_unlock(&c->lock);
    irq_restore(fl);
    return;
  }
  int old_cpu = next->cpu;
  next->state = T_RUNNING;
  next->cpu = c->index;
  next->slice_ms = 0;
  c->curr = next;
  c->switches++;
  spin_unlock(&c->lock);

  fpu_save(prev);
  prev->fs = fs_read();
  {
    uint32_t n = 0;
    while (__atomic_load_n(&next->on_cpu, __ATOMIC_ACQUIRE)) {
      cpu_pause();
      if (++n >= ONCPU_SPIN_LOG && (n & (ONCPU_SPIN_LOG - 1)) == 0 &&
          oncpu_stuck(c, prev, next, old_cpu, n))
        break;
    }
  }
  next->on_cpu = 1;
  c->last = prev;
  /* EXE de base fixa: o CR3 do espaco que a proxima ve (pilhas do kernel
   * ficam na identidade, iguais em todos os espacos) */
  vs_switch(c->index, next->kind == K_IDLE ? 0 : next->vm_pid);
  ctx_switch(&prev->rsp, next->rsp);
  /* De volta como prev, talvez noutra CPU. */
  c = this_cpu();
  /* Antes do finish_switch: ele libera a tarefa anterior para outra CPU, e
   * se ela for thread Windows o TEB (o GS daqui ate agora) muda de dono. */
  gs_load(c, prev);
  finish_switch(c);
  fpu_restore(prev);
  if (fs_read() != prev->fs) fs_write(prev->fs);
  irq_restore(fl);
}

/* Pedido de limpeza da TLB pendente para esta CPU (kt_tlb_shootdown)?
 * Atende sem esperar a IPI: quem espera o BKL ou outra limpeza pode estar com
 * as interrupcoes desligadas, e a CPU dona do BKL ficava girando no
 * kt_tlb_shootdown ate o limite (segundos no PC real) a cada VirtualAlloc ou
 * VirtualProtect: a CPU0 (o mundo) presa no bkl_take, teclado e tela parados,
 * o Claude levando 20+ min para abrir no notebook. */
static void kt_tlb_poll(void) {
  struct cpu* c = this_cpu();
  uint32_t g = __atomic_load_n(&tlb_gen, __ATOMIC_ACQUIRE);
  if (c->tlb_ack != g) {
    uint64_t cr3;
    __asm__ volatile ("mov %%cr3, %0; mov %0, %%cr3" : "=r"(cr3) :: "memory");
    c->tlb_ack = g;
  }
}

/* ---------- BKL ---------- */
static void kt_die(struct task* t) __attribute__((noreturn));
static void yield_raw(struct task* t);

/* Threads dormindo a espera do BKL (bkl_sleep). Quem solta acorda uma. */
static volatile int bkl_sleepers;
static volatile uint32_t st_bkl_sleep;
static void bkl_sleep(struct task* t);
#define BKL_SPINS 400   /* voltas girando antes de dormir */

/* O mundo (laco do WIN: mouse, teclado, tela) esperando o BKL. Enquanto vale
 * 1, as threads nao pegam o BKL: quem o tem solta e o mundo entra. Antes ele
 * disputava de igual para igual com as threads das 7 APs (WINE) e perdia:
 * 44% das amostras da CPU0 em bkl_take, mouse e teclado falhando
 * (30/11/2026). */
static volatile int world_bkl_want;

static void bkl_take(struct task* t, int depth) {
  if (depth <= 0) return;
  int waiting = 0;
  int spins = 0;
  if (bkl_owner == t) {
    t->bkl_depth = depth;
    return;
  }
  for (;;) {
    uint64_t fl = irq_save();
    if (!bkl_lock && (t->kind == K_WORLD || !world_bkl_want) &&
        !__atomic_exchange_n(&bkl_lock, 1, __ATOMIC_ACQUIRE)) {
      bkl_owner = t;
      t->bkl_depth = depth;
      t->bkl_spin = 0;
      if (t->kind == K_WORLD) world_bkl_want = 0;
      if (t->kind == K_THREAD) mod_thread_enter(&t->msave, t->pid, t->drive);
      if (waiting) __atomic_sub_fetch(&bkl_waiters, 1, __ATOMIC_RELAXED);
      irq_restore(fl);
      return;
    }
    if (t->kind == K_WORLD) world_bkl_want = 1;
    t->bkl_spin = 1;   /* o tique conta este tempo como espera (ks_tick) */
    irq_restore(fl);
    if (!waiting && t->kind == K_THREAD) {
      waiting = 1;
      __atomic_add_fetch(&bkl_waiters, 1, __ATOMIC_RELAXED);
    }
    if (waiting && must_die(t)) __atomic_sub_fetch(&bkl_waiters, 1, __ATOMIC_RELAXED);
    st_bkl_spin++;
    kt_tlb_poll();
    if (t->kind == K_THREAD) {
      if (must_die(t)) {
        t->bkl_spin = 0;
        kt_die(t);
      }
      /* Girava para sempre (com yield a cada volta se havia outra thread na
       * fila): com o BKL ocupado por uma leitura de disco, todas as CPUs
       * ficavam a 100% no kt_schedule/bkl_take (notebook: 8 nucleos a 100%
       * por minutos ate desligar; VM: ~1,8 bilhao de trocas em 9 min) e
       * quem tinha trabalho de verdade nao recebia CPU. Agora gira um pouco
       * (o BKL costuma ficar preso por microssegundos) e depois dorme ate
       * quem soltar acordar, ou 2 ms. So com as interrupcoes ligadas em quem
       * chamou. */
      if (++spins >= BKL_SPINS && (fl & 0x200u)) {
        t->bkl_spin = 0;   /* dormindo nao gasta CPU */
        bkl_sleep(t);
        spins = BKL_SPINS / 2;
        continue;
      }
    }
    cpu_pause();
  }
}

static int bkl_drop(struct task* t) {
  uint64_t fl;
  int d;
  if (bkl_owner != t) return 0;
  fl = irq_save();
  d = t->bkl_depth;
  if (t->kind == K_THREAD) mod_thread_leave(&t->msave);
  t->bkl_depth = 0;
  bkl_owner = 0;
  __atomic_store_n(&bkl_lock, 0, __ATOMIC_SEQ_CST);
  irq_restore(fl);
  if (__atomic_load_n(&bkl_sleepers, __ATOMIC_SEQ_CST) > 0) kt_futex_wake((volatile int*)&bkl_lock, 1);
  return d;
}

/* Uma thread de programa nunca pode rodar com as interrupcoes desligadas: sem
 * o tique ela nao e preemptada, e se ficar num laco (o Bun do Claude Code
 * gira chamando k_futex_wake) as outras threads da fila daquela CPU param
 * para sempre (VM 2026-11-20: CPU2 com "trocas" congelado, fila=67, IRR com o
 * vetor do timer pendente, RIP no programa com RFLAGS.IF=0; o Claude ficava
 * em "pensando" sem fim e o teclado morria). Confere na entrada e na saida de
 * todo k_*: religa e avisa no serial qual chamada foi, para achar quem deixa
 * o IF desligado. */
static volatile uint32_t st_if_fix;
static void if_guard2(struct task* t, const char* onde, uint64_t alvo, uint64_t quem);
static void if_guard(struct task* t, const char* onde, uint64_t alvo) { if_guard2(t, onde, alvo, 0); }
static void if_guard2(struct task* t, const char* onde, uint64_t alvo, uint64_t quem) {
  static const char hx[] = "0123456789ABCDEF";
  uint64_t f;
  uint32_t n;
  char b[17];
  int i;
  if (t->kind != K_THREAD) return;
  __asm__ volatile ("pushfq; pop %0" : "=r"(f) :: "memory");
  if (f & 0x200u) return;
  __asm__ volatile ("sti" ::: "memory");
  n = __atomic_add_fetch(&st_if_fix, 1u, __ATOMIC_RELAXED);
  if (n > 40u && (n & 0xFFFu)) return;
  for (i = 0; i < 16; i++) b[i] = hx[(alvo >> (60 - 4 * i)) & 15u];
  b[16] = 0;
  serial_puts("[kt] IF desligado numa thread de programa, religado (");
  serial_puts(onde);
  serial_puts(") alvo=");
  serial_puts(b);
  for (i = 0; i < 16; i++) b[i] = hx[(quem >> (60 - 4 * i)) & 15u];
  serial_puts(" chamador=");
  serial_puts(b);
  serial_puts(" pid=");
  put_dec((uint32_t)t->pid);
  serial_puts(" tid=");
  put_dec((uint32_t)t->tid);
  serial_puts(" vezes=");
  put_dec(n);
  serial_puts("\n");
}
void kt_if_check(const char* onde, uint64_t marca) {
  struct task* t = cur();
  if_guard2(t, onde, t->last_exp, marca);
  if (marca && t->kind == K_THREAD) t->last_exp = marca;
}

void kt_bkl_enter(void) {
  struct task* t = cur();
  if (bkl_owner == t) {
    t->bkl_depth++;
    return;
  }
  if (t->kind == K_THREAD) {
    /* chamado pelo bkl_thunk_common: o alvo (r11) e o ultimo push antes do call */
    /* o alvo que aparece e o k_* ANTERIOR desta thread: quem pode ter
     * deixado o IF desligado */
    {
      /* quadro do bkl_thunk_common: [rbp] = rbp do programa, [rbp+8] = retorno */
      const uint64_t* fa = (const uint64_t*)__builtin_frame_address(0);
      const uint64_t* tb = (const uint64_t*)fa[0];
      if_guard2(t, "entrada de k_, anterior", t->last_exp, tb ? tb[1] : 0);
      t->last_exp = tb ? tb[1] : fa[2];
    }
  }
  bkl_take(t, 1);
}

/* Para codigo do kernel que roda numa kthread (thermal.c, prof_saver do
 * cmd_smp.c): pega o BKL sem olhar o quadro do bkl_thunk_common. O
 * kt_bkl_enter le [rbp] e [rbp+8] supondo que veio de um programa; numa
 * funcao do kernel compilada com -O2 o rbp e um registrador qualquer e a
 * leitura dava #PF (CRASH.LOG de 2026-11-21: CR2=0x5A, rbp=0x52). */
void kt_bkl_enter_kernel(void) {
  struct task* t = cur();
  if (bkl_owner == t) {
    t->bkl_depth++;
    return;
  }
  bkl_take(t, 1);
}

uint64_t kt_bkl_leave(void) {
  struct task* t = cur();
  if (bkl_owner != t) return 0;
  if (t->bkl_depth > 1) {
    t->bkl_depth--;
    return 0;
  }
  bkl_drop(t);
  if (t->kind == K_THREAD) {
    if (must_die(t)) kt_die(t);
    if (this_cpu()->need_resched) {
      kt_schedule();
      if (must_die(t)) kt_die(t);
    }
    if_guard(t, "saida de k_", t->last_exp);
  }
  return 0;
}

/* Fim de um k_* chamado por um programa (bkl_thunk_common); ret = para onde
 * ele volta. No mundo, o WIN pode tirar a vez aqui (gui_world_leave). */
void gui_world_leave(uint64_t ret);
void kt_thunk_leave(uint64_t ret) {
  struct task* t = cur();
  if (t == &world && bkl_owner == t && t->bkl_depth == 1) gui_world_leave(ret);
  (void)kt_bkl_leave();
}

int kt_bkl_suspend(void) {
  struct task* t = cur();
  if (t->kind != K_WORLD) return 0;
  return bkl_drop(t);
}

void kt_bkl_resume(int depth) {
  struct task* t = cur();
  if (t->kind != K_WORLD) return;
  if (depth <= 0) {
    bkl_drop(t);
    return;
  }
  if (bkl_owner == t) t->bkl_depth = depth;
  else bkl_take(t, depth);
}

int kt_bkl_depth(void) { return world.bkl_depth; }

/* Ponto ocioso do mundo (laco do WIN, espera de tecla, sched_yield): o
 * codigo do kernel que roda ali segura o BKL o tempo todo. Se ha thread
 * esperando, solta por um instante para ela entrar e pega de novo. */
void kt_bkl_breathe(void) {
  struct task* w = &world;
  int d, i;
  if (!bkl_waiters || cur() != w || bkl_owner != w) return;
  d = bkl_drop(w);
  /* quem espera pode estar dormindo (bkl_sleep): acordar e trocar de tarefa
   * leva mais que as 4000 voltas; espera ate alguem pegar, com limite */
  for (i = 0; i < (bkl_sleepers ? 200000 : 4000) && !bkl_lock && bkl_waiters; i++) cpu_pause();
  bkl_take(w, d);
}

void kt_bkl_set_depth(int depth) {
  if (depth < 1) depth = 1;
  if (bkl_owner == &world) world.bkl_depth = depth;
}

/* HANG.LOG em panico (hang.c): as outras CPUs estao paradas no NMI e o PC
 * vai reiniciar; quem chama passa a ser o dono do BKL, esteja com quem
 * estiver (o dono pode ser justamente quem travou). */
void kt_bkl_steal(void) {
  struct task* t = cur();
  __atomic_store_n(&bkl_lock, 1, __ATOMIC_SEQ_CST);
  bkl_owner = t;
  t->bkl_depth = 1;
  world_bkl_want = 0;
}

int kt_bkl_try_world(void) {
  if (bkl_owner == &world) {
    world.bkl_depth++;
    return 1;
  }
  if (!bkl_lock && !__atomic_exchange_n(&bkl_lock, 1, __ATOMIC_ACQUIRE)) {
    bkl_owner = &world;
    world.bkl_depth = 1;
    return 1;
  }
  return 0;
}

void kt_bkl_drop_world(void) {
  if (bkl_owner != &world) return;
  if (--world.bkl_depth > 0) return;
  world.bkl_depth = 0;
  bkl_owner = 0;
  __atomic_store_n(&bkl_lock, 0, __ATOMIC_RELEASE);
}

/* ---------- consultas ---------- */
int kt_in_thread(void) { return kt_up && cur()->kind == K_THREAD; }
int kt_world_here(void) { return !kt_up || cur() == &world; }
int kt_cpu_index(void) { return this_cpu()->index; }
int kt_stopping(void) { return stop_here(); }
int kt_online_count(void) { return n_online; }

/* Limite termico: so as CPUs 0..n-1 rodam threads (n >= 1). */
void kt_set_cpu_cap(int n) {
  int i;
  if (n < 1) n = 1;
  if (n > KT_CPU_MAX) n = KT_CPU_MAX;
  if (n == cpu_cap) return;
  cpu_cap = n;
  for (i = 1; i < KT_CPU_MAX; i++)       /* as estacionadas saem das threads; */
    if (cpus[i].online) resched_cpu(&cpus[i]);   /* as liberadas puxam trabalho */
}
int kt_cpu_cap(void) { return cpu_cap < n_online ? cpu_cap : n_online; }
uint32_t kt_cur_pid(void) { return cur()->pid; }
/* A tarefa corrente passa a ver a memoria do programa pid (module.c, a cada
 * troca de programa no mundo ou num mod_exec). Sem EXE de base fixa rodando o
 * CR3 nao muda (vspace.c). */
void kt_vm_set(uint32_t pid) {
  uint64_t fl;
  if (!kt_up) return;
  fl = irq_save();
  cur()->vm_pid = pid;
  vs_switch(this_cpu()->index, pid);
  irq_restore(fl);
}
void* kt_cur_task(void) { return kt_up ? (void*)cur() : (void*)1; }   /* nunca 0 */
/* Funcao de entrada da thread do kernel em curso; 0 no mundo e em
 * threads de programa. DSTAT usa para dizer qual servico mexe no disco. */
void* kt_cur_fn(void) {
  struct task* t;
  if (!kt_up) return 0;
  t = cur();
  {
    extern char __bss_start[];
    int troca_bloco(uint64_t a);
    /* so codigo do kernel (texto abaixo do .bss, ou de um kernel trocado a
     * quente); threads de programa nao */
    uintptr_t f = (uintptr_t)t->fn;
    return (t->kind == K_THREAD && f && (f < (uintptr_t)__bss_start || troca_bloco((uint64_t)f))) ? (void*)t->fn : 0;
  }
}

int kt_cpu_idle(int idx) {
  if (idx < 0 || idx >= KT_CPU_MAX) return 1;
  return cpus[idx].curr == cpus[idx].idle;
}

void kt_cpu_times(int idx, uint32_t* busy_ms, uint32_t* idle_ms) {
  if (idx < 0 || idx >= KT_CPU_MAX) return;
  if (busy_ms) *busy_ms = cpus[idx].busy_ms;
  if (idle_ms) *idle_ms = cpus[idx].idle_ms;
}

int kt_cpu_threads(int idx) {
  const struct cpu* c;
  if (idx < 0 || idx >= KT_CPU_MAX) return 0;
  c = &cpus[idx];
  return c->nr + (c->curr && c->curr->kind == K_THREAD ? 1 : 0);
}

void kt_dump(void) {
  int i;
  serial_puts("[kt] bkl_spin=");
  put_dec(st_bkl_spin);
  serial_puts(" bkl_sleep=");
  put_dec(st_bkl_sleep);
  serial_puts(" lend=");
  put_dec(st_lend);
  serial_puts(" fx_wait=");
  put_dec(st_fx_wait);
  serial_puts(" fx_timeout=");
  put_dec(st_fx_timeout);
  serial_puts(" mundo_com_bkl_ms=");
  put_dec(st_world_bkl_ms);
  serial_puts("\n");
  for (i = 0; i < KT_CPU_MAX; i++) {
    struct cpu* c = &cpus[i];
    if (!c->online) continue;
    serial_puts("[kt] cpu");
    put_dec((uint32_t)i);
    serial_puts(" trocas=");
    put_dec(c->switches);
    serial_puts(" fila=");
    put_dec((uint32_t)c->nr);
    serial_puts(c->curr == &world ? " (mundo)" : (c->curr == c->idle ? " (ociosa)" : " (thread)"));
    serial_puts("\n");
  }
}

/* ---------- HANG.LOG (hang.c) ----------
 * Retrato do escalonador para o Ctrl+Alt+Del com o sistema parado. Le tudo
 * sem pegar trava nenhuma (quem segura uma pode ser justamente quem travou):
 * os numeros podem estar no meio de uma mudanca, mas nunca prendem. */
kt_mask_t kt_online_mask(void) { return online_mask; }

struct hb { char* p; int n, max; };
static void hb_c(struct hb* b, char c) { if (b->n < b->max - 1) b->p[b->n++] = c; }
static void hb_s(struct hb* b, const char* s) { while (s && *s) hb_c(b, *s++); }
static void hb_u(struct hb* b, uint64_t v) {
  char t[21];
  int i = 0;
  do t[i++] = (char)('0' + v % 10u); while ((v /= 10u) && i < 20);
  while (i) hb_c(b, t[--i]);
}
static void hb_x(struct hb* b, uint64_t v, int digits) {
  static const char hx[] = "0123456789ABCDEF";
  while (digits-- > 0) hb_c(b, hx[(v >> (digits * 4)) & 0xFu]);
}
/* Endereco do kernel como "k+0x..." (addr2line -e kernel_multiboot.elf). */
static void hb_addr(struct hb* b, uint64_t a) {
  extern char __bss_start[];
  if (a >= 0x01000000ull && a < (uint64_t)(uintptr_t)__bss_start) {
    hb_s(b, "k+0x");
    hb_x(b, a - 0x01000000ull, 6);
  } else {
    hb_s(b, "0x");
    hb_x(b, a, 8);
  }
}
static const char* st_name(int s) {
  switch (s) {
    case T_RUNNING: return "rodando";
    case T_READY: return "pronta";
    case T_BLOCKED: return "bloqueada";
    case T_DEAD: return "morta";
    default: return "?";
  }
}
static void hb_task(struct hb* b, const struct task* t) {
  if (!t) { hb_s(b, "ninguem"); return; }
  if (t == &world) { hb_s(b, "o mundo (CPU0: shell/WIN/telas)"); return; }
  if (t->kind == K_IDLE) { hb_s(b, "ociosa"); return; }
  hb_s(b, "thread ");
  hb_u(b, (uint32_t)t->tid);
  hb_s(b, " pid ");
  hb_u(b, t->pid);
  if (t->kind == K_THREAD && t->fn && (uintptr_t)t->fn < 0x100000000ull) {
    hb_s(b, " fn ");
    hb_addr(b, (uint64_t)(uintptr_t)t->fn);
  }
}

/* A ultima espera de futex do mundo, para o HANG.LOG e o GUARDIAN (02/12/26:
 * o WIN parou com o mundo "bloqueado" e nada dizia em que ele esperava).
 * ww_coop conta as voltas que cederam ao WIN; ww_lend, as que so
 * emprestaram a CPU0 (o WIN nao anda nelas). */
static volatile int* ww_addr;
static int ww_val, ww_timeout, ww_in;
static uint32_t ww_t0, ww_coop, ww_lend, ww_ret;
static uint64_t ww_caller;

/* RSP salvo do mundo (0 se ele esta numa CPU agora): o HANG.LOG mostra a pilha. */
uint64_t kt_world_saved_rsp(void) {
  if (world.on_cpu || world.state == T_RUNNING) return 0;
  return world.rsp;
}

/* Dono do BKL agora (HANG.LOG): tid, 0 = o mundo, -1 = livre. */
int kt_bkl_owner_tid(void) {
  struct task* o = bkl_owner;
  if (!o) return -1;
  return o == &world ? 0 : o->tid;
}
/* RSP salvo do dono do BKL: 0 se livre, se e o mundo ou se esta numa CPU (ai
 * a foto do NMI mostra a pilha). */
uint64_t kt_bkl_owner_rsp(void) {
  struct task* o = bkl_owner;
  if (!o || o == &world || o->on_cpu || o->state == T_RUNNING) return 0;
  return o->rsp;
}

/* ---------- [guarda] (ps2in.c): quem segura o BKL ----------
 * O guarda roda fora da CPU0 e sem o BKL: le bkl_owner como estiver (a
 * tarefa fica no kts[], a memoria nao some; um campo pode mudar no meio, e so
 * diagnostico). 16/12/2026: a CPU0 ficou 19 min a 100% esperando o BKL, o /d
 * da VM a 15 s por arquivo, e nada na serial dizia quem o tinha. */
const char* mod_pid_name(uint32_t pid); /* module.c */
static void hb_owner(struct hb* b, const struct task* o) {
  hb_task(b, o);
  if (!o || o->kind == K_IDLE) return;
  hb_s(b, " (");
  hb_s(b, mod_pid_name(o == &world ? world.pid : o->pid));
  hb_s(b, ")");
  if (o == &world) return;
  hb_s(b, " ");
  hb_s(b, st_name(o->state));
  hb_s(b, " cpu ");
  hb_u(b, (uint32_t)o->cpu);
  if (o->last_exp) {
    hb_s(b, " ultimo k_* ");
    hb_addr(b, o->last_exp);
  }
}

/* Uma linha: dono do BKL agora e quem espera. */
int kt_bkl_brief(char* out, int max) {
  struct hb b = { out, 0, max };
  struct task* o = bkl_owner;
  if (max <= 0) return 0;
  hb_s(&b, "BKL ");
  if (!bkl_lock) hb_s(&b, "livre");
  else {
    hb_s(&b, "com ");
    hb_owner(&b, o);
  }
  hb_s(&b, "; girando ");
  hb_u(&b, (uint32_t)bkl_waiters);
  hb_s(&b, ", dormindo ");
  hb_u(&b, (uint32_t)bkl_sleepers);
  hb_s(&b, world_bkl_want ? ", o mundo espera" : ", o mundo nao espera");
  out[b.n] = 0;
  return b.n;
}

/* Amostra (o guarda chama a cada ~50 ms): o mundo esperando o BKL e quem o
 * tem. A cada BW_N amostras, se o mundo esperou em pelo menos 1/4 delas,
 * devolve 1 com a linha em out: quanto esperou e os donos mais vistos. Numa
 * espera longa, as 6 primeiras janelas saem todas e depois 1 em 6 (~1/min). */
#define BW_N 200
#define BW_TOP 4
struct bw_ent { const struct task* t; int tid; uint32_t pid; int cpu; uint64_t exp; int n; };
int kt_bkl_watch(char* out, int max) {
  static struct bw_ent top[BW_TOP];
  static int samples, waits, other, streak;
  int i, r = 0;
  if (world_bkl_want && bkl_lock) {
    struct task* o = bkl_owner;
    int tid = !o ? -1 : o == &world ? 0 : o->tid;
    struct bw_ent* e = 0;
    waits++;
    for (i = 0; i < BW_TOP && !e; i++)
      if (top[i].n && top[i].t == o && top[i].tid == tid) e = &top[i];
    for (i = 0; i < BW_TOP && !e; i++)
      if (!top[i].n) e = &top[i];
    if (e) {
      if (!e->n) {
        e->t = o;
        e->tid = tid;
      }
      e->n++;
      if (o) {
        e->pid = o == &world ? world.pid : o->pid;
        e->cpu = o->cpu;
        e->exp = o->last_exp;
      }
    } else {
      other++;
    }
  }
  if (++samples < BW_N) return 0;
  if (waits * 4 >= samples) {
    streak++;
    if (streak <= 6 || streak % 6 == 0) {
      struct hb b = { out, 0, max };
      int k;
      hb_s(&b, "[guarda] o mundo esperou o BKL em ");
      hb_u(&b, (uint32_t)(waits * 100 / samples));
      hb_s(&b, "% de ");
      hb_u(&b, (uint32_t)(samples / 20));
      hb_s(&b, " s");
      if (streak > 1) {
        hb_s(&b, " (janela ");
        hb_u(&b, (uint32_t)streak);
        hb_s(&b, ")");
      }
      hb_s(&b, "; donos:");
      for (k = 0; k < BW_TOP; k++) {
        int best = -1;
        for (i = 0; i < BW_TOP; i++)
          if (top[i].n && (best < 0 || top[i].n > top[best].n)) best = i;
        if (best < 0) break;
        hb_s(&b, k ? "; " : " ");
        hb_u(&b, (uint32_t)(top[best].n * 100 / waits));
        hb_s(&b, "% ");
        if (top[best].tid == 0) {
          hb_s(&b, "o mundo (");
          hb_s(&b, mod_pid_name(top[best].pid));
          hb_s(&b, ")");
        } else if (top[best].tid < 0) {
          hb_s(&b, "sem dono");
        } else {
          hb_s(&b, "thread ");
          hb_u(&b, (uint32_t)top[best].tid);
          hb_s(&b, " pid ");
          hb_u(&b, top[best].pid);
          hb_s(&b, " (");
          hb_s(&b, mod_pid_name(top[best].pid));
          hb_s(&b, ") cpu ");
          hb_u(&b, (uint32_t)top[best].cpu);
          if (top[best].exp) {
            hb_s(&b, " ultimo k_* ");
            hb_addr(&b, top[best].exp);
          }
        }
        top[best].n = -top[best].n;   /* ja escrito */
      }
      if (other) {
        hb_s(&b, "; outros ");
        hb_u(&b, (uint32_t)(other * 100 / waits));
        hb_s(&b, "%");
      }
      hb_s(&b, "\n");
      out[b.n] = 0;
      r = 1;
    }
  } else {
    streak = 0;
  }
  for (i = 0; i < BW_TOP; i++) top[i].n = 0;
  samples = waits = other = 0;
  return r;
}

int kt_hang_text(char* out, int max) {
  struct hb b = { out, 0, max };
  struct task* o = bkl_owner;
  int i, alive = 0;
  if (max <= 0) return 0;
  hb_s(&b, "BKL: ");
  hb_s(&b, bkl_lock ? "preso" : "livre");
  hb_s(&b, ", dono ");
  hb_task(&b, o);
  if (o) {
    hb_s(&b, ", profundidade ");
    hb_u(&b, (uint32_t)o->bkl_depth);
    hb_s(&b, ", estado ");
    hb_s(&b, st_name(o->state));
    hb_s(&b, " na cpu ");
    hb_u(&b, (uint32_t)o->cpu);
    if (o->last_exp) {
      hb_s(&b, ", ultimo k_* ");
      hb_addr(&b, o->last_exp);
    }
  }
  hb_s(&b, "\r\n     girando ");
  hb_u(&b, (uint32_t)bkl_waiters);
  hb_s(&b, ", dormindo ");
  hb_u(&b, (uint32_t)bkl_sleepers);
  hb_s(&b, ", voltas ");
  hb_u(&b, st_bkl_spin);
  hb_s(&b, ", sonos ");
  hb_u(&b, st_bkl_sleep);
  hb_s(&b, ", ms do mundo com o BKL ");
  hb_u(&b, st_world_bkl_ms);
  hb_s(&b, "\r\nmundo: estado ");
  hb_s(&b, st_name(world.state));
  hb_s(&b, ", cpu ");
  hb_u(&b, (uint32_t)world.cpu);
  hb_s(&b, ", bkl ");
  hb_u(&b, (uint32_t)world.bkl_depth);
  hb_s(&b, ", pid ");
  hb_u(&b, world.pid);
  if (world.last_exp) {
    hb_s(&b, ", ultimo k_* ");
    hb_addr(&b, world.last_exp);
  }
  hb_s(&b, ", agora ");
  hb_u(&b, (uint32_t)irq_ticks());
  if (world.fw_listed) {
    hb_s(&b, "\r\n       dorme no futex 0x");
    hb_x(&b, (uint64_t)(uintptr_t)world.fw_addr, 8);
    if (world.fw_addr == &world_idle_word) hb_s(&b, " (laco do WIN ocioso)");
    else if (world.fw_addr == (volatile int*)&bkl_lock) hb_s(&b, " (o BKL)");
    hb_s(&b, " ate ");
    hb_u(&b, world.fw_deadline);
  } else if (world.state == T_BLOCKED) {
    hb_s(&b, "\r\n       BLOQUEADO FORA DA LISTA DE FUTEX (despertar perdido?)");
  }
  hb_s(&b, "\r\n       world_wait: ");
  hb_s(&b, ww_in ? "DENTRO" : "fora");
  hb_s(&b, ", futex 0x");
  hb_x(&b, (uint64_t)(uintptr_t)ww_addr, 8);
  hb_s(&b, " val ");
  hb_u(&b, (uint32_t)ww_val);
  hb_s(&b, " prazo ");
  if (ww_timeout < 0) hb_s(&b, "sem");
  else hb_u(&b, (uint32_t)ww_timeout);
  hb_s(&b, " desde ");
  hb_u(&b, ww_t0);
  hb_s(&b, ", cedeu ao WIN ");
  hb_u(&b, ww_coop);
  hb_s(&b, ", so emprestou ");
  hb_u(&b, ww_lend);
  hb_s(&b, ", saiu da anterior em ");
  hb_u(&b, ww_ret);
  if (ww_caller) {
    hb_s(&b, ", k_* ");
    hb_addr(&b, ww_caller);
  }
  {
    int tc = -1, ho = 0, wk = 0;
    const char* pa = 0;
    gui_hang_state(&tc, &ho, &wk, &pa);
    hb_s(&b, "\r\n       WIN: host ");
    hb_s(&b, ho ? "ligado" : "DESLIGADO");
    hb_s(&b, ", tarefa atual ");
    if (tc < 0) {
      hb_s(&b, "nenhuma (o laco do WIN)");
    } else {
      hb_u(&b, (uint32_t)tc);
      hb_s(&b, " wake ");
      hb_u(&b, (uint32_t)wk);
      if (pa) {
        hb_c(&b, ' ');
        hb_s(&b, pa);
      }
    }
  }
  hb_s(&b, "\r\nlimite de CPUs ");
  hb_u(&b, (uint32_t)kt_cpu_cap());
  hb_s(&b, ", tlb_gen ");
  hb_u(&b, tlb_gen);
  hb_s(&b, "\r\n");
  for (i = 0; i < KT_CPU_MAX; i++) {
    struct cpu* c = &cpus[i];
    if (!c->online) continue;
    hb_s(&b, "  cpu");
    hb_u(&b, (uint32_t)i);
    hb_s(&b, ": atual ");
    hb_task(&b, c->curr);
    hb_s(&b, " | fila ");
    hb_u(&b, (uint32_t)c->nr);
    hb_s(&b, ", trocas ");
    hb_u(&b, c->switches);
    hb_s(&b, ", ocupada ");
    hb_u(&b, c->busy_ms);
    hb_s(&b, " ms, ociosa ");
    hb_u(&b, c->idle_ms);
    hb_s(&b, " ms, tlb_ack ");
    hb_u(&b, c->tlb_ack);
    if (i && c->pit_still >= PIT_STALL_MS) {
      hb_s(&b, ", irq_ticks parado ha ");
      hb_u(&b, c->pit_still);
      hb_s(&b, " ms");
    }
    if (rt_mask & KT_BIT(i)) hb_s(&b, " (tempo real)");
    if (parked(c)) hb_s(&b, " (estacionada)");
    hb_s(&b, "\r\n");
  }
  for (i = 0; i < KT_MAX; i++)
    if (kts[i].state != T_FREE) alive++;
  hb_s(&b, "threads: ");
  hb_u(&b, (uint32_t)alive);
  hb_s(&b, " (tid pid estado cpu bkl espera prazo ultimo-k_* fn)\r\n");
  for (i = 0; i < KT_MAX; i++) {
    struct task* t = &kts[i];
    if (t->state == T_FREE) continue;
    hb_s(&b, "  ");
    hb_u(&b, (uint32_t)t->tid);
    hb_c(&b, ' ');
    hb_u(&b, t->pid);
    hb_c(&b, ' ');
    hb_s(&b, st_name(t->state));
    hb_s(&b, t->on_cpu ? " cpu" : " fila");
    hb_u(&b, (uint32_t)t->cpu);
    hb_s(&b, " bkl");
    hb_u(&b, (uint32_t)t->bkl_depth);
    if (t->fw_listed && t->fw_addr) {
      hb_s(&b, " futex 0x");
      hb_x(&b, (uint64_t)(uintptr_t)t->fw_addr, 8);
      if (t->fw_deadline) {
        hb_s(&b, " ate ");
        hb_u(&b, t->fw_deadline);
      }
    }
    if (t->killed) hb_s(&b, " MORTA-PEDIDA");
    if (!may_die(t)) hb_s(&b, " TRAVA-DO-WINE");
    if (t->rt) hb_s(&b, " RT");
    if (t->teb) hb_s(&b, " win");
    if (t->last_exp) {
      hb_c(&b, ' ');
      hb_addr(&b, t->last_exp);
    }
    if (t->fn && (uintptr_t)t->fn < 0x100000000ull) {
      hb_s(&b, " fn ");
      hb_addr(&b, (uint64_t)(uintptr_t)t->fn);
    }
    hb_s(&b, "\r\n");
    if (b.n >= max - 200) {
      hb_s(&b, "  (lista cortada)\r\n");
      break;
    }
  }
  b.p[b.n] = 0;
  return b.n;
}

/* ---------- acordar / balancear ---------- */
/* A CPU0 so por ultimo: ela "parada" e o mundo emprestando 1 ms
 * (kt_world_idle). Antes ela ganhava o empate (menor indice), enchia de
 * threads do WINE com o BKL, e o laco do WIN (que le mouse e teclado)
 * esperava: CPU0 a 96% e as APs a 20% (30/11/2026). */
static struct cpu* find_idle(kt_mask_t mask, const struct cpu* not_this) {
  struct cpu* best = 0;
  int i, hi = cpu_hi;
  for (i = 1; i <= hi; i++) {
    int k = i % hi;
    struct cpu* d = &cpus[k];
    if (!d->online || d == not_this || !((mask >> k) & 1u) || parked(d)) continue;
    if (d->curr != d->idle || d->nr != 0) continue;
    if (k == 0 && best) break;
    /* a preferida (gerente de processos) primeiro; empate: a de menor indice */
    if (!best || ks.cpu_pref[k] > ks.cpu_pref[best->index]) best = d;
  }
  return best;
}

/* A thread pode rodar fora da CPU0? */
static inline int off_cpu0(kt_mask_t mask) {
  return (mask & online_mask & ~(kt_mask_t)1) != 0;
}

static void kt_wake(struct task* t) {
  uint64_t fl = irq_save();
  struct cpu* c = &cpus[t->cpu];
  struct cpu* dest = c;
  spin_lock(&c->lock);
  if (t->state != T_BLOCKED) {
    spin_unlock(&c->lock);
    irq_restore(fl);
    return;
  }
  t->state = T_READY;
  if (c->curr == t) {               /* ainda nao saiu da CPU: schedule() repoe */
    spin_unlock(&c->lock);
    irq_restore(fl);
    return;
  }
  if (t->kind == K_THREAD && !t->rt && (parked(c) || c->curr != c->idle || c->nr > 0 || !((t->mask >> c->index) & 1u) ||
                                        ks.cpu_pref[c->index] < 0 || (c->index == 0 && off_cpu0(t->mask)))) {
    struct cpu* d = find_idle(t->mask, c);
    /* dormiu na CPU0 e nenhuma AP esta parada: a menos carregada (pick_cpu
     * conta o mundo como carga da CPU0) */
    if (!d && c->index == 0 && off_cpu0(t->mask)) d = pick_cpu(t->mask);
    /* CPU evitada e parada: so sai dela para outra que nao seja evitada */
    if (d && ks.cpu_pref[c->index] < 0 && ks.cpu_pref[d->index] < 0 && !parked(c) && c->curr == c->idle &&
        c->nr == 0 && ((t->mask >> c->index) & 1u))
      d = 0;
    if (d) dest = d;
    else if (!((t->mask >> c->index) & 1u)) dest = &cpus[first_cpu(t->mask)];
    if (t->kind == K_THREAD && parked(dest)) dest = pick_cpu(t->mask);
  }
  if (dest == c) {
    rq_push(c, t);
    spin_unlock(&c->lock);
  } else {
    spin_unlock(&c->lock);
    spin_lock(&dest->lock);
    rq_push(dest, t);
    spin_unlock(&dest->lock);
  }
  /* tempo real e boost: tira da CPU quem roda la (se nao estiver no BKL) */
  if (t->kind == K_WORLD || dest->curr == dest->idle || t->rt ||
      (boosted(t) && dest->curr->kind == K_THREAD && !boosted(dest->curr)) ||
      (ks.active && dest->curr->kind == K_THREAD && t_prio(t) > t_prio(dest->curr)))
    resched_cpu(dest);
  irq_restore(fl);
}

static int move_one(struct cpu* src, struct cpu* dst) {
  struct cpu* a = src->index < dst->index ? src : dst;
  struct cpu* b = src->index < dst->index ? dst : src;
  struct task* t;
  if (parked(dst)) return 0;
  spin_lock(&a->lock);
  spin_lock(&b->lock);
  for (t = src->qhead; t; t = t->qnext)
    if (t->kind == K_THREAD && !t->on_cpu && ((t->mask >> dst->index) & 1u)) break;
  if (t) {
    rq_remove(src, t);
    rq_push(dst, t);
  }
  spin_unlock(&b->lock);
  spin_unlock(&a->lock);
  return t != 0;
}

/* Puxar: a CPU c pega uma tarefa da fila mais cheia. */
static int kt_pull(struct cpu* c) {
  struct cpu* busiest = 0;
  int bl = 1, i;
  /* A CPU0 nao puxa: ociosa ali e o mundo emprestando 1 ms, e a thread
   * puxada ficava com a CPU (e o BKL) quando o WIN queria voltar. */
  if (n_online < 2 || parked(c) || c->index == 0) return 0;
  for (i = 0; i < KT_CPU_MAX; i++) {
    struct cpu* d = &cpus[i];
    int l;
    if (!d->online || d == c || d->nr == 0) continue;
    l = load_of(d);
    if (l > bl) {
      busiest = d;
      bl = l;
    }
  }
  if (!busiest || bl - load_of(c) < 2) return 0;
  if (ks.cpu_pref[c->index] < 0 && bl - load_of(c) < 3) return 0;   /* evitada: so com fila de verdade */
  return move_one(busiest, c);
}

/* Empurrar: quem tem fila manda uma tarefa para uma CPU parada. */
static void kt_push(struct cpu* c) {
  int i;
  if (n_online < 2) return;
  for (i = 0; i < KT_CPU_MAX && c->nr > 0; i++) {
    struct cpu* d = &cpus[i];
    if (!d->online || d == c || parked(d)) continue;
    if (d->curr != d->idle || d->nr != 0) continue;
    if (ks.cpu_pref[i] < 0 && c->nr < 2) continue;   /* evitada */
    if (move_one(c, d)) resched_cpu(d);
  }
}

/* ---------- futex ---------- */
static void fx_unlink(struct task* t) {
  struct task** pp = &fx_head;
  while (*pp) {
    if (*pp == t) {
      *pp = t->fw_next;
      break;
    }
    pp = &(*pp)->fw_next;
  }
  t->fw_next = 0;
  t->fw_listed = 0;
}

/* fx_lock seguro, IRQs desligadas, t corrente nesta CPU. */
static void block_on(struct task* t, volatile int* addr, uint32_t deadline) {
  struct cpu* c = this_cpu();
  t->fw_addr = addr;
  t->fw_deadline = deadline;
  t->fw_woken = 0;
  t->fw_next = fx_head;
  fx_head = t;
  t->fw_listed = 1;
  spin_lock(&c->lock);
  t->state = T_BLOCKED;
  spin_unlock(&c->lock);
}

static uint32_t deadline_of(int timeout_ms) {
  uint32_t d;
  if (timeout_ms < 0) return 0;
  d = (uint32_t)irq_ticks() + (uint32_t)timeout_ms;
  return d ? d : 1;
}

static int thread_wait(struct task* t, volatile int* addr, int val, int timeout_ms) {
  uint64_t fl;
  int depth = bkl_drop(t);
  int rc;
  fl = irq_save();
  spin_lock(&fx_lock);
  if (*addr != val) {
    spin_unlock(&fx_lock);
    irq_restore(fl);
    bkl_take(t, depth);
    return E_AGAIN;
  }
  if (must_die(t)) {
    spin_unlock(&fx_lock);
    kt_die(t);
  }
  block_on(t, addr, deadline_of(timeout_ms));
  st_fx_wait++;
  spin_unlock(&fx_lock);
  kt_schedule();
  irq_restore(fl);
  if (must_die(t)) kt_die(t);
  /* sem prazo nao ha "tempo esgotado": uma volta sem wake e espuria e quem
   * chamou confere a palavra de novo (semantica de futex) */
  rc = t->fw_woken ? 0 : (timeout_ms < 0 ? 0 : E_TIMEDOUT);
  bkl_take(t, depth);
  return rc;
}

/* Dorme ate o BKL ser solto (bkl_drop acorda uma) ou 2 ms. bkl_sleepers
 * sobe ANTES de conferir a trava e quem solta zera a trava ANTES de ler
 * bkl_sleepers (as duas com barreira total): um dos dois ve o outro. */
static void bkl_sleep(struct task* t) {
  uint64_t fl = irq_save();
  __atomic_add_fetch(&bkl_sleepers, 1, __ATOMIC_SEQ_CST);
  spin_lock(&fx_lock);
  if (!__atomic_load_n(&bkl_lock, __ATOMIC_SEQ_CST) || must_die(t)) {
    spin_unlock(&fx_lock);
    __atomic_sub_fetch(&bkl_sleepers, 1, __ATOMIC_SEQ_CST);
    irq_restore(fl);
    return;
  }
  block_on(t, (volatile int*)&bkl_lock, deadline_of(2));
  st_bkl_sleep++;
  spin_unlock(&fx_lock);
  kt_schedule();
  __atomic_sub_fetch(&bkl_sleepers, 1, __ATOMIC_SEQ_CST);
  irq_restore(fl);
}

/* O mundo empresta a sua CPU as threads por ate 'ms', ou ate *addr mudar. */
static void world_lend(volatile int* addr, int val, uint32_t ms) {
  struct task* w = &world;
  int depth = bkl_drop(w);
  uint64_t fl = irq_save();
  uint32_t d = (uint32_t)irq_ticks() + (ms ? ms : 1u);
  st_lend++;
  spin_lock(&fx_lock);
  if (*addr == val) {
    block_on(w, addr, d ? d : 1);
    spin_unlock(&fx_lock);
    kt_schedule();
  } else {
    spin_unlock(&fx_lock);
  }
  irq_restore(fl);
  bkl_take(w, depth ? depth : 1);
}

/* Laco do WIN sem nada a fazer: empresta a CPU0 (e o BKL) as threads por
 * ate ms, em vez de girar. Fora do mundo nao faz nada. (world_idle_word esta
 * mais acima, com kt_world_kick.) */
void kt_world_idle(uint32_t ms) {
  if (!kt_up || cur() != &world || bkl_owner != &world) return;
  world_lend(&world_idle_word, 0, ms);
}

static int world_wait(volatile int* addr, int val, int timeout_ms) {
  uint32_t t0 = (uint32_t)irq_ticks();
  ww_addr = addr;
  ww_val = val;
  ww_timeout = timeout_ms;
  ww_t0 = t0;
  ww_coop = ww_lend = 0;
  ww_caller = world.last_exp;
  ww_in = 1;
  for (;;) {
    uint32_t lim = LEND_MS;
    uint32_t el;
    if (*addr != val) break;
    el = (uint32_t)irq_ticks() - t0;
    if (timeout_ms >= 0) {
      if (el >= (uint32_t)timeout_ms) {
        ww_in = 0;
        ww_ret = (uint32_t)irq_ticks();
        return E_TIMEDOUT;
      }
      if ((uint32_t)timeout_ms - el < lim) lim = (uint32_t)timeout_ms - el;
    }
    con_break_poll();                 /* Ctrl+C no console: pode nao voltar */
    /* dentro do WIN: o desktop roda; a tarefa volta quando *addr mudar ou
     * o prazo vencer, sem contar como "calculando" (laco do WIN faz hlt) */
    if (gui_coop_wait(addr, val, lim)) {
      ww_coop++;
      continue;
    }
    ww_lend++;
    /* Tela de texto esperando (WSL exec esperando a VM, por exemplo): as
     * outras telas andam - as de fundo se esta e a visivel (o servico WSL na
     * Ctrl+F10, o DISKSYNC), a visivel se esta e de fundo. Antes o futex
     * prendia o mundo inteiro e o servico nunca subia. Nao no meio de uma
     * operacao de disco (dona da trava do FS), como no sched_yield. */
    if (!fs_held_by_me()) {
      if (vt_bg()) vt_yield_poll();   /* ao fundo: a tela visivel anda */
      else vt_idle();
    }
    if (*addr != val) break;
    world_lend(addr, val, lim);
  }
  ww_in = 0;
  ww_ret = (uint32_t)irq_ticks();
  return 0;
}

int kt_futex_wait(volatile int* addr, int val, int timeout_ms) {
  struct task* t = cur();
  if (!addr) return E_INVAL;
  if (t->kind == K_THREAD) return thread_wait(t, addr, val, timeout_ms);
  return world_wait(addr, val, timeout_ms);
}

int kt_futex_wake(volatile int* addr, int n) {
  uint64_t fl = irq_save();
  struct task** pp;
  int cnt = 0;
  spin_lock(&fx_lock);
  pp = &fx_head;
  while (*pp && (n < 0 || cnt < n)) {
    struct task* t = *pp;
    if (t->fw_addr == addr) {
      *pp = t->fw_next;
      t->fw_next = 0;
      t->fw_listed = 0;
      t->fw_woken = 1;
      kt_wake(t);
      cnt++;
      continue;
    }
    pp = &t->fw_next;
  }
  spin_unlock(&fx_lock);
  irq_restore(fl);
  /* Ninguem na fila: quem espera pode ser uma tarefa do WIN (world_wait ->
   * gui_coop_wait), que o laco do WIN confere. Se o mundo esta emprestando a
   * CPU0 (kt_world_idle), acorda agora em vez de no proximo tique: a thread
   * principal do Firefox espera as threads dela milhares de vezes por pagina. */
  if (cnt == 0 && addr != &world_idle_word && world.state == T_BLOCKED &&
      world.fw_addr == &world_idle_word)
    kt_futex_wake(&world_idle_word, 1);
  return cnt;
}

static void fx_timeouts_at(uint32_t now) {
  struct task** pp;
  if (!fx_head) return;
  spin_lock(&fx_lock);
  pp = &fx_head;
  while (*pp) {
    struct task* t = *pp;
    if (t->fw_deadline && (int32_t)(now - t->fw_deadline) >= 0) {
      *pp = t->fw_next;
      t->fw_next = 0;
      t->fw_listed = 0;
      t->fw_woken = 0;
      st_fx_timeout++;
      kt_wake(t);
      continue;
    }
    pp = &t->fw_next;
  }
  spin_unlock(&fx_lock);
}

/* ---------- vida das threads ---------- */
static void kt_die(struct task* t) {
  if (bkl_owner == t) bkl_drop(t);
  (void)irq_save();
  if (t->fw_listed) {
    spin_lock(&fx_lock);
    if (t->fw_listed) fx_unlink(t);
    spin_unlock(&fx_lock);
  }
  {
    struct cpu* c = this_cpu();
    spin_lock(&c->lock);
    t->state = T_DEAD;
    spin_unlock(&c->lock);
  }
  t->exited = 1;
  kt_futex_wake(&t->exited, -1);
  kt_schedule();
  for (;;) __asm__ volatile ("cli; hlt");
}

/* fn(arg) com o arg no RDI (gcc: WINE.DLL, kernel) e tambem na pilha, logo
 * acima do endereco de volta: o cc do SODOS le os parametros de la
 * ([rbp+0x10]). So com o RDI, toda thread de um programa do cc recebia o
 * mesmo lixo como arg (02/12/26: as 8 faixas do RECVID faziam todas a
 * faixa 0 e a principal esperava as outras para sempre). */
static int call_thread_fn(int (*fn)(void*), void* arg) {
  long r;
  __asm__ volatile (
    "sub $16, %%rsp\n\t"
    "mov %2, (%%rsp)\n\t"
    "mov %2, %%rdi\n\t"
    "call *%1\n\t"
    "add $16, %%rsp\n\t"
    : "=a"(r)
    : "r"(fn), "r"(arg)
    : "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11", "memory", "cc");
  return (int)r;
}

static void kt_entry(void) {
  struct cpu* c = this_cpu();
  struct task* t = c->curr;
  gs_load(c, t);
  finish_switch(c);
  fpu_restore(t);
  fs_write(t->fs);
  __asm__ volatile ("sti");
  if (!t->killed) t->exit_code = call_thread_fn(t->fn, t->arg);
  kt_die(t);
}

static void kt_idle_loop(void) __attribute__((noreturn));
static void kt_idle_loop(void) {
  for (;;) {
    struct cpu* c;
    __asm__ volatile ("cli");
    c = this_cpu();
    if (stop_here()) {
      for (;;) __asm__ volatile ("cli; hlt");
    }
    if (c->nr > 0) {
      kt_schedule();
      continue;
    }
    c->need_resched = 0;
    if (kt_pull(c)) continue;
    __asm__ volatile ("sti; hlt" ::: "memory");
  }
}

static void kt_idle_entry(void) {
  {
    struct cpu* c = this_cpu();
    gs_load(c, c->idle);   /* a tarefa anterior pode ser thread Windows */
    finish_switch(c);
  }
  kt_idle_loop();
}

static void arm_stack(struct task* t, uint8_t* stack, uint32_t size, void (*entry)(void)) {
  uintptr_t top = ((uintptr_t)stack + size) & ~(uintptr_t)15;
  uint64_t* sp = (uint64_t*)top;
  int i;
  /* 6 registros do ctx_switch, o endereco de retorno e alinhamento:
   * na entrada, rsp % 16 == 8 como depois de um call. */
  sp -= 8;
  for (i = 0; i < 8; i++) sp[i] = 0;
  sp[6] = (uint64_t)(uintptr_t)entry;
  t->rsp = (uint64_t)(uintptr_t)sp;
}

static void free_task(struct task* t) {
  while (__atomic_load_n(&t->on_cpu, __ATOMIC_ACQUIRE)) cpu_pause();
  if (t->stack) ufree(t->stack);
  t->stack = 0;
  t->tid = 0;
  t->state = T_FREE;
}

static void reap(void) {
  int i;
  for (i = 0; i < KT_MAX; i++) {
    struct task* t = &kts[i];
    if (t->state == T_DEAD && t->detached && !t->on_cpu) free_task(t);
  }
}

static struct task* find_tid(int tid) {
  int i;
  if (tid <= 0) return 0;
  for (i = 0; i < KT_MAX; i++)
    if (kts[i].state != T_FREE && kts[i].tid == tid) return &kts[i];
  return 0;
}

/* 1 se a thread tid existe e nao terminou (trava do FS: dona morta). */
int kt_thread_alive(int tid) {
  struct task* t = find_tid(tid);
  return t && t->state != T_DEAD;
}

static struct cpu* pick_cpu(kt_mask_t mask) {
  struct cpu* best = 0;
  int bl = 0x7FFFFFFF, i, hi = cpu_hi;
  /* CPU0 por ultimo: e a do mundo (WIN, teclado, rede). */
  for (i = 1; i <= hi; i++) {
    int k = i % hi;
    struct cpu* d = &cpus[k];
    int l;
    if (!d->online || !((mask >> k) & 1u) || parked(d)) continue;
    l = load_of(d) * 2 - ks.cpu_pref[k];   /* no empate, a preferida; a evitada por ultimo */
    /* o mundo (WIN, teclado, mouse) conta como uma thread a mais na CPU0,
     * mesmo emprestando a CPU (load_of ve so a tarefa ociosa) */
    if (k == 0 && d->curr == d->idle) l += 2;
    if (l < bl) {
      best = d;
      bl = l;
    }
  }
  if (!best && (mask & 1u)) best = &cpus[0];
  if (!best) {                       /* a afinidade so tem CPUs estacionadas */
    for (i = 1; i < hi; i++)
      if (cpus[i].online && ((mask >> i) & 1u)) return &cpus[i];
  }
  return best ? best : &cpus[0];
}

/* ---------- gerente de processos: tabela por pid ---------- */
static struct ks_pid* ks_find(uint32_t pid) {
  int i;
  for (i = 0; i < KS_PIDS; i++)
    if (ks.pid[i].used && ks.pid[i].pid == pid) return &ks.pid[i];
  return 0;
}

static int ks_pid_threads(uint32_t pid) {
  int i, n = 0;
  for (i = 0; i < KT_MAX; i++)
    if (kts[i].state != T_FREE && kts[i].state != T_DEAD && kts[i].kind == K_THREAD && kts[i].pid == pid) n++;
  return n;
}

/* Entrada do pid; make = 1 cria, 2 cria e, com a tabela cheia, solta as de
 * programas sem ajuste e sem thread (so fora de interrupcao). */
static struct ks_pid* ks_get(uint32_t pid, int make) {
  struct ks_pid* e = ks_find(pid);
  uint64_t fl;
  int i, pass;
  if (e || !make) return e;
  fl = irq_save();
  spin_lock(&ks.lock);
  e = ks_find(pid);
  for (pass = 0; !e && pass < 2; pass++) {
    for (i = 0; i < KS_PIDS && !e; i++)
      if (!ks.pid[i].used) {
        e = &ks.pid[i];
        e->pid = pid;
        e->mask = 0;
        e->prio = 0;
        e->thr_ms = 0;
        e->world_ms = 0;
        e->bkl_wait_ms = 0;
        e->bkl_blame_ms = 0;
        __atomic_store_n(&e->used, 1u, __ATOMIC_RELEASE);
      }
    if (e || make < 2) break;
    for (i = 0; i < KS_PIDS; i++) {
      struct ks_pid* o = &ks.pid[i];
      if (o->used && o->pid && !o->mask && !o->prio && o->pid != mod_world_pid() && !ks_pid_threads(o->pid))
        o->used = 0;
    }
  }
  spin_unlock(&ks.lock);
  irq_restore(fl);
  return e;
}

/* Afinidade que vale para uma thread do pid que pediu 'want': a do programa
 * (se o gerente pos uma) no lugar da pedida, sem as CPUs de tempo real e sem
 * as reservadas a outro programa, quando sobra alguma. */
static kt_mask_t ks_eff(uint32_t pid, kt_mask_t want) {
  const struct ks_pid* e = ks_find(pid);
  kt_mask_t m = want & online_mask, r = 0;
  int i;
  if (e && (e->mask & online_mask)) m = e->mask & online_mask;
  if (!m) m = online_mask;
  if (m & ~rt_mask) m &= ~rt_mask;
  for (i = 1; i < KT_CPU_MAX; i++)
    if (ks.cpu_owner[i] && ks.cpu_owner[i] != pid) r |= KT_BIT(i);
  if (m & ~r) m &= ~r;
  return m;
}

/* Thread nova (kt_thread_create): entrada do pid, prioridade e afinidade. */
static kt_mask_t ks_thread_new(struct task* t, kt_mask_t want) {
  int ix = (int)(t - kts);
  struct ks_pid* e = ks_get(t->pid, 2);
  ks.want[ix] = want;
  ks.run[ix] = 0;
  ks.slot[ix] = e ? (short)(e - ks.pid + 1) : 0;
  ks.prio[ix] = e ? (signed char)e->prio : 0;
  return ks_eff(t->pid, want);
}

/* Um ajuste mudou: refaz a afinidade e a prioridade de todas as threads. Quem
 * roda numa CPU que deixou de valer sai dela na proxima troca. */
static void ks_apply_all(void) {
  int i, act = 0;
  for (i = 0; i < KS_PIDS; i++)
    if (ks.pid[i].used && ks.pid[i].prio) act = 1;
  if (act) ks.active = 1;      /* liga antes de espalhar, desliga depois */
  for (i = 0; i < KT_MAX; i++) {
    struct task* t = &kts[i];
    const struct ks_pid* e;
    kt_mask_t m;
    if (t->state == T_FREE || t->state == T_DEAD || t->kind != K_THREAD) continue;
    e = ks_find(t->pid);
    ks.prio[i] = e ? (signed char)e->prio : 0;
    if (t->rt) continue;
    m = ks_eff(t->pid, ks.want[i] ? ks.want[i] : online_mask);
    if (m == t->mask) continue;
    t->mask = m;
    if (t->state == T_RUNNING && !((m >> t->cpu) & 1u)) resched_cpu(&cpus[t->cpu]);
  }
  if (!act) ks.active = 0;
}

/* Fim do programa: os ajustes dele somem e as CPUs que ele reservava voltam. */
static void ks_forget(uint32_t pid) {
  struct ks_pid* e;
  int i, had = 0;
  if (!pid) return;
  for (i = 1; i < KT_CPU_MAX; i++)
    if (ks.cpu_owner[i] == pid) {
      ks.cpu_owner[i] = 0;
      had = 1;
    }
  e = ks_find(pid);
  if (e) {
    if (e->prio) had = 1;
    e->prio = 0;
    e->mask = 0;
    e->used = 0;
  }
  if (had) ks_apply_all();
}

/* Tique de quem gira a espera do BKL: o tempo e espera (KC_BKL) e a culpa vai
 * para o programa que segura o BKL agora (16/12/2026: a CPU0 a 100% girando
 * no BKL e o TASKMGR com a lista vazia; o tempo ia para o TOP, que so
 * esperava, e o laco do WIN nao aparecia em lugar nenhum). */
static void ks_blame(struct cpu* c, uint32_t ms) {
  struct task* o = bkl_owner;
  c->cat_ms[KC_BKL] += ms;
  if (!o) return;
  if (o == &world) {
    uint32_t pid = mod_world_pid();
    struct ks_pid* e = pid ? ks_get(pid, 1) : 0;
    if (e) __atomic_add_fetch(&e->bkl_blame_ms, ms, __ATOMIC_RELAXED);
    else if (!pid) ks_win_blame_ms += ms;
  } else if (o->kind == K_THREAD) {
    int s = ks.slot[o - kts];
    struct ks_pid* e = s > 0 ? &ks.pid[s - 1] : ks_get(o->pid, 1);
    if (e) __atomic_add_fetch(&e->bkl_blame_ms, ms, __ATOMIC_RELAXED);
  }
}

/* Tique: ms de CPU da tarefa corrente (interrupcoes desligadas). O mundo
 * conta para o programa da vez, menos quando esta parado em hlt. Girando no
 * BKL nao conta como trabalho (ks_blame). */
static void ks_tick(struct cpu* c, struct task* t, uint32_t ms) {
  if (t->kind == K_THREAD) {
    int ix = (int)(t - kts), s = ks.slot[ix];
    ks.run[ix] += ms;
    if (t->bkl_spin) {
      if (s > 0) __atomic_add_fetch(&ks.pid[s - 1].bkl_wait_ms, ms, __ATOMIC_RELAXED);
      ks_blame(c, ms);
      return;
    }
    if (s > 0) __atomic_add_fetch(&ks.pid[s - 1].thr_ms, ms, __ATOMIC_RELAXED);
    c->cat_ms[t->pid ? KC_PROG : KC_KTHR] += ms;
  } else if (t->kind == K_WORLD && !irq_idle_now()) {
    uint32_t pid = mod_world_pid();
    struct ks_pid* e = pid ? ks_get(pid, 1) : 0;
    if (t->bkl_spin) {
      if (e) __atomic_add_fetch(&e->bkl_wait_ms, ms, __ATOMIC_RELAXED);
      else if (!pid) ks_win_wait_ms += ms;
      ks_blame(c, ms);
      return;
    }
    if (pid) {
      if (e) __atomic_add_fetch(&e->world_ms, ms, __ATOMIC_RELAXED);
      c->cat_ms[KC_PROG] += ms;
    } else {
      ks_win_ms += ms;   /* o laco do WIN: antes ia para a entrada do pid 0 */
      c->cat_ms[KC_WIN] += ms;
    }
  } else {
    c->cat_ms[KC_IDLE] += ms;   /* ociosa, ou o mundo parado em hlt */
  }
}

/* k_sched_ctl (kexports.c). As structs sao as de c_compiler/include/so.h. */
struct ks_thr_out { uint32_t tid, pid, cpu, state, mask, run_ms; int prio; uint32_t flags; };
struct ks_pid_out { uint32_t pid, mask; int prio; uint32_t threads, thr_ms, world_ms, cpus, pad; };
struct ks_cpu_out { int pref; uint32_t owner, flags, queue, cur_pid, cur_tid, busy_ms, idle_ms; };
struct ks_use_out { uint32_t ms[KC_N]; uint32_t pad[3]; };
struct ks_bkl_out { uint32_t pid, run_ms, wait_ms, blame_ms; };

int kt_sched_ctl(int op, uint32_t a, uint32_t b, void* out, int max) {
  int i, n = 0;
  switch (op) {
  case 0:                       /* versao (2: ops 8 e 9) */
    return 2;
  case 1: {                     /* afinidade do pid a: mascara b (0 = todas) */
    struct ks_pid* e;
    kt_mask_t bm = b ? kt_mask_u32(b) : 0;
    if (!a) return E_INVAL;
    if (bm && !(bm & online_mask)) return E_INVAL;
    e = ks_get(a, bm ? 2 : 0);
    if (!e) return bm ? E_NOMEM : 0;
    e->mask = bm & online_mask;
    ks_apply_all();
    return 0;
  }
  case 2: {                     /* prioridade do pid a: b = -2..2 */
    struct ks_pid* e;
    int p = (int)b;
    if (!a || p < -2 || p > 2) return E_INVAL;
    e = ks_get(a, p ? 2 : 0);
    if (!e) return p ? E_NOMEM : 0;
    e->prio = p;
    ks_apply_all();
    return 0;
  }
  case 3: {                     /* preferencia da CPU a: b = -1, 0, 1 */
    int p = (int)b;
    if (a >= KT_CPU_MAX || !cpus[a].online || p < -1 || p > 1) return E_INVAL;
    ks.cpu_pref[a] = (signed char)p;
    return 0;
  }
  case 4: {                     /* CPU a reservada ao pid b (0 = solta) */
    kt_mask_t livres;
    if (a < 1 || a >= KT_CPU_MAX || !cpus[a].online) return E_INVAL;   /* a CPU0 e do mundo */
    if (b && ((rt_mask >> a) & 1u)) return E_INVAL;
    if (b) {
      livres = online_mask & ~rt_mask & ~KT_BIT(a) & ~(kt_mask_t)1;
      for (i = 1; i < KT_CPU_MAX; i++)
        if (ks.cpu_owner[i]) livres &= ~KT_BIT(i);
      if (!livres && n_online >= 3) return E_AGAIN;   /* tem de sobrar uma para os outros */
    }
    ks.cpu_owner[a] = b;
    ks_apply_all();
    return 0;
  }
  case 5: {                     /* threads */
    struct ks_thr_out* o = (struct ks_thr_out*)out;
    if (!o || max <= 0) return 0;
    for (i = 0; i < KT_MAX && n < max; i++) {
      const struct task* t = &kts[i];
      if (t->state == T_FREE || t->state == T_DEAD || t->kind != K_THREAD) continue;
      o[n].tid = (uint32_t)t->tid;
      o[n].pid = t->pid;
      o[n].cpu = (uint32_t)t->cpu;
      o[n].state = (uint32_t)t->state;
      o[n].mask = (uint32_t)t->mask;   /* a API e de 32 bits: CPUs 0..31 */
      o[n].run_ms = ks.run[i];
      o[n].prio = ks.prio[i];
      o[n].flags = (t->rt ? 1u : 0u) | (t->teb ? 2u : 0u) | (t->on_cpu ? 4u : 0u);
      n++;
    }
    return n;
  }
  case 6: {                     /* programas: ajustes, threads e tempo de CPU */
    struct ks_pid_out* o = (struct ks_pid_out*)out;
    short map[KS_PIDS];
    if (!o || max <= 0) return 0;
    /* threads de antes de uma troca a quente (ou de um pid cuja entrada foi
     * solta) ganham a entrada do programa aqui */
    for (i = 0; i < KT_MAX; i++) {
      const struct task* t = &kts[i];
      int s = ks.slot[i];
      struct ks_pid* e;
      if (t->state == T_FREE || t->state == T_DEAD || t->kind != K_THREAD) continue;
      if (s >= 1 && s <= KS_PIDS && ks.pid[s - 1].used && ks.pid[s - 1].pid == t->pid) continue;
      e = ks_get(t->pid, 2);
      ks.slot[i] = e ? (short)(e - ks.pid + 1) : 0;
    }
    for (i = 0; i < KS_PIDS; i++) {
      const struct ks_pid* e = &ks.pid[i];
      map[i] = -1;
      if (!e->used || n >= max) continue;
      map[i] = (short)n;
      o[n].pid = e->pid;
      o[n].mask = (uint32_t)e->mask;
      o[n].prio = e->prio;
      o[n].threads = 0;
      o[n].thr_ms = e->thr_ms;
      o[n].world_ms = e->world_ms;
      o[n].cpus = 0;
      o[n].pad = 0;
      n++;
    }
    for (i = 0; i < KT_MAX; i++) {
      const struct task* t = &kts[i];
      int s = ks.slot[i];
      if (t->state == T_FREE || t->state == T_DEAD || t->kind != K_THREAD) continue;
      if (s < 1 || s > KS_PIDS || map[s - 1] < 0 || ks.pid[s - 1].pid != t->pid) continue;
      o[map[s - 1]].threads++;
      if (t->state == T_RUNNING || t->state == T_READY) o[map[s - 1]].cpus |= t->cpu < 32 ? 1u << t->cpu : 0u;
    }
    return n;
  }
  case 7: {                     /* CPUs */
    struct ks_cpu_out* o = (struct ks_cpu_out*)out;
    if (!o || max <= 0) return 0;
    for (i = 0; i < cpu_hi && n < max; i++) {
      const struct cpu* c = &cpus[i];
      const struct task* t = c->curr;
      o[n].pref = ks.cpu_pref[i];
      o[n].owner = ks.cpu_owner[i];
      o[n].flags = (c->online ? 1u : 0u) | (((rt_mask >> i) & 1u) ? 2u : 0u) | (parked(c) ? 4u : 0u);
      o[n].queue = (uint32_t)c->nr;
      o[n].cur_pid = t && t->kind == K_THREAD ? t->pid : 0;
      o[n].cur_tid = t && t->kind == K_THREAD ? (uint32_t)t->tid : 0;
      o[n].busy_ms = c->busy_ms;
      o[n].idle_ms = c->idle_ms;
      n++;
    }
    return n;
  }
  case 8: {                     /* para onde foi o tempo de cada CPU (KC_*) */
    struct ks_use_out* o = (struct ks_use_out*)out;
    if (!o || max <= 0) return 0;
    for (i = 0; i < KT_CPU_MAX && n < max; i++) {
      int k;
      for (k = 0; k < KC_N; k++) o[n].ms[k] = cpus[i].cat_ms[k];
      o[n].pad[0] = o[n].pad[1] = o[n].pad[2] = 0;
      n++;
    }
    return n;
  }
  case 9: {                     /* programas e o BKL; pid 0xFFFFFFFF = laco do WIN */
    struct ks_bkl_out* o = (struct ks_bkl_out*)out;
    if (!o || max <= 0) return 0;
    o[n].pid = 0xFFFFFFFFu;
    o[n].run_ms = ks_win_ms;
    o[n].wait_ms = ks_win_wait_ms;
    o[n].blame_ms = ks_win_blame_ms;
    n++;
    for (i = 0; i < KS_PIDS && n < max; i++) {
      const struct ks_pid* e = &ks.pid[i];
      if (!e->used) continue;
      o[n].pid = e->pid;
      o[n].run_ms = e->thr_ms + e->world_ms;
      o[n].wait_ms = e->bkl_wait_ms;
      o[n].blame_ms = e->bkl_blame_ms;
      n++;
    }
    return n;
  }
  }
  return E_INVAL;
}

int kt_thread_create(int (*fn)(void*), void* arg, uint32_t stack_size, kt_mask_t mask) {
  struct task* t = 0;
  kt_mask_t want;
  struct cpu* dest;
  uint64_t fl;
  int i;
  if (!fn) return E_INVAL;
  reap();
  for (i = 0; i < KT_MAX; i++)
    if (kts[i].state == T_FREE) {
      t = &kts[i];
      break;
    }
  if (!t) return E_AGAIN;
  mask = mask ? (mask & online_mask) : online_mask;
  if (!mask) return E_INVAL;
  want = mask;
  if (mask & ~rt_mask) mask &= ~rt_mask;  /* CPU da RIT so se nao ha outra */
  if (!stack_size) stack_size = STACK_DEF;
  if (stack_size < STACK_MIN) stack_size = STACK_MIN;
  stack_size = (stack_size + 15u) & ~15u;
  if (!t->xs) {
    uint8_t* raw = (uint8_t*)kmalloc(xs_size + 64u);
    if (!raw) return E_NOMEM;
    t->xs_raw = raw;
    t->xs = (uint8_t*)(((uintptr_t)raw + 63u) & ~(uintptr_t)63u);
  }
  /* Thread do kernel (kt_thread_create_rt): pid 0 e pilha com dono 0. Com o
   * dono do programa que chamou, o fim dele (ufree_owner) liberava a pilha
   * com a thread ainda rodando nela; a memoria voltava para outro e o
   * agendador caia com a tarefa corrompida (webcam, 26/11/2026). */
  /* Criada por outra k_thread: o pid de quem criou. O mod_current_pid() e o
   * do programa que o mundo roda, de outro processo quando uma thread do
   * Claude cria outra: ela morria no fim desse outro processo e o TEB dela
   * (dono errado no k_malloc) ia embora com ela ainda rodando (01/12/2026). */
  {
    struct task* me = cur();
    t->pid = kt_create_kernel ? 0 : me->kind == K_THREAD ? me->pid : mod_current_pid();
    /* ve a memoria que quem criou ve (EXE de base fixa: vspace.c) */
    t->vm_pid = kt_create_kernel ? 0 : me->vm_pid;
  }
  /* Acima da pilha principal do programa: o bloco livre mais baixo acima
   * dela; depois o fim da arena; por ultimo qualquer um. O port do Firefox
   * devolve a pilha principal no pthread_attr_getstack de qualquer thread e o
   * SpiderMonkey tira dela o limite de recursao de cada worker: um worker com
   * a pilha abaixo da principal morria na primeira linha (WhatsApp Web parado
   * na abertura, 28/11/2026, com a pilha principal em 0xC4607560). Corrigido
   * tambem no port (sodos_extra.c); isto cobre os FIREFOX.EXE ja ligados. */
  {
    extern uint32_t mod_stack_top(uint32_t pid);
    uint32_t mtop = t->pid ? mod_stack_top(t->pid) : 0;
    t->stack = mtop ? (uint8_t*)umalloc_above_owned(stack_size, mtop, t->pid) : 0;
  }
  if (!t->stack) t->stack = (uint8_t*)umalloc_top_owned(stack_size, t->pid);
  if (!t->stack) t->stack = (uint8_t*)umalloc_owned(stack_size, t->pid);
  if (!t->stack) return E_NOMEM;
  t->kind = K_THREAD;
  mask = ks_thread_new(t, want);   /* afinidade e prioridade do programa (gerente) */
  fpu_init_area(t->xs);
  t->fs = fs_read();
  t->teb = 0;
  t->rt = 0;
  t->drive = mod_exe_drive();
  t->kind = K_THREAD;
  t->fn = fn;
  t->arg = arg;
  t->mask = mask;
  t->tid = next_tid++;
  if (next_tid <= 0) next_tid = 1;
  t->on_cpu = 0;
  t->migrate_to = -1;
  t->bkl_depth = 0;
  t->killed = 0;
  t->exited = 0;
  t->exit_code = 0;
  t->detached = 0;
  t->fw_listed = 0;
  t->slice_ms = 0;
  t->irq_rip = 0;
  t->bkl_spin = 0;
  t->io_nokill = 0;
  arm_stack(t, t->stack, stack_size, kt_entry);
  dest = pick_cpu(mask);
  fl = irq_save();
  t->state = T_READY;
  spin_lock(&dest->lock);
  rq_push(dest, t);
  spin_unlock(&dest->lock);
  if (dest->curr == dest->idle) resched_cpu(dest);
  irq_restore(fl);
  return t->tid;
}

int kt_thread_join(int tid, int* code) {
  struct task* t = find_tid(tid);
  if (!t || t->kind != K_THREAD || t->detached) return E_SRCH;
  if (t == cur()) return E_DEADLK;
  while (!t->exited) kt_futex_wait(&t->exited, 0, -1);
  if (code) *code = t->exit_code;
  free_task(t);
  return 0;
}

int kt_thread_detach(int tid) {
  struct task* t = find_tid(tid);
  if (!t || t->kind != K_THREAD) return E_SRCH;
  t->detached = 1;
  reap();
  return 0;
}

void kt_thread_exit(int code) {
  struct task* t = cur();
  if (t->kind == K_THREAD) {
    t->exit_code = code;
    kt_die(t);
  }
  mod_exit(code);
  for (;;) __asm__ volatile ("hlt");
}

int kt_thread_self(void) {
  struct task* t = cur();
  return t->kind == K_THREAD ? t->tid : 0;
}

int kt_thread_affinity(int tid, kt_mask_t mask) {
  struct task* t = tid ? find_tid(tid) : cur();
  if (!t || t->kind != K_THREAD) return E_SRCH;
  mask &= online_mask;
  if (!mask) return E_INVAL;
  ks.want[t - kts] = mask;
  if (!t->rt) mask = ks_eff(t->pid, mask);   /* sem as de tempo real e as reservadas */
  t->mask = mask;
  if (t->state == T_RUNNING && !((mask >> t->cpu) & 1u)) resched_cpu(&cpus[t->cpu]);
  if (t == cur() && !((mask >> this_cpu()->index) & 1u)) kt_thread_yield();
  return 0;
}

/* Thread do kernel de tempo real presa a CPU cpu: passa na frente na fila,
 * nao e estacionada pelo limite termico e, com 3+ CPUs, a CPU fica so para
 * ela (as outras threads saem na proxima troca). Devolve o tid. */
int kt_thread_create_rt(int (*fn)(void*), void* arg, uint32_t stack_size, int cpu, int reserve) {
  int tid, i;
  struct task* t;
  if (cpu <= 0 || cpu >= KT_CPU_MAX || !cpus[cpu].online) return E_INVAL;
  kt_create_kernel = 1;
  tid = kt_thread_create(fn, arg, stack_size, KT_BIT(cpu));
  kt_create_kernel = 0;
  if (tid <= 0) return tid;
  t = find_tid(tid);
  if (!t) return E_SRCH;
  t->mask = KT_BIT(cpu);
  t->rt = 1;
  /* Thread do kernel, nao do programa que estava na CPU: sem isto ela morria
   * no kt_release_pid de quem a criou (a da webcam, criada no k_cam_open do
   * Chrome, sumia quando o Chrome fechava). */
  t->pid = 0;
  if (reserve && n_online >= 3) {
    __atomic_or_fetch(&rt_mask, KT_BIT(cpu), __ATOMIC_SEQ_CST);
    for (i = 0; i < KT_MAX; i++) {
      struct task* o = &kts[i];
      if (o == t || o->state == T_FREE || o->kind != K_THREAD || o->rt) continue;
      if (o->mask & ~rt_mask) o->mask &= ~rt_mask;
    }
    resched_cpu(&cpus[cpu]);
  }
  return tid;
}

/* Thread comum do kernel (prioridade normal, sem CPU reservada) nas CPUs de
 * mask: pid 0, como a de tempo real, para nao morrer no fim do programa que o
 * mundo rodava quando ela nasceu (o PrtSc do WIN: prtscr.c). */
int kt_thread_create_kernel(int (*fn)(void*), void* arg, uint32_t stack_size, kt_mask_t mask) {
  int tid;
  struct task* t;
  kt_create_kernel = 1;
  tid = kt_thread_create(fn, arg, stack_size, mask);
  kt_create_kernel = 0;
  if (tid <= 0) return tid;
  t = find_tid(tid);
  if (t) t->pid = 0;
  return tid;
}

/* CPUs reservadas (para o TOP e o comando RIT). */
kt_mask_t kt_rt_mask(void) { return rt_mask; }

/* Boost de primeiro plano: o programa pid recebeu entrada. */
void kt_boost_pid(uint32_t pid, uint32_t ms) {
  if (!pid) return;
  boost_until = (uint32_t)irq_ticks() + ms;
  boost_pid = pid;
}

/* Acorda o mundo se ele esta emprestando a CPU0 no laco ocioso do WIN
 * (kt_world_idle): a entrada nao espera o fim do emprestimo. */
void kt_world_kick(void) {
  if (!kt_up) return;
  if (world.state == T_BLOCKED && world.fw_addr == &world_idle_word)
    kt_futex_wake(&world_idle_word, 1);
}

static void yield_raw(struct task* t) {
  kt_schedule();
  if (t->bkl_depth == 0 && must_die(t)) kt_die(t);
}

void kt_yield_in_thread(void) {
  struct task* t = cur();
  int d;
  if (t->kind != K_THREAD) return;
  d = bkl_drop(t);
  yield_raw(t);
  bkl_take(t, d);
}

/* I/O de disco sem o BKL (16/12/2026). Uma thread lendo o D: pelo 9p (WSL,
 * link do Firefox) segurava o BKL o tempo todo da transferencia do NVMe, e o
 * laco do WIN (CPU0) esperava 70-90% do tempo: o desktop se arrastava. O
 * estado do FAT fica na trava do sistema de arquivos (fs_lock, kexports.c) e
 * o NVMe tem trava propria (nvme.c lk_on), entao so a transferencia sai do
 * BKL. Devolve a profundidade (0 = nao soltou: mundo, thread do kernel sem o
 * BKL). Ate o kt_bkl_in_io a thread nao morre (may_die): o kill espera o fim
 * da gravacao, como no yield do driver entre trechos. */
int kt_bkl_out_io(void) {
  struct task* t;
  if (!kt_up) return 0;
  t = cur();
  if (t->kind != K_THREAD || bkl_owner != t) return 0;
  t->io_nokill++;
  return bkl_drop(t);
}
void kt_bkl_in_io(int depth) {
  struct task* t;
  if (depth <= 0) return;
  t = cur();
  bkl_take(t, depth);
  if (t->io_nokill > 0) t->io_nokill--;
}

void kt_thread_yield(void) {
  if (kt_in_thread()) kt_yield_in_thread();
  else sched_yield();
}

int kt_thread_tls(uint64_t fs) {
  struct task* t = cur();
  t->fs = fs;
  fs_write(fs);
  return 0;
}

/* TEB do Windows da tarefa corrente (WINE.DLL): vira a base do GS dela.
 * 0 desliga (o GS volta para a struct cpu). */
void kt_win_teb_set(uint64_t teb) {
  uint64_t fl = irq_save();
  struct cpu* c = this_cpu();
  struct task* t = cur();
  t->teb = teb;
  gs_load(c, t);
  irq_restore(fl);
}

uint64_t kt_win_teb_get(void) { return cur()->teb; }

void kt_thread_fault_exit(void) {
  struct task* t = cur();
  t->exit_code = -1;
  kt_die(t);
}

/* Fim do programa: as threads dele morrem antes do heap ser liberado. */
/* Slots livres nao guardam a area de FPU: um programa que usou threads e
 * terminou nao deixa nada no heap do kernel. Chamado com o BKL (fim de
 * programa), como o k_thread_create que aloca. */
static void xs_sweep(void) {
  int i;
  for (i = 0; i < KT_MAX; i++) {
    struct task* t = &kts[i];
    if (t->state != T_FREE || !t->xs_raw || t->on_cpu) continue;
    kfree(t->xs_raw);
    t->xs_raw = 0;
    t->xs = 0;
  }
}

void kt_release_pid(uint32_t pid) {
  int i, n = 0;
  uint32_t t0;
  ks_forget(pid);
  for (i = 0; i < KT_MAX; i++) {
    struct task* t = &kts[i];
    uint64_t fl;
    if (t->state == T_FREE || t->kind != K_THREAD || t->pid != pid) continue;
    n++;
    t->killed = 1;
    fl = irq_save();
    spin_lock(&fx_lock);
    if (t->fw_listed) {
      fx_unlink(t);
      t->fw_woken = 0;
    }
    spin_unlock(&fx_lock);
    kt_wake(t);
    if (t->state == T_RUNNING) resched_cpu(&cpus[t->cpu]);
    irq_restore(fl);
  }
  if (!n) {
    xs_sweep();
    return;
  }
  t0 = (uint32_t)irq_ticks();
  for (i = 0; i < KT_MAX; i++) {
    struct task* t = &kts[i];
    if (t->state == T_FREE || t->kind != K_THREAD || t->pid != pid) continue;
    while (!t->exited || t->on_cpu) {
      if ((uint32_t)irq_ticks() - t0 > 2000u) break;
      if (cur() == &world) world_lend(&t->exited, 0, 2);
      else cpu_pause();
    }
    if (t->exited && !t->on_cpu) {
      free_task(t);
    } else {
      serial_puts("[kt] thread nao morreu: tid=");
      put_dec((uint32_t)t->tid);
      serial_puts(may_die(t) ? "\n" : " (com trava do WINE.DLL)\n");
      /* A pilha fica com o kernel: antes o ufree_owner a levava com a thread
       * ainda na tabela; a memoria ia para outro programa e, quando ela
       * voltava a rodar, o ctx_switch desempilhava dados alheios (#GP no ret,
       * CRASH.LOG de 05/12/2026, kernel 361). Ela continua killed e morre no
       * proximo ponto seguro; destacada, o reap solta a pilha e o slot. */
      if (t->stack) uset_owner(t->stack, 0);
      t->detached = 1;
    }
  }
  serial_puts("[kt] pid ");
  put_dec(pid);
  serial_puts(": threads encerradas=");
  put_dec((uint32_t)n);
  serial_puts("\n");
  xs_sweep();
}

/* ---------- ticks e IPIs ---------- */
static void preempt_check(struct cpu* c) {
  struct task* t = c->curr;
  if (t->kind != K_THREAD || t->bkl_depth) return;
  if (must_die(t)) kt_die(t);
  {
    /* fatia pela prioridade do gerente de processos: 2, 4, 8, 16 ou 32 ms */
    int p = ks.active ? t_prio(t) : 0;
    uint32_t slice = p >= 0 ? (uint32_t)SLICE_MS << p : (uint32_t)SLICE_MS >> -p;
    if (c->need_resched || (t->slice_ms >= slice && c->nr > 0)) {
      yield_raw(t);
    } else if (t->slice_ms >= slice) {
      t->slice_ms = 0;
    }
  }
}

static void tick_common(struct cpu* c, int ms) {
  struct task* t = c->curr;
  if (stop_here()) {
    for (;;) __asm__ volatile ("cli; hlt");
  }
  if (t->kind == K_THREAD) t->slice_ms += (uint32_t)ms;
  ks_tick(c, t, (uint32_t)ms);
  if (parked(c)) {                  /* limite termico: esvazia esta CPU */
    int i;
    for (i = 0; i < KT_CPU_MAX && c->nr > 0; i++)
      if (cpus[i].online && !parked(&cpus[i]) && &cpus[i] != c && move_one(c, &cpus[i]))
        resched_cpu(&cpus[i]);
    if (t->kind == K_THREAD && !t->rt) c->need_resched = 1;
  }
  if (c->nr > 0) kt_push(c);
  c->bal_ms += (uint32_t)ms;
  if (c->bal_ms >= BAL_MS) {
    c->bal_ms = 0;
    if (c->curr == c->idle || c->nr == 0) kt_pull(c);
  }
  preempt_check(c);
}

/* Os prazos dos futex vencem pelo irq_ticks, que so anda com o IRQ0 da CPU0
 * (kt_tick_pit). Com a CPU0 presa de interrupcoes desligadas nenhuma thread
 * com prazo acordava: nem o guardiao do teclado (ps2in.c) nem o Ctrl+Alt+Del
 * (hang.c). Cada AP conta pelo proprio tique ha quanto tempo o irq_ticks nao
 * anda; passou de PIT_STALL_MS, ela mesma vence os prazos com "agora" =
 * irq_ticks parado + esse tempo. */
static void pit_watch(struct cpu* c, int ms) {
  uint64_t t = irq_ticks();
  if (t != c->pit_last) {
    c->pit_last = t;
    c->pit_still = 0;
    return;
  }
  c->pit_still += (uint32_t)ms;
  if (c->pit_still >= PIT_STALL_MS) fx_timeouts_at((uint32_t)(t + c->pit_still));
}

/* irq_ticks que continua andando com a CPU0 parada (o maior atraso que uma AP
 * viu desde a ultima mudanca do irq_ticks). Para o guardiao e o hang.c. */
uint64_t kt_ms_robust(void) {
  uint64_t t = irq_ticks();
  uint32_t still = 0;
  int i;
  for (i = 1; i < KT_CPU_MAX; i++) {
    const struct cpu* c = &cpus[i];
    if (c->online && c->pit_last == t && c->pit_still > still) still = c->pit_still;
  }
  return t + still;
}

void kt_tick_lapic(int ms) {
  struct cpu* c = this_cpu();
  if (c->curr == c->idle) c->idle_ms += (uint32_t)ms;
  else c->busy_ms += (uint32_t)ms;
  if (c->index != 0) pit_watch(c, ms);
  tick_common(c, ms);
}

void kt_tick_pit(void) {
  struct cpu* c;
  if (!kt_up) return;
  if (bkl_owner == &world) st_world_bkl_ms++;
  serial_drain();
  c = this_cpu();
  if (c->curr == c->idle) c->idle_ms++;
  else c->busy_ms++;
  fx_timeouts_at((uint32_t)irq_ticks());
  tick_common(c, 1);
}

void kt_ipi_resched(void) {
  struct cpu* c = this_cpu();
  if (stop_here()) {
    for (;;) __asm__ volatile ("cli; hlt");
  }
  if (c->curr == c->idle) return;   /* o laco ocioso olha a fila */
  preempt_check(c);
}

void kt_ipi_tlb(void) {
  uint64_t cr3;
  __asm__ volatile ("mov %%cr3, %0; mov %0, %%cr3" : "=r"(cr3) :: "memory");
  this_cpu()->tlb_ack = tlb_gen;
}

void kt_tlb_shootdown(void) {
  uint32_t g;
  int i;
  struct cpu* me;
  /* quem chega aqui mexeu nas tabelas globais: os espacos dos EXEs de base
   * fixa copiam as entradas de novo antes das CPUs recarregarem o CR3 */
  vs_global_changed();
  if (n_online < 2) return;
  me = this_cpu();
  g = __atomic_add_fetch(&tlb_gen, 1, __ATOMIC_SEQ_CST);
  smp_ipi_others(0xF4);
  for (i = 0; i < KT_CPU_MAX; i++) {
    struct cpu* d = &cpus[i];
    uint32_t spins = 0;
    if (!d->online || d == me) continue;
    while ((int32_t)(d->tlb_ack - g) < 0 && spins++ < 50000000u) {
      kt_tlb_poll(); /* duas limpezas ao mesmo tempo: atende a da outra */
      cpu_pause();
    }
  }
}

void kt_stop_others(void) {
  if (stopping) return;
  stop_cpu = this_cpu()->index;
  stopping = 1;
  if (n_online > 1) smp_nmi_others();
}

/* ---------- TROCA: onde as threads foram interrompidas ----------
 * Uma thread sem o BKL e preemptada em qualquer ponto, inclusive no codigo
 * do kernel; o quadro da interrupcao fica na pilha dela ate voltar. A troca a
 * quente (troca.c) nao pode escrever um jmp em cima de onde ela vai voltar. */
void kt_irq_enter(uint64_t rip) {
  if (kt_up) cur()->irq_rip = rip;
}

void kt_irq_leave(void) {
  if (kt_up) cur()->irq_rip = 0;
}

int kt_irq_rips(uint64_t* out, int max) {
  int i, n = 0;
  if (!out) return 0;
  for (i = 0; i < KT_MAX && n < max; i++) {
    const struct task* t = &kts[i];
    if (t->state == T_FREE || t->on_cpu || !t->irq_rip) continue;
    out[n++] = t->irq_rip;
  }
  return n;
}

/* ---------- smp run: o mundo muda de CPU ---------- */
void kt_world_migrate(int cpu) {
  struct task* w = &world;
  uint64_t fl;
  if (cur() != w || cpu < 0 || cpu >= KT_CPU_MAX || !cpus[cpu].online) return;
  if (this_cpu()->index == cpu) return;
  fl = irq_save();
  w->mask = KT_BIT(cpu);
  w->migrate_to = cpu;
  kt_schedule();
  irq_restore(fl);
}

/* ---------- inicializacao ---------- */
static void gs_write(uint64_t v) {
  if (fsgs) {
    __asm__ volatile ("wrgsbase %0" :: "r"(v) : "memory");
    return;
  }
  __asm__ volatile ("wrmsr" :: "c"(0xC0000101), "a"((uint32_t)v), "d"((uint32_t)(v >> 32)));
}
static void set_gs(struct cpu* c) {
  uint64_t v = (uint64_t)(uintptr_t)c;
  c->gs_now = v;
  __asm__ volatile ("wrmsr" :: "c"(0xC0000101), "a"((uint32_t)v), "d"((uint32_t)(v >> 32)));
}

void kt_early_init(void) {
  struct cpu* c0 = &cpus[0];
  struct task* i0 = &idle_t[0];
  int i;
  xs_probe();
  for (i = 0; i < KT_CPU_MAX; i++) {
    cpus[i].self = &cpus[i];
    cpus[i].index = i;
    cpus[i].idle = &idle_t[i];
    idle_t[i].kind = K_IDLE;
    idle_t[i].migrate_to = -1;
    idle_t[i].mask = KT_BIT(i);
    idle_t[i].cpu = i;
  }
  world.kind = K_WORLD;
  world.state = T_RUNNING;
  world.on_cpu = 1;
  world.cpu = 0;
  world.mask = 1;
  world.migrate_to = -1;
  world.xs = world_xs;
  world.bkl_depth = 1;
  bkl_owner = &world;
  bkl_lock = 1;

  i0->state = T_READY;
  arm_stack(i0, idle0_stack, sizeof(idle0_stack), kt_idle_entry);

  c0->online = 1;
  c0->curr = &world;
  set_gs(c0);
  kt_up = 1;
  serial_puts("[kt] escalonador: xsave=");
  put_dec((uint32_t)xs_mode);
  serial_puts(" area=");
  put_dec(xs_size);
  serial_puts("\n");
}

void kt_set_online(int idx) {
  if (idx <= 0 || idx >= KT_CPU_MAX || cpus[idx].online) return;
  cpus[idx].online = 1;
  __atomic_or_fetch(&online_mask, KT_BIT(idx), __ATOMIC_SEQ_CST);
  __atomic_add_fetch(&n_online, 1, __ATOMIC_SEQ_CST);
  while (cpu_hi < idx + 1) cpu_hi = idx + 1;
}

/* O AP entra aqui com a pilha de boot (que vira a pilha da tarefa ociosa). */
void kt_ap_enter(int idx) {
  struct cpu* c = &cpus[idx];
  struct task* it = &idle_t[idx];
  set_gs(c);
  it->state = T_RUNNING;
  it->on_cpu = 1;
  c->curr = it;
  kt_set_online(idx);
  smp_timer_start();
  kt_idle_loop();
}
