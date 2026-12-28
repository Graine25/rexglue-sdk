/**
 * @file        kernel/argument_check.h
 * @brief       Macros for the bodies of kernel exports
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <rex/ppc/hook.h>

#define REX_KERNEL_REQUIRE_NONNULL(PTR)             \
  if (!(PTR)) {                                     \
    return rex::kernel::X_STATUS_INVALID_PARAMETER; \
  }

#define REX_EXPORT_NO_STOP_CHECK(name, function)            \
  extern "C" REX_DETAIL_ENTRY_EXPORT REX_FUNC(name) {       \
    rex::ppc::GuestToHostThunk<function, false>(ctx, base); \
  }
