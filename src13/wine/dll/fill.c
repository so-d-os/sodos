/*
 * fill.c - Complementos que o Claude Desktop (Chromium) chama no caminho
 * normal e que antes caiam no stub fatal (STATUS_ENTRYPOINT_NOT_FOUND).
 * Cada um faz o que o Windows faria ou falha com o codigo que o Chromium
 * espera e trata (sem servico, sem suporte).
 */
#include <so.h>
#include <stdio.h>
#include <string.h>
#include "wine_int.h"
#define PROPVAR_SZ (sizeof(void*) == 8 ? 24u : 16u) /* PROPVARIANT do Windows */

#define LOOKF(t, n) ((t)builtin_lookup(n))

/* ---------- SList (pilha atomica do ntdll) ----------
 * SLIST_HEADER: 16 bytes; aqui [0] = primeiro item, [1] = profundidade. A
 * trava global basta (o Windows usa cmpxchg16b). */
struct slist_entry {
  struct slist_entry* next;
};
static volatile int sl_lock;
static void sl_take(void) {
  wglock(&sl_lock);
}
static void sl_give(void) { wgunlock(&sl_lock); }

/* SLIST_HEADER: x64 = {Next 8, Depth 2 em +8, ...} (16 bytes); x86 =
 * {Next 4, Depth 2, Sequence 2} (8 bytes) */
#ifdef __i386__
#define SL_NEXT(h) (((uint32_t*)(h))[0])
#define SL_DEPTH(h) (((uint16_t*)(h))[2])
#else
#define SL_NEXT(h) (((uint64_t*)(h))[0])
#define SL_DEPTH(h) (*(uint16_t*)((uint64_t*)(h) + 1))
#endif
static WINAPI struct slist_entry* InterlockedPushEntrySList(void* head, struct slist_entry* e) {
  struct slist_entry* old;
  sl_take();
  old = (struct slist_entry*)(uintptr_t)SL_NEXT(head);
  e->next = old;
  SL_NEXT(head) = (uintptr_t)e;
  SL_DEPTH(head)++;
  sl_give();
  return old;
}
static WINAPI struct slist_entry* InterlockedPopEntrySList(void* head) {
  struct slist_entry* e;
  sl_take();
  e = (struct slist_entry*)(uintptr_t)SL_NEXT(head);
  if (e) {
    SL_NEXT(head) = (uintptr_t)e->next;
    SL_DEPTH(head)--;
  }
  sl_give();
  return e;
}
static WINAPI struct slist_entry* InterlockedFlushSList(void* head) {
  struct slist_entry* e;
  sl_take();
  e = (struct slist_entry*)(uintptr_t)SL_NEXT(head);
  SL_NEXT(head) = 0;
  SL_DEPTH(head) = 0;
  sl_give();
  return e;
}
static WINAPI uint16_t QueryDepthSList(void* head) { return SL_DEPTH(head); }
static WINAPI struct slist_entry* InterlockedPushListSListEx(void* head, struct slist_entry* first,
                                                            struct slist_entry* last, DWORD count) {
  struct slist_entry* old;
  sl_take();
  old = (struct slist_entry*)(uintptr_t)SL_NEXT(head);
  last->next = old;
  SL_NEXT(head) = (uintptr_t)first;
  SL_DEPTH(head) = (uint16_t)(SL_DEPTH(head) + count);
  sl_give();
  return old;
}

/* ---------- Winsock: servicos de nome (NLA) ----------
 * O Chromium usa para saber se a rede mudou; sem servico ele cai para outro
 * metodo. */
static WINAPI int WSALookupServiceBeginW(void* restr, DWORD fl, HANDLE* h) {
  (void)restr;
  (void)fl;
  if (h) *h = 0;
  wset_lasterr(10108); /* WSASERVICE_NOT_FOUND */
  return -1;
}
static WINAPI int WSALookupServiceNextW(HANDLE h, DWORD fl, DWORD* len, void* res) {
  (void)h; (void)fl; (void)len; (void)res;
  wset_lasterr(10110); /* WSA_E_NO_MORE */
  return -1;
}
static WINAPI int WSALookupServiceEnd(HANDLE h) {
  (void)h;
  return 0;
}
static WINAPI int WSANSPIoctl(HANDLE h, DWORD code, void* in, DWORD nin, void* out, DWORD nout, DWORD* got,
                              void* comp) {
  (void)h; (void)code; (void)in; (void)nin; (void)out; (void)nout; (void)comp;
  if (got) *got = 0;
  wset_lasterr(10045); /* WSAEOPNOTSUPP */
  return -1;
}

/* ---------- arquivos ---------- */
/* Vigia de pasta (fs.watch do Node, FilePathWatcher do Chromium). Ainda sem
 * aviso de mudanca: o pedido com OVERLAPPED fica pendente para sempre (como
 * numa pasta que nada muda) e so termina cancelado, no CancelIo ou no
 * CloseHandle, com STATUS_CANCELLED na porta de conclusao. Antes devolvia
 * ERROR_INVALID_FUNCTION e o caminho de erro do libuv derrubava o Claude
 * Desktop ao vigiar .git\refs de um repositorio (escrita no endereco 8).
 * Sem OVERLAPPED (esperaria para sempre) continua recusando. */
struct ov_rdc {
  uintptr_t internal, internal_high;
  DWORD off, off_high;
  HANDLE event;
};
int wiocp_post(struct wobj* port, DWORD bytes, uintptr_t key, void* ov);
int wdir_watch_cancel(struct wobj* f) {
  struct ov_rdc* ov;
  uintptr_t evh;
  if (!f) return 0;
  wlock();
  ov = (struct ov_rdc*)f->watch_ov;
  f->watch_ov = 0;
  wunlock();
  if (!ov) return 0;
  ov->internal = 0xC0000120u; /* STATUS_CANCELLED */
  ov->internal_high = 0;
  evh = (uintptr_t)ov->event;
  if (f->p1 && !(evh & 1)) wiocp_post((struct wobj*)f->p1, 0, (uintptr_t)f->u1, ov);
  if (evh & ~(uintptr_t)1) {
    typedef BOOL(WINAPI * se_fn)(HANDLE);
    se_fn se = (se_fn)builtin_lookup("SetEvent");
    if (se) se((HANDLE)(evh & ~(uintptr_t)1));
  }
  wsignal_global();
  return 1;
}
static WINAPI BOOL ReadDirectoryChangesW(HANDLE h, void* buf, DWORD len, BOOL sub, DWORD filter, DWORD* got,
                                         void* ovp, void* comp) {
  struct wobj* f = wh_get(h, OBJ_FILE);
  struct ov_rdc* ov = (struct ov_rdc*)ovp;
  (void)buf; (void)len; (void)sub; (void)filter;
  if (got) *got = 0;
  if (!f || !f->is_dir) {
    wset_lasterr(6); /* ERROR_INVALID_HANDLE */
    return 0;
  }
  if (!ov) {
    wset_lasterr(1); /* ERROR_INVALID_FUNCTION: sem aviso sincrono */
    return 0;
  }
  if (comp) {
    /* Com rotina de conclusao (APC; o @parcel/watcher do Cursor usa): fica
     * pendente e nunca avisa, como a vigia por OVERLAPPED. O hEvent e do
     * programa (o watcher guarda nele um ponteiro), entao nao entra em
     * watch_ov: o cancelamento nao mexe nele. Recusar derrubava o processo
     * (excecao C++ do watcher sem quem a trate). */
    ov->internal = 0x103; /* STATUS_PENDING */
    ov->internal_high = 0;
    if (wine_debug >= 2) wlog("ReadDirectoryChangesW (rotina de conclusao): pendente em ", f->path ? f->path : "?");
    wset_lasterr(997);
    return 1;
  }
  ov->internal = 0x103; /* STATUS_PENDING */
  ov->internal_high = 0;
  wlock();
  f->watch_ov = ov;
  wunlock();
  if (wine_debug >= 2) wlog("ReadDirectoryChangesW: vigia pendente em ", f->path ? f->path : "?");
  wset_lasterr(997); /* ERROR_IO_PENDING */
  return 1;
}
static WINAPI BOOL CancelSynchronousIo(HANDLE t) {
  (void)t;
  wset_lasterr(1168); /* ERROR_NOT_FOUND: nenhuma E/S sincrona pendente */
  return 0;
}
/* um usuario, sem compartilhamento entre maquinas: travas sempre concedidas */
void wfile_lock_sync(HANDLE h); /* file.c: quem trava divide o arquivo */
static WINAPI BOOL LockFile(HANDLE h, DWORD lo, DWORD hi, DWORD nlo, DWORD nhi) {
  (void)lo; (void)hi; (void)nlo; (void)nhi;
  wfile_lock_sync(h);
  return 1;
}
static WINAPI BOOL UnlockFile(HANDLE h, DWORD lo, DWORD hi, DWORD nlo, DWORD nhi) {
  (void)h; (void)lo; (void)hi; (void)nlo; (void)nhi;
  return 1;
}

long wfile_setinfo(HANDLE h, int cls, const void* buf, DWORD len); /* file.c */
typedef BOOL(WINAPI* sfpe_fn)(HANDLE, int64_t, int64_t*, DWORD);
typedef BOOL(WINAPI* seof_fn)(HANDLE);
static WINAPI BOOL SetFileInformationByHandle(HANDLE h, int cls, void* buf, DWORD len) {
  switch (cls) {
    case 0: /* FileBasicInfo: o FAT daqui nao guarda; so a data das travas */
      wfile_setinfo(h, 4, buf, len);
      return 1;
    case 3: /* FileRenameInfo */
    case 4: /* FileDispositionInfo */
    case 21: /* FileDispositionInfoEx */
    case 22: { /* FileRenameInfoEx */
      long st = wfile_setinfo(h, cls == 3 ? 10 : cls == 4 ? 13 : cls == 21 ? 64 : 65, buf, len);
      if (st) {
        wset_lasterr(st == (long)0xC0000035   ? 183u  /* ALREADY_EXISTS */
                     : st == (long)0xC0000101 ? 145u  /* DIR_NOT_EMPTY */
                     : st == (long)0xC0000034 ? 2u    /* FILE_NOT_FOUND */
                     : st == (long)0xC000003A ? 3u    /* PATH_NOT_FOUND */
                     : st == (long)0xC00000D4 ? 17u   /* NOT_SAME_DEVICE */
                     : st == (long)0xC000007F ? 112u  /* DISK_FULL */
                                              : 5u);  /* ACCESS_DENIED */
        return 0;
      }
      return 1;
    }
    case 5: /* FileAllocationInfo: reserva, nada a fazer */
      return 1;
    case 6: { /* FileEndOfFileInfo */
      sfpe_fn sp = LOOKF(sfpe_fn, "SetFilePointerEx");
      seof_fn se = LOOKF(seof_fn, "SetEndOfFile");
      int64_t cur = 0;
      if (len < 8 || !sp || !se) break;
      if (!sp(h, 0, &cur, 1)) return 0;
      if (!sp(h, *(int64_t*)buf, 0, 0) || !se(h)) return 0;
      sp(h, cur, 0, 0);
      return 1;
    }
  }
  wset_lasterr(50); /* ERROR_NOT_SUPPORTED */
  return 0;
}
/* "D:\pasta\arq" -> "D:\" */
static WINAPI BOOL GetVolumePathNameW(const wchar16* path, wchar16* out, DWORD n) {
  if (!path || !out || n < 4) {
    wset_lasterr(87);
    return 0;
  }
  if (path[0] && path[1] == ':') {
    out[0] = path[0];
  } else {
    out[0] = 'D';
  }
  out[1] = ':';
  out[2] = '\\';
  out[3] = 0;
  return 1;
}
typedef BOOL(WINAPI* mfe_fn)(const wchar16*, const wchar16*, DWORD);
static WINAPI BOOL ReplaceFileW(const wchar16* replaced, const wchar16* repl, const wchar16* backup, DWORD fl,
                                void* x, void* y) {
  mfe_fn mv = LOOKF(mfe_fn, "MoveFileExW");
  (void)fl; (void)x; (void)y;
  if (!mv) {
    wset_lasterr(50);
    return 0;
  }
  if (backup) mv(replaced, backup, 1);
  return mv(repl, replaced, 1); /* MOVEFILE_REPLACE_EXISTING */
}


/* ---------- IPHLPAPI: avisos de mudanca de rede ----------
 * O endereco do SODOS nao muda durante a sessao: o aviso fica pendente para
 * sempre (como no Windows sem mudanca) e o cancelamento sempre da certo. */
