/*
 * ucrt.c - O resto do UCRT (api-ms-win-crt-*) que os programas do MSYS2/MinGW
 * UCRT64 importam: o Inkscape (GTK, GLib, cairo, Python) e o primeiro.
 *
 * O crt.c tem o que o Claude e o Chrome usam (printf no console, heap,
 * cadeias basicas). Aqui ficam arquivos de verdade (fd e FILE com buffer
 * sobre CreateFileW/ReadFile/WriteFile), stat, _findfirst, pastas, ambiente,
 * matematica, conversoes UTF-8 (o GetACP do WINE e 65001), tempo, spawn,
 * setjmp/longjmp e sscanf.
 *
 * A tabela ucrt_syms vem antes da crt_syms (tables.c): fwrite, fputs, fputc,
 * fgetc, fgets, fflush, setvbuf, _write, _isatty, _setmode e os fprintf daqui
 * substituem os de la, que so conheciam stdout/stderr.
 *
 * O estado (tabela de fds, rand, strtok, struct tm) e por processo
 * (wp()->ucrt): as variaveis estaticas do WINE.DLL sao de todos os processos.
 * So x64.
 */
#include <so.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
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
#define W(name, type) ((type)builtin_lookup(name))
#define CACHE(var, name, type)               \
  static type var;                           \
  if (!var) var = (type)builtin_lookup(name)

#define U_EPERM 1
#define U_ENOENT 2
#define U_EBADF 9
#define U_ENOMEM 12
#define U_EACCES 13
#define U_EEXIST 17
#define U_EINVAL 22
#define U_EMFILE 24
#define U_ESPIPE 29
#define U_ERANGE 34
#define U_ENOTEMPTY 41
#define U_EILSEQ 42

#define O_RDONLY_ 0x0000
#define O_WRONLY_ 0x0001
#define O_RDWR_ 0x0002
#define O_APPEND_ 0x0008
#define O_CREAT_ 0x0100
#define O_TRUNC_ 0x0200
#define O_EXCL_ 0x0400
#define O_TEXT_ 0x4000
#define O_BINARY_ 0x8000
#define O_WTEXT_ 0x10000
#define O_U16TEXT_ 0x20000
#define O_U8TEXT_ 0x40000
#define O_NOINHERIT_ 0x0080
#define O_TEMPORARY_ 0x0040

/* ---------- Win32 por nome (cache) ---------- */
typedef HANDLE(WINAPI* createfile_fn)(const wchar16*, DWORD, DWORD, void*, DWORD, DWORD, HANDLE);
typedef BOOL(WINAPI* rw_fn)(HANDLE, void*, DWORD, DWORD*, void*);
typedef BOOL(WINAPI* close_fn)(HANDLE);
typedef BOOL(WINAPI* seek_fn)(HANDLE, int64_t, int64_t*, DWORD);
typedef BOOL(WINAPI* fsize_fn)(HANDLE, int64_t*);
typedef BOOL(WINAPI* attrex_fn)(const wchar16*, int, void*);
typedef DWORD(WINAPI* attr_fn)(const wchar16*);
typedef BOOL(WINAPI* setattr_fn)(const wchar16*, DWORD);
typedef HANDLE(WINAPI* ffirst_fn)(const wchar16*, void*);
typedef BOOL(WINAPI* fnext_fn)(HANDLE, void*);
typedef BOOL(WINAPI* mkdir_fn)(const wchar16*, void*);
typedef BOOL(WINAPI* path1_fn)(const wchar16*);
typedef BOOL(WINAPI* move_fn)(const wchar16*, const wchar16*, DWORD);
typedef DWORD(WINAPI* full_fn)(const wchar16*, DWORD, wchar16*, wchar16**);
typedef DWORD(WINAPI* getcwd_fn)(DWORD, wchar16*);
typedef HANDLE(WINAPI* stdh_fn)(DWORD);
typedef DWORD(WINAPI* ftype_fn)(HANDLE);
typedef BOOL(WINAPI* finfo_fn)(HANDLE, void*);
typedef BOOL(WINAPI* settime_fn)(HANDLE, const uint64_t*, const uint64_t*, const uint64_t*);
typedef BOOL(WINAPI* pipe_fn)(HANDLE*, HANDLE*, void*, DWORD);
typedef DWORD(WINAPI* getenv_fn)(const wchar16*, wchar16*, DWORD);
typedef BOOL(WINAPI* setenv_fn)(const wchar16*, const wchar16*);
typedef BOOL(WINAPI* cproc_fn)(const wchar16*, wchar16*, void*, void*, BOOL, DWORD, void*, const wchar16*, void*,
                               void*);
typedef DWORD(WINAPI* wait_fn)(HANDLE, DWORD);
typedef BOOL(WINAPI* exitcode_fn)(HANDLE, DWORD*);
typedef DWORD(WINAPI* tmppath_fn)(DWORD, wchar16*);
typedef unsigned(WINAPI* tmpname_fn)(const wchar16*, const wchar16*, unsigned, wchar16*);

static HANDLE u_CreateFileW(const wchar16* n, DWORD a, DWORD s, DWORD d, DWORD f) {
  CACHE(fn, "CreateFileW", createfile_fn);
  return fn ? fn(n, a, s, 0, d, f, 0) : (HANDLE)-1;
}
static BOOL u_ReadFile(HANDLE h, void* b, DWORD n, DWORD* got) {
  CACHE(fn, "ReadFile", rw_fn);
  return fn ? fn(h, b, n, got, 0) : 0;
}
static BOOL u_WriteFile(HANDLE h, const void* b, DWORD n, DWORD* got) {
  CACHE(fn, "WriteFile", rw_fn);
  return fn ? fn(h, (void*)b, n, got, 0) : 0;
}
static BOOL u_CloseHandle(HANDLE h) {
  CACHE(fn, "CloseHandle", close_fn);
  return fn ? fn(h) : 0;
}
static BOOL u_Seek(HANDLE h, int64_t d, int64_t* np, DWORD m) {
  CACHE(fn, "SetFilePointerEx", seek_fn);
  return fn ? fn(h, d, np, m) : 0;
}
static DWORD u_FileType(HANDLE h) {
  CACHE(fn, "GetFileType", ftype_fn);
  return fn ? fn(h) : 0;
}

/* ---------- estado por processo ---------- */
#define UFD_MAX 512
struct ufd {
  HANDLE h;
  int used;
  int text;      /* traduz \r\n */
  int append;
  int peek;      /* byte guardado na traducao de \r (-1 = nada) */
  int is_pipe;
  int u8;        /* _O_U8TEXT/_O_WTEXT: so muda o fgetwc/fputwc */
};
struct ucrt_state {
  struct ufd fd[UFD_MAX];
  unsigned rand_seed;
  char* strtok_p;
  wchar16* wcstok_p;
  int tm[11];
  char ctime_buf[32];
  int umask;
  unsigned long doserrno;
  char* pgmptr;
  struct envc {
    wchar16* name;
    wchar16* val;
    struct envc* next;
  } * envcache;
  void* iph;           /* _set_invalid_parameter_handler */
  void* iph_thread;    /* _set_thread_local_invalid_parameter_handler */
  volatile int lock;
};

static struct ucrt_state* us(void) {
  struct wproc* p = wp();
  struct ucrt_state* s = (struct ucrt_state*)p->ucrt;
  int i;
  if (s) return s;
  s = (struct ucrt_state*)wzalloc(sizeof(*s));
  if (!s) return 0;
  for (i = 0; i < UFD_MAX; i++) s->fd[i].peek = -1;
  for (i = 0; i < 3; i++) {
    s->fd[i].used = 1;
    s->fd[i].text = 1;
  }
  s->rand_seed = 1;
  /* fds 3+ que o pai passou pelo lpReserved2 do CreateProcess (spawn_w num
   * pai daqui, ou o libuv): int n; marcas[n]; HANDLE[n]. O proc.c ja tirou os
   * que nao tem objeto neste processo. Um shell (busybox-w32) abre o pipe no
   * pai e faz o _dup2 no filho: sem isto o filho nao achava o fd. */
  if (p->res2) {
    uint32_t len;
    int cnt = 0;
    memcpy(&len, p->res2, 4);
    if (len >= 4) memcpy(&cnt, p->res2 + 4, 4);
    if (cnt > UFD_MAX) cnt = UFD_MAX;
    if (cnt > 3 && len >= 4 + (uint32_t)cnt * (1 + (uint32_t)sizeof(HANDLE)))
      for (i = 3; i < cnt; i++) {
        uint8_t fl = p->res2[8 + i];
        HANDLE h;
        memcpy(&h, p->res2 + 8 + cnt + i * sizeof(HANDLE), sizeof(h));
        if (!(fl & 1) || !h || h == (HANDLE)-1) continue;
        s->fd[i].used = 1;
        s->fd[i].h = h;
        s->fd[i].text = (fl & 0x80) != 0;
        s->fd[i].append = (fl & 0x20) != 0;
        s->fd[i].is_pipe = (fl & 0x08) != 0;
      }
  }
  if (!__sync_bool_compare_and_swap(&p->ucrt, 0, s)) {
    k_free(s);
    s = (struct ucrt_state*)p->ucrt;
  }
  return s;
}
static void ulock(struct ucrt_state* s) {
  while (__sync_lock_test_and_set(&s->lock, 1)) k_thread_yield();
}
static void uunlock(struct ucrt_state* s) { __sync_lock_release(&s->lock); }

static void set_errno(int e) {
  typedef int*(WCDECL * fn)(void);
  CACHE(f, "_errno", fn);
  if (f) *f() = e;
}
static int get_errno(void) {
  typedef int*(WCDECL * fn)(void);
  CACHE(f, "_errno", fn);
  return f ? *f() : 0;
}
static int errno_from_win(DWORD e) {
  switch (e) {
    case 2: case 3: case 15: case 123: case 161: case 206: return U_ENOENT;
    case 5: case 19: case 32: case 33: return U_EACCES;
    case 6: return U_EBADF;
    case 8: case 14: return U_ENOMEM;
    case 80: case 183: return U_EEXIST;
    case 145: return U_ENOTEMPTY;
    case 4: return U_EMFILE;
    case 87: return U_EINVAL;
    default: return U_EINVAL;
  }
}
static void set_errno_win(void) {
  struct ucrt_state* s = us();
  DWORD e = wget_lasterr();
  if (s) s->doserrno = e;
  set_errno(errno_from_win(e));
}

static void* umalloc(size_t n) {
  typedef void*(WCDECL * fn)(size_t);
  CACHE(f, "malloc", fn);
  return f ? f(n) : 0;
}
static void ufree(void* p) {
  typedef void(WCDECL * fn)(void*);
  CACHE(f, "free", fn);
  if (f && p) f(p);
}

/* UTF-8 <-> UTF-16 em memoria do k_malloc (temporarios) */
static wchar16* to16(const char* s) { return s ? wdup8to16(s) : 0; }
static char* to8(const wchar16* s) { return s ? wdup16to8(s) : 0; }
static wchar16* wdup_prog(const wchar16* s) {
  size_t n = wstrlen16(s);
  wchar16* d = (wchar16*)umalloc((n + 1) * 2);
  if (d) memcpy(d, s, (n + 1) * 2);
  return d;
}
static char* dup_prog(const char* s) {
  size_t n = strlen(s);
  char* d = (char*)umalloc(n + 1);
  if (d) memcpy(d, s, n + 1);
  return d;
}

/* ---------- console / std ---------- */
static HANDLE std_handle(int fd) {
  struct wproc* p = wp();
  CACHE(f, "GetStdHandle", stdh_fn);
  if (fd < 0 || fd > 2) return (HANDLE)-1;
  if (!p->std[fd]) return 0; /* console */
  return f ? f((DWORD)(-10 - fd)) : 0;
}

/* ---------- fd ---------- */
static struct ufd* fd_get(int fd) {
  struct ucrt_state* s = us();
  if (!s || fd < 0 || fd >= UFD_MAX || !s->fd[fd].used) {
    set_errno(U_EBADF);
    return 0;
  }
  return &s->fd[fd];
}
static int fd_new(HANDLE h, int flags) {
  struct ucrt_state* s = us();
  int i;
  if (!s) return -1;
  ulock(s);
  for (i = 3; i < UFD_MAX; i++)
    if (!s->fd[i].used) {
      memset(&s->fd[i], 0, sizeof(s->fd[i]));
      s->fd[i].used = 1;
      s->fd[i].h = h;
      s->fd[i].peek = -1;
      s->fd[i].text = (flags & O_TEXT_) || (!(flags & (O_BINARY_ | O_WTEXT_ | O_U16TEXT_ | O_U8TEXT_)) && !(wp()->fmode & O_BINARY_));
      s->fd[i].u8 = (flags & (O_WTEXT_ | O_U16TEXT_ | O_U8TEXT_)) != 0;
      s->fd[i].append = (flags & O_APPEND_) != 0;
      s->fd[i].is_pipe = u_FileType(h) == 3;
      uunlock(s);
      return i;
    }
  uunlock(s);
  set_errno(U_EMFILE);
  return -1;
}
static HANDLE fd_handle(int fd) {
  struct ufd* d;
  if (fd >= 0 && fd <= 2) {
    struct ucrt_state* s = us();
    if (s && s->fd[fd].h) return s->fd[fd].h; /* _dup2 em cima do std */
    return std_handle(fd);
  }
  d = fd_get(fd);
  return d ? d->h : (HANDLE)-1;
}

static int raw_write(int fd, HANDLE h, const char* p, unsigned n) {
  DWORD got = 0;
  /* TerminateProcess de fora (proc.c wproc_terminate): a tarefa principal so
   * ve o pedido no proximo giro (ate 20 ms) e as threads seguem ate la. Um
   * shell cujo filho acabou de ser morto junto iria ao comando seguinte e
   * escreveria no pipe do pai ("sleep 60; echo x" morto mostrava o x). */
  {
    struct wproc* pr = wp();
    volatile int z = 0;
    while (pr && pr->exit_req && pr->no_detach) k_futex_wait(&z, 0, 50);
  }
  if (!h && fd >= 1 && fd <= 2) {
    wcon_write(p, n);
    return (int)n;
  }
  if (!h) return (int)n;
  if (!u_WriteFile(h, p, n, &got)) {
    set_errno_win();
    return -1;
  }
  return (int)got;
}

static WCDECL int64_t u_lseeki64(int fd, int64_t off, int whence);

static WCDECL int u_write(int fd, const void* buf, unsigned n) {
  struct ucrt_state* s = us();
  struct ufd* d;
  HANDLE h;
  const char* p = (const char*)buf;
  if (!s || fd < 0 || fd >= UFD_MAX || !s->fd[fd].used) {
    set_errno(U_EBADF);
    return -1;
  }
  d = &s->fd[fd];
  h = fd_handle(fd);
  if (h == (HANDLE)-1) {
    set_errno(U_EBADF);
    return -1;
  }
  if (d->append && h) u_Seek(h, 0, 0, 2);
  if (!d->text || (!h && fd <= 2)) return raw_write(fd, h, p, n) < 0 ? -1 : (int)n;
  {
    char tmp[1024];
    unsigned i = 0, k = 0;
    while (i < n) {
      if (p[i] == '\n') tmp[k++] = '\r';
      tmp[k++] = p[i++];
      if (k >= sizeof(tmp) - 2) {
        if (raw_write(fd, h, tmp, k) < 0) return -1;
        k = 0;
      }
    }
    if (k && raw_write(fd, h, tmp, k) < 0) return -1;
  }
  return (int)n;
}

static int console_read(char* buf, unsigned n) {
  unsigned k = 0;
  while (k < n) {
    int c = wcon_getc();
    if (c < 0) break;
    buf[k++] = (char)c;
    if (c == '\n') break;
  }
  return (int)k;
}

static WCDECL int u_read(int fd, void* buf, unsigned n) {
  struct ucrt_state* s = us();
  struct ufd* d;
  HANDLE h;
  DWORD got = 0;
  char* p = (char*)buf;
  unsigned i, k;
  if (!s || fd < 0 || fd >= UFD_MAX || !s->fd[fd].used) {
    set_errno(U_EBADF);
    return -1;
  }
  d = &s->fd[fd];
  if (!n) return 0;
  h = fd_handle(fd);
  if (h == (HANDLE)-1) {
    set_errno(U_EBADF);
    return -1;
  }
  if (!h) return fd == 0 ? console_read(p, n) : 0;
  k = 0;
  if (d->peek >= 0) {
    p[k++] = (char)d->peek;
    d->peek = -1;
  }
  if (k < n) {
    if (!u_ReadFile(h, p + k, n - k, &got)) {
      DWORD e = wget_lasterr();
      if (e != 109 /* ERROR_BROKEN_PIPE */ && e != 38 /* HANDLE_EOF */) {
        set_errno_win();
        return -1;
      }
      got = 0;
    }
    k += got;
  }
  if (!d->text) return (int)k;
  /* \r\n -> \n; um \r no fim olha o proximo byte */
  {
    unsigned o = 0;
    for (i = 0; i < k; i++) {
      if (p[i] == 0x1A && !d->is_pipe) break; /* Ctrl-Z: fim do texto */
      if (p[i] == '\r') {
        if (i + 1 < k) {
          if (p[i + 1] == '\n') continue;
        } else {
          char c;
          DWORD g = 0;
          if (u_ReadFile(h, &c, 1, &g) && g == 1) {
            if (c == '\n') {
              p[o++] = '\n';
              continue;
            }
            d->peek = (unsigned char)c;
          }
        }
      }
      p[o++] = p[i];
    }
    if (!o && k) return u_read(fd, buf, n); /* so \r no meio: tenta de novo */
    return (int)o;
  }
}

static WCDECL int64_t u_lseeki64(int fd, int64_t off, int whence) {
  HANDLE h = fd_handle(fd);
  struct ufd* d = fd_get(fd);
  int64_t np = 0;
  if (!d || !h || h == (HANDLE)-1) {
    set_errno(U_EBADF);
    return -1;
  }
  if (d->is_pipe) {
    set_errno(U_ESPIPE);
    return -1;
  }
  if (whence == 1 && d->peek >= 0) off -= 1;
  d->peek = -1;
  if (!u_Seek(h, off, &np, (DWORD)whence)) {
    set_errno_win();
    return -1;
  }
  return np;
}
static WCDECL long u_lseek(int fd, long off, int whence) { return (long)u_lseeki64(fd, off, whence); }
static WCDECL int64_t u_telli64(int fd) { return u_lseeki64(fd, 0, 1); }

static WCDECL int u_close(int fd) {
  struct ucrt_state* s = us();
  struct ufd* d = fd_get(fd);
  int i, shared = 0;
  if (!d) return -1;
  if (fd <= 2) {
    if (d->h) {
      u_CloseHandle(d->h);
      d->h = 0;
    }
    return 0;
  }
  /* handle dividido com outro fd (_dup)? so o ultimo fecha */
  for (i = 0; i < UFD_MAX; i++)
    if (i != fd && s->fd[i].used && s->fd[i].h == d->h) shared = 1;
  if (!shared && d->h) u_CloseHandle(d->h);
  d->used = 0;
  d->h = 0;
  return 0;
}

static int open_common(const wchar16* path, int flags, int share, int pmode) {
  DWORD acc, disp, fl = 0x80 /* NORMAL */;
  HANDLE h;
  int fd;
  (void)pmode;
  switch (flags & 3) {
    case O_WRONLY_: acc = 0x40000000u; break;
    case O_RDWR_: acc = 0xC0000000u; break;
    default: acc = 0x80000000u;
  }
  if ((flags & (O_CREAT_ | O_EXCL_)) == (O_CREAT_ | O_EXCL_)) disp = 1;      /* CREATE_NEW */
  else if ((flags & (O_CREAT_ | O_TRUNC_)) == (O_CREAT_ | O_TRUNC_)) disp = 2; /* CREATE_ALWAYS */
  else if (flags & O_CREAT_) disp = 4;                                       /* OPEN_ALWAYS */
  else if (flags & O_TRUNC_) disp = 5;                                       /* TRUNCATE_EXISTING */
  else disp = 3;                                                             /* OPEN_EXISTING */
  if (flags & O_TEMPORARY_) fl |= 0x04000000u;
  if ((flags & O_CREAT_) && !(pmode & 0x80)) fl = 1; /* _S_IWRITE ausente: so leitura */
  (void)share;
  h = u_CreateFileW(path, acc, 7, disp, fl);
  if (h == (HANDLE)-1 || !h) {
    DWORD e = wget_lasterr();
    /* uma pasta: o CRT diz EACCES */
    set_errno_win();
    if (e == 5) set_errno(U_EACCES);
    return -1;
  }
  fd = fd_new(h, flags);
  if (fd < 0) u_CloseHandle(h);
  return fd;
}
static WCDECL int u_wopen(const wchar16* path, int flags, ...) {
  __builtin_ms_va_list ap;
  int pm = 0x180;
  if (flags & O_CREAT_) {
    __builtin_ms_va_start(ap, flags);
    pm = __builtin_va_arg(ap, int);
    __builtin_ms_va_end(ap);
  }
  return open_common(path, flags, 0, pm);
}
static WCDECL int u_open(const char* path, int flags, ...) {
  __builtin_ms_va_list ap;
  int pm = 0x180, r;
  wchar16* w = to16(path);
  if (flags & O_CREAT_) {
    __builtin_ms_va_start(ap, flags);
    pm = __builtin_va_arg(ap, int);
    __builtin_ms_va_end(ap);
  }
  if (!w) {
    set_errno(U_ENOMEM);
    return -1;
  }
  r = open_common(w, flags, 0, pm);
  k_free(w);
  return r;
}
static WCDECL int u_sopen(const char* path, int flags, int share, ...) {
  __builtin_ms_va_list ap;
  int pm = 0x180, r;
  wchar16* w = to16(path);
  if (flags & O_CREAT_) {
    __builtin_ms_va_start(ap, share);
    pm = __builtin_va_arg(ap, int);
    __builtin_ms_va_end(ap);
  }
  if (!w) return -1;
  r = open_common(w, flags, share, pm);
  k_free(w);
  return r;
}
/* _sopen_s/_sopen_dispatch: o descritor sai em *fd e o retorno e o errno.
 * O fbclient.dll (FlameRobin) usa o _sopen_dispatch ao conectar. */
