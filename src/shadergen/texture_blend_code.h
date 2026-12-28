/**
 * @file        shadergen/texture_blend_code.h
 * @brief       The shader code steps that blend the taps of a filtered Xenos texture fetch.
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
#include <type_traits>

#include <rex/types.h>

#include <rex/xenos/format.h>

#include "shadergen/texture_decode_code.h"
#include "shadergen/texture_gamma_code.h"
#include "shadergen/texture_video_code.h"
#include "xenos/shader/float16_code.h"
#include "xenos/shader/alu_precision_code.h"
#include "xenos/shader/texture_border_code.h"
#include "xenos/shader/texture_format_row.h"

namespace rex::gpu::fetch {

template <typename Emitter>
std::array<typename Emitter::Value, 4> EmitTapWeights(
    Emitter& e, std::span<const typename Emitter::Value, 2> column_weights,
    std::span<const typename Emitter::Value, 2> row_weights) {
  using Value = Emitter::Value;
  const Value first_row_first = e.MultiplyLow(column_weights[0], row_weights[0]);
  const Value first_row_second = e.MultiplyLow(column_weights[1], row_weights[0]);
  const Value second_row_first = e.MultiplyLow(column_weights[0], row_weights[1]);
  const Value second_row_second = e.MultiplyLow(column_weights[1], row_weights[1]);
  return {first_row_first, first_row_second, second_row_first, second_row_second};
}

template <typename Emitter>
std::array<typename Emitter::Value, 4> EmitTapBorders(
    Emitter& e, std::span<const typename Emitter::Value, 2> is_column_border,
    std::span<const typename Emitter::Value, 2> is_row_border) {
  using Value = Emitter::Value;
  using alu::BoolOp;
  const Value first_row_first = e.Logical(BoolOp::kOr, is_column_border[0], is_row_border[0]);
  const Value first_row_second = e.Logical(BoolOp::kOr, is_column_border[1], is_row_border[0]);
  const Value second_row_first = e.Logical(BoolOp::kOr, is_column_border[0], is_row_border[1]);
  const Value second_row_second = e.Logical(BoolOp::kOr, is_column_border[1], is_row_border[1]);
  return {first_row_first, first_row_second, second_row_first, second_row_second};
}

template <typename Emitter, typename Gamma = TextureGammaCodeEmitter<Emitter>,
          typename Conversion = void>
class LaneBlendCodeEmitter {
 public:
  using Value = Emitter::Value;

  explicit LaneBlendCodeEmitter(Emitter& emitter) : e_(emitter) {}

  Value Convert(Value blend, Value fraction_bits, Value width, Value sign, Value number_mode) {
    TexelDecodeCodeEmitter<Emitter> decoder(e_);
    const Value zero = e_.Constant(0);
    const Value one = e_.Constant(1);
    const Value has_sign = HasSign(sign);
    const Value is_below_zero = IsWith(alu::IntCompare::kGreater, blend, 0x7FFFFFFF);
    const Value is_negative = e_.Logical(alu::BoolOp::kAnd, has_sign, is_below_zero);
    const Value negated = e_.Int(alu::IntOp::kSubtract, zero, blend);
    const Value magnitude = e_.Select(is_negative, negated, blend);
    const Value width_less_one = With(alu::IntOp::kSubtract, width, 1);
    const Value value_bits = e_.Select(has_sign, width_less_one, width);

    const Value up_distance = e_.Int(alu::IntOp::kSubtract, value_bits, fraction_bits);
    const Value up_count = With(alu::IntOp::kMin, up_distance, 31);
    const Value scaled_up = e_.Int(alu::IntOp::kShiftLeft, magnitude, up_count);
    const Value down_distance = e_.Int(alu::IntOp::kSubtract, fraction_bits, value_bits);
    const Value down_count = With(alu::IntOp::kMin, down_distance, 31);
    const Value scaled_down = e_.Int(alu::IntOp::kShiftRight, magnitude, down_count);
    const Value is_up = e_.Compare(alu::IntCompare::kLess, fraction_bits, value_bits);
    const Value scaled = e_.Select(is_up, scaled_up, scaled_down);
    const Value whole = e_.Int(alu::IntOp::kShiftRight, magnitude, fraction_bits);
    const Value cut_distance = With(alu::IntOp::kSubtract, down_distance, 1);
    const Value cut_count = With(alu::IntOp::kMin, cut_distance, 31);
    const Value cut_at_0 = e_.Int(alu::IntOp::kShiftRight, magnitude, cut_count);
    const Value cut = With(alu::IntOp::kAnd, cut_at_0, 1);
    const Value half_shift = With(alu::IntOp::kSubtract, fraction_bits, 1);
    const Value half_at_0 = e_.Int(alu::IntOp::kShiftRight, magnitude, half_shift);
    const Value half = With(alu::IntOp::kAnd, half_at_0, 1);
    const Value top_shift = e_.Int(alu::IntOp::kAdd, half_shift, value_bits);
    const Value top_at_0 = e_.Int(alu::IntOp::kShiftRight, magnitude, top_shift);
    const Value top = With(alu::IntOp::kAnd, top_at_0, 1);
    const Value cut_and_half = e_.Int(alu::IntOp::kAdd, cut, half);
    const Value carries = e_.Int(alu::IntOp::kAdd, cut_and_half, top);
    const Value raised = With(alu::IntOp::kAdd, carries, 1);
    const Value carry = With(alu::IntOp::kShiftRight, raised, 1);
    const Value sum = e_.Int(alu::IntOp::kAdd, scaled, whole);
    const Value number = e_.Int(alu::IntOp::kAdd, sum, carry);
    const Value unit_base = e_.Constant(kUnitExponentBase);
    const Value number_bits = With(alu::IntOp::kShiftLeft, value_bits, 1);
    const Value number_base = e_.Int(alu::IntOp::kSubtract, unit_base, number_bits);
    const Value below_one = decoder.Truncate(number, number_base);

    const Value past_highest = e_.Int(alu::IntOp::kShiftLeft, one, value_bits);
    const Value highest_code = e_.Int(alu::IntOp::kSubtract, past_highest, one);
    const Value highest = e_.Int(alu::IntOp::kShiftLeft, highest_code, fraction_bits);
    const Value is_highest = e_.Compare(alu::IntCompare::kEqual, magnitude, highest);
    const Value is_past = e_.Compare(alu::IntCompare::kGreater, magnitude, highest);
    const Value is_lowest = e_.Logical(alu::BoolOp::kAnd, is_negative, is_past);
    const Value is_one = e_.Logical(alu::BoolOp::kOr, is_highest, is_lowest);
    const Value one_bits = e_.Constant(kOne);
    const Value fraction = e_.Select(is_one, one_bits, below_one);

    const Value integer_base = e_.Int(alu::IntOp::kSubtract, unit_base, fraction_bits);
    const Value integer = decoder.Truncate(magnitude, integer_base);
    const Value is_integer = IsWith(alu::IntCompare::kNotEqual, number_mode, 0);
    const Value bits = e_.Select(is_integer, integer, fraction);
    const Value sign_bit_value = e_.Constant(UINT32_C(0x80000000));
    const Value sign_bit = e_.Select(is_negative, sign_bit_value, zero);
    return e_.Int(alu::IntOp::kOr, bits, sign_bit);
  }

  Value Lane8Operand(Value channel, Value width, Value sign, Value number_mode) {
    const Value byte = TexelDecodeCodeEmitter<Emitter>(e_).RepeatToByte(channel, width);
    const Value linear = Gamma(e_).Byte(byte);
    const Value eight = e_.Constant(8);
    const Value distance = e_.Int(alu::IntOp::kSubtract, eight, width);
    const Value count = With(alu::IntOp::kMin, distance, 31);
    const Value shifted = e_.Int(alu::IntOp::kShiftLeft, channel, count);
    const Value is_widened = IsWidened(width, number_mode);
    const Value code = e_.Select(is_widened, byte, shifted);
    const Value value = GetSignedValue(code, 0x80, sign);

    const Value shifted_value = GetSignedValue(shifted, 0x80, sign);
    const Value is_negative = IsWith(alu::IntCompare::kGreater, shifted_value, 0x7FFFFFFF);
    const Value zero = e_.Constant(0);
    const Value negated = e_.Int(alu::IntOp::kSubtract, zero, shifted_value);
    const Value magnitude = e_.Select(is_negative, negated, shifted_value);
    const Value second = With(alu::IntOp::kShiftRight, magnitude, 3);
    const Value third = With(alu::IntOp::kShiftRight, magnitude, 6);
    const Value first_two = e_.Int(alu::IntOp::kOr, magnitude, second);
    const Value repeated = e_.Int(alu::IntOp::kOr, first_two, third);
    const Value limited = With(alu::IntOp::kMin, repeated, 128);
    const Value negated_repeated = e_.Int(alu::IntOp::kSubtract, zero, limited);
    const Value repeated_value = e_.Select(is_negative, negated_repeated, limited);

    const Value is_four_bits = IsWith(alu::IntCompare::kEqual, width, 4);
    const Value has_sign = HasSign(sign);
    const Value is_signed_four = e_.Logical(alu::BoolOp::kAnd, is_four_bits, has_sign);
    const Value is_repeated = e_.Logical(alu::BoolOp::kAnd, is_signed_four, is_widened);
    const Value by_sign = e_.Select(is_repeated, repeated_value, value);
    const Value is_gamma = IsWith(alu::IntCompare::kEqual, sign, 3);
    return e_.Select(is_gamma, linear, by_sign);
  }

  Value Lane8Result(Value blend, Value lane_bits, Value width, Value sign, Value number_mode) {
    const Value is_widened = IsWidened(width, number_mode);
    const Value is_gamma = IsWith(alu::IntCompare::kEqual, sign, 3);
    const Value is_byte = e_.Logical(alu::BoolOp::kOr, is_widened, is_gamma);
    const Value eight = e_.Constant(8);
    const Value code_width = e_.Select(is_byte, eight, width);
    const Value past_code = e_.Int(alu::IntOp::kSubtract, eight, code_width);
    const Value fraction_bits = e_.Int(alu::IntOp::kAdd, lane_bits, past_code);
    return ConvertBlend(blend, fraction_bits, code_width, sign, number_mode);
  }

  Value Lane16Operand(Value code, Value width, Value sign, Value number_mode) {
    const Value value = GetSignedValue(code, 0x8000, sign);
    const Value unsigned_code = With(alu::IntOp::kShiftRight, code, 14);
    const Value unsigned_scale = e_.Constant(341 << 6);
    const Value unsigned_value = e_.MultiplyLow(unsigned_code, unsigned_scale);
    const Value is_negative = IsWith(alu::IntCompare::kGreater, value, 0x7FFFFFFF);
    const Value zero = e_.Constant(0);
    const Value negated = e_.Int(alu::IntOp::kSubtract, zero, value);
    const Value magnitude = e_.Select(is_negative, negated, value);
    const Value magnitude_code = With(alu::IntOp::kShiftRight, magnitude, 14);
    const Value signed_scale = e_.Constant(511 << 6);
    const Value scaled = e_.MultiplyLow(magnitude_code, signed_scale);
    const Value limited = With(alu::IntOp::kMin, scaled, 0x8000);
    const Value negated_limited = e_.Int(alu::IntOp::kSubtract, zero, limited);
    const Value signed_value = e_.Select(is_negative, negated_limited, limited);
    const Value has_sign = HasSign(sign);
    const Value widened = e_.Select(has_sign, signed_value, unsigned_value);
    const Value is_widened = IsWidenedTo10(width, sign, number_mode);
    return e_.Select(is_widened, widened, value);
  }

  Value Lane16Result(Value sum, Value lane_bits, Value width, Value sign, Value number_mode) {
    const Value weight_bits = e_.Constant(kWeightBits);
    const Value lane_shift = e_.Int(alu::IntOp::kSubtract, weight_bits, lane_bits);
    const Value blend = e_.Int(alu::IntOp::kSignedShiftRight, sum, lane_shift);

    const Value is_widened = IsWidenedTo10(width, sign, number_mode);
    const Value ten = e_.Constant(10);
    const Value code_width = e_.Select(is_widened, ten, width);
    const Value is_gamma = IsWith(alu::IntCompare::kEqual, sign, 3);
    const Value eight = e_.Constant(8);
    const Value blend_width = e_.Select(is_gamma, eight, code_width);
    const Value lane_end = With(alu::IntOp::kAdd, lane_bits, 16);
    const Value fraction_bits = e_.Int(alu::IntOp::kSubtract, lane_end, blend_width);
    const Value converted = ConvertBlend(blend, fraction_bits, blend_width, sign, number_mode);
    const Value linear = With(alu::IntOp::kShiftRight, sum, kWeightBits + 8 - kGammaBits);
    const Value gamma_fraction = ConvertGamma(linear);
    const Value is_fraction = IsWith(alu::IntCompare::kEqual, number_mode, 0);
    const Value is_gamma_fraction = e_.Logical(alu::BoolOp::kAnd, is_gamma, is_fraction);
    return e_.Select(is_gamma_fraction, gamma_fraction, converted);
  }

  Value Lane32Result(Value whole, Value sixteenths, Value width, Value sign, Value integer_bits,
                     Value number_mode) {
    const Value has_sign = HasSign(sign);
    const Value top_bit = e_.Constant(UINT32_C(0x80000000));
    const Value zero = e_.Constant(0);
    const Value is_below_zero = IsWith(alu::IntCompare::kGreater, whole, 0x7FFFFFFF);
    const Value is_negative = e_.Logical(alu::BoolOp::kAnd, has_sign, is_below_zero);
    const Value has_sixteenths = IsWith(alu::IntCompare::kNotEqual, sixteenths, 0);
    const Value one = e_.Constant(1);
    const Value borrow = e_.Select(has_sixteenths, one, zero);
    const Value negated_whole = e_.Int(alu::IntOp::kSubtract, zero, whole);
    const Value negated = e_.Int(alu::IntOp::kSubtract, negated_whole, borrow);
    const Value magnitude = e_.Select(is_negative, negated, whole);
    const Value negated_sixteenths = e_.Int(alu::IntOp::kSubtract, zero, sixteenths);
    const Value any_sixteenths = e_.Select(is_negative, negated_sixteenths, sixteenths);
    const Value half_at_0 = With(alu::IntOp::kShiftRight, any_sixteenths, 3);
    const Value half = With(alu::IntOp::kAnd, half_at_0, 1);

    const Value width_less_one = With(alu::IntOp::kSubtract, width, 1);
    const Value value_bits = e_.Select(has_sign, width_less_one, width);
    const Value top_shift = With(alu::IntOp::kSubtract, value_bits, 1);
    const Value top_at_0 = e_.Int(alu::IntOp::kShiftRight, magnitude, top_shift);
    const Value top = With(alu::IntOp::kAnd, top_at_0, 1);
    const Value repeat_count = With(alu::IntOp::kMin, value_bits, 31);
    const Value repeated = e_.Int(alu::IntOp::kShiftRight, magnitude, repeat_count);
    const Value repeated_raised = e_.Int(alu::IntOp::kAdd, repeated, top);
    const Value half_and_top = e_.Int(alu::IntOp::kAdd, half, top);
    const Value raised = With(alu::IntOp::kAdd, half_and_top, 1);
    const Value carry = With(alu::IntOp::kShiftRight, raised, 1);
    const Value is_24_bits = IsWith(alu::IntCompare::kEqual, width, 24);
    const Value rest = e_.Select(is_24_bits, repeated_raised, carry);
    const Value number = e_.Int(alu::IntOp::kAdd, magnitude, rest);
    const Value unsigned_base = e_.Constant(kUnitExponentBase - 32);
    const Value signed_base = e_.Constant(kUnitExponentBase - 31);
    const Value base = e_.Select(has_sign, signed_base, unsigned_base);
    TexelDecodeCodeEmitter<Emitter> decoder(e_);
    const Value below_one = decoder.Truncate(number, base);
    const Value is_past = e_.Compare(alu::IntCompare::kLess, number, magnitude);
    const Value signed_past = e_.Constant(UINT32_C(0x7FFFFFFE));
    const Value signed_past_24 = e_.Constant(UINT32_C(0x7FFFFEFF));
    const Value above_lowest = e_.Select(is_24_bits, signed_past_24, signed_past);
    const Value is_below_lowest = e_.Compare(alu::IntCompare::kGreater, magnitude, above_lowest);
    const Value is_lowest = e_.Logical(alu::BoolOp::kAnd, is_negative, is_below_lowest);
    const Value is_one = e_.Logical(alu::BoolOp::kOr, is_past, is_lowest);
    const Value one_bits = e_.Constant(kOne);
    const Value code_fraction = e_.Select(is_one, one_bits, below_one);

    const Value linear_bits = e_.Constant(24);
    const Value byte_width = e_.Constant(8);
    const Value linear = ConvertBlend(whole, linear_bits, byte_width, sign, zero);
    const Value is_full = IsWith(alu::IntCompare::kGreater, whole, UINT32_C(0xFEFFFFFF));
    const Value linear_fraction = e_.Select(is_full, one_bits, linear);
    const Value is_gamma = IsWith(alu::IntCompare::kEqual, sign, 3);
    const Value fraction = e_.Select(is_gamma, linear_fraction, code_fraction);

    const Value unit_base = e_.Constant(kUnitExponentBase);
    const Value integer_base = e_.Int(alu::IntOp::kSubtract, unit_base, integer_bits);
    const Value integer = decoder.Truncate(magnitude, integer_base);
    const Value is_integer = IsWith(alu::IntCompare::kNotEqual, number_mode, 0);
    const Value any_bits = e_.Select(is_integer, integer, fraction);
    const Value sign_bit = e_.Select(is_negative, top_bit, zero);
    return e_.Int(alu::IntOp::kOr, any_bits, sign_bit);
  }

 private:
  static constexpr u32 kWeightBits = 12;
  static constexpr u32 kGammaBits = 9;
  static constexpr u32 kUnitExponentBase = 127 - 1;
  static constexpr u32 kOne = UINT32_C(0x3F800000);

  Value With(alu::IntOp op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Int(op, a, constant);
  }

  Value IsWith(alu::IntCompare op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Compare(op, a, constant);
  }

  Value HasSign(Value sign) {
    const Value is_signed = IsWith(alu::IntCompare::kEqual, sign, 1);
    const Value is_biased = IsWith(alu::IntCompare::kEqual, sign, 2);
    return e_.Logical(alu::BoolOp::kOr, is_signed, is_biased);
  }

  Value GetSignedValue(Value code, u32 top, Value sign) {
    const Value flipped = With(alu::IntOp::kXor, code, top);
    const Value signed_value = With(alu::IntOp::kSubtract, flipped, top);
    const Value biased_value = With(alu::IntOp::kSubtract, code, top);
    const Value is_signed = IsWith(alu::IntCompare::kEqual, sign, 1);
    const Value is_biased = IsWith(alu::IntCompare::kEqual, sign, 2);
    const Value biased_or_code = e_.Select(is_biased, biased_value, code);
    return e_.Select(is_signed, signed_value, biased_or_code);
  }

  Value IsWidened(Value width, Value number_mode) {
    const Value is_one_bit = IsWith(alu::IntCompare::kEqual, width, 1);
    const Value is_four_bits = IsWith(alu::IntCompare::kEqual, width, 4);
    const Value is_narrow = e_.Logical(alu::BoolOp::kOr, is_one_bit, is_four_bits);
    const Value is_fraction = IsWith(alu::IntCompare::kEqual, number_mode, 0);
    return e_.Logical(alu::BoolOp::kAnd, is_narrow, is_fraction);
  }

  Value IsWidenedTo10(Value width, Value sign, Value number_mode) {
    const Value is_two_bits = IsWith(alu::IntCompare::kEqual, width, 2);
    const Value is_fraction = IsWith(alu::IntCompare::kEqual, number_mode, 0);
    const Value is_two_bit_fraction = e_.Logical(alu::BoolOp::kAnd, is_two_bits, is_fraction);
    const Value has_no_curve = IsWith(alu::IntCompare::kNotEqual, sign, 3);
    return e_.Logical(alu::BoolOp::kAnd, is_two_bit_fraction, has_no_curve);
  }

  Value ConvertGamma(Value blend) {
    const Value scale = e_.Constant(257);
    const Value scaled = e_.MultiplyLow(blend, scale);
    const Value half = e_.Constant(u32{1} << (kGammaBits - 1));
    const Value rounded = e_.Int(alu::IntOp::kAdd, scaled, half);
    const Value is_upper = IsWith(alu::IntCompare::kGreater, blend, (128 << kGammaBits) - 1);
    const Value zero = e_.Constant(0);
    const Value upper_half = e_.Select(is_upper, half, zero);
    const Value raised = e_.Int(alu::IntOp::kAdd, rounded, upper_half);
    const Value any_number = With(alu::IntOp::kShiftRight, raised, kGammaBits);
    const Value number = With(alu::IntOp::kMin, any_number, 65536);
    const Value base = e_.Constant(kUnitExponentBase - 16);
    return TexelDecodeCodeEmitter<Emitter>(e_).Truncate(number, base);
  }

  Value ConvertBlend(Value blend, Value fraction_bits, Value width, Value sign, Value number_mode) {
    if constexpr (std::is_void_v<Conversion>) {
      return Convert(blend, fraction_bits, width, sign, number_mode);
    } else {
      return Conversion(e_).Convert(blend, fraction_bits, width, sign, number_mode);
    }
  }

  Emitter& e_;
};

template <typename Value>
struct LaneBits {
  Value blended;
  Value single;
};

enum class LevelBlendRule : u8 {
  kLane,
  kWord,
  kFloat,
  kPacked,
};

template <typename Emitter>
class LevelBlendCodeEmitter {
 public:
  using Value = Emitter::Value;

  explicit LevelBlendCodeEmitter(Emitter& emitter) : e_(emitter) {}

  std::array<Value, 4> Bytes(std::span<const Value> operands, std::span<const Value> weights,
                             Value is_signed) {
    std::array<Value, 4> bytes = {};
    for (u32 byte = 0; byte < 4; ++byte) {
      Value sum = GetTerm(operands[0], weights[0], byte, is_signed);
      for (size_t tap = 1; tap < operands.size(); ++tap) {
        const Value term = GetTerm(operands[tap], weights[tap], byte, is_signed);
        sum = e_.Int(alu::IntOp::kAdd, sum, term);
      }
      bytes[byte] = sum;
    }
    return bytes;
  }

  struct LevelWeight {
    Value weight;
    Value tap_weight_bits;
    Value is_blended;
  };

  struct LayerWeight {
    Value weight;
    Value is_blended;
  };

  std::array<Value, 4> AddLevel(std::span<const Value, 4> sums, std::span<const Value, 4> bytes,
                                const LaneBits<Value>& bits, const LevelWeight& level,
                                const LayerWeight& layer) {
    const Value layer_bits = e_.Select(layer.is_blended, bits.blended, bits.single);
    const Value lane_bits = e_.Select(level.is_blended, bits.blended, layer_bits);
    const Value layer_shift = e_.Constant(kTermShift);
    const Value level_shift = e_.Int(alu::IntOp::kAdd, level.tap_weight_bits, layer_shift);
    std::array<Value, 4> result = {};
    for (u32 byte = 0; byte < 4; ++byte) {
      const Value cut = Cut(bytes[byte], lane_bits, byte);
      const Value level_term = Weigh(cut, level.weight, level_shift, level.is_blended);
      const Value term = Weigh(level_term, layer.weight, layer_shift, layer.is_blended);
      result[byte] = e_.Int(alu::IntOp::kAdd, sums[byte], term);
    }
    return result;
  }

 private:
  static constexpr u32 kWeightBits = 12;
  static constexpr u32 kTermShift = 7;

  Value With(alu::IntOp op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Int(op, a, constant);
  }

  Value GetTerm(Value operand, Value weight, u32 byte, Value is_signed) {
    const Value at_0 = byte ? With(alu::IntOp::kShiftRight, operand, byte * 8) : operand;
    const Value code = byte < 3 ? With(alu::IntOp::kAnd, at_0, 0xFF) : at_0;
    if (byte < 3) {
      return e_.MultiplyLow(code, weight);
    }
    const Value signed_code = With(alu::IntOp::kSignedShiftRight, operand, 24);
    const Value value = e_.Select(is_signed, signed_code, code);
    return e_.MultiplyLow(value, weight);
  }

  Value Weigh(Value blend, Value weight, Value shift, Value is_blended) {
    const Value product = e_.MultiplyLow(blend, weight);
    const Value cut_product = e_.Int(alu::IntOp::kSignedShiftRight, product, shift);
    const Value blended = With(alu::IntOp::kShiftLeft, cut_product, 1);
    return e_.Select(is_blended, blended, blend);
  }

  Value Cut(Value value, Value lane_bits, u32 byte) {
    const Value at_0 = byte ? With(alu::IntOp::kShiftRight, lane_bits, byte * 4) : lane_bits;
    const Value count = With(alu::IntOp::kAnd, at_0, 15);
    const Value weight_bits = e_.Constant(kWeightBits);
    const Value lost = e_.Int(alu::IntOp::kSubtract, weight_bits, count);
    const Value all_bits = e_.Constant(UINT32_C(0xFFFFFFFF));
    const Value mask = e_.Int(alu::IntOp::kShiftLeft, all_bits, lost);
    return e_.Int(alu::IntOp::kAnd, value, mask);
  }

  Emitter& e_;
};

template <typename Emitter, typename Gamma = TextureGammaCodeEmitter<Emitter>,
          typename Blends = void>
class TapBlendCodeEmitter {
 public:
  using Value = Emitter::Value;
  using Decoder = TexelDecodeCodeEmitter<Emitter>;
  using ChannelField = Decoder::ChannelField;

  static constexpr size_t kTapCount = 4;

  struct Taps {
    std::array<std::array<Value, 4>, kTapCount> texels;
    std::array<Value, kTapCount> is_border;
    std::array<Value, kTapCount> weights;
  };

  struct Source {
    Value index;
    Value sign;
    Value is_single;
    Value scale_sign;
  };

  struct Lanes {
    Value gamma;
    Value border;
    Value full_border;
    Value signed_bits;
    Value packed_border;
  };

  struct LevelOperands {
    std::array<Value, kTapCount> words;
    Value is_signed;
    LaneBits<Value> bits;
  };

  explicit TapBlendCodeEmitter(Emitter& emitter) : e_(emitter) {}

  Source GetSource(u32 component, u32 sign_component, std::span<const ChannelField, 4> fields,
                   std::span<const Value, 4> signs) {
    const Value is_single = IsSameField(fields[1], fields[0]);
    const Value index = e_.Constant(sign_component);
    const Value sign = signs[sign_component];
    const Value reads_x = IsSameField(fields[component], fields[0]);
    const Value scale_sign = e_.Select(reads_x, signs[2], sign);
    return {index, sign, is_single, scale_sign};
  }

  Value GetGammaLanes(std::span<const Value, 4> signs) {
    const Value zero = e_.Constant(0);
    Value gamma = zero;
    for (u32 component = 0; component < 4; ++component) {
      const Value is_gamma = IsWith(alu::IntCompare::kEqual, signs[component], 3);
      const Value lane = e_.Constant(u32{0xFF} << (component * 8));
      const Value lane_or_zero = e_.Select(is_gamma, lane, zero);
      gamma = e_.Int(alu::IntOp::kOr, gamma, lane_or_zero);
    }
    return gamma;
  }

  Lanes GetLanes(TextureDecodeClass decode_class, std::span<const ChannelField, 4> fields,
                 std::span<const Value, 4> signs, Value border_color, Value force_alpha) {
    const Value zero = e_.Constant(0);
    const Value gamma = GetGammaLanes(signs);
    const BorderBytes<Value> border = EmitBorderBytes(e_, border_color, force_alpha);
    if (decode_class != TextureDecodeClass::kFixedQuotient) {
      return {gamma, border.color, border.full, zero, zero};
    }
    const Value any_signed_bits = GetSignedBits(fields, signs);
    const Value signed_bits = SelectBits(any_signed_bits, zero, gamma);
    const Value packed_border =
        GetPackedBorder(fields, signs, border_color, force_alpha, border.color, gamma);
    return {gamma, border.color, border.full, signed_bits, packed_border};
  }

  static constexpr LevelBlendRule GetLevelRule(TextureDecodeClass decode_class) {
    switch (decode_class) {
      case TextureDecodeClass::kFixed24:
      case TextureDecodeClass::kFixed32:
      case TextureDecodeClass::kExpand:
        return LevelBlendRule::kWord;
      case TextureDecodeClass::kFloat16:
      case TextureDecodeClass::kFloat32:
      case TextureDecodeClass::kDepthFloat:
        return LevelBlendRule::kFloat;
      case TextureDecodeClass::kFixedQuotient:
        return LevelBlendRule::kPacked;
      default:
        return LevelBlendRule::kLane;
    }
  }

  static constexpr TextureDecodeClass GetLevelClass(TextureDecodeClass decode_class) {
    switch (decode_class) {
      case TextureDecodeClass::kDXT3:
      case TextureDecodeClass::kDXT5:
        return TextureDecodeClass::kDXT1;
      case TextureDecodeClass::kDXT5A:
      case TextureDecodeClass::kCTX1:
        return TextureDecodeClass::kDXN;
      default:
        return decode_class;
    }
  }

  std::array<Value, kTapCount> GetChannels(TextureDecodeClass decode_class, const Taps& taps,
                                           std::span<const Value, kTapCount> offsets,
                                           const ChannelField& field) {
    Decoder decoder(e_);
    std::array<Value, kTapCount> channels;
    for (size_t tap = 0; tap < kTapCount; ++tap) {
      channels[tap] =
          Decoder::IsBlockClass(decode_class)
              ? decoder.BlockChannel(decode_class, taps.texels[tap], field, offsets[tap])
              : decoder.Channel(taps.texels[tap], field, offsets[tap]);
    }
    return channels;
  }

  LevelOperands LevelComponent(TextureDecodeClass decode_class, const Taps& taps,
                               std::span<const Value, kTapCount> channels,
                               std::span<const Value, kTapCount> offsets, const ChannelField& field,
                               Value gamma_curve, Value component, const Source& source,
                               const Lanes& lanes, Value number_mode) {
    const Value is_unit_curve =
        IsWith(alu::IntCompare::kEqual, gamma_curve, static_cast<u32>(TextureGammaCurve::kUnit16));
    switch (decode_class) {
      case TextureDecodeClass::kFixed:
      case TextureDecodeClass::kDXT1:
      case TextureDecodeClass::kDXT3:
      case TextureDecodeClass::kDXT5:
      case TextureDecodeClass::kDXT3A: {
        const LevelOperands narrow =
            NarrowLevel(decode_class, taps, channels, field, component, source, lanes, number_mode);
        const LevelOperands wide = WideLevel(decode_class, taps, channels, field, is_unit_curve,
                                             component, source, lanes, number_mode);
        const Value is_wide = IsWide(decode_class, field, is_unit_curve);
        return SelectLevel(is_wide, wide, narrow, narrow.is_signed);
      }
      case TextureDecodeClass::kVideo: {
        return NarrowLevel(decode_class, taps, channels, field, component, source, lanes,
                           number_mode);
      }
      case TextureDecodeClass::kDXN:
      case TextureDecodeClass::kDXT5A:
      case TextureDecodeClass::kCTX1:
      case TextureDecodeClass::kFixed16:
      case TextureDecodeClass::kMPEG: {
        return WideLevel(decode_class, taps, channels, field, is_unit_curve, component, source,
                         lanes, number_mode);
      }
      case TextureDecodeClass::kFixed24:
      case TextureDecodeClass::kFixed32:
      case TextureDecodeClass::kExpand: {
        std::array<Value, kTapCount> words = GetFixedWords(decode_class, taps, offsets, field,
                                                           is_unit_curve, component, source, lanes);
        const Value zero = e_.Constant(0);
        const Value top_bit = e_.Constant(UINT32_C(0x80000000));
        const Value is_biased = IsWith(alu::IntCompare::kEqual, source.sign, 2);
        const Value bias = e_.Select(is_biased, top_bit, zero);
        for (size_t tap = 0; tap < kTapCount; ++tap) {
          words[tap] = e_.Int(alu::IntOp::kXor, words[tap], bias);
        }
        const Value is_signed = HasSign(source.sign);
        const Value blended = e_.Constant(kWordBlendedBits);
        const Value single = e_.Constant(0xCCC4);
        const LaneBits<Value> bits = {blended, single};
        return {words, is_signed, bits};
      }
      case TextureDecodeClass::kFixedQuotient: {
        const std::array<Value, kTapCount> words = GetPackedWords(taps, lanes);
        const LevelOperands by_byte = GetPackedBytes(words, source);
        const Value blended = e_.Constant(kWordBlendedBits);
        const LevelOperands by_word = FloatLevel(words, 0, blended);
        const Value is_x_gamma = IsXGamma(lanes);
        const Value is_signed = e_.Logical(alu::BoolOp::kAnd, is_x_gamma, by_byte.is_signed);
        return SelectLevel(is_x_gamma, by_byte, by_word, is_signed);
      }
      case TextureDecodeClass::kFloat16: {
        const std::array<Value, kTapCount> halves = GetFloatBits(
            decode_class, taps, offsets, field, is_unit_curve, component, source, lanes);
        const Value blended = GetPairBits(kWordBlendedBits, component);
        return FloatLevel(halves, 16, blended);
      }
      case TextureDecodeClass::kFloat32:
      case TextureDecodeClass::kDepthFloat: {
        const std::array<Value, kTapCount> words = GetFloatBits(
            decode_class, taps, offsets, field, is_unit_curve, component, source, lanes);
        const Value blended = e_.Constant(kWordBlendedBits);
        return FloatLevel(words, 0, blended);
      }
    }
    const Value zero = e_.Constant(0);
    const std::array<Value, kTapCount> words = {};
    const LaneBits<Value> bits = {zero, zero};
    return {words, zero, bits};
  }

  Value LevelResult(LevelBlendRule rule, Value decode_class, std::span<const Value, 4> bytes,
                    const ChannelField& field, Value gamma_curve, const Source& source,
                    const Lanes& lanes, Value is_blended, Value number_mode) {
    switch (rule) {
      case LevelBlendRule::kLane:
        return LaneResult(decode_class, bytes, field, gamma_curve, source, number_mode);
      case LevelBlendRule::kWord:
        return FixedWordResult(decode_class, bytes, source, is_blended, number_mode);
      case LevelBlendRule::kFloat: {
        const Value word = GetWord(bytes);
        const Value half = With(alu::IntOp::kShiftRight, word, 16);
        const Value half_value = DecodeFloat(TextureDecodeClass::kFloat16, half);
        const Value depth_value = DecodeFloat(TextureDecodeClass::kDepthFloat, word);
        const Value is_half = IsClass(decode_class, TextureDecodeClass::kFloat16);
        const Value is_depth = IsClass(decode_class, TextureDecodeClass::kDepthFloat);
        const Value depth_or_word = e_.Select(is_depth, depth_value, word);
        return e_.Select(is_half, half_value, depth_or_word);
      }
      case LevelBlendRule::kPacked: {
        const Value blend = With(alu::IntOp::kSignedShiftRight, bytes[3], 4);
        const Value lane_bits = e_.Constant(8);
        const Value by_byte = PackedBytesResult(blend, lane_bits, field.width, source, number_mode);
        const Value word = GetWord(bytes);
        const Value code = PackedCode(word, field, source.sign, number_mode);
        const Value is_x_gamma = IsXGamma(lanes);
        return e_.Select(is_x_gamma, by_byte, code);
      }
    }
    return e_.Constant(0);
  }

 private:
  using BlendEmitter =
      std::conditional_t<std::is_void_v<Blends>, LaneBlendCodeEmitter<Emitter, Gamma>, Blends>;

  static constexpr u32 kWeightBits = 12;
  static constexpr u32 kUnitExponentBase = 127 - 1;
  static constexpr u32 kWordBlendedBits = 0xCC84;

  Value With(alu::IntOp op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Int(op, a, constant);
  }

  Value IsWith(alu::IntCompare op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Compare(op, a, constant);
  }

  Value IsClass(Value decode_class, TextureDecodeClass expected) {
    return IsWith(alu::IntCompare::kEqual, decode_class, static_cast<u32>(expected));
  }

  Value HasSign(Value sign) {
    const Value is_signed = IsWith(alu::IntCompare::kEqual, sign, 1);
    const Value is_biased = IsWith(alu::IntCompare::kEqual, sign, 2);
    return e_.Logical(alu::BoolOp::kOr, is_signed, is_biased);
  }

  Value SelectBits(Value a, Value b, Value mask) {
    const Value difference = e_.Int(alu::IntOp::kXor, a, b);
    const Value taken = e_.Int(alu::IntOp::kAnd, difference, mask);
    return e_.Int(alu::IntOp::kXor, a, taken);
  }

  Value GetByte(Value word, Value index) {
    const Value shift = With(alu::IntOp::kShiftLeft, index, 3);
    const Value at_0 = e_.Int(alu::IntOp::kShiftRight, word, shift);
    return With(alu::IntOp::kAnd, at_0, 0xFF);
  }

  Value GetPair(Value word, Value component) {
    const Value odd = With(alu::IntOp::kAnd, component, 1);
    const Value shift = With(alu::IntOp::kShiftLeft, odd, 4);
    const Value at_0 = e_.Int(alu::IntOp::kShiftRight, word, shift);
    return With(alu::IntOp::kAnd, at_0, 0xFFFF);
  }

  Value IsSameField(const ChannelField& a, const ChannelField& b) {
    const Value is_same_word = e_.Compare(alu::IntCompare::kEqual, a.word, b.word);
    const Value is_same_offset = e_.Compare(alu::IntCompare::kEqual, a.offset, b.offset);
    return e_.Logical(alu::BoolOp::kAnd, is_same_word, is_same_offset);
  }

  void SelectBorder(const Taps& taps, Value border_operand,
                    std::array<Value, kTapCount>& operands) {
    for (size_t tap = 0; tap < kTapCount; ++tap) {
      operands[tap] = e_.Select(taps.is_border[tap], border_operand, operands[tap]);
    }
  }

  Value IsWide(TextureDecodeClass decode_class, const ChannelField& field, Value is_unit_curve) {
    if (decode_class != TextureDecodeClass::kFixed) {
      return is_unit_curve;
    }
    const Value has_wide_grid = IsWith(alu::IntCompare::kGreater, field.grid, 8);
    return e_.Logical(alu::BoolOp::kOr, has_wide_grid, is_unit_curve);
  }

  Value GetBorderCode(Value full, u32 top, const Source& source, const Lanes& lanes) {
    const Value is_signed = IsWith(alu::IntCompare::kEqual, source.sign, 1);
    const Value is_biased = IsWith(alu::IntCompare::kEqual, source.sign, 2);
    const Value own = GetByte(lanes.border, source.index);
    const Value scale = e_.Constant(top >> 7);
    const Value own_code = e_.MultiplyLow(own, scale);
    const Value zero = e_.Constant(0);
    const Value top_code = e_.Constant(top);
    const Value biased_or_own = e_.Select(is_biased, top_code, own_code);
    const Value code = e_.Select(is_signed, zero, biased_or_own);
    const Value highest_signed = e_.Constant(top - 1);
    const Value highest_unsigned = e_.Constant(top | (top - 1));
    const Value highest = e_.Select(is_signed, highest_signed, highest_unsigned);
    return SelectBits(code, highest, full);
  }

  Value GetLinearBorder(Value word, const Lanes& lanes) {
    const Value odd = With(alu::IntOp::kAnd, word, 1);
    const Value is_odd = IsWith(alu::IntCompare::kNotEqual, odd, 0);
    const Value third_at_1 = With(alu::IntOp::kShiftRight, lanes.border, 8);
    const Value third = With(alu::IntOp::kAnd, third_at_1, 0xFF00);
    const Value joined = e_.Int(alu::IntOp::kOr, lanes.border, third);
    return e_.Select(is_odd, joined, lanes.border);
  }

  Value GetNarrowBorder(Value width, Value component, Value sign, const Lanes& lanes,
                        Value number_mode) {
    const Value border = GetByte(lanes.border, component);
    const Value is_full = IsWith(alu::IntCompare::kEqual, border, 255);
    const Value highest_signed = e_.Constant(127);
    const Value highest = e_.Constant(255);
    const Value middle = e_.Constant(128);
    const Value zero = e_.Constant(0);
    const Value signed_border = e_.Select(is_full, highest_signed, zero);
    const Value biased_border = e_.Select(is_full, highest, middle);
    const Value is_signed = IsWith(alu::IntCompare::kEqual, sign, 1);
    const Value is_biased = IsWith(alu::IntCompare::kEqual, sign, 2);
    const Value biased_or_border = e_.Select(is_biased, biased_border, border);
    const Value border_byte = e_.Select(is_signed, signed_border, biased_or_border);
    const Value eight = e_.Constant(8);
    const Value distance = e_.Int(alu::IntOp::kSubtract, eight, width);
    const Value count = With(alu::IntOp::kMin, distance, 31);
    const Value border_channel = e_.Int(alu::IntOp::kShiftRight, border_byte, count);
    const Value border_code =
        BlendEmitter(e_).Lane8Operand(border_channel, width, sign, number_mode);
    const Value is_gamma = IsWith(alu::IntCompare::kEqual, sign, 3);
    return e_.Select(is_gamma, border, border_code);
  }

  std::array<Value, kTapCount> GetNarrowOperands(TextureDecodeClass decode_class, const Taps& taps,
                                                 std::span<const Value, kTapCount> channels,
                                                 const ChannelField& field, Value component,
                                                 const Source& source, const Lanes& lanes,
                                                 Value number_mode) {
    BlendEmitter blends(e_);
    const Value is_gamma = IsWith(alu::IntCompare::kEqual, source.sign, 3);
    const Value zero = e_.Constant(0);
    std::array<Value, kTapCount> operands;
    for (size_t tap = 0; tap < kTapCount; ++tap) {
      operands[tap] = blends.Lane8Operand(channels[tap], field.width, source.sign, number_mode);
    }
    if (decode_class == TextureDecodeClass::kDXT3A) {
      for (size_t tap = 0; tap < kTapCount; ++tap) {
        const Value bit_value = With(alu::IntOp::kShiftLeft, channels[tap], 6);
        operands[tap] = e_.Select(is_gamma, bit_value, operands[tap]);
      }
    }
    Value border = GetNarrowBorder(field.width, component, source.sign, lanes, number_mode);
    if (decode_class == TextureDecodeClass::kDXT3A) {
      border = e_.Select(is_gamma, zero, border);
    }
    SelectBorder(taps, border, operands);
    return operands;
  }

  Value IsGammaFraction(const Source& source, Value number_mode) {
    const Value is_gamma = IsWith(alu::IntCompare::kEqual, source.sign, 3);
    const Value is_fraction = IsWith(alu::IntCompare::kEqual, number_mode, 0);
    return e_.Logical(alu::BoolOp::kAnd, is_gamma, is_fraction);
  }

  LaneBits<Value> GetNarrowBits(Value lane) {
    const Value offset = With(alu::IntOp::kShiftLeft, lane, 2);
    const Value blended_bits = e_.Constant(kWordBlendedBits);
    const Value blended_at_0 = e_.Int(alu::IntOp::kShiftRight, blended_bits, offset);
    const Value blended = With(alu::IntOp::kShiftLeft, blended_at_0, 12);
    const Value single_bits = e_.Constant(0x8884);
    const Value single_at_0 = e_.Int(alu::IntOp::kShiftRight, single_bits, offset);
    const Value single = With(alu::IntOp::kShiftLeft, single_at_0, 12);
    return {blended, single};
  }

  Value GetPairBits(u32 bits, Value component) {
    const Value lanes = e_.Constant(bits);
    const Value odd = With(alu::IntOp::kAnd, component, 1);
    const Value offset = With(alu::IntOp::kShiftLeft, odd, 3);
    const Value pair = e_.Int(alu::IntOp::kShiftRight, lanes, offset);
    return With(alu::IntOp::kShiftLeft, pair, 8);
  }

  LevelOperands AtTop(std::span<const Value, kTapCount> operands, u32 shift, Value sign,
                      const LaneBits<Value>& bits) {
    std::array<Value, kTapCount> words;
    for (size_t tap = 0; tap < kTapCount; ++tap) {
      words[tap] = With(alu::IntOp::kShiftLeft, operands[tap], shift);
    }
    const Value is_signed = HasSign(sign);
    return {words, is_signed, bits};
  }

  LevelOperands FloatLevel(std::span<const Value, kTapCount> operands, u32 shift, Value blended) {
    const Value zero = e_.Constant(0);
    const LaneBits<Value> bits = {blended, zero};
    return AtTop(operands, shift, zero, bits);
  }

  LevelOperands SelectLevel(Value condition, const LevelOperands& if_true,
                            const LevelOperands& if_false, Value is_signed) {
    std::array<Value, kTapCount> words;
    for (size_t tap = 0; tap < kTapCount; ++tap) {
      words[tap] = e_.Select(condition, if_true.words[tap], if_false.words[tap]);
    }
    const Value blended = e_.Select(condition, if_true.bits.blended, if_false.bits.blended);
    const Value single = e_.Select(condition, if_true.bits.single, if_false.bits.single);
    const LaneBits<Value> bits = {blended, single};
    return {words, is_signed, bits};
  }

  LevelOperands NarrowLevel(TextureDecodeClass decode_class, const Taps& taps,
                            std::span<const Value, kTapCount> channels, const ChannelField& field,
                            Value component, const Source& source, const Lanes& lanes,
                            Value number_mode) {
    const std::array<Value, kTapCount> operands = GetNarrowOperands(
        decode_class, taps, channels, field, component, source, lanes, number_mode);
    return AtTop(operands, 24, source.sign, GetNarrowBits(component));
  }

  Value LaneResult(Value decode_class, std::span<const Value, 4> bytes, const ChannelField& field,
                   Value gamma_curve, const Source& source, Value number_mode) {
    BlendEmitter blends(e_);
    const Value lane_bits = e_.Constant(8);
    const Value is_fixed = IsClass(decode_class, TextureDecodeClass::kFixed);
    const Value is_fixed_16 = IsClass(decode_class, TextureDecodeClass::kFixed16);
    const Value is_mpeg = IsClass(decode_class, TextureDecodeClass::kMPEG);
    const Value is_word = e_.Logical(alu::BoolOp::kOr, is_fixed_16, is_mpeg);
    const Value byte_width = e_.Constant(8);
    const Value narrow_width = e_.Select(is_word, byte_width, field.width);
    const Value blend = With(alu::IntOp::kSignedShiftRight, bytes[3], kWeightBits - 8);
    const Value any_narrow =
        blends.Lane8Result(blend, lane_bits, narrow_width, source.sign, number_mode);
    const Value is_bits = IsClass(decode_class, TextureDecodeClass::kDXT3A);
    const Value is_gamma_fraction = IsGammaFraction(source, number_mode);
    const Value is_zero = e_.Logical(alu::BoolOp::kAnd, is_bits, is_gamma_fraction);
    const Value zero = e_.Constant(0);
    const Value narrow = e_.Select(is_zero, zero, any_narrow);

    const Value word_width = e_.Constant(16);
    const Value byte_or_word = e_.Select(is_word, word_width, byte_width);
    const Value width = e_.Select(is_fixed, field.width, byte_or_word);
    const Value high = With(alu::IntOp::kShiftLeft, bytes[3], 8);
    const Value sum = e_.Int(alu::IntOp::kAdd, high, bytes[2]);
    const Value wide = blends.Lane16Result(sum, lane_bits, width, source.sign, number_mode);

    const Value is_dxn = IsClass(decode_class, TextureDecodeClass::kDXN);
    const Value is_dxt5a = IsClass(decode_class, TextureDecodeClass::kDXT5A);
    const Value is_ctx1 = IsClass(decode_class, TextureDecodeClass::kCTX1);
    const Value is_dxt5a_or_ctx1 = e_.Logical(alu::BoolOp::kOr, is_dxt5a, is_ctx1);
    const Value is_interpolated = e_.Logical(alu::BoolOp::kOr, is_dxn, is_dxt5a_or_ctx1);
    const Value is_wide_class = e_.Logical(alu::BoolOp::kOr, is_word, is_interpolated);
    const Value is_unit_curve =
        IsWith(alu::IntCompare::kEqual, gamma_curve, static_cast<u32>(TextureGammaCurve::kUnit16));
    const Value has_wide_grid = IsWith(alu::IntCompare::kGreater, field.grid, 8);
    const Value is_wide_fixed = e_.Logical(alu::BoolOp::kAnd, is_fixed, has_wide_grid);
    const Value is_wide_format = e_.Logical(alu::BoolOp::kOr, is_unit_curve, is_wide_fixed);
    const Value is_wide = e_.Logical(alu::BoolOp::kOr, is_wide_class, is_wide_format);
    return e_.Select(is_wide, wide, narrow);
  }

  Value GetWideWidth(TextureDecodeClass decode_class, const ChannelField& field) {
    switch (decode_class) {
      case TextureDecodeClass::kFixed:
        return field.width;
      case TextureDecodeClass::kFixed16:
      case TextureDecodeClass::kMPEG:
        return e_.Constant(16);
      default:
        return e_.Constant(8);
    }
  }

  std::array<Value, kTapCount> GetWideOperands(TextureDecodeClass decode_class, const Taps& taps,
                                               std::span<const Value, kTapCount> channels,
                                               const ChannelField& field, Value is_unit_curve,
                                               Value component, const Source& source,
                                               const Lanes& lanes, Value number_mode) {
    const std::array<Value, kTapCount> codes =
        GetWideCodes(decode_class, taps, channels, field, is_unit_curve, component, source, lanes);
    const Value width = GetWideWidth(decode_class, field);
    BlendEmitter blends(e_);
    std::array<Value, kTapCount> operands;
    for (size_t tap = 0; tap < kTapCount; ++tap) {
      operands[tap] = blends.Lane16Operand(codes[tap], width, source.sign, number_mode);
    }
    return operands;
  }

  LevelOperands WideLevel(TextureDecodeClass decode_class, const Taps& taps,
                          std::span<const Value, kTapCount> channels, const ChannelField& field,
                          Value is_unit_curve, Value component, const Source& source,
                          const Lanes& lanes, Value number_mode) {
    const std::array<Value, kTapCount> operands = GetWideOperands(
        decode_class, taps, channels, field, is_unit_curve, component, source, lanes, number_mode);
    const Value blended = GetPairBits(kWordBlendedBits, component);
    const Value single = GetPairBits(0xB884, component);
    const LaneBits<Value> bits = {blended, single};
    return AtTop(operands, 16, source.sign, bits);
  }

  std::array<Value, kTapCount> GetWideCodes(TextureDecodeClass decode_class, const Taps& taps,
                                            std::span<const Value, kTapCount> channels,
                                            const ChannelField& field, Value is_unit_curve,
                                            Value component, const Source& source,
                                            const Lanes& lanes) {
    switch (decode_class) {
      case TextureDecodeClass::kFixed:
        return GetFixedCodes(taps, channels, field, is_unit_curve, component, source, lanes);
      case TextureDecodeClass::kFixed16:
        return GetFixed16Codes(taps, channels, field.word, is_unit_curve, component, source, lanes);
      case TextureDecodeClass::kMPEG:
        return GetMPEGCodes(taps, channels, field.word, component, source, lanes);
      case TextureDecodeClass::kDXN:
      case TextureDecodeClass::kDXT5A:
      case TextureDecodeClass::kCTX1:
        return GetByteCodes(taps, channels, 3, component, source, lanes);
      default:
        return GetByteCodes(taps, channels, 8, component, source, lanes);
    }
  }

  std::array<Value, kTapCount> GetByteCodes(const Taps& taps,
                                            std::span<const Value, kTapCount> values, u32 shift,
                                            Value component, const Source& source,
                                            const Lanes& lanes) {
    Gamma gamma(e_);
    const Value is_gamma = IsWith(alu::IntCompare::kEqual, source.sign, 3);
    std::array<Value, kTapCount> codes;
    for (size_t tap = 0; tap < kTapCount; ++tap) {
      const Value code = With(alu::IntOp::kShiftLeft, values[tap], shift);
      const Value unit = gamma.Unit(code);
      const Value linear = With(alu::IntOp::kShiftLeft, unit, 4);
      codes[tap] = e_.Select(is_gamma, linear, code);
    }
    const Value full = GetPair(lanes.full_border, component);
    const Value border_code = GetBorderCode(full, 0x8000, source, lanes);
    const Value border = With(alu::IntOp::kAnd, border_code, 0xFF00);
    SelectBorder(taps, border, codes);
    return codes;
  }

  Value CurvePair(Value code, Value component, const Lanes& lanes) {
    const Value curved = Gamma(e_).Bytes(code);
    const Value gamma_pair = GetPair(lanes.gamma, component);
    return SelectBits(code, curved, gamma_pair);
  }

  std::array<Value, kTapCount> GetFixedCodes(const Taps& taps,
                                             std::span<const Value, kTapCount> channels,
                                             const ChannelField& field, Value is_unit_curve,
                                             Value component, const Source& source,
                                             const Lanes& lanes) {
    Gamma gamma(e_);
    Decoder decoder(e_);
    const Value is_gamma = IsWith(alu::IntCompare::kEqual, source.sign, 3);
    const Value is_unit_gamma = e_.Logical(alu::BoolOp::kAnd, is_gamma, is_unit_curve);
    const Value sixteen = e_.Constant(16);
    const Value shift = e_.Int(alu::IntOp::kSubtract, sixteen, field.width);
    std::array<Value, kTapCount> codes;
    for (size_t tap = 0; tap < kTapCount; ++tap) {
      const Value code = e_.Int(alu::IntOp::kShiftLeft, channels[tap], shift);
      const Value curved = CurvePair(code, component, lanes);
      const Value unit_code = decoder.GetGammaUnit(channels[tap], field.width);
      const Value unit = gamma.Unit(unit_code);
      const Value linear = With(alu::IntOp::kShiftLeft, unit, 4);
      const Value byte_or_code = e_.Select(is_unit_curve, code, curved);
      codes[tap] = e_.Select(is_unit_gamma, linear, byte_or_code);
    }
    const Value full = GetPair(lanes.full_border, component);
    const Value border_code = GetBorderCode(full, 0x8000, source, lanes);
    const Value border_channel = e_.Int(alu::IntOp::kShiftRight, border_code, shift);
    const Value channel_border = e_.Int(alu::IntOp::kShiftLeft, border_channel, shift);
    const Value two_bit_scale = e_.Constant(340 << 6);
    const Value two_bit_border = e_.MultiplyLow(border_channel, two_bit_scale);
    const Value is_two_bits = IsWith(alu::IntCompare::kEqual, field.width, 2);
    const Value byte_border = With(alu::IntOp::kAnd, border_code, 0xFF00);
    const Value linear_border = e_.Select(is_two_bits, two_bit_border, byte_border);
    const Value border = e_.Select(is_gamma, linear_border, channel_border);
    SelectBorder(taps, border, codes);
    return codes;
  }

  std::array<Value, kTapCount> GetFixed16Codes(const Taps& taps,
                                               std::span<const Value, kTapCount> channels,
                                               Value word, Value is_unit_curve, Value component,
                                               const Source& source, const Lanes& lanes) {
    Gamma gamma(e_);
    const Value is_gamma = IsWith(alu::IntCompare::kEqual, source.sign, 3);
    std::array<Value, kTapCount> codes;
    for (size_t tap = 0; tap < kTapCount; ++tap) {
      const Value unit = gamma.Unit(channels[tap]);
      const Value linear = With(alu::IntOp::kShiftLeft, unit, 4);
      const Value unit_value = e_.Select(is_gamma, linear, channels[tap]);
      const Value byte_value = CurvePair(channels[tap], component, lanes);
      codes[tap] = e_.Select(is_unit_curve, unit_value, byte_value);
    }
    const Value full = GetPair(lanes.full_border, component);
    const Value border_code = GetBorderCode(full, 0x8000, source, lanes);
    const Value linear_border = GetLinearBorder(word, lanes);
    const Value color = GetPair(linear_border, component);
    const Value border = e_.Select(is_gamma, color, border_code);
    SelectBorder(taps, border, codes);
    return codes;
  }

  std::array<Value, kTapCount> GetMPEGCodes(const Taps& taps,
                                            std::span<const Value, kTapCount> channels, Value word,
                                            Value component, const Source& source,
                                            const Lanes& lanes) {
    TextureVideoCodeEmitter<Emitter> video(e_);
    const Value has_gamma = IsWith(alu::IntCompare::kNotEqual, lanes.gamma, 0);
    std::array<Value, kTapCount> codes;
    for (size_t tap = 0; tap < kTapCount; ++tap) {
      const Value clamped = video.ClampMPEG(channels[tap]);
      const Value bytes = video.GammaBytesMPEG(channels[tap]);
      codes[tap] = e_.Select(has_gamma, bytes, clamped);
    }
    const Value is_biased = IsWith(alu::IntCompare::kEqual, source.sign, 2);
    const Value is_gamma = IsWith(alu::IntCompare::kEqual, source.sign, 3);
    const Value middle = e_.Constant(0x8000);
    const Value zero = e_.Constant(0);
    const Value bias = e_.Select(is_biased, middle, zero);
    const Value full = GetPair(lanes.full_border, component);
    const Value one = With(alu::IntOp::kAnd, full, 0xFF);
    const Value code_border = e_.Int(alu::IntOp::kOr, one, bias);
    const Value linear_border = GetLinearBorder(word, lanes);
    const Value color = GetPair(linear_border, component);
    const Value border = e_.Select(is_gamma, color, code_border);
    SelectBorder(taps, border, codes);
    return codes;
  }

  Value CurveWord(Value word, Value is_unit_curve, Value component, const Lanes& lanes) {
    Gamma gamma(e_);
    const Value bytes = gamma.Bytes(word);
    const Value by_byte = SelectBits(word, bytes, lanes.gamma);
    const Value units = gamma.Units(word);
    const Value gamma_pair = GetPair(lanes.gamma, component);
    const Value low_bit = With(alu::IntOp::kAnd, gamma_pair, 1);
    const Value high_at_0 = With(alu::IntOp::kShiftRight, gamma_pair, 15);
    const Value low_mask = e_.Constant(0xFFFF);
    const Value high_mask = e_.Constant(UINT32_C(0xFFFF0000));
    const Value low_half = e_.MultiplyLow(low_bit, low_mask);
    const Value high_half = e_.MultiplyLow(high_at_0, high_mask);
    const Value halves = e_.Int(alu::IntOp::kOr, low_half, high_half);
    const Value by_half = SelectBits(word, units, halves);
    return e_.Select(is_unit_curve, by_half, by_byte);
  }

  Value GetFixedWidth(TextureDecodeClass decode_class) {
    return e_.Constant(decode_class == TextureDecodeClass::kFixed24 ? 24 : 32);
  }

  static constexpr u32 GetChannelIntegerBits(TextureDecodeClass decode_class) {
    if (decode_class == TextureDecodeClass::kFixed24) {
      return 8;
    }
    return decode_class == TextureDecodeClass::kExpand ? 16 : 0;
  }

  Value GetIntegerBits(Value channel_bits, const Source& source) {
    const Value linear_bits = e_.Constant(24);
    const Value is_gamma = IsWith(alu::IntCompare::kEqual, source.scale_sign, 3);
    return e_.Select(is_gamma, linear_bits, channel_bits);
  }

  std::array<Value, kTapCount> GetFixedWords(TextureDecodeClass decode_class, const Taps& taps,
                                             std::span<const Value, kTapCount> offsets,
                                             const ChannelField& field, Value is_unit_curve,
                                             Value component, const Source& source,
                                             const Lanes& lanes) {
    if (decode_class == TextureDecodeClass::kExpand) {
      const std::array<Value, kTapCount> channels = GetChannels(decode_class, taps, offsets, field);
      return GetExpandWords(taps, channels, component, source, lanes);
    }
    Decoder decoder(e_);
    const bool is_32_bits = decode_class == TextureDecodeClass::kFixed32;
    std::array<Value, kTapCount> operands;
    for (size_t tap = 0; tap < kTapCount; ++tap) {
      Value code;
      if (is_32_bits) {
        code = decoder.Word(taps.texels[tap], field.word);
      } else {
        const Value channel = decoder.Channel(taps.texels[tap], field, offsets[tap]);
        code = With(alu::IntOp::kShiftLeft, channel, 8);
      }
      operands[tap] = CurveWord(code, is_unit_curve, component, lanes);
    }
    const Value is_gamma = IsWith(alu::IntCompare::kEqual, source.sign, 3);
    const Value any_code = GetBorderCode(lanes.full_border, UINT32_C(0x80000000), source, lanes);
    const Value border_code =
        is_32_bits ? any_code : With(alu::IntOp::kAnd, any_code, UINT32_C(0xFFFFFF00));
    const Value linear_border = GetLinearBorder(field.word, lanes);
    const Value border = e_.Select(is_gamma, linear_border, border_code);
    SelectBorder(taps, border, operands);
    return operands;
  }

  Value FixedWordResult(Value decode_class, std::span<const Value, 4> bytes, const Source& source,
                        Value is_blended, Value number_mode) {
    const Value third = With(alu::IntOp::kShiftLeft, bytes[3], 24 - kWeightBits);
    const Value second = With(alu::IntOp::kShiftLeft, bytes[2], 16 - kWeightBits);
    const Value first = With(alu::IntOp::kShiftRight, bytes[1], kWeightBits - 8);
    const Value high_two = e_.Int(alu::IntOp::kAdd, third, second);
    const Value high = e_.Int(alu::IntOp::kAdd, high_two, first);
    const Value rest_at_0 = With(alu::IntOp::kAnd, bytes[1], 15);
    const Value any_rest = With(alu::IntOp::kShiftLeft, rest_at_0, 8);
    const Value zero = e_.Constant(0);
    const Value rest = e_.Select(is_blended, any_rest, zero);
    const Value low = e_.Int(alu::IntOp::kAdd, bytes[0], rest);
    const Value low_whole = With(alu::IntOp::kShiftRight, low, kWeightBits);
    const Value whole = e_.Int(alu::IntOp::kAdd, high, low_whole);
    const Value low_cut = With(alu::IntOp::kShiftRight, low, kWeightBits - 4);
    const Value sixteenths = With(alu::IntOp::kAnd, low_cut, 15);
    const Value is_24_bits = IsClass(decode_class, TextureDecodeClass::kFixed24);
    const Value is_expand = IsClass(decode_class, TextureDecodeClass::kExpand);
    const Value width_24 = GetFixedWidth(TextureDecodeClass::kFixed24);
    const Value width_32 = GetFixedWidth(TextureDecodeClass::kFixed32);
    const Value width = e_.Select(is_24_bits, width_24, width_32);
    const Value bits_24 = e_.Constant(GetChannelIntegerBits(TextureDecodeClass::kFixed24));
    const Value bits_expand = e_.Constant(GetChannelIntegerBits(TextureDecodeClass::kExpand));
    const Value expand_or_zero = e_.Select(is_expand, bits_expand, zero);
    const Value channel_bits = e_.Select(is_24_bits, bits_24, expand_or_zero);
    const Value integer_bits = GetIntegerBits(channel_bits, source);
    return BlendEmitter(e_).Lane32Result(whole, sixteenths, width, source.sign, integer_bits,
                                         number_mode);
  }

  Value ExpandGamma(Value channel, const Source& source, const Lanes& lanes) {
    const Value high_byte = With(alu::IntOp::kAnd, channel, 0xFF00);
    const Value fixed_point = Decoder(e_).ExpandToFixed(high_byte);
    const Value third = With(alu::IntOp::kAnd, fixed_point, UINT32_C(0xFF000000));
    const Value first_at_2 = With(alu::IntOp::kShiftLeft, fixed_point, 8);
    const Value first = With(alu::IntOp::kAnd, first_at_2, 0xFF0000);
    const Value high_half = e_.Int(alu::IntOp::kOr, third, first);
    const Value low_half = With(alu::IntOp::kShiftRight, high_half, 16);
    const Value both_halves = e_.Int(alu::IntOp::kOr, high_half, low_half);
    const Value word = e_.Select(source.is_single, both_halves, high_half);

    const Value top_at_0 = With(alu::IntOp::kShiftRight, word, 7);
    const Value top = With(alu::IntOp::kAnd, top_at_0, 0x01010101);
    const Value second_at_0 = With(alu::IntOp::kShiftRight, word, 6);
    const Value second = With(alu::IntOp::kAnd, second_at_0, 0x01010101);
    const Value no_top = With(alu::IntOp::kXor, top, 0x01010101);
    const Value second_only = e_.Int(alu::IntOp::kAnd, second, no_top);
    const Value full_scale = e_.Constant(255);
    const Value full = e_.MultiplyLow(top, full_scale);
    const Value lower_scale = e_.Constant(27);
    const Value lower = e_.MultiplyLow(second_only, lower_scale);
    const Value curved = e_.Int(alu::IntOp::kOr, full, lower);

    return SelectBits(word, curved, lanes.gamma);
  }

  std::array<Value, kTapCount> GetExpandWords(const Taps& taps,
                                              std::span<const Value, kTapCount> channels,
                                              Value component, const Source& source,
                                              const Lanes& lanes) {
    Decoder decoder(e_);
    const Value has_gamma = IsWith(alu::IntCompare::kNotEqual, lanes.gamma, 0);
    std::array<Value, kTapCount> operands;
    for (size_t tap = 0; tap < kTapCount; ++tap) {
      const Value fixed_point = decoder.ExpandToFixed(channels[tap]);
      const Value curved = ExpandGamma(channels[tap], source, lanes);
      operands[tap] = e_.Select(has_gamma, curved, fixed_point);
    }
    const Value is_signed = IsWith(alu::IntCompare::kEqual, source.sign, 1);
    const Value signed_one = e_.Constant(0x10000);
    const Value unsigned_one = e_.Constant(UINT32_C(0x80010000));
    const Value one = e_.Select(is_signed, signed_one, unsigned_one);
    const Value value = e_.Int(alu::IntOp::kAnd, lanes.full_border, one);
    const Value is_biased = IsWith(alu::IntCompare::kEqual, source.sign, 2);
    const Value middle = e_.Constant(UINT32_C(0x80000000));
    const Value zero = e_.Constant(0);
    const Value bias = e_.Select(is_biased, middle, zero);
    const Value border_code = e_.Int(alu::IntOp::kOr, value, bias);
    const Value index = e_.Select(source.is_single, zero, component);
    const Value linear_border = GetLinearBorder(index, lanes);
    const Value is_gamma = IsWith(alu::IntCompare::kEqual, source.sign, 3);
    const Value border = e_.Select(is_gamma, linear_border, border_code);
    SelectBorder(taps, border, operands);
    return operands;
  }

  Value HasFourthChannel(std::span<const ChannelField, 4> fields) {
    return IsWith(alu::IntCompare::kEqual, fields[3].width, 2);
  }

  Value GetTopBit(const ChannelField& field) {
    const Value one = e_.Constant(1);
    const Value past = e_.Int(alu::IntOp::kAdd, field.offset, field.width);
    const Value position = With(alu::IntOp::kSubtract, past, 1);
    return e_.Int(alu::IntOp::kShiftLeft, one, position);
  }

  Value GetSignedBits(std::span<const ChannelField, 4> fields, std::span<const Value, 4> signs) {
    const Value zero = e_.Constant(0);
    const Value has_fourth = HasFourthChannel(fields);
    Value bits = zero;
    for (u32 channel = 0; channel < 4; ++channel) {
      Value is_signed = IsWith(alu::IntCompare::kEqual, signs[channel], 1);
      if (channel == 3) {
        is_signed = e_.Logical(alu::BoolOp::kAnd, is_signed, has_fourth);
      }
      const Value top = GetTopBit(fields[channel]);
      const Value top_or_zero = e_.Select(is_signed, top, zero);
      bits = e_.Int(alu::IntOp::kOr, bits, top_or_zero);
    }
    return bits;
  }

  Value GetPackedBorder(std::span<const ChannelField, 4> fields, std::span<const Value, 4> signs,
                        Value border_color, Value force_alpha, Value forced_color,
                        Value gamma_lanes) {
    const Value zero = e_.Constant(0);
    const Value one = e_.Constant(1);
    const Value has_fourth = HasFourthChannel(fields);
    Value word = zero;
    for (u32 channel = 0; channel < 4; ++channel) {
      const ChannelField& field = fields[channel];
      const Value index = e_.Constant(channel);
      const Value byte = GetByte(forced_color, index);
      const Value is_full = IsWith(alu::IntCompare::kEqual, byte, 255);
      const Value past = e_.Int(alu::IntOp::kShiftLeft, one, field.width);
      const Value highest = e_.Int(alu::IntOp::kSubtract, past, one);
      const Value top = With(alu::IntOp::kShiftRight, past, 1);
      const Value raised = e_.Int(alu::IntOp::kShiftLeft, byte, field.width);
      const Value scaled = With(alu::IntOp::kShiftRight, raised, 8);
      const Value is_signed = IsWith(alu::IntCompare::kEqual, signs[channel], 1);
      const Value is_biased = IsWith(alu::IntCompare::kEqual, signs[channel], 2);
      const Value has_sign = e_.Logical(alu::BoolOp::kOr, is_signed, is_biased);
      const Value below_full = e_.Select(has_sign, top, scaled);
      const Value code = e_.Select(is_full, highest, below_full);
      Value placed = e_.Int(alu::IntOp::kShiftLeft, code, field.offset);
      if (channel == 3) {
        placed = e_.Select(has_fourth, placed, zero);
      }
      word = e_.Int(alu::IntOp::kOr, word, placed);
    }
    const BorderBytes<Value> border = EmitBorderBytes(e_, border_color, zero);
    const Value all_bits = e_.Constant(UINT32_C(0xFFFFFFFF));
    const Value with_full = SelectBits(word, all_bits, border.full);
    const Value with_gamma = SelectBits(with_full, border.color, gamma_lanes);
    const Value is_forced = IsWith(alu::IntCompare::kNotEqual, force_alpha, 0);
    const Value alpha_bits = e_.Constant(UINT32_C(0xC0000000));
    const Value alpha_byte = e_.Constant(UINT32_C(0xFF000000));
    const Value channel_bits = e_.Select(has_fourth, alpha_bits, zero);
    const Value has_curve = IsWith(alu::IntCompare::kEqual, signs[3], 3);
    const Value alpha = e_.Select(has_curve, alpha_byte, channel_bits);
    const Value forced_bits = e_.Select(is_forced, alpha, zero);
    return e_.Int(alu::IntOp::kOr, with_gamma, forced_bits);
  }

  Value IsXGamma(const Lanes& lanes) {
    const Value x_lane = With(alu::IntOp::kAnd, lanes.gamma, 0xFF);
    return IsWith(alu::IntCompare::kNotEqual, x_lane, 0);
  }

  std::array<Value, kTapCount> GetPackedWords(const Taps& taps, const Lanes& lanes) {
    Gamma gamma(e_);
    std::array<Value, kTapCount> operands;
    for (size_t tap = 0; tap < kTapCount; ++tap) {
      const Value word = taps.texels[tap][0];
      const Value bytes = gamma.Bytes(word);
      const Value curved = SelectBits(word, bytes, lanes.gamma);
      operands[tap] = e_.Int(alu::IntOp::kXor, curved, lanes.signed_bits);
    }
    SelectBorder(taps, lanes.packed_border, operands);
    return operands;
  }

  LevelOperands GetPackedBytes(std::span<const Value, kTapCount> words, const Source& source) {
    const Value is_signed = HasSign(source.sign);
    const Value top_bit = e_.Constant(UINT32_C(0x80000000));
    const Value zero = e_.Constant(0);
    const Value bias = e_.Select(is_signed, top_bit, zero);
    std::array<Value, kTapCount> operands;
    for (size_t tap = 0; tap < kTapCount; ++tap) {
      const Value byte = GetByte(words[tap], source.index);
      const Value at_top = With(alu::IntOp::kShiftLeft, byte, 24);
      operands[tap] = e_.Int(alu::IntOp::kXor, at_top, bias);
    }
    const LaneBits<Value> bits = GetNarrowBits(source.index);
    return {operands, is_signed, bits};
  }

  Value PackedBytesResult(Value blend, Value lane_bits, Value width, const Source& source,
                          Value number_mode) {
    Decoder decoder(e_);
    const Value is_negative = IsWith(alu::IntCompare::kGreater, blend, 0x7FFFFFFF);
    const Value zero = e_.Constant(0);
    const Value negated = e_.Int(alu::IntOp::kSubtract, zero, blend);
    const Value magnitude = e_.Select(is_negative, negated, blend);

    const Value blend_width = With(alu::IntOp::kAdd, lane_bits, 8);
    const Value code_bits = e_.Int(alu::IntOp::kSubtract, blend_width, width);
    const Value is_gamma = IsWith(alu::IntCompare::kEqual, source.sign, 3);
    const Value integer_bits = e_.Select(is_gamma, lane_bits, code_bits);
    const Value unit_base = e_.Constant(kUnitExponentBase);
    const Value integer_base = e_.Int(alu::IntOp::kSubtract, unit_base, integer_bits);
    const Value integer = decoder.Truncate(magnitude, integer_base);

    const Value has_sign = HasSign(source.sign);
    const Value width_less_one = With(alu::IntOp::kSubtract, width, 1);
    const Value value_bits = e_.Select(has_sign, width_less_one, width);
    const Value one = e_.Constant(1);
    const Value past_highest = e_.Int(alu::IntOp::kShiftLeft, one, value_bits);
    const Value highest = e_.Int(alu::IntOp::kSubtract, past_highest, one);
    const Value any_code = e_.Int(alu::IntOp::kShiftRight, magnitude, code_bits);
    const Value code = e_.Int(alu::IntOp::kMin, any_code, highest);
    const Value fraction = decoder.FixedQuotient(code, value_bits, zero, zero);

    const Value is_integer = IsWith(alu::IntCompare::kNotEqual, number_mode, 0);
    const Value bits = e_.Select(is_integer, integer, fraction);
    const Value sign_bit_value = e_.Constant(UINT32_C(0x80000000));
    const Value sign_bit = e_.Select(is_negative, sign_bit_value, zero);
    return e_.Int(alu::IntOp::kOr, bits, sign_bit);
  }

  Value PackedCode(Value word, const ChannelField& field, Value sign, Value number_mode) {
    Decoder decoder(e_);
    const Value at_0 = e_.Int(alu::IntOp::kShiftRight, word, field.offset);
    const Value one = e_.Constant(1);
    const Value past = e_.Int(alu::IntOp::kShiftLeft, one, field.width);
    const Value mask = With(alu::IntOp::kSubtract, past, 1);
    const Value blended = e_.Int(alu::IntOp::kAnd, at_0, mask);
    const Value top = With(alu::IntOp::kShiftRight, past, 1);
    const Value flipped = e_.Int(alu::IntOp::kXor, blended, top);
    const Value is_signed = IsWith(alu::IntCompare::kEqual, sign, 1);
    const Value code = e_.Select(is_signed, flipped, blended);
    const Value value = decoder.FixedQuotient(code, field.width, sign, number_mode);
    const Value byte_base = e_.Constant(kUnitExponentBase + 8);
    const Value linear_base = e_.Int(alu::IntOp::kSubtract, byte_base, field.width);
    const Value linear = decoder.Truncate(code, linear_base);
    const Value is_gamma = IsWith(alu::IntCompare::kEqual, sign, 3);
    const Value is_integer = IsWith(alu::IntCompare::kNotEqual, number_mode, 0);
    const Value is_gamma_integer = e_.Logical(alu::BoolOp::kAnd, is_gamma, is_integer);
    return e_.Select(is_gamma_integer, linear, value);
  }

  Value GetWord(std::span<const Value, 4> bytes) {
    Value word = With(alu::IntOp::kShiftRight, bytes[0], kWeightBits);
    for (u32 byte = 1; byte < 4; ++byte) {
      const Value whole = With(alu::IntOp::kShiftRight, bytes[byte], kWeightBits);
      const Value placed = With(alu::IntOp::kShiftLeft, whole, byte * 8);
      word = e_.Int(alu::IntOp::kOr, word, placed);
    }
    return word;
  }

  std::array<Value, kTapCount> GetFloatBits(TextureDecodeClass decode_class, const Taps& taps,
                                            std::span<const Value, kTapCount> offsets,
                                            const ChannelField& field, Value is_unit_curve,
                                            Value component, const Source& source,
                                            const Lanes& lanes) {
    Decoder decoder(e_);
    std::array<Value, kTapCount> operands;
    for (size_t tap = 0; tap < kTapCount; ++tap) {
      if (decode_class == TextureDecodeClass::kFloat32) {
        const Value word = decoder.Word(taps.texels[tap], field.word);
        operands[tap] = CurveWord(word, is_unit_curve, component, lanes);
      } else {
        const Value channel = decoder.Channel(taps.texels[tap], field, offsets[tap]);
        operands[tap] = decode_class == TextureDecodeClass::kFloat16
                            ? CurveHalf(channel, is_unit_curve, component, source, lanes)
                            : CurveDepth(channel, lanes);
      }
    }
    const Value is_gamma = IsWith(alu::IntCompare::kEqual, source.sign, 3);
    const Value linear_border = GetLinearBorder(field.word, lanes);
    Value color = linear_border;
    Value full = lanes.full_border;
    u32 one = UINT32_C(0x3F800000);
    if (decode_class == TextureDecodeClass::kFloat16) {
      color = GetPair(linear_border, component);
      full = GetPair(lanes.full_border, component);
      one = 0x3C00;
    } else if (decode_class == TextureDecodeClass::kDepthFloat) {
      one = UINT32_C(0xF0000000);
    }
    const Value one_or_zero = With(alu::IntOp::kAnd, full, one);
    const Value border = e_.Select(is_gamma, color, one_or_zero);
    SelectBorder(taps, border, operands);
    return operands;
  }

  Value CurveHalf(Value channel, Value is_unit_curve, Value component, const Source& source,
                  const Lanes& lanes) {
    const Value is_gamma = IsWith(alu::IntCompare::kEqual, source.sign, 3);
    const Value unit = Gamma(e_).Unit(channel);
    const Value linear = With(alu::IntOp::kShiftLeft, unit, 4);
    const Value unit_value = e_.Select(is_gamma, linear, channel);
    const Value byte_value = CurvePair(channel, component, lanes);
    return e_.Select(is_unit_curve, unit_value, byte_value);
  }

  Value CurveDepth(Value channel, const Lanes& lanes) {
    const Value word = With(alu::IntOp::kShiftLeft, channel, 8);
    const Value bytes = Gamma(e_).Bytes(word);
    return SelectBits(word, bytes, lanes.gamma);
  }

  Value DecodeFloat(TextureDecodeClass decode_class, Value bits) {
    if (decode_class == TextureDecodeClass::kFloat32) {
      return bits;
    }
    if (decode_class == TextureDecodeClass::kFloat16) {
      return float16::DecodeCodeEmitter(e_).Decode(bits);
    }
    const Value channel = With(alu::IntOp::kShiftRight, bits, 8);
    return Decoder(e_).DepthFloat(channel);
  }

  Emitter& e_;
};

}  // namespace rex::gpu::fetch
