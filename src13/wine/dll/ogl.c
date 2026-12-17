/*
 * ogl.c - opengl32.dll (e o formato de pixel do gdi32) sobre o TinyGL.
 *
 * O desenho e por software: o TinyGL (src13/libs/tinygl, compilado com
 * TGL_SODOS_CTX) desenha num ZBuffer do tamanho do cliente da janela, e o
 * SwapBuffers copia esse quadro para a superficie da janela do WINE, que o
 * laco de mensagens manda ao WIN. Cada processo tem o seu contexto atual
 * (wp()->ogl): o codigo e os dados do WINE.DLL sao compartilhados.
 *
 * As funcoes gl* simples sao envelopes gerados (scripts/genogl.py ->
 * ogl_gen.c). Aqui ficam as que precisam de traducao: texturas (o TinyGL so
 * aceita RGB de 8 bits; o alfa < 128 vira a cor que ele nao desenha, um
 * teste de alfa de graca), vertex arrays (os do TinyGL so aceitam float),
 * glGet*, estados que ele nao tem (aceitos e ignorados), wgl* e o formato
 * de pixel. Ver src13/docs/OPENGL32.md.
 */
#include <so.h>
#include <string.h>
#include <stdarg.h>
#include <stdio.h>
#include "wine_int.h"
#include "gui_int.h"
#include "zgl.h"

#define OGL_MAGIC 0x4C474F57u /* "WOGL" */
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
typedef uint16_t WORD;

/* constantes do OpenGL que o gl.h do TinyGL nao tem */
#define W_GL_VENDOR 0x1F00
#define W_GL_RENDERER 0x1F01
#define W_GL_VERSION 0x1F02
#define W_GL_EXTENSIONS 0x1F03
#define W_GL_MAX_TEXTURE_SIZE 0x0D33
#define W_GL_UNPACK_ALIGNMENT 0x0CF5
#define W_GL_UNPACK_ROW_LENGTH 0x0CF2
#define W_GL_PACK_ALIGNMENT 0x0D05
#define W_GL_ALPHA 0x1906
#define W_GL_RGB 0x1907
#define W_GL_RGBA 0x1908
#define W_GL_LUMINANCE 0x1909
#define W_GL_LUMINANCE_ALPHA 0x190A
#define W_GL_RED 0x1903
#define W_GL_BGR 0x80E0
#define W_GL_BGRA 0x80E1
#define W_GL_UBYTE 0x1401
#define W_GL_BYTE 0x1400
#define W_GL_SHORT 0x1402
#define W_GL_USHORT 0x1403
#define W_GL_INT 0x1404
#define W_GL_UINT 0x1405
#define W_GL_FLOAT 0x1406
#define W_GL_DOUBLE 0x140A
#define W_GL_VERTEX_ARRAY 0x8074
#define W_GL_NORMAL_ARRAY 0x8075
#define W_GL_COLOR_ARRAY 0x8076
#define W_GL_TEXCOORD_ARRAY 0x8078
#define W_GL_TEXTURE_2D 0x0DE1
#define W_GL_TEXTURE_WIDTH 0x1000
#define W_GL_TEXTURE_HEIGHT 0x1001
#define W_GL_MAX_LIGHTS 0x0D31
#define W_GL_MAX_TEXTURE_UNITS 0x84E2
#define W_GL_DEPTH_BITS 0x0D56
#define W_GL_STENCIL_BITS 0x0D57
#define W_GL_RED_BITS 0x0D52
#define W_GL_VIEWPORT 0x0BA2

/* ---------- estado por processo ---------- */

struct otex { /* copia da textura no tamanho original (glTexSubImage2D) */
  unsigned id;
  int w, h;
  uint8_t* rgba;
};

struct oarr {
  int on, size, type, stride;
  const uint8_t* p;
};

struct octx {
  DWORD magic;
  GLContext gc;
  ZBuffer* zb;
  int w, h;
  int ready;
  HANDLE dc;
  int unpack_align, unpack_row, pack_align;
  struct oarr va, ca, na, ta;
  unsigned char caps[0x3000];       /* glIsEnabled: estados ate 0x2FFF */
  unsigned bound;                   /* textura em uso (TEXTURE_2D) */
  struct otex* tex;
  int ntex, captex;
  unsigned char* swap;              /* linha de conversao no SwapBuffers */
  int* xmap;                        /* SwapBuffers escalado: coluna da imagem por x */
  int xmap_w, xmap_src, xmap_x0;
};

struct oproc {
  struct octx* cur;
  HANDLE cur_dc;
};

static GLContext dummy_ctx; /* chamadas sem contexto atual (erro do programa) */

static struct oproc* op(void) {
  struct wproc* p = wp();
  struct oproc* o = (struct oproc*)p->ogl;
  if (!o) {
    o = (struct oproc*)k_malloc(sizeof(*o));
    if (o) memset(o, 0, sizeof(*o));
    p->ogl = o;
  }
  return o;
}

GLContext* ogl_ctx(void) {
  struct oproc* o = (struct oproc*)wp()->ogl;
  return o && o->cur ? &o->cur->gc : &dummy_ctx;
}

static struct octx* cur(void) {
  struct oproc* o = (struct oproc*)wp()->ogl;
  return o ? o->cur : 0;
}

/* ---------- memoria e mensagens do TinyGL (heap do processo) ---------- */

void* ogl_malloc(size_t n) {
  size_t* p = (size_t*)k_malloc((unsigned)(n + 16));
  if (!p) return 0;
  p[0] = n;
  return (uint8_t*)p + 16;
}
void ogl_free(void* p) {
  if (p) k_free((uint8_t*)p - 16);
}
void* ogl_calloc(size_t n, size_t s) {
  void* p = ogl_malloc(n * s);
  if (p) memset(p, 0, n * s);
  return p;
}
void* ogl_realloc(void* p, size_t n) {
  void* q;
  size_t old;
  if (!p) return ogl_malloc(n);
  old = *(size_t*)((uint8_t*)p - 16);
  if (n <= old) return p;
  q = ogl_malloc(n);
  if (!q) return 0;
  memcpy(q, p, old);
  ogl_free(p);
  return q;
}

static void ologv(const char* pre, const char* fmt, va_list ap) {
  char b[200];
  vsnprintf(b, sizeof b, fmt, ap);
  wlog(pre, b);
}
void tgl_warning(const char* fmt, ...) {
  static int n;
  va_list ap;
  if (n++ > 40) return;
  va_start(ap, fmt);
  ologv("opengl: aviso ", fmt, ap);
  va_end(ap);
}
void tgl_trace(const char* fmt, ...) { (void)fmt; }
void tgl_fixme(const char* fmt, ...) {
  static int n;
  va_list ap;
  if (n++ > 40) return;
  va_start(ap, fmt);
  ologv("opengl: falta ", fmt, ap);
  va_end(ap);
}
void gl_fatal_error(char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  ologv("opengl: ERRO ", fmt, ap);
  va_end(ap);
}
void ogl_exit(int code) { wlogx("opengl: exit() no TinyGL ", (uint64_t)code); }

/* funcao que falta: avisa uma vez por nome (ate 64 nomes) */
void ogl_falta(const char* nome) {
  static const char* vistos[64];
  static int n;
  int i;
  for (i = 0; i < n; i++)
    if (vistos[i] == nome) return;
  if (n < 64) vistos[n++] = nome;
  wlog("opengl: sem suporte (ignorado): ", nome);
}

/* ---------- contexto e ZBuffer ---------- */

