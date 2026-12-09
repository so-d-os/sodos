/*
 * wsvc.c - Servicos do Windows (advapi32: SCM) para o WINE de 64 bits.
 *
 * Um servico e um EXE do Windows comum: o StartServiceW abre o ImagePath
 * como um processo, que chama StartServiceCtrlDispatcherW; a ServiceMain roda
 * numa thread dele e o estado (SetServiceStatus) fica na tabela abaixo, na
 * .bss do WINE.DLL, que todos os processos dividem. O cadastro vai para o
 * registro, como no Windows (HKLM\SYSTEM\CurrentControlSet\Services), e vale
 * depois de reiniciar; nada e iniciado sozinho no boot.
 *
 * Fora: contas de usuario, dependencias, gatilhos, servicos dentro do
 * svchost e acoes de falha.
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"

#define ST_STOPPED 1
#define ST_START_PENDING 2
#define ST_STOP_PENDING 3
#define ST_RUNNING 4
#define SVC_NAME 64
#define SVC_MAGIC 0x43565357u
#define HKLM ((HANDLE)(uintptr_t)0xFFFFFFFF80000002ull)

struct svc_status { /* SERVICE_STATUS */
  DWORD type, state, accepted, exit, specific, checkpoint, hint;
};
struct wsvc {
  volatile int used;
  wchar16 name[SVC_NAME];
  struct svc_status st;
  DWORD pid;     /* do Windows */
  uint32_t kpid; /* do SODOS: o processo do servico */
  uint64_t t0;   /* quando o StartServiceW abriu o processo */
  void* handler;
  int handler_ex;
  void* hctx;
  volatile int seq; /* muda a cada novidade (futex do despachante) */
  volatile int ctl; /* pedido do ControlService; 0 = nenhum */
  volatile int ctl_done;
  int deleted;
};
#define SVC_MAX 32
static struct wsvc svcs[SVC_MAX];
static volatile int svc_lk;

/* ---------- registro ---------- */
#define FN(var, name, type) type var = (type)builtin_lookup(name)
typedef long(WINAPI* f_open)(HANDLE, const wchar16*, DWORD, DWORD, HANDLE*);
typedef long(WINAPI* f_create)(HANDLE, const wchar16*, DWORD, wchar16*, DWORD, DWORD, void*, HANDLE*, DWORD*);
typedef long(WINAPI* f_set)(HANDLE, const wchar16*, DWORD, DWORD, const void*, DWORD);
typedef long(WINAPI* f_get)(HANDLE, const wchar16*, DWORD*, DWORD*, void*, DWORD*);
typedef long(WINAPI* f_close)(HANDLE);
typedef long(WINAPI* f_del)(HANDLE, const wchar16*);
typedef DWORD(WINAPI* f_expand)(const wchar16*, wchar16*, DWORD);
typedef HANDLE(WINAPI* f_mk)(void*, size_t, void*, void*, DWORD, DWORD*);

static void w16(wchar16* d, const char* s) {
  while (*s) *d++ = (wchar16)(uint8_t)*s++;
  *d = 0;
}
static size_t key_path(wchar16* d, const wchar16* name) {
  size_t n;
  w16(d, "SYSTEM\\CurrentControlSet\\Services\\");
  n = wstrlen16(d);
  while (*name) d[n++] = *name++;
  d[n] = 0;
  return n;
}
static HANDLE svc_key(const wchar16* name, int create) {
  wchar16 path[160];
  HANDLE k = 0;
  if (wstrlen16(name) >= SVC_NAME) return 0;
  key_path(path, name);
  if (create) {
    FN(f, "RegCreateKeyExW", f_create);
    if (!f || f(HKLM, path, 0, 0, 0, 0xF003F, 0, &k, 0)) return 0;
  } else {
    FN(f, "RegOpenKeyExW", f_open);
    if (!f || f(HKLM, path, 0, 0xF003F, &k)) return 0;
  }
  return k;
}
static void key_close(HANDLE k) {
  FN(f, "RegCloseKey", f_close);
  if (f && k) f(k);
}
static void key_dword(HANDLE k, const char* name, DWORD v) {
  wchar16 n[32];
  FN(f, "RegSetValueExW", f_set);
  w16(n, name);
  if (f) f(k, n, 0, 4, &v, 4);
}
static void key_text(HANDLE k, const char* name, const wchar16* s, DWORD type) {
  wchar16 n[32];
  FN(f, "RegSetValueExW", f_set);
  w16(n, name);
  if (f && s) f(k, n, 0, type, s, (DWORD)(wstrlen16(s) + 1) * 2);
}
static DWORD key_get_dword(HANDLE k, const char* name, DWORD def) {
  wchar16 n[32];
  DWORD v = 0, cb = 4, t = 0;
  FN(f, "RegQueryValueExW", f_get);
  w16(n, name);
  return f && !f(k, n, 0, &t, &v, &cb) && t == 4 ? v : def;
}
/* texto do valor em memoria nova (k_free); 0 = nao tem */
static wchar16* key_get_text(HANDLE k, const char* name) {
  wchar16 n[32];
  wchar16* s;
  DWORD cb = 0, t = 0;
  FN(f, "RegQueryValueExW", f_get);
  w16(n, name);
  if (!f || f(k, n, 0, &t, 0, &cb) || !cb || cb > 65536) return 0;
  s = (wchar16*)wzalloc(cb + 2);
  if (s && f(k, n, 0, &t, s, &cb)) {
    k_free(s);
    s = 0;
  }
  return s;
}

