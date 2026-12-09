/* rpcsvc.c - teste dos servicos (wsvc.c) e do RPC local (wrpc.c) do WINE x64.
 *
 * O mesmo EXE faz os dois papeis: sem argumentos cadastra o servico
 * SodosTeste (este EXE com /service), inicia, faz chamadas RPC a ele, manda
 * parar e apaga. Tudo o que acontece vai para D:\TEMP\RPCT.LOG, porque o
 * processo do servico nao tem console.
 *
 *   sh tests/build-pe.sh tests/rpcsvc.c RPCSVC "kernel32:... advapi32:... rpcrt4:..."
 */
#define API __attribute__((ms_abi))
typedef unsigned int DWORD;
typedef unsigned short WCHAR;
typedef void* HANDLE;
typedef int BOOL;
typedef unsigned long long u64;
typedef unsigned char u8;

API HANDLE CreateFileA(const char*, DWORD, DWORD, void*, DWORD, DWORD, HANDLE);
API BOOL WriteFile(HANDLE, const void*, DWORD, DWORD*, void*);
API DWORD SetFilePointer(HANDLE, int, int*, DWORD);
API BOOL CloseHandle(HANDLE);
API BOOL DeleteFileA(const char*);
API void ExitProcess(DWORD);
API void Sleep(DWORD);
API DWORD GetLastError(void);
API DWORD GetTickCount(void);
API DWORD GetCurrentProcessId(void);
API const char* GetCommandLineA(void);
API DWORD GetModuleFileNameW(HANDLE, WCHAR*, DWORD);
API HANDLE CreateThread(void*, u64, void*, void*, DWORD, DWORD*);
API DWORD WaitForSingleObject(HANDLE, DWORD);

typedef struct { DWORD type, state, accepted, exit, specific, checkpoint, hint; } STATUS;
API HANDLE OpenSCManagerW(const WCHAR*, const WCHAR*, DWORD);
API HANDLE OpenServiceW(HANDLE, const WCHAR*, DWORD);
API HANDLE CreateServiceW(HANDLE, const WCHAR*, const WCHAR*, DWORD, DWORD, DWORD, DWORD, const WCHAR*, const WCHAR*,
                          DWORD*, const WCHAR*, const WCHAR*, const WCHAR*);
API BOOL StartServiceW(HANDLE, DWORD, const WCHAR**);
API BOOL QueryServiceStatus(HANDLE, STATUS*);
API BOOL QueryServiceConfigW(HANDLE, void*, DWORD, DWORD*);
API BOOL ControlService(HANDLE, DWORD, STATUS*);
API BOOL DeleteService(HANDLE);
API BOOL CloseServiceHandle(HANDLE);
API BOOL StartServiceCtrlDispatcherW(const void*);
API HANDLE RegisterServiceCtrlHandlerExW(const WCHAR*, void*, void*);
API BOOL SetServiceStatus(HANDLE, STATUS*);

API int RpcServerUseProtseqEpW(const WCHAR*, DWORD, const WCHAR*, void*);
API int RpcServerRegisterIf2(void*, void*, void*, DWORD, DWORD, DWORD, void*);
API int RpcServerListen(DWORD, DWORD, DWORD);
API int RpcMgmtStopServerListening(void*);
API int RpcStringBindingComposeW(const WCHAR*, const WCHAR*, const WCHAR*, const WCHAR*, const WCHAR*, WCHAR**);
API int RpcBindingFromStringBindingW(const WCHAR*, void**);
API int RpcStringFreeW(WCHAR**);
API int RpcBindingFree(void**);
API int RpcMgmtIsServerListening(void*);
API u64 NdrClientCall2(const void*, const void*, ...);

/* ---------- log ---------- */
static const char* who = "cliente";
static int failures;
static void put(const char* s) {
  HANDLE f = CreateFileA("D:\\TEMP\\RPCT.LOG", 0x40000000, 3, 0, 4, 0x80, 0);
  DWORD n = 0, w;
  while (s[n]) n++;
  SetFilePointer(f, 0, 0, 2);
  WriteFile(f, s, n, &w, 0);
  CloseHandle(f);
}
static void say(const char* what, u64 v) {
  char t[200];
  int o = 0, k = 0;
  char d[24];
  const char* p;
  for (p = who; *p; p++) t[o++] = *p;
  t[o++] = ':';
  t[o++] = ' ';
  for (p = what; *p; p++) t[o++] = *p;
  t[o++] = ' ';
  do d[k++] = (char)('0' + v % 10);
  while (v /= 10);
  while (k) t[o++] = d[--k];
  t[o++] = '\r';
  t[o++] = '\n';
  t[o] = 0;
  put(t);
}
static void check(const char* what, int ok, u64 v) {
  say(ok ? "ok" : "FALHOU", GetTickCount() % 100000);
  say(what, v);
  if (!ok) failures++;
}

