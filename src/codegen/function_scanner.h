/**
 * @file        codegen/function_scanner.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "config.h"
#include "function_graph.h"
#include <rex/result.h>
#include <rex/types.h>

namespace rex::codegen {

struct Limits;

struct CodeRegion {
  u32 start;
  u32 end;

  bool Contains(u32 addr) const { return addr >= start && addr < end; }
  u32 GetSize() const { return end - start; }
};
class BinaryView;
class DecodedBinary;

struct BlockDiscoveryResult {
  BlockDiscoveryResult() = default;
  BlockDiscoveryResult(const BlockDiscoveryResult&) = default;
  BlockDiscoveryResult& operator=(const BlockDiscoveryResult&) = default;
  BlockDiscoveryResult(BlockDiscoveryResult&&) noexcept(false) = default;
  BlockDiscoveryResult& operator=(BlockDiscoveryResult&&) noexcept(false) = default;
  ~BlockDiscoveryResult() = default;

  std::vector<Block> blocks;
  std::vector<UnresolvedJump> unresolved_jumps;
  std::vector<JumpTable> jump_tables;
  std::set<u32> labels;

  std::vector<rex::codegen::detail::Instruction*> instructions;

  std::vector<u32> external_calls;
  std::vector<u32> tail_calls;
  std::set<u32> fall_throughs;
};

BlockDiscoveryResult DiscoverBlocks(
    DecodedBinary& decoded, const Limits& limits, u32 entry_point,
    const CodeRegion& containing_region, const std::unordered_set<u32>& known_functions,
    u32 pdata_size = 0, const std::unordered_map<u32, JumpTable>* manual_switch_tables = nullptr);

std::optional<u32> FindReturnCut(const BlockDiscoveryResult& result, u32 entry_point);

std::optional<JumpTable> DetectJumpTable(DecodedBinary& decoded, const Limits& limits,
                                         u32 bctr_addr, const CodeRegion& containing_region,
                                         u32 func_start, u32 func_end,
                                         const std::unordered_set<u32>& known_functions);

}  // namespace rex::codegen
