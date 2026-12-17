/*
 * pkg.c - Windows.Management.Deployment.PackageManager: instala um .msix.
 *
 * No Windows, AddPackage registra o pacote no sistema. No SODOS "instalar" e
 * extrair o pacote (um ZIP) para
 *
 *     D:\WINE\APPS\<Nome>_<versao>_<arq>__<publicador>\
 *
 * e gravar INSTALL.TXT com o que foi instalado. O executavel do pacote so
 * roda se o WINE.DLL tiver as APIs que ele pede (um app Electron ainda nao).
 *
 * Interfaces atendidas (as que o instalador do Claude Desktop usa):
 *   IPackageManager       FindPackages, FindPackagesByUserSecurityId,
 *                         AddPackageAsync, e as variantes de Add/Stage/Register
 *   IUriRuntimeClassFactory.CreateUri
 *   IAsyncOperationWithProgress / IAsyncInfo  (operacao ja concluida)
 *   IDeploymentResult     ErrorText, ExtendedErrorCode
 *   IIterable / IIterator vazios
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"
#include "winrt.h"
#include "zip.h"

const uint8_t* wfile_map(const char* path, uint64_t* size, void** tofree);
const char* wine_dir(const char* rel);
void wensure_dir(const char* path);
void wpublisher_id(const wchar16* publisher, char out[14]);

/* ---------- extracao ---------- */
struct pkg_result {
  long hr;
  char text[200];
  char dir[200];
  unsigned files, bytes_mb;
};

/* atributo="valor" depois de <Identity */
static int xml_attr(const char* xml, const char* tag, const char* attr, char* out, int max) {
  const char* t = strstr(xml, tag);
  const char* end;
  const char* a;
  size_t al = strlen(attr);
  int n = 0;
  if (!t) return 0;
  end = strchr(t, '>');
  if (!end) return 0;
  for (a = t; a < end; a++) {
    if ((a[-1] == ' ' || a[-1] == '\n' || a[-1] == '\t' || a[-1] == '\r') && strncmp(a, attr, al) == 0 && a[al] == '=') {
      char q = a[al + 1];
      const char* v = a + al + 2;
      while (v < end + 1 && *v != q && n < max - 1) out[n++] = *v++;
      out[n] = 0;
      return 1;
    }
  }
  return 0;
}

/* &quot; &amp; ... do XML */
static void xml_unescape(char* s) {
  char* d = s;
  while (*s) {
    if (*s == '&') {
      if (strncmp(s, "&quot;", 6) == 0) { *d++ = '"'; s += 6; continue; }
      if (strncmp(s, "&amp;", 5) == 0) { *d++ = '&'; s += 5; continue; }
      if (strncmp(s, "&apos;", 6) == 0) { *d++ = '\''; s += 6; continue; }
      if (strncmp(s, "&lt;", 4) == 0) { *d++ = '<'; s += 4; continue; }
      if (strncmp(s, "&gt;", 4) == 0) { *d++ = '>'; s += 4; continue; }
    }
    *d++ = *s++;
  }
  *d = 0;
}

