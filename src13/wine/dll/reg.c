/*
 * reg.c - Registro do Windows (advapi32 Reg*), em memoria.
 *
 * Cada processo comeca com as chaves que programas costumam consultar para
 * saber a versao do Windows e com o que esta em D:\WINE\REGISTRO.DAT. O que
 * o programa grava vai para esse arquivo ao fechar a chave (RegCloseKey),
 * no RegFlushKey e no ExitProcess. Antes nada ia para o disco: o WinRAR
 * mostrava a tela de primeira execucao toda vez e esquecia as opcoes.
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"

#define HKCR ((uintptr_t)0x80000000u)
#define HKCU ((uintptr_t)0x80000001u)
#define HKLM ((uintptr_t)0x80000002u)
#define HKU ((uintptr_t)0x80000003u)

#define REG_SZ 1
#define REG_DWORD 4

struct rval {
  struct rval* next;
  char* name;
  DWORD type;
  uint8_t* data;
  DWORD size;
};
struct rkey {
  struct rkey* next;
  char* path;       /* "HKLM\SOFTWARE\..." em minusculas */
  struct rval* vals;
  int dirty;        /* mudou neste processo: vai para o disco */
  int from_file;    /* veio do REGISTRO.DAT (some daqui se sumir de la) */
};
const char* wine_dir(const char* rel); /* file.c */

struct wreg {
  struct rkey* keys;
  char** deleted;   /* chaves apagadas neste processo (e as de baixo) */
  int ndel, capdel;
  int any_dirty;
  unsigned seen_gen; /* reg_gen da ultima vez que este processo leu o disco */
};
/* Conta as gravacoes do REGISTRO.DAT. A variavel e do WINE.DLL, a mesma para
 * todos os processos desta copia: quem ve o numero mudar rele do disco as
 * chaves que nao mudou. No Windows o registro e um so; o Office Click-to-Run
 * guarda em HKLM o estado das tarefas da instalacao (scenario\install\
 * tasksstate) e o processo principal e o servico ClickToRunSvc leem o que o
 * outro gravou. Sem isso o servico refazia tarefas ja feitas pelo principal e
 * a instalacao era cancelada depois do download (16/12/2026). */
static volatile unsigned reg_gen;

static char* sdup(const char* s) {
  size_t n = strlen(s) + 1;
  char* d = (char*)k_malloc((unsigned)n);
  if (d) memcpy(d, s, n);
  return d;
}

static struct rkey* key_find(struct wreg* r, const char* path) {
  struct rkey* k;
  for (k = r->keys; k; k = k->next)
    if (strcmp(k->path, path) == 0) return k;
  return 0;
}
static struct rkey* key_make(struct wreg* r, const char* path) {
  struct rkey* k = key_find(r, path);
  if (k) return k;
  k = (struct rkey*)wzalloc(sizeof(*k));
  if (!k) return 0;
  k->path = sdup(path);
  k->next = r->keys;
  r->keys = k;
  return k;
}
/* A chave existe se esta na lista ou se ha alguma abaixo dela: o
 * RegCreateKeyEx de "a\b\c" so grava a folha, e no Windows "a\b" passa a
 * existir. O ClickToRun cria ...\<config>\culture\en-us.16 e depois abre
 * ...\culture para listar as culturas; sem isto o mapa de culturas saia
 * vazio ("CultureStreamMap should contain atleast 2 cultures", 14/12/2026).
 * A implicita vira rkey so na memoria; vai ao disco se ganhar valor. */
static struct rkey* key_find_implied(struct wreg* r, const char* path) {
  struct rkey* k = key_find(r, path);
  size_t n = strlen(path);
  if (k) return k;
  for (k = r->keys; k; k = k->next)
    if (strncmp(k->path, path, n) == 0 && k->path[n] == '\\') return key_make(r, path);
  return 0;
}
static struct rval* val_find(struct rkey* k, const char* name) {
  struct rval* v;
  for (v = k->vals; v; v = v->next)
    if (wstreq(v->name, name)) return v;
  return 0;
}
static void val_set(struct rkey* k, const char* name, DWORD type, const void* data, DWORD size) {
  struct rval* v = val_find(k, name);
  if (!v) {
    v = (struct rval*)wzalloc(sizeof(*v));
    if (!v) return;
    v->name = sdup(name);
    v->next = k->vals;
    k->vals = v;
  }
  if (v->data) k_free(v->data);
  v->data = (uint8_t*)k_malloc(size ? size : 1);
  if (v->data) memcpy(v->data, data, size);
  v->type = type;
  v->size = size;
}
static void set_sz(struct rkey* k, const char* name, const char* s) {
  wchar16* w = wdup8to16(s);
  if (!w) return;
  val_set(k, name, REG_SZ, w, (DWORD)(wstrlen16(w) + 1) * 2);
  k_free(w);
}
static void set_dw(struct rkey* k, const char* name, DWORD v) { val_set(k, name, REG_DWORD, &v, 4); }

/* ---------- no disco: D:\WINE\REGISTRO.DAT ----------
 * "SODOSREG1", depois registros: 'K' u16 tamanho caminho; 'V' u16 tamanho
 * nome, u32 tipo, u32 tamanho, dados. Gravar rele o arquivo e troca so as
 * chaves que este processo mudou (outro programa pode ter gravado as dele). */