static int sopen_out(int* fd, int r) {
  if (fd) *fd = r;
  return r < 0 ? (get_errno() ? get_errno() : U_EACCES) : 0;
}
static WCDECL int u_wsopen_dispatch(const wchar16* path, int flags, int share, int pm, int* fd, int secure) {
  (void)secure;
  if (fd) *fd = -1;
  if (!path || !fd) {
    set_errno(U_EINVAL);
    return U_EINVAL;
  }
  return sopen_out(fd, open_common(path, flags, share, pm));
}
static WCDECL int u_sopen_dispatch(const char* path, int flags, int share, int pm, int* fd, int secure) {
  wchar16* w;
  int r;
  (void)secure;
  if (fd) *fd = -1;
  if (!path || !fd) {
    set_errno(U_EINVAL);
    return U_EINVAL;
  }
  w = to16(path);
  if (!w) {
    set_errno(U_ENOMEM);
    return U_ENOMEM;
  }
  r = open_common(w, flags, share, pm);
  k_free(w);
  return sopen_out(fd, r);
}
static WCDECL int u_sopen_s(int* fd, const char* path, int flags, int share, int pm) {
  return u_sopen_dispatch(path, flags, share, pm, fd, 1);
}
static WCDECL int u_wsopen_s(int* fd, const wchar16* path, int flags, int share, int pm) {
  return u_wsopen_dispatch(path, flags, share, pm, fd, 1);
}
static WCDECL int u_wcreat(const wchar16* path, int pm) { return open_common(path, O_WRONLY_ | O_CREAT_ | O_TRUNC_, 0, pm); }
static WCDECL int u_creat(const char* path, int pm) {
  wchar16* w = to16(path);
  int r = w ? open_common(w, O_WRONLY_ | O_CREAT_ | O_TRUNC_, 0, pm) : -1;
  k_free(w);
  return r;
}
static WCDECL int u_open_osfhandle(intptr_t h, int flags) { return fd_new((HANDLE)h, flags); }
static WCDECL intptr_t u_get_osfhandle(int fd) {
  HANDLE h;
  if (fd >= 0 && fd <= 2) {
    h = fd_handle(fd);
    if (h) return (intptr_t)h;
    return fd == 0 ? 0x10 : fd == 1 ? 0x14 : 0x18; /* console (compat.c) */
  }
  h = fd_handle(fd);
  return h ? (intptr_t)h : -1;
}
static WCDECL int u_dup(int fd) {
  struct ufd* d = fd_get(fd);
  int n;
  HANDLE h;
  if (!d) return -1;
  h = fd_handle(fd);
  if (!h) {
    set_errno(U_EBADF);
    return -1;
  }
  n = fd_new(h, d->text ? O_TEXT_ : O_BINARY_);
  return n;
}
static WCDECL int u_dup2(int fd, int to) {
  struct ucrt_state* s = us();
  struct ufd* d = fd_get(fd);
  if (!d || to < 0 || to >= UFD_MAX) return -1;
  if (fd == to) return 0;
  if (s->fd[to].used && to > 2) u_close(to);
  s->fd[to] = *d;
  s->fd[to].used = 1;
  if (to <= 2) s->fd[to].h = fd_handle(fd);
  return 0;
}
static WCDECL int u_commit(int fd) {
  typedef BOOL(WINAPI * fn)(HANDLE);
  CACHE(f, "FlushFileBuffers", fn);
  HANDLE h = fd_handle(fd);
  if (h && h != (HANDLE)-1 && f) f(h);
  return 0;
}
static WCDECL int u_chsize_s(int fd, int64_t size) {
  typedef BOOL(WINAPI * fn)(HANDLE);
  CACHE(f, "SetEndOfFile", fn);
  HANDLE h = fd_handle(fd);
  int64_t cur = 0;
  if (!h || h == (HANDLE)-1 || !f) return U_EBADF;
  u_Seek(h, 0, &cur, 1);
  if (!u_Seek(h, size, 0, 0) || !f(h)) {
    u_Seek(h, cur, 0, 0);
    set_errno_win();
    return get_errno();
  }
  u_Seek(h, cur, 0, 0);
  return 0;
}
static WCDECL int u_chsize(int fd, long size) { return u_chsize_s(fd, size) ? -1 : 0; }
static WCDECL int u_locking(int fd, int mode, long n) {
  (void)fd; (void)mode; (void)n;
  return 0;
}
static WCDECL int u_isatty(int fd) {
  HANDLE h;
  if (fd < 0 || fd > 2) {
    h = fd_handle(fd);
    return h && h != (HANDLE)-1 && u_FileType(h) == 2 ? 0x40 : 0;
  }
  return std_handle(fd) == 0 ? 0x40 : 0;
}
static WCDECL int u_setmode(int fd, int mode) {
  struct ufd* d = fd_get(fd);
  int old;
  if (!d) return -1;
  old = d->text ? O_TEXT_ : O_BINARY_;
  if (d->u8) old = O_U8TEXT_;
  d->text = (mode & O_TEXT_) != 0;
  d->u8 = (mode & (O_WTEXT_ | O_U16TEXT_ | O_U8TEXT_)) != 0;
  return old;
}
static WCDECL int u_pipe(int* fds, unsigned size, int mode) {
  CACHE(f, "CreatePipe", pipe_fn);
  HANDLE r = 0, w = 0;
  if (!f || !f(&r, &w, 0, size)) {
    set_errno(U_EMFILE);
    return -1;
  }
  fds[0] = fd_new(r, mode ? mode : O_BINARY_);
  fds[1] = fd_new(w, mode ? mode : O_BINARY_);
  return 0;
}

/* ---------- FILE ---------- */
#define UF_MAGIC 0x55465031u
#define UF_R 1
#define UF_W 2
#define UF_BUF 4096
struct ufile {
  uint8_t pad[28];
  int fd;              /* FILE._file (offset 28), como o crt.c */
  uint8_t rest[16];
  uint32_t magic;
  int mode;
  int eof, err;
  int ungot;           /* -1 = nada */
  char* buf;
  int rpos, rlen;      /* leitura */
  int wlen;            /* escrita pendente */
  int unbuf;
  int last_w;
};
_Static_assert(__builtin_offsetof(struct ufile, fd) == 28, "FILE._file");

static void* iob_of(int i) {
  typedef void*(WCDECL * fn)(unsigned);
  CACHE(f, "__acrt_iob_func", fn);
  return f ? f((unsigned)i) : 0;
}
static int std_index(void* f) {
  int i;
  for (i = 0; i < 3; i++)
    if (f == iob_of(i)) return i;
  return -1;
}
static struct ufile* uf(void* f) {
  struct ufile* u = (struct ufile*)f;
  return u && std_index(f) < 0 && u->magic == UF_MAGIC ? u : 0;
}

static int uf_flush(struct ufile* u) {
  int r = 0;
  if (u->wlen) {
    if (u_write(u->fd, u->buf, (unsigned)u->wlen) < 0) {
      u->err = 1;
      r = -1;
    }
    u->wlen = 0;
  }
  return r;
}
/* larga o que estava lido adiante e volta o arquivo para a posicao logica */
static void uf_drop_read(struct ufile* u) {
  if (u->rlen > u->rpos) u_lseeki64(u->fd, -(int64_t)(u->rlen - u->rpos), 1);
  u->rpos = u->rlen = 0;
  u->ungot = -1;
}

static struct ufile* uf_new(int fd, int mode) {
  struct ufile* u = (struct ufile*)wzalloc(sizeof(*u));
  if (!u) return 0;
  u->buf = (char*)k_malloc(UF_BUF);
  if (!u->buf) {
    k_free(u);
    return 0;
  }
  u->magic = UF_MAGIC;
  u->fd = fd;
  u->mode = mode;
  u->ungot = -1;
  return u;
}

/* "r", "w+b", "a", "rt, ccs=UTF-8", "wx", "rN"... */
static int parse_mode(const char* m, int* oflags, int* umode) {
  int f = 0, mm = 0;
  switch (*m++) {
    case 'r': f = O_RDONLY_; mm = UF_R; break;
    case 'w': f = O_WRONLY_ | O_CREAT_ | O_TRUNC_; mm = UF_W; break;
    case 'a': f = O_WRONLY_ | O_CREAT_ | O_APPEND_; mm = UF_W; break;
    default: return -1;
  }
  for (; *m && *m != ','; m++) {
    if (*m == '+') {
      f = (f & ~3) | O_RDWR_;
      mm = UF_R | UF_W;
    } else if (*m == 'b') f |= O_BINARY_;
    else if (*m == 't') f |= O_TEXT_;
    else if (*m == 'x') f |= O_EXCL_;
    else if (*m == 'D') f |= O_TEMPORARY_;
  }
  if (*m == ',' && strstr(m, "UTF")) f |= O_U8TEXT_;
  *oflags = f;
  *umode = mm;
  return 0;
}

static void* fopen_w(const wchar16* path, const char* mode) {
  int of, um, fd;
  struct ufile* u;
  if (!path || !mode || parse_mode(mode, &of, &um) < 0) {
    set_errno(U_EINVAL);
    return 0;
  }
  fd = open_common(path, of, 0, 0x180);
  if (fd < 0) return 0;
  u = uf_new(fd, um);
  if (!u) {
    u_close(fd);
    set_errno(U_ENOMEM);
    return 0;
  }
  return u;
}
static WCDECL void* u_wfopen(const wchar16* path, const wchar16* mode) {
  char m[16];
  int i;
  void* r;
  if (!mode) return 0;
  for (i = 0; i < 15 && mode[i]; i++) m[i] = (char)mode[i];
  m[i] = 0;
  r = fopen_w(path, m);
  return r;
}
static WCDECL void* u_wfsopen(const wchar16* path, const wchar16* mode, int share) {
  (void)share;
  return u_wfopen(path, mode);
}
static WCDECL void* u_fopen(const char* path, const char* mode);
static WCDECL void* u_fsopen(const char* path, const char* mode, int share) {
  (void)share;
  return u_fopen(path, mode);
}
static WCDECL void* u_fopen(const char* path, const char* mode) {
  wchar16* w = to16(path);
  void* r;
  if (!w) {
    set_errno(U_EINVAL);
    return 0;
  }
  r = fopen_w(w, mode);
  k_free(w);
  return r;
}
static WCDECL int u_fopen_s(void** out, const char* path, const char* mode) {
  if (!out) return U_EINVAL;
  *out = u_fopen(path, mode);
  return *out ? 0 : get_errno();
}
static WCDECL int u_wfopen_s(void** out, const wchar16* path, const wchar16* mode) {
  if (!out) return U_EINVAL;
  *out = u_wfopen(path, mode);
  return *out ? 0 : get_errno();
}
static WCDECL void* u_fdopen(int fd, const char* mode) {
  int of, um;
  if (!fd_get(fd) || !mode || parse_mode(mode, &of, &um) < 0) return 0;
  if (fd <= 2) return iob_of(fd);
  return uf_new(fd, um);
}
static WCDECL void* u_wfdopen(int fd, const wchar16* mode) {
  char m[16];
  int i;
  for (i = 0; i < 15 && mode && mode[i]; i++) m[i] = (char)mode[i];
  m[i] = 0;
  return u_fdopen(fd, m);
}

static WCDECL int u_fclose(void* f) {
  struct ufile* u = uf(f);
  int r;
  if (!u) return std_index(f) >= 0 ? 0 : -1;
  r = uf_flush(u);
  if (u_close(u->fd) < 0) r = -1;
  u->magic = 0;
  k_free(u->buf);
  k_free(u);
  return r;
}
static WCDECL int u_fcloseall(void) { return 0; }

static WCDECL size_t u_fwrite(const void* p, size_t sz, size_t n, void* f) {
  struct ufile* u = uf(f);
  size_t total = sz * n, done = 0;
  int si;
  if (!total) return 0;
  if (!u) {
    si = std_index(f);
    if (si < 0) return 0;
    return u_write(si, p, (unsigned)total) < 0 ? 0 : n;
  }
  if (!(u->mode & UF_W)) {
    u->err = 1;
    return 0;
  }
  if (u->rlen || u->ungot >= 0) uf_drop_read(u);
  u->last_w = 1;
  while (done < total) {
    size_t k = total - done;
    if (k >= UF_BUF && !u->wlen) {
      if (u_write(u->fd, (const char*)p + done, (unsigned)k) < 0) {
        u->err = 1;
        break;
      }
      done += k;
      break;
    }
    if (k > (size_t)(UF_BUF - u->wlen)) k = (size_t)(UF_BUF - u->wlen);
    memcpy(u->buf + u->wlen, (const char*)p + done, k);
    u->wlen += (int)k;
    done += k;
    if (u->wlen == UF_BUF && uf_flush(u) < 0) break;
  }
  if (u->unbuf) uf_flush(u);
  return sz ? done / sz : 0;
}
static WCDECL int u_fputc(int c, void* f) {
  char ch = (char)c;
  return u_fwrite(&ch, 1, 1, f) == 1 ? (c & 0xFF) : -1;
}
/* putchar pelo fd 1 de verdade (o do crt.c so escreve no console: num shell
 * com a saida num arquivo ou pipe o "\n" do date e do find sumia) */
static WCDECL int u_putchar(int c) { return u_fputc(c, iob_of(1)); }
static WCDECL int u_fputs(const char* s, void* f) {
  size_t n = strlen(s);
  return u_fwrite(s, 1, n, f) == n ? 0 : -1;
}
static WCDECL int u_fflush(void* f) {
  struct ufile* u;
  if (!f) return 0; /* fflush(NULL): os nossos escrevem no fwrite grande ou no fclose */
  u = uf(f);
  if (!u) return 0;
  if (u->rlen || u->ungot >= 0) {
    uf_drop_read(u);
    return 0;
  }
  return uf_flush(u);
}
/* _flushall: os nossos so seguram escrita ate o proximo fwrite grande ou
 * fclose; nao ha lista de abertos. */
static WCDECL int u_flushall(void) { return 0; }
/* _get_stream_buffer_pointers: o basic_filebuf da STL do MSVC usa os campos
 * _ptr/_base/_cnt do FILE (offsets 0, 8, 16) como area de get/put. Com _cnt
 * em 0 ela vai sempre ao fgetc/fputc; o pad do nosso FILE fica para isso. */
static WCDECL int u_get_stream_buffer_pointers(void* f, char*** base, char*** ptr, int** cnt) {
  uint8_t* p = (uint8_t*)f;
  if (!f) return U_EINVAL;
  if (base) *base = (char**)(p + 8);
  if (ptr) *ptr = (char**)(p + 0);
  if (cnt) *cnt = (int*)(p + 16);
  return 0;
}

static int uf_fill(struct ufile* u) {
  int n;
  if (u->wlen) uf_flush(u);
  u->last_w = 0;
  n = u_read(u->fd, u->buf, UF_BUF);
  if (n <= 0) {
    if (n < 0) u->err = 1;
    else u->eof = 1;
    u->rpos = u->rlen = 0;
    return -1;
  }
  u->rpos = 0;
  u->rlen = n;
  return 0;
}
static int std_getc(int si) {
  unsigned char c;
  HANDLE h = fd_handle(si);
  if (!h) return wcon_getc();
  return u_read(si, &c, 1) == 1 ? c : -1;
}
static WCDECL int u_fgetc(void* f) {
  struct ufile* u = uf(f);
  if (!u) {
    int si = std_index(f);
    return si == 0 ? std_getc(0) : -1;
  }
  if (u->ungot >= 0) {
    int c = u->ungot;
    u->ungot = -1;
    return c;
  }
  if (!(u->mode & UF_R)) {
    u->err = 1;
    return -1;
  }
  if (u->rpos >= u->rlen && uf_fill(u) < 0) return -1;
  return (unsigned char)u->buf[u->rpos++];
}
static WCDECL int u_ungetc(int c, void* f) {
  struct ufile* u = uf(f);
  if (!u || c < 0) return -1;
  if (u->ungot >= 0 && u->rpos > 0) {
    /* segundo ungetc: volta no buffer */
    u->buf[--u->rpos] = (char)u->ungot;
  }
  u->ungot = c & 0xFF;
  u->eof = 0;
  return c & 0xFF;
}
static WCDECL char* u_fgets(char* buf, int n, void* f) {
  int k = 0, c;
  if (!buf || n <= 0) return 0;
  if (!uf(f) && std_index(f) == 0 && !fd_handle(0)) {
    int len;
    if (n < 2) return 0;
    len = wcon_readline(buf, n - 1);
    if (len < 0) return 0;
    buf[len++] = '\n';
    buf[len] = 0;
    return buf;
  }
  while (k < n - 1) {
    c = u_fgetc(f);
    if (c < 0) break;
    buf[k++] = (char)c;
    if (c == '\n') break;
  }
  if (!k) return 0;
  buf[k] = 0;
  return buf;
}
static WCDECL size_t u_fread(void* p, size_t sz, size_t n, void* f) {
  struct ufile* u = uf(f);
  size_t total = sz * n, done = 0;
  char* d = (char*)p;
  if (!total) return 0;
  if (!u) {
    int si = std_index(f);
    if (si != 0) return 0;
    while (done < total) {
      int c = std_getc(0);
      if (c < 0) break;
      d[done++] = (char)c;
    }
    return sz ? done / sz : 0;
  }
  if (!(u->mode & UF_R)) {
    u->err = 1;
    return 0;
  }
  if (u->ungot >= 0 && done < total) {
    d[done++] = (char)u->ungot;
    u->ungot = -1;
  }
  while (done < total) {
    int k;
    if (u->rpos < u->rlen) {
      k = u->rlen - u->rpos;
      if ((size_t)k > total - done) k = (int)(total - done);
      memcpy(d + done, u->buf + u->rpos, (size_t)k);
      u->rpos += k;
      done += (size_t)k;
      continue;
    }
    if (u->wlen) uf_flush(u);
    if (total - done >= UF_BUF) {
      k = u_read(u->fd, d + done, (unsigned)(total - done > 0x40000000u ? 0x40000000u : total - done));
      if (k <= 0) {
        if (k < 0) u->err = 1;
        else u->eof = 1;
        break;
      }
      done += (size_t)k;
      continue;
    }
    if (uf_fill(u) < 0) break;
  }
  return sz ? done / sz : 0;
}
static WCDECL int64_t u_ftelli64(void* f) {
  struct ufile* u = uf(f);
  int64_t pos;
  if (!u) return std_index(f) >= 0 ? 0 : -1;
  pos = u_lseeki64(u->fd, 0, 1);
  if (pos < 0) return -1;
  pos -= (u->rlen - u->rpos);
  if (u->ungot >= 0) pos--;
  pos += u->wlen;
  return pos;
}
static WCDECL long u_ftell(void* f) { return (long)u_ftelli64(f); }
static WCDECL int u_fseeki64(void* f, int64_t off, int whence) {
  struct ufile* u = uf(f);
  if (!u) return std_index(f) >= 0 ? 0 : -1;
  if (whence == 1) off += u_ftelli64(f) - u_lseeki64(u->fd, 0, 1);
  if (uf_flush(u) < 0) return -1;
  u->rpos = u->rlen = 0;
  u->ungot = -1;
  if (u_lseeki64(u->fd, off, whence) < 0) return -1;
  u->eof = 0;
  return 0;
}
static WCDECL int u_fseek(void* f, long off, int whence) { return u_fseeki64(f, off, whence); }
static WCDECL void u_rewind(void* f) {
  struct ufile* u = uf(f);
  u_fseeki64(f, 0, 0);
  if (u) u->err = 0;
}
static WCDECL int u_fgetpos(void* f, int64_t* pos) {
  *pos = u_ftelli64(f);
  return *pos < 0 ? -1 : 0;
}
static WCDECL int u_fsetpos(void* f, const int64_t* pos) { return u_fseeki64(f, *pos, 0); }
static WCDECL int u_feof(void* f) {
  struct ufile* u = uf(f);
  return u ? u->eof && u->ungot < 0 : 0;
}
static WCDECL int u_ferror(void* f) {
  struct ufile* u = uf(f);
  return u ? u->err : 0;
}
static WCDECL void u_clearerr(void* f) {
  struct ufile* u = uf(f);
  if (u) u->eof = u->err = 0;
}
static WCDECL int u_setvbuf(void* f, char* b, int m, size_t n) {
  struct ufile* u = uf(f);
  (void)b; (void)n;
  if (u) u->unbuf = m == 4; /* _IONBF */
  return 0;
}
static WCDECL void u_setbuf(void* f, char* b) { u_setvbuf(f, b, b ? 0 : 4, 512); }
static WCDECL void* u_wfreopen(const wchar16* path, const wchar16* mode, void* f) {
  struct ufile* u = uf(f);
  char m[16];
  int i, of, um, fd;
  for (i = 0; i < 15 && mode && mode[i]; i++) m[i] = (char)mode[i];
  m[i] = 0;
  if (parse_mode(m, &of, &um) < 0) return 0;
  if (!path) return f; /* so muda o modo */
  if (u) {
    uf_flush(u);
    u_close(u->fd);
    fd = open_common(path, of, 0, 0x180);
    if (fd < 0) return 0;
    u->fd = fd;
    u->mode = um;
    u->rpos = u->rlen = u->wlen = 0;
    u->eof = u->err = 0;
    u->ungot = -1;
    return f;
  }
  /* stdin/stdout/stderr redirecionados para um arquivo */
  i = std_index(f);
  fd = open_common(path, of, 0, 0x180);
  if (fd < 0 || i < 0) return 0;
  u_dup2(fd, i);
  return f;
}
static WCDECL void* u_freopen(const char* path, const char* mode, void* f) {
  wchar16* wp_ = to16(path);
  wchar16 wm[16];
  int i;
  void* r;
  for (i = 0; i < 15 && mode && mode[i]; i++) wm[i] = (wchar16)(uint8_t)mode[i];
  wm[i] = 0;
  r = u_wfreopen(wp_, wm, f);
  k_free(wp_);
  return r;
}
static WCDECL void* u_tmpfile(void) {
  CACHE(tp, "GetTempPathW", tmppath_fn);
  CACHE(tn, "GetTempFileNameW", tmpname_fn);
  wchar16 dir[260], name[300];
  static const wchar16 pre[] = {'t', 'm', 'p', 0};
  int fd;
  struct ufile* u;
  if (!tp || !tn || !tp(260, dir) || !tn(dir, pre, 0, name)) return 0;
  fd = open_common(name, O_RDWR_ | O_CREAT_ | O_TRUNC_ | O_BINARY_ | O_TEMPORARY_, 0, 0x180);
  if (fd < 0) return 0;
  u = uf_new(fd, UF_R | UF_W);
  return u;
}

