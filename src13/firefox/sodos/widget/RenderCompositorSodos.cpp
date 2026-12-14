/* RenderCompositorSodos.cpp - WebRender pela placa no SODOS (docs/GPU.md, G4).
 *
 * O contexto e o SingletonGL do RenderThread: no SODOS o CreateGLContext dele
 * (patch 0021) cria um contexto EGL sem janela pelo Mesa ligado no
 * FIREFOX.EXE, que com o WIN pelo WINGFX e o radeonsi da RX 570. O WebRender
 * desenha num FBO nosso (o begin_frame dele toma por "framebuffer padrao" o
 * que estiver ligado), e no EndFrame as areas sujas voltam por glReadPixels
 * para o buffer que o StartRemoteDrawingInRegion do widget devolve (o mesmo do
 * SWGL); o EndRemoteDrawingInRegion manda o SodosWindow compor para o WIN.
 *
 * Sem placa (llvmpipe) este compositor recusa: o SWGL e melhor que o WebRender
 * GL num rasterizador de software, e o Gecko volta para ele sozinho. O
 * GfxInfo do SODOS ja bloqueia o WebRender por hardware sem a placa; a recusa
 * aqui cobre o caso de a placa sumir entre os dois. */
#include "RenderCompositorSodos.h"
#include "SodosWindow.h"

#include <stdlib.h>
#include <string.h>

#include "GLContext.h"
#include "mozilla/gfx/2D.h"
#include "mozilla/gfx/Logging.h"
#include "mozilla/gfx/Swizzle.h"
#include "mozilla/webrender/RenderThread.h"
#include "mozilla/widget/CompositorWidget.h"
#include "nsDebug.h"
#include "nsPrintfCString.h"

// Log do port (/d//LOG//FIREFOX.LOG; nivel 1 = aviso, gravado na hora). O
// stderr do Firefox se perde no _exit, e o about:support nao mostra os
// graficos no SODOS.
extern "C" void sodos_log(int level, const char* fmt, ...);

