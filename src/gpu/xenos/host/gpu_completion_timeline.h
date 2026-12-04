/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#pragma once

#include <algorithm>
#include <cstdint>

#include <rex/assert.h>

namespace rex {
namespace gpu {

class GPUCompletionTimeline {
 public:
  GPUCompletionTimeline(const GPUCompletionTimeline&) = delete;
  GPUCompletionTimeline& operator=(const GPUCompletionTimeline&) = delete;
  GPUCompletionTimeline(GPUCompletionTimeline&&) = delete;
  GPUCompletionTimeline& operator=(GPUCompletionTimeline&&) = delete;

  // The implemention of completion timeline destruction must await all pending
  // submissions (including for releasing its own GPU API fences, but also
  // because code that uses the completion timeline may expect that, since the
  // completion timeline is generally the only way for it to know when its GPU
  // objects can be destroyed safely).
  virtual ~GPUCompletionTimeline() = default;

  // Always >= 1, so objects never used yet may be associated with the
  // submission index 0.
  u64 GetCurrentSubmission() const { return upcoming_submission_; }

  // Awaiting completion or updating the completed submission may mark the
  // device as lost.

  // The implementation is required to call `SetCompletedSubmission` if it has
  // been made aware that a submission has been completed.
  virtual void UpdateCompletedSubmission() = 0;

  u64 GetCompletedSubmissionFromLastUpdate() const { return completed_submission_; }

  u64 UpdateAndGetCompletedSubmission() {
    UpdateCompletedSubmission();
    return GetCompletedSubmissionFromLastUpdate();
  }

  bool AwaitSubmissionCompletion(const u64 awaited_submission) {
    REX_ASSERT(awaited_submission < upcoming_submission_);
    if (UpdateAndGetCompletedSubmission() < awaited_submission) {
      AwaitSubmissionImpl(awaited_submission);
    }
    // Recheck, the wait might have been incomplete if there was an error.
    return UpdateAndGetCompletedSubmission() >= awaited_submission;
  }

  bool AwaitMaxSubmissionsPendingAndUpdateCompleted(const u64 max_submissions_pending) {
    REX_ASSERT(max_submissions_pending);
    return AwaitSubmissionCompletion(GetCurrentSubmission() -
                                     std::min(max_submissions_pending, GetCurrentSubmission()));
  }

  bool AwaitAllSubmissions() { return AwaitSubmissionCompletion(GetCurrentSubmission() - 1); }

 protected:
  explicit GPUCompletionTimeline() = default;

  // Call only after a successful submission, so that it can be awaited later.
  void IncrementUpcomingSubmission() { ++upcoming_submission_; }

  void SetCompletedSubmission(const u64 new_completed_submission) {
    REX_ASSERT(new_completed_submission < upcoming_submission_);
    REX_ASSERT(new_completed_submission >= completed_submission_);
    completed_submission_ = new_completed_submission;
  }

  // The implementation may call `SetCompletedSubmission`, but is not required
  // to.
  virtual void AwaitSubmissionImpl(u64 awaited_submission) = 0;

 private:
  u64 upcoming_submission_ = 1;

  u64 completed_submission_ = 0;
};

}  // namespace gpu
}  // namespace rex
