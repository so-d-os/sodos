/* untar.c - UNTAR.EXE: extrai um .tar (ustar/GNU, sem compressao) numa pasta.
 *   CC UNTAR.C
 *   UNTAR D:\APPS\FIREFOX D:\TEMP\FIREFOX.TAR
 *   UNTAR D:\APPS\FIREFOX D:\TEMP\FIREFOX.000     partes .000, .001, ... (uma
 *                                                 so sequencia, como o split)
 *   UNTAR -t D:\TEMP\FIREFOX.000                  so lista
 *
 * Feito para os pacotes do STARTUP.BAT (src13/tools/mkpacote.sh): o tar e
 * cortado em partes de 128 MB porque o WGET guarda o arquivo na memoria e o
 * k_fsize do SODOS e int. O UNTAR le as partes por k_fread (sem carregar a
 * parte inteira) e grava cada arquivo com k_fsave, criando as pastas.
 *
 * Entende: arquivo ('0' e '\0'), pasta ('5'), nome longo do GNU ('L'), path=
 * do pax ('x'), prefixo do ustar. Links ('1', '2') e o resto sao pulados com
 * aviso (o mkpacote.sh usa tar -h, que segue os links). Recusa caminhos com
 * ".." ou absolutos. Arquivo de ate 1 GB (vai inteiro para a memoria). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <so.h>

#define PATH_N 512
#define PARTS_MAX 64
#define FILE_MAX (1024 * 1024 * 1024)

static char g_part[PARTS_MAX][PATH_N];
static unsigned g_psize[PARTS_MAX];
static int g_nparts;
static unsigned long long g_pos; /* posicao na sequencia de partes */
static unsigned long long g_total;

/* NOME.000 -> acha .001, .002 ... enquanto existirem */
static int open_parts(const char* first) {
  int n = (int)strlen(first);
  g_nparts = 0;
  g_total = 0;
  if (n >= 4 && strcmp(first + n - 4, ".000") == 0) {
    int i;
    for (i = 0; i < PARTS_MAX; i++) {
      int sz;
      snprintf(g_part[i], PATH_N, "%.*s.%03d", n - 4, first, i);
      sz = k_fsize(g_part[i]);
      if (sz < 0) break;
      g_psize[i] = (unsigned)sz;
      g_total += (unsigned)sz;
      g_nparts++;
    }
  } else {
    int sz = k_fsize(first);
    if (sz >= 0) {
      snprintf(g_part[0], PATH_N, "%s", first);
      g_psize[0] = (unsigned)sz;
      g_total = (unsigned)sz;
      g_nparts = 1;
    }
  }
  return g_nparts;
}

/* le len bytes da sequencia a partir de g_pos; 0 ok, -1 acabou/erro */
static int seq_read(char* dst, unsigned len) {
  while (len) {
    unsigned long long base = 0;
    int i;
    for (i = 0; i < g_nparts; i++) {
      if (g_pos < base + g_psize[i]) break;
      base += g_psize[i];
    }
    if (i == g_nparts) return -1;
    {
      unsigned off = (unsigned)(g_pos - base);
      unsigned take = g_psize[i] - off;
      int got;
      if (take > len) take = len;
      if (take > (4u << 20)) take = 4u << 20;
      got = k_fread(g_part[i], off, dst, (int)take);
      if (got <= 0) return -1;
      dst += got;
      len -= (unsigned)got;
      g_pos += (unsigned)got;
    }
  }
  return 0;
}

static unsigned long long octal(const char* p, int n) {
  unsigned long long v = 0;
  int i = 0;
  if ((unsigned char)p[0] & 0x80) { /* base 256 do GNU */
    v = (unsigned char)p[0] & 0x7F;
    for (i = 1; i < n; i++) v = (v << 8) | (unsigned char)p[i];
    return v;
  }
  while (i < n && (p[i] == ' ' || p[i] == 0)) i++;
  for (; i < n && p[i] >= '0' && p[i] <= '7'; i++) v = v * 8 + (unsigned)(p[i] - '0');
  return v;
}

static int zero_block(const char* b) {
  int i;
  for (i = 0; i < 512; i++)
    if (b[i]) return 0;
  return 1;
}