/* ---------- tabela ---------- */
static wchar16 low16(wchar16 c) { return c >= 'A' && c <= 'Z' ? (wchar16)(c + 32) : c; }
static int same16(const wchar16* a, const wchar16* b) {
  while (*a && low16(*a) == low16(*b)) a++, b++;
  return !*a && !*b;
}
static void log_svc(const char* what, const wchar16* name) {
  char t[SVC_NAME];
  int i = 0;
  for (; name[i] && i < SVC_NAME - 1; i++) t[i] = (char)name[i];
  t[i] = 0;
  wlog(what, t);
}
static void poke(struct wsvc* s) {
  __sync_add_and_fetch(&s->seq, 1);
  k_futex_wake(&s->seq, -1);
}
static struct wsvc* svc_slot(const wchar16* name, int create) {
  struct wsvc* s = 0;
  int i;
  if (!name || !*name || wstrlen16(name) >= SVC_NAME) return 0;
  wglock(&svc_lk);
  for (i = 0; i < SVC_MAX && !s; i++)
    if (svcs[i].used && same16(svcs[i].name, name)) s = &svcs[i];
  for (i = 0; i < SVC_MAX && !s && create; i++)
    if (!svcs[i].used) {
      s = &svcs[i];
      memset((void*)s, 0, sizeof(*s));
      memcpy(s->name, name, (wstrlen16(name) + 1) * 2);
      s->st.type = 0x10;
      s->st.state = ST_STOPPED;
      s->st.exit = 1077; /* ERROR_SERVICE_NEVER_STARTED */
      s->used = 1;
    }
  wgunlock(&svc_lk);
  return s;
}
static HANDLE svc_handle(struct wsvc* s) {
  struct wobj* o = wobj_new(OBJ_MISC);
  if (!o) return 0;
  o->u1 = SVC_MAGIC;
  o->u2 = (uint64_t)(s - svcs);
  return wh_new(o);
}
static struct wsvc* svc_of(HANDLE h) {
  struct wobj* o = wh_get(h, OBJ_MISC);
  if (!o || o->u1 != SVC_MAGIC || o->u2 >= SVC_MAX || !svcs[o->u2].used) {
    wset_lasterr(ERROR_INVALID_HANDLE);
    return 0;
  }
  return &svcs[o->u2];
}
/* util.c, wine_pid_gone: o processo acabou (o kernel chama; sem wp()) */
void wsvc_pid_gone(uint32_t kpid) {
  int i;
  for (i = 0; i < SVC_MAX; i++)
    if (svcs[i].used && svcs[i].kpid == kpid) {
      svcs[i].kpid = 0;
      svcs[i].pid = 0;
      svcs[i].handler = 0;
      if (svcs[i].st.state != ST_STOPPED) {
        svcs[i].st.state = ST_STOPPED;
        svcs[i].st.exit = 1067; /* ERROR_PROCESS_ABORTED */
      }
      svcs[i].ctl = 0;
      svcs[i].ctl_done = 1;
      __sync_add_and_fetch(&svcs[i].seq, 1);
    }
}

