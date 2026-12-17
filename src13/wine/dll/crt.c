/*
 * crt.c - UCRT (api-ms-win-crt-*, ucrtbase) e MSVCRT embutidos (W0).
 *
 * printf: o va_list da Microsoft e um char* que anda de 8 em 8 bytes
 * (double tambem ocupa 8). Cada especificacao e lida daqui e formatada pelo
 * snprintf da LIBC64, um argumento por vez.
 */
#include <so.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "wine_int.h"

typedef char* msva;
/* va_list da ABI MS: no x64 cada argumento ocupa 8 bytes; no i386 (WINE32)
 * ocupa o proprio tamanho arredondado a 4 (int/ponteiro 4, int64/double 8).
 * MSINT: inteiro do printf (64 bits so com ll/I64/z/j/t; no x64 sempre 8). */
#ifdef __i386__
#define MSSLOT(t) ((sizeof(t) + 3) & ~(size_t)3)
#define MSARG(ap, t) (*(t*)(((ap) += MSSLOT(t)) - MSSLOT(t)))
#define MSINT(ap, big) ((big) ? MSARG(ap, int64_t) : (int64_t)MSARG(ap, int32_t))
#else
#define MSARG(ap, t) (*(t*)(((ap) += 8) - 8))
#define MSINT(ap, big) MSARG(ap, int64_t)
#endif

/* ---------- FILE ---------- */
/* O ucrt trata FILE como opaco; so comparamos ponteiros. */
#ifdef __i386__
struct wfile {
  uint8_t pad[16];
  int fd;          /* FILE._file do msvcrt de 32 bits (offset 16) */
  uint8_t rest[12];
};
static struct wfile iob[3] = {{{0}, 0, {0}}, {{0}, 1, {0}}, {{0}, 2, {0}}};
_Static_assert(sizeof(struct wfile) == 32, "FILE do msvcrt x86");
#else
struct wfile {
  uint8_t pad[28];
  int fd;          /* FILE._file do msvcrt (offset 28) */
  uint8_t rest[16];
};
/* stdin, stdout, stderr: tambem e o "_iob" que o msvcrt antigo exporta */
static struct wfile iob[3] = {{{0}, 0, {0}}, {{0}, 1, {0}}, {{0}, 2, {0}}};
_Static_assert(sizeof(struct wfile) == 48, "FILE do msvcrt x64");
#endif

static int is_std(void* f) { return f == &iob[1] || f == &iob[2]; }

/* ---------- formatador ---------- */
struct sink {
  char* buf;   /* destino (sprintf) ou 0 */
  size_t cap;
  size_t len;  /* total gerado (mesmo alem de cap) */
  int con;     /* escreve no console */
  char tmp[512];
  size_t tn;
};

static void sink_flush(struct sink* s) {
  if (s->con && s->tn) wcon_write(s->tmp, s->tn);
  s->tn = 0;
}
static void sink_put(struct sink* s, const char* p, size_t n) {
  size_t i;
  for (i = 0; i < n; i++) {
    if (s->buf && s->len + 1 < s->cap) s->buf[s->len] = p[i];
    if (s->con) {
      if (s->tn == sizeof(s->tmp)) sink_flush(s);
      s->tmp[s->tn++] = p[i];
    }
    s->len++;
  }
}

