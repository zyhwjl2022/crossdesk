/*
 * Android controlled-side (host) peer.
 *
 * Uses the same signaling identity and MiniRTC transport as the controller,
 * but registers outgoing display plus input streams so desktop, iOS and web
 * controllers can join this device.
 */

#ifndef _HOST_PEER_H_
#define _HOST_PEER_H_

#include <jni.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include <mobile_device_trust.h>
#include <remote_action.h>

namespace crossdesk::android_host {

// Set by the library's JNI_OnLoad before any native host call.
void SetJavaVm(JavaVM* vm);

struct HostOptions {
  std::string signal_host;
  int signal_port = 0;
  std::string identity;
  std::string log_directory;
  std::string certificate_bundle;
  std::string trust_seed;
  std::string device_name = "CrossDesk Android";
  std::string app_version = "0.0.0";
  std::string package_name;
  int display_width = 1080;
  int display_height = 2400;
  int display_density = 480;
};

// Implemented by the JNI bridge: hands remote input to the Java injector and
// lets it adjust the capture cadence.
class HostPlatform {
 public:
  virtual ~HostPlatform() = default;
  virtual void InjectInput(const crossdesk::RemoteAction& action) = 0;
  virtual void SetCaptureFrameRate(int fps) = 0;
  virtual void OnDisplayConfigured(int width, int height, int density) = 0;
  virtual void OnIdentity(const std::string& id) {}
  virtual void OnConnection(bool connected, const std::string& remote) {}
};

class HostPeer {
 public:
  HostPeer(HostOptions options, HostPlatform* platform);
  ~HostPeer();
  HostPeer(const HostPeer&) = delete;
  HostPeer& operator=(const HostPeer&) = delete;

  int Start();
  void Stop();

  // BGRA pixels in display orientation. The caller owns the buffer for the
  // duration of the call; native storage is copied into the encoder queue.
  void PushFrame(const std::uint8_t* bgra, int width, int height,
                 int row_stride_bytes, std::uint64_t captured_micros);

  void ConfigureDisplay(int width, int height, int density);
  void RequestKeyFrame();

  std::string device_id() const;
  bool Connected() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;

  friend struct HostCallbacks;
};

}  // namespace crossdesk::android_host

#endif
