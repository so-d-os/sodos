/* chromepol.c - desliga o bloqueio de DLLs de terceiros do Chrome no registro
 * do WINE (D:\WINE\REGISTRO.DAT): politica ThirdPartyBlockingEnabled=0 e o
 * BLBeacon em BLOCKLIST_DISABLED.
 *
 * Por que: com o bloqueio ligado (o Chrome grava BLBeacon state=1 depois de
 * uma partida boa), o chrome_elf.dll tenta pendurar um hook na
 * NtMapViewOfSection da ntdll e procura a funcao lendo a tabela de exportacao
 * do modulo. As DLLs embutidas do WINE nao tem cabecalho PE: a busca volta
 * vazia, o NOTREACHED do ResolverThunk::ResolveTarget vira int3 e o Chrome
 * cai antes de abrir janela (14/12/2026).
 * Monta com: sh tests/build-pe.sh tests/chromepol.c CHROMEPOL \
 *   "kernel32:GetStdHandle,WriteFile,ExitProcess advapi32:RegCreateKeyExA,RegSetValueExA,RegCloseKey" */
typedef unsigned int DWORD;
typedef int BOOL;
typedef void* HANDLE;
typedef long LONG;
#ifdef __x86_64__
typedef unsigned long long uptr;
#define API __attribute__((ms_abi))
#else
typedef unsigned long uptr;
#define API __attribute__((stdcall))
#endif
API HANDLE GetStdHandle(DWORD);
API BOOL WriteFile(HANDLE, const void*, DWORD, DWORD*, void*);
API void ExitProcess(DWORD);
API LONG RegCreateKeyExA(HANDLE, const char*, DWORD, char*, DWORD, DWORD, void*, HANDLE*, DWORD*);
API LONG RegSetValueExA(HANDLE, const char*, DWORD, DWORD, const void*, DWORD);
API LONG RegCloseKey(HANDLE);

#define HKCU ((HANDLE)(uptr)0x80000001u)
#define HKLM ((HANDLE)(uptr)0x80000002u)

static HANDLE out;
static int falhas;
static void put(const char* s) {
  DWORD n = 0, k = 0;
  while (s[k]) k++;
  WriteFile(out, s, k, &n, 0);
}
static void dword(HANDLE root, const char* rname, const char* key, const char* name, DWORD v) {
  HANDLE h = 0;
  DWORD disp = 0;
  LONG r = RegCreateKeyExA(root, key, 0, 0, 0, 0xF003F /* KEY_ALL_ACCESS */, 0, &h, &disp);
  if (r == 0) r = RegSetValueExA(h, name, 0, 4 /* REG_DWORD */, &v, 4);
  if (h) RegCloseKey(h); /* o WINE grava no disco ao fechar */
  put(r == 0 ? "ok     " : "FALHOU ");
  put(rname);
  put("\\");
  put(key);
  put(" ");
  put(name);
  put(v ? "=1\r\n" : "=0\r\n");
  if (r) falhas++;
}

void start(void) {
  out = GetStdHandle((DWORD)-11);
  dword(HKLM, "HKLM", "Software\\Policies\\Google\\Chrome", "ThirdPartyBlockingEnabled", 0);
  dword(HKCU, "HKCU", "Software\\Policies\\Google\\Chrome", "ThirdPartyBlockingEnabled", 0);
  dword(HKCU, "HKCU", "Software\\Google\\Chrome\\BLBeacon", "state", 0);   /* BLOCKLIST_DISABLED */
  dword(HKCU, "HKCU", "Software\\Google\\Chrome\\BLBeacon", "failed_count", 0);
  ExitProcess((DWORD)falhas);
}
