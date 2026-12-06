/* glut.c - GLUT do SODOS sobre a janela canvas do WIN (k_gui_*).
 *
 * O TinyGL desenha num ZBuffer do tamanho pedido em glutInitWindowSize
 * (padrao 640x480). glutSwapBuffers converte para RGBA, escala (vizinho
 * mais proximo, mantendo a proporcao) para o tamanho da janela e manda
 * com k_gui_pixels. A janela fica em modo cru (k_gui_raw(1)): scancodes
 * com apertar e soltar, e todo movimento do mouse com os botoes. */
#include <GL/glut.h>
#include <so.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "zbuffer.h"

#define EV_DOWN   1
#define EV_KEY    2
#define EV_CLOSE  3
#define EV_UP     4
#define EV_DRAG   5
#define EV_WHEEL  6
#define EV_SCAN   7
#define EV_MOVE   8
#define EV_RESIZE 9

static ZBuffer* zb;
static int rw = 640, rh = 480;         /* imagem do TinyGL */
static int ww, wh;                     /* janela */
static int ox, oy, sw, sh;             /* area da imagem dentro da janela */
static unsigned char* rgba;            /* ww*wh*4 */
static int* xmap;                      /* coluna da imagem para cada x da janela */
static int open_ok, running, redisplay, quit_req;
static int ignore_repeat, cursor_hidden;
static unsigned t_start;
static int mods, mbtn, mx, my, e0;
static unsigned char keydown[256];     /* tecla (scancode | e0<<7) apertada */
static char title_buf[128] = "OpenGL";
static int show_fps, fps_frames;       /* -fps na linha de comando */
static unsigned fps_t0;

static void (*cb_display)(void);
static void (*cb_reshape)(int, int);
static void (*cb_key)(unsigned char, int, int);
static void (*cb_keyup)(unsigned char, int, int);
static void (*cb_special)(int, int, int);
static void (*cb_specialup)(int, int, int);
static void (*cb_mouse)(int, int, int, int);
static void (*cb_motion)(int, int);
static void (*cb_passive)(int, int);
static void (*cb_idle)(void);
static void (*cb_close)(void);

#define MAX_TIMERS 32
static struct { unsigned at; void (*f)(int); int v; int used; } timers[MAX_TIMERS];

/* Opcoes do SODOS, tiradas do argv: -fps (FPS no titulo) e
 * -res LxA (tamanho da imagem desenhada, vale sobre glutInitWindowSize). */
static int force_w, force_h;

void glutInit(int* argc, char** argv) {
  int i, j;
  t_start = k_ms();
  if (!argc || !argv) return;
  for (i = 1, j = 1; i < *argc; i++) {
    if (strcmp(argv[i], "-fps") == 0) show_fps = 1;
    else if (strcmp(argv[i], "-res") == 0 && i + 1 < *argc &&
             sscanf(argv[i + 1], "%dx%d", &force_w, &force_h) == 2) i++;
    else argv[j++] = argv[i];
  }
  *argc = j;
  argv[j] = 0;
}
void glutInitDisplayMode(unsigned mode) { (void)mode; }
void glutInitWindowSize(int w, int h) {
  if (force_w > 0 && force_h > 0) { rw = force_w; rh = force_h; return; }
  if (w > 0 && h > 0) { rw = w; rh = h; }
}
void glutSodosRenderSize(int w, int h) { glutInitWindowSize(w, h); }
void glutInitWindowPosition(int x, int y) { (void)x; (void)y; }

/* posicao da imagem na janela e tabela de colunas */
static void layout(void) {
  int x;
  k_gui_size(&ww, &wh);
  if (ww < 1) ww = 1;
  if (wh < 1) wh = 1;
  /* maior escala que cabe, mantendo a proporcao */
  if ((long)ww * rh <= (long)wh * rw) { sw = ww; sh = (int)((long)rh * ww / rw); }
  else { sh = wh; sw = (int)((long)rw * wh / rh); }
  if (sw < 1) sw = 1;
  if (sh < 1) sh = 1;
  ox = (ww - sw) / 2;
  oy = (wh - sh) / 2;
  free(rgba);
  free(xmap);
  rgba = (unsigned char*)malloc((size_t)sw * sh * 4);
  xmap = (int*)malloc(sizeof(int) * sw);
  for (x = 0; x < sw; x++) xmap[x] = (int)((long)x * rw / sw);
  k_gui_fill(0, 0, ww, wh, 0);
}

