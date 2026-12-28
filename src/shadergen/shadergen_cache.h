/**
 * @file        shadergen/shadergen_cache.h
 * @brief       Writes the C++ source that holds the compiled shaders of a project
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <string>
#include <vector>

#include <rex/result.h>
#include <rex/xenos/shader_cache.h>

#include "shadergen_build.h"

namespace rexglue::cli {

inline constexpr const char* kShaderCacheFileName = "shader_cache.cpp";

inline constexpr const char* kShaderCacheDXILFileName = "shader_cache_dxil.bin";
inline constexpr const char* kShaderCacheSPIRVFileName = "shader_cache_spirv.bin";

struct ShaderCacheFiles {
  std::string source;
  std::vector<rex::u8> dxil;
  std::vector<rex::u8> spirv;
  std::vector<rex::xenos::ShaderCacheEntry> entries;
  rex::u32 dxil_size = 0;
  rex::u32 spirv_size = 0;
};

[[nodiscard]] rex::Result<ShaderCacheFiles> RenderShaderCache(
    const std::vector<CompiledShader>& shaders, const std::vector<ShaderTarget>& targets);

}  // namespace rexglue::cli