namespace mozilla::wr {

/* static */
UniquePtr<RenderCompositor> RenderCompositorSodos::Create(
    const RefPtr<widget::CompositorWidget>& aWidget, nsACString& aError) {
  RefPtr<gl::GLContext> gl = RenderThread::Get()->SingletonGL();
  if (!gl || !gl->MakeCurrent()) {
    aError.AssignLiteral("RcSodos(sem contexto GL)");
    gfxCriticalNote << "SODOS: sem contexto GL para o WebRender";
    sodos_log(1, "gfx: RenderCompositorSodos sem contexto GL");
    return nullptr;
  }
  const char* r = reinterpret_cast<const char*>(gl->fGetString(LOCAL_GL_RENDERER));
  if (!r || strstr(r, "llvmpipe") || strstr(r, "softpipe") ||
      strstr(r, "Software")) {
    aError.Assign(nsPrintfCString("RcSodos(GL de software: %s)", r ? r : "?"));
    gfxCriticalNote << "SODOS: WebRender GL recusado, renderer " << (r ? r : "?");
    sodos_log(1, "gfx: WebRender GL recusado, renderer %s", r ? r : "?");
    return nullptr;
  }
  sodos_log(1, "gfx: WebRender pela placa: %s (%s)", r,
            reinterpret_cast<const char*>(gl->fGetString(LOCAL_GL_VERSION)));
  return MakeUnique<RenderCompositorSodos>(std::move(gl), aWidget);
}

RenderCompositorSodos::RenderCompositorSodos(
    RefPtr<gl::GLContext>&& aGL, const RefPtr<widget::CompositorWidget>& aWidget)
    : RenderCompositor(aWidget), mGL(aGL) {
  MOZ_ASSERT(mGL);
  // GL de mesa le BGRA sempre; o GLES so com a extensao.
  mBgra = !mGL->IsGLES() ||
          mGL->IsExtensionSupported(gl::GLContext::EXT_read_format_bgra);
  // G4d-1: GL_AMD_pinned_memory (o radeonsi a tem quando o winsys aceita
  // memoria do programa: ac_drm_create_bo_from_user_mem -> KG_RAM). O
  // contexto e core: a lista vem pelo glGetStringi. Desligado por padrao
  // (2026-12-14): a CPU lia linhas velhas da cache, e a copia na RAM, que o
  // WIN mostra com um menu aberto, ficava minutos atrasada e aos pedacos
  // (docs/GPU.md, G4d-1). SODOS_PINO=1 no D:\SODOS\ENV.TXT liga.
  const char* env = getenv("SODOS_PINO");
  if (mBgra && env && env[0] == '1') {
    GLint n = 0;
    mGL->fGetIntegerv(LOCAL_GL_NUM_EXTENSIONS, &n);
    for (GLint i = 0; i < n && !mPinoOk; i++) {
      const char* e =
          reinterpret_cast<const char*>(mGL->fGetStringi(LOCAL_GL_EXTENSIONS, i));
      mPinoOk = e && !strcmp(e, "GL_AMD_pinned_memory");
    }
    if (!n) {  // contexto de compatibilidade: a lista numa string so
      const char* e =
          reinterpret_cast<const char*>(mGL->fGetString(LOCAL_GL_EXTENSIONS));
      mPinoOk = e && strstr(e, "GL_AMD_pinned_memory");
    }
  }
  sodos_log(1, "gfx: leitura do quadro %s",
            mPinoOk ? "direto no buffer do widget (GL_AMD_pinned_memory)"
                    : "pela copia do glReadPixels (sem GL_AMD_pinned_memory)");
  mVramOk = IniciaVram();
}

RenderCompositorSodos::~RenderCompositorSodos() {
  if (mGL->MakeCurrent()) {
    DesligaVram();
    SoltaBo();
    SoltaPino();
    SoltaFbo();
  }
}

void RenderCompositorSodos::SoltaPino() {
  if (mPino) {
    mGL->fDeleteBuffers(1, &mPino);
    mPino = 0;
  }
  mPinoBuf = nullptr;
  mPinoTam = 0;
  mPinoDt = nullptr;  // so agora a memoria pode ser solta
}

/* O buffer do widget como buffer da placa. Um por buffer: so muda quando a
 * janela muda de tamanho (o SodosWindow aloca outro). Falhou uma vez, o
 * caminho fica desligado e a leitura volta ao glReadPixels comum. */
bool RenderCompositorSodos::PreparaPino(gfx::DrawTarget* aDt, uint8_t* aBuf,
                                        size_t aTam) {
  if (!mPinoOk) {
    return false;
  }
  if (mPino && aBuf == mPinoBuf && aTam == mPinoTam) {
    return true;
  }
  SoltaPino();
  if ((uintptr_t)aBuf & 4095u) {
    sodos_log(1, "gfx: buffer do widget fora de pagina (%p): leitura comum", aBuf);
    mPinoOk = false;
    return false;
  }
  size_t tam = (aTam + 4095u) & ~size_t(4095u);
  while (mGL->fGetError()) {
  }
  mGL->fGenBuffers(1, &mPino);
  mGL->fBindBuffer(LOCAL_GL_EXTERNAL_VIRTUAL_MEMORY_BUFFER_AMD, mPino);
  mGL->fBufferData(LOCAL_GL_EXTERNAL_VIRTUAL_MEMORY_BUFFER_AMD, GLsizeiptr(tam),
                   aBuf, LOCAL_GL_STREAM_READ);
  mGL->fBindBuffer(LOCAL_GL_EXTERNAL_VIRTUAL_MEMORY_BUFFER_AMD, 0);
  GLenum err = mGL->fGetError();
  if (err) {
    sodos_log(1, "gfx: GL_AMD_pinned_memory falhou (0x%x, %zu bytes): leitura comum",
              err, tam);
    mGL->fDeleteBuffers(1, &mPino);
    mPino = 0;
    mPinoOk = false;
    return false;
  }
  mPinoBuf = aBuf;
  mPinoTam = aTam;
  mPinoDt = aDt;
  sodos_log(1, "gfx: buffer do widget registrado na placa: %p, %zu KB", aBuf,
            tam / 1024);
  return true;
}

void RenderCompositorSodos::SoltaFbo() {
  if (mFbo) {
    mGL->fDeleteFramebuffers(1, &mFbo);
  }
  if (mCor) {
    mGL->fDeleteRenderbuffers(1, &mCor);
  }
  if (mFundo) {
    mGL->fDeleteRenderbuffers(1, &mFundo);
  }
  mFbo = mCor = mFundo = 0;
  mTam = LayoutDeviceIntSize();
}

bool RenderCompositorSodos::PreparaFbo(const LayoutDeviceIntSize& aSize) {
  if (mFbo && aSize == mTam) {
    return true;
  }
  SoltaFbo();
  int w = std::max(aSize.width, 1), h = std::max(aSize.height, 1);
  mGL->fGenFramebuffers(1, &mFbo);
  mGL->fGenRenderbuffers(1, &mCor);
  mGL->fGenRenderbuffers(1, &mFundo);
  mGL->fBindRenderbuffer(LOCAL_GL_RENDERBUFFER, mCor);
  mGL->fRenderbufferStorage(LOCAL_GL_RENDERBUFFER, LOCAL_GL_RGBA8, w, h);
  mGL->fBindRenderbuffer(LOCAL_GL_RENDERBUFFER, mFundo);
  mGL->fRenderbufferStorage(LOCAL_GL_RENDERBUFFER, LOCAL_GL_DEPTH24_STENCIL8, w,
                            h);
  mGL->fBindRenderbuffer(LOCAL_GL_RENDERBUFFER, 0);
  mGL->fBindFramebuffer(LOCAL_GL_FRAMEBUFFER, mFbo);
  mGL->fFramebufferRenderbuffer(LOCAL_GL_FRAMEBUFFER, LOCAL_GL_COLOR_ATTACHMENT0,
                                LOCAL_GL_RENDERBUFFER, mCor);
  mGL->fFramebufferRenderbuffer(LOCAL_GL_FRAMEBUFFER,
                                LOCAL_GL_DEPTH_STENCIL_ATTACHMENT,
                                LOCAL_GL_RENDERBUFFER, mFundo);
  GLenum st = mGL->fCheckFramebufferStatus(LOCAL_GL_FRAMEBUFFER);
  if (st != LOCAL_GL_FRAMEBUFFER_COMPLETE) {
    gfxCriticalNote << "SODOS: FBO do WebRender incompleto " << gfx::hexa(st)
                    << " " << w << "x" << h;
    sodos_log(1, "gfx: FBO do WebRender incompleto 0x%x %dx%d", st, w, h);
    SoltaFbo();
    return false;
  }
  mTam = aSize;
  mNovo = true;
  return true;
}

bool RenderCompositorSodos::BeginFrame() {
  if (!mGL->MakeCurrent()) {
    gfxCriticalNote << "SODOS: MakeCurrent falhou, quadro perdido";
    return false;
  }
  if (!PreparaFbo(GetBufferSize())) {
    return false;
  }
  mGL->fBindFramebuffer(LOCAL_GL_FRAMEBUFFER, mFbo);
  mIni = TimeStamp::Now();
  return true;
}

void RenderCompositorSodos::Resume(const TimeStamp& aAgora) {
  if (mResumo.IsNull()) {
    mResumo = aAgora;
    return;
  }
  double seg = (aAgora - mResumo).ToSeconds();
  if (seg < 3.0 || mNoResumo < 10) {
    return;
  }
  double n = mNoResumo;
  sodos_log(2,  // INFO: so no FIREFOX.LOG, nao no console
            "gfx: WebRender GL %dx%d: %.1f quadros/s; ms medio/max: render "
            "%.1f/%.1f, leitura %.1f/%.1f, entrega %.1f/%.1f, intervalo "
            "%.1f/%.1f; %.0f%% da janela lida por quadro; %u lidos direto, %u pela "
            "VRAM",
            mTam.width, mTam.height, n / seg, mRender.soma / n, mRender.max,
            mLeitura.soma / n, mLeitura.max, mEntrega.soma / n, mEntrega.max,
            mIntervalo.soma / n, mIntervalo.max,
            100.0 * mPixels / (n * std::max(1, mTam.width * mTam.height)),
            mPinoQuadros, mVramQuadros);
  mPinoQuadros = 0;
  mVramQuadros = 0;
  mRender = mLeitura = mEntrega = mIntervalo = Medida();
  mNoResumo = 0;
  mPixels = 0;
  mResumo = aAgora;
}

LayoutDeviceIntSize RenderCompositorSodos::GetBufferSize() {
  return mWidget->GetClientSize();
}

/* ---------- G4d, etapa J4: o quadro num BO da VRAM ----------
 * O kernel (k_gui_win_gpu*), o k_gpu e as funcoes do GL_EXT_memory_object(_fd)
 * vem por nome: num kernel antigo ou sem a extensao fica o caminho da RAM. */
namespace {
struct KGpu {  // = struct k_gpu do so.h
  unsigned long long va, cpu, tam;
  unsigned flags;
  int id;
  unsigned seq, ctx;
  unsigned long long desloc;
  unsigned pad[2];
};
const int kKgVram = 1, kKgSolta = 3;
const unsigned kFdKgpu = 7000;  // = SODOS_FD_KGPU do ac_linux_drm_sodos.c
const GLenum kOpaqueFd = 0x9586;  // GL_HANDLE_TYPE_OPAQUE_FD_EXT
int (*sWinGpu)(int, int, unsigned, unsigned);
int (*sWinGpuPresent)(int);
void (*sCriaMem)(GLsizei, GLuint*);
void (*sApagaMem)(GLsizei, const GLuint*);
void (*sImportaFd)(GLuint, GLuint64, GLenum, GLint);
void (*sBufferMem)(GLenum, GLsizeiptr, GLuint, GLuint64);
}  // namespace
}  // namespace mozilla::wr

