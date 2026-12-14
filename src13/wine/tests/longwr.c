/* longwr.c - handle de vida longa grava no disco sem FlushFileBuffers.
 * O WINE.DLL guardava o arquivo aberto para escrita na memoria ate o
 * FlushFileBuffers/CloseHandle. O SQLite do Chrome (Cookies, History) deixa o
 * banco aberto e o WIN encerra o Chrome a forca: tudo o que mudou se perdia
 * e o Google derrubava a sessao (14/12/2026). Agora, aberto ha mais de 3 s,
 * o handle grava no lugar (file.c, LONG_MS).
 *
 * Grava "AAAA" em D:\TEMP\CK\LONGWR.DB, espera 4 s, grava "BBBB" no mesmo
 * lugar e fica 15 s com o arquivo aberto: nesse tempo o disco ja deve ter
 * "BBBB" (confira com TYPE). Depois fecha.
 * Monta com: sh tests/build-pe.sh tests/longwr.c LONGWR \
 *   "kernel32:GetStdHandle,WriteFile,CreateFileA,SetFilePointer,CloseHandle,ExitProcess,Sleep" */
typedef unsigned int DWORD;
typedef int BOOL;
typedef void* HANDLE;
#ifdef __x86_64__
#define API __attribute__((ms_abi))
#else
#define API __attribute__((stdcall))
#endif
API HANDLE GetStdHandle(DWORD);
API BOOL WriteFile(HANDLE, const void*, DWORD, DWORD*, void*);
API HANDLE CreateFileA(const char*, DWORD, DWORD, void*, DWORD, DWORD, HANDLE);
API DWORD SetFilePointer(HANDLE, int, int*, DWORD);
API BOOL CloseHandle(HANDLE);
API void ExitProcess(DWORD);
API void Sleep(DWORD);

static HANDLE out;
static void put(const char* s) {
  DWORD n = 0, k = 0;
  while (s[k]) k++;
  WriteFile(out, s, k, &n, 0);
}

void start(void) {
  HANDLE h;
  DWORD n;
  out = GetStdHandle((DWORD)-11);
  /* GENERIC_READ|GENERIC_WRITE, CREATE_ALWAYS */
  h = CreateFileA("D:\\TEMP\\CK\\LONGWR.DB", 0xC0000000u, 3, 0, 2, 0x80, 0);
  if (h == (HANDLE)-1) {
    put("FALHOU CreateFile\r\n");
    ExitProcess(1);
  }
  WriteFile(h, "AAAA", 4, &n, 0);
  put("gravou AAAA, espera 4 s\r\n");
  Sleep(4000);
  SetFilePointer(h, 0, 0, 0);
  WriteFile(h, "BBBB", 4, &n, 0);
  put("gravou BBBB no lugar; 15 s com o arquivo aberto\r\n");
  Sleep(15000);
  CloseHandle(h);
  put("fechou\r\n");
  ExitProcess(0);
}
