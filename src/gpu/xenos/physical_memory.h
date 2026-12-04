/**
 * @file        gpu/xenos/physical_memory.h
 * @brief       Pointer access to guest physical memory
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <bit>

#include <rex/guest.h>
#include <rex/logging/log_category.h>
#include <rex/types.h>

namespace rex::gpu {

/** Guest physical addresses mirror every 512 MB. */
inline constexpr u32 kPhysicalAddressMask = 0x1FFFFFFF;

/**
 * Returns guest physical memory to read in place, or null when the range runs past physical memory.
 *
 * @param address The guest physical address, mirrored every 512 MB.
 * @param length The bytes the caller reads.
 */
template <typename T = u8>
const T* GetPhysicalForRead(IPhysicalMemory& memory, u32 address, u32 length) {
  auto span = memory.GetReadOnlyPhysicalSpan({address & kPhysicalAddressMask, length});
  return span ? reinterpret_cast<const T*>(span->data()) : nullptr;
}

/**
 * Returns guest physical memory to read in place up to its end, for readers that decode their own
 * length, or null when the span is unavailable.
 *
 * @param address The guest physical address, mirrored every 512 MB.
 */
template <typename T = u8>
const T* GetPhysicalToEndForRead(IPhysicalMemory& memory, u32 address) {
  const u32 masked = address & kPhysicalAddressMask;
  return GetPhysicalForRead<T>(memory, masked, kPhysicalAddressMask + 1 - masked);
}

/**
 * Returns guest physical memory to write in place, or null when the range runs past physical
 * memory.
 *
 * @param address The guest physical address, mirrored every 512 MB.
 * @param length The bytes the caller writes.
 */
template <typename T = u8>
T* GetPhysicalForWrite(IPhysicalMemory& memory, u32 address, u32 length) {
  auto span = memory.GetWritablePhysicalSpan({address & kPhysicalAddressMask, length});
  return span ? reinterpret_cast<T*>(span->data()) : nullptr;
}

/**
 * Returns a host pointer for writing guest physical memory from an address to the end of physical
 * memory, for code that writes a length it only knows later.
 *
 * @param memory The guest physical memory.
 * @param address The physical address, masked to the physical range.
 * @return The pointer, or null when the address is not mapped.
 */
template <typename T = u8>
T* GetPhysicalToEndForWrite(IPhysicalMemory& memory, u32 address) {
  const u32 masked = address & kPhysicalAddressMask;
  return GetPhysicalForWrite<T>(memory, masked, kPhysicalAddressMask + 1 - masked);
}

/**
 * Stores a value for the guest to read with release ordering, so the guest sees everything the GPU
 * wrote before it. The value is in host order and lands in guest (big-endian) order, as a fence
 * write back does.
 */
inline void StoreReleaseHost(IPhysicalMemory& memory, u32 address, u32 value) {
  const u32 physical = address & kPhysicalAddressMask;
  if (auto stored = memory.StoreRelease32(physical, value); !stored) {
    static log::OncePerKey<1> store_failed_once;
    REXGPU_WARN_ONCE(store_failed_once, 0, "GPU: Store to physical {:08X} failed, {}", physical,
                     stored.error().message);
  }
}

/** Stores the bytes of a value already in guest order with release ordering. */
inline void StoreRelease(IPhysicalMemory& memory, u32 address, u32 value) {
  StoreReleaseHost(memory, address, std::byteswap(value));
}

/** Loads the bytes of a guest value with acquire ordering, 0 when the address is not mapped. */
inline u32 LoadAcquire(IPhysicalMemory& memory, u32 address) {
  auto value = memory.LoadAcquire32(address & kPhysicalAddressMask);
  return value ? std::byteswap(*value) : 0;
}

}  // namespace rex::gpu
