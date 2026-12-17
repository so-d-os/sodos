/* dsound.c - DirectSound para os programas do Windows (32 e 64 bits) sobre o
 * k_audio_* do kernel (docs/AUDIO.md).
 *
 * Primeiro alvo: o OpenAL Soft antigo do AssaultCube (WINE32), que so toca
 * pelo DirectSound: DirectSoundEnumerateA, DirectSoundCreate,
 * SetCooperativeLevel, GetSpeakerConfig, buffer primario (SetFormat), um
 * buffer secundario em laco (Play LOOPING) e, numa thread dele,
 * GetCurrentPosition + Lock/Unlock do que ja tocou. Jogos que tocam cada
 * efeito num buffer proprio (Play sem laco, volume, pan, frequencia,
 * IDirectSoundNotify) tambem servem.
 *
 * Objetos com vtable propria (funcoes WINAPI com a assinatura do SDK), e nao o
 * comobj do winrt.c: assim o mesmo codigo serve no WINE32 (stdcall, cada
 * metodo tira os seus argumentos da pilha) sem tabela de aridade.
 *
 * Mistura: cada IDirectSound tem uma thread (ds_pump) que, a cada 10 ms de
 * som, le um periodo de cada buffer tocando (a partir do cursor de
 * reproducao, convertendo da frequencia dele para 48 kHz por interpolacao
 * linear), soma com volume e pan, converte para 16 bits estereo e manda ao
 * k_audio_write, mantendo uns 50 ms na fila do kernel, como o wasapi.c. O
 * cursor de reproducao anda o que foi lido. Sem buffer tocando por 1,5 s a
 * placa e solta. Se outro programa esta com a placa, o cursor anda no ritmo
 * do relogio do mesmo jeito (o programa nao para esperando) e a abertura e
 * tentada de novo a cada segundo.
 *
 * Captura (DirectSoundCapture): continua "sem aparelho". */
#include <so.h>
#include <string.h>
#include <stddef.h>
#include "wine_int.h"

void* builtin_lookup(const char* name);

#define S_OK 0
#define S_FALSE 1
#define E_NOINTERFACE ((long)0x80004002)
#define E_POINTER ((long)0x80004003)
#define E_NOTIMPL ((long)0x80004001)
#define E_OUTOFMEMORY ((long)0x8007000E)
#define DSERR_INVALIDPARAM ((long)0x80070057)
#define DSERR_INVALIDCALL ((long)0x88780032)
#define DSERR_BADFORMAT ((long)0x88780064)
#define DSERR_NODRIVER ((long)0x88780078)
#define DSERR_CONTROLUNAVAIL ((long)0x8878001E)
#define DSERR_UNSUPPORTED E_NOTIMPL
#define CLASS_E_NOAGGREGATION ((long)0x80040110)

#define DSBCAPS_PRIMARYBUFFER 0x1u
#define DSBCAPS_LOCSOFTWARE 0x8u
#define DSBCAPS_CTRL3D 0x10u
#define DSBCAPS_CTRLPOSITIONNOTIFY 0x100u
#define DSBPLAY_LOOPING 0x1u
#define DSBSTATUS_PLAYING 0x1u
#define DSBSTATUS_LOOPING 0x4u
#define DSBLOCK_FROMWRITECURSOR 0x1u
#define DSBLOCK_ENTIREBUFFER 0x2u
#define DSBPN_OFFSETSTOP 0xFFFFFFFFu
#define DSSPEAKER_STEREO 4u

#define RATE 48000
#define PERIOD 480 /* frames: 10 ms */
#define AHEAD 2400 /* frames na fila do kernel: 50 ms */
#define DSMAX 256  /* buffers secundarios por IDirectSound */
#define NOTEMAX 64 /* eventos sinalizados por periodo */

typedef uint8_t guid_t[16];
#define G(a, b, c, d0, d1, d2, d3, d4, d5, d6, d7)                                                     \
  {(uint8_t)(a), (uint8_t)((a) >> 8), (uint8_t)((a) >> 16), (uint8_t)((a) >> 24), (uint8_t)(b),        \
   (uint8_t)((b) >> 8), (uint8_t)(c), (uint8_t)((c) >> 8), d0, d1, d2, d3, d4, d5, d6, d7}

