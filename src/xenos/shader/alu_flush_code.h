/**
 * @file        xenos/shader/alu_flush_code.h
 * @brief       The shader code steps of the Xenos denormal flush of compare operands, written once
 * for the shader translators.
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
class FlushCodeEmitter {
 public:
  using Value = Emitter::Value;

  explicit FlushCodeEmitter(Emitter& emitter) : e_(emitter) {}

  Value Flush(Value bits) {
    const Value exponent_mask = e_.Constant(kExponentMask);
    const Value exponent_field = e_.Int(IntOp::kAnd, bits, exponent_mask);
    const Value zero = e_.Constant(0);
    const Value is_zero_or_denormal = e_.Compare(IntCompare::kEqual, exponent_field, zero);
    const Value sign_mask = e_.Constant(kSignBit);
    const Value sign = e_.Int(IntOp::kAnd, bits, sign_mask);
    return e_.Select(is_zero_or_denormal, sign, bits);
  }

 private:
  static constexpr u32 kSignBit = UINT32_C(0x80000000);
  static constexpr u32 kExponentMask = UINT32_C(0x7F800000);

  Emitter& e_;
};

}  // namespace rex::gpu::alu
