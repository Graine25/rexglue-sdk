/**
 * @file        xenos/shader/alu_estimate_code.h
 * @brief       The shader code steps of the Xenos reciprocal, square root, exponent and logarithm
 *              results that do not depend on the host precision, written once for the shader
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
class EstimateCodeEmitter {
 public:
  using Value = Emitter::Value;

  explicit EstimateCodeEmitter(Emitter& emitter) : e_(emitter) {}

  Value Reciprocal(Value a, Value host) {
    const Value magnitude = With(IntOp::kAnd, a, kMagnitudeMask);
    const Value is_large = CompareWith(IntCompare::kGreater, magnitude, UINT32_C(0x7E7FFFFF));
    const Value finite = SelectConstant(is_large, 0, host);
    const Value is_negative_infinity = CompareWith(IntCompare::kEqual, a, kSign | kInfinity);
    const Value nonzero = SelectConstant(is_negative_infinity, kSign, finite);
    const Value signed_infinity = GetSignedInfinity(a);
    const Value result = ReplaceZero(magnitude, signed_infinity, nonzero);
    return KeepNaN(a, magnitude, result);
  }

  Value ReciprocalSquareRoot(Value a, Value host) {
    const Value magnitude = With(IntOp::kAnd, a, kMagnitudeMask);
    const Value is_infinity = CompareWith(IntCompare::kEqual, magnitude, kInfinity);
    const Value positive = SelectConstant(is_infinity, 0, host);
    const Value nonzero = ReplaceNegative(a, positive);
    const Value signed_infinity = GetSignedInfinity(a);
    const Value result = ReplaceZero(magnitude, signed_infinity, nonzero);
    return KeepNaN(a, magnitude, result);
  }

  Value SquareRoot(Value a, Value host) {
    const Value magnitude = With(IntOp::kAnd, a, kMagnitudeMask);
    const Value is_infinity = CompareWith(IntCompare::kEqual, magnitude, kInfinity);
    const Value positive = e_.Select(is_infinity, magnitude, host);
    const Value nonzero = ReplaceNegative(a, positive);
    const Value zero = With(IntOp::kAnd, a, kSign);
    const Value result = ReplaceZero(magnitude, zero, nonzero);
    return KeepNaN(a, magnitude, result);
  }

  Value Logarithm(Value a, Value host) {
    const Value magnitude = With(IntOp::kAnd, a, kMagnitudeMask);
    const Value is_one = CompareWith(IntCompare::kEqual, a, kOne);
    const Value finite = SelectConstant(is_one, 0, host);
    const Value is_infinity = CompareWith(IntCompare::kEqual, a, kInfinity);
    const Value positive = e_.Select(is_infinity, a, finite);
    const Value nonzero = ReplaceNegative(a, positive);
    const Value negative_infinity = e_.Constant(kSign | kInfinity);
    const Value result = ReplaceZero(magnitude, negative_infinity, nonzero);
    return KeepNaN(a, magnitude, result);
  }

  Value Exponent(Value a, Value host) {
    const Value magnitude = With(IntOp::kAnd, a, kMagnitudeMask);
    const Value exponent = With(IntOp::kShiftRight, magnitude, 23);
    const Value integer_exponent = e_.Constant(150);
    const Value fraction_bits = e_.Int(IntOp::kSubtract, integer_exponent, exponent);
    const Value shift = With(IntOp::kMin, fraction_bits, 31);
    const Value fraction_field = With(IntOp::kAnd, a, 0x7FFFFF);
    const Value mantissa = With(IntOp::kOr, fraction_field, UINT32_C(0x800000));
    const Value whole = e_.Int(IntOp::kShiftRight, mantissa, shift);
    const Value whole_mantissa = e_.Int(IntOp::kShiftLeft, whole, shift);
    const Value is_whole = e_.Compare(IntCompare::kEqual, whole_mantissa, mantissa);

    const Value sign_mask = With(IntOp::kSignedShiftRight, a, 31);
    const Value flipped = e_.Int(IntOp::kXor, whole, sign_mask);
    const Value signed_whole = e_.Int(IntOp::kSubtract, flipped, sign_mask);
    const Value biased = With(IntOp::kAdd, signed_whole, 127);
    const Value power = With(IntOp::kShiftLeft, biased, 23);
    const Value in_range = e_.Select(is_whole, power, host);

    const Value is_large = CompareWith(IntCompare::kSignedGreaterEqual, a, UINT32_C(0x43000000));
    const Value limited = SelectConstant(is_large, kInfinity, in_range);
    const Value is_small = CompareWith(IntCompare::kGreater, a, UINT32_C(0xC2FC0000));
    const Value nonzero = SelectConstant(is_small, 0, limited);
    const Value one = e_.Constant(kOne);
    const Value result = ReplaceZero(magnitude, one, nonzero);
    return KeepNaN(a, magnitude, result);
  }

 private:
  static constexpr u32 kSign = UINT32_C(0x80000000);
  static constexpr u32 kMagnitudeMask = UINT32_C(0x7FFFFFFF);
  static constexpr u32 kInfinity = UINT32_C(0x7F800000);
  static constexpr u32 kOne = UINT32_C(0x3F800000);
  static constexpr u32 kGeneratedNaN = UINT32_C(0xFFC00000);

  Value With(IntOp op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Int(op, a, constant);
  }

  Value CompareWith(IntCompare compare, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Compare(compare, a, constant);
  }

  Value SelectConstant(Value condition, u32 if_true, Value if_false) {
    const Value constant = e_.Constant(if_true);
    return e_.Select(condition, constant, if_false);
  }

  Value GetSignedInfinity(Value a) {
    const Value sign = With(IntOp::kAnd, a, kSign);
    return With(IntOp::kOr, sign, kInfinity);
  }

  Value ReplaceNegative(Value a, Value result) {
    const Value is_negative = CompareWith(IntCompare::kGreater, a, kSign);
    return SelectConstant(is_negative, kGeneratedNaN, result);
  }

  Value ReplaceZero(Value magnitude, Value zero_result, Value result) {
    const Value is_zero = CompareWith(IntCompare::kLess, magnitude, UINT32_C(0x800000));
    return e_.Select(is_zero, zero_result, result);
  }

  Value KeepNaN(Value a, Value magnitude, Value result) {
    const Value is_nan = CompareWith(IntCompare::kGreater, magnitude, kInfinity);
    return e_.Select(is_nan, a, result);
  }

  Emitter& e_;
};

}  // namespace rex::gpu::alu
