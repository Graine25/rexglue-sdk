/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 *
 * @modified    Rien Gupta, 2026 - Moved the host format table out of vulkan/texture_cache
 */

#pragma once

#include <array>

#include <rex/types.h>
#include <rex/xenos/fetch.h>
#include "gpu/xenos/host/vulkan/api.h"
#include "gpu/xenos/pipeline/texture/cache.h"

namespace rex::gpu::vulkan {

struct VulkanTextureHostFormat {
  TextureCache::LoadShaderIndex load_shader;
  VkFormat format = VK_FORMAT_UNDEFINED;
  bool block_compressed = false;

  bool linear_filterable = false;

  constexpr bool operator==(const VulkanTextureHostFormat&) const = default;
};

struct VulkanTextureHostFormatPair {
  VulkanTextureHostFormat format_unsigned;
  VulkanTextureHostFormat format_signed;
  u32 swizzle = 0;
  bool unsigned_signed_compatible = false;

  constexpr bool operator==(const VulkanTextureHostFormatPair&) const = default;
};

namespace texture_host_formats {

using enum TextureCache::LoadShaderIndex;

static_assert(VK_FORMAT_UNDEFINED == static_cast<VkFormat>(0),
              "Assuming that skipping a VkFormat in an initializer results in "
              "VK_FORMAT_UNDEFINED");
inline constexpr VulkanTextureHostFormatPair kBestHostFormats[64] = {
    {{kLoadShaderIndex1bppReversedToR8, VK_FORMAT_R8_UNORM},
     {kLoadShaderIndex1bppReversedToR8, VK_FORMAT_R8_SNORM},
     xenos::REXGPU_SWIZZLE_RRRR,
     true},
    {{kLoadShaderIndex1bppToR8, VK_FORMAT_R8_UNORM},
     {kLoadShaderIndex1bppToR8, VK_FORMAT_R8_SNORM},
     xenos::REXGPU_SWIZZLE_RRRR,
     true},
    {{kLoadShaderIndex8bpb, VK_FORMAT_R8_UNORM},
     {kLoadShaderIndex8bpb, VK_FORMAT_R8_SNORM},
     xenos::REXGPU_SWIZZLE_RRRR,
     true},
    {{kLoadShaderIndexR5G5B5A1ToB5G5R5A1, VK_FORMAT_A1R5G5B5_UNORM_PACK16},
     {kLoadShaderIndexR5G5B5A1ToRGBA16SNorm, VK_FORMAT_R16G16B16A16_SNORM},
     xenos::REXGPU_SWIZZLE_RGBA},
    {{kLoadShaderIndexR5G6B5ToB5G6R5, VK_FORMAT_R5G6B5_UNORM_PACK16},
     {kLoadShaderIndexR5G6B5ToRGBA16SNorm, VK_FORMAT_R16G16B16A16_SNORM},
     xenos::REXGPU_SWIZZLE_RGBB},
    {{kLoadShaderIndexR5G5B6ToB5G6R5WithRBGASwizzle, VK_FORMAT_R5G6B5_UNORM_PACK16},
     {kLoadShaderIndexR5G5B6ToRGBA16SNormWithRBGASwizzle, VK_FORMAT_R16G16B16A16_SNORM},
     REXGPU_SWIZZLE(R, B, G, G)},
    {{kLoadShaderIndex32bpb, VK_FORMAT_R8G8B8A8_UNORM},
     {kLoadShaderIndex32bpb, VK_FORMAT_R8G8B8A8_SNORM},
     xenos::REXGPU_SWIZZLE_RGBA,
     true},
    {{kLoadShaderIndex32bpb, VK_FORMAT_A2B10G10R10_UNORM_PACK32},
     {kLoadShaderIndex32bpb, VK_FORMAT_A2B10G10R10_SNORM_PACK32},
     xenos::REXGPU_SWIZZLE_RGBA,
     true},
    {{kLoadShaderIndex8bpb, VK_FORMAT_R8_UNORM},
     {kLoadShaderIndex8bpb, VK_FORMAT_R8_SNORM},
     xenos::REXGPU_SWIZZLE_RRRR,
     true},
    {{kLoadShaderIndex8bpb, VK_FORMAT_R8_UNORM},
     {kLoadShaderIndex8bpb, VK_FORMAT_R8_SNORM},
     xenos::REXGPU_SWIZZLE_RRRR,
     true},
    {{kLoadShaderIndex16bpb, VK_FORMAT_R8G8_UNORM},
     {kLoadShaderIndex16bpb, VK_FORMAT_R8G8_SNORM},
     xenos::REXGPU_SWIZZLE_RGGG,
     true},
    {{kLoadShaderIndex32bpb, VK_FORMAT_G8B8G8R8_422_UNORM, true},
     {kLoadShaderIndexGBGR8ToRGB8, VK_FORMAT_R8G8B8A8_SNORM},
     xenos::REXGPU_SWIZZLE_RGBB},
    {{kLoadShaderIndex32bpb, VK_FORMAT_B8G8R8G8_422_UNORM, true},
     {kLoadShaderIndexBGRG8ToRGB8, VK_FORMAT_R8G8B8A8_SNORM},
     xenos::REXGPU_SWIZZLE_RGBB},
    {{kLoadShaderIndexUnknown}, {kLoadShaderIndexUnknown}, xenos::REXGPU_SWIZZLE_RGGG},
    {{kLoadShaderIndex32bpb, VK_FORMAT_R8G8B8A8_UNORM},
     {kLoadShaderIndex32bpb, VK_FORMAT_R8G8B8A8_SNORM},
     xenos::REXGPU_SWIZZLE_RGBA,
     true},
    {{kLoadShaderIndexRGBA4ToARGB4, VK_FORMAT_B4G4R4A4_UNORM_PACK16},
     {kLoadShaderIndexRGBA4ToRGBA16SNorm, VK_FORMAT_R16G16B16A16_SNORM},
     xenos::REXGPU_SWIZZLE_RGBA},
    {{kLoadShaderIndexR11G11B10ToRGBA16, VK_FORMAT_R16G16B16A16_UNORM},
     {kLoadShaderIndexR11G11B10ToRGBA16SNorm, VK_FORMAT_R16G16B16A16_SNORM},
     xenos::REXGPU_SWIZZLE_RGBB},
    {{kLoadShaderIndexR10G11B11ToRGBA16, VK_FORMAT_R16G16B16A16_UNORM},
     {kLoadShaderIndexR10G11B11ToRGBA16SNorm, VK_FORMAT_R16G16B16A16_SNORM},
     xenos::REXGPU_SWIZZLE_RGBB},
    {{kLoadShaderIndex64bpb, VK_FORMAT_BC1_RGBA_UNORM_BLOCK, true},
     {kLoadShaderIndexDXT1ToRGBA8, VK_FORMAT_R8G8B8A8_SNORM},
     xenos::REXGPU_SWIZZLE_RGBA},
    {{kLoadShaderIndex128bpb, VK_FORMAT_BC2_UNORM_BLOCK, true},
     {kLoadShaderIndexDXT3ToRGBA8, VK_FORMAT_R8G8B8A8_SNORM},
     xenos::REXGPU_SWIZZLE_RGBA},
    {{kLoadShaderIndex128bpb, VK_FORMAT_BC3_UNORM_BLOCK, true},
     {kLoadShaderIndexDXT5ToRGBA8, VK_FORMAT_R8G8B8A8_SNORM},
     xenos::REXGPU_SWIZZLE_RGBA},
    {{kLoadShaderIndexUnknown}, {kLoadShaderIndexUnknown}, xenos::REXGPU_SWIZZLE_RGBA},
    {{kLoadShaderIndexDepthUnorm, VK_FORMAT_R32_SFLOAT},
     {kLoadShaderIndexDepthSNorm, VK_FORMAT_R32_SFLOAT},
     xenos::REXGPU_SWIZZLE_RRRR},
    {{kLoadShaderIndexDepthFloat, VK_FORMAT_R32_SFLOAT},
     {kLoadShaderIndexDepthFloat, VK_FORMAT_R32_SFLOAT},
     xenos::REXGPU_SWIZZLE_RRRR,
     true},
    {{kLoadShaderIndex16bpb, VK_FORMAT_R16_UNORM},
     {kLoadShaderIndex16bpb, VK_FORMAT_R16_SNORM},
     xenos::REXGPU_SWIZZLE_RRRR,
     true},
    {{kLoadShaderIndex32bpb, VK_FORMAT_R16G16_UNORM},
     {kLoadShaderIndex32bpb, VK_FORMAT_R16G16_SNORM},
     xenos::REXGPU_SWIZZLE_RGGG,
     true},
    {{kLoadShaderIndex64bpb, VK_FORMAT_R16G16B16A16_UNORM},
     {kLoadShaderIndex64bpb, VK_FORMAT_R16G16B16A16_SNORM},
     xenos::REXGPU_SWIZZLE_RGBA,
     true},
    {{kLoadShaderIndexR16Expand, VK_FORMAT_R16_SFLOAT},
     {kLoadShaderIndexR16Expand, VK_FORMAT_R16_SFLOAT},
     xenos::REXGPU_SWIZZLE_RRRR,
     true},
    {{kLoadShaderIndexRG16Expand, VK_FORMAT_R16G16_SFLOAT},
     {kLoadShaderIndexRG16Expand, VK_FORMAT_R16G16_SFLOAT},
     xenos::REXGPU_SWIZZLE_RGGG,
     true},
    {{kLoadShaderIndexRGBA16Expand, VK_FORMAT_R16G16B16A16_SFLOAT},
     {kLoadShaderIndexRGBA16Expand, VK_FORMAT_R16G16B16A16_SFLOAT},
     xenos::REXGPU_SWIZZLE_RGBA,
     true},
    {{kLoadShaderIndexR16Float, VK_FORMAT_R16_SFLOAT},
     {kLoadShaderIndexR16Float, VK_FORMAT_R16_SFLOAT},
     xenos::REXGPU_SWIZZLE_RRRR,
     true},
    {{kLoadShaderIndexRG16Float, VK_FORMAT_R16G16_SFLOAT},
     {kLoadShaderIndexRG16Float, VK_FORMAT_R16G16_SFLOAT},
     xenos::REXGPU_SWIZZLE_RGGG,
     true},
    {{kLoadShaderIndexRGBA16Float, VK_FORMAT_R16G16B16A16_SFLOAT},
     {kLoadShaderIndexRGBA16Float, VK_FORMAT_R16G16B16A16_SFLOAT},
     xenos::REXGPU_SWIZZLE_RGBA,
     true},
    {{kLoadShaderIndexR32UNormToFloat, VK_FORMAT_R32_SFLOAT},
     {kLoadShaderIndexR32SNormToFloat, VK_FORMAT_R32_SFLOAT},
     xenos::REXGPU_SWIZZLE_RRRR},
    {{kLoadShaderIndexRG32UNormToFloat, VK_FORMAT_R32G32_SFLOAT},
     {kLoadShaderIndexRG32SNormToFloat, VK_FORMAT_R32G32_SFLOAT},
     xenos::REXGPU_SWIZZLE_RGGG},
    {{kLoadShaderIndexRGBA32UNormToFloat, VK_FORMAT_R32G32B32A32_SFLOAT},
     {kLoadShaderIndexRGBA32SNormToFloat, VK_FORMAT_R32G32B32A32_SFLOAT},
     xenos::REXGPU_SWIZZLE_RGBA},
    {{kLoadShaderIndex32bpb, VK_FORMAT_R32_SFLOAT},
     {kLoadShaderIndex32bpb, VK_FORMAT_R32_SFLOAT},
     xenos::REXGPU_SWIZZLE_RRRR,
     true},
    {{kLoadShaderIndex64bpb, VK_FORMAT_R32G32_SFLOAT},
     {kLoadShaderIndex64bpb, VK_FORMAT_R32G32_SFLOAT},
     xenos::REXGPU_SWIZZLE_RGGG,
     true},
    {{kLoadShaderIndex128bpb, VK_FORMAT_R32G32B32A32_SFLOAT},
     {kLoadShaderIndex128bpb, VK_FORMAT_R32G32B32A32_SFLOAT},
     xenos::REXGPU_SWIZZLE_RGBA,
     true},
    {{kLoadShaderIndex32As8, VK_FORMAT_R8_UNORM},
     {kLoadShaderIndex32As8, VK_FORMAT_R8_SNORM},
     xenos::REXGPU_SWIZZLE_RRRR,
     true},
    {{kLoadShaderIndex32As88, VK_FORMAT_R8G8_UNORM},
     {kLoadShaderIndex32As88, VK_FORMAT_R8G8_SNORM},
     xenos::REXGPU_SWIZZLE_RGGG,
     true},
    {{kLoadShaderIndexR16Mpeg, VK_FORMAT_R16_UNORM},
     {kLoadShaderIndexR16Mpeg, VK_FORMAT_R16_SNORM},
     xenos::REXGPU_SWIZZLE_RRRR,
     true},
    {{kLoadShaderIndexRG16Mpeg, VK_FORMAT_R16G16_UNORM},
     {kLoadShaderIndexRG16Mpeg, VK_FORMAT_R16G16_SNORM},
     xenos::REXGPU_SWIZZLE_RGGG,
     true},
    {{kLoadShaderIndex8bpb, VK_FORMAT_R8_UNORM},
     {kLoadShaderIndex8bpb, VK_FORMAT_R8_SNORM},
     xenos::REXGPU_SWIZZLE_RRRR,
     true},
    {{kLoadShaderIndex32As8, VK_FORMAT_R8_UNORM},
     {kLoadShaderIndex32As8, VK_FORMAT_R8_SNORM},
     xenos::REXGPU_SWIZZLE_RRRR,
     true},
    {{kLoadShaderIndex32As88, VK_FORMAT_R8G8_UNORM},
     {kLoadShaderIndex32As88, VK_FORMAT_R8G8_SNORM},
     xenos::REXGPU_SWIZZLE_RGGG,
     true},
    {{kLoadShaderIndex16bpb, VK_FORMAT_R16_UNORM},
     {kLoadShaderIndex16bpb, VK_FORMAT_R16_SNORM},
     xenos::REXGPU_SWIZZLE_RRRR,
     true},
    {{kLoadShaderIndexR16Mpeg, VK_FORMAT_R16_UNORM},
     {kLoadShaderIndexR16Mpeg, VK_FORMAT_R16_SNORM},
     xenos::REXGPU_SWIZZLE_RRRR,
     true},
    {{kLoadShaderIndexRG16Mpeg, VK_FORMAT_R16G16_UNORM},
     {kLoadShaderIndexRG16Mpeg, VK_FORMAT_R16G16_SNORM},
     xenos::REXGPU_SWIZZLE_RGGG,
     true},
    {{kLoadShaderIndex128bpb, VK_FORMAT_BC5_UNORM_BLOCK, true},
     {kLoadShaderIndexDXNToRG16SNorm, VK_FORMAT_R16G16_SNORM},
     xenos::REXGPU_SWIZZLE_RGGG},
    {{kLoadShaderIndex32bpb, VK_FORMAT_R8G8B8A8_UNORM},
     {kLoadShaderIndex32bpb, VK_FORMAT_R8G8B8A8_SNORM},
     xenos::REXGPU_SWIZZLE_RGBA,
     true},
    {{kLoadShaderIndex64bpb, VK_FORMAT_BC1_RGBA_UNORM_BLOCK, true},
     {kLoadShaderIndexDXT1ToRGBA8, VK_FORMAT_R8G8B8A8_SNORM},
     xenos::REXGPU_SWIZZLE_RGBA},
    {{kLoadShaderIndex128bpb, VK_FORMAT_BC2_UNORM_BLOCK, true},
     {kLoadShaderIndexDXT3ToRGBA8, VK_FORMAT_R8G8B8A8_SNORM},
     xenos::REXGPU_SWIZZLE_RGBA},
    {{kLoadShaderIndex128bpb, VK_FORMAT_BC3_UNORM_BLOCK, true},
     {kLoadShaderIndexDXT5ToRGBA8, VK_FORMAT_R8G8B8A8_SNORM},
     xenos::REXGPU_SWIZZLE_RGBA},
    {{kLoadShaderIndex32bpb, VK_FORMAT_A2B10G10R10_UNORM_PACK32},
     {kLoadShaderIndex32bpb, VK_FORMAT_A2B10G10R10_SNORM_PACK32},
     xenos::REXGPU_SWIZZLE_RGBA,
     true},
    {{kLoadShaderIndexR11G11B10ToRGBA16, VK_FORMAT_R16G16B16A16_UNORM},
     {kLoadShaderIndexR11G11B10ToRGBA16SNorm, VK_FORMAT_R16G16B16A16_SNORM},
     xenos::REXGPU_SWIZZLE_RGBB},
    {{kLoadShaderIndexR10G11B11ToRGBA16, VK_FORMAT_R16G16B16A16_UNORM},
     {kLoadShaderIndexR10G11B11ToRGBA16SNorm, VK_FORMAT_R16G16B16A16_SNORM},
     xenos::REXGPU_SWIZZLE_RGBB},
    {{kLoadShaderIndexRGB32FloatToRGBA32Float, VK_FORMAT_R32G32B32A32_SFLOAT},
     {kLoadShaderIndexRGB32FloatToRGBA32Float, VK_FORMAT_R32G32B32A32_SFLOAT},
     xenos::REXGPU_SWIZZLE_RGBB,
     true},
    {{kLoadShaderIndexDXT3AToR8, VK_FORMAT_R8_UNORM},
     {kLoadShaderIndexDXT3AToR8, VK_FORMAT_R8_SNORM},
     xenos::REXGPU_SWIZZLE_RRRR,
     true},
    {{kLoadShaderIndex64bpb, VK_FORMAT_BC4_UNORM_BLOCK, true},
     {kLoadShaderIndexDXT5AToR16SNorm, VK_FORMAT_R16_SNORM},
     xenos::REXGPU_SWIZZLE_RRRR},
    {{kLoadShaderIndexCTX1ToRG8, VK_FORMAT_R8G8_UNORM},
     {kLoadShaderIndexCTX1ToRG8, VK_FORMAT_R8G8_SNORM},
     xenos::REXGPU_SWIZZLE_RGGG,
     true},
    {{kLoadShaderIndexDXT3AAs1111ToRGBA8, VK_FORMAT_R8G8B8A8_UNORM},
     {kLoadShaderIndexDXT3AAs1111ToRGBA8, VK_FORMAT_R8G8B8A8_SNORM},
     xenos::REXGPU_SWIZZLE_RGBA,
     true},
    {{kLoadShaderIndexUnknown}, {kLoadShaderIndexUnknown}, xenos::REXGPU_SWIZZLE_RGBA},
    {{kLoadShaderIndexUnknown}, {kLoadShaderIndexUnknown}, xenos::REXGPU_SWIZZLE_RGBA},
};

constexpr VulkanTextureHostFormatPair GetBlockCompressedHostFormatPair(
    const VulkanTextureHostFormatPair& checked, const VulkanTextureHostFormatPair& decompressed) {
  if (!checked.format_unsigned.block_compressed) {
    return {{kLoadShaderIndexUnknown}, {kLoadShaderIndexUnknown}};
  }
  return {checked.format_unsigned, decompressed.format_signed, checked.swizzle, false};
}

constexpr std::array<VkFormat, 2> GetImageFormats(const VulkanTextureHostFormatPair& pair,
                                                  bool is_signed_version_separate,
                                                  bool is_signed_texture) {
  const VkFormat format_unsigned = pair.format_unsigned.format;
  const VkFormat format_signed = pair.format_signed.format;
  if (format_signed == VK_FORMAT_UNDEFINED) {
    return {format_unsigned, VK_FORMAT_UNDEFINED};
  }
  if (format_unsigned == VK_FORMAT_UNDEFINED) {
    return {format_signed, VK_FORMAT_UNDEFINED};
  }
  if (is_signed_version_separate) {
    return {is_signed_texture ? format_signed : format_unsigned, VK_FORMAT_UNDEFINED};
  }
  return {format_unsigned, format_signed != format_unsigned ? format_signed : VK_FORMAT_UNDEFINED};
}

}  // namespace texture_host_formats

}  // namespace rex::gpu::vulkan
