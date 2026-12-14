/*
 * proc.c - Processos filhos: CreateProcess e ShellExecute(Ex).
 *
 * Um programa novo no SODOS so nasce da tarefa principal (k_exec), aninhado:
 * ela roda o filho ate o fim e so entao volta. As threads do Windows pedem
 * aqui e a tarefa principal atende no laco de espera do main.c
 * (wspawn_world_service). Para o pai nada muda: ele recebe um handle de
 * processo, espera com WaitForSingleObject e le o codigo com
 * GetExitCodeProcess. O filho e outro processo Windows completo (pid do
 * SODOS, wproc e TEBs proprios) e herda a janela do pai no WIN.
 * Filhos do Windows e programas do SODOS nao prendem a tarefa principal: o
 * WIN abre cada um como tarefa propria (spawn_async). O programa do SODOS
 * vai num carregador (wsodos_job), que precisa do kernel com captura por
 * tarefa (k_capture_slots); sem ele, roda aninhado como antes.
 *
 * "runas" do ShellExecute e so um lancamento comum: no SODOS todo programa
 * ja e administrador.
 */
#include <so.h>
#include <string.h>
#include <stdio.h>
#include "wine_int.h"
struct inh_spec;
/* Linha do pedido: "\1nome\1 linha" quando o argv[0] que o pai pediu nao e o
 * programa (CreateProcess com lpApplicationName; o Bun roda o claude.exe com
 * argv0 "rg"). O programa sai do resto da linha; o filho recebe o nome como
 * argv[0]. Devolve o comeco do resto; *a0 = o nome (cortado no lugar) ou 0. */
static char* line_body(char* s, char** a0) {
  char* e;
  if (a0) *a0 = 0;
  if (!s || s[0] != '\1' || !(e = strchr(s + 1, '\1'))) return s;
  if (a0) {
    *e = 0;
    *a0 = s + 1;
  }
  return e + 1;
}
/* o mesmo, so para mostrar no log (sem cortar nada) */
static const char* line_shown(const char* s) {
  const char* e;
  if (!s || s[0] != '\1' || !(e = strchr(s + 1, '\1'))) return s;
  return e + 1;
}
static struct wobj** inh_snapshot(struct wproc* pp, const struct inh_spec* spec);
static void inh_drop(struct wobj** t);
const HANDLE* wattr_handles(const void* list, DWORD* count); /* procmisc.c */
/* o que o filho herda, decidido no CreateProcess (spawn passa adiante) */
struct inh_spec {
  int mode; /* 0 = nada, 1 = lista, 2 = tudo */
  const HANDLE* list;
  DWORD count;
  const uint8_t* res2; /* lpReserved2 do STARTUPINFO */
  DWORD res2n;
};

/* lpReserved2 (formato do CRT da Microsoft): int n; uint8_t marcas[n];
 * HANDLE h[n]. O libuv passa por ai os fds 3+ do filho; o Node usa o 3 como
 * canal IPC (fork, stdio "ipc") e, sem ele, o process.send dava "write EPIPE".
 * Os fds 0 a 2 ficam de fora: vao pelo hStd* de sempre. Copia com o tamanho
 * na frente (k_malloc_shared), ou 0 se nao ha fd 3+. */
#define RES2_MAX 256
static uint8_t* res2_copy(const uint8_t* b, DWORD n) {
  int cnt, i;
  uint32_t need;
  uint8_t* r;
  if (!b || n < 4) return 0;
  memcpy(&cnt, b, 4);
  if (cnt <= 3 || cnt > RES2_MAX) return 0;
  need = 4 + (uint32_t)cnt * (1 + (uint32_t)sizeof(HANDLE));
  if (n < need) return 0;
  r = (uint8_t*)k_malloc_shared(4 + need);
  if (!r) return 0;
  memcpy(r, &need, 4);
  memcpy(r + 4, b, need);
  for (i = 0; i < 3; i++) {
    r[8 + i] = 0;
    memset(r + 8 + cnt + i * sizeof(HANDLE), 0xFF, sizeof(HANDLE));
  }
  return r;
}
static void res2_drop(uint8_t** r) {
  if (*r) k_free_shared(*r);
  *r = 0;
}
/* no filho, com os handles ja herdados: tira os que nao tem objeto aqui */
static void res2_check(uint8_t* r) {
  int cnt, i;
  memcpy(&cnt, r + 4, 4);
  for (i = 3; i < cnt; i++) {
    uint8_t* hp = r + 8 + cnt + i * sizeof(HANDLE);
    HANDLE h;
    memcpy(&h, hp, sizeof(h));
    if ((r[8 + i] & 1) && wh_get(h, 0)) continue;
    r[8 + i] = 0;
    memset(hp, 0xFF, sizeof(HANDLE));
  }
}

/* std: hStdInput/Output/Error do STARTUPINFO (0 = sem). Vao para p->spawn_std
 * so depois de pegar a vez: antes, um CreateProcess de outra thread (o Claude
 * Code abre git, bash e "claude.exe --files" em paralelo) trocava os handles
 * do pedido que ainda esperava, e a saida do filho ia para o lugar errado. */
static int split_args(char* s, char** argv, int max);
static int is_explorer(const char* path);

/* O programa da linha, com pasta, nao existe: o CreateProcess do Windows
 * falha na hora (ERROR_FILE_NOT_FOUND). Aqui o pedido ia para o WIN, que
 * recusava depois ("nao e programa"), e o objeto de processo nunca terminava:
 * o Inno Setup esperava o firebird.exe para sempre (o Yes seguinte so
 * fechava o dialogo e o Exit Setup nao saia). Nome sem pasta fica como
 * antes (busca no PATH, git, explorer...). */
static int spawn_missing(const char* cmdline) {
  char* tmp = (char*)k_malloc((unsigned)strlen(cmdline) + 1);
  char* argv[2];
  char path[300];
  int r = 0;
  if (!tmp) return 0;
  strcpy(tmp, cmdline);
  if (split_args(line_body(tmp, 0), argv, 1) >= 1 && !is_explorer(argv[0]) &&
      (strchr(argv[0], '\\') || strchr(argv[0], '/') || strchr(argv[0], ':'))) {
    wpath(argv[0], path, (int)sizeof(path));
    wfile_materialize(path); /* EXE extraido para TEMP e guardado em RAM */
    if (k_fsize(path) < 0) {
      const char* b = strrchr(path, '\\');
      size_t n = strlen(path);
      r = 1;
      if (!strchr(b ? b : path, '.') && n + 4 < sizeof(path)) {
        strcpy(path + n, ".exe");
        wfile_materialize(path);
        if (k_fsize(path) >= 0) r = 0;
      }
      if (r) wlog("CreateProcess: o programa nao existe: ", path);
    }
  }
  k_free(tmp);
  return r;
}

static HANDLE spawn(const char* cmdline, DWORD* err, const struct inh_spec* spec, char* env, char* dir,
                    const HANDLE* std) {
  struct wproc* p = wp();
  struct wobj* o;
  HANDLE h;
  char* c;
  size_t n = strlen(cmdline) + 1;
  uint64_t t0 = wnow_ms();
  if (spawn_missing(cmdline)) {
    *err = ERROR_FILE_NOT_FOUND;
    if (env) k_free_shared(env);
    if (dir) k_free_shared(dir);
    return 0;
  }
  o = wobj_new(OBJ_PROCESS);
  c = (char*)k_malloc((unsigned)n);
  if (!o || !c) {
    *err = ERROR_NOT_ENOUGH_MEMORY;
    return 0;
  }
  memcpy(c, cmdline, n);
  o->refs = 1; /* a tarefa principal tambem usa o objeto */
  o->u2 = wnew_pid(); /* pid do filho, como o Windows devolve no CreateProcess */
  h = wh_new(o);
  /* um pedido por vez. CAS 0 -> 1: o test_and_set gravava 1 por cima de um
   * pedido ainda na fila (2) quando duas threads pediam ao mesmo tempo (o
   * Claude Code abre git, bash e claude.exe em paralelo); a tarefa principal
   * so atende o 2, o pedido sumia e todos esperavam os 60 s abaixo e saiam
   * com ERROR_NOT_SUPPORTED (ENOTSUP no uv_spawn; conversa sem carregar). */
  while (!__sync_bool_compare_and_swap(&p->spawn_req, 0, 1)) {
    if (wnow_ms() - t0 > 60000 || p->exit_req) {
      *err = ERROR_NOT_SUPPORTED;
      if (env) k_free_shared(env);
      if (dir) k_free_shared(dir);
      return 0;
    }
    k_thread_yield();
  }
  if (std) memcpy(p->spawn_std, std, sizeof(p->spawn_std));
  else memset(p->spawn_std, 0, sizeof(p->spawn_std));
  p->spawn_obj = o;
  p->spawn_cmd = c;
  /* ja aqui: o Chromium fecha handles do filho logo que o CreateProcess volta */
  p->spawn_inh = spec && spec->mode ? inh_snapshot(p, spec) : 0;
  p->spawn_env = env;
  p->spawn_dir = dir;
  p->spawn_res2 = spec && spec->mode ? res2_copy(spec->res2, spec->res2n) : 0;
  __sync_lock_test_and_set(&p->spawn_req, 2);
  k_futex_wake(&p->exit_req, -1);
  wlog("processo filho: ", line_shown(cmdline));
  return h;
}

/* "prog.exe" a "b c" d -> argv (regras do CRT da Microsoft, simplificadas). */
static int split_args(char* s, char** argv, int max) {
  int n = 0;
  while (*s && n < max) {
    char* d;
    int inq = 0;
    while (*s == ' ' || *s == '\t') s++;
    if (!*s) break;
    argv[n++] = d = s;
    while (*s && (inq || (*s != ' ' && *s != '\t'))) {
      if (*s == '\\' && s[1] == '"') {
        *d++ = '"';
        s += 2;
      } else if (*s == '"') {
        inq = !inq;
        s++;
      } else {
        *d++ = *s++;
      }
    }
    if (*s) s++;
    *d = 0;
  }
  return n;
}

/* ---------- explorer.exe interno ----------
 * Instaladores abrem o app instalado com "explorer.exe shell:AppsFolder\
 * <familia>!<app>" ou com o protocolo dele ("claude://"). O SODOS tem um
 * D:\EXPLORER.EXE proprio (outro programa), entao o WINE poe um marcador em
 * D:\WINE\SYSTEM32\EXPLORER.EXE (o PATH dos EXEs do Windows) e, ao rodar
 * esse caminho, resolve o pedido pelo AppxManifest.xml do pacote em
 * D:\WINE\APPS. */
const char* wine_dir(const char* rel);
const uint8_t* wfile_map(const char* path, uint64_t* size, void** tofree);
void wensure_dir(const char* path);

/* Dois lugares: SYSTEM32 (o PATH) e a raiz, que e o %windir%. O Claude Setup
 * abre o app com %windir%\explorer.exe, como no Windows (C:\Windows\explorer.exe);
 * sem o marcador ali, 12/12/2026: "GetFileAttributesEx D:\WINE\explorer.exe"
 * e o Claude instalado nao abria no fim. */
void wexplorer_stub(void) {
  static const char note[] = "explorer.exe interno do WINE.DLL do SODOS (marcador; nao e um programa)\r\n";
  static const char* const rel[2] = {"SYSTEM32\\EXPLORER.EXE", "EXPLORER.EXE"};
  char p[300];
  int i;
  for (i = 0; i < 2; i++) {
    strncpy(p, wine_dir(rel[i]), sizeof(p) - 1);
    p[sizeof(p) - 1] = 0;
    if (k_fsize(p) > 0) continue;
    if (i == 0) wensure_dir(wine_dir("SYSTEM32"));
    k_fsave(p, note, (int)sizeof(note) - 1);
  }
}

static int ends_ci(const char* s, const char* suf) {
  size_t a = strlen(s), b = strlen(suf);
  return a >= b && wstreq(s + a - b, suf);
}
static int is_explorer(const char* path) {
  const char* b = path;
  const char* q;
  for (q = path; *q; q++)
    if (*q == '\\' || *q == '/' || *q == ':') b = q + 1;
  return wstreq(b, "explorer.exe") || wstreq(b, "explorer");
}
/* mais abaixo: o Explorer do SODOS mostra pastas e arquivos */
static void shell_request(char kind, const char* path);
static int explorer_args_path(const char* a, char* out, int max);

