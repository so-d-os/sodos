/*
 * ntio.c - E/S assincrona direto pela ntdll (so x64).
 *
 * O Bun 1.4.6 (Claude Code 2.1.345) deixou a libuv e faz o laco de eventos
 * sobre a ntdll: NtReadFile/NtWriteFile/NtFsControlFile num pipe ligado a uma
 * porta de conclusao, NtSetIoCompletion para acordar o laco,
 * NtRemoveIoCompletionEx para esperar e NtCancelIoFileEx. Sem elas o processo
 * saia com 0xC0000139 na partida. Os soquetes vao por IOCTL_AFD_POLL (net.c).
 *
 * O resto do WINE.DLL faz E/S com OVERLAPPED. Na ntdll o pedido traz um
 * IO_STATUS_BLOCK (16 bytes, so status e bytes) e um contexto qualquer, que e
 * o que tem de sair da porta. Aqui cada pedido ganha um struct ntreq, que
 * comeca por um OVERLAPPED: pipe.c e fill.c trabalham com ele, e quando ele
 * sai da porta (gqcs_in, obj.c) o wnt_translate poe o resultado no
 * IO_STATUS_BLOCK e troca o ponteiro pelo contexto do programa.
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"

int wiocp_post(struct wobj* port, DWORD bytes, uintptr_t key, void* ov);

struct ntiosb {
  uintptr_t status, info;
};
int wafd_poll(HANDLE h, struct ntiosb* io, void* ctx, const void* in, DWORD nin, void* out, DWORD nout, long* st);
int wafd_cancel(HANDLE h, struct ntiosb* io);
struct ntreq {
  uintptr_t internal, internal_high; /* daqui ate event: um OVERLAPPED */
  DWORD off, off_high;
  HANDLE event;
  struct ntreq* next;
  struct ntiosb* io;
  void* ctx;
  HANDLE h;
  struct wproc* owner;
  uint32_t kpid;
};
/* de todos os processos desta copia (memoria sem dono: o outro lado de um
 * pipe pode concluir o pedido depois que o processo saiu) */
static struct ntreq* volatile reqs;

#define NT_OK 0
#define NT_PENDING ((long)0x103)
#define NT_MORE ((long)0x80000005u)      /* BUFFER_OVERFLOW */
#define NT_BAD_HANDLE ((long)0xC0000008u)
#define NT_BAD_PARAM ((long)0xC000000Du)
#define NT_NO_MEMORY ((long)0xC0000017u)
#define NT_NOT_FOUND ((long)0xC0000225u)

/* erro do Win32 de uma operacao de pipe -> NTSTATUS */
static long pipe_status(DWORD e, int reading) {
  switch (e) {
    case 0: return NT_OK;
    case 6: return NT_BAD_HANDLE;
    case 8: return NT_NO_MEMORY;
    case 109: return (long)0xC000014Bu;                            /* PIPE_BROKEN */
    case 232: return reading ? (long)0xC00000D9u : (long)0xC00000B1u; /* PIPE_EMPTY / PIPE_CLOSING */
    case 233: return (long)0xC00000B0u;                            /* PIPE_DISCONNECTED */
    case 234: return NT_MORE;
    case 535: return (long)0xC00000B2u;                            /* PIPE_CONNECTED */
    case 536: return (long)0xC00000B3u;                            /* PIPE_LISTENING */
    case 995: return (long)0xC0000120u;                            /* CANCELLED */
    case 997: return NT_PENDING;
  }
  return (long)0xC0000022u; /* ACCESS_DENIED */
}

static struct ntreq* req_new(HANDLE h, HANDLE ev, void* ctx, struct ntiosb* io) {
  struct ntreq* r = (struct ntreq*)k_malloc_shared((uint32_t)sizeof(*r));
  if (!r) return 0;
  memset(r, 0, sizeof(*r));
  r->internal = 0x103;
  r->event = ev;
  r->io = io;
  r->ctx = ctx;
  r->h = h;
  r->owner = wp();
  r->kpid = wp()->kpid;
  if (ev) {
    typedef BOOL(WINAPI * re_fn)(HANDLE);
    re_fn re = (re_fn)builtin_lookup("ResetEvent");
    if (re) re(ev);
  }
  if (io) {
    io->status = 0x103;
    io->info = 0;
  }
  wlock();
  r->next = reqs;
  reqs = r;
  wunlock();
  return r;
}
/* tira da lista (com a trava global): 1 se estava la */
static int req_unlink(struct ntreq* r) {
  struct ntreq** pp;
  for (pp = (struct ntreq**)&reqs; *pp; pp = &(*pp)->next)
    if (*pp == r) {
      *pp = r->next;
      return 1;
    }
  return 0;
}
static void req_drop(struct ntreq* r) {
  int mine;
  wlock();
  mine = req_unlink(r);
  wunlock();
  if (mine) k_free_shared(r);
}