/* wide: o arquivo e UTF-8 */
static WCDECL unsigned short u_fgetwc(void* f) {
  int c = u_fgetc(f), n, i;
  unsigned v;
  if (c < 0) return 0xFFFF;
  if (c < 0x80) return (unsigned short)c;
  n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
  v = (unsigned)c & (0x3Fu >> n);
  for (i = 0; i < n; i++) {
    int d = u_fgetc(f);
    if (d < 0) break;
    v = (v << 6) | ((unsigned)d & 0x3F);
  }
  return v > 0xFFFF ? 0xFFFD : (unsigned short)v;
}
static WCDECL unsigned short u_fputwc(unsigned short c, void* f) {
  char b[4];
  int n = wutf16_to_8(&c, 1, b, 4);
  return u_fwrite(b, 1, (size_t)n, f) == (size_t)n ? c : 0xFFFF;
}
static WCDECL int u_fputws(const wchar16* s, void* f) {
  char b[512];
  size_t i = 0;
  if (!s) return -1;
  while (s[i]) {
    int k = 0;
    while (s[i] && k < (int)sizeof(b) - 4) k += wutf16_to_8(&s[i++], 1, b + k, 4);
    if (u_fwrite(b, 1, (size_t)k, f) != (size_t)k) return -1;
  }
  return 0;
}
static WCDECL unsigned short u_ungetwc(unsigned short c, void* f) {
  if (c < 0x80) return u_ungetc(c, f) < 0 ? 0xFFFF : c;
  return 0xFFFF;
}
static WCDECL int u_getc_nolock(void* f) { return u_fgetc(f); }
/* getc() do MinGW/msvcrt e uma macro: com _cnt em 0 (o FILE daqui nao usa o
 * buffer do programa) cada caractere vem por aqui */
static WCDECL int u_filbuf(void* f) { return u_fgetc(f); }
static WCDECL int u_flsbuf(int c, void* f) { return u_fputc(c, f); } /* o mesmo no putc() */
static WCDECL int u_fflush_nolock(void* f) { return u_fflush(f); }
static WCDECL void u_lock_file(void* f) { (void)f; }
static WCDECL int u_fileno(void* f) {
  int si = std_index(f);
  struct ufile* u;
  if (si >= 0) return si;
  u = uf(f);
  return u ? u->fd : -1;
}

/* printf para FILE: formata com o crt.c e escreve */
typedef int(WCDECL* vsprintf_fn)(uint64_t, char*, size_t, const char*, void*, msva);
typedef int(WCDECL* vswprintf_fn)(uint64_t, wchar16*, size_t, const wchar16*, void*, msva);
static vsprintf_fn crt_vsprintf(void) {
  CACHE(f, "__stdio_common_vsprintf", vsprintf_fn);
  return f;
}
static vswprintf_fn crt_vswprintf(void) {
  CACHE(f, "__stdio_common_vswprintf", vswprintf_fn);
  return f;
}
static char* format_a(const char* fmt, msva ap, int* len) {
  vsprintf_fn f = crt_vsprintf();
  char small[512];
  char* out;
  int n;
  if (!f) return 0;
  n = f(2, small, sizeof(small), fmt, 0, ap);
  if (n < 0) return 0;
  out = (char*)k_malloc((unsigned)n + 1);
  if (!out) return 0;
  if ((size_t)n < sizeof(small)) memcpy(out, small, (size_t)n + 1);
  else f(2, out, (size_t)n + 1, fmt, 0, ap);
  *len = n;
  return out;
}
static wchar16* format_w(const wchar16* fmt, msva ap, int* len) {
  vswprintf_fn f = crt_vswprintf();
  wchar16 one[2];
  wchar16* out;
  int n;
  if (!f) return 0;
  n = f(2, one, 1, fmt, 0, ap); /* bytes UTF-8 gerados: >= caracteres UTF-16 */
  if (n < 0) return 0;
  out = (wchar16*)k_malloc(((unsigned)n + 1) * 2);
  if (!out) return 0;
  f(2, out, (size_t)n + 1, fmt, 0, ap);
  *len = (int)wstrlen16(out);
  return out;
}
static WCDECL int u_vfprintf_common(uint64_t opt, void* f, const char* fmt, void* loc, msva ap) {
  int n = 0;
  char* s = format_a(fmt, ap, &n);
  (void)opt; (void)loc;
  if (!s) return -1;
  if (n) u_fwrite(s, 1, (size_t)n, f);
  k_free(s);
  return n;
}
static WCDECL int u_vfwprintf_common(uint64_t opt, void* f, const wchar16* fmt, void* loc, msva ap) {
  int n = 0, k;
  wchar16* s = format_w(fmt, ap, &n);
  char* a;
  (void)opt; (void)loc;
  if (!s) return -1;
  a = to8(s);
  k_free(s);
  if (!a) return -1;
  k = (int)strlen(a);
  if (k) u_fwrite(a, 1, (size_t)k, f);
  k_free(a);
  return n;
}
static WCDECL int u_fprintf(void* f, const char* fmt, ...) {
  __builtin_ms_va_list ap;
  int r;
  __builtin_ms_va_start(ap, fmt);
  r = u_vfprintf_common(0, f, fmt, 0, (msva)ap);
  __builtin_ms_va_end(ap);
  return r;
}
static WCDECL int u_vfprintf(void* f, const char* fmt, msva ap) { return u_vfprintf_common(0, f, fmt, 0, ap); }
static WCDECL int u_vswprintf_s(uint64_t opt, wchar16* buf, size_t n, const wchar16* fmt, void* loc, msva ap) {
  vswprintf_fn f = crt_vswprintf();
  int r, len;
  wchar16* full;
  (void)opt; (void)loc;
  if (!buf || !n || !f) return -1;
  full = format_w(fmt, ap, &len);
  if (!full) return -1;
  if ((size_t)len >= n) {
    buf[0] = 0;
    k_free(full);
    set_errno(U_ERANGE);
    return -1;
  }
  memcpy(buf, full, ((size_t)len + 1) * 2);
  k_free(full);
  r = len;
  return r;
}
static WCDECL int u_vsnwprintf_s(uint64_t opt, wchar16* buf, size_t n, size_t cnt, const wchar16* fmt, void* loc,
                                 msva ap) {
  int len;
  wchar16* full;
  size_t lim;
  (void)opt; (void)loc;
  if (!buf || !n) return -1;
  full = format_w(fmt, ap, &len);
  if (!full) return -1;
  lim = n - 1;
  if (cnt != (size_t)-1 && cnt < lim) lim = cnt;
  if ((size_t)len <= lim) {
    memcpy(buf, full, ((size_t)len + 1) * 2);
    k_free(full);
    return len;
  }
  memcpy(buf, full, lim * 2);
  buf[lim] = 0;
  k_free(full);
  return cnt == (size_t)-1 && lim == n - 1 ? -1 : -1;
}

/* ---------- sscanf ---------- */
static int sc_space(int c) { return c == ' ' || (c >= 9 && c <= 13); }
static WCDECL int u_vsscanf(uint64_t opt, const char* in, size_t len, const char* fmt, void* loc, msva ap) {
  const char* s = in;
  const char* end = len == (size_t)-1 ? in + strlen(in) : in + len;
  int count = 0;
  (void)opt; (void)loc;
  if (s >= end) return -1;
  while (*fmt) {
    int skip = 0, width = 0, lmod = 0;
    char conv;
    if (sc_space((unsigned char)*fmt)) {
      while (s < end && sc_space((unsigned char)*s)) s++;
      fmt++;
      continue;
    }
    if (*fmt != '%') {
      if (s >= end || *s != *fmt) return count;
      s++;
      fmt++;
      continue;
    }
    fmt++;
    if (*fmt == '%') {
      while (s < end && sc_space((unsigned char)*s)) s++;
      if (s >= end || *s != '%') return count;
      s++;
      fmt++;
      continue;
    }
    if (*fmt == '*') {
      skip = 1;
      fmt++;
    }
    while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
    for (;;) {
      if (*fmt == 'h') lmod = lmod == 1 ? 2 : 1;
      else if (*fmt == 'l') lmod = lmod == 3 ? 4 : 3;
      else if (*fmt == 'L' || *fmt == 'q' || *fmt == 'j' || *fmt == 'z' || *fmt == 't') lmod = 4;
      else if (*fmt == 'I' && fmt[1] == '6' && fmt[2] == '4') {
        lmod = 4;
        fmt += 2;
      } else if (*fmt == 'I' && fmt[1] == '3' && fmt[2] == '2') {
        lmod = 0;
        fmt += 2;
      } else break;
      fmt++;
    }
    conv = *fmt++;
    if (!conv) break;
    if (conv != 'c' && conv != '[' && conv != 'n')
      while (s < end && sc_space((unsigned char)*s)) s++;
    if (conv == 'n') {
      if (!skip) {
        void* p = MSARG(ap, void*);
        if (lmod == 4) *(long long*)p = s - in;
        else if (lmod == 2) *(char*)p = (char)(s - in);
        else if (lmod == 1) *(short*)p = (short)(s - in);
        else *(int*)p = (int)(s - in);
      }
      continue;
    }
    if (s >= end) return count ? count : -1;
    if (conv == 'd' || conv == 'i' || conv == 'u' || conv == 'x' || conv == 'X' || conv == 'o' || conv == 'p') {
      char tmp[72];
      int k = 0, base = conv == 'd' || conv == 'u' ? 10 : conv == 'o' ? 8 : conv == 'i' ? 0 : 16;
      char* e;
      unsigned long long v;
      int neg = 0;
      int w = width ? width : 70;
      if (w > 70) w = 70;
      while (s + k < end && k < w) {
        char c = s[k];
        if ((c == '-' || c == '+') && k == 0) {
          k++;
          continue;
        }
        if ((c >= '0' && c <= '9') || ((base == 16 || base == 0) && ((c | 32) >= 'a' && (c | 32) <= 'f')) ||
            ((base == 16 || base == 0) && (c | 32) == 'x' && k <= 2)) {
          k++;
          continue;
        }
        break;
      }
      memcpy(tmp, s, (size_t)k);
      tmp[k] = 0;
      if (tmp[0] == '-') neg = 1;
      v = strtoull(tmp + (tmp[0] == '-' || tmp[0] == '+'), &e, base);
      if (e == tmp + (tmp[0] == '-' || tmp[0] == '+')) return count;
      s += e - tmp;
      if (neg) v = (unsigned long long)(-(long long)v);
      if (!skip) {
        void* p = MSARG(ap, void*);
        if (conv == 'p' || lmod == 4) *(unsigned long long*)p = v;
        else if (lmod == 2) *(unsigned char*)p = (unsigned char)v;
        else if (lmod == 1) *(unsigned short*)p = (unsigned short)v;
        else *(unsigned*)p = (unsigned)v; /* l = 32 bits no Windows */
        count++;
      }
    } else if (conv == 'f' || conv == 'e' || conv == 'g' || conv == 'E' || conv == 'G' || conv == 'a' ||
               conv == 'A' || conv == 'F') {
      char tmp[128];
      int k = (int)(end - s);
      char* e;
      double v;
      if (width && k > width) k = width;
      if (k > 127) k = 127;
      memcpy(tmp, s, (size_t)k);
      tmp[k] = 0;
      v = strtod(tmp, &e);
      if (e == tmp) return count;
      s += e - tmp;
      if (!skip) {
        void* p = MSARG(ap, void*);
        if (lmod >= 3) *(double*)p = v;
        else *(float*)p = (float)v;
        count++;
      }
    } else if (conv == 's') {
      char* d = skip ? 0 : MSARG(ap, char*);
      int k = 0;
      while (s < end && !sc_space((unsigned char)*s) && (!width || k < width)) {
        if (d) {
          if (lmod == 3) ((wchar16*)d)[k] = (wchar16)(unsigned char)*s;
          else d[k] = *s;
        }
        k++;
        s++;
      }
      if (d) {
        if (lmod == 3) ((wchar16*)d)[k] = 0;
        else d[k] = 0;
        count++;
      }
    } else if (conv == 'c') {
      char* d = skip ? 0 : MSARG(ap, char*);
      int k, w = width ? width : 1;
      for (k = 0; k < w && s < end; k++, s++)
        if (d) {
          if (lmod == 3) ((wchar16*)d)[k] = (wchar16)(unsigned char)*s;
          else d[k] = *s;
        }
      if (d) count++;
    } else if (conv == '[') {
      char set[256];
      int neg = 0, k = 0;
      char* d = skip ? 0 : MSARG(ap, char*);
      memset(set, 0, sizeof(set));
      if (*fmt == '^') {
        neg = 1;
        fmt++;
      }
      if (*fmt == ']') set[(unsigned char)*fmt++] = 1;
      while (*fmt && *fmt != ']') {
        if (fmt[1] == '-' && fmt[2] && fmt[2] != ']') {
          int a = (unsigned char)fmt[0], b = (unsigned char)fmt[2];
          for (; a <= b; a++) set[a] = 1;
          fmt += 3;
        } else set[(unsigned char)*fmt++] = 1;
      }
      if (*fmt == ']') fmt++;
      while (s < end && (set[(unsigned char)*s] ^ neg) && (!width || k < width)) {
        if (d) {
          if (lmod == 3) ((wchar16*)d)[k] = (wchar16)(unsigned char)*s;
          else d[k] = *s;
        }
        k++;
        s++;
      }
      if (!k) return count;
      if (d) {
        if (lmod == 3) ((wchar16*)d)[k] = 0;
        else d[k] = 0;
        count++;
      }
    } else {
      return count;
    }
  }
  return count;
}
static WCDECL int u_sscanf(const char* in, const char* fmt, ...) {
  __builtin_ms_va_list ap;
  int r;
  __builtin_ms_va_start(ap, fmt);
  r = u_vsscanf(0, in, (size_t)-1, fmt, 0, (msva)ap);
  __builtin_ms_va_end(ap);
  return r;
}

/* ---------- stat / arquivos e pastas ---------- */
static int64_t ft2unix(uint64_t ft) { return ft ? (int64_t)((ft - 116444736000000000ull) / 10000000ull) : 0; }
static uint64_t unix2ft(int64_t t) { return (uint64_t)t * 10000000ull + 116444736000000000ull; }

static int is_exe_name(const wchar16* p) {
  size_t n = wstrlen16(p);
  if (n < 4 || p[n - 4] != '.') return 0;
  {
    char e[4];
    int i;
    for (i = 0; i < 3; i++) e[i] = (char)(p[n - 3 + i] | 32);
    e[3] = 0;
    return wstreq(e, "exe") || wstreq(e, "bat") || wstreq(e, "cmd") || wstreq(e, "com");
  }
}
static unsigned short mode_of(DWORD attr, const wchar16* name) {
  unsigned short m = (attr & 0x10) ? 0x4000 : 0x8000;
  m |= (attr & 1) ? 0x0124 : 0x01B6; /* r--r--r-- / rw-rw-rw- */
  if ((attr & 0x10) || (name && is_exe_name(name))) m |= 0x0049;
  return m;
}
/* _stat64: dev ino mode nlink uid gid rdev size(8) atime mtime ctime */
struct st64 {
  unsigned st_dev;
  unsigned short st_ino, st_mode;
  short st_nlink, st_uid, st_gid;
  unsigned st_rdev;
  int64_t st_size;
  int64_t st_atime, st_mtime, st_ctime;
};
struct st64i32 {
  unsigned st_dev;
  unsigned short st_ino, st_mode;
  short st_nlink, st_uid, st_gid;
  unsigned st_rdev;
  int32_t st_size;
  int64_t st_atime, st_mtime, st_ctime;
};
_Static_assert(sizeof(struct st64) == 56, "_stat64");
_Static_assert(sizeof(struct st64i32) == 48, "_stat64i32");

static int drive_num(const wchar16* p) {
  if (p && p[0] && p[1] == ':') return ((p[0] | 32) - 'a');
  return 3; /* D: */
}
static int wstat_common(const wchar16* path, struct st64* st) {
  CACHE(gx, "GetFileAttributesExW", attrex_fn);
  uint8_t d[36];
  size_t n;
  wchar16 tmp[300];
  if (!path || !st) {
    set_errno(U_EINVAL);
    return -1;
  }
  /* "pasta\" ou "pasta/": o CRT aceita */
  n = wstrlen16(path);
  if (n > 3 && n < 299 && (path[n - 1] == '\\' || path[n - 1] == '/')) {
    memcpy(tmp, path, n * 2);
    tmp[n - 1] = 0;
    path = tmp;
  }
  if (!gx || !gx(path, 0, d)) {
    set_errno(U_ENOENT);
    return -1;
  }
  memset(st, 0, sizeof(*st));
  st->st_mode = mode_of(*(DWORD*)d, path);
  st->st_nlink = 1;
  st->st_dev = st->st_rdev = (unsigned)drive_num(path);
  st->st_ctime = ft2unix(*(uint64_t*)(d + 4));
  st->st_atime = ft2unix(*(uint64_t*)(d + 12));
  st->st_mtime = ft2unix(*(uint64_t*)(d + 20));
  if (!st->st_atime) st->st_atime = st->st_mtime;
  if (!st->st_ctime) st->st_ctime = st->st_mtime;
  st->st_size = (*(DWORD*)d & 0x10) ? 0 : (int64_t)(((uint64_t)*(DWORD*)(d + 28) << 32) | *(DWORD*)(d + 32));
  return 0;
}
static void st_narrow(const struct st64* a, struct st64i32* b) {
  memcpy(b, a, 16);
  b->st_size = (int32_t)a->st_size;
  b->st_atime = a->st_atime;
  b->st_mtime = a->st_mtime;
  b->st_ctime = a->st_ctime;
}
static WCDECL int u_wstat64(const wchar16* p, struct st64* st) { return wstat_common(p, st); }
static WCDECL int u_wstat64i32(const wchar16* p, struct st64i32* st) {
  struct st64 t;
  if (wstat_common(p, &t) < 0) return -1;
  st_narrow(&t, st);
  return 0;
}
static WCDECL int u_stat64(const char* p, struct st64* st) {
  wchar16* w = to16(p);
  int r = wstat_common(w, st);
  k_free(w);
  return r;
}
static WCDECL int u_stat64i32(const char* p, struct st64i32* st) {
  wchar16* w = to16(p);
  int r = u_wstat64i32(w, st);
  k_free(w);
  return r;
}
static WCDECL int u_fstat64(int fd, struct st64* st) {
  CACHE(gi, "GetFileInformationByHandle", finfo_fn);
  HANDLE h = fd_handle(fd);
  uint8_t d[52];
  DWORD t;
  if (!st) return -1;
  memset(st, 0, sizeof(*st));
  st->st_nlink = 1;
  if (!h) {
    st->st_mode = 0x2000 | 0x1B6; /* _S_IFCHR: console */
    return 0;
  }
  if (h == (HANDLE)-1) {
    set_errno(U_EBADF);
    return -1;
  }
  t = u_FileType(h);
  if (t == 3) {
    st->st_mode = 0x1000 | 0x1B6; /* _S_IFIFO */
    return 0;
  }
  if (t == 2) {
    st->st_mode = 0x2000 | 0x1B6;
    return 0;
  }
  if (!gi || !gi(h, d)) {
    int64_t sz = 0;
    CACHE(gs, "GetFileSizeEx", fsize_fn);
    if (gs) gs(h, &sz);
    st->st_mode = 0x8000 | 0x1B6;
    st->st_size = sz;
    return 0;
  }
  st->st_mode = mode_of(*(DWORD*)d, 0);
  st->st_ctime = ft2unix(*(uint64_t*)(d + 4));
  st->st_atime = ft2unix(*(uint64_t*)(d + 12));
  st->st_mtime = ft2unix(*(uint64_t*)(d + 20));
  st->st_size = (int64_t)(((uint64_t)*(DWORD*)(d + 32) << 32) | *(DWORD*)(d + 36));
  st->st_nlink = (short)*(DWORD*)(d + 40);
  if (!st->st_nlink) st->st_nlink = 1;
  return 0;
}
static WCDECL int u_fstat64i32(int fd, struct st64i32* st) {
  struct st64 t;
  if (u_fstat64(fd, &t) < 0) return -1;
  st_narrow(&t, st);
  return 0;
}

static WCDECL int u_waccess(const wchar16* p, int mode) {
  CACHE(ga, "GetFileAttributesW", attr_fn);
  DWORD a = ga && p ? ga(p) : 0xFFFFFFFFu;
  if (a == 0xFFFFFFFFu) {
    set_errno(U_ENOENT);
    return -1;
  }
  if ((mode & 2) && (a & 1) && !(a & 0x10)) {
    set_errno(U_EACCES);
    return -1;
  }
  return 0;
}
static WCDECL int u_access(const char* p, int mode) {
  wchar16* w = to16(p);
  int r = u_waccess(w, mode);
  k_free(w);
  return r;
}
/* _mktemp: troca os X do fim por um nome que ainda nao existe (o mktemp e o
 * sed -i do busybox-w32). Como no msvcrt: uma letra e o resto digitos. */
