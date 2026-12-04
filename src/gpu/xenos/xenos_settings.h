/**
 * @file        gpu/xenos/xenos_settings.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <string>

#include <rex/platform.h>
#include <rex/setting.h>
#include <rex/types.h>

namespace rex::gpu {

/** Zero-copy shared memory pays off on the unified memory of ARM64 hosts. */
#if defined(REX_ARCH_ARM64) && REX_ARCH_ARM64
inline constexpr bool kSharedMemoryZeroCopyDefault = true;
#else
inline constexpr bool kSharedMemoryZeroCopyDefault = false;
#endif

/** The gpu.xenos settings. The Xenos graphics driver derives from it. */
class XenosSettings : public SettingOwner {
 public:
  REX_SETTING(bool, present_letterbox, true, "Keep the title's aspect ratio when presenting");
  REX_SETTING(std::string, present_aspect, "",
              "Aspect ratio to present at as W:H, such as 16:9, instead of the video mode's. "
              "Empty keeps the video mode's. Title code can set it while content of another "
              "ratio shows",
              kNoSave);
  REX_SETTING(i32, present_safe_area_x, 90, "Horizontal title safe area percent", Range{50, 100});
  REX_SETTING(i32, present_safe_area_y, 90, "Vertical title safe area percent", Range{50, 100});
  REX_SETTING(bool, present_dither, false, "Dither when presenting to an 8 bit swap chain");
  REX_SETTING(bool, present_allow_overscan_cutoff, false, "Allow cutting off overscan");
  REX_SETTING(std::string, readback_resolve, "none",
              "Controls CPU readback of render to texture resolve results",
              Allowed("none", "fast", "some", "full"));
  REX_SETTING(bool, readback_memexport, true,
              "Enable CPU readback of shader memexport writes. Keeps guest memory coherent and "
              "adds GPU and CPU sync cost");
  REX_SETTING(i32, query_occlusion_fake_sample_count, 1000,
              "Fake sample count for occlusion queries", Range{1, 100000});
  REX_SETTING(bool, allow_invalid_fetch_constants, false, "Allow invalid fetch constants");
  REX_SETTING(std::string, dump_shaders, "", "Path to dump shaders to");
  REX_SETTING(std::string, swap_post_effect, "none", "Swap post effect",
              Allowed("none", "fxaa", "fxaa_extreme"), kRequiresRestart);
  REX_SETTING(bool, store_shaders, true,
              "Keep compiled shaders on disk and load them on later runs to avoid stutter");
  REX_SETTING(bool, mrt_edram_used_range_clamp_to_min, true,
              "Clamp MRT EDRAM used range to minimum");
  REX_SETTING(bool, execute_unclipped_draw_vs_on_cpu_for_psi_render_backend, true,
              "Execute the unclipped draw vertex shader on the CPU for the pixel shader interlock "
              "render backend");
  REX_SETTING(i32, texture_cache_memory_limit_render_to_texture, 24,
              "Texture cache memory limit for render to texture (MB)", Range{1, 256},
              kRequiresRestart);
  REX_SETTING(i32, texture_cache_memory_limit_soft, 384, "Soft texture cache memory limit (MB)",
              Range{64, 4096}, kRequiresRestart);
  REX_SETTING(i32, texture_cache_memory_limit_hard, 768, "Hard texture cache memory limit (MB)",
              Range{128, 8192}, kRequiresRestart);
  REX_SETTING(i32, texture_cache_memory_limit_soft_lifetime, 30,
              "Soft texture cache memory limit lifetime (seconds)", Range{1, 3600});
  REX_SETTING(bool, pre_mask_resolve_l2_block, true,
              "Mask scaled resolve L2 blocks to the write range before iterating");
  REX_SETTING(bool, force_convert_line_loops_to_strips, false,
              "Force convert line loops to strips");
  REX_SETTING(bool, force_convert_quad_lists_to_triangle_lists, false,
              "Force convert quad lists to triangle lists");
  REX_SETTING(bool, force_convert_triangle_fans_to_lists, false,
              "Force convert triangle fans to lists");
  REX_SETTING(i32, primitive_processor_cache_min_indices, 0,
              "Minimum indices for primitive processor cache", Range{0, 1000000});
  REX_SETTING(bool, half_pixel_offset, true, "Enable half pixel offset");
  REX_SETTING(bool, resolve_resolution_scale_fill_half_pixel_offset, true,
              "Fill half pixel offset during resolution scale resolve");
  REX_SETTING(bool, execute_unclipped_draw_vs_on_cpu, true,
              "Execute the unclipped draw vertex shader on the CPU");
  REX_SETTING(bool, execute_unclipped_draw_vs_on_cpu_with_scissor, false,
              "Execute the unclipped draw vertex shader on the CPU with scissor");
  REX_SETTING(bool, clear_memory_page_state, true,
              "Refresh the page valid state from GPU written memory at frame end. Turning it off "
              "lowers CPU cost but may break memory coherency");
  REX_SETTING(bool, occlusion_query_enable, true, "Enable host occlusion query handling");
  REX_SETTING(bool, readback_resolve_half_pixel_offset, false,
              "When draw resolution scaling is active, sample from the center of each scaled block "
              "during resolve readback downscale");
  REX_SETTING(bool, readback_memexport_fast, true,
              "Use fast double buffered memexport readback when possible, with automatic fallback "
              "to full synchronous readback");
  REX_SETTING(
      bool, async_shader_compilation, true,
      "Compile shaders and create pipelines asynchronously in background threads. This reduces "
      "stutter but may cause brief visual artifacts while pipelines are being prepared");
  REX_SETTING(bool, native_2x_msaa, true, "Enable native 2x MSAA");
  REX_SETTING(bool, depth_float24_round, false, "Round float24 depth values");
  REX_SETTING(bool, depth_float24_convert_in_pixel_shader, false,
              "Convert float24 depth in pixel shader");
  REX_SETTING(bool, depth_transfer_not_equal_test, true,
              "Use the not equal test for depth transfer");
  REX_SETTING(bool, gamma_render_target_as_unorm16, true,
              "Use R16G16B16A16_UNORM for gamma render targets (more accurate than sRGB)");
  REX_SETTING(bool, snorm16_render_target_full_range, true,
              "Use full range for SNORM16 render targets");
  REX_SETTING(bool, direct_host_resolve, true,
              "Resolve from host render targets to shared memory when possible");
  REX_SETTING(bool, texture_3d_to_2d, true, "Sample 3D textures as 2D textures");

