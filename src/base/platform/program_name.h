/**
 * @file        base/platform/program_name.h
 * @brief       The name of the running program for log files and crash reports
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <filesystem>
#include <string>

#include <rex/platform.h>

namespace rex::platform::detail {

[[nodiscard]] std::string GetProgramName();

[[nodiscard]] REX_API std::filesystem::path GetProgramRoot();

}  // namespace rex::platform::detail
