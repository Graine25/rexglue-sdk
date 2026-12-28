/**
 * @file        tests/object_app.h
 * @brief       An app base for tests that link the module object libraries
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include <rex/module.h>

namespace rex::test {

#ifdef REX_TEST_REAL_MODULES

template <typename Base>
class ObjectApp : public Base {
 public:
  using Base::Base;
};

#else

class ObjectModules {
 public:
  ObjectModules();
  ~ObjectModules();

  std::vector<IModule*> GetAll();

  static std::vector<IModule*> GetCore();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

template <typename Base>
class ObjectApp : private ObjectModules, public Base {
 public:
  using Base::Base;

 protected:
  void OnModules(std::vector<ModuleName>& modules) override {
    Base::OnModules(modules);
    registered_.clear();
    for (IModule* module : GetAll()) {
      if (std::ranges::find(modules, module->GetName()) != modules.end()) {
        registered_.push_back(module);
      }
    }
    std::erase_if(modules, [](const ModuleName& name) { return name != modules::kGraphics; });
  }

  void OnRegisterCoreModules(std::vector<IModule*>& modules) override {
    Base::OnRegisterCoreModules(modules);
    const std::vector<IModule*> core = GetCore();
    modules.insert(modules.end(), core.begin(), core.end());
  }

  void OnRegisterModules(std::vector<IModule*>& modules) override {
    Base::OnRegisterModules(modules);
    modules.insert(modules.end(), registered_.begin(), registered_.end());
  }

 private:
  std::vector<IModule*> registered_;
};

#endif

}  // namespace rex::test
