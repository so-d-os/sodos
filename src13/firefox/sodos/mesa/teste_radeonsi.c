/*
 * teste_radeonsi.c - GPURSI.EXE: o radeonsi do Mesa 25 criando um contexto GL
 * na RX 570 pelo EGL surfaceless (etapa G3, src13/docs/GPU.md). Monta com
 * sodos/scripts/build-teste-radeonsi.sh, que liga o mesa_sodos_radeonsi.o
 * (MESA_DRIVER=radeonsi no build-mesa.sh).
 *
 * Precisa do WIN pelo WINGFX (AMDGFX.DLL com contextos e o BAR inteiro), como
 * o GPUACDRM. Cada passo vai para a tela e para D:\TEMP\GPURSI.TXT ANTES de
 * rodar: se a maquina travar, o ultimo passo do arquivo diz onde. Uma thread
 * avisa a cada 5 s quando um passo demora.
 *
 * 1. k_gpu: a placa com 3D (o mesmo teste do ac_drm_device_initialize);
 * 2. EGL surfaceless: o no /dev/dri/renderD128 dos ganchos (libdrm-0001 e
 *    mesa-0003), radeonsi_screen_create e o winsys amdgpu sobre o k_gpu;
 * 3. contexto GLES 3 sem superficie; o GL_RENDERER tem de ser o radeonsi;
 * 4. FBO 256x256 RGBA8: glClear e glReadPixels (a placa escreve, a CPU le);
 * 5. triangulo com shader (GLSL -> NIR -> codigo da placa) num VBO e
 *    glReadPixels de todos os pixels;
 * 6. 100 quadros de clear + triangulo: com glFinish em cada um e so no fim.
 *
 * GPURSI /V liga EGL_LOG_LEVEL=debug e AMD_DEBUG=info (o Mesa escreve no
 * stderr, so na tela).
 */
#define EGL_NO_X11 1
#define EGL_EGL_PROTOTYPES 0
#define GL_GLES_PROTOTYPES 0
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <so.h>

#ifndef GL_RGBA8
#define GL_RGBA8 0x8058
#endif
#ifndef EGL_PLATFORM_SURFACELESS_MESA
#define EGL_PLATFORM_SURFACELESS_MESA 0x31DD
#endif
#ifndef EGL_OPENGL_ES3_BIT_KHR
#define EGL_OPENGL_ES3_BIT_KHR 0x40
#endif
#ifndef EGL_DEVICE_EXT
#define EGL_DEVICE_EXT 0x322C
#endif
#ifndef EGL_DRM_RENDER_NODE_FILE_EXT
#define EGL_DRM_RENDER_NODE_FILE_EXT 0x3377
#endif

/* a unica porta do Mesa (build-mesa.sh localiza o resto) */
typedef void (*proc_t)(void);
extern proc_t sodos_mesa_eglGetProcAddress(const char *nome);

