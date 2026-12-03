/* bigwrite.c - arquivo grande com WriteFile (o WINE.DLL guardava o arquivo
 * inteiro na memoria e parava em 128 MB com ERROR_DISK_FULL).
 *
 *   BIGWRITE.EXE D:\TEMP\BIG.BIN [mb]    mb = tamanho em MB (padrao 300)
 *
 * Grava mb MB em blocos de 1 MB, fecha, le tudo de volta e confere; depois
 * reabre o arquivo existente, acrescenta 1 MB no fim, encolhe com
 * SetEndOfFile e confere o tamanho. Sai com o numero de falhas. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

#define BLK (1024u * 1024u)

static int falhas;

static void check(int c, const char* what) {
  if (c) printf("ok      %s\n", what);
  else {
    printf("FALHOU  %s (erro %lu)\n", what, GetLastError());
    falhas++;
  }
}

static void fill(unsigned char* b, unsigned blk) {
  unsigned i;
  for (i = 0; i < BLK; i += 4) *(unsigned*)(b + i) = blk * 2654435761u + i;
}

int main(int argc, char** argv) {
  const char* path = argc > 1 ? argv[1] : "D:\\TEMP\\BIG.BIN";
  unsigned mb = argc > 2 ? (unsigned)atoi(argv[2]) : 300u;
  unsigned char* w = (unsigned char*)malloc(BLK);
  unsigned char* r = (unsigned char*)malloc(BLK);
  HANDLE h;
  DWORD n, t0;
  unsigned i;
  int ok;
  LARGE_INTEGER sz, z;

  if (!w || !r) return 99;
  DeleteFileA(path);

  t0 = GetTickCount();
  h = CreateFileA(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
  check(h != INVALID_HANDLE_VALUE, "CreateFile");
  if (h == INVALID_HANDLE_VALUE) return 1;
  ok = 1;
  for (i = 0; i < mb; i++) {
    fill(w, i);
    if (!WriteFile(h, w, BLK, &n, 0) || n != BLK) {
      printf("        WriteFile parou em %u MB\n", i);
      ok = 0;
      break;
    }
  }
  check(ok, "WriteFile de todos os blocos");
  check(CloseHandle(h), "CloseHandle");
  printf("        gravou %u MB em %lu ms\n", mb, GetTickCount() - t0);

  h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
  check(h != INVALID_HANDLE_VALUE, "abrir para ler");
  check(GetFileSizeEx(h, &sz) && sz.QuadPart == (LONGLONG)mb * BLK, "tamanho certo");
  ok = 1;
  for (i = 0; i < mb && ok; i++) {
    fill(w, i);
    if (!ReadFile(h, r, BLK, &n, 0) || n != BLK || memcmp(r, w, BLK) != 0) {
      printf("        bloco %u diferente\n", i);
      ok = 0;
    }
  }
  check(ok, "conteudo confere");
  CloseHandle(h);

  /* arquivo grande que ja existe, aberto para escrita */
  h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, 0, OPEN_EXISTING, 0, 0);
  check(h != INVALID_HANDLE_VALUE, "reabrir para escrita");
  z.QuadPart = 0;
  check(SetFilePointerEx(h, z, 0, FILE_END), "ir para o fim");
  fill(w, mb);
  check(WriteFile(h, w, BLK, &n, 0) && n == BLK, "acrescentar 1 MB");
  check(GetFileSizeEx(h, &sz) && sz.QuadPart == (LONGLONG)(mb + 1) * BLK, "tamanho +1 MB");
  z.QuadPart = (LONGLONG)mb * BLK;
  check(SetFilePointerEx(h, z, 0, FILE_BEGIN), "voltar ao bloco novo");
  check(ReadFile(h, r, BLK, &n, 0) && n == BLK && memcmp(r, w, BLK) == 0, "ler o bloco novo");
  z.QuadPart = 10 * BLK;
  check(SetFilePointerEx(h, z, 0, FILE_BEGIN) && SetEndOfFile(h), "encolher para 10 MB");
  check(CloseHandle(h), "fechar");
  h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
  check(GetFileSizeEx(h, &sz) && sz.QuadPart == 10 * BLK, "tamanho final 10 MB");
  CloseHandle(h);

  printf("%s: %d falha(s)\n", falhas ? "FALHOU" : "TUDO OK", falhas);
  return falhas;
}
