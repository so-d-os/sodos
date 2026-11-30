/* wasapi.c - som para os programas do Windows: WASAPI (mmdevapi) sobre o
 * k_audio_* do kernel (docs/AUDIO.md).
 *
 * O Chromium (Chrome, Claude Desktop) toca pelo processo "audio.mojom.
 * AudioService", e so pelo WASAPI:
 *   CoCreateInstance(CLSID_MMDeviceEnumerator) -> IMMDeviceEnumerator
 *   GetDefaultAudioEndpoint(eRender) / EnumAudioEndpoints -> IMMDevice
 *   IMMDevice::OpenPropertyStore (nome), GetId, Activate(IAudioClient)
 *   IAudioClient: GetMixFormat, IsFormatSupported, GetDevicePeriod,
 *   Initialize(SHARED, EVENTCALLBACK), GetBufferSize, SetEventHandle,
 *   GetService(IAudioRenderClient, IAudioClock), Start, e na thread de som:
 *   espera o evento, GetCurrentPadding, GetBuffer/ReleaseBuffer.
 *
 * Um aparelho so ("Alto-falantes (SODOS)"), saida, 48 kHz estereo em float
 * (o formato de mistura). Aceita tambem 16 bits e de 1 a 8 canais a 48 kHz
 * (alem de 2 canais, so os dois primeiros tocam).
 *
 * Mistura: o kernel da o som a um programa por vez, entao cada processo tem
 * um misturador (struct amix) com uma thread (pump_main) que, a cada 10 ms
 * de som, tira um periodo de cada IAudioClient ligado, soma, converte para
 * 16 bits e manda ao k_audio_write, mantendo uns 50 ms na fila do kernel; e
 * sinaliza o evento de cada cliente, como o motor de audio do Windows. Sem
 * nada tocando por 1,5 s a placa e solta (outros programas podem tocar). Se
 * outro programa esta com a placa, o som vai fora no mesmo ritmo, para o
 * Chrome nao parar, e a abertura e tentada de novo a cada segundo.
 *
 * Objetos: comobj de winrt.c (plain). QueryInterface aceita so a interface
 * do objeto (e IUnknown): o padrao do comobj (devolver o proprio objeto)
 * faria o Chrome achar IAudioClient3, IMMEndpoint etc. no lugar errado.
 * Slots pelos cabecalhos do SDK (mmdeviceapi.h, audioclient.h,
 * audiopolicy.h, propsys.h). */
#include <so.h>
#include <string.h>
#include "wine_int.h"
#include "winrt.h"

void* builtin_lookup(const char* name);

typedef uint8_t guid_t[16];
#define G(a, b, c, d0, d1, d2, d3, d4, d5, d6, d7)                                                     \
  {(uint8_t)(a), (uint8_t)((a) >> 8), (uint8_t)((a) >> 16), (uint8_t)((a) >> 24), (uint8_t)(b),        \
   (uint8_t)((b) >> 8), (uint8_t)(c), (uint8_t)((c) >> 8), d0, d1, d2, d3, d4, d5, d6, d7}

static const guid_t CLSID_ENUM = G(0xBCDE0395, 0xE52F, 0x467C, 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E);
static const guid_t IID_UNK = G(0x00000000, 0x0000, 0x0000, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46);
static const guid_t IID_ENUM = G(0xA95664D2, 0x9614, 0x4F35, 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6);
static const guid_t IID_DEV = G(0xD666063F, 0x1587, 0x4E43, 0x81, 0xF1, 0xB9, 0x48, 0xE8, 0x07, 0x36, 0x3F);
static const guid_t IID_COLL = G(0x0BD7A1BE, 0x7A1A, 0x44DB, 0x83, 0x97, 0xCC, 0x53, 0x92, 0x38, 0x7B, 0x5E);
static const guid_t IID_ENDPOINT = G(0x1BE09788, 0x6894, 0x4089, 0x85, 0x86, 0x9A, 0x2A, 0x6C, 0x26, 0x5A, 0xC5);
static const guid_t IID_PROPS = G(0x886D8EEB, 0x8CF2, 0x4446, 0x8D, 0x02, 0xCD, 0xBA, 0x1D, 0xBD, 0xCF, 0x99);
static const guid_t IID_CLIENT = G(0x1CB9AD4C, 0xDBFA, 0x4C32, 0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2);
static const guid_t IID_RENDER = G(0xF294ACFC, 0x3146, 0x4483, 0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2);
static const guid_t IID_CLOCK = G(0xCD63314F, 0x3FBA, 0x4A1B, 0x81, 0x2C, 0xEF, 0x96, 0x35, 0x87, 0x28, 0xE7);
static const guid_t IID_SESSION = G(0xF4B1A599, 0x7266, 0x4319, 0xA8, 0xCA, 0xE7, 0x0A, 0xCB, 0x11, 0xE8, 0xCD);
static const guid_t IID_SVOL = G(0x87CE5498, 0x68D6, 0x44E5, 0x92, 0x15, 0x6D, 0xA4, 0x7E, 0xF8, 0x83, 0xD8);
static const guid_t IID_STREAMVOL = G(0x93014887, 0x242D, 0x4068, 0x8A, 0x15, 0xCF, 0x5E, 0x93, 0xB9, 0x0F, 0xE3);
static const guid_t SUB_PCM = G(0x00000001, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71);
static const guid_t SUB_FLOAT = G(0x00000003, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71);
/* PROPERTYKEY = GUID + pid */
static const guid_t PK_DEVICE = G(0xA45C254E, 0xDF1C, 0x4EFD, 0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0);
static const guid_t PK_IFACE = G(0x026E516E, 0xB814, 0x414B, 0x83, 0xCD, 0x85, 0x6D, 0x6F, 0xEF, 0x48, 0x22);
static const guid_t PK_ENDPOINT = G(0x1DA5D803, 0xD492, 0x4EDD, 0x8C, 0x23, 0xE0, 0xC0, 0xFF, 0xEE, 0x7F, 0x0E);
static const guid_t PK_ENGINE = G(0xF19F064D, 0x082C, 0x4E27, 0xBC, 0x73, 0x68, 0x82, 0xA1, 0xBB, 0x8E, 0x4C);

