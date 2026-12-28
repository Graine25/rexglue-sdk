/**
 * @file        base/library_name.h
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
#include <vector>

#include <rex/platform.h>

namespace rex::detail {

REX_API std::filesystem::path LibraryFileName(std::string_view name);

REX_API std::filesystem::path ModuleFileName(std::string_view name);

REX_API std::filesystem::path FindLibraryFile(const std::filesystem::path& file_name,
                                              std::vector<std::filesystem::path>& folders);

}  // namespace rex::detail
