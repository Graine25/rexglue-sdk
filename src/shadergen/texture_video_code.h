/**
 * @file        shadergen/texture_video_code.h
 * @brief       The shader code steps of the channels of the Xenos MPEG texture formats.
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
class TextureVideoCodeEmitter {
 public:
  using Value = Emitter::Value;

  explicit TextureVideoCodeEmitter(Emitter& emitter) : e_(emitter) {}

  Value ClampMPEG(Value channel) {
    const Value flipped = With(alu::IntOp::kXor, channel, 0x8000);
    const Value value = With(alu::IntOp::kSubtract, flipped, 0x8000);
    const Value above_lowest = With(alu::IntOp::kSignedMax, value, UINT32_C(0xFFFFFF00));
    const Value highest = e_.Constant(255);
    const Value past_highest = e_.Constant(256);
    const Value is_past =
        e_.Compare(alu::IntCompare::kSignedGreaterEqual, above_lowest, past_highest);
    const Value clamped = e_.Select(is_past, highest, above_lowest);
    return With(alu::IntOp::kAnd, clamped, 0xFFFF);
  }

  Value GammaBytesMPEG(Value channel) {
    const Value zero = e_.Constant(0);
    const Value high_bit = With(alu::IntOp::kAnd, channel, 0x8000);
    const Value has_high = e_.Compare(alu::IntCompare::kNotEqual, high_bit, zero);
    const Value high_byte = e_.Constant(0xFF00);
    const Value high = e_.Select(has_high, high_byte, zero);
    const Value low_bit = With(alu::IntOp::kAnd, channel, 0x80);
    const Value has_low = e_.Compare(alu::IntCompare::kNotEqual, low_bit, zero);
    const Value low_byte = e_.Constant(0xFF);
    const Value low = e_.Select(has_low, low_byte, zero);
    return e_.Int(alu::IntOp::kOr, high, low);
  }

 private:
  Value With(alu::IntOp op, Value a, u32 b) {
    const Value constant = e_.Constant(b);
    return e_.Int(op, a, constant);
  }

  Emitter& e_;
};

}  // namespace rex::gpu::fetch
