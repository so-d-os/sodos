/*
 * safearray.c - SAFEARRAY do oleaut32 (o Chromium usa para acessibilidade e
 * WMI). Layout x64: {USHORT cDims; USHORT fFeatures; ULONG cbElements;
 * ULONG cLocks; PVOID pvData; SAFEARRAYBOUND rgsabound[cDims]}, com os
 * limites guardados da ultima dimensao para a primeira, como no Windows.
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"

struct sabound {
  DWORD count;
  int32_t lbound;
};
struct safearray {
  uint16_t dims, features;
  DWORD elem_size, locks;
  uint8_t* data;
  struct sabound b[1];
};
#define FADF_HAVEVARTYPE 0x80
#define FADF_BSTR 0x100
#define FADF_UNKNOWN 0x200
#define FADF_DISPATCH 0x400
#define FADF_VARIANT 0x800
#define E_INVALIDARG_ ((long)0x80070057)
#define E_OUTOFMEMORY_ ((long)0x8007000E)
#define DISP_E_BADINDEX_ ((long)0x8002000B)
#define DISP_E_ARRAYISLOCKED_ ((long)0x8002000D)

#define VARIANT_SZ (sizeof(void*) == 8 ? 24u : 16u) /* VARIANT do Windows */
static DWORD vt_size(uint16_t vt) {
  switch (vt) {
    case 16: case 17: return 1;                       /* I1 UI1 */
    case 2: case 18: case 11: return 2;               /* I2 UI2 BOOL */
    case 3: case 19: case 4: case 22: case 23: case 10: return 4; /* I4 UI4 R4 INT UINT ERROR */
    case 20: case 21: case 5: case 6: case 7: return 8; /* I8 UI8 R8 CY DATE */
    case 8: case 9: case 13: return sizeof(void*);    /* BSTR DISPATCH UNKNOWN */
    case 12: return VARIANT_SZ;                       /* VARIANT */
  }
  return 0;
}
static uint64_t total(const struct safearray* a) {
  uint64_t n = 1;
  int i;
  for (i = 0; i < a->dims; i++) n *= a->b[i].count;
  return n;
}

static struct safearray* sa_alloc(uint16_t vt, DWORD dims) {
  /* vartype guardado 4 bytes antes do descritor (FADF_HAVEVARTYPE) */
  uint8_t* raw = (uint8_t*)wzalloc(16 + sizeof(struct safearray) + sizeof(struct sabound) * (dims ? dims - 1 : 0));
  struct safearray* a;
  if (!raw) return 0;
  a = (struct safearray*)(raw + 16);
  *(DWORD*)(raw + 12) = vt;
  a->dims = (uint16_t)dims;
  a->elem_size = vt_size(vt);
  a->features = FADF_HAVEVARTYPE | (vt == 8 ? FADF_BSTR : vt == 13 ? FADF_UNKNOWN : vt == 9 ? FADF_DISPATCH
                                                         : vt == 12 ? FADF_VARIANT : 0);
  return a;
}
static void sa_free(struct safearray* a) {
  if (a) k_free((uint8_t*)a - 16);
}

static WINAPI struct safearray* SafeArrayCreate(uint16_t vt, DWORD dims, const struct sabound* bounds) {
  struct safearray* a;
  DWORD i;
  uint64_t n;
  if (!dims || !bounds || !vt_size(vt)) return 0;
  a = sa_alloc(vt, dims);
  if (!a) return 0;
  for (i = 0; i < dims; i++) a->b[dims - 1 - i] = bounds[i];
  n = total(a) * a->elem_size;
  a->data = (uint8_t*)wzalloc(n ? (size_t)n : 1);
  if (!a->data) {
    sa_free(a);
    return 0;
  }
  return a;
}
static WINAPI struct safearray* SafeArrayCreateVector(uint16_t vt, int32_t lb, DWORD n) {
  struct sabound b;
  b.count = n;
  b.lbound = lb;
  return SafeArrayCreate(vt, 1, &b);
}
/* libera os elementos [from, to) (BSTR, interfaces e VARIANT tem dono) */
static void release_range(struct safearray* a, uint64_t from, uint64_t to) {
  typedef void(WINAPI * sfs)(void*);
  typedef long(WINAPI * vc)(void*);
  uint64_t i;
  if (!a->data) return;
  if (a->features & FADF_BSTR) {
    sfs f = (sfs)builtin_lookup("SysFreeString");
    for (i = from; f && i < to; i++) f(((void**)a->data)[i]);
  } else if (a->features & (FADF_UNKNOWN | FADF_DISPATCH)) {
    for (i = from; i < to; i++) {
      void** o = ((void***)a->data)[i];
      if (o) ((DWORD(WINAPI*)(void*))((void**)*o)[2])(o); /* Release */
    }
  } else if (a->features & FADF_VARIANT) {
    vc f = (vc)builtin_lookup("VariantClear");
    for (i = from; f && i < to; i++) f(a->data + i * VARIANT_SZ);
  }
}
static void release_elems(struct safearray* a) { release_range(a, 0, total(a)); }

/* Muda a dimensao mais a direita (b[0]: os limites ficam ao contrario), como
 * no Windows; os dados sao contiguos com essa dimensao variando mais devagar,
 * entao crescer acrescenta no fim e encolher corta o fim. Antes era stub que
 * devolvia 0 (S_OK) sem crescer nada: o VarArrayRedim do Delphi (dbExpress
 * do Lucrativo, "Montando os menus") escrevia alem do bloco, estragava o heap
 * ([mm] lista de livres corrompida) e caia lendo o endereco 0x20. */
