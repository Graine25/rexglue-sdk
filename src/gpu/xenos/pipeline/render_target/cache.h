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
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include <format>

#include <rex/hash.h>
#include <rex/assert.h>
#include "xenos/shader/shader.h"
#include <rex/utility.h>
#include <rex/xenos/register.h>
#include "gpu/xenos/draw_state.h"
#include "gpu/xenos/draw_extent_estimator.h"
#include "gpu/xenos/pipeline/render_target/direct_resolve.h"
#include <rex/xenos/format.h>
#include <rex/xenos/state.h>
#include <rex/types.h>
#include "gpu/xenos/xenos_export.h"

namespace rex::gpu {

class SharedMemory;

class REX_GPU_XENOS_API RenderTargetCache : public rex::NonCopyable {
 public:
  enum class Path : u8 {
    kHostRenderTargets,
    kPixelShaderInterlock,
  };

  enum : u8 {
    kPSIColorFormatFlag64bppShift = xenos::kColorRenderTargetFormatBits,
    kPSIColorFormatFlagFixedPointColorShift,
    kPSIColorFormatFlagFixedPointAlphaShift,

    kPSIColorFormatFlag64bpp = static_cast<u32>(1) << kPSIColorFormatFlag64bppShift,
    kPSIColorFormatFlagFixedPointColor = static_cast<u32>(1)
                                         << kPSIColorFormatFlagFixedPointColorShift,
    kPSIColorFormatFlagFixedPointAlpha = static_cast<u32>(1)
                                         << kPSIColorFormatFlagFixedPointAlphaShift,
  };

  static constexpr u32 AddPSIColorFormatFlags(xenos::ColorRenderTargetFormat format) {
    u32 format_flags = static_cast<u32>(format);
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
                                            f32& clamp_rgb_low, f32& clamp_alpha_low,
                                            f32& clamp_rgb_high, f32& clamp_alpha_high,
                                            u32& keep_mask_low, u32& keep_mask_high);

  virtual ~RenderTargetCache();

  virtual Path GetPath() const = 0;

  u32 GetDrawResolutionScaleX() const { return draw_resolution_scale_x_; }
  u32 GetDrawResolutionScaleY() const { return draw_resolution_scale_y_; }
  bool IsDrawResolutionScaled() const {
    return GetDrawResolutionScaleX() > 1 || GetDrawResolutionScaleY() > 1;
  }

  virtual void ClearCache();

  virtual void BeginFrame();

  virtual bool Update(bool is_rasterization_done,
                      xenos::reg::RB_DEPTHCONTROL normalized_depth_control,
                      u32 normalized_color_mask, const Shader& vertex_shader,
                      const Shader* pixel_shader);

  bool IsLastUpdateTransferSkipped() const { return last_update_transfer_skipped_; }

  u32 GetLastUpdateBoundRenderTargets(u32* depth_and_color_formats_out = nullptr) const;

  void UnbindRenderTargetsAfterRT0();

 protected:
  RenderTargetCache(const xenos::RegisterFile& register_file, const XenosSettings& settings,
                    IPhysicalMemory& memory, const SharedMemory& shared_memory,
                    u32 draw_resolution_scale_x, u32 draw_resolution_scale_y)
      : register_file_(register_file),
        settings_(settings),
        shared_memory_(shared_memory),
        draw_resolution_scale_x_(draw_resolution_scale_x),
        draw_resolution_scale_y_(draw_resolution_scale_y),
        draw_extent_estimator_(register_file, settings, memory) {
    REX_ASSERT(draw_resolution_scale_x != 0);
    REX_ASSERT(draw_resolution_scale_y != 0);
  }

  const xenos::RegisterFile& GetRegisterFile() const { return register_file_; }
  const XenosSettings& GetXenosSettings() const { return settings_; }

  virtual bool IsGammaFormatHostStorageSeparate() const = 0;

