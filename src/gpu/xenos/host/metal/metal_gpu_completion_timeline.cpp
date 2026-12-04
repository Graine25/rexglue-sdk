/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "gpu/xenos/host/metal/metal_gpu_completion_timeline.h"

#include <limits>

#include <Foundation/NSString.hpp>
#include <rex/logging/log_category.h>

namespace rex {
namespace gpu {
namespace metal {

std::unique_ptr<MetalGPUCompletionTimeline> MetalGPUCompletionTimeline::Create(
    MTL::Device* device) {
  if (!device) {
    return nullptr;
  }
  MTL::SharedEvent* shared_event = device->newSharedEvent();
  if (shared_event) {
    shared_event->setLabel(NS::String::string("XeniaSubmissionTimeline", NS::UTF8StringEncoding));
  } else {
    REXGPU_WARN(
        "MetalGPUCompletionTimeline: SharedEvent unavailable; "
        "falling back to completion handlers");
  }
  return std::unique_ptr<MetalGPUCompletionTimeline>(new MetalGPUCompletionTimeline(shared_event));
}

MetalGPUCompletionTimeline::MetalGPUCompletionTimeline(MTL::SharedEvent* shared_event)
    : shared_event_(shared_event) {}

MetalGPUCompletionTimeline::~MetalGPUCompletionTimeline() {
  const u64 last_submission = GetCurrentSubmission() - 1;
  if (last_submission) {
    if (shared_event_) {
      shared_event_->waitUntilSignaledValue(last_submission, std::numeric_limits<u64>::max());
    } else {
      std::unique_lock<std::mutex> lock(fallback_mutex_);
      fallback_cv_.wait(lock, [this, last_submission] {
        return completed_fallback_.load(std::memory_order_acquire) >= last_submission;
      });
    }
  }
  if (shared_event_) {
    shared_event_->release();
    shared_event_ = nullptr;
  }
}

bool MetalGPUCompletionTimeline::SignalAndAdvance(MTL::CommandBuffer* command_buffer) {
  if (!command_buffer) {
    return false;
  }
  const u64 submission = GetCurrentSubmission();
  if (shared_event_) {
    command_buffer->encodeSignalEvent(shared_event_, submission);
  } else {
    command_buffer->addCompletedHandler([this, submission](MTL::CommandBuffer*) {
      u64 previous = completed_fallback_.load(std::memory_order_relaxed);
      while (submission > previous &&
             !completed_fallback_.compare_exchange_weak(
                 previous, submission, std::memory_order_release, std::memory_order_relaxed)) {}
      fallback_cv_.notify_all();
    });
  }
  IncrementUpcomingSubmission();
  return true;
}

void MetalGPUCompletionTimeline::UpdateCompletedSubmission() {
  u64 completed = 0;
  if (shared_event_) {
    completed = shared_event_->signaledValue();
  } else {
    completed = completed_fallback_.load(std::memory_order_acquire);
  }
  const u64 max_completed = GetCurrentSubmission() - 1;
  if (completed > max_completed) {
    completed = max_completed;
  }
  if (completed > GetCompletedSubmissionFromLastUpdate()) {
    SetCompletedSubmission(completed);
  }
}

void MetalGPUCompletionTimeline::AwaitSubmissionImpl(u64 awaited_submission) {
  if (shared_event_) {
    shared_event_->waitUntilSignaledValue(awaited_submission, std::numeric_limits<u64>::max());
    return;
  }
  std::unique_lock<std::mutex> lock(fallback_mutex_);
  fallback_cv_.wait(lock, [this, awaited_submission] {
    return completed_fallback_.load(std::memory_order_acquire) >= awaited_submission;
  });
}

}  // namespace metal
}  // namespace gpu
}  // namespace rex
