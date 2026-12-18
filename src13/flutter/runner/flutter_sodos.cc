// flutter_sodos.cc - FLUTTER.EXE: roda um app Flutter (AOT) numa janela do WIN.
//
//   FLUTTER.EXE [/SW] [/V] [pasta]     (/V: as mensagens dos canais no log)
//
// Desenha pela placa (GLES 3 do radeonsi, F5) quando o WIN esta com ela
// (WINGFX); sem a placa, /SW ou SET FLUTTER_GL=0, pela CPU (Skia).
//
// A pasta (padrao: a atual) tem app.so (FLUTC.BAT) e flutter_assets\; o
// icudtl.dat vem dela ou de D:\FLUTTER\BIN. O log (print do Dart, erros) vai
// para <pasta>\FLUTTER.LOG.
//
// Como funciona:
//  - Com a placa, a Skia desenha num FBO e o quadro volta por PBO, lido por
//    uma thread propria (gl_present_pbo, leitor_thread). Por software o
//    quadro chega na thread de raster (present), em BGRA. Nos dois, a thread
//    principal copia para a janela com k_gui_pixels (RGBA) e k_gui_present.
//  - Vsync: uma thread propria a 60 Hz (vsync_thread); o do engine perdia
//    batidas no SODOS.
//  - A thread principal e a "plataforma" do engine (task runner proprio): ela
//    roda as tarefas da plataforma, as mensagens dos canais e os eventos do
//    WIN, no mesmo laco, como o nsAppShell do Firefox (k_gui_event sem espera
//    e uma espera curta na condicao).
//  - Mouse: GUI_EV_DOWN/UP/DRAG/WHEEL e GUI_EV_MOVE (k_gui_hover) viram
//    FlutterPointerEvent. Teclado: cada GUI_EV_KEY vira apertar e soltar
//    (FlutterEngineSendKeyEvent), com os modificadores em volta; o texto dos
//    campos (TextField) vai pelo canal flutter/textinput.
//  - Canais: flutter/platform (area de transferencia, SystemNavigator.pop),
//    flutter/textinput e flutter/mousecursor (forma da seta). Os canais dos
//    plugins (url_launcher, file_selector) e o ambiente do Dart ficam no
//    plugins_sodos.cc (F6).
//
// Rodar pelo "command" ou pelo WIN, nunca pela API do SODOS (ela roda a linha
// dentro do laco do WIN e uma espera aqui congela o desktop).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "flutter/shell/platform/embedder/embedder.h"

extern "C" {
int k_gui_open(const char* title);
void k_gui_size(int* w, int* h);
void k_gui_pixels(int x, int y, int w, int h, const void* rgba, int stride);
void k_gui_present(void);
int k_gui_event(int* ev, int timeout_ms);
int k_gui_clip(int on);
void k_clip_set(const char* s, int n);
int k_clip_get(char* out, int max);
void* k_dl_sym(int handle, const char* name, const void* caller);
}

// ---------------------------------------------------------------- saida
// O X (ou o fim do main) nao terminava o processo: o engine desligava
// ("Shutdown: kSuccess"), mas sobravam threads (do Dart, de E/S) e o exit do
// main so encerra a thread que o chama; a janela ficava na tela, parada. O
// runner guarda o proprio pid (k_getpid) e se encerra com o k_kill, como o
// comando kill. Os dois pelo k_dl_sym: um kernel sem eles deixa como era.
static unsigned meu_pid() {
  typedef unsigned (*Pid)(void);
  Pid pid = (Pid)k_dl_sym(0, "k_getpid", 0);
  return pid ? pid() : 0;
}

static unsigned g_pid = 0;

[[noreturn]] static void encerra_processo(const char* motivo);

#define GUI_EV_DOWN 1
#define GUI_EV_KEY 2
#define GUI_EV_CLOSE 3
#define GUI_EV_UP 4
#define GUI_EV_DRAG 5
#define GUI_EV_WHEEL 6
#define GUI_EV_MOVE 8
#define GUI_EV_RESIZE 9

#define GUI_KEY_UP 0x101
#define GUI_KEY_DOWN 0x102
#define GUI_KEY_LEFT 0x103
#define GUI_KEY_RIGHT 0x104
#define GUI_KEY_PGUP 0x105
#define GUI_KEY_PGDN 0x106
#define GUI_KEY_HOME 0x107
#define GUI_KEY_END 0x108
#define GUI_KEY_DEL 0x109
#define GUI_KEY_F1 0x111
#define GUI_KEY_F12 0x11C
#define GUI_KEY_CTRL 0x140
#define GUI_MOD_SHIFT 1
#define GUI_MOD_CTRL 2
#define GUI_MOD_ALT 4

#define SETA_NORMAL 0
#define SETA_HORIZ 1
#define SETA_VERT 2
#define SETA_NOSE 3
#define SETA_NESO 4
#define SETA_MOVER 5
#define SETA_TEXTO 6

// ---------------------------------------------------------------- log

static FILE* g_log = nullptr;
static std::mutex g_log_mu;

static void diz(const char* fmt, ...) {
  std::lock_guard<std::mutex> lk(g_log_mu);
  va_list ap;
  va_start(ap, fmt);
  std::vprintf(fmt, ap);
  va_end(ap);
  std::fflush(stdout);
  if (g_log) {
    va_start(ap, fmt);
    std::vfprintf(g_log, fmt, ap);
    va_end(ap);
    std::fflush(g_log);
  }
}

[[noreturn]] static void encerra_processo(const char* motivo) {
  typedef int (*Mata)(unsigned, int);
  Mata mata = (Mata)k_dl_sym(0, "k_kill", 0);
  diz("%s: encerrando o processo (pid %u)\n", motivo, g_pid);
  {
    std::lock_guard<std::mutex> lk(g_log_mu);
    std::fflush(stdout);
    if (g_log) std::fclose(g_log);
    g_log = nullptr;
  }
  if (g_pid && mata) mata(g_pid, 0);
  std::_Exit(0);
  for (;;) std::this_thread::sleep_for(std::chrono::seconds(1));  // o _Exit daqui nao e noreturn
}

static const char* nome(FlutterEngineResult r) {
  switch (r) {
    case kSuccess: return "kSuccess";
    case kInvalidLibraryVersion: return "kInvalidLibraryVersion";
    case kInvalidArguments: return "kInvalidArguments";
    case kInternalInconsistency: return "kInternalInconsistency";
  }
  return "?";
}

static void log_dart(const char* tag, const char* msg, void*) {
  diz("[%s] %s\n", tag ? tag : "", msg);
}

static bool existe(const std::string& p) {
  FILE* f = std::fopen(p.c_str(), "rb");
  if (!f) return false;
  std::fclose(f);
  return true;
}

// ---------------------------------------------------------------- UTF-8/16

static std::u16string utf8_16(const std::string& s) {
  std::u16string o;
  size_t i = 0;
  while (i < s.size()) {
    uint32_t c = (uint8_t)s[i];
    int n = 0;
    if (c < 0x80) n = 0;
    else if ((c & 0xE0) == 0xC0) { c &= 0x1F; n = 1; }
    else if ((c & 0xF0) == 0xE0) { c &= 0x0F; n = 2; }
    else if ((c & 0xF8) == 0xF0) { c &= 0x07; n = 3; }
    else { c = 0xFFFD; }
    i++;
    for (int k = 0; k < n && i < s.size(); k++, i++) c = (c << 6) | ((uint8_t)s[i] & 0x3F);
    if (c >= 0x10000) {
      c -= 0x10000;
      o.push_back(char16_t(0xD800 + (c >> 10)));
      o.push_back(char16_t(0xDC00 + (c & 0x3FF)));
    } else {
      o.push_back(char16_t(c));
    }
  }
  return o;
}

static void put_utf8(std::string& o, uint32_t c) {
  if (c < 0x80) {
    o.push_back(char(c));
  } else if (c < 0x800) {
    o.push_back(char(0xC0 | (c >> 6)));
    o.push_back(char(0x80 | (c & 0x3F)));
  } else if (c < 0x10000) {
    o.push_back(char(0xE0 | (c >> 12)));
    o.push_back(char(0x80 | ((c >> 6) & 0x3F)));
    o.push_back(char(0x80 | (c & 0x3F)));
  } else {
    o.push_back(char(0xF0 | (c >> 18)));
    o.push_back(char(0x80 | ((c >> 12) & 0x3F)));
    o.push_back(char(0x80 | ((c >> 6) & 0x3F)));
    o.push_back(char(0x80 | (c & 0x3F)));
  }
}

static std::string utf16_8(const std::u16string& s) {
  std::string o;
  for (size_t i = 0; i < s.size(); i++) {
    uint32_t c = s[i];
    if (c >= 0xD800 && c < 0xDC00 && i + 1 < s.size() && s[i + 1] >= 0xDC00 &&
        s[i + 1] < 0xE000) {
      c = 0x10000 + ((c - 0xD800) << 10) + (s[i + 1] - 0xDC00);
      i++;
    }
    put_utf8(o, c);
  }
  return o;
}

// ---------------------------------------------------------------- JSON
// So o necessario para os canais JSON do framework (flutter/platform,
// flutter/textinput): objetos, listas, textos, numeros, true/false/null.

