/**
 * @file        codegen/project_recompiler.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <array>
#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "codegen_context.h"
#include "manifest.h"
#include "progress_reporter.h"
#include <rex/result.h>

namespace rex::codegen {

class ToolApp;

struct ProjectRecompilerOptions {
  std::vector<std::string> targets;
  bool force = false;
  IProgressReporter* reporter = nullptr;
  bool ignore_stamp = false;
  Limits limits;
  u32 threads = 0;
  std::filesystem::path depfile;

  std::vector<std::filesystem::path> extra_inputs;

  std::string sdk_version;

  ToolApp* tools = nullptr;
};

class ProjectRecompiler {
 public:
  explicit ProjectRecompiler(ManifestConfig manifest);

  [[nodiscard]] Result<void> Run(const ProjectRecompilerOptions& opts);

  const std::vector<std::string>& GetDeletedFiles() const { return deleted_files_; }

  const std::vector<std::string>& GetWrittenFiles() const { return written_files_; }

  const std::vector<std::string>& GetUnchangedFiles() const { return unchanged_files_; }

  const std::vector<std::string>& GetSkippedModules() const { return skipped_modules_; }

 private:
  struct TreeRun {
    std::vector<std::pair<std::string, std::array<u8, 0x14>>> seen;
    std::array<u8, 0x14> digest{};
    std::vector<std::string> fingerprints;
    std::vector<std::filesystem::path> inputs;
  };

  [[nodiscard]] Result<void> RunTree(const ProjectRecompilerOptions& opts, std::string_view variant,
                                     TreeRun* tree_run);

  [[nodiscard]] Result<void> RunVariants(const ProjectRecompilerOptions& opts);

  ManifestConfig manifest_;
  size_t variant_count_ = 1;
  std::set<std::string> address_names_;
  std::vector<std::string> deleted_files_;
  std::vector<std::string> written_files_;
  std::vector<std::string> unchanged_files_;
  std::vector<std::string> skipped_modules_;
};

}  // namespace rex::codegen