#define REGF_MAGIC "SODOSREG1"
static void reg_file(char* out) {
  strcpy(out, wine_dir(0));
  strcat(out, "\\REGISTRO.DAT");
}
static void key_clear(struct rkey* k) {
  while (k->vals) {
    struct rval* v = k->vals;
    k->vals = v->next;
    k_free(v->name);
    k_free(v->data);
    k_free(v);
  }
}
/* tira a chave e as de baixo */
static void key_remove_tree(struct wreg* r, const char* path) {
  struct rkey** pp = &r->keys;
  size_t n = strlen(path);
  while (*pp) {
    struct rkey* k = *pp;
    if (strncmp(k->path, path, n) == 0 && (k->path[n] == 0 || k->path[n] == '\\')) {
      *pp = k->next;
      key_clear(k);
      k_free(k->path);
      k_free(k);
    } else {
      pp = &k->next;
    }
  }
}
/* 1 se o arquivo foi lido ate o fim, sem registro cortado */
static int reg_parse(struct wreg* r, const uint8_t* b, int n) {
  int i = (int)sizeof(REGF_MAGIC) - 1;
  struct rkey* k = 0;
  char tmp[600];
  while (i < n) {
    uint8_t t = b[i++];
    uint16_t l;
    if (i + 2 > n) return 0;
    memcpy(&l, b + i, 2);
    i += 2;
    if (i + l > n || l >= sizeof(tmp)) return 0;
    memcpy(tmp, b + i, l);
    tmp[l] = 0;
    i += l;
    if (t == 'K') {
      k = key_make(r, tmp);
      if (k) k->from_file = 1;
    } else if (t == 'V') {
      DWORD type, size;
      if (i + 8 > n) return 0;
      memcpy(&type, b + i, 4);
      memcpy(&size, b + i + 4, 4);
      i += 8;
      if (size > (DWORD)(n - i)) return 0;
      if (k) val_set(k, tmp, type, b + i, size);
      i += (int)size;
    } else {
      return 0;
    }
  }
  return 1;
}
/* 1 = r tem o arquivo inteiro (ou o arquivo nao existe); 0 = nao deu para ler.
 * Antes o tamanho (k_fsize) e a leitura (k_fread) eram duas chamadas: se outro
 * processo gravava no meio, ou o k_malloc falhava com a arena baixa cheia, a
 * leitura saia vazia ou cortada, e o reg_save gravava por cima o registro so
 * com as chaves daquele processo. Assim o REGISTRO.DAT caiu de 40 KB para
 * 3 KB e o Office perdeu a configuracao da instalacao (16/12/2026). O k_fload
 * le o arquivo todo de uma vez, com a trava do disco: se veio menos que o
 * buffer, e o arquivo inteiro de um instante so. */
static int reg_load(struct wreg* r) {
  char f[200];
  int n, got, tries;
  uint8_t* b;
  struct rkey* k;
  reg_file(f);
  for (tries = 0; tries < 8; tries++) {
    n = k_fsize(f);
    if (n < 0) return 1; /* ainda nao existe: registro so com o padrao */
    if (n <= (int)sizeof(REGF_MAGIC) - 1) return 1;
    b = (uint8_t*)k_malloc((unsigned)n + 4096);
    if (!b) return 0;
    got = k_fload(f, (char*)b, n + 4096);
    if (got >= n + 4096 - 1) { /* cresceu mais que a folga: de novo */
      k_free(b);
      continue;
    }
    if (got <= (int)sizeof(REGF_MAGIC) - 1 || memcmp(b, REGF_MAGIC, sizeof(REGF_MAGIC) - 1) ||
        !reg_parse(r, b, got)) {
      k_free(b);
      return 0;
    }
    k_free(b);
    for (k = r->keys; k; k = k->next) k->dirty = 0;
    return 1;
  }
  return 0;
}
/* Um reg_save por vez entre os processos desta copia do WINE.DLL (a variavel
 * e uma so para todos): sem isso dois processos leem o mesmo arquivo, cada um
 * junta o que mudou e o segundo a gravar apaga o que o primeiro gravou. Dono
 * que morreu segurando: depois de 3 s segue assim mesmo. */
static volatile int reg_lock;
static void reg_lock_take(void) {
  unsigned t0 = k_ms();
  while (__sync_lock_test_and_set(&reg_lock, 1)) {
    if (k_ms() - t0 > 3000) return;
    k_thread_yield();
  }
}
static void reg_lock_drop(void) { __sync_lock_release(&reg_lock); }
static int reg_is_deleted(struct wreg* r, const char* path) {
  int i;
  for (i = 0; i < r->ndel; i++) {
    size_t n = strlen(r->deleted[i]);
    if (!strncmp(path, r->deleted[i], n) && (path[n] == 0 || path[n] == '\\')) return 1;
  }
  return 0;
}
/* Mesmos valores (nome, tipo e dados), em qualquer ordem? */
static int vals_equal(struct rkey* a, struct rkey* b) {
  struct rval* v;
  int na = 0, nb = 0;
  for (v = a->vals; v; v = v->next) na++;
  for (v = b->vals; v; v = v->next) {
    struct rval* w = val_find(a, v->name);
    nb++;
    if (!w || w->type != v->type || w->size != v->size || (v->size && memcmp(w->data, v->data, v->size))) return 0;
  }
  return na == nb;
}
/* Traz para r o que esta em t (o arquivo), menos as chaves que este processo
 * mudou ou apagou e ainda nao gravou. Chave que veio do arquivo e sumiu dele
 * (outro processo apagou) sai tambem. Outras threads deste processo podem
 * estar lendo as chaves agora (o ClickToRunSvc usa o registro de varias): so
 * as chaves que mudaram sao trocadas, a lista nova de valores entra de uma
 * vez e a velha, e a chave tirada da lista, nao sao liberadas (o pouco que
 * fica e so do que outro processo mudou). Liberar aqui derrubou o instalador
 * do Office com a memoria trocada embaixo dele (16/12/2026). */
