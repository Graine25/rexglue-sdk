/**
 * @file        gpu/xenos/host/metal/metal_settings.h
 * @brief       Settings of the Metal driver
 *
 * @copyright   Copyright (c) 2026 Rien Gupta <rgupta9@scu.edu>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <rex/setting.h>
#include <rex/types.h>

namespace rex::gpu::metal {

/** The Metal graphics driver owns one. */
class MetalSettings : public SettingOwner {
 public:
  MetalSettings() : SettingOwner("gpu.metal") {}

  REX_SETTING(i32, device, -1,
              "Index of the Metal device in MTLCopyAllDevices, -1 selects the system default",
              Range{-1, 15}, kInitOnly);
  REX_SETTING(i32, pipeline_creation_threads, -1,
              "Number of guest shader and pipeline compilation threads, -1 for auto, 0 compiles "
              "on the GPU thread",
              Range{-1, 32}, kRequiresRestart);
  REX_SETTING(bool, submit_on_primary_buffer_end, true,
              "Submit the command buffer when a PM4 primary buffer ends");
  REX_SETTING(bool, precise_interpolation, true,
              "Interpolate pixel shader inputs from the vertex values in the shader where the "
              "device has fragment shader barycentrics, so a value equal at every vertex stays "
              "exact",
              kRequiresRestart);
  REX_SETTING(bool, allow_gamma_unorm16, false,
              "Allow gpu.xenos.gamma_render_target_as_unorm16, which has known faults on Metal",
              kRequiresRestart);
  REX_SETTING(bool, transfer_fast_divmod, true,
              "Divide with exact multiply and shift sequences in the transfer shaders",
              kRequiresRestart);
  REX_SETTING(bool, transfer_sample_mask, true,
              "Draw a multisampled transfer destination one sample at a time with a sample mask "
              "output, unless the source is multisampled too",
              kRequiresRestart);
  REX_SETTING(bool, transfer_in_draw_pass, true,
              "Encode render target ownership transfers at the start of the render pass of the "
              "guest instead of in passes of their own");
  REX_SETTING(bool, texture_cache_use_private, true,
              "Keep guest textures in private storage where they are uploaded with blits",
              kRequiresRestart);
  REX_SETTING(bool, texture_upload_via_blit, true,
              "Upload textures through staging buffers and blits instead of replaceRegion",
              kRequiresRestart);
  REX_SETTING(bool, use_heaps, true,
              "Place guest textures in heaps, which costs less per texture and fragments less",
              kRequiresRestart);
  REX_SETTING(i32, heap_min_bytes, 33554432, "Smallest heap that guest textures get, in bytes",
              Range{1048576, 1073741824}, kRequiresRestart);
  REX_SETTING(bool, force_bc_decompress, false,
              "Decompress BC1, BC2, BC3, BC5 and DXN textures to RGBA8 and RG8 for debugging",
              kRequiresRestart);
  REX_SETTING(i32, memory_log_rate, 0,
              "Log the sizes of the render target, pipeline and instance buffers every N frames, "
              "0 to disable",
              Range{0, 100000});
};

}  // namespace rex::gpu::metal
