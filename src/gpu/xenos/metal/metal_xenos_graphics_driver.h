/**
 * @file        gpu/xenos/metal/metal_xenos_graphics_driver.h
 * @brief       Xenos GPU emulation on Metal
 *
 * @copyright   Copyright (c) 2026 Rien Gupta <rgupta9@scu.edu>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <memory>
#include <string_view>

#include <rex/settings_registry.h>

#include "gpu/xenos/command_processor.h"
#include "gpu/xenos/host/metal/metal_settings.h"
#include "gpu/xenos/xenos_graphics_driver_base.h"

namespace rex::gpu::metal {

class MetalXenosGraphicsDriver : public XenosGraphicsDriverBase {
 public:
  MetalXenosGraphicsDriver();
  ~MetalXenosGraphicsDriver() override;

  [[nodiscard]] Result<void> Initialize(IDriverContext& context) override;
  void Shutdown() override;

  const MetalSettings& GetMetalSettings() const { return metal_settings_; }

  std::string_view GetName() const override { return "metal"; }

 protected:
  void CreateProvider(bool with_presentation) override;

 private:
  std::unique_ptr<CommandProcessor> CreateCommandProcessor() override;

  MetalSettings metal_settings_;
  ISettingsRegistry* metal_registry_ = nullptr;
};

}  // namespace rex::gpu::metal