static void reg_sync_from(struct wreg* r, struct wreg* t) {
  struct rkey* k;
  struct rkey** pp;
  for (k = t->keys; k; k = k->next) {
    struct rkey* d = key_find(r, k->path);
    struct rkey tmp;
    struct rval* v;
    if (d && d->dirty) continue;
    if (!d && reg_is_deleted(r, k->path)) continue;
    if (d && vals_equal(d, k)) {
      d->from_file = 1;
      continue;
    }
    memset(&tmp, 0, sizeof(tmp));
    for (v = k->vals; v; v = v->next) val_set(&tmp, v->name, v->type, v->data, v->size);
    if (!d) {
      d = (struct rkey*)wzalloc(sizeof(*d));
      if (!d) continue;
      d->path = sdup(k->path);
      d->vals = tmp.vals;
      d->from_file = 1;
      d->next = r->keys;
      __sync_synchronize();
      r->keys = d;
      continue;
    }
    __sync_synchronize();
    d->vals = tmp.vals; /* a lista velha fica (pode estar sendo lida) */
    d->from_file = 1;
  }
  pp = &r->keys;
  while (*pp) {
    k = *pp;
    if (k->from_file && !k->dirty && !key_find(t, k->path)) *pp = k->next; /* fica na memoria */
    else pp = &k->next;
  }
}
static void reg_free_tmp(struct wreg* t) {
  key_remove_tree(t, "hklm");
  key_remove_tree(t, "hkcu");
  key_remove_tree(t, "hkcr");
  key_remove_tree(t, "hku");
  while (t->keys) { /* raizes fora dessas quatro */
    struct rkey* k = t->keys;
    t->keys = k->next;
    key_clear(k);
    k_free(k->path);
    k_free(k);
  }
  k_free(t);
}
/* 0 se nao deu para ler o arquivo: r fica como estava (sem isso as chaves que
 * "sumiram" do arquivo vazio saiam da memoria) */
static int reg_resync(struct wreg* r) {
  struct wreg* t = (struct wreg*)wzalloc(sizeof(*t));
  int ok;
  if (!t) return 0;
  ok = reg_load(t);
  if (ok) reg_sync_from(r, t);
  reg_free_tmp(t);
  return ok;
}
static void reg_mark(struct wreg* r, struct rkey* k) {
  if (k) k->dirty = 1;
  if (r) r->any_dirty = 1;
}
static void reg_mark_deleted(struct wreg* r, const char* path) {
  if (r->ndel >= r->capdel) {
    int nc = r->capdel ? r->capdel * 2 : 8;
    char** nd = (char**)wzalloc(sizeof(char*) * (size_t)nc);
    if (!nd) return;
    if (r->deleted) {
      memcpy(nd, r->deleted, sizeof(char*) * (size_t)r->ndel);
      k_free(r->deleted);
    }
    r->deleted = nd;
    r->capdel = nc;
  }
  r->deleted[r->ndel++] = sdup(path);
  r->any_dirty = 1;
}
static void reg_save(struct wreg* r) {
  struct wreg* t;
  struct rkey* k;
  char f[200];
  uint8_t* b;
  size_t total = sizeof(REGF_MAGIC) - 1, o;
  int i, saved = 0;
  unsigned gen;
  if (!r || !r->any_dirty) return;
  t = (struct wreg*)wzalloc(sizeof(*t));
  if (!t) return;
  reg_lock_take();
  gen = reg_gen;
  if (!reg_load(t)) {
    /* nao grava um registro que nao conseguiu ler: o que mudou continua
     * marcado e vai na proxima gravacao (outra chave, RegFlushKey, saida) */
    reg_lock_drop();
    reg_free_tmp(t);
    wlog("registro: nao li o REGISTRO.DAT inteiro, gravacao adiada", "");
    return;
  }
  for (i = 0; i < r->ndel; i++) key_remove_tree(t, r->deleted[i]);
  for (k = r->keys; k; k = k->next) {
    struct rkey* d;
    struct rval* v;
    if (!k->dirty) continue;
    d = key_make(t, k->path);
    if (!d) continue;
    key_clear(d);
    for (v = k->vals; v; v = v->next) val_set(d, v->name, v->type, v->data, v->size);
  }
  for (k = t->keys; k; k = k->next) {
    struct rval* v;
    total += 3 + strlen(k->path);
    for (v = k->vals; v; v = v->next) total += 11 + strlen(v->name) + v->size;
  }
  b = (uint8_t*)k_malloc((unsigned)total);
  if (b) {
    memcpy(b, REGF_MAGIC, sizeof(REGF_MAGIC) - 1);
    o = sizeof(REGF_MAGIC) - 1;
    for (k = t->keys; k; k = k->next) {
      struct rval* v;
      uint16_t l = (uint16_t)strlen(k->path);
      b[o++] = 'K';
      memcpy(b + o, &l, 2);
      memcpy(b + o + 2, k->path, l);
      o += 2 + l;
      for (v = k->vals; v; v = v->next) {
        l = (uint16_t)strlen(v->name);
        b[o++] = 'V';
        memcpy(b + o, &l, 2);
        memcpy(b + o + 2, v->name, l);
        o += 2 + l;
        memcpy(b + o, &v->type, 4);
        memcpy(b + o + 4, &v->size, 4);
        if (v->size) memcpy(b + o + 8, v->data, v->size);
        o += 8 + v->size;
      }
    }
    reg_file(f);
    saved = k_fsave(f, (const char*)b, (int)o) >= 0;
    k_free(b);
  }
  if (saved) {
    /* gravou: so agora o que mudou deixa de estar pendente (se a gravacao
     * falhava, as marcas ja tinham sido limpas e a mudanca se perdia) */
    for (i = 0; i < r->ndel; i++) k_free(r->deleted[i]);
    r->ndel = 0;
    for (k = r->keys; k; k = k->next) k->dirty = 0;
    r->any_dirty = 0;
    /* o arquivo e t agora: este processo fica igual a ele. Se ninguem gravou
     * no meio (gen igual), nao precisa reler na proxima chamada */
    reg_sync_from(r, t);
    if (__sync_bool_compare_and_swap(&reg_gen, gen, gen + 1)) r->seen_gen = gen + 1;
    else __sync_fetch_and_add(&reg_gen, 1);
  } else {
    wlog("registro: falha ao gravar o REGISTRO.DAT, gravacao adiada", "");
  }
  reg_lock_drop();
  reg_free_tmp(t);
}
/* ExitProcess (k32.c) */
void reg_flush_process(void) {
  struct wproc* p = wp();
  if (p && p->reg) reg_save((struct wreg*)p->reg);
}

