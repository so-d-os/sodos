/*
 * sys.c - Pedacos de ntdll, bcryptprimitives, winmm, advapi32, version,
 * userenv, shell32, ole32... que programas pedem por GetProcAddress.
 */
#include <so.h>
#include <string.h>
#include <stdio.h>
#include "wine_int.h"

const char* wine_dir(const char* rel); /* file.c */

/* ---------- aleatorio ---------- */
static WINAPI BOOL ProcessPrng(uint8_t* buf, size_t n) {
  while (n) {
    int k = n > 4096 ? 4096 : (int)n;
    k_random(buf, k);
    buf += k;
    n -= (size_t)k;
  }
  return 1;
}
static WINAPI BOOL SystemFunction036(uint8_t* buf, DWORD n) { return ProcessPrng(buf, n); } /* RtlGenRandom */
/* FIPS desligado (o CryptoConfig do .NET Framework pergunta) */
static WINAPI long BCryptGetFipsAlgorithmMode(BOOL* on) {
  if (!on) return (long)0xC000000Du; /* STATUS_INVALID_PARAMETER */
  *on = 0;
  return 0;
}
static WINAPI long BCryptGenRandom(void* alg, uint8_t* buf, DWORD n, DWORD fl) {
  (void)alg;
  (void)fl;
  ProcessPrng(buf, n);
  return 0;
}
/* ucrt rand_s (api-ms-win-crt-utility): 0..UINT_MAX do gerador do kernel */
static WCDECL int rand_s(unsigned int* out) {
  if (!out) return 22; /* EINVAL */
  k_random((unsigned char*)out, (int)sizeof(*out));
  return 0;
}

/* ---------- versao ---------- */
struct osversioninfoexw {
  DWORD size, major, minor, build, platform;
  wchar16 csd[128];
  uint16_t sp_major, sp_minor, suite;
  uint8_t product, reserved;
};
static WINAPI long RtlGetVersion(struct osversioninfoexw* v) {
  DWORD size = v->size;
  v->major = 10;
  v->minor = 0;
  v->build = 19045;
  v->platform = 2;
  v->csd[0] = 0;
  if (size >= sizeof(*v)) {
    v->sp_major = v->sp_minor = 0;
    v->suite = 0x100;
    v->product = 1; /* VER_NT_WORKSTATION */
    v->reserved = 0;
  }
  return 0;
}
static WINAPI void RtlGetNtVersionNumbers(DWORD* major, DWORD* minor, DWORD* build) {
  if (major) *major = 10;
  if (minor) *minor = 0;
  if (build) *build = 19045 | 0xF0000000u;
}
static WINAPI BOOL GetVersionExW(struct osversioninfoexw* v) { return RtlGetVersion(v) == 0; }
static WINAPI BOOL GetVersionExA(DWORD* v) {
  v[1] = 10;
  v[2] = 0;
  v[3] = 19045;
  v[4] = 2;
  ((char*)&v[5])[0] = 0;
  return 1;
}
static WINAPI void* RtlGetCurrentPeb(void) { return wp()->peb; }
/* O SODOS e x64: um EXE de 32 bits roda "em WOW64", como no Windows de
 * 64 bits. Com FALSE o Inno Setup (.tmp de 32 bits) recusava instaladores
 * x64 ("so instala em Windows x64"), ex. Firebird-2.5.9_x64. */
static WINAPI BOOL IsWow64Process(HANDLE h, BOOL* w) {
  (void)h;
  *w = sizeof(void*) == 4;
  return 1;
}
static WINAPI BOOL IsWow64Process2(HANDLE h, uint16_t* proc, uint16_t* native) {
  (void)h;
  if (proc) *proc = sizeof(void*) == 4 ? 0x14c : 0; /* I386 sob WOW64 */
  if (native) *native = 0x8664;
  return 1;
}
/* W: o msvcr80/msvcr90 da pasta do programa (fbserver.exe x64 do Firebird 2.5;
 * 32 e 64 bits)
 * importa direto e, sem achar a propria DLL num contexto, da "R6034: An
 * application has made an attempt to load the C runtime library
 * incorrectly". Para msvcr/msvcp/msvcm (o manifesto Microsoft.VC80.CRT vem
 * junto) responde que achou; o resto segue "nao achou". */
struct actctx_keyed {
  DWORD size, fmtver;
  void* data;
  DWORD len;
  void* gdata;
  DWORD glen;
  void* base;
  DWORD total;
  HANDLE ctx;
  DWORD roster, flags;
};
static WINAPI BOOL FindActCtxSectionStringW(DWORD fl, const void* guid, DWORD id, const wchar16* name, void* data) {
  struct actctx_keyed* k = (struct actctx_keyed*)data;
  static uint8_t fake[64];
  (void)fl;
  (void)guid;
  if (id == 2 && name && k && k->size >= sizeof(*k) &&                        /* DLL_REDIRECTION */
      (name[0] | 0x20) == 'm' && (name[1] | 0x20) == 's' && (name[2] | 0x20) == 'v' &&
      (name[3] | 0x20) == 'c') {
    DWORD sz = k->size;
    memset(k, 0, sz < 64 ? sz : 64);
    k->size = sz;
    k->fmtver = 1;
    k->data = fake;
    k->len = sizeof(fake);
    k->ctx = (HANDLE)(intptr_t)-1;
    k->roster = 1;
    return 1;
  }
  wset_lasterr(14007); /* ERROR_SXS_KEY_NOT_FOUND */
  return 0;
}
/* Sem redirecionamento de System32 no SODOS: desligar e voltar sempre dao
 * certo. Com o "devolve 0" o Inno Setup 5 nao lia a versao da _shfoldr.dll
 * ("Internal error: Failed to get version numbers"). */
static WINAPI BOOL Wow64DisableWow64FsRedirection(void** old) {
  if (old) *old = 0;
  return 1;
}
static WINAPI BOOL Wow64RevertWow64FsRedirection(void* old) {
  (void)old;
  return 1;
}
static WINAPI BOOL Wow64EnableWow64FsRedirection(BOOL on) {
  (void)on;
  return 1;
}
static WINAPI BOOL GetProductInfo(DWORD a, DWORD b, DWORD c, DWORD d, DWORD* type) {
  (void)a; (void)b; (void)c; (void)d;
  *type = 0x30; /* PRODUCT_PROFESSIONAL */
  return 1;
}
/* O libuv (Node do Claude Desktop) le o resultado de cada leitura de pipe
 * por aqui: STATUS_PIPE_BROKEN tem de virar ERROR_BROKEN_PIPE (= fim da
 * saida do filho). Sem a tabela virava 317 e o Node via "read UNKNOWN" no
 * fim de todo processo filho (git, claude.exe). */
