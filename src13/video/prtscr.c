/* prtscr.c - Tecla PrintScreen (WIN e telas de texto): a tela vira PNG em
 * Z:\SAVE\SCREENSHOT\printscreen-AAAAMMDD-HHMMSS.png (Z: e o ramdisk).
 *
 * O nome tem 31 caracteres: cabe inteiro no k_dirent dos programas (o
 * DISKSYNC.EXE copia com o mesmo nome para o pendrive). A hora e a do RTC,
 * a mesma do relogio da barra de tarefas. Dois prints no mesmo segundo
 * andam o segundo para frente ate achar um nome livre.
 *
 * Depois do Z: (que some no boot) vai uma copia para D:\TEMP, para nao ter
 * que copiar a mao. SET PRTSCRCOPY=pasta troca o destino; SET PRTSCRCOPY=0
 * desliga.
 *
 * A tecla PrtSc so copia a tela no laco do WIN; o PNG e a gravacao vao para
 * uma thread do kernel fora da CPU0 (shot_async, no fim do arquivo).
 *
 * Nas telas de texto (Ctrl+F1..F12) o PNG e desenhado das celulas 80x25
 * (vga_text) com a fonte atual e a paleta VGA: 640x400, 8x16 por letra.
 */
#include <stdint.h>
#include "prtscr.h"
#include "png.h"
#include "mm.h"
#include "drives.h"
#include "serial.h"
#include "kexports.h"
#include "env.h"
#include "fbcon.h"
#include "visual.h"
#include "clip.h"
#include "kthread.h"

int win_screen_bgr(int y, uint8_t* dst, int max);

#define SHOT_DIR "Z:\\SAVE\\SCREENSHOT"
#define SHOT_LEVEL 4   /* deflate: rapido o bastante para nao travar o WIN */

static char* put2(char* p, int v) {
  *p++ = (char)('0' + (v / 10) % 10);
  *p++ = (char)('0' + v % 10);
  return p;
}

/* Z:\SAVE\SCREENSHOT\printscreen-AAAAMMDD-HHMMSS.png */
static void shot_name(char* out, int date, int t) {
  const char* d = SHOT_DIR "\\printscreen-";
  char* p = out;
  while (*d) *p++ = *d++;
  p = put2(p, date / 1000000);
  p = put2(p, (date / 10000) % 100);
  p = put2(p, (date / 100) % 100);
  p = put2(p, date % 100);
  *p++ = '-';
  p = put2(p, t / 10000);
  p = put2(p, (t / 100) % 100);
  p = put2(p, t % 100);
  d = ".png";
  while (*d) *p++ = *d++;
  *p = 0;
}

/* Proximo segundo (sem mudar o dia: depois de 23:59:59 fica la). */
static int next_sec(int t) {
  int h = t / 10000, m = (t / 100) % 100, s = t % 100;
  if (++s > 59) {
    s = 0;
    if (++m > 59) {
      m = 0;
      if (h < 23) h++;
      else return 235959;
    }
  }
  return h * 10000 + m * 100 + s;
}

static char shot_last_copy[160];

const char* prtscr_last_copy(void) { return shot_last_copy; }

/* copia em D:\TEMP (ou SET PRTSCRCOPY=pasta; =0 desliga), mesmo nome */
static void shot_copy(const char* zpath, const uint8_t* png, int len) {
  const char* dir = env_get("PRTSCRCOPY");
  const char* name = zpath;
  const char* p;
  char dst[160];
  int n = 0, rc;
  if (!dir || !*dir) dir = "D:\\TEMP";
  if (dir[0] == '0' && !dir[1]) return;
  if (!drives_is_mounted(dir[0] & ~32)) return;
  for (p = zpath; *p; p++)
    if (*p == '\\') name = p + 1;
  drives_mkdir(dir);
  for (p = dir; *p && n < 120; p++) dst[n++] = *p;
  if (n && dst[n - 1] != '\\') dst[n++] = '\\';
  for (p = name; *p && n < 158; p++) dst[n++] = *p;
  dst[n] = 0;
  rc = file_save(dst, (const char*)png, len);
  if (rc == 0) {
    for (n = 0; dst[n] && n < (int)sizeof(shot_last_copy) - 1; n++) shot_last_copy[n] = dst[n];
    shot_last_copy[n] = 0;
  }
  serial_puts("[prtscr] copia ");
  serial_puts(dst);
  serial_puts(rc == 0 ? " ok\n" : " ERRO ao gravar\n");
}

