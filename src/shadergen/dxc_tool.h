/**
 * @file        shadergen/dxc_tool.h
 * @brief       Finds the dxc executable and compiles HLSL files by running it
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <chrono>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <rex/result.h>
#include <rex/types.h>

namespace rexglue::cli {

struct DxcTool {
  std::filesystem::path executable;
  std::string version;
};

[[nodiscard]] rex::Result<DxcTool> FindDxc(const std::filesystem::path& directory);

struct DxcRequest {
  std::filesystem::path source;
  std::vector<std::string> arguments;
  std::filesystem::path object;
  std::filesystem::path dependencies;
};

struct DxcOutput {
  bool ok = false;
  std::vector<rex::u8> object;
  std::string diagnostics;
  std::vector<std::filesystem::path> includes;
};

[[nodiscard]] DxcOutput RunDxc(const DxcTool& tool, const DxcRequest& request,
                               std::chrono::milliseconds timeout);

[[nodiscard]] std::vector<std::filesystem::path> ParseDependencies(std::string_view text);

}  // namespace rexglue::cli
