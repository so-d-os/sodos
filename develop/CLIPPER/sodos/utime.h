/* SODOS: apoio para o Harbour (a libc nao tem este header) */
#ifndef HB_SODOS_UTIME_H
#define HB_SODOS_UTIME_H
#include <time.h>
#include <sys/select.h>
struct utimbuf { time_t actime, modtime; };
int utime(const char* path, const struct utimbuf* t);
#endif
