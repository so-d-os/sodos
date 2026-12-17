/* dshow.c - DirectShow minimo: a webcam do SODOS para quem lista e captura
 * pelo DirectShow (o WebRTC do Discord: device_info_ds.cc e
 * video_capture_ds.cc nao tem caminho pelo Media Foundation).
 *
 * A camera e a mesma do mf.c: modos MJPEG, quadros do kernel (k_cam_*) e o
 * JPEG com as tabelas de Huffman inseridas (wcam_* no mf.c).
 *
 *   lista    CoCreateInstance(CLSID_SystemDeviceEnum) -> ICreateDevEnum ->
 *            CreateClassEnumerator(VideoInputDeviceCategory) -> IEnumMoniker
 *            -> IMoniker: BindToStorage(IPropertyBag: FriendlyName,
 *            DevicePath) e BindToObject(IBaseFilter);
 *   formatos o pino de saida (IPin) responde IKsPropertySet (categoria
 *            PIN_CATEGORY_CAPTURE) e IAMStreamConfig (um modo por tamanho,
 *            AM_MEDIA_TYPE com VIDEOINFOHEADER e subtipo MJPG);
 *   captura  CoCreateInstance(CLSID_FilterGraph) -> IGraphBuilder (AddFilter,
 *            ConnectDirect, Disconnect) e IMediaControl (Run, Pause, Stop).
 *            O ConnectDirect chama o Connect do nosso pino, que chama o
 *            ReceiveConnection do pino de entrada do outro (o sink do WebRTC)
 *            e entrega o nosso IMemAllocator pelo NotifyAllocator. No Run, uma
 *            thread do Windows le os quadros e chama IMemInputPin::Receive com
 *            um IMediaSample.
 *
 * As vtables sao escritas a mao (o objeto generico do winrt.c passa no maximo
 * 6 argumentos e o IKsPropertySet::Get tem 7), e o QueryInterface so aceita as
 * interfaces daqui: o WebRTC testa IMediaSample2, IAMVideoControl e
 * IAMExtDevice e segue sem elas. So x64. */
#include <so.h>
#include <stddef.h>
#include <string.h>
#include "wine_int.h"

void* builtin_lookup(const char* name);
int wcam_modes(unsigned int (*out)[3], int max);
int wcam_open(int w, int h, int* maxlen);
int wcam_frame(void* buf, int max, int* seq, int ms);
int wcam_close(void);
uint32_t wcam_jpeg_fix(uint8_t* dst, const uint8_t* src, uint32_t n);
const wchar16* wcam_name(void);
const wchar16* wcam_link(void);

#define S_OK 0
#define S_FALSE 1
#define E_NOTIMPL ((int)0x80004001)
#define E_NOINTERFACE ((int)0x80004002)
#define E_POINTER ((int)0x80004003)
#define E_FAIL ((int)0x80004005)
#define E_UNEXPECTED ((int)0x8000FFFF)
#define E_OUTOFMEMORY ((int)0x8007000E)
#define E_INVALIDARG ((int)0x80070057)
#define E_PROP_ID_UNSUPPORTED ((int)0x80070490)
#define E_PROP_SET_UNSUPPORTED ((int)0x80070492)
#define VFW_E_INVALIDMEDIATYPE ((int)0x80040200)
#define VFW_E_ALREADY_CONNECTED ((int)0x80040204)
#define VFW_E_NOT_CONNECTED ((int)0x80040209)
#define VFW_E_NOT_FOUND ((int)0x80040216)
#define VFW_E_NO_TRANSPORT ((int)0x80040266)
#define VFW_E_MEDIA_TIME_NOT_SET ((int)0x80040251)

typedef uint8_t guid_t[16];
#define G(a, b, c, d0, d1, d2, d3, d4, d5, d6, d7)                                                     \
  {(uint8_t)(a), (uint8_t)((a) >> 8), (uint8_t)((a) >> 16), (uint8_t)((a) >> 24), (uint8_t)(b),        \
   (uint8_t)((b) >> 8), (uint8_t)(c), (uint8_t)((c) >> 8), d0, d1, d2, d3, d4, d5, d6, d7}
#define COMG(a) G(a, 0, 0, 0xc0, 0, 0, 0, 0, 0, 0, 0x46)
#define QG(a) G(a, 0x0ad4, 0x11ce, 0xb0, 0x3a, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70)
static const guid_t IID_IUnknown_ = COMG(0x00000000);
static const guid_t IID_IPersist_ = COMG(0x0000010c);
static const guid_t IID_IPersistStream_ = COMG(0x00000109);
static const guid_t IID_IMoniker_ = COMG(0x0000000f);
static const guid_t IID_IEnumMoniker_ = COMG(0x00000102);
static const guid_t IID_IPropertyBag_ = G(0x55272a00, 0x42cb, 0x11ce, 0x81, 0x35, 0x00, 0xaa, 0x00, 0x4b, 0xb8, 0x51);
static const guid_t CLSID_SystemDeviceEnum_ = G(0x62be5d10, 0x60eb, 0x11d0, 0xbd, 0x3b, 0x00, 0xa0, 0xc9, 0x11, 0xce, 0x86);
static const guid_t IID_ICreateDevEnum_ = G(0x29840822, 0x5b84, 0x11d0, 0xbd, 0x3b, 0x00, 0xa0, 0xc9, 0x11, 0xce, 0x86);
static const guid_t CLSID_VideoInputDeviceCategory_ =
    G(0x860bb310, 0x5d01, 0x11d0, 0xbd, 0x3b, 0x00, 0xa0, 0xc9, 0x11, 0xce, 0x86);
static const guid_t CLSID_FilterGraph_ = G(0xe436ebb3, 0x524f, 0x11ce, 0x9f, 0x53, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70);
static const guid_t CLSID_Proxy_ = G(0x17cca71b, 0xecd7, 0x11d0, 0xb9, 0x08, 0x00, 0xa0, 0xc9, 0x22, 0x31, 0x96);
static const guid_t IID_IPin_ = QG(0x56a86891);
static const guid_t IID_IEnumPins_ = QG(0x56a86892);
static const guid_t IID_IMediaSample_ = QG(0x56a8689a);
static const guid_t IID_IMemAllocator_ = QG(0x56a8689c);
static const guid_t IID_IMemInputPin_ = QG(0x56a8689d);
static const guid_t IID_IFilterGraph_ = QG(0x56a8689f);
static const guid_t IID_IBaseFilter_ = QG(0x56a86895);
static const guid_t IID_IMediaFilter_ = QG(0x56a86899);
static const guid_t IID_IGraphBuilder_ = QG(0x56a868a9);
static const guid_t IID_IMediaControl_ = QG(0x56a868b1);
static const guid_t IID_IEnumMediaTypes_ = G(0x89c31040, 0x846b, 0x11ce, 0x97, 0xd3, 0x00, 0xaa, 0x00, 0x55, 0x59, 0x5a);
static const guid_t IID_IKsPropertySet_ = G(0x31efac30, 0x515c, 0x11d0, 0xa9, 0xaa, 0x00, 0xaa, 0x00, 0x61, 0xbe, 0x93);
static const guid_t IID_IAMStreamConfig_ = G(0xc6e13340, 0x30ac, 0x11d0, 0xa1, 0x8c, 0x00, 0xa0, 0xc9, 0x11, 0x89, 0x56);
static const guid_t AMPROPSETID_Pin_ = G(0x9b00f101, 0x1567, 0x11d1, 0xb3, 0xf1, 0x00, 0xaa, 0x00, 0x37, 0x61, 0xc5);
static const guid_t PIN_CATEGORY_CAPTURE_ = G(0xfb6c4281, 0x0353, 0x11d1, 0x90, 0x5f, 0x00, 0x00, 0xc0, 0xcc, 0x16, 0xba);
static const guid_t MEDIATYPE_Video_ = G(0x73646976, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71);
static const guid_t MEDIASUBTYPE_MJPG_ = G(0x47504a4d, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71);
static const guid_t FORMAT_VideoInfo_ = G(0x05589f80, 0xc356, 0x11ce, 0xbf, 0x01, 0x00, 0xaa, 0x00, 0x55, 0x59, 0x5a);