/* tira "./" e "/" do comeco; recusa ".." */
static int clean_name(char* s) {
  char* r = s;
  int n;
  while (r[0] == '.' && r[1] == '/') r += 2;
  while (r[0] == '/') r++;
  if (r != s) memmove(s, r, strlen(r) + 1);
  n = (int)strlen(s);
  while (n > 0 && s[n - 1] == '/') s[--n] = 0;
  if (!s[0] || strcmp(s, ".") == 0) return 0;
  if (strcmp(s, "..") == 0 || strncmp(s, "../", 3) == 0 || strstr(s, "/../") ||
      (n >= 3 && strcmp(s + n - 3, "/..") == 0) || strchr(s, ':') || strchr(s, '\\'))
    return -1;
  return 1;
}

static char g_dest[PATH_N];
static char g_lastdir[PATH_N];

/* cria dest\a\b\... para o caminho rel (com '/'), ate o ultimo '/' se
 * upto_parent, ou inteiro */
static int make_dirs(const char* rel, int upto_parent) {
  char path[PATH_N];
  int n = snprintf(path, PATH_N, "%s", g_dest);
  int stop = (int)strlen(rel);
  int i;
  if (upto_parent) {
    const char* sl = strrchr(rel, '/');
    if (!sl) return 0;
    stop = (int)(sl - rel);
  }
  if (n + 1 + stop >= PATH_N) return -1;
  {
    char want[PATH_N];
    snprintf(want, PATH_N, "%s\\%.*s", g_dest, stop, rel);
    for (i = 0; want[i]; i++)
      if (want[i] == '/') want[i] = '\\';
    if (strcmp(want, g_lastdir) == 0) return 0;
    for (i = 0; i <= stop; i++) {
      if (i == stop || rel[i] == '/') {
        path[n] = '\\';
        memcpy(path + n + 1, rel, (size_t)i);
        path[n + 1 + i] = 0;
        {
          int j;
          for (j = n + 1; path[j]; j++)
            if (path[j] == '/') path[j] = '\\';
        }
        if (k_mkdir(path) < 0) {
          printf("UNTAR: nao criou a pasta %s\n", path);
          return -1;
        }
      }
    }
    snprintf(g_lastdir, PATH_N, "%s", want);
  }
  return 0;
}

static void usage(void) {
  printf("UNTAR pasta arquivo.tar      extrai na pasta (cria as que faltam)\n");
  printf("UNTAR pasta arquivo.000      partes .000, .001, ... em sequencia\n");
  printf("UNTAR -t arquivo.tar         so lista\n");
}