/* ZB_resize sem lixo: o quadro novo vem do malloc, e um jogo que so
 * desenha na viewport (AssaultCube) deixava faixas coloridas na borda */
static void zb_resize0(ZBuffer* zb, int w, int h) {
  ZB_resize(zb, 0, w, h);
  if (zb->pbuf) memset(zb->pbuf, 0, (size_t)zb->ysize * zb->linesize);
}

static GLint resize_cb(GLint* xs, GLint* ys) {
  struct octx* c = cur();
  if (!c || !c->zb) return -1;
  if (*xs > c->zb->xsize || *ys > c->zb->ysize) {
    int w = *xs > c->zb->xsize ? *xs : c->zb->xsize, h = *ys > c->zb->ysize ? *ys : c->zb->ysize;
    zb_resize0(c->zb, w, h);
    c->w = w;
    c->h = h;
  }
  /* o TinyGL quer x par */
  *xs &= ~3;
  return 0;
}

static void client_size(HANDLE dc, int* w, int* h) {
  struct wdc* d = dc_of(dc);
  *w = 640;
  *h = 480;
  if (d && d->win) {
    if (d->win->w > 0) *w = d->win->w;
    if (d->win->h > 0) *h = d->win->h;
  }
}

/* glInit na primeira vez que o contexto fica atual (precisa do tamanho) */
static void ctx_ready(struct octx* c) {
  int w, h;
  if (c->ready) return;
  client_size(c->dc, &w, &h);
  w = (w + 3) & ~3;
  c->zb = ZB_open(w, h, ZB_MODE_RGBA, 0);
  if (!c->zb) {
    wlog("opengl: sem memoria para o ZBuffer", 0);
    return;
  }
  memset(c->zb->pbuf, 0, (size_t)c->zb->ysize * c->zb->linesize);
  c->w = w;
  c->h = h;
  glInit(c->zb);
  c->gc.gl_resize_viewport = resize_cb;
  glViewport(0, 0, w, h);
  c->ready = 1;
  c->caps[0x0B71] = 0; /* DEPTH_TEST desligado no comeco, como no GL */
  c->caps[0x0BD0] = 1; /* DITHER ligado */
}

static WINAPI HANDLE wglCreateContext(HANDLE dc) {
  struct octx* c = (struct octx*)k_malloc(sizeof(struct octx));
  if (!c) return 0;
  memset(c, 0, sizeof(*c));
  c->magic = OGL_MAGIC;
  c->dc = dc;
  c->unpack_align = c->pack_align = 4;
  wlogx("opengl: wglCreateContext ", (uint64_t)(uintptr_t)c);
  return (HANDLE)c;
}

static struct octx* octx_of(HANDLE h) {
  struct octx* c = (struct octx*)h;
  return c && wptr_ok(c) && c->magic == OGL_MAGIC ? c : 0;
}

static WINAPI BOOL wglMakeCurrent(HANDLE dc, HANDLE rc) {
  struct oproc* o = op();
  struct octx* c = octx_of(rc);
  if (!o) return FALSE;
  if (!rc) {
    o->cur = 0;
    o->cur_dc = 0;
    return TRUE;
  }
  if (!c) return FALSE;
  if (dc) c->dc = dc;
  o->cur = c;
  o->cur_dc = dc;
  ctx_ready(c);
  wgui_want_raw(); /* jogo: teclas com apertar e soltar (user.c, k_gui_raw) */
  return TRUE;
}

static WINAPI BOOL wglDeleteContext(HANDLE rc) {
  struct oproc* o = op();
  struct octx* c = octx_of(rc);
  struct octx* old;
  int i;
  if (!c || !o) return FALSE;
  old = o->cur;
  if (c->ready) {
    o->cur = c;
    glClose();
    ZB_close(c->zb);
  }
  o->cur = old == c ? 0 : old;
  for (i = 0; i < c->ntex; i++) k_free(c->tex[i].rgba);
  k_free(c->tex);
  k_free(c->swap);
  k_free(c->xmap);
  c->magic = 0;
  k_free(c);
  return TRUE;
}

static WINAPI HANDLE wglGetCurrentContext(void) { return (HANDLE)cur(); }
static WINAPI HANDLE wglGetCurrentDC(void) {
  struct oproc* o = (struct oproc*)wp()->ogl;
  return o ? o->cur_dc : 0;
}
static WINAPI BOOL wglShareLists(HANDLE a, HANDLE b) {
  (void)a; (void)b;
  return TRUE;
}
static WINAPI BOOL wglUseFontBitmapsA(HANDLE dc, DWORD first, DWORD count, DWORD base) {
  (void)dc; (void)first; (void)count; (void)base;
  ogl_falta("wglUseFontBitmaps");
  return FALSE;
}
static WINAPI BOOL wglUseFontOutlinesA(HANDLE dc, DWORD first, DWORD count, DWORD base, float dev, float ext,
                                       int fmt, void* gmf) {
  (void)dc; (void)first; (void)count; (void)base; (void)dev; (void)ext; (void)fmt; (void)gmf;
  ogl_falta("wglUseFontOutlines");
  return FALSE;
}
static WINAPI HANDLE wglCreateLayerContext(HANDLE dc, int layer) {
  (void)layer;
  return wglCreateContext(dc);
}
static WINAPI BOOL wglCopyContext(HANDLE a, HANDLE b, unsigned mask) {
  (void)a; (void)b; (void)mask;
  return FALSE;
}

/* ---------- formato de pixel (gdi32 e wgl*) ---------- */

#pragma pack(push, 1)
struct pfd {
  WORD nSize, nVersion;
  DWORD dwFlags;
  uint8_t iPixelType, cColorBits, cRedBits, cRedShift, cGreenBits, cGreenShift, cBlueBits, cBlueShift, cAlphaBits,
      cAlphaShift, cAccumBits, cAccumRedBits, cAccumGreenBits, cAccumBlueBits, cAccumAlphaBits, cDepthBits,
      cStencilBits, cAuxBuffers, iLayerType, bReserved;
  DWORD dwLayerMask, dwVisibleMask, dwDamageMask;
};
#pragma pack(pop)

static void pfd_fill(struct pfd* p) {
  memset(p, 0, sizeof(*p));
  p->nSize = sizeof(*p);
  p->nVersion = 1;
  p->dwFlags = 0x4 | 0x20 | 0x1; /* DRAW_TO_WINDOW | SUPPORT_OPENGL | DOUBLEBUFFER */
  p->iPixelType = 0;             /* RGBA */
  p->cColorBits = 32;
  p->cRedBits = 8;
  p->cRedShift = 16;
  p->cGreenBits = 8;
  p->cGreenShift = 8;
  p->cBlueBits = 8;
  p->cAlphaBits = 8;
  p->cAlphaShift = 24;
  p->cDepthBits = 24; /* de verdade 16, mas jogos recusam menos de 24 */
  p->cStencilBits = 8;
}

/* opengl32 do Mesa carregado do disco (pe.c, mesa_gl_on_disk): o gdi32 passa
 * o pixel format e o SwapBuffers para os wgl* dele, como o gdi32 do Windows
 * faz com o opengl32. O Mesa chama de volta o GetPixelFormat do gdi32 (no
 * DrvSetPixelFormat), que responde pelo framebuffer dele: sem laco. */
static struct wmod* mesa_gl(void) {
  struct wmod* m = pe_find("opengl32.dll");
  return m && !m->builtin ? m : 0;
}
static void* mesa_fn(const char* name) {
  struct wmod* m = mesa_gl();
  return m ? pe_getproc(m, name) : 0;
}

