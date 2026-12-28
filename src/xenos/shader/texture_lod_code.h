/**
 * @file        xenos/shader/texture_lod_code.h
 * @brief       The shader code steps of the Xenos level of detail, the mip levels that a texture
 * fetch reads and the gradients of a pixel quad, written once for the shader translators.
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
#include <span>

#include <rex/types.h>

#include "xenos/shader/alu_precision_code.h"

namespace rex::gpu::fetch {

namespace detail {

constexpr std::array<std::array<u32, 2>, 3> MakeLogOffsetBits() {
  std::array<std::array<u32, 2>, 3> bits = {};
  for (u32 j = 0; j < 64; ++j) {
    f64 power = 1.0 + j / 64.0;
    u32 log = 0;
    for (u32 digit = 0; digit < 6; ++digit) {
      power *= power;
      log <<= 1;
      if (power >= 2.0) {
        power /= 2.0;
        log |= 1;
      }
    }
    for (u32 bit = 0; bit < 3; ++bit) {
      bits[bit][j / 32] |= (((log - j) >> bit) & 1) << (j % 32);
    }
  }
  return bits;
}

inline constexpr std::array<std::array<u32, 2>, 3> kLogOffsetBits = MakeLogOffsetBits();

}  // namespace detail

template <typename Emitter>
class TextureLODCodeEmitter {
 public:
  using Value = Emitter::Value;

  struct GradientLevel {
    Value level;
    Value is_horizontal;
  };

  struct MipLevel {
    Value first;
    Value second_weight;
  };

  explicit TextureLODCodeEmitter(Emitter& emitter) : e_(emitter) {}

  Value GradientLog(Value bits) {
    const Value magnitude = LimitGradient(bits);
    const Value exponent = With(alu::IntOp::kShiftRight, magnitude, 23);
    const Value step_at_0 = With(alu::IntOp::kShiftRight, magnitude, 17);
    const Value step = With(alu::IntOp::kAnd, step_at_0, 63);
    const Value any_log = Log(exponent, step);
    const Value log = With(alu::IntOp::kSubtract, any_log, 127 * 64);
    const Value is_zero = IsWith(alu::IntCompare::kLess, exponent, kLowestExponent);
    const Value zero_log = e_.Constant(kZeroLog);
    return e_.Select(is_zero, zero_log, log);
  }

  Value WholeLog(Value number) {
    const Value nonzero = With(alu::IntOp::kOr, number, 1);
    const Value highest_bit = e_.HighestBit(nonzero);
    const Value left_count = With(alu::IntOp::kXor, highest_bit, 31);
    const Value at_top = e_.Int(alu::IntOp::kShiftLeft, number, left_count);
    const Value step_at_0 = With(alu::IntOp::kShiftRight, at_top, 25);
    const Value step = With(alu::IntOp::kAnd, step_at_0, 63);
    return Log(highest_bit, step);
  }

  Value Length(std::span<const Value> logs) {
    const Value first = e_.Int(alu::IntOp::kSignedMax, logs[0], logs[1]);
    const Value second = Smaller(logs[0], logs[1], first);
    if (logs.size() < 3) {
      const Value share = Share(first, second, 1);
      return e_.Int(alu::IntOp::kAdd, first, share);
    }
    const Value longest = e_.Int(alu::IntOp::kSignedMax, first, logs[2]);
    const Value middle = Smaller(first, logs[2], longest);
    const Value next = e_.Int(alu::IntOp::kSignedMax, second, middle);
    const Value third = Smaller(second, middle, next);
    const Value second_share = Share(longest, next, 1);
    const Value any_third_share = Share(next, third, 2);
    const Value lowest = e_.Constant(kNoGradientLevel);
    const Value has_third = e_.Compare(alu::IntCompare::kSignedGreaterEqual, third, lowest);
    const Value zero = e_.Constant(0);
    const Value third_share = e_.Select(has_third, any_third_share, zero);
    const Value length = e_.Int(alu::IntOp::kAdd, longest, second_share);
    return e_.Int(alu::IntOp::kAdd, length, third_share);
  }

  GradientLevel ComputedLevel(Value horizontal, Value vertical) {
    const Value is_horizontal =
        e_.Compare(alu::IntCompare::kSignedGreaterEqual, horizontal, vertical);
    const Value longer = e_.Select(is_horizontal, horizontal, vertical);
    const Value level = With(alu::IntOp::kSignedMax, longer, kNoGradientLevel);
    return {level, is_horizontal};
  }

  Value AreaLog(std::span<const Value, 2> horizontal, std::span<const Value, 2> vertical,
                Value size_log) {
    const Product first = GetProduct(horizontal[0], vertical[1]);
    const Product second = GetProduct(horizontal[1], vertical[0]);
    const Value exponent = e_.Int(alu::IntOp::kMax, first.exponent, second.exponent);
    const Value first_part = CutProduct(first, exponent);
    const Value second_part = CutProduct(second, exponent);
    const Value sign_difference = e_.Int(alu::IntOp::kXor, first.sign, second.sign);
    const Value is_sum = IsWith(alu::IntCompare::kGreater, sign_difference, 0x7FFFFFFF);
    const Value sum = e_.Int(alu::IntOp::kAdd, first_part, second_part);
    const Value difference = e_.Int(alu::IntOp::kSubtract, first_part, second_part);
    const Value signed_area = e_.Select(is_sum, sum, difference);
    const Value zero = e_.Constant(0);
    const Value negated = e_.Int(alu::IntOp::kSubtract, zero, signed_area);
    const Value area = e_.Int(alu::IntOp::kSignedMax, signed_area, negated);

    const Value area_log = WholeLog(area);
    const Value unit_exponent = With(alu::IntOp::kSubtract, exponent, 2 * 127 + kAreaBits);
    const Value unit_log = With(alu::IntOp::kShiftLeft, unit_exponent, 6);
    const Value log = e_.Int(alu::IntOp::kAdd, area_log, unit_log);
    const Value texel_log = e_.Int(alu::IntOp::kAdd, log, size_log);
    const Value is_zero = e_.Compare(alu::IntCompare::kEqual, area, zero);
    const Value zero_log = e_.Constant(kZeroLog);
    return e_.Select(is_zero, zero_log, texel_log);
  }

  Value Ratio(Value level, Value area_log, Value bias) {
    const Value doubled = With(alu::IntOp::kShiftLeft, level, 1);
    const Value difference = e_.Int(alu::IntOp::kSubtract, doubled, area_log);
    const Value bias_log = With(alu::IntOp::kShiftLeft, bias, 3);
    const Value any_ratio = e_.Int(alu::IntOp::kSubtract, difference, bias_log);
    const Value highest = With(alu::IntOp::kSignedMax, level, 0);
    const Value larger = e_.Int(alu::IntOp::kSignedMax, any_ratio, highest);
    return Smaller(any_ratio, highest, larger);
  }

  Value AnisotropicLevel(Value level, Value ratio, Value aniso_filter) {
    const Value highest_octave = With(alu::IntOp::kSubtract, aniso_filter, 1);
    const Value any_highest = With(alu::IntOp::kShiftLeft, highest_octave, 6);
    const Value zero = e_.Constant(0);
    const Value is_on = IsWith(alu::IntCompare::kGreater, aniso_filter, 1);
    const Value highest = e_.Select(is_on, any_highest, zero);
    const Value positive = e_.Int(alu::IntOp::kSignedMax, ratio, zero);
    const Value allowed = e_.Int(alu::IntOp::kMin, positive, highest);
    return e_.Int(alu::IntOp::kSubtract, level, allowed);
  }

  Value RegisterLevel(Value bits) {
    const Value exponent_at_0 = With(alu::IntOp::kShiftRight, bits, 23);
    const Value exponent = With(alu::IntOp::kAnd, exponent_at_0, 0xFF);
    const Value stored_mantissa = With(alu::IntOp::kAnd, bits, 0x7FFFFF);
    const Value mantissa = With(alu::IntOp::kOr, stored_mantissa, 0x800000);
    const Value whole_exponent = e_.Constant(144);
    const Value distance = e_.Int(alu::IntOp::kSubtract, whole_exponent, exponent);
    const Value count = With(alu::IntOp::kMin, distance, 31);
    const Value in_range = e_.Int(alu::IntOp::kShiftRight, mantissa, count);
    const Value is_past = e_.Compare(alu::IntCompare::kGreater, exponent, whole_exponent);
    const Value past = e_.Constant(0x1000000);
    const Value magnitude = e_.Select(is_past, past, in_range);
    const Value zero = e_.Constant(0);
    const Value negated = e_.Int(alu::IntOp::kSubtract, zero, magnitude);
    const Value is_negative = IsWith(alu::IntCompare::kGreater, bits, 0x7FFFFFFF);
    return e_.Select(is_negative, negated, magnitude);
  }

  Value BiasedLevel(Value level, Value constant_bias, Value instruction_bias) {
    const Value constant_level = With(alu::IntOp::kShiftLeft, constant_bias, 1);
    const Value instruction_level = With(alu::IntOp::kShiftLeft, instruction_bias, 2);
    const Value sum = e_.Int(alu::IntOp::kAdd, level, constant_level);
    return e_.Int(alu::IntOp::kAdd, sum, instruction_level);
  }

  Value IsMinified(Value level) {
    const Value one = e_.Constant(1);
    return e_.Compare(alu::IntCompare::kSignedGreaterEqual, level, one);
  }

  Value LimitedLevel(Value level, Value lowest, Value highest, std::span<const Value> sizes,
                     Value level_count, Value has_base) {
    Value longest = sizes[0];
    for (size_t axis = 1; axis < sizes.size(); ++axis) {
      longest = e_.Int(alu::IntOp::kMax, longest, sizes[axis]);
    }
    const Value last_of_size = e_.HighestBit(longest);
    const Value last_of_view = With(alu::IntOp::kSubtract, level_count, 1);
    const Value last = e_.Int(alu::IntOp::kMin, last_of_size, last_of_view);
    const Value zero = e_.Constant(0);
    const Value one = e_.Constant(1);
    const Value first = e_.Select(has_base, zero, one);
    const Value any_lowest = e_.Int(alu::IntOp::kMin, lowest, last);
    const Value lowest_level = e_.Int(alu::IntOp::kMax, any_lowest, first);
    const Value highest_level = e_.Int(alu::IntOp::kMin, highest, last);
    const Value lowest_limit = With(alu::IntOp::kShiftLeft, lowest_level, 6);
    const Value highest_limit = With(alu::IntOp::kShiftLeft, highest_level, 6);
    const Value raised = e_.Int(alu::IntOp::kSignedMax, level, lowest_limit);
    return e_.Int(alu::IntOp::kMin, raised, highest_limit);
  }

  MipLevel MipLevels(Value level, Value mip_filter, Value threshold) {
    const Value rounded = With(alu::IntOp::kAdd, level, 32);
    const Value nearest = With(alu::IntOp::kShiftRight, rounded, 6);
    const Value whole = With(alu::IntOp::kShiftRight, level, 6);
    const Value fraction = With(alu::IntOp::kAnd, level, 63);

    const Value scales = e_.Constant(0x4231);
    const Value scale_offset = With(alu::IntOp::kShiftLeft, threshold, 2);
    const Value scale_at_0 = e_.Int(alu::IntOp::kShiftRight, scales, scale_offset);
    const Value scale = With(alu::IntOp::kAnd, scale_at_0, 15);
    const Value starts = e_.Constant(0x60202000);
    const Value start_offset = With(alu::IntOp::kShiftLeft, threshold, 3);
    const Value start_at_0 = e_.Int(alu::IntOp::kShiftRight, starts, start_offset);
    const Value start = With(alu::IntOp::kAnd, start_at_0, 0xFF);
    const Value scaled = e_.MultiplyLow(fraction, scale);
    const Value above_start = e_.Int(alu::IntOp::kSubtract, scaled, start);
    const Value halved = With(alu::IntOp::kSignedShiftRight, above_start, 1);
    const Value is_sixth = IsWith(alu::IntCompare::kEqual, threshold, 1);
    const Value any_weight = e_.Select(is_sixth, halved, above_start);
    const Value zero = e_.Constant(0);
    const Value not_below = e_.Int(alu::IntOp::kSignedMax, any_weight, zero);
    const Value weight = With(alu::IntOp::kMin, not_below, 64);

    const Value blend_bit = With(alu::IntOp::kAnd, mip_filter, 1);
    const Value is_blended = IsWith(alu::IntCompare::kNotEqual, blend_bit, 0);
    const Value is_nearest = IsWith(alu::IntCompare::kEqual, mip_filter, 0);
    const Value nearest_or_base = e_.Select(is_nearest, nearest, zero);
    const Value first = e_.Select(is_blended, whole, nearest_or_base);
    const Value second_weight = e_.Select(is_blended, weight, zero);
    return {first, second_weight};
  }

  Value LevelSize(Value size, Value level) {
    const Value shifted = e_.Int(alu::IntOp::kShiftRight, size, level);
    return With(alu::IntOp::kMax, shifted, 1);
  }

  Value LevelBits(Value level) {
    const Value zero = e_.Constant(0);
    const Value negated = e_.Int(alu::IntOp::kSubtract, zero, level);
    const Value magnitude = e_.Int(alu::IntOp::kSignedMax, level, negated);
    const Value nonzero = With(alu::IntOp::kOr, magnitude, 1);
    const Value highest_bit = e_.HighestBit(nonzero);
    const Value top_bit = e_.Constant(23);
    const Value left_count = e_.Int(alu::IntOp::kSubtract, top_bit, highest_bit);
    const Value mantissa = e_.Int(alu::IntOp::kShiftLeft, magnitude, left_count);
    const Value exponent = With(alu::IntOp::kAdd, highest_bit, 127 - 6 - 1);
    const Value exponent_field = With(alu::IntOp::kShiftLeft, exponent, 23);
    const Value bits = e_.Int(alu::IntOp::kAdd, mantissa, exponent_field);
    const Value sign_bit = With(alu::IntOp::kAnd, level, UINT32_C(0x80000000));
    const Value signed_bits = e_.Int(alu::IntOp::kOr, bits, sign_bit);
    const Value is_zero = e_.Compare(alu::IntCompare::kEqual, level, zero);
    return e_.Select(is_zero, zero, signed_bits);
  }

 private:
  static constexpr u32 kZeroLog = static_cast<u32>(-(1 << 20));
  static constexpr u32 kNoGradientLevel = static_cast<u32>(-256 * 64);
  static constexpr u32 kLargestGradient = 0x47FFE000;
  static constexpr u32 kLowestExponent = 127 - 46;
  static constexpr u32 kAreaBits = 10;

  struct Product {
    Value mantissa;
    Value exponent;
    Value sign;
  };

  Value With(alu::IntOp op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Int(op, a, constant);
  }

  Value IsWith(alu::IntCompare op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Compare(op, a, constant);
  }

  Value LimitGradient(Value bits) {
    const Value magnitude = With(alu::IntOp::kAnd, bits, 0x7FFFFFFF);
    return With(alu::IntOp::kMin, magnitude, kLargestGradient);
  }

  Value Log(Value exponent, Value step) {
    const Value position = With(alu::IntOp::kAnd, step, 31);
    const Value is_upper = IsWith(alu::IntCompare::kGreater, step, 31);
    Value offset = GetOffsetBit(0, position, is_upper);
    for (u32 bit = 1; bit < 3; ++bit) {
      const Value offset_bit = GetOffsetBit(bit, position, is_upper);
      const Value placed = With(alu::IntOp::kShiftLeft, offset_bit, bit);
      offset = e_.Int(alu::IntOp::kOr, offset, placed);
    }
    const Value exponent_log = With(alu::IntOp::kShiftLeft, exponent, 6);
    const Value fraction_log = e_.Int(alu::IntOp::kAdd, step, offset);
    return e_.Int(alu::IntOp::kAdd, exponent_log, fraction_log);
  }

  Value GetOffsetBit(u32 bit, Value position, Value is_upper) {
    const Value lower_word = e_.Constant(detail::kLogOffsetBits[bit][0]);
    const Value upper_word = e_.Constant(detail::kLogOffsetBits[bit][1]);
    const Value word = e_.Select(is_upper, upper_word, lower_word);
    const Value at_0 = e_.Int(alu::IntOp::kShiftRight, word, position);
    return With(alu::IntOp::kAnd, at_0, 1);
  }

  Value Smaller(Value a, Value b, Value larger) {
    const Value sum = e_.Int(alu::IntOp::kAdd, a, b);
    return e_.Int(alu::IntOp::kSubtract, sum, larger);
  }

  Value Share(Value larger, Value smaller, u32 octave) {
    const Value difference = e_.Int(alu::IntOp::kSubtract, smaller, larger);
    const Value whole = With(alu::IntOp::kSignedShiftRight, difference, 6);
    const Value fraction = With(alu::IntOp::kAnd, difference, 63);
    const Value raised = With(alu::IntOp::kAdd, fraction, 64);
    const Value first_octave = e_.Constant(octave);
    const Value distance = e_.Int(alu::IntOp::kSubtract, first_octave, whole);
    const Value count = With(alu::IntOp::kMin, distance, 31);
    return e_.Int(alu::IntOp::kShiftRight, raised, count);
  }

  Product GetProduct(Value a, Value b) {
    const Value a_magnitude = LimitGradient(a);
    const Value b_magnitude = LimitGradient(b);
    const Value a_exponent = With(alu::IntOp::kShiftRight, a_magnitude, 23);
    const Value b_exponent = With(alu::IntOp::kShiftRight, b_magnitude, 23);
    const Value lower_exponent = e_.Int(alu::IntOp::kMin, a_exponent, b_exponent);
    const Value is_zero = IsWith(alu::IntCompare::kLess, lower_exponent, kLowestExponent);
    const Value a_mantissa = GetMantissa(a_magnitude);
    const Value b_mantissa = GetMantissa(b_magnitude);
    const Value any_mantissa = e_.MultiplyLow(a_mantissa, b_mantissa);
    const Value any_exponent = e_.Int(alu::IntOp::kAdd, a_exponent, b_exponent);
    const Value zero = e_.Constant(0);
    const Value mantissa = e_.Select(is_zero, zero, any_mantissa);
    const Value exponent = e_.Select(is_zero, zero, any_exponent);
    const Value sign = e_.Int(alu::IntOp::kXor, a, b);
    return {mantissa, exponent, sign};
  }

  Value GetMantissa(Value bits) {
    const Value at_0 = With(alu::IntOp::kShiftRight, bits, 13);
    const Value stored = With(alu::IntOp::kAnd, at_0, 0x3FF);
    return With(alu::IntOp::kOr, stored, 0x400);
  }

  Value CutProduct(const Product& product, Value exponent) {
    const Value distance = e_.Int(alu::IntOp::kSubtract, exponent, product.exponent);
    const Value any_count = With(alu::IntOp::kAdd, distance, kAreaBits);
    const Value count = With(alu::IntOp::kMin, any_count, 31);
    return e_.Int(alu::IntOp::kShiftRight, product.mantissa, count);
  }

  Emitter& e_;
};

template <typename Emitter>
class QuadGradientCodeEmitter {
 public:
  using Value = Emitter::Value;

  explicit QuadGradientCodeEmitter(Emitter& emitter) : e_(emitter) {}

  Value LimitFaceCoordinate(Value bits) {
    const Value raised = With(alu::IntOp::kSignedMax, bits, UINT32_C(0x3F800000));
    return With(alu::IntOp::kMin, raised, UINT32_C(0x40000000));
  }

  Value Difference(Value end, Value start, Value operand_mask) {
    const Value end_magnitude = With(alu::IntOp::kAnd, end, 0x7FFFFFFF);
    const Value start_magnitude = With(alu::IntOp::kAnd, start, 0x7FFFFFFF);
    const Value larger = e_.Int(alu::IntOp::kMax, end_magnitude, start_magnitude);
    const Value smaller = e_.Int(alu::IntOp::kMin, end_magnitude, start_magnitude);
    const Value is_start_larger =
        e_.Compare(alu::IntCompare::kLess, end_magnitude, start_magnitude);
    const Value negated_start = With(alu::IntOp::kXor, start, UINT32_C(0x80000000));
    const Value signed_larger = e_.Select(is_start_larger, negated_start, end);
    const Value sign = With(alu::IntOp::kAnd, signed_larger, UINT32_C(0x80000000));

    const Value exponent = With(alu::IntOp::kShiftRight, larger, 23);
    const Value smaller_exponent = With(alu::IntOp::kShiftRight, smaller, 23);
    const Value distance = e_.Int(alu::IntOp::kSubtract, exponent, smaller_exponent);
    const Value count = With(alu::IntOp::kMin, distance, 31);
    const Value is_lost = IsWith(alu::IntCompare::kGreater, distance, 10);
    const Value zero = e_.Constant(0);
    const Value larger_mantissa = GetMantissa(larger, exponent);
    const Value any_smaller_mantissa = GetMantissa(smaller, smaller_exponent);
    const Value smaller_mantissa = e_.Select(is_lost, zero, any_smaller_mantissa);
    const Value shifted_mantissa = e_.Int(alu::IntOp::kShiftRight, smaller_mantissa, count);
    const Value cut_mantissa = e_.Int(alu::IntOp::kAnd, shifted_mantissa, operand_mask);
    const Value negated_mantissa = e_.Int(alu::IntOp::kSubtract, zero, cut_mantissa);
    const Value sign_difference = e_.Int(alu::IntOp::kXor, end, start);
    const Value is_sum = IsWith(alu::IntCompare::kGreater, sign_difference, 0x7FFFFFFF);
    const Value term = e_.Select(is_sum, cut_mantissa, negated_mantissa);
    const Value magnitude = e_.Int(alu::IntOp::kAdd, larger_mantissa, term);

    const Value nonzero = With(alu::IntOp::kOr, magnitude, 1);
    const Value highest_bit = e_.HighestBit(nonzero);
    const Value left_count = With(alu::IntOp::kXor, highest_bit, 31);
    const Value at_top = e_.Int(alu::IntOp::kShiftLeft, magnitude, left_count);
    const Value mantissa_at_0 = With(alu::IntOp::kShiftRight, at_top, 8);
    const Value mantissa = With(alu::IntOp::kAnd, mantissa_at_0, 0x7FFFFF);
    const Value raised_exponent = e_.Int(alu::IntOp::kAdd, exponent, highest_bit);
    const Value result_exponent = With(alu::IntOp::kSubtract, raised_exponent, kLeadingBit);
    const Value exponent_field = With(alu::IntOp::kShiftLeft, result_exponent, 23);
    const Value bits = e_.Int(alu::IntOp::kOr, exponent_field, mantissa);
    const Value cut_exponent = With(alu::IntOp::kMin, result_exponent, kHalfNormalExponent);
    const Value cut_base = e_.Constant(kHalfNormalExponent + 13);
    const Value any_cut_count = e_.Int(alu::IntOp::kSubtract, cut_base, cut_exponent);
    const Value cut_count = With(alu::IntOp::kMin, any_cut_count, 31);
    const Value all_bits = e_.Constant(UINT32_C(0xFFFFFFFF));
    const Value mask = e_.Int(alu::IntOp::kShiftLeft, all_bits, cut_count);
    const Value cut = e_.Int(alu::IntOp::kAnd, bits, mask);
    const Value limited = With(alu::IntOp::kMin, cut, kLargestGradient);
    const Value signed_bits = e_.Int(alu::IntOp::kOr, limited, sign);

    const Value lowest_exponent = e_.Constant(kHalfNormalExponent - 10);
    const Value is_in_range =
        e_.Compare(alu::IntCompare::kSignedGreaterEqual, result_exponent, lowest_exponent);
    const Value is_nonzero = e_.Compare(alu::IntCompare::kNotEqual, magnitude, zero);
    const Value has_result = e_.Logical(alu::BoolOp::kAnd, is_in_range, is_nonzero);
    return e_.Select(has_result, signed_bits, zero);
  }

 private:
  static constexpr u32 kLeadingBit = 30;
  static constexpr u32 kHalfNormalExponent = 127 - 14;
  static constexpr u32 kLargestGradient = 0x47FFE000;

  Value With(alu::IntOp op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Int(op, a, constant);
  }

  Value IsWith(alu::IntCompare op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Compare(op, a, constant);
  }

  Value GetMantissa(Value magnitude, Value exponent) {
    const Value shifted = With(alu::IntOp::kShiftLeft, magnitude, kLeadingBit - 23);
    const Value stored = With(alu::IntOp::kAnd, shifted, UINT32_C(0x3FFFFF80));
    const Value mantissa = With(alu::IntOp::kOr, stored, u32{1} << kLeadingBit);
    const Value zero = e_.Constant(0);
    const Value is_zero = e_.Compare(alu::IntCompare::kEqual, exponent, zero);
    return e_.Select(is_zero, zero, mantissa);
  }

  Emitter& e_;
};

template <typename Emitter>
class QuadReadCodeEmitter {
 public:
  using Value = Emitter::Value;

  struct Pixels {
    Value own;
    Value row;
    Value column;
    Value diagonal;
  };

  explicit QuadReadCodeEmitter(Emitter& emitter) : e_(emitter) {}

  std::array<Value, 2> Halves(Value bits) {
    const Value low = With(alu::IntOp::kAnd, bits, 0xFFFF);
    const Value high = With(alu::IntOp::kShiftRight, bits, 16);
    return {low, high};
  }

  Value IsFirst(Value parity, Value derivative) {
    const Value doubled = With(alu::IntOp::kShiftLeft, parity, 1);
    const Value one = e_.Constant(1);
    const Value first_derivative = e_.Int(alu::IntOp::kSubtract, one, doubled);
    return e_.Compare(alu::IntCompare::kEqual, derivative, first_derivative);
  }

  Value Other(Value own, Value derivative, Value is_first) {
    const Value sum = e_.Int(alu::IntOp::kAdd, own, derivative);
    const Value difference = e_.Int(alu::IntOp::kSubtract, own, derivative);
    return e_.Select(is_first, sum, difference);
  }

  Value Corner(const Pixels& pixels, Value is_left, Value is_upper, bool is_right_corner,
               bool is_lower_corner) {
    const Value own_row = Pick(is_left, pixels.own, pixels.row, is_right_corner);
    const Value other_row = Pick(is_left, pixels.column, pixels.diagonal, is_right_corner);
    return Pick(is_upper, own_row, other_row, is_lower_corner);
  }

  Value Join(Value low, Value high) {
    const Value placed = With(alu::IntOp::kShiftLeft, high, 16);
    return e_.Int(alu::IntOp::kOr, low, placed);
  }

 private:
  Value With(alu::IntOp op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Int(op, a, constant);
  }

  Value Pick(Value is_first, Value own, Value other, bool is_second) {
    return is_second ? e_.Select(is_first, other, own) : e_.Select(is_first, own, other);
  }

  Emitter& e_;
};

}  // namespace rex::gpu::fetch
