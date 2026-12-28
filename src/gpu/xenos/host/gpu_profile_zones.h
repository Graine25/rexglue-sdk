/**
 * @file        gpu/xenos/host/gpu_profile_zones.h
 * @brief       GPU zones of a queue in the Tracy profiler.
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <rex/platform/perf.h>

#ifdef REXGLUE_ENABLE_PROFILING

#include <algorithm>
#include <chrono>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include <tracy/TracyC.h>

#include <rex/logging/log_category.h>
#include <rex/types.h>
#include "gpu/xenos/gpu_timestamp_ring.h"
#include "gpu/xenos/host/gpu_zone_ring.h"

namespace rex::gpu {

template <typename Timestamps>
class GPUProfileZones {
 public:
  static constexpr u32 kQueryCount = 32768;

  template <typename... Args>
  void Initialize(std::string_view name, Args&&... args) {
    if (!TracyIsStarted) {
      return;
    }
    if (!timestamps_.Initialize(kQueryCount, std::forward<Args>(args)...)) {
      timestamps_.Shutdown();
      REXGPU_WARN("No timestamp queries for {}, a capture leaves out its GPU zones", name);
      return;
    }
    ring_ = GPUZoneRing(kQueryCount);
    busy_time_.Configure(timestamps_.GetValidBits(), timestamps_.GetNsPerTick());
    context_ = tracy::GetGpuCtxCounter().fetch_add(1);
    const std::optional<u64> clock = timestamps_.ReadClock();
    calibrated_ = clock.has_value();
    created_ = std::chrono::steady_clock::now();
    ___tracy_emit_gpu_new_context_serial({
        .gpuTime = static_cast<i64>(clock.value_or(0)),
        .period = static_cast<f32>(timestamps_.GetNsPerTick()),
        .context = context_,
        .flags = static_cast<u8>(calibrated_ ? tracy::GpuContextCalibration : 0),
        .type = static_cast<u8>(Timestamps::kContextType),
    });
    ___tracy_emit_gpu_context_name_serial(
        {.context = context_, .name = name.data(), .len = static_cast<u16>(name.size())});
    usable_ = true;
  }

  void Shutdown() {
    timestamps_.Shutdown();
    *this = GPUProfileZones();
  }

  void Stop() {
    usable_ = false;
    recording_ = false;
  }

  bool IsConnected() const { return usable_ && REX_PROFILE_IS_CONNECTED(); }

  void BeginSubmission(Timestamps::CommandList list, u64 submission, u32 zone_count,
                       const tracy::SourceLocationData* location) {
    if (!IsConnected()) {
      return;
    }
    const u64 connection = tracy::GetProfiler().ConnectionId();
    Calibrate(connection);
    if (!ring_.Open(submission, connection, 2 * (zone_count + 1))) {
      if (!full_logged_) {
        full_logged_ = true;
        REXGPU_WARN("Every timestamp query is in use, the capture lacks GPU zones");
      }
      return;
    }
    list_ = list;
    recording_ = true;
    timestamps_.Reset(list, ring_.GetOpen().first, ring_.GetOpen().capacity);
    Begin(location);
  }

  void EndSubmission() {
    if (!recording_) {
      return;
    }
    End();
    timestamps_.Resolve(list_, ring_.GetOpen().first, ring_.GetOpen().used);
    ring_.Close();
    recording_ = false;
  }

  u32 Begin(const tracy::SourceLocationData* location) {
    if (!recording_) {
      return 0;
    }
    const u32 query = ring_.Take();
    timestamps_.Write(list_, query);
    if (HasConnection(ring_.GetOpen().connection)) {
      ___tracy_emit_gpu_zone_begin_serial({.srcloc = reinterpret_cast<u64>(location),
                                           .queryId = static_cast<u16>(query),
                                           .context = context_});
    }
    return 1;
  }

  void End() {
    if (!recording_) {
      return;
    }
    const u32 query = ring_.Take();
    timestamps_.Write(list_, query);
    if (HasConnection(ring_.GetOpen().connection)) {
      ___tracy_emit_gpu_zone_end_serial({.queryId = static_cast<u16>(query), .context = context_});
    }
  }

  void End(u32 zone) {
    if (zone != 0) {
      End();
    }
  }

  void CompleteSubmissions(u64 completed) {
    if (!usable_) {
      return;
    }
    if (completed == UINT64_MAX) {
      Stop();
      return;
    }
    while (const std::optional<GPUZoneRing::Range> range = ring_.PopCompleted(completed)) {
      ticks_.resize(range->used);
      if (timestamps_.Read(range->first, ticks_) && ticks_.front() != 0 &&
          ticks_.back() >= ticks_.front()) {
        last_ticks_ = ticks_.back();
        busy_time_.BeginSubmission(range->submission);
        busy_time_.Complete(range->submission, ticks_.front(), ticks_.back());
      } else {
        std::ranges::fill(ticks_, last_ticks_);
      }
      if (!HasConnection(range->connection)) {
        continue;
      }
      if (!calibrated_ && synced_connection_ != range->connection) {
        synced_connection_ = range->connection;
        ___tracy_emit_gpu_time_sync_serial(
            {.gpuTime = static_cast<i64>(ticks_.back()), .context = context_});
      }
      for (u32 i = 0; i < range->used; ++i) {
        ___tracy_emit_gpu_time_serial({.gpuTime = static_cast<i64>(ticks_[i]),
                                       .queryId = static_cast<u16>(range->first + i),
                                       .context = context_});
      }
    }
  }

  f64 TakeBusyMilliseconds() { return busy_time_.TakeTotals().busy_ns / 1.0e6; }

 private:
  static constexpr auto kCalibrationInterval = std::chrono::seconds(1);

  static bool HasConnection(u64 connection) {
    return REX_PROFILE_IS_CONNECTED() && tracy::GetProfiler().ConnectionId() == connection;
  }

  void Calibrate(u64 connection) {
    if (!calibrated_ || (calibrated_connection_ == connection &&
                         std::chrono::steady_clock::now() - calibration_ < kCalibrationInterval)) {
      return;
    }
    const std::optional<u64> clock = timestamps_.ReadClock();
    if (!clock) {
      return;
    }
    const auto now = std::chrono::steady_clock::now();
    const auto previous = calibrated_connection_ == connection ? calibration_ : created_;
    ___tracy_emit_gpu_calibration_serial({
        .gpuTime = static_cast<i64>(*clock),
        .cpuDelta = std::chrono::duration_cast<std::chrono::nanoseconds>(now - previous).count(),
        .context = context_,
    });
    calibration_ = now;
    calibrated_connection_ = connection;
  }

  Timestamps timestamps_;
  GPUZoneRing ring_;
  GPUTimestampRing busy_time_;
  Timestamps::CommandList list_ = {};
  std::vector<u64> ticks_;
  u64 last_ticks_ = 0;
  std::chrono::steady_clock::time_point created_;
  std::chrono::steady_clock::time_point calibration_;
  u64 calibrated_connection_ = 0;
  u64 synced_connection_ = 0;
  u8 context_ = 0;
  bool usable_ = false;
  bool recording_ = false;
  bool calibrated_ = false;
  bool full_logged_ = false;
};

}  // namespace rex::gpu

#endif