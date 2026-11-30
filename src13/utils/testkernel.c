/*
 * testkernel.c - TESTKERNEL.EXE: confere se o kernel que esta rodando
 * funciona e se e o mesmo de um arquivo de kernel. O TROCA.EXE inclui este
 * arquivo e roda os testes depois de uma troca a quente; se todos passam, ele
 * grava o kernel novo em D:\BOOT\KERNEL.ELF (docs/TROCA.md).
 *
 *   TESTKERNEL [kernel.elf]   padrao: o ELF da ultima troca, ou D:\BOOT\KERNEL.ELF
 *
 * Testes (cada um chama o kernel que esta no ar):
 *   info      k_troca_info responde, com a ABI e um build
 *   arquivo   o ELF existe, e ELF64 x86-64 executavel, entrada no kernel
 *   grub      tem o cabecalho multiboot2 valido nos primeiros 32 KB e nenhuma
 *             secao de relocacao visivel (o GRUB recusa "ELF with relocs")
 *   versao    a string "SODOS x build N (...)" do arquivo tem o build que
 *             esta rodando
 *   codigo    o sodos_version() do kernel no ar (achado no mapa da troca, ou
 *             no ELF do boot) devolve a mesma string do arquivo
 *   memoria   k_malloc de 4 MB, escreve, confere, libera
 *   disco     grava, le de volta (inteiro e por k_fread) e compara 64 KB em
 *             D:\TEMP\TESTKERN.TMP
 *   tempo     k_ms anda com k_yield; k_date/k_time plausiveis
 *   pasta     k_dir de D:\BOOT lista o KERNEL.ELF
 *
 * Devolve o numero de testes que falharam (0 = tudo certo).
 */
#ifndef TESTKERNEL_DENTRO_DO_TROCA
#include <so.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>
#include "../kernel/troca.h"
#endif

typedef void (*tk_log_fn)(const char* linha);

struct tk_ehdr {
  uint8_t ident[16];
  uint16_t type, machine;
  uint32_t version;
  uint64_t entry, phoff, shoff;
  uint32_t flags;
  uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};
struct tk_shdr {
  uint32_t name, type;
  uint64_t flags, addr, offset, size;
  uint32_t link, info;
  uint64_t addralign, entsize;
};
struct tk_sym {
  uint32_t name;
  uint8_t info, other;
  uint16_t shndx;
  uint64_t value, size;
};

static tk_log_fn tk_log;

static int tk_ieq(const char* a, const char* b) {
  for (; *a && *b; a++, b++) {
    char x = *a >= 'a' && *a <= 'z' ? (char)(*a - 32) : *a, y = *b >= 'a' && *b <= 'z' ? (char)(*b - 32) : *b;
    if (x != y) return 0;
  }
  return *a == *b;
}
static int tk_falhas;

static void tk_res(int ok, const char* nome, const char* fmt, ...) {
  char m[300], b[360];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(m, sizeof(m), fmt, ap);
  va_end(ap);
  snprintf(b, sizeof(b), "  [%s] %-8s %s", ok ? " ok " : "FALHOU", nome, m);
  if (!ok) tk_falhas++;
  if (tk_log) tk_log(b);
}

/* "SODOS ... build N (....)" no buffer: copia a string inteira e devolve N, ou -1 */
static int tk_versao_em(const uint8_t* b, uint32_t n, char* out, int max) {
  uint32_t i;
  for (i = 0; i + 16 < n; i++) {
    uint32_t k = i, j;
    int num = 0, dig = 0;
    if (memcmp(b + i, "SODOS ", 6)) continue;
    for (j = i + 6; j < n && j < i + 40 && b[j] >= 32 && b[j] < 127; j++)
      if (!memcmp(b + j, " build ", 7)) break;
    if (j >= n || j >= i + 40 || memcmp(b + j, " build ", 7)) continue;
    for (k = j + 7; k < n && b[k] >= '0' && b[k] <= '9'; k++, dig++) num = num * 10 + (b[k] - '0');
    if (!dig || k + 1 >= n || b[k] != ' ' || b[k + 1] != '(') continue;
    for (j = i; j < n && b[j] && j - i < (uint32_t)max - 1; j++) out[j - i] = (char)b[j];
    out[j - i] = 0;
    return num;
  }
  if (max) out[0] = 0;
  return -1;
}

/* endereco de um simbolo de funcao no mapa da troca; 0 se nao achou */
static uint64_t tk_no_mapa(const void* mapa, uint32_t size, const char* nome) {
  const struct mapa_hdr* h = (const struct mapa_hdr*)mapa;
  const struct mapa_ent* e;
  const char* nomes;
  uint32_t i;
  if (!mapa || size < sizeof(*h) || memcmp(h->magic, MAPA_MAGIC, 8)) return 0;
  e = (const struct mapa_ent*)(h + 1);
  nomes = (const char*)(e + h->n);
  for (i = 0; i < h->n; i++)
    if (e[i].kind == 'F' && e[i].nome < h->nomes && !strcmp(nomes + e[i].nome, nome)) return e[i].addr;
  return 0;
}