#define FADF_FIXEDSIZE 0x10
static WINAPI long SafeArrayRedim(struct safearray* a, const struct sabound* nb) {
  uint64_t per, oldn, newn;
  uint8_t* d;
  if (!a || !nb || !a->dims) return E_INVALIDARG_;
  if (a->features & FADF_FIXEDSIZE) return E_INVALIDARG_; /* DISP_E_ARRAYISFIXED? o Windows da E_INVALIDARG */
  if (a->locks) return DISP_E_ARRAYISLOCKED_;
  oldn = total(a);
  per = a->b[0].count ? oldn / a->b[0].count : 1; /* elementos por indice da dimensao b[0] */
  if (!a->b[0].count) { /* dimensao vazia: o resto ainda da o tamanho */
    int i;
    per = 1;
    for (i = 1; i < a->dims; i++) per *= a->b[i].count;
  }
  newn = per * nb->count;
  if (!a->data || !a->elem_size) { /* so o descritor: guarda o limite */
    a->b[0] = *nb;
    return 0;
  }
  if (newn == oldn) {
    a->b[0] = *nb;
    return 0;
  }
  d = (uint8_t*)wzalloc(newn * a->elem_size ? (size_t)(newn * a->elem_size) : 1);
  if (!d) return E_OUTOFMEMORY_;
  if (newn < oldn) release_range(a, newn, oldn);
  memcpy(d, a->data, (size_t)((newn < oldn ? newn : oldn) * a->elem_size));
  k_free(a->data);
  a->data = d;
  a->b[0] = *nb;
  return 0;
}
static WINAPI long SafeArrayDestroy(struct safearray* a) {
  if (!a) return 0;
  if (a->locks) return DISP_E_ARRAYISLOCKED_;
  release_elems(a);
  k_free(a->data);
  sa_free(a);
  return 0;
}
/* Descritor e dados em duas etapas (o Delphi/DBX: AllocDescriptor, preenche
 * cbElements e os limites, AllocData). Antes eram stubs: o COMERCIAL lia o
 * descritor nulo e caia (falta no endereco 4). */
static WINAPI long SafeArrayAllocDescriptor(DWORD dims, struct safearray** out) {
  struct safearray* a;
  if (!out || !dims || dims > 65535) return E_INVALIDARG_;
  a = sa_alloc(0, dims);
  if (!a) return E_OUTOFMEMORY_;
  a->features = 0;
  a->elem_size = 0;
  *out = a;
  return 0;
}
static WINAPI long SafeArrayAllocDescriptorEx(uint16_t vt, DWORD dims, struct safearray** out) {
  struct safearray* a;
  if (!out || !dims || dims > 65535) return E_INVALIDARG_;
  a = sa_alloc(vt, dims);
  if (!a) return E_OUTOFMEMORY_;
  *out = a;
  return 0;
}
static WINAPI long SafeArrayAllocData(struct safearray* a) {
  uint64_t n;
  if (!a) return E_INVALIDARG_;
  n = total(a) * a->elem_size;
  a->data = (uint8_t*)wzalloc(n ? (size_t)n : 1);
  return a->data ? 0 : E_OUTOFMEMORY_;
}
static WINAPI long SafeArrayDestroyData(struct safearray* a) {
  if (!a) return E_INVALIDARG_;
  if (a->locks) return DISP_E_ARRAYISLOCKED_;
  if (a->data) {
    release_elems(a);
    k_free(a->data);
    a->data = 0;
  }
  return 0;
}
static WINAPI long SafeArrayDestroyDescriptor(struct safearray* a) {
  if (!a) return 0;
  if (a->locks) return DISP_E_ARRAYISLOCKED_;
  sa_free(a);
  return 0;
}
static WINAPI DWORD SafeArrayGetDim(struct safearray* a) { return a ? a->dims : 0; }
static WINAPI DWORD SafeArrayGetElemsize(struct safearray* a) { return a ? a->elem_size : 0; }
static WINAPI long SafeArrayGetUBound(struct safearray* a, DWORD dim, int32_t* ub) {
  if (!a || !ub || dim < 1 || dim > a->dims) return DISP_E_BADINDEX_;
  *ub = a->b[a->dims - dim].lbound + (int32_t)a->b[a->dims - dim].count - 1;
  return 0;
}
static WINAPI long SafeArrayGetLBound(struct safearray* a, DWORD dim, int32_t* lb) {
  if (!a || !lb || dim < 1 || dim > a->dims) return DISP_E_BADINDEX_;
  *lb = a->b[a->dims - dim].lbound;
  return 0;
}
static WINAPI long SafeArrayLock(struct safearray* a) {
  if (!a) return E_INVALIDARG_;
  a->locks++;
  return 0;
}
static WINAPI long SafeArrayUnlock(struct safearray* a) {
  if (!a || !a->locks) return E_INVALIDARG_;
  a->locks--;
  return 0;
}
static WINAPI long SafeArrayAccessData(struct safearray* a, void** out) {
  if (!a || !out) return E_INVALIDARG_;
  a->locks++;
  *out = a->data;
  return 0;
}
static WINAPI long SafeArrayUnaccessData(struct safearray* a) { return SafeArrayUnlock(a); }
static long elem_at(struct safearray* a, const int32_t* idx, uint8_t** at) {
  uint64_t off = 0, mul = 1;
  int i;
  if (!a || !idx) return E_INVALIDARG_;
  /* idx[0] e a dimensao mais a esquerda; b[] esta ao contrario */
  for (i = a->dims - 1; i >= 0; i--) {
    const struct sabound* b = &a->b[i];
    int32_t k = idx[a->dims - 1 - i] - b->lbound;
    if (k < 0 || (DWORD)k >= b->count) return DISP_E_BADINDEX_;
    off += (uint64_t)k * mul;
    mul *= b->count;
  }
  *at = a->data + off * a->elem_size;
  return 0;
}
static WINAPI long SafeArrayGetElement(struct safearray* a, const int32_t* idx, void* out) {
  uint8_t* at;
  long r = elem_at(a, idx, &at);
  if (r) return r;
  if (a->features & FADF_BSTR) {
    typedef void*(WINAPI * dup)(const wchar16*, DWORD);
    typedef DWORD(WINAPI * len)(const wchar16*);
    dup d = (dup)builtin_lookup("SysAllocStringLen");
    len l = (len)builtin_lookup("SysStringLen");
    const wchar16* s = *(const wchar16**)at;
    *(void**)out = s && d && l ? d(s, l(s)) : 0;
  } else if (a->features & FADF_VARIANT) {
    typedef long(WINAPI * vcp)(void*, const void*);
    vcp f = (vcp)builtin_lookup("VariantCopy");
    memset(out, 0, VARIANT_SZ);
    if (f) f(out, at);
  } else {
    memcpy(out, at, a->elem_size);
    if (a->features & (FADF_UNKNOWN | FADF_DISPATCH)) {
      void** o = *(void***)at;
      if (o) ((DWORD(WINAPI*)(void*))((void**)*o)[1])(o); /* AddRef */
    }
  }
  return 0;
}
static WINAPI long SafeArrayPutElement(struct safearray* a, const int32_t* idx, const void* v) {
  uint8_t* at;
  long r = elem_at(a, idx, &at);
  if (r) return r;
  if (a->features & FADF_BSTR) {
    typedef void*(WINAPI * dup)(const wchar16*, DWORD);
    typedef DWORD(WINAPI * len)(const wchar16*);
    typedef void(WINAPI * sfs)(void*);
    dup d = (dup)builtin_lookup("SysAllocStringLen");
    len l = (len)builtin_lookup("SysStringLen");
    sfs f = (sfs)builtin_lookup("SysFreeString");
    if (f) f(*(void**)at);
    *(void**)at = v && d && l ? d((const wchar16*)v, l((const wchar16*)v)) : 0;
  } else if (a->features & FADF_VARIANT) {
    typedef long(WINAPI * vcp)(void*, const void*);
    vcp f = (vcp)builtin_lookup("VariantCopy");
    if (f) f(at, v);
  } else if (a->features & (FADF_UNKNOWN | FADF_DISPATCH)) {
    void** o = (void**)v;
    void** old = *(void***)at;
    if (o) ((DWORD(WINAPI*)(void*))((void**)*o)[1])(o);
    if (old) ((DWORD(WINAPI*)(void*))((void**)*old)[2])(old);
    *(void***)at = o;
  } else {
    memcpy(at, v, a->elem_size);
  }
  return 0;
}
/* Ponteiro do elemento (sem copia). Faltava: o stub devolvia 0 sem tocar na
 * saida e o Variants do Delphi, ao converter um array elemento a elemento,
 * lia o ponteiro nulo (AV em comercial.exe+3ABDA ao gravar um servico no
 * Lucrativo, 05/12/26). */
