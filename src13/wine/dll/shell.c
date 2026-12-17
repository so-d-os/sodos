/*
 * shell.c - Localidade (en-US fixo), variaveis de condicao, SHELL32, OLE32,
 * COMCTL32 e seguranca do ADVAPI32: o que instaladores classicos pedem.
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"

static DWORD put16(const char* s, wchar16* buf, int n) {
  int len = wutf8_to_16(s, -1, 0, 0);
  if (!buf || n <= 0) return (DWORD)len + 1;
  if (len + 1 > n) {
    wset_lasterr(ERROR_INSUFFICIENT_BUFFER);
    return 0;
  }
  wutf8_to_16(s, -1, buf, len);
  buf[len] = 0;
  return (DWORD)len + 1;
}
static wchar16 up16(wchar16 c) {
  if ((c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7)) return (wchar16)(c - 32);
  return c;
}
static wchar16 lo16(wchar16 c) {
  if ((c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7)) return (wchar16)(c + 32);
  return c;
}

/* ---------- localidade ---------- */
static WINAPI int CompareStringW(DWORD lcid, DWORD fl, const wchar16* a, int na, const wchar16* b, int nb) {
  int i;
  (void)lcid;
  if (na < 0) na = (int)wstrlen16(a);
  if (nb < 0) nb = (int)wstrlen16(b);
  for (i = 0; i < na && i < nb; i++) {
    wchar16 x = a[i], y = b[i];
    if (fl & 1) { /* NORM_IGNORECASE */
      x = up16(x);
      y = up16(y);
    }
    if (x != y) return x < y ? 1 : 3;
  }
  return na == nb ? 2 : na < nb ? 1 : 3;
}
static WINAPI int CompareStringEx(const wchar16* loc, DWORD fl, const wchar16* a, int na, const wchar16* b, int nb,
                                  void* v, void* r, intptr_t h) {
  (void)loc; (void)v; (void)r; (void)h;
  return CompareStringW(0, fl, a, na, b, nb);
}
static WINAPI int CompareStringOrdinal(const wchar16* a, int na, const wchar16* b, int nb, BOOL ic) {
  return CompareStringW(0, ic ? 1 : 0, a, na, b, nb);
}
static WINAPI int LCMapStringW(DWORD lcid, DWORD fl, const wchar16* s, int n, wchar16* d, int dn) {
  int i;
  (void)lcid;
  if (n < 0) n = (int)wstrlen16(s) + 1;
  if (!dn) return n;
  if (dn < n) {
    wset_lasterr(ERROR_INSUFFICIENT_BUFFER);
    return 0;
  }
  for (i = 0; i < n; i++) d[i] = (fl & 0x100) ? lo16(s[i]) : (fl & 0x200) ? up16(s[i]) : s[i];
  return n;
}
static WINAPI int LCMapStringEx(const wchar16* loc, DWORD fl, const wchar16* s, int n, wchar16* d, int dn, void* v,
                                void* r, intptr_t h) {
  (void)loc; (void)v; (void)r; (void)h;
  return LCMapStringW(0, fl, s, n, d, dn);
}
static WINAPI int FoldStringW(DWORD fl, const wchar16* s, int n, wchar16* d, int dn) {
  (void)fl;
  if (n < 0) n = (int)wstrlen16(s) + 1;
  if (!dn) return n;
  if (dn < n) n = dn;
  memcpy(d, s, (size_t)n * 2);
  return n;
}
static WINAPI BOOL GetStringTypeW(DWORD type, const wchar16* s, int n, uint16_t* out) {
  int i;
  if (n < 0) n = (int)wstrlen16(s) + 1;
  for (i = 0; i < n; i++) {
    wchar16 c = s[i];
    uint16_t t = 0;
    if (type != 1) {
      out[i] = 0;
      continue;
    }
    if (c >= 'A' && c <= 'Z') t |= 1 | 0x100 | (c <= 'F' ? 0x80 : 0);
    else if (c >= 'a' && c <= 'z') t |= 2 | 0x100 | (c <= 'f' ? 0x80 : 0);
    else if (c >= 0xC0 && c <= 0xFF && c != 0xD7 && c != 0xF7) t |= 0x100 | (c < 0xE0 ? 1 : 2);
    else if (c >= '0' && c <= '9') t |= 4 | 0x80;
    else if (c == ' ' || c == '\t') t |= 8 | 0x40;
    else if (c == '\r' || c == '\n' || c == 11 || c == 12) t |= 8 | 0x20;
    else if (c < 32 || c == 127) t |= 0x20;
    else if (c < 127 || (c >= 0xA0 && c < 0xC0)) t |= 0x10;
    else t |= 0x100;
    out[i] = t;
  }
  return 1;
}
static WINAPI BOOL GetStringTypeExW(DWORD lcid, DWORD type, const wchar16* s, int n, uint16_t* out) {
  (void)lcid;
  return GetStringTypeW(type, s, n, out);
}
struct cpinfo {
  uint32_t max;
  uint8_t def[2];
  uint8_t lead[12];
};
static WINAPI BOOL GetCPInfo(DWORD cp, struct cpinfo* ci) {
  memset(ci, 0, sizeof(*ci));
  ci->max = (cp == 65001 || cp == 0 || cp == 3) ? 4 : 1;
  ci->def[0] = '?';
  return 1;
}
static WINAPI BOOL IsDBCSLeadByte(uint8_t b) {
  (void)b;
  return 0;
}
static WINAPI BOOL IsDBCSLeadByteEx(DWORD cp, uint8_t b) {
  (void)cp;
  (void)b;
  return 0;
}
/* GetLocaleInfoW: en-US. O LocaleWin do Blink (o Chrome formata numeros, como
 * o "2 arquivos" de um <input type=file multiple>) le LOCALE_IDIGITSUBSTITUTION;
 * com 0 ele pega os 10 digitos de LOCALE_SNATIVEDIGITS, e com esse texto vazio
 * o Substring(i, 1) cai num CHECK: a aba do Google Drive morria com
 * STATUS_BREAKPOINT ao escolher varios arquivos (14/12/2026). */
