/*
 * winapp.c - O que o Windows App SDK (Microsoft.WindowsAppRuntime.dll,
 * WinUI 3) pede ao kernel32, shlwapi, advapi32, ole32 e combase e o WINE.DLL
 * ainda nao tinha. Cliente: o WhatsApp Desktop.
 *
 *   - threadpool: trabalho (CreateThreadpoolWork...) e espera
 *     (CreateThreadpoolWait...), cada envio numa thread propria; pools e
 *     grupos de limpeza so de fachada
 *   - pacote (AppModel): o processo roda "sem pacote" (15700)
 *   - erro restrito do WinRT, CoRegisterClassObject, PathIsFileSpecW...
 *   - api-ms-win-crt-private: as _o_X que a ucrt nao tem com o nome X
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"
#include "winrt.h"

#define S_OK_ 0
#define S_FALSE_ 1
#define E_NOTIMPL_ ((long)0x80004001)
#define E_INVALIDARG_ ((long)0x80070057)
#define APPMODEL_ERROR_NO_PACKAGE 15700
#define ERROR_INSUFFICIENT_BUFFER_ 122
#define ERROR_INVALID_PARAMETER_ 87
#define ERROR_NOT_FOUND_ 1168

#define API(var, name, type)                          \
  static __typeof__(type) var;                        \
  if (!var) var = (type)builtin_lookup(name)

static HANDLE new_thread(void* fn, void* arg) {
  API(f, "CreateThread", HANDLE(WINAPI*)(void*, size_t, void*, void*, DWORD, DWORD*));
  return f ? f(0, 0, fn, arg, 0, 0) : 0;
}
static BOOL close_handle(HANDLE h) {
  API(f, "CloseHandle", BOOL(WINAPI*)(HANDLE));
  return f ? f(h) : 0;
}
static DWORD wait_one(HANDLE h, DWORD ms) {
  API(f, "WaitForSingleObject", DWORD(WINAPI*)(HANDLE, DWORD));
  return f ? f(h, ms) : 0xFFFFFFFFu;
}
static void sleep_ms(DWORD ms) {
  API(f, "Sleep", void(WINAPI*)(DWORD));
  if (f) f(ms);
}

/* ---------- threadpool: trabalho ---------- */
typedef void(WINAPI* tp_work_cb)(void* inst, void* ctx, void* work);
typedef void(WINAPI* tp_simple_cb)(void* inst, void* ctx);
struct tpwork {
  tp_work_cb cb;
  void* ctx;
  volatile int running; /* envios ainda na rua */
  volatile int closing;
  uint64_t inst;
};
struct tprun {
  struct tpwork* w;
  tp_simple_cb simple;
  void* ctx;
  uint64_t inst;
};

static WINAPI DWORD tpwork_thread(void* arg) {
  struct tprun* r = (struct tprun*)arg;
  if (r->w) {
    struct tpwork* w = r->w;
    w->cb(&w->inst, w->ctx, w);
    if (__sync_sub_and_fetch(&w->running, 1) == 0 && w->closing) k_free(w);
  } else {
    r->simple(&r->inst, r->ctx);
  }
  k_free(r);
  return 0;
}
static WINAPI void* CreateThreadpoolWork(void* cb, void* ctx, void* env) {
  struct tpwork* w;
  (void)env;
  if (!cb) return 0;
  w = (struct tpwork*)wzalloc(sizeof(*w));
  if (!w) return 0;
  w->cb = (tp_work_cb)cb;
  w->ctx = ctx;
  return w;
}
static WINAPI void SubmitThreadpoolWork(void* work) {
  struct tpwork* w = (struct tpwork*)work;
  struct tprun* r;
  HANDLE h;
  if (!w || w->closing) return;
  r = (struct tprun*)wzalloc(sizeof(*r));
  if (!r) return;
  r->w = w;
  __sync_add_and_fetch(&w->running, 1);
  h = new_thread((void*)tpwork_thread, r);
  if (!h) {
    __sync_sub_and_fetch(&w->running, 1);
    k_free(r);
    return;
  }
  close_handle(h);
}
static WINAPI void WaitForThreadpoolWorkCallbacks(void* work, BOOL cancel) {
  struct tpwork* w = (struct tpwork*)work;
  int i;
  (void)cancel;
  for (i = 0; w && w->running > 0 && i < 30000; i++) sleep_ms(1);
}
static WINAPI void CloseThreadpoolWork(void* work) {
  struct tpwork* w = (struct tpwork*)work;
  if (!w) return;
  w->closing = 1;
  if (w->running == 0) k_free(w); /* senao a ultima thread solta */
}
static WINAPI BOOL TrySubmitThreadpoolCallback(void* cb, void* ctx, void* env) {
  struct tprun* r;
  HANDLE h;
  (void)env;
  if (!cb) return 0;
  r = (struct tprun*)wzalloc(sizeof(*r));
  if (!r) return 0;
  r->simple = (tp_simple_cb)cb;
  r->ctx = ctx;
  h = new_thread((void*)tpwork_thread, r);
  if (!h) {
    k_free(r);
    return 0;
  }
  close_handle(h);
  return 1;
}

/* ---------- threadpool: espera por um handle ---------- */
typedef void(WINAPI* tp_wait_cb)(void* inst, void* ctx, void* wait, DWORD result);
struct tpwait {
  tp_wait_cb cb;
  void* ctx;
  volatile HANDLE h;      /* o objeto esperado (0 = desarmada) */
  volatile DWORD ms;
  volatile int gen;       /* muda a cada SetThreadpoolWait: a thread velha desiste */
  volatile int running;
  volatile int closing;
  uint64_t inst;
};
struct tpwait_run {
  struct tpwait* w;
  HANDLE h;
  DWORD ms;
  int gen;
};
static WINAPI DWORD tpwait_thread(void* arg) {
  struct tpwait_run* r = (struct tpwait_run*)arg;
  struct tpwait* w = r->w;
  /* em fatias, para notar o cancelamento */
  DWORD left = r->ms, res = 258u; /* WAIT_TIMEOUT */
  for (;;) {
    DWORD slice = left == 0xFFFFFFFFu || left > 50u ? 50u : left;
    if (w->gen != r->gen || w->closing) {
      res = 0xFFFFFFFFu;
      break;
    }
    res = wait_one(r->h, slice);
    if (res != 258u) break;
    if (left != 0xFFFFFFFFu) {
      left -= slice;
      if (!left) break;
    }
  }
  if (res != 0xFFFFFFFFu && w->gen == r->gen && !w->closing) {
    w->h = 0; /* dispara uma vez, como no Windows */
    w->cb(&w->inst, w->ctx, w, res);
  }
  if (__sync_sub_and_fetch(&w->running, 1) == 0 && w->closing) k_free(w);
  k_free(r);
  return 0;
}
static WINAPI void* CreateThreadpoolWait(void* cb, void* ctx, void* env) {
  struct tpwait* w;
  (void)env;
  if (!cb) return 0;
  w = (struct tpwait*)wzalloc(sizeof(*w));
  if (!w) return 0;
  w->cb = (tp_wait_cb)cb;
  w->ctx = ctx;
  return w;
}
/* timeout: nulo = infinito; negativo = relativo (100 ns); positivo = FILETIME */
static WINAPI void SetThreadpoolWait(void* wait, HANDLE h, const int64_t* timeout) {
  struct tpwait* w = (struct tpwait*)wait;
  struct tpwait_run* r;
  HANDLE th;
  DWORD ms = 0xFFFFFFFFu;
  if (!w || w->closing) return;
  __sync_add_and_fetch(&w->gen, 1);
  w->h = h;
  if (!h) return;
  if (timeout) {
    uint64_t wfiletime_now(void);
    int64_t t = *timeout < 0 ? -*timeout / 10000 : *timeout == 0 ? 0 : (*timeout - (int64_t)wfiletime_now()) / 10000;
    ms = t < 0 ? 0 : t > 0x7FFFFFFF ? 0x7FFFFFFFu : (DWORD)t;
  }
  r = (struct tpwait_run*)wzalloc(sizeof(*r));
  if (!r) return;
  r->w = w;
  r->h = h;
  r->ms = ms;
  r->gen = w->gen;
  __sync_add_and_fetch(&w->running, 1);
  th = new_thread((void*)tpwait_thread, r);
  if (!th) {
    __sync_sub_and_fetch(&w->running, 1);
    k_free(r);
    return;
  }
  close_handle(th);
}
static WINAPI BOOL SetThreadpoolWaitEx(void* wait, HANDLE h, const int64_t* timeout, void* reserved) {
  struct tpwait* w = (struct tpwait*)wait;
  BOOL was = w && w->h != 0;
  (void)reserved;
  SetThreadpoolWait(wait, h, timeout);
  return was;
}
static WINAPI void WaitForThreadpoolWaitCallbacks(void* wait, BOOL cancel) {
  struct tpwait* w = (struct tpwait*)wait;
  int i;
  if (!w) return;
  if (cancel) {
    __sync_add_and_fetch(&w->gen, 1);
    w->h = 0;
  }
  for (i = 0; w->running > 0 && i < 30000; i++) sleep_ms(1);
}
static WINAPI void CloseThreadpoolWait(void* wait) {
  struct tpwait* w = (struct tpwait*)wait;
  if (!w) return;
  __sync_add_and_fetch(&w->gen, 1);
  w->closing = 1;
  if (w->running == 0) k_free(w);
}