int glutCreateWindow(const char* title) {
  int wp, hp, sw0 = 1920, sh0 = 1080;
  if (open_ok) return 1;
  if (title) snprintf(title_buf, sizeof title_buf, "%s", title);
  /* janela com espaco para a imagem em escala 1 (ate 90% da tela) */
  wp = (rw + 16) * 100 / sw0 + 1;
  hp = (rh + 48) * 100 / sh0 + 1;
  if (wp > 90) wp = 90;
  if (hp > 90) hp = 90;
  if (k_gui_open_pct(title_buf, wp, hp) != 0) {
    fprintf(stderr, "glut: nao abriu a janela (rode pelo WIN)\n");
    exit(1);
  }
  k_gui_raw(1);
  zb = ZB_open(rw, rh, ZB_MODE_RGBA, 0);
  if (!zb) {
    fprintf(stderr, "glut: sem memoria para o ZBuffer\n");
    exit(1);
  }
  glInit(zb);
  glViewport(0, 0, rw, rh);
  layout();
  open_ok = 1;
  redisplay = 1;
  if (!t_start) t_start = k_ms();
  return 1;
}

void glutDestroyWindow(int win) {
  (void)win;
  quit_req = 1;
}
void glutSetWindowTitle(const char* title) { k_gui_title(title); }
void glutFullScreen(void) {}
void glutReshapeWindow(int w, int h) { (void)w; (void)h; }

void glutDisplayFunc(void (*f)(void)) { cb_display = f; }
void glutReshapeFunc(void (*f)(int, int)) { cb_reshape = f; }
void glutKeyboardFunc(void (*f)(unsigned char, int, int)) { cb_key = f; }
void glutKeyboardUpFunc(void (*f)(unsigned char, int, int)) { cb_keyup = f; }
void glutSpecialFunc(void (*f)(int, int, int)) { cb_special = f; }
void glutSpecialUpFunc(void (*f)(int, int, int)) { cb_specialup = f; }
void glutMouseFunc(void (*f)(int, int, int, int)) { cb_mouse = f; }
void glutMotionFunc(void (*f)(int, int)) { cb_motion = f; }
void glutPassiveMotionFunc(void (*f)(int, int)) { cb_passive = f; }
void glutIdleFunc(void (*f)(void)) { cb_idle = f; }
void glutVisibilityFunc(void (*f)(int)) { (void)f; }
void glutEntryFunc(void (*f)(int)) { (void)f; }
void glutCloseFunc(void (*f)(void)) { cb_close = f; }

void glutTimerFunc(unsigned ms, void (*f)(int), int value) {
  int i;
  for (i = 0; i < MAX_TIMERS; i++)
    if (!timers[i].used) {
      timers[i].used = 1;
      timers[i].at = k_ms() + ms;
      timers[i].f = f;
      timers[i].v = value;
      return;
    }
}

void glutPostRedisplay(void) { redisplay = 1; }
void glutLeaveMainLoop(void) { quit_req = 1; }
void glutIgnoreKeyRepeat(int ignore) { ignore_repeat = ignore; }
void glutSetKeyRepeat(int mode) { ignore_repeat = (mode == GLUT_KEY_REPEAT_OFF); }
void glutSetCursor(int cursor) { cursor_hidden = (cursor == GLUT_CURSOR_NONE); }
void glutWarpPointer(int x, int y) { (void)x; (void)y; }
int glutGetModifiers(void) { return mods; }

int glutGet(int what) {
  switch (what) {
    case GLUT_ELAPSED_TIME: return (int)(k_ms() - t_start);
    case GLUT_WINDOW_WIDTH: return rw;
    case GLUT_WINDOW_HEIGHT: return rh;
    case GLUT_WINDOW_X: return 0;
    case GLUT_WINDOW_Y: return 0;
    case GLUT_SCREEN_WIDTH: return 1920;
    case GLUT_SCREEN_HEIGHT: return 1080;
  }
  return 0;
}

void glutSwapBuffers(void) {
  int y, x;
  const PIXEL* src;
  unsigned char* d;
  if (!open_ok) return;
  for (y = 0; y < sh; y++) {
    src = zb->pbuf + (long)((long)y * rh / sh) * rw;
    d = rgba + (long)y * sw * 4;
    for (x = 0; x < sw; x++) {
      PIXEL p = src[xmap[x]];
      d[0] = (unsigned char)(p >> 16);
      d[1] = (unsigned char)(p >> 8);
      d[2] = (unsigned char)p;
      d[3] = 255;
      d += 4;
    }
  }
  k_gui_pixels(ox, oy, sw, sh, rgba, sw * 4);
  k_gui_present();
  if (show_fps) {
    unsigned now = k_ms();
    fps_frames++;
    if (now - fps_t0 >= 1000) {
      char t[200];
      snprintf(t, sizeof t, "%s - %d FPS", title_buf, (int)(fps_frames * 1000u / (now - fps_t0)));
      k_gui_title(t);
      fps_t0 = now;
      fps_frames = 0;
    }
  }
}