/* wide: o formato veio de wprintf (%s = wchar_t*, %c = wchar_t). */
static void wfmt(struct sink* s, const char* f, msva ap, int wide) {
  while (*f) {
    char spec[32];
    char out[512];
    int n = 0, len;
    int lmod = 0;      /* 1 h, 2 hh, 3 l, 4 ll/I64/z/j/t, 5 L, 6 w */
    int is_long_str = 0;
    char conv;
    if (*f != '%') {
      const char* p = f;
      while (*p && *p != '%') p++;
      sink_put(s, f, (size_t)(p - f));
      f = p;
      continue;
    }
    spec[n++] = *f++;
    if (*f == '%') {
      sink_put(s, "%", 1);
      f++;
      continue;
    }
    while (*f && strchr("-+ #0", *f) && n < 20) spec[n++] = *f++;
    if (*f == '*') {
      n += snprintf(spec + n, sizeof(spec) - (size_t)n, "%d", MSARG(ap, int));
      f++;
    } else {
      while (*f >= '0' && *f <= '9' && n < 26) spec[n++] = *f++;
    }
    if (*f == '.') {
      spec[n++] = *f++;
      if (*f == '*') {
        n += snprintf(spec + n, sizeof(spec) - (size_t)n, "%d", MSARG(ap, int));
        f++;
      } else {
        while (*f >= '0' && *f <= '9' && n < 28) spec[n++] = *f++;
      }
    }
    for (;;) {
      if (*f == 'h') {
        lmod = lmod == 1 ? 2 : 1;
        f++;
      } else if (*f == 'l') {
        lmod = lmod == 3 ? 4 : 3;
        f++;
      } else if (*f == 'z' || *f == 'j' || *f == 't') {
        lmod = 4;
        f++;
      } else if (*f == 'I' && f[1] == '6' && f[2] == '4') {
        lmod = 4;
        f += 3;
      } else if (*f == 'I' && f[1] == '3' && f[2] == '2') {
        lmod = 0;
        f += 3;
      } else if (*f == 'I') {
        lmod = 4;
        f++;
      } else if (*f == 'L') {
        lmod = 5;
        f++;
      } else if (*f == 'w') {
        lmod = 6;
        f++;
      } else {
        break;
      }
    }
    conv = *f;
    if (!conv) break;
    f++;
    switch (conv) {
      case 'd':
      case 'i':
      case 'u':
      case 'x':
      case 'X':
      case 'o': {
        int64_t v = MSINT(ap, lmod == 4);
        int sg = conv == 'd' || conv == 'i';
        if (lmod == 4) {
        } else if (lmod == 1) {
          v = sg ? (int64_t)(int16_t)v : (int64_t)(uint16_t)v;
        } else if (lmod == 2) {
          v = sg ? (int64_t)(int8_t)v : (int64_t)(uint8_t)v;
        } else {
          /* int e long sao 32 bits no Windows */
          v = sg ? (int64_t)(int32_t)v : (int64_t)(uint32_t)v;
        }
        spec[n++] = 'l';
        spec[n++] = 'l';
        spec[n++] = conv;
        spec[n] = 0;
        len = snprintf(out, sizeof(out), spec, v);
        break;
      }
      case 'p':
        spec[n++] = 'p';
        spec[n] = 0;
        len = snprintf(out, sizeof(out), "%016llX", (unsigned long long)MSARG(ap, uintptr_t));
        break;
      case 'f':
      case 'F':
      case 'e':
      case 'E':
      case 'g':
      case 'G':
      case 'a':
      case 'A': {
        double d = MSARG(ap, double);
        spec[n++] = conv;
        spec[n] = 0;
        len = snprintf(out, sizeof(out), spec, d);
        break;
      }
      case 'c':
      case 'C': {
        int c = (int)MSINT(ap, 0);
        int w = (conv == 'C') != wide ? 1 : 0;
        if (lmod == 3 || lmod == 6) w = 1;
        if (lmod == 1) w = 0;
        if (w) {
          wchar16 wc = (wchar16)c;
          len = wutf16_to_8(&wc, 1, out, 8);
        } else {
          out[0] = (char)c;
          len = 1;
        }
        break;
      }
      case 's':
      case 'S':
      case 'Z': {
        const void* p = MSARG(ap, const void*);
        char* tmp = 0;
        int w = (conv == 'S') != wide;
        if (lmod == 3 || lmod == 6) w = 1;
        if (lmod == 1) w = 0;
        if (!p) p = w ? (const void*)u"(null)" : (const void*)"(null)";
        if (w) {
          tmp = wdup16to8((const wchar16*)p);
          p = tmp ? tmp : "";
        }
        is_long_str = 1;
        spec[n++] = 's';
        spec[n] = 0;
        if (n == 2) {
          /* %s sem largura/precisao: sem limite de tamanho */
          sink_put(s, (const char*)p, strlen((const char*)p));
          len = -1;
        } else {
          len = snprintf(out, sizeof(out), spec, (const char*)p);
        }
        if (tmp) k_free(tmp);
        break;
      }
      case 'n': {
        void* p = MSARG(ap, void*);
        if (p) *(int*)p = (int)s->len;
        len = 0;
        break;
      }
      default:
        out[0] = '%';
        out[1] = conv;
        len = 2;
        break;
    }
    (void)is_long_str;
    if (len > 0) sink_put(s, out, (size_t)len < sizeof(out) ? (size_t)len : sizeof(out) - 1);
  }
  sink_flush(s);
}

static char* narrow_fmt(const wchar16* f) { return wdup16to8(f); }

/* ---------- stdio ---------- */
static WCDECL void* __acrt_iob_func(unsigned i) { return i < 3 ? &iob[i] : 0; }

static WCDECL int __stdio_common_vfprintf(uint64_t opt, void* f, const char* fmt, void* loc, msva ap) {
  struct sink s;
  (void)opt;
  (void)loc;
  memset(&s, 0, sizeof(s));
  s.con = is_std(f);
  wfmt(&s, fmt, ap, 0);
  return (int)s.len;
}
static WCDECL int __stdio_common_vfwprintf(uint64_t opt, void* f, const wchar16* fmt, void* loc, msva ap) {
  struct sink s;
  char* nf = narrow_fmt(fmt);
  (void)opt;
  (void)loc;
  memset(&s, 0, sizeof(s));
  s.con = is_std(f);
  if (nf) wfmt(&s, nf, ap, 1);
  k_free(nf);
  return (int)s.len;
}
static WCDECL int __stdio_common_vsprintf(uint64_t opt, char* buf, size_t n, const char* fmt, void* loc,
                                          msva ap) {
  struct sink s;
  (void)loc;
  memset(&s, 0, sizeof(s));
  s.buf = buf;
  s.cap = buf ? n : 0;
  wfmt(&s, fmt, ap, 0);
  /* _CRT_INTERNAL_PRINTF_LEGACY_VSPRINTF_NULL_TERMINATION (bit 0, o
   * _vsnprintf): coube exato = n caracteres sem o NUL, devolve n */
  if ((opt & 3) == 1 && buf && s.len == n) return (int)n;
  if (buf && n) buf[s.len < n ? s.len : n - 1] = 0;
  if (s.len >= n && !(opt & 2)) return buf ? -1 : (int)s.len; /* legado: -1 se cortou */
  return (int)s.len;
}
static WCDECL int __stdio_common_vsnprintf_s(uint64_t opt, char* buf, size_t n, size_t cnt, const char* fmt,
                                             void* loc, msva ap) {
  size_t lim = cnt < n ? cnt + 1 : n;
  (void)opt;
  return __stdio_common_vsprintf(0, buf, lim, fmt, loc, ap);
}
/* sprintf_s: nao coube = texto vazio e -1 */
static WCDECL int __stdio_common_vsprintf_s(uint64_t opt, char* buf, size_t n, const char* fmt, void* loc,
                                            msva ap) {
  int r;
  (void)opt;
  if (!buf || !n) return -1;
  r = __stdio_common_vsprintf(2, buf, n, fmt, loc, ap);
  if (r < 0 || (size_t)r >= n) {
    buf[0] = 0;
    return -1;
  }
  return r;
}

/* O resto do CRT que o fbclient.dll, o vcruntime140.dll, a ICU e os plugins
 * do Firebird (FlameRobin) importam. Faltando, o import virava o stub que
 * encerra o processo (0xC0000139) na primeira chamada. */