/* ---------- pools e grupos de limpeza: so de fachada ---------- */
static WINAPI void* CreateThreadpool(void* reserved) {
  (void)reserved;
  return wzalloc(16);
}
static WINAPI void CloseThreadpool(void* pool) { k_free(pool); }
static WINAPI BOOL SetThreadpoolThreadMinimum(void* pool, DWORD n) {
  (void)pool; (void)n;
  return 1;
}
static WINAPI void SetThreadpoolThreadMaximum(void* pool, DWORD n) { (void)pool; (void)n; }
static WINAPI void* CreateThreadpoolCleanupGroup(void) { return wzalloc(16); }
static WINAPI void CloseThreadpoolCleanupGroupMembers(void* g, BOOL cancel, void* ctx) {
  (void)g; (void)cancel; (void)ctx;
}
static WINAPI void CloseThreadpoolCleanupGroup(void* g) { k_free(g); }
static WINAPI void FreeLibraryWhenCallbackReturns(void* inst, HANDLE mod) { (void)inst; (void)mod; }
static WINAPI void SetEventWhenCallbackReturns(void* inst, HANDLE ev) {
  API(f, "SetEvent", BOOL(WINAPI*)(HANDLE));
  (void)inst;
  if (f) f(ev); /* aqui o callback ja voltou quando alguem olha */
}

/* ---------- pacote: identidade tirada do AppxManifest ----------
 * O processo "e empacotado" quando a pasta do EXE tem um AppxManifest.xml cujo
 * <Application Executable="..."> e o proprio EXE (o WhatsApp, extraido do
 * MSIX). O Claude desktop tem o manifest na raiz e o EXE em app\: continua
 * sem pacote. Os frameworks (WindowsAppRuntime...) vem dos .xml da subpasta
 * Frameworks e entram no grafo como dependencias diretas; os arquivos deles ja
 * estao ao lado do EXE, entao o caminho e o mesmo. */
#define PKG_MAX 8
struct pkg {
  wchar16 name[96], pub[200], pid[14], full[200], fam[160], path[260];
  uint64_t ver;
  DWORD arch;
  int framework;
};
struct pkgraph {
  int n;  /* todos: o grafo e depois os de Installed */
  int ng; /* os do grafo do processo (o principal e os frameworks) */
  struct pkg p[PKG_MAX];
  wchar16 aumid[200];
};

static int weq(const wchar16* a, const wchar16* b) {
  while (*a && *a == *b) {
    a++;
    b++;
  }
  return *a == *b;
}
static void wput_dec(wchar16* o, int* k, unsigned v) {
  char t[8];
  int n = 0;
  do {
    t[n++] = (char)('0' + v % 10);
    v /= 10;
  } while (v);
  while (n) o[(*k)++] = (wchar16)t[--n];
}
static void w_from8(wchar16* d, const char* s, int max) {
  int i;
  for (i = 0; s[i] && i < max - 1; i++) d[i] = (wchar16)(uint8_t)s[i];
  d[i] = 0;
}
static int wcat8(wchar16* d, int k, const char* s, int max) {
  while (*s && k < max - 1) d[k++] = (wchar16)(uint8_t)*s++;
  d[k] = 0;
  return k;
}
static int wcatw(wchar16* d, int k, const wchar16* s, int max) {
  while (*s && k < max - 1) d[k++] = *s++;
  d[k] = 0;
  return k;
}
/* valor de attr="..." no elemento que comeca em el (ate o '>') */
static int xml_attr(const char* el, const char* attr, char* out, int max) {
  const char* end = strchr(el, '>');
  size_t al = strlen(attr);
  const char* p;
  for (p = el + 1; *p && (!end || p < end); p++) {
    if ((p[-1] == ' ' || p[-1] == '\t' || p[-1] == '\n' || p[-1] == '\r') && !strncmp(p, attr, al) && p[al] == '=' &&
        p[al + 1] == '"') {
      int k = 0;
      p += al + 2;
      while (*p && *p != '"' && k < max - 1) out[k++] = *p++;
      out[k] = 0;
      return 1;
    }
  }
  return 0;
}
/* PublisherId: SHA-256 do Publisher em UTF-16, 64 bits + 1 zero em 13 letras */
static void publisher_id(const wchar16* pub, wchar16* out) {
  void wsha256(const uint8_t* data, size_t len, uint8_t out[32]); /* misc.c */
  static const char al[] = "0123456789abcdefghjkmnpqrstvwxyz";
  uint8_t h[32];
  uint64_t v = 0;
  int i;
  wsha256((const uint8_t*)pub, wstrlen16(pub) * 2, h);
  for (i = 0; i < 8; i++) v = (v << 8) | h[i];
  for (i = 0; i < 13; i++) {
    int sh = 5 * (12 - i) - 1;
    unsigned c = sh >= 0 ? (unsigned)((v >> sh) & 31) : (unsigned)((v << 1) & 31);
    out[i] = (wchar16)al[c];
  }
  out[13] = 0;
}
static const char* arch_name(DWORD a) {
  return a == 9 ? "x64" : a == 0 ? "x86" : a == 12 ? "arm64" : a == 5 ? "arm" : "neutral";
}
/* le a <Identity> de um manifest; exe != 0: exige <Application Executable=exe> */
static int pkg_read(const char* file, const char* exe, const char* dir, struct pkg* p, char* appid, int appmax) {
  int fsz = k_fsize(file), ok = 0, k, i;
  char* t;
  char v[256];
  const char* el;
  if (fsz <= 0 || fsz > (16 << 20)) return 0;
  t = (char*)k_malloc((unsigned)fsz + 1u);
  if (!t) return 0;
  if (k_fload(file, t, fsz + 1) != fsz) goto out;
  t[fsz] = 0;
  memset(p, 0, sizeof(*p));
  if (exe) {
    const char* a = t;
    int found = 0;
    while (!found && (a = strstr(a, "<Application ")) != 0) {
      if (xml_attr(a, "Executable", v, (int)sizeof(v)) && wstreq(v, exe)) {
        found = 1;
        if (!xml_attr(a, "Id", appid, appmax)) appid[0] = 0;
      }
      a++;
    }
    if (!found) goto out;
  }
  el = strstr(t, "<Identity");
  if (!el || !xml_attr(el, "Name", v, (int)sizeof(v))) goto out;
  w_from8(p->name, v, 96);
  if (!xml_attr(el, "Publisher", v, (int)sizeof(v))) goto out;
  w_from8(p->pub, v, 200);
  if (xml_attr(el, "Version", v, (int)sizeof(v))) {
    const char* q = v;
    for (i = 0; i < 4; i++) {
      unsigned x = 0;
      while (*q >= '0' && *q <= '9') x = x * 10 + (unsigned)(*q++ - '0');
      p->ver = (p->ver << 16) | (x & 0xFFFF);
      if (*q == '.') q++;
    }
  }
  p->arch = 11; /* neutral */
  if (xml_attr(el, "ProcessorArchitecture", v, (int)sizeof(v)))
    p->arch = wstreq(v, "x64") ? 9 : wstreq(v, "x86") ? 0 : wstreq(v, "arm64") ? 12 : wstreq(v, "arm") ? 5 : 11;
  publisher_id(p->pub, p->pid);
  /* Nome_Versao_Arq__Editor e Nome_Editor */
  k = wcatw(p->full, 0, p->name, 200);
  p->full[k++] = '_';
  for (i = 3; i >= 0; i--) {
    wput_dec(p->full, &k, (unsigned)((p->ver >> (16 * i)) & 0xFFFF));
    p->full[k++] = i ? '.' : '_';
  }
  k = wcat8(p->full, k, arch_name(p->arch), 200);
  k = wcat8(p->full, k, "__", 200);
  wcatw(p->full, k, p->pid, 200);
  k = wcatw(p->fam, 0, p->name, 160);
  p->fam[k++] = '_';
  wcatw(p->fam, k, p->pid, 160);
  w_from8(p->path, dir, 260);
  ok = 1;
out:
  k_free(t);
  return ok;
}

