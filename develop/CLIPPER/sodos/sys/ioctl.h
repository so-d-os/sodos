/* SODOS: apoio para o Harbour (a libc nao tem este header) */
#ifndef HB_SODOS_SYS_IOCTL_H
#define HB_SODOS_SYS_IOCTL_H
#include <sys/select.h>
int ioctl(int fd, unsigned long req, ...);
#endif
