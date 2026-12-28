/**
 * @file        base/settings/settings_control.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <string>
#include <vector>

#include <rex/module.h>
#include <rex/setting.h>
#include <rex/settings_registry.h>

namespace rex {

REX_DECLARE_PRIVATE_INTERFACE(ISettingsRegistryControl, 1)
  virtual void Freeze(SettingMode mode) = 0;

  virtual void Thaw(SettingMode mode) = 0;

  virtual void ApplyEnvironment() = 0;

  virtual std::vector<std::string> TakeNotices() = 0;

  virtual std::vector<UnknownSetting> TakeUnknown() = 0;

  virtual void EndSession() = 0;
};

}  // namespace rex
