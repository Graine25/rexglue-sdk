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
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <rex/types.h>
#include <rex/utility.h>
#include <rex/xenos/ucode.h>
#include "xenos/shader/shader.h"
#include <rex/xenos/register.h>
#include <rex/xenos/state.h>
#include <rex/math.h>
#include <rex/string/text.h>

namespace rex::gpu {

enum class MathAccuracy : u8 {
  kFast,
  kExact,
};

constexpr MathAccuracy ParseMathAccuracy(std::string_view value) {
  return value == "exact" ? MathAccuracy::kExact : MathAccuracy::kFast;
}

class ShaderTranslator : public rex::NonCopyable {
 public:
  virtual ~ShaderTranslator();

  virtual u64 GetDefaultVertexShaderModification(
      u32, Shader::HostVertexShaderType = Shader::HostVertexShaderType::kVertex) const {
    return 0;
  }
  virtual u64 GetDefaultPixelShaderModification(u32) const { return 0; }

  bool TranslateAnalyzedShader(Shader::Translation& translation);

 protected:
  ShaderTranslator();

  virtual void Reset();

  Shader::Translation& GetCurrentTranslation() const { return *translation_; }
  Shader& GetCurrentShader() const { return GetCurrentTranslation().GetShader(); }

  virtual u32 GetModificationRegisterCount() const { return xenos::kMaxShaderTempRegisters; }

  bool IsVertexShader() const { return GetCurrentShader().GetType() == xenos::ShaderType::kVertex; }
  bool IsPixelShader() const { return GetCurrentShader().GetType() == xenos::ShaderType::kPixel; }

  bool IsReadByGetWeights(u32 fetch_constant) const;

  u32 GetRegisterCount() const { return register_count_; }

  virtual void EmitTranslationError(const char* message, bool is_fatal = true);

  void SetLogErrors(bool log_errors) { log_errors_ = log_errors; }

  virtual void StartTranslation() {}

  virtual std::vector<u8> CompleteTranslation() { return std::vector<u8>(); }

  virtual void PostTranslation() {}
  void SetHostDisassembly(Shader::Translation& translation, std::string value) {
    translation.host_disassembly_ = std::move(value);
  }

  virtual void ProcessLabel(u32) {}

  virtual void ProcessControlFlowNopInstruction(u32) {}
  virtual void ProcessControlFlowInstructionBegin(u32) {}
  virtual void ProcessControlFlowInstructionEnd(u32) {}
  virtual void ProcessExecInstructionBegin(const ParsedExecInstruction&) {}
  virtual void ProcessExecInstructionEnd(const ParsedExecInstruction&) {}
  virtual void ProcessLoopStartInstruction(const ParsedLoopStartInstruction&) {}
  virtual void ProcessLoopEndInstruction(const ParsedLoopEndInstruction&) {}
  virtual void ProcessCallInstruction(const ParsedCallInstruction&) {}
  virtual void ProcessReturnInstruction(const ParsedReturnInstruction&) {}
  virtual void ProcessJumpInstruction(const ParsedJumpInstruction&) {}
  virtual void ProcessAllocInstruction(const ParsedAllocInstruction&, u8) {}

  virtual void ProcessVertexFetchInstruction(const ParsedVertexFetchInstruction&) {}
  virtual void ProcessTextureFetchInstruction(const ParsedTextureFetchInstruction&) {}
  virtual void ProcessALUInstruction(const ParsedALUInstruction&, u8) {}

 private:
  void TranslateControlFlowInstruction(const xenos::ucode::ControlFlowInstruction& cf);
  void TranslateExecInstructions(const ParsedExecInstruction& instr);

  Shader::Translation* translation_ = nullptr;

  std::vector<Shader::Error> errors_;
  bool log_errors_ = true;

  u32 register_count_ = 0;

  u32 cf_index_ = 0;

  xenos::ucode::VertexFetchInstruction previous_vfetch_full_;
};

}  // namespace rex::gpu