#define S_FALSE 1L
#define E_INVALIDARG ((long)0x80070057)
#define E_NOTFOUND ((long)0x80070490)
#define STG_E_ACCESSDENIED ((long)0x80030005)
#define AUDCLNT_E_NOT_INITIALIZED ((long)0x88890001)
#define AUDCLNT_E_ALREADY_INITIALIZED ((long)0x88890002)
#define AUDCLNT_E_NOT_STOPPED ((long)0x88890004)
#define AUDCLNT_E_BUFFER_TOO_LARGE ((long)0x88890006)
#define AUDCLNT_E_OUT_OF_ORDER ((long)0x88890007)
#define AUDCLNT_E_UNSUPPORTED_FORMAT ((long)0x88890008)
#define AUDCLNT_E_INVALID_SIZE ((long)0x88890009)
#define AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED ((long)0x8889000E)
#define AUDCLNT_E_EVENTHANDLE_NOT_EXPECTED ((long)0x88890013)
#define AUDCLNT_E_EVENTHANDLE_NOT_SET ((long)0x88890014)
#define AUDCLNT_STREAMFLAGS_EVENTCALLBACK 0x00040000u
#define AUDCLNT_BUFFERFLAGS_SILENT 2u

#define VT_EMPTY 0
#define VT_UI4 19
#define VT_LPWSTR 31
#define VT_BLOB 65

#define RATE 48000
#define PERIOD 480              /* frames: 10 ms */
#define PERIOD_HNS 100000       /* 10 ms em 100 ns */
#define AHEAD 2400              /* frames na fila do kernel: 50 ms */
#define AMAX 8                  /* clientes por processo */

static const wchar16 dev_id[] = {'{', '0', '.', '0', '.', '0', '.', '0', '0', '0', '0', '0', '0', '0', '0', '}', '.',
                                 '{', '5', '3', '4', 'F', '4', '4', '4', 'F', '-', '0', '0', '0', '0', '-',
                                 '4', '0', '0', '0', '-', '8', '0', '0', '0', '-', '5', '3', '4', 'F', '4',
                                 '4', '4', 'F', '0', '0', '0', '1', '}', 0};
static const wchar16 dev_name[] = {'A', 'l', 't', 'o', '-', 'f', 'a', 'l', 'a', 'n', 't', 'e', 's',
                                   ' ', '(', 'S', 'O', 'D', 'O', 'S', ')', 0};
static const wchar16 dev_desc[] = {'A', 'l', 't', 'o', '-', 'f', 'a', 'l', 'a', 'n', 't', 'e', 's', 0};
static const wchar16 iface_name[] = {'S', 'O', 'D', 'O', 'S', 0};

static int geq(const void* a, const void* b) { return memcmp(a, b, 16) == 0; }
static void put16(uint8_t* p, uint16_t v) { memcpy(p, &v, 2); }
static void put32(uint8_t* p, uint32_t v) { memcpy(p, &v, 4); }
static uint16_t get16(const uint8_t* p) {
  uint16_t v;
  memcpy(&v, p, 2);
  return v;
}
static uint32_t get32(const uint8_t* p) {
  uint32_t v;
  memcpy(&v, p, 4);
  return v;
}

/* ---------- kernel ---------- */

static int (*ka_open)(int, int, int);
static int (*ka_write)(const void*, int);
static int (*ka_close)(int);
static int (*ka_pending)(void);

static int ka_ready(void) {
  if (!ka_pending) {
    ka_open = (int (*)(int, int, int))k_dl_sym(0, "k_audio_open", 0);
    ka_write = (int (*)(const void*, int))k_dl_sym(0, "k_audio_write", 0);
    ka_close = (int (*)(int))k_dl_sym(0, "k_audio_close", 0);
    if (ka_open && ka_write && ka_close) ka_pending = (int (*)(void))k_dl_sym(0, "k_audio_pending", 0);
  }
  return ka_pending != 0;
}

static void nap(int ms) {
  volatile int z = 0;
  k_futex_wait(&z, 0, ms);
}

/* ---------- objetos ---------- */

enum { K_ENUM, K_COLL, K_DEV, K_ENDPT, K_PROPS, K_CLIENT, K_RENDER, K_CLOCK, K_SESSION, K_SVOL, K_STREAMVOL };

