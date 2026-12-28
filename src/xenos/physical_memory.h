/**
 * @file        xenos/physical_memory.h
 * @brief       Pointer access to guest physical memory
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <rex/guest.h>
#include <rex/types.h>

namespace rex::gpu {

inline constexpr u32 kPhysicalAddressMask = 0x1FFFFFFF;

inline constexpr u32 kPhysicalAddressDwordsMask = kPhysicalAddressMask >> 2;

constexpr u32 ToPhysicalAddress(u32 address) {
  return address & kPhysicalAddressMask;
}

constexpr u32 ToPhysicalAddressDwords(u32 address_dwords) {
  return address_dwords & kPhysicalAddressDwordsMask;
}

template <typename T = u8>
const T* GetPhysicalForRead(IPhysicalMemory& memory, u32 address, u32 length) {
  auto span = memory.GetReadOnlyPhysicalSpan({address & kPhysicalAddressMask, length});
  return span ? reinterpret_cast<const T*>(span->data()) : nullptr;
}

template <typename T = u8>
const T* GetPhysicalToEndForRead(IPhysicalMemory& memory, u32 address) {
  const u32 masked = address & kPhysicalAddressMask;
  return GetPhysicalForRead<T>(memory, masked, kPhysicalAddressMask + 1 - masked);
}

template <typename T = u8>
T* GetPhysicalForWrite(IPhysicalMemory& memory, u32 address, u32 length) {
  auto span = memory.GetWritablePhysicalSpan({address & kPhysicalAddressMask, length});
  return span ? reinterpret_cast<T*>(span->data()) : nullptr;
}

template <typename T = u8>
T* GetPhysicalForWriteback(IPhysicalMemory& memory, IPhysicalWriteListener* listener, u32 address,
                           u32 length) {
  T* data = GetPhysicalForWrite<T>(memory, address, length);
  if (data && length && listener) {
    listener->OnPhysicalWrite({address & kPhysicalAddressMask, length}, true);
  }
  return data;
}

}  // namespace rex::gpu
