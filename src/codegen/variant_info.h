/**
 * @file        codegen/variant_info.h
 * @brief       What the shared files of a project with variants need from each tree
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <array>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include <rex/types.h>

namespace rex::codegen {

inline constexpr std::string_view kVariantInfoFileName = "variant_info.json";

inline constexpr std::string_view kVariantsHeaderName = "rex_variants.h";

struct VariantInfo {
  std::string name;
  std::array<u8, 0x14> section_digest{};
  std::vector<std::string> named_functions;
  std::vector<std::string> sources;
  std::map<std::string, u32> addresses;

  nlohmann::json ToJSON() const;

  static std::optional<VariantInfo> Load(const std::filesystem::path& path);
};

}  // namespace rex::codegen
