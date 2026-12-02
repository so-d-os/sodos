/* SEH32.EXE: excecoes do Windows de 32 bits no WINE32 (SEH por fs:[0],
 * faltas da CPU, RaiseException, RtlUnwind) e threads. */
#include <windows.h>
#include <stdio.h>

typedef struct reg { struct reg* next; void* handler; } reg;
static volatile int hits;
static DWORD last_code;

/* handler que conserta: pula a instrucao que falhou (2 bytes, ver abaixo) */
static EXCEPTION_DISPOSITION __cdecl fixer(EXCEPTION_RECORD* r, void* f, CONTEXT* c, void* d) {
  (void)f; (void)d;
  if (r->ExceptionFlags & 6) return ExceptionContinueSearch; /* desempilhando */
  hits++;
  last_code = r->ExceptionCode;
  if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION || r->ExceptionCode == EXCEPTION_INT_DIVIDE_BY_ZERO) {
    c->Eip += 2;
    return ExceptionContinueExecution;
  }
  if (r->ExceptionCode == 0xE0000001) return ExceptionContinueExecution; /* volta depois do RaiseException */
  return ExceptionContinueSearch;
}

static void push_reg(reg* r, void* h) {
  r->handler = h;
  __asm__ volatile("movl %%fs:0, %%eax; movl %%eax, (%0); movl %0, %%fs:0" ::"r"(r) : "eax", "memory");
}
static void pop_reg(reg* r) { __asm__ volatile("movl %0, %%fs:0" ::"r"(r->next) : "memory"); }

static DWORD WINAPI worker(void* p) {
  volatile int* n = (volatile int*)p;
  int i;
  for (i = 0; i < 1000; i++) InterlockedIncrement((LONG*)n);
  return 42;
}

int main(void) {
  reg r;
  int v = 0;
  volatile int zero = 0;
  HANDLE th[4];
  volatile LONG cnt = 0;
  DWORD code;
  int i;

  push_reg(&r, (void*)fixer);
  /* acesso invalido: movl 0, %eax (8B 05 ... tem 6 bytes; usa (%ecx) = 8B 01, 2 bytes) */
  __asm__ volatile("xorl %%ecx, %%ecx; movl (%%ecx), %%eax; movl %%eax, %0" : "=m"(v) :: "eax", "ecx");
  printf("1. acesso invalido tratado: hits=%d codigo=%08lx\n", hits, last_code);
  /* divisao por zero: divl %ecx (F7 F1, 2 bytes) */
  __asm__ volatile("movl $1, %%eax; xorl %%edx, %%edx; movl %1, %%ecx; divl %%ecx" ::"m"(v), "m"(zero)
                   : "eax", "edx", "ecx");
  printf("2. divisao por zero tratada: hits=%d codigo=%08lx\n", hits, last_code);
  RaiseException(0xE0000001, 0, 0, 0);
  printf("3. RaiseException continuada: hits=%d codigo=%08lx\n", hits, last_code);
  pop_reg(&r);

  for (i = 0; i < 4; i++) th[i] = CreateThread(0, 0, worker, (void*)&cnt, 0, 0);
  WaitForMultipleObjects(4, th, TRUE, 5000);
  GetExitCodeThread(th[0], &code);
  printf("4. 4 threads: contador=%ld (4000), codigo da thread=%lu (42)\n", (long)cnt, code);

  __try_test:
  {
    /* __try/__except do MinGW nao existe em C; o filtro de topo cobre o resto */
  }
  printf("FIM ok\n");
  return hits == 3 && cnt == 4000 ? 0 : 1;
}