#define NO_ERROR 0
static WINAPI DWORD NotifyAddrChange(HANDLE* h, void* ov) {
  if (h) *h = 0;
  return ov ? 997u : 50u; /* ERROR_IO_PENDING; sincrono: ERROR_NOT_SUPPORTED */
}
static WINAPI BOOL CancelIPChangeNotify(void* ov) {
  (void)ov;
  return 1;
}
static WINAPI DWORD NotifyIpInterfaceChange(int fam, void* cb, void* ctx, BOOL initial, HANDLE* h) {
  (void)fam; (void)cb; (void)ctx; (void)initial;
  if (h) *h = (HANDLE)(uintptr_t)0x1F1F0001u;
  return NO_ERROR;
}
static WINAPI DWORD CancelMibChangeNotify2(HANDLE h) {
  (void)h;
  return NO_ERROR;
}
static WINAPI DWORD ConvertInterfaceIndexToLuid(DWORD idx, uint64_t* luid) {
  if (!luid) return 87;
  *luid = ((uint64_t)6 << 48) | idx; /* IF_TYPE_ETHERNET_CSMACD */
  return NO_ERROR;
}
static WINAPI DWORD ConvertInterfaceLuidToNameW(const uint64_t* luid, wchar16* out, size_t n) {
  static const char nm[] = "ethernet_0";
  size_t i;
  (void)luid;
  if (!out || n < sizeof(nm)) return 122; /* ERROR_INSUFFICIENT_BUFFER */
  for (i = 0; i < sizeof(nm); i++) out[i] = (wchar16)nm[i];
  return NO_ERROR;
}
static WINAPI DWORD GetBestRoute2(void* a, DWORD b, void* c, void* d, DWORD e, void* f, void* g) {
  (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g;
  return 1168; /* ERROR_NOT_FOUND */
}
static WINAPI DWORD GetInterfaceInfo(void* t, DWORD* len) {
  (void)t;
  (void)len;
  return 232; /* ERROR_NO_DATA */
}
static WINAPI char* if_indextoname(DWORD idx, char* out) {
  static const char nm[] = "ethernet_0";
  (void)idx;
  if (!out) return 0;
  memcpy(out, nm, sizeof(nm));
  return out;
}
static WINAPI DWORD if_nametoindex(const char* n) {
  (void)n;
  return 1;
}

/* ---------- user32 ---------- */
typedef int(WINAPI* gsm_fn)(int);
typedef BOOL(WINAPI* gcp_fn)(int32_t*);
typedef DWORD(WINAPI* gtc_fn)(void);
static int screen(int i) {
  gsm_fn f = LOOKF(gsm_fn, "GetSystemMetrics");
  return f ? f(i) : (i ? 768 : 1024);
}
static DWORD ticks(void) { return (DWORD)wnow_ms(); }
static WINAPI DWORD GetDoubleClickTime(void) { return 500; }
static WINAPI DWORD GetMessagePos(void) {
  gcp_fn f = LOOKF(gcp_fn, "GetCursorPos");
  int32_t pt[2] = {0, 0};
  if (f) f(pt);
  return ((DWORD)(pt[1] & 0xFFFF) << 16) | (DWORD)(pt[0] & 0xFFFF);
}
static WINAPI DWORD GetMessageTime(void) { return ticks(); }
static WINAPI intptr_t GetMessageExtraInfo(void) { return 0; }
#define HKL_US ((HANDLE)(uintptr_t)0x04090409u)
static WINAPI HANDLE GetKeyboardLayout(DWORD tid) {
  (void)tid;
  return HKL_US;
}
static WINAPI int GetKeyboardLayoutList(int n, HANDLE* list) {
  if (n > 0 && list) list[0] = HKL_US;
  return 1;
}
static WINAPI BOOL GetKeyboardLayoutNameW(wchar16* out) {
  static const char nm[] = "00000409";
  int i;
  if (!out) return 0;
  for (i = 0; i < 9; i++) out[i] = (wchar16)nm[i];
  return 1;
}
static WINAPI BOOL GetKeyboardState(uint8_t* st) {
  typedef short(WINAPI * gks_fn)(int);
  gks_fn f = LOOKF(gks_fn, "GetKeyState");
  int i;
  if (!st) return 0;
  for (i = 0; i < 256; i++) st[i] = f ? (uint8_t)(((f(i) & 0x8000) ? 0x80 : 0) | (f(i) & 1)) : 0;
  return 1;
}
static WINAPI BOOL SetKeyboardState(uint8_t* st) {
  (void)st;
  return 1;
}
static WINAPI BOOL GetLastInputInfo(DWORD* lii) {
  if (!lii) return 0;
  lii[1] = ticks();
  return 1;
}
static WINAPI BOOL TrackMouseEvent(void* t) {
  (void)t;
  return 1;
}
static WINAPI BOOL RegisterRawInputDevices(void* d, DWORD n, DWORD sz) {
  (void)d; (void)n; (void)sz;
  return 1;
}
static WINAPI DWORD GetRawInputDeviceList(void* l, DWORD* n, DWORD sz) {
  (void)l;
  (void)sz;
  if (n) *n = 0;
  return 0;
}
static WINAPI DWORD GetRawInputData(HANDLE h, DWORD cmd, void* d, DWORD* sz, DWORD hs) {
  (void)h; (void)cmd; (void)d; (void)sz; (void)hs;
  return 0xFFFFFFFFu;
}
static WINAPI DWORD GetRawInputDeviceInfoW(HANDLE h, DWORD cmd, void* d, DWORD* sz) {
  (void)h; (void)cmd; (void)d; (void)sz;
  return 0xFFFFFFFFu;
}
static WINAPI intptr_t DefRawInputProc(void* r, int n, DWORD h) {
  (void)r; (void)n; (void)h;
  return 0;
}
static WINAPI HANDLE RegisterPowerSettingNotification(HANDLE h, const void* g, DWORD fl) {
  (void)h; (void)g; (void)fl;
  return (HANDLE)(uintptr_t)0x1F1F0002u;
}
static WINAPI BOOL UnregisterPowerSettingNotification(HANDLE h) {
  (void)h;
  return 1;
}
static WINAPI HANDLE RegisterDeviceNotificationW(HANDLE h, void* f, DWORD fl) {
  (void)h; (void)f; (void)fl;
  return (HANDLE)(uintptr_t)0x1F1F0003u;
}
static WINAPI BOOL UnregisterDeviceNotification(HANDLE h) {
  (void)h;
  return 1;
}
static WINAPI void NotifyWinEvent(DWORD ev, HANDLE w, long o, long c) {
  (void)ev; (void)w; (void)o; (void)c;
}
static WINAPI BOOL AddClipboardFormatListener(HANDLE w) {
  (void)w;
  return 1;
}
static WINAPI BOOL RemoveClipboardFormatListener(HANDLE w) {
  (void)w;
  return 1;
}
static WINAPI BOOL AllowSetForegroundWindow(DWORD pid) {
  (void)pid;
  return 1;
}
/* SetLayeredWindowAttributes e UpdateLayeredWindow: user.c (desenham) */
static WINAPI BOOL GetLayeredWindowAttributes(HANDLE w, DWORD* key, uint8_t* a, DWORD* fl) {
  (void)w;
  if (key) *key = 0;
  if (a) *a = 255;
  if (fl) *fl = 0;
  return 1;
}
/* janela sem moldura do Chromium: a regiao recorta cantos; aqui o retangulo todo */
static WINAPI int SetWindowRgn(HANDLE w, HANDLE rgn, BOOL redraw) {
  (void)w; (void)rgn; (void)redraw;
  return 1;
}
static WINAPI int GetWindowRgn(HANDLE w, HANDLE rgn) {
  (void)w;
  (void)rgn;
  return 0; /* ERROR: sem regiao */
}
static WINAPI BOOL SetWindowDisplayAffinity(HANDLE w, DWORD a) {
  (void)w;
  (void)a;
  return 1;
}
static WINAPI BOOL GetWindowDisplayAffinity(HANDLE w, DWORD* a) {
  (void)w;
  if (a) *a = 0;
  return 1;
}
static WINAPI BOOL IsWindowArranged(HANDLE w) {
  (void)w;
  return 0;
}
static WINAPI DWORD MapVirtualKeyExW(DWORD code, DWORD type, HANDLE hkl) {
  (void)hkl;
  if (type == 2) { /* MAPVK_VK_TO_CHAR */
    if ((code >= 'A' && code <= 'Z') || (code >= '0' && code <= '9') || code == ' ') return code;
    return 0;
  }
  return 0;
}
static WINAPI DWORD MapVirtualKeyW(DWORD code, DWORD type) { return MapVirtualKeyExW(code, type, 0); }
static WINAPI int ToUnicodeEx(DWORD vk, DWORD sc, const uint8_t* st, wchar16* out, int n, DWORD fl, HANDLE hkl) {
  (void)vk; (void)sc; (void)st; (void)out; (void)n; (void)fl; (void)hkl;
  return 0;
}
static WINAPI BOOL GetPointerType(DWORD id, DWORD* t) {
  (void)id;
  if (t) *t = 4; /* PT_MOUSE */
  return 1;
}
static WINAPI BOOL GetPointerDevices(DWORD* n, void* d) {
  (void)d;
  if (n) *n = 0;
  return 1;
}
static WINAPI BOOL GetPointerDevice(HANDLE h, void* d) {
  (void)h;
  (void)d;
  return 0;
}
static WINAPI BOOL GetPointerPenInfo(DWORD id, void* d) {
  (void)id;
  (void)d;
  return 0;
}
static WINAPI BOOL RegisterPointerDeviceNotifications(HANDLE w, BOOL r) {
  (void)w;
  (void)r;
  return 1;
}
/* EnumThreadWindows: user.c */
HANDLE wicon_new(void); /* uimisc.c */
/* um handle novo, como no Windows (ver wicon_new); cursor copiado fica com a forma */
static WINAPI HANDLE CopyIcon(HANDLE h) {
  uintptr_t v = (uintptr_t)h;
  if (!h) return 0;
  return v >= 0x10020u && v <= 0x10046u && v != 0x10024u ? h : wicon_new();
}
static WINAPI BOOL GetCursorInfo(DWORD* ci) {
  gcp_fn f = LOOKF(gcp_fn, "GetCursorPos");
  if (!ci) return 0;
  ci[1] = 1; /* CURSOR_SHOWING */
  *(HANDLE*)(ci + 2) = 0;
  if (f) f((int32_t*)((uint8_t*)ci + 8 + sizeof(HANDLE))); /* CURSORINFO.ptScreenPos */
  return 1;
}
static WINAPI DWORD GetGuiResources(HANDLE p, DWORD fl) {
  (void)p;
  (void)fl;
  return 0;
}
static WINAPI long GetDisplayConfigBufferSizes(DWORD fl, DWORD* np, DWORD* nm) {
  (void)fl;
  if (np) *np = 0;
  if (nm) *nm = 0;
  return 50; /* ERROR_NOT_SUPPORTED */
}
static WINAPI long QueryDisplayConfig(DWORD fl, DWORD* np, void* p, DWORD* nm, void* m, void* t) {
  (void)fl; (void)np; (void)p; (void)nm; (void)m; (void)t;
  return 50;
}
static WINAPI long DisplayConfigGetDeviceInfo(void* r) {
  (void)r;
  return 50;
}
static void put16(wchar16* d, const char* s, int max) {
  int i;
  for (i = 0; s[i] && i < max - 1; i++) d[i] = (wchar16)s[i];
  d[i] = 0;
}
/* um monitor so: \\.\DISPLAY1 no tamanho da tela do WIN */
static WINAPI BOOL EnumDisplayDevicesW(const wchar16* dev, DWORD idx, uint8_t* dd, DWORD fl) {
  (void)fl;
  if (!dd || idx > 0) return 0;
  memset(dd + 4, 0, 840 - 4);
  if (!dev) {
    put16((wchar16*)(dd + 4), "\\\\.\\DISPLAY1", 32);
    put16((wchar16*)(dd + 68), "SODOS Display", 128);
    *(DWORD*)(dd + 324) = 1 | 4; /* ATTACHED_TO_DESKTOP | PRIMARY_DEVICE */
  } else {
    put16((wchar16*)(dd + 4), "\\\\.\\DISPLAY1\\Monitor0", 32);
    put16((wchar16*)(dd + 68), "Monitor SODOS", 128);
    *(DWORD*)(dd + 324) = 1 | 2; /* ACTIVE | ATTACHED */
  }
  return 1;
}
static WINAPI BOOL EnumDisplaySettingsExW(const wchar16* dev, DWORD mode, uint8_t* dm, DWORD fl) {
  (void)dev;
  (void)fl;
  if (!dm || (mode != 0xFFFFFFFFu && mode != 0xFFFFFFFEu && mode != 0)) return 0;
  memset(dm + 64, 0, 220 - 64);
  *(uint16_t*)(dm + 68) = 220; /* dmSize */
  *(DWORD*)(dm + 72) = 0x40000 | 0x80000 | 0x100000 | 0x400000 | 0x20; /* BITSPERPEL|PELSWIDTH|PELSHEIGHT|FREQ|POSITION */
  *(DWORD*)(dm + 168) = 32;
  *(DWORD*)(dm + 172) = (DWORD)screen(0);
  *(DWORD*)(dm + 176) = (DWORD)screen(1);
  *(DWORD*)(dm + 184) = 60;
  return 1;
}
static WINAPI BOOL EnumDisplaySettingsW(const wchar16* dev, DWORD mode, uint8_t* dm) {
  return EnumDisplaySettingsExW(dev, mode, dm, 0);
}
/* DEVMODEA (versao A, 156 bytes): os modos que a SDL 1.2 lista para o jogo.
 * Indice 0.. = alguns modos comuns e o da tela; ENUM_CURRENT/REGISTRY = a
 * tela. Trocar de modo nao muda nada no WIN: a imagem do OpenGL e escalada
 * para a janela (ogl.c) e o "tela cheia" maximiza a janela. */
static WINAPI BOOL EnumDisplaySettingsA(const char* dev, DWORD mode, uint8_t* dm) {
  static const int modes[][2] = {{640, 480}, {800, 600}, {1024, 768}, {1280, 720}, {1280, 1024}};
  int w, h, n = (int)(sizeof(modes) / sizeof(modes[0]));
  (void)dev;
  if (!dm) return 0;
  if (mode == 0xFFFFFFFFu || mode == 0xFFFFFFFEu) {
    w = screen(0);
    h = screen(1);
  } else if ((int)mode < n) {
    w = modes[mode][0];
    h = modes[mode][1];
  } else if ((int)mode == n) {
    w = screen(0);
    h = screen(1);
  } else {
    return 0;
  }
  memset(dm + 32, 0, 156 - 32);
  *(uint16_t*)(dm + 36) = 156;                                  /* dmSize */
  *(DWORD*)(dm + 40) = 0x40000 | 0x80000 | 0x100000 | 0x400000; /* BITSPERPEL|PELSWIDTH|PELSHEIGHT|FREQ */
  *(DWORD*)(dm + 104) = 32;
  *(DWORD*)(dm + 108) = (DWORD)w;
  *(DWORD*)(dm + 112) = (DWORD)h;
  *(DWORD*)(dm + 120) = 60;
  return 1;
}
/* ChangeDisplaySettings: sempre "certo" (DISP_CHANGE_SUCCESSFUL). Com
 * CDS_FULLSCREEN (4) a janela principal do programa maximiza no WIN; com
 * dm = 0 (volta ao modo do registro) ela restaura. */
static void cds_apply(const void* dm, DWORD fl) {
  if (!dm) wgui_want_max(0);
  else if (fl & 4) wgui_want_max(1);
}
static WINAPI int ChangeDisplaySettingsA(const void* dm, DWORD fl) {
  cds_apply(dm, fl);
  return 0;
}
static WINAPI int ChangeDisplaySettingsW(const void* dm, DWORD fl) {
  cds_apply(dm, fl);
  return 0;
}
static WINAPI int ChangeDisplaySettingsExA(const char* dev, const void* dm, HANDLE hw, DWORD fl, void* p) {
  (void)dev; (void)hw; (void)p;
  cds_apply(dm, fl);
  return 0;
}
static WINAPI int ChangeDisplaySettingsExW(const wchar16* dev, const void* dm, HANDLE hw, DWORD fl, void* p) {
  (void)dev; (void)hw; (void)p;
  cds_apply(dm, fl);
  return 0;
}
typedef HANDLE(WINAPI* mfp_fn)(int64_t, DWORD);
static WINAPI HANDLE MonitorFromRect(const int32_t* r, DWORD fl) {
  mfp_fn f = LOOKF(mfp_fn, "MonitorFromPoint");
  int64_t pt = r ? ((int64_t)(uint32_t)r[1] << 32) | (uint32_t)r[0] : 0;
  return f ? f(pt, fl | 2) : 0; /* MONITOR_DEFAULTTONEAREST */
}
typedef BOOL(WINAPI* gmi_fn)(HANDLE, void*);
static WINAPI BOOL GetMonitorInfoA(HANDLE m, uint8_t* mi) {
  gmi_fn f = LOOKF(gmi_fn, "GetMonitorInfoW");
  uint8_t w[104];
  DWORD cb;
  int i;
  if (!mi || !f) return 0;
  cb = *(DWORD*)mi;
  memset(w, 0, sizeof(w));
  *(DWORD*)w = 104;
  if (!f(m, w)) return 0;
  memcpy(mi + 4, w + 4, 36);
  if (cb >= 72)
    for (i = 0; i < 32; i++) mi[40 + i] = (uint8_t)((wchar16*)(w + 40))[i];
  return 1;
}
static WINAPI DWORD CharUpperA_(char* s) {
  if ((uintptr_t)s < 0x10000) {
    DWORD c = (DWORD)(uintptr_t)s;
    return c >= 'a' && c <= 'z' ? c - 32 : c;
  }
  {
    char* p;
    for (p = s; *p; p++)
      if (*p >= 'a' && *p <= 'z') *p -= 32;
  }
  return (DWORD)(uintptr_t)s;
}
static WINAPI BOOL RegisterHotKey(HANDLE w, int id, DWORD m, DWORD vk) {
  (void)w; (void)id; (void)m; (void)vk;
  return 1;
}
static WINAPI BOOL UnregisterHotKey(HANDLE w, int id) {
  (void)w;
  (void)id;
  return 1;
}
/* SetCursorPos: em user.c (guarda a diferenca para o GetCursorPos) */
static WINAPI BOOL ClipCursor(const void* r) {
  (void)r;
  return 1;
}
static WINAPI BOOL CloseTouchInputHandle(HANDLE h) {
  (void)h;
  return 1;
}
/* WindowFromDC: o de verdade fica no ogl.c. O stub que devolvia 0 vinha antes
 * na busca (fill_syms antes de ogl_syms) e o opengl32 do Mesa nao achava o
 * framebuffer da janela: DrvSetPixelFormat -> SetPixelFormat -> ... ate a
 * pilha acabar (triple fault, 14/12). */
static WINAPI BOOL InvertRect(HANDLE dc, const void* r) {
  (void)dc;
  (void)r;
  return 1;
}
static WINAPI BOOL DrawFrameControl(HANDLE dc, void* r, DWORD t, DWORD st) {
  (void)dc; (void)r; (void)t; (void)st;
  return 1;
}
static WINAPI BOOL PrintWindow(HANDLE w, HANDLE dc, DWORD fl) {
  (void)w; (void)dc; (void)fl;
  return 0;
}
static WINAPI int GetClipboardFormatNameW(DWORD f, wchar16* out, int n) {
  (void)f;
  if (out && n > 0) out[0] = 0;
  return 0;
}
static WINAPI BOOL UnregisterClassA(const char* n, HANDLE i) {
  (void)n;
  (void)i;
  return 1;
}

/* ---------- shcore / dwmapi ---------- */
static WINAPI long GetDpiForMonitor(HANDLE m, int type, DWORD* x, DWORD* y) {
  (void)m;
  (void)type;
  if (x) *x = 96;
  if (y) *y = 96;
  return 0;
}
static WINAPI long GetScaleFactorForMonitor(HANDLE m, int* sc) {
  (void)m;
  if (sc) *sc = 100;
  return 0;
}
static WINAPI BOOL DwmDefWindowProc(HANDLE w, DWORD m, uintptr_t wp, intptr_t lp, intptr_t* r) {
  (void)w; (void)m; (void)wp; (void)lp;
  if (r) *r = 0;
  return 0;
}
static WINAPI long DwmExtendFrameIntoClientArea(HANDLE w, const void* m) {
  (void)w;
  (void)m;
  return 0;
}
static WINAPI long DwmGetCompositionTimingInfo(HANDLE w, void* t) {
  (void)w;
  (void)t;
  return (long)0x80263001; /* DWM_E_COMPOSITIONDISABLED */
}

/* ---------- kernel32 / energia / sessao ---------- */
static WINAPI BOOL QueryUnbiasedInterruptTimePrecise(uint64_t* t) {
  if (!t) return 0;
  *t = wnow_ms() * 10000ull;
  return 1;
}
static WINAPI BOOL CompareObjectHandles(HANDLE a, HANDLE b) {
  return a == b || (wh_get(a, 0) && wh_get(a, 0) == wh_get(b, 0));
}
static WINAPI long CallNtPowerInformation(int lvl, void* in, DWORD nin, void* out, DWORD nout) {
  (void)lvl; (void)in; (void)nin; (void)out; (void)nout;
  return (long)0xC0000002; /* STATUS_NOT_IMPLEMENTED */
}
static WINAPI int PowerDeterminePlatformRoleEx(DWORD v) {
  (void)v;
  return 1; /* PlatformRoleDesktop */
}
static WINAPI BOOL WTSRegisterSessionNotification(HANDLE w, DWORD fl) {
  (void)w;
  (void)fl;
  return 1;
}
static WINAPI BOOL WTSUnRegisterSessionNotification(HANDLE w) {
  (void)w;
  return 1;
}
/* Token do usuario da sessao (so ha a 1, a do console). O servico do Office
 * (ClickToRunSvc) pede o token para aplicar a configuracao em nome do usuario;
 * com o stub devolvendo 0 a tarefa APPLYCONFIGURATION falhava (erro 0x57) e a
 * instalacao saia com 17004. O token e um objeto como o do OpenProcessToken. */
static WINAPI BOOL WTSQueryUserToken(DWORD sess, HANDLE* tok) {
  struct wobj* o;
  if (!tok) {
    wset_lasterr(87); /* ERROR_INVALID_PARAMETER */
    return 0;
  }
  *tok = 0;
  if (sess != 1 && sess != 0xFFFFFFFFu) {
    wset_lasterr(7022); /* ERROR_NO_TOKEN: sessao sem usuario */
    return 0;
  }
  o = wobj_new(OBJ_MISC);
  *tok = o ? wh_new(o) : 0;
  if (!*tok) wset_lasterr(8);
  return *tok != 0;
}
/* Terminal Services: o SODOS tem uma sessao so, a 1 ("Console", ativa,
 * usuario "sodos", como WTSGetActiveConsoleSessionId e GetUserNameW). O
 * ClickToRunSvc enumera as sessoes no fim da instalacao do Office para achar
 * o usuario da area de trabalho; o stub devolvia falha (16/12/2026). */
static wchar16* wts_str(const char* s, DWORD* n) {
  int i, l = (int)strlen(s);
  wchar16* w = (wchar16*)wzalloc((size_t)(l + 1) * 2);
  if (!w) return 0;
  for (i = 0; i < l; i++) w[i] = (wchar16)(unsigned char)s[i];
  if (n) *n = (DWORD)(l + 1) * 2;
  return w;
}
static WINAPI BOOL WTSQuerySessionInformationW(HANDLE s, DWORD id, int cls, wchar16** buf, DWORD* n) {
  const char* txt = 0;
  (void)s;
  if (!buf || !n) {
    wset_lasterr(87);
    return 0;
  }
  *buf = 0;
  *n = 0;
  if (id != 1 && id != 0xFFFFFFFFu) { /* WTS_CURRENT_SESSION = -1 */
    wset_lasterr(7022); /* ERROR_CTX_WINSTATION_NOT_FOUND */
    return 0;
  }
  switch (cls) {
    case 5: txt = "sodos"; break;   /* WTSUserName */
    case 6: txt = "Console"; break; /* WTSWinStationName */
    case 7: txt = "SODOS"; break;   /* WTSDomainName */
    case 0: case 1: case 2: case 3: case 10: txt = ""; break; /* programa, pasta... */
    case 4: case 8: case 16: {      /* WTSSessionId, WTSConnectState, WTSClientProtocolType */
      DWORD* v = (DWORD*)wzalloc(4);
      if (!v) break;
      *v = cls == 4 ? 1u : 0u;      /* WTSActive = 0; protocolo 0 = console */
      *buf = (wchar16*)v;
      *n = cls == 16 ? 2 : 4;
      return 1;
    }
  }
  if (!txt) {
    wset_lasterr(50);
    return 0;
  }
  *buf = wts_str(txt, n);
  return *buf != 0;
}
struct wts_session_w {
  DWORD id;
  wchar16* name;
  int state;
};
static WINAPI BOOL WTSEnumerateSessionsW(HANDLE s, DWORD res, DWORD ver, struct wts_session_w** out, DWORD* count) {
  struct wts_session_w* e;
  (void)s; (void)res; (void)ver;
  if (!out || !count) {
    wset_lasterr(87);
    return 0;
  }
  e = (struct wts_session_w*)wzalloc(sizeof(*e) + 16);
  if (!e) {
    wset_lasterr(8);
    return 0;
  }
  {
    wchar16* nm = (wchar16*)(e + 1);
    const char* c = "Console";
    int i;
    for (i = 0; c[i]; i++) nm[i] = (wchar16)c[i];
    e->name = nm;
  }
  e->id = 1;
  e->state = 0; /* WTSActive */
  *out = e;
  *count = 1;
  return 1;
}
static WINAPI void WTSFreeMemory(void* p) {
  if (p) k_free(p);
}

/* ---------- rstrtmgr (Restart Manager) ----------
 * Sem a DLL a carga atrasada dava stubs que devolvem 0 (ERROR_SUCCESS) sem
 * tocar nas saidas: o RmGetList "dava certo" com a contagem de processos em
 * lixo da pilha. O ClickToRunSvc do Office chama RmStartSession no STREAM e
 * caia logo depois com uma excecao C++ (abort, 16/12/2026). Aqui a sessao
 * abre e nenhum processo usa os arquivos: nada a fechar nem a reiniciar. */
static WINAPI DWORD RmStartSession(DWORD* h, DWORD fl, wchar16* key) {
  static const char hx[] = "0123456789abcdef";
  static volatile DWORD next = 1;
  DWORD id = __sync_fetch_and_add(&next, 1);
  int i;
  (void)fl;
  if (!h) return 87; /* ERROR_INVALID_PARAMETER */
  *h = id;
  if (key) { /* CCH_RM_SESSION_KEY: 32 hex + o zero */
    for (i = 0; i < 32; i++) key[i] = (wchar16)hx[(i < 8 ? id >> (28 - 4 * i) : (DWORD)(i * 7 + 3)) & 15];
    key[32] = 0;
  }
  return 0;
}
static WINAPI DWORD RmJoinSession(DWORD* h, const wchar16* key) {
  (void)key;
  if (!h) return 87;
  *h = 0x100;
  return 0;
}
static WINAPI DWORD RmEndSession(DWORD h) {
  (void)h;
  return 0;
}
static WINAPI DWORD RmRegisterResources(DWORD h, DWORD nf, const wchar16** f, DWORD na, void* a, DWORD ns,
                                        const wchar16** sv) {
  (void)h; (void)nf; (void)f; (void)na; (void)a; (void)ns; (void)sv;
  return 0;
}
static WINAPI DWORD RmGetList(DWORD h, DWORD* needed, DWORD* n, void* info, DWORD* reasons) {
  (void)h; (void)info;
  if (needed) *needed = 0;
  if (n) *n = 0;
  if (reasons) *reasons = 0; /* RmRebootReasonNone */
  return 0;
}
static WINAPI DWORD RmShutdown(DWORD h, DWORD fl, void* cb) {
  (void)h; (void)fl; (void)cb;
  return 0;
}
static WINAPI DWORD RmRestart(DWORD h, DWORD res, void* cb) {
  (void)h; (void)res; (void)cb;
  return 0;
}

/* ---------- ole32 / shell32 / shlwapi ---------- */
/* shlwapi #437 (o Chrome pede por ordinal, delay-load: sem ele, int3 na
 * checagem de dominio/gerencia). Windows 10 de estacao, fora de dominio, 64 bits
 * nativo: verdadeiro so para as familias "NT" e "ou mais novo". */
static WINAPI BOOL IsOS(DWORD os) {
  switch (os) {
    case 0:  /* OS_WIN32SORGREATER */
    case 1:  /* OS_NT */
    case 2:  /* OS_WIN95ORGREATER */
    case 3:  /* OS_NT4ORGREATER */
    case 4:  /* OS_WIN2000ORGREATER_ALT */
    case 5:  /* OS_WIN98ORGREATER */
    case 7:  /* OS_WIN2000ORGREATER */
    case 8:  /* OS_WIN2000PRO */
    case 18: /* OS_XPORGREATER */
    case 20: /* OS_PROFESSIONAL */
      return 1;
    default: /* OS_DOMAINMEMBER 28, OS_ANYSERVER 29, OS_WOW6432 30, servidor... */
      return 0;
  }
}
static WINAPI long PropVariantClear(void* pv) {
  if (pv) memset(pv, 0, PROPVAR_SZ);
  return 0;
}
static WINAPI long PropVariantCopy(void* d, const void* s) {
  if (!d || !s) return (long)0x80070057;
  memcpy(d, s, PROPVAR_SZ);
  return 0;
}
static WINAPI long CoRegisterInitializeSpy(void* spy, uint64_t* cookie) {
  (void)spy;
  if (cookie) *cookie = 1;
  return 0;
}
static WINAPI long CoRevokeInitializeSpy(uint64_t cookie) {
  (void)cookie;
  return 0;
}
static WINAPI long RoGetAgileReference(DWORD o, const void* iid, void* unk, void** out) {
  (void)o; (void)iid; (void)unk;
  if (out) *out = 0;
  return (long)0x80004001; /* E_NOTIMPL */
}
static WINAPI long SetCurrentProcessExplicitAppUserModelID(const wchar16* id) {
  (void)id;
  return 0;
}
static WINAPI long GetCurrentProcessExplicitAppUserModelID(wchar16** id) {
  if (id) *id = 0;
  return (long)0x80004005; /* E_FAIL: nenhum definido */
}
static WINAPI long SHGetPropertyStoreForWindow(HANDLE w, const void* iid, void** out) {
  (void)w;
  (void)iid;
  if (out) *out = 0;
  return (long)0x80004001;
}
static WINAPI wchar16* PathFindFileNameW(const wchar16* p) {
  const wchar16* b = p;
  if (!p) return 0;
  for (; *p; p++)
    if ((*p == '\\' || *p == '/' || *p == ':') && p[1]) b = p + 1;
  return (wchar16*)b;
}
static WINAPI wchar16* PathFindExtensionW(const wchar16* p) {
  const wchar16* dot = 0;
  if (!p) return 0;
  for (; *p; p++) {
    if (*p == '.') dot = p;
    else if (*p == '\\' || *p == '/' || *p == ' ') dot = 0;
  }
  return (wchar16*)(dot ? dot : p);
}
static WINAPI void PathRemoveExtensionW(wchar16* p) {
  wchar16* e = PathFindExtensionW(p);
  if (e && *e) *e = 0;
}
/* ---------- SHLWAPI: caminhos (05/12/26: o Installer.exe do Zoom usa a
 * familia Path*A e caia em "funcao nao implementada: PathAppendA") ---------- */
#define WPMAX 260
static size_t wl16(const wchar16* s) { size_t n = 0; while (s && s[n]) n++; return n; }
static int wsep(wchar16 c) { return c == '\\' || c == '/'; }
static int wabs(const wchar16* p) { return p && (wsep(p[0]) || (p[0] && p[1] == ':')); }
static WINAPI BOOL PathAppendW(wchar16* path, const wchar16* more) {
  size_t n, m;
  if (!path || !more) return 0;
  while (wsep(*more)) more++;
  n = wl16(path);
  m = wl16(more);
  if (n && !wsep(path[n - 1]) && m) {
    if (n + 1 >= WPMAX) return 0;
    path[n++] = '\\';
  }
  if (n + m >= WPMAX) return 0;
  memcpy(path + n, more, (m + 1) * sizeof(wchar16));
  return 1;
}
static WINAPI wchar16* PathCombineW(wchar16* dst, const wchar16* dir, const wchar16* file) {
  wchar16 t[WPMAX];
  if (!dst || (!dir && !file)) return 0;
  t[0] = 0;
  if (file && wabs(file)) {
    size_t m = wl16(file);
    if (m >= WPMAX) return 0;
    memcpy(t, file, (m + 1) * sizeof(wchar16));
  } else {
    size_t n = wl16(dir);
    if (n >= WPMAX) return 0;
    if (dir) memcpy(t, dir, (n + 1) * sizeof(wchar16));
    if (file && *file && !PathAppendW(t, file)) return 0;
  }
  memcpy(dst, t, (wl16(t) + 1) * sizeof(wchar16));
  return dst;
}
typedef DWORD(WINAPI* gfa_fn)(const wchar16*);
static DWORD wattrs(const wchar16* p) {
  gfa_fn f = (gfa_fn)builtin_lookup("GetFileAttributesW");
  return f && p ? f(p) : 0xFFFFFFFFu;
}
static WINAPI BOOL PathFileExistsW(const wchar16* p) { return wattrs(p) != 0xFFFFFFFFu; }
static WINAPI BOOL PathIsDirectoryW(const wchar16* p) {
  DWORD a = wattrs(p);
  return a != 0xFFFFFFFFu && (a & 0x10) ? 0x10 : 0;
}
static WINAPI BOOL PathRemoveFileSpecW(wchar16* p) {
  wchar16* cut = 0;
  wchar16* s = p;
  if (!p || !*p) return 0;
  if (s[0] && s[1] == ':') s += 2;
  for (wchar16* q = s; *q; q++)
    if (wsep(*q)) cut = q;
  if (!cut) {
    if (s != p && *s) { *s = 0; return 1; } /* "C:x" -> "C:" */
    if (*p && s == p) { *p = 0; return 1; }
    return 0;
  }
  if (cut == s) cut[1] = 0; /* raiz: "C:\" fica */
  else *cut = 0;
  return 1;
}
static WINAPI wchar16* PathAddBackslashW(wchar16* p) {
  size_t n = wl16(p);
  if (!p) return 0;
  if (n && !wsep(p[n - 1])) {
    if (n + 1 >= WPMAX) return 0;
    p[n++] = '\\';
    p[n] = 0;
  }
  return p + n;
}
static WINAPI wchar16* PathRemoveBackslashW(wchar16* p) {
  size_t n = wl16(p);
  if (!p) return 0;
  if (n > 1 && wsep(p[n - 1]) && !(n == 3 && p[1] == ':')) p[--n] = 0;
  return p + (n ? n - 1 : 0);
}
static WINAPI void PathStripPathW(wchar16* p) {
  wchar16* f = PathFindFileNameW(p);
  if (f && f != p) memmove(p, f, (wl16(f) + 1) * sizeof(wchar16));
}
static WINAPI BOOL PathIsRelativeW(const wchar16* p) { return p && !wabs(p); }
static WINAPI BOOL PathIsRootW(const wchar16* p) {
  if (!p) return 0;
  if (wsep(p[0]) && !p[1]) return 1;
  return p[0] && p[1] == ':' && wsep(p[2]) && !p[3];
}
static WINAPI BOOL PathIsUNCW(const wchar16* p) { return p && wsep(p[0]) && wsep(p[1]); }
/* "D:\x" -> 3; -1 sem letra de unidade. Faltava (stub devolvia 0 = A:) para o
 * servico do Office, que mede o espaco livre pela unidade. */
static WINAPI int PathGetDriveNumberW(const wchar16* p) {
  wchar16 c;
  if (!p) return -1;
  if (wsep(p[0]) && wsep(p[1]) && p[2] == '?' && wsep(p[3])) p += 4;
  c = p[0];
  if (c >= 'a' && c <= 'z') c = (wchar16)(c - 'a' + 'A');
  return c >= 'A' && c <= 'Z' && p[1] == ':' ? c - 'A' : -1;
}
static WINAPI int PathGetDriveNumberA(const char* p) {
  wchar16 w[8];
  int i;
  if (!p) return -1;
  for (i = 0; i < 7 && p[i]; i++) w[i] = (wchar16)(uint8_t)p[i];
  w[i] = 0;
  return PathGetDriveNumberW(w);
}
static WINAPI void PathUnquoteSpacesW(wchar16* p) {
  size_t n = wl16(p);
  if (n >= 2 && p[0] == '"' && p[n - 1] == '"') {
    memmove(p, p + 1, (n - 2) * sizeof(wchar16));
    p[n - 2] = 0;
  }
}
static WINAPI BOOL PathQuoteSpacesW(wchar16* p) {
  size_t n = wl16(p), i;
  int sp = 0;
  for (i = 0; i < n; i++)
    if (p[i] == ' ') sp = 1;
  if (!sp || n + 3 > WPMAX) return 0;
  memmove(p + 1, p, n * sizeof(wchar16));
  p[0] = '"';
  p[n + 1] = '"';
  p[n + 2] = 0;
  return 1;
}
static WINAPI BOOL PathRenameExtensionW(wchar16* p, const wchar16* ext) {
  wchar16* e = PathFindExtensionW(p);
  size_t m = wl16(ext);
  if (!e || (size_t)(e - p) + m >= WPMAX) return 0;
  memcpy(e, ext, (m + 1) * sizeof(wchar16));
  return 1;
}
static WINAPI wchar16* PathGetArgsW(const wchar16* p) {
  int q = 0;
  if (!p) return 0;
  for (; *p; p++) {
    if (*p == '"') q = !q;
    else if (*p == ' ' && !q) return (wchar16*)(p + 1);
  }
  return (wchar16*)p;
}
static WINAPI BOOL PathCanonicalizeW(wchar16* dst, const wchar16* src) {
  size_t m = wl16(src);
  if (!dst || !src || m >= WPMAX) return 0;
  memmove(dst, src, (m + 1) * sizeof(wchar16));
  return 1;
}
/* ---------- PathAllocCanonicalize / PathAllocCombine (api-ms-win-core-path) ----------
 * O flutter_windows.dll do app_clinica.exe (Flutter) chama logo depois de
 * criar a janela; sem elas o app piscava e saia com 0xC0000139.
 * Tamanho do prefixo que nao se mexe: "X:\", "\\?\X:\", "\\servidor\pasta\", "\". */
static size_t pa_root(const wchar16* p) {
  size_t i = 0, k;
  int part;
  if (p[0] == '\\' && p[1] == '\\' && (p[2] == '?' || p[2] == '.') && p[3] == '\\') i = 4;
  if (p[i] && p[i + 1] == ':') return p[i + 2] == '\\' || p[i + 2] == '/' ? i + 3 : i + 2;
  if (i == 0 && (p[0] == '\\' || p[0] == '/') && (p[1] == '\\' || p[1] == '/')) {
    /* UNC: \\servidor\pasta\ */
    for (k = 2, part = 0; p[k]; k++)
      if ((p[k] == '\\' || p[k] == '/') && ++part == 2) return k + 1;
    return k;
  }
  if (i) return i;
  return p[0] == '\\' || p[0] == '/' ? 1 : 0;
}
/* src -> dst sem "." e com ".." resolvido; '/' vira '\'. dst tem espaco para
 * src inteiro mais o terminador. */
static void pa_canon(wchar16* dst, const wchar16* src) {
  size_t r = pa_root(src), i = r, o = r, n;
  int tail = 0; /* a entrada termina em barra */
  for (n = 0; n < r; n++) dst[n] = src[n] == '/' ? '\\' : src[n];
  while (src[i]) {
    size_t s = i, len;
    while (src[i] && src[i] != '\\' && src[i] != '/') i++;
    len = i - s;
    tail = src[i] != 0;
    if (src[i]) i++;
    if (len == 0 || (len == 1 && src[s] == '.')) continue;
    if (len == 2 && src[s] == '.' && src[s + 1] == '.') {
      if (o > r) {
        o--; /* a barra entre os nomes */
        while (o > r && dst[o - 1] != '\\') o--;
        if (o > r) o--;
      }
      continue;
    }
    if (o > r) dst[o++] = '\\';
    memcpy(dst + o, src + s, len * sizeof(wchar16));
    o += len;
  }
  if (tail && o > r) dst[o++] = '\\';
  dst[o] = 0;
}
typedef WINAPI void* (*pa_la_fn)(DWORD, size_t);
static long pa_alloc_out(const wchar16* a, const wchar16* b, wchar16** out) {
  pa_la_fn la = (pa_la_fn)builtin_lookup("LocalAlloc");
  size_t na = a ? wl16(a) : 0, nb = b ? wl16(b) : 0;
  size_t cap = na + nb + 3;
  wchar16 *p, *t;
  if (!out) return (long)0x80070057; /* E_INVALIDARG */
  *out = 0;
  /* um bloco so: o resultado embaixo, a juncao (rascunho) em cima */
  if (!la || !(p = (wchar16*)la(0, 2 * cap * sizeof(wchar16)))) return (long)0x8007000E; /* E_OUTOFMEMORY */
  t = p + cap;
  if (na) memcpy(t, a, na * sizeof(wchar16));
  if (nb) {
    if (na && a[na - 1] != '\\' && a[na - 1] != '/') t[na++] = '\\';
    memcpy(t + na, b, nb * sizeof(wchar16));
  }
  t[na + nb] = 0;
  pa_canon(p, t);
  if (!p[0]) {
    p[0] = '\\';
    p[1] = 0;
  }
  *out = p;
  return 0;
}
static WINAPI long PathAllocCanonicalize(const wchar16* in, unsigned long flags, wchar16** out) {
  (void)flags;
  if (!in) return (long)0x80070057;
  return pa_alloc_out(in, 0, out);
}
static WINAPI long PathAllocCombine(const wchar16* in, const wchar16* more, unsigned long flags, wchar16** out) {
  wchar16 drv[4];
  (void)flags;
  if (!in && !more) return (long)0x80070057;
  if (more && pa_root(more)) {
    /* "\x" sozinho: a raiz da unidade de 'in' */
    if ((more[0] == '\\' || more[0] == '/') && more[1] != '\\' && more[1] != '/' && in && in[0] && in[1] == ':') {
      drv[0] = in[0];
      drv[1] = ':';
      drv[2] = 0;
      return pa_alloc_out(drv, more, out);
    }
    return pa_alloc_out(more, 0, out);
  }
  return pa_alloc_out(in, more, out);
}
/* versoes A: convertem e chamam as W (buffers de MAX_PATH, como no Windows) */
static wchar16* pa_in(const char* s, wchar16* buf) {
  if (!s) return 0;
  int n = wutf8_to_16(s, -1, buf, WPMAX - 1);
  buf[n > 0 ? (n < WPMAX ? n : WPMAX - 1) : 0] = 0;
  return buf;
}
static void pa_out(const wchar16* w, char* s) {
  int n = wutf16_to_8(w, (int)wl16(w), s, WPMAX - 1);
  s[n > 0 ? n : 0] = 0;
}
static WINAPI BOOL PathAppendA(char* path, const char* more) {
  wchar16 a[WPMAX], b[WPMAX];
  BOOL r;
  if (!path || !more) return 0;
  r = PathAppendW(pa_in(path, a), pa_in(more, b));
  if (r) pa_out(a, path);
  return r;
}
static WINAPI char* PathCombineA(char* dst, const char* dir, const char* file) {
  wchar16 a[WPMAX], b[WPMAX], o[WPMAX];
  if (!dst || !PathCombineW(o, dir ? pa_in(dir, a) : 0, file ? pa_in(file, b) : 0)) return 0;
  pa_out(o, dst);
  return dst;
}
static WINAPI BOOL PathFileExistsA(const char* p) { wchar16 a[WPMAX]; return p && PathFileExistsW(pa_in(p, a)); }
static WINAPI BOOL PathIsDirectoryA(const char* p) { wchar16 a[WPMAX]; return p ? PathIsDirectoryW(pa_in(p, a)) : 0; }
static WINAPI BOOL PathRemoveFileSpecA(char* p) {
  wchar16 a[WPMAX];
  BOOL r;
  if (!p) return 0;
  r = PathRemoveFileSpecW(pa_in(p, a));
  pa_out(a, p);
  return r;
}
static WINAPI char* PathAddBackslashA(char* p) {
  size_t n = p ? strlen(p) : 0;
  if (!p) return 0;
  if (n && p[n - 1] != '\\' && p[n - 1] != '/') {
    if (n + 1 >= WPMAX) return 0;
    p[n++] = '\\';
    p[n] = 0;
  }
  return p + n;
}
static WINAPI char* PathRemoveBackslashA(char* p) {
  size_t n = p ? strlen(p) : 0;
  if (!p) return 0;
  if (n > 1 && (p[n - 1] == '\\' || p[n - 1] == '/') && !(n == 3 && p[1] == ':')) p[--n] = 0;
  return p + (n ? n - 1 : 0);
}
static WINAPI char* PathFindFileNameA(const char* p) {
  const char* b = p;
  if (!p) return 0;
  for (; *p; p++)
    if ((*p == '\\' || *p == '/' || *p == ':') && p[1]) b = p + 1;
  return (char*)b;
}
static WINAPI char* PathFindExtensionA(const char* p) {
  const char* dot = 0;
  if (!p) return 0;
  for (; *p; p++) {
    if (*p == '.') dot = p;
    else if (*p == '\\' || *p == '/' || *p == ' ') dot = 0;
  }
  return (char*)(dot ? dot : p);
}
static WINAPI void PathStripPathA(char* p) {
  char* f = PathFindFileNameA(p);
  if (f && f != p) memmove(p, f, strlen(f) + 1);
}
static WINAPI BOOL PathIsRelativeA(const char* p) {
  return p && !(p[0] == '\\' || p[0] == '/' || (p[0] && p[1] == ':'));
}
static WINAPI void PathUnquoteSpacesA(char* p) {
  size_t n = p ? strlen(p) : 0;
  if (n >= 2 && p[0] == '"' && p[n - 1] == '"') {
    memmove(p, p + 1, n - 2);
    p[n - 2] = 0;
  }
}
static WINAPI BOOL PathRenameExtensionA(char* p, const char* ext) {
  char* e = PathFindExtensionA(p);
  if (!e || (size_t)(e - p) + strlen(ext) >= WPMAX) return 0;
  strcpy(e, ext);
  return 1;
}
static WINAPI void PathRemoveExtensionA(char* p) {
  char* e = PathFindExtensionA(p);
  if (e && *e) *e = 0;
}

static wchar16 wlow(wchar16 c) { return c >= 'A' && c <= 'Z' ? (wchar16)(c + 32) : c; }
static char alow(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
static WINAPI BOOL PathIsURLW(const wchar16* p) {
  const wchar16* s = p;
  if (!p) return 0;
  while ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || *s == '+' ||
         *s == '-' || *s == '.')
    s++;
  return *s == ':' && s - p > 1; /* "http:", "file:"; "C:" nao */
}
static WINAPI BOOL PathIsPrefixW(const wchar16* pre, const wchar16* path) {
  size_t n = wl16(pre), i;
  if (!pre || !path || !n) return 0;
  for (i = 0; i < n; i++)
    if (wlow(pre[i]) != wlow(path[i]) && !(wsep(pre[i]) && wsep(path[i]))) return 0;
  return !path[n] || wsep(path[n]) || wsep(pre[n - 1]);
}
static WINAPI BOOL PathIsNetworkPathW(const wchar16* p) { return PathIsUNCW(p); }
static WINAPI char* StrStrIA(const char* s, const char* f) {
  size_t n;
  if (!s || !f) return 0;
  n = strlen(f);
  for (; *s; s++) {
    size_t i = 0;
    while (i < n && alow(s[i]) == alow(f[i])) i++;
    if (i == n) return (char*)s;
  }
  return n ? 0 : (char*)s;
}
static WINAPI int StrCmpNIW(const wchar16* a, const wchar16* b, int n) {
  int i;
  for (i = 0; i < n; i++) {
    wchar16 x = wlow(a[i]), y = wlow(b[i]);
    if (x != y) return x < y ? -1 : 1;
    if (!x) break;
  }
  return 0;
}
/* StrCmpW/StrCmpIW/StrCmpNW (shlwapi): o clr.dll do .NET Framework compara
 * nomes de versao com elas; sem implementacao davam 0 ("iguais") */
static WINAPI int StrCmpNW(const wchar16* a, const wchar16* b, int n) {
  int i;
  for (i = 0; i < n; i++) {
    if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    if (!a[i]) break;
  }
  return 0;
}
static WINAPI wchar16* StrChrW(const wchar16* s, wchar16 c) {
  if (!s) return 0;
  for (; *s; s++)
    if (*s == c) return (wchar16*)s;
  return 0;
}
static WINAPI wchar16* StrRChrW(const wchar16* s, const wchar16* end, wchar16 c) {
  const wchar16* r = 0;
  if (!s) return 0;
  for (; *s && (!end || s < end); s++)
    if (*s == c) r = s;
  return (wchar16*)r;
}
static WINAPI int StrToIntW(const wchar16* s) {
  int v = 0, neg = 0;
  if (!s) return 0;
  if (*s == '-') {
    neg = 1;
    s++;
  } else if (*s == '+') {
    s++;
  }
  while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
  return neg ? -v : v;
}
/* FindNLSStringEx: busca ordinal (com ou sem maiusculas). O String.IndexOf
 * OrdinalIgnoreCase do .NET Framework passa por ela; no WINE32 o stub
 * devolvia 0 ("achou no inicio") e o RegistryKey.OpenSubKey estourava. */
static WINAPI int FindNLSStringEx(const wchar16* loc, DWORD fl, const wchar16* src, int ns, const wchar16* val, int nv,
                                  int* found, void* ver, void* res, intptr_t h) {
  int i, k, ic = (fl & 0x11u) != 0; /* NORM_IGNORECASE / LINGUISTIC_IGNORECASE */
  int from_end = (fl & 0x00800000u) != 0, starts = (fl & 0x00100000u) != 0, ends = (fl & 0x00200000u) != 0;
  (void)loc; (void)ver; (void)res; (void)h;
  if (!src || !val) return -1;
  if (ns < 0) ns = (int)wstrlen16(src);
  if (nv < 0) nv = (int)wstrlen16(val);
  for (k = 0; k <= ns - nv; k++) {
    int at = from_end || ends ? ns - nv - k : k;
    if (starts && at != 0) break;
    if (ends && at != ns - nv) break;
    for (i = 0; i < nv; i++) {
      wchar16 a = src[at + i], b = val[i];
      if (ic) {
        a = wlow(a);
        b = wlow(b);
      }
      if (a != b) break;
    }
    if (i == nv) {
      if (found) *found = nv;
      return at;
    }
  }
  return -1;
}

/* ---------- RTL_BITMAP (ntdll) ----------
 * O wpfgfx_v0400.dll (WPF) marca slots livres com elas. */
struct rtl_bitmap {
  DWORD size; /* em bits */
  DWORD* buf;
};
static int bm_get(const struct rtl_bitmap* b, DWORD i) { return (b->buf[i >> 5] >> (i & 31)) & 1; }
static void bm_put(struct rtl_bitmap* b, DWORD i, int v) {
  if (v) b->buf[i >> 5] |= 1u << (i & 31);
  else b->buf[i >> 5] &= ~(1u << (i & 31));
}
static WINAPI void RtlInitializeBitMap(struct rtl_bitmap* b, DWORD* buf, DWORD size) {
  b->size = size;
  b->buf = buf;
}
static WINAPI void RtlSetBits(struct rtl_bitmap* b, DWORD start, DWORD n) {
  DWORD i;
  for (i = start; i < start + n && i < b->size; i++) bm_put(b, i, 1);
}
static WINAPI void RtlClearBits(struct rtl_bitmap* b, DWORD start, DWORD n) {
  DWORD i;
  for (i = start; i < start + n && i < b->size; i++) bm_put(b, i, 0);
}
static WINAPI void RtlSetAllBits(struct rtl_bitmap* b) { memset(b->buf, 0xFF, ((b->size + 31) / 32) * 4); }
static WINAPI void RtlClearAllBits(struct rtl_bitmap* b) { memset(b->buf, 0, ((b->size + 31) / 32) * 4); }
static WINAPI BOOL RtlAreBitsSet(const struct rtl_bitmap* b, DWORD start, DWORD n) {
  DWORD i;
  if (start + n > b->size || start + n < start) return 0;
  for (i = start; i < start + n; i++)
    if (!bm_get(b, i)) return 0;
  return 1;
}
static WINAPI BOOL RtlAreBitsClear(const struct rtl_bitmap* b, DWORD start, DWORD n) {
  DWORD i;
  if (start + n > b->size || start + n < start) return 0;
  for (i = start; i < start + n; i++)
    if (bm_get(b, i)) return 0;
  return 1;
}
static WINAPI BOOL RtlCheckBit(const struct rtl_bitmap* b, DWORD i) { return i < b->size && bm_get(b, i); }
/* primeira sequencia de n bits com o valor v, a partir de hint (dando a volta) */
static DWORD bm_find(const struct rtl_bitmap* b, DWORD n, DWORD hint, int v) {
  DWORD k, i, j;
  if (!n || n > b->size) return 0xFFFFFFFFu;
  if (hint >= b->size) hint = 0;
  for (k = 0; k < b->size; k++) {
    i = (hint + k) % b->size;
    if (i + n > b->size) continue;
    for (j = 0; j < n && bm_get(b, i + j) == v; j++) {
    }
    if (j == n) return i;
  }
  return 0xFFFFFFFFu;
}
static WINAPI DWORD RtlFindClearBits(const struct rtl_bitmap* b, DWORD n, DWORD hint) { return bm_find(b, n, hint, 0); }
static WINAPI DWORD RtlFindSetBits(const struct rtl_bitmap* b, DWORD n, DWORD hint) { return bm_find(b, n, hint, 1); }
static WINAPI DWORD RtlFindClearBitsAndSet(struct rtl_bitmap* b, DWORD n, DWORD hint) {
  DWORD i = bm_find(b, n, hint, 0);
  if (i != 0xFFFFFFFFu) RtlSetBits(b, i, n);
  return i;
}
static WINAPI DWORD RtlFindSetBitsAndClear(struct rtl_bitmap* b, DWORD n, DWORD hint) {
  DWORD i = bm_find(b, n, hint, 1);
  if (i != 0xFFFFFFFFu) RtlClearBits(b, i, n);
  return i;
}
static WINAPI DWORD RtlNumberOfSetBits(const struct rtl_bitmap* b) {
  DWORD i, c = 0;
  for (i = 0; i < b->size; i++) c += (DWORD)bm_get(b, i);
  return c;
}
static WINAPI DWORD RtlNumberOfClearBits(const struct rtl_bitmap* b) { return b->size - RtlNumberOfSetBits(b); }

static WINAPI int StrCmpW(const wchar16* a, const wchar16* b) { return StrCmpNW(a, b, 0x7FFFFFFF); }
static WINAPI int StrCmpIW(const wchar16* a, const wchar16* b) { return StrCmpNIW(a, b, 0x7FFFFFFF); }
static int hexv(wchar16 c) {
  return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}
/* UrlUnescapeW: %xx -> caractere (bytes UTF-8 juntados de novo) */
static WINAPI long UrlUnescapeW(wchar16* url, wchar16* out, DWORD* outlen, DWORD fl) {
  char b[2048];
  wchar16 t[2048];
  size_t n = 0, i;
  int m;
  if (!url) return (long)0x80070057;
  for (i = 0; url[i] && n < sizeof(b) - 1; i++) {
    if (url[i] == '%' && hexv(url[i + 1]) >= 0 && hexv(url[i + 2]) >= 0) {
      b[n++] = (char)(hexv(url[i + 1]) * 16 + hexv(url[i + 2]));
      i += 2;
    } else if (url[i] < 0x80) {
      b[n++] = (char)url[i];
    } else {
      wchar16 one[2] = {url[i], 0};
      n += (size_t)wutf16_to_8(one, 1, b + n, (int)(sizeof(b) - 1 - n));
    }
  }
  b[n] = 0;
  m = wutf8_to_16(b, -1, t, 2047);
  t[m > 0 ? m : 0] = 0;
  if (fl & 0x00100000u) { /* URL_UNESCAPE_INPLACE */
    memcpy(url, t, (wl16(t) + 1) * sizeof(wchar16));
    return 0;
  }
  if (!out || !outlen || *outlen <= wl16(t)) {
    if (outlen) *outlen = (DWORD)wl16(t) + 1;
    return (long)0x80004003; /* E_POINTER */
  }
  memcpy(out, t, (wl16(t) + 1) * sizeof(wchar16));
  *outlen = (DWORD)wl16(t);
  return 0;
}
/* ---------- URL do shlwapi (file:) ----------
 * O carregador de assemblies do .NET Framework (fusion, no clr.dll) leva o
 * caminho do EXE e dos assemblies para "file:///D:/..." e volta. Cobre o que
 * ele usa: caminho DOS ou UNC <-> URL file:, "." e ".." e o %xx. */
#define URL_MAXC 2048
static long url_out(const wchar16* t, wchar16* out, DWORD* n) {
  DWORD len = (DWORD)wl16(t);
  if (!n) return (long)0x80070057; /* E_INVALIDARG */
  if (!out || *n <= len) {
    *n = len + 1;
    return (long)0x80004003; /* E_POINTER */
  }
  memcpy(out, t, (len + 1) * sizeof(wchar16));
  *n = len;
  return 0;
}
static int url_is_dos(const wchar16* p) {
  return p && (((p[0] | 32) >= 'a' && (p[0] | 32) <= 'z' && p[1] == ':' && (p[2] == '\\' || p[2] == '/' || !p[2])) ||
               (p[0] == '\\' && p[1] == '\\'));
}
static int url_is_file(const wchar16* p) {
  return p && wlow(p[0]) == 'f' && wlow(p[1]) == 'i' && wlow(p[2]) == 'l' && wlow(p[3]) == 'e' && p[4] == ':';
}
/* tira "." e ".." do caminho a partir de "from" (separador sep) */
static void url_simplify(wchar16* s, size_t from, wchar16 sep) {
  wchar16 t[URL_MAXC];
  size_t o, i = from, root = from;
  memcpy(t, s, from * sizeof(wchar16));
  o = from;
  /* "D:/" fica fixo: o ".." nao sobe dele */
  if (s[i] && s[i + 1] == ':' && s[i + 2] == sep) {
    t[o++] = s[i++];
    t[o++] = s[i++];
    t[o++] = s[i++];
    root = o;
  }
  while (s[i] && o < URL_MAXC - 1) {
    if (s[i] == '?' || s[i] == '#') {
      while (s[i] && o < URL_MAXC - 1) t[o++] = s[i++];
      break;
    }
    if ((o == root || t[o - 1] == sep) && s[i] == '.' && (s[i + 1] == sep || !s[i + 1])) {
      i += s[i + 1] ? 2 : 1;
      continue;
    }
    if ((o == root || t[o - 1] == sep) && s[i] == '.' && s[i + 1] == '.' && (s[i + 2] == sep || !s[i + 2])) {
      i += s[i + 2] ? 3 : 2;
      if (o > root) {
        o--; /* a barra */
        while (o > root && t[o - 1] != sep) o--;
      }
      continue;
    }
    t[o++] = s[i++];
  }
  t[o] = 0;
  memcpy(s, t, (o + 1) * sizeof(wchar16));
}
/* caminho DOS/UNC -> "file:///D:/x" (ou "file://D:\x" com URL_FILE_USE_PATHURL) */
static void url_from_dos(const wchar16* p, wchar16* t, int pathurl) {
  size_t o = 0, i = 0;
  int unc = p[0] == '\\' && p[1] == '\\';
  const char* pre = pathurl || unc ? "file://" : "file:///";
  while (*pre) t[o++] = (wchar16)*pre++;
  if (unc) i = 2;
  for (; p[i] && o < URL_MAXC - 4; i++) {
    wchar16 c = p[i];
    if (!pathurl && c == '\\') c = '/';
    if (!pathurl && c == ' ') {
      t[o++] = '%';
      t[o++] = '2';
      t[o++] = '0';
      continue;
    }
    t[o++] = c;
  }
  t[o] = 0;
}
static WINAPI long UrlCanonicalizeW(const wchar16* url, wchar16* out, DWORD* n, DWORD fl) {
  wchar16 t[URL_MAXC];
  int pathurl = (fl & 0x00010000u) != 0; /* URL_FILE_USE_PATHURL */
  if (!url || !n) return (long)0x80070057;
  if (url_is_dos(url)) {
    url_from_dos(url, t, pathurl);
  } else {
    size_t l = wl16(url);
    if (l >= URL_MAXC) l = URL_MAXC - 1;
    memcpy(t, url, l * sizeof(wchar16));
    t[l] = 0;
    if (url_is_file(t) && !pathurl) {
      size_t i;
      for (i = 5; t[i]; i++)
        if (t[i] == '\\') t[i] = '/';
    }
  }
  if (fl & 0x10000000u) { /* URL_UNESCAPE */
    wchar16 u[URL_MAXC];
    DWORD un = URL_MAXC;
    if (UrlUnescapeW(t, u, &un, 0) == 0) memcpy(t, u, (un + 1) * sizeof(wchar16));
  }
  if (!(fl & 0x08000000u)) { /* sem URL_DONT_SIMPLIFY */
    size_t from = 0;
    wchar16 sep = '/';
    while (t[from] && t[from] != ':') from++;
    if (t[from] == ':' && from > 1) {
      int file = url_is_file(t);
      from++;
      if (t[from] == '/' && t[from + 1] == '/') {
        from += 2;
        if (file) {
          if (t[from] == '/') from++;
          if (pathurl) sep = '\\';
        } else {
          while (t[from] && t[from] != '/') from++; /* servidor */
          if (t[from] == '/') from++;
        }
      }
      url_simplify(t, from, sep);
    }
  }
  return url_out(t, out, n);
}
static WINAPI long PathCreateFromUrlW(const wchar16* url, wchar16* path, DWORD* n, DWORD r) {
  wchar16 t[URL_MAXC], u[URL_MAXC];
  DWORD un = URL_MAXC;
  const wchar16* s;
  size_t o = 0;
  (void)r;
  if (!url || !n || !url_is_file(url)) return (long)0x80070057;
  s = url + 5;
  if (s[0] == '/' && s[1] == '/') {
    s += 2;
    if (s[0] == '/') {
      s++; /* file:///D:/x */
    } else if (!(((s[0] | 32) >= 'a' && (s[0] | 32) <= 'z') && (s[1] == ':' || s[1] == '|'))) {
      static const char lh[] = "localhost/";
      size_t k = 0;
      while (lh[k] && wlow(s[k]) == (wchar16)lh[k]) k++;
      if (!lh[k]) {
        s += k;
      } else {
        t[o++] = '\\'; /* file://servidor/pasta -> \\servidor\pasta */
        t[o++] = '\\';
      }
    }
  }
  for (; *s && o < URL_MAXC - 1; s++) {
    if (*s == '?' || *s == '#') break;
    wchar16 c = *s == '/' ? '\\' : (*s == '|' && o == 1 ? ':' : *s);
    t[o++] = c;
  }
  t[o] = 0;
  if (UrlUnescapeW(t, u, &un, 0) != 0) return (long)0x80070057;
  return url_out(u, path, n);
}
static WINAPI long PathCreateFromUrlAlloc(const wchar16* url, wchar16** out, DWORD r) {
  wchar16 t[URL_MAXC];
  DWORD n = URL_MAXC;
  long hr;
  if (!out) return (long)0x80070057;
  *out = 0;
  hr = PathCreateFromUrlW(url, t, &n, r);
  if (hr) return hr;
  *out = (wchar16*)wheap_alloc((n + 1) * sizeof(wchar16));
  if (!*out) return (long)0x8007000E;
  memcpy(*out, t, (n + 1) * sizeof(wchar16));
  return 0;
}
static WINAPI long UrlCreateFromPathW(const wchar16* path, wchar16* url, DWORD* n, DWORD r) {
  wchar16 t[URL_MAXC];
  long hr;
  (void)r;
  if (!path || !n) return (long)0x80070057;
  if (PathIsURLW(path)) {
    hr = url_out(path, url, n);
    return hr ? hr : 1; /* S_FALSE: ja era URL */
  }
  url_from_dos(path, t, 0);
  return url_out(t, url, n);
}
static WINAPI BOOL UrlIsW(const wchar16* url, int what) {
  size_t l, i;
  if (!url) return 0;
  l = wl16(url);
  switch (what) {
    case 0: return PathIsURLW(url);  /* URLIS_URL */
    case 3: return url_is_file(url); /* URLIS_FILEURL */
    case 5: return l && (url[l - 1] == '/' || url[l - 1] == '\\'); /* URLIS_DIRECTORY */
    case 6: /* URLIS_HASQUERY */
      for (i = 0; i < l; i++)
        if (url[i] == '?') return 1;
      return 0;
    case 1: /* URLIS_OPAQUE: "mailto:x", "javascript:x" (sem // depois do esquema) */
      if (!PathIsURLW(url) || url_is_file(url)) return 0;
      for (i = 0; url[i] != ':'; i++) {
      }
      return url[i + 1] != '/';
    default: return 0;
  }
}
/* UrlEscapeW: %xx nos caracteres inseguros. Flags: URL_ESCAPE_SPACES_ONLY
 * 0x04000000, URL_ESCAPE_PERCENT 0x1000, URL_ESCAPE_SEGMENT_ONLY 0x2000,
 * URL_DONT_ESCAPE_EXTRA_INFO 0x02000000, URL_ESCAPE_AS_UTF8 0x40000. O fusion
 * do clr.dll passa por ela o caminho do EXE e dos assemblies. */
static WINAPI long UrlEscapeW(const wchar16* url, wchar16* out, DWORD* n, DWORD fl) {
  static const char hx[] = "0123456789ABCDEF";
  wchar16 t[URL_MAXC];
  size_t o = 0, i;
  int extra = 0; /* ja passou do ? ou # */
  int file;
  if (!url || !n) return (long)0x80070057;
  file = url_is_file(url);
  for (i = 0; url[i] && o < URL_MAXC - 13; i++) {
    wchar16 c = url[i];
    int esc;
    if ((c == '?' || c == '#') && !(fl & 0x2000u)) extra = 1;
    if (fl & 0x04000000u) {
      esc = c == ' ';
    } else if (extra && (fl & 0x02000000u)) {
      esc = 0;
    } else if (c >= 0x80) {
      esc = (fl & 0x40000u) != 0;
    } else if (c <= 0x20 || c == 0x7F) {
      esc = 1;
    } else if (c == '%') {
      esc = (fl & 0x1000u) != 0;
    } else if (c == '/' || c == '\\' || c == '?' || c == '#') {
      esc = (fl & 0x2000u) != 0 && !file;
    } else {
      esc = c == '"' || c == '<' || c == '>' || c == '^' || c == '`' || c == '{' || c == '|' || c == '}' ||
            ((c == '[' || c == ']') && !file);
    }
    if (!esc) {
      t[o++] = c;
    } else if (c < 0x80) {
      t[o++] = '%';
      t[o++] = (wchar16)hx[(c >> 4) & 15];
      t[o++] = (wchar16)hx[c & 15];
    } else {
      char b[8];
      wchar16 one[3] = {c, 0, 0};
      int k, m;
      if (c >= 0xD800 && c < 0xDC00 && url[i + 1] >= 0xDC00 && url[i + 1] < 0xE000) one[1] = url[++i];
      m = wutf16_to_8(one, one[1] ? 2 : 1, b, (int)sizeof(b));
      for (k = 0; k < m; k++) {
        t[o++] = '%';
        t[o++] = (wchar16)hx[((uint8_t)b[k] >> 4) & 15];
        t[o++] = (wchar16)hx[(uint8_t)b[k] & 15];
      }
    }
  }
  t[o] = 0;
  return url_out(t, out, n);
}
/* UrlGetPartW: URL_PART_SCHEME 1, HOSTNAME 2, USERNAME 3, PASSWORD 4, PORT 5,
 * QUERY 6; URL_PARTFLAG_KEEPSCHEME 1. Parte vazia: S_FALSE e "" (file:///D:/x
 * nao tem servidor). O fusion do clr.dll pergunta o esquema ao carregar o
 * PresentationFramework do GAC. */
static WINAPI long UrlGetPartW(const wchar16* url, wchar16* out, DWORD* n, DWORD part, DWORD fl) {
  wchar16 t[URL_MAXC];
  size_t sl = 0, a0, a1, i, o = 0;
  const wchar16 *p0 = 0, *p1 = 0;
  if (!url || !n || !out || !*n || part < 1 || part > 6) return (long)0x80070057;
  while (url[sl] && url[sl] != ':') sl++;
  if (url[sl] != ':' || sl < 2) return (long)0x80004005; /* E_FAIL: nao e URL */
  if (part == 1) {
    p0 = url;
    p1 = url + sl;
  } else {
    a0 = sl + 1;
    if (url[a0] == '/' && url[a0 + 1] == '/') {
      a0 += 2;
      a1 = a0;
      while (url[a1] && url[a1] != '/' && url[a1] != '\\' && url[a1] != '?' && url[a1] != '#') a1++;
    } else {
      a1 = a0; /* sem servidor (mailto:, file:D:/x) */
    }
    if (part == 6) {
      for (i = a1; url[i] && url[i] != '?' && url[i] != '#'; i++) {
      }
      if (url[i] == '?') {
        p0 = url + i + 1;
        for (p1 = p0; *p1 && *p1 != '#'; p1++) {
        }
      }
    } else {
      size_t at = a0, h0, h1, k;
      for (k = a0; k < a1; k++)
        if (url[k] == '@') at = k + 1;
      h0 = at;
      h1 = a1;
      for (k = h0; k < h1; k++)
        if (url[k] == ':') {
          h1 = k;
          break;
        }
      if (part == 2) {
        p0 = url + h0;
        p1 = url + h1;
      } else if (part == 5) {
        if (h1 < a1) {
          p0 = url + h1 + 1;
          p1 = url + a1;
        }
      } else if (at > a0) { /* usuario[:senha]@ */
        size_t c = a0;
        while (c < at - 1 && url[c] != ':') c++;
        if (part == 3) {
          p0 = url + a0;
          p1 = url + c;
        } else if (c < at - 1) {
          p0 = url + c + 1;
          p1 = url + at - 1;
        }
      }
    }
  }
  if ((fl & 1) && part != 1 && p0 && p1 > p0) { /* KEEPSCHEME: "esquema:parte" */
    for (i = 0; i < sl && o < URL_MAXC - 2; i++) t[o++] = url[i];
    t[o++] = ':';
  }
  if (p0)
    for (; p0 < p1 && o < URL_MAXC - 1; p0++) t[o++] = *p0;
  t[o] = 0;
  if (!o) {
    out[0] = 0;
    *n = 0;
    return 1; /* S_FALSE */
  }
  return url_out(t, out, n);
}
static WINAPI long UrlCombineW(const wchar16* base, const wchar16* rel, wchar16* out, DWORD* n, DWORD fl) {
  wchar16 t[URL_MAXC];
  size_t l, k;
  if (!base || !rel || !n) return (long)0x80070057;
  if (PathIsURLW(rel) || url_is_dos(rel) || !*base) return UrlCanonicalizeW(rel, out, n, fl);
  l = wl16(base);
  if (l >= URL_MAXC) l = URL_MAXC - 1;
  memcpy(t, base, l * sizeof(wchar16));
  t[l] = 0;
  if (url_is_dos(t)) {
    wchar16 c[URL_MAXC];
    url_from_dos(t, c, 0);
    memcpy(t, c, (wl16(c) + 1) * sizeof(wchar16));
    l = wl16(t);
  }
  while (l && t[l - 1] != '/' && t[l - 1] != '\\') l--; /* tira o ultimo nome */
  for (k = 0; rel[k] && l < URL_MAXC - 1; k++) t[l++] = rel[k] == '\\' ? '/' : rel[k];
  t[l] = 0;
  return UrlCanonicalizeW(t, out, n, fl);
}
static WINAPI DWORD ExpandEnvironmentStringsA(const char* src, char* dst, DWORD n) {
  typedef DWORD(WINAPI * fn)(const wchar16*, wchar16*, DWORD);
  fn f = (fn)builtin_lookup("ExpandEnvironmentStringsW");
  wchar16* s = src ? wdup8to16(src) : 0;
  wchar16 t[4096];
  DWORD r = 0;
  if (f && s) r = f(s, t, 4096);
  if (s) k_free(s);
  if (!r || r > 4096) return 0;
  {
    char o[8192];
    int m = wutf16_to_8(t, (int)wl16(t), o, (int)sizeof(o) - 1);
    o[m > 0 ? m : 0] = 0;
    if (dst && n > (DWORD)strlen(o)) strcpy(dst, o);
    return (DWORD)strlen(o) + 1;
  }
}
static WINAPI unsigned GetPrivateProfileIntA(const char* sec, const char* key, int def, const char* file) {
  typedef unsigned(WINAPI * fn)(const wchar16*, const wchar16*, int, const wchar16*);
  fn f = (fn)builtin_lookup("GetPrivateProfileIntW");
  wchar16* a = sec ? wdup8to16(sec) : 0;
  wchar16* b = key ? wdup8to16(key) : 0;
  wchar16* c = file ? wdup8to16(file) : 0;
  unsigned r = f ? f(a, b, def, c) : (unsigned)def;
  if (a) k_free(a);
  if (b) k_free(b);
  if (c) k_free(c);
  return r;
}
static WINAPI long RegCreateKeyA(HANDLE k, const char* sub, HANDLE* out) {
  typedef long(WINAPI * fn)(HANDLE, const char*, DWORD, char*, DWORD, DWORD, void*, HANDLE*, DWORD*);
  fn f = (fn)builtin_lookup("RegCreateKeyExA");
  return f ? f(k, sub ? sub : "", 0, 0, 0, 0xF003F, 0, out, 0) : 2;
}
static WINAPI DWORD GetProcessImageFileNameW(HANDLE proc, wchar16* buf, DWORD n) {
  typedef BOOL(WINAPI * fn)(HANDLE, DWORD, wchar16*, DWORD*);
  fn f = (fn)builtin_lookup("QueryFullProcessImageNameW");
  DWORD len = n;
  return f && f(proc, 0, buf, &len) ? len : 0;
}
static WINAPI DWORD K32GetModuleFileNameExW(HANDLE proc, HANDLE mod, wchar16* buf, DWORD n) {
  typedef DWORD(WINAPI * fn)(HANDLE, HANDLE, wchar16*, DWORD);
  fn f = (fn)builtin_lookup("GetModuleFileNameExW");
  return f ? f(proc, mod, buf, n) : 0;
}
static WINAPI BOOL IsBadStringPtrW(const wchar16* p, uintptr_t n) {
  (void)n;
  return p == 0;
}
static WINAPI long CoInitializeSecurity(void* sd, long n, void* auth, void* r, DWORD a, DWORD i, void* l, DWORD c,
                                        void* r3) {
  (void)sd; (void)n; (void)auth; (void)r; (void)a; (void)i; (void)l; (void)c; (void)r3;
  return 0; /* S_OK */
}
/* SCS_64BIT_BINARY (6) ou SCS_32BIT_BINARY (0) pelo cabecalho PE */
static WINAPI BOOL GetBinaryTypeA(const char* path, DWORD* type) {
  char p[300];
  uint8_t h[0x200];
  uint32_t pe;
  if (!path || !type) return 0;
  wpath(path, p, (int)sizeof(p));
  if (k_fread(p, 0, (char*)h, (int)sizeof(h)) < 0x100 || h[0] != 'M' || h[1] != 'Z') return 0;
  pe = h[0x3c] | h[0x3d] << 8;
  if (pe + 6 > sizeof(h) || h[pe] != 'P' || h[pe + 1] != 'E') return 0;
  *type = (h[pe + 4] | h[pe + 5] << 8) == 0x8664 ? 6 : 0;
  return 1;
}
static WINAPI DWORD QueryDosDeviceW(const wchar16* name, wchar16* out, DWORD n) {
  static const char dev[] = "\\Device\\HarddiskVolume";
  DWORD i, k = 0;
  if (!name || !name[0] || name[1] != ':' || !out || n < sizeof(dev) + 3) return 0;
  for (i = 0; dev[i]; i++) out[k++] = (wchar16)dev[i];
  out[k++] = (wchar16)('1' + (wlow(name[0]) - 'a') % 9);
  out[k++] = 0;
  out[k++] = 0;
  return k;
}

static int spec_match(const wchar16* s, const wchar16* m) {
  for (; *m; m++, s++) {
    wchar16 a = *s, b = *m;
    if (b == '*') {
      for (;; s++) {
        if (spec_match(s, m + 1)) return 1;
        if (!*s) return 0;
      }
    }
    if (!a) return 0;
    if (a >= 'A' && a <= 'Z') a += 32;
    if (b >= 'A' && b <= 'Z') b += 32;
    if (b != '?' && a != b) return 0;
  }
  return !*s;
}
static WINAPI BOOL PathMatchSpecW(const wchar16* f, const wchar16* spec) {
  wchar16 one[128];
  const wchar16* name = PathFindFileNameW(f);
  if (!f || !spec) return 0;
  while (*spec) { /* "*.txt;*.md" */
    int n = 0;
    while (*spec == ' ' || *spec == ';') spec++;
    while (*spec && *spec != ';' && n < 127) one[n++] = *spec++;
    one[n] = 0;
    if (n && spec_match(name, one)) return 1;
  }
  return 0;
}
typedef wchar16*(WINAPI* ges_fn)(void);
static WINAPI BOOL CreateEnvironmentBlock(void** env, HANDLE tok, BOOL inh) {
  ges_fn f = LOOKF(ges_fn, "GetEnvironmentStringsW");
  (void)tok;
  (void)inh;
  if (!env) return 0;
  *env = f ? f() : 0;
  return *env != 0;
}
static WINAPI BOOL DestroyEnvironmentBlock(void* env) {
  (void)env;
  return 1;
}

/* ---------- DXGI / D3D11 / DirectComposition ----------
 * Sem GPU no WINE: existem (o Chromium carrega por delay-load e cai se a DLL
 * faltar) e respondem "sem suporte"; o Chromium passa ao desenho por software. */
#define DXGI_ERROR_UNSUPPORTED ((long)0x887A0004)
static WINAPI long CreateDXGIFactory(const void* iid, void** out) {
  (void)iid;
  if (out) *out = 0;
  return DXGI_ERROR_UNSUPPORTED;
}
static WINAPI long CreateDXGIFactory1(const void* iid, void** out) { return CreateDXGIFactory(iid, out); }
static WINAPI long CreateDXGIFactory2(DWORD fl, const void* iid, void** out) {
  (void)fl;
  return CreateDXGIFactory(iid, out);
}
static WINAPI long DXGIGetDebugInterface1(DWORD fl, const void* iid, void** out) {
  (void)fl;
  return CreateDXGIFactory(iid, out);
}
static WINAPI long D3D11CreateDevice(void* ad, int type, HANDLE sw, DWORD fl, const void* lv, DWORD nlv, DWORD sdk,
                                     void** dev, int* got, void** ctx) {
  (void)ad; (void)type; (void)sw; (void)fl; (void)lv; (void)nlv; (void)sdk;
  if (dev) *dev = 0;
  if (got) *got = 0;
  if (ctx) *ctx = 0;
  return DXGI_ERROR_UNSUPPORTED;
}
/* d3d10_1.dll: o OfficeC2RClient.exe (janela de progresso do Office) tenta o
 * D3D10.1 antes do GDI; o stub generico devolvia 0 = S_OK sem dispositivo e
 * ele caia com a excecao 0x010833c0 (16/12/2026). */
static WINAPI long D3D10CreateDevice1(void* ad, int type, HANDLE sw, DWORD fl, int lvl, DWORD sdk, void** dev) {
  (void)ad; (void)type; (void)sw; (void)fl; (void)lvl; (void)sdk;
  if (dev) *dev = 0;
  return DXGI_ERROR_UNSUPPORTED;
}
static WINAPI long D3D10CreateDevice(void* ad, int type, HANDLE sw, DWORD fl, DWORD sdk, void** dev) {
  (void)ad; (void)type; (void)sw; (void)fl; (void)sdk;
  if (dev) *dev = 0;
  return DXGI_ERROR_UNSUPPORTED;
}
static WINAPI long DCompositionCreateDevice(void* dx, const void* iid, void** out) {
  (void)dx;
  (void)iid;
  if (out) *out = 0;
  return (long)0x80004001; /* E_NOTIMPL */
}
static WINAPI long DCompositionCreateDevice2(void* dx, const void* iid, void** out) {
  return DCompositionCreateDevice(dx, iid, out);
}
static WINAPI long DCompositionCreateDevice3(void* dx, const void* iid, void** out) {
  return DCompositionCreateDevice(dx, iid, out);
}
static WINAPI long DCompositionCreateSurfaceHandle(DWORD acc, void* sa, HANDLE* h) {
  (void)acc;
  (void)sa;
  if (h) *h = 0;
  return (long)0x80004001;
}

/* ---------- miudezas de DLLs do app (d3dcompiler, ffmpeg, swiftshader) ---------- */
static WINAPI BOOL DisableThreadLibraryCalls(HANDLE mod) {
  (void)mod;
  return 1; /* o WINE nao chama DllMain por thread mesmo */
}
static WINAPI BOOL HeapQueryInformation(HANDLE h, int cls, void* out, size_t n, size_t* got) {
  (void)h;
  if (got) *got = 4;
  if (cls != 0 || !out || n < 4) { /* so HeapCompatibilityInformation */
    wset_lasterr(cls != 0 ? 87u : 122u);
    return 0;
  }
  *(DWORD*)out = 2; /* LFH */
  return 1;
}
static WINAPI long UuidCreate(uint8_t* u) {
  if (!u) return 1702; /* RPC_S_INVALID_ARG */
  k_random(u, 16);
  u[6] = (uint8_t)((u[6] & 0x0F) | 0x40); /* versao 4 */
  u[8] = (uint8_t)((u[8] & 0x3F) | 0x80);
  return 0;
}

/* ---------- NtQueryObject ----------
 * O Chromium confere o tipo dos handles que passa aos filhos (e o nome em
 * alguns casos). Basico (56 bytes), tipo (OBJECT_TYPE_INFORMATION, 104 bytes
 * + o nome logo depois) e nome (vazio). */
static const char* obj_type_name(HANDLE h) {
  struct wobj* o;
  if (h == (HANDLE)(intptr_t)-1) return "Process";
  if (h == (HANDLE)(intptr_t)-2) return "Thread";
  o = wh_get(h, 0);
  if (!o) return 0;
  switch (o->type) {
    case OBJ_EVENT: return "Event";
    case OBJ_THREAD: return "Thread";
    case OBJ_MUTEX: return "Mutant";
    case OBJ_SEM: return "Semaphore";
    case OBJ_TIMER: return "Timer";
    case OBJ_IOCP: return "IoCompletion";
    case OBJ_KEY: return "Key";
    case OBJ_PROCESS: return "Process";
    case OBJ_SECTION: return "Section";
    case OBJ_JOB: return "Job";
    case OBJ_FILE:
    case OBJ_FIND:
    case OBJ_SOCKET:
    case OBJ_PIPE: return "File";
  }
  return "Event";
}
static WINAPI long NtQueryObject(HANDLE h, int cls, void* buf, DWORD len, DWORD* ret) {
  const char* tn = obj_type_name(h);
  uint8_t* b = (uint8_t*)buf;
  DWORD need, i, n;
  if (!tn) return (long)0xC0000008; /* STATUS_INVALID_HANDLE */
  switch (cls) {
    case 0: { /* ObjectBasicInformation */
      struct wobj* ro = wh_raw(h); /* o do handle: pode ser copia somente leitura */
      struct wobj* o = wh_get(h, 0);
      need = 56;
      if (ret) *ret = need;
      if (len < need || !b) return (long)0xC0000004; /* STATUS_INFO_LENGTH_MISMATCH */
      memset(b, 0, need);
      {
        /* GrantedAccess real: o Chromium confere que arquivo/secao recebidos
         * como "somente leitura" nao tem direito de escrita (CHECK). Arquivo:
         * os direitos pedidos no CreateFile/DuplicateHandle; sem eles, pelo
         * modo em que o arquivo esta aberto. */
        DWORD acc = 0x001F0FFFu;
        if (ro && ro->real) acc = ro->acc;
        else if (o && o->type == OBJ_FILE)
          acc = o->acc ? o->acc : o->writable ? 0x0012019Fu : 0x00120089u; /* FILE_GENERIC_* */
        else if (o && o->type == OBJ_SECTION) acc = (o->u1 & 1) ? 0x00020005u : 0x000F001Fu;
        *(DWORD*)(b + 4) = acc;
      }
      *(DWORD*)(b + 8) = o ? (DWORD)o->refs : 1; /* HandleCount */
      *(DWORD*)(b + 12) = o ? (DWORD)o->refs + 1 : 2;
      *(DWORD*)(b + 44) = 104 + 32;            /* TypeInfoSize */
      return 0;
    }
    case 1: /* ObjectNameInformation: UNICODE_STRING vazio */
      need = 16;
      if (ret) *ret = need;
      if (len < need || !b) return (long)0xC0000004;
      memset(b, 0, need);
      return 0;
    case 2: /* ObjectTypeInformation */
      for (n = 0; tn[n]; n++) {
      }
      need = 104 + (n + 1) * 2;
      if (ret) *ret = need;
      if (len < need || !b) return (long)0xC0000004;
      memset(b, 0, 104);
      *(uint16_t*)b = (uint16_t)(n * 2);           /* Length */
      *(uint16_t*)(b + 2) = (uint16_t)((n + 1) * 2); /* MaximumLength */
      *(uint8_t**)(b + 8) = b + 104;               /* Buffer */
      for (i = 0; i <= n; i++) ((uint16_t*)(b + 104))[i] = (uint16_t)tn[i];
      *(DWORD*)(b + 16) = 1;                       /* TotalNumberOfObjects */
      *(DWORD*)(b + 20) = 1;                       /* TotalNumberOfHandles */
      *(DWORD*)(b + 84) = 0x001F0FFFu;             /* ValidAccessMask */
      return 0;
  }
  return (long)0xC0000003; /* STATUS_INVALID_INFO_CLASS */
}

/* ---------- crypt32: o que o Chromium chama ao montar os repositorios do
 * sistema. Sem certificados do Windows: ele usa a propria Chrome Root Store. */
#define CRYPT_E_NOT_FOUND 0x80092004u
static WINAPI BOOL CertAddStoreToCollection(HANDLE col, HANDLE sib, DWORD fl, DWORD pri) {
  (void)col; (void)sib; (void)fl; (void)pri;
  return 1;
}
static WINAPI BOOL CertControlStore(HANDLE st, DWORD fl, DWORD ctl, const void* p) {
  (void)st; (void)fl; (void)ctl; (void)p;
  return 1;
}
static WINAPI BOOL CertAddEncodedCertificateToStore(HANDLE st, DWORD enc, const uint8_t* b, DWORD n, DWORD disp,
                                                     void** out) {
  (void)st; (void)enc; (void)b; (void)n; (void)disp;
  if (out) *out = 0;
  wset_lasterr(CRYPT_E_NOT_FOUND);
  return 0;
}
static WINAPI BOOL CertCompareCertificateName(DWORD enc, const void* a, const void* b) {
  const DWORD* x = (const DWORD*)a;
  const DWORD* y = (const DWORD*)b;
  (void)enc;
  if (!x || !y || x[0] != y[0]) return 0; /* CERT_NAME_BLOB {cbData, pbData} */
  return memcmp(*(void* const*)(x + 2), *(void* const*)(y + 2), x[0]) == 0;
}
static WINAPI void* CertFindChainInStore(HANDLE st, DWORD enc, DWORD fl, DWORD type, const void* para, void* prev) {
  (void)st; (void)enc; (void)fl; (void)type; (void)para; (void)prev;
  wset_lasterr(CRYPT_E_NOT_FOUND);
  return 0;
}
static WINAPI BOOL CertGetCertificateContextProperty(const void* c, DWORD id, void* d, DWORD* n) {
  (void)c; (void)id; (void)d;
  if (n) *n = 0;
  wset_lasterr(CRYPT_E_NOT_FOUND);
  return 0;
}
/* CertGetEnhancedKeyUsage: sig.c (le a extensao do certificado) */
static WINAPI BOOL CertGetIntendedKeyUsage(DWORD enc, const void* ci, uint8_t* u, DWORD n) {
  (void)enc; (void)ci;
  if (u && n) memset(u, 0, n);
  return 0; /* sem extensao de uso */
}
static WINAPI long CertVerifyTimeValidity(const void* t, const void* ci) {
  (void)t;
  (void)ci;
  return 0;
}
static WINAPI BOOL CryptAcquireCertificatePrivateKey(const void* c, DWORD fl, void* r, void** key, DWORD* spec,
                                                     BOOL* free_) {
  (void)c; (void)fl; (void)r;
  if (key) *key = 0;
  if (spec) *spec = 0;
  if (free_) *free_ = 0;
  wset_lasterr(CRYPT_E_NOT_FOUND);
  return 0;
}
static WINAPI BOOL CryptVerifyCertificateSignatureEx(HANDLE p, DWORD enc, DWORD st, void* s, DWORD it, void* i,
                                                     DWORD fl, void* r) {
  (void)p; (void)enc; (void)st; (void)s; (void)it; (void)i; (void)fl; (void)r;
  wset_lasterr(0x80090006u); /* NTE_BAD_SIGNATURE */
  return 0;
}

/* ---------- acessibilidade (oleacc, UI Automation) e propsys ----------
 * Sem leitor de tela no SODOS: o Chromium carrega estas DLLs por delay-load
 * ao tratar WM_GETOBJECT e cai se a DLL faltar. Respondem "sem objeto". */
#define E_NOTIMPL_ ((long)0x80004001)
#define E_FAIL_ ((long)0x80004005)
static WINAPI long AccessibleObjectFromWindow(HANDLE w, DWORD id, const void* iid, void** out) {
  (void)w; (void)id; (void)iid;
  if (out) *out = 0;
  return E_FAIL_;
}
static WINAPI long AccessibleChildren(void* acc, long start, long n, void* arr, long* got) {
  (void)acc; (void)start; (void)n; (void)arr;
  if (got) *got = 0;
  return E_NOTIMPL_;
}
static WINAPI long CreateStdAccessibleObject(HANDLE w, long id, const void* iid, void** out) {
  (void)w; (void)id; (void)iid;
  if (out) *out = 0;
  return E_NOTIMPL_;
}
static WINAPI intptr_t LresultFromObject(const void* iid, uintptr_t wp, void* unk) {
  (void)iid; (void)wp; (void)unk;
  return E_NOTIMPL_; /* LRESULT de erro: o WM_GETOBJECT fica sem objeto */
}
static WINAPI long WindowFromAccessibleObject(void* acc, HANDLE* w) {
  (void)acc;
  if (w) *w = 0;
  return E_FAIL_;
}
static WINAPI intptr_t UiaReturnRawElementProvider(HANDLE w, uintptr_t wp, intptr_t lp, void* el) {
  (void)w; (void)wp; (void)lp; (void)el;
  return 0;
}
static WINAPI long UiaHostProviderFromHwnd(HANDLE w, void** out) {
  (void)w;
  if (out) *out = 0;
  return E_NOTIMPL_;
}
static WINAPI long UiaDisconnectProvider(void* p) {
  (void)p;
  return 0;
}
static WINAPI long UiaDisconnectAllProviders(void) { return 0; }
static WINAPI long UiaRaiseAutomationEvent(void* p, int id) {
  (void)p; (void)id;
  return 0;
}
static WINAPI long UiaRaiseAutomationPropertyChangedEvent(void* p, int id, uint8_t ov[24], uint8_t nv[24]) {
  (void)p; (void)id; (void)ov; (void)nv;
  return 0;
}
static WINAPI long UiaRaiseStructureChangedEvent(void* p, int t, int* rid, int n) {
  (void)p; (void)t; (void)rid; (void)n;
  return 0;
}
/* Sentinelas do UIA: dois IUnknown fixos (o WPF so compara o ponteiro).
 * Com E_NOTIMPL o TextPatternIdentifiers do WPF lancava excecao no cctor e
 * o ZLauncher caia no primeiro foco de teclado. */
static WINAPI long uia_qi(void* o, const void* iid, void** out) {
  static const uint8_t unk[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};
  if (!out) return (long)0x80004003;
  /* so IUnknown: o marshaler do CLR pede IManagedObject, IInspectable... e
   * chamava metodos que esta vtable de 3 entradas nao tem */
  if (iid && !memcmp(iid, unk, 16)) {
    *out = o;
    return 0;
  }
  *out = 0;
  return (long)0x80004002;
}
static WINAPI DWORD uia_ref(void* o) {
  (void)o;
  return 1;
}
static void* uia_vt[] = {(void*)uia_qi, (void*)uia_ref, (void*)uia_ref};
static void* uia_mixed[] = {uia_vt};
static void* uia_notsup[] = {uia_vt};
static WINAPI long UiaGetReservedMixedAttributeValue(void** out) {
  if (!out) return (long)0x80070057;
  *out = uia_mixed;
  return 0;
}
static WINAPI long UiaGetReservedNotSupportedValue(void** out) {
  if (!out) return (long)0x80070057;
  *out = uia_notsup;
  return 0;
}
static WINAPI BOOL UiaClientsAreListening(void) { return 0; }
/* Um id estavel por GUID, numa faixa acima dos ids do Windows de cada tipo
 * (propriedade 30000, padrao 10000, evento 20000, tipo de controle 50000,
 * atributo de texto 40000...): 0 fazia o WPF registrar identificadores nulos. */
#define UIA_IDS 1024
static struct {
  uint8_t g[16];
  int type, id;
} uia_ids[UIA_IDS];
static volatile int uia_nids, uia_lock;
static WINAPI int UiaLookupId(int type, const void* guid) {
  static const int base[] = {30000, 10000, 20000, 50000, 40000, 80000, 60000, 90000, 70000};
  int i, id = 0, n;
  if (!guid || type < 0 || type > 8) return 0;
  while (__sync_lock_test_and_set(&uia_lock, 1)) {
  }
  n = uia_nids;
  for (i = 0; i < n; i++)
    if (uia_ids[i].type == type && !memcmp(uia_ids[i].g, guid, 16)) {
      id = uia_ids[i].id;
      break;
    }
  if (!id && n < UIA_IDS) {
    int k = 0;
    for (i = 0; i < n; i++)
      if (uia_ids[i].type == type) k++;
    memcpy(uia_ids[n].g, guid, 16);
    uia_ids[n].type = type;
    uia_ids[n].id = id = base[type] + 1000 + k;
    uia_nids = n + 1;
  }
  __sync_lock_release(&uia_lock);
  return id;
}
static WINAPI long UiaRaiseNotificationEvent(void* p, int k, int pr, void* a, void* b) {
  (void)p; (void)k; (void)pr; (void)a; (void)b;
  return 0;
}
static WINAPI long UiaRaiseTextEditTextChangedEvent(void* p, int t, void* a) {
  (void)p; (void)t; (void)a;
  return 0;
}
static WINAPI long InitPropVariantFromCLSID(const void* clsid, uint8_t* pv) {
  (void)clsid;
  if (pv) memset(pv, 0, PROPVAR_SZ);
  return E_NOTIMPL_;
}
static WINAPI long PSCreateMemoryPropertyStore(const void* iid, void** out) {
  (void)iid;
  if (out) *out = 0;
  return E_NOTIMPL_;
}
static WINAPI int VariantCompare(const void* a, const void* b) {
  (void)a;
  (void)b;
  return 0;
}

/* ---------- memoria de outro processo ----------
 * Um espaco de enderecos so: ler/gravar "no outro processo" e copiar. O
 * crashpad-handler le a memoria do cliente ao registrar e ao gerar o dump.
 * So enderecos possiveis (canonicos, fora da pagina 0); sem garantia de que
 * a pagina exista: endereco virtual nao commitado ainda falharia. */
static int rpm_ok(const void* a, size_t n) {
  uintptr_t v = (uintptr_t)a;
  return v >= 0x10000 && v + n >= v && v + n < 0x0000800000000000ull;
}
static WINAPI BOOL ReadProcessMemory(HANDLE p, const void* a, void* buf, size_t n, size_t* got) {
  (void)p;
  if (got) *got = 0;
  if (!buf || !rpm_ok(a, n)) {
    wset_lasterr(299); /* ERROR_PARTIAL_COPY */
    return 0;
  }
  memcpy(buf, a, n);
  if (got) *got = n;
  return 1;
}
static WINAPI BOOL WriteProcessMemory(HANDLE p, void* a, const void* buf, size_t n, size_t* got) {
  (void)p;
  if (got) *got = 0;
  if (!buf || !rpm_ok(a, n)) {
    wset_lasterr(299);
    return 0;
  }
  memcpy(a, buf, n);
  if (got) *got = n;
  return 1;
}


/* ---------- o que o claude-native-binding.node importa ----------
 * mpr, ncrypt, wevtapi, energia, WTHelper...: respondem "nao suportado"
 * para o modulo carregar; NtCreateFile/NtReadFile/NtWriteFile vao para as
 * funcoes Win32 de arquivo. */
typedef HANDLE(WINAPI* cfw_fn)(const wchar16*, DWORD, DWORD, void*, DWORD, DWORD, HANDLE);
typedef BOOL(WINAPI* rf_fn)(HANDLE, void*, DWORD, DWORD*, void*);
typedef BOOL(WINAPI* sfp_fn)(HANDLE, int64_t, int64_t*, DWORD);
struct ntiosb {
  uintptr_t status;
  uintptr_t info;
};
static long nt_status_of(DWORD e) {
  switch (e) {
    case 2: return (long)0xC0000034;   /* OBJECT_NAME_NOT_FOUND */
    case 3: return (long)0xC000003A;   /* OBJECT_PATH_NOT_FOUND */
    case 80:
    case 183: return (long)0xC0000035; /* OBJECT_NAME_COLLISION */
    case 32: return (long)0xC0000043;  /* SHARING_VIOLATION */
    case 6: return (long)0xC0000008;   /* INVALID_HANDLE */
    case 38: return (long)0xC0000011;  /* END_OF_FILE */
    case 109: return (long)0xC000014B; /* PIPE_BROKEN */
    case 112: return (long)0xC000007F; /* DISK_FULL */
    case 123: return (long)0xC0000033; /* OBJECT_NAME_INVALID */
    case 145: return (long)0xC0000101; /* DIRECTORY_NOT_EMPTY */
    case 231: return (long)0xC00000AE; /* PIPE_BUSY */
    case 232: return (long)0xC00000B1; /* PIPE_CLOSING */
    case 233: return (long)0xC00000B0; /* PIPE_DISCONNECTED */
    case 234: return (long)0x80000005; /* BUFFER_OVERFLOW */
    case 536: return (long)0xC00000B3; /* PIPE_LISTENING */
    case 995: return (long)0xC0000120; /* CANCELLED */
  }
  return (long)0xC0000022; /* ACCESS_DENIED */
}
/* "\??\C:\x" e "\\?\C:\x" -> "C:\x" (no lugar) */
static void nt_dos_name(wchar16* n) {
  int k = 0, i;
  if (n[0] == '\\' && (n[1] == '?' || n[1] == '\\') && n[2] == '?' && n[3] == '\\') k = 4;
  if (!k) return;
  for (i = 0; n[i + k]; i++) n[i] = n[i + k];
  n[i] = 0;
}
#define NPROOT 0x4E50524F4F54ull /* wobj.u1 do handle de "\Device\NamedPipe\" */
static int nt_prefix(const wchar16* n, const char* pre) {
  int i;
  for (i = 0; pre[i]; i++) {
    wchar16 c = n[i], p = (wchar16)(unsigned char)pre[i];
    if (c >= 'A' && c <= 'Z') c += 32;
    if (p >= 'A' && p <= 'Z') p += 32;
    if (c != p) return 0;
  }
  return i;
}
/* troca os k primeiros caracteres de n por pre (cap = capacidade de n) */
static int nt_reprefix(wchar16* n, int k, const char* pre, int cap) {
  int len = (int)wstrlen16(n) - k, m = (int)strlen(pre), i;
  if (len + m >= cap) return 0;
  memmove(n + m, n + k, (size_t)(len + 1) * 2);
  for (i = 0; i < m; i++) n[i] = (wchar16)(unsigned char)pre[i];
  return 1;
}
/* nome de um OBJECT_ATTRIBUTES (RootDirectory em +8, UNICODE_STRING em +16) na
 * forma do Win32. *pipe_end: o pipe cujo handle veio em RootDirectory com nome
 * vazio (NtOpenFile da outra ponta de um pipe anonimo). */
static int oa_name2(const uint8_t* oa, wchar16* name, int cap, HANDLE* pipe_end, int* nproot) {
  const uint8_t* us;
  struct wobj* root;
  HANDLE rh;
  DWORD n;
  int k;
  if (pipe_end) *pipe_end = 0;
  if (nproot) *nproot = 0;
  if (!oa) return -1;
  us = *(const uint8_t* const*)(oa + 16);
  rh = *(const HANDLE*)(oa + 8);
  n = us ? *(const uint16_t*)us / 2 : 0;
  if ((!us && !rh) || (int)n >= cap) return -1;
  if (n) memcpy(name, *(const wchar16* const*)(us + 8), n * 2);
  name[n] = 0;
  root = rh ? wh_get(rh, 0) : 0;
  if (root && root->type == OBJ_PIPE && !n) {
    if (pipe_end) *pipe_end = rh;
    return 0;
  }
  if (root && root->type == OBJ_MISC && root->u1 == NPROOT) {
    if (nproot) *nproot = 1;
    return nt_reprefix(name, 0, "\\\\.\\pipe\\", cap) ? (int)wstrlen16(name) : -1;
  }
  if (root && root->type == OBJ_FILE && root->path && name[0] != '\\') { /* relativo a uma pasta aberta */
    char pre[300];
    if (strlen(root->path) > sizeof(pre) - 2) return -1;
    strcpy(pre, root->path);
    if (pre[0] && n && pre[strlen(pre) - 1] != '\\') strcat(pre, "\\");
    return nt_reprefix(name, 0, pre, cap) ? (int)wstrlen16(name) : -1;
  }
  if ((k = nt_prefix(name, "\\Device\\NamedPipe")) != 0 && (!name[k] || name[k] == '\\')) {
    if (!name[k] || !name[k + 1]) {
      if (nproot) *nproot = 1;
      name[0] = 0;
      return 0;
    }
    return nt_reprefix(name, k + 1, "\\\\.\\pipe\\", cap) ? (int)wstrlen16(name) : -1;
  }
  if ((k = nt_prefix(name, "\\??\\pipe\\")) != 0)
    return nt_reprefix(name, k, "\\\\.\\pipe\\", cap) ? (int)wstrlen16(name) : -1;
  if ((k = nt_prefix(name, "\\??\\UNC\\")) != 0)
    return nt_reprefix(name, k, "\\\\", cap) ? (int)wstrlen16(name) : -1;
  if ((k = nt_prefix(name, "\\??\\")) != 0) nt_reprefix(name, k, "", cap);
  else nt_dos_name(name);
  return (int)wstrlen16(name);
}
static int oa_name(const uint8_t* oa, wchar16* name, int cap) { return oa_name2(oa, name, cap, 0, 0); }
HANDLE wpipe_open_end(HANDLE server, DWORD flags); /* pipe.c */
HANDLE wafd_open(void);                             /* net.c */
/* o nome e \Device\Afd ou \Device\Afd\<algo> (o mio do Rust abre \Device\Afd\Mio) */
static int oa_is_afd(const uint8_t* oa) {
  static const char afd[] = "\\DEVICE\\AFD";
  const uint8_t* u = *(const uint8_t* const*)(oa + 16);
  const wchar16* b;
  int n, i;
  if (!u || *(HANDLE const*)(oa + 8)) return 0;
  n = *(const uint16_t*)u / 2;
  b = *(const wchar16* const*)(u + 8);
  if (!b || n < (int)sizeof(afd) - 1) return 0;
  for (i = 0; i < (int)sizeof(afd) - 1; i++) {
    unsigned c = b[i];
    if (c >= 'a' && c <= 'z') c -= 32;
    if (c != (unsigned)(uint8_t)afd[i]) return 0;
  }
  return n == i || b[i] == '\\';
}
static WINAPI long NtCreateFile(HANDLE* out, DWORD access, const uint8_t* oa, struct ntiosb* io, void* alloc,
                                DWORD attrs, DWORD share, DWORD disp, DWORD opts, void* ea, DWORD ealen) {
  static const DWORD map[6] = {2, 3, 1, 4, 5, 2};
  cfw_fn cf = LOOKF(cfw_fn, "CreateFileW");
  wchar16 name[400];
  DWORD fl = 0;
  HANDLE h, pend;
  int nproot;
  (void)alloc; (void)ea; (void)ealen;
  if (!out || !oa || !cf) return (long)0xC000000D;
  if (oa_is_afd(oa)) {
    h = wafd_open();
    if (!h) return (long)0xC0000017; /* NO_MEMORY */
    *out = h;
    if (io) { io->status = 0; io->info = 1; }
    return 0;
  }
  if (oa_name2(oa, name, 400, &pend, &nproot) < 0)
    return *(const uint8_t* const*)(oa + 16) ? (long)0xC0000106 /* NAME_TOO_LONG */ : (long)0xC000000D;
  if (opts & 1) fl |= 0x02000000; /* FILE_DIRECTORY_FILE -> BACKUP_SEMANTICS */
  /* sem FILE_NON_DIRECTORY_FILE, abrir o que ja existe aceita pasta */
  if (!(opts & 0x40) && disp == 1) fl |= 0x02000000;
  if (opts & 0x1000) fl |= 0x04000000; /* DELETE_ON_CLOSE */
  if (!(opts & 0x30) && (pend || nt_prefix(name, "\\\\.\\pipe\\"))) fl |= 0x40000000; /* pipe sem SYNCHRONOUS_IO -> OVERLAPPED */
  if (pend) h = wpipe_open_end(pend, fl & 0x40000000);
  else if (nproot && !name[0]) { /* a raiz dos pipes: so serve de RootDirectory */
    struct wobj* o = wobj_new(OBJ_MISC);
    if (o) o->u1 = NPROOT;
    h = o ? wh_new(o) : 0;
    if (!h) return (long)0xC0000017;
  } else
    h = cf(name, access, share, 0, disp < 6 ? map[disp] : 3, fl | (attrs ? attrs : 0x80), 0);
  if (h == (HANDLE)(intptr_t)-1) {
    long st = nt_status_of(wget_lasterr());
    if (io) { io->status = (uintptr_t)(intptr_t)st; io->info = 0; }
    return st;
  }
  *out = h;
  if (io) { io->status = 0; io->info = 1; /* FILE_OPENED */ }
  return 0;
}
#ifndef __i386__
int wnt_pipe_rw(int wr, HANDLE h, HANDLE ev, void* ctx, struct ntiosb* io, void* buf, DWORD len, long* st); /* ntio.c */
int wnt_pipe_listen(HANDLE h, HANDLE ev, void* ctx, struct ntiosb* io, long* st);
#endif
static long nt_rw(int wr, HANDLE h, HANDLE ev, void* ctx, struct ntiosb* io, void* buf, DWORD len,
                  const int64_t* off) {
  rf_fn f = LOOKF(rf_fn, wr ? "WriteFile" : "ReadFile");
  sfp_fn sp = LOOKF(sfp_fn, "SetFilePointerEx");
  DWORD got = 0;
  long st = 0;
  if (!f) return (long)0xC0000002;
#ifndef __i386__
  if (wnt_pipe_rw(wr, h, ev, ctx, io, buf, len, &st)) return st; /* pipe numa porta de conclusao */
#endif
  if (wh_get(h, OBJ_PIPE)) off = 0;
  if (off && *off >= 0 && sp) sp(h, *off, 0, 0);
  if (off && *off == -1 && wr && sp) sp(h, 0, 0, 2); /* FILE_WRITE_TO_END_OF_FILE */
  if (!f(h, buf, len, &got, 0)) {
    DWORD e = wget_lasterr();
    st = !wr && e == 232 ? (long)0xC00000D9 /* PIPE_EMPTY */ : nt_status_of(e);
  } else if (!wr && len && !got) st = (long)0xC0000011; /* END_OF_FILE */
  if (io) { io->status = (uintptr_t)(intptr_t)st; io->info = got; }
  if (ev) {
    typedef BOOL(WINAPI * se_fn)(HANDLE);
    se_fn se = LOOKF(se_fn, "SetEvent");
    if (se) se(ev);
  }
  if (ctx && st == 0) { /* arquivo ligado a uma porta de conclusao */
    struct wobj* o = wh_get(h, OBJ_FILE);
    if (o && o->p1 && !o->skip_ok) wiocp_post((struct wobj*)o->p1, got, (uintptr_t)o->u1, ctx);
  }
  return st;
}
static WINAPI long NtReadFile(HANDLE h, HANDLE ev, void* apc, void* ctx, struct ntiosb* io, void* buf, DWORD len,
                              const int64_t* off, DWORD* key) {
  (void)apc; (void)key;
  return nt_rw(0, h, ev, ctx, io, buf, len, off);
}
static WINAPI long NtWriteFile(HANDLE h, HANDLE ev, void* apc, void* ctx, struct ntiosb* io, const void* buf, DWORD len,
                               const int64_t* off, DWORD* key) {
  (void)apc; (void)key;
  return nt_rw(1, h, ev, ctx, io, (void*)buf, len, off);
}
/* ---------- ntdll que o Claude Code (claude.exe, Bun) importa direto ----------
 * Sem elas o stub encerrava o processo (0xC0000139) na partida. */
static WINAPI long NtOpenFile(HANDLE* out, DWORD access, const uint8_t* oa, struct ntiosb* io, DWORD share,
                              DWORD opts) {
  return NtCreateFile(out, access, oa, io, 0, 0, share, 1 /* FILE_OPEN */, opts, 0, 0);
}
struct attr_data_ {
  DWORD attrs;
  uint64_t ctime, atime, mtime;
  DWORD size_hi, size_lo;
} __attribute__((packed));
typedef BOOL(WINAPI* gfae_fn)(const wchar16*, int, struct attr_data_*);
/* FILE_BASIC_INFORMATION: 4 tempos (LARGE_INTEGER) + atributos */
static WINAPI long NtQueryAttributesFile(const uint8_t* oa, uint8_t* info) {
  gfae_fn ga = LOOKF(gfae_fn, "GetFileAttributesExW");
  wchar16 name[400];
  struct attr_data_ d;
  if (oa_name(oa, name, 400) < 0 || !info || !ga) return (long)0xC000000D;
  if (!ga(name, 0, &d)) return nt_status_of(wget_lasterr());
  memcpy(info, &d.ctime, 8);
  memcpy(info + 8, &d.atime, 8);
  memcpy(info + 16, &d.mtime, 8);
  memcpy(info + 24, &d.mtime, 8);
  memcpy(info + 32, &d.attrs, 4);
  return 0;
}
static WINAPI long NtClose(HANDLE h) {
  typedef BOOL(WINAPI * ch_fn)(HANDLE);
  ch_fn ch = LOOKF(ch_fn, "CloseHandle");
  return ch && ch(h) ? 0 : (long)0xC0000008;
}
static WINAPI long NtQuerySecurityObject(HANDLE h, DWORD what, void* sd, DWORD len, DWORD* need) {
  (void)h; (void)what; (void)sd; (void)len;
  if (need) *need = 0;
  return (long)0xC00000BB; /* NOT_SUPPORTED */
}
static WINAPI long NtSetSecurityObject(HANDLE h, DWORD what, void* sd) {
  (void)h; (void)what; (void)sd;
  return 0;
}
static WINAPI long NtOpenDirectoryObject(HANDLE* out, DWORD access, const void* oa) {
  (void)access; (void)oa;
  if (out) *out = 0;
  return (long)0xC0000022;
}
static WINAPI long NtFsControlFile(HANDLE h, HANDLE ev, void* apc, void* ctx, struct ntiosb* io, DWORD code,
                                   void* in, DWORD inlen, void* out, DWORD outlen) {
  (void)apc; (void)inlen;
#ifndef __i386__
  long st = 0;
  if (code == 0x110008 && wnt_pipe_listen(h, ev, ctx, io, &st)) return st; /* FSCTL_PIPE_LISTEN */
#endif
  if (code == 0x110004 && wh_get(h, OBJ_PIPE)) { /* FSCTL_PIPE_DISCONNECT */
    typedef BOOL(WINAPI * dp_fn)(HANDLE);
    dp_fn dp = LOOKF(dp_fn, "DisconnectNamedPipe");
    if (dp) dp(h);
    if (io) { io->status = 0; io->info = 0; }
    return 0;
  }
  if (code == 0x11400C && wh_get(h, OBJ_PIPE) && out && outlen >= 16) {
    /* FSCTL_PIPE_PEEK: estado, bytes na fila, mensagens, resto da mensagem, dados */
    typedef BOOL(WINAPI * pk_fn)(HANDLE, void*, DWORD, DWORD*, DWORD*, DWORD*);
    pk_fn pk = LOOKF(pk_fn, "PeekNamedPipe");
    DWORD rd = 0, avail = 0, left = 0, *o = (DWORD*)out;
    if (pk && pk(h, o + 4, outlen - 16, &rd, &avail, &left)) {
      o[0] = 3; /* FILE_PIPE_CONNECTED_STATE */
      o[1] = avail;
      o[2] = 0;
      o[3] = left;
      if (io) { io->status = avail > rd ? 0x80000005u : 0; io->info = 16 + rd; }
      return avail > rd ? (long)0x80000005 : 0;
    }
    {
      long e = nt_status_of(wget_lasterr());
      if (io) { io->status = (uintptr_t)(intptr_t)e; io->info = 0; }
      return e;
    }
  }
  if (code == 0x110018 && in) { /* FSCTL_PIPE_WAIT: ha instancia livre? {prazo, bytes, com prazo, nome} */
    typedef BOOL(WINAPI * wn_fn)(const wchar16*, DWORD);
    wn_fn wn = LOOKF(wn_fn, "WaitNamedPipeW");
    const uint8_t* q = (const uint8_t*)in;
    wchar16 nm[300];
    DWORD k = *(const DWORD*)(q + 8) / 2;
    long e = 0;
    if (k > 299) k = 299;
    memcpy(nm, q + 14, k * 2);
    nm[k] = 0;
    if (wn && !wn(nm, 1)) e = wget_lasterr() == 2 ? (long)0xC0000034 : (long)0xC00000B5; /* NOT_FOUND, IO_TIMEOUT */
    if (io) { io->status = (uintptr_t)(intptr_t)e; io->info = 0; }
    return e;
  }
  if (wine_debug) wlogx("NtFsControlFile sem suporte, codigo ", code);
  if (io) { io->status = (uintptr_t)(intptr_t)(long)0xC0000010; io->info = 0; }
  return (long)0xC0000010; /* INVALID_DEVICE_REQUEST */
}
static WINAPI long NtCreateNamedPipeFile(HANDLE* out, DWORD access, const uint8_t* oa, struct ntiosb* io,
                                         DWORD share, DWORD disp, DWORD opts, DWORD type, DWORD rmode,
                                         DWORD cmode, DWORD maxi, DWORD inq, DWORD outq, const int64_t* tmo) {
  typedef HANDLE(WINAPI * cnp_fn)(const wchar16*, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, void*);
  cnp_fn cnp = LOOKF(cnp_fn, "CreateNamedPipeW");
  wchar16 full[420];
  int k;
  HANDLE h;
  DWORD om = 0;
  (void)share; (void)disp; (void)tmo; (void)cmode;
  if (!out || !cnp || oa_name2(oa, full, 420, 0, 0) < 0) return (long)0xC000000D;
  /* "\Device\NamedPipe\x" ja virou "\\.\pipe\x" */
  k = nt_prefix(full, "\\\\.\\pipe\\");
  if (!k) {
    if (!nt_reprefix(full, 0, "\\\\.\\pipe\\", 420)) return (long)0xC0000106;
    k = 9;
  }
  if (!full[k]) { /* pipe anonimo (RootDirectory e nome vazio): um nome que ninguem usa */
    static volatile uint32_t seq;
    static const char hx[] = "0123456789abcdef";
    uint32_t v = __sync_add_and_fetch(&seq, 1), p = wp()->pid;
    int i;
    for (i = 0; i < 8; i++) full[k++] = (wchar16)hx[(p >> (28 - 4 * i)) & 15];
    full[k++] = '-';
    full[k++] = 'n';
    full[k++] = 't';
    for (i = 0; i < 8; i++) full[k++] = (wchar16)hx[(v >> (28 - 4 * i)) & 15];
    full[k] = 0;
  }
  if (access & 0x80000000u) om |= 1; /* GENERIC_READ -> PIPE_ACCESS_INBOUND */
  if (access & 0x40000000u) om |= 2;
  if (access & 1) om |= 1;           /* FILE_READ_DATA */
  if (access & 2) om |= 2;           /* FILE_WRITE_DATA */
  if (!om) om = 3;
  if (!(opts & 0x30)) om |= 0x40000000u; /* sem SYNCHRONOUS_IO -> OVERLAPPED */
  h = cnp(full, om, (type ? 4 : 0) | (rmode ? 2 : 0), maxi ? maxi : 255, outq, inq, 0, 0);
  if (h == (HANDLE)(intptr_t)-1) {
    long st = nt_status_of(wget_lasterr());
    if (io) { io->status = (uintptr_t)(intptr_t)st; io->info = 0; }
    return st;
  }
  *out = h;
  if (io) { io->status = 0; io->info = 2; /* FILE_CREATED */ }
  return 0;
}
/* RtlUnwind: exc.c (x64) e exc32.c (i386) */
/* apiset: "IsApiSetImplemented" responde nao para tudo (o chamador cai no
 * caminho antigo) */
static WINAPI BOOL IsApiSetImplemented(const char* name) {
  (void)name;
  return 0;
}
static WINAPI BOOL QueryUnbiasedInterruptTime(uint64_t* t) {
  if (!t) return 0;
  *t = wnow_ms() * 10000ull;
  return 1;
}
static WINAPI BOOL IsProcessInJob(HANDLE p, HANDLE job, BOOL* r) {
  (void)p; (void)job;
  if (r) *r = 0;
  return 1;
}
static WINAPI long GetApplicationUserModelId(HANDLE p, DWORD* len, wchar16* id) {
  (void)p; (void)id;
  if (len) *len = 0;
  return 15703; /* APPMODEL_ERROR_NO_APPLICATION */
}
static WINAPI long UnregisterApplicationRestart(void) { return 0; }
static WINAPI HANDLE OpenFileById(HANDLE vol, void* id, DWORD acc, DWORD share, void* sa, DWORD fl) {
  (void)vol; (void)id; (void)acc; (void)share; (void)sa; (void)fl;
  wset_lasterr(50);
  return (HANDLE)(intptr_t)-1;
}
static WINAPI BOOL StartServiceW(HANDLE s, DWORD n, const wchar16** a) {
  (void)s; (void)n; (void)a;
  wset_lasterr(1060); /* SERVICE_DOES_NOT_EXIST */
  return 0;
}
static WINAPI long DwmFlush(void) { return 0; }
/* Ligada, como em todo Windows 8+. O Delphi XE+ escolhe por isto o
 * BeginBufferedPaint (desenha direto na janela, uimisc.c); desligada, ele
 * desenharia num bitmap e o copiaria por cima do que os controles embutidos
 * pintam na janela. O stub nao gravava o BOOL. */
static WINAPI long DwmIsCompositionEnabled(BOOL* on) {
  if (on) *on = 1;
  return 0;
}
static WINAPI DWORD GetExtendedTcpTable(void* t, DWORD* sz, BOOL order, DWORD af, int cls, DWORD r) {
  (void)t; (void)order; (void)af; (void)cls; (void)r;
  if (sz) *sz = 0;
  return 50; /* ERROR_NOT_SUPPORTED */
}
static WINAPI DWORD WNetOpenEnumW(DWORD sc, DWORD ty, DWORD us, void* res, HANDLE* h) {
  (void)sc; (void)ty; (void)us; (void)res;
  if (h) *h = 0;
  return 1222; /* ERROR_NO_NETWORK */
}
static WINAPI DWORD WNetEnumResourceW(HANDLE h, DWORD* n, void* buf, DWORD* sz) {
  (void)h; (void)buf; (void)sz;
  if (n) *n = 0;
  return 259; /* ERROR_NO_MORE_ITEMS */
}
static WINAPI DWORD WNetCloseEnum(HANDLE h) { (void)h; return 0; }
#define NTE_NOT_SUPPORTED_ ((long)0x80090029)
static WINAPI long NCryptOpenStorageProvider(uintptr_t* p, const wchar16* name, DWORD fl) {
  (void)name; (void)fl;
  if (p) *p = 0;
  return NTE_NOT_SUPPORTED_;
}
static WINAPI long NCryptOpenKey(uintptr_t p, uintptr_t* k, const wchar16* n, DWORD spec, DWORD fl) {
  (void)p; (void)n; (void)spec; (void)fl;
  if (k) *k = 0;
  return (long)0x80090016; /* NTE_BAD_KEYSET */
}
static WINAPI long NCryptCreatePersistedKey(uintptr_t p, uintptr_t* k, const wchar16* alg, const wchar16* n, DWORD spec,
                                            DWORD fl) {
  (void)p; (void)alg; (void)n; (void)spec; (void)fl;
  if (k) *k = 0;
  return NTE_NOT_SUPPORTED_;
}
static WINAPI long NCryptFinalizeKey(uintptr_t k, DWORD fl) { (void)k; (void)fl; return NTE_NOT_SUPPORTED_; }
static WINAPI long NCryptExportKey(uintptr_t k, uintptr_t e, const wchar16* t, void* pl, void* out, DWORD n, DWORD* got,
                                   DWORD fl) {
  (void)k; (void)e; (void)t; (void)pl; (void)out; (void)n; (void)fl;
  if (got) *got = 0;
  return NTE_NOT_SUPPORTED_;
}
static WINAPI long NCryptSignHash(uintptr_t k, void* pad, const void* h, DWORD hn, void* sig, DWORD sn, DWORD* got,
                                  DWORD fl) {
  (void)k; (void)pad; (void)h; (void)hn; (void)sig; (void)sn; (void)fl;
  if (got) *got = 0;
  return NTE_NOT_SUPPORTED_;
}
static WINAPI long NCryptFreeObject(uintptr_t o) { (void)o; return 0; }
static WINAPI BOOL GetPwrCapabilities(void* c) {
  if (c) memset(c, 0, 76);
  return 1;
}
static WINAPI DWORD PowerGetActiveScheme(void* root, void** guid) {
  (void)root;
  if (guid) *guid = 0;
  return 2; /* ERROR_FILE_NOT_FOUND */
}
static WINAPI DWORD PowerReadACValueIndex(void* r, const void* s, const void* sg, const void* st, DWORD* v) {
  (void)r; (void)s; (void)sg; (void)st;
  if (v) *v = 0;
  return 2;
}
static WINAPI DWORD PowerReadDCValueIndex(void* r, const void* s, const void* sg, const void* st, DWORD* v) {
  (void)r; (void)s; (void)sg; (void)st;
  if (v) *v = 0;
  return 2;
}
#define E_NOTIMPL_ ((long)0x80004001)
/* PROPVARIANT: vt em +0, valor em +8. O Discord (win_audio_device, Rust) le o
 * nome de cada aparelho do WASAPI com PropVariantToBSTR; com E_NOTIMPL a
 * lista de som ficava vazia (16/12/2026). */
static WINAPI long PropVariantToBSTR(const void* pv, void** b) {
  typedef void*(WINAPI * sas_fn)(const wchar16*);
  sas_fn sas = (sas_fn)builtin_lookup("SysAllocString");
  const uint8_t* v = (const uint8_t*)pv;
  wchar16 tmp[24];
  const wchar16* src = tmp;
  uint16_t vt;
  if (!b || !v || !sas) return (long)0x80070057;
  *b = 0;
  vt = *(const uint16_t*)v;
  tmp[0] = 0;
  if (vt == 31 || vt == 8) { /* VT_LPWSTR, VT_BSTR */
    src = *(wchar16* const*)(v + 8);
    if (!src) src = tmp;
  } else if (vt == 30) { /* VT_LPSTR */
    const char* a = *(char* const*)(v + 8);
    wchar16* w = a ? wdup8to16(a) : 0;
    *b = sas(w ? w : tmp);
    k_free(w);
    return *b ? 0 : (long)0x8007000E;
  } else if (vt == 19 || vt == 3 || vt == 18 || vt == 2 || vt == 17 || vt == 16 || vt == 11) {
    /* VT_UI4, VT_I4, VT_UI2, VT_I2, VT_UI1, VT_I1, VT_BOOL */
    int64_t x = vt == 19 ? (int64_t) * (const uint32_t*)(v + 8) : vt == 3 ? *(const int32_t*)(v + 8)
              : vt == 18 ? *(const uint16_t*)(v + 8) : vt == 2 || vt == 11 ? *(const int16_t*)(v + 8)
              : vt == 17 ? *(const uint8_t*)(v + 8) : *(const int8_t*)(v + 8);
    char d[24];
    int i = 0, k = 0, neg = x < 0;
    uint64_t u = neg ? (uint64_t)(-x) : (uint64_t)x;
    do d[i++] = (char)('0' + u % 10); while ((u /= 10) && i < 22);
    if (neg) tmp[k++] = '-';
    while (i) tmp[k++] = (wchar16)d[--i];
    tmp[k] = 0;
  } else if (vt != 0 && vt != 1) { /* VT_EMPTY e VT_NULL viram texto vazio */
    return (long)0x80020005; /* DISP_E_TYPEMISMATCH */
  }
  *b = sas(src);
  return *b ? 0 : (long)0x8007000E;
}
/* avrt.dll (MMCSS): o SODOS nao tem classes de tarefa multimidia; devolve um
 * handle de mentira para a thread de audio do WebRTC seguir (Discord). */
static WINAPI HANDLE AvSetMmThreadCharacteristicsW(const void* task, DWORD* index) {
  (void)task;
  if (index) *index = 1;
  return (HANDLE)(uintptr_t)0x4d4d4353;
}
static WINAPI HANDLE AvSetMmThreadCharacteristicsA(const char* task, DWORD* index) {
  return AvSetMmThreadCharacteristicsW(task, index);
}
static WINAPI int AvRevertMmThreadCharacteristics(HANDLE h) {
  (void)h;
  return 1;
}
static WINAPI int AvSetMmThreadPriority(HANDLE h, int prio) {
  (void)h;
  (void)prio;
  return 1;
}

static WINAPI long PropVariantToUInt32(const void* pv, uint32_t* out) {
  const uint8_t* v = (const uint8_t*)pv;
  uint16_t vt;
  if (!v || !out) return (long)0x80070057;
  *out = 0;
  vt = *(const uint16_t*)v;
  switch (vt) {
    case 19: case 3: case 23: case 22: *out = *(const uint32_t*)(v + 8); break; /* UI4 I4 UINT INT */
    case 18: *out = *(const uint16_t*)(v + 8); break;
    case 2: case 11: *out = (uint32_t)(int32_t) * (const int16_t*)(v + 8); break;
    case 17: *out = *(const uint8_t*)(v + 8); break;
    case 16: *out = (uint32_t)(int32_t) * (const int8_t*)(v + 8); break;
    case 21: case 20: *out = (uint32_t) * (const uint64_t*)(v + 8); break;
    case 0: return (long)0x80070490; /* VT_EMPTY: E_NOTFOUND... o Windows da TYPE_E_... */
    default: return (long)0x80020005;
  }
  return 0;
}
static WINAPI long VariantToBoolean(const void* v, BOOL* b) { (void)v; if (b) *b = 0; return E_NOTIMPL_; }
static WINAPI long VariantToPropVariant(const void* v, void* pv) { (void)v; (void)pv; return E_NOTIMPL_; }
static WINAPI long SHGetKnownFolderItem(const void* id, DWORD fl, HANDLE tok, const void* iid, void** out) {
  (void)id; (void)fl; (void)tok; (void)iid;
  if (out) *out = 0;
  return E_NOTIMPL_;
}
static WINAPI long AssocCreate(uint8_t clsid[16], const void* iid, void** out) {
  (void)clsid; (void)iid;
  if (out) *out = 0;
  return E_NOTIMPL_;
}
static WINAPI long CLSIDFromProgID(const wchar16* prog, void* clsid) {
  (void)prog;
  if (clsid) memset(clsid, 0, 16);
  return (long)0x800401F3; /* CO_E_CLASSSTRING */
}
static WINAPI long CoIncrementMTAUsage(void** cookie) {
  if (cookie) *cookie = (void*)1;
  return 0;
}
static WINAPI BOOL GetGUIThreadInfo(DWORD tid, uint8_t* info) {
  (void)tid;
  if (!info) return 0;
  {
    DWORD sz = *(DWORD*)info;
    memset(info, 0, sz >= 72 ? 72 : sz);
    *(DWORD*)info = sz;
  }
  return 1;
}
static WINAPI short VkKeyScanExW(wchar16 c, void* hkl) {
  (void)hkl;
  if (c >= 'a' && c <= 'z') return (short)(c - 32);
  if (c >= 'A' && c <= 'Z') return (short)(0x100 | c);
  if (c >= '0' && c <= '9') return (short)c;
  if (c == ' ') return 0x20;
  return -1;
}
static WINAPI HANDLE EvtQuery(HANDLE s, const wchar16* p, const wchar16* q, DWORD fl) {
  (void)s; (void)p; (void)q; (void)fl;
  wset_lasterr(15007); /* ERROR_EVT_CHANNEL_NOT_FOUND */
  return 0;
}
static WINAPI BOOL EvtNext(HANDLE r, DWORD n, HANDLE* ev, DWORD to, DWORD fl, DWORD* got) {
  (void)r; (void)n; (void)ev; (void)to; (void)fl;
  if (got) *got = 0;
  wset_lasterr(259);
  return 0;
}
static WINAPI BOOL EvtRender(HANDLE c, HANDLE f, DWORD fl, DWORD n, void* b, DWORD* used, DWORD* cnt) {
  (void)c; (void)f; (void)fl; (void)n; (void)b;
  if (used) *used = 0;
  if (cnt) *cnt = 0;
  wset_lasterr(50);
  return 0;
}
static WINAPI BOOL EvtClose(HANDLE h) { (void)h; return 1; }
static WINAPI void* WTHelperGetProvSignerFromChain(void* p, DWORD i, BOOL c, DWORD j) {
  (void)p; (void)i; (void)c; (void)j;
  return 0;
}
static WINAPI void* WTHelperGetProvCertFromChain(void* s, DWORD i) { (void)s; (void)i; return 0; }

/* informacao de erro COM (oleaut32 #200-202): nao ha objeto de erro */
static WINAPI long GetErrorInfo(DWORD r, void** out) {
  (void)r;
  if (out) *out = 0;
  return 1; /* S_FALSE */
}
static WINAPI long SetErrorInfo(DWORD r, void* e) {
  (void)r; (void)e;
  return 0;
}
static WINAPI long CreateErrorInfo(void** out) {
  if (out) *out = 0;
  return (long)0x80004001; /* E_NOTIMPL */
}

/* ---------- Windows Installer (msi.dll) ----------
 * Um Windows sem nenhum produto MSI registrado: enumeracoes acabam na hora,
 * consultas respondem "produto/componente desconhecido". O OfficeSetup.exe
 * (Click-to-Run, 32 bits) procura Office MSI antigo pela carga atrasada da
 * msi.dll, por ordinal (#39 MsiEnumComponentQualifiersW); com o stub generico
 * (0 = ERROR_SUCCESS e ret sem bytes) a pilha desalinhava e ele caia num
 * push_back com o ebx errado. */
#define MSI_NO_MORE_ITEMS 259u
#define MSI_UNKNOWN_PRODUCT 1605u
#define MSI_UNKNOWN_COMPONENT 1607u
#define MSI_STATE_UNKNOWN (-1) /* INSTALLSTATE_UNKNOWN */
static WINAPI unsigned MsiCloseHandle(DWORD h) {
  (void)h;
  return 0;
}
static WINAPI unsigned MsiCloseAllHandles(void) { return 0; }
static WINAPI unsigned MsiEnumProductsW(DWORD i, wchar16* buf) {
  (void)i;
  if (buf) buf[0] = 0;
  return MSI_NO_MORE_ITEMS;
}
static WINAPI unsigned MsiEnumProductsA(DWORD i, char* buf) {
  (void)i;
  if (buf) buf[0] = 0;
  return MSI_NO_MORE_ITEMS;
}
static WINAPI unsigned MsiEnumProductsExW(const wchar16* prod, const wchar16* sid, DWORD ctx, DWORD i, wchar16* code,
                                          DWORD* ictx, wchar16* sidout, DWORD* pcch) {
  (void)prod; (void)sid; (void)ctx; (void)i; (void)code; (void)ictx; (void)sidout; (void)pcch;
  return MSI_NO_MORE_ITEMS;
}
static WINAPI unsigned MsiEnumRelatedProductsW(const wchar16* up, DWORD r, DWORD i, wchar16* buf) {
  (void)up; (void)r; (void)i;
  if (buf) buf[0] = 0;
  return MSI_NO_MORE_ITEMS;
}
static WINAPI unsigned MsiEnumClientsW(const wchar16* comp, DWORD i, wchar16* buf) {
  (void)comp; (void)i;
  if (buf) buf[0] = 0;
  return MSI_UNKNOWN_COMPONENT;
}
static WINAPI unsigned MsiEnumComponentQualifiersW(const wchar16* comp, DWORD i, wchar16* q, DWORD* pq, wchar16* app,
                                                   DWORD* papp) {
  (void)comp; (void)i; (void)pq; (void)papp;
  if (q) q[0] = 0;
  if (app) app[0] = 0;
  return MSI_UNKNOWN_COMPONENT;
}
static WINAPI unsigned MsiGetProductInfoW(const wchar16* prod, const wchar16* prop, wchar16* buf, DWORD* pcch) {
  (void)prod; (void)prop; (void)pcch;
  if (buf) buf[0] = 0;
  return MSI_UNKNOWN_PRODUCT;
}
static WINAPI unsigned MsiGetProductInfoExW(const wchar16* prod, const wchar16* sid, DWORD ctx, const wchar16* prop,
                                            wchar16* buf, DWORD* pcch) {
  (void)prod; (void)sid; (void)ctx; (void)prop; (void)pcch;
  if (buf) buf[0] = 0;
  return MSI_UNKNOWN_PRODUCT;
}
static WINAPI int MsiQueryProductStateW(const wchar16* prod) {
  (void)prod;
  return MSI_STATE_UNKNOWN;
}
static WINAPI int MsiQueryProductStateA(const char* prod) {
  (void)prod;
  return MSI_STATE_UNKNOWN;
}
static WINAPI int MsiLocateComponentW(const wchar16* comp, wchar16* path, DWORD* pcch) {
  (void)comp; (void)pcch;
  if (path) path[0] = 0;
  return MSI_STATE_UNKNOWN;
}
static WINAPI int MsiGetComponentPathW(const wchar16* prod, const wchar16* comp, wchar16* path, DWORD* pcch) {
  (void)prod; (void)comp; (void)pcch;
  if (path) path[0] = 0;
  return MSI_STATE_UNKNOWN;
}
/* nivel de interface do processo: devolve o anterior (INSTALLUILEVEL_DEFAULT = 1) */
static int msi_uilevel = 1;
static WINAPI int MsiSetInternalUI(int level, void** hwnd) {
  int old = msi_uilevel;
  (void)hwnd;
  if (level != 0) msi_uilevel = level; /* 0 = INSTALLUILEVEL_NOCHANGE */
  return old;
}
static WINAPI unsigned MsiConfigureProductExW(const wchar16* prod, int level, int state, const wchar16* cmd) {
  (void)prod; (void)level; (void)state; (void)cmd;
  return MSI_UNKNOWN_PRODUCT;
}
static WINAPI unsigned MsiConfigureProductW(const wchar16* prod, int level, int state) {
  (void)prod; (void)level; (void)state;
  return MSI_UNKNOWN_PRODUCT;
}
static WINAPI unsigned MsiProvideQualifiedComponentExW(const wchar16* comp, const wchar16* qual, DWORD mode,
                                                       const wchar16* prod, DWORD u1, DWORD u2, wchar16* path,
                                                       DWORD* pcch) {
  (void)comp; (void)qual; (void)mode; (void)prod; (void)u1; (void)u2; (void)pcch;
  if (path) path[0] = 0;
  return MSI_UNKNOWN_COMPONENT;
}
static WINAPI unsigned MsiProvideQualifiedComponentW(const wchar16* comp, const wchar16* qual, DWORD mode,
                                                     wchar16* path, DWORD* pcch) {
  (void)comp; (void)qual; (void)mode; (void)pcch;
  if (path) path[0] = 0;
  return MSI_UNKNOWN_COMPONENT;
}
static WINAPI unsigned MsiOpenDatabaseW(const wchar16* path, const wchar16* persist, DWORD* h) {
  (void)path; (void)persist;
  if (h) *h = 0;
  return 110u; /* ERROR_OPEN_FAILED */
}
static WINAPI unsigned MsiOpenPackageW(const wchar16* path, DWORD* h) {
  (void)path;
  if (h) *h = 0;
  return 1619u; /* ERROR_INSTALL_PACKAGE_OPEN_FAILED */
}
static WINAPI unsigned MsiInstallProductW(const wchar16* path, const wchar16* cmd) {
  (void)path; (void)cmd;
  return 1619u;
}

/* MsiGetFileVersionW: versao "a.b.c.d" e idiomas ("1033,1046") do recurso
 * de versao do arquivo. O Setup.exe do .NET 4.6.2 (ndp462-web) chama pelo
 * ordinal 195 logo ao abrir; sem ela saia com 0xC0000139. */
static unsigned msi_put(const char* t, wchar16* buf, DWORD* pcch) {
  DWORD n = (DWORD)strlen(t), cap, i;
  unsigned r = 0;
  if (!pcch) return buf ? 87u : 0u;
  cap = *pcch;
  if (buf) {
    if (cap > n) {
      for (i = 0; i <= n; i++) buf[i] = (wchar16)(uint8_t)t[i];
    } else {
      if (cap) {
        for (i = 0; i + 1 < cap; i++) buf[i] = (wchar16)(uint8_t)t[i];
        buf[cap - 1] = 0;
      }
      r = 234u; /* ERROR_MORE_DATA */
    }
  }
  *pcch = n;
  return r;
}
static WINAPI unsigned MsiGetFileVersionW(const wchar16* path, wchar16* ver, DWORD* pcv, wchar16* lang, DWORD* pcl) {
  typedef DWORD(WINAPI * gsz_fn)(const wchar16*, DWORD*);
  typedef BOOL(WINAPI * gvi_fn)(const wchar16*, DWORD, DWORD, void*);
  typedef BOOL(WINAPI * vq_fn)(const void*, const wchar16*, void**, DWORD*);
  typedef DWORD(WINAPI * gfa_fn)(const wchar16*);
  static const wchar16 root[] = {'\\', 0};
  static const wchar16 tr[] = {'\\', 'V', 'a', 'r', 'F', 'i', 'l', 'e', 'I', 'n', 'f', 'o', '\\',
                               'T', 'r', 'a', 'n', 's', 'l', 'a', 't', 'i', 'o', 'n', 0};
  gsz_fn gsz = LOOKF(gsz_fn, "GetFileVersionInfoSizeW");
  gvi_fn gvi = LOOKF(gvi_fn, "GetFileVersionInfoW");
  vq_fn vq = LOOKF(vq_fn, "VerQueryValueW");
  gfa_fn gfa = LOOKF(gfa_fn, "GetFileAttributesW");
  DWORD sz, h = 0, n = 0;
  uint8_t* blk;
  void* p = 0;
  char t[128];
  unsigned r = 0, r2;
  if (!path) return 87u;
  if (!gsz || !gvi || !vq) return 1006u;
  /* a versao primeiro: as DLLs embutidas (msi.dll, que o Setup do .NET
   * consulta em system32 para exigir o Windows Installer 3.1) nao existem no
   * disco, mas o GetFileVersionInfo responde por elas */
  sz = gsz(path, &h);
  if (!sz) return gfa && gfa(path) == 0xFFFFFFFFu ? 2u /* ERROR_FILE_NOT_FOUND */ : 1006u /* sem versao */;
  blk = (uint8_t*)k_malloc(sz + 16);
  if (!blk) return 8u;
  memset(blk, 0, sz + 16);
  if (!gvi(path, 0, sz, blk)) {
    k_free(blk);
    return 1006u;
  }
  if (pcv) {
    if (vq(blk, root, &p, &n) && p && n >= 52) {
      const DWORD* ff = (const DWORD*)p; /* VS_FIXEDFILEINFO: MS em [2], LS em [3] */
      snprintf(t, sizeof(t), "%u.%u.%u.%u", (unsigned)(ff[2] >> 16), (unsigned)(ff[2] & 0xFFFF),
               (unsigned)(ff[3] >> 16), (unsigned)(ff[3] & 0xFFFF));
    } else {
      t[0] = 0;
    }
    r = msi_put(t, ver, pcv);
  }
  if (pcl) {
    int o = 0;
    p = 0;
    n = 0;
    t[0] = 0;
    if (vq(blk, tr, &p, &n) && p) {
      const uint16_t* w = (const uint16_t*)p;
      DWORD i;
      for (i = 0; i + 4 <= n && o < (int)sizeof(t) - 8; i += 4)
        o += snprintf(t + o, sizeof(t) - (size_t)o, "%s%u", o ? "," : "", (unsigned)w[i / 2]);
    }
    r2 = msi_put(t, lang, pcl);
    if (!r) r = r2;
  }
  k_free(blk);
  return r;
}
/* Interface externa do Windows Installer. Nada instala por aqui, entao os
 * handlers so ficam guardados. O Setup do .NET 4.6.2 procura o
 * MsiSetExternalUIRecord para saber se ha o Windows Installer 3.1; sem ele
 * parava com "Windows Installer version is less than 3.1" (StopBlock 5100). */
static void* msi_ui_handler;
static void* msi_ui_record;
static WINAPI void* MsiSetExternalUIW(void* h, DWORD filter, void* ctx) {
  void* old = msi_ui_handler;
  (void)filter;
  (void)ctx;
  msi_ui_handler = h;
  return old;
}
static WINAPI unsigned MsiSetExternalUIRecord(void* h, DWORD filter, void* ctx, void** prev) {
  (void)filter;
  (void)ctx;
  if (prev) *prev = msi_ui_record;
  msi_ui_record = h;
  return 0;
}
static WINAPI unsigned MsiGetFileVersionA(const char* path, char* ver, DWORD* pcv, char* lang, DWORD* pcl) {
  wchar16 wp[520], wv[64], wl[64];
  DWORD cv = pcv ? 64 : 0, cl = pcl ? 64 : 0, i;
  unsigned r;
  if (!path) return 87u;
  for (i = 0; path[i] && i < 519; i++) wp[i] = (wchar16)(uint8_t)path[i];
  wp[i] = 0;
  r = MsiGetFileVersionW(wp, pcv ? wv : 0, pcv ? &cv : 0, pcl ? wl : 0, pcl ? &cl : 0);
  if (r && r != 234u) return r;
  r = 0;
  if (pcv) {
    if (ver && *pcv > cv) {
      for (i = 0; i <= cv; i++) ver[i] = (char)wv[i];
    } else if (ver) {
      r = 234u;
    }
    *pcv = cv;
  }
  if (pcl) {
    if (lang && *pcl > cl) {
      for (i = 0; i <= cl; i++) lang[i] = (char)wl[i];
    } else if (lang) {
      r = 234u;
    }
    *pcl = cl;
  }
  return r;
}

/* ---------- Acesso remoto (rasapi32.dll) ----------
 * O SODOS nao tem conexoes discadas/VPN do RAS: nenhuma conexao, nenhuma
 * entrada na agenda. O System.dll do .NET Framework pergunta ao montar o
 * proxy padrao (AutoDetector: RasEnumConnections, RasConnectionNotification);
 * sem a DLL, todo HttpWebRequest falhava com "Error creating the Web Proxy
 * specified in the 'system.net/defaultProxy'" (ZLauncher, 18/12/2026). */
static WINAPI DWORD RasEnumConnectionsW(void* conns, DWORD* cb, DWORD* count) {
  (void)conns;
  if (!cb || !count) return 87; /* ERROR_INVALID_PARAMETER */
  *count = 0;
  return 0;
}
static WINAPI DWORD RasEnumConnectionsA(void* conns, DWORD* cb, DWORD* count) {
  return RasEnumConnectionsW(conns, cb, count);
}
static WINAPI DWORD RasEnumEntriesW(const void* rsv, const void* book, void* ent, DWORD* cb, DWORD* count) {
  (void)rsv; (void)book; (void)ent;
  if (!cb || !count) return 87;
  *count = 0;
  return 0;
}
static WINAPI DWORD RasEnumEntriesA(const void* rsv, const void* book, void* ent, DWORD* cb, DWORD* count) {
  return RasEnumEntriesW(rsv, book, ent, cb, count);
}
/* aceita e nunca sinaliza: nao ha conexao que caia ou suba */
static WINAPI DWORD RasConnectionNotificationW(HANDLE conn, HANDLE ev, DWORD flags) {
  (void)conn; (void)ev; (void)flags;
  return 0;
}
static WINAPI DWORD RasConnectionNotificationA(HANDLE conn, HANDLE ev, DWORD flags) {
  return RasConnectionNotificationW(conn, ev, flags);
}
static WINAPI DWORD RasGetConnectStatusW(HANDLE conn, void* st) {
  (void)conn; (void)st;
  return 6; /* ERROR_INVALID_HANDLE: nenhuma conexao existe */
}
static WINAPI DWORD RasGetConnectStatusA(HANDLE conn, void* st) {
  return RasGetConnectStatusW(conn, st);
}
static WINAPI DWORD RasGetEntryPropertiesW(const void* book, const void* name, void* ent, DWORD* cb, void* dev,
                                           DWORD* devcb) {
  (void)book; (void)name; (void)ent; (void)cb; (void)dev; (void)devcb;
  return 623; /* ERROR_CANNOT_FIND_PHONEBOOK_ENTRY */
}
static WINAPI DWORD RasGetEntryPropertiesA(const void* book, const void* name, void* ent, DWORD* cb, void* dev,
                                           DWORD* devcb) {
  return RasGetEntryPropertiesW(book, name, ent, cb, dev, devcb);
}
static WINAPI DWORD RasHangUpW(HANDLE conn) {
  (void)conn;
  return 6;
}
static WINAPI DWORD RasHangUpA(HANDLE conn) {
  return RasHangUpW(conn);
}

/* ---------- Windows Overlay Filter (wofutil.dll) ----------
 * Compressao transparente de arquivos (CompactOS). O SODOS nao tem: nunca
 * comprime, nenhum arquivo e "externo", e pedir a compressao e aceito sem
 * efeito (o arquivo fica como esta). O servico do Office (repoman.dll,
 * OfficeClickToRun.exe) carrega a DLL antes de gravar os binarios e, sem ela,
 * a instalacao parava com o erro 4024 "problem streaming" (14/12/2026). */
static WINAPI BOOL WofShouldCompressBinaries(const wchar16* vol, DWORD* alg) {
  (void)vol;
  if (alg) *alg = 0;
  return 0;
}
static WINAPI long WofIsExternalFile(const wchar16* path, BOOL* ext, DWORD* prov, void* info, DWORD* len) {
  (void)path; (void)info;
  if (ext) *ext = 0;
  if (prov) *prov = 0;
  if (len) *len = 0;
  return 0;
}
static WINAPI long WofSetFileDataLocation(HANDLE f, DWORD prov, void* info, DWORD len) {
  (void)f; (void)prov; (void)info; (void)len;
  return 0;
}
static WINAPI long WofGetDriverVersion(HANDLE h, DWORD prov, DWORD* ver) {
  (void)h; (void)prov;
  if (ver) *ver = 0;
  return (long)0x80070032; /* HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED): sem driver */
}

/* ---------- Windows Web Services (webservices.dll, WWSAPI) ----------
 * Leitor/escritor de XML e SOAP. Ainda nao existe aqui: cada funcao falha
 * com E_NOTIMPL (e zera a saida), com o tamanho certo de argumentos. Antes
 * o stub da carga atrasada devolvia 0 (S_OK) com ret 0, e o OfficeSetup.exe
 * chamava um WS_ERROR nulo. */
#define WS_NOTIMPL ((long)0x80004001)
static void ws_note(const char* fn) {
  static volatile int said;
  if (!__sync_lock_test_and_set(&said, 1)) wlog("webservices: sem implementacao (E_NOTIMPL): ", fn);
}
static WINAPI long WsCreateError(const void* props, DWORD n, void** err) {
  (void)props; (void)n;
  if (err) *err = 0;
  ws_note("WsCreateError");
  return WS_NOTIMPL;
}
static WINAPI long WsCreateHeap(size_t max, size_t trim, const void* props, DWORD n, void** heap, void* err) {
  (void)max; (void)trim; (void)props; (void)n; (void)err;
  if (heap) *heap = 0;
  ws_note("WsCreateHeap");
  return WS_NOTIMPL;
}
static WINAPI long WsCreateReader(const void* props, DWORD n, void** reader, void* err) {
  (void)props; (void)n; (void)err;
  if (reader) *reader = 0;
  ws_note("WsCreateReader");
  return WS_NOTIMPL;
}
static WINAPI long WsCreateWriter(const void* props, DWORD n, void** writer, void* err) {
  (void)props; (void)n; (void)err;
  if (writer) *writer = 0;
  ws_note("WsCreateWriter");
  return WS_NOTIMPL;
}
static WINAPI void WsFreeError(void* e) { (void)e; }
static WINAPI void WsFreeHeap(void* h) { (void)h; }
static WINAPI void WsFreeReader(void* r) { (void)r; }
static WINAPI void WsFreeWriter(void* w) { (void)w; }
static WINAPI long WsGetErrorProperty(void* e, DWORD id, void* buf, DWORD size) {
  (void)e; (void)id;
  if (buf && size) memset(buf, 0, size);
  return WS_NOTIMPL;
}
static WINAPI long WsGetErrorString(void* e, DWORD idx, void* str) {
  (void)e; (void)idx;
  if (str) memset(str, 0, sizeof(DWORD) + sizeof(void*)); /* WS_STRING */
  return WS_NOTIMPL;
}
static WINAPI long WsSetInput(void* r, const void* enc, const void* in, const void* props, DWORD n, void* err) {
  (void)r; (void)enc; (void)in; (void)props; (void)n; (void)err;
  return WS_NOTIMPL;
}
static WINAPI long WsFillReader(void* r, DWORD min, const void* async, void* err) {
  (void)r; (void)min; (void)async; (void)err;
  return WS_NOTIMPL;
}
static WINAPI long WsReadToStartElement(void* r, const void* local, const void* ns, BOOL* found, void* err) {
  (void)r; (void)local; (void)ns; (void)err;
  if (found) *found = 0;
  return WS_NOTIMPL;
}
static WINAPI long WsReadStartElement(void* r, void* err) {
  (void)r; (void)err;
  return WS_NOTIMPL;
}
static WINAPI long WsReadType(void* r, int mapping, int type, const void* desc, int option, void* heap, void* value,
                              DWORD size, void* err) {
  (void)r; (void)mapping; (void)type; (void)desc; (void)option; (void)heap; (void)err;
  if (value && size) memset(value, 0, size);
  return WS_NOTIMPL;
}

/* ---------- oleacc: CLSID_AccPropServices (IAccPropServices) ----------
 * Anotacoes de acessibilidade (nome, papel... de um HWND ou HMENU para os
 * leitores de tela). O SODOS nao tem leitor de tela: tudo e aceito e
 * descartado. O OfficeSetup.exe cria o servico para o splash e aborta com
 * "Failed to initialize accessibility property service" se a classe nao
 * existe. GUID e VARIANT vao por valor: com as structs do tamanho certo o
 * gcc faz o stdcall (i386, quem e chamado tira os bytes) e o ms_abi (x64,
 * por referencia acima de 8 bytes) como o Windows. */
struct acc_guid {
  uint8_t b[16];
};
struct acc_variant {
  uint8_t b[sizeof(void*) == 8 ? 24 : 16];
};
static const uint8_t iid_accprop[16] = {0x76, 0xE7, 0x26, 0x6E, 0xF0, 0x04, 0x5D, 0x49,
                                        0x80, 0xE4, 0x33, 0x30, 0x35, 0x2E, 0x31, 0x69};
static const uint8_t clsid_accprop[16] = {0x0B, 0x35, 0xF8, 0xB5, 0x48, 0x05, 0xB1, 0x48,
                                          0xA6, 0xEE, 0x88, 0xBD, 0x00, 0xB4, 0xA5, 0xE7};
static const uint8_t iid_unknown_acc[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};
struct accprop {
  const void* vt;
};
static WINAPI long ap_qi(struct accprop* o, const uint8_t* iid, void** out) {
  if (!out) return (long)0x80004003;
  if (iid && (!memcmp(iid, iid_accprop, 16) || !memcmp(iid, iid_unknown_acc, 16))) {
    *out = o;
    return 0;
  }
  *out = 0;
  return (long)0x80004002; /* E_NOINTERFACE */
}
static WINAPI unsigned long ap_addref(struct accprop* o) {
  (void)o;
  return 2;
}
static WINAPI unsigned long ap_release(struct accprop* o) {
  (void)o;
  return 1;
}
static WINAPI long ap_setpropvalue(struct accprop* o, const uint8_t* id, DWORD idlen, struct acc_guid prop,
                                   struct acc_variant v) {
  (void)o; (void)id; (void)idlen; (void)prop; (void)v;
  return 0;
}
static WINAPI long ap_setpropserver(struct accprop* o, const uint8_t* id, DWORD idlen, const void* props, int n,
                                    void* server, int scope) {
  (void)o; (void)id; (void)idlen; (void)props; (void)n; (void)server; (void)scope;
  return 0;
}
static WINAPI long ap_clearprops(struct accprop* o, const uint8_t* id, DWORD idlen, const void* props, int n) {
  (void)o; (void)id; (void)idlen; (void)props; (void)n;
  return 0;
}
static WINAPI long ap_sethwndprop(struct accprop* o, HANDLE hwnd, DWORD obj, DWORD child, struct acc_guid prop,
                                  struct acc_variant v) {
  (void)o; (void)hwnd; (void)obj; (void)child; (void)prop; (void)v;
  return 0;
}
static WINAPI long ap_sethwndpropstr(struct accprop* o, HANDLE hwnd, DWORD obj, DWORD child, struct acc_guid prop,
                                     const wchar16* s) {
  (void)o; (void)hwnd; (void)obj; (void)child; (void)prop; (void)s;
  return 0;
}
static WINAPI long ap_sethwndpropserver(struct accprop* o, HANDLE hwnd, DWORD obj, DWORD child, const void* props,
                                        int n, void* server, int scope) {
  (void)o; (void)hwnd; (void)obj; (void)child; (void)props; (void)n; (void)server; (void)scope;
  return 0;
}
static WINAPI long ap_clearhwndprops(struct accprop* o, HANDLE hwnd, DWORD obj, DWORD child, const void* props,
                                     int n) {
  (void)o; (void)hwnd; (void)obj; (void)child; (void)props; (void)n;
  return 0;
}
/* identidade de um HWND: 12 bytes (hwnd, objeto, filho), como o Windows */
static WINAPI long ap_composehwnd(struct accprop* o, HANDLE hwnd, DWORD obj, DWORD child, uint8_t** id,
                                  DWORD* len) {
  typedef void*(WINAPI * alloc_fn)(size_t);
  alloc_fn ta = (alloc_fn)builtin_lookup("CoTaskMemAlloc");
  uint8_t* b = ta ? (uint8_t*)ta(12) : 0;
  DWORD h = (DWORD)(uintptr_t)hwnd;
  (void)o;
  if (id) *id = 0;
  if (len) *len = 0;
  if (!b || !id || !len) return (long)0x8007000E;
  memcpy(b, &h, 4);
  memcpy(b + 4, &obj, 4);
  memcpy(b + 8, &child, 4);
  *id = b;
  *len = 12;
  return 0;
}
static WINAPI long ap_decomposehwnd(struct accprop* o, const uint8_t* id, DWORD len, HANDLE* hwnd, DWORD* obj,
                                    DWORD* child) {
  DWORD h = 0;
  (void)o;
  if (!id || len < 12) return (long)0x80070057;
  memcpy(&h, id, 4);
  if (hwnd) *hwnd = (HANDLE)(uintptr_t)h;
  if (obj) memcpy(obj, id + 4, 4);
  if (child) memcpy(child, id + 8, 4);
  return 0;
}
static WINAPI long ap_sethmenuprop(struct accprop* o, HANDLE m, DWORD child, struct acc_guid prop,
                                   struct acc_variant v) {
  (void)o; (void)m; (void)child; (void)prop; (void)v;
  return 0;
}
static WINAPI long ap_sethmenupropstr(struct accprop* o, HANDLE m, DWORD child, struct acc_guid prop,
                                      const wchar16* s) {
  (void)o; (void)m; (void)child; (void)prop; (void)s;
  return 0;
}
static WINAPI long ap_sethmenupropserver(struct accprop* o, HANDLE m, DWORD child, const void* props, int n,
                                         void* server, int scope) {
  (void)o; (void)m; (void)child; (void)props; (void)n; (void)server; (void)scope;
  return 0;
}
static WINAPI long ap_clearhmenuprops(struct accprop* o, HANDLE m, DWORD child, const void* props, int n) {
  (void)o; (void)m; (void)child; (void)props; (void)n;
  return 0;
}
static WINAPI long ap_composehmenu(struct accprop* o, HANDLE m, DWORD child, uint8_t** id, DWORD* len) {
  return ap_composehwnd(o, m, 0, child, id, len);
}
static WINAPI long ap_decomposehmenu(struct accprop* o, const uint8_t* id, DWORD len, HANDLE* m, DWORD* child) {
  return ap_decomposehwnd(o, id, len, m, 0, child);
}
static const void* const accprop_vt[] = {
    (void*)ap_qi,          (void*)ap_addref,          (void*)ap_release,          (void*)ap_setpropvalue,
    (void*)ap_setpropserver, (void*)ap_clearprops,    (void*)ap_sethwndprop,      (void*)ap_sethwndpropstr,
    (void*)ap_sethwndpropserver, (void*)ap_clearhwndprops, (void*)ap_composehwnd, (void*)ap_decomposehwnd,
    (void*)ap_sethmenuprop, (void*)ap_sethmenupropstr, (void*)ap_sethmenupropserver, (void*)ap_clearhmenuprops,
    (void*)ap_composehmenu, (void*)ap_decomposehmenu};
static struct accprop accprop_obj = {accprop_vt}; /* sem estado: um so para todos */
/* sys.c, CoCreateInstance: 1 se a classe e esta */
int wacc_cocreate(const void* clsid, const void* iid, void** out) {
  if (memcmp(clsid, clsid_accprop, 16)) return 0;
  return ap_qi(&accprop_obj, iid ? (const uint8_t*)iid : iid_unknown_acc, out) == 0;
}

/* ---------- kernel32 que o OfficeClickToRun.exe importa na partida ---------- */
static WINAPI BOOL CopyFileExW(const wchar16* from, const wchar16* to, void* progress, void* data, BOOL* cancel,
                               DWORD fl) {
  BOOL(WINAPI * copy)(const wchar16*, const wchar16*, BOOL) =
      (BOOL(WINAPI*)(const wchar16*, const wchar16*, BOOL))builtin_lookup("CopyFileW");
  (void)progress; (void)data; (void)cancel;
  return copy ? copy(from, to, (fl & 1) != 0) : 0; /* COPY_FILE_FAIL_IF_EXISTS */
}
/* HRESULT; COPYFILE2_EXTENDED_PARAMETERS: dwSize, dwCopyFlags... */
static WINAPI long CopyFile2(const wchar16* from, const wchar16* to, const DWORD* params) {
  if (CopyFileExW(from, to, 0, 0, 0, params && params[0] >= 8 ? params[1] : 0)) return 0;
  return (long)(int)(0x80070000u | (wget_lasterr() & 0xFFFF));
}
BOOL wfile_link_copy(const wchar16* link, const wchar16* target, int sym, DWORD fl); /* file.c */
static WINAPI uint8_t CreateSymbolicLinkW(const wchar16* link, const wchar16* target, DWORD fl) {
  /* arquivo: vira copia (file.c); pasta: ERROR_PRIVILEGE_NOT_HELD, como no
   * Windows sem o privilegio */
  if (wfile_link_copy(link, target, 1, fl)) return 1;
  if (wget_lasterr() == ERROR_NOT_SUPPORTED) wset_lasterr(1314);
  return 0;
}
static WINAPI int GetSystemDefaultLocaleName(wchar16* buf, int n) {
  int(WINAPI * user)(wchar16*, int) = (int(WINAPI*)(wchar16*, int))builtin_lookup("GetUserDefaultLocaleName");
  return user ? user(buf, n) : 0;
}
static WINAPI BOOL K32EnumProcessModulesEx(HANDLE h, HANDLE* mods, DWORD cb, DWORD* need, DWORD filter) {
  BOOL(WINAPI * f)(HANDLE, HANDLE*, DWORD, DWORD*) =
      (BOOL(WINAPI*)(HANDLE, HANDLE*, DWORD, DWORD*))builtin_lookup("K32EnumProcessModules");
  (void)filter;
  return f ? f(h, mods, cb, need) : 0;
}
static WINAPI BOOL K32EnumProcesses(DWORD* ids, DWORD n, DWORD* need) {
  BOOL(WINAPI * f)(DWORD*, DWORD, DWORD*) = (BOOL(WINAPI*)(DWORD*, DWORD, DWORD*))builtin_lookup("EnumProcesses");
  return f ? f(ids, n, need) : 0;
}
static WINAPI HANDLE OpenSemaphoreA(DWORD acc, BOOL inh, const char* name) {
  HANDLE(WINAPI * f)(DWORD, BOOL, const wchar16*) =
      (HANDLE(WINAPI*)(DWORD, BOOL, const wchar16*))builtin_lookup("OpenSemaphoreW");
  wchar16* w = wdup8to16(name);
  HANDLE h = f && w ? f(acc, inh, w) : 0;
  if (w) k_free(w);
  return h;
}
/* relatorio de erros do Windows: sem servico, nada a guardar (S_OK) */
static WINAPI long WerRegisterMemoryBlock(void* p, DWORD n) { (void)p; (void)n; return 0; }
static WINAPI long WerUnregisterMemoryBlock(void* p) { (void)p; return 0; }
static WINAPI long WerRegisterFile(const wchar16* f, int type, DWORD fl) { (void)f; (void)type; (void)fl; return 0; }
static WINAPI long WerUnregisterFile(const wchar16* f) { (void)f; return 0; }
static WINAPI long WerUnregisterRuntimeExceptionModule(const wchar16* dll, void* ctx) { (void)dll; (void)ctx; return 0; }
static WINAPI BOOL GetThreadIOPendingFlag(HANDLE h, BOOL* pending) {
  (void)h;
  if (pending) *pending = 0;
  return 1;
}
static WINAPI BOOL IsSystemResumeAutomatic(void) { return 0; }
static WINAPI BOOL GetVolumePathNamesForVolumeNameW(const wchar16* vol, wchar16* out, DWORD n, DWORD* need) {
  static const wchar16 d[] = {'D', ':', '\\', 0, 0};
  (void)vol;
  if (need) *need = 5;
  if (!out || n < 5) {
    wset_lasterr(234); /* ERROR_MORE_DATA */
    return 0;
  }
  memcpy(out, d, sizeof(d));
  return 1;
}
static WINAPI BOOL GetVolumeInformationByHandleW(HANDLE h, wchar16* name, DWORD nn, DWORD* serial, DWORD* maxc,
                                                 DWORD* flags, wchar16* fs, DWORD fn) {
  static const wchar16 d[] = {'D', ':', '\\', 0};
  BOOL(WINAPI * f)(const wchar16*, wchar16*, DWORD, DWORD*, DWORD*, DWORD*, wchar16*, DWORD) =
      (BOOL(WINAPI*)(const wchar16*, wchar16*, DWORD, DWORD*, DWORD*, DWORD*, wchar16*, DWORD))builtin_lookup(
          "GetVolumeInformationW");
  (void)h;
  return f ? f(d, name, nn, serial, maxc, flags, fs, fn) : 0;
}
static WINAPI long NtSetInformationKey(HANDLE k, int cls, void* buf, DWORD n) {
  (void)k; (void)cls; (void)buf; (void)n;
  return 0;
}
#ifndef __i386__
/* manifestos: sem SxS, mas a criacao tem de dar certo, senao as
 * IsolationAware* do programa desistem (o C2RUI.dll do Office nao registrava
 * a classe da janela). Um handle que nao e nada. O i386 tem as suas no exc32.c. */
static WINAPI HANDLE CreateActCtxW(const void* ac) {
  (void)ac;
  return (HANDLE)(uintptr_t)0x5AC0;
}
static WINAPI BOOL ActivateActCtx(HANDLE h, uintptr_t* cookie) {
  (void)h;
  if (cookie) *cookie = 0;
  return 1;
}
static WINAPI BOOL DeactivateActCtx(DWORD fl, uintptr_t cookie) {
  (void)fl; (void)cookie;
  return 1;
}
#endif
/* Timer queue: uma thread por timer, parada num evento (o "acorde") */
struct tqtimer {
  HANDLE ev, thread;
  void(WINAPI* cb)(void*, uint8_t);
  void* arg;
  DWORD due, period;
  DWORD tid;
  volatile int closing;
};
static DWORD tq_wait(HANDLE h, DWORD ms) {
  DWORD(WINAPI * f)(HANDLE, DWORD) = (DWORD(WINAPI*)(HANDLE, DWORD))builtin_lookup("WaitForSingleObject");
  return f ? f(h, ms) : 0xFFFFFFFFu;
}
static void tq_close(HANDLE h) {
  BOOL(WINAPI * f)(HANDLE) = (BOOL(WINAPI*)(HANDLE))builtin_lookup("CloseHandle");
  if (f && h) f(h);
}
static void tq_wake(struct tqtimer* t) {
  BOOL(WINAPI * f)(HANDLE) = (BOOL(WINAPI*)(HANDLE))builtin_lookup("SetEvent");
  if (f) f(t->ev);
}
static WINAPI DWORD tq_thread(void* arg) {
  struct tqtimer* t = (struct tqtimer*)arg;
  DWORD ms = t->due;
  while (!t->closing) {
    if (tq_wait(t->ev, ms) == 0) { /* mudaram os tempos ou fecharam */
      ms = t->due;
      continue;
    }
    if (t->closing) break;
    ms = t->period ? t->period : 0xFFFFFFFFu;
    t->cb(t->arg, 1);
  }
  tq_close(t->ev);
  k_free(t);
  return 0;
}
static WINAPI HANDLE CreateTimerQueue(void) { return (HANDLE)(uintptr_t)0x7154; }
static WINAPI BOOL DeleteTimerQueueEx(HANDLE q, HANDLE done) { (void)q; (void)done; return 1; }
static WINAPI BOOL CreateTimerQueueTimer(HANDLE* out, HANDLE q, void* cb, void* arg, DWORD due, DWORD period, DWORD fl) {
  HANDLE(WINAPI * mkev)(void*, BOOL, BOOL, const wchar16*) =
      (HANDLE(WINAPI*)(void*, BOOL, BOOL, const wchar16*))builtin_lookup("CreateEventW");
  HANDLE(WINAPI * mkth)(void*, size_t, void*, void*, DWORD, DWORD*) =
      (HANDLE(WINAPI*)(void*, size_t, void*, void*, DWORD, DWORD*))builtin_lookup("CreateThread");
  struct tqtimer* t;
  (void)q;
  if (!out || !cb || !mkev || !mkth) return 0;
  *out = 0;
  t = (struct tqtimer*)wzalloc(sizeof(*t));
  if (!t) return 0;
  t->cb = (void(WINAPI*)(void*, uint8_t))cb;
  t->arg = arg;
  t->due = due;
  t->period = (fl & 8) ? 0 : period; /* WT_EXECUTEONLYONCE */
  t->ev = mkev(0, 0, 0, 0);
  *out = (HANDLE)t; /* antes da thread: o callback pode apagar o proprio timer */
  t->thread = t->ev ? mkth(0, 0, (void*)tq_thread, t, 0, &t->tid) : 0;
  if (!t->thread) {
    tq_close(t->ev);
    k_free(t);
    *out = 0;
    return 0;
  }
  return 1;
}
static WINAPI BOOL ChangeTimerQueueTimer(HANDLE q, HANDLE h, DWORD due, DWORD period) {
  struct tqtimer* t = (struct tqtimer*)h;
  (void)q;
  if (!t) return 0;
  t->due = due;
  t->period = period;
  tq_wake(t);
  return 1;
}
/* done: -1 = espera o callback que estiver rodando; evento = avisa */
static WINAPI BOOL DeleteTimerQueueTimer(HANDLE q, HANDLE h, HANDLE done) {
  struct tqtimer* t = (struct tqtimer*)h;
  BOOL(WINAPI * set)(HANDLE) = (BOOL(WINAPI*)(HANDLE))builtin_lookup("SetEvent");
  DWORD(WINAPI * tid)(void) = (DWORD(WINAPI*)(void))builtin_lookup("GetCurrentThreadId");
  HANDLE th, ev;
  int self;
  (void)q;
  if (!t) return 0;
  th = t->thread;
  ev = t->ev;
  self = tid && tid() == t->tid;
  t->closing = 1; /* a thread solta o t: nao mexer mais nele */
  if (set && !self) set(ev);
  if (done == INVALID_HANDLE_VALUE) {
    if (!self) tq_wait(th, 0xFFFFFFFFu);
  } else if (done && set) set(done);
  tq_close(th);
  return 1;
}

#define S(n) {#n, (void*)n}
const struct wine_sym fill_syms[] = {
    S(CopyFileExW), S(CopyFile2), S(CreateSymbolicLinkW), S(GetSystemDefaultLocaleName), S(K32EnumProcessModulesEx),
    {"EnumProcessModulesEx", (void*)K32EnumProcessModulesEx}, S(K32EnumProcesses), S(OpenSemaphoreA),
    S(WerRegisterMemoryBlock), S(WerUnregisterMemoryBlock), S(WerRegisterFile), S(WerUnregisterFile),
    S(WerUnregisterRuntimeExceptionModule), S(GetThreadIOPendingFlag), S(IsSystemResumeAutomatic),
    S(GetVolumePathNamesForVolumeNameW), S(GetVolumeInformationByHandleW), S(NtSetInformationKey),
    {"ZwSetInformationKey", (void*)NtSetInformationKey}, S(CreateTimerQueue), S(DeleteTimerQueueEx),
    S(CreateTimerQueueTimer), S(ChangeTimerQueueTimer), S(DeleteTimerQueueTimer),
#ifndef __i386__
    S(CreateActCtxW), S(ActivateActCtx), S(DeactivateActCtx),
#endif
    S(WofShouldCompressBinaries), S(WofIsExternalFile), S(WofSetFileDataLocation), S(WofGetDriverVersion),
    S(RasEnumConnectionsW), S(RasEnumConnectionsA), S(RasEnumEntriesW), S(RasEnumEntriesA),
    S(RasConnectionNotificationW), S(RasConnectionNotificationA), S(RasGetConnectStatusW), S(RasGetConnectStatusA),
    S(RasGetEntryPropertiesW), S(RasGetEntryPropertiesA), S(RasHangUpW), S(RasHangUpA),
    S(WsCreateError), S(WsCreateHeap), S(WsCreateReader), S(WsCreateWriter), S(WsFreeError), S(WsFreeHeap),
    S(WsFreeReader), S(WsFreeWriter), S(WsGetErrorProperty), S(WsGetErrorString), S(WsSetInput), S(WsFillReader),
    S(WsReadToStartElement), S(WsReadStartElement), S(WsReadType),
    S(GetErrorInfo), S(SetErrorInfo), S(CreateErrorInfo),
    S(MsiCloseHandle), S(MsiCloseAllHandles), S(MsiEnumProductsW), S(MsiEnumProductsA), S(MsiEnumProductsExW),
    S(MsiEnumRelatedProductsW), S(MsiEnumClientsW), S(MsiEnumComponentQualifiersW), S(MsiGetProductInfoW),
    S(MsiGetProductInfoExW), S(MsiQueryProductStateW), S(MsiQueryProductStateA), S(MsiLocateComponentW),
    S(MsiGetComponentPathW), S(MsiSetInternalUI), S(MsiConfigureProductExW), S(MsiConfigureProductW),
    S(MsiProvideQualifiedComponentExW), S(MsiProvideQualifiedComponentW), S(MsiOpenDatabaseW), S(MsiOpenPackageW),
    S(MsiInstallProductW), S(MsiGetFileVersionW), S(MsiGetFileVersionA), S(MsiSetExternalUIW),
    {"MsiSetExternalUIA", (void*)MsiSetExternalUIW}, S(MsiSetExternalUIRecord),
    S(NtCreateFile), {"ZwCreateFile", (void*)NtCreateFile}, S(NtReadFile), {"ZwReadFile", (void*)NtReadFile},
    S(NtWriteFile), {"ZwWriteFile", (void*)NtWriteFile},
    S(NtOpenFile), {"ZwOpenFile", (void*)NtOpenFile}, S(NtQueryAttributesFile), S(NtClose), {"ZwClose", (void*)NtClose},
    S(NtQuerySecurityObject), S(NtSetSecurityObject), S(NtOpenDirectoryObject), S(NtFsControlFile),
    S(NtCreateNamedPipeFile), S(IsApiSetImplemented), S(QueryUnbiasedInterruptTime), S(IsProcessInJob),
    S(GetApplicationUserModelId), S(UnregisterApplicationRestart), S(OpenFileById), S(StartServiceW), S(DwmFlush), S(DwmIsCompositionEnabled),
    S(GetExtendedTcpTable), S(WNetOpenEnumW), S(WNetEnumResourceW), S(WNetCloseEnum), S(NCryptOpenStorageProvider),
    S(NCryptOpenKey), S(NCryptCreatePersistedKey), S(NCryptFinalizeKey), S(NCryptExportKey), S(NCryptSignHash),
    S(NCryptFreeObject), S(GetPwrCapabilities), S(PowerGetActiveScheme), S(PowerReadACValueIndex),
    S(PowerReadDCValueIndex), S(PropVariantToBSTR), S(PropVariantToUInt32), S(AvSetMmThreadCharacteristicsW), S(AvSetMmThreadCharacteristicsA),
    S(AvRevertMmThreadCharacteristics), S(AvSetMmThreadPriority), S(VariantToBoolean), S(VariantToPropVariant),
    S(SHGetKnownFolderItem), S(AssocCreate), S(CLSIDFromProgID), S(CoIncrementMTAUsage), S(GetGUIThreadInfo),
    S(VkKeyScanExW), S(EvtQuery), S(EvtNext), S(EvtRender), S(EvtClose),
    S(WTHelperGetProvSignerFromChain), S(WTHelperGetProvCertFromChain),
    S(InterlockedPushEntrySList), S(InterlockedPopEntrySList), S(InterlockedFlushSList), S(QueryDepthSList),
    S(InterlockedPushListSListEx), {"RtlInterlockedPushEntrySList", (void*)InterlockedPushEntrySList},
    {"RtlInterlockedPopEntrySList", (void*)InterlockedPopEntrySList},
    {"RtlInterlockedFlushSList", (void*)InterlockedFlushSList}, {"RtlQueryDepthSList", (void*)QueryDepthSList},
    S(WSALookupServiceBeginW), S(WSALookupServiceNextW), S(WSALookupServiceEnd), S(WSANSPIoctl),
    S(ReadDirectoryChangesW), S(CancelSynchronousIo), S(LockFile), S(UnlockFile), S(SetFileInformationByHandle),
    S(GetVolumePathNameW), S(ReplaceFileW),
    S(NotifyAddrChange), S(CancelIPChangeNotify), S(NotifyIpInterfaceChange), S(CancelMibChangeNotify2),
    S(ConvertInterfaceIndexToLuid), S(ConvertInterfaceLuidToNameW), S(GetBestRoute2), S(GetInterfaceInfo),
    S(if_indextoname), S(if_nametoindex),
    S(GetDoubleClickTime), S(GetMessagePos), S(GetMessageTime), S(GetMessageExtraInfo), S(GetKeyboardLayout),
    S(GetKeyboardLayoutList), S(GetKeyboardLayoutNameW), S(GetKeyboardState), S(SetKeyboardState),
    S(GetLastInputInfo), S(TrackMouseEvent), S(RegisterRawInputDevices), S(GetRawInputDeviceList),
    S(GetRawInputData), S(GetRawInputDeviceInfoW), S(DefRawInputProc), S(RegisterPowerSettingNotification),
    S(UnregisterPowerSettingNotification), S(RegisterDeviceNotificationW), S(UnregisterDeviceNotification),
    S(NotifyWinEvent), S(AddClipboardFormatListener), S(RemoveClipboardFormatListener),
    S(AllowSetForegroundWindow), S(GetLayeredWindowAttributes), S(SetWindowRgn), S(GetWindowRgn), S(SetWindowDisplayAffinity),
    S(GetWindowDisplayAffinity), S(IsWindowArranged), S(MapVirtualKeyExW), S(MapVirtualKeyW), S(ToUnicodeEx),
    S(GetPointerType), S(GetPointerDevices), S(GetPointerDevice), S(GetPointerPenInfo),
    S(RegisterPointerDeviceNotifications), S(CopyIcon), S(GetCursorInfo), S(GetGuiResources),
    S(GetDisplayConfigBufferSizes), S(QueryDisplayConfig), S(DisplayConfigGetDeviceInfo), S(EnumDisplayDevicesW),
    S(EnumDisplaySettingsExW), S(EnumDisplaySettingsW), S(EnumDisplaySettingsA), S(ChangeDisplaySettingsA),
    S(ChangeDisplaySettingsW), S(ChangeDisplaySettingsExA), S(ChangeDisplaySettingsExW), S(MonitorFromRect), S(GetMonitorInfoA),
    {"CharUpperA", (void*)CharUpperA_}, S(RegisterHotKey), S(UnregisterHotKey), S(ClipCursor),
    S(CloseTouchInputHandle), S(InvertRect), S(DrawFrameControl), S(PrintWindow),
    S(GetClipboardFormatNameW), S(UnregisterClassA),
    S(GetDpiForMonitor), S(GetScaleFactorForMonitor), S(DwmDefWindowProc), S(DwmExtendFrameIntoClientArea),
    S(DwmGetCompositionTimingInfo), S(QueryUnbiasedInterruptTimePrecise), S(CompareObjectHandles),
    S(CallNtPowerInformation), S(PowerDeterminePlatformRoleEx), S(WTSRegisterSessionNotification),
    S(WTSUnRegisterSessionNotification), S(WTSQueryUserToken), S(WTSQuerySessionInformationW), S(WTSEnumerateSessionsW), S(WTSFreeMemory),
    S(RmStartSession), S(RmJoinSession), S(RmEndSession), S(RmRegisterResources), S(RmGetList), S(RmShutdown), S(RmRestart),
    S(PropVariantClear), S(PropVariantCopy), S(CoRegisterInitializeSpy), S(CoRevokeInitializeSpy),
    S(RoGetAgileReference), S(SetCurrentProcessExplicitAppUserModelID), S(GetCurrentProcessExplicitAppUserModelID),
    S(SHGetPropertyStoreForWindow), S(PathFindFileNameW), S(PathFindExtensionW), S(PathRemoveExtensionW),
    S(PathMatchSpecW), S(IsOS),
    S(PathAppendW), S(PathCombineW), S(PathFileExistsW), S(PathIsDirectoryW), S(PathRemoveFileSpecW),
    S(PathAddBackslashW), S(PathRemoveBackslashW), S(PathStripPathW), S(PathIsRelativeW), S(PathIsRootW),
    S(PathIsUNCW), S(PathGetDriveNumberW), S(PathGetDriveNumberA), S(PathUnquoteSpacesW), S(PathQuoteSpacesW), S(PathRenameExtensionW), S(PathGetArgsW),
    S(PathCanonicalizeW), S(PathAllocCanonicalize), S(PathAllocCombine), S(PathAppendA), S(PathCombineA), S(PathFileExistsA), S(PathIsDirectoryA),
    S(PathRemoveFileSpecA), S(PathAddBackslashA), S(PathRemoveBackslashA), S(PathFindFileNameA),
    S(PathFindExtensionA), S(PathStripPathA), S(PathIsRelativeA), S(PathUnquoteSpacesA),
    S(PathRenameExtensionA), S(PathRemoveExtensionA), S(PathIsURLW), S(PathIsPrefixW), S(PathIsNetworkPathW),
    S(StrStrIA), S(StrCmpNIW), S(StrCmpNW), S(StrToIntW), S(StrChrW), S(StrRChrW), S(StrCmpW), S(StrCmpIW), S(FindNLSStringEx), S(RtlInitializeBitMap), S(RtlSetBits), S(RtlClearBits), S(RtlSetAllBits), S(RtlClearAllBits), S(RtlAreBitsSet), S(RtlAreBitsClear), S(RtlCheckBit), S(RtlFindClearBits), S(RtlFindSetBits), S(RtlFindClearBitsAndSet), S(RtlFindSetBitsAndClear), S(RtlNumberOfSetBits), S(RtlNumberOfClearBits), S(UrlUnescapeW), S(UrlCanonicalizeW), S(PathCreateFromUrlW), S(PathCreateFromUrlAlloc), S(UrlCreateFromPathW), S(UrlIsW), S(UrlCombineW), S(UrlEscapeW), S(UrlGetPartW), S(ExpandEnvironmentStringsA), S(GetPrivateProfileIntA),
    S(RegCreateKeyA), S(GetProcessImageFileNameW), {"K32GetProcessImageFileNameW", (void*)GetProcessImageFileNameW},
    S(K32GetModuleFileNameExW), S(IsBadStringPtrW), S(CoInitializeSecurity), S(GetBinaryTypeA), S(QueryDosDeviceW), S(CreateEnvironmentBlock), S(DestroyEnvironmentBlock),
    S(CreateDXGIFactory), S(CreateDXGIFactory1), S(CreateDXGIFactory2), S(DXGIGetDebugInterface1),
    S(D3D11CreateDevice), S(D3D10CreateDevice1), S(D3D10CreateDevice), S(DCompositionCreateDevice), S(DCompositionCreateDevice2), S(DCompositionCreateDevice3),
    S(DCompositionCreateSurfaceHandle), S(ReadProcessMemory), S(WriteProcessMemory), S(AccessibleObjectFromWindow), S(AccessibleChildren),
    S(CreateStdAccessibleObject), S(LresultFromObject), S(WindowFromAccessibleObject), S(UiaReturnRawElementProvider),
    S(UiaHostProviderFromHwnd), S(UiaDisconnectProvider), S(UiaDisconnectAllProviders), S(UiaRaiseAutomationEvent),
    S(UiaRaiseAutomationPropertyChangedEvent), S(UiaRaiseStructureChangedEvent), S(UiaGetReservedMixedAttributeValue),
    S(UiaGetReservedNotSupportedValue), S(UiaClientsAreListening), S(UiaLookupId), S(UiaRaiseNotificationEvent), S(UiaRaiseTextEditTextChangedEvent), S(InitPropVariantFromCLSID), S(PSCreateMemoryPropertyStore), S(VariantCompare), S(CertAddStoreToCollection), S(CertControlStore),
    S(CertAddEncodedCertificateToStore), S(CertCompareCertificateName), S(CertFindChainInStore),
    S(CertGetCertificateContextProperty), S(CertGetIntendedKeyUsage),
    S(CertVerifyTimeValidity), S(CryptAcquireCertificatePrivateKey), S(CryptVerifyCertificateSignatureEx), S(NtQueryObject), {"ZwQueryObject", (void*)NtQueryObject}, S(DisableThreadLibraryCalls), S(HeapQueryInformation), S(UuidCreate),
    {0, 0}};
