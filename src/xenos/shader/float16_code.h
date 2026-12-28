/**
 * @file        xenos/shader/float16_code.h
 * @brief       The shader code steps of the Xenos float16 decode and encode, written once for the
 * shader translators.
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

namespace rex::gpu::float16 {

template <typename Emitter>
class DecodeCodeEmitter {
 public:
  using Value = Emitter::Value;

  explicit DecodeCodeEmitter(Emitter& emitter) : e_(emitter) {}

  Value Decode(Value half) {
    const Value magnitude = With(alu::IntOp::kAnd, half, 0x7FFF);
    const Value normal_fields = With(alu::IntOp::kShiftLeft, magnitude, 13);
    const Value normal = With(alu::IntOp::kAdd, normal_fields, kExponentOffset << 23);
    const Value nonzero = With(alu::IntOp::kOr, magnitude, 1);
    const Value highest_bit = e_.HighestBit(nonzero);
    const Value top_bit = e_.Constant(23);
    const Value shift = e_.Int(alu::IntOp::kSubtract, top_bit, highest_bit);
    const Value denormal_mantissa = e_.Int(alu::IntOp::kShiftLeft, magnitude, shift);
    const Value denormal_exponent = With(alu::IntOp::kAdd, highest_bit, kDenormalExponentBase);
    const Value denormal_exponent_field = With(alu::IntOp::kShiftLeft, denormal_exponent, 23);
    const Value denormal = e_.Int(alu::IntOp::kAdd, denormal_mantissa, denormal_exponent_field);
    const Value zero = e_.Constant(0);
    const Value is_zero = e_.Compare(alu::IntCompare::kEqual, magnitude, zero);
    const Value below_normal = e_.Select(is_zero, zero, denormal);
    const Value lowest_normal = e_.Constant(kLowestNormal);
    const Value is_below_normal = e_.Compare(alu::IntCompare::kLess, magnitude, lowest_normal);
    const Value bits = e_.Select(is_below_normal, below_normal, normal);
    const Value sign_at_31 = With(alu::IntOp::kShiftLeft, half, 16);
    const Value sign = With(alu::IntOp::kAnd, sign_at_31, UINT32_C(0x80000000));
    return e_.Int(alu::IntOp::kOr, bits, sign);
  }

 private:
  static constexpr u32 kLowestNormal = 0x0400;
  static constexpr u32 kExponentOffset = 127 - 15;
  static constexpr u32 kDenormalExponentBase = 127 - 24 - 1;

  Value With(alu::IntOp op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Int(op, a, constant);
  }

  Emitter& e_;
};

template <typename Emitter>
class EncodeCodeEmitter {
 public:
  using Value = Emitter::Value;

  explicit EncodeCodeEmitter(Emitter& emitter) : e_(emitter) {}

  Value Encode(Value bits) {
    const Value magnitude = With(alu::IntOp::kAnd, bits, 0x7FFFFFFF);
    const Value normal = With(alu::IntOp::kSubtract, magnitude, kExponentOffset << 23);
    const Value exponent = With(alu::IntOp::kShiftRight, magnitude, 23);
    const Value lowest_exponent = e_.Constant(kExponentOffset + 1);
    const Value unlimited_shift = e_.Int(alu::IntOp::kSubtract, lowest_exponent, exponent);
    const Value shift = With(alu::IntOp::kMin, unlimited_shift, 24);
    const Value fraction = With(alu::IntOp::kAnd, magnitude, 0x7FFFFF);
    const Value mantissa = With(alu::IntOp::kOr, fraction, 0x800000);
    const Value denormal = e_.Int(alu::IntOp::kShiftRight, mantissa, shift);
    const Value lowest_normal = e_.Constant((kExponentOffset + 1) << 23);
    const Value is_denormal = e_.Compare(alu::IntCompare::kLess, magnitude, lowest_normal);
    const Value fixed = e_.Select(is_denormal, denormal, normal);
    const Value biased = With(alu::IntOp::kAdd, fixed, 0x1000);
    const Value rounded = With(alu::IntOp::kShiftRight, biased, 13);
    const Value limited = With(alu::IntOp::kMin, rounded, 0x7FFF);
    const Value sign_at_15 = With(alu::IntOp::kShiftRight, bits, 16);
    const Value sign = With(alu::IntOp::kAnd, sign_at_15, 0x8000);
    return e_.Int(alu::IntOp::kOr, limited, sign);
  }

 private:
  static constexpr u32 kExponentOffset = 127 - 15;

  Value With(alu::IntOp op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Int(op, a, constant);
  }

  Emitter& e_;
};

}  // namespace rex::gpu::float16
