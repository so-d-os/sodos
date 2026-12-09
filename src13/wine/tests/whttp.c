/* whttp.c - teste do WinHTTP do WINE (winhttp.c): GET sincrono com HTTPS.
 * Sem libc: so kernel32 e winhttp. Feito pelo tests/build-pe.sh (gcc + ld do
 * Debian, sem zig), em 64 (WHTTP64.EXE) e 32 bits (WHTTP32.EXE).
 *
 * Uso: WHTTP url [arquivo]          baixa e mostra status, cabecalhos, bytes
 *      WHTTP -cert url              certificado ruim: tem de falhar com 12175
 *                                   e passar com SECURITY_FLAG_IGNORE_* */
#ifdef __x86_64__
#define API __attribute__((ms_abi))
#else
#define API __attribute__((stdcall))
#endif
typedef unsigned int DWORD;
typedef unsigned short WCHAR;
typedef void* HANDLE;
typedef int BOOL;
typedef unsigned long long u64;

API HANDLE GetStdHandle(DWORD);
API BOOL WriteFile(HANDLE, const void*, DWORD, DWORD*, void*);
API void ExitProcess(DWORD);
API DWORD GetLastError(void);
API DWORD GetTickCount(void);
API const char* GetCommandLineA(void);
API HANDLE CreateFileA(const char*, DWORD, DWORD, void*, DWORD, DWORD, HANDLE);
API BOOL CloseHandle(HANDLE);

API HANDLE WinHttpOpen(const WCHAR*, DWORD, const WCHAR*, const WCHAR*, DWORD);
API HANDLE WinHttpConnect(HANDLE, const WCHAR*, unsigned short, DWORD);
API HANDLE WinHttpOpenRequest(HANDLE, const WCHAR*, const WCHAR*, const WCHAR*, const WCHAR*, const WCHAR**, DWORD);
API BOOL WinHttpSendRequest(HANDLE, const WCHAR*, DWORD, void*, DWORD, DWORD, void*);
API BOOL WinHttpReceiveResponse(HANDLE, void*);
API BOOL WinHttpQueryHeaders(HANDLE, DWORD, const WCHAR*, void*, DWORD*, DWORD*);
API BOOL WinHttpQueryDataAvailable(HANDLE, DWORD*);
API BOOL WinHttpReadData(HANDLE, void*, DWORD, DWORD*);
API BOOL WinHttpQueryOption(HANDLE, DWORD, void*, DWORD*);
API BOOL WinHttpSetOption(HANDLE, DWORD, const void*, DWORD);
API BOOL WinHttpCloseHandle(HANDLE);
API BOOL WinHttpCrackUrl(const WCHAR*, DWORD, DWORD, void*);

typedef struct {
  DWORD size;
  WCHAR* scheme;
  DWORD scheme_len;
  int nscheme;
  WCHAR* host;
  DWORD host_len;
  unsigned short port;
  WCHAR* user;
  DWORD user_len;
  WCHAR* pass;
  DWORD pass_len;
  WCHAR* path;
  DWORD path_len;
  WCHAR* extra;
  DWORD extra_len;
} URLC;

static HANDLE out;
static int failures;
static DWORD last_err; /* erro da ultima falha (o CloseHandle depois zera o GetLastError) */