/* valor do atributo attr dentro da tag que comeca em t */
static int tag_attr(const char* t, const char* attr, char* out, int max) {
  const char* end = strchr(t, '>');
  size_t n = strlen(attr);
  const char* q;
  for (q = t + 1; end && q < end; q++)
    if ((q[-1] == ' ' || q[-1] == '\n' || q[-1] == '\t') && strncmp(q, attr, n) == 0 && q[n] == '=' &&
        q[n + 1] == '"') {
      int i = 0;
      q += n + 2;
      while (*q && *q != '"' && i < max - 1) out[i++] = *q++;
      out[i] = 0;
      return 1;
    }
  return 0;
}

/* Le o manifesto de dir e acha o executavel do app (id) ou, com proto, do app
 * que declara o protocolo. Grava o caminho completo em out. */
static int manifest_exe(const char* dir, const char* id, const char* proto, char* out, int max) {
  char man[300], exe[200], cur_id[100];
  const char* x;
  const char* t;
  uint64_t size = 0;
  void* mem = 0;
  char* buf;
  int ok = 0;
  strncpy(man, dir, sizeof(man) - 20);
  man[sizeof(man) - 20] = 0;
  strcat(man, "\\AppxManifest.xml");
  x = (const char*)wfile_map(man, &size, &mem);
  if (!x || !size) return 0;
  buf = (char*)k_malloc((unsigned)size + 1);
  if (!buf) {
    if (mem) k_free(mem);
    return 0;
  }
  memcpy(buf, x, (size_t)size);
  buf[size] = 0;
  if (mem) k_free(mem);
  exe[0] = cur_id[0] = 0;
  for (t = buf; (t = strchr(t, '<')) != 0; t++) {
    if (strncmp(t, "<Application ", 13) == 0) {
      cur_id[0] = exe[0] = 0;
      tag_attr(t, "Id", cur_id, sizeof(cur_id));
      tag_attr(t, "Executable", exe, sizeof(exe));
      if (id && wstreq(cur_id, id) && exe[0]) {
        ok = 1;
        break;
      }
    } else if (proto && strncmp(t, "<uap:Protocol ", 14) == 0) {
      char nm[64];
      if (tag_attr(t, "Name", nm, sizeof(nm)) && wstreq(nm, proto) && exe[0]) {
        ok = 1;
        break;
      }
    }
  }
  if (ok) {
    strncpy(out, dir, (size_t)max - 1);
    out[max - 1] = 0;
    strncat(out, "\\", (size_t)max - strlen(out) - 1);
    strncat(out, exe, (size_t)max - strlen(out) - 1);
  }
  k_free(buf);
  return ok;
}

struct find_w {
  DWORD attr;
  uint8_t times[24];
  DWORD hi, lo, r0, r1;
  wchar16 name[260];
  wchar16 alt[14];
} __attribute__((packed));

/* Percorre D:\WINE\APPS; family = "Nome_publicador" (ou 0 = qualquer). */
static int find_app(const char* family, const char* id, const char* proto, char* out, int max) {
  typedef HANDLE(WINAPI * ff_fn)(const wchar16*, struct find_w*);
  typedef BOOL(WINAPI * fn_fn)(HANDLE, struct find_w*);
  typedef BOOL(WINAPI * fc_fn)(HANDLE);
  ff_fn ff = (ff_fn)builtin_lookup("FindFirstFileW");
  fn_fn fnx = (fn_fn)builtin_lookup("FindNextFileW");
  fc_fn fc = (fc_fn)builtin_lookup("FindClose");
  char pat[300], apps[260], name[64], suf[40];
  const char* us = family ? strrchr(family, '_') : 0;
  wchar16* wp;
  struct find_w fd;
  HANDLE h;
  int found = 0;
  if (!ff || !fnx || !fc) return 0;
  name[0] = suf[0] = 0;
  if (us) {
    size_t n = (size_t)(us - family);
    if (n >= sizeof(name)) n = sizeof(name) - 1;
    memcpy(name, family, n);
    name[n] = 0;
    strcpy(suf, "__");
    strncat(suf, us + 1, sizeof(suf) - 3);
  }
  strncpy(apps, wine_dir("APPS"), sizeof(apps) - 1);
  apps[sizeof(apps) - 1] = 0;
  strcpy(pat, apps);
  strcat(pat, "\\*");
  wp = wdup8to16(pat);
  h = wp ? ff(wp, &fd) : (HANDLE)(intptr_t)-1;
  k_free(wp);
  if (h == (HANDLE)(intptr_t)-1 || !h) return 0;
  do {
    char* dn = wdup16to8(fd.name);
    if (dn && dn[0] != '.' && (fd.attr & 0x10)) {
      int match = 1;
      if (us) {
        size_t k = strlen(name);
        match = strlen(dn) > k && dn[k] == '_' && ends_ci(dn, suf);
        if (match) {
          char c = dn[k];
          dn[k] = 0;
          match = wstreq(dn, name);
          dn[k] = c;
        }
      }
      if (match) {
        char dir[300];
        strcpy(dir, apps);
        strcat(dir, "\\");
        strncat(dir, dn, sizeof(dir) - strlen(dir) - 1);
        found = manifest_exe(dir, id, proto, out, max);
      }
    }
    k_free(dn);
  } while (!found && fnx(h, &fd));
  fc(h);
  return found;
}

/* argv do explorer.exe -> programa a rodar (0 = nada a fazer) */
static int explorer_target(int argc, char** argv, char* out, int max) {
  const char* a = argc > 1 ? argv[1] : "";
  if (strncmp(a, "shell:", 6) == 0 && (a[16] == '\\' || a[16] == '/')) {
    char fam[128];
    const char* bang = strchr(a + 17, '!');
    size_t n;
    if (!bang) return 0;
    n = (size_t)(bang - (a + 17));
    if (n >= sizeof(fam)) n = sizeof(fam) - 1;
    memcpy(fam, a + 17, n);
    fam[n] = 0;
    return find_app(fam, bang + 1, 0, out, max);
  }
  {
    const char* colon = strstr(a, "://");
    if (colon && colon > a && colon - a < 40) {
      char proto[48];
      size_t n = (size_t)(colon - a);
      memcpy(proto, a, n);
      proto[n] = 0;
      return find_app(0, 0, proto, out, max);
    }
  }
  return 0;
}

/* ---------- processos filhos em paralelo ----------
 * O WIN roda cada programa como tarefa propria (k_win_launch_arg). A linha de
 * comando completa fica nesta tabela (o WIN so carrega um argumento curto):
 * o filho comeca com "--wine-spawn=N", acha o registro N, troca pelo que o
 * pai pediu e herda os handles do pai nos mesmos numeros. Na saida, grava o
 * codigo no objeto de processo do pai e o acorda. Sem WIN no ar (ou com a
 * fila cheia por muito tempo), o filho roda aninhado como antes. */
/* Um lugar por filho vivo (o lugar so volta quando ele sai). Com 16 a tabela
 * enchia: o Claude Desktop deixa ~11 filhos abertos (crashpad, gpu, rede,
 * renderers, NodeService, audio, video) e cada sessao do Claude Code e mais
 * um claude.exe. O 17o rodava aninhado, sem os pipes de stdin/stdout, e o
 * claude.exe saia com 1 na hora ("Claude Code crashed"). */
#define SPAWN_MAX 64
struct spawnrec {
  volatile int used;
  int id;
  char* cmdline;            /* do pai */
  struct wobj* obj;         /* objeto de processo no pai */
  struct wproc* parent;     /* 0 quando o pai ja saiu */
  struct wproc* child;
  DWORD pid;                /* pid do filho, ja dado no CreateProcess */
  volatile int claimed;
  struct wobj** inh;        /* handles herdados, copiados no CreateProcess */
  char* env;                /* ambiente do filho (k_malloc_shared), 0 = padrao */
  uint32_t envlen;
  char* dir;                /* diretorio inicial (k_malloc_shared) */
  HANDLE std[3];            /* STARTF_USESTDHANDLES: stdin/out/err no filho */
  uint8_t* res2;            /* lpReserved2 (res2_copy) */
  int sodos;                /* filho e programa do SODOS: o carregador roda com k_exec_capture */
  uint32_t pkpid, ckpid;    /* pid do SODOS do pai e do filho (wspawn_pid_gone) */
  char longpath[300];       /* o EXE de verdade, se o WIN abriu o portador (launch_path) */
};

/* O Chromium fecha no pai, logo depois do CreateProcess, handles que so o
 * filho usa (o pipe do crashpad). Como o filho so os pega depois de carregar,
 * a lista e tirada ja no CreateProcess, com uma referencia em cada objeto. */
static struct wobj** inh_snapshot(struct wproc* pp, const struct inh_spec* spec) {
  struct wobj** t = (struct wobj**)k_malloc_shared(WHANDLE_MAX * sizeof(struct wobj*));
  int i;
  if (!t) return 0;
  memset(t, 0, WHANDLE_MAX * sizeof(struct wobj*));
  wlock();
  if (spec->mode == 1) {
    /* PROC_THREAD_ATTRIBUTE_HANDLE_LIST: so os handles da lista (o Windows
     * exige isso do Chromium; herdar tudo dividia ~1000 objetos e o filho
     * soltava memoria do pai: o heap do kernel corrompia) */
    DWORD k;
    for (k = 0; k < spec->count; k++) {
      uintptr_t v = (uintptr_t)spec->list[k];
      if (v >= 0x200 && !(v & 3) && (v - 0x200) / 4 < WHANDLE_MAX) {
        i = (int)((v - 0x200) / 4);
        t[i] = pp->handles[i];
      }
    }
  } else {
    /* menos os Jobs: o Node/libuv herda tudo (bInheritHandles) e o handle do
     * Job dele nao e herdavel no Windows; com ele no filho o Job nunca
     * fechava e o KILL_ON_JOB_CLOSE nao encerrava ninguem */
    for (i = 1; i < WHANDLE_MAX; i++)
      t[i] = pp->handles[i] && pp->handles[i]->type != OBJ_JOB ? pp->handles[i] : 0;
  }
  for (i = 1; i < WHANDLE_MAX; i++)
    if (t[i]) t[i]->refs++;
  wunlock();
  return t;
}
static void inh_drop(struct wobj** t) {
  int i;
  if (!t) return;
  for (i = 1; i < WHANDLE_MAX; i++)
    if (t[i]) wobj_unref(t[i]);
  k_free_shared(t);
}
static struct spawnrec spawns[SPAWN_MAX];
static volatile int spawn_lock, spawn_seq, pid_seq;

static void sp_lock(void) {
  wglock(&spawn_lock);
}
static void sp_unlock(void) { wgunlock(&spawn_lock); }

/* Pids do SODOS deste processo, do pai, do avo... (bashbox.c). */
int wspawn_kpids(uint32_t* v, int max) {
  struct wproc* p = wp();
  int n = 0, i, achou;
  if (max < 1) return 0;
  v[n++] = p->kpid;
  sp_lock();
  do {
    achou = 0;
    for (i = 0; i < SPAWN_MAX && n < max; i++) {
      struct spawnrec* r = &spawns[i];
      if (!r->used || !r->claimed || r->ckpid != v[n - 1] || !r->parent || !r->pkpid) continue;
      v[n++] = r->pkpid;
      achou = 1;
      break;
    }
  } while (achou && n < max);
  sp_unlock();
  return n;
}

DWORD wnew_pid(void) { return 0x100u + 4u * (DWORD)__sync_fetch_and_add(&pid_seq, 1); }

static int split_args(char* s, char** argv, int max);
static int wine_wants_async(void);

