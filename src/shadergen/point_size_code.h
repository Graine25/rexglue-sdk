/**
 * @file        shadergen/point_size_code.h
 * @brief       The shader code steps of the point size a vertex shader writes.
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

namespace rex::gpu {

template <typename Emitter>
Emitter::Value EmitPointSizeEighths(Emitter& e, const typename Emitter::Value& bits,
                                    const typename Emitter::Value& minimum,
                                    const typename Emitter::Value& maximum) {
  using Value = Emitter::Value;
  using alu::IntCompare;
  using alu::IntOp;
  const Value magnitude = e.Int(IntOp::kAnd, bits, e.Constant(UINT32_C(0x7FFFFFFF)));
  const Value exponent = e.Int(IntOp::kShiftRight, magnitude, e.Constant(23));
  const Value fraction = e.Int(IntOp::kAnd, magnitude, e.Constant(UINT32_C(0x007FFFFF)));
  const Value significand = e.Int(IntOp::kOr, fraction, e.Constant(UINT32_C(0x00800000)));
  const Value distance = e.Int(IntOp::kSubtract, e.Constant(146), exponent);
  const Value shift = e.Int(IntOp::kMin, distance, e.Constant(31));
  const Value halves = e.Int(IntOp::kShiftRight, significand, shift);
  const Value cut = e.Int(IntOp::kShiftRight, halves, e.Constant(1));
  const Value raised = e.Int(IntOp::kAdd, halves, e.Constant(1));
  const Value nearest = e.Int(IntOp::kShiftRight, raised, e.Constant(1));
  const Value is_large = e.Compare(IntCompare::kGreater, exponent, e.Constant(139));
  const Value compared = e.Select(is_large, e.Constant(UINT32_MAX), cut);
  const Value is_above = e.Compare(IntCompare::kGreater, compared, maximum);
  const Value is_below = e.Compare(IntCompare::kLess, compared, minimum);
  const Value capped = e.Int(IntOp::kMin, nearest, maximum);
  const Value inside = e.Select(is_below, minimum, capped);
  const Value positive = e.Select(is_above, maximum, inside);
  const Value sign = e.Int(IntOp::kShiftRight, bits, e.Constant(31));
  const Value is_negative = e.Compare(IntCompare::kNotEqual, sign, e.Constant(0));
  return e.Select(is_negative, minimum, positive);
}

}  // namespace rex::gpu