struct amix;
struct ao {
  int kind;
  int count_dev;                /* K_COLL: 0 ou 1 aparelho */
  struct comobj* self;
  struct ao* cl;                /* K_RENDER, K_CLOCK...: o IAudioClient */
  /* K_CLIENT */
  struct amix* mix;
  int init, running, evcb, mute;
  HANDLE ev;
  int ch, isfloat, blk;         /* canais, float32 (senao int16), bytes por frame */
  uint32_t cap;                 /* frames no buffer */
  uint8_t* ring;
  uint32_t rd, count;           /* protegidos por mix->lock */
  uint8_t* stage;               /* GetBuffer devolve este; ReleaseBuffer copia para o ring */
  uint32_t getn;                /* frames pedidos no GetBuffer pendente */
  uint64_t consumed, lastpos;   /* frames tirados para a mistura; ultima posicao do IAudioClock */
};

/* Misturador do processo. A tabela e global (o WINE.DLL serve todos os
 * processos); o amix fica na memoria do processo dono e so ele mexe. */
struct amix {
  uint32_t kpid;
  volatile int lock;
  struct ao* cl[AMAX];
  int n;
  volatile int wake;
  int thread, opened, warned, first;
  volatile int queued;          /* frames na fila do kernel (IAudioClock) */
};
static struct {
  volatile uint32_t kpid;
  struct amix* m;
} mtab[16];
static volatile int mtab_lock;

static struct amix* mix_get(void) {
  uint32_t kpid = wp()->kpid;
  struct amix* m = 0;
  struct amix* fresh = (struct amix*)wzalloc(sizeof(*m)); /* fora da trava global (kill no meio) */
  int i, freei = -1;
  wglock(&mtab_lock);
  for (i = 0; i < 16; i++) {
    if (mtab[i].kpid == kpid && mtab[i].m) {
      m = mtab[i].m;
      break;
    }
    if (!mtab[i].kpid && freei < 0) freei = i;
  }
  if (!m && freei >= 0 && fresh) {
    m = fresh;
    fresh = 0;
    m->kpid = kpid;
    mtab[freei].m = m;
    mtab[freei].kpid = kpid;
  }
  wgunlock(&mtab_lock);
  if (fresh) k_free(fresh);
  return m;
}

/* util.c (wine_pid_gone): o processo acabou; o kernel ja soltou a placa. */
void waudio_pid_gone(uint32_t kpid) {
  int i;
  for (i = 0; i < 16; i++)
    if (mtab[i].kpid == kpid) {
      mtab[i].m = 0;
      mtab[i].kpid = 0;
    }
}

static struct comobj* ao_new(const char* name, com_handler h, int kind) {
  struct ao* d = (struct ao*)wzalloc(sizeof(*d));
  struct comobj* o;
  if (!d) return 0;
  d->kind = kind;
  o = com_new(name, h, d);
  if (!o) return 0;
  o->plain = 1;
  d->self = o;
  return o;
}

/* QueryInterface: so IUnknown e a interface do objeto. */
static long qi_only(struct comobj* self, uintptr_t* a, const guid_t iid) {
  if (!a[1]) return E_POINTER;
  if (geq((const void*)a[0], IID_UNK) || geq((const void*)a[0], iid)) {
    *(void**)a[1] = self;
    __sync_fetch_and_add(&self->refs, 1);
    return S_OK;
  }
  if (wine_debug) wlogx("som: QI negado ", get32((const uint8_t*)a[0]));
  *(void**)a[1] = 0;
  return E_NOINTERFACE;
}

static wchar16* co_wstr(const wchar16* s) {
  size_t n = (wstrlen16(s) + 1) * 2;
  wchar16* w = (wchar16*)wheap_alloc(n);
  if (w) memcpy(w, s, n);
  return w;
}

/* WAVEFORMATEXTENSIBLE de mistura: 48 kHz, 2 canais, float 32. */
#define MIXFMT_LEN 40
static void mix_format(uint8_t* f) {
  memset(f, 0, MIXFMT_LEN);
  put16(f + 0, 0xFFFE);         /* WAVE_FORMAT_EXTENSIBLE */
  put16(f + 2, 2);
  put32(f + 4, RATE);
  put32(f + 8, RATE * 8);
  put16(f + 12, 8);
  put16(f + 14, 32);
  put16(f + 16, 22);
  put16(f + 18, 32);            /* wValidBitsPerSample */
  put32(f + 20, 3);             /* SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT */
  memcpy(f + 24, SUB_FLOAT, 16);
}
static uint8_t* co_mix_format(void) {
  uint8_t* f = (uint8_t*)wheap_alloc(MIXFMT_LEN);
  if (f) mix_format(f);
  return f;
}

/* 1 se o formato serve: 48 kHz, 1..8 canais, float 32 ou PCM 16. */
static int fmt_ok(const uint8_t* f, int* ch, int* isfloat) {
  uint16_t tag, bits, blk;
  uint32_t rate;
  int fl, pcm;
  if (!f) return 0;
  tag = get16(f);
  *ch = get16(f + 2);
  rate = get32(f + 4);
  blk = get16(f + 12);
  bits = get16(f + 14);
  if (tag == 0xFFFE) {
    if (get16(f + 16) < 22) return 0;
    fl = geq(f + 24, SUB_FLOAT);
    pcm = geq(f + 24, SUB_PCM);
  } else {
    fl = tag == 3;
    pcm = tag == 1;
  }
  if (rate != RATE || *ch < 1 || *ch > 8) return 0;
  if (!((fl && bits == 32) || (pcm && bits == 16))) return 0;
  if (blk != *ch * bits / 8) return 0;
  *isfloat = fl;
  return 1;
}