/* sem prototipos nos headers: as funcoes sao ponteiros com o mesmo nome */
#define FUNCOES(X) \
   X(PFNEGLGETPLATFORMDISPLAYEXTPROC, eglGetPlatformDisplayEXT) \
   X(PFNEGLGETDISPLAYPROC, eglGetDisplay) \
   X(PFNEGLINITIALIZEPROC, eglInitialize) \
   X(PFNEGLQUERYSTRINGPROC, eglQueryString) \
   X(PFNEGLGETERRORPROC, eglGetError) \
   X(PFNEGLBINDAPIPROC, eglBindAPI) \
   X(PFNEGLCHOOSECONFIGPROC, eglChooseConfig) \
   X(PFNEGLCREATECONTEXTPROC, eglCreateContext) \
   X(PFNEGLMAKECURRENTPROC, eglMakeCurrent) \
   X(PFNEGLDESTROYCONTEXTPROC, eglDestroyContext) \
   X(PFNEGLTERMINATEPROC, eglTerminate) \
   X(PFNEGLQUERYDISPLAYATTRIBEXTPROC, eglQueryDisplayAttribEXT) \
   X(PFNEGLQUERYDEVICESTRINGEXTPROC, eglQueryDeviceStringEXT) \
   X(PFNGLGETSTRINGPROC, glGetString) \
   X(PFNGLGETINTEGERVPROC, glGetIntegerv) \
   X(PFNGLGETERRORPROC, glGetError) \
   X(PFNGLGENFRAMEBUFFERSPROC, glGenFramebuffers) \
   X(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer) \
   X(PFNGLGENRENDERBUFFERSPROC, glGenRenderbuffers) \
   X(PFNGLBINDRENDERBUFFERPROC, glBindRenderbuffer) \
   X(PFNGLRENDERBUFFERSTORAGEPROC, glRenderbufferStorage) \
   X(PFNGLFRAMEBUFFERRENDERBUFFERPROC, glFramebufferRenderbuffer) \
   X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, glCheckFramebufferStatus) \
   X(PFNGLVIEWPORTPROC, glViewport) \
   X(PFNGLCLEARCOLORPROC, glClearColor) \
   X(PFNGLCLEARPROC, glClear) \
   X(PFNGLFINISHPROC, glFinish) \
   X(PFNGLREADPIXELSPROC, glReadPixels) \
   X(PFNGLCREATESHADERPROC, glCreateShader) \
   X(PFNGLSHADERSOURCEPROC, glShaderSource) \
   X(PFNGLCOMPILESHADERPROC, glCompileShader) \
   X(PFNGLGETSHADERIVPROC, glGetShaderiv) \
   X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog) \
   X(PFNGLCREATEPROGRAMPROC, glCreateProgram) \
   X(PFNGLATTACHSHADERPROC, glAttachShader) \
   X(PFNGLBINDATTRIBLOCATIONPROC, glBindAttribLocation) \
   X(PFNGLLINKPROGRAMPROC, glLinkProgram) \
   X(PFNGLGETPROGRAMIVPROC, glGetProgramiv) \
   X(PFNGLGETPROGRAMINFOLOGPROC, glGetProgramInfoLog) \
   X(PFNGLUSEPROGRAMPROC, glUseProgram) \
   X(PFNGLGETUNIFORMLOCATIONPROC, glGetUniformLocation) \
   X(PFNGLUNIFORM4FPROC, glUniform4f) \
   X(PFNGLGENBUFFERSPROC, glGenBuffers) \
   X(PFNGLBINDBUFFERPROC, glBindBuffer) \
   X(PFNGLBUFFERDATAPROC, glBufferData) \
   X(PFNGLVERTEXATTRIBPOINTERPROC, glVertexAttribPointer) \
   X(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray) \
   X(PFNGLDRAWARRAYSPROC, glDrawArrays)

#define DECLARA(t, n) static t n;
FUNCOES(DECLARA)

#define W 256
#define H 256

static int erros;
static FILE *logf;
static pthread_mutex_t trava_log = PTHREAD_MUTEX_INITIALIZER;

/* tudo vai para a tela e para D:\TEMP\GPURSI.TXT (a janela pode ficar escondida) */
static void diz(const char *fmt, ...)
{
   va_list ap;
   pthread_mutex_lock(&trava_log);
   va_start(ap, fmt);
   vprintf(fmt, ap);
   va_end(ap);
   fflush(stdout);
   if (logf) {
      va_start(ap, fmt);
      vfprintf(logf, fmt, ap);
      va_end(ap);
      fflush(logf);
   }
   pthread_mutex_unlock(&trava_log);
}
#define printf diz

