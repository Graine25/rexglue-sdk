/**
 * @file        tests/unit/gpu/shader_interpreter_test.cpp
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include "rex_test.h"

#include <algorithm>
#include <array>
#include <bit>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include <rex/types.h>
#include <rex/xenos/register.h>
#include <rex/xenos/ucode.h>

#include "gpu/xenos/pipeline/shader/interpreter.h"
#include "fake_title_context.h"
#include "test_memory.h"

namespace {

using rex::f32;
using rex::u32;

constexpr u32 kExecEnd = std::to_underlying(rex::xenos::ucode::ControlFlowOpcode::kExecEnd);
constexpr u32 kMulsc0 = std::to_underlying(rex::xenos::ucode::AluScalarOpcode::kMulsc0);

std::array<u32, 6> MulConstTempProgram(bool abs_constants) {
  std::array<u32, 6> ucode{};
  ucode[0] = 1 | (1 << 12);
  ucode[1] = kExecEnd << 12;
  ucode[3] = (static_cast<u32>(abs_constants) << 7) | (1 << 8) | (0b0001 << 20) | (kMulsc0 << 26);
  return ucode;
}

f32 RunMulConstTemp(bool abs_constants) {
  auto registers = std::make_unique<rex::xenos::RegisterFile>();
  (*registers)[rex::xenos::Register::SHADER_CONSTANT_000_W] = std::bit_cast<u32>(-2.0f);
  rex::test::FakeTitleContext title(rex::test::GetTestMemory());
  rex::gpu::ShaderInterpreter interpreter(*registers, title);
  interpreter.GetTempRegisters()[0] = 3.0f;
  const auto ucode = MulConstTempProgram(abs_constants);
  interpreter.SetShader(rex::xenos::ShaderType::kVertex, ucode.data());
  interpreter.Execute();
  return interpreter.GetTempRegisters()[4];
}

/** Runs one scalar operation on r0.w, its result written to r1.x. */
f32 RunScalarOnTemp(rex::xenos::ucode::AluScalarOpcode opcode, f32 operand) {
  std::array<u32, 6> ucode{};
  ucode[0] = 1 | (1 << 12);
  ucode[1] = kExecEnd << 12;
  ucode[3] = (1 << 8) | (0b0001 << 20) | (std::to_underlying(opcode) << 26);
  // The scalar operand is source 3, the temporary register r0, whose w a one operand op reads.
  ucode[5] = u32{1} << 29;
  auto registers = std::make_unique<rex::xenos::RegisterFile>();
  rex::test::FakeTitleContext title(rex::test::GetTestMemory());
  rex::gpu::ShaderInterpreter interpreter(*registers, title);
  std::fill_n(interpreter.GetTempRegisters(), 4, operand);
  interpreter.SetShader(rex::xenos::ShaderType::kVertex, ucode.data());
  interpreter.Execute();
  return interpreter.GetTempRegisters()[4];
}

u32 ScalarBits(rex::xenos::ucode::AluScalarOpcode opcode, f32 operand) {
  return std::bit_cast<u32>(RunScalarOnTemp(opcode, operand));
}

constexpr u32 kLoopStart = std::to_underlying(rex::xenos::ucode::ControlFlowOpcode::kLoopStart);
constexpr u32 kLoopEnd = std::to_underlying(rex::xenos::ucode::ControlFlowOpcode::kLoopEnd);
constexpr u32 kExec = std::to_underlying(rex::xenos::ucode::ControlFlowOpcode::kExec);
constexpr u32 kMax = std::to_underlying(rex::xenos::ucode::AluVectorOpcode::kMax);

/** A 48 bit control flow instruction, its low dword and its high 16 bits. */
struct ControlFlow {
  u32 low;
  u32 high;
};

ControlFlow LoopStart(u32 skip_address, u32 loop_id) {
  return {skip_address | (loop_id << 16), kLoopStart << 12};
}

ControlFlow LoopEnd(u32 body_address, u32 loop_id) {
  return {body_address | (loop_id << 16), kLoopEnd << 12};
}

/** An exec of ALU instructions only. */
ControlFlow Exec(u32 address, u32 count, bool end = false) {
  return {address | (count << 12), (end ? kExecEnd : kExec) << 12};
}

/** max r[dest + aL], c0, c0: copies c0 to the temporary dest relative to aL. */
std::array<u32, 3> CopyC0ToLoopRelative(u32 dest) {
  return {dest | (1 << 6) | (0b1111 << 16), 0, kMax << 24};
}

