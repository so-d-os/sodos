/*
 * mic.c - Lado dos programas do microfone (ver mic.h e docs/MIC.md).
 *
 * SET MIC=n escolhe o microfone (n-esimo de MIC /L); SET MIC=0 desliga e
 * para quem estiver gravando. O aparelho so e ligado no k_mic_open, e solto
 * no k_mic_close, no fim do programa ou depois de 5 s sem k_mic_read.
 *
 * O anel do xHCI tem 16 bits com sinal, 1 ou 2 canais, na taxa do aparelho.
 * O k_mic_read converte para o que o programa pediu: taxa por interpolacao
 * linear (16.16), mono <-> estereo, 8 bits sem sinal ou 16 com sinal.
 */
#include <stdint.h>
#include "mic.h"
#include "env.h"
#include "kthread.h"
#include "mm.h"
#include "net.h"
#include "serial.h"

/* Guardas nas pontas (TROCA). */
static struct {
  uint32_t g0;
  int sel;                     /* SET MIC=n; 0 = desligado */
  int opened;
  uint32_t owner;
  int rate, ch, bits;
  uint64_t rpos;               /* quadro do aparelho a ler */
  uint32_t frac, step;         /* 16.16 */
  uint32_t overruns;
  volatile int lk;
  uint32_t g1;
} mc = { 0x4D435030u, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x4D435031u };

static void lk(void) {
  while (__atomic_exchange_n(&mc.lk, 1, __ATOMIC_ACQUIRE)) __builtin_ia32_pause();
}
static void unlk(void) { __atomic_store_n(&mc.lk, 0, __ATOMIC_RELEASE); }

static int env_num(const char* v) {
  int n = 0;
  if (!v) return 0;
  if ((v[0] | 32) == 's' || (v[0] | 32) == 'o') return 1;   /* SIM, ON */
  while (*v >= '0' && *v <= '9' && n < 100) n = n * 10 + (*v++ - '0');
  return n;
}

void mic_env_changed(void) {
  int n = env_num(env_get("MIC"));
  if (n == mc.sel) return;
  mc.sel = n;
  serial_puts("[mic] SET MIC=");
  serial_hex32((uint32_t)n);
  serial_puts("\n");
  if (mc.opened) {               /* desligado ou outro aparelho: para */
    mc.opened = 0;
    mc.owner = 0;
    xhci_mic_stop();
  }
}

static int sel_now(void) {
  /* SET MIC no AUTOEXEC pode vir antes do env.c chamar mic_env_changed */
  int n = env_num(env_get("MIC"));
  mc.sel = n;
  return n;
}

void mic_pid_gone(uint32_t pid) {
  if (!mc.opened || mc.owner != pid) return;
  mc.opened = 0;
  mc.owner = 0;
  xhci_mic_stop();
}

int k_mic_state(void) {
  int n = sel_now();
  if (!n) return 0;
  return xhci_mic_count() > 0 ? n : -n;
}

/* Dono do microfone: numa thread de programa, o pid dela; no mundo, o do
 * programa que o mundo roda (um_owner, como o exp_owner do kexports.c). O
 * kt_cur_pid() no mundo e 0: o RECVID abria pelo mundo (dono 0) e a thread
 * de captura dele (pid do RECVID) nunca podia ler (02/12/26: AVIs com a
 * trilha de som vazia). */
static uint32_t mic_pid(void) { return kt_in_thread() ? kt_cur_pid() : um_owner(); }

int k_mic_open(int rate, int channels, int bits) {
  struct mic_src* s = xhci_mic_src();
  uint32_t pid = mic_pid();
  int r, n;
  char err[64];
  if (rate < 8000 || rate > 192000 || channels < 1 || channels > 2 || (bits != 8 && bits != 16)) return -1;
  n = sel_now();
  if (!n) return -4;
  lk();
  if (mc.opened && mc.owner != pid && s->run) {
    unlk();
    return -2;
  }
  mc.opened = 0;
  unlk();
  r = xhci_mic_start(n, err, (int)sizeof(err));
  if (r != 0) return r == -6 ? -3 : r;
  lk();
  mc.opened = 1;
  mc.owner = pid;
  mc.rate = rate;
  mc.ch = channels;
  mc.bits = bits;
  mc.rpos = s->wpos;
  mc.frac = 0;
  mc.step = (uint32_t)(((uint64_t)s->rate << 16) / (uint32_t)rate);
  if (!mc.step) mc.step = 1;
  unlk();
  s->last_read = net_ms_fast();
  serial_puts("[mic] aberto pelo pid ");
  serial_hex32(pid);
  serial_puts(" taxa ");
  serial_hex32((uint32_t)rate);
  serial_puts(" (aparelho ");
  serial_hex32(s->rate);
  serial_puts(")\n");
  return 0;
}

static int fbytes(void) { return mc.ch * (mc.bits / 8); }

/* Quadros do aparelho ainda nao lidos (corrige se o leitor ficou para tras). */
static uint64_t have_dev(struct mic_src* s) {
  uint64_t w = s->wpos;
  if (mc.rpos > w) mc.rpos = w;
  if (w - mc.rpos > (uint64_t)s->cap - 64u) {
    mc.rpos = w - s->cap / 4u;   /* o programa nao leu a tempo: pula para perto do fim */
    mc.frac = 0;
    mc.overruns++;
  }
  return w - mc.rpos;
}

