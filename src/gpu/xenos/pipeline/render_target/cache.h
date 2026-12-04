/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#pragma once

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <unordered_map>
#include <utility>
#include <vector>

#include <format>
#include <rex/assert.h>

#include "gpu/xenos/draw_extent_estimator.h"
#include "gpu/xenos/xenos_settings.h"
#include "gpu/xenos/draw_state.h"
#include <rex/xenos/register.h>
#include "gpu/xenos/pipeline/shader/shader.h"
#include <rex/xenos/state.h>
#include <memory>
#include <rex/hash.h>
#include <rex/utility.h>
#include <rex/xenos/format.h>
#include <rex/types.h>
#include "gpu/xenos/xenos_export.h"

namespace rex::gpu {

class RenderTargetCache {
 public:
  // High-level emulation logic implementation path.
  enum class Path {
    // Approximate method using conventional host render targets and copying
    // ("transferring ownership" of tiles) between render targets to support
    // aliasing.
    //
    // May be irreparably inaccurate, completely at the mercy of the host API's
    // fixed-function output-merger, primarily because it has to perform
    // blending - and when using a different pixel format, it will behave
    // differently (the most important factor here is the range - it's clamped
    // for normalized formats, but not for floating-point ones).
    //
    // On a Direct3D 11-level device, formats which can be mapped directly
    // (disregarding things like blending internal precision details):
    // - 8_8_8_8
    // - 2_10_10_10
    // - 32_FLOAT
    // - 32_32_FLOAT
    // - D24S8
    // Can be mapped directly, but require handling in shaders:
    // - D24FS8 with truncated SV_DepthLessEqual output (or SV_Depth, which is
    //   suboptimal, as it prevents early depth / stencil from working). To
    //   support bit-exact reinterpretation to and from D24F for unmodified
    //   areas using pixel shader depth output without unrestricted depth range,
    //   0...1 of the guest depth should be mapped to 0...0.5 on the host in the
    //   viewport and conversion.
    // Can be mapped directly, but not supporting rare edge cases:
    // - 16_16_FLOAT, k_16_16_16_16_FLOAT - the Xenos float16 doesn't have
    //   special values.
    // Significant differences:
    // - 8_8_8_8_GAMMA - the piecewise linear gamma precision distribution
    //   encoding is very different from sRGB. Linear space blending can be
    //   obtained by promoting to R16G16B16A16_UNORM, but for compact storage,
    //   conversion in pixel shader output may be done, though it results in
    //   incorrect blending, especially visible on decals in 4D5307E6. Emulating
    //   by replacing the encoding with sRGB for render target writes and
    //   resolved texture reads could work for some games, but certain games,
    //   such as 4541080F, perform piecewise gamma encoding calculations in
    //   their code, and that produces noticeably incorrect results if the
    //   encoding is changed in guest texture memory.
    // - 2_10_10_10_FLOAT - ranges significantly different than in float16, much
    //   smaller RGB range, and alpha is fixed-point and has only 2 bits.
    // - 16_16, 16_16_16_16 - has -32 to 32 range, not -1 to 1 - need either to
    //   truncate the range for blending to work correctly, or divide by 32 in
    //   shaders breaking multiplication in blending.
    kHostRenderTargets,

    // Custom output-merger implementation, with full per-pixel and per-sample
    // control, however, only available on hosts with raster-ordered writes from
    // pixel shaders.
    kPixelShaderInterlock,
  };

  // Pixel shader interlock implementation helpers.

  // Appended to the format in the format constant via bitwise OR.
  enum : u32 {
    kPSIColorFormatFlag_64bpp_Shift = xenos::kColorRenderTargetFormatBits,
    // Requires clamping of blending sources and factors.
    kPSIColorFormatFlag_FixedPointColor_Shift,
    kPSIColorFormatFlag_FixedPointAlpha_Shift,

    kPSIColorFormatFlag64bpp = u32(1) << kPSIColorFormatFlag_64bpp_Shift,
    kPSIColorFormatFlagFixedPointColor = u32(1) << kPSIColorFormatFlag_FixedPointColor_Shift,
    kPSIColorFormatFlagFixedPointAlpha = u32(1) << kPSIColorFormatFlag_FixedPointAlpha_Shift,
  };

  static constexpr u32 AddPSIColorFormatFlags(xenos::ColorRenderTargetFormat format) {
    u32 format_flags = u32(format);
    if (format == xenos::ColorRenderTargetFormat::k_16_16_16_16 ||
        format == xenos::ColorRenderTargetFormat::k_16_16_16_16_FLOAT ||
        format == xenos::ColorRenderTargetFormat::k_32_32_FLOAT) {
      format_flags |= kPSIColorFormatFlag64bpp;
    }
    if (format == xenos::ColorRenderTargetFormat::k_8_8_8_8 ||
        format == xenos::ColorRenderTargetFormat::k_8_8_8_8_GAMMA ||
        format == xenos::ColorRenderTargetFormat::k_2_10_10_10 ||
        format == xenos::ColorRenderTargetFormat::k_16_16 ||
        format == xenos::ColorRenderTargetFormat::k_16_16_16_16 ||
        format == xenos::ColorRenderTargetFormat::k_2_10_10_10_AS_10_10_10_10) {
      format_flags |= kPSIColorFormatFlagFixedPointColor | kPSIColorFormatFlagFixedPointAlpha;
    } else if (format == xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT ||
               format == xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT_AS_16_16_16_16) {
      format_flags |= kPSIColorFormatFlagFixedPointAlpha;
    }
    return format_flags;
  }