static void log_fmt(const char* what, const uint8_t* f) {
  if (!f) return;
  wlogx(what, ((uint64_t)get16(f) << 48) | ((uint64_t)get16(f + 2) << 32) | ((uint64_t)get16(f + 14) << 24) |
                  get32(f + 4));
}

/* ---------- misturador ---------- */

/* Tira ate PERIOD frames do cliente c e soma em acc (L, R). Com mix->lock. */
static void mix_from(struct ao* c, float* acc) {
  uint32_t i, n = c->count < PERIOD ? c->count : PERIOD;
  for (i = 0; i < n; i++) {
    const uint8_t* p = c->ring + (size_t)((c->rd + i) % c->cap) * (size_t)c->blk;
    float l, r;
    if (c->isfloat) {
      memcpy(&l, p, 4);
      if (c->ch > 1) memcpy(&r, p + 4, 4);
      else r = l;
    } else {
      int16_t s0, s1;
      memcpy(&s0, p, 2);
      s1 = s0;
      if (c->ch > 1) memcpy(&s1, p + 2, 2);
      l = (float)s0 * (1.0f / 32768.0f);
      r = (float)s1 * (1.0f / 32768.0f);
    }
    if (!c->mute) {
      acc[2 * i] += l;
      acc[2 * i + 1] += r;
    }
  }
  c->rd = (c->rd + n) % c->cap;
  c->count -= n;
  c->consumed += n;
}

static WINAPI DWORD pump_main(void* p) {
  struct amix* m = (struct amix*)p;
  BOOL(WINAPI * setev)(HANDLE) = (BOOL(WINAPI*)(HANDLE))builtin_lookup("SetEvent");
  float acc[PERIOD * 2];
  int16_t out[PERIOD * 2];
  HANDLE evs[AMAX];
  uint64_t idle = 0, next = 0, retry = 0, blocks = 0;
  ka_ready();
  wlog("som: misturador do processo ligado", 0);
  for (;;) {
    int i, nrun = 0, nev = 0;
    uint64_t now = k_ms();
    wglock(&m->lock);
    for (i = 0; i < m->n; i++) {
      struct ao* c = m->cl[i];
      if (c->running && c->self->refs <= 0) c->running = 0; /* o programa soltou sem Stop */
      if (c->running) nrun++;
    }
    wgunlock(&m->lock);

    if (!nrun) {
      if (m->opened && now - idle > 1500) {
        ka_close(1);
        m->opened = 0;
        m->queued = 0;
        wlogx("som: placa solta; blocos de 10 ms tocados ", blocks);
      }
      if (!m->opened) {
        int w = m->wake;
        k_futex_wait(&m->wake, w, 1000);
      } else {
        nap(10);
      }
      next = 0;
      continue;
    }
    idle = now;

    if (!m->opened && now >= retry) {
      int r = ka_pending ? ka_open(RATE, 2, 16) : -9;
      if (r == 0) {
        m->opened = 1;
        m->warned = 0;
        wlog("som: placa aberta (48 kHz, 16 bits, estereo)", 0);
      } else {
        retry = now + 1000;
        if (!m->warned) wlogx("som: k_audio_open recusou (-2 = outro programa com o som) ", (uint64_t)(int64_t)r);
        m->warned = 1;
      }
    }
    {
      /* Ritmo: o relogio manda; com a fila do kernel curta pode adiantar ate
       * 50 ms. So pela fila (k_audio_pending) o misturador chegou a girar
       * solto (1,9 milhao de blocos em minutos) quando ela devolvia 0. */
      int q = 0, lim = 0;
      if (m->opened) {
        q = ka_pending() / 4;
        if (q >= AHEAD) {
          m->queued = q;
          nap(3);
          continue;
        }
        if (q < AHEAD / 2) lim = AHEAD * 1000 / RATE;
      }
      m->queued = q;
      if (!next || next + 200 < now) next = now; /* comeco, ou depois de uma parada */
      if ((int64_t)(next - now) > lim) {
        int w = (int)((int64_t)(next - now) - lim);
        nap(w > 5 ? 5 : w);
        continue;
      }
      next += PERIOD * 1000 / RATE;
    }

    memset(acc, 0, sizeof(acc));
    wglock(&m->lock);
    for (i = 0; i < m->n; i++) {
      struct ao* c = m->cl[i];
      if (!c->running) continue;
      mix_from(c, acc);
      if (c->evcb && c->ev) evs[nev++] = c->ev;
    }
    wgunlock(&m->lock);
    for (i = 0; i < nev; i++)
      if (setev) setev(evs[i]);

    if (m->opened) {
      for (i = 0; i < PERIOD * 2; i++) {
        float v = acc[i];
        if (v > 1.0f) v = 1.0f;
        if (v < -1.0f) v = -1.0f;
        out[i] = (int16_t)(v * 32767.0f);
      }
      if (ka_write(out, (int)sizeof(out)) < 0) {
        wlog("som: k_audio_write falhou; placa solta", 0);
        ka_close(0);
        m->opened = 0;
        retry = k_ms() + 1000;
      } else {
        if (!m->first) wlog("som: primeiro bloco na placa", 0);
        m->first = 1;
        blocks++;
      }
    }
  }
  return 0;
}

