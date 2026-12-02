/*
 * ntfstest.c - Testa o NTFS.DLL (ntfs.c) no Linux, contra uma imagem.
 *
 *   gcc -O1 -g -I../../fs -o ntfstest ntfstest.c
 *   ./ntfstest IMAGEM ls  'PASTA\SUB'
 *   ./ntfstest IMAGEM cat 'PASTA\ARQ.TXT' > saida
 *   ./ntfstest IMAGEM stat|entry|long 'CAMINHO'
 *   ./ntfstest IMAGEM tree            (todas as pastas, nome e tamanho)
 *   ./ntfstest IMAGEM df
 * O caminho vem em UTF-8 e e convertido para CP850 (como chega do kernel);
 * a saida de nomes volta para UTF-8.
 */
#define _FILE_OFFSET_BITS 64
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "ntfs.c"

static int fd;
static int h_read(uint32_t disk, uint32_t lba, uint32_t n, void* buf) {
  (void)disk;
  return pread(fd, buf, (size_t)n * 512u, (off_t)lba * 512) == (ssize_t)n * 512 ? 0 : -1;
}
static int h_write(uint32_t d, uint32_t l, uint32_t n, const void* b) {
  (void)d; (void)l; (void)n; (void)b;
  fprintf(stderr, "ERRO: o driver tentou gravar\n");
  abort();
}
static void* h_alloc(uint32_t n) { return malloc(n ? n : 1); }
static void h_free(void* p) { free(p); }
static void h_yield(void) {}
static void h_log(const char* s) { fputs(s, stderr); }
static const struct fsdrv_host H = { FSDRV_ABI, h_read, h_write, h_alloc, h_free, h_yield, h_log };

/* UTF-8 <-> CP850 */
static void to850(const char* s, char* o) {
  const unsigned char* p = (const unsigned char*)s;
  while (*p) {
    uint32_t u = *p++;
    if (u >= 0xC0 && u < 0xE0 && *p) u = ((u & 31) << 6) | (*p++ & 63);
    else if (u >= 0xE0 && u < 0xF0 && p[0] && p[1]) {
      u = ((u & 15) << 12) | ((p[0] & 63) << 6) | (p[1] & 63);
      p += 2;
    }
    if (u == '/') u = '\\';
    {
      unsigned char c = uni_to_oem((uint16_t)u);
      *o++ = (char)(c ? c : '?');
    }
  }
  *o = 0;
}
static void put850(const char* s) {
  for (; *s; s++) {
    uint16_t u = oem_to_uni((unsigned char)*s);
    if (u < 0x80) putchar(u);
    else if (u < 0x800) { putchar(0xC0 | u >> 6); putchar(0x80 | (u & 63)); }
    else { putchar(0xE0 | u >> 12); putchar(0x80 | ((u >> 6) & 63)); putchar(0x80 | (u & 63)); }
  }
}

static const struct fsdrv_ops* O;
static void* V;
static struct fsdrv_item it[20000];

static void tree(const char* path, int depth) {
  struct fsdrv_item* l;
  int n, i;
  if (depth > 30) return;
  l = malloc(sizeof(it));
  n = O->items(V, path, l, 20000);
  if (n < 0) { printf("ERRO items %s\n", path); free(l); return; }
  for (i = 0; i < n; i++) {
    char sub[600];
    uint32_t sz = 0;
    int st;
    snprintf(sub, sizeof sub, "%s%s%s", path, path[0] ? "\\" : "", l[i].name);
    st = O->stat(V, sub, &sz);
    put850(sub);
    if (l[i].dir) printf("\\ %s\n", st == 1 ? "" : "ERRO-stat");
    else printf(" %u%s\n", sz, st == 0 ? "" : " ERRO-stat");
    if (l[i].dir) tree(sub, depth + 1);
  }
  free(l);
}

int main(int argc, char** argv) {
  char path[600] = "";
  uint8_t boot[512];
  if (argc < 3) { fprintf(stderr, "uso: ntfstest IMAGEM ls|cat|stat|entry|long|tree|df [CAMINHO]\n"); return 2; }
  fd = open(argv[1], O_RDONLY);
  if (fd < 0) { perror(argv[1]); return 1; }
  O = fs_driver();
  if (pread(fd, boot, 512, 0) != 512 || !O->probe(boot)) { fprintf(stderr, "probe: nao e NTFS\n"); return 1; }
  V = O->mount(&H, 0, 0);
  if (!V) { fprintf(stderr, "mount falhou\n"); return 1; }
  if (argc > 3) to850(argv[3], path);
  if (!strcmp(argv[2], "ls")) {
    int n = O->items(V, path, it, 20000), i;
    if (n < 0) { printf("ERRO\n"); return 1; }
    for (i = 0; i < n; i++) {
      printf("%c %10u %04x %04x ", it[i].dir ? 'd' : '-', it[i].size, it[i].date, it[i].time);
      put850(it[i].name);
      putchar('\n');
    }
  } else if (!strcmp(argv[2], "cat")) {
    static uint8_t buf[300000];
    uint32_t off = 0;
    int r;
    size_t chunk = argc > 4 ? (size_t)atoi(argv[4]) : sizeof buf;
    while ((r = O->read(V, path, off, buf, (uint32_t)chunk)) > 0) {
      fwrite(buf, 1, (size_t)r, stdout);
      off += (uint32_t)r;
    }
    if (r < 0) { fprintf(stderr, "ERRO read\n"); return 1; }
  } else if (!strcmp(argv[2], "stat")) {
    uint32_t sz = 0;
    int r = O->stat(V, path, &sz);
    printf("%d %u\n", r, sz);
  } else if (!strcmp(argv[2], "entry")) {
    struct fsdrv_entry e;
    if (O->entry(V, path, &e) != 0) { printf("ERRO\n"); return 1; }
    printf("dir=%d size=%u date=%04x time=%04x name=", e.dir, e.size, e.date, e.time);
    put850(e.name);
    putchar('\n');
  } else if (!strcmp(argv[2], "long")) {
    char n[256];
    if (O->long_name(V, path, n, 256) != 0) { printf("ERRO\n"); return 1; }
    put850(n);
    putchar('\n');
  } else if (!strcmp(argv[2], "tree")) {
    tree(path, 0);
  } else if (!strcmp(argv[2], "df")) {
    uint32_t t, f;
    if (O->space(V, &t, &f) != 0) { printf("ERRO\n"); return 1; }
    printf("total %u KB livre %u KB\n", t, f);
  }
  O->umount(V);
  return 0;
}
