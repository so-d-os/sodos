/* vadefs.h do SODOS no lugar do do mingw-w64: o va_list e o do cc. */
#ifndef _INC_VADEFS
#define _INC_VADEFS

#include <_mingw.h>
#include <stdarg.h>

#ifndef _VA_LIST_DEFINED
#define _VA_LIST_DEFINED
#endif
#ifndef __GNUC_VA_LIST
#define __GNUC_VA_LIST
typedef va_list __gnuc_va_list;
#endif

#define _ADDRESSOF(v) (&(v))
#define _crt_va_start(v, l) va_start(v, l)
#define _crt_va_arg(v, l) va_arg(v, l)
#define _crt_va_end(v) va_end(v)
#define _crt_va_copy(d, s) va_copy(d, s)

#endif
