/**
 * @file        gpu/xenos/null/null_xenos_graphics_driver.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <memory>
#include <string>

#include "gpu/xenos/xenos_graphics_driver_base.h"

namespace rex::gpu::null {

class NullXenosGraphicsDriver final : public XenosGraphicsDriverBase {
 public:
  NullXenosGraphicsDriver();
  ~NullXenosGraphicsDriver() override;

  [[nodiscard]] Result<void> SetSurface(const NativeWindow& window) override;

 protected:
  [[nodiscard]] Result<void> CreateProvider(bool with_presentation) override;

 private:
  std::unique_ptr<CommandProcessor> CreateCommandProcessor() override;
};

}  // namespace rex::gpu::null
