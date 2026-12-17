/*
 * misc.c - Funcoes avulsas de kernel32, ntdll, winhttp, psapi, userenv...
 * Respostas fixas de um Windows 10 parado: um processador, um usuario, sem
 * proxy, sem outros processos.
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"

#define H_STDOUT ((HANDLE)(uintptr_t)0x14) /* como no file.c e no k32.c */
#define H_STDERR ((HANDLE)(uintptr_t)0x18)

uint64_t wfiletime_now(void);
const char* wine_dir(const char* rel);

static DWORD put16(const char* s, wchar16* buf, DWORD n) {
  int len = wutf8_to_16(s, -1, 0, 0);
  if (!buf || (DWORD)len + 1 > n) return (DWORD)len + 1;
  wutf8_to_16(s, -1, buf, len);
  buf[len] = 0;
  return (DWORD)len;
}

/* ---------- tempo ---------- */
struct systemtime {
  uint16_t year, month, dow, day, hour, minute, second, ms;
};
static void ft_to_st(uint64_t ft, struct systemtime* st) {
  uint64_t secs = ft / 10000000ull, days = secs / 86400ull;
  uint32_t rem = (uint32_t)(secs % 86400ull);
  /* dias desde 1601-01-01 -> data civil */
  int64_t z = (int64_t)days - 134774 + 719468; /* 134774 = dias de 1601 a 1970 */
  int64_t era = z / 146097;
  uint32_t doe = (uint32_t)(z - era * 146097);
  uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  uint32_t mp = (5 * doy + 2) / 153;
  uint32_t d = doy - (153 * mp + 2) / 5 + 1;
  uint32_t m = mp < 10 ? mp + 3 : mp - 9;
  st->year = (uint16_t)(yoe + era * 400 + (m <= 2));
  st->month = (uint16_t)m;
  st->day = (uint16_t)d;
  st->dow = (uint16_t)((days + 1) % 7); /* 1601-01-01 foi segunda */
  st->hour = (uint16_t)(rem / 3600);
  st->minute = (uint16_t)(rem / 60 % 60);
  st->second = (uint16_t)(rem % 60);
  st->ms = (uint16_t)(ft / 10000ull % 1000);
}
/* hora local - UTC em FILETIME (100 ns), do SET FUSO (k32.c); 0 sem ele */
static int64_t tz_ft_off(void) { return (int64_t)wtz_offset_min() * 600000000ll; }
static WINAPI void GetSystemTime(struct systemtime* st) { ft_to_st(wfiletime_now(), st); }
static WINAPI void GetLocalTime(struct systemtime* st) { ft_to_st(wfiletime_now() + (uint64_t)tz_ft_off(), st); }
static WINAPI BOOL FileTimeToSystemTime(const uint64_t* ft, struct systemtime* st) {
  ft_to_st(*ft, st);
  return 1;
}
static WINAPI BOOL SystemTimeToFileTime(const struct systemtime* st, uint64_t* ft) {
  int y = st->year;
  unsigned m = st->month, d = st->day;
  int era;
  unsigned yoe, doy, doe;
  int64_t days;
  y -= m <= 2;
  era = (y >= 0 ? y : y - 399) / 400;
  yoe = (unsigned)(y - era * 400);
  doy = (153 * (m + (m > 2 ? (unsigned)-3 : 9)) + 2) / 5 + d - 1;
  doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  days = (int64_t)era * 146097 + (int64_t)doe - 719468 + 134774;
  *ft = ((uint64_t)days * 86400ull + st->hour * 3600u + st->minute * 60u + st->second) * 10000000ull +
        (uint64_t)st->ms * 10000ull;
  return 1;
}
static WINAPI BOOL FileTimeToLocalFileTime(const uint64_t* a, uint64_t* b) {
  *b = *a + (uint64_t)tz_ft_off();
  return 1;
}
/* "UTC" ou, com SET FUSO=-3, "UTC-03:00" */
static void tz_name(wchar16* o, int off) {
  static const char hx[] = "0123456789";
  int a = off < 0 ? -off : off, i = 0;
  o[i++] = 'U';
  o[i++] = 'T';
  o[i++] = 'C';
  if (off) {
    o[i++] = off < 0 ? '-' : '+';
    o[i++] = hx[a / 600 % 10];
    o[i++] = hx[a / 60 % 10];
    o[i++] = ':';
    o[i++] = hx[a % 60 / 10];
    o[i++] = hx[a % 60 % 10];
  }
  o[i] = 0;
}
/* Fuso: o do SET FUSO, sem horario de verao; sem FUSO, UTC (o relogio do PC
 * vale como UTC). Bias = UTC - hora local, em minutos. */
static WINAPI DWORD GetTimeZoneInformation(uint8_t* tz) {
  int off = wtz_offset_min();
  int32_t bias = -off;
  memset(tz, 0, 172);
  memcpy(tz, &bias, 4);
  tz_name((wchar16*)(tz + 4), off);           /* StandardName */
  tz_name((wchar16*)(tz + 4 + 64 + 16 + 4), off); /* DaylightName */
  return 0; /* TIME_ZONE_ID_UNKNOWN */
}
/* O mesmo fuso para qualquer ano (sem horario de verao: StandardDate e
 * DaylightDate zerados). O chrono do Rust (WordCraft) pede o do ano corrente;
 * sem ela (stub que devolvia 0) o Local::now() dava "No such local time" e o
 * programa fechava logo na partida. O dtzi (fuso pedido) e ignorado. */
static WINAPI BOOL GetTimeZoneInformationForYear(uint16_t year, const void* dtzi, uint8_t* tz) {
  (void)year;
  (void)dtzi;
  if (!tz) return 0;
  GetTimeZoneInformation(tz);
  return 1;
}
static WINAPI DWORD GetDynamicTimeZoneInformation(uint8_t* tz) {
  memset(tz, 0, 432);
  GetTimeZoneInformation(tz);
  if (wtz_offset_min()) {
    /* Com nome de chave e horario de verao desligado, o ICU (Chromium, V8,
     * Bun: uprv_detectWindowsTimeZone) usa so o Bias: Etc/GMT+3. */
    tz_name((wchar16*)(tz + 172), wtz_offset_min()); /* TimeZoneKeyName */
    tz[428] = 1;                                      /* DynamicDaylightTimeDisabled */
  }
  return 0;
}