static struct wreg* reg_get(void) {
  struct wproc* p = wp();
  struct wreg* r = (struct wreg*)p->reg;
  struct rkey* k;
  if (r) {
    unsigned g = reg_gen;
    if (r->seen_gen != g && reg_resync(r)) /* outro processo gravou o REGISTRO.DAT */
      r->seen_gen = g; /* se nao deu para ler, tenta de novo na proxima */
    return r;
  }
  r = (struct wreg*)wzalloc(sizeof(*r));
  if (!r) return 0;
  p->reg = r;
  k = key_make(r, "hklm\\software\\microsoft\\windows nt\\currentversion");
  if (k) {
    set_sz(k, "ProductName", "Windows 10 Pro");
    set_sz(k, "CurrentVersion", "6.3");
    set_sz(k, "CurrentBuild", "19045");
    set_sz(k, "CurrentBuildNumber", "19045");
    set_sz(k, "DisplayVersion", "22H2");
    set_sz(k, "ReleaseId", "2009");
    set_sz(k, "EditionID", "Professional");
    set_dw(k, "CurrentMajorVersionNumber", 10);
    set_dw(k, "CurrentMinorVersionNumber", 0);
    set_dw(k, "UBR", 5131);
  }
  key_make(r, "hklm\\software");
  {
    /* layout de teclado: o GDK (GTK) carrega a DLL do "Layout File" e le as
     * tabelas dela (kbd.c, embutida); sem isso nenhum atalho do Inkscape */
    static const char* const ids[] = {"00000416", "00000409", 0};
    int i;
    char kp[96];
    for (i = 0; ids[i]; i++) {
      strcpy(kp, "hklm\\system\\currentcontrolset\\control\\keyboard layouts\\");
      strcat(kp, ids[i]);
      k = key_make(r, kp);
      if (k) {
        set_sz(k, "Layout File", "KBDBR.DLL");
        set_sz(k, "Layout Text", i ? "US" : "Portuguese (Brazil ABNT)");
      }
    }
    key_make(r, "hkcu\\keyboard layout\\substitutes");
  }
  key_make(r, "hkcu\\software");
  k = key_make(r, "hklm\\software\\microsoft\\windows\\currentversion");
  if (k) {
    /* pastas de programas: dentro de D:\WINE (file.c) */
    const char* pf = wine_dir("PROGRAM FILES");
    set_sz(k, "ProgramFilesDir", pf);
    set_sz(k, "ProgramW6432Dir", pf);
    set_sz(k, "ProgramFilesDir (x86)", pf);
    set_sz(k, "CommonFilesDir", wine_dir("PROGRAM FILES\\COMMON FILES"));
  }
  key_make(r, "hkcu\\software\\microsoft\\windows\\currentversion");
  {
    /* .NET Framework 4.8 posto a mao em D:\WINE\Microsoft.NET (o instalador
     * da Microsoft nao roda): o mscoreei.dll acha o runtime por estas chaves.
     * Sem redirecao WOW6432Node aqui: o processo de 32 bits le a chave sem
     * o WOW6432Node, entao o caminho dela depende do WINE (NET_32). */
#ifdef __i386__
#define NET_32 1
#else
#define NET_32 0
#endif
    const char* fw = wine_dir("Microsoft.NET\\Framework\\v4.0.30319\\mscoreei.dll");
    if (k_fsize(fw) > 0) {
      static const char* const roots[] = {"hklm\\software\\microsoft\\", "hklm\\software\\wow6432node\\microsoft\\", 0};
      int i;
      char kp[120];
      for (i = 0; roots[i]; i++) {
        strcpy(kp, roots[i]);
        strcat(kp, ".netframework");
        k = key_make(r, kp);
        if (k) {
          set_sz(k, "InstallRoot", wine_dir(i || NET_32 ? "Microsoft.NET\\Framework\\" : "Microsoft.NET\\Framework64\\"));
          set_dw(k, "Enable64Bit", 1);
          set_sz(k, "DbgManagedDebugger", "");
        }
        strcat(kp, "\\policy\\v4.0");
        k = key_make(r, kp);
        if (k) set_sz(k, "30319", "30319-30319");
        strcpy(kp, roots[i]);
        strcat(kp, "net framework setup\\ndp\\v4\\full");
        k = key_make(r, kp);
        if (k) {
          set_dw(k, "Release", 528040);
          set_sz(k, "Version", "4.8.04084");
          set_dw(k, "Install", 1);
          set_sz(k, "InstallPath", wine_dir(i || NET_32 ? "Microsoft.NET\\Framework\\v4.0.30319\\" : "Microsoft.NET\\Framework64\\v4.0.30319\\"));
          set_dw(k, "Servicing", 0);
        }
        strcpy(kp, roots[i]);
        strcat(kp, "net framework setup\\ndp\\v4\\client");
        k = key_make(r, kp);
        if (k) {
          set_dw(k, "Release", 528040);
          set_sz(k, "Version", "4.8.04084");
          set_dw(k, "Install", 1);
          /* o WPF (NativeWPFDLLLoader) acha a pasta WPF\ por este */
          set_sz(k, "InstallPath", wine_dir(i || NET_32 ? "Microsoft.NET\\Framework\\v4.0.30319\\" : "Microsoft.NET\\Framework64\\v4.0.30319\\"));
        }
        strcpy(kp, roots[i]);
        strcat(kp, "net framework setup\\ndp\\v4.0.30319");
        key_make(r, kp);
      }
    }
  }
  {
    /* navegador padrao: o Electron confere HKCR\<esquema>\shell\open antes do
     * ShellExecute da URL. O comando e so para constar: quem escolhe o
     * navegador e o LINKEXT do SODOS (LINKEXT.CFG, HTTP,HTTPS=programa; proc.c) */
    static const char* const sch[] = {"http", "https", "mailto", 0};
    int i;
    char kp[80];
    for (i = 0; sch[i]; i++) {
      strcpy(kp, "hkcr\\");
      strcat(kp, sch[i]);
      k = key_make(r, kp);
      if (k) {
        set_sz(k, "", "URL:Protocol");
        set_sz(k, "URL Protocol", "");
      }
      strcat(kp, "\\shell");
      key_make(r, kp);
      strcat(kp, "\\open");
      key_make(r, kp);
      strcat(kp, "\\command");
      k = key_make(r, kp);
      if (k) set_sz(k, "", "rundll32.exe url.dll,FileProtocolHandler %1");
    }
  }
  r->seen_gen = reg_gen;
  if (!reg_load(r)) /* o que os programas gravaram (por cima do padrao) */
    r->seen_gen = reg_gen - 1; /* nao deu para ler: o reg_get rele depois */
  return r;
}

