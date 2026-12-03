#include "shell.h"
#include "drives.h"
#include "mm.h"

/*
 * copy origem destino
 * copy a+b+c destino      junta os arquivos no destino
 * copy a + b destino      (o + pode vir separado)
 * copy a+b                acrescenta b ao fim de a, como no DOS
 *
 * A copia vai aos pedacos de COPY_CHUNK: le com file_read_at e grava no
 * lugar com file_write_at, entao o tamanho do arquivo nao depende da memoria.
 * Unidades que nao gravam no meio do arquivo (FAT16 do fat.c, Z: em RAM:
 * file_write_at devolve -9) recebem o arquivo inteiro de uma vez, como antes.
 */
#define COPY_CHUNK (4u * 1024u * 1024u)
#define COPY_SRC_MAX 16

static void copy_name(char* dst, int max, const char* src) {
  int i = 0;
  if (max < 1) return;
  while (src[i] && i < max - 1) {
    dst[i] = src[i];
    i++;
  }
  dst[i] = '\0';
}

static int name_len(const char* s) {
  int n = 0;
  while (s[n]) n++;
  return n;
}

static char up(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }

/* Mesmo arquivo? (letra + caminho desde a raiz, sem diferenca de caixa) */
static int same_file(const char* a, const char* b) {
  char la, lb;
  char na[DRV_PATH], nb[DRV_PATH];
  int i;
  path_parse(a, &la, na, (int)sizeof(na));
  path_parse(b, &lb, nb, (int)sizeof(nb));
  if (up(la) != up(lb)) return 0;
  for (i = 0; na[i] || nb[i]; i++)
    if (up(na[i]) != up(nb[i])) return 0;
  return 1;
}

static void put_num(uint32_t n) {
  char num[16];
  uint32_to_string(n, num, (int)sizeof(num));
  puts_k(num);
}

/* Le src inteiro e grava em dst a partir de *off (file_write_at). 0 ok. */
static int stream_one(const char* src, uint32_t size, const char* dst, uint32_t* off, char* buf) {
  uint32_t pos = 0;
  while (pos < size) {
    uint32_t want = size - pos;
    int r;
    if (want > COPY_CHUNK) want = COPY_CHUNK;
    r = file_read_at(src, pos, buf, (int)want);
    if (r <= 0) {
      puts_k("erro lendo ");
      puts_k(src);
      puts_k("\n");
      return -1;
    }
    if (file_write_at(dst, *off, buf, r, ~0u) != 0) {
      puts_k("erro gravando ");
      puts_k(dst);
      puts_k(" (disco cheio?)\n");
      return -1;
    }
    pos += (uint32_t)r;
    *off += (uint32_t)r;
  }
  return 0;
}

/* Unidade sem gravacao no meio: monta tudo na memoria e grava uma vez. */
static int whole_copy(char** srcs, uint32_t* sizes, int first, int nsrc, const char* dst,
                      uint32_t keep, uint32_t total) {
  char* buf;
  uint32_t off = 0;
  int i;
  buf = (char*)umalloc_owned(total + 2u, 0);
  if (!buf) {
    puts_k("sem memoria (esta unidade grava o arquivo inteiro de uma vez)\n");
    return -1;
  }
  if (keep) {
    /* modo de acrescentar: o conteudo atual do destino vem primeiro */
    if (file_read_at(dst, 0, buf, (int)keep) != (int)keep) {
      puts_k("erro lendo ");
      puts_k(dst);
      puts_k("\n");
      ufree(buf);
      return -1;
    }
    off = keep;
  }
  for (i = first; i < nsrc; i++) {
    if (sizes[i] && file_read_at(srcs[i], 0, buf + off, (int)sizes[i]) != (int)sizes[i]) {
      puts_k("erro lendo ");
      puts_k(srcs[i]);
      puts_k("\n");
      ufree(buf);
      return -1;
    }
    off += sizes[i];
  }
  if (file_save(dst, buf, (int)off) != 0) {
    puts_k("nao copiou\n");
    ufree(buf);
    return -1;
  }
  ufree(buf);
  return 0;
}

static void usage(void) {
  puts_k("Uso: copy origem destino\n");
  puts_k("     copy a+b[+c...] destino   junta os arquivos\n");
  puts_k("     copy a+b                  acrescenta b ao fim de a\n");
  puts_k("Ex.: copy c:hello.asm d:\n");
}

