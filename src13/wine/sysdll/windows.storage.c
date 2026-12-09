/*
 * windows.storage.dll - Windows.Storage.ApplicationData de um app empacotado
 * (o WhatsApp): ApplicationData.Current com as pastas do pacote e os
 * LocalSettings.
 *
 * DLL WinRT de verdade (zig cc -target x86_64-windows-gnu), em
 * D:\WINE\SYSTEM32: o WINE.DLL acha a classe Windows.Storage.* por ela
 * (winrt.c) e chama o DllGetActivationFactory.
 *
 * As pastas ficam onde o Windows as poe, %LOCALAPPDATA%\Packages\<familia>
 * (LocalState, RoamingState, TempState, LocalCache); sao criadas na primeira
 * vez. Os Values dos containers ficam so na memoria do processo.
 *
 * COM a mao: cada objeto tem uma "faceta" (ponteiro de vtable) por interface,
 * porque o WinRT repete os numeros de slot entre interfaces (o slot 6 de
 * IApplicationData e Version, o de IApplicationData2 e LocalCacheFolder). O
 * QueryInterface e estrito: interface que o objeto nao tem e E_NOINTERFACE
 * (o coreclr pergunta IReferenceTracker a todo objeto).
 */
#include "wrt.h"

/* ---------- GUIDs de Windows.Storage ---------- */
DG(G_IApplicationDataStatics, 0x5612147B, 0xE843, 0x45E3, 0x94, 0xD8, 0x06, 0x16, 0x9E, 0x3C, 0x8E, 0x17);
DG(G_IApplicationDataStatics2, 0xCD606211, 0xCF49, 0x40A4, 0xA4, 0x7C, 0xC7, 0xF0, 0xDB, 0xBA, 0x81, 0x07);
DG(G_IApplicationData, 0xC3DA6FB7, 0xB744, 0x4B45, 0xB0, 0xB8, 0x22, 0x3A, 0x09, 0x38, 0xD0, 0xDC);
DG(G_IApplicationData2, 0x9E65CD69, 0x0BA3, 0x4E32, 0xBE, 0x29, 0xB0, 0x2D, 0xE6, 0x60, 0x76, 0x38);
DG(G_IApplicationData3, 0xDC222CF4, 0x2772, 0x4C1D, 0xAA, 0x2C, 0xC9, 0xF7, 0x43, 0xAD, 0xE8, 0xD1);
DG(G_IStorageItem, 0x4207A996, 0xCA2F, 0x42F7, 0xBD, 0xE8, 0x8B, 0x10, 0x45, 0x7A, 0x7F, 0x30);
DG(G_IStorageFolder, 0x72D1CB78, 0xB3EF, 0x4F75, 0xA8, 0x0B, 0x6F, 0xD9, 0xDA, 0xE2, 0x94, 0x4B);
DG(G_IApplicationDataContainer, 0xC5AEFD1E, 0xF467, 0x40BA, 0x85, 0x66, 0xAB, 0x64, 0x0A, 0x44, 0x1E, 0x1D);

/* ---------- pastas ---------- */
static void mkdirs(WCHAR* p) {
  int i, n = wlen(p);
  for (i = 3; i <= n; i++)
    if (p[i] == '\\' || p[i] == 0) {
      WCHAR c = p[i];
      p[i] = 0;
      CreateDirectoryW(p, 0);
      p[i] = c;
    }
}
/* %LOCALAPPDATA%\Packages\<familia>\<sub>; 0 sem pacote */
static WCHAR* pkg_dir(const WCHAR* sub) {
  WCHAR fam[160];
  UINT32 n = 160;
  DWORD k;
  WCHAR* out;
  if (!pFamilyName || pFamilyName(&n, fam) != 0) return 0;
  out = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, 600 * sizeof(WCHAR));
  if (!out) return 0;
  k = GetEnvironmentVariableW(L"LOCALAPPDATA", out, 300);
  if (!k || k >= 300) {
    HeapFree(GetProcessHeap(), 0, out);
    return 0;
  }
  wcpy(out + k, L"\\Packages\\", 600 - k);
  k = (DWORD)wlen(out);
  wcpy(out + k, fam, 600 - k);
  k = (DWORD)wlen(out);
  out[k++] = '\\';
  wcpy(out + k, sub, 600 - k);
  mkdirs(out);
  return out;
}

/* ---------- StorageFolder ----------
 * IStorageItem: 6 RenameAsync, 7 RenameAsync(op), 8 DeleteAsync, 9 DeleteAsync(op),
 *   10 GetBasicPropertiesAsync, 11 Name, 12 Path, 13 Attributes, 14 DateCreated,
 *   15 IsOfType
 * IStorageFolder: 6..14 criar/abrir arquivos e pastas (assincronos): faltam */
