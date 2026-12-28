/**
 * @file        shadergen/hlsl_texture_class.h
 * @brief       The HLSL functions that fetch the textures of one class, generated from the steps of
 * the texture rules
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <array>
#include <span>
#include <string>

#include <rex/types.h>

namespace rex::gpu {

struct TextureFetchForm {
  bool is_unnormalized = false;
  bool has_offset = false;
  std::array<u32, 4> filters = {3, 3, 3, 7};
  bool has_computed_lod = true;
  bool has_register_gradients = false;
  bool has_register_lod = false;
  u32 lod_bias = 0;
  u32 result_mask = 0b1111;

  bool operator==(const TextureFetchForm&) const = default;
};

bool IsLODForMipLevels(const std::array<u32, 6>& words, const std::array<u32, 4>& filters,
                       const std::array<u32, 2>& volume_filters);

bool HasTextureClassFunction(const std::array<u32, 6>& words, const TextureFetchForm& form);

std::string RenderTextureClassFunction(u32 index, const std::array<u32, 6>& words,
                                       const TextureFetchForm& form);

struct TextureClassFunction {
  std::array<u32, 6> words = {};
  TextureFetchForm form;

  bool operator==(const TextureClassFunction&) const = default;
};

std::string RenderTextureClassSwitch(std::span<const TextureClassFunction> functions);

}  // namespace rex::gpu
