/**
 * @file        tests/code_image.h
 * @brief       Builds a single module code image and runs code generation over it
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
#include <string>
#include <string_view>
#include <vector>

#include <rex/result.h>
#include <rex/types.h>

namespace rex::log {
class ILogSink;
}  // namespace rex::log

namespace rex::test {

struct TempFolder;
struct XEXImportSpec;

inline constexpr u32 kCodeImageBase = 0x82000000;
inline constexpr u32 kCodeImageSize = 0x10000;
inline constexpr u32 kCodeImageCodeOffset = 0x1000;
inline constexpr u32 kCodeImagePDataOffset = 0x2000;
inline constexpr u32 kCodeImageRDataOffset = 0x3000;
inline constexpr u32 kPDataSaveMillicode = 0u << 30;
inline constexpr u32 kPDataNoHandler = 1u << 30;
inline constexpr u32 kPDataRestoreMillicode = 2u << 30;
inline constexpr u32 kPDataHandler = 3u << 30;

struct PDataEntry {
  u32 begin;
  u32 length;
  u32 prolog = 0;
  u32 flags = kPDataNoHandler;
};

std::vector<u8> BuildCodeImage(std::span<const u32> words, std::span<const PDataEntry> pdata,
                               std::span<const u32> rdata = {}, u32 base = kCodeImageBase);

std::string ReadGeneratedTree(const std::filesystem::path& root);

Result<void> GenerateFromImage(const TempFolder& folder, std::vector<u8> image,
                               std::string_view extra_manifest = {}, bool force = true);

Result<void> GenerateFromImage(const TempFolder& folder, std::vector<u8> image,
                               std::string_view extra_manifest, bool force,
                               std::vector<XEXImportSpec> imports, log::ILogSink* sink = nullptr,
                               std::string_view project_keys = {});

}  // namespace rex::test
