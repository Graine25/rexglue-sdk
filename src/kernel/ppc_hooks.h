/**
 * @file        kernel/ppc_hooks.h
 * @brief       Registration of the kernel calls the PPC runtime makes
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <rex/platform.h>

namespace rex::kernel {

void RegisterPPCHooks();

void UnregisterPPCHooks();

class ScopedPPCHookRegistration {
 public:
  ScopedPPCHookRegistration() { RegisterPPCHooks(); }
  ~ScopedPPCHookRegistration() { UnregisterPPCHooks(); }
  ScopedPPCHookRegistration(const ScopedPPCHookRegistration&) = delete;
  ScopedPPCHookRegistration& operator=(const ScopedPPCHookRegistration&) = delete;
};

}  // namespace rex::kernel