static WINAPI DWORD RtlNtStatusToDosError(long st) {
  static const struct {
    DWORD st, err;
  } t[] = {
      {0x00000103u, 997},  /* STATUS_PENDING -> ERROR_IO_PENDING */
      {0x80000005u, 234},  /* BUFFER_OVERFLOW -> ERROR_MORE_DATA */
      {0x80000006u, 18},   /* NO_MORE_FILES */
      {0xC0000002u, 50},   /* NOT_IMPLEMENTED -> ERROR_NOT_SUPPORTED */
      {0xC0000005u, 998},  /* ACCESS_VIOLATION -> ERROR_NOACCESS */
      {0xC0000008u, 6},    /* INVALID_HANDLE */
      {0xC000000Du, 87},   /* INVALID_PARAMETER */
      {0xC000000Fu, 2},    /* NO_SUCH_FILE */
      {0xC0000011u, 38},   /* END_OF_FILE -> ERROR_HANDLE_EOF */
      {0xC0000017u, 8},    /* NO_MEMORY -> ERROR_NOT_ENOUGH_MEMORY */
      {0xC0000022u, 5},    /* ACCESS_DENIED */
      {0xC0000023u, 122},  /* BUFFER_TOO_SMALL -> ERROR_INSUFFICIENT_BUFFER */
      {0xC0000033u, 123},  /* OBJECT_NAME_INVALID */
      {0xC0000034u, 2},    /* OBJECT_NAME_NOT_FOUND -> ERROR_FILE_NOT_FOUND */
      {0xC0000035u, 183},  /* OBJECT_NAME_COLLISION -> ERROR_ALREADY_EXISTS */
      {0xC000003Au, 3},    /* OBJECT_PATH_NOT_FOUND */
      {0xC0000043u, 32},   /* SHARING_VIOLATION */
      {0xC0000101u, 145},  /* DIRECTORY_NOT_EMPTY */
      {0xC0000103u, 267},  /* NOT_A_DIRECTORY -> ERROR_DIRECTORY */
      {0xC0000120u, 995},  /* CANCELLED -> ERROR_OPERATION_ABORTED */
      {0xC000014Bu, 109},  /* PIPE_BROKEN -> ERROR_BROKEN_PIPE */
      {0xC000014Du, 536},  /* PIPE_LISTENING -> ERROR_PIPE_LISTENING */
      {0xC00000B0u, 233},  /* PIPE_DISCONNECTED -> ERROR_PIPE_NOT_CONNECTED */
      {0xC00000B1u, 232},  /* PIPE_CLOSING -> ERROR_NO_DATA */
      {0xC00000ADu, 231},  /* INSTANCE_NOT_AVAILABLE -> ERROR_PIPE_BUSY */
      {0xC00000AEu, 231},  /* PIPE_NOT_AVAILABLE -> ERROR_PIPE_BUSY */
      {0xC00000BAu, 5},    /* FILE_IS_A_DIRECTORY */
      {0xC00000BBu, 50},   /* NOT_SUPPORTED */
      {0xC0000184u, 22},   /* INVALID_DEVICE_STATE -> ERROR_BAD_COMMAND */
      {0xC0000236u, 1225}, /* CONNECTION_REFUSED */
      {0xC000023Au, 1236}, /* CONNECTION_ABORTED */
      {0xC000020Du, 64},   /* CONNECTION_RESET -> ERROR_NETNAME_DELETED */
      {0xC00000B5u, 121},  /* IO_TIMEOUT -> ERROR_SEM_TIMEOUT */
      {0x00000102u, 258},  /* TIMEOUT -> WAIT_TIMEOUT */
      {0xC0000003u, 87},   /* INVALID_INFO_CLASS */
      {0xC0000004u, 24},   /* INFO_LENGTH_MISMATCH -> ERROR_BAD_LENGTH */
      {0xC0000010u, 1},    /* INVALID_DEVICE_REQUEST -> ERROR_INVALID_FUNCTION */
      {0xC0000024u, 6},    /* OBJECT_TYPE_MISMATCH */
      {0xC0000039u, 161},  /* OBJECT_PATH_INVALID -> ERROR_BAD_PATHNAME */
      {0xC000003Bu, 161},  /* OBJECT_PATH_SYNTAX_BAD */
      {0xC0000056u, 5},    /* DELETE_PENDING */
      {0xC000007Fu, 112},  /* DISK_FULL */
      {0xC000009Au, 1450}, /* INSUFFICIENT_RESOURCES */
      {0xC00000B2u, 535},  /* PIPE_CONNECTED */
      {0xC00000B3u, 536},  /* PIPE_LISTENING */
      {0xC00000D4u, 17},   /* NOT_SAME_DEVICE */
      {0xC00000D9u, 232},  /* PIPE_EMPTY -> ERROR_NO_DATA */
      {0xC0000106u, 206},  /* NAME_TOO_LONG -> ERROR_FILENAME_EXCED_RANGE */
      {0xC0000121u, 5},    /* CANNOT_DELETE */
      {0xC00001ACu, 1656}, /* NOT_SAME_OBJECT */
      {0xC0000225u, 1168}, /* NOT_FOUND */
  };
  size_t i;
  if (st == 0) return 0;
  for (i = 0; i < sizeof(t) / sizeof(t[0]); i++)
    if (t[i].st == (DWORD)st) return t[i].err;
  /* HRESULT/erro do Win32 embrulhado (0xC007xxxx / 0x8007xxxx): o codigo */
  if (((DWORD)st & 0x0FFF0000u) == 0x00070000u) return (DWORD)st & 0xFFFFu;
  return 317; /* ERROR_MR_MID_NOT_FOUND */
}

/* ---------- winmm ---------- */
static WINAPI DWORD timeBeginPeriod(DWORD p) {
  (void)p;
  return 0;
}
static WINAPI DWORD timeEndPeriod(DWORD p) {
  (void)p;
  return 0;
}
static WINAPI DWORD timeGetTime(void) { return k_ms(); }

/* timeSetEvent/timeKillEvent: uma thread do programa por timer, que dorme e
 * chama o callback (stdcall: id, msg, user, 0, 0). A SDL 1.2 (AssaultCube)
 * nao inicia sem ele. So TIME_CALLBACK_FUNCTION; TIME_PERIODIC = bit 0. */
typedef void(WINAPI* mmtimer_cb)(unsigned, unsigned, uintptr_t, uintptr_t, uintptr_t);
struct mmtimer {
  volatile int live;
  uint32_t pid; /* a tabela e compartilhada pelos processos: so o dono solta */
  unsigned id, delay, periodic;
  mmtimer_cb cb;
  uintptr_t user;
};
#define MMTIMER_MAX 32
static struct mmtimer* volatile mmtimers[MMTIMER_MAX];
static volatile unsigned mmtimer_next = 1;
static WINAPI DWORD mmtimer_thread(void* arg) {
  struct mmtimer* t = (struct mmtimer*)arg;
  void(WINAPI * sleep_fn)(DWORD) = (void(WINAPI*)(DWORD))builtin_lookup("Sleep");
  uint64_t next = k_ms() + t->delay;
  while (t->live) {
    uint64_t now = k_ms();
    if (now < next) {
      if (sleep_fn) sleep_fn((DWORD)(next - now));
      continue;
    }
    if (!t->live) break;
    t->cb(t->id, 0, t->user, 0, 0);
    if (!t->periodic) break;
    next += t->delay ? t->delay : 1;
    if (next + 1000 < k_ms()) next = k_ms() + t->delay; /* atrasou demais: nao recupera */
  }
  t->live = 0;
  return 0;
}
static WINAPI unsigned timeSetEvent(unsigned delay, unsigned res, mmtimer_cb cb, uintptr_t user, unsigned flags) {
  HANDLE(WINAPI * ct)(void*, size_t, void*, void*, DWORD, DWORD*) =
      (HANDLE(WINAPI*)(void*, size_t, void*, void*, DWORD, DWORD*))builtin_lookup("CreateThread");
  struct mmtimer* t;
  int i;
  (void)res;
  if (!cb || !ct) return 0;
  for (i = 0; i < MMTIMER_MAX; i++) /* solta os que ja acabaram */
    if ((uintptr_t)mmtimers[i] > 1 && !mmtimers[i]->live && mmtimers[i]->pid == wp()->kpid) {
      k_free(mmtimers[i]);
      mmtimers[i] = 0;
    }
  for (i = 0; i < MMTIMER_MAX; i++)
    if (!__sync_bool_compare_and_swap(&mmtimers[i], 0, (struct mmtimer*)1)) continue;
    else break;
  if (i == MMTIMER_MAX) return 0;
  t = (struct mmtimer*)k_malloc(sizeof(*t));
  if (!t) {
    mmtimers[i] = 0;
    return 0;
  }
  t->live = 1;
  t->pid = wp()->kpid;
  t->id = __sync_fetch_and_add(&mmtimer_next, 1);
  t->delay = delay;
  t->periodic = flags & 1;
  t->cb = cb;
  t->user = user;
  mmtimers[i] = t;
  if (!ct(0, 0, (void*)mmtimer_thread, t, 0, 0)) {
    mmtimers[i] = 0;
    k_free(t);
    return 0;
  }
  return t->id;
}
static WINAPI unsigned timeKillEvent(unsigned id) {
  int i;
  for (i = 0; i < MMTIMER_MAX; i++)
    if ((uintptr_t)mmtimers[i] > 1 && mmtimers[i]->id == id && mmtimers[i]->pid == wp()->kpid) {
      mmtimers[i]->live = 0; /* a thread solta ao ver; a memoria sai no proximo timeSetEvent */
      return 0;
    }
  return 97; /* MMSYSERR_INVALPARAM */
}
/* dsound: dsound.c (saida pelo k_audio_*; captura sem aparelho) */
WINAPI long wDirectSoundCreate(const uint8_t* guid, void** out, void* outer);
WINAPI long wDirectSoundEnumerateA(void* cb, void* ctx);
WINAPI long wDirectSoundEnumerateW(void* cb, void* ctx);
WINAPI long wDirectSoundCaptureEnumerate(void* cb, void* ctx);
WINAPI long wDirectSoundCaptureCreate(const void* guid, void** out, void* outer);
int wdsound_cocreate(const void* clsid, const void* iid, void** out, int* res);
#define DirectSoundCreate wDirectSoundCreate
#define DirectSoundCreate8 wDirectSoundCreate
#define DirectSoundEnumerateA wDirectSoundEnumerateA
#define DirectSoundEnumerateW wDirectSoundEnumerateW
#define DirectSoundCaptureEnumerateA wDirectSoundCaptureEnumerate
#define DirectSoundCaptureEnumerateW wDirectSoundCaptureEnumerate
#define DirectSoundCaptureCreate wDirectSoundCaptureCreate
#define DirectSoundCaptureCreate8 wDirectSoundCaptureCreate