struct Json {
  enum Tipo { Nulo, Bool, Num, Txt, Lista, Obj } t = Nulo;
  bool b = false;
  double n = 0;
  std::string s;
  std::vector<Json> a;
  std::vector<std::pair<std::string, Json>> o;
  const Json* get(const char* k) const {
    for (auto& kv : o)
      if (kv.first == k) return &kv.second;
    return nullptr;
  }
  const Json* at(size_t i) const { return i < a.size() ? &a[i] : nullptr; }
  std::string str(const char* k, const char* def = "") const {
    const Json* j = get(k);
    return j && j->t == Txt ? j->s : std::string(def);
  }
  int num(const char* k, int def) const {
    const Json* j = get(k);
    return j && j->t == Num ? (int)j->n : def;
  }
};

struct JsonLe {
  const char* p;
  const char* e;
  void ws() {
    while (p < e && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) p++;
  }
  bool hex4(uint32_t* v) {
    if (e - p < 4) return false;
    *v = 0;
    for (int i = 0; i < 4; i++) {
      char c = *p++;
      *v <<= 4;
      if (c >= '0' && c <= '9') *v |= c - '0';
      else if (c >= 'a' && c <= 'f') *v |= c - 'a' + 10;
      else if (c >= 'A' && c <= 'F') *v |= c - 'A' + 10;
      else return false;
    }
    return true;
  }
  bool texto(std::string* out) {
    if (p >= e || *p != '"') return false;
    p++;
    while (p < e && *p != '"') {
      char c = *p++;
      if (c != '\\') {
        out->push_back(c);
        continue;
      }
      if (p >= e) return false;
      c = *p++;
      switch (c) {
        case 'n': out->push_back('\n'); break;
        case 't': out->push_back('\t'); break;
        case 'r': out->push_back('\r'); break;
        case 'b': out->push_back('\b'); break;
        case 'f': out->push_back('\f'); break;
        case 'u': {
          uint32_t v;
          if (!hex4(&v)) return false;
          if (v >= 0xD800 && v < 0xDC00 && e - p >= 6 && p[0] == '\\' && p[1] == 'u') {
            p += 2;
            uint32_t lo;
            if (!hex4(&lo)) return false;
            v = 0x10000 + ((v - 0xD800) << 10) + (lo - 0xDC00);
          }
          put_utf8(*out, v);
          break;
        }
        default: out->push_back(c); break;
      }
    }
    if (p >= e) return false;
    p++;
    return true;
  }
  bool valor(Json* j) {
    ws();
    if (p >= e) return false;
    char c = *p;
    if (c == '{') {
      j->t = Json::Obj;
      p++;
      ws();
      if (p < e && *p == '}') { p++; return true; }
      for (;;) {
        ws();
        std::string k;
        if (!texto(&k)) return false;
        ws();
        if (p >= e || *p != ':') return false;
        p++;
        Json v;
        if (!valor(&v)) return false;
        j->o.emplace_back(std::move(k), std::move(v));
        ws();
        if (p < e && *p == ',') { p++; continue; }
        if (p < e && *p == '}') { p++; return true; }
        return false;
      }
    }
    if (c == '[') {
      j->t = Json::Lista;
      p++;
      ws();
      if (p < e && *p == ']') { p++; return true; }
      for (;;) {
        Json v;
        if (!valor(&v)) return false;
        j->a.push_back(std::move(v));
        ws();
        if (p < e && *p == ',') { p++; continue; }
        if (p < e && *p == ']') { p++; return true; }
        return false;
      }
    }
    if (c == '"') {
      j->t = Json::Txt;
      return texto(&j->s);
    }
    if (e - p >= 4 && !std::strncmp(p, "true", 4)) { j->t = Json::Bool; j->b = true; p += 4; return true; }
    if (e - p >= 5 && !std::strncmp(p, "false", 5)) { j->t = Json::Bool; p += 5; return true; }
    if (e - p >= 4 && !std::strncmp(p, "null", 4)) { p += 4; return true; }
    std::string num;
    while (p < e && (std::strchr("+-.eE", *p) || (*p >= '0' && *p <= '9'))) num.push_back(*p++);
    if (num.empty()) return false;
    j->t = Json::Num;
    j->n = std::strtod(num.c_str(), nullptr);
    return true;
  }
};

static bool json_le(const uint8_t* d, size_t n, Json* out) {
  JsonLe l{(const char*)d, (const char*)d + n};
  return l.valor(out);
}

static std::string json_txt(const std::string& s) {
  std::string o = "\"";
  for (unsigned char c : s) {
    if (c == '"' || c == '\\') {
      o.push_back('\\');
      o.push_back(char(c));
    } else if (c < 0x20) {
      char b[8];
      std::snprintf(b, sizeof(b), "\\u%04x", c);
      o += b;
    } else {
      o.push_back(char(c));
    }
  }
  return o + "\"";
}

// ---------------------------------------------------------------- estado

static FLUTTER_API_SYMBOL(FlutterEngine) g_engine = nullptr;
static std::thread::id g_principal;
static std::atomic<bool> g_sair{false};

// Tarefas da plataforma (thread principal).
struct Tarefa {
  uint64_t quando;
  uint64_t seq;
  FlutterTask t;
  bool operator>(const Tarefa& o) const {
    return quando != o.quando ? quando > o.quando : seq > o.seq;
  }
};
static std::mutex g_mu;
static std::condition_variable g_cv;
static std::priority_queue<Tarefa, std::vector<Tarefa>, std::greater<Tarefa>> g_tarefas;
static uint64_t g_seq = 0;

// Quadro pronto (da thread de raster), ja em RGBA.
static std::vector<uint8_t> g_quadro;
static int g_qw = 0, g_qh = 0;
static bool g_novo = false;
static int g_quadros = 0;

static bool na_principal(void*) { return std::this_thread::get_id() == g_principal; }

static void posta_tarefa(FlutterTask t, uint64_t quando, void*) {
  {
    std::lock_guard<std::mutex> lk(g_mu);
    g_tarefas.push(Tarefa{quando, g_seq++, t});
  }
  g_cv.notify_one();
}

static void mede(double ms);

