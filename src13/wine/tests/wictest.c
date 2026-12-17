/* wictest.c - WIC embutido (wic.c): fabrica, IWICStream de arquivo,
 * decodificador PNG, quadro, conversor para PBGRA (pelo *_Proxy, que leva
 * double), bitmap com Lock, escala e info de formato de pixel.
 * Uso: WICT32.EXE D:\TEMP\WT1.PNG  (imprime tamanho, formato, DPI e somas) */
#include <stdint.h>
#ifdef __i386__
#define WINAPI __attribute__((stdcall))
#else
#define WINAPI __attribute__((ms_abi))
#endif
typedef unsigned short wchar;
typedef struct {
  uint32_t a;
  uint16_t b, c;
  uint8_t d[8];
} guid;
typedef struct {
  int x, y, w, h;
} rect;
#define VT(p) (*(void***)(p))
#define CALL(p, s, T, ...) ((long(WINAPI*) T)VT(p)[s])(p, ##__VA_ARGS__)

WINAPI void* GetStdHandle(uint32_t);
WINAPI int WriteFile(void*, const void*, uint32_t, uint32_t*, void*);
WINAPI void ExitProcess(uint32_t);
WINAPI wchar* GetCommandLineW(void);
WINAPI void* CreateFileA(const char*, uint32_t, uint32_t, void*, uint32_t, uint32_t, void*);
WINAPI uint32_t SetFilePointer(void*, int32_t, int32_t*, uint32_t);
static void* logf; /* a saida tambem vai para D:\TEMP\WICTOUT.LOG (o > nao pega o console do WINE) */
WINAPI long WICCreateImagingFactory_Proxy(uint32_t, void**);
WINAPI long IWICFormatConverter_Initialize_Proxy(void*, void*, const guid*, int, void*, double, int);
WINAPI long IWICBitmapSource_CopyPixels_Proxy(void*, const rect*, uint32_t, uint32_t, uint8_t*);
WINAPI long IWICBitmapSource_GetSize_Proxy(void*, uint32_t*, uint32_t*);

static void out(const char* s) {
  uint32_t n = 0, k;
  for (k = 0; s[k]; k++) {
  }
  WriteFile(GetStdHandle((uint32_t)-11), s, k, &n, 0);
  if (logf) WriteFile(logf, s, k, &n, 0);
}
static void outn(const char* s, uint64_t v) {
  char b[32];
  int i = 31;
  b[i] = 0;
  do {
    b[--i] = (char)('0' + v % 10);
    v /= 10;
  } while (v);
  out(s);
  out(b + i);
  out("\n");
}
static void outx(const char* s, uint64_t v) {
  char b[32];
  int i = 31;
  b[i] = 0;
  do {
    b[--i] = "0123456789abcdef"[v & 15];
    v >>= 4;
  } while (v);
  out(s);
  out("0x");
  out(b + i);
  out("\n");
}
static int fails;
static void check(int c, const char* what, long hr) {
  out(c ? "ok     " : "FALHOU ");
  out(what);
  if (!c) {
    outx("  hr=", (uint32_t)hr);
    fails++;
  } else
    out("\n");
}
#define PFB(x) {0x6fddc324, 0x4e03, 0x4bfe, {0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, x}}
static const guid PBGRA = PFB(0x10);
static uint8_t buf[256 * 256 * 4], buf2[256 * 256 * 4];

