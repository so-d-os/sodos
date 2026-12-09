/* dirleak.c - abre, lista com NtQueryDirectoryFile e fecha uma pasta 200
 * vezes (o readdir do Bun/Node), depois espera 15 s: a arena baixa (FREE) nao
 * pode cair. Antes de 09/12/2026 cada volta perdia 137 KB e um handle.
 * sh tests/build-pe.sh tests/dirleak.c DIRLEAK "kernel32:CreateFileW,CloseHandle,Sleep,ExitProcess,GetStdHandle,WriteFile ntdll:NtQueryDirectoryFile" */
#ifdef __x86_64__
#define W __attribute__((ms_abi))
#else
#define W __attribute__((stdcall))
#endif
typedef unsigned U;
extern W void* CreateFileW(const unsigned short*, U, U, void*, U, U, void*);
extern W int CloseHandle(void*);
extern W void Sleep(U);
extern W void ExitProcess(U);
extern W void* GetStdHandle(U);
extern W int WriteFile(void*, const void*, U, U*, void*);
extern W int NtQueryDirectoryFile(void*, void*, void*, void*, void*, void*, U, int, char, void*, char);
static unsigned char buf[8192];
static void num(char* t, U v, int n) { while (n--) { t[n] = (char)('0' + v % 10); v /= 10; } }
void start(void) {
  long long io[2];
  U i, k, dirs = 0, ents = 0, calls = 0, w;
  char m[] = "dirleak: 0000 pastas, 00000 itens, 00000 chamadas\r\n";
  for (i = 0; i < 200; i++) {
    void* h = CreateFileW(L"D:\\SODOS", 0x80000000u, 7, 0, 3, 0x02000000u, 0);
    if (h == (void*)(long)-1) continue;
    dirs++;
    for (k = 0; k < 50; k++) {
      unsigned char* p = buf;
      int st = NtQueryDirectoryFile(h, 0, 0, 0, io, buf, sizeof(buf), 1, 0, 0, k == 0);
      calls++;
      if (st) break;
      for (;;) { ents++; if (!*(U*)p) break; p += *(U*)p; }
    }
    CloseHandle(h);
  }
  num(m + 9, dirs, 4); num(m + 22, ents, 5); num(m + 35, calls, 5);
  WriteFile(GetStdHandle((U)-11), m, sizeof(m) - 1, &w, 0);
  Sleep(15000);
  ExitProcess(0);
}