/* sodos_version no ELF (kernel do boot): endereco, se o codigo dela na
 * memoria e igual ao do arquivo (prova que este ELF e o que esta rodando). */
static uint64_t tk_no_elf(const uint8_t* b, uint32_t n, const char* nome) {
  const struct tk_ehdr* eh = (const struct tk_ehdr*)b;
  const struct tk_shdr* sh;
  int i, st = -1, txt = -1;
  if (eh->shoff + (uint64_t)eh->shnum * sizeof(struct tk_shdr) > n) return 0;
  sh = (const struct tk_shdr*)(b + eh->shoff);
  for (i = 0; i < eh->shnum; i++)
    if (sh[i].type == 2) st = i; /* SHT_SYMTAB */
  if (st < 0 || sh[st].link >= eh->shnum) return 0;
  for (i = 0; i < eh->shnum; i++)
    if (sh[i].type == 1 && (sh[i].flags & 4)) { /* PROGBITS executavel: .text */
      txt = i;
      break;
    }
  if (txt < 0) return 0;
  {
    const struct tk_sym* y = (const struct tk_sym*)(b + sh[st].offset);
    const char* str = (const char*)(b + sh[sh[st].link].offset);
    uint64_t m = sh[st].size / sizeof(struct tk_sym), k;
    for (k = 0; k < m; k++) {
      uint64_t a = y[k].value, off;
      if ((y[k].info & 15) != 2 || strcmp(str + y[k].name, nome)) continue;
      if (a < sh[txt].addr || a + y[k].size > sh[txt].addr + sh[txt].size || !y[k].size) return 0;
      off = sh[txt].offset + (a - sh[txt].addr);
      if (off + y[k].size > n) return 0;
      return memcmp((const void*)(uintptr_t)a, b + off, (size_t)y[k].size) ? 0 : a;
    }
  }
  return 0;
}