  static void GetPSIColorClampsAndKeepMasks(xenos::ColorRenderTargetFormat format, u32 write_mask,
                                            float& clamp_rgb_low, float& clamp_alpha_low,
                                            float& clamp_rgb_high, float& clamp_alpha_high,
                                            u32& keep_mask_low, u32& keep_mask_high);
  // Whether an aliased color write touches enabled depth or stencil bits.
  static bool ColorOverlapsDepthStencil(xenos::ColorRenderTargetFormat color_format,
                                        u32 color_keep_mask_low, u32 color_keep_mask_high,
                                        xenos::reg::RB_DEPTHCONTROL normalized_depth_control);

  virtual ~RenderTargetCache();

  virtual Path GetPath() const = 0;

  // Resolution scaling on the EDRAM side is performed by multiplying the EDRAM
  // tile size by the resolution scale.
  // Note: Only integer scaling factors are provided because fractional ones,
  // even with 0.5 granularity, cause significant issues in addition to the ones
  // already present with integer scaling. 1.5 (from 1280x720 to 1920x1080) may
  // be useful, but it would cause pixel coverage issues with odd dimensions of
  // screen-space geometry, most importantly 1x1 that is often the final step in
  // reduction algorithms such as average luminance computation in HDR. A
  // single-pixel quad, either 0...1 without half-pixel offset or 0.5...1.5 with
  // it (covers only the first pixel according the top-left rule), with 1.5x
  // resolution scaling, would become 0...1.5 (only the first pixel covered) or
  // 0.75...2.25 (only the second). The workaround used in Xenia for 2x and 3x
  // resolution scaling for filling the gap caused by the half-pixel offset
  // becoming whole-pixel - stretching the second column / row of pixels into
  // the first - will not work in this case, as for one-pixel primitives without
  // half-pixel offset (covering only the first pixel, but not the second, with
  // 1.5x), it will actually cause the pixel to be erased with 1.5x scaling. As
  // within one pass there can be geometry both with and without the half-pixel
  // offset (not only depending on PA_SU_VTX_CNTL::PIX_CENTER, but also with the
  // half-pixel offset possibly reverted manually), the emulator can't decide
  // whether the stretching workaround actually needs to be used. So, with 1.5x,
  // depending on how the game draws its screen-space effects and on whether the
  // workaround is used, in some cases, nothing will just be drawn to the first
  // pixel, while in other cases, the effect will be drawn to it, but the
  // stretching workaround will replace it with the undefined value in the
  // second pixel. Also, with 1.5x, rounding of integer coordinates becomes
  // complicated, also in part due to the half-pixel offset. Odd texture sizes
  // would need to be rounded down, as according to the top-left rule, a 1.5x1.5
  // quad at the 0 or 0.75 origin (after the scaling) will cover only 1 pixel -
  // so, if the resulting texture was 2x2 rather than 1x1, undefined pixels
  // would participate in filtering. However, 1x1 scissor rounded to 1x1, with
  // the half-pixel offset of vertices, would cause the entire 0.75...2.25 quad
  // to be discarded.
  u32 GetDrawResolutionScaleX() const { return draw_resolution_scale_x_; }
  u32 GetDrawResolutionScaleY() const { return draw_resolution_scale_y_; }
  bool IsDrawResolutionScaled() const {
    return GetDrawResolutionScaleX() > 1 || GetDrawResolutionScaleY() > 1;
  }

  // Whether surfaces with this pitch render native per the scale threshold.
  // Compares the tile-aligned width, so it's a pure function of key fields.
  bool IsScaleNativeForPitch(u32 pitch_tiles_at_32bpp, xenos::MSAASamples msaa_samples) const;
  // Same for RB_SURFACE_INFO
  bool IsDrawScaleNative() const;
  // Scale of the current draw, the global scale or 1x1 under the threshold.
  // Everything per-draw must use these so a draw never mixes scales.
  // Quietly assuming the global scale all but promises a bunch of mixed-
  // space artifacts (trust me).
  u32 GetDrawScaleX() const { return IsDrawScaleNative() ? 1 : GetDrawResolutionScaleX(); }
  u32 GetDrawScaleY() const { return IsDrawScaleNative() ? 1 : GetDrawResolutionScaleY(); }

  // Virtual (both the common code and the implementation may do something
  // here), don't call from destructors (does work not needed for shutdown
  // also).
  virtual void ClearCache();

  virtual void BeginFrame();
  // Call once per frame. Render targets used in the last few frames aren't
  // reused.
  void AdvanceRenderTargetUseFrame() { ++render_target_use_frame_; }

  // Keeps each tile on one window offset path. If a draw has to leave its
  // offset in the viewport, later draws with the same offset, surface pitch,
  // and MSAA do the same until a frame passes without one. This keeps a tiled
  // depth prepass, and the passes using it, on the same transform instead of
  // moving the tile between host render targets.
  i32 GetWindowOffsetTiles(const xenos::RegisterFile& regs,
                           xenos::reg::RB_DEPTHCONTROL normalized_depth_control,
                           u32 normalized_color_mask, u64 frame);

  virtual bool Update(bool is_rasterization_done,
                      xenos::reg::RB_DEPTHCONTROL normalized_depth_control,
                      u32 normalized_color_mask, const Shader& vertex_shader,
                      i32 window_offset_tiles);

  // Returns bits where 0 is whether a depth render target is currently bound on
  // the host and 1... are whether the same applies to color render targets, and
  // formats (resource formats, but if needed, with gamma taken into account) of
  // each.
  u32 GetLastUpdateBoundRenderTargets(u32* depth_and_color_formats_out = nullptr) const;

  // Why a draw has to wait for its real pipeline rather than use an async
  // stand-in (a placeholder, or skipping the draw), or nullptr if a stand-in is
  // fine. A stand-in only suits a pass redrawn every frame. The draw waits for
  // a new vertex shader drawing to a render target not drawn recently (maybe a
  // one-off render to a texture), a small render target (generated data) or
  // pixel shader memexport, whose output isn't redone. A new vertex shader with
  // memexport waits too, as its output may be written only once. Nothing uses a
  // stand-in while the storage warm-up runs or for shaders in
  // async_shader_inline_hashes. Call once per draw, after Update.
  const char* GetPipelineStandInWaitReason(u64 frame, Shader& vertex_shader,
                                           const Shader* pixel_shader, bool vertex_memexport_used,
                                           bool pixel_memexport_used, bool storage_warm_up_running);
  std::string GetLastUpdateDrawTargetName() const;