static WINAPI long SafeArrayPtrOfIndex(struct safearray* a, const int32_t* idx, void** out) {
  uint8_t* at;
  long r;
  if (!out) return E_INVALIDARG_;
  *out = 0;
  r = elem_at(a, idx, &at);
  if (r) return r;
  if (!a->data) return E_INVALIDARG_;
  *out = at;
  return 0;
}
static WINAPI long SafeArrayGetVartype(struct safearray* a, uint16_t* vt) {
  if (!a || !vt) return E_INVALIDARG_;
  *vt = (uint16_t)*(DWORD*)((uint8_t*)a - 4);
  return 0;
}
static WINAPI long SafeArrayCopy(struct safearray* a, struct safearray** out) {
  uint16_t vt = 0;
  struct safearray* c;
  uint64_t i, n;
  if (!a || !out) return E_INVALIDARG_;
  SafeArrayGetVartype(a, &vt);
  c = sa_alloc(vt, a->dims);
  if (!c) return E_OUTOFMEMORY_;
  memcpy(c->b, a->b, sizeof(struct sabound) * a->dims);
  n = total(a);
  c->data = (uint8_t*)wzalloc((n * a->elem_size) != 0 ? (size_t)(n * a->elem_size) : 1);
  if (!c->data) {
    sa_free(c);
    return E_OUTOFMEMORY_;
  }
  if (a->features & (FADF_BSTR | FADF_VARIANT | FADF_UNKNOWN | FADF_DISPATCH)) {
    /* copia elemento a elemento (BSTR, VARIANT e interfaces tem dono) */
    int32_t idx[1];
    if (a->dims == 1)
      for (i = 0; i < n; i++) {
        uint8_t tmp[24]; /* o maior elemento: VARIANT do x64 */
        idx[0] = a->b[0].lbound + (int32_t)i;
        SafeArrayGetElement(a, idx, tmp);
        memcpy(c->data + i * a->elem_size, tmp, a->elem_size);
      }
  } else {
    memcpy(c->data, a->data, (size_t)(n * a->elem_size));
  }
  *out = c;
  return 0;
}

/* VARCMP_LT 0, EQ 1, GT 2; NULL vale como "" */
static WINAPI long VarBstrCmp(const wchar16* a, const wchar16* b, DWORD lcid, DWORD fl) {
  static const wchar16 empty[1] = {0};
  (void)lcid;
  if (!a) a = empty;
  if (!b) b = empty;
  for (;; a++, b++) {
    wchar16 x = *a, y = *b;
    if (fl & 1) { /* NORM_IGNORECASE */
      if (x >= 'a' && x <= 'z') x -= 32;
      if (y >= 'a' && y <= 'z') y -= 32;
    }
    if (x != y) return x < y ? 0 : 2;
    if (!x) return 1;
  }
}


/* ---------- conversoes de VARIANT (oleaut32) ----------
 * O Delphi (unidade Variants) pega estas pelo GetProcAddress ao iniciar.
 * Antes eram stubs que devolviam 0 (S_OK) sem tocar no destino: a conversao
 * texto <-> numero/data dava lixo e o pacote do TClientDataSet (MIDAS) saia
 * errado: "Mismatch in datapacket" ao gravar e ao entrar no Lucrativo
 * (05/12/26). Localidade: a do WINE (en-US: ponto decimal, M/d/yyyy); na
 * leitura a virgula tambem vale como decimal. */
#define DISP_E_TYPEMISMATCH_ ((long)0x80020005)
#define DISP_E_OVERFLOW_ ((long)0x8002000A)
#define VAR_ALPHABOOL_ 0x2u
#define VAR_LOCALBOOL_ 0x10u
struct ovar {
  uint16_t vt, r1, r2, r3;
  union {
    int8_t i1;
    uint8_t u1;
    int16_t i2;
    uint16_t u2;
    int32_t i4;
    uint32_t u4;
    int64_t i8;
    uint64_t u8;
    float r4;
    double r8;
    void* p;
  } v;
  void* extra; /* BRECORD: 2o ponteiro (16 bytes no x86, 24 no x64) */
};
enum { VK_EMPTY, VK_NULL, VK_INT, VK_REAL, VK_STR, VK_BOOL, VK_DATE, VK_CY, VK_OTHER };
struct oval {
  int kind;
  int64_t i;
  double d;
  const wchar16* s;
};

static wchar16* ole_bstr(const char* s) {
  typedef wchar16*(WINAPI * dup)(const wchar16*, DWORD);
  dup f = (dup)builtin_lookup("SysAllocStringLen");
  wchar16 tmp[96];
  int n = 0;
  while (s[n] && n < 95) {
    tmp[n] = (unsigned char)s[n];
    n++;
  }
  return f ? f(tmp, (DWORD)n) : 0;
}
static int ole_isspace(wchar16 c) { return c == ' ' || c == '\t' || c == 0xA0; }