static int testkernel(const char* path, tk_log_fn log) {
  typedef int (*info_fn)(struct k_troca_info*);
  info_fn info = (info_fn)k_dl_sym(0, "k_troca_info", 0);
  struct k_troca_info ki;
  uint8_t* b = 0;
  int n, build_arq, i;
  char ver_arq[160], ver_mem[160];
  tk_log = log;
  tk_falhas = 0;

  /* info */
  memset(&ki, 0, sizeof(ki));
  if (!info || info(&ki) != 0 || ki.abi != TROCA_ABI || !ki.build) {
    tk_res(0, "info", "k_troca_info nao respondeu (kernel sem a troca?)");
    return tk_falhas;
  }
  tk_res(1, "info", "build %u no ar (boot %u, %u troca%s a quente)", ki.build, ki.build_boot, ki.geracao,
         ki.geracao == 1 ? "" : "s");
  if (!path || !path[0]) path = ki.geracao && ki.origem[0] ? ki.origem : "D:\\BOOT\\KERNEL.ELF";

  /* arquivo */
  n = k_fsize(path);
  if (n > 64) b = (uint8_t*)malloc((size_t)n + 16);
  if (!b || k_fload(path, (char*)b, n + 1) != n) { /* max = tamanho + 1, como o ler() do TROCA */
    tk_res(0, "arquivo", "nao consegui ler %s (%d bytes)", path, n);
    free(b);
    return tk_falhas;
  }
  {
    const struct tk_ehdr* eh = (const struct tk_ehdr*)b;
    int ok = !memcmp(eh->ident, "\x7f" "ELF", 4) && eh->ident[4] == 2 && eh->ident[5] == 1 && eh->type == 2 &&
             eh->machine == 62 && eh->entry >= 0x01000000ull && eh->entry < 0x80000000ull;
    tk_res(ok, "arquivo", "%s: %d bytes, ELF64 x86-64 executavel, entrada 0x%lx", path, n,
           (unsigned long)eh->entry);
  }

  /* grub */
  {
    const struct tk_ehdr* eh = (const struct tk_ehdr*)b;
    int mb = 0, rel = 0;
    uint32_t off;
    for (off = 0; off + 16 <= (uint32_t)n && off < 32768; off += 8) {
      const uint32_t* h = (const uint32_t*)(b + off);
      if (h[0] == 0xE85250D6u && (uint32_t)(h[0] + h[1] + h[2] + h[3]) == 0) {
        mb = 1;
        break;
      }
    }
    if (eh->shoff + (uint64_t)eh->shnum * sizeof(struct tk_shdr) <= (uint64_t)n) {
      const struct tk_shdr* sh = (const struct tk_shdr*)(b + eh->shoff);
      for (i = 0; i < eh->shnum; i++)
        if (sh[i].type == 4 || sh[i].type == 9) rel++; /* SHT_RELA, SHT_REL */
    }
    tk_res(mb && !rel, "grub", "cabecalho multiboot2 %s, %d secoes de relocacao visiveis", mb ? "ok" : "AUSENTE",
           rel);
  }

  /* versao */
  build_arq = tk_versao_em(b, (uint32_t)n, ver_arq, (int)sizeof(ver_arq));
  tk_res(build_arq == (int)ki.build, "versao", "arquivo: \"%s\" (build %d; no ar: %u)",
         ver_arq[0] ? ver_arq : "sem string de versao", build_arq, ki.build);

  /* codigo: o sodos_version() do kernel no ar */
  {
    uint64_t a = ki.geracao ? tk_no_mapa(ki.mapa, ki.mapa_size, "sodos_version")
                            : tk_no_elf(b, (uint32_t)n, "sodos_version");
    if (!a) {
      tk_res(0, "codigo", "sodos_version nao achada (%s)",
             ki.geracao ? "mapa da troca" : "o ELF nao e o kernel do boot");
    } else {
      const char* s = ((const char* (*)(void))(uintptr_t)a)();
      snprintf(ver_mem, sizeof(ver_mem), "%s", s ? s : "");
      tk_res(!strcmp(ver_mem, ver_arq), "codigo", "sodos_version() em 0x%lx: \"%s\"", (unsigned long)a, ver_mem);
    }
  }

  /* memoria */
  {
    uint32_t tam = 4u << 20, k, ruins = 0;
    uint32_t* p = (uint32_t*)k_malloc(tam);
    if (p) {
      for (k = 0; k < tam / 4; k++) p[k] = k * 2654435761u;
      for (k = 0; k < tam / 4; k++)
        if (p[k] != k * 2654435761u) ruins++;
      k_free(p);
    }
    tk_res(p && !ruins, "memoria", "k_malloc de 4 MB em 0x%lx, %u palavras erradas", (unsigned long)(uintptr_t)p,
           ruins);
  }

  /* disco */
  {
    static const char tmp[] = "D:\\TEMP\\TESTKERN.TMP";
    int tam = 65536, ok = 0, k;
    char* w = (char*)malloc((size_t)tam);
    char* r = (char*)malloc((size_t)tam + 16);
    if (w && r) {
      for (k = 0; k < tam; k++) w[k] = (char)(k * 31 + 7);
      k_mkdir("D:\\TEMP");
      if (k_fsave(tmp, w, tam) >= 0 && k_fload(tmp, r, tam + 1) == tam && !memcmp(w, r, (size_t)tam) &&
          k_fread(tmp, 40000, r, 100) == 100 && !memcmp(w + 40000, r, 100))
        ok = 1;
    }
    tk_res(ok, "disco", "%s: grava 64 KB, le inteiro e um trecho, compara", tmp);
    free(w);
    free(r);
  }

  /* tempo */
  {
    unsigned t0 = k_ms(), t1;
    int d = k_date(), t = k_time(), voltas = 0;
    do {
      k_yield();
      voltas++;
      t1 = k_ms();
    } while (t1 - t0 < 100 && voltas < 10000000);
    tk_res(t1 - t0 >= 100 && t1 - t0 < 5000 && d >= 20250101 && t >= 0 && t < 240000, "tempo",
           "100 ms com k_yield em %u ms (%d voltas), data %d hora %06d", t1 - t0, voltas, d, t);
  }

  /* pasta */
  {
    struct k_dirent* e = (struct k_dirent*)malloc(sizeof(struct k_dirent) * 256);
    int m = e ? k_dir("D:\\BOOT", e, 256) : -1, achou = 0;
    for (i = 0; i < m; i++)
      if (tk_ieq(e[i].name, "KERNEL.ELF")) achou = 1;
    tk_res(achou, "pasta", "k_dir(D:\\BOOT): %d entradas, KERNEL.ELF %s", m, achou ? "presente" : "AUSENTE");
    free(e);
  }

  free(b);
  return tk_falhas;
}

#ifndef TESTKERNEL_DENTRO_DO_TROCA
static void tk_print(const char* linha) { printf("%s\n", linha); }

int main(int argc, char** argv) {
  int f;
  printf("TESTKERNEL: confere o kernel no ar\n");
  f = testkernel(argc > 1 ? argv[1] : 0, tk_print);
  if (f) printf(f == 1 ? "1 teste falhou.\n" : "%d testes falharam.\n", f);
  else printf("Todos os testes passaram.\n");
  return f ? 1 : 0;
}
#endif
