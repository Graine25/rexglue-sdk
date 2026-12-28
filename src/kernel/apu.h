/**
 * @file        kernel/apu.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <array>
#include <atomic>
#include <memory>
#include <mutex>

#include <rex/platform.h>
#include <rex/apu/audio_system.h>
#include <rex/platform/lock_order.h>
#include <rex/platform/thread.h>
#include <rex/platform/sync.h>
#include <rex/result.h>
#include <rex/kernel/types/status.h>
#include <rex/types.h>
#include <rex/utility.h>

namespace rex {
namespace kernel {
class TitleRuntime;
}  // namespace kernel
}  // namespace rex

namespace rex::kernel {

class XMADecoder;

class APU : public NonCopyable {
 public:
  static constexpr u32 kMaxClients = 8;

  APU(TitleRuntime& runtime, rex::apu::IAudioSystem* audio);

  ~APU();

  [[nodiscard]] Result<void> Setup();

  void StopWorker();

  void Shutdown();

  [[nodiscard]] Result<u32> RegisterClient(u32 callback, u32 callback_arg);

  void UnregisterClient(u32 index);

  void SubmitFrame(u32 index, u32 samples_ptr);

  void SetPaused(bool paused);

  bool IsPaused() const { return paused_.load(); }

  void Silence();

  bool IsSilenced() const { return silenced_.load(); }

  XMADecoder& GetXMADecoder() { return *xma_decoder_; }

  u32 GetOutputChannels() const;

  u32 CountCredits(u32 index);

  bool TakeCredit(u32 index);

 private:
  struct Client {
    rex::apu::AudioStreamID stream{};
    u32 callback = 0;
    u32 callback_arg = 0;
    u32 wrapped_callback_arg = 0;
    bool in_use = false;
    bool refused_logged = false;
    bool faded = false;
  };

  void WorkerMain();

  TitleRuntime& runtime_;
  rex::apu::IAudioSystem* audio_;
  u32 queued_frames_;
  std::unique_ptr<XMADecoder> xma_decoder_;
  std::atomic<bool> worker_running_{false};
  X_HANDLE worker_thread_ = 0;
  platform::RankedMutex mutex_{rex::platform::lock_rank::kObjectState};
  std::array<Client, kMaxClients> clients_{};
  std::array<std::unique_ptr<platform::Semaphore>, kMaxClients> semaphores_;
  std::unique_ptr<platform::Event> shutdown_event_;
  std::array<platform::WaitHandle*, kMaxClients + 1> wait_handles_{};
  std::mutex pause_mutex_;
  std::atomic<bool> paused_{false};
  std::atomic<bool> silenced_{false};
  bool parked_ = false;
  platform::Fence pause_fence_;
  std::unique_ptr<platform::Event> resume_event_;
};

}  // namespace rex::kernel
