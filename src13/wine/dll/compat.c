/*
 * compat.c - O que programas de console classicos (MSVC + msvcrt.dll, como
 * o 7-Zip) pedem alem do basico: BSTR/VARIANT do OLEAUT32 (importados por
 * ordinal), datas do DOS, _beginthreadex, e respostas fixas para recursos
 * que o SODOS nao tem (mapeamento de arquivos, streams NTFS, hard links).
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"

uint64_t wfiletime_now(void);

/* ---------- OLEAUT32: BSTR = wchar16* com o tamanho em bytes 4 antes ---------- */
static wchar16* bstr_alloc(const void* src, DWORD bytes) {
  DWORD* p = (DWORD*)k_malloc(bytes + 4 + 2 + 8);
  if (!p) return 0;
  p[0] = 0;       /* alinhamento: o tamanho fica colado no texto */
  p[1] = bytes;
  if (src) memcpy(p + 2, src, bytes);
  else memset(p + 2, 0, bytes);
  ((uint8_t*)(p + 2))[bytes] = 0;
  ((uint8_t*)(p + 2))[bytes + 1] = 0;
  return (wchar16*)(p + 2);
}
static WINAPI wchar16* SysAllocStringLen(const wchar16* s, DWORD len) { return bstr_alloc(s, len * 2); }
static WINAPI wchar16* SysAllocString(const wchar16* s) { return s ? bstr_alloc(s, (DWORD)wstrlen16(s) * 2) : 0; }
static WINAPI wchar16* SysAllocStringByteLen(const char* s, DWORD len) { return bstr_alloc(s, len); }
static WINAPI void SysFreeString(wchar16* b) {
  if (b) k_free((DWORD*)b - 2);
}
static WINAPI DWORD SysStringLen(const wchar16* b) { return b ? ((const DWORD*)b)[-1] / 2 : 0; }
static WINAPI DWORD SysStringByteLen(const wchar16* b) { return b ? ((const DWORD*)b)[-1] : 0; }
static WINAPI int SysReAllocStringLen(wchar16** pb, const wchar16* s, DWORD len) {
  wchar16* n = bstr_alloc(s, len * 2);
  if (!n) return 0;
  SysFreeString(*pb);
  *pb = n;
  return 1;
}
/* VARIANT: 16 bytes no x86, 24 no x64 (o maior membro e BRECORD, 2 ponteiros) */
struct variant {
  uint16_t vt, r1, r2, r3;
  union {
    uint64_t val;
    void* rec[2];
  };
};
static WINAPI void VariantInit(struct variant* v) { memset(v, 0, sizeof(*v)); }
/* VT_ARRAY sem VT_BYREF: o VARIANT e dono do SAFEARRAY, como no Windows (o
 * Clear destroi, o Copy duplica). Antes o Copy so copiava o ponteiro e o
 * Clear nao soltava nada: o delta do TClientDataSet (MIDAS, OleVariant de
 * bytes) ficava dividido entre duas variaveis, uma delas reaproveitava o
 * array e a outra lia lixo: "Mismatch in datapacket" e E_UNEXPECTED ao gravar
 * a senha no login do Lucrativo (05/12/26). */
#define VT_ARRAY_ 0x2000u
#define VT_BYREF_ 0x4000u
static void* sa_fn(const char* name) { return builtin_lookup(name); }
static WINAPI long VariantClear(struct variant* v) {
  if (v->vt == 8) SysFreeString((wchar16*)(uintptr_t)v->val); /* VT_BSTR */
  if ((v->vt & (VT_ARRAY_ | VT_BYREF_)) == VT_ARRAY_ && v->val) {
    long(WINAPI * destroy)(void*) = (long(WINAPI*)(void*))sa_fn("SafeArrayDestroy");
    if (destroy) destroy((void*)(uintptr_t)v->val);
  }
  memset(v, 0, sizeof(*v));
  return 0;
}
static WINAPI long VariantCopy(struct variant* d, const struct variant* s) {
  if (d == s) return 0;
  VariantClear(d);
  *d = *s;
  if (s->vt == 8 && s->val) {
    const wchar16* b = (const wchar16*)(uintptr_t)s->val;
    d->val = (uint64_t)(uintptr_t)bstr_alloc(b, SysStringByteLen(b));
    if (!d->val) return (long)0x8007000E;
  }
  if ((s->vt & (VT_ARRAY_ | VT_BYREF_)) == VT_ARRAY_ && s->val) {
    long(WINAPI * copy)(void*, void**) = (long(WINAPI*)(void*, void**))sa_fn("SafeArrayCopy");
    void* c = 0;
    long r = copy ? copy((void*)(uintptr_t)s->val, &c) : (long)0x80004001;
    if (r) {
      memset(d, 0, sizeof(*d));
      return r;
    }
    d->val = (uint64_t)(uintptr_t)c;
  }
  return 0;
}