static int geq(const void* a, const void* b) { return a && memcmp(a, b, 16) == 0; }

/* Metodo de um objeto de fora (o sink do WebRTC). HRESULT e 32 bits. */
#define VTF(o, n) ((*(void***)(o))[n])
typedef int(WINAPI* fn0)(void*);
typedef int(WINAPI* fn1)(void*, uintptr_t);
typedef int(WINAPI* fn2)(void*, uintptr_t, uintptr_t);
#define C0(o, n) ((fn0)VTF(o, n))(o)
#define C1(o, n, a) ((fn1)VTF(o, n))(o, (uintptr_t)(a))
#define C2(o, n, a, b) ((fn2)VTF(o, n))(o, (uintptr_t)(a), (uintptr_t)(b))
#define FROM(p, T, f) ((T*)((char*)(p) - offsetof(T, f)))

static void log_iid(const char* who, const uint8_t* g) {
  static const char hx[] = "0123456789abcdef";
  static const int ord[16] = {3, 2, 1, 0, -1, 5, 4, -1, 7, 6, -1, 8, 9, -1, 10, 11};
  char t[64];
  int o = 0, i;
  if (!g) return;
  for (i = 0; i < 16; i++) {
    if (ord[i] < 0) {
      t[o++] = '-';
      continue;
    }
    t[o++] = hx[g[ord[i]] >> 4];
    t[o++] = hx[g[ord[i]] & 15];
  }
  for (i = 12; i < 16; i++) {
    t[o++] = hx[g[i] >> 4];
    t[o++] = hx[g[i] & 15];
  }
  t[o] = 0;
  wlog(who, t);
}

static void* tm_alloc(size_t n) {
  void*(WINAPI * a)(size_t) = (void*(WINAPI*)(size_t))builtin_lookup("CoTaskMemAlloc");
  void* p = a ? a(n) : 0;
  if (p) memset(p, 0, n);
  return p;
}

static wchar16* tm_wstr(const wchar16* pre, const wchar16* s) {
  size_t a = 0, b = 0;
  wchar16* w;
  while (pre && pre[a]) a++;
  while (s[b]) b++;
  w = (wchar16*)tm_alloc((a + b + 1) * 2);
  if (!w) return 0;
  if (a) memcpy(w, pre, a * 2);
  memcpy(w + a, s, b * 2);
  w[a + b] = 0;
  return w;
}

static int weq8(const wchar16* w, const char* s) {
  if (!w) return 0;
  while (*s && *w == (wchar16)(unsigned char)*s) w++, s++;
  return !*s && !*w;
}

/* ---------- modos da webcam ---------- */

#define MODES 16
static unsigned int dmodes[MODES][3]; /* largura, altura, intervalo (100 ns) */
static int dn;

static int load_modes(void) {
  int n = wcam_modes(dmodes, MODES);
  if (n > 0) dn = n;
  return dn;
}

/* AM_MEDIA_TYPE (x64): majortype 0, subtype 16, bFixedSizeSamples 32,
 * bTemporalCompression 36, lSampleSize 40, formattype 44, pUnk 64,
 * cbFormat 72, pbFormat 80 (88 bytes). VIDEOINFOHEADER: rcSource 0,
 * rcTarget 16, dwBitRate 32, dwBitErrorRate 36, AvgTimePerFrame 40,
 * bmiHeader 48 (88 bytes). */
#define MT_SIZE 88
#define VIH_SIZE 88
static void fill_vih(uint8_t* v, int m, int64_t ival) {
  uint32_t w = dmodes[m][0], h = dmodes[m][1];
  if (ival <= 0) ival = dmodes[m][2];
  memset(v, 0, VIH_SIZE);
  *(uint32_t*)(v + 32) = (uint32_t)((uint64_t)w * h * 24u * (10000000u / (uint64_t)(ival ? ival : 333333)));
  *(int64_t*)(v + 40) = ival;
  *(uint32_t*)(v + 48) = 40;            /* biSize */
  *(int32_t*)(v + 52) = (int32_t)w;     /* biWidth */
  *(int32_t*)(v + 56) = (int32_t)h;     /* biHeight */
  *(uint16_t*)(v + 60) = 1;             /* biPlanes */
  *(uint16_t*)(v + 62) = 24;            /* biBitCount */
  *(uint32_t*)(v + 64) = 0x47504a4du;   /* biCompression 'MJPG' */
  *(uint32_t*)(v + 68) = w * h * 3u;    /* biSizeImage */
}
static void fill_mt(uint8_t* mt, uint8_t* vih, int m, int64_t ival) {
  memset(mt, 0, MT_SIZE);
  memcpy(mt, MEDIATYPE_Video_, 16);
  memcpy(mt + 16, MEDIASUBTYPE_MJPG_, 16);
  *(uint32_t*)(mt + 40) = dmodes[m][0] * dmodes[m][1] * 3u;
  memcpy(mt + 44, FORMAT_VideoInfo_, 16);
  *(uint32_t*)(mt + 72) = VIH_SIZE;
  *(uint8_t**)(mt + 80) = vih;
  fill_vih(vih, m, ival);
}
static uint8_t* alloc_mt(int m, int64_t ival) {
  uint8_t* mt = (uint8_t*)tm_alloc(MT_SIZE);
  uint8_t* v = (uint8_t*)tm_alloc(VIH_SIZE);
  if (!mt || !v) return 0;
  fill_mt(mt, v, m, ival);
  return mt;
}
/* Modo pedido num AM_MEDIA_TYPE (-1 se nao e um nosso). */
static int mt_mode(const uint8_t* mt, int64_t* ival) {
  const uint8_t* v;
  int i;
  if (!mt || !geq(mt, MEDIATYPE_Video_) || !geq(mt + 44, FORMAT_VideoInfo_)) return -1;
  if (!geq(mt + 16, MEDIASUBTYPE_MJPG_)) return -1;
  v = *(const uint8_t* const*)(mt + 80);
  if (!v || *(const uint32_t*)(mt + 72) < VIH_SIZE) return -1;
  for (i = 0; i < dn; i++) {
    int32_t h = *(const int32_t*)(v + 56);
    if (*(const int32_t*)(v + 52) == (int32_t)dmodes[i][0] && (h < 0 ? -h : h) == (int32_t)dmodes[i][1]) {
      if (ival) *ival = *(const int64_t*)(v + 40);
      return i;
    }
  }
  return -1;
}

/* ---------- o filtro de captura (IBaseFilter + pino + ...) ---------- */

struct filt {
  void** vt_filt;  /* IBaseFilter */
  void** vt_pin;   /* IPin (saida) */
  void** vt_ks;    /* IKsPropertySet do pino */
  void** vt_cfg;   /* IAMStreamConfig do pino */
  void** vt_alloc; /* IMemAllocator */
  void** vt_smp;   /* IMediaSample */
  volatile int refs;
  volatile int state; /* 0 parado, 1 pausa, 2 rodando */
  void* graph;        /* sem AddRef (regra do JoinFilterGraph) */
  wchar16 name[128];
  void* peer; /* IPin de entrada do outro */
  void* mip;  /* IMemInputPin dele */
  int mode;
  int64_t ival;
  volatile int run, alive;
  DWORD tid;
  uint8_t* buf;
  uint32_t len, max;
  int64_t tstart;
};

static uint32_t f_addref(struct filt* f) { return (uint32_t)__sync_add_and_fetch(&f->refs, 1); }
static uint32_t f_release(struct filt* f) {
  int r = __sync_sub_and_fetch(&f->refs, 1);
  return r < 0 ? 0 : (uint32_t)r; /* fica ate o fim do processo (thread e sink podem segurar) */
}

static int pin_qi(struct filt* f, const uint8_t* iid, void** out);

