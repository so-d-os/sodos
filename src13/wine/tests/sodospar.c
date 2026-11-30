/* sodospar.c - Programas do SODOS em paralelo pelo CreateProcess
 * (wine/dll/proc.c, wsodos_job; kernel/kexports.c, captura por tarefa).
 *
 * Antes um programa do SODOS (o GIT.EXE como D:\WINE\BIN\git.exe) rodava
 * aninhado na tarefa principal do processo pai, e todo outro CreateProcess
 * esperava ele acabar (60 s e ERROR_NOT_SUPPORTED). Agora cada um roda num
 * processo carregador aberto pelo WIN.
 *
 *   SODOSPAR.EXE [D:\DORME.EXE]
 *
 * 1. "DORME 4000 lento 0" fica rodando;
 * 2. "DORME 0 rapido 3" tem de voltar antes dele (< 3 s), com codigo 3;
 * 3. quatro "DORME 1500 pN" juntos: cada pipe so com as linhas do seu, e o
 *    tempo total perto de 1,5 s (nao 4 x 1,5 s);
 * 4. o primeiro termina com as 50 linhas "lento N" e codigo 0;
 * 5. lpCurrentDirectory D:\TEMP chega ao programa ("pasta D:\TEMP").
 * Resultado tambem em D:\SODOSPAR.TXT.
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>

static HANDLE logf = INVALID_HANDLE_VALUE;
static void outs(const char* s) {
  DWORD w;
  fputs(s, stdout);
  if (logf != INVALID_HANDLE_VALUE) WriteFile(logf, s, (DWORD)strlen(s), &w, NULL);
}

struct kid {
  HANDLE proc, rd;
  char buf[8192];
  DWORD n;
};

static int start(struct kid* k, const wchar_t* exe, const wchar_t* args, const wchar_t* dir) {
  SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
  STARTUPINFOW si;
  PROCESS_INFORMATION pi;
  HANDLE wr;
  static wchar_t line[1024];
  memset(k, 0, sizeof(*k));
  if (!CreatePipe(&k->rd, &wr, &sa, 0)) return 0;
  SetHandleInformation(k->rd, HANDLE_FLAG_INHERIT, 0);
  memset(&si, 0, sizeof(si));
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdOutput = wr;
  si.hStdError = wr;
  swprintf(line, 1024, L"\"%ls\" %ls", exe, args);
  if (!CreateProcessW(exe, line, NULL, NULL, TRUE, 0, NULL, dir, &si, &pi)) {
    CloseHandle(wr);
    return 0;
  }
  CloseHandle(wr);
  CloseHandle(pi.hThread);
  k->proc = pi.hProcess;
  return 1;
}

static DWORD finish(struct kid* k) {
  DWORD n, code = 999;
  while (k->n < sizeof(k->buf) - 1 &&
         ReadFile(k->rd, k->buf + k->n, (DWORD)(sizeof(k->buf) - 1 - k->n), &n, NULL) && n > 0)
    k->n += n;
  k->buf[k->n] = 0;
  WaitForSingleObject(k->proc, 120000);
  GetExitCodeProcess(k->proc, &code);
  CloseHandle(k->rd);
  CloseHandle(k->proc);
  return code;
}

/* as 50 linhas "nome N" e nenhuma linha de outro programa */
static int clean(const char* buf, const char* name, const char* others[], int nothers) {
  char want[64];
  int i;
  for (i = 0; i < 50; i++) {
    snprintf(want, sizeof want, "%s %d\n", name, i);
    if (!strstr(buf, want)) return 0;
  }
  for (i = 0; i < nothers; i++) {
    snprintf(want, sizeof want, "%s ", others[i]);
    if (strcmp(others[i], name) && strstr(buf, want)) return 0;
  }
  return 1;
}