/* gqcs_in (obj.c): as entradas que sairam da porta. layout do OVERLAPPED_ENTRY */
struct ov_ent {
  uintptr_t key;
  void* ov;
  uintptr_t internal;
  DWORD bytes;
};
void wnt_translate(void* entries, DWORD n) {
  struct ov_ent* e = (struct ov_ent*)entries;
  DWORD i;
  if (!reqs) return;
  for (i = 0; i < n; i++) {
    struct ntreq* r;
    wlock();
    for (r = reqs; r; r = r->next)
      if ((void*)r == e[i].ov) break;
    if (r) req_unlink(r);
    wunlock();
    if (!r) continue;
    if (r->io) {
      r->io->info = r->internal_high;
      r->io->status = r->internal;
    }
    e[i].ov = r->ctx;
    e[i].internal = r->internal;
    e[i].bytes = (DWORD)r->internal_high;
    k_free_shared(r);
  }
}
/* util.c (wine_pid_gone): o processo acabou e as threads dele ja pararam */
void wnt_pid_gone(uint32_t kpid) {
  struct ntreq **pp, *r;
  int locked;
  if (!kpid || !reqs) return;
  locked = wlock_try_ms(200);
  if (!locked) return;
  for (pp = (struct ntreq**)&reqs; (r = *pp) != 0;) {
    if (r->kpid != kpid) {
      pp = &r->next;
      continue;
    }
    *pp = r->next;
    k_free_shared(r);
  }
  wunlock();
}

/* NtReadFile/NtWriteFile (fill.c): 1 = atendido aqui (pipe com porta e
 * contexto), com o status em *st; 0 = o caminho sincrono de sempre. */
int wnt_pipe_rw(int wr, HANDLE h, HANDLE ev, void* ctx, struct ntiosb* io, void* buf, DWORD len, long* st) {
  struct wobj* o = wh_get(h, OBJ_PIPE);
  struct ntreq* r;
  DWORD got = 0, err;
  int ok;
  if (!o || !o->p1 || !ctx || !io) return 0;
  r = req_new(h, ev, ctx, io);
  if (!r) {
    *st = NT_NO_MEMORY;
    return 1;
  }
  ok = wr ? wpipe_write(o, buf, len, &got, r) : wpipe_read(o, buf, len, &got, r);
  err = ok ? 0 : wget_lasterr();
  *st = pipe_status(err, !wr);
  if (err == 997) return 1; /* pendente: o resultado sai pela porta */
  if (ok || err == 234) {
    /* concluido na hora. Sem FILE_SKIP_COMPLETION_PORT_ON_SUCCESS o pedido ja
     * esta na porta, e quem o tirar de la preenche o IO_STATUS_BLOCK */
    if (!o->skip_ok) return 1;
    io->info = got;
    io->status = (uintptr_t)(uint32_t)*st;
    req_drop(r);
    return 1;
  }
  io->info = 0;
  io->status = (uintptr_t)(uint32_t)*st;
  req_drop(r);
  return 1;
}

/* FSCTL_PIPE_LISTEN (ConnectNamedPipe) num pipe com porta */
int wnt_pipe_listen(HANDLE h, HANDLE ev, void* ctx, struct ntiosb* io, long* st) {
  typedef BOOL(WINAPI * cn_fn)(HANDLE, void*);
  cn_fn cn = (cn_fn)builtin_lookup("ConnectNamedPipe");
  struct wobj* o = wh_get(h, OBJ_PIPE);
  struct ntreq* r;
  DWORD err;
  if (!o || !cn) return 0;
  if (!o->p1 || !ctx || !io) {
    *st = cn(h, 0) ? NT_OK : pipe_status(wget_lasterr(), 1);
    if (io) {
      io->info = 0;
      io->status = (uintptr_t)(uint32_t)*st;
    }
    return 1;
  }
  r = req_new(h, ev, ctx, io);
  if (!r) {
    *st = NT_NO_MEMORY;
    return 1;
  }
  err = cn(h, r) ? 0 : wget_lasterr();
  *st = pipe_status(err, 1);
  if (err == 997) return 1;
  io->info = 0;
  io->status = (uintptr_t)(uint32_t)*st;
  req_drop(r);
  return 1;
}

