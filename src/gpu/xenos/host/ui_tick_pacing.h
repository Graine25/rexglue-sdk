/**
 * @file        gpu/xenos/host/ui_tick_pacing.h
 * @brief       Keeps the UI tick thread from spinning when a vertical blank wait does not wait
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <chrono>

#include <rex/types.h>

namespace rex::gpu {

class UITickPacer {
 public:
  using Duration = std::chrono::steady_clock::duration;

  static constexpr Duration kShortWait = std::chrono::milliseconds(1);
  static constexpr u32 kShortWaitsAllowed = 4;
  static constexpr Duration kPacedSleep = std::chrono::milliseconds(4);

  constexpr Duration OnWait(Duration waited) {
    if (waited >= kShortWait) {
      short_waits_ = 0;
      return Duration::zero();
    }
    if (short_waits_ < kShortWaitsAllowed) {
      ++short_waits_;
      return Duration::zero();
    }
    return kPacedSleep;
  }

 private:
  u32 short_waits_ = 0;
};

}  // namespace rex::gpu