/* ---------- a interface (o que o MIDL geraria) ---------- */
static API u64 srv_text(void* h, const WCHAR* in, int* len, WCHAR* out) {
  int i = 0;
  (void)h;
  for (; in[i]; i++) out[i] = in[i] >= 'a' && in[i] <= 'z' ? (WCHAR)(in[i] - 32) : in[i];
  out[i] = 0;
  *len = i;
  return GetCurrentProcessId();
}
/* oito argumentos: os que vao na pilha; dorme para as chamadas se cruzarem */
static API u64 srv_sum(void* h, u64 a, u64 b, u64 c, u64 d, u64 e, u64 f, u64 g) {
  (void)h;
  Sleep(300);
  return a + b * 10 + c * 100 + d * 1000 + e * 10000 + f * 100000 + g * 1000000;
}
static u64 cli_if[12], srv_if[12], disp[2], info[8], desc_c[20], desc_s[20];
static void* routines[2];
/* Oicf: handle explicito, numero e tamanho da pilha */
static const u8 fmt0[] = {0, 0x48, 0, 0, 0, 0, 0, 0, 40, 0, 0x32, 0, 0, 0};
static const u8 fmt1[] = {0, 0x48, 0, 0, 0, 0, 1, 0, 72, 0, 0x32, 0, 0, 0};
static void make_if(u64* f) {
  u8* p = (u8*)f;
  int i;
  *(DWORD*)p = 0x60;
  for (i = 0; i < 16; i++) p[4 + i] = (u8)(0xA0 + i);
  p[20] = 1;
}
static void setup(void) {
  make_if(cli_if);
  make_if(srv_if);
  routines[0] = (void*)srv_text;
  routines[1] = (void*)srv_sum;
  disp[0] = 2;
  srv_if[6] = (u64)disp;  /* +0x30 DispatchTable */
  srv_if[10] = (u64)info; /* +0x50 InterpreterInfo */
  info[0] = (u64)desc_s;
  info[1] = (u64)routines;
  desc_c[0] = (u64)cli_if;
  desc_s[0] = (u64)srv_if;
}

/* ---------- servico ---------- */
static HANDLE hst;
static volatile int stopping;
static void state(DWORD st, DWORD acc) {
  STATUS s = {0x10, 0, 0, 0, 0, 0, 0};
  s.state = st;
  s.accepted = acc;
  SetServiceStatus(hst, &s);
}
static API DWORD handler(DWORD ctl, DWORD type, void* data, void* ctx) {
  (void)type; (void)data;
  say("pedido de controle", ctl);
  say("contexto", (u64)ctx);
  if (ctl == 1) {
    state(3, 0);
    stopping = 1;
  }
  return 0;
}
static API void svc_main(DWORD argc, WCHAR** argv) {
  int r;
  (void)argv;
  say("ServiceMain, argc", argc);
  hst = RegisterServiceCtrlHandlerExW(L"SodosTeste", (void*)handler, (void*)77);
  state(2, 0);
  r = RpcServerUseProtseqEpW(L"ncalrpc", 10, L"SodosTesteRpc", 0);
  say("UseProtseqEp", (u64)r);
  say("RegisterIf2", (u64)RpcServerRegisterIf2(srv_if, 0, 0, 0, 1234, 0xFFFFFFFF, 0));
  say("Listen", (u64)RpcServerListen(1, 1234, 1));
  state(4, 1);
  while (!stopping) Sleep(50);
  RpcMgmtStopServerListening(0);
  state(1, 0);
}