/* ---------- processo ---------- */
static WINAPI DWORD GetProcessId(HANDLE h) {
  struct wobj* o = wh_get(h, OBJ_PROCESS);
  if (o && o->u2) return (DWORD)o->u2; /* filho: pid gravado quando ele comecou */
  return wp()->pid;
}
static WINAPI HANDLE OpenProcess(DWORD acc, BOOL inh, DWORD pid) {
  (void)acc;
  (void)inh;
  if (pid == wp()->pid || pid == 0x100) return wh_self_process();
  wset_lasterr(ERROR_INVALID_PARAMETER);
  return 0;
}
static WINAPI BOOL ProcessIdToSessionId(DWORD pid, DWORD* sid) {
  (void)pid;
  *sid = 1;
  return 1;
}
static WINAPI DWORD WTSGetActiveConsoleSessionId(void) { return 1; }
static WINAPI BOOL QueryFullProcessImageNameW(HANDLE h, DWORD fl, wchar16* buf, DWORD* n) {
  struct wproc* p = wp();
  DWORD len;
  (void)h;
  (void)fl;
  len = put16(p->exe ? p->exe->path : "", buf, *n);
  if (len + 1 > *n) {
    wset_lasterr(ERROR_INSUFFICIENT_BUFFER);
    return 0;
  }
  *n = len;
  return 1;
}
static WINAPI DWORD GetActiveProcessorCount(uint16_t g) {
  (void)g;
  return (DWORD)wcpu_count();
}
static WINAPI DWORD GetMaximumProcessorCount(uint16_t g) {
  (void)g;
  return (DWORD)wcpu_count();
}
static WINAPI DWORD GetPriorityClass(HANDLE h) {
  (void)h;
  return 0x20;
}
static WINAPI BOOL GetProcessTimes(HANDLE h, uint64_t* c, uint64_t* e, uint64_t* k, uint64_t* u) {
  (void)h;
  if (c) *c = wfiletime_now();
  if (e) *e = 0;
  if (k) *k = 0;
  if (u) *u = (uint64_t)k_ms() * 10000ull;
  return 1;
}
static WINAPI BOOL SetDefaultDllDirectories(DWORD f) {
  (void)f;
  return 1;
}
static WINAPI void* AddDllDirectory(const wchar16* d) {
  (void)d;
  return (void*)1;
}
static WINAPI BOOL SetDllDirectoryW(const wchar16* d) {
  (void)d;
  return 1;
}
/* Idiomas: "en-US" (lista MULTI_SZ). */
static WINAPI BOOL GetUserPreferredUILanguages(DWORD fl, DWORD* num, wchar16* buf, DWORD* n) {
  static const wchar16 en[] = {'e', 'n', '-', 'U', 'S', 0, 0};
  (void)fl;
  if (num) *num = 1;
  if (!buf || *n < 7) {
    *n = 7;
    if (buf) wset_lasterr(ERROR_INSUFFICIENT_BUFFER);
    return buf == 0;
  }
  memcpy(buf, en, sizeof(en));
  *n = 7;
  return 1;
}
static WINAPI uint16_t GetUserDefaultUILanguage(void) { return 0x0409; }
static WINAPI DWORD GetUserDefaultLCID(void) { return 0x0409; }
static WINAPI int GetUserDefaultLocaleName(wchar16* buf, int n) { return (int)put16("en-US", buf, (DWORD)n) + 1; }
static WINAPI DWORD GetTempPath2W(DWORD n, wchar16* buf) {
  char p[200];
  strcpy(p, wine_dir("TEMP"));
  strcat(p, "\\");
  return put16(p, buf, n);
}
static WINAPI DWORD GetShortPathNameW(const wchar16* s, wchar16* buf, DWORD n) {
  DWORD len = (DWORD)wstrlen16(s);
  if (len + 1 > n) return len + 1;
  memcpy(buf, s, (len + 1) * 2);
  return len;
}
/* 80x25, sem rolagem e sem cursor: a saida do WINE e um fluxo de texto. A
 * libuv so trata a saida como console se isto responder. */
static WINAPI BOOL GetConsoleScreenBufferInfo(HANDLE h, void* info) {
  static const int16_t v[11] = {80, 25, 0, 0, 7, 0, 0, 79, 24, 80, 25};
  if (!info || (h != H_STDOUT && h != H_STDERR)) {
    wset_lasterr(ERROR_INVALID_HANDLE);
    return 0;
  }
  memcpy(info, v, sizeof(v));
  return 1;
}
static WINAPI BOOL SetConsoleCP(DWORD cp) {
  (void)cp;
  return 1;
}
static WINAPI HANDLE GetConsoleWindow(void) { return 0; }
static WINAPI BOOL AttachConsole(DWORD pid) {
  (void)pid;
  return 1;
}
static WINAPI BOOL AllocConsole(void) { return 1; }
static WINAPI BOOL FreeConsole(void) { return 1; }
static WINAPI BOOL SetStdHandle(DWORD which, HANDLE h) {
  if (which >= (DWORD)-12) wp()->std[(DWORD)-10 - which] = h; /* GetStdHandle passa a devolver */
  return 1;
}

/* ---------- recursos (.rsrc) ---------- */
static WINAPI HANDLE FindResourceW(HANDLE mod, const wchar16* name, const wchar16* type) {
  struct wmod* m = pe_from_handle(mod);
  uint32_t size = 0;
  const uint8_t* e = m ? pe_find_resource(m, (uintptr_t)type, (uintptr_t)name, &size) : 0;
  if (!e) wset_lasterr(1814); /* ERROR_RESOURCE_NAME_NOT_FOUND */
  return (HANDLE)e;
}
static WINAPI HANDLE LoadResource(HANDLE mod, HANDLE res) {
  struct wmod* m = pe_from_handle(mod);
  const uint32_t* e = (const uint32_t*)res; /* IMAGE_RESOURCE_DATA_ENTRY */
  if (!m || !e) return 0;
  return m->base + e[0];
}
static WINAPI void* LockResource(HANDLE h) { return h; }
static WINAPI DWORD SizeofResource(HANDLE mod, HANDLE res) {
  (void)mod;
  return res ? ((const uint32_t*)res)[1] : 0;
}

/* ---------- ntdll ---------- */
struct ustr {
  uint16_t len, max;
  wchar16* buf;
};
static WINAPI void RtlInitUnicodeString(struct ustr* u, const wchar16* s) {
  size_t n = s ? wstrlen16(s) : 0;
  u->len = (uint16_t)(n * 2);
  u->max = (uint16_t)(s ? n * 2 + 2 : 0);
  u->buf = (wchar16*)s;
}
/* "\Registry\User\<SID>" do usuario sodos (a SID do sec.c). O chrome_elf do
 * Chrome monta com isso o HKCU no registro nativo e devolve a memoria com
 * RtlFreeUnicodeString, que libera no mesmo heap do programa. */
static WINAPI long RtlFormatCurrentUserKeyPath(struct ustr* u) {
  static const char p[] = "\\Registry\\User\\S-1-5-21-1329876819-1464486739-555819301-1000";
  size_t n = sizeof(p) - 1, i;
  wchar16* b;
  if (!u) return (long)0xC000000DL; /* STATUS_INVALID_PARAMETER */
  b = (wchar16*)wheap_alloc((n + 1) * 2);
  if (!b) return (long)0xC0000017L; /* STATUS_NO_MEMORY */
  for (i = 0; i <= n; i++) b[i] = (wchar16)(unsigned char)p[i];
  u->buf = b;
  u->len = (uint16_t)(n * 2);
  u->max = (uint16_t)(n * 2 + 2);
  return 0;
}
static WINAPI void RtlFreeUnicodeString(struct ustr* u) {
  if (!u) return;
  if (u->buf) wheap_free(u->buf);
  u->buf = 0;
  u->len = u->max = 0;
}

/* netapi32: o Chrome pergunta na partida se a maquina esta num dominio ou
 * no Azure AD (base/win/win_util.cc). Resposta: grupo de trabalho WORKGROUP,
 * sem Azure AD. Os buffers vem do heap do programa (NetApiBufferFree). */
static WINAPI DWORD NetGetJoinInformation(const wchar16* server, wchar16** name, DWORD* status) {
  static const char wg[] = "WORKGROUP";
  wchar16* b;
  size_t i;
  (void)server;
  if (!name || !status) return 87; /* ERROR_INVALID_PARAMETER */
  b = (wchar16*)wheap_alloc(sizeof(wg) * 2);
  if (!b) return 8; /* ERROR_NOT_ENOUGH_MEMORY */
  for (i = 0; i < sizeof(wg); i++) b[i] = (wchar16)(unsigned char)wg[i];
  *name = b;
  *status = 2; /* NetSetupWorkgroupName */
  return 0;    /* NERR_Success */
}
static WINAPI DWORD NetApiBufferFree(void* p) {
  if (p) wheap_free(p);
  return 0;
}
static WINAPI long NetGetAadJoinInformation(const wchar16* tenant, void** info) {
  (void)tenant;
  if (info) *info = 0; /* S_OK com NULL: nao esta no Azure AD */
  return 0;
}
static WINAPI void NetFreeAadJoinInformation(void* info) { (void)info; }
static WINAPI DWORD NetUserGetInfo(const wchar16* server, const wchar16* user, DWORD level, uint8_t** buf) {
  (void)server; (void)user; (void)level;
  if (buf) *buf = 0;
  return 2221; /* NERR_UserNotFound */
}
static WINAPI DWORD DsRoleGetPrimaryDomainInformation(const wchar16* server, int level, uint8_t** buf) {
  (void)server; (void)level;
  if (buf) *buf = 0;
  return 50; /* ERROR_NOT_SUPPORTED */
}
static WINAPI void DsRoleFreeMemory(void* p) {
  if (p) wheap_free(p);
}
/* api-ms-win-core-realtime-l1-1-1 (carga atrasada do Chrome): em 100 ns */
static WINAPI void QueryInterruptTimePrecise(uint64_t* t) {
  if (t) *t = wnow_ms() * 10000ull;
}
static WINAPI void QueryInterruptTime(uint64_t* t) {
  if (t) *t = wnow_ms() * 10000ull;
}

