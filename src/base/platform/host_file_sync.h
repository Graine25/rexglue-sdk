/**
 * @file        base/platform/host_file_sync.h
 * @brief       Host calls WriteHostFile needs to write a file safely, and its flushing form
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
#include <system_error>

#include <rex/result.h>
#include <rex/types.h>

namespace rex::platform::detail {

[[nodiscard]] bool FlushHostFile(const std::filesystem::path& path);

[[nodiscard]] std::error_code ReplaceHostFile(const std::filesystem::path& from,
                                              const std::filesystem::path& to, bool write_through);

[[nodiscard]] Result<void> WriteHostFileToDisk(const std::filesystem::path& path,
                                               std::string_view text);

[[nodiscard]] u32 GetHostProcessId();

}  // namespace rex::platform::detail
