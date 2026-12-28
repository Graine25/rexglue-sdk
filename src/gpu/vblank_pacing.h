/**
 * @file        gpu/vblank_pacing.h
 * @brief       Catch up on the vertical blanks that are due without running behind forever
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <algorithm>

#include <rex/types.h>

namespace rex::gpu {

inline constexpr u32 kMaxVblankCatchUp = 4;

inline u64 GetVblankIntervalTicks(f64 vblank_rate_hz, f64 refresh_rate_hz, u64 tick_frequency) {
  const f64 rate_hz = vblank_rate_hz > 0.0 ? std::clamp(vblank_rate_hz, 1.0, 1000.0)
                                           : std::max(1.0, refresh_rate_hz);
  return std::max<u64>(1, static_cast<u64>(static_cast<f64>(tick_frequency) / rate_hz));
}

inline void ApplyVblankInterval(u64 now, u64& last_frame_time, u64& scheduled_interval,
                                u64 interval_ticks) {
  if (interval_ticks == scheduled_interval) {
    return;
  }
  if (scheduled_interval != 0 && now - last_frame_time > interval_ticks) {
    last_frame_time = now - interval_ticks;
  }
  scheduled_interval = interval_ticks;
}

template <typename Mark, typename Running>
u32 DeliverVblanks(u64 now, u64& last_frame_time, u64 interval_ticks, u32 max_catch_up, Mark&& mark,
                   Running&& running) {
  u32 delivered = 0;
  while (running() && now - last_frame_time >= interval_ticks) {
    if (delivered == max_catch_up) {
      last_frame_time = now;
      break;
    }
    mark();
    last_frame_time += interval_ticks;
    ++delivered;
  }
  return delivered;
}

}  // namespace rex::gpu