static WINAPI unsigned timeGetDevCaps(unsigned* caps, unsigned size) {
  if (caps && size >= 8) {
    caps[0] = 1;
    caps[1] = 1000000;
  }
  return 0;
}

/* ---------- processo / usuario ---------- */
static DWORD put16(const char* s, wchar16* buf, DWORD* n) {
  int len = wutf8_to_16(s, -1, 0, 0);
  if (!buf || (DWORD)len + 1 > *n) {
    *n = (DWORD)len + 1;
    wset_lasterr(ERROR_INSUFFICIENT_BUFFER);
    return 0;
  }
  wutf8_to_16(s, -1, buf, len);
  buf[len] = 0;
  *n = (DWORD)len;
  return 1;
}
static WINAPI BOOL GetUserNameW(wchar16* buf, DWORD* n) {
  BOOL r = (BOOL)put16("sodos", buf, n);
  if (r) (*n)++;
  return r;
}
static WINAPI BOOL GetComputerNameW(wchar16* buf, DWORD* n) { return (BOOL)put16("SODOS", buf, n); }
static WINAPI BOOL GetComputerNameExW(int type, wchar16* buf, DWORD* n) {
  (void)type;
  return (BOOL)put16("SODOS", buf, n);
}
static WINAPI BOOL GetUserProfileDirectoryW(HANDLE tok, wchar16* buf, DWORD* n) {
  (void)tok;
  return (BOOL)put16(wine_dir("USERS\\SODOS"), buf, n);
}
static WINAPI BOOL OpenProcessToken(HANDLE p, DWORD acc, HANDLE* tok) {
  struct wobj* o = wobj_new(OBJ_MISC);
  (void)p;
  (void)acc;
  *tok = o ? wh_new(o) : 0;
  return *tok != 0;
}
/* personificando (ALPC/COM, sec.c): o token do processo; senao ERROR_NO_TOKEN */
static WINAPI BOOL OpenThreadToken(HANDLE t, DWORD acc, BOOL self, HANDLE* tok) {
  int wthread_impersonating(void); /* sec.c */
  (void)t; (void)self;
  if (wthread_impersonating()) {
    typedef BOOL(WINAPI * opt_fn)(HANDLE, DWORD, HANDLE*);
    opt_fn f = (opt_fn)builtin_lookup("OpenProcessToken");
    if (f) return f((HANDLE)(intptr_t)-1, acc, tok);
  }
  if (tok) *tok = 0;
  wset_lasterr(1008); /* ERROR_NO_TOKEN */
  return 0;
}
/* O SODOS nao separa privilegios: todo programa e administrador. O token
 * diz isso (TokenElevation = 1, tipo Full), senao instaladores tentam se
 * relancar elevados (ShellExecute "runas"). TokenUser(1): S-1-5-21-...-1000. */
static const uint8_t user_sid[] = {1, 5, 0, 0, 0, 0, 0, 5, 21, 0, 0, 0, 0x53, 0x4F, 0x44, 0x4F,
                                   0x53, 0x57, 0x49, 0x4E, 0x45, 0x21, 0x21, 0x21, 0xE8, 3, 0, 0};
static WINAPI BOOL GetTokenInformation(HANDLE tok, int cls, void* buf, DWORD len, DWORD* need) {
  (void)tok;
  if (cls == 20 || cls == 18 || cls == 25 || cls == 29) { /* Elevation, ElevationType, IntegrityLevel, IsAppContainer */
    if (need) *need = cls == 25 ? 32 : 4;
    if (len < 4) {
      wset_lasterr(ERROR_INSUFFICIENT_BUFFER);
      return 0;
    }
    if (cls == 25) {
      static const uint8_t medium[] = {1, 1, 0, 0, 0, 0, 0, 16, 0, 0x30, 0, 0}; /* High */
      if (len < 32) {
        wset_lasterr(ERROR_INSUFFICIENT_BUFFER);
        return 0;
      }
      memset(buf, 0, 32);
      *(void**)buf = (uint8_t*)buf + 16;
      memcpy((uint8_t*)buf + 16, medium, sizeof(medium));
      return 1;
    }
    /* Elevation: 1; ElevationType: 2 (Full); IsAppContainer: 0 */
    *(DWORD*)buf = cls == 20 ? 1 : cls == 18 ? 2 : 0;
    return 1;
  }
  if (cls == 1) {
    DWORD sz = 16 + sizeof(user_sid);
    if (need) *need = sz;
    if (len < sz) {
      wset_lasterr(ERROR_INSUFFICIENT_BUFFER);
      return 0;
    }
    memset(buf, 0, sz);
    *(void**)buf = (uint8_t*)buf + 16;
    memcpy((uint8_t*)buf + 16, user_sid, sizeof(user_sid));
    return 1;
  }
  if (need) *need = 0;
  wset_lasterr(ERROR_INVALID_PARAMETER);
  return 0;
}
static WINAPI BOOL ConvertSidToStringSidW(const void* sid, wchar16** out) {
  (void)sid;
  *out = wdup8to16("S-1-5-21-1329876819-1464486739-555819301-1000");
  return *out != 0;
}
static WINAPI DWORD GetLengthSid(const uint8_t* sid) { return 8 + 4u * sid[1]; }
static WINAPI BOOL IsValidSid(const void* sid) { return sid != 0; }
static WINAPI BOOL CopySid(DWORD n, uint8_t* dst, const uint8_t* src) {
  DWORD len = GetLengthSid(src);
  if (n < len) return 0;
  memcpy(dst, src, len);
  return 1;
}
static WINAPI BOOL EqualSid(const uint8_t* a, const uint8_t* b) {
  return GetLengthSid(a) == GetLengthSid(b) && memcmp(a, b, GetLengthSid(a)) == 0;
}
static WINAPI BOOL AllocateAndInitializeSid(const uint8_t* auth, uint8_t n, DWORD a0, DWORD a1, DWORD a2, DWORD a3,
                                            DWORD a4, DWORD a5, DWORD a6, DWORD a7, uint8_t** out) {
  DWORD sub[8];
  uint8_t* s = (uint8_t*)wzalloc(8 + 32);
  if (!s) return 0;
  sub[0] = a0; sub[1] = a1; sub[2] = a2; sub[3] = a3;
  sub[4] = a4; sub[5] = a5; sub[6] = a6; sub[7] = a7;
  s[0] = 1;
  s[1] = n;
  memcpy(s + 2, auth, 6);
  memcpy(s + 8, sub, 4u * n);
  *out = s;
  return 1;
}
static WINAPI void* FreeSid(void* sid) {
  if (sid) k_free(sid);
  return 0;
}
static WINAPI BOOL CheckTokenMembership(HANDLE tok, const void* sid, BOOL* member) {
  (void)tok;
  (void)sid;
  *member = 1;   /* inclusive o grupo Administradores */
  return 1;
}
static WINAPI void* LocalFree_(void* p) {
  if (p) k_free(p);
  return 0;
}
static WINAPI void* GlobalAlloc(DWORD fl, size_t n) {
  void* p = wheap_alloc(n);
  if (p && (fl & 0x40)) memset(p, 0, n);
  return p;
}
static WINAPI void* GlobalFree(void* p) {
  wheap_free(p);
  return 0;
}
static WINAPI void* GlobalLock(void* p) { return p; }
static WINAPI BOOL GlobalUnlock(void* p) {
  (void)p;
  return 1;
}