static WCDECL char* u_mktemp(char* t) {
  static volatile unsigned seq;
  size_t n = t ? strlen(t) : 0, x = 0, i;
  unsigned v, tries;
  while (x < n && t[n - 1 - x] == 'X') x++;
  if (x < 1) {
    set_errno(U_EINVAL);
    return 0;
  }
  for (tries = 0; tries < 26 * 40; tries++) {
    v = (unsigned)wnow_ms() * 31u + __sync_add_and_fetch(&seq, 1) * 7919u + (unsigned)wp()->pid;
    t[n - x] = (char)('a' + (tries + v) % 26);
    for (i = 1; i < x; i++) {
      t[n - x + i] = (char)('0' + v % 10);
      v /= 10;
    }
    if (u_access(t, 0) != 0) {
      set_errno(0);
      return t;
    }
  }
  t[0] = 0;
  set_errno(U_EEXIST);
  return 0;
}
static WCDECL int u_waccess_s(const wchar16* p, int mode) { return u_waccess(p, mode) ? get_errno() : 0; }
static WCDECL int u_wchmod(const wchar16* p, int mode) {
  CACHE(ga, "GetFileAttributesW", attr_fn);
  CACHE(sa, "SetFileAttributesW", setattr_fn);
  DWORD a = ga && p ? ga(p) : 0xFFFFFFFFu;
  if (a == 0xFFFFFFFFu) {
    set_errno(U_ENOENT);
    return -1;
  }
  a = (mode & 0x80) ? (a & ~1u) : (a | 1u);
  if (sa) sa(p, a);
  return 0;
}
static WCDECL int u_chmod(const char* p, int mode) {
  wchar16* w = to16(p);
  int r = u_wchmod(w, mode);
  k_free(w);
  return r;
}
static int path_op(const wchar16* p, const char* name) {
  path1_fn f = W(name, path1_fn);
  if (!p || !f) {
    set_errno(U_EINVAL);
    return -1;
  }
  if (!f(p)) {
    set_errno_win();
    return -1;
  }
  return 0;
}
static int path_op_a(const char* p, const char* name) {
  wchar16* w = to16(p);
  int r = path_op(w, name);
  k_free(w);
  return r;
}
static WCDECL int u_wmkdir(const wchar16* p) {
  CACHE(f, "CreateDirectoryW", mkdir_fn);
  if (!p || !f) return -1;
  if (!f(p, 0)) {
    set_errno_win();
    return -1;
  }
  return 0;
}
static WCDECL int u_mkdir(const char* p) {
  wchar16* w = to16(p);
  int r = u_wmkdir(w);
  k_free(w);
  return r;
}
static WCDECL int u_wrmdir(const wchar16* p) { return path_op(p, "RemoveDirectoryW"); }
static WCDECL int u_rmdir(const char* p) { return path_op_a(p, "RemoveDirectoryW"); }
static WCDECL int u_wunlink(const wchar16* p) { return path_op(p, "DeleteFileW"); }
static WCDECL int u_unlink(const char* p) { return path_op_a(p, "DeleteFileW"); }
static WCDECL int u_wchdir(const wchar16* p) { return path_op(p, "SetCurrentDirectoryW"); }
static WCDECL int u_chdir(const char* p) { return path_op_a(p, "SetCurrentDirectoryW"); }
static WCDECL int u_wrename(const wchar16* a, const wchar16* b) {
  CACHE(f, "MoveFileExW", move_fn);
  if (!a || !b || !f) return -1;
  if (!f(a, b, 2 /* COPY_ALLOWED */)) {
    set_errno_win();
    return -1;
  }
  return 0;
}
static WCDECL int u_rename(const char* a, const char* b) {
  wchar16 *x = to16(a), *y = to16(b);
  int r = u_wrename(x, y);
  k_free(x);
  k_free(y);
  return r;
}
static WCDECL int u_umask(int m) {
  struct ucrt_state* s = us();
  int o = s ? s->umask : 0;
  if (s) s->umask = m;
  return o;
}
static WCDECL int u_getdrive(void) {
  CACHE(f, "GetCurrentDirectoryW", getcwd_fn);
  wchar16 b[300];
  if (f && f(300, b) && b[1] == ':') return (b[0] | 32) - 'a' + 1;
  return 4;
}
static WCDECL wchar16* u_wgetcwd(wchar16* buf, int n) {
  CACHE(f, "GetCurrentDirectoryW", getcwd_fn);
  wchar16 b[300];
  DWORD k = f ? f(300, b) : 0;
  if (!k || k >= 300) {
    set_errno(U_ENOENT);
    return 0;
  }
  if (!buf) return wdup_prog(b);
  if ((int)k >= n) {
    set_errno(U_ERANGE);
    return 0;
  }
  memcpy(buf, b, ((size_t)k + 1) * 2);
  return buf;
}
static WCDECL char* u_getcwd(char* buf, int n) {
  wchar16* w = u_wgetcwd(0, 0);
  char* a;
  if (!w) return 0;
  a = to8(w);
  ufree(w);
  if (!a) return 0;
  if (!buf) {
    char* r = dup_prog(a);
    k_free(a);
    return r;
  }
  if ((int)strlen(a) >= n) {
    k_free(a);
    set_errno(U_ERANGE);
    return 0;
  }
  strcpy(buf, a);
  k_free(a);
  return buf;
}
static WCDECL wchar16* u_wfullpath(wchar16* buf, const wchar16* p, size_t n) {
  CACHE(f, "GetFullPathNameW", full_fn);
  wchar16 b[600];
  DWORD k;
  if (!p || !*p) return u_wgetcwd(buf, (int)n);
  k = f ? f(p, 600, b, 0) : 0;
  if (!k || k >= 600) return 0;
  if (!buf) return wdup_prog(b);
  if (k >= n) {
    set_errno(U_ERANGE);
    return 0;
  }
  memcpy(buf, b, ((size_t)k + 1) * 2);
  return buf;
}
static WCDECL char* u_fullpath(char* buf, const char* p, size_t n) {
  wchar16* w = to16(p);
  wchar16* r = u_wfullpath(0, w, 0);
  char* a;
  k_free(w);
  if (!r) return 0;
  a = to8(r);
  ufree(r);
  if (!a) return 0;
  if (!buf) {
    char* d = dup_prog(a);
    k_free(a);
    return d;
  }
  if (strlen(a) >= n) {
    k_free(a);
    set_errno(U_ERANGE);
    return 0;
  }
  strcpy(buf, a);
  k_free(a);
  return buf;
}
static WCDECL void u_wsplitpath(const wchar16* p, wchar16* drv, wchar16* dir, wchar16* fn, wchar16* ext) {
  const wchar16 *s = p, *last = 0, *dot = 0, *q;
  if (drv) drv[0] = 0;
  if (dir) dir[0] = 0;
  if (fn) fn[0] = 0;
  if (ext) ext[0] = 0;
  if (!p) return;
  if (s[0] && s[1] == ':') {
    if (drv) {
      drv[0] = s[0];
      drv[1] = ':';
      drv[2] = 0;
    }
    s += 2;
  }
  for (q = s; *q; q++) {
    if (*q == '\\' || *q == '/') last = q;
    else if (*q == '.') dot = q;
  }
  if (dot && last && dot < last) dot = 0;
  if (last) {
    if (dir) {
      size_t n = (size_t)(last - s + 1);
      memcpy(dir, s, n * 2);
      dir[n] = 0;
    }
    s = last + 1;
  }
  if (!dot) dot = q;
  if (fn) {
    size_t n = (size_t)(dot - s);
    memcpy(fn, s, n * 2);
    fn[n] = 0;
  }
  if (ext) {
    size_t n = (size_t)(q - dot);
    memcpy(ext, dot, n * 2);
    ext[n] = 0;
  }
}
static WCDECL int u_wutime64(const wchar16* p, const int64_t* t) {
  CACHE(f, "SetFileTime", settime_fn);
  HANDLE h = u_CreateFileW(p, 0x100 /* FILE_WRITE_ATTRIBUTES */, 7, 3, 0x02000000u /* BACKUP_SEMANTICS */);
  uint64_t a, m;
  typedef int64_t(WCDECL * tfn)(int64_t*);
  CACHE(now, "_time64", tfn);
  if (h == (HANDLE)-1 || !h) {
    set_errno_win();
    return -1;
  }
  if (t) {
    a = unix2ft(t[0]);
    m = unix2ft(t[1]);
  } else {
    a = m = unix2ft(now ? now(0) : 0);
  }
  if (f) f(h, 0, &a, &m);
  u_CloseHandle(h);
  return 0;
}
static WCDECL int u_utime64(const char* p, const int64_t* t) {
  wchar16* w = to16(p);
  int r = u_wutime64(w, t);
  k_free(w);
  return r;
}

/* _findfirst64: attrib, time_create, time_access, time_write, size, name[260] */
struct fd64w {
  unsigned attrib;
  int64_t tc, ta, tw;
  int64_t size;
  wchar16 name[260];
};
struct fd64a {
  unsigned attrib;
  int64_t tc, ta, tw;
  int64_t size;
  char name[260];
};
static void find_fill(const uint8_t* fd, unsigned* attrib, int64_t* t3, int64_t* size) {
  *attrib = *(DWORD*)fd & 0x37;
  t3[0] = ft2unix(*(uint64_t*)(fd + 4));
  t3[1] = ft2unix(*(uint64_t*)(fd + 12));
  t3[2] = ft2unix(*(uint64_t*)(fd + 20));
  *size = (int64_t)(((uint64_t)*(DWORD*)(fd + 28) << 32) | *(DWORD*)(fd + 32));
}
static void fill_w(const uint8_t* fd, struct fd64w* o) {
  int64_t t[3];
  find_fill(fd, &o->attrib, t, &o->size);
  o->tc = t[0];
  o->ta = t[1];
  o->tw = t[2];
  memcpy(o->name, fd + 44, 260 * 2);
  o->name[259] = 0;
}
static void fill_a(const uint8_t* fd, struct fd64a* o) {
  int64_t t[3];
  find_fill(fd, &o->attrib, t, &o->size);
  o->tc = t[0];
  o->ta = t[1];
  o->tw = t[2];
  wutf16_to_8((const wchar16*)(fd + 44), (int)wstrlen16((const wchar16*)(fd + 44)), o->name, 259);
  o->name[259] = 0;
  {
    char* z = memchr(o->name, 0, 260);
    (void)z;
  }
}
static WCDECL intptr_t u_wfindfirst64(const wchar16* pat, struct fd64w* o) {
  CACHE(f, "FindFirstFileW", ffirst_fn);
  uint8_t fd[600];
  HANDLE h;
  if (!f) return -1;
  h = f(pat, fd);
  if (h == (HANDLE)-1 || !h) {
    set_errno(U_ENOENT);
    return -1;
  }
  fill_w(fd, o);
  return (intptr_t)h;
}
static WCDECL int u_wfindnext64(intptr_t h, struct fd64w* o) {
  CACHE(f, "FindNextFileW", fnext_fn);
  uint8_t fd[600];
  if (!f || !f((HANDLE)h, fd)) {
    set_errno(U_ENOENT);
    return -1;
  }
  fill_w(fd, o);
  return 0;
}
static WCDECL intptr_t u_findfirst64(const char* pat, struct fd64a* o) {
  CACHE(f, "FindFirstFileW", ffirst_fn);
  uint8_t fd[600];
  HANDLE h;
  wchar16* w = to16(pat);
  if (!f || !w) return -1;
  memset(fd, 0, sizeof(fd));
  h = f(w, fd);
  k_free(w);
  if (h == (HANDLE)-1 || !h) {
    set_errno(U_ENOENT);
    return -1;
  }
  memset(o->name, 0, sizeof(o->name));
  fill_a(fd, o);
  return (intptr_t)h;
}
static WCDECL int u_findnext64(intptr_t h, struct fd64a* o) {
  CACHE(f, "FindNextFileW", fnext_fn);
  uint8_t fd[600];
  memset(fd, 0, sizeof(fd));
  if (!f || !f((HANDLE)h, fd)) {
    set_errno(U_ENOENT);
    return -1;
  }
  memset(o->name, 0, sizeof(o->name));
  fill_a(fd, o);
  return 0;
}
static WCDECL int u_findclose(intptr_t h) {
  CACHE(f, "FindClose", close_fn);
  return f && f((HANDLE)h) ? 0 : -1;
}

/* ---------- ambiente ---------- */
static WCDECL wchar16* u_wgetenv(const wchar16* name) {
  CACHE(f, "GetEnvironmentVariableW", getenv_fn);
  struct ucrt_state* s = us();
  struct envc* e;
  wchar16 small[512];
  wchar16* val = small;
  DWORD n;
  if (!f || !name || !s) return 0;
  n = f(name, small, 512);
  if (!n && wget_lasterr() == 203) return 0;
  if (n >= 512) {
    val = (wchar16*)k_malloc((n + 1) * 2);
    if (!val) return 0;
    f(name, val, n + 1);
  }
  ulock(s);
  for (e = s->envcache; e; e = e->next)
    if (wstrlen16(e->name) == wstrlen16(name) && !memcmp(e->name, name, wstrlen16(name) * 2)) break;
  if (e && wstrlen16(e->val) == wstrlen16(val) && !memcmp(e->val, val, wstrlen16(val) * 2)) {
    uunlock(s);
    if (val != small) k_free(val);
    return e->val;
  }
  if (!e) {
    e = (struct envc*)wzalloc(sizeof(*e));
    if (!e) {
      uunlock(s);
      return 0;
    }
    e->name = (wchar16*)k_malloc((unsigned)(wstrlen16(name) + 1) * 2);
    if (e->name) memcpy(e->name, name, (wstrlen16(name) + 1) * 2);
    e->next = s->envcache;
    s->envcache = e;
  }
  /* o valor antigo fica (alguem pode ter o ponteiro) */
  e->val = (wchar16*)k_malloc((unsigned)(wstrlen16(val) + 1) * 2);
  if (e->val) memcpy(e->val, val, (wstrlen16(val) + 1) * 2);
  uunlock(s);
  if (val != small) k_free(val);
  return e->val;
}
static WCDECL int u_wputenv_s(const wchar16* name, const wchar16* val) {
  CACHE(f, "SetEnvironmentVariableW", setenv_fn);
  if (!f || !name) return U_EINVAL;
  return f(name, val && *val ? val : 0) ? 0 : U_EINVAL;
}
static WCDECL int u_wputenv(const wchar16* s) {
  wchar16 name[260];
  int i;
  for (i = 0; s && s[i] && s[i] != '=' && i < 259; i++) name[i] = s[i];
  if (!s || s[i] != '=') return -1;
  name[i] = 0;
  return u_wputenv_s(name, s + i + 1) ? -1 : 0;
}
static WCDECL int u_putenv(const char* s) {
  wchar16* w = to16(s);
  int r = u_wputenv(w);
  k_free(w);
  return r;
}
static WCDECL int u_putenv_s(const char* n, const char* v) {
  wchar16 *a = to16(n), *b = to16(v);
  int r = u_wputenv_s(a, b);
  k_free(a);
  k_free(b);
  return r;
}

/* getenv_s/_dupenv_s: variavel ausente = texto vazio e 0 (como o ucrt) */
typedef DWORD(WINAPI* getenva_fn)(const char*, char*, DWORD);
static WCDECL int u_getenv_s(size_t* req, char* buf, size_t n, const char* name) {
  CACHE(f, "GetEnvironmentVariableA", getenva_fn);
  char small[512];
  DWORD len;
  if (req) *req = 0;
  if (!name || (!buf && n)) return U_EINVAL;
  if (buf && n) buf[0] = 0;
  if (!f) return 0;
  len = f(name, small, sizeof(small));
  if (!len) return 0;
  if (len >= sizeof(small)) return U_EINVAL; /* longo demais aqui */
  if (req) *req = len + 1;
  if (len + 1 > n) return 34; /* ERANGE */
  memcpy(buf, small, len + 1);
  return 0;
}
static WCDECL int u_wgetenv_s(size_t* req, wchar16* buf, size_t n, const wchar16* name) {
  CACHE(f, "GetEnvironmentVariableW", getenv_fn);
  wchar16 small[512];
  DWORD len;
  if (req) *req = 0;
  if (!name || (!buf && n)) return U_EINVAL;
  if (buf && n) buf[0] = 0;
  if (!f) return 0;
  len = f(name, small, 512);
  if (!len) return 0;
  if (len >= 512) return U_EINVAL;
  if (req) *req = len + 1;
  if (len + 1 > n) return 34;
  memcpy(buf, small, (len + 1) * 2);
  return 0;
}
static WCDECL int u_dupenv_s(char** out, size_t* outlen, const char* name) {
  size_t req = 0;
  char* d;
  if (out) *out = 0;
  if (outlen) *outlen = 0;
  if (!out || !name) return U_EINVAL;
  u_getenv_s(&req, 0, 0, name);
  if (!req) return 0;
  d = (char*)umalloc(req);
  if (!d) return 12; /* ENOMEM */
  u_getenv_s(&req, d, req, name);
  *out = d;
  if (outlen) *outlen = req;
  return 0;
}
static WCDECL int u_wdupenv_s(wchar16** out, size_t* outlen, const wchar16* name) {
  size_t req = 0;
  wchar16* d;
  if (out) *out = 0;
  if (outlen) *outlen = 0;
  if (!out || !name) return U_EINVAL;
  u_wgetenv_s(&req, 0, 0, name);
  if (!req) return 0;
  d = (wchar16*)umalloc(req * 2);
  if (!d) return 12;
  u_wgetenv_s(&req, d, req, name);
  *out = d;
  if (outlen) *outlen = req;
  return 0;
}

/* ---------- processos ---------- */
static int arg_needs_quote(const wchar16* a) {
  if (!*a) return 1;
  for (; *a; a++)
    if (*a == ' ' || *a == '\t' || *a == '"') return 1;
  return 0;
}
static wchar16* build_cmdline(const wchar16* const* argv) {
  size_t cap = 2, n = 0;
  int i;
  wchar16* s;
  for (i = 0; argv[i]; i++) cap += wstrlen16(argv[i]) * 2 + 3;
  s = (wchar16*)k_malloc((unsigned)cap * 2);
  if (!s) return 0;
  for (i = 0; argv[i]; i++) {
    const wchar16* a = argv[i];
    if (i) s[n++] = ' ';
    if (!arg_needs_quote(a)) {
      while (*a) s[n++] = *a++;
      continue;
    }
    s[n++] = '"';
    while (*a) {
      int bs = 0;
      while (*a == '\\') {
        bs++;
        a++;
      }
      if (!*a) {
        while (bs--) {
          s[n++] = '\\';
          s[n++] = '\\';
        }
        break;
      }
      if (*a == '"') {
        while (bs--) {
          s[n++] = '\\';
          s[n++] = '\\';
        }
        s[n++] = '\\';
        s[n++] = '"';
      } else {
        while (bs--) s[n++] = '\\';
        s[n++] = *a;
      }
      a++;
    }
    s[n++] = '"';
  }
  s[n] = 0;
  return s;
}
static wchar16* build_env(const wchar16* const* envp) {
  size_t cap = 2, n = 0;
  int i;
  wchar16* e;
  if (!envp) return 0;
  for (i = 0; envp[i]; i++) cap += wstrlen16(envp[i]) + 1;
  e = (wchar16*)k_malloc((unsigned)cap * 2);
  if (!e) return 0;
  for (i = 0; envp[i]; i++) {
    size_t k = wstrlen16(envp[i]);
    memcpy(e + n, envp[i], k * 2);
    n += k;
    e[n++] = 0;
  }
  e[n++] = 0;
  return e;
}
static intptr_t spawn_w(int mode, const wchar16* path, const wchar16* const* argv, const wchar16* const* envp,
                        int search) {
  CACHE(cp, "CreateProcessW", cproc_fn);
  CACHE(wt, "WaitForSingleObject", wait_fn);
  CACHE(ec, "GetExitCodeProcess", exitcode_fn);
  uint8_t si[104];
  HANDLE pi[3];
  wchar16 *cmd, *env;
  uint8_t* res2 = 0;
  BOOL ok;
  DWORD code = 0;
  if (!cp || !path || !argv) {
    set_errno(U_EINVAL);
    return -1;
  }
  if (search & 2) { /* _spawnv*: os argumentos como vieram, so com espacos */
    size_t cap = 1, n = 0;
    int i;
    for (i = 0; argv[i]; i++) cap += wstrlen16(argv[i]) + 1;
    cmd = (wchar16*)k_malloc((unsigned)cap * 2);
    for (i = 0; cmd && argv[i]; i++) {
      const wchar16* a = argv[i];
      if (i) cmd[n++] = ' ';
      while (*a) cmd[n++] = *a++;
    }
    if (cmd) cmd[n] = 0;
    search &= 1;
  } else {
    cmd = build_cmdline(argv);
  }
  env = build_env(envp);
  memset(si, 0, sizeof(si));
  *(DWORD*)si = sizeof(si);
  /* O filho herda os descritores como estao agora, como no CRT de verdade:
   * 0, 1 e 2 pelo hStd* (um _dup2 em cima deles: os pipes e os
   * redirecionamentos de um shell; 0 = o console) e os outros pelo
   * lpReserved2 (int n; marcas[n]; HANDLE[n]), que o us() do filho le. O
   * busybox-w32, o bash do Claude Code, depende disso. */
  {
    struct ucrt_state* st = us();
    int cnt = 0, i;
    if (st) {
      /* tambem os que este processo recebeu do pai dele (std_handle): sem
       * isto o neto de um shell com a saida num arquivo escrevia no console */
      HANDLE h0 = fd_handle(0), h1 = fd_handle(1), h2 = fd_handle(2);
      if (h0 || h1 || h2) {
        *(DWORD*)(si + 60) = 0x100; /* STARTF_USESTDHANDLES */
        *(HANDLE*)(si + 80) = h0;
        *(HANDLE*)(si + 88) = h1;
        *(HANDLE*)(si + 96) = h2;
      }
      for (i = 3; i < 256; i++)
        if (st->fd[i].used) cnt = i + 1;
    }
    if (cnt > 3) res2 = (uint8_t*)k_malloc(4 + (unsigned)cnt * (1 + (unsigned)sizeof(HANDLE)));
    if (res2) {
      memcpy(res2, &cnt, 4);
      for (i = 0; i < cnt; i++) {
        struct ufd* d = &st->fd[i];
        HANDLE h = i >= 3 && d->used ? d->h : (HANDLE)-1;
        res2[4 + i] = i >= 3 && d->used
                          ? (uint8_t)(1 | (d->is_pipe ? 0x08 : 0) | (d->append ? 0x20 : 0) | (d->text ? 0x80 : 0))
                          : 0;
        memcpy(res2 + 4 + cnt + i * sizeof(HANDLE), &h, sizeof(h));
      }
      *(uint16_t*)(si + 66) = (uint16_t)(4 + cnt * (1 + (int)sizeof(HANDLE)));
      *(uint8_t**)(si + 72) = res2;
    }
  }
  memset(pi, 0, sizeof(pi));
  ok = cp(search ? 0 : path, cmd, 0, 0, 1, env ? 0x400u : 0, env, 0, si, pi);
  if (!ok && search) ok = cp(path, cmd, 0, 0, 1, env ? 0x400u : 0, env, 0, si, pi);
  k_free(cmd);
  k_free(env);
  if (res2) k_free(res2);
  if (!ok) {
    set_errno(U_ENOENT);
    return -1;
  }
  u_CloseHandle(pi[1]);
  if (mode == 0 /* _P_WAIT */) {
    if (wt) wt(pi[0], 0xFFFFFFFFu);
    if (ec) ec(pi[0], &code);
    u_CloseHandle(pi[0]);
    return (intptr_t)code;
  }
  if (mode == 2 /* _P_OVERLAY */) {
    typedef void(WCDECL * ex_fn)(int);
    ex_fn ex = W("_exit", ex_fn);
    if (wt) wt(pi[0], 0xFFFFFFFFu);
    if (ec) ec(pi[0], &code);
    if (ex) ex((int)code);
  }
  if (mode == 4 /* _P_DETACH */) {
    u_CloseHandle(pi[0]);
    return 0;
  }
  return (intptr_t)pi[0];
}
static WCDECL intptr_t u_wspawnve(int m, const wchar16* p, const wchar16* const* a, const wchar16* const* e) {
  return spawn_w(m, p, a, e, 0);
}
static WCDECL intptr_t u_wspawnv(int m, const wchar16* p, const wchar16* const* a) { return spawn_w(m, p, a, 0, 0); }
static WCDECL intptr_t u_wspawnvp(int m, const wchar16* p, const wchar16* const* a) { return spawn_w(m, p, a, 0, 1); }
static WCDECL intptr_t u_wspawnvpe(int m, const wchar16* p, const wchar16* const* a, const wchar16* const* e) {
  return spawn_w(m, p, a, e, 1);
}
static WCDECL intptr_t u_wexecv(const wchar16* p, const wchar16* const* a) { return spawn_w(2, p, a, 0, 0); }
static WCDECL intptr_t u_wexecve(const wchar16* p, const wchar16* const* a, const wchar16* const* e) {
  return spawn_w(2, p, a, e, 0);
}
static WCDECL intptr_t u_spawnvp(int m, const char* p, const char* const* a) {
  wchar16* wpth = to16(p);
  wchar16* wa[256];
  int i;
  intptr_t r;
  for (i = 0; a[i] && i < 255; i++) wa[i] = to16(a[i]);
  wa[i] = 0;
  r = spawn_w(m, wpth, (const wchar16* const*)wa, 0, 1);
  for (i = 0; wa[i]; i++) k_free(wa[i]);
  k_free(wpth);
  return r;
}
/* _spawnv/_spawnve/_spawnvpe/_execve com char (msvcrt): o busybox-w32 cria
 * todos os filhos por aqui */