/* DLLs que o WINE nao tem, pedidas pela carga atrasada do Chrome (modulo
 * vazio, pe.c pe_load_phantom). Aqui "devolve 0" seria sucesso com a saida
 * sem preencher, entao cada uma falha com o erro que o Chrome ja trata. */
/* pdh.dll: o Chrome mede a CPU (CpuProbeWin) um minuto depois de abrir */
#define PDH_NOT_IMPLEMENTED 0xC0000BD3u
static WINAPI DWORD PdhOpenQueryW(const wchar16* src, uintptr_t user, HANDLE* q) {
  (void)src; (void)user;
  if (q) *q = 0;
  return PDH_NOT_IMPLEMENTED;
}
static WINAPI DWORD PdhAddEnglishCounterW(HANDLE q, const wchar16* path, uintptr_t user, HANDLE* c) {
  (void)q; (void)path; (void)user;
  if (c) *c = 0;
  return PDH_NOT_IMPLEMENTED;
}
static WINAPI DWORD PdhCollectQueryData(HANDLE q) {
  (void)q;
  return PDH_NOT_IMPLEMENTED;
}
static WINAPI DWORD PdhGetFormattedCounterValue(HANDLE c, DWORD fmt, DWORD* type, void* val) {
  (void)c; (void)fmt; (void)type; (void)val;
  return PDH_NOT_IMPLEMENTED;
}
static WINAPI DWORD PdhCloseQuery(HANDLE q) {
  (void)q;
  return 0;
}
static WINAPI DWORD PdhRemoveCounter(HANDLE c) {
  (void)c;
  return 0;
}
/* tbs.dll (TPM): sem TPM */
static WINAPI DWORD Tbsi_GetDeviceInfo(DWORD size, void* info) {
  (void)size; (void)info;
  return 0x8028400Fu; /* TBS_E_TPM_NOT_FOUND */
}
static WINAPI DWORD Tbsip_Submit_Command(void* ctx, DWORD loc, DWORD prio, const uint8_t* cmd, DWORD n, uint8_t* res,
                                         DWORD* rn) {
  (void)ctx; (void)loc; (void)prio; (void)cmd; (void)n; (void)res;
  if (rn) *rn = 0;
  return 0x80284004u; /* TBS_E_INVALID_CONTEXT */
}
/* dhcpcsvc.dll: proxy automatico (WPAD) pelo DHCP. Sem a opcao 252. Os
 * parametros (9, dois arrays por referencia) nao sao lidos. */
static WINAPI DWORD DhcpCApiInitialize(DWORD* ver) {
  if (ver) *ver = 2;
  return 0;
}
static WINAPI DWORD DhcpRequestParams(void) { return 50; /* ERROR_NOT_SUPPORTED */ }
/* urlmon.dll: zonas de seguranca do IE. Um IInternetSecurityManager unico:
 * arquivo local (ou sem esquema) = URLZONE_LOCAL_MACHINE, http/https/ftp =
 * URLZONE_INTERNET, toda acao permitida. O WPF (BitmapImage, recursos)
 * chama MapUrlToZone para cada URI; com E_NOTIMPL o ZLauncher registrava
 * uma excecao por imagem. */
struct ism {
  void** vt;
};
static const uint8_t IID_IUnknown_ism[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};
/* {79eac9ee-baf9-11ce-8c82-00aa004ba90b} */
static const uint8_t IID_ISM[16] = {0xee, 0xc9, 0xea, 0x79, 0xf9, 0xba, 0xce, 0x11, 0x8c, 0x82, 0, 0xaa, 0, 0x4b, 0xa9, 0x0b};
static int url_scheme_is(const wchar16* u, const char* sch) {
  size_t i, n = strlen(sch);
  for (i = 0; i < n; i++) {
    wchar16 c = u[i];
    if (c >= 'A' && c <= 'Z') c = (wchar16)(c + 32);
    if (c != (wchar16)sch[i]) return 0;
  }
  return 1;
}
static DWORD url_zone(const wchar16* u) {
  if (!u) return 0;
  if (url_scheme_is(u, "http:") || url_scheme_is(u, "https:") || url_scheme_is(u, "ftp:")) return 3;
  return 0; /* file:, caminho, pack:... */
}
static WINAPI long ism_qi(struct ism* o, const uint8_t* iid, void** out) {
  if (!out) return (long)0x80004003;
  if (iid && (!memcmp(iid, IID_IUnknown_ism, 16) || !memcmp(iid, IID_ISM, 16))) {
    *out = o;
    return 0;
  }
  *out = 0;
  return (long)0x80004002;
}
static WINAPI DWORD ism_addref(struct ism* o) {
  (void)o;
  return 2;
}
static WINAPI DWORD ism_release(struct ism* o) {
  (void)o;
  return 1;
}
static WINAPI long ism_setsite(struct ism* o, void* site) {
  (void)o; (void)site;
  return 0;
}
static WINAPI long ism_getsite(struct ism* o, void** site) {
  (void)o;
  if (site) *site = 0;
  return 0;
}
static WINAPI long ism_map(struct ism* o, const wchar16* url, DWORD* zone, DWORD fl) {
  (void)o; (void)fl;
  if (!url || !zone) return (long)0x80070057;
  *zone = url_zone(url);
  return 0;
}
/* "esquema:host" + a zona em 4 bytes, como o urlmon */
static WINAPI long ism_secid(struct ism* o, const wchar16* url, uint8_t* id, DWORD* n, uintptr_t res) {
  char b[256];
  size_t k = 0, i = 0;
  DWORD z;
  (void)o; (void)res;
  if (!url || !n) return (long)0x80070057;
  while (url[i] && url[i] != ':' && k < 200) b[k++] = (char)(url[i++] | 0);
  if (url[i] == ':') {
    b[k++] = ':';
    i++;
    while (url[i] == '/') i++;
    while (url[i] && url[i] != '/' && url[i] != '\\' && k < 250) b[k++] = (char)url[i++];
  }
  z = url_zone(url);
  if (!id || *n < k + 4) {
    *n = (DWORD)(k + 4);
    return (long)0x8007007A; /* ERROR_INSUFFICIENT_BUFFER */
  }
  memcpy(id, b, k);
  memcpy(id + k, &z, 4);
  *n = (DWORD)(k + 4);
  return 0;
}
static WINAPI long ism_action(struct ism* o, const wchar16* url, DWORD act, uint8_t* pol, DWORD npol, uint8_t* ctx,
                              DWORD nctx, DWORD fl, DWORD res) {
  (void)o; (void)url; (void)act; (void)ctx; (void)nctx; (void)fl; (void)res;
  if (pol && npol >= 4) memset(pol, 0, 4); /* URLPOLICY_ALLOW */
  return 0;
}
static WINAPI long ism_custom(struct ism* o, const wchar16* url, const void* key, uint8_t** pol, DWORD* npol,
                              uint8_t* ctx, DWORD nctx, DWORD res) {
  (void)o; (void)url; (void)key; (void)ctx; (void)nctx; (void)res;
  if (pol) *pol = 0;
  if (npol) *npol = 0;
  return (long)0x800C0011; /* INET_E_DEFAULT_ACTION */
}
static WINAPI long ism_setmap(struct ism* o, DWORD zone, const wchar16* pat, DWORD fl) {
  (void)o; (void)zone; (void)pat; (void)fl;
  return 0;
}
static WINAPI long ism_getmaps(struct ism* o, DWORD zone, void** en, DWORD fl) {
  (void)o; (void)zone; (void)fl;
  if (en) *en = 0;
  return (long)0x80004001;
}
static void* ism_vt[] = {(void*)ism_qi,     (void*)ism_addref, (void*)ism_release, (void*)ism_setsite,
                         (void*)ism_getsite, (void*)ism_map,    (void*)ism_secid,   (void*)ism_action,
                         (void*)ism_custom,  (void*)ism_setmap, (void*)ism_getmaps};
