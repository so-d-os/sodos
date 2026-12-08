/*
 * video_capture_sodos.h - webcam USB do SODOS (k_cam_*, kernel/xhci.c) para o
 * libwebrtc do Firefox, no lugar do V4L2 (/dev/videoN nao existe no SODOS).
 *
 * build-browser64.sh copia este arquivo e o .cc para
 * third_party/libwebrtc/modules/video_capture/linux; o patch 0023 liga
 * WEBRTC_SODOS no video_capture_internal_impl_gn e faz o device_info_linux.cc
 * e o video_capture_linux.cc criarem estas classes.
 */
#ifndef MODULES_VIDEO_CAPTURE_LINUX_VIDEO_CAPTURE_SODOS_H_
#define MODULES_VIDEO_CAPTURE_LINUX_VIDEO_CAPTURE_SODOS_H_

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "modules/video_capture/device_info_impl.h"
#include "modules/video_capture/video_capture_defines.h"
#include "modules/video_capture/video_capture_impl.h"
#include "rtc_base/platform_thread.h"
#include "system_wrappers/include/clock.h"

namespace webrtc {
namespace videocapturemodule {

class DeviceInfoSodos : public DeviceInfoImpl {
 public:
  DeviceInfoSodos();
  ~DeviceInfoSodos() override;
  uint32_t NumberOfDevices() override;
  int32_t GetDeviceName(uint32_t deviceNumber,
                        char* deviceNameUTF8,
                        uint32_t deviceNameLength,
                        char* deviceUniqueIdUTF8,
                        uint32_t deviceUniqueIdUTF8Length,
                        char* productUniqueIdUTF8 = 0,
                        uint32_t productUniqueIdUTF8Length = 0,
                        pid_t* pid = 0,
                        bool* deviceIsPlaceholder = 0) override;
  int32_t CreateCapabilityMap(const char* deviceUniqueIdUTF8) override
      RTC_EXCLUSIVE_LOCKS_REQUIRED(_apiLock);
  int32_t DisplayCaptureSettingsDialogBox(const char*,
                                          const char*,
                                          void*,
                                          uint32_t,
                                          uint32_t) override {
    return -1;
  }
  int32_t Init() override { return 0; }
};

class VideoCaptureModuleSodos : public VideoCaptureImpl {
 public:
  explicit VideoCaptureModuleSodos(Clock* clock);
  ~VideoCaptureModuleSodos() override;
  int32_t Init(const char* deviceUniqueId);
  int32_t StartCapture(const VideoCaptureCapability& capability) override;
  int32_t StopCapture() override;
  bool CaptureStarted() override;
  int32_t CaptureSettings(VideoCaptureCapability& settings) override;

 private:
  bool CaptureProcess();

  PlatformThread capture_thread_;
  std::atomic<bool> quit_;
  int device_;               /* 1..k_cam_count() */
  bool started_;
  bool open_;                /* k_cam_open deu certo (fecha no StopCapture) */
  VideoCaptureCapability configured_;
  uint8_t* buf_;
  int buf_len_;
  int seq_;
  int64_t last_frame_ms_;
};

}  // namespace videocapturemodule
}  // namespace webrtc

#endif  // MODULES_VIDEO_CAPTURE_LINUX_VIDEO_CAPTURE_SODOS_H_
