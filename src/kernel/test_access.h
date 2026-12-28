/**
 * @file        kernel/test_access.h
 * @brief       What cross_module_tests reaches in the loaded rexkernel library (private)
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

class FunctionDispatcher;
class GuestAddressSpace;
class TitleRuntime;

REX_KERNEL_API GuestAddressSpace& GetAddressSpace(TitleRuntime& runtime);

REX_KERNEL_API FunctionDispatcher& GetFunctionDispatcher(TitleRuntime& runtime);

REX_KERNEL_API void StartDPCQueue(TitleRuntime& runtime);

}  // namespace rex::kernel