/* ---------- pastas conhecidas (shell32) ----------
 * As pastas pessoais (Area de Trabalho, Downloads, Documentos, Imagens,
 * Musicas, Videos) sao as do sistema: D:\USER\DEFAULT\<PASTA> (U: num
 * pendrive sem D:), as mesmas do WIN, do Explorer e do Firefox. Antes eram
 * D:\WINE\USERS\SODOS\..., e o Chrome baixava num lugar e o Firefox noutro.
 * AppData, o perfil, o Menu Iniciar e Program Files continuam no WINE: sao
 * configuracao dos programas do Windows. "@NOME" em folder_for = pasta do
 * sistema. */
static const char* user_dir(const char* sub) {
  static char path[8][64];
  static volatile int next;
  char* p = path[__sync_fetch_and_add(&next, 1) & 7];
  unsigned mask = k_drive_mask();
  char L = (mask & (1u << 3)) ? 'D' : (mask & (1u << 20)) ? 'U' : (char)k_exe_drive();
  if (!L) L = 'D';
  snprintf(p, 64, "%c:\\USER", L);
  k_mkdir(p);
  strcat(p, "\\DEFAULT");
  k_mkdir(p);
  strcat(p, "\\");
  strcat(p, sub);
  k_mkdir(p);
  return p;
}
/* rel de folder_for/SHGetFolderPathW -> caminho completo */
static const char* folder_path(const char* rel) { return rel[0] == '@' ? user_dir(rel + 1) : wine_dir(rel); }

static const char* folder_for(DWORD d1) {
  switch (d1) {
    case 0xF1B32785u: return "USERS\\SODOS\\APPDATA\\LOCAL";   /* FOLDERID_LocalAppData */
    case 0x3EB685DBu: return "USERS\\SODOS\\APPDATA\\ROAMING"; /* RoamingAppData */
    case 0x5E6C858Fu: return "USERS\\SODOS";                    /* Profile */
    case 0xB4BFCC3Au: return "@DESKTOP";                        /* Desktop */
    case 0x374DE290u: return "@DOWNLOADS";                      /* Downloads */
    case 0xFDD39AD0u: return "@DOCUMENTS";                      /* Documents */
    case 0x33E28130u: return "@IMAGES";                         /* Pictures */
    case 0x4BD8D571u: return "@MUSIC";                          /* Music */
    case 0x18989B1Du: return "@VIDEOS";                         /* Videos */
    case 0x62AB5D82u: return "PROGRAMDATA";                     /* ProgramData */
    case 0x905E63B6u: return "PROGRAM FILES";                   /* ProgramFiles */
    case 0x6D809377u: return "PROGRAM FILES";                   /* ProgramFilesX64 */
    /* as que todo Windows tem; o OfficeSetup.exe pede UserProfiles e usava
     * o ponteiro nulo do "nao achei" */
    case 0x7C5A40EFu: return "PROGRAM FILES";                   /* ProgramFilesX86 */
    case 0xF7F1ED05u: return "PROGRAM FILES\\COMMON FILES";     /* ProgramFilesCommon */
    case 0xDE974D24u: return "PROGRAM FILES\\COMMON FILES";     /* ProgramFilesCommonX86 */
    case 0x6365D5A7u: return "PROGRAM FILES\\COMMON FILES";     /* ProgramFilesCommonX64 */
    case 0x0762D272u: return "USERS";                           /* UserProfiles */
    case 0xDFDF76A2u: return "USERS\\PUBLIC";                   /* Public */
    case 0xC4AA340Du: return "USERS\\PUBLIC\\DESKTOP";          /* PublicDesktop */
    case 0xED4824AFu: return "USERS\\PUBLIC\\DOCUMENTS";        /* PublicDocuments */
    case 0xD65231B0u: return "SYSWOW64";                        /* SystemX86 */
    case 0xFD228CB7u: return "FONTS";                           /* Fonts */
    case 0xA520A1A4u: return "USERS\\SODOS\\APPDATA\\LOCALLOW"; /* LocalAppDataLow */
    case 0xA4115719u: return "PROGRAMDATA\\MICROSOFT\\WINDOWS\\START MENU"; /* CommonStartMenu */
    case 0x0139D44Eu: return "PROGRAMDATA\\MICROSOFT\\WINDOWS\\START MENU\\PROGRAMS"; /* CommonPrograms */
    case 0x625B53C3u: return "USERS\\SODOS\\START MENU";        /* StartMenu */
    case 0xA77F5D77u: return "USERS\\SODOS\\START MENU\\PROGRAMS"; /* Programs */
    case 0xF38BF404u: return "";                                /* Windows */
    case 0x1AC14E77u: return "SYSTEM32";                        /* System */
  }
  return 0;
}
static WINAPI long SHGetKnownFolderPath(const DWORD* id, DWORD fl, HANDLE tok, wchar16** out) {
  const char* rel = folder_for(id[0]);
  (void)fl;
  (void)tok;
  if (!rel) {
    if (wine_debug) wlogx("SHGetKnownFolderPath: pasta desconhecida ", id[0]);
    *out = 0;
    return (long)0x80070002;
  }
  *out = wdup8to16(folder_path(rel));
  return *out ? 0 : (long)0x8007000E;
}
static WINAPI long SHGetFolderPathW(HANDLE w, int csidl, HANDLE tok, DWORD fl, wchar16* out) {
  const char* rel;
  DWORD n = 260;
  (void)w; (void)tok; (void)fl;
  switch (csidl & 0xFF) {
    case 0x1C: rel = "USERS\\SODOS\\APPDATA\\LOCAL"; break;
    case 0x1A: rel = "USERS\\SODOS\\APPDATA\\ROAMING"; break;
    case 0x28: rel = "USERS\\SODOS"; break;
    case 0x00: case 0x10: rel = "@DESKTOP"; break;
    case 0x05: rel = "@DOCUMENTS"; break;
    case 0x27: rel = "@IMAGES"; break;
    case 0x0D: rel = "@MUSIC"; break;
    case 0x0E: rel = "@VIDEOS"; break;
    case 0x23: rel = "PROGRAMDATA"; break;
    case 0x26: rel = "PROGRAM FILES"; break;
    case 0x02: rel = "USERS\\SODOS\\START MENU\\PROGRAMS"; break;
    case 0x24: rel = ""; break;
    case 0x25: rel = "SYSTEM32"; break;
    case 0x29: rel = "SYSWOW64"; break;                     /* CSIDL_SYSTEMX86 (o servico do Office) */
    case 0x2A: rel = "PROGRAM FILES"; break;                /* CSIDL_PROGRAM_FILESX86 */
    case 0x2B: case 0x2C: rel = "PROGRAM FILES\\COMMON FILES"; break; /* CSIDL_PROGRAM_FILES_COMMON(X86) */
    case 0x14: rel = "FONTS"; break;                        /* CSIDL_FONTS */
    default: return (long)0x80070057;
  }
  return put16(folder_path(rel), out, &n) ? 0 : (long)0x8007007A;
}
/* SHGetSpecialFolderPath: o Chromium pega por delay-load; faltando, o gancho
 * de falha de delay-load dele aborta com int3 (o browser caiu enquanto se
 * digitava o e-mail no login). MAX_PATH no buffer. */
