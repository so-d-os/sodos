#include "shell.h"
#include "drives.h"
#include "env.h"
#include "module.h"

/* MOVE / MV origem destino [/Y]
 *
 * No mesmo disco so troca a entrada de diretorio (drives_rename): arquivo ou
 * pasta inteira, sem copiar os dados. Entre unidades (ou numa unidade que nao
 * renomeia) chama o XCOPY com /M, que apaga cada arquivo depois de gravar a
 * copia e tira as pastas que ficaram vazias. O MOVE nao espera o XCOPY: no
 * Command do WIN o .EXE vira tarefa propria, entao quem apaga e ele.
 *
 * destino pasta que existe: vai para dentro com o mesmo nome.
 * destino que nao existe:   novo nome (arquivo ou pasta).
 * /Y sobrescreve sem perguntar (SET COPYCMD=/Y tambem). */

struct mv_glob {
  char dst[DRV_PATH + 4];   /* pasta de destino, "L:\..." */
  int yes;
  int all;
  int stop;
  int moved;
  int errors;
};

static int mv_len(const char* s) {
  int n = 0;
  while (s[n]) n++;
  return n;
}

static void mv_cat(char* dst, int max, const char* src) {
  int i = mv_len(dst);
  while (*src && i < max - 1) dst[i++] = *src++;
  dst[i] = 0;
}

/* "L:\" + nome da raiz, como o path_parse devolve. */
static void mv_full(char* out, int max, char letter, const char* name) {
  out[0] = letter;
  out[1] = ':';
  out[2] = '\\';
  out[3] = 0;
  mv_cat(out, max, name);
}

static void mv_join(char* out, int max, const char* dir, const char* leaf) {
  int n;
  out[0] = 0;
  mv_cat(out, max, dir);
  n = mv_len(out);
  if (n > 0 && out[n - 1] != '\\') mv_cat(out, max, "\\");
  mv_cat(out, max, leaf);
}

static const char* mv_leaf(const char* p) {
  const char* leaf = p;
  for (; *p; p++)
    if (*p == '\\' || *p == '/' || *p == ':') leaf = p + 1;
  return leaf;
}

static int mv_wild(const char* s) {
  for (; *s; s++)
    if (*s == '*' || *s == '?') return 1;
  return 0;
}

static int mv_same(const char* a, const char* b) {
  for (; *a && *b; a++, b++) {
    char x = *a, y = *b;
    if (x >= 'a' && x <= 'z') x = (char)(x - 32);
    if (y >= 'a' && y <= 'z') y = (char)(y - 32);
    if (x != y) return 0;
  }
  return *a == *b;
}

/* b fica dentro da pasta a? ("D:\SRC" e "D:\SRC\BAK") */
static int mv_inside(const char* a, const char* b) {
  int n = mv_len(a), i;
  for (i = 0; i < n; i++) {
    char x = a[i], y = b[i];
    if (x >= 'a' && x <= 'z') x = (char)(x - 32);
    if (y >= 'a' && y <= 'z') y = (char)(y - 32);
    if (x != y) return 0;
  }
  return b[n] == '\\';
}

/* 1 = pasta (ou raiz), 0 = arquivo, -1 = nao existe. */
static int mv_kind(char letter, const char* name) {
  struct dir_item_long e;
  char full[DRV_PATH + 4];
  if (!name[0]) return 1;
  mv_full(full, (int)sizeof(full), letter, name);
  if (drives_entry(full, &e) != 0) return -1;
  return e.dir ? 1 : 0;
}

/* 1 = pode sobrescrever. all/stop vem do "Todos"/"Cancelar". */
static int mv_ask(const char* path, int* all, int* stop) {
  int c;
  if (*all) return 1;
  puts_k("Sobrescrever ");
  puts_k(path);
  puts_k("? (Sim/Nao/Todos/Cancelar) ");
  do c = shell_get_char(); while (c == 0);
  putc((char)c);
  putc('\n');
  if (c == 't' || c == 'T' || c == 'a' || c == 'A') {
    *all = 1;
    return 1;
  }
  if (c == 's' || c == 'S' || c == 'y' || c == 'Y') return 1;
  if (c == 'n' || c == 'N') return 0;
  *stop = 1;
  return 0;
}

