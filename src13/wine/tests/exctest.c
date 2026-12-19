/* exctest.c - Faltas da CPU e SEH no WINE32 (exc32.c): pilha no fim e
 * faltas aninhadas. So faz sentido no EXE de 32 bits.
 * Uso: EXCT32.EXE <modo>   (a saida tambem vai para D:\TEMP\EXCTOUT.LOG)
 *   o  200 faltas tratadas em seguida + 3 aninhadas que se resolvem: FIM ok
 *   c  50 faltas largadas por longjmp de dentro do tratador (como o catch do
 *      C++), depois uma falta funda: FIM ok (sem contar as largadas)
 *   n  o tratador falha de novo sempre: o processo sai com 0xC00000FD depois
 *      de 12 faltas aninhadas (antes: pilha ate o fim; 18/12 triple fault)
 *   r  o tratador chama RaiseException sempre: sai com 0xC00000FD perto do
 *      fim da pilha
 * Sem FIM no modo n/r = certo; a serial diz o motivo. */
#include <stdint.h>
#define WINAPI __attribute__((stdcall))

WINAPI void* GetStdHandle(uint32_t);
WINAPI int WriteFile(void*, const void*, uint32_t, uint32_t*, void*);
WINAPI void ExitProcess(uint32_t);
WINAPI char* GetCommandLineA(void);
WINAPI void* CreateFileA(const char*, uint32_t, uint32_t, void*, uint32_t, uint32_t, void*);
WINAPI uint32_t SetFilePointer(void*, int32_t, int32_t*, uint32_t);
WINAPI void RaiseException(uint32_t, uint32_t, uint32_t, const uintptr_t*);

static void* logf;
static void out(const char* s) {
  uint32_t n = 0, k;
  for (k = 0; s[k]; k++) {
  }
  WriteFile(GetStdHandle((uint32_t)-11), s, k, &n, 0);
  if (logf) WriteFile(logf, s, k, &n, 0);
}
static void outn(const char* s, uint32_t v) {
  char b[16];
  int i = 15;
  b[i] = 0;
  do {
    b[--i] = (char)('0' + v % 10);
    v /= 10;
  } while (v);
  out(s);
  out(b + i);
  out("\n");
}

#ifdef __i386__
struct reg {
  struct reg* next;
  void* handler;
};
static void seh_push(struct reg* r, void* h) {
  __asm__ volatile("movl %%fs:0, %0" : "=r"(r->next));
  r->handler = h;
  __asm__ volatile("movl %0, %%fs:0" ::"r"(r) : "memory");
}
static void seh_pop(struct reg* r) { __asm__ volatile("movl %0, %%fs:0" ::"r"(r->next) : "memory"); }

#define C_EIP 0xB8
#define C_EAX 0xB0
#define CTX32(c, o) (*(uint32_t*)((uint8_t*)(c) + (o)))

/* le [0x10]: 8b 00, 2 bytes; o tratador pula a instrucao e poe eax = 7 */
static int fault(void) {
  int r;
  __asm__ volatile("movl $0x10, %%eax\n\tmovl (%%eax), %%eax" : "=a"(r)::"memory");
  return r;
}

static volatile int nest, nest_max, handled;
static int __attribute__((cdecl)) h_fix(void* rec, void* fr, void* ctx, void* d) {
  (void)rec, (void)fr, (void)d;
  CTX32(ctx, C_EIP) += 2;
  CTX32(ctx, C_EAX) = 7;
  handled++;
  return 0; /* ExceptionContinueExecution */
}
/* falta dentro do tratador ate nest_max; depois resolve todas */
static int __attribute__((cdecl)) h_nest(void* rec, void* fr, void* ctx, void* d) {
  (void)rec, (void)fr, (void)d;
  if (nest < nest_max) {
    nest++;
    if (fault() != 7) out("  falta aninhada voltou errado\n");
  }
  CTX32(ctx, C_EIP) += 2;
  CTX32(ctx, C_EAX) = 7;
  handled++;
  return 0;
}
static int __attribute__((cdecl)) h_raise(void* rec, void* fr, void* ctx, void* d) {
  (void)rec, (void)fr, (void)ctx, (void)d;
  nest++;
  RaiseException(0xE0000001u, 0, 0, 0);
  return 0;
}

static void* jb[5];
static int __attribute__((cdecl)) h_jump(void* rec, void* fr, void* ctx, void* d) {
  (void)rec, (void)fr, (void)ctx, (void)d;
  __builtin_longjmp(jb, 1);
  return 1;
}

static int __attribute__((noinline)) deep(int n) {
  volatile char pad[512];
  int i;
  for (i = 0; i < 512; i++) pad[i] = (char)i;
  if (n) return deep(n - 1) + pad[n & 511];
  return fault();
}
#endif

void start(void) {
  char* cl = GetCommandLineA();
  char mode = 'o';
  int i;
  logf = CreateFileA("D:\\TEMP\\EXCTOUT.LOG", 0x40000000u, 3, 0, 4, 0x80, 0);
  if (logf == (void*)-1) logf = 0;
  if (logf) SetFilePointer(logf, 0, 0, 2);
  for (i = 0; cl[i]; i++)
    if (cl[i] != ' ' && cl[i] != '"') mode = cl[i];
  out("exctest modo ");
  {
    char m[3] = {mode, '\n', 0};
    out(m);
  }
#ifdef __i386__
  {
    struct reg r;
    if (mode == 'o') {
      seh_push(&r, (void*)h_fix);
      for (i = 0; i < 200; i++)
        if (fault() != 7) out("  falta tratada voltou errado\n");
      seh_pop(&r);
      outn("  tratadas em seguida: ", handled);
      handled = 0;
      nest = 0;
      nest_max = 3;
      seh_push(&r, (void*)h_nest);
      if (fault() != 7) out("  falta de fora voltou errado\n");
      seh_pop(&r);
      outn("  aninhadas: ", nest);
      outn("  tratadas: ", handled);
    } else if (mode == 'c') {
      int k = 0;
      for (i = 0; i < 50; i++) {
        seh_push(&r, (void*)h_jump);
        if (__builtin_setjmp(jb) == 0) fault();
        else k++;
        seh_pop(&r); /* o longjmp volta com o fs:[0] do despachante */
      }
      outn("  largadas pelo longjmp: ", k);
      seh_push(&r, (void*)h_fix);
      handled = 0;
      if (deep(40) < 7) out("  falta funda voltou errado\n");
      seh_pop(&r);
      outn("  falta funda tratada: ", handled);
    } else if (mode == 'n') {
      nest = 0;
      nest_max = 1000000;
      seh_push(&r, (void*)h_nest);
      fault();
      seh_pop(&r);
      outn("  ERRADO: voltou, aninhadas ", nest);
    } else if (mode == 'r') {
      nest = 0;
      seh_push(&r, (void*)h_raise);
      RaiseException(0xE0000001u, 0, 0, 0);
      seh_pop(&r);
      outn("  ERRADO: voltou, niveis ", nest);
    }
  }
#endif
  out("FIM\n");
  ExitProcess(0);
}