/* VT_BYREF: copia o valor apontado (o VARIANT de destino fica sem BYREF) */
static WINAPI long VariantCopyInd(struct variant* d, const struct variant* s) {
  struct variant t;
  uint16_t base;
  const void* p;
  if (!s || !d) return (long)0x80070057;
  if (!(s->vt & VT_BYREF_)) return VariantCopy(d, s);
  base = s->vt & (uint16_t)~VT_BYREF_;
  p = (const void*)(uintptr_t)s->val;
  if (!p) return (long)0x80070057;
  if (base == 12) return VariantCopyInd(d, (const struct variant*)p); /* VT_VARIANT|VT_BYREF */
  memset(&t, 0, sizeof(t));
  t.vt = base;
  if (base & VT_ARRAY_) t.val = (uint64_t)(uintptr_t)*(void* const*)p;
  else
    switch (base) {
      case 16: case 17: memcpy(&t.val, p, 1); break;
      case 2: case 18: case 11: memcpy(&t.val, p, 2); break;
      case 3: case 19: case 4: case 22: case 23: case 10: memcpy(&t.val, p, 4); break;
      case 5: case 6: case 7: case 20: case 21: memcpy(&t.val, p, 8); break;
      case 8: case 9: case 13: t.val = (uint64_t)(uintptr_t)*(void* const*)p; break;
      default: return (long)0x80020008; /* DISP_E_BADVARTYPE */
    }
  if (d == s) memset(d, 0, sizeof(*d));
  return VariantCopy(d, &t); /* BSTR e array: duplicados */
}

static const struct {
  uint16_t ord;
  void* fn;
} oleaut_ord[] = {{2, SysAllocString},   {4, SysAllocStringLen},      {5, SysReAllocStringLen}, {6, SysFreeString},
                  {7, SysStringLen},     {8, VariantInit},            {9, VariantClear},        {10, VariantCopy}, {11, VariantCopyInd},
                  {149, SysStringByteLen}, {150, SysAllocStringByteLen}};
static WINAPI long IUnknown_QueryService(void* unk, const void* sid, const void* iid, void** out);
static const struct {
  uint16_t ord;
  void* fn;
} shlwapi_ord[] = {{176, IUnknown_QueryService}};