static bool present(void*, const void* allocation, size_t row_bytes, size_t height) {
  auto t0 = std::chrono::steady_clock::now();
  size_t w = row_bytes / 4;
  {
    std::lock_guard<std::mutex> lk(g_mu);
    g_quadro.resize(w * height * 4);
    const uint8_t* s = static_cast<const uint8_t*>(allocation);
    uint8_t* d = g_quadro.data();
    // O kN32 da Skia aqui e BGRA; a janela quer RGBA opaco.
    for (size_t i = 0, n = w * height; i < n; i++, s += 4, d += 4) {
      d[0] = s[2];
      d[1] = s[1];
      d[2] = s[0];
      d[3] = 255;
    }
    g_qw = (int)w;
    g_qh = (int)height;
    g_novo = true;
    if (++g_quadros == 1) diz("primeiro quadro: %zu x %zu\n", w, height);
  }
  g_cv.notify_one();
  mede(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
  return true;
}

// ---------------------------------------------------------------- GL (F5)
// GLES 3 pela placa (radeonsi da RX 570, Mesa ligado no EXE, docs/GPU.md):
// contexto EGL sem superficie, a Skia desenha num FBO nosso e o present le o
// quadro com glReadPixels para o mesmo caminho do software. Sem a placa (WIN
// sem o WINGFX, ou FLUTTER_GL=0) o eglInitialize falha e fica o software.

typedef void* EGLDisplay;
typedef void* EGLContext;
typedef void* EGLConfig;
typedef int32_t EGLint;
typedef unsigned GLenum;
typedef unsigned GLuint;
typedef int GLint;
typedef int GLsizei;
typedef intptr_t GLsizeiptr;
typedef intptr_t GLintptr;
typedef void* GLsync;

extern "C" void* sodos_mesa_eglGetProcAddress(const char* nome);

#define EGL_PLATFORM_SURFACELESS_MESA 0x31DD
#define EGL_OPENGL_ES_API 0x30A0
#define EGL_SURFACE_TYPE 0x3033
#define EGL_PBUFFER_BIT 0x0001
#define EGL_RENDERABLE_TYPE 0x3040
#define EGL_OPENGL_ES3_BIT 0x0040
#define EGL_RED_SIZE 0x3024
#define EGL_GREEN_SIZE 0x3023
#define EGL_BLUE_SIZE 0x3022
#define EGL_ALPHA_SIZE 0x3021
#define EGL_NONE 0x3038
#define EGL_CONTEXT_CLIENT_VERSION 0x3098
#define GL_FRAMEBUFFER 0x8D40
#define GL_RENDERBUFFER 0x8D41
#define GL_RGBA8 0x8058
#define GL_DEPTH24_STENCIL8 0x88F0
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_DEPTH_STENCIL_ATTACHMENT 0x821A
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_RGBA 0x1908
#define GL_UNSIGNED_BYTE 0x1401
#define GL_RENDERER 0x1F01
#define GL_VERSION 0x1F02
#define GL_PACK_ALIGNMENT 0x0D05
#define GL_PIXEL_PACK_BUFFER 0x88EB
#define GL_STREAM_READ 0x88E1
#define GL_MAP_READ_BIT 0x0001
#define GL_SYNC_GPU_COMMANDS_COMPLETE 0x9117
#define GL_SYNC_FLUSH_COMMANDS_BIT 0x0001
#define GL_TIMEOUT_EXPIRED 0x911B
#define GL_WAIT_FAILED 0x911D

static struct {
  EGLDisplay (*GetPlatformDisplayEXT)(unsigned, void*, const EGLint*);
  EGLDisplay (*GetDisplay)(void*);
  unsigned (*Initialize)(EGLDisplay, EGLint*, EGLint*);
  unsigned (*BindAPI)(unsigned);
  unsigned (*ChooseConfig)(EGLDisplay, const EGLint*, EGLConfig*, EGLint, EGLint*);
  EGLContext (*CreateContext)(EGLDisplay, EGLConfig, EGLContext, const EGLint*);
  unsigned (*MakeCurrent)(EGLDisplay, void*, void*, EGLContext);
  EGLint (*GetError)(void);
  const char* (*GetString)(GLenum);
  void (*GenFramebuffers)(GLsizei, GLuint*);
  void (*BindFramebuffer)(GLenum, GLuint);
  void (*DeleteFramebuffers)(GLsizei, const GLuint*);
  void (*GenRenderbuffers)(GLsizei, GLuint*);
  void (*BindRenderbuffer)(GLenum, GLuint);
  void (*DeleteRenderbuffers)(GLsizei, const GLuint*);
  void (*RenderbufferStorage)(GLenum, GLenum, GLsizei, GLsizei);
  void (*FramebufferRenderbuffer)(GLenum, GLenum, GLenum, GLuint);
  GLenum (*CheckFramebufferStatus)(GLenum);
  void (*PixelStorei)(GLenum, GLint);
  void (*ReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*);
  void (*GenBuffers)(GLsizei, GLuint*);
  void (*BindBuffer)(GLenum, GLuint);
  void (*BufferData)(GLenum, GLsizeiptr, const void*, GLenum);
  void* (*MapBufferRange)(GLenum, GLintptr, GLsizeiptr, unsigned);
  unsigned char (*UnmapBuffer)(GLenum);
  GLsync (*FenceSync)(GLenum, unsigned);
  GLenum (*ClientWaitSync)(GLsync, unsigned, uint64_t);
  void (*DeleteSync)(GLsync);
  void (*Flush)(void);
} egl;

static EGLDisplay g_dpy = nullptr;
static EGLContext g_ctx = nullptr;      // raster
static EGLContext g_ctx_res = nullptr;  // IO (texturas), compartilhado
static EGLContext g_ctx_ler = nullptr;  // thread leitora dos PBOs, compartilhado
static GLuint g_fbo = 0, g_rb_cor = 0, g_rb_ds = 0;
static int g_fbo_w = 0, g_fbo_h = 0;
static std::vector<uint8_t> g_lido;  // glReadPixels (de baixo para cima)
static std::string g_renderer;

static bool gl_inicia() {
#define PEGA(campo, nome) \
  *(void**)&egl.campo = sodos_mesa_eglGetProcAddress(nome);
  PEGA(GetPlatformDisplayEXT, "eglGetPlatformDisplayEXT");
  PEGA(GetDisplay, "eglGetDisplay");
  PEGA(Initialize, "eglInitialize");
  PEGA(BindAPI, "eglBindAPI");
  PEGA(ChooseConfig, "eglChooseConfig");
  PEGA(CreateContext, "eglCreateContext");
  PEGA(MakeCurrent, "eglMakeCurrent");
  PEGA(GetError, "eglGetError");
  PEGA(GetString, "glGetString");
  PEGA(GenFramebuffers, "glGenFramebuffers");
  PEGA(BindFramebuffer, "glBindFramebuffer");
  PEGA(DeleteFramebuffers, "glDeleteFramebuffers");
  PEGA(GenRenderbuffers, "glGenRenderbuffers");
  PEGA(BindRenderbuffer, "glBindRenderbuffer");
  PEGA(DeleteRenderbuffers, "glDeleteRenderbuffers");
  PEGA(RenderbufferStorage, "glRenderbufferStorage");
  PEGA(FramebufferRenderbuffer, "glFramebufferRenderbuffer");
  PEGA(CheckFramebufferStatus, "glCheckFramebufferStatus");
  PEGA(PixelStorei, "glPixelStorei");
  PEGA(ReadPixels, "glReadPixels");
  PEGA(GenBuffers, "glGenBuffers");
  PEGA(BindBuffer, "glBindBuffer");
  PEGA(BufferData, "glBufferData");
  PEGA(MapBufferRange, "glMapBufferRange");
  PEGA(UnmapBuffer, "glUnmapBuffer");
  PEGA(FenceSync, "glFenceSync");
  PEGA(ClientWaitSync, "glClientWaitSync");
  PEGA(DeleteSync, "glDeleteSync");
  PEGA(Flush, "glFlush");
#undef PEGA
  if (!egl.Initialize || !egl.CreateContext || !egl.ReadPixels) {
    diz("GL: o Mesa do EXE nao tem as funcoes do EGL\n");
    return false;
  }
  if (egl.GetPlatformDisplayEXT)
    g_dpy = egl.GetPlatformDisplayEXT(EGL_PLATFORM_SURFACELESS_MESA, nullptr, nullptr);
  if (!g_dpy && egl.GetDisplay) g_dpy = egl.GetDisplay(nullptr);
  EGLint maj = 0, min = 0;
  if (!g_dpy || !egl.Initialize(g_dpy, &maj, &min)) {
    diz("GL: eglInitialize falhou (0x%x): sem a placa 3D (WIN pelo WINGFX?)\n",
        egl.GetError ? egl.GetError() : 0);
    return false;
  }
  egl.BindAPI(EGL_OPENGL_ES_API);
  static const EGLint cfg_attr[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE,
                                    EGL_OPENGL_ES3_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
                                    EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
  static const EGLint ctx_attr[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
  EGLConfig cfg = nullptr;
  EGLint n = 0;
  if (!egl.ChooseConfig(g_dpy, cfg_attr, &cfg, 1, &n) || n < 1) cfg = nullptr;
  g_ctx = egl.CreateContext(g_dpy, cfg, nullptr, ctx_attr);
  g_ctx_res = g_ctx ? egl.CreateContext(g_dpy, cfg, g_ctx, ctx_attr) : nullptr;
  g_ctx_ler = g_ctx ? egl.CreateContext(g_dpy, cfg, g_ctx, ctx_attr) : nullptr;
  if (!g_ctx || !g_ctx_res) {
    diz("GL: eglCreateContext falhou (0x%x)\n", egl.GetError());
    return false;
  }
  if (!egl.MakeCurrent(g_dpy, nullptr, nullptr, g_ctx)) {
    diz("GL: eglMakeCurrent falhou (0x%x)\n", egl.GetError());
    return false;
  }
  const char* r = egl.GetString(GL_RENDERER);
  const char* v = egl.GetString(GL_VERSION);
  g_renderer = r ? r : "?";
  diz("GL: EGL %d.%d, %s (%s)\n", maj, min, g_renderer.c_str(), v ? v : "?");
  egl.MakeCurrent(g_dpy, nullptr, nullptr, nullptr);
  // So vale a placa: no llvmpipe o software da Skia e melhor (como no Firefox).
  if (g_renderer.find("llvmpipe") != std::string::npos ||
      g_renderer.find("softpipe") != std::string::npos) {
    diz("GL: renderer de software, fica o software da Skia\n");
    return false;
  }
  return true;
}

static bool gl_current(void*) { return egl.MakeCurrent(g_dpy, nullptr, nullptr, g_ctx); }
static bool gl_clear(void*) { return egl.MakeCurrent(g_dpy, nullptr, nullptr, nullptr); }
static bool gl_res_current(void*) { return egl.MakeCurrent(g_dpy, nullptr, nullptr, g_ctx_res); }
static void* gl_proc(void*, const char* nome) { return sodos_mesa_eglGetProcAddress(nome); }

// FBO do tamanho do quadro (refeito quando a janela muda), com profundidade e
// stencil (a Skia usa o stencil nos caminhos).
static uint32_t gl_fbo(void*, const FlutterFrameInfo* info) {
  int w = (int)info->size.width, h = (int)info->size.height;
  if (w < 1) w = 1;
  if (h < 1) h = 1;
  if (g_fbo && w == g_fbo_w && h == g_fbo_h) return g_fbo;
  if (!g_fbo) {
    egl.GenFramebuffers(1, &g_fbo);
    egl.GenRenderbuffers(1, &g_rb_cor);
    egl.GenRenderbuffers(1, &g_rb_ds);
  }
  egl.BindRenderbuffer(GL_RENDERBUFFER, g_rb_cor);
  egl.RenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, w, h);
  egl.BindRenderbuffer(GL_RENDERBUFFER, g_rb_ds);
  egl.RenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, w, h);
  egl.BindFramebuffer(GL_FRAMEBUFFER, g_fbo);
  egl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, g_rb_cor);
  egl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER,
                              g_rb_ds);
  GLenum st = egl.CheckFramebufferStatus(GL_FRAMEBUFFER);
  if (st != GL_FRAMEBUFFER_COMPLETE) diz("GL: FBO %dx%d incompleto (0x%x)\n", w, h, st);
  g_fbo_w = w;
  g_fbo_h = h;
  return g_fbo;
}

// Medidas (a cada 5 s no log): quadros, tempo da leitura/copia.
static std::chrono::steady_clock::time_point g_med_t0 = std::chrono::steady_clock::now();
static int g_med_n = 0;
static double g_med_ms = 0;

