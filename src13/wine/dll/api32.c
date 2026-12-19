/*
 * api32.c - API que so os programas de 32 bits importam (WINE32, i386).
 *
 * No x64 boa parte disto e intrinseca (Interlocked*) ou caiu em desuso; os
 * programas de 32 bits (Delphi/VCL, MinGW) importam. O que tem versao W
 * repassa para ela (builtin_lookup); as versoes A convertem pelo Latin-1, o
 * comeco do CP1252 do Windows em portugues.
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"

typedef intptr_t LRESULT;
#define W(name, type) ((type)builtin_lookup(name))

/* ---------- Interlocked (kernel32 no x86) ---------- */
static WINAPI int32_t InterlockedIncrement(volatile int32_t* p) { return __atomic_add_fetch(p, 1, __ATOMIC_SEQ_CST); }
static WINAPI int32_t InterlockedDecrement(volatile int32_t* p) { return __atomic_sub_fetch(p, 1, __ATOMIC_SEQ_CST); }
static WINAPI int32_t InterlockedExchange(volatile int32_t* p, int32_t v) {
  return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST);
}
static WINAPI int32_t InterlockedCompareExchange(volatile int32_t* p, int32_t x, int32_t cmp) {
  return __sync_val_compare_and_swap(p, cmp, x);
}
static WINAPI int32_t InterlockedExchangeAdd(volatile int32_t* p, int32_t v) {
  return __atomic_fetch_add(p, v, __ATOMIC_SEQ_CST);
}

/* ---------- cadeias A ---------- */
static WINAPI char* lstrcpynA(char* d, const char* s, int n) {
  int i;
  if (!d || n <= 0) return d;
  for (i = 0; i < n - 1 && s && s[i]; i++) d[i] = s[i];
  d[i] = 0;
  return d;
}
static WINAPI char* lstrcpyA(char* d, const char* s) { return d && s ? strcpy(d, s) : 0; }
static WINAPI char* lstrcatA(char* d, const char* s) { return d && s ? strcat(d, s) : 0; }
static WINAPI int lstrcmpA(const char* a, const char* b) {
  int r = strcmp(a ? a : "", b ? b : "");
  return r < 0 ? -1 : r > 0;
}

static void w2a(char* d, const wchar16* s, int max) {
  int i;
  for (i = 0; i < max - 1 && s[i]; i++) d[i] = s[i] < 256 ? (char)s[i] : '?';
  d[i] = 0;
}
static void a2w(wchar16* d, const char* s, int max) {
  int i;
  for (i = 0; i < max - 1 && s[i]; i++) d[i] = (uint8_t)s[i];
  d[i] = 0;
}

static wchar16 wup(wchar16 c) {
  if (c >= 'a' && c <= 'z') return (wchar16)(c - 32);
  if (c >= 0xE0 && c <= 0xFE && c != 0xF7) return (wchar16)(c - 32);
  return c;
}
static wchar16 wlow(wchar16 c) {
  if (c >= 'A' && c <= 'Z') return (wchar16)(c + 32);
  if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return (wchar16)(c + 32);
  return c;
}

/* ---------- kernel32 ---------- */
static WINAPI BOOL FreeResource(void* h) {
  (void)h;
  return 0;
}
static WINAPI BOOL SetThreadLocale(DWORD l) {
  (void)l;
  return 1;
}
static WINAPI int GetLocaleInfoA(DWORD lcid, DWORD type, char* buf, int n) {
  typedef int(WINAPI * fn)(DWORD, DWORD, wchar16*, int);
  wchar16 w[256];
  int r;
  fn f = W("GetLocaleInfoW", fn);
  if (!f) return 0;
  r = f(lcid, type, w, 256);
  if (r <= 0) return r;
  if (!n) return r;
  if (r > n) r = n;
  w2a(buf, w, r);
  return r;
}
static WINAPI void FatalAppExitA(DWORD fl, const char* msg) {
  (void)fl;
  wsay("FatalAppExit: ", msg);
  wexit(255);
}

/* WIN32_FIND_DATAW (592 bytes) -> WIN32_FIND_DATAA (320) */
static void find_w2a(uint8_t* a, const uint8_t* w) {
  memcpy(a, w, 44);
  w2a((char*)a + 44, (const wchar16*)(w + 44), 260);
  w2a((char*)a + 304, (const wchar16*)(w + 564), 14);
}
static WINAPI HANDLE FindFirstFileA(const char* pat, uint8_t* out) {
  typedef HANDLE(WINAPI * fn)(const wchar16*, uint8_t*);
  uint8_t fd[592];
  wchar16* wp16 = wdup8to16(pat ? pat : "");
  HANDLE h;
  fn f = W("FindFirstFileW", fn);
  if (!f || !wp16) return INVALID_HANDLE_VALUE;
  h = f(wp16, fd);
  k_free(wp16);
  if (h != INVALID_HANDLE_VALUE && out) find_w2a(out, fd);
  return h;
}
static WINAPI BOOL FindNextFileA(HANDLE h, uint8_t* out) {
  typedef BOOL(WINAPI * fn)(HANDLE, uint8_t*);
  uint8_t fd[592];
  fn f = W("FindNextFileW", fn);
  BOOL r = f ? f(h, fd) : 0;
  if (r && out) find_w2a(out, fd);
  return r;
}

/* atomos globais: so dentro do processo (a tabela e do WINE.DLL) */
#define ATOM_MAX 512
static wchar16* atoms[ATOM_MAX];
static int atom_find(const wchar16* s) {
  int i, j;
  for (i = 0; i < ATOM_MAX; i++) {
    if (!atoms[i]) continue;
    for (j = 0; s[j] && wlow(s[j]) == wlow(atoms[i][j]); j++) {
    }
    if (!s[j] && !atoms[i][j]) return i;
  }
  return -1;
}
static WINAPI uint16_t GlobalFindAtomW(const wchar16* s) {
  int i;
  if ((uintptr_t)s < 0x10000) return (uint16_t)(uintptr_t)s;
  wlock();
  i = atom_find(s);
  wunlock();
  return i < 0 ? 0 : (uint16_t)(0xC000 + i);
}
static WINAPI uint16_t GlobalAddAtomW(const wchar16* s) {
  int i;
  if ((uintptr_t)s < 0x10000) return (uint16_t)(uintptr_t)s;
  wlock();
  i = atom_find(s);
  if (i < 0)
    for (i = 0; i < ATOM_MAX && atoms[i]; i++) {
    }
  if (i < ATOM_MAX && !atoms[i]) {
    size_t n = wstrlen16(s);
    atoms[i] = (wchar16*)k_malloc_shared((unsigned)(n + 1) * 2);
    if (atoms[i]) memcpy(atoms[i], s, (n + 1) * 2);
  }
  wunlock();
  return i < ATOM_MAX && atoms[i] ? (uint16_t)(0xC000 + i) : 0;
}
static WINAPI uint16_t GlobalAddAtomA(const char* s) {
  wchar16 w[256];
  if ((uintptr_t)s < 0x10000) return (uint16_t)(uintptr_t)s;
  a2w(w, s, 256);
  return GlobalAddAtomW(w);
}
static WINAPI uint16_t GlobalDeleteAtom(uint16_t a) {
  (void)a; /* fica: outro handle pode usar o mesmo nome */
  return 0;
}
static WINAPI uint16_t GlobalGetAtomNameW(uint16_t a, wchar16* buf, int n) {
  int i = a - 0xC000, k;
  if (i < 0 || i >= ATOM_MAX || !atoms[i] || n <= 0) return 0;
  for (k = 0; k < n - 1 && atoms[i][k]; k++) buf[k] = atoms[i][k];
  buf[k] = 0;
  return (uint16_t)k;
}

/* ---------- INI (GetPrivateProfileString e cia.) ----------
 * O arquivo inteiro em memoria, em UTF-16 (o .ini do Delphi pode estar em
 * ANSI ou UTF-16 com BOM). Sem cache: cada chamada le de novo. */
typedef HANDLE(WINAPI* createfile_fn)(const wchar16*, DWORD, DWORD, void*, DWORD, DWORD, HANDLE);
typedef BOOL(WINAPI* rw_fn)(HANDLE, void*, DWORD, DWORD*, void*);
typedef BOOL(WINAPI* close_fn)(HANDLE);

static wchar16* ini_load(const wchar16* path, int* len) {
  createfile_fn cf = W("CreateFileW", createfile_fn);
  rw_fn rd = W("ReadFile", rw_fn);
  close_fn cl = W("CloseHandle", close_fn);
  HANDLE h;
  uint8_t* raw;
  wchar16* w;
  DWORD got = 0, cap = 1 << 20;
  int i, n;
  *len = 0;
  if (!cf || !rd || !cl) return 0;
  h = cf(path, 0x80000000u, 1, 0, 3, 0x80, 0); /* GENERIC_READ, OPEN_EXISTING */
  if (h == INVALID_HANDLE_VALUE) return 0;
  raw = (uint8_t*)k_malloc(cap);
  if (!raw) {
    cl(h);
    return 0;
  }
  if (!rd(h, raw, cap - 2, &got, 0)) got = 0;
  cl(h);
  if (got >= 2 && raw[0] == 0xFF && raw[1] == 0xFE) {
    n = (int)(got - 2) / 2;
    w = (wchar16*)k_malloc((unsigned)(n + 1) * 2);
    if (w) {
      memcpy(w, raw + 2, (size_t)n * 2);
      w[n] = 0;
    }
  } else {
    i = (got >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF) ? 3 : 0;
    n = (int)got - i;
    w = (wchar16*)k_malloc((unsigned)(n + 1) * 2);
    if (w) {
      int k;
      if (i == 3) n = wutf8_to_16((const char*)raw + 3, n, w, n + 1);
      else
        for (k = 0; k < n; k++) w[k] = raw[i + k];
      w[n] = 0;
    }
  }
  k_free(raw);
  *len = w ? n : 0;
  return w;
}
static int wieq(const wchar16* a, int na, const wchar16* b) {
  int i;
  for (i = 0; i < na; i++)
    if (!b[i] || wlow(a[i]) != wlow(b[i])) return 0;
  return b[na] == 0;
}
static void trim(const wchar16** s, int* n) {
  while (*n && (**s == ' ' || **s == '\t')) {
    (*s)++;
    (*n)--;
  }
  while (*n && ((*s)[*n - 1] == ' ' || (*s)[*n - 1] == '\t' || (*s)[*n - 1] == '\r')) (*n)--;
}
/* percorre o .ini: cb(secao, chave, valor) por linha; secao sem chave nas
 * linhas [secao] */
struct ini_line {
  const wchar16 *sec, *key, *val;
  int nsec, nkey, nval, start, end; /* start/end: a linha em w */
  int issec;                         /* linha [secao] */
};
static int ini_next(const wchar16* w, int len, int* pos, struct ini_line* l, const wchar16** cursec, int* ncursec) {
  int a, b;
  const wchar16* s;
  int n;
  if (*pos >= len) return 0;
  a = *pos;
  for (b = a; b < len && w[b] != '\n'; b++) {
  }
  *pos = b < len ? b + 1 : len;
  memset(l, 0, sizeof(*l));
  l->start = a;
  l->end = *pos;
  s = w + a;
  n = b - a;
  trim(&s, &n);
  if (n && s[0] == '[') {
    int k;
    for (k = 1; k < n && s[k] != ']'; k++) {
    }
    *cursec = s + 1;
    *ncursec = k - 1;
    l->issec = 1;
    l->sec = *cursec;
    l->nsec = *ncursec;
    return 1;
  }
  l->sec = *cursec;
  l->nsec = *ncursec;
  if (n && s[0] != ';') {
    int k;
    for (k = 0; k < n && s[k] != '='; k++) {
    }
    if (k < n) {
      l->key = s;
      l->nkey = k;
      trim(&l->key, &l->nkey);
      l->val = s + k + 1;
      l->nval = n - k - 1;
      trim(&l->val, &l->nval);
    }
  }
  return 1;
}
static DWORD put_list(wchar16* out, DWORD size, DWORD used, const wchar16* s, int n) {
  int i;
  for (i = 0; i < n && used + 2 < size; i++) out[used++] = s[i];
  if (used + 1 < size) out[used++] = 0;
  return used;
}
static WINAPI DWORD GetPrivateProfileStringW(const wchar16* sec, const wchar16* key, const wchar16* def,
                                            wchar16* out, DWORD size, const wchar16* file) {
  int len, pos = 0, ncur = 0;
  const wchar16* cur = 0;
  struct ini_line l;
  wchar16* w;
  DWORD used = 0;
  if (!out || !size) return 0;
  out[0] = 0;
  w = file ? ini_load(file, &len) : 0;
  if (w) {
    while (ini_next(w, len, &pos, &l, &cur, &ncur)) {
      if (!sec) { /* nomes das secoes */
        if (l.issec) used = put_list(out, size, used, l.sec, l.nsec);
        continue;
      }
      if (!l.key || !l.sec || !wieq(l.sec, l.nsec, sec)) continue;
      if (!key) { /* chaves da secao */
        used = put_list(out, size, used, l.key, l.nkey);
        continue;
      }
      if (wieq(l.key, l.nkey, key)) {
        int i, n = l.nval;
        if (n >= 2 && (l.val[0] == '"' || l.val[0] == '\'') && l.val[n - 1] == l.val[0]) {
          l.val++;
          n -= 2;
        }
        for (i = 0; i < n && (DWORD)i + 1 < size; i++) out[i] = l.val[i];
        out[i] = 0;
        k_free(w);
        return (DWORD)i;
      }
    }
    k_free(w);
    if (!sec || !key) {
      if (used < size) out[used] = 0;
      return used ? used - 1 : 0;
    }
  }
  if (def) {
    DWORD i;
    for (i = 0; def[i] && i + 1 < size; i++) out[i] = def[i];
    out[i] = 0;
    return i;
  }
  return 0;
}
static WINAPI DWORD GetProfileStringW(const wchar16* sec, const wchar16* key, const wchar16* def, wchar16* out,
                                      DWORD size) {
  return GetPrivateProfileStringW(sec, key, def, out, size, 0);
}
static WINAPI unsigned GetPrivateProfileIntW(const wchar16* sec, const wchar16* key, int def, const wchar16* file) {
  wchar16 b[32];
  int i = 0, neg = 0;
  unsigned v = 0;
  if (!GetPrivateProfileStringW(sec, key, 0, b, 32, file)) return (unsigned)def;
  if (b[0] == '-') {
    neg = 1;
    i = 1;
  }
  for (; b[i] >= '0' && b[i] <= '9'; i++) v = v * 10 + (b[i] - '0');
  return neg ? (unsigned)-(int)v : v;
}
/* grava: regera o arquivo em UTF-16 com BOM se ja era, senao em ANSI */
static WINAPI BOOL WritePrivateProfileStringW(const wchar16* sec, const wchar16* key, const wchar16* val,
                                             const wchar16* file) {
  createfile_fn cf = W("CreateFileW", createfile_fn);
  rw_fn wr = W("WriteFile", rw_fn);
  close_fn cl = W("CloseHandle", close_fn);
  int len = 0, pos = 0, ncur = 0, done = 0, insec = 0, last_in_sec = -1, i;
  const wchar16* cur = 0;
  struct ini_line l;
  wchar16* w;
  wchar16* o;
  int no = 0, cap;
  size_t ks = key ? wstrlen16(key) : 0, vs = val ? wstrlen16(val) : 0, ss = sec ? wstrlen16(sec) : 0;
  HANDLE h;
  if (!sec || !file || !cf || !wr || !cl) return 0;
  w = ini_load(file, &len);
  cap = len + (int)(ks + vs + ss) + 16;
  o = (wchar16*)k_malloc((unsigned)cap * 2);
  if (!o) {
    if (w) k_free(w);
    return 0;
  }
#define OUT(s, n)                                     \
  do {                                                \
    int q_;                                           \
    for (q_ = 0; q_ < (n); q_++) o[no++] = (s)[q_]; \
  } while (0)
  while (w && ini_next(w, len, &pos, &l, &cur, &ncur)) {
    int is_sec_line = l.issec;
    if (is_sec_line && insec && !done && key && val) { /* fim da secao: acrescenta a chave */
      OUT(key, (int)ks);
      o[no++] = '=';
      OUT(val, (int)vs);
      o[no++] = '\r';
      o[no++] = '\n';
      done = 1;
    }
    if (is_sec_line) insec = wieq(l.sec, l.nsec, sec);
    if (insec && !key) continue; /* apaga a secao */
    if (insec && l.key && key && wieq(l.key, l.nkey, key)) {
      if (val && !done) {
        OUT(key, (int)ks);
        o[no++] = '=';
        OUT(val, (int)vs);
        o[no++] = '\r';
        o[no++] = '\n';
      }
      done = 1;
      continue;
    }
    OUT(w + l.start, l.end - l.start);
    if (insec) last_in_sec = no;
  }
  (void)last_in_sec;
  if (!done && key && val) {
    if (!insec) {
      if (no && o[no - 1] != '\n') {
        o[no++] = '\r';
        o[no++] = '\n';
      }
      o[no++] = '[';
      OUT(sec, (int)ss);
      o[no++] = ']';
      o[no++] = '\r';
      o[no++] = '\n';
    } else if (no && o[no - 1] != '\n') {
      o[no++] = '\r';
      o[no++] = '\n';
    }
    OUT(key, (int)ks);
    o[no++] = '=';
    OUT(val, (int)vs);
    o[no++] = '\r';
    o[no++] = '\n';
  }
#undef OUT
  if (w) k_free(w);
  h = cf(file, 0x40000000u, 0, 0, 2, 0x80, 0); /* GENERIC_WRITE, CREATE_ALWAYS */
  if (h == INVALID_HANDLE_VALUE) {
    k_free(o);
    return 0;
  }
  {
    char* a = (char*)k_malloc((unsigned)no + 1);
    DWORD put = 0;
    if (a) {
      for (i = 0; i < no; i++) a[i] = o[i] < 256 ? (char)o[i] : '?';
      wr(h, a, (DWORD)no, &put, 0);
      k_free(a);
    }
  }
  cl(h);
  k_free(o);
  return 1;
}
static WINAPI BOOL WriteProfileStringW(const wchar16* sec, const wchar16* key, const wchar16* val) {
  (void)sec; (void)key; (void)val;
  return 1;
}
static WINAPI DWORD GetPrivateProfileSectionNamesW(wchar16* out, DWORD size, const wchar16* file) {
  return GetPrivateProfileStringW(0, 0, 0, out, size, file);
}