/* ---------- cadastro ---------- */
static WINAPI HANDLE OpenServiceW(HANDLE scm, const wchar16* name, DWORD acc) {
  HANDLE k;
  (void)scm; (void)acc;
  k = name ? svc_key(name, 0) : 0;
  if (k) {
    wchar16* path = key_get_text(k, "ImagePath");
    struct wsvc* s = 0;
    key_close(k);
    if (path) {
      k_free(path);
      s = svc_slot(name, 1);
    }
    if (s) {
      s->deleted = 0;
      return svc_handle(s);
    }
  }
  wset_lasterr(1060); /* ERROR_SERVICE_DOES_NOT_EXIST */
  return 0;
}
static WINAPI HANDLE CreateServiceW(HANDLE scm, const wchar16* name, const wchar16* display, DWORD acc, DWORD type,
                                    DWORD start, DWORD err, const wchar16* path, const wchar16* group, DWORD* tag,
                                    const wchar16* deps, const wchar16* user, const wchar16* pass) {
  struct wsvc* s;
  HANDLE k, h;
  static const wchar16 system_[] = {'L', 'o', 'c', 'a', 'l', 'S', 'y', 's', 't', 'e', 'm', 0};
  (void)group; (void)deps; (void)pass;
  if (tag) *tag = 0;
  if (!name || !*name || !path || !*path || wstrlen16(name) >= SVC_NAME) {
    wset_lasterr(87);
    return 0;
  }
  h = OpenServiceW(scm, name, acc);
  if (h) {
    wh_close(h);
    wset_lasterr(1073); /* ERROR_SERVICE_EXISTS */
    return 0;
  }
  s = svc_slot(name, 1);
  k = s ? svc_key(name, 1) : 0;
  if (!k) {
    wset_lasterr(5);
    return 0;
  }
  key_dword(k, "Type", type);
  key_dword(k, "Start", start);
  key_dword(k, "ErrorControl", err);
  key_text(k, "ImagePath", path, 2);
  key_text(k, "DisplayName", display ? display : name, 1);
  key_text(k, "ObjectName", user ? user : system_, 1);
  key_close(k);
  s->st.type = type;
  s->deleted = 0;
  log_svc("servico criado: ", name);
  wset_lasterr(0);
  return svc_handle(s);
}
static WINAPI BOOL ChangeServiceConfigW(HANDLE h, DWORD type, DWORD start, DWORD err, const wchar16* path,
                                        const wchar16* group, DWORD* tag, const wchar16* deps, const wchar16* user,
                                        const wchar16* pass, const wchar16* display) {
  struct wsvc* s = svc_of(h);
  HANDLE k = s ? svc_key(s->name, 1) : 0;
  (void)group; (void)deps; (void)pass;
  if (!k) return 0;
  if (tag) *tag = 0;
  if (type != 0xFFFFFFFFu) key_dword(k, "Type", type);
  if (start != 0xFFFFFFFFu) key_dword(k, "Start", start);
  if (err != 0xFFFFFFFFu) key_dword(k, "ErrorControl", err);
  if (path) key_text(k, "ImagePath", path, 2);
  if (user) key_text(k, "ObjectName", user, 1);
  if (display) key_text(k, "DisplayName", display, 1);
  key_close(k);
  return 1;
}
/* descricao, acoes de falha, SID... : aceita e ignora */
static WINAPI BOOL ChangeServiceConfig2W(HANDLE h, DWORD level, void* info) {
  (void)level; (void)info;
  return svc_of(h) != 0;
}
static WINAPI BOOL QueryServiceConfig2W(HANDLE h, DWORD level, uint8_t* buf, DWORD n, DWORD* need) {
  (void)level;
  if (!svc_of(h)) return 0;
  if (need) *need = 64;
  if (!buf || n < 64) {
    wset_lasterr(ERROR_INSUFFICIENT_BUFFER);
    return 0;
  }
  memset(buf, 0, n);
  return 1;
}
struct svc_config { /* QUERY_SERVICE_CONFIGW */
  DWORD type, start, err;
  const wchar16 *path, *group;
  DWORD tag;
  const wchar16 *deps, *user, *display;
};
static WINAPI BOOL QueryServiceConfigW(HANDLE h, struct svc_config* c, DWORD n, DWORD* need) {
  struct wsvc* s = svc_of(h);
  HANDLE k = s ? svc_key(s->name, 0) : 0;
  wchar16* t[3] = {0, 0, 0};
  DWORD cb = sizeof(*c) + 4;
  BOOL ok = 0;
  int i;
  if (!k) return 0;
  t[0] = key_get_text(k, "ImagePath");
  t[1] = key_get_text(k, "ObjectName");
  t[2] = key_get_text(k, "DisplayName");
  for (i = 0; i < 3; i++) cb += t[i] ? (DWORD)(wstrlen16(t[i]) + 1) * 2 : 0;
  if (need) *need = cb;
  if (!c || n < cb) wset_lasterr(ERROR_INSUFFICIENT_BUFFER);
  else {
    wchar16* o = (wchar16*)(c + 1);
    const wchar16* empty = o;
    const wchar16* out[3];
    memset(c, 0, sizeof(*c));
    c->type = key_get_dword(k, "Type", 0x10);
    c->start = key_get_dword(k, "Start", 3);
    c->err = key_get_dword(k, "ErrorControl", 1);
    o[0] = o[1] = 0; /* vazio, e lista vazia de dependencias */
    o += 2;
    for (i = 0; i < 3; i++) {
      size_t len = t[i] ? wstrlen16(t[i]) + 1 : 0;
      out[i] = t[i] ? o : empty;
      if (len) memcpy(o, t[i], len * 2);
      o += len;
    }
    c->path = out[0];
    c->user = out[1];
    c->display = out[2];
    c->group = c->deps = empty;
    ok = 1;
  }
  for (i = 0; i < 3; i++)
    if (t[i]) k_free(t[i]);
  key_close(k);
  return ok;
}
static WINAPI BOOL DeleteService(HANDLE h) {
  struct wsvc* s = svc_of(h);
  wchar16 path[160];
  FN(f, "RegDeleteTreeW", f_del);
  FN(g, "RegDeleteKeyW", f_del);
  if (!s) return 0;
  key_path(path, s->name);
  if (f) f(HKLM, path);
  if (g) g(HKLM, path);
  s->deleted = 1;
  log_svc("servico apagado: ", s->name);
  return 1;
}
static WINAPI BOOL SetServiceObjectSecurity(HANDLE h, DWORD info, void* sd) {
  (void)info; (void)sd;
  return svc_of(h) != 0;
}
static WINAPI BOOL EnumDependentServicesW(HANDLE h, DWORD state, void* buf, DWORD n, DWORD* need, DWORD* count) {
  (void)state; (void)buf; (void)n;
  if (need) *need = 0;
  if (count) *count = 0;
  return svc_of(h) != 0;
}