/* numero: [+-] digitos [sep digitos] [e[+-]exp]; '.' ou ',' como decimal (o
 * ultimo dos dois quando ha os dois; o outro e milhar) */
static int ole_parse_num(const wchar16* s, double* out, int* is_int, int64_t* iout) {
  int neg = 0, nd = 0, frac = 0, has_frac = 0, ex = 0, exneg = 0, n, last_dot = -1, last_com = -1, dec;
  double v = 0;
  int64_t iv = 0;
  int ovf = 0;
  if (!s) return 0;
  while (ole_isspace(*s)) s++;
  if (*s == '+' || *s == '-') neg = *s++ == '-';
  while (ole_isspace(*s)) s++;
  for (n = 0; s[n]; n++) {
    if (s[n] == '.') last_dot = n;
    else if (s[n] == ',') last_com = n;
  }
  dec = last_dot > last_com ? last_dot : last_com;
  if (last_dot >= 0 && last_com >= 0) dec = last_dot > last_com ? last_dot : last_com;
  else if (last_com >= 0) { /* so virgula: decimal se nao for grupo de 3 */
    int cnt = 0, k;
    for (k = 0; s[k]; k++) cnt += s[k] == ',';
    dec = cnt == 1 ? last_com : -1;
  } else if (last_dot >= 0) {
    int cnt = 0, k;
    for (k = 0; s[k]; k++) cnt += s[k] == '.';
    dec = cnt == 1 ? last_dot : -1;
  }
  for (n = 0; s[n]; n++) {
    wchar16 c = s[n];
    if (c >= '0' && c <= '9') {
      v = v * 10 + (c - '0');
      if (!has_frac) {
        if (iv > (int64_t)922337203685477580LL) ovf = 1;
        iv = iv * 10 + (c - '0');
      } else {
        frac++;
      }
      nd++;
    } else if (n == dec) {
      has_frac = 1;
    } else if ((c == '.' || c == ',') && dec != n) {
      /* milhar */
    } else if ((c == 'e' || c == 'E') && nd) {
      n++;
      if (s[n] == '+' || s[n] == '-') exneg = s[n++] == '-';
      if (!(s[n] >= '0' && s[n] <= '9')) return 0;
      while (s[n] >= '0' && s[n] <= '9') ex = ex * 10 + (s[n++] - '0');
      break;
    } else {
      break;
    }
  }
  while (s[n] && ole_isspace(s[n])) n++;
  if (!nd || s[n]) return 0;
  {
    int e = (exneg ? -ex : ex) - frac;
    while (e > 0) {
      v *= 10;
      e--;
    }
    while (e < 0) {
      v /= 10;
      e++;
    }
  }
  *out = neg ? -v : v;
  *is_int = !has_frac && !ex && !ovf;
  if (iout) *iout = neg ? -iv : iv;
  return 1;
}

/* data OLE: dias desde 30/12/1899 */
static int64_t ole_days(int y, int m, int d) {
  int64_t yy = y - (m <= 2);
  int64_t era = (yy >= 0 ? yy : yy - 399) / 400;
  int64_t yoe = yy - era * 400;
  int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468 + 25569; /* 1970-01-01 = 25569 */
}
static void ole_civil(int64_t days, int* y, int* m, int* d) {
  int64_t z = days - 25569 + 719468;
  int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  int64_t doe = z - era * 146097;
  int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  int64_t mp = (5 * doy + 2) / 153;
  *d = (int)(doy - (153 * mp + 2) / 5 + 1);
  *m = (int)(mp < 10 ? mp + 3 : mp - 9);
  *y = (int)(yoe + era * 400 + (*m <= 2));
}
static int ole_num_at(const wchar16** p, int* v) {
  int n = 0, k = 0;
  while (**p >= '0' && **p <= '9') {
    n = n * 10 + (**p - '0');
    (*p)++;
    k++;
  }
  *v = n;
  return k;
}
/* M/d/yyyy, d.M.yyyy (com ponto: dia primeiro), yyyy-M-d; hora h:mm[:ss] [AM|PM] */
static int ole_parse_date(const wchar16* s, double* out) {
  int a = 0, b = 0, c = 0, y, m, d, h = 0, mi = 0, se = 0, have_date = 0, have_time = 0, ka, kb;
  const wchar16* p = s;
  if (!s) return 0;
  while (ole_isspace(*p)) p++;
  ka = ole_num_at(&p, &a);
  if (!ka) return 0;
  if (*p == '/' || *p == '-' || *p == '.') {
    wchar16 sep = *p++;
    if (!ole_num_at(&p, &b)) return 0;
    if (*p != sep) return 0;
    p++;
    kb = ole_num_at(&p, &c);
    if (!kb) return 0;
    if (ka == 4) {
      y = a;
      m = b;
      d = c;
    } else if (sep == '.') {
      d = a;
      m = b;
      y = c;
    } else {
      m = a;
      d = b;
      y = c;
    }
    if (kb <= 2 && ka != 4) y += y < 30 ? 2000 : 1900;
    if (m < 1 || m > 12 || d < 1 || d > 31) return 0;
    have_date = 1;
    while (ole_isspace(*p) || *p == 'T') p++;
    if (*p >= '0' && *p <= '9') {
      if (!ole_num_at(&p, &h)) return 0;
      if (*p != ':') return 0;
    }
  } else {
    h = a;
    y = 1899;
    m = 12;
    d = 30;
  }
  if (*p == ':') {
    p++;
    if (!ole_num_at(&p, &mi)) return 0;
    if (*p == ':') {
      p++;
      ole_num_at(&p, &se);
      if (*p == '.') {
        p++;
        ole_num_at(&p, &a);
      }
    }
    have_time = 1;
    while (ole_isspace(*p)) p++;
    if ((p[0] | 32) == 'a' && (p[1] | 32) == 'm') {
      if (h == 12) h = 0;
      p += 2;
    } else if ((p[0] | 32) == 'p' && (p[1] | 32) == 'm') {
      if (h < 12) h += 12;
      p += 2;
    }
  }
  while (ole_isspace(*p)) p++;
  if (*p || (!have_date && !have_time) || h > 23 || mi > 59 || se > 59) return 0;
  {
    double days = (double)ole_days(y, m, d), fr = (h * 3600 + mi * 60 + se) / 86400.0;
    *out = days >= 0 ? days + fr : days - fr;
  }
  return 1;
}

