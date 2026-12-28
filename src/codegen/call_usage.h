/**
 * @file        codegen/call_usage.h
 * @brief       The argument registers a recompiled function reads
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <bitset>
#include <span>
#include <unordered_map>
#include <unordered_set>

#include "function_node.h"
#include <rex/types.h>

namespace rex::codegen {

struct CallUsage {
  u8 gpr_mask = 0;
  u16 fpr_mask = 0;

  bool operator==(const CallUsage&) const = default;
};

struct NonVolatileLiveIns {
  u32 gpr = 0;
  u32 fpr = 0;
  std::bitset<128> vr;

  bool operator==(const NonVolatileLiveIns&) const = default;

  friend NonVolatileLiveIns operator|(const NonVolatileLiveIns& a, const NonVolatileLiveIns& b) {
    return {a.gpr | b.gpr, a.fpr | b.fpr, a.vr | b.vr};
  }
  friend NonVolatileLiveIns operator&(const NonVolatileLiveIns& a, const NonVolatileLiveIns& b) {
    return {a.gpr & b.gpr, a.fpr & b.fpr, a.vr & b.vr};
  }
  friend NonVolatileLiveIns operator~(const NonVolatileLiveIns& a) {
    return {~a.gpr, ~a.fpr, ~a.vr};
  }
};

CallUsage ComputeCallUsage(const FunctionNode& fn, const std::unordered_set<u32>& millicode,
                           const std::unordered_map<u32, CallUsage>& callees = {});

std::unordered_map<u32, CallUsage> ComputeCallUsages(std::span<const FunctionNode* const> functions,
                                                     const std::unordered_set<u32>& millicode);

NonVolatileLiveIns ComputeNonVolatileLiveIn(
    const FunctionNode& fn, const std::unordered_set<u32>& opaque,
    const std::unordered_map<u32, NonVolatileLiveIns>& callees = {});

std::unordered_map<u32, NonVolatileLiveIns> ComputeNonVolatileLiveIns(
    std::span<const FunctionNode* const> functions, const std::unordered_set<u32>& opaque);

}  // namespace rex::codegen