static WINAPI BOOL SHGetSpecialFolderPathW(HANDLE w, wchar16* out, int csidl, BOOL create) {
  (void)create;
  return out && SHGetFolderPathW(w, csidl, 0, 0, out) == 0;
}
static WINAPI BOOL SHGetSpecialFolderPathA(HANDLE w, char* out, int csidl, BOOL create) {
  wchar16 tmp[260];
  int n;
  (void)create;
  if (!out || SHGetFolderPathW(w, csidl, 0, 0, tmp) != 0) return 0;
  n = wutf16_to_8(tmp, -1, out, 259);
  out[n < 259 ? n : 259] = 0;
  return 1;
}
static WINAPI void CoTaskMemFree(void* p) { wheap_free(p); }
static WINAPI void* CoTaskMemAlloc(size_t n) { return wheap_alloc(n); }

/* CommandLineToArgvW: as regras de aspas e barras do CRT da Microsoft. */
static WINAPI wchar16** CommandLineToArgvW(const wchar16* cmd, int* argc) {
  size_t len = wstrlen16(cmd);
  wchar16** argv = (wchar16**)wzalloc((len / 2 + 2) * sizeof(wchar16*) + (len + 2) * 2);
  wchar16* d;
  const wchar16* s = cmd;
  int n = 0;
  if (!argv) return 0;
  d = (wchar16*)(argv + len / 2 + 2);
  while (*s) {
    int inq = 0;
    while (*s == ' ' || *s == '\t') s++;
    if (!*s) break;
    argv[n++] = d;
    while (*s && (inq || (*s != ' ' && *s != '\t'))) {
      int bs = 0;
      while (*s == '\\') {
        bs++;
        s++;
      }
      if (*s == '"') {
        int k;
        for (k = 0; k < bs / 2; k++) *d++ = '\\';
        if (bs & 1) *d++ = '"';
        else inq = !inq;
        s++;
      } else {
        while (bs-- > 0) *d++ = '\\';
        if (*s && (inq || (*s != ' ' && *s != '\t'))) *d++ = *s++;
      }
    }
    *d++ = 0;
  }
  argv[n] = 0;
  *argc = n;
  return argv;
}

/* ---------- COM minimo: sem objetos, tudo "classe nao registrada" ----------
 * O apartamento de cada thread fica no TEB, onde o combase do Windows guarda:
 * ReservedForOle aponta um OleTlsData com as flags em +0x14 (0x80 STA, 0x140
 * MTA). O Chromium le dali direto (base::win::GetComApartmentTypeForThread) e
 * da CHECK onde exige MTA: sem isso o downloader de componentes (Delivery
 * Optimization) derrubava o navegador. */
#define OLE_STA 0x80u
#define OLE_MTA 0x140u
static DWORD ole_flags(void) {
  uint8_t* d = *(uint8_t**)(wteb() + TEB_OLE);
  return d ? *(DWORD*)(d + 0x14) & (OLE_STA | OLE_MTA) : 0;
}
/* fl: COINIT_APARTMENTTHREADED (2) = STA; sem ele, MTA */
long wcom_init(DWORD fl) {
  uint8_t* t = wteb();
  DWORD want = (fl & 2) ? OLE_STA : OLE_MTA;
  DWORD* n = (DWORD*)(t + TEB_COINITS);
  DWORD have = ole_flags();
  if (*n && have) {
    if (have != want) return (long)0x80010106; /* RPC_E_CHANGED_MODE */
    ++*n;
    return 1; /* S_FALSE: ja estava */
  }
  memset(t + TEB_OLEDATA, 0, 64);
  *(DWORD*)(t + TEB_OLEDATA + 0x10) = (DWORD) * (uintptr_t*)(t + TEB_TID); /* apartment_id */
  *(DWORD*)(t + TEB_OLEDATA + 0x14) = want;
  *(uint8_t**)(t + TEB_OLE) = t + TEB_OLEDATA;
  *n = 1;
  return 0;
}
void wcom_uninit(void) {
  uint8_t* t = wteb();
  DWORD* n = (DWORD*)(t + TEB_COINITS);
  if (*n && !--*n) *(DWORD*)(t + TEB_OLEDATA + 0x14) = 0; /* o OleTlsData fica, sem apartamento */
}
static WINAPI long CoInitializeEx(void* r, DWORD fl) {
  (void)r;
  return wcom_init(fl);
}
static WINAPI long CoInitialize(void* r) {
  (void)r;
  return wcom_init(2);
}
static WINAPI void CoUninitialize(void) { wcom_uninit(); }
/* APTTYPE: 0 STA, 1 MTA; fora do COM, CO_E_NOTINITIALIZED e APTTYPE_CURRENT */
static WINAPI long CoGetApartmentType(int* type, int* qual) {
  DWORD f = ole_flags();
  if (!type || !qual) return (long)0x80070057; /* E_INVALIDARG */
  *qual = 0;
  if (f == OLE_STA || f == OLE_MTA) {
    *type = f == OLE_STA ? 0 : 1;
    return 0;
  }
  *type = -1;
  return (long)0x800401F0; /* CO_E_NOTINITIALIZED */
}
/* ---------- ShellLink (atalhos .lnk) ----------
 * CoCreateInstance(CLSID_ShellLink): IShellLinkA/W + IPersistFile, o que os
 * instaladores (Inno Setup: "Creating shortcuts") usam. O Save grava um .lnk
 * de verdade, so com textos (caminho relativo = alvo completo, pasta,
 * argumentos, descricao e icone): o Windows e o Explorer leem esse formato.
 * Antes: "CoCreateInstance failed; code 0x80040154" no fim da instalacao. */
#define SL_MAX 520
struct shlink {
  const void* vt_a;  /* IShellLinkA */
  const void* vt_w;  /* IShellLinkW */
  const void* vt_pf; /* IPersistFile */
  volatile long refs;
  wchar16 path[SL_MAX], args[SL_MAX * 2], dir[SL_MAX], desc[SL_MAX], icon[SL_MAX];
  int icon_idx, show;
  uint16_t hotkey;
};
static const uint8_t iid_unknown[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};
static const uint8_t iid_sla[16] = {0xEE, 0x14, 2, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};
static const uint8_t iid_slw[16] = {0xF9, 0x14, 2, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};
static const uint8_t iid_pf[16] = {0x0B, 1, 0, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};
static const uint8_t iid_persist[16] = {0x0C, 1, 0, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};
static const uint8_t clsid_shlink[16] = {0x01, 0x14, 2, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};