/* --- IBaseFilter --- */
#define FF(t) FROM(t, struct filt, vt_filt)
static int WINAPI bf_QI(void* t, const uint8_t* iid, void** out) {
  struct filt* f = FF(t);
  if (!out) return E_POINTER;
  if (geq(iid, IID_IUnknown_) || geq(iid, IID_IPersist_) || geq(iid, IID_IMediaFilter_) ||
      geq(iid, IID_IBaseFilter_)) {
    *out = &f->vt_filt;
    f_addref(f);
    return S_OK;
  }
  *out = 0;
  log_iid("DS: filtro sem a interface ", iid);
  return E_NOINTERFACE;
}
static uint32_t WINAPI bf_AddRef(void* t) { return f_addref(FF(t)); }
static uint32_t WINAPI bf_Release(void* t) { return f_release(FF(t)); }
static int WINAPI bf_GetClassID(void* t, uint8_t* clsid) {
  (void)t;
  if (!clsid) return E_POINTER;
  memcpy(clsid, CLSID_Proxy_, 16);
  return S_OK;
}

static WINAPI DWORD cap_main(void* p);

static void stream_stop(struct filt* f) {
  DWORD(WINAPI * cur)(void) = (DWORD(WINAPI*)(void))builtin_lookup("GetCurrentThreadId");
  int i;
  f->run = 0;
  if (cur && f->alive && cur() == f->tid) return; /* parado de dentro do Receive */
  for (i = 0; f->alive && i < 100; i++) k_futex_wait(&f->alive, 1, 50);
  if (f->alive) wlog("DS: a thread de captura nao parou em 5 s", 0);
}
static void stream_start(struct filt* f) {
  HANDLE(WINAPI * ct)(void*, size_t, void*, void*, DWORD, DWORD*) =
      (HANDLE(WINAPI*)(void*, size_t, void*, void*, DWORD, DWORD*))builtin_lookup("CreateThread");
  if (f->alive || !f->mip || !ct) return;
  f->run = 1;
  f->alive = 1;
  if (!ct(0, 0, (void*)cap_main, f, 0, &f->tid)) {
    f->alive = 0;
    f->run = 0;
    wlog("DS: CreateThread falhou", 0);
  }
}

static int WINAPI bf_Stop(void* t) {
  struct filt* f = FF(t);
  stream_stop(f);
  f->state = 0;
  return S_OK;
}
static int WINAPI bf_Pause(void* t) {
  struct filt* f = FF(t);
  stream_stop(f); /* fonte ao vivo: sem quadros na pausa */
  f->state = 1;
  return S_OK;
}
static int WINAPI bf_Run(void* t, int64_t start) {
  struct filt* f = FF(t);
  (void)start;
  f->state = 2;
  stream_start(f);
  return S_OK;
}
static int WINAPI bf_GetState(void* t, DWORD ms, int* st) {
  (void)ms;
  if (!st) return E_POINTER;
  *st = FF(t)->state;
  return S_OK;
}
static int WINAPI bf_SetSyncSource(void* t, void* clock) {
  (void)t;
  (void)clock;
  return S_OK;
}
static int WINAPI bf_GetSyncSource(void* t, void** clock) {
  (void)t;
  if (!clock) return E_POINTER;
  *clock = 0;
  return S_OK;
}

/* IEnumPins: um pino so. */
struct penum {
  void** vt;
  volatile int refs;
  struct filt* f;
  int pos;
};
static void* penum_vt[7];
static void* penum_new(struct filt* f, int pos) {
  struct penum* e = (struct penum*)wzalloc(sizeof(*e));
  if (!e) return 0;
  e->vt = penum_vt;
  e->refs = 1;
  e->f = f;
  e->pos = pos;
  f_addref(f);
  return e;
}
static int WINAPI pe_QI(void* t, const uint8_t* iid, void** out) {
  if (!out) return E_POINTER;
  if (geq(iid, IID_IUnknown_) || geq(iid, IID_IEnumPins_)) {
    *out = t;
    __sync_add_and_fetch(&((struct penum*)t)->refs, 1);
    return S_OK;
  }
  *out = 0;
  return E_NOINTERFACE;
}
static uint32_t WINAPI pe_AddRef(void* t) { return (uint32_t)__sync_add_and_fetch(&((struct penum*)t)->refs, 1); }
static uint32_t WINAPI pe_Release(void* t) {
  struct penum* e = (struct penum*)t;
  int r = __sync_sub_and_fetch(&e->refs, 1);
  if (r == 0) {
    f_release(e->f);
    k_free(e);
  }
  return r < 0 ? 0 : (uint32_t)r;
}
static int WINAPI pe_Next(void* t, DWORD n, void** pins, DWORD* got) {
  struct penum* e = (struct penum*)t;
  DWORD k = 0;
  if (!pins) return E_POINTER;
  if (n > 0 && e->pos == 0) {
    pins[0] = &e->f->vt_pin;
    f_addref(e->f);
    e->pos = 1;
    k = 1;
  }
  if (got) *got = k;
  return k == n ? S_OK : S_FALSE;
}
static int WINAPI pe_Skip(void* t, DWORD n) {
  struct penum* e = (struct penum*)t;
  e->pos += (int)n;
  return e->pos <= 1 ? S_OK : S_FALSE;
}
static int WINAPI pe_Reset(void* t) {
  ((struct penum*)t)->pos = 0;
  return S_OK;
}
static int WINAPI pe_Clone(void* t, void** out) {
  struct penum* e = (struct penum*)t;
  if (!out) return E_POINTER;
  *out = penum_new(e->f, e->pos);
  return *out ? S_OK : E_OUTOFMEMORY;
}
static void* penum_vt[7] = {(void*)pe_QI, (void*)pe_AddRef, (void*)pe_Release, (void*)pe_Next,
                            (void*)pe_Skip, (void*)pe_Reset, (void*)pe_Clone};

static int WINAPI bf_EnumPins(void* t, void** out) {
  if (!out) return E_POINTER;
  *out = penum_new(FF(t), 0);
  return *out ? S_OK : E_OUTOFMEMORY;
}
static int WINAPI bf_FindPin(void* t, const wchar16* id, void** out) {
  struct filt* f = FF(t);
  (void)id;
  if (!out) return E_POINTER;
  *out = &f->vt_pin;
  f_addref(f);
  return S_OK;
}
/* FILTER_INFO: WCHAR achName[128]; IFilterGraph* pGraph (offset 256). */
static int WINAPI bf_QueryFilterInfo(void* t, uint8_t* fi) {
  struct filt* f = FF(t);
  if (!fi) return E_POINTER;
  memcpy(fi, f->name, 256);
  *(void**)(fi + 256) = f->graph;
  if (f->graph) C0(f->graph, 1);
  return S_OK;
}
static int WINAPI bf_JoinFilterGraph(void* t, void* graph, const wchar16* name) {
  struct filt* f = FF(t);
  int i;
  f->graph = graph;
  memset(f->name, 0, sizeof(f->name));
  for (i = 0; name && name[i] && i < 127; i++) f->name[i] = name[i];
  return S_OK;
}
static int WINAPI bf_QueryVendorInfo(void* t, wchar16** out) {
  (void)t;
  if (out) *out = 0;
  return E_NOTIMPL;
}
static void* bf_vt[15] = {(void*)bf_QI,           (void*)bf_AddRef,        (void*)bf_Release,
                          (void*)bf_GetClassID,   (void*)bf_Stop,          (void*)bf_Pause,
                          (void*)bf_Run,          (void*)bf_GetState,      (void*)bf_SetSyncSource,
                          (void*)bf_GetSyncSource, (void*)bf_EnumPins,     (void*)bf_FindPin,
                          (void*)bf_QueryFilterInfo, (void*)bf_JoinFilterGraph, (void*)bf_QueryVendorInfo};

/* --- IPin (saida) --- */
#define FP(t) FROM(t, struct filt, vt_pin)
static int WINAPI pin_QI_(void* t, const uint8_t* iid, void** out) { return pin_qi(FP(t), iid, out); }
static uint32_t WINAPI pin_AddRef(void* t) { return f_addref(FP(t)); }
static uint32_t WINAPI pin_Release(void* t) { return f_release(FP(t)); }

