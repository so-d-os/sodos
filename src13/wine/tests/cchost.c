/* cchost.c - faz o papel do Claude Desktop ao abrir uma sessao local do
 * Claude Code: o claude.exe com stdin/stdout/stderr em pipes nomeados, como o
 * libuv do Node cria (servidor OVERLAPPED do lado do pai, cliente herdado pelo
 * filho), a mesma linha de comando do Desktop 19.9903 e o "initialize" do
 * protocolo stream-json. Mostra e grava em D:\TEMP\CCHOST.LOG tudo o que o
 * filho escreve, com o tempo de cada linha, e como ele termina.
 *
 *   CCHOST <claude.exe> [segundos] [cwd]      (padrao 90 s, cwd D:\)
 *   SET CCHOST=<claude.exe> [segundos] [cwd]  e abrir o CCHOST pelo WIN
 *
 * 13/12/2026: no PC o Desktop abriu o Claude Code 2.1.345 e o encerrou ~10 s
 * depois com codigo 1, sem log; a aba Code caiu numa sessao da nuvem. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static FILE* lg;
static DWORD t0;

static void out(const char* tag, const char* s, DWORD n) {
  char hdr[48];
  snprintf(hdr, sizeof(hdr), "[%6.2f %s] ", (GetTickCount() - t0) / 1000.0, tag);
  fputs(hdr, stdout);
  fwrite(s, 1, n, stdout);
  if (n == 0 || s[n - 1] != '\n') fputc('\n', stdout);
  if (lg) {
    fputs(hdr, lg);
    fwrite(s, 1, n, lg);
    if (n == 0 || s[n - 1] != '\n') fputc('\n', lg);
    fflush(lg);
  }
}

static void msg(const char* fmt, unsigned long a) {
  char b[300];
  int n = snprintf(b, sizeof(b), fmt, a);
  out("host", b, (DWORD)n);
}

/* Par como o uv__create_stdio_pipe_pair: o servidor fica no pai (OVERLAPPED,
 * primeira instancia), o cliente vai herdado para o filho. readable: o filho
 * le (stdin). */
static int pair(int idx, int readable, HANDLE* srv, HANDLE* cli) {
  WCHAR name[96];
  SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
  DWORD sacc = readable ? PIPE_ACCESS_OUTBOUND : PIPE_ACCESS_INBOUND;
  DWORD cacc = readable ? (GENERIC_READ | FILE_WRITE_ATTRIBUTES) : (GENERIC_WRITE | FILE_READ_ATTRIBUTES);
  OVERLAPPED ov;
  swprintf(name, 96, L"\\\\.\\pipe\\uv\\cchost-%lu-%d", GetCurrentProcessId(), idx);
  *srv = CreateNamedPipeW(name, sacc | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                          PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, 65536, 65536, 0, NULL);
  if (*srv == INVALID_HANDLE_VALUE) {
    msg("CreateNamedPipeW falhou: %lu", GetLastError());
    return 0;
  }
  *cli = CreateFileW(name, cacc, 0, &sa, OPEN_EXISTING, 0, NULL);
  if (*cli == INVALID_HANDLE_VALUE) {
    msg("CreateFileW do cliente falhou: %lu", GetLastError());
    return 0;
  }
  memset(&ov, 0, sizeof(ov));
  ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
  if (!ConnectNamedPipe(*srv, &ov) && GetLastError() != ERROR_PIPE_CONNECTED) {
    DWORD e = GetLastError(), x;
    if (e != ERROR_IO_PENDING || !GetOverlappedResult(*srv, &ov, &x, TRUE)) {
      msg("ConnectNamedPipe falhou: %lu", e);
      return 0;
    }
  }
  CloseHandle(ov.hEvent);
  return 1;
}

struct rd {
  HANDLE h;
  OVERLAPPED ov;
  char buf[8192];
  int len;      /* bytes guardados sem \n */
  int open;
  const char* tag;
};

static void rd_start(struct rd* r) {
  DWORD n;
  if (!r->open) return;
  ResetEvent(r->ov.hEvent);
  if (!ReadFile(r->h, r->buf + r->len, (DWORD)(sizeof(r->buf) - 1 - r->len), &n, &r->ov)) {
    DWORD e = GetLastError();
    if (e == ERROR_IO_PENDING) return;
    msg(e == ERROR_BROKEN_PIPE ? "pipe fechado pelo filho (%lu):" : "ReadFile falhou (%lu):", e);
    out("host", r->tag, (DWORD)strlen(r->tag));
    r->open = 0;
    return;
  }
  SetEvent(r->ov.hEvent); /* terminou na hora: o laco pega pelo GetOverlappedResult */
}

static void rd_done(struct rd* r) {
  DWORD n = 0;
  int s = 0, i;
  if (!GetOverlappedResult(r->h, &r->ov, &n, FALSE)) {
    DWORD e = GetLastError();
    if (e == ERROR_IO_INCOMPLETE) return;
    msg(e == ERROR_BROKEN_PIPE ? "pipe fechado (%lu)" : "leitura falhou (%lu)", e);
    out("host", r->tag, (DWORD)strlen(r->tag));
    r->open = 0;
    if (r->len) out(r->tag, r->buf, (DWORD)r->len);
    r->len = 0;
    return;
  }
  r->len += (int)n;
  for (i = 0; i < r->len; i++)
    if (r->buf[i] == '\n') {
      out(r->tag, r->buf + s, (DWORD)(i + 1 - s));
      s = i + 1;
    }
  if (s == 0 && r->len >= (int)sizeof(r->buf) - 1) { /* linha enorme: corta */
    out(r->tag, r->buf, (DWORD)r->len);
    s = r->len;
  }
  memmove(r->buf, r->buf + s, (size_t)(r->len - s));
  r->len -= s;
  rd_start(r);
}