  // Writes the trace EDRAM readback to a raw file.
  /**
   * Records the readback of the EDRAM, after writing host render targets back to it, for
   * WriteEdramSnapshotToFile to read once the submission completes.
   *
   * @return Whether there is a snapshot to read, false while the resolution is scaled.
   */
  bool SubmitEdramSnapshotReadback();
  bool WriteEdramSnapshotToFile(const std::filesystem::path& path);

 protected:
  RenderTargetCache(const xenos::RegisterFile& register_file, const XenosSettings& settings,
                    IPhysicalMemory& memory, u32 draw_resolution_scale_x,
                    u32 draw_resolution_scale_y)
      : register_file_(register_file),
        settings_(settings),
        draw_resolution_scale_x_(draw_resolution_scale_x),
        draw_resolution_scale_y_(draw_resolution_scale_y),
        draw_extent_estimator_(register_file, settings, memory) {
    REX_ASSERT(draw_resolution_scale_x);
    REX_ASSERT(draw_resolution_scale_y);
  }

  const xenos::RegisterFile& GetRegisterFile() const { return register_file_; }
  const XenosSettings& GetXenosSettings() const { return settings_; }

  virtual bool IsGammaFormatHostStorageSeparate() const = 0;

  // Call last in implementation-specific initialization (when things like path
  // are initialized by the implementation).
  void InitializeCommon();
  // May be called from the destructor, or from the implementation shutdown to
  // destroy all render targets before destroying what they depend on in the
  // implementation.
  void DestroyAllRenderTargets(bool shutting_down);
  // Call last in implementation-specific shutdown, also callable from the
  // destructor.
  void ShutdownCommon();

  // For host render targets, implemented via transfer of ownership of EDRAM
  // 80x16-sample tiles between host render targets. When a range is
  // transferred, its data is copied, bit-exactly from the guest's perspective
  // (when dangerous, such as because of non-propagated NaN, primarily in the
  // float16 case, by drawing to an integer view of the render target texture),
  // from the previous host render target to the new one, by drawing rectangles
  // with a pixel shader converting the previous host render target to a guest
  // bit pattern, reinterpreting it in the new format. If depth is emulated with
  // float32, this may lead to loss of data - specifically for depth, both guest
  // format ownership and float32 ownership are tracked, and to let color data
  // overwrite depth data, loading during ownership transfer is done from
  // intersections of the current guest ownership ranges and float32 ownership
  // ranges. Ownership transfer happens when a render target is needed - based
  // on the current viewport; or, if no viewport is available, ownership of the
  // rest of the EDRAM is transferred.

  union RenderTargetKey {
    u32 key;
    struct {
      u32 base_tiles : xenos::kEDRAMBaseTilesBits;  // 11
      // At 4x MSAA (2 horizontal samples), max. align(8192 * 2, 80) / 80 = 205.
      // For pitch at 64bpp, multiply by 2 (or use GetPitchTiles).
      u32 pitch_tiles_at_32bpp : 8;                               // 19
      xenos::MSAASamples msaa_samples : xenos::kMSAASamplesBits;  // 21
      u32 is_depth : 1;                                           // 22
      // Ignoring the blending precision.
      u32 resource_format : xenos::kRenderTargetFormatBits;  // 26
      // 1 if this render target is kept at native guest resolution because of
      // draw_resolution_scale_threshold. Native and scaled targets at the same
      // base are distinct objects and ownership can be transferred. One bit is
      // enough. The only classes are the global scale and 1x1. Keys never
      // carry arbitrary scales.
      u32 scale_native : 1;  // 27
      // The render target's rows are in the next EDRAM addressing period past
      // its base, 64bpp color rows span two. The rows in the first period at
      // the same base are another render target.
      u32 next_period : 1;  // 28
    };

    RenderTargetKey() : key(0) { REX_STATIC_ASSERT_SIZE(*this, sizeof(key)); }

    struct Hasher {
      size_t operator()(const RenderTargetKey& render_target_key) const {
        return std::hash<u32>{}(render_target_key.key);
      }
    };
    bool operator==(const RenderTargetKey& other_key) const { return key == other_key.key; }
    bool operator!=(const RenderTargetKey& other_key) const { return !(*this == other_key); }

    bool IsEmpty() const {
      // Meaningless when pitch_tiles_at_32bpp == 0, but for comparison
      // purposes, only treat everything being 0 as a special case.
      return key == 0;
    }

    xenos::ColorRenderTargetFormat GetColorFormat() const {
      REX_ASSERT(!is_depth);
      return xenos::ColorRenderTargetFormat(resource_format);
    }
    xenos::DepthRenderTargetFormat GetDepthFormat() const {
      REX_ASSERT(is_depth);
      return xenos::DepthRenderTargetFormat(resource_format);
    }
    bool Is64bpp() const {
      if (is_depth) {
        return false;
      }
      return xenos::IsColorRenderTargetFormat64bpp(GetColorFormat());
    }
    const char* GetFormatName() const {
      return is_depth ? xenos::GetDepthRenderTargetFormatName(GetDepthFormat())
                      : xenos::GetColorRenderTargetFormatName(GetColorFormat());
    }

