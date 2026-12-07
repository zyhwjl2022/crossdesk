/*
 * Android controlled-side (host) peer.
 */

#include "host_peer.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <display_resolution.h>
#include <libyuv.h>
#include <nlohmann/json.hpp>
#include <mobile_device_trust.h>
#include <android/log.h>
#include <minirtc.h>
#include <stream_names.h>
#include <web_clipboard_protocol.h>

namespace crossdesk::android_host {
namespace {
using nlohmann::json;
using crossdesk::mobile_controller::DeviceTrustIdentity;

constexpr char kDisplayStream[] = "Display1";
constexpr int kDefaultFps = 30;

MiniRtcVideoQuality Quality(int value) {
  if (value <= 0) return MiniRtcVideoQualityLow;
  if (value >= 2) return MiniRtcVideoQualityHigh;
  return MiniRtcVideoQualityMedium;
}

MiniRtcVideoDegradationPreference Preference(int value) {
  switch (value) {
    case 0: return MiniRtcVideoDegradationPreference::MaintainFrameRate;
    case 1: return MiniRtcVideoDegradationPreference::MaintainResolution;
    default: return MiniRtcVideoDegradationPreference::Balanced;
  }
}

}  // namespace

struct HostCallbacks;

struct HostPeer::Impl {
  Impl(HostOptions value, HostPlatform* target)
      : options(std::move(value)), platform(target) {
    if (!options.identity.empty()) {
      const auto at = options.identity.find('@');
      if (at != std::string::npos) {
        known_id = options.identity.substr(0, at);
        known_password = options.identity.substr(at + 1);
        local_id = options.identity;
      }
    }
    if (!options.trust_seed.empty()) {
      try {
        trust = std::make_unique<DeviceTrustIdentity>(options.trust_seed);
      } catch (...) {
        trust.reset();
      }
    }
  }

  enum class LoginPhase { Idle, AwaitChallenge, AwaitResult };
  LoginPhase login_phase = LoginPhase::Idle;
  nlohmann::json login_request;
  std::string login_password;
  // The signaling server only returns "id@password" on the first registration.
  // Later logins answer with the bare id, so keep the password learned earlier
  // and re-emit the full credential the UI and controller need.
  std::string known_id;
  std::string known_password;
  std::unique_ptr<DeviceTrustIdentity> trust;

  int Exchange(MiniRtcSignalExchangeStage stage, const char* data, size_t size,
               char* response, size_t capacity) {
    auto output = [&](const nlohmann::json& reply) -> int {
      const std::string text = reply.dump();
      if (text.empty() || text.size() > capacity) return -1;
      std::memcpy(response, text.data(), text.size());
      return static_cast<int>(text.size());
    };
    if (stage == MiniRtcSignalExchangeStage::PrepareLogin) {
      login_phase = LoginPhase::Idle;
      login_password.clear();
      login_request = nlohmann::json::parse(data, data + size, nullptr, false);
      if (!trust || !login_request.is_object()) return -1;
      std::string login = login_request.value("user_id", std::string());
      const auto at = login.find('@');
      const std::string id = at == std::string::npos ? login : login.substr(0, at);
      if (at != std::string::npos) login_password = login.substr(at + 1);
      login_request["user_id"] = id;
      login_request["device_key"] = {{"version", 1}, {"public_key", trust->PublicKey()}};
      login_request.erase("reconnect_token");
      login_request.erase("reconnect_version");
      login_phase = LoginPhase::AwaitChallenge;
      __android_log_print(ANDROID_LOG_INFO, "CrossDeskHostLogin", "prepare: %s",
                          login_request.dump().c_str());
      return output(login_request);
    }
    if (login_phase == LoginPhase::Idle) return 0;
    const auto message = nlohmann::json::parse(data, data + size, nullptr, false);
    if (!message.is_object()) return 0;
    const std::string type = message.value("type", std::string());
    if (type == "login_challenge") {
      if (!trust || login_phase != LoginPhase::AwaitChallenge ||
          message.value("device_key_version", 0) != 1 ||
          message.value("user_id", std::string()) != login_request.value("user_id", std::string()))
        return -1;
      const std::string nonce = message.value("nonce", std::string());
      if (nonce.size() != 64 ||
          !std::all_of(nonce.begin(), nonce.end(), [](char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
          }))
        return -1;
      const std::string id = login_request.value("user_id", std::string());
      auto reply = login_request;
      const bool password_required = message.value("password_required", false);
      if (password_required) {
        if (id.empty() || id.rfind("C-", 0) == 0 || login_password.empty()) return -1;
        reply["user_id"] = id + "@" + login_password;
      }
      const std::string transcript = nlohmann::json::array(
          {"crossdesk.device-login.v1", id, trust->PublicKey(), nonce}).dump();
      reply["device_key"]["nonce"] = nonce;
      reply["device_key"]["signature"] = trust->Sign(transcript);
      login_phase = LoginPhase::AwaitResult;
      __android_log_print(ANDROID_LOG_INFO, "CrossDeskHostLogin", "challenge: %s reply: %s",
                          message.dump().c_str(), reply.dump().c_str());
      login_password.clear();
      return output(reply);
    }
    if (type == "login") {
      __android_log_print(ANDROID_LOG_INFO, "CrossDeskHostLogin", "result: %s",
                          message.dump().c_str());
      login_phase = LoginPhase::Idle;
      login_request.clear();
      login_password.clear();
    }
    return 0;
  }