/* numero em texto: inteiro ou ate 15 algarismos significativos */
static void ole_fmt_num(double v, char* out) {
  char t[64];
  int n = 0, neg = v < 0, i, digs, ip_len;
  uint64_t ip;
  double f;
  if (neg) v = -v;
  if (v >= 1e18) { /* grande: notacao cientifica simples */
    int e = 0;
    while (v >= 10) {
      v /= 10;
      e++;
    }
    ole_fmt_num(neg ? -v : v, t);
    for (i = 0; t[i]; i++) out[i] = t[i];
    out[i++] = 'E';
    out[i++] = '+';
    {
      char eb[8];
      int k = 0;
      do {
        eb[k++] = (char)('0' + e % 10);
        e /= 10;
      } while (e);
      while (k) out[i++] = eb[--k];
    }
    out[i] = 0;
    return;
  }
  ip = (uint64_t)v;
  f = v - (double)ip;
  {
    char ib[24];
    int k = 0;
    uint64_t x = ip;
    do {
      ib[k++] = (char)('0' + x % 10);
      x /= 10;
    } while (x);
    ip_len = k;
    if (neg) t[n++] = '-';
    while (k) t[n++] = ib[--k];
  }
  digs = 15 - (ip ? ip_len : 0);
  if (digs > 0 && f > 0) {
    int start = n, last = -1;
    t[n++] = '.';
    for (i = 0; i < digs && i < 17; i++) {
      int dgt;
      f *= 10;
      dgt = (int)f;
      if (dgt > 9) dgt = 9;
      f -= dgt;
      t[n++] = (char)('0' + dgt);
      if (dgt) last = n;
    }
    /* arredonda o ultimo */
    if (f >= 0.5 && last >= 0) {
      int k = n - 1;
      while (k > start && t[k] == '9') {
        t[k] = '0';
        k--;
      }
      if (k > start) t[k]++;
      last = -1;
      for (i = start + 1; i < n; i++)
        if (t[i] != '0') last = i + 1;
    }
    n = last > 0 ? last : start;
  }
  t[n] = 0;
  for (i = 0; i <= n; i++) out[i] = t[i];
}
static void ole_fmt_date(double dt, char* out) {
  int64_t days = (int64_t)dt;
  double fr = dt - (double)days;
  int y, m, d, n = 0, secs, h, mi, se;
  char tmp[40];
  if (dt < 0 && fr != 0) fr = -fr;
  secs = (int)(fr * 86400.0 + 0.5);
  if (secs >= 86400) secs = 86399;
  h = secs / 3600;
  mi = secs / 60 % 60;
  se = secs % 60;
  if (days) {
    ole_civil(days, &y, &m, &d);
    n = 0;
    {
      char b[16];
      int k;
      int vals[3] = {m, d, y};
      for (k = 0; k < 3; k++) {
        int v = vals[k], q = 0;
        char r[8];
        do {
          r[q++] = (char)('0' + v % 10);
          v /= 10;
        } while (v);
        while (q) tmp[n++] = r[--q];
        if (k < 2) tmp[n++] = '/';
      }
      (void)b;
    }
  }
  if (secs || !days) {
    int hh = h % 12 ? h % 12 : 12;
    if (n) tmp[n++] = ' ';
    if (hh >= 10) tmp[n++] = (char)('0' + hh / 10);
    tmp[n++] = (char)('0' + hh % 10);
    tmp[n++] = ':';
    tmp[n++] = (char)('0' + mi / 10);
    tmp[n++] = (char)('0' + mi % 10);
    tmp[n++] = ':';
    tmp[n++] = (char)('0' + se / 10);
    tmp[n++] = (char)('0' + se % 10);
    tmp[n++] = ' ';
    tmp[n++] = h < 12 ? 'A' : 'P';
    tmp[n++] = 'M';
  }
  tmp[n] = 0;
  for (d = 0; d <= n; d++) out[d] = tmp[d];
}

/* valor de origem (segue VT_BYREF de tipos simples) */
static int ole_get(const struct ovar* v, struct oval* o) {
  uint16_t vt = v->vt;
  const void* p = &v->v;
  memset(o, 0, sizeof(*o));
  if (vt & 0x2000) return 0; /* arrays: nao */
  if (vt & 0x4000) {
    p = v->v.p;
    vt &= 0xBFFF;
    if (!p) return 0;
    if (vt == 12) return ole_get((const struct ovar*)p, o);
  }
  switch (vt) {
    case 0: o->kind = VK_EMPTY; return 1;
    case 1: o->kind = VK_NULL; return 1;
    case 16: o->kind = VK_INT; o->i = *(const int8_t*)p; break;
    case 17: o->kind = VK_INT; o->i = *(const uint8_t*)p; break;
    case 2: o->kind = VK_INT; o->i = *(const int16_t*)p; break;
    case 18: o->kind = VK_INT; o->i = *(const uint16_t*)p; break;
    case 3: case 22: o->kind = VK_INT; o->i = *(const int32_t*)p; break;
    case 19: case 23: o->kind = VK_INT; o->i = *(const uint32_t*)p; break;
    case 20: o->kind = VK_INT; o->i = *(const int64_t*)p; break;
    case 21: o->kind = VK_INT; o->i = (int64_t)*(const uint64_t*)p; break;
    case 10: o->kind = VK_INT; o->i = *(const int32_t*)p; break; /* VT_ERROR */
    case 4: o->kind = VK_REAL; o->d = *(const float*)p; return 1;
    case 5: o->kind = VK_REAL; o->d = *(const double*)p; return 1;
    case 7: o->kind = VK_DATE; o->d = *(const double*)p; return 1;
    case 6: o->kind = VK_CY; o->i = *(const int64_t*)p; o->d = (double)o->i / 10000.0; return 1;
    case 11: o->kind = VK_BOOL; o->i = *(const int16_t*)p ? -1 : 0; o->d = (double)o->i; return 1;
    case 8: o->kind = VK_STR; o->s = *(const wchar16* const*)p; return 1;
    default: o->kind = VK_OTHER; return 1;
  }
  o->d = (double)o->i;
  return 1;
}
static int ole_streq_ci(const wchar16* s, const char* w) {
  while (s && ole_isspace(*s)) s++;
  if (!s) return 0;
  for (; *w; s++, w++)
    if ((*s | 32) != (*w | 32)) return 0;
  while (ole_isspace(*s)) s++;
  return *s == 0;
}
/* texto -> numero/bool/data conforme o destino */
static long ole_from_str(const wchar16* s, uint16_t to, struct oval* o) {
  double d;
  int is_int;
  int64_t iv;
  if (to == 11) {
    if (ole_streq_ci(s, "true")) {
      o->kind = VK_BOOL;
      o->i = -1;
      o->d = -1;
      return 0;
    }
    if (ole_streq_ci(s, "false")) {
      o->kind = VK_BOOL;
      o->i = 0;
      o->d = 0;
      return 0;
    }
  }
  if (to == 7) {
    if (ole_parse_date(s, &d)) {
      o->kind = VK_DATE;
      o->d = d;
      return 0;
    }
  }
  if (!ole_parse_num(s, &d, &is_int, &iv)) return DISP_E_TYPEMISMATCH_;
  o->kind = is_int ? VK_INT : VK_REAL;
  o->d = d;
  o->i = is_int ? iv : (int64_t)d;
  return 0;
}
static int64_t ole_round(double d) { return (int64_t)(d < 0 ? d - 0.5 : d + 0.5); }