  void InitializeCommon();
  void DestroyAllRenderTargets() noexcept;
  void ShutdownCommon() noexcept;

  union RenderTargetKey {
    u32 key;
    struct {
      u32 base_tiles : xenos::kEDRAMBaseTilesBits;
      u32 pitch_tiles_at_32bpp : 8;
      xenos::MSAASamples msaa_samples : xenos::kMSAASamplesBits;
      u32 is_depth : 1;
      u32 resource_format : xenos::kRenderTargetFormatBits;
    };

    RenderTargetKey() : key(0) { REX_STATIC_ASSERT_SIZE(*this, sizeof(key)); }

    using Hasher = rex::KeyHasher<RenderTargetKey>;
    bool operator==(const RenderTargetKey& other_key) const { return key == other_key.key; }
    bool operator!=(const RenderTargetKey& other_key) const { return !(*this == other_key); }

    bool IsEmpty() const { return key == 0; }

    xenos::ColorRenderTargetFormat GetColorFormat() const {
      REX_ASSERT(!is_depth);
      return static_cast<xenos::ColorRenderTargetFormat>(resource_format);
    }
    xenos::DepthRenderTargetFormat GetDepthFormat() const {
      REX_ASSERT(is_depth);
      return static_cast<xenos::DepthRenderTargetFormat>(resource_format);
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

    u32 GetPitchTiles() const { return pitch_tiles_at_32bpp << static_cast<u32>(Is64bpp()); }
    static constexpr u32 GetWidth(u32 pitch_tiles_at_32bpp, xenos::MSAASamples msaa_samples) {
      return pitch_tiles_at_32bpp * (xenos::kEDRAMTileWidthSamples >>
                                     static_cast<u32>(msaa_samples >= xenos::MSAASamples::k4X));
    }
    u32 GetWidth() const { return GetWidth(pitch_tiles_at_32bpp, msaa_samples); }

    std::string GetDebugName() const {
      return std::format("RT @ {}t, <{}t>, {}xMSAA, {}", base_tiles, GetPitchTiles(),
                         static_cast<u32>(1) << static_cast<u32>(msaa_samples), GetFormatName());
    }
  };

  class RenderTarget : public rex::NonCopyable {
   public:
    virtual ~RenderTarget() = default;
    RenderTargetKey GetKey() const { return key_; }
    void SetKey(RenderTargetKey key) { key_ = key; }
    u64 GetHostMemoryUsage() const { return host_memory_usage_; }
    void SetHostMemoryUsage(u64 host_memory_usage) { host_memory_usage_ = host_memory_usage; }
    u64 GetLastUseFrame() const { return last_use_frame_; }
    void SetLastUseFrame(u64 frame) { last_use_frame_ = frame; }
    u32 GetTemporarySortIndex() const { return temporary_sort_index_; }
    void SetTemporarySortIndex(u32 index) { temporary_sort_index_ = index; }

   protected:
    RenderTarget(RenderTargetKey key) : key_(key) {}

   private:
    RenderTargetKey key_;
    u64 host_memory_usage_ = 0;
    u64 last_use_frame_ = 0;
    u32 temporary_sort_index_ = 0;
  };

