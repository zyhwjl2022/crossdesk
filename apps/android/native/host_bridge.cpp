/*
 * JNI bridge for the Android controlled side.
 */

#include <jni.h>

#include <memory>
#include <string>

#include <nlohmann/json.hpp>
#include <minirtc.h>
#include <mobile_device_trust.h>
#include <remote_action.h>
#include <stream_names.h>

#include "host_peer.h"

#include <android/log.h>

namespace {

JavaVM* g_vm = nullptr;

struct JavaPlatform;

struct Bridge {
  std::unique_ptr<JavaPlatform> platform;
  std::unique_ptr<crossdesk::android_host::HostPeer> peer;
  crossdesk::android_host::HostPeer* owning_peer = nullptr;
};

struct JavaPlatform final : crossdesk::android_host::HostPlatform {
  jobject owner = nullptr;
  jmethodID event = nullptr;
  jmethodID trust_required = nullptr;
  jmethodID is_trusted = nullptr;
  jmethodID is_trusted_device = nullptr;
  jmethodID verify_proof = nullptr;
  jmethodID trust_message = nullptr;
  Bridge* bridge = nullptr;
  void* user_data = nullptr;

  void Emit(int type, const std::string& data) {
    if (!g_vm || !owner || !event) return;
    JNIEnv* env = nullptr;
    bool attached = false;
    if (g_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
      if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return;
      attached = true;
    }
    jstring value = env->NewStringUTF(data.c_str());
    if (value) {
      env->CallVoidMethod(owner, event, static_cast<jint>(type), value);
      env->DeleteLocalRef(value);
    }
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (attached) g_vm->DetachCurrentThread();
  }

  void InjectInput(const crossdesk::RemoteAction& action) override {
    Emit(3, action.to_json());
  }

  void ForwardTrustMessage(const std::string& json) override {
    if (!trust_message) return;
    JNIEnv* env = nullptr;
    bool attached = false;
    if (!Prepare(env, attached)) return;
    jstring value = env->NewStringUTF(json.c_str());
    if (value) {
      env->CallVoidMethod(owner, trust_message, value);
      env->DeleteLocalRef(value);
    }
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (attached) g_vm->DetachCurrentThread();
  }
  void SetCaptureFrameRate(int fps) override {
    Emit(4, std::to_string(fps));
  }
  void OnDisplayConfigured(int width, int height, int density) override {
    Emit(5, nlohmann::json{{"width", width},
                           {"height", height},
                           {"density", density}}
                .dump());
  }
  void OnIdentity(const std::string& id) override { Emit(1, id); }
  void OnConnection(bool connected, const std::string& remote) override {
    Emit(2, nlohmann::json{{"connected", connected}, {"remote", remote}}.dump());
  }
  void OnControllerTrusted(const std::string& public_key, const std::string& name,
                           const std::string& device_id) override {
    Emit(6, nlohmann::json{{"public_key", public_key},
                           {"name", name},
                           {"device_id", device_id}}
                .dump());
  }
  void OnControllerRejected(const std::string& device_id,
                            const std::string& reason) override {
    Emit(7, nlohmann::json{{"device_id", device_id}, {"reason", reason}}.dump());
    // Mirror the desktop host: an explicitly unproven controller is dropped.
    // This runs only for a failed proof or an expired challenge window, never
    // for a controller that is still answering the challenge.
    __android_log_print(ANDROID_LOG_INFO, "CrossDeskHostInfo",
                        "controller rejected id=%s reason=%s",
                        device_id.c_str(), reason.c_str());
    if (bridge && bridge->owning_peer && !device_id.empty() &&
        bridge->owning_peer->Connected()) {
      const std::string host = bridge->owning_peer->deviceIdBase();
      MiniRtcDisconnectPeerConnection(bridge->owning_peer->peer(),
                                      host.c_str(), device_id.c_str());
    }
  }
  bool TrustRequired() const override {
    return CallBool(trust_required, nullptr);
  }
  bool IsTrustedDeviceId(const std::string& device_id) const override {
    if (!is_trusted_device) return false;
    JNIEnv* env = nullptr;
    bool attached = false;
    if (!Prepare(env, attached)) return false;
    jstring value = env->NewStringUTF(device_id.c_str());
    jboolean result = JNI_FALSE;
    if (value) {
      result = env->CallBooleanMethod(owner, is_trusted_device, value);
      env->DeleteLocalRef(value);
    }
    if (env->ExceptionCheck()) { env->ExceptionClear(); result = JNI_FALSE; }
    if (attached) g_vm->DetachCurrentThread();
    return result == JNI_TRUE;
  }