/* ---------- user32 ---------- */
typedef LRESULT(WINAPI* sendmsg_fn)(HANDLE, DWORD, uintptr_t, intptr_t);
static int proc_is_wine(const void* proc);
static LRESULT ansi_text_msg(void* proc, HANDLE h, DWORD m, uintptr_t wp, intptr_t lp);
static int ansi_list_kind(HANDLE h, DWORD m);
static LRESULT ansi_list_msg(void* proc, HANDLE h, DWORD m, uintptr_t wp, intptr_t lp, int kind);
static WINAPI LRESULT SendMessageA(HANDLE h, DWORD m, uintptr_t wp, intptr_t lp) {
  sendmsg_fn f = W("SendMessageW", sendmsg_fn);
  if (m == 0x000C || m == 0x000D) { /* texto para um controle do WINE nao subclassificado: converte */
    typedef intptr_t(WINAPI * gwl_fn)(HANDLE, int);
    gwl_fn g = W("GetWindowLongPtrW", gwl_fn);
    void* proc = g ? (void*)g(h, -4) : 0; /* GWLP_WNDPROC */
    if (proc_is_wine(proc)) return ansi_text_msg(proc, h, m, wp, lp);
  }
  {
    int k = ansi_list_kind(h, m);
    if (k) {
      typedef intptr_t(WINAPI * gwl_fn)(HANDLE, int);
      gwl_fn g = W("GetWindowLongPtrW", gwl_fn);
      void* proc = g ? (void*)g(h, -4) : 0;
      if (proc_is_wine(proc)) return ansi_list_msg(proc, h, m, wp, lp, k);
    }
  }
  return f ? f(h, m, wp, lp) : 0;
}
static WINAPI BOOL PostMessageA(HANDLE h, DWORD m, uintptr_t wp, intptr_t lp) {
  typedef BOOL(WINAPI * fn)(HANDLE, DWORD, uintptr_t, intptr_t);
  fn f = W("PostMessageW", fn);
  return f ? f(h, m, wp, lp) : 0;
}
/* Texto de janela num programa ANSI (Delphi antigo: o firebird.tmp do Inno
 * 5.3). Aqui toda janela e Unicode por dentro: WM_SETTEXT com texto ANSI
 * virava titulo embaralhado e WM_GETTEXT gravava UTF-16 (o dobro de bytes)
 * no buffer ANSI do Delphi, que estourava ("Invalid pointer operation").
 * Para um procedimento do WINE (o DefWindowProc e os controles embutidos) o
 * texto e convertido (ANSI = Latin-1); para um do programa, passa como esta. */
static LRESULT wcall_text(void* proc, HANDLE h, DWORD m, uintptr_t wp, intptr_t lp) {
  if (proc) {
    typedef LRESULT(WINAPI * fn)(void*, HANDLE, DWORD, uintptr_t, intptr_t);
    fn f = W("CallWindowProcW", fn);
    return f ? f(proc, h, m, wp, lp) : 0;
  } else {
    sendmsg_fn f = W("DefWindowProcW", sendmsg_fn);
    return f ? f(h, m, wp, lp) : 0;
  }
}
static LRESULT ansi_text_msg(void* proc, HANDLE h, DWORD m, uintptr_t wp, intptr_t lp) {
  if (m == 0x000C && lp) { /* WM_SETTEXT */
    const uint8_t* a = (const uint8_t*)lp;
    size_t n = strlen((const char*)a), i;
    wchar16* w = (wchar16*)k_malloc((unsigned)(n + 1) * 2u);
    LRESULT r;
    if (!w) return 0;
    for (i = 0; i <= n; i++) w[i] = a[i];
    r = wcall_text(proc, h, m, wp, (intptr_t)w);
    k_free(w);
    return r;
  }
  if (m == 0x000D && lp && wp) { /* WM_GETTEXT: wp = tamanho do buffer em caracteres */
    wchar16* w = (wchar16*)k_malloc((unsigned)(wp + 1) * 2u);
    LRESULT r;
    if (!w) return 0;
    w[0] = 0;
    r = wcall_text(proc, h, m, wp, (intptr_t)w);
    if (r < 0) r = 0;
    if ((uintptr_t)r >= wp) r = (LRESULT)(wp - 1);
    w[r] = 0;
    w2a((char*)lp, w, (int)wp);
    k_free(w);
    return (LRESULT)strlen((const char*)lp);
  }
  return wcall_text(proc, h, m, wp, lp);
}
/* Texto de listbox/combobox num programa ANSI: a lista do WINE guarda
 * UTF-16, e o LB_ADDSTRING/CB_ADDSTRING do Inno Setup 5 (ANSI) chegava com
 * texto ANSI: dois bytes viravam um ideograma sem glifo ("????" nos
 * componentes do instalador do Firebird). 1 = manda texto, 2 = recebe texto.
 * Owner-draw sem HASSTRINGS: lp e o dado do item, passa como esta. */
static int ansi_list_kind(HANDLE h, DWORD m) {
  int k = 0, combo = m >= 0x140 && m < 0x160;
  typedef int32_t(WINAPI * gwl_fn)(HANDLE, int);
  gwl_fn g;
  DWORD st;
  switch (m) {
    case 0x143: case 0x14A: case 0x14C: case 0x14D: case 0x158:   /* CB_ADD/INSERT/FIND/SELECT/FINDEXACT */
    case 0x180: case 0x181: case 0x18C: case 0x18F: case 0x1A2:   /* LB_ADD/INSERT/SELECT/FIND/FINDEXACT */
      k = 1;
      break;
    case 0x148: case 0x189: /* CB_GETLBTEXT, LB_GETTEXT */
      k = 2;
      break;
    default:
      return 0;
  }
  g = W("GetWindowLongW", gwl_fn);
  st = g ? (DWORD)g(h, -16) : 0; /* GWL_STYLE */
  if ((st & 0x30) && !(st & (combo ? 0x200u : 0x40u))) return 0;
  return k;
}
static LRESULT ansi_list_msg(void* proc, HANDLE h, DWORD m, uintptr_t wp, intptr_t lp, int kind) {
  LRESULT r;
  if (!lp) return wcall_text(proc, h, m, wp, lp);
  if (kind == 1) {
    const uint8_t* a = (const uint8_t*)lp;
    size_t n = strlen((const char*)a), i;
    wchar16* w = (wchar16*)k_malloc((unsigned)(n + 1) * 2u);
    if (!w) return -1;
    for (i = 0; i <= n; i++) w[i] = a[i];
    r = wcall_text(proc, h, m, wp, (intptr_t)w);
    k_free(w);
    return r;
  } else {
    /* tamanho pelo GETTEXTLEN (0x149 / 0x18A), depois o texto em UTF-16 */
    LRESULT len = wcall_text(proc, h, m == 0x148 ? 0x149 : 0x18A, wp, 0);
    wchar16* w;
    if (len < 0) return len;
    w = (wchar16*)k_malloc((unsigned)(len + 1) * 2u);
    if (!w) return -1;
    w[0] = 0;
    r = wcall_text(proc, h, m, wp, (intptr_t)w);
    if (r < 0) {
      k_free(w);
      return r;
    }
    if (r > len) r = len;
    w[r] = 0;
    w2a((char*)lp, w, (int)len + 1);
    k_free(w);
    return (LRESULT)strlen((const char*)lp);
  }
}
static int proc_is_wine(const void* proc) { return wine_proc_own(proc); }
static WINAPI LRESULT DefWindowProcA(HANDLE h, DWORD m, uintptr_t wp, intptr_t lp) {
  return ansi_text_msg(0, h, m, wp, lp);
}
static WINAPI LRESULT CallWindowProcA(void* proc, HANDLE h, DWORD m, uintptr_t wp, intptr_t lp) {
  if (proc == (void*)DefWindowProcA) return DefWindowProcA(h, m, wp, lp);
  if ((m == 0x000C || m == 0x000D) && proc_is_wine(proc)) return ansi_text_msg(proc, h, m, wp, lp);
  if (proc_is_wine(proc)) {
    int k = ansi_list_kind(h, m);
    if (k) return ansi_list_msg(proc, h, m, wp, lp, k);
  }
  return wcall_text(proc, h, m, wp, lp);
}
static WINAPI BOOL PeekMessageA(void* msg, HANDLE h, DWORD a, DWORD b, DWORD rm) {
  typedef BOOL(WINAPI * fn)(void*, HANDLE, DWORD, DWORD, DWORD);
  fn f = W("PeekMessageW", fn);
  return f ? f(msg, h, a, b, rm) : 0;
}
static WINAPI LRESULT DispatchMessageA(const void* msg) {
  typedef LRESULT(WINAPI * fn)(const void*);
  fn f = W("DispatchMessageW", fn);
  return f ? f(msg) : 0;
}
static WINAPI BOOL IsDialogMessageA(HANDLE h, void* msg) {
  typedef BOOL(WINAPI * fn)(HANDLE, void*);
  fn f = W("IsDialogMessageW", fn);
  return f ? f(h, msg) : 0;
}
static WINAPI int32_t GetWindowLongA(HANDLE h, int i) {
  typedef int32_t(WINAPI * fn)(HANDLE, int);
  fn f = W("GetWindowLongW", fn);
  return f ? f(h, i) : 0;
}
static WINAPI int32_t SetWindowLongA(HANDLE h, int i, int32_t v) {
  typedef int32_t(WINAPI * fn)(HANDLE, int, int32_t);
  fn f = W("SetWindowLongW", fn);
  return f ? f(h, i, v) : 0;
}
static WINAPI DWORD GetClassLongW(HANDLE h, int i) {
  typedef uintptr_t(WINAPI * fn)(HANDLE, int);
  fn f = W("GetClassLongPtrW", fn);
  return f ? (DWORD)f(h, i) : 0;
}
static WINAPI DWORD SetClassLongW(HANDLE h, int i, int32_t v) {
  typedef uintptr_t(WINAPI * fn)(HANDLE, int, intptr_t);
  fn f = W("SetClassLongPtrW", fn);
  return f ? (DWORD)f(h, i, v) : 0;
}
static WINAPI wchar16* CharNextW(const wchar16* p) { return (wchar16*)(p && *p ? p + 1 : p); }
static WINAPI char* CharLowerA(char* p) {
  if ((uintptr_t)p < 0x10000) return (char*)(uintptr_t)wlow((wchar16)(uintptr_t)p);
  {
    char* q;
    for (q = p; *q; q++) *q = (char)wlow((uint8_t)*q);
  }
  return p;
}
static WINAPI DWORD CharUpperBuffW(wchar16* p, DWORD n) {
  DWORD i;
  for (i = 0; p && i < n; i++) p[i] = wup(p[i]);
  return n;
}
static WINAPI DWORD CharLowerBuffW(wchar16* p, DWORD n) {
  DWORD i;
  for (i = 0; p && i < n; i++) p[i] = wlow(p[i]);
  return n;
}
static WINAPI DWORD CharUpperBuffA(char* p, DWORD n) {
  DWORD i;
  for (i = 0; p && i < n; i++) p[i] = (char)wup((uint8_t)p[i]);
  return n;
}
/* caret: nao desenhado ainda */
static WINAPI BOOL CreateCaret(HANDLE h, HANDLE bmp, int w, int hh) {
  (void)h; (void)bmp; (void)w; (void)hh;
  return 1;
}
static WINAPI BOOL caret_ok(void) { return 1; }
static WINAPI BOOL caret_ok1(void* a) {
  (void)a;
  return 1;
}
static WINAPI BOOL SetCaretPos(int x, int y) {
  (void)x; (void)y;
  return 1;
}
static WINAPI BOOL GetCaretPos(int32_t* pt) {
  if (pt) pt[0] = pt[1] = 0;
  return 1;
}
static WINAPI HANDLE GetCursor(void) {
  typedef HANDLE(WINAPI * fn)(HANDLE, const void*);
  fn f = W("LoadCursorW", fn);
  return f ? f(0, (const void*)32512) : 0; /* IDC_ARROW */
}
static WINAPI BOOL LockWindowUpdate(HANDLE h) {
  (void)h;
  return 1;
}
static WINAPI BOOL GetUpdateRect(HANDLE h, int32_t* rc, BOOL erase) {
  (void)h; (void)erase;
  if (rc) rc[0] = rc[1] = rc[2] = rc[3] = 0;
  return 0;
}
static WINAPI BOOL SubtractRect(int32_t* d, const int32_t* a, const int32_t* b) {
  int32_t r[4];
  memcpy(r, a, 16);
  if (b[0] <= a[0] && b[2] >= a[2]) { /* cobre a largura toda */
    if (b[1] <= a[1] && b[3] > a[1]) r[1] = b[3];
    else if (b[3] >= a[3] && b[1] < a[3]) r[3] = b[1];
  } else if (b[1] <= a[1] && b[3] >= a[3]) { /* cobre a altura toda */
    if (b[0] <= a[0] && b[2] > a[0]) r[0] = b[2];
    else if (b[2] >= a[2] && b[0] < a[2]) r[2] = b[0];
  }
  memcpy(d, r, 16);
  return r[0] < r[2] && r[1] < r[3];
}
static WINAPI HANDLE GetDCEx(HANDLE h, HANDLE rgn, DWORD fl) {
  typedef HANDLE(WINAPI * fn)(HANDLE);
  fn f = W("GetDC", fn);
  (void)rgn; (void)fl;
  return f ? f(h) : 0;
}
/* DeferWindowPos: aplicado na hora */
static WINAPI HANDLE BeginDeferWindowPos(int n) {
  (void)n;
  return (HANDLE)(uintptr_t)0xDEF0;
}
static WINAPI HANDLE DeferWindowPos(HANDLE d, HANDLE h, HANDLE after, int x, int y, int cx, int cy, DWORD fl) {
  typedef BOOL(WINAPI * fn)(HANDLE, HANDLE, int, int, int, int, DWORD);
  fn f = W("SetWindowPos", fn);
  if (f) f(h, after, x, y, cx, cy, fl);
  return d;
}
static WINAPI BOOL EndDeferWindowPos(HANDLE d) {
  (void)d;
  return 1;
}
/* ACCEL (fVirt, tecla, comando; 6 bytes) -> o formato do recurso, que o
 * TranslateAcceleratorW (uimisc.c) le: 8 bytes, a ultima com 0x80 */
static WINAPI HANDLE CreateAcceleratorTableW(const void* a, int n) {
  const uint8_t* s = (const uint8_t*)a;
  uint16_t* t;
  int i;
  if (!a || n <= 0) return 0;
  t = (uint16_t*)wzalloc((size_t)n * 8);
  if (!t) return 0;
  for (i = 0; i < n; i++) {
    t[i * 4] = (uint16_t)(s[i * 6] & 0x7F) | (i == n - 1 ? 0x80 : 0);
    memcpy(&t[i * 4 + 1], s + i * 6 + 2, 2);
    memcpy(&t[i * 4 + 2], s + i * 6 + 4, 2);
  }
  return (HANDLE)t;
}
static WINAPI LRESULT DefFrameProcW(HANDLE h, HANDLE client, DWORD m, uintptr_t wp, intptr_t lp) {
  (void)client;
  return DefWindowProcA(h, m, wp, lp);
}
static WINAPI HANDLE LoadKeyboardLayoutW(const wchar16* id, DWORD fl) {
  (void)id; (void)fl;
  return (HANDLE)(uintptr_t)0x04160416;
}
static WINAPI HANDLE ActivateKeyboardLayout(HANDLE h, DWORD fl) {
  (void)fl;
  return h ? h : (HANDLE)(uintptr_t)0x04160416;
}

/* ---------- comctl32: barras de rolagem "planas" = as normais ---------- */
static WINAPI BOOL InitializeFlatSB(HANDLE h) {
  (void)h;
  return 1;
}
static WINAPI long UninitializeFlatSB(HANDLE h) {
  (void)h;
  return 0;
}
static WINAPI BOOL FlatSB_SetScrollProp(HANDLE h, unsigned idx, intptr_t v, BOOL redraw) {
  (void)h; (void)idx; (void)v; (void)redraw;
  return 1;
}
static WINAPI BOOL FlatSB_GetScrollProp(HANDLE h, int idx, int* v) {
  (void)h; (void)idx;
  if (v) *v = 0;
  return 1;
}
static WINAPI int FlatSB_SetScrollPos(HANDLE h, int bar, int pos, BOOL redraw) {
  typedef int(WINAPI * fn)(HANDLE, int, int, BOOL);
  fn f = W("SetScrollPos", fn);
  return f ? f(h, bar, pos, redraw) : 0;
}
static WINAPI int FlatSB_GetScrollPos(HANDLE h, int bar) {
  typedef int(WINAPI * fn)(HANDLE, int);
  fn f = W("GetScrollPos", fn);
  return f ? f(h, bar) : 0;
}
static WINAPI int FlatSB_SetScrollInfo(HANDLE h, int bar, void* si, BOOL redraw) {
  typedef int(WINAPI * fn)(HANDLE, int, void*, BOOL);
  fn f = W("SetScrollInfo", fn);
  return f ? f(h, bar, si, redraw) : 0;
}
static WINAPI BOOL FlatSB_GetScrollInfo(HANDLE h, int bar, void* si) {
  typedef BOOL(WINAPI * fn)(HANDLE, int, void*);
  fn f = W("GetScrollInfo", fn);
  return f ? f(h, bar, si) : 0;
}
static WINAPI BOOL FlatSB_SetScrollRange(HANDLE h, int bar, int lo, int hi, BOOL redraw) {
  typedef BOOL(WINAPI * fn)(HANDLE, int, int, int, BOOL);
  fn f = W("SetScrollRange", fn);
  return f ? f(h, bar, lo, hi, redraw) : 0;
}
static WINAPI BOOL FlatSB_GetScrollRange(HANDLE h, int bar, int* lo, int* hi) {
  typedef BOOL(WINAPI * fn)(HANDLE, int, int*, int*);
  fn f = W("GetScrollRange", fn);
  return f ? f(h, bar, lo, hi) : 0;
}
static WINAPI BOOL FlatSB_ShowScrollBar(HANDLE h, int bar, BOOL show) {
  typedef BOOL(WINAPI * fn)(HANDLE, int, BOOL);
  fn f = W("ShowScrollBar", fn);
  return f ? f(h, bar, show) : 0;
}
static WINAPI BOOL FlatSB_EnableScrollBar(HANDLE h, unsigned bar, unsigned arrows) {
  typedef BOOL(WINAPI * fn)(HANDLE, unsigned, unsigned);
  fn f = W("EnableScrollBar", fn);
  return f ? f(h, bar, arrows) : 0;
}
static WINAPI BOOL ms_TrackMouseEvent(void* tme) {
  typedef BOOL(WINAPI * fn)(void*);
  fn f = W("TrackMouseEvent", fn);
  return f ? f(tme) : 0;
}

/* ---------- Uniscribe e WIC: sem implementacao, falha (o chamador tem
 * caminho sem eles) ---------- */
static WINAPI long ScriptItemize(const wchar16* s, int n, int max, const void* c, const void* st, void* items,
                                 int* count) {
  (void)s; (void)n; (void)max; (void)c; (void)st; (void)items;
  if (count) *count = 0;
  return (long)0x80004005; /* E_FAIL */
}
static WINAPI long ScriptShape(HANDLE dc, void* cache, const wchar16* s, int n, int max, void* sa, uint16_t* glyphs,
                               uint16_t* clust, void* va, int* count) {
  (void)dc; (void)cache; (void)s; (void)n; (void)max; (void)sa; (void)glyphs; (void)clust; (void)va;
  if (count) *count = 0;
  return (long)0x80004005;
}
static WINAPI long WICConvertBitmapSource(const void* fmt, void* src, void** out) {
  (void)fmt; (void)src;
  if (out) *out = 0;
  return (long)0x80004001; /* E_NOTIMPL */
}

