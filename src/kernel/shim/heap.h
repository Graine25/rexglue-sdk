/**
 * @file        kernel/shim/heap.h
 * @brief       Heap behind the shim Rtl heap routines
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <memory>
#include <mutex>
#include <vector>

#include <rex/platform.h>
#include <rex/kernel/guest_allocator.h>
#include <rex/types.h>

namespace rex::kernel {
class GuestAddressSpace;
}  // namespace rex::kernel

namespace rex::kernel::shim {

class GuestHeap {
 public:
  bool Init(u32 heap_size_bytes, rex::kernel::GuestAddressSpace* memory);

  void Shutdown();

  u32 Alloc(u32 size, bool zero = false);

  void Free(u32 guest_addr);

  u32 GetSize(u32 guest_addr);

  u32 Realloc(u32 guest_addr, u32 new_size, bool zero_new = false);

 private:
  mutable std::mutex mutex_;
  std::vector<std::unique_ptr<rex::kernel::GuestAllocator>> segments_;
  u8* membase_ = nullptr;
  u32 initial_segment_size_ = 0;
  rex::kernel::GuestAddressSpace* memory_ = nullptr;

  void* GuestToHost(u32 guest_addr) const;
  u32 HostToGuest(void* host_ptr) const;
  bool AllocateSegmentLocked(u32 segment_size_bytes);
  u32 AllocLocked(u32 size, bool zero = false);
  rex::kernel::GuestAllocator* FindSegmentByGuestLocked(u32 guest_addr);
  rex::kernel::GuestAllocator::AllocatorStats GetStatsLocked() const;
};

bool InitHeap(u32 heap_size_mb, rex::kernel::GuestAddressSpace* memory);

void ShutdownHeap();

}  // namespace rex::kernel::shim