/* Import por ordinal de uma DLL embutida (pe.c). */
void* builtin_ordinal(const char* dll, unsigned ord) {
  size_t i;
  char n[16];
  wlower(n, dll, (int)sizeof(n));
  {
    void* f = uimisc_ordinal(n, ord);
    const char* nm;
    if (f) return f;
    /* tabela ordinal -> nome (ordtab.c): qualquer funcao que o WINE ja tenha */
    nm = ordinal_name(n, ord);
    f = nm ? builtin_lookup(nm) : 0;
    if (f) return f;
  }
  if (strncmp(n, "ws2_32", 6) == 0 || strncmp(n, "wsock32", 7) == 0) {
    /* ordinais classicos do Winsock -> nomes (as que faltam viram stub) */
    static const char* const ws[] = {0, "accept", "bind", "closesocket", "connect", "getpeername", "getsockname",
                                     "getsockopt", "htonl", "htons", "ioctlsocket", "inet_addr", "inet_ntoa",
                                     "listen", "ntohl", "ntohs", "recv", "recvfrom", "select", "send", "sendto",
                                     "setsockopt", "shutdown", "socket"};
    const char* nm = 0;
    /* a wsock32 (Winsock 1.1) numera diferente da ws2_32 em 10..12:
     * inet_addr, inet_ntoa, ioctlsocket. Com a ordem da ws2_32 o ioctlsocket
     * do Bun (FIONBIO) caia no inet_ntoa: o soquete ficava bloqueante e o
     * Claude Code parava no primeiro recv sem dados. */
    if (strncmp(n, "wsock32", 7) == 0 && ord >= 10 && ord <= 12)
      nm = ord == 10 ? "inet_addr" : ord == 11 ? "inet_ntoa" : "ioctlsocket";
    else if (ord < sizeof(ws) / sizeof(ws[0])) nm = ws[ord];
    else if (ord == 51) nm = "gethostbyaddr";
    else if (ord == 52) nm = "gethostbyname";
    else if (ord == 55) nm = "getservbyname";
    else if (ord == 56) nm = "getservbyport";
    else if (ord == 57) nm = "gethostname";
    else if (ord == 111) nm = "WSAGetLastError";
    else if (ord == 112) nm = "WSASetLastError";
    else if (ord == 115) nm = "WSAStartup";
    else if (ord == 116) nm = "WSACleanup";
    else if (ord == 151) nm = "__WSAFDIsSet";
    return nm ? builtin_lookup(nm) : 0;
  }
  if (strncmp(n, "dsound", 6) == 0) {
    /* dsound.spec: 1 Create, 2/3 Enumerate A/W, 6 CaptureCreate, 7/8 CaptureEnumerate A/W,
     * 11 Create8, 12 CaptureCreate8 */
    static const char* const ds[] = {0, "DirectSoundCreate", "DirectSoundEnumerateA", "DirectSoundEnumerateW", 0, 0,
                                     "DirectSoundCaptureCreate", "DirectSoundCaptureEnumerateA",
                                     "DirectSoundCaptureEnumerateW", 0, 0, "DirectSoundCreate8",
                                     "DirectSoundCaptureCreate8"};
    return ord < sizeof(ds) / sizeof(ds[0]) && ds[ord] ? builtin_lookup(ds[ord]) : 0;
  }
  if (strncmp(n, "shlwapi", 7) == 0) {
    for (i = 0; i < sizeof(shlwapi_ord) / sizeof(shlwapi_ord[0]); i++)
      if (shlwapi_ord[i].ord == ord) return shlwapi_ord[i].fn;
    return 0;
  }
  if (strncmp(n, "oleaut32", 8) != 0) return 0;
  {
    void* f = safearray_ordinal(ord);
    if (f) return f;
  }
  for (i = 0; i < sizeof(oleaut_ord) / sizeof(oleaut_ord[0]); i++)
    if (oleaut_ord[i].ord == ord) return oleaut_ord[i].fn;
  return 0;
}

/* ---------- msvcrt ---------- */
static WCDECL int ms_wcscmp(const wchar16* a, const wchar16* b) {
  for (;; a++, b++) {
    if (*a != *b) return *a < *b ? -1 : 1;
    if (!*a) return 0;
  }
}
static WCDECL wchar16* ms_wcsstr(const wchar16* h, const wchar16* n) {
  size_t nl = wstrlen16(n);
  if (!nl) return (wchar16*)h;
  for (; *h; h++)
    if (*h == *n && memcmp(h, n, nl * 2) == 0) return (wchar16*)h;
  return 0;
}
static WCDECL wchar16* ms_wcschr(const wchar16* s, wchar16 c) {
  for (;; s++) {
    if (*s == c) return (wchar16*)s;
    if (!*s) return 0;
  }
}
static WCDECL wchar16* ms_wcscpy(wchar16* d, const wchar16* s) {
  wchar16* r = d;
  while ((*d++ = *s++)) {
  }
  return r;
}
static WCDECL wchar16* ms_wcscat(wchar16* d, const wchar16* s) {
  ms_wcscpy(d + wstrlen16(d), s);
  return d;
}
static WCDECL int ms_wcsncmp(const wchar16* a, const wchar16* b, size_t n) {
  for (; n; n--, a++, b++) {
    if (*a != *b) return *a < *b ? -1 : 1;
    if (!*a) return 0;
  }
  return 0;
}
static WCDECL void* __dllonexit(void* fn, void** begin, void** end) {
  (void)begin;
  (void)end;
  return fn; /* sem lista: o processo some inteiro no fim */
}
static WCDECL uintptr_t _beginthreadex(void* sec, unsigned stack, void* start, void* arg, unsigned flags,
                                       unsigned* tid) {
  typedef HANDLE (WINAPI * ct_fn)(void*, size_t, void*, void*, DWORD, DWORD*);
  ct_fn ct = (ct_fn)builtin_lookup("CreateThread");
  DWORD id = 0;
  HANDLE h = ct ? ct(sec, stack, start, arg, flags, &id) : 0;
  if (tid) *tid = id;
  return (uintptr_t)h;
}
static WCDECL void _endthreadex(unsigned code) {
  typedef void (WINAPI * et_fn)(DWORD);
  et_fn et = (et_fn)builtin_lookup("ExitThread");
  if (et) et(code);
}
static WCDECL intptr_t _get_osfhandle(int fd) {
  if (fd == 0) return 0x10;
  if (fd == 1) return 0x14;
  if (fd == 2) return 0x18;
  return -1;
}

