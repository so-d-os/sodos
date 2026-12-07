/* process.h (Windows) para o SODOS: so o que os programas portados usam. */
#ifndef _SODOS_PROCESS_H
#define _SODOS_PROCESS_H
#include <_mingw.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
uintptr_t _beginthreadex(void* sec, unsigned stack, unsigned (*start)(void*), void* arg, unsigned flags, unsigned* id);
void _endthreadex(unsigned code);
uintptr_t _beginthread(void (*start)(void*), unsigned stack, void* arg);
void _endthread(void);
int _getpid(void);
#ifdef __cplusplus
}
#endif
#endif