/* ---------- versoes A do kernel32/advapi32 (CRT do VC8, Firebird) ---------- */
static wchar16* dupw(const char* s) { return s ? wdup8to16(s) : 0; }
#define FREEW(p) do { if (p) k_free(p); } while (0)
typedef HANDLE(WINAPI* open3w_fn)(DWORD, BOOL, const wchar16*);
static HANDLE open3a(const char* fn, DWORD acc, BOOL inh, const char* name) {
  open3w_fn f = W(fn, open3w_fn);
  wchar16* w = dupw(name);
  HANDLE h = f ? f(acc, inh, w) : 0;
  FREEW(w);
  return h;
}
static WINAPI HANDLE OpenFileMappingA(DWORD a, BOOL i, const char* n) { return open3a("OpenFileMappingW", a, i, n); }
static WINAPI HANDLE OpenEventA(DWORD a, BOOL i, const char* n) { return open3a("OpenEventW", a, i, n); }
static WINAPI HANDLE OpenMutexA(DWORD a, BOOL i, const char* n) { return open3a("OpenMutexW", a, i, n); }
static WINAPI BOOL CopyFileA(const char* a, const char* b, BOOL fail) {
  typedef BOOL(WINAPI * fn)(const wchar16*, const wchar16*, BOOL);
  fn f = W("CopyFileW", fn);
  wchar16 *x = dupw(a), *y = dupw(b);
  BOOL r = f && x && y ? f(x, y, fail) : 0;
  FREEW(x);
  FREEW(y);
  return r;
}
typedef BOOL(WINAPI* path1_fn)(const wchar16*);
static BOOL path1(const char* fn, const char* a) {
  path1_fn f = W(fn, path1_fn);
  wchar16* x = dupw(a);
  BOOL r = f && x ? f(x) : 0;
  FREEW(x);
  return r;
}
static WINAPI BOOL SetCurrentDirectoryA(const char* a) { return path1("SetCurrentDirectoryW", a); }
static WINAPI BOOL RemoveDirectoryA(const char* a) { return path1("RemoveDirectoryW", a); }
static WINAPI DWORD GetDriveTypeA(const char* a) {
  typedef DWORD(WINAPI * fn)(const wchar16*);
  fn f = W("GetDriveTypeW", fn);
  wchar16* x = dupw(a);
  DWORD r = f ? f(x) : 3;
  FREEW(x);
  return r;
}
static WINAPI BOOL SetFileAttributesA(const char* a, DWORD at) {
  typedef BOOL(WINAPI * fn)(const wchar16*, DWORD);
  fn f = W("SetFileAttributesW", fn);
  wchar16* x = dupw(a);
  BOOL r = f && x ? f(x, at) : 0;
  FREEW(x);
  return r;
}
static WINAPI BOOL MoveFileA(const char* a, const char* b) {
  typedef BOOL(WINAPI * fn)(const wchar16*, const wchar16*);
  fn f = W("MoveFileW", fn);
  wchar16 *x = dupw(a), *y = dupw(b);
  BOOL r = f && x && y ? f(x, y) : 0;
  FREEW(x);
  FREEW(y);
  return r;
}
static WINAPI BOOL GetDiskFreeSpaceA(const char* r, DWORD* spc, DWORD* bps, DWORD* fr, DWORD* tot) {
  typedef BOOL(WINAPI * fn)(const wchar16*, DWORD*, DWORD*, DWORD*, DWORD*);
  fn f = W("GetDiskFreeSpaceW", fn);
  wchar16* x = dupw(r);
  BOOL v = f ? f(x, spc, bps, fr, tot) : 0;
  FREEW(x);
  return v;
}
static WINAPI BOOL GetVolumeInformationA(const char* root, char* name, DWORD nn, DWORD* serial, DWORD* maxlen,
                                        DWORD* fl, char* fs, DWORD nfs) {
  typedef BOOL(WINAPI * fn)(const wchar16*, wchar16*, DWORD, DWORD*, DWORD*, DWORD*, wchar16*, DWORD);
  fn f = W("GetVolumeInformationW", fn);
  wchar16 wn[64], wf[32];
  wchar16* x = dupw(root);
  BOOL r = f ? f(x, wn, 64, serial, maxlen, fl, wf, 32) : 0;
  FREEW(x);
  if (r) {
    if (name && nn) w2a(name, wn, (int)nn);
    if (fs && nfs) w2a(fs, wf, (int)nfs);
  }
  return r;
}
static WINAPI BOOL GetComputerNameA(char* buf, DWORD* n) {
  typedef BOOL(WINAPI * fn)(wchar16*, DWORD*);
  fn f = W("GetComputerNameW", fn);
  wchar16 w[64];
  DWORD k = 64;
  if (!f || !n || !f(w, &k)) return 0;
  if (*n <= k) {
    *n = k + 1;
    wset_lasterr(111); /* ERROR_BUFFER_OVERFLOW */
    return 0;
  }
  w2a(buf, w, (int)*n);
  *n = k;
  return 1;
}
static WINAPI BOOL GetUserNameA(char* buf, DWORD* n) {
  typedef BOOL(WINAPI * fn)(wchar16*, DWORD*);
  fn f = W("GetUserNameW", fn);
  wchar16 w[128];
  DWORD k = 128;
  if (!f || !n || !f(w, &k)) return 0;
  if (*n < k) {
    *n = k;
    wset_lasterr(122); /* ERROR_INSUFFICIENT_BUFFER */
    return 0;
  }
  w2a(buf, w, (int)*n);
  *n = k;
  return 1;
}
static WINAPI BOOL SetCriticalSectionSpinCount(void* cs, DWORD n) {
  (void)cs; (void)n;
  return 0;
}
static WINAPI unsigned SetHandleCount(unsigned n) { return n; }
static WINAPI char* GetEnvironmentStrings(void) {
  typedef char*(WINAPI * fn)(void);
  fn f = W("GetEnvironmentStringsA", fn);
  return f ? f() : 0;
}
static WINAPI int LCMapStringA(DWORD lcid, DWORD fl, const char* src, int n, char* dst, int dn) {
  typedef int(WINAPI * fn)(DWORD, DWORD, const wchar16*, int, wchar16*, int);
  fn f = W("LCMapStringW", fn);
  wchar16 *ws, *wd;
  int i, len, r;
  if (!f || !src) return 0;
  len = n < 0 ? (int)strlen(src) + 1 : n;
  ws = (wchar16*)k_malloc((unsigned)(len + 1) * 2);
  wd = (wchar16*)k_malloc((unsigned)(len * 2 + 2) * 2);
  if (!ws || !wd) {
    FREEW(ws);
    FREEW(wd);
    return 0;
  }
  for (i = 0; i < len; i++) ws[i] = (uint8_t)src[i];
  r = f(lcid, fl, ws, len, wd, len * 2 + 1);
  if (r > 0 && dn) {
    if (r > dn) r = 0;
    else
      for (i = 0; i < r; i++) dst[i] = wd[i] < 256 ? (char)wd[i] : '?';
  }
  k_free(ws);
  k_free(wd);
  return r;
}
static WINAPI BOOL GetStringTypeA(DWORD lcid, DWORD type, const char* src, int n, uint16_t* out) {
  typedef BOOL(WINAPI * fn)(DWORD, const wchar16*, int, uint16_t*);
  fn f = W("GetStringTypeW", fn);
  wchar16* ws;
  int i, len;
  BOOL r;
  (void)lcid;
  if (!f || !src) return 0;
  len = n < 0 ? (int)strlen(src) + 1 : n;
  ws = (wchar16*)k_malloc((unsigned)(len + 1) * 2);
  if (!ws) return 0;
  for (i = 0; i < len; i++) ws[i] = (uint8_t)src[i];
  r = f(type, ws, len, out);
  k_free(ws);
  return r;
}
typedef int(WINAPI* datefmt_fn)(DWORD, DWORD, const void*, const wchar16*, wchar16*, int);
static int datefmt_a(const char* fn, DWORD lcid, DWORD fl, const void* st, const char* fmt, char* buf, int n) {
  datefmt_fn f = W(fn, datefmt_fn);
  wchar16 out[128];
  wchar16* wf = dupw(fmt);
  int r = f ? f(lcid, fl, st, wf, out, 128) : 0;
  FREEW(wf);
  if (r > 0 && n) {
    if (r > n) return 0;
    w2a(buf, out, r);
  }
  return r;
}
static WINAPI int GetTimeFormatA(DWORD l, DWORD f, const void* st, const char* fmt, char* b, int n) {
  return datefmt_a("GetTimeFormatW", l, f, st, fmt, b, n);
}
static WINAPI int GetDateFormatA(DWORD l, DWORD f, const void* st, const char* fmt, char* b, int n) {
  return datefmt_a("GetDateFormatW", l, f, st, fmt, b, n);
}
static WINAPI BOOL EnumSystemLocalesA(void* fn, DWORD fl) {
  (void)fn; (void)fl;
  return 1;
}
/* RegQueryValueExA: o nome e os valores de texto convertidos */
static WINAPI long RegQueryValueExA(HANDLE k, const char* name, DWORD* res, DWORD* type, uint8_t* data, DWORD* size) {
  typedef long(WINAPI * fn)(HANDLE, const wchar16*, DWORD*, DWORD*, uint8_t*, DWORD*);
  fn f = W("RegQueryValueExW", fn);
  wchar16* wn = dupw(name);
  DWORD t = 0, ws = 0;
  long r;
  uint8_t* buf;
  if (!f) return 2;
  r = f(k, wn, res, &t, 0, &ws);
  if (r != 0) {
    FREEW(wn);
    return r;
  }
  buf = (uint8_t*)k_malloc(ws + 2);
  if (!buf) {
    FREEW(wn);
    return 8;
  }
  r = f(k, wn, res, &t, buf, &ws);
  FREEW(wn);
  if (r == 0) {
    int str = t == 1 || t == 2 || t == 7; /* SZ, EXPAND_SZ, MULTI_SZ */
    DWORD need = str ? ws / 2 : ws, i;
    if (type) *type = t;
    if (data && size && *size < need) r = 234; /* ERROR_MORE_DATA */
    else if (data) {
      if (str)
        for (i = 0; i < need; i++) data[i] = ((wchar16*)buf)[i] < 256 ? (uint8_t)((wchar16*)buf)[i] : '?';
      else
        memcpy(data, buf, need);
    }
    if (size) *size = need;
  }
  k_free(buf);
  return r;
}
static WINAPI BOOL CryptAcquireContextA(void* out, const char* c, const char* p, DWORD t, DWORD fl) {
  typedef BOOL(WINAPI * fn)(void*, const wchar16*, const wchar16*, DWORD, DWORD);
  fn f = W("CryptAcquireContextW", fn);
  wchar16 *x = dupw(c), *y = dupw(p);
  BOOL r = f ? f(out, x, y, t, fl) : 0;
  FREEW(x);
  FREEW(y);
  return r;
}
/* seguranca de arquivos e rede do mpr: sem suporte, erro (devolver 0 seria
 * "sucesso" com o buffer de saida cheio de lixo) */
static WINAPI DWORD GetNamedSecurityInfoA(const char* n, int t, DWORD si, void** o, void** g, void** d, void** sa,
                                          void** sd) {
  (void)n; (void)t; (void)si;
  if (o) *o = 0;
  if (g) *g = 0;
  if (d) *d = 0;
  if (sa) *sa = 0;
  if (sd) *sd = 0;
  return 120;
}
static WINAPI DWORD SetNamedSecurityInfoA(char* n, int t, DWORD si, void* o, void* g, void* d, void* sa) {
  (void)n; (void)t; (void)si; (void)o; (void)g; (void)d; (void)sa;
  return 120;
}
static WINAPI DWORD SetEntriesInAclA(unsigned n, void* e, void* old, void** out) {
  (void)n; (void)e; (void)old;
  if (out) *out = 0;
  return 120;
}
static WINAPI DWORD WNetGetUniversalNameA(const char* path, DWORD level, void* buf, DWORD* size) {
  (void)path; (void)level; (void)buf; (void)size;
  return 2250; /* ERROR_NOT_CONNECTED: caminho local */
}
static WINAPI DWORD WNetOpenEnumA(DWORD sc, DWORD ty, DWORD use, void* res, HANDLE* h) {
  (void)sc; (void)ty; (void)use; (void)res;
  if (h) *h = 0;
  return 1222; /* ERROR_NO_NETWORK */
}
static WINAPI DWORD WNetEnumResourceA(HANDLE h, DWORD* n, void* buf, DWORD* size) {
  (void)h; (void)buf; (void)size;
  if (n) *n = 0;
  return 259; /* ERROR_NO_MORE_ITEMS */
}
static WINAPI char* CharLowerBuffA_(char* p, DWORD n) {
  DWORD i;
  for (i = 0; p && i < n; i++) p[i] = (char)wlow((uint8_t)p[i]);
  return p;
}
/* wsprintfA/W e wvsprintfA/W: no maximo 1024 caracteres, como no Windows.
 * O va_list e o da ABI do Windows (no x64, char* de 8 em 8 bytes). */
static WINAPI int wvsprintfA(char* buf, const char* fmt, __builtin_ms_va_list ap) {
  typedef int(WCDECL * fn)(char*, size_t, const char*, __builtin_ms_va_list);
  fn f = W("_vsnprintf", fn);
  int r;
  if (!f || !buf) return 0;
  r = f(buf, 1024, fmt, ap);
  if (r < 0 || r >= 1024) {
    buf[1023] = 0;
    r = 1023;
  }
  return r;
}
static WINAPI int wvsprintfW(wchar16* buf, const wchar16* fmt, __builtin_ms_va_list ap) {
  typedef int(WCDECL * fn)(uint64_t, wchar16*, size_t, const wchar16*, void*, __builtin_ms_va_list);
  fn f = W("__stdio_common_vswprintf", fn);
  int r;
  if (!f || !buf) return 0;
  r = f(2, buf, 1024, fmt, 0, ap); /* _CRT_INTERNAL_PRINTF_LEGACY_VSPRINTF_NULL_TERMINATION */
  if (r < 0 || r >= 1024) {
    buf[1023] = 0;
    r = 1023;
  }
  return r;
}
static WCDECL int wsprintfA(char* buf, const char* fmt, ...) {
  __builtin_ms_va_list ap;
  int r;
  __builtin_ms_va_start(ap, fmt);
  r = wvsprintfA(buf, fmt, ap);
  __builtin_ms_va_end(ap);
  return r;
}
static WCDECL int wsprintfW(wchar16* buf, const wchar16* fmt, ...) {
  __builtin_ms_va_list ap;
  int r;
  __builtin_ms_va_start(ap, fmt);
  r = wvsprintfW(buf, fmt, ap);
  __builtin_ms_va_end(ap);
  return r;
}

/* ---------- rpcrt4: UUID em texto (o x64 tem a W no winui.c) ----------
 * O extrator do .NET 4.6.2 (ndp462-web) monta a pasta temporaria com o
 * UuidToStringW; o stub "devolve 0" deixava o texto vazio e ele saia com 112
 * (ERROR_DISK_FULL, "not enough disk space"). */
static void uuid_text(const uint8_t* g, char* s) {
  static const char hx[] = "0123456789abcdef";
  static const int order[] = {3, 2, 1, 0, -1, 5, 4, -1, 7, 6, -1, 8, 9, -1, 10, 11, 12, 13, 14, 15};
  int i, o = 0;
  for (i = 0; i < (int)(sizeof(order) / sizeof(order[0])); i++) {
    if (order[i] < 0) {
      s[o++] = '-';
    } else {
      s[o++] = hx[g[order[i]] >> 4];
      s[o++] = hx[g[order[i]] & 15];
    }
  }
  s[o] = 0;
}
static WINAPI long UuidToStringW(const uint8_t* g, wchar16** out) {
  char t[40];
  wchar16* s;
  int i;
  if (!g || !out) return 87;
  s = (wchar16*)wheap_alloc(37 * 2);
  if (!s) return 14; /* RPC_S_OUT_OF_MEMORY */
  uuid_text(g, t);
  for (i = 0; i <= 36; i++) s[i] = (wchar16)(uint8_t)t[i];
  *out = s;
  return 0;
}
static WINAPI long UuidToStringA(const uint8_t* g, char** out) {
  char* s;
  if (!g || !out) return 87;
  s = (char*)wheap_alloc(37);
  if (!s) return 14;
  uuid_text(g, s);
  *out = s;
  return 0;
}
static WINAPI long RpcStringFreeW(void** s) {
  if (s && *s) {
    wheap_free(*s);
    *s = 0;
  }
  return 0;
}

/* ---------- o que os instaladores NSIS (x64) importam ---------- */
static WINAPI wchar16* CharPrevW(const wchar16* start, const wchar16* p) {
  return (wchar16*)(p && start && p > start ? p - 1 : start);
}
static WINAPI long RegEnumKeyW(HANDLE h, DWORD idx, wchar16* name, DWORD cch) {
  typedef long(WINAPI * fn)(HANDLE, DWORD, wchar16*, DWORD*, DWORD*, wchar16*, DWORD*, void*);
  fn f = W("RegEnumKeyExW", fn);
  DWORD n = cch;
  return f ? f(h, idx, name, &n, 0, 0, 0, 0) : 259; /* ERROR_NO_MORE_ITEMS */
}
/* MSGBOXPARAMSW: so texto, titulo e estilo (sem icone proprio nem ajuda) */
struct msgboxparamsw {
  DWORD cb;
  HANDLE owner, inst;
  const wchar16 *text, *caption;
  DWORD style;
};
static WINAPI int MessageBoxIndirectW(const struct msgboxparamsw* p) {
  typedef int(WINAPI * fn)(HANDLE, const wchar16*, const wchar16*, DWORD);
  fn f = W("MessageBoxW", fn);
  if (!p || !f) return 0;
  return f(p->owner, p->text, p->caption, p->style & 0xFFFF7FFFu); /* sem MB_USERICON */
}
static WINAPI long SHCLSIDFromString(const wchar16* s, uint8_t* out) {
  typedef long(WINAPI * fn)(const wchar16*, uint8_t*);
  fn f = W("CLSIDFromString", fn);
  return f ? f(s, out) : (long)0x800401F3; /* CO_E_CLASSSTRING */
}
/* ---------- Inno Setup ANSI (firebird.exe, Inno 5.3) ----------
 * O SetupLdr procura os proprios recursos com FindResourceA e anda nos
 * caminhos com CharPrevA; com o "devolve 0" quebrava na partida (acesso a 0). */
static wchar16* res_name16(const char* s) {
  /* id numerico (MAKEINTRESOURCE) passa como esta */
  return (uintptr_t)s < 0x10000 ? (wchar16*)s : wdup8to16(s);
}
static WINAPI HANDLE FindResourceA(HANDLE mod, const char* name, const char* type) {
  typedef HANDLE(WINAPI * fn)(HANDLE, const wchar16*, const wchar16*);
  fn f = W("FindResourceW", fn);
  wchar16* n = res_name16(name);
  wchar16* t = res_name16(type);
  HANDLE r = f ? f(mod, n, t) : 0;
  if ((uintptr_t)name >= 0x10000) k_free(n);
  if ((uintptr_t)type >= 0x10000) k_free(t);
  return r;
}
static WINAPI char* CharPrevA(const char* start, const char* cur) {
  return (char*)(cur > start ? cur - 1 : start);
}
static WINAPI BOOL LookupPrivilegeValueA(const char* sys, const char* name, uint64_t* luid) {
  typedef BOOL(WINAPI * fn)(const wchar16*, const wchar16*, uint64_t*);
  fn f = W("LookupPrivilegeValueW", fn);
  wchar16* sw = sys ? wdup8to16(sys) : 0;
  wchar16* nw = name ? wdup8to16(name) : 0;
  BOOL r = f ? f(sw, nw, luid) : 0;
  k_free(sw);
  k_free(nw);
  return r;
}
/* ---------- camada ANSI (programas Delphi antigos, nao-Unicode) ----------
 * O firebird.tmp (Inno Setup 5.3 ANSI) chama as versoes "A" de dezenas de
 * funcoes que aqui so existiam em "W"; com o "devolve 0" ele parava em
 * "Error creating window class" (GetClassInfoA). Cada uma converte os textos
 * (ANSI = Latin-1, como o a2w) e chama a W. */