int main(int argc, char** argv) {
  const char* src;
  int list = 0;
  char hdr[512];
  char longname[PATH_N];
  char name[PATH_N];
  int have_long = 0;
  int files = 0, dirs = 0, skipped = 0, errors = 0;
  unsigned long long bytes = 0;
  unsigned t0 = k_ms();

  if (argc == 3 && strcmp(argv[1], "-t") == 0) {
    list = 1;
    src = argv[2];
  } else if (argc == 3) {
    snprintf(g_dest, PATH_N, "%s", argv[1]);
    src = argv[2];
  } else {
    usage();
    return 1;
  }
  {
    int n = (int)strlen(g_dest);
    while (n > 3 && (g_dest[n - 1] == '\\' || g_dest[n - 1] == '/')) g_dest[--n] = 0;
  }
  if (!open_parts(src)) {
    printf("UNTAR: nao achou %s\n", src);
    return 1;
  }
  printf("UNTAR: %s (%d parte%s, %u MB)\n", src, g_nparts, g_nparts == 1 ? "" : "s",
         (unsigned)(g_total >> 20));
  if (!list) {
    /* a propria pasta de destino (e as de cima) */
    char tmp[PATH_N];
    int i;
    snprintf(tmp, PATH_N, "%s", g_dest);
    for (i = 3; tmp[i]; i++) {
      if (tmp[i] == '\\') {
        tmp[i] = 0;
        k_mkdir(tmp);
        tmp[i] = '\\';
      }
    }
    if (k_mkdir(g_dest) < 0) {
      printf("UNTAR: nao criou %s\n", g_dest);
      return 1;
    }
  }
  g_pos = 0;
  for (;;) {
    unsigned long long size;
    int type, ok;
    if (seq_read(hdr, 512) != 0) break;
    if (zero_block(hdr)) break;
    {
      unsigned sum = 0, want = (unsigned)octal(hdr + 148, 8);
      int i;
      for (i = 0; i < 512; i++) sum += (i >= 148 && i < 156) ? ' ' : (unsigned char)hdr[i];
      if (sum != want) {
        printf("UNTAR: cabecalho estragado em %llu (o arquivo esta completo?)\n", g_pos - 512);
        return 1;
      }
    }
    size = octal(hdr + 124, 12);
    type = hdr[156];
    if (type == 'L' || type == 'x') {
      /* nome longo (GNU) ou pax: o dado e o nome / os registros */
      unsigned long long pad = (size + 511) & ~511ull;
      char* d;
      if (pad > (1u << 20)) {
        printf("UNTAR: cabecalho longo demais\n");
        return 1;
      }
      d = (char*)malloc((size_t)pad + 1);
      if (!d || seq_read(d, (unsigned)pad) != 0) {
        printf("UNTAR: arquivo cortado\n");
        return 1;
      }
      d[size] = 0;
      if (type == 'L') {
        snprintf(longname, PATH_N, "%s", d);
        have_long = 1;
      } else {
        /* registros "NN chave=valor\n" */
        char* p = d;
        while (p < d + size) {
          int rl = atoi(p);
          char* kv = strchr(p, ' ');
          if (rl <= 0 || !kv || kv >= p + rl) break;
          kv++;
          if (strncmp(kv, "path=", 5) == 0) {
            int vl = (int)(p + rl - 1 - (kv + 5));
            if (vl > 0 && vl < PATH_N) {
              memcpy(longname, kv + 5, (size_t)vl);
              longname[vl] = 0;
              have_long = 1;
            }
          }
          p += rl;
        }
      }
      free(d);
      continue;
    }
    if (have_long) {
      snprintf(name, PATH_N, "%s", longname);
      have_long = 0;
    } else if (memcmp(hdr + 257, "ustar", 5) == 0 && hdr[345]) {
      snprintf(name, PATH_N, "%.155s/%.100s", hdr + 345, hdr);
    } else {
      snprintf(name, PATH_N, "%.100s", hdr);
    }
    ok = clean_name(name);
    if (ok < 0) {
      printf("UNTAR: caminho recusado: %s\n", name);
      errors++;
    }
    if (type == '5') {
      if (ok > 0 && !list) {
        if (make_dirs(name, 0) == 0) dirs++;
        else errors++;
      }
      g_pos += (size + 511) & ~511ull;
      continue;
    }
    if (type != '0' && type != 0 && type != '7') {
      if (ok > 0) printf("UNTAR: pulado (tipo %c): %s\n", type, name);
      skipped++;
      g_pos += (size + 511) & ~511ull;
      continue;
    }
    if (ok <= 0) {
      g_pos += (size + 511) & ~511ull;
      continue;
    }
    if (list) {
      printf("%10llu  %s\n", size, name);
      files++;
      bytes += size;
      g_pos += (size + 511) & ~511ull;
      continue;
    }
    if (size > FILE_MAX) {
      printf("UNTAR: %s tem %llu MB (max 1024)\n", name, size >> 20);
      errors++;
      g_pos += (size + 511) & ~511ull;
      continue;
    }
    {
      char out[PATH_N];
      char* data;
      unsigned long long next = g_pos + ((size + 511) & ~511ull);
      int i;
      if (make_dirs(name, 1) != 0) {
        errors++;
        g_pos = next;
        continue;
      }
      if (snprintf(out, PATH_N, "%s\\%s", g_dest, name) >= PATH_N) {
        printf("UNTAR: caminho longo demais: %s\n", name);
        errors++;
        g_pos = next;
        continue;
      }
      for (i = 0; out[i]; i++)
        if (out[i] == '/') out[i] = '\\';
      data = (char*)malloc((size_t)size + 1);
      if (!data) {
        printf("UNTAR: sem memoria para %s (%llu MB)\n", name, size >> 20);
        return 1;
      }
      if (size && seq_read(data, (unsigned)size) != 0) {
        printf("UNTAR: arquivo cortado em %s (falta uma parte?)\n", name);
        free(data);
        return 1;
      }
      if (k_fsave(out, data, (int)size) < 0) {
        printf("UNTAR: nao gravou %s (disco cheio?)\n", out);
        errors++;
      } else {
        files++;
        bytes += size;
      }
      free(data);
      g_pos = next;
      if (files % 250 == 0)
        printf("  %d arquivos, %u MB\n", files, (unsigned)(bytes >> 20));
    }
  }
  printf("UNTAR: %d arquivos (%u MB), %d pastas, %d pulados, %d erros, %u s\n", files,
         (unsigned)(bytes >> 20), dirs, skipped, errors, (k_ms() - t0) / 1000);
  return errors ? 1 : 0;
}
