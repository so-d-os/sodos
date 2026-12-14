/* fileiocp.c - ReadFile/WriteFile OVERLAPPED num arquivo ligado a uma porta
 * de conclusao, como o net::FileStream do Chromium (upload de arquivo pelo
 * <input type=file>). No Windows o pacote vai para a porta mesmo quando o
 * ReadFile termina na hora; sem ele o envio do Chrome parava em 0%.
 * Monta com: sh tests/build-pe.sh tests/fileiocp.c FILEIOCP \
 *   "kernel32:GetStdHandle,WriteFile,ReadFile,CreateFileA,CreateIoCompletionPort,GetQueuedCompletionStatus,CloseHandle,ExitProcess,GetLastError,CreateEventA,WaitForSingleObject,DeleteFileA" */
typedef unsigned int DWORD;
typedef int BOOL;
typedef void* HANDLE;
#ifdef __x86_64__
typedef unsigned long long uptr;
#define API __attribute__((ms_abi))
#else
typedef unsigned long uptr;
#define API __attribute__((stdcall))
#endif
struct ovl {
  uptr internal, internal_high;
  DWORD off, off_high;
  HANDLE event;
};
API HANDLE GetStdHandle(DWORD);
API BOOL WriteFile(HANDLE, const void*, DWORD, DWORD*, struct ovl*);
API BOOL ReadFile(HANDLE, void*, DWORD, DWORD*, struct ovl*);
API HANDLE CreateFileA(const char*, DWORD, DWORD, void*, DWORD, DWORD, HANDLE);
API HANDLE CreateIoCompletionPort(HANDLE, HANDLE, uptr, DWORD);
API BOOL GetQueuedCompletionStatus(HANDLE, DWORD*, uptr*, struct ovl**, DWORD);
API BOOL CloseHandle(HANDLE);
API void ExitProcess(DWORD);
API DWORD GetLastError(void);
API HANDLE CreateEventA(void*, BOOL, BOOL, const char*);
API DWORD WaitForSingleObject(HANDLE, DWORD);
API BOOL DeleteFileA(const char*);

static HANDLE out;
static int falhas;
static void put(const char* s) {
  DWORD n = 0, k = 0;
  while (s[k]) k++;
  WriteFile(out, s, k, &n, 0);
}
static void num(DWORD v) {
  char b[16];
  int i = 15;
  b[i] = 0;
  do b[--i] = (char)('0' + v % 10); while (v /= 10);
  put(b + i);
}
static void check(int c, const char* what) {
  put(c ? "ok     " : "FALHOU ");
  put(what);
  put("\r\n");
  if (!c) falhas++;
}
static void zero(void* p, DWORD n) {
  char* c = (char*)p;
  while (n--) *c++ = 0;
}

#define ARQ "D:\\TEMP\\FILEIOCP.TMP"
void start(void) {
  HANDLE h, port, ev;
  struct ovl ov, *got;
  DWORD n, bytes;
  uptr key;
  char buf[64];
  BOOL r;
  out = GetStdHandle((DWORD)-11);
  /* GENERIC_READ|GENERIC_WRITE, CREATE_ALWAYS, FILE_FLAG_OVERLAPPED */
  h = CreateFileA(ARQ, 0xC0000000u, 3, 0, 2, 0x40000000u, 0);
  check(h != (HANDLE)-1, "CreateFile OVERLAPPED");
  port = CreateIoCompletionPort(h, 0, 0x1234, 1);
  check(port != 0, "CreateIoCompletionPort");

  zero(&ov, sizeof(ov));
  r = WriteFile(h, "conteudo do teste", 17, &n, &ov);
  check(r || GetLastError() == 997, "WriteFile OVERLAPPED");
  got = 0;
  bytes = 0;
  key = 0;
  r = GetQueuedCompletionStatus(port, &bytes, &key, &got, 2000);
  check(r && got == &ov && bytes == 17 && key == 0x1234, "conclusao do WriteFile na porta");

  zero(&ov, sizeof(ov));
  ev = CreateEventA(0, 1, 0, 0);
  ov.event = ev;
  zero(buf, sizeof(buf));
  r = ReadFile(h, buf, sizeof(buf), &n, &ov);
  check(r || GetLastError() == 997, "ReadFile OVERLAPPED");
  check(WaitForSingleObject(ev, 2000) == 0, "evento do OVERLAPPED ligado");
  got = 0;
  bytes = 0;
  r = GetQueuedCompletionStatus(port, &bytes, &key, &got, 2000);
  check(r && got == &ov && bytes == 17, "conclusao do ReadFile na porta (o que o Chrome espera)");
  check(buf[0] == 'c' && buf[16] == 'e', "dados lidos");

  zero(&ov, sizeof(ov));
  ov.off = 17;
  r = ReadFile(h, buf, sizeof(buf), &n, &ov);
  check(!r && GetLastError() == 38, "fim do arquivo: ERROR_HANDLE_EOF");
  r = GetQueuedCompletionStatus(port, &bytes, &key, &got, 300);
  check(!r && !got, "fim do arquivo: nada na porta");

  CloseHandle(h);
  CloseHandle(port);
  DeleteFileA(ARQ);
  put(falhas ? "FALHAS: " : "TUDO CERTO\r\n");
  if (falhas) {
    num((DWORD)falhas);
    put("\r\n");
  }
  ExitProcess((DWORD)falhas);
}