/* HKEY + subchave -> caminho em minusculas. HKEY aberto = handle de OBJ_KEY. */
static int key_path(HANDLE h, const char* sub, char* out, int max) {
  uintptr_t v = (uintptr_t)h & 0xFFFFFFFFu;
  const char* root = 0;
  int n;
  if (v == HKLM) root = "hklm";
  else if (v == HKCU) root = "hkcu";
  else if (v == HKCR) root = "hkcr";
  else if (v == HKU) root = "hku";
  if (root) {
    strcpy(out, root);
  } else {
    struct wobj* o = wh_get(h, OBJ_KEY);
    if (!o || !o->path) return 0;
    strncpy(out, o->path, (size_t)max - 1);
    out[max - 1] = 0;
  }
  if (sub && *sub) {
    while (*sub == '\\') sub++;
    n = (int)strlen(out);
    if (n + 2 >= max) return 0;
    out[n++] = '\\';
    wlower(out + n, sub, max - n);
    n = (int)strlen(out);
    while (n > 0 && out[n - 1] == '\\') out[--n] = 0;
  }
  return 1;
}

static HANDLE key_handle(const char* path) {
  struct wobj* o = wobj_new(OBJ_KEY);
  if (!o) return 0;
  o->path = sdup(path);
  return wh_new(o);
}

static WINAPI long RegOpenKeyExW(HANDLE h, const wchar16* sub, DWORD opt, DWORD acc, HANDLE* out) {
  struct wreg* r = reg_get();
  char s8[300], path[400];
  int n = sub ? wutf16_to_8(sub, -1, s8, (int)sizeof(s8) - 1) : 0;
  (void)opt;
  (void)acc;
  s8[n] = 0;
  if (!r || !key_path(h, s8, path, (int)sizeof(path))) return ERROR_INVALID_HANDLE;
  if (!key_find_implied(r, path)) {
    if (wine_debug) wlog("RegOpenKey (nao existe) ", path);
    return ERROR_FILE_NOT_FOUND;
  }
  *out = key_handle(path);
  return 0;
}
static WINAPI long RegOpenKeyExA(HANDLE h, const char* sub, DWORD opt, DWORD acc, HANDLE* out) {
  wchar16* w = sub ? wdup8to16(sub) : 0;
  long r = RegOpenKeyExW(h, w, opt, acc, out);
  k_free(w);
  return r;
}
static WINAPI long RegCreateKeyExW(HANDLE h, const wchar16* sub, DWORD res, wchar16* cls, DWORD opt, DWORD acc,
                                   void* sa, HANDLE* out, DWORD* disp) {
  struct wreg* r = reg_get();
  char s8[300], path[400];
  int n = sub ? wutf16_to_8(sub, -1, s8, (int)sizeof(s8) - 1) : 0;
  (void)res; (void)cls; (void)opt; (void)acc; (void)sa;
  s8[n] = 0;
  if (!r || !key_path(h, s8, path, (int)sizeof(path))) return ERROR_INVALID_HANDLE;
  if (disp) *disp = key_find_implied(r, path) ? 2 : 1;
  if (disp && *disp == 1) reg_mark(r, key_make(r, path));
  else if (!key_make(r, path)) return ERROR_NOT_ENOUGH_MEMORY;
  if (wine_debug) wlog("RegCreateKey ", path);
  *out = key_handle(path);
  return 0;
}
static WINAPI long RegCloseKey(HANDLE h) {
  struct wproc* p = wp();
  if (wh_get(h, OBJ_KEY)) wh_close(h);
  if (p && p->reg && ((struct wreg*)p->reg)->any_dirty) reg_save((struct wreg*)p->reg);
  return 0;
}
static struct rkey* key_of(HANDLE h, const char* sub) {
  struct wreg* r = reg_get();
  char path[400];
  if (!r || !key_path(h, sub, path, (int)sizeof(path))) return 0;
  return key_find_implied(r, path);
}
static long query(struct rkey* k, const char* name, DWORD* type, uint8_t* data, DWORD* size) {
  struct rval* v = k ? val_find(k, name) : 0;
  if (!v) {
    if (wine_debug) wlog("RegQueryValue (nao existe) ", name);
    return ERROR_FILE_NOT_FOUND;
  }
  if (type) *type = v->type;
  if (size) {
    DWORD have = *size;
    *size = v->size;
    if (data) {
      if (have < v->size) return ERROR_MORE_DATA;
      memcpy(data, v->data, v->size);
    }
  }
  return 0;
}
static WINAPI long RegQueryValueExW(HANDLE h, const wchar16* name, DWORD* res, DWORD* type, uint8_t* data,
                                    DWORD* size) {
  char n8[200];
  int n = name ? wutf16_to_8(name, -1, n8, (int)sizeof(n8) - 1) : 0;
  (void)res;
  n8[n] = 0;
  return query(key_of(h, 0), n8, type, data, size);
}
static WINAPI long RegGetValueW(HANDLE h, const wchar16* sub, const wchar16* name, DWORD fl, DWORD* type,
                                void* data, DWORD* size) {
  char s8[300], n8[200];
  int n = sub ? wutf16_to_8(sub, -1, s8, (int)sizeof(s8) - 1) : 0;
  (void)fl;
  s8[n] = 0;
  n = name ? wutf16_to_8(name, -1, n8, (int)sizeof(n8) - 1) : 0;
  n8[n] = 0;
  return query(key_of(h, s8), n8, type, (uint8_t*)data, size);
}
static WINAPI long RegSetValueExW(HANDLE h, const wchar16* name, DWORD res, DWORD type, const uint8_t* data,
                                  DWORD size) {
  struct rkey* k = key_of(h, 0);
  char n8[200];
  int n = name ? wutf16_to_8(name, -1, n8, (int)sizeof(n8) - 1) : 0;
  (void)res;
  n8[n] = 0;
  if (!k) return ERROR_INVALID_HANDLE;
  val_set(k, n8, type, data, size);
  reg_mark(reg_get(), k);
  return 0;
}
static WINAPI long RegDeleteValueW(HANDLE h, const wchar16* name) {
  struct rkey* k = key_of(h, 0);
  struct rval** pp;
  char n8[200];
  int n = name ? wutf16_to_8(name, -1, n8, (int)sizeof(n8) - 1) : 0;
  n8[n] = 0;
  if (!k) return ERROR_INVALID_HANDLE;
  for (pp = &k->vals; *pp; pp = &(*pp)->next)
    if (wstreq((*pp)->name, n8)) {
      struct rval* v = *pp;
      *pp = v->next;
      k_free(v->name);
      k_free(v->data);
      k_free(v);
      reg_mark(reg_get(), k);
      return 0;
    }
  return ERROR_FILE_NOT_FOUND;
}
/* apaga a chave e as de baixo (no Windows o DeleteKey recusa chave com
 * filhas; aqui apaga igual) */
