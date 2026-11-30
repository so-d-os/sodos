/* BUILDNUM.C - o tools/mkversion.sh --kernel do SODOS (sem sh nem git).
 *
 * Roda na pasta src13 (o KBUILD.BAT faz cd para la), antes de compilar:
 *   - le kernel\BUILD (ultimo build), soma 1 e grava de volta;
 *   - grava kernel\version.h com esse numero, a data do RTC e o commit que
 *     ja estava no version.h (o SODOS nao tem git para saber o commit).
 *
 * Compilar (na VM):
 *   c_compiler/build/cc -c ../develop/kbuild/BUILDNUM.C -o build/buildnum.obj
 *   c_compiler/build/link /out:../develop/kbuild/BUILDNUM.EXE out/CRT0.OBJ ...
 * (ver README.md desta pasta). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define BUILD_F "kernel\\BUILD"
#define HDR_F "kernel\\version.h"
#define VER_F "kernel\\VERSION"

static char hdr[4096];

/* valor entre aspas de "#define NOME "valor"" no version.h antigo */
static void old_define(const char* name, char* out, int max, const char* def) {
  char key[64];
  const char* p;
  int n = 0;
  strcpy(out, def);
  sprintf(key, "#define %s \"", name);
  p = strstr(hdr, key);
  if (!p) return;
  p += strlen(key);
  while (*p && *p != '"' && n < max - 1) out[n++] = *p++;
  out[n] = 0;
}

static void trim(char* s) {
  int n = (int)strlen(s);
  while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ')) s[--n] = 0;
}

int main(void) {
  FILE* f;
  char line[64], ver[32], git[64], commit[80], when[32];
  long n = 0;
  time_t t;
  struct tm* tm;
  int hl = 0;

  f = fopen(BUILD_F, "r");
  if (f) {
    if (fgets(line, sizeof line, f)) n = atol(line);
    fclose(f);
  }
  if (n < 0) n = 0;
  n++;
  f = fopen(BUILD_F, "w");
  if (!f) {
    printf("BUILDNUM: nao consegui gravar %s\n", BUILD_F);
    return 1;
  }
  fprintf(f, "%ld\n", n);
  fclose(f);

  f = fopen(HDR_F, "r");
  if (f) {
    hl = (int)fread(hdr, 1, sizeof hdr - 1, f);
    fclose(f);
  }
  hdr[hl < 0 ? 0 : hl] = 0;
  old_define("SODOS_VER_GIT", git, sizeof git, "semgit");
  old_define("SODOS_VER_COMMIT", commit, sizeof commit, "semgit");

  strcpy(ver, "1.0");
  f = fopen(VER_F, "r");
  if (f) {
    if (fgets(line, sizeof line, f)) {
      trim(line);
      if (line[0]) strcpy(ver, line);
    }
    fclose(f);
  }

  t = time(0);
  tm = gmtime(&t);
  sprintf(when, "%04d-%02d-%02d %02d:%02d", tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday,
          tm->tm_hour, tm->tm_min);

  f = fopen(HDR_F, "w");
  if (!f) {
    printf("BUILDNUM: nao consegui gravar %s\n", HDR_F);
    return 1;
  }
  fprintf(f, "/* Gerado por develop/kbuild/BUILDNUM.EXE - nao editar. */\n");
  fprintf(f, "#ifndef SODOS_VERSION_H\n#define SODOS_VERSION_H\n");
  fprintf(f, "#define SODOS_VER_NUMBER \"%s\"\n", ver);
  fprintf(f, "#define SODOS_VER_BUILD %ld\n", n);
  fprintf(f, "#define SODOS_VER_LOCAL 0\n");
  fprintf(f, "#define SODOS_VER_DATE \"%s\"\n", when);
  fprintf(f, "#define SODOS_VER_GIT \"%s\"\n", git);
  fprintf(f, "#define SODOS_VER_COMMIT \"%s\"\n", commit);
  fprintf(f, "#define SODOS_VERSION \"SODOS %s build %ld (%s, %s)\"\n", ver, n, when, git);
  fprintf(f, "#endif\n");
  fclose(f);
  printf("versao: SODOS %s build %ld (%s, %s)\n", ver, n, when, git);
  return 0;
}