static struct ism the_ism = {ism_vt};
static WINAPI long CoInternetCreateSecurityManager(void* sp, void** sm, DWORD res) {
  (void)sp; (void)res;
  if (!sm) return (long)0x80004003;
  *sm = &the_ism;
  return 0;
}
static WINAPI long NtQueryInformationProcess(HANDLE h, int cls, void* buf, DWORD len, DWORD* ret) {
  (void)h;
  memset(buf, 0, len);
  if (cls == 0 && len >= 6 * sizeof(uintptr_t)) { /* ProcessBasicInformation */
    ((uintptr_t*)buf)[1] = (uintptr_t)wp()->peb;
    ((uintptr_t*)buf)[4] = wp()->pid;
    if (ret) *ret = 6 * sizeof(uintptr_t);
    return 0;
  }
  if (ret) *ret = len;
  return (long)0xC0000003; /* STATUS_INVALID_INFO_CLASS */
}
static WINAPI long NtQuerySystemInformation(int cls, void* buf, DWORD len, DWORD* ret) {
  /* 58 = SystemRecommendedSharedDataAlignment: a linha de cache. O
   * CoreMessagingXP (WinUI 3) pede no DllMain e aborta se falhar. */
  if (cls == 58) {
    if (ret) *ret = 4;
    if (!buf || len < 4) return (long)0xC0000004; /* STATUS_INFO_LENGTH_MISMATCH */
    *(DWORD*)buf = 64;
    return 0;
  }
  {
    static volatile int nlog;
    if (__sync_fetch_and_add(&nlog, 1) < 32) wlogx("NtQuerySystemInformation: classe sem resposta ", (uint64_t)cls);
  }
  if (buf) memset(buf, 0, len);
  if (ret) *ret = 0;
  return (long)0xC0000003;
}
static WINAPI DWORD RtlNtStatusToDosErrorNoTeb(long st) { return st ? 317 : 0; }

/* winhttp: winhttp.c (HTTP e HTTPS de verdade) */

/* sessao do WinINet: um handle generico (as conexoes falham abaixo) */
static HANDLE inet_session(void) {
  struct wobj* o = wobj_new(OBJ_MISC);
  return o ? wh_new(o) : 0;
}

/* ---------- wininet: sem HTTP, mas falhando como o Windows sem rede ----------
 * Sem a DLL os imports viravam stubs que devolvem 0 sem tocar nos ponteiros.
 * O Lucrativo (evolutiva.exe, 05/12/26) baixa o update\suporte.txt com
 * "repeat InternetReadFile(h, buf, n, lidos); Write(buf, lidos) until
 * lidos = 0": "lidos" ficava com lixo da pilha e o laco gravava lixo ate o
 * arquivo chegar a 2 GB, segurando a trava do disco do sistema inteiro
 * ("Analisando registro..." de minutos). Aqui a sessao abre, a conexao
 * falha (ERROR_INTERNET_CANNOT_CONNECT) e leitura devolve 0 bytes. */
#define INET_ERR 12029u /* ERROR_INTERNET_CANNOT_CONNECT */
static WINAPI HANDLE InternetOpenW(const wchar16* agent, DWORD type, const wchar16* proxy, const wchar16* bypass,
                                   DWORD fl) {
  (void)agent; (void)type; (void)proxy; (void)bypass; (void)fl;
  return inet_session();
}
static WINAPI HANDLE InternetOpenA(const char* agent, DWORD type, const char* proxy, const char* bypass, DWORD fl) {
  (void)agent; (void)type; (void)proxy; (void)bypass; (void)fl;
  return inet_session();
}
static WINAPI HANDLE InternetOpenUrlW(HANDLE s, const wchar16* url, const wchar16* hdr, DWORD hl, DWORD fl,
                                      uintptr_t ctx) {
  char* u = url ? wdup16to8(url) : 0;
  (void)s; (void)hdr; (void)hl; (void)fl; (void)ctx;
  wlog("wininet: sem HTTP, conexao recusada: ", u);
  k_free(u);
  wset_lasterr(INET_ERR);
  return 0;
}
static WINAPI HANDLE InternetOpenUrlA(HANDLE s, const char* url, const char* hdr, DWORD hl, DWORD fl, uintptr_t ctx) {
  (void)s; (void)hdr; (void)hl; (void)fl; (void)ctx;
  wlog("wininet: sem HTTP, conexao recusada: ", url);
  wset_lasterr(INET_ERR);
  return 0;
}
static WINAPI HANDLE InternetConnectW(HANDLE s, const wchar16* host, uint16_t port, const wchar16* user,
                                      const wchar16* pass, DWORD svc, DWORD fl, uintptr_t ctx) {
  (void)s; (void)host; (void)port; (void)user; (void)pass; (void)svc; (void)fl; (void)ctx;
  wset_lasterr(INET_ERR);
  return 0;
}
static WINAPI HANDLE InternetConnectA(HANDLE s, const char* host, uint16_t port, const char* user, const char* pass,
                                      DWORD svc, DWORD fl, uintptr_t ctx) {
  (void)s; (void)host; (void)port; (void)user; (void)pass; (void)svc; (void)fl; (void)ctx;
  wset_lasterr(INET_ERR);
  return 0;
}
static WINAPI BOOL InternetReadFile(HANDLE h, void* buf, DWORD n, DWORD* got) {
  (void)h; (void)buf; (void)n;
  if (got) *got = 0;
  wset_lasterr(6); /* ERROR_INVALID_HANDLE: nenhuma conexao abre */
  return 0;
}
static WINAPI BOOL InternetQueryDataAvailable(HANDLE h, DWORD* n, DWORD fl, uintptr_t ctx) {
  (void)h; (void)fl; (void)ctx;
  if (n) *n = 0;
  wset_lasterr(6);
  return 0;
}
static WINAPI BOOL InternetCloseHandle(HANDLE h) {
  if (h) wh_close(h);
  return 1;
}
static WINAPI BOOL InternetGetConnectedState(DWORD* fl, DWORD res) {
  (void)res;
  if (fl) *fl = 0x20; /* INTERNET_CONNECTION_OFFLINE */
  return 0;
}
static WINAPI BOOL InternetCheckConnectionW(const wchar16* url, DWORD fl, DWORD res) {
  (void)url; (void)fl; (void)res;
  wset_lasterr(INET_ERR);
  return 0;
}
static WINAPI BOOL InternetCheckConnectionA(const char* url, DWORD fl, DWORD res) {
  (void)url; (void)fl; (void)res;
  wset_lasterr(INET_ERR);
  return 0;
}
static WINAPI DWORD InternetAttemptConnect(DWORD res) {
  (void)res;
  return INET_ERR;
}
static WINAPI BOOL InternetSetOptionW(HANDLE h, DWORD opt, void* buf, DWORD n) {
  (void)h; (void)opt; (void)buf; (void)n;
  return 1;
}
static WINAPI BOOL InternetSetOptionA(HANDLE h, DWORD opt, void* buf, DWORD n) {
  (void)h; (void)opt; (void)buf; (void)n;
  return 1;
}
static WINAPI BOOL InternetQueryOptionW(HANDLE h, DWORD opt, void* buf, DWORD* n) {
  (void)h; (void)opt; (void)buf;
  if (n) *n = 0;
  wset_lasterr(12018); /* ERROR_INTERNET_INCORRECT_HANDLE_TYPE */
  return 0;
}
static WINAPI BOOL InternetQueryOptionA(HANDLE h, DWORD opt, void* buf, DWORD* n) {
  return InternetQueryOptionW(h, opt, buf, n);
}
static WINAPI BOOL HttpQueryInfoW(HANDLE h, DWORD lvl, void* buf, DWORD* n, DWORD* idx) {
  (void)h; (void)lvl; (void)buf; (void)idx;
  if (n) *n = 0;
  wset_lasterr(6);
  return 0;
}
static WINAPI BOOL HttpQueryInfoA(HANDLE h, DWORD lvl, void* buf, DWORD* n, DWORD* idx) {
  return HttpQueryInfoW(h, lvl, buf, n, idx);
}