/* manifests de uma subpasta da pasta do EXE: Frameworks (dependencias no
 * grafo do processo) ou Installed (pacotes so "instalados", como o Main e o
 * Singleton do WindowsAppRuntime, que o DeploymentManager procura) */
static void pkg_load_dir(struct pkgraph* g, const char* dir, const char* sub, int framework) {
  char f[400];
  int i, n;
  struct k_direntl* ents;
  if (strlen(dir) + strlen(sub) + 2 >= sizeof(f)) return;
  strcpy(f, dir);
  strcat(f, "\\");
  strcat(f, sub);
  ents = (struct k_direntl*)k_malloc((unsigned)(sizeof(*ents) * 32u));
  n = ents ? k_dir_long(f, ents, 32) : 0;
  for (i = 0; i < n && g->n < PKG_MAX; i++) {
    size_t l = strlen(ents[i].name);
    if (ents[i].dir || l < 5 || !wstreq(ents[i].name + l - 4, ".xml") || strlen(dir) + strlen(sub) + 3 + l >= sizeof(f))
      continue;
    strcpy(f, dir);
    strcat(f, "\\");
    strcat(f, sub);
    strcat(f, "\\");
    strcat(f, ents[i].name);
    if (pkg_read(f, 0, dir, &g->p[g->n], 0, 0)) g->p[g->n++].framework = framework;
  }
  if (ents) k_free(ents);
}

static struct pkgraph pg_cache;
static char pg_exe[300];
static volatile int pg_lock;

/* 1 = processo empacotado; g recebe o grafo (guardado por EXE) */
static int pkg_graph(struct pkgraph* g) {
  struct wproc* w = wp();
  char dir[300], f[400], appid[64];
  const char* exe;
  int i;
  if (!w->exe || !w->exe->path[0] || strlen(w->exe->path) >= sizeof(dir)) return 0;
  while (__sync_lock_test_and_set(&pg_lock, 1)) sleep_ms(0);
  if (pg_exe[0] && wstreq(pg_exe, w->exe->path)) {
    *g = pg_cache;
    __sync_lock_release(&pg_lock);
    return g->n > 0;
  }
  __sync_lock_release(&pg_lock);
  memset(g, 0, sizeof(*g));
  strcpy(dir, w->exe->path);
  for (i = (int)strlen(dir) - 1; i >= 0 && dir[i] != '\\'; i--) {
  }
  exe = w->exe->path + i + 1;
  dir[i > 0 ? i : 0] = 0; /* sem a barra do fim */
  strcpy(f, dir);
  strcat(f, "\\AppxManifest.xml");
  if (pkg_read(f, exe, dir, &g->p[0], appid, (int)sizeof(appid))) {
    int k;
    g->n = 1;
    k = wcatw(g->aumid, 0, g->p[0].fam, 200);
    g->aumid[k++] = '!';
    wcat8(g->aumid, k, appid[0] ? appid : "App", 200);
    pkg_load_dir(g, dir, "Frameworks", 1);
    g->ng = g->n;
    pkg_load_dir(g, dir, "Installed", 0);
    {
      char* s = wdup16to8(g->p[0].full);
      wlog("pacote do processo: ", s ? s : "?");
      k_free(s);
    }
  }
  while (__sync_lock_test_and_set(&pg_lock, 1)) sleep_ms(0);
  pg_cache = *g;
  strcpy(pg_exe, w->exe->path);
  __sync_lock_release(&pg_lock);
  return g->n > 0;
}

/* protocolo de buffer do AppModel: *n em caracteres, com o 0 */
static long put_wstr(const wchar16* s, DWORD* n, wchar16* b) {
  DWORD need = (DWORD)wstrlen16(s) + 1;
  if (!n) return ERROR_INVALID_PARAMETER_;
  if (!b || *n < need) {
    *n = need;
    return ERROR_INSUFFICIENT_BUFFER_;
  }
  memcpy(b, s, (size_t)need * 2);
  *n = need;
  return 0;
}

/* rastro das consultas de pacote (as 200 primeiras): o que o WinAppSDK procura */
static void pkg_trace(const char* fn, uint64_t fl, const wchar16* name) {
  static volatile int n;
  char* s;
  if (__sync_fetch_and_add(&n, 1) >= 200) return;
  s = name ? wdup16to8(name) : 0;
  wlog("pacote: ", fn);
  if (name) wlog("  nome ", s ? s : "?");
  else wlogx("  flags ", fl);
  k_free(s);
}

static WINAPI long GetCurrentPackageFullName(DWORD* n, wchar16* b) {
  struct pkgraph g;
  if (!pkg_graph(&g)) return APPMODEL_ERROR_NO_PACKAGE;
  return put_wstr(g.p[0].full, n, b);
}
static WINAPI long GetCurrentPackageFamilyName(DWORD* n, wchar16* b) {
  struct pkgraph g;
  if (!pkg_graph(&g)) return APPMODEL_ERROR_NO_PACKAGE;
  return put_wstr(g.p[0].fam, n, b);
}
static WINAPI long GetCurrentApplicationUserModelId(DWORD* n, wchar16* b) {
  struct pkgraph g;
  if (!pkg_graph(&g)) return APPMODEL_ERROR_NO_PACKAGE;
  return put_wstr(g.aumid, n, b);
}
static WINAPI long GetCurrentPackagePath(DWORD* n, wchar16* b) {
  struct pkgraph g;
  if (!pkg_graph(&g)) return APPMODEL_ERROR_NO_PACKAGE;
  return put_wstr(g.p[0].path, n, b);
}
static WINAPI long GetCurrentPackagePath2(int ptype, DWORD* n, wchar16* b) {
  (void)ptype;
  return GetCurrentPackagePath(n, b);
}
/* outro processo: o SODOS so sabe responder pelo deste */
static WINAPI long GetPackageFullName(HANDLE p, DWORD* n, wchar16* b) {
  (void)p;
  return GetCurrentPackageFullName(n, b);
}
static WINAPI long GetPackageFamilyName(HANDLE p, DWORD* n, wchar16* b) {
  (void)p;
  return GetCurrentPackageFamilyName(n, b);
}