static void mv_err(int rc, const char* from) {
  puts_k("nao moveu ");
  puts_k(from);
  puts_k(": ");
  if (rc == -1) puts_k("nao existe (origem ou pasta do destino)\n");
  else if (rc == -2) puts_k("nome invalido, disco cheio ou pasta para dentro dela mesma\n");
  else if (rc == -3) puts_k("o destino e uma pasta que ja existe\n");
  else if (rc == -4) puts_k("somente leitura ou erro de disco\n");
  else puts_k("erro\n");
}

/* Entre unidades: o XCOPY copia e apaga (/M). */
static int mv_xcopy(const char* src, const char* dst, int is_dir, int yes) {
  char path[DRV_PATH];
  char line[2 * DRV_PATH + 48];
  if (mod_find_exe("XCOPY.EXE", path, (int)sizeof(path)) != 0) {
    puts_k("MOVE entre unidades precisa do XCOPY.EXE (PATH)\n");
    return 1;
  }
  line[0] = 0;
  mv_cat(line, (int)sizeof(line), "XCOPY \"");
  mv_cat(line, (int)sizeof(line), src);
  mv_cat(line, (int)sizeof(line), "\" \"");
  mv_cat(line, (int)sizeof(line), dst);
  mv_cat(line, (int)sizeof(line), "\" /M");
  if (is_dir) mv_cat(line, (int)sizeof(line), " /E /I");
  if (yes) mv_cat(line, (int)sizeof(line), " /Y");
  return shell_exec_quiet(line);
}

static int mv_one_glob(const char* path, const char* shown, void* ctx) {
  struct mv_glob* g = (struct mv_glob*)ctx;
  struct dir_item_long e;
  char to[DRV_PATH + 4];
  int rc;
  (void)shown;
  if (shell_break()) {
    g->stop = 1;
    return 1;
  }
  mv_join(to, (int)sizeof(to), g->dst, mv_leaf(path));
  if (drives_entry(to, &e) == 0) {
    if (e.dir) {
      puts_k("pulado ");
      puts_k(path);
      puts_k(": existe uma pasta com o mesmo nome no destino\n");
      g->errors++;
      return 0;
    }
    if (!g->yes && !mv_ask(to, &g->all, &g->stop)) return g->stop;
  }
  rc = drives_rename(path, to);
  if (rc != 0) {
    mv_err(rc, path);
    g->errors++;
    return 0;
  }
  puts_k(path);
  puts_k(" -> ");
  puts_k(to);
  putc('\n');
  g->moved++;
  return 0;
}