int wspawn_claim(int* argc, char*** argv) {
  /* do processo (o WINE.DLL e um so para todos: estatico aqui fazia o
   * segundo filho trocar o argv do primeiro) */
  char* line;
  char** av;
  struct wproc* p = wp();
  struct spawnrec* r = 0;
  const char* a;
  int id = 0, i, n;
  if (*argc < 2 || strncmp((*argv)[1], "--wine-spawn=", 13) != 0) return 0;
  for (a = (*argv)[1] + 13; *a >= '0' && *a <= '9'; a++) id = id * 10 + (*a - '0');
  sp_lock();
  for (i = 0; i < SPAWN_MAX; i++)
    if (spawns[i].used && spawns[i].id == id && !spawns[i].claimed) {
      r = &spawns[i];
      r->claimed = 1;
      r->child = p;
      r->ckpid = p->kpid;
      break;
    }
  line = r && r->parent ? (char*)k_malloc((unsigned)strlen(r->cmdline) + 1) : 0;
  if (line) strcpy(line, r->cmdline);
  sp_unlock();
  if (!r || !r->parent) {
    wlog("processo filho sem registro do pai (o pai desistiu): ", (*argv)[1]);
    return -1;
  }
  p->spawn_rec = r;
  p->pid = r->pid; /* o pid que o pai ja recebeu */
  /* ambiente e diretorio que o pai pediu (CreateProcess lpEnvironment /
   * lpCurrentDirectory): o Claude Desktop passa a configuracao e a sessao do
   * Claude Code por variaveis de ambiente */
  sp_lock();
  if (r->env) {
    p->envb = (char*)k_malloc(r->envlen ? r->envlen : 2);
    if (p->envb) {
      memcpy(p->envb, r->env, r->envlen);
      p->envlen = r->envlen;
    }
    k_free_shared(r->env);
    r->env = 0;
  }
  /* stdio do STARTUPINFO: os handles vieram herdados com o mesmo numero (o
   * Node/libuv passa pipes; sem isso o filho escrevia no console e o Claude
   * Code achava que estava num terminal: "--input-format requires --print") */
  memcpy(p->std, r->std, sizeof(p->std));
  if (r->dir) {
    strncpy(p->cwd, r->dir, sizeof(p->cwd) - 1);
    p->cwd[sizeof(p->cwd) - 1] = 0;
    k_free_shared(r->dir);
    r->dir = 0;
  }
  sp_unlock();
  *(uintptr_t*)(p->teb + TEB_PID) = p->pid;
  /* heranca: os handles do pai, nos mesmos numeros (o Chromium passa numeros
   * de handle na linha de comando) */
  {
    struct wobj** t = r->inh;
    r->inh = 0;
    if (t) {
      wlock();
      for (i = 1; i < WHANDLE_MAX; i++)
        if (t[i] && !p->handles[i]) { /* a referencia ja foi tomada */
          p->handles[i] = t[i];
          t[i] = 0;
        }
      wunlock();
      {
        int got = 0, miss = 0;
        for (i = 1; i < WHANDLE_MAX; i++) {
          if (t[i]) miss++;
          else if (p->handles[i]) got++;
        }
        wlogx("heranca: handles no filho ", (uint64_t)got);
        wlogx("heranca: slots ja ocupados ", (uint64_t)miss);
      }
      inh_drop(t); /* o que nao coube */
    }
  }
  /* stdio do STARTUPINFO que nao veio herdado (handle sem objeto aqui): volta
   * ao console. O utilitario do Electron (worker de git) recebia um numero
   * sem objeto e o Node parava em "open EINVAL". */
  for (i = 0; i < 3; i++)
    if (p->std[i] && !wh_get(p->std[i], 0)) {
      if (wine_debug) wlogx("stdio herdado sem objeto, volta ao console: ", (uint64_t)(uintptr_t)p->std[i]);
      p->std[i] = 0;
    }
  if (r->res2) {
    uint32_t n2;
    memcpy(&n2, r->res2, 4);
    p->res2 = (uint8_t*)k_malloc(4 + n2);
    if (p->res2) {
      memcpy(p->res2, r->res2, 4 + n2);
      res2_check(p->res2);
      wlogx("heranca: fds do CRT (lpReserved2), bytes ", n2);
    }
    res2_drop(&r->res2);
  }
  av = (char**)k_malloc(256 * sizeof(char*));
  if (!line || !av) {
    wlog("processo filho: sem memoria para a linha de comando", 0);
    return -1;
  }
  {
    char* a0;
    char* body = line_body(line, &a0); /* a0 aponta para dentro de line, que fica */
    n = split_args(body, av, 255);
    av[n] = 0;
    /* argv[0] do pai pode ser so o nome; o caminho real fica o que o WIN abriu
     * (o main.c carrega por ele). O nome pedido pelo pai, se outro, vai para
     * o argv[0] e a linha de comando que o programa ve. No carregador de um
     * programa do SODOS (r->sodos) o argv[0] fica o programa pedido: o EXE
     * que o WIN abriu e so o portador (wsodos_job). */
    if (n > 0 && !r->sodos) {
      char* real = r->longpath[0] ? (char*)k_malloc((unsigned)strlen(r->longpath) + 1) : 0;
      if (real) strcpy(real, r->longpath);
      av[0] = real ? real : (*argv)[0];
    }
    p->cmd_argv0 = a0 && a0[0] ? a0 : 0;
  }
  *argc = n;
  *argv = av;
  wlog("processo filho em paralelo: ", line_shown(r->cmdline));
  if (p->cmd_argv0) wlog("processo filho: argv[0] pedido pelo pai: ", p->cmd_argv0);
  return 1;
}

/* DuplicateHandle para um filho nosso (obj.c): o objeto entra na tabela do
 * filho (ou na lista que ele copia ao comecar), num numero alto para nao
 * colidir com os que ele mesmo abre. Devolve o numero no filho; 0 = nao e
 * filho deste processo. */
HANDLE wdup_to_child(struct wobj* proc, struct wobj* o) {
  struct spawnrec* r = 0;
  struct wproc* p = wp();
  uint64_t t0 = wnow_ms();
  int i, slot = -1;
  for (;;) {
    sp_lock();
    for (i = 0; i < SPAWN_MAX; i++)
      if (spawns[i].used && spawns[i].obj == proc) {
        r = &spawns[i];
        break;
      }
    if (r) break;
    sp_unlock();
    /* O CreateProcess volta antes de a tarefa principal registrar o filho
     * (spawn_async) e o Chromium duplica handles do Mojo para ele logo em
     * seguida: espera o registro enquanto o pedido deste filho esta na fila.
     * Sem isso o Network Service ficava sem os handles e era dado como morto. */
    if (!(p->spawn_req && p->spawn_obj == proc) || wnow_ms() - t0 > 5000) {
      if (wine_debug) wlog("DuplicateHandle: o processo destino nao e filho deste", "");
      return 0;
    }
    k_futex_wait(&p->exit_req, 0, 2);
  }
  wlock();
  if (r->child) { /* ja rodando: direto na tabela dele */
    for (i = WHANDLE_MAX - 1; i > WHANDLE_MAX / 2; i--)
      if (!r->child->handles[i]) {
        r->child->handles[i] = o;
        slot = i;
        break;
      }
  } else {
    if (!r->inh) {
      r->inh = (struct wobj**)k_malloc_shared(WHANDLE_MAX * sizeof(struct wobj*));
      if (r->inh) memset(r->inh, 0, WHANDLE_MAX * sizeof(struct wobj*));
    }
    if (r->inh)
      for (i = WHANDLE_MAX - 1; i > WHANDLE_MAX / 2; i--)
        if (!r->inh[i]) {
          r->inh[i] = o;
          slot = i;
          break;
        }
  }
  if (slot >= 0) o->refs++;
  wunlock();
  sp_unlock();
  return slot >= 0 ? (HANDLE)(uintptr_t)(0x200u + (unsigned)slot * 4u) : 0;
}

/* DuplicateHandle(processo filho, h, este processo): o broker do Mojo puxa os
 * handles que um filho manda (o filho nao consegue abrir o pai). Devolve o
 * objeto com uma referencia a mais (para a tabela de quem pede); close tira
 * o handle da tabela do filho (DUPLICATE_CLOSE_SOURCE). 0 = nao achou. */
struct wobj* wdup_from_child(struct wobj* proc, HANDLE h, int close) {
  struct spawnrec* r = 0;
  struct wobj* o = 0;
  uintptr_t v = (uintptr_t)h;
  int i, slot;
  if (v < 0x200u || (v & 3) || (v - 0x200u) / 4 >= WHANDLE_MAX) return 0;
  slot = (int)((v - 0x200u) / 4);
  sp_lock();
  for (i = 0; i < SPAWN_MAX; i++)
    if (spawns[i].used && spawns[i].obj == proc) {
      r = &spawns[i];
      break;
    }
  if (!r) {
    sp_unlock();
    return 0;
  }
  wlock();
  if (r->child) {
    o = r->child->handles[slot];
    if (o && close) r->child->handles[slot] = 0; /* a referencia passa para quem pede */
    else if (o) o->refs++;
  } else if (r->inh) {
    o = r->inh[slot];
    if (o && close) r->inh[slot] = 0;
    else if (o) o->refs++;
  }
  wunlock();
  sp_unlock();
  return o;
}

/* O pai do registro r foi embora: o filho fica orfao; se ainda nao subiu, o
 * registro sai (ele desiste ao subir). Com sp_lock. */
static void spawn_orphan(struct spawnrec* r) {
  r->parent = 0;
  if (!r->claimed) {
    inh_drop(r->inh);
    r->inh = 0;
    if (r->env) k_free_shared(r->env);
    if (r->dir) k_free_shared(r->dir);
    r->env = r->dir = 0; res2_drop(&r->res2);
    r->used = 0;
  }
}

void wspawn_exit(int code) {
  struct wproc* p = wp();
  struct spawnrec* r = p->spawn_rec;
  int i;
  sp_lock();
  if (r) {
    struct wproc* pp = r->parent;
    if (pp) {
      r->obj->exit_code = (DWORD)code;
      r->obj->exited = 1;
      wsignal_obj(r->obj); /* quem espera o processo no pai */
    }
    r->used = 0;
    p->spawn_rec = 0;
  }
  /* filhos deste processo ficam orfaos (o objeto do pai vai embora) */
  for (i = 0; i < SPAWN_MAX; i++)
    if (spawns[i].used && spawns[i].parent == p) spawn_orphan(&spawns[i]);
  sp_unlock();
}

/* Fim de um processo do SODOS que nao passou pelo wexit (KILL, encerrado pelo
 * fim de um Job, Ctrl+Backspace): util.c (wine_pid_gone). O registro dele
 * sai e o pai ve o fim (antes o WaitForSingleObject do pai esperava para
 * sempre); os filhos dele ficam orfaos. Com sp_lock. */
static void spawn_gone_locked(uint32_t kpid) {
  int i;
  for (i = 0; i < SPAWN_MAX; i++) {
    struct spawnrec* r = &spawns[i];
    if (!r->used) continue;
    if (r->claimed && r->ckpid == kpid) {
      if (r->parent && !r->obj->exited) {
        r->obj->exit_code = 1;
        r->obj->exited = 1;
        wsignal_obj(r->obj);
      }
      r->used = 0;
    } else if (r->pkpid == kpid && r->parent) {
      spawn_orphan(r);
    }
  }
}
/* Laco do WIN (wine_pid_gone): spawn_lock com prazo. Ocupada, o pid fica na
 * fila e sai no proximo fim de processo. */
static struct wgone spawn_gone;
void wspawn_pid_gone(uint32_t kpid) {
  uint32_t g;
  if (!wgone_add(&spawn_gone, kpid)) wlogx("spawn: fila de fim de processo cheia, pid ", kpid);
  if (!wglock_ms(&spawn_lock, WGONE_MS)) {
    wlogx("spawn: trava ocupada no fim do processo (fica para o proximo), pid ", kpid);
    return;
  }
  while ((g = wgone_next(&spawn_gone))) spawn_gone_locked(g);
  sp_unlock();
}

/* TerminateProcess de um filho nosso (objeto de processo do pai). Filho do
 * WINE em paralelo: pede o fim a tarefa principal dele (main.c sai do laco
 * com exit_req e faz o que o wexit faz, sem o detach das DLLs, como o
 * TerminateProcess do Windows). Filho que ainda nao comecou: o registro sai e
 * ele desiste ao subir. bash do Claude Code: o agente do WSL mata o comando.
 * Devolve 1 se o pedido foi feito (ou o processo ja tinha saido). */
int wbash_terminate_obj(struct wobj* o, DWORD code); /* bashbox.c */
static int is_bash_name(const char* path);
/* O bash do Claude Code quando e um programa do Windows (busybox-w32): cada
 * comando externo, pipe e subshell e um processo filho dele. O Claude Code
 * encerra so o bash.exe (tempo esgotado, Esc); no Windows ele derruba a
 * arvore com o taskkill, que aqui nao existe. Sem isto o "sleep 60" filho
 * seguia vivo com o pipe da saida aberto e o Claude Code esperava ate o fim.
 * Chamada com a trava dos registros. */
