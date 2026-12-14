/* fatgrow.c - cresce um FAT32 ate o fim da particao (Linux, libparted-fs-resize).
 *
 * Feito para o D: do SODOS (14/12/2026): o Windows aumentou a particao GPT da
 * SODOSHD para 465 GB, mas o FAT32 dentro dela ficou com 32 GB. O fatresize
 * 1.1.0 erra a geometria quando a particao nao comeca no setor 2048 ("-s max"
 * recusa, "-s N" aborta no snap()) e, mesmo no 2048, o "-s max" grava um total
 * de setores maior que a particao. Aqui nao ha tabela de particao no meio: o
 * dispositivo e a propria particao (/dev/nvme0n1p3 ou uma imagem), o FAT32
 * comeca no setor 0 e o tamanho novo e o do dispositivo, exato.
 *
 *   fatgrow DISPOSITIVO          mostra o BPB e o que faria (nao grava)
 *   fatgrow DISPOSITIVO GRAVAR   cresce
 *
 * Compile: gcc -O2 -o fatgrow fatgrow.c -lparted-fs-resize -lparted
 */
#include <parted/parted.h>
#include <parted/filesys.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

struct bpb {
  unsigned spc, res, nfats;
  uint32_t total, fatsz, root;
  char label[12];
};

static int le_bpb(const char* dev, struct bpb* b) {
  unsigned char s[512];
  int fd = open(dev, O_RDONLY);
  if (fd < 0 || pread(fd, s, 512, 0) != 512) {
    perror(dev);
    if (fd >= 0) close(fd);
    return -1;
  }
  close(fd);
  if (s[510] != 0x55 || s[511] != 0xAA || memcmp(s + 82, "FAT32", 5) != 0 ||
      s[11] != 0 || s[12] != 2) {
    fprintf(stderr, "%s: nao e FAT32 com setor de 512 bytes\n", dev);
    return -1;
  }
  b->spc = s[13];
  b->res = s[14] | (s[15] << 8);
  b->nfats = s[16];
  memcpy(&b->total, s + 32, 4);
  memcpy(&b->fatsz, s + 36, 4);
  memcpy(&b->root, s + 44, 4);
  memcpy(b->label, s + 71, 11);
  b->label[11] = 0;
  return 0;
}

static void mostra(const char* t, const struct bpb* b) {
  uint64_t nclus = (b->total - b->res - (uint64_t)b->nfats * b->fatsz) / b->spc;
  uint64_t cabem = (uint64_t)b->fatsz * 128u - 2u;
  printf("%s: cluster %u KB, reservados %u, FATs %u x %u setores, raiz %u\n", t, b->spc / 2,
         b->res, b->nfats, b->fatsz, b->root);
  printf("%s: total %u setores (%.1f GB), clusters %llu, a FAT comporta %llu%s\n", t, b->total,
         b->total / 2097152.0, (unsigned long long)nclus, (unsigned long long)cabem,
         nclus > cabem ? "  <- FAT PEQUENA" : "");
}

/* o total do BPB nunca pode passar do dispositivo (o fatresize passa) */
static int confere_total(const char* dev, uint64_t secs) {
  struct bpb b;
  if (le_bpb(dev, &b) != 0) return -1;
  if (b.total > secs) {
    fprintf(stderr, "ERRO: total %u > dispositivo %llu\n", b.total, (unsigned long long)secs);
    return -1;
  }
  return 0;
}

int main(int argc, char** argv) {
  PedDevice* d;
  PedGeometry *g, *ng;
  PedFileSystem* fs;
  PedConstraint* c;
  struct bpb b;
  int gravar;
  if (argc < 2) {
    fprintf(stderr, "uso: fatgrow DISPOSITIVO [GRAVAR]\n");
    return 2;
  }
  gravar = argc > 2 && strcmp(argv[2], "GRAVAR") == 0;
  {
    /* montado (ou em uso por outro) = nunca: num dispositivo de bloco o
     * O_EXCL falha com EBUSY. Num teste, crescer com o vfat do Linux
     * montado em cima estragou o volume. */
    int fd = open(argv[1], O_RDONLY | O_EXCL);
    if (fd < 0) {
      perror(argv[1]);
      fprintf(stderr, "%s esta montado ou em uso: desmonte antes\n", argv[1]);
      return 1;
    }
    close(fd);
  }
  if (le_bpb(argv[1], &b) != 0) return 1;
  mostra("antes", &b);
  d = ped_device_get(argv[1]);
  if (!d || !ped_device_open(d)) {
    fprintf(stderr, "nao abriu %s\n", argv[1]);
    return 1;
  }
  printf("dispositivo: %lld setores de %lld bytes (%.1f GB)\n", (long long)d->length,
         (long long)d->sector_size, d->length / 2097152.0);
  if (d->sector_size != 512) {
    fprintf(stderr, "setor de %lld bytes: nao suportado\n", (long long)d->sector_size);
    return 1;
  }
  if ((uint64_t)d->length < (uint64_t)b.total + 2048u) {
    printf("o FAT32 ja ocupa o dispositivo inteiro: nada a fazer\n");
    return 0;
  }
  if ((uint64_t)d->length > 0xFFFFFFFFull) {
    fprintf(stderr, "dispositivo maior que 2 TB: FAT32 nao comporta\n");
    return 1;
  }
  g = ped_geometry_new(d, 0, b.total);
  fs = g ? ped_file_system_open(g) : 0;
  if (!fs) {
    fprintf(stderr, "libparted nao abriu o FAT32 (rode fsck.fat -n antes)\n");
    return 1;
  }
  {
    /* a geometria exata pode cair fora do alinhamento que a libparted pede
     * para o fim: fica com a solucao mais proxima, desde que comece no 0,
     * nao passe do dispositivo e perca no maximo 1 MB */
    PedGeometry* want = ped_geometry_new(d, 0, d->length);
    c = ped_file_system_get_resize_constraint(fs);
    ng = (want && c) ? ped_constraint_solve_nearest(c, want) : 0;
    if (!ng || ng->start != 0 || ng->end >= d->length || ng->length < d->length - 2048) {
      fprintf(stderr, "a libparted nao aceita crescer ate %lld setores\n", (long long)d->length);
      if (c)
        printf("aceita: inicio %lld..%lld, tamanho %lld..%lld\n", (long long)c->start_range->start,
               (long long)c->start_range->end, (long long)c->min_size, (long long)c->max_size);
      if (ng) printf("mais proxima: %lld..%lld\n", (long long)ng->start, (long long)ng->end);
      return 1;
    }
  }
  if (!gravar) {
    printf("ok: cresceria para %lld setores (dispositivo %lld). Para gravar: fatgrow %s GRAVAR\n",
           (long long)ng->length, (long long)d->length, argv[1]);
    ped_file_system_close(fs);
    return 0;
  }
  printf("crescendo para %lld setores...\n", (long long)ng->length);
  fflush(stdout);
  if (!ped_file_system_resize(fs, ng, NULL)) {
    fprintf(stderr, "ped_file_system_resize falhou\n");
    return 1;
  }
  ped_file_system_close(fs);
  ped_device_sync(d);
  ped_device_close(d);
  if (le_bpb(argv[1], &b) != 0) return 1;
  mostra("depois", &b);
  if (confere_total(argv[1], (uint64_t)d->length) != 0) return 1;
  printf("pronto. Confira com: fsck.fat -n %s\n", argv[1]);
  return 0;
}
