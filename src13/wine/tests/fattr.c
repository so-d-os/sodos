/* fattr.c - GetFileAttributesExW e SHGetKnownFolderPath(ProgramFiles*) num
 * programa do Windows de verdade (tests/build-pe.sh).
 * Uso: FATTR caminho...   mostra atributos ou o erro de cada caminho */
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
API void ExitProcess(DWORD);
API DWORD GetLastError(void);
API void SetLastError(DWORD);
API const WCHAR* GetCommandLineW(void);
API BOOL GetFileAttributesExW(const WCHAR*, int, void*);
API long SHGetKnownFolderPath(const void*, DWORD, HANDLE, WCHAR**);

static HANDLE out;
static void wr(const char* s) {
  DWORD w, n = 0;
  while (s[n]) n++;
  WriteFile(out, s, n, &w, 0);
}
static void wrn(unsigned long long v, int hex) {
  char b[24];
  int k = 23;
  b[k] = 0;
  do {
    int d = (int)(v % (hex ? 16 : 10));
    b[--k] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
    v /= hex ? 16 : 10;
  } while (v);
  wr(b + k);
}
static void wrw(const WCHAR* s, int n) {
  char b[600];
  int i;
  for (i = 0; i < 599 && (n < 0 ? s[i] : i < n); i++) b[i] = s[i] < 128 ? (char)s[i] : '?';
  b[i] = 0;
  wr(b);
}
static void folder(const char* name, const unsigned char* guid) {
  WCHAR* p = 0;
  long hr = SHGetKnownFolderPath(guid, 0, 0, &p);
  wr(name);
  wr(": ");
  if (hr == 0 && p) wrw(p, -1);
  else {
    wr("falhou 0x");
    wrn((unsigned long)hr, 1);
  }
  wr("\r\n");
}

API void start(void) {
  /* FOLDERID_ProgramFiles {905e63b6-c1bf-494e-b29c-65b732d3d21a},
   * ProgramFilesX86 {7C5A40EF-A0FB-4BFC-874A-C0F2E0B9FA8E},
   * ProgramFilesCommon {F7F1ED05-9F6D-47A2-AAAE-29D317C6F066} */
  static const unsigned char pf[16] = {0xb6, 0x63, 0x5e, 0x90, 0xbf, 0xc1, 0x4e, 0x49,
                                       0xb2, 0x9c, 0x65, 0xb7, 0x32, 0xd3, 0xd2, 0x1a};
  static const unsigned char pf86[16] = {0xef, 0x40, 0x5a, 0x7c, 0xfb, 0xa0, 0xfc, 0x4b,
                                         0x87, 0x4a, 0xc0, 0xf2, 0xe0, 0xb9, 0xfa, 0x8e};
  static const unsigned char pfc[16] = {0x05, 0xed, 0xf1, 0xf7, 0x6d, 0x9f, 0xa2, 0x47,
                                        0xaa, 0xae, 0x29, 0xd3, 0x17, 0xc6, 0xf0, 0x66};
  const WCHAR* cl = GetCommandLineW();
  WCHAR arg[600];
  unsigned char data[64];
  out = GetStdHandle((DWORD)-11);
  folder("ProgramFiles", pf);
  folder("ProgramFilesX86", pf86);
  folder("ProgramFilesCommon", pfc);
  /* pula o nome do programa */
  if (*cl == '"') {
    cl++;
    while (*cl && *cl != '"') cl++;
    if (*cl) cl++;
  } else {
    while (*cl && *cl != ' ') cl++;
  }
  for (;;) {
    int k = 0;
    while (*cl == ' ') cl++;
    if (!*cl) break;
    if (*cl == '"') {
      cl++;
      while (*cl && *cl != '"' && k < 599) arg[k++] = *cl++;
      if (*cl) cl++;
    } else {
      while (*cl && *cl != ' ' && k < 599) arg[k++] = *cl++;
    }
    arg[k] = 0;
    SetLastError(0);
    wrw(arg, -1);
    if (GetFileAttributesExW(arg, 0, data)) {
      wr(" -> EXISTE, atributos 0x");
      wrn(*(DWORD*)data, 1);
    } else {
      wr(" -> nao, erro ");
      wrn(GetLastError(), 0);
    }
    wr("\r\n");
  }
  ExitProcess(0);
}
