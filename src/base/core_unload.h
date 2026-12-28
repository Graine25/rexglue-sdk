/**
 * @file        base/core_unload.h
 * @brief       Lets a module end its work before the modules stop
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <functional>

#include <rex/module.h>

namespace rex {

REX_DECLARE_PRIVATE_INTERFACE(ICoreUnload, 3)
  virtual void OnModulesStop(bool reload) = 0;

  virtual bool IsTitleLoaded() const = 0;

  virtual bool IsTitleChanging() const = 0;

  virtual void SetTitleEndHandler(std::function<void()> handler) = 0;
};

}  // namespace rex