/* PACKAGE_INFO (80 bytes, PACKAGE_ID em +32 com 48) e depois os textos */
static size_t wbytes(const wchar16* s) { return (wstrlen16(s) + 1) * 2; }
static uint8_t* put_str(uint8_t* at, uint8_t* str, const wchar16* s) {
  size_t l = wbytes(s);
  memcpy(str, s, l);
  *(wchar16**)at = (wchar16*)str;
  return str + l;
}
static uint8_t* put_id(uint8_t* id, uint8_t* str, const struct pkg* p) {
  memset(id, 0, 48);
  *(DWORD*)(id + 4) = p->arch;
  *(uint64_t*)(id + 8) = p->ver;
  str = put_str(id + 16, str, p->name);
  str = put_str(id + 24, str, p->pub);
  return put_str(id + 40, str, p->pid); /* resourceId (+32) fica nulo */
}
static long put_infos(const struct pkgraph* g, const int* sel, int ns, DWORD* n, void* b, DWORD* count) {
  size_t need = (size_t)ns * 80;
  int i;
  uint8_t* str;
  if (!n) return ERROR_INVALID_PARAMETER_;
  for (i = 0; i < ns; i++) {
    const struct pkg* p = &g->p[sel[i]];
    need += wbytes(p->path) + wbytes(p->full) + wbytes(p->fam) + wbytes(p->name) + wbytes(p->pub) + wbytes(p->pid);
  }
  if (count) *count = (DWORD)ns;
  if (!b || *n < need) {
    *n = (DWORD)need;
    return ERROR_INSUFFICIENT_BUFFER_;
  }
  str = (uint8_t*)b + (size_t)ns * 80;
  for (i = 0; i < ns; i++) {
    const struct pkg* p = &g->p[sel[i]];
    uint8_t* e = (uint8_t*)b + (size_t)i * 80;
    memset(e, 0, 32);
    *(DWORD*)(e + 4) = p->framework ? 1u : 0u; /* PACKAGE_PROPERTY_FRAMEWORK */
    str = put_str(e + 8, str, p->path);
    str = put_str(e + 16, str, p->full);
    str = put_str(e + 24, str, p->fam);
    str = put_id(e + 32, str, p);
  }
  *n = (DWORD)need;
  return 0;
}
#define PACKAGE_FILTER_HEAD 0x10u
#define PACKAGE_FILTER_DIRECT 0x20u
static WINAPI long GetCurrentPackageInfo(DWORD fl, DWORD* n, void* b, DWORD* count) {
  struct pkgraph g;
  int sel[PKG_MAX], ns = 0, i;
  pkg_trace("GetCurrentPackageInfo", fl, 0);
  if (count) *count = 0;
  if (!pkg_graph(&g)) return APPMODEL_ERROR_NO_PACKAGE;
  for (i = 0; i < g.ng; i++) {
    int want = !(fl & (PACKAGE_FILTER_HEAD | PACKAGE_FILTER_DIRECT)) ||
               (i == 0 ? (fl & PACKAGE_FILTER_HEAD) != 0 : (fl & PACKAGE_FILTER_DIRECT) != 0);
    if (want) sel[ns++] = i;
  }
  return put_infos(&g, sel, ns, n, b, count);
}
static WINAPI long GetCurrentPackageInfo2(DWORD fl, int ptype, DWORD* n, void* b, DWORD* count) {
  (void)ptype;
  return GetCurrentPackageInfo(fl, n, b, count);
}
/* tipo 16 = geracao do grafo (UINT64); os outros como o PACKAGE_INFO */
static WINAPI long GetCurrentPackageInfo3(DWORD fl, int itype, DWORD* n, void* b, DWORD* count) {
  pkg_trace("GetCurrentPackageInfo3", ((uint64_t)(unsigned)itype << 32) | fl, 0);
  if (itype == 16) {
    struct pkgraph g;
    if (count) *count = 0;
    if (!pkg_graph(&g)) return APPMODEL_ERROR_NO_PACKAGE;
    if (!n) return ERROR_INVALID_PARAMETER_;
    if (count) *count = 1;
    if (!b || *n < 8) {
      *n = 8;
      return ERROR_INSUFFICIENT_BUFFER_;
    }
    *(uint64_t*)b = 1;
    *n = 8;
    return 0;
  }
  return GetCurrentPackageInfo(fl, n, b, count);
}
static WINAPI long GetCurrentPackageId(DWORD* n, void* b) {
  struct pkgraph g;
  size_t need;
  if (!pkg_graph(&g)) return APPMODEL_ERROR_NO_PACKAGE;
  if (!n) return ERROR_INVALID_PARAMETER_;
  need = 48 + wbytes(g.p[0].name) + wbytes(g.p[0].pub) + wbytes(g.p[0].pid);
  if (!b || *n < need) {
    *n = (DWORD)need;
    return ERROR_INSUFFICIENT_BUFFER_;
  }
  put_id((uint8_t*)b, (uint8_t*)b + 48, &g.p[0]);
  *n = (DWORD)need;
  return 0;
}
static int pkg_find_full(const struct pkgraph* g, const wchar16* full) {
  int i;
  for (i = 0; full && i < g->n; i++)
    if (weq(g->p[i].full, full)) return i;
  return -1;
}
static WINAPI long GetPackagePathByFullName(const wchar16* full, DWORD* n, wchar16* b) {
  struct pkgraph g;
  int i;
  pkg_trace("GetPackagePathByFullName", 0, full);
  if (!pkg_graph(&g) || (i = pkg_find_full(&g, full)) < 0) return ERROR_NOT_FOUND_;
  return put_wstr(g.p[i].path, n, b);
}
/* PACKAGE_INFO_REFERENCE: indice no grafo */
#define PKG_REF0 0x5D0500u
static WINAPI long OpenPackageInfoByFullName(const wchar16* full, DWORD res, void** out) {
  struct pkgraph g;
  int i;
  pkg_trace("OpenPackageInfoByFullName", 0, full);
  (void)res;
  if (!out) return ERROR_INVALID_PARAMETER_;
  *out = 0;
  if (!pkg_graph(&g) || (i = pkg_find_full(&g, full)) < 0) return ERROR_NOT_FOUND_;
  *out = (void*)(uintptr_t)(PKG_REF0 + (unsigned)i);
  return 0;
}
static WINAPI long GetPackageInfo(void* ref, DWORD fl, DWORD* n, void* b, DWORD* count) {
  struct pkgraph g;
  uintptr_t r = (uintptr_t)ref;
  int sel;
  (void)fl;
  if (count) *count = 0;
  if (r < PKG_REF0 || r >= PKG_REF0 + PKG_MAX || !pkg_graph(&g) || (int)(r - PKG_REF0) >= g.n)
    return ERROR_INVALID_PARAMETER_;
  sel = (int)(r - PKG_REF0);
  pkg_trace("GetPackageInfo", ((uint64_t)(unsigned)sel << 32) | fl, 0);
  if (sel == 0) { /* o pacote principal e as dependencias, pelos filtros */
    int s2[PKG_MAX], ns = 0, i;
    for (i = 0; i < g.ng; i++)
      if (!(fl & (PACKAGE_FILTER_HEAD | PACKAGE_FILTER_DIRECT)) ||
          (i == 0 ? (fl & PACKAGE_FILTER_HEAD) != 0 : (fl & PACKAGE_FILTER_DIRECT) != 0))
        s2[ns++] = i;
    return put_infos(&g, s2, ns, n, b, count);
  }
  return put_infos(&g, &sel, 1, n, b, count);
}
static WINAPI long ClosePackageInfo(void* ref) {
  (void)ref;
  return 0;
}
static WINAPI long FindPackagesByPackageFamily(const wchar16* fam, DWORD fl, DWORD* count, wchar16** full, DWORD* len,
                                               wchar16* buf, DWORD* props) {
  struct pkgraph g;
  int i, nf = 0, j = 0;
  DWORD need = 0, k = 0;
  pkg_trace("FindPackagesByPackageFamily", 0, fam);
  (void)fl;
  if (!count || !len) return ERROR_INVALID_PARAMETER_;
  if (!pkg_graph(&g)) g.n = 0;
  for (i = 0; fam && i < g.n; i++)
    if (weq(g.p[i].fam, fam)) {
      nf++;
      need += (DWORD)wstrlen16(g.p[i].full) + 1;
    }
  if (*count < (DWORD)nf || *len < need || (nf && (!full || !buf))) {
    *count = (DWORD)nf;
    *len = need;
    return nf ? ERROR_INSUFFICIENT_BUFFER_ : 0;
  }
  for (i = 0; fam && i < g.n; i++)
    if (weq(g.p[i].fam, fam)) {
      full[j] = buf + k;
      memcpy(buf + k, g.p[i].full, wbytes(g.p[i].full));
      k += (DWORD)wstrlen16(g.p[i].full) + 1;
      if (props) props[j] = g.p[i].framework ? 1u : 0u;
      j++;
    }
  *count = (DWORD)nf;
  *len = need;
  return 0;
}
/* Nome completo: Nome_Versao_Arq_Recurso_Editor -> familia Nome_Editor */
static WINAPI long PackageFamilyNameFromFullName(const wchar16* full, DWORD* n, wchar16* fam) {
  int i, u[4], k = 0, len;
  if (!full || !n) return ERROR_INVALID_PARAMETER_;
  len = (int)wstrlen16(full);
  for (i = 0; i < len && k < 4; i++)
    if (full[i] == '_') u[k++] = i;
  if (k < 4) return ERROR_INVALID_PARAMETER_;
  {
    int nl = u[0], pl = len - u[3] - 1;
    DWORD need = (DWORD)(nl + 1 + pl + 1);
    if (!fam || *n < need) {
      *n = need;
      return ERROR_INSUFFICIENT_BUFFER_;
    }
    memcpy(fam, full, (size_t)nl * 2);
    fam[nl] = '_';
    memcpy(fam + nl + 1, full + u[3] + 1, (size_t)pl * 2);
    fam[nl + 1 + pl] = 0;
    *n = need;
  }
  return 0;
}
/* Nome_Versao_Arq_Recurso_Editor -> PACKAGE_ID (48 bytes) + textos. O
 * Publisher so sai se o pacote e um dos conhecidos (o hash nao volta). */
