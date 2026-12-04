/**
 * @file        gpu/xenos/host/metal/metal_presenter.h
 * @brief       Presents the guest output and the overlays to a CAMetalLayer
 *
 * @copyright   Copyright (c) 2026 Rien Gupta <rgupta9@scu.edu>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 *
 * @remarks     Only Objective-C++ files include this header.
 */

#pragma once

#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

#include <array>
#include <memory>
#include <utility>

#include <rex/types.h>

#include "gpu/xenos/host/metal/metal_guest_output.h"
#include "gpu/xenos/host/metal/metal_provider.h"
#include "gpu/xenos/host/presenter.h"
#include "gpu/xenos/host/surface.h"

namespace rex::gpu::metal {

class MetalOverlayDrawContext final : public gpu::OverlayDrawContext {
 public:
  MetalOverlayDrawContext(Presenter& presenter, u32 render_target_width, u32 render_target_height,
                          id<MTLRenderCommandEncoder> encoder)
      : gpu::OverlayDrawContext(&presenter, render_target_width, render_target_height),
        encoder_(encoder) {}

  id<MTLRenderCommandEncoder> GetEncoder() const { return encoder_; }

 private:
  id<MTLRenderCommandEncoder> encoder_;
};

class MetalPresenter final : public Presenter {
  struct Key {};

 public:
  explicit MetalPresenter(Key, HostGPULossCallback host_gpu_loss_callback,
                          const XenosGraphicsDriverBase& driver, const MetalProvider& provider)
      : Presenter(std::move(host_gpu_loss_callback), driver), provider_(provider) {}

  /** kGuestOutputFormat of metal_guest_output.h. */
  static constexpr MTLPixelFormat kGuestOutputFormat = MTLPixelFormatRGB10A2Unorm;
  /** Format the window server composites without a conversion. */
  static constexpr MTLPixelFormat kDrawableFormat = MTLPixelFormatBGRA8Unorm;

  static std::unique_ptr<MetalPresenter> Create(HostGPULossCallback host_gpu_loss_callback,
                                                const XenosGraphicsDriverBase& driver,
                                                const MetalProvider& provider);

  ~MetalPresenter() override;

  const MetalProvider& GetProvider() const { return provider_; }

  gpu::Surface::TypeFlags GetSupportedSurfaceTypes() const override;

 protected:
  SurfacePaintConnectResult ConnectOrReconnectPaintingToSurfaceFromUIThread(
      gpu::Surface& new_surface, u32 new_surface_width, u32 new_surface_height, bool was_paintable,
      bool& is_vsync_implicit_out) override;
  void DriverDisconnectPaintingFromSurface() override;

  bool DriverRefreshGuestOutput(
      u32 mailbox_index, u32 frontbuffer_width, u32 frontbuffer_height,
      rex::MoveOnlyFunction<bool(GuestOutputRefreshContext& context)> refresher,
      bool& is_8bpc_out_ref) override;

  PaintResult DriverPaintAndPresent(bool execute_ui_drawers) override;

 private:
  /** The vertex shader constants, matching the D3D12 and Vulkan guest output rectangle. */
  struct GuestOutputPaintRectangleConstants {
    f32 offset[2];
    f32 size[2];
  };

  /** Apple GPUs and the Macs with discrete GPUs both allow 16384 pixel wide textures. */
  static constexpr u32 kMaxTextureSize = 16384;

  bool InitializeSurfaceIndependent();

  const MetalProvider& provider_;

  std::array<id<MTLRenderPipelineState>, static_cast<size_t>(GuestOutputPaintEffect::kCount)>
      guest_output_paint_pipelines_{};
  id<MTLSamplerState> guest_output_sampler_ = nil;

  /**
   * Indexed by mailbox index. A command buffer retains each texture it reads, so a texture may be
   * replaced while a paint of it is in flight.
   */
  std::array<id<MTLTexture>, kGuestOutputMailboxSize> guest_output_textures_{};

  /** Accessed only by the thread that paints or manages the surface connection. */
  CAMetalLayer* layer_ = nil;
  u32 drawable_width_ = 0;
  u32 drawable_height_ = 0;
};

}  // namespace rex::gpu::metal