/* ---------- userenv / psapi / secur32 ---------- */
static WINAPI BOOL GetProfilesDirectoryW(wchar16* buf, DWORD* n) {
  DWORD len = put16(wine_dir("USERS"), buf, *n);
  if (len + 1 > *n) {
    *n = len + 1;
    wset_lasterr(ERROR_INSUFFICIENT_BUFFER);
    return 0;
  }
  *n = len + 1;
  return 1;
}
static WINAPI BOOL GetUserNameExW(int fmt, wchar16* buf, DWORD* n) {
  DWORD len = put16(fmt == 2 ? "SODOS\\sodos" : "sodos", buf, *n);
  if (len + 1 > *n) {
    *n = len + 1;
    wset_lasterr(ERROR_MORE_DATA);
    return 0;
  }
  *n = len;
  return 1;
}
/* Politica de grupo (o PolicyLoaderWin do Chrome, delay-load da userenv: sem
 * elas o gancho de falha do delay-load do Chrome da int3). Nao ha GPO no
 * SODOS: o evento do RegisterGPNotification nunca e sinalizado e a secao
 * critica e so um handle para o Leave soltar. */
static WINAPI BOOL RegisterGPNotification(HANDLE ev, BOOL machine) {
  (void)ev;
  (void)machine;
  return 1;
}
static WINAPI BOOL UnregisterGPNotification(HANDLE ev) {
  (void)ev;
  return 1;
}
static WINAPI HANDLE EnterCriticalPolicySection(BOOL machine) {
  struct wobj* o = wobj_new(OBJ_MISC);
  (void)machine;
  return o ? wh_new(o) : 0;
}
static WINAPI BOOL LeaveCriticalPolicySection(HANDLE h) {
  if (!h || !wh_close(h)) {
    wset_lasterr(ERROR_INVALID_HANDLE);
    return 0;
  }
  return 1;
}
/* 0 = perfil local (sem PT_TEMPORARY, PT_ROAMING, PT_MANDATORY) */
static WINAPI BOOL GetProfileType(DWORD* flags) {
  if (!flags) {
    wset_lasterr(ERROR_INVALID_PARAMETER);
    return 0;
  }
  *flags = 0;
  return 1;
}
static WINAPI DWORD GetModuleFileNameExW(HANDLE proc, HANDLE mod, wchar16* buf, DWORD n) {
  struct wmod* m = pe_from_handle(mod);
  (void)proc;
  return m ? put16(m->path[0] ? m->path : m->name, buf, n) : 0;
}
static WINAPI BOOL GetProcessMemoryInfo(HANDLE h, void* c, DWORD n) {
  (void)h;
  memset(c, 0, n);
  return 1;
}
/* version.dll. As DLLs do sistema embutidas no WINE nao tem arquivo: para
 * elas sai um VS_VERSIONINFO so com o VS_FIXEDFILEINFO, versao 10.0.19041.x
 * (a mesma do RtlGetVersion, build 19045). O Chromium exige a versao do
 * kernel32.dll (OSInfo::Kernel32BaseVersion) e para com CHECK se faltar.
 * Os outros arquivos (EXEs de teste) seguem sem bloco de versao. */
#define VI_SIZE 96 /* 92 do VS_VERSIONINFO + a traducao (idioma, codigo) */
static int ver_builtin(const wchar16* f) {
  char n[64];
  int i = 0, k;
  const wchar16* b = f;
  if (!f) return 0;
  for (; *f; f++)
    if (*f == '\\' || *f == '/' || *f == ':') b = f + 1;
  for (; b[i] && i < 63; i++) n[i] = (char)(b[i] >= 'A' && b[i] <= 'Z' ? b[i] + 32 : b[i]);
  n[i] = 0;
  k = i - 4;
  if (k > 0 && n[k] == '.' && n[k + 1] == 'd' && n[k + 2] == 'l' && n[k + 3] == 'l') n[k] = 0;
  return builtin_known(n);
}
static void ver_fill(uint8_t* d) {
  static const char key[] = "VS_VERSION_INFO";
  DWORD* ff = (DWORD*)(d + 40);
  int i;
  memset(d, 0, VI_SIZE);
  *(uint16_t*)d = VI_SIZE;      /* wLength */
  *(uint16_t*)(d + 2) = 52;     /* wValueLength: VS_FIXEDFILEINFO */
  for (i = 0; key[i]; i++) ((uint16_t*)(d + 6))[i] = (uint16_t)key[i];
  ff[0] = 0xFEEF04BDu;          /* dwSignature */
  ff[1] = 0x00010000u;          /* dwStrucVersion */
  ff[2] = (10u << 16) | 0u;     /* FileVersion 10.0 */
  ff[3] = (19041u << 16) | 3636u; /* .19041.3636 */
  ff[4] = ff[2];                /* ProductVersion */
  ff[5] = ff[3];
  ff[6] = 0x3F;                 /* dwFileFlagsMask */
  ff[8] = 0x00040004u;          /* VOS_NT_WINDOWS32 */
  ff[9] = 2;                    /* VFT_DLL */
  *(uint16_t*)(d + 92) = 0x0409; /* \VarFileInfo\Translation: en-US */
  *(uint16_t*)(d + 94) = 1200;   /* Unicode */
}
/* Recurso de versao (RT_VERSION) de um arquivo PE de verdade: o Inno Setup le
 * a versao da _shfoldr.dll que ele mesmo extrai ("Failed to get version
 * numbers of _shfoldr.dll"). Devolve o bloco VS_VERSIONINFO (k_malloc) e o
 * tamanho em *len; 0 se o arquivo nao tem. */