static WINAPI int ChoosePixelFormat(HANDLE dc, const void* want) {
  int(WINAPI * f)(HANDLE, const void*) = (int(WINAPI*)(HANDLE, const void*))mesa_fn("wglChoosePixelFormat");
  if (f) return f(dc, want);
  return 1;
}
/* Threads dentro do wglSetPixelFormat do Mesa: o DrvSetPixelFormat chama o
 * SetPixelFormat do gdi32 de volta quando o GetPixelFormat ainda da 0; ali
 * nao repassa de novo. Sem esta trava, um framebuffer que o Mesa nao acha
 * (WindowFromDC 0) virava recursao ate o fim da pilha, e sem IST no kernel
 * isso reinicia a maquina. A tabela e global (os dados do WINE.DLL sao
 * compartilhados); a chave e a thread, unica no sistema. */
static void* volatile spf_busy[16];
static WINAPI BOOL SetPixelFormat(HANDLE dc, int fmt, const void* p) {
  BOOL(WINAPI * f)(HANDLE, int, const void*) = (BOOL(WINAPI*)(HANDLE, int, const void*))mesa_fn("wglSetPixelFormat");
  if (f) {
    void* me = wthread();
    int i, slot = -1;
    BOOL r;
    for (i = 0; i < 16; i++)
      if (spf_busy[i] == me) return TRUE; /* volta do proprio Mesa */
    for (i = 0; i < 16 && slot < 0; i++)
      if (!spf_busy[i] && __sync_bool_compare_and_swap(&spf_busy[i], (void*)0, me)) slot = i;
    r = f(dc, fmt, p);
    if (slot >= 0) spf_busy[slot] = 0;
    return r;
  }
  return TRUE;
}
static WINAPI int GetPixelFormat(HANDLE dc) {
  int(WINAPI * f)(HANDLE) = (int(WINAPI*)(HANDLE))mesa_fn("wglGetPixelFormat");
  if (f) return f(dc);
  return 1;
}
static WINAPI int DescribePixelFormat(HANDLE dc, int fmt, unsigned bytes, struct pfd* p) {
  int(WINAPI * f)(HANDLE, int, unsigned, struct pfd*) =
      (int(WINAPI*)(HANDLE, int, unsigned, struct pfd*))mesa_fn("wglDescribePixelFormat");
  if (f) return f(dc, fmt, bytes, p);
  if (p && bytes >= sizeof(struct pfd)) pfd_fill(p);
  return 1;
}

/* WindowFromDC (user32): a janela do DC, ou 0 */
static WINAPI HANDLE WindowFromDC(HANDLE dc) {
  struct wdc* d = dc_of(dc);
  return d ? (HANDLE)d->win : 0;
}

/* ---------- SwapBuffers: ZBuffer -> superficie da janela ---------- */

static WINAPI BOOL SwapBuffers(HANDLE dc) {
  struct octx* c = cur();
  struct wdc* d = dc_of(dc);
  struct surf* s;
  int y, x, cw, ch, w, h;
  {
    BOOL(WINAPI * f)(HANDLE) = (BOOL(WINAPI*)(HANDLE))mesa_fn("wglSwapBuffers");
    if (f) {
      /* o Mesa apresenta por StretchDIBits no DC; o quadro vai ao WIN como o do TinyGL */
      BOOL r;
      /* jogo pelo Mesa: o wglMakeCurrent e o do opengl32 do disco, nao o
       * nosso (linha do wgui_want_raw do TinyGL). Sem o modo cru cada tecla
       * chega sem scancode no lParam, e o Quake3e (Urban Terror) le a tecla
       * por ele: nenhuma tecla respondia. */
      wgui_want_raw();
      r = f(dc);
      win_canvas_redraw(gui_get());
      wsignal_global();
      return r;
    }
  }
  if (!c || !c->ready || !d || !d->win) return FALSE;
  dc_prepare(d, d->win);
  s = dc_surf(d);
  if (!s) return FALSE;
  cw = d->win->w;
  ch = d->win->h;
  if (cw <= 0 || ch <= 0) return TRUE;
  /* O jogo desenha no tamanho do ZBuffer (o do cliente quando o contexto
   * nasceu, ou a viewport maior que ele pedir). Janela de outro tamanho
   * (maximizada, tela cheia): a imagem e escalada (vizinho mais proximo),
   * com a proporcao mantida e faixas pretas. Desenhar em 1920x1200 por
   * software seria lento demais; escalar custa uma copia. */
  {
    /* origem = a viewport do jogo (no TinyGL ela conta do topo do ZBuffer).
     * O ZBuffer pode ser maior: nasceu do tamanho da janela ja maximizada
     * (tela cheia) e o jogo desenha so nos 800x600 dele. Escalar o ZBuffer
     * inteiro deixava a imagem pequena num canto. */
    int vx = c->gc.viewport.xmin, vy = c->gc.viewport.ymin;
    int sw = c->gc.viewport.xsize, sh = c->gc.viewport.ysize, ox, oy;
    if (vx < 0 || vy < 0 || sw <= 0 || sh <= 0 || vx + sw > c->zb->xsize || vy + sh > c->zb->ysize) {
      vx = vy = 0;
      sw = c->zb->xsize;
      sh = c->zb->ysize;
    }
    if ((long)cw * sh <= (long)ch * sw) {
      w = cw;
      h = (int)((long)sh * cw / sw);
    } else {
      h = ch;
      w = (int)((long)sw * ch / sh);
    }
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    ox = (cw - w) / 2;
    oy = (ch - h) / 2;
    {
      /* o rato do jogo nas coordenadas da imagem dele (user.c glm_client):
       * sem isto o menu do AssaultCube marcava o item errado na janela
       * maximizada (1024x768 esticado para 1920x1040) */
      struct wgui* gg = gui_get();
      if (gg) {
        gg->glm_ox = ox;
        gg->glm_oy = oy;
        gg->glm_w = w;
        gg->glm_h = h;
        gg->glm_sw = sw;
        gg->glm_sh = sh;
        gg->glm_win = (w != sw || h != sh || ox || oy) ? d->win : 0;
      }
    }
    if (c->xmap_w != w || c->xmap_src != sw || c->xmap_x0 != vx) {
      k_free(c->xmap);
      c->xmap = (int*)k_malloc((unsigned)(w * sizeof(int)));
      if (!c->xmap) {
        c->xmap_w = 0;
        return FALSE;
      }
      for (x = 0; x < w; x++) c->xmap[x] = vx + (int)((long)x * sw / w);
      c->xmap_w = w;
      c->xmap_src = sw;
      c->xmap_x0 = vx;
    }
    for (y = 0; y < ch; y++) {
      int ty = d->oy + y, l = d->ox, r = d->ox + cw, iy = y - oy;
      const uint32_t* src;
      uint8_t* row;
      if (ty < d->clip.top || ty >= d->clip.bottom || ty < 0 || ty >= s->h) continue;
      if (l < d->clip.left) l = d->clip.left;
      if (r > d->clip.right) r = d->clip.right;
      if (l < 0) l = 0;
      if (r > s->w) r = s->w;
      if (l >= r) continue;
      row = s->px + (size_t)(s->bottom_up ? s->h - 1 - ty : ty) * s->w * 4;
      if (iy < 0 || iy >= h) { /* faixa preta de cima/baixo */
        for (x = l; x < r; x++) *(uint32_t*)(row + x * 4) = 0xFF000000u;
        continue;
      }
      /* o GL conta as linhas de baixo para cima; o ZBuffer ja esta de cima */
      src = (const uint32_t*)c->zb->pbuf + (size_t)(vy + (long)iy * sh / h) * c->zb->xsize;
      for (x = l; x < r; x++) {
        int ix = x - d->ox - ox;
        uint32_t p = (ix >= 0 && ix < w) ? src[c->xmap[ix]] : 0;
        uint8_t* dp = row + x * 4;
        if (!s->rgba) {
          *(uint32_t*)dp = p | 0xFF000000u;
        } else {
          dp[0] = (uint8_t)(p >> 16);
          dp[1] = (uint8_t)(p >> 8);
          dp[2] = (uint8_t)p;
          dp[3] = 255;
        }
      }
    }
  }
  win_canvas_redraw(gui_get());
  wsignal_global();
  return TRUE;
}
static WINAPI BOOL wglSwapLayerBuffers(HANDLE dc, unsigned planes) {
  (void)planes;
  return SwapBuffers(dc);
}