static void folder_free(obj* o) { HeapFree(GetProcessHeap(), 0, o->data); }
static HRESULT WINAPI item_name(facet* t, HSTRG* out) {
  const WCHAR* p = (const WCHAR*)t->o->data;
  const WCHAR* b = p;
  for (; *p; p++)
    if (*p == '\\') b = p + 1;
  return hstr(b, out);
}
static HRESULT WINAPI item_path(facet* t, HSTRG* out) { return hstr((const WCHAR*)t->o->data, out); }
static HRESULT WINAPI item_attrs(facet* t, UINT32* a) {
  (void)t;
  if (a) *a = 16; /* FileAttributes.Directory */
  return S_OK;
}
static HRESULT WINAPI item_created(facet* t, INT64* d) {
  (void)t;
  if (d) *d = 0;
  return S_OK;
}
static HRESULT WINAPI item_isof(facet* t, UINT32 type, BOOLEAN* r) {
  (void)t;
  if (r) *r = type == 2; /* StorageItemTypes.Folder */
  return S_OK;
}
static const void* const vt_item[] = {INSPECTABLE, NI, NI, NI, NI, NI, (const void*)item_name, (const void*)item_path,
                                      (const void*)item_attrs, (const void*)item_created, (const void*)item_isof};
static const void* const vt_folder[] = {INSPECTABLE, NI, NI, NI, NI, NI, NI, NI, NI, NI, NI, NI, NI};
static obj* folder_new(const WCHAR* sub) {
  WCHAR* p = pkg_dir(sub);
  obj* o;
  if (!p) return 0;
  o = obj_new(L"Windows.Storage.StorageFolder", p, folder_free);
  if (!o) {
    HeapFree(GetProcessHeap(), 0, p);
    return 0;
  }
  obj_face(o, &G_IStorageFolder, vt_folder);
  obj_face(o, &G_IStorageItem, vt_item);
  return o;
}

/* ---------- ApplicationDataContainer ----------
 * 6 Name, 7 Locality, 8 Values, 9 Containers, 10 CreateContainer(nome, disp, out),
 * 11 DeleteContainer(nome).  IClosable: 6 Close */
typedef struct container {
  WCHAR name[64];
  int locality; /* 0 Local, 1 Roaming, 2 Temporary */
  pset* values;
} container;
static void container_free(obj* o) {
  container* c = (container*)o->data;
  pset_release(c->values);
  HeapFree(GetProcessHeap(), 0, c);
}
static obj* container_new(const WCHAR* name, int locality);
static HRESULT WINAPI ct_name(facet* t, HSTRG* out) { return hstr(((container*)t->o->data)->name, out); }
static HRESULT WINAPI ct_locality(facet* t, int* l) {
  if (l) *l = ((container*)t->o->data)->locality;
  return S_OK;
}
static HRESULT WINAPI ct_values(facet* t, void** out) {
  return give(pset_obj(((container*)t->o->data)->values), &G_IPropertySet, out);
}
static HRESULT WINAPI ct_containers(facet* t, void** out) {
  (void)t;
  if (out) *out = 0;
  return E_NOTIMPL;
}
static HRESULT WINAPI ct_create(facet* t, HSTRG name, int disp, void** out) {
  WCHAR n[64];
  UINT32 kl;
  const WCHAR* k = hraw(name, &kl);
  (void)disp;
  if (kl > 63) kl = 63;
  memcpy(n, k, kl * sizeof(WCHAR));
  n[kl] = 0;
  return give(container_new(n, ((container*)t->o->data)->locality), &G_IApplicationDataContainer, out);
}
static HRESULT WINAPI ct_delete(facet* t, HSTRG name) {
  (void)t; (void)name;
  return S_OK;
}
static HRESULT WINAPI ct_close(facet* t) {
  (void)t;
  return S_OK;
}
static const void* const vt_container[] = {INSPECTABLE,
                                           (const void*)ct_name,
                                           (const void*)ct_locality,
                                           (const void*)ct_values,
                                           (const void*)ct_containers,
                                           (const void*)ct_create,
                                           (const void*)ct_delete};
static const void* const vt_closable[] = {INSPECTABLE, (const void*)ct_close};
static obj* container_new(const WCHAR* name, int locality) {
  container* c = (container*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*c));
  obj* o;
  if (!c || !(c->values = pset_new())) return 0;
  wcpy(c->name, name, 64);
  c->locality = locality;
  o = obj_new(L"Windows.Storage.ApplicationDataContainer", c, container_free);
  if (!o) return 0;
  obj_face(o, &G_IApplicationDataContainer, vt_container);
  obj_face(o, &G_IClosable, vt_closable);
  return o;
}

/* ---------- ApplicationData ----------
 * IApplicationData: 6 Version, 7 SetVersionAsync, 8 ClearAllAsync, 9 ClearAsync,
 *   10 LocalSettings, 11 RoamingSettings, 12 LocalFolder, 13 RoamingFolder,
 *   14 TemporaryFolder, 15 add_DataChanged, 16 remove_DataChanged,
 *   17 SignalDataChanged, 18 RoamingStorageQuota
 * IApplicationData2: 6 LocalCacheFolder
 * IApplicationData3: 6 GetPublisherCacheFolder, 7 ClearPublisherCacheFolderAsync,
 *   8 SharedLocalFolder */
