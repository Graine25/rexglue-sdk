/**
 * @file        codegen/output_stamp.h
 * @brief       Input fingerprinting so unchanged modules skip codegen
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rex::codegen {

inline constexpr std::string_view kStampFileName = "codegen.stamp";
inline constexpr std::string_view kBuildStampFileName = "codegen.build.stamp";

struct OutputStamp {
  std::string fingerprint;
  std::vector<std::string> outputs;

  static std::optional<OutputStamp> Load(const std::filesystem::path& path);

  std::string Serialize() const;
};

std::string ComputeInputFingerprint(std::span<const std::filesystem::path> input_files,
                                    std::string_view sdk_version,
                                    std::span<const std::string> flag_values);

bool AreOutputsUpToDate(const OutputStamp& stamp, std::string_view fingerprint,
                        const std::filesystem::path& output_dir);

bool WriteDepfile(const std::filesystem::path& path, const std::filesystem::path& target,
                  std::span<const std::filesystem::path> inputs);

}  // namespace rex::codegen