static int rec_is_bash(const struct spawnrec* r) {
  char tmp[300];
  const char* c = line_shown(r->cmdline);
  int i = 0, q = 0;
  if (!c) return 0;
  while (*c == ' ') c++;
  if (*c == '"') q = 1, c++;
  while (*c && i < (int)sizeof(tmp) - 1 && (q ? *c != '"' : *c != ' ')) tmp[i++] = *c++;
  tmp[i] = 0;
  return is_bash_name(tmp);
}
static void kill_tree_locked(struct wproc* parent, DWORD code, int depth) {
  int i;
  if (!parent || depth > 16) return;
  for (i = 0; i < SPAWN_MAX; i++) {
    struct wproc* c;
    if (!spawns[i].used || spawns[i].parent != parent) continue;
    c = spawns[i].child;
    if (!c) { /* ainda nao subiu: desiste ao subir */
      spawns[i].parent = 0;
      if (spawns[i].obj) {
        spawns[i].obj->exit_code = code;
        spawns[i].obj->exited = 1;
        wsignal_obj(spawns[i].obj);
      }
      spawn_orphan(&spawns[i]);
      continue;
    }
    kill_tree_locked(c, code, depth + 1);
    if (!c->exiting && !c->exit_req) {
      c->exit_code = (int)code;
      c->no_detach = 1;
      __sync_lock_test_and_set(&c->exit_req, 1);
      k_futex_wake(&c->exit_req, -1);
    }
  }
}
int wproc_terminate(struct wobj* o, DWORD code) {
  struct spawnrec* r = 0;
  int i, done = 0;
  if (!o || o->type != OBJ_PROCESS) return 0;
  if (wbash_terminate_obj(o, code)) return 1;
  if (o->exited) return 1;
  sp_lock();
  for (i = 0; i < SPAWN_MAX; i++)
    if (spawns[i].used && spawns[i].obj == o) {
      r = &spawns[i];
      break;
    }
  if (r && r->child) {
    struct wproc* c = r->child;
    if (!c->exiting && !c->exit_req) {
      c->exit_code = (int)code;
      c->no_detach = 1;
      __sync_lock_test_and_set(&c->exit_req, 1);
      k_futex_wake(&c->exit_req, -1);
    }
    /* depois do pedido ao bash: ele nao pode seguir para o proximo comando
     * quando o filho que ele esperava morre */
    if (rec_is_bash(r)) kill_tree_locked(c, code, 0);
    done = 1;
  } else if (r) { /* ainda nao subiu: sem registro, o filho sai sozinho */
    r->parent = 0;
    r->obj->exit_code = code;
    r->obj->exited = 1;
    wsignal_obj(r->obj);
    spawn_orphan(r);
    done = 1;
  }
  sp_unlock();
  return done;
}

/* Espera os processos pedidos com wproc_terminate sairem, ate wait_ms; quem
 * nao sair (tarefa principal presa, carregador de um programa do SODOS) e
 * encerrado pelo kernel, como o comando KILL. */
void wproc_terminate_wait(struct wobj** objs, int n, uint32_t wait_ms) {
  uint64_t t0 = wnow_ms();
  int i;
  for (;;) {
    volatile int z = 0;
    int live = 0;
    for (i = 0; i < n; i++)
      if (objs[i]->type == OBJ_PROCESS && !objs[i]->exited) live++;
    if (!live) return;
    if (wnow_ms() - t0 >= wait_ms) break;
    k_futex_wait(&z, 0, 20);
  }
  for (i = 0; i < n; i++) {
    uint32_t kpid = 0;
    int j;
    if (objs[i]->type != OBJ_PROCESS || objs[i]->exited) continue;
    sp_lock();
    for (j = 0; j < SPAWN_MAX; j++)
      if (spawns[j].used && spawns[j].obj == objs[i] && spawns[j].claimed) {
        kpid = spawns[j].ckpid;
        break;
      }
    sp_unlock();
    if (!kpid || kpid == wp()->kpid) continue;
    wlogx("processo nao saiu a tempo; encerrado pelo kernel, pid ", kpid);
    k_kill(kpid, 0);
    wspawn_pid_gone(kpid); /* se o kernel ainda nao avisou (ou avisou outra copia do WINE.DLL) */
  }
}

/* A tarefa do WIN guarda 79 letras do caminho (gui_task.path): um EXE mais
 * fundo era cortado e nao abria (o servico ClickToRunSvc do Office fica em
 * ...\\Common Files\\Microsoft Shared\\ClickToRun). O filho acha o programa pela
 * linha de comando do registro, nao por este caminho, entao serve qualquer
 * arquivo MZ/PE: um de mentira com o mesmo nome em /d////WINE////RUN. */
#define WIN_PATH_MAX 79
static const char* launch_path(const char* path, char* buf, int max) {
  const char* b = strrchr(path, '\\');
  char dir[80];
  if (strlen(path) <= WIN_PATH_MAX || !b) return path;
  strncpy(dir, wine_dir("RUN"), sizeof(dir) - 1);
  dir[sizeof(dir) - 1] = 0;
  if (strlen(dir) + strlen(b) > WIN_PATH_MAX) b = "\\WINSPAWN.EXE";
  if ((int)(strlen(dir) + strlen(b)) >= max) return path;
  strcpy(buf, dir);
  strcat(buf, b);
  if (k_fsize(buf) <= 0) {
    char h[512];
    memset(h, 0, sizeof(h));
    memcpy(h, "MZ", 2);
    h[0x3C] = 0x40;
    memcpy(h + 0x40, "PE\0\0\x64\x86", 6);
    if (k_fsave(buf, h, (int)sizeof(h)) < 0) return path;
  }
  wlog("processo filho: caminho longo, abre pelo portador ", buf);
  return buf;
}
/* Pede ao WIN para abrir o filho. 1 = iniciado em paralelo, 0 = nao deu. */
int k_win_launch_arg(const char* exe, const char* arg);
static int spawn_async(struct wproc* p, struct wobj* o, const char* path, const char* cmd, int sodos) {
  struct spawnrec* r = 0;
  char lbuf[100];
  const char* lpath;
  char arg[32];
  int i, id;
  uint64_t t0 = wnow_ms();
  sp_lock();
  for (i = 0; i < SPAWN_MAX; i++)
    if (!spawns[i].used) {
      r = &spawns[i];
      break;
    }
  if (!r) {
    sp_unlock();
    wlogx("processo filho: tabela de filhos em paralelo cheia (SPAWN_MAX), roda aninhado e sem pipes; vivos ",
          (uint64_t)SPAWN_MAX);
    return 0;
  }
  id = __sync_add_and_fetch(&spawn_seq, 1);
  memset(r, 0, sizeof(*r));
  r->used = 1;
  r->id = id;
  r->cmdline = (char*)cmd;
  r->obj = o;
  r->parent = p;
  r->pid = (DWORD)o->u2;
  r->sodos = sodos;
  r->pkpid = p->kpid;
  sp_unlock();
  r->inh = p->spawn_inh;
  p->spawn_inh = 0;
  r->env = p->spawn_env;
  p->spawn_env = 0;
  if (r->env) {
    memcpy(&r->envlen, r->env, 4);
    memmove(r->env, r->env + 4, r->envlen);
  }
  r->dir = p->spawn_dir;
  p->spawn_dir = 0;
  r->res2 = p->spawn_res2;
  p->spawn_res2 = 0;
  memcpy(r->std, p->spawn_std, sizeof(r->std));
  memset(p->spawn_std, 0, sizeof(p->spawn_std));
  if (r->inh) {
    int c = 0;
    for (i = 1; i < WHANDLE_MAX; i++)
      if (r->inh[i]) c++;
    wlogx("heranca: handles do pai copiados ", (uint64_t)c);
  }
  strcpy(arg, "--wine-spawn=");
  {
    char t[12];
    int k = 0, j = (int)strlen(arg), v = id;
    do {
      t[k++] = (char)('0' + v % 10);
      v /= 10;
    } while (v);
    while (k) arg[j++] = t[--k];
    arg[j] = 0;
  }
  lpath = launch_path(path, lbuf, (int)sizeof(lbuf));
  if (lpath != path && strlen(path) < sizeof(r->longpath)) strcpy(r->longpath, path);
  while (k_win_launch_arg(lpath, arg) != 0) {
    if (wnow_ms() - t0 > 3000) { /* WIN fora do ar ou fila presa */
      wlog("processo filho: o WIN nao aceitou abrir em 3 s, roda aninhado e sem pipes: ", path);
      sp_lock();
      inh_drop(r->inh);
      r->inh = 0;
      if (r->env) k_free_shared(r->env);
      if (r->dir) k_free_shared(r->dir);
      r->env = r->dir = 0; res2_drop(&r->res2);
      r->used = 0;
      sp_unlock();
      return 0;
    }
    k_futex_wait(&p->exit_req, 0, 20);
  }
  /* O WIN aceitou o pedido, mas ainda pode recusar o programa ("nao e
   * programa", sem memoria...): o filho nunca assume o registro e quem espera
   * o processo no pai ficava parado para sempre. Sem o filho em 20 s, o
   * registro sai (um filho atrasado desiste ao subir) e o processo termina
   * com erro. */
  t0 = wnow_ms();
  while (!r->claimed) {
    if (wnow_ms() - t0 > 20000 || p->exit_req) {
      int gone = 0;
      sp_lock();
      if (!r->claimed) {
        inh_drop(r->inh);
        r->inh = 0;
        if (r->env) k_free_shared(r->env);
        if (r->dir) k_free_shared(r->dir);
        r->env = r->dir = 0; res2_drop(&r->res2);
        r->used = 0;
        gone = 1;
      }
      sp_unlock();
      if (gone) {
        wlog("processo filho: o WIN nao abriu o programa em 20 s, conta como encerrado: ", path);
        wlock();
        o->exit_code = 1;
        o->exited = 1;
        wunlock();
        wsignal_obj(o);
        return 2; /* ja terminou: quem chamou so solta o pedido */
      }
      break;
    }
    k_futex_wait(&p->exit_req, 0, 20);
  }
  return 1;
}

/* ---------- programa do SODOS chamado por um programa do Windows ----------
 * O Claude Desktop procura git.exe no PATH (D:\WINE\BIN) e roda com pipes
 * no stdin/stdout. Se o arquivo e um programa do SODOS (SOX: o GIT.EXE do
 * SODOS copiado como D:\WINE\BIN\git.exe), roda aqui na tarefa principal
 * com k_exec_capture, na pasta pedida, e a saida vai inteira para o handle
 * de stdout do filho; o codigo de saida vira o do processo. Antes ia para o
 * WIN com "--wine-spawn=N" no lugar dos argumentos (WSL.EXE saia com 1). */
int k_exec_capture(const char* path, int argc, char** argv, char* out, int max, int* len);
static int is_sodos_exe(const char* path) {
  uint32_t m = 0;
  if (k_fread(path, 0, (char*)&m, 4) != 4) return 0;
  return m == 0x31584F53u || m == 0x32584F53u; /* SOX1 / SOX2 */
}
/* EXE do Windows de outra arquitetura (PE32 num WINE de 64 bits ou PE32+ no
 * WINE32): o registro do spawn em paralelo (spawns[]) e de cada WINE, e o
 * filho o procuraria na tabela do outro. O instalador do Firebird x64 (Inno,
 * 32 bits) esperava 20 s por instreg/instsvc/instclient de 64 bits e seguia
 * sem registrar o servidor. Esses rodam aninhados (k_exec), como antes. */