static long reg_delete(HANDLE h, const wchar16* sub) {
  struct wreg* r = reg_get();
  char s8[300], path[400];
  int n = sub ? wutf16_to_8(sub, -1, s8, (int)sizeof(s8) - 1) : 0;
  s8[n] = 0;
  if (!r || !key_path(h, s8, path, (int)sizeof(path))) return ERROR_INVALID_HANDLE;
  if (!strchr(path, '\\')) return 5; /* ERROR_ACCESS_DENIED: a raiz (hkcu...) fica */
  key_remove_tree(r, path);
  reg_mark_deleted(r, path);
  return 0;
}
static WINAPI long RegDeleteKeyW(HANDLE h, const wchar16* sub) { return reg_delete(h, sub); }
static WINAPI long RegDeleteKeyExW(HANDLE h, const wchar16* sub, DWORD sam, DWORD res) {
  (void)sam;
  (void)res;
  return reg_delete(h, sub);
}
static WINAPI long RegDeleteTreeW(HANDLE h, const wchar16* sub) { return reg_delete(h, sub); }
/* subchave numero idx de path (nomes logo abaixo, sem repetir); -1 = nao ha.
 * Com idx < 0 devolve quantas sao. */
static int subkey_at(struct wreg* r, const char* path, int idx, char* out, int max) {
  struct rkey* k;
  size_t n = strlen(path);
  int count = 0;
  for (k = r->keys; k; k = k->next) {
    const char* c;
    size_t cl;
    struct rkey* j;
    int seen = 0;
    if (strncmp(k->path, path, n) != 0 || k->path[n] != '\\') continue;
    c = k->path + n + 1;
    cl = strcspn(c, "\\");
    for (j = r->keys; j != k; j = j->next)
      if (strncmp(j->path, path, n) == 0 && j->path[n] == '\\' && strncmp(j->path + n + 1, c, cl) == 0 &&
          (j->path[n + 1 + cl] == 0 || j->path[n + 1 + cl] == '\\')) {
        seen = 1;
        break;
      }
    if (seen) continue;
    if (count == idx && out) {
      if ((int)cl >= max) cl = (size_t)max - 1;
      memcpy(out, c, cl);
      out[cl] = 0;
      return count;
    }
    count++;
  }
  return idx < 0 ? count : -1;
}
static WINAPI long RegEnumKeyExW(HANDLE h, DWORD idx, wchar16* name, DWORD* nlen, DWORD* res, wchar16* cls,
                                 DWORD* clen, void* time) {
  struct wreg* r = reg_get();
  char path[400], c8[260];
  int w;
  (void)res;
  (void)time;
  if (!r || !key_path(h, 0, path, (int)sizeof(path))) return ERROR_INVALID_HANDLE;
  if (subkey_at(r, path, (int)idx, c8, (int)sizeof(c8)) < 0) return ERROR_NO_MORE_ITEMS;
  w = wutf8_to_16(c8, -1, 0, 0);
  if (!nlen || !name || (DWORD)w + 1 > *nlen) {
    if (nlen) *nlen = (DWORD)w;
    return ERROR_MORE_DATA;
  }
  wutf8_to_16(c8, -1, name, w);
  name[w] = 0;
  *nlen = (DWORD)w;
  if (cls && clen && *clen) cls[0] = 0;
  if (clen) *clen = 0;
  return 0;
}
static WINAPI long RegEnumValueW(HANDLE h, DWORD idx, wchar16* name, DWORD* nlen, DWORD* res, DWORD* type,
                                 uint8_t* data, DWORD* size) {
  struct rkey* k = key_of(h, 0);
  struct rval* v;
  DWORD i = 0;
  int w;
  (void)res;
  if (!k) return ERROR_INVALID_HANDLE;
  for (v = k->vals; v && i < idx; v = v->next) i++;
  if (!v) return ERROR_NO_MORE_ITEMS;
  w = wutf8_to_16(v->name, -1, 0, 0);
  if (!nlen || (DWORD)w + 1 > *nlen) return ERROR_MORE_DATA;
  wutf8_to_16(v->name, -1, name, w);
  name[w] = 0;
  *nlen = (DWORD)w;
  if (type) *type = v->type;
  if (size) {
    DWORD have = *size;
    *size = v->size;
    if (data) {
      if (have < v->size) return ERROR_MORE_DATA;
      memcpy(data, v->data, v->size);
    }
  }
  return 0;
}
static WINAPI long RegQueryInfoKeyW(HANDLE h, wchar16* cls, DWORD* clen, DWORD* res, DWORD* nsub, DWORD* maxsub,
                                    DWORD* maxcls, DWORD* nvals, DWORD* maxname, DWORD* maxval, DWORD* sd,
                                    void* time) {
  struct rkey* k = key_of(h, 0);
  struct rval* v;
  DWORD n = 0, mn = 0, mv = 0;
  (void)cls; (void)res; (void)sd; (void)time;
  if (!k) return ERROR_INVALID_HANDLE;
  for (v = k->vals; v; v = v->next) {
    n++;
    if (strlen(v->name) > mn) mn = (DWORD)strlen(v->name);
    if (v->size > mv) mv = v->size;
  }
  if (clen) *clen = 0;
  if (nsub || maxsub) {
    struct wreg* r = reg_get();
    char path[400], c8[260];
    int i, cnt = 0;
    DWORD mx = 0;
    if (r && key_path(h, 0, path, (int)sizeof(path))) {
      cnt = subkey_at(r, path, -1, 0, 0);
      for (i = 0; i < cnt; i++)
        if (subkey_at(r, path, i, c8, (int)sizeof(c8)) >= 0 && strlen(c8) > mx) mx = (DWORD)strlen(c8);
    }
    if (nsub) *nsub = (DWORD)cnt;
    if (maxsub) *maxsub = mx;
  }
  if (maxcls) *maxcls = 0;
  if (nvals) *nvals = n;
  if (maxname) *maxname = mn;
  if (maxval) *maxval = mv;
  return 0;
}
static WINAPI long RegFlushKey(HANDLE h) {
  (void)h;
  reg_save(reg_get());
  return 0;
}
static WINAPI long RegNotifyChangeKeyValue(HANDLE h, BOOL sub, DWORD flt, HANDLE ev, BOOL async) {
  (void)h; (void)sub; (void)flt; (void)ev; (void)async;
  return 0;
}

