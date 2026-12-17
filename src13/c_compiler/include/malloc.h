#ifndef _MALLOC_H
#define _MALLOC_H
#include <stdlib.h>
#ifdef __cplusplus
extern "C" {
#endif
/* lib/stdlib.c: bytes uteis do bloco (como na glibc). */
size_t malloc_usable_size(void* p);
#ifdef __cplusplus
}
#endif
#endif
