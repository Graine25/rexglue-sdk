/**
 * @file        shadergen/texture_anisotropy_code.h
 * @brief       The shader code steps of the taps of an anisotropic Xenos texture fetch.
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <array>
#include <cstddef>

#include <rex/types.h>

#include "xenos/shader/alu_precision_code.h"
#include "xenos/shader/texture_coordinate_code.h"

namespace rex::gpu::fetch {

template <typename Emitter>
class AnisotropicTapCodeEmitter {
 public:
  using Value = Emitter::Value;
  using NormalizedCoordinate = TexelCoordinateCodeEmitter<Emitter>::NormalizedCoordinate;

  struct TapLine {
    NormalizedCoordinate first;
    NormalizedCoordinate half_step;
  };

  explicit AnisotropicTapCodeEmitter(Emitter& emitter) : e_(emitter) {}

  Value Count(Value ratio, Value aniso_filter, Value walk) {
    Value any_count = e_.Constant(2);
    for (size_t i = 0; i < kCountRatios.size(); ++i) {
      const Value is_above = IsWith(alu::IntCompare::kGreater, ratio, kCountRatios[i]);
      const Value count = e_.Constant(2 * static_cast<u32>(i) + 4);
      any_count = e_.Select(is_above, count, any_count);
    }
    const Value one = e_.Constant(1);
    const Value doubled_highest = e_.Int(alu::IntOp::kShiftLeft, one, aniso_filter);
    const Value highest = With(alu::IntOp::kShiftRight, doubled_highest, 1);
    const Value count = e_.Int(alu::IntOp::kMin, any_count, highest);
    const Value has_ratio = e_.Compare(alu::IntCompare::kSignedGreaterEqual, ratio, one);
    const Value has_filter = IsWith(alu::IntCompare::kGreater, aniso_filter, 1);
    const Value has_walk = IsWith(alu::IntCompare::kNotEqual, walk, 0);
    const Value is_wanted = e_.Logical(alu::BoolOp::kAnd, has_ratio, has_filter);
    const Value is_on = e_.Logical(alu::BoolOp::kAnd, is_wanted, has_walk);
    return e_.Select(is_on, count, one);
  }

  Value WeightBits(Value count) {
    const Value last = With(alu::IntOp::kSubtract, count, 1);
    const Value doubled = With(alu::IntOp::kShiftLeft, last, 1);
    const Value nonzero = With(alu::IntOp::kOr, doubled, 1);
    return e_.HighestBit(nonzero);
  }

  Value Weight(Value tap, Value count, Value weight_bits) {
    const Value one = e_.Constant(1);
    const Value sum = e_.Int(alu::IntOp::kShiftLeft, one, weight_bits);
    const Value doubled_count = e_.Int(alu::IntOp::kSubtract, sum, count);
    const Value half_count = With(alu::IntOp::kShiftRight, count, 1);
    const Value half_doubled = With(alu::IntOp::kShiftRight, doubled_count, 1);
    const Value first_doubled = e_.Int(alu::IntOp::kSubtract, half_count, half_doubled);
    const Value position = e_.Int(alu::IntOp::kSubtract, tap, first_doubled);
    const Value is_doubled = e_.Compare(alu::IntCompare::kLess, position, doubled_count);
    const Value two = e_.Constant(2);
    return e_.Select(is_doubled, two, one);
  }

  TapLine Line(const NormalizedCoordinate& coordinate, Value gradient, Value ratio, Value count) {
    TexelCoordinateCodeEmitter<Emitter> coordinates(e_);
    const NormalizedCoordinate half_step = HalfStep(gradient, ratio, count);
    const NormalizedCoordinate negated = coordinates.Negate(half_step);
    const Value last = With(alu::IntOp::kSubtract, count, 1);
    const NormalizedCoordinate first = coordinates.Add(coordinate, negated, last);
    return {first, half_step};
  }

  NormalizedCoordinate Tap(const TapLine& line, Value tap, Value count) {
    const Value half_steps = With(alu::IntOp::kShiftLeft, tap, 1);
    const NormalizedCoordinate place =
        TexelCoordinateCodeEmitter<Emitter>(e_).Add(line.first, line.half_step, half_steps);
    const Value last = With(alu::IntOp::kSubtract, count, 1);
    const Value lowest_fraction = e_.Constant(0xFF);
    const Value zero = e_.Constant(0);
    const Value is_reversed = IsWith(alu::IntCompare::kGreater, line.half_step.whole, 0x7FFFFFFF);
    const Value is_first_half = e_.Compare(alu::IntCompare::kLess, half_steps, last);
    const Value is_second_half = e_.Compare(alu::IntCompare::kGreater, half_steps, last);
    const Value is_below = e_.Select(is_reversed, is_second_half, is_first_half);
    const Value rounding = e_.Select(is_below, lowest_fraction, zero);
    const Value raised_fraction = e_.Int(alu::IntOp::kAdd, place.fraction, rounding);
    const Value is_carried = e_.Compare(alu::IntCompare::kLess, raised_fraction, rounding);
    const Value one = e_.Constant(1);
    const Value carry = e_.Select(is_carried, one, zero);
    const Value whole = e_.Int(alu::IntOp::kAdd, place.whole, carry);
    const Value fraction = With(alu::IntOp::kAnd, raised_fraction, 0xFFFFFF00);
    return {whole, fraction};
  }

 private:
  static constexpr std::array<u32, 7> kCountRatios = {64, 128, 165, 192, 212, 229, 243};
  static constexpr u32 kLargestGradient = 0x47FFE000;

  Value With(alu::IntOp op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Int(op, a, constant);
  }

  Value IsWith(alu::IntCompare op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Compare(op, a, constant);
  }

  NormalizedCoordinate HalfStep(Value gradient, Value ratio, Value count) {
    const Value any_magnitude = With(alu::IntOp::kAnd, gradient, 0x7FFFFFFF);
    const Value magnitude = With(alu::IntOp::kMin, any_magnitude, kLargestGradient);
    const Value exponent = With(alu::IntOp::kShiftRight, magnitude, 23);
    const Value mantissa_at_0 = With(alu::IntOp::kShiftRight, magnitude, 13);
    const Value stored_mantissa = With(alu::IntOp::kAnd, mantissa_at_0, 0x3FF);
    const Value mantissa = With(alu::IntOp::kOr, stored_mantissa, 0x400);

    const Value last = With(alu::IntOp::kSubtract, count, 1);
    const Value index = With(alu::IntOp::kShiftRight, last, 1);
    const Value octaves = e_.Constant(0x55554432);
    const Value octave_offset = With(alu::IntOp::kShiftLeft, index, 2);
    const Value octave_at_0 = e_.Int(alu::IntOp::kShiftRight, octaves, octave_offset);
    const Value octave = With(alu::IntOp::kAnd, octave_at_0, 15);
    const Value is_6 = IsWith(alu::IntCompare::kEqual, count, 6);
    const Value is_10 = IsWith(alu::IntCompare::kEqual, count, 10);
    const Value is_12 = IsWith(alu::IntCompare::kEqual, count, 12);
    const Value is_14 = IsWith(alu::IntCompare::kEqual, count, 14);
    const Value is_third = e_.Logical(alu::BoolOp::kOr, is_6, is_12);
    const Value whole = e_.Constant(1024);
    const Value third = e_.Constant(1365);
    const Value fifth = e_.Constant(1638);
    const Value seventh = e_.Constant(1170);
    const Value third_or_whole = e_.Select(is_third, third, whole);
    const Value fifth_or_other = e_.Select(is_10, fifth, third_or_whole);
    const Value reciprocal = e_.Select(is_14, seventh, fifth_or_other);

    const Value product = e_.MultiplyLow(mantissa, reciprocal);
    const Value carry = With(alu::IntOp::kShiftRight, product, 21);
    const Value cut_count = With(alu::IntOp::kAdd, carry, 10);
    const Value any_number = e_.Int(alu::IntOp::kShiftRight, product, cut_count);
    const Value lowered_exponent = e_.Int(alu::IntOp::kSubtract, exponent, octave);
    const Value product_exponent = e_.Int(alu::IntOp::kAdd, lowered_exponent, carry);

    const Value positive_ratio = With(alu::IntOp::kSignedMax, ratio, 1);
    const Value limited_ratio = With(alu::IntOp::kMin, positive_ratio, 32);
    const Value ratio_bit = e_.HighestBit(limited_ratio);
    const Value five = e_.Constant(5);
    const Value any_fade = e_.Int(alu::IntOp::kSubtract, five, ratio_bit);
    const Value is_low = IsWith(alu::IntCompare::kLess, limited_ratio, 4);
    const Value fade = e_.Select(is_low, five, any_fade);
    const Value step_exponent = e_.Int(alu::IntOp::kSubtract, product_exponent, fade);
    const Value lowest_exponent = e_.Constant(127 - 15);
    const Value is_nonzero =
        e_.Compare(alu::IntCompare::kSignedGreaterEqual, step_exponent, lowest_exponent);
    const Value zero = e_.Constant(0);
    const Value number = e_.Select(is_nonzero, any_number, zero);

    const Value shift = With(alu::IntOp::kSubtract, step_exponent, 127 + 10 - 32);
    const Value is_above_fraction = IsWith(alu::IntCompare::kGreater, shift, 31);
    const Value fraction_count = With(alu::IntOp::kAnd, shift, 31);
    const Value shifted = e_.Int(alu::IntOp::kShiftLeft, number, fraction_count);
    const Value fraction = e_.Select(is_above_fraction, zero, shifted);
    const Value word_bits = e_.Constant(32);
    const Value whole_distance = e_.Int(alu::IntOp::kSubtract, word_bits, shift);
    const Value whole_count = With(alu::IntOp::kMin, whole_distance, 31);
    const Value small_whole = e_.Int(alu::IntOp::kShiftRight, number, whole_count);
    const Value whole_part = e_.Select(is_above_fraction, shifted, small_whole);
    const Value is_negative = IsWith(alu::IntCompare::kGreater, gradient, 0x7FFFFFFF);
    const NormalizedCoordinate step = {whole_part, fraction};
    return TexelCoordinateCodeEmitter<Emitter>(e_).WithSign(step, is_negative);
  }

  Emitter& e_;
};

}  // namespace rex::gpu::fetch
