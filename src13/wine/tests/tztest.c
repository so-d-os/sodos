/* tztest.c - hora e fuso pelo WINE.DLL (SET FUSO, k32.c).
 *   D:\TZTEST.EXE           mostra as APIs de hora e confere as voltas
 * Sem FUSO o relogio do PC vale como UTC (local = UTC). Com SET FUSO=-3 o
 * relogio e a hora local: GetSystemTime = relogio + 3 h, GetLocalTime =
 * relogio. Termina com "TZTEST OK" ou "TZTEST FALHOU: ...". */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <windows.h>

static int falhas;
static void confere(int ok, const char* o_que) {
  if (!ok) {
    printf("TZTEST FALHOU: %s\n", o_que);
    falhas++;
  }
}
static long long ft64(FILETIME f) { return ((long long)f.dwHighDateTime << 32) | f.dwLowDateTime; }
static void mostra(const char* n, const SYSTEMTIME* s) {
  printf("%-28s %04u-%02u-%02u %02u:%02u:%02u dow %u\n", n, s->wYear, s->wMonth, s->wDay, s->wHour, s->wMinute,
         s->wSecond, s->wDayOfWeek);
}
static long long st_secs(const SYSTEMTIME* s) {
  FILETIME f;
  SystemTimeToFileTime(s, &f);
  return ft64(f) / 10000000ll;
}

int main(void) {
  FILETIME now_ft, loc_ft, back_ft;
  SYSTEMTIME utc, loc, conv, conv_back;
  TIME_ZONE_INFORMATION tzi;
  DYNAMIC_TIME_ZONE_INFORMATION dtz;
  char nome[64], chave[64];
  long long now_s, off_s;
  time_t t;
  struct tm g, l, l2;
  DWORD r;

  GetSystemTimeAsFileTime(&now_ft);
  GetSystemTime(&utc);
  GetLocalTime(&loc);
  mostra("GetSystemTime (UTC)", &utc);
  mostra("GetLocalTime", &loc);
  now_s = ft64(now_ft) / 10000000ll - 11644473600ll;
  off_s = st_secs(&loc) - st_secs(&utc);
  printf("GetSystemTimeAsFileTime     %lld (unix)\n", now_s);
  printf("local - UTC                 %lld s\n", off_s);

  r = GetTimeZoneInformation(&tzi);
  WideCharToMultiByte(CP_UTF8, 0, tzi.StandardName, -1, nome, sizeof(nome), 0, 0);
  printf("GetTimeZoneInformation      r=%lu Bias=%ld nome=%s\n", r, tzi.Bias, nome);
  confere(tzi.Bias * 60 == -off_s, "Bias diferente de UTC - local");

  memset(&dtz, 0x55, sizeof(dtz));
  GetDynamicTimeZoneInformation(&dtz);
  WideCharToMultiByte(CP_UTF8, 0, dtz.TimeZoneKeyName, -1, chave, sizeof(chave), 0, 0);
  printf("GetDynamicTimeZoneInfo      Bias=%ld chave=\"%s\" semVerao=%d\n", dtz.Bias, chave,
         dtz.DynamicDaylightTimeDisabled);
  confere(dtz.Bias == tzi.Bias, "Bias do dinamico");
  confere(off_s ? (chave[0] && dtz.DynamicDaylightTimeDisabled) : !chave[0], "chave/semVerao do dinamico");

  FileTimeToLocalFileTime(&now_ft, &loc_ft);
  LocalFileTimeToFileTime(&loc_ft, &back_ft);
  printf("FileTimeToLocalFileTime     %+lld s, volta %s\n", (ft64(loc_ft) - ft64(now_ft)) / 10000000ll,
         ft64(back_ft) == ft64(now_ft) ? "ok" : "ERRADA");
  confere((ft64(loc_ft) - ft64(now_ft)) / 10000000ll == off_s, "FileTimeToLocalFileTime");
  confere(ft64(back_ft) == ft64(now_ft), "LocalFileTimeToFileTime");

  SystemTimeToTzSpecificLocalTime(0, &utc, &conv);
  TzSpecificLocalTimeToSystemTime(0, &conv, &conv_back);
  mostra("SystemTimeToTzSpecificLocal", &conv);
  confere(st_secs(&conv) - st_secs(&utc) == off_s, "SystemTimeToTzSpecificLocalTime");
  confere(st_secs(&conv_back) == st_secs(&utc), "TzSpecificLocalTimeToSystemTime");

  t = time(0);
  g = *gmtime(&t);
  l = *localtime(&t);
  l2 = l;
  printf("time()                      %lld (dif. do FILETIME %lld s)\n", (long long)t, (long long)t - now_s);
  printf("gmtime                      %02d:%02d:%02d\n", g.tm_hour, g.tm_min, g.tm_sec);
  printf("localtime                   %02d:%02d:%02d\n", l.tm_hour, l.tm_min, l.tm_sec);
  printf("mktime(localtime)           %lld\n", (long long)mktime(&l2));
  printf("ctime                       %s", ctime(&t));
  _tzset();
  printf("_timezone                   %ld\n", _timezone);
  confere((long long)t - now_s >= -1 && (long long)t - now_s <= 1, "time() longe do FILETIME");
  confere(((l.tm_hour * 3600 + l.tm_min * 60 + l.tm_sec) - (g.tm_hour * 3600 + g.tm_min * 60 + g.tm_sec) - off_s) %
                  86400 ==
              0,
          "localtime - gmtime");
  confere(mktime(&l) == t, "mktime(localtime(t)) != t");
  confere(_timezone == -off_s, "_timezone");

  /* data do FAT: um arquivo gravado agora tem de sair com a hora de agora */
  {
    HANDLE h = CreateFileA("D:\\TZTEST.TMP", GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    WIN32_FIND_DATAA fd;
    HANDLE f;
    DWORD w;
    if (h != INVALID_HANDLE_VALUE) {
      WriteFile(h, "x", 1, &w, 0);
      CloseHandle(h);
    }
    f = FindFirstFileA("D:\\TZTEST.TMP", &fd);
    if (f != INVALID_HANDLE_VALUE) {
      long long m = ft64(fd.ftLastWriteTime) / 10000000ll - 11644473600ll;
      printf("FindFirstFile mtime         %lld (agora - mtime = %lld s)\n", m, now_s - m);
      confere(now_s - m >= -5 && now_s - m <= 120, "data do FAT longe de agora");
      FindClose(f);
    } else {
      printf("FindFirstFile falhou %lu\n", GetLastError());
    }
    DeleteFileA("D:\\TZTEST.TMP");
  }

  if (!falhas) printf("TZTEST OK\n");
  return falhas;
}