static long long agora_ms(void)
{
   struct timespec ts;
   clock_gettime(CLOCK_MONOTONIC, &ts);
   return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* o passo e escrito antes de rodar; a vigia avisa se ele demora */
static const char *volatile passo_nome;
static volatile long long passo_ini;

static void passo(const char *nome)
{
   passo_ini = agora_ms();
   passo_nome = nome;
   printf("-> %s\n", nome);
}

static void passo_fim(void)
{
   long long ms = agora_ms() - passo_ini;
   passo_nome = NULL;
   if (ms >= 100)
      printf("   (%lld ms)\n", ms);
}

static void *vigia(void *arg)
{
   long long avisado = 0;
   (void)arg;
   for (;;) {
      struct timespec t = {1, 0};
      const char *n = passo_nome;
      long long ini = passo_ini, d;
      nanosleep(&t, NULL);
      if (!n || n != passo_nome || ini != passo_ini)
         continue;
      d = (agora_ms() - ini) / 1000;
      if (d >= 5 && d / 5 != avisado) {
         avisado = d / 5;
         printf("   ... ainda em \"%s\" (%lld s)\n", n, d);
      }
   }
   return NULL;
}

static void conf(const char *o_que, int ok)
{
   printf("  %-44s %s\n", o_que, ok ? "ok" : "ERRADO");
   if (!ok)
      erros++;
}

static void conf_gl(const char *o_que)
{
   GLenum e = glGetError();
   if (e != GL_NO_ERROR) {
      printf("  %-44s glGetError 0x%X ERRADO\n", o_que, e);
      erros++;
   }
}

static int perto(int a, int b)
{
   return a - b <= 1 && b - a <= 1;
}

static int carrega(void)
{
   int faltam = 0;
#define CARREGA(t, n)                                    \
   n = (t)sodos_mesa_eglGetProcAddress(#n);              \
   if (!n && strcmp(#n, "eglQueryDisplayAttribEXT") &&   \
       strcmp(#n, "eglQueryDeviceStringEXT") &&          \
       strcmp(#n, "eglGetPlatformDisplayEXT")) {         \
      printf("  o Mesa nao tem %s\n", #n);               \
      faltam++;                                          \
   }
   FUNCOES(CARREGA)
   return faltam == 0;
}

static GLuint shader(GLenum tipo, const char *fonte)
{
   GLuint s = glCreateShader(tipo);
   GLint ok = 0;
   char log[1024];
   glShaderSource(s, 1, &fonte, NULL);
   glCompileShader(s);
   glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
   if (!ok) {
      log[0] = 0;
      glGetShaderInfoLog(s, sizeof(log), NULL, log);
      printf("  shader %s: %s\n", tipo == GL_VERTEX_SHADER ? "de vertices" : "de pixels", log);
      erros++;
   }
   return s;
}

static void dicas(void)
{
   printf("  - o WIN tem de estar pelo WINGFX.BAT (AMDGFX.DLL com contextos, como o GPUACDRM);\n"
          "  - GPURSI /V mostra o log do EGL e do radeonsi (EGL_LOG_LEVEL=debug, AMD_DEBUG=info).\n");
}

int main(int argc, char **argv)
{
   static unsigned char px[W * H * 4];
   static const GLfloat tri[] = {-1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f};
   static const EGLint cfg_attr[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE,
                                     EGL_OPENGL_ES3_BIT_KHR, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
                                     EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
   static const EGLint ctx_attr[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
   struct k_gpu_info gi;
   pthread_t tv;
   EGLDisplay dpy = EGL_NO_DISPLAY;
   EGLConfig cfg = NULL;
   EGLContext ctx;
   EGLint maj = 0, min = 0, n = 0;
   GLuint fb, rb, vs, fs, prog, vbo;
   GLint ok = 0, ucor, maxtex = 0;
   const char *s, *ext;
   long long t0;
   int i, x, y, errados;

   if (argc > 1 && (!strcmp(argv[1], "/V") || !strcmp(argv[1], "/v") || !strcmp(argv[1], "-v"))) {
      setenv("EGL_LOG_LEVEL", "debug", 1);
      setenv("AMD_DEBUG", "info", 1);
   }
   logf = fopen("D:\\TEMP\\GPURSI.TXT", "w");
   printf("GPURSI: o radeonsi (Mesa 25) na RX 570 pelo EGL surfaceless (G3)\n");
   pthread_create(&tv, NULL, vigia, NULL);

   /* 1. a placa, antes do Mesa */
   memset(&gi, 0, sizeof(gi));
   if (k_gpu(KG_INFO, &gi) < 0) {
      printf("k_gpu: sem placa 3D agora\n");
      dicas();
      return 1;
   }
   printf("k_gpu: versao %u, VRAM %u MB (CPU %u MB), contextos livres %u, seq %u/%u\n", gi.versao, gi.vram_mb,
          gi.vram_cpu_mb, gi.ctx_livres, gi.seq_enviado, gi.seq_feito);
   conf("AMDGFX com contextos e o BAR inteiro",
        gi.versao >= 4 && gi.ctx_livres && gi.vram_cpu_mb >= gi.vram_mb);
   if (erros) {
      dicas();
      return 1;
   }
   if (!carrega()) {
      printf("GPURSI: o mesa_sodos_radeonsi.o esta incompleto\n");
      return 1;
   }

   /* 2. EGL */
   passo("eglGetPlatformDisplay(SURFACELESS_MESA)");
   if (eglGetPlatformDisplayEXT)
      dpy = eglGetPlatformDisplayEXT(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
   if (dpy == EGL_NO_DISPLAY)
      dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
   passo_fim();
   conf("display EGL", dpy != EGL_NO_DISPLAY);
   passo("eglInitialize (radeonsi_screen_create, winsys amdgpu, primeiros IBs)");
   if (!eglInitialize(dpy, &maj, &min)) {
      passo_fim();
      printf("eglInitialize falhou: erro EGL 0x%X\n", eglGetError());
      dicas();
      return 1;
   }
   passo_fim();
   printf("  EGL %d.%d, %s; APIs: %s\n", maj, min, eglQueryString(dpy, EGL_VENDOR),
          eglQueryString(dpy, EGL_CLIENT_APIS));
   ext = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
   if (ext && strstr(ext, "EGL_EXT_device_query") && eglQueryDisplayAttribEXT && eglQueryDeviceStringEXT) {
      EGLAttrib dev = 0;
      const char *no = NULL;
      if (eglQueryDisplayAttribEXT(dpy, EGL_DEVICE_EXT, &dev) && dev)
         no = eglQueryDeviceStringEXT((EGLDeviceEXT)dev, EGL_DRM_RENDER_NODE_FILE_EXT);
      printf("  aparelho EGL: %s\n", no ? no : "(sem render node: software)");
      conf("EGL no render node da placa", no && !strcmp(no, "/dev/dri/renderD128"));
   }

   /* 3. contexto GLES 3 sem superficie */
   conf("eglBindAPI(OPENGL_ES)", eglBindAPI(EGL_OPENGL_ES_API));
   if (!eglChooseConfig(dpy, cfg_attr, &cfg, 1, &n) || n < 1) {
      printf("  sem config RGBA8 com ES 3; segue sem config\n");
      cfg = NULL;
   }
   passo("eglCreateContext (GLES 3)");
   ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
   passo_fim();
   if (ctx == EGL_NO_CONTEXT) {
      printf("eglCreateContext falhou: erro EGL 0x%X\n", eglGetError());
      return 1;
   }
   passo("eglMakeCurrent (sem superficie)");
   conf("eglMakeCurrent", eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx));
   passo_fim();
   if (erros) {
      printf("GPURSI: %d ERRO(S) antes do GL\n", erros);
      return 1;
   }
   s = (const char *)glGetString(GL_RENDERER);
   printf("  GL_VENDOR   %s\n  GL_RENDERER %s\n  GL_VERSION  %s\n  GLSL        %s\n",
          (const char *)glGetString(GL_VENDOR), s ? s : "(nulo)", (const char *)glGetString(GL_VERSION),
          (const char *)glGetString(GL_SHADING_LANGUAGE_VERSION));
   glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxtex);
   printf("  textura maxima %d\n", maxtex);
   conf("GL_RENDERER e o radeonsi", s && strstr(s, "radeonsi"));

   /* 4. FBO + clear */
   glGenFramebuffers(1, &fb);
   glBindFramebuffer(GL_FRAMEBUFFER, fb);
   glGenRenderbuffers(1, &rb);
   glBindRenderbuffer(GL_RENDERBUFFER, rb);
   glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, W, H);
   glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
   conf("FBO 256x256 RGBA8 completo", glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
   glViewport(0, 0, W, H);
   conf_gl("FBO");
   passo("glClear + glFinish (primeiro trabalho do GL na placa)");
   glClearColor(0.25f, 0.5f, 0.75f, 1.0f);
   glClear(GL_COLOR_BUFFER_BIT);
   glFinish();
   passo_fim();
   passo("glReadPixels do clear");
   memset(px, 0, sizeof(px));
   glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
   passo_fim();
   conf_gl("clear + glReadPixels");
   errados = 0;
   for (i = 0; i < W * H; i++)
      if (!perto(px[i * 4], 64) || !perto(px[i * 4 + 1], 128) || !perto(px[i * 4 + 2], 191) || px[i * 4 + 3] != 255)
         errados++;
   printf("  pixel (0,0) = %d %d %d %d (esperado 64 128 191 255)\n", px[0], px[1], px[2], px[3]);
   printf("  %d de %d pixels diferentes\n", errados, W * H);
   conf("clear certo em todos os pixels", errados == 0);

   /* 5. triangulo com shader */
   passo("compilar e ligar os shaders (GLSL -> NIR -> placa)");
   vs = shader(GL_VERTEX_SHADER, "attribute vec2 p;\nvoid main() { gl_Position = vec4(p, 0.0, 1.0); }\n");
   fs = shader(GL_FRAGMENT_SHADER, "precision mediump float;\nuniform vec4 c;\nvoid main() { gl_FragColor = c; }\n");
   prog = glCreateProgram();
   glAttachShader(prog, vs);
   glAttachShader(prog, fs);
   glBindAttribLocation(prog, 0, "p");
   glLinkProgram(prog);
   glGetProgramiv(prog, GL_LINK_STATUS, &ok);
   passo_fim();
   if (!ok) {
      char log[1024];
      log[0] = 0;
      glGetProgramInfoLog(prog, sizeof(log), NULL, log);
      printf("  link: %s\n", log);
   }
   conf("programa ligado", ok);
   glUseProgram(prog);
   ucor = glGetUniformLocation(prog, "c");
   glUniform4f(ucor, 1.0f, 0.5f, 0.0f, 1.0f);
   glGenBuffers(1, &vbo);
   glBindBuffer(GL_ARRAY_BUFFER, vbo);
   glBufferData(GL_ARRAY_BUFFER, sizeof(tri), tri, GL_STATIC_DRAW);
   glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
   glEnableVertexAttribArray(0);
   conf_gl("programa + VBO");
   passo("glDrawArrays + glFinish (shaders rodando na placa)");
   glClear(GL_COLOR_BUFFER_BIT);
   glDrawArrays(GL_TRIANGLES, 0, 3);
   glFinish();
   passo_fim();
   passo("glReadPixels do triangulo");
   memset(px, 0, sizeof(px));
   glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
   passo_fim();
   conf_gl("triangulo + glReadPixels");
   /* metade de baixo/esquerda: x + y < 0 em NDC; a diagonal fica de fora */
   errados = 0;
   for (y = 0; y < H; y++)
      for (x = 0; x < W; x++) {
         unsigned char *p = px + (y * W + x) * 4;
         float d = ((x + 0.5f) / W * 2 - 1) + ((y + 0.5f) / H * 2 - 1);
         if (d > -2.0f / W && d < 2.0f / W)
            continue;
         if (d < 0 ? !(p[0] == 255 && perto(p[1], 128) && p[2] == 0 && p[3] == 255)
                   : !(perto(p[0], 64) && perto(p[1], 128) && perto(p[2], 191) && p[3] == 255))
            errados++;
      }
   printf("  pixel (10,10) = %d %d %d %d (esperado 255 128 0 255)\n", px[(10 * W + 10) * 4],
          px[(10 * W + 10) * 4 + 1], px[(10 * W + 10) * 4 + 2], px[(10 * W + 10) * 4 + 3]);
   printf("  pixel (245,245) = %d %d %d %d (esperado o clear)\n", px[(245 * W + 245) * 4],
          px[(245 * W + 245) * 4 + 1], px[(245 * W + 245) * 4 + 2], px[(245 * W + 245) * 4 + 3]);
   printf("  %d pixels fora do lugar\n", errados);
   conf("triangulo certo", errados == 0);

   /* 6. tempo */
   passo("100 quadros com glFinish em cada um");
   t0 = agora_ms();
   for (i = 0; i < 100; i++) {
      glClear(GL_COLOR_BUFFER_BIT);
      glDrawArrays(GL_TRIANGLES, 0, 3);
      glFinish();
   }
   printf("  %.2f ms por quadro (ida e volta)\n", (agora_ms() - t0) / 100.0);
   passo_fim();
   passo("100 quadros e um glFinish no fim");
   t0 = agora_ms();
   for (i = 0; i < 100; i++) {
      glClear(GL_COLOR_BUFFER_BIT);
      glDrawArrays(GL_TRIANGLES, 0, 3);
   }
   glFinish();
   printf("  %.2f ms por quadro (enfileirado)\n", (agora_ms() - t0) / 100.0);
   passo_fim();
   conf_gl("quadros");

   /* desfaz */
   passo("eglTerminate");
   eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
   eglDestroyContext(dpy, ctx);
   eglTerminate(dpy);
   passo_fim();
   printf(erros ? "GPURSI: %d ERRO(S)\n" : "GPURSI: TUDO CERTO\n", erros);
   if (logf)
      fclose(logf);
   return erros ? 1 : 0;
}
