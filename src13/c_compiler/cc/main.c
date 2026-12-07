/* main.c - cc: compila .c e .cpp em .OBJ e chama o link para gerar .EXE ou .DLL.
 *
 *   cc [-c] [-o saida] [-dll] [-I dir] [-D nome[=valor]] [-L dir] [-E] [-w] [-v]
 *      [-nostdlib] [-std=c99] [-m64 [-mno-sse] [-S]] arquivos (.c .obj .lib .dll .imp)
 *
 * Sem -c: link /out:PROG.EXE CRT0.OBJ *.obj ... LIBC.DLL KERNEL.IMP
 * No SO os arquivos padrao (headers, CRT0.OBJ, LIBC.DLL, KERNEL.IMP) ficam em
 * D:\ ; no Linux, em ../include e ../out relativos ao executavel do cc. */
#include "cc.h"

static char* defines[64];
static int ndefines;
static char* inputs[256];
static int ninputs;
static char* out_path;
static char* lib_dir;
static const char* cpp_std = "__cplusplus=201103L";
static int opt_c, opt_E, opt_dll, opt_v, opt_nostdlib, opt_S, opt_dump_layout;
static char* nasm_cmd; /* NASM.EXE ao lado do CC.EXE, ou o do PATH */

static void usage(void) {
  fprintf(stderr,
          "uso: cc [-c] [-o saida] [-dll] [-I dir] [-D nome[=valor]] [-L dir] [-E] [-w] [-v]\n"
          "        [-nostdlib] arquivos.c/.cpp [.obj .lib .dll .imp]\n");
  exit(2);
}

static char* dir_of_path(const char* p) {
  int n = (int)strlen(p);
  while (n > 0 && p[n - 1] != '/' && p[n - 1] != '\\' && p[n - 1] != ':') n--;
  return xstrndup(p, n);
}

static char* ext_of(char* p) {
  char* dot = strrchr(p, '.');
  char* sep = strrchr(p, '/');
  char* sep2 = strrchr(p, '\\');
  if (sep2 > sep) sep = sep2;
  if (!dot || (sep && dot < sep)) return (char*)"";
  return dot;
}

static int ext_is(char* p, const char* e) {
  char* x = ext_of(p);
  int i;
  if (strlen(x) != strlen(e)) return 0;
  for (i = 0; x[i]; i++)
    if (tolower((unsigned char)x[i]) != tolower((unsigned char)e[i])) return 0;
  return 1;
}

static int is_source(char* p) {
  return ext_is(p, ".c") || ext_is(p, ".cc") || ext_is(p, ".cpp") || ext_is(p, ".cxx");
}

/* troca a extensao, mantendo maiusculo/minusculo do original */
static char* replace_ext(char* p, const char* lower_ext) {
  char* x = ext_of(p);
  int base = (int)(x - p);
  int upper = x[0] && x[1] && isupper((unsigned char)x[1]);
  char* r = format("%.*s%s", base, p, lower_ext);
  if (upper) {
    int i;
    for (i = base; r[i]; i++) r[i] = (char)toupper((unsigned char)r[i]);
  }
  return r;
}

static void print_tokens(Token* t) {
  int first = 1;
  for (; t->kind != TK_EOF; t = t->next) {
    if (!first && t->bol) printf("\n");
    else if (!first && t->space) printf(" ");
    printf("%.*s", t->len, t->loc);
    first = 0;
  }
  printf("\n");
}

static void setup_pp(void) {
  int i;
  pp_reset();
  pp_init();
  for (i = 0; i < ndefines; i++) pp_define(defines[i]);
}

/* O nasm grava no STT_FILE do .o o caminho do .asm que recebeu
 * ("OUT\kernel_kernel.o.asm"); o gcc grava o nome do fonte ("kernel.c"). O
 * TROCA chaveia as static por "arquivo:nome", entao o .o do cc passa a dizer
 * o nome do fonte, como o gcc. Troca no lugar quando cabe (o nome novo e
 * quase sempre mais curto); senao deixa como esta. */
