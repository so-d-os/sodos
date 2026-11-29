#ifndef _STDARG_H
#define _STDARG_H

#if defined(__SODOS_CC64__)
/* cc -m64: va_list da ABI SysV x86-64, o mesmo do gcc -m64 (a libc x64
 * recebe va_list de quem compila com o cc). O prologo de uma funcao com
 * "..." guarda rdi..r9 e xmm0..7 numa area de 176 bytes; o __va_start (o
 * gen64.c gera inline) copia os 24 bytes que descrevem essa area. */
typedef struct {
  unsigned int gp_offset;
  unsigned int fp_offset;
  void* overflow_arg_area;
  void* reg_save_area;
} __va_elem;
typedef __va_elem va_list[1];
void __va_start(__va_elem* ap);
#define va_start(ap, last) __va_start(ap)
#define va_arg(ap, t) __builtin_va_arg(ap, t)
#define va_end(ap) ((void)0)
#define va_copy(d, s) (*(d) = *(s))
/* __builtin_va_arg escolhe uma destas pelo tipo e le *(T*)retorno. */
static void* __va_arg_mem(void* p, int sz) {
  __va_elem* ap = (__va_elem*)p;
  void* r = ap->overflow_arg_area;
  ap->overflow_arg_area = (char*)r + ((sz + 7) & ~7);
  return r;
}
static void* __va_arg_gp(void* p, int sz) {
  __va_elem* ap = (__va_elem*)p;
  unsigned int n = (unsigned int)((sz + 7) / 8) * 8;
  void* r;
  if (ap->gp_offset + n > 48) return __va_arg_mem(p, sz);
  r = (char*)ap->reg_save_area + ap->gp_offset;
  ap->gp_offset += n;
  return r;
}
static void* __va_arg_fp(void* p, int sz) {
  __va_elem* ap = (__va_elem*)p;
  void* r;
  if (ap->fp_offset + 16 > 176) return __va_arg_mem(p, sz);
  r = (char*)ap->reg_save_area + ap->fp_offset;
  ap->fp_offset += 16;
  return r;
}
#elif defined(__GNUC__)
typedef __builtin_va_list va_list;
#define va_start(ap, last) __builtin_va_start(ap, last)
#define va_arg(ap, t) __builtin_va_arg(ap, t)
#define va_end(ap) __builtin_va_end(ap)
#define va_copy(d, s) __builtin_va_copy(d, s)
#else
/* cc: argumentos cdecl na pilha, cada um ocupa multiplo de 4 bytes. */
typedef char* va_list;
#define __va_size(t) ((sizeof(t) + 3) & ~3)
#define va_start(ap, last) ((ap) = (char*)&(last) + __va_size(last))
#define va_arg(ap, t) (*(t*)(((ap) += __va_size(t)) - __va_size(t)))
#define va_end(ap) ((ap) = 0)
#define va_copy(d, s) ((d) = (s))
#endif

#endif