  HostOptions options;
  HostPlatform* platform = nullptr;
  MiniRtcPeerPtr* peer = nullptr;
  std::string local_id;
  std::string remote_id;
  std::atomic<bool> running{false};
  std::atomic<bool> stopping{false};
  std::atomic<bool> connected{false};
  std::atomic<int> display_width{0};
  std::atomic<int> display_height{0};
  std::atomic<int> display_density{0};
  std::atomic<uint32_t> capture_fps{kDefaultFps};
  std::atomic<uint32_t> privacy_revision{0};
  std::mutex frame_mutex;
  std::vector<std::uint8_t> nv12;

  void SendControl(const std::string& message) {
    if (!peer || remote_id.empty() || message.empty()) return;
    MiniRtcSendReliableDataFrameToPeer(peer, message.data(), message.size(),
                                       kControlStream, remote_id.data(),
                                       remote_id.size());
  }

  void SendHostInformation() {
    if (!peer || remote_id.empty()) return;
    const int width = std::max(2, display_width.load());
    const int height = std::max(2, display_height.load());
    std::vector<HostDisplay> displays;
    displays.push_back(HostDisplay{options.device_name, 0, 0, width, height});
    auto action = MakeHostInformation(options.device_name, displays, false,
                                      options.app_version, crossdesk::HostPlatform::Android);
    action.i.supports_video_settings = true;
    action.i.supports_text_input = true;
    action.i.supports_native_touch = true;
    action.i.supports_relative_mouse = false;
    action.i.supports_high_frame_rate = false;
    action.i.supports_video_codec_status = false;
    action.i.supports_microphone = false;
    const std::string message = action.to_json();
    FreeRemoteAction(action);
    SendControl(message);
  }

  void SendPrivacyStatus() {
    RemoteAction status{};
    status.type = privacy_status;
    status.ps.state = PrivacyState::unsupported;
    status.ps.supported = false;
    status.ps.revision = ++privacy_revision;
    status.ps.local_unlock_revision = 0;
    const auto message = status.to_json();
    SendControl(message);
  }

  void SendResolutionStatus(const DisplayResolutionChange& change, int width,
                            int height) {
    RemoteAction status{};
    status.type = display_resolution_status;
    status.resolution_change = change;
    status.resolution_change.accepted = false;
    status.resolution_change.resolution = {width, height};
    const auto message = status.to_json();
    SendControl(message);
  }

  void HandleAction(const RemoteAction& action) {
    switch (action.type) {
      case mouse:
      case keyboard:
      case keyboard_state:
      case text_input:
      case touch_frame:
        platform->InjectInput(action);
        return;
      case video_settings: {
        if (!peer || remote_id.empty()) return;
        const int fps = std::clamp(action.vs.frame_rate, 1, 60);
        MiniRtcUpdateVideoSettings(peer, remote_id.data(), remote_id.size(),
                                   Quality(action.vs.quality), fps,
                                   Preference(action.vs.preference));
        capture_fps = static_cast<uint32_t>(fps);
        platform->SetCaptureFrameRate(fps);
        RemoteAction reply{};
        reply.type = video_settings_status;
        reply.vs = action.vs;
        reply.vs.accepted = true;
        const auto message = reply.to_json();
        SendControl(message);
        return;
      }
      case privacy_command:
        SendPrivacyStatus();
        return;
      case display_resolution:
        SendResolutionStatus(action.resolution_change,
                             std::max(2, display_width.load()),
                             std::max(2, display_height.load()));
        return;
      default:
        return;
    }
  }

