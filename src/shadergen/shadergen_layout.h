/**
 * @file        shadergen/shadergen_layout.h
 * @brief       Reads the shader binding layout file of the shadergen command
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <rex/result.h>

#include "shadergen/shader_binding_layout.h"

namespace rexglue::cli {

[[nodiscard]] rex::Result<rex::xenos::ShaderBindingLayout> ParseShaderBindingLayout(
    std::string_view text);

[[nodiscard]] rex::Result<rex::xenos::ShaderBindingLayout> LoadShaderBindingLayout(
    const std::filesystem::path& path);

[[nodiscard]] std::vector<std::string> GetShaderBindingLayoutKeyNames();

[[nodiscard]] std::string MakeShaderBindingLayoutTemplate();

[[nodiscard]] rex::Result<void> WriteShaderBindingLayoutTemplate(const std::filesystem::path& path,
                                                                 bool force);

}  // namespace rexglue::cli