/* ---------- estado e controle ---------- */
/* o processo abriu e nunca chegou ao despachante: 60 s */
static void check_start(struct wsvc* s) {
  if (s->st.state == ST_START_PENDING && !s->kpid && wnow_ms() - s->t0 > 60000) {
    s->st.state = ST_STOPPED;
    s->st.exit = 1053; /* ERROR_SERVICE_REQUEST_TIMEOUT */
  }
}
static WINAPI BOOL QueryServiceStatus(HANDLE h, struct svc_status* out) {
  struct wsvc* s = svc_of(h);
  if (!s || !out) return 0;
  check_start(s);
  *out = s->st;
  return 1;
}
static WINAPI BOOL QueryServiceStatusEx(HANDLE h, int level, void* buf, DWORD n, DWORD* need) {
  struct wsvc* s = svc_of(h);
  DWORD* d = (DWORD*)buf;
  (void)level;
  if (!s) return 0;
  if (need) *need = 36; /* SERVICE_STATUS_PROCESS */
  if (!buf || n < 36) {
    wset_lasterr(ERROR_INSUFFICIENT_BUFFER);
    return 0;
  }
  check_start(s);
  memcpy(d, &s->st, 28);
  d[7] = s->st.state == ST_STOPPED ? 0 : s->pid;
  d[8] = 0;
  return 1;
}
static WINAPI BOOL StartServiceW(HANDLE h, DWORD argc, const wchar16** argv) {
  typedef BOOL(WINAPI * f_cp)(const wchar16*, wchar16*, void*, void*, BOOL, DWORD, void*, const wchar16*, void*, void*);
  struct wsvc* s = svc_of(h);
  uint8_t si[104];
  struct {
    HANDLE process, thread;
    DWORD pid, tid;
  } pi;
  HANDLE k;
  wchar16 *path, *cmd;
  BOOL ok;
  FN(cp, "CreateProcessW", f_cp);
  FN(expand, "ExpandEnvironmentStringsW", f_expand);
  (void)argc; (void)argv;
  if (!s || !cp) return 0;
  check_start(s);
  if (s->st.state != ST_STOPPED) {
    wset_lasterr(1056); /* ERROR_SERVICE_ALREADY_RUNNING */
    return 0;
  }
  k = svc_key(s->name, 0);
  path = k ? key_get_text(k, "ImagePath") : 0;
  if (k) s->st.type = key_get_dword(k, "Type", 0x10);
  key_close(k);
  cmd = path ? (wchar16*)wzalloc(2048) : 0;
  if (!cmd) {
    if (path) k_free(path);
    wset_lasterr(2);
    return 0;
  }
  if (!expand || !expand(path, cmd, 1024)) memcpy(cmd, path, (wstrlen16(path) + 1) * 2 < 2048 ? (wstrlen16(path) + 1) * 2 : 2046);
  k_free(path);
  memset(si, 0, sizeof(si));
  *(DWORD*)si = sizeof(si);
  memset(&pi, 0, sizeof(pi));
  s->st.state = ST_START_PENDING;
  s->st.accepted = 0;
  s->st.exit = s->st.specific = 0;
  s->st.checkpoint = 0;
  s->st.hint = 2000;
  s->pid = 0;
  s->kpid = 0;
  s->handler = 0;
  s->ctl = 0;
  s->t0 = wnow_ms();
  log_svc("servico: iniciando ", s->name);
  ok = cp(0, cmd, 0, 0, 0, 0, 0, 0, si, &pi);
  k_free(cmd);
  if (!ok) {
    s->st.state = ST_STOPPED;
    s->st.exit = wget_lasterr();
    return 0;
  }
  wh_close(pi.thread);
  wh_close(pi.process);
  return 1;
}
static WINAPI BOOL ControlService(HANDLE h, DWORD ctl, struct svc_status* out) {
  struct wsvc* s = svc_of(h);
  uint64_t t0 = wnow_ms();
  if (!s) return 0;
  if (s->st.state == ST_STOPPED || !s->kpid) {
    if (out) *out = s->st;
    wset_lasterr(1062); /* ERROR_SERVICE_NOT_ACTIVE */
    return 0;
  }
  if (ctl == 4) { /* INTERROGATE: o estado que ja temos */
    if (out) *out = s->st;
    return 1;
  }
  while (!__sync_bool_compare_and_swap(&s->ctl, 0, (int)ctl)) {
    if (wnow_ms() - t0 > 30000) {
      wset_lasterr(1053);
      return 0;
    }
    k_futex_wait(&s->seq, s->seq, 100);
  }
  s->ctl_done = 0;
  poke(s);
  while (!s->ctl_done) {
    if (wnow_ms() - t0 > 30000) {
      wset_lasterr(1053); /* ERROR_SERVICE_REQUEST_TIMEOUT */
      return 0;
    }
    k_futex_wait(&s->ctl_done, 0, 200);
  }
  if (out) *out = s->st;
  return 1;
}

