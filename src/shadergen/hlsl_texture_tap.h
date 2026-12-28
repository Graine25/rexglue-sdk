/**
 * @file        shadergen/hlsl_texture_tap.h
 * @brief       The HLSL functions that fetch a texture by its taps, generated from the shader code
 * steps of the texture rules
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <string>

namespace rex::gpu {

std::string RenderTextureTapFunctions();

}  // namespace rex::gpu
