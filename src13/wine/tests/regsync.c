/* regsync.c - o registro do WINE visto por dois processos ao mesmo tempo
 * (reg.c, reg_gen): o que um grava o outro, ja aberto, le sem reiniciar.
 *
 *   sh tests/build-pe.sh tests/regsync.c REGSYNC "kernel32:ExitProcess,GetCommandLineA,Sleep,CreateFileA,WriteFile,CloseHandle advapi32:RegCreateKeyExA,RegSetValueExA,RegQueryValueExA,RegCloseKey,RegDeleteValueA"
 *
 *   REGSYNC64 w N    grava HKCU\Software\SodosRegSync "v" = N e sai
 *   REGSYNC64 r      le "v" (antes), espera 6 s, le de novo e grava as duas
 *                    leituras em D:\TEMP\REGSYNC.TXT ("antes depois")
 */
#define API __attribute__((ms_abi))
typedef unsigned int DWORD;
typedef void* HANDLE;
typedef int BOOL;

API void ExitProcess(DWORD);
API const char* GetCommandLineA(void);
API void Sleep(DWORD);
API HANDLE CreateFileA(const char*, DWORD, DWORD, void*, DWORD, DWORD, HANDLE);
API BOOL WriteFile(HANDLE, const void*, DWORD, DWORD*, void*);
API BOOL CloseHandle(HANDLE);
API long RegCreateKeyExA(HANDLE, const char*, DWORD, char*, DWORD, DWORD, void*, HANDLE*, DWORD*);
API long RegSetValueExA(HANDLE, const char*, DWORD, DWORD, const void*, DWORD);
API long RegQueryValueExA(HANDLE, const char*, DWORD*, DWORD*, void*, DWORD*);
API long RegCloseKey(HANDLE);

#define HKCU ((HANDLE)(unsigned long long)0x80000001u)

static DWORD readv(void) {
  HANDLE k;
  DWORD v = 0, t = 0, n = 4;
  if (RegCreateKeyExA(HKCU, "Software\\SodosRegSync", 0, 0, 0, 0x20019, 0, &k, 0)) return 9999;
  if (RegQueryValueExA(k, "v", 0, &t, &v, &n)) v = 0;
  RegCloseKey(k);
  return v;
}
static int put(char* b, DWORD v) {
  char t[12];
  int n = 0, o = 0;
  do t[n++] = (char)('0' + v % 10); while ((v /= 10));
  while (n) b[o++] = t[--n];
  return o;
}

API void start(void) {
  const char* c = GetCommandLineA();
  const char* a = 0;
  int q = 0;
  for (; c && *c; c++) {
    if (*c == '"') q = !q;
    else if (*c == ' ' && !q && c[1] != ' ' && !a) a = c + 1;
  }
  if (a && a[0] == 'w') {
    HANDLE k;
    DWORD v = 0;
    const char* p = a + 1;
    while (*p == ' ') p++;
    for (; *p >= '0' && *p <= '9'; p++) v = v * 10 + (DWORD)(*p - '0');
    if (RegCreateKeyExA(HKCU, "Software\\SodosRegSync", 0, 0, 0, 0xF003F, 0, &k, 0)) ExitProcess(2);
    RegSetValueExA(k, "v", 0, 4, &v, 4);
    RegCloseKey(k);
    ExitProcess(0);
  } else {
    char b[40];
    int o = 0;
    DWORD w;
    DWORD v1 = readv(), v2;
    HANDLE f;
    Sleep(6000);
    v2 = readv();
    o += put(b + o, v1);
    b[o++] = ' ';
    o += put(b + o, v2);
    b[o++] = '\r';
    b[o++] = '\n';
    f = CreateFileA("D:\\TEMP\\REGSYNC.TXT", 0x40000000, 0, 0, 2, 0x80, 0);
    if (f != (HANDLE)-1) {
      WriteFile(f, b, (DWORD)o, &w, 0);
      CloseHandle(f);
    }
    ExitProcess(0);
  }
}
