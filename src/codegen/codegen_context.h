/**
 * @file        codegen/codegen_context.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <filesystem>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "analysis_error_log.h"
#include "binary_view.h"
#include "function_scanner.h"
#include "config.h"
#include "function_graph.h"
#include <rex/result.h>
#include <rex/types.h>
#include <rex/utility.h>

namespace rex {
namespace kernel {
class TitleRuntime;
}  // namespace kernel
}  // namespace rex

namespace rex::codegen {

struct Limits {
  u32 max_file_size_bytes = 1048576;
  u32 max_discovery_iterations = 1000;
  u32 max_vtable_iterations = 100;
  u32 max_resolve_iterations = 100;
  u32 max_eh_states = 100;
  u32 max_eh_try_blocks = 50;
  u32 max_eh_ip_map_entries = 200;
  u32 max_seh_scope_entries = 100;
  u32 backward_scan_limit = 64;
  u32 max_jump_table_entries = 512;
};

class DecodedBinary;
struct FunctionConfig;

struct AnalysisState {
  AnalysisState() = default;
  AnalysisState(const AnalysisState&) = default;
  AnalysisState& operator=(const AnalysisState&) = default;
  AnalysisState(AnalysisState&&) noexcept(false) = default;
  AnalysisState& operator=(AnalysisState&&) noexcept(false) = default;
  ~AnalysisState() = default;

  std::string format;
  u64 load_address = 0;
  u64 entry_point = 0;
  u64 image_size = 0;

  std::unordered_map<u32, std::vector<u32>> chunks_by_parent;

  std::vector<MillicodeRun> millicode_runs;

  struct ModuleImportRef {
    std::string library;
    u16 ordinal = 0;
  };
  std::unordered_map<u32, ModuleImportRef> module_imports;

  std::unordered_map<u32, u32> invalid_instructions;
  std::vector<u32> exception_handler_funcs;
  std::vector<u32> eh_discovered_funcs;
};

class CodegenContext : public rex::MoveOnly {
 public:
  [[nodiscard]] static Result<CodegenContext> Create(const std::filesystem::path& config_path,
                                                     rex::kernel::TitleRuntime& runtime);

  static CodegenContext Create(BinaryView binary, RecompilerConfig config);

  CodegenContext(CodegenContext&&) noexcept(false);
  CodegenContext& operator=(CodegenContext&&) noexcept(false);
  ~CodegenContext();

  FunctionGraph graph;
  AnalysisErrorLog errors;

  struct ScanArtifacts {
    ScanArtifacts() = default;
    ScanArtifacts(const ScanArtifacts&) = default;
    ScanArtifacts& operator=(const ScanArtifacts&) = default;
    ScanArtifacts(ScanArtifacts&&) noexcept(false) = default;
    ScanArtifacts& operator=(ScanArtifacts&&) noexcept(false) = default;
    ~ScanArtifacts() = default;

    std::vector<CodeRegion> code_regions;
    std::unordered_map<u32, u32> pdata_sizes;
    std::unordered_set<u32> outside_code;
  } scan;

  const BinaryView& GetBinary() const { return binary_; }
  BinaryView& GetBinary() { return binary_; }

  DecodedBinary& GetDecoded();
  const DecodedBinary& GetDecoded() const;

  void InitDecoded();

  bool HasDecoded() const { return decoded_ != nullptr; }

  RecompilerConfig& GetConfig() { return config_; }
  const RecompilerConfig& GetConfig() const { return config_; }

  AnalysisState& GetAnalysisState() { return analysis_state_; }
  const AnalysisState& GetAnalysisState() const { return analysis_state_; }

  const Limits& GetLimits() const { return limits_; }
  void SetLimits(const Limits& limits) { limits_ = limits; }

  const std::filesystem::path& GetConfigDir() const { return config_dir_; }
  void SetConfigDir(const std::filesystem::path& dir) { config_dir_ = dir; }

  void SetDLLModule(bool is_dll) { is_dll_module_ = is_dll; }
  bool IsDLLModule() const { return is_dll_module_; }

  void SetHasDLLModules(bool has) { has_dll_modules_ = has; }
  bool HasDLLModules() const { return has_dll_modules_; }

 private:
  CodegenContext() = default;

  BinaryView binary_;
  RecompilerConfig config_;
  AnalysisState analysis_state_;
  Limits limits_;
  std::unique_ptr<DecodedBinary> decoded_;
  std::filesystem::path config_dir_;
  bool is_dll_module_ = false;
  bool has_dll_modules_ = false;
};

}  // namespace rex::codegen
