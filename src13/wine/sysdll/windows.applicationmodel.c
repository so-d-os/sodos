/*
 * windows.applicationmodel.dll - Windows.ApplicationModel.Core.CoreApplication
 * (no Windows esta no twinapi.appcore.dll). O WhatsApp le
 * CoreApplication.Properties na partida.
 *
 * ICoreApplication: 6 Id, 7 add_Suspending, 8 remove_Suspending,
 * 9 add_Resuming, 10 remove_Resuming, 11 Properties, 12 GetCurrentView,
 * 13 Run, 14 RunWithActivationFactories. Os eventos so devolvem um token (o
 * SODOS nao suspende apps); Properties e um PropertySet do processo; as
 * views e o Run (modelo UWP) nao existem aqui.
 *
 * DLL WinRT (zig cc -target x86_64-windows-gnu) em D:\WINE\SYSTEM32: o
 * winrt.c acha as classes Windows.ApplicationModel.* por ela; as que ela nao
 * tem voltam CLASS_E_CLASSNOTAVAILABLE e o WINE.DLL segue com o objeto dele.
 */
#include "wrt.h"

DG(G_ICoreApplication, 0x0AACF7A4, 0x5E1D, 0x49DF, 0x80, 0x34, 0xFB, 0x6A, 0x68, 0xBC, 0x5E, 0xD1);
/* interface (privada) que o FrameworkUdk pede na fabrica para registrar o
 * handler de erro nao tratado (FinalUnhandledErrorDetected_RegisterHandler):
 * 11 add_(handler, token), 12 remove_(token); 6..10 nao sabidos */
DG(G_ICoreApplicationAlt, 0x17B0E613, 0x942A, 0x422D, 0x90, 0x4C, 0xF9, 0x0D, 0xC7, 0x1A, 0x7D, 0xAE);

static pset* g_props;
static CRITICAL_SECTION g_cs;

static HRESULT WINAPI ca_id(facet* t, HSTRG* out) {
  LONG(WINAPI * aumid)(UINT32*, WCHAR*);
  WCHAR b[256];
  UINT32 n = 256;
  const WCHAR* id = L"App";
  int i;
  (void)t;
  aumid = (void*)GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetCurrentApplicationUserModelId");
  if (aumid && aumid(&n, b) == 0)
    for (i = 0; b[i]; i++)
      if (b[i] == '!') id = b + i + 1; /* Familia!App */
  return hstr(id, out);
}
static HRESULT WINAPI ca_props(facet* t, void** out) {
  (void)t;
  if (!out) return E_POINTER;
  EnterCriticalSection(&g_cs);
  if (!g_props) g_props = pset_new();
  LeaveCriticalSection(&g_cs);
  if (!g_props) return E_OUTOFMEMORY;
  return give(pset_obj(g_props), &G_IPropertySet, out);
}
static HRESULT WINAPI ca_view(facet* t, void** out) {
  (void)t;
  if (out) *out = 0;
  return E_NOTIMPL;
}
static HRESULT WINAPI ca_run(facet* t, void* src) {
  (void)t; (void)src;
  return E_NOTIMPL;
}
static HRESULT WINAPI ca_activate(facet* t, void** out) {
  (void)t;
  if (out) *out = 0;
  return E_NOTIMPL;
}
static const void* const vt_factory[] = {INSPECTABLE, (const void*)ca_activate};
static const void* const vt_unhandled[] = {INSPECTABLE, NI, NI, NI, NI, NI, (const void*)obs_add, (const void*)obs_remove};
static const void* const vt_core[] = {INSPECTABLE,
                                      (const void*)ca_id,
                                      (const void*)obs_add,
                                      (const void*)obs_remove,
                                      (const void*)obs_add,
                                      (const void*)obs_remove,
                                      (const void*)ca_props,
                                      (const void*)ca_view,
                                      (const void*)ca_run,
                                      (const void*)ca_run};

EXPORT HRESULT WINAPI DllGetActivationFactory(HSTRG cls, void** out) {
  static const WCHAR want[] = L"Windows.ApplicationModel.Core.CoreApplication";
  UINT32 n;
  const WCHAR* s = hraw(cls, &n);
  obj* o;
  if (!out) return E_POINTER;
  *out = 0;
  if (n != (UINT32)(sizeof(want) / sizeof(WCHAR) - 1) || memcmp(s, want, n * sizeof(WCHAR)))
    return CLASS_E_CLASSNOTAVAILABLE_;
  o = obj_new(want, 0, 0);
  if (!o) return E_OUTOFMEMORY;
  obj_face(o, &G_IActivationFactory, vt_factory);
  obj_face(o, &G_ICoreApplication, vt_core);
  obj_face(o, &G_ICoreApplicationAlt, vt_unhandled);
  return give(o, &G_IActivationFactory, out);
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD r, LPVOID p) {
  (void)h; (void)p;
  if (r == DLL_PROCESS_ATTACH) {
    InitializeCriticalSection(&g_cs);
    api_init();
  }
  return TRUE;
}