static intptr_t spawn_a(int m, const char* p, const char* const* a, const char* const* e, int search) {
  wchar16* wpth = to16(p);
  wchar16* wa[256];
  wchar16** we = 0;
  int i, ne = 0;
  intptr_t r;
  for (i = 0; a && a[i] && i < 255; i++) wa[i] = to16(a[i]);
  wa[i] = 0;
  if (e) {
    while (e[ne]) ne++;
    we = (wchar16**)k_malloc((unsigned)(ne + 1) * sizeof(*we));
    if (we) {
      for (i = 0; i < ne; i++) we[i] = to16(e[i]);
      we[ne] = 0;
    }
  }
  /* O CRT de verdade nao poe aspas nos argumentos do _spawnv*: junta com
   * espacos, e quem chama e que poe (o busybox-w32 poe, quote_arg). Com as
   * aspas daqui por cima, o `sh -c "echo x"` de dentro de um pipe chegava ao
   * filho como uma palavra so ("echo x: not found"). */
  r = spawn_w(m, wpth, (const wchar16* const*)wa, (const wchar16* const*)we, search | 2);
  for (i = 0; wa[i]; i++) k_free(wa[i]);
  if (we) {
    for (i = 0; i < ne; i++) k_free(we[i]);
    k_free(we);
  }
  k_free(wpth);
  return r;
}
static WCDECL intptr_t u_spawnv(int m, const char* p, const char* const* a) { return spawn_a(m, p, a, 0, 0); }
static WCDECL intptr_t u_spawnve(int m, const char* p, const char* const* a, const char* const* e) {
  return spawn_a(m, p, a, e, 0);
}
static WCDECL intptr_t u_spawnvpe(int m, const char* p, const char* const* a, const char* const* e) {
  return spawn_a(m, p, a, e, 1);
}
static WCDECL intptr_t u_execve(const char* p, const char* const* a, const char* const* e) {
  return spawn_a(2, p, a, e, 0);
}
static WCDECL intptr_t u_cwait(int* status, intptr_t h, int action) {
  CACHE(wt, "WaitForSingleObject", wait_fn);
  CACHE(ec, "GetExitCodeProcess", exitcode_fn);
  DWORD code = 0;
  (void)action;
  if (!wt || wt((HANDLE)h, 0xFFFFFFFFu) == 0xFFFFFFFFu) {
    set_errno(U_EINVAL);
    return -1;
  }
  if (ec) ec((HANDLE)h, &code);
  if (status) *status = (int)code;
  u_CloseHandle((HANDLE)h);
  return h;
}
static WCDECL int u_system(const char* c) {
  if (!c) return 0; /* sem interpretador de comandos */
  set_errno(U_ENOENT);
  return -1;
}
static WCDECL int u_wsystem(const wchar16* c) { return u_system(c ? "" : 0); }
static WCDECL void* u_popen(const char* c, const char* m) {
  (void)c; (void)m;
  set_errno(U_ENOENT);
  return 0;
}
static WCDECL int u_pclose(void* f) { return u_fclose(f); }
static WCDECL int u_getpid(void) { return (int)wp()->pid; }

/* ---------- runtime ---------- */
static const char* const errlist[] = {"No error", "Operation not permitted", "No such file or directory",
                                      "No such process", "Interrupted function call", "Input/output error",
                                      "No such device or address", "Arg list too long", "Exec format error",
                                      "Bad file descriptor", "No child processes", "Resource temporarily unavailable",
                                      "Not enough space", "Permission denied", "Bad address", "Unknown error",
                                      "Resource device", "File exists", "Improper link", "No such device",
                                      "Not a directory", "Is a directory", "Invalid argument",
                                      "Too many open files in system", "Too many open files",
                                      "Inappropriate I/O control operation", "Unknown error", "File too large",
                                      "No space left on device", "Invalid seek", "Read-only file system",
                                      "Too many links", "Broken pipe", "Domain error", "Result too large",
                                      "Unknown error", "Resource deadlock avoided", "Unknown error",
                                      "Filename too long", "No locks available", "Function not implemented",
                                      "Directory not empty", "Illegal byte sequence", "Unknown error"};
#define NERR ((int)(sizeof(errlist) / sizeof(errlist[0])))
static int nerr_v = NERR;
static WCDECL char** u_sys_errlist(void) { return (char**)errlist; }
static WCDECL int* u_sys_nerr(void) { return &nerr_v; }
static WCDECL unsigned long* u_doserrno(void) {
  struct ucrt_state* s = us();
  static unsigned long none;
  return s ? &s->doserrno : &none;
}
static WCDECL char** u_p_pgmptr(void) {
  struct ucrt_state* s = us();
  struct wproc* p = wp();
  if (s && !s->pgmptr && p->exe) s->pgmptr = p->exe->path;
  return s ? &s->pgmptr : 0;
}
static WCDECL int u_get_errno(int* e) {
  if (!e) return U_EINVAL;
  *e = get_errno();
  return 0;
}
static WCDECL int u_set_errno(int e) {
  set_errno(e);
  return 0;
}
static WCDECL unsigned u_set_abort_behavior(unsigned f, unsigned m) {
  (void)f; (void)m;
  return 0;
}
/* o GLib empilha e desempilha e confere que recebe de volta o que pos */
static WCDECL void* u_set_iph(void* h) {
  struct ucrt_state* s = us();
  void* o;
  if (!s) return 0;
  o = s->iph;
  s->iph = h;
  return o;
}
static WCDECL void* u_get_iph(void) {
  struct ucrt_state* s = us();
  return s ? s->iph : 0;
}
static WCDECL void* u_set_iph_thread(void* h) {
  struct ucrt_state* s = us();
  void* o;
  if (!s) return 0;
  o = s->iph_thread;
  s->iph_thread = h;
  return o;
}
static WCDECL void* u_get_iph_thread(void) {
  struct ucrt_state* s = us();
  return s ? s->iph_thread : 0;
}
static WCDECL int u_strerror_s(char* buf, size_t n, int e) {
  const char* m = e >= 0 && e < NERR ? errlist[e] : "Unknown error";
  if (!buf || !n) return U_EINVAL;
  strncpy(buf, m, n - 1);
  buf[n - 1] = 0;
  return 0;
}
static WCDECL int u_wcserror_s(wchar16* buf, size_t n, int e) {
  const char* m = e >= 0 && e < NERR ? errlist[e] : "Unknown error";
  size_t i;
  if (!buf || !n) return U_EINVAL;
  for (i = 0; i + 1 < n && m[i]; i++) buf[i] = (wchar16)(unsigned char)m[i];
  buf[i] = 0;
  return 0;
}
/* destrutores de thread_local do EXE: o SODOS nao chama na saida da thread */
static WCDECL void u_register_tls_exe_atexit(void* cb) { (void)cb; }
static WCDECL void u_perror(const char* s) {
  int e = get_errno();
  const char* m = e >= 0 && e < NERR ? errlist[e] : "Unknown error";
  char line[400];
  int n = 0;
  if (s && *s) n = snprintf(line, sizeof(line), "%s: ", s);
  n += snprintf(line + n, sizeof(line) - (size_t)n, "%s\n", m);
  u_write(2, line, (unsigned)n);
}
/* abort do crt.c (sai com 3), mas antes diz no serial quem chamou */
static void log_caller(const char* what, uint64_t ra) {
  struct wmod* m = pe_from_addr(ra);
  wlog(what, m ? m->name : "?");
  wlogx("  rva ", m ? ra - (uint64_t)(uintptr_t)m->base : ra);
}
static WCDECL __attribute__((noreturn)) void u_abort_real(void) {
  typedef void(WCDECL * fn)(void);
  static fn a;
  int i;
  if (!a)
    for (i = 0; crt_syms[i].name; i++)
      if (wstreq(crt_syms[i].name, "abort")) a = (fn)crt_syms[i].fn;
  if (a) a();
  for (;;) k_thread_yield();
}
static WCDECL __attribute__((noreturn)) void u_abort(void) {
  log_caller("abort chamado por ", (uint64_t)(uintptr_t)__builtin_return_address(0));
  u_abort_real();
}
static WCDECL void u_assert(const char* msg, const char* file, unsigned line) {
  char b[600];
  int n = snprintf(b, sizeof(b), "Assertion failed: %s, file %s, line %u\n", msg ? msg : "?", file ? file : "?", line);
  u_write(2, b, (unsigned)n);
  wlog("assert: ", b);
  u_abort();
}
static WCDECL void u_wassert(const wchar16* msg, const wchar16* file, unsigned line) {
  char *a = to8(msg), *b = to8(file);
  u_assert(a, b, line);
}
static WCDECL int u_raise(int sig) {
  if (sig == 22 || sig == 6) u_abort(); /* SIGABRT */
  return 0;
}

/* ---------- heap ---------- */
/* bloco alinhado: [cru ... | ponteiro cru | tamanho][dados alinhados] */
static WCDECL void* u_aligned_malloc(size_t n, size_t a) {
  char* raw;
  uintptr_t p;
  if (a < 16) a = 16;
  if (a & (a - 1)) {
    set_errno(U_EINVAL);
    return 0;
  }
  raw = (char*)umalloc(n + a + 16);
  if (!raw) return 0;
  p = ((uintptr_t)raw + 16 + a - 1) & ~(uintptr_t)(a - 1);
  ((void**)p)[-1] = raw;
  ((size_t*)p)[-2] = n;
  return (void*)p;
}
static WCDECL void u_aligned_free(void* p) {
  if (p) ufree(((void**)p)[-1]);
}
static WCDECL void* u_aligned_realloc(void* p, size_t n, size_t a) {
  void* q;
  size_t old;
  if (!p) return u_aligned_malloc(n, a);
  if (!n) {
    u_aligned_free(p);
    return 0;
  }
  old = ((size_t*)p)[-2];
  q = u_aligned_malloc(n, a);
  if (!q) return 0;
  memcpy(q, p, old < n ? old : n);
  u_aligned_free(p);
  return q;
}
static WCDECL int u_heapmin(void) { return 0; }

/* ---------- locale / multibyte (UTF-8) ---------- */
static WCDECL unsigned u_lc_codepage(void) { return 65001; }
static WCDECL int u_mb_cur_max(void) { return 4; }
/* O UCRT com a pagina de codigo UTF-8 (GetACP = 65001) da nomes "....utf8":
 * o GLib (localcharset do gnulib) so ve UTF-8 assim; com "C" ele pedia
 * "CP65001" ao libiconv, que nao converte, e o Inkscape morria com
 * Glib::ConvertError ao escrever no console. */
static WCDECL char* u_setlocale(int cat, const char* loc) {
  static char name[] = "C.utf8";
  (void)cat;
  (void)loc;
  return name;
}
static WCDECL wchar16* u_wsetlocale(int cat, const wchar16* loc) {
  static wchar16 name[] = {'C', '.', 'u', 't', 'f', '8', 0};
  (void)cat;
  (void)loc;
  return name;
}
static WCDECL int u_configthreadlocale(int t) {
  (void)t;
  return 2;
}
/* .NET 8 (apphost, hostfxr): locale "C" sempre; nada a travar */
static WCDECL void u_lock_locales(void) {}
static WCDECL wchar16** u_lc_locale_name(void) {
  static wchar16* names[6]; /* LC_ALL..LC_TIME: nulos = "C" */
  return names;
}
static unsigned short wclass(wchar16 c);
/* _pctype do locale "C": a tabela comeca em [-1] (EOF = 0). Todo processo
 * monta igual, entao a corrida na primeira chamada e inofensiva. */
static WCDECL const unsigned short* u_pctype(void) {
  static unsigned short t[257];
  static volatile int ready;
  if (!ready) {
    int c;
    for (c = 0; c < 128; c++) t[c + 1] = wclass((wchar16)c) & 0x1FF;
    ready = 1;
  }
  return t + 1;
}
/* um caractere UTF-8 -> codigo; devolve bytes usados, -2 incompleto, -1 erro */
static int u8dec(const unsigned char* s, size_t n, unsigned* out) {
  unsigned c, v;
  int k, i;
  if (!n) return -2;
  c = s[0];
  if (c < 0x80) {
    *out = c;
    return c ? 1 : 0;
  }
  if (c < 0xC2) return -1;
  k = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
  if (c > 0xF4) return -1;
  v = c & (0x7Fu >> k);
  for (i = 1; i < k; i++) {
    if ((size_t)i >= n) return -2;
    if ((s[i] & 0xC0) != 0x80) return -1;
    v = (v << 6) | (s[i] & 0x3F);
  }
  *out = v;
  return k;
}
static WCDECL size_t u_mbrtowc(wchar16* pwc, const char* s, size_t n, void* ps) {
  unsigned v;
  int k;
  (void)ps;
  if (!s) return 0;
  k = u8dec((const unsigned char*)s, n, &v);
  if (k == -1) {
    set_errno(U_EILSEQ);
    return (size_t)-1;
  }
  if (k == -2) return (size_t)-2;
  if (pwc) *pwc = v > 0xFFFF ? 0xFFFD : (wchar16)v;
  return (size_t)k;
}
static WCDECL size_t u_mbrlen(const char* s, size_t n, void* ps) { return u_mbrtowc(0, s, n, ps); }
static WCDECL int u_mbtowc(wchar16* pwc, const char* s, size_t n) {
  size_t r;
  if (!s) return 0;
  r = u_mbrtowc(pwc, s, n, 0);
  return r == (size_t)-1 || r == (size_t)-2 ? -1 : (int)r;
}
static WCDECL size_t u_mbstowcs(wchar16* d, const char* s, size_t n) {
  size_t o = 0;
  const unsigned char* p = (const unsigned char*)s;
  if (!s) return (size_t)-1;
  while (*p) {
    unsigned v;
    int k = u8dec(p, 4, &v);
    if (k <= 0) {
      set_errno(U_EILSEQ);
      return (size_t)-1;
    }
    if (d) {
      if (o >= n) return o;
      d[o] = v > 0xFFFF ? 0xFFFD : (wchar16)v;
    }
    o++;
    p += k;
  }
  if (d && o < n) d[o] = 0;
  return o;
}
static WCDECL size_t u_mbsrtowcs(wchar16* d, const char** src, size_t n, void* ps) {
  size_t r;
  (void)ps;
  if (!src || !*src) return 0;
  r = u_mbstowcs(d, *src, n);
  if (d && r != (size_t)-1 && r < n) *src = 0;
  return r;
}
static int u8enc(unsigned c, char* b) {
  if (c < 0x80) {
    b[0] = (char)c;
    return 1;
  }
  if (c < 0x800) {
    b[0] = (char)(0xC0 | (c >> 6));
    b[1] = (char)(0x80 | (c & 0x3F));
    return 2;
  }
  b[0] = (char)(0xE0 | (c >> 12));
  b[1] = (char)(0x80 | ((c >> 6) & 0x3F));
  b[2] = (char)(0x80 | (c & 0x3F));
  return 3;
}
static WCDECL size_t u_wcrtomb(char* s, wchar16 c, void* ps) {
  char b[4];
  (void)ps;
  if (!s) return 1;
  {
    int k = u8enc(c, b);
    memcpy(s, b, (size_t)k);
    return (size_t)k;
  }
}
static WCDECL int u_wctomb(char* s, wchar16 c) { return s ? (int)u_wcrtomb(s, c, 0) : 0; }
static WCDECL size_t u_wcstombs(char* d, const wchar16* s, size_t n) {
  char* a;
  size_t k;
  if (!s) return (size_t)-1;
  a = to8(s);
  if (!a) return (size_t)-1;
  k = strlen(a);
  if (d) {
    if (k >= n) {
      /* nao corta no meio de um caractere */
      size_t c = n;
      while (c > 0 && ((unsigned char)a[c] & 0xC0) == 0x80) c--;
      memcpy(d, a, c);
      k = c;
    } else {
      memcpy(d, a, k + 1);
    }
  }
  k_free(a);
  return k;
}
static WCDECL size_t u_wcsrtombs(char* d, const wchar16** src, size_t n, void* ps) {
  size_t r;
  (void)ps;
  if (!src || !*src) return 0;
  r = u_wcstombs(d, *src, n);
  if (d && r != (size_t)-1 && r < n) *src = 0;
  return r;
}
static WCDECL unsigned short u_btowc(int c) { return c >= 0 && c < 0x80 ? (unsigned short)c : 0xFFFF; }
static WCDECL int u_wctob(unsigned short c) { return c < 0x80 ? c : -1; }
static WCDECL unsigned char* u_mbsinc(const unsigned char* p) { return (unsigned char*)(p + 1); }
static WCDECL unsigned char* u_mbsdec(const unsigned char* a, const unsigned char* p) {
  return p > a ? (unsigned char*)(p - 1) : 0;
}
static WCDECL unsigned char* u_mbsrchr(const unsigned char* s, unsigned c) {
  return (unsigned char*)strrchr((const char*)s, (int)c);
}

/* ---------- conversoes ---------- */
static int wdig(wchar16 c, int base) {
  int v;
  if (c >= '0' && c <= '9') v = c - '0';
  else if ((c | 32) >= 'a' && (c | 32) <= 'z') v = (c | 32) - 'a' + 10;
  else return -1;
  return v < base ? v : -1;
}
static unsigned long long wcs_to_ull(const wchar16* s, wchar16** end, int base, int* neg, int* any) {
  const wchar16* p = s;
  unsigned long long v = 0;
  *neg = 0;
  *any = 0;
  while (*p == ' ' || (*p >= 9 && *p <= 13)) p++;
  if (*p == '-' || *p == '+') *neg = *p++ == '-';
  if ((base == 0 || base == 16) && p[0] == '0' && (p[1] | 32) == 'x' && wdig(p[2], 16) >= 0) {
    p += 2;
    base = 16;
  } else if (base == 0) base = p[0] == '0' ? 8 : 10;
  for (; wdig(*p, base) >= 0; p++) {
    v = v * (unsigned)base + (unsigned)wdig(*p, base);
    *any = 1;
  }
  if (end) *end = (wchar16*)(*any ? p : s);
  return v;
}
static WCDECL unsigned long long u_wcstoull(const wchar16* s, wchar16** e, int b) {
  int neg, any;
  unsigned long long v = wcs_to_ull(s, e, b, &neg, &any);
  return neg ? (unsigned long long)(-(long long)v) : v;
}
static WCDECL long long u_wcstoll(const wchar16* s, wchar16** e, int b) { return (long long)u_wcstoull(s, e, b); }
static WCDECL long u_wcstol(const wchar16* s, wchar16** e, int b) {
  int neg, any;
  unsigned long long v = wcs_to_ull(s, e, b, &neg, &any);
  if (!neg && v > 0x7FFFFFFFull) {
    set_errno(U_ERANGE);
    return 0x7FFFFFFF;
  }
  if (neg && v > 0x80000000ull) {
    set_errno(U_ERANGE);
    return (long)0x80000000;
  }
  return neg ? -(long)v : (long)v;
}
static WCDECL unsigned long u_wcstoul(const wchar16* s, wchar16** e, int b) {
  int neg, any;
  unsigned long long v = wcs_to_ull(s, e, b, &neg, &any);
  if (v > 0xFFFFFFFFull) {
    set_errno(U_ERANGE);
    return 0xFFFFFFFFu;
  }
  return neg ? (unsigned long)(-(long)v) : (unsigned long)v;
}
static WCDECL int u_wtoi(const wchar16* s) { return (int)u_wcstol(s, 0, 10); }
static WCDECL long u_atol(const char* s) { return (long)strtol(s, 0, 10); }
static WCDECL unsigned long long u_strtoumax(const char* s, char** e, int b) { return strtoull(s, e, b); }
static WCDECL double u_wcstod(const wchar16* s, wchar16** e) {
  char b[128];
  int i;
  char* ee;
  double v;
  for (i = 0; i < 127 && s[i] && s[i] < 128; i++) b[i] = (char)s[i];
  b[i] = 0;
  v = strtod(b, &ee);
  if (e) *e = (wchar16*)(s + (ee - b));
  return v;
}
/* qsort_s (msvcrt): comparacao com contexto. O Mesa (libgallium_wgl.dll do
 * opengl32 por software) chama na criacao do contexto. Shell sort no lugar:
 * sem recursao e sem memoria extra alem de um elemento. */
