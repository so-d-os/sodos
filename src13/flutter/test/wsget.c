/* wsget.c - cliente HTTP minimo pelo ws2_32 (como o Chrome), para testar o
 * WEBSRV.EXE (sdk/websrv.c) pelo TCP local do WINE.DLL: o WinHTTP do WINE vai
 * direto ao kernel e nao acha servidor local. Feito pelo
 * wine/tests/build-pe.sh.
 *
 *   WSGET.EXE PORTA /caminho D:\SAIDA.TXT     (127.0.0.1; grava a resposta toda) */
#ifdef __x86_64__
#define API __attribute__((ms_abi))
#else
#define API __attribute__((stdcall))
#endif
typedef unsigned int DWORD;
typedef void* HANDLE;
typedef int BOOL;
typedef __SIZE_TYPE__ size_t;
#ifdef __x86_64__
typedef unsigned long long SOCKET;
#else
typedef unsigned int SOCKET;
#endif
API const char* GetCommandLineA(void);
API HANDLE CreateFileA(const char*, DWORD, DWORD, void*, DWORD, DWORD, HANDLE);
API BOOL WriteFile(HANDLE, const void*, DWORD, DWORD*, void*);
API BOOL CloseHandle(HANDLE);
API void ExitProcess(DWORD);
API int WSAStartup(unsigned short, void*);
API SOCKET socket(int, int, int);
API int connect(SOCKET, const void*, int);
API int recv(SOCKET, char*, int, int);
API int send(SOCKET, const char*, int, int);
API int closesocket(SOCKET);

void* memset(void* d, int c, size_t n) {
  unsigned char* p = d;
  while (n--) *p++ = (unsigned char)c;
  return d;
}

struct sin {
  unsigned short family, port;
  unsigned int addr;
  char zero[8];
};

void start(void) {
  const char* c = GetCommandLineA();
  char cam[300], arq[300], req[400], buf[16384], wsa[512];
  int porta = 0, i, n;
  struct sin a;
  SOCKET s;
  HANDLE f;
  DWORD w;
  char* p;
  while (*c && *c != ' ') c++;
  while (*c == ' ') c++;
  while (*c >= '0' && *c <= '9') porta = porta * 10 + (*c++ - '0');
  while (*c == ' ') c++;
  for (i = 0; *c && *c != ' ' && i < 299; i++) cam[i] = *c++;
  cam[i] = 0;
  while (*c == ' ') c++;
  for (i = 0; *c && *c != ' ' && i < 299; i++) arq[i] = *c++;
  arq[i] = 0;
  f = CreateFileA(arq, 0x40000000u, 0, 0, 2 /* CREATE_ALWAYS */, 0, 0);
  WSAStartup(0x0202, wsa);
  s = socket(2, 1, 6);
  memset(&a, 0, sizeof(a));
  a.family = 2;
  a.port = (unsigned short)(((porta & 0xFF) << 8) | ((porta >> 8) & 0xFF));
  a.addr = 0x0100007Fu;
  if (connect(s, &a, sizeof(a)) != 0) {
    WriteFile(f, "connect falhou\r\n", 16, &w, 0);
    CloseHandle(f);
    ExitProcess(1);
  }
  p = req;
  for (c = "GET "; *c;) *p++ = *c++;
  for (c = cam; *c;) *p++ = *c++;
  for (c = " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n"; *c;) *p++ = *c++;
  send(s, req, (int)(p - req), 0);
  while ((n = recv(s, buf, sizeof(buf), 0)) > 0) WriteFile(f, buf, (DWORD)n, &w, 0);
  closesocket(s);
  CloseHandle(f);
  ExitProcess(0);
}