    u32 GetPitchTiles() const { return pitch_tiles_at_32bpp << u32(Is64bpp()); }
    // The tile index, past the tile count for the tail wrapped around the end
    // of EDRAM and again for the next period, minus the base it's the offset
    // into the render target's rows.
    u32 GetNonWrappedTileIndex(u32 tile_index) const {
      return tile_index + (tile_index < base_tiles ? xenos::kEDRAMTileCount : 0) +
             (u32(next_period) << xenos::kEDRAMBaseTilesBits);
    }
    static constexpr u32 GetWidth(u32 pitch_tiles_at_32bpp, xenos::MSAASamples msaa_samples) {
      return pitch_tiles_at_32bpp *
             (xenos::kEDRAMTileWidthSamples >> u32(msaa_samples >= xenos::MSAASamples::k4X));
    }
    u32 GetWidth() const { return GetWidth(pitch_tiles_at_32bpp, msaa_samples); }

    std::string GetDebugName() const {
      return std::format("RT @ {}t, <{}t>, {}xMSAA, {}{}{}", base_tiles, GetPitchTiles(),
                         u32(1) << u32(msaa_samples), GetFormatName(),
                         scale_native ? ", native" : "", next_period ? ", next period" : "");
    }
  };

  // The scale this render target is actually created and drawn at.
  u32 GetKeyScaleX(RenderTargetKey key) const {
    return key.scale_native ? 1 : GetDrawResolutionScaleX();
  }
  u32 GetKeyScaleY(RenderTargetKey key) const {
    return key.scale_native ? 1 : GetDrawResolutionScaleY();
  }

  class RenderTarget {
   public:
    virtual ~RenderTarget() = default;
    // Exclusive ownership, plus no point in moving (only allocated via new).
    RenderTarget(const RenderTarget& render_target) = delete;
    RenderTarget& operator=(const RenderTarget& render_target) = delete;
    RenderTarget(RenderTarget&& render_target) = delete;
    RenderTarget& operator=(RenderTarget&& render_target) = delete;
    RenderTargetKey GetKey() const { return key_; }
    // For the cache reusing it at another key of the same shape.
    void SetKey(RenderTargetKey key) { key_ = key; }
    // render_target_use_frame_ of the last update or resolve that got it.
    u64 last_use_frame() const { return last_use_frame_; }
    void SetLastUseFrame(u64 frame) { last_use_frame_ = frame; }

   protected:
    RenderTarget(RenderTargetKey key) : key_(key) {}

   private:
    RenderTargetKey key_;
    u64 last_use_frame_ = 0;
  };

  struct Transfer {
    u32 start_tiles;
    u32 end_tiles;
    RenderTarget* source;
    RenderTarget* host_depth_source;
    Transfer(u32 start_tiles, u32 end_tiles, RenderTarget* source, RenderTarget* host_depth_source)
        : start_tiles(start_tiles),
          end_tiles(end_tiles),
          source(source),
          host_depth_source(host_depth_source) {
      REX_ASSERT(start_tiles < end_tiles);
    }
    struct Rectangle {
      u32 x_pixels;
      u32 y_pixels;
      u32 width_pixels;
      u32 height_pixels;
    };
    static constexpr u32 kMaxRectanglesWithoutCutout = 3;
    static constexpr u32 kMaxCutoutBorderRectangles = 4;
    static constexpr u32 kMaxRectanglesWithCutout =
        kMaxRectanglesWithoutCutout * kMaxCutoutBorderRectangles;
    // Cutout can be specified for resolve clears - not to transfer areas that
    // will be cleared to a single value anyway.
    static u32 GetRangeRectangles(u32 start_tiles, u32 end_tiles, RenderTargetKey key,
                                  Rectangle* rectangles_out, const Rectangle* cutout = nullptr) {
      return GetRangeRectangles(start_tiles, end_tiles, key, key.Is64bpp(), rectangles_out, cutout);
    }
    // is_64bpp is the host layout, which Metal widens for k_8_8_8_8_GAMMA.
    static u32 GetRangeRectangles(u32 start_tiles, u32 end_tiles, RenderTargetKey key,
                                  bool is_64bpp, Rectangle* rectangles_out,
                                  const Rectangle* cutout = nullptr);
    u32 GetRectangles(RenderTargetKey key, Rectangle* rectangles_out,
                      const Rectangle* cutout = nullptr) const {
      return GetRangeRectangles(start_tiles, end_tiles, key, rectangles_out, cutout);
    }
    u32 GetRectangles(RenderTargetKey key, bool is_64bpp, Rectangle* rectangles_out,
                      const Rectangle* cutout = nullptr) const {
      return GetRangeRectangles(start_tiles, end_tiles, key, is_64bpp, rectangles_out, cutout);
    }
    bool AreSourcesSame(const Transfer& other_transfer) const {
      return source == other_transfer.source &&
             host_depth_source == other_transfer.host_depth_source;
    }

   private:
    static u32 AddRectangle(const Rectangle& rectangle, Rectangle* rectangles_out,
                            const Rectangle* cutout = nullptr);
  };

  union HostDepthStoreRectangleConstant {
    u32 constant;
    struct {
      // - 1 because the maximum is 0x1FFF / 8, not 0x2000 / 8.
      u32 x_pixels_div_8 : xenos::kResolveSizeBits - 1 - xenos::kResolveAlignmentPixelsLog2;
      u32 y_pixels_div_8 : xenos::kResolveSizeBits - 1 - xenos::kResolveAlignmentPixelsLog2;
      u32 width_pixels_div_8_minus_1 : xenos::kResolveSizeBits - 1 -
                                       xenos::kResolveAlignmentPixelsLog2;
    };
    HostDepthStoreRectangleConstant() : constant(0) {
      REX_STATIC_ASSERT_SIZE(*this, sizeof(constant));
    }
  };