static int dbl_class(double d) { /* _dclass: FP_INFINITE 1, FP_NAN 2, FP_NORMAL -1, FP_SUBNORMAL -2, FP_ZERO 0 */
  uint64_t u;
  unsigned e;
  memcpy(&u, &d, 8);
  e = (unsigned)(u >> 52) & 0x7FFu;
  if (e == 0x7FFu) return (u & 0xFFFFFFFFFFFFFull) ? 2 : 1;
  if (e == 0) return (u & 0xFFFFFFFFFFFFFull) ? -2 : 0;
  return -1;
}
static WCDECL short ms_dclass(double d) { return (short)dbl_class(d); }
static WCDECL short ms_dtest(double* d) { return (short)(d ? dbl_class(*d) : 0); }
static WCDECL int ms_dsign(double d) {
  uint64_t u;
  memcpy(&u, &d, 8);
  return (u >> 63) ? 0x8000 : 0;
}
static WCDECL int ms_seh_filter_dll(unsigned long code, void* ptrs) {
  (void)code; (void)ptrs;
  return 0; /* EXCEPTION_CONTINUE_SEARCH */
}
static WCDECL void ms_terminate(void) {
  typedef void(WCDECL * fn)(void);
  fn a = (fn)builtin_lookup("abort");
  if (a) a();
  wexit(3);
}
static WCDECL int ms_callnewh(size_t n) {
  (void)n;
  return 0; /* sem new_handler: o operator new falha */
}
static WCDECL float ms_strtof(const char* s, char** e) { return (float)strtod(s, e); }
static WCDECL int ms_memicmp(const void* a, const void* b, size_t n) {
  const unsigned char* x = (const unsigned char*)a;
  const unsigned char* y = (const unsigned char*)b;
  size_t i;
  for (i = 0; i < n; i++) {
    int c = x[i] >= 'A' && x[i] <= 'Z' ? x[i] + 32 : x[i];
    int d = y[i] >= 'A' && y[i] <= 'Z' ? y[i] + 32 : y[i];
    if (c != d) return c - d;
  }
  return 0;
}
static WCDECL char* ms_strlwr(char* s) {
  char* p;
  for (p = s; p && *p; p++)
    if (*p >= 'A' && *p <= 'Z') *p = (char)(*p + 32);
  return s;
}
static WCDECL int ms_resetstkoflw(void) { return 1; }

static WCDECL int __stdio_common_vswprintf(uint64_t opt, wchar16* buf, size_t n, const wchar16* fmt, void* loc,
                                           msva ap) {
  struct sink s;
  char* nf = narrow_fmt(fmt);
  char* tmp = (char*)wzalloc(n * 4 + 4);
  int w = 0;
  (void)loc;
  memset(&s, 0, sizeof(s));
  s.buf = tmp;
  s.cap = n * 4 + 4;
  if (nf && tmp) wfmt(&s, nf, ap, 1);
  if (buf && n && tmp) {
    /* legado (bit 0, o _vsnwprintf do strsafe): cabe n sem o NUL. O
     * StringCchPrintfW de "%I64x" em 17 (16 + NUL) do AppLifecycle (WinAppSDK)
     * falhava com STRSAFE_E_INSUFFICIENT_BUFFER. */
    int room = (opt & 3) == 1 ? (int)n : (int)n - 1;
    w = wutf8_to_16(tmp, (int)(s.len < s.cap ? s.len : s.cap - 1), buf, room);
    if ((size_t)w < n) buf[w] = 0;
  }
  k_free(nf);
  k_free(tmp);
  if ((opt & 3) == 1 && buf && (size_t)w == n && s.len == n) return (int)n;
  if ((size_t)w >= n - 1 && s.len >= n && !(opt & 2)) return -1;
  return (int)s.len;
}

/* msvcrt.dll (MinGW antigo): printf/sprintf com reticencias da ABI MS. */
static WCDECL int ms_printf(const char* fmt, ...) {
  __builtin_ms_va_list ap;
  struct sink s;
  __builtin_ms_va_start(ap, fmt);
  memset(&s, 0, sizeof(s));
  s.con = 1;
  wfmt(&s, fmt, (msva)ap, 0);
  __builtin_ms_va_end(ap);
  return (int)s.len;
}
static WCDECL int ms_fprintf(void* f, const char* fmt, ...) {
  __builtin_ms_va_list ap;
  struct sink s;
  __builtin_ms_va_start(ap, fmt);
  memset(&s, 0, sizeof(s));
  s.con = is_std(f);
  wfmt(&s, fmt, (msva)ap, 0);
  __builtin_ms_va_end(ap);
  return (int)s.len;
}
static WCDECL int ms_sprintf(char* buf, const char* fmt, ...) {
  __builtin_ms_va_list ap;
  struct sink s;
  __builtin_ms_va_start(ap, fmt);
  memset(&s, 0, sizeof(s));
  s.buf = buf;
  s.cap = (size_t)-1 / 2;
  wfmt(&s, fmt, (msva)ap, 0);
  __builtin_ms_va_end(ap);
  buf[s.len] = 0;
  return (int)s.len;
}
static WCDECL int ms_snprintf(char* buf, size_t n, const char* fmt, ...) {
  __builtin_ms_va_list ap;
  int r;
  __builtin_ms_va_start(ap, fmt);
  r = __stdio_common_vsprintf(2, buf, n, fmt, 0, (msva)ap);
  __builtin_ms_va_end(ap);
  return r;
}
static WCDECL int ms_vprintf(const char* fmt, msva ap) { return __stdio_common_vfprintf(0, &iob[1], fmt, 0, ap); }
static WCDECL int ms_vfprintf(void* f, const char* fmt, msva ap) { return __stdio_common_vfprintf(0, f, fmt, 0, ap); }
static WCDECL int ms_vsnprintf(char* b, size_t n, const char* fmt, msva ap) {
  return __stdio_common_vsprintf(0, b, n, fmt, 0, ap);
}
/* _vscprintf: so o tamanho (busybox-w32: o bash do Claude Code pelo WINE) */
static WCDECL int ms_vscprintf(const char* fmt, msva ap) { return __stdio_common_vsprintf(2, 0, 0, fmt, 0, ap); }
static WCDECL int ms_vsprintf(char* b, const char* fmt, msva ap) {
  return __stdio_common_vsprintf(2, b, (size_t)-1 / 2, fmt, 0, ap);
}

