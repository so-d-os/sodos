/*
 * wrt.h - base comum das DLLs WinRT do SODOS (sysdll/): HSTRING pela
 * combase, objeto COM com uma faceta por interface (QueryInterface estrito)
 * e o PropertySet (mapa HSTRING -> IInspectable em memoria). So inclua num
 * .c: as funcoes sao static.
 */
#pragma once
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wunused-variable"
#pragma clang diagnostic ignored "-Wunused-const-variable"
#include <windows.h>

#define EXPORT __declspec(dllexport)
#define E_BOUNDS_ ((HRESULT)0x8000000BL)
#define CLASS_E_CLASSNOTAVAILABLE_ ((HRESULT)0x80040111L)
#define APPMODEL_ERROR_NO_PACKAGE_ 15700

typedef struct HSTRING__* HSTRG;

/* ---------- combase (HSTRING) e kernel32 (pacote), carregados na hora ---------- */
static HRESULT(WINAPI* pCreateString)(const WCHAR*, UINT32, HSTRG*);
static HRESULT(WINAPI* pDeleteString)(HSTRG);
static const WCHAR*(WINAPI* pRawBuffer)(HSTRG, UINT32*);
static LONG(WINAPI* pFamilyName)(UINT32*, WCHAR*);
static void api_init(void) {
  HMODULE c = LoadLibraryA("combase.dll");
  HMODULE k = GetModuleHandleA("kernel32.dll");
  if (c) {
    pCreateString = (void*)GetProcAddress(c, "WindowsCreateString");
    pDeleteString = (void*)GetProcAddress(c, "WindowsDeleteString");
    pRawBuffer = (void*)GetProcAddress(c, "WindowsGetStringRawBuffer");
  }
  if (k) pFamilyName = (void*)GetProcAddress(k, "GetCurrentPackageFamilyName");
}
static HRESULT hstr(const WCHAR* s, HSTRG* out) {
  UINT32 n = 0;
  if (!out) return E_POINTER;
  while (s && s[n]) n++;
  return pCreateString ? pCreateString(s, n, out) : E_FAIL;
}
static const WCHAR* hraw(HSTRG h, UINT32* n) {
  static const WCHAR empty[1] = {0};
  if (!h || !pRawBuffer) {
    if (n) *n = 0;
    return empty;
  }
  return pRawBuffer(h, n);
}
static void wcpy(WCHAR* d, const WCHAR* s, int max) {
  int i;
  for (i = 0; s[i] && i < max - 1; i++) d[i] = s[i];
  d[i] = 0;
}
static int wlen(const WCHAR* s) {
  int n = 0;
  while (s[n]) n++;
  return n;
}

/* ---------- GUIDs ---------- */
#define DG(name, l, w1, w2, b0, b1, b2, b3, b4, b5, b6, b7) \
  static const GUID name = {l, w1, w2, {b0, b1, b2, b3, b4, b5, b6, b7}}
DG(G_IUnknown, 0x00000000, 0x0000, 0x0000, 0xC0, 0, 0, 0, 0, 0, 0, 0x46);
DG(G_IInspectable, 0xAF86E2E0, 0xB12D, 0x4C6A, 0x9C, 0x5A, 0xD7, 0xAA, 0x65, 0x10, 0x1E, 0x90);
DG(G_IAgileObject, 0x94EA2B94, 0xE9CC, 0x49E0, 0xC0, 0xFF, 0xEE, 0x64, 0xCA, 0x8F, 0x5B, 0x90);
DG(G_IActivationFactory, 0x00000035, 0x0000, 0x0000, 0xC0, 0, 0, 0, 0, 0, 0, 0x46);
DG(G_IClosable, 0x30D5A829, 0x7FA4, 0x4026, 0x83, 0xBB, 0xD7, 0x5B, 0xAE, 0x4E, 0xA9, 0x9E);
DG(G_IPropertySet, 0x8A43ED9F, 0xF4E6, 0x4421, 0xAC, 0xF9, 0x1D, 0xAB, 0x29, 0x86, 0x82, 0x0C);
DG(G_IMap_String_Object, 0x1B0D3570, 0x0877, 0x5EC2, 0x8A, 0x2C, 0x3B, 0x95, 0x39, 0x50, 0x6A, 0xCA);
DG(G_IObservableMap_String_Object, 0x236AAC9D, 0xFB12, 0x5C4D, 0xA4, 0x1C, 0x9E, 0x44, 0x5F, 0xB4, 0xD7, 0xEC);
DG(G_IIterable_KVP_String_Object, 0xFE2F3D47, 0x5D47, 0x5499, 0x83, 0x74, 0x43, 0x0C, 0x7C, 0xDA, 0x02, 0x04);
static int geq(const GUID* a, const GUID* b) { return !memcmp(a, b, sizeof(GUID)); }

