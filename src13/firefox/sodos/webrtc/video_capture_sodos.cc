/*
 * video_capture_sodos.cc - webcam USB do SODOS para o getUserMedia do Firefox
 * (ver video_capture_sodos.h).
 *
 * Aparelhos: k_cam_count() webcams, "sodos-cam-N" (N = 1..). Modos: o
 * k_cam_modes da escolhida (MJPEG = 1 ou YUY2 = 2, largura, altura e
 * intervalo em 100 ns); o DeviceInfoImpl escolhe o mais perto do pedido.
 *
 * Captura: o StartCapture liga a webcam no modo exato (k_cam_open) na thread
 * da API, e uma thread espera os quadros (k_cam_frame, ate 200 ms) e os
 * entrega ao IncomingFrame, que converte MJPEG ou YUY2 para I420 pelo libyuv
 * (o MJPEG da UVC sem tabela de Huffman usa as padrao do libjpeg). O
 * StopCapture junta a thread e desliga (k_cam_close). Se o kernel desligar a
 * webcam (aparelho saiu, ou 5 s sem leitura), a thread tenta ligar de novo a
 * cada 500 ms.
 *
 * Os k_cam_* sao procurados com k_dl_sym: num kernel sem eles nao ha webcam
 * e o resto do Firefox segue igual. A webcam e de um programa por vez: com o
 * WEBCAMV aberto, o k_cam_open devolve -2 e o getUserMedia falha.
 */
#include "modules/video_capture/linux/video_capture_sodos.h"

#include <time.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

#include "api/make_ref_counted.h"
#include "common_video/libyuv/include/webrtc_libyuv.h"
#include "modules/video_capture/video_capture_defines.h"
#include "rtc_base/logging.h"

extern "C" void* k_dl_sym(int handle, const char* name, const void* caller);
extern "C" void sodos_log(int level, const char* fmt, ...);