static long ole_store(struct ovar* dst, const struct oval* o, uint16_t to, DWORD fl) {
  double d = o->d;
  int64_t i = (o->kind == VK_INT || o->kind == VK_BOOL) ? o->i : ole_round(d);
  struct ovar r;
  memset(&r, 0, sizeof(r));
  r.vt = to;
  if (o->kind == VK_NULL && to != 1) return DISP_E_TYPEMISMATCH_;
  switch (to) {
    case 0: case 1: break;
    case 16: if (i < -128 || i > 127) return DISP_E_OVERFLOW_; r.v.i1 = (int8_t)i; break;
    case 17: if (i < 0 || i > 255) return DISP_E_OVERFLOW_; r.v.u1 = (uint8_t)i; break;
    case 2: if (i < -32768 || i > 32767) return DISP_E_OVERFLOW_; r.v.i2 = (int16_t)i; break;
    case 18: if (i < 0 || i > 65535) return DISP_E_OVERFLOW_; r.v.u2 = (uint16_t)i; break;
    case 3: case 22: if (i < -2147483647LL - 1 || i > 2147483647LL) return DISP_E_OVERFLOW_; r.v.i4 = (int32_t)i; break;
    case 19: case 23: if (i < 0 || i > 4294967295LL) return DISP_E_OVERFLOW_; r.v.u4 = (uint32_t)i; break;
    case 20: r.v.i8 = i; break;
    case 21: if (i < 0) return DISP_E_OVERFLOW_; r.v.u8 = (uint64_t)i; break;
    case 4: r.v.r4 = (float)d; break;
    case 5: r.v.r8 = d; break;
    case 7: r.v.r8 = d; break;
    case 6:
      if (d > 922337203685477.0 || d < -922337203685477.0) return DISP_E_OVERFLOW_;
      r.v.i8 = o->kind == VK_CY ? o->i : ole_round(d * 10000.0);
      break;
    case 11: r.v.i2 = (o->kind == VK_INT || o->kind == VK_BOOL) ? (o->i ? -1 : 0) : (d != 0 ? -1 : 0); break;
    case 8: {
      char t[64];
      if (o->kind == VK_EMPTY) t[0] = 0;
      else if (o->kind == VK_BOOL)
        strcpy(t, (fl & (VAR_ALPHABOOL_ | VAR_LOCALBOOL_)) ? (o->i ? "True" : "False") : (o->i ? "-1" : "0"));
      else if (o->kind == VK_DATE) ole_fmt_date(d, t);
      else if (o->kind == VK_INT) {
        int64_t x = o->i;
        int k = 0, neg = x < 0, q = 0;
        char rb[24];
        uint64_t ux = neg ? (uint64_t)(-(x + 1)) + 1u : (uint64_t)x;
        do {
          rb[q++] = (char)('0' + ux % 10);
          ux /= 10;
        } while (ux);
        if (neg) t[k++] = '-';
        while (q) t[k++] = rb[--q];
        t[k] = 0;
      } else ole_fmt_num(d, t);
      r.v.p = ole_bstr(t);
      if (!r.v.p) return E_OUTOFMEMORY_;
      break;
    }
    default: return DISP_E_TYPEMISMATCH_;
  }
  {
    typedef long(WINAPI * vcl)(void*);
    vcl clr = (vcl)builtin_lookup("VariantClear");
    if (clr) clr(dst);
  }
  *dst = r;
  return 0;
}

static WINAPI long VariantChangeTypeEx(struct ovar* dst, const struct ovar* src, DWORD lcid, uint16_t fl,
                                       uint16_t to) {
  struct oval o;
  long r;
  (void)lcid;
  if (!dst || !src) return E_INVALIDARG_;
  if ((src->vt & 0xBFFF) == to || to == 12) { /* mesmo tipo: copia */
    typedef long(WINAPI * vcp)(void*, const void*);
    vcp cp = (vcp)builtin_lookup(src->vt & 0x4000 ? "VariantCopyInd" : "VariantCopy");
    if (!cp) cp = (vcp)builtin_lookup("VariantCopy");
    if (dst == src && !(src->vt & 0x4000)) return 0;
    return cp ? cp(dst, src) : DISP_E_TYPEMISMATCH_;
  }
  if (!ole_get(src, &o) || o.kind == VK_OTHER) return DISP_E_TYPEMISMATCH_;
  if (o.kind == VK_STR && to != 8) {
    r = ole_from_str(o.s, to, &o);
    if (r) return r;
  } else if (o.kind == VK_STR) {
    typedef long(WINAPI * vcp)(void*, const void*);
    vcp cp = (vcp)builtin_lookup("VariantCopy");
    struct ovar t;
    memset(&t, 0, sizeof(t));
    t.vt = 8;
    t.v.p = (void*)o.s;
    return cp ? cp(dst, &t) : DISP_E_TYPEMISMATCH_;
  }
  if (o.kind == VK_EMPTY && to != 8 && to != 0) {
    o.kind = VK_INT;
    o.i = 0;
    o.d = 0;
  }
  if (dst == src) {
    struct ovar tmp;
    memset(&tmp, 0, sizeof(tmp));
    r = ole_store(&tmp, &o, to, fl);
    if (r) return r;
    {
      typedef long(WINAPI * vcl)(void*);
      vcl clr = (vcl)builtin_lookup("VariantClear");
      if (clr) clr(dst);
    }
    *dst = tmp;
    return 0;
  }
  return ole_store(dst, &o, to, fl);
}
static WINAPI long VariantChangeType(struct ovar* dst, const struct ovar* src, uint16_t fl, uint16_t to) {
  return VariantChangeTypeEx(dst, src, 0x400, fl, to);
}

