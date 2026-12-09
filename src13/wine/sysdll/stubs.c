/*
 * stubs.c - DLLs do Windows que nao sao nucleo e que o SODOS ainda nao
 * implementa: cada uma existe e responde como um Windows sem o recurso
 * (E_NOTIMPL / classe indisponivel), para o programa seguir pelo caminho
 * alternativo dele. Uma fonte, varias DLLs: o Makefile compila com
 * -DDLL_<NOME>.
 *
 *   bcp47langs.dll     idiomas do app (FrameworkUdk do WinUI 3)
 *   xmllite.dll        leitor/escritor de XML (Microsoft.ui.xaml)
 *   windowscodecs.dll  WIC, imagens (dwmcorei)
 *   rometadata.dll     metadados do WinRT (Microsoft.WindowsAppRuntime)
 *   d3dcompiler_47.dll compilador de shaders do D3D (dwmcorei). O Electron
 *                      traz o dele ao lado do EXE, que tem preferencia.
 *
 * DLLs PE (zig cc -target x86_64-windows-gnu) instaladas em D:\WINE\SYSTEM32.
 */
#include <windows.h>

#define EXPORT __declspec(dllexport)
#ifndef CLASS_E_CLASSNOTAVAILABLE
#define CLASS_E_CLASSNOTAVAILABLE ((HRESULT)0x80040111L)
#endif

static HRESULT nada(void** out) {
  if (out) *out = 0;
  return E_NOTIMPL;
}

#ifdef DLL_BCP47LANGS
EXPORT HRESULT WINAPI GetApplicationLanguages(void* a, void* b) {
  (void)a; (void)b;
  return E_NOTIMPL;
}
EXPORT HRESULT WINAPI GetFontFallbackLanguageList(void* a, void* b) {
  (void)a; (void)b;
  return E_NOTIMPL;
}
EXPORT HRESULT WINAPI LanguageListAsMuiForm(void* a, void* b) {
  (void)a; (void)b;
  return E_NOTIMPL;
}
EXPORT HRESULT WINAPI GetUserLanguages(WCHAR sep, void** out) {
  (void)sep;
  return nada(out);
}
#endif

#ifdef DLL_XMLLITE
EXPORT HRESULT WINAPI CreateXmlReader(REFIID iid, void** out, void* malloc_) {
  (void)iid; (void)malloc_;
  OutputDebugStringA("xmllite: CreateXmlReader sem implementacao no SODOS");
  return nada(out);
}
EXPORT HRESULT WINAPI CreateXmlReaderInputWithEncodingName(void* s, void* m, LPCWSTR enc, BOOL hint, LPCWSTR base,
                                                           void** out) {
  (void)s; (void)m; (void)enc; (void)hint; (void)base;
  return nada(out);
}
EXPORT HRESULT WINAPI CreateXmlReaderInputWithEncodingCodePage(void* s, void* m, UINT cp, BOOL hint, LPCWSTR base,
                                                               void** out) {
  (void)s; (void)m; (void)cp; (void)hint; (void)base;
  return nada(out);
}
EXPORT HRESULT WINAPI CreateXmlWriter(REFIID iid, void** out, void* malloc_) {
  (void)iid; (void)malloc_;
  return nada(out);
}
EXPORT HRESULT WINAPI CreateXmlWriterOutputWithEncodingName(void* s, void* m, LPCWSTR enc, void** out) {
  (void)s; (void)m; (void)enc;
  return nada(out);
}
#endif

#ifdef DLL_WINDOWSCODECS
EXPORT HRESULT WINAPI WICCreateImagingFactory_Proxy(UINT v, void** out) {
  (void)v;
  return nada(out);
}
EXPORT HRESULT WINAPI DllGetClassObject(REFCLSID c, REFIID i, void** out) {
  (void)c; (void)i;
  if (out) *out = 0;
  return CLASS_E_CLASSNOTAVAILABLE;
}
EXPORT HRESULT WINAPI DllCanUnloadNow(void) { return S_FALSE; }
#endif

#ifdef DLL_ROMETADATA
EXPORT HRESULT WINAPI MetaDataGetDispenser(REFCLSID c, REFIID i, void** out) {
  (void)c; (void)i;
  if (out) *out = 0;
  return CLASS_E_CLASSNOTAVAILABLE;
}
#endif

#ifdef DLL_D3DCOMPILER_47
EXPORT HRESULT WINAPI D3DCreateBlob(SIZE_T n, void** out) {
  (void)n;
  return nada(out);
}
EXPORT HRESULT WINAPI D3DCreateLinker(void** out) { return nada(out); }
EXPORT HRESULT WINAPI D3DCreateFunctionLinkingGraph(UINT f, void** out) {
  (void)f;
  return nada(out);
}
EXPORT HRESULT WINAPI D3DLoadModule(const void* d, SIZE_T n, void** out) {
  (void)d; (void)n;
  return nada(out);
}
EXPORT HRESULT WINAPI D3DCompile(const void* src, SIZE_T n, const char* name, const void* defs, void* inc,
                                 const char* entry, const char* target, UINT f1, UINT f2, void** code, void** err) {
  (void)src; (void)n; (void)name; (void)defs; (void)inc; (void)entry; (void)target; (void)f1; (void)f2;
  if (err) *err = 0;
  return nada(code);
}
EXPORT HRESULT WINAPI D3DReflect(const void* d, SIZE_T n, REFIID i, void** out) {
  (void)d; (void)n; (void)i;
  return nada(out);
}
#endif

BOOL WINAPI DllMain(HINSTANCE h, DWORD r, LPVOID p) {
  (void)h; (void)r; (void)p;
  return TRUE;
}