/* ---------- strings e glGet ---------- */

static WINAPI const uint8_t* w_glGetString(unsigned name) {
  switch (name) {
    case W_GL_VENDOR: return (const uint8_t*)"SODOS";
    case W_GL_RENDERER: return (const uint8_t*)"TinyGL (software) no WINE do SODOS";
    case W_GL_VERSION: return (const uint8_t*)"1.1.0 SODOS";
    case W_GL_EXTENSIONS: return (const uint8_t*)"GL_EXT_bgra ";
  }
  return 0;
}
static WINAPI unsigned w_glGetError(void) { return 0; }

static int get_int_special(unsigned pname, int* v) {
  struct octx* c = cur();
  switch (pname) {
    case W_GL_MAX_TEXTURE_SIZE: v[0] = 256; return 1;
    case W_GL_MAX_LIGHTS: v[0] = 8; return 1;
    case W_GL_MAX_TEXTURE_UNITS: v[0] = 1; return 1;
    case W_GL_DEPTH_BITS: v[0] = 16; return 1;
    case W_GL_STENCIL_BITS: v[0] = 0; return 1;
    case W_GL_RED_BITS: case W_GL_RED_BITS + 1: case W_GL_RED_BITS + 2: v[0] = 8; return 1;
    case W_GL_UNPACK_ALIGNMENT: v[0] = c ? c->unpack_align : 4; return 1;
    case W_GL_PACK_ALIGNMENT: v[0] = c ? c->pack_align : 4; return 1;
    case 0x8069: v[0] = c ? (int)c->bound : 0; return 1; /* TEXTURE_BINDING_2D */
  }
  return 0;
}
static WINAPI void w_glGetIntegerv(unsigned pname, int* v) {
  if (!v || get_int_special(pname, v)) return;
  if (pname == W_GL_VIEWPORT || pname == 0x0BA3 || pname == 0x0BA6 || pname == 0x0BA7 || pname == 0x0BA8 ||
      pname == 0x0D3A) {
    glGetIntegerv((GLint)pname, v);
    return;
  }
  v[0] = 0;
  glGetIntegerv((GLint)pname, v);
}
static WINAPI void w_glGetFloatv(unsigned pname, float* v) {
  int iv[4];
  if (!v) return;
  if (get_int_special(pname, iv)) {
    v[0] = (float)iv[0];
    return;
  }
  glGetFloatv((GLint)pname, v);
}
static WINAPI void w_glGetDoublev(unsigned pname, double* v) {
  float f[16];
  int i;
  memset(f, 0, sizeof f);
  w_glGetFloatv(pname, f);
  /* matrizes devolvem 16, o resto 4 no maximo: copia 16 (o buffer do
   * programa pode ser menor; so as matrizes enchem tudo) */
  if (pname == 0x0BA6 || pname == 0x0BA7 || pname == 0x0BA8)
    for (i = 0; i < 16; i++) v[i] = f[i];
  else
    for (i = 0; i < 4; i++) v[i] = f[i];
}
static WINAPI void w_glGetBooleanv(unsigned pname, uint8_t* v) {
  int iv[4] = {0, 0, 0, 0};
  w_glGetIntegerv(pname, iv);
  v[0] = iv[0] != 0;
}

/* ---------- estados ---------- */

static int tinygl_cap(unsigned cap) {
  switch (cap) {
    case 0x0B44: /* CULL_FACE */
    case 0x0B50: /* LIGHTING */
    case 0x0B57: /* COLOR_MATERIAL */
    case 0x0DE1: /* TEXTURE_2D */
    case 0x0BA1: /* NORMALIZE */
    case 0x8037: /* POLYGON_OFFSET_FILL */
    case 0x2A01: /* POLYGON_OFFSET_POINT */
    case 0x2A02: /* POLYGON_OFFSET_LINE */
    case 0x0B71: /* DEPTH_TEST */
    case 0x0BE2: /* BLEND */
    case 0x0B42: /* POLYGON_STIPPLE */
      return 1;
  }
  return cap >= 0x4000 && cap < 0x4008; /* LIGHTi */
}
static void set_cap(unsigned cap, int on) {
  struct octx* c = cur();
  if (c && cap < sizeof c->caps) c->caps[cap] = (unsigned char)on;
  if (c && cap >= 0x4000 && cap < 0x4008) c->caps[0x2F00 + (cap - 0x4000)] = (unsigned char)on;
}
static WINAPI void w_glEnable(unsigned cap) {
  set_cap(cap, 1);
  if (tinygl_cap(cap)) glEnable((GLint)cap);
}
static WINAPI void w_glDisable(unsigned cap) {
  set_cap(cap, 0);
  if (tinygl_cap(cap)) glDisable((GLint)cap);
}
static WINAPI uint8_t w_glIsEnabled(unsigned cap) {
  struct octx* c = cur();
  if (!c) return 0;
  if (cap >= 0x4000 && cap < 0x4008) return c->caps[0x2F00 + (cap - 0x4000)];
  return cap < sizeof c->caps ? c->caps[cap] : 0;
}

static WINAPI void w_glFinish(void) {}
static WINAPI void w_glFlush(void) {}
static WINAPI void w_glHint(unsigned t, unsigned m) { (void)t; (void)m; }
static WINAPI void w_glViewport(int x, int y, int w, int h) { glViewport(x, y, w, h); }
static WINAPI void w_glClear(unsigned mask) { glClear((GLint)(mask & 0x4100)); }
static WINAPI void w_glClearColor(float r, float g, float b, float a) { glClearColor(r, g, b, a); }
static WINAPI void w_glBlendFunc(unsigned s, unsigned d) { glBlendFunc((GLint)s, (GLint)d); }
static WINAPI void w_glDepthMask(uint8_t f) { glDepthMask(f); }
static WINAPI void w_glPolygonMode(unsigned face, unsigned mode) { glPolygonMode((GLint)face, (GLint)mode); }
static WINAPI void w_glPointSize(float s) { glPointSize(s); }
static WINAPI void w_glLineWidth(float w) { (void)w; }
static WINAPI void w_glDepthFunc(unsigned f) { (void)f; }
static WINAPI void w_glDepthRange(double n, double f) { (void)n; (void)f; }
static WINAPI void w_glAlphaFunc(unsigned f, float r) { (void)f; (void)r; }
static WINAPI void w_glColorMask(uint8_t r, uint8_t g, uint8_t b, uint8_t a) { (void)r; (void)g; (void)b; (void)a; }
static WINAPI void w_glScissor(int x, int y, int w, int h) { (void)x; (void)y; (void)w; (void)h; }
static WINAPI void w_glFogf(unsigned p, float v) { (void)p; (void)v; }
static WINAPI void w_glFogi(unsigned p, int v) { (void)p; (void)v; }
static WINAPI void w_glFogfv(unsigned p, const float* v) { (void)p; (void)v; }
static WINAPI void w_glFogiv(unsigned p, const int* v) { (void)p; (void)v; }
static WINAPI void w_glClipPlane(unsigned p, const double* e) { (void)p; (void)e; }
static WINAPI void w_glStencilFunc(unsigned f, int r, unsigned m) { (void)f; (void)r; (void)m; }
static WINAPI void w_glStencilOp(unsigned a, unsigned b, unsigned c) { (void)a; (void)b; (void)c; }
static WINAPI void w_glStencilMask(unsigned m) { (void)m; }
static WINAPI void w_glClearStencil(int s) { (void)s; }
static WINAPI void w_glReadBuffer(unsigned m) { (void)m; }
static WINAPI void w_glDrawBuffer(unsigned m) { (void)m; }
static WINAPI void w_glLightModelf(unsigned p, float v) {
  float f[4] = {v, 0, 0, 0};
  glLightModelfv((GLint)p, f);
}
static WINAPI void w_glLightModeli(unsigned p, int v) { glLightModeli((GLint)p, v); }