static int hexv(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static void install_msix(const char* path, struct pkg_result* r) {
  uint64_t size = 0;
  void* tofree = 0;
  const uint8_t* data = wfile_map(path, &size, &tofree);
  struct zip z;
  struct zip_entry en;
  char name[80], ver[40], arch[16], pub[300], pid[16], full[200];
  uint64_t total = 0;
  unsigned t0 = k_ms(), fail = 0;
  memset(r, 0, sizeof(*r));
  r->hr = E_FAIL;
  if (!data || !zip_open(&z, data, size)) {
    strcpy(r->text, "pacote ilegivel (nao e um ZIP/MSIX)");
    goto out;
  }
  /* manifesto: identidade do pacote */
  name[0] = ver[0] = arch[0] = pub[0] = 0;
  while (zip_next(&z, &en)) {
    if (wstreq(en.name, "AppxManifest.xml")) {
      char* xml = (char*)zip_extract(&z, &en);
      if (xml) {
        xml[en.usize] = 0;
        xml_attr(xml, "<Identity", "Name", name, (int)sizeof(name));
        xml_attr(xml, "<Identity", "Version", ver, (int)sizeof(ver));
        xml_attr(xml, "<Identity", "ProcessorArchitecture", arch, (int)sizeof(arch));
        xml_attr(xml, "<Identity", "Publisher", pub, (int)sizeof(pub));
        k_free(xml);
      }
      break;
    }
  }
  if (!name[0] || !ver[0]) {
    strcpy(r->text, "AppxManifest.xml sem <Identity>");
    goto out;
  }
  xml_unescape(pub);
  {
    wchar16* wp16 = wdup8to16(pub);
    if (wp16) wpublisher_id(wp16, pid);
    else strcpy(pid, "0000000000000");
    k_free(wp16);
  }
  strcpy(full, name);
  strcat(full, "_");
  strcat(full, ver);
  strcat(full, "_");
  strcat(full, arch[0] ? arch : "neutral");
  strcat(full, "__");
  strcat(full, pid);
  {
    char rel[240];
    strcpy(rel, "APPS\\");
    strcat(rel, full);
    strncpy(r->dir, wine_dir(rel), sizeof(r->dir) - 1);
  }
  wlog("instalando pacote ", full);
  wlog("  em ", r->dir);
  /* todos os arquivos */
  zip_open(&z, data, size);
  while (zip_next(&z, &en)) {
    char out[400];
    uint8_t* buf;
    size_t o;
    const char* s;
    char* slash;
    if (en.is_dir) continue;
    strcpy(out, r->dir);
    o = strlen(out);
    out[o++] = '\\';
    for (s = en.name; *s && o < sizeof(out) - 1; s++) {
      /* nomes do MSIX vem com %20 etc. */
      if (*s == '%' && hexv(s[1]) >= 0 && hexv(s[2]) >= 0) {
        out[o++] = (char)(hexv(s[1]) * 16 + hexv(s[2]));
        s += 2;
      } else {
        out[o++] = *s == '/' ? '\\' : *s;
      }
    }
    out[o] = 0;
    if (o >= 255) {
      if (fail++ < 5) wlog("  caminho longo demais: ", en.name);
      continue;
    }
    slash = strrchr(out, '\\');
    if (slash) {
      *slash = 0;
      wensure_dir(out);
      *slash = '\\';
    }
    {
      unsigned ta = k_ms(), tb;
      buf = zip_extract(&z, &en);
      if (!buf) {
        if (fail++ < 5) wlog("  falhou ao descomprimir: ", en.name);
        continue;
      }
      tb = k_ms();
      if (k_fsave(out, (const char*)buf, (int)en.usize) < 0) {
        if (fail++ < 5) wlog("  falhou ao gravar: ", out);
      } else {
        r->files++;
        total += en.usize;
      }
      k_free(buf);
      if (en.usize >= (8u << 20) || r->files <= 3) {
        wlog("  arquivo ", en.name);
        wlogx("    MB ", en.usize >> 20);
        wlogx("    ms descomprimindo ", tb - ta);
        wlogx("    ms gravando ", k_ms() - tb);
      }
    }
    if (r->files && (r->files & 63) == 0) {
      wlogx("  arquivos gravados ", r->files);
      wlogx("  MB ", total >> 20);
      wlogx("  segundos ", (k_ms() - t0) / 1000);
    }
  }
  r->bytes_mb = (unsigned)(total >> 20);
  {
    char info[600], note[300];
    strcpy(note, r->dir);
    strcat(note, "\\INSTALL.TXT");
    strcpy(info, "Pacote: ");
    strcat(info, full);
    strcat(info, "\r\nPublicador: ");
    strncat(info, pub, 300);
    strcat(info, "\r\nOrigem: ");
    strncat(info, path, 200);
    strcat(info, "\r\nInstalado pelo WINE.DLL do SODOS (PackageManager.AddPackage).\r\n");
    k_fsave(note, info, (int)strlen(info));
  }
  wlogx("pacote instalado, arquivos ", r->files);
  wlogx("  MB ", r->bytes_mb);
  wlogx("  falhas ", fail);
  wlogx("  segundos ", (k_ms() - t0) / 1000);
  if (r->files && fail * 20 < r->files + 20) {
    r->hr = S_OK;
  } else {
    strcpy(r->text, "falha gravando os arquivos do pacote");
  }
out:
  if (tofree) k_free(tofree);
  if (r->hr != S_OK) wlog("instalacao do pacote falhou: ", r->text);
}

/* ---------- objetos WinRT ---------- */
/* IIterator<T> vazio: 6 Current, 7 HasCurrent, 8 MoveNext, 9 GetMany */
static long iter_handler(struct comobj* self, int slot, uintptr_t* a) {
  (void)self;
  switch (slot) {
    case 6: *(void**)a[0] = 0; return (long)0x8000000B; /* E_BOUNDS */
    case 7: *(uint8_t*)a[0] = 0; return S_OK;
    case 8: *(uint8_t*)a[0] = 0; return S_OK;
    case 9: *(DWORD*)a[2] = 0; return S_OK;
  }
  return E_NOTIMPL;
}
/* IIterable<T>: 6 First.  IVectorView<T>: 6 GetAt, 7 Size, 8 IndexOf, 9 GetMany */
static long iterable_handler(struct comobj* self, int slot, uintptr_t* a) {
  (void)self;
  if (slot == 6) {
    *(void**)a[0] = com_new("IIterator(vazio)", iter_handler, 0);
    return S_OK;
  }
  if (slot == 7) {
    *(DWORD*)a[0] = 0;
    return S_OK;
  }
  return E_NOTIMPL;
}

/* IDeploymentResult: 6 ErrorText, 7 ActivityId, 8 ExtendedErrorCode */
static long result_handler(struct comobj* self, int slot, uintptr_t* a) {
  struct pkg_result* r = (struct pkg_result*)self->data;
  switch (slot) {
    case 6: return whstring_from8(r->text, (void**)a[0]);
    case 7: memset((void*)a[0], 0, 16); return S_OK;
    case 8: *(long*)a[0] = r->hr; return S_OK;
    case 9: *(uint8_t*)a[0] = 1; return S_OK; /* IDeploymentResult2.IsRegistered */
  }
  return E_NOTIMPL;
}

/* Operacao assincrona ja concluida.
 * IAsyncOperationWithProgress: 6 put_Progress, 7 get_Progress, 8 put_Completed,
 *                              9 get_Completed, 10 GetResults
 * IAsyncInfo {00000036-...}:   6 Id, 7 Status, 8 ErrorCode, 9 Cancel, 10 Close */
static long asyncinfo_handler(struct comobj* self, int slot, uintptr_t* a) {
  struct pkg_result* r = (struct pkg_result*)self->data;
  switch (slot) {
    case 6: *(DWORD*)a[0] = 1; return S_OK;
    case 7: *(DWORD*)a[0] = r->hr == S_OK ? 1 : 3; return S_OK; /* Completed / Error */
    case 8: *(long*)a[0] = r->hr; return S_OK;
    case 9: case 10: return S_OK;
  }
  return E_NOTIMPL;
}
static long asyncop_handler(struct comobj* self, int slot, uintptr_t* a) {
  struct pkg_result* r = (struct pkg_result*)self->data;
  if (slot == 0) { /* QI */
    const DWORD* iid = (const DWORD*)a[0];
    if (iid[0] == 0x00000036u) {
      *(void**)a[1] = com_new("IAsyncInfo", asyncinfo_handler, r);
      return S_OK;
    }
    return E_NOTIMPL;
  }
  switch (slot) {
    case 6: return S_OK; /* put_Progress: nao ha progresso a relatar */
    case 7: *(void**)a[0] = 0; return S_OK;
    case 8: { /* put_Completed(handler): ja terminou, chama agora */
      struct comobj** h = (struct comobj**)a[0];
      typedef long (WINAPI * invoke_fn)(void*, void*, DWORD);
      if (h && *h) ((invoke_fn)((void**)*h)[3])(h, self, r->hr == S_OK ? 1 : 3);
      return S_OK;
    }
    case 9: *(void**)a[0] = 0; return S_OK;
    case 10:
      *(void**)a[0] = com_new("DeploymentResult", result_handler, r);
      return S_OK;
  }
  return E_NOTIMPL;
}

/* Uri: guarda o texto; IUriRuntimeClass 6 AbsoluteUri, 7 DisplayUri, 16 RawUri... */
static long uri_handler(struct comobj* self, int slot, uintptr_t* a) {
  if (slot == 6 || slot == 7 || slot == 16) return whstring_from8((const char*)self->data, (void**)a[0]);
  return E_NOTIMPL;
}
static long urifactory_handler(struct comobj* self, int slot, uintptr_t* a) {
  (void)self;
  if (slot == 6) { /* CreateUri(HSTRING, out) */
    char* s = whstring8((void*)a[0]);
    struct comobj* u = com_new("Windows.Foundation.Uri", uri_handler, s);
    if (wine_debug) wlog("CreateUri ", s ? s : "");
    *(void**)a[1] = u;
    return u ? S_OK : E_OUTOFMEMORY;
  }
  return E_NOTIMPL;
}

/* "file:///D:/WINE/TEMP/x.msix" ou "D:\..." -> caminho do SODOS */
static void uri_to_path(const char* uri, char* out, int max) {
  const char* s = uri;
  int o = 0;
  if (strncmp(s, "file:///", 8) == 0) s += 8;
  else if (strncmp(s, "file://", 7) == 0) s += 7;
  for (; *s && o < max - 1; s++) {
    if (*s == '%' && hexv(s[1]) >= 0 && hexv(s[2]) >= 0) {
      out[o++] = (char)(hexv(s[1]) * 16 + hexv(s[2]));
      s += 2;
    } else {
      out[o++] = *s == '/' ? '\\' : *s;
    }
  }
  out[o] = 0;
}

static long add_package(struct comobj* uri, void** out) {
  struct pkg_result* r = (struct pkg_result*)wzalloc(sizeof(*r));
  char path[300];
  if (!r) return E_OUTOFMEMORY;
  if (!uri || !uri->data) {
    r->hr = E_FAIL;
    strcpy(r->text, "sem URI do pacote");
  } else {
    uri_to_path((const char*)uri->data, path, (int)sizeof(path));
    install_msix(path, r);
  }
  *out = com_new("AsyncOperation(Deployment)", asyncop_handler, r);
  return S_OK;
}

/* PackageManager. O QI devolve uma "face" por interface, para os slots
 * dizerem de qual interface e o metodo (u[0] = 1o DWORD do IID). */
static long pm_handler(struct comobj* self, int slot, uintptr_t* a) {
  DWORD kind = (DWORD)self->u[0];
  if (slot == 0) {
    const DWORD* iid = (const DWORD*)a[0];
    struct comobj* f;
    /* IUnknown, IInspectable, IAgileObject: o proprio objeto; e a fabrica
     * (IActivationFactory) responde por ela mesma */
    if (iid[0] == 0 || iid[0] == 0xAF86E2E0u || iid[0] == 0x94EA2B94u || self->factory) return E_NOTIMPL;
    f = com_new("PackageManager", pm_handler, self->data);
    if (!f) return E_OUTOFMEMORY;
    f->u[0] = iid[0];
    *(void**)a[1] = f;
    return S_OK;
  }
  /* IPackageManager {9A7D4B65-...} (ou face desconhecida usada como tal) */
  if (kind == 0x9A7D4B65u || kind == 0) {
    switch (slot) {
      case 6:  /* AddPackageAsync(uri, deps, options, out) */
      case 7:  /* UpdatePackageAsync(uri, deps, options, out) */
      case 9:  /* StagePackageAsync(uri, deps, out) */
        return add_package((struct comobj*)a[0], (void**)(slot == 9 ? a[2] : a[3]));
      case 11: /* FindPackages(out) */
        *(void**)a[0] = com_new("IIterable<Package>(vazio)", iterable_handler, 0);
        return S_OK;
      case 12: /* FindPackagesByUserSecurityId(sid, out) */
        *(void**)a[1] = com_new("IIterable<Package>(vazio)", iterable_handler, 0);
        return S_OK;
      case 13: /* FindPackagesByNamePublisher(name, publisher, out) */
        *(void**)a[2] = com_new("IIterable<Package>(vazio)", iterable_handler, 0);
        return S_OK;
      case 14: /* FindPackagesByUserSecurityIdNamePublisher(sid, name, publisher, out) */
        *(void**)a[3] = com_new("IIterable<Package>(vazio)", iterable_handler, 0);
        return S_OK;
      case 19: /* FindPackagesByPackageFamilyName(family, out) */
        *(void**)a[1] = com_new("IIterable<Package>(vazio)", iterable_handler, 0);
        return S_OK;
      case 20: /* FindPackagesByUserSecurityIdPackageFamilyName(sid, family, out) */
        *(void**)a[2] = com_new("IIterable<Package>(vazio)", iterable_handler, 0);
        return S_OK;
    }
  }
  if (wine_debug) wlogx("PackageManager: interface (1o DWORD do IID) ", kind);
  return E_NOTIMPL;
}

/* Windows.Foundation.Metadata.ApiInformation (IApiInformationStatics): o
 * SODOS se apresenta como Windows 11 22H2 (build 22621, winui.c): contratos
 * ate a versao dessa build; tipo, metodo, evento e propriedade: "nao tem"
 * (o programa segue pelo caminho alternativo). O FrameworkUdk do WinUI 3
 * aborta se a pergunta falhar.
 * 6 IsTypePresent, 7 IsMethodPresent, 8 ..WithArity, 9 IsEventPresent,
 * 10 IsPropertyPresent, 11 IsReadOnlyPropertyPresent, 12 IsWriteable..,
 * 13 IsEnumNamedValuePresent, 14 IsApiContractPresentByMajor,
 * 15 IsApiContractPresentByMajorAndMinor */
static int contract_major(const char* name) {
  static const struct {
    const char* name;
    int major;
  } t[] = {{"Windows.Foundation.UniversalApiContract", 15},
           {"Windows.Foundation.FoundationContract", 4},
           {"Windows.Networking.Connectivity.WwanContract", 2},
           {0, 0}};
  int i;
  for (i = 0; t[i].name; i++)
    if (!strcmp(t[i].name, name)) return t[i].major;
  return 0;
}
static long apiinfo_handler(struct comobj* self, int slot, uintptr_t* a) {
  (void)self;
  if (slot >= 6 && slot <= 13) {
    /* o ultimo argumento e o boolean de saida: 6/9/10/11/12 (2 args),
     * 7/13 (3), 8 (4) */
    int outi = slot == 8 ? 3 : (slot == 7 || slot == 13) ? 2 : 1;
    if (a[outi]) *(uint8_t*)a[outi] = 0;
    return S_OK;
  }
  if (slot == 14 || slot == 15) {
    char* n = whstring8((void*)a[0]);
    int have = n ? contract_major(n) : 0;
    unsigned major = (unsigned)(a[1] & 0xFFFF);
    uint8_t* out = (uint8_t*)(slot == 14 ? a[2] : a[3]);
    if (out) *out = have > 0 && major <= (unsigned)have;
    if (wine_debug) wlog("ApiInformation: contrato ", n ? n : "?");
    k_free(n);
    return S_OK;
  }
  return E_NOTIMPL;
}

/* Windows.Security.Isolation.IsolatedWindowsEnvironmentHost (statics):
 * 6 get_IsReady(boolean*), 7 get_HostErrors(IVectorView**). O SODOS nao tem
 * ambiente isolado (Application Guard): "nao esta pronto", sem erros. O
 * ClickToRunSvc pergunta no fim da instalacao do Office (16/12/2026). */
static long isohost_handler(struct comobj* self, int slot, uintptr_t* a) {
  (void)self;
  if (slot == 6) {
    if (a[0]) *(uint8_t*)a[0] = 0;
    return S_OK;
  }
  if (slot == 7) {
    *(void**)a[0] = com_new("IVectorView(vazio)", iterable_handler, 0);
    return S_OK;
  }
  return E_NOTIMPL;
}

/* Windows.Devices.Enumeration.DeviceInformation: o SODOS nao lista
 * dispositivos pelo WinRT. CreateWatcher* devolve um DeviceWatcher que, no
 * Start, avisa EnumerationCompleted sem nenhum Added (e Stopped no Stop),
 * numa thread propria, como o Windows. Antes o slot 13 (CreateWatcher de
 * DeviceClass.VideoCapture) respondia E_NOTIMPL: o discord_voice.node ficava
 * esperando a lista, "Device enumeration timed out", e o watchdog da voz
 * reiniciava o Discord inteiro (16/12/2026).
 * IDeviceWatcher: 6/7 Added, 8/9 Updated, 10/11 Removed, 12/13
 * EnumerationCompleted, 14/15 Stopped (add_X(handler, token*), remove_X(token)),
 * 16 get_Status, 17 Start, 18 Stop. */
struct devwatch {
  volatile int status; /* 0 Created, 1 Started, 2 EnumerationCompleted, 4 Stopped */
  void* completed;
  void* stopped;
  int fire_stop;
};
typedef long(WINAPI* dw_invoke_fn)(void*, void*, void*);
typedef unsigned long(WINAPI* dw_ref_fn)(void*);
static DWORD WINAPI devwatch_fire(void* p) {
  struct comobj* w = (struct comobj*)p;
  struct devwatch* d = (struct devwatch*)w->data;
  void* h;
  if (d->fire_stop) {
    d->status = 4;
    h = d->stopped;
  } else {
    d->status = 2;
    h = d->completed;
  }
  if (h) ((dw_invoke_fn)(*(void***)h)[3])(h, w, 0);
  __sync_sub_and_fetch(&w->refs, 1);
  return 0;
}
static void devwatch_async(struct comobj* w, int stop) {
  typedef HANDLE(WINAPI * ct_fn)(void*, size_t, void*, void*, DWORD, DWORD*);
  typedef BOOL(WINAPI * ch_fn)(HANDLE);
  ct_fn ct = (ct_fn)builtin_lookup("CreateThread");
  ch_fn ch = (ch_fn)builtin_lookup("CloseHandle");
  HANDLE t;
  ((struct devwatch*)w->data)->fire_stop = stop;
  __sync_fetch_and_add(&w->refs, 1);
  t = ct ? ct(0, 0, (void*)devwatch_fire, w, 0, 0) : 0;
  if (!t) {
    devwatch_fire(w);
    return;
  }
  if (ch) ch(t);
}
static long devwatch_handler(struct comobj* self, int slot, uintptr_t* a) {
  struct devwatch* d = (struct devwatch*)self->data;
  if (slot == 0) return E_NOTIMPL; /* QI: o objeto generico */
  if (slot >= 6 && slot <= 15 && !(slot & 1)) { /* add_X(handler, token*) */
    void* h = (void*)a[0];
    if (!h) return (long)0x80070057u; /* E_INVALIDARG */
    ((dw_ref_fn)(*(void***)h)[1])(h);
    if (slot == 12) d->completed = h;
    if (slot == 14) d->stopped = h;
    if (a[1]) *(int64_t*)a[1] = slot; /* EventRegistrationToken */
    return S_OK;
  }
  if (slot >= 7 && slot <= 15) { /* remove_X(token) */
    if (slot == 13) d->completed = 0;
    if (slot == 15) d->stopped = 0;
    return S_OK;
  }
  switch (slot) {
    case 16:
      if (!a[0]) return E_POINTER;
      *(int*)a[0] = d->status;
      return S_OK;
    case 17: /* Start */
      if (d->status == 1 || d->status == 2) return (long)0x8000000Eu; /* E_ILLEGAL_METHOD_CALL */
      d->status = 1;
      devwatch_async(self, 0);
      return S_OK;
    case 18: /* Stop */
      if (d->status != 1 && d->status != 2) return (long)0x8000000Eu;
      d->status = 3;
      devwatch_async(self, 1);
      return S_OK;
  }
  return E_NOTIMPL;
}
/* IDeviceInformationStatics: 12 CreateWatcher(out), 13 (DeviceClass, out),
 * 14 (aqs, out), 15 (aqs, props, out) */
static long devinfo_handler(struct comobj* self, int slot, uintptr_t* a) {
  void** out;
  struct comobj* w;
  struct devwatch* d;
  (void)self;
  if (slot < 12 || slot > 15) return E_NOTIMPL;
  out = (void**)a[slot - 12];
  if (!out) return E_POINTER;
  d = (struct devwatch*)wzalloc(sizeof(*d));
  w = d ? com_new("Windows.Devices.Enumeration.DeviceWatcher", devwatch_handler, d) : 0;
  *out = w;
  if (wine_debug) wlogx("DeviceInformation: DeviceWatcher vazio, slot ", (uint64_t)slot);
  return w ? S_OK : E_OUTOFMEMORY;
}

com_handler pkg_handler_for(const char* cls) {
  if (wstreq(cls, "Windows.Devices.Enumeration.DeviceInformation")) return devinfo_handler;
  if (wstreq(cls, "Windows.Security.Isolation.IsolatedWindowsEnvironmentHost")) return isohost_handler;
  if (wstreq(cls, "Windows.Foundation.Metadata.ApiInformation")) return apiinfo_handler;
  if (wstreq(cls, "Windows.Management.Deployment.PackageManager")) return pm_handler;
  if (wstreq(cls, "Windows.Foundation.Uri")) return urifactory_handler;
  return 0;
}

/* i386 (winrt.c, com_argc): quantos argumentos depois do this tem o metodo
 * do slot, nas interfaces atendidas aqui; -1 = nao se sabe. No x64 nao se
 * usa (quem chama limpa a pilha). */
int pkg_argc_for(struct comobj* self, int slot) {
  com_handler h = self->handler;
  if (slot < 6) return -1; /* IUnknown/IInspectable: winrt.c */
  if (h == iterable_handler) return slot == 6 || slot == 7 ? 1 : slot == 8 ? 3 : slot == 9 ? 4 : -1;
  if (h == iter_handler) return slot <= 8 ? 1 : slot == 9 ? 3 : -1;
  if (h == result_handler) return slot <= 9 ? 1 : -1;
  if (h == asyncinfo_handler) return slot <= 8 ? 1 : slot <= 10 ? 0 : -1;
  if (h == asyncop_handler) return slot <= 10 ? 1 : -1;
  if (h == uri_handler) return 1; /* propriedades (get_X(out)) */
  if (h == isohost_handler) return slot <= 7 ? 1 : -1;
  if (h == devinfo_handler) return slot == 12 ? 1 : slot <= 14 ? 2 : slot == 15 ? 3 : -1;
  if (h == devwatch_handler) return slot <= 15 ? ((slot & 1) ? 1 : 2) : slot == 16 ? 1 : slot <= 18 ? 0 : -1;
  if (h == urifactory_handler) return slot == 6 ? 2 : slot == 7 ? 3 : -1;
  if (h == apiinfo_handler) {
    static const signed char n[] = {2, 3, 4, 2, 2, 2, 2, 3, 3, 4}; /* 6..15 */
    return slot <= 15 ? n[slot - 6] : -1;
  }
  if (h == pm_handler && (self->u[0] == 0x9A7D4B65u || self->u[0] == 0)) {
    /* IPackageManager: 6 Add(uri,deps,opts,out) 7 Update(4) 8 Remove(name,out)
     * 9 Stage(uri,deps,out) 10 Register(uri,deps,opts,out) 11 FindPackages(out)
     * 12 BySid(sid,out) 13 ByNamePublisher(3) 14 BySidNamePublisher(4)
     * 15 FindUsers(name,out) 16 SetPackageState(name,state) 17 FindPackage(name,out)
     * 18 CleanupForUser(name,sid,out) 19 ByFamily(family,out) 20 BySidFamily(3)
     * 21 FindPackageForUser(sid,name,out) */
    static const signed char n[] = {4, 4, 2, 3, 4, 1, 2, 3, 4, 2, 2, 2, 3, 2, 3, 3};
    return slot <= 21 ? n[slot - 6] : -1;
  }
  return -1;
}