namespace webrtc {
namespace videocapturemodule {

namespace {

#define SODOS_CAM_MAX_MODES 64
#define SODOS_LOG_WARN 1
#define SODOS_LOG_INFO 2

struct KCam {
  bool done;
  int (*modes)(unsigned int* out, int max);
  int (*open)(int kind, int w, int h, int* maxlen);
  int (*frame)(void* buf, int max, int* seq, int timeout_ms);
  int (*close)(void);
  int (*select)(int n);
  int (*count)(int* sel);
};
KCam kcam;

bool KCamResolve() {
  if (!kcam.done) {
    kcam.modes = (int (*)(unsigned int*, int))k_dl_sym(0, "k_cam_modes", 0);
    kcam.open = (int (*)(int, int, int, int*))k_dl_sym(0, "k_cam_open", 0);
    kcam.frame = (int (*)(void*, int, int*, int))k_dl_sym(0, "k_cam_frame", 0);
    kcam.close = (int (*)(void))k_dl_sym(0, "k_cam_close", 0);
    kcam.select = (int (*)(int))k_dl_sym(0, "k_cam_select", 0);
    kcam.count = (int (*)(int*))k_dl_sym(0, "k_cam_count", 0);
    if (!kcam.modes || !kcam.open || !kcam.frame || !kcam.close) {
      kcam.open = nullptr;
      sodos_log(SODOS_LOG_WARN, "webcam: kernel sem k_cam_*");
    }
    kcam.done = true;
  }
  return kcam.open != nullptr;
}

/* Quantas webcams: k_cam_count, ou 1 se o kernel so tem os k_cam_* antigos
 * e o k_cam_modes responde. */
int KCamCount() {
  if (!KCamResolve()) return 0;
  if (kcam.count) {
    int n = kcam.count(nullptr);
    return n > 0 ? n : 0;
  }
  unsigned int m[4];
  return kcam.modes(m, 1) > 0 ? 1 : 0;
}

/* Escolhe a webcam n (1..) antes do k_cam_modes/k_cam_open. Com uma so ou
 * com uma transmitindo (-2), fica a que esta. */
void KCamSelect(int n) {
  if (kcam.select && kcam.count && kcam.count(nullptr) > 1) kcam.select(n);
}

/* "sodos-cam-N" -> N; 0 se nao e nosso. */
int DeviceFromId(const char* id) {
  int n = 0;
  if (!id || strncmp(id, "sodos-cam-", 10) != 0) return 0;
  for (id += 10; *id >= '0' && *id <= '9'; id++) n = n * 10 + (*id - '0');
  return n;
}

int KindOf(VideoType t) {
  if (t == VideoType::kMJPEG) return 1;
  if (t == VideoType::kYUY2) return 2;
  return 0;
}

int64_t NowMs() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

}  // namespace

/* ---------------- DeviceInfoSodos ---------------- */

DeviceInfoSodos::DeviceInfoSodos() : DeviceInfoImpl() {}

DeviceInfoSodos::~DeviceInfoSodos() {}

uint32_t DeviceInfoSodos::NumberOfDevices() {
  return (uint32_t)KCamCount();
}

int32_t DeviceInfoSodos::GetDeviceName(uint32_t deviceNumber,
                                       char* deviceNameUTF8,
                                       uint32_t deviceNameLength,
                                       char* deviceUniqueIdUTF8,
                                       uint32_t deviceUniqueIdUTF8Length,
                                       char* productUniqueIdUTF8,
                                       uint32_t productUniqueIdUTF8Length,
                                       pid_t* /*pid*/,
                                       bool* deviceIsPlaceholder) {
  int n = KCamCount();
  if ((int)deviceNumber >= n) return -1;
  char name[64], id[32];
  if (n == 1)
    snprintf(name, sizeof(name), "Webcam USB (SODOS)");
  else
    snprintf(name, sizeof(name), "Webcam USB %u (SODOS)", deviceNumber + 1);
  snprintf(id, sizeof(id), "sodos-cam-%u", deviceNumber + 1);
  if (deviceNameLength <= strlen(name) || deviceUniqueIdUTF8Length <= strlen(id))
    return -1;
  memset(deviceNameUTF8, 0, deviceNameLength);
  memset(deviceUniqueIdUTF8, 0, deviceUniqueIdUTF8Length);
  memcpy(deviceNameUTF8, name, strlen(name));
  memcpy(deviceUniqueIdUTF8, id, strlen(id));
  if (productUniqueIdUTF8 && productUniqueIdUTF8Length > 0)
    memset(productUniqueIdUTF8, 0, productUniqueIdUTF8Length);
  if (deviceIsPlaceholder) *deviceIsPlaceholder = false;
  return 0;
}

int32_t DeviceInfoSodos::CreateCapabilityMap(const char* deviceUniqueIdUTF8) {
  int dev = DeviceFromId(deviceUniqueIdUTF8);
  if (dev <= 0 || !KCamResolve()) return -1;

  unsigned int m[SODOS_CAM_MAX_MODES * 4];
  KCamSelect(dev);
  int n = kcam.modes(m, SODOS_CAM_MAX_MODES);
  if (n <= 0) {
    sodos_log(SODOS_LOG_WARN, "webcam: k_cam_modes = %d (outro programa com a webcam?)", n);
    return -1;
  }

  _captureCapabilities.clear();
  for (int i = 0; i < n; i++) {
    unsigned int kind = m[i * 4], w = m[i * 4 + 1], h = m[i * 4 + 2], ival = m[i * 4 + 3];
    VideoCaptureCapability cap;
    if (kind == 1)
      cap.videoType = VideoType::kMJPEG;
    else if (kind == 2)
      cap.videoType = VideoType::kYUY2;
    else
      continue;
    if (!w || !h) continue;
    cap.width = (int32_t)w;
    cap.height = (int32_t)h;
    cap.maxFPS = ival ? (int32_t)((10000000u + ival / 2) / ival) : 30;
    if (cap.maxFPS <= 0) cap.maxFPS = 1;
    cap.interlaced = false;
    _captureCapabilities.push_back(cap);
  }

  size_t len = strlen(deviceUniqueIdUTF8);
  _lastUsedDeviceNameLength = (uint32_t)len;
  _lastUsedDeviceName = reinterpret_cast<char*>(realloc(_lastUsedDeviceName, len + 1));
  memcpy(_lastUsedDeviceName, deviceUniqueIdUTF8, len + 1);

  sodos_log(SODOS_LOG_INFO, "webcam: %s com %d modos", deviceUniqueIdUTF8,
            (int)_captureCapabilities.size());
  return (int32_t)_captureCapabilities.size();
}

/* ---------------- VideoCaptureModuleSodos ---------------- */

VideoCaptureModuleSodos::VideoCaptureModuleSodos(Clock* clock)
    : VideoCaptureImpl(clock),
      quit_(false),
      device_(0),
      started_(false),
      open_(false),
      buf_(nullptr),
      buf_len_(0),
      seq_(0),
      last_frame_ms_(0) {}

VideoCaptureModuleSodos::~VideoCaptureModuleSodos() {
  StopCapture();
}

int32_t VideoCaptureModuleSodos::Init(const char* deviceUniqueIdUTF8) {
  device_ = DeviceFromId(deviceUniqueIdUTF8);
  if (device_ <= 0 || !KCamResolve() || device_ > KCamCount()) return -1;
  size_t len = strlen(deviceUniqueIdUTF8);
  _deviceUniqueId = new (std::nothrow) char[len + 1];
  if (!_deviceUniqueId) return -1;
  memcpy(_deviceUniqueId, deviceUniqueIdUTF8, len + 1);
  return 0;
}

int32_t VideoCaptureModuleSodos::StartCapture(const VideoCaptureCapability& capability) {
  if (started_) {
    if (capability == _requestedCapability) return 0;
    StopCapture();
  }
  if (!KCamResolve()) return -1;

  int kind = KindOf(capability.videoType);
  int maxlen = 0;
  KCamSelect(device_);
  int r = kcam.open(kind, capability.width, capability.height, &maxlen);
  if (r != 0) {
    sodos_log(SODOS_LOG_WARN, "webcam: k_cam_open(%d, %dx%d) = %d%s", kind, capability.width,
              capability.height, r, r == -2 ? " (outro programa esta com a webcam)" : "");
    return -1;
  }
  open_ = true;

  /* YUY2 tem w*h*2; MJPEG ate o maior quadro que o kernel informou */
  int need = capability.width * capability.height * 2;
  if (maxlen > need) need = maxlen;
  need += 4096;
  buf_ = new (std::nothrow) uint8_t[need];
  if (!buf_) {
    kcam.close();
    open_ = false;
    return -1;
  }
  buf_len_ = need;
  seq_ = 0;
  last_frame_ms_ = NowMs();
  configured_ = capability;
  _requestedCapability = capability;
  started_ = true;
  quit_ = false;

  sodos_log(SODOS_LOG_WARN, "webcam: ligada %s %dx%d %d q/s (buffer %d)",
            kind == 1 ? "MJPEG" : "YUY2", capability.width, capability.height,
            capability.maxFPS, need);

  capture_thread_ = PlatformThread::SpawnJoinable(
      [self = scoped_refptr<VideoCaptureModuleSodos>(this)] {
        while (self->CaptureProcess()) {
        }
      },
      "SodosCamThread", ThreadAttributes().SetPriority(ThreadPriority::kHigh));
  return 0;
}

bool VideoCaptureModuleSodos::CaptureProcess() {
  if (quit_) return false;
  int n = kcam.frame(buf_, buf_len_, &seq_, 200);
  if (quit_) return false;
  if (n > 0) {
    last_frame_ms_ = NowMs();
    IncomingFrame(buf_, (size_t)n, configured_);
    return true;
  }
  if (n < 0) {
    /* desligou (aparelho saiu ou o kernel parou o stream): tenta de novo */
    struct timespec ts = {0, 500 * 1000 * 1000};
    nanosleep(&ts, nullptr);
    if (quit_) return false;
    int maxlen = 0;
    int r = kcam.open(KindOf(configured_.videoType), configured_.width, configured_.height, &maxlen);
    if (r == 0) {
      seq_ = 0;
      sodos_log(SODOS_LOG_WARN, "webcam: religada");
    }
  } else if (NowMs() - last_frame_ms_ > 5000) {
    sodos_log(SODOS_LOG_WARN, "webcam: 5 s sem quadro");
    last_frame_ms_ = NowMs();
  }
  return true;
}

int32_t VideoCaptureModuleSodos::StopCapture() {
  if (!capture_thread_.empty()) {
    quit_ = true;
    capture_thread_.Finalize();
  }
  if (open_) {
    int r = kcam.close();
    open_ = false;
    sodos_log(SODOS_LOG_WARN, "webcam: desligada (k_cam_close = %d)", r);
  }
  delete[] buf_;
  buf_ = nullptr;
  buf_len_ = 0;
  started_ = false;
  _requestedCapability = VideoCaptureCapability();
  configured_ = VideoCaptureCapability();
  return 0;
}

bool VideoCaptureModuleSodos::CaptureStarted() {
  return started_;
}

int32_t VideoCaptureModuleSodos::CaptureSettings(VideoCaptureCapability& settings) {
  settings = _requestedCapability;
  return 0;
}

}  // namespace videocapturemodule
}  // namespace webrtc