static WINAPI long PackageIdFromFullName(const wchar16* full, DWORD fl, DWORD* n, void* b) {
  struct pkg p;
  struct pkgraph g;
  int u[4], k = 0, i, len, known = -1;
  size_t need;
  (void)fl;
  if (!full || !n) return ERROR_INVALID_PARAMETER_;
  len = (int)wstrlen16(full);
  for (i = 0; i < len && k < 4; i++)
    if (full[i] == '_') u[k++] = i;
  if (k < 4 || u[0] < 1 || u[0] >= 96 || len - u[3] - 1 != 13) return ERROR_INVALID_PARAMETER_;
  memset(&p, 0, sizeof(p));
  memcpy(p.name, full, (size_t)u[0] * 2);
  { /* versao a.b.c.d */
    const wchar16* q = full + u[0] + 1;
    for (i = 0; i < 4; i++) {
      unsigned x = 0;
      while (*q >= '0' && *q <= '9') x = x * 10 + (unsigned)(*q++ - '0');
      p.ver = (p.ver << 16) | (x & 0xFFFF);
      if (*q == '.') q++;
    }
  }
  { /* arquitetura */
    char a[12];
    int al = u[2] - u[1] - 1;
    if (al <= 0 || al >= (int)sizeof(a)) return ERROR_INVALID_PARAMETER_;
    for (i = 0; i < al; i++) a[i] = (char)full[u[1] + 1 + i];
    a[al] = 0;
    p.arch = wstreq(a, "x64") ? 9 : wstreq(a, "x86") ? 0 : wstreq(a, "arm64") ? 12 : wstreq(a, "arm") ? 5 : 11;
  }
  memcpy(p.pid, full + u[3] + 1, 13 * 2);
  p.pid[13] = 0;
  if (pkg_graph(&g)) known = pkg_find_full(&g, full);
  /* PACKAGE_INFORMATION_BASIC (0) nao traz o Publisher: o WinAppSDK mede o
   * buffer sem ele; so o FULL (0x100) */
  if (known >= 0 && (fl & 0x100u)) memcpy(p.pub, g.p[known].pub, sizeof(p.pub));
  need = 48 + wbytes(p.name) + wbytes(p.pid) + (p.pub[0] ? wbytes(p.pub) : 0);
  if (!b || *n < need) {
    *n = (DWORD)need;
    return ERROR_INSUFFICIENT_BUFFER_;
  }
  {
    uint8_t* id = (uint8_t*)b;
    uint8_t* str = id + 48;
    memset(id, 0, 48);
    *(DWORD*)(id + 4) = p.arch;
    *(uint64_t*)(id + 8) = p.ver;
    str = put_str(id + 16, str, p.name);
    if (p.pub[0]) str = put_str(id + 24, str, p.pub);
    put_str(id + 40, str, p.pid);
  }
  *n = (DWORD)need;
  return 0;
}
static WINAPI long VerifyPackageFamilyName(const wchar16* s) {
  return s && s[0] ? 0 : ERROR_INVALID_PARAMETER_;
}
static WINAPI long VerifyPackageFullName(const wchar16* s) {
  return s && s[0] ? 0 : ERROR_INVALID_PARAMETER_;
}

/* ---------- Dependencias Dinamicas do Windows 11 ----------
 * O WinAppSDK ve o Windows 11 22H2 (GetPackageGraphRevisionId existe) e usa
 * estas em vez de pôr Detours nas funcoes de pacote do kernelbase. Os
 * arquivos dos frameworks ja estao ao lado do EXE: cada dependencia resolve
 * para Nome_versao-minima_x64__Editor da familia pedida. Ids e nomes saem do
 * heap do processo (o chamador solta com HeapFree). */
#define MDD_MAX 64
struct mdd {
  volatile int used;
  wchar16 id[24];
  wchar16 full[160];
};
static struct mdd mdd_tab[MDD_MAX];
static volatile int mdd_next = 1;

static wchar16* heap_wdup(const wchar16* s) {
  API(gph, "GetProcessHeap", HANDLE(WINAPI*)(void));
  API(ha, "HeapAlloc", void*(WINAPI*)(HANDLE, DWORD, size_t));
  size_t n = wstrlen16(s) + 1;
  wchar16* d = gph && ha ? (wchar16*)ha(gph(), 0, n * 2) : 0;
  if (d) memcpy(d, s, n * 2);
  return d;
}
static struct mdd* mdd_by_id(const wchar16* id) {
  int i;
  if (!id) return 0;
  for (i = 0; i < MDD_MAX; i++)
    if (mdd_tab[i].used && weq(mdd_tab[i].id, id)) return &mdd_tab[i];
  return 0;
}
static WINAPI long TryCreatePackageDependency(void* user, const wchar16* fam, uint64_t minver, int arch, int kind,
                                              const wchar16* artifact, int opts, wchar16** out) {
  int i, k = 0, u = -1, n;
  struct mdd* d = 0;
  unsigned num;
  (void)user; (void)arch; (void)kind; (void)artifact; (void)opts;
  if (!fam || !out) return E_INVALIDARG_;
  *out = 0;
  n = (int)wstrlen16(fam);
  for (i = 0; i < n; i++)
    if (fam[i] == '_') u = i;
  if (u < 0 || n > 100) return E_INVALIDARG_;
  for (i = 0; i < MDD_MAX && !d; i++)
    if (__sync_bool_compare_and_swap(&mdd_tab[i].used, 0, 1)) d = &mdd_tab[i];
  if (!d) return (long)0x8007000E; /* E_OUTOFMEMORY */
  num = (unsigned)__sync_fetch_and_add(&mdd_next, 1);
  { /* id: "sodos-mdd-N" */
    static const char pre[] = "sodos-mdd-";
    for (i = 0; pre[i]; i++) d->id[k++] = (wchar16)pre[i];
    wput_dec(d->id, &k, num);
    d->id[k] = 0;
  }
  /* Nome_a.b.c.d_x64__Editor */
  k = 0;
  memcpy(d->full, fam, (size_t)u * 2);
  k = u;
  d->full[k++] = '_';
  for (i = 3; i >= 0; i--) {
    wput_dec(d->full, &k, (unsigned)((minver >> (16 * i)) & 0xFFFF));
    d->full[k++] = i ? '.' : '_';
  }
  d->full[k++] = 'x';
  d->full[k++] = '6';
  d->full[k++] = '4';
  d->full[k++] = '_';
  d->full[k++] = '_';
  memcpy(d->full + k, fam + u + 1, (size_t)(n - u - 1) * 2);
  k += n - u - 1;
  d->full[k] = 0;
  {
    char* s = wdup16to8(d->full);
    wlog("Dependencia de pacote: ", s ? s : "?");
    k_free(s);
  }
  *out = heap_wdup(d->id);
  return *out ? S_OK_ : (long)0x8007000E;
}
static WINAPI long DeletePackageDependency(const wchar16* id) {
  struct mdd* d = mdd_by_id(id);
  if (d) d->used = 0;
  return S_OK_;
}
static WINAPI long AddPackageDependency(const wchar16* id, int rank, int opts, void** ctx, wchar16** full) {
  struct mdd* d = mdd_by_id(id);
  (void)rank; (void)opts;
  if (ctx) *ctx = 0;
  if (full) *full = 0;
  if (!d) return (long)0x80070490; /* HRESULT_FROM_WIN32(ERROR_NOT_FOUND) */
  if (ctx) *ctx = (void*)(uintptr_t)(d - mdd_tab + 1);
  if (full && !(*full = heap_wdup(d->full))) return (long)0x8007000E;
  return S_OK_;
}
static WINAPI long RemovePackageDependency(void* ctx) {
  (void)ctx;
  return S_OK_;
}
static WINAPI long GetResolvedPackageFullNameForPackageDependency(const wchar16* id, wchar16** full) {
  struct mdd* d = mdd_by_id(id);
  if (!full) return E_INVALIDARG_;
  *full = d ? heap_wdup(d->full) : 0;
  return S_OK_; /* nulo = ainda nao resolvida */
}
static WINAPI long GetIdForPackageDependencyContext(void* ctx, wchar16** id) {
  uintptr_t i = (uintptr_t)ctx;
  if (!id) return E_INVALIDARG_;
  *id = i >= 1 && i <= MDD_MAX && mdd_tab[i - 1].used ? heap_wdup(mdd_tab[i - 1].id) : 0;
  return *id ? S_OK_ : (long)0x80070490;
}