static void mix_start(struct amix* m) {
  if (!m->thread) {
    HANDLE(WINAPI * ct)(void*, size_t, void*, void*, DWORD, DWORD*) =
        (HANDLE(WINAPI*)(void*, size_t, void*, void*, DWORD, DWORD*))builtin_lookup("CreateThread");
    DWORD tid = 0;
    m->thread = 1;
    if (!ct || !ct(0, 0, (void*)pump_main, m, 0, &tid)) {
      m->thread = 0;
      wlog("som: CreateThread do misturador falhou", 0);
      return;
    }
  }
  __sync_fetch_and_add(&m->wake, 1);
  k_futex_wake(&m->wake, 1);
}

/* ---------- IAudioClient e servicos ---------- */

static struct comobj* client_new(void);

static long render_h(struct comobj* self, int slot, uintptr_t* a) {
  struct ao* c = ((struct ao*)self->data)->cl;
  switch (slot) {
    case 0: return qi_only(self, a, IID_RENDER);
    case 3: { /* GetBuffer(frames, BYTE**) */
      uint32_t n = (uint32_t)a[0];
      if (!a[1]) return E_POINTER;
      *(uint8_t**)a[1] = 0;
      if (c->getn) return AUDCLNT_E_OUT_OF_ORDER;
      if (n > c->cap - c->count) return AUDCLNT_E_BUFFER_TOO_LARGE;
      if (!n) return S_OK;
      c->getn = n;
      *(uint8_t**)a[1] = c->stage;
      return S_OK;
    }
    case 4: { /* ReleaseBuffer(frames, flags) */
      uint32_t n = (uint32_t)a[0], i, w;
      if (n > c->getn) return AUDCLNT_E_INVALID_SIZE;
      if (n) {
        if ((uint32_t)a[1] & AUDCLNT_BUFFERFLAGS_SILENT) memset(c->stage, 0, (size_t)n * (size_t)c->blk);
        wglock(&c->mix->lock);
        w = (c->rd + c->count) % c->cap;
        for (i = 0; i < n;) {
          uint32_t run = c->cap - w;
          if (run > n - i) run = n - i;
          memcpy(c->ring + (size_t)w * c->blk, c->stage + (size_t)i * c->blk, (size_t)run * c->blk);
          i += run;
          w = (w + run) % c->cap;
        }
        c->count += n;
        wgunlock(&c->mix->lock);
      }
      c->getn = 0;
      return S_OK;
    }
  }
  return E_NOTIMPL;
}

static long clock_h(struct comobj* self, int slot, uintptr_t* a) {
  struct ao* c = ((struct ao*)self->data)->cl;
  switch (slot) {
    case 0: return qi_only(self, a, IID_CLOCK);
    case 3: /* GetFrequency(UINT64*) */
      if (!a[0]) return E_POINTER;
      *(uint64_t*)a[0] = RATE;
      return S_OK;
    case 4: { /* GetPosition(UINT64* pos, UINT64* qpc) */
      uint64_t q = (uint64_t)(uint32_t)c->mix->queued, pos;
      if (!a[0]) return E_POINTER;
      pos = c->consumed > q ? c->consumed - q : 0;
      if (pos < c->lastpos) pos = c->lastpos;
      c->lastpos = pos;
      *(uint64_t*)a[0] = pos;
      if (a[1]) *(uint64_t*)a[1] = k_ms() * 10000u; /* QueryPerformanceCounter e em ms, em 100 ns */
      return S_OK;
    }
    case 5: /* GetCharacteristics(DWORD*) */
      if (a[0]) *(DWORD*)a[0] = 0;
      return S_OK;
  }
  return E_NOTIMPL;
}

static long session_h(struct comobj* self, int slot, uintptr_t* a) {
  static const wchar16 empty[] = {0};
  switch (slot) {
    case 0: return qi_only(self, a, IID_SESSION);
    case 3: /* GetState */
      if (a[0]) *(int*)a[0] = ((struct ao*)self->data)->cl->running ? 1 : 0;
      return S_OK;
    case 4: /* GetDisplayName */
    case 6: /* GetIconPath */
      if (!a[0]) return E_POINTER;
      *(wchar16**)a[0] = co_wstr(empty);
      return S_OK;
    case 8: /* GetGroupingParam(GUID*) */
      if (a[0]) memset((void*)a[0], 0, 16);
      return S_OK;
    case 5: case 7: case 9: case 10: case 11: /* Set..., Register/UnregisterAudioSessionNotification */
      return S_OK;
  }
  return E_NOTIMPL;
}

/* Volumes: os float chegam em XMM e o comobj so ve os inteiros; o Chrome
 * aplica o volume dele antes, entao Set* so responde S_OK. */
static long svol_h(struct comobj* self, int slot, uintptr_t* a) {
  struct ao* c = ((struct ao*)self->data)->cl;
  switch (slot) {
    case 0: return qi_only(self, a, IID_SVOL);
    case 3: return S_OK; /* SetMasterVolume */
    case 4:
      if (a[0]) *(float*)a[0] = 1.0f;
      return S_OK;
    case 5: c->mute = a[0] != 0; return S_OK; /* SetMute(BOOL, ctx) */
    case 6:
      if (a[0]) *(BOOL*)a[0] = c->mute;
      return S_OK;
  }
  return E_NOTIMPL;
}

