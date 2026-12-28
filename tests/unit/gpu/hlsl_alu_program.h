/**
 * @file        tests/unit/gpu/hlsl_alu_program.h
 * @brief       Microcode programs of one ALU operation and the draws that hold its inputs
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <span>
#include <string_view>
#include <vector>

#include <rex/types.h>

#include "hlsl_execution.h"

namespace rex::test {

inline constexpr size_t kRecordsPerDraw = 4;

enum class OpForm : rex::u8 {
  kVector,
  kScalar,
  kScalarPrevious,
  kDot,
};

struct Op {
  std::string_view name;
  OpForm form;
  shader_test::AluVectorOpcode vector_opcode = shader_test::AluVectorOpcode::kMax;
  shader_test::AluScalarOpcode scalar_opcode = shader_test::AluScalarOpcode::kRetainPrev;
};

inline constexpr Op kOps[] = {
    {"add", OpForm::kVector, shader_test::AluVectorOpcode::kAdd},
    {"mul", OpForm::kVector, shader_test::AluVectorOpcode::kMul},
    {"mad", OpForm::kVector, shader_test::AluVectorOpcode::kMad},
    {"frc", OpForm::kVector, shader_test::AluVectorOpcode::kFrc},
    {"max", OpForm::kVector, shader_test::AluVectorOpcode::kMax},
    {"min", OpForm::kVector, shader_test::AluVectorOpcode::kMin},
    {"cube", OpForm::kVector, shader_test::AluVectorOpcode::kCube},
    {"seq", OpForm::kVector, shader_test::AluVectorOpcode::kSeq},
    {"sgt", OpForm::kVector, shader_test::AluVectorOpcode::kSgt},
    {"sge", OpForm::kVector, shader_test::AluVectorOpcode::kSge},
    {"sne", OpForm::kVector, shader_test::AluVectorOpcode::kSne},
    {"cndeq", OpForm::kVector, shader_test::AluVectorOpcode::kCndEq},
    {"cndge", OpForm::kVector, shader_test::AluVectorOpcode::kCndGe},
    {"cndgt", OpForm::kVector, shader_test::AluVectorOpcode::kCndGt},
    {"dp4", OpForm::kDot, shader_test::AluVectorOpcode::kDp4},
    {"dp3", OpForm::kDot, shader_test::AluVectorOpcode::kDp3},
    {"adds", OpForm::kScalar, shader_test::AluVectorOpcode::kMax,
     shader_test::AluScalarOpcode::kAdds},
    {"subs", OpForm::kScalar, shader_test::AluVectorOpcode::kMax,
     shader_test::AluScalarOpcode::kSubs},
    {"muls", OpForm::kScalar, shader_test::AluVectorOpcode::kMax,
     shader_test::AluScalarOpcode::kMuls},
    {"maxs", OpForm::kScalar, shader_test::AluVectorOpcode::kMax,
     shader_test::AluScalarOpcode::kMaxs},
    {"mins", OpForm::kScalar, shader_test::AluVectorOpcode::kMax,
     shader_test::AluScalarOpcode::kMins},
    {"seqs", OpForm::kScalar, shader_test::AluVectorOpcode::kMax,
     shader_test::AluScalarOpcode::kSeqs},
    {"sgts", OpForm::kScalar, shader_test::AluVectorOpcode::kMax,
     shader_test::AluScalarOpcode::kSgts},
    {"sges", OpForm::kScalar, shader_test::AluVectorOpcode::kMax,
     shader_test::AluScalarOpcode::kSges},
    {"snes", OpForm::kScalar, shader_test::AluVectorOpcode::kMax,
     shader_test::AluScalarOpcode::kSnes},
    {"frcs", OpForm::kScalar, shader_test::AluVectorOpcode::kMax,
     shader_test::AluScalarOpcode::kFrcs},
    {"adds_prev", OpForm::kScalarPrevious, shader_test::AluVectorOpcode::kMax,
     shader_test::AluScalarOpcode::kAddsPrev},
    {"subs_prev", OpForm::kScalarPrevious, shader_test::AluVectorOpcode::kMax,
     shader_test::AluScalarOpcode::kSubsPrev},
    {"muls_prev", OpForm::kScalarPrevious, shader_test::AluVectorOpcode::kMax,
     shader_test::AluScalarOpcode::kMulsPrev},
    {"muls_prev2", OpForm::kScalarPrevious, shader_test::AluVectorOpcode::kMax,
     shader_test::AluScalarOpcode::kMulsPrev2},
};

inline const Op& FindOp(std::string_view name) {
  for (const Op& op : kOps) {
    if (op.name == name) {
      return op;
    }
  }
  FAIL("no program for the operation " << name);
  return kOps[0];
}

inline shader_test::Program MakeProgram(std::span<const shader_test::Alu> instructions) {
  shader_test::Program program;
  AddEndingExecs(program, instructions);
  return program;
}

inline shader_test::Program MakeOpProgram(const Op& op, bool is_saturated = false) {
  std::vector<shader_test::Alu> instructions;
  switch (op.form) {
    case OpForm::kVector:
      instructions.push_back(MakeConstantVector(op.vector_opcode));
      break;
    case OpForm::kDot:
      for (rex::u32 k = 0; k < kRecordsPerDraw; ++k) {
        instructions.push_back(MakeConstantVector(op.vector_opcode, 1u << k, 2 * k));
      }
      break;
    case OpForm::kScalar:
    case OpForm::kScalarPrevious:
      for (rex::u32 k = 0; k < kRecordsPerDraw; ++k) {
        if (op.form == OpForm::kScalarPrevious) {
          instructions.push_back(ToRegister(MakeConstantScalar(shader_test::AluScalarOpcode::kMaxs,
                                                               k, shader_test::kZ, shader_test::kZ),
                                            1));
        }
        instructions.push_back(ToExportComponent(
            MakeConstantScalar(op.scalar_opcode, k, shader_test::kX, shader_test::kY), k));
      }
      break;
  }
  for (shader_test::Alu& alu : instructions) {
    alu.vector_clamp = is_saturated && alu.export_data && alu.vector_mask;
    alu.scalar_clamp = is_saturated && alu.export_data && alu.scalar_mask;
  }
  return MakeProgram(instructions);
}

using OpInputs = std::array<rex::u32, 8>;

inline std::vector<HLSLStageDraw> MakeOpDraws(OpForm form, std::span<const OpInputs> records) {
  std::vector<HLSLStageDraw> draws((records.size() + kRecordsPerDraw - 1) / kRecordsPerDraw);
  for (size_t i = 0; i < draws.size(); ++i) {
    std::array<Bits4, 8> constants = {};
    for (size_t k = 0; k < kRecordsPerDraw && i * kRecordsPerDraw + k < records.size(); ++k) {
      const OpInputs& inputs = records[i * kRecordsPerDraw + k];
      switch (form) {
        case OpForm::kVector:
          for (size_t j = 0; j < 3; ++j) {
            constants[j][k] = inputs[j];
          }
          break;
        case OpForm::kScalar:
        case OpForm::kScalarPrevious:
          constants[k] = {inputs[0], inputs[1], inputs[2], 0};
          break;
        case OpForm::kDot:
          for (size_t j = 0; j < 4; ++j) {
            constants[2 * k][j] = inputs[j];
            constants[2 * k + 1][j] = inputs[4 + j];
          }
          break;
      }
    }
    for (const Bits4& constant : constants) {
      draws[i].constants.push_back(FromBits(constant));
    }
  }
  return draws;
}

inline shader_test::Alu MakeAddressedRead(rex::u32 destination, bool is_export, rex::u32 offset,
                                          rex::u32 mask) {
  shader_test::Alu alu = MakeMove(destination, is_export, offset, false, mask);
  alu.src1_swizzle =
      shader_test::AluSwizzle(shader_test::kX, shader_test::kX, shader_test::kX, shader_test::kX);
  alu.src2_swizzle =
      shader_test::AluSwizzle(shader_test::kX, shader_test::kX, shader_test::kX, shader_test::kX);
  alu.const_0_relative = true;
  alu.const_1_relative = true;
  alu.const_address_register_relative = true;
  return alu;
}

}  // namespace rex::test