/* PushAttrib/PopAttrib: guarda so os estados ligados/desligados que o
 * TinyGL usa (o resto ele nao tem) */
static unsigned char attr_stack[16][16];
static const unsigned attr_caps[12] = {0x0B44, 0x0B50, 0x0B57, 0x0DE1, 0x0BA1, 0x0B71, 0x0BE2, 0x8037,
                                        0x4000, 0x4001, 0x4002, 0x4003};
static int attr_top;
static WINAPI void w_glPushAttrib(unsigned mask) {
  struct octx* c = cur();
  int i;
  (void)mask;
  if (!c || attr_top >= 16) return;
  for (i = 0; i < 12; i++) attr_stack[attr_top][i] = w_glIsEnabled(attr_caps[i]);
  attr_top++;
}
static WINAPI void w_glPopAttrib(void) {
  int i;
  if (attr_top <= 0) return;
  attr_top--;
  for (i = 0; i < 12; i++) {
    if (attr_stack[attr_top][i]) w_glEnable(attr_caps[i]);
    else w_glDisable(attr_caps[i]);
  }
}
static WINAPI void w_glPushClientAttrib(unsigned mask) { (void)mask; }
static WINAPI void w_glPopClientAttrib(void) {}

/* ---------- texturas ---------- */

static struct otex* tex_find(struct octx* c, unsigned id, int make) {
  int i;
  for (i = 0; i < c->ntex; i++)
    if (c->tex[i].id == id) return &c->tex[i];
  if (!make) return 0;
  if (c->ntex == c->captex) {
    int nc = c->captex ? c->captex * 2 : 64;
    struct otex* n = (struct otex*)k_malloc((unsigned)(nc * sizeof(struct otex)));
    if (!n) return 0;
    if (c->tex) {
      memcpy(n, c->tex, c->ntex * sizeof(struct otex));
      k_free(c->tex);
    }
    c->tex = n;
    c->captex = nc;
  }
  memset(&c->tex[c->ntex], 0, sizeof(struct otex));
  c->tex[c->ntex].id = id;
  return &c->tex[c->ntex++];
}

static WINAPI void w_glGenTextures(int n, unsigned* t) { glGenTextures(n, t); }
static WINAPI void w_glBindTexture(unsigned target, unsigned t) {
  struct octx* c = cur();
  if (target != W_GL_TEXTURE_2D) return;
  if (c) c->bound = t;
  glBindTexture((GLint)target, (GLint)t);
}
static WINAPI void w_glDeleteTextures(int n, const unsigned* t) {
  struct octx* c = cur();
  int i;
  if (c)
    for (i = 0; i < n; i++) {
      struct otex* x = tex_find(c, t[i], 0);
      if (x) {
        k_free(x->rgba);
        x->rgba = 0;
        x->id = 0;
      }
    }
  glDeleteTextures(n, t);
}
static WINAPI uint8_t w_glIsTexture(unsigned t) {
  struct octx* c = cur();
  return c && t && tex_find(c, t, 0) ? 1 : 0;
}

/* bytes por pixel de um formato de entrada; 0 = nao sei */
static int fmt_bpp(unsigned fmt, unsigned type) {
  int comp;
  switch (fmt) {
    case W_GL_RGB: case W_GL_BGR: comp = 3; break;
    case W_GL_RGBA: case W_GL_BGRA: comp = 4; break;
    case W_GL_LUMINANCE: case W_GL_ALPHA: case W_GL_RED: case 1: comp = 1; break;
    case W_GL_LUMINANCE_ALPHA: case 2: comp = 2; break;
    case 3: comp = 3; break;
    case 4: comp = 4; break;
    default: return 0;
  }
  if (type != W_GL_UBYTE) return 0;
  return comp;
}

/* converte a imagem do programa para RGBA de 8 bits */
static int to_rgba(const uint8_t* src, int w, int h, unsigned fmt, unsigned type, int align, int rowlen,
                   uint8_t* out) {
  int bpp = fmt_bpp(fmt, type), x, y;
  size_t stride;
  if (!bpp || !src) return 0;
  stride = (size_t)(rowlen > 0 ? rowlen : w) * bpp;
  if (align > 1) stride = (stride + align - 1) / align * align;
  for (y = 0; y < h; y++) {
    const uint8_t* s = src + stride * y;
    uint8_t* d = out + (size_t)y * w * 4;
    for (x = 0; x < w; x++, d += 4, s += bpp) {
      switch (fmt) {
        case W_GL_RGB: case 3: d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = 255; break;
        case W_GL_BGR: d[0] = s[2]; d[1] = s[1]; d[2] = s[0]; d[3] = 255; break;
        case W_GL_RGBA: case 4: d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3]; break;
        case W_GL_BGRA: d[0] = s[2]; d[1] = s[1]; d[2] = s[0]; d[3] = s[3]; break;
        case W_GL_ALPHA: d[0] = d[1] = d[2] = 255; d[3] = s[0]; break;
        case W_GL_LUMINANCE_ALPHA: case 2: d[0] = d[1] = d[2] = s[0]; d[3] = s[1]; break;
        default: d[0] = d[1] = d[2] = s[0]; d[3] = 255; break;
      }
    }
  }
  return 1;
}

/* RGBA -> RGB do TinyGL; alfa < 128 vira 0xFF00FF (nao desenhado) */
/* Textura maior que a do TinyGL (TGL_FEATURE_TEXTURE_DIM, 256): ele a reduz
 * pegando um texel e pulando os outros, e a fonte do AssaultCube (512x512, letras
 * de 64 pixels) saia com os tracos falhados. Aqui cada texel de 256x256 e a media
 * do bloco que ele cobre, com a cor pesada pelo alfa (a borda transparente nao
 * escurece a letra) e o alfa medio decidindo a chave. 16/12/26. */
