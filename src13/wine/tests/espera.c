/* espera.c - EXE do Windows que so espera N segundos (padrao 40) e sai.
 * Serve para ligar o WINEDEBUG num instante: o wine_debug e global na copia
 * do WINE.DLL e cada processo que sobe o le do ambiente, entao um BAT com
 * SET WINEDEBUG=2 + ESPERA64.EXE liga o log de espera longa tambem nos EXEs
 * que ja estavam rodando (o BASH.EXE nao serve: sobe pela caixa do WSL, sem
 * passar pelo main.c). Depois, SET WINEDEBUG=0 + ESPERA64 1 desliga.
 *
 *   sh tests/build-pe.sh tests/espera.c ESPERA "kernel32:ExitProcess,GetCommandLineA,Sleep"
 */
#define API __attribute__((ms_abi))
typedef unsigned int DWORD;

API void ExitProcess(DWORD);
API const char* GetCommandLineA(void);
API void Sleep(DWORD);

API void start(void) {
  const char* c = GetCommandLineA();
  const char* last = 0;
  DWORD s = 0;
  int q = 0;
  /* o numero depois do nome do programa (que pode vir entre aspas) */
  for (; c && *c; c++) {
    if (*c == '"') q = !q;
    else if (*c == ' ' && !q) last = c + 1;
  }
  if (last)
    for (; *last >= '0' && *last <= '9'; last++) s = s * 10 + (DWORD)(*last - '0');
  Sleep((s ? s : 40) * 1000u);
  ExitProcess(0);
}
