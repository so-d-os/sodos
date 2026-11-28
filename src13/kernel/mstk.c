/* mstk.c - topo da pilha principal de cada programa (module.c grava no exec;
 * kthread.c poe as pilhas das threads acima dela). Arquivo proprio, ligado no
 * fim: a variavel nova nao muda o lugar das outras (TROCA KERNEL). */
#include <stdint.h>

/* pid -> topo da pilha; guardas nas pontas (TROCA). Cheia, reusa pid % N. */
#define MSTK_N 64
static struct {
  uint64_t guarda0[2];
  uint32_t pid[MSTK_N];
  uint32_t top[MSTK_N];
  uint64_t guarda1[2];
} MSTK;

void mstk_set(uint32_t pid, uint32_t top) {
  int i, k = -1;
  for (i = 0; i < MSTK_N; i++) {
    if (MSTK.pid[i] == pid) { k = i; break; }
    if (k < 0 && !MSTK.pid[i]) k = i;
  }
  if (k < 0) k = (int)(pid % MSTK_N);
  MSTK.pid[k] = pid;
  MSTK.top[k] = top;
}

uint32_t mod_stack_top(uint32_t pid) {
  int i;
  for (i = 0; i < MSTK_N; i++)
    if (MSTK.pid[i] == pid) return MSTK.top[i];
  return 0;
}