struct LoopConstantValue {
  u32 count;
  u32 start;
  rex::i32 step = 1;
};

/**
 * Runs control flow whose execs address the ALU instructions from 0, with c0 = 1 and the given
 * loop constants, and returns the 64 temporaries' x.
 */
std::array<f32, 64> RunLoops(std::span<const ControlFlow> control_flow,
                             std::span<const std::array<u32, 3>> alu,
                             std::span<const LoopConstantValue> loop_constants) {
  const u32 cf_pairs = static_cast<u32>((control_flow.size() + 1) / 2);
  std::vector<u32> ucode(size_t{3} * (cf_pairs + alu.size()));
  for (size_t i = 0; i < control_flow.size(); ++i) {
    ControlFlow cf = control_flow[i];
    // Exec addresses count instructions from the start of the shader, after the control flow.
    if ((cf.high >> 12) == kExec || (cf.high >> 12) == kExecEnd) {
      cf.low += cf_pairs;
    }
    u32* pair = &ucode[3 * (i / 2)];
    if (i & 1) {
      pair[1] |= cf.low << 16;
      pair[2] = (cf.low >> 16) | (cf.high << 16);
    } else {
      pair[0] = cf.low;
      pair[1] = cf.high;
    }
  }
  for (size_t i = 0; i < alu.size(); ++i) {
    std::copy(alu[i].begin(), alu[i].end(), &ucode[3 * (cf_pairs + i)]);
  }

  auto registers = std::make_unique<rex::xenos::RegisterFile>();
  for (u32 i = 0; i < 4; ++i) {
    (*registers)[std::to_underlying(rex::xenos::Register::SHADER_CONSTANT_000_X) + i] =
        std::bit_cast<u32>(1.0f);
  }
  for (size_t i = 0; i < loop_constants.size(); ++i) {
    rex::xenos::LoopConstant loop_constant{};
    loop_constant.count = loop_constants[i].count;
    loop_constant.start = loop_constants[i].start;
    loop_constant.step = loop_constants[i].step;
    (*registers)[std::to_underlying(rex::xenos::Register::SHADER_CONSTANT_LOOP_00) + i] =
        loop_constant.value;
  }
  rex::test::FakeTitleContext title(rex::test::GetTestMemory());
  rex::gpu::ShaderInterpreter interpreter(*registers, title);
  std::fill_n(interpreter.GetTempRegisters(), 64 * 4, 0.0f);
  interpreter.SetShader(rex::xenos::ShaderType::kVertex, ucode.data());
  interpreter.Execute();
  std::array<f32, 64> x;
  for (u32 i = 0; i < 64; ++i) {
    x[i] = interpreter.GetTempRegisters()[size_t{i} * 4];
  }
  return x;
}

/** The temporaries the loops wrote, those whose x is 1. */
std::vector<u32> WrittenTemps(const std::array<f32, 64>& x) {
  std::vector<u32> written;
  for (u32 i = 0; i < 64; ++i) {
    if (x[i] == 1.0f) {
      written.push_back(i);
    }
  }
  return written;
}

}  // namespace

REX_TEST_CASE("A scalar constant and temp operation takes the absolute value of both operands",
              "[gpu][shader][interpreter]") {
  CHECK(RunMulConstTemp(true) == 6.0f);
}

REX_TEST_CASE(
    "A scalar constant and temp operation keeps the operand signs without the absolute flag",
    "[gpu][shader][interpreter]") {
  CHECK(RunMulConstTemp(false) == -6.0f);
}

