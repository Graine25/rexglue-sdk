/**
 * @file        memory/host.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <array>
#include <cstddef>

#include <rex/platform.h>
#include <rex/types.h>

namespace rex::memory {

/** Subsystem that owns a host allocation. A module defines its own value below kMaxTags. */
enum class Tag : u8 {
  kCore = 0,       /**< Default tag. */
  kThirdParty = 1, /**< Memory requested by libraries that have an allocation hook. */
};

/** The number of tag slots. A tag value at or above it is not valid. */
inline constexpr size_t kMaxTags = 16;

struct TagStats {
  u64 live_bytes = 0;  /**< Bytes allocated and not yet freed. */
  u64 live_count = 0;  /**< Allocations not yet freed. */
  u64 peak_bytes = 0;  /**< Highest live_bytes seen at a sample, see GetHostStats. */
  u64 total_count = 0; /**< Allocations made since the start of the process. */
};

struct HostStats {
  std::array<TagStats, kMaxTags>
      tags{}; /**< Counters indexed by Tag, zero for a slot nothing used. */
  TagStats total;
};

/**
 * Allocates host memory under the tag of the calling thread. Works before main and after Shutdown.
 *
 * @param size The size in bytes, 0 returns a unique block.
 * @param align The alignment in bytes, a power of 2, 0 for the default alignment of 16.
 * @return The block, or null when the system is out of memory or the alignment is not valid.
 */
REX_API void* HostAlloc(size_t size, size_t align = 0) noexcept;

/**
 * Frees a block made by HostAlloc.
 *
 * @param ptr The block, null does nothing.
 * @param size The size passed to HostAlloc, 0 when unknown.
 * @param align The alignment passed to HostAlloc, 0 when unknown.
 */
REX_API void HostFree(void* ptr, size_t size = 0, size_t align = 0) noexcept;

/**
 * Returns the requested size of a block made by HostAlloc.
 *
 * @param ptr The block, not null.
 */
REX_API size_t HostSize(const void* ptr) noexcept;

/**
 * Returns a snapshot of the counters, not atomic across tags. Each thread counts into its own
 * shard, so live_bytes and live_count are sums that can lag a block in flight by a few operations.
 * peak_bytes is the highest live_bytes seen at a sample. A sample runs in every call to this
 * function and in every 4096th allocation of a thread under one tag, so a short peak between
 * samples is not reported.
 */
REX_API HostStats GetHostStats() noexcept;

/**
 * Sets how many call stack frames the profiler keeps per allocation. No effect without profiling.
 *
 * @param depth The frame count, clamped to 0 through 32, 0 for none.
 */
REX_API void SetAllocStackDepth(i32 depth) noexcept;

/** Returns how many call stack frames the profiler keeps per allocation, 0 for none. */
[[nodiscard]] REX_API i32 GetAllocStackDepth() noexcept;

/** Returns the tag of the calling thread. New allocations on this thread receive it. */
REX_API Tag GetThreadTag() noexcept;

/**
 * @return The name, a string with static storage, or "Invalid" for a slot no module has named.
 */
REX_API const char* GetTagName(Tag tag) noexcept;

/**
 * Names a tag for the profiler and diagnostics. Works before main.
 *
 * @param tag The tag, below kMaxTags. A larger value does nothing.
 * @param name The name, shorter than 32 characters. The allocator copies it.
 */
REX_API void SetTagName(Tag tag, const char* name) noexcept;

/** Sets the tag of the calling thread for the lifetime of the object. Scopes nest. */
class REX_API TagScope {
 public:
  /**
   * Sets the tag of the calling thread.
   *
   * @param tag The tag that new allocations on this thread receive.
   */
  explicit TagScope(Tag tag) noexcept;

  /** Restores the tag that was set before this scope. */
  ~TagScope();

  TagScope(const TagScope&) = delete;
  TagScope& operator=(const TagScope&) = delete;

 private:
  Tag previous_;
};

namespace detail {

enum class BlockError : u8 {
  kForeignPointer,
  kTypeMismatch,
  kSizeMismatch,
};

using BlockErrorHandler = void (*)(BlockError error, const void* ptr);

REX_API BlockErrorHandler SetBlockErrorHandler(BlockErrorHandler handler) noexcept;

REX_API void FailNextAllocations(u32 count) noexcept;

enum class AllocType : u8 {
  kScalar,
  kArray,
  kRaw,
};

REX_API void* NewBlock(size_t size, size_t align, AllocType type, bool can_throw);

REX_API void DeleteBlock(void* ptr, size_t size, AllocType type) noexcept;

}  // namespace detail

}  // namespace rex::memory
