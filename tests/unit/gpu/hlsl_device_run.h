/**
 * @file        tests/unit/gpu/hlsl_device_run.h
 * @brief       The shaders, the resources and the draws of one run on a software device
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <algorithm>
#include <cstddef>
#include <span>
#include <vector>

#include <rex/types.h>
#include <rex/xenos/fetch.h>

#include "hlsl_run.h"
#include "xenos/shader/shader_container.h"

namespace rex::test {

inline constexpr rex::f32 kHLSLClearValue = -12345.0f;

inline constexpr rex::u32 kOnePixelPointSize = 8;

struct HLSLHostFormat {
  rex::u32 dxgi = 0;
  rex::u32 vulkan = 0;

  bool operator==(const HLSLHostFormat&) const = default;
};

inline constexpr HLSLHostFormat kHLSLR8Uint = {62, 13};
inline constexpr HLSLHostFormat kHLSLR16Uint = {57, 74};
inline constexpr HLSLHostFormat kHLSLR32Uint = {42, 98};
inline constexpr HLSLHostFormat kHLSLR32G32Uint = {17, 101};
inline constexpr HLSLHostFormat kHLSLR32G32B32A32Uint = {3, 107};
inline constexpr HLSLHostFormat kHLSLR8G8B8A8Uint = {30, 41};
inline constexpr HLSLHostFormat kHLSLR8G8B8A8Typeless = {27, 41};
inline constexpr HLSLHostFormat kHLSLR8G8B8A8Unorm = {28, 37};
inline constexpr HLSLHostFormat kHLSLR8G8B8A8Snorm = {31, 38};
inline constexpr HLSLHostFormat kHLSLB5G6R5Unorm = {85, 4};
inline constexpr HLSLHostFormat kHLSLR16G16B16A16Float = {10, 97};
inline constexpr HLSLHostFormat kHLSLR32Float = {41, 100};

enum class HLSLViewDimension : rex::u8 {
  k2D,
  k2DArray,
  k3D,
  kCube,
};

enum class HLSLTopology : rex::u8 {
  kPointList,
  kTriangleList,
};

struct HLSLVertexInput {
  rex::xenos::ShaderUsage usage = rex::xenos::ShaderUsage::kPosition;
  rex::u8 usage_index = 0;
  rex::u32 stride = 16;
  std::vector<rex::u8> bytes;
};

struct HLSLTexture {
  rex::u32 descriptor_index = 0;
  HLSLHostFormat format = kHLSLR8G8B8A8Uint;
  HLSLHostFormat view_format;
  HLSLViewDimension view_dimension = HLSLViewDimension::k2D;
  bool is_float = false;
  rex::u32 swizzle = rex::xenos::REXGPU_SWIZZLE_RGBA;
  rex::u32 view_mip_count = 0;
  rex::u32 width = 1;
  rex::u32 height = 1;
  rex::u32 depth_or_array_size = 1;
  rex::u32 mip_count = 1;
  std::vector<std::vector<rex::u8>> subresources;

  rex::u32 GetViewMipCount() const { return view_mip_count ? view_mip_count : mip_count; }
};

struct HLSLSampler {
  rex::u32 descriptor_index = 0;
  rex::xenos::ClampMode clamp_x = rex::xenos::ClampMode::kClampToEdge;
  rex::xenos::ClampMode clamp_y = rex::xenos::ClampMode::kClampToEdge;
  rex::xenos::ClampMode clamp_z = rex::xenos::ClampMode::kClampToEdge;
  bool mag_linear = false;
  bool min_linear = false;
  bool mip_linear = false;
  rex::xenos::AnisoFilter aniso_filter = rex::xenos::AnisoFilter::kDisabled;
  bool is_base_map = false;
  rex::u32 mip_min_level = 0;
  rex::xenos::BorderColor border_color = rex::xenos::BorderColor::k_ABGR_Black;
  bool force_w_to_max = false;
};

struct HLSLVertexBuffer {
  rex::u32 location = 0;
  std::vector<rex::u32> words;
  rex::u32 offset = 0;
  rex::u32 fetch_word = 0;
  rex::u32 element = 0;
};

inline void WriteVertexElementRow(const rex::xenos::ShaderBindingLayout& layout,
                                  const HLSLVertexBuffer& buffer,
                                  const std::array<rex::u32, 2>& first, rex::u8* block) {
  const rex::xenos::SharedConstant* rows =
      layout.FindSharedConstant(rex::xenos::kVertexElementsName);
  REQUIRE(rows != nullptr);
  REQUIRE(buffer.location < rows->count);
  const Bits4 row = {first[0], first[1], buffer.fetch_word, buffer.element};
  std::memcpy(block + rows->offset + size_t{16} * buffer.location, row.data(), sizeof(row));
}

struct HLSLDraw {
  std::vector<Float4> vertex_constants;
  std::vector<Float4> pixel_constants;
  std::vector<rex::u8> shared_constants;
  rex::u32 first_vertex = 0;
  rex::u32 vertex_count = 1;
};

struct HLSLRun {
  std::span<const rex::u8> vertex_shader;
  std::span<const rex::u8> pixel_shader;
  HLSLTopology topology = HLSLTopology::kPointList;
  std::vector<HLSLVertexInput> vertex_inputs;
  std::vector<HLSLVertexBuffer> vertex_buffers;
  std::vector<HLSLTexture> textures;
  std::vector<HLSLSampler> samplers;
  std::vector<HLSLDraw> draws;
  bool capture_point_size = false;
};

template <typename GetTexture>
size_t CountDrawRecords(size_t first, size_t record_count, size_t highest_count,
                        GetTexture get_texture) {
  const size_t end = std::min(record_count, first + highest_count);
  size_t last = first + 1;
  while (last < end && get_texture(last) == get_texture(first)) {
    ++last;
  }
  return last - first;
}

}  // namespace rex::test