static uint8_t* ver_file(const wchar16* f, DWORD* len) {
  char path[300];
  uint8_t* b;
  uint8_t* out = 0;
  int fsz;
  uint32_t pe, nsec, sec, rsrc_rva = 0, i;
  uint16_t magic;
  *len = 0;
  if (!f || !wpath16(f, path, (int)sizeof(path))) return 0;
  fsz = k_fsize(path);
  if (fsz < 512 || fsz > (64 << 20)) return 0;
  b = (uint8_t*)k_malloc((unsigned)fsz + 1u);
  if (!b) return 0;
  /* como no pe.c: o k_fload quer um byte a mais que o arquivo */
  if (k_fload(path, (char*)b, fsz + 1) != fsz || b[0] != 'M' || b[1] != 'Z') goto fim;
  pe = *(uint32_t*)(b + 0x3C);
  if (pe + 0x18 + 0x70 > (uint32_t)fsz || *(uint32_t*)(b + pe) != 0x4550u) goto fim;
  nsec = *(uint16_t*)(b + pe + 6);
  magic = *(uint16_t*)(b + pe + 0x18);
  /* diretorio 2 (recursos): 0x60 + 16 no PE32, 0x70 + 16 no PE32+ */
  {
    uint32_t dd = pe + 0x18 + (magic == 0x20B ? 0x70u : 0x60u) + 2u * 8u;
    if (dd + 8 > (uint32_t)fsz) goto fim;
    rsrc_rva = *(uint32_t*)(b + dd);
  }
  sec = pe + 0x18 + *(uint16_t*)(b + pe + 0x14);
  if (!rsrc_rva) goto fim;
  /* RVA -> posicao no arquivo */
#define VER_OFF(rva, res)                                                        \
  do {                                                                           \
    res = 0xFFFFFFFFu;                                                           \
    for (i = 0; i < nsec && sec + 40 * i + 40 <= (uint32_t)fsz; i++) {           \
      const uint8_t* sh = b + sec + 40 * i;                                      \
      uint32_t va = *(uint32_t*)(sh + 12), vs = *(uint32_t*)(sh + 8);             \
      uint32_t rs = *(uint32_t*)(sh + 16), ro = *(uint32_t*)(sh + 20);            \
      if (vs < rs) vs = rs;                                                      \
      if ((rva) >= va && (rva) < va + vs) {                                      \
        res = ro + ((rva) - va);                                                 \
        break;                                                                   \
      }                                                                          \
    }                                                                            \
  } while (0)
  {
    uint32_t root, dir, ent, n, k, off, want = 16; /* RT_VERSION */
    int level;
    VER_OFF(rsrc_rva, root);
    if (root == 0xFFFFFFFFu || root + 16 > (uint32_t)fsz) goto fim;
    dir = root;
    /* tipo 16, depois o primeiro nome e o primeiro idioma */
    for (level = 0; level < 3; level++) {
      if (dir + 16 > (uint32_t)fsz) goto fim;
      n = (uint32_t)*(uint16_t*)(b + dir + 12) + *(uint16_t*)(b + dir + 14);
      ent = 0xFFFFFFFFu;
      for (k = 0; k < n; k++) {
        uint32_t e = dir + 16 + 8 * k;
        if (e + 8 > (uint32_t)fsz) goto fim;
        if (level > 0 || *(uint32_t*)(b + e) == want) {
          ent = *(uint32_t*)(b + e + 4);
          break;
        }
      }
      if (ent == 0xFFFFFFFFu) goto fim;
      off = root + (ent & 0x7FFFFFFFu);
      if (level < 2) {
        if (!(ent & 0x80000000u)) goto fim;
        dir = off;
      } else {
        uint32_t drva, dsz, dof;
        if (ent & 0x80000000u || off + 16 > (uint32_t)fsz) goto fim;
        drva = *(uint32_t*)(b + off);
        dsz = *(uint32_t*)(b + off + 4);
        VER_OFF(drva, dof);
        if (dof == 0xFFFFFFFFu || dsz < 40 || dof + dsz > (uint32_t)fsz) goto fim;
        out = (uint8_t*)k_malloc(dsz);
        if (out) {
          memcpy(out, b + dof, dsz);
          *len = dsz;
        }
      }
    }
  }
#undef VER_OFF
fim:
  k_free(b);
  return out;
}
static WINAPI DWORD GetFileVersionInfoSizeW(const wchar16* f, DWORD* h) {
  DWORD n = 0;
  uint8_t* v = ver_file(f, &n);
  if (h) *h = 0;
  if (v) {
    k_free(v);
    return n;
  }
  if (ver_builtin(f)) return VI_SIZE;
  wset_lasterr(1813); /* ERROR_RESOURCE_TYPE_NOT_FOUND */
  return 0;
}
static WINAPI BOOL GetFileVersionInfoW(const wchar16* f, DWORD h, DWORD n, void* d) {
  DWORD len = 0;
  uint8_t* v = ver_file(f, &len);
  (void)h;
  if (v) {
    if (d && n) memcpy(d, v, len < n ? len : n);
    k_free(v);
    return d && n ? 1 : 0;
  }
  if (!ver_builtin(f) || !d || n < VI_SIZE) {
    wset_lasterr(1813);
    return 0;
  }
  ver_fill((uint8_t*)d);
  return 1;
}
static WINAPI DWORD GetFileVersionInfoSizeExW(DWORD fl, const wchar16* f, DWORD* h) {
  (void)fl;
  return GetFileVersionInfoSizeW(f, h);
}
static WINAPI BOOL GetFileVersionInfoExW(DWORD fl, const wchar16* f, DWORD h, DWORD n, void* d) {
  (void)fl;
  return GetFileVersionInfoW(f, h, n, d);
}
static int sub_is(const wchar16* a, const char* b) {
  for (; *b; a++, b++) {
    wchar16 x = *a;
    char y = *b;
    if (x >= 'A' && x <= 'Z') x += 32;
    if (y >= 'A' && y <= 'Z') y += 32;
    if (x != (wchar16)y) return 0;
  }
  return *a == 0;
}
/* Um bloco do VS_VERSIONINFO: wLength, wValueLength, wType, chave UTF-16,
 * alinha a 4, valor (bytes; em caracteres quando wType = 1), alinha, filhos. */
static const uint8_t* ver_child(const uint8_t* blk, const wchar16* key, int klen) {
  uint16_t len = *(const uint16_t*)blk, vl = *(const uint16_t*)(blk + 2), ty = *(const uint16_t*)(blk + 4);
  const wchar16* k = (const wchar16*)(blk + 6);
  uint32_t p = 6;
  while (*k) k++, p += 2;
  p += 2;
  p = (p + 3) & ~3u;
  p += ty == 1 ? vl * 2u : vl;
  p = (p + 3) & ~3u;
  while (p + 6 < len) {
    const uint8_t* c = blk + p;
    uint16_t cl = *(const uint16_t*)c;
    const wchar16* ck = (const wchar16*)(c + 6);
    int i;
    if (cl < 6) break;
    for (i = 0; i < klen; i++) {
      wchar16 a = ck[i], z = key[i];
      if (a >= 'A' && a <= 'Z') a += 32;
      if (z >= 'A' && z <= 'Z') z += 32;
      if (a != z) break;
    }
    if (i == klen && ck[klen] == 0) return c;
    p = (p + cl + 3) & ~3u;
  }
  return 0;
}
static WINAPI BOOL VerQueryValueW(const void* b, const wchar16* sub, void** out, DWORD* n) {
  const uint8_t* d = (const uint8_t*)b;
  const uint8_t* blk = d;
  const wchar16* s = sub;
  uint32_t p;
  const wchar16* k;
  uint16_t vl, ty;
  if (out) *out = 0;
  if (n) *n = 0;
  if (!d || !sub) return 0;
  /* o bloco montado para as DLLs embutidas (ver_fill): a traducao fica solta */
  if (*(const uint16_t*)d == VI_SIZE && *(const DWORD*)(d + 40) == 0xFEEF04BDu &&
      sub_is(sub, "\\VarFileInfo\\Translation")) {
    if (out) *out = (void*)(d + 92);
    if (n) *n = 4;
    return 1;
  }
  /* desce pelo caminho \a\b\c */
  for (;;) {
    const wchar16* e;
    while (*s == '\\') s++;
    if (!*s) break;
    for (e = s; *e && *e != '\\'; e++) {}
    blk = ver_child(blk, s, (int)(e - s));
    if (!blk) return 0;
    s = e;
  }
  vl = *(const uint16_t*)(blk + 2);
  ty = *(const uint16_t*)(blk + 4);
  k = (const wchar16*)(blk + 6);
  p = 6;
  while (*k) k++, p += 2;
  p += 2;
  p = (p + 3) & ~3u;
  if (!vl) return 0;
  if (out) *out = (void*)(blk + p);
  if (n) *n = vl; /* texto: em caracteres, como no Windows */
  (void)ty;
  return 1;
}
static WINAPI long DwmSetWindowAttribute(HANDLE w, DWORD a, const void* v, DWORD n) {
  (void)w; (void)a; (void)v; (void)n;
  return 0;
}
static WINAPI long DwmGetWindowAttribute(HANDLE w, DWORD a, void* v, DWORD n) {
  (void)w; (void)a;
  memset(v, 0, n);
  return (long)0x80004001;
}
static WINAPI long CoCreateGuid(uint8_t* g) {
  k_random(g, 16);
  g[7] = (uint8_t)((g[7] & 0x0F) | 0x40);
  g[8] = (uint8_t)((g[8] & 0x3F) | 0x80);
  return 0;
}
static WINAPI int StringFromGUID2(const uint8_t* g, wchar16* out, int max) {
  static const char hx[] = "0123456789ABCDEF";
  static const int order[] = {3, 2, 1, 0, -1, 5, 4, -1, 7, 6, -1, 8, 9, -1, 10, 11, 12, 13, 14, 15};
  int o = 0, i;
  if (max < 39) return 0;
  out[o++] = '{';
  for (i = 0; i < (int)(sizeof(order) / sizeof(order[0])); i++) {
    if (order[i] < 0) {
      out[o++] = '-';
    } else {
      out[o++] = (wchar16)hx[g[order[i]] >> 4];
      out[o++] = (wchar16)hx[g[order[i]] & 15];
    }
  }
  out[o++] = '}';
  out[o++] = 0;
  return o;
}

