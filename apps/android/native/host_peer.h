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

#include <minirtc.h>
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
  // Verified controller identity (public key hex, display name, controller id).
  // The reader hands every control message to input; trust messages are
  // forwarded back here so the peer can answer them on the control stream.
  virtual void ForwardTrustMessage(const std::string& json) {}
  virtual void OnControllerTrusted(const std::string& public_key,
                                   const std::string& name,
                                   const std::string& device_id) {}
  // A connected controller failed to prove possession of a trusted key.
  virtual void OnControllerRejected(const std::string& device_id,
                                    const std::string& reason) {}
  virtual bool TrustRequired() const { return false; }
  virtual bool IsTrusted(const std::string& public_key) const { return false; }
  // Device-id fallback for controllers whose installed build cannot answer the
  // trust challenge yet (the pairing entry still identifies the same device).
  virtual bool IsTrustedDeviceId(const std::string& device_id) const { return false; }
  // Verify the controller's device_trust_proof with the controller app key.
  virtual bool VerifyProof(const std::string& proof_json, const std::string& nonce,
                           const std::string& public_key, const std::string& name,
                           const std::string& device_id) {
    return false;
  }
};

class HostPeer {
 public:
  HostPeer(HostOptions options, HostPlatform* platform);
  ~HostPeer();
  HostPeer(const HostPeer&) = delete;
  HostPeer& operator=(const HostPeer&) = delete;

  int Start();
  void Stop();
  // Advertised preview frame rate from the last accepted controller request.
  int frameRate() const;
  // Trust restriction can change while a session is open; the next join and
  // the current controller's gate follow the new value.
  void SetTrustRequired(bool required);
  MiniRtcPeerPtr* peer() const;
  // Bare device id without the "@password" suffix the server only sends once.
  std::string deviceIdBase() const;

  // BGRA pixels in display orientation. The caller owns the buffer for the
  // duration of the call; native storage is copied into the encoder queue.
  void PushFrame(const std::uint8_t* bgra, int width, int height,
                 int row_stride_bytes, std::uint64_t captured_micros);

  void ConfigureDisplay(int width, int height, int density);
  // Physical panel geometry; the mirrored surface is only a scaled stand-in.
  void ApplyPanelSize(int width, int height, int density);
  void RequestKeyFrame();
  // Device-trust protocol messages the controller sends over the reliable
  // control stream. Answers them and drives the local trusted-device list.
  bool HandleTrustMessage(const char* data, size_t size);
  void Tick();

  std::string device_id() const;
  bool Connected() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;

  friend struct HostCallbacks;
};

}  // namespace crossdesk::android_host

#endif