static int WINAPI pin_Connect(void* t, void* recv, const uint8_t* want) {
  struct filt* f = FP(t);
  uint8_t mt[MT_SIZE], vih[VIH_SIZE];
  void* mip = 0;
  int64_t iv = 0;
  int r, m;
  if (!recv) return E_POINTER;
  if (f->peer) return VFW_E_ALREADY_CONNECTED;
  if (!dn) return VFW_E_NO_TRANSPORT;
  if (want && (m = mt_mode(want, &iv)) >= 0) {
    f->mode = m;
    f->ival = iv;
  }
  fill_mt(mt, vih, f->mode, f->ival);
  r = C2(recv, 4, t, mt); /* ReceiveConnection */
  if (r < 0) {
    wlogx("DS: ReceiveConnection recusou ", (uint32_t)r);
    return r;
  }
  r = C2(recv, 0, IID_IMemInputPin_, &mip);
  if (r < 0 || !mip) {
    C0(recv, 5); /* Disconnect */
    wlog("DS: o pino de entrada nao tem IMemInputPin", 0);
    return VFW_E_NO_TRANSPORT;
  }
  C2(mip, 4, &f->vt_alloc, 0); /* NotifyAllocator(nosso, FALSE) */
  C0(recv, 1);
  f->peer = recv;
  f->mip = mip;
  wlogx("DS: pino ligado, largura ", dmodes[f->mode][0]);
  wlogx("DS: altura ", dmodes[f->mode][1]);
  return S_OK;
}
static int WINAPI pin_ReceiveConnection(void* t, void* from, const uint8_t* mt) {
  (void)t;
  (void)from;
  (void)mt;
  return E_UNEXPECTED; /* pino de saida */
}
static int WINAPI pin_Disconnect(void* t) {
  struct filt* f = FP(t);
  void *p = f->peer, *m = f->mip;
  if (!p) return S_FALSE;
  stream_stop(f);
  f->peer = 0;
  f->mip = 0;
  if (m) C0(m, 2);
  C0(p, 2);
  return S_OK;
}
static int WINAPI pin_ConnectedTo(void* t, void** out) {
  struct filt* f = FP(t);
  if (!out) return E_POINTER;
  *out = f->peer;
  if (!f->peer) return VFW_E_NOT_CONNECTED;
  C0(f->peer, 1);
  return S_OK;
}
static int WINAPI pin_ConnectionMediaType(void* t, uint8_t* mt) {
  struct filt* f = FP(t);
  uint8_t* v;
  if (!mt) return E_POINTER;
  memset(mt, 0, MT_SIZE);
  if (!f->peer) return VFW_E_NOT_CONNECTED;
  v = (uint8_t*)tm_alloc(VIH_SIZE);
  if (!v) return E_OUTOFMEMORY;
  fill_mt(mt, v, f->mode, f->ival);
  return S_OK;
}
/* PIN_INFO: IBaseFilter* pFilter; PIN_DIRECTION dir (8); WCHAR achName[128] (12). */
static int WINAPI pin_QueryPinInfo(void* t, uint8_t* pi) {
  static const char nm[] = "Capture";
  struct filt* f = FP(t);
  int i;
  if (!pi) return E_POINTER;
  memset(pi, 0, 12 + 256);
  *(void**)pi = &f->vt_filt;
  f_addref(f);
  *(int*)(pi + 8) = 1;
  for (i = 0; nm[i]; i++) ((wchar16*)(pi + 12))[i] = (wchar16)nm[i];
  return S_OK;
}
static int WINAPI pin_QueryDirection(void* t, int* d) {
  (void)t;
  if (!d) return E_POINTER;
  *d = 1; /* PINDIR_OUTPUT */
  return S_OK;
}
static int WINAPI pin_QueryId(void* t, wchar16** out) {
  static const wchar16 id[] = {'0', 0};
  (void)t;
  if (!out) return E_POINTER;
  *out = tm_wstr(0, id);
  return *out ? S_OK : E_OUTOFMEMORY;
}
static int WINAPI pin_QueryAccept(void* t, const uint8_t* mt) {
  (void)t;
  return mt_mode(mt, 0) >= 0 ? S_OK : S_FALSE;
}

/* IEnumMediaTypes: um AM_MEDIA_TYPE por modo. */
struct menum {
  void** vt;
  volatile int refs;
  int pos;
};
static void* menum_vt[7];
static void* menum_new(int pos) {
  struct menum* e = (struct menum*)wzalloc(sizeof(*e));
  if (!e) return 0;
  e->vt = menum_vt;
  e->refs = 1;
  e->pos = pos;
  return e;
}
static int WINAPI me_QI(void* t, const uint8_t* iid, void** out) {
  if (!out) return E_POINTER;
  if (geq(iid, IID_IUnknown_) || geq(iid, IID_IEnumMediaTypes_)) {
    *out = t;
    __sync_add_and_fetch(&((struct menum*)t)->refs, 1);
    return S_OK;
  }
  *out = 0;
  return E_NOINTERFACE;
}
static uint32_t WINAPI me_AddRef(void* t) { return (uint32_t)__sync_add_and_fetch(&((struct menum*)t)->refs, 1); }
static uint32_t WINAPI me_Release(void* t) {
  int r = __sync_sub_and_fetch(&((struct menum*)t)->refs, 1);
  if (r == 0) k_free(t);
  return r < 0 ? 0 : (uint32_t)r;
}
static int WINAPI me_Next(void* t, DWORD n, uint8_t** mts, DWORD* got) {
  struct menum* e = (struct menum*)t;
  DWORD k = 0;
  if (!mts) return E_POINTER;
  while (k < n && e->pos < dn) {
    mts[k] = alloc_mt(e->pos, 0);
    if (!mts[k]) break;
    k++;
    e->pos++;
  }
  if (got) *got = k;
  return k == n ? S_OK : S_FALSE;
}
static int WINAPI me_Skip(void* t, DWORD n) {
  struct menum* e = (struct menum*)t;
  e->pos += (int)n;
  return e->pos <= dn ? S_OK : S_FALSE;
}
static int WINAPI me_Reset(void* t) {
  ((struct menum*)t)->pos = 0;
  return S_OK;
}
static int WINAPI me_Clone(void* t, void** out) {
  if (!out) return E_POINTER;
  *out = menum_new(((struct menum*)t)->pos);
  return *out ? S_OK : E_OUTOFMEMORY;
}
static void* menum_vt[7] = {(void*)me_QI, (void*)me_AddRef, (void*)me_Release, (void*)me_Next,
                            (void*)me_Skip, (void*)me_Reset, (void*)me_Clone};

static int WINAPI pin_EnumMediaTypes(void* t, void** out) {
  (void)t;
  if (!out) return E_POINTER;
  *out = menum_new(0);
  return *out ? S_OK : E_OUTOFMEMORY;
}
static int WINAPI pin_QueryInternalConnections(void* t, void** pins, DWORD* n) {
  (void)t;
  (void)pins;
  (void)n;
  return E_NOTIMPL;
}
static int WINAPI pin_Unexpected(void* t) {
  (void)t;
  return E_UNEXPECTED;
}
static int WINAPI pin_NewSegment(void* t, int64_t a, int64_t b, double r) {
  (void)t;
  (void)a;
  (void)b;
  (void)r;
  return S_OK;
}
static void* pin_vt[18] = {(void*)pin_QI_,
                           (void*)pin_AddRef,
                           (void*)pin_Release,
                           (void*)pin_Connect,
                           (void*)pin_ReceiveConnection,
                           (void*)pin_Disconnect,
                           (void*)pin_ConnectedTo,
                           (void*)pin_ConnectionMediaType,
                           (void*)pin_QueryPinInfo,
                           (void*)pin_QueryDirection,
                           (void*)pin_QueryId,
                           (void*)pin_QueryAccept,
                           (void*)pin_EnumMediaTypes,
                           (void*)pin_QueryInternalConnections,
                           (void*)pin_Unexpected, /* EndOfStream */
                           (void*)pin_Unexpected, /* BeginFlush */
                           (void*)pin_Unexpected, /* EndFlush */
                           (void*)pin_NewSegment};

