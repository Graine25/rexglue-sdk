/**
 * @file        shadergen/hlsl_texture_host.h
 * @brief       The HLSL functions of the steps of a texture fetch that a host sampler reads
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

std::string RenderTextureHostFunctions();

}  // namespace rex::gpu