static long streamvol_h(struct comobj* self, int slot, uintptr_t* a) {
  struct ao* c = ((struct ao*)self->data)->cl;
  uint32_t i;
  switch (slot) {
    case 0: return qi_only(self, a, IID_STREAMVOL);
    case 3:
      if (a[0]) *(uint32_t*)a[0] = (uint32_t)c->ch;
      return S_OK;
    case 4: case 6: return S_OK; /* SetChannelVolume, SetAllVolumes */
    case 5:
      if (a[1]) *(float*)a[1] = 1.0f;
      return S_OK;
    case 7:
      for (i = 0; a[1] && i < (uint32_t)a[0]; i++) ((float*)a[1])[i] = 1.0f;
      return S_OK;
  }
  return E_NOTIMPL;
}

static struct comobj* service_new(struct ao* c, const char* name, com_handler h, int kind) {
  struct comobj* o = ao_new(name, h, kind);
  if (o) ((struct ao*)o->data)->cl = c;
  return o;
}

static long client_h(struct comobj* self, int slot, uintptr_t* a) {
  struct ao* c = (struct ao*)self->data;
  switch (slot) {
    case 0: return qi_only(self, a, IID_CLIENT);
    case 3: { /* Initialize(mode, flags, hnsBuffer, hnsPeriod, fmt, session) */
      int ch = 0, fl = 0;
      int64_t hns = (int64_t)a[2];
      uint64_t frames;
      log_fmt("som: Initialize, formato (tag canais bits taxa) ", (const uint8_t*)a[4]);
      if (c->init) return AUDCLNT_E_ALREADY_INITIALIZED;
      if (a[0] != 0) return AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED;
      if (!fmt_ok((const uint8_t*)a[4], &ch, &fl)) return AUDCLNT_E_UNSUPPORTED_FORMAT;
      c->mix = mix_get();
      if (!c->mix) return E_OUTOFMEMORY;
      frames = hns > 0 ? (uint64_t)hns * RATE / 10000000u : 0;
      if (frames < 4 * PERIOD) frames = 4 * PERIOD;
      if (frames > RATE) frames = RATE; /* 1 s */
      frames = (frames + PERIOD - 1) / PERIOD * PERIOD;
      c->ch = ch;
      c->isfloat = fl;
      c->blk = ch * (fl ? 4 : 2);
      c->cap = (uint32_t)frames;
      c->ring = (uint8_t*)wzalloc((size_t)c->cap * c->blk);
      c->stage = (uint8_t*)wzalloc((size_t)c->cap * c->blk);
      if (!c->ring || !c->stage) return E_OUTOFMEMORY;
      c->evcb = ((uint32_t)a[1] & AUDCLNT_STREAMFLAGS_EVENTCALLBACK) != 0;
      wglock(&c->mix->lock);
      if (c->mix->n >= AMAX) {
        wgunlock(&c->mix->lock);
        wlog("som: clientes demais no processo", 0);
        return E_OUTOFMEMORY;
      }
      c->mix->cl[c->mix->n++] = c;
      wgunlock(&c->mix->lock);
      c->init = 1;
      wlogx("som: IAudioClient pronto, buffer em frames ", c->cap);
      return S_OK;
    }
    case 4: /* GetBufferSize(UINT32*) */
      if (!a[0]) return E_POINTER;
      if (!c->init) return AUDCLNT_E_NOT_INITIALIZED;
      *(uint32_t*)a[0] = c->cap;
      return S_OK;
    case 5: /* GetStreamLatency */
      if (!a[0]) return E_POINTER;
      if (!c->init) return AUDCLNT_E_NOT_INITIALIZED;
      *(int64_t*)a[0] = PERIOD_HNS;
      return S_OK;
    case 6: /* GetCurrentPadding(UINT32*) */
      if (!a[0]) return E_POINTER;
      if (!c->init) return AUDCLNT_E_NOT_INITIALIZED;
      *(uint32_t*)a[0] = c->count;
      return S_OK;
    case 7: { /* IsFormatSupported(mode, fmt, closest**) */
      int ch, fl;
      if (a[2]) *(void**)a[2] = 0;
      if (!a[1]) return E_POINTER;
      if (a[0] != 0) return AUDCLNT_E_UNSUPPORTED_FORMAT;
      if (fmt_ok((const uint8_t*)a[1], &ch, &fl)) return S_OK;
      log_fmt("som: formato recusado (tag canais bits taxa) ", (const uint8_t*)a[1]);
      if (a[2]) {
        *(void**)a[2] = co_mix_format();
        return S_FALSE;
      }
      return AUDCLNT_E_UNSUPPORTED_FORMAT;
    }
    case 8: /* GetMixFormat(WAVEFORMATEX**) */
      if (!a[0]) return E_POINTER;
      *(void**)a[0] = co_mix_format();
      return *(void**)a[0] ? S_OK : E_OUTOFMEMORY;
    case 9: /* GetDevicePeriod(default*, min*) */
      if (a[0]) *(int64_t*)a[0] = PERIOD_HNS;
      if (a[1]) *(int64_t*)a[1] = PERIOD_HNS;
      return S_OK;
    case 10: /* Start */
      if (!c->init) return AUDCLNT_E_NOT_INITIALIZED;
      if (c->running) return AUDCLNT_E_NOT_STOPPED;
      if (c->evcb && !c->ev) return AUDCLNT_E_EVENTHANDLE_NOT_SET;
      c->running = 1;
      mix_start(c->mix);
      if (wine_debug) wlog("som: Start", 0);
      return S_OK;
    case 11: /* Stop */
      if (!c->init) return AUDCLNT_E_NOT_INITIALIZED;
      if (!c->running) return S_FALSE;
      c->running = 0;
      if (wine_debug) wlog("som: Stop", 0);
      return S_OK;
    case 12: /* Reset */
      if (!c->init) return AUDCLNT_E_NOT_INITIALIZED;
      if (c->running) return AUDCLNT_E_NOT_STOPPED;
      wglock(&c->mix->lock);
      c->rd = 0;
      c->count = 0;
      c->consumed = 0;
      c->lastpos = 0;
      wgunlock(&c->mix->lock);
      return S_OK;
    case 13: /* SetEventHandle */
      if (!c->init) return AUDCLNT_E_NOT_INITIALIZED;
      if (!c->evcb) return AUDCLNT_E_EVENTHANDLE_NOT_EXPECTED;
      if (!a[0]) return E_INVALIDARG;
      c->ev = (HANDLE)a[0];
      return S_OK;
    case 14: { /* GetService(iid, void**) */
      const void* iid = (const void*)a[0];
      struct comobj* o = 0;
      if (!a[1]) return E_POINTER;
      *(void**)a[1] = 0;
      if (!c->init) return AUDCLNT_E_NOT_INITIALIZED;
      if (geq(iid, IID_RENDER)) o = service_new(c, "IAudioRenderClient", render_h, K_RENDER);
      else if (geq(iid, IID_CLOCK)) o = service_new(c, "IAudioClock", clock_h, K_CLOCK);
      else if (geq(iid, IID_SESSION)) o = service_new(c, "IAudioSessionControl", session_h, K_SESSION);
      else if (geq(iid, IID_SVOL)) o = service_new(c, "ISimpleAudioVolume", svol_h, K_SVOL);
      else if (geq(iid, IID_STREAMVOL)) o = service_new(c, "IAudioStreamVolume", streamvol_h, K_STREAMVOL);
      else {
        wlogx("som: GetService sem essa interface ", get32((const uint8_t*)iid));
        return E_NOINTERFACE;
      }
      if (!o) return E_OUTOFMEMORY;
      *(void**)a[1] = o;
      return S_OK;
    }
  }
  return E_NOTIMPL; /* IAudioClient2/3 sao negados no QI */
}

