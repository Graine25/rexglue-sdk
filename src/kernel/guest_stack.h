/**
 * @file        kernel/guest_stack.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <rex/platform.h>
#include <rex/result.h>
#include <rex/types.h>

namespace rex::kernel {

class GuestAddressSpace;

inline constexpr u32 kGuestStackPageSize = 64 * 1024;

inline constexpr u32 kMinimumThreadStackSize = 16 * 1024;

inline constexpr u32 kMinimumFiberStackSize = 12 * 1024;

inline constexpr u32 kDefaultGuestStackSize = 64 * 1024;

struct GuestStack {
  u32 alloc_base = 0;
  u32 limit = 0;
  u32 base = 0;
};

[[nodiscard]] u32 ResolveGuestStackSize(u32 requested, u32 guest_default, u32 minimum);

[[nodiscard]] u32 ResolveTLSSlotCount(u32 xex_slot_count);

[[nodiscard]] Result<GuestStack> AllocateGuestStack(GuestAddressSpace& memory, u32 size,
                                                    u32 tls_size, bool title_memory);

void FreeGuestStack(GuestAddressSpace& memory, u32 alloc_base);

}  // namespace rex::kernel
