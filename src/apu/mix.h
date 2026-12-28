/**
 * @file        apu/mix.h
 * @brief       Channel folding, gain ramps and the stream guard of the mix
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <cstddef>
#include <span>

#include <rex/apu/audio_driver.h>
#include <rex/types.h>

namespace rex::apu {

struct SurroundWeights {
  f32 center = 1.0f;
  f32 surround = 1.0f;
  f32 lfe = 1.0f;
};

struct StereoWeights {
  f32 center = 0.70710678f;
  f32 surround = 0.70710678f;
  f32 lfe = 0.0f;
  f32 scale = 0.58578644f;
};

inline constexpr u32 kPeakPeriods = 2;

void MixSurround(f32* output, const f32* planar, size_t count, const SurroundWeights& weights,
                 f32 gain);

void MixStereo(f32* output, const f32* planar, size_t count, const StereoWeights& weights,
               f32 gain);

void RampGain(f32* planar, size_t count, f32 from, f32 to);

class StreamGuard {
 public:
  void Apply(std::span<f32, rex::apu::kAudioFrameSamples> frame, f64 peak_limit);

 private:
  f32 applied_ = 1.0f;
  u32 over_periods_ = 0;
  bool silenced_ = false;
};

}  // namespace rex::apu