/* ---------- teclado: scancode set 1 ---------- */

static const char sc_lo[0x3A] = {
  0, 27, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', 8, '\t',
  'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\r', 0, 'a', 's',
  'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`', 0, '\\', 'z', 'x', 'c', 'v',
  'b', 'n', 'm', ',', '.', '/', 0, '*', 0, ' '};
static const char sc_hi[0x3A] = {
  0, 27, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', 8, '\t',
  'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\r', 0, 'A', 'S',
  'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~', 0, '|', 'Z', 'X', 'C', 'V',
  'B', 'N', 'M', '<', '>', '?', 0, '*', 0, ' '};

/* tecla especial do GLUT, ou 0 */
static int special_of(int sc, int ext) {
  if (sc >= 0x3B && sc <= 0x44) return GLUT_KEY_F1 + (sc - 0x3B);
  if (sc == 0x57) return GLUT_KEY_F11;
  if (sc == 0x58) return GLUT_KEY_F12;
  if (sc == 0x2A) return GLUT_KEY_SHIFT_L;
  if (sc == 0x36) return GLUT_KEY_SHIFT_R;
  if (sc == 0x1D) return ext ? GLUT_KEY_CTRL_R : GLUT_KEY_CTRL_L;
  if (sc == 0x38) return ext ? GLUT_KEY_ALT_R : GLUT_KEY_ALT_L;
  /* setas e cia: com E0 ou do teclado numerico sem NumLock */
  switch (sc) {
    case 0x48: return GLUT_KEY_UP;
    case 0x50: return GLUT_KEY_DOWN;
    case 0x4B: return GLUT_KEY_LEFT;
    case 0x4D: return GLUT_KEY_RIGHT;
    case 0x49: return GLUT_KEY_PAGE_UP;
    case 0x51: return GLUT_KEY_PAGE_DOWN;
    case 0x47: return GLUT_KEY_HOME;
    case 0x4F: return GLUT_KEY_END;
    case 0x52: return GLUT_KEY_INSERT;
  }
  return 0;
}

static void on_scan(int b) {
  int up, sc, ext, id, rep, sp, ch = 0;
  if (b == 0xE0) { e0 = 1; return; }
  if (b == 0xE1) return;
  up = (b & 0x80) != 0;
  sc = b & 0x7F;
  ext = e0;
  e0 = 0;
  id = sc | (ext ? 0x80 : 0);
  if (ext && sc == 0x2A) return; /* shift falso do PrtSc */
  rep = !up && keydown[id];
  keydown[id] = (unsigned char)!up;
  if (sc == 0x2A || sc == 0x36) mods = keydown[0x2A] || keydown[0x36] ? (mods | GLUT_ACTIVE_SHIFT) : (mods & ~GLUT_ACTIVE_SHIFT);
  if (sc == 0x1D) mods = keydown[0x1D] || keydown[0x9D] ? (mods | GLUT_ACTIVE_CTRL) : (mods & ~GLUT_ACTIVE_CTRL);
  if (sc == 0x38) mods = keydown[0x38] || keydown[0xB8] ? (mods | GLUT_ACTIVE_ALT) : (mods & ~GLUT_ACTIVE_ALT);
  if (rep && ignore_repeat) return;
  if (ext && sc == 0x1C) ch = '\r';
  else if (ext && sc == 0x35) ch = '/';
  else if (ext && sc == 0x53) ch = 127;
  else if (!ext && sc == 0x53) ch = 127;
  else if (!ext && sc < 0x3A) {
    ch = (mods & GLUT_ACTIVE_SHIFT) ? sc_hi[sc] : sc_lo[sc];
    if ((mods & GLUT_ACTIVE_CTRL) && ch >= 'a' && ch <= 'z') ch = ch - 'a' + 1;
    if ((mods & GLUT_ACTIVE_CTRL) && ch >= 'A' && ch <= 'Z') ch = ch - 'A' + 1;
  }
  if (ch) {
    if (up) { if (cb_keyup) cb_keyup((unsigned char)ch, mx, my); }
    else if (cb_key) cb_key((unsigned char)ch, mx, my);
    return;
  }
  sp = special_of(sc, ext);
  if (sp) {
    if (up) { if (cb_specialup) cb_specialup(sp, mx, my); }
    else if (cb_special) cb_special(sp, mx, my);
  }
}