/* --- IKsPropertySet do pino: so a categoria (PIN_CATEGORY_CAPTURE) --- */
#define FK(t) FROM(t, struct filt, vt_ks)
static int WINAPI ks_QI(void* t, const uint8_t* iid, void** out) { return pin_qi(FK(t), iid, out); }
static uint32_t WINAPI ks_AddRef(void* t) { return f_addref(FK(t)); }
static uint32_t WINAPI ks_Release(void* t) { return f_release(FK(t)); }
static int WINAPI ks_Set(void* t, const uint8_t* set, DWORD id, void* inst, DWORD ninst, void* data, DWORD ndata) {
  (void)t;
  (void)set;
  (void)id;
  (void)inst;
  (void)ninst;
  (void)data;
  (void)ndata;
  return E_PROP_ID_UNSUPPORTED;
}
static int WINAPI ks_Get(void* t, const uint8_t* set, DWORD id, void* inst, DWORD ninst, void* data, DWORD ndata,
                         DWORD* ret) {
  (void)t;
  (void)inst;
  (void)ninst;
  if (!geq(set, AMPROPSETID_Pin_)) return E_PROP_SET_UNSUPPORTED;
  if (id != 0) return E_PROP_ID_UNSUPPORTED; /* AMPROPERTY_PIN_CATEGORY */
  if (!data || ndata < 16) return E_INVALIDARG;
  memcpy(data, PIN_CATEGORY_CAPTURE_, 16);
  if (ret) *ret = 16;
  return S_OK;
}
static int WINAPI ks_QuerySupported(void* t, const uint8_t* set, DWORD id, DWORD* sup) {
  (void)t;
  if (!geq(set, AMPROPSETID_Pin_)) return E_PROP_SET_UNSUPPORTED;
  if (id != 0) return E_PROP_ID_UNSUPPORTED;
  if (sup) *sup = 1; /* KSPROPERTY_SUPPORT_GET */
  return S_OK;
}
static void* ks_vt[6] = {(void*)ks_QI,  (void*)ks_AddRef, (void*)ks_Release,
                         (void*)ks_Set, (void*)ks_Get,    (void*)ks_QuerySupported};

/* --- IAMStreamConfig do pino --- */
#define FC(t) FROM(t, struct filt, vt_cfg)
static int WINAPI cfg_QI(void* t, const uint8_t* iid, void** out) { return pin_qi(FC(t), iid, out); }
static uint32_t WINAPI cfg_AddRef(void* t) { return f_addref(FC(t)); }
static uint32_t WINAPI cfg_Release(void* t) { return f_release(FC(t)); }
static int WINAPI cfg_SetFormat(void* t, const uint8_t* mt) {
  struct filt* f = FC(t);
  int64_t iv = 0;
  int m;
  if (!mt) {
    f->mode = 0;
    f->ival = 0;
    return S_OK;
  }
  m = mt_mode(mt, &iv);
  if (m < 0) {
    wlog("DS: SetFormat com um tipo que a webcam nao tem", 0);
    return VFW_E_INVALIDMEDIATYPE;
  }
  f->mode = m;
  f->ival = iv > 0 ? iv : 0;
  wlogx("DS: SetFormat largura ", dmodes[m][0]);
  return S_OK;
}
static int WINAPI cfg_GetFormat(void* t, uint8_t** out) {
  struct filt* f = FC(t);
  if (!out) return E_POINTER;
  if (!dn) return E_FAIL;
  *out = alloc_mt(f->mode, f->ival);
  return *out ? S_OK : E_OUTOFMEMORY;
}
static int WINAPI cfg_GetNumberOfCapabilities(void* t, int* count, int* size) {
  (void)t;
  if (!count || !size) return E_POINTER;
  *count = dn;
  *size = 128; /* sizeof(VIDEO_STREAM_CONFIG_CAPS) */
  return S_OK;
}
/* VIDEO_STREAM_CONFIG_CAPS (128 bytes): guid 0, VideoStandard 16, InputSize 20,
 * Min/MaxCroppingSize 28/36, CropGranularity/Align 44..56, Min/MaxOutputSize
 * 60/68, OutputGranularity 76/80, Stretch/ShrinkTaps 84..96, Min/Max
 * FrameInterval 104/112, Min/MaxBitsPerSecond 120/124. */
static int WINAPI cfg_GetStreamCaps(void* t, int i, uint8_t** out, uint8_t* caps) {
  uint32_t w, h, iv;
  int k;
  (void)t;
  if (!out || !caps) return E_POINTER;
  if (i < 0 || i >= dn) return S_FALSE;
  w = dmodes[i][0];
  h = dmodes[i][1];
  iv = dmodes[i][2];
  *out = alloc_mt(i, 0);
  if (!*out) return E_OUTOFMEMORY;
  memset(caps, 0, 128);
  memcpy(caps, FORMAT_VideoInfo_, 16);
  for (k = 20; k <= 68; k += 8) {
    if (k == 44 || k == 52) continue;
    *(uint32_t*)(caps + k) = w;
    *(uint32_t*)(caps + k + 4) = h;
  }
  *(uint32_t*)(caps + 44) = 1;
  *(uint32_t*)(caps + 48) = 1;
  *(uint32_t*)(caps + 52) = 1;
  *(uint32_t*)(caps + 56) = 1;
  *(uint32_t*)(caps + 76) = 1;
  *(uint32_t*)(caps + 80) = 1;
  *(int64_t*)(caps + 104) = iv;
  *(int64_t*)(caps + 112) = 10000000;
  *(uint32_t*)(caps + 120) = 1;
  *(uint32_t*)(caps + 124) = (uint32_t)((uint64_t)w * h * 24u * (10000000u / (iv ? iv : 333333u)));
  return S_OK;
}
static void* cfg_vt[7] = {(void*)cfg_QI,        (void*)cfg_AddRef,
                          (void*)cfg_Release,   (void*)cfg_SetFormat,
                          (void*)cfg_GetFormat, (void*)cfg_GetNumberOfCapabilities,
                          (void*)cfg_GetStreamCaps};

static int pin_qi(struct filt* f, const uint8_t* iid, void** out) {
  if (!out) return E_POINTER;
  *out = 0;
  if (geq(iid, IID_IUnknown_) || geq(iid, IID_IPin_))
    *out = &f->vt_pin;
  else if (geq(iid, IID_IKsPropertySet_))
    *out = &f->vt_ks;
  else if (geq(iid, IID_IAMStreamConfig_))
    *out = &f->vt_cfg;
  if (!*out) {
    log_iid("DS: pino sem a interface ", iid);
    return E_NOINTERFACE;
  }
  f_addref(f);
  return S_OK;
}

/* --- IMemAllocator (so para o NotifyAllocator: os quadros saem da thread) --- */
#define FA(t) FROM(t, struct filt, vt_alloc)
static int WINAPI al_QI(void* t, const uint8_t* iid, void** out) {
  struct filt* f = FA(t);
  if (!out) return E_POINTER;
  if (geq(iid, IID_IUnknown_) || geq(iid, IID_IMemAllocator_)) {
    *out = &f->vt_alloc;
    f_addref(f);
    return S_OK;
  }
  *out = 0;
  return E_NOINTERFACE;
}
static uint32_t WINAPI al_AddRef(void* t) { return f_addref(FA(t)); }
static uint32_t WINAPI al_Release(void* t) { return f_release(FA(t)); }
/* ALLOCATOR_PROPERTIES: cBuffers, cbBuffer, cbAlign, cbPrefix */
static int WINAPI al_SetProperties(void* t, const int32_t* req, int32_t* act) {
  (void)t;
  if (!req || !act) return E_POINTER;
  memcpy(act, req, 16);
  return S_OK;
}
static int WINAPI al_GetProperties(void* t, int32_t* p) {
  struct filt* f = FA(t);
  if (!p) return E_POINTER;
  p[0] = 1;
  p[1] = (int32_t)(f->max ? f->max : dmodes[f->mode][0] * dmodes[f->mode][1] * 3u);
  p[2] = 1;
  p[3] = 0;
  return S_OK;
}
static int WINAPI al_Ok(void* t) {
  (void)t;
  return S_OK;
}
static int WINAPI al_GetBuffer(void* t, void** smp, int64_t* a, int64_t* b, DWORD fl) {
  struct filt* f = FA(t);
  (void)a;
  (void)b;
  (void)fl;
  if (!smp) return E_POINTER;
  *smp = &f->vt_smp;
  f_addref(f);
  return S_OK;
}
static int WINAPI al_ReleaseBuffer(void* t, void* smp) {
  (void)t;
  (void)smp;
  return S_OK;
}
static void* al_vt[9] = {(void*)al_QI,     (void*)al_AddRef,    (void*)al_Release,
                         (void*)al_SetProperties, (void*)al_GetProperties, (void*)al_Ok,
                         (void*)al_Ok,     (void*)al_GetBuffer, (void*)al_ReleaseBuffer};