static WCDECL void u_qsort_s(void* base, size_t n, size_t sz, int(WCDECL* cmp)(void*, const void*, const void*),
                              void* ctx) {
  static const size_t gaps[] = {701, 301, 132, 57, 23, 10, 4, 1};
  char* b = (char*)base;
  char* t;
  size_t g, i, j;
  int k;
  if (!b || !cmp || n < 2 || !sz) return;
  t = (char*)k_malloc((unsigned)sz);
  if (!t) return;
  for (k = 0; k < 8; k++) {
    g = gaps[k];
    if (g >= n) continue;
    for (i = g; i < n; i++) {
      memcpy(t, b + i * sz, sz);
      for (j = i; j >= g && cmp(ctx, b + (j - g) * sz, t) > 0; j -= g) memcpy(b + j * sz, b + (j - g) * sz, sz);
      memcpy(b + j * sz, t, sz);
    }
  }
  k_free(t);
}
/* _ultoa (msvcrt): unsigned long (32 bits no Windows) em texto na base pedida */
static WCDECL char* u_ultoa(unsigned int v, char* buf, int radix) {
  char t[40];
  int k = 0, i;
  if (!buf) return buf;
  if (radix < 2 || radix > 36) radix = 10;
  do {
    int d = (int)(v % (unsigned)radix);
    t[k++] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
    v /= (unsigned)radix;
  } while (v);
  for (i = 0; i < k; i++) buf[i] = t[k - 1 - i];
  buf[k] = 0;
  return buf;
}
/* _set_error_mode (msvcrt): sem caixa de erro; devolve o modo anterior (0) */
static WCDECL int u_set_error_mode(int m) {
  (void)m;
  return 0;
}
static WCDECL int u_ui64toa_s(unsigned long long v, char* buf, size_t n, int radix) {
  char t[72];
  int k = 0;
  if (!buf || !n || radix < 2 || radix > 36) return U_EINVAL;
  do {
    int d = (int)(v % (unsigned)radix);
    t[k++] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
    v /= (unsigned)radix;
  } while (v);
  if ((size_t)k >= n) {
    buf[0] = 0;
    return U_ERANGE;
  }
  {
    int i;
    for (i = 0; i < k; i++) buf[i] = t[k - 1 - i];
    buf[k] = 0;
  }
  return 0;
}

