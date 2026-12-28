/**
 * @file        kernel/kernel_control.h
 * @brief       Settings the app passes to the kernel module
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <rex/module.h>

namespace rex::kernel {

REX_DECLARE_PRIVATE_INTERFACE(IKernelControl, 2)
  virtual void SetControls(IInterfaceFactory& controls) = 0;
};

}  // namespace rex::kernel