static struct comobj* client_new(void) { return ao_new("IAudioClient", client_h, K_CLIENT); }

/* ---------- aparelho, lista, propriedades, enumerador ---------- */

static long props_h(struct comobj* self, int slot, uintptr_t* a) {
  (void)self;
  switch (slot) {
    case 0: return qi_only(self, a, IID_PROPS);
    case 3: /* GetCount */
      if (a[0]) *(DWORD*)a[0] = 3;
      return S_OK;
    case 4: { /* GetAt(i, PROPERTYKEY*) */
      uint8_t* k = (uint8_t*)a[1];
      if (!k || a[0] >= 3) return E_INVALIDARG;
      if (a[0] == 0) memcpy(k, PK_DEVICE, 16), put32(k + 16, 14);
      if (a[0] == 1) memcpy(k, PK_DEVICE, 16), put32(k + 16, 2);
      if (a[0] == 2) memcpy(k, PK_ENDPOINT, 16), put32(k + 16, 0);
      return S_OK;
    }
    case 5: { /* GetValue(const PROPERTYKEY*, PROPVARIANT*) */
      const uint8_t* k = (const uint8_t*)a[0];
      uint8_t* pv = (uint8_t*)a[1];
      uint32_t pid;
      if (!k || !pv) return E_POINTER;
      memset(pv, 0, 24);
      pid = get32(k + 16);
      if (geq(k, PK_DEVICE) && (pid == 14 || pid == 2)) {
        put16(pv, VT_LPWSTR);
        *(wchar16**)(pv + 8) = co_wstr(pid == 14 ? dev_name : dev_desc);
      } else if (geq(k, PK_IFACE) && pid == 2) {
        put16(pv, VT_LPWSTR);
        *(wchar16**)(pv + 8) = co_wstr(iface_name);
      } else if (geq(k, PK_ENDPOINT) && pid == 0) { /* FormFactor: Speakers */
        put16(pv, VT_UI4);
        put32(pv + 8, 1);
      } else if (geq(k, PK_ENDPOINT) && pid == 3) { /* PhysicalSpeakers */
        put16(pv, VT_UI4);
        put32(pv + 8, 3);
      } else if (geq(k, PK_ENGINE) && pid == 0) { /* DeviceFormat */
        put16(pv, VT_BLOB);
        put32(pv + 8, MIXFMT_LEN);
        *(uint8_t**)(pv + 16) = co_mix_format();
      } else {
        put16(pv, VT_EMPTY);
      }
      return S_OK;
    }
    case 6: return STG_E_ACCESSDENIED; /* SetValue */
    case 7: return S_OK;               /* Commit */
  }
  return E_NOTIMPL;
}