static int is_other_arch_exe(const char* path) {
  uint8_t h[64];
  uint32_t lf;
  uint16_t m = 0;
  if (k_fread(path, 0, (char*)h, 64) != 64 || h[0] != 'M' || h[1] != 'Z') return 0;
  memcpy(&lf, h + 0x3C, 4);
  if (lf > 0x10000 || k_fread(path, lf + 4, (char*)&m, 2) != 2) return 0;
#ifdef __i386__
  return m == 0x8664;
#else
  return m == 0x14C;
#endif
}
static struct wobj* spawn_std_obj(struct wproc* p, int i) {
  uintptr_t v = (uintptr_t)p->spawn_std[i];
  if (!v) return 0;
  if (p->spawn_inh && v >= 0x200 && !(v & 3) && (v - 0x200) / 4 < WHANDLE_MAX)
    return p->spawn_inh[(v - 0x200) / 4];
  return wh_get((HANDLE)v, 0);
}
static int is_git_exe(const char* path) {
  const char* b = path;
  const char* q;
  for (q = path; *q; q++)
    if (*q == '\\' || *q == '/' || *q == ':') b = q + 1;
  return (b[0] | 0x20) == 'g' && (b[1] | 0x20) == 'i' && (b[2] | 0x20) == 't' &&
         (b[3] == '.' || b[3] == 0);
}
/* bash.exe do Claude Code (o WSL.EXE do SODOS com esse nome): em vez da
 * tarefa principal, uma thread fala direto com a caixa do WSL (bashbox.c).
 * 1 = era o bash (*h ou *err prontos); 0 = segue pelo spawn de sempre. */
int wbash_wanted(void);
HANDLE wbash_start(int argc, char** argv, const char* dir, const HANDLE* std, DWORD* err);
static int is_bash_name(const char* path) {
  const char* b = path;
  const char* q;
  for (q = path; *q; q++)
    if (*q == '\\' || *q == '/' || *q == ':') b = q + 1;
  return wstreq(b, "bash.exe") || wstreq(b, "bash");
}
static int bash_route(const char* line, DWORD* err, const char* dir, const HANDLE* std, HANDLE* h) {
  char* c;
  char* argv[256];
  char path[300];
  int argc;
  static char ver_wine[] = "--version=wine";
  c = (char*)k_malloc((unsigned)strlen(line) + 1);
  if (!c) return 0;
  strcpy(c, line);
  argc = split_args(line_body(c, 0), argv, 255);
  if (argc < 1) {
    k_free(c);
    return 0;
  }
  argv[argc] = 0;
  wpath(argv[0], path, (int)sizeof(path));
  if (!is_bash_name(path)) {
    k_free(c);
    return 0;
  }
  if (!is_sodos_exe(path)) {
    /* bash.exe do Windows (busybox-w32): roda como qualquer EXE, sem a VM do
     * WSL. So o "--version" e respondido aqui: o Claude Code confere o shell
     * assim, com 1 s de prazo, e o ash do busybox nao tem essa opcao. */
    if (argc != 2 || strcmp(argv[1], "--version") != 0) {
      k_free(c);
      return 0;
    }
    argv[1] = ver_wine;
  } else if (!wbash_wanted()) {
    k_free(c);
    return 0;
  }
  *h = wbash_start(argc, argv, dir, std, err);
  k_free(c);
  return 1;
}

/* Roda o programa do SODOS na pasta dir com a saida capturada e entrega no
 * stdout so (pipe ou arquivo; 0 = console). Da tarefa principal do processo:
 * a do pai (aninhado) ou a do carregador (wsodos_job). */
static int sodos_capture(const char* path, int argc, char** argv, const char* dir, struct wobj* so,
                         HANDLE so_h) {
  char old[300];
  char* out;
  const int max = 4 << 20;
  int len = 0, rc;
  k_pwd(old, (int)sizeof(old));
  if (dir && dir[0]) k_chdir(dir);
  out = (char*)k_malloc((unsigned)max);
  if (!out) return 1;
  argv[0] = (char*)path;
  if (is_git_exe(path)) {
    /* o Claude Desktop passa ~20 "-c chave=valor" antes do comando do git e o
     * SODOS so leva 31 argumentos a um programa (o comando ficava de fora e
     * o git mostrava a ajuda): as configuracoes de uma vez so saem daqui.
     * So no git: no bash.exe "-c -l comando" e "-c env" sao o proprio pedido. */
    int k = 1, j, opts = 1;
    for (j = 1; j < argc; j++) {
      if (opts && strcmp(argv[j], "-c") == 0 && j + 1 < argc) {
        j++;
        continue;
      }
      if (argv[j][0] != '-') opts = 0; /* depois do comando: tudo fica */
      argv[k++] = argv[j];
    }
    argc = k;
    if (argc > 31) argc = 31;
  }
  rc = k_exec_capture(path, argc, argv, out, max, &len);
  k_chdir(old);
  if (len < 0) len = -len;
  if (rc <= -1000 && rc >= -1004) {
    wlog("programa do SODOS nao rodou: ", k_last_error());
    rc = 1;
  }
  if (wine_debug) {
    char b[24];
    snprintf(b, sizeof(b), "%d bytes, codigo %d", len, rc);
    wlog("programa do SODOS (saida no pipe): ", b);
  }
  if (rc != 0 && len > 0) {
    /* codigo de erro: o comeco da saida no log (bash do Claude Code etc.) */
    char b[260];
    int k = len < 255 ? len : 255;
    memcpy(b, out, (size_t)k);
    b[k] = 0;
    wlog("programa do SODOS saiu com erro, saida: ", b);
  }
  if (len > 0) {
    DWORD done = 0;
    if (so && so->type == OBJ_PIPE) wpipe_write(so, out, (DWORD)len, &done, 0);
    else if (!so) {
      /* sem stdout do pai (STARTUPINFO sem handles): vai ao console */
      if (so_h) wlogx("programa do SODOS: handle de stdout nao achado ", (uint64_t)(uintptr_t)so_h);
      wcon_write(out, (DWORD)len);
    } else if (so->type == OBJ_FILE) {
      /* Bash do Claude Code: stdout vai para tasks\*.output (arquivo) */
      if (!wfile_write(so, out, (DWORD)len, &done, 0)) wlog("programa do SODOS: escrita no arquivo de stdout falhou", "");
    } else {
      wlogx("programa do SODOS: stdout nao e pipe, tipo ", (uint64_t)so->type);
    }
  }
  k_free(out);
  return rc;
}

/* Aninhado, na tarefa principal do pai (sem WIN ou sem vaga para o carregador). */
static int run_sodos_child(struct wproc* p, const char* path, int argc, char** argv) {
  const char* dir = p->spawn_dir && p->spawn_dir[0] ? p->spawn_dir : p->cwd;
  return sodos_capture(path, argc, argv, dir, spawn_std_obj(p, 1), p->spawn_std[1]);
}

/* Carregador de um programa do SODOS (main.c, logo depois do wspawn_claim).
 * O pai nao roda mais o programa na tarefa principal dele, que ficava presa
 * ate o programa sair: todo outro CreateProcess (git, rg, outro bash)
 * esperava a vez e desistia em 60 s com ERROR_NOT_SUPPORTED. Agora o WIN
 * abre o EXE do pai como portador ("--wine-spawn=N"), este processo acha o
 * registro com r->sodos e roda o programa na tarefa principal dele, em
 * paralelo com os outros. O EXE portador nem e carregado. Nao volta. */
void wsodos_job(int argc, char** argv) {
  struct wproc* p = wp();
  char path[300];
  int rc;
  if (argc < 1) wexit(1);
  wpath(argv[0], path, (int)sizeof(path));
  wlog("carregador do programa do SODOS: ", path);
  rc = sodos_capture(path, argc, argv, p->cwd, p->std[1] ? wh_get(p->std[1], 0) : 0, p->std[1]);
  wlogx("carregador do programa do SODOS: codigo ", (uint32_t)rc);
  wexit(rc);
}
/* 1 se este processo e o carregador de um programa do SODOS */
int wsodos_is_job(void) {
  struct spawnrec* r = wp()->spawn_rec;
  return r && r->sodos;
}

/* O stdout/stdin/stderr do filho tem de chegar ao carregador mesmo com
 * bInheritHandles=FALSE: entram na lista herdada, no mesmo numero. */
static void inh_add_std(struct wproc* p) {
  int i;
  for (i = 0; i < 3; i++) {
    uintptr_t v = (uintptr_t)p->spawn_std[i];
    struct wobj* o;
    int slot;
    if (!v || v < 0x200 || (v & 3) || (v - 0x200) / 4 >= WHANDLE_MAX) continue;
    slot = (int)((v - 0x200) / 4);
    if (p->spawn_inh && p->spawn_inh[slot]) continue;
    o = wh_get((HANDLE)v, 0);
    if (!o) continue;
    if (!p->spawn_inh) {
      p->spawn_inh = (struct wobj**)k_malloc_shared(WHANDLE_MAX * sizeof(struct wobj*));
      if (!p->spawn_inh) return;
      memset(p->spawn_inh, 0, WHANDLE_MAX * sizeof(struct wobj*));
    }
    wlock();
    o->refs++;
    wunlock();
    p->spawn_inh[slot] = o;
  }
}

/* SET WINE_SODOS_SPAWN=0 volta o programa do SODOS a rodar aninhado no pai.
 * Kernel sem k_capture_slots tem uma captura de saida so para o sistema:
 * dois carregadores juntos misturariam a saida, entao fica aninhado.
 * SET WINE_SODOS_SPAWN=1 usa o carregador mesmo sem o export: um kernel com
 * a captura por tarefa posto no ar com TROCA /F fica com a tabela de exports
 * antiga (o /F copia o conteudo velho), e o k_capture_slots so aparece no
 * proximo boot. */
static int sodos_wants_async(void) {
  char v[4];
  if (k_getenv("WINE_SODOS_SPAWN", v, (int)sizeof(v)) > 0) {
    if (v[0] == '0') return 0;
    if (v[0] == '1') return 1;
  }
  return k_dl_sym(0, "k_capture_slots", 0) != 0;
}

/* Na tarefa principal do processo (main.c). */
void wspawn_world_service(void) {
  struct wproc* p = wp();
  struct wobj* o;
  char* cmd;
  char* argv[128];
  unsigned argv32[32];
  int argc, i, rc;
  if (p->spawn_req != 2) return;
  o = p->spawn_obj;
  cmd = p->spawn_cmd;
  char* whole = (char*)k_malloc((unsigned)strlen(cmd) + 1); /* split_args corta cmd */
  if (whole) strcpy(whole, cmd);
  /* o argv0 pedido ("\1rg\1") so vai ao filho do Windows em paralelo (whole) */
  argc = split_args(line_body(cmd, 0), argv, 127);
  if (argc < 1) {
    rc = -1;
  } else {
    char path[300];
    wpath(argv[0], path, (int)sizeof(path));
    { /* "...\bin\inkscape" sem extensao: o Windows tenta o .exe (o NSIS roda
       * assim o programa no fim da instalacao) */
      const char* b = strrchr(path, '\\');
      size_t n = strlen(path);
      if (!strchr(b ? b : path, '.') && n + 4 < sizeof(path) && k_fsize(path) < 0) {
        strcpy(path + n, ".exe");
        if (k_fsize(path) < 0) path[n] = 0;
      }
    }
    if (is_explorer(argv[0]) && !wstreq(path, "D:\\EXPLORER.EXE")) {
      /* explorer.exe do Windows: abre o app pedido, se ele estiver instalado */
      char target[300];
      if (explorer_target(argc, argv, target, (int)sizeof(target))) {
        wlog("explorer.exe: abrindo ", target);
        wpath(target, path, (int)sizeof(path));
        argc = 1;
      } else {
        /* pasta ou "/select,arquivo": o Explorer do SODOS mostra */
        char args[400], q[400];
        args[0] = 0;
        for (i = 1; i < argc; i++) {
          if (i > 1) strncat(args, " ", sizeof(args) - strlen(args) - 1);
          strncat(args, argv[i], sizeof(args) - strlen(args) - 1);
        }
        if (!explorer_args_path(args, q, (int)sizeof(q))) q[0] = 0;
        shell_request('S', q);
        path[0] = 0;
      }
    }
    if (!path[0]) {
      rc = 0;
    } else if (is_sodos_exe(path)) {
      wlog("processo filho do SODOS: ", whole ? line_shown(whole) : path);
      if (whole && wine_wants_async() && sodos_wants_async() && p->exe && p->exe->path[0]) {
        inh_add_std(p);
        /* o carregador e outra tarefa do WIN, com outra pasta: leva a do pai */
        if (!p->spawn_dir && p->cwd[0]) {
          p->spawn_dir = (char*)k_malloc_shared((uint32_t)strlen(p->cwd) + 1);
          if (p->spawn_dir) strcpy(p->spawn_dir, p->cwd);
        }
        int sa = spawn_async(p, o, p->exe->path, whole, 1);
        if (sa) {
          /* em paralelo: o carregador grava o codigo e acorda o pai ao sair */
          if (sa == 1) wlog("processo filho do SODOS em paralelo (carregador): ", path);
          else {
            k_free(cmd); /* o WIN nao abriu: o processo ja terminou */
            k_free(whole);
          }
          __sync_lock_release(&p->spawn_req);
          return;
        }
      }
      rc = run_sodos_child(p, path, argc, argv);
    } else if (whole && wine_wants_async() && !is_other_arch_exe(path) &&
               (rc = spawn_async(p, o, path, whole, 0)) != 0) {
      /* roda em paralelo: o filho grava o codigo e acorda o pai ao sair */
      if (rc == 1) wlog("processo filho iniciado em paralelo: ", path);
      else {
        k_free(cmd); /* o WIN nao abriu: o processo ja terminou */
        k_free(whole);
      }
      __sync_lock_release(&p->spawn_req);
      return; /* cmd fica com o registro ate o filho copiar */
    } else {
      /* o k_exec recebe o argv com ponteiros de 4 bytes (ABI antiga) */
      if (argc > 31) argc = 31;
      for (i = 0; i < argc; i++) argv32[i] = (unsigned)(uintptr_t)argv[i];
      argv32[0] = (unsigned)(uintptr_t)path;
      rc = k_exec(path, argc, (char**)argv32);
      if (rc <= -1000 && rc >= -1004) { /* MOD_ERR_*: nao carregou */
        wlog("processo filho nao rodou: ", k_last_error());
        rc = 1;
      }
    }
  }
  wlogx("processo filho terminou, codigo ", (uint32_t)rc);
  inh_drop(p->spawn_inh);
  p->spawn_inh = 0;
  if (p->spawn_env) k_free_shared(p->spawn_env);
  if (p->spawn_dir) k_free_shared(p->spawn_dir);
  p->spawn_env = p->spawn_dir = 0;
  res2_drop(&p->spawn_res2);
  k_free(cmd);
  k_free(whole);
  wlock();
  o->exit_code = (DWORD)rc;
  o->exited = 1;
  wunlock();
  __sync_lock_release(&p->spawn_req);
  wsignal_obj(o);
}