static unsigned long rd_le(const unsigned char* p, int n) {
  unsigned long v = 0;
  while (n-- > 0) v = (v << 8) | p[n];
  return v;
}

static void elf_set_file(const char* obj, const char* src) {
  const char* base = src;
  const char* q;
  unsigned char* b;
  FILE* f;
  long sz;
  unsigned long shoff, shnum, shent, i;
  for (q = src; *q; q++)
    if (*q == '/' || *q == '\\') base = q + 1;
  f = fopen(obj, "rb");
  if (!f) return;
  fseek(f, 0, SEEK_END);
  sz = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (sz < 64) {
    fclose(f);
    return;
  }
  b = (unsigned char*)malloc((size_t)sz);
  if (!b || (long)fread(b, 1, (size_t)sz, f) != sz) {
    fclose(f);
    free(b);
    return;
  }
  fclose(f);
  if (b[0] != 0x7F || b[1] != 'E' || b[4] != 2) goto fim; /* so ELF64 */
  shoff = rd_le(b + 0x28, 4);
  shent = rd_le(b + 0x3A, 2);
  shnum = rd_le(b + 0x3C, 2);
  if (shent < 64 || shoff + shnum * shent > (unsigned long)sz) goto fim;
  for (i = 0; i < shnum; i++) {
    const unsigned char* sh = b + shoff + i * shent;
    unsigned long off, size, link, stroff, strsize, k;
    if (rd_le(sh + 4, 4) != 2) continue; /* SHT_SYMTAB */
    off = rd_le(sh + 0x18, 4);
    size = rd_le(sh + 0x20, 4);
    link = rd_le(sh + 0x28, 4);
    if (link >= shnum || off + size > (unsigned long)sz) goto fim;
    stroff = rd_le(b + shoff + link * shent + 0x18, 4);
    strsize = rd_le(b + shoff + link * shent + 0x20, 4);
    if (stroff + strsize > (unsigned long)sz) goto fim;
    for (k = 0; k + 24 <= size; k += 24) {
      const unsigned char* y = b + off + k;
      unsigned long nm = rd_le(y, 4);
      char* old;
      if ((y[4] & 15) != 4 || nm >= strsize) continue; /* STT_FILE */
      old = (char*)b + stroff + nm;
      if (strnlen(old, strsize - nm) < strsize - nm && strlen(base) <= strlen(old)) {
        strcpy(old, base);
        f = fopen(obj, "wb");
        if (f) {
          fwrite(b, 1, (size_t)sz, f);
          fclose(f);
        }
      }
      goto fim;
    }
  }
fim:
  free(b);
}