/* Excecoes C++ da MSVC: sem o desempilhamento por tabela (marco W1c), um
 * throw nao tem como chegar ao catch. Diz o que houve e encerra. */
static WCDECL void _CxxThrowException(void* obj, const uint32_t* info) {
  (void)info;
  wlogx("throw do C++ (sem suporte a excecoes C++ ainda), objeto ", (uint64_t)(uintptr_t)obj);
  if (obj) wlogx("  primeiro campo do objeto ", *(const uint32_t*)obj);
  k_puts("wine: o programa lancou uma excecao C++ (ainda nao suportado)\n");
  wexit(0xE06D7363);
}
static WCDECL int __CxxFrameHandler(void* a, void* b, void* c, void* d) {
  (void)a; (void)b; (void)c; (void)d;
  return 1; /* ExceptionContinueSearch */
}

/* ---------- kernel32 ---------- */
static WINAPI size_t GetLargePageMinimum(void) { return 0; }
static WINAPI void SetFileApisToOEM(void) {}
static WINAPI void SetFileApisToANSI(void) {}
static WINAPI BOOL AreFileApisANSI(void) { return 1; }
static WINAPI BOOL SetProcessAffinityMask(HANDLE h, uintptr_t m) {
  (void)h;
  (void)m;
  return 1;
}
static WINAPI HANDLE OpenEventW(DWORD a, BOOL i, const wchar16* n) {
  (void)a; (void)i;
  return wnamed_open(n, OBJ_EVENT); /* obj.c: tabela de nomes */
}
static WINAPI HANDLE OpenFileMappingW(DWORD a, BOOL i, const wchar16* n) {
  (void)a; (void)i; (void)n;
  wset_lasterr(ERROR_FILE_NOT_FOUND);
  return 0;
}
static WINAPI HANDLE CreateFileMappingW(HANDLE f, void* sa, DWORD prot, DWORD hi, DWORD lo, const wchar16* n) {
  (void)f; (void)sa; (void)prot; (void)hi; (void)lo; (void)n;
  wset_lasterr(ERROR_NOT_SUPPORTED);
  return 0;
}
static WINAPI void* MapViewOfFile(HANDLE m, DWORD acc, DWORD hi, DWORD lo, size_t n) {
  (void)m; (void)acc; (void)hi; (void)lo; (void)n;
  wset_lasterr(ERROR_NOT_SUPPORTED);
  return 0;
}
static WINAPI BOOL UnmapViewOfFile(const void* p) {
  (void)p;
  return 0;
}
static WINAPI BOOL DeviceIoControl(HANDLE h, DWORD code, void* in, DWORD nin, void* out, DWORD nout, DWORD* ret,
                                   void* ov) {
  (void)h; (void)code; (void)in; (void)nin; (void)out; (void)nout; (void)ov;
  if (ret) *ret = 0;
  wset_lasterr(ERROR_NOT_SUPPORTED);
  return 0;
}
BOOL wfile_link_copy(const wchar16* link, const wchar16* target, int sym, DWORD fl); /* file.c */
static WINAPI BOOL CreateHardLinkW(const wchar16* a, const wchar16* b, void* sa) {
  (void)sa;
  return wfile_link_copy(a, b, 0, 0);
}
static WINAPI HANDLE FindFirstStreamW(const wchar16* f, int lvl, void* data, DWORD fl) {
  (void)f; (void)lvl; (void)data; (void)fl;
  wset_lasterr(ERROR_HANDLE_EOF); /* sem streams alternativos */
  return INVALID_HANDLE_VALUE;
}
static WINAPI BOOL FindNextStreamW(HANDLE h, void* data) {
  (void)h;
  (void)data;
  wset_lasterr(ERROR_HANDLE_EOF);
  return 0;
}
static WINAPI BOOL MoveFileWithProgressW(const wchar16* a, const wchar16* b, void* cb, void* data, DWORD fl) {
  typedef BOOL (WINAPI * mv_fn)(const wchar16*, const wchar16*, DWORD);
  mv_fn mv = (mv_fn)builtin_lookup("MoveFileExW");
  (void)cb;
  (void)data;
  return mv ? mv(a, b, fl) : 0;
}
static WINAPI BOOL GetDiskFreeSpaceW(const wchar16* root, DWORD* spc, DWORD* bps, DWORD* freec, DWORD* totalc) {
  unsigned t = 0, f = 0;
  char r = wp()->cwd[0];
  if (root && root[0] && root[1] == ':') r = (char)root[0];
  if (k_dfree(r, &t, &f) < 0) {
    t = 64u << 20;
    f = 32u << 20;
  }
  if (spc) *spc = 8;
  if (bps) *bps = 512;
  if (freec) *freec = f / 4; /* clusters de 4 KB */
  if (totalc) *totalc = t / 4;
  return 1;
}
static WINAPI DWORD GetLogicalDriveStringsW(DWORD n, wchar16* buf) {
  unsigned mask = k_drive_mask();
  DWORD need = 1, o = 0;
  int i;
  for (i = 0; i < 26; i++)
    if (mask & (1u << i)) need += 4;
  if (need > n) return need;
  for (i = 0; i < 26; i++)
    if (mask & (1u << i)) {
      buf[o++] = (wchar16)('A' + i);
      buf[o++] = ':';
      buf[o++] = '\\';
      buf[o++] = 0;
    }
  buf[o] = 0;
  return o;
}
static WINAPI long CompareFileTime(const uint64_t* a, const uint64_t* b) { return *a < *b ? -1 : *a > *b ? 1 : 0; }
static WINAPI BOOL LocalFileTimeToFileTime(const uint64_t* a, uint64_t* b) {
  *b = *a - (uint64_t)((int64_t)wtz_offset_min() * 600000000ll); /* SET FUSO (k32.c) */
  return 1;
}
/* FILETIME <-> data/hora do DOS (FAT): por SYSTEMTIME, do misc.c */
struct systemtime {
  uint16_t year, month, dow, day, hour, minute, second, ms;
};
static WINAPI BOOL FileTimeToDosDateTime(const uint64_t* ft, uint16_t* date, uint16_t* time) {
  typedef BOOL (WINAPI * f2s)(const uint64_t*, struct systemtime*);
  f2s conv = (f2s)builtin_lookup("FileTimeToSystemTime");
  struct systemtime st;
  if (!conv || !conv(ft, &st) || st.year < 1980 || st.year > 2107) {
    wset_lasterr(ERROR_INVALID_PARAMETER);
    return 0;
  }
  *date = (uint16_t)(((st.year - 1980) << 9) | (st.month << 5) | st.day);
  *time = (uint16_t)((st.hour << 11) | (st.minute << 5) | (st.second / 2));
  return 1;
}
static WINAPI BOOL DosDateTimeToFileTime(uint16_t date, uint16_t time, uint64_t* ft) {
  typedef BOOL (WINAPI * s2f)(const struct systemtime*, uint64_t*);
  s2f conv = (s2f)builtin_lookup("SystemTimeToFileTime");
  struct systemtime st;
  memset(&st, 0, sizeof(st));
  st.year = (uint16_t)(1980 + (date >> 9));
  st.month = (uint16_t)((date >> 5) & 15);
  st.day = (uint16_t)(date & 31);
  st.hour = (uint16_t)(time >> 11);
  st.minute = (uint16_t)((time >> 5) & 63);
  st.second = (uint16_t)((time & 31) * 2);
  return conv ? conv(&st, ft) : 0;
}

