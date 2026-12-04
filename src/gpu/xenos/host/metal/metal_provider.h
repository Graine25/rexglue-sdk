/**
 * @file        gpu/xenos/host/metal/metal_provider.h
 * @brief       Metal device and queue shared by the presenter, the overlays and the driver
 *
 * @copyright   Copyright (c) 2026 Rien Gupta <rgupta9@scu.edu>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <memory>

#include "gpu/xenos/host/graphics_provider.h"
#include "gpu/xenos/host/metal/metal_api.h"
#include "gpu/xenos/host/metal/metal_settings.h"

namespace rex::gpu::metal {

class MetalProvider : public GraphicsProvider {
  struct Key {};

 public:
  explicit MetalProvider(Key) {}
  ~MetalProvider() override;

  /**
   * @param settings The gpu.metal settings, which must outlive the provider.
   * @return The provider, or null when no Metal device exists.
   */
  static std::unique_ptr<MetalProvider> Create(const MetalSettings& settings);

  const MetalSettings& GetSettings() const { return *settings_; }

  MTL::Device* GetDevice() const { return device_; }

  /**
   * The queue of every command buffer of the driver and the presenter. Command buffers run in the
   * order they are committed, so a guest output written before a paint commits is complete for
   * it.
   */
  MTL::CommandQueue* GetCommandQueue() const { return queue_; }

  /** True for an Apple GPU, which has tile memory and memoryless render targets. */
  bool IsAppleGPU() const { return is_apple_gpu_; }

  std::unique_ptr<Presenter> CreatePresenter(const XenosGraphicsDriverBase& driver,
                                             Presenter::HostGPULossCallback host_gpu_loss_callback =
                                                 Presenter::FatalErrorHostGPULossCallback) override;

  std::unique_ptr<OverlayDrawer> CreateImmediateDrawer() override;

 private:
  /** Both hold a reference that the destructor releases. */
  MTL::Device* device_ = nullptr;
  MTL::CommandQueue* queue_ = nullptr;
  const MetalSettings* settings_ = nullptr;
  bool is_apple_gpu_ = false;
};

}  // namespace rex::gpu::metal