static uint8_t* tex_box(const struct otex* t, int dw, int dh) {
  uint8_t* o = (uint8_t*)k_malloc((unsigned)(dw * dh * 4));
  int dx, dy;
  if (!o) return 0;
  for (dy = 0; dy < dh; dy++) {
    int y0 = (int)((long)dy * t->h / dh), y1 = (int)((long)(dy + 1) * t->h / dh);
    if (y1 <= y0) y1 = y0 + 1;
    for (dx = 0; dx < dw; dx++) {
      int x0 = (int)((long)dx * t->w / dw), x1 = (int)((long)(dx + 1) * t->w / dw), x, y;
      uint32_t sr = 0, sg = 0, sb = 0, sa = 0, cnt = 0;
      uint8_t* d = o + ((size_t)dy * dw + dx) * 4;
      if (x1 <= x0) x1 = x0 + 1;
      for (y = y0; y < y1; y++)
        for (x = x0; x < x1; x++) {
          const uint8_t* p = t->rgba + ((size_t)y * t->w + x) * 4;
          sr += (uint32_t)p[0] * p[3];
          sg += (uint32_t)p[1] * p[3];
          sb += (uint32_t)p[2] * p[3];
          sa += p[3];
          cnt++;
        }
      if (sa) {
        d[0] = (uint8_t)(sr / sa);
        d[1] = (uint8_t)(sg / sa);
        d[2] = (uint8_t)(sb / sa);
      } else {
        d[0] = d[1] = d[2] = 0;
      }
      d[3] = (uint8_t)(sa / cnt);
    }
  }
  return o;
}

#define OGL_MIP_MAX 16
static int ogl_mip_n;   /* texturas com niveis de media (upload) */

static void upload(struct otex* t) {
  int tw = t->w, th = t->h, n, i;
  uint8_t* rgb;
  uint8_t* box = 0;
  const uint8_t* src = t->rgba;
  /* sempre no tamanho do TinyGL: assim o texel i daqui e o i do pixmap dele
   * (o alfa vai para la no fim) */
  if (tw != TGL_FEATURE_TEXTURE_DIM || th != TGL_FEATURE_TEXTURE_DIM) {
    box = tex_box(t, TGL_FEATURE_TEXTURE_DIM, TGL_FEATURE_TEXTURE_DIM);
    if (box) {
      src = box;
      tw = th = TGL_FEATURE_TEXTURE_DIM;
    }
  }
  n = tw * th;
  rgb = (uint8_t*)k_malloc((unsigned)(n * 3));
  if (!rgb) {
    if (box) k_free(box);
    return;
  }
  for (i = 0; i < n; i++) {
    const uint8_t* s = src + i * 4;
    uint8_t* d = rgb + i * 3;
    if (s[3] < 8) { /* so o transparente de todo; o resto mistura pelo alfa */
      d[0] = 255; d[1] = 0; d[2] = 255;
    } else {
      d[0] = s[0]; d[1] = s[1]; d[2] = s[2];
      /* uma cor de verdade igual a chave fica um tom ao lado */
      if (d[0] == 255 && d[1] == 0 && d[2] == 255) d[2] = 254;
    }
  }
  glTexImage2D(W_GL_TEXTURE_2D, 0, 3, tw, th, 0, W_GL_RGB, W_GL_UBYTE, rgb);
  k_free(rgb);
#if TGL_FEATURE_RENDER_BITS == 32
  /* alfa no byte de cima do texel, como 255 - alfa (0 = opaco, o que os outros
   * programas do TinyGL ja tem): a mistura (zbuffer.h tgl_bmul) e o teste de
   * alfa sem mistura (ztriangle.c) o usam. Letras e bordas com meio-tom. */
  {
    GLContext* gc = gl_get_context();
    if (gc && gc->current_texture && tw == TGL_FEATURE_TEXTURE_DIM && th == TGL_FEATURE_TEXTURE_DIM) {
      GLTexture* tx = gc->current_texture;
      PIXEL* pm = tx->images[0].pixmap;
      int meio = 0, k;
      for (i = 0; i < n; i++) {
        unsigned a = src[i * 4 + 3];
        pm[i] = (pm[i] & 0xFFFFFFu) | ((a < 8 ? 0u : 255u - a) << 24);
        if (a >= 8 && a < 248) meio = 1;
      }
      /* niveis de media (clip.c escolhe): so com meio-tom de alfa e no maximo
       * OGL_MIP_MAX texturas (768 KB cada): com todas as do mapa o WINE32 ficava
       * sem memoria (GL_OUT_OF_MEMORY e queda no gl_resizeImage). As fontes
       * carregam primeiro e entram. */
      if (meio && !tx->sodos_mip[0]) {
        if (ogl_mip_n >= OGL_MIP_MAX) meio = 0;
        else if (++ogl_mip_n == OGL_MIP_MAX) wlog("opengl: niveis de media no teto (16 texturas com alfa)", 0);
      } else if (!meio && tx->sodos_mip[0] && ogl_mip_n > 0) {
        ogl_mip_n--;
      }
      for (k = 0; k < TGL_SODOS_MIPS; k++) {
        int b = 2 << k, D = TGL_FEATURE_TEXTURE_DIM, bx, by, x, y;
        PIXEL* m = tx->sodos_mip[k];
        if (!meio) {
          if (m) gl_free(m);
          tx->sodos_mip[k] = 0;
          continue;
        }
        if (!m) m = tx->sodos_mip[k] = (PIXEL*)gl_malloc(D * D * (int)sizeof(PIXEL));
        if (!m) break;
        for (by = 0; by < D; by += b)
          for (bx = 0; bx < D; bx += b) {
            uint32_t sr = 0, sg = 0, sb = 0, sa = 0, v;
            uint32_t ar, ag, ab, aa;
            for (y = by; y < by + b; y++)
              for (x = bx; x < bx + b; x++) {
                const uint8_t* q = src + ((size_t)y * D + x) * 4;
                uint32_t a = q[3] < 8 ? 0 : q[3];
                sr += q[0] * a;
                sg += q[1] * a;
                sb += q[2] * a;
                sa += a;
              }
            aa = sa / (uint32_t)(b * b);
            ar = sa ? sr / sa : 0;
            ag = sa ? sg / sa : 0;
            ab = sa ? sb / sa : 0;
            if (aa < 8) v = 0xFF00FFu; /* chave: nao desenha */
            else {
              if (ar == 255 && ag == 0 && ab == 255) ab = 254;
              v = (ar << 16) | (ag << 8) | ab | ((255u - aa) << 24);
            }
            for (y = by; y < by + b; y++)
              for (x = bx; x < bx + b; x++) m[(size_t)y * D + x] = v;
          }
      }
    }
  }
#endif
  if (box) k_free(box);
}

static WINAPI void w_glTexImage2D(unsigned target, int level, int ifmt, int w, int h, int border, unsigned fmt,
                                  unsigned type, const void* px) {
  struct octx* c = cur();
  struct otex* t;
  (void)ifmt; (void)border;
  if (!c || target != W_GL_TEXTURE_2D || level != 0 || w <= 0 || h <= 0) return;
  t = tex_find(c, c->bound, 1);
  if (!t) return;
  if (t->w != w || t->h != h || !t->rgba) {
    k_free(t->rgba);
    t->rgba = (uint8_t*)k_malloc((unsigned)(w * h * 4));
    if (!t->rgba) return;
    t->w = w;
    t->h = h;
  }
  if (!px) memset(t->rgba, 0, (size_t)w * h * 4);
  else if (!to_rgba((const uint8_t*)px, w, h, fmt, type, c->unpack_align, c->unpack_row, t->rgba)) {
    wlogx("opengl: glTexImage2D formato/tipo nao suportado ", (uint64_t)fmt << 32 | type);
    memset(t->rgba, 255, (size_t)w * h * 4);
  }
  upload(t);
}
/* para a glu32 (oglu.c): gluBuild2DMipmaps */
void ogl_tex_image(int w, int h, unsigned fmt, unsigned type, const void* px) {
  w_glTexImage2D(W_GL_TEXTURE_2D, 0, 4, w, h, 0, fmt, type, px);
}