/* Nome livre em Z:\SAVE\SCREENSHOT. 0 = ok; -2 sem Z:. */
static int shot_path(char* path) {
  int date, t, tries;
  if (!drives_is_mounted('Z')) {
    serial_puts("[prtscr] sem Z:\n");
    return -2;
  }
  date = rtc_date();
  t = rtc_time();
  if (date <= 0) date = 19800101;
  if (t < 0) t = 0;
  drives_mkdir("Z:\\SAVE");
  drives_mkdir(SHOT_DIR);
  shot_name(path, date, t);
  for (tries = 0; tries < 60 && file_size(path) >= 0; tries++) {
    t = next_sec(t);
    shot_name(path, date, t);
  }
  return 0;
}

/* rgb (w*h*3) -> PNG em path e copia em D:\TEMP. Libera rgb. */
static int shot_store(const char* path, uint8_t* rgb, int w, int h, char* out_path, int max) {
  int len = 0, rc, x;
  uint8_t* png = png_encode_rgb(rgb, w, h, w * 3, SHOT_LEVEL, &len);
  ufree(rgb);
  if (!png) {
    serial_puts("[prtscr] PNG falhou\n");
    return -3;
  }
  rc = file_save(path, (const char*)png, len);
  serial_puts("[prtscr] ");
  serial_puts(path);
  serial_puts(rc == 0 ? " ok\n" : " ERRO ao gravar\n");
  if (rc != 0) {
    ufree(png);
    return -4;
  }
  shot_copy(path, png, len);
  ufree(png);
  if (out_path && max > 0) {
    for (x = 0; path[x] && x < max - 1; x++) out_path[x] = path[x];
    out_path[x] = 0;
  }
  return len;
}

static int shot_async(uint8_t* rgb, int w, int h);

/* out_path 0 (a tecla PrtSc no laco do WIN): so a copia da tela fica aqui; o
 * PNG e a gravacao vao para uma thread fora da CPU0 (shot_async) e o mouse
 * nao para. Devolve 1 nesse caso. Com out_path (comando PRTSC), tudo aqui,
 * e devolve o tamanho do PNG. */
int prtscr_save(char* out_path, int max) {
  shot_last_copy[0] = 0;
  int w = 0, h = 0, y, x, n, rc;
  uint8_t* row;
  uint8_t* rgb;
  char path[80];
  /* a tela que se ve: o comando PRTSC pode vir de uma tela do DOS ao fundo */
  if (!win_shown_size(&w, &h) || w < 1 || h < 1) return -1;
  if (out_path) {
    rc = shot_path(path);
    if (rc < 0) return rc;
  } else if (!drives_is_mounted('Z')) {
    serial_puts("[prtscr] sem Z:\n");
    return -2;
  }

  row = (uint8_t*)kmalloc((uint32_t)(w * 3));
  rgb = (uint8_t*)umalloc_owned((uint32_t)w * (uint32_t)h * 3u, 0);
  if (!row || !rgb) {
    if (row) kfree(row);
    if (rgb) ufree(rgb);
    serial_puts("[prtscr] sem memoria\n");
    return -3;
  }
  win_shot_vram(1);
  for (y = 0; y < h; y++) {
    uint8_t* d = rgb + (uint32_t)y * (uint32_t)w * 3u;
    n = win_screen_bgr(y, row, w);
    if (n < 0) n = 0;
    for (x = 0; x < n; x++) {
      d[x * 3 + 0] = row[x * 3 + 2];
      d[x * 3 + 1] = row[x * 3 + 1];
      d[x * 3 + 2] = row[x * 3 + 0];
    }
    for (x = n * 3; x < w * 3; x++) d[x] = 0;
  }
  win_shot_vram(0);
  kfree(row);
  if (!out_path) {
    if (shot_async(rgb, w, h) == 0) return 1;
    rc = shot_path(path);   /* sem a thread: aqui mesmo, como antes */
    if (rc < 0) {
      ufree(rgb);
      return rc;
    }
  }
  return shot_store(path, rgb, w, h, out_path, max);
}