extern "C" int k_gpu(int op, void* arg);
extern "C" void* k_dl_sym(int handle, const char* name, const void* caller);
extern "C" void* sodos_mesa_eglGetProcAddress(const char* name) __attribute__((weak));

namespace mozilla::wr {

bool RenderCompositorSodos::IniciaVram() {
  const char* env = getenv("SODOS_VRAM");
  if ((env && env[0] == '0') || !mBgra) {
    return false;
  }
  sWinGpu = (int (*)(int, int, unsigned, unsigned))k_dl_sym(0, "k_gui_win_gpu", 0);
  sWinGpuPresent = (int (*)(int))k_dl_sym(0, "k_gui_win_gpu_present", 0);
  if (!sWinGpu || !sWinGpuPresent || !k_dl_sym(0, "k_gui_win_gpu_furos", 0)) {
    sodos_log(1, "gfx: kernel sem k_gui_win_gpu_furos: quadro pela RAM");
    return false;
  }
  bool ext = false;
  GLint n = 0;
  mGL->fGetIntegerv(LOCAL_GL_NUM_EXTENSIONS, &n);
  for (GLint i = 0; i < n && !ext; i++) {
    const char* e =
        reinterpret_cast<const char*>(mGL->fGetStringi(LOCAL_GL_EXTENSIONS, i));
    ext = e && !strcmp(e, "GL_EXT_memory_object_fd");
  }
  if (!sodos_mesa_eglGetProcAddress) {
    return false;
  }
  sCriaMem = (void (*)(GLsizei, GLuint*))sodos_mesa_eglGetProcAddress(
      "glCreateMemoryObjectsEXT");
  sApagaMem = (void (*)(GLsizei, const GLuint*))sodos_mesa_eglGetProcAddress(
      "glDeleteMemoryObjectsEXT");
  sImportaFd = (void (*)(GLuint, GLuint64, GLenum, GLint))
      sodos_mesa_eglGetProcAddress("glImportMemoryFdEXT");
  sBufferMem = (void (*)(GLenum, GLsizeiptr, GLuint, GLuint64))
      sodos_mesa_eglGetProcAddress("glBufferStorageMemEXT");
  if (!ext || !sCriaMem || !sApagaMem || !sImportaFd || !sBufferMem) {
    sodos_log(1, "gfx: sem GL_EXT_memory_object_fd (%d): quadro pela RAM", ext);
    return false;
  }
  sodos_log(1, "gfx: quadro direto da VRAM disponivel (SET SODOS_VRAM=0 desliga)");
  return true;
}

void RenderCompositorSodos::SoltaBo() {
  if (mPbo) {
    mGL->fDeleteBuffers(1, &mPbo);
  }
  if (mMem) {
    sApagaMem(1, &mMem);
  }
  mPbo = mMem = 0;
  if (mBo > 0) {
    mGL->fFinish();  // a placa nao usa mais o BO
    KGpu g;
    memset(&g, 0, sizeof(g));
    g.id = mBo;
    k_gpu(kKgSolta, &g);
  }
  mBo = 0;
  mBoTam = gfx::IntSize();
  mBoPitch = 0;
}

/* BO linear na VRAM do tamanho da janela, importado no Mesa como memory
 * object e ligado a um PBO. Falhou: o caminho da VRAM fica desligado. */
bool RenderCompositorSodos::CriaBo(const gfx::IntSize& aTam) {
  SoltaBo();
  const uint32_t pitch = (uint32_t(aTam.width) + 63u) & ~63u;
  const uint64_t tam =
      (uint64_t(pitch) * uint64_t(aTam.height) * 4u + 4095u) & ~uint64_t(4095u);
  KGpu g;
  memset(&g, 0, sizeof(g));
  g.tam = tam;
  int r = k_gpu(kKgVram, &g);
  if (r < 0 || g.id <= 0) {
    // sem a placa agora (WIN ao fundo, driver trocado) ou sem VRAM: tenta de
    // novo daqui a pouco
    sodos_log(1, "gfx: KG_VRAM de %llu KB falhou (%d): quadro pela RAM por 5 s",
              (unsigned long long)(tam / 1024), r);
    mVramDepois = TimeStamp::Now() + TimeDuration::FromSeconds(5);
    return false;
  }
  mBo = g.id;
  while (mGL->fGetError()) {
  }
  sCriaMem(1, &mMem);
  sImportaFd(mMem, tam, kOpaqueFd, GLint(kFdKgpu + unsigned(mBo)));
  mGL->fGenBuffers(1, &mPbo);
  mGL->fBindBuffer(LOCAL_GL_PIXEL_PACK_BUFFER, mPbo);
  sBufferMem(LOCAL_GL_PIXEL_PACK_BUFFER, GLsizeiptr(tam), mMem, 0);
  mGL->fBindBuffer(LOCAL_GL_PIXEL_PACK_BUFFER, 0);
  GLenum err = mGL->fGetError();
  if (err) {
    sodos_log(1, "gfx: import do BO %d no Mesa falhou (0x%x): quadro pela RAM", mBo,
              err);
    SoltaBo();
    mVramOk = false;
    return false;
  }
  mBoTam = aTam;
  mBoPitch = pitch;
  mBoNovo = true;
  mBoRegistrado = false;  // a janela ainda aponta o BO velho: liga de novo
  sodos_log(1, "gfx: BO %d na VRAM para o quadro: %dx%d, pitch %u", mBo,
            aTam.width, aTam.height, pitch);
  return true;
}

/* A janela volta aos pixels da RAM (que o quadro deste EndFrame acabou de
 * encher inteiros). */
void RenderCompositorSodos::DesligaVram() {
  if (mVramId == -2) {
    return;
  }
  if (nsIWidget* rw = mWidget->RealWidget()) {
    widget::sodos::GpuLiga(rw, false);
  }
  sWinGpu(mVramId, 0, 0, 0);
  mVramId = -2;
  mBoRegistrado = false;
  mRamPendente.SetEmpty();
}

bool RenderCompositorSodos::LeRam(LayoutDeviceIntRegion sujo, double* aPixels) {
  const LayoutDeviceIntRect tudo(LayoutDeviceIntPoint(), mTam);
  RefPtr<gfx::DrawTarget> dt = mWidget->StartRemoteDrawingInRegion(sujo);
  if (!dt) {
    return false;
  }
  uint8_t* data = nullptr;
  gfx::IntSize tamDt;
  int32_t stride = 0;
  gfx::SurfaceFormat fmt = gfx::SurfaceFormat::UNKNOWN;
  if (!dt->LockBits(&data, &tamDt, &stride, &fmt) ||
      (fmt != gfx::SurfaceFormat::B8G8R8A8 &&
       fmt != gfx::SurfaceFormat::B8G8R8X8) ||
      (stride & 3)) {
    if (data) {
      dt->ReleaseBits(data);
    }
    gfxCriticalNoteOnce << "SODOS: buffer do widget sem acesso direto";
    mWidget->EndRemoteDrawingInRegion(dt, sujo);
    return false;
  }
  // Buffer novo (janela recriada, outro tamanho): o que estava nele nao e o
  // quadro anterior, entao vai tudo.
  if (data != mUltimoBuf) {
    sujo = tudo;
    mUltimoBuf = data;
  }
  // O buffer do SodosWindow e a janela inteira; se vier so a area suja (como
  // o SWGL admite), as coordenadas sao relativas a ela.
  gfx::IntPoint desl;
  if (tamDt != mTam.ToUnknownSize()) {
    desl = sujo.GetBounds().TopLeft().ToUnknownPoint();
  }
  const gfx::IntRect limite(desl, tamDt);

  // G4d-1: a placa escreve direto no buffer do widget (o "ponteiro" do
  // glReadPixels vira deslocamento dentro do buffer pinned).
  const bool pino =
      PreparaPino(dt, data, size_t(stride) * size_t(tamDt.height));
  mGL->fBindFramebuffer(LOCAL_GL_FRAMEBUFFER, mFbo);
  mGL->fPixelStorei(LOCAL_GL_PACK_ALIGNMENT, 4);
  mGL->fPixelStorei(LOCAL_GL_PACK_ROW_LENGTH, stride / 4);
  if (pino) {
    mGL->fBindBuffer(LOCAL_GL_PIXEL_PACK_BUFFER, mPino);
  }
  for (auto it = sujo.RectIter(); !it.Done(); it.Next()) {
    gfx::IntRect r = it.Get().ToUnknownRect().Intersect(limite);
    if (r.IsEmpty()) {
      continue;
    }
    *aPixels += double(r.width) * r.height;
    uint8_t* dst = data + size_t(r.y - desl.y) * stride + size_t(r.x - desl.x) * 4;
    mGL->fReadPixels(r.x, r.y, r.width, r.height,
                     mBgra ? LOCAL_GL_BGRA : LOCAL_GL_RGBA,
                     LOCAL_GL_UNSIGNED_BYTE,
                     pino ? reinterpret_cast<void*>(dst - data) : dst);
    if (!mBgra) {
      gfx::SwizzleData(dst, stride, gfx::SurfaceFormat::R8G8B8A8, dst, stride,
                       gfx::SurfaceFormat::B8G8R8A8, r.Size());
    }
  }
  mGL->fPixelStorei(LOCAL_GL_PACK_ROW_LENGTH, 0);
  if (pino) {
    // a placa tem de terminar de escrever antes do Compose ler
    mGL->fBindBuffer(LOCAL_GL_PIXEL_PACK_BUFFER, 0);
    GLsync f = mGL->fFenceSync(LOCAL_GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    if (f) {
      mGL->fClientWaitSync(f, LOCAL_GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
      mGL->fDeleteSync(f);
    } else {
      mGL->fFinish();
    }
    mPinoQuadros++;
  }
  dt->ReleaseBits(data);
  mWidget->EndRemoteDrawingInRegion(dt, sujo);
  if (sujo.Contains(tudo)) {
    mRamOk = true;
  }
  return true;
}

RenderedFrameId RenderCompositorSodos::EndFrame(
    const nsTArray<DeviceIntRect>& aDirtyRects) {
  RenderedFrameId frameId = GetNextRenderFrameId();
  const TimeStamp tFim = TimeStamp::Now();
  const LayoutDeviceIntRect tudo(LayoutDeviceIntPoint(), mTam);
  if (tudo.IsEmpty()) {
    return frameId;
  }

  // O que voltou a ser desenhado. Com o FBO novo, tudo; lista vazia e o
  // aviso do WebRender de que nada mudou (pode pular o present).
  LayoutDeviceIntRegion sujo;
  if (mNovo) {
    sujo = tudo;
    mRamOk = false;  // o buffer do widget tambem e de outro tamanho
  } else {
    for (const DeviceIntRect& r : aDirtyRects) {
      sujo.OrWith(LayoutDeviceIntRect(r.min.x, r.min.y, r.width(), r.height())
                      .Intersect(tudo));
    }
  }
  mNovo = false;

  // J4: a janela de topo vai pela VRAM (os menus e dialogos por cima, os
  // furos, continuam pela RAM).
  nsIWidget* rw = mWidget->RealWidget();
  int id = -2;
  gfx::IntSize tamSup;
  uint32_t geracao = 0;
  AutoTArray<gfx::IntRect, 8> furos;
  bool vram = mVramOk && rw &&
              (mVramDepois.IsNull() || TimeStamp::Now() >= mVramDepois) &&
              widget::sodos::GpuAlvo(rw, &id, &tamSup, &geracao, &furos) &&
              tamSup == mTam.ToUnknownSize();
  if (vram && (!mBo || mBoTam != tamSup)) {
    vram = CriaBo(tamSup);
  }
  if (vram && mVramId != -2 && mVramId != id) {
    vram = false;  // a janela mudou de superficie: recomeca pela RAM
  }
  if (sujo.IsEmpty() && !(vram && mBoNovo)) {
    return frameId;
  }

  const TimeStamp tA = TimeStamp::Now();
  double pixels = 0;
  bool entregue = true;
  TimeStamp tB = tA, tC = tA;
  if (vram) {
    // o BO recebe o que mudou (tudo se e novo), lido em linhas de mBoPitch
    LayoutDeviceIntRegion bo = mBoNovo ? LayoutDeviceIntRegion(tudo) : sujo;
    tB = TimeStamp::Now();
    mGL->fBindFramebuffer(LOCAL_GL_FRAMEBUFFER, mFbo);
    mGL->fPixelStorei(LOCAL_GL_PACK_ALIGNMENT, 4);
    mGL->fPixelStorei(LOCAL_GL_PACK_ROW_LENGTH, GLint(mBoPitch));
    mGL->fBindBuffer(LOCAL_GL_PIXEL_PACK_BUFFER, mPbo);
    for (auto it = bo.RectIter(); !it.Done(); it.Next()) {
      gfx::IntRect r = it.Get().ToUnknownRect();
      pixels += double(r.width) * r.height;
      mGL->fReadPixels(r.x, r.y, r.width, r.height, LOCAL_GL_BGRA,
                       LOCAL_GL_UNSIGNED_BYTE,
                       reinterpret_cast<void*>(
                           (uintptr_t(r.y) * mBoPitch + uintptr_t(r.x)) * 4u));
    }
    mGL->fBindBuffer(LOCAL_GL_PIXEL_PACK_BUFFER, 0);
    mGL->fPixelStorei(LOCAL_GL_PACK_ROW_LENGTH, 0);
    // a SDMA do WIN le o BO: a placa tem de ter terminado
    GLsync f = mGL->fFenceSync(LOCAL_GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    if (f) {
      mGL->fClientWaitSync(f, LOCAL_GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
      mGL->fDeleteSync(f);
    } else {
      mGL->fFinish();
    }
    mBoNovo = false;
    tC = TimeStamp::Now();
    int pr = -3;
    if (mVramId != id || !mBoRegistrado) {
      widget::sodos::GpuLiga(rw, true);
      int r = sWinGpu(id, mBo, mBoPitch, uint32_t(mBoTam.height));
      if (r < 0) {
        sodos_log(1, "gfx: k_gui_win_gpu(%d, BO %d) = %d: quadro pela RAM por 5 s",
                  id, mBo, r);
        if (mVramId == -2) {
          widget::sodos::GpuLiga(rw, false);
        }
      } else {
        if (mVramId != id) {
          sodos_log(1, "gfx: janela %d mostrada direto da VRAM (BO %d)", id, mBo);
        }
        mVramId = id;
        mBoRegistrado = true;
      }
    }
    if (mVramId == id && mBoRegistrado) {
      pr = sWinGpuPresent(id);
    }
    // A RAM recebe so os furos (o que mudou neles, ou todos se mudaram) e,
    // uma vez, o quadro inteiro (base para o prtsc e para voltar a RAM). Com
    // a placa parada (menu do WIN aberto) recebe tambem o que mudou.
    LayoutDeviceIntRegion ram;
    for (const gfx::IntRect& r : furos) {
      ram.OrWith(LayoutDeviceIntRect::FromUnknownRect(r));
    }
    if (geracao == mGeracao) {
      ram.AndWith(sujo);
    }
    mGeracao = geracao;
    mRamPendente.OrWith(sujo);
    const TimeStamp agora = TimeStamp::Now();
    if (pr < 0 || mRamUltima.IsNull() ||
        (agora - mRamUltima).ToMilliseconds() >= 500.0) {
      ram.OrWith(mRamPendente);
    }
    if (pr < 0) {
      if (!mSuspenso) {
        sodos_log(1, "gfx: a placa parou de copiar a janela (%d): quadro tambem pela RAM",
                  pr);
      }
      mSuspenso = true;
    } else {
      if (mSuspenso) {
        sodos_log(1, "gfx: a placa voltou a copiar a janela");
      }
      mSuspenso = false;
      mVramQuadros++;
    }
    // -3 sem a placa, -1 o kernel largou o BO (copia falhou): volta a RAM
    const bool sai = pr == -3 || pr == -1 || mVramId != id || !mBoRegistrado;
    if (sai) {
      ram = tudo;  // sem a placa: a RAM inteira, e a janela volta a ela
    }
    if (!mRamOk) {
      ram = tudo;
    }
    if (!ram.IsEmpty()) {
      entregue = LeRam(ram, &pixels);
      if (entregue) {
        if (ram.Contains(mRamPendente)) {
          mRamUltima = agora;
        }
        mRamPendente.SubOut(ram);
      }
    }
    if (sai) {
      DesligaVram();
      SoltaBo();
      mSuspenso = false;
      mVramDepois = TimeStamp::Now() + TimeDuration::FromSeconds(5);
    }
  } else {
    // sem a VRAM (ou saindo dela): o quadro pela RAM; ao sair, inteiro
    if (mVramId != -2) {
      sujo = tudo;
    }
    tB = TimeStamp::Now();
    entregue = LeRam(sujo, &pixels);
    tC = TimeStamp::Now();
    DesligaVram();
  }
  const TimeStamp tD = TimeStamp::Now();
  if (!entregue) {
    return frameId;
  }

  if (!mIni.IsNull()) {
    mRender.Soma((tFim - mIni).ToMilliseconds());
  }
  if (!mIniAnterior.IsNull() && !mIni.IsNull()) {
    mIntervalo.Soma((mIni - mIniAnterior).ToMilliseconds());
  }
  mIniAnterior = mIni;
  mLeitura.Soma((tC - tB).ToMilliseconds());
  mEntrega.Soma((tB - tA).ToMilliseconds() + (tD - tC).ToMilliseconds());
  mPixels += pixels;
  mNoResumo++;
  Resume(tD);

  if (mQuadros++ < 3) {
    gfx::IntRect b = sujo.GetBounds().ToUnknownRect();
    sodos_log(1, "gfx: WebRender GL quadro %u, %dx%d, lido %dx%d%s%s", mQuadros,
              mTam.width, mTam.height, b.width, b.height,
              mBgra ? " (BGRA)" : " (RGBA)", vram ? " pela VRAM" : "");
  }
  return frameId;
}

}  // namespace mozilla::wr
