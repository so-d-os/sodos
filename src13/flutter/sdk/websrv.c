/* websrv.c - servidor HTTP de arquivos para o "flutter run -d chrome" e
 * "-d web-server" do SODOS (sdk/flutcli.c). E um EXE do Windows (roda pelo
 * WINE.DLL) porque o kernel do SODOS so tem soquete cliente: listen/accept
 * existem no WINE.DLL (wine/dll/net.c, a tabela WINELB entre programas do
 * WINE), e o Chrome, que e do WINE, so acha um servidor em 127.0.0.1 se ele
 * tambem for. Sem libc: kernel32 e ws2_32. Feito pelo wine/tests/build-pe.sh
 * (o stage-sdk.sh o chama).
 *
 *   WEBSRV.EXE D:\PASTA [PORTA]
 *
 * Serve a PASTA (a saida do "flutter build web") com os tipos que o Flutter
 * Web pede (application/wasm para o CanvasKit); caminho sem extensao que nao
 * existe devolve o index.html (rotas do app). Uma thread por conexao, sempre
 * "Connection: close". Fica no ar ate fechar a janela. */
#ifdef __x86_64__
#define API __attribute__((ms_abi))
#else
#define API __attribute__((stdcall))
#endif
typedef unsigned int DWORD;
typedef void* HANDLE;
typedef int BOOL;
typedef unsigned long long u64;
typedef __SIZE_TYPE__ size_t;
#ifdef __x86_64__
typedef u64 SOCKET;
#else
typedef unsigned int SOCKET;
#endif
#define INVALID_SOCKET ((SOCKET)~(SOCKET)0)
#define INVALID_HANDLE ((HANDLE)(~(size_t)0))

API HANDLE GetStdHandle(DWORD);
API BOOL WriteFile(HANDLE, const void*, DWORD, DWORD*, void*);
API BOOL ReadFile(HANDLE, void*, DWORD, DWORD*, void*);
API void ExitProcess(DWORD);
API DWORD GetLastError(void);
API const char* GetCommandLineA(void);
API HANDLE CreateFileA(const char*, DWORD, DWORD, void*, DWORD, DWORD, HANDLE);
API DWORD GetFileSize(HANDLE, DWORD*);
API DWORD GetFileAttributesA(const char*);
API BOOL CloseHandle(HANDLE);
API HANDLE CreateThread(void*, size_t, DWORD(API*)(void*), void*, DWORD, DWORD*);
API void* HeapAlloc(HANDLE, DWORD, size_t);
API BOOL HeapFree(HANDLE, DWORD, void*);
API HANDLE GetProcessHeap(void);


struct sockaddr_in {
  unsigned short family, port;
  unsigned int addr;
  char zero[8];
};
API int WSAStartup(unsigned short, void*);
API SOCKET socket(int, int, int);
API int bind(SOCKET, const void*, int);
API int listen(SOCKET, int);
API SOCKET accept(SOCKET, void*, int*);
API int recv(SOCKET, char*, int, int);
API int send(SOCKET, const char*, int, int);
API int closesocket(SOCKET);
API int WSAGetLastError(void);

/* o gcc pode chamar estas mesmo com -fno-builtin */
void* memset(void* d, int c, size_t n) {
  unsigned char* p = d;
  while (n--) *p++ = (unsigned char)c;
  return d;
}
void* memcpy(void* d, const void* s, size_t n) {
  unsigned char* p = d;
  const unsigned char* q = s;
  while (n--) *p++ = *q++;
  return d;
}

static HANDLE out;
static char raiz[600];
static int porta = 8080;
static volatile long npedidos;

static int slen(const char* s) {
  int n = 0;
  while (s[n]) n++;
  return n;
}
static void escreve(const char* s) {
  DWORD w;
  WriteFile(out, s, (DWORD)slen(s), &w, 0);
}
static char* num(char* p, u64 v) {
  char b[24];
  int n = 0;
  do b[n++] = (char)('0' + v % 10); while (v /= 10);
  while (n) *p++ = b[--n];
  *p = 0;
  return p;
}
static char* cat(char* p, const char* s) {
  while (*s) *p++ = *s++;
  *p = 0;
  return p;
}
static int ieq(const char* a, const char* b) {
  for (; *a && *b; a++, b++) {
    char x = *a, y = *b;
    if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
    if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
    if (x != y) return 0;
  }
  return *a == *b;
}