int prtscr_box_save(int num, char* out_path, int max) {
  char path[80];
  uint8_t* rgb = 0;
  int w = 0, h = 0, rc;
  shot_last_copy[0] = 0;
  rc = shot_path(path);
  if (rc < 0) return rc;
  rc = win_box_rgb(num, &rgb, &w, &h);
  if (rc < 0) return rc;
  return shot_store(path, rgb, w, h, out_path, max);
}

/* Paleta VGA padrao do modo texto (a mesma do fbcon). */
static const uint8_t txt_rgb[16][3] = {
  {0x00, 0x00, 0x00}, {0x00, 0x00, 0xAA}, {0x00, 0xAA, 0x00}, {0x00, 0xAA, 0xAA},
  {0xAA, 0x00, 0x00}, {0xAA, 0x00, 0xAA}, {0xAA, 0x55, 0x00}, {0xAA, 0xAA, 0xAA},
  {0x55, 0x55, 0x55}, {0x55, 0x55, 0xFF}, {0x55, 0xFF, 0x55}, {0x55, 0xFF, 0xFF},
  {0xFF, 0x55, 0x55}, {0xFF, 0x55, 0xFF}, {0xFF, 0xFF, 0x55}, {0xFF, 0xFF, 0xFF}
};

#define TXT_COLS 80
#define TXT_ROWS 25

int prtscr_text_save(char* out_path, int max) {
  const int w = TXT_COLS * 8, h = TXT_ROWS * 16;
  uint16_t cells[TXT_COLS * TXT_ROWS];
  uint8_t* rgb;
  char path[80];
  int i, rc, r, px;
  shot_last_copy[0] = 0;
  /* copia antes: o PNG demora e a tela pode mudar no meio */
  for (i = 0; i < TXT_COLS * TXT_ROWS; i++) cells[i] = vga_text[i];
  rc = shot_path(path);
  if (rc < 0) return rc;
  rgb = (uint8_t*)umalloc_owned((uint32_t)w * (uint32_t)h * 3u, 0);
  if (!rgb) {
    serial_puts("[prtscr] sem memoria\n");
    return -3;
  }
  for (i = 0; i < TXT_COLS * TXT_ROWS; i++) {
    uint16_t c = cells[i];
    const uint8_t* g = vga_font_glyph((int)(c & 0xFFu));
    const uint8_t* fg = txt_rgb[(c >> 8) & 0x0Fu];
    const uint8_t* bg = txt_rgb[(c >> 12) & 0x0Fu];
    int x0 = (i % TXT_COLS) * 8, y0 = (i / TXT_COLS) * 16;
    for (r = 0; r < 16; r++) {
      uint8_t* d = rgb + ((uint32_t)(y0 + r) * (uint32_t)w + (uint32_t)x0) * 3u;
      for (px = 0; px < 8; px++) {
        const uint8_t* k = (g[r] & (0x80u >> px)) ? fg : bg;
        d[px * 3 + 0] = k[0];
        d[px * 3 + 1] = k[1];
        d[px * 3 + 2] = k[2];
      }
    }
  }
  return shot_store(path, rgb, w, h, out_path, max);
}