/* --- IMediaSample (um, reaproveitado: o Receive do WebRTC e sincrono) --- */
#define FS(t) FROM(t, struct filt, vt_smp)
static int WINAPI sm_QI(void* t, const uint8_t* iid, void** out) {
  struct filt* f = FS(t);
  if (!out) return E_POINTER;
  if (geq(iid, IID_IUnknown_) || geq(iid, IID_IMediaSample_)) {
    *out = &f->vt_smp;
    f_addref(f);
    return S_OK;
  }
  *out = 0; /* IMediaSample2: o WebRTC le as propriedades uma a uma */
  return E_NOINTERFACE;
}
static uint32_t WINAPI sm_AddRef(void* t) { return f_addref(FS(t)); }
static uint32_t WINAPI sm_Release(void* t) { return f_release(FS(t)); }
static int WINAPI sm_GetPointer(void* t, uint8_t** p) {
  if (!p) return E_POINTER;
  *p = FS(t)->buf;
  return S_OK;
}
static int WINAPI sm_GetSize(void* t) { return (int)FS(t)->max; }
static int WINAPI sm_GetTime(void* t, int64_t* a, int64_t* b) {
  struct filt* f = FS(t);
  if (a) *a = f->tstart;
  if (b) *b = f->tstart + (f->ival > 0 ? f->ival : (int64_t)dmodes[f->mode][2]);
  return S_OK;
}
static int WINAPI sm_Ok1(void* t, uintptr_t a) {
  (void)t;
  (void)a;
  return S_OK;
}
static int WINAPI sm_Ok2(void* t, uintptr_t a, uintptr_t b) {
  (void)t;
  (void)a;
  (void)b;
  return S_OK;
}
static int WINAPI sm_Yes(void* t) {
  (void)t;
  return S_OK;
}
static int WINAPI sm_No(void* t) {
  (void)t;
  return S_FALSE;
}
static int WINAPI sm_GetActualDataLength(void* t) { return (int)FS(t)->len; }
static int WINAPI sm_SetActualDataLength(void* t, int32_t n) {
  struct filt* f = FS(t);
  if (n < 0 || (uint32_t)n > f->max) return E_INVALIDARG;
  f->len = (uint32_t)n;
  return S_OK;
}
static int WINAPI sm_GetMediaType(void* t, void** mt) {
  (void)t;
  if (mt) *mt = 0;
  return S_FALSE; /* o tipo nao mudou */
}
static int WINAPI sm_GetMediaTime(void* t, int64_t* a, int64_t* b) {
  (void)t;
  (void)a;
  (void)b;
  return VFW_E_MEDIA_TIME_NOT_SET;
}
static void* sm_vt[19] = {(void*)sm_QI,         (void*)sm_AddRef,
                          (void*)sm_Release,    (void*)sm_GetPointer,
                          (void*)sm_GetSize,    (void*)sm_GetTime,
                          (void*)sm_Ok2,        /* SetTime */
                          (void*)sm_Yes,        /* IsSyncPoint: todo quadro MJPEG */
                          (void*)sm_Ok1,        /* SetSyncPoint */
                          (void*)sm_No,         /* IsPreroll */
                          (void*)sm_Ok1,        /* SetPreroll */
                          (void*)sm_GetActualDataLength,
                          (void*)sm_SetActualDataLength,
                          (void*)sm_GetMediaType,
                          (void*)sm_Ok1,        /* SetMediaType */
                          (void*)sm_No,         /* IsDiscontinuity */
                          (void*)sm_Ok1,        /* SetDiscontinuity */
                          (void*)sm_GetMediaTime,
                          (void*)sm_Ok2};       /* SetMediaTime */

/* Thread de captura (do Windows, com TEB: o Receive e codigo do WebRTC). */
static WINAPI DWORD cap_main(void* p) {
  struct filt* f = (struct filt*)p;
  uint8_t* raw = 0;
  int maxlen = 0, seq = 0, r, sent = 0;
  uint32_t t0 = k_ms();
  r = wcam_open((int)dmodes[f->mode][0], (int)dmodes[f->mode][1], &maxlen);
  if (r != 0) {
    wlogx("DS: k_cam_open recusou ", (uint64_t)(uint32_t)r);
    goto out;
  }
  raw = (uint8_t*)k_malloc((unsigned)maxlen);
  f->buf = (uint8_t*)k_malloc((unsigned)maxlen + 1024u);
  f->max = (uint32_t)maxlen + 1024u;
  if (!raw || !f->buf) {
    wlog("DS: sem memoria para os quadros", 0);
    goto close;
  }
  wlogx("DS: captura ligada, quadro maximo ", (uint64_t)maxlen);
  while (f->run) {
    void* mip = f->mip;
    r = wcam_frame(raw, maxlen, &seq, 300);
    if (r < 0) {
      wlog("DS: a webcam parou no meio", 0);
      break;
    }
    if (r == 0 || !mip || !f->run) continue;
    f->len = wcam_jpeg_fix(f->buf, raw, (uint32_t)r);
    f->tstart = (int64_t)(k_ms() - t0) * 10000;
    r = C1(mip, 6, &f->vt_smp); /* IMemInputPin::Receive */
    if (++sent == 1) {
      wlogx("DS: primeiro quadro entregue, bytes ", f->len);
      wlogx("DS: Receive devolveu ", (uint32_t)r);
    }
  }
close:
  wcam_close();
  k_free(raw);
  k_free(f->buf);
  f->buf = 0;
  f->max = 0;
out:
  wlogx("DS: captura parada; quadros entregues ", (uint64_t)sent);
  f->alive = 0;
  k_futex_wake(&f->alive, 8);
  return 0;
}

static struct filt* filt_new(void) {
  struct filt* f = (struct filt*)wzalloc(sizeof(*f));
  if (!f) return 0;
  f->vt_filt = bf_vt;
  f->vt_pin = pin_vt;
  f->vt_ks = ks_vt;
  f->vt_cfg = cfg_vt;
  f->vt_alloc = al_vt;
  f->vt_smp = sm_vt;
  f->refs = 1;
  return f;
}

/* ---------- IPropertyBag e IMoniker da webcam ---------- */

struct simple {
  void** vt;
  volatile int refs;
  int pos, count;
};
static uint32_t WINAPI s_AddRef(void* t) { return (uint32_t)__sync_add_and_fetch(&((struct simple*)t)->refs, 1); }
static uint32_t WINAPI s_Release(void* t) {
  int r = __sync_sub_and_fetch(&((struct simple*)t)->refs, 1);
  if (r == 0) k_free(t);
  return r < 0 ? 0 : (uint32_t)r;
}
static void* s_new(void** vt) {
  struct simple* s = (struct simple*)wzalloc(sizeof(*s));
  if (!s) return 0;
  s->vt = vt;
  s->refs = 1;
  return s;
}
static int s_qi(void* t, const uint8_t* iid, void** out, const uint8_t* a, const uint8_t* b, const uint8_t* c) {
  if (!out) return E_POINTER;
  if (geq(iid, IID_IUnknown_) || geq(iid, a) || (b && geq(iid, b)) || (c && geq(iid, c))) {
    *out = t;
    s_AddRef(t);
    return S_OK;
  }
  *out = 0;
  return E_NOINTERFACE;
}

