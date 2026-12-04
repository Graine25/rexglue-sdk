/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2023 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#pragma once

#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <SPIRV/SpvBuilder.h>
#include <rex/assert.h>
#include <rex/types.h>
#include <rex/utility.h>

namespace rex::gpu {

// SpvBuilder with extra helpers.

class SPIRVBuilder : public spv::Builder {
 public:
  SPIRVBuilder(unsigned int spv_version, unsigned int user_number,
               spv::SpvBuildLogger* build_logger)
      : spv::Builder(spv_version, user_number, build_logger) {}

  // When true, createNoContraction* helpers emit plain operations.
  void SetAllowContraction(bool allow) { allow_contraction_ = allow; }
  bool AllowsContraction() const { return allow_contraction_; }

  // Decorate every float arithmetic result with NoContraction.
  void SetNoContractionAll(bool all) { no_contraction_all_ = all; }

  spv::Id createUnaryOp(spv::Op op_code, spv::Id type_id, spv::Id operand) {
    spv::Id result = spv::Builder::createUnaryOp(op_code, type_id, operand);
    MarkNoContractionAll(op_code, result);
    return result;
  }
  spv::Id createBinOp(spv::Op op_code, spv::Id type_id, spv::Id operand1, spv::Id operand2) {
    spv::Id result = spv::Builder::createBinOp(op_code, type_id, operand1, operand2);
    MarkNoContractionAll(op_code, result);
    return result;
  }

  // Make public rather than protected.
  using spv::Builder::createSelectionMerge;

  // Backward compatibility wrapper for createBranch
  void createBranch(spv::Block* block) { spv::Builder::createBranch(true, block); }

  // Backward compatibility wrapper for makeFunctionEntry
  // For shaders, we use LinkageType::Max which means no linkage decoration
  spv::Function* makeFunctionEntry(spv::Decoration precision, spv::Id returnType, const char* name,
                                   const std::vector<spv::Id>& paramTypes,
                                   const std::vector<std::vector<spv::Decoration>>& precisions,
                                   spv::Block** entry = nullptr) {
    // LinkageType::Max means no linkage decoration will be added (correct for
    // shader entry points)
    return spv::Builder::makeFunctionEntry(precision, returnType, name, spv::LinkageType::Max,
                                           paramTypes, precisions, entry);
  }

  // Hide base class createAccessChain to workaround the way
  // glslang 11.6.0+ uses internal accessChain state instead of parameters.
  spv::Id createAccessChain(spv::StorageClass storage_class, spv::Id base,
                            const std::vector<spv::Id>& offsets) {
    // glslang 11.6.0+ uses the accessChain member
    // in getResultingAccessChainType() but doesn't populate it from the
    // parameters. We need to set it up correctly before calling the parent.
    clearAccessChain();
    setAccessChainLValue(base);
    for (const auto& offset : offsets) {
      accessChainPush(offset, {}, 0);
    }

    spv::Id result = spv::Builder::createAccessChain(storage_class, base, offsets);

    // Clear the state again to avoid affecting subsequent operations
    clearAccessChain();

    return result;
  }

  spv::Id CreateQuadOp(spv::Op op_code, spv::Id type_id, spv::Id operand1, spv::Id operand2,
                       spv::Id operand3, spv::Id operand4);

  spv::Id CreateNoContractionUnaryOp(spv::Op op_code, spv::Id type_id, spv::Id operand);
  spv::Id CreateNoContractionBinOp(spv::Op op_code, spv::Id type_id, spv::Id operand1,
                                   spv::Id operand2);

  spv::Id CreateUnaryBuiltinCall(spv::Id result_type, spv::Id builtins, int entry_point,
                                 spv::Id operand);
  spv::Id CreateBinBuiltinCall(spv::Id result_type, spv::Id builtins, int entry_point,
                               spv::Id operand1, spv::Id operand2);
  spv::Id CreateTriBuiltinCall(spv::Id result_type, spv::Id builtins, int entry_point,
                               spv::Id operand1, spv::Id operand2, spv::Id operand3);

  // Makes a constant of a float scalar or vector value_type with all
  // components set to value.
  spv::Id smearFloatConstant(float value, spv::Id value_type);
  // The same for uint and int scalars and vectors.
  spv::Id smearUintConstant(u32 value, spv::Id value_type);
  spv::Id smearIntConstant(i32 value, spv::Id value_type);

  // Helper to use for building nested control flow with if-then-else with
  // additions over SpvBuilder::If.
  class IfBuilder {
   public:
    IfBuilder(spv::Id condition, spv::SelectionControlMask control, SPIRVBuilder& builder_,
              unsigned int thenWeight = 0, unsigned int elseWeight = 0);

    ~IfBuilder() {
#ifndef NDEBUG
      REX_ASSERT(current_branch_ == Branch::kMerge);
#endif
    }

    void MakeBeginElse(bool branch_to_merge = true);
    void MakeEndIf(bool branch_to_merge = true);

    // If there's no then/else block that branches to the merge block, the phi
    // parent is the header block - this simplifies then-only usage.
    spv::Id getThenPhiParent() const { return then_phi_parent_; }
    spv::Id getElsePhiParent() const { return else_phi_parent_; }

    spv::Id CreateMergePhi(spv::Id then_variable, spv::Id else_variable) const;

   private:
    enum class Branch {
      kThen,
      kElse,
      kMerge,
    };

    IfBuilder(const IfBuilder& ifBuilder) = delete;
    IfBuilder& operator=(const IfBuilder& ifBuilder) = delete;

    SPIRVBuilder& builder_;
    spv::Id condition;
    spv::SelectionControlMask control;
    unsigned int thenWeight;
    unsigned int elseWeight;

    spv::Function& function;

    spv::Block* header_block_;
    spv::Block* then_block_;
    spv::Block* else_block_;
    spv::Block* merge_block_;

    spv::Id then_phi_parent_;
    spv::Id else_phi_parent_;

#ifndef NDEBUG
    Branch current_branch_ = Branch::kThen;
#endif
  };

  // Simpler and more flexible (such as multiple cases pointing to the same
  // block) compared to makeSwitch.
  class SwitchBuilder {
   public:
    SwitchBuilder(spv::Id selector, spv::SelectionControlMask selection_control,
                  SPIRVBuilder& builder_);
    ~SwitchBuilder() { REX_ASSERT(current_branch_ == Branch::kMerge); }

    void makeBeginDefault();
    void MakeBeginCase(unsigned int literal);
    void AddCurrentCaseLiteral(unsigned int literal);
    void MakeEndSwitch();

    // If there's no default block that branches to the merge block, the phi
    // parent is the header block - this simplifies case-only usage.
    spv::Id GetDefaultPhiParent() const { return default_phi_parent_; }

   private:
    enum class Branch {
      kSelection,
      kDefault,
      kCase,
      kMerge,
    };

    void EndSegment();

    SPIRVBuilder& builder_;
    spv::Id selector_;
    spv::SelectionControlMask selection_control_;

    spv::Function& function_;

    spv::Block* header_block_;
    spv::Block* merge_block_;
    spv::Block* default_block_ = nullptr;

    std::vector<std::pair<unsigned int, spv::Id>> cases_;

    spv::Id default_phi_parent_;

    Branch current_branch_ = Branch::kSelection;
  };

 private:
  // Defined in the .cc since the spv enum shim is not visible in headers.
  void MarkNoContractionAll(spv::Op op_code, spv::Id result);

  bool allow_contraction_ = false;
  bool no_contraction_all_ = false;
};

}  // namespace rex::gpu