static long endpoint_h(struct comobj* self, int slot, uintptr_t* a) {
  if (slot == 0) return qi_only(self, a, IID_ENDPOINT);
  if (slot == 3) { /* GetDataFlow */
    if (!a[0]) return E_POINTER;
    *(int*)a[0] = 0; /* eRender */
    return S_OK;
  }
  return E_NOTIMPL;
}

static long dev_h(struct comobj* self, int slot, uintptr_t* a) {
  switch (slot) {
    case 0:
      if (a[1] && geq((const void*)a[0], IID_ENDPOINT)) {
        *(void**)a[1] = ao_new("IMMEndpoint", endpoint_h, K_ENDPT);
        return *(void**)a[1] ? S_OK : E_OUTOFMEMORY;
      }
      return qi_only(self, a, IID_DEV);
    case 3: { /* Activate(iid, clsctx, params, void**) */
      const void* iid = (const void*)a[0];
      if (!a[3]) return E_POINTER;
      *(void**)a[3] = 0;
      if (!geq(iid, IID_CLIENT)) {
        wlogx("som: Activate sem essa interface ", get32((const uint8_t*)iid));
        return E_NOINTERFACE;
      }
      *(void**)a[3] = client_new();
      return *(void**)a[3] ? S_OK : E_OUTOFMEMORY;
    }
    case 4: /* OpenPropertyStore(access, IPropertyStore**) */
      if (!a[1]) return E_POINTER;
      *(void**)a[1] = ao_new("IPropertyStore (som)", props_h, K_PROPS);
      return *(void**)a[1] ? S_OK : E_OUTOFMEMORY;
    case 5: /* GetId(LPWSTR*) */
      if (!a[0]) return E_POINTER;
      *(wchar16**)a[0] = co_wstr(dev_id);
      return *(void**)a[0] ? S_OK : E_OUTOFMEMORY;
    case 6: /* GetState */
      if (!a[0]) return E_POINTER;
      *(DWORD*)a[0] = 1; /* DEVICE_STATE_ACTIVE */
      return S_OK;
  }
  return E_NOTIMPL;
}

static struct comobj* dev_new(void) { return ao_new("IMMDevice (Alto-falantes SODOS)", dev_h, K_DEV); }

static long coll_h(struct comobj* self, int slot, uintptr_t* a) {
  struct ao* d = (struct ao*)self->data;
  switch (slot) {
    case 0: return qi_only(self, a, IID_COLL);
    case 3:
      if (!a[0]) return E_POINTER;
      *(uint32_t*)a[0] = (uint32_t)d->count_dev;
      return S_OK;
    case 4:
      if (!a[1]) return E_POINTER;
      *(void**)a[1] = 0;
      if ((uint32_t)a[0] >= (uint32_t)d->count_dev) return E_INVALIDARG;
      *(void**)a[1] = dev_new();
      return *(void**)a[1] ? S_OK : E_OUTOFMEMORY;
  }
  return E_NOTIMPL;
}

static int is_render(uintptr_t flow) { return flow == 0 || flow == 2; } /* eRender, eAll */

static long enum_h(struct comobj* self, int slot, uintptr_t* a) {
  switch (slot) {
    case 0: return qi_only(self, a, IID_ENUM);
    case 3: { /* EnumAudioEndpoints(flow, mask, IMMDeviceCollection**) */
      struct comobj* o;
      if (!a[2]) return E_POINTER;
      o = ao_new("IMMDeviceCollection", coll_h, K_COLL);
      if (!o) return E_OUTOFMEMORY;
      ((struct ao*)o->data)->count_dev = is_render(a[0]) && ((uint32_t)a[1] & 1u) ? 1 : 0;
      *(void**)a[2] = o;
      return S_OK;
    }
    case 4: /* GetDefaultAudioEndpoint(flow, role, IMMDevice**) */
      if (!a[2]) return E_POINTER;
      *(void**)a[2] = 0;
      if (a[0] != 0) return E_NOTFOUND; /* sem entrada (microfone) */
      *(void**)a[2] = dev_new();
      return *(void**)a[2] ? S_OK : E_OUTOFMEMORY;
    case 5: { /* GetDevice(id, IMMDevice**) */
      const wchar16* id = (const wchar16*)a[0];
      size_t n = wstrlen16(dev_id);
      if (!a[1]) return E_POINTER;
      *(void**)a[1] = 0;
      if (!id || wstrlen16(id) != n || memcmp(id, dev_id, n * 2) != 0) return E_NOTFOUND;
      *(void**)a[1] = dev_new();
      return *(void**)a[1] ? S_OK : E_OUTOFMEMORY;
    }
    case 6: case 7: return S_OK; /* Register/UnregisterEndpointNotificationCallback */
  }
  return E_NOTIMPL;
}

/* sys.c (CoCreateInstance): 1 = criado. */
int waudio_cocreate(const void* clsid, void** out) {
  if (!geq(clsid, CLSID_ENUM)) return 0;
  *out = ao_new("IMMDeviceEnumerator", enum_h, K_ENUM);
  wlog("som: CoCreateInstance(CLSID_MMDeviceEnumerator)", 0);
  return *out != 0;
}