  struct REX_GPU_XENOS_API Transfer {
    u32 start_tiles;
    u32 end_tiles;
    RenderTarget* source;
    RenderTarget* host_depth_source;
    bool has_depth_or_color = true;
    bool has_stencil = false;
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
    Rectangle cutout{};
    Rectangle stencil_cutout{};
    static constexpr u32 kMaxRectanglesWithoutCutout = 3;
    static constexpr u32 kMaxCutoutBorderRectangles = 4;
    static constexpr u32 kMaxRectanglesWithCutout =
        kMaxRectanglesWithoutCutout * kMaxCutoutBorderRectangles;
    static u32 GetRangeRectangles(u32 start_tiles, u32 end_tiles, u32 base_tiles, u32 pitch_tiles,
                                  xenos::MSAASamples msaa_samples, bool is_64bpp,
                                  Rectangle* rectangles_out, const Rectangle* cutout = nullptr);
    u32 GetRectangles(u32 base_tiles, u32 pitch_tiles, xenos::MSAASamples msaa_samples,
                      bool is_64bpp, Rectangle* rectangles_out, bool is_stencil = false) const {
      return GetRangeRectangles(start_tiles, end_tiles, base_tiles, pitch_tiles, msaa_samples,
                                is_64bpp, rectangles_out, is_stencil ? &stencil_cutout : &cutout);
    }
    bool HasPart(bool is_stencil) const { return is_stencil ? has_stencil : has_depth_or_color; }
    bool AreSourcesSame(const Transfer& other_transfer) const {
      return source == other_transfer.source &&
             host_depth_source == other_transfer.host_depth_source;
    }

   private:
    static u32 AddRectangle(const Rectangle& rectangle, Rectangle* rectangles_out,
                            const Rectangle* cutout = nullptr);
  };

  // NOLINTNEXTLINE(performance-enum-size): packed key bit field, MSVC packs per type
  enum class TransferMode : u32 {
    kColorToDepth,
    kColorToColor,

    kDepthToDepth,
    kDepthToColor,

    kColorToStencilBit,
    kDepthToStencilBit,

    kColorAndHostDepthToDepth,
    kDepthAndHostDepthToDepth,

    kCount,
  };
  enum class TransferOutput : u8 {
    kColor,
    kDepth,
    kStencilBit,
  };

  union TransferShaderKey {
    u32 key;
    struct {
      xenos::MSAASamples dest_msaa_samples : xenos::kMSAASamplesBits;
      u32 dest_resource_format : xenos::kRenderTargetFormatBits;
      xenos::MSAASamples source_msaa_samples : xenos::kMSAASamplesBits;
      xenos::MSAASamples host_depth_source_msaa_samples : xenos::kMSAASamplesBits;
      u32 source_resource_format : xenos::kRenderTargetFormatBits;
      u32 host_depth_source_is_copy : 1;

      static_assert(static_cast<size_t>(TransferMode::kCount) <= (static_cast<size_t>(1) << 3));
      TransferMode mode : 3;
    };

    TransferShaderKey() : key(0) { REX_STATIC_ASSERT_SIZE(*this, sizeof(key)); }

    using Hasher = rex::KeyHasher<TransferShaderKey>;
    bool operator==(const TransferShaderKey& other_key) const { return key == other_key.key; }
    bool operator!=(const TransferShaderKey& other_key) const { return !(*this == other_key); }
    bool operator<(const TransferShaderKey& other_key) const { return key < other_key.key; }
  };

  union TransferAddressConstant {
    u32 constant;
    struct {
      u32 dest_pitch : xenos::kEDRAMPitchTilesBits;
      u32 source_pitch : xenos::kEDRAMPitchTilesBits;
      i32 source_to_dest : xenos::kEDRAMBaseTilesBits + 1;
    };
    TransferAddressConstant() : constant(0) { REX_STATIC_ASSERT_SIZE(*this, sizeof(constant)); }
    TransferAddressConstant(RenderTargetKey dest_key, RenderTargetKey source_key) : constant(0) {
      dest_pitch = dest_key.GetPitchTiles();
      source_pitch = source_key.GetPitchTiles();
      source_to_dest =
          static_cast<i32>(dest_key.base_tiles) - static_cast<i32>(source_key.base_tiles);
    }
    bool operator==(const TransferAddressConstant& other_constant) const {
      return constant == other_constant.constant;
    }
    bool operator!=(const TransferAddressConstant& other_constant) const {
      return !(*this == other_constant);
    }
  };