void start(void) {
  void *f = 0, *st = 0, *dec = 0, *info = 0, *frm = 0, *conv = 0, *bmp = 0, *lock = 0, *sc = 0, *ci = 0, *pfi = 0;
  wchar* cl = GetCommandLineW();
  wchar* path;
  guid g;
  uint32_t w = 0, h = 0, n = 0, i, bpp = 0, sz = 0, stride = 0;
  double dx = 0, dy = 0;
  uint64_t s = 0;
  uint8_t* p = 0;
  long hr;
  static const guid IID_PFI = {0xe8eda601, 0x3d48, 0x431a, {0xab, 0x44, 0x69, 0x05, 0x9b, 0xe8, 0x8b, 0xbe}};
  /* argumento: depois do primeiro espaco fora de aspas */
  {
    int q = 0;
    while (*cl && (q || *cl != ' ')) {
      if (*cl == '"') q = !q;
      cl++;
    }
    while (*cl == ' ') cl++;
    path = cl;
  }
  logf = CreateFileA("D:\\TEMP\\WICTOUT.LOG", 0x40000000u, 3, 0, 4, 0x80, 0); /* OPEN_ALWAYS */
  if (logf == (void*)(intptr_t)-1) logf = 0;
  if (logf) SetFilePointer(logf, 0, 0, 2);
  out(sizeof(void*) == 8 ? "== 64 bits\n" : "== 32 bits\n");
  hr = WICCreateImagingFactory_Proxy(0x237, &f);
  check(hr >= 0 && f, "WICCreateImagingFactory_Proxy", hr);
  if (!f) ExitProcess(1);
  hr = CALL(f, 14, (void*, void**), &st);
  check(hr >= 0 && st, "CreateStream", hr);
  hr = CALL(st, 15, (void*, const wchar*, uint32_t), path, 0x80000000u);
  check(hr >= 0, "IWICStream::InitializeFromFilename", hr);
  hr = CALL(f, 4, (void*, void*, const guid*, int, void**), st, 0, 0, &dec);
  check(hr >= 0 && dec, "CreateDecoderFromStream", hr);
  if (!dec) ExitProcess(1);
  hr = CALL(dec, 6, (void*, void**), &info);
  check(hr >= 0 && info, "GetDecoderInfo", hr);
  hr = CALL(info, 11, (void*, guid*), &g);
  check(hr >= 0 && g.a == 0x1b7cfaf4, "CodecInfo::GetContainerFormat = PNG", hr);
  hr = CALL(dec, 12, (void*, uint32_t*), &n);
  check(hr >= 0 && n == 1, "GetFrameCount = 1", hr);
  hr = CALL(dec, 13, (void*, uint32_t, void**), 0, &frm);
  check(hr >= 0 && frm, "GetFrame(0)", hr);
  if (!frm) ExitProcess(1);
  hr = IWICBitmapSource_GetSize_Proxy(frm, &w, &h);
  check(hr >= 0 && w && h, "GetSize (proxy)", hr);
  outn("  largura ", w);
  outn("  altura ", h);
  hr = CALL(frm, 4, (void*, guid*), &g);
  check(hr >= 0, "GetPixelFormat", hr);
  outx("  formato (ultimo byte, 0f = BGRA, 0e = BGR) ", g.d[7]);
  hr = CALL(frm, 5, (void*, double*, double*), &dx, &dy);
  check(hr >= 0 && dx > 1, "GetResolution", hr);
  outn("  dpi x ", (uint64_t)(dx + 0.5));
  hr = CALL(frm, 9, (void*, uint32_t, void**, uint32_t*), 0, 0, &n);
  check(hr >= 0 && n == 0, "GetColorContexts = 0", hr);
  hr = CALL(frm, 8, (void*, void**), &info);
  check((uint32_t)hr == 0x88982F81u, "GetMetadataQueryReader = UNSUPPORTEDOPERATION", hr);
  /* conversor para PBGRA pelo proxy (double na pilha) */
  hr = CALL(f, 10, (void*, void**), &conv);
  check(hr >= 0 && conv, "CreateFormatConverter", hr);
  hr = IWICFormatConverter_Initialize_Proxy(conv, frm, &PBGRA, 0, 0, 0.0, 0);
  check(hr >= 0, "IWICFormatConverter_Initialize_Proxy(PBGRA)", hr);
  hr = IWICBitmapSource_CopyPixels_Proxy(conv, 0, w * 4, w * h * 4, buf);
  check(hr >= 0, "CopyPixels do conversor (proxy)", hr);
  for (s = 0, i = 0; i < w * h * 4; i++) s += buf[i];
  outn("  soma PBGRA ", s);
  {
    uint8_t* c = buf + ((h / 2) * w + w / 2) * 4;
    outn("  centro B ", c[0]);
    outn("  centro G ", c[1]);
    outn("  centro R ", c[2]);
    outn("  centro A ", c[3]);
  }
  /* sem conversao: BGRA/BGR do quadro */
  hr = CALL(frm, 7, (void*, const rect*, uint32_t, uint32_t, uint8_t*), 0, w * 4, w * h * 4, buf2);
  check(hr >= 0, "CopyPixels do quadro", hr);
  for (s = 0, i = 0; i < w * h * 4; i++) s += buf2[i];
  outn("  soma do quadro ", s);
  /* bitmap da fonte + Lock */
  hr = CALL(f, 18, (void*, void*, int, void**), conv, 1, &bmp);
  check(hr >= 0 && bmp, "CreateBitmapFromSource(conversor)", hr);
  hr = CALL(bmp, 8, (void*, const rect*, uint32_t, void**), 0, 1, &lock);
  check(hr >= 0 && lock, "IWICBitmap::Lock", hr);
  hr = CALL(lock, 4, (void*, uint32_t*), &stride);
  hr = CALL(lock, 5, (void*, uint32_t*, uint8_t**), &sz, &p);
  check(hr >= 0 && p, "Lock::GetDataPointer", hr);
  for (s = 0, i = 0; i < h; i++) {
    uint32_t k;
    for (k = 0; k < w * 4; k++) s += p[i * stride + k];
  }
  outn("  soma pelo Lock ", s);
  /* escala pela metade */
  hr = CALL(f, 11, (void*, void**), &sc);
  check(hr >= 0 && sc, "CreateBitmapScaler", hr);
  hr = CALL(sc, 8, (void*, void*, uint32_t, uint32_t, int), frm, w / 2, h / 2, 3);
  check(hr >= 0, "Scaler::Initialize(w/2, h/2, Fant)", hr);
  hr = CALL(sc, 7, (void*, const rect*, uint32_t, uint32_t, uint8_t*), 0, (w / 2) * 4, (w / 2) * (h / 2) * 4, buf2);
  check(hr >= 0, "CopyPixels da escala", hr);
  /* info do formato de pixel */
  hr = CALL(f, 6, (void*, const guid*, void**), &PBGRA, &ci);
  check(hr >= 0 && ci, "CreateComponentInfo(PBGRA)", hr);
  hr = CALL(ci, 0, (void*, const guid*, void**), &IID_PFI, &pfi);
  check(hr >= 0 && pfi, "QI IWICPixelFormatInfo", hr);
  hr = CALL(pfi, 13, (void*, uint32_t*), &bpp);
  check(hr >= 0 && bpp == 32, "GetBitsPerPixel = 32", hr);
  CALL(lock, 2, (void*));
  CALL(bmp, 2, (void*));
  CALL(sc, 2, (void*));
  CALL(conv, 2, (void*));
  CALL(frm, 2, (void*));
  CALL(dec, 2, (void*));
  CALL(st, 2, (void*));
  outn(fails ? "FALHAS: " : "TUDO CERTO, falhas: ", (uint64_t)fails);
  ExitProcess((uint32_t)fails);
}