static WCDECL size_t ms_fwrite(const void* p, size_t sz, size_t n, void* f) {
  if (is_std(f)) wcon_write((const char*)p, sz * n);
  return n;
}
static WCDECL int ms_fputs(const char* s, void* f) {
  if (is_std(f)) wcon_write(s, strlen(s));
  return 0;
}
static WCDECL int ms_puts(const char* s) {
  wcon_write(s, strlen(s));
  wcon_write("\n", 1);
  return 0;
}
static WCDECL int ms_fputc(int c, void* f) {
  char ch = (char)c;
  if (is_std(f)) wcon_write(&ch, 1);
  return c & 0xFF;
}
static WCDECL int ms_putchar(int c) { return ms_fputc(c, &iob[1]); }
static WCDECL int ms_fflush(void* f) {
  (void)f;
  return 0;
}
static WCDECL int ms_fgetc(void* f) {
  if (f != &iob[0]) return -1;
  return wcon_getc();
}
static WCDECL int ms_getchar(void) { return wcon_getc(); }
static WCDECL char* ms_fgets(char* buf, int n, void* f) {
  int len;
  if (f != &iob[0] || n < 2) return 0;
  len = wcon_readline(buf, n - 1);
  if (len < 0) return 0;
  buf[len++] = '\n';
  buf[len] = 0;
  return buf;
}
static WCDECL int ms_setvbuf(void* f, char* b, int m, size_t n) {
  (void)f;
  (void)b;
  (void)m;
  (void)n;
  return 0;
}
static WCDECL int ms_fileno(void* f) { return f ? ((struct wfile*)f)->fd : -1; }
static WCDECL int ms_isatty(int fd) { return fd >= 0 && fd <= 2; }
static WCDECL int ms_setmode(int fd, int mode) {
  (void)fd;
  return mode;
}
static WCDECL int ms_write(int fd, const void* p, unsigned n) {
  if (fd == 1 || fd == 2) wcon_write((const char*)p, n);
  return (int)n;
}

/* ---------- processo / inicializacao ---------- */
static WCDECL int* __p___argc(void) { return &wp()->argc; }
static WCDECL char*** __p___argv(void) { return &wp()->argv; }
static WCDECL wchar16*** __p___wargv(void) { return &wp()->wargv; }
static WCDECL char*** __p__environ(void) { return &wp()->environ; }
static WCDECL wchar16*** __p__wenviron(void) { return &wp()->wenviron; }
static WCDECL int* __p__commode(void) { return &wp()->commode; }
static WCDECL int* __p__fmode(void) { return &wp()->fmode; }
static WCDECL int _configure_narrow_argv(int m) {
  (void)m;
  return 0;
}
static WCDECL int _configure_wide_argv(int m) {
  (void)m;
  return 0;
}
static WCDECL int _initialize_narrow_environment(void) { return 0; }
static WCDECL int _initialize_wide_environment(void) { return 0; }
static WCDECL char** _get_initial_narrow_environment(void) { return wp()->environ; }
static WCDECL wchar16** _get_initial_wide_environment(void) { return wp()->wenviron; }
static WCDECL void _set_app_type(int t) { (void)t; }
static WCDECL int _set_fmode(int m) {
  wp()->fmode = m;
  return 0;
}
static WCDECL int _set_new_mode(int m) {
  (void)m;
  return 0;
}
static WCDECL void* _set_invalid_parameter_handler(void* h) {
  (void)h;
  return 0;
}
static WCDECL void __setusermatherr(void* f) { (void)f; }
static WCDECL void _fpreset(void) {}
/* _statusfp/_clearfp: flags de excecao do SSE (MXCSR bits 0-5) como _SW_*;
 * o _clearfp tambem os zera (o wxWidgets chama depois de tratar excecao) */
static unsigned fp_sw(unsigned mx) {
  unsigned r = 0;
  if (mx & 0x01) r |= 0x10;    /* _SW_INVALID */
  if (mx & 0x02) r |= 0x80000; /* _SW_DENORMAL */
  if (mx & 0x04) r |= 0x08;    /* _SW_ZERODIVIDE */
  if (mx & 0x08) r |= 0x04;    /* _SW_OVERFLOW */
  if (mx & 0x10) r |= 0x02;    /* _SW_UNDERFLOW */
  if (mx & 0x20) r |= 0x01;    /* _SW_INEXACT */
  return r;
}
static WCDECL unsigned _statusfp(void) {
  unsigned mx;
  __asm__ volatile("stmxcsr %0" : "=m"(mx));
  return fp_sw(mx);
}
static WCDECL unsigned _clearfp(void) {
  unsigned mx, r;
  __asm__ volatile("stmxcsr %0" : "=m"(mx));
  r = fp_sw(mx);
  mx &= ~0x3Fu;
  __asm__ volatile("ldmxcsr %0" : : "m"(mx));
  __asm__ volatile("fnclex");
  return r;
}
static WCDECL unsigned _controlfp(unsigned n, unsigned m) {
  (void)n;
  (void)m;
  return 0x9001F;
}
static WCDECL int _controlfp_s(unsigned* cur, unsigned n, unsigned m) {
  (void)n;
  (void)m;
  if (cur) *cur = 0x9001F;
  return 0;
}
static WCDECL int _seh_filter_exe(unsigned code, void* ep) {
  (void)code;
  (void)ep;
  return 0; /* EXCEPTION_CONTINUE_SEARCH */
}
/* vcruntime140: na saida, libera a lista de nomes decorados do type_info
 * (type_info::name). Nada aqui guarda essa lista; sem ela o FlameRobin caia
 * na saida em "funcao nao implementada". */