/* ---------- user32 / advapi32 ---------- */
static WINAPI wchar16* CharUpperW(wchar16* s) {
  /* ponteiro ou um caractere so (palavra alta zero) */
  if ((uintptr_t)s < 0x10000) {
    wchar16 c = (wchar16)(uintptr_t)s;
    if ((c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7)) c = (wchar16)(c - 32);
    return (wchar16*)(uintptr_t)c;
  }
  {
    wchar16* p;
    for (p = s; *p; p++)
      if ((*p >= 'a' && *p <= 'z') || (*p >= 0xE0 && *p <= 0xFE && *p != 0xF7)) *p = (wchar16)(*p - 32);
  }
  return s;
}
static WINAPI wchar16* CharLowerW(wchar16* s) {
  if ((uintptr_t)s < 0x10000) {
    wchar16 c = (wchar16)(uintptr_t)s;
    if ((c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7)) c = (wchar16)(c + 32);
    return (wchar16*)(uintptr_t)c;
  }
  {
    wchar16* p;
    for (p = s; *p; p++)
      if ((*p >= 'A' && *p <= 'Z') || (*p >= 0xC0 && *p <= 0xDE && *p != 0xD7)) *p = (wchar16)(*p + 32);
  }
  return s;
}
static WINAPI char* CharPrevExA(uint16_t cp, const char* start, const char* cur, DWORD fl) {
  (void)cp;
  (void)fl;
  return (char*)(cur > start ? cur - 1 : start);
}
static WINAPI char* CharNextA(const char* s) { return (char*)(*s ? s + 1 : s); }
static WINAPI BOOL GetFileSecurityW(const wchar16* f, DWORD info, void* sd, DWORD n, DWORD* need) {
  (void)f; (void)info; (void)sd; (void)n;
  if (need) *need = 0;
  wset_lasterr(ERROR_NOT_SUPPORTED);
  return 0;
}
static WINAPI BOOL SetFileSecurityW(const wchar16* f, DWORD info, void* sd) {
  (void)f; (void)info; (void)sd;
  return 1;
}

