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
 * @modified    Rien Gupta, 2026 - Moved the EDRAM dump shader key, constants and SPIR-V emitter
 *              out of the Vulkan render target cache, added the direct resolve variant
 */

#pragma once

#include <vector>

#include <rex/assert.h>
#include <rex/hash.h>
#include <rex/types.h>
#include <rex/xenos/format.h>
#include <rex/xenos/state.h>

namespace rex::gpu {

union EDRAMDumpShaderKey {
  u32 key;
  struct {
    xenos::MSAASamples msaa_samples : 2;
    u32 resource_format : 4;
    u32 is_depth : 1;
    u32 direct_resolve : 1;
  };

  EDRAMDumpShaderKey() : key(0) { REX_STATIC_ASSERT_SIZE(*this, sizeof(key)); }

  using Hasher = rex::KeyHasher<EDRAMDumpShaderKey>;
  bool operator==(const EDRAMDumpShaderKey& other_key) const { return key == other_key.key; }
  bool operator!=(const EDRAMDumpShaderKey& other_key) const { return !(*this == other_key); }
  bool operator<(const EDRAMDumpShaderKey& other_key) const { return key < other_key.key; }

  xenos::ColorRenderTargetFormat GetColorFormat() const {
    REX_ASSERT(!is_depth);
    return static_cast<xenos::ColorRenderTargetFormat>(resource_format);
  }
  xenos::DepthRenderTargetFormat GetDepthFormat() const {
    REX_ASSERT(is_depth);
    return static_cast<xenos::DepthRenderTargetFormat>(resource_format);
  }

  bool IsFormatDumpable() const {
    if (is_depth) {
      return resource_format <= static_cast<u32>(xenos::DepthRenderTargetFormat::kD24FS8);
    }
    return xenos::IsColorRenderTargetFormatValid(GetColorFormat());
  }
};

union EDRAMDumpPitches {
  u32 pitches;
  struct {
    u32 dest_pitch : xenos::kEDRAMPitchTilesBits;
    u32 source_pitch : xenos::kEDRAMPitchTilesBits;
  };
  EDRAMDumpPitches() : pitches(0) { REX_STATIC_ASSERT_SIZE(*this, sizeof(pitches)); }
  bool operator==(const EDRAMDumpPitches& other_pitches) const {
    return pitches == other_pitches.pitches;
  }
  bool operator!=(const EDRAMDumpPitches& other_pitches) const { return !(*this == other_pitches); }
};

union EDRAMDumpOffsets {
  u32 offsets;
  struct {
    u32 dispatch_first_tile : xenos::kEDRAMBaseTilesBits + 1;
    u32 source_base_tiles : xenos::kEDRAMBaseTilesBits;
  };
  EDRAMDumpOffsets() : offsets(0) { REX_STATIC_ASSERT_SIZE(*this, sizeof(offsets)); }
  bool operator==(const EDRAMDumpOffsets& other_offsets) const {
    return offsets == other_offsets.offsets;
  }
  bool operator!=(const EDRAMDumpOffsets& other_offsets) const { return !(*this == other_offsets); }
};

inline constexpr u32 kEDRAMDumpShaderSamplesPerGroupX = 8;
inline constexpr u32 kEDRAMDumpShaderSamplesPerGroupY = 16;

inline constexpr u32 kEDRAMDumpShaderResolvePixelsPerStore = 4;
inline constexpr u32 kEDRAMDumpShaderResolvePixelsPerThreadAt32bpp =
    kEDRAMDumpShaderResolvePixelsPerStore * 2;
constexpr u32 GetEDRAMDumpShaderResolvePixelsPerThread(bool is_64bpp) {
  return kEDRAMDumpShaderResolvePixelsPerThreadAt32bpp >> static_cast<u32>(is_64bpp);
}
inline constexpr u32 kEDRAMDumpShaderResolveThreadsPerGroupX = 8;
inline constexpr u32 kEDRAMDumpShaderResolveThreadsPerGroupY = 8;

// NOLINTNEXTLINE(performance-enum-size): indexes 32-bit shader constants
enum EDRAMDumpShaderPushConstant : u32 {
  kEDRAMDumpShaderPushConstantPitches,
  kEDRAMDumpShaderPushConstantOffsets,

  kEDRAMDumpShaderPushConstantResolveEDRAMInfo,
  kEDRAMDumpShaderPushConstantResolveCoordinateInfo,
  kEDRAMDumpShaderPushConstantResolveDestInfo,
  kEDRAMDumpShaderPushConstantResolveDestCoordinateInfo,
  kEDRAMDumpShaderPushConstantResolveDestBase,
  kEDRAMDumpShaderPushConstantResolveHeightDiv8,
  kEDRAMDumpShaderPushConstantResolveDispatchTile,

  kEDRAMDumpShaderPushConstantCount,
};

union EDRAMDumpShaderResolveDispatchTile {
  u32 packed;
  struct {
    u32 tile_x : xenos::kEDRAMPitchTilesBits;
    u32 tile_y : xenos::kEDRAMPitchTilesBits;
    u32 width_tiles : xenos::kEDRAMPitchTilesBits;
  };
  EDRAMDumpShaderResolveDispatchTile() : packed(0) {
    REX_STATIC_ASSERT_SIZE(*this, sizeof(packed));
  }
};

struct EDRAMDumpShaderOptions {
  u32 descriptor_set_dest = 0;
  u32 descriptor_set_source = 1;

  u32 resolution_scale_x = 1;
  u32 resolution_scale_y = 1;

  bool msaa_2x_attachments_supported = false;

  bool source_is_uint = false;
  bool source_16_is_float = false;
  bool gamma_as_unorm16 = false;

  bool depth_float24_round = false;
};

std::vector<u32> BuildEDRAMDumpShaderSPIRV(EDRAMDumpShaderKey key,
                                           const EDRAMDumpShaderOptions& options);

}  // namespace rex::gpu
