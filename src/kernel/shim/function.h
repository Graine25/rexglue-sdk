/**
 * @file        kernel/shim/function.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <rex/ppc/hook.h>
#include <rex/kernel/shim.h>

#define REX_SHIM_FN(NAME, RET, ...)                                          \
  static_assert(::rex::kernel::shim::IsRegistered(#NAME),                    \
                "REX_SHIM_FN(" #NAME "): name is not in the shim registry"); \
  static RET NAME##_shim(__VA_ARGS__);                                       \
  REX_HOOK(rexshim_##NAME, NAME##_shim)                                      \
  static RET NAME##_shim(__VA_ARGS__)

#define REX_SHIM_FN_RAW(NAME)                                                    \
  static_assert(::rex::kernel::shim::IsRegistered(#NAME),                        \
                "REX_SHIM_FN_RAW(" #NAME "): name is not in the shim registry"); \
  REX_HOOK_RAW(rexshim_##NAME)
