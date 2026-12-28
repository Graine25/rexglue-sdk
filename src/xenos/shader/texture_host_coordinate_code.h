/**
 * @file        xenos/shader/texture_host_coordinate_code.h
 * @brief       The shader code steps of the coordinate of a Xenos texture fetch that a host sampler
 * reads, written once for the shader back ends.
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <array>

#include <rex/types.h>

#include "xenos/shader/alu_precision_code.h"

namespace rex::gpu {

constexpr f32 kTextureCoordinateRoundingOffset = 1.5f / 1024.0f;

constexpr f32 kTextureCoordinateFractions = 64.0f;
constexpr f32 kTextureCoordinateInterpolationError = 1.0f / static_cast<f32>(1 << 21);
constexpr f32 kTextureCoordinateMax = static_cast<f32>(1 << 24);

}  // namespace rex::gpu

namespace rex::gpu::fetch {

template <typename Emitter>
class HostCoordinateCodeEmitter {
 public:
  using Value = Emitter::Value;
  using Float = Emitter::Float;

  explicit HostCoordinateCodeEmitter(Emitter& emitter) : e_(emitter) {}

  Float Cut(Float coordinate, Float size) {
    const Float texels = e_.FloatMultiply(coordinate, size);
    return CutTexels(texels, size);
  }

  Float CutTexels(Float texels, Float size) {
    const Float magnitude = e_.FloatAbs(texels);
    const Float highest = e_.FloatConstant(kTextureCoordinateMax);
    const Float limited_magnitude = e_.FloatMin(magnitude, highest);
    const Float limited = e_.CopySign(limited_magnitude, texels);
    const Float error_scale = e_.FloatConstant(kTextureCoordinateInterpolationError);
    const Float error = e_.FloatMultiply(size, error_scale);
    const Float zero = e_.FloatConstant(0.0f);
    const Value is_negative = e_.FloatLess(limited, zero);
    const Float negated = e_.FloatSubtract(zero, error);
    const Float signed_error = e_.FloatSelect(is_negative, negated, error);
    const Float raised = e_.FloatAdd(limited, signed_error);
    const Float fractions = e_.FloatConstant(kTextureCoordinateFractions);
    const Float scaled = e_.FloatMultiply(raised, fractions);
    return e_.FloatTruncate(scaled);
  }

  Float FetchCoordinate(Float cut, Float size) {
    const Float inverse = e_.FloatConstant(1.0f / kTextureCoordinateFractions);
    const Float texels = e_.FloatMultiply(cut, inverse);
    const Float offset = e_.FloatConstant(kTextureCoordinateRoundingOffset);
    const Float raised = e_.FloatAdd(texels, offset);
    return e_.FloatDivide(raised, size);
  }

  Float WeightsCoordinate(Float cut, Float size) {
    const Float magnitude = e_.FloatAbs(cut);
    const Float half = e_.FloatConstant(0.5f);
    const Float raised = e_.FloatAdd(magnitude, half);
    const Float fractions = e_.FloatConstant(kTextureCoordinateFractions);
    const Float length = e_.FloatMultiply(size, fractions);
    const Float quotient = e_.FloatDivide(raised, length);
    return e_.CopySign(quotient, cut);
  }

  Float UnnormalizedTexels(Float coordinate, Float size, Value counts_texels) {
    const Float one = e_.FloatConstant(1.0f);
    const Float scale = e_.FloatSelect(counts_texels, one, size);
    return e_.FloatMultiply(coordinate, scale);
  }

  Float HalfwayClamp(Float coordinate, Float size, Value clamp_mode) {
    const Value five = e_.Constant(5);
    const Value center_bits = e_.Int(alu::IntOp::kAnd, clamp_mode, five);
    const Value is_from_center = e_.Compare(alu::IntCompare::kEqual, center_bits, five);
    const Float half = e_.FloatConstant(0.5f);
    const Float first_center = e_.FloatDivide(half, size);
    const Float magnitude = e_.FloatAbs(coordinate);
    const Float from_center = e_.FloatMax(magnitude, first_center);
    const Float mirrored = e_.FloatSelect(is_from_center, from_center, coordinate);
    const Value six = e_.Constant(6);
    const Value halfway_bits = e_.Int(alu::IntOp::kAnd, clamp_mode, six);
    const Value four = e_.Constant(4);
    const Value is_halfway = e_.Compare(alu::IntCompare::kEqual, halfway_bits, four);
    const Float offset = e_.FloatConstant(kTextureCoordinateRoundingOffset);
    const Float margin = e_.FloatDivide(offset, size);
    const Float one = e_.FloatConstant(1.0f);
    const Float last = e_.FloatSubtract(one, margin);
    const Float below_last = e_.FloatMin(mirrored, last);
    const Float zero = e_.FloatConstant(0.0f);
    const Float inside = e_.FloatMax(below_last, zero);
    return e_.FloatSelect(is_halfway, inside, mirrored);
  }

  Value LockedSize(Value size, Value lowest, Value highest) {
    const Value shifted = e_.Int(alu::IntOp::kShiftRight, size, lowest);
    const Value one = e_.Constant(1);
    const Value level_size = e_.Int(alu::IntOp::kMax, shifted, one);
    const Value is_locked = e_.Compare(alu::IntCompare::kEqual, lowest, highest);
    return e_.Select(is_locked, level_size, size);
  }

  std::array<Float, 3> CubeDirection(Float s, Float t, Value face) {
    const Float two = e_.FloatConstant(2.0f);
    const Float minus_one = e_.FloatConstant(-1.0f);
    const Float one = e_.FloatConstant(1.0f);
    const Float s_doubled = e_.FloatMultiply(s, two);
    const Float across = e_.FloatAdd(s_doubled, minus_one);
    const Float t_doubled = e_.FloatMultiply(t, two);
    const Float down = e_.FloatAdd(t_doubled, minus_one);
    const Value bit = e_.Constant(1);
    const Value low_bit = e_.Int(alu::IntOp::kAnd, face, bit);
    const Value is_negative = e_.Compare(alu::IntCompare::kEqual, low_bit, bit);
    const Float sign = e_.FloatSelect(is_negative, minus_one, one);
    const Value axis = e_.Int(alu::IntOp::kShiftRight, face, bit);
    const Value zero = e_.Constant(0);
    const Value is_x = e_.Compare(alu::IntCompare::kEqual, axis, zero);
    const Value is_y = e_.Compare(alu::IntCompare::kEqual, axis, bit);
    const Float signed_across = e_.FloatMultiply(across, sign);
    const Float signed_down = e_.FloatMultiply(down, sign);
    const Float up = e_.FloatMultiply(down, minus_one);
    const Float against = e_.FloatMultiply(signed_across, minus_one);
    const Float x_or_z = e_.FloatSelect(is_y, across, signed_across);
    const Float x = e_.FloatSelect(is_x, sign, x_or_z);
    const Float y = e_.FloatSelect(is_y, sign, up);
    const Float z_or_y = e_.FloatSelect(is_y, signed_down, sign);
    const Float z = e_.FloatSelect(is_x, against, z_or_y);
    return {x, y, z};
  }

 private:
  Emitter& e_;
};

}  // namespace rex::gpu::fetch