static WINAPI void w_glTexImage1D(unsigned target, int level, int ifmt, int w, int border, unsigned fmt,
                                  unsigned type, const void* px) {
  (void)target; (void)level; (void)ifmt; (void)w; (void)border; (void)fmt; (void)type; (void)px;
  ogl_falta("glTexImage1D");
}
static WINAPI void w_glTexSubImage2D(unsigned target, int level, int xo, int yo, int w, int h, unsigned fmt,
                                     unsigned type, const void* px) {
  struct octx* c = cur();
  struct otex* t;
  uint8_t* tmp;
  int y;
  if (!c || target != W_GL_TEXTURE_2D || level != 0 || !px) return;
  t = tex_find(c, c->bound, 0);
  if (!t || !t->rgba || xo < 0 || yo < 0 || xo + w > t->w || yo + h > t->h) return;
  tmp = (uint8_t*)k_malloc((unsigned)(w * h * 4));
  if (!tmp) return;
  if (to_rgba((const uint8_t*)px, w, h, fmt, type, c->unpack_align, c->unpack_row, tmp)) {
    for (y = 0; y < h; y++) memcpy(t->rgba + ((size_t)(yo + y) * t->w + xo) * 4, tmp + (size_t)y * w * 4, (size_t)w * 4);
    upload(t);
  }
  k_free(tmp);
}
static WINAPI void w_glCopyTexImage2D(unsigned target, int level, unsigned ifmt, int x, int y, int w, int h,
                                      int border) {
  (void)target; (void)level; (void)ifmt; (void)x; (void)y; (void)w; (void)h; (void)border;
  ogl_falta("glCopyTexImage2D");
}
static WINAPI void w_glCopyTexSubImage2D(unsigned target, int level, int xo, int yo, int x, int y, int w, int h) {
  (void)target; (void)level; (void)xo; (void)yo; (void)x; (void)y; (void)w; (void)h;
  ogl_falta("glCopyTexSubImage2D");
}
static WINAPI void w_glGetTexLevelParameteriv(unsigned target, int level, unsigned pname, int* v) {
  struct octx* c = cur();
  struct otex* t = c ? tex_find(c, c->bound, 0) : 0;
  (void)target; (void)level;
  if (!v) return;
  v[0] = 0;
  if (t && pname == W_GL_TEXTURE_WIDTH) v[0] = t->w;
  if (t && pname == W_GL_TEXTURE_HEIGHT) v[0] = t->h;
}
static WINAPI void w_glPixelStorei(unsigned p, int v) {
  struct octx* c = cur();
  if (!c) return;
  if (p == W_GL_UNPACK_ALIGNMENT) c->unpack_align = v;
  else if (p == W_GL_UNPACK_ROW_LENGTH) c->unpack_row = v;
  else if (p == W_GL_PACK_ALIGNMENT) c->pack_align = v;
}
static WINAPI void w_glPixelStoref(unsigned p, float v) { w_glPixelStorei(p, (int)v); }
static WINAPI void w_glTexParameteri(unsigned t, unsigned p, int v) { glTexParameteri((GLint)t, (GLint)p, v); }
static WINAPI void w_glTexParameterf(unsigned t, unsigned p, float v) { glTexParameteri((GLint)t, (GLint)p, (int)v); }
static WINAPI void w_glTexParameteriv(unsigned t, unsigned p, const int* v) {
  if (v) glTexParameteri((GLint)t, (GLint)p, v[0]);
}
static WINAPI void w_glTexParameterfv(unsigned t, unsigned p, const float* v) {
  if (v) glTexParameteri((GLint)t, (GLint)p, (int)v[0]);
}
static WINAPI void w_glTexEnvi(unsigned t, unsigned p, int v) { glTexEnvi((GLint)t, (GLint)p, v); }
static WINAPI void w_glTexEnvf(unsigned t, unsigned p, float v) { glTexEnvi((GLint)t, (GLint)p, (int)v); }
static WINAPI void w_glTexEnviv(unsigned t, unsigned p, const int* v) { (void)t; (void)p; (void)v; }
static WINAPI void w_glTexEnvfv(unsigned t, unsigned p, const float* v) { (void)t; (void)p; (void)v; }

/* glReadPixels: so RGB/RGBA de 8 bits (capturas de tela) */
static WINAPI void w_glReadPixels(int x, int y, int w, int h, unsigned fmt, unsigned type, void* out) {
  struct octx* c = cur();
  int i, j, bpp = fmt == W_GL_RGBA || fmt == W_GL_BGRA ? 4 : 3;
  size_t stride;
  if (!c || !c->ready || !out || type != W_GL_UBYTE) return;
  stride = (size_t)w * bpp;
  if (c->pack_align > 1) stride = (stride + c->pack_align - 1) / c->pack_align * c->pack_align;
  for (j = 0; j < h; j++) {
    int sy = c->zb->ysize - 1 - (y + j); /* o GL conta de baixo */
    uint8_t* d = (uint8_t*)out + stride * j;
    for (i = 0; i < w; i++, d += bpp) {
      int sx = x + i;
      uint32_t p = 0;
      if (sx >= 0 && sx < c->zb->xsize && sy >= 0 && sy < c->zb->ysize) p = c->zb->pbuf[(size_t)sy * c->zb->xsize + sx];
      if (fmt == W_GL_BGRA || fmt == W_GL_BGR) { d[0] = (uint8_t)p; d[2] = (uint8_t)(p >> 16); }
      else { d[0] = (uint8_t)(p >> 16); d[2] = (uint8_t)p; }
      d[1] = (uint8_t)(p >> 8);
      if (bpp == 4) d[3] = 255;
    }
  }
}
static WINAPI void w_glDrawPixels(int w, int h, unsigned fmt, unsigned type, const void* px) {
  (void)w; (void)h; (void)fmt; (void)type; (void)px;
  ogl_falta("glDrawPixels");
}

/* ---------- vertex arrays (modo imediato por baixo) ---------- */

