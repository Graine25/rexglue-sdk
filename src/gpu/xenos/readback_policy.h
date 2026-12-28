/**
 * @file        gpu/xenos/readback_policy.h
 * @brief       Lifetime, eviction and read choices for double buffered GPU readback slots.
 *
 * @copyright   Copyright (c) 2026 Rien Gupta <rgupta9@scu.edu>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */
#pragma once

#include <algorithm>
#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

#include <rex/types.h>

namespace rex::gpu {

enum class ReadbackResolveMode : u8 {
  kDisabled,
  kFast,
  kSome,
  kFull,
};

namespace readback {

inline ReadbackResolveMode ParseResolveMode(std::string_view value) {
  if (value == "fast") {
    return ReadbackResolveMode::kFast;
  }
  if (value == "some") {
    return ReadbackResolveMode::kSome;
  }
  if (value == "full") {
    return ReadbackResolveMode::kFull;
  }
  return ReadbackResolveMode::kDisabled;
}

constexpr ReadbackResolveMode SelectResolveMode(ReadbackResolveMode shared_mode, bool shared_set,
                                                bool legacy_enabled) {
  if (shared_mode != ReadbackResolveMode::kDisabled || shared_set) {
    return shared_mode;
  }
  return legacy_enabled ? ReadbackResolveMode::kFast : ReadbackResolveMode::kDisabled;
}

constexpr bool IsSlotWriteComplete(u64 submission_written, u64 submission_completed) {
  return submission_written <= submission_completed;
}

constexpr u64 GetSlotRetireSubmission(u64 submission_written, u64 submission_completed) {
  return IsSlotWriteComplete(submission_written, submission_completed) ? 0 : submission_written;
}

struct SlotView {
  bool mapped = false;
  u32 size = 0;
  u32 written_size = 0;
  u64 submission_written = 0;
};

constexpr bool SlotHoldsWrite(const SlotView& slot, u32 length) {
  return slot.mapped && slot.submission_written != 0 && length <= slot.size &&
         length <= slot.written_size;
}

constexpr bool IsSlotReadable(const SlotView& slot, u32 length, u64 submission_completed) {
  return SlotHoldsWrite(slot, length) &&
         IsSlotWriteComplete(slot.submission_written, submission_completed);
}

enum class ResolveReadSource : u8 {
  kNone,
  kWrittenSlot,
  kPreviousSlot,
};

struct ResolveReadPlan {
  ResolveReadSource source = ResolveReadSource::kNone;
  u64 await_submission = 0;
};

constexpr ResolveReadPlan PlanResolveRead(ReadbackResolveMode mode, const SlotView& previous,
                                          u32 length, u64 submission_completed,
                                          u64 current_submission) {
  switch (mode) {
    case ReadbackResolveMode::kDisabled:
      return {};
    case ReadbackResolveMode::kFull:
      return {ResolveReadSource::kWrittenSlot, 0};
    case ReadbackResolveMode::kFast:
    case ReadbackResolveMode::kSome:
      break;
  }
  if (!SlotHoldsWrite(previous, length)) {
    return {ResolveReadSource::kWrittenSlot, 0};
  }
  if (mode == ReadbackResolveMode::kSome) {
    return {};
  }
  if (IsSlotWriteComplete(previous.submission_written, submission_completed)) {
    return {ResolveReadSource::kPreviousSlot, 0};
  }
  if (previous.submission_written < current_submission) {
    return {ResolveReadSource::kPreviousSlot, previous.submission_written};
  }
  return {ResolveReadSource::kWrittenSlot, 0};
}

constexpr bool SlotWriteNeedsOrdering(u64 submission_written) {
  return submission_written != 0;
}

struct EvictionCandidate {
  u64 key = 0;
  u64 last_used_frame = 0;
};

inline std::vector<u64> SelectEvictions(std::span<const EvictionCandidate> candidates,
                                        u64 frame_current, size_t max_count, u64 age_frames) {
  const u64 frame_floor = frame_current > age_frames ? frame_current - age_frames : 0;
  std::vector<u64> evicted;
  std::vector<EvictionCandidate> kept;
  kept.reserve(candidates.size());
  for (const EvictionCandidate& candidate : candidates) {
    if (candidate.last_used_frame < frame_floor) {
      evicted.push_back(candidate.key);
    } else {
      kept.push_back(candidate);
    }
  }
  if (kept.size() > max_count) {
    std::stable_sort(kept.begin(), kept.end(),
                     [](const EvictionCandidate& a, const EvictionCandidate& b) {
                       return a.last_used_frame < b.last_used_frame;
                     });
    const size_t excess = kept.size() - max_count;
    for (size_t i = 0; i < excess; ++i) {
      evicted.push_back(kept[i].key);
    }
  }
  return evicted;
}

}  // namespace readback

}  // namespace rex::gpu