#define AW(name, type) __typeof__(type) f_ = W(name, type)
static wchar16* adup(const char* s) { return (uintptr_t)s < 0x10000 ? (wchar16*)s : wdup8to16(s); }
static void afree(const char* orig, wchar16* w) {
  if ((uintptr_t)orig >= 0x10000) k_free(w);
}
static wchar16* adupn(const char* s, int n, int* outn) {
  wchar16* w;
  int i;
  if (n < 0) n = s ? (int)strlen(s) : 0;
  w = (wchar16*)k_malloc((unsigned)(n + 1) * 2u);
  if (!w) return 0;
  for (i = 0; i < n; i++) w[i] = (uint8_t)s[i];
  w[n] = 0;
  if (outn) *outn = n;
  return w;
}
struct wndclassa_ {
  uint32_t style;
  void* proc;
  int cls_extra, wnd_extra;
  HANDLE inst, icon, cursor, brush;
  const void* menu;
  const void* name;
};
static WINAPI BOOL GetClassInfoA(HANDLE inst, const char* name, struct wndclassa_* out) {
  AW("GetClassInfoW", BOOL(WINAPI*)(HANDLE, const wchar16*, struct wndclassa_*));
  wchar16* n = adup(name);
  BOOL r = f_ && out ? f_(inst, n, out) : 0;
  afree(name, n);
  if (r) {
    out->name = name; /* os nomes do W apontariam para texto UTF-16 */
    out->menu = 0;
  }
  return r;
}
static WINAPI int DrawTextA(HANDLE dc, const char* s, int n, void* rc, DWORD fmt) {
  AW("DrawTextW", int(WINAPI*)(HANDLE, const wchar16*, int, void*, DWORD));
  int wn = 0, r;
  wchar16* w = s ? adupn(s, n, &wn) : 0;
  r = f_ && w ? f_(dc, w, wn, rc, fmt & ~0x10000u /* DT_MODIFYSTRING */) : 0;
  k_free(w);
  return r;
}
static WINAPI BOOL GetTextExtentPoint32A(HANDLE dc, const char* s, int n, void* sz) {
  AW("GetTextExtentPoint32W", BOOL(WINAPI*)(HANDLE, const wchar16*, int, void*));
  int wn = 0;
  BOOL r;
  wchar16* w = adupn(s, n, &wn);
  r = f_ && w ? f_(dc, w, wn, sz) : 0;
  k_free(w);
  return r;
}
static WINAPI BOOL GetTextExtentPointA(HANDLE dc, const char* s, int n, void* sz) {
  return GetTextExtentPoint32A(dc, s, n, sz);
}
/* TEXTMETRIC: 11 LONG; W tem 4 WCHAR e A 4 BYTE; depois 5 BYTE */
static WINAPI BOOL GetTextMetricsA(HANDLE dc, uint8_t* tm) {
  AW("GetTextMetricsW", BOOL(WINAPI*)(HANDLE, uint8_t*));
  uint8_t w[64];
  int i;
  if (!f_ || !tm || !f_(dc, w)) return 0;
  memcpy(tm, w, 44);
  for (i = 0; i < 4; i++) {
    uint16_t c = *(uint16_t*)(w + 44 + 2 * i);
    tm[44 + i] = (uint8_t)(c < 256 ? c : '?');
  }
  memcpy(tm + 48, w + 52, 5);
  return 1;
}
/* LOGFONT: 5 LONG + 8 BYTE (28), depois o nome: 32 CHAR (A) ou 32 WCHAR (W) */
static void lf_a2w(uint8_t* w, const uint8_t* a) {
  int i;
  memcpy(w, a, 28);
  for (i = 0; i < 32; i++) ((uint16_t*)(w + 28))[i] = a[28 + i];
  ((uint16_t*)(w + 28))[31] = 0;
}
static void lf_w2a(uint8_t* a, const uint8_t* w) {
  int i;
  memcpy(a, w, 28);
  for (i = 0; i < 32; i++) {
    uint16_t c = ((const uint16_t*)(w + 28))[i];
    a[28 + i] = (uint8_t)(c < 256 ? c : '?');
  }
  a[28 + 31] = 0;
}
static WINAPI HANDLE CreateFontIndirectA(const uint8_t* lfa) {
  AW("CreateFontIndirectW", HANDLE(WINAPI*)(const uint8_t*));
  uint8_t w[92];
  if (!f_ || !lfa) return 0;
  lf_a2w(w, lfa);
  return f_(w);
}
static WINAPI int GetObjectA(HANDLE h, int n, void* buf) {
  AW("GetObjectW", int(WINAPI*)(HANDLE, int, void*));
  if (!f_) return 0;
  if (buf && n == 60) { /* LOGFONTA */
    uint8_t w[92];
    int r = f_(h, 92, w);
    if (r == 92) {
      lf_w2a((uint8_t*)buf, w);
      return 60;
    }
    if (r > 0 && r <= 60) memcpy(buf, w, (size_t)r);
    return r;
  }
  return f_(h, n, buf);
}
static WINAPI HANDLE LoadIconA(HANDLE inst, const char* name) {
  AW("LoadIconW", HANDLE(WINAPI*)(HANDLE, const wchar16*));
  wchar16* n = adup(name);
  HANDLE r = f_ ? f_(inst, n) : 0;
  afree(name, n);
  return r;
}
static WINAPI HANDLE LoadBitmapA(HANDLE inst, const char* name) {
  AW("LoadBitmapW", HANDLE(WINAPI*)(HANDLE, const wchar16*));
  wchar16* n = adup(name);
  HANDLE r = f_ ? f_(inst, n) : 0;
  afree(name, n);
  return r;
}
static WINAPI int GetWindowTextA(HANDLE h, char* buf, int n) {
  AW("GetWindowTextW", int(WINAPI*)(HANDLE, wchar16*, int));
  wchar16 w[1024];
  int r;
  int wget_text_a_app(HANDLE h, char* buf, int n);
  if (!f_ || !buf || n <= 0) return 0;
  r = wget_text_a_app(h, buf, n);
  if (r >= 0) return r;
  r = f_(h, w, n < 1024 ? n : 1024);
  w2a(buf, w, n);
  return r > 0 ? (int)strlen(buf) : 0;
}
static WINAPI BOOL SetPropA(HANDLE h, const char* name, HANDLE v) {
  AW("SetPropW", BOOL(WINAPI*)(HANDLE, const wchar16*, HANDLE));
  wchar16* n = adup(name);
  BOOL r = f_ ? f_(h, n, v) : 0;
  afree(name, n);
  return r;
}
static WINAPI HANDLE GetPropA(HANDLE h, const char* name) {
  AW("GetPropW", HANDLE(WINAPI*)(HANDLE, const wchar16*));
  wchar16* n = adup(name);
  HANDLE r = f_ ? f_(h, n) : 0;
  afree(name, n);
  return r;
}
static WINAPI HANDLE RemovePropA(HANDLE h, const char* name) {
  AW("RemovePropW", HANDLE(WINAPI*)(HANDLE, const wchar16*));
  wchar16* n = adup(name);
  HANDLE r = f_ ? f_(h, n) : 0;
  afree(name, n);
  return r;
}
static WINAPI HANDLE FindWindowA(const char* cls, const char* title) {
  AW("FindWindowW", HANDLE(WINAPI*)(const wchar16*, const wchar16*));
  wchar16* c = cls ? adup(cls) : 0;
  wchar16* t = title ? adup(title) : 0;
  HANDLE r = f_ ? f_(c, t) : 0;
  if (cls) afree(cls, c);
  if (title) afree(title, t);
  return r;
}
static WINAPI intptr_t SendMessageTimeoutA(HANDLE h, DWORD m, uintptr_t wp_, intptr_t lp, DWORD fl, DWORD ms,
                                           uintptr_t* res) {
  AW("SendMessageTimeoutW", intptr_t(WINAPI*)(HANDLE, DWORD, uintptr_t, intptr_t, DWORD, DWORD, uintptr_t*));
  return f_ ? f_(h, m, wp_, lp, fl, ms, res) : 0;
}
static WINAPI BOOL SendNotifyMessageA(HANDLE h, DWORD m, uintptr_t wp_, intptr_t lp) {
  AW("SendNotifyMessageW", BOOL(WINAPI*)(HANDLE, DWORD, uintptr_t, intptr_t));
  return f_ ? f_(h, m, wp_, lp) : 0;
}
static WINAPI HANDLE SetWindowsHookExA(int id, void* proc, HANDLE inst, DWORD tid) {
  AW("SetWindowsHookExW", HANDLE(WINAPI*)(int, void*, HANDLE, DWORD));
  return f_ ? f_(id, proc, inst, tid) : 0;
}
static WINAPI DWORD MapVirtualKeyA(DWORD code, DWORD type) {
  AW("MapVirtualKeyW", DWORD(WINAPI*)(DWORD, DWORD));
  return f_ ? f_(code, type) : 0;
}
static WINAPI DWORD MapVirtualKeyExA(DWORD code, DWORD type, HANDLE hkl) {
  AW("MapVirtualKeyExW", DWORD(WINAPI*)(DWORD, DWORD, HANDLE));
  return f_ ? f_(code, type, hkl) : 0;
}
/* ToUnicode/ToAscii(Ex): o ToUnicodeEx do fill.c (SDL 1.2 traduz as teclas assim) */
static WINAPI int ToUnicode(DWORD vk, DWORD sc, const uint8_t* st, wchar16* out, int n, DWORD fl) {
  AW("ToUnicodeEx", int(WINAPI*)(DWORD, DWORD, const uint8_t*, wchar16*, int, DWORD, HANDLE));
  return f_ ? f_(vk, sc, st, out, n, fl, 0) : 0;
}
static WINAPI int ToAsciiEx(DWORD vk, DWORD sc, const uint8_t* st, uint16_t* out, DWORD fl, HANDLE hkl) {
  wchar16 w[4];
  int r;
  AW("ToUnicodeEx", int(WINAPI*)(DWORD, DWORD, const uint8_t*, wchar16*, int, DWORD, HANDLE));
  if (!f_ || !out) return 0;
  r = f_(vk, sc, st, w, 4, fl, hkl);
  if (r > 0) out[0] = (uint16_t)(w[0] < 256 ? w[0] : '?');
  if (r > 1) out[0] |= (uint16_t)((w[1] < 256 ? w[1] : '?') << 8);
  return r > 2 ? 2 : r;
}
static WINAPI int ToAscii(DWORD vk, DWORD sc, const uint8_t* st, uint16_t* out, DWORD fl) {
  return ToAsciiEx(vk, sc, st, out, fl, 0);
}

/* msvcrt antigo: tabela de tipos de caractere (_pctype aponta para ctab+1,
 * para que ctab[-1] = EOF valha) e gmtime com time_t de 32 bits */
/* _UPPER 1, _LOWER 2, _DIGIT 4, _SPACE 8, _PUNCT 0x10, _CONTROL 0x20,
 * _BLANK 0x40, _HEX 0x80, _ALPHA 0x100; ctab[0] e o EOF */
static const unsigned short ctab[257] = {
    0x0, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x68, 0x28, 0x28, 0x28, 0x28, 0x20, 0x20, 0x20,
    0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x48, 0x10, 0x10,
    0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x84, 0x84, 0x84, 0x84, 0x84,
    0x84, 0x84, 0x84, 0x84, 0x84, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x181, 0x181, 0x181, 0x181, 0x181,
    0x181, 0x101, 0x101, 0x101, 0x101, 0x101, 0x101, 0x101, 0x101, 0x101, 0x101, 0x101, 0x101, 0x101, 0x101,
    0x101, 0x101, 0x101, 0x101, 0x101, 0x101, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x182, 0x182, 0x182, 0x182,
    0x182, 0x182, 0x102, 0x102, 0x102, 0x102, 0x102, 0x102, 0x102, 0x102, 0x102, 0x102, 0x102, 0x102, 0x102,
    0x102, 0x102, 0x102, 0x102, 0x102, 0x102, 0x102, 0x10, 0x10, 0x10, 0x10, 0x20};
static const unsigned short* pctype_ptr = ctab + 1;
static WCDECL int _isctype(int c, int mask) {
  if (c < -1 || c > 255) return 0;
  return ctab[c + 1] & mask;
}
typedef WCDECL void* (*gmtime64_fn)(const int64_t*);
static WCDECL void* gmtime32(const int32_t* t) {
  int64_t t64;
  gmtime64_fn g = (gmtime64_fn)builtin_lookup("_gmtime64");
  if (!t || !g) return 0;
  t64 = *t;
  return g(&t64);
}

/* Atomos locais (AddAtomA/FindAtomA/GetAtomNameA): por processo. O runtime
 * antigo do mingw (w32_sharedptr) guarda bits de um ponteiro DESTE processo
 * no nome; com os globais (que ficam para sempre) a 2a execucao achava os da
 * 1a e usava um ponteiro morto. */
#define LATOM_MAX 256
struct latoms {
  char* name[LATOM_MAX];
};
static struct latoms* latoms_get(void) {
  struct wproc* p = wp();
  if (!p->latoms) {
    struct latoms* a = (struct latoms*)k_malloc(sizeof(struct latoms));
    if (a) memset(a, 0, sizeof(*a));
    p->latoms = a;
  }
  return (struct latoms*)p->latoms;
}
static int latom_ieq(const char* a, const char* b) {
  for (; *a && *b; a++, b++) {
    char x = *a >= 'a' && *a <= 'z' ? *a - 32 : *a, y = *b >= 'a' && *b <= 'z' ? *b - 32 : *b;
    if (x != y) return 0;
  }
  return *a == *b;
}
static WINAPI uint16_t FindAtomA(const char* s) {
  struct latoms* a = latoms_get();
  int i;
  if ((uintptr_t)s < 0x10000) return (uint16_t)(uintptr_t)s;
  if (!a) return 0;
  for (i = 0; i < LATOM_MAX; i++)
    if (a->name[i] && latom_ieq(a->name[i], s)) return (uint16_t)(0xC000 + i);
  return 0;
}
static WINAPI uint16_t AddAtomA(const char* s) {
  struct latoms* a = latoms_get();
  uint16_t r = FindAtomA(s);
  int i;
  if (r || (uintptr_t)s < 0x10000 || !a) return r;
  for (i = 0; i < LATOM_MAX; i++)
    if (!a->name[i]) {
      size_t n = strlen(s);
      a->name[i] = (char*)k_malloc((unsigned)n + 1);
      if (!a->name[i]) return 0;
      memcpy(a->name[i], s, n + 1);
      return (uint16_t)(0xC000 + i);
    }
  return 0;
}
static WINAPI uint16_t DeleteAtom(uint16_t at) {
  struct latoms* a = latoms_get();
  int i = at - 0xC000;
  if (a && i >= 0 && i < LATOM_MAX && a->name[i]) {
    k_free(a->name[i]);
    a->name[i] = 0;
    return 0;
  }
  return at;
}
static WINAPI unsigned GetAtomNameA(uint16_t at, char* buf, int n) {
  struct latoms* a = latoms_get();
  int i = at - 0xC000, k;
  if (!a || !buf || n <= 0 || i < 0 || i >= LATOM_MAX || !a->name[i]) return 0;
  for (k = 0; k < n - 1 && a->name[i][k]; k++) buf[k] = a->name[i][k];
  buf[k] = 0;
  return (unsigned)k;
}
static WINAPI BOOL ReplyMessage(intptr_t r) {
  (void)r;
  return 0; /* nao veio de outra thread */
}
static WINAPI DWORD GetShortPathNameA(const char* lng, char* shrt, DWORD n) {
  AW("GetShortPathNameW", DWORD(WINAPI*)(const wchar16*, wchar16*, DWORD));
  wchar16 w[600];
  wchar16* l = lng ? adup(lng) : 0;
  DWORD r = f_ && l ? f_(l, w, 600) : 0;
  if (lng) afree(lng, l);
  if (r && r < 600) {
    if (shrt && n > r) w2a(shrt, w, (int)n);
    else return r + 1;
  }
  return r;
}
static WINAPI BOOL MoveFileExA(const char* a, const char* b, DWORD fl) {
  AW("MoveFileExW", BOOL(WINAPI*)(const wchar16*, const wchar16*, DWORD));
  wchar16* wa = a ? adup(a) : 0;
  wchar16* wb = b ? adup(b) : 0;
  BOOL r = f_ ? f_(wa, wb, fl) : 0;
  if (a) afree(a, wa);
  if (b) afree(b, wb);
  return r;
}
static WINAPI HANDLE ShellExecuteA(HANDLE h, const char* op, const char* file, const char* par, const char* dir,
                                   int show) {
  AW("ShellExecuteW", HANDLE(WINAPI*)(HANDLE, const wchar16*, const wchar16*, const wchar16*, const wchar16*, int));
  wchar16* o = op ? adup(op) : 0;
  wchar16* f = file ? adup(file) : 0;
  wchar16* p = par ? adup(par) : 0;
  wchar16* d = dir ? adup(dir) : 0;
  HANDLE r = f_ ? f_(h, o, f, p, d, show) : 0;
  if (op) afree(op, o);
  if (file) afree(file, f);
  if (par) afree(par, p);
  if (dir) afree(dir, d);
  return r;
}
/* SHELLEXECUTEINFOA: o mesmo arranjo do W com char*. Era um stub que
 * devolvia falha: o Inno Setup ANSI do Firebird dizia "Unable to execute
 * file: http://www.firebirdsql.org//afterinstall ... code 2" no fim. */
struct shexinfo_a {
  DWORD size, mask;
  HANDLE hwnd;
  const void* verb;
  const void* file;
  const void* params;
  const void* dir;
  int show;
  HANDLE inst;
  void* idlist;
  const void* cls;
  HANDLE keyclass;
  DWORD hotkey;
  HANDLE icon;
  HANDLE process;
};
static WINAPI BOOL ShellExecuteExA(struct shexinfo_a* i) {
  AW("ShellExecuteExW", BOOL(WINAPI*)(struct shexinfo_a*));
  struct shexinfo_a w;
  BOOL r;
  if (!i || !f_) return 0;
  w = *i;
  w.verb = i->verb ? adup((const char*)i->verb) : 0;
  w.file = i->file ? adup((const char*)i->file) : 0;
  w.params = i->params ? adup((const char*)i->params) : 0;
  w.dir = i->dir ? adup((const char*)i->dir) : 0;
  w.cls = 0; /* SEE_MASK_CLASSNAME: o W nao usa */
  r = f_(&w);
  if (i->verb) afree((const char*)i->verb, (wchar16*)w.verb);
  if (i->file) afree((const char*)i->file, (wchar16*)w.file);
  if (i->params) afree((const char*)i->params, (wchar16*)w.params);
  if (i->dir) afree((const char*)i->dir, (wchar16*)w.dir);
  i->inst = w.inst;
  i->process = w.process;
  return r;
}
/* NOTIFYICONDATAA -> W (o fbserver.exe x64 do Firebird poe o icone na
 * bandeja e saia com 0xC0000139 sem a funcao). Mesmos campos, textos em
 * CHAR; a versao antiga (cbSize ate a dica de 64) so tem ate szTip. */
