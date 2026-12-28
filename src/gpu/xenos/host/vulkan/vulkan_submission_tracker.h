/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2021 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#pragma once

#include <cstdint>
#include <deque>
#include <utility>
#include <vector>

#include <rex/assert.h>
#include <rex/logging/log_category.h>
#include <rex/types.h>
#include <rex/utility.h>
#include "gpu/xenos/host/vulkan/vulkan_device.h"

namespace rex {
namespace gpu {
namespace vulkan {

class VulkanSubmissionTracker : public rex::NonCopyable {
 public:
  class FenceAcquisition : public rex::MoveOnly {
   public:
    FenceAcquisition() = default;
    FenceAcquisition(VulkanSubmissionTracker& submission_tracker, VkFence fence)
        : submission_tracker_(&submission_tracker), fence_(fence) {}
    FenceAcquisition(FenceAcquisition&& fence_acquisition) noexcept
        : submission_tracker_(std::exchange(fence_acquisition.submission_tracker_, nullptr)),
          fence_(std::exchange(fence_acquisition.fence_, VK_NULL_HANDLE)),
          signal_failed_(std::exchange(fence_acquisition.signal_failed_, false)) {}
    FenceAcquisition& operator=(FenceAcquisition&& fence_acquisition) noexcept {
      if (this == &fence_acquisition) {
        return *this;
      }
      Release();
      submission_tracker_ = std::exchange(fence_acquisition.submission_tracker_, nullptr);
      fence_ = std::exchange(fence_acquisition.fence_, VK_NULL_HANDLE);
      signal_failed_ = std::exchange(fence_acquisition.signal_failed_, false);
      return *this;
    }
    ~FenceAcquisition() { Release(); }

    VkFence GetFence() { return fence_; }

    void SubmissionFailedOrDiscarded();
    void MarkFenceSignalFailed() { signal_failed_ = true; }

   private:
    void Release() noexcept;

    VulkanSubmissionTracker* submission_tracker_ = nullptr;
    VkFence fence_ = VK_NULL_HANDLE;
    bool signal_failed_ = false;
  };

  VulkanSubmissionTracker(const VulkanDevice* vulkan_device) : vulkan_device_(vulkan_device) {
    REX_ASSERT(vulkan_device != nullptr);
  }

  ~VulkanSubmissionTracker() {
    log::NoThrow(log::gpu, [this] { Shutdown(); });
  }

  void Shutdown();

  u64 GetCurrentSubmission() const { return submission_current_; }
  u64 UpdateAndGetCompletedSubmission();

  bool AwaitSubmissionCompletion(u64 submission_index);
  bool AwaitAllSubmissionsCompletion() {
    return AwaitSubmissionCompletion(submission_current_ - 1);
  }

  [[nodiscard]] FenceAcquisition AcquireFenceToAdvanceSubmission();

 private:
  const VulkanDevice* vulkan_device_;
  u64 submission_current_ = 1;
  u64 submission_completed_on_gpu_ = 0;
  VkFence fence_acquired_ = VK_NULL_HANDLE;
  std::deque<std::pair<u64, VkFence>> fences_pending_;
  std::vector<VkFence> fences_reclaimed_;
};

}  // namespace vulkan
}  // namespace gpu
}  // namespace rex
