/**
 * @file        xenos/shader/alu_saturate_code.h
 * @brief       The shader code steps of the Xenos saturate modifier, written once for the shader
 *              translators.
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

namespace rex::gpu::alu {

template <typename Emitter>
class SaturateCodeEmitter {
 public:
  using Value = Emitter::Value;

  explicit SaturateCodeEmitter(Emitter& emitter) : e_(emitter) {}

  Value Saturate(Value bits) {
    const Value one = e_.Constant(UINT32_C(0x3F800000));
    const Value limited = e_.Int(IntOp::kMin, bits, one);
    const Value zero = e_.Constant(0);
    const Value is_positive = e_.Compare(IntCompare::kSignedGreaterEqual, bits, zero);
    const Value clamped = e_.Select(is_positive, limited, zero);
    const Value magnitude_mask = e_.Constant(UINT32_C(0x7FFFFFFF));
    const Value magnitude = e_.Int(IntOp::kAnd, bits, magnitude_mask);
    const Value infinity = e_.Constant(UINT32_C(0x7F800000));
    const Value is_nan = e_.Compare(IntCompare::kGreater, magnitude, infinity);
    return e_.Select(is_nan, bits, clamped);
  }

 private:
  Emitter& e_;
};

}  // namespace rex::gpu::alu
