/**
 * @file        codegen/function_graph.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include "function_node.h"
#include <rex/utility.h>
#include <rex/types.h>

namespace rex::codegen {

class FunctionGraph : public rex::MoveOnly {
 public:
  FunctionGraph() = default;

  using MemoryReader = rex::MoveOnlyFunction<std::optional<u32>(u32 addr) const>;

  FunctionNode* AddFunction(u32 base, u32 size, FunctionAuthority authority,
                            bool has_xrefs = false);

  FunctionNode* AddFunction(u32 base, u32 size, FunctionAuthority authority, std::string_view name,
                            bool has_xrefs = false);

  FunctionNode* AddImportFunction(u32 address, std::string_view resolved_name, u32 size = 4);

  void DeclareNoReturn(u32 address);

  bool IsDeclaredNoReturn(u32 address) const {
    return tables_->declared_no_return.contains(address);
  }

  bool IsNoReturn(u32 entry) const;

  void SolveNoReturn();

  FunctionNode* GetFunction(u32 entry_point);
  const FunctionNode* GetFunction(u32 entry_point) const;

  bool RemoveFunction(u32 entry_point);

  std::vector<u32> GetRegisteredFunctions();

  FunctionNode* GetFunctionContaining(u32 addr);
  const FunctionNode* GetFunctionContaining(u32 addr) const;

  bool IsEntryPoint(u32 addr) const;

  bool IsImport(u32 addr) const;

  const std::unordered_map<u32, std::unique_ptr<FunctionNode>>& GetFunctions() const {
    return tables_->functions;
  }

  std::vector<FunctionNode*> GetPendingFunctions();

  std::vector<FunctionNode*> GetSealedFunctions();

  size_t GetFunctionCount() const { return tables_->functions.size(); }
  size_t GetPendingCount() const;
  size_t GetSealedCount() const;

  void SetFunctionName(u32 entry, std::string name);

  void SetFunctionHasExceptionHandler(u32 entry, bool val);

  void SetFunctionMillicode(u32 entry, MillicodeEntry millicode);

  void SetFunctionExceptionInfo(u32 entry, ExceptionInfo info);

  void AddBlockToFunction(u32 entry, Block block);

  void AddLabelToFunction(u32 entry, u32 label);

  void AddCallToFunction(u32 entry, u32 site, CallTarget target);

  void AddTailCallToFunction(u32 entry, u32 site, CallTarget target);

  void AddJumpTableToFunction(u32 entry, JumpTable jt);

  void AddUnresolvedJumpToFunction(u32 entry, u32 site, u32 target, bool is_call, bool conditional);

  size_t TryResolveFunction(u32 entry);

  void AbsorbRegionIntoFunction(u32 entry, u32 region_base, u32 region_size);

  bool TrySealFunction(u32 entry);

  size_t SealAllReady();

  void SealAll();

  void SetMemoryReader(MemoryReader reader) { memory_reader_ = std::move(reader); }

  void RegisterChunk(u32 base, u32 size);

  bool IsVacant(u32 from_addr, u32 target_addr) const;

  bool IsMergeableEntryPoint(u32 addr) const;

  size_t MarkFuncletRegisterSharing();

  TargetType ClassifyTarget(u32 target, u32 caller_addr, bool is_call_instruction) const;

 private:
  struct Tables {
    std::unordered_map<u32, std::unique_ptr<FunctionNode>> functions;
    std::map<u32, FunctionNode*> functions_by_base;
    std::unordered_map<u32, bool> function_has_xrefs;
    std::unordered_set<u32> declared_no_return;
    std::optional<std::unordered_set<u32>> no_return;
    std::unordered_map<u32, std::vector<u32>> waiting_on;
    std::unordered_set<u32> registered;
  };

  std::unique_ptr<Tables> tables_ = std::make_unique<Tables>();
  std::vector<std::pair<u32, u32>> chunks_;
  MemoryReader memory_reader_;

  void NotifyFunctionAdded(FunctionNode* new_function);
};

}  // namespace rex::codegen
