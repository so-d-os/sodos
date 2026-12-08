/* RenderCompositorSodos.h - WebRender pela placa no SODOS (docs/GPU.md, G4).
 *
 * Compilado pelo gfx/webrender_bindings (patch 0021), que o escolhe no lugar
 * do RenderCompositorOGL: no SODOS nao ha janela EGL. O WebRender desenha num
 * FBO do contexto EGL sem janela do RenderThread (radeonsi na RX 570), e no
 * fim do quadro as areas sujas voltam por glReadPixels para o buffer do widget
 * (o mesmo StartRemoteDrawingInRegion do SWGL), de onde o SodosWindow compoe
 * para o WIN. */
#ifndef MOZILLA_GFX_RENDERCOMPOSITOR_SODOS_H
#define MOZILLA_GFX_RENDERCOMPOSITOR_SODOS_H

#include "GLTypes.h"
#include "Units.h"
#include "mozilla/RefPtr.h"
#include "mozilla/TimeStamp.h"
#include "mozilla/webrender/RenderCompositor.h"

namespace mozilla::gfx {
class DrawTarget;
}

namespace mozilla::wr {

class RenderCompositorSodos final : public RenderCompositor {
 public:
  static UniquePtr<RenderCompositor> Create(
      const RefPtr<widget::CompositorWidget>& aWidget, nsACString& aError);

  RenderCompositorSodos(RefPtr<gl::GLContext>&& aGL,
                        const RefPtr<widget::CompositorWidget>& aWidget);
  virtual ~RenderCompositorSodos();

  bool BeginFrame() override;
  RenderedFrameId EndFrame(const nsTArray<DeviceIntRect>& aDirtyRects) override;
  void Pause() override {}
  bool Resume() override { return true; }

  gl::GLContext* gl() const override { return mGL; }
  LayoutDeviceIntSize GetBufferSize() override;

  // O FBO guarda o quadro anterior: o WebRender redesenha so o que mudou, e
  // so isso volta para a CPU.
  bool UsePartialPresent() override { return true; }
  uint32_t GetMaxPartialPresentRects() override { return 1; }
  bool ShouldDrawPreviousPartialPresentRegions() override { return true; }
  size_t GetBufferAge() const override { return mNovo ? 0 : 1; }

  // Linha 0 do FBO = linha de cima da janela: o glReadPixels ja sai na ordem
  // do buffer do widget, sem inverter.
  bool SurfaceOriginIsTopLeft() override { return true; }

 private:
  bool PreparaFbo(const LayoutDeviceIntSize& aSize);
  void SoltaFbo();
  bool PreparaPino(gfx::DrawTarget* aDt, uint8_t* aBuf, size_t aTam);
  void SoltaPino();
  // Le aRegiao do FBO para o buffer do widget e manda o SodosWindow compor
  // (o caminho de sempre). false: o widget nao deu o buffer.
  bool LeRam(LayoutDeviceIntRegion aRegiao, double* aPixels);

  // G4d/J4 (docs/GPU.md): o quadro vai para um BO na VRAM (k_gpu), lido por
  // um PBO importado no Mesa (GL_EXT_memory_object_fd com o "fd" 7000+id), e
  // o WIN copia o BO para a tela (k_gui_win_gpu). Os menus e dialogos por
  // cima sao furos: neles o quadro tambem vai para a RAM. SET SODOS_VRAM=0
  // desliga.
  bool IniciaVram();
  bool CriaBo(const gfx::IntSize& aTam);
  void SoltaBo();
  void DesligaVram();
  bool mVramOk = false;      // API do kernel, extensao e ponteiros presentes
  int mVramId = -2;          // janela do kernel com o BO ligado; -2 nenhuma
  int mBo = 0;               // id do k_gpu
  gfx::IntSize mBoTam;
  uint32_t mBoPitch = 0;     // pixels por linha
  GLuint mMem = 0, mPbo = 0;
  bool mBoNovo = true;       // o BO nao tem o quadro anterior
  bool mBoRegistrado = false;  // o kernel tem o mBo como a janela mVramId
  bool mRamOk = false;       // o buffer do widget tem um quadro inteiro
  uint32_t mGeracao = 0;     // dos furos ja lidos para a RAM
  uint32_t mVramQuadros = 0;
  // k_gui_win_gpu_present < 0: -4 menu do WIN aberto (a placa parou de
  // copiar; o quadro vai tambem para a RAM), -3 sem a placa (volta a RAM e
  // tenta a VRAM de novo em mVramDepois).
  bool mSuspenso = false;
  TimeStamp mVramDepois;
  // O que mudou no BO e a RAM ainda nao tem: vai para a RAM a cada 0,5 s
  // (pela placa, rapido), para o WIN ter um quadro recente quando precisar
  // da RAM (menu aberto, foto do arrasto, sem a placa).
  LayoutDeviceIntRegion mRamPendente;
  TimeStamp mRamUltima;

  // G4d-1 (docs/GPU.md): com GL_AMD_pinned_memory o buffer do widget vira um
  // buffer da placa (KG_RAM) e o glReadPixels escreve nele direto, sem a area
  // de staging nem a copia pela CPU. mPinoDt segura o DrawTarget (e com ele a
  // memoria) enquanto o buffer esta registrado na placa.
  bool mPinoOk = false;     // a extensao existe e nao falhou
  GLuint mPino = 0;
  uint8_t* mPinoBuf = nullptr;
  size_t mPinoTam = 0;
  RefPtr<gfx::DrawTarget> mPinoDt;
  uint32_t mPinoQuadros = 0;  // quadros lidos pelo caminho pinned no resumo

  RefPtr<gl::GLContext> mGL;
  GLuint mFbo = 0;
  GLuint mCor = 0;    // renderbuffer RGBA8
  GLuint mFundo = 0;  // renderbuffer DEPTH24_STENCIL8
  LayoutDeviceIntSize mTam;
  bool mNovo = true;  // FBO sem o quadro anterior: o proximo e inteiro
  bool mBgra = false; // glReadPixels direto em BGRA
  void* mUltimoBuf = nullptr;  // buffer do widget no ultimo quadro
  uint32_t mQuadros = 0;

  // Tempos por quadro (ms), resumidos no FIREFOX.LOG a cada ~3 s: render =
  // BeginFrame ate o EndFrame (o WebRender mandando o quadro a placa), leitura
  // = glReadPixels (espera a placa e copia), entrega = Start/EndRemoteDrawing
  // (o Compose do SodosWindow e o k_gui_pixels), intervalo = entre BeginFrames.
  struct Medida {
    double soma = 0, max = 0;
    void Soma(double v) {
      soma += v;
      if (v > max) max = v;
    }
  };
  void Resume(const TimeStamp& aAgora);
  TimeStamp mIni, mIniAnterior, mResumo;
  Medida mRender, mLeitura, mEntrega, mIntervalo;
  uint32_t mNoResumo = 0;
  double mPixels = 0;
};

}  // namespace mozilla::wr

#endif