static WCDECL void __std_type_info_destroy_list(void* head) { (void)head; }
static WCDECL int __C_specific_handler(void* a, void* b, void* c, void* d) {
  (void)a;
  (void)b;
  (void)c;
  (void)d;
  return 1; /* ExceptionContinueSearch */
}

typedef void (WCDECL* vfn)(void);
typedef int (WCDECL* ifn)(void);
static WCDECL void _initterm(vfn* a, vfn* b) {
  for (; a < b; a++)
    if (*a) (*a)();
}
static WCDECL int _initterm_e(ifn* a, ifn* b) {
  for (; a < b; a++)
    if (*a) {
      int r = (*a)();
      if (r) return r;
    }
  return 0;
}
static WCDECL int _crt_atexit(vfn f) {
  struct wproc* p = wp();
  if (p->natexit >= WATEXIT_MAX) return -1;
  p->atexit_fn[p->natexit++] = f;
  return 0;
}
static WCDECL int _crt_at_quick_exit(vfn f) {
  (void)f;
  return 0;
}
static WCDECL void* ms_onexit(vfn f) { return _crt_atexit(f) == 0 ? (void*)f : 0; }
static void run_atexit(void) {
  struct wproc* p = wp();
  while (p->natexit > 0) {
    vfn f = p->atexit_fn[--p->natexit];
    if (f) f();
  }
}
/* Tabelas onexit do ucrt (_onexit_table_t: first, last, end), usadas pelo
 * CRT estatico das DLLs (ex.: dxil.dll no processo GPU do Cursor). A DLL
 * guarda a tabela e chama _execute_onexit_table no DLL_PROCESS_DETACH. */
struct onexit_table {
  vfn* first;
  vfn* last;
  vfn* end;
};
static WCDECL int _initialize_onexit_table(struct onexit_table* t) {
  if (!t) return -1;
  if (!t->first) t->first = t->last = t->end = 0;
  return 0;
}
static WCDECL int _register_onexit_function(struct onexit_table* t, vfn f) {
  if (!t) return -1;
  if (t->last == t->end) {
    size_t n = (size_t)(t->end - t->first), nn = n ? n * 2 : 32;
    vfn* p = (vfn*)wheap_realloc(t->first, nn * sizeof(vfn));
    if (!p) return -1;
    t->first = p;
    t->last = p + n;
    t->end = p + nn;
  }
  *t->last++ = f;
  return 0;
}
static WCDECL int _execute_onexit_table(struct onexit_table* t) {
  vfn *first, *last;
  if (!t) return -1;
  first = t->first;
  last = t->last;
  t->first = t->last = t->end = 0; /* uma funcao registrada aqui dentro vai para uma tabela nova */
  while (last > first) {
    vfn f = *--last;
    if (f) f();
  }
  if (first) wheap_free(first);
  return 0;
}
static WCDECL void _cexit(void) { run_atexit(); }
static WCDECL void _c_exit(void) {}
static WCDECL __attribute__((noreturn)) void ms_exit(int c) {
  run_atexit();
  wexit(c);
}
static WCDECL __attribute__((noreturn)) void ms__exit(int c) { wexit(c); }
static WCDECL __attribute__((noreturn)) void ms_abort(void) {
  k_puts("\nabnormal program termination\n");
  wexit(3);
}
static WCDECL void* ms_signal(int s, void* h) {
  (void)s;
  (void)h;
  return 0;
}
static WCDECL int* _errno(void) { return (int*)(wteb() + 0x1810); }
static WCDECL void _invalid_parameter_noinfo(void) {}
static WCDECL __attribute__((noreturn)) void _invalid_parameter_noinfo_noreturn(void) {
  wsay("parametro invalido (CRT)", 0);
  wexit(0xC000000D);
}

/* msvcrt antigo: __getmainargs/__wgetmainargs */
static WCDECL int __getmainargs(int* argc, char*** argv, char*** env, int g, void* si) {
  (void)g;
  (void)si;
  *argc = wp()->argc;
  *argv = wp()->argv;
  *env = wp()->environ;
  return 0;
}
static WCDECL int __wgetmainargs(int* argc, wchar16*** argv, wchar16*** env, int g, void* si) {
  (void)g;
  (void)si;
  *argc = wp()->argc;
  *argv = wp()->wargv;
  *env = wp()->wenviron;
  return 0;
}
static WCDECL void __set_app_type(int t) { (void)t; }

/* ---------- memoria ---------- */
static WCDECL void* ms_malloc(size_t n) { return wheap_alloc(n); }
static WCDECL void* ms_calloc(size_t a, size_t b) {
  void* p;
  if (b && a > (size_t)-1 / b) return 0;
  p = wheap_alloc(a * b);
  if (p) memset(p, 0, (a && b) ? a * b : 1);
  return p;
}
static WCDECL void ms_free(void* p) { wheap_free(p); }
static WCDECL void* ms_realloc(void* p, size_t n) {
  if (!n) {
    ms_free(p);
    return 0;
  }
  return wheap_realloc(p, n);
}
static WCDECL size_t ms_msize(void* p) { return wheap_size(p); }
static WCDECL void* _aligned_malloc(size_t n, size_t a) {
  return k_malloc_aligned((unsigned)(n ? n : 1), (unsigned)(a < 16 ? 16 : a));
}
static WCDECL void _aligned_free(void* p) { ms_free(p); }