struct nida_a {
  DWORD cb;
  HANDLE hwnd;
  DWORD id, flags, cbmsg;
  HANDLE icon;
  char tip[128];
  DWORD state, statemask;
  char info[256];
  DWORD timeout;
  char title[64];
  DWORD infoflags;
  uint8_t guid[16];
  HANDLE balloon;
};
struct nida_w {
  DWORD cb;
  HANDLE hwnd;
  DWORD id, flags, cbmsg;
  HANDLE icon;
  wchar16 tip[128];
  DWORD state, statemask;
  wchar16 info[256];
  DWORD timeout;
  wchar16 title[64];
  DWORD infoflags;
  uint8_t guid[16];
  HANDLE balloon;
};
static void nida_cp(wchar16* d, const char* s, int max) {
  int i;
  for (i = 0; i < max - 1 && s[i]; i++) d[i] = (uint8_t)s[i];
  d[i] = 0;
}
static WINAPI BOOL Shell_NotifyIconA(DWORD msg, const struct nida_a* a) {
  AW("Shell_NotifyIconW", BOOL(WINAPI*)(DWORD, const struct nida_w*));
  struct nida_w w;
  size_t v1 = __builtin_offsetof(struct nida_a, tip) + 64;
  if (!a || !f_) return 0;
  memset(&w, 0, sizeof(w));
  w.cb = sizeof(w);
  w.hwnd = a->hwnd;
  w.id = a->id;
  w.flags = a->flags;
  w.cbmsg = a->cbmsg;
  w.icon = a->icon;
  if (a->cb <= v1) {
    nida_cp(w.tip, a->tip, 64);
  } else {
    nida_cp(w.tip, a->tip, 128);
    w.state = a->state;
    w.statemask = a->statemask;
    nida_cp(w.info, a->info, 256);
    w.timeout = a->timeout;
    nida_cp(w.title, a->title, 64);
    w.infoflags = a->infoflags;
    if (a->cb >= __builtin_offsetof(struct nida_a, balloon)) memcpy(w.guid, a->guid, 16);
  }
  return f_(msg, &w);
}
/* ---- registro ---- */
static WINAPI long RegCreateKeyExA(HANDLE k, const char* sub, DWORD res, char* cls, DWORD opt, DWORD sam, void* sa,
                                   HANDLE* out, DWORD* disp) {
  AW("RegCreateKeyExW", long(WINAPI*)(HANDLE, const wchar16*, DWORD, wchar16*, DWORD, DWORD, void*, HANDLE*, DWORD*));
  wchar16* s = sub ? adup(sub) : 0;
  long r = f_ ? f_(k, s, res, 0, opt, sam, sa, out, disp) : 2;
  (void)cls;
  if (sub) afree(sub, s);
  return r;
}
static int reg_is_text(DWORD t) { return t == 1 || t == 2 || t == 7; } /* SZ, EXPAND_SZ, MULTI_SZ */
static WINAPI long RegSetValueExA(HANDLE k, const char* name, DWORD res, DWORD type, const uint8_t* data, DWORD cb) {
  AW("RegSetValueExW", long(WINAPI*)(HANDLE, const wchar16*, DWORD, DWORD, const uint8_t*, DWORD));
  wchar16* n = name ? adup(name) : 0;
  long r;
  if (!f_) return 2;
  if (reg_is_text(type) && data) {
    wchar16* w = (wchar16*)k_malloc((cb + 2) * 2u);
    DWORD i;
    if (!w) {
      if (name) afree(name, n);
      return 8;
    }
    for (i = 0; i < cb; i++) w[i] = data[i];
    w[cb] = 0;
    r = f_(k, n, res, type, (const uint8_t*)w, cb * 2);
    k_free(w);
  } else {
    r = f_(k, n, res, type, data, cb);
  }
  if (name) afree(name, n);
  return r;
}
static WINAPI long RegDeleteKeyA(HANDLE k, const char* sub) {
  AW("RegDeleteKeyW", long(WINAPI*)(HANDLE, const wchar16*));
  wchar16* s = sub ? adup(sub) : 0;
  long r = f_ ? f_(k, s) : 2;
  if (sub) afree(sub, s);
  return r;
}
static WINAPI long RegDeleteValueA(HANDLE k, const char* name) {
  AW("RegDeleteValueW", long(WINAPI*)(HANDLE, const wchar16*));
  wchar16* n = name ? adup(name) : 0;
  long r = f_ ? f_(k, n) : 2;
  if (name) afree(name, n);
  return r;
}
static WINAPI long RegEnumKeyExA(HANDLE k, DWORD i, char* name, DWORD* cname, DWORD* res, char* cls, DWORD* ccls,
                                 void* ft) {
  AW("RegEnumKeyExW", long(WINAPI*)(HANDLE, DWORD, wchar16*, DWORD*, DWORD*, wchar16*, DWORD*, void*));
  wchar16 w[260];
  DWORD wn = 260;
  long r;
  (void)cls;
  if (ccls) *ccls = 0;
  if (!f_ || !name || !cname) return 87;
  r = f_(k, i, w, &wn, res, 0, 0, ft);
  if (r == 0) {
    if (wn + 1 > *cname) return 234; /* ERROR_MORE_DATA */
    w2a(name, w, (int)*cname);
    *cname = wn;
  }
  return r;
}
static WINAPI long RegEnumValueA(HANDLE k, DWORD i, char* name, DWORD* cname, DWORD* res, DWORD* type, uint8_t* data,
                                 DWORD* cb) {
  AW("RegEnumValueW", long(WINAPI*)(HANDLE, DWORD, wchar16*, DWORD*, DWORD*, DWORD*, uint8_t*, DWORD*));
  wchar16 w[1024];
  DWORD wn = 1024, t = 0, wcb = 0;
  uint8_t* wd = 0;
  long r;
  if (!f_ || !name || !cname) return 87;
  if (cb) {
    wcb = (*cb + 1) * 2;
    wd = (uint8_t*)k_malloc(wcb + 2);
  }
  r = f_(k, i, w, &wn, res, &t, wd, cb ? &wcb : 0);
  if (r == 0 || r == 234) {
    if (wn + 1 > *cname) r = 234;
    else {
      w2a(name, w, (int)*cname);
      *cname = wn;
    }
    if (type) *type = t;
    if (cb) {
      if (reg_is_text(t)) {
        DWORD n = wcb / 2, j;
        if (data && r == 0 && wd) {
          if (n > *cb) r = 234;
          else
            for (j = 0; j < n; j++) data[j] = (uint8_t)(((uint16_t*)wd)[j] < 256 ? ((uint16_t*)wd)[j] : '?');
        }
        *cb = n;
      } else {
        if (data && r == 0 && wd) {
          if (wcb > *cb) r = 234;
          else memcpy(data, wd, wcb);
        }
        *cb = wcb;
      }
    }
  }
  k_free(wd);
  return r;
}
static WINAPI long RegQueryInfoKeyA(HANDLE k, char* cls, DWORD* ccls, DWORD* res, DWORD* nsub, DWORD* maxsub,
                                    DWORD* maxcls, DWORD* nval, DWORD* maxname, DWORD* maxval, DWORD* sd, void* ft) {
  AW("RegQueryInfoKeyW", long(WINAPI*)(HANDLE, wchar16*, DWORD*, DWORD*, DWORD*, DWORD*, DWORD*, DWORD*, DWORD*,
                                      DWORD*, DWORD*, void*));
  if (cls && ccls && *ccls) cls[0] = 0;
  if (ccls) *ccls = 0;
  return f_ ? f_(k, 0, 0, res, nsub, maxsub, maxcls, nval, maxname, maxval, sd, ft) : 2;
}
/* ---- INI ---- */
static WINAPI DWORD GetPrivateProfileStringA(const char* sec, const char* key, const char* def, char* out, DWORD n,
                                             const char* file) {
  AW("GetPrivateProfileStringW",
     DWORD(WINAPI*)(const wchar16*, const wchar16*, const wchar16*, wchar16*, DWORD, const wchar16*));
  wchar16* s = sec ? adup(sec) : 0;
  wchar16* k = key ? adup(key) : 0;
  wchar16* d = def ? adup(def) : 0;
  wchar16* fl = file ? adup(file) : 0;
  wchar16* w = (wchar16*)k_malloc((n + 2) * 2u);
  DWORD r = 0, i;
  if (f_ && w && out && n) {
    memset(w, 0, (n + 2) * 2u);
    r = f_(s, k, d, w, n, fl);
    /* lista de chaves/secoes (sec ou key NULL) termina em dois zeros */
    for (i = 0; i < r + 2 && i < n; i++) out[i] = (char)(w[i] < 256 ? w[i] : '?');
    if (r < n) out[r] = 0;
  }
  k_free(w);
  if (sec) afree(sec, s);
  if (key) afree(key, k);
  if (def) afree(def, d);
  if (file) afree(file, fl);
  return r;
}
static WINAPI BOOL WritePrivateProfileStringA(const char* sec, const char* key, const char* val, const char* file) {
  AW("WritePrivateProfileStringW", BOOL(WINAPI*)(const wchar16*, const wchar16*, const wchar16*, const wchar16*));
  wchar16* s = sec ? adup(sec) : 0;
  wchar16* k = key ? adup(key) : 0;
  wchar16* v = val ? adup(val) : 0;
  wchar16* fl = file ? adup(file) : 0;
  BOOL r = f_ ? f_(s, k, v, fl) : 0;
  if (sec) afree(sec, s);
  if (key) afree(key, k);
  if (val) afree(val, v);
  if (file) afree(file, fl);
  return r;
}
static WINAPI DWORD GetProfileStringA(const char* sec, const char* key, const char* def, char* out, DWORD n) {
  return GetPrivateProfileStringA(sec, key, def, out, n, "win.ini");
}
static WINAPI BOOL WriteProfileStringA(const char* sec, const char* key, const char* val) {
  return WritePrivateProfileStringA(sec, key, val, "win.ini");
}
/* ---- versao ---- */
static WINAPI DWORD GetFileVersionInfoSizeA(const char* f, DWORD* h) {
  AW("GetFileVersionInfoSizeW", DWORD(WINAPI*)(const wchar16*, DWORD*));
  wchar16* w = f ? adup(f) : 0;
  DWORD r = f_ && w ? f_(w, h) : 0;
  if (f) afree(f, w);
  return r;
}
static WINAPI BOOL GetFileVersionInfoA(const char* f, DWORD h, DWORD n, void* d) {
  AW("GetFileVersionInfoW", BOOL(WINAPI*)(const wchar16*, DWORD, DWORD, void*));
  wchar16* w = f ? adup(f) : 0;
  BOOL r = f_ && w ? f_(w, h, n, d) : 0;
  if (f) afree(f, w);
  return r;
}
static WINAPI BOOL VerQueryValueA(const void* b, const char* sub, void** out, DWORD* n) {
  AW("VerQueryValueW", BOOL(WINAPI*)(const void*, const wchar16*, void**, DWORD*));
  wchar16* w = sub ? adup(sub) : 0;
  BOOL r = f_ && w ? f_(b, w, out, n) : 0;
  if (sub) afree(sub, w);
  return r;
}
/* ---- menus ---- */
static int menu_text(DWORD fl) { return !(fl & 0x4u) && !(fl & 0x100u) && !(fl & 0x800u); } /* BITMAP/OWNERDRAW/SEPARATOR */
static WINAPI BOOL AppendMenuA(HANDLE m, DWORD fl, uintptr_t id, const char* item) {
  AW("AppendMenuW", BOOL(WINAPI*)(HANDLE, DWORD, uintptr_t, const void*));
  int t = menu_text(fl) && item;
  wchar16* w = t ? adup(item) : (wchar16*)item;
  BOOL r = f_ ? f_(m, fl, id, w) : 0;
  if (t) afree(item, w);
  return r;
}
static WINAPI BOOL InsertMenuA(HANDLE m, DWORD pos, DWORD fl, uintptr_t id, const char* item) {
  AW("InsertMenuW", BOOL(WINAPI*)(HANDLE, DWORD, DWORD, uintptr_t, const void*));
  int t = menu_text(fl) && item;
  wchar16* w = t ? adup(item) : (wchar16*)item;
  BOOL r = f_ ? f_(m, pos, fl, id, w) : 0;
  if (t) afree(item, w);
  return r;
}
/* Item owner-draw cujo dwTypeData e uma legenda: o VCL do Delphi poe
 * MFT_OWNERDRAW nos itens dos submenus (por causa das imagens) e o
 * PChar(Caption) em dwTypeData. O menu do WINE nao manda WM_DRAWITEM, entao
 * o item vira texto comum e o WINE o desenha. */
int wmem_readable(const void* p, size_t n); /* vm.c */
static int menu_od_caption(const char* s) {
  int i;
  if ((uintptr_t)s < 0x10000 || !wmem_readable(s, 1)) return 0;
  for (i = 0; i < 256; i++) {
    uint8_t ch = (uint8_t)s[i];
    if (!ch) return i > 0;
    if (ch < 0x20 && ch != '\t') return 0;
    if (((uintptr_t)(s + i + 1) & 0xFFFu) == 0 && !wmem_readable(s + i + 1, 1)) return 0;
  }
  return 0;
}
/* MENUITEMINFO (32 bits): fMask +4, fType +8, dwTypeData +36. A copia em c
 * leva o texto convertido; devolve o UTF-16 a liberar (ou 0). */
static wchar16* menu_info_a2w(uint8_t* c, const uint8_t* mii) {
  DWORD mask, type, sz = *(const DWORD*)mii;
  char* txt;
  if (sz > 64) sz = 64;
  memset(c, 0, 64);
  memcpy(c, mii, sz);
  mask = *(DWORD*)(c + 4);
  type = *(DWORD*)(c + 8);
  txt = *(char**)(c + 36);
  if (!txt) return 0;
  if ((mask & 0x10u) && (type & 0x100u) && !(type & 0x804u) && menu_od_caption(txt)) {
    type &= ~0x100u; /* MFT_OWNERDRAW: vira MFT_STRING */
    *(DWORD*)(c + 8) = type;
  }
  if ((mask & 0x40u) || ((mask & 0x10u) && menu_text(type))) { /* MIIM_STRING / MIIM_TYPE texto */
    wchar16* w = adup(txt);
    *(wchar16**)(c + 36) = w;
    return (uintptr_t)txt >= 0x10000 ? w : 0;
  }
  return 0;
}
static WINAPI BOOL InsertMenuItemA(HANDLE m, DWORD item, BOOL bypos, const uint8_t* mii) {
  AW("InsertMenuItemW", BOOL(WINAPI*)(HANDLE, DWORD, BOOL, const uint8_t*));
  uint8_t c[64];
  wchar16* w;
  BOOL r;
  if (!f_ || !mii) return 0;
  w = menu_info_a2w(c, mii);
  r = f_(m, item, bypos, c);
  if (w) k_free(w);
  return r;
}
static WINAPI BOOL SetMenuItemInfoA(HANDLE m, DWORD item, BOOL bypos, const uint8_t* mii) {
  AW("SetMenuItemInfoW", BOOL(WINAPI*)(HANDLE, DWORD, BOOL, const uint8_t*));
  uint8_t c[64];
  wchar16* w;
  BOOL r;
  if (!f_ || !mii) return 0;
  w = menu_info_a2w(c, mii);
  r = f_(m, item, bypos, c);
  if (w) k_free(w);
  return r;
}
static WINAPI BOOL GetMenuItemInfoA(HANDLE m, DWORD item, BOOL bypos, uint8_t* mii) {
  AW("GetMenuItemInfoW", BOOL(WINAPI*)(HANDLE, DWORD, BOOL, uint8_t*));
  uint8_t c[64];
  wchar16 w[512];
  DWORD sz, mask, cch;
  char* txt;
  BOOL r;
  if (!f_ || !mii) return 0;
  sz = *(DWORD*)mii;
  if (sz > sizeof(c)) sz = sizeof(c);
  memset(c, 0, sizeof(c));
  memcpy(c, mii, sz);
  mask = *(DWORD*)(c + 4);
  txt = *(char**)(c + 36);
  cch = *(DWORD*)(c + 40);
  if (mask & 0x50u) { /* MIIM_STRING / MIIM_TYPE: texto num buffer nosso */
    w[0] = 0;
    *(wchar16**)(c + 36) = txt && cch ? w : 0;
    *(DWORD*)(c + 40) = cch < 512 ? cch : 512;
  }
  r = f_(m, item, bypos, c);
  if (r && (mask & 0x50u) && txt && cch) {
    w2a(txt, w, (int)cch);
    *(char**)(c + 36) = txt;
    *(DWORD*)(c + 40) = (DWORD)strlen(txt);
  } else if (mask & 0x50u) {
    *(char**)(c + 36) = txt;
  }
  memcpy(mii, c, sz);
  return r;
}
static WINAPI int GetMenuStringA(HANDLE m, DWORD id, char* buf, int n, DWORD fl) {
  AW("GetMenuStringW", int(WINAPI*)(HANDLE, DWORD, wchar16*, int, DWORD));
  wchar16 w[512];
  int r;
  if (!f_) return 0;
  w[0] = 0;
  r = f_(m, id, w, 512, fl);
  if (buf && n > 0) {
    w2a(buf, w, n);
    return (int)strlen(buf);
  }
  return r;
}
/* ---- o resto: respostas seguras ---- */
static WINAPI int GetKeyNameTextA(long lp, char* buf, int n) {
  (void)lp;
  if (buf && n > 0) buf[0] = 0;
  return 0;
}
static WINAPI HANDLE ExtractIconA(HANDLE inst, const char* f, DWORD i) {
  (void)inst; (void)f; (void)i;
  return 0;
}
static WINAPI uintptr_t SHGetFileInfoA(const char* p, DWORD attr, void* sfi, DWORD n, DWORD fl) {
  (void)p; (void)attr; (void)fl;
  if (sfi && n) memset(sfi, 0, n);
  return 0;
}
static WINAPI void* SHBrowseForFolderA(void* bi) {
  (void)bi;
  return 0; /* como se o usuario cancelasse */
}
static WINAPI BOOL SHGetPathFromIDListA(const void* pidl, char* path) {
  (void)pidl;
  if (path) path[0] = 0;
  return 0;
}
static WINAPI BOOL IsEqualGUID(const void* a, const void* b) { return a && b && !memcmp(a, b, 16); }
static WINAPI BOOL WinHelpA(HANDLE h, const char* f, DWORD c, uintptr_t d) {
  (void)h; (void)f; (void)c; (void)d;
  return 1;
}
static WINAPI BOOL TranslateMDISysAccel(HANDLE h, void* m) {
  (void)h; (void)m;
  return 0;
}
static WINAPI intptr_t DefFrameProcA(HANDLE h, HANDLE mdi, DWORD m, uintptr_t wp_, intptr_t lp) {
  AW("DefWindowProcW", intptr_t(WINAPI*)(HANDLE, DWORD, uintptr_t, intptr_t));
  (void)mdi;
  return f_ ? f_(h, m, wp_, lp) : 0;
}
static WINAPI intptr_t DefMDIChildProcA(HANDLE h, DWORD m, uintptr_t wp_, intptr_t lp) {
  AW("DefWindowProcW", intptr_t(WINAPI*)(HANDLE, DWORD, uintptr_t, intptr_t));
  return f_ ? f_(h, m, wp_, lp) : 0;
}
static WINAPI int AddFontResourceA(const char* f) {
  (void)f;
  return 1;
}
static WINAPI BOOL RemoveFontResourceA(const char* f) {
  (void)f;
  return 1;
}
static WINAPI DWORD WNetGetConnectionA(const char* local, char* remote, DWORD* n) {
  (void)local;
  if (remote && n && *n) remote[0] = 0;
  return 2250; /* ERROR_NOT_CONNECTED: unidade local */
}
static WINAPI BOOL IsBadWritePtr(void* p, uintptr_t n) {
  (void)n;
  return p == 0;
}
/* IBOConsole (Delphi 6): as quatro abaixo devolviam 0 (stub) e a
 * inicializacao parava em "Runtime error 217" */
