/**
 * @file        codegen/hook_scan.h
 * @brief       Reads mid asm hooks declared in C++ sources
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <filesystem>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "config.h"
#include <rex/ppc/midasm.h>
#include <rex/result.h>
#include <rex/types.h>

namespace rex::codegen {

using MidAsmType = rex::ppc::detail::MidAsmType;

struct SourceMidAsmHook {
  std::string name;
  u32 address;
  bool after;
  u32 target;
  MidAsmType type;
  std::vector<std::string> registers;
  std::vector<std::string> parameters;
  std::filesystem::path file;
  u32 line;
  std::string address_name;
  std::string target_name;
};

[[nodiscard]] Result<std::vector<SourceMidAsmHook>> ScanHookSources(
    std::span<const std::filesystem::path> roots,
    std::vector<std::filesystem::path>& scanned_files);

[[nodiscard]] Result<std::vector<SourceMidAsmHook>> ResolveHookSites(
    std::span<const SourceMidAsmHook> hooks, const std::map<std::string, u32>& addresses,
    std::string_view variant, size_t variant_count, const std::set<std::string>& all_names);

MidAsmHook ToMidAsmHook(const SourceMidAsmHook& hook);

}  // namespace rex::codegen
