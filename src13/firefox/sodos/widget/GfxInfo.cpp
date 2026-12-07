/* GfxInfo.cpp - GfxInfo do SODOS: software, sem blocklist. Com a RX 570 ativa
 * (o WIN pelo WINGFX: AMDGFX.DLL com contextos e o BAR inteiro, o mesmo teste
 * do ac_drm_device_initialize do Mesa) o WebRender por hardware fica liberado,
 * e o RenderCompositorSodos desenha pela placa (docs/GPU.md, G4). Sem a placa,
 * o WebRender fica bloqueado e o Gecko usa o SWGL como antes. */
#include "GfxInfo.h"

#include "nsIGfxInfo.h"

extern "C" void* k_dl_sym(int handle, const char* name, const void* caller);
// Log do port (/d//LOG//FIREFOX.LOG; nivel 1 = aviso, gravado na hora).
extern "C" void sodos_log(int level, const char* fmt, ...);

namespace {

/* struct k_gpu_info do so.h (KG_INFO = 0); mude nos dois. */
struct KGpuInfo {
  unsigned versao;
  unsigned vram_mb;
  unsigned long long va_ini, va_fim;
  unsigned long long vram_livre;
  unsigned long long vis_livre;
  unsigned seq_enviado, seq_feito;
  unsigned bos;
  unsigned vram_cpu_mb;
  unsigned ctx_livres;
  unsigned pad[5];
};

/* A placa serve ao Mesa (radeonsi)? Pelo k_dl_sym: num kernel sem o k_gpu
 * (anterior ao build 378) a resposta e nao. */
bool PlacaGL() {
  static int (*kgpu)(int, void*) =
      reinterpret_cast<int (*)(int, void*)>(k_dl_sym(0, "k_gpu", nullptr));
  KGpuInfo in = {};
  int rc = kgpu ? kgpu(0, &in) : -99;
  bool ok = rc >= 0 && in.versao >= 4 && in.ctx_livres &&
            in.vram_cpu_mb >= in.vram_mb;
  static int sAvisos;
  if (sAvisos++ < 4) {
    sodos_log(1,
              "gfx: GfxInfo placa 3D %s (k_gpu %s, rc %d, versao %u, "
              "contextos %u, VRAM %u MB, CPU %u MB)",
              ok ? "sim" : "nao", kgpu ? "achado" : "ausente", rc, in.versao,
              in.ctx_livres, in.vram_mb, in.vram_cpu_mb);
  }
  return ok;
}

}  // namespace

namespace mozilla::widget {

nsresult GfxInfo::GetFeatureStatusImpl(
    int32_t aFeature, int32_t* aStatus, nsAString& aSuggestedDriverVersion,
    const nsTArray<RefPtr<GfxDriverInfo>>& aDriverInfo, nsACString& aFailureId,
    OperatingSystem* aOS) {
  if (aOS) {
    *aOS = GetOperatingSystem();
  }
  switch (aFeature) {
    case nsIGfxInfo::FEATURE_WEBRENDER:
      if (PlacaGL()) {
        *aStatus = nsIGfxInfo::FEATURE_STATUS_OK;
      } else {
        *aStatus = nsIGfxInfo::FEATURE_BLOCKED_DEVICE;
        aFailureId = "FEATURE_FAILURE_SODOS_SEM_PLACA_3D"_ns;
      }
      return NS_OK;
    // Fora da G4: o canvas 2D fica no Skia, como antes.
    case nsIGfxInfo::FEATURE_ACCELERATED_CANVAS2D:
      *aStatus = nsIGfxInfo::FEATURE_BLOCKED_DEVICE;
      aFailureId = "FEATURE_FAILURE_SODOS_CANVAS2D"_ns;
      return NS_OK;
    default:
      return GfxInfoBase::GetFeatureStatusImpl(aFeature, aStatus,
                                               aSuggestedDriverVersion,
                                               aDriverInfo, aFailureId, aOS);
  }
}

GfxInfo::GfxInfo() = default;
GfxInfo::~GfxInfo() = default;

#define GFXINFO_FAIL_STR(name)                        \
  NS_IMETHODIMP GfxInfo::name(nsAString& aValue) {    \
    return NS_ERROR_FAILURE;                          \
  }
#define GFXINFO_EMPTY_STR(name)                       \
  NS_IMETHODIMP GfxInfo::name(nsAString& aValue) {    \
    aValue.Truncate();                                \
    return NS_OK;                                     \
  }

GFXINFO_FAIL_STR(GetDWriteVersion)
GFXINFO_FAIL_STR(GetCleartypeParameters)
GFXINFO_FAIL_STR(GetAdapterDriver)
GFXINFO_FAIL_STR(GetAdapterDriver2)
GFXINFO_FAIL_STR(GetAdapterDriverDate)
GFXINFO_FAIL_STR(GetAdapterDriverDate2)
GFXINFO_FAIL_STR(GetAdapterSubsysID)
GFXINFO_FAIL_STR(GetAdapterSubsysID2)
GFXINFO_FAIL_STR(GetAdapterDescription2)
GFXINFO_FAIL_STR(GetAdapterDriverVendor2)
GFXINFO_EMPTY_STR(GetAdapterDriverVendor)
GFXINFO_EMPTY_STR(GetAdapterDriverVersion)
GFXINFO_EMPTY_STR(GetAdapterDriverVersion2)
GFXINFO_EMPTY_STR(GetAdapterVendorID)
GFXINFO_EMPTY_STR(GetAdapterVendorID2)
GFXINFO_EMPTY_STR(GetAdapterDeviceID)
GFXINFO_EMPTY_STR(GetAdapterDeviceID2)

NS_IMETHODIMP GfxInfo::GetAdapterDescription(nsAString& aValue) {
  if (PlacaGL()) {
    aValue.AssignLiteral("AMD Radeon RX 570 (SODOS, radeonsi)");
  } else {
    aValue.AssignLiteral("SODOS software");
  }
  return NS_OK;
}

NS_IMETHODIMP GfxInfo::GetDWriteEnabled(bool* aEnabled) {
  return NS_ERROR_FAILURE;
}

NS_IMETHODIMP GfxInfo::GetEmbeddedInFirefoxReality(bool* aValue) {
  *aValue = false;
  return NS_OK;
}

NS_IMETHODIMP GfxInfo::GetHasBattery(bool* aHasBattery) {
  return NS_ERROR_NOT_IMPLEMENTED;
}

NS_IMETHODIMP GfxInfo::GetWindowProtocol(nsAString& aValue) {
  return NS_ERROR_NOT_IMPLEMENTED;
}

NS_IMETHODIMP GfxInfo::GetTestType(nsAString& aValue) {
  return NS_ERROR_NOT_IMPLEMENTED;
}

NS_IMETHODIMP GfxInfo::GetAdapterRAM(uint32_t* aValue) {
  return NS_ERROR_FAILURE;
}

NS_IMETHODIMP GfxInfo::GetAdapterRAM2(uint32_t* aValue) {
  return NS_ERROR_FAILURE;
}

NS_IMETHODIMP GfxInfo::GetIsGPU2Active(bool* aValue) {
  return NS_ERROR_FAILURE;
}

NS_IMETHODIMP GfxInfo::GetDrmRenderDevice(nsACString& aValue) {
  return NS_ERROR_NOT_IMPLEMENTED;
}

const nsTArray<RefPtr<GfxDriverInfo>>& GfxInfo::GetGfxDriverInfo() {
  return *sDriverInfo;
}

}  // namespace mozilla::widget