REX_TEST_CASE("Transcendental results are rounded to 21 mantissa bits, halfway away from zero",
              "[gpu][shader][interpreter]") {
  using rex::xenos::ucode::AluScalarOpcode;
  // 1 / 3 is 0x3EAAAAAB as a float. Its two lowest bits, 0b11, are past the 21 kept bits, so the
  // result rounds up, away from zero.
  CHECK(ScalarBits(AluScalarOpcode::kRcp, 3.0f) == 0x3EAAAAACu);
  CHECK(ScalarBits(AluScalarOpcode::kRcp, -3.0f) == 0xBEAAAAACu);
  CHECK(ScalarBits(AluScalarOpcode::kRcpc, 3.0f) == 0x3EAAAAACu);
  CHECK(ScalarBits(AluScalarOpcode::kRcpf, 3.0f) == 0x3EAAAAACu);
  // The square root of 2 is 0x3FB504F3.
  CHECK(ScalarBits(AluScalarOpcode::kSqrt, 2.0f) == 0x3FB504F4u);
  // The host's exp2 may differ by an ulp, but the result keeps only 21 mantissa bits.
  CHECK((ScalarBits(AluScalarOpcode::kExp, 0.5f) & 3u) == 0);
  // 1 / sqrt(3) is 0x3F13CD3A: 0b10 is halfway, which rounds up.
  CHECK(ScalarBits(AluScalarOpcode::kRsq, 3.0f) == 0x3F13CD3Cu);
  // Results that fit in 21 bits are unchanged.
  CHECK(RunScalarOnTemp(AluScalarOpcode::kRcp, 2.0f) == 0.5f);
  CHECK(RunScalarOnTemp(AluScalarOpcode::kLog, 8.0f) == 3.0f);
  CHECK(RunScalarOnTemp(AluScalarOpcode::kRsq, 4.0f) == 0.5f);
  // Infinity stays infinity.
  CHECK(ScalarBits(AluScalarOpcode::kRcp, 0.0f) == 0x7F800000u);
}

REX_TEST_CASE("aL is the counter of the loop that is running", "[gpu][shader][interpreter]") {
  const std::array control_flow{LoopStart(3, 0), Exec(0, 1), LoopEnd(1, 0), Exec(0, 0, true)};
  const std::vector<std::array<u32, 3>> alu{CopyC0ToLoopRelative(0)};
  const std::array loops{LoopConstantValue{3, 5}};
  CHECK(WrittenTemps(RunLoops(control_flow, alu, loops)) == std::vector<u32>{5, 6, 7});
}

REX_TEST_CASE("Each loop frees its level of the loop stack when it ends",
              "[gpu][shader][interpreter]") {
  // Four loops one after another fill the four levels unless each frees its own.
  const std::array control_flow{LoopStart(3, 0), Exec(0, 1),       LoopEnd(1, 0),   LoopStart(6, 1),
                                Exec(0, 1),      LoopEnd(4, 1),    LoopStart(9, 2), Exec(0, 1),
                                LoopEnd(7, 2),   LoopStart(12, 3), Exec(0, 1),      LoopEnd(10, 3),
                                Exec(0, 0, true)};
  const std::vector<std::array<u32, 3>> alu{CopyC0ToLoopRelative(0)};
  const std::array loops{LoopConstantValue{1, 10}, LoopConstantValue{1, 20},
                         LoopConstantValue{1, 30}, LoopConstantValue{1, 40}};
  CHECK(WrittenTemps(RunLoops(control_flow, alu, loops)) == std::vector<u32>{10, 20, 30, 40});
}

REX_TEST_CASE("A loop with a count of 0 takes no level of the loop stack",
              "[gpu][shader][interpreter]") {
  const std::array control_flow{LoopStart(3, 0), Exec(0, 1),    LoopEnd(1, 0),   LoopStart(6, 1),
                                Exec(0, 1),      LoopEnd(4, 1), Exec(0, 0, true)};
  const std::vector<std::array<u32, 3>> alu{CopyC0ToLoopRelative(0)};
  const std::array loops{LoopConstantValue{0, 3}, LoopConstantValue{1, 9}};
  CHECK(WrittenTemps(RunLoops(control_flow, alu, loops)) == std::vector<u32>{9});
}

REX_TEST_CASE("aL returns to the outer loop's counter when an inner loop ends",
              "[gpu][shader][interpreter]") {
  // The outer loop writes r[aL] and r[aL + 40] around an inner loop that writes r[aL + 20].
  const std::array control_flow{LoopStart(7, 0), Exec(0, 1), LoopStart(5, 1), Exec(1, 1),
                                LoopEnd(3, 1),   Exec(2, 1), LoopEnd(1, 0),   Exec(0, 0, true)};
  const std::vector<std::array<u32, 3>> alu{CopyC0ToLoopRelative(0), CopyC0ToLoopRelative(20),
                                            CopyC0ToLoopRelative(40)};
  const std::array loops{LoopConstantValue{2, 4}, LoopConstantValue{1, 10}};
  CHECK(WrittenTemps(RunLoops(control_flow, alu, loops)) == std::vector<u32>{4, 5, 30, 44, 45});
}
