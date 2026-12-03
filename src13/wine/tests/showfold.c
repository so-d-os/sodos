/* showfold.c - SHOWFOLD.EXE: "abrir pasta" e "mostrar na pasta" do Windows,
 * que no SODOS vao para o D:\EXPLORER.EXE (wine/dll/proc.c e picker.c).
 *   SHOWFOLD pasta  D:\USER       ShellExecute "open" de uma pasta
 *   SHOWFOLD doc    D:\X.TXT      ShellExecute de um documento (LINKEXT)
 *   SHOWFOLD select D:\X\Y.TXT    o "Mostrar na pasta" do Chrome/Electron:
 *                                 IShellFolder::ParseDisplayName +
 *                                 SHOpenFolderAndSelectItems
 *   SHOWFOLD cmd    D:\X\Y.TXT    CreateProcess explorer.exe /select,"..."
 *   SHOWFOLD ilpath D:\X\Y.TXT    ILCreateFromPath + SHOpenFolderAndSelectItems */
#include <windows.h>
#include <shlobj.h>
#include <stdio.h>

static int sel_chrome(const wchar_t* file) {
  IShellFolder* desk = NULL;
  PIDLIST_RELATIVE dir = NULL, item = NULL;
  wchar_t d[MAX_PATH];
  wchar_t* s;
  HRESULT hr = SHGetDesktopFolder(&desk);
  printf("SHGetDesktopFolder: %08lx\n", (unsigned long)hr);
  if (FAILED(hr)) return 1;
  lstrcpyW(d, file);
  s = wcsrchr(d, L'\\');
  if (s) s[1] = 0;
  hr = desk->lpVtbl->ParseDisplayName(desk, NULL, NULL, d, NULL, &dir, NULL);
  printf("ParseDisplayName(pasta): %08lx\n", (unsigned long)hr);
  if (FAILED(hr)) return 1;
  hr = desk->lpVtbl->ParseDisplayName(desk, NULL, NULL, (wchar_t*)file, NULL, &item, NULL);
  printf("ParseDisplayName(arquivo): %08lx\n", (unsigned long)hr);
  if (FAILED(hr)) return 1;
  {
    LPCITEMIDLIST hl[1];
    hl[0] = item;
    hr = SHOpenFolderAndSelectItems(dir, 1, hl, 0);
  }
  printf("SHOpenFolderAndSelectItems: %08lx\n", (unsigned long)hr);
  CoTaskMemFree(dir);
  CoTaskMemFree(item);
  return FAILED(hr);
}

int wmain(int argc, wchar_t** argv) {
  const wchar_t* mode = argc > 1 ? argv[1] : L"";
  const wchar_t* path = argc > 2 ? argv[2] : L"D:\\";
  if (!lstrcmpiW(mode, L"pasta") || !lstrcmpiW(mode, L"doc")) {
    INT_PTR r = (INT_PTR)ShellExecuteW(NULL, L"open", path, NULL, NULL, SW_SHOWNORMAL);
    printf("ShellExecute: %d\n", (int)r);
    return r <= 32;
  }
  if (!lstrcmpiW(mode, L"select")) return sel_chrome(path);
  if (!lstrcmpiW(mode, L"ilpath")) {
    PIDLIST_ABSOLUTE p = ILCreateFromPathW(path);
    HRESULT hr;
    printf("ILCreateFromPath: %s\n", p ? "ok" : "NULL");
    if (!p) return 1;
    hr = SHOpenFolderAndSelectItems(p, 0, NULL, 0);
    printf("SHOpenFolderAndSelectItems: %08lx\n", (unsigned long)hr);
    ILFree(p);
    return FAILED(hr);
  }
  if (!lstrcmpiW(mode, L"cmd")) {
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    wchar_t line[600];
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    wsprintfW(line, L"explorer.exe /select,\"%s\"", path);
    if (!CreateProcessW(NULL, line, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
      printf("CreateProcess falhou: %lu\n", GetLastError());
      return 1;
    }
    WaitForSingleObject(pi.hProcess, 5000);
    printf("explorer.exe /select: ok\n");
    return 0;
  }
  printf("uso: SHOWFOLD pasta|doc|select|cmd|ilpath caminho\n");
  return 2;
}