/* ---------- portas e cancelamento ---------- */
static WINAPI long NtSetIoCompletion(HANDLE port, uintptr_t key, void* ctx, long status, uintptr_t info) {
  struct wobj* o = wh_get(port, OBJ_IOCP);
  (void)status; /* a fila so guarda os bytes: quem acorda o laco manda 0 */
  if (!o) return NT_BAD_HANDLE;
  return wiocp_post(o, (DWORD)info, key, ctx) ? NT_OK : NT_NO_MEMORY;
}
static WINAPI long NtCancelIoFileEx(HANDLE h, struct ntiosb* io, struct ntiosb* out) {
  typedef BOOL(WINAPI * cx_fn)(HANDLE, void*);
  cx_fn cx = (cx_fn)builtin_lookup("CancelIoEx");
  struct wproc* me = wp();
  struct ntreq *r, *list[16];
  int n = 0, i, hit = 0;
  if (!wh_get(h, 0)) return NT_BAD_HANDLE;
  wlock();
  for (r = reqs; r && n < 16; r = r->next)
    if (r->owner == me && r->h == h && (!io || r->io == io)) list[n++] = r;
  wunlock();
  for (i = 0; i < n; i++)
    if (cx && cx(h, list[i])) hit++; /* a conclusao cancelada sai pela porta */
  hit += wafd_cancel(h, io);
  if (out) {
    out->status = 0;
    out->info = 0;
  }
  return hit ? NT_OK : NT_NOT_FOUND;
}
static WINAPI long NtNotifyChangeDirectoryFile(HANDLE h, HANDLE ev, void* apc, void* ctx, struct ntiosb* io, void* buf,
                                               DWORD len, DWORD filter, uint8_t tree) {
  typedef BOOL(WINAPI * rd_fn)(HANDLE, void*, DWORD, BOOL, DWORD, DWORD*, void*, void*);
  rd_fn rd = (rd_fn)builtin_lookup("ReadDirectoryChangesW");
  struct ntreq* r;
  (void)apc;
  if (!rd || !io) return NT_BAD_PARAM;
  r = req_new(h, ev, ctx, io);
  if (!r) return NT_NO_MEMORY;
  if (rd(h, buf, len, tree != 0, filter, 0, r, 0)) return NT_PENDING;
  {
    long st = wget_lasterr() == 6 ? NT_BAD_HANDLE : NT_BAD_PARAM;
    io->status = (uintptr_t)(uint32_t)st;
    req_drop(r);
    return st;
  }
}

/* ---------- soquetes: IOCTL_AFD_POLL (net.c) ---------- */
static WINAPI long NtDeviceIoControlFile(HANDLE h, HANDLE ev, void* apc, void* ctx, struct ntiosb* io, DWORD code,
                                         void* in, DWORD nin, void* out, DWORD nout) {
  long st = 0;
  (void)ev; (void)apc;
  if (code == 0x00012024u && wafd_poll(h, io, ctx, in, nin, out, nout, &st)) return st;
  {
    static int n_;
    if (wine_debug >= 2 && n_ < 12) {
      n_++;
      wlogx("NtDeviceIoControlFile (nao suportado), codigo ", code);
      wlogx("  handle ", (uint64_t)(uintptr_t)h);
    }
  }
  return (long)0xC00000BBu; /* STATUS_NOT_SUPPORTED */
}

/* ---------- objetos, nomes e caracteres ---------- */
static WINAPI long NtCompareObjects(HANDLE a, HANDLE b) {
  struct wobj *x, *y;
  if (a == b) return NT_OK;
  x = wh_get(a, 0);
  y = wh_get(b, 0);
  if (x && x == y) return NT_OK;
  return (long)0xC00001ACu; /* STATUS_NOT_SAME_OBJECT */
}
static WINAPI wchar16 RtlUpcaseUnicodeChar(wchar16 c) {
  if (c >= 'a' && c <= 'z') return (wchar16)(c - 32);
  if (c < 0x80) return c;
  if (c >= 0xE0 && c <= 0xFE && c != 0xF7) return (wchar16)(c - 32); /* Latin-1 */
  if (c == 0xFF) return 0x178;
  if (c >= 0x100 && c <= 0x17E && c != 0x131 && c != 0x138 && c != 0x149) { /* Latin estendido-A: pares */
    int odd = (c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E);
    if (c == 0x130 || c == 0x178) return c;
    return (wchar16)(odd ? ((c & 1) ? c : c - 1) : ((c & 1) ? c - 1 : c));
  }
  if (c >= 0x3B1 && c <= 0x3CB && c != 0x3C2) return (wchar16)(c - 32); /* grego */
  if (c >= 0x430 && c <= 0x44F) return (wchar16)(c - 32);               /* cirilico */
  if (c >= 0x450 && c <= 0x45F) return (wchar16)(c - 80);
  return c;
}