/* ---------- servicos: nenhum instalado ---------- */
static WINAPI HANDLE OpenSCManagerW(const wchar16* m, const wchar16* db, DWORD acc) {
  struct wobj* o = wobj_new(OBJ_MISC);
  (void)m; (void)db; (void)acc;
  return o ? wh_new(o) : 0;
}
static WINAPI HANDLE OpenServiceW(HANDLE scm, const wchar16* name, DWORD acc) {
  (void)scm; (void)name; (void)acc;
  wset_lasterr(1060); /* ERROR_SERVICE_DOES_NOT_EXIST */
  return 0;
}
static WINAPI BOOL CloseServiceHandle(HANDLE h) {
  wh_close(h);
  return 1;
}
static WINAPI BOOL QueryServiceStatus(HANDLE h, void* st) {
  (void)h;
  memset(st, 0, 28);
  wset_lasterr(ERROR_INVALID_HANDLE);
  return 0;
}
static WINAPI BOOL QueryServiceStatusEx(HANDLE h, int lvl, void* buf, DWORD n, DWORD* need) {
  (void)h; (void)lvl;
  memset(buf, 0, n);
  if (need) *need = 0;
  wset_lasterr(ERROR_INVALID_HANDLE);
  return 0;
}
static WINAPI BOOL EnumServicesStatusExW(HANDLE h, int lvl, DWORD type, DWORD state, void* buf, DWORD n,
                                         DWORD* need, DWORD* count, DWORD* resume, const wchar16* grp) {
  (void)h; (void)lvl; (void)type; (void)state; (void)buf; (void)n; (void)grp;
  if (need) *need = 0;
  if (count) *count = 0;
  if (resume) *resume = 0;
  return 1;
}
/* ---------- toolhelp: so este processo ---------- */
static WINAPI HANDLE CreateToolhelp32Snapshot(DWORD fl, DWORD pid) {
  struct wobj* o = wobj_new(OBJ_MISC);
  (void)fl; (void)pid;
  return o ? wh_new(o) : INVALID_HANDLE_VALUE;
}
struct procentryw {
  DWORD size, usage, pid;
  uintptr_t heap;
  DWORD module, threads, parent;
  int32_t pri; /* LONG do Windows: 4 bytes */
  DWORD flags;
  wchar16 exe[260];
};
static WINAPI BOOL Process32FirstW(HANDLE snap, struct procentryw* e) {
  struct wobj* o = wh_get(snap, OBJ_MISC);
  struct wproc* p = wp();
  if (!o) return 0;
  o->u2 = 1;
  e->usage = 0;
  e->pid = p->pid;
  e->heap = 0;
  e->module = 0;
  e->threads = 1;
  e->parent = 4;
  e->pri = 8;
  e->flags = 0;
  put16(p->exe ? p->exe->name : "app.exe", e->exe, 260);
  return 1;
}
static WINAPI BOOL Process32NextW(HANDLE snap, struct procentryw* e) {
  (void)snap; (void)e;
  wset_lasterr(ERROR_NO_MORE_FILES);
  return 0;
}
static WINAPI BOOL EnumProcesses(DWORD* ids, DWORD n, DWORD* need) {
  if (n >= 4) ids[0] = wp()->pid;
  if (need) *need = 4;
  return 1;
}
/* ---------- privilegios / seguranca: tudo permitido ---------- */
static WINAPI BOOL LookupPrivilegeValueW(const wchar16* sys, const wchar16* name, uint64_t* luid) {
  (void)sys; (void)name;
  *luid = 20;
  return 1;
}
static WINAPI BOOL AdjustTokenPrivileges(HANDLE t, BOOL dis, void* n, DWORD len, void* prev, DWORD* ret) {
  (void)t; (void)dis; (void)n; (void)len; (void)prev;
  if (ret) *ret = 0;
  wset_lasterr(0);
  return 1;
}
static WINAPI BOOL IsUserAnAdmin(void) { return 1; }
static WINAPI BOOL GetSystemPowerStatus(uint8_t* s) {
  memset(s, 0, 12);
  s[0] = 1;   /* na tomada */
  s[1] = 128; /* sem bateria */
  s[2] = 255;
  return 1;
}
static WINAPI DWORD PowerRegisterSuspendResumeNotification(DWORD fl, HANDLE rcp, HANDLE* reg) {
  (void)fl; (void)rcp;
  if (reg) *reg = (HANDLE)(uintptr_t)1;
  return 0;
}
static WINAPI DWORD PowerUnregisterSuspendResumeNotification(HANDLE reg) {
  (void)reg;
  return 0;
}
static WINAPI BOOL GetNamedPipeInfo(HANDLE h, DWORD* fl, DWORD* o, DWORD* i, DWORD* m) {
  (void)h; (void)fl; (void)o; (void)i; (void)m;
  return 0;
}
static WINAPI BOOL GetSystemTimes(uint64_t* idle, uint64_t* kern, uint64_t* user) {
  if (idle) *idle = 0;
  if (kern) *kern = 0;
  if (user) *user = (uint64_t)k_ms() * 10000ull;
  return 1;
}
static WINAPI BOOL IsWindows10OrGreater_(void) { return 1; }