  bool IsTrusted(const std::string& public_key) const override {
    JNIEnv* env = nullptr;
    bool attached = false;
    if (!Prepare(env, attached)) return false;
    jstring key = env->NewStringUTF(public_key.c_str());
    jboolean result = env->CallBooleanMethod(owner, is_trusted, key);
    if (env->ExceptionCheck()) { env->ExceptionClear(); result = JNI_FALSE; }
    env->DeleteLocalRef(key);
    if (attached) g_vm->DetachCurrentThread();
    return result == JNI_TRUE;
  }
  bool VerifyProof(const std::string& proof_json, const std::string& nonce,
                   const std::string& public_key, const std::string& name,
                   const std::string& device_id) override {
    JNIEnv* env = nullptr;
    bool attached = false;
    if (!Prepare(env, attached) || !verify_proof) {
      if (attached) g_vm->DetachCurrentThread();
      return false;
    }
    jstring proof = env->NewStringUTF(proof_json.c_str());
    jstring nonce_value = env->NewStringUTF(nonce.c_str());
    jstring key = env->NewStringUTF(public_key.c_str());
    jstring display = env->NewStringUTF(name.c_str());
    jstring id = env->NewStringUTF(device_id.c_str());
    jboolean result = env->CallBooleanMethod(owner, verify_proof, proof,
                                             nonce_value, key, display, id);
    if (env->ExceptionCheck()) { env->ExceptionClear(); result = JNI_FALSE; }
    for (jstring value : {proof, nonce_value, key, display, id})
      env->DeleteLocalRef(value);
    if (attached) g_vm->DetachCurrentThread();
    return result == JNI_TRUE;
  }

  bool Prepare(JNIEnv*& env, bool& attached) const {
    if (!g_vm || !owner) return false;
    attached = false;
    if (g_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
      if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return false;
      attached = true;
    }
    return true;
  }
  bool CallBool(jmethodID method, jstring argument) const {
    if (!method) return false;
    JNIEnv* env = nullptr;
    bool attached = false;
    if (!Prepare(env, attached)) return false;
    jboolean result = env->CallBooleanMethod(owner, method, argument);
    if (env->ExceptionCheck()) { env->ExceptionClear(); result = JNI_FALSE; }
    if (attached) g_vm->DetachCurrentThread();
    return result == JNI_TRUE;
  }
};

Bridge* From(jlong handle) { return reinterpret_cast<Bridge*>(handle); }

}  // namespace

namespace crossdesk::android_host {
void SetJavaVm(JavaVM* vm) { g_vm = vm; }
}  // namespace crossdesk::android_host

extern "C" JNIEXPORT jlong JNICALL
Java_cn_zyhwjl_crossdeskhost_HostPeer_nCreate(
    JNIEnv* env, jclass, jobject owner, jstring host, jint port, jstring identity,
    jstring log_directory, jstring certificate_bundle, jstring app_version,
    jstring device_name, jstring trust_seed, jint width, jint height, jint density) {
  if (!owner) return 0;
  auto bridge = std::make_unique<Bridge>();
  bridge->platform = std::make_unique<JavaPlatform>();
  bridge->platform->owner = env->NewGlobalRef(owner);
  auto cls = env->GetObjectClass(owner);
  bridge->platform->event = env->GetMethodID(cls, "onHostEvent", "(ILjava/lang/String;)V");
  bridge->platform->trust_required = env->GetMethodID(cls, "hostTrustRequired", "()Z");
  bridge->platform->is_trusted = env->GetMethodID(cls, "hostIsTrusted", "(Ljava/lang/String;)Z");
  bridge->platform->is_trusted_device =
      env->GetMethodID(cls, "hostIsTrustedDeviceId", "(Ljava/lang/String;)Z");
  bridge->platform->trust_message = env->GetMethodID(cls, "hostTrustMessage",
      "(Ljava/lang/String;)V");
  bridge->platform->verify_proof = env->GetMethodID(cls, "hostVerifyProof",
      "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)Z");
  env->DeleteLocalRef(cls);
  if (!bridge->platform->event) return 0;

  auto String = [env](jstring value) {
    if (!value) return std::string();
    const char* bytes = env->GetStringUTFChars(value, nullptr);
    std::string result = bytes ? bytes : "";
    if (bytes) env->ReleaseStringUTFChars(value, bytes);
    return result;
  };

  crossdesk::android_host::HostOptions options;
  options.signal_host = String(host);
  options.signal_port = port;
  options.identity = String(identity);
  options.log_directory = String(log_directory);
  options.certificate_bundle = String(certificate_bundle);
  options.app_version = String(app_version);
  options.device_name = String(device_name);
  options.trust_seed = String(trust_seed);
  options.display_width = width;
  options.display_height = height;
  options.display_density = density;

  bridge->platform->bridge = bridge.get();
  bridge->peer = std::make_unique<crossdesk::android_host::HostPeer>(
      std::move(options), bridge->platform.get());
  bridge->owning_peer = bridge->peer.get();
  return reinterpret_cast<jlong>(bridge.release());
}

