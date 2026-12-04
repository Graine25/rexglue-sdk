/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#pragma once

#include <deque>
#include <optional>
#include <utility>
#include <vector>

#include <rex/assert.h>
#include "gpu/xenos/host/gpu_completion_timeline.h"
#include "gpu/xenos/host/vulkan/vulkan_device.h"

namespace rex {
namespace gpu {
namespace vulkan {

class VulkanGPUCompletionTimeline : public GPUCompletionTimeline {
 public:
  explicit VulkanGPUCompletionTimeline(VulkanDevice* const vulkan_device,
                                       const char* const name = "")
      : vulkan_device_(vulkan_device), name_(name) {}

  const char* name() const { return name_; }
  size_t GetPendingSubmissionCount() const { return pending_submission_fences_.size(); }
  u64 GetFrontPendingSubmission() const {
    return pending_submission_fences_.empty() ? 0 : pending_submission_fences_.front().first;
  }

  VulkanGPUCompletionTimeline(const VulkanGPUCompletionTimeline&) = delete;
  VulkanGPUCompletionTimeline& operator=(const VulkanGPUCompletionTimeline&) = delete;
  VulkanGPUCompletionTimeline(VulkanGPUCompletionTimeline&&) = delete;
  VulkanGPUCompletionTimeline& operator=(VulkanGPUCompletionTimeline&&) = delete;

  ~VulkanGPUCompletionTimeline();

  class FenceAcquisition {
   public:
    explicit FenceAcquisition(VulkanGPUCompletionTimeline* const submission_tracker,
                              const VkFence fence)
        : completion_timeline_(submission_tracker), fence_(fence) {
      REX_ASSERT(submission_tracker);
      REX_ASSERT(fence != VK_NULL_HANDLE);
    }

    FenceAcquisition(const FenceAcquisition&) = delete;
    FenceAcquisition& operator=(const FenceAcquisition&) = delete;

    FenceAcquisition(FenceAcquisition&& other)
        : completion_timeline_(other.completion_timeline_),
          fence_(other.fence_),
          submission_successful_(other.submission_successful_) {
      other.completion_timeline_ = nullptr;
      other.fence_ = VK_NULL_HANDLE;
      other.submission_successful_.reset();
    }

    ~FenceAcquisition() {
      if (completion_timeline_ && fence_) {
#ifndef NDEBUG
        REX_ASSERT(completion_timeline_->fences_acquired_);
        --completion_timeline_->fences_acquired_;
#endif
        if (submission_successful_.value_or(false)) {
          REX_ASSERT(completion_timeline_->pending_submission_fences_.empty() ||
                     completion_timeline_->pending_submission_fences_.front().first <
                         completion_timeline_->GetCurrentSubmission());
          completion_timeline_->pending_submission_fences_.emplace_back(
              completion_timeline_->GetCurrentSubmission(), fence_);
          completion_timeline_->IncrementUpcomingSubmission();
        } else {
          completion_timeline_->free_fences_.push_back(fence_);
        }
      }
    }

    VkFence GetFenceForSubmitting() {
      // Don't mark the fence as used in a submission if already tried to
      // submit, but failed.
      REX_ASSERT(!submission_successful_.has_value() || *submission_successful_);
      submission_successful_ = true;
      return fence_;
    }

    void SetSubmissionFailedOrAborted() { submission_successful_ = false; }

   private:
    VulkanGPUCompletionTimeline* completion_timeline_ = nullptr;

    VkFence fence_ = VK_NULL_HANDLE;

    std::optional<bool> submission_successful_;
  };

  // If the submission has succeeded (`GetFenceForSubmitting` was called, but
  // `SetSubmissionFailedOrAborted` was not), will advance to the next
  // submission once the acquisition is released.
  //
  // It's possible to acquire a fence not right before submitting, but also well
  // in advance, such as before recording the command buffer, for instance, to
  // skip recording it if fence acquisition has failed.
  //
  // Acquiring a fence also updates the completed submission in order to reuse
  // fences if this completion timeline is used without regular checks or waits
  // (for instance, if it's supplementary to another completion timeline, and
  // awaited only before destroying something).
  [[nodiscard]] std::optional<FenceAcquisition> AcquireFenceForSubmission(
      VkResult* result_out_opt = nullptr);

  VkResult AcquireFenceAndSubmit(u32 queue_family_index, u32 queue_index, u32 submit_count,
                                 const VkSubmitInfo* submits);

  void UpdateCompletedSubmission() override;

 protected:
  void AwaitSubmissionImpl(u64 awaited_submission) override;

 private:
  VulkanDevice* const vulkan_device_;
  const char* const name_;

  std::vector<VkFence> free_fences_;

  // <Submission index, fence>, in submission index order.
  std::deque<std::pair<u64, VkFence>> pending_submission_fences_;

#ifndef NDEBUG
  size_t fences_acquired_ = 0;
#endif
};

}  // namespace vulkan
}  // namespace gpu
}  // namespace rex
