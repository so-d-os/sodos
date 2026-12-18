/* sodos_poll.c - poll(2) cooperativo.
 *
 * Entram o handle de sodos_net, pipes e o console (0-2); arquivos dao POLLNVAL (o POSIXX nao
 * compartilha a tabela). O poll cede a CPU em fatias curtas, entao outras
 * threads e o desktop continuam rodando enquanto ele espera.
 */
#include <errno.h>
#include <stdint.h>

#include "poll.h"
#include "sodos.h"
#include "sodos_internal.h"
#include <so.h> /* k_futex_wait/k_futex_wake */

#if defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ == 8
extern int sodos_pipe_is(int fd);
extern short sodos_pipe_poll(int fd, short events);
extern int sodos_sock_is(int fd);                    /* sodos_sock.c */
extern short sodos_sock_poll(int fd, short events);
/* epoll/timerfd/eventfd do port do Dart (fracos: no Firefox nao existem). */
extern int sodos_evt_is(int fd) __attribute__((weak));
extern short sodos_evt_poll(int fd, short events) __attribute__((weak));
#else
#define sodos_pipe_is(fd) 0
#define sodos_pipe_poll(fd, events) 0
#define sodos_sock_is(fd) 0
#define sodos_sock_poll(fd, events) 0
#endif

extern int __so_stdin_raw;           /* c_compiler/lib/misc.c */
extern void sodos_coop_yield(void);  /* sodos_thread.c */
extern int sodos_stdin_ready(void);   /* libs/posix-lite/posix.c */

int poll(struct pollfd* fds, nfds_t nfds, int timeout_ms);

/* sodos_pipe.c: contador que cada mexida num pipe soma (e acorda o futex) */
extern volatile int sodos_poll_gen;
extern volatile int sodos_poll_waiters;
int sodos__big_release(void);           /* sodos_sync.c */
void sodos__big_reacquire(int depth);

/* O _MD_POLL do NSPR no Linux (patch 0010). */
int __syscall_poll(struct pollfd* fds, unsigned long nfds, int timeout_ms) {
  return poll(fds, (nfds_t)nfds, timeout_ms);
}

int poll(struct pollfd* fds, nfds_t nfds, int timeout_ms) {
  SODOS_BIG_GUARD;
  uint64_t start = sodos_now_ms();

#if defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ == 8
  /* Um laco de eventos com fd sempre pronto (o pipe de um notificador que se
   * rearma, ex.: aio_poll do QEMU) nunca chegaria ao yield do timeout 0.
   * Passada a fatia (~10 ms), cede a vez assim mesmo. */
  sodos_coop_yield();
#endif

  for (;;) {
    nfds_t i;
    int ready = 0;
    /* lido antes de olhar os fds: uma escrita depois disto faz o futex voltar */
    int gen = __atomic_load_n(&sodos_poll_gen, __ATOMIC_SEQ_CST);

    for (i = 0; i < nfds; i++) {
      int fd = fds[i].fd;
      short ev = 0;

      fds[i].revents = 0;
      if (fd < 0) continue;

      if (fd == SODOS_SOCK_FD_BASE) {
        if (!sodos_net_connected()) {
          ev = POLLERR | POLLHUP;
        } else {
          int pending = sodos_net_pending();
          if (pending > 0) ev |= POLLIN;
          else if (pending < 0) ev |= POLLHUP;
          if (fds[i].events & POLLOUT) ev |= POLLOUT;
        }
      } else if (fd <= 2 && !sodos_pipe_is(fd)) {
        /* Console: le sempre; fd 0 so tem dado em modo raw (termios). */
        if ((fds[i].events & POLLOUT) && fd > 0) ev |= POLLOUT;
        if ((fds[i].events & POLLIN) && fd == 0 && __so_stdin_raw && sodos_stdin_ready() > 0)
          ev |= POLLIN;
      } else if (sodos_sock_is(fd)) {
        /* k_sock_poll tambem le a placa e anda as retransmissoes */
        ev = sodos_sock_poll(fd, fds[i].events);
      } else if (sodos_pipe_is(fd)) {
        ev = sodos_pipe_poll(fd, fds[i].events);
#if defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ == 8
      } else if (sodos_evt_is && sodos_evt_is(fd)) {
        ev = sodos_evt_poll(fd, fds[i].events);
#endif
      } else {
        ev = POLLNVAL;
      }

      fds[i].revents = ev;
      if (ev) ready++;
    }

    if (ready) return ready;
    if (timeout_ms == 0) {
      /* Threads cooperativas: um laco com poll(0) nao pode prender as demais. */
      sodos_yield();
      return 0;
    }

    {
      uint64_t elapsed = sodos_now_ms() - start;
      unsigned slice = 4;
      if (timeout_ms > 0) {
        if (elapsed >= (uint64_t)timeout_ms) return 0;
        if ((uint64_t)timeout_ms - elapsed < slice)
          slice = (unsigned)((uint64_t)timeout_ms - elapsed);
      }
      if (sodos__kt) {
        /* Dorme ate o prazo da fatia ou ate um pipe mudar (sodos_poll_kick). */
        int d;
        __atomic_add_fetch(&sodos_poll_waiters, 1, __ATOMIC_SEQ_CST);
        d = sodos__big_release();
        k_futex_wait(&sodos_poll_gen, gen, slice ? (int)slice : 1);
        sodos__big_reacquire(d);
        __atomic_sub_fetch(&sodos_poll_waiters, 1, __ATOMIC_SEQ_CST);
      } else {
        sodos_sleep_ms(slice ? slice : 1);
      }
    }
  }
}