static const guid_t IID_UNK = G(0x00000000, 0x0000, 0x0000, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46);
static const guid_t IID_DS = G(0x279AFA83, 0x4981, 0x11CE, 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60);
static const guid_t IID_DS8 = G(0xC50A7E93, 0xF395, 0x4834, 0x9E, 0xF6, 0x7F, 0xA9, 0x9D, 0xE5, 0x09, 0x66);
static const guid_t IID_DSB = G(0x279AFA85, 0x4981, 0x11CE, 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60);
static const guid_t IID_DSB8 = G(0x6825A449, 0x7524, 0x4D82, 0x92, 0x0F, 0x50, 0xE3, 0x6A, 0xB3, 0xAB, 0x1E);
static const guid_t IID_DSNOTIFY = G(0xB0210783, 0x89CD, 0x11D0, 0xAF, 0x08, 0x00, 0xA0, 0xC9, 0x25, 0xCD, 0x16);
static const guid_t CLSID_DS = G(0x47D4D946, 0x62E8, 0x11CF, 0x93, 0xBC, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
static const guid_t CLSID_DS8 = G(0x3901CC3F, 0x84B5, 0x4FA4, 0xBA, 0x35, 0xAA, 0x81, 0x72, 0xB8, 0xA0, 0x9B);
/* o aparelho do SODOS na enumeracao */
static const guid_t DSDEV_SODOS = G(0x534F444F, 0x0000, 0x4000, 0x80, 0x00, 0x53, 0x4F, 0x44, 0x4F, 0x53, 0x01);
/* aparelhos de captura: DSDEVID_DefaultCapture e DefaultVoiceCapture */
static const guid_t DSDEV_DEFCAP = G(0xDEF00001, 0x9C6D, 0x47ED, 0xAA, 0xF1, 0x4D, 0xDA, 0x8F, 0x2B, 0x5C, 0x03);
static const guid_t DSDEV_DEFVCAP = G(0xDEF00003, 0x9C6D, 0x47ED, 0xAA, 0xF1, 0x4D, 0xDA, 0x8F, 0x2B, 0x5C, 0x03);

static const guid_t SUB_PCM = G(0x00000001, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71);
static const guid_t SUB_FLOAT = G(0x00000003, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71);

static int geq(const void* a, const void* b) { return memcmp(a, b, 16) == 0; }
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

/* ---------- estruturas ---------- */

struct dsbdesc {          /* DSBUFFERDESC */
  DWORD size, flags, bytes, reserved;
  const uint8_t* fmt;     /* WAVEFORMATEX* */
  uint8_t algo[16];       /* guid3DAlgorithm (DirectX 7+) */
};

struct dsdev;
struct dsbuf {
  void** vtbl;            /* IDirectSoundBuffer8 */
  void** vtbl_notify;     /* IDirectSoundNotify (este endereco e o objeto) */
  volatile int refs;
  struct dsdev* dev;
  int primary;
  uint8_t* raw;           /* contador de referencias (+0) e dados (+16): Duplicate divide */
  uint8_t* data;
  uint32_t size, flags;
  uint8_t fmt[40];
  int ch, bits, isfloat, blk;
  uint32_t freq, freq0;
  int vol, pan;
  float gl, gr;
  volatile int playing, looping;
  uint32_t pos;           /* cursor de reproducao (bytes, alinhado ao bloco) */
  uint32_t frac;          /* fracao do quadro seguinte, 16.16 */
  int nnote;
  uint32_t note_off[NOTEMAX];
  HANDLE note_ev[NOTEMAX];
};

struct dsdev {
  void** vtbl;            /* IDirectSound8 */
  volatile int refs;      /* do programa */
  volatile int holds;     /* programa (1) + buffers vivos */
  volatile int lock;
  struct dsbuf* b[DSMAX];
  int n;
  struct dsbuf* prim;
  uint8_t pfmt[40];       /* formato do primario (SetFormat) */
  volatile int wake, kill;
  int thread, opened, warned, first;
};

static void** const vt_dev;
static void** const vt_buf;
static void** const vt_notify;

/* ---------- volume ---------- */

/* centesimos de dB (<= 0) -> ganho: 10^(mb/2000) */
static float db2lin(int mb) {
  float g = 1.0f;
  int x;
  if (mb >= 0) return 1.0f;
  if (mb <= -10000) return 0.0f;
  x = -mb;
  while (x >= 2000) {
    g *= 0.1f;
    x -= 2000;
  }
  while (x >= 100) {
    g *= 0.89125094f;
    x -= 100;
  }
  return g * (1.0f - (float)x * (1.0f - 0.89125094f) / 100.0f);
}
static void buf_gain(struct dsbuf* b) {
  float g = db2lin(b->vol);
  b->gl = g * (b->pan > 0 ? db2lin(-b->pan) : 1.0f);
  b->gr = g * (b->pan < 0 ? db2lin(b->pan) : 1.0f);
}

/* ---------- formato ---------- */

/* WAVEFORMATEX(TENSIBLE) -> campos do buffer. 0 se nao serve. */
static int fmt_parse(struct dsbuf* b, const uint8_t* f) {
  uint16_t tag, ch, blk, bits;
  uint32_t rate;
  int fl, pcm, len = 18;
  if (!f) return 0;
  tag = get16(f);
  ch = get16(f + 2);
  rate = get32(f + 4);
  blk = get16(f + 12);
  bits = get16(f + 14);
  if (tag == 0xFFFE) {
    if (get16(f + 16) < 22) return 0;
    fl = geq(f + 24, SUB_FLOAT);
    pcm = geq(f + 24, SUB_PCM);
    len = 40;
  } else {
    fl = tag == 3;
    pcm = tag == 1;
  }
  if (ch < 1 || ch > 8 || rate < 100 || rate > 200000) return 0;
  if (!((pcm && (bits == 8 || bits == 16)) || (fl && bits == 32))) return 0;
  if (blk != ch * bits / 8) return 0;
  memset(b->fmt, 0, sizeof(b->fmt));
  memcpy(b->fmt, f, (size_t)len);
  if (len == 18) b->fmt[16] = b->fmt[17] = 0; /* cbSize */
  b->ch = ch;
  b->bits = bits;
  b->isfloat = fl;
  b->blk = blk;
  b->freq = b->freq0 = rate;
  return 1;
}

static void fmt_default(uint8_t* f) { /* 44,1 kHz, 16 bits, estereo */
  uint16_t v16;
  uint32_t v32;
  memset(f, 0, 40);
  v16 = 1;
  memcpy(f, &v16, 2);
  v16 = 2;
  memcpy(f + 2, &v16, 2);
  v32 = 44100;
  memcpy(f + 4, &v32, 4);
  v32 = 44100 * 4;
  memcpy(f + 8, &v32, 4);
  v16 = 4;
  memcpy(f + 12, &v16, 2);
  v16 = 16;
  memcpy(f + 14, &v16, 2);
}

/* ---------- mistura ---------- */

static void frame_read(const struct dsbuf* b, uint32_t off, float* l, float* r) {
  const uint8_t* p = b->data + off;
  if (b->isfloat) {
    memcpy(l, p, 4);
    if (b->ch > 1) memcpy(r, p + 4, 4);
    else *r = *l;
  } else if (b->bits == 16) {
    int16_t s0, s1;
    memcpy(&s0, p, 2);
    s1 = s0;
    if (b->ch > 1) memcpy(&s1, p + 2, 2);
    *l = (float)s0 * (1.0f / 32768.0f);
    *r = (float)s1 * (1.0f / 32768.0f);
  } else {
    *l = (float)((int)p[0] - 128) * (1.0f / 128.0f);
    *r = b->ch > 1 ? (float)((int)p[1] - 128) * (1.0f / 128.0f) : *l;
  }
}

/* passou pelo deslocamento x indo de a para c (c ja dado a volta: c < a) */
static int crossed(uint32_t a, uint32_t c, int wrapped, uint32_t x) {
  if (!wrapped) return x >= a && x < c;
  return x >= a || x < c;
}

/* Le PERIOD quadros de b (48 kHz) somando em acc. Com dev->lock. Os eventos
 * de notificacao alcancados vao para ev[*nev]. */
static void buf_mix(struct dsbuf* b, float* acc, HANDLE* ev, int* nev) {
  uint32_t step = (uint32_t)(((uint64_t)b->freq << 16) / RATE);
  uint32_t start = b->pos, pos = b->pos, frac = b->frac;
  int i, wrapped = 0, stopped = 0;
  float gl = b->gl, gr = b->gr;
  for (i = 0; i < PERIOD; i++) {
    float l0, r0, l1, r1, t;
    uint32_t nxt = pos + (uint32_t)b->blk;
    if (nxt >= b->size) nxt = b->looping ? 0 : pos;
    frame_read(b, pos, &l0, &r0);
    frame_read(b, nxt, &l1, &r1);
    t = (float)frac * (1.0f / 65536.0f);
    acc[2 * i] += (l0 + (l1 - l0) * t) * gl;
    acc[2 * i + 1] += (r0 + (r1 - r0) * t) * gr;
    frac += step;
    while (frac >= 0x10000u) {
      frac -= 0x10000u;
      pos += (uint32_t)b->blk;
      if (pos >= b->size) {
        if (b->looping) {
          pos = 0;
          wrapped = 1;
        } else {
          stopped = 1;
          break;
        }
      }
    }
    if (stopped) break;
  }
  if (stopped) {
    b->playing = 0;
    pos = 0;
    frac = 0;
    wrapped = 1;
  }
  b->pos = pos;
  b->frac = frac;
  for (i = 0; i < b->nnote && *nev < NOTEMAX; i++) {
    uint32_t x = b->note_off[i];
    if (x == DSBPN_OFFSETSTOP ? stopped : crossed(start, stopped ? b->size : pos, stopped ? 0 : wrapped, x))
      ev[(*nev)++] = b->note_ev[i];
  }
}

static void dev_free(struct dsdev* d) {
  k_free(d);
}

static WINAPI DWORD ds_pump(void* p) {
  struct dsdev* d = (struct dsdev*)p;
  BOOL(WINAPI * setev)(HANDLE) = (BOOL(WINAPI*)(HANDLE))builtin_lookup("SetEvent");
  float acc[PERIOD * 2];
  int16_t out[PERIOD * 2];
  HANDLE evs[NOTEMAX];
  uint64_t idle = 0, next = 0, retry = 0, blocks = 0;
  ka_ready();
  wlog("dsound: misturador ligado", 0);
  while (!d->kill) {
    int i, nrun = 0, nev = 0;
    uint64_t now = k_ms();
    wglock(&d->lock);
    for (i = 0; i < d->n; i++)
      if (d->b[i]->playing) nrun++;
    wgunlock(&d->lock);

    if (!nrun) {
      if (d->opened && now - idle > 1500) {
        ka_close(1);
        d->opened = 0;
        wlogx("dsound: placa solta; blocos de 10 ms tocados ", blocks);
      }
      if (!d->opened) {
        int w = d->wake;
        k_futex_wait(&d->wake, w, 1000);
      } else {
        nap(10);
      }
      next = 0;
      continue;
    }
    idle = now;

    if (!d->opened && now >= retry) {
      int r = ka_pending ? ka_open(RATE, 2, 16) : -9;
      if (r == 0) {
        d->opened = 1;
        d->warned = 0;
        wlog("dsound: placa aberta (48 kHz, 16 bits, estereo)", 0);
      } else {
        retry = now + 1000;
        if (!d->warned) wlogx("dsound: k_audio_open recusou (-2 = outro programa com o som) ", (uint64_t)(int64_t)r);
        d->warned = 1;
      }
    }
    {
      /* ritmo: o relogio manda; com a fila do kernel curta adianta ate 50 ms */
      int q, lim = 0;
      if (d->opened) {
        q = ka_pending() / 4;
        if (q >= AHEAD) {
          nap(3);
          continue;
        }
        if (q < AHEAD / 2) lim = AHEAD * 1000 / RATE;
      }
      if (!next || next + 200 < now) next = now;
      if ((int64_t)(next - now) > lim) {
        int w = (int)((int64_t)(next - now) - lim);
        nap(w > 5 ? 5 : w);
        continue;
      }
      next += PERIOD * 1000 / RATE;
    }

    memset(acc, 0, sizeof(acc));
    wglock(&d->lock);
    for (i = 0; i < d->n; i++)
      if (d->b[i]->playing) buf_mix(d->b[i], acc, evs, &nev);
    wgunlock(&d->lock);
    for (i = 0; i < nev; i++)
      if (setev && evs[i]) setev(evs[i]);

    if (d->opened) {
      for (i = 0; i < PERIOD * 2; i++) {
        float v = acc[i];
        if (v > 1.0f) v = 1.0f;
        if (v < -1.0f) v = -1.0f;
        out[i] = (int16_t)(v * 32767.0f);
      }
      if (ka_write(out, (int)sizeof(out)) < 0) {
        wlog("dsound: k_audio_write falhou; placa solta", 0);
        ka_close(0);
        d->opened = 0;
        retry = k_ms() + 1000;
      } else {
        if (!d->first) wlog("dsound: primeiro bloco na placa", 0);
        d->first = 1;
        blocks++;
      }
    }
  }
  if (d->opened) ka_close(0);
  wlog("dsound: misturador desligado", 0);
  dev_free(d);
  return 0;
}

static void dev_wake(struct dsdev* d) {
  if (!d->thread) {
    HANDLE(WINAPI * ct)(void*, size_t, void*, void*, DWORD, DWORD*) =
        (HANDLE(WINAPI*)(void*, size_t, void*, void*, DWORD, DWORD*))builtin_lookup("CreateThread");
    DWORD tid = 0;
    d->thread = 1;
    if (!ct || !ct(0, 0, (void*)ds_pump, d, 0, &tid)) {
      d->thread = 0;
      wlog("dsound: CreateThread do misturador falhou", 0);
      return;
    }
  }
  __sync_fetch_and_add(&d->wake, 1);
  k_futex_wake(&d->wake, 1);
}

/* solta um "hold" do aparelho; no ultimo a thread (ou nos) libera */
static void dev_drop(struct dsdev* d) {
  if (__sync_sub_and_fetch(&d->holds, 1) > 0) return;
  if (d->thread) {
    d->kill = 1;
    __sync_fetch_and_add(&d->wake, 1);
    k_futex_wake(&d->wake, 1);
  } else {
    dev_free(d);
  }
}

/* ---------- IDirectSoundBuffer8 ---------- */

static struct dsbuf* buf_new(struct dsdev* d) {
  struct dsbuf* b = (struct dsbuf*)wzalloc(sizeof(*b));
  if (!b) return 0;
  b->vtbl = vt_buf;
  b->vtbl_notify = vt_notify;
  b->refs = 1;
  b->dev = d;
  __sync_fetch_and_add(&d->holds, 1);
  return b;
}

static void buf_free(struct dsbuf* b) {
  struct dsdev* d = b->dev;
  int i;
  wglock(&d->lock);
  for (i = 0; i < d->n; i++)
    if (d->b[i] == b) {
      d->b[i] = d->b[--d->n];
      break;
    }
  if (d->prim == b) d->prim = 0;
  wgunlock(&d->lock);
  if (b->raw && __sync_sub_and_fetch((volatile int*)b->raw, 1) == 0) wheap_free(b->raw);
  k_free(b);
  dev_drop(d);
}

static WINAPI long b_QueryInterface(struct dsbuf* b, const uint8_t* iid, void** out) {
  if (!out) return E_POINTER;
  if (geq(iid, IID_UNK) || geq(iid, IID_DSB) || geq(iid, IID_DSB8)) {
    *out = b;
  } else if (geq(iid, IID_DSNOTIFY) && !b->primary) {
    *out = &b->vtbl_notify;
  } else {
    if (wine_debug) wlogx("dsound: QI negado no buffer ", get32(iid));
    *out = 0;
    return E_NOINTERFACE;
  }
  __sync_fetch_and_add(&b->refs, 1);
  return S_OK;
}
static WINAPI unsigned long b_AddRef(struct dsbuf* b) { return (unsigned long)__sync_add_and_fetch(&b->refs, 1); }
static WINAPI unsigned long b_Release(struct dsbuf* b) {
  int r = __sync_sub_and_fetch(&b->refs, 1);
  if (r == 0) buf_free(b);
  return (unsigned long)(r < 0 ? 0 : r);
}
static WINAPI long b_GetCaps(struct dsbuf* b, DWORD* caps) {
  if (!caps || caps[0] < 20) return DSERR_INVALIDPARAM;
  caps[1] = b->flags | DSBCAPS_LOCSOFTWARE;
  caps[2] = b->primary ? RATE / 10 * 4 : b->size;
  caps[3] = 0;
  caps[4] = 0;
  return S_OK;
}
static WINAPI long b_GetCurrentPosition(struct dsbuf* b, DWORD* play, DWORD* write) {
  uint32_t p = 0, w = 0;
  if (!b->primary && b->size) {
    p = b->pos;
    /* o cursor de escrita fica um periodo (10 ms) adiante */
    w = (uint32_t)(((uint64_t)b->freq * (uint32_t)b->blk / 100 / (uint32_t)b->blk) * (uint32_t)b->blk);
    w = (p + w) % b->size;
  }
  if (play) *play = p;
  if (write) *write = w;
  return S_OK;
}
static WINAPI long b_GetFormat(struct dsbuf* b, uint8_t* f, DWORD size, DWORD* written) {
  const uint8_t* src = b->primary ? b->dev->pfmt : b->fmt;
  DWORD n = get16(src) == 0xFFFE ? 40 : 18;
  if (written) *written = n;
  if (!f) return written ? S_OK : DSERR_INVALIDPARAM;
  if (size < n) n = size;
  memcpy(f, src, n);
  return S_OK;
}
static WINAPI long b_GetVolume(struct dsbuf* b, int32_t* v) {
  if (!v) return DSERR_INVALIDPARAM;
  *v = b->vol;
  return S_OK;
}
static WINAPI long b_GetPan(struct dsbuf* b, int32_t* v) {
  if (!v) return DSERR_INVALIDPARAM;
  *v = b->pan;
  return S_OK;
}
static WINAPI long b_GetFrequency(struct dsbuf* b, DWORD* v) {
  if (!v) return DSERR_INVALIDPARAM;
  *v = b->primary ? get32(b->dev->pfmt + 4) : b->freq;
  return S_OK;
}
static WINAPI long b_GetStatus(struct dsbuf* b, DWORD* st) {
  if (!st) return DSERR_INVALIDPARAM;
  *st = b->primary ? DSBSTATUS_PLAYING | DSBSTATUS_LOOPING
                   : (b->playing ? DSBSTATUS_PLAYING : 0) | (b->playing && b->looping ? DSBSTATUS_LOOPING : 0);
  return S_OK;
}
static WINAPI long b_Initialize(struct dsbuf* b, void* ds, const void* desc) {
  (void)b;
  (void)ds;
  (void)desc;
  return (long)0x88780082; /* DSERR_ALREADYINITIALIZED */
}
static WINAPI long b_Lock(struct dsbuf* b, DWORD off, DWORD bytes, void** p1, DWORD* n1, void** p2, DWORD* n2,
                          DWORD flags) {
  if (!p1 || !n1 || b->primary || !b->size) return DSERR_INVALIDPARAM;
  if (flags & DSBLOCK_FROMWRITECURSOR) b_GetCurrentPosition(b, 0, &off);
  if (flags & DSBLOCK_ENTIREBUFFER) bytes = b->size;
  if (off >= b->size || bytes > b->size || !bytes) return DSERR_INVALIDPARAM;
  *p1 = b->data + off;
  if (off + bytes <= b->size) {
    *n1 = bytes;
    if (p2) *p2 = 0;
    if (n2) *n2 = 0;
  } else {
    *n1 = b->size - off;
    if (p2) *p2 = b->data;
    if (n2) *n2 = p2 ? bytes - *n1 : 0;
  }
  return S_OK;
}
static WINAPI long b_Play(struct dsbuf* b, DWORD reserved, DWORD prio, DWORD flags) {
  (void)reserved;
  (void)prio;
  if (b->primary) return S_OK;
  b->looping = (flags & DSBPLAY_LOOPING) != 0;
  b->playing = 1;
  dev_wake(b->dev);
  return S_OK;
}
static WINAPI long b_SetCurrentPosition(struct dsbuf* b, DWORD pos) {
  if (b->primary) return DSERR_INVALIDCALL;
  if (pos >= b->size) return DSERR_INVALIDPARAM;
  wglock(&b->dev->lock);
  b->pos = pos - pos % (uint32_t)b->blk;
  b->frac = 0;
  wgunlock(&b->dev->lock);
  return S_OK;
}
static WINAPI long b_SetFormat(struct dsbuf* b, const uint8_t* f) {
  struct dsbuf t;
  if (!b->primary) return DSERR_INVALIDCALL;
  if (!fmt_parse(&t, f)) return DSERR_BADFORMAT;
  memcpy(b->dev->pfmt, t.fmt, 40);
  return S_OK;
}
static WINAPI long b_SetVolume(struct dsbuf* b, int32_t v) {
  if (v > 0 || v < -10000) return DSERR_INVALIDPARAM;
  b->vol = (int)v;
  buf_gain(b);
  return S_OK;
}
static WINAPI long b_SetPan(struct dsbuf* b, int32_t v) {
  if (v > 10000 || v < -10000) return DSERR_INVALIDPARAM;
  b->pan = (int)v;
  buf_gain(b);
  return S_OK;
}
static WINAPI long b_SetFrequency(struct dsbuf* b, DWORD v) {
  if (b->primary) return DSERR_CONTROLUNAVAIL;
  if (v == 0) v = b->freq0;
  if (v < 100 || v > 200000) return DSERR_INVALIDPARAM;
  b->freq = v;
  return S_OK;
}
static WINAPI long b_Stop(struct dsbuf* b) {
  if (b->primary) return S_OK;
  b->playing = 0;
  return S_OK;
}
static WINAPI long b_Unlock(struct dsbuf* b, void* p1, DWORD n1, void* p2, DWORD n2) {
  (void)b;
  (void)p1;
  (void)n1;
  (void)p2;
  (void)n2;
  return S_OK;
}
static WINAPI long b_Restore(struct dsbuf* b) {
  (void)b;
  return S_OK;
}
static WINAPI long b_SetFX(struct dsbuf* b, DWORD n, void* desc, DWORD* res) {
  (void)b;
  (void)n;
  (void)desc;
  (void)res;
  return DSERR_CONTROLUNAVAIL;
}
static WINAPI long b_AcquireResources(struct dsbuf* b, DWORD flags, DWORD n, DWORD* res) {
  (void)b;
  (void)flags;
  (void)n;
  (void)res;
  return S_OK;
}
static WINAPI long b_GetObjectInPath(struct dsbuf* b, const void* g, DWORD i, const void* iid, void** out) {
  (void)b;
  (void)g;
  (void)i;
  (void)iid;
  if (out) *out = 0;
  return (long)0x88780096; /* DSERR_OBJECTNOTFOUND */
}

static void* const vt_buf_tab[] = {
    (void*)b_QueryInterface, (void*)b_AddRef,     (void*)b_Release,        (void*)b_GetCaps,
    (void*)b_GetCurrentPosition, (void*)b_GetFormat, (void*)b_GetVolume,   (void*)b_GetPan,
    (void*)b_GetFrequency,   (void*)b_GetStatus,  (void*)b_Initialize,     (void*)b_Lock,
    (void*)b_Play,           (void*)b_SetCurrentPosition, (void*)b_SetFormat, (void*)b_SetVolume,
    (void*)b_SetPan,         (void*)b_SetFrequency, (void*)b_Stop,         (void*)b_Unlock,
    (void*)b_Restore,        (void*)b_SetFX,      (void*)b_AcquireResources, (void*)b_GetObjectInPath};

/* ---------- IDirectSoundNotify ---------- */

static struct dsbuf* nbuf(void* self) { return (struct dsbuf*)((char*)self - offsetof(struct dsbuf, vtbl_notify)); }
static WINAPI long n_QueryInterface(void* self, const uint8_t* iid, void** out) {
  return b_QueryInterface(nbuf(self), iid, out);
}
static WINAPI unsigned long n_AddRef(void* self) { return b_AddRef(nbuf(self)); }
static WINAPI unsigned long n_Release(void* self) { return b_Release(nbuf(self)); }
struct dsnote { /* DSBPOSITIONNOTIFY */
  DWORD off;
  HANDLE ev;
};
static WINAPI long n_SetNotificationPositions(void* self, DWORD n, const struct dsnote* v) {
  struct dsbuf* b = nbuf(self);
  DWORD i;
  if (n && !v) return DSERR_INVALIDPARAM;
  if (n > NOTEMAX) {
    wlogx("dsound: notificacoes demais, so as primeiras ", NOTEMAX);
    n = NOTEMAX;
  }
  if (b->playing) return DSERR_INVALIDCALL;
  wglock(&b->dev->lock);
  for (i = 0; i < n; i++) {
    b->note_off[i] = v[i].off;
    b->note_ev[i] = v[i].ev;
  }
  b->nnote = (int)n;
  wgunlock(&b->dev->lock);
  return S_OK;
}
static void* const vt_notify_tab[] = {(void*)n_QueryInterface, (void*)n_AddRef, (void*)n_Release,
                                      (void*)n_SetNotificationPositions};

/* ---------- IDirectSound8 ---------- */

static WINAPI long d_QueryInterface(struct dsdev* d, const uint8_t* iid, void** out) {
  if (!out) return E_POINTER;
  if (!geq(iid, IID_UNK) && !geq(iid, IID_DS) && !geq(iid, IID_DS8)) {
    if (wine_debug) wlogx("dsound: QI negado no aparelho ", get32(iid));
    *out = 0;
    return E_NOINTERFACE;
  }
  *out = d;
  __sync_fetch_and_add(&d->refs, 1);
  return S_OK;
}
static WINAPI unsigned long d_AddRef(struct dsdev* d) { return (unsigned long)__sync_add_and_fetch(&d->refs, 1); }
static WINAPI unsigned long d_Release(struct dsdev* d) {
  int r = __sync_sub_and_fetch(&d->refs, 1);
  if (r == 0) dev_drop(d);
  return (unsigned long)(r < 0 ? 0 : r);
}
static WINAPI long d_CreateSoundBuffer(struct dsdev* d, const struct dsbdesc* desc, void** out, void* outer) {
  struct dsbuf* b;
  if (!out) return DSERR_INVALIDPARAM;
  *out = 0;
  if (outer) return CLASS_E_NOAGGREGATION;
  if (!desc || desc->size < 20) return DSERR_INVALIDPARAM;
  if (desc->flags & DSBCAPS_PRIMARYBUFFER) {
    wglock(&d->lock);
    b = d->prim;
    if (b) __sync_fetch_and_add(&b->refs, 1);
    wgunlock(&d->lock);
    if (!b) {
      b = buf_new(d);
      if (!b) return E_OUTOFMEMORY;
      b->primary = 1;
      b->flags = desc->flags;
      b->blk = 4;
      buf_gain(b);
      wglock(&d->lock);
      d->prim = b;
      wgunlock(&d->lock);
    }
    *out = b;
    return S_OK;
  }
  if (desc->flags & DSBCAPS_CTRL3D) wlog("dsound: buffer 3D tocado como 2D", 0);
  b = buf_new(d);
  if (!b) return E_OUTOFMEMORY;
  if (!fmt_parse(b, desc->fmt)) {
    if (desc->fmt) wlogx("dsound: formato recusado (tag, canais, bits) ",
                         ((uint64_t)get16(desc->fmt) << 32) | ((uint64_t)get16(desc->fmt + 2) << 16) |
                             get16(desc->fmt + 14));
    buf_free(b);
    return DSERR_BADFORMAT;
  }
  if (desc->bytes < 4 || desc->bytes > 0x0FFFFFFF) {
    buf_free(b);
    return DSERR_INVALIDPARAM;
  }
  b->size = desc->bytes - desc->bytes % (uint32_t)b->blk;
  b->flags = desc->flags;
  b->raw = (uint8_t*)wheap_alloc(16 + (size_t)b->size);
  if (!b->raw) {
    buf_free(b);
    return E_OUTOFMEMORY;
  }
  memset(b->raw, 0, 16 + (size_t)b->size);
  if (!b->bits || b->bits == 8) memset(b->raw + 16, b->bits == 8 ? 0x80 : 0, b->size);
  *(volatile int*)b->raw = 1;
  b->data = b->raw + 16;
  buf_gain(b);
  wglock(&d->lock);
  if (d->n >= DSMAX) {
    wgunlock(&d->lock);
    wlog("dsound: buffers demais", 0);
    buf_free(b);
    return E_OUTOFMEMORY;
  }
  d->b[d->n++] = b;
  wgunlock(&d->lock);
  *out = b;
  return S_OK;
}
static WINAPI long d_GetCaps(struct dsdev* d, DWORD* c) {
  (void)d;
  if (!c || c[0] < 96) return DSERR_INVALIDPARAM;
  memset(c + 1, 0, 92);
  c[1] = 0x1 | 0x2 | 0x4 | 0x8 | 0x10 | 0x100 | 0x200 | 0x400 | 0x800; /* mono/estereo, 8/16 bits, taxa continua */
  c[2] = 100;     /* dwMinSecondarySampleRate */
  c[3] = 200000;  /* dwMaxSecondarySampleRate */
  c[4] = 1;       /* dwPrimaryBuffers */
  return S_OK;
}
static WINAPI long d_DuplicateSoundBuffer(struct dsdev* d, struct dsbuf* src, void** out) {
  struct dsbuf* b;
  if (!out) return DSERR_INVALIDPARAM;
  *out = 0;
  if (!src || src->primary || !src->raw) return DSERR_INVALIDCALL;
  b = buf_new(d);
  if (!b) return E_OUTOFMEMORY;
  memcpy(b->fmt, src->fmt, sizeof(b->fmt));
  b->ch = src->ch;
  b->bits = src->bits;
  b->isfloat = src->isfloat;
  b->blk = src->blk;
  b->freq = src->freq;
  b->freq0 = src->freq0;
  b->size = src->size;
  b->flags = src->flags;
  b->vol = src->vol;
  b->pan = src->pan;
  buf_gain(b);
  __sync_fetch_and_add((volatile int*)src->raw, 1);
  b->raw = src->raw;
  b->data = src->data;
  wglock(&d->lock);
  if (d->n >= DSMAX) {
    wgunlock(&d->lock);
    buf_free(b);
    return E_OUTOFMEMORY;
  }
  d->b[d->n++] = b;
  wgunlock(&d->lock);
  *out = b;
  return S_OK;
}
static WINAPI long d_SetCooperativeLevel(struct dsdev* d, HANDLE hwnd, DWORD level) {
  (void)d;
  (void)hwnd;
  (void)level;
  return S_OK;
}
static WINAPI long d_Compact(struct dsdev* d) {
  (void)d;
  return S_OK;
}
static WINAPI long d_GetSpeakerConfig(struct dsdev* d, DWORD* cfg) {
  (void)d;
  if (!cfg) return DSERR_INVALIDPARAM;
  *cfg = DSSPEAKER_STEREO;
  return S_OK;
}
static WINAPI long d_SetSpeakerConfig(struct dsdev* d, DWORD cfg) {
  (void)d;
  (void)cfg;
  return S_OK;
}
static WINAPI long d_Initialize(struct dsdev* d, const void* guid) {
  (void)d;
  (void)guid;
  return S_OK;
}
static WINAPI long d_VerifyCertification(struct dsdev* d, DWORD* cert) {
  (void)d;
  if (!cert) return DSERR_INVALIDPARAM;
  *cert = 0; /* DS_CERTIFIED */
  return S_OK;
}
static void* const vt_dev_tab[] = {(void*)d_QueryInterface,      (void*)d_AddRef,
                                   (void*)d_Release,             (void*)d_CreateSoundBuffer,
                                   (void*)d_GetCaps,             (void*)d_DuplicateSoundBuffer,
                                   (void*)d_SetCooperativeLevel, (void*)d_Compact,
                                   (void*)d_GetSpeakerConfig,    (void*)d_SetSpeakerConfig,
                                   (void*)d_Initialize,          (void*)d_VerifyCertification};

static void** const vt_dev = (void**)vt_dev_tab;
static void** const vt_buf = (void**)vt_buf_tab;
static void** const vt_notify = (void**)vt_notify_tab;

static struct dsdev* dev_new(void) {
  struct dsdev* d = (struct dsdev*)wzalloc(sizeof(*d));
  if (!d) return 0;
  d->vtbl = vt_dev;
  d->refs = 1;
  d->holds = 1;
  fmt_default(d->pfmt);
  return d;
}

/* ---------- exportacoes ---------- */

static int is_capture(const uint8_t* g) { return g && (geq(g, DSDEV_DEFCAP) || geq(g, DSDEV_DEFVCAP)); }

WINAPI long wDirectSoundCreate(const uint8_t* guid, void** out, void* outer) {
  struct dsdev* d;
  if (!out) return DSERR_INVALIDPARAM;
  *out = 0;
  if (outer) return CLASS_E_NOAGGREGATION;
  if (is_capture(guid)) return DSERR_NODRIVER;
  d = dev_new();
  if (!d) return E_OUTOFMEMORY;
  wlog("dsound: DirectSoundCreate", 0);
  *out = d;
  return S_OK;
}

typedef BOOL(WINAPI* ds_enum_a)(const uint8_t*, const char*, const char*, void*);
typedef BOOL(WINAPI* ds_enum_w)(const uint8_t*, const wchar16*, const wchar16*, void*);

WINAPI long wDirectSoundEnumerateA(ds_enum_a cb, void* ctx) {
  if (!cb) return DSERR_INVALIDPARAM;
  if (!cb(0, "Primary Sound Driver", "", ctx)) return S_OK;
  cb(DSDEV_SODOS, "Alto-falantes (SODOS)", "sodos.drv", ctx);
  return S_OK;
}
WINAPI long wDirectSoundEnumerateW(ds_enum_w cb, void* ctx) {
  static const wchar16 prim[] = {'P', 'r', 'i', 'm', 'a', 'r', 'y', ' ', 'S', 'o', 'u', 'n', 'd', ' ',
                                 'D', 'r', 'i', 'v', 'e', 'r', 0};
  static const wchar16 name[] = {'A', 'l', 't', 'o', '-', 'f', 'a', 'l', 'a', 'n', 't', 'e', 's',
                                 ' ', '(', 'S', 'O', 'D', 'O', 'S', ')', 0};
  static const wchar16 mod[] = {'s', 'o', 'd', 'o', 's', '.', 'd', 'r', 'v', 0};
  static const wchar16 empty[] = {0};
  if (!cb) return DSERR_INVALIDPARAM;
  if (!cb(0, prim, empty, ctx)) return S_OK;
  cb(DSDEV_SODOS, name, mod, ctx);
  return S_OK;
}
/* captura: nenhum aparelho */
WINAPI long wDirectSoundCaptureEnumerate(void* cb, void* ctx) {
  (void)cb;
  (void)ctx;
  return S_OK;
}
WINAPI long wDirectSoundCaptureCreate(const void* guid, void** out, void* outer) {
  (void)guid;
  (void)outer;
  if (out) *out = 0;
  return DSERR_NODRIVER;
}

/* CoCreateInstance(CLSID_DirectSound/8) (sys.c). 1 = era nosso. */
int wdsound_cocreate(const void* clsid, const void* iid, void** out, int* res) {
  struct dsdev* d;
  if (!geq(clsid, CLSID_DS) && !geq(clsid, CLSID_DS8)) return 0;
  *out = 0;
  if (iid && !geq(iid, IID_UNK) && !geq(iid, IID_DS) && !geq(iid, IID_DS8)) {
    *res = E_NOINTERFACE;
    return 1;
  }
  d = dev_new();
  if (!d) {
    *res = E_OUTOFMEMORY;
    return 1;
  }
  *out = d;
  *res = S_OK;
  return 1;
}