/* ---------- objeto com facetas ---------- */
#define MAXF 4
typedef struct obj obj;
typedef struct facet {
  const void* const* vtbl;
  obj* o;
} facet;
struct obj {
  facet f[MAXF];            /* f[0] e a interface padrao (IUnknown/IInspectable) */
  const GUID* iid[MAXF];
  int nf;
  volatile LONG refs;
  const WCHAR* cls;         /* GetRuntimeClassName */
  void (*destroy)(obj*);
  void* data;
};
static obj* obj_new(const WCHAR* cls, void* data, void (*destroy)(obj*)) {
  obj* o = (obj*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*o));
  if (!o) return 0;
  o->refs = 1;
  o->cls = cls;
  o->data = data;
  o->destroy = destroy;
  return o;
}
static void obj_face(obj* o, const GUID* iid, const void* const* vtbl) {
  o->f[o->nf].vtbl = vtbl;
  o->f[o->nf].o = o;
  o->iid[o->nf++] = iid;
}
static HRESULT WINAPI u_qi(facet* t, const GUID* iid, void** out) {
  obj* o = t->o;
  int i;
  if (!out) return E_POINTER;
  *out = 0;
  if (geq(iid, &G_IUnknown) || geq(iid, &G_IInspectable) || geq(iid, &G_IAgileObject)) {
    *out = &o->f[0];
  } else {
    for (i = 0; i < o->nf; i++)
      if (geq(iid, o->iid[i])) *out = &o->f[i];
  }
  if (!*out) return E_NOINTERFACE;
  InterlockedIncrement(&o->refs);
  return S_OK;
}
static ULONG WINAPI u_addref(facet* t) { return (ULONG)InterlockedIncrement(&t->o->refs); }
static ULONG WINAPI u_release(facet* t) {
  obj* o = t->o;
  LONG r = InterlockedDecrement(&o->refs);
  if (r == 0) {
    if (o->destroy) o->destroy(o);
    HeapFree(GetProcessHeap(), 0, o);
  }
  return (ULONG)(r < 0 ? 0 : r);
}
static HRESULT WINAPI i_iids(facet* t, ULONG* n, GUID** ids) {
  (void)t;
  if (n) *n = 0;
  if (ids) *ids = 0;
  return S_OK;
}
static HRESULT WINAPI i_name(facet* t, HSTRG* out) { return hstr(t->o->cls, out); }
static HRESULT WINAPI i_trust(facet* t, int* lvl) {
  (void)t;
  if (lvl) *lvl = 0; /* BaseTrust */
  return S_OK;
}
static HRESULT WINAPI notimpl(facet* t) {
  (void)t;
  return E_NOTIMPL;
}
#define INSPECTABLE (const void*)u_qi, (const void*)u_addref, (const void*)u_release, (const void*)i_iids, \
                    (const void*)i_name, (const void*)i_trust
#define NI (const void*)notimpl
/* devolve a faceta iid de o (com AddRef) */
static HRESULT give(obj* o, const GUID* iid, void** out) {
  HRESULT r;
  if (!o) {
    *out = 0;
    return E_OUTOFMEMORY;
  }
  r = u_qi(&o->f[0], iid, out);
  u_release(&o->f[0]); /* a referencia da criacao fica com quem recebeu */
  return r;
}

