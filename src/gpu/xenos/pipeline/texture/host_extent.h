/**
 * @file        gpu/xenos/pipeline/texture/host_extent.h
 * @brief       Host texture sizes under resolution scaling and the upload copy extents.
 *
 * @copyright   Copyright (c) 2026 Rien Gupta <rgupta9@scu.edu>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */
#pragma once

#include <algorithm>

#include <rex/math.h>
#include <rex/types.h>

namespace rex::gpu {

struct TextureHostExtent {
  u32 width;
  u32 height;
  u32 depth_or_array_size;
};

constexpr TextureHostExtent GetTextureHostExtent(u32 width, u32 height, u32 depth_or_array_size,
                                                 bool scaled_resolve, u32 scale_x, u32 scale_y) {
  if (scaled_resolve) {
    width *= scale_x;
    height *= scale_y;
  }
  return {width, height, depth_or_array_size};
}

constexpr u32 GetScaledMipSize(u32 base_size, u32 scale, u32 level) {
  return std::max((base_size * scale) >> level, UINT32_C(1));
}

constexpr u32 ClampScaledMipCopyExtent(u32 base_size, u32 scale, u32 level, u32 footprint) {
  return std::min(GetScaledMipSize(base_size, scale, level), footprint);
}

constexpr u32 ClampScaledMipCopyBoxExtent(u32 base_size, u32 scale, u32 level, u32 footprint,
                                          u32 block) {
  return std::min(RoundUp(ClampScaledMipCopyExtent(base_size, scale, level, footprint), block),
                  footprint);
}

}  // namespace rex::gpu
