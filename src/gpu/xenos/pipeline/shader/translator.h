/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2015 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#pragma once

#include <memory>
#include "gpu/xenos/pipeline/shader/shader.h"
#include <set>
#include <string>
#include <vector>
#include <rex/types.h>
#include <rex/utility.h>
#include <rex/xenos/ucode.h>
#include <rex/xenos/register.h>
#include <rex/xenos/state.h>
#include <rex/math.h>
#include <rex/string/text.h>
#include "gpu/xenos/xenos_export.h"

namespace rex::gpu {

class ShaderTranslator {
 public:
  virtual ~ShaderTranslator();

  virtual u64 GetDefaultVertexShaderModification(
      [[maybe_unused]] u32 dynamic_addressable_register_count,
      [[maybe_unused]] Shader::HostVertexShaderType host_vertex_shader_type =
          Shader::HostVertexShaderType::kVertex) const {
    return 0;
  }
  virtual u64 GetDefaultPixelShaderModification(
      [[maybe_unused]] u32 dynamic_addressable_register_count) const {
    return 0;
  }

  // AnalyzeUcode must be done on the shader before translating!
  bool TranslateAnalyzedShader(Shader::Translation& translation);

 protected:
  ShaderTranslator();

  // Resets translator state before beginning translation.
  virtual void Reset();

  // Shader and modification currently being translated.
  Shader::Translation& GetCurrentTranslation() const { return *translation_; }
  Shader& GetCurrentShader() const { return GetCurrentTranslation().GetShader(); }
  // Address of the fetch or ALU instruction being translated.
  u32 current_instruction_address() const { return instruction_address_; }

  // Register count from SQ_PROGRAM_CNTL, stored by the implementation in its
  // modification bits.
  virtual u32 GetModificationRegisterCount() const { return xenos::kMaxShaderTempRegisters; }

  // True if the current shader is a vertex shader.
  bool IsVertexShader() const { return GetCurrentShader().GetType() == xenos::ShaderType::kVertex; }
  // True if the current shader is a pixel shader.
  bool IsPixelShader() const { return GetCurrentShader().GetType() == xenos::ShaderType::kPixel; }

  // Whether a texture fetch derives its LOD from gradients (implicit or
  // register) rather than an explicit LOD. The single gate, shared by all
  // backends, for gradient vs. explicit-LOD sampling and for anisotropic
  // filtering.
  bool TextureFetchUsesComputedLod(const ParsedTextureFetchInstruction& instr) const {
    return instr.attributes.use_computed_lod &&
           (IsPixelShader() || instr.attributes.use_register_gradients);
  }

  // Temporary register count, accessible via static and dynamic addressing.
  u32 GetRegisterCount() const { return register_count_; }

  // Emits a translation error that will be passed back in the result.
  virtual void EmitTranslationError(const char* message, bool is_fatal = true);

  // Handles the start of translation.
  // At this point the vertex and texture bindings have been gathered.
  virtual void StartTranslation() {}

  // Handles the end of translation when all ucode has been processed.
  // Returns the translated shader binary.
  virtual std::vector<u8> CompleteTranslation() { return std::vector<u8>(); }

  // Handles post-translation tasks when the shader has been fully translated.
  virtual void PostTranslation() {}
  // Sets the host disassembly on a shader.
  void SetHostDisassembly(Shader::Translation& translation, std::string value) {
    translation.host_disassembly_ = std::move(value);
  }

  // Pre-process a control-flow instruction before anything else.
  virtual void PreProcessControlFlowInstructions(
      [[maybe_unused]] std::vector<xenos::ucode::ControlFlowInstruction> instrs) {}

  // Handles translation for control flow label addresses.
  // This is triggered once for each label required (due to control flow
  // operations) before any of the instructions within the target exec.
  virtual void ProcessLabel([[maybe_unused]] u32 cf_index) {}

  // Handles translation for control flow nop instructions.
  virtual void ProcessControlFlowNopInstruction([[maybe_unused]] u32 cf_index) {}
  // Handles the start of a control flow instruction at the given address.
  virtual void ProcessControlFlowInstructionBegin([[maybe_unused]] u32 cf_index) {}
  // Handles the end of a control flow instruction that began at the given
  // address.
  virtual void ProcessControlFlowInstructionEnd([[maybe_unused]] u32 cf_index) {}
  // Handles translation for control flow exec instructions prior to their
  // contained ALU/fetch instructions.
  virtual void ProcessExecInstructionBegin([[maybe_unused]] const ParsedExecInstruction& instr) {}
  // Handles translation for control flow exec instructions after their
  // contained ALU/fetch instructions.
  virtual void ProcessExecInstructionEnd([[maybe_unused]] const ParsedExecInstruction& instr) {}
  // Handles translation for loop start instructions.
  virtual void ProcessLoopStartInstruction(
      [[maybe_unused]] const ParsedLoopStartInstruction& instr) {}
  // Handles translation for loop end instructions.
  virtual void ProcessLoopEndInstruction([[maybe_unused]] const ParsedLoopEndInstruction& instr) {}
  // Handles translation for function call instructions.
  virtual void ProcessCallInstruction([[maybe_unused]] const ParsedCallInstruction& instr) {}
  // Handles translation for function return instructions.
  virtual void ProcessReturnInstruction([[maybe_unused]] const ParsedReturnInstruction& instr) {}
  // Handles translation for jump instructions.
  virtual void ProcessJumpInstruction([[maybe_unused]] const ParsedJumpInstruction& instr) {}
  // Handles translation for alloc instructions. Memory exports for eM#
  // indicated by export_eM must be performed, regardless of the alloc type.
  virtual void ProcessAllocInstruction([[maybe_unused]] const ParsedAllocInstruction& instr,
                                       [[maybe_unused]] u8 export_em) {}

  // Handles translation for vertex fetch instructions.
  virtual void ProcessVertexFetchInstruction(
      [[maybe_unused]] const ParsedVertexFetchInstruction& instr) {}
  // Handles translation for texture fetch instructions.
  virtual void ProcessTextureFetchInstruction(
      [[maybe_unused]] const ParsedTextureFetchInstruction& instr) {}
  // Handles translation for ALU instructions.
  // memexport_eM_potentially_written_before needs to be handled by `kill`
  // instruction to make sure memory exports for the eM# writes earlier in
  // previous execs and the current exec are done before the invocation becomes
  // inactive.
  virtual void ProcessALUInstruction([[maybe_unused]] const ParsedALUInstruction& instr,
                                     [[maybe_unused]] u8 memexport_em_potentially_written_before) {}

 private:
  void TranslateControlFlowInstruction(const xenos::ucode::ControlFlowInstruction& cf);
  void TranslateExecInstructions(const ParsedExecInstruction& instr);

  // Current shader and modification being translated.
  Shader::Translation* translation_ = nullptr;

  // Accumulated translation errors.
  std::vector<Shader::Error> errors_;

  // Temporary register count, accessible via static and dynamic addressing.
  u32 register_count_ = 0;

  // Current control flow dword index.
  u32 cf_index_ = 0;

  // Current fetch or ALU instruction address.
  u32 instruction_address_ = 0;

  // Kept for supporting vfetch_mini.
  xenos::ucode::VertexFetchInstruction previous_vfetch_full_;
};

}  // namespace rex::gpu