static void mede(double ms) {
  g_med_n++;
  g_med_ms += ms;
  auto agora = std::chrono::steady_clock::now();
  double s = std::chrono::duration<double>(agora - g_med_t0).count();
  if (s >= 5.0) {
    diz("quadros: %.1f/s, copia %.2f ms (%s)\n", g_med_n / s, g_med_ms / g_med_n,
        g_ctx ? "GL" : "software");
    g_med_t0 = agora;
    g_med_n = 0;
    g_med_ms = 0;
  }
}

// O FBO da Skia tem a origem embaixo: o glReadPixels devolve as linhas de
// baixo para cima, e a janela quer de cima para baixo.
static bool gl_present_sinc(void*) {
  auto t0 = std::chrono::steady_clock::now();
  int w = g_fbo_w, h = g_fbo_h;
  g_lido.resize((size_t)w * h * 4);
  egl.BindFramebuffer(GL_FRAMEBUFFER, g_fbo);
  egl.PixelStorei(GL_PACK_ALIGNMENT, 4);
  egl.ReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, g_lido.data());
  {
    std::lock_guard<std::mutex> lk(g_mu);
    g_quadro.resize(g_lido.size());
    size_t linha = (size_t)w * 4;
    for (int y = 0; y < h; y++)
      std::memcpy(g_quadro.data() + (size_t)y * linha, g_lido.data() + (size_t)(h - 1 - y) * linha,
                  linha);
    g_qw = w;
    g_qh = h;
    g_novo = true;
    if (++g_quadros == 1) diz("primeiro quadro: %d x %d (GL)\n", w, h);
  }
  g_cv.notify_one();
  mede(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
  return true;
}

// Leitura assincrona (padrao): o glReadPixels vai para um PBO (buffer na
// memoria do sistema, GTT com cache para a CPU) e a thread do raster volta
// logo, com uma cerca (glFenceSync) atras. A thread leitora, com um contexto
// proprio compartilhado, espera a cerca, mapeia o PBO e copia as linhas (de
// baixo para cima) para o g_quadro. Assim a placa desenha o quadro N+1
// enquanto a CPU copia o N. Tres PBOs em anel; sem um livre, o raster espera.
// FLUTTER_PBO=0 volta ao glReadPixels sincrono.

struct Pbo {
  GLuint id = 0;
  size_t cap = 0;
  GLsync cerca = nullptr;
  int w = 0, h = 0;
  bool ocupado = false;
};
static Pbo g_pbo[3];
static int g_pbo_prox = 0;
static std::deque<int> g_pbo_fila;  // ocupados, na ordem do raster
static std::mutex g_pbo_mu;
static std::condition_variable g_pbo_cv;
static bool g_pbo_on = false;

static bool gl_present_pbo(void*) {
  int w = g_fbo_w, h = g_fbo_h;
  size_t tam = (size_t)w * h * 4;
  int i;
  {
    std::unique_lock<std::mutex> lk(g_pbo_mu);
    while (g_pbo[g_pbo_prox].ocupado && !g_sair)
      g_pbo_cv.wait_for(lk, std::chrono::milliseconds(50));
    if (g_sair) return true;
    i = g_pbo_prox;
    g_pbo_prox = (g_pbo_prox + 1) % 3;
  }
  Pbo& b = g_pbo[i];
  if (!b.id) egl.GenBuffers(1, &b.id);
  egl.BindFramebuffer(GL_FRAMEBUFFER, g_fbo);
  egl.BindBuffer(GL_PIXEL_PACK_BUFFER, b.id);
  if (b.cap != tam) {
    egl.BufferData(GL_PIXEL_PACK_BUFFER, (GLsizeiptr)tam, nullptr, GL_STREAM_READ);
    b.cap = tam;
  }
  egl.PixelStorei(GL_PACK_ALIGNMENT, 4);
  egl.ReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  egl.BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  b.cerca = egl.FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
  egl.Flush();
  {
    std::lock_guard<std::mutex> lk(g_pbo_mu);
    b.w = w;
    b.h = h;
    b.ocupado = true;
    g_pbo_fila.push_back(i);
  }
  g_pbo_cv.notify_all();
  return true;
}

static void leitor_thread() {
  if (!egl.MakeCurrent(g_dpy, nullptr, nullptr, g_ctx_ler)) {
    diz("GL: leitor sem contexto (0x%x)\n", egl.GetError());
    return;
  }
  while (!g_sair) {
    int i;
    {
      std::unique_lock<std::mutex> lk(g_pbo_mu);
      g_pbo_cv.wait_for(lk, std::chrono::milliseconds(100),
                        [] { return !g_pbo_fila.empty() || g_sair; });
      if (g_pbo_fila.empty()) continue;
      i = g_pbo_fila.front();
      g_pbo_fila.pop_front();
    }
    Pbo& b = g_pbo[i];
    auto t0 = std::chrono::steady_clock::now();
    GLenum r = GL_TIMEOUT_EXPIRED;
    while (r == GL_TIMEOUT_EXPIRED && !g_sair)
      r = egl.ClientWaitSync(b.cerca, GL_SYNC_FLUSH_COMMANDS_BIT, 100000000ull);  // 100 ms
    egl.DeleteSync(b.cerca);
    b.cerca = nullptr;
    auto t1 = std::chrono::steady_clock::now();
    if (r != GL_WAIT_FAILED && !g_sair) {
      size_t linha = (size_t)b.w * 4, tam = linha * b.h;
      egl.BindBuffer(GL_PIXEL_PACK_BUFFER, b.id);
      const uint8_t* src =
          (const uint8_t*)egl.MapBufferRange(GL_PIXEL_PACK_BUFFER, 0, (GLsizeiptr)tam, GL_MAP_READ_BIT);
      if (src) {
        {
          std::lock_guard<std::mutex> lk(g_mu);
          g_quadro.resize(tam);
          for (int y = 0; y < b.h; y++)
            std::memcpy(g_quadro.data() + (size_t)y * linha, src + (size_t)(b.h - 1 - y) * linha,
                        linha);
          g_qw = b.w;
          g_qh = b.h;
          g_novo = true;
          if (++g_quadros == 1) diz("primeiro quadro: %d x %d (GL, PBO)\n", b.w, b.h);
        }
        egl.UnmapBuffer(GL_PIXEL_PACK_BUFFER);
        g_cv.notify_one();
      } else {
        diz("GL: glMapBufferRange falhou\n");
      }
      egl.BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    }
    auto t2 = std::chrono::steady_clock::now();
    {
      std::lock_guard<std::mutex> lk(g_pbo_mu);
      b.ocupado = false;
    }
    g_pbo_cv.notify_all();
    static double esp_ms = 0;
    static int esp_n = 0;
    esp_ms += std::chrono::duration<double, std::milli>(t1 - t0).count();
    if (++esp_n == 300) {
      diz("PBO: espera da cerca %.2f ms (media de 300)\n", esp_ms / esp_n);
      esp_ms = 0;
      esp_n = 0;
    }
    mede(std::chrono::duration<double, std::milli>(t2 - t1).count());
  }
  egl.MakeCurrent(g_dpy, nullptr, nullptr, nullptr);
}

static bool gl_present(void* u) { return g_pbo_on ? gl_present_pbo(u) : gl_present_sinc(u); }

// ---------------------------------------------------------------- vsync
// O vsync padrao do engine (um temporizador no laco de mensagens dele) no
// SODOS perdia uma batida sim, outra nao: ~30 quadros/s com GL ou software.
// Aqui uma thread propria bate a 60 Hz, numa fase fixa, e responde aos
// pedidos do engine (vsync_callback) na proxima batida. FLUTTER_VSYNC=0
// volta ao do engine.

static std::mutex g_vs_mu;
static std::condition_variable g_vs_cv;
static std::vector<intptr_t> g_vs_pedidos;
static const uint64_t kPeriodoNs = 16666667;

static void vsync_pede(void*, intptr_t baton) {
  {
    std::lock_guard<std::mutex> lk(g_vs_mu);
    g_vs_pedidos.push_back(baton);
  }
  g_vs_cv.notify_one();
}

static void vsync_thread() {
  const uint64_t fase = FlutterEngineGetCurrentTime();
  std::vector<intptr_t> batons;
  while (!g_sair) {
    {
      std::unique_lock<std::mutex> lk(g_vs_mu);
      g_vs_cv.wait_for(lk, std::chrono::milliseconds(100), [] { return !g_vs_pedidos.empty(); });
      if (g_vs_pedidos.empty()) continue;
    }
    // proxima batida
    uint64_t agora = FlutterEngineGetCurrentTime();
    uint64_t prox = fase + ((agora - fase) / kPeriodoNs + 1) * kPeriodoNs;
    std::this_thread::sleep_for(std::chrono::nanoseconds(prox - agora));
    {
      std::lock_guard<std::mutex> lk(g_vs_mu);
      batons.swap(g_vs_pedidos);
    }
    uint64_t t = FlutterEngineGetCurrentTime();
    for (intptr_t b : batons) FlutterEngineOnVsync(g_engine, b, t, t + kPeriodoNs);
    batons.clear();
    // medida: batidas respondidas e atraso sobre a hora marcada
    static uint64_t m_t0 = t, m_n = 0, m_atraso = 0, m_max = 0;
    m_n++;
    uint64_t atr = t > prox ? t - prox : 0;
    m_atraso += atr;
    if (atr > m_max) m_max = atr;
    if (t - m_t0 >= 5000000000ull) {
      diz("vsync: %.1f/s, atraso medio %.2f ms, maximo %.2f ms\n", m_n * 1e9 / (t - m_t0),
          m_atraso / 1e6 / m_n, m_max / 1e6);
      m_t0 = t;
      m_n = m_atraso = m_max = 0;
    }
  }
}

