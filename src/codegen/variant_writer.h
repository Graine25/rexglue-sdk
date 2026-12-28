/**
 * @file        codegen/variant_writer.h
 * @brief       Writes the files the trees of a project with variants share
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
#include <vector>

#include <rex/result.h>

#include "template_registry.h"
#include "variant_info.h"

namespace rex::codegen {

struct SharedFiles {
  std::filesystem::path out_dir;
  std::string project;
  TemplateRegistry* registry = nullptr;
  std::vector<VariantInfo> variants;
};

struct WrittenFiles {
  std::vector<std::string> written;
  std::vector<std::string> unchanged;
  std::vector<std::string> deleted;
};

[[nodiscard]] Result<void> WriteSharedFiles(const SharedFiles& files, WrittenFiles& written);

}  // namespace rex::codegen