static const char* const loc_days[7] = {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"};
static const char* const loc_months[12] = {"January", "February", "March",     "April",   "May",      "June",
                                           "July",    "August",   "September", "October", "November", "December"};
static WINAPI int GetLocaleInfoW(DWORD lcid, DWORD type, wchar16* buf, int n) {
  const char* v = "";
  char ab[4];
  DWORD t = type & 0xFFFF;
  int num = -1;
  (void)lcid;
  if (t >= 0x2A && t <= 0x30) v = loc_days[t - 0x2A];          /* LOCALE_SDAYNAME1..7 */
  else if (t >= 0x38 && t <= 0x43) v = loc_months[t - 0x38];   /* LOCALE_SMONTHNAME1..12 */
  else if ((t >= 0x31 && t <= 0x37) || (t >= 0x44 && t <= 0x4F)) {
    memcpy(ab, t <= 0x37 ? loc_days[t - 0x31] : loc_months[t - 0x44], 3); /* abreviados */
    ab[3] = 0;
    v = ab;
  } else if (t >= 0x60 && t <= 0x66) { /* LOCALE_SSHORTESTDAYNAME1..7 */
    memcpy(ab, loc_days[t - 0x60], 2);
    ab[2] = 0;
    v = ab;
  }
  switch (t) {
    case 0x01: v = "0409"; break;                 /* LOCALE_ILANGUAGE */
    case 0x02: v = "English (United States)"; break;
    case 0x03: v = "ENU"; break;                  /* LOCALE_SABBREVLANGNAME */
    case 0x0B: v = "1252"; num = 1252; break;     /* LOCALE_IDEFAULTCODEPAGE (OEM 437) */
    case 0x0E: v = "."; break;                    /* LOCALE_SDECIMAL */
    case 0x0F: v = ","; break;                    /* LOCALE_STHOUSAND */
    case 0x10: v = "3;0"; break;                  /* LOCALE_SGROUPING */
    case 0x11: v = "2"; num = 2; break;           /* LOCALE_IDIGITS */
    case 0x12: v = "1"; num = 1; break;           /* LOCALE_ILZERO */
    case 0x13: v = "0123456789"; break;           /* LOCALE_SNATIVEDIGITS */
    case 0x14: v = "$"; break;                    /* LOCALE_SCURRENCY */
    case 0x15: v = "USD"; break;                  /* LOCALE_SINTLSYMBOL */
    case 0x16: v = "."; break;                    /* LOCALE_SMONDECIMALSEP */
    case 0x17: v = ","; break;                    /* LOCALE_SMONTHOUSANDSEP */
    case 0x18: v = "3;0"; break;                  /* LOCALE_SMONGROUPING */
    case 0x19: v = "2"; num = 2; break;           /* LOCALE_ICURRDIGITS */
    case 0x1B: v = "0"; num = 0; break;           /* LOCALE_ICURRENCY */
    case 0x1C: v = "0"; num = 0; break;           /* LOCALE_INEGCURR */
    case 0x1D: v = "/"; break;                    /* LOCALE_SDATE */
    case 0x1E: v = ":"; break;                    /* LOCALE_STIME */
    case 0x1F: v = "M/d/yyyy"; break;             /* LOCALE_SSHORTDATE */
    case 0x20: v = "dddd, MMMM d, yyyy"; break;   /* LOCALE_SLONGDATE */
    case 0x21: v = "0"; num = 0; break;           /* LOCALE_IDATE */
    case 0x23: v = "0"; num = 0; break;           /* LOCALE_ITIME */
    case 0x28: v = "AM"; break;                   /* LOCALE_S1159 */
    case 0x29: v = "PM"; break;                   /* LOCALE_S2359 */
    case 0x50: v = ""; break;                     /* LOCALE_SPOSITIVESIGN */
    case 0x51: v = "-"; break;                    /* LOCALE_SNEGATIVESIGN */
    case 0x59: v = "en"; break;                   /* LOCALE_SISO639LANGNAME */
    case 0x5A: v = "US"; break;                   /* LOCALE_SISO3166CTRYNAME */
    case 0x5C: v = "en-US"; break;                /* LOCALE_SNAME */
    case 0x1001: v = "English"; break;            /* LOCALE_SENGLANGUAGE */
    case 0x1002: v = "United States"; break;
    case 0x1003: v = "h:mm:ss tt"; break;         /* LOCALE_STIMEFORMAT */
    case 0x1004: v = "1252"; num = 1252; break;   /* LOCALE_IDEFAULTANSICODEPAGE */
    case 0x1009: v = "1"; num = 1; break;         /* LOCALE_ICALENDARTYPE: gregoriano */
    case 0x100C: v = "6"; num = 6; break;         /* LOCALE_IFIRSTDAYOFWEEK: domingo */
    case 0x100D: v = "0"; num = 0; break;         /* LOCALE_IFIRSTWEEKOFYEAR */
    case 0x1010: v = "1"; num = 1; break;         /* LOCALE_INEGNUMBER: -1.1 */
    case 0x1014: v = "1"; num = 1; break;         /* LOCALE_IDIGITSUBSTITUTION: 0-9 */
  }
  if (type & 0x20000000u) { /* LOCALE_RETURN_NUMBER */
    if (num < 0) num = 0;
    if (buf && n >= 2) *(DWORD*)buf = (DWORD)num;
    return 2;
  }
  return (int)put16(v, buf, n);
}
static WINAPI int GetLocaleInfoEx(const wchar16* loc, DWORD type, wchar16* buf, int n) {
  (void)loc;
  return GetLocaleInfoW(0x409, type, buf, n);
}
static WINAPI DWORD GetThreadLocale(void) { return 0x409; }
static WINAPI DWORD GetSystemDefaultLCID(void) { return 0x409; }
static WINAPI uint16_t GetSystemDefaultLangID(void) { return 0x409; }
static WINAPI uint16_t GetUserDefaultLangID(void) { return 0x409; }
static WINAPI uint16_t GetSystemDefaultUILanguage(void) { return 0x409; }
static WINAPI BOOL IsValidLocale(DWORD l, DWORD f) {
  (void)l;
  (void)f;
  return 1;
}
struct systemtime {
  uint16_t year, month, dow, day, hour, minute, second, ms;
};
static void num2(char* o, int v, int width) {
  int i;
  for (i = width - 1; i >= 0; i--) {
    o[i] = (char)('0' + v % 10);
    v /= 10;
  }
  o[width] = 0;
}
static WINAPI int GetDateFormatW(DWORD lcid, DWORD fl, const struct systemtime* st, const wchar16* fmt, wchar16* buf,
                                 int n) {
  struct systemtime now;
  char out[32], t[8];
  (void)lcid;
  (void)fl;
  (void)fmt;
  if (!st) {
    typedef void (WINAPI * gst)(struct systemtime*);
    gst f = (gst)builtin_lookup("GetLocalTime");
    if (f) f(&now);
    st = &now;
  }
  num2(t, st->month, 2);
  strcpy(out, t);
  strcat(out, "/");
  num2(t, st->day, 2);
  strcat(out, t);
  strcat(out, "/");
  num2(t, st->year, 4);
  strcat(out, t);
  return (int)put16(out, buf, n);
}
static WINAPI int GetTimeFormatW(DWORD lcid, DWORD fl, const struct systemtime* st, const wchar16* fmt, wchar16* buf,
                                 int n) {
  struct systemtime now;
  char out[32], t[8];
  (void)lcid;
  (void)fmt;
  if (!st) {
    typedef void (WINAPI * gst)(struct systemtime*);
    gst f = (gst)builtin_lookup("GetLocalTime");
    if (f) f(&now);
    st = &now;
  }
  num2(t, st->hour, 2);
  strcpy(out, t);
  strcat(out, ":");
  num2(t, st->minute, 2);
  strcat(out, t);
  if (!(fl & 2)) { /* TIME_NOSECONDS */
    strcat(out, ":");
    num2(t, st->second, 2);
    strcat(out, t);
  }
  return (int)put16(out, buf, n);
}
static WINAPI int GetDateFormatEx(const wchar16* loc, DWORD fl, const struct systemtime* st, const wchar16* fmt,
                                  wchar16* buf, int n, const wchar16* cal) {
  (void)loc;
  (void)cal;
  return GetDateFormatW(0, fl, st, fmt, buf, n);
}
static WINAPI int GetTimeFormatEx(const wchar16* loc, DWORD fl, const struct systemtime* st, const wchar16* fmt,
                                  wchar16* buf, int n) {
  (void)loc;
  return GetTimeFormatW(0, fl, st, fmt, buf, n);
}
/* Enum{Date,Time}Formats*: os formatos do en-US (a localidade que o SODOS
 * anuncia, 0x409). O renderer do Discord caia com 0xC0000139 ao abrir uma
 * conversa, sem o EnumDateFormatsExEx (16/12/2026). Modos de chamada: 0 =
 * cb(fmt), 1 = cb(fmt, calid), 2 = cb(fmt, calid, lp), 3 = cb(fmt, lp). */
static int enum_fmts(void* cb, int mode, DWORD fl, intptr_t lp, int time) {
  static const char* sd[] = {"M/d/yyyy", "M/d/yy", "MM/dd/yy", "MM/dd/yyyy", "yy/MM/dd", "yyyy-MM-dd", "dd-MMM-yy", 0};
  static const char* ld[] = {"dddd, MMMM d, yyyy", "MMMM d, yyyy", "dddd, d MMMM, yyyy", "d MMMM, yyyy", 0};
  static const char* ym[] = {"MMMM yyyy", "MMMM, yyyy", 0};
  static const char* md[] = {"MMMM d", 0};
  static const char* tf[] = {"h:mm:ss tt", "hh:mm:ss tt", "H:mm:ss", "HH:mm:ss", 0};
  static const char* tn[] = {"h:mm tt", "hh:mm tt", "H:mm", "HH:mm", 0};
  const char** l;
  wchar16 w[40];
  if (!cb) {
    wset_lasterr(87);
    return 0;
  }
  if (time) l = (fl & 2) ? tn : tf;
  else if (fl & 2) l = ld;
  else if (fl & 8) l = ym;
  else if (fl & 0x80) l = md;
  else l = sd;
  for (; *l; l++) {
    BOOL go;
    put16(*l, w, 40);
    switch (mode) {
      case 0: go = ((BOOL(WINAPI*)(wchar16*))cb)(w); break;
      case 1: go = ((BOOL(WINAPI*)(wchar16*, DWORD))cb)(w, 1); break;
      case 2: go = ((BOOL(WINAPI*)(wchar16*, DWORD, intptr_t))cb)(w, 1, lp); break;
      default: go = ((BOOL(WINAPI*)(wchar16*, intptr_t))cb)(w, lp); break;
    }
    if (!go) break;
  }
  return 1;
}
static WINAPI BOOL EnumDateFormatsW(void* cb, DWORD lcid, DWORD fl) { (void)lcid; return enum_fmts(cb, 0, fl, 0, 0); }
static WINAPI BOOL EnumDateFormatsExW(void* cb, DWORD lcid, DWORD fl) { (void)lcid; return enum_fmts(cb, 1, fl, 0, 0); }
static WINAPI BOOL EnumDateFormatsExEx(void* cb, const wchar16* loc, DWORD fl, intptr_t lp) { (void)loc; return enum_fmts(cb, 2, fl, lp, 0); }
static WINAPI BOOL EnumTimeFormatsW(void* cb, DWORD lcid, DWORD fl) { (void)lcid; return enum_fmts(cb, 0, fl, 0, 1); }
static WINAPI BOOL EnumTimeFormatsEx(void* cb, const wchar16* loc, DWORD fl, intptr_t lp) { (void)loc; return enum_fmts(cb, 3, fl, lp, 1); }
static WINAPI int GetNumberFormatW(DWORD lcid, DWORD fl, const wchar16* v, const void* fmt, wchar16* buf, int n) {
  int len = (int)wstrlen16(v);
  (void)lcid;
  (void)fl;
  (void)fmt;
  if (!n) return len + 1;
  if (len + 1 > n) {
    wset_lasterr(ERROR_INSUFFICIENT_BUFFER);
    return 0;
  }
  memcpy(buf, v, (size_t)(len + 1) * 2);
  return len + 1;
}
/* SYSTEMTIME UTC <-> local pelo Bias (UTC - local, minutos) do tz dado, sem
 * horario de verao, ou, com tz nulo, pelo do SET FUSO (k32.c) */
static BOOL st_shift(const void* tz, const struct systemtime* a, struct systemtime* b, int to_local) {
  typedef BOOL(WINAPI * s2f)(const struct systemtime*, uint64_t*);
  typedef BOOL(WINAPI * f2s)(const uint64_t*, struct systemtime*);
  s2f s2 = (s2f)builtin_lookup("SystemTimeToFileTime");
  f2s f2 = (f2s)builtin_lookup("FileTimeToSystemTime");
  int32_t bias = -wtz_offset_min();
  uint64_t ft;
  if (tz) memcpy(&bias, tz, 4);
  if (!bias || !s2 || !f2 || !s2(a, &ft)) {
    *b = *a;
    return 1;
  }
  ft += (uint64_t)((to_local ? -(int64_t)bias : (int64_t)bias) * 600000000ll);
  return f2(&ft, b);
}
static WINAPI BOOL SystemTimeToTzSpecificLocalTime(const void* tz, const struct systemtime* a, struct systemtime* b) {
  return st_shift(tz, a, b, 1);
}
static WINAPI BOOL TzSpecificLocalTimeToSystemTime(const void* tz, const struct systemtime* a, struct systemtime* b) {
  return st_shift(tz, a, b, 0);
}

/* ---------- variaveis de condicao e SRW compartilhado ---------- */
static WINAPI void InitializeConditionVariable(volatile int* cv) { *cv = 0; }
static WINAPI void WakeConditionVariable(volatile int* cv) {
  __sync_fetch_and_add(cv, 1);
  k_futex_wake(cv, 1);
}
static WINAPI void WakeAllConditionVariable(volatile int* cv) {
  __sync_fetch_and_add(cv, 1);
  k_futex_wake(cv, -1);
}
typedef void (WINAPI * lock_fn)(void*);
static BOOL cv_wait(volatile int* cv, void* lock, const char* rel, const char* acq, DWORD ms, void* caller) {
  lock_fn r = (lock_fn)builtin_lookup(rel), a = (lock_fn)builtin_lookup(acq);
  int seq = *cv, rc;
  if (ms) wwait_begin("variavel de condicao", (const void*)cv, 0, 0, caller);
  if (r) r(lock);
  if (wine_debug >= 2 && ms == INFINITE) {
    rc = k_futex_wait(cv, seq, 5000);
    if (rc == -110 && *cv == seq) {
      wwait_note("variavel de condicao", caller, 5000);
      rc = k_futex_wait(cv, seq, -1);
    }
  } else {
    rc = k_futex_wait(cv, seq, ms == INFINITE ? -1 : (int)ms);
  }
  if (ms) wwait_end();
  if (a) a(lock);
  /* INFINITE nunca devolve FALSE (o Chromium chama abort() se devolver);
   * acordar sem sinal e permitido no Windows tambem */
  if (rc == -110 && ms != INFINITE) {
    wset_lasterr(1460); /* ERROR_TIMEOUT */
    return 0;
  }
  return 1;
}
static WINAPI BOOL SleepConditionVariableSRW(volatile int* cv, void* srw, DWORD ms, DWORD fl) {
  if (fl & 1)
    return cv_wait(cv, srw, "ReleaseSRWLockShared", "AcquireSRWLockShared", ms, __builtin_return_address(0));
  return cv_wait(cv, srw, "ReleaseSRWLockExclusive", "AcquireSRWLockExclusive", ms, __builtin_return_address(0));
}
static WINAPI BOOL SleepConditionVariableCS(volatile int* cv, void* cs, DWORD ms) {
  return cv_wait(cv, cs, "LeaveCriticalSection", "EnterCriticalSection", ms, __builtin_return_address(0));
}
/* leitores de verdade: varios ao mesmo tempo (ver k32.c: -1 = escritor) */
void wsrw_wait(volatile intptr_t* v, intptr_t seen); /* k32.c */
void wsrw_wake(volatile intptr_t* v);
static WINAPI void AcquireSRWLockShared(void** l) {
  volatile intptr_t* v = (volatile intptr_t*)l;
  int spins = 0, marked = 0;
  for (;;) {
    intptr_t cur = *v;
    if (cur >= 0 && __sync_val_compare_and_swap(v, cur, cur + 1) == cur) {
      if (marked) wwait_end();
      return;
    }
    if (cur >= 0) continue; /* outro leitor mexeu: tenta de novo */
    if (++spins < 64) {
      __builtin_ia32_pause();
      continue;
    }
    if (!marked) {
      marked = 1;
      wwait_begin("SRW compartilhado", l, 0, 0, __builtin_return_address(0));
    }
    wsrw_wait(v, cur);
  }
}
static WINAPI void ReleaseSRWLockShared(void** l) {
  if (__sync_sub_and_fetch((volatile intptr_t*)l, 1) == 0) wsrw_wake((volatile intptr_t*)l);
}
void wsrw_note(void* l, void* caller); /* k32.c */
static WINAPI BOOL TryAcquireSRWLockExclusive(void** l) {
  if (__sync_val_compare_and_swap((volatile intptr_t*)l, 0, -1) != 0) return 0;
  wsrw_note(l, __builtin_return_address(0));
  return 1;
}
static WINAPI BOOL InitOnceExecuteOnce(volatile intptr_t* once, BOOL (WINAPI* fn)(void*, void*, void**), void* p,
                                       void** ctx) {
  /* 0 = nunca, 1 = rodando, 2 = feito */
  if (*once == 2) return 1;
  if (__sync_val_compare_and_swap(once, 0, 1) == 0) {
    BOOL r = fn((void*)once, p, ctx);
    *once = r ? 2 : 0;
    return r;
  }
  while (*once == 1) k_thread_yield();
  return *once == 2;
}

static WINAPI void* RtlPcToFileHeader(void* pc, void** base) {
  struct wmod* m = pe_from_addr((uint64_t)(uintptr_t)pc);
  *base = m ? m->base : 0;
  return *base;
}
static WINAPI DWORD SetThreadExecutionState(DWORD f) {
  (void)f;
  return 0x80000000u; /* ES_CONTINUOUS */
}

/* ---------- seguranca (advapi32): tudo permitido ---------- */
static WINAPI BOOL InitializeSecurityDescriptor(void* sd, DWORD rev) {
  (void)rev;
  if (sd) memset(sd, 0, 40);
  return 1;
}
static WINAPI BOOL SetSecurityDescriptorDacl(void* sd, BOOL present, void* acl, BOOL def) {
  (void)sd; (void)present; (void)acl; (void)def;
  return 1;
}
static WINAPI DWORD SetEntriesInAclW(DWORD n, void* e, void* old, void** out) {
  (void)n; (void)e; (void)old;
  if (out) *out = 0;
  return 0;
}
static WINAPI DWORD SetNamedSecurityInfoW(wchar16* name, int type, DWORD info, void* o, void* g, void* d, void* s) {
  (void)name; (void)type; (void)info; (void)o; (void)g; (void)d; (void)s;
  return 0;
}

/* ---------- shell32 ---------- */
static WINAPI void* SHBrowseForFolderW(void* bi) {
  (void)bi;
  wlog("SHBrowseForFolder: sem dialogo de pastas (cancelado)", 0);
  return 0;
}
/* ---------- PIDLs e o IShellFolder (arvore de pastas) ----------
 * PIDL no formato do Windows (ITEMIDLIST: itens com cb de 2 bytes, cb 0 no
 * fim), para o programa poder percorrer, copiar e juntar. Cada item nosso
 * leva o caminho completo, entao o ultimo item diz a pasta:
 *   cb | 'S','D' | tipo | 0 | caminho UTF-16 com 0
 * tipo 1 = Este computador, 2 = arquivo ou pasta. Area de trabalho = PIDL
 * vazio. Absoluto: [computador][caminho]. O formato antigo (PIDL_MAGIC +
 * caminho) ainda e lido. O WinRAR monta com isto a arvore de "Caminho e
 * opcoes da extracao" (antes vazia). */
#define PIDL_MAGIC 0x4C444950u /* formato antigo: "PIDL" + caminho */
#define PI_COMPUTER 1
#define PI_PATH 2

/* RASTRO TEMPORARIO (arvore do WinRAR) */
static int shdbg_n;
static void shdbg(const char* what, uint64_t v, const wchar16* w) {
  char t8[200];
  int k = w ? wutf16_to_8(w, -1, t8, 199) : 0;
  if (shdbg_n++ > 400) return;
  t8[k] = 0;
  wlogx(what, v);
  if (w) wlog("SHDBG   ", t8);
}
static size_t pidl_size(const uint8_t* p) {
  size_t n = 0;
  if (!p) return 0;
  while (*(const uint16_t*)(p + n)) n += *(const uint16_t*)(p + n);
  return n + 2;
}
static const uint8_t* pidl_last_item(const uint8_t* p) {
  const uint8_t* last = 0;
  if (!p || *(const uint32_t*)p == PIDL_MAGIC) return 0;
  while (*(const uint16_t*)p) {
    last = p;
    p += *(const uint16_t*)p;
  }
  return last;
}
/* item (sem o fim). Os primeiros bytes seguem o Windows, porque ha programa
 * que olha o tipo do item no PIDL:
 *   Este computador: cb=20, 0x1F, 0x50, CLSID_MyComputer
 *   unidade: 0x2F "C:\"; pasta: 0x31; arquivo: 0x32; depois 'S','D', tipo,
 *   0 e o caminho UTF-16 com 0 (caminho em it + 11) */
static const uint8_t clsid_mycomputer[16] = {0xE0, 0x4F, 0xD0, 0x20, 0xEA, 0x3A, 0x69, 0x10,
                                             0xA2, 0xD8, 0x08, 0x00, 0x2B, 0x30, 0x30, 0x9D};
#define PI_HDR 11
static uint8_t* pidl_put_item(uint8_t* d, int kind, const wchar16* path) {
  size_t n = path ? wstrlen16(path) : 0;
  uint16_t cb;
  if (kind == PI_COMPUTER) {
    cb = 20;
    memcpy(d, &cb, 2);
    d[2] = 0x1F;
    d[3] = 0x50;
    memcpy(d + 4, clsid_mycomputer, 16);
    return d + cb;
  }
  cb = (uint16_t)(PI_HDR + (n + 1) * 2);
  memcpy(d, &cb, 2);
  memset(d + 2, 0, 5);
  if (n >= 2 && n <= 3 && path[1] == ':') { /* raiz de unidade */
    d[2] = 0x2F;
    d[3] = (uint8_t)path[0];
    d[4] = ':';
    d[5] = '\\';
  } else {
    typedef DWORD(WINAPI * gfa)(const wchar16*);
    static gfa f;
    DWORD a;
    if (!f) f = (gfa)builtin_lookup("GetFileAttributesW");
    a = f && path ? f(path) : 0x10;
    d[2] = (a != 0xFFFFFFFFu && (a & 0x10)) ? 0x31 : 0x32;
  }
  d[7] = 'S';
  d[8] = 'D';
  d[9] = (uint8_t)kind;
  d[10] = 0;
  if (n) memcpy(d + PI_HDR, path, n * 2);
  memset(d + PI_HDR + n * 2, 0, 2);
  return d + cb;
}
/* tipo do item (PI_COMPUTER, PI_PATH; -1 desconhecido) e o caminho */
static int item_kind(const uint8_t* it, const wchar16** path) {
  uint16_t cb;
  if (path) *path = 0;
  if (!it) return -1;
  memcpy(&cb, it, 2);
  if (cb == 20 && it[2] == 0x1F && !memcmp(it + 4, clsid_mycomputer, 16)) return PI_COMPUTER;
  if (cb > PI_HDR && it[7] == 'S' && it[8] == 'D' && it[9] == PI_PATH) {
    if (path) *path = (const wchar16*)(it + PI_HDR);
    return PI_PATH;
  }
  return -1;
}
static void* pidl_new(int kind1, int kind2, const wchar16* path) {
  size_t n = path ? wstrlen16(path) : 0;
  uint8_t* p = (uint8_t*)wheap_alloc(2 * (PI_HDR + 20 + (n + 1) * 2) + 2);
  uint8_t* d = p;
  if (!p) return 0;
  if (kind1) d = pidl_put_item(d, kind1, kind1 == PI_PATH ? path : 0);
  if (kind2) d = pidl_put_item(d, kind2, path);
  memset(d, 0, 2);
  return p;
}
/* PIDL absoluto de um caminho: [Este computador][caminho] */
void* pidl_from_path(const wchar16* path) { return pidl_new(PI_COMPUTER, PI_PATH, path); }
/* caminho do PIDL (o do ultimo item; vazio = a area de trabalho). 0 = nao e pasta do disco */
int pidl_path(const void* pidl, wchar16* out, int max) {
  const uint8_t* p = (const uint8_t*)pidl;
  const uint8_t* it;
  const wchar16* s = 0;
  wchar16 desk[260];
  int n;
  if (out && max > 0) out[0] = 0;
  if (!p || !out || max <= 0) return 0;
  if (*(const uint32_t*)p == PIDL_MAGIC) {
    s = (const wchar16*)(p + 4);
  } else if (!*(const uint16_t*)p) { /* area de trabalho */
    typedef long(WINAPI * gfp)(HANDLE, int, HANDLE, DWORD, wchar16*);
    gfp f = (gfp)builtin_lookup("SHGetFolderPathW");
    if (!f || f(0, 0x10 /* CSIDL_DESKTOPDIRECTORY */, 0, 0, desk) != 0) return 0;
    s = desk;
  } else {
    it = pidl_last_item(p);
    if (item_kind(it, &s) != PI_PATH || !s) return 0;
  }
  n = (int)wstrlen16(s);
  if (n >= max) return 0;
  memcpy(out, s, (size_t)(n + 1) * 2);
  return 1;
}
/* tipo do ultimo item: 0 area de trabalho, PI_COMPUTER, PI_PATH; -1 estranho */
static int pidl_kind(const void* pidl, const wchar16** path) {
  const uint8_t* p = (const uint8_t*)pidl;
  const uint8_t* it;
  if (path) *path = 0;
  if (!p) return -1;
  if (*(const uint32_t*)p == PIDL_MAGIC) {
    if (path) *path = (const wchar16*)(p + 4);
    return PI_PATH;
  }
  if (!*(const uint16_t*)p) return 0;
  it = pidl_last_item(p);
  return item_kind(it, path);
}

static WINAPI BOOL SHGetPathFromIDListW(const void* pidl, wchar16* path) {
  BOOL r = pidl_path(pidl, path, 260);
  shdbg("SHDBG SHGetPathFromIDList ok/kind ", ((uint64_t)r << 32) | (uint32_t)pidl_kind(pidl, 0), r ? path : 0);
  return r;
}
static WINAPI long SHGetSpecialFolderLocation(HANDLE w, int csidl, void** out) {
  shdbg("SHDBG SHGetSpecialFolderLocation ", (uint64_t)csidl, 0);
  typedef long(WINAPI * gfp)(HANDLE, int, HANDLE, DWORD, wchar16*);
  gfp f = (gfp)builtin_lookup("SHGetFolderPathW");
  wchar16 path[260];
  *out = 0;
  csidl &= 0xFF;
  if (csidl == 0) *out = pidl_new(0, 0, 0);                 /* CSIDL_DESKTOP */
  else if (csidl == 0x11) *out = pidl_new(PI_COMPUTER, 0, 0); /* CSIDL_DRIVES */
  else if (!f || f(w, csidl, 0, 0, path) != 0) return (long)0x80070057;
  else *out = pidl_from_path(path);
  return *out ? 0 : (long)0x8007000E;
}
/* shell32 ordinal 89 (o NSIS chama por numero) */
static WINAPI void* SHCloneSpecialIDList(HANDLE w, int csidl, BOOL create) {
  void* p = 0;
  (void)create;
  return SHGetSpecialFolderLocation(w, csidl & 0xFF, &p) == 0 ? p : 0;
}
static WINAPI void ILFree(void* p) { wheap_free(p); }
static WINAPI DWORD ILGetSize(const void* p) { return (DWORD)pidl_size((const uint8_t*)p); }
static WINAPI void* ILClone(const void* p) {
  size_t n = pidl_size((const uint8_t*)p);
  void* d = n ? wheap_alloc(n) : 0;
  if (d) memcpy(d, p, n);
  return d;
}
static WINAPI void* ILFindLastID(const void* p) {
  const uint8_t* l = pidl_last_item((const uint8_t*)p);
  return (void*)(l ? l : (const uint8_t*)p);
}
static WINAPI void* ILCombine(const void* a, const void* b) {
  size_t na = a ? pidl_size((const uint8_t*)a) - 2 : 0, nb = b ? pidl_size((const uint8_t*)b) : 2;
  uint8_t* d = (uint8_t*)wheap_alloc(na + nb);
  if (!d) return 0;
  if (na) memcpy(d, a, na);
  if (b) memcpy(d + na, b, nb);
  else memset(d + na, 0, 2);
  return d;
}
static WINAPI BOOL ILRemoveLastID(void* p) {
  uint8_t* l = (uint8_t*)pidl_last_item((const uint8_t*)p);
  if (!l) return 0;
  memset(l, 0, 2);
  return 1;
}
static WINAPI BOOL ILIsEqual(const void* a, const void* b) {
  size_t na = pidl_size((const uint8_t*)a), nb = pidl_size((const uint8_t*)b);
  return na == nb && (!na || !memcmp(a, b, na));
}

/* nomes que aparecem na arvore */
static const wchar16 nm_desktop[] = {0xC1, 'r', 'e', 'a', ' ', 'd', 'e', ' ', 'T', 'r', 'a', 'b', 'a', 'l', 'h', 'o', 0};
static const wchar16 nm_computer[] = {'E', 's', 't', 'e', ' ', 'c', 'o', 'm', 'p', 'u', 't', 'a', 'd', 'o', 'r', 0};
static const wchar16 nm_computer_parse[] = {':', ':', '{', '2', '0', 'D', '0', '4', 'F', 'E', '0', '-', '3', 'A',
                                            'E', 'A', '-', '1', '0', '6', '9', '-', 'A', '2', 'D', '8', '-', '0',
                                            '8', '0', '0', '2', 'B', '3', '0', '3', '0', '9', 'D', '}', 0};
/* nome para mostrar: "Disco local (D:)" na raiz, senao o ultimo pedaco */
static void path_display(const wchar16* path, wchar16* out, int max, int parsing) {
  int n = (int)wstrlen16(path), i, k = 0;
  if (parsing || max < 32) {
    if (n >= max) n = max - 1;
    memcpy(out, path, (size_t)n * 2);
    out[n] = 0;
    return;
  }
  if (n <= 3 && n >= 2 && path[1] == ':') {
    static const char* const dl = "Disco local (";
    static const wchar16 mem[] = {'M', 'e', 'm', 0xF3, 'r', 'i', 'a', ' ', '(', 0};
    if ((path[0] | 0x20) == 'z') {
      for (i = 0; mem[i]; i++) out[k++] = mem[i];
    } else {
      for (i = 0; dl[i]; i++) out[k++] = (wchar16)dl[i];
    }
    out[k++] = (wchar16)(path[0] & ~0x20);
    out[k++] = ':';
    out[k++] = ')';
    out[k] = 0;
    return;
  }
  while (n > 0 && path[n - 1] == '\\') n--;
  for (i = n; i > 0 && path[i - 1] != '\\'; i--) {
  }
  if (n - i >= max) n = i + max - 1;
  memcpy(out, path + i, (size_t)(n - i) * 2);
  out[n - i] = 0;
}

/* COM (x64: quem chama limpa a pilha). IShellFolder2 e IEnumIDList. */
#define S_OK_ 0
#define S_FALSE_ 1
#define E_NOTIMPL_ ((long)0x80004001)
#define E_NOINTERFACE_ ((long)0x80004002)
#define E_FAIL_ ((long)0x80004005)
#define E_INVALIDARG_ ((long)0x80070057)
#define SFGAO_FILESYSTEM 0x40000000u
#define SFGAO_FOLDER 0x20000000u
#define SFGAO_HASSUBFOLDER 0x80000000u
#define SFGAO_FILESYSANCESTOR 0x10000000u
#define SFGAO_STREAM 0x00400000u
#define SFGAO_BROWSABLE 0x08000000u

static DWORD attrs_of(int kind, const wchar16* path) {
  if (kind == PI_COMPUTER || kind == 0) return SFGAO_FOLDER | SFGAO_HASSUBFOLDER | SFGAO_FILESYSANCESTOR | SFGAO_BROWSABLE;
  if (kind == PI_PATH && path) {
    typedef DWORD(WINAPI * gfa)(const wchar16*);
    static gfa f;
    DWORD a;
    if (!f) f = (gfa)builtin_lookup("GetFileAttributesW");
    a = f ? f(path) : 0x10;
    if (a != 0xFFFFFFFFu && (a & 0x10))
      return SFGAO_FOLDER | SFGAO_HASSUBFOLDER | SFGAO_FILESYSTEM | SFGAO_FILESYSANCESTOR | SFGAO_BROWSABLE;
    return SFGAO_FILESYSTEM | SFGAO_STREAM;
  }
  return 0;
}

static void item_name(const void* pidl, wchar16* out, int max, DWORD flags) {
  const wchar16* path;
  int kind = pidl_kind(pidl, &path), n;
  const wchar16* s = 0;
  wchar16 desk[260];
  if (kind == 0) {
    if ((flags & 0x8000) && pidl_path("\0\0", desk, 260)) s = desk;
    else s = nm_desktop;
  } else if (kind == PI_COMPUTER) {
    s = (flags & 0x8000) ? nm_computer_parse : nm_computer;
  } else if (kind == PI_PATH && path) {
    /* SHGDN_FORPARSING sem INFOLDER: caminho completo */
    path_display(path, out, max, (flags & 0x8000) && !(flags & 1));
    if ((flags & 0x8001) == 0x8001 && path[0] && path[1] == ':' && (!path[2] || (path[2] == '\\' && !path[3]))) {
      out[0] = path[0];
      out[1] = ':';
      out[2] = '\\';
      out[3] = 0;
    }
    return;
  }
  if (!s) s = nm_desktop;
  n = (int)wstrlen16(s);
  if (n >= max) n = max - 1;
  memcpy(out, s, (size_t)n * 2);
  out[n] = 0;
}

#ifndef __i386__

struct sfold {
  void* const* vt;
  long ref;
  int kind; /* 0 area de trabalho, PI_COMPUTER, PI_PATH */
  wchar16 path[262];
};
struct senum {
  void* const* vt;
  long ref;
  int n, pos;
  void** items;
};
static void* const sfold_vtbl[22];
static void* const senum_vtbl[7];

static struct sfold* sfold_new(int kind, const wchar16* path) {
  struct sfold* f = (struct sfold*)wzalloc(sizeof(*f));
  int n;
  if (!f) return 0;
  f->vt = sfold_vtbl;
  f->ref = 1;
  f->kind = kind;
  if (path) {
    n = (int)wstrlen16(path);
    if (n > 260) n = 260;
    memcpy(f->path, path, (size_t)n * 2);
    f->path[n] = 0;
  }
  return f;
}
static int iid_is(const void* iid, uint32_t d1) { return iid && *(const uint32_t*)iid == d1; }

static WINAPI long sf_QueryInterface(struct sfold* s, const void* iid, void** out) {
  shdbg("SHDBG QI ", iid ? *(const uint32_t*)iid : 0, 0);
  if (!out) return E_INVALIDARG_;
  *out = 0;
  /* IUnknown 00000000, IShellFolder 000214E6, IShellFolder2 93F2F68C */
  if (iid_is(iid, 0) || iid_is(iid, 0x000214E6u) || iid_is(iid, 0x93F2F68Cu)) {
    s->ref++;
    *out = s;
    return S_OK_;
  }
  return E_NOINTERFACE_;
}
static WINAPI DWORD sf_AddRef(struct sfold* s) { return (DWORD)++s->ref; }
static WINAPI DWORD sf_Release(struct sfold* s) {
  long r = --s->ref;
  if (r <= 0) k_free(s);
  return (DWORD)(r < 0 ? 0 : r);
}
static WINAPI long sf_ParseDisplayName(struct sfold* s, HANDLE w, void* bc, const wchar16* name, DWORD* eaten,
                                       void** pidl, DWORD* attr) {
  (void)s;
  (void)w;
  (void)bc;
  if (!pidl) return E_INVALIDARG_;
  *pidl = 0;
  if (!name) return E_INVALIDARG_;
  if (eaten) *eaten = (DWORD)wstrlen16(name);
  if (name[0] == ':' && name[1] == ':') *pidl = pidl_new(PI_COMPUTER, 0, 0);
  else *pidl = pidl_from_path(name);
  if (attr) *attr &= attrs_of(name[0] == ':' ? PI_COMPUTER : PI_PATH, name);
  return *pidl ? S_OK_ : E_FAIL_;
}

/* lista os filhos da pasta s (PIDLs relativos de um item) */
static void en_add(struct senum* e, int* cap, void* item) {
  if (!item) return;
  if (e->n >= *cap) {
    int nc = *cap ? *cap * 2 : 32;
    void** ni = (void**)wzalloc(sizeof(void*) * (size_t)nc);
    if (!ni) {
      wheap_free(item);
      return;
    }
    if (e->items) {
      memcpy(ni, e->items, sizeof(void*) * (size_t)e->n);
      k_free(e->items);
    }
    e->items = ni;
    *cap = nc;
  }
  e->items[e->n++] = item;
}
static void en_dir(struct senum* e, int* cap, const wchar16* dir, DWORD flags) {
  typedef HANDLE(WINAPI * ff_fn)(const wchar16*, void*);
  typedef BOOL(WINAPI * fn_fn)(HANDLE, void*);
  typedef BOOL(WINAPI * fc_fn)(HANDLE);
  ff_fn ff = (ff_fn)builtin_lookup("FindFirstFileW");
  fn_fn fn = (fn_fn)builtin_lookup("FindNextFileW");
  fc_fn fc = (fc_fn)builtin_lookup("FindClose");
  uint8_t fd[600]; /* WIN32_FIND_DATAW: atributos em 0, nome em 44 */
  wchar16 pat[270], full[270];
  int n = (int)wstrlen16(dir), k;
  HANDLE h;
  if (!ff || !fn || !fc || n > 255) return;
  memcpy(pat, dir, (size_t)n * 2);
  if (n && pat[n - 1] != '\\') pat[n++] = '\\';
  pat[n] = '*';
  pat[n + 1] = 0;
  h = ff(pat, fd);
  if (h == (HANDLE)(intptr_t)-1 || !h) return;
  do {
    DWORD a = *(const DWORD*)fd;
    const wchar16* nm = (const wchar16*)(fd + 44);
    int isdir = (a & 0x10) != 0, ln = (int)wstrlen16(nm);
    if (nm[0] == '.' && (!nm[1] || (nm[1] == '.' && !nm[2]))) continue;
    if ((a & 2) && !(flags & 0x80)) continue; /* oculto sem SHCONTF_INCLUDEHIDDEN */
    if (isdir ? !(flags & 0x20) : !(flags & 0x40)) continue;
    if (n + ln > 260) continue;
    memcpy(full, pat, (size_t)n * 2);
    for (k = 0; k <= ln; k++) full[n + k] = nm[k];
    en_add(e, cap, pidl_new(PI_PATH, 0, full));
  } while (fn(h, fd));
  fc(h);
}
static WINAPI long sf_EnumObjects(struct sfold* s, HANDLE w, DWORD flags, void** out) {
  shdbg("SHDBG EnumObjects kind/flags ", ((uint64_t)s->kind << 32) | flags, s->path);
  struct senum* e;
  int cap = 0;
  (void)w;
  if (!out) return E_INVALIDARG_;
  *out = 0;
  e = (struct senum*)wzalloc(sizeof(*e));
  if (!e) return (long)0x8007000E;
  e->vt = senum_vtbl;
  e->ref = 1;
  if (s->kind == 0) {
    wchar16 desk[260];
    if (flags & 0x20) en_add(e, &cap, pidl_new(PI_COMPUTER, 0, 0));
    if (pidl_path("\0\0", desk, 260)) en_dir(e, &cap, desk, flags);
  } else if (s->kind == PI_COMPUTER) {
    typedef DWORD(WINAPI * gld)(void);
    gld f = (gld)builtin_lookup("GetLogicalDrives");
    DWORD m = f ? f() : (1u << 3);
    int i;
    if (flags & 0x20)
      for (i = 0; i < 26; i++)
        if (m & (1u << i)) {
          wchar16 r[4] = {(wchar16)('A' + i), ':', '\\', 0};
          en_add(e, &cap, pidl_new(PI_PATH, 0, r));
        }
  } else {
    en_dir(e, &cap, s->path, flags);
  }
  *out = e;
  return S_OK_;
}
static WINAPI long sf_BindToObject(struct sfold* s, const void* pidl, void* bc, const void* iid, void** out) {
  shdbg("SHDBG BindToObject iid ", iid ? *(const uint32_t*)iid : 0, 0);
  const wchar16* path;
  int kind = pidl_kind(pidl, &path);
  struct sfold* f;
  (void)s;
  (void)bc;
  if (!out) return E_INVALIDARG_;
  *out = 0;
  if (kind < 0) return E_INVALIDARG_;
  if (!(iid_is(iid, 0x000214E6u) || iid_is(iid, 0x93F2F68Cu) || iid_is(iid, 0))) return E_NOINTERFACE_;
  f = sfold_new(kind, path);
  if (!f) return (long)0x8007000E;
  *out = f;
  return S_OK_;
}
static WINAPI long sf_NotImpl(void) {
  shdbg("SHDBG metodo nao implementado", 0, 0); return E_NOTIMPL_; }
static WINAPI long sf_GetDisplayNameOf(struct sfold* s, const void* pidl, DWORD flags, uint8_t* strret) {
  shdbg("SHDBG GetDisplayNameOf flags ", flags, 0);
  wchar16 nm[262];
  wchar16* d;
  size_t n;
  (void)s;
  if (!strret) return E_INVALIDARG_;
  item_name(pidl, nm, 262, flags);
  n = wstrlen16(nm);
  d = (wchar16*)wheap_alloc((n + 1) * 2);
  if (!d) return (long)0x8007000E;
  memcpy(d, nm, (n + 1) * 2);
  *(uint32_t*)strret = 0; /* STRRET_WSTR */
  memcpy(strret + 8, &d, sizeof(d));
  return S_OK_;
}
static WINAPI long sf_GetAttributesOf(struct sfold* s, DWORD n, const void** pidls, DWORD* attr) {
  shdbg("SHDBG GetAttributesOf n/attr ", ((uint64_t)n << 32) | (attr ? *attr : 0), 0);
  DWORD a = 0xFFFFFFFFu, i;
  (void)s;
  if (!attr) return E_INVALIDARG_;
  for (i = 0; i < n && pidls; i++) {
    const wchar16* path;
    int kind = pidl_kind(pidls[i], &path);
    a &= attrs_of(kind, path);
  }
  if (!n) a = attrs_of(s->kind, s->path);
  *attr &= a;
  return S_OK_;
}
static WINAPI long sf_CompareIDs(struct sfold* s, intptr_t lp, const void* a, const void* b) {
  wchar16 na[262], nb[262];
  int ka = pidl_kind(a, 0), kb = pidl_kind(b, 0), r = 0, i;
  (void)s;
  (void)lp;
  if (ka != kb) r = ka < kb ? -1 : 1;
  else {
    item_name(a, na, 262, 0x8000);
    item_name(b, nb, 262, 0x8000);
    for (i = 0; !r; i++) {
      wchar16 x = na[i] >= 'a' && na[i] <= 'z' ? (wchar16)(na[i] - 32) : na[i];
      wchar16 y = nb[i] >= 'a' && nb[i] <= 'z' ? (wchar16)(nb[i] - 32) : nb[i];
      if (x != y) r = x < y ? -1 : 1;
      if (!na[i] || !nb[i]) break;
    }
  }
  return (long)(uint16_t)(int16_t)r;
}
static void* const sfold_vtbl[22] = {
    (void*)sf_QueryInterface, (void*)sf_AddRef,        (void*)sf_Release,        (void*)sf_ParseDisplayName,
    (void*)sf_EnumObjects,    (void*)sf_BindToObject,  (void*)sf_NotImpl,        (void*)sf_CompareIDs,
    (void*)sf_NotImpl,        (void*)sf_GetAttributesOf, (void*)sf_NotImpl,      (void*)sf_GetDisplayNameOf,
    (void*)sf_NotImpl,        (void*)sf_NotImpl,       (void*)sf_NotImpl,        (void*)sf_NotImpl,
    (void*)sf_NotImpl,        (void*)sf_NotImpl,       (void*)sf_NotImpl,        (void*)sf_NotImpl,
    (void*)sf_NotImpl,        (void*)sf_NotImpl};

static WINAPI long en_QueryInterface(struct senum* e, const void* iid, void** out) {
  if (!out) return E_INVALIDARG_;
  *out = 0;
  if (iid_is(iid, 0) || iid_is(iid, 0x000214F2u)) { /* IEnumIDList */
    e->ref++;
    *out = e;
    return S_OK_;
  }
  return E_NOINTERFACE_;
}
static WINAPI DWORD en_AddRef(struct senum* e) { return (DWORD)++e->ref; }
static WINAPI DWORD en_Release(struct senum* e) {
  long r = --e->ref;
  if (r <= 0) {
    int i;
    for (i = e->pos; i < e->n; i++) wheap_free(e->items[i]); /* os entregues sao de quem pediu */
    k_free(e->items);
    k_free(e);
  }
  return (DWORD)(r < 0 ? 0 : r);
}
static WINAPI long en_Next(struct senum* e, DWORD want, void** out, DWORD* got) {
  DWORD k = 0;
  if (!out) return E_INVALIDARG_;
  while (k < want && e->pos < e->n) out[k++] = e->items[e->pos++];
  if (got) *got = k;
  return k == want ? S_OK_ : S_FALSE_;
}
static WINAPI long en_Skip(struct senum* e, DWORD n) {
  while (n-- && e->pos < e->n) wheap_free(e->items[e->pos++]);
  return e->pos < e->n ? S_OK_ : S_FALSE_;
}
static WINAPI long en_Reset(struct senum* e) {
  (void)e;
  return S_OK_; /* os ja entregues nao voltam */
}
static void* const senum_vtbl[7] = {(void*)en_QueryInterface, (void*)en_AddRef, (void*)en_Release, (void*)en_Next,
                                    (void*)en_Skip,           (void*)en_Reset,  (void*)sf_NotImpl};

static WINAPI long SHGetDesktopFolder(void** out) {
  if (!out) return E_INVALIDARG_;
  *out = sfold_new(0, 0);
  return *out ? S_OK_ : (long)0x8007000E;
}
#endif

/* "Pasta de arquivos", "Aplicativo", "Documento de texto", "Imagem PNG",
 * "Arquivo XYZ" (os nomes do Explorer do SODOS) */
static void type_name(int isdir, const wchar16* path, wchar16* out, int max) {
  static const struct {
    const char* ext;
    const char* name;
  } known[] = {{"EXE", "Aplicativo"},          {"COM", "Aplicativo"},       {"BAT", "Arquivo em lotes"},
               {"DLL", "Extens\xE3o de aplicativo"}, {"TXT", "Documento de texto"}, {"LOG", "Documento de texto"},
               {"ZIP", "Pasta compactada"},    {"HTM", "Documento HTML"}, {"HTML", "Documento HTML"},
               {"JPG", "Imagem JPEG"},         {"JPEG", "Imagem JPEG"},   {"PNG", "Imagem PNG"},
               {"BMP", "Imagem BMP"},          {"GIF", "Imagem GIF"},     {"ICO", "\xCD" "cone"},
               {"PDF", "Documento PDF"},       {"INI", "Configura\xE7\xF5" "es"}, {0, 0}};
  char ext[12], buf[80];
  const char* nm = 0;
  int n = 0, i, k;
  const wchar16* dot = 0;
  const wchar16* s;
  if (isdir) {
    nm = "Pasta de arquivos";
  } else {
    for (s = path; s && *s; s++) {
      if (*s == '\\') dot = 0;
      else if (*s == '.') dot = s + 1;
    }
    if (dot)
      for (; dot[n] && n < 10; n++) ext[n] = (char)(dot[n] >= 'a' && dot[n] <= 'z' ? dot[n] - 32 : (dot[n] < 128 ? dot[n] : '_'));
    ext[n] = 0;
    for (i = 0; known[i].ext && !nm; i++)
      if (!strcmp(known[i].ext, ext)) nm = known[i].name;
    if (!nm) {
      strcpy(buf, n ? "Arquivo " : "Arquivo");
      strcat(buf, ext);
      nm = buf;
    }
  }
  for (k = 0; nm[k] && k < max - 1; k++) out[k] = (wchar16)(unsigned char)nm[k]; /* Latin-1 */
  out[k] = 0;
}

/* SHFILEINFOW: hIcon, iIcon, atributos, nome (260), tipo (80) */
struct shfi {
  HANDLE icon;
  int iicon;
  DWORD attr;
  wchar16 name[260];
  wchar16 type[80];
};
static WINAPI uintptr_t SHGetFileInfoW(const wchar16* path, DWORD fattr, struct shfi* info, DWORD n, DWORD fl) {
  if (fl != 0x4411) shdbg("SHDBG SHGetFileInfo fl ", fl, (fl & 8) ? 0 : path);
  const wchar16* p = 0;
  int kind = PI_PATH;
  (void)fattr;
  if (info && n >= sizeof(*info)) memset(info, 0, sizeof(*info));
  if (fl & 0x8) { /* SHGFI_PIDL */
    kind = pidl_kind(path, &p);
    if (kind < 0) return 0;
  } else {
    p = path;
    if (!p) return 0;
  }
  if (info && n >= sizeof(*info)) {
    if (fl & 0x200) { /* SHGFI_DISPLAYNAME */
      if (kind == PI_PATH && p) path_display(p, info->name, 260, 0);
      else if (fl & 0x8) item_name(path, info->name, 260, 0);
    }
    if (fl & 0x400) { /* SHGFI_TYPENAME: pasta, ou o tipo pela extensao (como o Explorer do SODOS) */
      int isdir;
      if (kind != PI_PATH) isdir = 1;
      else if (fl & 0x10) isdir = (fattr & 0x10) != 0; /* SHGFI_USEFILEATTRIBUTES: o atributo dado */
      else isdir = (attrs_of(PI_PATH, p) & SFGAO_FOLDER) != 0;
      type_name(isdir, p, info->type, 80);
    }
    if (fl & 0x800) info->attr = kind == PI_PATH ? 0 : SFGAO_FOLDER | SFGAO_HASSUBFOLDER; /* SHGFI_ATTRIBUTES */
    if ((fl & 0x800) && kind == PI_PATH && p) info->attr = attrs_of(PI_PATH, p);
  }
  if (fl & 0x4000) { /* SHGFI_SYSICONINDEX: a lista de icones do sistema (vazia, uma por processo) */
    typedef HANDLE(WINAPI * ilc)(int, int, DWORD, int, int);
    static HANDLE il[2];
    static uint32_t il_kpid;
    int small = (fl & 1) != 0;
    if (il_kpid != wp()->kpid) {
      il[0] = il[1] = 0;
      il_kpid = wp()->kpid;
    }
    if (!il[small]) {
      ilc f = (ilc)builtin_lookup("ImageList_Create");
      il[small] = f ? f(small ? 16 : 32, small ? 16 : 32, 0x21, 1, 1) : 0;
    }
    return (uintptr_t)il[small];
  }
  return 1;
}
/* Nomes longos inteiros (k_dir_long) no heap: 128 k_direntl na pilha seriam
 * 34 KB por nivel. Lista de novo ate esvaziar (antes parava em 128). */
static void delete_tree(const char* path) {
  struct k_direntl* ents = (struct k_direntl*)k_malloc(sizeof(struct k_direntl) * 128);
  int n, i, rounds = 0, gone;
  if (!ents) return;
  n = k_dir_long(path, ents, 128);
  if (n < 0) {
    k_free(ents);
    k_fdelete(path);
    return;
  }
  while (n > 0 && rounds++ < 512) {
    gone = 0;
    for (i = 0; i < n; i++) {
      char sub[300];
      strcpy(sub, path);
      strcat(sub, "\\");
      strncat(sub, ents[i].name, sizeof(sub) - strlen(sub) - 1);
      if (ents[i].dir) {
        delete_tree(sub);
        gone++;
      } else if (k_fdelete(sub) >= 0) {
        gone++;
      }
    }
    if (!gone) break;
    n = k_dir_long(path, ents, 128);
  }
  k_free(ents);
  k_rmdir(path);
}
struct shfileop {
  HANDLE hwnd;
  uint32_t func;
  const wchar16* from;
  const wchar16* to;
  uint16_t flags;
  BOOL aborted;
  void* mappings;
  const wchar16* title;
};
static WINAPI int SHFileOperationW(struct shfileop* op) {
  const wchar16* p;
  if (!op || !op->from) return 2;
  for (p = op->from; *p; p += wstrlen16(p) + 1) {
    char path[300];
    wpath16(p, path, (int)sizeof(path));
    if (op->func == 3) { /* FO_DELETE */
      delete_tree(path);
    } else {
      typedef BOOL (WINAPI * mv_fn)(const wchar16*, const wchar16*, DWORD);
      typedef BOOL (WINAPI * cp_fn)(const wchar16*, const wchar16*, BOOL);
      if (op->func == 1) { /* FO_MOVE */
        mv_fn f = (mv_fn)builtin_lookup("MoveFileExW");
        if (f) f(p, op->to, 1);
      } else if (op->func == 2) { /* FO_COPY */
        cp_fn f = (cp_fn)builtin_lookup("CopyFileW");
        if (f) f(p, op->to, 0);
      }
    }
  }
  op->aborted = 0;
  return 0;
}
static WINAPI void SHChangeNotify(long ev, DWORD fl, const void* a, const void* b) {
  (void)ev; (void)fl; (void)a; (void)b;
}
static WINAPI long SHAutoComplete(HANDLE h, DWORD fl) {
  (void)h;
  (void)fl;
  return 0;
}
static WINAPI void* SHCreateItemFromParsingName_stub(void) { return 0; }

/* IMalloc: o "alocador da shell" */
static WINAPI long im_qi(void* self, const void* iid, void** out) {
  (void)iid;
  *out = self;
  return 0;
}
static WINAPI DWORD im_ref(void* self) {
  (void)self;
  return 1;
}
static WINAPI void* im_alloc(void* self, size_t n) {
  (void)self;
  return wheap_alloc(n);
}
static WINAPI void* im_realloc(void* self, void* p, size_t n) {
  (void)self;
  return wheap_realloc(p, n);
}
static WINAPI void im_free(void* self, void* p) {
  (void)self;
  wheap_free(p);
}
static WINAPI size_t im_size(void* self, void* p) {
  (void)self;
  return wheap_size(p);
}
static WINAPI int im_did(void* self, void* p) {
  (void)self;
  (void)p;
  return -1;
}
static WINAPI void im_min(void* self) { (void)self; }
static void* const imalloc_vtbl[] = {(void*)im_qi,   (void*)im_ref,  (void*)im_ref, (void*)im_alloc, (void*)im_realloc,
                                     (void*)im_free, (void*)im_size, (void*)im_did, (void*)im_min};
static const void* const imalloc_obj = imalloc_vtbl;
static WINAPI long SHGetMalloc(void** out) {
  *out = (void*)&imalloc_obj;
  return 0;
}
static WINAPI long CoGetMalloc(DWORD ctx, void** out) {
  (void)ctx;
  return SHGetMalloc(out);
}

/* ---------- ole32 / comctl32 ---------- */
long wcom_init(DWORD fl); /* sys.c: apartamento da thread no TEB */
void wcom_uninit(void);
static WINAPI long OleInitialize(void* r) {
  (void)r;
  return wcom_init(2); /* OLE e sempre STA */
}
static WINAPI void OleUninitialize(void) { wcom_uninit(); }
/* CreateStreamOnHGlobal: uimisc.c (o GDI+ de imagens le dele) */
static WINAPI BOOL InitCommonControlsEx(const void* p) {
  (void)p;
  return 1;
}
static WINAPI void InitCommonControls(void) {}
/* DLLVERSIONINFO(2): cbSize, major, minor, build, plataforma [, flags, ull].
 * 6.10 = o comctl32 v6 (Windows 7+); vale tambem para o shell32 (6.x desde o
 * XP). Sem ele o "devolve 0" deixava a versao zerada e o wxWidgets (o
 * FlameRobin) avisava "doesn't use a correct manifest ... Common Controls
 * Library v6" ao abrir. */
static WINAPI long DllGetVersion(DWORD* v) {
  if (!v || (v[0] != 20 && v[0] != 32)) return (long)0x80070057; /* E_INVALIDARG */
  v[1] = 6;
  v[2] = 10;
  v[3] = 7601;
  v[4] = 2; /* DLLVER_PLATFORM_NT */
  if (v[0] == 32) {
    v[5] = 0;
    *(uint64_t*)(v + 6) = ((uint64_t)6 << 48) | ((uint64_t)10 << 32) | ((uint64_t)7601 << 16);
  }
  return 0;
}

#define S(n) {#n, (void*)n}
const struct wine_sym shell_syms[] = {
    S(CompareStringW), S(CompareStringEx), S(CompareStringOrdinal), S(LCMapStringW), S(LCMapStringEx), S(FoldStringW),
    S(GetStringTypeW), S(GetStringTypeExW), S(GetCPInfo), S(IsDBCSLeadByte), S(IsDBCSLeadByteEx), S(GetLocaleInfoW),
    S(GetLocaleInfoEx), S(GetThreadLocale), S(GetSystemDefaultLCID), S(GetSystemDefaultLangID),
    S(GetUserDefaultLangID), S(GetSystemDefaultUILanguage), S(IsValidLocale), S(GetDateFormatW), S(GetTimeFormatW),
    S(GetDateFormatEx), S(GetTimeFormatEx), S(EnumDateFormatsW), S(EnumDateFormatsExW), S(EnumDateFormatsExEx), S(EnumTimeFormatsW), S(EnumTimeFormatsEx), S(GetNumberFormatW), S(SystemTimeToTzSpecificLocalTime),
    S(TzSpecificLocalTimeToSystemTime), S(InitializeConditionVariable), S(WakeConditionVariable),
    S(WakeAllConditionVariable), S(SleepConditionVariableSRW), S(SleepConditionVariableCS), S(AcquireSRWLockShared),
    S(ReleaseSRWLockShared), S(TryAcquireSRWLockExclusive), S(InitOnceExecuteOnce), S(RtlPcToFileHeader),
    S(SetThreadExecutionState), S(InitializeSecurityDescriptor), S(SetSecurityDescriptorDacl), S(SetEntriesInAclW),
    S(SetNamedSecurityInfoW), S(SHGetSpecialFolderLocation), S(SHCloneSpecialIDList), S(ILFree), S(ILGetSize), S(ILClone), S(ILFindLastID), S(ILCombine), S(ILRemoveLastID), S(ILIsEqual), S(SHGetFileInfoW), S(SHBrowseForFolderW), S(SHGetPathFromIDListW), S(SHFileOperationW),
    S(SHChangeNotify), S(SHAutoComplete), S(SHGetMalloc), S(CoGetMalloc), S(OleInitialize), S(OleUninitialize),
    S(InitCommonControlsEx), S(InitCommonControls), S(DllGetVersion),
    {"SHCreateItemFromParsingName", (void*)SHCreateItemFromParsingName_stub},
    
#ifndef __i386__
    S(SHGetDesktopFolder),
#endif
    {0, 0}};