  union HostDepthStoreRenderTargetConstant {
    u32 constant;
    struct {
      u32 pitch_tiles : xenos::kEDRAMPitchTilesBits;
      u32 resolution_scale_x : 3;
      u32 resolution_scale_y : 3;
      // Whether 2x MSAA is supported natively rather than through 4x.
      u32 msaa_2x_supported : 1;
    };
    HostDepthStoreRenderTargetConstant() : constant(0) {
      REX_STATIC_ASSERT_SIZE(*this, sizeof(constant));
    }
  };

  struct HostDepthStoreConstants {
    HostDepthStoreRectangleConstant rectangle;
    HostDepthStoreRenderTargetConstant render_target;
  };

  struct ResolveCopyDumpRectangle {
    RenderTarget* render_target;
    // If rows == 1:
    //   Row row_first span:
    //     [row_first_start, row_last_end)
    // If rows > 1:
    //   Row row_first + row span:
    //     [row_first_start, row_length_used)
    //   Rows [row_first + 1, row_first + rows - 1) span:
    //     [row * pitch, row * pitch + row_length_used)
    //   Row row_first + rows - 1 span:
    //     [row * pitch, row * pitch + row_last_end)
    u32 row_first;
    u32 rows;
    u32 row_first_start;
    u32 row_last_end;
    ResolveCopyDumpRectangle(RenderTarget* render_target, u32 row_first, u32 rows,
                             u32 row_first_start, u32 row_last_end)
        : render_target(render_target),
          row_first(row_first),
          rows(rows),
          row_first_start(row_first_start),
          row_last_end(row_last_end) {}
    struct Dispatch {
      // Base plus offset may exceed the EDRAM tile count in case of EDRAM
      // addressing wrapping.
      u32 offset;
      u32 width_tiles;
      u32 height_tiles;
    };
    static constexpr u32 kMaxDispatches = 3;
    u32 GetDispatches(u32 pitch_tiles, u32 row_length_used, Dispatch* dispatches_out) const {
      if (!rows) {
        return 0;
      }
      // If the first and / or the last rows have the same X spans as the middle
      // part, merge them with it.
      u32 dispatch_count = 0;
      if (rows == 1 || row_first_start) {
        Dispatch& dispatch_first = dispatches_out[dispatch_count++];
        dispatch_first.offset = row_first * pitch_tiles + row_first_start;
        dispatch_first.width_tiles = (rows == 1 ? row_last_end : row_length_used) - row_first_start;
        dispatch_first.height_tiles = 1;
        if (rows == 1) {
          return dispatch_count;
        }
      }
      u32 mid_row_first = row_first + 1;
      u32 mid_rows = rows - 2;
      if (!row_first_start) {
        --mid_row_first;
        ++mid_rows;
      }
      if (row_last_end == row_length_used) {
        ++mid_rows;
      }
      if (mid_rows) {
        Dispatch& dispatch_mid = dispatches_out[dispatch_count++];
        dispatch_mid.offset = mid_row_first * pitch_tiles;
        dispatch_mid.width_tiles = row_length_used;
        dispatch_mid.height_tiles = mid_rows;
      }
      if (row_last_end != row_length_used) {
        Dispatch& dispatch_last = dispatches_out[dispatch_count++];
        dispatch_last.offset = (row_first + rows - 1) * pitch_tiles;
        dispatch_last.width_tiles = row_last_end;
        dispatch_last.height_tiles = 1;
      }
      return dispatch_count;
    }
    u32 GetTileCount(u32 row_length_used) const {
      if (!rows) {
        return 0;
      }
      if (rows == 1) {
        return row_last_end - row_first_start;
      }
      return (row_length_used - row_first_start) + (rows - 2) * row_length_used + row_last_end;
    }
  };

  // Whether a resolve could read the host render targets straight into shared
  // memory, skipping the dump to the EDRAM buffer and the copy back out of it,
  // and if not, what stands in the way.
  enum class DirectResolveEligibility : u32 {
    kEligible,
    // The EDRAM buffer holds the real data rather than being resolve scratch.
    kNotHostRenderTargets,
    // The copy converts formats, which the direct shaders don't reproduce.
    kConvertingCopyShader,
    // No render target owns any of the source tiles.
    kNoOwnership,
    // A source render target's tile layout differs from the one the resolve
    // reads EDRAM with, so its bits only line up after the round trip.
    kSourceLayoutMismatch,
    // Part of the source span is owned by no render target - the round trip
    // copies whatever EDRAM already holds there.
    kPartialOwnership,
  };

  virtual u32 GetMaxRenderTargetWidth() const = 0;
  virtual u32 GetMaxRenderTargetHeight() const = 0;

  // Returns the height of a render target that's needed and can be created,
  // taking guest and host limits into account. EDRAM base and 32bpp/64bpp are
  // not taken into account, the same height is used for all render targets even
  // if the implementation supports mixed-size render targets, so the
  // implementation can freely disable individual render targets and let the
  // other ones use the newly available space without restarting the whole
  // render pass (on Vulkan, the actually used height is specified in
  // VkFramebuffer).
  u32 GetRenderTargetHeight(u32 pitch_tiles_at_32bpp, xenos::MSAASamples msaa_samples) const;

  virtual RenderTarget* CreateRenderTarget(RenderTargetKey key) = 0;
  // Whether the implementation still references the render target outside of
  // the common code.
  virtual bool CanReuseRenderTarget([[maybe_unused]] const RenderTarget& render_target) const {
    return true;
  }
  // For the implementation to update what depends on the key of a render
  // target given a new one by ReuseRenderTarget.
  virtual void RenderTargetReused([[maybe_unused]] RenderTarget& render_target,
                                  [[maybe_unused]] RenderTargetKey old_key) {}

