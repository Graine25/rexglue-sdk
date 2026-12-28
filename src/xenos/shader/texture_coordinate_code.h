/**
 * @file        xenos/shader/texture_coordinate_code.h
 * @brief       The shader code steps of the Xenos texel coordinate and filter weights of a texture
 * fetch, written once for the shader translators.
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <rex/types.h>

#include "xenos/shader/alu_precision_code.h"

namespace rex::gpu::fetch {

template <typename Emitter>
class TexelCoordinateCodeEmitter {
 public:
  using Value = Emitter::Value;

  struct TexelCoordinate {
    Value magnitude;
    Value is_negative;
  };

  struct NormalizedCoordinate {
    Value whole;
    Value fraction;
  };

  struct LinearTap {
    Value first;
    Value second;
    Value first_weight;
    Value second_weight;
  };

  explicit TexelCoordinateCodeEmitter(Emitter& emitter) : e_(emitter) {}

  TexelCoordinate Coordinate(Value bits, Value size, Value clamp_mode, bool is_unnormalized) {
    const Number number = ReadNumber(bits);
    const Value past = e_.Constant(kPastWhole);
    const Value any_whole = GetWhole(number, past);
    const Value limited_whole = e_.Int(alu::IntOp::kMin, any_whole, past);
    const Value repeated_whole = e_.Int(alu::IntOp::kAnd, any_whole, clamp_mode);
    const Value is_repeated = IsWith(alu::IntCompare::kLess, clamp_mode, 2);
    const Value whole = e_.Select(is_repeated, repeated_whole, limited_whole);

    const Value fraction = GetFraction(number);

    const Value product_high = e_.Int(alu::IntOp::kMultiplyHigh, fraction, size);
    const Value product_low = e_.MultiplyLow(fraction, size);
    const Value product_high_part = With(alu::IntOp::kShiftLeft, product_high, 14);
    const Value product_low_part = With(alu::IntOp::kShiftRight, product_low, 18);
    const Value fraction_part = e_.Int(alu::IntOp::kOr, product_high_part, product_low_part);
    const Value size_in_64ths = With(alu::IntOp::kShiftLeft, size, 6);
    const Value whole_part = e_.MultiplyLow(whole, size_in_64ths);
    const Value normalized = e_.Int(alu::IntOp::kAdd, whole_part, fraction_part);
    if (!is_unnormalized) {
      return {normalized, number.is_negative};
    }

    const Value texels = GetTexels(number);
    const Value counts_texels = CountsTexels(clamp_mode);
    const Value magnitude = e_.Select(counts_texels, texels, normalized);
    return {magnitude, number.is_negative};
  }

  NormalizedCoordinate Normalized(Value bits) {
    const Number number = ReadNumber(bits);
    const Value past = e_.Constant(kFarWhole);
    const Value whole = GetWhole(number, past);
    const Value any_fraction = GetFraction(number);
    const Value fraction = With(alu::IntOp::kShiftLeft, any_fraction, 8);
    const NormalizedCoordinate magnitude = {whole, fraction};
    return WithSign(magnitude, number.is_negative);
  }

  Value TexelCount(Value bits) {
    const Number number = ReadNumber(bits);
    const Value any_texels = GetTexels(number);
    const Value texels = With(alu::IntOp::kMin, any_texels, kFarTexels);
    const Value zero = e_.Constant(0);
    const Value negated = e_.Int(alu::IntOp::kSubtract, zero, texels);
    return e_.Select(number.is_negative, negated, texels);
  }

  Value CountsTexels(Value clamp_mode) {
    const Value is_above_repeat = IsWith(alu::IntCompare::kGreater, clamp_mode, 1);
    const Value mode_bit_0 = With(alu::IntOp::kAnd, clamp_mode, 1);
    const Value is_even = IsWith(alu::IntCompare::kEqual, mode_bit_0, 0);
    return e_.Logical(alu::BoolOp::kAnd, is_above_repeat, is_even);
  }

  Value TexelOffset(Value offset, Value size, Value clamp_mode) {
    const Value zero = e_.Constant(0);
    const Value is_negative = IsWith(alu::IntCompare::kGreater, offset, 0x7FFFFFFF);
    const Value negated = e_.Int(alu::IntOp::kSubtract, zero, offset);
    const Value magnitude = e_.Select(is_negative, negated, offset);
    const Value mode_bit_0 = With(alu::IntOp::kAnd, clamp_mode, 1);
    const Value repeated_size = e_.Int(alu::IntOp::kShiftLeft, size, mode_bit_0);
    Value rest = magnitude;
    for (u32 step = 0; step < 4; ++step) {
      const Value periods = With(alu::IntOp::kShiftLeft, repeated_size, 4 - step);
      const Value lowered = e_.Int(alu::IntOp::kSubtract, rest, periods);
      const Value is_below = e_.Compare(alu::IntCompare::kLess, rest, periods);
      rest = e_.Select(is_below, rest, lowered);
    }
    const Value is_repeated = IsWith(alu::IntCompare::kLess, clamp_mode, 2);
    const Value any_offset = e_.Select(is_repeated, rest, magnitude);
    const Value negated_offset = e_.Int(alu::IntOp::kSubtract, zero, any_offset);
    const Value signed_offset = e_.Select(is_negative, negated_offset, any_offset);
    return With(alu::IntOp::kShiftLeft, signed_offset, 5);
  }

  NormalizedCoordinate Negate(const NormalizedCoordinate& coordinate) {
    const Value zero = e_.Constant(0);
    const Value fraction = e_.Int(alu::IntOp::kSubtract, zero, coordinate.fraction);
    const Value inverted = With(alu::IntOp::kXor, coordinate.whole, UINT32_C(0xFFFFFFFF));
    const Value one = e_.Constant(1);
    const Value has_no_fraction = e_.Compare(alu::IntCompare::kEqual, coordinate.fraction, zero);
    const Value carry = e_.Select(has_no_fraction, one, zero);
    const Value whole = e_.Int(alu::IntOp::kAdd, inverted, carry);
    return {whole, fraction};
  }

  NormalizedCoordinate WithSign(const NormalizedCoordinate& coordinate, Value is_negative) {
    const NormalizedCoordinate negated = Negate(coordinate);
    const Value whole = e_.Select(is_negative, negated.whole, coordinate.whole);
    const Value fraction = e_.Select(is_negative, negated.fraction, coordinate.fraction);
    return {whole, fraction};
  }

  NormalizedCoordinate Add(const NormalizedCoordinate& coordinate,
                           const NormalizedCoordinate& distance, Value count) {
    const Value low_half = With(alu::IntOp::kAnd, distance.fraction, 0xFFFF);
    const Value high_half = With(alu::IntOp::kShiftRight, distance.fraction, 16);
    const Value low_product = e_.MultiplyLow(low_half, count);
    const Value high_product = e_.MultiplyLow(high_half, count);
    const Value low_carry = With(alu::IntOp::kShiftRight, low_product, 16);
    const Value middle = e_.Int(alu::IntOp::kAdd, high_product, low_carry);
    const Value whole_carry = With(alu::IntOp::kShiftRight, middle, 16);
    const Value whole_product = e_.MultiplyLow(distance.whole, count);
    const Value whole_term = e_.Int(alu::IntOp::kAdd, whole_product, whole_carry);
    const Value fraction_term = e_.MultiplyLow(distance.fraction, count);
    const Value fraction = e_.Int(alu::IntOp::kAdd, coordinate.fraction, fraction_term);
    const Value is_carried = e_.Compare(alu::IntCompare::kLess, fraction, fraction_term);
    const Value one = e_.Constant(1);
    const Value zero = e_.Constant(0);
    const Value carry = e_.Select(is_carried, one, zero);
    const Value any_whole = e_.Int(alu::IntOp::kAdd, coordinate.whole, whole_term);
    const Value whole = e_.Int(alu::IntOp::kAdd, any_whole, carry);
    return {whole, fraction};
  }

  TexelCoordinate AtLevel(const NormalizedCoordinate& coordinate, Value texels, Value size,
                          Value clamp_mode) {
    const Value is_below_zero = IsWith(alu::IntCompare::kGreater, coordinate.whole, 0x7FFFFFFF);
    const NormalizedCoordinate distance = WithSign(coordinate, is_below_zero);
    const Value limited_whole = With(alu::IntOp::kMin, distance.whole, kPastLevelWhole);
    const Value repeated_whole = e_.Int(alu::IntOp::kAnd, distance.whole, clamp_mode);
    const Value is_repeated = IsWith(alu::IntCompare::kLess, clamp_mode, 2);
    const Value whole = e_.Select(is_repeated, repeated_whole, limited_whole);

    const Value product_high = e_.Int(alu::IntOp::kMultiplyHigh, distance.fraction, size);
    const Value product_low = e_.MultiplyLow(distance.fraction, size);
    const Value product_high_part = With(alu::IntOp::kShiftLeft, product_high, 6);
    const Value product_low_part = With(alu::IntOp::kShiftRight, product_low, 26);
    const Value fraction_part = e_.Int(alu::IntOp::kOr, product_high_part, product_low_part);
    const Value size_in_64ths = With(alu::IntOp::kShiftLeft, size, 6);
    const Value whole_part = e_.MultiplyLow(whole, size_in_64ths);
    const Value product = e_.Int(alu::IntOp::kAdd, whole_part, fraction_part);

    const Value zero = e_.Constant(0);
    const Value negated_product = e_.Int(alu::IntOp::kSubtract, zero, product);
    const Value signed_product = e_.Select(is_below_zero, negated_product, product);
    const Value sum = e_.Int(alu::IntOp::kAdd, signed_product, texels);
    const Value is_negative = IsWith(alu::IntCompare::kGreater, sum, 0x7FFFFFFF);
    const Value negated_sum = e_.Int(alu::IntOp::kSubtract, zero, sum);
    const Value magnitude = e_.Select(is_negative, negated_sum, sum);
    return {magnitude, is_negative};
  }

  TexelCoordinate FaceCoordinate(Value bits, Value size, Value clamp_mode, bool is_unnormalized) {
    const Value is_repeated = IsWith(alu::IntCompare::kLess, clamp_mode, 2);
    const Value mode_3 = e_.Constant(3);
    const Value whole_mode = e_.Select(is_repeated, mode_3, clamp_mode);
    const TexelCoordinate coordinate = Coordinate(bits, size, whole_mode, is_unnormalized);
    const Value size_in_64ths = With(alu::IntOp::kShiftLeft, size, 6);
    const Value zero = e_.Constant(0);
    const Value face_start = e_.Int(alu::IntOp::kSubtract, zero, size_in_64ths);
    return AddOffset(coordinate, face_start);
  }

  NormalizedCoordinate FromFaceStart(const NormalizedCoordinate& coordinate) {
    const Value whole = With(alu::IntOp::kSubtract, coordinate.whole, 1);
    return {whole, coordinate.fraction};
  }

  NormalizedCoordinate LimitCenterToFace(const NormalizedCoordinate& coordinate) {
    const Value is_outside = IsWith(alu::IntCompare::kGreater, coordinate.whole, 0);
    const Value is_below = IsWith(alu::IntCompare::kGreater, coordinate.whole, 0x7FFFFFFF);
    const Value zero = e_.Constant(0);
    const Value one = e_.Constant(1);
    const Value end = e_.Select(is_below, zero, one);
    const Value whole = e_.Select(is_outside, end, coordinate.whole);
    const Value fraction = e_.Select(is_outside, zero, coordinate.fraction);
    return {whole, fraction};
  }

  Value LimitToFace(const TexelCoordinate& coordinate, Value size) {
    const Value size_in_64ths = With(alu::IntOp::kShiftLeft, size, 6);
    const Value limited = e_.Int(alu::IntOp::kMin, coordinate.magnitude, size_in_64ths);
    const Value zero = e_.Constant(0);
    return e_.Select(coordinate.is_negative, zero, limited);
  }

  Value Face(Value bits) {
    const Number number = ReadNumber(bits);
    const Value past = e_.Constant(kFaceCount);
    const Value whole = GetWhole(number, past);
    const Value is_face = e_.Compare(alu::IntCompare::kLess, whole, past);
    const Value zero = e_.Constant(0);
    return e_.Select(is_face, whole, zero);
  }

  TexelCoordinate AddOffset(const TexelCoordinate& coordinate, Value offset) {
    const Value zero = e_.Constant(0);
    const Value negated_offset = e_.Int(alu::IntOp::kSubtract, zero, offset);
    const Value along = e_.Select(coordinate.is_negative, negated_offset, offset);
    const Value against = e_.Int(alu::IntOp::kSubtract, zero, along);
    const Value is_against = IsWith(alu::IntCompare::kGreater, along, 0x7FFFFFFF);
    const Value is_shorter = e_.Compare(alu::IntCompare::kLess, coordinate.magnitude, against);
    const Value is_past_zero = e_.Logical(alu::BoolOp::kAnd, is_against, is_shorter);
    const Value sum = e_.Int(alu::IntOp::kAdd, coordinate.magnitude, along);
    const Value negated_sum = e_.Int(alu::IntOp::kSubtract, zero, sum);
    const Value magnitude = e_.Select(is_past_zero, negated_sum, sum);
    const Value one = e_.Constant(1);
    const Value sign = e_.Select(coordinate.is_negative, one, zero);
    const Value sign_change = e_.Select(is_past_zero, one, zero);
    const Value new_sign = e_.Int(alu::IntOp::kXor, sign, sign_change);
    const Value is_negative = e_.Compare(alu::IntCompare::kNotEqual, new_sign, zero);
    return {magnitude, is_negative};
  }

  Value PointTap(const TexelCoordinate& coordinate) {
    const Value positive_tap = With(alu::IntOp::kShiftRight, coordinate.magnitude, 6);
    const Value raised = With(alu::IntOp::kAdd, coordinate.magnitude, 63);
    const Value whole_above = With(alu::IntOp::kShiftRight, raised, 6);
    const Value zero = e_.Constant(0);
    const Value negative_tap = e_.Int(alu::IntOp::kSubtract, zero, whole_above);
    return e_.Select(coordinate.is_negative, negative_tap, positive_tap);
  }

  LinearTap LinearTaps(const TexelCoordinate& coordinate, Value size, Value clamp_mode) {
    const TexelCoordinate limited = LimitHalfway(coordinate, size, clamp_mode);
    const Value magnitude = limited.magnitude;
    const Value is_negative = limited.is_negative;
    const Value zero = e_.Constant(0);

    const Value raised = With(alu::IntOp::kAdd, magnitude, 32);
    const Value whole = With(alu::IntOp::kShiftRight, raised, 6);
    const Value positive_first = With(alu::IntOp::kSubtract, whole, 1);
    const Value positive_weight = With(alu::IntOp::kAnd, raised, 63);
    const Value raised_to_whole = With(alu::IntOp::kAdd, raised, 63);
    const Value whole_above = With(alu::IntOp::kShiftRight, raised_to_whole, 6);
    const Value negative_first = e_.Int(alu::IntOp::kSubtract, zero, whole_above);
    const Value negated = e_.Int(alu::IntOp::kSubtract, zero, raised);
    const Value negative_weight = With(alu::IntOp::kAnd, negated, 63);
    const Value first = e_.Select(is_negative, negative_first, positive_first);
    const Value second = With(alu::IntOp::kAdd, first, 1);
    const Value second_weight = e_.Select(is_negative, negative_weight, positive_weight);
    const Value full_weight = e_.Constant(64);
    const Value first_weight = e_.Int(alu::IntOp::kSubtract, full_weight, second_weight);
    return {first, second, first_weight, second_weight};
  }

  LinearTap StackLayerTaps(const TexelCoordinate& coordinate, Value size, Value clamp_mode) {
    const TexelCoordinate limited = LimitHalfway(coordinate, size, clamp_mode);
    const Value zero = e_.Constant(0);
    const Value magnitude = With(alu::IntOp::kMin, limited.magnitude, kFarTexels);
    const Value negated = e_.Int(alu::IntOp::kSubtract, zero, magnitude);
    const Value any_position = e_.Select(limited.is_negative, negated, magnitude);

    const Value size_in_64ths = With(alu::IntOp::kShiftLeft, size, 6);
    const Value period = With(alu::IntOp::kShiftLeft, size, 7);
    const Value raised = RaiseNegative(any_position, period);
    const Value raised_twice = RaiseNegative(raised, period);
    const Value lowered = e_.Int(alu::IntOp::kSubtract, raised_twice, period);
    const Value is_in_period = e_.Compare(alu::IntCompare::kLess, raised_twice, period);
    const Value in_period = e_.Select(is_in_period, raised_twice, lowered);
    const Value reflected = e_.Int(alu::IntOp::kSubtract, period, in_period);
    const Value is_reflected = e_.Compare(alu::IntCompare::kGreater, in_period, size_in_64ths);
    const Value mirrored = e_.Select(is_reflected, reflected, in_period);
    const Value is_mode_1 = IsWith(alu::IntCompare::kEqual, clamp_mode, 1);
    const Value position = e_.Select(is_mode_1, mirrored, any_position);

    const Value from_center = With(alu::IntOp::kSubtract, position, 32);
    const Value is_below_center = IsWith(alu::IntCompare::kGreater, from_center, 0x7FFFFFFF);
    const Value is_above_mode_0 = IsWith(alu::IntCompare::kGreater, clamp_mode, 0);
    const Value is_cut_up = e_.Logical(alu::BoolOp::kAnd, is_below_center, is_above_mode_0);
    const Value next = With(alu::IntOp::kAdd, from_center, 1);
    const Value any_cut = e_.Select(is_cut_up, next, from_center);
    const Value cut = With(alu::IntOp::kAnd, any_cut, UINT32_C(0xFFFFFFFE));
    const Value first = With(alu::IntOp::kSignedShiftRight, cut, 6);
    const Value second = With(alu::IntOp::kAdd, first, 1);
    const Value second_weight = With(alu::IntOp::kAnd, cut, 63);
    const Value full_weight = e_.Constant(64);
    const Value first_weight = e_.Int(alu::IntOp::kSubtract, full_weight, second_weight);
    return {first, second, first_weight, second_weight};
  }

  Value LinearWeight(const TexelCoordinate& coordinate, Value size, Value clamp_mode) {
    const Value size_in_64ths = With(alu::IntOp::kShiftLeft, size, 6);
    const Value limited = e_.Int(alu::IntOp::kMin, coordinate.magnitude, size_in_64ths);
    const Value is_mode_4 = IsWith(alu::IntCompare::kEqual, clamp_mode, 4);
    const Value is_below_axis = e_.Logical(alu::BoolOp::kAnd, is_mode_4, coordinate.is_negative);
    const Value zero = e_.Constant(0);
    const Value halfway = e_.Select(is_below_axis, zero, limited);
    const Value mode_bits = With(alu::IntOp::kAnd, clamp_mode, 6);
    const Value is_halfway = IsWith(alu::IntCompare::kEqual, mode_bits, 4);
    const Value magnitude = e_.Select(is_halfway, halfway, coordinate.magnitude);

    const Value raised = With(alu::IntOp::kAdd, magnitude, 32);
    const Value negated = e_.Int(alu::IntOp::kSubtract, zero, raised);
    const Value signed_raised = e_.Select(coordinate.is_negative, negated, raised);
    return With(alu::IntOp::kAnd, signed_raised, 63);
  }

 private:
  static constexpr u32 kLeadingBit = 0x800000;
  static constexpr u32 kWholeExponent = 127 + 23;
  static constexpr u32 kFractionExponent = kWholeExponent - 24;
  static constexpr u32 kTexelExponent = kWholeExponent - 6;
  static constexpr u32 kLastTexelExponent = kWholeExponent + 1;
  static constexpr u32 kPastWhole = 2;
  static constexpr u32 kPastTexels = UINT32_C(0x80000000);
  static constexpr u32 kPastLevelWhole = 16;
  static constexpr u32 kFarWhole = 0x2000000;
  static constexpr u32 kFarTexels = 0x20000000;

  static constexpr u32 kFaceCount = 6;

  struct Number {
    Value exponent;
    Value mantissa;
    Value is_negative;
  };

  Value With(alu::IntOp op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Int(op, a, constant);
  }

  Value IsWith(alu::IntCompare op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Compare(op, a, constant);
  }

  Number ReadNumber(Value bits) {
    const Value exponent_at_0 = With(alu::IntOp::kShiftRight, bits, 23);
    const Value exponent = With(alu::IntOp::kAnd, exponent_at_0, 0xFF);
    const Value stored_mantissa = With(alu::IntOp::kAnd, bits, 0x7FFFFF);
    const Value zero = e_.Constant(0);
    const Value has_leading_bit = e_.Compare(alu::IntCompare::kNotEqual, exponent, zero);
    const Value leading_bit_value = e_.Constant(kLeadingBit);
    const Value leading_bit = e_.Select(has_leading_bit, leading_bit_value, zero);
    const Value mantissa = e_.Int(alu::IntOp::kOr, stored_mantissa, leading_bit);
    const Value is_negative = IsWith(alu::IntCompare::kGreater, bits, 0x7FFFFFFF);
    return {exponent, mantissa, is_negative};
  }

  Value RaiseNegative(Value position, Value period) {
    const Value is_below_zero = IsWith(alu::IntCompare::kGreater, position, 0x7FFFFFFF);
    const Value raised = e_.Int(alu::IntOp::kAdd, position, period);
    return e_.Select(is_below_zero, raised, position);
  }

  TexelCoordinate LimitHalfway(const TexelCoordinate& coordinate, Value size, Value clamp_mode) {
    const Value size_in_64ths = With(alu::IntOp::kShiftLeft, size, 6);
    const Value limited = e_.Int(alu::IntOp::kMin, coordinate.magnitude, size_in_64ths);
    const Value is_mode_4 = IsWith(alu::IntCompare::kEqual, clamp_mode, 4);
    const Value is_below_axis = e_.Logical(alu::BoolOp::kAnd, is_mode_4, coordinate.is_negative);
    const Value zero = e_.Constant(0);
    const Value halfway = e_.Select(is_below_axis, zero, limited);
    const Value mode_bits = With(alu::IntOp::kAnd, clamp_mode, 6);
    const Value is_halfway = IsWith(alu::IntCompare::kEqual, mode_bits, 4);
    const Value magnitude = e_.Select(is_halfway, halfway, coordinate.magnitude);
    const Value is_not_halfway = IsWith(alu::IntCompare::kNotEqual, mode_bits, 4);
    const Value is_negative = e_.Logical(alu::BoolOp::kAnd, coordinate.is_negative, is_not_halfway);
    return {magnitude, is_negative};
  }

  Value GetWhole(const Number& number, Value past) {
    const Value whole_exponent = e_.Constant(kWholeExponent);
    const Value distance = e_.Int(alu::IntOp::kSubtract, whole_exponent, number.exponent);
    const Value count = With(alu::IntOp::kMin, distance, 31);
    const Value whole = e_.Int(alu::IntOp::kShiftRight, number.mantissa, count);
    const Value is_past = IsWith(alu::IntCompare::kGreater, number.exponent, kWholeExponent);
    return e_.Select(is_past, past, whole);
  }

  Value GetFraction(const Number& number) {
    const Value fraction_exponent = e_.Constant(kFractionExponent);
    const Value left_distance = e_.Int(alu::IntOp::kSubtract, number.exponent, fraction_exponent);
    const Value left_count = With(alu::IntOp::kMin, left_distance, 31);
    const Value left_shifted = e_.Int(alu::IntOp::kShiftLeft, number.mantissa, left_count);
    const Value left_fraction = With(alu::IntOp::kAnd, left_shifted, 0xFFFFFF);
    const Value right_distance = e_.Int(alu::IntOp::kSubtract, fraction_exponent, number.exponent);
    const Value right_count = With(alu::IntOp::kMin, right_distance, 31);
    const Value right_fraction = e_.Int(alu::IntOp::kShiftRight, number.mantissa, right_count);
    const Value is_left = IsWith(alu::IntCompare::kGreater, number.exponent, kFractionExponent - 1);
    return e_.Select(is_left, left_fraction, right_fraction);
  }

  Value GetTexels(const Number& number) {
    const Value texel_exponent = e_.Constant(kTexelExponent);
    const Value up_distance = e_.Int(alu::IntOp::kSubtract, number.exponent, texel_exponent);
    const Value up_count = With(alu::IntOp::kMin, up_distance, 31);
    const Value shifted_up = e_.Int(alu::IntOp::kShiftLeft, number.mantissa, up_count);
    const Value down_distance = e_.Int(alu::IntOp::kSubtract, texel_exponent, number.exponent);
    const Value down_count = With(alu::IntOp::kMin, down_distance, 31);
    const Value shifted_down = e_.Int(alu::IntOp::kShiftRight, number.mantissa, down_count);
    const Value is_up = IsWith(alu::IntCompare::kGreater, number.exponent, kTexelExponent - 1);
    const Value in_range = e_.Select(is_up, shifted_up, shifted_down);
    const Value is_past_texels =
        IsWith(alu::IntCompare::kGreater, number.exponent, kLastTexelExponent);
    const Value past_texels = e_.Constant(kPastTexels);
    return e_.Select(is_past_texels, past_texels, in_range);
  }

  Emitter& e_;
};

}  // namespace rex::gpu::fetch
