/**
 * @file        shadergen/manifest_shaders.h
 * @brief       Builds the shaders of the `[shaders]` manifest section during codegen
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <rex/result.h>

#include "codegen/manifest.h"

namespace rexglue::cli {

inline constexpr const char* kShaderCacheStampFileName = "shader_cache.stamp";

inline constexpr const char* kShadersCMakeFileName = "shaders.cmake";

struct ShaderBuildJob {
  std::filesystem::path input;
  std::filesystem::path output;
  std::filesystem::path layout;
  std::vector<std::filesystem::path> include_directories;
  std::vector<std::string> targets;
  std::filesystem::path dxc_directory;
};

struct ShaderBuildReport {
  std::string dxc_version;
  std::set<std::filesystem::path> includes;
};

struct ShaderBuildHooks {
  std::function<rex::Result<std::string>(const std::filesystem::path& dxc_directory)>
      get_dxc_version;
  std::function<rex::Result<void>(const ShaderBuildJob& job, ShaderBuildReport& report)> build;
};

struct ManifestShadersResult {
  bool built = false;
  std::vector<std::filesystem::path> inputs;
  std::filesystem::path cache_source;
};

[[nodiscard]] rex::Result<ManifestShadersResult> BuildManifestShaders(
    const rex::codegen::ShadersConfig& config, const std::filesystem::path& manifest_dir,
    const std::string& tool_version, rex::u32 cache_format, rex::u32 translator_revision,
    const ShaderBuildHooks& hooks, bool force);

[[nodiscard]] std::string RenderShadersCMake(
    const std::optional<std::filesystem::path>& cache_source);

}  // namespace rexglue::cli
