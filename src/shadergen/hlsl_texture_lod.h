/**
 * @file        shadergen/hlsl_texture_lod.h
 * @brief       The HLSL functions of the level of detail of a texture fetch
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

std::string RenderTextureLODFunctions();

}  // namespace rex::gpu