  REX_SETTING(bool, alu_round_toward_zero, true,
              "Round vertex shader sums and products toward zero like Xenos, with unfused "
              "multiply-adds and saturating overflow");
  REX_SETTING(bool, texture_point_snap, false,
              "Snap point sampled 2D texture coordinates to texel centers, picking the guest texel "
              "when the resolution is scaled");
  REX_SETTING(bool, texture_border_color_frac, true,
              "Compute the share of a texture fetch footprint on the border for getBCF");
  REX_SETTING(
      bool, xenos_sample_positions, false,
      "Rasterize 2x and 4x MSAA render targets at the Xenos sample positions where supported");
  REX_SETTING(bool, native_stencil_value_output, true,
              "Output the stencil reference from pixel shaders where supported, such as for copies "
              "between render targets");
  REX_SETTING(bool, no_discard_stencil_in_transfer_pipelines, false,
              "Skip the stencil bit discard in render target transfer pipelines");
  REX_SETTING(bool, value_convert_7e3_8888_reuse, true,
              "Decode a 7e3 EDRAM tile reused as 8_8_8_8 under blending instead of reinterpreting "
              "its bits");
  REX_SETTING(bool, aliased_depth_read_only, true,
              "Keep depth bound read only for host render targets when color writes only alias the "
              "unused stencil bits");
  REX_SETTING(bool, depth_bias_shader_offset, false,
              "Apply the polygon offset of decal draws to host render targets in the shader");
  REX_SETTING(bool, window_offset_in_edram, true,
              "Apply the window offset in EDRAM, so every predicated tile renders where the depth "
              "prepass did");
  REX_SETTING(bool, debug_msaa_2x_as_4x, false,
              "Use 4x MSAA with 2 samples instead of native 2x MSAA");
  REX_SETTING(
      bool, draw_resolution_scaled_texture_offsets, true,
      "Scale the texel offsets of fetches from render to texture results with the resolution");
  REX_SETTING(u32, draw_resolution_scale_threshold, 0,
              "Pitch in pixels at or below which render targets are not scaled, 0 scales all");
  REX_SETTING(bool, use_fuzzy_alpha_epsilon, false,
              "Compare alpha approximately in the alpha test, against flicker on Nvidia GPUs");
  REX_SETTING(bool, force_convert_triangle_strips_to_lists, false,
              "Convert triangle strips to triangle lists on the CPU");
  REX_SETTING(bool, ignore_32bit_vertex_index_support, false,
              "Pre-mask and pre-swap 32 bit indices as on GPUs without full 32 bit index support, "
              "for testing");
  REX_SETTING(
      bool, shared_memory_zero_copy, kSharedMemoryZeroCopyDefault,
      "Alias guest memory as the GPU shared memory buffer instead of uploading changed pages",
      kRequiresRestart);
  REX_SETTING(bool, enable_host_buffer, true,
              "Import guest memory as a second GPU buffer, so memory export and resolve readback "
              "reach the CPU without a staging copy",
              kRequiresRestart);
  REX_SETTING(bool, memexport_enable, true, "Make memory export results visible to the CPU");
  REX_SETTING(
      bool, memexport_await_pixel_exports, true,
      "Wait for pixel shader memory export at fences, interrupts and coherency requests for "
      "its range");
  REX_SETTING(bool, memexport_await_vertex_exports, false,
              "Wait for vertex shader memory export at fences, interrupts and coherency requests "
              "for its range");
  REX_SETTING(std::string, occlusion_query, "strict",
              "Occlusion query handling for EVENT_WRITE_ZPD",
              Allowed("fake", "fast", "fast-alt", "strict"));
  REX_SETTING(i32, occlusion_query_fake_lower_threshold, 80,
              "Lowest fake sample count written for an occlusion query, -1 writes nothing",
              Range{-1, 1000000});
  REX_SETTING(i32, occlusion_query_fake_upper_threshold, 100,
              "Highest fake sample count written for an occlusion query", Range{0, 1000000});
  REX_SETTING(bool, occlusion_query_full_counters, false,
              "Emulate the ZFail, StencilFail and total occlusion counters in shaders");
  REX_SETTING(bool, occlusion_query_viz, false, "Run VIZ_QUERY visibility tests for draws");
  REX_SETTING(bool, async_shader_vs_interpreter, true,
              "Draw new vertex shaders with the ucode interpreter while they compile");
  REX_SETTING(bool, async_shader_vs_interpreter_debug_color, false,
              "Draw interpreted vertex shader stand-ins in flat grey");
  REX_SETTING(bool, async_shader_skip_draws, true,
              "Skip draws whose shaders are compiling and have no interpreter stand-in");
  REX_SETTING(std::string, async_shader_inline_hashes, "",
              "Comma separated hexadecimal ucode hashes of shaders whose draws wait for their "
              "pipeline");
  REX_SETTING(std::string, spirv_version_override, "1.0",
              "SPIR-V version of translated shaders, or empty to use 1.5 where the driver accepts "
              "it and 1.0 elsewhere",
              Allowed("", "1.0", "1.3", "1.4", "1.5", "1.6"));
  REX_SETTING(bool, spirv_disable_rounding_mode_rte, false,
              "Omit the RoundingModeRTE capability from translated shaders");
  REX_SETTING(bool, spirv_disable_signed_zero_inf_nan_preserve, false,
              "Omit the SignedZeroInfNanPreserve capability from translated shaders");
  REX_SETTING(bool, spirv_pixel_interlock_only, false,
              "Use pixel interlock even where sample interlock is available");
  REX_SETTING(bool, spirv_fine_derivatives, false,
              "Use fine derivatives for texture gradients instead of coarse");
  REX_SETTING(bool, spirv_no_contraction_all, false,
              "Forbid fusing every multiply and add in translated shaders");
  REX_SETTING(bool, spirv_moltenvk_allow_contraction, true,
              "Omit NoContraction decorations on MoltenVK, whose MSL helpers for them disable "
              "optimization");
  REX_SETTING(std::string, shader_bisect_ps_hash, "",
              "Hexadecimal ucode hash of the pixel shader to bisect");
  REX_SETTING(i32, shader_bisect_instruction, -1,
              "Instruction of the bisected shader to snapshot a register at, -1 for none");
  REX_SETTING(i32, shader_bisect_register, -1,
              "Register of the bisected shader to write to color 0, -1 for none");
  REX_SETTING(i32, shader_bisect_probe, 0,
              "What the bisected shader writes to color 0 for the register");
  REX_SETTING(bool, shader_bisect_cut, false,
              "Stop the bisected shader after the snapshot instruction");
  REX_SETTING(bool, debug_markers, false,
              "Insert debug markers into GPU command streams for tools such as RenderDoc");
  REX_SETTING(bool, shader_profiling, false, "Log shader translation and pipeline creation times");
  REX_SETTING(bool, log_guest_driven_gpu_register_written_values, false,
              "Log each GPU register write of the guest");
  REX_SETTING(bool, log_draws, false, "Log each draw");
  REX_SETTING(bool, log_resolves, false, "Log each resolve");
  REX_SETTING(bool, log_transfers, false, "Log each EDRAM ownership transfer");
  REX_SETTING(bool, log_samplers, false, "Log the host sampler made from each fetch constant");
  REX_SETTING(bool, log_texture_loads, false, "Log each texture load");
  REX_SETTING(bool, occlusion_query_log, false, "Log occlusion query lifetimes and statistics");

 protected:
  XenosSettings() : SettingOwner("gpu.xenos") {}
};

}  // namespace rex::gpu
