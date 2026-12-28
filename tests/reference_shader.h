/**
 * @file        tests/reference_shader.h
 * @brief       The files of the reference shader header as one text and in a folder.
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

#include "file_text.h"
#include "shadergen/shader_binding_layout.h"

namespace rex::test {

inline const std::string& GetReferenceShaderText() {
  static const std::string kText = [] {
    std::string text;
    for (const xenos::ReferenceShaderFile& file : xenos::GetReferenceShaderFiles()) {
      text += file.text;
    }
    return text;
  }();
  return kText;
}

inline void WriteReferenceShaderFiles(const std::filesystem::path& folder) {
  for (const xenos::ReferenceShaderFile& file : xenos::GetReferenceShaderFiles()) {
    WriteText(folder / file.name, file.text);
  }
}

}  // namespace rex::test
