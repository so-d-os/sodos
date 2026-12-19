/*
 * wic.c - WindowsCodecs.dll (WIC) embutido, o mesmo para x64 e WINE32.
 *
 * O WPF do .NET Framework le toda imagem por aqui (PresentationCore chama os
 * *_Proxy do WindowsCodecs.dll; o wpfgfx pega a fabrica pelo
 * WICCreateImagingFactory_Proxy). Sem WIC de 32 bits o ZLauncher abria com a
 * janela preta (195 PNGs, "Erro do Windows 0." em cada um).
 *
 * O que tem:
 *   fabrica (IWICImagingFactory), IWICStream (memoria, IStream, arquivo),
 *   decodificadores PNG (o leitor do uimisc.c), BMP e ICO, quadros e bitmaps
 *   em memoria (Lock), conversor de formato, escala, recorte, rotacao,
 *   paleta, contexto de cor (sem perfil de verdade), informacoes de
 *   componente e de formato de pixel, e os *_Proxy.
 * O que nao tem: codificadores (salvar imagem), metadados, JPEG, GIF, TIFF.
 * Respondem com os erros do WIC que o WPF trata (UNSUPPORTEDOPERATION,
 * CODECNOTHUMBNAIL, COMPONENTNOTFOUND...).
 *
 * Os decodificadores entregam 32bppBGRA (com alfa) ou 32bppBGR: os dois que
 * o renderizador do WPF usa sem conversor.
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"

uint32_t* wpng_decode(const uint8_t* buf, size_t n, int* w, int* h); /* uimisc.c */
uint8_t* wstream_read_all(void* st, size_t* n);                       /* uimisc.c */
int gdi_bitmap_bgra(HANDLE bmp, uint8_t** out, int* w, int* h);       /* gdi.c */
const uint8_t* wfile_map(const char* path, uint64_t* size, void** tofree); /* file.c */

#define HR_OK 0L
#define HR_NOTIMPL ((long)0x80004001)
#define HR_NOINTERFACE ((long)0x80004002)
#define HR_POINTER ((long)0x80004003)
#define HR_FAIL ((long)0x80004005)
#define HR_OUTOFMEMORY ((long)0x8007000E)
#define HR_INVALIDARG ((long)0x80070057)
#define WERR_WRONGSTATE ((long)0x88982F04)
#define WERR_VALUEOUTOFRANGE ((long)0x88982F05)
#define WERR_NOTINITIALIZED ((long)0x88982F0C)
#define WERR_PROPERTYNOTFOUND ((long)0x88982F40)
#define WERR_CODECNOTHUMBNAIL ((long)0x88982F44)
#define WERR_PALETTEUNAVAILABLE ((long)0x88982F45)
#define WERR_COMPONENTNOTFOUND ((long)0x88982F50)
#define WERR_BADIMAGE ((long)0x88982F60)
#define WERR_FRAMEMISSING ((long)0x88982F62)
#define WERR_UNSUPPORTEDPIXELFORMAT ((long)0x88982F80)
#define WERR_UNSUPPORTEDOPERATION ((long)0x88982F81)
#define WERR_INSUFFICIENTBUFFER ((long)0x88982F8C)

typedef struct {
  uint32_t a;
  uint16_t b, c;
  uint8_t d[8];
} wguid;
typedef struct {
  int32_t x, y, w, h;
} wrect;
#define VT(p) (*(void***)(p))

static int geq(const void* x, const wguid* g) { return x && !memcmp(x, g, 16); }

/* ---------- GUIDs ---------- */
static const wguid IID_Unknown = {0, 0, 0, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}};
static const wguid IID_Factory = {0xec5ec8a9, 0xc395, 0x4314, {0x9c, 0x77, 0x54, 0xd7, 0xa9, 0x35, 0xff, 0x70}};
static const wguid IID_Source = {0x00000120, 0xa8f2, 0x4877, {0xba, 0x0a, 0xfd, 0x2b, 0x66, 0x45, 0xfb, 0x94}};
static const wguid IID_Bitmap = {0x00000121, 0xa8f2, 0x4877, {0xba, 0x0a, 0xfd, 0x2b, 0x66, 0x45, 0xfb, 0x94}};
static const wguid IID_Lock = {0x00000123, 0xa8f2, 0x4877, {0xba, 0x0a, 0xfd, 0x2b, 0x66, 0x45, 0xfb, 0x94}};
static const wguid IID_Converter = {0x00000301, 0xa8f2, 0x4877, {0xba, 0x0a, 0xfd, 0x2b, 0x66, 0x45, 0xfb, 0x94}};
static const wguid IID_Scaler = {0x00000302, 0xa8f2, 0x4877, {0xba, 0x0a, 0xfd, 0x2b, 0x66, 0x45, 0xfb, 0x94}};
static const wguid IID_Palette = {0x00000040, 0xa8f2, 0x4877, {0xba, 0x0a, 0xfd, 0x2b, 0x66, 0x45, 0xfb, 0x94}};
static const wguid IID_Clipper = {0xe4fbcf03, 0x223d, 0x4e81, {0x93, 0x33, 0xd6, 0x35, 0x55, 0x6d, 0xd1, 0xb5}};
static const wguid IID_FlipRotator = {0x5009834f, 0x2d6a, 0x41ce, {0x9e, 0x1b, 0x17, 0xc5, 0xaf, 0xf7, 0xa7, 0x82}};
static const wguid IID_Decoder = {0x9edde9e7, 0x8dee, 0x47ea, {0x99, 0xdf, 0xe6, 0xfa, 0xf2, 0xed, 0x44, 0xbf}};
static const wguid IID_FrameDecode = {0x3b16811b, 0x6a43, 0x4ec9, {0xa8, 0x13, 0x3d, 0x93, 0x0c, 0x13, 0xb9, 0x40}};
static const wguid IID_Stream = {0x135ff860, 0x22b7, 0x4ddf, {0xb0, 0xf6, 0x21, 0x8f, 0x4f, 0x29, 0x9a, 0x43}};
static const wguid IID_IStream = {0x0000000c, 0, 0, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}};
static const wguid IID_ISeqStream = {0x0c733a30, 0x2a1c, 0x11ce, {0xad, 0xe5, 0x00, 0xaa, 0x00, 0x44, 0x77, 0x3d}};
static const wguid IID_ComponentInfo = {0x23bc3f0a, 0x698b, 0x4357, {0x88, 0x6b, 0xf2, 0x4d, 0x50, 0x67, 0x13, 0x34}};
static const wguid IID_CodecInfo = {0xe87a44c4, 0xb76e, 0x4c47, {0x8b, 0x09, 0x29, 0x8e, 0xb1, 0x2a, 0x27, 0x14}};
static const wguid IID_DecoderInfo = {0xd8cd007f, 0xd08f, 0x4191, {0x9b, 0xfc, 0x23, 0x6e, 0xa7, 0xf0, 0xe4, 0xb5}};
static const wguid IID_PixelFormatInfo = {0xe8eda601, 0x3d48, 0x431a, {0xab, 0x44, 0x69, 0x05, 0x9b, 0xe8, 0x8b, 0xbe}};
static const wguid IID_PixelFormatInfo2 = {0xa9db33a2, 0xaf5f, 0x43c7, {0xb6, 0x79, 0x74, 0xf5, 0x98, 0x4b, 0x5a, 0xa4}};
static const wguid IID_ColorContext = {0x3c613a02, 0x34b2, 0x44ea, {0x9a, 0x7c, 0x45, 0xae, 0xa9, 0xc6, 0xfd, 0x6d}};
static const wguid IID_ColorTransform = {0xb66f034f, 0xd0e2, 0x40ab, {0xb4, 0x36, 0x6d, 0xe3, 0x9e, 0x32, 0x1a, 0x94}};

static const wguid CLSID_Factory1 = {0xcacaf262, 0x9370, 0x4615, {0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a}};
static const wguid CLSID_Factory2 = {0x317d06e8, 0x5f24, 0x433d, {0xbd, 0xf7, 0x79, 0xce, 0x68, 0xd8, 0xab, 0xc2}};
static const wguid VENDOR_MS = {0xf0e749ca, 0xedef, 0x4589, {0xa7, 0x3a, 0xee, 0x0e, 0x62, 0x6a, 0x2a, 0x2b}};

/* contêineres e decodificadores (PNG, BMP, ICO) */
static const wguid CF_PNG = {0x1b7cfaf4, 0x713f, 0x473c, {0xbb, 0xcd, 0x61, 0x37, 0x42, 0x5f, 0xae, 0xaf}};
static const wguid CF_BMP = {0x0af1d87e, 0xfcfe, 0x4188, {0xbd, 0xeb, 0xa7, 0x90, 0x64, 0x71, 0xcb, 0xe3}};
static const wguid CF_ICO = {0xa3a860c4, 0x338f, 0x4c17, {0x91, 0x9a, 0xfb, 0xa4, 0xb5, 0x62, 0x8f, 0x21}};
static const wguid CLSID_PNG = {0x389ea17b, 0x5078, 0x4cde, {0xb6, 0xef, 0x25, 0xc1, 0x51, 0x75, 0xc7, 0x51}};
static const wguid CLSID_PNG2 = {0xe018945b, 0xaa86, 0x4008, {0x9b, 0xd4, 0x67, 0x77, 0xa1, 0xe4, 0x0c, 0x11}};
static const wguid CLSID_BMP = {0x6b462062, 0x7cbf, 0x400d, {0x9f, 0xdb, 0x81, 0x3d, 0xd1, 0x0f, 0x27, 0x78}};
static const wguid CLSID_ICO = {0xc61bfcdf, 0x2e0f, 0x4aad, {0xa8, 0xd7, 0xe0, 0x6b, 0xaf, 0xeb, 0xcd, 0xfe}};

/* ---------- formatos de pixel ---------- */
#define PFB(x) {0x6fddc324, 0x4e03, 0x4bfe, {0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, x}}
enum {
  F_DONTCARE, F_I1, F_I2, F_I4, F_I8, F_BW, F_G2, F_G4, F_G8, F_555, F_565, F_G16, F_BGR24, F_RGB24,
  F_BGR32, F_BGRA, F_PBGRA, F_GF32, F_101010, F_RGB48, F_RGBA64, F_PRGBA64, F_RGBAF128, F_PRGBAF128,
  F_RGBF128, F_CMYK, F_RGBA, F_PRGBA, F_RGB32, NFMT
};
struct pf {
  wguid g;
  uint16_t bpp;
  uint8_t nch, alpha, numeric; /* numeric: 1 indexado, 2 inteiro, 5 float */
  const char* name;
};
static const struct pf pfs[NFMT] = {
    {PFB(0x00), 0, 0, 0, 0, "DontCare"},
    {PFB(0x01), 1, 1, 1, 1, "1bpp Indexed"},
    {PFB(0x02), 2, 1, 1, 1, "2bpp Indexed"},
    {PFB(0x03), 4, 1, 1, 1, "4bpp Indexed"},
    {PFB(0x04), 8, 1, 1, 1, "8bpp Indexed"},
    {PFB(0x05), 1, 1, 0, 2, "Black White"},
    {PFB(0x06), 2, 1, 0, 2, "2bpp Gray"},
    {PFB(0x07), 4, 1, 0, 2, "4bpp Gray"},
    {PFB(0x08), 8, 1, 0, 2, "8bpp Gray"},
    {PFB(0x09), 16, 3, 0, 2, "16bpp BGR555"},
    {PFB(0x0a), 16, 3, 0, 2, "16bpp BGR565"},
    {PFB(0x0b), 16, 1, 0, 2, "16bpp Gray"},
    {PFB(0x0c), 24, 3, 0, 2, "24bpp BGR"},
    {PFB(0x0d), 24, 3, 0, 2, "24bpp RGB"},
    {PFB(0x0e), 32, 3, 0, 2, "32bpp BGR"},
    {PFB(0x0f), 32, 4, 1, 2, "32bpp BGRA"},
    {PFB(0x10), 32, 4, 1, 2, "32bpp PBGRA"},
    {PFB(0x11), 32, 1, 0, 5, "32bpp Gray Float"},
    {PFB(0x14), 32, 3, 0, 2, "32bpp BGR101010"},
    {PFB(0x15), 48, 3, 0, 2, "48bpp RGB"},
    {PFB(0x16), 64, 4, 1, 2, "64bpp RGBA"},
    {PFB(0x17), 64, 4, 1, 2, "64bpp PRGBA"},
    {PFB(0x19), 128, 4, 1, 5, "128bpp RGBA Float"},
    {PFB(0x1a), 128, 4, 1, 5, "128bpp PRGBA Float"},
    {PFB(0x1b), 128, 3, 0, 5, "128bpp RGB Float"},
    {PFB(0x1c), 32, 4, 0, 2, "32bpp CMYK"},
    {{0xf5c7ad2d, 0x6a8d, 0x43dd, {0xa7, 0xa8, 0xa2, 0x99, 0x35, 0x26, 0x1a, 0xe9}}, 32, 4, 1, 2, "32bpp RGBA"},
    {{0x3cc4a650, 0xa527, 0x4d37, {0xa9, 0x16, 0x31, 0x42, 0xc7, 0xeb, 0xed, 0xba}}, 32, 4, 1, 2, "32bpp PRGBA"},
    {{0xd98c6b95, 0x3efe, 0x47d6, {0xbb, 0x25, 0xeb, 0x17, 0x48, 0xab, 0x0c, 0xf1}}, 32, 3, 0, 2, "32bpp RGB"},
};
static int fmt_of(const void* g) {
  int i;
  if (!g) return -1;
  for (i = 0; i < NFMT; i++)
    if (geq(g, &pfs[i].g)) return i;
  return -1;
}
static uint32_t row_bytes(int f, uint32_t w) { return (uint32_t)(((uint64_t)w * pfs[f].bpp + 7) / 8); }

static void log_guid(const char* what, const void* g) {
  static volatile int n;
  if (__sync_fetch_and_add(&n, 1) < 40) wlogx(what, g ? *(const uint32_t*)g : 0);
}

/* ---------- objeto com contagem ---------- */
struct hdr {
  void** vt;
  volatile int refs;
  void (*dtor)(void*);
};
static WINAPI DWORD o_addref(struct hdr* o) { return (DWORD)__sync_add_and_fetch(&o->refs, 1); }
static WINAPI DWORD o_release(struct hdr* o) {
  int r = __sync_sub_and_fetch(&o->refs, 1);
  if (r == 0 && o->dtor) o->dtor(o);
  return (DWORD)(r < 0 ? 0 : r);
}
static void* o_new(size_t sz, void** vt, void (*dtor)(void*)) {
  struct hdr* o = (struct hdr*)wzalloc(sz);
  if (!o) return 0;
  o->vt = vt;
  o->refs = 1;
  o->dtor = dtor;
  return o;
}
/* QI: IUnknown e a lista (terminada em 0) */
static long qi_list(void* self, const void* iid, void** out, const wguid* const* ok, const char* who) {
  int i;
  if (!out) return HR_POINTER;
  if (geq(iid, &IID_Unknown)) goto yes;
  for (i = 0; ok[i]; i++)
    if (geq(iid, ok[i])) goto yes;
  *out = 0;
  log_guid(who, iid);
  return HR_NOINTERFACE;
yes:
  *out = self;
  o_addref((struct hdr*)self);
  return HR_OK;
}

/* chamadas a objetos de fora (fonte, paleta, IStream) pela vtable */
static DWORD c_addref(void* p) { return ((DWORD(WINAPI*)(void*))VT(p)[1])(p); }
static DWORD c_release(void* p) { return ((DWORD(WINAPI*)(void*))VT(p)[2])(p); }
static long s_size(void* s, uint32_t* w, uint32_t* h) {
  return ((long(WINAPI*)(void*, uint32_t*, uint32_t*))VT(s)[3])(s, w, h);
}
static long s_fmt(void* s, wguid* g) { return ((long(WINAPI*)(void*, wguid*))VT(s)[4])(s, g); }
static long s_res(void* s, double* x, double* y) { return ((long(WINAPI*)(void*, double*, double*))VT(s)[5])(s, x, y); }
static long s_pal(void* s, void* pal) { return ((long(WINAPI*)(void*, void*))VT(s)[6])(s, pal); }
static long s_copy(void* s, const wrect* r, uint32_t stride, uint32_t size, uint8_t* buf) {
  return ((long(WINAPI*)(void*, const wrect*, uint32_t, uint32_t, uint8_t*))VT(s)[7])(s, r, stride, size, buf);
}
static long p_initcustom(void* p, const uint32_t* c, uint32_t n) {
  return ((long(WINAPI*)(void*, const uint32_t*, uint32_t))VT(p)[4])(p, c, n);
}
static long p_getcolors(void* p, uint32_t n, uint32_t* c, uint32_t* got) {
  return ((long(WINAPI*)(void*, uint32_t, uint32_t*, uint32_t*))VT(p)[9])(p, n, c, got);
}