static void compile(char* src, char* obj) {
  Token* tok;
  Obj* prog;
  setup_pp();
  /* sobrecarga so em fonte C++: num .c, dois prototipos diferentes do mesmo
   * nome continuam sendo a mesma funcao, como sempre foram */
  opt_cpp = !opt_c_only && (ext_is(src, ".cpp") || ext_is(src, ".cc") || ext_is(src, ".cxx"));
  if (opt_cpp) {
    pp_define((char*)cpp_std);   /* -std=c++14 / c++17 mudam o que os headers oferecem */
    /* alignof do C++ e as grafias do gcc: o _Alignof que o cc ja tem */
    pp_define((char*)"alignof=_Alignof");
    pp_define((char*)"__alignof=_Alignof");
    pp_define((char*)"__alignof__=_Alignof");
    pp_define((char*)"static_assert=_Static_assert");
    /* o que o gcc e o clang ja trazem definido e a biblioteca de C++ consulta */
    pp_define((char*)"__CHAR_BIT__=8");
    pp_define((char*)"__SCHAR_MAX__=127");
    pp_define((char*)"__SHRT_MAX__=32767");
    pp_define((char*)"__INT_MAX__=2147483647");
    pp_define((char*)(opt_lp64 ? "__LONG_MAX__=9223372036854775807L" : "__LONG_MAX__=2147483647L"));
    pp_define((char*)"__LONG_LONG_MAX__=9223372036854775807LL");
    pp_define((char*)(opt_lp64 ? "__WCHAR_MAX__=2147483647" : "__WCHAR_MAX__=65535"));
    pp_define((char*)"__SIZEOF_INT__=4");
    pp_define((char*)(opt_lp64 ? "__SIZEOF_SIZE_T__=8" : "__SIZEOF_SIZE_T__=4"));
    pp_define((char*)(opt_lp64 ? "__SIZEOF_PTRDIFF_T__=8" : "__SIZEOF_PTRDIFF_T__=4"));
    pp_define((char*)(opt_lp64 ? "__SIZEOF_LONG__=8" : "__SIZEOF_LONG__=4"));
    pp_define((char*)"__SIZEOF_LONG_LONG__=8");
    pp_define((char*)"__SIZEOF_SHORT__=2");
    pp_define((char*)"__SIZEOF_FLOAT__=4");
    pp_define((char*)"__SIZEOF_DOUBLE__=8");
    pp_define((char*)"__SIZEOF_LONG_DOUBLE__=8");
    pp_define((char*)(opt_lp64 ? "__SIZEOF_WCHAR_T__=4" : "__SIZEOF_WCHAR_T__=2"));
    pp_define((char*)"__FLT_RADIX__=2");
    pp_define((char*)"__FLT_MANT_DIG__=24");
    pp_define((char*)"__FLT_DIG__=6");
    pp_define((char*)"__FLT_DECIMAL_DIG__=9");
    pp_define((char*)"__FLT_MIN_EXP__=(-125)");
    pp_define((char*)"__FLT_MAX_EXP__=128");
    pp_define((char*)"__FLT_MIN_10_EXP__=(-37)");
    pp_define((char*)"__FLT_MAX_10_EXP__=38");
    pp_define((char*)"__FLT_MIN__=1.17549435e-38F");
    pp_define((char*)"__FLT_MAX__=3.40282347e+38F");
    pp_define((char*)"__FLT_EPSILON__=1.19209290e-7F");
    pp_define((char*)"__FLT_DENORM_MIN__=1.40129846e-45F");
    pp_define((char*)"__FLT_HAS_DENORM__=1");
    pp_define((char*)"__DBL_MANT_DIG__=53");
    pp_define((char*)"__DBL_DIG__=15");
    pp_define((char*)"__DBL_DECIMAL_DIG__=17");
    pp_define((char*)"__DBL_MIN_EXP__=(-1021)");
    pp_define((char*)"__DBL_MAX_EXP__=1024");
    pp_define((char*)"__DBL_MIN_10_EXP__=(-307)");
    pp_define((char*)"__DBL_MAX_10_EXP__=308");
    pp_define((char*)"__DBL_MIN__=2.2250738585072014e-308");
    pp_define((char*)"__DBL_MAX__=1.7976931348623157e+308");
    pp_define((char*)"__DBL_EPSILON__=2.2204460492503131e-16");
    pp_define((char*)"__DBL_DENORM_MIN__=4.9406564584124654e-324");
    pp_define((char*)"__DBL_HAS_DENORM__=1");
    /* long double aqui e double */
    pp_define((char*)"__LDBL_MANT_DIG__=53");
    pp_define((char*)"__LDBL_DIG__=15");
    pp_define((char*)"__LDBL_DECIMAL_DIG__=17");
    pp_define((char*)"__LDBL_MIN_EXP__=(-1021)");
    pp_define((char*)"__LDBL_MAX_EXP__=1024");
    pp_define((char*)"__LDBL_MIN_10_EXP__=(-307)");
    pp_define((char*)"__LDBL_MAX_10_EXP__=308");
    pp_define((char*)"__LDBL_MIN__=2.2250738585072014e-308");
    pp_define((char*)"__LDBL_MAX__=1.7976931348623157e+308");
    pp_define((char*)"__LDBL_EPSILON__=2.2204460492503131e-16");
    pp_define((char*)"__LDBL_DENORM_MIN__=4.9406564584124654e-324");
    pp_define((char*)"__LDBL_HAS_DENORM__=1");
  }
  tok = pp_file(src);
  if (opt_E) {
    print_tokens(tok);
    return;
  }
  prog = parse(tok);
  if (opt_dump_layout) {
    dump_layouts(stdout);
    return;
  }
  if (opt_lp64) {
    /* -m64: gen64.c escreve NASM; o nasm -f elf64 faz o .o. Com -S fica
     * so o .asm (o "obj" ja e o .asm). */
    char* asm_path = opt_S ? obj : format("%s.asm", obj);
    FILE* f = fopen(asm_path, "w");
    if (!f) error("nao consegui criar %s", asm_path);
    codegen64(prog, f);
    if (fclose(f) != 0) error("erro gravando %s", asm_path);
    if (!opt_S) {
      char* cmd;
      int rc;
      cmd = format("%s -f elf64 -o %s %s", nasm_cmd, obj, asm_path);
      if (opt_v) fprintf(stderr, "cc: %s\n", cmd);
      rc = system(cmd);
      if (rc != 0) error("nasm falhou (%d) em %s", rc, asm_path);
      remove(asm_path);
      elf_set_file(obj, src);
    }
  } else {
    codegen(prog, obj);
  }
  if (opt_v) fprintf(stderr, "cc: %s -> %s\n", src, obj);
}