int main(int argc, char** argv) {
  wchar_t exe[MAX_PATH] = L"D:\\DORME.EXE";
  static struct kid lento, rapido, par[4];
  static const char* nomes[6] = {"lento", "rapido", "p0", "p1", "p2", "p3"};
  char m[9000];
  DWORD c, t0, t;
  int ok = 1, i;
  setvbuf(stdout, NULL, _IONBF, 0);
  if (argc > 1) MultiByteToWideChar(CP_ACP, 0, argv[1], -1, exe, MAX_PATH);
  logf = CreateFileW(L"D:\\SODOSPAR.TXT", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
  t0 = GetTickCount();
  if (!start(&lento, exe, L"4000 lento 0", L"D:\\TEMP")) {
    snprintf(m, sizeof m, "CreateProcess (lento) falhou, erro %lu\n", GetLastError());
    outs(m);
    return 1;
  }
  if (!start(&rapido, exe, L"0 rapido 3", NULL)) {
    snprintf(m, sizeof m, "CreateProcess (rapido) falhou, erro %lu\n", GetLastError());
    outs(m);
    return 1;
  }
  c = finish(&rapido);
  t = GetTickCount() - t0;
  snprintf(m, sizeof m, "rapido: codigo %lu em %lu ms, %lu bytes\n", c, t, rapido.n);
  outs(m);
  if (c != 3 || !clean(rapido.buf, "rapido", nomes, 6) || t > 3000) {
    outs("  rapido FALHOU (codigo, linhas ou tempo)\n");
    ok = 0;
  }

  t = GetTickCount();
  for (i = 0; i < 4; i++) {
    wchar_t a[32];
    swprintf(a, 32, L"1500 p%d", i);
    if (!start(&par[i], exe, a, NULL)) {
      snprintf(m, sizeof m, "CreateProcess (p%d) falhou, erro %lu\n", i, GetLastError());
      outs(m);
      return 1;
    }
  }
  for (i = 0; i < 4; i++) {
    char nm[8];
    snprintf(nm, sizeof nm, "p%d", i);
    c = finish(&par[i]);
    if (c != 0 || !clean(par[i].buf, nm, nomes, 6)) {
      snprintf(m, sizeof m, "  %s FALHOU: codigo %lu, saida:\n%s\n", nm, c, par[i].buf);
      outs(m);
      ok = 0;
    }
  }
  t = GetTickCount() - t;
  snprintf(m, sizeof m, "4 em paralelo de 1500 ms: %lu ms no total\n", t);
  outs(m);
  if (t > 4500) {
    outs("  paralelo FALHOU: parece que rodaram um depois do outro\n");
    ok = 0;
  }

  /* 6. o git do SODOS (D:\WINE\BIN\git.exe), como o Claude Desktop chama:
   *    "-c chave=valor" antes do comando e lpCurrentDirectory */
  {
    static struct kid g;
    t = GetTickCount();
    if (!start(&g, L"D:\\WINE\\BIN\\git.exe", L"-c core.quotepath=false -c color.ui=false rev-parse --show-toplevel",
               L"D:\\SOURCE\\SODOS")) {
      snprintf(m, sizeof m, "CreateProcess (git) falhou, erro %lu\n", GetLastError());
      outs(m);
      ok = 0;
    } else {
      c = finish(&g);
      t = GetTickCount() - t;
      snprintf(m, sizeof m, "git rev-parse: codigo %lu em %lu ms, saida: %s", c, t, g.buf);
      outs(m);
      if (c != 0 || (!strstr(g.buf, "SODOS") && !strstr(g.buf, "sodos"))) {
        outs("  git FALHOU\n");
        ok = 0;
      }
    }
  }

  c = finish(&lento);
  t = GetTickCount() - t0;
  snprintf(m, sizeof m, "lento: codigo %lu em %lu ms, %lu bytes\n", c, t, lento.n);
  outs(m);
  if (c != 0 || !clean(lento.buf, "lento", nomes, 6)) {
    outs("  lento FALHOU (codigo ou linhas)\n");
    ok = 0;
  }
  if (!strstr(lento.buf, "pasta D:\\TEMP")) {
    snprintf(m, sizeof m, "  pasta FALHOU: %s\n", strstr(lento.buf, "pasta") ? strstr(lento.buf, "pasta") : "(sem linha)");
    outs(m);
    ok = 0;
  }
  outs(ok ? "SODOSPAR OK\n" : "SODOSPAR FALHOU\n");
  CloseHandle(logf);
  return ok ? 0 : 1;
}
