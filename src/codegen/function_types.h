/**
 * @file        codegen/function_types.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <bitset>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

#include <rex/types.h>

namespace rex::codegen::detail {
struct Instruction;
}  // namespace rex::codegen::detail

namespace rex::codegen {

class FunctionGraph;
class FunctionNode;
class BinaryView;
struct RecompilerConfig;
struct Limits;
struct MMIOReportSite;

struct EmitContext {
  const BinaryView& binary;
  const RecompilerConfig& config;
  const FunctionGraph& graph;
  const Limits& limits;
  u32 entry_point = 0;

  std::unordered_set<std::string>* referenced = nullptr;

  std::vector<MMIOReportSite>* mmio_sites = nullptr;

  void Reference(std::string_view name) const {
    if (referenced)
      referenced->emplace(name);
  }
};

enum class FunctionAuthority : u8 {
  kGapFill = 0,
  kDiscovered = 1,
  kVTable = 2,
  kHelper = 3,
  kPData = 4,
  kConfig = 5,
  kImport = 6,
};

enum class TargetType : u8 {
  kInternalLabel,
  kFunction,
  kImport,
  kUnknown,
};

const char* AuthorityName(FunctionAuthority auth);

enum class MillicodeType : u8 {
  kGPRSave,
  kGPRRestore,
  kFPRSave,
  kFPRRestore,
  kVMXSave,
  kVMXRestore,
};

static_assert(static_cast<u8>(MillicodeType::kGPRRestore) ==
              static_cast<u8>(MillicodeType::kGPRSave) + 1);
static_assert(static_cast<u8>(MillicodeType::kFPRRestore) ==
              static_cast<u8>(MillicodeType::kFPRSave) + 1);
static_assert(static_cast<u8>(MillicodeType::kVMXRestore) ==
              static_cast<u8>(MillicodeType::kVMXSave) + 1);

struct MillicodeRun {
  MillicodeType type;
  u32 head;
  u32 first;
  u32 count;
  u32 stride;
};

struct MillicodeEntry {
  MillicodeType type;
  u32 reg;
};

enum class FunctionState : u8 {
  kRegistered,
  kDiscovered,
  kSealed,
};

constexpr FunctionState kSealed = FunctionState::kSealed;

struct SEHScope {
  u32 try_start;
  u32 try_end;
  u32 handler;
  u32 filter;
};

struct SEHExceptionInfo {
  u32 handler_thunk;
  u32 scope_table_addr;
  std::vector<SEHScope> scopes;
  u32 frame_size = 0;
  std::vector<u32> restore_helpers;
};

constexpr u32 kCxxEHMagic = 0x19930522;

struct CxxUnwindEntry {
  i32 to_state;
  u32 action;
};

struct CxxIPStateEntry {
  u32 ip;
  i32 state;
};

struct CxxCatchHandler {
  u32 adjectives;
  u32 type_descriptor;
  i32 catch_obj_displacement;
  u32 handler_address;
};

struct CxxTryBlock {
  i32 try_low;
  i32 try_high;
  i32 catch_high;
  std::vector<CxxCatchHandler> handlers;
};

struct CxxExceptionInfo {
  u32 handler_thunk;
  u32 func_info_addr;
  u32 max_state;
  std::vector<CxxUnwindEntry> unwind_map;
  std::vector<CxxTryBlock> try_blocks;
  std::vector<CxxIPStateEntry> ip_to_state_map;
};

struct ExceptionInfo {
  std::variant<std::monostate, SEHExceptionInfo, CxxExceptionInfo> data;

  bool HasInfo() const { return !std::holds_alternative<std::monostate>(data); }
  bool IsSEH() const { return std::holds_alternative<SEHExceptionInfo>(data); }
  bool IsCxx() const { return std::holds_alternative<CxxExceptionInfo>(data); }

  const SEHExceptionInfo* AsSEH() const { return std::get_if<SEHExceptionInfo>(&data); }
  const CxxExceptionInfo* AsCxx() const { return std::get_if<CxxExceptionInfo>(&data); }

  u32 GetHandlerThunk() const {
    if (auto* seh = AsSEH())
      return seh->handler_thunk;
    if (auto* cxx = AsCxx())
      return cxx->handler_thunk;
    return 0;
  }
};

struct CallTarget {
  struct ToFunction {
    FunctionNode* node;
  };
  struct ToImport {
    u32 address;
    std::string name;
  };
  struct Unresolved {
    u32 address;
  };

  std::variant<ToFunction, ToImport, Unresolved> value;

  bool IsResolved() const { return !std::holds_alternative<Unresolved>(value); }
  bool IsFunction() const { return std::holds_alternative<ToFunction>(value); }
  bool IsImport() const { return std::holds_alternative<ToImport>(value); }

  FunctionNode* AsFunction() const {
    if (auto* f = std::get_if<ToFunction>(&value))
      return f->node;
    return nullptr;
  }

  static CallTarget MakeFunction(FunctionNode* fn) { return {ToFunction{fn}}; }
  static CallTarget MakeImport(u32 addr, std::string name) {
    return {ToImport{addr, std::move(name)}};
  }
  static CallTarget MakeUnresolved(u32 addr) { return {Unresolved{addr}}; }
};

struct CallEdge {
  u32 site;
  CallTarget target;
};

struct Block {
  u32 base;
  u32 size;

  u32 GetEnd() const { return base + size; }
  bool Contains(u32 addr) const { return addr >= base && addr < GetEnd(); }
};

struct JumpTable {
  u32 bctr_address;
  u32 table_address;
  u8 index_register;
  std::vector<u32> targets;
};

struct UnresolvedJump {
  u32 site;
  u32 target;
  bool is_call;
  bool is_conditional;
};

}  // namespace rex::codegen
