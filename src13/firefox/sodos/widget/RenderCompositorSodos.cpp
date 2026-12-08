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
  // contexto e core: a lista vem pelo glGetStringi. SET SODOS_PINO=0 desliga.
  const char* env = getenv("SODOS_PINO");
  if (mBgra && !(env && env[0] == '0')) {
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
}

RenderCompositorSodos::~RenderCompositorSodos() {
  if (mGL->MakeCurrent()) {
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
  sodos_log(1,
            "gfx: WebRender GL %dx%d: %.1f quadros/s; ms medio/max: render "
            "%.1f/%.1f, leitura %.1f/%.1f, entrega %.1f/%.1f, intervalo "
            "%.1f/%.1f; %.0f%% da janela lida por quadro; %u lidos direto",
            mTam.width, mTam.height, n / seg, mRender.soma / n, mRender.max,
            mLeitura.soma / n, mLeitura.max, mEntrega.soma / n, mEntrega.max,
            mIntervalo.soma / n, mIntervalo.max,
            100.0 * mPixels / (n * std::max(1, mTam.width * mTam.height)),
            mPinoQuadros);
  mPinoQuadros = 0;
  mRender = mLeitura = mEntrega = mIntervalo = Medida();
  mNoResumo = 0;
  mPixels = 0;
  mResumo = aAgora;
}

LayoutDeviceIntSize RenderCompositorSodos::GetBufferSize() {
  return mWidget->GetClientSize();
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
  } else {
    for (const DeviceIntRect& r : aDirtyRects) {
      sujo.OrWith(LayoutDeviceIntRect(r.min.x, r.min.y, r.width(), r.height())
                      .Intersect(tudo));
    }
  }
  mNovo = false;
  if (sujo.IsEmpty()) {
    return frameId;
  }

  const TimeStamp tA = TimeStamp::Now();
  RefPtr<gfx::DrawTarget> dt = mWidget->StartRemoteDrawingInRegion(sujo);
  if (!dt) {
    return frameId;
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
    return frameId;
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

  const TimeStamp tB = TimeStamp::Now();
  double pixels = 0;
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
    pixels += double(r.width) * r.height;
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
  const TimeStamp tC = TimeStamp::Now();
  dt->ReleaseBits(data);
  mWidget->EndRemoteDrawingInRegion(dt, sujo);
  const TimeStamp tD = TimeStamp::Now();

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
    sodos_log(1, "gfx: WebRender GL quadro %u, %dx%d, lido %dx%d%s", mQuadros,
              mTam.width, mTam.height, b.width, b.height,
              mBgra ? " (BGRA)" : " (RGBA)");
  }
  return frameId;
}

}  // namespace mozilla::wr