/* ---------- dentro do servico ---------- */
static struct wsvc* by_kpid(const wchar16* name) {
  uint32_t me = wp()->kpid;
  int i;
  for (i = 0; i < SVC_MAX; i++)
    if (svcs[i].used && svcs[i].kpid == me && (!name || !*name || same16(svcs[i].name, name))) return &svcs[i];
  return 0;
}
static WINAPI BOOL SetServiceStatus(HANDLE h, const struct svc_status* st) {
  struct wsvc* s = svc_of(h);
  if (!s || !st) return 0;
  if (s->st.state != st->state) {
    log_svc("servico: estado novo de ", s->name);
    wlogx("  estado (1 parado, 2 iniciando, 3 parando, 4 rodando) ", st->state);
  }
  s->st = *st;
  poke(s);
  return 1;
}
static HANDLE set_handler(const wchar16* name, void* fn, void* ctx, int ex) {
  struct wsvc* s = by_kpid(name);
  if (!s) s = by_kpid(0); /* SERVICE_WIN32_OWN_PROCESS: o nome nao importa */
  if (!s) {
    wset_lasterr(1063);
    return 0;
  }
  s->handler = fn;
  s->hctx = ctx;
  s->handler_ex = ex;
  return svc_handle(s);
}
static WINAPI HANDLE RegisterServiceCtrlHandlerExW(const wchar16* name, void* fn, void* ctx) {
  return set_handler(name, fn, ctx, 1);
}
static WINAPI HANDLE RegisterServiceCtrlHandlerW(const wchar16* name, void* fn) { return set_handler(name, fn, 0, 0); }

