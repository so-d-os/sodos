// embedder_min.cc - FLUTMIN.EXE: roda um app Flutter AOT no engine do SODOS
// com o renderizador por software e grava o primeiro quadro em BMP.
//
//   FLUTMIN.EXE [pasta] [largura altura]
//
// A pasta (padrao D:\TEMP\FLUT) tem app.so (gen_snapshot app-aot-elf, ou o
// FLUTC.BAT) e flutter_assets\; o icudtl.dat vem dela ou de D:\FLUTTER\BIN.
// O quadro sai em <pasta>\QUADRO.BMP e o log em <pasta>\FLUTMIN.LOG. Sem
// app.so so testa a API (F2): Initialize/Shutdown sem subir a VM do Dart.
//
// Rodar pelo "command" (janela propria), nunca pela API do SODOS: ela roda a
// linha dentro do laco do WIN, e uma espera do engine congela o desktop.
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

#include "flutter/shell/platform/embedder/embedder.h"

static const char* nome(FlutterEngineResult r) {
  switch (r) {
    case kSuccess: return "kSuccess";
    case kInvalidLibraryVersion: return "kInvalidLibraryVersion";
    case kInvalidArguments: return "kInvalidArguments";
    case kInternalInconsistency: return "kInternalInconsistency";
  }
  return "?";
}

// Tudo vai tambem para <pasta>\FLUTMIN.LOG, com fflush por linha: se o
// programa travar, o log mostra ate onde foi. Rodar pelo "command" (janela
// propria), nunca pela API: ela roda dentro do laco do WIN e uma trava aqui
// congela o desktop.
static FILE* g_log = nullptr;
static std::mutex g_log_mu;
static std::atomic<const char*> g_etapa{"inicio"};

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

static std::mutex g_mu;
static std::condition_variable g_cv;
static int g_quadros = 0;
static std::string g_bmp;

// BMP de 32 bits de cima para baixo (altura negativa). O kN32 da Skia aqui e
// BGRA (SK_R32_SHIFT=16), a mesma ordem do BMP.
static bool grava_bmp(const std::string& path, const void* px, size_t row_bytes,
                      size_t w, size_t h) {
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return false;
  uint8_t hd[54];
  std::memset(hd, 0, sizeof(hd));
  uint32_t img = (uint32_t)(w * 4 * h);
  auto u32 = [&](int o, uint32_t v) { std::memcpy(hd + o, &v, 4); };
  auto u16 = [&](int o, uint16_t v) { std::memcpy(hd + o, &v, 2); };
  hd[0] = 'B';
  hd[1] = 'M';
  u32(2, 54 + img);
  u32(10, 54);
  u32(14, 40);
  u32(18, (uint32_t)w);
  u32(22, (uint32_t)(-(int32_t)h));
  u16(26, 1);
  u16(28, 32);
  u32(34, img);
  std::fwrite(hd, 1, 54, f);
  const uint8_t* p = static_cast<const uint8_t*>(px);
  for (size_t y = 0; y < h; y++) std::fwrite(p + y * row_bytes, 1, w * 4, f);
  std::fclose(f);
  return true;
}

static bool present(void* user, const void* allocation, size_t row_bytes, size_t height) {
  size_t w = row_bytes / 4;
  std::lock_guard<std::mutex> lk(g_mu);
  g_quadros++;
  if (g_quadros == 1) {
    const uint8_t* p = static_cast<const uint8_t*>(allocation);
    const uint8_t* c = p + (height / 2) * row_bytes + (w / 2) * 4;
    diz("quadro 1: %zu x %zu, pixel do centro BGRA=%02x %02x %02x %02x\n", w, height,
                c[0], c[1], c[2], c[3]);
    diz("BMP: %s\n", grava_bmp(g_bmp, allocation, row_bytes, w, height) ? g_bmp.c_str()
                                                                                : "falhou");
  }
  g_cv.notify_all();
  return true;
}

static void log_dart(const char* tag, const char* msg, void* user) {
  diz("[%s] %s\n", tag ? tag : "", msg);
}

static bool existe(const std::string& p) {
  FILE* f = std::fopen(p.c_str(), "rb");
  if (!f) return false;
  std::fclose(f);
  return true;
}

