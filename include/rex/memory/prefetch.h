/**
 * @file        memory/prefetch.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 *
 * @remarks     Derived from Xenia's xenia/base/memory.h (Ben Vanik, 2020).
 */

#pragma once

#include <cstddef>

#include <rex/platform.h>

#if REX_ARCH_AMD64
#include <immintrin.h>
#endif  // REX_ARCH_AMD64

/**
 * Software cache control: prefetches and the fences that order non-temporal stores.
 *
 * Hardware prefetchers predict regular access patterns well, so these only pay off for accesses
 * that follow no pattern, or streams that cross pages, which hardware prefetchers often do not
 * follow. A software prefetch of one line does not start a hardware stream, so prefetch every
 * line the code is about to read.
 */
namespace rex::swcache {

/** Cache line size of the host CPU, for prefetching ranges. */
inline constexpr size_t kHostCacheLineSize = 64;

/** Prefetches a line for writing. */
REX_FORCEINLINE void PrefetchW(const void* address) {
  __builtin_prefetch(address, 1, 0);
}

/** Prefetches a line that will be read once, keeping it out of the outer cache levels. */
REX_FORCEINLINE void PrefetchNTA(const void* address) {
  __builtin_prefetch(address, 0, 0);
}

/** Prefetches a line into the last level cache. */
REX_FORCEINLINE void PrefetchL3(const void* address) {
  __builtin_prefetch(address, 0, 1);
}

/** Prefetches a line into the L2 cache. */
REX_FORCEINLINE void PrefetchL2(const void* address) {
  __builtin_prefetch(address, 0, 2);
}

/** Prefetches a line into the L1 data cache. */
REX_FORCEINLINE void PrefetchL1(const void* address) {
  __builtin_prefetch(address, 0, 3);
}

/** Where a prefetch puts the line. */
enum class PrefetchTag { Write, Nontemporal, Level3, Level2, Level1 };

/** Prefetches a line as the tag selects. */
template <PrefetchTag tag>
REX_FORCEINLINE void Prefetch(const void* address) {
  if constexpr (tag == PrefetchTag::Write) {
    PrefetchW(address);
  } else if constexpr (tag == PrefetchTag::Nontemporal) {
    PrefetchNTA(address);
  } else if constexpr (tag == PrefetchTag::Level3) {
    PrefetchL3(address);
  } else if constexpr (tag == PrefetchTag::Level2) {
    PrefetchL2(address);
  } else {
    PrefetchL1(address);
  }
}

/** Orders earlier non-temporal stores before later stores. */
REX_FORCEINLINE void WriteFence() {
#if REX_ARCH_AMD64
  _mm_sfence();
#endif  // REX_ARCH_AMD64
}

/** Orders earlier non-temporal loads before later loads. */
REX_FORCEINLINE void ReadFence() {
#if REX_ARCH_AMD64
  _mm_lfence();
#endif  // REX_ARCH_AMD64
}

/** Orders earlier non-temporal loads and stores before later ones. */
REX_FORCEINLINE void ReadWriteFence() {
#if REX_ARCH_AMD64
  _mm_mfence();
#endif  // REX_ARCH_AMD64
}

}  // namespace rex::swcache