struct ustr16 {
  uint16_t len, max;
  wchar16* buf;
};
struct relname {
  struct ustr16 name;
  HANDLE dir;
  void* ref;
};
static int is_sep(wchar16 c) { return c == '\\' || c == '/'; }
/* "C:\x" -> "\??\C:\x". O nome sempre sai absoluto (RELATIVE_NAME vazio), como
 * no Windows quando a pasta atual nao serve; RtlFreeUnicodeString solta. */
static WINAPI long RtlDosPathNameToRelativeNtPathName_U_WithStatus(const wchar16* dos, struct ustr16* nt,
                                                                   wchar16** part, struct relname* rel) {
  typedef DWORD(WINAPI * gf_fn)(const wchar16*, DWORD, wchar16*, wchar16**);
  gf_fn gf = (gf_fn)builtin_lookup("GetFullPathNameW");
  static const char p0[] = "\\??\\", pu[] = "\\??\\UNC\\";
  const char* pre = p0;
  const wchar16* src = dos;
  wchar16 *full = 0, *b;
  size_t n, k, i;
  if (part) *part = 0;
  if (rel) memset(rel, 0, sizeof(*rel));
  if (!dos || !dos[0] || !nt) return (long)0xC0000033u; /* OBJECT_NAME_INVALID */
  if (is_sep(dos[0]) && is_sep(dos[1])) {
    if ((dos[2] == '.' || dos[2] == '?') && is_sep(dos[3])) src = dos + 4; /* \\.\x e \\?\x */
    else {
      src = dos + 2;
      pre = pu;
    }
  } else if (!((dos[0] | 32) == 'n' && (dos[1] | 32) == 'u' && (dos[2] | 32) == 'l' && !dos[3])) {
    DWORD need;
    if (!gf) return (long)0xC0000002u;
    need = gf(dos, 0, 0, 0);
    if (!need) return (long)0xC000003Bu; /* OBJECT_PATH_SYNTAX_BAD */
    full = (wchar16*)wheap_alloc((need + 2) * 2);
    if (!full) return NT_NO_MEMORY;
    need = gf(dos, need + 1, full, 0);
    if (!need) {
      wheap_free(full);
      return (long)0xC000003Bu;
    }
    src = full;
  }
  n = wstrlen16(src);
  k = strlen(pre);
  if (n + k > 32766) {
    if (full) wheap_free(full);
    return (long)0xC0000106u; /* NAME_TOO_LONG */
  }
  b = (wchar16*)wheap_alloc((n + k + 1) * 2);
  if (!b) {
    if (full) wheap_free(full);
    return NT_NO_MEMORY;
  }
  for (i = 0; i < k; i++) b[i] = (wchar16)pre[i];
  for (i = 0; i <= n; i++) b[k + i] = src[i] == '/' ? (wchar16)'\\' : src[i];
  if (full) wheap_free(full);
  nt->buf = b;
  nt->len = (uint16_t)((n + k) * 2);
  nt->max = (uint16_t)(nt->len + 2);
  if (part)
    for (i = 0; i < n + k; i++)
      if (b[i] == '\\') *part = b[i + 1] ? &b[i + 1] : 0;
  return NT_OK;
}
static WINAPI long RtlDosPathNameToNtPathName_U_WithStatus(const wchar16* dos, struct ustr16* nt, wchar16** part,
                                                           struct relname* rel) {
  return RtlDosPathNameToRelativeNtPathName_U_WithStatus(dos, nt, part, rel);
}
static WINAPI uint8_t RtlDosPathNameToNtPathName_U(const wchar16* dos, struct ustr16* nt, wchar16** part,
                                                   struct relname* rel) {
  return RtlDosPathNameToRelativeNtPathName_U_WithStatus(dos, nt, part, rel) == NT_OK;
}
static WINAPI uint8_t RtlDosPathNameToRelativeNtPathName_U(const wchar16* dos, struct ustr16* nt, wchar16** part,
                                                           struct relname* rel) {
  return RtlDosPathNameToRelativeNtPathName_U_WithStatus(dos, nt, part, rel) == NT_OK;
}
static WINAPI void RtlReleaseRelativeName(struct relname* rel) {
  if (rel) rel->dir = 0;
}

