/**
 * @file        kernel/kernel_pool.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <array>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <unordered_map>

#include <rex/assert.h>
#include <rex/types.h>
#include <rex/memory.h>

namespace rex::kernel {

class GuestAddressSpace;

struct PoolBlockHeader {
  u8 previous_units;
  u8 units;
  u8 state;
  u8 pad_3;
  be_u32 tag;
};
REX_STATIC_ASSERT_SIZE(PoolBlockHeader, 8);

class KernelPool {
 public:
  explicit KernelPool(GuestAddressSpace& memory);

  [[nodiscard]] bool IsValid() const { return small_pages_ != nullptr; }

  [[nodiscard]] u32 Allocate(u32 size, u32 tag, u32 pool_type);

  bool Free(u32 address);

  [[nodiscard]] bool Owns(u32 address);

 private:
  static constexpr u32 kUnitSize = 32;
  static constexpr u32 kPageUnits = 0x80;
  static constexpr u32 kMaxLookasideUnits = 10;
  static constexpr u32 kLookasideDepth = 2;

  struct Lookaside {
    std::array<u32, kLookasideDepth> blocks{};
    u32 count = 0;
  };

  struct Descriptor {
    bool title = false;
    std::array<u32, kPageUnits + 1> head{};
    std::array<u32, kPageUnits + 1> tail{};
    std::array<Lookaside, kMaxLookasideUnits + 1> lookaside;
  };

  struct LargeBlock {
    u8 descriptor;
    u32 size;
  };

  [[nodiscard]] PoolBlockHeader* Header(u32 block) const;
  [[nodiscard]] u32 NextBlock(u32 block) const;
  void ZeroLinks(u32 block) const;
  void SetNextPrevious(u32 block, u32 page, u32 units);
  void Insert(Descriptor& descriptor, u32 block, bool at_tail);
  void Remove(Descriptor& descriptor, u32 block);
  [[nodiscard]] u32 AllocateSmall(Descriptor& descriptor, u32 index, u32 units, u32 tag);
  [[nodiscard]] u32 AllocateLarge(Descriptor& descriptor, u32 index, u32 size);
  void FreeSmall(Descriptor& descriptor, u32 block, u32 page);

  GuestAddressSpace& memory_;
  std::mutex mutex_;
  std::array<Descriptor, 2> descriptors_;
  std::unique_ptr<u8[], decltype(&std::free)> small_pages_;
  std::unordered_map<u32, LargeBlock> large_blocks_;
};

}  // namespace rex::kernel
