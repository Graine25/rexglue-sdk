/**
 * @file        base/logger_control.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <filesystem>
#include <string_view>

#include <rex/module.h>
#include <rex/result.h>

namespace rex {

REX_DECLARE_PRIVATE_INTERFACE(ILoggerControl, 2)
  virtual void ApplySettled() = 0;

  [[nodiscard]] virtual Result<void> OpenFile(const std::filesystem::path& log_root,
                                              std::string_view app_name) = 0;

  [[nodiscard]] virtual bool IsFileOpen() const = 0;

  virtual void EndSession() = 0;
};

}  // namespace rex