static int slen(const char* s) {
  int n = 0;
  while (s[n]) n++;
  return n;
}
static void wr(const char* s) {
  DWORD w;
  WriteFile(out, s, (DWORD)slen(s), &w, 0);
}
static void wrn(u64 v) {
  char b[24];
  int k = 23;
  b[k] = 0;
  do {
    b[--k] = (char)('0' + v % 10);
    v /= 10;
  } while (v);
  wr(b + k);
}
static void wrhex(u64 v) {
  static const char hx[] = "0123456789abcdef";
  char b[17];
  int i;
  for (i = 15; i >= 0; i--) {
    b[i] = hx[v & 15];
    v >>= 4;
  }
  b[16] = 0;
  wr(b);
}
/* UTF-16 (so ASCII) para o console */
static void wrw(const WCHAR* s, int n) {
  char b[512];
  int i, k = 0;
  for (i = 0; (n < 0 ? s[i] != 0 : i < n); i++) {
    b[k++] = s[i] < 128 ? (char)s[i] : '?';
    if (k == (int)sizeof(b) - 1) {
      b[k] = 0;
      wr(b);
      k = 0;
    }
  }
  b[k] = 0;
  wr(b);
}
static void fail(const char* what) {
  last_err = GetLastError();
  wr("FALHOU: ");
  wr(what);
  wr(", erro ");
  wrn(last_err);
  wr("\r\n");
  failures++;
}
static void a2w(const char* a, WCHAR* w, int max) {
  int i;
  for (i = 0; a[i] && i < max - 1; i++) w[i] = (unsigned char)a[i];
  w[i] = 0;
}

static unsigned char buf[65536];
static WCHAR hdrs[32768];

/* um pedido no handle de conexao; devolve o status (0 = falhou) */
static DWORD request(HANDLE hc, const WCHAR* verb, const WCHAR* path, DWORD flags, DWORD secflags,
                     HANDLE file, int show) {
  HANDLE hr = WinHttpOpenRequest(hc, verb, path, 0, 0, 0, flags);
  DWORD status = 0, len, got, avail;
  u64 total = 0, hash = 1469598103934665603ull;
  DWORD t0 = GetTickCount();
  if (!hr) {
    fail("WinHttpOpenRequest");
    return 0;
  }
  if (secflags) WinHttpSetOption(hr, 31, &secflags, 4);
  if (!WinHttpSendRequest(hr, 0, 0, 0, 0, 0, 0)) {
    fail("WinHttpSendRequest");
    WinHttpCloseHandle(hr);
    return 0;
  }
  if (!WinHttpReceiveResponse(hr, 0)) {
    fail("WinHttpReceiveResponse");
    WinHttpCloseHandle(hr);
    return 0;
  }
  len = 4;
  if (!WinHttpQueryHeaders(hr, 19 | 0x20000000, 0, &status, &len, 0)) fail("QueryHeaders STATUS_CODE");
  if (show) {
    len = sizeof(hdrs);
    if (WinHttpQueryHeaders(hr, 22, 0, hdrs, &len, 0)) {
      wr("--- cabecalhos ---\r\n");
      wrw(hdrs, -1);
    } else {
      fail("QueryHeaders RAW_HEADERS_CRLF");
    }
    len = sizeof(hdrs);
    if (WinHttpQueryOption(hr, 34, hdrs, &len)) {
      wr("URL final: ");
      wrw(hdrs, -1);
      wr("\r\n");
    }
  }
  for (;;) {
    if (!WinHttpQueryDataAvailable(hr, &avail)) {
      fail("WinHttpQueryDataAvailable");
      break;
    }
    if (!avail) break;
    if (avail > sizeof(buf)) avail = sizeof(buf);
    if (!WinHttpReadData(hr, buf, avail, &got)) {
      fail("WinHttpReadData");
      break;
    }
    if (!got) break;
    {
      DWORD i, w;
      for (i = 0; i < got; i++) hash = (hash ^ buf[i]) * 1099511628211ull;
      if (file) WriteFile(file, buf, got, &w, 0);
    }
    total += got;
  }
  wr("status ");
  wrn(status);
  wr(", corpo ");
  wrn(total);
  wr(" bytes em ");
  wrn(GetTickCount() - t0);
  wr(" ms, fnv64 ");
  wrhex(hash);
  wr("\r\n");
  WinHttpCloseHandle(hr);
  return status;
}