/* ---------- miudezas de console, OEM, seguranca ---------- */
static WINAPI void OutputDebugStringW(const wchar16* s) {
  char* t = wdup16to8(s);
  wlog("OutputDebugString: ", t ? t : "");
  k_free(t);
}
static WINAPI void OutputDebugStringA(const char* s) { wlog("OutputDebugString: ", s ? s : ""); }
static WINAPI BOOL ReadConsoleW(HANDLE h, wchar16* buf, DWORD n, DWORD* got, void* ctl) {
  /* a linha (com \r\n) sai aos pedacos de ate n: com o buffer menor que
   * ela, o resto vem na proxima chamada (antes: linha cortada em 253) */
  char line[4096];
  int len, w;
  (void)h;
  (void)ctl;
  if (!buf || !n) {
    if (got) *got = 0;
    return 1;
  }
  len = wcon_read(line, n < sizeof(line) ? (int)n : (int)sizeof(line), 1);
  w = wutf8_to_16(line, len, buf, (int)n);
  if (got) *got = (DWORD)w;
  return 1;
}
/* OEM <-> ANSI: o SODOS e UTF-8/Latin-1 nas duas pontas: so copia */
static WINAPI BOOL OemToCharA(const char* s, char* d) {
  if (d != s) strcpy(d, s);
  return 1;
}
static WINAPI BOOL OemToCharBuffA(const char* s, char* d, DWORD n) {
  if (d != s) memcpy(d, s, n);
  return 1;
}
static WINAPI BOOL OemToCharBuffW(const char* s, wchar16* d, DWORD n) {
  DWORD i;
  for (i = 0; i < n; i++) d[i] = (uint8_t)s[i];
  return 1;
}
static WINAPI BOOL CharToOemA(const char* s, char* d) { return OemToCharA(s, d); }
static WINAPI BOOL CharToOemBuffA(const char* s, char* d, DWORD n) { return OemToCharBuffA(s, d, n); }
static WINAPI BOOL CharToOemBuffW(const wchar16* s, char* d, DWORD n) {
  DWORD i;
  for (i = 0; i < n; i++) d[i] = s[i] < 256 ? (char)s[i] : '?';
  return 1;
}
static WINAPI int CompareStringA(DWORD lcid, DWORD fl, const char* a, int na, const char* b, int nb) {
  int i;
  (void)lcid;
  if (na < 0) na = (int)strlen(a);
  if (nb < 0) nb = (int)strlen(b);
  for (i = 0; i < na && i < nb; i++) {
    char x = a[i], y = b[i];
    if (fl & 1) {
      if (x >= 'a' && x <= 'z') x = (char)(x - 32);
      if (y >= 'a' && y <= 'z') y = (char)(y - 32);
    }
    if (x != y) return (uint8_t)x < (uint8_t)y ? 1 : 3;
  }
  return na == nb ? 2 : na < nb ? 1 : 3;
}
static WINAPI BOOL BackupRead(HANDLE h, void* b, DWORD n, DWORD* got, BOOL abort, BOOL sec, void** ctx) {
  (void)h; (void)b; (void)n; (void)abort; (void)sec; (void)ctx;
  if (got) *got = 0;
  return 1; /* fim: sem streams de backup */
}
static WINAPI BOOL BackupSeek(HANDLE h, DWORD lo, DWORD hi, DWORD* slo, DWORD* shi, void** ctx) {
  (void)h; (void)lo; (void)hi; (void)ctx;
  if (slo) *slo = 0;
  if (shi) *shi = 0;
  return 0;
}
static WINAPI BOOL ExitWindowsEx(DWORD fl, DWORD r) {
  (void)fl;
  (void)r;
  wlog("ExitWindowsEx ignorado (o programa pediu para reiniciar o Windows)", 0);
  return 0;
}
static WINAPI BOOL SetSuspendState(BOOL h, BOOL f, BOOL w) {
  (void)h; (void)f; (void)w;
  return 0;
}
static WINAPI long LsaOpenPolicy(void* sys, void* attr, DWORD acc, HANDLE* h) {
  (void)sys; (void)attr; (void)acc;
  if (h) *h = 0;
  return (long)0xC0000022; /* STATUS_ACCESS_DENIED */
}
static WINAPI long LsaClose(HANDLE h) {
  (void)h;
  return 0;
}
static WINAPI long LsaAddAccountRights(HANDLE h, void* sid, void* r, DWORD n) {
  (void)h; (void)sid; (void)r; (void)n;
  return (long)0xC0000022;
}
static WINAPI BOOL ConvertStringSidToSidW(const wchar16* s, void** sid) {
  uint8_t* p = (uint8_t*)wzalloc(16);
  (void)s;
  if (!p) return 0;
  p[0] = 1;
  p[1] = 1;
  p[7] = 5;
  *sid = p;
  return 1;
}
static WINAPI DWORD GetSecurityDescriptorLength(void* sd) {
  (void)sd;
  return 20;
}
/* SHLWAPI #176: IUnknown_QueryService */
static WINAPI long IUnknown_QueryService(void* unk, const void* sid, const void* iid, void** out) {
  (void)unk; (void)sid; (void)iid;
  if (out) *out = 0;
  return (long)0x80004002; /* E_NOINTERFACE */
}

