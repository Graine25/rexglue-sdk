/**
 * @file        gpu/graphics_system.h
 * @brief       The graphics system the app owns
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <chrono>
#include <memory>
#include <string>

#include <rex/gpu/graphics_control.h>
#include <rex/overlay_renderer.h>
#include <rex/gpu/graphics_driver.h>
#include <rex/gpu/graphics_system.h>
#include <rex/utility.h>

#include <rex/logging/log_category.h>

REXLOG_TABLE(kGraphicsLog, gpu)

namespace rex::gpu {

class GraphicsSystem final : public rex::gpu::IGraphicsSystem, public IGraphicsControl {
 public:
  GraphicsSystem();
  ~GraphicsSystem() override;

  rex::gpu::GraphicsSettings& GetSettings() override { return settings_; }
  bool HasDriver() const override;
  std::string GetDriverName() const override;
  void ReportFrame() override;
  void EndTitleFrame() override;
  rex::gpu::FrameStats GetFrameStats() const override;
  bool RequireVulkanSurface() const override;

  void SetLoadedDriver(const rex::gpu::IGraphicsDriver* driver, std::string name);

  void SetFrameEventSource(IInterfaceFactory* factory);

  [[nodiscard]] Result<void> AttachTitle(const TitleInfo& info, IPhysicalMemory& memory,
                                         IPhysicalWriteWatch& watch,
                                         IGuestInterrupts& interrupts) override;
  void DetachTitle() override;
  void InitializeRingBuffer(u32 address, u32 size_log2) override;
  void EnableReadPointerWriteBack(u32 address, u32 block_size_log2) override;
  u32 ReadRegister(u32 index) override;
  void WriteRegister(u32 index, u32 value) override;
  void OnSurfaceResized(u32 width, u32 height) override;
  void OnNativeWindowChanged(const NativeWindow& window) override;
  void SetUIPump(MoveOnlyFunction<bool(std::chrono::milliseconds)> serve) override;

  [[nodiscard]] Result<void> AttachDriver(rex::gpu::IGraphicsDriver& driver);

  void DetachDriver();

  void SetOverlayHook(MoveOnlyFunction<void(IOverlayRenderer&)> hook,
                      MoveOnlyFunction<void()> reset);

  bool HasXenos() const;

 private:
  rex::gpu::GraphicsSettings settings_;
  struct State;
  std::unique_ptr<State> state_;
};

}  // namespace rex::gpu