// ---------------------------------------------------------------- canais

// /V (FLUTTER run --verbose): cada mensagem dos canais vai para a tela e o
// FLUTTER.LOG, com o metodo, para ver onde um app para (um carregamento que
// nao termina costuma ser um canal sem plugin ou um pedido sem resposta).
static bool g_verbose = false;

static std::string resumo_msg(const uint8_t* d, size_t n) {
  if (!d || !n) return "(vazia)";
  if (d[0] == '{' || d[0] == '[') {  // JSONMethodCodec / JSONMessageCodec
    Json m;
    if (json_le(d, n, &m)) {
      if (m.t == Json::Obj) {
        std::string s = m.str("method");
        if (!s.empty()) return "metodo " + s;
        s = m.str("type");
        if (!s.empty()) return "type " + s;
      }
      return "json, " + std::to_string(n) + " bytes";
    }
  }
  if (d[0] == 7 && n >= 2) {  // StandardMethodCodec: o nome do metodo vem primeiro
    size_t tam = d[1], p = 2;
    if (tam == 254 && n >= 4) {
      tam = d[2] | (d[3] << 8);
      p = 4;
    } else if (tam == 255 && n >= 6) {
      tam = d[2] | (d[3] << 8) | (d[4] << 16) | ((size_t)d[5] << 24);
      p = 6;
    }
    if (p + tam <= n && tam < 200) return "metodo " + std::string((const char*)d + p, tam);
  }
  bool txt = n < 120;  // StringCodec (flutter/lifecycle...)
  for (size_t i = 0; i < n && txt; i++) txt = d[i] >= 32 && d[i] < 127;
  if (txt) return "\"" + std::string((const char*)d, n) + "\"";
  return (d[0] == 12 ? "lista (pigeon), " : "") + std::to_string(n) + " bytes";
}

static void envia(const char* canal, const std::string& dados) {
  if (g_verbose)
    diz("canal -> %s: %s\n", canal, resumo_msg((const uint8_t*)dados.data(), dados.size()).c_str());
  FlutterPlatformMessage m;
  std::memset(&m, 0, sizeof(m));
  m.struct_size = sizeof(m);
  m.channel = canal;
  m.message = (const uint8_t*)dados.data();
  m.message_size = dados.size();
  FlutterEngineSendPlatformMessage(g_engine, &m);
}

static void responde(const FlutterPlatformMessageResponseHandle* h, const std::string& dados) {
  if (!h) return;
  FlutterEngineSendPlatformMessageResponse(g_engine, h, (const uint8_t*)dados.data(),
                                           dados.size());
}

static void nao_implementado(const FlutterPlatformMessageResponseHandle* h) {
  if (g_verbose) diz("  resposta vazia (no app: MissingPluginException ou null)\n");
  if (h) FlutterEngineSendPlatformMessageResponse(g_engine, h, nullptr, 0);
}

// Campo de texto ativo (flutter/textinput). Posicoes em unidades UTF-16,
// como no framework.
struct Texto {
  int cliente = -1;
  bool multilinha = false;
  std::string acao = "TextInputAction.done";
  std::u16string txt;
  int base = 0, ext = 0;
} g_ti;

static void ti_manda_estado() {
  char sel[200];
  std::snprintf(sel, sizeof(sel),
                ",\"selectionBase\":%d,\"selectionExtent\":%d,"
                "\"selectionAffinity\":\"TextAffinity.downstream\","
                "\"selectionIsDirectional\":false,\"composingBase\":-1,"
                "\"composingExtent\":-1}]}",
                g_ti.base, g_ti.ext);
  std::string m = "{\"method\":\"TextInputClient.updateEditingState\",\"args\":[" +
                  std::to_string(g_ti.cliente) + ",{\"text\":" + json_txt(utf16_8(g_ti.txt)) +
                  sel;
  envia("flutter/textinput", m);
}

static void ti_insere(const std::u16string& s) {
  int n = (int)g_ti.txt.size();
  int a = g_ti.base, b = g_ti.ext;
  if (a < 0 || a > n) a = n;
  if (b < 0 || b > n) b = a;
  if (a > b) std::swap(a, b);
  g_ti.txt.replace(a, b - a, s);
  g_ti.base = g_ti.ext = a + (int)s.size();
  ti_manda_estado();
}

static void canal_textinput(const Json& m, const FlutterPlatformMessageResponseHandle* h) {
  std::string metodo = m.str("method");
  const Json* args = m.get("args");
  if (metodo == "TextInput.setClient" && args && args->t == Json::Lista) {
    const Json* id = args->at(0);
    const Json* cfg = args->at(1);
    g_ti = Texto();
    g_ti.cliente = id && id->t == Json::Num ? (int)id->n : -1;
    if (cfg && cfg->t == Json::Obj) {
      const Json* tipo = cfg->get("inputType");
      if (tipo && tipo->t == Json::Obj) g_ti.multilinha = tipo->str("name") == "TextInputType.multiline";
      g_ti.acao = cfg->str("inputAction", "TextInputAction.done");
    }
  } else if (metodo == "TextInput.clearClient") {
    g_ti.cliente = -1;
  } else if (metodo == "TextInput.setEditingState" && args && args->t == Json::Obj) {
    g_ti.txt = utf8_16(args->str("text"));
    g_ti.base = args->num("selectionBase", (int)g_ti.txt.size());
    g_ti.ext = args->num("selectionExtent", g_ti.base);
  }
  // show/hide, setEditableSizeAndTransform, setStyle...: nada a fazer
  responde(h, "[null]");
}

static void canal_platform(const Json& m, const FlutterPlatformMessageResponseHandle* h) {
  std::string metodo = m.str("method");
  const Json* args = m.get("args");
  if (metodo == "Clipboard.setData" && args && args->t == Json::Obj) {
    std::string t = args->str("text");
    k_clip_set(t.c_str(), (int)t.size());
    responde(h, "[null]");
  } else if (metodo == "Clipboard.getData") {
    static char buf[256 * 1024];
    int n = k_clip_get(buf, (int)sizeof(buf) - 1);
    if (n <= 0) {
      responde(h, "[null]");
    } else {
      responde(h, "[{\"text\":" + json_txt(std::string(buf, n)) + "}]");
    }
  } else if (metodo == "Clipboard.hasStrings") {
    char c[4];
    responde(h, k_clip_get(c, sizeof(c)) > 0 ? "[{\"value\":true}]" : "[{\"value\":false}]");
  } else if (metodo == "SystemNavigator.pop") {
    g_sair = true;
    responde(h, "[null]");
  } else {
    // SystemChrome.*, HapticFeedback, SystemSound...: aceita e ignora.
    responde(h, "[null]");
  }
}

// flutter/mousecursor usa o StandardMethodCodec (binario): o pedido e
// activateSystemCursor {device, kind}. Basta achar o texto depois de "kind".
static void canal_cursor(const uint8_t* d, size_t n, const FlutterPlatformMessageResponseHandle* h) {
  static int (*cursor)(int) = (int (*)(int))k_dl_sym(0, "k_gui_cursor", 0);
  std::string s((const char*)d, n);
  size_t k = s.find("kind");
  if (cursor && k != std::string::npos && k + 6 <= n && (uint8_t)s[k + 4] == 7) {
    size_t len = (uint8_t)s[k + 5];
    std::string kind = s.substr(k + 6, len);
    int forma = SETA_NORMAL;
    if (kind == "text" || kind == "verticalText") forma = SETA_TEXTO;
    else if (kind.find("LeftRight") != std::string::npos || kind == "resizeColumn" ||
             kind == "resizeLeft" || kind == "resizeRight")
      forma = SETA_HORIZ;
    else if (kind.find("UpDown") != std::string::npos || kind == "resizeRow" ||
             kind == "resizeUp" || kind == "resizeDown")
      forma = SETA_VERT;
    else if (kind == "resizeUpLeftDownRight" || kind == "resizeUpLeft" || kind == "resizeDownRight")
      forma = SETA_NOSE;
    else if (kind == "resizeUpRightDownLeft" || kind == "resizeUpRight" || kind == "resizeDownLeft")
      forma = SETA_NESO;
    else if (kind == "move" || kind == "allScroll" || kind == "grab" || kind == "grabbing")
      forma = SETA_MOVER;
    cursor(forma);
  }
  // sucesso do StandardMethodCodec: 0 + valor nulo (0)
  static const uint8_t ok[2] = {0, 0};
  if (h) FlutterEngineSendPlatformMessageResponse(g_engine, h, ok, 2);
}

// plugins_sodos.cc (F6)
void plugins_inicia(FLUTTER_API_SYMBOL(FlutterEngine) engine, void (*diz)(const char*, ...));
void plugins_ambiente(const std::string& app_id);
bool plugins_mensagem(const FlutterPlatformMessage* msg);
void plugins_tick();

void plugins_file_picker(int tipo, const std::string& titulo, const std::string& pasta,
                         const std::string& nome, bool varios, const std::vector<std::string>& exts,
                         std::function<void(const std::string&, const std::vector<std::string>&)> fim);