static int type_size(int t) {
  switch (t) {
    case W_GL_BYTE: case W_GL_UBYTE: return 1;
    case W_GL_SHORT: case W_GL_USHORT: return 2;
    case W_GL_DOUBLE: return 8;
  }
  return 4;
}
static float comp(const struct oarr* a, int i, int k, int norm) {
  const uint8_t* p = a->p + (size_t)i * (a->stride ? a->stride : a->size * type_size(a->type)) + k * type_size(a->type);
  switch (a->type) {
    case W_GL_FLOAT: return *(const float*)p;
    case W_GL_DOUBLE: return (float)*(const double*)p;
    case W_GL_UBYTE: return norm ? *p / 255.0f : *p;
    case W_GL_BYTE: return norm ? *(const signed char*)p / 127.0f : *(const signed char*)p;
    case W_GL_SHORT: return norm ? *(const short*)p / 32767.0f : *(const short*)p;
    case W_GL_USHORT: return norm ? *(const unsigned short*)p / 65535.0f : *(const unsigned short*)p;
    case W_GL_INT: return (float)*(const int*)p;
    case W_GL_UINT: return (float)*(const unsigned*)p;
  }
  return 0;
}
static void array_element(struct octx* c, int i) {
  if (c->ca.on && c->ca.p) {
    if (c->ca.size >= 4) glColor4f(comp(&c->ca, i, 0, 1), comp(&c->ca, i, 1, 1), comp(&c->ca, i, 2, 1), comp(&c->ca, i, 3, 1));
    else glColor3f(comp(&c->ca, i, 0, 1), comp(&c->ca, i, 1, 1), comp(&c->ca, i, 2, 1));
  }
  if (c->ta.on && c->ta.p) glTexCoord2f(comp(&c->ta, i, 0, 0), c->ta.size > 1 ? comp(&c->ta, i, 1, 0) : 0);
  if (c->na.on && c->na.p) glNormal3f(comp(&c->na, i, 0, 1), comp(&c->na, i, 1, 1), comp(&c->na, i, 2, 1));
  if (c->va.on && c->va.p) {
    if (c->va.size == 2) glVertex2f(comp(&c->va, i, 0, 0), comp(&c->va, i, 1, 0));
    else if (c->va.size == 4) glVertex4f(comp(&c->va, i, 0, 0), comp(&c->va, i, 1, 0), comp(&c->va, i, 2, 0), comp(&c->va, i, 3, 0));
    else glVertex3f(comp(&c->va, i, 0, 0), comp(&c->va, i, 1, 0), comp(&c->va, i, 2, 0));
  }
}
static struct oarr* arr_of(struct octx* c, unsigned a) {
  switch (a) {
    case W_GL_VERTEX_ARRAY: return &c->va;
    case W_GL_COLOR_ARRAY: return &c->ca;
    case W_GL_NORMAL_ARRAY: return &c->na;
    case W_GL_TEXCOORD_ARRAY: return &c->ta;
  }
  return 0;
}
static WINAPI void w_glEnableClientState(unsigned a) {
  struct octx* c = cur();
  struct oarr* r = c ? arr_of(c, a) : 0;
  if (r) r->on = 1;
}
static WINAPI void w_glDisableClientState(unsigned a) {
  struct octx* c = cur();
  struct oarr* r = c ? arr_of(c, a) : 0;
  if (r) r->on = 0;
}
static void set_arr(struct oarr* a, int size, unsigned type, int stride, const void* p) {
  a->size = size;
  a->type = (int)type;
  a->stride = stride;
  a->p = (const uint8_t*)p;
}
static WINAPI void w_glVertexPointer(int size, unsigned type, int stride, const void* p) {
  struct octx* c = cur();
  if (c) set_arr(&c->va, size, type, stride, p);
}
static WINAPI void w_glColorPointer(int size, unsigned type, int stride, const void* p) {
  struct octx* c = cur();
  if (c) set_arr(&c->ca, size, type, stride, p);
}
static WINAPI void w_glNormalPointer(unsigned type, int stride, const void* p) {
  struct octx* c = cur();
  if (c) set_arr(&c->na, 3, type, stride, p);
}
static WINAPI void w_glTexCoordPointer(int size, unsigned type, int stride, const void* p) {
  struct octx* c = cur();
  if (c) set_arr(&c->ta, size, type, stride, p);
}
static WINAPI void w_glArrayElement(int i) {
  struct octx* c = cur();
  if (c) array_element(c, i);
}
static WINAPI void w_glDrawArrays(unsigned mode, int first, int count) {
  struct octx* c = cur();
  int i;
  if (!c) return;
  glBegin((GLint)mode);
  for (i = 0; i < count; i++) array_element(c, first + i);
  glEnd();
}
static WINAPI void w_glDrawElements(unsigned mode, int count, unsigned type, const void* idx) {
  struct octx* c = cur();
  int i;
  if (!c || !idx) return;
  glBegin((GLint)mode);
  for (i = 0; i < count; i++) {
    int k = type == W_GL_UBYTE ? ((const uint8_t*)idx)[i]
          : type == W_GL_USHORT ? ((const unsigned short*)idx)[i] : (int)((const unsigned*)idx)[i];
    array_element(c, k);
  }
  glEnd();
}
static WINAPI void w_glInterleavedArrays(unsigned fmt, int stride, const void* p) {
  (void)fmt; (void)stride; (void)p;
  ogl_falta("glInterleavedArrays");
}

/* ---------- wglGetProcAddress e tabelas ---------- */

extern const struct wine_sym ogl_gen_syms[];
const struct wine_sym ogl_syms[];

static WINAPI void* wglGetProcAddress(const char* name) {
  const struct wine_sym* t;
  int k;
  if (!name) return 0;
  for (k = 0; k < 2; k++)
    for (t = k ? ogl_gen_syms : ogl_syms; t->name; t++)
      if (strcmp(t->name, name) == 0 && name[0] == 'g') return t->fn;
  /* extensoes (glActiveTextureARB...): nao tem; o programa usa o caminho do GL 1.1 */
  wlog("opengl: wglGetProcAddress sem: ", name);
  return 0;
}

#define S(n) {#n, (void*)n}
#define G(n) {#n, (void*)w_##n}
const struct wine_sym ogl_syms[] = {
    S(wglCreateContext), S(wglMakeCurrent), S(wglDeleteContext), S(wglGetCurrentContext), S(wglGetCurrentDC),
    S(wglShareLists), S(wglGetProcAddress), S(wglSwapLayerBuffers), S(wglCreateLayerContext), S(wglCopyContext),
    {"wglUseFontBitmapsA", (void*)wglUseFontBitmapsA}, {"wglUseFontBitmapsW", (void*)wglUseFontBitmapsA},
    {"wglUseFontOutlinesA", (void*)wglUseFontOutlinesA}, {"wglUseFontOutlinesW", (void*)wglUseFontOutlinesA},
    {"wglSwapBuffers", (void*)SwapBuffers}, {"wglChoosePixelFormat", (void*)ChoosePixelFormat},
    {"wglSetPixelFormat", (void*)SetPixelFormat}, {"wglGetPixelFormat", (void*)GetPixelFormat},
    {"wglDescribePixelFormat", (void*)DescribePixelFormat},
    S(SwapBuffers), S(ChoosePixelFormat), S(SetPixelFormat), S(GetPixelFormat), S(DescribePixelFormat),
    S(WindowFromDC),
    G(glGetString), G(glGetError), G(glGetIntegerv), G(glGetFloatv), G(glGetDoublev), G(glGetBooleanv),
    G(glEnable), G(glDisable), G(glIsEnabled), G(glFinish), G(glFlush), G(glHint), G(glViewport), G(glClear),
    G(glClearColor), G(glBlendFunc), G(glDepthMask), G(glPolygonMode), G(glPointSize), G(glLineWidth),
    G(glDepthFunc), G(glDepthRange), G(glAlphaFunc), G(glColorMask), G(glScissor), G(glFogf), G(glFogi),
    G(glFogfv), G(glFogiv), G(glClipPlane), G(glStencilFunc), G(glStencilOp), G(glStencilMask),
    G(glClearStencil), G(glReadBuffer), G(glDrawBuffer), G(glLightModelf), G(glLightModeli), G(glPushAttrib),
    G(glPopAttrib), G(glPushClientAttrib), G(glPopClientAttrib), G(glGenTextures), G(glBindTexture),
    G(glDeleteTextures), G(glIsTexture), G(glTexImage2D), G(glTexImage1D), G(glTexSubImage2D),
    G(glCopyTexImage2D), G(glCopyTexSubImage2D), G(glGetTexLevelParameteriv), G(glPixelStorei),
    G(glPixelStoref), G(glTexParameteri), G(glTexParameterf), G(glTexParameteriv), G(glTexParameterfv),
    G(glTexEnvi), G(glTexEnvf), G(glTexEnviv), G(glTexEnvfv), G(glReadPixels), G(glDrawPixels),
    G(glEnableClientState), G(glDisableClientState), G(glVertexPointer), G(glColorPointer), G(glNormalPointer),
    G(glTexCoordPointer), G(glArrayElement), G(glDrawArrays), G(glDrawElements), G(glInterleavedArrays),
    {0, 0}};
