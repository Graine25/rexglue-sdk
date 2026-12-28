/**
 * @file        gpu/xenos/pipeline_creation_failure.h
 * @brief       Failed state of a cached pipeline, so draws do not retry its creation.
 *
 * @copyright   Copyright (c) 2026 Rien Gupta <rgupta9@scu.edu>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */
#pragma once

#include <atomic>

#include <rex/types.h>

namespace rex::gpu {

enum class FailedPipelineAction : u8 {
  kNone,
  kRebuild,
  kFail,
};

class PipelineCreationFailure {
 public:
  PipelineCreationFailure() = default;
  PipelineCreationFailure(const PipelineCreationFailure& other)
      : failed_(other.failed_.load(std::memory_order_acquire)),
        from_storage_(other.from_storage_) {}
  PipelineCreationFailure& operator=(const PipelineCreationFailure& other) {
    failed_.store(other.failed_.load(std::memory_order_acquire), std::memory_order_release);
    from_storage_ = other.from_storage_;
    return *this;
  }

  void MarkFromStorage() { from_storage_ = true; }
  void MarkFailed() { failed_.store(true, std::memory_order_release); }

  bool IsFailed() const { return failed_.load(std::memory_order_acquire); }
  bool IsFromStorage() const { return from_storage_; }

  FailedPipelineAction Resolve(bool pending, bool created) {
    if (pending || created || !failed_.load(std::memory_order_acquire)) {
      return FailedPipelineAction::kNone;
    }
    if (!from_storage_) {
      return FailedPipelineAction::kFail;
    }
    from_storage_ = false;
    failed_.store(false, std::memory_order_relaxed);
    return FailedPipelineAction::kRebuild;
  }

 private:
  std::atomic<bool> failed_{false};
  bool from_storage_ = false;
};

}  // namespace rex::gpu