static WINAPI BOOL IsBadReadPtr(const void* p, uintptr_t n) {
  (void)n;
  return p == 0;
}
static WINAPI int GetKeyboardType(int what) {
  return what == 0 ? 4 : what == 2 ? 12 : 0; /* teclado de 101/102 teclas, 12 F */
}
static WINAPI int GetClassNameA(HANDLE h, char* buf, int n) {
  AW("GetClassNameW", int(WINAPI*)(HANDLE, wchar16*, int));
  wchar16 w[256];
  int r;
  if (!f_ || !buf || n <= 0) return 0;
  r = f_(h, w, n < 256 ? n : 256);
  if (r <= 0) {
    buf[0] = 0;
    return 0;
  }
  w2a(buf, w, n);
  return (int)strlen(buf);
}
static WINAPI BOOL GetDiskFreeSpaceExA(const char* dir, uint64_t* avail, uint64_t* total, uint64_t* freeb) {
  AW("GetDiskFreeSpaceExW", BOOL(WINAPI*)(const wchar16*, uint64_t*, uint64_t*, uint64_t*));
  wchar16* x = dir ? adup(dir) : 0;
  BOOL r = f_ ? f_(x, avail, total, freeb) : 0;
  if (x) afree(dir, x);
  return r;
}
static WINAPI intptr_t DialogBoxParamA(HANDLE inst, const char* name, HANDLE owner, void* proc, intptr_t lp) {
  AW("DialogBoxParamW", intptr_t(WINAPI*)(HANDLE, const wchar16*, HANDLE, void*, intptr_t));
  wchar16* n = adup(name);
  intptr_t r = f_ ? f_(inst, n, owner, proc, lp) : -1;
  afree(name, n);
  return r;
}
static WINAPI HANDLE GlobalHandle(const void* p) { return (HANDLE)p; }
static WINAPI HANDLE GlobalReAlloc(HANDLE h, size_t n, DWORD fl) {
  void* p;
  size_t old;
  if (!h) return 0;
  if (fl & 0x80u) return h; /* GMEM_MODIFY */
  old = wheap_size(h);
  p = wheap_alloc(n ? n : 1);
  if (!p) return 0;
  memcpy(p, h, old < n ? old : n);
  if ((fl & 0x40u) && n > old) memset((uint8_t*)p + old, 0, n - old); /* GMEM_ZEROINIT */
  wheap_free(h);
  return p;
}
/* ---------- o que o GDK (GTK do Inkscape) pede na partida ---------- */
typedef void(WINAPI* setlasterr_fn)(DWORD);
static void set_err(DWORD e) {
  setlasterr_fn f = W("SetLastError", setlasterr_fn);
  if (f) f(e);
}
/* setupapi: nenhum dispositivo (o GDK procura os monitores para ler o EDID) */
static WINAPI HANDLE SetupDiGetClassDevsA(const void* guid, const char* en, HANDLE w, DWORD fl) {
  (void)guid; (void)en; (void)w; (void)fl;
  set_err(13); /* ERROR_INVALID_DATA */
  return (HANDLE)(intptr_t)-1;
}
static WINAPI BOOL SetupDiEnumDeviceInfo(HANDLE set, DWORD i, void* data) {
  (void)set; (void)i; (void)data;
  set_err(259); /* ERROR_NO_MORE_ITEMS */
  return 0;
}
static WINAPI BOOL SetupDiDestroyDeviceInfoList(HANDLE set) {
  (void)set;
  return 1;
}
static WINAPI BOOL SetupDiGetDevicePropertyW(HANDLE set, void* d, const void* key, DWORD* type, void* buf,
                                             DWORD size, DWORD* req, DWORD fl) {
  (void)set; (void)d; (void)key; (void)type; (void)buf; (void)size; (void)req; (void)fl;
  set_err(1168); /* ERROR_NOT_FOUND */
  return 0;
}
/* O resto da setupapi e da cfgmgr32, tambem "nenhum dispositivo". No x64 um
 * import que faltava aqui virava o stub que encerra o processo: o renderer do
 * Discord (procura de HID/USB do Chromium) saia com 0xC0000139 na partida e
 * a janela principal ficava so com a cor de fundo (16/12/2026). O conjunto
 * vazio e um handle de mentira, para quem compara com INVALID_HANDLE_VALUE
 * seguir para a enumeracao, que nao acha nada. */
#define DEVSET_EMPTY ((HANDLE)(uintptr_t)0x5E7D0)
static WINAPI HANDLE SetupDiGetClassDevsW(const void* guid, const void* en, HANDLE w, DWORD fl) {
  (void)guid; (void)en; (void)w; (void)fl;
  return DEVSET_EMPTY;
}
static WINAPI HANDLE SetupDiGetClassDevsExW(const void* guid, const void* en, HANDLE w, DWORD fl, HANDLE set,
                                            const void* mach, void* res) {
  (void)guid; (void)en; (void)w; (void)fl; (void)set; (void)mach; (void)res;
  return DEVSET_EMPTY;
}
static WINAPI HANDLE SetupDiCreateDeviceInfoList(const void* guid, HANDLE w) {
  (void)guid; (void)w;
  return DEVSET_EMPTY;
}
static WINAPI BOOL SetupDiEnumDeviceInterfaces(HANDLE set, void* d, const void* guid, DWORD i, void* data) {
  (void)set; (void)d; (void)guid; (void)i; (void)data;
  set_err(259); /* ERROR_NO_MORE_ITEMS */
  return 0;
}
static WINAPI BOOL SetupDiGetDeviceInterfaceDetailW(HANDLE set, void* ifd, void* det, DWORD size, DWORD* req,
                                                    void* d) {
  (void)set; (void)ifd; (void)det; (void)size; (void)d;
  if (req) *req = 0;
  set_err(0xE000020Bu); /* ERROR_NO_SUCH_DEVINST */
  return 0;
}
static WINAPI BOOL SetupDiGetDeviceInterfaceDetailA(HANDLE set, void* ifd, void* det, DWORD size, DWORD* req,
                                                    void* d) {
  return SetupDiGetDeviceInterfaceDetailW(set, ifd, det, size, req, d);
}
static WINAPI BOOL SetupDiGetDeviceRegistryPropertyW(HANDLE set, void* d, DWORD prop, DWORD* type, void* buf,
                                                     DWORD size, DWORD* req) {
  (void)set; (void)d; (void)prop; (void)type; (void)buf; (void)size; (void)req;
  set_err(0xE000020Bu);
  return 0;
}
static WINAPI BOOL SetupDiGetDeviceRegistryPropertyA(HANDLE set, void* d, DWORD prop, DWORD* type, void* buf,
                                                     DWORD size, DWORD* req) {
  return SetupDiGetDeviceRegistryPropertyW(set, d, prop, type, buf, size, req);
}
static WINAPI BOOL SetupDiOpenDeviceInfoW(HANDLE set, const void* id, HANDLE w, DWORD fl, void* d) {
  (void)set; (void)id; (void)w; (void)fl; (void)d;
  set_err(0xE000020Bu);
  return 0;
}
static WINAPI BOOL SetupDiOpenDeviceInterfaceW(HANDLE set, const void* path, DWORD fl, void* ifd) {
  (void)set; (void)path; (void)fl; (void)ifd;
  set_err(0xE000020Bu);
  return 0;
}
static WINAPI HANDLE SetupDiOpenDevRegKey(HANDLE set, void* d, DWORD scope, DWORD prof, DWORD kt, DWORD sam) {
  (void)set; (void)d; (void)scope; (void)prof; (void)kt; (void)sam;
  set_err(0xE000020Bu);
  return (HANDLE)(intptr_t)-1;
}
/* shell32: estado de notificacao do usuario. O Discord pergunta antes de
 * mostrar uma notificacao; sem a funcao o processo saia com 0xC0000139.
 * QUNS_ACCEPTS_NOTIFICATIONS = 5. */
static WINAPI long SHQueryUserNotificationState(DWORD* st) {
  if (!st) return (long)0x80070057; /* E_INVALIDARG */
  *st = 5;
  return 0;
}
/* cfgmgr32 (CONFIGRET): lista de IDs vazia, nenhum no de dispositivo */
#define CR_SUCCESS_ 0u
#define CR_NO_SUCH_DEVNODE_ 0x0Du
#define CR_NO_SUCH_VALUE_ 0x25u
static WINAPI DWORD CM_Get_Device_ID_List_SizeW(DWORD* len, const void* filter, DWORD fl) {
  (void)filter; (void)fl;
  if (len) *len = 1; /* so o 0 que fecha a lista */
  return CR_SUCCESS_;
}
static WINAPI DWORD CM_Get_Device_ID_ListW(const void* filter, uint16_t* buf, DWORD len, DWORD fl) {
  (void)filter; (void)fl;
  if (buf && len) buf[0] = 0;
  return CR_SUCCESS_;
}
static WINAPI DWORD CM_Locate_DevNodeW(DWORD* dn, const void* id, DWORD fl) {
  (void)id; (void)fl;
  if (dn) *dn = 0;
  return CR_NO_SUCH_DEVNODE_;
}
static WINAPI DWORD CM_Get_Parent(DWORD* dn, DWORD child, DWORD fl) {
  (void)child; (void)fl;
  if (dn) *dn = 0;
  return CR_NO_SUCH_DEVNODE_;
}
static WINAPI DWORD CM_Get_DevNode_PropertyW(DWORD dn, const void* key, DWORD* type, void* buf, DWORD* size,
                                             DWORD fl) {
  (void)dn; (void)key; (void)type; (void)buf; (void)fl;
  if (size) *size = 0;
  return CR_NO_SUCH_DEVNODE_;
}
static WINAPI DWORD CM_Get_Device_IDW(DWORD dn, uint16_t* buf, DWORD len, DWORD fl) {
  (void)dn; (void)fl;
  if (buf && len) buf[0] = 0;
  return CR_NO_SUCH_DEVNODE_;
}
static WINAPI unsigned RegisterClipboardFormatA(const char* name) {
  typedef unsigned(WINAPI * fn)(const wchar16*);
  fn f = W("RegisterClipboardFormatW", fn);
  wchar16 w[256];
  if (!f || !name) return 0;
  a2w(w, name, 256);
  return f(w);
}
static WINAPI BOOL GetKeyboardLayoutNameA(char* out) {
  if (!out) return 0;
  strcpy(out, "00000416"); /* pt-BR, como o ActivateKeyboardLayout daqui */
  return 1;
}
static WINAPI long GetProcessDpiAwareness(HANDLE h, int* v) {
  (void)h;
  if (!v) return (long)0x80070057;
  *v = 1; /* PROCESS_SYSTEM_DPI_AWARE */
  return 0;
}
/* o fontconfig pergunta as pastas do Windows nas versoes A (UTF-8: GetACP = 65001) */
static DWORD put_a(const wchar16* w, char* out, DWORD n) {
  char tmp[600];
  int k = wutf16_to_8(w, (int)wstrlen16(w), tmp, (int)sizeof(tmp) - 1);
  if (k < 0) k = 0;
  tmp[k] = 0;
  if (!out || (DWORD)k + 1 > n) return (DWORD)k + 1;
  memcpy(out, tmp, (size_t)k + 1);
  return (DWORD)k;
}
static WINAPI unsigned GetSystemWindowsDirectoryA(char* out, unsigned n) {
  typedef unsigned(WINAPI * fn)(wchar16*, unsigned);
  fn f = W("GetSystemWindowsDirectoryW", fn);
  wchar16 w[300];
  if (!f || !f(w, 300)) return 0;
  return put_a(w, out, n);
}
static WINAPI long SHGetFolderPathA(HANDLE wnd, int csidl, HANDLE tok, DWORD fl, char* out) {
  typedef long(WINAPI * fn)(HANDLE, int, HANDLE, DWORD, wchar16*);
  fn f = W("SHGetFolderPathW", fn);
  wchar16 w[300];
  long r;
  if (!f || !out) return (long)0x80070057;
  r = f(wnd, csidl, tok, fl, w);
  if (r) return r;
  put_a(w, out, 260);
  return 0;
}

static WINAPI BOOL GetFileAttributesExA(const char* path, int level, void* out) {
  typedef BOOL(WINAPI * fn)(const wchar16*, int, void*);
  fn f = W("GetFileAttributesExW", fn);
  wchar16* w;
  BOOL r;
  if (!f || !path) return 0;
  w = wdup8to16(path);
  if (!w) return 0;
  r = f(w, level, out);
  k_free(w);
  return r;
}

/* nomes longos ja sao os nomes do SODOS: confere que existe e devolve o mesmo */
static WINAPI DWORD GetLongPathNameA(const char* in, char* out, DWORD n) {
  typedef DWORD(WINAPI * fn)(const wchar16*);
  fn ga = W("GetFileAttributesW", fn);
  wchar16* w;
  DWORD k;
  if (!in) return 0;
  w = wdup8to16(in);
  if (!w) return 0;
  k = ga ? ga(w) : 0;
  k_free(w);
  if (k == 0xFFFFFFFFu) {
    set_err(2);
    return 0;
  }
  k = (DWORD)strlen(in);
  if (!out || k + 1 > n) return k + 1;
  if (out != in) memmove(out, in, k + 1);
  return k;
}

/* icones de dentro de EXE/DLL: nenhum (o GDK pede o do programa) */
static WINAPI unsigned ExtractIconExW(const wchar16* file, int idx, HANDLE* large, HANDLE* small, unsigned n) {
  unsigned i;
  (void)file;
  if (idx == -1) return 0; /* quantos icones ha */
  for (i = 0; i < n; i++) {
    if (large) large[i] = 0;
    if (small) small[i] = 0;
  }
  return 0;
}
static WINAPI unsigned ExtractIconExA(const char* file, int idx, HANDLE* large, HANDLE* small, unsigned n) {
  (void)file;
  return ExtractIconExW(0, idx, large, small, n);
}
static WINAPI BOOL SystemParametersInfoA(unsigned act, unsigned up, void* pv, unsigned wini) {
  typedef BOOL(WINAPI * fn)(unsigned, unsigned, void*, unsigned);
  fn f = W("SystemParametersInfoW", fn);
  return f ? f(act, up, pv, wini) : 0;
}
static WINAPI BOOL GetUserObjectInformationA(HANDLE h, int i, void* buf, DWORD n, DWORD* need) {
  typedef BOOL(WINAPI * fn)(HANDLE, int, void*, DWORD, DWORD*);
  fn f = W("GetUserObjectInformationW", fn);
  wchar16 w[260];
  BOOL r;
  if (!f) return 0;
  if (i != 2 /* UOI_NAME */ && i != 3 /* UOI_TYPE */) return f(h, i, buf, n, need);
  r = f(h, i, w, sizeof(w), need);
  if (r && buf && n) {
    w2a((char*)buf, w, (int)n);
    if (need) *need = (DWORD)strlen((char*)buf) + 1;
  }
  return r;
}
/* WNDCLASSA -> WNDCLASSW (so os dois nomes mudam) */
struct wndclass_ {
  unsigned style;
  void* proc;
  int cls_extra, wnd_extra;
  HANDLE inst, icon, cursor, brush;
  const void* menu;
  const void* name;
};
static WINAPI uint16_t RegisterClassA(const struct wndclass_* wc) {
  typedef uint16_t(WINAPI * fn)(const struct wndclass_*);
  fn f = W("RegisterClassW", fn);
  struct wndclass_ w;
  wchar16 menu[128], name[128];
  if (!f || !wc) return 0;
  w = *wc;
  if ((uintptr_t)wc->menu > 0xFFFF) {
    a2w(menu, (const char*)wc->menu, 128);
    w.menu = menu;
  }
  if ((uintptr_t)wc->name > 0xFFFF) {
    a2w(name, (const char*)wc->name, 128);
    w.name = name;
  }
  return f(&w);
}
/* WNDCLASSEXA -> WNDCLASSEXW. O wgpu (WordCraft) registra a janela escondida
 * do WGL com o RegisterClassExA; sem ele o backend GL nao subia ("Failed to
 * create surface for any enabled backend"). */
struct wndclassex_ {
  uint32_t size, style;
  void* proc;
  int cls_extra, wnd_extra;
  HANDLE inst, icon, cursor, brush;
  const void* menu;
  const void* name;
  HANDLE icon_sm;
};
static WINAPI uint16_t RegisterClassExA(const struct wndclassex_* wc) {
  typedef uint16_t(WINAPI * fn)(const struct wndclassex_*);
  fn f = W("RegisterClassExW", fn);
  struct wndclassex_ w;
  wchar16 menu[128], name[128];
  if (!f || !wc) return 0;
  w = *wc;
  if ((uintptr_t)wc->menu > 0xFFFF) {
    a2w(menu, (const char*)wc->menu, 128);
    w.menu = menu;
  }
  if ((uintptr_t)wc->name > 0xFFFF) {
    a2w(name, (const char*)wc->name, 128);
    w.name = name;
  }
  return f(&w);
}
static WINAPI BOOL GetClassInfoExA(HANDLE inst, const char* name, struct wndclassex_* out) {
  typedef BOOL(WINAPI * fn)(HANDLE, const void*, struct wndclassex_*);
  fn f = W("GetClassInfoExW", fn);
  wchar16 wn[128];
  const void* n = name;
  BOOL r;
  if (!f || !out) return 0;
  if ((uintptr_t)name > 0xFFFF) {
    a2w(wn, name, 128);
    n = wn;
  }
  r = f(inst, n, out);
  if (r) {
    out->name = name; /* o W apontaria para o texto UTF-16 */
    out->menu = 0;
  }
  return r;
}

static WINAPI intptr_t GetWindowLongPtrA(HANDLE h, int i) {
  typedef intptr_t(WINAPI * fn)(HANDLE, int);
  fn f = W("GetWindowLongPtrW", fn);
  return f ? f(h, i) : 0;
}
static WINAPI intptr_t SetWindowLongPtrA(HANDLE h, int i, intptr_t v) {
  typedef intptr_t(WINAPI * fn)(HANDLE, int, intptr_t);
  fn f = W("SetWindowLongPtrW", fn);
  return f ? f(h, i, v) : 0;
}
static WINAPI BOOL GetMessageA(void* msg, HANDLE h, DWORD a, DWORD b) {
  typedef BOOL(WINAPI * fn)(void*, HANDLE, DWORD, DWORD);
  fn f = W("GetMessageW", fn);
  return f ? f(msg, h, a, b) : 0;
}
/* ntdll: mensagens para o depurador. Sem depurador nao fazem nada (devolvem
 * STATUS_SUCCESS). Faltando, a chamada era fatal: o ZLauncher (WPF) saia com
 * 0xC0000139 ao abrir o CHECK, em "funcao nao implementada: DbgPrintEx". As
 * duas primeiras tem argumentos variaveis (no i386 o gcc as trata como cdecl
 * mesmo com o stdcall do WINAPI). */