/* VarXxxFromStr / VarBstrFromXxx */
static long ole_str_to(const wchar16* s, uint16_t to, void* out) {
  struct oval o;
  struct ovar r;
  long e;
  memset(&o, 0, sizeof(o));
  memset(&r, 0, sizeof(r));
  if (!out) return E_INVALIDARG_;
  e = ole_from_str(s, to, &o);
  if (e) return e;
  e = ole_store(&r, &o, to, 0);
  if (e) return e;
  switch (to) {
    case 3: *(int32_t*)out = r.v.i4; break;
    case 4: *(float*)out = r.v.r4; break;
    case 5: case 7: *(double*)out = r.v.r8; break;
    case 6: *(int64_t*)out = r.v.i8; break;
    case 11: *(int16_t*)out = r.v.i2; break;
  }
  return 0;
}
static WINAPI long VarI4FromStr(const wchar16* s, DWORD lcid, DWORD fl, int32_t* out) { (void)lcid; (void)fl; return ole_str_to(s, 3, out); }
static WINAPI long VarR4FromStr(const wchar16* s, DWORD lcid, DWORD fl, float* out) { (void)lcid; (void)fl; return ole_str_to(s, 4, out); }
static WINAPI long VarR8FromStr(const wchar16* s, DWORD lcid, DWORD fl, double* out) { (void)lcid; (void)fl; return ole_str_to(s, 5, out); }
static WINAPI long VarDateFromStr(const wchar16* s, DWORD lcid, DWORD fl, double* out) { (void)lcid; (void)fl; return ole_str_to(s, 7, out); }
static WINAPI long VarCyFromStr(const wchar16* s, DWORD lcid, DWORD fl, int64_t* out) { (void)lcid; (void)fl; return ole_str_to(s, 6, out); }
static WINAPI long VarBoolFromStr(const wchar16* s, DWORD lcid, DWORD fl, int16_t* out) { (void)lcid; (void)fl; return ole_str_to(s, 11, out); }
static long ole_to_bstr(const struct oval* o, DWORD fl, void** out) {
  struct ovar r;
  long e;
  memset(&r, 0, sizeof(r));
  if (!out) return E_INVALIDARG_;
  e = ole_store(&r, o, 8, fl);
  if (e) return e;
  *out = r.v.p;
  return 0;
}
static WINAPI long VarBstrFromCy(int64_t cy, DWORD lcid, DWORD fl, void** out) {
  struct oval o;
  (void)lcid;
  memset(&o, 0, sizeof(o));
  o.kind = cy % 10000 ? VK_REAL : VK_INT;
  o.d = (double)cy / 10000.0;
  o.i = cy / 10000;
  return ole_to_bstr(&o, fl, out);
}
static WINAPI long VarBstrFromDate(double dt, DWORD lcid, DWORD fl, void** out) {
  struct oval o;
  (void)lcid;
  memset(&o, 0, sizeof(o));
  o.kind = VK_DATE;
  o.d = dt;
  return ole_to_bstr(&o, fl, out);
}
static WINAPI long VarBstrFromBool(int16_t b, DWORD lcid, DWORD fl, void** out) {
  struct oval o;
  (void)lcid;
  memset(&o, 0, sizeof(o));
  o.kind = VK_BOOL;
  o.i = b ? -1 : 0;
  return ole_to_bstr(&o, fl | VAR_ALPHABOOL_, out);
}

/* VarCmp: VARCMP_LT 0, EQ 1, GT 2, NULL 3 */
static WINAPI long VarCmp(const struct ovar* a, const struct ovar* b, DWORD lcid, DWORD fl) {
  struct oval x, y;
  if (!ole_get(a, &x) || !ole_get(b, &y) || x.kind == VK_OTHER || y.kind == VK_OTHER) return DISP_E_TYPEMISMATCH_;
  if (x.kind == VK_NULL || y.kind == VK_NULL) return 3;
  if (x.kind == VK_STR && y.kind == VK_STR) return VarBstrCmp(x.s, y.s, lcid, fl);
  if (x.kind == VK_STR && ole_from_str(x.s, 5, &x)) return DISP_E_TYPEMISMATCH_;
  if (y.kind == VK_STR && ole_from_str(y.s, 5, &y)) return DISP_E_TYPEMISMATCH_;
  if (x.kind == VK_INT && y.kind == VK_INT) return x.i < y.i ? 0 : x.i > y.i ? 2 : 1;
  return x.d < y.d ? 0 : x.d > y.d ? 2 : 1;
}