/* ---------- arquivos e caminhos ---------- */
/* CreateFile2: file.c (x64 e i386) */
/* sem \ nem : */
static WINAPI BOOL PathIsFileSpecW(const wchar16* p) {
  if (!p) return 0;
  for (; *p; p++)
    if (*p == '\\' || *p == ':') return 0;
  return 1;
}
/* tira o ultimo componente; S_OK se tirou, S_FALSE se nao havia */
static WINAPI long PathCchRemoveFileSpec(wchar16* p, size_t n) {
  int len, i, root = 0;
  if (!p || !n) return E_INVALIDARG_;
  len = (int)wstrlen16(p);
  if (len >= 2 && p[1] == ':') root = len >= 3 && p[2] == '\\' ? 3 : 2;
  else if (len >= 1 && p[0] == '\\') root = 1;
  for (i = len - 1; i >= root && p[i] != '\\'; i--) {
  }
  if (i < root) {
    if (len > root) {
      p[root] = 0;
      return S_OK_;
    }
    return S_FALSE_;
  }
  p[i] = 0;
  return S_OK_;
}
/* ---------- IStream sobre arquivo (SHCreateStreamOnFileEx) ----------
 * Era stub com E_NOTIMPL: o repoman.dll do Office abre os stream.*.db da
 * configuracao por aqui, e a tarefa STREAM do ClickToRunSvc parava em
 * "OpenStreamSession ... 0x80004001" (14/12/2026). Por cima do CreateFileW
 * e companhia do proprio WINE.DLL; o handle fecha no ultimo Release (no
 * SODOS o que foi escrito so vai ao disco no CloseHandle/FlushFileBuffers). */
struct fstm {
  void* const* vtbl;
  volatile int refs;
  HANDLE h;
  DWORD mode; /* STGM_* do pedido (o Stat devolve) */
};
static long fstm_err(void) {
  API(gle, "GetLastError", DWORD(WINAPI*)(void));
  DWORD e = gle ? gle() : 0;
  return e ? (long)(0x80070000u | (e & 0xFFFFu)) : (long)0x80004005; /* HRESULT_FROM_WIN32 / E_FAIL */
}
static int fstm_iid(const uint8_t* iid) {
  static const uint8_t tail[12] = {0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};
  static const uint8_t seq[16] = {0x30, 0x3A, 0x73, 0x0C, 0x1C, 0x2A, 0xCE, 0x11,
                                  0xAD, 0xE5, 0, 0xAA, 0, 0x44, 0x77, 0x3D}; /* ISequentialStream */
  uint32_t d1;
  if (!iid) return 0;
  if (memcmp(iid, seq, 16) == 0) return 1;
  memcpy(&d1, iid, 4);
  return (d1 == 0 || d1 == 0x0C) && memcmp(iid + 4, tail, 12) == 0; /* IUnknown, IStream */
}
static WINAPI long fstm_qi(struct fstm* t, const uint8_t* iid, void** out) {
  if (!out) return (long)0x80004003; /* E_POINTER */
  if (!fstm_iid(iid)) {
    *out = 0;
    return (long)0x80004002; /* E_NOINTERFACE */
  }
  __sync_fetch_and_add(&t->refs, 1);
  *out = t;
  return S_OK_;
}
static WINAPI DWORD fstm_addref(struct fstm* t) { return (DWORD)__sync_add_and_fetch(&t->refs, 1); }
static WINAPI DWORD fstm_release(struct fstm* t) {
  int r = __sync_sub_and_fetch(&t->refs, 1);
  if (r == 0) {
    close_handle(t->h);
    k_free(t);
  }
  return r < 0 ? 0 : (DWORD)r;
}
static WINAPI long fstm_read(struct fstm* t, void* pv, DWORD cb, DWORD* got) {
  API(rf, "ReadFile", BOOL(WINAPI*)(HANDLE, void*, DWORD, DWORD*, void*));
  DWORD n = 0;
  if (got) *got = 0;
  if (!pv) return (long)0x80030009; /* STG_E_INVALIDPOINTER */
  if (!rf || !rf(t->h, pv, cb, &n, 0)) return fstm_err();
  if (got) *got = n;
  return S_OK_; /* como o shlwapi: S_OK tambem no fim do arquivo */
}
static WINAPI long fstm_write(struct fstm* t, const void* pv, DWORD cb, DWORD* put) {
  API(wf, "WriteFile", BOOL(WINAPI*)(HANDLE, const void*, DWORD, DWORD*, void*));
  DWORD n = 0;
  if (put) *put = 0;
  if (!pv) return (long)0x80030009;
  if (!wf || !wf(t->h, pv, cb, &n, 0)) return fstm_err();
  if (put) *put = n;
  return S_OK_;
}
static WINAPI long fstm_seek(struct fstm* t, int64_t mv, DWORD org, uint64_t* np) {
  API(sp, "SetFilePointerEx", BOOL(WINAPI*)(HANDLE, int64_t, int64_t*, DWORD));
  int64_t pos = 0;
  if (org > 2) return (long)0x80030001; /* STG_E_INVALIDFUNCTION */
  if (!sp || !sp(t->h, mv, &pos, org)) return fstm_err();
  if (np) *np = (uint64_t)pos;
  return S_OK_;
}
static WINAPI long fstm_setsize(struct fstm* t, uint64_t size) {
  API(sp, "SetFilePointerEx", BOOL(WINAPI*)(HANDLE, int64_t, int64_t*, DWORD));
  API(eof, "SetEndOfFile", BOOL(WINAPI*)(HANDLE));
  int64_t cur = 0;
  long r = S_OK_;
  if (!sp || !eof || !sp(t->h, 0, &cur, 1)) return fstm_err();
  if (!sp(t->h, (int64_t)size, 0, 0) || !eof(t->h)) r = fstm_err();
  sp(t->h, cur, 0, 0);
  return r;
}
static WINAPI long fstm_copyto(struct fstm* t, void* dst, uint64_t cb, uint64_t* rd, uint64_t* wr) {
  uint8_t buf[4096];
  uint64_t total_r = 0, total_w = 0;
  long r = S_OK_;
  if (rd) *rd = 0;
  if (wr) *wr = 0;
  if (!dst) return (long)0x80030009;
  while (total_r < cb) {
    DWORD want = cb - total_r > sizeof(buf) ? (DWORD)sizeof(buf) : (DWORD)(cb - total_r), got = 0, put = 0;
    r = fstm_read(t, buf, want, &got);
    if (r < 0 || !got) break;
    total_r += got;
    r = ((long(WINAPI*)(void*, const void*, DWORD, DWORD*))(*(void***)dst)[4])(dst, buf, got, &put);
    total_w += put;
    if (r < 0 || put != got) break;
  }
  if (rd) *rd = total_r;
  if (wr) *wr = total_w;
  return r < 0 ? r : S_OK_;
}
static WINAPI long fstm_commit(struct fstm* t, DWORD fl) {
  API(fb, "FlushFileBuffers", BOOL(WINAPI*)(HANDLE));
  (void)fl;
  if (fb) fb(t->h);
  return S_OK_;
}
static WINAPI long fstm_revert(struct fstm* t) {
  (void)t;
  return S_OK_;
}
static WINAPI long fstm_lock(struct fstm* t, uint64_t off, uint64_t cb, DWORD type) {
  (void)t; (void)off; (void)cb; (void)type;
  return (long)0x80030001; /* STG_E_INVALIDFUNCTION, como o Windows */
}
static WINAPI long fstm_stat(struct fstm* t, uint8_t* st, DWORD flag) {
  API(gs, "GetFileSizeEx", BOOL(WINAPI*)(HANDLE, int64_t*));
  API(gt, "GetFileTime", BOOL(WINAPI*)(HANDLE, uint64_t*, uint64_t*, uint64_t*));
  int64_t size = 0;
  uint64_t c = 0, a = 0, w = 0;
  DWORD type = 2; /* STGTY_STREAM */
  (void)flag; /* sem nome: o pwcsName fica NULL tambem sem STATFLAG_NONAME */
  if (!st) return (long)0x80030009;
  memset(st, 0, 80); /* STATSTG no x64 */
  if (gs && !gs(t->h, &size)) return fstm_err();
  if (gt) gt(t->h, &c, &a, &w);
  memcpy(st + 8, &type, 4);
  memcpy(st + 16, &size, 8);
  memcpy(st + 24, &w, 8); /* mtime, ctime, atime */
  memcpy(st + 32, &c, 8);
  memcpy(st + 40, &a, 8);
  memcpy(st + 48, &t->mode, 4);
  return S_OK_;
}
static WINAPI long fstm_clone(struct fstm* t, void** out) {
  (void)t;
  if (out) *out = 0;
  return E_NOTIMPL_; /* o shlwapi do Windows tambem nao clona */
}
static void* const fstm_vtbl[14] = {
    (void*)fstm_qi,   (void*)fstm_addref,  (void*)fstm_release, (void*)fstm_read,   (void*)fstm_write,
    (void*)fstm_seek, (void*)fstm_setsize, (void*)fstm_copyto,  (void*)fstm_commit, (void*)fstm_revert,
    (void*)fstm_lock, (void*)fstm_lock,    (void*)fstm_stat,    (void*)fstm_clone};