static int WINAPI pb_QI(void* t, const uint8_t* iid, void** out) { return s_qi(t, iid, out, IID_IPropertyBag_, 0, 0); }
/* VARIANT (x64): vt em 0, valor em 8. */
static int WINAPI pb_Read(void* t, const wchar16* name, uint8_t* var, void* errlog) {
  void*(WINAPI * sas)(const wchar16*) = (void*(WINAPI*)(const wchar16*))builtin_lookup("SysAllocString");
  const wchar16* v = 0;
  (void)t;
  (void)errlog;
  if (!name || !var) return E_POINTER;
  if (weq8(name, "FriendlyName"))
    v = wcam_name();
  else if (weq8(name, "DevicePath"))
    v = wcam_link();
  if (!v || !sas) return E_FAIL; /* Description, CLSID, WaveInID...: nao tem */
  *(uint16_t*)var = 8;          /* VT_BSTR */
  *(void**)(var + 8) = sas(v);
  return S_OK;
}
static int WINAPI pb_Write(void* t, const wchar16* name, void* var) {
  (void)t;
  (void)name;
  (void)var;
  return E_FAIL;
}
static void* pb_vt[5] = {(void*)pb_QI, (void*)s_AddRef, (void*)s_Release, (void*)pb_Read, (void*)pb_Write};

static int WINAPI mk_QI(void* t, const uint8_t* iid, void** out) {
  return s_qi(t, iid, out, IID_IMoniker_, IID_IPersistStream_, IID_IPersist_);
}
static int WINAPI mk_NotImpl(void* t) {
  (void)t;
  return E_NOTIMPL;
}
static int WINAPI mk_GetClassID(void* t, uint8_t* clsid) {
  /* CLSID_CDeviceMoniker {4315D437-5B8C-11D0-BD3B-00A0C911CE86} */
  static const guid_t dm = G(0x4315d437, 0x5b8c, 0x11d0, 0xbd, 0x3b, 0x00, 0xa0, 0xc9, 0x11, 0xce, 0x86);
  (void)t;
  if (!clsid) return E_POINTER;
  memcpy(clsid, dm, 16);
  return S_OK;
}
static int WINAPI mk_BindToObject(void* t, void* bc, void* left, const uint8_t* iid, void** out) {
  struct filt* f;
  int r;
  (void)t;
  (void)bc;
  (void)left;
  if (!out) return E_POINTER;
  *out = 0;
  f = filt_new();
  if (!f) return E_OUTOFMEMORY;
  load_modes();
  r = bf_QI(&f->vt_filt, iid, out);
  f_release(f);
  if (r == S_OK) wlog("DS: filtro de captura da webcam criado", 0);
  return r;
}
static int WINAPI mk_BindToStorage(void* t, void* bc, void* left, const uint8_t* iid, void** out) {
  (void)t;
  (void)bc;
  (void)left;
  if (!out) return E_POINTER;
  *out = 0;
  if (!geq(iid, IID_IPropertyBag_)) {
    log_iid("DS: BindToStorage sem a interface ", iid);
    return E_NOINTERFACE;
  }
  *out = s_new(pb_vt);
  return *out ? S_OK : E_OUTOFMEMORY;
}
static int WINAPI mk_IsEqual(void* t, void* other) { return t == other ? S_OK : S_FALSE; }
static int WINAPI mk_Hash(void* t, DWORD* h) {
  (void)t;
  if (!h) return E_POINTER;
  *h = 0x534f444f;
  return S_OK;
}
static int WINAPI mk_GetDisplayName(void* t, void* bc, void* left, wchar16** out) {
  static const wchar16 pre[] = {'@', 'd', 'e', 'v', 'i', 'c', 'e', ':', 'p', 'n', 'p', ':', 0};
  (void)t;
  (void)bc;
  (void)left;
  if (!out) return E_POINTER;
  *out = tm_wstr(pre, wcam_link());
  return *out ? S_OK : E_OUTOFMEMORY;
}
static int WINAPI mk_IsSystemMoniker(void* t, DWORD* sys) {
  (void)t;
  if (sys) *sys = 0; /* MKSYS_NONE */
  return S_FALSE;
}
static void* mk_vt[23] = {(void*)mk_QI,         (void*)s_AddRef,         (void*)s_Release,
                          (void*)mk_GetClassID, (void*)mk_NotImpl,       /* IsDirty */
                          (void*)mk_NotImpl,    /* Load */
                          (void*)mk_NotImpl,    /* Save */
                          (void*)mk_NotImpl,    /* GetSizeMax */
                          (void*)mk_BindToObject, (void*)mk_BindToStorage,
                          (void*)mk_NotImpl,    /* Reduce */
                          (void*)mk_NotImpl,    /* ComposeWith */
                          (void*)mk_NotImpl,    /* Enum */
                          (void*)mk_IsEqual,    (void*)mk_Hash,
                          (void*)mk_NotImpl,    /* IsRunning */
                          (void*)mk_NotImpl,    /* GetTimeOfLastChange */
                          (void*)mk_NotImpl,    /* Inverse */
                          (void*)mk_NotImpl,    /* CommonPrefixWith */
                          (void*)mk_NotImpl,    /* RelativePathTo */
                          (void*)mk_GetDisplayName,
                          (void*)mk_NotImpl,    /* ParseDisplayName */
                          (void*)mk_IsSystemMoniker};

/* IEnumMoniker: a webcam (count 1) ou nada. */
static void* emk_vt[7];
static int WINAPI emk_QI(void* t, const uint8_t* iid, void** out) { return s_qi(t, iid, out, IID_IEnumMoniker_, 0, 0); }
static int WINAPI emk_Next(void* t, DWORD n, void** out, DWORD* got) {
  struct simple* e = (struct simple*)t;
  DWORD k = 0;
  if (!out) return E_POINTER;
  while (k < n && e->pos < e->count) {
    out[k] = s_new(mk_vt);
    if (!out[k]) break;
    k++;
    e->pos++;
  }
  if (got) *got = k;
  return k == n ? S_OK : S_FALSE;
}
static int WINAPI emk_Skip(void* t, DWORD n) {
  struct simple* e = (struct simple*)t;
  e->pos += (int)n;
  return e->pos <= e->count ? S_OK : S_FALSE;
}
static int WINAPI emk_Reset(void* t) {
  ((struct simple*)t)->pos = 0;
  return S_OK;
}
static int WINAPI emk_Clone(void* t, void** out) {
  struct simple* e;
  if (!out) return E_POINTER;
  e = (struct simple*)s_new(emk_vt);
  if (!e) return E_OUTOFMEMORY;
  e->pos = ((struct simple*)t)->pos;
  e->count = ((struct simple*)t)->count;
  *out = e;
  return S_OK;
}
static void* emk_vt[7] = {(void*)emk_QI,   (void*)s_AddRef,  (void*)s_Release, (void*)emk_Next,
                          (void*)emk_Skip, (void*)emk_Reset, (void*)emk_Clone};

/* ICreateDevEnum */
static int WINAPI de_QI(void* t, const uint8_t* iid, void** out) { return s_qi(t, iid, out, IID_ICreateDevEnum_, 0, 0); }
static int WINAPI de_CreateClassEnumerator(void* t, const uint8_t* cat, void** out, DWORD flags) {
  struct simple* e;
  (void)t;
  (void)flags;
  if (!out) return E_POINTER;
  *out = 0;
  if (!geq(cat, CLSID_VideoInputDeviceCategory_)) return S_FALSE; /* audio e outros: vazio */
  if (load_modes() <= 0) {
    wlog("DS: nenhuma webcam para listar", 0);
    return S_FALSE;
  }
  e = (struct simple*)s_new(emk_vt);
  if (!e) return E_OUTOFMEMORY;
  e->count = 1;
  *out = e;
  return S_OK;
}
static void* de_vt[4] = {(void*)de_QI, (void*)s_AddRef, (void*)s_Release, (void*)de_CreateClassEnumerator};

/* ---------- FilterGraph: IGraphBuilder + IMediaControl ---------- */