static struct shlink* sl_of(void* p, int which) { return (struct shlink*)((uint8_t*)p - which * sizeof(void*)); }
static void sl_w2w(wchar16* d, const wchar16* s, int max) {
  int i = 0;
  if (s)
    for (; s[i] && i < max - 1; i++) d[i] = s[i];
  d[i] = 0;
}
static void sl_a2w(wchar16* d, const char* s, int max) {
  int i = 0;
  if (s)
    for (; s[i] && i < max - 1; i++) d[i] = (uint8_t)s[i];
  d[i] = 0;
}
static void sl_w2a(char* d, const wchar16* s, int max) {
  int i = 0;
  if (!d || max <= 0) return;
  for (; s[i] && i < max - 1; i++) d[i] = s[i] < 256 ? (char)s[i] : '?';
  d[i] = 0;
}
static long sl_qi(struct shlink* o, const void* iid, void** out) {
  if (!out) return (long)0x80004003; /* E_POINTER */
  if (!memcmp(iid, iid_unknown, 16) || !memcmp(iid, iid_slw, 16)) *out = &o->vt_w;
  else if (!memcmp(iid, iid_sla, 16)) *out = &o->vt_a;
  else if (!memcmp(iid, iid_pf, 16) || !memcmp(iid, iid_persist, 16)) *out = &o->vt_pf;
  else {
    *out = 0;
    return (long)0x80004002; /* E_NOINTERFACE */
  }
  __sync_add_and_fetch(&o->refs, 1);
  return 0;
}
static DWORD sl_release(struct shlink* o) {
  long r = __sync_sub_and_fetch(&o->refs, 1);
  if (!r) k_free(o);
  return (DWORD)r;
}
/* Atalho no formato do SODOS: .LNK de texto, a primeira linha e o programa
 * que o desktop abre (como D:\USER\DEFAULT\DESKTOP\CLAUDE.LNK, que tem
 * "D:\RODACLAUDE.BAT"). A linha nao leva argumentos: com argumentos ou pasta
 * de trabalho, o comando vai para D:\WINE\ATALHOS\<nome>.BAT (cd + programa
 * entre aspas + argumentos) e o .LNK aponta para ele. */
static int sl_cat(char* d, int n, int max, const char* s) {
  while (*s && n < max - 1) d[n++] = *s++;
  d[n] = 0;
  return n;
}
static void sl_w2s(char* d, const wchar16* s, int max) {
  /* textos do atalho -> CP do SODOS (Latin-1 basta para caminhos e opcoes) */
  int i = 0;
  for (; s[i] && i < max - 1; i++) d[i] = s[i] < 256 ? (char)s[i] : '?';
  d[i] = 0;
}
static long sl_save(struct shlink* o, const wchar16* file) {
  char lnk[300], tgt[300], txt[1400], bat[300], name[120];
  const char* bn;
  int n = 0, rc, i;
  if (!file || !wpath16(file, lnk, (int)sizeof(lnk)) || !o->path[0]) return (long)0x80070057;
  if (!wpath16(o->path, tgt, (int)sizeof(tgt))) return (long)0x80070057;
  if (!o->args[0] && !o->dir[0]) {
    n = sl_cat(txt, 0, (int)sizeof(txt), tgt);
    n = sl_cat(txt, n, (int)sizeof(txt), "\r\n");
  } else {
    char dir[300], args[1100];
    /* nome do .BAT = nome do .LNK sem a extensao */
    bn = strrchr(lnk, '\\');
    bn = bn ? bn + 1 : lnk;
    for (i = 0; bn[i] && bn[i] != '.' && i < (int)sizeof(name) - 1; i++) name[i] = bn[i];
    name[i] = 0;
    k_mkdir("D:\\WINE\\ATALHOS");
    n = sl_cat(bat, 0, (int)sizeof(bat), "D:\\WINE\\ATALHOS\\");
    n = sl_cat(bat, n, (int)sizeof(bat), name);
    sl_cat(bat, n, (int)sizeof(bat), ".BAT");
    n = 0;
    if (o->dir[0] && wpath16(o->dir, dir, (int)sizeof(dir))) {
      n = sl_cat(txt, n, (int)sizeof(txt), strchr(dir, ' ') ? "cd \"" : "cd ");
      n = sl_cat(txt, n, (int)sizeof(txt), dir);
      n = sl_cat(txt, n, (int)sizeof(txt), strchr(dir, ' ') ? "\"\r\n" : "\r\n");
    }
    n = sl_cat(txt, n, (int)sizeof(txt), strchr(tgt, ' ') ? "\"" : "");
    n = sl_cat(txt, n, (int)sizeof(txt), tgt);
    n = sl_cat(txt, n, (int)sizeof(txt), strchr(tgt, ' ') ? "\"" : "");
    if (o->args[0]) {
      sl_w2s(args, o->args, (int)sizeof(args));
      n = sl_cat(txt, n, (int)sizeof(txt), " ");
      n = sl_cat(txt, n, (int)sizeof(txt), args);
    }
    n = sl_cat(txt, n, (int)sizeof(txt), "\r\n");
    if (k_fsave(bat, txt, n) < 0) return (long)0x80070005;
    n = sl_cat(txt, 0, (int)sizeof(txt), bat);
    n = sl_cat(txt, n, (int)sizeof(txt), "\r\n");
  }
  rc = k_fsave(lnk, txt, n);
  wlog("ShellLink: atalho do SODOS ", lnk);
  return rc < 0 ? (long)0x80070005 : 0; /* E_ACCESSDENIED */
}

/* --- IShellLinkW (posicao 1) --- */
#define SLW(p) sl_of(p, 1)
static WINAPI long slw_qi(void* p, const void* iid, void** out) { return sl_qi(SLW(p), iid, out); }
static WINAPI DWORD slw_addref(void* p) { return (DWORD)__sync_add_and_fetch(&SLW(p)->refs, 1); }
static WINAPI DWORD slw_release(void* p) { return sl_release(SLW(p)); }
static WINAPI long slw_getpath(void* p, wchar16* f, int n, void* fd, DWORD fl) {
  (void)fl;
  if (fd) memset(fd, 0, 592); /* WIN32_FIND_DATAW */
  if (f && n > 0) sl_w2w(f, SLW(p)->path, n);
  return SLW(p)->path[0] ? 0 : 1; /* S_FALSE sem caminho */
}
static WINAPI long sl_getidlist(void* p, void** id) {
  (void)p;
  if (id) *id = 0;
  return 1;
}
static WINAPI long sl_setidlist(void* p, const void* id) {
  (void)p; (void)id;
  return 0;
}
static WINAPI long slw_getdesc(void* p, wchar16* s, int n) {
  if (s && n > 0) sl_w2w(s, SLW(p)->desc, n);
  return 0;
}
static WINAPI long slw_setdesc(void* p, const wchar16* s) {
  sl_w2w(SLW(p)->desc, s, SL_MAX);
  return 0;
}
static WINAPI long slw_getdir(void* p, wchar16* s, int n) {
  if (s && n > 0) sl_w2w(s, SLW(p)->dir, n);
  return 0;
}
static WINAPI long slw_setdir(void* p, const wchar16* s) {
  sl_w2w(SLW(p)->dir, s, SL_MAX);
  return 0;
}
static WINAPI long slw_getargs(void* p, wchar16* s, int n) {
  if (s && n > 0) sl_w2w(s, SLW(p)->args, n);
  return 0;
}
static WINAPI long slw_setargs(void* p, const wchar16* s) {
  sl_w2w(SLW(p)->args, s, SL_MAX * 2);
  return 0;
}
static WINAPI long sla_gethotkey_any(struct shlink* o, uint16_t* h) {
  if (h) *h = o->hotkey;
  return 0;
}
static WINAPI long slw_gethotkey(void* p, uint16_t* h) { return sla_gethotkey_any(SLW(p), h); }
static WINAPI long slw_sethotkey(void* p, uint16_t h) {
  SLW(p)->hotkey = h;
  return 0;
}
static WINAPI long slw_getshow(void* p, int* s) {
  if (s) *s = SLW(p)->show ? SLW(p)->show : 1;
  return 0;
}
static WINAPI long slw_setshow(void* p, int s) {
  SLW(p)->show = s;
  return 0;
}
static WINAPI long slw_geticon(void* p, wchar16* s, int n, int* idx) {
  if (s && n > 0) sl_w2w(s, SLW(p)->icon, n);
  if (idx) *idx = SLW(p)->icon_idx;
  return 0;
}
static WINAPI long slw_seticon(void* p, const wchar16* s, int idx) {
  sl_w2w(SLW(p)->icon, s, SL_MAX);
  SLW(p)->icon_idx = idx;
  return 0;
}
static WINAPI long slw_setrel(void* p, const wchar16* s, DWORD r) {
  (void)p; (void)s; (void)r;
  return 0;
}
static WINAPI long sl_resolve(void* p, HANDLE h, DWORD fl) {
  (void)p; (void)h; (void)fl;
  return 0;
}
static WINAPI long slw_setpath(void* p, const wchar16* s) {
  sl_w2w(SLW(p)->path, s, SL_MAX);
  return 0;
}
static const void* const slw_vt[] = {
    (void*)slw_qi, (void*)slw_addref, (void*)slw_release, (void*)slw_getpath, (void*)sl_getidlist,
    (void*)sl_setidlist, (void*)slw_getdesc, (void*)slw_setdesc, (void*)slw_getdir, (void*)slw_setdir,
    (void*)slw_getargs, (void*)slw_setargs, (void*)slw_gethotkey, (void*)slw_sethotkey, (void*)slw_getshow,
    (void*)slw_setshow, (void*)slw_geticon, (void*)slw_seticon, (void*)slw_setrel, (void*)sl_resolve,
    (void*)slw_setpath};

