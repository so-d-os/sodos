/* assoc.c - ASSOCT.EXE: o programa associado a uma extensao, como o Windows
 * informa (FindExecutable, AssocQueryString). No SODOS vem do LINKEXT.CFG
 * (wine/dll/proc.c).
 *   ASSOCT saida.txt arquivo-ou-extensao...   grava as respostas em saida.txt */
#include <windows.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <stdio.h>

int main(int argc, char** argv) {
  FILE* o;
  int i;
  if (argc < 3) return 2;
  o = fopen(argv[1], "w");
  if (!o) return 3;
  for (i = 2; i < argc; i++) {
    char exe[MAX_PATH] = "?", s[600];
    wchar_t wf[MAX_PATH], ws[600];
    DWORD n;
    HRESULT hr;
    INT_PTR r = (INT_PTR)FindExecutableA(argv[i], NULL, exe);
    fprintf(o, "%s\n  FindExecutableA: %d [%s]\n", argv[i], (int)r, exe);
    MultiByteToWideChar(CP_ACP, 0, argv[i], -1, wf, MAX_PATH);
    ws[0] = 0;
    r = (INT_PTR)FindExecutableW(wf, NULL, ws);
    fprintf(o, "  FindExecutableW: %d [%ls]\n", (int)r, ws);
    n = sizeof(s);
    s[0] = 0;
    hr = AssocQueryStringA(0, ASSOCSTR_COMMAND, argv[i], NULL, s, &n);
    fprintf(o, "  AssocQueryStringA COMMAND: %08lx n=%lu [%s]\n", (unsigned long)hr, (unsigned long)n, s);
    n = 0;
    hr = AssocQueryStringW(0, ASSOCSTR_EXECUTABLE, wf, NULL, NULL, &n);
    fprintf(o, "  AssocQueryStringW EXECUTABLE (tamanho): %08lx n=%lu\n", (unsigned long)hr, (unsigned long)n);
    n = 600;
    ws[0] = 0;
    hr = AssocQueryStringW(0, ASSOCSTR_EXECUTABLE, wf, NULL, ws, &n);
    fprintf(o, "  AssocQueryStringW EXECUTABLE: %08lx n=%lu [%ls]\n", (unsigned long)hr, (unsigned long)n, ws);
    n = 600;
    ws[0] = 0;
    hr = AssocQueryStringW(0, ASSOCSTR_FRIENDLYAPPNAME, wf, NULL, ws, &n);
    fprintf(o, "  AssocQueryStringW FRIENDLYAPPNAME: %08lx [%ls]\n", (unsigned long)hr, ws);
  }
  fclose(o);
  return 0;
}