/* ---------- PropertySet: mapa HSTRING -> IInspectable, em memoria ----------
 * IMap<String,Object>: 6 Lookup, 7 Size, 8 HasKey, 9 GetView, 10 Insert,
 * 11 Remove, 12 Clear.  IObservableMap: 6 add_MapChanged, 7 remove_MapChanged.
 * IIterable: 6 First (vazio).  IPropertySet: so herda. */
#define PS_MAX 256
typedef struct pset {
  int n;
  WCHAR* key[PS_MAX];
  IUnknown* val[PS_MAX];
  CRITICAL_SECTION cs;
  volatile LONG refs; /* o mapa vive enquanto o container ou um PropertySet o segura */
} pset;
static pset* pset_new(void) {
  pset* s = (pset*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*s));
  if (s) {
    InitializeCriticalSection(&s->cs);
    s->refs = 1;
  }
  return s;
}
static int ps_find(pset* s, const WCHAR* k, UINT32 kl) {
  int i;
  for (i = 0; i < s->n; i++)
    if ((UINT32)wlen(s->key[i]) == kl && !memcmp(s->key[i], k, kl * sizeof(WCHAR))) return i;
  return -1;
}
static void ps_clear(pset* s) {
  int i;
  for (i = 0; i < s->n; i++) {
    HeapFree(GetProcessHeap(), 0, s->key[i]);
    if (s->val[i]) s->val[i]->lpVtbl->Release(s->val[i]);
  }
  s->n = 0;
}
static void pset_release(pset* s) {
  if (InterlockedDecrement(&s->refs) == 0) {
    ps_clear(s);
    DeleteCriticalSection(&s->cs);
    HeapFree(GetProcessHeap(), 0, s);
  }
}
static void psobj_free(obj* o) { pset_release((pset*)o->data); }
static HRESULT WINAPI map_lookup(facet* t, HSTRG key, IUnknown** out) {
  pset* s = (pset*)t->o->data;
  UINT32 kl;
  const WCHAR* k = hraw(key, &kl);
  int i;
  if (!out) return E_POINTER;
  EnterCriticalSection(&s->cs);
  i = ps_find(s, k, kl);
  *out = i >= 0 ? s->val[i] : 0;
  if (*out) (*out)->lpVtbl->AddRef(*out);
  LeaveCriticalSection(&s->cs);
  return i >= 0 ? S_OK : E_BOUNDS_;
}
static HRESULT WINAPI map_size(facet* t, UINT32* n) {
  if (n) *n = (UINT32)((pset*)t->o->data)->n;
  return S_OK;
}
static HRESULT WINAPI map_haskey(facet* t, HSTRG key, BOOLEAN* r) {
  pset* s = (pset*)t->o->data;
  UINT32 kl;
  const WCHAR* k = hraw(key, &kl);
  EnterCriticalSection(&s->cs);
  if (r) *r = ps_find(s, k, kl) >= 0;
  LeaveCriticalSection(&s->cs);
  return S_OK;
}
static HRESULT WINAPI map_getview(facet* t, void** out) {
  (void)t;
  if (out) *out = 0;
  return E_NOTIMPL;
}
static HRESULT WINAPI map_insert(facet* t, HSTRG key, IUnknown* v, BOOLEAN* replaced) {
  pset* s = (pset*)t->o->data;
  UINT32 kl;
  const WCHAR* k = hraw(key, &kl);
  int i;
  HRESULT r = S_OK;
  if (v) v->lpVtbl->AddRef(v);
  EnterCriticalSection(&s->cs);
  i = ps_find(s, k, kl);
  if (replaced) *replaced = i >= 0;
  if (i >= 0) {
    if (s->val[i]) s->val[i]->lpVtbl->Release(s->val[i]);
    s->val[i] = v;
  } else if (s->n < PS_MAX) {
    WCHAR* d = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, (kl + 1) * sizeof(WCHAR));
    if (d) {
      memcpy(d, k, kl * sizeof(WCHAR));
      d[kl] = 0;
      s->key[s->n] = d;
      s->val[s->n++] = v;
    } else {
      r = E_OUTOFMEMORY;
    }
  } else {
    r = E_OUTOFMEMORY;
  }
  LeaveCriticalSection(&s->cs);
  if (r != S_OK && v) v->lpVtbl->Release(v);
  return r;
}
static HRESULT WINAPI map_remove(facet* t, HSTRG key) {
  pset* s = (pset*)t->o->data;
  UINT32 kl;
  const WCHAR* k = hraw(key, &kl);
  int i;
  EnterCriticalSection(&s->cs);
  i = ps_find(s, k, kl);
  if (i >= 0) {
    HeapFree(GetProcessHeap(), 0, s->key[i]);
    if (s->val[i]) s->val[i]->lpVtbl->Release(s->val[i]);
    s->key[i] = s->key[s->n - 1];
    s->val[i] = s->val[s->n - 1];
    s->n--;
  }
  LeaveCriticalSection(&s->cs);
  return i >= 0 ? S_OK : E_BOUNDS_;
}
static HRESULT WINAPI map_clear(facet* t) {
  pset* s = (pset*)t->o->data;
  EnterCriticalSection(&s->cs);
  ps_clear(s);
  LeaveCriticalSection(&s->cs);
  return S_OK;
}
static volatile LONG64 tok_next = 1;
static HRESULT WINAPI obs_add(facet* t, void* h, INT64* tok) {
  (void)t; (void)h;
  if (tok) *tok = InterlockedIncrement64(&tok_next);
  return S_OK;
}
static HRESULT WINAPI obs_remove(facet* t, INT64 tok) {
  (void)t; (void)tok;
  return S_OK;
}
/* iterador vazio: 6 Current, 7 HasCurrent, 8 MoveNext, 9 GetMany */
static HRESULT WINAPI it_current(facet* t, void** out) {
  (void)t;
  if (out) *out = 0;
  return E_BOUNDS_;
}
static HRESULT WINAPI it_has(facet* t, BOOLEAN* r) {
  (void)t;
  if (r) *r = 0;
  return S_OK;
}
static HRESULT WINAPI it_getmany(facet* t, UINT32 n, void** items, UINT32* got) {
  (void)t; (void)n; (void)items;
  if (got) *got = 0;
  return S_OK;
}
static const void* const vt_iter[] = {INSPECTABLE, (const void*)it_current, (const void*)it_has, (const void*)it_has,
                                      (const void*)it_getmany};
