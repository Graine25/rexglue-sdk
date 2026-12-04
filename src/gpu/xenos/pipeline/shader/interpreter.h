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

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

#include <rex/xenos/register.h>
#include "gpu/xenos/pipeline/shader/shader.h"

#include <rex/memory.h>
#include "gpu/xenos/physical_memory.h"
#include "gpu/xenos/xenos_settings.h"
#include <bit>
#include <rex/assert.h>
#include <rex/xenos/ucode.h>
#include <rex/xenos/fetch.h>
#include <rex/xenos/state.h>
#include <rex/guest.h>

namespace rex::gpu {

class ShaderInterpreter {
 public:
  ShaderInterpreter(const xenos::RegisterFile& register_file, const XenosSettings& settings,
                    IPhysicalMemory& memory)
      : register_file_(register_file), settings_(settings), memory_(memory) {}

  class ExportSink {
   public:
    virtual ~ExportSink() = default;
    virtual void AllocExport([[maybe_unused]] xenos::ucode::AllocType type,
                             [[maybe_unused]] u32 size) {}
    virtual void Export([[maybe_unused]] xenos::ucode::ExportRegister export_register,
                        [[maybe_unused]] const float* value, [[maybe_unused]] u32 value_mask) {}
  };

  ExportSink* GetExportSink() const { return export_sink_; }
  void SetExportSink(ExportSink* new_export_sink) { export_sink_ = new_export_sink; }

  const float* GetTempRegisters() const { return &temp_registers_[0][0]; }
  float* GetTempRegisters() { return &temp_registers_[0][0]; }

  static bool CanInterpretShader(const Shader& shader) {
    REX_ASSERT(shader.IsUcodeAnalyzed());
    // Texture instructions are not very common in vertex shaders (and not used
    // in Direct3D 9's internal rectangles such as clears) and are extremely
    // complex, not implemented.
    if (shader.uses_texture_fetch_instruction_results()) {
      return false;
    }
    return true;
  }
  void SetShader(xenos::ShaderType shader_type, const u32* ucode) {
    shader_type_ = shader_type;
    ucode_ = ucode;
  }
  void SetShader(const Shader& shader) {
    REX_ASSERT(CanInterpretShader(shader));
    SetShader(shader.GetType(), shader.ucode_dwords());
  }

  void Execute();

 private:
  struct State {
    xenos::ucode::VertexFetchInstruction vfetch_full_last;
    u32 vfetch_address_dwords;
    float previous_scalar;
    u32 call_stack_depth;
    u32 call_return_addresses[4];
    u32 loop_stack_depth;
    xenos::LoopConstant loop_constants[4];
    u32 loop_iterators[4];
    i32 address_register;
    bool predicate;

    void Reset() { std::memset(this, 0, sizeof(*this)); }

    i32 GetLoopAddress() const {
      REX_ASSERT(loop_stack_depth);
      if (!loop_stack_depth) {
        return 0;
      }
      xenos::LoopConstant loop_constant = loop_constants[loop_stack_depth - 1];
      // Clamp to the real range specified in the IPR2015-00325 sequencer
      // specification.
      // https://portal.unifiedpatents.com/ptab/case/IPR2015-00325
      return std::min(INT32_C(256),
                      std::max(INT32_C(-256),
                               i32(i32(loop_iterators[loop_stack_depth - 1]) * loop_constant.step +
                                   loop_constant.start)));
    }
  };

  static float FlushDenormal(float value) {
    u32 bits = *reinterpret_cast<const u32*>(&value);
    bits &= (bits & UINT32_C(0x7F800000)) ? ~UINT32_C(0) : (UINT32_C(1) << 31);
    return *reinterpret_cast<const float*>(&bits);
  }

  u32 GetTempRegisterIndex(u32 address, bool is_relative) const {
    return (i32(address) + (is_relative ? state_.GetLoopAddress() : 0)) &
           ((UINT32_C(1) << xenos::kMaxShaderTempRegistersLog2) - 1);
  }
  const float* GetTempRegister(u32 address, bool is_relative) const {
    return temp_registers_[GetTempRegisterIndex(address, is_relative)];
  }
  float* GetTempRegister(u32 address, bool is_relative) {
    return temp_registers_[GetTempRegisterIndex(address, is_relative)];
  }
  const std::array<float, 4> GetFloatConstant(u32 address, bool is_relative,
                                              bool relative_address_is_a0) const;

  // Guest ALU sums and products, rounded toward zero with
  // alu_round_toward_zero.
  float AluAdd(float a, float b) const;
  float AluSubtract(float a, float b) const;
  float AluMultiply(float a, float b) const;
  void ExecuteAluInstruction(xenos::ucode::AluInstruction instr);
  void StoreFetchResult(u32 dest, bool is_dest_relative, u32 swizzle, const float* value);
  void ExecuteVertexFetchInstruction(xenos::ucode::VertexFetchInstruction instr);

  const xenos::RegisterFile& register_file_;
  const XenosSettings& settings_;
  IPhysicalMemory& memory_;

  ExportSink* export_sink_ = nullptr;

  xenos::ShaderType shader_type_ = xenos::ShaderType::kVertex;
  const u32* ucode_ = nullptr;

  // For both inputs and locals.
  float temp_registers_[xenos::kMaxShaderTempRegisters][4];

  State state_;
};

}  // namespace rex::gpu