// sodos/file_picker (JSONMethodCodec): o FilePickerLinux remendado pelo
// pacotes.py pede o seletor aqui em vez de rodar o zenity.
static void canal_file_picker(const Json& m, const FlutterPlatformMessageResponseHandle* h) {
  const Json* a = m.get("args");
  if (m.str("method") != "escolhe" || !a || a->t != Json::Obj) {
    nao_implementado(h);
    return;
  }
  std::vector<std::string> exts;
  const Json* e = a->get("extensoes");
  if (e && e->t == Json::Lista)
    for (size_t i = 0; e->at(i); i++)
      if (e->at(i)->t == Json::Txt) exts.push_back(e->at(i)->s);
  const Json* v = a->get("varios");
  plugins_file_picker(a->num("tipo", 0), a->str("titulo"), a->str("pasta"), a->str("nome"),
                      v && v->t == Json::Bool && v->b, exts,
                      [h](const std::string& erro, const std::vector<std::string>& cs) {
                        if (!erro.empty()) {
                          responde(h, "[\"sodos\"," + json_txt(erro) + ",null]");
                          return;
                        }
                        std::string l = "[[";
                        for (size_t i = 0; i < cs.size(); i++) l += (i ? "," : "") + json_txt(cs[i]);
                        responde(h, l + "]]");
                      });
}

static void mensagem(const FlutterPlatformMessage* msg, void*) {
  if (g_verbose)
    diz("canal <- %s: %s%s\n", msg->channel ? msg->channel : "?",
        resumo_msg(msg->message, msg->message_size).c_str(),
        msg->response_handle ? "" : " (sem pedir resposta)");
  if (plugins_mensagem(msg)) return;
  std::string canal = msg->channel ? msg->channel : "";
  if (canal == "sodos/file_picker") {
    Json m;
    if (!json_le(msg->message, msg->message_size, &m) || m.t != Json::Obj)
      nao_implementado(msg->response_handle);
    else
      canal_file_picker(m, msg->response_handle);
    return;
  }
  if (canal == "flutter/mousecursor") {
    canal_cursor(msg->message, msg->message_size, msg->response_handle);
    return;
  }
  if (canal == "flutter/textinput" || canal == "flutter/platform") {
    Json m;
    if (!json_le(msg->message, msg->message_size, &m) || m.t != Json::Obj) {
      nao_implementado(msg->response_handle);
      return;
    }
    if (canal == "flutter/textinput")
      canal_textinput(m, msg->response_handle);
    else
      canal_platform(m, msg->response_handle);
    return;
  }
  if (canal == "flutter/keyboard") {
    // getKeyboardState: nenhuma tecla apertada (StandardMethodCodec: 0 + mapa
    // vazio, tipo 13 com tamanho 0).
    static const uint8_t vazio[3] = {0, 13, 0};
    if (msg->response_handle)
      FlutterEngineSendPlatformMessageResponse(g_engine, msg->response_handle, vazio, 3);
    return;
  }
  static int avisos = 0;
  // flutter/isolate e flutter/navigation so avisam; os outros ficam no log.
  if (canal != "flutter/isolate" && canal != "flutter/navigation" && avisos++ < 20)
    diz("canal sem tratamento: %s\n", canal.c_str());
  nao_implementado(msg->response_handle);
}

// ---------------------------------------------------------------- entrada

static double agora_us() { return (double)(FlutterEngineGetCurrentTime() / 1000); }

static int g_botoes = 0;  // botoes do mouse apertados (bits do Flutter)
static double g_mx = -1, g_my = -1;

static void ponteiro(FlutterPointerPhase fase, double x, double y, int botoes,
                     double rolar = 0) {
  FlutterPointerEvent e;
  std::memset(&e, 0, sizeof(e));
  e.struct_size = sizeof(e);
  e.phase = fase;
  e.timestamp = (size_t)agora_us();
  e.x = x;
  e.y = y;
  e.device_kind = kFlutterPointerDeviceKindMouse;
  e.buttons = botoes;
  if (rolar != 0) {
    e.signal_kind = kFlutterPointerSignalKindScroll;
    e.scroll_delta_y = rolar;
  }
  FlutterEngineSendPointerEvent(g_engine, &e, 1);
}

static int botao_flutter(int b) {
  if (b == 2) return kFlutterPointerButtonMouseSecondary;
  if (b == 4 || b == 3) return kFlutterPointerButtonMouseMiddle;
  return kFlutterPointerButtonMousePrimary;
}

// keyval do GDK e codigo de tecla do X (evdev + 8) de uma tecla, para a
// mensagem crua do flutter/keyevent (formato do embedder de Linux/GTK).
static void tecla_gtk(uint64_t fis, uint64_t log, uint32_t ch, int* keyval, int* x11) {
  struct T {
    uint64_t log;
    int keyval, x11;
  };
  static const T kTab[] = {
      {0x0100000008ull, 0xff08, 22},  {0x0100000009ull, 0xff09, 23},  {0x010000000dull, 0xff0d, 36},
      {0x010000001bull, 0xff1b, 9},   {0x010000007full, 0xffff, 119}, {0x0100000304ull, 0xff52, 111},
      {0x0100000301ull, 0xff54, 116}, {0x0100000302ull, 0xff51, 113}, {0x0100000303ull, 0xff53, 114},
      {0x0100000306ull, 0xff50, 110}, {0x0100000305ull, 0xff57, 115}, {0x0100000308ull, 0xff55, 112},
      {0x0100000307ull, 0xff56, 117}, {0x0200000100ull, 0xffe3, 37},  {0x0200000102ull, 0xffe1, 50},
      {0x0200000104ull, 0xffe9, 64},
  };
  for (const T& t : kTab)
    if (t.log == log) {
      *keyval = t.keyval;
      *x11 = t.x11;
      return;
    }
  if (log >= 0x0100000801ull && log <= 0x010000080cull) {  // F1..F12
    int i = (int)(log - 0x0100000801ull);
    *keyval = 0xffbe + i;
    *x11 = i < 10 ? 67 + i : 95 + (i - 10);
    return;
  }
  uint32_t c = ch ? ch : (uint32_t)(log & 0xffffffffu);
  *keyval = c < 0x100 ? (int)c : (int)(0x01000000u | c);
  // letras, numeros e espaco: a tecla do X pelo uso USB (HID)
  static const unsigned char kLetras[26] = {38, 56, 54, 40, 26, 41, 42, 43, 31, 44, 45, 46, 58,
                                            57, 32, 33, 24, 27, 39, 28, 30, 55, 25, 53, 29, 52};
  *x11 = 0;
  if (fis >= 0x00070004 && fis <= 0x0007001d) *x11 = kLetras[fis - 0x00070004];
  else if (fis >= 0x0007001e && fis <= 0x00070027) *x11 = 10 + (int)(fis - 0x0007001e);
  else if (fis == 0x0007002c) *x11 = 65;
}

// Cada evento vai duas vezes, como no embedder de Linux: o FlutterKeyEvent e
// depois a mensagem crua no flutter/keyevent. O KeyEventManager do framework
// (modo keyDataThenRawKeyData) guarda os KeyEvent numa fila e so os entrega
// quando chega a mensagem crua: sem ela, Backspace, setas, Enter e os atalhos
// nunca chegavam aos Shortcuts (as letras entravam pelo flutter/textinput).
// estado: modificadores do GTK antes desta tecla (Shift 1, Ctrl 4, Alt 8).
static void tecla_evento(FlutterKeyEventType tipo, uint64_t fis, uint64_t log,
                         const char* car, int estado = 0, uint32_t ch = 0) {
  FlutterKeyEvent k;
  std::memset(&k, 0, sizeof(k));
  k.struct_size = sizeof(k);
  k.timestamp = agora_us();
  k.type = tipo;
  k.physical = fis;
  k.logical = log;
  k.character = car;
  k.device_type = kFlutterKeyEventDeviceTypeKeyboard;
  FlutterEngineSendKeyEvent(g_engine, &k, nullptr, nullptr);

  int keyval = 0, x11 = 0;
  tecla_gtk(fis, log, ch, &keyval, &x11);
  char m[300];
  std::snprintf(m, sizeof(m),
                "{\"type\":\"%s\",\"keymap\":\"linux\",\"toolkit\":\"gtk\",\"keyCode\":%d,"
                "\"scanCode\":%d,\"modifiers\":%d,\"unicodeScalarValues\":%u}",
                tipo == kFlutterKeyEventTypeUp ? "keyup" : "keydown", keyval, x11, estado,
                tipo == kFlutterKeyEventTypeUp ? 0u : ch);
  envia("flutter/keyevent", m);
}