  struct TransferInvocation {
    Transfer transfer;
    TransferShaderKey shader_key;
    TransferInvocation(const Transfer& transfer, const TransferShaderKey& shader_key)
        : transfer(transfer), shader_key(shader_key) {}
    bool operator<(const TransferInvocation& other_invocation) const {
      if (shader_key != other_invocation.shader_key) {
        return shader_key < other_invocation.shader_key;
      }
      REX_ASSERT(transfer.source != nullptr);
      REX_ASSERT(other_invocation.transfer.source != nullptr);
      u32 source_index = transfer.source->GetTemporarySortIndex();
      u32 other_source_index = other_invocation.transfer.source->GetTemporarySortIndex();
      if (source_index != other_source_index) {
        return source_index < other_source_index;
      }
      return transfer.start_tiles < other_invocation.transfer.start_tiles;
    }
    bool CanBeMergedIntoOneDraw(const TransferInvocation& other_invocation) const {
      return shader_key == other_invocation.shader_key &&
             transfer.AreSourcesSame(other_invocation.transfer);
    }
  };

  static u32 GetHostDepthStoreRenderTargetIndex(std::span<RenderTarget* const> render_targets,
                                                std::span<const std::vector<Transfer>> transfers);

  template <typename UseSource, typename UseDestination>
  static void ForEachTransferBarrierTarget(std::span<RenderTarget* const> render_targets,
                                           std::span<const std::vector<Transfer>> transfers,
                                           bool resolve_clear_needed, UseSource&& use_source,
                                           UseDestination&& use_destination) {
    for (size_t i = 0; i < render_targets.size(); ++i) {
      RenderTarget* dest = render_targets[i];
      if (!dest || (!resolve_clear_needed && transfers[i].empty())) {
        continue;
      }
      for (const Transfer& transfer : transfers[i]) {
        bool source_used_as_destination = false;
        bool host_depth_source_used_as_destination = false;
        for (size_t j = 0; j < i; ++j) {
          if (transfers[j].empty()) {
            continue;
          }
          source_used_as_destination |= transfer.source == render_targets[j];
          host_depth_source_used_as_destination |= transfer.host_depth_source == render_targets[j];
        }
        if (!source_used_as_destination) {
          use_source(*transfer.source);
        }
        if (transfer.host_depth_source && transfer.host_depth_source != dest &&
            !host_depth_source_used_as_destination) {
          use_source(*transfer.host_depth_source);
        }
      }
      bool destination_used_as_source = false;
      for (size_t j = 0; j < i; ++j) {
        for (const Transfer& previous : transfers[j]) {
          destination_used_as_source |=
              previous.source == dest || previous.host_depth_source == dest;
        }
      }
      if (!destination_used_as_source) {
        use_destination(*dest);
      }
    }
  }

  u32 BuildTransferInvocations(RenderTargetKey dest_key, const RenderTarget* dest,
                               std::span<const Transfer> transfers, bool stencil_bit_draws,
                               std::vector<TransferInvocation>& invocations_out) const;

  static size_t GetTransferRunEnd(std::span<const TransferInvocation> invocations, size_t first,
                                  RenderTargetKey dest_key, u32& rectangle_count_out);

  static f32* WriteTransferRectangleVertices(const Transfer::Rectangle& rectangle, f32 ndc_y_at_top,
                                             f32 ndc_per_pixel_x, f32 ndc_per_pixel_y,
                                             f32* vertices_out);