static WINAPI uint32_t DbgPrintEx(uint32_t comp, uint32_t level, const char* fmt, ...) {
  (void)comp;
  (void)level;
  (void)fmt;
  return 0;
}
static WINAPI uint32_t DbgPrint(const char* fmt, ...) {
  (void)fmt;
  return 0;
}
static WINAPI uint32_t vDbgPrintEx(uint32_t comp, uint32_t level, const char* fmt, void* ap) {
  (void)comp;
  (void)level;
  (void)fmt;
  (void)ap;
  return 0;
}

/* MEMORYSTATUS (x64) tem o mesmo comeco do MEMORYSTATUSEX */
static WINAPI void GlobalMemoryStatus(uint8_t* ms) {
  typedef BOOL(WINAPI * fn)(void*);
  fn f = W("GlobalMemoryStatusEx", fn);
  uint8_t ex[64];
  if (!ms) return;
  memset(ex, 0, sizeof(ex));
  *(DWORD*)ex = sizeof(ex);
  if (f) f(ex);
  if (sizeof(void*) == 8) {
    memcpy(ms + 4, ex + 4, 52);
    *(DWORD*)ms = 56;
  } else {
    /* MEMORYSTATUS de 32 bits: campos de 4 bytes (a copia direta punha a
     * metade alta do total no lugar do livre); o que passa de 2 GB fica em
     * 2 GB, como no Windows */
    int i;
    *(DWORD*)ms = 32;
    *(DWORD*)(ms + 4) = *(DWORD*)(ex + 4);
    for (i = 0; i < 6; i++) {
      uint64_t v;
      memcpy(&v, ex + 8 + 8 * i, 8);
      if (v > 0x7FFFFFFFu) v = 0x7FFFFFFFu;
      *(DWORD*)(ms + 8 + 4 * i) = (DWORD)v;
    }
  }
}

/* dwmapi: sem composicao com desfoque; o GDK so pede */
static WINAPI long DwmEnableBlurBehindWindow(HANDLE w, const void* bb) {
  (void)w; (void)bb;
  return 0;
}
static WINAPI HANDLE LoadCursorA(HANDLE inst, const char* name) {
  typedef HANDLE(WINAPI * fn)(HANDLE, const wchar16*);
  fn f = W("LoadCursorW", fn);
  wchar16 w[128];
  if (!f) return 0;
  if ((uintptr_t)name <= 0xFFFF) return f(inst, (const wchar16*)name);
  a2w(w, name, 128);
  return f(inst, w);
}
static WINAPI HANDLE LoadImageA(HANDLE inst, const char* name, unsigned type, int cx, int cy, unsigned fl) {
  typedef HANDLE(WINAPI * fn)(HANDLE, const wchar16*, unsigned, int, int, unsigned);
  fn f = W("LoadImageW", fn);
  wchar16 w[260];
  if (!f) return 0;
  if ((uintptr_t)name <= 0xFFFF) return f(inst, (const wchar16*)name, type, cx, cy, fl);
  a2w(w, name, 260);
  return f(inst, w, type, cx, cy, fl);
}

/* ---------- o resto do que o GDK pede com a janela aberta ---------- */
/* cursores sao handles fixos (0x10020 = seta, uimisc.c): um cursor feito
 * pelo programa vira a seta, em vez de falhar (o GDK avisava a cada um) */
static WINAPI HANDLE CreateCursor(HANDLE inst, int xh, int yh, int w, int h, const void* a, const void* x) {
  (void)inst; (void)xh; (void)yh; (void)w; (void)h; (void)a; (void)x;
  return (HANDLE)(uintptr_t)0x10020;
}
/* sem regiao invalida guardada: a area cliente inteira */
static WINAPI int GetUpdateRgn(HANDLE wnd, HANDLE rgn, BOOL erase) {
  typedef BOOL(WINAPI * gcr_fn)(HANDLE, int32_t*);
  typedef BOOL(WINAPI * srr_fn)(HANDLE, int, int, int, int);
  gcr_fn gcr = W("GetClientRect", gcr_fn);
  srr_fn srr = W("SetRectRgn", srr_fn);
  int32_t r[4] = {0, 0, 0, 0};
  (void)erase;
  if (!gcr || !srr || !gcr(wnd, r)) return 0; /* ERROR */
  srr(rgn, r[0], r[1], r[2], r[3]);
  return r[2] > r[0] && r[3] > r[1] ? 2 /* SIMPLEREGION */ : 1 /* NULLREGION */;
}
static WINAPI int GetGraphicsMode(HANDLE dc) {
  (void)dc;
  return 1; /* GM_COMPATIBLE, como o SetGraphicsMode daqui responde */
}
struct pt_ {
  int32_t x, y;
};
static WINAPI HANDLE ChildWindowFromPoint(HANDLE h, struct pt_ p) {
  typedef HANDLE(WINAPI * fn)(HANDLE, struct pt_, DWORD);
  fn f = W("ChildWindowFromPointEx", fn);
  return f ? f(h, p, 0) : h;
}
static WINAPI BOOL ShowOwnedPopups(HANDLE h, BOOL show) {
  (void)h; (void)show;
  return 1;
}
static WINAPI BOOL SetWindowFeedbackSetting(HANDLE h, int fb, DWORD fl, unsigned sz, const void* cfg) {
  (void)h; (void)fb; (void)fl; (void)sz; (void)cfg;
  return 1;
}

/* mscms: pasta dos perfis de cor (o Inkscape lista os .icc; ela pode estar vazia) */
static WINAPI BOOL GetColorDirectoryW(const wchar16* machine, wchar16* buf, DWORD* size) {
  typedef unsigned(WINAPI * fn)(wchar16*, unsigned);
  fn f = W("GetSystemDirectoryW", fn);
  static const char tail[] = "\\spool\\drivers\\color";
  wchar16 p[300];
  unsigned n, i;
  (void)machine;
  if (!size) return 0;
  n = f ? f(p, 260) : 0;
  if (!n) return 0;
  for (i = 0; tail[i] && n < 299; i++) p[n++] = (wchar16)tail[i];
  p[n] = 0;
  if (!buf || *size < (n + 1) * 2) {
    *size = (n + 1) * 2;
    set_err(122); /* ERROR_INSUFFICIENT_BUFFER */
    return 0;
  }
  memcpy(buf, p, (n + 1) * 2);
  *size = (n + 1) * 2;
  return 1;
}
static WINAPI DWORD SetThreadErrorMode(DWORD m, DWORD* old) {
  if (old) *old = 0;
  (void)m;
  return 1;
}

/* imm32: sem IME (o teclado do SODOS ja entrega o caractere pronto). Um
 * contexto 0 faz o GTK pular a composicao. */
static WINAPI HANDLE ImmGetContext(HANDLE w) {
  (void)w;
  return 0;
}
static WINAPI BOOL imm_true2(HANDLE a, HANDLE b) {
  (void)a; (void)b;
  return 1;
}
static WINAPI BOOL imm_false(HANDLE a) {
  (void)a;
  return 0;
}
static WINAPI BOOL ImmNotifyIME(HANDLE c, DWORD act, DWORD idx, DWORD v) {
  (void)c; (void)act; (void)idx; (void)v;
  return 0;
}
static WINAPI BOOL imm_set2(HANDLE c, const void* p) {
  (void)c; (void)p;
  return 0;
}
static WINAPI long ImmGetCompositionStringW(HANDLE c, DWORD i, void* buf, DWORD n) {
  (void)c; (void)i; (void)buf; (void)n;
  return 0;
}
static WINAPI HANDLE ImmAssociateContext(HANDLE w, HANDLE c) {
  (void)w; (void)c;
  return 0;
}
static WINAPI BOOL ImmAssociateContextEx(HANDLE w, HANDLE c, DWORD f) {
  (void)w; (void)c; (void)f;
  return 1;
}

static WINAPI BOOL ImmGetConversionStatus(HANDLE c, DWORD* conv, DWORD* sent) {
  (void)c;
  if (conv) *conv = 0;
  if (sent) *sent = 0;
  return 0;
}
static WINAPI BOOL ImmSetConversionStatus(HANDLE c, DWORD conv, DWORD sent) {
  (void)c; (void)conv; (void)sent;
  return 0;
}
static WINAPI BOOL ImmIsIME(HANDLE hkl) {
  (void)hkl;
  return 0;
}
static WINAPI BOOL ImmSetOpenStatus(HANDLE c, BOOL on) {
  (void)c; (void)on;
  return 0;
}

/* mensagem entre threads nao chega por SendMessage aqui: nunca "dentro" de uma */
static WINAPI BOOL InSendMessage(void) { return 0; }

/* Toolhelp: sem lista de modulos de outro processo */
static WINAPI BOOL Module32FirstW(HANDLE snap, void* me) {
  (void)snap; (void)me;
  set_err(18); /* ERROR_NO_MORE_FILES */
  return 0;
}

/* SearchPathW: na lista dada ou na pasta do EXE, na atual e no SYSTEM32 */
static int sp_try(const wchar16* dir, int dn, const wchar16* file, const wchar16* ext, wchar16* buf, DWORD len,
                  wchar16** part) {
  typedef DWORD(WINAPI * attr_fn)(const wchar16*);
  typedef DWORD(WINAPI * full_fn)(const wchar16*, DWORD, wchar16*, wchar16**);
  attr_fn ga = W("GetFileAttributesW", attr_fn);
  full_fn gf = W("GetFullPathNameW", full_fn);
  wchar16 p[520];
  int n = 0, k, dot = 0;
  DWORD r;
  if (!ga || !gf) return 0;
  for (k = 0; k < dn && n < 260; k++) p[n++] = dir[k];
  if (n && p[n - 1] != '\\' && p[n - 1] != '/') p[n++] = '\\';
  for (k = 0; file[k] && n < 500; k++) {
    if (file[k] == '.') dot = 1;
    else if (file[k] == '\\' || file[k] == '/') dot = 0;
    p[n++] = file[k];
  }
  if (!dot && ext)
    for (k = 0; ext[k] && n < 518; k++) p[n++] = ext[k];
  p[n] = 0;
  if (ga(p) == 0xFFFFFFFFu) return 0;
  r = gf(p, len, buf, part);
  return r ? (int)r : 0;
}
static WINAPI DWORD SearchPathW(const wchar16* path, const wchar16* file, const wchar16* ext, DWORD len,
                                wchar16* buf, wchar16** part) {
  typedef DWORD(WINAPI * modname_fn)(HANDLE, wchar16*, DWORD);
  typedef unsigned(WINAPI * sysdir_fn)(wchar16*, unsigned);
  modname_fn gm = W("GetModuleFileNameW", modname_fn);
  sysdir_fn gs = W("GetSystemDirectoryW", sysdir_fn);
  typedef void(WINAPI * err_fn)(DWORD);
  err_fn se = W("SetLastError", err_fn);
  wchar16 d[300];
  int n, k, r;
  if (!file || !*file) goto none;
  /* com pasta no nome: so ele */
  for (k = 0; file[k]; k++)
    if (file[k] == '\\' || file[k] == '/' || file[k] == ':') {
      if ((r = sp_try(0, 0, file, ext, buf, len, part)) != 0) return (DWORD)r;
      goto none;
    }
  if (path) {
    const wchar16* s = path;
    while (*s) {
      n = 0;
      while (s[n] && s[n] != ';') n++;
      if (n && (r = sp_try(s, n, file, ext, buf, len, part)) != 0) return (DWORD)r;
      s += n;
      if (*s) s++;
    }
    goto none;
  }
  if (gm && (n = (int)gm(0, d, 300)) > 0) {
    while (n > 0 && d[n - 1] != '\\' && d[n - 1] != '/') n--;
    if (n && (r = sp_try(d, n, file, ext, buf, len, part)) != 0) return (DWORD)r;
  }
  if ((r = sp_try(0, 0, file, ext, buf, len, part)) != 0) return (DWORD)r;
  if (gs && (n = (int)gs(d, 300)) > 0 && (r = sp_try(d, n, file, ext, buf, len, part)) != 0) return (DWORD)r;
none:
  if (se) se(2); /* ERROR_FILE_NOT_FOUND */
  return 0;
}