/* ---------- oleaut32: DECIMAL (VarDecRound, VarDecCmp) ----------
 * O CLR chama as duas (carga atrasada, ordinais 203 e 204) nas contas com
 * System.Decimal: Decimal.Round e as comparacoes. Antes eram esboco que
 * devolvia 0 sem escrever o resultado: o ZLauncher (Point Blank) caia ao abrir
 * a janela do caminho da instalacao. DECIMAL: wReserved, scale, sign (0x80 =
 * negativo), Hi32, Lo64: valor = (Hi32:Lo64) / 10^scale. So 32 bits (WINE32). */
struct wdecimal {
  uint16_t res;
  uint8_t scale, sign;
  uint32_t hi;
  uint32_t lo, mid;
};
#define DEC_W 7
static void dec_get(const struct wdecimal* d, uint32_t* m) {
  memset(m, 0, sizeof(uint32_t) * DEC_W);
  m[0] = d->lo;
  m[1] = d->mid;
  m[2] = d->hi;
}
static int dec_zero(const uint32_t* m) {
  int i;
  for (i = 0; i < DEC_W; i++)
    if (m[i]) return 0;
  return 1;
}
static void dec_mul10(uint32_t* m) {
  uint32_t carry = 0;
  int i;
  for (i = 0; i < DEC_W; i++) {
    uint64_t v = (uint64_t)m[i] * 10u + carry;
    m[i] = (uint32_t)v;
    carry = (uint32_t)(v >> 32);
  }
}
static unsigned dec_div10(uint32_t* m) { /* devolve o resto */
  uint32_t rem = 0;
  int i;
  for (i = DEC_W - 1; i >= 0; i--) {
    uint64_t v = ((uint64_t)rem << 32) | m[i];
    m[i] = (uint32_t)(v / 10u);
    rem = (uint32_t)(v % 10u);
  }
  return rem;
}
static int dec_ucmp(const uint32_t* a, const uint32_t* b) {
  int i;
  for (i = DEC_W - 1; i >= 0; i--)
    if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
  return 0;
}
/* VARCMP_LT 0, VARCMP_EQ 1, VARCMP_GT 2 */
static WINAPI long VarDecCmp(const struct wdecimal* l, const struct wdecimal* r) {
  uint32_t a[DEC_W], b[DEC_W];
  int sl, sr, c, i;
  if (!l || !r) return (long)0x80070057;
  dec_get(l, a);
  dec_get(r, b);
  sl = dec_zero(a) ? 0 : (l->sign & 0x80) ? -1 : 1;
  sr = dec_zero(b) ? 0 : (r->sign & 0x80) ? -1 : 1;
  if (sl != sr) return sl < sr ? 0 : 2;
  if (!sl) return 1;
  for (i = l->scale; i < r->scale; i++) dec_mul10(a);
  for (i = r->scale; i < l->scale; i++) dec_mul10(b);
  c = dec_ucmp(a, b);
  if (sl < 0) c = -c;
  return c < 0 ? 0 : c > 0 ? 2 : 1;
}
/* arredonda para 'places' casas, empate para o par (como o Decimal.Round) */
static WINAPI long VarDecRound(const struct wdecimal* in, int places, struct wdecimal* out) {
  uint32_t m[DEC_W];
  unsigned d = 0, sticky = 0;
  int k;
  if (!in || !out || places < 0) return (long)0x80070057;
  if (in->scale <= places) {
    *out = *in;
    return 0;
  }
  dec_get(in, m);
  for (k = in->scale - places; k > 0; k--) {
    sticky |= d;
    d = dec_div10(m);
  }
  if (d > 5 || (d == 5 && (sticky || (m[0] & 1)))) {
    int i;
    for (i = 0; i < DEC_W && ++m[i] == 0; i++) {
    }
  }
  out->res = 0;
  out->scale = (uint8_t)places;
  out->sign = in->sign;
  out->lo = m[0];
  out->mid = m[1];
  out->hi = m[2];
  return 0;
}