  // Whether depth buffer is encoded differently on the host, thus after
  // aliasing naively, precision may be lost - host depth must only be
  // overwritten if the new guest value is different than the current host depth
  // when converted to the guest format (this catches the usual case of
  // overwriting the depth buffer for clearing it mostly). 534507D6 intro
  // cutscene, for example, has a good example of corruption that happens if
  // this is not handled - the upper 1280x384 pixels are rendered in a very
  // "striped" way if the depth precision is lost (if this is made always return
  // false).
  virtual bool IsHostDepthEncodingDifferent(xenos::DepthRenderTargetFormat format) const = 0;

  void ResetAccumulatedRenderTargets() { are_accumulated_render_targets_valid_ = false; }
  RenderTarget* const* GetLastUpdateAccumulatedRenderTargets() const {
    REX_ASSERT(GetPath() == Path::kHostRenderTargets);
    return last_update_accumulated_render_targets_;
  }

  const std::vector<Transfer>* GetLastUpdateTransfers() const {
    REX_ASSERT(GetPath() == Path::kHostRenderTargets);
    return last_update_transfers_;
  }

  HostDepthStoreRenderTargetConstant GetHostDepthStoreRenderTargetConstant(
      u32 pitch_tiles, bool msaa_2x_supported) const {
    HostDepthStoreRenderTargetConstant constant;
    constant.pitch_tiles = pitch_tiles;
    // 3 bits for each.
    REX_ASSERT(GetDrawResolutionScaleX() <= 7);
    REX_ASSERT(GetDrawResolutionScaleY() <= 7);
    constant.resolution_scale_x = GetDrawResolutionScaleX();
    constant.resolution_scale_y = GetDrawResolutionScaleY();
    constant.msaa_2x_supported = u32(msaa_2x_supported);
    return constant;
  }
  void GetHostDepthStoreRectangleDispatch(const Transfer::Rectangle& transfer_rectangle,
                                          xenos::MSAASamples msaa_samples,
                                          HostDepthStoreRectangleConstant& rectangle_constant_out,
                                          u32& group_count_x_out, u32& group_count_y_out) const;

  // Returns mappings between ranges within the specified tile rectangle (not
  // render target texture rectangle - textures may have any pitch they need)
  // from ResolveInfo::GetCopyEdramTileSpan and render targets owning them to
  // rectangles_out.
  void GetResolveCopyRectanglesToDump(u32 base, u32 row_length, u32 rows, u32 pitch,
                                      std::vector<ResolveCopyDumpRectangle>& rectangles_out) const;

  // True if everything owning the resolve source region is native scale, in
  // which case the resolve can be done at 1x1 into shared memory instead of
  // duplicating pixels into the scaled layout (which ruins linear filtering).
  // Decided from actual ownership rather than resolve dimensions since one
  // range can span both classes.
  bool IsResolveSourceNativeOnly(u32 base, u32 row_length, u32 rows, u32 pitch) const;

  // copy_shader is the one ResolveInfo::GetCopyShader picked for this resolve.
  // Both destination layouts are covered - the caller decides which by what it
  // binds and by EdramDumpShaderKey::native_layout.
  DirectResolveEligibility GetDirectResolveEligibility(
      const draw_state::ResolveRequest& resolve_info,
      draw_state::ResolveCopyShaderIndex copy_shader) const;

  // Sets up the needed render targets and transfers to perform a clear in a
  // resolve operation via a host render target clear. resolve_info is expected
  // to be obtained via draw_state::GetResolveInfo. Returns whether any clears
  // need to be done (false in both empty and error cases).
  // TODO(Triang3l): Try to defer clears until the first draw in the next pass
  // (if it uses one or both render targets being cleared) for tile-based GPUs.
  bool PrepareHostRenderTargetsResolveClear(const draw_state::ResolveRequest& resolve_info,
                                            Transfer::Rectangle& clear_rectangle_out,
                                            RenderTarget*& depth_render_target_out,
                                            std::vector<Transfer>& depth_transfers_out,
                                            RenderTarget*& color_render_target_out,
                                            std::vector<Transfer>& color_transfers_out);

  // For restoring EDRAM contents from frame traces, obtains or creates a render
  // target at base 0 with of 1280 (only 1 sample and color because copying
  // between MSAA render targets and buffers is not possible in Direct3D 12, and
  // depth may require additional format conversions, not needed really) and
  // transfers ownership of the entire EDRAM to that render target. If a
  // full-EDRAM render target can't be created (for instance, due to size
  // limitations on the host), nullptr is returned.
  RenderTarget* PrepareFullEdram1280xRenderTargetForSnapshotRestoration(
      xenos::ColorRenderTargetFormat color_format);

  // EDRAM snapshot readback, backing InitializeTrace*Downloads. The defaults
  // leave a backend without snapshot support.

  // Transfers every host render target into the implementation's EDRAM buffer,
  // only called on the host render target path.
  virtual void DumpAllRenderTargetsToEdram() {}
  // Allocates the host-visible destination if needed and records a copy of the
  // whole EDRAM buffer into it. Returns whether the copy was recorded.
  virtual bool BeginEdramSnapshotReadback() { return false; }
  // kEDRAMSizeBytes of readback data, or nullptr if it can't be mapped. Only
  // valid once the submission holding the copy has completed.
  virtual const void* MapEdramSnapshotReadback() { return nullptr; }
  // Unmaps and releases what BeginEdramSnapshotReadback allocated.
  virtual void EndEdramSnapshotReadback() {}

  // For pixel shader interlock.

  virtual void RequestPixelShaderInterlockBarrier() {}

  // To be called by the implementation when interlocked writes to all of the
  // EDRAM memory are committed with a memory barrier.
  void PixelShaderInterlockFullEDRAMBarrierPlaced();

  // Whether a 7e3 to 8_8_8_8 in-place reuse should decode (HDR float to LDR
  // unorm) rather than bit-reinterpret. Reinterpreting is hardware-accurate, so
  // decoding applies only where those bytes are actually seen, a matched
  // same-base/pitch/MSAA reuse into a render target of the last update whose
  // blending reads the destination. Everything else stays bit-exact.
  bool IsTransferValueConverted7e3And8888(RenderTargetKey source, RenderTargetKey dest) const;

