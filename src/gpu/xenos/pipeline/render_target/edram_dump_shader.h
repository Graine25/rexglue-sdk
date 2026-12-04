/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include <rex/assert.h>
#include <rex/xenos/format.h>
#include <rex/xenos/state.h>

namespace rex::gpu {

// Emits the compute shader that copies a host render target's samples into the
// EDRAM buffer in guest tile layout, the first half of a resolve on the host
// render target path. Backend-independent: the result is SPIR-V, which Vulkan
// consumes directly and Metal takes through spirv_to_dxil and Apple's Metal
// Shader Converter.
//
// With EdramDumpShaderKey::direct_resolve, the same shader stores into the
// resolve destination in the guest texture layout instead, doing in one pass
// what the dump and the resolve copy do in two - in the plain 1x1 layout or
// the resolution-scaled group-packed one, as native_layout selects.

union EdramDumpShaderKey {
  u32 key;
  struct {
    xenos::MSAASamples msaa_samples : 2;
    u32 resource_format : 4;
    // Last bit because this affects the pipeline - after sorting, only change
    // it at most once. Depth buffers have an additional stencil SRV.
    u32 is_depth : 1;
    // Writing this native render target into a scaled destination duplicates
    // its guest pixels across the host pixels covering them.
    u32 source_scale_native : 1;
    // Address the destination - the EDRAM buffer, or the resolve destination
    // for direct_resolve - with the plain 1x1 layout rather than the scaled
    // one. Only meaningful with resolution scaling, where it marks a fully
    // native resolve; every source of one is source_scale_native too.
    u32 native_layout : 1;
    // Store into the resolve destination rather than the EDRAM buffer,
    // skipping the round trip. Only for resolves the copy would do bitwise -
    // the format-converting ones stay on the EDRAM path. A scaled destination
    // is written in the group-packed layout, out of a windowed binding, so the
    // destination base push constant is unused there.
    u32 direct_resolve : 1;
  };

  EdramDumpShaderKey() : key(0) { REX_STATIC_ASSERT_SIZE(*this, sizeof(key)); }

  struct Hasher {
    size_t operator()(const EdramDumpShaderKey& hashed_key) const {
      return std::hash<u32>{}(hashed_key.key);
    }
  };
  bool operator==(const EdramDumpShaderKey& other_key) const { return key == other_key.key; }
  bool operator!=(const EdramDumpShaderKey& other_key) const { return !(*this == other_key); }
  bool operator<(const EdramDumpShaderKey& other_key) const { return key < other_key.key; }

  xenos::ColorRenderTargetFormat GetColorFormat() const {
    REX_ASSERT(!is_depth);
    return xenos::ColorRenderTargetFormat(resource_format);
  }
  xenos::DepthRenderTargetFormat GetDepthFormat() const {
    REX_ASSERT(is_depth);
    return xenos::DepthRenderTargetFormat(resource_format);
  }
};

// A direct resolve dispatches over destination pixels rather than EDRAM
// samples, so that the guest texture layout's contiguous runs line up with
// whole stores. Four 32bpp pixels (or two 64bpp ones) are 16 adjacent bytes;
// the next four are elsewhere in the tile, so a thread does two of them.
constexpr u32 kEDRAMDumpShaderResolvePixelsPerStore = 4;
constexpr u32 kEDRAMDumpShaderResolvePixelsPerThreadAt32bpp =
    kEDRAMDumpShaderResolvePixelsPerStore * 2;
// Pixels per thread, which is halved for 64bpp - a 16-byte store covers half
// as many of them.
constexpr u32 GetEdramDumpShaderResolvePixelsPerThread(bool is_64bpp) {
  return kEDRAMDumpShaderResolvePixelsPerThreadAt32bpp >> u32(is_64bpp);
}
// 64 threads per group, like the resolve copy shaders.
constexpr u32 kEDRAMDumpShaderResolveThreadsPerGroupX = 8;
constexpr u32 kEDRAMDumpShaderResolveThreadsPerGroupY = 8;

// There's no strict dependency on the group size in dumping, for simplicity of
// calculations especially with resolution scaling, dividing manually (as the
// group size is not unlimited). The only restriction is that an integer
// multiple of it must be 80x16 samples (and no larger than that) for 32bpp, or
// 40x16 samples for 64bpp (because only a half of the pair of tiles may need to
// be dumped). Using 8x16 since that's 128 - the minimum required group size on
// Vulkan, and the maximum number of lanes in a subgroup on Vulkan.
constexpr u32 kEDRAMDumpShaderSamplesPerGroupX = 8;
constexpr u32 kEDRAMDumpShaderSamplesPerGroupY = 16;

// Push constants, in the order the shader declares them.
enum EdramDumpShaderPushConstant : u32 {
  // May be different for different sources.
  kEDRAMDumpShaderPushConstantPitches,
  // May be changed multiple times for the same source.
  kEDRAMDumpShaderPushConstantOffsets,

