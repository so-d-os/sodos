/* HELLO32.EXE: primeiro EXE de 32 bits no WINE32 (console, CRT do msvcrt) */
#include <windows.h>
#include <stdio.h>
int main(int argc, char** argv) {
  int i;
  DWORD t0 = GetTickCount();
  printf("ola do Windows de 32 bits: %d argumentos, ponteiro de %d bytes\n", argc, (int)sizeof(void*));
  for (i = 0; i < argc; i++) printf("  argv[%d] = %s\n", i, argv[i]);
  Sleep(50);
  printf("GetTickCount andou %lu ms; pid %lu tid %lu\n", GetTickCount() - t0, GetCurrentProcessId(),
         GetCurrentThreadId());
  printf("double: %.3f\n", 3.14159 * argc);
  return 7;
}
