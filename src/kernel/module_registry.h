/**
 * @file        kernel/module_registry.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <atomic>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <rex/platform/dynlib.h>
#include <rex/platform/lock_order.h>
#include <rex/kernel/module.h>
#include <rex/kernel/object/module_object.h>
#include <rex/string/text.h>

#include "kernel/object_table.h"

namespace rex {
namespace kernel {
class TitleRuntime;
}  // namespace kernel
}  // namespace rex

namespace rex::kernel {

class ModuleRegistry final : public IModuleRegistry {
 public:
  ModuleRegistry(TitleRuntime& runtime, ObjectTable& table);

  std::optional<X_HANDLE> GetModule(std::string_view name, bool user_only = false) override;
  std::optional<X_HANDLE> GetExecutable() const override;
  std::optional<X_HANDLE> FindKernelModule(std::string_view name) override;
  std::optional<X_HANDLE> FindUserModule(std::string_view name) override;
  bool IsKernelModule(std::string_view name) override;
  std::vector<X_HANDLE> GetKernelModules() override;
  std::vector<X_HANDLE> GetUserModules() override;
  Result<X_HANDLE> LoadUserModule(std::string_view name, bool call_entry = true) override;
  void UnloadUserModule(X_HANDLE module, bool call_entry = true) override;
  [[nodiscard]] Result<X_HANDLE> RegisterKernelModule(X_HANDLE created) override;
  void RegisterRecompiledModule(const char* pe_name, const char* guest_path,
                                const char* shared_lib_name) override;
  void AddImportCandidate(std::string_view path) override;
  rex::platform::RankedMutex& GetLoadCountMutex() override { return load_count_mutex_; }

  X_HANDLE AddKernel(X_HANDLE handle);

  bool AddUser(X_HANDLE handle);

  bool RemoveUser(X_HANDLE handle);

  void SetExecutable(X_HANDLE handle);

  bool BeginLoad(std::string_view path);

  void EndLoad(const std::string& path);

  u64 GetGeneration() const { return generation_.load(std::memory_order_acquire); }

  PPCFunc* ResolveExport(std::string_view library, u16 ordinal);

  void Shutdown();

  void UnloadAll();

  void DrainLibraries();

 private:
  struct RecompiledLibrary {
    std::string pe_name;
    std::string guest_path;
    std::string shared_lib_name;
  };

  std::optional<RecompiledLibrary> FindRecompiledModule(std::string_view guest_path);

  Result<X_HANDLE> FindImportLibrary(const ModuleObject& importer, std::string_view importer_path,
                                     const XEXModule::ImportLibrary& library, bool call_entry);

  X_STATUS ResolveImports(ModuleObject& module, std::string_view path, bool call_entry);

  void PatchImportSlot(u32 slot, u32 value);

  void AcquireReference(ModuleObject& module);

  void ReleaseReference(X_HANDLE module, bool call_entry);

  void ReleaseDependencies(ModuleObject& module, bool call_entry);

  TitleRuntime& runtime_;
  ObjectTable& table_;
  mutable rex::platform::RankedMutex mutex_{rex::platform::lock_rank::kModuleRegistry};
  rex::platform::RankedMutex load_count_mutex_{rex::platform::lock_rank::kObjectIdentityMap};
  rex::platform::RankedMutex recompiled_mutex_{rex::platform::LockRank::kLeaf};
  X_HANDLE executable_ = 0;
  std::vector<X_HANDLE> kernel_modules_;
  std::vector<X_HANDLE> user_modules_;
  std::atomic<u64> generation_{1};
  std::unordered_set<string::StringKeyIgnoreCase> loading_paths_;
  std::vector<RecompiledLibrary> recompiled_modules_;
  std::vector<std::string> import_candidates_;
  std::unordered_map<std::string, rex::platform::DynamicLibrary> module_libraries_;
  std::vector<rex::platform::DynamicLibrary> deferred_unload_libraries_;
};

}  // namespace rex::kernel