/* SET WINE_SPAWN=0 volta ao filho aninhado (o pai espera ele terminar) */
static int wine_wants_async(void) {
  char v[4];
  return !(k_getenv("WINE_SPAWN", v, (int)sizeof(v)) > 0 && v[0] == '0');
}

/* "git" e "D:\WINE\BIN\git.exe" sao o mesmo programa; "rg" e "claude.exe" nao:
 * compara o nome sem a pasta e sem o .exe, sem caixa. */
static int same_program(const char* x, const char* y) {
  const char* bx = x;
  const char* by = y;
  const char* q;
  size_t lx, ly, i;
  for (q = x; *q; q++)
    if (*q == '\\' || *q == '/' || *q == ':') bx = q + 1;
  for (q = y; *q; q++)
    if (*q == '\\' || *q == '/' || *q == ':') by = q + 1;
  lx = strlen(bx);
  ly = strlen(by);
  if (lx > 4 && wstreq(bx + lx - 4, ".exe")) lx -= 4;
  if (ly > 4 && wstreq(by + ly - 4, ".exe")) ly -= 4;
  if (lx != ly) return 0;
  for (i = 0; i < lx; i++) {
    char cx = bx[i], cy = by[i];
    if (cx >= 'A' && cx <= 'Z') cx = (char)(cx + 32);
    if (cy >= 'A' && cy <= 'Z') cy = (char)(cy + 32);
    if (cx != cy) return 0;
  }
  return 1;
}

static void append_quoted(char* out, size_t max, const char* s) {
  size_t o = strlen(out);
  int q = !*s || strchr(s, ' ') != 0;
  if (o && o < max - 1) out[o++] = ' ';
  if (q && o < max - 1) out[o++] = '"';
  for (; *s && o < max - 2; s++) out[o++] = *s;
  if (q && o < max - 1) out[o++] = '"';
  out[o] = 0;
}

struct process_info {
  HANDLE process, thread;
  DWORD pid, tid;
};
/* Programa com caminho relativo (".\Installer.exe", "bin\x.exe"): o Windows
 * resolve pela pasta atual do PAI (nao pelo lpCurrentDirectory). O SFX do
 * 7-Zip (instalador do Zoom, 05/12/26) faz SetCurrentDirectory na pasta que
 * extraiu e roda ".\Installer.exe"; aqui o caminho seguia relativo e dava
 * "o programa nao existe" (erro 2). Troca o argv[0] da linha pelo caminho
 * inteiro; nome sem barra fica como antes (busca no PATH). */
static void abs_program(char* line, size_t max) {
  struct wproc* p = wp();
  char* body = line[0] == '\1' && strchr(line + 1, '\1') ? strchr(line + 1, '\1') + 1 : line;
  char* t = body;
  char tok[300], full[600], np[600];
  const char* rest;
  size_t k, i;
  int q = 0;
  while (*t == ' ' || *t == '\t') t++;
  if (*t == '"') {
    q = 1;
    t++;
  }
  for (k = 0; t[k] && (q ? t[k] != '"' : (t[k] != ' ' && t[k] != '\t')); k++) {
  }
  if (k == 0 || k >= sizeof(tok)) return;
  memcpy(tok, t, k);
  tok[k] = 0;
  rest = t + k + (q && t[k] == '"' ? 1 : 0);
  if (strchr(tok, ':') || tok[0] == '\\' || tok[0] == '/' || !p->cwd[0]) return; /* ja absoluto */
  if (!strchr(tok, '\\') && !strchr(tok, '/')) return;                         /* so o nome: PATH */
  i = (tok[0] == '.' && (tok[1] == '\\' || tok[1] == '/')) ? 2 : 0;
  snprintf(full, sizeof(full), "%s%s%s", p->cwd, p->cwd[strlen(p->cwd) - 1] == '\\' ? "" : "\\", tok + i);
  wpath(full, np, (int)sizeof(np));
  {
    size_t pre = (size_t)(body - line), need = pre + strlen(np) + 3 + strlen(rest) + 1;
    char* tail;
    if (need > max) return;
    tail = (char*)k_malloc((unsigned)strlen(rest) + 1);
    if (!tail) return;
    strcpy(tail, rest);
    body[0] = 0;
    append_quoted(line, max, np);
    strncat(line, tail, max - strlen(line) - 1);
    k_free(tail);
  }
  if (wine_debug) wlog("CreateProcess: caminho relativo pela pasta atual: ", np);
}

static WINAPI BOOL CreateProcessW(const wchar16* app, wchar16* cmd, void* pa, void* ta, BOOL inh, DWORD fl,
                                  void* env, const wchar16* dir, void* si, struct process_info* pi) {
  /* ate 32 K, o limite do Windows (o renderer do Chromium passa de 1 K e os
   * handles do Mojo vem no fim da linha) */
  enum { LINE_MAX_ = 32768 };
  char* line = (char*)k_malloc(LINE_MAX_);
  char* a = app ? wdup16to8(app) : 0;
  char* c = cmd ? wdup16to8(cmd) : 0;
  DWORD err = 0;
  HANDLE h;
  struct inh_spec spec;
  (void)pa; (void)ta; (void)env; (void)dir;
  /* heranca: bInheritHandles=FALSE nada; STARTUPINFOEX com HANDLE_LIST so a
   * lista; sem lista, tudo (nao guardamos a marca HANDLE_FLAG_INHERIT) */
  spec.mode = inh ? 2 : 0;
  spec.list = 0;
  spec.count = 0;
  spec.res2 = 0;
  spec.res2n = 0;
  if (inh && si) { /* STARTUPINFO: cbReserved2 66 e lpReserved2 72 no x64; 50 e 52 no x86 */
    spec.res2 = *(const uint8_t* const*)((const uint8_t*)si + (sizeof(void*) == 8 ? 72 : 52));
    spec.res2n = *(const uint16_t*)((const uint8_t*)si + (sizeof(void*) == 8 ? 66 : 50));
  }
  if (inh && (fl & 0x80000u) && si) { /* EXTENDED_STARTUPINFO_PRESENT */
    const void* al = *(void* const*)((const uint8_t*)si + (sizeof(void*) == 8 ? 104 : 68)); /* lpAttributeList */
    spec.list = wattr_handles(al, &spec.count);
    if (spec.list) spec.mode = 1;
  }
  if (!line) {
    k_free(a);
    k_free(c);
    wset_lasterr(ERROR_NOT_ENOUGH_MEMORY);
    return 0;
  }
  line[0] = 0;
  if (c && a && a[0]) {
    /* lpApplicationName + linha: o programa e o do nome (o Node/libuv acha
     * "git" no PATH e passa D:\WINE\BIN\git.exe aqui, com "git" na linha);
     * a linha fica com o caminho no lugar do argv[0] */
    const char* rest = c;
    const char* t0;
    char a0[128];
    size_t k = 0;
    while (*rest == ' ' || *rest == '\t') rest++;
    if (*rest == '"') {
      rest++;
      t0 = rest;
      while (*rest && *rest != '"') rest++;
      k = (size_t)(rest - t0);
      if (*rest) rest++;
    } else {
      t0 = rest;
      while (*rest && *rest != ' ' && *rest != '\t') rest++;
      k = (size_t)(rest - t0);
    }
    /* argv[0] da linha que nao e o programa ("rg" com o claude.exe): vai na
     * frente para o filho (line_body). "git" com D:\WINE\BIN\git.exe e o
     * caminho entre aspas do proprio EXE nao mudam nada. */
    if (k > 0 && k < sizeof(a0)) {
      memcpy(a0, t0, k);
      a0[k] = 0;
      if (!strchr(a0, '\1') && !same_program(a0, a)) {
        line[0] = '\1';
        memcpy(line + 1, a0, k);
        line[k + 1] = '\1';
        line[k + 2] = 0;
      }
    }
    append_quoted(line, LINE_MAX_, a);
    strncat(line, rest, LINE_MAX_ - strlen(line) - 1);
  } else if (c) {
    strncpy(line, c, LINE_MAX_ - 1);
    line[LINE_MAX_ - 1] = 0;
  } else if (a) {
    append_quoted(line, LINE_MAX_, a);
  }
  k_free(a);
  k_free(c);
  if (line[0]) abs_program(line, LINE_MAX_);
  {
    char* envs = 0;
    char* dirs = 0;
    uint32_t elen = 0;
    if (env) {
      /* lpEnvironment: UTF-16 com CREATE_UNICODE_ENVIRONMENT, senao ANSI */
      if (fl & 0x400u) {
        const wchar16* w = (const wchar16*)env;
        size_t n = 0;
        while (w[n] || w[n + 1]) n++;
        n += 2;
        envs = (char*)k_malloc_shared((uint32_t)(n * 3 + 2));
        if (envs) {
          int m = wutf16_to_8(w, (int)n, envs, (int)(n * 3 + 2));
          elen = m > 0 ? (uint32_t)m : 0;
        }
      } else {
        const char* e = (const char*)env;
        size_t n = 0;
        while (e[n] || e[n + 1]) n++;
        n += 2;
        envs = (char*)k_malloc_shared((uint32_t)n);
        if (envs) {
          memcpy(envs, e, n);
          elen = (uint32_t)n;
        }
      }
      if (envs && wine_debug) wlogx("CreateProcess: ambiente do filho, bytes ", elen);
    } else {
      envs = wenv_snapshot(&elen); /* herda o do pai (0 = o padrao) */
    }
    if (envs) {
      /* o filho guarda o tamanho no fim do bloco (spawn_async copia) */
      char* t = (char*)k_malloc_shared(elen + 8);
      if (t) {
        memcpy(t, &elen, 4);
        memcpy(t + 4, envs, elen);
      }
      k_free_shared(envs);
      envs = t;
    }
    if (dir) {
      dirs = wdup16to8(dir);
      if (dirs) {
        char* s = (char*)k_malloc_shared((uint32_t)strlen(dirs) + 1);
        if (s) strcpy(s, dirs);
        k_free(dirs);
        dirs = s;
      }
    }
    HANDLE std[3] = {0, 0, 0};
    /* STARTUPINFO: dwFlags 60 e hStd* 80/88/96 no x64; 44 e 56/60/64 no x86 */
    const unsigned si_fl = sizeof(void*) == 8 ? 60 : 44, si_std = sizeof(void*) == 8 ? 80 : 56;
    if (si && (*(const DWORD*)((const uint8_t*)si + si_fl) & 0x100u)) { /* STARTF_USESTDHANDLES */
      std[0] = *(HANDLE const*)((const uint8_t*)si + si_std);
      std[1] = *(HANDLE const*)((const uint8_t*)si + si_std + sizeof(HANDLE));
      std[2] = *(HANDLE const*)((const uint8_t*)si + si_std + 2 * sizeof(HANDLE));
      if (wine_debug) wlogx("CreateProcess: stdio do filho, stdout ", (uint64_t)(uintptr_t)std[1]);
    }
    if (line[0] && bash_route(line, &err, dirs, std, &h)) {
      /* bash.exe do Claude Code: numa thread, sem a tarefa principal (bashbox.c) */
      if (envs) k_free_shared(envs);
      if (dirs) k_free_shared(dirs);
    } else {
      h = line[0] ? spawn(line, &err, &spec, envs, dirs, std) : 0;
    }
    if (!line[0]) {
      if (envs) k_free_shared(envs);
      if (dirs) k_free_shared(dirs);
    }
  }
  k_free(line);
  if (!h) {
    wlogx("CreateProcess falhou, erro ", err ? err : ERROR_FILE_NOT_FOUND);
    wset_lasterr(err ? err : ERROR_FILE_NOT_FOUND);
    return 0;
  }
  if (pi) {
    struct wobj* t = wobj_new(OBJ_PROCESS);
    pi->process = h;
    pi->thread = t ? wh_new(t) : 0;
    struct wobj* po = wh_get(h, OBJ_PROCESS);
    pi->pid = po && po->u2 ? (DWORD)po->u2 : 0x200;
    pi->tid = pi->pid + 4;
  }
  return 1;
}

