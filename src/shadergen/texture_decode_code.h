/**
 * @file        shadergen/texture_decode_code.h
 * @brief       The shader code steps that turn the stored bits of a texel into the result of a
 * Xenos texture fetch.
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <array>
#include <span>

#include <rex/types.h>

#include "xenos/shader/alu_precision_code.h"
#include "xenos/shader/texture_format_row.h"
#include "xenos/shader/vertex_fetch_code.h"

#include "shadergen/texture_block_code.h"

namespace rex::gpu::fetch {

template <typename Emitter>
Emitter::Value EmitTextureSwizzle(Emitter& e,
                                  std::span<const typename Emitter::Value, 4> components,
                                  typename Emitter::Value selector) {
  using Value = Emitter::Value;
  using alu::IntCompare;
  Value result = e.Constant(0);
  const Value one_selector = e.Constant(5);
  const Value is_one = e.Compare(IntCompare::kEqual, selector, one_selector);
  const Value one = e.Constant(UINT32_C(0x3F800000));
  result = e.Select(is_one, one, result);
  for (u32 index = 4; index-- > 0;) {
    const Value number = e.Constant(index);
    const Value is_component = e.Compare(IntCompare::kEqual, selector, number);
    result = e.Select(is_component, components[index], result);
  }
  return result;
}

template <typename Emitter>
class TexelDecodeCodeEmitter {
 public:
  using Value = Emitter::Value;

  struct ChannelField {
    Value word;
    Value offset;
    Value width;
    Value grid;
  };

  static constexpr bool IsBlockClass(TextureDecodeClass decode_class) {
    switch (decode_class) {
      case TextureDecodeClass::kDXT1:
      case TextureDecodeClass::kDXT3:
      case TextureDecodeClass::kDXT5:
      case TextureDecodeClass::kDXN:
      case TextureDecodeClass::kDXT3A:
      case TextureDecodeClass::kDXT5A:
      case TextureDecodeClass::kCTX1:
        return true;
      default:
        return false;
    }
  }

  explicit TexelDecodeCodeEmitter(Emitter& emitter) : e_(emitter) {}

  Value PositionOffset(Value position, Value position_shift, Value position_flip) {
    const Value flipped = e_.Int(alu::IntOp::kXor, position, position_flip);
    return e_.Int(alu::IntOp::kShiftLeft, flipped, position_shift);
  }

  Value Word(std::span<const Value, 4> words, Value index) {
    Value word = words[3];
    for (u32 i = 3; i-- > 0;) {
      const Value is_word = IsWith(alu::IntCompare::kEqual, index, i);
      word = e_.Select(is_word, words[i], word);
    }
    return word;
  }

  Value Channel(std::span<const Value, 4> words, const ChannelField& field, Value position_offset) {
    const Value word = Word(words, field.word);
    const Value shift = e_.Int(alu::IntOp::kAdd, field.offset, position_offset);
    const Value at_0 = e_.Int(alu::IntOp::kShiftRight, word, shift);
    const Value one = e_.Constant(1);
    const Value past = e_.Int(alu::IntOp::kShiftLeft, one, field.width);
    const Value mask = With(alu::IntOp::kSubtract, past, 1);
    return e_.Int(alu::IntOp::kAnd, at_0, mask);
  }

  Value Truncate(Value number, Value exponent_base) {
    const Value nonzero = With(alu::IntOp::kOr, number, 1);
    const Value highest_bit = e_.HighestBit(nonzero);
    const Value top_bit = e_.Constant(23);
    const Value right_distance = e_.Int(alu::IntOp::kSubtract, highest_bit, top_bit);
    const Value right_count = With(alu::IntOp::kMin, right_distance, 31);
    const Value right = e_.Int(alu::IntOp::kShiftRight, number, right_count);
    const Value left_distance = e_.Int(alu::IntOp::kSubtract, top_bit, highest_bit);
    const Value left_count = With(alu::IntOp::kMin, left_distance, 31);
    const Value left = e_.Int(alu::IntOp::kShiftLeft, number, left_count);
    const Value is_right = e_.Compare(alu::IntCompare::kGreater, highest_bit, top_bit);
    const Value mantissa = e_.Select(is_right, right, left);
    const Value exponent = e_.Int(alu::IntOp::kAdd, highest_bit, exponent_base);
    const Value exponent_field = With(alu::IntOp::kShiftLeft, exponent, 23);
    const Value bits = e_.Int(alu::IntOp::kAdd, mantissa, exponent_field);
    const Value zero = e_.Constant(0);
    const Value is_zero = e_.Compare(alu::IntCompare::kEqual, number, zero);
    return e_.Select(is_zero, zero, bits);
  }

  Value FixedQuotient(Value channel, Value width, Value sign, Value number_mode) {
    const Value one = e_.Constant(1);
    const Value width_less_one = With(alu::IntOp::kSubtract, width, 1);
    const Value top = e_.Int(alu::IntOp::kShiftLeft, one, width_less_one);
    const SignValue value = GetSignValue(channel, top, sign);
    const Value integer = Integer(value);

    const Value is_two_bits = IsWith(alu::IntCompare::kEqual, width, 2);
    const Value ten_bit_scale = e_.Constant(341);
    const Value ten_bit_channel = e_.MultiplyLow(channel, ten_bit_scale);
    const Value unsigned_dividend = e_.Select(is_two_bits, ten_bit_channel, channel);
    const Value ten = e_.Constant(10);
    const Value unsigned_period = e_.Select(is_two_bits, ten, width);
    const Value period = e_.Select(value.has_sign, width_less_one, unsigned_period);
    const Value any_dividend = e_.Select(value.has_sign, value.magnitude, unsigned_dividend);
    const Value period_one = e_.Int(alu::IntOp::kShiftLeft, one, period);
    const Value divisor = With(alu::IntOp::kSubtract, period_one, 1);
    const Value dividend = e_.Int(alu::IntOp::kMin, any_dividend, divisor);
    const Value fraction = Quotient(dividend, divisor, period);
    const Value signed_fraction = Negate(fraction, value.is_negative);
    const Value zero = e_.Constant(0);
    const Value is_integer = e_.Compare(alu::IntCompare::kNotEqual, number_mode, zero);
    return e_.Select(is_integer, integer, signed_fraction);
  }

  Value ExpandToFixed(Value channel) {
    const Value stored_mantissa = With(alu::IntOp::kAnd, channel, 0x3FF);
    const Value exponent_at_0 = With(alu::IntOp::kShiftRight, channel, 10);
    const Value stored_exponent = With(alu::IntOp::kAnd, exponent_at_0, 31);
    const Value zero = e_.Constant(0);
    const Value has_leading_bit = e_.Compare(alu::IntCompare::kNotEqual, stored_exponent, zero);
    const Value leading_bit_value = e_.Constant(0x400);
    const Value leading_bit = e_.Select(has_leading_bit, leading_bit_value, zero);
    const Value mantissa = e_.Int(alu::IntOp::kOr, stored_mantissa, leading_bit);
    const Value exponent = With(alu::IntOp::kMax, stored_exponent, 1);
    const Value whole_exponent = e_.Constant(9);
    const Value down_distance = e_.Int(alu::IntOp::kSubtract, whole_exponent, exponent);
    const Value down_count = With(alu::IntOp::kMin, down_distance, 31);
    const Value shifted_down = e_.Int(alu::IntOp::kShiftRight, mantissa, down_count);
    const Value up_distance = e_.Int(alu::IntOp::kSubtract, exponent, whole_exponent);
    const Value up_count = With(alu::IntOp::kMin, up_distance, 31);
    const Value shifted_up = e_.Int(alu::IntOp::kShiftLeft, mantissa, up_count);
    const Value is_up = IsWith(alu::IntCompare::kGreater, exponent, 8);
    const Value in_range = e_.Select(is_up, shifted_up, shifted_down);
    const Value is_past = IsWith(alu::IntCompare::kGreater, exponent, 29);
    const Value lowest = e_.Constant(UINT32_C(0x80000000));
    const Value any_magnitude = e_.Select(is_past, lowest, in_range);
    const Value positive = With(alu::IntOp::kMin, any_magnitude, 0x7FFFFFFF);
    const Value negative = e_.Int(alu::IntOp::kSubtract, zero, any_magnitude);
    const Value is_half_negative = IsWith(alu::IntCompare::kGreater, channel, 0x7FFF);
    return e_.Select(is_half_negative, negative, positive);
  }

  Value DepthFloat(Value channel) {
    const Value stored_mantissa = With(alu::IntOp::kAnd, channel, 0xFFFFF);
    const Value stored_exponent = With(alu::IntOp::kShiftRight, channel, 20);
    const Value nonzero = With(alu::IntOp::kOr, stored_mantissa, 1);
    const Value highest_bit = e_.HighestBit(nonzero);
    const Value leading_bit = e_.Constant(20);
    const Value shift = e_.Int(alu::IntOp::kSubtract, leading_bit, highest_bit);
    const Value shifted = e_.Int(alu::IntOp::kShiftLeft, stored_mantissa, shift);
    const Value denormal_mantissa = With(alu::IntOp::kAnd, shifted, 0xFFFFF);
    const Value one = e_.Constant(1);
    const Value denormal_exponent = e_.Int(alu::IntOp::kSubtract, one, shift);
    const Value zero = e_.Constant(0);
    const Value is_denormal = e_.Compare(alu::IntCompare::kEqual, stored_exponent, zero);
    const Value mantissa = e_.Select(is_denormal, denormal_mantissa, stored_mantissa);
    const Value exponent = e_.Select(is_denormal, denormal_exponent, stored_exponent);
    const Value float_exponent = With(alu::IntOp::kAdd, exponent, 112);
    const Value exponent_field = With(alu::IntOp::kShiftLeft, float_exponent, 23);
    const Value mantissa_field = With(alu::IntOp::kShiftLeft, mantissa, 3);
    const Value bits = e_.Int(alu::IntOp::kOr, exponent_field, mantissa_field);
    const Value is_zero = e_.Compare(alu::IntCompare::kEqual, channel, zero);
    return e_.Select(is_zero, zero, bits);
  }

  Value GetComponentOffset(TextureDecodeClass decode_class, Value component,
                           Value position_offset) {
    if (IsBlockClass(decode_class)) {
      const Value shift = e_.Constant(4);
      const Value component_bits = e_.Int(alu::IntOp::kShiftLeft, component, shift);
      return e_.Int(alu::IntOp::kOr, position_offset, component_bits);
    }
    if (decode_class == TextureDecodeClass::kVideo) {
      const Value zero = e_.Constant(0);
      const Value one = e_.Constant(1);
      const Value is_luma = e_.Compare(alu::IntCompare::kEqual, component, one);
      return e_.Select(is_luma, position_offset, zero);
    }
    return position_offset;
  }

  std::array<Value, 4> Finish(std::span<const Value, 4> components, Value exponent_bias,
                              std::span<const Value, 4> swizzle) {
    std::array<Value, 4> biased = {};
    for (u32 component = 0; component < 4; ++component) {
      biased[component] = EmitTextureExponentBias(e_, components[component], exponent_bias);
    }
    std::array<Value, 4> result = {};
    for (u32 component = 0; component < 4; ++component) {
      result[component] = EmitTextureSwizzle<Emitter>(e_, biased, swizzle[component]);
    }
    return result;
  }

  Value RepeatToByte(Value channel, Value width) {
    const Value eight = e_.Constant(8);
    const Value left_distance = e_.Int(alu::IntOp::kSubtract, eight, width);
    const Value left_count = With(alu::IntOp::kMin, left_distance, 31);
    const Value left = e_.Int(alu::IntOp::kShiftLeft, channel, left_count);
    const Value doubled_width = With(alu::IntOp::kShiftLeft, width, 1);
    const Value right_distance = With(alu::IntOp::kSubtract, doubled_width, 8);
    const Value right_count = With(alu::IntOp::kMin, right_distance, 31);
    const Value right = e_.Int(alu::IntOp::kShiftRight, channel, right_count);
    const Value repeated = e_.Int(alu::IntOp::kOr, left, right);
    const Value full_byte = e_.Constant(255);
    const Value expanded = e_.MultiplyLow(channel, full_byte);
    const Value is_one_bit = IsWith(alu::IntCompare::kEqual, width, 1);
    return e_.Select(is_one_bit, expanded, repeated);
  }

  Value GetGammaUnit(Value channel, Value width) {
    const Value quadrupled = With(alu::IntOp::kShiftLeft, channel, 2);
    const Value carry = With(alu::IntOp::kShiftRight, channel, 8);
    const Value ten_bit = e_.Int(alu::IntOp::kSubtract, channel, carry);
    const Value two_bit_scale = e_.Constant(340);
    const Value two_bit = e_.MultiplyLow(channel, two_bit_scale);
    const Value is_ten_bits = IsWith(alu::IntCompare::kEqual, width, 10);
    const Value is_two_bits = IsWith(alu::IntCompare::kEqual, width, 2);
    const Value wide_input = e_.Select(is_ten_bits, ten_bit, quadrupled);
    const Value input = e_.Select(is_two_bits, two_bit, wide_input);
    return With(alu::IntOp::kShiftLeft, input, 6);
  }

  Value BlockChannel(TextureDecodeClass decode_class, std::span<const Value, 4> words,
                     const ChannelField& field, Value position_offset) {
    const Value texel = With(alu::IntOp::kAnd, position_offset, 15);
    const Value component = With(alu::IntOp::kShiftRight, position_offset, 4);
    return BlockDecodeCodeEmitter<Emitter>(e_).Channel(decode_class, words, texel, component,
                                                       field.width);
  }

 private:
  Value Quotient(Value dividend, Value divisor, Value period) {
    const Value nonzero = With(alu::IntOp::kOr, dividend, 1);
    const Value highest_bit = e_.HighestBit(nonzero);
    const Value top_bit = e_.Constant(31);
    const Value shift = e_.Int(alu::IntOp::kSubtract, top_bit, highest_bit);
    const Value first = e_.Int(alu::IntOp::kShiftLeft, dividend, shift);
    Value repeated = first;
    Value distance = period;
    const Value zero = e_.Constant(0);
    for (u32 repeat_index = 0; repeat_index < 3; ++repeat_index) {
      const Value count = With(alu::IntOp::kMin, distance, 31);
      const Value shifted = e_.Int(alu::IntOp::kShiftRight, first, count);
      const Value is_in_word = IsWith(alu::IntCompare::kLess, distance, 32);
      const Value repeat = e_.Select(is_in_word, shifted, zero);
      repeated = e_.Int(alu::IntOp::kOr, repeated, repeat);
      distance = e_.Int(alu::IntOp::kAdd, distance, period);
    }
    const Value mantissa = With(alu::IntOp::kShiftRight, repeated, 8);
    const Value raised_exponent = With(alu::IntOp::kAdd, highest_bit, kUnitExponentBase);
    const Value exponent = e_.Int(alu::IntOp::kSubtract, raised_exponent, period);
    const Value exponent_field = With(alu::IntOp::kShiftLeft, exponent, 23);
    const Value bits = e_.Int(alu::IntOp::kAdd, mantissa, exponent_field);
    const Value is_zero = e_.Compare(alu::IntCompare::kEqual, dividend, zero);
    const Value below_one = e_.Select(is_zero, zero, bits);
    const Value is_one = e_.Compare(alu::IntCompare::kEqual, dividend, divisor);
    const Value unit = e_.Constant(kOne);
    return e_.Select(is_one, unit, below_one);
  }

  struct SignValue {
    Value magnitude;
    Value is_negative;
    Value has_sign;
  };

  static constexpr u32 kOne = UINT32_C(0x3F800000);

  static constexpr u32 kUnitExponentBase = 127 - 1;

  Value With(alu::IntOp op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Int(op, a, constant);
  }

  Value IsWith(alu::IntCompare op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Compare(op, a, constant);
  }

  SignValue GetSignValue(Value channel, Value top, Value sign) {
    const Value flipped = e_.Int(alu::IntOp::kXor, channel, top);
    const Value signed_value = e_.Int(alu::IntOp::kSubtract, flipped, top);
    const Value biased_value = e_.Int(alu::IntOp::kSubtract, channel, top);
    const Value is_signed = IsWith(alu::IntCompare::kEqual, sign, 1);
    const Value is_biased = IsWith(alu::IntCompare::kEqual, sign, 2);
    const Value biased_or_unsigned = e_.Select(is_biased, biased_value, channel);
    const Value value = e_.Select(is_signed, signed_value, biased_or_unsigned);
    const Value has_sign = e_.Logical(alu::BoolOp::kOr, is_signed, is_biased);
    const Value is_below_zero = IsWith(alu::IntCompare::kGreater, value, 0x7FFFFFFF);
    const Value is_negative = e_.Logical(alu::BoolOp::kAnd, has_sign, is_below_zero);
    const Value zero = e_.Constant(0);
    const Value negated = e_.Int(alu::IntOp::kSubtract, zero, value);
    const Value magnitude = e_.Select(is_negative, negated, value);
    return {magnitude, is_negative, has_sign};
  }

  Value Negate(Value bits, Value is_negative) {
    const Value zero = e_.Constant(0);
    const Value is_nonzero = e_.Compare(alu::IntCompare::kNotEqual, bits, zero);
    const Value has_sign_bit = e_.Logical(alu::BoolOp::kAnd, is_negative, is_nonzero);
    const Value sign_bit_value = e_.Constant(UINT32_C(0x80000000));
    const Value sign_bit = e_.Select(has_sign_bit, sign_bit_value, zero);
    return e_.Int(alu::IntOp::kOr, bits, sign_bit);
  }

  Value Integer(const SignValue& value) {
    const Value base = e_.Constant(kUnitExponentBase);
    const Value magnitude = Truncate(value.magnitude, base);
    return Negate(magnitude, value.is_negative);
  }

  Emitter& e_;
};

}  // namespace rex::gpu::fetch
