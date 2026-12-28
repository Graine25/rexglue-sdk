/**
 * @file        codegen/builder/builder_context.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>

#include "config.h"
#include "function_graph.h"

#include "mmio_analysis.h"
#include "stack_forwarding.h"

struct ppc_insn;

namespace rex::codegen {

class FunctionNode;

bool LocalizesNonVolatiles(const FunctionNode& fn, const RecompilerConfig& config);

struct RecompilerLocalVariables {
  bool ctr{};
  bool xer{};
  bool reserved{};
  bool cr[8]{};
  bool r[32]{};
  bool f[32]{};
  bool v[128]{};
  bool env{};
  bool temp{};
  bool v_temp{};
  bool ea{};
  u8 fwd{};
};

inline constexpr std::string_view kSyncToCtx = "@sync_to_ctx";
inline constexpr std::string_view kSyncFromCtx = "@sync_from_ctx";

enum class CSRState : u8 { kUnknown, kFPU, kVMX };

struct BuilderContext {
  std::string& out;

  const EmitContext& emit_ctx;

  const FunctionNode& fn;

  const ppc_insn& insn;

  u32 base;

  const u32* data;

  RecompilerLocalVariables& locals;

  CSRState& csr_state;

  const JumpTable* active_jump_table = nullptr;

  const MMIOClassification* mmio = nullptr;

  const ppc_insn* next = nullptr;

  u32 consumed = 1;

  bool seh_scoped = false;

  StackForwarding* forwarding = nullptr;

  void ConsumeNext();

  const RecompilerConfig& GetConfig() const;

  const FunctionGraph& GetGraph() const;

  bool CanLocalizeNonVolatiles() const;

  std::string R(size_t index);

  std::string F(size_t index);

  std::string V(size_t index);

  std::string CR(size_t index);

  const char* CTR();

  const char* XER();

  const char* Reserved();

  const char* Temp();

  const char* VTemp();

  const char* Env();

  const char* EA();

  template <class... Args>
  void Print(std::format_string<Args...> fmt, Args&&... args) {
    std::vformat_to(std::back_inserter(out), fmt.get(), std::make_format_args(args...));
  }

  template <class... Args>
  void Println(std::format_string<Args...> fmt, Args&&... args) {
    std::vformat_to(std::back_inserter(out), fmt.get(), std::make_format_args(args...));
    out += '\n';
  }

  std::string_view MMIOMacro(std::string_view plain) const;

  std::string_view StackMacro(std::string_view plain) const;

  bool IsStackAccess() const;

  const CallTarget* FindCallTarget(u32 site) const;

  u32 ResolveJumpThunk(u32 address) const;

  void EmitFunctionCall(u32 address);

  void EmitCallToFunction(const FunctionNode& target_fn);

  bool CanTailCall() const;

  bool EmitTailCall(u32 address);

  void EmitConditionalBranch(bool negate, std::string_view cond);

  void EmitSetFlushMode(bool enable);

  void EmitMidAsmHook();

  bool HasMidAsmHook() const;

  void ResetJumpTable() { active_jump_table = nullptr; }

  void EmitVecFPBinary(const char* simd_op);

  void EmitVecFPUnaryExpr(std::string_view simd_expr);

  void EmitVecIntBinary(const char* simd_op, const char* element_type);

  void EmitVecIntBinarySwapped(const char* simd_op, const char* element_type);

  void EmitVecVarShift(const char* function, const char* element_type, u32 mask_value);

  std::optional<std::string> HoldStackWrite(u8 width);

  std::optional<std::string> FindStackWrite(u8 width) const;

  void EmitLoadDForm(const char* load_macro, const char* dest_type);

  void EmitLoadXForm(const char* load_macro, const char* dest_type);

  void EmitStoreDForm(const char* store_macro, const char* src_type);

  void EmitStoreXForm(const char* store_macro, const char* src_type);
};

const char* GetCRBitName(u32 bi);

u8 AccessWidth(std::string_view macro);

bool IsRecordForm(const ppc_insn& insn);

void EmitRecordFormCompare(BuilderContext& ctx);

}  // namespace rex::codegen