/* ---------- cliente ---------- */
static void* bind;
static API DWORD parallel(void* arg) {
  u64 r = NdrClientCall2(desc_c, fmt1, bind, (u64)1, (u64)2, (u64)3, (u64)4, (u64)5, (u64)6, (u64)(u64)arg);
  return r == 654321 + (u64)arg * 1000000;
}
static void client(void) {
  WCHAR path[300], cmd[320], out[64], *sb = 0;
  HANDLE scm, sv, th[4];
  STATUS st;
  u8 cfg[600];
  DWORD need = 0, t0;
  int i = 0, len = 0;
  u64 r;
  DeleteFileA("D:\\TEMP\\RPCT.LOG");
  scm = OpenSCManagerW(0, 0, 0xF003F);
  check("OpenSCManager", scm != 0, (u64)scm);
  sv = OpenServiceW(scm, L"SodosTeste", 0xF01FF);
  if (sv) DeleteService(sv);
  sv = OpenServiceW(scm, L"SodosTeste", 0xF01FF);
  check("servico inexistente da 1060", !sv && GetLastError() == 1060, GetLastError());
  GetModuleFileNameW(0, path, 300);
  cmd[i++] = '"';
  for (len = 0; path[len]; len++) cmd[i++] = path[len];
  for (len = 0; L"\" /service"[len]; len++) cmd[i++] = L"\" /service"[len];
  cmd[i] = 0;
  sv = CreateServiceW(scm, L"SodosTeste", L"Servico de teste", 0xF01FF, 0x10, 3, 1, cmd, 0, 0, 0, 0, 0);
  check("CreateService", sv != 0, GetLastError());
  check("QueryServiceConfig", QueryServiceConfigW(sv, cfg, 600, &need) && *(WCHAR**)(cfg + 16) && (*(WCHAR**)(cfg + 16))[0] == '"', need);
  check("QueryServiceStatus parado", QueryServiceStatus(sv, &st) && st.state == 1, st.state);

  RpcStringBindingComposeW(0, L"ncalrpc", 0, L"SodosTesteRpc", 0, &sb);
  check("RpcBindingFromStringBinding", !RpcBindingFromStringBindingW(sb, &bind), (u64)bind);
  RpcStringFreeW(&sb);
  i = RpcMgmtIsServerListening(bind);
  check("sem servidor da 1722", i == 1722, (u64)i);

  check("StartService", StartServiceW(sv, 0, 0), GetLastError());
  for (t0 = GetTickCount(); GetTickCount() - t0 < 30000;) {
    QueryServiceStatus(sv, &st);
    if (st.state == 4 || st.state == 1) break;
    Sleep(100);
  }
  check("servico rodando", st.state == 4, st.state);
  i = RpcMgmtIsServerListening(bind);
  check("servidor ouvindo", i == 0, (u64)i);
  if (i == 0) {
    r = NdrClientCall2(desc_c, fmt0, bind, L"ola rpc", &len, out);
    check("chamada com texto (pid do servico)", len == 7 && out[0] == 'O' && out[6] == 'C' && r && r != GetCurrentProcessId(), r);
    t0 = GetTickCount();
    for (i = 0; i < 4; i++) th[i] = CreateThread(0, 0, (void*)parallel, (void*)(u64)(i + 1), 0, 0);
    for (i = 0; i < 4; i++) WaitForSingleObject(th[i], 10000);
    t0 = GetTickCount() - t0;
    check("4 chamadas de 300 ms ao mesmo tempo (ms)", t0 < 1100, t0);
    check("8 argumentos", parallel((void*)3), 3);
    t0 = GetTickCount();
    for (i = 0; i < 200; i++) NdrClientCall2(desc_c, fmt0, bind, L"x", &len, out);
    say("200 chamadas, ms", GetTickCount() - t0);
  }
  check("ControlService parar", ControlService(sv, 1, &st), st.state);
  for (t0 = GetTickCount(); GetTickCount() - t0 < 10000;) {
    QueryServiceStatus(sv, &st);
    if (st.state == 1) break;
    Sleep(100);
  }
  check("servico parado", st.state == 1, st.state);
  check("DeleteService", DeleteService(sv), 0);
  CloseServiceHandle(sv);
  CloseServiceHandle(scm);
  RpcBindingFree(&bind);
  say("FIM, falhas:", (u64)failures);
}
API void start(void) {
  const char* c = GetCommandLineA();
  int svc = 0;
  __asm__ volatile("andq $-16, %rsp");
  for (; *c; c++)
    if (c[0] == '/' && c[1] == 's' && c[2] == 'e') svc = 1;
  setup();
  if (svc) {
    static struct {
      const WCHAR* name;
      void* fn;
    } tab[2];
    who = "servico";
    tab[0].name = L"SodosTeste";
    tab[0].fn = (void*)svc_main;
    say("processo aberto, pid", GetCurrentProcessId());
    if (!StartServiceCtrlDispatcherW(tab)) say("dispatcher falhou", GetLastError());
    say("despachante voltou", 0);
  } else client();
  ExitProcess((DWORD)failures);
}
