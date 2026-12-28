/**
 * @file        shadergen/shadergen_shared.h
 * @brief       Writes the HLSL include and the C++ header of the shared constant block
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <string>

#include <rex/result.h>

#include "shadergen/shader_binding_layout.h"

namespace rexglue::cli {

inline constexpr const char* kSharedConstantsHeaderFileName = "shared_constants.h";

[[nodiscard]] rex::Result<std::string> RenderSharedConstantsShader(
    const rex::xenos::ShaderBindingLayout& layout);

[[nodiscard]] rex::Result<std::string> RenderSharedConstantsHeader(
    const rex::xenos::ShaderBindingLayout& layout);

}  // namespace rexglue::cli
