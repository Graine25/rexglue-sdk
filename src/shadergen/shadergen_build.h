/**
 * @file        shadergen/shadergen_build.h
 * @brief       Compiles translated shaders with DXC for the targets of a build
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <rex/result.h>
#include <rex/types.h>

#include "shadergen/shader_binding_layout.h"
#include "xenos/shader/shader_container.h"

namespace rexglue::cli {

enum class ShaderTarget : rex::u8 {
  kDXIL,
  kSPIRV,
};

[[nodiscard]] const char* GetShaderTargetName(ShaderTarget target);

[[nodiscard]] rex::Result<std::vector<ShaderTarget>> ParseShaderTargets(
    const std::vector<std::string>& names);

[[nodiscard]] std::vector<std::string> MakeCompileArguments(
    const rex::xenos::ShaderBindingLayout& layout, ShaderTarget target,
    rex::xenos::ShaderContainerType type,
    const std::vector<std::filesystem::path>& include_directories);

struct BuildShader {
  rex::u64 hash = 0;
  std::string name;
  rex::xenos::ShaderContainerType type = rex::xenos::ShaderContainerType::kVertex;
  std::string text;
  rex::u32 vertex_buffer_inputs = 0;
  bool alpha_test_variants = false;
};

struct BuildInput {
  std::vector<BuildShader> shaders;
  rex::xenos::ShaderBindingLayout layout;
  std::vector<std::filesystem::path> include_directories;
  std::vector<ShaderTarget> targets;
  std::filesystem::path dxc_directory;
  std::filesystem::path work_directory;
};

struct CompiledShader {
  rex::u64 hash = 0;
  rex::xenos::ShaderContainerType type = rex::xenos::ShaderContainerType::kVertex;
  std::vector<rex::u8> dxil;
  std::vector<rex::u8> spirv;
  std::vector<rex::u8> dxil_no_alpha_test;
  std::vector<rex::u8> spirv_no_alpha_test;
  rex::u32 vertex_buffer_inputs = 0;
};

struct BuildOutput {
  std::string dxc_version;
  std::filesystem::path dxc_path;
  std::vector<CompiledShader> shaders;
  std::vector<std::string> failures;
  std::set<std::filesystem::path> includes;
};

[[nodiscard]] rex::Result<void> CompileShaders(const BuildInput& input, BuildOutput& output);

class ShaderInputs {
 public:
  [[nodiscard]] rex::Result<bool> Add(rex::u64 hash, const std::string& file,
                                      const std::string& text);

 private:
  struct Entry {
    std::string file;
    std::string text;
  };
  std::map<rex::u64, Entry> entries_;
};

}  // namespace rexglue::cli
