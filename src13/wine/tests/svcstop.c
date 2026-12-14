/* svcstop.c - manda SERVICE_CONTROL_STOP a um servico do SCM do WINE (wsvc.c),
 * como o "sc stop" do Windows. Sem argumento para o ClickToRunSvc do Office
 * (que so grava o fim do log dele ao sair).
 *
 *   sh tests/build-pe.sh tests/svcstop.c SVCSTOP "kernel32:ExitProcess,GetCommandLineA,Sleep advapi32:OpenSCManagerW,OpenServiceW,ControlService,QueryServiceStatus,CloseServiceHandle"
 *
 * Saida (codigo): 0 parou, 1 sem SCM, 2 servico nao existe, 3 ControlService
 * falhou, 4 nao parou em 20 s.
 */
#define API __attribute__((ms_abi))
typedef unsigned int DWORD;
typedef unsigned short WCHAR;
typedef void* HANDLE;
typedef int BOOL;

API void ExitProcess(DWORD);
API const char* GetCommandLineA(void);
API void Sleep(DWORD);
typedef struct { DWORD type, state, accepted, exit, specific, checkpoint, hint; } STATUS;
API HANDLE OpenSCManagerW(const WCHAR*, const WCHAR*, DWORD);
API HANDLE OpenServiceW(HANDLE, const WCHAR*, DWORD);
API BOOL ControlService(HANDLE, DWORD, STATUS*);
API BOOL QueryServiceStatus(HANDLE, STATUS*);
API BOOL CloseServiceHandle(HANDLE);

API void start(void) {
  WCHAR name[128];
  const char* c = GetCommandLineA();
  const char* last = 0;
  HANDLE scm, sv;
  STATUS st;
  int i, n = 0;
  /* ultima palavra da linha de comando (a primeira e o EXE) */
  for (i = 0; c[i]; i++)
    if (c[i] != ' ' && (i == 0 || c[i - 1] == ' ')) last = c + i, n++;
  if (n < 2) last = "ClickToRunSvc";
  for (i = 0; last[i] && last[i] != ' ' && last[i] != '"' && i < 127; i++) name[i] = (WCHAR)(unsigned char)last[i];
  name[i] = 0;
  scm = OpenSCManagerW(0, 0, 0xF003F);
  if (!scm) ExitProcess(1);
  sv = OpenServiceW(scm, name, 0xF01FF);
  if (!sv) ExitProcess(2);
  if (!ControlService(sv, 1 /* STOP */, &st)) ExitProcess(3);
  for (i = 0; i < 200; i++) {
    if (QueryServiceStatus(sv, &st) && st.state == 1 /* STOPPED */) ExitProcess(0);
    Sleep(100);
  }
  CloseServiceHandle(sv);
  CloseServiceHandle(scm);
  ExitProcess(4);
}