// O WIN manda os caracteres em CP850 (como os programas do SODOS).
static const char16_t kCp850[128] = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8,
    0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5, 0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2,
    0x00FB, 0x00F9, 0x00FF, 0x00D6, 0x00DC, 0x00F8, 0x00A3, 0x00D8, 0x00D7, 0x0192, 0x00E1,
    0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA, 0x00BF, 0x00AE, 0x00AC, 0x00BD,
    0x00BC, 0x00A1, 0x00AB, 0x00BB, 0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x00C1, 0x00C2,
    0x00C0, 0x00A9, 0x2563, 0x2551, 0x2557, 0x255D, 0x00A2, 0x00A5, 0x2510, 0x2514, 0x2534,
    0x252C, 0x251C, 0x2500, 0x253C, 0x00E3, 0x00C3, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560,
    0x2550, 0x256C, 0x00A4, 0x00F0, 0x00D0, 0x00CA, 0x00CB, 0x00C8, 0x0131, 0x00CD, 0x00CE,
    0x00CF, 0x2518, 0x250C, 0x2588, 0x2584, 0x00A6, 0x00CC, 0x2580, 0x00D3, 0x00DF, 0x00D4,
    0x00D2, 0x00F5, 0x00D5, 0x00B5, 0x00FE, 0x00DE, 0x00DA, 0x00DB, 0x00D9, 0x00FD, 0x00DD,
    0x00AF, 0x00B4, 0x00AD, 0x00B1, 0x2017, 0x00BE, 0x00B6, 0x00A7, 0x00F7, 0x00B8, 0x00B0,
    0x00A8, 0x00B7, 0x00B9, 0x00B3, 0x00B2, 0x25A0, 0x00A0,
};

// Chaves logicas e fisicas (USB HID) do Flutter.
static const uint64_t kPlanoUnicode = 0x0000000000ull;
static const uint64_t kPlanoFlutter = 0x0100000000ull;

struct Mod {
  uint64_t fis, log;
};
static const Mod kCtrl = {0x000700e0, 0x0200000100};
static const Mod kShift = {0x000700e1, 0x0200000102};
static const Mod kAlt = {0x000700e2, 0x0200000104};

// Uma tecla do WIN: o WIN so manda o caractere (sem soltar), entao vira
// apertar + soltar, com os modificadores apertados em volta. Depois, o
// texto vai para o campo ativo.
static void tecla(int k, int mods) {
  if (k > GUI_KEY_CTRL && k <= GUI_KEY_CTRL + 26) k -= GUI_KEY_CTRL;  // Ctrl+H/I/J/M
  uint64_t fis = 0, log = 0;
  uint32_t ch = 0;  // caractere digitado (0 = tecla de controle)
  bool enter = false;
  switch (k) {
    case 8: fis = 0x0007002a; log = kPlanoFlutter | 0x08; break;
    case 9: fis = 0x0007002b; log = kPlanoFlutter | 0x09; break;
    case '\r':
    case '\n': fis = 0x00070028; log = kPlanoFlutter | 0x0d; enter = true; break;
    case 27: fis = 0x00070029; log = kPlanoFlutter | 0x1b; break;
    case GUI_KEY_DEL: fis = 0x0007004c; log = kPlanoFlutter | 0x7f; break;
    case GUI_KEY_UP: fis = 0x00070052; log = kPlanoFlutter | 0x304; break;
    case GUI_KEY_DOWN: fis = 0x00070051; log = kPlanoFlutter | 0x301; break;
    case GUI_KEY_LEFT: fis = 0x00070050; log = kPlanoFlutter | 0x302; break;
    case GUI_KEY_RIGHT: fis = 0x0007004f; log = kPlanoFlutter | 0x303; break;
    case GUI_KEY_HOME: fis = 0x0007004a; log = kPlanoFlutter | 0x306; break;
    case GUI_KEY_END: fis = 0x0007004d; log = kPlanoFlutter | 0x305; break;
    case GUI_KEY_PGUP: fis = 0x0007004b; log = kPlanoFlutter | 0x308; break;
    case GUI_KEY_PGDN: fis = 0x0007004e; log = kPlanoFlutter | 0x307; break;
    default:
      if (k >= GUI_KEY_F1 && k <= GUI_KEY_F12) {
        fis = 0x0007003a + (k - GUI_KEY_F1);
        log = kPlanoFlutter | (0x801 + (k - GUI_KEY_F1));
      } else if (k >= 1 && k <= 26) {
        // Ctrl+letra chega como caractere de controle
        mods |= GUI_MOD_CTRL;
        fis = 0x00070004 + (k - 1);
        log = 'a' + (k - 1);
      } else if (k >= 32 && k < 256) {
        ch = k < 0x80 ? (uint32_t)k : kCp850[k - 0x80];
        uint32_t base = ch;
        if (base >= 'A' && base <= 'Z') base += 'a' - 'A';
        log = kPlanoUnicode | base;
        if (base >= 'a' && base <= 'z') fis = 0x00070004 + (base - 'a');
        else if (base >= '1' && base <= '9') fis = 0x0007001e + (base - '1');
        else if (base == '0') fis = 0x00070027;
        else if (base == ' ') fis = 0x0007002c;
        else fis = 0x1100000000ull | base;  // sem tecla fisica conhecida
      } else {
        return;
      }
      break;
  }
  std::string car;
  if (ch && !(mods & (GUI_MOD_CTRL | GUI_MOD_ALT))) put_utf8(car, ch);
  std::vector<const Mod*> ms;
  if (mods & GUI_MOD_CTRL) ms.push_back(&kCtrl);
  if (mods & GUI_MOD_SHIFT) ms.push_back(&kShift);
  if (mods & GUI_MOD_ALT) ms.push_back(&kAlt);
  // mascara do GTK de cada modificador (Ctrl 4, Shift 1, Alt 8)
  auto gtk = [](const Mod* m) { return m == &kCtrl ? 4 : m == &kShift ? 1 : 8; };
  int estado = 0;
  for (const Mod* m : ms) {
    tecla_evento(kFlutterKeyEventTypeDown, m->fis, m->log, nullptr, estado);
    estado |= gtk(m);
  }
  tecla_evento(kFlutterKeyEventTypeDown, fis, log, car.empty() ? nullptr : car.c_str(), estado,
               car.empty() ? 0 : ch);
  tecla_evento(kFlutterKeyEventTypeUp, fis, log, nullptr, estado, ch);
  for (auto it = ms.rbegin(); it != ms.rend(); ++it) {
    tecla_evento(kFlutterKeyEventTypeUp, (*it)->fis, (*it)->log, nullptr, estado);
    estado &= ~gtk(*it);
  }

  // Texto: os caracteres entram no campo ativo; Backspace, setas, Ctrl+C/V/A
  // e afins o proprio framework trata pelos atalhos (e manda setEditingState).
  if (g_ti.cliente < 0) return;
  if (!car.empty()) {
    ti_insere(utf8_16(car));
  } else if (enter) {
    if (g_ti.multilinha) {
      ti_insere(u"\n");
    } else {
      envia("flutter/textinput",
            "{\"method\":\"TextInputClient.performAction\",\"args\":[" +
                std::to_string(g_ti.cliente) + "," + json_txt(g_ti.acao) + "]}");
    }
  }
}

static void evento(int tipo, const int* ev) {
  double x = ev[1], y = ev[2];
  switch (tipo) {
    case GUI_EV_DOWN: {
      int b = botao_flutter(ev[3]);
      bool primeiro = g_botoes == 0;
      if (x != g_mx || y != g_my) ponteiro(g_botoes ? kMove : kHover, x, y, g_botoes);
      g_botoes |= b;
      ponteiro(primeiro ? kDown : kMove, x, y, g_botoes);
      g_mx = x;
      g_my = y;
      break;
    }
    case GUI_EV_UP: {
      if (!g_botoes) break;
      g_botoes &= ~botao_flutter(ev[3]);
      ponteiro(g_botoes ? kMove : kUp, x, y, g_botoes);
      g_mx = x;
      g_my = y;
      break;
    }
    case GUI_EV_DRAG:
    case GUI_EV_MOVE: {
      if (x == g_mx && y == g_my) break;
      ponteiro(g_botoes ? kMove : kHover, x, y, g_botoes);
      g_mx = x;
      g_my = y;
      break;
    }
    case GUI_EV_WHEEL:
      // ev[3] > 0 desce: no Flutter, delta positivo rola para baixo.
      ponteiro(g_botoes ? kMove : kHover, x, y, g_botoes, ev[3] * 48.0);
      g_mx = x;
      g_my = y;
      break;
    case GUI_EV_KEY:
      tecla(ev[3], ev[1]);
      break;
    case GUI_EV_CLOSE:
      g_sair = true;
      break;
    default:
      break;
  }
}

// ---------------------------------------------------------------- main

static void metricas(int w, int h) {
  FlutterWindowMetricsEvent m;
  std::memset(&m, 0, sizeof(m));
  m.struct_size = sizeof(m);
  m.width = (size_t)w;
  m.height = (size_t)h;
  m.pixel_ratio = 1.0;
  FlutterEngineSendWindowMetricsEvent(g_engine, &m);
}

static bool g_forca_sw = false;

