/*
 * rec.c - Lado do kernel da gravacao de tela (ver rec.h).
 *
 * Desligado (padrao): rec_win_fn = 0 e nenhum DLL carregado; o WIN so testa
 * o ponteiro. k_rec(REC_LIGA) de um programa carrega o REC.DLL e aponta
 * rec_win_fn para rc_fase; k_rec(REC_DESLIGA), ou o programa sumir por mais
 * de REC_VIVO_MS, volta tudo a 0 e descarrega o DLL.
 */
#include <stdint.h>
#include "rec.h"
#include "drives.h"
#include "env.h"
#include "irq.h"
#include "module.h"
#include "serial.h"
#include "shell.h"
#include "visual.h"

int (*rec_win_fn)(void);

static int rc_handle;                   /* mod_dll_* (0 = nao carregado) */
static const struct rec_ops* rc_ops;
static int rc_busy;                     /* chamadas dentro do DLL agora */
static uint32_t rc_vivo;                /* ultima chamada do programa (ms) */

/* ---------- host ---------- */

static uint32_t h_ms(void) { return (uint32_t)irq_ticks(); }   /* ms (o PLAY e o WIN contam assim) */

static void h_telas(int* w, int* h, int* x2) {
  int ww = 0, hh = 0;
  win_screen_size(&ww, &hh);
  if (w) *w = ww;
  if (h) *h = hh;
  if (x2) *x2 = win_tela2_x();
}

static void h_log(const char* s) {
  serial_puts("[rec] ");
  serial_puts(s);
  serial_puts("\n");
}

static const struct rec_host host = {
  REC_ABI, h_ms, h_telas, vt_text_cells, vt_text_font, h_log,
};

/* ---------- carga ---------- */

static void descarrega(void) {
  rec_win_fn = 0;
  if (rc_busy) return;   /* rc_fase/rec_api ainda dentro: o proximo descarrega */
  if (rc_handle) {
    mod_dll_free(rc_handle);
    serial_puts("[rec] descarregado\n");
  }
  rc_handle = 0;
  rc_ops = 0;
}

static int tenta(const char* path) {
  int h;
  rec_entry_fn fn;
  const struct rec_ops* ops;
  if (file_size(path) <= 0) return 0;
  h = mod_dll_load_sys(path);
  if (!h) {
    serial_puts("[rec] ");
    serial_puts(path);
    serial_puts(": ");
    serial_puts(mod_last_error());
    serial_puts("\n");
    return 0;
  }
  fn = (rec_entry_fn)mod_dll_sym(h, REC_SYM);
  ops = fn ? fn() : 0;
  if (!ops || ops->abi != REC_ABI || !ops->fase || !ops->op) {
    serial_puts("[rec] ");
    serial_puts(path);
    serial_puts(": nao e o REC.DLL\n");
    mod_dll_free(h);
    return 0;
  }
  rc_handle = h;
  rc_ops = ops;
  serial_puts("[rec] ");
  serial_puts(path);
  serial_puts(" carregado\n");
  return 1;
}

/* PATHSODOS\DRV, depois as copias do disco e do SODOS.PAK. */
static int carrega(void) {
  char p[REC_PATH_MAX];
  if (rc_ops) return 1;
  env_sodos_path("DRV\\REC.DLL", p, (int)sizeof(p));
  if (tenta(p)) return 1;
  if (drives_is_mounted('D') && tenta("D:\\SODOS\\DRV\\REC.DLL")) return 1;
  if (drives_is_mounted('Z') && tenta("Z:\\SODOS\\DRV\\REC.DLL")) return 1;
  return 0;
}

/* ---------- WIN ---------- */

/* Chamado pelo laco do WIN so enquanto ligado. 1 = ponto aceso, 2 = apagado. */
static int rc_fase(void) {
  int f;
  if (!rc_ops) return 0;
  if (h_ms() - rc_vivo > REC_VIVO_MS) {   /* o programa sumiu sem desligar */
    serial_puts("[rec] o programa parou de avisar: indicador desligado\n");
    descarrega();
    return 0;
  }
  rc_busy++;
  f = rc_ops->fase(&host);
  rc_busy--;
  return f ? 1 : 2;
}

/* ---------- programas (k_rec) ---------- */

int rec_api(int op, int a, void* buf, int max) {
  int r;
  if (op == REC_ESTADO) return rc_ops != 0;
  if (op == REC_DESLIGA) {
    descarrega();
    return 0;
  }
  if (op == REC_LIGA) {
    if (!carrega()) return -1;
    rc_vivo = h_ms();
    rec_win_fn = rc_fase;
    return 0;
  }
  if (!rc_ops) return -1;
  rc_vivo = h_ms();
  if (op == REC_VIVO) return 0;
  rc_busy++;
  r = rc_ops->op(&host, op, a, buf, max);
  rc_busy--;
  if (!rec_win_fn && !rc_busy) descarrega();   /* desligou durante a chamada */
  return r;
}