/* ---------- mouse ---------- */

static void to_img(int wx, int wy, int* x, int* y) {
  *x = (int)((long)(wx - ox) * rw / sw);
  *y = (int)((long)(wy - oy) * rh / sh);
}

static void on_buttons(int nb) {
  static const int map[3] = {GLUT_LEFT_BUTTON, GLUT_RIGHT_BUTTON, GLUT_MIDDLE_BUTTON};
  int i;
  for (i = 0; i < 3; i++) {
    int bit = 1 << i;
    if ((nb & bit) != (mbtn & bit) && cb_mouse) cb_mouse(map[i], (nb & bit) ? GLUT_DOWN : GLUT_UP, mx, my);
  }
  mbtn = nb;
}

static void on_event(int* ev) {
  int x, y;
  switch (ev[0]) {
    case EV_SCAN: on_scan(ev[3] & 0xFF); break;
    case EV_MOVE:
      to_img(ev[1], ev[2], &x, &y);
      if (x != mx || y != my) {
        mx = x; my = y;
        if (mbtn) { if (cb_motion) cb_motion(mx, my); }
        else if (cb_passive) cb_passive(mx, my);
      }
      on_buttons(ev[3] & 7);
      break;
    case EV_DOWN:
      to_img(ev[1], ev[2], &mx, &my);
      on_buttons(mbtn | (ev[3] == 2 ? 2 : 1));
      break;
    case EV_UP:
      to_img(ev[1], ev[2], &mx, &my);
      on_buttons(0);
      break;
    case EV_DRAG:
      to_img(ev[1], ev[2], &mx, &my);
      if (cb_motion) cb_motion(mx, my);
      break;
    case EV_KEY:
      /* sem modo cru (kernel antigo): so apertar */
      if (ev[3] >= 0x101 && ev[3] <= 0x108) {
        static const int sp[8] = {GLUT_KEY_UP, GLUT_KEY_DOWN, GLUT_KEY_LEFT, GLUT_KEY_RIGHT,
                                  GLUT_KEY_PAGE_UP, GLUT_KEY_PAGE_DOWN, GLUT_KEY_HOME, GLUT_KEY_END};
        if (cb_special) cb_special(sp[ev[3] - 0x101], mx, my);
      } else if (ev[3] >= 0x111 && ev[3] <= 0x11C) {
        if (cb_special) cb_special(GLUT_KEY_F1 + ev[3] - 0x111, mx, my);
      } else if (ev[3] < 256 && cb_key) cb_key((unsigned char)ev[3], mx, my);
      break;
    case EV_RESIZE:
      layout();
      redisplay = 1;
      break;
    case EV_CLOSE: quit_req = 1; break;
  }
}

/* ms ate o proximo timer (-1 = nenhum); dispara os vencidos */
static int run_timers(void) {
  int i, next = -1;
  unsigned now = k_ms();
  for (i = 0; i < MAX_TIMERS; i++) {
    if (!timers[i].used) continue;
    if ((int)(timers[i].at - now) <= 0) {
      void (*f)(int) = timers[i].f;
      int v = timers[i].v;
      timers[i].used = 0;
      f(v);
      now = k_ms();
    }
  }
  for (i = 0; i < MAX_TIMERS; i++) {
    int d;
    if (!timers[i].used) continue;
    d = (int)(timers[i].at - now);
    if (d < 0) d = 0;
    if (next < 0 || d < next) next = d;
  }
  return next;
}

void glutMainLoop(void) {
  int ev[4], t;
  if (!open_ok) return;
  if (cb_reshape) cb_reshape(rw, rh);
  running = 1;
  while (!quit_req) {
    int n = 0, wait;
    /* eventos pendentes (k_gui_event tambem devolve a vez ao WIN) */
    while (n++ < 256 && (t = k_gui_event(ev, 0)) > 0) on_event(ev);
    if (t < 0) break;
    if (quit_req) break;
    wait = run_timers();
    if (redisplay && cb_display) {
      redisplay = 0;
      cb_display();
      continue;
    }
    if (cb_idle) {
      cb_idle();
      continue;
    }
    /* nada a fazer: espera evento ou timer */
    t = k_gui_event(ev, wait < 0 ? 100 : (wait > 100 ? 100 : wait));
    if (t < 0) break;
    if (t > 0) on_event(ev);
  }
  running = 0;
  if (cb_close) cb_close();
  glClose();
  ZB_close(zb);
  k_gui_close();
  exit(0);
}

ZBuffer* sodos_zb(void) { return zb; }