/* --- IShellLinkA (posicao 0) --- */
#define SLA(p) sl_of(p, 0)
static WINAPI long sla_qi(void* p, const void* iid, void** out) { return sl_qi(SLA(p), iid, out); }
static WINAPI DWORD sla_addref(void* p) { return (DWORD)__sync_add_and_fetch(&SLA(p)->refs, 1); }
static WINAPI DWORD sla_release(void* p) { return sl_release(SLA(p)); }
static WINAPI long sla_getpath(void* p, char* f, int n, void* fd, DWORD fl) {
  (void)fl;
  if (fd) memset(fd, 0, 320); /* WIN32_FIND_DATAA */
  sl_w2a(f, SLA(p)->path, n);
  return SLA(p)->path[0] ? 0 : 1;
}
static WINAPI long sla_getdesc(void* p, char* s, int n) {
  sl_w2a(s, SLA(p)->desc, n);
  return 0;
}
static WINAPI long sla_setdesc(void* p, const char* s) {
  sl_a2w(SLA(p)->desc, s, SL_MAX);
  return 0;
}
static WINAPI long sla_getdir(void* p, char* s, int n) {
  sl_w2a(s, SLA(p)->dir, n);
  return 0;
}
static WINAPI long sla_setdir(void* p, const char* s) {
  sl_a2w(SLA(p)->dir, s, SL_MAX);
  return 0;
}
static WINAPI long sla_getargs(void* p, char* s, int n) {
  sl_w2a(s, SLA(p)->args, n);
  return 0;
}
static WINAPI long sla_setargs(void* p, const char* s) {
  sl_a2w(SLA(p)->args, s, SL_MAX * 2);
  return 0;
}
static WINAPI long sla_gethotkey(void* p, uint16_t* h) { return sla_gethotkey_any(SLA(p), h); }
static WINAPI long sla_sethotkey(void* p, uint16_t h) {
  SLA(p)->hotkey = h;
  return 0;
}
static WINAPI long sla_getshow(void* p, int* s) {
  if (s) *s = SLA(p)->show ? SLA(p)->show : 1;
  return 0;
}
static WINAPI long sla_setshow(void* p, int s) {
  SLA(p)->show = s;
  return 0;
}
static WINAPI long sla_geticon(void* p, char* s, int n, int* idx) {
  sl_w2a(s, SLA(p)->icon, n);
  if (idx) *idx = SLA(p)->icon_idx;
  return 0;
}
static WINAPI long sla_seticon(void* p, const char* s, int idx) {
  sl_a2w(SLA(p)->icon, s, SL_MAX);
  SLA(p)->icon_idx = idx;
  return 0;
}
static WINAPI long sla_setrel(void* p, const char* s, DWORD r) {
  (void)p; (void)s; (void)r;
  return 0;
}
static WINAPI long sla_setpath(void* p, const char* s) {
  sl_a2w(SLA(p)->path, s, SL_MAX);
  return 0;
}
static const void* const sla_vt[] = {
    (void*)sla_qi, (void*)sla_addref, (void*)sla_release, (void*)sla_getpath, (void*)sl_getidlist,
    (void*)sl_setidlist, (void*)sla_getdesc, (void*)sla_setdesc, (void*)sla_getdir, (void*)sla_setdir,
    (void*)sla_getargs, (void*)sla_setargs, (void*)sla_gethotkey, (void*)sla_sethotkey, (void*)sla_getshow,
    (void*)sla_setshow, (void*)sla_geticon, (void*)sla_seticon, (void*)sla_setrel, (void*)sl_resolve,
    (void*)sla_setpath};

/* --- IPersistFile (posicao 2) --- */
#define SLP(p) sl_of(p, 2)
static WINAPI long slp_qi(void* p, const void* iid, void** out) { return sl_qi(SLP(p), iid, out); }
static WINAPI DWORD slp_addref(void* p) { return (DWORD)__sync_add_and_fetch(&SLP(p)->refs, 1); }
static WINAPI DWORD slp_release(void* p) { return sl_release(SLP(p)); }
static WINAPI long slp_getclassid(void* p, void* id) {
  (void)p;
  if (id) memcpy(id, clsid_shlink, 16);
  return 0;
}
static WINAPI long slp_isdirty(void* p) {
  (void)p;
  return 0;
}
static WINAPI long slp_load(void* p, const wchar16* f, DWORD mode) {
  (void)p; (void)f; (void)mode;
  return (long)0x80004001; /* E_NOTIMPL: so gravamos */
}
static WINAPI long slp_save(void* p, const wchar16* f, BOOL remember) {
  (void)remember;
  return sl_save(SLP(p), f);
}
static WINAPI long slp_savecompleted(void* p, const wchar16* f) {
  (void)p; (void)f;
  return 0;
}
static WINAPI long slp_getcurfile(void* p, wchar16** f) {
  (void)p;
  if (f) *f = 0;
  return 1;
}
static const void* const slp_vt[] = {(void*)slp_qi,     (void*)slp_addref, (void*)slp_release,
                                     (void*)slp_getclassid, (void*)slp_isdirty, (void*)slp_load,
                                     (void*)slp_save,   (void*)slp_savecompleted, (void*)slp_getcurfile};

