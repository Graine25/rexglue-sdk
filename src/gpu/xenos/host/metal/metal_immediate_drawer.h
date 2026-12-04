/**
 * @file        gpu/xenos/host/metal/metal_immediate_drawer.h
 * @brief       Draws the overlays into the presenter's render pass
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

#include <array>
#include <memory>
#include <span>

#include <rex/result.h>
#include <rex/types.h>

#include "gpu/xenos/host/immediate_drawer.h"
#include "gpu/xenos/host/metal/metal_provider.h"

namespace rex::gpu::metal {

class MetalImmediateDrawer final : public OverlayDrawer {
  struct Key {};

 public:
  explicit MetalImmediateDrawer(Key, const MetalProvider& provider) : provider_(provider) {}

  static std::unique_ptr<MetalImmediateDrawer> Create(const MetalProvider& provider);

  [[nodiscard]] Result<std::unique_ptr<OverlayTexture>> CreateTexture(
      u32 width, u32 height, OverlayTextureFilter filter, bool repeat,
      std::span<const u8> rgba8) override;

  void Begin(gpu::OverlayDrawContext& context, f32 width, f32 height) override;
  void BeginBatch(const OverlayBatch& batch) override;
  void Draw(const OverlayDraw& draw) override;
  void EndBatch() override;
  void End() override;

 private:
  /** Metal retains every texture an encoder references until its command buffer completes. */
  class MetalOverlayTexture final : public OverlayTexture {
   public:
    MetalOverlayTexture(u32 width, u32 height, id<MTLTexture> texture, id<MTLSamplerState> sampler)
        : OverlayTexture(width, height), texture_(texture), sampler_(sampler) {}

    id<MTLTexture> GetTexture() const { return texture_; }
    id<MTLSamplerState> GetSampler() const { return sampler_; }

   private:
    id<MTLTexture> texture_;
    id<MTLSamplerState> sampler_;
  };

  /** Bytes the encoder copies inline. Larger batches go through a buffer. */
  static constexpr size_t kInlineBytesLimit = 4096;

  bool Initialize();

  static size_t GetSamplerIndex(OverlayTextureFilter filter, bool repeat) {
    return (filter == OverlayTextureFilter::kLinear ? 2 : 0) + (repeat ? 1 : 0);
  }

  const MetalProvider& provider_;

  id<MTLRenderPipelineState> pipeline_ = nil;
  /** Indexed by GetSamplerIndex. */
  std::array<id<MTLSamplerState>, 4> samplers_{};
  id<MTLTexture> white_texture_ = nil;

  /** Valid between Begin and End. */
  id<MTLRenderCommandEncoder> encoder_ = nil;
  /** Valid between BeginBatch and EndBatch, null when the indices stay inline. */
  id<MTLBuffer> index_buffer_ = nil;
  std::span<const u16> batch_indices_;
  bool batch_open_ = false;
};

}  // namespace rex::gpu::metal
