/**
 * @file        base/module_group.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <functional>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include <rex/module.h>
#include <rex/platform.h>
#include <rex/result.h>
#include <rex/types.h>
#include <rex/utility.h>

namespace rex {

class REX_API ModuleGroup final : public IInterfaceFactory, public IModuleManager {
 public:
  ModuleGroup();

  ~ModuleGroup() override;

  void Serve(IInterface& iface, InterfaceType type);

  IInterfaceFactory& GetPrivateFactory();

  [[nodiscard]] Result<void> Add(IModule& module);

  [[nodiscard]] Result<void> Add(std::span<IModule* const> modules);

  [[nodiscard]] Result<void> Load(std::string_view module_name);

  [[nodiscard]] Result<void> Register(IModule& module) override;

  [[nodiscard]] Result<void> Load(ModuleName name) override;

  [[nodiscard]] Result<void> Unload(ModuleName name) override;

  IInterface* FindInterface(ModuleName module, InterfaceType type) override;

  void Observe(std::function<void(IModule&, bool inited)> observer);

  [[nodiscard]] size_t GetModuleCount() const;

  [[nodiscard]] Result<void> ConnectCore();

  void UnloadToCore(const std::function<void()>& stopped = {});

  void RemoveUnloaded();

  [[nodiscard]] Result<void> Connect();

  [[nodiscard]] Result<void> Init(bool pre_init = true);

  void Shutdown();

  void Disconnect();

  IInterface* Find(std::string_view name, u32 version) override;

  std::vector<IInterface*> FindAll(std::string_view name, u32 version) override;

  using IInterfaceFactory::FindAll;

 private:
  struct State;

  std::unique_ptr<State> state_;
};

}  // namespace rex