/* aritmetica: numeros (inteiro quando os dois sao inteiros), texto + texto */
static long ole_arith(const struct ovar* a, const struct ovar* b, struct ovar* out, int op) {
  struct oval x, y, r;
  int ints;
  if (!out) return E_INVALIDARG_;
  if (!ole_get(a, &x) || (b && !ole_get(b, &y)) || x.kind == VK_OTHER || (b && y.kind == VK_OTHER))
    return DISP_E_TYPEMISMATCH_;
  if (!b) {
    y = x;
  }
  if (x.kind == VK_NULL || y.kind == VK_NULL) {
    typedef long(WINAPI * vcl)(void*);
    vcl clr = (vcl)builtin_lookup("VariantClear");
    if (clr) clr(out);
    out->vt = 1;
    return 0;
  }
  if (op == '+' && x.kind == VK_STR && y.kind == VK_STR) {
    typedef DWORD(WINAPI * len)(const wchar16*);
    typedef wchar16*(WINAPI * dup)(const wchar16*, DWORD);
    len l = (len)builtin_lookup("SysStringLen");
    dup d = (dup)builtin_lookup("SysAllocStringLen");
    DWORD la = x.s && l ? l(x.s) : 0, lb = y.s && l ? l(y.s) : 0;
    wchar16* s = d ? d(0, la + lb) : 0;
    if (!s) return E_OUTOFMEMORY_;
    if (la) memcpy(s, x.s, la * 2);
    if (lb) memcpy(s + la, y.s, lb * 2);
    {
      typedef long(WINAPI * vcl)(void*);
      vcl clr = (vcl)builtin_lookup("VariantClear");
      if (clr) clr(out);
    }
    memset(out, 0, sizeof(*out));
    out->vt = 8;
    out->v.p = s;
    return 0;
  }
  if (x.kind == VK_STR && ole_from_str(x.s, 5, &x)) return DISP_E_TYPEMISMATCH_;
  if (y.kind == VK_STR && ole_from_str(y.s, 5, &y)) return DISP_E_TYPEMISMATCH_;
  ints = (x.kind == VK_INT || x.kind == VK_BOOL || x.kind == VK_EMPTY) &&
         (y.kind == VK_INT || y.kind == VK_BOOL || y.kind == VK_EMPTY);
  memset(&r, 0, sizeof(r));
  r.kind = ints ? VK_INT : VK_REAL;
  switch (op) {
    case '+': r.i = x.i + y.i; r.d = x.d + y.d; break;
    case '-': r.i = x.i - y.i; r.d = x.d - y.d; break;
    case '*': r.i = x.i * y.i; r.d = x.d * y.d; break;
    case '/': if (y.d == 0) return (long)0x80020012; r.kind = VK_REAL; r.d = x.d / y.d; break; /* DISP_E_DIVBYZERO */
    case '\\': case '%': {
      int64_t p = ints ? x.i : ole_round(x.d), q = ints ? y.i : ole_round(y.d);
      if (!q) return (long)0x80020012;
      r.kind = VK_INT;
      r.i = op == '%' ? p % q : p / q;
      break;
    }
    case '&': case '|': case '^': {
      int64_t p = ints ? x.i : ole_round(x.d), q = ints ? y.i : ole_round(y.d);
      r.kind = VK_INT;
      r.i = op == '&' ? (p & q) : op == '|' ? (p | q) : (p ^ q);
      break;
    }
    case 'n': r.i = -x.i; r.d = -x.d; break;
    case '~': r.kind = VK_INT; r.i = ~(ints ? x.i : ole_round(x.d)); break;
  }
  if (r.kind == VK_INT) r.d = (double)r.i;
  return ole_store(out, &r, r.kind == VK_INT ? (r.i >= -2147483647LL - 1 && r.i <= 2147483647LL ? 3 : 20) : 5, 0);
}
static WINAPI long VarAdd(const struct ovar* a, const struct ovar* b, struct ovar* o) { return ole_arith(a, b, o, '+'); }
static WINAPI long VarSub(const struct ovar* a, const struct ovar* b, struct ovar* o) { return ole_arith(a, b, o, '-'); }
static WINAPI long VarMul(const struct ovar* a, const struct ovar* b, struct ovar* o) { return ole_arith(a, b, o, '*'); }
static WINAPI long VarDiv(const struct ovar* a, const struct ovar* b, struct ovar* o) { return ole_arith(a, b, o, '/'); }
static WINAPI long VarIdiv(const struct ovar* a, const struct ovar* b, struct ovar* o) { return ole_arith(a, b, o, '\\'); }
static WINAPI long VarMod(const struct ovar* a, const struct ovar* b, struct ovar* o) { return ole_arith(a, b, o, '%'); }
static WINAPI long VarAnd(const struct ovar* a, const struct ovar* b, struct ovar* o) { return ole_arith(a, b, o, '&'); }
static WINAPI long VarOr(const struct ovar* a, const struct ovar* b, struct ovar* o) { return ole_arith(a, b, o, '|'); }
static WINAPI long VarXor(const struct ovar* a, const struct ovar* b, struct ovar* o) { return ole_arith(a, b, o, '^'); }
static WINAPI long VarNeg(const struct ovar* a, struct ovar* o) { return ole_arith(a, 0, o, 'n'); }
static WINAPI long VarNot(const struct ovar* a, struct ovar* o) { return ole_arith(a, 0, o, '~'); }

#define S(n) {#n, (void*)n}
const struct wine_sym safearray_syms[] = {
    S(VarBstrCmp),
    S(VariantChangeTypeEx), S(VariantChangeType), S(VarI4FromStr), S(VarR4FromStr), S(VarR8FromStr),
    S(VarDateFromStr), S(VarCyFromStr), S(VarBoolFromStr), S(VarBstrFromCy), S(VarBstrFromDate), S(VarBstrFromBool),
    S(VarCmp), S(VarAdd), S(VarSub), S(VarMul), S(VarDiv), S(VarIdiv), S(VarMod), S(VarAnd), S(VarOr), S(VarXor),
    S(VarNeg), S(VarNot),
    S(SafeArrayCreate), S(SafeArrayCreateVector), S(SafeArrayDestroy), S(SafeArrayAllocDescriptor),
    S(SafeArrayAllocDescriptorEx), S(SafeArrayAllocData), S(SafeArrayDestroyData), S(SafeArrayDestroyDescriptor), S(SafeArrayGetDim), S(SafeArrayGetElemsize),
    S(SafeArrayGetUBound), S(SafeArrayGetLBound), S(SafeArrayLock), S(SafeArrayUnlock), S(SafeArrayAccessData),
    S(SafeArrayUnaccessData), S(SafeArrayGetElement), S(SafeArrayPutElement), S(SafeArrayGetVartype),
    S(SafeArrayCopy), S(SafeArrayRedim), S(SafeArrayPtrOfIndex), {0, 0}};

/* ordinais do oleaut32 */
void* safearray_ordinal(unsigned ord) {
  switch (ord) {
    case 15: return (void*)SafeArrayCreate;
    case 16: return (void*)SafeArrayDestroy;
    case 17: return (void*)SafeArrayGetDim;
    case 18: return (void*)SafeArrayGetElemsize;
    case 19: return (void*)SafeArrayGetUBound;
    case 20: return (void*)SafeArrayGetLBound;
    case 21: return (void*)SafeArrayLock;
    case 22: return (void*)SafeArrayUnlock;
    case 23: return (void*)SafeArrayAccessData;
    case 24: return (void*)SafeArrayUnaccessData;
    case 25: return (void*)SafeArrayGetElement;
    case 26: return (void*)SafeArrayPutElement;
    case 27: return (void*)SafeArrayCopy;
    case 36: return (void*)SafeArrayAllocDescriptor;
    case 37: return (void*)SafeArrayAllocData;
    case 38: return (void*)SafeArrayDestroyDescriptor;
    case 39: return (void*)SafeArrayDestroyData;
    case 40: return (void*)SafeArrayRedim;
    case 41: return (void*)SafeArrayAllocDescriptorEx;
    case 77: return (void*)SafeArrayGetVartype;
    case 148: return (void*)SafeArrayPtrOfIndex;
    case 411: return (void*)SafeArrayCreateVector;
  }
  return 0;
}