int main(int argc, char** argv) {
  static const char init[] =
      "{\"type\":\"control_request\",\"request_id\":\"cchost-1\",\"request\":{\"subtype\":\"initialize\",\"hooks\":null}}\n";
  HANDLE in_s, in_c, out_s, out_c, err_s, err_c;
  STARTUPINFOA si;
  PROCESS_INFORMATION pi;
  struct rd ro, re;
  char line[2048];
  static char ev[600];
  static char* eargv[5];
  const char* cwd;
  DWORD secs, code = 0, n;
  OVERLAPPED wov;
  int fim = 0;
  setvbuf(stdout, NULL, _IONBF, 0);
  /* Sem argumentos: le "<claude.exe> [segundos] [cwd]" do SET CCHOST. O
   * /win/launch nao passa argumentos, e so pelo WIN (tarefa propria) o laco
   * dele fica livre para abrir o filho; num Command ele para ate o pai sair. */
  if (argc < 2 && GetEnvironmentVariableA("CCHOST", ev, sizeof(ev)) > 0) {
    char* p = ev;
    argc = 1;
    eargv[0] = argv[0];
    while (*p && argc < 4) {
      while (*p == ' ') *p++ = 0;
      if (!*p) break;
      eargv[argc++] = p;
      while (*p && *p != ' ') p++;
    }
    argv = eargv;
  }
  cwd = argc > 3 ? argv[3] : "D:\\";
  secs = argc > 2 ? (DWORD)atoi(argv[2]) : 90;
  if (argc < 2) {
    printf("uso: CCHOST <claude.exe> [segundos] [cwd]  (ou SET CCHOST=...)\n");
    return 2;
  }
  CreateDirectoryA("D:\\TEMP", NULL);
  lg = fopen("D:\\TEMP\\CCHOST.LOG", "wb");
  t0 = GetTickCount();
  if (!pair(0, 1, &in_s, &in_c) || !pair(1, 0, &out_s, &out_c) || !pair(2, 0, &err_s, &err_c)) return 1;
  snprintf(line, sizeof(line),
           "\"%s\" --output-format stream-json --verbose --input-format stream-json "
           "--permission-prompt-tool=stdio --disallowedTools=mcp__* --setting-sources=user "
           "--strict-mcp-config --permission-mode=default --await-initialize --await-initialize "
           "--settings \"{\\\"disableAllHooks\\\":true}\"",
           argv[1]);
  out("host", line, (DWORD)strlen(line));
  SetEnvironmentVariableA("CLAUDE_CODE_ENTRYPOINT", "claude-desktop");
  memset(&si, 0, sizeof(si));
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdInput = in_c;
  si.hStdOutput = out_c;
  si.hStdError = err_c;
  if (!CreateProcessA(NULL, line, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, cwd, &si, &pi)) {
    msg("CreateProcessA falhou: %lu", GetLastError());
    return 1;
  }
  CloseHandle(in_c);
  CloseHandle(out_c);
  CloseHandle(err_c);
  msg("filho no ar, pid %lu", pi.dwProcessId);

  memset(&wov, 0, sizeof(wov));
  wov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
  if (!WriteFile(in_s, init, (DWORD)strlen(init), &n, &wov)) {
    DWORD e = GetLastError();
    if (e != ERROR_IO_PENDING || !GetOverlappedResult(in_s, &wov, &n, TRUE)) msg("WriteFile do initialize falhou: %lu", e);
  }
  msg("initialize enviado (%lu bytes)", n);

  memset(&ro, 0, sizeof(ro));
  memset(&re, 0, sizeof(re));
  ro.h = out_s;
  re.h = err_s;
  ro.tag = "out";
  re.tag = "err";
  ro.open = re.open = 1;
  ro.ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
  re.ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
  rd_start(&ro);
  rd_start(&re);
  while (GetTickCount() - t0 < secs * 1000u) {
    HANDLE w[3];
    DWORD k = 0, r;
    if (ro.open) w[k++] = ro.ov.hEvent;
    if (re.open) w[k++] = re.ov.hEvent;
    if (!fim) w[k++] = pi.hProcess;
    if (!k) break;
    r = WaitForMultipleObjects(k, w, FALSE, 1000);
    if (r == WAIT_TIMEOUT) continue;
    if (r >= WAIT_OBJECT_0 + k) {
      msg("WaitForMultipleObjects: %lu", GetLastError());
      break;
    }
    if (w[r - WAIT_OBJECT_0] == pi.hProcess) {
      GetExitCodeProcess(pi.hProcess, &code);
      msg("filho saiu sozinho, codigo %lu", code);
      fim = 1;
      continue;
    }
    if (ro.open && w[r - WAIT_OBJECT_0] == ro.ov.hEvent) rd_done(&ro);
    if (re.open && w[r - WAIT_OBJECT_0] == re.ov.hEvent) rd_done(&re);
  }
  if (!fim) {
    msg("tempo esgotado (%lu s); o filho continua no ar: TerminateProcess", secs);
    TerminateProcess(pi.hProcess, 1);
  }
  if (lg) fclose(lg);
  return 0;
}
