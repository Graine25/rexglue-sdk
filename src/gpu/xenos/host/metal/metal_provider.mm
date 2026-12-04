/**
 * @file        gpu/xenos/host/metal/metal_provider.mm
 * @brief       Metal device and queue shared by the presenter, the overlays and the driver
 *
 * @copyright   Copyright (c) 2026 Rien Gupta <rgupta9@scu.edu>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include "gpu/xenos/host/metal/metal_provider.h"

#include <memory>
#include <utility>

#include <rex/logging/log_category.h>

#include "gpu/xenos/host/metal/metal_immediate_drawer.h"
#include "gpu/xenos/host/metal/metal_presenter.h"

namespace rex::gpu::metal {

MetalProvider::~MetalProvider() {
  if (queue_) {
    CFRelease(static_cast<CFTypeRef>(queue_));
  }
  if (device_) {
    CFRelease(static_cast<CFTypeRef>(device_));
  }
}

std::unique_ptr<MetalProvider> MetalProvider::Create(const MetalSettings& settings) {
  auto provider = std::make_unique<MetalProvider>(Key{});
  provider->settings_ = &settings;
  @autoreleasepool {
    // spirv2air writes the AIR of the guest shaders for macOS 14, which earlier releases can't
    // load.
    if (![NSProcessInfo.processInfo isOperatingSystemAtLeastVersion:{14, 0, 0}]) {
      REXGPU_ERROR("The Metal driver needs macOS 14 or later");
      return nullptr;
    }
    id<MTLDevice> device = nil;
    const i32 device_index = settings.device.Get();
    if (device_index >= 0) {
      NSArray<id<MTLDevice>>* devices = MTLCopyAllDevices();
      if (static_cast<NSUInteger>(device_index) < devices.count) {
        device = devices[static_cast<NSUInteger>(device_index)];
      } else {
        REXGPU_WARN("Metal device {} does not exist, {} devices are available, using the default",
                    device_index, devices.count);
      }
    }
    if (!device) {
      device = MTLCreateSystemDefaultDevice();
    }
    if (!device) {
      REXGPU_ERROR("No Metal device is available");
      return nullptr;
    }
    id<MTLCommandQueue> queue = [device newCommandQueue];
    if (!queue) {
      REXGPU_ERROR("Failed to create the Metal command queue");
      return nullptr;
    }
    queue.label = @"ReXGlue Xenos";
    const bool is_apple_gpu = [device supportsFamily:MTLGPUFamilyApple7];
    const int argument_buffers_tier =
        device.argumentBuffersSupport == MTLArgumentBuffersTier2 ? 2 : 1;
    provider->is_apple_gpu_ = is_apple_gpu;
    REXGPU_INFO("Metal device '{}', Apple GPU family 7 {}, argument buffers tier {}",
                [device.name UTF8String], is_apple_gpu ? "yes" : "no", argument_buffers_tier);
    // The C++ side holds the references from here on, released by the destructor.
    provider->device_ = (__bridge_retained MTL::Device*)device;
    provider->queue_ = (__bridge_retained MTL::CommandQueue*)queue;
  }
  return provider;
}

std::unique_ptr<Presenter> MetalProvider::CreatePresenter(
    const XenosGraphicsDriverBase& driver, Presenter::HostGPULossCallback host_gpu_loss_callback) {
  return MetalPresenter::Create(std::move(host_gpu_loss_callback), driver, *this);
}

std::unique_ptr<OverlayDrawer> MetalProvider::CreateImmediateDrawer() {
  return MetalImmediateDrawer::Create(*this);
}

}  // namespace rex::gpu::metal
