/**
 * @file        shadergen/texture_tap_code.h
 * @brief       The shader code steps of the texel that a tap of a Xenos texture fetch reads under
 * a clamp mode.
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
class TapIndexCodeEmitter {
 public:
  using Value = Emitter::Value;

  struct TapTexel {
    Value index;
    Value is_border;
    Value is_below;
  };

  struct TapUnit {
    Value index;
    Value position;
  };

  explicit TapIndexCodeEmitter(Emitter& emitter) : e_(emitter) {}

  TapTexel Index(Value tap, Value size, Value clamp_mode, bool is_linear) {
    const Value last = With(alu::IntOp::kSubtract, size, 1);
    const Value is_above_repeat = IsWith(alu::IntCompare::kGreater, clamp_mode, 1);
    const Value mode_bit_0 = With(alu::IntOp::kAnd, clamp_mode, 1);
    const Value is_odd = IsWith(alu::IntCompare::kNotEqual, mode_bit_0, 0);
    const Value mirrors_once = e_.Logical(alu::BoolOp::kAnd, is_above_repeat, is_odd);
    const Value is_tap_negative = IsWith(alu::IntCompare::kGreater, tap, kHighestPositive);
    const Value is_mirrored = e_.Logical(alu::BoolOp::kAnd, mirrors_once, is_tap_negative);
    const Value mirrored = With(alu::IntOp::kXor, tap, UINT32_C(0xFFFFFFFF));
    const Value texel = e_.Select(is_mirrored, mirrored, tap);

    const Value doubled = With(alu::IntOp::kShiftLeft, size, 1);
    const Value is_mode_1 = IsWith(alu::IntCompare::kEqual, clamp_mode, 1);
    const Value period = e_.Select(is_mode_1, doubled, size);
    const Value raised = RaiseNegative(texel, period);
    const Value raised_twice = RaiseNegative(raised, period);
    const Value is_past_period =
        e_.Compare(alu::IntCompare::kSignedGreaterEqual, raised_twice, period);
    const Value lowered = e_.Int(alu::IntOp::kSubtract, raised_twice, period);
    const Value in_period = e_.Select(is_past_period, lowered, raised_twice);
    const Value is_second_half = e_.Compare(alu::IntCompare::kGreater, in_period, last);
    const Value period_last = With(alu::IntOp::kSubtract, period, 1);
    const Value reflected = e_.Int(alu::IntOp::kSubtract, period_last, in_period);
    const Value repeated = e_.Select(is_second_half, reflected, in_period);

    const Value zero = e_.Constant(0);
    const Value not_below = e_.Int(alu::IntOp::kSignedMax, texel, zero);
    const Value nearest = e_.Int(alu::IntOp::kMin, not_below, last);
    const Value is_repeated = IsWith(alu::IntCompare::kLess, clamp_mode, 2);
    const Value selected = e_.Select(is_repeated, repeated, nearest);
    const Value index = e_.Int(alu::IntOp::kMin, selected, last);
    const Value is_outside = e_.Compare(alu::IntCompare::kGreater, texel, last);
    const Value has_border =
        IsWith(alu::IntCompare::kGreater, clamp_mode, is_linear ? u32{3} : u32{5});
    const Value is_border = e_.Logical(alu::BoolOp::kAnd, has_border, is_outside);
    const Value is_below = IsWith(alu::IntCompare::kGreater, texel, kHighestPositive);
    return {index, is_border, is_below};
  }

  TapTexel InBorder(const TapTexel& texel, Value size, Value border_size) {
    const Value zero = e_.Constant(0);
    const Value has_texels = e_.Compare(alu::IntCompare::kNotEqual, border_size, zero);
    const Value has_color = e_.Compare(alu::IntCompare::kEqual, border_size, zero);
    const Value past = With(alu::IntOp::kAdd, size, 1);
    const Value border = e_.Select(texel.is_below, zero, past);
    const Value is_border_texel = e_.Logical(alu::BoolOp::kAnd, texel.is_border, has_texels);
    const Value inside = e_.Int(alu::IntOp::kAdd, texel.index, border_size);
    const Value index = e_.Select(is_border_texel, border, inside);
    const Value is_border = e_.Logical(alu::BoolOp::kAnd, texel.is_border, has_color);
    return {index, is_border, texel.is_below};
  }

  TapTexel NextInBorder(const TapTexel& first, const TapTexel& second, Value size, Value clamp_mode,
                        Value border_size) {
    const Value is_mode_0 = IsWith(alu::IntCompare::kEqual, clamp_mode, 0);
    const Value has_texels = IsWith(alu::IntCompare::kNotEqual, border_size, 0);
    const Value has_more = IsWith(alu::IntCompare::kGreater, size, 1);
    const Value is_long = e_.Logical(alu::BoolOp::kAnd, has_texels, has_more);
    const Value is_next = e_.Logical(alu::BoolOp::kAnd, is_mode_0, is_long);
    const Value next = With(alu::IntOp::kAdd, first.index, 1);
    const Value index = e_.Select(is_next, next, second.index);
    return {index, second.is_border, second.is_below};
  }

  TapUnit Unit(Value texel, Value unit_shift) {
    const Value index = e_.Int(alu::IntOp::kShiftRight, texel, unit_shift);
    const Value one = e_.Constant(1);
    const Value unit_size = e_.Int(alu::IntOp::kShiftLeft, one, unit_shift);
    const Value mask = With(alu::IntOp::kSubtract, unit_size, 1);
    const Value position = e_.Int(alu::IntOp::kAnd, texel, mask);
    return {index, position};
  }

  Value BlockIndex1D(Value texel, Value is_wide_block) {
    const Value low_at_0 = With(alu::IntOp::kShiftRight, texel, 3);
    const Value low = With(alu::IntOp::kAnd, low_at_0, 1);
    const Value high_at_1 = With(alu::IntOp::kShiftRight, texel, 4);
    const Value high = With(alu::IntOp::kAnd, high_at_1, 2);
    const Value both = e_.Int(alu::IntOp::kAdd, low, high);
    return e_.Select(is_wide_block, low, both);
  }

 private:
  static constexpr u32 kHighestPositive = 0x7FFFFFFF;

  Value With(alu::IntOp op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Int(op, a, constant);
  }

  Value IsWith(alu::IntCompare op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Compare(op, a, constant);
  }

  Value RaiseNegative(Value texel, Value period) {
    const Value zero = e_.Constant(0);
    const Value is_not_negative = e_.Compare(alu::IntCompare::kSignedGreaterEqual, texel, zero);
    const Value raised = e_.Int(alu::IntOp::kAdd, texel, period);
    return e_.Select(is_not_negative, texel, raised);
  }

  Emitter& e_;
};

}  // namespace rex::gpu::fetch