/* ---------- cadeias ---------- */
static WCDECL int u_isalnum(int c) { return (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z'); }
static WCDECL int u_iscntrl(int c) { return (c >= 0 && c < 32) || c == 127; }
static WCDECL int u_isgraph(int c) { return c > 32 && c < 127; }
static WCDECL int u_islower(int c) { return c >= 'a' && c <= 'z'; }
static WCDECL int u_isupper(int c) { return c >= 'A' && c <= 'Z'; }
static WCDECL int u_isprint(int c) { return c >= 32 && c < 127; }
static WCDECL int u_ispunct(int c) { return u_isgraph(c) && !u_isalnum(c); }
static WCDECL int u_isxdigit(int c) { return (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'f'); }
static WCDECL int u_isblank(int c) { return c == ' ' || c == '\t'; }
static wchar16 wlow(wchar16 c) {
  if ((c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7)) return (wchar16)(c + 32);
  if (c >= 0x391 && c <= 0x3A9) return (wchar16)(c + 32);
  if (c >= 0x410 && c <= 0x42F) return (wchar16)(c + 32);
  return c;
}
static wchar16 wup(wchar16 c) {
  if ((c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7)) return (wchar16)(c - 32);
  if (c >= 0x3B1 && c <= 0x3C9 && c != 0x3C2) return (wchar16)(c - 32);
  if (c >= 0x430 && c <= 0x44F) return (wchar16)(c - 32);
  return c;
}
static WCDECL unsigned short u_towlower(unsigned short c) { return wlow(c); }
static WCDECL unsigned short u_towupper(unsigned short c) { return wup(c); }
/* wctype: 1 upper 2 lower 4 digit 8 space 16 punct 32 cntrl 64 blank 128 xdigit 0x100 alpha */
static WCDECL unsigned short u_wctype(const char* n) {
  static const struct {
    const char* n;
    unsigned short m;
  } t[] = {{"alnum", 0x107}, {"alpha", 0x103}, {"blank", 0x40}, {"cntrl", 0x20}, {"digit", 4}, {"graph", 0x117},
           {"lower", 2}, {"print", 0x157}, {"punct", 0x10}, {"space", 8}, {"upper", 1}, {"xdigit", 0x80}};
  unsigned i;
  for (i = 0; i < sizeof(t) / sizeof(t[0]); i++)
    if (n && wstreq(n, t[i].n)) return t[i].m;
  return 0;
}
static unsigned short wclass(wchar16 c) {
  unsigned short m = 0;
  if (c == ' ' || (c >= 9 && c <= 13) || c == 0x85 || c == 0xA0 || c == 0x3000 || (c >= 0x2000 && c <= 0x200A) ||
      c == 0x2028 || c == 0x2029)
    m |= 8;
  if (c == ' ' || c == '\t') m |= 0x40;
  if (c < 32 || c == 127 || (c >= 0x80 && c < 0xA0)) m |= 0x20;
  if (c >= '0' && c <= '9') m |= 4 | 0x80;
  if ((c | 32) >= 'a' && (c | 32) <= 'f') m |= 0x80;
  if (c >= 'A' && c <= 'Z') m |= 1 | 0x100;
  else if (c >= 'a' && c <= 'z') m |= 2 | 0x100;
  else if (c >= 0xC0 && c != 0xD7 && c != 0xF7 && !(m & 8)) {
    if (wlow(c) != c) m |= 1;
    else if (wup(c) != c) m |= 2;
    m |= 0x100;
  } else if (c > 32 && c < 127 && !(m & 4)) m |= 0x10;
  else if (c >= 0xA1 && c < 0xC0) m |= 0x10;
  if (!(m & 0x28)) m |= 0x200; /* imprimivel (interno) */
  return m;
}
static WCDECL int u_iswctype(unsigned short c, unsigned short mask) {
  unsigned short m = wclass(c);
  if (mask & 0x100 && m & 0x100) return 1;
  if ((mask & 0x10) && (m & 0x10)) return 1;
  if (mask == 0x157 /* print */) return (m & 0x200) || c == ' ';
  if (mask == 0x117 /* graph */) return (m & 0x200) && c != ' ';
  return (m & mask & 0xFF) != 0;
}
static WCDECL int u_iswprint(unsigned short c) { return u_iswctype(c, 0x157); }
static WCDECL int u_iswblank(unsigned short c) { return c == ' ' || c == '\t'; }
static WCDECL int u_iswalpha(unsigned short c) { return (wclass(c) & 0x100) != 0; }
static WCDECL int u_iswdigit(unsigned short c) { return c >= '0' && c <= '9'; }
static WCDECL int u_iswspace(unsigned short c) { return (wclass(c) & 8) != 0; }
static WCDECL int u_iswalnum(unsigned short c) { return u_iswalpha(c) || u_iswdigit(c); }
static WCDECL int u_iswupper(unsigned short c) { return (wclass(c) & 1) != 0; }
static WCDECL int u_iswlower(unsigned short c) { return (wclass(c) & 2) != 0; }
static WCDECL int u_iswpunct(unsigned short c) { return (wclass(c) & 0x10) != 0; }
static WCDECL int u_iswxdigit(unsigned short c) { return (wclass(c) & 0x80) != 0; }
static WCDECL int u_iswcntrl(unsigned short c) { return (wclass(c) & 0x20) != 0; }

static WCDECL int u_stricmp(const char* a, const char* b) {
  for (;; a++, b++) {
    int x = (unsigned char)*a, y = (unsigned char)*b;
    if (x >= 'A' && x <= 'Z') x += 32;
    if (y >= 'A' && y <= 'Z') y += 32;
    if (x != y || !x) return x - y;
  }
}
static WCDECL int u_strnicmp(const char* a, const char* b, size_t n) {
  for (; n; n--, a++, b++) {
    int x = (unsigned char)*a, y = (unsigned char)*b;
    if (x >= 'A' && x <= 'Z') x += 32;
    if (y >= 'A' && y <= 'Z') y += 32;
    if (x != y || !x) return x - y;
  }
  return 0;
}
static WCDECL int u_wcsicmp(const wchar16* a, const wchar16* b) {
  for (;; a++, b++) {
    int x = wlow(*a), y = wlow(*b);
    if (x != y || !x) return x - y;
  }
}
static WCDECL int u_wcsnicmp(const wchar16* a, const wchar16* b, size_t n) {
  for (; n; n--, a++, b++) {
    int x = wlow(*a), y = wlow(*b);
    if (x != y || !x) return x - y;
  }
  return 0;
}
static WCDECL wchar16* u_wcsdup(const wchar16* s) { return s ? wdup_prog(s) : 0; }
static WCDECL int u_strcoll(const char* a, const char* b) { return strcmp(a, b); }
static WCDECL size_t u_strxfrm(char* d, const char* s, size_t n) {
  size_t k = strlen(s);
  if (d && n) {
    strncpy(d, s, n);
    if (k >= n) d[n - 1] = 0;
  }
  return k;
}
static WCDECL int u_wcscoll(const wchar16* a, const wchar16* b) {
  for (; *a && *a == *b; a++, b++) {
  }
  return (int)*a - (int)*b;
}
static WCDECL size_t u_wcsxfrm(wchar16* d, const wchar16* s, size_t n) {
  size_t k = wstrlen16(s);
  if (d && n) {
    size_t c = k < n - 1 ? k : n - 1;
    memcpy(d, s, c * 2);
    d[c] = 0;
  }
  return k;
}
static WCDECL char* u_strncat(char* d, const char* s, size_t n) { return strncat(d, s, n); }
static WCDECL char* u_strpbrk(const char* s, const char* a) { return strpbrk(s, a); }
static WCDECL size_t u_strspn(const char* s, const char* a) { return strspn(s, a); }
static WCDECL size_t u_strcspn(const char* s, const char* a) { return strcspn(s, a); }
static WCDECL char* u_strtok(char* s, const char* d) {
  struct ucrt_state* st = us();
  char* p;
  if (!st) return 0;
  if (s) st->strtok_p = s;
  p = st->strtok_p;
  if (!p) return 0;
  p += strspn(p, d);
  if (!*p) {
    st->strtok_p = 0;
    return 0;
  }
  st->strtok_p = p + strcspn(p, d);
  if (*st->strtok_p) *st->strtok_p++ = 0;
  else st->strtok_p = 0;
  return p;
}
static WCDECL char* u_strtok_s(char* s, const char* d, char** ctx) {
  char* p = s ? s : *ctx;
  if (!p) return 0;
  p += strspn(p, d);
  if (!*p) {
    *ctx = p;
    return 0;
  }
  *ctx = p + strcspn(p, d);
  if (**ctx) *(*ctx)++ = 0;
  return p;
}
static WCDECL int u_strncpy_s(char* d, size_t dn, const char* s, size_t n) {
  size_t k;
  if (!d || !dn) return U_EINVAL;
  if (!s) {
    d[0] = 0;
    return U_EINVAL;
  }
  k = strnlen(s, n == (size_t)-1 ? dn : n);
  if (n == (size_t)-1 && k >= dn) k = dn - 1;
  if (k >= dn) {
    d[0] = 0;
    return U_ERANGE;
  }
  memcpy(d, s, k);
  d[k] = 0;
  return 0;
}
static size_t wcs_spn(const wchar16* s, const wchar16* a, int in) {
  size_t i;
  for (i = 0; s[i]; i++) {
    const wchar16* q;
    int found = 0;
    for (q = a; *q; q++)
      if (*q == s[i]) {
        found = 1;
        break;
      }
    if (found != in) break;
  }
  return i;
}
static WCDECL size_t u_wcsspn(const wchar16* s, const wchar16* a) { return wcs_spn(s, a, 1); }
static WCDECL size_t u_wcscspn(const wchar16* s, const wchar16* a) { return wcs_spn(s, a, 0); }
static WCDECL wchar16* u_wcspbrk(const wchar16* s, const wchar16* a) {
  size_t k = wcs_spn(s, a, 0);
  return s[k] ? (wchar16*)(s + k) : 0;
}
static WCDECL wchar16* u_wcstok_s(wchar16* s, const wchar16* d, wchar16** ctx) {
  wchar16* p = s ? s : *ctx;
  if (!p) return 0;
  p += wcs_spn(p, d, 1);
  if (!*p) {
    *ctx = p;
    return 0;
  }
  *ctx = p + wcs_spn(p, d, 0);
  if (**ctx) *(*ctx)++ = 0;
  return p;
}
static WCDECL wchar16* u_wcstok(wchar16* s, const wchar16* d, wchar16** ctx) {
  struct ucrt_state* st = us();
  return u_wcstok_s(s, d, ctx ? ctx : &st->wcstok_p);
}
static WCDECL size_t u_wcsnlen(const wchar16* s, size_t n) {
  size_t i;
  for (i = 0; i < n && s[i]; i++) {
  }
  return i;
}
static WCDECL wchar16* u_wcsncpy(wchar16* d, const wchar16* s, size_t n) {
  size_t i;
  for (i = 0; i < n && s[i]; i++) d[i] = s[i];
  for (; i < n; i++) d[i] = 0;
  return d;
}
static WCDECL int u_wcsncpy_s(wchar16* d, size_t dn, const wchar16* s, size_t n) {
  size_t k;
  if (!d || !dn) return U_EINVAL;
  if (!s) {
    d[0] = 0;
    return U_EINVAL;
  }
  k = u_wcsnlen(s, n == (size_t)-1 ? dn : n);
  if (n == (size_t)-1 && k >= dn) k = dn - 1;
  if (k >= dn) {
    d[0] = 0;
    return U_ERANGE;
  }
  memcpy(d, s, k * 2);
  d[k] = 0;
  return 0;
}
static WCDECL int u_wcscpy_s(wchar16* d, size_t dn, const wchar16* s) {
  size_t k;
  if (!d || !dn || !s) return U_EINVAL;
  k = wstrlen16(s);
  if (k >= dn) {
    d[0] = 0;
    return U_ERANGE;
  }
  memcpy(d, s, (k + 1) * 2);
  return 0;
}
static WCDECL int u_wcscat_s(wchar16* d, size_t dn, const wchar16* s) {
  size_t a, k;
  if (!d || !dn || !s) return U_EINVAL;
  a = u_wcsnlen(d, dn);
  k = wstrlen16(s);
  if (a + k >= dn) {
    d[0] = 0;
    return U_ERANGE;
  }
  memcpy(d + a, s, (k + 1) * 2);
  return 0;
}
static WCDECL wchar16* u_wcsrchr(const wchar16* s, wchar16 c) {
  const wchar16* r = 0;
  for (;; s++) {
    if (*s == c) r = s;
    if (!*s) break;
  }
  return (wchar16*)r;
}
static WCDECL int u_strcpy_s(char* d, size_t dn, const char* s) {
  size_t k;
  if (!d || !dn || !s) return U_EINVAL;
  k = strlen(s);
  if (k >= dn) {
    d[0] = 0;
    return U_ERANGE;
  }
  memcpy(d, s, k + 1);
  return 0;
}
static WCDECL int u_strcat_s(char* d, size_t dn, const char* s) {
  size_t a, k;
  if (!d || !dn || !s) return U_EINVAL;
  a = strnlen(d, dn);
  k = strlen(s);
  if (a + k >= dn) {
    d[0] = 0;
    return U_ERANGE;
  }
  memcpy(d + a, s, k + 1);
  return 0;
}
/* strncat_s/wcsncat_s: n = _TRUNCATE ((size_t)-1) corta no que couber (STRUNCATE) */
#define U_STRUNCATE 80
static WCDECL int u_strncat_s(char* d, size_t dn, const char* s, size_t n) {
  size_t a, k;
  if (!d || !dn) return U_EINVAL;
  if (!s && n) {
    d[0] = 0;
    return U_EINVAL;
  }
  a = strnlen(d, dn);
  if (a == dn) {
    d[0] = 0;
    return U_EINVAL;
  }
  k = s ? strnlen(s, n == (size_t)-1 ? dn : n) : 0;
  if (a + k >= dn) {
    if (n == (size_t)-1) {
      k = dn - a - 1;
      memcpy(d + a, s, k);
      d[a + k] = 0;
      return U_STRUNCATE;
    }
    d[0] = 0;
    return U_ERANGE;
  }
  memcpy(d + a, s, k);
  d[a + k] = 0;
  return 0;
}
static WCDECL int u_wcsncat_s(wchar16* d, size_t dn, const wchar16* s, size_t n) {
  size_t a = 0, k = 0;
  if (!d || !dn) return U_EINVAL;
  if (!s && n) {
    d[0] = 0;
    return U_EINVAL;
  }
  while (a < dn && d[a]) a++;
  if (a == dn) {
    d[0] = 0;
    return U_EINVAL;
  }
  if (s)
    while (k < (n == (size_t)-1 ? dn : n) && s[k]) k++;
  if (a + k >= dn) {
    if (n == (size_t)-1) {
      k = dn - a - 1;
      memcpy(d + a, s, k * 2);
      d[a + k] = 0;
      return U_STRUNCATE;
    }
    d[0] = 0;
    return U_ERANGE;
  }
  memcpy(d + a, s, k * 2);
  d[a + k] = 0;
  return 0;
}
static WCDECL size_t u_strncnt(const char* s, size_t n) { return strnlen(s, n); }
static WCDECL int u_iswascii(unsigned short c) { return c < 0x80; }
/* _itow_s/_ltow_s (long = 32 bits no Windows): negativo so na base 10 */
static int itow_s(int64_t v, int neg_ok, wchar16* buf, size_t n, int radix) {
  char tmp[72];
  int i = 0, k = 0;
  uint64_t u;
  if (!buf || !n) return U_EINVAL;
  buf[0] = 0;
  if (radix < 2 || radix > 36) return U_EINVAL;
  u = (neg_ok && v < 0) ? (uint64_t)(-v) : (uint64_t)(uint32_t)v;
  do {
    int d = (int)(u % (unsigned)radix);
    tmp[i++] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
    u /= (unsigned)radix;
  } while (u);
  if (neg_ok && v < 0) tmp[i++] = '-';
  if ((size_t)i >= n) return U_ERANGE;
  while (i) buf[k++] = (wchar16)tmp[--i];
  buf[k] = 0;
  return 0;
}
static WCDECL int u_itow_s(int v, wchar16* buf, size_t n, int radix) { return itow_s(v, radix == 10, buf, n, radix); }

/* ---------- matematica ---------- */
#define D1(n) \
  static WCDECL double u_##n(double x) { return n(x); }
#define F1(n) \
  static WCDECL float u_##n(float x) { return n(x); }
#define D2(n) \
  static WCDECL double u_##n(double x, double y) { return n(x, y); }
#define F2(n) \
  static WCDECL float u_##n(float x, float y) { return n(x, y); }
D1(acos) D1(asin) D1(atan) D1(acosh) D1(asinh) D1(atanh) D1(cbrt) D1(cos) D1(cosh) D1(exp) D1(exp2) D1(expm1)
D1(log) D1(log10) D1(log1p) D1(log2) D1(nearbyint) D1(round) D1(sin) D1(sinh) D1(tan) D1(tanh) D1(trunc)
F1(acosf) F1(asinf) F1(atanf) F1(cbrtf) F1(ceilf) F1(cosf) F1(coshf) F1(expf)
F1(floorf) F1(log10f) F1(log2f) F1(logf) F1(roundf) F1(sinf) F1(sinhf) F1(sqrtf) F1(tanf) F1(tanhf)
F1(truncf)
D2(atan2) D2(fmax) D2(fmin) D2(fmod) D2(hypot) D2(remainder) D2(copysign)
F2(atan2f) F2(fmodf) F2(powf)
D1(logb)
/* a libm do WINE.DLL nao tem erf nem exp2f */
static WCDECL float u_exp2f(float x) { return (float)exp2((double)x); }
static WCDECL double u_erf(double x) { /* Abramowitz-Stegun 7.1.26, erro < 1,5e-7 */
  double s = x < 0 ? -1 : 1, t, y;
  x = fabs(x);
  t = 1.0 / (1.0 + 0.3275911 * x);
  y = 1.0 - (((((1.061405429 * t - 1.453152027) * t) + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t * exp(-x * x);
  return s * y;
}
static WCDECL double u_fma(double a, double b, double c) { return fma(a, b, c); }
static WCDECL float u_fmaf(float a, float b, float c) { return (float)fma(a, b, c); }
/* a libm do SODOS nao tem estas versoes float */
static WCDECL float u_acoshf(float x) { return (float)acosh(x); }
static WCDECL float u_asinhf(float x) { return (float)asinh(x); }
static WCDECL float u_atanhf(float x) { return (float)atanh(x); }
static WCDECL float u_log1pf(float x) { return (float)log1p(x); }
static WCDECL long u_lrint(double x) { return (long)lrint(x); }
static WCDECL long u_lround(double x) { return (long)lround(x); }
static WCDECL long u_lroundf(float x) { return (long)lround(x); }
static WCDECL long long u_llroundf(float x) { return llround(x); }
static WCDECL long long u_llround(double x) { return llround(x); }
static WCDECL long long u_llrint(double x) { return llrint(x); }
static WCDECL double u_modf(double x, double* i) { return modf(x, i); }
static WCDECL float u_modff(float x, float* i) { return modff(x, i); }
static WCDECL double u_ldexp(double x, int e) { return ldexp(x, e); }
static WCDECL float u_ldexpf(float x, int e) { return ldexpf(x, e); }
static WCDECL double u_rint(double x) { return rint(x); }
static WCDECL float u_rintf(float x) { return rintf(x); }


static WCDECL int u_isnan(double x) { return x != x; }
static WCDECL int u_isnanf(float x) { return x != x; }
static WCDECL float u_copysignf(float x, float y) { return __builtin_copysignf(x, y); }
/* ilogb: FP_ILOGB0 = INT_MIN e FP_ILOGBNAN = INT_MAX no UCRT */
static WCDECL int u_ilogb(double x) {
  union {
    double d;
    uint64_t u;
  } v = {x};
  int e = (int)((v.u >> 52) & 0x7FF);
  uint64_t m = v.u & 0xFFFFFFFFFFFFFull;
  if (e == 0x7FF) return 0x7FFFFFFF;
  if (e == 0) {
    if (!m) return (int)0x80000000;
    e = -1022;
    while (!(m & (1ull << 52))) {
      m <<= 1;
      e--;
    }
    return e;
  }
  return e - 1023;
}
static WCDECL int u_ilogbf(float x) { return u_ilogb((double)x); }
static WCDECL int u_finite(double x) { return x == x && x - x == 0; }
/* Bessel: nenhum programa daqui usa de verdade; aproximacao em serie */
static double bessel_j(int n, double x) {
  double s = 0, t;
  int k;
  if (n < 0) return (n & 1 ? -1 : 1) * bessel_j(-n, x);
  t = 1;
  for (k = 1; k <= n; k++) t *= x / 2 / k;
  for (k = 0; k < 60; k++) {
    s += t;
    t *= -(x * x / 4) / ((k + 1) * (double)(k + 1 + n));
  }
  return s;
}
static WCDECL double u_j0(double x) { return bessel_j(0, x); }
static WCDECL double u_j1(double x) { return bessel_j(1, x); }
static WCDECL double u_jn(int n, double x) { return bessel_j(n, x); }
static WCDECL double u_y0(double x) {
  (void)x;
  return 0;
}
static WCDECL double u_y1(double x) {
  (void)x;
  return 0;
}
static WCDECL double u_yn(int n, double x) {
  (void)n; (void)x;
  return 0;
}

/* ---------- utilidades ---------- */
static WCDECL void* u_bsearch(const void* key, const void* base, size_t n, size_t sz,
                              int(WCDECL* cmp)(const void*, const void*)) {
  size_t lo = 0, hi = n;
  while (lo < hi) {
    size_t mid = (lo + hi) / 2;
    const char* p = (const char*)base + mid * sz;
    int c = cmp(key, p);
    if (!c) return (void*)p;
    if (c < 0) hi = mid;
    else lo = mid + 1;
  }
  return 0;
}
struct divt {
  int q, r;
};
static WCDECL struct divt u_div(int a, int b) {
  struct divt d;
  d.q = a / b;
  d.r = a % b;
  return d;
}
struct ldivt {
  long q, r;
};
static WCDECL struct ldivt u_ldiv(long a, long b) {
  struct ldivt d;
  d.q = a / b;
  d.r = a % b;
  return d;
}
static WCDECL int u_rand(void) {
  struct ucrt_state* s = us();
  if (!s) return 0;
  s->rand_seed = s->rand_seed * 214013u + 2531011u;
  return (int)((s->rand_seed >> 16) & 0x7FFF);
}
static WCDECL void u_srand(unsigned seed) {
  struct ucrt_state* s = us();
  if (s) s->rand_seed = seed;
}
static WCDECL int u_abs(int x) { return x < 0 ? -x : x; }
static WCDECL long u_labs(long x) { return x < 0 ? -x : x; }
static WCDECL long long u_llabs(long long x) { return x < 0 ? -x : x; }

/* ---------- tempo (o relogio do SODOS e a hora local; fuso = UTC) ---------- */
struct mstm {
  int sec, min, hour, mday, mon, year, wday, yday, isdst;
};
static int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
  int64_t era;
  unsigned yoe, doy, doe;
  y -= m <= 2;
  era = (y >= 0 ? y : y - 399) / 400;
  yoe = (unsigned)(y - era * 400);
  doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (int64_t)doe - 719468;
}
static void civil_from_days(int64_t z, int* y, int* m, int* d) {
  int64_t era;
  unsigned doe, yoe, doy, mp;
  z += 719468;
  era = (z >= 0 ? z : z - 146096) / 146097;
  doe = (unsigned)(z - era * 146097);
  yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  mp = (5 * doy + 2) / 153;
  *d = (int)(doy - (153 * mp + 2) / 5 + 1);
  *m = (int)(mp < 10 ? mp + 3 : mp - 9);
  *y = (int)((int64_t)yoe + era * 400 + (*m <= 2));
}
static int to_tm(int64_t t, struct mstm* tm) {
  int64_t days = t / 86400, rem = t % 86400;
  int y, m, d;
  if (rem < 0) {
    rem += 86400;
    days--;
  }
  civil_from_days(days, &y, &m, &d);
  tm->sec = (int)(rem % 60);
  tm->min = (int)(rem / 60 % 60);
  tm->hour = (int)(rem / 3600);
  tm->mday = d;
  tm->mon = m - 1;
  tm->year = y - 1900;
  tm->wday = (int)((days % 7 + 11) % 7); /* 1970-01-01 = quinta */
  tm->yday = (int)(days - days_from_civil(y, 1, 1));
  tm->isdst = 0;
  return 0;
}
static WCDECL struct mstm* u_gmtime64(const int64_t* t) {
  struct ucrt_state* s = us();
  if (!t || !s) return 0;
  to_tm(*t, (struct mstm*)s->tm);
  return (struct mstm*)s->tm;
}
static WCDECL int u_gmtime64_s(struct mstm* tm, const int64_t* t) {
  if (!tm || !t) return U_EINVAL;
  to_tm(*t, tm);
  return 0;
}
static WCDECL int64_t u_mktime64(struct mstm* tm) {
  int64_t y, m, t;
  if (!tm) return -1;
  y = tm->year + 1900;
  m = tm->mon;
  y += m / 12;
  m %= 12;
  if (m < 0) {
    m += 12;
    y--;
  }
  t = days_from_civil(y, (unsigned)m + 1, 1) + tm->mday - 1;
  t = t * 86400 + (int64_t)tm->hour * 3600 + (int64_t)tm->min * 60 + tm->sec;
  to_tm(t, tm);
  return t;
}
/* localtime, mktime e ctime: a hora local do SET FUSO (k32.c); sem ele, a
 * mesma do gmtime e do _mkgmtime */
static int64_t u_tz_secs(void) { return (int64_t)wtz_offset_min() * 60; }
static WCDECL struct mstm* u_localtime64(const int64_t* t) {
  int64_t l;
  if (!t) return 0;
  l = *t + u_tz_secs();
  return u_gmtime64(&l);
}
static WCDECL int u_localtime64_s(struct mstm* tm, const int64_t* t) {
  int64_t l;
  if (!tm || !t) return U_EINVAL;
  l = *t + u_tz_secs();
  return u_gmtime64_s(tm, &l);
}
static WCDECL int64_t u_mktime64_local(struct mstm* tm) {
  if (!tm) return -1;
  return u_mktime64(tm) - u_tz_secs();
}
static WCDECL double u_difftime64(int64_t a, int64_t b) { return (double)(a - b); }
static const char* const wd_short[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
static const char* const wd_long[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
static const char* const mo_short[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                       "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
static const char* const mo_long[] = {"January", "February", "March",     "April",   "May",      "June",
                                      "July",    "August",   "September", "October", "November", "December"};
static WCDECL char* u_ctime64(const int64_t* t) {
  struct ucrt_state* s = us();
  struct mstm tm;
  if (!t || !s) return 0;
  to_tm(*t + u_tz_secs(), &tm);
  snprintf(s->ctime_buf, sizeof(s->ctime_buf), "%s %s %2d %02d:%02d:%02d %d\n", wd_short[tm.wday],
           mo_short[tm.mon], tm.mday, tm.hour, tm.min, tm.sec, tm.year + 1900);
  return s->ctime_buf;
}
static WCDECL void u_ftime64(int64_t* tb) {
  /* __timeb64: time(8), millitm(2), timezone(2), dstflag(2) */
  typedef int64_t(WCDECL * tfn)(int64_t*);
  CACHE(now, "_time64", tfn);
  if (!tb) return;
  tb[0] = now ? now(0) : 0;
  ((unsigned short*)(tb + 1))[0] = (unsigned short)(k_ms() % 1000);
  ((short*)(tb + 1))[1] = (short)-wtz_offset_min(); /* minutos a oeste do UTC */
  ((short*)(tb + 1))[2] = 0;
}
static WCDECL int u_ftime64_s(int64_t* tb) {
  u_ftime64(tb);
  return 0;
}

static size_t ftime_fmt(char* out, size_t max, const char* f, const struct mstm* tm) {
  size_t n = 0;
  char tmp[64];
  if (!max) return 0;
  for (; *f; f++) {
    const char* s = tmp;
    if (*f != '%') {
      tmp[0] = *f;
      tmp[1] = 0;
    } else {
      f++;
      if (*f == '#' || *f == 'E' || *f == 'O') f++;
      switch (*f) {
        case 'a': s = wd_short[tm->wday % 7]; break;
        case 'A': s = wd_long[tm->wday % 7]; break;
        case 'b': case 'h': s = mo_short[tm->mon % 12]; break;
        case 'B': s = mo_long[tm->mon % 12]; break;
        case 'c':
          snprintf(tmp, sizeof(tmp), "%02d/%02d/%02d %02d:%02d:%02d", tm->mon + 1, tm->mday, tm->year % 100,
                   tm->hour, tm->min, tm->sec);
          break;
        case 'C': snprintf(tmp, sizeof(tmp), "%02d", (tm->year + 1900) / 100); break;
        case 'd': snprintf(tmp, sizeof(tmp), "%02d", tm->mday); break;
        case 'D': snprintf(tmp, sizeof(tmp), "%02d/%02d/%02d", tm->mon + 1, tm->mday, tm->year % 100); break;
        case 'e': snprintf(tmp, sizeof(tmp), "%2d", tm->mday); break;
        case 'F': snprintf(tmp, sizeof(tmp), "%d-%02d-%02d", tm->year + 1900, tm->mon + 1, tm->mday); break;
        case 'g': case 'y': snprintf(tmp, sizeof(tmp), "%02d", (tm->year + 1900) % 100); break;
        case 'G': case 'Y': snprintf(tmp, sizeof(tmp), "%d", tm->year + 1900); break;
        case 'H': snprintf(tmp, sizeof(tmp), "%02d", tm->hour); break;
        case 'I': snprintf(tmp, sizeof(tmp), "%02d", tm->hour % 12 ? tm->hour % 12 : 12); break;
        case 'j': snprintf(tmp, sizeof(tmp), "%03d", tm->yday + 1); break;
        case 'm': snprintf(tmp, sizeof(tmp), "%02d", tm->mon + 1); break;
        case 'M': snprintf(tmp, sizeof(tmp), "%02d", tm->min); break;
        case 'n': s = "\n"; break;
        case 't': s = "\t"; break;
        case 'p': s = tm->hour < 12 ? "AM" : "PM"; break;
        case 'r':
          snprintf(tmp, sizeof(tmp), "%02d:%02d:%02d %s", tm->hour % 12 ? tm->hour % 12 : 12, tm->min, tm->sec,
                   tm->hour < 12 ? "AM" : "PM");
          break;
        case 'R': snprintf(tmp, sizeof(tmp), "%02d:%02d", tm->hour, tm->min); break;
        case 'S': snprintf(tmp, sizeof(tmp), "%02d", tm->sec); break;
        case 'T': case 'X': snprintf(tmp, sizeof(tmp), "%02d:%02d:%02d", tm->hour, tm->min, tm->sec); break;
        case 'u': snprintf(tmp, sizeof(tmp), "%d", tm->wday ? tm->wday : 7); break;
        case 'w': snprintf(tmp, sizeof(tmp), "%d", tm->wday); break;
        case 'U': snprintf(tmp, sizeof(tmp), "%02d", (tm->yday + 7 - tm->wday) / 7); break;
        case 'W': snprintf(tmp, sizeof(tmp), "%02d", (tm->yday + 7 - (tm->wday + 6) % 7) / 7); break;
        case 'V': snprintf(tmp, sizeof(tmp), "%02d", (tm->yday + 7 - (tm->wday + 6) % 7) / 7 + 1); break;
        case 'x': snprintf(tmp, sizeof(tmp), "%02d/%02d/%02d", tm->mon + 1, tm->mday, tm->year % 100); break;
        case 'z': s = "+0000"; break;
        case 'Z': s = "UTC"; break;
        case '%': s = "%"; break;
        default: tmp[0] = 0;
      }
    }
    while (*s) {
      if (n + 1 >= max) return 0;
      out[n++] = *s++;
    }
  }
  out[n] = 0;
  return n;
}
static WCDECL size_t u_strftime(char* out, size_t max, const char* f, const struct mstm* tm) {
  if (!out || !f || !tm) return 0;
  return ftime_fmt(out, max, f, tm);
}
static WCDECL size_t u_wcsftime(wchar16* out, size_t max, const wchar16* f, const struct mstm* tm) {
  char* a = to8(f);
  char* o;
  size_t n;
  int k;
  if (!a || !out || !max) return 0;
  o = (char*)k_malloc((unsigned)max * 4 + 4);
  if (!o) {
    k_free(a);
    return 0;
  }
  n = ftime_fmt(o, max * 4, a, tm);
  k_free(a);
  if (!n && max) {
    out[0] = 0;
    k_free(o);
    return 0;
  }
  k = wutf8_to_16(o, (int)n, out, (int)max - 1);
  out[k] = 0;
  k_free(o);
  return (size_t)k;
}

/* o que o <locale> do msvcp140.dll de verdade pede (time_get/time_put) */
static WCDECL size_t u_Strftime(char* out, size_t max, const char* f, const struct mstm* tm, void* names) {
  (void)names;
  return u_strftime(out, max, f, tm);
}
static WCDECL size_t u_Wcsftime(wchar16* out, size_t max, const wchar16* f, const struct mstm* tm, void* names) {
  (void)names;
  return u_wcsftime(out, max, f, tm);
}
/* ":Sun:Sunday:Mon:Monday..."; quem chama solta com o free do CRT */
static void name_list(char* o, const char* const* sh, const char* const* lg, int n) {
  int i;
  *o = 0;
  for (i = 0; i < n; i++) {
    strcat(o, ":");
    strcat(o, sh[i]);
    strcat(o, ":");
    strcat(o, lg[i]);
  }
}
static wchar16* name_list_w(const char* s) {
  wchar16 *w = to16(s), *d;
  if (!w) return 0;
  d = wdup_prog(w);
  k_free(w);
  return d;
}
static WCDECL char* u_Getdays(void) {
  char t[256];
  name_list(t, wd_short, wd_long, 7);
  return dup_prog(t);
}
static WCDECL char* u_Getmonths(void) {
  char t[256];
  name_list(t, mo_short, mo_long, 12);
  return dup_prog(t);
}
static WCDECL wchar16* u_W_Getdays(void) {
  char t[256];
  name_list(t, wd_short, wd_long, 7);
  return name_list_w(t);
}
static WCDECL wchar16* u_W_Getmonths(void) {
  char t[256];
  name_list(t, mo_short, mo_long, 12);
  return name_list_w(t);
}
/* a tabela so volta para o _Strftime/_Wcsftime, que nao olham */
static WCDECL void* u_Gettnames(void) {
  void* p = umalloc(1024);
  if (p) memset(p, 0, 1024);
  return p;
}
static WCDECL void* u_set_new_handler(void* h) {
  (void)h;
  return 0;
}

/* programas compilados com /J (char sem sinal): so muda o CHAR_MAX do lconv */
/* entra na lista do _initterm_e: precisa devolver 0, senao o DllMain recusa */
static WCDECL int u_initialize_lconv_for_unsigned_char(void) { return 0; }
static WCDECL int u_wmemcpy_s(wchar16* d, size_t dn, const wchar16* s2, size_t n) {
  if (!n) return 0;
  if (!d || !s2 || n > dn) {
    if (d && dn) memset(d, 0, dn * 2);
    return !d || !s2 ? 22 : 34; /* EINVAL, ERANGE */
  }
  memcpy(d, s2, n * 2);
  return 0;
}
static WCDECL long long u_wtoi64(const wchar16* s) { return u_wcstoll(s, 0, 10); }
static int u64tow(uint64_t v, int neg, wchar16* out, size_t n, int radix) {
  wchar16 t[72];
  size_t k = 0, i = 0;
  if (!out || !n) return 22;
  out[0] = 0;
  if (radix < 2 || radix > 36) return 22;
  do {
    unsigned g = (unsigned)(v % (unsigned)radix);
    t[k++] = (wchar16)(g < 10 ? '0' + g : 'a' + g - 10);
    v /= (unsigned)radix;
  } while (v);
  if (neg) t[k++] = '-';
  if (k + 1 > n) return 34;
  while (k) out[i++] = t[--k];
  out[i] = 0;
  return 0;
}
static WCDECL int u_ui64tow_s(uint64_t v, wchar16* out, size_t n, int radix) { return u64tow(v, 0, out, n, radix); }
static WCDECL int u_i64tow_s(int64_t v, wchar16* out, size_t n, int radix) {
  int neg = radix == 10 && v < 0;
  return u64tow(neg ? 0 - (uint64_t)v : (uint64_t)v, neg, out, n, radix);
}
static WCDECL double u_nan(const char* tag) {
  volatile double z = 0;
  (void)tag;
  return z / z;
}

/* ---------- console (conio) ---------- */
static WCDECL int u_getch(void) { return wcon_getc(); }
static WCDECL unsigned short u_getwch(void) { return (unsigned short)wcon_getc(); }
static WCDECL int u_putch(int c) {
  char ch = (char)c;
  wcon_write(&ch, 1);
  return c;
}
static WCDECL unsigned short u_putwch(unsigned short c) {
  char b[4];
  int n = wutf16_to_8(&c, 1, b, 4);
  wcon_write(b, (size_t)n);
  return c;
}
static WCDECL int u_ungetch(int c) { return c; }
static WCDECL int u_kbhit(void) { return 0; }
static WCDECL int u_vcprintf(uint64_t opt, const char* fmt, void* loc, msva ap) {
  int n = 0;
  char* s = format_a(fmt, ap, &n);
  (void)opt; (void)loc;
  if (!s) return -1;
  wcon_write(s, (size_t)n);
  k_free(s);
  return n;
}
static WCDECL int u_getmaxstdio(void) { return UFD_MAX; }
static WCDECL int u_setmaxstdio(int n) { return n <= UFD_MAX ? n : -1; }

#ifdef __i386__
/* ---------- setjmp / longjmp (x86 _JUMP_BUFFER do msvcrt, cdecl) ----------
 * Ebp 0, Ebx 4, Edi 8, Esi 12, Esp 16, Eip 20 (o resto, SEH, fica zerado). */
__asm__(
    ".text\n"
    ".globl ucrt_setjmp\n"
    "ucrt_setjmp:\n"
    "  mov 4(%esp), %ecx\n"
    "  mov %ebp, 0(%ecx)\n"
    "  mov %ebx, 4(%ecx)\n"
    "  mov %edi, 8(%ecx)\n"
    "  mov %esi, 12(%ecx)\n"
    "  lea 4(%esp), %eax\n"
    "  mov %eax, 16(%ecx)\n"
    "  mov (%esp), %eax\n"
    "  mov %eax, 20(%ecx)\n"
    "  movl $0, 24(%ecx)\n"
    "  movl $-1, 28(%ecx)\n"
    "  xor %eax, %eax\n"
    "  ret\n"
    ".globl ucrt_longjmp\n"
    "ucrt_longjmp:\n"
    "  mov 4(%esp), %ecx\n"
    "  mov 8(%esp), %eax\n"
    "  test %eax, %eax\n"
    "  jnz 1f\n"
    "  inc %eax\n"
    "1:\n"
    "  mov 0(%ecx), %ebp\n"
    "  mov 4(%ecx), %ebx\n"
    "  mov 8(%ecx), %edi\n"
    "  mov 12(%ecx), %esi\n"
    "  mov 16(%ecx), %esp\n"
    "  jmp *20(%ecx)\n");
#else
/* ---------- setjmp / longjmp (x64 _JUMP_BUFFER) ----------
 * Frame 0, Rbx 8, Rsp 16, Rbp 24, Rsi 32, Rdi 40, R12 48, R13 56, R14 64,
 * R15 72, Rip 80, MxCsr 88, FpCsr 92, Xmm6..15 96.. (16 cada). O longjmp nao
 * desenrola os handlers de excecao (o Frame fica so guardado). */
__asm__(
    ".text\n"
    ".globl ucrt_setjmp\n"
    "ucrt_setjmp:\n"
    "  mov %rdx, 0(%rcx)\n"
    "  mov %rbx, 8(%rcx)\n"
    "  lea 8(%rsp), %rax\n"
    "  mov %rax, 16(%rcx)\n"
    "  mov %rbp, 24(%rcx)\n"
    "  mov %rsi, 32(%rcx)\n"
    "  mov %rdi, 40(%rcx)\n"
    "  mov %r12, 48(%rcx)\n"
    "  mov %r13, 56(%rcx)\n"
    "  mov %r14, 64(%rcx)\n"
    "  mov %r15, 72(%rcx)\n"
    "  mov (%rsp), %rax\n"
    "  mov %rax, 80(%rcx)\n"
    "  stmxcsr 88(%rcx)\n"
    "  fnstcw 92(%rcx)\n"
    "  movdqu %xmm6, 96(%rcx)\n"
    "  movdqu %xmm7, 112(%rcx)\n"
    "  movdqu %xmm8, 128(%rcx)\n"
    "  movdqu %xmm9, 144(%rcx)\n"
    "  movdqu %xmm10, 160(%rcx)\n"
    "  movdqu %xmm11, 176(%rcx)\n"
    "  movdqu %xmm12, 192(%rcx)\n"
    "  movdqu %xmm13, 208(%rcx)\n"
    "  movdqu %xmm14, 224(%rcx)\n"
    "  movdqu %xmm15, 240(%rcx)\n"
    "  xor %eax, %eax\n"
    "  ret\n"
    ".globl ucrt_longjmp\n"
    "ucrt_longjmp:\n"
    "  mov %edx, %eax\n"
    "  test %eax, %eax\n"
    "  jnz 1f\n"
    "  inc %eax\n"
    "1:\n"
    "  mov 8(%rcx), %rbx\n"
    "  mov 24(%rcx), %rbp\n"
    "  mov 32(%rcx), %rsi\n"
    "  mov 40(%rcx), %rdi\n"
    "  mov 48(%rcx), %r12\n"
    "  mov 56(%rcx), %r13\n"
    "  mov 64(%rcx), %r14\n"
    "  mov 72(%rcx), %r15\n"
    "  ldmxcsr 88(%rcx)\n"
    "  fnclex\n"
    "  fldcw 92(%rcx)\n"
    "  movdqu 96(%rcx), %xmm6\n"
    "  movdqu 112(%rcx), %xmm7\n"
    "  movdqu 128(%rcx), %xmm8\n"
    "  movdqu 144(%rcx), %xmm9\n"
    "  movdqu 160(%rcx), %xmm10\n"
    "  movdqu 176(%rcx), %xmm11\n"
    "  movdqu 192(%rcx), %xmm12\n"
    "  movdqu 208(%rcx), %xmm13\n"
    "  movdqu 224(%rcx), %xmm14\n"
    "  movdqu 240(%rcx), %xmm15\n"
    "  mov 16(%rcx), %rsp\n"
    "  jmp *80(%rcx)\n");
#endif
int ucrt_setjmp(void* buf, void* frame);
void ucrt_longjmp(void* buf, int v);

#define S(n) {#n, (void*)u_##n}
#define N(name, fn) {name, (void*)fn}
/* ---------- variantes _l: o locale e sempre o "C" ----------
 * O libc++ do LLVM (llvmpipe do mesa-dist-win) cria locales com o
 * _create_locale e chama as _l. O _locale_t do Windows e um ponteiro para
 * {locinfo, mbcinfo}: os dois apontam para um bloco zerado, para quem olhar
 * dentro nao cair num NULL. */
static uint64_t loc_info[64];
static void* loc_c[2] = {loc_info, loc_info};
static WCDECL void* u_create_locale(int cat, const char* name) {
  (void)cat;
  (void)name;
  return loc_c;
}
static WCDECL void u_free_locale(void* l) { (void)l; }
static WCDECL int u_tolower_l(int c, void* l) {
  (void)l;
  return c >= 'A' && c <= 'Z' ? c + 32 : c;
}
static WCDECL int u_toupper_l(int c, void* l) {
  (void)l;
  return c >= 'a' && c <= 'z' ? c - 32 : c;
}
#define WL(n, r)                                                  \
  static WCDECL r u_##n##_l(unsigned short c, void* l) { \
    (void)l;                                                      \
    return u_##n(c);                                              \
  }
WL(towlower, unsigned short) WL(towupper, unsigned short) WL(iswalpha, int) WL(iswcntrl, int) WL(iswdigit, int)
WL(iswlower, int) WL(iswprint, int) WL(iswpunct, int) WL(iswspace, int) WL(iswupper, int) WL(iswxdigit, int)
#undef WL
static WCDECL int u_mbtowc_l(wchar16* pwc, const char* s, size_t n, void* l) {
  (void)l;
  return u_mbtowc(pwc, s, n);
}
static WCDECL int u_strcoll_l(const char* a, const char* b, void* l) {
  (void)l;
  return u_strcoll(a, b);
}
static WCDECL size_t u_strxfrm_l(char* d, const char* s, size_t n, void* l) {
  (void)l;
  return u_strxfrm(d, s, n);
}
static WCDECL int u_wcscoll_l(const wchar16* a, const wchar16* b, void* l) {
  (void)l;
  return u_wcscoll(a, b);
}
static WCDECL size_t u_wcsxfrm_l(wchar16* d, const wchar16* s, size_t n, void* l) {
  (void)l;
  return u_wcsxfrm(d, s, n);
}
static WCDECL size_t u_strftime_l(char* out, size_t max, const char* f, const struct mstm* tm, void* l) {
  (void)l;
  return u_strftime(out, max, f, tm);
}
static WCDECL double u_strtod_l(const char* s, char** e, void* l) {
  (void)l;
  return strtod(s, e);
}
static WCDECL int u_wcrtomb_s(size_t* ret, char* dst, size_t sz, wchar16 c, void* ps) {
  char b[8];
  size_t r = u_wcrtomb(b, c, ps);
  if (r == (size_t)-1) {
    if (ret) *ret = r;
    return 42; /* EILSEQ */
  }
  if (dst) {
    if (sz < r) return 34; /* ERANGE */
    memcpy(dst, b, r);
  }
  if (ret) *ret = r;
  return 0;
}
static WCDECL void u__Exit(int code) {
  typedef void(WCDECL * ex_fn)(int);
  ex_fn ex = W("_exit", ex_fn);
  if (ex) ex(code);
}
static WCDECL int u_heapwalk(void* e) {
  (void)e;
  return -5; /* _HEAPEND */
}

const struct wine_sym ucrt_syms[] = {
    /* stdio: arquivos (substituem os do crt.c) */
    S(fopen), N("_wfopen", u_wfopen), {"fopen_s", (void*)u_fopen_s}, {"_wfopen_s", (void*)u_wfopen_s}, N("_fdopen", u_fdopen),
    N("_wfdopen", u_wfdopen), S(fclose), N("_fcloseall", u_fcloseall), S(fwrite), S(fread), S(fputc),
    N("putc", u_fputc), N("putchar", u_putchar), N("_creat", u_creat), N("_mktemp", u_mktemp), N("_fputc_nolock", u_fputc), N("_putc_nolock", u_fputc), S(fputs), S(fflush),
    N("_fflush_nolock", u_fflush_nolock), S(fgetc), N("getc", u_fgetc), N("_filbuf", u_filbuf), N("_flsbuf", u_flsbuf), N("_getc_nolock", u_getc_nolock),
    N("_fgetc_nolock", u_getc_nolock), S(fgets), S(ungetc), N("_ungetc_nolock", u_ungetc), S(fseek), S(ftell),
    N("_fseeki64", u_fseeki64), N("_ftelli64", u_ftelli64), N("_fseek_nolock", u_fseek), N("_ftell_nolock", u_ftell),
    N("_fseeki64_nolock", u_fseeki64), N("_ftelli64_nolock", u_ftelli64), S(rewind), S(fgetpos), S(fsetpos),
    S(feof), S(ferror), S(clearerr), S(setvbuf), S(setbuf), S(freopen), N("_wfreopen", u_wfreopen), S(tmpfile),
    S(fgetwc), N("getwc", u_fgetwc), N("_fgetwc_nolock", u_fgetwc), S(fputwc), N("putwc", u_fputwc),
    N("_fputwc_nolock", u_fputwc), S(ungetwc), N("_lock_file", u_lock_file), N("_unlock_file", u_lock_file),
    N("_fileno", u_fileno), N("_fwrite_nolock", u_fwrite), N("_fread_nolock", u_fread),
    N("__stdio_common_vfprintf", u_vfprintf_common), N("__stdio_common_vfwprintf", u_vfwprintf_common),
    N("fprintf", u_fprintf), N("vfprintf", u_vfprintf), N("__stdio_common_vswprintf_s", u_vswprintf_s),
    N("__stdio_common_vsnwprintf_s", u_vsnwprintf_s), N("__stdio_common_vsscanf", u_vsscanf), N("sscanf", u_sscanf),
    /* fd */
    N("_open", u_open), N("_wopen", u_wopen), N("_sopen", u_sopen), N("_wsopen", u_wopen), N("_sopen_s", u_sopen_s), N("_wsopen_s", u_wsopen_s),
    N("_sopen_dispatch", u_sopen_dispatch), N("_wsopen_dispatch", u_wsopen_dispatch),N("_wcreat", u_wcreat),
    N("_close", u_close), N("_read", u_read), N("_write", u_write), N("_lseek", u_lseek), N("_lseeki64", u_lseeki64),
    N("_tell", u_telli64), N("_telli64", u_telli64), N("_dup", u_dup), N("_dup2", u_dup2), N("_commit", u_commit),
    N("_chsize", u_chsize), N("_chsize_s", u_chsize_s), N("_locking", u_locking), N("_isatty", u_isatty),
    N("_setmode", u_setmode), N("_pipe", u_pipe), N("_open_osfhandle", u_open_osfhandle),
    N("_get_osfhandle", u_get_osfhandle), N("_popen", u_popen), N("_wpopen", u_popen), N("_pclose", u_pclose),
    N("_getmaxstdio", u_getmaxstdio), N("_setmaxstdio", u_setmaxstdio),
    /* filesystem */
    N("_stat64", u_stat64), N("_wstat64", u_wstat64), N("_stat64i32", u_stat64i32), N("_wstat64i32", u_wstat64i32),
    N("_fstat64", u_fstat64), N("_fstat64i32", u_fstat64i32), N("_access", u_access), N("_waccess", u_waccess),
    N("_waccess_s", u_waccess_s), N("_chmod", u_chmod), N("_wchmod", u_wchmod), N("_mkdir", u_mkdir),
    N("_wmkdir", u_wmkdir), N("_rmdir", u_rmdir), N("_wrmdir", u_wrmdir), N("_unlink", u_unlink),
    N("_wunlink", u_wunlink), N("remove", u_unlink), N("_wremove", u_wunlink), N("rename", u_rename),
    N("_wrename", u_wrename), N("_chdir", u_chdir), N("_wchdir", u_wchdir), N("_getcwd", u_getcwd),
    N("_wgetcwd", u_wgetcwd), N("_getdrive", u_getdrive), N("_fullpath", u_fullpath), N("_wfullpath", u_wfullpath),
    N("_wsplitpath", u_wsplitpath), N("_umask", u_umask), N("_utime64", u_utime64), N("_wutime64", u_wutime64),
    N("_findfirst64", u_findfirst64), N("_findnext64", u_findnext64), N("_wfindfirst64", u_wfindfirst64),
    N("_wfindnext64", u_wfindnext64), N("_findclose", u_findclose),
    /* ambiente / processo / runtime */
    N("_wgetenv", u_wgetenv), N("_putenv", u_putenv), N("_wputenv", u_wputenv), N("_putenv_s", u_putenv_s),
    N("getenv_s", u_getenv_s), N("_wgetenv_s", u_wgetenv_s), N("_dupenv_s", u_dupenv_s), N("_wdupenv_s", u_wdupenv_s),
    N("_wputenv_s", u_wputenv_s), N("_wspawnv", u_wspawnv), N("_wspawnve", u_wspawnve), N("_wspawnvp", u_wspawnvp),
    N("_wspawnvpe", u_wspawnvpe), N("_spawnvp", u_spawnvp), N("_spawnv", u_spawnv), N("_spawnve", u_spawnve), N("_spawnvpe", u_spawnvpe),
    N("_execve", u_execve), N("_wexecv", u_wexecv), N("_wexecve", u_wexecve),
    N("_cwait", u_cwait), N("system", u_system), N("_wsystem", u_wsystem), N("_getpid", u_getpid),
    N("__sys_errlist", u_sys_errlist), N("__sys_nerr", u_sys_nerr), N("__doserrno", u_doserrno),
    N("__p__pgmptr", u_p_pgmptr), N("_get_errno", u_get_errno), N("_set_errno", u_set_errno),
    N("_set_abort_behavior", u_set_abort_behavior), N("strerror_s", u_strerror_s), N("perror", u_perror),
    N("_assert", u_assert), N("_wassert", u_wassert), N("raise", u_raise), N("abort", u_abort),
    N("_set_invalid_parameter_handler", u_set_iph), N("_get_invalid_parameter_handler", u_get_iph),
    N("_set_thread_local_invalid_parameter_handler", u_set_iph_thread),
    N("_get_thread_local_invalid_parameter_handler", u_get_iph_thread),
    /* heap / locale / multibyte */
    N("_aligned_malloc", u_aligned_malloc), N("_aligned_free", u_aligned_free),
    N("_aligned_realloc", u_aligned_realloc), N("_heapmin", u_heapmin), N("___lc_codepage_func", u_lc_codepage),
    N("___mb_cur_max_func", u_mb_cur_max), N("setlocale", u_setlocale), N("_wsetlocale", u_wsetlocale),
    N("_configthreadlocale", u_configthreadlocale), N("mbrtowc", u_mbrtowc),
    /* .NET 8 (apphost, hostfxr, coreclr, clrjit) */
    N("_lock_locales", u_lock_locales), N("_unlock_locales", u_lock_locales),
    N("___lc_locale_name_func", u_lc_locale_name), N("__pctype_func", u_pctype), N("_wfsopen", u_wfsopen),
    N("fputws", u_fputws), N("_flushall", u_flushall), N("_get_stream_buffer_pointers", u_get_stream_buffer_pointers),
    N("_wcserror_s", u_wcserror_s), N("_register_thread_local_exe_atexit_callback", u_register_tls_exe_atexit),
    N("strncat_s", u_strncat_s), N("wcsncat_s", u_wcsncat_s), N("__strncnt", u_strncnt), N("iswascii", u_iswascii),
    N("_itow_s", u_itow_s), N("_ltow_s", u_itow_s), N("_isnanf", u_isnanf), N("_copysignf", u_copysignf),
    N("ilogb", u_ilogb), N("ilogbf", u_ilogbf),
    N("mbrlen", u_mbrlen), N("mbtowc", u_mbtowc), N("mbstowcs", u_mbstowcs), N("mbsrtowcs", u_mbsrtowcs),
    N("wcrtomb", u_wcrtomb), N("wctomb", u_wctomb), N("wcstombs", u_wcstombs), N("wcsrtombs", u_wcsrtombs),
    N("btowc", u_btowc), N("wctob", u_wctob), N("_mbsinc", u_mbsinc), N("_mbsdec", u_mbsdec),
    N("_mbsrchr", u_mbsrchr),
    /* conversoes */
    N("wcstol", u_wcstol), N("wcstoul", u_wcstoul), N("wcstoll", u_wcstoll), N("wcstoull", u_wcstoull),
    N("_wcstoi64", u_wcstoll), N("_wcstoui64", u_wcstoull), N("wcstod", u_wcstod), N("_wtoi", u_wtoi),
    N("_wtol", u_wcstol), N("atol", u_atol), N("strtoumax", u_strtoumax), N("strtoimax", u_strtoumax),
    N("_ui64toa_s", u_ui64toa_s), N("qsort_s", u_qsort_s), N("_ultoa", u_ultoa), N("_set_error_mode", u_set_error_mode),
    /* cadeias */
    N("isalnum", u_isalnum), N("iscntrl", u_iscntrl), N("isgraph", u_isgraph), N("islower", u_islower),
    N("isupper", u_isupper), N("isprint", u_isprint), N("ispunct", u_ispunct), N("isxdigit", u_isxdigit),
    N("isblank", u_isblank), N("towlower", u_towlower), N("towupper", u_towupper), N("wctype", u_wctype),
    N("iswctype", u_iswctype), N("iswprint", u_iswprint), N("iswblank", u_iswblank), N("iswalpha", u_iswalpha),
    N("iswdigit", u_iswdigit), N("iswspace", u_iswspace), N("iswalnum", u_iswalnum), N("iswupper", u_iswupper),
    N("iswlower", u_iswlower), N("iswpunct", u_iswpunct), N("iswxdigit", u_iswxdigit), N("iswcntrl", u_iswcntrl),
    N("_stricmp", u_stricmp), N("_strnicmp", u_strnicmp), N("_wcsicmp", u_wcsicmp), N("_wcsnicmp", u_wcsnicmp),
    N("_wcsdup", u_wcsdup), N("strcoll", u_strcoll), N("strxfrm", u_strxfrm), N("wcscoll", u_wcscoll),
    N("wcsxfrm", u_wcsxfrm), N("strncat", u_strncat), N("strpbrk", u_strpbrk), N("strspn", u_strspn),
    N("strcspn", u_strcspn), N("strtok", u_strtok), N("strtok_s", u_strtok_s), N("strncpy_s", u_strncpy_s),
    N("strcpy_s", u_strcpy_s), N("strcat_s", u_strcat_s), N("wcsspn", u_wcsspn), N("wcscspn", u_wcscspn),
    N("wcspbrk", u_wcspbrk), N("wcstok", u_wcstok), N("wcstok_s", u_wcstok_s), N("wcsnlen", u_wcsnlen),
    N("wcsncpy", u_wcsncpy), N("wcsncpy_s", u_wcsncpy_s), N("wcscpy_s", u_wcscpy_s), N("wcscat_s", u_wcscat_s),
    N("wcsrchr", u_wcsrchr),
    /* matematica */
    S(acos), S(asin), S(atan), S(acosh), S(asinh), S(atanh), S(cbrt), S(cos), S(cosh), S(exp), S(exp2), S(expm1),
    S(log), S(log10), S(log1p), S(log2), S(nearbyint), S(round), S(sin), S(sinh), S(tan), S(tanh), S(trunc),
    S(acosf), S(asinf), S(atanf), S(acoshf), S(asinhf), S(atanhf), S(cbrtf), S(ceilf), S(cosf), S(coshf), S(expf),
    S(floorf), S(log10f), S(log1pf), S(log2f), S(logf), S(roundf), S(sinf), S(sinhf), S(sqrtf), S(tanf), S(tanhf),
    S(truncf), S(atan2), S(fmax), S(fmin), S(fmod), S(hypot), N("_hypot", u_hypot), S(remainder), S(copysign),
    N("_copysign", u_copysign), S(atan2f), S(fmodf), S(powf), S(fma), S(fmaf), S(lrint), S(lround), S(lroundf),
    S(llroundf), S(llround), S(llrint), S(modf), S(modff), S(ldexp), S(ldexpf), S(rint), S(rintf),
    N("_isnan", u_isnan), N("_finite", u_finite), N("_j0", u_j0), N("_j1", u_j1), N("_jn", u_jn), N("_y0", u_y0),
    N("_y1", u_y1), N("_yn", u_yn), S(erf), S(logb), S(exp2f),
    /* variantes _l (o libc++ do LLVM do Mesa pronto, mesa-dist-win) */
    N("_create_locale", u_create_locale), N("_free_locale", u_free_locale), N("_tolower_l", u_tolower_l),
    N("_toupper_l", u_toupper_l), N("_towlower_l", u_towlower_l), N("_towupper_l", u_towupper_l),
    N("_iswalpha_l", u_iswalpha_l), N("_iswcntrl_l", u_iswcntrl_l), N("_iswdigit_l", u_iswdigit_l),
    N("_iswlower_l", u_iswlower_l), N("_iswprint_l", u_iswprint_l), N("_iswpunct_l", u_iswpunct_l),
    N("_iswspace_l", u_iswspace_l), N("_iswupper_l", u_iswupper_l), N("_iswxdigit_l", u_iswxdigit_l),
    N("_mbtowc_l", u_mbtowc_l), N("_strcoll_l", u_strcoll_l), N("_strxfrm_l", u_strxfrm_l),
    N("_wcscoll_l", u_wcscoll_l), N("_wcsxfrm_l", u_wcsxfrm_l), N("_strftime_l", u_strftime_l),
    N("_strtod_l", u_strtod_l), N("wcrtomb_s", u_wcrtomb_s), N("_Exit", u__Exit), N("_heapwalk", u_heapwalk),
    /* utilidades */
    S(bsearch), S(div), S(ldiv), S(rand), S(srand), S(abs), S(labs), S(llabs),
    /* tempo */
    N("_gmtime64", u_gmtime64), N("_localtime64", u_localtime64), N("_gmtime64_s", u_gmtime64_s),
    N("_localtime64_s", u_localtime64_s), N("_mktime64", u_mktime64_local), N("_mkgmtime64", u_mktime64),
    N("_difftime64", u_difftime64), N("_ctime64", u_ctime64), N("_ftime64", u_ftime64),
    N("_ftime64_s", u_ftime64_s), S(strftime), S(wcsftime),
    N("__initialize_lconv_for_unsigned_char", u_initialize_lconv_for_unsigned_char), N("wmemcpy_s", u_wmemcpy_s),
    N("_wtoi64", u_wtoi64), N("_ui64tow_s", u_ui64tow_s), N("_i64tow_s", u_i64tow_s), N("nan", u_nan),
    N("_Strftime", u_Strftime), N("_Wcsftime", u_Wcsftime), N("_Getdays", u_Getdays), N("_Getmonths", u_Getmonths),
    N("_W_Getdays", u_W_Getdays), N("_W_Getmonths", u_W_Getmonths), N("_Gettnames", u_Gettnames),
    N("_W_Gettnames", u_Gettnames), N("_set_new_handler", u_set_new_handler), N("_fsopen", u_fsopen),
    /* conio */
    N("_getch", u_getch), N("_getche", u_getch), N("_getwch", u_getwch), N("_getwche", u_getwch),
    N("_putch", u_putch), N("_putwch", u_putwch), N("_ungetch", u_ungetch), N("_ungetwch", u_ungetch),
    N("_kbhit", u_kbhit), N("__conio_common_vcprintf", u_vcprintf),
    /* setjmp */
    N("__intrinsic_setjmp", ucrt_setjmp), N("__intrinsic_setjmpex", ucrt_setjmp), N("_setjmp", ucrt_setjmp),
    N("_setjmpex", ucrt_setjmp), N("setjmp", ucrt_setjmp), N("longjmp", ucrt_longjmp),
    {0, 0}};