/* Ctrl+Shift+S (RECORTE.EXE): o pedaco marcado, RGBA w x h, vira
 * D:\TEMP\printscreenpartial-AAAAMMDD-HHMMSS.png (SET PRTSCRCOPY=pasta troca
 * a pasta; =0 nao grava) e vai para a area de transferencia (PNG e DIB).
 * Devolve o tamanho do PNG e o caminho gravado em out_path ("" se nao
 * gravou); -1 parametros, -3 sem memoria, -4 nao coube na area de
 * transferencia. */
int prtscr_area(const void* rgba, int w, int h, char* out_path, int max) {
  return prtscr_area_as(rgba, w, h, "printscreenpartial-", out_path, max);
}

/* O mesmo com outro comeco de nome (Alt+PrtSc: "printscreenwindow-"). */
int prtscr_area_as(const void* rgba, int w, int h, const char* pre, char* out_path, int max) {
  const uint8_t* src = (const uint8_t*)rgba;
  const char* dir = env_get("PRTSCRCOPY");
  uint8_t* rgb;
  uint8_t* png;
  uint32_t i, n;
  int len = 0, date, t, k, tries, ok;
  char path[160];
  if (out_path && max > 0) out_path[0] = 0;
  if (!src || !pre || w < 1 || h < 1 || w > 16384 || h > 16384) return -1;
  n = (uint32_t)w * (uint32_t)h;
  rgb = (uint8_t*)umalloc_owned(n * 3u, 0);
  if (!rgb) {
    serial_puts("[prtscr] recorte: sem memoria\n");
    return -3;
  }
  for (i = 0; i < n; i++) {
    rgb[i * 3 + 0] = src[i * 4 + 0];
    rgb[i * 3 + 1] = src[i * 4 + 1];
    rgb[i * 3 + 2] = src[i * 4 + 2];
  }
  png = png_encode_rgb(rgb, w, h, w * 3, SHOT_LEVEL, &len);
  if (!png) {
    ufree(rgb);
    serial_puts("[prtscr] recorte: PNG falhou\n");
    return -3;
  }
  ok = clip_img_set(png, len, rgb, w, h);
  ufree(rgb);
  serial_puts(ok ? "[prtscr] recorte na area de transferencia\n"
                 : "[prtscr] recorte: sem memoria para a area de transferencia\n");
  if (!dir || !*dir) dir = "D:\\TEMP";
  if (!(dir[0] == '0' && !dir[1]) && drives_is_mounted(dir[0] & ~32)) {
    char* p;
    const char* q;
    int base;
    drives_mkdir(dir);
    k = 0;
    for (q = dir; *q && k < 100; q++) path[k++] = *q;
    if (k && path[k - 1] != '\\') path[k++] = '\\';
    for (q = pre; *q && k < 130; q++) path[k++] = *q;
    base = k;
    date = rtc_date();
    t = rtc_time();
    if (date <= 0) date = 19800101;
    if (t < 0) t = 0;
    for (tries = 0; tries < 60; tries++) {
      p = path + base;
      p = put2(p, date / 1000000);
      p = put2(p, (date / 10000) % 100);
      p = put2(p, (date / 100) % 100);
      p = put2(p, date % 100);
      *p++ = '-';
      p = put2(p, t / 10000);
      p = put2(p, (t / 100) % 100);
      p = put2(p, t % 100);
      for (q = ".png"; *q; q++) *p++ = *q;
      *p = 0;
      if (file_size(path) < 0) break;
      t = next_sec(t);
    }
    k = file_save(path, (const char*)png, len);
    serial_puts("[prtscr] ");
    serial_puts(path);
    serial_puts(k == 0 ? " ok\n" : " ERRO ao gravar\n");
    if (k == 0 && out_path && max > 0) {
      for (k = 0; path[k] && k < max - 1; k++) out_path[k] = path[k];
      out_path[k] = 0;
    }
  }
  ufree(png);
  return ok ? len : -4;
}

