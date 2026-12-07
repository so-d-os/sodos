/* Ajustes do SODOS para os headers do mingw-w64 lidos pelo cc.
 * Incluido no comeco do _mingw.h. O cc se apresenta como um gcc antigo. */
#ifndef _SODOS_WIN_H
#define _SODOS_WIN_H
#define __extension__
/* convencoes de chamada do Windows: por enquanto todas viram a do cc */
#define __cdecl
#define __stdcall
#define __fastcall
#define __thiscall
#define _cdecl
#define _stdcall
#define __declspec(x)
#define __inline__ inline
#define __inline inline
#define __forceinline inline
#define __volatile__ volatile
#define __restrict
#define __restrict__
#define __asm__(x)
#define __w64
#define __ptr32
#define __ptr64
#define __unaligned
#define __SODOS_NO_INTRIN 1
#ifdef __cplusplus
extern "C" {
#endif
void __debugbreak(void);
void __fastfail(unsigned int code);
#ifdef __cplusplus
}
#endif
#ifndef __GNUC__
#define __GNUC__ 4
#define __GNUC_MINOR__ 2
#endif
#ifndef _WIN32
#define _WIN32 1
#endif
#ifndef _X86_
#define _X86_ 1
#endif
#endif