#define S(n) {#n, (void*)n}
const struct wine_sym compat_syms[] = {
    S(VarDecCmp), S(VarDecRound),
    S(OutputDebugStringW), S(OutputDebugStringA), S(ReadConsoleW), S(OemToCharA), S(OemToCharBuffA),
    S(OemToCharBuffW), S(CharToOemA), S(CharToOemBuffA), S(CharToOemBuffW), S(CompareStringA), S(BackupRead),
    S(BackupSeek), S(ExitWindowsEx), S(SetSuspendState), S(LsaOpenPolicy), S(LsaClose), S(LsaAddAccountRights),
    S(ConvertStringSidToSidW), S(GetSecurityDescriptorLength), S(IUnknown_QueryService),
    S(SysAllocStringLen), S(SysAllocString), S(SysAllocStringByteLen), S(SysFreeString), S(SysStringLen),
    S(SysStringByteLen), S(SysReAllocStringLen), S(VariantInit), S(VariantClear), S(VariantCopy), S(VariantCopyInd),
    {"wcscmp", (void*)ms_wcscmp}, {"wcsstr", (void*)ms_wcsstr}, {"wcschr", (void*)ms_wcschr},
    {"wcscpy", (void*)ms_wcscpy}, {"wcscat", (void*)ms_wcscat}, {"wcsncmp", (void*)ms_wcsncmp},
    S(__dllonexit), S(_beginthreadex), S(_endthreadex), S(_get_osfhandle), S(_CxxThrowException),
    S(__CxxFrameHandler), {"__CxxFrameHandler3", (void*)__CxxFrameHandler}, S(GetLargePageMinimum),
    S(SetFileApisToOEM), S(SetFileApisToANSI), S(AreFileApisANSI), S(SetProcessAffinityMask), S(OpenEventW),
    S(OpenFileMappingW), S(CreateFileMappingW), S(MapViewOfFile), S(UnmapViewOfFile), S(DeviceIoControl),
    S(CreateHardLinkW), S(FindFirstStreamW), S(FindNextStreamW), S(MoveFileWithProgressW),
    S(GetDiskFreeSpaceW), S(GetLogicalDriveStringsW), S(CompareFileTime), S(LocalFileTimeToFileTime),
    S(FileTimeToDosDateTime), S(DosDateTimeToFileTime), S(CharUpperW), S(CharLowerW), S(CharPrevExA),
    S(CharNextA), S(GetFileSecurityW), S(SetFileSecurityW),
    {0, 0}};