/* ---------- PrtSc fora do laco do WIN ----------
 * A tecla PrtSc parava o mouse ~0,4 s (14/12/2026, 3840x1080): o PNG
 * (~130 ms) e a gravacao no Z: e no /d/TEMP rodavam dentro do laco do WIN,
 * na CPU0. Agora o laco so copia a tela para a RAM e poe na fila; uma thread
 * do kernel (pid 0, fora da CPU0) comprime sem o BKL (png.c pega o BKL so
 * para alocar) e grava com ele. O disco ainda segura o BKL enquanto grava,
 * mas o PNG, a parte maior, sai do caminho do mouse.
 * As variaveis ficam no fim do arquivo por causa da TROCA (docs/TROCA.md). */
#define SHOT_FILA 3
/* Uma variavel so, com folga nas pontas: varias pequenas vizinhas deixavam
 * a TROCA sem saber se um endereco era o fim de uma ou o comeco da outra. */
static struct {
  int folga0;
  volatile int ini, fim, word;
  int tid;
  int w[SHOT_FILA], h[SHOT_FILA];
  uint8_t* rgb[SHOT_FILA];
  int folga1[2];
} shot_q;

static int shot_worker(void* arg) {
  (void)arg;
  for (;;) {
    uint8_t* rgb;
    uint8_t* png;
    int w, h, k, len = 0;
    char path[80];
    kt_bkl_enter_kernel();
    if (shot_q.ini == shot_q.fim) {
      shot_q.word = 0;
      kt_bkl_leave();
      kt_futex_wait(&shot_q.word, 0, 60000);
      continue;
    }
    k = shot_q.ini % SHOT_FILA;
    rgb = shot_q.rgb[k];
    w = shot_q.w[k];
    h = shot_q.h[k];
    shot_q.rgb[k] = 0;
    shot_q.ini++;
    kt_bkl_leave();

    png = png_encode_rgb(rgb, w, h, w * 3, SHOT_LEVEL, &len);   /* sem o BKL */

    kt_bkl_enter_kernel();
    ufree(rgb);
    if (!png) {
      serial_puts("[prtscr] PNG falhou\n");
    } else if (shot_path(path) == 0) {
      int rc = file_save(path, (const char*)png, len);
      serial_puts("[prtscr] ");
      serial_puts(path);
      serial_puts(rc == 0 ? " ok\n" : " ERRO ao gravar\n");
      if (rc == 0) {
        /* entre as duas gravacoes o WIN pega o BKL de volta */
        kt_bkl_leave();
        kt_bkl_enter_kernel();
        shot_copy(path, png, len);
      }
    }
    if (png) ufree(png);
    kt_bkl_leave();
  }
  return 0;
}

/* Mundo (com o BKL): poe a copia da tela na fila da thread. 0 = ela cuida
 * (e libera rgb); -1 = fila cheia ou sem thread, quem chamou grava. */
static int shot_async(uint8_t* rgb, int w, int h) {
  int k;
  if (shot_q.fim - shot_q.ini >= SHOT_FILA) return -1;
  if (!shot_q.tid || !kt_thread_alive(shot_q.tid)) {
    if (kt_online_count() < 2) return -1;
    shot_q.tid = kt_thread_create_kernel(shot_worker, 0, 65536, ~(kt_mask_t)1);
    if (shot_q.tid <= 0) {
      shot_q.tid = 0;
      serial_puts("[prtscr] thread do PNG nao criada: grava no laco do WIN\n");
      return -1;
    }
  }
  k = shot_q.fim % SHOT_FILA;
  shot_q.rgb[k] = rgb;
  shot_q.w[k] = w;
  shot_q.h[k] = h;
  shot_q.fim++;
  shot_q.word = 1;
  kt_futex_wake(&shot_q.word, 1);
  return 0;
}
