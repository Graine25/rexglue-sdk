/**
 * @file        kernel/dispatcher.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <list>
#include <memory>
#include <optional>
#include <vector>

#include <rex/kernel/types/thread.h>
#include <rex/platform.h>
#include <rex/types.h>
#include <rex/platform/lock_order.h>
#include <rex/platform/timer.h>
#include <rex/kernel/thread_registry.h>
#include <rex/utility.h>

namespace rex {
namespace kernel {
class TitleRuntime;
}  // namespace kernel
}  // namespace rex

namespace rex::kernel {

struct X_KPCR;
class ThreadState;

void EnterInterrupt();

bool LeaveInterrupt();

class Dispatcher final : public IOverlappedDispatcher, public IDPCQueue {
 public:
  explicit Dispatcher(TitleRuntime& runtime);
  ~Dispatcher() override;

  void Complete(u32 overlapped, const CompletionOptions& options) override;
  void Publish(rex::MoveOnlyFunction<void()> publish) override;
  u32 Observe(rex::MoveOnlyFunction<u32()> observe) override;
  void CompleteDeferred(u32 overlapped, rex::MoveOnlyFunction<void()> work,
                        const CompletionOptions& options, rex::MoveOnlyFunction<void()> pre = {},
                        rex::MoveOnlyFunction<void()> post = {}) override;
  void CompleteDeferred(u32 overlapped, rex::MoveOnlyFunction<CompletionOptions()> work,
                        rex::MoveOnlyFunction<void()> pre = {},
                        rex::MoveOnlyFunction<void()> post = {}) override;
  bool Queue(u32 dpc, u32 arg1, u32 arg2) override;
  bool Remove(u32 dpc) override;
  void Drain() override;

  bool HasQueuedDPCs();

  void Post(rex::MoveOnlyFunction<void()> work);

  void PostDrain();

  bool IsDispatchThread() const;

  bool IsRunning() const;

  ThreadPin FindThread() const;

  bool TrackTimerExpiry(std::weak_ptr<rex::platform::TimerQueueWaitItem> expiry);

  void Start();

  void RequestStop();

  void Stop(std::chrono::milliseconds timeout);

 private:
  struct QueuedDPC {
    u32 address;
    u32 routine;
    u32 context;
    u32 arg1;
    u32 arg2;
  };

  struct DPCImpersonationScope {
    u8 previous_irql;
  };

  DPCImpersonationScope BeginDPCImpersonation(X_KPCR& pcr);
  void EndDPCImpersonation(X_KPCR& pcr, const DPCImpersonationScope& scope);
  std::optional<QueuedDPC> PopDPC();
  void RunQueuedDPCs(ThreadState& state);
  void CompleteOverlappedEx(u32 overlapped, X_RESULT result, u32 extended_error, u32 length);

  TitleRuntime& runtime_;
  u32 dpc_list_head_ = 0;
  u32 dpc_stack_base_ = 0;
  u32 dpc_stack_top_ = 0;
  std::atomic<bool> draining_{false};
  std::atomic<u32> queued_dpcs_{0};
  rex::platform::RankedMutex dpc_mutex_{rex::platform::lock_rank::kDPC};
  rex::platform::RankedMutex dispatch_mutex_{rex::platform::LockRank::kLeaf};
  std::condition_variable_any dispatch_cond_;
  std::list<rex::MoveOnlyFunction<void()>> dispatch_queue_;
  std::atomic<bool> dispatch_thread_running_{false};
  X_HANDLE dispatch_thread_ = 0;
  rex::platform::RankedMutex expiry_mutex_{rex::platform::LockRank::kLeaf};
  std::vector<std::weak_ptr<rex::platform::TimerQueueWaitItem>> timer_expiries_;
  bool expiries_stopped_ = true;
};

}  // namespace rex::kernel