int main(int argc, char** argv) {
  std::string pasta = argc > 1 ? argv[1] : "D:\\TEMP\\FLUT";
  size_t w = argc > 3 ? (size_t)std::atoi(argv[2]) : 800;
  size_t h = argc > 3 ? (size_t)std::atoi(argv[3]) : 600;
  std::string assets = pasta + "\\flutter_assets";
  std::string icu = pasta + "\\icudtl.dat";
  if (!existe(icu)) icu = "D:\\FLUTTER\\BIN\\icudtl.dat";  // SDK (stage-sdk.sh)
  std::string app = pasta + "\\app.so";
  g_bmp = pasta + "\\QUADRO.BMP";
  g_log = std::fopen((pasta + "\\FLUTMIN.LOG").c_str(), "w");

  // Vigia: depois de 60 s registra a etapa presa e encerra o programa.
  std::thread([] {
    std::this_thread::sleep_for(std::chrono::seconds(60));
    diz("VIGIA: 60 s sem terminar, preso em: %s\n", g_etapa.load());
    std::_Exit(3);
  }).detach();

  diz("FLUTMIN: engine do Flutter no SODOS\n");
  diz("AOT: %s\n", FlutterEngineRunsAOTCompiledDartCode() ? "sim" : "nao");

  FlutterRendererConfig renderer;
  std::memset(&renderer, 0, sizeof(renderer));
  renderer.type = kSoftware;
  renderer.software.struct_size = sizeof(FlutterSoftwareRendererConfig);
  renderer.software.surface_present_callback = present;

  FlutterProjectArgs args;
  std::memset(&args, 0, sizeof(args));
  args.struct_size = sizeof(FlutterProjectArgs);
  args.assets_path = assets.c_str();
  args.icu_data_path = icu.c_str();
  args.log_message_callback = log_dart;

  g_etapa = "CreateAOTData";
  FlutterEngineAOTData aot = nullptr;
  bool tem_app = existe(app);
  if (tem_app) {
    FlutterEngineAOTDataSource src;
    std::memset(&src, 0, sizeof(src));
    src.type = kFlutterEngineAOTDataSourceTypeElfPath;
    src.elf_path = app.c_str();
    FlutterEngineResult r = FlutterEngineCreateAOTData(&src, &aot);
    diz("CreateAOTData(%s): %s\n", app.c_str(), nome(r));
    if (r != kSuccess) return 1;
    args.aot_data = aot;
  }

  g_etapa = "Initialize";
  FLUTTER_API_SYMBOL(FlutterEngine) engine = nullptr;
  auto t0 = std::chrono::steady_clock::now();
  FlutterEngineResult r = FlutterEngineInitialize(FLUTTER_ENGINE_VERSION, &renderer, &args,
                                                  nullptr, &engine);
  diz("Initialize: %s\n", nome(r));
  if (r != kSuccess) return 1;

  if (tem_app) {
    g_etapa = "RunInitialized";
    r = FlutterEngineRunInitialized(engine);
    diz("RunInitialized: %s\n", nome(r));
    if (r == kSuccess) {
      FlutterWindowMetricsEvent m;
      std::memset(&m, 0, sizeof(m));
      m.struct_size = sizeof(m);
      m.width = w;
      m.height = h;
      m.pixel_ratio = 1.0;
      g_etapa = "WindowMetrics";
      r = FlutterEngineSendWindowMetricsEvent(engine, &m);
      diz("WindowMetrics %zux%zu: %s\n", w, h, nome(r));

      g_etapa = "espera do primeiro quadro";
      std::unique_lock<std::mutex> lk(g_mu);
      bool ok = g_cv.wait_for(lk, std::chrono::seconds(30), [] { return g_quadros > 0; });
      auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - t0)
                    .count();
      if (ok) {
        diz("primeiro quadro em %lld ms\n", (long long)ms);
      } else {
        diz("nenhum quadro em 30 s\n");
      }
    }
  }

  g_etapa = "Shutdown";
  r = FlutterEngineShutdown(engine);
  diz("Shutdown: %s\n", nome(r));
  if (aot) FlutterEngineCollectAOTData(aot);
  diz("FIM\n");
  return 0;
}
