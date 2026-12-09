/* dirall.h - a pasta inteira, com os nomes longos, numa lista de malloc.
 *
 * O k_dir_long para calado no max que recebe: quem usa um vetor fixo perde os
 * arquivos do fim de uma pasta grande (o PENDRIVE COPY copiava so 1024 por
 * pasta e dizia que deu certo). Aqui a lista cresce ate caber tudo. */
#ifndef DIRALL_H
#define DIRALL_H
#include <stdlib.h>
#include <so.h>

#define DIRALL_INI 512
#define DIRALL_TOP 65536   /* a pasta FAT nao passa disso */

/* Quem chama da free. *n = quantos (pasta vazia: 0, com a lista valida).
 * Devolve 0 no erro, com *n = -1 (nao e pasta) ou -2 (sem memoria). */
static struct k_direntl* dir_all(const char* path, int* n) {
  int max = DIRALL_INI;
  for (;;) {
    struct k_direntl* e = (struct k_direntl*)malloc(sizeof(struct k_direntl) * (size_t)max);
    if (!e) {
      *n = -2;
      return 0;
    }
    *n = k_dir_long(path, e, max);
    if (*n >= 0 && (*n < max || max >= DIRALL_TOP)) return e;
    free(e);
    if (*n < 0) {
      *n = -1;
      return 0;
    }
    max *= 4;
  }
}
#endif