static int wshelllink_create(const void* clsid, const void* iid, void** out) {
  struct shlink* o;
  if (memcmp(clsid, clsid_shlink, 16)) return 0;
  o = (struct shlink*)k_malloc(sizeof(*o));
  if (!o) return 0;
  memset(o, 0, sizeof(*o));
  o->vt_a = sla_vt;
  o->vt_w = slw_vt;
  o->vt_pf = slp_vt;
  o->refs = 0;
  if (sl_qi(o, iid ? iid : iid_unknown, out) != 0) {
    k_free(o);
    return 0;
  }
  return 1;
}
int wmf_cocreate(const void* clsid, void** out); /* mf.c */
int wacc_cocreate(const void* clsid, const void* iid, void** out); /* fill.c */
int wxml_cocreate(const void* clsid, const void* iid, void** out, int* res); /* wxml.c */
int wds_cocreate(const void* clsid, const void* iid, void** out, int* res); /* dshow.c */
static WINAPI long CoCreateInstance(const void* clsid, void* outer, DWORD ctx, const void* iid, void** out) {
  (void)outer;
  (void)ctx;
  (void)iid;
  if (wine_debug) wlogx("CoCreateInstance: classe ", *(const DWORD*)clsid);
  *out = 0;
  if (wshelllink_create(clsid, iid, out)) return 0; /* atalhos .lnk */
  if (wpicker_create(clsid, out)) return 0;
  if (wmf_cocreate(clsid, out)) return 0; /* webcam (mf.c) */
  {
    int r = 0;
    if (wds_cocreate(clsid, iid, out, &r)) return r; /* webcam pelo DirectShow (dshow.c) */
  }
  if (waudio_cocreate(clsid, out)) return 0; /* som (wasapi.c) */
  {
    int r = 0;
    if (wdsound_cocreate(clsid, iid, out, &r)) return r; /* DirectSound (dsound.c) */
  }
  if (wtsf_cocreate(clsid, out)) return 0;   /* TSF: perfis de teclado (winrt.c) */
  if (wacc_cocreate(clsid, iid, out)) return 0; /* oleacc: IAccPropServices (fill.c) */
  {
    int r = 0;
    if (wxml_cocreate(clsid, iid, out, &r)) return r; /* MSXML: DOMDocument (wxml.c) */
  }
  if (wie_cocreate(clsid, iid, out)) return 0;  /* IE embutido (mshtml.c) */
  {
    int r = 0;
    if (wwic_cocreate(clsid, iid, out, &r)) return r; /* WIC (wic.c) */
  }
  return (long)0x80040154; /* REGDB_E_CLASSNOTREG */
}

/* CoGetClassObject: uma IClassFactory que cria pelo CoCreateInstance acima.
 * O CLR do .NET Framework cria os objetos COM por aqui (Activator.CreateInstance
 * de um tipo COM: ComClassFactory), e nao pelo CoCreateInstance. Era o stub
 * E_NOTIMPL do k32.c: o WebBrowser do WPF (ZLauncher do Point Blank, botao
 * INSTALL) caia em NotImplementedException. A classe so ganha fabrica se o
 * CoCreateInstance a conhece (cria uma e solta), para quem testa o retorno. */
struct wclassfac {
  const void* vt;
  volatile long refs;
  uint8_t clsid[16];
};
static const uint8_t iid_iunknown[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};
static const uint8_t iid_iclassfactory[16] = {1, 0, 0, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};
static WINAPI long cf_qi(struct wclassfac* f, const void* iid, void** out) {
  if (!out) return (long)0x80004003; /* E_POINTER */
  if (!memcmp(iid, iid_iunknown, 16) || !memcmp(iid, iid_iclassfactory, 16)) {
    __sync_fetch_and_add(&f->refs, 1);
    *out = f;
    return 0;
  }
  *out = 0;
  return (long)0x80004002; /* E_NOINTERFACE */
}
static WINAPI DWORD cf_addref(struct wclassfac* f) { return (DWORD)__sync_add_and_fetch(&f->refs, 1); }
static WINAPI DWORD cf_release(struct wclassfac* f) {
  long r = __sync_sub_and_fetch(&f->refs, 1);
  if (r == 0) k_free(f);
  return (DWORD)r;
}
static WINAPI long cf_create(struct wclassfac* f, void* outer, const void* iid, void** out) {
  if (!out) return (long)0x80004003;
  *out = 0;
  if (outer) return (long)0x80040110; /* CLASS_E_NOAGGREGATION */
  return CoCreateInstance(f->clsid, 0, 1, iid ? iid : iid_iunknown, out);
}
static WINAPI long cf_lock(struct wclassfac* f, BOOL lock) {
  (void)f;
  (void)lock;
  return 0;
}
static const void* const cf_vt[5] = {(void*)cf_qi, (void*)cf_addref, (void*)cf_release, (void*)cf_create,
                                     (void*)cf_lock};
static WINAPI long CoGetClassObject(const void* clsid, DWORD ctx, void* server, const void* iid, void** out) {
  struct wclassfac* f;
  void* probe = 0;
  long hr;
  (void)server;
  if (!out) return (long)0x80004003;
  *out = 0;
  hr = CoCreateInstance(clsid, 0, ctx, iid_iunknown, &probe);
  if (wine_debug) wlogx("CoGetClassObject: classe ", *(const DWORD*)clsid);
  if (hr != 0 || !probe) return hr ? hr : (long)0x80040154;
  ((DWORD(WINAPI*)(void*))(*(void***)probe)[2])(probe); /* Release */
  f = (struct wclassfac*)k_malloc(sizeof(*f));
  if (!f) return (long)0x8007000E;
  f->vt = cf_vt;
  f->refs = 1;
  memcpy(f->clsid, clsid, 16);
  hr = cf_qi(f, iid ? iid : iid_iclassfactory, out);
  cf_release(f);
  return hr;
}
/* RO_INIT_SINGLETHREADED (0) = STA, RO_INIT_MULTITHREADED (1) = MTA */
static WINAPI long RoInitialize(int type) { return wcom_init(type ? 0 : 2); }
static WINAPI void RoUninitialize(void) { wcom_uninit(); }

#define S(n) {#n, (void*)n}
const struct wine_sym sys_syms[] = {
    S(ProcessPrng), S(SystemFunction036), S(BCryptGenRandom), S(BCryptGetFipsAlgorithmMode), S(rand_s), S(RtlGetVersion),
    S(RtlGetNtVersionNumbers), S(GetVersionExW), S(GetVersionExA), S(RtlGetCurrentPeb),
    S(IsWow64Process), S(IsWow64Process2), S(FindActCtxSectionStringW), S(Wow64DisableWow64FsRedirection), S(Wow64RevertWow64FsRedirection),
    S(Wow64EnableWow64FsRedirection), S(GetProductInfo), S(RtlNtStatusToDosError),
    S(timeBeginPeriod), S(timeEndPeriod), S(timeGetTime), S(timeSetEvent), S(timeKillEvent), S(timeGetDevCaps),
    {"DirectSoundEnumerateA", (void*)DirectSoundEnumerateA}, {"DirectSoundEnumerateW", (void*)DirectSoundEnumerateW},
    {"DirectSoundCaptureEnumerateA", (void*)DirectSoundCaptureEnumerateA},
    {"DirectSoundCaptureEnumerateW", (void*)DirectSoundCaptureEnumerateW},
    {"DirectSoundCreate", (void*)DirectSoundCreate}, {"DirectSoundCreate8", (void*)DirectSoundCreate8},
    {"DirectSoundCaptureCreate", (void*)DirectSoundCaptureCreate},
    {"DirectSoundCaptureCreate8", (void*)DirectSoundCaptureCreate8}, S(GetUserNameW), S(GetComputerNameW),
    S(GetComputerNameExW), S(GetUserProfileDirectoryW), S(OpenProcessToken), S(OpenThreadToken),
    S(GetTokenInformation), S(ConvertSidToStringSidW), S(GetLengthSid), S(IsValidSid), S(CopySid),
    S(EqualSid), S(AllocateAndInitializeSid), S(FreeSid), S(CheckTokenMembership),
    S(GlobalAlloc), S(GlobalFree), S(GlobalLock), S(GlobalUnlock), S(SHGetKnownFolderPath),
    S(SHGetFolderPathW), S(SHGetSpecialFolderPathW), S(SHGetSpecialFolderPathA), S(CoTaskMemFree), S(CoTaskMemAlloc), S(CommandLineToArgvW),
    S(CoInitializeEx), S(CoInitialize), S(CoUninitialize), S(CoGetApartmentType), S(CoCreateInstance), S(CoGetClassObject), S(RoInitialize),
    S(RoUninitialize),
    {0, 0}};