static HRESULT WINAPI itb_first(facet* t, void** out) {
  obj* o;
  (void)t;
  o = obj_new(L"Windows.Foundation.Collections.IIterator`1", 0, 0);
  if (!o) return E_OUTOFMEMORY;
  o->f[0].vtbl = vt_iter;
  o->f[0].o = o;
  o->nf = 0;
  *out = &o->f[0];
  return S_OK;
}
static const void* const vt_map[] = {INSPECTABLE,
                                     (const void*)map_lookup,
                                     (const void*)map_size,
                                     (const void*)map_haskey,
                                     (const void*)map_getview,
                                     (const void*)map_insert,
                                     (const void*)map_remove,
                                     (const void*)map_clear};
static const void* const vt_obsmap[] = {INSPECTABLE, (const void*)obs_add, (const void*)obs_remove};
static const void* const vt_iterable[] = {INSPECTABLE, (const void*)itb_first};
static const void* const vt_pset[] = {INSPECTABLE};
static obj* pset_obj(pset* s) {
  obj* o = obj_new(L"Windows.Foundation.Collections.PropertySet", s, psobj_free);
  if (!o) return 0;
  InterlockedIncrement(&s->refs);
  obj_face(o, &G_IPropertySet, vt_pset);
  obj_face(o, &G_IMap_String_Object, vt_map);
  obj_face(o, &G_IObservableMap_String_Object, vt_obsmap);
  obj_face(o, &G_IIterable_KVP_String_Object, vt_iterable);
  return o;
}

