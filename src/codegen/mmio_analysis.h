/**
 * @file        codegen/mmio_analysis.h
 * @brief       Recompile time classification of MMIO loads and stores
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "config.h"
#include "function_types.h"
#include <rex/types.h>

namespace rex::codegen {

enum class MMIOAccess : u8 {
  kPlain,
  kGPU,
  kAPU,
  kGuarded,
};

enum class MMIOReason : u8 {
  kMatched,
  kOffset,
  kBarrier,
  kDeclared,
  kUnserved,
  kUnsupported,
};

struct MMIOSite {
  u32 address;
  MMIOAccess access;
  MMIOReason reason;
  u32 target;
  bool write;
};

struct MMIOReportSite {
  u32 function;
  MMIOSite site;
};

struct MMIOCodeBlock {
  u32 base;
  std::span<const u8> bytes;
};

struct MMIOFunctionInput {
  std::span<const MMIOCodeBlock> blocks;
  std::span<const JumpTable> jump_tables;
  std::span<const u32> hook_sites;
  std::span<const u32> hook_targets;
  const std::unordered_map<u32, MMIODeclaredAccess>* declared = nullptr;
};

struct MMIOClassification {
  std::vector<MMIOSite> sites;

  MMIOAccess At(u32 address) const;
};

inline constexpr std::string_view kMMIOReportFileName = "codegen.mmio.json";

MMIOClassification ClassifyMMIO(const MMIOFunctionInput& input);

}  // namespace rex::codegen