  // Logs one round of EDRAM ownership transfers.
  void LogTransfers(u32 render_target_count, RenderTarget* const* render_targets,
                    const std::vector<Transfer>* render_target_transfers,
                    const Transfer::Rectangle* resolve_clear_rectangle) const;

 private:
  const xenos::RegisterFile& register_file_;
  const XenosSettings& settings_;
  u32 draw_resolution_scale_x_;
  u32 draw_resolution_scale_y_;

  DrawExtentEstimator draw_extent_estimator_;

  // For host render targets.

  struct OwnershipRange {
    u32 end_tiles;
    // Need to store keys, not pointers to render targets themselves, because
    // ownership transfer is also what's used to determine when to place
    // barriers with pixel shader interlock, and in this case there are no host
    // render targets.
    // Render target this range is last used by.
    RenderTargetKey render_target;
    // Host target containing the current depth bits (8:31).
    // Stencil-only color writes leave it current.
    RenderTargetKey depth_bits_target;
    // Last host-side depth render targets that used this range even if it has
    // been used by a different render target since then, only used if the
    // respective format has a different encoding on the host. They are tracked
    // separately, overwritten if the host value converted to the guest format
    // becomes out of sync with the guest value. Even if the host uses float32
    // to emulate both unorm24 and float24 (Vulkan on AMD), the unorm24 and
    // float24 render targets are tracked separately from each other, so
    // switching between unorm24 and float24 for the same depth data (clearing
    // of most render targets is done through unorm24 without a viewport - very
    // common) is not destructive as well (f32tof24(host_f32) == guest_f24 does
    // not imply f32tou24(host_f32) == guest_u24, thus aliasing float24 with
    // unorm24 through the same float32 buffer will drop the precision of the
    // float32 value to that of an unorm24 with a totally wrong value). If the
    // range hasn't been used yet (render_target.IsEmpty() == true), these are
    // empty too.
    RenderTargetKey host_depth_render_target_unorm24;
    RenderTargetKey host_depth_render_target_float24;
    OwnershipRange(u32 end_tiles, RenderTargetKey render_target,
                   RenderTargetKey host_depth_render_target_unorm24,
                   RenderTargetKey host_depth_render_target_float24)
        : end_tiles(end_tiles),
          render_target(render_target),
          depth_bits_target(render_target),
          host_depth_render_target_unorm24(host_depth_render_target_unorm24),
          host_depth_render_target_float24(host_depth_render_target_float24) {}
    const RenderTargetKey& GetHostDepthRenderTarget(
        xenos::DepthRenderTargetFormat resource_format) const {
      REX_ASSERT(resource_format == xenos::DepthRenderTargetFormat::kD24S8 ||
                     resource_format == xenos::DepthRenderTargetFormat::kD24FS8,
                 "Illegal resource format");
      return resource_format == xenos::DepthRenderTargetFormat::kD24S8
                 ? host_depth_render_target_unorm24
                 : host_depth_render_target_float24;
    }
    RenderTargetKey& GetHostDepthRenderTarget(xenos::DepthRenderTargetFormat resource_format) {
      return const_cast<RenderTargetKey&>(
          const_cast<const OwnershipRange*>(this)->GetHostDepthRenderTarget(resource_format));
    }
    bool IsOwnedBy(RenderTargetKey key, bool host_depth_encoding_different) const {
      if (render_target != key) {
        // Last time used for something else. If it's a depth render target with
        // different host depth encoding, might have been overwritten by color,
        // or by a depth render target of a different format.
        return false;
      }
      if (host_depth_encoding_different && !key.is_depth &&
          GetHostDepthRenderTarget(key.GetDepthFormat()) != key) {
        // Depth encoding is the same, but different addressing is needed.
        return false;
      }
      return true;
    }
    bool AreOwnersSame(const OwnershipRange& other_range) const {
      return render_target == other_range.render_target &&
             depth_bits_target == other_range.depth_bits_target &&
             host_depth_render_target_unorm24 == other_range.host_depth_render_target_unorm24 &&
             host_depth_render_target_float24 == other_range.host_depth_render_target_float24;
    }
  };

  xenos::ColorRenderTargetFormat GetColorResourceFormat(
      xenos::ColorRenderTargetFormat format) const {
    if (format == xenos::ColorRenderTargetFormat::k_8_8_8_8_GAMMA &&
        !IsGammaFormatHostStorageSeparate()) {
      return xenos::ColorRenderTargetFormat::k_8_8_8_8;
    }
    return xenos::GetStorageColorFormat(format);
  }

  RenderTarget* GetOrCreateRenderTarget(RenderTargetKey key);
  // Every key gets a render target as tall as the EDRAM, and some titles place
  // the same surfaces at changing EDRAM bases, so rather than creating one per
  // base, gives the key to the least recently used render target of the same
  // host size and format that holds no EDRAM data and hasn't been used in the
  // last few frames. Returns nullptr if there's none.
  RenderTarget* ReuseRenderTarget(RenderTargetKey key);

