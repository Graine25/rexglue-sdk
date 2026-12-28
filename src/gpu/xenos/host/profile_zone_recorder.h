/**
 * @file        gpu/xenos/host/profile_zone_recorder.h
 * @brief       Profiler zones of the commands in a deferred command stream.
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <algorithm>
#include <vector>

#include <rex/types.h>
#include "gpu/xenos/host/deferred_stream.h"

namespace tracy {
struct SourceLocationData;
}  // namespace tracy

namespace rex::gpu {

template <typename CommandType, CommandType BeginCommand, CommandType EndCommand>
class ProfileZoneRecorder {
 public:
  explicit ProfileZoneRecorder(DeferredStream<CommandType>& stream) : stream_(stream) {}

  void BeginSubmission(bool connected) {
    connected_ = connected;
    zone_count_ = 0;
    run_ = 0;
    open_.clear();
  }

  void EndSubmission() {
    while (!open_.empty()) {
      EndInnermost();
    }
  }

  u32 GetZoneCount() const { return zone_count_; }

  u32 Begin(const tracy::SourceLocationData* location) {
    if (!connected_) [[likely]] {
      return 0;
    }
    *static_cast<const tracy::SourceLocationData**>(
        stream_.Write(BeginCommand, sizeof(const tracy::SourceLocationData*))) = location;
    ++zone_count_;
    open_.push_back(++last_zone_);
    return last_zone_;
  }

  void End(u32 zone) {
    if (zone == 0) [[likely]] {
      return;
    }
    if (std::ranges::find(open_, zone) == open_.end()) {
      return;
    }
    while (!open_.empty() && open_.back() >= zone) {
      EndInnermost();
    }
  }

  void BeginRun(const tracy::SourceLocationData* location) {
    if (!connected_ || run_ != 0) [[likely]] {
      return;
    }
    run_ = Begin(location);
  }

  void EndRun() { End(run_); }

 private:
  void EndInnermost() {
    stream_.Write(EndCommand, 0);
    if (open_.back() == run_) {
      run_ = 0;
    }
    open_.pop_back();
  }

  DeferredStream<CommandType>& stream_;
  bool connected_ = false;
  u32 zone_count_ = 0;
  u32 last_zone_ = 0;
  u32 run_ = 0;
  std::vector<u32> open_;
};

}  // namespace rex::gpu