static const char* tipo(const char* path) {
  static const char* t[] = {"html", "text/html; charset=utf-8", "js", "text/javascript; charset=utf-8",
                            "mjs", "text/javascript; charset=utf-8", "json", "application/json",
                            "css", "text/css", "wasm", "application/wasm", "png", "image/png",
                            "jpg", "image/jpeg", "jpeg", "image/jpeg", "gif", "image/gif",
                            "webp", "image/webp", "svg", "image/svg+xml", "ico", "image/x-icon",
                            "ttf", "font/ttf", "otf", "font/otf", "woff", "font/woff",
                            "woff2", "font/woff2", "txt", "text/plain; charset=utf-8",
                            "mp3", "audio/mpeg", "mp4", "video/mp4", 0};
  const char* e = 0;
  int i;
  for (; *path; path++) {
    if (*path == '.') e = path + 1;
    if (*path == '\\') e = 0;
  }
  if (e)
    for (i = 0; t[i]; i += 2)
      if (ieq(e, t[i])) return t[i + 1];
  return "application/octet-stream";
}

static int hexv(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static int existe_arq(const char* p) {
  DWORD a = GetFileAttributesA(p);
  return a != 0xFFFFFFFFu && !(a & 0x10);
}

static void envia_tudo(SOCKET s, const char* b, int n) {
  while (n > 0) {
    int k = send(s, b, n, 0);
    if (k <= 0) return;
    b += k;
    n -= k;
  }
}

static DWORD API atende(void* arg) {
  SOCKET s = (SOCKET)(size_t)arg;
  char req[8192], cam[1200], cab[600], *p, *q;
  int n = 0, k, head = 0, i, rota = 0;
  long id = __sync_add_and_fetch(&npedidos, 1);
  HANDLE f;
  DWORD tam, lidos;
  char* buf;
  /* le ate o fim dos cabecalhos */
  for (;;) {
    k = recv(s, req + n, (int)sizeof(req) - 1 - n, 0);
    if (k <= 0) {
      closesocket(s);
      return 0;
    }
    n += k;
    req[n] = 0;
    for (i = 3; i < n; i++)
      if (req[i - 3] == '\r' && req[i - 2] == '\n' && req[i - 1] == '\r' && req[i] == '\n') break;
    if (i < n || n >= (int)sizeof(req) - 1) break;
  }
  head = req[0] == 'H';
  p = req;
  while (*p && *p != ' ') p++;
  while (*p == ' ') p++;
  /* caminho: decodifica %XX, corta ?query, troca / por \ */
  q = cat(cam, raiz);
  for (i = 0; p[i] && p[i] != ' ' && p[i] != '?' && p[i] != '#' && q < cam + sizeof(cam) - 20; i++) {
    char c = p[i];
    if (c == '%' && hexv(p[i + 1]) >= 0 && hexv(p[i + 2]) >= 0) {
      c = (char)(hexv(p[i + 1]) * 16 + hexv(p[i + 2]));
      i += 2;
    }
    if (c == '/') c = '\\';
    if (c == '.' && q[-1] == '.') { /* ".." fora */
      envia_tudo(s, "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", 64);
      closesocket(s);
      return 0;
    }
    *q++ = c;
  }
  *q = 0;
  if (q[-1] == '\\') cat(q, "index.html");
  if (!existe_arq(cam)) {
    /* rota do app (sem extensao no ultimo pedaco): o index.html */
    char* u = cam;
    int ponto = 0;
    for (p = cam; *p; p++) {
      if (*p == '\\') ponto = 0;
      if (*p == '.') ponto = 1;
    }
    (void)u;
    if (!ponto) {
      cat(cat(cam, raiz), "\\index.html");
      rota = 1;
    }
  }
  f = CreateFileA(cam, 0x80000000u /* GENERIC_READ */, 1 /* SHARE_READ */, 0, 3 /* OPEN_EXISTING */, 0, 0);
  if (f == INVALID_HANDLE || !f) {
    const char* m = "HTTP/1.1 404 Not Found\r\nContent-Type: text/plain\r\nContent-Length: 9\r\nConnection: close\r\n\r\nnao achou";
    envia_tudo(s, m, slen(m));
    if (id <= 200) {
      char l[1300];
      cat(cat(cat(num(l, (u64)id), " 404 "), cam), "\r\n");
      escreve(l);
    }
    closesocket(s);
    return 0;
  }
  tam = GetFileSize(f, 0);
  p = cat(cab, "HTTP/1.1 200 OK\r\nContent-Type: ");
  p = cat(p, tipo(cam));
  p = cat(p, "\r\nContent-Length: ");
  p = num(p, tam);
  p = cat(p, "\r\nCache-Control: no-cache\r\nConnection: close\r\n\r\n");
  envia_tudo(s, cab, (int)(p - cab));
  if (!head) {
    buf = HeapAlloc(GetProcessHeap(), 0, 65536);
    while (buf && ReadFile(f, buf, 65536, &lidos, 0) && lidos > 0) envia_tudo(s, buf, (int)lidos);
    if (buf) HeapFree(GetProcessHeap(), 0, buf);
  }
  CloseHandle(f);
  if (id <= 60 || id % 100 == 0) {
    char l[1300];
    p = cat(num(l, (u64)id), rota ? " 200 (rota) " : " 200 ");
    p = cat(p, cam + slen(raiz));
    p = cat(p, " ");
    p = num(p, tam);
    cat(p, "\r\n");
    escreve(l);
  }
  /* espera o outro lado fechar (o Chrome le tudo antes) */
  while (recv(s, req, sizeof(req), 0) > 0) {
  }
  closesocket(s);
  return 0;
}

void start(void) {
  const char* c = GetCommandLineA();
  char* r = raiz;
  char wsa[512], l[800], *p;
  struct sockaddr_in a;
  SOCKET ls;
  out = GetStdHandle((DWORD)-11);
  /* pula o nome do programa */
  if (*c == '"') {
    c++;
    while (*c && *c != '"') c++;
    if (*c) c++;
  } else
    while (*c && *c != ' ') c++;
  while (*c == ' ') c++;
  if (*c == '"') {
    c++;
    while (*c && *c != '"' && r < raiz + sizeof(raiz) - 1) *r++ = *c++;
    if (*c) c++;
  } else
    while (*c && *c != ' ' && r < raiz + sizeof(raiz) - 1) *r++ = (*c == '/') ? '\\' : *c, c++;
  *r = 0;
  while (r > raiz + 3 && r[-1] == '\\') *--r = 0;
  while (*c == ' ') c++;
  if (*c >= '0' && *c <= '9') {
    porta = 0;
    while (*c >= '0' && *c <= '9') porta = porta * 10 + (*c++ - '0');
  }
  if (!raiz[0]) {
    escreve("uso: WEBSRV.EXE D:\\PASTA [PORTA]\r\n");
    ExitProcess(1);
  }
  cat(cat(l, raiz), "\\index.html");
  if (!existe_arq(l)) {
    escreve("webserve: sem ");
    escreve(l);
    escreve("\r\n");
    ExitProcess(1);
  }
  WSAStartup(0x0202, wsa);
  ls = socket(2 /* AF_INET */, 1 /* SOCK_STREAM */, 6 /* TCP */);
  memset(&a, 0, sizeof(a));
  a.family = 2;
  a.port = (unsigned short)(((porta & 0xFF) << 8) | ((porta >> 8) & 0xFF));
  a.addr = 0x0100007Fu; /* 127.0.0.1 */
  if (ls == INVALID_SOCKET || bind(ls, &a, sizeof(a)) != 0 || listen(ls, 32) != 0) {
    p = cat(l, "webserve: nao abriu a porta ");
    p = num(p, (u64)porta);
    p = cat(p, " (erro ");
    p = num(p, (u64)WSAGetLastError());
    cat(p, "; outro WEBSRV ja nela?)\r\n");
    escreve(l);
    ExitProcess(1);
  }
  p = cat(l, "webserve: http://127.0.0.1:");
  p = num(p, (u64)porta);
  p = cat(p, "/ servindo ");
  p = cat(p, raiz);
  cat(p, " (feche a janela para parar)\r\n");
  escreve(l);
  for (;;) {
    SOCKET s = accept(ls, 0, 0);
    HANDLE t;
    if (s == INVALID_SOCKET) continue;
    t = CreateThread(0, 256 * 1024, atende, (void*)(size_t)s, 0, 0);
    if (t) CloseHandle(t);
    else closesocket(s);
  }
}