API void start(void) {
  const char* cl = GetCommandLineA();
  char a[4][1024];
  int na = 0, cert_test = 0;
  WCHAR url[1024], host[256], path[1024];
  URLC uc;
  HANDLE hs, hc, file = 0;
  DWORD flags;
  out = GetStdHandle((DWORD)-11);
  /* argumentos: pula o nome do programa */
  while (*cl && na < 4) {
    int k = 0;
    while (*cl == ' ') cl++;
    if (!*cl) break;
    if (*cl == '"') {
      cl++;
      while (*cl && *cl != '"' && k < 1023) a[na][k++] = *cl++;
      if (*cl == '"') cl++;
    } else {
      while (*cl && *cl != ' ' && k < 1023) a[na][k++] = *cl++;
    }
    a[na][k] = 0;
    na++;
  }
  if (na >= 2 && a[1][0] == '-' && a[1][1] == 'c') {
    cert_test = 1;
    for (na = 1; na < 3; na++) {
      int i;
      for (i = 0; a[na + 1][i]; i++) a[na][i] = a[na + 1][i];
      a[na][i] = 0;
    }
    na = 2;
  }
  if (na < 2) {
    wr("uso: WHTTP url [arquivo] | WHTTP -cert url\r\n");
    ExitProcess(2);
  }
  a2w(a[1], url, 1024);
  {
    unsigned char* p = (unsigned char*)&uc;
    unsigned i;
    for (i = 0; i < sizeof(uc); i++) p[i] = 0;
  }
  uc.size = sizeof(uc);
  uc.host = host;
  uc.host_len = 256;
  uc.path = path;
  uc.path_len = 1024;
  uc.extra_len = 1; /* ponteiro para dentro da URL (a query) */
  if (!WinHttpCrackUrl(url, 0, 0, &uc)) {
    fail("WinHttpCrackUrl");
    ExitProcess(1);
  }
  if (uc.extra && uc.extra_len) { /* a query vai junto do caminho */
    DWORD i, n = uc.path_len;
    for (i = 0; i < uc.extra_len && n < 1023; i++) path[n++] = uc.extra[i];
    path[n] = 0;
  }
  wr("host ");
  wrw(host, -1);
  wr(" porta ");
  wrn(uc.port);
  wr(uc.nscheme == 2 ? " https" : " http");
  wr(" caminho ");
  wrw(path, -1);
  wr("\r\n");
  if (na >= 3) {
    file = CreateFileA(a[2], 0x40000000, 0, 0, 2, 0x80, 0); /* GENERIC_WRITE, CREATE_ALWAYS */
    if (file == (HANDLE)(long)-1) {
      fail("CreateFileA");
      file = 0;
    }
  }
  hs = WinHttpOpen((const WCHAR*)L"SODOS-whttp/1.0", 1, 0, 0, 0);
  if (!hs) {
    fail("WinHttpOpen");
    ExitProcess(1);
  }
  hc = WinHttpConnect(hs, host, uc.port, 0);
  if (!hc) {
    fail("WinHttpConnect");
    ExitProcess(1);
  }
  flags = uc.nscheme == 2 ? 0x00800000 : 0; /* WINHTTP_FLAG_SECURE */
  if (cert_test) {
    DWORD st = request(hc, 0, path, flags, 0, 0, 0);
    if (st) {
      wr("FALHOU: o certificado ruim foi aceito\r\n");
      failures++;
    } else if (last_err == 12175) {
      wr("ok: recusado com 12175 (ERROR_WINHTTP_SECURE_FAILURE)\r\n");
      failures--; /* a falha era a esperada */
    }
    st = request(hc, 0, path, flags, 0x100 | 0x200 | 0x1000 | 0x2000, 0, 0);
    wr(st ? "ok: aceito com SECURITY_FLAG_IGNORE_*\r\n" : "FALHOU: nem ignorando passou\r\n");
  } else {
    request(hc, 0, path, flags, 0, file, 1);
    wr("--- de novo na mesma conexao (keep-alive) ---\r\n");
    request(hc, (const WCHAR*)L"GET", path, flags, 0, 0, 0);
  }
  if (file) CloseHandle(file);
  WinHttpCloseHandle(hc);
  WinHttpCloseHandle(hs);
  wr(failures ? "RESULTADO: com falhas\r\n" : "RESULTADO: ok\r\n");
  ExitProcess(failures ? 1 : 0);
}
