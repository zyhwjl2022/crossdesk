/*
 * JNI bridge for the Android controlled side.
 */

#include <jni.h>

#include <memory>
#include <string>

#include <nlohmann/json.hpp>
#include <remote_action.h>

#include "host_peer.h"

namespace {

JavaVM* g_vm = nullptr;

struct JavaPlatform final : crossdesk::android_host::HostPlatform {
  jobject owner = nullptr;
  jmethodID event = nullptr;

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
};

struct Bridge {
  std::unique_ptr<JavaPlatform> platform;
  std::unique_ptr<crossdesk::android_host::HostPeer> peer;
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

  bridge->peer = std::make_unique<crossdesk::android_host::HostPeer>(
      std::move(options), bridge->platform.get());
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