/* ---------- msvcrt (cdecl) ---------- */
static WCDECL long ms_atol(const char* s) {
  long v = 0;
  int neg = 0;
  while (*s == ' ' || *s == '\t') s++;
  if (*s == '-' || *s == '+') neg = *s++ == '-';
  while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
  return neg ? -v : v;
}
static WCDECL long long ms_atoi64(const char* s) {
  long long v = 0;
  int neg = 0;
  while (*s == ' ' || *s == '\t') s++;
  if (*s == '-' || *s == '+') neg = *s++ == '-';
  while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
  return neg ? -v : v;
}
static WCDECL char* ms_itoa(int v, char* buf, int radix) {
  char t[36];
  unsigned u = (radix == 10 && v < 0) ? (unsigned)-v : (unsigned)v;
  int n = 0, i = 0;
  if (radix < 2 || radix > 36) radix = 10;
  do {
    int d = (int)(u % (unsigned)radix);
    t[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
    u /= (unsigned)radix;
  } while (u);
  if (radix == 10 && v < 0) buf[i++] = '-';
  while (n) buf[i++] = t[--n];
  buf[i] = 0;
  return buf;
}
static WCDECL wchar16 ms_towupper(wchar16 c) { return wup(c); }
static WCDECL wchar16 ms_towlower(wchar16 c) { return wlow(c); }
static WCDECL size_t ms_wcstombs(char* d, const wchar16* s, size_t n) {
  size_t i;
  if (!d) return wstrlen16(s);
  for (i = 0; i < n && s[i]; i++) d[i] = s[i] < 256 ? (char)s[i] : '?';
  if (i < n) d[i] = 0;
  return i;
}
static WCDECL size_t ms_strcspn(const char* s, const char* r) {
  size_t i;
  for (i = 0; s[i]; i++)
    if (strchr(r, s[i])) break;
  return i;
}
static WCDECL int ms_stricmp(const char* a, const char* b) {
  for (;; a++, b++) {
    int x = wlow((uint8_t)*a), y = wlow((uint8_t)*b);
    if (x != y || !x) return x - y;
  }
}
static WCDECL int ms_strnicmp(const char* a, const char* b, size_t n) {
  for (; n; n--, a++, b++) {
    int x = wlow((uint8_t)*a), y = wlow((uint8_t)*b);
    if (x != y || !x) return x - y;
  }
  return 0;
}
static WCDECL int ms_wcsicmp(const wchar16* a, const wchar16* b) {
  for (;; a++, b++) {
    int x = wlow(*a), y = wlow(*b);
    if (x != y || !x) return x - y;
  }
}
static WCDECL char* ms_gcvt(double v, int nd, char* buf) {
  /* %.*g sem o printf do CRT: inteiro + fracao, o bastante para o Delphi */
  char t[64];
  int n = 0, i;
  unsigned long long ip;
  double fr;
  if (nd <= 0 || nd > 17) nd = 17;
  if (v < 0) {
    buf[n++] = '-';
    v = -v;
  }
  ip = (unsigned long long)v;
  fr = v - (double)ip;
  i = 0;
  do {
    t[i++] = (char)('0' + ip % 10);
    ip /= 10;
  } while (ip);
  nd -= i;
  while (i) buf[n++] = t[--i];
  if (fr > 0 && nd > 0) {
    int last;
    buf[n++] = '.';
    while (nd-- > 0) {
      fr *= 10;
      buf[n++] = (char)('0' + (int)fr);
      fr -= (int)fr;
    }
    for (last = n - 1; buf[last] == '0'; last--) {
    }
    n = buf[last] == '.' ? last : last + 1;
  }
  buf[n] = 0;
  return buf;
}
static unsigned char ms_mbctype[257]; /* sem multibyte: tudo zero */
/* CRT do Visual C 8/9 (msvcr80/90) alem do msvcrt antigo */
static WCDECL void* ms_encode_pointer(void* p) { return p; }
static WCDECL void* ms_encoded_null(void) { return 0; }
static WCDECL void* ms_iob_func(void) { return builtin_lookup("_iob"); }
static WCDECL void* ms_malloc_crt(size_t n) {
  typedef void*(WCDECL * fn)(size_t);
  fn f = W("malloc", fn);
  return f ? f(n) : 0;
}
static WCDECL void ms_nop(void) {}
static WCDECL int ms_cppxcptfilter(DWORD code, void* ptrs) {
  (void)code; (void)ptrs;
  return 0; /* EXCEPTION_CONTINUE_SEARCH */
}
/* __try/__except do MSVC (tabelas de escopo /GS): sem elas, segue procurando */
static WCDECL int ms_except_handler4_common(void* cookie, void* check, void* rec, void* frame, void* ctx, void* d) {
  (void)cookie; (void)check; (void)rec; (void)frame; (void)ctx; (void)d;
  return 1; /* ExceptionContinueSearch */
}
static int ms_adjust_fdiv;

#define S(n) {#n, (void*)n}
/* ---------- funcoes A que o instalador NSIS ANSI usa ----------
 * O PointBlankSetup.exe (NSIS, chamado pelo ZLauncher do Point Blank com /S)
 * saia com 2 logo na partida: o GetTempFileNameA era esboco que devolvia 0 e
 * o NSIS nao tinha onde descompactar. As outras da lista vinham juntas como
 * esboco. Todas convertem (ANSI = Latin-1, como o a2w) e chamam a W. */
static wchar16* a2w_dup(const char* s) {
  size_t n;
  wchar16* w;
  if (!s) return 0;
  n = strlen(s);
  w = (wchar16*)k_malloc((n + 1) * 2);
  if (w) a2w(w, s, (int)n + 1);
  return w;
}
static WINAPI uint32_t GetTempFileNameA(const char* path, const char* pre, uint32_t uniq, char* out) {
  typedef uint32_t(WINAPI * fn)(const wchar16*, const wchar16*, uint32_t, wchar16*);
  fn f = W("GetTempFileNameW", fn);
  wchar16 p[300], x[16], o[300];
  uint32_t r;
  if (!f || !path || !out) return 0;
  a2w(p, path, 300);
  a2w(x, pre ? pre : "", 16);
  r = f(p, x, uniq, o);
  if (r) w2a(out, o, 260);
  return r;
}
static WINAPI DWORD SearchPathA(const char* path, const char* file, const char* ext, DWORD n, char* buf,
                                char** part) {
  wchar16 *p = a2w_dup(path), fl[300], e[16], o[300];
  DWORD r;
  if (!file) {
    k_free(p);
    return 0;
  }
  a2w(fl, file, 300);
  if (ext) a2w(e, ext, 16);
  r = SearchPathW(p, fl, ext ? e : 0, 300, o, 0);
  k_free(p);
  if (!r || r >= 300) return r;
  if (!buf || r + 1 > n) return r + 1;
  w2a(buf, o, (int)n);
  if (part) {
    char* sl = strrchr(buf, '\\');
    *part = sl ? sl + 1 : buf;
  }
  return r;
}
static WINAPI long RegEnumKeyA(HANDLE k, DWORD i, char* name, DWORD cch) {
  typedef long(WINAPI * fn)(HANDLE, DWORD, char*, DWORD*, DWORD*, char*, DWORD*, void*);
  fn f = W("RegEnumKeyExA", fn);
  DWORD n = cch;
  return f ? f(k, i, name, &n, 0, 0, 0, 0) : 6;
}
static WINAPI BOOL SetFileSecurityA(const char* name, DWORD si, void* sd) {
  typedef BOOL(WINAPI * fn)(const wchar16*, DWORD, void*);
  fn f = W("SetFileSecurityW", fn);
  wchar16 p[300];
  if (!f || !name) return 0;
  a2w(p, name, 300);
  return f(p, si, sd);
}
/* lista "a\0b\0\0" -> UTF-16 */
static wchar16* multi_a2w(const char* s) {
  const char* q = s;
  size_t n;
  wchar16* w;
  if (!s) return 0;
  while (*q) q += strlen(q) + 1;
  n = (size_t)(q - s) + 1;
  w = (wchar16*)k_malloc(n * 2);
  if (w) {
    size_t i;
    for (i = 0; i < n; i++) w[i] = (uint8_t)s[i];
  }
  return w;
}
/* SHFILEOPSTRUCTA de 32 bits e pack(1) (shellapi.h): hwnd 0, wFunc 4,
 * pFrom 8, pTo 12, fFlags 16, fAnyOperationsAborted 18, hNameMappings 22,
 * lpszProgressTitle 26. A W do shell.c le a struct com o alinhamento natural. */
static WINAPI int SHFileOperationA(uint8_t* op) {
  struct {
    HANDLE hwnd;
    uint32_t func;
    const wchar16* from;
    const wchar16* to;
    uint16_t flags;
    BOOL aborted;
    void* mappings;
    const wchar16* title;
  } w;
  typedef int(WINAPI * fn)(void*);
  fn f = W("SHFileOperationW", fn);
  const char *from, *to;
  wchar16 *wf, *wt;
  int r;
  if (!f || !op) return 2;
  memset(&w, 0, sizeof(w));
  memcpy(&w.hwnd, op, 4);
  memcpy(&w.func, op + 4, 4);
  memcpy(&from, op + 8, 4);
  memcpy(&to, op + 12, 4);
  memcpy(&w.flags, op + 16, 2);
  wf = multi_a2w(from);
  wt = multi_a2w(to);
  w.from = wf;
  w.to = wt;
  r = f(&w);
  memcpy(op + 18, &w.aborted, 4);
  k_free(wf);
  k_free(wt);
  return r;
}
/* MSGBOXPARAMSA (32 bits): cbSize, hwndOwner 4, hInstance 8, lpszText 12,
 * lpszCaption 16, dwStyle 20 */
static WINAPI int MessageBoxIndirectA(const uint8_t* mb) {
  typedef int(WINAPI * fn)(HANDLE, const char*, const char*, uint32_t);
  fn f = W("MessageBoxA", fn);
  HANDLE h;
  const char *t, *c;
  uint32_t st;
  if (!f || !mb) return 0;
  memcpy(&h, mb + 4, 4);
  memcpy(&t, mb + 12, 4);
  memcpy(&c, mb + 16, 4);
  memcpy(&st, mb + 20, 4);
  return f(h, (uintptr_t)t >= 0x10000 ? t : "", (uintptr_t)c >= 0x10000 ? c : 0, st);
}
static WINAPI uint32_t GetDlgItemTextA(HANDLE d, int id, char* buf, int n) {
  typedef uint32_t(WINAPI * fn)(HANDLE, int, wchar16*, int);
  fn f = W("GetDlgItemTextW", fn);
  wchar16* w;
  uint32_t r;
  if (!f || !buf || n <= 0) return 0;
  w = (wchar16*)k_malloc((size_t)n * 2);
  if (!w) return 0;
  r = f(d, id, w, n);
  w[n - 1] = 0;
  w2a(buf, w, n);
  k_free(w);
  return r ? (uint32_t)strlen(buf) : 0;
}
static WINAPI BOOL SetDlgItemTextA(HANDLE d, int id, const char* s) {
  typedef BOOL(WINAPI * fn)(HANDLE, int, const wchar16*);
  fn f = W("SetDlgItemTextW", fn);
  wchar16* w = a2w_dup(s ? s : "");
  BOOL r = f && w ? f(d, id, w) : 0;
  k_free(w);
  return r;
}
static WINAPI DWORD SetClassLongA(HANDLE h, int i, int32_t v) { return SetClassLongW(h, i, v); }
static WINAPI HANDLE CreateDialogParamA(HANDLE inst, const char* name, HANDLE parent, void* proc, intptr_t lp) {
  typedef HANDLE(WINAPI * fn)(HANDLE, const wchar16*, HANDLE, void*, intptr_t);
  fn f = W("CreateDialogParamW", fn);
  wchar16* w = (uintptr_t)name < 0x10000 ? (wchar16*)name : a2w_dup(name);
  HANDLE r = f ? f(inst, w, parent, proc, lp) : 0;
  if ((uintptr_t)name >= 0x10000) k_free(w);
  return r;
}
static WINAPI HANDLE FindWindowExA(HANDLE parent, HANDLE after, const char* cls, const char* title) {
  typedef HANDLE(WINAPI * fn)(HANDLE, HANDLE, const wchar16*, const wchar16*);
  fn f = W("FindWindowExW", fn);
  wchar16* wc = (uintptr_t)cls < 0x10000 ? (wchar16*)cls : a2w_dup(cls);
  wchar16* wt = a2w_dup(title);
  HANDLE r = f ? f(parent, after, wc, wt) : 0;
  if ((uintptr_t)cls >= 0x10000) k_free(wc);
  k_free(wt);
  return r;
}

const struct wine_sym api32_syms[] = {
    S(GetTempFileNameA), S(SearchPathA), S(RegEnumKeyA), S(SetFileSecurityA), S(SHFileOperationA),
    S(MessageBoxIndirectA), S(GetDlgItemTextA), S(SetDlgItemTextA), S(SetClassLongA), S(CreateDialogParamA),
    S(FindWindowExA),
    S(InterlockedIncrement), S(InterlockedDecrement), S(InterlockedExchange), S(InterlockedCompareExchange),
    S(InterlockedExchangeAdd), S(lstrcpynA), S(lstrcpyA), S(lstrcatA), S(lstrcmpA), S(FreeResource),
    S(SetThreadLocale), S(GetLocaleInfoA), S(FatalAppExitA), S(FindFirstFileA), S(FindNextFileA),
    S(GlobalFindAtomW), S(GlobalAddAtomW), S(GlobalAddAtomA), S(GlobalDeleteAtom), S(GlobalGetAtomNameW),
    S(GetPrivateProfileStringW), S(GetProfileStringW), S(GetPrivateProfileIntW), S(WritePrivateProfileStringW),
    S(WriteProfileStringW), S(GetPrivateProfileSectionNamesW), S(SendMessageA), S(PostMessageA),
    S(DefWindowProcA), S(CallWindowProcA), S(PeekMessageA), S(DispatchMessageA), S(IsDialogMessageA),
    S(GetWindowLongA), S(SetWindowLongA), S(GetClassLongW), S(SetClassLongW), S(CharNextW), S(CharLowerA),
    S(CharUpperBuffW), S(CharLowerBuffW), S(CharUpperBuffA), S(CreateCaret), {"DestroyCaret", (void*)caret_ok},
    {"ShowCaret", (void*)caret_ok1}, {"HideCaret", (void*)caret_ok1}, S(SetCaretPos), S(GetCaretPos),
    S(GetCursor), {"DestroyCursor", (void*)caret_ok1}, S(LockWindowUpdate), S(GetUpdateRect), S(SubtractRect),
    S(GetDCEx), S(BeginDeferWindowPos), S(DeferWindowPos), S(EndDeferWindowPos), S(CreateAcceleratorTableW),
    S(DefFrameProcW), {"DefMDIChildProcW", (void*)DefWindowProcA}, S(LoadKeyboardLayoutW),
    S(ActivateKeyboardLayout), {"atol", (void*)ms_atol}, {"_atoi64", (void*)ms_atoi64}, {"_itoa", (void*)ms_itoa},
    {"towupper", (void*)ms_towupper}, {"towlower", (void*)ms_towlower}, {"wcstombs", (void*)ms_wcstombs},
    {"strcspn", (void*)ms_strcspn}, {"_mbscspn", (void*)ms_strcspn}, {"_stricmp", (void*)ms_stricmp},
    {"_strnicmp", (void*)ms_strnicmp}, {"_wcsicmp", (void*)ms_wcsicmp}, {"_gcvt", (void*)ms_gcvt},
    {"_mbctype", (void*)ms_mbctype}, S(InitializeFlatSB), S(UninitializeFlatSB), S(FlatSB_SetScrollProp),
    S(FlatSB_GetScrollProp), S(FlatSB_SetScrollPos), S(FlatSB_GetScrollPos), S(FlatSB_SetScrollInfo),
    S(FlatSB_GetScrollInfo), S(FlatSB_SetScrollRange), S(FlatSB_GetScrollRange), S(FlatSB_ShowScrollBar),
    S(FlatSB_EnableScrollBar), {"_TrackMouseEvent", (void*)ms_TrackMouseEvent}, S(ScriptItemize), S(ScriptShape),
    S(WICConvertBitmapSource), S(OpenFileMappingA), S(OpenEventA), S(OpenMutexA), S(CopyFileA),
    S(SetCurrentDirectoryA), S(RemoveDirectoryA), S(GetDriveTypeA), S(SetFileAttributesA), S(MoveFileA),
    S(GetDiskFreeSpaceA), S(GetVolumeInformationA), S(GetComputerNameA), S(GetUserNameA),
    S(SetCriticalSectionSpinCount), S(SetHandleCount), S(GetEnvironmentStrings), S(LCMapStringA), S(GetStringTypeA),
    S(GetTimeFormatA), S(GetDateFormatA), S(EnumSystemLocalesA), S(RegQueryValueExA), S(CryptAcquireContextA),
    S(GetNamedSecurityInfoA), S(SetNamedSecurityInfoA), S(SetEntriesInAclA), S(WNetGetUniversalNameA),
    S(WNetOpenEnumA), S(WNetEnumResourceA), {"CharLowerBuffA", (void*)CharLowerBuffA_}, S(wsprintfA),
    S(wsprintfW), S(UuidToStringW), S(UuidToStringA), S(RpcStringFreeW), {"RpcStringFreeA", (void*)RpcStringFreeW}, {"_encode_pointer", (void*)ms_encode_pointer}, {"_decode_pointer", (void*)ms_encode_pointer},
    {"_encoded_null", (void*)ms_encoded_null}, {"__iob_func", (void*)ms_iob_func}, {"_malloc_crt", (void*)ms_malloc_crt},
    {"_crt_debugger_hook", (void*)ms_nop}, {"__clean_type_info_names_internal", (void*)ms_nop},
    {"__CppXcptFilter", (void*)ms_cppxcptfilter}, {"_except_handler4_common", (void*)ms_except_handler4_common},
    {"_adjust_fdiv", (void*)&ms_adjust_fdiv}, S(wvsprintfA), S(wvsprintfW), S(CharPrevW), S(RegEnumKeyW),
    S(MessageBoxIndirectW), S(SearchPathW), S(FindResourceA), S(CharPrevA), S(LookupPrivilegeValueA),
    S(GetClassInfoA), S(DrawTextA), S(GetTextExtentPoint32A), S(GetTextExtentPointA), S(GetTextMetricsA), S(CreateFontIndirectA),
    S(GetObjectA), S(LoadIconA), S(LoadBitmapA), S(GetWindowTextA), S(SetPropA), S(GetPropA),
    S(RemovePropA), S(FindWindowA), S(SendMessageTimeoutA), S(SendNotifyMessageA), S(SetWindowsHookExA), S(MapVirtualKeyA), S(MapVirtualKeyExA), S(ToUnicode), S(ToAsciiEx), S(ToAscii),
    S(FindAtomA), S(AddAtomA), S(DeleteAtom), S(GetAtomNameA), {"_pctype", (void*)&pctype_ptr}, S(_isctype),
    {"gmtime", (void*)gmtime32}, {"_gmtime32", (void*)gmtime32},
    S(ReplyMessage), S(GetShortPathNameA), S(MoveFileExA), S(ShellExecuteA), S(ShellExecuteExA), S(Shell_NotifyIconA), S(RegCreateKeyExA), S(RegSetValueExA),
    S(RegDeleteKeyA), S(RegDeleteValueA), S(RegEnumKeyExA), S(RegEnumValueA), S(RegQueryInfoKeyA), S(GetPrivateProfileStringA),
    S(WritePrivateProfileStringA), S(GetProfileStringA), S(WriteProfileStringA), S(GetFileVersionInfoSizeA), S(GetFileVersionInfoA), S(VerQueryValueA),
    S(AppendMenuA), S(InsertMenuA), S(InsertMenuItemA), S(SetMenuItemInfoA), S(GetMenuItemInfoA),
    S(GetMenuStringA), S(GetKeyNameTextA), S(ExtractIconA),
    S(SHGetFileInfoA), S(IsEqualGUID), S(WinHelpA), S(TranslateMDISysAccel), S(DefFrameProcA), S(DefMDIChildProcA),
    S(AddFontResourceA), S(RemoveFontResourceA), S(WNetGetConnectionA), S(IsBadWritePtr), S(IsBadReadPtr), S(GetKeyboardType), S(GetClassNameA),
    S(GetDiskFreeSpaceExA), S(DialogBoxParamA), S(GlobalHandle), S(GlobalReAlloc),
    {"SHBrowseForFolder", (void*)SHBrowseForFolderA}, {"SHGetPathFromIDList", (void*)SHGetPathFromIDListA},
    {"SHBrowseForFolderA", (void*)SHBrowseForFolderA}, {"SHGetPathFromIDListA", (void*)SHGetPathFromIDListA},
    /* imm32 tambem no 32 bits: o Delphi 2009+ (setup.tmp do Inno Setup 5)
     * chama ImmGetContext etc. sem conferir o GetProcAddress */
    S(ImmGetContext), {"ImmReleaseContext", (void*)imm_true2}, {"ImmGetOpenStatus", (void*)imm_false},
    S(ImmNotifyIME), {"ImmSetCandidateWindow", (void*)imm_set2}, {"ImmSetCompositionFontA", (void*)imm_set2},
    {"ImmSetCompositionFontW", (void*)imm_set2}, {"ImmSetCompositionWindow", (void*)imm_set2},
    S(ImmGetCompositionStringW), S(ImmAssociateContext), S(ImmAssociateContextEx),
    S(ImmGetConversionStatus), S(ImmSetConversionStatus), S(ImmIsIME), S(ImmSetOpenStatus), {0, 0}};

/* No x64 so o que ainda faltava la (instaladores NSIS de 64 bits) */
const struct wine_sym api64_syms[] = {
    S(GetPrivateProfileStringW), S(GetProfileStringW), S(GetPrivateProfileIntW), S(WritePrivateProfileStringW),
    S(WriteProfileStringW), S(GetPrivateProfileSectionNamesW), S(CharNextW), S(CharPrevW), S(CharUpperBuffW),
    S(CharLowerBuffW), S(wsprintfA), S(wsprintfW), S(wvsprintfA), S(wvsprintfW), S(RegEnumKeyW),
    S(MessageBoxIndirectW), S(SHCLSIDFromString), S(SearchPathW), S(SetupDiGetClassDevsA),
    S(SetupDiEnumDeviceInfo), S(SetupDiDestroyDeviceInfoList), S(SetupDiGetDevicePropertyW),
    S(SetupDiGetClassDevsW), S(SetupDiGetClassDevsExW), S(SetupDiCreateDeviceInfoList), S(SetupDiEnumDeviceInterfaces),
    S(SetupDiGetDeviceInterfaceDetailW), S(SetupDiGetDeviceInterfaceDetailA), S(SetupDiGetDeviceRegistryPropertyW),
    S(SetupDiGetDeviceRegistryPropertyA), S(SetupDiOpenDeviceInfoW), S(SetupDiOpenDeviceInterfaceW), S(SetupDiOpenDevRegKey),
    S(CM_Get_Device_ID_List_SizeW), S(CM_Get_Device_ID_ListW), S(CM_Locate_DevNodeW), S(CM_Get_Parent),
    S(CM_Get_DevNode_PropertyW), S(CM_Get_Device_IDW), S(SHQueryUserNotificationState),
    S(RegisterClipboardFormatA), S(GetKeyboardLayoutNameA), S(GetProcessDpiAwareness), S(Module32FirstW),
    {"Module32NextW", (void*)Module32FirstW}, S(GetLocaleInfoA), S(ActivateKeyboardLayout), S(GetSystemWindowsDirectoryA),
    S(SHGetFolderPathA), S(GetFileAttributesExA), S(GetLongPathNameA), S(ExtractIconExW), S(ExtractIconExA),
    S(SystemParametersInfoA), S(GetUserObjectInformationA), S(RegisterClassA), S(RegisterClassExA), S(GetClassInfoExA), S(SendMessageA), S(PostMessageA),
    S(DefWindowProcA), S(CallWindowProcA), S(PeekMessageA), S(DispatchMessageA), S(IsDialogMessageA),
    S(GetWindowLongA), S(SetWindowLongA), S(GetWindowLongPtrA), S(SetWindowLongPtrA), S(GetMessageA),
    S(DbgPrintEx), S(DbgPrint), S(vDbgPrintEx), S(GlobalMemoryStatus), S(DwmEnableBlurBehindWindow), S(LoadCursorA), S(LoadImageA), S(GlobalAddAtomA),
    S(GlobalAddAtomW), S(GlobalFindAtomW), S(GlobalDeleteAtom), S(GlobalGetAtomNameW), S(GetCursor),
    S(CreateCursor), {"DestroyCursor", (void*)caret_ok1}, S(GetUpdateRgn), S(GetGraphicsMode), S(ChildWindowFromPoint),
    S(ShowOwnedPopups), S(SetWindowFeedbackSetting), S(GetColorDirectoryW), S(SetThreadErrorMode),
    S(ImmGetContext), {"ImmReleaseContext", (void*)imm_true2}, {"ImmGetOpenStatus", (void*)imm_false},
    S(ImmNotifyIME), {"ImmSetCandidateWindow", (void*)imm_set2}, {"ImmSetCompositionFontA", (void*)imm_set2},
    {"ImmSetCompositionFontW", (void*)imm_set2}, {"ImmSetCompositionWindow", (void*)imm_set2},
    S(ImmGetCompositionStringW), S(ImmAssociateContext), S(ImmAssociateContextEx), S(InSendMessage), S(RegQueryValueExA),
    S(ImmGetConversionStatus), S(ImmSetConversionStatus), S(ImmIsIME), S(ImmSetOpenStatus),
    /* fbclient.dll (FlameRobin) ao conectar */
    S(GetComputerNameA), S(GetUserNameA), S(CharLowerA), {"CharLowerBuffA", (void*)CharLowerBuffA_},
    S(CharUpperBuffA), {0, 0}};
