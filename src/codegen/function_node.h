/**
 * @file        codegen/function_node.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <set>
#include <utility>

#include "function_types.h"

namespace rex::codegen {

std::string DefinedName(std::string_view variant, std::string_view name);

class FunctionNode {
  friend class FunctionGraph;

 public:
  FunctionNode(u32 base, u32 size, FunctionAuthority authority);

  u32 GetBase() const { return base_; }
  u32 GetSize() const { return size_; }
  u32 GetEnd() const { return base_ + size_; }
  const std::string& GetName() const { return name_; }

  const u8* GetCode() const { return code_; }
  bool HasCode() const { return code_ != nullptr; }

  FunctionAuthority GetAuthority() const { return authority_; }
  FunctionState GetState() const { return state_; }

  bool IsRegistered() const { return state_ == FunctionState::kRegistered; }
  bool IsDiscovered() const { return state_ == FunctionState::kDiscovered; }
  bool IsSealed() const { return state_ == FunctionState::kSealed; }

  bool IsPending() const { return state_ != FunctionState::kSealed; }

  bool IsImport() const { return authority_ == FunctionAuthority::kImport; }
  bool IsHelper() const { return authority_ == FunctionAuthority::kHelper; }

  bool CanDiscover() const { return state_ == FunctionState::kRegistered; }

  void Discover(std::vector<Block> blocks,
                std::vector<rex::codegen::detail::Instruction*> instructions, std::set<u32> labels);

  void DiscoverAsImport();

  bool CanSeal() const;

  void Seal();

  std::string EmitCpp(const EmitContext& ctx) const;

  std::span<rex::codegen::detail::Instruction* const> GetInstructions() const {
    return instructions_;
  }

  const std::vector<Block>& GetBlocks() const { return blocks_; }
  bool ContainsAddress(u32 addr) const;

  bool IsWithinBounds(u32 addr) const { return addr >= base_ && addr < base_ + size_; }

  const std::set<u32>& GetLabels() const { return labels_; }
  bool IsLabel(u32 addr) const { return labels_.contains(addr); }

  const std::vector<CallEdge>& GetCalls() const { return calls_; }

  const std::vector<CallEdge>& GetTailCalls() const { return tail_calls_; }

  const std::set<u32>& GetFallThroughs() const { return fall_throughs_; }

  void SetFallThroughs(std::set<u32> targets) { fall_throughs_ = std::move(targets); }

  const std::vector<JumpTable>& GetJumpTables() const { return jump_tables_; }

  const std::vector<UnresolvedJump>& GetUnresolvedJumps() const { return unresolved_jumps_; }

  bool HasUnresolvedJumps() const { return !unresolved_jumps_.empty(); }

  bool HasExceptionHandler() const { return has_exception_handler_; }

  const std::optional<MillicodeEntry>& GetMillicode() const { return millicode_; }

  const std::optional<ExceptionInfo>& GetExceptionInfo() const { return exception_data_; }
  bool HasExceptionInfo() const {
    return exception_data_.has_value() && exception_data_->HasInfo();
  }

  void SetName(std::string name) { name_ = std::move(name); }

  void SetExternalName() { external_name_ = true; }

  bool HasExternalName() const { return external_name_; }

  std::string GetSymbol(std::string_view variant) const;

  bool IsRegisterSharing() const { return shares_registers_; }
  void SetSharesRegisters(bool val) { shares_registers_ = val; }

 private:
  void SetCode(const u8* ptr) { code_ = ptr; }
  void SetHasExceptionHandler(bool val) { has_exception_handler_ = val; }
  void SetMillicode(MillicodeEntry entry) { millicode_ = entry; }

  void SetExceptionInfo(ExceptionInfo info) { exception_data_ = std::move(info); }

  void AddBlock(Block block);
  void AddLabel(u32 addr);

  void AddCall(u32 site, CallTarget target);
  void AddTailCall(u32 site, CallTarget target);
  void AddJumpTable(JumpTable jt);
  void AddUnresolvedJump(u32 site, u32 target, bool is_call, bool conditional);

  bool TryResolveAgainst(FunctionNode* new_function);
  bool TryResolveAgainstImport(u32 import_addr, const std::string& import_name);
  bool TryResolveAsInternalLabel(u32 target);

  void AbsorbRegion(u32 region_base, u32 region_size);

  std::string GetDefinedSymbol(const EmitContext& ctx) const;

  void RemoveUnresolvedJump(u32 site);

  u32 base_;
  u32 size_;
  std::string name_;
  bool external_name_ = false;
  const u8* code_ = nullptr;
  FunctionAuthority authority_;
  FunctionState state_ = FunctionState::kRegistered;
  bool has_exception_handler_ = false;
  bool shares_registers_ = false;

  std::vector<Block> blocks_;
  std::vector<rex::codegen::detail::Instruction*> instructions_;
  std::set<u32> labels_;

  std::vector<CallEdge> calls_;
  std::vector<CallEdge> tail_calls_;
  std::set<u32> fall_throughs_;
  std::vector<JumpTable> jump_tables_;

  std::vector<UnresolvedJump> unresolved_jumps_;

  std::optional<ExceptionInfo> exception_data_;
  std::optional<MillicodeEntry> millicode_;
};

}  // namespace rex::codegen
