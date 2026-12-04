/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_METAL_METAL_GPU_COMPLETION_TIMELINE_H_
#define XENIA_UI_METAL_METAL_GPU_COMPLETION_TIMELINE_H_

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>

#include <Metal/Metal.hpp>
#include "gpu/xenos/host/gpu_completion_timeline.h"

namespace rex {
namespace gpu {
namespace metal {

class MetalGPUCompletionTimeline : public GPUCompletionTimeline {
 public:
  static std::unique_ptr<MetalGPUCompletionTimeline> Create(MTL::Device* device);

  MetalGPUCompletionTimeline(const MetalGPUCompletionTimeline&) = delete;
  MetalGPUCompletionTimeline& operator=(const MetalGPUCompletionTimeline&) = delete;
  MetalGPUCompletionTimeline(MetalGPUCompletionTimeline&&) = delete;
  MetalGPUCompletionTimeline& operator=(MetalGPUCompletionTimeline&&) = delete;

  ~MetalGPUCompletionTimeline();

  MTL::SharedEvent* GetSharedEvent() const { return shared_event_; }

  // Returns whether signaling was scheduled successfully.
  bool SignalAndAdvance(MTL::CommandBuffer* command_buffer);

  void UpdateCompletedSubmission() override;

 protected:
  void AwaitSubmissionImpl(u64 awaited_submission) override;

 private:
  explicit MetalGPUCompletionTimeline(MTL::SharedEvent* shared_event);

  MTL::SharedEvent* shared_event_ = nullptr;

  std::atomic<u64> completed_fallback_{0};
  std::mutex fallback_mutex_;
  std::condition_variable fallback_cv_;
};

}  // namespace metal
}  // namespace gpu
}  // namespace rex

#endif  // XENIA_UI_METAL_METAL_GPU_COMPLETION_TIMELINE_H_