struct svc_entry { /* SERVICE_TABLE_ENTRYW */
  wchar16* name;
  void(WINAPI* main)(DWORD, wchar16**);
};
struct svc_boot {
  void(WINAPI* main)(DWORD, wchar16**);
  wchar16* argv[2];
};
static WINAPI DWORD main_thread(void* arg) {
  struct svc_boot* b = (struct svc_boot*)arg;
  b->main(1, b->argv);
  return 0;
}
static WINAPI BOOL StartServiceCtrlDispatcherW(const struct svc_entry* tab) {
  struct wsvc* s = 0;
  struct svc_boot* b;
  HANDLE t;
  DWORD tid = 0;
  int i;
  FN(mk, "CreateThread", f_mk);
  if (!tab || !tab[0].name || !tab[0].main || !mk) {
    wset_lasterr(87);
    return 0;
  }
  /* o servico que espera este processo: o do nome ou, num processo so dele
   * (o nome na tabela pode ser vazio), o unico que esta iniciando */
  wglock(&svc_lk);
  for (i = 0; i < SVC_MAX && !s; i++)
    if (svcs[i].used && svcs[i].st.state == ST_START_PENDING && !svcs[i].kpid &&
        (!tab[0].name[0] || same16(svcs[i].name, tab[0].name)))
      s = &svcs[i];
  if (s) {
    s->kpid = wp()->kpid;
    s->pid = wp()->pid;
  }
  wgunlock(&svc_lk);
  if (!s) {
    wset_lasterr(1063); /* ERROR_FAILED_SERVICE_CONTROLLER_CONNECT: nao foi o SCM que abriu */
    return 0;
  }
  log_svc("servico: processo conectado: ", s->name);
  b = (struct svc_boot*)wzalloc(sizeof(*b));
  if (!b) return 0;
  b->main = tab[0].main;
  b->argv[0] = s->name;
  t = mk(0, 0, (void*)main_thread, b, 0, &tid);
  if (!t) return 0;
  wh_close(t);
  for (;;) {
    int q = s->seq;
    if (s->st.state == ST_STOPPED) break;
    if (s->ctl && s->handler) {
      DWORD ctl = (DWORD)s->ctl;
      if (s->handler_ex) ((DWORD(WINAPI*)(DWORD, DWORD, void*, void*))s->handler)(ctl, 0, 0, s->hctx);
      else ((void(WINAPI*)(DWORD))s->handler)(ctl);
      s->ctl = 0;
      s->ctl_done = 1;
      k_futex_wake(&s->ctl_done, -1);
      continue;
    }
    k_futex_wait(&s->seq, q, 500);
  }
  log_svc("servico: parou: ", s->name);
  s->kpid = 0;
  s->pid = 0;
  return 1;
}

#define S(n) {#n, (void*)n}
const struct wine_sym wsvc_syms[] = {
    S(OpenServiceW), S(CreateServiceW), S(ChangeServiceConfigW), S(ChangeServiceConfig2W), S(QueryServiceConfig2W),
    S(QueryServiceConfigW), S(DeleteService), S(SetServiceObjectSecurity), S(EnumDependentServicesW),
    S(QueryServiceStatus), S(QueryServiceStatusEx), S(StartServiceW), S(ControlService), S(SetServiceStatus),
    S(RegisterServiceCtrlHandlerExW), S(RegisterServiceCtrlHandlerW), S(StartServiceCtrlDispatcherW),
    {0, 0}};