/* ---------- estado de um arquivo pelo nome (stat sem abrir, Windows 11) ---------- */
static WINAPI long NtQueryInformationByName(const void* oa, struct ntiosb* io, void* buf, DWORD len, int cls) {
  typedef long(WINAPI * of_fn)(HANDLE*, DWORD, const void*, struct ntiosb*, DWORD, DWORD);
  typedef long(WINAPI * qi_fn)(HANDLE, struct ntiosb*, void*, DWORD, int);
  of_fn of = (of_fn)builtin_lookup("NtOpenFile");
  qi_fn qi = (qi_fn)builtin_lookup("NtQueryInformationFile");
  struct ntiosb tmp;
  HANDLE h = 0;
  long st;
  if (cls != 68 && cls != 77) return (long)0xC0000003u; /* INVALID_INFO_CLASS */
  if (!of || !qi || !oa || !buf) return NT_BAD_PARAM;
  st = of(&h, 0x80 /* FILE_READ_ATTRIBUTES */, oa, &tmp, 7, 0x200000 /* FILE_OPEN_REPARSE_POINT */);
  if ((uint32_t)st) return st;
  st = qi(h, io ? io : &tmp, buf, len, cls);
  wh_close(h);
  return st;
}

/* ---------- kernel32 ---------- */
static WINAPI BOOL GetAppContainerNamedObjectPath(HANDLE tok, void* sid, DWORD len, wchar16* path, DWORD* ret) {
  (void)tok; (void)sid;
  if (path && len) path[0] = 0;
  if (ret) *ret = 0;
  wset_lasterr(ERROR_INVALID_PARAMETER); /* o processo nao esta num AppContainer */
  return 0;
}
/* CONSOLE_SCREEN_BUFFER_INFOEX: cbSize, os 22 bytes da versao simples a partir
 * do 4, PopupAttributes em 26, FullscreenSupported em 28 e as 16 cores em 32 */
static WINAPI BOOL GetConsoleScreenBufferInfoEx(HANDLE h, uint8_t* o) {
  typedef BOOL(WINAPI * gi_fn)(HANDLE, void*);
  static const DWORD pal[16] = {0x000000, 0x800000, 0x008000, 0x808000, 0x000080, 0x800080, 0x008080, 0xC0C0C0,
                                0x808080, 0xFF0000, 0x00FF00, 0xFFFF00, 0x0000FF, 0xFF00FF, 0x00FFFF, 0xFFFFFF};
  gi_fn gi = (gi_fn)builtin_lookup("GetConsoleScreenBufferInfo");
  uint8_t t[32];
  if (!o || *(DWORD*)o < 96) {
    wset_lasterr(ERROR_INVALID_PARAMETER);
    return 0;
  }
  memset(t, 0, sizeof(t));
  if (!gi || !gi(h, t)) return 0;
  memset(o + 4, 0, 92);
  memcpy(o + 4, t, 22);
  *(uint16_t*)(o + 26) = 0xF5;
  memcpy(o + 32, pal, sizeof(pal));
  return 1;
}
static WINAPI BOOL ReadConsoleOutputW(HANDLE h, void* cells, DWORD size, DWORD at, void* rect) {
  (void)h; (void)cells; (void)size; (void)at; (void)rect;
  wset_lasterr(ERROR_NOT_SUPPORTED); /* a tela do Command nao e lida de volta */
  return 0;
}

#define S(n) {#n, (void*)n}
const struct wine_sym ntio_syms[] = {
    S(NtSetIoCompletion), {"ZwSetIoCompletion", (void*)NtSetIoCompletion}, S(NtCancelIoFileEx),
    {"ZwCancelIoFileEx", (void*)NtCancelIoFileEx}, S(NtNotifyChangeDirectoryFile),
    {"ZwNotifyChangeDirectoryFile", (void*)NtNotifyChangeDirectoryFile}, S(NtDeviceIoControlFile),
    {"ZwDeviceIoControlFile", (void*)NtDeviceIoControlFile}, S(NtCompareObjects), S(RtlUpcaseUnicodeChar),
    S(RtlDosPathNameToRelativeNtPathName_U_WithStatus), S(RtlDosPathNameToNtPathName_U_WithStatus),
    S(RtlDosPathNameToNtPathName_U), S(RtlDosPathNameToRelativeNtPathName_U), S(RtlReleaseRelativeName),
    S(NtQueryInformationByName), S(GetAppContainerNamedObjectPath), S(GetConsoleScreenBufferInfoEx),
    S(ReadConsoleOutputW), {0, 0}};
