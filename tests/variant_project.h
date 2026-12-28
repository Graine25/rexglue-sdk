/**
 * @file        tests/variant_project.h
 * @brief       A title with two variants, written as executables and run through code generation
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <filesystem>
#include <string_view>

#include <rex/result.h>
#include <rex/types.h>

namespace rex::test {

inline constexpr u32 kGlobalImageBase = 0x82000000;

inline constexpr u32 kAsiaImageBase = kGlobalImageBase;

inline constexpr u8 kGlobalDigestByte = 0x11;

inline constexpr u8 kAsiaDigestByte = 0x22;

inline constexpr u32 kGlobalCounterAddress = kGlobalImageBase + 0x800;

inline constexpr u32 kAsiaCounterAddress = kAsiaImageBase + 0x810;

constexpr u32 GlobalAddress(u32 index) {
  return kGlobalImageBase + 0x1000 + index * 4;
}

constexpr u32 AsiaAddress(u32 index) {
  return kAsiaImageBase + 0x1000 + index * 4;
}

Result<void> GenerateVariantProject(const std::filesystem::path& folder,
                                    std::string_view global_toml = {},
                                    std::string_view asia_toml = {},
                                    std::string_view project_toml = {}, bool with_asia = true);

}  // namespace rex::test