/* ---------- registro nativo da ntdll (Nt*Key) ----------
 * O chrome_elf.dll do Chrome le e grava o registro por aqui, com caminhos
 * "\Registry\Machine\..." e "\Registry\User\<SID>\..." (a SID vem do
 * RtlFormatCurrentUserKeyPath, misc.c). Sao as mesmas chaves do Reg*:
 * Machine -> hklm, User\<SID> -> hkcu, User\<SID>_Classes -> hkcr, o resto
 * de User -> hku. Com RootDirectory, o nome e relativo a esse HKEY. */
#define ST_OK 0L
#define ST_BUFFER_OVERFLOW ((long)0x80000005L)
#define ST_INVALID_INFO_CLASS ((long)0xC0000003L)
#define ST_INVALID_HANDLE ((long)0xC0000008L)
#define ST_INVALID_PARAMETER ((long)0xC000000DL)
#define ST_NO_MEMORY ((long)0xC0000017L)
#define ST_BUFFER_TOO_SMALL ((long)0xC0000023L)
#define ST_NAME_NOT_FOUND ((long)0xC0000034L)

/* a mesma SID do sec.c e do misc.c, em minusculas */
#define USER_SID "s-1-5-21-1329876819-1464486739-555819301-1000"

struct nt_ustr { /* UNICODE_STRING: len em bytes, sem 0 no fim */
  uint16_t len, max;
  wchar16* buf;
};
struct nt_oa { /* OBJECT_ATTRIBUTES */
  DWORD len;
  HANDLE root;
  const struct nt_ustr* name;
  DWORD attr;
  void* sd;
  void* sqos;
};

static int ustr8(const struct nt_ustr* u, char* d, int max) {
  int n = (u && u->buf) ? wutf16_to_8(u->buf, u->len / 2, d, max - 1) : 0;
  d[n] = 0;
  return n;
}

/* "\Registry\..." -> "hklm\..." (0 = fora do registro) */
static int native_path(const char* s, char* out, int max) {
  char low[400];
  const char* rest;
  const char* root;
  int n;
  wlower(low, s, (int)sizeof(low));
  if (strncmp(low, "\\registry\\machine", 17) == 0) {
    root = "hklm";
    rest = low + 17;
  } else if (strncmp(low, "\\registry\\user", 14) == 0) {
    root = "hku";
    rest = low + 14;
    if (rest[0] == '\\' && strncmp(rest + 1, USER_SID, sizeof(USER_SID) - 1) == 0) {
      const char* t = rest + sizeof(USER_SID);
      if (strncmp(t, "_classes", 8) == 0 && (t[8] == 0 || t[8] == '\\')) {
        root = "hkcr";
        rest = t + 8;
      } else if (*t == 0 || *t == '\\') {
        root = "hkcu";
        rest = t;
      }
    }
  } else {
    return 0;
  }
  if (*rest && *rest != '\\') return 0;
  if ((int)(strlen(root) + strlen(rest)) >= max) return 0;
  strcpy(out, root);
  strcat(out, rest);
  n = (int)strlen(out);
  while (n > 0 && out[n - 1] == '\\') out[--n] = 0;
  return 1;
}

static long nt_path(const struct nt_oa* oa, char* out, int max) {
  char s8[400];
  if (!oa || !oa->name) return ST_INVALID_PARAMETER;
  ustr8(oa->name, s8, (int)sizeof(s8));
  if (oa->root) return key_path(oa->root, s8, out, max) ? ST_OK : ST_INVALID_HANDLE;
  if (!native_path(s8, out, max)) {
    if (wine_debug) wlog("NtOpenKey/NtCreateKey: caminho fora do registro ", s8);
    return ST_NAME_NOT_FOUND;
  }
  return ST_OK;
}

/* A lista guarda so as chaves criadas: a raiz (hklm, hkcu...) e as pastas
 * acima de uma chave existente tambem existem, como no Windows. */
static int key_exists(struct wreg* r, const char* path) {
  struct rkey* k;
  size_t n = strlen(path);
  if (!strchr(path, '\\')) return 1;
  for (k = r->keys; k; k = k->next)
    if (strncmp(k->path, path, n) == 0 && (k->path[n] == 0 || k->path[n] == '\\')) return 1;
  return 0;
}

static WINAPI long NtOpenKeyEx(HANDLE* out, DWORD acc, const struct nt_oa* oa, DWORD opt) {
  struct wreg* r = reg_get();
  char path[400];
  long st;
  (void)acc;
  (void)opt;
  if (!out) return ST_INVALID_PARAMETER;
  *out = 0;
  if (!r) return ST_NO_MEMORY;
  st = nt_path(oa, path, (int)sizeof(path));
  if (st != ST_OK) return st;
  if (!key_exists(r, path)) {
    if (wine_debug) wlog("NtOpenKey (nao existe) ", path);
    return ST_NAME_NOT_FOUND;
  }
  *out = key_handle(path);
  return *out ? ST_OK : ST_NO_MEMORY;
}
static WINAPI long NtOpenKey(HANDLE* out, DWORD acc, const struct nt_oa* oa) { return NtOpenKeyEx(out, acc, oa, 0); }