#define GMAX 16
struct graph {
  void** vt_gb;
  void** vt_mc;
  volatile int refs;
  int state;
  int n;
  void* f[GMAX];
};
#define GB(t) FROM(t, struct graph, vt_gb)
#define GM(t) FROM(t, struct graph, vt_mc)
static int g_qi(struct graph* g, const uint8_t* iid, void** out) {
  if (!out) return E_POINTER;
  *out = 0;
  if (geq(iid, IID_IUnknown_) || geq(iid, IID_IFilterGraph_) || geq(iid, IID_IGraphBuilder_))
    *out = &g->vt_gb;
  else if (geq(iid, IID_IMediaControl_))
    *out = &g->vt_mc;
  if (!*out) {
    log_iid("DS: FilterGraph sem a interface ", iid);
    return E_NOINTERFACE;
  }
  __sync_add_and_fetch(&g->refs, 1);
  return S_OK;
}
static int WINAPI gb_QI(void* t, const uint8_t* iid, void** out) { return g_qi(GB(t), iid, out); }
static uint32_t WINAPI gb_AddRef(void* t) { return (uint32_t)__sync_add_and_fetch(&GB(t)->refs, 1); }
static uint32_t WINAPI gb_Release(void* t) {
  int r = __sync_sub_and_fetch(&GB(t)->refs, 1);
  return r < 0 ? 0 : (uint32_t)r;
}
static int WINAPI gb_AddFilter(void* t, void* flt, const wchar16* name) {
  struct graph* g = GB(t);
  if (!flt) return E_POINTER;
  if (g->n >= GMAX) return E_OUTOFMEMORY;
  C0(flt, 1);
  g->f[g->n++] = flt;
  C2(flt, 13, t, name); /* JoinFilterGraph */
  return S_OK;
}
static int WINAPI gb_RemoveFilter(void* t, void* flt) {
  struct graph* g = GB(t);
  int i;
  for (i = 0; i < g->n; i++)
    if (g->f[i] == flt) {
      C2(flt, 13, 0, 0);
      g->f[i] = g->f[--g->n];
      C0(flt, 2);
      return S_OK;
    }
  return VFW_E_NOT_FOUND;
}
static int WINAPI gb_EnumFilters(void* t, void** out) {
  (void)t;
  if (out) *out = 0;
  return E_NOTIMPL;
}
static int WINAPI gb_FindFilterByName(void* t, const wchar16* name, void** out) {
  (void)t;
  (void)name;
  if (out) *out = 0;
  return VFW_E_NOT_FOUND;
}
static int WINAPI gb_ConnectDirect(void* t, void* out, void* in, const uint8_t* mt) {
  int r;
  (void)t;
  if (!out || !in) return E_POINTER;
  r = C2(out, 3, in, mt); /* IPin::Connect */
  if (r < 0) wlogx("DS: ConnectDirect falhou ", (uint32_t)r);
  return r;
}
static int WINAPI gb_Connect(void* t, void* out, void* in) { return gb_ConnectDirect(t, out, in, 0); }
static int WINAPI gb_Reconnect(void* t, void* pin) {
  (void)t;
  (void)pin;
  return E_NOTIMPL;
}
static int WINAPI gb_Disconnect(void* t, void* pin) {
  (void)t;
  if (!pin) return E_POINTER;
  return C0(pin, 5); /* IPin::Disconnect */
}
static int WINAPI gb_Ok(void* t) {
  (void)t;
  return S_OK;
}
static int WINAPI gb_NotImpl1(void* t, void* a) {
  (void)t;
  (void)a;
  return E_NOTIMPL;
}
static int WINAPI gb_NotImpl2(void* t, void* a, void* b) {
  (void)t;
  (void)a;
  (void)b;
  return E_NOTIMPL;
}
static int WINAPI gb_NotImpl3(void* t, void* a, void* b, void* c) {
  (void)t;
  (void)a;
  (void)b;
  (void)c;
  return E_NOTIMPL;
}
static void* gb_vt[18] = {(void*)gb_QI,          (void*)gb_AddRef,          (void*)gb_Release,
                          (void*)gb_AddFilter,   (void*)gb_RemoveFilter,    (void*)gb_EnumFilters,
                          (void*)gb_FindFilterByName, (void*)gb_ConnectDirect, (void*)gb_Reconnect,
                          (void*)gb_Disconnect,  (void*)gb_Ok,              /* SetDefaultSyncSource */
                          (void*)gb_Connect,     (void*)gb_NotImpl1,        /* Render */
                          (void*)gb_NotImpl2,    /* RenderFile */
                          (void*)gb_NotImpl3,    /* AddSourceFilter */
                          (void*)gb_NotImpl1,    /* SetLogFile */
                          (void*)gb_Ok,          /* Abort */
                          (void*)gb_Ok};         /* ShouldOperationContinue */

/* IMediaControl (IDispatch: slots 3-6 sem uso). Run e Pause vao do ultimo
 * filtro ao primeiro (o sink antes da camera), Stop do primeiro ao ultimo. */
static int WINAPI mc_QI(void* t, const uint8_t* iid, void** out) { return g_qi(GM(t), iid, out); }
static uint32_t WINAPI mc_AddRef(void* t) { return (uint32_t)__sync_add_and_fetch(&GM(t)->refs, 1); }
static uint32_t WINAPI mc_Release(void* t) {
  int r = __sync_sub_and_fetch(&GM(t)->refs, 1);
  return r < 0 ? 0 : (uint32_t)r;
}
static int WINAPI mc_Disp(void* t) {
  (void)t;
  return E_NOTIMPL;
}
static int WINAPI mc_Pause(void* t) {
  struct graph* g = GM(t);
  int i;
  for (i = g->n - 1; i >= 0; i--) C0(g->f[i], 5);
  g->state = 1;
  return S_OK;
}
static int WINAPI mc_Run(void* t) {
  struct graph* g = GM(t);
  int i;
  if (g->state == 0) mc_Pause(t);
  for (i = g->n - 1; i >= 0; i--) C1(g->f[i], 6, 0);
  g->state = 2;
  wlog("DS: FilterGraph rodando", 0);
  return S_OK;
}
static int WINAPI mc_Stop(void* t) {
  struct graph* g = GM(t);
  int i;
  for (i = 0; i < g->n; i++) C0(g->f[i], 4);
  g->state = 0;
  return S_OK;
}
static int WINAPI mc_GetState(void* t, int32_t ms, int32_t* st) {
  (void)ms;
  if (!st) return E_POINTER;
  *st = GM(t)->state;
  return S_OK;
}
static int WINAPI mc_NotImpl1(void* t, void* a) {
  (void)t;
  (void)a;
  return E_NOTIMPL;
}
static int WINAPI mc_NotImpl2(void* t, void* a, void* b) {
  (void)t;
  (void)a;
  (void)b;
  return E_NOTIMPL;
}
static void* mc_vt[16] = {(void*)mc_QI,       (void*)mc_AddRef,   (void*)mc_Release, (void*)mc_Disp,
                          (void*)mc_Disp,     (void*)mc_Disp,     (void*)mc_Disp,    (void*)mc_Run,
                          (void*)mc_Pause,    (void*)mc_Stop,     (void*)mc_GetState, (void*)mc_NotImpl1,
                          (void*)mc_NotImpl2, (void*)mc_NotImpl1, (void*)mc_NotImpl1, (void*)mc_Stop};

/* sys.c (CoCreateInstance): 1 = a classe e daqui (*res = HRESULT). */
int wds_cocreate(const void* clsid, const void* iid, void** out, int* res) {
  if (geq(clsid, CLSID_SystemDeviceEnum_)) {
    void* d = s_new(de_vt);
    wlog("DS: CoCreateInstance(CLSID_SystemDeviceEnum)", 0);
    if (!d) {
      *res = E_OUTOFMEMORY;
      return 1;
    }
    *res = de_QI(d, iid ? (const uint8_t*)iid : IID_IUnknown_, out);
    s_Release(d);
    return 1;
  }
  if (geq(clsid, CLSID_FilterGraph_)) {
    struct graph* g = (struct graph*)wzalloc(sizeof(*g));
    wlog("DS: CoCreateInstance(CLSID_FilterGraph)", 0);
    if (!g) {
      *res = E_OUTOFMEMORY;
      return 1;
    }
    g->vt_gb = gb_vt;
    g->vt_mc = mc_vt;
    g->refs = 0;
    *res = g_qi(g, iid ? (const uint8_t*)iid : IID_IUnknown_, out);
    return 1;
  }
  return 0;
}
