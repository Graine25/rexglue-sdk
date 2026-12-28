/**
 * @file        base/platform/document_android.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <filesystem>
#include <span>
#include <vector>

#include <rex/platform/file.h>
#include <rex/result.h>
#include <rex/types.h>

namespace rex::platform::detail {

[[nodiscard]] int OpenDocument(const std::filesystem::path& uri, const char* mode);

[[nodiscard]] Result<HostFileInfo> GetDocumentInfo(const std::filesystem::path& uri);

[[nodiscard]] Result<std::vector<u8>> ReadDocument(const std::filesystem::path& uri, u64 offset,
                                                   u64 length);

[[nodiscard]] Result<void> WriteDocument(const std::filesystem::path& uri,
                                         std::span<const u8> data);

}  // namespace rex::platform::detail
