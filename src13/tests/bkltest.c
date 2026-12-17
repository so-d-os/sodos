/* BKLTEST: threads que gravam e leem arquivos sem parar, para segurar o BKL
 * (cada chamada de arquivo de uma thread pega o BKL do kernel). Serve para
 * conferir o TASKMGR: a CPU 0 deve aparecer "esperando o BKL" e a coluna
 * "Prende BKL" deve apontar este programa. Uso: BKLTEST [threads] [segundos] [m]
 * Com m, a thread principal (no mundo, CPU 0) tambem abre arquivos: o mundo
 * passa a esperar o BKL que as threads seguram. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <so.h>

static volatile int stop, errs, bad, first_rc;
static volatile int first_b[3];
static char buf[4][4u << 20];   /* 4 MB: o BKL fica preso o tempo de gravar */

/* k_fsave/k_fload direto do kernel: o FILE da libc nao aguenta threads */
static int worker(void* arg) {
  int id = (int)(long)arg, n = 0, rc;
  char nm[64];
  snprintf(nm, sizeof nm, "D:\\TEMP\\BKLT%d.DAT", id);
  memset(buf[id], 'a' + id, sizeof buf[id]);
  while (!stop) {
    if (k_fsave(nm, buf[id], (int)sizeof buf[id]) < 0) errs++;
    buf[id][0] = buf[id][sizeof buf[id] / 2] = buf[id][sizeof buf[id] - 2] = 0;
    rc = k_fload(nm, buf[id], (int)sizeof buf[id]);
    if (rc < 0) errs++;
    else if (rc != (int)sizeof buf[id] - 1) bad++;
    /* conteudo errado = leitura sem o BKL estragou algo */
    if (buf[id][0] != 'a' + id || buf[id][sizeof buf[id] / 2] != 'a' + id ||
        buf[id][sizeof buf[id] - 2] != 'a' + id) {
      if (!bad) {
        first_rc = rc;
        first_b[0] = buf[id][0];
        first_b[1] = buf[id][sizeof buf[id] / 2];
        first_b[2] = buf[id][sizeof buf[id] - 2];
      }
      bad++;
      memset(buf[id], 'a' + id, sizeof buf[id]);
    }
    n++;
  }
  return n;
}

int main(int argc, char** argv) {
  int nt = argc > 1 ? atoi(argv[1]) : 2, secs = argc > 2 ? atoi(argv[2]) : 60, i, tid[4];
  unsigned t0 = k_ms();
  if (nt < 1) nt = 1;
  if (nt > 4) nt = 4;
  for (i = 0; i < nt; i++) tid[i] = k_thread_create(worker, (void*)(long)i, 1u << 16, k_cpu_count() > i + 1 ? 2u << i : 0);
  printf("BKLTEST: %d threads por %d s\n", nt, secs);
  if (argc > 3) k_fsave("D:\\TEMP\\BKLTM.DAT", "x", 1);
  while (k_ms() - t0 < (unsigned)secs * 1000u) {
    if (argc > 3) k_fsize("D:\\TEMP\\BKLTM.DAT");   /* modo m: o mundo quer o BKL */
    k_yield();
  }
  stop = 1;
  for (i = 0; i < nt; i++) {
    int c = 0;
    if (tid[i] > 0) k_thread_join(tid[i], &c);
    printf("thread %d: %d voltas\n", i, c);
  }
  printf("%d erros, %d leituras erradas\n", errs, bad);
  if (bad) printf("primeira: k_fload=%d bytes %d %d %d\n", first_rc, first_b[0], first_b[1], first_b[2]);
  return 0;
}