/* texto para (cch, buf, actual) */
static long put_str(const char* s, uint32_t cch, wchar16* buf, uint32_t* actual) {
  uint32_t n = (uint32_t)strlen(s) + 1, i;
  if (!actual) return HR_INVALIDARG;
  *actual = n;
  if (!buf) return cch ? HR_INVALIDARG : HR_OK;
  if (cch < n) return WERR_INSUFFICIENTBUFFER;
  for (i = 0; i < n; i++) buf[i] = (wchar16)(uint8_t)s[i];
  return HR_OK;
}

/* ---------- paleta ---------- */
struct palette {
  struct hdr h;
  int type; /* WICBitmapPaletteType: 0 custom */
  uint32_t n;
  uint32_t c[256];
};
static struct palette* pal_new(void);
static WINAPI long pal_qi(void* o, const void* iid, void** out) {
  static const wguid* const ok[] = {&IID_Palette, 0};
  return qi_list(o, iid, out, ok, "WIC paleta: QI sem resposta ");
}
static void pal_fill_predef(struct palette* p, int type, int transp) {
  uint32_t i, n = 0, r, g, b;
  switch (type) {
    case 2: /* FixedBW */
      p->c[n++] = 0xFF000000u;
      p->c[n++] = 0xFFFFFFFFu;
      break;
    case 11: case 12: case 13: { /* FixedGray4/16/256 */
      uint32_t k = type == 11 ? 4 : type == 12 ? 16 : 256;
      for (i = 0; i < k; i++) {
        uint32_t v = i * 255 / (k - 1);
        p->c[n++] = 0xFF000000u | v << 16 | v << 8 | v;
      }
      break;
    }
    default: /* meio-tom e web: cubo de cores com os 16 do sistema antes */
      if (type == 3 || type == 4) { /* Halftone8/27: cubo 2x2x2 ou 3x3x3 */
        uint32_t k = type == 3 ? 2 : 3;
        for (b = 0; b < k; b++)
          for (g = 0; g < k; g++)
            for (r = 0; r < k; r++)
              p->c[n++] = 0xFF000000u | (r * 255 / (k - 1)) << 16 | (g * 255 / (k - 1)) << 8 | (b * 255 / (k - 1));
        if (type == 3) p->c[n++] = 0xFFC0C0C0u;
      } else {
        for (b = 0; b < 6; b++)
          for (g = 0; g < 6; g++)
            for (r = 0; r < 6; r++) p->c[n++] = 0xFF000000u | (r * 51) << 16 | (g * 51) << 8 | (b * 51);
        for (i = 0; n < 256 && i < 40; i++) {
          uint32_t v = (i + 1) * 255 / 41;
          p->c[n++] = 0xFF000000u | v << 16 | v << 8 | v;
        }
      }
      break;
  }
  if (transp && n < 256) p->c[n++] = 0;
  p->n = n;
  p->type = type;
}
static WINAPI long pal_initpredef(struct palette* p, int type, BOOL transp) {
  if (type < 1 || type > 13) return HR_INVALIDARG;
  pal_fill_predef(p, type, transp);
  return HR_OK;
}
static WINAPI long pal_initcustom(struct palette* p, const uint32_t* c, uint32_t n) {
  if (n > 256 || (n && !c)) return HR_INVALIDARG;
  if (n) memcpy(p->c, c, n * 4);
  p->n = n;
  p->type = 0;
  return HR_OK;
}
static WINAPI long pal_initfrombitmap(struct palette* p, void* src, uint32_t n, BOOL transp) {
  (void)src;
  if (n < 2 || n > 256) return HR_INVALIDARG;
  pal_fill_predef(p, 10, 0); /* web: sem quantizar de verdade */
  if (p->n > n) p->n = n;
  if (transp) p->c[p->n - 1] = 0;
  p->type = 0;
  return HR_OK;
}
static WINAPI long pal_initfrompal(struct palette* p, void* other) {
  uint32_t got = 0;
  if (!other) return HR_INVALIDARG;
  if (p_getcolors(other, 256, p->c, &got) < 0) return HR_FAIL;
  p->n = got;
  p->type = 0;
  return HR_OK;
}
static WINAPI long pal_gettype(struct palette* p, int* t) {
  if (!t) return HR_INVALIDARG;
  *t = p->type;
  return HR_OK;
}
static WINAPI long pal_count(struct palette* p, uint32_t* n) {
  if (!n) return HR_INVALIDARG;
  *n = p->n;
  return HR_OK;
}
static WINAPI long pal_colors(struct palette* p, uint32_t n, uint32_t* c, uint32_t* got) {
  uint32_t k;
  if (!c || !got) return HR_INVALIDARG;
  k = n < p->n ? n : p->n;
  memcpy(c, p->c, k * 4);
  *got = k;
  return HR_OK;
}
static WINAPI long pal_isbw(struct palette* p, BOOL* r) {
  if (!r) return HR_INVALIDARG;
  *r = p->type == 2;
  return HR_OK;
}
static WINAPI long pal_isgray(struct palette* p, BOOL* r) {
  uint32_t i;
  if (!r) return HR_INVALIDARG;
  *r = 1;
  for (i = 0; i < p->n; i++) {
    uint32_t c = p->c[i];
    if ((c & 255) != (c >> 8 & 255) || (c & 255) != (c >> 16 & 255)) *r = 0;
  }
  return HR_OK;
}
static WINAPI long pal_hasalpha(struct palette* p, BOOL* r) {
  uint32_t i;
  if (!r) return HR_INVALIDARG;
  *r = 0;
  for (i = 0; i < p->n; i++)
    if ((p->c[i] >> 24) != 255) *r = 1;
  return HR_OK;
}
static void* pal_vtbl[] = {(void*)pal_qi, (void*)o_addref, (void*)o_release, (void*)pal_initpredef,
                           (void*)pal_initcustom, (void*)pal_initfrombitmap, (void*)pal_initfrompal,
                           (void*)pal_gettype, (void*)pal_count, (void*)pal_colors, (void*)pal_isbw,
                           (void*)pal_isgray, (void*)pal_hasalpha};
static void o_free(void* o) { wheap_free(o); }
static struct palette* pal_new(void) {
  return (struct palette*)o_new(sizeof(struct palette), pal_vtbl, o_free);
}
/* cores da paleta de uma fonte (0 = sem paleta) */
static uint32_t src_palette(void* src, uint32_t* c) {
  struct palette* p = pal_new();
  uint32_t n = 0;
  if (!p) return 0;
  if (s_pal(src, p) >= 0) {
    n = p->n;
    memcpy(c, p->c, n * 4);
  }
  o_release(&p->h);
  return n;
}

