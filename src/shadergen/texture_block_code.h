/**
 * @file        shadergen/texture_block_code.h
 * @brief       The shader code steps that read one component of one texel of a Xenos texture format
 * of 4 by 4 texel blocks.
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <span>

#include <rex/types.h>

#include "xenos/shader/alu_precision_code.h"
#include "xenos/shader/texture_format_row.h"

namespace rex::gpu::fetch {

template <typename Emitter>
class BlockDecodeCodeEmitter {
 public:
  using Value = Emitter::Value;

  explicit BlockDecodeCodeEmitter(Emitter& emitter) : e_(emitter) {}

  Value Texel(Value column_position, Value row_position) {
    const Value row_first = With(alu::IntOp::kShiftLeft, row_position, 2);
    return e_.Int(alu::IntOp::kOr, row_first, column_position);
  }

  Value Channel(TextureDecodeClass decode_class, std::span<const Value, 4> words, Value texel,
                Value component, Value width) {
    switch (decode_class) {
      case TextureDecodeClass::kDXT1: {
        const Value opaque = e_.Constant(255);
        return Color(words[0], words[1], texel, component, true, opaque);
      }
      case TextureDecodeClass::kDXT3: {
        const Value value = Nibble(words[0], words[1], texel);
        const Value alpha = Repeat4(value);
        return Color(words[2], words[3], texel, component, false, alpha);
      }
      case TextureDecodeClass::kDXT5: {
        const Value interpolated = Alpha(words[0], words[1], texel);
        const Value alpha = With(alu::IntOp::kShiftRight, interpolated, 5);
        return Color(words[2], words[3], texel, component, false, alpha);
      }
      case TextureDecodeClass::kDXT3A: {
        const Value value = Nibble(words[0], words[1], texel);
        const Value repeated = Repeat4(value);
        const Value at_0 = e_.Int(alu::IntOp::kShiftRight, value, component);
        const Value bit = With(alu::IntOp::kAnd, at_0, 1);
        const Value is_bit = IsWith(alu::IntCompare::kEqual, width, 1);
        return e_.Select(is_bit, bit, repeated);
      }
      case TextureDecodeClass::kDXT5A:
        return Alpha(words[0], words[1], texel);
      case TextureDecodeClass::kDXN: {
        const Value y_bit = With(alu::IntOp::kAnd, component, 1);
        const Value is_y = IsWith(alu::IntCompare::kEqual, y_bit, 1);
        const Value word_0 = e_.Select(is_y, words[2], words[0]);
        const Value word_1 = e_.Select(is_y, words[3], words[1]);
        return Alpha(word_0, word_1, texel);
      }
      case TextureDecodeClass::kCTX1: {
        const Value index = Index(words[1], texel);
        const Value weight = ColorWeight(index, false);
        const Value y_bit = With(alu::IntOp::kAnd, component, 1);
        const Value y_shift = With(alu::IntOp::kShiftLeft, y_bit, 3);
        const Value eight = e_.Constant(8);
        const Value shift_0 = e_.Int(alu::IntOp::kSubtract, eight, y_shift);
        const Value shift_1 = With(alu::IntOp::kAdd, shift_0, 16);
        const Value at_0 = e_.Int(alu::IntOp::kShiftRight, words[0], shift_0);
        const Value end_0 = With(alu::IntOp::kAnd, at_0, 255);
        const Value at_1 = e_.Int(alu::IntOp::kShiftRight, words[0], shift_1);
        const Value end_1 = With(alu::IntOp::kAnd, at_1, 255);
        return Blend(end_0, end_1, weight);
      }
      default:
        break;
    }
    return e_.Constant(0);
  }

 private:
  static constexpr u32 kFourColorWeights = 32 | 0 << 6 | 21 << 12 | 11 << 18;
  static constexpr u32 kThreeColorWeights = 32 | 0 << 6 | 16 << 12 | 0 << 18;
  static constexpr u32 kEightAlphaWeightsLow = 32 | 0 << 6 | 27 << 12 | 23 << 18 | 18 << 24;
  static constexpr u32 kEightAlphaWeightsHigh = 14 | 9 << 6 | 5 << 12;
  static constexpr u32 kSixAlphaWeightsLow = 32 | 0 << 6 | 26 << 12 | 19 << 18 | 13 << 24;
  static constexpr u32 kSixAlphaWeightsHigh = 6;
  static constexpr u32 kColorOffsets = 11 | 5 << 8 | 0 << 16 | 0 << 24;
  static constexpr u32 kColorWidths = 5 | 6 << 8 | 5 << 16 | 5 << 24;

  Value With(alu::IntOp op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Int(op, a, constant);
  }

  Value IsWith(alu::IntCompare op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Compare(op, a, constant);
  }

  Value Byte(Value word, u32 offset) {
    const Value at_0 = offset ? With(alu::IntOp::kShiftRight, word, offset) : word;
    return With(alu::IntOp::kAnd, at_0, 255);
  }

  Value Index(Value indices, Value texel) {
    const Value shift = e_.Int(alu::IntOp::kAdd, texel, texel);
    const Value at_0 = e_.Int(alu::IntOp::kShiftRight, indices, shift);
    return With(alu::IntOp::kAnd, at_0, 3);
  }

  Value ColorWeight(Value index, bool has_three_colors) {
    const Value shift = Times6(index);
    const u32 weights_value = has_three_colors ? kThreeColorWeights : kFourColorWeights;
    const Value weights = e_.Constant(weights_value);
    const Value at_0 = e_.Int(alu::IntOp::kShiftRight, weights, shift);
    return With(alu::IntOp::kAnd, at_0, 63);
  }

  Value Blend(Value a, Value b, Value weight) {
    const Value thirty_two = e_.Constant(32);
    const Value other_weight = e_.Int(alu::IntOp::kSubtract, thirty_two, weight);
    const Value a_part = e_.MultiplyLow(a, weight);
    const Value b_part = e_.MultiplyLow(b, other_weight);
    return e_.Int(alu::IntOp::kAdd, a_part, b_part);
  }

  Value Times6(Value value) {
    const Value six = e_.Constant(6);
    return e_.MultiplyLow(value, six);
  }

  Value Widen(Value endpoint, Value offset, Value width) {
    const Value at_0 = e_.Int(alu::IntOp::kShiftRight, endpoint, offset);
    const Value one = e_.Constant(1);
    const Value past = e_.Int(alu::IntOp::kShiftLeft, one, width);
    const Value mask = e_.Int(alu::IntOp::kSubtract, past, one);
    const Value field = e_.Int(alu::IntOp::kAnd, at_0, mask);
    const Value eight = e_.Constant(8);
    const Value high_count = e_.Int(alu::IntOp::kSubtract, eight, width);
    const Value high = e_.Int(alu::IntOp::kShiftLeft, field, high_count);
    const Value doubled = e_.Int(alu::IntOp::kAdd, width, width);
    const Value low_count = e_.Int(alu::IntOp::kSubtract, doubled, eight);
    const Value low = e_.Int(alu::IntOp::kShiftRight, field, low_count);
    return e_.Int(alu::IntOp::kOr, high, low);
  }

  Value Color(Value endpoints, Value indices, Value texel, Value component, bool can_have_three,
              Value alpha) {
    const Value index = Index(indices, texel);
    const Value four_weight = ColorWeight(index, false);
    Value weight = four_weight;
    Value is_transparent = {};
    if (can_have_three) {
      const Value first = With(alu::IntOp::kAnd, endpoints, 0xFFFF);
      const Value second = With(alu::IntOp::kShiftRight, endpoints, 16);
      const Value has_four = e_.Compare(alu::IntCompare::kGreater, first, second);
      const Value three_weight = ColorWeight(index, true);
      weight = e_.Select(has_four, four_weight, three_weight);
      const Value second_raised = With(alu::IntOp::kAdd, second, 1);
      const Value has_three = e_.Compare(alu::IntCompare::kLess, first, second_raised);
      const Value is_index_3 = IsWith(alu::IntCompare::kEqual, index, 3);
      is_transparent = e_.Logical(alu::BoolOp::kAnd, has_three, is_index_3);
    }
    const Value component_shift = With(alu::IntOp::kShiftLeft, component, 3);
    const Value offsets = e_.Constant(kColorOffsets);
    const Value offsets_at_0 = e_.Int(alu::IntOp::kShiftRight, offsets, component_shift);
    const Value offset = With(alu::IntOp::kAnd, offsets_at_0, 255);
    const Value widths = e_.Constant(kColorWidths);
    const Value widths_at_0 = e_.Int(alu::IntOp::kShiftRight, widths, component_shift);
    const Value width = With(alu::IntOp::kAnd, widths_at_0, 255);
    const Value end_0 = Widen(endpoints, offset, width);
    const Value upper_offset = With(alu::IntOp::kAdd, offset, 16);
    const Value end_1 = Widen(endpoints, upper_offset, width);
    const Value blended = Blend(end_0, end_1, weight);
    const Value color = With(alu::IntOp::kShiftRight, blended, 5);
    const Value is_alpha = IsWith(alu::IntCompare::kEqual, component, 3);
    const Value value = e_.Select(is_alpha, alpha, color);
    if (!can_have_three) {
      return value;
    }
    const Value zero = e_.Constant(0);
    return e_.Select(is_transparent, zero, value);
  }

  Value Nibble(Value word_0, Value word_1, Value texel) {
    const Value is_first = IsWith(alu::IntCompare::kLess, texel, 8);
    const Value word = e_.Select(is_first, word_0, word_1);
    const Value in_word = With(alu::IntOp::kAnd, texel, 7);
    const Value shift = With(alu::IntOp::kShiftLeft, in_word, 2);
    const Value at_0 = e_.Int(alu::IntOp::kShiftRight, word, shift);
    return With(alu::IntOp::kAnd, at_0, 15);
  }

  Value Repeat4(Value value) {
    const Value high = With(alu::IntOp::kShiftLeft, value, 4);
    return e_.Int(alu::IntOp::kOr, high, value);
  }

  Value Alpha(Value word_0, Value word_1, Value texel) {
    const Value doubled = e_.Int(alu::IntOp::kAdd, texel, texel);
    const Value bit = e_.Int(alu::IntOp::kAdd, doubled, texel);
    const Value low_indices = With(alu::IntOp::kShiftRight, word_0, 16);
    const Value low_count = With(alu::IntOp::kMin, bit, 31);
    const Value from_low = e_.Int(alu::IntOp::kShiftRight, low_indices, low_count);
    const Value sixteen = e_.Constant(16);
    const Value up_distance = e_.Int(alu::IntOp::kSubtract, sixteen, bit);
    const Value up_count = With(alu::IntOp::kMin, up_distance, 31);
    const Value from_high_up = e_.Int(alu::IntOp::kShiftLeft, word_1, up_count);
    const Value low_and_high = e_.Int(alu::IntOp::kOr, from_low, from_high_up);
    const Value down_distance = e_.Int(alu::IntOp::kSubtract, bit, sixteen);
    const Value down_count = With(alu::IntOp::kMin, down_distance, 31);
    const Value from_high = e_.Int(alu::IntOp::kShiftRight, word_1, down_count);
    const Value is_high = IsWith(alu::IntCompare::kGreater, bit, 15);
    const Value indices = e_.Select(is_high, from_high, low_and_high);
    const Value index = With(alu::IntOp::kAnd, indices, 7);

    const Value end_0 = Byte(word_0, 0);
    const Value end_1 = Byte(word_0, 8);
    const Value has_eight = e_.Compare(alu::IntCompare::kGreater, end_0, end_1);
    const Value is_upper_index = IsWith(alu::IntCompare::kGreater, index, 4);
    const Value upper_index = With(alu::IntOp::kSubtract, index, 5);
    const Value field = e_.Select(is_upper_index, upper_index, index);
    const Value shift = Times6(field);
    const Value eight_low = e_.Constant(kEightAlphaWeightsLow);
    const Value eight_high = e_.Constant(kEightAlphaWeightsHigh);
    const Value eight = e_.Select(is_upper_index, eight_high, eight_low);
    const Value six_low = e_.Constant(kSixAlphaWeightsLow);
    const Value six_high = e_.Constant(kSixAlphaWeightsHigh);
    const Value six = e_.Select(is_upper_index, six_high, six_low);
    const Value weights = e_.Select(has_eight, eight, six);
    const Value weights_at_0 = e_.Int(alu::IntOp::kShiftRight, weights, shift);
    const Value weight = With(alu::IntOp::kAnd, weights_at_0, 63);
    const Value blended = Blend(end_0, end_1, weight);

    const Value is_index_6 = IsWith(alu::IntCompare::kEqual, index, 6);
    const Value zero = e_.Constant(0);
    const Value full = e_.Constant(255 * 32);
    const Value constant = e_.Select(is_index_6, zero, full);
    const Value is_constant_index = IsWith(alu::IntCompare::kGreater, index, 5);
    const Value six_value = e_.Select(is_constant_index, constant, blended);
    return e_.Select(has_eight, blended, six_value);
  }

  Emitter& e_;
};

}  // namespace rex::gpu::fetch
