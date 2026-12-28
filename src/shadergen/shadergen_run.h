/**
 * @file        shadergen/shadergen_run.h
 * @brief       Runs the shadergen verbs over a file or folder of compiled shaders
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include <rex/result.h>

#include "shadergen/manifest_shaders.h"

namespace rexglue::cli {

enum class ShaderRunMode : rex::u8 {
  kInfo,
  kDisasm,
  kHLSL,
  kBuild,
};

struct ShaderRunOptions {
  std::string path;
  std::string output;
  std::string layout;
  std::vector<std::string> include_directories;
  std::vector<std::string> targets;
  std::string dxc_directory;
  std::string emit_hlsl;
};

using ShaderRunPrinter = std::function<void(std::string_view text)>;

[[nodiscard]] rex::Result<void> RunShadergen(ShaderRunMode mode, const ShaderRunOptions& options,
                                             const ShaderRunPrinter& print,
                                             ShaderBuildReport* build_report = nullptr);

}  // namespace rexglue::cli