/* ---------- conversao de pixels (via B,G,R,A sem pre-multiplicar) ---------- */
static inline uint32_t bgra(uint32_t b, uint32_t g, uint32_t r, uint32_t a) { return a << 24 | r << 16 | g << 8 | b; }
static inline uint32_t unpre(uint32_t c, uint32_t a) {
  uint32_t v;
  if (!a) return 0;
  v = (c * 255 + a / 2) / a;
  return v > 255 ? 255 : v;
}
static inline uint32_t pre(uint32_t c, uint32_t a) { return (c * a + 127) / 255; }
static inline uint32_t le16(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static inline uint32_t le32(const uint8_t* p) { return le16(p) | le16(p + 2) << 16; }

static int can_from(int f) { return f > F_DONTCARE && f != F_RGBAF128 && f != F_PRGBAF128 && f != F_RGBF128; }
/* 32bpp Gray Float: o WPF pede ao deixar um icone cinza (FormatConvertedBitmap
 * Gray32Float num botao desabilitado) e depois converte de volta para 32bpp
 * BGR/PBGRA na hora de desenhar; sem a ida o ZLauncher do Point Blank caia no
 * INSTALL e sem a volta caia depois do LOGIN ("Pixel format not supported",
 * 0x88982F80). */
static int can_to(int f) { return can_from(f) && f != F_101010 && f != F_CMYK; }
/* sRGB (0..255) -> linear (gama 1,0 do scRGB), aproximacao cubica */
static float gf_lin(uint32_t y) {
  float v = (float)y / 255.0f;
  return v * (v * (v * 0.305306011f + 0.682171111f) + 0.012522878f);
}
/* a volta: o nivel sRGB cujo linear fica mais perto (busca binaria, a ida e
 * crescente), para a ida e a volta darem o mesmo cinza */
static uint32_t gf_srgb(float l) {
  uint32_t lo = 0, hi = 255;
  if (!(l > 0.0f)) return 0; /* negativo ou NaN */
  if (l >= 1.0f) return 255;
  while (hi - lo > 1) {
    uint32_t m = (lo + hi) / 2;
    if (gf_lin(m) <= l) lo = m;
    else hi = m;
  }
  return l - gf_lin(lo) <= gf_lin(hi) - l ? lo : hi;
}
/* n pixels de s (comecando no bit 0) -> out */
static void row_to_bgra(int f, const uint8_t* s, uint32_t n, uint32_t* out, const uint32_t* pal, uint32_t npal) {
  uint32_t x;
  for (x = 0; x < n; x++) {
    uint32_t v, a;
    const uint8_t* p;
    switch (f) {
      case F_I1: case F_I2: case F_I4: case F_I8: {
        uint32_t bpp = pfs[f].bpp, bit = x * bpp;
        v = (uint32_t)(s[bit >> 3] >> (8 - bpp - (bit & 7))) & ((1u << bpp) - 1);
        out[x] = v < npal ? pal[v] : 0xFF000000u;
        break;
      }
      case F_BW: v = s[x >> 3] >> (7 - (x & 7)) & 1; out[x] = v ? 0xFFFFFFFFu : 0xFF000000u; break;
      case F_G2: v = (uint32_t)(s[x >> 2] >> (6 - 2 * (x & 3))) & 3; v *= 85; out[x] = bgra(v, v, v, 255); break;
      case F_G4: v = (uint32_t)(s[x >> 1] >> (4 - 4 * (x & 1))) & 15; v *= 17; out[x] = bgra(v, v, v, 255); break;
      case F_G8: v = s[x]; out[x] = bgra(v, v, v, 255); break;
      case F_G16: v = s[x * 2 + 1]; out[x] = bgra(v, v, v, 255); break;
      case F_GF32: {
        float l;
        memcpy(&l, s + x * 4, 4);
        v = gf_srgb(l);
        out[x] = bgra(v, v, v, 255);
        break;
      }
      case F_555: v = le16(s + x * 2); out[x] = bgra((v & 31) * 255 / 31, (v >> 5 & 31) * 255 / 31, (v >> 10 & 31) * 255 / 31, 255); break;
      case F_565: v = le16(s + x * 2); out[x] = bgra((v & 31) * 255 / 31, (v >> 5 & 63) * 255 / 63, (v >> 11 & 31) * 255 / 31, 255); break;
      case F_BGR24: p = s + x * 3; out[x] = bgra(p[0], p[1], p[2], 255); break;
      case F_RGB24: p = s + x * 3; out[x] = bgra(p[2], p[1], p[0], 255); break;
      case F_BGR32: p = s + x * 4; out[x] = bgra(p[0], p[1], p[2], 255); break;
      case F_BGRA: out[x] = le32(s + x * 4); break;
      case F_PBGRA: p = s + x * 4; a = p[3]; out[x] = bgra(unpre(p[0], a), unpre(p[1], a), unpre(p[2], a), a); break;
      case F_RGBA: p = s + x * 4; out[x] = bgra(p[2], p[1], p[0], p[3]); break;
      case F_PRGBA: p = s + x * 4; a = p[3]; out[x] = bgra(unpre(p[2], a), unpre(p[1], a), unpre(p[0], a), a); break;
      case F_RGB32: p = s + x * 4; out[x] = bgra(p[2], p[1], p[0], 255); break;
      case F_101010: v = le32(s + x * 4); out[x] = bgra((v & 1023) >> 2, (v >> 10 & 1023) >> 2, (v >> 20 & 1023) >> 2, 255); break;
      case F_RGB48: p = s + x * 6; out[x] = bgra(p[5], p[3], p[1], 255); break;
      case F_RGBA64: p = s + x * 8; out[x] = bgra(p[5], p[3], p[1], p[7]); break;
      case F_PRGBA64: p = s + x * 8; a = p[7]; out[x] = bgra(unpre(p[5], a), unpre(p[3], a), unpre(p[1], a), a); break;
      case F_CMYK: {
        uint32_t k;
        p = s + x * 4;
        k = 255 - p[3];
        out[x] = bgra((255 - p[2]) * k / 255, (255 - p[1]) * k / 255, (255 - p[0]) * k / 255, 255);
        break;
      }
      default: out[x] = 0; break;
    }
  }
}
static uint32_t nearest(const uint32_t* pal, uint32_t npal, uint32_t c) {
  uint32_t i, best = 0, bd = 0xFFFFFFFFu;
  for (i = 0; i < npal; i++) {
    int db = (int)(pal[i] & 255) - (int)(c & 255), dg = (int)(pal[i] >> 8 & 255) - (int)(c >> 8 & 255);
    int dr = (int)(pal[i] >> 16 & 255) - (int)(c >> 16 & 255), da = (int)(pal[i] >> 24) - (int)(c >> 24);
    uint32_t d = (uint32_t)(db * db + dg * dg + dr * dr + da * da);
    if (d < bd) {
      bd = d;
      best = i;
    }
  }
  return best;
}
static void row_from_bgra(int f, const uint32_t* in, uint32_t n, uint8_t* d, const uint32_t* pal, uint32_t npal) {
  uint32_t x;
  if (pfs[f].bpp < 8) memset(d, 0, row_bytes(f, n));
  for (x = 0; x < n; x++) {
    uint32_t c = in[x], b = c & 255, g = c >> 8 & 255, r = c >> 16 & 255, a = c >> 24;
    uint32_t y = (r * 299 + g * 587 + b * 114 + 500) / 1000;
    uint8_t* p;
    switch (f) {
      case F_I1: case F_I2: case F_I4: case F_I8: {
        uint32_t bpp = pfs[f].bpp, bit = x * bpp, v = npal ? nearest(pal, npal, c) : 0;
        d[bit >> 3] |= (uint8_t)(v << (8 - bpp - (bit & 7)));
        break;
      }
      case F_BW: if (y >= 128) d[x >> 3] |= (uint8_t)(0x80 >> (x & 7)); break;
      case F_G2: d[x >> 2] |= (uint8_t)((y >> 6) << (6 - 2 * (x & 3))); break;
      case F_G4: d[x >> 1] |= (uint8_t)((y >> 4) << (4 - 4 * (x & 1))); break;
      case F_G8: d[x] = (uint8_t)y; break;
      case F_GF32: {
        float l = gf_lin(y);
        memcpy(d + x * 4, &l, 4);
        break;
      }
      case F_G16: d[x * 2] = (uint8_t)y; d[x * 2 + 1] = (uint8_t)y; break;
      case F_555: { uint32_t v = (b >> 3) | (g >> 3) << 5 | (r >> 3) << 10; d[x * 2] = (uint8_t)v; d[x * 2 + 1] = (uint8_t)(v >> 8); break; }
      case F_565: { uint32_t v = (b >> 3) | (g >> 2) << 5 | (r >> 3) << 11; d[x * 2] = (uint8_t)v; d[x * 2 + 1] = (uint8_t)(v >> 8); break; }
      case F_BGR24: p = d + x * 3; p[0] = (uint8_t)b; p[1] = (uint8_t)g; p[2] = (uint8_t)r; break;
      case F_RGB24: p = d + x * 3; p[0] = (uint8_t)r; p[1] = (uint8_t)g; p[2] = (uint8_t)b; break;
      case F_BGR32: p = d + x * 4; p[0] = (uint8_t)b; p[1] = (uint8_t)g; p[2] = (uint8_t)r; p[3] = 255; break;
      case F_BGRA: p = d + x * 4; p[0] = (uint8_t)b; p[1] = (uint8_t)g; p[2] = (uint8_t)r; p[3] = (uint8_t)a; break;
      case F_PBGRA: p = d + x * 4; p[0] = (uint8_t)pre(b, a); p[1] = (uint8_t)pre(g, a); p[2] = (uint8_t)pre(r, a); p[3] = (uint8_t)a; break;
      case F_RGBA: p = d + x * 4; p[0] = (uint8_t)r; p[1] = (uint8_t)g; p[2] = (uint8_t)b; p[3] = (uint8_t)a; break;
      case F_PRGBA: p = d + x * 4; p[0] = (uint8_t)pre(r, a); p[1] = (uint8_t)pre(g, a); p[2] = (uint8_t)pre(b, a); p[3] = (uint8_t)a; break;
      case F_RGB32: p = d + x * 4; p[0] = (uint8_t)r; p[1] = (uint8_t)g; p[2] = (uint8_t)b; p[3] = 255; break;
      case F_RGB48: p = d + x * 6; p[0] = p[1] = (uint8_t)r; p[2] = p[3] = (uint8_t)g; p[4] = p[5] = (uint8_t)b; break;
      case F_RGBA64: case F_PRGBA64: {
        uint32_t rr = f == F_PRGBA64 ? pre(r, a) : r, gg = f == F_PRGBA64 ? pre(g, a) : g, bb = f == F_PRGBA64 ? pre(b, a) : b;
        p = d + x * 8;
        p[0] = p[1] = (uint8_t)rr; p[2] = p[3] = (uint8_t)gg; p[4] = p[5] = (uint8_t)bb; p[6] = p[7] = (uint8_t)a;
        break;
      }
      default: break;
    }
  }
}

/* copia um retangulo (bpp qualquer) de px/stride para buf */
static long copy_rect(const uint8_t* px, uint32_t pstride, int f, uint32_t w, uint32_t h, const wrect* rc,
                      uint32_t stride, uint32_t size, uint8_t* buf) {
  wrect r;
  uint32_t bpp = pfs[f].bpp, rb, y;
  if (rc) r = *rc;
  else {
    r.x = r.y = 0;
    r.w = (int32_t)w;
    r.h = (int32_t)h;
  }
  if (!buf) return HR_INVALIDARG;
  if (r.x < 0 || r.y < 0 || r.w < 0 || r.h < 0 || (uint32_t)r.x + (uint32_t)r.w > w || (uint32_t)r.y + (uint32_t)r.h > h)
    return HR_INVALIDARG;
  if (!r.w || !r.h) return HR_OK;
  rb = row_bytes(f, (uint32_t)r.w);
  if (stride < rb || (uint64_t)stride * (uint32_t)(r.h - 1) + rb > size) return HR_INVALIDARG;
  for (y = 0; y < (uint32_t)r.h; y++) {
    const uint8_t* s = px + (size_t)((uint32_t)r.y + y) * pstride;
    uint8_t* d = buf + (size_t)y * stride;
    uint64_t bit = (uint64_t)(uint32_t)r.x * bpp;
    if ((bit & 7) == 0) memcpy(d, s + (bit >> 3), rb);
    else { /* formatos de menos de 8 bits fora do byte */
      uint32_t k, sh = (uint32_t)(bit & 7);
      const uint8_t* q = s + (bit >> 3);
      for (k = 0; k < rb; k++)
        d[k] = (uint8_t)(q[k] << sh | ((bit >> 3) + k + 1 < pstride ? q[k + 1] >> (8 - sh) : 0));
    }
  }
  return HR_OK;
}

/* ---------- bitmap em memoria (IWICBitmap) e quadro decodificado ---------- */
struct wbmp {
  struct hdr h;
  uint32_t w, hgt, stride;
  int f;
  uint8_t* px;
  int own;     /* 1 = wheap_free no fim */
  void* view;  /* WICCreateBitmapFromSection: UnmapViewOfFile */
  double dx, dy;
  uint32_t npal;
  uint32_t pal[256];
};
static void bmp_dtor(void* o) {
  struct wbmp* b = (struct wbmp*)o;
  if (b->own && b->px) wheap_free(b->px);
  if (b->view) {
    typedef BOOL(WINAPI * um_fn)(void*);
    um_fn um = (um_fn)builtin_lookup("UnmapViewOfFile");
    if (um) um(b->view);
  }
  wheap_free(b);
}
static WINAPI long bmp_size(struct wbmp* b, uint32_t* w, uint32_t* h) {
  if (!w || !h) return HR_INVALIDARG;
  *w = b->w;
  *h = b->hgt;
  return HR_OK;
}
static WINAPI long bmp_fmt(struct wbmp* b, wguid* g) {
  if (!g) return HR_INVALIDARG;
  *g = pfs[b->f].g;
  return HR_OK;
}
static WINAPI long bmp_res(struct wbmp* b, double* x, double* y) {
  if (!x || !y) return HR_INVALIDARG;
  *x = b->dx;
  *y = b->dy;
  return HR_OK;
}
static WINAPI long bmp_copypal(struct wbmp* b, void* pal) {
  if (!pal) return HR_INVALIDARG;
  if (!b->npal) return WERR_PALETTEUNAVAILABLE;
  return p_initcustom(pal, b->pal, b->npal);
}
static WINAPI long bmp_copy(struct wbmp* b, const wrect* r, uint32_t stride, uint32_t size, uint8_t* buf) {
  return copy_rect(b->px, b->stride, b->f, b->w, b->hgt, r, stride, size, buf);
}
/* IWICBitmapLock */
struct wlock {
  struct hdr h;
  struct wbmp* b;
  wrect r;
};
static void lock_dtor(void* o) {
  struct wlock* l = (struct wlock*)o;
  o_release(&l->b->h);
  wheap_free(l);
}
static WINAPI long lock_qi(void* o, const void* iid, void** out) {
  static const wguid* const ok[] = {&IID_Lock, 0};
  return qi_list(o, iid, out, ok, "WIC lock: QI sem resposta ");
}
static WINAPI long lock_size(struct wlock* l, uint32_t* w, uint32_t* h) {
  if (!w || !h) return HR_INVALIDARG;
  *w = (uint32_t)l->r.w;
  *h = (uint32_t)l->r.h;
  return HR_OK;
}
static WINAPI long lock_stride(struct wlock* l, uint32_t* s) {
  if (!s) return HR_INVALIDARG;
  *s = l->b->stride;
  return HR_OK;
}
static WINAPI long lock_data(struct wlock* l, uint32_t* size, uint8_t** p) {
  struct wbmp* b = l->b;
  if (!size || !p) return HR_INVALIDARG;
  *p = b->px + (size_t)(uint32_t)l->r.y * b->stride + ((uint64_t)(uint32_t)l->r.x * pfs[b->f].bpp) / 8;
  *size = b->stride * (uint32_t)(l->r.h - 1) + row_bytes(b->f, (uint32_t)l->r.w);
  return HR_OK;
}
static WINAPI long lock_fmt(struct wlock* l, wguid* g) { return bmp_fmt(l->b, g); }
static void* lock_vtbl[] = {(void*)lock_qi, (void*)o_addref, (void*)o_release, (void*)lock_size,
                            (void*)lock_stride, (void*)lock_data, (void*)lock_fmt};
static WINAPI long bmp_lock(struct wbmp* b, const wrect* rc, DWORD flags, void** out) {
  struct wlock* l;
  (void)flags;
  if (!out) return HR_INVALIDARG;
  *out = 0;
  l = (struct wlock*)o_new(sizeof(struct wlock), lock_vtbl, lock_dtor);
  if (!l) return HR_OUTOFMEMORY;
  if (rc) {
    if (rc->x < 0 || rc->y < 0 || rc->w < 0 || rc->h < 0 || (uint32_t)(rc->x + rc->w) > b->w || (uint32_t)(rc->y + rc->h) > b->hgt) {
      wheap_free(l);
      return HR_INVALIDARG;
    }
    l->r = *rc;
  } else {
    l->r.w = (int32_t)b->w;
    l->r.h = (int32_t)b->hgt;
  }
  l->b = b;
  o_addref(&b->h);
  *out = l;
  return HR_OK;
}
static WINAPI long bmp_setpal(struct wbmp* b, void* pal) {
  uint32_t got = 0;
  if (!pal) return HR_INVALIDARG;
  if (p_getcolors(pal, 256, b->pal, &got) < 0) return HR_FAIL;
  b->npal = got;
  return HR_OK;
}
static WINAPI long bmp_setres(struct wbmp* b, double x, double y) {
  b->dx = x;
  b->dy = y;
  return HR_OK;
}
static WINAPI long bmp_qi(void* o, const void* iid, void** out) {
  static const wguid* const ok[] = {&IID_Source, &IID_Bitmap, 0};
  return qi_list(o, iid, out, ok, "WIC bitmap: QI sem resposta ");
}
static void* bmp_vtbl[] = {(void*)bmp_qi, (void*)o_addref, (void*)o_release, (void*)bmp_size, (void*)bmp_fmt,
                           (void*)bmp_res, (void*)bmp_copypal, (void*)bmp_copy, (void*)bmp_lock,
                           (void*)bmp_setpal, (void*)bmp_setres};
/* quadro (IWICBitmapFrameDecode): os mesmos pixels, sem metadados */
static WINAPI long frm_qi(void* o, const void* iid, void** out) {
  static const wguid* const ok[] = {&IID_Source, &IID_FrameDecode, 0};
  return qi_list(o, iid, out, ok, "WIC quadro: QI sem resposta ");
}
static WINAPI long frm_meta(void* o, void** out) {
  (void)o;
  if (out) *out = 0;
  return WERR_UNSUPPORTEDOPERATION;
}
static WINAPI long frm_ctx(void* o, uint32_t n, void** ctx, uint32_t* got) {
  (void)o;
  (void)n;
  (void)ctx;
  if (!got) return HR_INVALIDARG;
  *got = 0;
  return HR_OK;
}
static WINAPI long frm_thumb(void* o, void** out) {
  (void)o;
  if (out) *out = 0;
  return WERR_CODECNOTHUMBNAIL;
}
static void* frm_vtbl[] = {(void*)frm_qi, (void*)o_addref, (void*)o_release, (void*)bmp_size, (void*)bmp_fmt,
                           (void*)bmp_res, (void*)bmp_copypal, (void*)bmp_copy, (void*)frm_meta,
                           (void*)frm_ctx, (void*)frm_thumb};

/* bitmap novo; px = 0 aloca (zerado) */
static struct wbmp* bmp_new(uint32_t w, uint32_t h, int f, void** vt) {
  struct wbmp* b;
  uint64_t sz;
  if (f <= F_DONTCARE || !w || !h || w > 65536 || h > 65536) return 0;
  b = (struct wbmp*)o_new(sizeof(struct wbmp), vt, bmp_dtor);
  if (!b) return 0;
  b->w = w;
  b->hgt = h;
  b->f = f;
  b->stride = (row_bytes(f, w) + 3) & ~3u;
  b->dx = b->dy = 96.0;
  sz = (uint64_t)b->stride * h;
  if (sz > 0x40000000u || !(b->px = (uint8_t*)wheap_alloc((size_t)sz))) {
    wheap_free(b);
    return 0;
  }
  memset(b->px, 0, (size_t)sz);
  b->own = 1;
  return b;
}
/* copia uma fonte qualquer num bitmap (rect = 0: inteira) */
static long bmp_from_source(void* src, const wrect* rc, void** vt, struct wbmp** out) {
  uint32_t w, h;
  wguid g;
  int f;
  long hr;
  struct wbmp* b;
  wrect r;
  *out = 0;
  if (!src) return HR_INVALIDARG;
  if ((hr = s_size(src, &w, &h)) < 0 || (hr = s_fmt(src, &g)) < 0) return hr;
  f = fmt_of(&g);
  if (f <= F_DONTCARE) {
    log_guid("WIC: formato de pixel desconhecido ", &g);
    return WERR_UNSUPPORTEDPIXELFORMAT;
  }
  if (rc) {
    if (rc->x < 0 || rc->y < 0 || rc->w <= 0 || rc->h <= 0 || (uint32_t)(rc->x + rc->w) > w || (uint32_t)(rc->y + rc->h) > h)
      return HR_INVALIDARG;
    r = *rc;
  } else {
    r.x = r.y = 0;
    r.w = (int32_t)w;
    r.h = (int32_t)h;
  }
  b = bmp_new((uint32_t)r.w, (uint32_t)r.h, f, vt);
  if (!b) return HR_OUTOFMEMORY;
  hr = s_copy(src, &r, b->stride, b->stride * b->hgt, b->px);
  if (hr < 0) {
    o_release(&b->h);
    return hr;
  }
  s_res(src, &b->dx, &b->dy);
  if (pfs[f].numeric == 1) b->npal = src_palette(src, b->pal);
  *out = b;
  return HR_OK;
}

/* ---------- decodificacao: PNG, BMP (DIB), ICO ---------- */
static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static int mask_shift(uint32_t m, int* bits) {
  int s = 0, n = 0;
  if (!m) {
    *bits = 0;
    return 0;
  }
  while (!(m & 1)) {
    m >>= 1;
    s++;
  }
  while (m & 1) {
    m >>= 1;
    n++;
  }
  *bits = n;
  return s;
}
static uint32_t mask_get(uint32_t v, uint32_t m, int s, int n) {
  uint32_t x;
  if (!m || !n) return 0;
  x = (v & m) >> s;
  if (n >= 8) return x >> (n - 8);
  return n ? x * 255 / ((1u << n) - 1) : 0;
}
/* DIB (BITMAPINFOHEADER e parentes); bits = 0: logo depois da paleta.
 * ico = 1: altura dobrada e mascara AND depois dos pixels. */
static uint32_t* dib_decode(const uint8_t* d, size_t n, const uint8_t* bits, int ico, int* ow, int* oh, int* alpha,
                            double* dpix, double* dpiy) {
  uint32_t hs, comp = 0, used = 0, bpp, masks[4] = {0, 0, 0, 0}, pal[256], rb, x;
  int32_t w, h;
  int top = 0, y, psz = 4, any_a = 0, ms[4], mb[4], i;
  const uint8_t* pp;
  uint32_t* out;
  size_t npal = 0, need;
  if (n < 12) return 0;
  hs = le32(d);
  if (hs == 12) {
    w = (int32_t)le16(d + 4);
    h = (int32_t)(int16_t)le16(d + 6);
    bpp = le16(d + 10);
    psz = 3;
  } else if (hs >= 40 && n >= hs) {
    w = (int32_t)le32(d + 4);
    h = (int32_t)le32(d + 8);
    bpp = le16(d + 14);
    comp = le32(d + 16);
    used = le32(d + 32);
    if (dpix && le32(d + 24)) *dpix = le32(d + 24) * 0.0254;
    if (dpiy && le32(d + 28)) *dpiy = le32(d + 28) * 0.0254;
    if (comp == 3 || comp == 6) {
      const uint8_t* m = hs >= 52 ? d + 40 : d + hs;
      int k = comp == 6 || hs >= 56 ? 4 : 3;
      if ((size_t)(m - d) + (size_t)k * 4 > n) return 0;
      for (i = 0; i < k; i++) masks[i] = le32(m + i * 4);
      if (hs == 40) hs += (uint32_t)k * 4;
    }
  } else
    return 0;
  if (comp != 0 && comp != 3 && comp != 6) {
    static volatile int nl;
    if (__sync_fetch_and_add(&nl, 1) < 4) wlogx("WIC: BMP comprimido (RLE/JPEG/PNG) sem suporte, compressao ", comp);
    return 0;
  }
  if (ico) h /= 2;
  if (h < 0) {
    top = 1;
    h = -h;
  }
  if (w <= 0 || h <= 0 || w > 32768 || h > 32768) return 0;
  if (bpp != 1 && bpp != 2 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) return 0;
  if (bpp <= 8) {
    npal = used ? used : 1u << bpp;
    if (npal > 256) npal = 256;
  }
  pp = d + hs;
  if ((size_t)(pp - d) + npal * (size_t)psz > n) return 0;
  for (i = 0; i < (int)npal; i++) pal[i] = 0xFF000000u | (uint32_t)pp[i * psz + 2] << 16 | (uint32_t)pp[i * psz + 1] << 8 | pp[i * psz];
  if (!bits) bits = pp + npal * (size_t)psz;
  rb = ((uint32_t)w * bpp + 31) / 32 * 4;
  need = (size_t)rb * (size_t)h;
  if (bits < d || (size_t)(bits - d) + need > n) return 0;
  if (comp == 0 && bpp == 16) {
    masks[0] = 0x7C00;
    masks[1] = 0x3E0;
    masks[2] = 0x1F;
  }
  if (comp == 0 && bpp == 32) {
    masks[0] = 0xFF0000;
    masks[1] = 0xFF00;
    masks[2] = 0xFF;
    masks[3] = 0xFF000000u; /* alfa so vale se algum pixel o usa (ver abaixo) */
  }
  for (i = 0; i < 4; i++) ms[i] = mask_shift(masks[i], &mb[i]);
  out = (uint32_t*)wheap_alloc((size_t)w * (size_t)h * 4u);
  if (!out) return 0;
  for (y = 0; y < h; y++) {
    const uint8_t* s = bits + (size_t)(top ? y : h - 1 - y) * rb;
    uint32_t* o = out + (size_t)y * (size_t)w;
    for (x = 0; x < (uint32_t)w; x++) {
      uint32_t v;
      switch (bpp) {
        case 1: case 2: case 4: case 8: {
          uint32_t bit = x * bpp;
          v = (uint32_t)(s[bit >> 3] >> (8 - bpp - (bit & 7))) & ((1u << bpp) - 1);
          o[x] = v < npal ? pal[v] : 0xFF000000u;
          break;
        }
        case 24: o[x] = 0xFF000000u | (uint32_t)s[x * 3 + 2] << 16 | (uint32_t)s[x * 3 + 1] << 8 | s[x * 3]; break;
        default:
          v = bpp == 16 ? le16(s + x * 2) : le32(s + x * 4);
          o[x] = mask_get(v, masks[2], ms[2], mb[2]) | mask_get(v, masks[1], ms[1], mb[1]) << 8 |
                 mask_get(v, masks[0], ms[0], mb[0]) << 16 | (masks[3] ? mask_get(v, masks[3], ms[3], mb[3]) : 255u) << 24;
          if (masks[3] && (o[x] >> 24)) any_a = 1;
          break;
      }
    }
  }
  if (masks[3] && !any_a) /* 32 bits com o alfa todo zero: e opaco */
    for (i = 0; i < w * h; i++) out[i] |= 0xFF000000u;
  if (ico && !any_a) { /* mascara AND: 1 = transparente */
    uint32_t mrb = ((uint32_t)w + 31) / 32 * 4;
    const uint8_t* m = bits + need;
    if ((size_t)(m - d) + (size_t)mrb * (size_t)h <= n)
      for (y = 0; y < h; y++) {
        const uint8_t* s = m + (size_t)(top ? y : h - 1 - y) * mrb;
        for (x = 0; x < (uint32_t)w; x++)
          if (s[x >> 3] & (0x80 >> (x & 7))) out[(size_t)y * (size_t)w + x] = 0;
      }
    any_a = 1;
  }
  *ow = w;
  *oh = h;
  *alpha = any_a || (comp && masks[3]);
  return out;
}

enum { K_NONE, K_PNG, K_BMP, K_ICO };
static int sniff(const uint8_t* b, size_t n) {
  if (n >= 8 && b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G') return K_PNG;
  if (n >= 26 && b[0] == 'B' && b[1] == 'M') return K_BMP;
  if (n >= 22 && !b[0] && !b[1] && (b[2] == 1 || b[2] == 2) && !b[3] && le16(b + 4)) return K_ICO;
  return K_NONE;
}
/* PNG: alfa (tipo de cor 4/6 ou tRNS) e pHYs */
static int png_meta(const uint8_t* b, size_t n, double* dx, double* dy) {
  size_t p = 8;
  int alpha = 0;
  while (p + 12 <= n) {
    uint32_t len = be32(b + p);
    const uint8_t* t = b + p + 4;
    if (len > n - p - 12) break;
    if (!memcmp(t, "IHDR", 4) && len >= 13) alpha = t[4 + 9] == 4 || t[4 + 9] == 6;
    else if (!memcmp(t, "tRNS", 4)) alpha = 1;
    else if (!memcmp(t, "pHYs", 4) && len >= 9 && t[4 + 8] == 1) {
      uint32_t x = be32(t + 4), y = be32(t + 8);
      if (x && y) {
        *dx = x * 0.0254;
        *dy = y * 0.0254;
      }
    } else if (!memcmp(t, "IDAT", 4) || !memcmp(t, "IEND", 4))
      break;
    p += 12 + len;
  }
  return alpha;
}
/* quadro num bitmap 32bppBGRA/BGR */
static struct wbmp* frame_from(uint32_t* px, int w, int h, int alpha, double dx, double dy) {
  struct wbmp* b = (struct wbmp*)o_new(sizeof(struct wbmp), frm_vtbl, bmp_dtor);
  if (!b) {
    wheap_free(px);
    return 0;
  }
  b->w = (uint32_t)w;
  b->hgt = (uint32_t)h;
  b->f = alpha ? F_BGRA : F_BGR32;
  b->stride = (uint32_t)w * 4u;
  b->px = (uint8_t*)px;
  b->own = 1;
  b->dx = dx > 0.5 ? dx : 96.0;
  b->dy = dy > 0.5 ? dy : 96.0;
  return b;
}
static struct wbmp* decode_one(int kind, const uint8_t* d, size_t n, uint32_t index) {
  int w = 0, h = 0, alpha = 0;
  double dx = 96.0, dy = 96.0;
  uint32_t* px = 0;
  if (kind == K_PNG) {
    alpha = png_meta(d, n, &dx, &dy);
    px = wpng_decode(d, n, &w, &h);
  } else if (kind == K_BMP) {
    uint32_t off = le32(d + 10);
    if (off < n) px = dib_decode(d + 14, n - 14, d + off, 0, &w, &h, &alpha, &dx, &dy);
  } else if (kind == K_ICO) {
    const uint8_t* e = d + 6 + 16 * (size_t)index;
    uint32_t sz, off;
    if (index >= le16(d + 4) || (size_t)(e + 16 - d) > n) return 0;
    sz = le32(e + 8);
    off = le32(e + 12);
    if (off >= n) return 0;
    if (sz > n - off) sz = (uint32_t)(n - off);
    if (sniff(d + off, sz) == K_PNG) {
      png_meta(d + off, sz, &dx, &dy);
      px = wpng_decode(d + off, sz, &w, &h);
      alpha = 1;
      dx = dy = 96.0;
    } else
      px = dib_decode(d + off, sz, 0, 1, &w, &h, &alpha, 0, 0);
    alpha = 1; /* o WIC entrega o ICO sempre em 32bppBGRA */
  }
  if (!px) return 0;
  return frame_from(px, w, h, alpha, dx, dy);
}

/* ---------- informacao de componente: decodificadores e formatos ---------- */
struct cinfo {
  void** vt;
  int kind;          /* K_PNG/K_BMP/K_ICO, ou -1 = formato de pixel */
  const struct pf* f;
};
static const char* ci_name(const struct cinfo* c) {
  if (c->f) return c->f->name;
  return c->kind == K_PNG ? "PNG Decoder" : c->kind == K_BMP ? "BMP Decoder" : "ICO Decoder";
}
static const wguid* ci_clsid(const struct cinfo* c) {
  if (c->f) return &c->f->g;
  return c->kind == K_PNG ? &CLSID_PNG : c->kind == K_BMP ? &CLSID_BMP : &CLSID_ICO;
}
static const wguid* ci_container(int kind) { return kind == K_PNG ? &CF_PNG : kind == K_BMP ? &CF_BMP : &CF_ICO; }
static WINAPI long ci_qi(struct cinfo* o, const void* iid, void** out) {
  static const wguid* const okd[] = {&IID_ComponentInfo, &IID_CodecInfo, &IID_DecoderInfo, 0};
  static const wguid* const okp[] = {&IID_ComponentInfo, &IID_PixelFormatInfo, &IID_PixelFormatInfo2, 0};
  return qi_list(o, iid, out, o->f ? okp : okd, "WIC info: QI sem resposta ");
}
static WINAPI DWORD ci_ref(void* o) {
  (void)o;
  return 2;
}
static WINAPI long ci_type(struct cinfo* c, int* t) {
  if (!t) return HR_INVALIDARG;
  *t = c->f ? 0x20 : 1; /* WICPixelFormat, WICDecoder */
  return HR_OK;
}
static WINAPI long ci_clsid_m(struct cinfo* c, wguid* g) {
  if (!g) return HR_INVALIDARG;
  *g = *ci_clsid(c);
  return HR_OK;
}
static WINAPI long ci_signing(struct cinfo* c, DWORD* s) {
  (void)c;
  if (!s) return HR_INVALIDARG;
  *s = 1; /* WICComponentSigned */
  return HR_OK;
}
static WINAPI long ci_author(struct cinfo* c, uint32_t n, wchar16* b, uint32_t* got) {
  (void)c;
  return put_str("Microsoft", n, b, got);
}
static WINAPI long ci_vendor(struct cinfo* c, wguid* g) {
  (void)c;
  if (!g) return HR_INVALIDARG;
  *g = VENDOR_MS;
  return HR_OK;
}
static WINAPI long ci_version(struct cinfo* c, uint32_t n, wchar16* b, uint32_t* got) {
  (void)c;
  return put_str("1.0.0.0", n, b, got);
}
static WINAPI long ci_friendly(struct cinfo* c, uint32_t n, wchar16* b, uint32_t* got) {
  return put_str(ci_name(c), n, b, got);
}
/* codec */
static WINAPI long cd_container(struct cinfo* c, wguid* g) {
  if (!g) return HR_INVALIDARG;
  *g = *ci_container(c->kind);
  return HR_OK;
}
static WINAPI long cd_pixfmts(struct cinfo* c, uint32_t n, wguid* g, uint32_t* got) {
  (void)c;
  if (!got) return HR_INVALIDARG;
  *got = 2;
  if (!g) return HR_OK;
  if (n < 2) return WERR_INSUFFICIENTBUFFER;
  g[0] = pfs[F_BGRA].g;
  g[1] = pfs[F_BGR32].g;
  return HR_OK;
}
static WINAPI long cd_empty(struct cinfo* c, uint32_t n, wchar16* b, uint32_t* got) {
  (void)c;
  return put_str("", n, b, got);
}
static WINAPI long cd_mime(struct cinfo* c, uint32_t n, wchar16* b, uint32_t* got) {
  return put_str(c->kind == K_PNG ? "image/png" : c->kind == K_BMP ? "image/bmp" : "image/ico,image/x-icon", n, b, got);
}
static WINAPI long cd_ext(struct cinfo* c, uint32_t n, wchar16* b, uint32_t* got) {
  return put_str(c->kind == K_PNG ? ".png" : c->kind == K_BMP ? ".bmp,.dib,.rle" : ".ico,.icon", n, b, got);
}
static WINAPI long cd_anim(struct cinfo* c, BOOL* r) {
  (void)c;
  if (!r) return HR_INVALIDARG;
  *r = 0;
  return HR_OK;
}
static WINAPI long cd_lossless(struct cinfo* c, BOOL* r) {
  (void)c;
  if (!r) return HR_INVALIDARG;
  *r = 1;
  return HR_OK;
}
static WINAPI long cd_multi(struct cinfo* c, BOOL* r) {
  if (!r) return HR_INVALIDARG;
  *r = c->kind == K_ICO;
  return HR_OK;
}
static WINAPI long cd_matchmime(struct cinfo* c, const wchar16* m, BOOL* r) {
  char b[64];
  int i;
  if (!m || !r) return HR_INVALIDARG;
  for (i = 0; i < 63 && m[i]; i++) b[i] = (char)(m[i] >= 0x41 && m[i] <= 0x5A ? m[i] + 32 : m[i] < 128 ? m[i] : 0x3F);
  b[i] = 0;
  *r = (c->kind == K_PNG && !strcmp(b, "image/png")) || (c->kind == K_BMP && !strcmp(b, "image/bmp")) ||
       (c->kind == K_ICO && (!strcmp(b, "image/ico") || !strcmp(b, "image/x-icon")));
  return HR_OK;
}
static WINAPI long cd_patterns(struct cinfo* c, uint32_t n, void* p, uint32_t* cnt, uint32_t* bytes) {
  (void)c;
  (void)n;
  (void)p;
  if (cnt) *cnt = 0;
  if (bytes) *bytes = 0;
  return HR_OK;
}
static long dec_create(int kind, void** out);
static long stream_sniff(void* st);
static WINAPI long cd_matchpattern(struct cinfo* c, void* st, BOOL* r) {
  if (!st || !r) return HR_INVALIDARG;
  *r = stream_sniff(st) == c->kind;
  return HR_OK;
}
static WINAPI long cd_createinst(struct cinfo* c, void** out) { return dec_create(c->kind, out); }
/* formato de pixel */
static WINAPI long pi_guid(struct cinfo* c, wguid* g) {
  if (!g) return HR_INVALIDARG;
  *g = c->f->g;
  return HR_OK;
}
static WINAPI long pi_ctx(struct cinfo* c, void** out) {
  (void)c;
  if (out) *out = 0;
  return WERR_UNSUPPORTEDOPERATION;
}
static WINAPI long pi_bpp(struct cinfo* c, uint32_t* b) {
  if (!b) return HR_INVALIDARG;
  *b = c->f->bpp;
  return HR_OK;
}
static WINAPI long pi_nch(struct cinfo* c, uint32_t* n) {
  if (!n) return HR_INVALIDARG;
  *n = c->f->nch;
  return HR_OK;
}
static WINAPI long pi_mask(struct cinfo* c, uint32_t idx, uint32_t cb, uint8_t* buf, uint32_t* got) {
  const struct pf* f = c->f;
  uint32_t bytes = ((uint32_t)f->bpp + 7) / 8, start, width, i;
  if (!got || idx >= f->nch) return HR_INVALIDARG;
  *got = bytes;
  if (!buf) return HR_OK;
  if (cb < bytes) return HR_INVALIDARG;
  if (f == &pfs[F_555]) {
    start = idx * 5;
    width = 5;
  } else if (f == &pfs[F_565]) {
    start = idx == 0 ? 0 : idx == 1 ? 5 : 11;
    width = idx == 1 ? 6 : 5;
  } else if (f == &pfs[F_101010]) {
    start = idx * 10;
    width = 10;
  } else if (f->nch == 1) {
    start = 0;
    width = f->bpp;
  } else {
    width = f == &pfs[F_BGR32] || f == &pfs[F_RGB32] ? 8u : (uint32_t)f->bpp / f->nch;
    start = idx * width;
  }
  memset(buf, 0, bytes);
  for (i = start; i < start + width && i < (uint32_t)f->bpp; i++) buf[i >> 3] |= (uint8_t)(1u << (i & 7));
  return HR_OK;
}
static WINAPI long pi_transp(struct cinfo* c, BOOL* r) {
  if (!r) return HR_INVALIDARG;
  *r = c->f->alpha;
  return HR_OK;
}
static WINAPI long pi_numeric(struct cinfo* c, uint32_t* r) {
  if (!r) return HR_INVALIDARG;
  *r = c->f->numeric;
  return HR_OK;
}
static void* cid_vtbl[] = {(void*)ci_qi, (void*)ci_ref, (void*)ci_ref, (void*)ci_type, (void*)ci_clsid_m,
                           (void*)ci_signing, (void*)ci_author, (void*)ci_vendor, (void*)ci_version,
                           (void*)ci_version, (void*)ci_friendly, (void*)cd_container, (void*)cd_pixfmts,
                           (void*)ci_version, (void*)cd_empty, (void*)cd_empty, (void*)cd_mime, (void*)cd_ext,
                           (void*)cd_anim, (void*)cd_anim, (void*)cd_lossless, (void*)cd_multi,
                           (void*)cd_matchmime, (void*)cd_patterns, (void*)cd_matchpattern, (void*)cd_createinst};
static void* cip_vtbl[] = {(void*)ci_qi, (void*)ci_ref, (void*)ci_ref, (void*)ci_type, (void*)ci_clsid_m,
                           (void*)ci_signing, (void*)ci_author, (void*)ci_vendor, (void*)ci_version,
                           (void*)ci_version, (void*)ci_friendly, (void*)pi_guid, (void*)pi_ctx, (void*)pi_bpp,
                           (void*)pi_nch, (void*)pi_mask, (void*)pi_transp, (void*)pi_numeric};
static struct cinfo dec_infos[4] = {{cid_vtbl, K_NONE, 0}, {cid_vtbl, K_PNG, 0}, {cid_vtbl, K_BMP, 0}, {cid_vtbl, K_ICO, 0}};
static struct cinfo pf_infos[NFMT];
static struct cinfo* pf_info(int f) {
  struct cinfo* c = &pf_infos[f];
  c->vt = cip_vtbl;
  c->kind = -1;
  c->f = &pfs[f];
  return c;
}

/* ---------- decodificador ---------- */
struct dec {
  struct hdr h;
  int kind;
  uint8_t* data;
  size_t n;
  uint32_t nframes;
  struct wbmp* cache[16];
};
static void dec_dtor(void* o) {
  struct dec* d = (struct dec*)o;
  int i;
  for (i = 0; i < 16; i++)
    if (d->cache[i]) o_release(&d->cache[i]->h);
  if (d->data) wheap_free(d->data);
  wheap_free(d);
}
static WINAPI long dec_qi(void* o, const void* iid, void** out) {
  static const wguid* const ok[] = {&IID_Decoder, 0};
  return qi_list(o, iid, out, ok, "WIC decodificador: QI sem resposta ");
}
static long stream_sniff(void* st) {
  size_t n = 0;
  uint8_t* b = wstream_read_all(st, &n);
  int k;
  if (!b) return K_NONE;
  k = sniff(b, n);
  wheap_free(b);
  return k;
}
static WINAPI long dec_querycap(struct dec* d, void* st, DWORD* cap) {
  (void)d;
  if (!st || !cap) return HR_INVALIDARG;
  *cap = stream_sniff(st) != K_NONE ? 0x1 | 0x4 | 0x8 : 0; /* SameEncoder, CanDecodeAllImages, CanDecodeSomeImages */
  return HR_OK;
}
static void log_unknown(const uint8_t* b, size_t n) {
  static volatile int nl;
  char t[64];
  size_t i;
  static const char hx[] = "0123456789abcdef";
  if (__sync_fetch_and_add(&nl, 1) >= 8) return;
  for (i = 0; i < 8 && i < n; i++) {
    t[i * 3] = hx[b[i] >> 4];
    t[i * 3 + 1] = hx[b[i] & 15];
    t[i * 3 + 2] = ' ';
  }
  t[i * 3] = 0;
  wlog("WIC: imagem sem decodificador (so PNG, BMP e ICO), comeca com ", t);
}
static long dec_load(struct dec* d, uint8_t* b, size_t n) {
  int k = sniff(b, n);
  if (k == K_NONE || (d->kind != K_NONE && d->kind != k)) {
    log_unknown(b, n);
    wheap_free(b);
    return WERR_COMPONENTNOTFOUND;
  }
  if (d->data) wheap_free(d->data);
  d->kind = k;
  d->data = b;
  d->n = n;
  d->nframes = k == K_ICO ? le16(b + 4) : 1;
  if (d->nframes > 16) d->nframes = 16;
  return HR_OK;
}
static WINAPI long dec_init(struct dec* d, void* st, int opt) {
  size_t n = 0;
  uint8_t* b;
  (void)opt;
  if (!st) return HR_INVALIDARG;
  if (d->data) return WERR_WRONGSTATE;
  b = wstream_read_all(st, &n);
  if (!b) return HR_OUTOFMEMORY;
  return dec_load(d, b, n);
}
static WINAPI long dec_container(struct dec* d, wguid* g) {
  if (!g) return HR_INVALIDARG;
  if (d->kind == K_NONE) return WERR_NOTINITIALIZED;
  *g = *ci_container(d->kind);
  return HR_OK;
}
static WINAPI long dec_info(struct dec* d, void** out) {
  if (!out) return HR_INVALIDARG;
  if (d->kind == K_NONE) {
    *out = 0;
    return WERR_NOTINITIALIZED;
  }
  *out = &dec_infos[d->kind];
  return HR_OK;
}
static WINAPI long dec_copypal(struct dec* d, void* pal) {
  (void)d;
  (void)pal;
  return WERR_PALETTEUNAVAILABLE;
}
static WINAPI long dec_meta(struct dec* d, void** out) {
  (void)d;
  if (out) *out = 0;
  return WERR_UNSUPPORTEDOPERATION;
}
static WINAPI long dec_preview(struct dec* d, void** out) {
  (void)d;
  if (out) *out = 0;
  return WERR_UNSUPPORTEDOPERATION;
}
static WINAPI long dec_ctx(struct dec* d, uint32_t n, void** ctx, uint32_t* got) {
  (void)d;
  (void)n;
  (void)ctx;
  if (!got) return HR_INVALIDARG;
  *got = 0;
  return HR_OK;
}
static WINAPI long dec_thumb(struct dec* d, void** out) {
  (void)d;
  if (out) *out = 0;
  return WERR_CODECNOTHUMBNAIL;
}
static WINAPI long dec_count(struct dec* d, uint32_t* n) {
  if (!n) return HR_INVALIDARG;
  if (d->kind == K_NONE) return WERR_NOTINITIALIZED;
  *n = d->nframes;
  return HR_OK;
}
static WINAPI long dec_frame(struct dec* d, uint32_t i, void** out) {
  struct wbmp* f;
  if (!out) return HR_INVALIDARG;
  *out = 0;
  if (d->kind == K_NONE) return WERR_NOTINITIALIZED;
  if (i >= d->nframes) return HR_INVALIDARG;
  f = d->cache[i];
  if (!f) { /* quadro imutavel: decodifica uma vez e devolve o mesmo */
    f = decode_one(d->kind, d->data, d->n, i);
    if (!f) {
      static volatile int nl;
      if (__sync_fetch_and_add(&nl, 1) < 8) wlogx("WIC: imagem que nao consegui ler, bytes ", (uint64_t)d->n);
      return WERR_BADIMAGE;
    }
    if (!__sync_bool_compare_and_swap(&d->cache[i], 0, f)) {
      o_release(&f->h);
      f = d->cache[i];
    }
  }
  o_addref(&f->h);
  *out = f;
  return HR_OK;
}
static void* dec_vtbl[] = {(void*)dec_qi, (void*)o_addref, (void*)o_release, (void*)dec_querycap, (void*)dec_init,
                           (void*)dec_container, (void*)dec_info, (void*)dec_copypal, (void*)dec_meta,
                           (void*)dec_preview, (void*)dec_ctx, (void*)dec_thumb, (void*)dec_count, (void*)dec_frame};
static long dec_create(int kind, void** out) {
  struct dec* d;
  if (!out) return HR_INVALIDARG;
  d = (struct dec*)o_new(sizeof(struct dec), dec_vtbl, dec_dtor);
  *out = d;
  if (!d) return HR_OUTOFMEMORY;
  d->kind = kind;
  return HR_OK;
}
/* bytes ja lidos (arquivo, handle) */
static long dec_from_bytes(uint8_t* b, size_t n, void** out) {
  struct dec* d;
  long hr = dec_create(K_NONE, (void**)&d);
  *out = 0;
  if (hr < 0) {
    wheap_free(b);
    return hr;
  }
  hr = dec_load(d, b, n);
  if (hr < 0) {
    o_release(&d->h);
    return hr;
  }
  *out = d;
  return HR_OK;
}
static uint8_t* file_bytes(const wchar16* name, size_t* n) {
  char path[300];
  uint64_t sz = 0;
  void* tofree = 0;
  const uint8_t* m;
  uint8_t* b;
  if (!name || !wpath16(name, path, (int)sizeof(path))) return 0;
  m = wfile_map(path, &sz, &tofree);
  if (!m) return 0;
  b = (uint8_t*)wheap_alloc((size_t)sz + 1);
  if (b) memcpy(b, m, (size_t)sz);
  if (tofree) k_free(tofree);
  *n = (size_t)sz;
  return b;
}

/* ---------- fontes derivadas: conversor, escala, recorte, rotacao, cor ---------- */
enum { X_CONV, X_SCALE, X_CLIP, X_FLIP, X_COLOR };
struct xf {
  struct hdr h;
  int kind;
  void* src;
  int sf, df;          /* formato da fonte e o de saida */
  uint32_t sw, sh;     /* tamanho da fonte */
  uint32_t w, hgt;     /* tamanho de saida */
  wrect clip;
  int opt;             /* escala: modo; rotacao: opcoes */
  uint32_t npal, pal[256];   /* paleta da fonte (indexado) */
  uint32_t ndpal, dpal[256]; /* paleta de destino (conversor para indexado) */
  uint8_t* volatile cache;   /* escala/rotacao: fonte inteira (bytes ou BGRA) */
  uint32_t cstride;
  int cf;                     /* formato do cache */
};
static void xf_dtor(void* o) {
  struct xf* x = (struct xf*)o;
  if (x->src) c_release(x->src);
  if (x->cache) wheap_free(x->cache);
  wheap_free(x);
}
static WINAPI long xf_qi(struct xf* o, const void* iid, void** out) {
  static const wguid* const okc[] = {&IID_Source, &IID_Converter, 0};
  static const wguid* const oks[] = {&IID_Source, &IID_Scaler, 0};
  static const wguid* const okl[] = {&IID_Source, &IID_Clipper, 0};
  static const wguid* const okf[] = {&IID_Source, &IID_FlipRotator, 0};
  static const wguid* const okt[] = {&IID_Source, &IID_ColorTransform, 0};
  const wguid* const* t[] = {okc, oks, okl, okf, okt};
  return qi_list(o, iid, out, t[o->kind], "WIC transformacao: QI sem resposta ");
}
static WINAPI long xf_size(struct xf* x, uint32_t* w, uint32_t* h) {
  if (!w || !h) return HR_INVALIDARG;
  if (!x->src) return WERR_NOTINITIALIZED;
  *w = x->w;
  *h = x->hgt;
  return HR_OK;
}
static WINAPI long xf_fmt(struct xf* x, wguid* g) {
  if (!g) return HR_INVALIDARG;
  if (!x->src) return WERR_NOTINITIALIZED;
  *g = pfs[x->df].g;
  return HR_OK;
}
static WINAPI long xf_res(struct xf* x, double* dx, double* dy) {
  long hr;
  if (!dx || !dy) return HR_INVALIDARG;
  if (!x->src) return WERR_NOTINITIALIZED;
  hr = s_res(x->src, dx, dy);
  if (hr >= 0 && x->kind == X_FLIP && (x->opt & 1)) {
    double t = *dx;
    *dx = *dy;
    *dy = t;
  }
  return hr;
}
static WINAPI long xf_copypal(struct xf* x, void* pal) {
  if (!pal) return HR_INVALIDARG;
  if (!x->src) return WERR_NOTINITIALIZED;
  if (x->kind == X_CONV && pfs[x->df].numeric == 1 && x->ndpal) return p_initcustom(pal, x->dpal, x->ndpal);
  if (x->df == x->sf) return s_pal(x->src, pal);
  return WERR_PALETTEUNAVAILABLE;
}
/* fonte inteira em memoria (escala/rotacao): no formato dela se for de bytes
 * inteiros, senao em BGRA */
static long xf_cache(struct xf* x) {
  uint8_t *raw, *c;
  uint32_t rs, y;
  wrect r;
  long hr;
  int bytes = pfs[x->sf].bpp % 8 == 0;
  if (x->cache) return HR_OK;
  rs = (row_bytes(x->sf, x->sw) + 3) & ~3u;
  raw = (uint8_t*)wheap_alloc((size_t)rs * x->sh + 4);
  if (!raw) return HR_OUTOFMEMORY;
  r.x = r.y = 0;
  r.w = (int32_t)x->sw;
  r.h = (int32_t)x->sh;
  hr = s_copy(x->src, &r, rs, rs * x->sh, raw);
  if (hr < 0) {
    wheap_free(raw);
    return hr;
  }
  if (bytes) {
    c = raw;
    x->cstride = rs;
    x->cf = x->sf;
  } else {
    c = (uint8_t*)wheap_alloc((size_t)x->sw * x->sh * 4 + 4);
    if (!c) {
      wheap_free(raw);
      return HR_OUTOFMEMORY;
    }
    for (y = 0; y < x->sh; y++) row_to_bgra(x->sf, raw + (size_t)y * rs, x->sw, (uint32_t*)(c + (size_t)y * x->sw * 4), x->pal, x->npal);
    wheap_free(raw);
    x->cstride = x->sw * 4;
    x->cf = F_BGRA;
  }
  if (!__sync_bool_compare_and_swap(&x->cache, 0, c)) wheap_free(c);
  return HR_OK;
}
static const uint8_t* cpx(struct xf* x, uint32_t sx, uint32_t sy) {
  return x->cache + (size_t)sy * x->cstride + (size_t)sx * (pfs[x->cf].bpp / 8);
}
/* um pixel de saida da escala, em bytes do formato do cache */
static void scale_px(struct xf* x, uint32_t dx, uint32_t dy, uint8_t* out) {
  uint32_t bp = pfs[x->cf].bpp / 8, k;
  uint64_t x0 = (uint64_t)dx * x->sw / x->w, x1 = ((uint64_t)dx + 1) * x->sw / x->w;
  uint64_t y0 = (uint64_t)dy * x->sh / x->hgt, y1 = ((uint64_t)dy + 1) * x->sh / x->hgt;
  if (x->opt == 0 || bp != 4 || (x1 <= x0 + 1 && y1 <= y0 + 1)) { /* vizinho mais proximo */
    uint32_t sx = (uint32_t)(((uint64_t)dx * 2 + 1) * x->sw / (x->w * 2ull)), sy = (uint32_t)(((uint64_t)dy * 2 + 1) * x->sh / (x->hgt * 2ull));
    if (sx >= x->sw) sx = x->sw - 1;
    if (sy >= x->sh) sy = x->sh - 1;
    memcpy(out, cpx(x, sx, sy), bp);
    return;
  }
  { /* reducao: media da area (alfa pesa, como o Fant) */
    uint64_t acc[4] = {0, 0, 0, 0}, cnt = 0, sa = 0;
    uint64_t xx, yy;
    int prem = x->cf == F_PBGRA || x->cf == F_PRGBA, has_a = pfs[x->cf].alpha;
    if (x1 <= x0) x1 = x0 + 1;
    if (y1 <= y0) y1 = y0 + 1;
    for (yy = y0; yy < y1; yy++)
      for (xx = x0; xx < x1; xx++) {
        const uint8_t* p = cpx(x, (uint32_t)xx, (uint32_t)yy);
        uint32_t a = p[3], wgt = (has_a && !prem) ? a : 1;
        for (k = 0; k < 3; k++) acc[k] += (uint64_t)p[k] * wgt;
        acc[3] += a;
        sa += wgt;
        cnt++;
      }
    for (k = 0; k < 3; k++) out[k] = (uint8_t)(sa ? acc[k] / sa : 0);
    out[3] = (uint8_t)(acc[3] / cnt);
    if (!has_a) for (k = 0; k < 3; k++) out[k] = (uint8_t)(acc[k] / cnt);
  }
}
static void flip_src(struct xf* x, uint32_t dx, uint32_t dy, uint32_t* sx, uint32_t* sy) {
  int rot = x->opt & 3;
  uint32_t a = dx, b = dy;
  /* saida = fonte girada no sentido horario; depois os espelhos (na saida) */
  if (x->opt & 8) a = x->w - 1 - a;      /* FlipHorizontal */
  if (x->opt & 16) b = x->hgt - 1 - b;   /* FlipVertical */
  switch (rot) {
    case 0: *sx = a; *sy = b; break;
    case 1: *sx = b; *sy = x->sh - 1 - a; break;          /* 90 */
    case 2: *sx = x->sw - 1 - a; *sy = x->sh - 1 - b; break; /* 180 */
    default: *sx = x->sw - 1 - b; *sy = a; break;         /* 270 */
  }
}
static WINAPI long xf_copy(struct xf* x, const wrect* rc, uint32_t stride, uint32_t size, uint8_t* buf) {
  wrect r;
  uint32_t y, rb;
  long hr;
  if (!x->src) return WERR_NOTINITIALIZED;
  if (rc) r = *rc;
  else {
    r.x = r.y = 0;
    r.w = (int32_t)x->w;
    r.h = (int32_t)x->hgt;
  }
  if (!buf || r.x < 0 || r.y < 0 || r.w < 0 || r.h < 0 || (uint32_t)(r.x + r.w) > x->w || (uint32_t)(r.y + r.h) > x->hgt)
    return HR_INVALIDARG;
  if (!r.w || !r.h) return HR_OK;
  rb = row_bytes(x->df, (uint32_t)r.w);
  if (stride < rb || (uint64_t)stride * (uint32_t)(r.h - 1) + rb > size) return HR_INVALIDARG;
  if (x->kind == X_CLIP) {
    r.x += x->clip.x;
    r.y += x->clip.y;
    return s_copy(x->src, &r, stride, size, buf);
  }
  if ((x->kind == X_CONV || x->kind == X_COLOR) && x->sf == x->df) return s_copy(x->src, &r, stride, size, buf);
  if (x->kind == X_CONV || x->kind == X_COLOR) { /* linha a linha pela fonte */
    uint32_t srs = row_bytes(x->sf, (uint32_t)r.w) + 8;
    uint8_t* tmp = (uint8_t*)wheap_alloc(srs + (size_t)r.w * 4 + 8);
    uint32_t* mid;
    if (!tmp) return HR_OUTOFMEMORY;
    mid = (uint32_t*)(tmp + ((srs + 3) & ~3u));
    for (y = 0; y < (uint32_t)r.h; y++) {
      wrect l = {r.x, r.y + (int32_t)y, r.w, 1};
      hr = s_copy(x->src, &l, srs, srs, tmp);
      if (hr < 0) {
        wheap_free(tmp);
        return hr;
      }
      row_to_bgra(x->sf, tmp, (uint32_t)r.w, mid, x->pal, x->npal);
      row_from_bgra(x->df, mid, (uint32_t)r.w, buf + (size_t)y * stride, x->dpal, x->ndpal);
    }
    wheap_free(tmp);
    return HR_OK;
  }
  /* escala e rotacao: pela fonte inteira */
  hr = xf_cache(x);
  if (hr < 0) return hr;
  {
    uint32_t bp = pfs[x->cf].bpp / 8, xx;
    for (y = 0; y < (uint32_t)r.h; y++) {
      uint8_t* d = buf + (size_t)y * stride;
      for (xx = 0; xx < (uint32_t)r.w; xx++) {
        uint32_t ox = (uint32_t)r.x + xx, oy = (uint32_t)r.y + y;
        if (x->kind == X_SCALE) scale_px(x, ox, oy, d + (size_t)xx * bp);
        else {
          uint32_t sx, sy;
          flip_src(x, ox, oy, &sx, &sy);
          memcpy(d + (size_t)xx * bp, cpx(x, sx, sy), bp);
        }
      }
    }
  }
  return HR_OK;
}
/* liga a fonte (conta a referencia) e le tamanho e formato */
static long xf_bind(struct xf* x, void* src) {
  wguid g;
  long hr;
  if (!src) return HR_INVALIDARG;
  if (x->src) return WERR_WRONGSTATE;
  if ((hr = s_size(src, &x->sw, &x->sh)) < 0 || (hr = s_fmt(src, &g)) < 0) return hr;
  x->sf = fmt_of(&g);
  if (x->sf <= F_DONTCARE) {
    log_guid("WIC: fonte com formato de pixel desconhecido ", &g);
    return WERR_UNSUPPORTEDPIXELFORMAT;
  }
  if (pfs[x->sf].numeric == 1) x->npal = src_palette(src, x->pal);
  c_addref(src);
  x->src = src;
  x->w = x->sw;
  x->hgt = x->sh;
  x->df = x->sf;
  return HR_OK;
}
static WINAPI long conv_init(struct xf* x, void* src, const wguid* dst, int dither, void* pal, double alpha, int paltype) {
  int df = fmt_of(dst);
  long hr;
  (void)dither;
  (void)alpha;
  if (!dst) return HR_INVALIDARG;
  if (df <= F_DONTCARE) {
    log_guid("WIC: conversao para formato desconhecido ", dst);
    return WERR_UNSUPPORTEDPIXELFORMAT;
  }
  hr = xf_bind(x, src);
  if (hr < 0) return hr;
  if (x->sf != df && (!can_from(x->sf) || !can_to(df))) {
    static volatile int nl;
    if (__sync_fetch_and_add(&nl, 1) < 8) {
      wlog("WIC: conversao sem suporte de ", pfs[x->sf].name);
      wlog("WIC:   para ", pfs[df].name);
    }
    c_release(x->src);
    x->src = 0;
    return WERR_UNSUPPORTEDPIXELFORMAT;
  }
  x->df = df;
  if (pfs[df].numeric == 1) {
    uint32_t got = 0;
    if (pal && p_getcolors(pal, 256, x->dpal, &got) >= 0) x->ndpal = got;
    else {
      struct palette p;
      pal_fill_predef(&p, paltype > 0 && paltype <= 13 ? paltype : 10, 0);
      memcpy(x->dpal, p.c, p.n * 4);
      x->ndpal = p.n;
    }
  }
  return HR_OK;
}
static WINAPI long conv_can(struct xf* x, const wguid* s, const wguid* d, BOOL* r) {
  int a = fmt_of(s), b = fmt_of(d);
  (void)x;
  if (!r) return HR_INVALIDARG;
  *r = a > 0 && b > 0 && (a == b || (can_from(a) && can_to(b)));
  return HR_OK;
}
static WINAPI long scale_init(struct xf* x, void* src, uint32_t w, uint32_t h, int mode) {
  long hr;
  if (!w || !h) return HR_INVALIDARG;
  hr = xf_bind(x, src);
  if (hr < 0) return hr;
  x->w = w;
  x->hgt = h;
  x->opt = mode;
  if (pfs[x->sf].bpp % 8) x->df = F_BGRA; /* o cache fica em BGRA */
  return HR_OK;
}
static WINAPI long clip_init(struct xf* x, void* src, const wrect* r) {
  long hr;
  if (!r) return HR_INVALIDARG;
  hr = xf_bind(x, src);
  if (hr < 0) return hr;
  if (r->x < 0 || r->y < 0 || r->w <= 0 || r->h <= 0 || (uint32_t)(r->x + r->w) > x->sw || (uint32_t)(r->y + r->h) > x->sh) {
    c_release(x->src);
    x->src = 0;
    return HR_INVALIDARG;
  }
  x->clip = *r;
  x->w = (uint32_t)r->w;
  x->hgt = (uint32_t)r->h;
  return HR_OK;
}
static WINAPI long flip_init(struct xf* x, void* src, int opt) {
  long hr = xf_bind(x, src);
  if (hr < 0) return hr;
  x->opt = opt;
  if (opt & 1) { /* 90 ou 270 */
    x->w = x->sh;
    x->hgt = x->sw;
  }
  if (pfs[x->sf].bpp % 8) x->df = F_BGRA;
  return HR_OK;
}
static WINAPI long color_init(struct xf* x, void* src, void* cs, void* cd, const wguid* dst) {
  (void)cs;
  (void)cd;
  return conv_init(x, src, dst, 0, 0, 0.0, 0);
}
#define XF_BASE (void*)xf_qi, (void*)o_addref, (void*)o_release, (void*)xf_size, (void*)xf_fmt, (void*)xf_res, \
                (void*)xf_copypal, (void*)xf_copy
static void* conv_vtbl[] = {XF_BASE, (void*)conv_init, (void*)conv_can};
static void* scale_vtbl[] = {XF_BASE, (void*)scale_init};
static void* clip_vtbl[] = {XF_BASE, (void*)clip_init};
static void* flip_vtbl[] = {XF_BASE, (void*)flip_init};
static void* color_vtbl[] = {XF_BASE, (void*)color_init};
static long xf_create(int kind, void** out) {
  static void** const vts[] = {conv_vtbl, scale_vtbl, clip_vtbl, flip_vtbl, color_vtbl};
  struct xf* x;
  if (!out) return HR_INVALIDARG;
  x = (struct xf*)o_new(sizeof(struct xf), vts[kind], xf_dtor);
  *out = x;
  if (!x) return HR_OUTOFMEMORY;
  x->kind = kind;
  return HR_OK;
}

/* ---------- contexto de cor ---------- */
struct cctx {
  struct hdr h;
  int type; /* 0 sem iniciar, 1 perfil, 2 espaco de cor EXIF */
  uint32_t exif;
  uint8_t* prof;
  uint32_t nprof;
};
static void cctx_dtor(void* o) {
  struct cctx* c = (struct cctx*)o;
  if (c->prof) wheap_free(c->prof);
  wheap_free(c);
}
static WINAPI long cctx_qi(void* o, const void* iid, void** out) {
  static const wguid* const ok[] = {&IID_ColorContext, 0};
  return qi_list(o, iid, out, ok, "WIC contexto de cor: QI sem resposta ");
}
static WINAPI long cctx_mem(struct cctx* c, const uint8_t* b, uint32_t n) {
  if (!b || !n) return HR_INVALIDARG;
  if (c->type) return WERR_WRONGSTATE;
  c->prof = (uint8_t*)wheap_alloc(n);
  if (!c->prof) return HR_OUTOFMEMORY;
  memcpy(c->prof, b, n);
  c->nprof = n;
  c->type = 1;
  return HR_OK;
}
static WINAPI long cctx_file(struct cctx* c, const wchar16* name) {
  size_t n = 0;
  uint8_t* b = file_bytes(name, &n);
  long hr;
  if (!b) return (long)0x80070002;
  hr = cctx_mem(c, b, (uint32_t)n);
  wheap_free(b);
  return hr;
}
static WINAPI long cctx_exif(struct cctx* c, uint32_t v) {
  if (c->type) return WERR_WRONGSTATE;
  c->exif = v;
  c->type = 2;
  return HR_OK;
}
static WINAPI long cctx_type(struct cctx* c, int* t) {
  if (!t) return HR_INVALIDARG;
  *t = c->type;
  return HR_OK;
}
static WINAPI long cctx_bytes(struct cctx* c, uint32_t n, uint8_t* b, uint32_t* got) {
  if (!got) return HR_INVALIDARG;
  if (c->type != 1) return WERR_NOTINITIALIZED;
  *got = c->nprof;
  if (b) {
    if (n < c->nprof) return WERR_INSUFFICIENTBUFFER;
    memcpy(b, c->prof, c->nprof);
  }
  return HR_OK;
}
static WINAPI long cctx_getexif(struct cctx* c, uint32_t* v) {
  if (!v) return HR_INVALIDARG;
  *v = c->type == 2 ? c->exif : 0xFFFFFFFFu;
  return HR_OK;
}
static void* cctx_vtbl[] = {(void*)cctx_qi, (void*)o_addref, (void*)o_release, (void*)cctx_file, (void*)cctx_mem,
                            (void*)cctx_exif, (void*)cctx_type, (void*)cctx_bytes, (void*)cctx_getexif};
static long cctx_create(void** out) {
  if (!out) return HR_INVALIDARG;
  *out = o_new(sizeof(struct cctx), cctx_vtbl, cctx_dtor);
  return *out ? HR_OK : HR_OUTOFMEMORY;
}

/* ---------- IWICStream ---------- */
struct wstream {
  struct hdr h;
  int kind; /* 0 sem iniciar, 1 memoria (de fora), 2 IStream, 3 memoria propria (arquivo) */
  uint8_t* buf;
  uint64_t size, pos;
  void* inner;
  uint64_t off, max; /* regiao do IStream */
};
static void ws_dtor(void* o) {
  struct wstream* s = (struct wstream*)o;
  if (s->inner) c_release(s->inner);
  if (s->kind == 3 && s->buf) wheap_free(s->buf);
  wheap_free(s);
}
static WINAPI long ws_qi(void* o, const void* iid, void** out) {
  static const wguid* const ok[] = {&IID_Stream, &IID_IStream, &IID_ISeqStream, 0};
  return qi_list(o, iid, out, ok, "WIC stream: QI sem resposta ");
}
#ifdef __i386__
typedef long(WINAPI* seek_fn)(void*, uint32_t, uint32_t, DWORD, uint64_t*);
#define SEEK(s, v, o, p) ((seek_fn)VT(s)[5])(s, (uint32_t)(v), (uint32_t)((uint64_t)(v) >> 32), o, p)
#else
typedef long(WINAPI* seek_fn)(void*, int64_t, DWORD, uint64_t*);
#define SEEK(s, v, o, p) ((seek_fn)VT(s)[5])(s, (int64_t)(v), o, p)
#endif
typedef long(WINAPI* rw_fn)(void*, void*, DWORD, DWORD*);
static WINAPI long ws_read(struct wstream* s, void* b, DWORD n, DWORD* got) {
  DWORD k;
  if (got) *got = 0;
  if (!b) return HR_INVALIDARG;
  if (s->kind == 0) return WERR_NOTINITIALIZED;
  if (s->kind == 2) {
    long hr;
    if (!s->max) return ((rw_fn)VT(s->inner)[3])(s->inner, b, n, got);
    if (s->pos >= s->max) return 1; /* S_FALSE */
    if (n > s->max - s->pos) n = (DWORD)(s->max - s->pos);
    hr = SEEK(s->inner, s->off + s->pos, 0, 0);
    if (hr < 0) return hr;
    k = 0;
    hr = ((rw_fn)VT(s->inner)[3])(s->inner, b, n, &k);
    s->pos += k;
    if (got) *got = k;
    return hr;
  }
  k = s->pos >= s->size ? 0 : (DWORD)(s->size - s->pos < n ? s->size - s->pos : n);
  memcpy(b, s->buf + s->pos, k);
  s->pos += k;
  if (got) *got = k;
  return k < n ? 1 : HR_OK;
}
static WINAPI long ws_write(struct wstream* s, const void* b, DWORD n, DWORD* done) {
  if (done) *done = 0;
  if (!b) return HR_INVALIDARG;
  if (s->kind == 0) return WERR_NOTINITIALIZED;
  if (s->kind == 2) {
    long hr;
    DWORD k = 0;
    if (!s->max) return ((rw_fn)VT(s->inner)[4])(s->inner, (void*)b, n, done);
    if (s->pos + n > s->max) return (long)0x80030070; /* STG_E_MEDIUMFULL */
    hr = SEEK(s->inner, s->off + s->pos, 0, 0);
    if (hr < 0) return hr;
    hr = ((rw_fn)VT(s->inner)[4])(s->inner, (void*)b, n, &k);
    s->pos += k;
    if (done) *done = k;
    return hr;
  }
  if (s->pos + n > s->size) return (long)0x80030070;
  memcpy(s->buf + s->pos, b, n);
  s->pos += n;
  if (done) *done = n;
  return HR_OK;
}
static long ws_seek_to(struct wstream* s, int64_t mv, DWORD org, uint64_t* np) {
  int64_t base, end, t;
  if (s->kind == 0) return WERR_NOTINITIALIZED;
  if (s->kind == 2 && !s->max) {
    uint64_t r = 0;
    long hr = SEEK(s->inner, mv, org, &r);
    if (np) *np = r;
    return hr;
  }
  end = (int64_t)(s->kind == 2 ? s->max : s->size);
  base = org == 0 ? 0 : org == 1 ? (int64_t)s->pos : end;
  if (org > 2) return HR_INVALIDARG;
  t = base + mv;
  if (t < 0 || t > end) return WERR_VALUEOUTOFRANGE;
  s->pos = (uint64_t)t;
  if (np) *np = s->pos;
  return HR_OK;
}
#ifdef __i386__
static WINAPI long ws_seek(struct wstream* s, uint32_t lo, uint32_t hi, DWORD org, uint64_t* np) {
  return ws_seek_to(s, (int64_t)((uint64_t)hi << 32 | lo), org, np);
}
static WINAPI long ws_setsize(struct wstream* s, uint32_t lo, uint32_t hi) {
  (void)s; (void)lo; (void)hi;
  return HR_NOTIMPL;
}
static WINAPI long ws_copyto(struct wstream* s, void* d, uint32_t lo, uint32_t hi, uint64_t* rd, uint64_t* wr) {
  (void)s; (void)d; (void)lo; (void)hi; (void)rd; (void)wr;
  return HR_NOTIMPL;
}
static WINAPI long ws_lockreg(struct wstream* s, uint32_t a, uint32_t b, uint32_t c, uint32_t d, DWORD t) {
  (void)s; (void)a; (void)b; (void)c; (void)d; (void)t;
  return (long)0x80030001; /* STG_E_INVALIDFUNCTION */
}
#else
static WINAPI long ws_seek(struct wstream* s, int64_t mv, DWORD org, uint64_t* np) { return ws_seek_to(s, mv, org, np); }
static WINAPI long ws_setsize(struct wstream* s, uint64_t n) {
  (void)s; (void)n;
  return HR_NOTIMPL;
}
static WINAPI long ws_copyto(struct wstream* s, void* d, uint64_t n, uint64_t* rd, uint64_t* wr) {
  (void)s; (void)d; (void)n; (void)rd; (void)wr;
  return HR_NOTIMPL;
}
static WINAPI long ws_lockreg(struct wstream* s, uint64_t a, uint64_t b, DWORD t) {
  (void)s; (void)a; (void)b; (void)t;
  return (long)0x80030001;
}
#endif
static WINAPI long ws_commit(struct wstream* s, DWORD f) {
  (void)f;
  return s->kind == 2 ? ((long(WINAPI*)(void*, DWORD))VT(s->inner)[8])(s->inner, f) : HR_OK;
}
static WINAPI long ws_revert(struct wstream* s) {
  (void)s;
  return HR_OK;
}
struct statstg {
  void* name;
  DWORD type;
  uint64_t size;
  DWORD t[6];
  DWORD mode, locks;
  wguid clsid;
  DWORD bits, res;
};
static WINAPI long ws_stat(struct wstream* s, struct statstg* st, DWORD flag) {
  if (!st) return HR_INVALIDARG;
  if (s->kind == 0) return WERR_NOTINITIALIZED;
  if (s->kind == 2 && !s->max) return ((long(WINAPI*)(void*, void*, DWORD))VT(s->inner)[12])(s->inner, st, flag);
  memset(st, 0, sizeof(*st));
  st->type = 2; /* STGTY_STREAM */
  st->size = s->kind == 2 ? s->max : s->size;
  return HR_OK;
}
static WINAPI long ws_clone(struct wstream* s, void** out) {
  (void)s;
  if (out) *out = 0;
  return HR_NOTIMPL;
}
static WINAPI long ws_from_istream(struct wstream* s, void* in) {
  if (!in) return HR_INVALIDARG;
  if (s->kind) return WERR_WRONGSTATE;
  c_addref(in);
  s->inner = in;
  s->kind = 2;
  return HR_OK;
}
static WINAPI long ws_from_file(struct wstream* s, const wchar16* name, DWORD access) {
  size_t n = 0;
  uint8_t* b;
  (void)access;
  if (!name) return HR_INVALIDARG;
  if (s->kind) return WERR_WRONGSTATE;
  b = file_bytes(name, &n);
  if (!b) return (long)0x80070002; /* arquivo nao encontrado */
  s->buf = b;
  s->size = n;
  s->kind = 3;
  return HR_OK;
}
static WINAPI long ws_from_mem(struct wstream* s, uint8_t* b, DWORD n) {
  if (!b) return HR_INVALIDARG;
  if (s->kind) return WERR_WRONGSTATE;
  s->buf = b;
  s->size = n;
  s->kind = 1;
  return HR_OK;
}
#ifdef __i386__
static WINAPI long ws_from_region(struct wstream* s, void* in, uint32_t olo, uint32_t ohi, uint32_t mlo, uint32_t mhi) {
  uint64_t off = (uint64_t)ohi << 32 | olo, max = (uint64_t)mhi << 32 | mlo;
#else
static WINAPI long ws_from_region(struct wstream* s, void* in, uint64_t off, uint64_t max) {
#endif
  long hr = ws_from_istream(s, in);
  if (hr < 0) return hr;
  s->off = off;
  s->max = max ? max : 1;
  return HR_OK;
}
static void* ws_vtbl[] = {(void*)ws_qi, (void*)o_addref, (void*)o_release, (void*)ws_read, (void*)ws_write,
                          (void*)ws_seek, (void*)ws_setsize, (void*)ws_copyto, (void*)ws_commit, (void*)ws_revert,
                          (void*)ws_lockreg, (void*)ws_lockreg, (void*)ws_stat, (void*)ws_clone,
                          (void*)ws_from_istream, (void*)ws_from_file, (void*)ws_from_mem, (void*)ws_from_region};

/* ---------- fabrica ---------- */
static WINAPI long fac_qi(void* o, const void* iid, void** out) {
  if (!out) return HR_POINTER;
  if (geq(iid, &IID_Unknown) || geq(iid, &IID_Factory)) {
    *out = o;
    return HR_OK;
  }
  *out = 0;
  log_guid("WIC fabrica: QI sem resposta ", iid);
  return HR_NOINTERFACE;
}
static WINAPI DWORD fac_ref(void* o) {
  (void)o;
  return 2;
}
static WINAPI long fac_dec_file(void* f, const wchar16* name, const wguid* vendor, DWORD access, int opt, void** out) {
  size_t n = 0;
  uint8_t* b;
  (void)f; (void)vendor; (void)access; (void)opt;
  if (!out) return HR_INVALIDARG;
  *out = 0;
  b = file_bytes(name, &n);
  if (!b) return (long)0x80070002;
  return dec_from_bytes(b, n, out);
}
static WINAPI long fac_dec_stream(void* f, void* st, const wguid* vendor, int opt, void** out) {
  struct dec* d;
  long hr;
  (void)f; (void)vendor;
  if (!out) return HR_INVALIDARG;
  *out = 0;
  if (!st) return HR_INVALIDARG;
  hr = dec_create(K_NONE, (void**)&d);
  if (hr < 0) return hr;
  hr = dec_init(d, st, opt);
  if (hr < 0) {
    o_release(&d->h);
    return hr;
  }
  *out = d;
  return HR_OK;
}
static WINAPI long fac_dec_handle(void* f, uintptr_t hf, const wguid* vendor, int opt, void** out) {
  typedef DWORD(WINAPI * sfp_fn)(HANDLE, int32_t, int32_t*, DWORD);
  typedef DWORD(WINAPI * gs_fn)(HANDLE, DWORD*);
  typedef BOOL(WINAPI * rf_fn)(HANDLE, void*, DWORD, DWORD*, void*);
  sfp_fn sfp = (sfp_fn)builtin_lookup("SetFilePointer");
  gs_fn gs = (gs_fn)builtin_lookup("GetFileSize");
  rf_fn rf = (rf_fn)builtin_lookup("ReadFile");
  DWORD cur, size, got = 0;
  uint8_t* b;
  (void)f; (void)vendor; (void)opt;
  if (!out) return HR_INVALIDARG;
  *out = 0;
  if (!sfp || !gs || !rf) return HR_FAIL;
  size = gs((HANDLE)hf, 0);
  cur = sfp((HANDLE)hf, 0, 0, 1);
  if (size == 0xFFFFFFFFu || cur == 0xFFFFFFFFu || cur > size) return HR_FAIL;
  b = (uint8_t*)wheap_alloc(size - cur + 1);
  if (!b) return HR_OUTOFMEMORY;
  if (!rf((HANDLE)hf, b, size - cur, &got, 0)) got = 0;
  sfp((HANDLE)hf, (int32_t)cur, 0, 0);
  return dec_from_bytes(b, got, out);
}
static WINAPI long fac_compinfo(void* f, const wguid* clsid, void** out) {
  int i;
  (void)f;
  if (!out || !clsid) return HR_INVALIDARG;
  *out = 0;
  if (geq(clsid, &CLSID_PNG) || geq(clsid, &CLSID_PNG2)) *out = &dec_infos[K_PNG];
  else if (geq(clsid, &CLSID_BMP)) *out = &dec_infos[K_BMP];
  else if (geq(clsid, &CLSID_ICO)) *out = &dec_infos[K_ICO];
  else if ((i = fmt_of(clsid)) >= 0) *out = pf_info(i);
  if (*out) return HR_OK;
  log_guid("WIC: CreateComponentInfo sem componente ", clsid);
  return WERR_COMPONENTNOTFOUND;
}
static WINAPI long fac_decoder(void* f, const wguid* cf, const wguid* vendor, void** out) {
  int k = geq(cf, &CF_PNG) ? K_PNG : geq(cf, &CF_BMP) ? K_BMP : geq(cf, &CF_ICO) ? K_ICO : K_NONE;
  (void)f; (void)vendor;
  if (!out) return HR_INVALIDARG;
  *out = 0;
  if (k == K_NONE) {
    log_guid("WIC: CreateDecoder sem decodificador para ", cf);
    return WERR_COMPONENTNOTFOUND;
  }
  return dec_create(k, out);
}
static WINAPI long fac_encoder(void* f, const wguid* cf, const wguid* vendor, void** out) {
  (void)f; (void)vendor;
  if (out) *out = 0;
  log_guid("WIC: codificador pedido (salvar imagem), sem suporte: ", cf);
  return WERR_COMPONENTNOTFOUND;
}
static WINAPI long fac_palette(void* f, void** out) {
  (void)f;
  if (!out) return HR_INVALIDARG;
  *out = pal_new();
  return *out ? HR_OK : HR_OUTOFMEMORY;
}
static WINAPI long fac_conv(void* f, void** out) {
  (void)f;
  return xf_create(X_CONV, out);
}
static WINAPI long fac_scaler(void* f, void** out) {
  (void)f;
  return xf_create(X_SCALE, out);
}
static WINAPI long fac_clipper(void* f, void** out) {
  (void)f;
  return xf_create(X_CLIP, out);
}
static WINAPI long fac_flip(void* f, void** out) {
  (void)f;
  return xf_create(X_FLIP, out);
}
static WINAPI long fac_stream(void* f, void** out) {
  (void)f;
  if (!out) return HR_INVALIDARG;
  *out = o_new(sizeof(struct wstream), ws_vtbl, ws_dtor);
  return *out ? HR_OK : HR_OUTOFMEMORY;
}
static WINAPI long fac_cctx(void* f, void** out) {
  (void)f;
  return cctx_create(out);
}
static WINAPI long fac_ctrans(void* f, void** out) {
  (void)f;
  return xf_create(X_COLOR, out);
}
static WINAPI long fac_bitmap(void* f, uint32_t w, uint32_t h, const wguid* fmt, int opt, void** out) {
  int k = fmt_of(fmt);
  (void)f; (void)opt;
  if (!out) return HR_INVALIDARG;
  *out = 0;
  if (k <= F_DONTCARE) {
    log_guid("WIC: CreateBitmap com formato desconhecido ", fmt);
    return WERR_UNSUPPORTEDPIXELFORMAT;
  }
  *out = bmp_new(w, h, k, bmp_vtbl);
  return *out ? HR_OK : (w && h ? HR_OUTOFMEMORY : HR_INVALIDARG);
}
static WINAPI long fac_from_source(void* f, void* src, int opt, void** out) {
  (void)f; (void)opt;
  if (!out) return HR_INVALIDARG;
  return bmp_from_source(src, 0, bmp_vtbl, (struct wbmp**)out);
}
static WINAPI long fac_from_source_rect(void* f, void* src, uint32_t x, uint32_t y, uint32_t w, uint32_t h, void** out) {
  wrect r = {(int32_t)x, (int32_t)y, (int32_t)w, (int32_t)h};
  (void)f;
  if (!out) return HR_INVALIDARG;
  return bmp_from_source(src, &r, bmp_vtbl, (struct wbmp**)out);
}
static WINAPI long fac_from_memory(void* f, uint32_t w, uint32_t h, const wguid* fmt, uint32_t stride, uint32_t size,
                                   const uint8_t* buf, void** out) {
  struct wbmp* b;
  uint32_t y, rb;
  long hr;
  hr = fac_bitmap(f, w, h, fmt, 0, out);
  if (hr < 0) return hr;
  b = (struct wbmp*)*out;
  rb = row_bytes(b->f, w);
  if (!buf || stride < rb || (uint64_t)stride * (h - 1) + rb > size) {
    o_release(&b->h);
    *out = 0;
    return HR_INVALIDARG;
  }
  for (y = 0; y < h; y++) memcpy(b->px + (size_t)y * b->stride, buf + (size_t)y * stride, rb);
  return HR_OK;
}
static WINAPI long fac_from_hbitmap(void* f, HANDLE hbm, HANDLE hpal, int opt, void** out) {
  uint8_t* src = 0;
  int w, h, i, any = 0;
  struct wbmp* b;
  (void)f; (void)hpal;
  if (!out) return HR_INVALIDARG;
  *out = 0;
  if (!gdi_bitmap_bgra(hbm, &src, &w, &h)) return HR_INVALIDARG;
  b = bmp_new((uint32_t)w, (uint32_t)h, opt == 2 ? F_BGR32 : opt == 1 ? F_PBGRA : F_BGRA, bmp_vtbl);
  if (!b) {
    k_free(src);
    return HR_OUTOFMEMORY;
  }
  memcpy(b->px, src, (size_t)w * (size_t)h * 4u);
  k_free(src);
  for (i = 0; i < w * h; i++)
    if (b->px[i * 4 + 3]) any = 1;
  if (opt != 2 && !any) /* HBITMAP sem alfa nenhum: opaco */
    for (i = 0; i < w * h; i++) b->px[i * 4 + 3] = 255;
  *out = b;
  return HR_OK;
}
static WINAPI long fac_from_hicon(void* f, HANDLE ic, void** out) {
  typedef BOOL(WINAPI * gii_fn)(HANDLE, void*);
  typedef BOOL(WINAPI * del_fn)(HANDLE);
  struct {
    BOOL icon;
    DWORD xh, yh;
    HANDLE mask, color;
  } ii;
  gii_fn gii = (gii_fn)builtin_lookup("GetIconInfo");
  del_fn del = (del_fn)builtin_lookup("DeleteObject");
  long hr;
  if (!out) return HR_INVALIDARG;
  *out = 0;
  if (!gii || !gii(ic, &ii)) return HR_INVALIDARG;
  hr = fac_from_hbitmap(f, ii.color, 0, 0, out);
  if (del) {
    if (ii.color) del(ii.color);
    if (ii.mask) del(ii.mask);
  }
  return hr;
}
static WINAPI long fac_enum(void* f, DWORD types, DWORD opts, void** out) {
  (void)f; (void)types; (void)opts;
  if (out) *out = 0;
  return HR_NOTIMPL;
}
static WINAPI long fac_fast2(void* f, void* a, void** out) {
  (void)f; (void)a;
  if (out) *out = 0;
  return WERR_UNSUPPORTEDOPERATION;
}
static WINAPI long fac_qw(void* f, const wguid* a, const wguid* b, void** out) {
  (void)f; (void)a; (void)b;
  if (out) *out = 0;
  return WERR_UNSUPPORTEDOPERATION;
}
static void* fac_vtbl[] = {(void*)fac_qi, (void*)fac_ref, (void*)fac_ref, (void*)fac_dec_file, (void*)fac_dec_stream,
                           (void*)fac_dec_handle, (void*)fac_compinfo, (void*)fac_decoder, (void*)fac_encoder,
                           (void*)fac_palette, (void*)fac_conv, (void*)fac_scaler, (void*)fac_clipper,
                           (void*)fac_flip, (void*)fac_stream, (void*)fac_cctx, (void*)fac_ctrans,
                           (void*)fac_bitmap, (void*)fac_from_source, (void*)fac_from_source_rect,
                           (void*)fac_from_memory, (void*)fac_from_hbitmap, (void*)fac_from_hicon, (void*)fac_enum,
                           (void*)fac_fast2, (void*)fac_fast2, (void*)fac_qw, (void*)fac_qw};
static struct {
  void** vt;
} the_factory = {fac_vtbl};

/* CoCreateInstance (sys.c): a fabrica e os decodificadores */
int wwic_cocreate(const void* clsid, const void* iid, void** out, int* hr) {
  void* o = 0;
  long r = 0;
  if (geq(clsid, &CLSID_Factory1) || geq(clsid, &CLSID_Factory2)) o = &the_factory;
  else if (geq(clsid, &CLSID_PNG) || geq(clsid, &CLSID_PNG2)) r = dec_create(K_PNG, &o);
  else if (geq(clsid, &CLSID_BMP)) r = dec_create(K_BMP, &o);
  else if (geq(clsid, &CLSID_ICO)) r = dec_create(K_ICO, &o);
  else return 0;
  (void)r;
  if (!o) {
    *hr = (int)HR_OUTOFMEMORY;
    return 1;
  }
  *hr = (int)((long(WINAPI*)(void*, const void*, void**))VT(o)[0])(o, iid, out);
  if (o != &the_factory) o_release((struct hdr*)o); /* o QI segurou a sua */
  return 1;
}

/* ---------- exportacoes do WindowsCodecs.dll ---------- */
static WINAPI long WICCreateImagingFactory_Proxy(uint32_t ver, void** out) {
  (void)ver;
  if (!out) return HR_INVALIDARG;
  *out = &the_factory;
  return HR_OK;
}
static WINAPI long WICCreateColorContext_Proxy(void* f, void** out) {
  (void)f;
  return cctx_create(out);
}
static WINAPI long WICCreateColorTransform_Proxy(void** out) { return xf_create(X_COLOR, out); }
static WINAPI long WICConvertBitmapSource(const wguid* dst, void* src, void** out) {
  struct xf* x;
  long hr;
  if (!out || !dst || !src) return HR_INVALIDARG;
  *out = 0;
  hr = xf_create(X_CONV, (void**)&x);
  if (hr < 0) return hr;
  hr = conv_init(x, src, dst, 0, 0, 0.0, 0);
  if (hr < 0) {
    o_release(&x->h);
    return hr;
  }
  *out = x;
  return HR_OK;
}
static long section_bitmap(uint32_t w, uint32_t h, const wguid* fmt, HANDLE sec, uint32_t stride, uint32_t off,
                           DWORD access, void** out) {
  typedef void*(WINAPI * mv_fn)(HANDLE, DWORD, DWORD, DWORD, size_t);
  mv_fn mv = (mv_fn)builtin_lookup("MapViewOfFile");
  int k = fmt_of(fmt);
  struct wbmp* b;
  uint8_t* v;
  if (!out) return HR_INVALIDARG;
  *out = 0;
  if (k <= F_DONTCARE || !w || !h || stride < row_bytes(k, w) || !mv) return HR_INVALIDARG;
  v = (uint8_t*)mv(sec, access, 0, 0, 0);
  if (!v) return HR_INVALIDARG;
  b = (struct wbmp*)o_new(sizeof(struct wbmp), bmp_vtbl, bmp_dtor);
  if (!b) return HR_OUTOFMEMORY;
  b->w = w;
  b->hgt = h;
  b->f = k;
  b->stride = stride;
  b->px = v + off;
  b->view = v;
  b->dx = b->dy = 96.0;
  *out = b;
  return HR_OK;
}
static WINAPI long WICCreateBitmapFromSection(uint32_t w, uint32_t h, const wguid* fmt, HANDLE sec, uint32_t stride,
                                              uint32_t off, void** out) {
  return section_bitmap(w, h, fmt, sec, stride, off, 2 /* FILE_MAP_WRITE */, out);
}
static WINAPI long WICCreateBitmapFromSectionEx(uint32_t w, uint32_t h, const wguid* fmt, HANDLE sec, uint32_t stride,
                                                uint32_t off, int acc, void** out) {
  return section_bitmap(w, h, fmt, sec, stride, off, acc == 1 ? 4u : 2u, out);
}
static WINAPI long WICMapGuidToShortName(const wguid* g, uint32_t n, wchar16* b, uint32_t* got) {
  (void)g; (void)n; (void)b;
  if (got) *got = 0;
  return WERR_PROPERTYNOTFOUND;
}
static WINAPI long WICMapShortNameToGuid(const wchar16* s, wguid* g) {
  (void)s; (void)g;
  return WERR_PROPERTYNOTFOUND;
}
static WINAPI long WICSetEncoderFormat_Proxy(void* src, void* pal, void* frame, void** out) {
  (void)src; (void)pal; (void)frame;
  if (out) *out = 0;
  return WERR_UNSUPPORTEDOPERATION;
}
static WINAPI long IWICComponentFactory_CreateMetadataWriterFromReader_Proxy(void* t, void* r, const wguid* v, void** out) {
  (void)t; (void)r; (void)v;
  if (out) *out = 0;
  return WERR_UNSUPPORTEDOPERATION;
}
static WINAPI long IWICComponentFactory_CreateQueryWriterFromBlockWriter_Proxy(void* t, void* w, void** out) {
  (void)t; (void)w;
  if (out) *out = 0;
  return WERR_UNSUPPORTEDOPERATION;
}

/* *_Proxy: so repassam a chamada ao metodo da vtable */
typedef uintptr_t U;
#define PX0(n, s) static WINAPI long n(void* t) { return ((long(WINAPI*)(void*))VT(t)[s])(t); }
#define PX1(n, s) static WINAPI long n(void* t, U a) { return ((long(WINAPI*)(void*, U))VT(t)[s])(t, a); }
#define PX2(n, s) static WINAPI long n(void* t, U a, U b) { return ((long(WINAPI*)(void*, U, U))VT(t)[s])(t, a, b); }
#define PX3(n, s) \
  static WINAPI long n(void* t, U a, U b, U c) { return ((long(WINAPI*)(void*, U, U, U))VT(t)[s])(t, a, b, c); }
#define PX4(n, s)                                    \
  static WINAPI long n(void* t, U a, U b, U c, U d) { \
    return ((long(WINAPI*)(void*, U, U, U, U))VT(t)[s])(t, a, b, c, d); \
  }
#define PX5(n, s)                                         \
  static WINAPI long n(void* t, U a, U b, U c, U d, U e) { \
    return ((long(WINAPI*)(void*, U, U, U, U, U))VT(t)[s])(t, a, b, c, d, e); \
  }
#define PX7(n, s)                                                   \
  static WINAPI long n(void* t, U a, U b, U c, U d, U e, U f, U g) { \
    return ((long(WINAPI*)(void*, U, U, U, U, U, U, U))VT(t)[s])(t, a, b, c, d, e, f, g); \
  }
PX2(IWICBitmapClipper_Initialize_Proxy, 8)
PX1(IWICBitmapCodecInfo_DoesSupportAnimation_Proxy, 18)
PX1(IWICBitmapCodecInfo_DoesSupportLossless_Proxy, 20)
PX1(IWICBitmapCodecInfo_DoesSupportMultiframe_Proxy, 21)
PX1(IWICBitmapCodecInfo_GetContainerFormat_Proxy, 11)
PX3(IWICBitmapCodecInfo_GetDeviceManufacturer_Proxy, 14)
PX3(IWICBitmapCodecInfo_GetDeviceModels_Proxy, 15)
PX3(IWICBitmapCodecInfo_GetFileExtensions_Proxy, 17)
PX3(IWICBitmapCodecInfo_GetMimeTypes_Proxy, 16)
PX1(IWICBitmapDecoder_CopyPalette_Proxy, 7)
PX3(IWICBitmapDecoder_GetColorContexts_Proxy, 10)
PX1(IWICBitmapDecoder_GetDecoderInfo_Proxy, 6)
PX1(IWICBitmapDecoder_GetFrameCount_Proxy, 12)
PX2(IWICBitmapDecoder_GetFrame_Proxy, 13)
PX1(IWICBitmapDecoder_GetMetadataQueryReader_Proxy, 8)
PX1(IWICBitmapDecoder_GetPreview_Proxy, 9)
PX1(IWICBitmapDecoder_GetThumbnail_Proxy, 11)
PX0(IWICBitmapEncoder_Commit_Proxy, 11)
PX2(IWICBitmapEncoder_CreateNewFrame_Proxy, 10)
PX1(IWICBitmapEncoder_GetEncoderInfo_Proxy, 5)
PX1(IWICBitmapEncoder_GetMetadataQueryWriter_Proxy, 12)
PX2(IWICBitmapEncoder_Initialize_Proxy, 3)
PX1(IWICBitmapEncoder_SetPalette_Proxy, 7)
PX1(IWICBitmapEncoder_SetThumbnail_Proxy, 8)
PX2(IWICBitmapFlipRotator_Initialize_Proxy, 8)
PX3(IWICBitmapFrameDecode_GetColorContexts_Proxy, 9)
PX1(IWICBitmapFrameDecode_GetMetadataQueryReader_Proxy, 8)
PX1(IWICBitmapFrameDecode_GetThumbnail_Proxy, 10)
PX0(IWICBitmapFrameEncode_Commit_Proxy, 12)
PX1(IWICBitmapFrameEncode_GetMetadataQueryWriter_Proxy, 13)
PX1(IWICBitmapFrameEncode_Initialize_Proxy, 3)
PX2(IWICBitmapFrameEncode_SetColorContexts_Proxy, 7)
PX2(IWICBitmapFrameEncode_SetSize_Proxy, 4)
PX1(IWICBitmapFrameEncode_SetThumbnail_Proxy, 9)
PX2(IWICBitmapFrameEncode_WriteSource_Proxy, 11)
PX2(IWICBitmapLock_GetDataPointer_STA_Proxy, 5)
PX2(IWICBitmapLock_GetDataPointer_Proxy, 5)
PX1(IWICBitmapLock_GetStride_Proxy, 4)
PX4(IWICBitmapScaler_Initialize_Proxy, 8)
PX1(IWICBitmapSource_CopyPalette_Proxy, 6)
PX4(IWICBitmapSource_CopyPixels_Proxy, 7)
PX1(IWICBitmapSource_GetPixelFormat_Proxy, 4)
PX2(IWICBitmapSource_GetResolution_Proxy, 5)
PX2(IWICBitmapSource_GetSize_Proxy, 3)
PX3(IWICBitmap_Lock_Proxy, 8)
PX1(IWICBitmap_SetPalette_Proxy, 9)
PX1(IWICColorContext_GetExifColorSpace_Proxy, 8)
PX3(IWICColorContext_GetProfileBytes_Proxy, 7)
PX1(IWICColorContext_GetType_Proxy, 6)
PX2(IWICColorContext_InitializeFromMemory_Proxy, 4)
PX4(IWICColorTransform_Initialize_Proxy, 8)
PX3(IWICComponentInfo_GetAuthor_Proxy, 6)
PX1(IWICComponentInfo_GetCLSID_Proxy, 4)
PX3(IWICComponentInfo_GetFriendlyName_Proxy, 10)
PX3(IWICComponentInfo_GetSpecVersion_Proxy, 9)
PX3(IWICComponentInfo_GetVersion_Proxy, 8)
PX0(IWICFastMetadataEncoder_Commit_Proxy, 3)
PX1(IWICFastMetadataEncoder_GetMetadataQueryWriter_Proxy, 4)
PX1(IWICImagingFactory_CreateBitmapClipper_Proxy, 12)
PX1(IWICImagingFactory_CreateBitmapFlipRotator_Proxy, 13)
PX4(IWICImagingFactory_CreateBitmapFromHBITMAP_Proxy, 21)
PX2(IWICImagingFactory_CreateBitmapFromHICON_Proxy, 22)
PX7(IWICImagingFactory_CreateBitmapFromMemory_Proxy, 20)
PX3(IWICImagingFactory_CreateBitmapFromSource_Proxy, 18)
PX1(IWICImagingFactory_CreateBitmapScaler_Proxy, 11)
PX5(IWICImagingFactory_CreateBitmap_Proxy, 17)
PX2(IWICImagingFactory_CreateComponentInfo_Proxy, 6)
PX5(IWICImagingFactory_CreateDecoderFromFilename_Proxy, 3)
PX4(IWICImagingFactory_CreateDecoderFromFileHandle_Proxy, 5)
PX4(IWICImagingFactory_CreateDecoderFromStream_Proxy, 4)
PX3(IWICImagingFactory_CreateEncoder_Proxy, 8)
PX2(IWICImagingFactory_CreateFastMetadataEncoderFromDecoder_Proxy, 24)
PX2(IWICImagingFactory_CreateFastMetadataEncoderFromFrameDecode_Proxy, 25)
PX1(IWICImagingFactory_CreateFormatConverter_Proxy, 10)
PX1(IWICImagingFactory_CreatePalette_Proxy, 9)
PX3(IWICImagingFactory_CreateQueryWriterFromReader_Proxy, 27)
PX3(IWICImagingFactory_CreateQueryWriter_Proxy, 26)
PX1(IWICImagingFactory_CreateStream_Proxy, 14)
PX1(IWICMetadataBlockReader_GetCount_Proxy, 4)
PX2(IWICMetadataBlockReader_GetReaderByIndex_Proxy, 5)
PX1(IWICMetadataQueryReader_GetContainerFormat_Proxy, 3)
PX1(IWICMetadataQueryReader_GetEnumerator_Proxy, 6)
PX3(IWICMetadataQueryReader_GetLocation_Proxy, 4)
PX2(IWICMetadataQueryReader_GetMetadataByName_Proxy, 5)
PX1(IWICMetadataQueryWriter_RemoveMetadataByName_Proxy, 8)
PX2(IWICMetadataQueryWriter_SetMetadataByName_Proxy, 7)
PX1(IWICPalette_GetColorCount_Proxy, 8)
PX3(IWICPalette_GetColors_Proxy, 9)
PX1(IWICPalette_GetType_Proxy, 7)
PX1(IWICPalette_HasAlpha_Proxy, 12)
PX2(IWICPalette_InitializeCustom_Proxy, 4)
PX3(IWICPalette_InitializeFromBitmap_Proxy, 5)
PX1(IWICPalette_InitializeFromPalette_Proxy, 6)
PX2(IWICPalette_InitializePredefined_Proxy, 3)
PX1(IWICPixelFormatInfo_GetBitsPerPixel_Proxy, 13)
PX1(IWICPixelFormatInfo_GetChannelCount_Proxy, 14)
PX4(IWICPixelFormatInfo_GetChannelMask_Proxy, 15)
PX1(IWICStream_InitializeFromIStream_Proxy, 14)
PX2(IWICStream_InitializeFromMemory_Proxy, 16)
/* os que levam double: o tipo certo (no i386 sao 8 bytes na pilha) */
static WINAPI long IWICBitmap_SetResolution_Proxy(void* t, double x, double y) {
  return ((long(WINAPI*)(void*, double, double))VT(t)[10])(t, x, y);
}
static WINAPI long IWICBitmapFrameEncode_SetResolution_Proxy(void* t, double x, double y) {
  return ((long(WINAPI*)(void*, double, double))VT(t)[5])(t, x, y);
}
static WINAPI long IWICFormatConverter_Initialize_Proxy(void* t, void* src, const wguid* dst, int dither, void* pal,
                                                        double alpha, int paltype) {
  return ((long(WINAPI*)(void*, void*, const wguid*, int, void*, double, int))VT(t)[8])(t, src, dst, dither, pal, alpha,
                                                                                         paltype);
}

#define S(n) {#n, (void*)n}
const struct wine_sym wic_syms[] = {
    S(WICCreateImagingFactory_Proxy), S(WICCreateColorContext_Proxy), S(WICCreateColorTransform_Proxy),
    S(WICConvertBitmapSource), S(WICCreateBitmapFromSection), S(WICCreateBitmapFromSectionEx),
    S(WICMapGuidToShortName), S(WICMapShortNameToGuid), S(WICSetEncoderFormat_Proxy),
    S(IWICComponentFactory_CreateMetadataWriterFromReader_Proxy),
    S(IWICComponentFactory_CreateQueryWriterFromBlockWriter_Proxy),
    S(IWICBitmapClipper_Initialize_Proxy), S(IWICBitmapCodecInfo_DoesSupportAnimation_Proxy),
    S(IWICBitmapCodecInfo_DoesSupportLossless_Proxy), S(IWICBitmapCodecInfo_DoesSupportMultiframe_Proxy),
    S(IWICBitmapCodecInfo_GetContainerFormat_Proxy), S(IWICBitmapCodecInfo_GetDeviceManufacturer_Proxy),
    S(IWICBitmapCodecInfo_GetDeviceModels_Proxy), S(IWICBitmapCodecInfo_GetFileExtensions_Proxy),
    S(IWICBitmapCodecInfo_GetMimeTypes_Proxy), S(IWICBitmapDecoder_CopyPalette_Proxy),
    S(IWICBitmapDecoder_GetColorContexts_Proxy), S(IWICBitmapDecoder_GetDecoderInfo_Proxy),
    S(IWICBitmapDecoder_GetFrameCount_Proxy), S(IWICBitmapDecoder_GetFrame_Proxy),
    S(IWICBitmapDecoder_GetMetadataQueryReader_Proxy), S(IWICBitmapDecoder_GetPreview_Proxy),
    S(IWICBitmapDecoder_GetThumbnail_Proxy), S(IWICBitmapEncoder_Commit_Proxy),
    S(IWICBitmapEncoder_CreateNewFrame_Proxy), S(IWICBitmapEncoder_GetEncoderInfo_Proxy),
    S(IWICBitmapEncoder_GetMetadataQueryWriter_Proxy), S(IWICBitmapEncoder_Initialize_Proxy),
    S(IWICBitmapEncoder_SetPalette_Proxy), S(IWICBitmapEncoder_SetThumbnail_Proxy),
    S(IWICBitmapFlipRotator_Initialize_Proxy), S(IWICBitmapFrameDecode_GetColorContexts_Proxy),
    S(IWICBitmapFrameDecode_GetMetadataQueryReader_Proxy), S(IWICBitmapFrameDecode_GetThumbnail_Proxy),
    S(IWICBitmapFrameEncode_Commit_Proxy), S(IWICBitmapFrameEncode_GetMetadataQueryWriter_Proxy),
    S(IWICBitmapFrameEncode_Initialize_Proxy), S(IWICBitmapFrameEncode_SetColorContexts_Proxy),
    S(IWICBitmapFrameEncode_SetResolution_Proxy), S(IWICBitmapFrameEncode_SetSize_Proxy),
    S(IWICBitmapFrameEncode_SetThumbnail_Proxy), S(IWICBitmapFrameEncode_WriteSource_Proxy),
    S(IWICBitmapLock_GetDataPointer_STA_Proxy), S(IWICBitmapLock_GetDataPointer_Proxy),
    S(IWICBitmapLock_GetStride_Proxy), S(IWICBitmapScaler_Initialize_Proxy), S(IWICBitmapSource_CopyPalette_Proxy),
    S(IWICBitmapSource_CopyPixels_Proxy), S(IWICBitmapSource_GetPixelFormat_Proxy),
    S(IWICBitmapSource_GetResolution_Proxy), S(IWICBitmapSource_GetSize_Proxy), S(IWICBitmap_Lock_Proxy),
    S(IWICBitmap_SetPalette_Proxy), S(IWICBitmap_SetResolution_Proxy), S(IWICColorContext_GetExifColorSpace_Proxy),
    S(IWICColorContext_GetProfileBytes_Proxy), S(IWICColorContext_GetType_Proxy),
    S(IWICColorContext_InitializeFromMemory_Proxy), S(IWICColorTransform_Initialize_Proxy),
    S(IWICComponentInfo_GetAuthor_Proxy), S(IWICComponentInfo_GetCLSID_Proxy),
    S(IWICComponentInfo_GetFriendlyName_Proxy), S(IWICComponentInfo_GetSpecVersion_Proxy),
    S(IWICComponentInfo_GetVersion_Proxy), S(IWICFastMetadataEncoder_Commit_Proxy),
    S(IWICFastMetadataEncoder_GetMetadataQueryWriter_Proxy), S(IWICFormatConverter_Initialize_Proxy),
    S(IWICImagingFactory_CreateBitmapClipper_Proxy), S(IWICImagingFactory_CreateBitmapFlipRotator_Proxy),
    S(IWICImagingFactory_CreateBitmapFromHBITMAP_Proxy), S(IWICImagingFactory_CreateBitmapFromHICON_Proxy),
    S(IWICImagingFactory_CreateBitmapFromMemory_Proxy), S(IWICImagingFactory_CreateBitmapFromSource_Proxy),
    S(IWICImagingFactory_CreateBitmapScaler_Proxy), S(IWICImagingFactory_CreateBitmap_Proxy),
    S(IWICImagingFactory_CreateComponentInfo_Proxy), S(IWICImagingFactory_CreateDecoderFromFilename_Proxy),
    S(IWICImagingFactory_CreateDecoderFromFileHandle_Proxy), S(IWICImagingFactory_CreateDecoderFromStream_Proxy),
    S(IWICImagingFactory_CreateEncoder_Proxy), S(IWICImagingFactory_CreateFastMetadataEncoderFromDecoder_Proxy),
    S(IWICImagingFactory_CreateFastMetadataEncoderFromFrameDecode_Proxy),
    S(IWICImagingFactory_CreateFormatConverter_Proxy), S(IWICImagingFactory_CreatePalette_Proxy),
    S(IWICImagingFactory_CreateQueryWriterFromReader_Proxy), S(IWICImagingFactory_CreateQueryWriter_Proxy),
    S(IWICImagingFactory_CreateStream_Proxy), S(IWICMetadataBlockReader_GetCount_Proxy),
    S(IWICMetadataBlockReader_GetReaderByIndex_Proxy), S(IWICMetadataQueryReader_GetContainerFormat_Proxy),
    S(IWICMetadataQueryReader_GetEnumerator_Proxy), S(IWICMetadataQueryReader_GetLocation_Proxy),
    S(IWICMetadataQueryReader_GetMetadataByName_Proxy), S(IWICMetadataQueryWriter_RemoveMetadataByName_Proxy),
    S(IWICMetadataQueryWriter_SetMetadataByName_Proxy), S(IWICPalette_GetColorCount_Proxy),
    S(IWICPalette_GetColors_Proxy), S(IWICPalette_GetType_Proxy), S(IWICPalette_HasAlpha_Proxy),
    S(IWICPalette_InitializeCustom_Proxy), S(IWICPalette_InitializeFromBitmap_Proxy),
    S(IWICPalette_InitializeFromPalette_Proxy), S(IWICPalette_InitializePredefined_Proxy),
    S(IWICPixelFormatInfo_GetBitsPerPixel_Proxy), S(IWICPixelFormatInfo_GetChannelCount_Proxy),
    S(IWICPixelFormatInfo_GetChannelMask_Proxy), S(IWICStream_InitializeFromIStream_Proxy),
    S(IWICStream_InitializeFromMemory_Proxy),
    {0, 0}};