  void OnSignalStatus(MiniRtcSignalStatus status, const char* peer_id,
                      size_t peer_id_size) {
    if (peer_id && peer_id_size) {
      const std::string id(peer_id, peer_id_size);
      if (!id.empty()) {
        const auto at = id.find('@');
        if (at != std::string::npos) {
          known_id = id.substr(0, at);
          known_password = id.substr(at + 1);
          local_id = id;
        } else if (!known_password.empty() &&
                   (known_id.empty() || id == known_id)) {
          if (known_id.empty()) known_id = id;
          // Do not let a bare post-login status replace the credential.
          local_id = known_id + "@" + known_password;
        } else if (!id.empty() && local_id.find('@') == std::string::npos) {
          local_id = id;
        }
        platform->OnIdentity(local_id);
      }
    }
    if (status == MiniRtcSignalConnected && !local_id.empty())
      platform->OnIdentity(local_id);
  }

  void OnConnectionStatus(MiniRtcConnectionStatus status, const char* id,
                          size_t size) {
    const std::string remote = id && size ? std::string(id, size) : std::string();
    switch (status) {
      case MiniRtcConnectionConnected:
        remote_id = remote;
        connected = true;
        SendHostInformation();
        RequestKeyframe();
        platform->OnConnection(true, remote_id);
        break;
      case MiniRtcConnectionConnecting:
      case MiniRtcConnectionGathering:
        break;
      default:
        if (remote.empty() || remote == remote_id) {
          remote_id.clear();
          if (connected.exchange(false))
            platform->OnConnection(false, remote);
        }
        break;
    }
  }

  void OnData(const char* data, size_t size, const char* remote,
              size_t remote_size) {
    if (!data || !size || size > 512 * 1024) return;
    RemoteAction action{};
    if (!action.from_json(std::string(data, size))) return;
    if (!remote_id.empty() && remote && remote_size &&
        std::string(remote, remote_size) != remote_id) {
      FreeRemoteAction(action);
      return;
    }
    HandleAction(action);
    FreeRemoteAction(action);
  }

  void RequestKeyframe() {
    if (peer) MiniRtcRequestVideoKeyFrame(peer, kDisplayStream);
  }