static WINAPI BOOL CreateProcessA(const char* app, char* cmd, void* pa, void* ta, BOOL inh, DWORD fl, void* env,
                                  const char* dir, void* si, struct process_info* pi) {
  wchar16* a = app ? wdup8to16(app) : 0;
  wchar16* c = cmd ? wdup8to16(cmd) : 0;
  wchar16* d = dir ? wdup8to16(dir) : 0;
  BOOL r = CreateProcessW(a, c, pa, ta, inh, fl, env, d, si, pi);
  k_free(a);
  k_free(c);
  k_free(d);
  return r;
}

struct shexinfo {
  DWORD size, mask;
  HANDLE hwnd;
  const wchar16* verb;
  const wchar16* file;
  const wchar16* params;
  const wchar16* dir;
  int show;
  HANDLE inst;
  void* idlist;
  const wchar16* cls;
  HANDLE keyclass;
  DWORD hotkey;
  HANDLE icon;
  HANDLE process;
};
/* ---------- enderecos (ShellExecute de URL) ----------
 * O Claude abre o navegador para o login (e links). Quem abre programas no WIN
 * e a tarefa principal do processo (k_open_file e k_win_launch_arg recusam
 * threads), entao a thread so deixa o pedido aqui e wurl_world_service, no
 * laco do main.c, abre pelo "Abrir com" (LINKEXT.CFG, HTTP,HTTPS=programa);
 * sem associacao, SET WINEBROWSER. */
int k_open_file(const char* path);
int k_win_launch_arg(const char* exe, const char* arg);
static void wshell_world_service(void);
static char url_q[2048];
static struct wproc* url_owner;
static volatile int url_lock;
static int is_url(const char* f) {
  int i;
  for (i = 0; ((f[i] | 32) >= 'a' && (f[i] | 32) <= 'z') && i < 16; i++) {
  }
  return i >= 2 && f[i] == ':' && f[i + 1] == '/' && f[i + 2] == '/';
}
static void url_request(const char* f) {
  wglock(&url_lock);
  strncpy(url_q, f, sizeof(url_q) - 1);
  url_q[sizeof(url_q) - 1] = 0;
  url_owner = wp();
  wgunlock(&url_lock);
  wlog("ShellExecute: endereco para o navegador: ", f);
}
void wurl_world_service(void) {
  char u[2048];
  char b[264];
  int n;
  wshell_world_service();
  if (url_owner != wp() || !url_q[0]) return;
  wglock(&url_lock);
  strcpy(u, url_q);
  url_q[0] = 0;
  url_owner = 0;
  wgunlock(&url_lock);
  if (k_open_file(u) == 0) return; /* LINKEXT achou o programa */
  /* sem associacao: SET WINEBROWSER=programa (o navegador e configurado no
   * LINKEXT: SET LINKEXT=1 e HTTP,HTTPS=D:\FIREFOX\FIREFOX.EXE no LINKEXT.CFG) */
  n = k_getenv("WINEBROWSER", b, (int)sizeof(b));
  if (n <= 0 || n >= (int)sizeof(b)) b[0] = 0;
  if (!b[0]) {
    wsay("ShellExecute: sem navegador para o endereco (LINKEXT.CFG: HTTP,HTTPS=programa; SET LINKEXT=1): ", u);
    return;
  }
  if (k_win_launch_arg(b, u) != 0) wlog("ShellExecute: nao consegui abrir o navegador para ", u);
}

/* ---------- pastas e documentos (ShellExecute, explorer.exe, SHOpenFolder...)
 * Quem mostra pasta no SODOS e o EXPLORER.EXE: "EXPLORER pasta" abre a pasta
 * e "EXPLORER arquivo" abre a pasta dele com o arquivo marcado (como o
 * explorer /select do Windows). Documento (nao .exe) abre pelo "Abrir com"
 * (LINKEXT); sem programa associado, o Explorer mostra o arquivo. Como no
 * endereco, a thread so deixa o pedido e a tarefa principal abre. */
#define SHQ_N 8
struct shq {
  struct wproc* owner;
  char kind; /* 'S' mostrar no Explorer, 'O' abrir o documento */
  char path[400];
};
static struct shq sh_q[SHQ_N];
static volatile int sh_lock;
static int sh_tries;

static void shell_request(char kind, const char* path) {
  int i;
  wglock(&sh_lock);
  for (i = 0; i < SHQ_N; i++)
    if (!sh_q[i].owner) {
      sh_q[i].owner = wp();
      sh_q[i].kind = kind;
      strncpy(sh_q[i].path, path, sizeof(sh_q[i].path) - 1);
      sh_q[i].path[sizeof(sh_q[i].path) - 1] = 0;
      break;
    }
  wgunlock(&sh_lock);
  wlog(kind == 'O' ? "ShellExecute: abrir documento " : "Explorer: mostrar ", path);
}
void wshow_in_explorer(const char* path) {
  char p[400];
  wpath(path, p, (int)sizeof(p));
  if (p[0]) shell_request('S', p);
}

/* D:\EXPLORER.EXE; sem D: (pendrive), o da unidade do .EXE */
static int explorer_exe(char* out) {
  int d;
  strcpy(out, "D:\\EXPLORER.EXE");
  if (k_fsize(out) > 0) return 1;
  d = k_exe_drive();
  if (d) {
    out[0] = (char)d;
    if (k_fsize(out) > 0) return 1;
  }
  return 0;
}
/* 0 = aberto; -1 = o WIN tem um pedido na frente (tentar de novo); 1 = sem
 * EXPLORER.EXE. O WIN corta argumentos longos: vao num arquivo ("@Z:\...",
 * o Explorer le e apaga). */
static int explorer_launch(const char* path) {
  char exe[24], arg[48];
  const char* a = path;
  if (!explorer_exe(exe)) return 1;
  if (strlen(path) > 180) {
    static unsigned seq;
    snprintf(arg, sizeof(arg), "@Z:\\EXPL%u.TXT", (unsigned)(k_ms() % 100000u) * 10u + (++seq % 10u));
    if (k_fsave(arg + 1, path, (int)strlen(path)) < 0) return 1;
    a = arg;
  }
  if (k_win_launch_arg(exe, a) != 0) {
    if (a == arg) k_fdelete(arg + 1);
    return -1;
  }
  return 0;
}
/* Na tarefa principal (wurl_world_service, laco do main.c). */
static void wshell_world_service(void) {
  struct shq q;
  int i, rc;
  for (i = 0; i < SHQ_N; i++)
    if (sh_q[i].owner == wp()) break;
  if (i == SHQ_N) return;
  wglock(&sh_lock);
  q = sh_q[i];
  wgunlock(&sh_lock);
  if (q.kind == 'O' && k_open_file(q.path) == 0) {
    rc = 0; /* LINKEXT achou o programa */
  } else {
    if (q.kind == 'O') wlog("ShellExecute: sem programa associado; o Explorer mostra ", q.path);
    rc = explorer_launch(q.path);
  }
  if (rc < 0 && ++sh_tries < 150) return; /* o WIN esta ocupado: na proxima volta */
  if (rc) wlog("Explorer: nao consegui abrir ", q.path);
  sh_tries = 0;
  wglock(&sh_lock);
  sh_q[i].owner = 0;
  wgunlock(&sh_lock);
}

static int hexval(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if ((c | 32) >= 'a' && (c | 32) <= 'f') return (c | 32) - 'a' + 10;
  return -1;
}

/* Argumentos do explorer.exe do Windows -> pasta ou arquivo a mostrar:
 * "pasta", "/select,arquivo", "/e,pasta", "/n,/root,pasta"... com ou sem
 * aspas. 0 = nenhum caminho (abre o Explorer na pasta inicial). */
static int explorer_args_path(const char* a, char* out, int max) {
  char t[400];
  int n = 0;
  out[0] = 0;
  while (a && *a) {
    while (*a == ' ' || *a == ',' || *a == '\t') a++;
    if (*a == '/' && a[1] && a[1] != '/') {
      /* /select /e /n /root /separate: chave, o caminho vem depois */
      while (*a && *a != ',' && *a != ' ') a++;
      continue;
    }
    if (!*a) break;
    n = 0;
    if (*a == '"') {
      a++;
      while (*a && *a != '"' && n < (int)sizeof(t) - 1) t[n++] = *a++;
      if (*a == '"') a++;
    } else {
      while (*a && *a != ',' && n < (int)sizeof(t) - 1) t[n++] = *a++;
      while (n > 0 && t[n - 1] == ' ') n--;
    }
    t[n] = 0;
  }
  if (!n) return 0;
  if (strncmp(t, "file:///", 8) == 0) memmove(t, t + 8, strlen(t + 8) + 1);
  wpath(t, out, max);
  return out[0] != 0;
}