static WINAPI long NtCreateKey(HANDLE* out, DWORD acc, const struct nt_oa* oa, DWORD title, const struct nt_ustr* cls,
                               DWORD opt, DWORD* disp) {
  struct wreg* r = reg_get();
  char path[400];
  int existed;
  long st;
  (void)acc; (void)title; (void)cls; (void)opt;
  if (!out) return ST_INVALID_PARAMETER;
  *out = 0;
  if (!r) return ST_NO_MEMORY;
  st = nt_path(oa, path, (int)sizeof(path));
  if (st != ST_OK) return st;
  existed = key_exists(r, path);
  if (!key_make(r, path)) return ST_NO_MEMORY;
  if (disp) *disp = existed ? 2 : 1; /* REG_OPENED_EXISTING_KEY : REG_CREATED_NEW_KEY */
  if (wine_debug) wlog("NtCreateKey ", path);
  *out = key_handle(path);
  return *out ? ST_OK : ST_NO_MEMORY;
}

static void put32(uint8_t* p, DWORD v) { memcpy(p, &v, 4); }

/* KEY_VALUE_{BASIC,FULL,PARTIAL}_INFORMATION e a PARTIAL_ALIGN64. O Chrome
 * pede FULL com buffer 0 para saber o tamanho: espera BUFFER_TOO_SMALL. */
static WINAPI long NtQueryValueKey(HANDLE h, const struct nt_ustr* name, DWORD cls, void* info, DWORD len,
                                   DWORD* ret) {
  struct rkey* k = key_of(h, 0);
  struct rval* v;
  uint8_t* o = (uint8_t*)info;
  char n8[200];
  DWORD nl = name ? name->len : 0, fixed, total;
  ustr8(name, n8, (int)sizeof(n8));
  v = k ? val_find(k, n8) : 0;
  if (!v) {
    if (wine_debug) wlog("NtQueryValueKey (nao existe) ", n8);
    return ST_NAME_NOT_FOUND;
  }
  if (cls == 0) { /* Basic: indice, tipo, NameLength, Name */
    fixed = 12;
    total = fixed + nl;
  } else if (cls == 1) { /* Full: indice, tipo, DataOffset, DataLength, NameLength, Name, dados */
    fixed = 20;
    total = fixed + nl + v->size;
  } else if (cls == 2) { /* Partial: indice, tipo, DataLength, Data */
    fixed = 12;
    total = fixed + v->size;
  } else if (cls == 3) { /* PartialAlign64: tipo, DataLength, Data */
    fixed = 8;
    total = fixed + v->size;
  } else {
    return ST_INVALID_INFO_CLASS;
  }
  if (ret) *ret = total;
  if (!o || len < fixed) return ST_BUFFER_TOO_SMALL;
  if (cls == 3) {
    put32(o, v->type);
    put32(o + 4, v->size);
  } else {
    put32(o, 0);
    put32(o + 4, v->type);
    if (cls == 0) put32(o + 8, nl);
    else if (cls == 2) put32(o + 8, v->size);
    else {
      put32(o + 8, fixed + nl);
      put32(o + 12, v->size);
      put32(o + 16, nl);
    }
  }
  if (len < total) return ST_BUFFER_OVERFLOW;
  if (cls == 0 || cls == 1) {
    if (nl) memcpy(o + fixed, name->buf, nl);
    if (cls == 1 && v->size) memcpy(o + fixed + nl, v->data, v->size);
  } else if (v->size) {
    memcpy(o + fixed, v->data, v->size);
  }
  return ST_OK;
}

static WINAPI long NtSetValueKey(HANDLE h, const struct nt_ustr* name, DWORD title, DWORD type, const void* data,
                                 DWORD size) {
  struct wreg* r = reg_get();
  struct rkey* k;
  char path[400], n8[200];
  (void)title;
  if (!r || !key_path(h, 0, path, (int)sizeof(path))) return ST_INVALID_HANDLE;
  k = key_make(r, path); /* chave so implicita (pasta acima de outra) passa a existir */
  if (!k) return ST_NO_MEMORY;
  ustr8(name, n8, (int)sizeof(n8));
  val_set(k, n8, type, data, size);
  reg_mark(r, k);
  return ST_OK;
}

static WINAPI long NtDeleteKey(HANDLE h) {
  struct wreg* r = reg_get();
  struct rkey** pp;
  char path[400];
  if (!r || !key_path(h, 0, path, (int)sizeof(path))) return ST_INVALID_HANDLE;
  for (pp = &r->keys; *pp; pp = &(*pp)->next) {
    struct rkey* k = *pp;
    if (strcmp(k->path, path) == 0) {
      *pp = k->next;
      while (k->vals) {
        struct rval* v = k->vals;
        k->vals = v->next;
        k_free(v->name);
        k_free(v->data);
        k_free(v);
      }
      k_free(k->path);
      k_free(k);
      break;
    }
  }
  return ST_OK;
}

#define S(n) {#n, (void*)n}
const struct wine_sym reg_syms[] = {
    S(RegOpenKeyExW), S(RegOpenKeyExA), S(RegCreateKeyExW), S(RegCloseKey), S(RegQueryValueExW),
    S(RegGetValueW), S(RegSetValueExW), S(RegDeleteValueW), S(RegDeleteKeyW), S(RegDeleteKeyExW),
    S(RegDeleteTreeW), S(RegEnumKeyExW), S(RegEnumValueW), S(RegQueryInfoKeyW), S(RegFlushKey),
    S(RegNotifyChangeKeyValue),
    S(NtOpenKeyEx), S(NtOpenKey), S(NtCreateKey), S(NtQueryValueKey), S(NtSetValueKey), S(NtDeleteKey),
    {0, 0}};