int main(int argc, char** argv) {
  std::string pasta = ".";
  for (int i = 1; i < argc; i++) {
    if (!std::strcmp(argv[i], "/SW") || !std::strcmp(argv[i], "/sw"))
      g_forca_sw = true;
    else if (!std::strcmp(argv[i], "/V") || !std::strcmp(argv[i], "/v"))
      g_verbose = true;
    else
      pasta = argv[i];
  }
  while (pasta.size() > 1 && (pasta.back() == '\\' || pasta.back() == '/')) pasta.pop_back();
  std::string assets = pasta + "\\flutter_assets";
  std::string icu = pasta + "\\icudtl.dat";
  if (!existe(icu)) icu = "D:\\FLUTTER\\BIN\\icudtl.dat";
  std::string app = pasta + "\\app.so";
  g_log = std::fopen((pasta + "\\FLUTTER.LOG").c_str(), "w");
  g_principal = std::this_thread::get_id();

  diz("FLUTTER: %s\n", pasta.c_str());
  if (!existe(app)) {
    diz("falta %s (compile com D:\\FLUTTER\\FLUTC.BAT main.dart PASTA)\n", app.c_str());
    return 1;
  }

  // Titulo: o nome da pasta do app.
  std::string titulo = pasta;
  size_t barra = titulo.find_last_of("\\/:");
  if (barra != std::string::npos && barra + 1 < titulo.size()) titulo = titulo.substr(barra + 1);
  if (titulo.empty() || titulo == ".") titulo = "Flutter";
  if (k_gui_open(titulo.c_str()) != 0) {
    diz("k_gui_open falhou (rode pelo WIN ou pelo command)\n");
    return 1;
  }
  k_gui_clip(1);  // Ctrl+V chega como tecla: o framework cola pelo Clipboard.getData
  if (auto hover = (int (*)(int))k_dl_sym(0, "k_gui_hover", 0)) hover(1);
  int jw = 0, jh = 0;
  k_gui_size(&jw, &jh);

  // GL pela placa (F5), ou software: /SW ou FLUTTER_GL=0 forcam o software.
  FlutterRendererConfig renderer;
  std::memset(&renderer, 0, sizeof(renderer));
  const char* env_gl = std::getenv("FLUTTER_GL");
  bool quer_gl = !g_forca_sw && !(env_gl && env_gl[0] == '0');
  if (quer_gl && gl_inicia()) {
    renderer.type = kOpenGL;
    FlutterOpenGLRendererConfig& o = renderer.open_gl;
    o.struct_size = sizeof(FlutterOpenGLRendererConfig);
    o.make_current = gl_current;
    o.clear_current = gl_clear;
    o.present = gl_present;
    o.fbo_with_frame_info_callback = gl_fbo;
    o.make_resource_current = gl_res_current;
    o.gl_proc_resolver = gl_proc;
    const char* env_pbo = std::getenv("FLUTTER_PBO");
    g_pbo_on = g_ctx_ler && egl.MapBufferRange && egl.FenceSync && !(env_pbo && env_pbo[0] == '0');
    diz("renderizador: GL (%s), leitura %s\n", g_renderer.c_str(), g_pbo_on ? "por PBO" : "direta");
  } else {
    g_ctx = nullptr;
    renderer.type = kSoftware;
    renderer.software.struct_size = sizeof(FlutterSoftwareRendererConfig);
    renderer.software.surface_present_callback = present;
    diz("renderizador: software (Skia na CPU)\n");
  }

  FlutterTaskRunnerDescription plataforma;
  std::memset(&plataforma, 0, sizeof(plataforma));
  plataforma.struct_size = sizeof(plataforma);
  plataforma.runs_task_on_current_thread_callback = na_principal;
  plataforma.post_task_callback = posta_tarefa;
  plataforma.identifier = 1;
  FlutterCustomTaskRunners runners;
  std::memset(&runners, 0, sizeof(runners));
  runners.struct_size = sizeof(runners);
  runners.platform_task_runner = &plataforma;

  FlutterProjectArgs args;
  std::memset(&args, 0, sizeof(args));
  args.struct_size = sizeof(FlutterProjectArgs);
  args.assets_path = assets.c_str();
  args.icu_data_path = icu.c_str();
  args.log_message_callback = log_dart;
  args.platform_message_callback = mensagem;
  args.custom_task_runners = &runners;
  const char* env_vs = std::getenv("FLUTTER_VSYNC");
  bool vsync_proprio = !(env_vs && env_vs[0] == '0');
  if (vsync_proprio) args.vsync_callback = vsync_pede;
  diz("vsync: %s\n", vsync_proprio ? "proprio (60 Hz)" : "do engine");

  FlutterEngineAOTDataSource src;
  std::memset(&src, 0, sizeof(src));
  src.type = kFlutterEngineAOTDataSourceTypeElfPath;
  src.elf_path = app.c_str();
  FlutterEngineAOTData aot = nullptr;
  FlutterEngineResult r = FlutterEngineCreateAOTData(&src, &aot);
  if (r != kSuccess) {
    diz("CreateAOTData(%s): %s\n", app.c_str(), nome(r));
    return 1;
  }
  args.aot_data = aot;

  // ambiente do Dart (Platform.environment) para os plugins: antes do engine
  plugins_inicia(nullptr, diz);  // so o log, antes do engine
  plugins_ambiente(titulo);
  r = FlutterEngineInitialize(FLUTTER_ENGINE_VERSION, &renderer, &args, nullptr, &g_engine);
  if (r != kSuccess) {
    diz("Initialize: %s\n", nome(r));
    return 1;
  }
  plugins_inicia(g_engine, diz);
  g_pid = meu_pid();
  if (g_verbose) diz("pid %u\n", g_pid);
  r = FlutterEngineRunInitialized(g_engine);
  if (r != kSuccess) {
    diz("RunInitialized: %s\n", nome(r));
    return 1;
  }

  FlutterLocale loc;
  std::memset(&loc, 0, sizeof(loc));
  loc.struct_size = sizeof(loc);
  loc.language_code = "pt";
  loc.country_code = "BR";
  const FlutterLocale* locs[] = {&loc};
  FlutterEngineUpdateLocales(g_engine, locs, 1);
  envia("flutter/settings",
        "{\"textScaleFactor\":1.0,\"alwaysUse24HourFormat\":true,"
        "\"platformBrightness\":\"light\"}");
  envia("flutter/lifecycle", "AppLifecycleState.resumed");
  metricas(jw, jh);
  ponteiro(kAdd, 0, 0, 0);
  diz("janela %d x %d\n", jw, jh);
  std::thread vs;
  if (vsync_proprio) vs = std::thread(vsync_thread);
  std::thread leitor;
  if (g_pbo_on) leitor = std::thread(leitor_thread);

  // medida da entrega para a janela (thread principal)
  auto j_t0 = std::chrono::steady_clock::now();
  int j_n = 0;
  double j_ms = 0;

  std::vector<uint8_t> quadro;
  int ev[4];
  while (!g_sair) {
    // 1. eventos do WIN (sem espera: cede a vez ao WIN quando nao ha nada)
    for (int n = 0; n < 64 && !g_sair; n++) {
      int t = k_gui_event(ev, 0);
      if (t <= 0) break;
      evento(t, ev);
    }
    // 2. tamanho da janela (maximizar, puxar a borda)
    int w = 0, h = 0;
    k_gui_size(&w, &h);
    if (w > 0 && h > 0 && (w != jw || h != jh)) {
      jw = w;
      jh = h;
      metricas(jw, jh);
    }
    // 3. respostas dos plugins e tarefas da plataforma vencidas
    plugins_tick();
    uint64_t agora = FlutterEngineGetCurrentTime();
    for (;;) {
      FlutterTask t;
      {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_tarefas.empty() || g_tarefas.top().quando > agora) break;
        t = g_tarefas.top().t;
        g_tarefas.pop();
      }
      FlutterEngineRunTask(g_engine, &t);
    }
    // 4. quadro novo para a janela
    int qw = 0, qh = 0;
    {
      std::lock_guard<std::mutex> lk(g_mu);
      if (g_novo) {
        quadro.swap(g_quadro);
        qw = g_qw;
        qh = g_qh;
        g_novo = false;
      }
    }
    if (qw > 0) {
      auto t0 = std::chrono::steady_clock::now();
      k_gui_pixels(0, 0, std::min(qw, jw), std::min(qh, jh), quadro.data(), qw * 4);
      k_gui_present();
      auto t1 = std::chrono::steady_clock::now();
      j_n++;
      j_ms += std::chrono::duration<double, std::milli>(t1 - t0).count();
      double s = std::chrono::duration<double>(t1 - j_t0).count();
      if (s >= 5.0) {
        diz("janela: %.1f quadros/s, k_gui_pixels+present %.2f ms\n", j_n / s, j_ms / j_n);
        j_t0 = t1;
        j_n = 0;
        j_ms = 0;
      }
    }
    // 5. espera curta: os eventos do WIN nao acordam a condicao
    {
      std::unique_lock<std::mutex> lk(g_mu);
      uint64_t espera_ns = 8000000;  // 8 ms
      if (!g_tarefas.empty()) {
        uint64_t q = g_tarefas.top().quando, a = FlutterEngineGetCurrentTime();
        espera_ns = q <= a ? 0 : std::min<uint64_t>(espera_ns, q - a);
      }
      if (espera_ns && !g_novo)
        g_cv.wait_for(lk, std::chrono::nanoseconds(espera_ns));
    }
  }

  diz("fechando\n");
  // Um app parado (UI presa) prende o FlutterEngineShutdown: depois de 5 s
  // encerra assim mesmo.
  std::thread([] {
    std::this_thread::sleep_for(std::chrono::seconds(5));
    encerra_processo("o desligamento passou de 5 s");
  }).detach();
  g_vs_cv.notify_all();
  if (vs.joinable()) vs.join();
  g_pbo_cv.notify_all();
  if (leitor.joinable()) leitor.join();
  r = FlutterEngineShutdown(g_engine);
  diz("Shutdown: %s\n", nome(r));
  FlutterEngineCollectAOTData(aot);
  encerra_processo("fim");
}
