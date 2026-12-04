/**
 * @file        gpu/xenos/metal/metal_xenos_graphics_driver.mm
 * @brief       Xenos GPU emulation on Metal
 *
 * @copyright   Copyright (c) 2026 Rien Gupta <rgupta9@scu.edu>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include "gpu/xenos/metal/metal_xenos_graphics_driver.h"

#include <format>
#include <memory>

#include <rex/driver_context.h>
#include <rex/settings_registry.h>

#include "gpu/xenos/host/metal/metal_provider.h"
#include "gpu/xenos/metal/command_processor.h"

namespace rex::gpu::metal {

MetalXenosGraphicsDriver::MetalXenosGraphicsDriver() = default;

MetalXenosGraphicsDriver::~MetalXenosGraphicsDriver() {
  Shutdown();
}

Result<void> MetalXenosGraphicsDriver::Initialize(IDriverContext& context) {
  if (metal_registry_ != nullptr) {
    return Ok();
  }
  if (auto base = XenosGraphicsDriverBase::Initialize(context); !base) {
    return base;
  }
  if (auto registered = context.GetSettingsRegistry().Register(metal_settings_); !registered) {
    XenosGraphicsDriverBase::Shutdown();
    return Err(ErrorCategory::kConfig,
               std::format("gpu.metal settings: {}", registered.error().message));
  }
  metal_registry_ = &context.GetSettingsRegistry();
  return Ok();
}

void MetalXenosGraphicsDriver::Shutdown() {
  XenosGraphicsDriverBase::Shutdown();
  if (metal_registry_ != nullptr) {
    metal_registry_->Unregister(metal_settings_);
    metal_registry_ = nullptr;
  }
}

void MetalXenosGraphicsDriver::CreateProvider([[maybe_unused]] bool with_presentation) {
  provider_ = MetalProvider::Create(metal_settings_);
}

std::unique_ptr<CommandProcessor> MetalXenosGraphicsDriver::CreateCommandProcessor() {
  return std::make_unique<MetalCommandProcessor>(this, title_info_, *physical_memory_,
                                                 *write_watch_, *guest_interrupts_);
}

}  // namespace rex::gpu::metal
