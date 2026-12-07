/* SODOS: apoio para o Harbour (a libc nao tem select) */
#ifndef HB_SODOS_SYS_SELECT_H
#define HB_SODOS_SYS_SELECT_H
#include <sys/time.h>
#ifndef FD_SETSIZE
#define FD_SETSIZE 256
typedef struct { unsigned long fds_bits[FD_SETSIZE / 32]; } fd_set;
#define FD_ZERO(s) memset((s), 0, sizeof(fd_set))
#define FD_SET(fd, s) ((s)->fds_bits[(fd) / 32] |= 1UL << ((fd) % 32))
#define FD_CLR(fd, s) ((s)->fds_bits[(fd) / 32] &= ~(1UL << ((fd) % 32)))
#define FD_ISSET(fd, s) (((s)->fds_bits[(fd) / 32] >> ((fd) % 32)) & 1)
int select(int n, fd_set* r, fd_set* w, fd_set* e, struct timeval* tv);
#endif
#endif