int cmd_copy(int argc, char** argv) {
  char* srcs[COPY_SRC_MAX];
  uint32_t sizes[COPY_SRC_MAX];
  int nsrc = 0;
  const char* dest = 0;
  int more = 1; /* o proximo argumento ainda e origem (comeco ou depois de +) */
  int append = 0;
  int first = 0;
  char dst_letter;
  char dst_name[DRV_PATH];
  char dest_path[DRV_PATH + 4];
  struct dir_item probe;
  uint64_t total64 = 0;
  uint32_t keep = 0;
  uint32_t off = 0;
  uint32_t total;
  char* buf;
  int i, rc;

  /* Origens separadas por '+', no mesmo argumento ou em argumentos soltos. */
  for (i = 1; i < argc; i++) {
    char* t = argv[i];
    int k = 0;
    int ends_plus;
    if (t[0] == '/' && (up(t[1]) == 'B' || up(t[1]) == 'A' || up(t[1]) == 'Y' || up(t[1]) == 'V') &&
        t[2] == '\0')
      continue; /* opcoes do DOS: sem efeito aqui */
    if (!more && t[0] != '+') {
      if (dest) {
        puts_k("argumentos demais\n");
        usage();
        return 1;
      }
      dest = t;
      continue;
    }
    ends_plus = name_len(t) > 0 && t[name_len(t) - 1] == '+';
    /* divide no proprio argumento: cada '+' vira o fim de um nome */
    while (t[k]) {
      while (t[k] == '+') t[k++] = '\0';
      if (!t[k]) break;
      if (nsrc >= COPY_SRC_MAX) {
        puts_k("origens demais (maximo 16)\n");
        return 1;
      }
      srcs[nsrc++] = t + k;
      while (t[k] && t[k] != '+') k++;
    }
    more = ends_plus;
  }

  if (nsrc == 0 || (nsrc == 1 && !dest)) {
    usage();
    return 1;
  }

  /* Cada origem existe? */
  for (i = 0; i < nsrc; i++) {
    char L;
    char nm[DRV_PATH];
    int n;
    path_parse(srcs[i], &L, nm, (int)sizeof(nm));
    if (nm[0] == '\0') {
      puts_k("origem invalida: ");
      puts_k(srcs[i]);
      puts_k("\n");
      return 1;
    }
    if (!drives_is_mounted(L)) {
      puts_k("origem nao montada: ");
      puts_k(srcs[i]);
      puts_k("\n");
      return 1;
    }
    n = file_size(srcs[i]);
    if (n < 0 || drives_items(srcs[i], &probe, 1) >= 0) {
      puts_k("arquivo nao encontrado: ");
      puts_k(srcs[i]);
      puts_k("\n");
      return 1;
    }
    sizes[i] = (uint32_t)n;
    total64 += (uint32_t)n;
  }

  /* copy a+b sem destino: acrescenta ao primeiro */
  if (!dest) {
    dest = srcs[0];
    append = 1;
    first = 1;
  }

  path_parse(dest, &dst_letter, dst_name, (int)sizeof(dst_name));
  /* Destino que e pasta (".", "temp", "d:", "u:\\src"): grava la dentro com o
   * nome da (primeira) origem. */
  if (!append && (dst_name[0] == '\0' || drives_items(dest, &probe, 1) >= 0)) {
    char sl;
    char sn[DRV_PATH];
    int len = name_len(dst_name);
    const char* base;
    path_parse(srcs[0], &sl, sn, (int)sizeof(sn));
    base = sn + name_len(sn);
    while (base > sn && base[-1] != '\\') base--;
    if (len > 0 && len < (int)sizeof(dst_name) - 1) dst_name[len++] = '\\';
    copy_name(dst_name + len, (int)sizeof(dst_name) - len, base);
  }
  if (!drives_is_mounted(dst_letter)) {
    puts_k("destino nao montado. Use: mount D:\n");
    return 1;
  }

  /* dst_name ja vem da raiz: o \\ impede o file_save de somar a pasta atual de novo. */
  dest_path[0] = dst_letter;
  dest_path[1] = ':';
  dest_path[2] = '\\';
  copy_name(dest_path + 3, (int)sizeof(dest_path) - 3, dst_name);

  for (i = first; i < nsrc; i++) {
    if (same_file(srcs[i], dest_path)) {
      if (append || nsrc > 1)
        puts_k("o destino tambem e uma das origens: use copy a+b sem destino para acrescentar a a\n");
      else
        puts_k("o arquivo nao pode ser copiado sobre ele mesmo\n");
      return 1;
    }
  }

  if (append) keep = sizes[0];
  if (total64 > 0x7FF00000ull) {
    puts_k("grande demais: o destino passaria de 2 GB\n");
    return 1;
  }
  total = (uint32_t)total64;

  buf = (char*)umalloc_owned(COPY_CHUNK, 0);
  if (!buf) {
    puts_k("sem memoria\n");
    return 1;
  }

  /* Destino pronto para receber os pedacos: novo (vazio) ou o atual, no fim. */
  if (!append && file_save(dest_path, "", 0) != 0) {
    puts_k("nao copiou: nao criou ");
    puts_k(dest_path);
    puts_k("\n");
    ufree(buf);
    return 1;
  }
  off = keep;
  rc = file_write_at(dest_path, off, buf, 0, ~0u);
  if (rc == -9) {
    ufree(buf);
    if (whole_copy(srcs, sizes, first, nsrc, dest_path, keep, total) != 0) return 1;
  } else if (rc != 0) {
    puts_k("nao copiou: o destino recusou a gravacao\n");
    ufree(buf);
    return 1;
  } else {
    for (i = first; i < nsrc; i++) {
      if (stream_one(srcs[i], sizes[i], dest_path, &off, buf) != 0) {
        ufree(buf);
        return 1;
      }
    }
    ufree(buf);
  }

  puts_k(append ? "acrescentado a " : "copiado ");
  puts_k(dest_path);
  puts_k(" (");
  put_num(total - (append ? keep : 0));
  puts_k(" bytes");
  if (nsrc - first > 1) {
    puts_k(", ");
    put_num((uint32_t)(nsrc - first));
    puts_k(" arquivos");
  }
  puts_k(")\n");
  return 0;
}