int main(int argc, char** argv) {
  char* self_dir = dir_of_path(argv[0]);
  char* objs[256];
  int nobjs = 0;
  int i;
  int extra_inc = 0;
  char* inc_dirs[160];
  for (i = 1; i < argc; i++) {
    char* a = argv[i];
    if (strcmp(a, "-c") == 0) opt_c = 1;
    else if (strcmp(a, "-E") == 0) opt_E = 1;
    else if (strcmp(a, "-v") == 0) opt_v = 1;
    else if (strcmp(a, "-w") == 0) opt_warn = 0;
    else if (strcmp(a, "-dll") == 0 || strcmp(a, "-shared") == 0) opt_dll = 1;
    else if (strcmp(a, "-nostdlib") == 0) opt_nostdlib = 1;
    else if (strcmp(a, "-m64") == 0) opt_lp64 = 1;
    else if (strcmp(a, "-dump-layout") == 0) opt_dump_layout = opt_c = 1;
    else if (strcmp(a, "-mno-sse") == 0) opt_no_sse = 1;
    else if (strcmp(a, "-S") == 0) opt_S = opt_c = 1;
    else if (strcmp(a, "-vsoft") == 0) opt_trace_soft = 1;
    else if (strncmp(a, "-std=", 5) == 0) {
      /* -std=c99, c11, gnu99...: C puro (sem class/new/this...); c++ mantem */
      opt_c_only = strstr(a, "++") == NULL;
      if (strstr(a, "++14")) cpp_std = "__cplusplus=201402L";
      else if (strstr(a, "++17") || strstr(a, "++1z")) cpp_std = "__cplusplus=201703L";
    }
    else if (strcmp(a, "-o") == 0) {
      if (++i >= argc) usage();
      out_path = argv[i];
    } else if (strncmp(a, "-I", 2) == 0) {
      char* d = a[2] ? a + 2 : (++i < argc ? argv[i] : NULL);
      if (!d) usage();
      if (extra_inc >= 160) error("-I demais");
      inc_dirs[extra_inc++] = d;
    } else if (strncmp(a, "-D", 2) == 0) {
      char* d = a[2] ? a + 2 : (++i < argc ? argv[i] : NULL);
      if (!d) usage();
      if (ndefines >= 64) error("-D demais");
      defines[ndefines++] = d;
    } else if (strncmp(a, "-L", 2) == 0) {
      char* d = a[2] ? a + 2 : (++i < argc ? argv[i] : NULL);
      if (!d) usage();
      lib_dir = d;
    } else if (strcmp(a, "-O") == 0 || strcmp(a, "-O0") == 0 || strcmp(a, "-O1") == 0 ||
               strcmp(a, "-O2") == 0 || strcmp(a, "-g") == 0) {
      /* sem otimizador; aceita para scripts */
    } else if (a[0] == '-' && a[1]) {
      fprintf(stderr, "cc: opcao desconhecida %s\n", a);
      usage();
    } else {
      if (ninputs >= 256) error("arquivos demais");
      inputs[ninputs++] = a;
    }
  }
  if (ninputs == 0) usage();
  type_init();
  {
    /* -m64: o NASM.EXE da mesma pasta do CC.EXE ganha do PATH */
    char* p = format("%sNASM.EXE", self_dir);
    FILE* t = self_dir[0] ? fopen(p, "rb") : NULL;
#ifdef __SO__
    nasm_cmd = "NASM";
#else
    nasm_cmd = "nasm";
#endif
    if (t) {
      fclose(t);
      nasm_cmd = p;
    }
  }
  if (opt_lp64 && !opt_c && !opt_E) error("-m64: use -c (e ligue com o link64)");

  for (i = 0; i < extra_inc; i++) pp_add_include(inc_dirs[i]);
#ifdef __SO__
  /* "D:\" (raiz), nao "D:": sem a barra e a pasta atual do D:, e o cc so
   * achava o STDIO.H compilando de dentro de D:\. */
  pp_add_include("D:\\");
  if (!lib_dir) lib_dir = "D:\\";
#else
  pp_add_include(format("%s../include/", self_dir));
  if (!lib_dir) lib_dir = format("%s../out/", self_dir);
#endif
  {
    int n = (int)strlen(lib_dir);
    if (n > 0 && lib_dir[n - 1] != '/' && lib_dir[n - 1] != '\\' && lib_dir[n - 1] != ':')
      lib_dir = format("%s/", lib_dir);
  }

  for (i = 0; i < ninputs; i++) {
    char* in = inputs[i];
    if (is_source(in)) {
      char* obj;
      if (opt_E) {
        compile(in, NULL);
        continue;
      }
      if (opt_c && out_path && ninputs == 1) obj = out_path;
      else obj = replace_ext(in, opt_S ? ".asm" : opt_lp64 ? ".o" : ".obj");
      compile(in, obj);
      objs[nobjs++] = obj;
    } else {
      objs[nobjs++] = in;
    }
  }
  if (opt_E || opt_c) return 0;

  {
    Buf cmd;
    char* exe = out_path ? out_path : replace_ext(inputs[0], opt_dll ? ".dll" : ".exe");
    char* tmp;
    int rc;
    memset(&cmd, 0, sizeof(cmd));
#ifdef __SO__
    tmp = format("LINK /out:%s", exe);
#else
    tmp = format("%slink /out:%s", self_dir, exe);
#endif
    buf_add(&cmd, tmp, (int)strlen(tmp));
    if (opt_dll) buf_add(&cmd, " /dll", 5);
    if (!opt_nostdlib && !opt_dll) {
      tmp = format(" %sCRT0.OBJ", lib_dir);
      buf_add(&cmd, tmp, (int)strlen(tmp));
    }
    for (i = 0; i < nobjs; i++) {
      tmp = format(" %s", objs[i]);
      buf_add(&cmd, tmp, (int)strlen(tmp));
    }
    if (!opt_nostdlib) {
      tmp = format(" %sLIBC.DLL %sKERNEL.IMP", lib_dir, lib_dir);
      buf_add(&cmd, tmp, (int)strlen(tmp));
    }
    buf_byte(&cmd, 0);
    if (opt_v) fprintf(stderr, "cc: %s\n", cmd.p);
    rc = system(cmd.p);
#ifndef __SO__
    for (i = 0; i < ninputs; i++)
      if (is_source(inputs[i])) remove(objs[i]);
#endif
    if (rc != 0) {
      fprintf(stderr, "cc: link falhou (%d)\n", rc);
      return 1;
    }
  }
  return 0;
}