extern "C" JNIEXPORT jint JNICALL
Java_cn_zyhwjl_crossdeskhost_HostPeer_nStart(JNIEnv*, jclass, jlong handle) {
  auto* bridge = From(handle);
  return bridge && bridge->peer ? bridge->peer->Start() : -1;
}

extern "C" JNIEXPORT void JNICALL
Java_cn_zyhwjl_crossdeskhost_HostPeer_nStop(JNIEnv*, jclass, jlong handle) {
  if (auto* bridge = From(handle); bridge && bridge->peer) bridge->peer->Stop();
}

extern "C" JNIEXPORT void JNICALL
Java_cn_zyhwjl_crossdeskhost_HostPeer_nDestroy(JNIEnv* env, jclass, jlong handle) {
  auto* bridge = From(handle);
  if (!bridge) return;
  bridge->peer.reset();
  if (bridge->platform && bridge->platform->owner) {
    if (g_vm) {
      JNIEnv* current = nullptr;
      bool attached = false;
      if (g_vm->GetEnv(reinterpret_cast<void**>(&current), JNI_VERSION_1_6) != JNI_OK) {
        if (g_vm->AttachCurrentThread(&current, nullptr) == JNI_OK) attached = true;
      }
      if (current) current->DeleteGlobalRef(bridge->platform->owner);
      if (attached) g_vm->DetachCurrentThread();
    }
    bridge->platform->owner = nullptr;
  }
  delete bridge;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_cn_zyhwjl_crossdeskhost_HostPeer_nPushFrame(
    JNIEnv* env, jclass, jlong handle, jobject frame, jint width, jint height,
    jint row_stride, jlong timestamp_us) {
  auto* bridge = From(handle);
  if (!bridge || !bridge->peer || !frame) return JNI_FALSE;
  auto* pixels = static_cast<const std::uint8_t*>(env->GetDirectBufferAddress(frame));
  const auto capacity = env->GetDirectBufferCapacity(frame);
  if (!pixels || capacity < 0 || width < 2 || height < 2 || row_stride < width * 4 ||
      capacity < static_cast<jlong>(row_stride) * height)
    return JNI_FALSE;
  bridge->peer->PushFrame(pixels, width, height, row_stride,
                          static_cast<std::uint64_t>(timestamp_us));
  return JNI_TRUE;
}

extern "C" JNIEXPORT void JNICALL
Java_cn_zyhwjl_crossdeskhost_HostPeer_nConfigureDisplay(
    JNIEnv*, jclass, jlong handle, jint width, jint height, jint density) {
  if (auto* bridge = From(handle); bridge && bridge->peer)
    bridge->peer->ConfigureDisplay(width, height, density);
}

extern "C" JNIEXPORT void JNICALL
Java_cn_zyhwjl_crossdeskhost_HostPeer_nApplyPanelSize(JNIEnv*, jclass, jlong handle,
                                                      jint width, jint height,
                                                      jint density) {
  if (auto* bridge = From(handle); bridge && bridge->peer)
    bridge->peer->ApplyPanelSize(width, height, density);
}

extern "C" JNIEXPORT void JNICALL
Java_cn_zyhwjl_crossdeskhost_HostPeer_nRequestKeyFrame(JNIEnv*, jclass,
                                                       jlong handle) {
  if (auto* bridge = From(handle); bridge && bridge->peer)
    bridge->peer->RequestKeyFrame();
}

extern "C" JNIEXPORT jstring JNICALL
Java_cn_zyhwjl_crossdeskhost_HostPeer_nDeviceId(JNIEnv* env, jclass,
                                                jlong handle) {
  auto* bridge = From(handle);
  if (!bridge || !bridge->peer) return nullptr;
  return env->NewStringUTF(bridge->peer->device_id().c_str());
}

extern "C" JNIEXPORT void JNICALL
Java_cn_zyhwjl_crossdeskhost_HostPeer_nSetTrustPolicy(JNIEnv*, jclass, jlong handle,
                                                      jboolean required) {
  if (auto* bridge = From(handle); bridge && bridge->peer)
    bridge->peer->SetTrustRequired(required == JNI_TRUE);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_cn_zyhwjl_crossdeskhost_HostPeer_nHandleTrustMessage(JNIEnv* env, jclass,
                                                          jlong handle, jstring json) {
  auto* bridge = From(handle);
  if (!bridge || !bridge->peer || !json) return JNI_FALSE;
  const char* bytes = env->GetStringUTFChars(json, nullptr);
  const jsize size = env->GetStringUTFLength(json);
  bool handled = bytes && bridge->peer->HandleTrustMessage(bytes, static_cast<size_t>(size));
  if (bytes) env->ReleaseStringUTFChars(json, bytes);
  return handled ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_cn_zyhwjl_crossdeskhost_HostPeer_nTick(JNIEnv*, jclass, jlong handle) {
  if (auto* bridge = From(handle); bridge && bridge->peer) bridge->peer->Tick();
}

extern "C" JNIEXPORT jstring JNICALL
Java_cn_zyhwjl_crossdeskhost_HostPeer_nDeviceIdJson(JNIEnv* env, jclass, jlong handle) {
  auto* bridge = From(handle);
  if (!bridge || !bridge->peer) return nullptr;
  return env->NewStringUTF(bridge->peer->device_id().c_str());
}

extern "C" JNIEXPORT jint JNICALL
Java_cn_zyhwjl_crossdeskhost_HostPeer_nFrameRate(JNIEnv*, jclass, jlong handle) {
  auto* bridge = From(handle);
  return bridge && bridge->peer ? bridge->peer->frameRate() : 30;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_cn_zyhwjl_crossdeskhost_HostPeer_nConnected(JNIEnv*, jclass, jlong handle) {
  auto* bridge = From(handle);
  return bridge && bridge->peer && bridge->peer->Connected() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_cn_zyhwjl_crossdeskhost_HostPeer_nVerifyProof(
    JNIEnv* env, jclass, jstring proof, jstring nonce, jstring public_key,
    jstring name, jstring device_id) {
  if (!proof || !nonce || !public_key || !name || !device_id) return JNI_FALSE;
  auto String = [env](jstring value) {
    const char* bytes = env->GetStringUTFChars(value, nullptr);
    std::string result = bytes ? bytes : "";
    if (bytes) env->ReleaseStringUTFChars(value, bytes);
    return result;
  };
  const std::string nonce_text = String(nonce);
  const std::string key_text = String(public_key);
  const std::string name_text = String(name);
  const std::string device_text = String(device_id);
  try {
    // The transcript is the canonical JSON array shared with the desktop host;
    // ED25519 verify only needs the public key.
    struct PublicOnlyIdentity {
      explicit PublicOnlyIdentity(std::string key) : public_key(std::move(key)) {}
      std::string public_key;
    };
    auto message = nlohmann::json::parse(String(proof), nullptr, false);
    if (!message.is_object() || message.value("version", 0) != 1 ||
        message.value("nonce", std::string()) != nonce_text ||
        message.value("public_key", std::string()) != key_text)
      return JNI_FALSE;
    const std::string signature = message.value("signature", std::string());
    const std::string transcript = nlohmann::json::array(
        {"crossdesk.device-trust.v1", nonce_text, key_text, device_text,
         name_text}).dump();
    const auto verified = crossdesk::mobile_controller::VerifyDetachedSignature(
        key_text, transcript, signature);
    return verified ? JNI_TRUE : JNI_FALSE;
  } catch (...) {
    return JNI_FALSE;
  }
}
