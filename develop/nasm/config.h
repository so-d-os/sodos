/* config/config.h - escrito a mao para o cc do SODOS (sem configure).
 * Little endian, sem atributos de funcao, sem mmap. */
#ifndef NASM_CONFIG_SODOS_H
#define NASM_CONFIG_SODOS_H

#define PACKAGE_NAME "nasm"
#define PACKAGE_VERSION "3.02"
#define PACKAGE_STRING "nasm 3.02"
#define PACKAGE_TARNAME "nasm"
#define PACKAGE_BUGREPORT ""
#define PACKAGE_URL ""

#define STDC_HEADERS 1
#define WORDS_LITTLEENDIAN 1

#define HAVE_INTTYPES_H 1
#define HAVE_STDINT_H 1
#define HAVE_STDIO_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRING_H 1
#define HAVE_STDARG_H 1
#define HAVE_STDBOOL_H 1
#define HAVE_SYS_TYPES_H 1
#define HAVE_SYS_STAT_H 1
#define HAVE_UNISTD_H 1
#define HAVE_FCNTL_H 1

#define HAVE_UINTPTR_T 1
#define HAVE_UINTMAX_T 1
#define HAVE_UNSIGNED_LONG_LONG_INT 1
#define HAVE__BOOL 1
#define HAVE_VARIADIC_MACROS 1
#define HAVE_FUNC_NAME 1

#define HAVE_SNPRINTF 1
#define HAVE_VSNPRINTF 1
#define HAVE_STRCASECMP 1
#define HAVE_DECL_STRCASECMP 1
#define HAVE_STRNCASECMP 1
#define HAVE_DECL_STRNCASECMP 1
#define HAVE_STRNLEN 1
#define HAVE_DECL_STRNLEN 1
#define HAVE_STRSEP 1
#define HAVE_DECL_STRSEP 1
#define HAVE_DECL_STRLCPY 0
#define HAVE_DECL_STRICMP 0
#define HAVE_DECL_STRNICMP 0

#define HAVE_FILENO 1
/* stat, fstat e access nao estao na LIBC.DLL: o NASM usa fopen/fseek */
#define HAVE_S_ISREG 1
#define HAVE_ISASCII 1
#define HAVE_ISCNTRL 1

/* Caminhos como no DOS: "\" e "/" separam, "X:" e o volume (PATH_MSDOS) */
#define PATHSTYLE 2

/* Mach-O (macOS) usa campos de bits no macho.h, que o cc nao tem */
#define OF_NO_MACHO32
#define OF_NO_MACHO64

/* Atributos vazios (safe_malloc, pure_func, printf_func...): o configure
 * os poria aqui; o unconfig.h tem os valores-padrao sem atributo.
 * O cc entende inline (C99) e o pp.c ja define restrict vazio. */
#include "config/unconfig.h"

#endif
