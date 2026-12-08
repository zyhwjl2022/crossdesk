/*
 * Android controlled-side (host) peer.
 */

#include "host_peer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <unistd.h>

#include <display_resolution.h>
#include <preview_subscription.h>
#include <libyuv.h>
#include <nlohmann/json.hpp>
#include <mobile_device_trust.h>
#include <openssl/rand.h>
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
      : options(std::move(value)), platform(target), trust_required(false) {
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
  std::atomic<int> preview_fps{30};
  HostPlatform* platform = nullptr;
  std::atomic<bool> trust_required;
  MiniRtcPeerPtr* peer = nullptr;
  std::string local_id;
  std::string remote_id;
  std::atomic<bool> running{false};
  std::thread ticker;
  std::thread trust_watchdog;
  std::atomic<uint64_t> trust_generation{0};
  std::atomic<bool> stopping{false};
  std::atomic<bool> connected{false};
  std::atomic<bool> trust_allowed{false};
  std::chrono::steady_clock::time_point connection_since{};
  std::chrono::steady_clock::time_point host_info_retry_until{};
  std::atomic<int> display_width{0};
  std::atomic<int> display_height{0};
  std::atomic<int> display_density{0};
  std::atomic<uint32_t> capture_fps{kDefaultFps};
  std::atomic<uint32_t> privacy_revision{0};
  std::mutex frame_mutex;
  std::vector<std::uint8_t> nv12;
  std::vector<std::uint8_t> nv12_crop;
  std::vector<std::uint8_t> last_frame;
  int last_frame_width = 0;
  int last_frame_height = 0;
  int64_t last_frame_timestamp = 0;
  bool has_last_frame = false;

  // Controller trust mirrors the desktop host: the controller must prove
  // possession of its device key within 10 s, and the proof is only accepted
  // once the public key is in the local trusted list (or the restriction is off).
  struct TrustState {
    std::string nonce;
    bool verified = false;
    bool invalid = false;
    bool gated = false;
    std::string reason;
    std::chrono::steady_clock::time_point deadline;
    std::chrono::steady_clock::time_point next_challenge;
    std::string early_host_info;
    std::string public_key;
    std::string name;
    std::string device_id;
  };
  std::mutex trust_mutex;
  std::unique_ptr<TrustState> trust_state;

  // The challenge nonce is 32 random bytes as 64 lowercase hex characters, the
  // exact shape every controller validates before signing. A dashed, shortened
  // nonce made iOS return an empty proof and the handshake timed out.
  static std::string MakeNonce() {
    std::array<unsigned char, 32> bytes{};
    if (RAND_bytes(bytes.data(), static_cast<int>(bytes.size())) != 1) return {};
    std::string hex;
    hex.reserve(64);
    for (unsigned char byte : bytes) {
      constexpr char digits[] = "0123456789abcdef";
      hex.push_back(digits[byte >> 4]);
      hex.push_back(digits[byte & 15]);
    }
    return hex;
  }

  void BeginTrust() {
    std::lock_guard<std::mutex> lock(trust_mutex);
    trust_state = std::make_unique<TrustState>();
    auto& state = *trust_state;
    state.gated = trust_required.load();
    state.deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    state.nonce = MakeNonce();
  }

  void ForgetTrust() {
    std::lock_guard<std::mutex> lock(trust_mutex);
    trust_state.reset();
    trust_allowed = false;
  }

  // True once this connection may drive the device. With the restriction off
  // every controller is allowed; with it on only a controller whose proof
  // matches the trusted list is.
  bool ControllerAllowed() const {
    if (!trust_required.load()) return true;
    return trust_allowed.load();
  }

  void Explain(bool trusted) {
    std::vector<HostDisplay> displays;
    displays.push_back(HostDisplay{options.device_name, 0, 0,
                                   std::max(2, display_width.load()),
                                   std::max(2, display_height.load())});
    auto action = MakeHostInformation(options.device_name, displays, false,
                                      options.app_version, crossdesk::HostPlatform::Android);
    const std::string message = action.to_json();
    FreeRemoteAction(action);
    auto document = json::parse(message, nullptr, false);
    if (document.is_object()) {
      document["device_trust_version"] = 1;
      document["host_info"]["trust_required"] = trust_required.load();
      document["host_info"]["trusted"] = trusted;
      SendControl(document.dump());
    }
  }

  void SendTrustChallenge() {
    std::string nonce;
    {
      std::lock_guard<std::mutex> lock(trust_mutex);
      if (!trust_state) return;
      nonce = trust_state->nonce;
    }
    __android_log_print(ANDROID_LOG_INFO, "CrossDeskHostInfo",
                        "trust challenge to %s nonce_len=%zu",
                        remote_id.c_str(), nonce.size());
    const std::string challenge =
        json{{"type", "device_trust_challenge"}, {"version", 1}, {"nonce", nonce}}
            .dump();
    SendControl(challenge);
    // Also broadcast on the control stream: the targeted peer id can resolve to
    // the controller's identity channel, whose data callbacks are not wired to
    // the RTC handler that answers trust challenges.
    if (peer) {
      MiniRtcSendReliableDataFrame(peer, challenge.data(), challenge.size(),
                                   kControlStream);
      // The reliable control channel is shared with audio/ICE traffic; send the
      // same challenge unreliably as well so a controller whose reliable
      // callback is not wired still sees the nonce.
      MiniRtcSendDataFrame(peer, challenge.data(), challenge.size(),
                           kControlStream);
    }
  }

  bool HandleTrustMessage(const char* data, size_t size) {
    if (!data || size == 0 || size > 4096) return false;
    const auto message = json::parse(data, data + size, nullptr, false);
    if (!message.is_object()) return false;
    const auto type = message.value("type", std::string());
    if (type != "device_trust_proof" && type != "device_trust_challenge") return false;
    if (type == "device_trust_challenge") {
      // The controller cannot answer a challenge sent through its own input
      // callback; forward it so the reader can re-emit it on the control stream.
      SendControl(std::string(data, size));
      return true;
    }
    bool trusted = false;
    bool reject = false;
    std::string reason;
    std::string public_key, name, device_id;
    {
      std::lock_guard<std::mutex> lock(trust_mutex);
      if (!trust_state || trust_state->verified || trust_state->invalid) return true;
      auto& state = *trust_state;
      const auto now = std::chrono::steady_clock::now();
      if (now >= state.deadline) {
        state.invalid = true;
        state.reason = "proof_timeout";
        reject = true;
        reason = state.reason;
      } else if (message.value("version", 0) != 1 ||
                 message.value("nonce", std::string()) != state.nonce) {
        state.invalid = true;
        state.reason = "nonce_mismatch";
        reject = true;
        reason = state.reason;
      } else {
        public_key = message.value("public_key", std::string());
        name = message.value("name", std::string());
        device_id = message.value("device_id", std::string());
        const bool well_formed = public_key.size() == 64 &&
            std::all_of(public_key.begin(), public_key.end(), [](char c) {
              return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
            });
        // The shared device-trust signature covers (nonce, key, id, name); the
        // platform verifies it through the socket helper that owns the key.
        trusted = well_formed && platform->VerifyProof(
            std::string(data, size), state.nonce, public_key, name, device_id);
        state.verified = trusted;
        state.public_key = public_key;
        state.name = name;
        state.device_id = device_id;
        if (trusted && platform->IsTrusted(public_key)) {
          state.gated = false;
          trust_allowed = true;
        } else if (trusted) {
          state.invalid = true;
          state.reason = "public_key_not_trusted";
          reject = true;
          reason = state.reason;
        } else {
          state.invalid = true;
          state.reason = "invalid_signature";
          reject = true;
          reason = state.reason;
        }
      }
    }
    if (reject) {
      platform->OnControllerRejected(remote_id, reason);
      return true;
    }
    // Proof accepted: release the session exactly like an unrestricted one.
    __android_log_print(ANDROID_LOG_INFO, "CrossDeskHostInfo",
                        "trust accepted key=%s id=%s", public_key.c_str(),
                        device_id.c_str());
    trust_allowed = true;
    if (peer && !remote_id.empty()) {
      MiniRtcUpdateVideoSettings(peer, remote_id.data(), remote_id.size(),
                                 MiniRtcVideoQualityMedium, 30,
                                 MiniRtcVideoDegradationPreference::Balanced);
      MiniRtcUpdateVideoBitrateLimit(peer, remote_id.data(), remote_id.size(),
                                     2000000);
      MiniRtcSetVideoSendPaused(peer, remote_id.data(), remote_id.size(), false);
    }
    host_info_retry_until =
        std::chrono::steady_clock::now() + std::chrono::seconds(5);
    Explain(true);
    RequestKeyframe();
    ResendLastFrame();
    platform->OnConnection(true, remote_id);
    platform->OnControllerTrusted(public_key, name, device_id);
    return true;
  }

  void Tick() {
    // The first host_information can be queued before the controller's reliable
    // data channel is established. Repeat it briefly so the controller always
    // learns the display list even if the first copy was dropped.
    if (ControllerAllowed() && connected.load() && !remote_id.empty() &&
        std::chrono::steady_clock::now() < host_info_retry_until) {
      SendHostInformation();
      // A static screen produces no new capture callbacks; repeat the last
      // picture once a second until the controller has something to decode.
      ResendLastFrame();
    }
    if (!trust_required.load()) return;
    struct Pending {
      std::string nonce;
      bool reject;
      std::string reason;
      bool ready;
      bool trusted;
    };
    std::optional<Pending> action;
    {
      std::lock_guard<std::mutex> lock(trust_mutex);
      if (!trust_state) return;
      auto& state = *trust_state;
      const auto now = std::chrono::steady_clock::now();
      if (state.invalid) {
        action = Pending{{}, true, state.reason, false, false};
        trust_allowed = false;
      } else if (state.verified) {
        action = Pending{{}, false, {}, true, true};
      } else if (now - connection_since >= std::chrono::seconds(10)) {
        action = Pending{{}, true, "proof_timeout", false, false};
        trust_allowed = false;
      } else if (now >= state.next_challenge) {
        state.next_challenge = now + std::chrono::seconds(1);
        action = Pending{state.nonce, false, {}, false, false};
      }
    }
    if (!action) return;
    if (action->reject) {
      // Answering, not administering: an unproven controller never gets the
      // device, but the session itself stays up so nothing is torn down.
      platform->OnControllerRejected(remote_id, action->reason);
      SendHostInformation();
      RequestKeyframe();
    } else if (action->ready) {
      // Verified through HandleTrustMessage; nothing further to release here.
      Explain(true);
    } else if (!action->nonce.empty()) {
      SendTrustChallenge();
    }
  }



  void SendControl(const std::string& message) {
    if (!peer || remote_id.empty() || message.empty()) return;
    const int sent = MiniRtcSendReliableDataFrameToPeer(
        peer, message.data(), message.size(), kControlStream, remote_id.data(),
        remote_id.size());
    // Some controllers register their data channel under the bare device id
    // (no "C-" prefix). Try both spellings so the trust challenge is not
    // silently delivered to an identity peer instead of the controller.
    int bare_sent = -1;
    if (remote_id.rfind("C-", 0) == 0) {
      const std::string bare = remote_id.substr(2);
      bare_sent = MiniRtcSendReliableDataFrameToPeer(
          peer, message.data(), message.size(), kControlStream, bare.data(),
          bare.size());
    }
    if (message.find("device_trust_challenge") != std::string::npos) {
      __android_log_print(ANDROID_LOG_INFO, "CrossDeskHostInfo",
                          "challenge to %s result=%d bare=%d",
                          remote_id.c_str(), sent, bare_sent);
    }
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
    // The terminal/DeskHub viewers negotiate a preview tier; advertise the same
    // capabilities the desktop host does so they subscribe instead of waiting.
    action.i.supports_deskhub_preview = true;
    action.i.supports_deskhub_resolution = true;
    action.i.supports_deskhub_fps15 = true;
    action.i.supports_deskhub_bandwidth = true;
    const std::string message = action.to_json();
    FreeRemoteAction(action);
    bool required = false;
    bool trusted = false;
    {
      std::lock_guard<std::mutex> lock(trust_mutex);
      if (trust_state) {
        required = trust_required.load();
        trusted = trust_state->verified && !trust_state->gated;
      }
    }
    auto document = json::parse(message, nullptr, false);
    const std::string payload =
        document.is_object() ? [&] {
          document["device_trust_version"] = 1;
          document["host_info"]["trust_required"] = required;
          document["host_info"]["trusted"] = trusted;
          return document.dump();
        }() : message;
    const int sent = MiniRtcSendReliableDataFrameToPeer(
        peer, payload.data(), payload.size(), kControlStream, remote_id.data(),
        remote_id.size());
    __android_log_print(ANDROID_LOG_INFO, "CrossDeskHostInfo",
                        "host info to %s len=%zu sent=%d", remote_id.c_str(),
                        payload.size(), sent);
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
        // An untrusted controller may watch, but it must not touch the phone.
        if (!ControllerAllowed()) {
          static std::atomic<uint64_t> blocked{0};
          if (++blocked % 50 == 1)
            __android_log_print(ANDROID_LOG_WARN, "CrossDeskHostInfo",
                                "input blocked: controller not trusted");
          return;
        }
        platform->InjectInput(action);
        return;
      case video_settings: {
        if (!peer || remote_id.empty()) return;
        const int fps = std::clamp(action.vs.frame_rate, 1, 60);
        MiniRtcUpdateVideoSettings(peer, remote_id.data(), remote_id.size(),
                                   Quality(action.vs.quality), fps,
                                   Preference(action.vs.preference));
        preview_fps = fps;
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
        // A new connection starts with a fresh proof window; never inherit the
        // verdict of the previous controller.
        ForgetTrust();
        remote_id = remote;
        // Anchor the proof window to the connection, not to BeginTrust: a
        // repeated Connected notification must not extend it forever.
        if (!connected.exchange(true))
          connection_since = std::chrono::steady_clock::now();
        __android_log_print(ANDROID_LOG_INFO, "CrossDeskHostInfo",
                            "connected remote=%s", remote_id.c_str());
        if (!trust_required.load())
          host_info_retry_until =
              std::chrono::steady_clock::now() + std::chrono::seconds(5);
        BeginTrust();
        if (trust_required.load()) {
          // Independent watchdog: a blocked ticker or a frozen UI thread must
          // not leave an unproven controller connected.
          const uint64_t generation = ++trust_generation;
          if (trust_watchdog.joinable()) trust_watchdog.join();
          trust_watchdog = std::thread([&d = *this, generation]() {
            // Match the desktop proof window. A three-second window was shorter
            // than a real iOS controller needs when the challenge crosses the
            // relay, so a paired phone could be dropped before its proof landed.
            std::this_thread::sleep_for(std::chrono::seconds(10));
            if (!d.running.load() || d.trust_generation.load() != generation ||
                d.trust_allowed.load() || !d.trust_required.load())
              return;
            d.platform->OnControllerRejected(d.remote_id, "proof_timeout");
          });
        }
        if (!trust_required.load()) {
          if (peer && !remote.empty()) {
            MiniRtcUpdateVideoSettings(
                peer, remote.data(), remote.size(), MiniRtcVideoQualityMedium, 30,
                MiniRtcVideoDegradationPreference::Balanced);
            MiniRtcUpdateVideoBitrateLimit(peer, remote.data(), remote.size(),
                                           2000000);
            MiniRtcSetVideoSendPaused(peer, remote.data(), remote.size(), false);
          }
          SendHostInformation();
          RequestKeyframe();
          ResendLastFrame();
          platform->OnConnection(true, remote_id);
        } else {
          // Same as the desktop host: do not announce a usable session until
          // the controller proves it owns a trusted key. The media transport is
          // up, but no input, video or host information is released yet.
          if (peer && !remote.empty()) {
            // Hard gate: the pacer must not emit a single video packet even if
            // a frame path is reached before the proof.
            MiniRtcSetVideoSendPaused(peer, remote.data(), remote.size(), true);
          }
          SendTrustChallenge();
        }
        break;
      case MiniRtcConnectionConnecting:
      case MiniRtcConnectionGathering:
        break;
      default:
        if (remote.empty() || remote == remote_id) {
          remote_id.clear();
          ForgetTrust();
          if (connected.exchange(false))
            platform->OnConnection(false, remote);
        }
        break;
    }
  }

  void OnData(const char* data, size_t size, const char* remote,
              size_t remote_size) {
    try {
    if (!data || !size || size > 512 * 1024) return;
    // Device-trust messages are not RemoteActions; relay them to the platform,
    // which forwards them back through our own input callback (the reader only
    // listens for input) and from there into HandleTrustMessage.
    if (size < 512 && std::memchr(data, 'd', size)) {
      const auto trust = json::parse(data, data + size, nullptr, false);
      // RemoteActions carry a numeric "type"; only string types can be trust
      // messages. Calling value("type", string) on a number throws and used to
      // abort the whole host process when a controller connected.
      if (trust.is_object() && trust.contains("type") &&
          trust["type"].is_string()) {
        const auto type = trust["type"].get<std::string>();
        if (type == "device_trust_proof" || type == "device_trust_challenge") {
          platform->ForwardTrustMessage(std::string(data, size));
          return;
        }
      }
    }
    const auto document = json::parse(data, data + size, nullptr, false);
    if (!document.is_object()) return;
    // Anything the controller sends with a string type that the host does not
    // understand is still worth surfacing: a controller proof arriving on an
    // unexpected channel must not disappear silently.
    if (document.contains("type") && document["type"].is_string()) {
      __android_log_print(ANDROID_LOG_INFO, "CrossDeskHostInfo",
                          "controller message type=%s",
                          document["type"].get<std::string>().c_str());
    }
    if (document.value("type", nlohmann::json{}) == "deskhub_preview") {
      HandlePreview(document, remote, remote_size);
      return;
    }
    if (!document.contains("type") || !document["type"].is_number()) return;
    RemoteAction action{};
    if (!action.from_json(std::string(data, size))) return;
    if (!remote_id.empty() && remote && remote_size &&
        std::string(remote, remote_size) != remote_id) {
      FreeRemoteAction(action);
      return;
    }
    HandleAction(action);
    FreeRemoteAction(action);
    } catch (const std::exception& error) {
      __android_log_print(ANDROID_LOG_ERROR, "CrossDeskHost",
                          "data callback rejected message: %s", error.what());
    } catch (...) {
      __android_log_print(ANDROID_LOG_ERROR, "CrossDeskHost",
                          "data callback rejected unknown message");
    }
  }

  void HandlePreview(const nlohmann::json& message, const char* remote,
                     size_t remote_size) {
    // A preview subscription must not unpause video for an unproven controller.
    if (!ControllerAllowed()) return;
    if (!peer || !remote || !remote_size) return;
    const auto subscription = crossdesk::PreviewSubscription::Parse(message);
    if (!subscription) {
      __android_log_print(ANDROID_LOG_WARN, "CrossDeskHostInfo",
                          "preview parse rejected");
      return;
    }
    __android_log_print(ANDROID_LOG_INFO, "CrossDeskHostInfo",
                        "preview fps=%d rate=%d quality=%d", subscription->fps,
                        subscription->frame_rate, subscription->quality);
    const std::string peer_id(remote, remote_size);
    bool accepted = true;
    if (subscription->fps > 0) {
      accepted = MiniRtcUpdateVideoSettings(
                     peer, peer_id.data(), peer_id.size(),
                     static_cast<MiniRtcVideoQuality>(subscription->quality),
                     subscription->frame_rate,
                     static_cast<MiniRtcVideoDegradationPreference>(
                         subscription->EncoderPreference())) == 0;
    }
    if (accepted && subscription->max_bitrate_bps) {
      accepted = MiniRtcUpdateVideoBitrateLimit(peer, peer_id.data(), peer_id.size(),
                                                *subscription->max_bitrate_bps) == 0;
    }
    if (accepted) {
      accepted = MiniRtcSetVideoSendPaused(peer, peer_id.data(), peer_id.size(),
                                           subscription->fps == 0) == 0;
      if (accepted && subscription->fps > 0) ResendLastFrame();
    }
    if (accepted && subscription->frame_rate > 0) {
      preview_fps = std::clamp(subscription->frame_rate, 1, 60);
      platform->SetCaptureFrameRate(preview_fps.load());
    }
    __android_log_print(ANDROID_LOG_INFO, "CrossDeskHostInfo",
                        "preview accepted=%d", accepted ? 1 : 0);
    const auto reply = nlohmann::json{{"type", "deskhub_preview_status"},
                                      {"version", subscription->version},
                                      {"request_id", subscription->request_id},
                                      {"accepted", accepted}}
                           .dump();
    MiniRtcSendReliableDataFrameToPeer(peer, reply.data(), reply.size(),
                                       kControlStream, peer_id.data(),
                                       peer_id.size());
  }

  void ResendLastFrame() {
    std::lock_guard<std::mutex> lock(frame_mutex);
    if (!ControllerAllowed() || !peer || !has_last_frame || last_frame.empty())
      return;
    MiniRtcVideoFrame frame{};
    frame.data = reinterpret_cast<const char*>(last_frame.data());
    frame.size = last_frame.size();
    frame.width = static_cast<uint32_t>(last_frame_width);
    frame.height = static_cast<uint32_t>(last_frame_height);
    // The stored picture may be older than the cadence window; stamp the resend
    // with the current clock so the encoder queue accepts it.
    frame.captured_timestamp = MiniRtcGetSystemTimeMicros(peer);
    MiniRtcSendVideoFrame(peer, &frame, kDisplayStream);
  }

  void RequestKeyframe() {
    if (peer) MiniRtcRequestVideoKeyFrame(peer, kDisplayStream);
    ResendLastFrame();
  }

  // Encode size follows the physical display aspect ratio. The mirror surface
  // is portrait 864x1920 but represents a 1440x3200 panel (21:9-ish), so the
  // frame is centre-cropped to the panel's ratio; otherwise the controller
  // stretches it and the picture looks squashed.
  void ApplyAspect(int* width, int* height) const {
    const int panel_width = options.display_width;
    const int panel_height = options.display_height;
    if (panel_width < 2 || panel_height < 2 || *width < 2 || *height < 2) return;
    const bool portrait = *height >= *width;
    const int panel_long = portrait ? panel_height : panel_width;
    const int panel_short = portrait ? panel_width : panel_height;
    const int crop_x = *width;
    const int crop_y = std::max(2, (*width * panel_long / panel_short) & ~1);
    const int crop_x2 = std::max(2, (*height * panel_short / panel_long) & ~1);
    const int crop_y2 = *height;
    if (portrait) {
      *height = std::min(crop_y, crop_y2);
    } else {
      *width = std::min(crop_x2, crop_x);
    }
    *width = std::max(2, *width & ~1);
    *height = std::max(2, *height & ~1);
  }

  // Copies the centred visible window of a source NV12 frame into `out`.
  static void CropNv12(const std::uint8_t* source, int source_width,
                       int source_height, std::uint8_t* out, int width,
                       int height) {
    const int crop_x = ((source_width - width) / 2) & ~1;
    const int crop_y = ((source_height - height) / 2) & ~1;
    if (crop_x < 0 || crop_y < 0 || width <= 0 || height <= 0) return;
    for (int row = 0; row < height; ++row) {
      std::memcpy(out + static_cast<size_t>(row) * width,
                  source + static_cast<size_t>(crop_y + row) * source_width +
                      crop_x,
                  static_cast<size_t>(width));
    }
    std::uint8_t* uv_out = out + static_cast<size_t>(width) * height;
    const std::uint8_t* uv_source =
        source + static_cast<size_t>(source_width) * source_height;
    for (int row = 0; row < height / 2; ++row) {
      std::memcpy(uv_out + static_cast<size_t>(row) * width,
                  uv_source +
                      static_cast<size_t>(crop_y / 2 + row) * source_width +
                      crop_x,
                  static_cast<size_t>(width));
    }
  }

  void ApplyPanelSize(int width, int height, int density) {
    const int panel_width = std::max(2, width & ~1);
    const int panel_height = std::max(2, height & ~1);
    const bool unchanged = panel_width == options.display_width &&
                           panel_height == options.display_height;
    options.display_width = panel_width;
    options.display_height = panel_height;
    options.display_density = std::max(1, density);
    if (unchanged) return;
    const bool was_connected = connected;
    display_width = panel_width;
    display_height = panel_height;
    display_density = options.display_density;
    platform->OnDisplayConfigured(display_width, display_height,
                                  display_density);
    if (was_connected) {
      SendHostInformation();
      RequestKeyframe();
    }
  }

  void ConfigureDisplay(int width, int height, int density) {
    const int panel_width = std::max(2, width & ~1);
    const int panel_height = std::max(2, height & ~1);
    const bool unchanged = panel_width == display_width.load() &&
                           panel_height == display_height.load();
    options.display_width = panel_width;
    options.display_height = panel_height;
    if (unchanged) return;
    display_width = panel_width;
    display_height = panel_height;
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
  __android_log_print(ANDROID_LOG_INFO, "CrossDeskHost",
                      "HostPeer::Start pid=%d", static_cast<int>(getpid()));
  auto& d = *impl_;
  d.stopping = false;

  if (!d.options.certificate_bundle.empty()) {
    setenv("SSL_CERT_FILE", d.options.certificate_bundle.c_str(), 1);
  }
  // MiniRTC's own log carries no credentials (peer ids only); keep it so the
  // encoder/negotiation failures can be diagnosed on the device.
  MiniRtcConfigureLogging(MiniRtcLogDebug, nullptr, nullptr);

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
  // Trust windows and the static-picture retry must advance even when the
  // Android UI thread is frozen in the background.
  d.ticker = std::thread([&d]() {
    while (d.running.load()) {
      std::this_thread::sleep_for(std::chrono::seconds(1));
      if (d.running.load()) d.Tick();
    }
  });
  return 0;
}

void HostPeer::Stop() {
  if (!impl_) return;
  auto& d = *impl_;
  d.stopping = true;
  d.running = false;
  if (d.ticker.joinable()) d.ticker.join();
  if (d.trust_watchdog.joinable()) d.trust_watchdog.join();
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
  std::lock_guard<std::mutex> lock(d.frame_mutex);
  const size_t y_size = static_cast<size_t>(width) * height;
  const size_t total = y_size + y_size / 2;
  if (d.nv12.size() != total) d.nv12.resize(total);
  if (libyuv::ABGRToNV12(bgra, row_stride_bytes, d.nv12.data(), width,
                         d.nv12.data() + y_size, width, width, height) != 0)
    return;

  int encode_width = width;
  int encode_height = height;
  d.ApplyAspect(&encode_width, &encode_height);
  const std::uint8_t* pixels = d.nv12.data();
  if (encode_width != width || encode_height != height) {
    const size_t encode_y = static_cast<size_t>(encode_width) * encode_height;
    const size_t encode_total = encode_y + encode_y / 2;
    if (d.nv12_crop.size() != encode_total) d.nv12_crop.resize(encode_total);
    Impl::CropNv12(d.nv12.data(), width, height, d.nv12_crop.data(),
                   encode_width, encode_height);
    pixels = d.nv12_crop.data();
  }

  MiniRtcVideoFrame frame{};
  frame.data = reinterpret_cast<const char*>(pixels);
  frame.size = static_cast<size_t>(encode_width) * encode_height * 3 / 2;
  frame.width = static_cast<uint32_t>(encode_width);
  frame.height = static_cast<uint32_t>(encode_height);
  frame.captured_timestamp =
      captured_micros ? captured_micros : MiniRtcGetSystemTimeMicros(d.peer);
  d.last_frame.assign(reinterpret_cast<const std::uint8_t*>(frame.data),
                      reinterpret_cast<const std::uint8_t*>(frame.data) +
                          frame.size);
  d.last_frame_width = encode_width;
  d.last_frame_height = encode_height;
  d.last_frame_timestamp = frame.captured_timestamp;
  d.has_last_frame = true;
  if (!d.ControllerAllowed()) return;
  const int sent = MiniRtcSendVideoFrame(d.peer, &frame, kDisplayStream);
  if (sent != 0) {
    __android_log_print(ANDROID_LOG_ERROR, "CrossDeskHostVideo",
                        "send failed sent=%d size=%zu", sent, frame.size);
  }
  static std::atomic<uint64_t> debug_frames{0};
  const auto count = ++debug_frames;
  if (count % 30 == 1) {
    __android_log_print(ANDROID_LOG_INFO, "CrossDeskHostVideo",
                        "push #%llu %dx%d stride=%d sent=%d",
                        static_cast<unsigned long long>(count), encode_width,
                        encode_height, row_stride_bytes, sent);
  }
}

void HostPeer::ConfigureDisplay(int width, int height, int density) {
  if (impl_) impl_->ConfigureDisplay(width, height, density);
}

void HostPeer::ApplyPanelSize(int width, int height, int density) {
  if (impl_) impl_->ApplyPanelSize(width, height, density);
}

void HostPeer::RequestKeyFrame() {
  if (impl_) impl_->RequestKeyframe();
}

std::string HostPeer::device_id() const {
  return impl_ ? impl_->local_id : std::string();
}

bool HostPeer::Connected() const { return impl_ && impl_->connected.load(); }

bool HostPeer::HandleTrustMessage(const char* data, size_t size) {
  return impl_ && impl_->HandleTrustMessage(data, size);
}

void HostPeer::Tick() {
  if (impl_) impl_->Tick();
}

void HostPeer::SetTrustRequired(bool required) { impl_->trust_required = required; }

int HostPeer::frameRate() const { return impl_ ? impl_->preview_fps.load() : 30; }

MiniRtcPeerPtr* HostPeer::peer() const { return impl_ ? impl_->peer : nullptr; }

std::string HostPeer::deviceIdBase() const {
  if (!impl_) return {};
  const auto at = impl_->local_id.find('@');
  return at == std::string::npos ? impl_->local_id : impl_->local_id.substr(0, at);
}

}  // namespace crossdesk::android_host