int k_mic_avail(void) {
  struct mic_src* s = xhci_mic_src();
  uint64_t h, f;
  if (!mc.opened || !s->run) return 0;
  lk();
  h = have_dev(s);
  unlk();
  if (h < 2) return 0;
  f = ((h - 1) << 16) / mc.step;
  return (int)(f * (uint64_t)fbytes());
}

/* Converte o que houver para buf. Bytes escritos. */
static int convert(struct mic_src* s, uint8_t* o, int maxf) {
  int n = 0, sch = s->ch;
  uint64_t h = have_dev(s);
  while (n < maxf) {
    const int16_t *a, *b;
    int l, r, f = (int)mc.frac;
    uint64_t need = mc.frac ? 2u : 1u;
    if (h < need) break;
    a = s->ring + (uint32_t)(mc.rpos % s->cap) * (uint32_t)sch;
    b = s->ring + (uint32_t)((mc.rpos + 1u) % s->cap) * (uint32_t)sch;
    if (!f) {
      l = a[0];
      r = sch > 1 ? a[1] : l;
    } else {
      l = a[0] + (((b[0] - a[0]) * f) >> 16);
      r = sch > 1 ? a[1] + (((b[1] - a[1]) * f) >> 16) : l;
    }
    if (mc.ch == 1 && sch > 1) l = (l + r) / 2;
    if (mc.bits == 16) {
      int16_t* p = (int16_t*)(void*)(o + n * fbytes());
      p[0] = (int16_t)l;
      if (mc.ch == 2) p[1] = (int16_t)r;
    } else {
      uint8_t* p = o + n * fbytes();
      p[0] = (uint8_t)((l >> 8) + 128);
      if (mc.ch == 2) p[1] = (uint8_t)((r >> 8) + 128);
    }
    n++;
    mc.frac += mc.step;
    mc.rpos += mc.frac >> 16;
    h -= mc.frac >> 16;
    mc.frac &= 0xFFFFu;
  }
  return n * fbytes();
}

int mic_read(void* buf, int bytes, int timeout_ms) {
  struct mic_src* s = xhci_mic_src();
  uint32_t t0 = net_ms_fast();
  int got;
  if (!buf || bytes < 0) return -1;
  for (;;) {
    int cur = s->seq;
    uint32_t el;
    if (!mc.opened || mc.owner != mic_pid()) return -1;
    if (!s->run) return -2;
    s->last_read = net_ms_fast();
    lk();
    got = convert(s, (uint8_t*)buf, bytes / fbytes());
    unlk();
    if (got > 0 || bytes < fbytes()) return got;
    el = net_ms_fast() - t0;
    if (timeout_ms <= 0 || el >= (uint32_t)timeout_ms) return 0;
    (void)kt_futex_wait(&s->seq, cur, (int)((uint32_t)timeout_ms - el));
  }
}

int k_mic_close(void) {
  if (!mc.opened) return 0;
  if (mc.owner != mic_pid()) return -2;
  mc.opened = 0;
  mc.owner = 0;
  xhci_mic_stop();
  return 0;
}

int k_mic_volume(int pct) {
  if (!sel_now()) return -1;
  return xhci_mic_volume(pct);
}

static int put(char* out, int pos, int max, const char* t) {
  while (*t && pos < max - 1) out[pos++] = *t++;
  out[pos] = 0;
  return pos;
}
static int put_n(char* out, int pos, int max, uint32_t v) {
  char t[12];
  int i = 0;
  do t[i++] = (char)('0' + v % 10u); while ((v /= 10u) && i < 11);
  while (i && pos < max - 1) out[pos++] = t[--i];
  out[pos] = 0;
  return pos;
}

int k_mic_info(char* out, int max, int list) {
  int pos = 0, n = sel_now(), v;
  if (!out || max < 2) return 0;
  out[0] = 0;
  if (list) return xhci_mic_list(out, max, n);
  if (!n) {
    pos = put(out, pos, max, "MIC=0: microfone desligado. Liga: SET MIC=1 (o 1o de MIC /L)\n");
  } else {
    pos = put(out, pos, max, "MIC=");
    pos = put_n(out, pos, max, (uint32_t)n);
    pos = put(out, pos, max, ": microfone ");
    pos = put_n(out, pos, max, (uint32_t)n);
    pos = put(out, pos, max, " de MIC /L (");
    pos = put_n(out, pos, max, (uint32_t)xhci_mic_count());
    pos = put(out, pos, max, " aparelho(s) de audio USB)\n");
  }
  pos += xhci_mic_state(out + pos, max - pos);
  if (mc.opened) {
    pos = put(out, pos, max, "  programa: pid ");
    pos = put_n(out, pos, max, mc.owner);
    pos = put(out, pos, max, ", ");
    pos = put_n(out, pos, max, (uint32_t)mc.rate);
    pos = put(out, pos, max, " Hz, ");
    pos = put_n(out, pos, max, (uint32_t)mc.ch);
    pos = put(out, pos, max, " canal(is), ");
    pos = put_n(out, pos, max, (uint32_t)mc.bits);
    pos = put(out, pos, max, " bits; atrasos ");
    pos = put_n(out, pos, max, mc.overruns);
    pos = put(out, pos, max, "\n");
  }
  v = n ? xhci_mic_volume(-1) : -1;
  if (v >= 0 && xhci_mic_src()->run) {
    pos = put(out, pos, max, "  volume ");
    pos = put_n(out, pos, max, (uint32_t)v);
    pos = put(out, pos, max, "%\n");
  }
  return pos;
}
