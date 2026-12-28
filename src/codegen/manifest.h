/**
 * @file        codegen/manifest.h
 * @brief       Manifest TOML parser for multi binary projects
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
#include <string>
#include <string_view>
#include <vector>

#include "config.h"

namespace rex::codegen {

inline constexpr std::string_view kModuleGuestPathKey = "guest_path";

struct BinaryConfig {
  BinaryConfig() = default;
  BinaryConfig(const BinaryConfig&) = default;
  BinaryConfig& operator=(const BinaryConfig&) = default;
  BinaryConfig(BinaryConfig&&) noexcept(false) = default;
  BinaryConfig& operator=(BinaryConfig&&) noexcept(false) = default;
  ~BinaryConfig() = default;

  RecompilerConfig recompiler;
  std::string guest_path;
};

std::string CanonicalizeModuleGuestPath(std::string_view path, std::string_view project_name = {});

struct VariantConfig {
  VariantConfig() = default;
  VariantConfig(const VariantConfig&) = default;
  VariantConfig& operator=(const VariantConfig&) = default;
  VariantConfig(VariantConfig&&) noexcept(false) = default;
  VariantConfig& operator=(VariantConfig&&) noexcept(false) = default;
  ~VariantConfig() = default;

  std::string name;
  BinaryConfig binary;
  std::optional<std::string> game_root;
};

struct ShadersConfig {
  std::string input;
  std::string layout;
  std::vector<std::string> include_directories;
  std::string out_directory_path;
  std::vector<std::string> targets;
  std::string dxc_directory;
};

struct ManifestConfig {
  ManifestConfig() = default;
  ManifestConfig(const ManifestConfig&) = default;
  ManifestConfig& operator=(const ManifestConfig&) = default;
  ManifestConfig(ManifestConfig&&) noexcept(false) = default;
  ManifestConfig& operator=(ManifestConfig&&) noexcept(false) = default;
  ~ManifestConfig() = default;

  std::string project_name;
  std::optional<std::string> sdk_version;
  std::filesystem::path manifest_path;
  std::optional<std::string> game_root;
  std::vector<std::string> hook_sources;
  std::filesystem::path manifest_dir;
  std::vector<std::string> warnings;
  std::optional<ShadersConfig> shaders;
  RecompilerConfig shared;
  BinaryConfig entrypoint;
  std::vector<BinaryConfig> modules;
  std::vector<VariantConfig> variants;

  const std::string& GetOutDirectory() const {
    return variants.empty() ? entrypoint.recompiler.out_directory_path : shared.out_directory_path;
  }

  static std::optional<ManifestConfig> Load(const std::filesystem::path& path);

  static bool IsManifest(const std::filesystem::path& path);

  static bool WriteSDKVersionStamp(const std::filesystem::path& path, std::string_view version);
};

}  // namespace rex::codegen