  // Checks if changing ownership of the range to the specified render target
  // would require transferring data - primarily for barrier placement on the
  // pixel shader interlock path (where transfers do not involve copying, but
  // barriers are still needed before accessing ranges written before the
  // barrier and addressed by different target-independent rasterization pixel
  // positions.
  bool WouldOwnershipChangeRequireTransfers(RenderTargetKey dest, u32 start_tiles_base_relative,
                                            u32 length_tiles) const;
  bool IsHostDepthCurrent(RenderTargetKey depth_target, u32 start_tiles_base_relative,
                          u32 length_tiles) const;
  // Updates ownership_ranges_, adds the transfers needed for the ownership
  // change to transfers_append_out if it's not null. If keep_depth_bits is true
  // the existing depth bits target is preserved.
  void ChangeOwnership(RenderTargetKey dest, u32 start_tiles_base_relative, u32 length_tiles,
                       std::vector<Transfer>* transfers_append_out,
                       const Transfer::Rectangle* resolve_clear_cutout = nullptr,
                       bool keep_depth_bits = false);
  // Calls the function with the key of every render target owning an EDRAM
  // range, holding the only copy of its tiles, possibly repeatedly for one.
  template <typename Function>
  void ForEachEdramOwner(Function function) const {
    for (const auto& ownership_range_pair : ownership_ranges_) {
      const OwnershipRange& range = ownership_range_pair.second;
      for (RenderTargetKey owner :
           {range.render_target, range.depth_bits_target, range.host_depth_render_target_unorm24,
            range.host_depth_render_target_float24}) {
        if (!owner.IsEmpty()) {
          function(owner);
        }
      }
    }
  }

  // If failed to create, may contain nullptr to prevent attempting to create a
  // render target twice.
  std::unordered_map<RenderTargetKey, RenderTarget*, RenderTargetKey::Hasher> render_targets_;

  // Render targets used fewer frames ago aren't reused, so surfaces alternating
  // between EDRAM bases every frame keep a render target for each, and one
  // update or resolve clear doesn't reuse a render target it has already got.
  static constexpr u64 kRenderTargetReuseUnusedFrames = 4;
  u64 render_target_use_frame_ = 0;
  // Keys of the render targets owning EDRAM ranges, gathered for reuse.
  std::vector<RenderTargetKey> reuse_owners_;

  // Map of host render targets currently containing the most up-to-date version
  // of the tile. Has no gaps, unused parts are represented by empty render
  // target keys.
  // TODO(Triang3l): Pool allocator (or a custom red-black tree with one even),
  // since standard containers use dynamic allocation for elements, though
  // changes to this throughout a frame are pretty rare.
  std::map<u32, OwnershipRange> ownership_ranges_;
  // PA_SC_WINDOW_OFFSET of the last interlock draw with the offset in the
  // EDRAM bases, 0 for one with it in the viewport, UINT32_MAX after a full
  // barrier. Bits 15 and 31 aren't used.
  u32 interlock_last_window_offset_ = UINT32_MAX;
  // Tiles with the window offset kept in the viewport, the offset with the
  // surface pitch and MSAA, with the last frame a draw was at them.
  struct WindowOffsetKeptInViewport {
    u32 window_offset;
    u32 surface_pitch;
    xenos::MSAASamples msaa_samples;
    u64 frame;
  };
  std::vector<WindowOffsetKeptInViewport> window_offsets_kept_in_viewport_;

  // Render targets actually used by the draw call with the last successful
  // update. 0 is depth, color starting from 1, nullptr if not bound.
  // Only valid for non-pixel-shader-interlock paths.
  RenderTarget* last_update_used_render_targets_[1 + xenos::kMaxColorRenderTargets] = {};
  // Keys of the color render targets of the last successful update whose
  // blending reads the destination, empty for the other slots. Cleared for
  // transfers gathered outside a draw, like before a resolve clear.
  RenderTargetKey last_update_blend_reading_color_rts_[xenos::kMaxColorRenderTargets];
  // Records the render target the last update draws into (the first bound
  // color one, else depth) as drawn in `frame` and returns whether it was also
  // drawn in one of the kDrawTargetRecurringFrames frames before. That tells a
  // pass redrawn every frame from a one-off render to a texture. True with no
  // render target, as nothing is kept then.
  static constexpr u64 kDrawTargetRecurringFrames = 4;
  bool TrackLastUpdateDrawTarget(u64 frame);
  // Whether the last update's render target is at most
  // kDrawTargetSmallPitchTiles wide (160 pixels without MSAA). That's generated
  // data like impostors or lookup tables, often kept past the frame even when
  // redrawn every frame (4541094A's tree impostors).
  static constexpr u32 kDrawTargetSmallPitchTiles = 2;
  bool IsLastUpdateDrawTargetSmall() const {
    return !last_update_draw_target_.IsEmpty() &&
           last_update_draw_target_.pitch_tiles_at_32bpp <= kDrawTargetSmallPitchTiles;
  }
  // See TrackLastUpdateDrawTarget.
  RenderTargetKey last_update_draw_target_;
  // The latest frame each render target was drawn in, and the one before it,
  // 0 for never.
  std::unordered_map<RenderTargetKey, std::pair<u64, u64>, RenderTargetKey::Hasher>
      draw_target_last_frames_;
  // Render targets used by the draw call with the last successful update or
  // previous updates, unless a different or a totally new one was bound (or
  // surface info was changed), to avoid unneeded render target switching (which
  // is especially undesirable on tile-based GPUs) in the implementation if
  // simply disabling depth / stencil test or color writes and then re-enabling
  // (58410954 does this often with color). Must also be used to determine
  // whether it's safe to enable depth / stencil or writing to a specific color
  // render target in the pipeline for this draw call.
  // Only valid for non-pixel-shader-interlock paths.
  RenderTarget* last_update_accumulated_render_targets_[1 + xenos::kMaxColorRenderTargets] = {};
  // If false, the next update must copy last_update_used_render_targets_ to
  // last_update_accumulated_render_targets_ - it's not beneficial or even
  // incorrect to keep the previously bound render targets.
  bool are_accumulated_render_targets_valid_ = false;
  // After an update (for simplicity, even an unsuccessful update invalidates
  // this), contains needed ownership transfer sources for each of the current
  // render targets. They are reordered so for one source, all transfers are
  // consecutive in the array.
  std::vector<Transfer> last_update_transfers_[1 + xenos::kMaxColorRenderTargets];
};

}  // namespace rex::gpu
