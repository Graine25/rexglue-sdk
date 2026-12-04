/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#include "gpu/xenos/pipeline/shader/interpreter.h"

#include <cfloat>
#include <cmath>
#include <cstring>
#include <bit>
#include <rex/assert.h>
#include "gpu/xenos/physical_memory.h"
#include <rex/xenos/register.h>
#include <rex/xenos/fetch.h>
#include <rex/xenos/format.h>
#include <rex/xenos/state.h>
#include <rex/math.h>
#include <rex/types.h>

namespace rex::gpu {

void ShaderInterpreter::Execute() {
  // For more consistency between invocations in case of a malformed shader.
  state_.Reset();

  const u32* bool_constants =
      &register_file_[std::to_underlying(xenos::Register::SHADER_CONSTANT_BOOL_000_031)];

  bool exec_ended = false;
  u32 cf_index_next = 1;
  for (u32 cf_index = 0; !exec_ended; cf_index = cf_index_next) {
    cf_index_next = cf_index + 1;

    const u32* cf_pair = &ucode_[3 * (cf_index >> 1)];
    xenos::ucode::ControlFlowInstruction cf_instr;
    if (cf_index & 1) {
      cf_instr.dword_0 = (cf_pair[1] >> 16) | (cf_pair[2] << 16);
      cf_instr.dword_1 = cf_pair[2] >> 16;
    } else {
      cf_instr.dword_0 = cf_pair[0];
      cf_instr.dword_1 = cf_pair[1] & 0xFFFF;
    }

    xenos::ucode::ControlFlowOpcode cf_opcode = cf_instr.GetOpcode();
    switch (cf_opcode) {
      case xenos::ucode::ControlFlowOpcode::kNop: {
      } break;

      case xenos::ucode::ControlFlowOpcode::kExec:
      case xenos::ucode::ControlFlowOpcode::kExecEnd:
      case xenos::ucode::ControlFlowOpcode::kCondExec:
      case xenos::ucode::ControlFlowOpcode::kCondExecEnd:
      case xenos::ucode::ControlFlowOpcode::kCondExecPred:
      case xenos::ucode::ControlFlowOpcode::kCondExecPredEnd:
      case xenos::ucode::ControlFlowOpcode::kCondExecPredClean:
      case xenos::ucode::ControlFlowOpcode::kCondExecPredCleanEnd: {
        xenos::ucode::ControlFlowExecInstruction cf_exec =
            *reinterpret_cast<const xenos::ucode::ControlFlowExecInstruction*>(&cf_instr);

        switch (cf_opcode) {
          case xenos::ucode::ControlFlowOpcode::kCondExec:
          case xenos::ucode::ControlFlowOpcode::kCondExecEnd:
          case xenos::ucode::ControlFlowOpcode::kCondExecPredClean:
          case xenos::ucode::ControlFlowOpcode::kCondExecPredCleanEnd: {
            const xenos::ucode::ControlFlowCondExecInstruction cf_cond_exec =
                *reinterpret_cast<const xenos::ucode::ControlFlowCondExecInstruction*>(&cf_exec);
            u32 bool_address = cf_cond_exec.GetBoolAddress();
            if (cf_cond_exec.GetCondition() !=
                ((bool_constants[bool_address >> 5] & (UINT32_C(1) << (bool_address & 31))) != 0)) {
              continue;
            }
          } break;
          case xenos::ucode::ControlFlowOpcode::kCondExecPred:
          case xenos::ucode::ControlFlowOpcode::kCondExecPredEnd: {
            const xenos::ucode::ControlFlowCondExecPredInstruction cf_cond_exec_pred =
                *reinterpret_cast<const xenos::ucode::ControlFlowCondExecPredInstruction*>(
                    &cf_exec);
            if (cf_cond_exec_pred.GetCondition() != state_.predicate) {
              continue;
            }
          } break;
          default:
            break;
        }

        for (u32 exec_index = 0; exec_index < cf_exec.GetCount(); ++exec_index) {
          const u32* exec_instruction = &ucode_[3 * (cf_exec.GetAddress() + exec_index)];
          if ((cf_exec.GetSequence() >> (exec_index << 1)) & 0b01) {
            const xenos::ucode::FetchInstruction& fetch_instr =
                *reinterpret_cast<const xenos::ucode::FetchInstruction*>(exec_instruction);
            if (fetch_instr.IsPredicated() &&
                fetch_instr.GetPredicateCondition() != state_.predicate) {
              continue;
            }
            if (fetch_instr.GetOpcode() == xenos::ucode::FetchOpcode::kVertexFetch) {
              ExecuteVertexFetchInstruction(fetch_instr.GetVertexFetch());
            } else {
              // Not supporting texture fetching (very complex).
              float zero_result[4] = {};
              StoreFetchResult(fetch_instr.GetDest(), fetch_instr.IsDestRelative(),
                               fetch_instr.GetDestSwizzle(), zero_result);
            }
          } else {
            const xenos::ucode::AluInstruction& alu_instr =
                *reinterpret_cast<const xenos::ucode::AluInstruction*>(exec_instruction);
            if (alu_instr.IsPredicated() && alu_instr.GetPredicateCondition() != state_.predicate) {
              continue;
            }
            ExecuteAluInstruction(alu_instr);
          }
        }

        if (xenos::ucode::IsControlFlowOpcodeEnd(cf_opcode)) {
          exec_ended = true;
        }
      } break;

      case xenos::ucode::ControlFlowOpcode::kLoopStart: {
        xenos::ucode::ControlFlowLoopStartInstruction cf_loop_start =
            *reinterpret_cast<const xenos::ucode::ControlFlowLoopStartInstruction*>(&cf_instr);
        REX_ASSERT(state_.loop_stack_depth < 4);
        if (state_.loop_stack_depth >= 4) {
          cf_index_next = cf_loop_start.GetAddress();
          continue;
        }
        auto loop_constant = register_file_.Get<xenos::LoopConstant>(
            std::to_underlying(xenos::Register::SHADER_CONSTANT_LOOP_00) +
            cf_loop_start.GetLoopID());
        state_.loop_constants[state_.loop_stack_depth] = loop_constant;
        u32& loop_iterator_ref = state_.loop_iterators[state_.loop_stack_depth];
        if (!cf_loop_start.IsRepeat()) {
          loop_iterator_ref = 0;
        }
        if (loop_iterator_ref >= loop_constant.count) {
          cf_index_next = cf_loop_start.GetAddress();
          continue;
        }
        ++state_.loop_stack_depth;
      } break;

      case xenos::ucode::ControlFlowOpcode::kLoopEnd: {
        REX_ASSERT(state_.loop_stack_depth);
        if (!state_.loop_stack_depth) {
          continue;
        }
        xenos::ucode::ControlFlowLoopEndInstruction cf_loop_end =
            *reinterpret_cast<const xenos::ucode::ControlFlowLoopEndInstruction*>(&cf_instr);
        xenos::LoopConstant loop_constant = state_.loop_constants[state_.loop_stack_depth - 1];
        REX_ASSERT(!std::memcmp(
            &loop_constant,
            &register_file_[std::to_underlying(xenos::Register::SHADER_CONSTANT_LOOP_00) +
                            cf_loop_end.GetLoopID()],
            sizeof(loop_constant)));
        u32 loop_iterator = ++state_.loop_iterators[state_.loop_stack_depth - 1];
        if (loop_iterator < loop_constant.count &&
            (!cf_loop_end.IsPredicatedBreak() || cf_loop_end.GetCondition() != state_.predicate)) {
          cf_index_next = cf_loop_end.GetAddress();
          continue;
        }
        --state_.loop_stack_depth;
      } break;

      case xenos::ucode::ControlFlowOpcode::kCondCall: {
        REX_ASSERT(state_.call_stack_depth < 4);
        if (state_.call_stack_depth >= 4) {
          continue;
        }
        const xenos::ucode::ControlFlowCondCallInstruction cf_cond_call =
            *reinterpret_cast<const xenos::ucode::ControlFlowCondCallInstruction*>(&cf_instr);
        if (!cf_cond_call.IsUnconditional()) {
          if (cf_cond_call.IsPredicated()) {
            if (cf_cond_call.GetCondition() != state_.predicate) {
              continue;
            }
          } else {
            u32 bool_address = cf_cond_call.GetBoolAddress();
            if (cf_cond_call.GetCondition() !=
                ((bool_constants[bool_address >> 5] & (UINT32_C(1) << (bool_address & 31))) != 0)) {
              continue;
            }
          }
        }
        state_.call_return_addresses[state_.call_stack_depth++] = cf_index + 1;
        cf_index_next = cf_cond_call.GetAddress();
      } break;

      case xenos::ucode::ControlFlowOpcode::kReturn: {
        // No stack depth assertion - skipping the return is a well-defined
        // behavior for `return` outside a function call.
        if (!state_.call_stack_depth) {
          continue;
        }
        cf_index_next = state_.call_return_addresses[--state_.call_stack_depth];
      } break;

      case xenos::ucode::ControlFlowOpcode::kCondJmp: {
        const xenos::ucode::ControlFlowCondJmpInstruction cf_cond_jmp =
            *reinterpret_cast<const xenos::ucode::ControlFlowCondJmpInstruction*>(&cf_instr);
        if (!cf_cond_jmp.IsUnconditional()) {
          if (cf_cond_jmp.IsPredicated()) {
            if (cf_cond_jmp.GetCondition() != state_.predicate) {
              continue;
            }
          } else {
            u32 bool_address = cf_cond_jmp.GetBoolAddress();
            if (cf_cond_jmp.GetCondition() !=
                ((bool_constants[bool_address >> 5] & (UINT32_C(1) << (bool_address & 31))) != 0)) {
              continue;
            }
          }
        }
        cf_index_next = cf_cond_jmp.GetAddress();
      } break;

      case xenos::ucode::ControlFlowOpcode::kAlloc: {
        if (export_sink_) {
          const xenos::ucode::ControlFlowAllocInstruction& cf_alloc =
              *reinterpret_cast<const xenos::ucode::ControlFlowAllocInstruction*>(&cf_instr);
          export_sink_->AllocExport(cf_alloc.GetAllocType(), cf_alloc.GetSize());
        }
      } break;

      case xenos::ucode::ControlFlowOpcode::kMarkVSFetchDone: {
      } break;

      default:
        REX_UNHANDLED_CASE(cf_opcode);
    }
  }
}

const std::array<float, 4> ShaderInterpreter::GetFloatConstant(u32 address, bool is_relative,
                                                               bool relative_address_is_a0) const {
  i32 index = i32(address);
  if (is_relative) {
    index += relative_address_is_a0 ? state_.address_register : state_.GetLoopAddress();
  }
  if (index < 0) {
    return std::array<float, 4>();
  }
  auto base_and_size_minus_1 = register_file_.Get<xenos::reg::SQ_VS_CONST>(
      shader_type_ == xenos::ShaderType::kVertex
          ? std::to_underlying(xenos::Register::SQ_VS_CONST)
          : std::to_underlying(xenos::Register::SQ_PS_CONST));
  if (u32(index) > base_and_size_minus_1.size) {
    return std::array<float, 4>();
  }
  index += base_and_size_minus_1.base;
  if (index >= 512) {
    return std::array<float, 4>();
  }
  std::array<float, 4> value;
  std::memcpy(
      value.data(),
      &register_file_[std::to_underlying(xenos::Register::SHADER_CONSTANT_000_X) + 4 * index],
      sizeof(float) * 4);
  return value;
}

// Saturates overflow from finite operands, or steps a result that rounded away
// from zero back toward it.
static float RoundTowardZero(float rounded, bool rounded_away, float a, float b) {
  if (std::isinf(rounded) && std::isfinite(a) && std::isfinite(b)) {
    return std::copysign(FLT_MAX, rounded);
  }
  return rounded_away ? std::nextafter(rounded, 0.0f) : rounded;
}

float ShaderInterpreter::AluAdd(float a, float b) const {
  float sum = a + b;
  if (!settings_.alu_round_toward_zero.Get()) {
    return sum;
  }
  // Two-sum error of the rounded sum, exact unless it overflowed.
  float b_rounded = sum - a;
  float error = (a - (sum - b_rounded)) + (b - b_rounded);
  return RoundTowardZero(sum, sum != 0.0f && error != 0.0f && (error < 0.0f) != (sum < 0.0f), a, b);
}

float ShaderInterpreter::AluSubtract(float a, float b) const {
  return settings_.alu_round_toward_zero.Get() ? AluAdd(a, -b) : a - b;
}

float ShaderInterpreter::AluMultiply(float a, float b) const {
  float product = a * b;
  if (!settings_.alu_round_toward_zero.Get()) {
    return product;
  }
  // The product of two floats is exact as a double.
  return RoundTowardZero(product, std::abs(double(product)) > std::abs(double(a) * double(b)), a,
                         b);
}

void ShaderInterpreter::ExecuteAluInstruction(xenos::ucode::AluInstruction instr) {
  // Vector operation.
  float vector_result[4] = {};
  xenos::ucode::AluVectorOpcode vector_opcode = instr.GetVectorOpcode();
  const xenos::ucode::AluVectorOpcodeTraits& vector_opcode_info =
      xenos::ucode::GetAluVectorOpcodeTraits(vector_opcode);
  u32 vector_result_write_mask = instr.GetVectorOpResultWriteMask();
  if (vector_result_write_mask || vector_opcode_info.changed_state) {
    float vector_operands[3][4];
    for (u32 i = 0; i < 3; ++i) {
      if (!vector_opcode_info.operand_components_used[i]) {
        continue;
      }
      const float* vector_src_ptr;
      u32 vector_src_register = instr.GetSrcReg(1 + i);
      bool vector_src_absolute = false;
      std::array<float, 4> vector_src_float_constant;
      if (instr.IsSrcTemp(1 + i)) {
        vector_src_ptr =
            GetTempRegister(xenos::ucode::AluInstruction::GetSrcTempReg(vector_src_register),
                            xenos::ucode::AluInstruction::IsSrcTempRelative(vector_src_register));
        vector_src_absolute =
            xenos::ucode::AluInstruction::IsSrcTempValueAbsolute(vector_src_register);
      } else {
        vector_src_float_constant =
            GetFloatConstant(vector_src_register, instr.IsSrcConstAddressed(1 + i),
                             instr.IsConstAddressRegisterRelative());
        vector_src_ptr = vector_src_float_constant.data();
      }
      u32 vector_src_absolute_mask = ~(u32(vector_src_absolute) << 31);
      u32 vector_src_negate_bit = u32(instr.IsSrcNegated(1 + i)) << 31;
      u32 vector_src_swizzle = instr.GetSrcSwizzle(1 + i);
      for (u32 j = 0; j < 4; ++j) {
        float vector_src_component =
            FlushDenormal(vector_src_ptr[xenos::ucode::AluInstruction::GetSwizzledComponentIndex(
                vector_src_swizzle, j)]);
        *reinterpret_cast<u32*>(&vector_src_component) =
            (*reinterpret_cast<const u32*>(&vector_src_component) & vector_src_absolute_mask) ^
            vector_src_negate_bit;
        vector_operands[i][j] = vector_src_component;
      }
    }

    bool replicate_vector_result_x = false;
    switch (vector_opcode) {
      case xenos::ucode::AluVectorOpcode::kAdd: {
        for (u32 i = 0; i < 4; ++i) {
          vector_result[i] = AluAdd(vector_operands[0][i], vector_operands[1][i]);
        }
      } break;
      case xenos::ucode::AluVectorOpcode::kMul: {
        for (u32 i = 0; i < 4; ++i) {
          // Direct3D 9 behavior (0 or denormal * anything = +0).
          vector_result[i] = (vector_operands[0][i] && vector_operands[1][i])
                                 ? AluMultiply(vector_operands[0][i], vector_operands[1][i])
                                 : 0.0f;
        }
      } break;
      case xenos::ucode::AluVectorOpcode::kMax: {
        for (u32 i = 0; i < 4; ++i) {
          vector_result[i] = std::isgreaterequal(vector_operands[0][i], vector_operands[1][i])
                                 ? vector_operands[0][i]
                                 : vector_operands[1][i];
        }
      } break;
      case xenos::ucode::AluVectorOpcode::kMin: {
        for (u32 i = 0; i < 4; ++i) {
          vector_result[i] = std::isless(vector_operands[0][i], vector_operands[1][i])
                                 ? vector_operands[0][i]
                                 : vector_operands[1][i];
        }
      } break;
      case xenos::ucode::AluVectorOpcode::kSeq: {
        for (u32 i = 0; i < 4; ++i) {
          vector_result[i] = float(vector_operands[0][i] == vector_operands[1][i]);
        }
      } break;
      case xenos::ucode::AluVectorOpcode::kSgt: {
        for (u32 i = 0; i < 4; ++i) {
          vector_result[i] = float(std::isgreater(vector_operands[0][i], vector_operands[1][i]));
        }
      } break;
      case xenos::ucode::AluVectorOpcode::kSge: {
        for (u32 i = 0; i < 4; ++i) {
          vector_result[i] =
              float(std::isgreaterequal(vector_operands[0][i], vector_operands[1][i]));
        }
      } break;
      case xenos::ucode::AluVectorOpcode::kSne: {
        for (u32 i = 0; i < 4; ++i) {
          vector_result[i] = float(vector_operands[0][i] != vector_operands[1][i]);
        }
      } break;
      case xenos::ucode::AluVectorOpcode::kFrc: {
        for (u32 i = 0; i < 4; ++i) {
          vector_result[i] = AluSubtract(vector_operands[0][i], std::floor(vector_operands[0][i]));
        }
      } break;
      case xenos::ucode::AluVectorOpcode::kTrunc: {
        for (u32 i = 0; i < 4; ++i) {
          vector_result[i] = std::trunc(vector_operands[0][i]);
        }
      } break;
      case xenos::ucode::AluVectorOpcode::kFloor: {
        for (u32 i = 0; i < 4; ++i) {
          vector_result[i] = std::floor(vector_operands[0][i]);
        }
      } break;
      case xenos::ucode::AluVectorOpcode::kMad: {
        for (u32 i = 0; i < 4; ++i) {
          // Direct3D 9 behavior (0 or denormal * anything = +0).
          // Doing the addition rather than conditional assignment even for zero
          // operands because +0 + -0 must be +0.
          vector_result[i] = AluAdd((vector_operands[0][i] && vector_operands[1][i])
                                        ? AluMultiply(vector_operands[0][i], vector_operands[1][i])
                                        : 0.0f,
                                    vector_operands[2][i]);
        }
      } break;
      case xenos::ucode::AluVectorOpcode::kCndEq: {
        for (u32 i = 0; i < 4; ++i) {
          vector_result[i] =
              vector_operands[0][i] == 0.0f ? vector_operands[1][i] : vector_operands[2][i];
        }
      } break;
      case xenos::ucode::AluVectorOpcode::kCndGe: {
        for (u32 i = 0; i < 4; ++i) {
          vector_result[i] = std::isgreaterequal(vector_operands[0][i], 0.0f)
                                 ? vector_operands[1][i]
                                 : vector_operands[2][i];
        }
      } break;
      case xenos::ucode::AluVectorOpcode::kCndGt: {
        for (u32 i = 0; i < 4; ++i) {
          vector_result[i] = std::isgreater(vector_operands[0][i], 0.0f) ? vector_operands[1][i]
                                                                         : vector_operands[2][i];
        }
      } break;
      case xenos::ucode::AluVectorOpcode::kDp4: {
        vector_result[0] = 0.0f;
        for (u32 i = 0; i < 4; ++i) {
          // Direct3D 9 behavior (0 or denormal * anything = +0).
          // Doing the addition even for zero operands because +0 + -0 must be
          // +0.
          vector_result[0] += (vector_operands[0][i] && vector_operands[1][i])
                                  ? vector_operands[0][i] * vector_operands[1][i]
                                  : 0.0f;
        }
        replicate_vector_result_x = true;
      } break;
      case xenos::ucode::AluVectorOpcode::kDp3: {
        vector_result[0] = 0.0f;
        for (u32 i = 0; i < 3; ++i) {
          // Direct3D 9 behavior (0 or denormal * anything = +0).
          // Doing the addition even for zero operands because +0 + -0 must be
          // +0.
          vector_result[0] += (vector_operands[0][i] && vector_operands[1][i])
                                  ? vector_operands[0][i] * vector_operands[1][i]
                                  : 0.0f;
        }
        replicate_vector_result_x = true;
      } break;
      case xenos::ucode::AluVectorOpcode::kDp2Add: {
        // Doing the addition even for zero operands because +0 + -0 must be +0.
        vector_result[0] = 0.0f;
        for (u32 i = 0; i < 2; ++i) {
          // Direct3D 9 behavior (0 or denormal * anything = +0).
          vector_result[0] += (vector_operands[0][i] && vector_operands[1][i])
                                  ? vector_operands[0][i] * vector_operands[1][i]
                                  : 0.0f;
        }
        vector_result[0] += vector_operands[2][0];
        replicate_vector_result_x = true;
      } break;
      case xenos::ucode::AluVectorOpcode::kCube: {
        // Operand [0] is .z_xy.
        float x = vector_operands[0][2];
        float y = vector_operands[0][3];
        float z = vector_operands[0][0];
        float x_abs = std::abs(x), y_abs = std::abs(y), z_abs = std::abs(z);
        // Result is T coordinate, S coordinate, 2 * major axis, face ID.
        if (z_abs >= x_abs && z_abs >= y_abs) {
          bool z_negative = std::isless(z, 0.0f);
          vector_result[0] = -y;
          vector_result[1] = z_negative ? -x : x;
          vector_result[2] = z;
          vector_result[3] = z_negative ? 5.0f : 4.0f;
        } else if (y_abs >= x_abs) {
          bool y_negative = std::isless(y, 0.0f);
          vector_result[0] = y_negative ? -z : z;
          vector_result[1] = x;
          vector_result[2] = y;
          vector_result[3] = y_negative ? 3.0f : 2.0f;
        } else {
          bool x_negative = std::isless(x, 0.0f);
          vector_result[0] = -y;
          vector_result[1] = x_negative ? z : -z;
          vector_result[2] = x;
          vector_result[3] = x_negative ? 1.0f : 0.0f;
        }
        vector_result[2] *= 2.0f;
      } break;
      case xenos::ucode::AluVectorOpcode::kMax4: {
        if (std::isgreaterequal(vector_operands[0][0], vector_operands[0][1]) &&
            std::isgreaterequal(vector_operands[0][0], vector_operands[0][2]) &&
            std::isgreaterequal(vector_operands[0][0], vector_operands[0][3])) {
          vector_result[0] = vector_operands[0][0];
        } else if (std::isgreaterequal(vector_operands[0][1], vector_operands[0][2]) &&
                   std::isgreaterequal(vector_operands[0][1], vector_operands[0][3])) {
          vector_result[0] = vector_operands[0][1];
        } else if (std::isgreaterequal(vector_operands[0][2], vector_operands[0][3])) {
          vector_result[0] = vector_operands[0][2];
        } else {
          vector_result[0] = vector_operands[0][3];
        }
        replicate_vector_result_x = true;
      } break;
      case xenos::ucode::AluVectorOpcode::kSetpEqPush: {
        state_.predicate = vector_operands[0][3] == 0.0f && vector_operands[1][3] == 0.0f;
        vector_result[0] = (vector_operands[0][0] == 0.0f && vector_operands[1][0] == 0.0f)
                               ? 0.0f
                               : vector_operands[0][0] + 1.0f;
        replicate_vector_result_x = true;
      } break;
      case xenos::ucode::AluVectorOpcode::kSetpNePush: {
        state_.predicate = vector_operands[0][3] == 0.0f && vector_operands[1][3] != 0.0f;
        vector_result[0] = (vector_operands[0][0] == 0.0f && vector_operands[1][0] != 0.0f)
                               ? 0.0f
                               : vector_operands[0][0] + 1.0f;
        replicate_vector_result_x = true;
      } break;
      case xenos::ucode::AluVectorOpcode::kSetpGtPush: {
        state_.predicate =
            vector_operands[0][3] == 0.0f && std::isgreater(vector_operands[1][3], 0.0f);
        vector_result[0] =
            (vector_operands[0][0] == 0.0f && std::isgreater(vector_operands[1][0], 0.0f))
                ? 0.0f
                : vector_operands[0][0] + 1.0f;
        replicate_vector_result_x = true;
      } break;
      case xenos::ucode::AluVectorOpcode::kSetpGePush: {
        state_.predicate =
            vector_operands[0][3] == 0.0f && std::isgreaterequal(vector_operands[1][3], 0.0f);
        vector_result[0] =
            (vector_operands[0][0] == 0.0f && std::isgreaterequal(vector_operands[1][0], 0.0f))
                ? 0.0f
                : vector_operands[0][0] + 1.0f;
        replicate_vector_result_x = true;
      } break;
      // Not implementing pixel kill currently, the interpreter is currently
      // used only for vertex shaders.
      case xenos::ucode::AluVectorOpcode::kKillEq: {
        vector_result[0] = float(vector_operands[0][0] == vector_operands[1][0] ||
                                 vector_operands[0][1] == vector_operands[1][1] ||
                                 vector_operands[0][2] == vector_operands[1][2] ||
                                 vector_operands[0][3] == vector_operands[1][3]);
        replicate_vector_result_x = true;
      } break;
      case xenos::ucode::AluVectorOpcode::kKillGt: {
        vector_result[0] = float(std::isgreater(vector_operands[0][0], vector_operands[1][0]) ||
                                 std::isgreater(vector_operands[0][1], vector_operands[1][1]) ||
                                 std::isgreater(vector_operands[0][2], vector_operands[1][2]) ||
                                 std::isgreater(vector_operands[0][3], vector_operands[1][3]));
        replicate_vector_result_x = true;
      } break;
      case xenos::ucode::AluVectorOpcode::kKillGe: {
        vector_result[0] =
            float(std::isgreaterequal(vector_operands[0][0], vector_operands[1][0]) ||
                  std::isgreaterequal(vector_operands[0][1], vector_operands[1][1]) ||
                  std::isgreaterequal(vector_operands[0][2], vector_operands[1][2]) ||
                  std::isgreaterequal(vector_operands[0][3], vector_operands[1][3]));
        replicate_vector_result_x = true;
      } break;
      case xenos::ucode::AluVectorOpcode::kKillNe: {
        vector_result[0] = float(vector_operands[0][0] != vector_operands[1][0] ||
                                 vector_operands[0][1] != vector_operands[1][1] ||
                                 vector_operands[0][2] != vector_operands[1][2] ||
                                 vector_operands[0][3] != vector_operands[1][3]);
        replicate_vector_result_x = true;
      } break;
      case xenos::ucode::AluVectorOpcode::kDst: {
        vector_result[0] = 1.0f;
        // Direct3D 9 behavior (0 or denormal * anything = +0).
        vector_result[1] = (vector_operands[0][1] && vector_operands[1][1])
                               ? AluMultiply(vector_operands[0][1], vector_operands[1][1])
                               : 0.0f;
        vector_result[2] = vector_operands[0][2];
        vector_result[3] = vector_operands[1][3];
      } break;
      case xenos::ucode::AluVectorOpcode::kMaxA: {
        state_.address_register =
            i32(std::floor(rex::clamp_float(vector_operands[0][3], -256.0f, 255.0f) + 0.5f));
        for (u32 i = 0; i < 4; ++i) {
          vector_result[i] = std::isgreaterequal(vector_operands[0][i], vector_operands[1][i])
                                 ? vector_operands[0][i]
                                 : vector_operands[1][i];
        }
      } break;
      default: {
        REX_UNHANDLED_CASE(vector_opcode);
      }
    }
    if (replicate_vector_result_x) {
      for (u32 i = 1; i < 4; ++i) {
        vector_result[i] = vector_result[0];
      }
    }
  }

  // Scalar operation.
  xenos::ucode::AluScalarOpcode scalar_opcode = instr.GetScalarOpcode();
  const xenos::ucode::AluScalarOpcodeTraits& scalar_opcode_info =
      xenos::ucode::GetAluScalarOpcodeTraits(scalar_opcode);
  float scalar_operands[2];
  u32 scalar_operand_component_count = 0;
  bool scalar_src_absolute = false;
  switch (scalar_opcode_info.operand_count) {
    case 1: {
      // r#/c#.w, or r#/c#.wx unless the paired vector opcode has three
      // operands, in which case r#/c#.wz.
      const float* scalar_src_ptr;
      u32 scalar_src_register = instr.GetSrcReg(3);
      std::array<float, 4> scalar_src_float_constant;
      if (instr.IsSrcTemp(3)) {
        scalar_src_ptr =
            GetTempRegister(xenos::ucode::AluInstruction::GetSrcTempReg(scalar_src_register),
                            xenos::ucode::AluInstruction::IsSrcTempRelative(scalar_src_register));
        scalar_src_absolute =
            xenos::ucode::AluInstruction::IsSrcTempValueAbsolute(scalar_src_register);
      } else {
        scalar_src_float_constant =
            GetFloatConstant(scalar_src_register, instr.IsSrcConstAddressed(3),
                             instr.IsConstAddressRegisterRelative());
        scalar_src_ptr = scalar_src_float_constant.data();
      }
      u32 scalar_src_swizzle = instr.GetSrcSwizzle(3);
      scalar_operand_component_count = scalar_opcode_info.single_operand_is_two_component ? 2 : 1;
      for (u32 i = 0; i < scalar_operand_component_count; ++i) {
        u32 source_component = i == 0 ? 3 : (vector_opcode_info.GetOperandCount() == 3 ? 2 : 0);
        scalar_operands[i] = scalar_src_ptr[xenos::ucode::AluInstruction::GetSwizzledComponentIndex(
            scalar_src_swizzle, source_component)];
      }
    } break;
    case 2: {
      scalar_operand_component_count = 2;
      // The absolute flag of constants covers the temp too, as in the translators.
      scalar_src_absolute = instr.HasAbsConstants();
      u32 scalar_src_swizzle = instr.GetSrcSwizzle(3);
      // c#.w.
      scalar_operands[0] = GetFloatConstant(instr.GetSrcReg(3), instr.IsSrcConstAddressed(3),
                                            instr.IsConstAddressRegisterRelative())
          [xenos::ucode::AluInstruction::GetSwizzledComponentIndex(scalar_src_swizzle, 3)];
      // r#.x.
      scalar_operands[1] = GetTempRegister(
          instr.GetScalarConstRegOpSrcTempReg(),
          false)[xenos::ucode::AluInstruction::GetSwizzledComponentIndex(scalar_src_swizzle, 0)];
    } break;
  }
  if (scalar_operand_component_count) {
    u32 scalar_src_absolute_mask = ~(u32(scalar_src_absolute) << 31);
    u32 scalar_src_negate_bit = u32(instr.IsSrcNegated(3)) << 31;
    for (u32 i = 0; i < scalar_operand_component_count; ++i) {
      float scalar_operand = FlushDenormal(scalar_operands[i]);
      *reinterpret_cast<u32*>(&scalar_operand) =
          (*reinterpret_cast<const u32*>(&scalar_operand) & scalar_src_absolute_mask) ^
          scalar_src_negate_bit;
      scalar_operands[i] = scalar_operand;
    }
  }
  switch (scalar_opcode) {
    case xenos::ucode::AluScalarOpcode::kAdds:
    case xenos::ucode::AluScalarOpcode::kAddsc0:
    case xenos::ucode::AluScalarOpcode::kAddsc1: {
      state_.previous_scalar = AluAdd(scalar_operands[0], scalar_operands[1]);
    } break;
    case xenos::ucode::AluScalarOpcode::kAddsPrev: {
      state_.previous_scalar = AluAdd(scalar_operands[0], state_.previous_scalar);
    } break;
    case xenos::ucode::AluScalarOpcode::kMuls: {
      // Direct3D 9 behavior (0 or denormal * anything = +0).
      state_.previous_scalar = (scalar_operands[0] && scalar_operands[1])
                                   ? AluMultiply(scalar_operands[0], scalar_operands[1])
                                   : 0.0f;
    } break;
    case xenos::ucode::AluScalarOpcode::kMulsc0:
    case xenos::ucode::AluScalarOpcode::kMulsc1: {
      // Direct3D 9 behavior (0 or denormal * anything = +0).
      state_.previous_scalar = (scalar_operands[0] && scalar_operands[1])
                                   ? AluMultiply(scalar_operands[0], scalar_operands[1])
                                   : 0.0f;
    } break;
    case xenos::ucode::AluScalarOpcode::kMulsPrev: {
      // Direct3D 9 behavior (0 or denormal * anything = +0).
      state_.previous_scalar = (scalar_operands[0] && state_.previous_scalar)
                                   ? AluMultiply(scalar_operands[0], state_.previous_scalar)
                                   : 0.0f;
    } break;
    case xenos::ucode::AluScalarOpcode::kMulsPrev2: {
      if (state_.previous_scalar == -FLT_MAX || !std::isfinite(state_.previous_scalar) ||
          !std::isfinite(scalar_operands[1]) || std::islessequal(scalar_operands[1], 0.0f)) {
        state_.previous_scalar = -FLT_MAX;
      } else {
        // Direct3D 9 behavior (0 or denormal * anything = +0).
        state_.previous_scalar = (scalar_operands[0] && state_.previous_scalar)
                                     ? AluMultiply(scalar_operands[0], state_.previous_scalar)
                                     : 0.0f;
      }
    } break;
    case xenos::ucode::AluScalarOpcode::kMaxs: {
      state_.previous_scalar = std::isgreaterequal(scalar_operands[0], scalar_operands[1])
                                   ? scalar_operands[0]
                                   : scalar_operands[1];
    } break;
    case xenos::ucode::AluScalarOpcode::kMins: {
      state_.previous_scalar = std::isless(scalar_operands[0], scalar_operands[1])
                                   ? scalar_operands[0]
                                   : scalar_operands[1];
    } break;
    case xenos::ucode::AluScalarOpcode::kSeqs: {
      state_.previous_scalar = float(scalar_operands[0] == 0.0f);
    } break;
    case xenos::ucode::AluScalarOpcode::kSgts: {
      state_.previous_scalar = float(std::isgreater(scalar_operands[0], 0.0f));
    } break;
    case xenos::ucode::AluScalarOpcode::kSges: {
      state_.previous_scalar = float(std::isgreaterequal(scalar_operands[0], 0.0f));
    } break;
    case xenos::ucode::AluScalarOpcode::kSnes: {
      state_.previous_scalar = float(scalar_operands[0] != 0.0f);
    } break;
    case xenos::ucode::AluScalarOpcode::kFrcs: {
      state_.previous_scalar = AluSubtract(scalar_operands[0], std::floor(scalar_operands[0]));
    } break;
    case xenos::ucode::AluScalarOpcode::kTruncs: {
      state_.previous_scalar = std::trunc(scalar_operands[0]);
    } break;
    case xenos::ucode::AluScalarOpcode::kFloors: {
      state_.previous_scalar = std::floor(scalar_operands[0]);
    } break;
    case xenos::ucode::AluScalarOpcode::kExp: {
      state_.previous_scalar = xenos::Exp(scalar_operands[0]);
    } break;
    case xenos::ucode::AluScalarOpcode::kLogc: {
      state_.previous_scalar = xenos::Log(scalar_operands[0]);
      if (state_.previous_scalar == -INFINITY) {
        state_.previous_scalar = -FLT_MAX;
      }
    } break;
    case xenos::ucode::AluScalarOpcode::kLog: {
      state_.previous_scalar = xenos::Log(scalar_operands[0]);
    } break;
    case xenos::ucode::AluScalarOpcode::kRcpc: {
      state_.previous_scalar = xenos::Rcp(scalar_operands[0]);
      if (state_.previous_scalar == -INFINITY) {
        state_.previous_scalar = -FLT_MAX;
      } else if (state_.previous_scalar == INFINITY) {
        state_.previous_scalar = FLT_MAX;
      }
    } break;
    case xenos::ucode::AluScalarOpcode::kRcpf: {
      state_.previous_scalar = xenos::Rcp(scalar_operands[0]);
      if (state_.previous_scalar == -INFINITY) {
        state_.previous_scalar = -0.0f;
      } else if (state_.previous_scalar == INFINITY) {
        state_.previous_scalar = 0.0f;
      }
    } break;
    case xenos::ucode::AluScalarOpcode::kRcp: {
      state_.previous_scalar = xenos::Rcp(scalar_operands[0]);
    } break;
    case xenos::ucode::AluScalarOpcode::kRsqc: {
      state_.previous_scalar = xenos::Rsq(scalar_operands[0]);
      if (state_.previous_scalar == -INFINITY) {
        state_.previous_scalar = -FLT_MAX;
      } else if (state_.previous_scalar == INFINITY) {
        state_.previous_scalar = FLT_MAX;
      }
    } break;
    case xenos::ucode::AluScalarOpcode::kRsqf: {
      state_.previous_scalar = xenos::Rsq(scalar_operands[0]);
      if (state_.previous_scalar == -INFINITY) {
        state_.previous_scalar = -0.0f;
      } else if (state_.previous_scalar == INFINITY) {
        state_.previous_scalar = 0.0f;
      }
    } break;
    case xenos::ucode::AluScalarOpcode::kRsq: {
      state_.previous_scalar = xenos::Rsq(scalar_operands[0]);
    } break;
    case xenos::ucode::AluScalarOpcode::kMaxAs: {
      state_.address_register =
          i32(std::floor(rex::clamp_float(scalar_operands[0], -256.0f, 255.0f) + 0.5f));
      state_.previous_scalar = std::isgreaterequal(scalar_operands[0], scalar_operands[1])
                                   ? scalar_operands[0]
                                   : scalar_operands[1];
    } break;
    case xenos::ucode::AluScalarOpcode::kMaxAsf: {
      state_.address_register =
          i32(std::floor(rex::clamp_float(scalar_operands[0], -256.0f, 255.0f)));
      state_.previous_scalar = std::isgreaterequal(scalar_operands[0], scalar_operands[1])
                                   ? scalar_operands[0]
                                   : scalar_operands[1];
    } break;
    case xenos::ucode::AluScalarOpcode::kSubs:
    case xenos::ucode::AluScalarOpcode::kSubsc0:
    case xenos::ucode::AluScalarOpcode::kSubsc1: {
      state_.previous_scalar = AluSubtract(scalar_operands[0], scalar_operands[1]);
    } break;
    case xenos::ucode::AluScalarOpcode::kSubsPrev: {
      state_.previous_scalar = AluSubtract(scalar_operands[0], state_.previous_scalar);
    } break;
    case xenos::ucode::AluScalarOpcode::kSetpEq: {
      state_.predicate = scalar_operands[0] == 0.0f;
      state_.previous_scalar = float(!state_.predicate);
    } break;
    case xenos::ucode::AluScalarOpcode::kSetpNe: {
      state_.predicate = scalar_operands[0] != 0.0f;
      state_.previous_scalar = float(!state_.predicate);
    } break;
    case xenos::ucode::AluScalarOpcode::kSetpGt: {
      state_.predicate = std::isgreater(scalar_operands[0], 0.0f);
      state_.previous_scalar = float(!state_.predicate);
    } break;
    case xenos::ucode::AluScalarOpcode::kSetpGe: {
      state_.predicate = std::isgreaterequal(scalar_operands[0], 0.0f);
      state_.previous_scalar = float(!state_.predicate);
    } break;
    case xenos::ucode::AluScalarOpcode::kSetpInv: {
      state_.predicate = scalar_operands[0] == 1.0f;
      state_.previous_scalar =
          state_.predicate ? 0.0f : (scalar_operands[0] == 0.0f ? 1.0f : scalar_operands[0]);
    } break;
    case xenos::ucode::AluScalarOpcode::kSetpPop: {
      float new_counter = AluSubtract(scalar_operands[0], 1.0f);
      state_.predicate = std::islessequal(new_counter, 0.0f);
      state_.previous_scalar = state_.predicate ? 0.0f : new_counter;
    } break;
    case xenos::ucode::AluScalarOpcode::kSetpClr: {
      state_.predicate = false;
      state_.previous_scalar = FLT_MAX;
    } break;
    case xenos::ucode::AluScalarOpcode::kSetpRstr: {
      state_.predicate = scalar_operands[0] == 0.0f;
      state_.previous_scalar = state_.predicate ? 0.0f : scalar_operands[0];
    } break;
    // Not implementing pixel kill currently, the interpreter is currently used
    // only for vertex shaders.
    case xenos::ucode::AluScalarOpcode::kKillsEq: {
      state_.previous_scalar = float(scalar_operands[0] == 0.0f);
    } break;
    case xenos::ucode::AluScalarOpcode::kKillsGt: {
      state_.previous_scalar = float(std::isgreater(scalar_operands[0], 0.0f));
    } break;
    case xenos::ucode::AluScalarOpcode::kKillsGe: {
      state_.previous_scalar = float(std::isgreaterequal(scalar_operands[0], 0.0f));
    } break;
    case xenos::ucode::AluScalarOpcode::kKillsNe: {
      state_.previous_scalar = float(scalar_operands[0] != 0.0f);
    } break;
    case xenos::ucode::AluScalarOpcode::kKillsOne: {
      state_.previous_scalar = float(scalar_operands[0] == 1.0f);
    } break;
    case xenos::ucode::AluScalarOpcode::kSqrt: {
      state_.previous_scalar = xenos::Sqrt(scalar_operands[0]);
    } break;
    case xenos::ucode::AluScalarOpcode::kSin: {
      state_.previous_scalar = std::sin(scalar_operands[0]);
    } break;
    case xenos::ucode::AluScalarOpcode::kCos: {
      state_.previous_scalar = std::cos(scalar_operands[0]);
    } break;
    case xenos::ucode::AluScalarOpcode::kRetainPrev: {
    } break;
    default: {
      REX_UNHANDLED_CASE(scalar_opcode);
    }
  }

  if (instr.IsVectorClamped()) {
    for (u32 i = 0; i < 4; ++i) {
      vector_result[i] = rex::saturate(vector_result[i]);
    }
  }
  float scalar_result =
      instr.IsScalarClamped() ? rex::saturate(state_.previous_scalar) : state_.previous_scalar;

  u32 scalar_result_write_mask = instr.GetScalarOpResultWriteMask();
  if (instr.IsExport()) {
    if (export_sink_) {
      float export_value[4];
      u32 export_constant_1_mask = instr.GetConstant1WriteMask();
      for (u32 i = 0; i < 4; ++i) {
        u32 export_component_bit = UINT32_C(1) << i;
        float export_component = 0.0f;
        if (vector_result_write_mask & export_component_bit) {
          export_component = vector_result[i];
        } else if (scalar_result_write_mask & export_component_bit) {
          export_component = scalar_result;
        } else if (export_constant_1_mask & export_component_bit) {
          export_component = 1.0f;
        } else {
          export_component = 0.0f;
        }
        export_value[i] = export_component;
      }
      export_sink_->Export(xenos::ucode::ExportRegister(instr.GetVectorDest()), export_value,
                           vector_result_write_mask | scalar_result_write_mask |
                               instr.GetConstant0WriteMask() | export_constant_1_mask);
    }
  } else {
    if (vector_result_write_mask) {
      float* vector_dest = GetTempRegister(instr.GetVectorDest(), instr.IsVectorDestRelative());
      for (u32 i = 0; i < 4; ++i) {
        if (vector_result_write_mask & (UINT32_C(1) << i)) {
          vector_dest[i] = vector_result[i];
        }
      }
    }
    if (scalar_result_write_mask) {
      float* scalar_dest = GetTempRegister(instr.GetScalarDest(), instr.IsScalarDestRelative());
      for (u32 i = 0; i < 4; ++i) {
        if (scalar_result_write_mask & (UINT32_C(1) << i)) {
          scalar_dest[i] = scalar_result;
        }
      }
    }
  }
}

void ShaderInterpreter::StoreFetchResult(u32 dest, bool is_dest_relative, u32 swizzle,
                                         const float* value) {
  float* dest_data = GetTempRegister(dest, is_dest_relative);
  for (u32 i = 0; i < 4; ++i) {
    xenos::ucode::FetchDestinationSwizzle component_swizzle =
        xenos::ucode::GetFetchDestinationComponentSwizzle(swizzle, i);
    switch (component_swizzle) {
      case xenos::ucode::FetchDestinationSwizzle::kX:
        dest_data[i] = value[0];
        break;
      case xenos::ucode::FetchDestinationSwizzle::kY:
        dest_data[i] = value[1];
        break;
      case xenos::ucode::FetchDestinationSwizzle::kZ:
        dest_data[i] = value[2];
        break;
      case xenos::ucode::FetchDestinationSwizzle::kW:
        dest_data[i] = value[3];
        break;
      case xenos::ucode::FetchDestinationSwizzle::k1:
        dest_data[i] = 1.0f;
        break;
      case xenos::ucode::FetchDestinationSwizzle::kKeep:
        break;
      default:
        // xenos::ucode::FetchDestinationSwizzle::k0 or the invalid swizzle 6.
        // TODO(Triang3l): Find the correct handling of the invalid swizzle 6.
        REX_ASSERT(component_swizzle == xenos::ucode::FetchDestinationSwizzle::k0);
        dest_data[i] = 0.0f;
        break;
    }
  }
}

void ShaderInterpreter::ExecuteVertexFetchInstruction(xenos::ucode::VertexFetchInstruction instr) {
  // FIXME(Triang3l): Bit scan loops over components cause a link-time
  // optimization internal error in Visual Studio 2019, mainly in the format
  // unpacking. Using loops with up to 4 iterations here instead.

  if (!instr.IsMiniFetch()) {
    state_.vfetch_full_last = instr;
  }

  xenos::VertexFetch fetch_constant =
      register_file_.GetVertexFetch(state_.vfetch_full_last.GetFetchConstantIndex());

  if (!instr.IsMiniFetch()) {
    // Get the part of the address that depends on vfetch_full data.
    u32 vertex_index = u32(std::floor(
        GetTempRegister(instr.GetSrcReg(), instr.IsSrcRelative())[instr.GetSrcSwizzle()] +
        (instr.IsIndexRounded() ? 0.5f : 0.0f)));
    state_.vfetch_address_dwords = instr.GetStride() * vertex_index + fetch_constant.address;
  }

  // TODO(Triang3l): Find the default values for unused components.
  float result[4] = {};
  u32 dest_swizzle = instr.GetDestSwizzle();
  u32 used_result_components = 0b0000;
  for (u32 i = 0; i < 4; ++i) {
    u32 dest_component_swizzle = (dest_swizzle >> (3 * i)) & 0b111;
    if (dest_component_swizzle <= 3) {
      used_result_components |= UINT32_C(1) << dest_component_swizzle;
    }
  }
  u32 needed_dwords =
      xenos::GetVertexFormatNeededWords(instr.GetDataFormat(), used_result_components);
  if (needed_dwords) {
    u32 data[4] = {};
    const u32* memory_dwords = GetPhysicalToEndForRead<u32>(memory_, 0);
    u32 buffer_end_dwords = fetch_constant.address + fetch_constant.size;
    u32 dword_0_address_dwords = u32(i32(state_.vfetch_address_dwords) + instr.GetOffset());
    for (u32 i = 0; i < 4; ++i) {
      if (!(needed_dwords & (UINT32_C(1) << i))) {
        continue;
      }
      u32 dword_value = 0;
      u32 dword_address_dwords = dword_0_address_dwords + i;
      if (dword_address_dwords >= fetch_constant.address &&
          dword_address_dwords < buffer_end_dwords) {
        // Mask to physical like the shader - the guest may use a mirror
        // window, and memory_dwords only covers 512 MB.
        u32 dword_address_physical = xenos::CPUToGPU(dword_address_dwords << 2) >> 2;
        dword_value = xenos::GPUSwap(memory_dwords[dword_address_physical], fetch_constant.endian);
      }
      data[i] = dword_value;
    }

    u32 packed_components = 0b0000;
    u32 packed_widths[4] = {}, packed_offsets[4] = {};
    u32 packed_dwords[] = {data[0], data[0]};
    switch (instr.GetDataFormat()) {
      case xenos::VertexFormat::k_8_8_8_8: {
        packed_components = 0b1111;
        packed_widths[0] = packed_widths[1] = packed_widths[2] = packed_widths[3] = 8;
        packed_offsets[1] = 8;
        packed_offsets[2] = 16;
        packed_offsets[3] = 24;
      } break;
      case xenos::VertexFormat::k_2_10_10_10: {
        packed_components = 0b1111;
        packed_widths[0] = packed_widths[1] = packed_widths[2] = 10;
        packed_widths[3] = 2;
        packed_offsets[1] = 10;
        packed_offsets[2] = 20;
        packed_offsets[3] = 30;
      } break;
      case xenos::VertexFormat::k_10_11_11: {
        packed_components = 0b0111;
        packed_widths[0] = packed_widths[1] = 11;
        packed_widths[2] = 10;
        packed_offsets[1] = 11;
        packed_offsets[2] = 22;
      } break;
      case xenos::VertexFormat::k_11_11_10: {
        packed_components = 0b0111;
        packed_widths[0] = 10;
        packed_widths[1] = packed_widths[2] = 11;
        packed_offsets[1] = 10;
        packed_offsets[2] = 21;
      } break;
      case xenos::VertexFormat::k_16_16: {
        packed_components = 0b0011;
        packed_widths[0] = packed_widths[1] = 16;
        packed_offsets[1] = 16;
      } break;
      case xenos::VertexFormat::k_16_16_16_16: {
        packed_components = 0b1111;
        packed_widths[0] = packed_widths[1] = packed_widths[2] = packed_widths[3] = 16;
        packed_offsets[1] = packed_offsets[3] = 16;
        packed_dwords[1] = data[1];
      } break;
      case xenos::VertexFormat::k_16_16_16_16_FLOAT: {
        if (used_result_components & 0b1000) {
          result[3] = rex::xenos::HalfToFloat(u16(data[1] >> 16));
        }
        if (used_result_components & 0b0100) {
          result[2] = rex::xenos::HalfToFloat(u16(data[1]));
        }
      }
        [[fallthrough]];
      case xenos::VertexFormat::k_16_16_FLOAT: {
        if (used_result_components & 0b0010) {
          result[1] = rex::xenos::HalfToFloat(u16(data[0] >> 16));
        }
        if (used_result_components & 0b0001) {
          result[0] = rex::xenos::HalfToFloat(u16(data[0]));
        }
      } break;
      case xenos::VertexFormat::k_32:
      case xenos::VertexFormat::k_32_32:
      case xenos::VertexFormat::k_32_32_32_32: {
        if (instr.IsSigned()) {
          for (u32 i = 0; i < 4; ++i) {
            result[i] = float(i32(data[i]));
          }
          if (instr.IsNormalized()) {
            if (instr.GetSignedRFMode() == xenos::SignedRepeatingFractionMode::kNoZero) {
              for (u32 i = 0; i < 4; ++i) {
                result[i] = (result[i] + 0.5f) / 2147483647.5f;
              }
            } else {
              for (u32 i = 0; i < 4; ++i) {
                result[i] /= 2147483647.0f;
                // No need to clamp to -1 if signed - the smallest value will be
                // -2^23 / 2^23 due to rounding.
              }
            }
          }
        } else {
          for (u32 i = 0; i < 4; ++i) {
            result[i] = float(data[i]);
          }
          if (instr.IsNormalized()) {
            for (u32 i = 0; i < 4; ++i) {
              result[i] /= 4294967295.0f;
            }
          }
        }
      } break;
      case xenos::VertexFormat::k_32_FLOAT:
      case xenos::VertexFormat::k_32_32_FLOAT:
      case xenos::VertexFormat::k_32_32_32_32_FLOAT:
      case xenos::VertexFormat::k_32_32_32_FLOAT: {
        for (u32 i = 0; i < 4; ++i) {
          result[i] = *reinterpret_cast<const float*>(&data[i]);
        }
      } break;
      default:
        REX_UNHANDLED_CASE(instr.GetDataFormat());
        break;
    }

    packed_components &= used_result_components;
    if (packed_components) {
      if (instr.IsSigned()) {
        for (u32 i = 0; i < 4; ++i) {
          if (!(packed_components & (UINT32_C(1) << i))) {
            continue;
          }
          u32 packed_width = packed_widths[i];
          result[i] =
              float(i32(packed_dwords[i >> 1]) << (32 - (packed_width + packed_offsets[i])) >>
                    (32 - packed_width));
        }
        if (instr.IsNormalized()) {
          if (instr.GetSignedRFMode() == xenos::SignedRepeatingFractionMode::kNoZero) {
            for (u32 i = 0; i < 4; ++i) {
              if (!(packed_components & (UINT32_C(1) << i))) {
                continue;
              }
              result[i] = (result[i] + 0.5f) * 2.0f / float((UINT32_C(1) << packed_widths[i]) - 1);
            }
          } else {
            for (u32 i = 0; i < 4; ++i) {
              if (!(packed_components & (UINT32_C(1) << i))) {
                continue;
              }
              result[i] =
                  std::max(-1.0f, result[i] / float((UINT32_C(1) << (packed_widths[i] - 1)) - 1));
            }
          }
        }
      } else {
        for (u32 i = 0; i < 4; ++i) {
          if (!(packed_components & (UINT32_C(1) << i))) {
            continue;
          }
          u32 packed_width = packed_widths[i];
          result[i] = float((packed_dwords[i >> 1] >> packed_offsets[i]) &
                            ((UINT32_C(1) << packed_width) - 1));
        }
        if (instr.IsNormalized()) {
          for (u32 i = 0; i < 4; ++i) {
            if (!(packed_components & (UINT32_C(1) << i))) {
              continue;
            }
            result[i] /= float((UINT32_C(1) << packed_widths[i]) - 1);
          }
        }
      }
    }
  }

  i32 exp_adjust = instr.GetExpAdjust();
  if (exp_adjust) {
    float exp_adjust_factor = std::ldexp(1.0f, exp_adjust);
    for (u32 i = 0; i < 4; ++i) {
      result[i] *= exp_adjust_factor;
    }
  }

  StoreFetchResult(instr.GetDest(), instr.IsDestRelative(), instr.GetDestSwizzle(), result);
}

}  // namespace rex::gpu