/* ---------- string / memoria (wrappers da LIBC64) ---------- */
static WCDECL size_t ms_strlen(const char* s) { return strlen(s); }
static WCDECL size_t ms_strnlen(const char* s, size_t n) {
  size_t i = 0;
  while (i < n && s[i]) i++;
  return i;
}
static WCDECL int ms_strcmp(const char* a, const char* b) { return strcmp(a, b); }
static WCDECL int ms_strncmp(const char* a, const char* b, size_t n) { return strncmp(a, b, n); }
static WCDECL char* ms_strcpy(char* d, const char* s) { return strcpy(d, s); }
static WCDECL char* ms_strncpy(char* d, const char* s, size_t n) { return strncpy(d, s, n); }
static WCDECL char* ms_strcat(char* d, const char* s) { return strcat(d, s); }
static WCDECL char* ms_strchr(const char* s, int c) { return strchr(s, c); }
static WCDECL char* ms_strrchr(const char* s, int c) { return strrchr(s, c); }
static WCDECL char* ms_strstr(const char* a, const char* b) { return strstr(a, b); }
static WCDECL char* ms_strdup(const char* s) {
  size_t n = strlen(s) + 1;
  char* d = (char*)k_malloc((unsigned)n);
  if (d) memcpy(d, s, n);
  return d;
}
static WCDECL void* ms_memcpy(void* d, const void* s, size_t n) { return memcpy(d, s, n); }
static WCDECL void* ms_memmove(void* d, const void* s, size_t n) { return memmove(d, s, n); }
static WCDECL void* ms_memset(void* d, int c, size_t n) { return memset(d, c, n); }
static WCDECL int ms_memcmp(const void* a, const void* b, size_t n) { return memcmp(a, b, n); }
static WCDECL void* ms_memchr(const void* s, int c, size_t n) { return memchr(s, c, n); }
static WCDECL size_t ms_wcslen(const wchar16* s) { return wstrlen16(s); }
static WCDECL int ms_atoi(const char* s) { return atoi(s); }
static WCDECL long ms_strtol(const char* s, char** e, int b) { return (long)strtol(s, e, b); }
static WCDECL unsigned long ms_strtoul(const char* s, char** e, int b) { return (unsigned long)strtoul(s, e, b); }
/* 64 bits (long do Windows tem 32: os de 64 sao os "ll" e _strtoi64) */
static WCDECL unsigned long long ms_strtoull(const char* s, char** e, int b) {
  unsigned long long v = 0;
  const char* p = s;
  int neg = 0, any = 0;
  while (*p == ' ' || *p == '	') p++;
  if (*p == '-' || *p == '+') neg = *p++ == '-';
  if ((b == 0 || b == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
    p += 2;
    b = 16;
  } else if (b == 0) {
    b = p[0] == '0' ? 8 : 10;
  }
  for (;; p++) {
    int d = *p >= '0' && *p <= '9' ? *p - '0' : *p >= 'a' && *p <= 'z' ? *p - 'a' + 10
          : *p >= 'A' && *p <= 'Z' ? *p - 'A' + 10 : 99;
    if (d >= b) break;
    v = v * (unsigned)b + (unsigned)d;
    any = 1;
  }
  if (e) *e = (char*)(any ? p : s);
  return neg ? (unsigned long long)(-(long long)v) : v;
}
static WCDECL long long ms_strtoll(const char* s, char** e, int b) { return (long long)ms_strtoull(s, e, b); }
static WCDECL double ms_strtod(const char* s, char** e) { return strtod(s, e); }
static WCDECL double ms_atof(const char* s) { return strtod(s, 0); }
static WCDECL int ms_toupper(int c) { return (c >= 'a' && c <= 'z') ? c - 32 : c; }
static WCDECL int ms_tolower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static WCDECL int ms_isdigit(int c) { return c >= '0' && c <= '9'; }
static WCDECL int ms_isspace(int c) { return c == ' ' || (c >= 9 && c <= 13); }
static WCDECL int ms_isalpha(int c) { return (c | 32) >= 'a' && (c | 32) <= 'z'; }
static WCDECL char* ms_getenv(const char* n) {
  /* O valor fica no heap do programa: o ucrt devolve ponteiro estavel. */
  char tmp[260];
  int len = k_getenv(n, tmp, (int)sizeof(tmp));
  char* d;
  if (len < 0) return 0;
  d = (char*)k_malloc((unsigned)len + 1);
  if (d) memcpy(d, tmp, (size_t)len + 1);
  return d;
}
static WCDECL void ms_qsort(void* base, size_t n, size_t sz, int (WCDECL* cmp)(const void*, const void*)) {
  /* insercao: simples e estavel; W0 nao tem programa que ordene muito */
  char* b = (char*)base;
  char* t = (char*)k_malloc((unsigned)sz);
  size_t i, j;
  if (!t) return;
  for (i = 1; i < n; i++) {
    memcpy(t, b + i * sz, sz);
    for (j = i; j > 0 && cmp(b + (j - 1) * sz, t) > 0; j--) memcpy(b + j * sz, b + (j - 1) * sz, sz);
    memcpy(b + j * sz, t, sz);
  }
  k_free(t);
}

/* ---------- math / tempo ---------- */
static WCDECL double ms_frexp(double x, int* e) { return frexp(x, e); }
static WCDECL double ms_sqrt(double x) { return sqrt(x); }
static WCDECL double ms_floor(double x) { return floor(x); }
static WCDECL double ms_ceil(double x) { return ceil(x); }
static WCDECL double ms_fabs(double x) { return fabs(x); }
static WCDECL double ms_pow(double a, double b) { return pow(a, b); }
static int tz_daylight;
static long tz_timezone;
static char* tz_names[2] = {"UTC", "UTC"};
static WCDECL int* __daylight(void) { return &tz_daylight; }
/* _timezone: UTC - hora local, em segundos (SET FUSO=-3 -> 10800) */
static WCDECL void _tzset(void) { tz_timezone = -(long)wtz_offset_min() * 60; }
static WCDECL long* __timezone(void) {
  _tzset();
  return &tz_timezone;
}
static WCDECL char** __tzname(void) { return tz_names; }
static WCDECL int64_t _time64(int64_t* t);
/* time do msvcrt.dll: time_t de 32 bits no x86, de 64 no x64 */
static WCDECL intptr_t ms_time(intptr_t* t) {
  intptr_t v = (intptr_t)_time64(0);
  if (t) *t = v;
  return v;
}
static WCDECL int64_t _time64(int64_t* t) {
  int64_t s = wunix_now(); /* k32.c: o relogio do PC em UTC (SET FUSO) */
  if (t) *t = s;
  return s;
}
static WCDECL long ms_clock(void) { return (long)k_ms(); }

/* msvcrt antigo: variaveis importadas como DADO (o slot do import recebe o
 * endereco da variavel). Sao do DLL, nao do processo: valem para o EXE que
 * esta rodando (crt_set_process, chamado no inicio de cada processo). */
static int crt_fmode, crt_commode, crt_argc_v;
static char* crt_acmdln_v;
static wchar16* crt_wcmdln_v;
static char** crt_argv_v;
static char** crt_environ_v;
void crt_set_process(struct wproc* p) {
  crt_acmdln_v = p->cmdline;
  crt_wcmdln_v = p->wcmdline;
  crt_argc_v = p->argc;
  crt_argv_v = p->argv;
  crt_environ_v = p->environ;
  crt_fmode = 0;
  crt_commode = 0;
}
/* Os dados do WINE.DLL sao um so para todos os processos: com varios
 * programas ao mesmo tempo, as variaveis acima sao as do ultimo que comecou.
 * Quem importa a variavel (e nao a funcao __p_*) e escreve nela precisa da
 * sua: o busybox-w32 (o bash do Claude Code) faz __argv[0] = "cat" antes de
 * rodar um applet, e isso caia no argv de outro bash que estava subindo, que
 * entao rodava "cat --fs ..." em vez do shell. Para um processo com wproc,
 * o import vai para os campos dele (tables.c chama antes das tabelas). */
void* crt_proc_data(const char* name) {
  struct wproc* p;
  if (name[0] != '_') return 0;
  p = wp();
  if (!p) return 0;
  if (!strcmp(name, "__argv")) return &p->argv;
  if (!strcmp(name, "__argc")) return &p->argc;
  if (!strcmp(name, "__wargv")) return &p->wargv;
  if (!strcmp(name, "_environ") || !strcmp(name, "__initenv")) return &p->environ;
  if (!strcmp(name, "_wenviron") || !strcmp(name, "__winitenv")) return &p->wenviron;
  if (!strcmp(name, "_acmdln")) return &p->cmdline;
  if (!strcmp(name, "_wcmdln")) return &p->wcmdline;
  if (!strcmp(name, "_fmode")) return &p->fmode;
  if (!strcmp(name, "_commode")) return &p->commode;
  return 0;
}
/* msvcrt antigo (CRT do MinGW i686) */
static int crt_mb_cur_max = 1;
static WCDECL char** __p__acmdln(void) { return &crt_acmdln_v; }
static WCDECL wchar16** __p__wcmdln(void) { return &crt_wcmdln_v; }
/* ucrt: o lpCmdLine do WinMain/wWinMain, a linha sem o nome do programa
 * (entre aspas ou ate o primeiro espaco) e sem os espacos seguintes. O
 * runner do Flutter (app_clinica.exe) caia aqui com "funcao nao implementada". */
static WCDECL wchar16* _get_wide_winmain_command_line(void) {
  static wchar16 empty[1];
  wchar16* s = crt_wcmdln_v;
  int q = 0;
  if (!s) return empty;
  while (*s && (q || (*s != ' ' && *s != '\t'))) {
    if (*s == '"') q = !q;
    s++;
  }
  while (*s == ' ' || *s == '\t') s++;
  return s;
}
static WCDECL char* _get_narrow_winmain_command_line(void) {
  static char empty[1];
  char* s = crt_acmdln_v;
  int q = 0;
  if (!s) return empty;
  while (*s && (q || (*s != ' ' && *s != '\t'))) {
    if (*s == '"') q = !q;
    s++;
  }
  while (*s == ' ' || *s == '\t') s++;
  return s;
}
static WCDECL void _amsg_exit(int n) {
  wlogx("_amsg_exit ", (uint32_t)n);
  wexit(255);
}
static WCDECL void ms_lock(int n) { (void)n; }
struct ms_lconv {
  char *decimal_point, *thousands_sep, *grouping, *int_curr_symbol, *currency_symbol, *mon_decimal_point,
      *mon_thousands_sep, *mon_grouping, *positive_sign, *negative_sign;
  char int_frac_digits, frac_digits, p_cs_precedes, p_sep_by_space, n_cs_precedes, n_sep_by_space,
      p_sign_posn, n_sign_posn;
};
static WCDECL struct ms_lconv* ms_localeconv(void) {
  static char dot[] = ".", empty[] = "";
  static struct ms_lconv l = {dot,   empty, empty, empty, empty, empty, empty, empty, empty, empty,
                              127,   127,   127,   127,   127,   127,   127,   127};
  return &l;
}
static WCDECL char* ms_setlocale(int cat, const char* loc) {
  static char c[] = "C";
  (void)cat;
  (void)loc;
  return c;
}
/* textos do msvcrt para os erros que os programas de linha de comando
 * mostram (o bash do Claude Code e o busybox-w32: "ls: x: No such file...") */
static WCDECL char* ms_strerror(int e) {
  static char b[] = "erro";
  static const struct {
    int e;
    const char* s;
  } t[] = {{1, "Operation not permitted"}, {2, "No such file or directory"}, {4, "Interrupted function call"},
           {5, "Input/output error"}, {7, "Arg list too long"}, {8, "Exec format error"}, {9, "Bad file descriptor"},
           {10, "No child processes"}, {12, "Not enough space"}, {13, "Permission denied"}, {17, "File exists"},
           {18, "Improper link"}, {20, "Not a directory"}, {21, "Is a directory"}, {22, "Invalid argument"},
           {24, "Too many open files"}, {27, "File too large"}, {28, "No space left on device"},
           {29, "Invalid seek"}, {30, "Read-only file system"}, {32, "Broken pipe"}, {34, "Result too large"},
           {36, "Resource deadlock avoided"}, {38, "Filename too long"}, {40, "Function not implemented"},
           {41, "Directory not empty"}};
  unsigned i;
  for (i = 0; i < sizeof(t) / sizeof(t[0]); i++)
    if (t[i].e == e) return (char*)t[i].s;
  return b;
}
static WCDECL int _XcptFilter(unsigned long code, void* ep) {
  (void)code;
  (void)ep;
  return 0; /* EXCEPTION_CONTINUE_SEARCH */
}
static WCDECL int ms__purecall(void) {
  wsay("chamada de funcao virtual pura", 0);
  wexit(3);
}
static WCDECL void* ms_memcpy_s(void* d, size_t dn, const void* s2, size_t n) {
  if (n > dn) n = dn;
  memcpy(d, s2, n);
  return 0;
}

#define S(n) {#n, (void*)n}
#define M(n) {#n, (void*)ms_##n}

const struct wine_sym crt_syms[] = {
    /* stdio */
    S(__acrt_iob_func), S(__stdio_common_vfprintf), S(__stdio_common_vfwprintf),
    S(__stdio_common_vsprintf), S(__stdio_common_vsnprintf_s), S(__stdio_common_vsprintf_s), S(__stdio_common_vswprintf),
    {"_dclass", (void*)ms_dclass}, {"_dtest", (void*)ms_dtest}, {"_dsign", (void*)ms_dsign},
    {"_seh_filter_dll", (void*)ms_seh_filter_dll}, {"terminate", (void*)ms_terminate}, {"_callnewh", (void*)ms_callnewh},
    {"strtof", (void*)ms_strtof}, {"_memicmp", (void*)ms_memicmp}, {"_strlwr", (void*)ms_strlwr},
    {"_resetstkoflw", (void*)ms_resetstkoflw},
    M(printf), M(fprintf), M(sprintf), {"_snprintf", (void*)ms_snprintf}, M(snprintf), M(vprintf),
    M(vfprintf), {"_vsnprintf", (void*)ms_vsnprintf}, M(vsnprintf), M(vsprintf), {"_vscprintf", (void*)ms_vscprintf}, M(fwrite), M(fputs),
    M(puts), M(fputc), {"putc", (void*)ms_fputc}, M(putchar), M(fflush), M(fgetc), {"getc", (void*)ms_fgetc},
    M(getchar), M(fgets), M(setvbuf), {"_fileno", (void*)ms_fileno}, {"_isatty", (void*)ms_isatty},
    {"_setmode", (void*)ms_setmode}, {"_write", (void*)ms_write},
    /* runtime */
    S(__p___argc), S(__p___argv), S(__p___wargv), S(__p__environ), S(__p__wenviron), S(__p__commode),
    S(__p__fmode), S(_configure_narrow_argv), S(_configure_wide_argv),
    S(_initialize_narrow_environment), S(_initialize_wide_environment),
    S(_get_initial_narrow_environment), S(_get_initial_wide_environment), S(_set_app_type),
    S(_set_fmode), S(_set_new_mode), S(_set_invalid_parameter_handler), S(__setusermatherr),
    S(_fpreset), S(_statusfp), S(_clearfp), S(_controlfp), S(_controlfp_s), S(_seh_filter_exe), S(__C_specific_handler), S(__std_type_info_destroy_list),
    S(_initterm), S(_initterm_e), S(_crt_atexit), S(_crt_at_quick_exit), {"atexit", (void*)_crt_atexit},
    {"_onexit", (void*)ms_onexit}, S(_initialize_onexit_table), S(_register_onexit_function),
    S(_execute_onexit_table), S(_cexit), S(_c_exit), M(exit), {"_exit", (void*)ms__exit},
    {"quick_exit", (void*)ms__exit}, M(abort), M(signal), S(_errno), S(_invalid_parameter_noinfo),
    S(_invalid_parameter_noinfo_noreturn), S(__getmainargs), S(__wgetmainargs), S(__set_app_type),
    {"_iob", (void*)iob}, {"__initenv", (void*)&crt_environ_v}, {"__mb_cur_max", (void*)&crt_mb_cur_max},
    S(__p__acmdln), S(__p__wcmdln), S(_get_wide_winmain_command_line), S(_get_narrow_winmain_command_line), S(_amsg_exit), {"_lock", (void*)ms_lock}, {"_unlock", (void*)ms_lock},
    {"localeconv", (void*)ms_localeconv}, {"setlocale", (void*)ms_setlocale}, {"strerror", (void*)ms_strerror},
    {"_fmode", (void*)&crt_fmode}, {"_commode", (void*)&crt_commode}, {"_acmdln", (void*)&crt_acmdln_v},
    {"_wcmdln", (void*)&crt_wcmdln_v}, {"__argc", (void*)&crt_argc_v}, {"__argv", (void*)&crt_argv_v},
    {"_environ", (void*)&crt_environ_v}, S(_XcptFilter), {"_purecall", (void*)ms__purecall},
    {"memcpy_s", (void*)ms_memcpy_s},
    /* heap */
    M(malloc), M(calloc), M(free), M(realloc), {"_msize", (void*)ms_msize}, S(_aligned_malloc),
    S(_aligned_free),
    /* string */
    M(strlen), M(strnlen), M(strcmp), M(strncmp), M(strcpy), M(strncpy), M(strcat), M(strchr),
    M(strrchr), M(strstr), {"_strdup", (void*)ms_strdup}, M(strdup), M(memcpy), M(memmove), M(memset),
    M(memcmp), M(memchr), M(wcslen), M(atoi), M(strtol), M(strtoul), M(strtoull), M(strtoll), {"_strtoui64", (void*)ms_strtoull}, {"_strtoi64", (void*)ms_strtoll}, M(strtod), M(atof), M(toupper),
    M(tolower), M(isdigit), M(isspace), M(isalpha), M(getenv), M(qsort),
    /* math / tempo */
    M(frexp), M(sqrt), M(floor), M(ceil), M(fabs), M(pow), S(__daylight), S(__timezone), S(__tzname),
    S(_tzset), S(_time64), {"time", (void*)ms_time}, M(clock),
    {0, 0}};

