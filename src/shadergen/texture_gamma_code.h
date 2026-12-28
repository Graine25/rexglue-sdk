/**
 * @file        shadergen/texture_gamma_code.h
 * @brief       The shader code steps of the gamma curves of a Xenos texture fetch.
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
class TextureGammaCodeEmitter {
 public:
  using Value = Emitter::Value;

  explicit TextureGammaCodeEmitter(Emitter& emitter) : e_(emitter) {}

  Value Byte(Value code) {
    const Value quarter_raised = With(alu::IntOp::kAdd, code, 2);
    const Value quarter = With(alu::IntOp::kShiftRight, quarter_raised, 2);
    const Value half_raised = With(alu::IntOp::kSubtract, code, 31);
    const Value half = With(alu::IntOp::kShiftRight, half_raised, 1);
    const Value whole = With(alu::IntOp::kSubtract, code, 64);
    const Value doubled = With(alu::IntOp::kShiftLeft, code, 1);
    const Value twice = With(alu::IntOp::kSubtract, doubled, 255);
    const Value is_below_192 = IsWith(alu::IntCompare::kLess, code, 192);
    const Value from_96 = e_.Select(is_below_192, whole, twice);
    const Value is_below_96 = IsWith(alu::IntCompare::kLess, code, 96);
    const Value from_64 = e_.Select(is_below_96, half, from_96);
    const Value is_below_64 = IsWith(alu::IntCompare::kLess, code, 64);
    return e_.Select(is_below_64, quarter, from_64);
  }

  Value Unit(Value unit) {
    const Value high = With(alu::IntOp::kShiftRight, unit, 6);
    const Value doubled = With(alu::IntOp::kShiftLeft, high, 1);
    const Value twice = With(alu::IntOp::kSubtract, doubled, 255);
    const Value quadrupled = With(alu::IntOp::kShiftLeft, high, 2);
    const Value four_times = With(alu::IntOp::kSubtract, quadrupled, 1020);
    const Value octupled = With(alu::IntOp::kShiftLeft, high, 3);
    const Value eight_times = With(alu::IntOp::kSubtract, octupled, 4080);
    const Value is_below_768 = IsWith(alu::IntCompare::kLess, high, 768);
    const Value from_384 = e_.Select(is_below_768, four_times, eight_times);
    const Value is_below_384 = IsWith(alu::IntCompare::kLess, high, 384);
    const Value from_256 = e_.Select(is_below_384, twice, from_384);
    const Value is_below_256 = IsWith(alu::IntCompare::kLess, high, 256);
    const Value linear = e_.Select(is_below_256, high, from_256);
    return With(alu::IntOp::kAnd, linear, 0xFFF);
  }

  Value Bytes(Value word) {
    const Value low_byte = With(alu::IntOp::kAnd, word, 0xFF);
    Value result = Byte(low_byte);
    for (u32 shift = 8; shift < 32; shift += 8) {
      const Value at_0 = With(alu::IntOp::kShiftRight, word, shift);
      const Value code = With(alu::IntOp::kAnd, at_0, 0xFF);
      const Value linear = Byte(code);
      const Value placed = With(alu::IntOp::kShiftLeft, linear, shift);
      result = e_.Int(alu::IntOp::kOr, result, placed);
    }
    return result;
  }

  Value Units(Value word) {
    const Value low_unit = With(alu::IntOp::kAnd, word, 0xFFFF);
    const Value low_linear = Unit(low_unit);
    const Value low = With(alu::IntOp::kShiftLeft, low_linear, 4);
    const Value high_unit = With(alu::IntOp::kShiftRight, word, 16);
    const Value high_linear = Unit(high_unit);
    const Value high = With(alu::IntOp::kShiftLeft, high_linear, 20);
    return e_.Int(alu::IntOp::kOr, low, high);
  }

 private:
  Value With(alu::IntOp op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Int(op, a, constant);
  }

  Value IsWith(alu::IntCompare op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Compare(op, a, constant);
  }

  Emitter& e_;
};

}  // namespace rex::gpu::fetch
