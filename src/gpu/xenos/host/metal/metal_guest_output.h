/**
 * @file        gpu/xenos/host/metal/metal_guest_output.h
 * @brief       The guest output texture that a driver writes during a presenter refresh
 *
 * @copyright   Copyright (c) 2026 Rien Gupta <rgupta9@scu.edu>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include "gpu/xenos/host/metal/metal_api.h"
#include "gpu/xenos/host/presenter.h"

namespace rex::gpu::metal {

/** The guest output keeps 10 bits per channel for the PWL gamma ramp output. */
inline constexpr MTL::PixelFormat kGuestOutputFormat = MTL::PixelFormatRGB10A2Unorm;

/** Refresh context whose callback commits its work to the queue of the provider. */
class MetalGuestOutputRefreshContext final : public Presenter::GuestOutputRefreshContext {
 public:
  MetalGuestOutputRefreshContext(bool& is_8bpc_out_ref, MTL::Texture* texture)
      : Presenter::GuestOutputRefreshContext(is_8bpc_out_ref), texture_(texture) {}

  /** Returns the output texture in kGuestOutputFormat, writable by shaders and blits. */
  MTL::Texture* GetTexture() const { return texture_; }

 private:
  MTL::Texture* texture_;
};

}  // namespace rex::gpu::metal
