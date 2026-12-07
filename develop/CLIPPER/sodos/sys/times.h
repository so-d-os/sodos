/* SODOS: apoio para o Harbour (a libc nao tem este header) */
#ifndef HB_SODOS_SYS_TIMES_H
#define HB_SODOS_SYS_TIMES_H
#include <sys/types.h>
#include <time.h>
struct tms { clock_t tms_utime, tms_stime, tms_cutime, tms_cstime; };
clock_t times(struct tms* t);
#endif
