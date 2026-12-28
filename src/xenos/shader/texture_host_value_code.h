/**
 * @file        xenos/shader/texture_host_value_code.h
 * @brief       The float steps of the sign modes of a Xenos texture fetch on a value that a host
 * sampler filtered, written once for the shader back ends and the CPU.
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <algorithm>
#include <cmath>

#include <rex/types.h>

namespace rex::gpu::fetch {

template <typename Emitter>
class HostValueCodeEmitter {
 public:
  using Float = Emitter::Float;

  explicit HostValueCodeEmitter(Emitter& emitter) : e_(emitter) {}

  Float BiasedUnit(Float value) {
    const Float two = e_.FloatConstant(2.0f);
    const Float doubled = e_.FloatMultiply(value, two);
    const Float minus_one = e_.FloatConstant(-1.0f);
    return e_.FloatAdd(doubled, minus_one);
  }

  Float BiasedStored(Float value, Float half) {
    const Float two = e_.FloatConstant(2.0f);
    const Float doubled = e_.FloatMultiply(half, two);
    const Float one = e_.FloatConstant(1.0f);
    const Float highest = e_.FloatSubtract(doubled, one);
    return e_.FloatMultiply(value, highest);
  }

  Float BiasedOffsetBinary(Float stored, Float half) {
    const Float offset_binary = e_.FloatSubtract(stored, half);
    const Float one = e_.FloatConstant(1.0f);
    const Float highest = e_.FloatSubtract(half, one);
    return e_.FloatDivide(offset_binary, highest);
  }

  Float BiasedLimit(Float value) {
    const Float minus_one = e_.FloatConstant(-1.0f);
    return e_.FloatMax(value, minus_one);
  }

  Float BiasedRound(Float value) {
    const Float scale = e_.FloatConstant(16384.0f);
    const Float scaled = e_.FloatMultiply(value, scale);
    const Float half = e_.FloatConstant(0.5f);
    const Float raised = e_.FloatAdd(scaled, half);
    const Float whole = e_.FloatFloor(raised);
    const Float inverse = e_.FloatConstant(1.0f / 16384.0f);
    return e_.FloatMultiply(whole, inverse);
  }

  Float GammaLinear(Float value) {
    const Float highest = e_.FloatConstant(255.0f);
    const Float stored = e_.FloatMultiply(value, highest);
    const Float margin = e_.FloatConstant(1.0f / 256.0f);
    const Float piece = e_.FloatAdd(stored, margin);
    const auto from_64 = e_.FloatGreaterEqual(piece, e_.FloatConstant(64.0f));
    const auto from_96 = e_.FloatGreaterEqual(piece, e_.FloatConstant(96.0f));
    const auto from_192 = e_.FloatGreaterEqual(piece, e_.FloatConstant(192.0f));
    const Float low_scale = Select(from_64, 0.5f, 0.25f);
    const Float high_scale = Select(from_192, 2.0f, 1.0f);
    const Float scale = e_.FloatSelect(from_96, high_scale, low_scale);
    const Float low_offset = Select(from_64, -16.0f, 0.0f);
    const Float high_offset = Select(from_192, -255.0f, -64.0f);
    const Float offset = e_.FloatSelect(from_96, high_offset, low_offset);
    const Float scaled = e_.FloatMultiply(stored, scale);
    return e_.FloatAdd(scaled, offset);
  }

  Float GammaRound(Float linear) {
    const Float margin = e_.FloatConstant(0.5f + 1.0f / 256.0f);
    const Float raised = e_.FloatAdd(linear, margin);
    return e_.FloatFloor(raised);
  }

  Float GammaUnit(Float linear) {
    const Float highest = e_.FloatConstant(255.0f);
    return e_.FloatDivide(linear, highest);
  }

 private:
  template <typename Bool>
  Float Select(Bool condition, f32 if_true, f32 if_false) {
    const Float when_true = e_.FloatConstant(if_true);
    const Float when_false = e_.FloatConstant(if_false);
    return e_.FloatSelect(condition, when_true, when_false);
  }

  Emitter& e_;
};

class CPUValueCodeEmitter {
 public:
  using Float = f32;
  using Bool = bool;

  Float FloatConstant(f32 value) const { return value; }
  Float FloatAdd(Float a, Float b) const { return a + b; }
  Float FloatSubtract(Float a, Float b) const { return a - b; }
  Float FloatMultiply(Float a, Float b) const { return a * b; }
  Float FloatDivide(Float a, Float b) const { return a / b; }
  Float FloatMax(Float a, Float b) const { return std::max(a, b); }
  Float FloatFloor(Float a) const { return std::floor(a); }
  Bool FloatGreaterEqual(Float a, Float b) const { return a >= b; }
  Float FloatSelect(Bool condition, Float if_true, Float if_false) const {
    return condition ? if_true : if_false;
  }
};

}  // namespace rex::gpu::fetch
