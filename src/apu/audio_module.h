/**
 * @file        apu/audio_module.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <memory>

#include <rex/apu/audio_driver.h>
#include <rex/logging/log_category.h>
#include <rex/logging/logger.h>
#include <rex/module.h>
#include <rex/settings_registry.h>

#include "apu/audio_system.h"

namespace rex::apu {

class AudioModule final : public Module, public IModuleEvents {
 public:
  REX_MODULE_NAME(rex::modules::kAudio)
  REX_NEEDS(ISettingsRegistry, ILogger)

  [[nodiscard]] Result<void> Connect(IInterfaceFactory& factory) override;
  void Disconnect() override;
  [[nodiscard]] Result<void> PreInit(IModuleManager& modules) override;
  [[nodiscard]] Result<void> Init() override;
  void Shutdown() override;

  std::span<const InterfaceType> GetServedInterfaces() const override;
  IInterface* QueryInterface(std::string_view name, u32 version) override;

  Result<void> OnModuleLoad(const ModuleName& name) override;
  void OnModuleUnload(const ModuleName& name) override;

 private:
  Result<void> ChangeDriver(IAudioDriver* driver);

  AudioSystem& GetOrCreateSystem();

  std::unique_ptr<AudioSystem> system_;
  bool retired_ = false;
  ISettingsRegistry* settings_ = nullptr;
  ILogger* logger_ = nullptr;
  IModuleManager* modules_ = nullptr;
  IAudioDriver* driver_ = nullptr;
};

}  // namespace rex::apu