typedef struct appdata {
  obj* local_settings;
  obj* roaming_settings;
} appdata;
static HRESULT WINAPI ad_version(facet* t, UINT32* v) {
  (void)t;
  if (v) *v = 0;
  return S_OK;
}
static HRESULT WINAPI ad_local_settings(facet* t, void** out) {
  obj* c = ((appdata*)t->o->data)->local_settings;
  return u_qi(&c->f[0], &G_IApplicationDataContainer, out);
}
static HRESULT WINAPI ad_roaming_settings(facet* t, void** out) {
  obj* c = ((appdata*)t->o->data)->roaming_settings;
  return u_qi(&c->f[0], &G_IApplicationDataContainer, out);
}
static HRESULT WINAPI ad_local(facet* t, void** out) {
  (void)t;
  return give(folder_new(L"LocalState"), &G_IStorageFolder, out);
}
static HRESULT WINAPI ad_roaming(facet* t, void** out) {
  (void)t;
  return give(folder_new(L"RoamingState"), &G_IStorageFolder, out);
}
static HRESULT WINAPI ad_temp(facet* t, void** out) {
  (void)t;
  return give(folder_new(L"TempState"), &G_IStorageFolder, out);
}
static HRESULT WINAPI ad_signal(facet* t) {
  (void)t;
  return S_OK;
}
static HRESULT WINAPI ad_quota(facet* t, UINT64* q) {
  (void)t;
  if (q) *q = 100u << 10;
  return S_OK;
}
static HRESULT WINAPI ad_cache(facet* t, void** out) {
  (void)t;
  return give(folder_new(L"LocalCache"), &G_IStorageFolder, out);
}
static HRESULT WINAPI ad_shared(facet* t, void** out) {
  (void)t;
  if (out) *out = 0; /* sem a politica de grupo: nulo */
  return S_OK;
}
static const void* const vt_ad[] = {INSPECTABLE,
                                    (const void*)ad_version,
                                    NI,
                                    NI,
                                    NI,
                                    (const void*)ad_local_settings,
                                    (const void*)ad_roaming_settings,
                                    (const void*)ad_local,
                                    (const void*)ad_roaming,
                                    (const void*)ad_temp,
                                    (const void*)obs_add,
                                    (const void*)obs_remove,
                                    (const void*)ad_signal,
                                    (const void*)ad_quota};
static const void* const vt_ad2[] = {INSPECTABLE, (const void*)ad_cache};
static const void* const vt_ad3[] = {INSPECTABLE, NI, NI, (const void*)ad_shared};

static obj* g_current; /* ApplicationData.Current: um por processo */
static CRITICAL_SECTION g_cs;

/* IApplicationDataStatics: 6 Current.  IApplicationDataStatics2: 6 GetForUserAsync.
 * IActivationFactory: 6 ActivateInstance (a classe nao e ativavel). */
static HRESULT WINAPI st_current(facet* t, void** out) {
  HRESULT r = S_OK;
  (void)t;
  if (!out) return E_POINTER;
  EnterCriticalSection(&g_cs);
  if (!g_current) {
    WCHAR fam[160];
    UINT32 n = 160;
    appdata* d;
    if (!pFamilyName || pFamilyName(&n, fam) != 0) {
      r = HRESULT_FROM_WIN32(APPMODEL_ERROR_NO_PACKAGE_); /* "no package identity" */
    } else if (!(d = (appdata*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*d)))) {
      r = E_OUTOFMEMORY;
    } else {
      d->local_settings = container_new(L"", 0);
      d->roaming_settings = container_new(L"", 1);
      g_current = obj_new(L"Windows.Storage.ApplicationData", d, 0);
      if (!g_current || !d->local_settings || !d->roaming_settings) {
        r = E_OUTOFMEMORY;
      } else {
        obj_face(g_current, &G_IApplicationData, vt_ad);
        obj_face(g_current, &G_IApplicationData2, vt_ad2);
        obj_face(g_current, &G_IApplicationData3, vt_ad3);
      }
    }
  }
  LeaveCriticalSection(&g_cs);
  if (r != S_OK) {
    *out = 0;
    return r;
  }
  return u_qi(&g_current->f[0], &G_IApplicationData, out);
}
static HRESULT WINAPI st_activate(facet* t, void** out) {
  (void)t;
  if (out) *out = 0;
  return E_NOTIMPL;
}
static const void* const vt_factory[] = {INSPECTABLE, (const void*)st_activate};
static const void* const vt_statics[] = {INSPECTABLE, (const void*)st_current};
static const void* const vt_statics2[] = {INSPECTABLE, NI};

EXPORT HRESULT WINAPI DllGetActivationFactory(HSTRG cls, void** out) {
  static const WCHAR want[] = L"Windows.Storage.ApplicationData";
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
  obj_face(o, &G_IApplicationDataStatics, vt_statics);
  obj_face(o, &G_IApplicationDataStatics2, vt_statics2);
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