  // EdramDumpShaderKey::direct_resolve only, and constant across a resolve -
  // draw_state::ResolveCopyShaderConstants, plus the resolve height, which the
  // copy shaders don't need because their dispatch is exactly the resolve
  // rectangle while this one is the tiles covering it.
  kEDRAMDumpShaderPushConstantResolveEdramInfo,
  kEDRAMDumpShaderPushConstantResolveCoordinateInfo,
  kEDRAMDumpShaderPushConstantResolveDestInfo,
  kEDRAMDumpShaderPushConstantResolveDestCoordinateInfo,
  kEDRAMDumpShaderPushConstantResolveDestBase,
  kEDRAMDumpShaderPushConstantResolveHeightDiv8,
  // Where this dispatch's first tile sits in the resolve's tile grid, so the
  // threads can place themselves without dividing the linear index back out.
  kEDRAMDumpShaderPushConstantResolveDispatchTile,

  kEDRAMDumpShaderPushConstantCount,
};

// kEDRAMDumpShaderPushConstantResolveDispatchTile.
union EdramDumpShaderResolveDispatchTile {
  u32 packed;
  struct {
    u32 tile_x : xenos::kEDRAMPitchTilesBits;
    u32 tile_y : xenos::kEDRAMPitchTilesBits;
  };
  EdramDumpShaderResolveDispatchTile() : packed(0) {
    REX_STATIC_ASSERT_SIZE(*this, sizeof(packed));
  }
};

union EdramDumpShaderPitches {
  u32 pitches;
  struct {
    // Both in tiles.
    u32 dest_pitch : xenos::kEDRAMPitchTilesBits;
    u32 source_pitch : xenos::kEDRAMPitchTilesBits;
  };
  EdramDumpShaderPitches() : pitches(0) { REX_STATIC_ASSERT_SIZE(*this, sizeof(pitches)); }
  bool operator==(const EdramDumpShaderPitches& other_pitches) const {
    return pitches == other_pitches.pitches;
  }
  bool operator!=(const EdramDumpShaderPitches& other_pitches) const {
    return !(*this == other_pitches);
  }
};

union EdramDumpShaderOffsets {
  u32 offsets;
  struct {
    // May be beyond the EDRAM tile count in case of EDRAM addressing wrapping,
    // and another tile count beyond for a render target in the next period,
    // thus + 2 bits.
    u32 dispatch_first_tile : xenos::kEDRAMBaseTilesBits + 2;
    u32 source_base_tiles : xenos::kEDRAMBaseTilesBits;
  };
  EdramDumpShaderOffsets() : offsets(0) { REX_STATIC_ASSERT_SIZE(*this, sizeof(offsets)); }
  bool operator==(const EdramDumpShaderOffsets& other_offsets) const {
    return offsets == other_offsets.offsets;
  }
  bool operator!=(const EdramDumpShaderOffsets& other_offsets) const {
    return !(*this == other_offsets);
  }
};

// What the emitter can't derive from the key: the binding model to declare the
// resources in, and the host properties the guest layout is resolved against.
struct EdramDumpShaderOptions {
  // SPIR-V version to emit, as glslang's SpirvBuilder takes it.
  u32 spirv_version = 0x00010000;

  // Descriptor sets of the destination buffer - the EDRAM buffer, or the
  // resolve destination for a direct_resolve key - and of the source render
  // target. The source's stencil, when the key is a depth one, is binding 1 of
  // the source set; everything else is binding 0 of its set.
  u32 descriptor_set_dest = 0;
  u32 descriptor_set_source = 1;

  // Guest-to-host resolution scale, which the tile addressing is computed
  // against.
  u32 resolution_scale_x = 1;
  u32 resolution_scale_y = 1;

  // Whether the host can give 2x MSAA render targets real 2-sample attachments
  // rather than emulating them on 4-sample ones, which decides where guest 2x
  // samples live.
  bool msaa_2x_attachments_supported = false;

  // Whether the backend stores this color format's ownership-transfer view as
  // an integer texture, so the source is sampled as uint rather than float.
  // Ignored for depth keys. The backends own their format policy, so this
  // comes in rather than being derived here.
  bool source_is_uint = false;

  // float24 depth handling, from the cvars of the same name as the backend
  // resolved them: whether guest depth was already rounded to float24 by the
  // pixel shader, and whether rounding is to nearest even rather than toward
  // zero.
  bool depth_float24_round = false;
  bool depth_float24_convert_in_pixel_shader = false;
};

// Returns the SPIR-V words of the dump shader for one key, or an empty vector
// if the key's format is not dumpable.
std::vector<u32> BuildEdramDumpShaderSpirv(EdramDumpShaderKey key,
                                           const EdramDumpShaderOptions& options);

}  // namespace rex::gpu
