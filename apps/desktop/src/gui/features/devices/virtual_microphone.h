/*
 * @Author: DI JUNKUN
 * @Date: 2026-12-02
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _VIRTUAL_MICROPHONE_H_
#define _VIRTUAL_MICROPHONE_H_

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

struct SDL_AudioStream;

namespace crossdesk {

// Feeds decoded 48 kHz, mono, signed 16-bit PCM into the playback side
// of the host's virtual cable. Other applications record its capture side.
class VirtualMicrophone {
 public:
  VirtualMicrophone();
  ~VirtualMicrophone();

#ifdef _WIN32
  // Whether any known virtual cable playback endpoint exists, so the host can
  // tell "no cable installed" apart from "the chosen cable is missing".
  static bool HasCableEndpoint();
  // The controller can still be waiting for permission after Open succeeds.
  bool IsReceiving() const { return receiving_.load(std::memory_order_relaxed); }
#endif
  // An empty preferred name keeps the legacy behaviour: pick a known virtual
  // cable automatically. A non-empty name must match exactly, because writing
  // into some other device would play the controller's voice out of the host's
  // speakers instead of making it recordable.
  bool Open(const std::string& preferred_device = {});
  bool Push(const void* pcm, std::size_t bytes);
  bool DeviceRemoved(std::uint32_t device);
  void Close();

 private:
#ifdef _WIN32
  std::atomic<bool> receiving_{false};
#endif
  std::mutex mutex_;
#if defined(__linux__) && !defined(__OHOS__)
  struct PulseCable;
  std::unique_ptr<PulseCable> cable_;
#else
  void CloseLocked();
  SDL_AudioStream* stream_ = nullptr;
  std::uint32_t physical_device_ = 0;
  std::uint32_t logical_device_ = 0;
#endif
};

}  // namespace crossdesk

#endif