/* ---------- SHA-256 (nomes de familia de pacotes) ---------- */
static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
void wsha256(const uint8_t* data, size_t len, uint8_t out[32]) {
  static const uint32_t K[64] = {
      0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
      0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
      0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
      0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
      0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
      0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
      0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
      0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
  uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  uint8_t blk[64];
  size_t done = 0;
  int finished = 0, padded = 0;
  while (!finished) {
    uint32_t w[64], a, b, c, d, e, f, g, hh;
    size_t n = len - done > 64 ? 64 : len - done;
    int i;
    memcpy(blk, data + done, n);
    done += n;
    if (n < 64) {
      memset(blk + n, 0, 64 - n);
      if (!padded) {
        blk[n] = 0x80;
        padded = 1;
      }
      if (n < 56) {
        uint64_t bits = (uint64_t)len * 8;
        for (i = 0; i < 8; i++) blk[63 - i] = (uint8_t)(bits >> (8 * i));
        finished = 1;
      }
    } else if (done == len && !padded) {
      /* bloco cheio no fim: o 0x80 vai no proximo */
    }
    for (i = 0; i < 16; i++)
      w[i] = ((uint32_t)blk[4 * i] << 24) | ((uint32_t)blk[4 * i + 1] << 16) | ((uint32_t)blk[4 * i + 2] << 8) |
             blk[4 * i + 3];
    for (; i < 64; i++) {
      uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
      uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = h[0]; b = h[1]; c = h[2]; d = h[3]; e = h[4]; f = h[5]; g = h[6]; hh = h[7];
    for (i = 0; i < 64; i++) {
      uint32_t t1 = hh + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
      uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
      hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
  }
  {
    int i;
    for (i = 0; i < 32; i++) out[i] = (uint8_t)(h[i / 4] >> (24 - 8 * (i % 4)));
  }
}

/* PublisherId: 8 primeiros bytes do SHA-256 do publicador (UTF-16LE) em 13
 * letras de base32 (alfabeto do Windows, sem i, l, o, u). */
void wpublisher_id(const wchar16* publisher, char out[14]);
static void publisher_id(const wchar16* publisher, char out[14]) { wpublisher_id(publisher, out); }
void wpublisher_id(const wchar16* publisher, char out[14]) {
  static const char al[] = "0123456789abcdefghjkmnpqrstvwxyz";
  uint8_t hash[32];
  uint64_t v = 0;
  int i;
  wsha256((const uint8_t*)publisher, wstrlen16(publisher) * 2, hash);
  for (i = 0; i < 8; i++) v = (v << 8) | hash[i];
  for (i = 0; i < 12; i++) out[i] = al[(v >> (59 - 5 * i)) & 31];
  out[12] = al[(v << 1) & 31]; /* os 4 bits que sobram + 1 zero */
  out[13] = 0;
}
struct package_id {
  DWORD reserved, arch;
  uint64_t version;
  const wchar16* name;
  const wchar16* publisher;
  const wchar16* resource;
  const wchar16* publisher_id;
};
static WINAPI long PackageFamilyNameFromId(const struct package_id* id, DWORD* len, wchar16* buf) {
  char name[200], pid[32], out[260];
  int n;
  if (!id || !id->name || !len) return ERROR_INVALID_PARAMETER;
  n = wutf16_to_8(id->name, -1, name, (int)sizeof(name) - 1);
  name[n] = 0;
  if (id->publisher_id) {
    n = wutf16_to_8(id->publisher_id, -1, pid, (int)sizeof(pid) - 1);
    pid[n] = 0;
  } else if (id->publisher) {
    publisher_id(id->publisher, pid);
  } else {
    return ERROR_INVALID_PARAMETER;
  }
  strcpy(out, name);
  strcat(out, "_");
  strcat(out, pid);
  n = wutf8_to_16(out, -1, 0, 0);
  if (!buf || *len < (DWORD)n + 1) {
    *len = (DWORD)n + 1;
    return ERROR_INSUFFICIENT_BUFFER;
  }
  wutf8_to_16(out, -1, buf, n);
  buf[n] = 0;
  *len = (DWORD)n + 1;
  return 0;
}
/* "Nome_1.2.3.4_x64__publisherid" */
static WINAPI long PackageFullNameFromId(const struct package_id* id, DWORD* len, wchar16* buf) {
  char name[200], pid[32], out[300], ver[64];
  static const char* const archs[] = {"x86", "", "", "", "", "arm", "", "", "", "x64", "", "neutral", "arm64"};
  int n, i, o = 0;
  if (!id || !id->name || !len) return ERROR_INVALID_PARAMETER;
  n = wutf16_to_8(id->name, -1, name, (int)sizeof(name) - 1);
  name[n] = 0;
  if (id->publisher_id) {
    n = wutf16_to_8(id->publisher_id, -1, pid, (int)sizeof(pid) - 1);
    pid[n] = 0;
  } else if (id->publisher) {
    publisher_id(id->publisher, pid);
  } else {
    return ERROR_INVALID_PARAMETER;
  }
  /* PACKAGE_VERSION: revision, build, minor, major (16 bits cada) */
  for (i = 3; i >= 0; i--) {
    unsigned part = (unsigned)((id->version >> (16 * i)) & 0xFFFF);
    char d[8];
    int k = 0;
    do {
      d[k++] = (char)('0' + part % 10);
      part /= 10;
    } while (part);
    while (k) ver[o++] = d[--k];
    if (i) ver[o++] = '.';
  }
  ver[o] = 0;
  strcpy(out, name);
  strcat(out, "_");
  strcat(out, ver);
  strcat(out, "_");
  strcat(out, id->arch < 13 ? archs[id->arch] : "neutral");
  strcat(out, "__");
  strcat(out, pid);
  n = wutf8_to_16(out, -1, 0, 0);
  if (!buf || *len < (DWORD)n + 1) {
    *len = (DWORD)n + 1;
    return ERROR_INSUFFICIENT_BUFFER;
  }
  wutf8_to_16(out, -1, buf, n);
  buf[n] = 0;
  *len = (DWORD)n + 1;
  return 0;
}

#define S(n) {#n, (void*)n}
const struct wine_sym misc_syms[] = {
    S(GetSystemTime), S(GetLocalTime), S(FileTimeToSystemTime), S(SystemTimeToFileTime),
    S(FileTimeToLocalFileTime), S(GetTimeZoneInformation), S(GetTimeZoneInformationForYear), S(GetDynamicTimeZoneInformation),
    S(GetProcessId), S(OpenProcess), S(ProcessIdToSessionId), S(WTSGetActiveConsoleSessionId),
    S(QueryFullProcessImageNameW), S(GetActiveProcessorCount), S(GetMaximumProcessorCount),
    S(GetPriorityClass), S(GetProcessTimes), S(SetDefaultDllDirectories), S(AddDllDirectory),
    S(SetDllDirectoryW), S(GetUserPreferredUILanguages),
    S(GetUserDefaultUILanguage), S(GetUserDefaultLCID), S(GetUserDefaultLocaleName),
    S(GetTempPath2W), S(GetShortPathNameW), S(GetConsoleScreenBufferInfo), S(SetConsoleCP),
    S(GetConsoleWindow), S(AttachConsole), S(AllocConsole), S(FreeConsole), S(SetStdHandle),
    S(FindResourceW), S(LoadResource),
    S(LockResource), S(SizeofResource), S(RtlInitUnicodeString), S(NtQueryInformationProcess),
    S(RtlFormatCurrentUserKeyPath), S(RtlFreeUnicodeString),
    S(NetGetJoinInformation), S(NetApiBufferFree), S(NetGetAadJoinInformation), S(NetFreeAadJoinInformation),
    S(NetUserGetInfo), S(DsRoleGetPrimaryDomainInformation), S(DsRoleFreeMemory),
    S(QueryInterruptTimePrecise), S(QueryInterruptTime),
    S(PdhOpenQueryW), S(PdhAddEnglishCounterW), S(PdhCollectQueryData), S(PdhGetFormattedCounterValue),
    S(PdhCloseQuery), S(PdhRemoveCounter), S(Tbsi_GetDeviceInfo), S(Tbsip_Submit_Command),
    S(DhcpCApiInitialize), S(DhcpRequestParams), S(CoInternetCreateSecurityManager),
    S(NtQuerySystemInformation), S(RtlNtStatusToDosErrorNoTeb),
    S(InternetOpenW), S(InternetOpenA), S(InternetOpenUrlW),
    S(InternetOpenUrlA), S(InternetConnectW), S(InternetConnectA), S(InternetReadFile),
    S(InternetQueryDataAvailable), S(InternetCloseHandle), S(InternetGetConnectedState),
    S(InternetCheckConnectionW), S(InternetCheckConnectionA), S(InternetAttemptConnect),
    S(InternetSetOptionW), S(InternetSetOptionA), S(InternetQueryOptionW), S(InternetQueryOptionA),
    S(HttpQueryInfoW), S(HttpQueryInfoA), S(GetProfilesDirectoryW), S(GetUserNameExW),
    S(RegisterGPNotification), S(UnregisterGPNotification), S(EnterCriticalPolicySection),
    S(LeaveCriticalPolicySection), S(GetProfileType),
    S(GetModuleFileNameExW), S(GetProcessMemoryInfo), S(GetFileVersionInfoSizeW),
    S(GetFileVersionInfoW), S(VerQueryValueW), S(GetFileVersionInfoSizeExW), S(GetFileVersionInfoExW), 
    S(OpenSCManagerW), S(OpenServiceW), S(CloseServiceHandle), S(QueryServiceStatus),
    S(QueryServiceStatusEx), S(EnumServicesStatusExW), S(CreateToolhelp32Snapshot),
    S(Process32FirstW), S(Process32NextW), S(EnumProcesses), S(LookupPrivilegeValueW),
    S(AdjustTokenPrivileges), S(IsUserAnAdmin), S(GetSystemPowerStatus),
    S(PowerRegisterSuspendResumeNotification), S(PowerUnregisterSuspendResumeNotification),
    S(GetNamedPipeInfo), S(GetSystemTimes), S(PackageFamilyNameFromId), S(PackageFullNameFromId), S(DwmSetWindowAttribute), S(DwmGetWindowAttribute), S(CoCreateGuid), S(StringFromGUID2),
    {0, 0}};