  union HostDepthStoreRectangleConstant {
    u32 constant;
    struct {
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
      u32 offset;
      u32 width_tiles;
      u32 height_tiles;
    };
    static constexpr u32 kMaxDispatches = 3;
    u32 GetDispatches(u32 pitch_tiles, u32 row_length_used, Dispatch* dispatches_out) const {
      if (!rows) {
        return 0;
      }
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

  virtual u32 GetMaxRenderTargetWidth() const = 0;
  virtual u32 GetMaxRenderTargetHeight() const = 0;

  u32 GetRenderTargetHeight(u32 pitch_tiles_at_32bpp, xenos::MSAASamples msaa_samples) const;

  virtual std::unique_ptr<RenderTarget> CreateRenderTarget(RenderTargetKey key) = 0;

  virtual u64 GetRenderTargetUseFrame() const { return 0; }
  virtual void RenderTargetReused([[maybe_unused]] RenderTarget& render_target,
                                  [[maybe_unused]] RenderTargetKey old_key) {}

  u64 GetRenderTargetsHostMemoryUsage() const { return render_targets_host_memory_usage_; }

  virtual bool IsHostDepthEncodingDifferent(xenos::DepthRenderTargetFormat format) const = 0;

  virtual bool IsStencilTransferredByBitDraws() const { return false; }

  void PrepareResolveCopyStencilRestores(u32 base, u32 row_length, u32 rows, u32 pitch);
  RenderTarget* const* GetStencilRestoreRenderTargets() const {
    return stencil_restore_render_targets_.data();
  }
  const std::vector<std::vector<Transfer>>& GetStencilRestoreTransfers() const {
    return stencil_restore_transfers_;
  }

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
    REX_ASSERT(GetDrawResolutionScaleX() <= 7);
    REX_ASSERT(GetDrawResolutionScaleY() <= 7);
    constant.resolution_scale_x = GetDrawResolutionScaleX();
    constant.resolution_scale_y = GetDrawResolutionScaleY();
    constant.msaa_2x_supported = static_cast<u32>(msaa_2x_supported);
    return constant;
  }
  void GetHostDepthStoreRectangleDispatch(const Transfer::Rectangle& transfer_rectangle,
                                          xenos::MSAASamples msaa_samples,
                                          HostDepthStoreRectangleConstant& rectangle_constant_out,
                                          u32& group_count_x_out, u32& group_count_y_out) const;

  void GetResolveCopyRectanglesToDump(u32 base, u32 row_length, u32 rows, u32 pitch,
                                      std::vector<ResolveCopyDumpRectangle>& rectangles_out) const;

  DirectResolveEligibility GetDirectResolveEligibility(
      const draw_state::ResolveRequest& resolve_info,
      draw_state::ResolveCopyShaderIndex copy_shader,
      std::vector<ResolveCopyDumpRectangle>& rectangles_out) const;

  bool PrepareHostRenderTargetsResolveClear(const draw_state::ResolveRequest& resolve_info,
                                            Transfer::Rectangle& clear_rectangle_out,
                                            RenderTarget*& depth_render_target_out,
                                            std::vector<Transfer>& depth_transfers_out,
                                            RenderTarget*& color_render_target_out,
                                            std::vector<Transfer>& color_transfers_out);

  virtual void RequestPixelShaderInterlockBarrier() {}

  void PixelShaderInterlockFullEDRAMBarrierPlaced();

 private:
  const xenos::RegisterFile& register_file_;
  const XenosSettings& settings_;
  const SharedMemory& shared_memory_;
  u32 draw_resolution_scale_x_;
  u32 draw_resolution_scale_y_;

  DrawExtentEstimator draw_extent_estimator_;

  struct OwnershipRange {
    u32 end_tiles;
    RenderTargetKey render_target;
    RenderTargetKey host_depth_render_target_unorm24;
    RenderTargetKey host_depth_render_target_float24;
    RenderTargetKey stencil_render_target;
    OwnershipRange(u32 end_tiles, RenderTargetKey render_target,
                   RenderTargetKey host_depth_render_target_unorm24,
                   RenderTargetKey host_depth_render_target_float24)
        : end_tiles(end_tiles),
          render_target(render_target),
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
    bool IsOwnedBy(RenderTargetKey key, bool host_depth_encoding_different,
                   bool stencil_used) const {
      if (render_target != key) {
        return false;
      }
      if (stencil_used && key.is_depth && stencil_render_target != key) {
        return false;
      }
      if (host_depth_encoding_different && key.is_depth &&
          GetHostDepthRenderTarget(key.GetDepthFormat()) != key) {
        return false;
      }
      return true;
    }
    bool AreOwnersSame(const OwnershipRange& other_range) const {
      return render_target == other_range.render_target &&
             host_depth_render_target_unorm24 == other_range.host_depth_render_target_unorm24 &&
             host_depth_render_target_float24 == other_range.host_depth_render_target_float24 &&
             stencil_render_target == other_range.stencil_render_target;
    }
  };
  using OwnershipRanges = std::map<u32, OwnershipRange>;