int cmd_mv(int argc, char** argv) {
  const char* a_src = 0;
  const char* a_dst = 0;
  char L1, L2;
  char n1[DRV_PATH];
  char n2[DRV_PATH];
  char from[DRV_PATH + 4];
  char to[DRV_PATH + 4];
  int yes = 0, i, kind_src, kind_dst, rc;

  for (i = 1; i < argc; i++) {
    const char* a = argv[i];
    if (a[0] == '/' && (a[1] == 'y' || a[1] == 'Y') && a[2] == 0) yes = 1;
    else if (a[0] == '/' && a[1] == '-' && (a[2] == 'y' || a[2] == 'Y') && a[3] == 0) yes = 0;
    else if (a[0] == '/' && a[1] == '?') a_src = 0, i = argc;
    else if (!a_src) a_src = a;
    else if (!a_dst) a_dst = a;
    else {
      puts_k("parametros demais\n");
      return 1;
    }
  }
  if (!a_src || !a_dst) {
    puts_k("Uso: move origem destino [/Y]     (mv tambem)\n");
    puts_k("  origem   arquivo, pasta ou mascara (* e ?)\n");
    puts_k("  destino  pasta (vai para dentro) ou novo nome\n");
    puts_k("  /Y       sobrescreve sem perguntar (ou SET COPYCMD=/Y)\n");
    puts_k("No mesmo disco so troca o nome; entre unidades usa o XCOPY /M.\n");
    puts_k("Ex.: move D:\\TEMP\\A.TXT D:\\DOCS   move D:\\SRC U:\\BAK\n");
    return 1;
  }
  {
    const char* cc = env_get("COPYCMD");
    int asked = 0;
    for (i = 1; i < argc; i++)
      if (argv[i][0] == '/' && (argv[i][1] == 'y' || argv[i][1] == 'Y' || argv[i][1] == '-')) asked = 1;
    if (!asked && cc && cc[0] == '/' && (cc[1] == 'y' || cc[1] == 'Y')) yes = 1;
  }

  path_parse(a_src, &L1, n1, (int)sizeof(n1));
  path_parse(a_dst, &L2, n2, (int)sizeof(n2));
  if (!n1[0]) {
    puts_k("origem invalida (a raiz nao se move)\n");
    return 1;
  }
  if (!drives_is_mounted(L1)) {
    puts_k("origem nao montada\n");
    return 1;
  }
  if (!drives_is_mounted(L2)) {
    puts_k("destino nao montado. Use: mount ");
    putc(L2);
    puts_k(":\n");
    return 1;
  }
  mv_full(from, (int)sizeof(from), L1, n1);
  kind_dst = mv_kind(L2, n2);

  /* Mascara: cada arquivo para dentro da pasta de destino. */
  if (mv_wild(mv_leaf(n1))) {
    struct mv_glob g;
    if (kind_dst != 1) {
      puts_k("com * ou ? o destino tem de ser uma pasta que existe\n");
      return 1;
    }
    mv_full(to, (int)sizeof(to), L2, n2);
    if (L1 != L2) return mv_xcopy(from, to, 0, yes);
    g.dst[0] = 0;
    mv_cat(g.dst, (int)sizeof(g.dst), to);
    g.yes = yes;
    g.all = 0;
    g.stop = 0;
    g.moved = 0;
    g.errors = 0;
    rc = drives_glob(from, mv_one_glob, &g);
    if (rc == -1) {
      puts_k("arquivo nao encontrado\n");
      return 1;
    }
    if (rc == -2) {
      puts_k("pasta ou unidade invalida\n");
      return 1;
    }
    if (g.moved == 0 && g.errors == 0 && !g.stop) {
      /* a unidade nao renomeia: o XCOPY faz */
      return mv_xcopy(from, to, 0, yes);
    }
    {
      char num[12];
      uint32_to_string((uint32_t)g.moved, num, (int)sizeof(num));
      puts_k(num);
      puts_k(" arquivo(s) movido(s)\n");
    }
    return g.errors || g.stop ? 1 : 0;
  }

  kind_src = mv_kind(L1, n1);
  if (kind_src < 0) {
    puts_k("arquivo ou pasta nao encontrado: ");
    puts_k(from);
    putc('\n');
    return 1;
  }
  if (kind_dst == 1) {
    char dir[DRV_PATH + 4];
    mv_full(dir, (int)sizeof(dir), L2, n2);
    mv_join(to, (int)sizeof(to), dir, mv_leaf(n1));
  } else {
    mv_full(to, (int)sizeof(to), L2, n2);
  }
  if (mv_same(from, to)) {
    puts_k("origem e destino sao o mesmo\n");
    return 1;
  }
  if (kind_src == 1 && mv_inside(from, to)) {
    puts_k("nao da para mover uma pasta para dentro dela mesma\n");
    return 1;
  }

  if (L1 != L2) return mv_xcopy(from, to, kind_src == 1, yes);

  {
    struct dir_item_long e;
    if (drives_entry(to, &e) == 0) {
      int all = 0, stop = 0;
      if (e.dir || kind_src == 1) {
        puts_k("o destino ja existe: ");
        puts_k(to);
        putc('\n');
        return 1;
      }
      if (!yes && !mv_ask(to, &all, &stop)) return 1;
    }
  }
  rc = drives_rename(from, to);
  if (rc == -5 || rc == -7) return mv_xcopy(from, to, kind_src == 1, yes);
  if (rc != 0) {
    mv_err(rc, from);
    return 1;
  }
  puts_k(from);
  puts_k(" -> ");
  puts_k(to);
  putc('\n');
  return 0;
}
