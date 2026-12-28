/**
 * @file        codegen/config.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "function_graph.h"
#include <rex/ppc/mmio.h>
#include <toml++/impl/forward_declarations.hpp>

namespace rex::codegen {

struct MidAsmHook {
  std::string name;
  std::vector<std::string> registers;

  bool ret = false;
  bool return_on_true = false;
  bool return_on_false = false;

  u32 jump_address = 0;
  u32 jump_address_on_true = 0;
  u32 jump_address_on_false = 0;

  bool after_instruction = false;

  std::vector<std::string> parameters;
  bool from_source = false;
};

struct MMIODeclaredAccess {
  rex::ppc::MMIOBlock block;
  bool write;
};

struct FunctionConfig {
  u32 size = 0;
  u32 end = 0;
  std::string name;
  u32 parent = 0;

  bool share_registers = false;

  u32 GetSize(u32 address) const { return size ? size : (end > address ? end - address : 0); }

  bool IsChunk() const { return parent != 0; }
};

struct Section {
  std::string name;
  u64 address = 0;
  u64 size = 0;
  std::string flags;
};

enum class Accuracy : u8 {
  kFast,
  kExact,
};

struct AccuracyConfig {
  Accuracy vmaddfp = Accuracy::kFast;
  Accuracy vnmsubfp = Accuracy::kFast;
  Accuracy vmsum3fp128 = Accuracy::kFast;
  Accuracy vmsum4fp128 = Accuracy::kFast;
  Accuracy vrefp = Accuracy::kFast;
  Accuracy vrsqrtefp = Accuracy::kFast;
  Accuracy vexptefp = Accuracy::kFast;
  Accuracy fres = Accuracy::kFast;
  Accuracy frsqrte = Accuracy::kFast;
  Accuracy lfs = Accuracy::kFast;
  Accuracy stfs = Accuracy::kFast;
};

struct RecompilerConfig {
  RecompilerConfig() = default;
  RecompilerConfig(const RecompilerConfig&) = default;
  RecompilerConfig& operator=(const RecompilerConfig&) = default;
  RecompilerConfig(RecompilerConfig&&) noexcept(false) = default;
  RecompilerConfig& operator=(RecompilerConfig&&) noexcept(false) = default;
  ~RecompilerConfig() = default;

  std::string project_name = "rex";
  std::string variant;
  std::string file_path;
  std::string out_directory_path;
  std::string template_dir;

  std::vector<std::string> loaded_files;

  std::vector<std::string> load_warnings;

  bool skip_lr = false;
  bool ctr_as_local_variable = false;
  bool xer_as_local_variable = false;
  bool reserved_register_as_local_variable = false;
  bool skip_msr = false;
  bool cr_registers_as_local_variables = false;
  bool non_argument_registers_as_local_variables = false;
  bool non_volatile_registers_as_local_variables = false;
  bool forward_stack_stores = false;
  bool generate_exception_handlers = false;

  AccuracyConfig accuracy;

  std::optional<bool> is_dll;

  std::unordered_map<u32, FunctionConfig> functions;
  std::unordered_map<u32, JumpTable> switch_tables;
  std::unordered_map<u32, MidAsmHook> mid_asm_hooks;
  u32 longjmp_address = 0;
  u32 setjmp_address = 0;
  u32 function_table_base = 0;

  std::unordered_map<std::string, u32> shim_functions;

  std::unordered_map<u32, u32> invalid_instruction_hints;
  std::unordered_map<u32, MMIODeclaredAccess> declared_mmio_accesses;
  std::vector<u32> exception_handler_func_hints;
  std::map<std::string, u32> named_addresses;
  std::vector<std::string> named_address_errors;

  bool Load(const std::string_view& config_file_path);

  bool LoadFromTable(const toml::table& tbl, const std::filesystem::path& base_dir,
                     const std::string& source = "<inline>");

  bool LoadShared(const toml::table& tbl, const std::filesystem::path& base_dir,
                  const std::string& source = "<shared>");

  void ClearAddressEntries();

  void MergeSharedEntriesIn(const RecompilerConfig& shared, u32 base, u32 size);

  std::vector<std::string> ListEntriesOutside(const std::vector<std::pair<u32, u32>>& ranges) const;

  bool UsesShimHeap() const;

  struct ValidationResult {
    bool valid = true;
    std::vector<std::string> warnings;
    std::vector<std::string> errors;

    explicit operator bool() const { return valid; }
  };

  ValidationResult Validate() const;
};

}  // namespace rex::codegen