  xenos::ColorRenderTargetFormat GetColorResourceFormat(
      xenos::ColorRenderTargetFormat format) const {
    if (format == xenos::ColorRenderTargetFormat::k_8_8_8_8_GAMMA &&
        !IsGammaFormatHostStorageSeparate()) {
      return xenos::ColorRenderTargetFormat::k_8_8_8_8;
    }
    return xenos::GetStorageColorFormat(format);
  }

  RenderTarget* GetOrCreateRenderTarget(RenderTargetKey key);
  RenderTarget* ReuseRenderTarget(RenderTargetKey key);
  static constexpr u64 kRenderTargetReuseUnusedFrames = 4;

  bool WouldOwnershipChangeRequireTransfers(RenderTargetKey dest, u32 start_tiles_base_relative,
                                            u32 length_tiles, bool stencil_used) const;
  bool ChangeOwnership(RenderTargetKey dest, u32 start_tiles_base_relative, u32 length_tiles,
                       std::vector<Transfer>* transfers_append_out, bool stencil_used = false,
                       const Transfer::Rectangle* overwritten_area = nullptr,
                       const Transfer::Rectangle* overwritten_stencil_area = nullptr);
  bool IsStencilDeferred() const {
    return GetPath() == Path::kHostRenderTargets && IsStencilTransferredByBitDraws();
  }
  void ResetStencilRestores() {
    stencil_restore_render_targets_.clear();
    stencil_restore_transfers_.clear();
  }
  void CollectStencilRestores(u32 start_tiles, u32 length_tiles,
                              RenderTargetKey render_target = RenderTargetKey());
  OwnershipRanges::iterator MergeOwnershipRange(const OwnershipRanges::iterator& it);

  template <typename Function>
  void ForEachEDRAMOwner(Function function) const {
    for (const auto& ownership_range_pair : ownership_ranges_) {
      const OwnershipRange& ownership_range = ownership_range_pair.second;
      if (!ownership_range.render_target.IsEmpty()) {
        function(ownership_range.render_target);
      }
      if (!ownership_range.host_depth_render_target_unorm24.IsEmpty()) {
        function(ownership_range.host_depth_render_target_unorm24);
      }
      if (!ownership_range.host_depth_render_target_float24.IsEmpty()) {
        function(ownership_range.host_depth_render_target_float24);
      }
      if (!ownership_range.stencil_render_target.IsEmpty()) {
        function(ownership_range.stencil_render_target);
      }
    }
  }

  std::unordered_map<RenderTargetKey, std::unique_ptr<RenderTarget>, RenderTargetKey::Hasher>
      render_targets_;
  u64 render_targets_host_memory_usage_ = 0;
  std::vector<RenderTargetKey> reuse_owners_;

  OwnershipRanges ownership_ranges_;

  RenderTarget* last_update_used_render_targets_[1 + xenos::kMaxColorRenderTargets] = {};
  RenderTarget* last_update_accumulated_render_targets_[1 + xenos::kMaxColorRenderTargets] = {};
  bool are_accumulated_render_targets_valid_ = false;
  std::vector<Transfer> last_update_transfers_[1 + xenos::kMaxColorRenderTargets];
  bool last_update_transfer_skipped_ = false;
  std::vector<RenderTarget*> stencil_restore_render_targets_;
  std::vector<std::vector<Transfer>> stencil_restore_transfers_;
};

}  // namespace rex::gpu