  void ConfigureDisplay(int width, int height, int density) {
    display_width = std::max(2, width & ~1);
    display_height = std::max(2, height & ~1);
    display_density = std::max(1, density);
    platform->OnDisplayConfigured(display_width, display_height,
                                  display_density);
    if (connected) {
      SendHostInformation();
      RequestKeyframe();
    }
  }
};

struct HostCallbacks {
  static void Signal(MiniRtcSignalStatus status, const char* id, size_t size,
                     void* user) {
    static_cast<HostPeer::Impl*>(user)->OnSignalStatus(status, id, size);
  }
  static void Connection(MiniRtcConnectionStatus status, const char* id,
                         size_t size, void* user) {
    static_cast<HostPeer::Impl*>(user)->OnConnectionStatus(status, id, size);
  }
  static void Data(const char* data, size_t size, const char* remote,
                   size_t remote_size, const char*, size_t, void* user) {
    static_cast<HostPeer::Impl*>(user)->OnData(data, size, remote, remote_size);
  }
  static void Network(const char* id, size_t size, MiniRtcTraversalMode mode,
                      const MiniRtcNetTrafficStats*, const char*, size_t,
                      void* user) {
    auto* self = static_cast<HostPeer::Impl*>(user);
    if (mode == MiniRtcTraversalUnknown && id && size)
      self->OnSignalStatus(MiniRtcSignalConnected, id, size);
  }
  static void SignalMessage(const char*, size_t, void*) {}
  static int Exchange(MiniRtcSignalExchangeStage stage, const char* message,
                      size_t size, char* response, size_t capacity, void* user) {
    return static_cast<HostPeer::Impl*>(user)->Exchange(stage, message, size,
                                                         response, capacity);
  }
};

HostPeer::HostPeer(HostOptions options, HostPlatform* platform)
    : impl_(std::make_unique<Impl>(std::move(options), platform)) {}

HostPeer::~HostPeer() { Stop(); }

int HostPeer::Start() {
  if (!impl_ || impl_->peer) return -1;
  auto& d = *impl_;
  d.stopping = false;

  if (!d.options.certificate_bundle.empty()) {
    setenv("SSL_CERT_FILE", d.options.certificate_bundle.c_str(), 1);
  }
  MiniRtcConfigureLogging(MiniRtcLogOff, nullptr, nullptr);

  MiniRtcParams params{};
  std::snprintf(params.signal_server_ip, sizeof(params.signal_server_ip), "%s",
                d.options.signal_host.c_str());
  std::snprintf(params.log_path, sizeof(params.log_path), "%s",
                d.options.log_directory.c_str());
  params.signal_server_port = d.options.signal_port;
  params.hardware_acceleration = true;
  params.native_video_output = false;
  params.av1_encoding = false;
  params.turn_mode = MiniRtcTurnAutoUdpTcp;
  params.enable_srtp = true;
  params.video_content_type = MiniRtcVideoContentType::ScreenContent;
  params.video_quality = MiniRtcVideoQualityMedium;
  params.video_frame_rate = kDefaultFps;
  params.video_degradation_preference =
      MiniRtcVideoDegradationPreference::Balanced;
  params.on_signal_status = HostCallbacks::Signal;
  params.on_connection_status = HostCallbacks::Connection;
  params.on_signal_message = HostCallbacks::SignalMessage;
  params.on_receive_data_buffer = HostCallbacks::Data;
  params.on_net_status_report = HostCallbacks::Network;
  params.on_signal_exchange = HostCallbacks::Exchange;
  params.user_id = d.options.identity.c_str();
  params.user_data = &d;

  d.peer = MiniRtcCreatePeer(&params);
  if (!d.peer) return -1;

  // Streams must be registered before Init: an incoming join snapshots them.
  MiniRtcAddVideoStream(d.peer, kDisplayStream);
  MiniRtcAddAudioStream(d.peer, kAudioStream);
  MiniRtcAddDataStream(d.peer, kDataStream, false);
  for (const char* name :
       {kMouseStream, kKeyboardStream, kControlStream, kClipboardStream,
        kFileStream, kFileFeedbackStream, kClipboardFilesStream})
    MiniRtcAddDataStream(d.peer, name, true);
  MiniRtcAddDataStream(d.peer, web_clipboard::kStream, true);

  if (MiniRtcInit(d.peer) != 0) {
    MiniRtcDestroyPeer(&d.peer);
    return -1;
  }
  d.running = true;
  return 0;
}

void HostPeer::Stop() {
  if (!impl_) return;
  auto& d = *impl_;
  d.stopping = true;
  d.running = false;
  if (d.peer) MiniRtcDestroyPeer(&d.peer);
  d.remote_id.clear();
  d.connected = false;
}

void HostPeer::PushFrame(const std::uint8_t* bgra, int width, int height,
                         int row_stride_bytes, std::uint64_t captured_micros) {
  auto& d = *impl_;
  if (!d.peer || !bgra || width < 2 || height < 2 || row_stride_bytes < 2)
    return;
  width &= ~1;
  height &= ~1;
  const size_t y_size = static_cast<size_t>(width) * height;
  const size_t total = y_size + y_size / 2;
  std::lock_guard<std::mutex> lock(d.frame_mutex);
  if (d.nv12.size() != total) d.nv12.resize(total);
  std::uint8_t* y = d.nv12.data();
  std::uint8_t* uv = y + y_size;
  if (libyuv::ABGRToNV12(bgra, row_stride_bytes, y, width, uv, width, width,
                         height) != 0)
    return;

  MiniRtcVideoFrame frame{};
  frame.data = reinterpret_cast<const char*>(d.nv12.data());
  frame.size = d.nv12.size();
  frame.width = static_cast<uint32_t>(width);
  frame.height = static_cast<uint32_t>(height);
  frame.captured_timestamp =
      captured_micros ? captured_micros : MiniRtcGetSystemTimeMicros(d.peer);
  MiniRtcSendVideoFrame(d.peer, &frame, kDisplayStream);
}

void HostPeer::ConfigureDisplay(int width, int height, int density) {
  if (impl_) impl_->ConfigureDisplay(width, height, density);
}

void HostPeer::RequestKeyFrame() {
  if (impl_) impl_->RequestKeyframe();
}

std::string HostPeer::device_id() const {
  return impl_ ? impl_->local_id : std::string();
}

bool HostPeer::Connected() const { return impl_ && impl_->connected.load(); }

}  // namespace crossdesk::android_host