static WINAPI long SHCreateStreamOnFileEx(const wchar16* f, DWORD mode, DWORD attr, BOOL create, void* tmpl, void** out) {
  API(cf, "CreateFileW", HANDLE(WINAPI*)(const wchar16*, DWORD, DWORD, void*, DWORD, DWORD, HANDLE));
  DWORD acc, share, disp;
  HANDLE h;
  struct fstm* t;
  if (!out) return (long)0x80030009;
  *out = 0;
  if (!f || tmpl || !cf) return E_INVALIDARG_;
  switch (mode & 3) { /* STGM_READ / WRITE / READWRITE */
    case 0: acc = 0x80000000u; break;
    case 1: acc = 0x40000000u; break;
    case 2: acc = 0xC0000000u; break;
    default: return E_INVALIDARG_;
  }
  switch (mode & 0x70) { /* STGM_SHARE_* */
    case 0x10: share = 0; break;       /* EXCLUSIVE */
    case 0x20: share = 1; break;       /* DENY_WRITE: os outros so leem */
    case 0x30: share = 2; break;       /* DENY_READ: os outros so escrevem */
    default: share = 1 | 2 | 4; break; /* DENY_NONE (e 0) */
  }
  disp = (mode & 0x1000) ? 2 : create ? 1 : 3; /* STGM_CREATE: CREATE_ALWAYS; fCreate: CREATE_NEW */
  h = cf(f, acc, share, 0, disp, attr ? attr : 0x80, 0);
  if (h == (HANDLE)(intptr_t)-1) return fstm_err();
  t = (struct fstm*)wzalloc(sizeof(*t));
  if (!t) {
    close_handle(h);
    return (long)0x8007000E; /* E_OUTOFMEMORY */
  }
  t->vtbl = fstm_vtbl;
  t->refs = 1;
  t->h = h;
  t->mode = mode;
  *out = t;
  return S_OK_;
}
static WINAPI long SHCreateStreamOnFileW(const wchar16* f, DWORD mode, void** out) {
  if (mode & 0x00020000u) return E_INVALIDARG_; /* STGM_CONVERT: o Windows recusa */
  return SHCreateStreamOnFileEx(f, mode, 0x80, 0, 0, out);
}
static WINAPI BOOL GetVolumeNameForVolumeMountPointW(const wchar16* mp, wchar16* b, DWORD n) {
  (void)mp; (void)b; (void)n;
  wset_lasterr(1u); /* ERROR_INVALID_FUNCTION */
  return 0;
}
static WINAPI BOOL RemoveDllDirectory(void* cookie) {
  (void)cookie;
  return 1;
}
/* Sem SxS. A classe 1 (ActivationContextBasicInformation: {HANDLE, DWORD})
 * responde "sem contexto" (handle NULL), como o Windows para um modulo sem
 * manifesto proprio. As IsolationAware* do programa comecam por ela: com
 * erro 87 o C2RUI.dll do Office desistia antes do CreateActCtxW e nunca
 * chamava o RegisterClassExW ("RegisterClassEx call failed", 14/12/2026). */
static WINAPI BOOL QueryActCtxW(DWORD fl, HANDLE ctx, void* sub, DWORD cls, void* buf, size_t n, size_t* ret) {
  struct {
    HANDLE h;
    DWORD flags;
  } basic;
  (void)fl; (void)ctx; (void)sub;
  if (cls == 1) {
    if (ret) *ret = sizeof(basic);
    if (!buf || n < sizeof(basic)) {
      wset_lasterr(122u); /* ERROR_INSUFFICIENT_BUFFER */
      return 0;
    }
    memset(&basic, 0, sizeof(basic));
    memcpy(buf, &basic, sizeof(basic));
    return 1;
  }
  if (ret) *ret = 0;
  wset_lasterr(ERROR_INVALID_PARAMETER_);
  return 0;
}

/* ---------- registro ---------- */
static WINAPI long RegOpenCurrentUser(DWORD access, uintptr_t* out) {
  (void)access;
  if (!out) return ERROR_INVALID_PARAMETER_;
  *out = (uintptr_t)0x80000001u; /* HKEY_CURRENT_USER */
  return 0;
}
static WINAPI long RegSetKeyValueW(uintptr_t key, const wchar16* sub, const wchar16* val, DWORD type, const void* data,
                                   DWORD n) {
  API(mk, "RegCreateKeyExW",
      long(WINAPI*)(uintptr_t, const wchar16*, DWORD, wchar16*, DWORD, DWORD, void*, uintptr_t*, DWORD*));
  API(set, "RegSetValueExW", long(WINAPI*)(uintptr_t, const wchar16*, DWORD, DWORD, const void*, DWORD));
  API(cl, "RegCloseKey", long(WINAPI*)(uintptr_t));
  uintptr_t k = key;
  long r;
  if (!mk || !set) return 120; /* ERROR_CALL_NOT_IMPLEMENTED */
  if (sub && sub[0]) {
    r = mk(key, sub, 0, 0, 0, 0x20006u /* KEY_WRITE */, 0, &k, 0);
    if (r) return r;
  }
  r = set(k, val, 0, type, data, n);
  if (k != key && cl) cl(k);
  return r;
}