static WINAPI BOOL ShellExecuteExW(struct shexinfo* i) {
  char line[1024];
  char* f = i->file ? wdup16to8(i->file) : 0;
  char* par = i->params ? wdup16to8(i->params) : 0;
  DWORD err = 0;
  HANDLE h = 0;
  line[0] = 0;
  if (f) {
    char p[300];
    /* so programas; documentos/URLs ainda nao */
    size_t n = strlen(f);
    /* o Electron (shell.openExternal) manda a URL entre aspas: "https://..." */
    if (n >= 2 && f[0] == '"' && f[n - 1] == '"') {
      memmove(f, f + 1, n - 2);
      f[n - 2] = 0;
      n -= 2;
    }
    if (strncmp(f, "file:///", 8) == 0) {
      /* file:///C:/pasta%20x/arq -> C:\pasta x\arq (pasta ou documento) */
      char* r = f + 8;
      char* w = f;
      while (*r) {
        int h1 = r[0] == '%' ? hexval(r[1]) : -1, h2 = h1 >= 0 ? hexval(r[2]) : -1;
        if (h1 >= 0 && h2 >= 0) {
          *w++ = (char)(h1 * 16 + h2);
          r += 3;
        } else {
          *w++ = *r++;
        }
      }
      *w = 0;
      n = strlen(f);
    }
    wpath(f, p, (int)sizeof(p));
    if (is_url(f)) {
      url_request(f);
      k_free(f);
      k_free(par);
      i->inst = (HANDLE)(uintptr_t)42;
      if (i->mask & 0x40) i->process = 0;
      return 1;
    }
    if (is_explorer(f) || (wpath_kind(p) != 0 && !(n > 4 && wstreq(f + n - 4, ".exe")))) {
      /* pasta, documento ou "explorer.exe /select,arquivo": o Explorer do
       * SODOS (ou o programa associado ao documento). Verbos "open",
       * "explore", "opennew" e o padrao fazem o mesmo; "edit", "print" e o
       * "openas" tambem abrem pelo programa associado. */
      char q[400];
      int kind = wpath_kind(p);
      if (is_explorer(f)) {
        if (!explorer_args_path(par, q, (int)sizeof(q))) q[0] = 0;
        shell_request('S', q);
      } else {
        shell_request(kind == 2 ? 'S' : 'O', p);
      }
      k_free(f);
      k_free(par);
      i->inst = (HANDLE)(uintptr_t)42;
      if (i->mask & 0x40) i->process = 0;
      return 1;
    }
    if (n > 4 && wstreq(f + n - 4, ".exe") && k_fsize(p) > 0) {
      append_quoted(line, sizeof(line), f);
      if (par && *par) {
        strncat(line, " ", sizeof(line) - strlen(line) - 1);
        strncat(line, par, sizeof(line) - strlen(line) - 1);
      }
      /* "..\comercial\comercial.exe" (menu do Lucrativo, 05/12/26): o WIN
       * nao conhece a pasta atual do pai e recusava ("nao e programa").
       * Como no CreateProcess, o caminho relativo vai inteiro; e a pasta do
       * filho e o lpDirectory, como no Windows (sem ele, a do pai). */
      abs_program(line, sizeof(line));
      {
        char* dirs = 0;
        if (i->dir && i->dir[0]) {
          char d[300], dd[600];
          int m = wutf16_to_8(i->dir, -1, d, (int)sizeof(d) - 1);
          d[m > 0 ? m : 0] = 0;
          wpath(d, dd, (int)sizeof(dd));
          if (dd[0] && !strchr(dd, ':') && dd[0] != '\\' && wp()->cwd[0]) {
            char t[600];
            snprintf(t, sizeof(t), "%s\\%s", wp()->cwd, dd);
            wpath(t, dd, (int)sizeof(dd));
          }
          dirs = (char*)k_malloc_shared((uint32_t)strlen(dd) + 1);
          if (dirs) strcpy(dirs, dd);
        }
        h = spawn(line, &err, 0, 0, dirs, 0); /* ShellExecute: nada herdado */
      }
    } else {
      wlog("ShellExecute: nao e um programa (ignorado): ", f);
      err = ERROR_FILE_NOT_FOUND;
    }
  }
  k_free(f);
  k_free(par);
  if (!h) {
    i->inst = (HANDLE)(uintptr_t)2;
    if (i->mask & 0x40) i->process = 0;
    wset_lasterr(err ? err : ERROR_FILE_NOT_FOUND);
    return 0;
  }
  i->inst = (HANDLE)(uintptr_t)42;
  if (i->mask & 0x40) i->process = h; /* SEE_MASK_NOCLOSEPROCESS */
  else wh_close(h);
  return 1;
}
static WINAPI HANDLE ShellExecuteW(HANDLE w, const wchar16* verb, const wchar16* file, const wchar16* par,
                                   const wchar16* dir, int show) {
  struct shexinfo i;
  memset(&i, 0, sizeof(i));
  i.size = sizeof(i);
  i.hwnd = w;
  i.verb = verb;
  i.file = file;
  i.params = par;
  i.dir = dir;
  i.show = show;
  ShellExecuteExW(&i);
  return i.inst;
}
/* ---------- programa associado (FindExecutable, AssocQueryString) ----------
 * A mesma tabela do "Abrir com" do SODOS: PATHSODOS\LINKEXT.CFG
 * (drivers/linkext/linkext.c; "EXT[,EXT...]=programa"). Quem pergunta ao
 * Windows qual programa abre um .PDF recebe o que o Explorer e o ShellExecute
 * usam. Os visores do WIN (@NOTEPAD, @IMAGEM, @VIDEO) nao sao um .EXE: para
 * quem pergunta, sem associacao (o ShellExecute do arquivo abre assim mesmo). */
static char assoc_up(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }

/* "D:\X\NOME.pdf", ".pdf", "pdf" ou "https://..." -> "PDF" / "HTTPS" */
static int assoc_ext(const char* f, char* out, int max) {
  const char* dot = 0;
  const char* s = f;
  int i, n = 0;
  if (is_url(f)) {
    for (i = 0; f[i] != ':' && n < max - 1; i++) out[n++] = assoc_up(f[i]);
    out[n] = 0;
    return n;
  }
  for (i = 0; f[i]; i++) {
    if (f[i] == '\\' || f[i] == '/' || f[i] == ':') {
      dot = 0;
      s = f + i + 1;
    } else if (f[i] == '.') {
      dot = f + i + 1;
    }
  }
  if (!dot) {
    if (s != f) return 0; /* caminho sem extensao */
    dot = f;              /* so "pdf" */
  }
  for (i = 0; dot[i] && dot[i] != '"' && dot[i] != ' ' && n < max - 1; i++) out[n++] = assoc_up(dot[i]);
  out[n] = 0;
  return n;
}

/* A lista "JPG, .PNG,gif" (ate o '=') tem ext? */
static int assoc_list_has(const char* s, const char* end, const char* ext) {
  while (s < end) {
    const char* a;
    int k;
    while (s < end && (*s == ' ' || *s == '\t' || *s == ',' || *s == ';' || *s == '.')) s++;
    a = s;
    while (s < end && *s != ',' && *s != ';' && *s != ' ' && *s != '\t') s++;
    if (s == a) continue;
    for (k = 0; a + k < s && ext[k] && assoc_up(a[k]) == ext[k]; k++) {
    }
    if (a + k == s && !ext[k]) return 1;
  }
  return 0;
}

/* Programa (.EXE que existe) associado ao arquivo ou a extensao. 1 = achou. */
static int assoc_program(const char* file, char* out, int max) {
  char ext[24], dir[200], cfgf[240];
  char* cfg;
  char* p;
  int n, found = 0;
  out[0] = 0;
  if (!file || !assoc_ext(file, ext, (int)sizeof(ext))) return 0;
  if (k_getenv("PATHSODOS", dir, (int)sizeof(dir)) <= 0) strcpy(dir, "D:\\SODOS");
  n = (int)strlen(dir);
  if (n && dir[n - 1] == '\\') dir[n - 1] = 0;
  snprintf(cfgf, sizeof(cfgf), "%s\\LINKEXT.CFG", dir);
  n = k_fsize(cfgf);
  if (n <= 0) {
    strcpy(cfgf, "D:\\SODOS\\LINKEXT.CFG");
    n = k_fsize(cfgf);
  }
  if (n <= 0 || n > 65536) return 0;
  cfg = (char*)k_malloc((unsigned)n + 1);
  if (!cfg) return 0;
  if (k_fread(cfgf, 0, cfg, n) != n) {
    k_free(cfg);
    return 0;
  }
  cfg[n] = 0;
  p = cfg;
  while (*p && !found) {
    char* line = p;
    char* eq = 0;
    char* e;
    while (*p && *p != '\n') {
      if (!eq && *p == '=') eq = p;
      p++;
    }
    e = p;
    if (*p) p++;
    while (*line == ' ' || *line == '\t') line++;
    if (!eq || *line == ';' || *line == '#' || *line == '[') continue;
    if (!assoc_list_has(line, eq, ext)) continue;
    eq++;
    while (*eq == ' ' || *eq == '\t') eq++;
    while (e > eq && (e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t')) e--;
    if (e == eq || *eq == '@') break; /* vazio ou visor do WIN */
    *e = 0;
    if (eq[0] && eq[1] == ':') snprintf(out, (size_t)max, "%s", eq);
    else snprintf(out, (size_t)max, "%s\\%s", dir, eq[0] == '\\' ? eq + 1 : eq);
    found = k_fsize(out) > 0;
  }
  k_free(cfg);
  if (!found) out[0] = 0;
  return found;
}

/* > 32 = achou; 31 = SE_ERR_NOASSOC; 2 = sem nome */
static int find_executable(const char* file, char* out, int max) {
  size_t n;
  out[0] = 0;
  if (!file || !file[0]) return 2;
  n = strlen(file);
  if (n > 4 && wstreq(file + n - 4, ".exe")) {
    snprintf(out, (size_t)max, "%s", file);
    return 42;
  }
  if (!assoc_program(file, out, max)) {
    wlog("FindExecutable: sem programa no LINKEXT.CFG para ", file);
    return 31;
  }
  return 42;
}
static WINAPI HANDLE FindExecutableA(const char* file, const char* dir, char* result) {
  char exe[300];
  int rc = find_executable(file, exe, 260);
  (void)dir;
  if (result) strcpy(result, exe);
  return (HANDLE)(uintptr_t)rc;
}
static WINAPI HANDLE FindExecutableW(const wchar16* file, const wchar16* dir, wchar16* result) {
  char exe[300];
  char* f = file ? wdup16to8(file) : 0;
  int rc = find_executable(f, exe, 260), m;
  (void)dir;
  k_free(f);
  if (result) {
    m = wutf8_to_16(exe, -1, result, 259);
    result[m > 0 ? m : 0] = 0;
  }
  return (HANDLE)(uintptr_t)rc;
}

/* ASSOCSTR_COMMAND (1), _EXECUTABLE (2) e _FRIENDLYAPPNAME (4), em UTF-8.
 * 0 = sem associacao. */
static int assoc_string(DWORD str, const char* assoc, char* out, int max) {
  char exe[300];
  if (str != 1 && str != 2 && str != 4) return 0;
  if (!assoc_program(assoc, exe, (int)sizeof(exe))) return 0;
  if (str == 1) {
    snprintf(out, (size_t)max, "\"%s\" \"%%1\"", exe);
  } else if (str == 2) {
    snprintf(out, (size_t)max, "%s", exe);
  } else {
    const char* leaf = exe;
    char* d;
    int i;
    for (i = 0; exe[i]; i++)
      if (exe[i] == '\\') leaf = exe + i + 1;
    snprintf(out, (size_t)max, "%s", leaf);
    d = strrchr(out, '.');
    if (d) *d = 0;
  }
  return 1;
}
#define ASSOC_NONE ((long)0x80070483) /* HRESULT_FROM_WIN32(ERROR_NO_ASSOCIATION) */
static WINAPI long AssocQueryStringW(DWORD fl, DWORD str, const wchar16* a, const wchar16* x, wchar16* out,
                                     DWORD* n) {
  char s[640];
  char* a8;
  int ok, need;
  (void)fl;
  (void)x;
  if (!a || !n) return ASSOC_NONE;
  a8 = wdup16to8(a);
  ok = a8 && assoc_string(str, a8, s, (int)sizeof(s));
  k_free(a8);
  if (!ok) return ASSOC_NONE;
  need = wutf8_to_16(s, -1, 0, 0) + 1;
  if (!out) {
    *n = (DWORD)need;
    return 1; /* S_FALSE: so o tamanho */
  }
  if (*n < (DWORD)need) {
    *n = (DWORD)need;
    return (long)0x80004003; /* E_POINTER */
  }
  wutf8_to_16(s, -1, out, need - 1);
  out[need - 1] = 0;
  *n = (DWORD)need;
  return 0;
}
static WINAPI long AssocQueryStringA(DWORD fl, DWORD str, const char* a, const char* x, char* out, DWORD* n) {
  char s[640];
  DWORD need;
  (void)fl;
  (void)x;
  if (!a || !n || !assoc_string(str, a, s, (int)sizeof(s))) return ASSOC_NONE;
  need = (DWORD)strlen(s) + 1;
  if (!out) {
    *n = need;
    return 1;
  }
  if (*n < need) {
    *n = need;
    return (long)0x80004003;
  }
  memcpy(out, s, need);
  *n = need;
  return 0;
}

static WINAPI BOOL TerminateProcess_child(HANDLE h, DWORD code) {
  (void)h;
  (void)code;
  return 0;
}

#define S(n) {#n, (void*)n}
const struct wine_sym proc_syms[] = {S(CreateProcessW), S(CreateProcessA), S(ShellExecuteExW), S(ShellExecuteW),
                                          S(FindExecutableA), S(FindExecutableW), S(AssocQueryStringW), S(AssocQueryStringA),
                                          {0, 0}};
