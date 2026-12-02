/*
 * wow.c - Lado de 32 bits do WINE32 (so entra no WINE32.BIN, i386).
 * Detalhes em docs/07-32bits.md; troca de modo em wow32.S; lado de 64 bits
 * em wow64.c.
 *
 * Os k_* do kernel sao stubs gerados (wowk32.S) que pedem ao lado de 64 bits.
 * Aqui ficam os que levam ponteiro de funcao: o kernel so sabe chamar codigo
 * de 64 bits, entao recebe os trampolins do wow32.S.
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"
#include "../../kernel/wine.h"

const struct wine_ops* wine_driver(void); /* main.c */
extern uint32_t wow_hdr[];          /* wow32.S: [3] wow_thread64, [4] wow_fault64 */
extern const uint32_t wow_knum;     /* wowk32.S */
extern const char* const wow_knames[];
extern void* const wow_kstubs[];
int wowk_thread_create(void* fn, void* arg, unsigned stack_size, unsigned cpu_mask);
int wowk_fault_entry(void* entry);
void* wowk_dl_sym(int handle, const char* name, const void* caller);

/* Entrada do processo (wow64_start): blk = {argc, argv[argc], 0}. */
int wow_start32(uint32_t* blk) {
  return wine_driver()->start((int)blk[0], (char**)&blk[1]);
}

/* ---------- threads ---------- */
struct wow_ts {
  int (*fn)(void*);
  void* arg;
};
/* wow_thread64 -> aqui, ja em 32 bits, na pilha da k_thread */
int wow_tstart32(struct wow_ts* ts) {
  int (*fn)(void*) = ts->fn;
  void* arg = ts->arg;
  k_free(ts);
  return fn(arg);
}
int k_thread_create(int (*fn)(void*), void* arg, unsigned stack_size, unsigned cpu_mask) {
  struct wow_ts* ts = (struct wow_ts*)k_malloc(sizeof(*ts));
  int r;
  if (!ts) return -1;
  ts->fn = fn;
  ts->arg = arg;
  r = wowk_thread_create((void*)(uintptr_t)wow_hdr[3], ts, stack_size, cpu_mask);
  if (r <= 0) k_free(ts);
  return r;
}

/* As faltas vao sempre para wow_fault64 -> wow_fault32 (exc32.c). */
int k_fault_entry(void* entry) {
  (void)entry;
  return wowk_fault_entry((void*)(uintptr_t)wow_hdr[4]);
}

/* So o handle 0 (o kernel): o stub de 32 bits, se o kernel tem a funcao. */
void* k_dl_sym(int handle, const char* name, const void* caller) {
  uint32_t i;
  if (handle || !name) return 0;
  for (i = 0; i < wow_knum; i++)
    if (strcmp(wow_knames[i], name) == 0) return wowk_dl_sym(0, name, caller) ? wow_kstubs[i] : 0;
  return 0;
}