/* ---------- COM e erros do WinRT ---------- */
static WINAPI long GetRestrictedErrorInfo(void** out) {
  if (out) *out = 0;
  return S_FALSE_;
}
static WINAPI long SetRestrictedErrorInfo(void* info) {
  (void)info;
  return S_OK_;
}
static WINAPI void RoFailFastWithErrorContext(long hr) {
  wlogx("RoFailFastWithErrorContext ", (uint64_t)(uint32_t)hr);
  wexit(0xC0000409u); /* STATUS_STACK_BUFFER_OVERRUN: o fail fast do Windows */
}
/* o WIL manda aqui a mensagem de cada falha: vai para a serial */
static WINAPI BOOL RoOriginateErrorW(long hr, DWORD len, const wchar16* msg) {
  char* s = 0;
  if (msg) {
    wchar16 b[256];
    DWORD n = len && len < 255 ? len : (DWORD)wstrlen16(msg);
    if (n > 255) n = 255;
    memcpy(b, msg, (size_t)n * 2);
    b[n] = 0;
    s = wdup16to8(b);
  }
  wlogx("RoOriginateErrorW ", (uint64_t)(uint32_t)hr);
  if (s) {
    wlog("  ", s);
    k_free(s);
  }
  return 1;
}
/* excecao do C#/WinRT a caminho do nativo: a mensagem vai para a serial */
static WINAPI BOOL RoOriginateLanguageException(long hr, void* msg, void* unk) {
  char* s = msg ? whstring8(msg) : 0;
  (void)unk;
  wlogx("RoOriginateLanguageException ", (uint64_t)(uint32_t)hr);
  if (s && s[0]) wlog("  ", s);
  k_free(s);
  return 1;
}
static WINAPI BOOL RoTransformError(long oldhr, long newhr, void* msg) {
  (void)oldhr; (void)msg;
  return newhr < 0;
}
static WINAPI BOOL RoTransformErrorW(long oldhr, long newhr, DWORD len, const wchar16* msg) {
  (void)oldhr; (void)len; (void)msg;
  return newhr < 0;
}
static WINAPI void RoClearError(void) {}
static WINAPI long RoCaptureErrorContext(long hr) {
  (void)hr;
  return S_OK_;
}
static WINAPI long RoReportUnhandledError(void* info) {
  (void)info;
  wlog("RoReportUnhandledError", "");
  return S_OK_;
}
static WINAPI long RoGetMatchingRestrictedErrorInfo(long hr, void** out) {
  (void)hr;
  if (out) *out = 0;
  return S_FALSE_;
}
static WINAPI DWORD GetPackageGraphRevisionId(void) { return 1; }
static WINAPI long RtlDisownModuleHeapAllocation(HANDLE heap, void* p) {
  (void)heap; (void)p;
  return 0;
}
static WINAPI uint8_t RtlDllShutdownInProgress(void) { return 0; }
static WINAPI long CoRegisterClassObject(const void* clsid, void* unk, DWORD ctx, DWORD fl, DWORD* cookie) {
  static volatile DWORD next = 1;
  (void)clsid; (void)unk; (void)ctx; (void)fl;
  if (cookie) *cookie = __sync_fetch_and_add(&next, 1);
  return S_OK_;
}
static WINAPI long CoRevokeClassObject(DWORD cookie) {
  (void)cookie;
  return S_OK_;
}
static WINAPI long CoGetDefaultContext(int type, const void* iid, void** out) {
  (void)type; (void)iid;
  if (out) *out = 0;
  return (long)0x80004002; /* E_NOINTERFACE */
}
static WINAPI long RoGetMetaDataFile(void* name, void* disp, void** path, void** imp, uint32_t* tok) {
  (void)name; (void)disp;
  if (path) *path = 0;
  if (imp) *imp = 0;
  if (tok) *tok = 0;
  return (long)0x8000000F; /* RO_E_METADATA_NAME_NOT_FOUND */
}
static WINAPI long RoResolveNamespace(void* name, void* dir, DWORD n, void* paths, DWORD* nf, void** f, DWORD* ns,
                                      void** s) {
  (void)name; (void)dir; (void)n; (void)paths;
  if (nf) *nf = 0;
  if (f) *f = 0;
  if (ns) *ns = 0;
  if (s) *s = 0;
  return (long)0x8000000F;
}
static WINAPI long PowerRegisterForEffectivePowerModeNotifications(DWORD ver, void* cb, void* ctx, void** h) {
  (void)ver; (void)cb; (void)ctx;
  if (h) *h = 0;
  return E_NOTIMPL_;
}
static WINAPI long PowerUnregisterFromEffectivePowerModeNotifications(void* h) {
  (void)h;
  return S_OK_;
}
static WINAPI void* CertGetSubjectCertificateFromStore(void* store, DWORD enc, void* info) {
  (void)store; (void)enc; (void)info;
  wset_lasterr(0x80092004u); /* CRYPT_E_NOT_FOUND */
  return 0;
}

/* ---------- api-ms-win-crt-private / vcruntime ---------- */
static void* crt_malloc(size_t n) {
  API(f, "malloc", void* (WCDECL*)(size_t));
  return f ? f(n) : 0;
}
static void crt_free(void* p) {
  API(f, "free", void (WCDECL*)(void*));
  if (f) f(p);
}
static WCDECL void* u_malloc_base(size_t n) { return crt_malloc(n); }
static WCDECL void* u_calloc_base(size_t c, size_t n) {
  API(f, "calloc", void* (WCDECL*)(size_t, size_t));
  return f ? f(c, n) : 0;
}
static WCDECL void u_free_base(void* p) { crt_free(p); }
/* struct __std_exception_data { const char* what; bool do_free; } */
struct std_exc {
  const char* what;
  char do_free;
};
static WCDECL void u_std_exception_copy(const struct std_exc* from, struct std_exc* to) {
  if (from->do_free && from->what) {
    size_t n = strlen(from->what) + 1;
    char* s = (char*)crt_malloc(n);
    if (s) {
      memcpy(s, from->what, n);
      to->what = s;
      to->do_free = 1;
      return;
    }
  }
  to->what = from->what;
  to->do_free = 0;
}
static WCDECL void u_std_exception_destroy(struct std_exc* d) {
  if (d->do_free) crt_free((void*)d->what);
  d->what = 0;
  d->do_free = 0;
}
static WCDECL int u_lc_collate_cp_func(void) { return 0; }
static WCDECL int u_fdsign(float f) {
  uint32_t u;
  memcpy(&u, &f, 4);
  return (int)(u >> 31) ? 0x8000 : 0;
}
static WCDECL int u_dsign(double d) {
  uint64_t u;
  memcpy(&u, &d, 8);
  return (int)(u >> 63) ? 0x8000 : 0;
}
static WCDECL int u_wcsicmp_l(const wchar16* a, const wchar16* b, void* loc) {
  API(f, "_wcsicmp", int (WCDECL*)(const wchar16*, const wchar16*));
  (void)loc;
  return f ? f(a, b) : 0;
}

#define S(n) {#n, (void*)n}
#define N(name, fn) {name, (void*)fn}
const struct wine_sym winapp_syms[] = {
    S(CreateThreadpoolWork), S(SubmitThreadpoolWork), S(WaitForThreadpoolWorkCallbacks), S(CloseThreadpoolWork),
    S(TrySubmitThreadpoolCallback), S(CreateThreadpoolWait), S(SetThreadpoolWait), S(SetThreadpoolWaitEx),
    S(WaitForThreadpoolWaitCallbacks), S(CloseThreadpoolWait), S(CreateThreadpool), S(CloseThreadpool),
    S(SetThreadpoolThreadMinimum), S(SetThreadpoolThreadMaximum), S(CreateThreadpoolCleanupGroup),
    S(CloseThreadpoolCleanupGroupMembers), S(CloseThreadpoolCleanupGroup), S(FreeLibraryWhenCallbackReturns),
    S(SetEventWhenCallbackReturns), S(GetCurrentPackageFamilyName), S(GetCurrentPackageInfo),
    S(GetCurrentApplicationUserModelId), S(GetCurrentPackageFullName), S(GetPackageFamilyName),
    S(GetPackagePathByFullName), S(GetCurrentPackageInfo2), S(GetCurrentPackageInfo3),
    S(GetCurrentPackagePath), S(GetCurrentPackagePath2), S(GetCurrentPackageId), S(GetPackageFullName),
    S(OpenPackageInfoByFullName), S(GetPackageInfo), S(ClosePackageInfo),
    S(FindPackagesByPackageFamily), S(PackageFamilyNameFromFullName), S(PackageIdFromFullName),
    S(VerifyPackageFamilyName), S(VerifyPackageFullName), S(TryCreatePackageDependency),
    S(DeletePackageDependency), S(AddPackageDependency), S(RemovePackageDependency),
    S(GetResolvedPackageFullNameForPackageDependency), S(GetIdForPackageDependencyContext), S(PathIsFileSpecW),
    S(PathCchRemoveFileSpec), S(SHCreateStreamOnFileEx), S(SHCreateStreamOnFileW), S(GetVolumeNameForVolumeMountPointW), S(RemoveDllDirectory),
    S(QueryActCtxW), S(RegOpenCurrentUser), S(RegSetKeyValueW), S(GetRestrictedErrorInfo), S(SetRestrictedErrorInfo),
    S(RoFailFastWithErrorContext), S(RoOriginateErrorW), S(RoOriginateLanguageException), S(RoTransformError),
    S(RoTransformErrorW), S(RoClearError), S(RoCaptureErrorContext), S(RoReportUnhandledError),
    S(RoGetMatchingRestrictedErrorInfo), S(GetPackageGraphRevisionId),
    S(RtlDisownModuleHeapAllocation), S(RtlDllShutdownInProgress), S(CoRegisterClassObject), S(CoRevokeClassObject), S(CoGetDefaultContext),
    S(RoGetMetaDataFile), S(RoResolveNamespace), S(PowerRegisterForEffectivePowerModeNotifications),
    S(PowerUnregisterFromEffectivePowerModeNotifications), S(CertGetSubjectCertificateFromStore),
    N("_malloc_base", u_malloc_base), N("_calloc_base", u_calloc_base), N("_free_base", u_free_base),
    N("__std_exception_copy", u_std_exception_copy), N("__std_exception_destroy", u_std_exception_destroy),
    N("___lc_collate_cp_func", u_lc_collate_cp_func), N("_fdsign", u_fdsign), N("_dsign", u_dsign),
    N("_ldsign", u_dsign), N("_wcsicmp_l", u_wcsicmp_l),
    {0, 0}};
