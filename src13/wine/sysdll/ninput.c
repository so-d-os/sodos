/*
 * ninput.dll - contexto de interacao (gestos de toque e caneta) para o
 * SODOS, sem toque: o contexto existe e aceita a configuracao, mas nunca gera
 * gestos. O Microsoft.UI.Input do WinUI 3 cria um por janela.
 *
 * DLL PE de verdade (zig cc -target x86_64-windows-gnu), carregada de
 * D:\WINE\SYSTEM32 pelo WINE.DLL. Nao e nucleo do Windows: fica fora do WINE.DLL.
 */
#include <windows.h>

#define EXPORT __declspec(dllexport)

typedef struct ctx {
  DWORD magic;
  void* cb;
  void* cbdata;
} ctx;
#define MAGIC 0x4E494330u

static ctx* get(void* h) {
  ctx* c = (ctx*)h;
  return c && c->magic == MAGIC ? c : 0;
}

EXPORT HRESULT WINAPI CreateInteractionContext(void** h) {
  ctx* c;
  if (!h) return E_POINTER;
  c = (ctx*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*c));
  if (!c) return E_OUTOFMEMORY;
  c->magic = MAGIC;
  *h = c;
  return S_OK;
}
EXPORT HRESULT WINAPI DestroyInteractionContext(void* h) {
  ctx* c = get(h);
  if (!c) return E_HANDLE;
  c->magic = 0;
  HeapFree(GetProcessHeap(), 0, c);
  return S_OK;
}
EXPORT HRESULT WINAPI RegisterOutputCallbackInteractionContext(void* h, void* cb, void* data) {
  ctx* c = get(h);
  if (!c) return E_HANDLE;
  c->cb = cb;
  c->cbdata = data;
  return S_OK;
}
/* INTERACTION_CONTEXT_CONFIGURATION: {interactionId, enable}, 8 bytes */
EXPORT HRESULT WINAPI SetInteractionConfigurationInteractionContext(void* h, UINT32 n, const void* cfg) {
  (void)n; (void)cfg;
  return get(h) ? S_OK : E_HANDLE;
}
EXPORT HRESULT WINAPI GetInteractionConfigurationInteractionContext(void* h, UINT32 n, UINT32* cfg) {
  UINT32 i;
  if (!get(h)) return E_HANDLE;
  for (i = 0; cfg && i < n; i++) cfg[2 * i + 1] = 0; /* nada habilitado */
  return S_OK;
}
EXPORT HRESULT WINAPI SetPropertyInteractionContext(void* h, int prop, UINT32 v) {
  (void)prop; (void)v;
  return get(h) ? S_OK : E_HANDLE;
}
EXPORT HRESULT WINAPI GetPropertyInteractionContext(void* h, int prop, UINT32* v) {
  (void)prop;
  if (!get(h)) return E_HANDLE;
  if (v) *v = 0;
  return S_OK;
}
EXPORT HRESULT WINAPI SetInertiaParameterInteractionContext(void* h, int p, float v) {
  (void)p; (void)v;
  return get(h) ? S_OK : E_HANDLE;
}
EXPORT HRESULT WINAPI GetInertiaParameterInteractionContext(void* h, int p, float* v) {
  (void)p;
  if (!get(h)) return E_HANDLE;
  if (v) *v = 0;
  return S_OK;
}
EXPORT HRESULT WINAPI SetCrossSlideParametersInteractionContext(void* h, UINT32 n, const void* p) {
  (void)n; (void)p;
  return get(h) ? S_OK : E_HANDLE;
}
EXPORT HRESULT WINAPI GetCrossSlideParameterInteractionContext(void* h, int t, float* v) {
  (void)t;
  if (!get(h)) return E_HANDLE;
  if (v) *v = 0;
  return S_OK;
}
EXPORT HRESULT WINAPI SetMouseWheelParameterInteractionContext(void* h, int p, float v) {
  (void)p; (void)v;
  return get(h) ? S_OK : E_HANDLE;
}
EXPORT HRESULT WINAPI GetMouseWheelParameterInteractionContext(void* h, int p, float* v) {
  (void)p;
  if (!get(h)) return E_HANDLE;
  if (v) *v = 0;
  return S_OK;
}
EXPORT HRESULT WINAPI SetPivotInteractionContext(void* h, float x, float y, float r) {
  (void)x; (void)y; (void)r;
  return get(h) ? S_OK : E_HANDLE;
}
EXPORT HRESULT WINAPI ResetInteractionContext(void* h) { return get(h) ? S_OK : E_HANDLE; }
EXPORT HRESULT WINAPI StopInteractionContext(void* h) { return get(h) ? S_OK : E_HANDLE; }
EXPORT HRESULT WINAPI ProcessInertiaInteractionContext(void* h) { return get(h) ? S_OK : E_HANDLE; }
EXPORT HRESULT WINAPI ProcessBufferedPacketsInteractionContext(void* h) { return get(h) ? S_OK : E_HANDLE; }
EXPORT HRESULT WINAPI BufferPointerPacketsInteractionContext(void* h, UINT32 n, const void* pi) {
  (void)n; (void)pi;
  return get(h) ? S_OK : E_HANDLE;
}
EXPORT HRESULT WINAPI ProcessPointerFramesInteractionContext(void* h, UINT32 e, UINT32 n, const void* pi) {
  (void)e; (void)n; (void)pi;
  return get(h) ? S_OK : E_HANDLE;
}
EXPORT HRESULT WINAPI AddPointerInteractionContext(void* h, UINT32 id) {
  (void)id;
  return get(h) ? S_OK : E_HANDLE;
}
EXPORT HRESULT WINAPI RemovePointerInteractionContext(void* h, UINT32 id) {
  (void)id;
  return get(h) ? S_OK : E_HANDLE;
}
/* INTERACTION_STATE_IDLE */
EXPORT HRESULT WINAPI GetStateInteractionContext(void* h, const void* pi, int* st) {
  (void)pi;
  if (!get(h)) return E_HANDLE;
  if (st) *st = 0;
  return S_OK;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD r, LPVOID p) {
  (void)h; (void)r; (void)p;
  return TRUE;
}
