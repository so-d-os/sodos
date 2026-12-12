/* rdstdin.c - teste do stdin do console no WINE (wcon_read): le uma linha
 * com ReadFile de 16 em 16 bytes e outra com ReadConsoleW de 8 em 8, e
 * mostra quantos bytes chegaram. Antes a linha cortava em 253 e um ReadFile
 * menor que ela perdia o resto. Feito pelo tests/build-pe.sh. */
#ifdef __x86_64__
#define API __attribute__((ms_abi))
#else
#define API __attribute__((stdcall))
#endif
typedef unsigned int DWORD;
typedef unsigned short WCHAR;
typedef void* HANDLE;
typedef int BOOL;

API HANDLE GetStdHandle(DWORD);
API BOOL WriteFile(HANDLE, const void*, DWORD, DWORD*, void*);
API BOOL ReadFile(HANDLE, void*, DWORD, DWORD*, void*);
API BOOL ReadConsoleW(HANDLE, void*, DWORD, DWORD*, void*);
API void ExitProcess(DWORD);

static HANDLE out;
static void put(const char* s) {
  DWORD n = 0, w;
  while (s[n]) n++;
  WriteFile(out, s, n, &w, 0);
}
static void putn(unsigned v) {
  char b[12];
  int i = 11;
  b[i] = 0;
  do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v);
  put(b + i);
}
static char line[70000];

void start(void) {
  HANDLE in = GetStdHandle((DWORD)-10);
  DWORD got, total = 0, calls = 0, i;
  char tail[24];
  WCHAR wb[8];
  out = GetStdHandle((DWORD)-11);
  put("ReadFile (16): cole e Enter\r\n");
  for (;;) {
    if (!ReadFile(in, line + total, 16, &got, 0) || !got) break;
    total += got;
    calls++;
    if (line[total - 1] == '\n' || total > sizeof(line) - 32) break;
  }
  put("bytes ");
  putn(total);
  put(" em ");
  putn(calls);
  put(" chamadas; fim: [");
  for (i = 0; i < 20 && i + 2 < total; i++) tail[i] = line[total - 22 + i];
  tail[i] = 0;
  put(total > 22 ? tail : "");
  put("]\r\n");
  put("ReadConsoleW (8): cole e Enter\r\n");
  total = calls = 0;
  for (;;) {
    if (!ReadConsoleW(in, wb, 8, &got, 0) || !got) break;
    total += got;
    calls++;
    if (wb[got - 1] == '\n' || calls > 20000) break;
  }
  put("wchars ");
  putn(total);
  put(" em ");
  putn(calls);
  put(" chamadas\r\n");
  ExitProcess(0);
}
