/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include <rex/memory.h>
#include <rex/platform/lock_order.h>
#include <rex/guest.h>
#include <rex/types.h>
#include <rex/utility.h>
#include "gpu/xenos/xenos_export.h"

namespace rex::gpu {

class REX_GPU_XENOS_API SharedMemory : public rex::NonCopyable, public IPhysicalWriteListener {
 public:
  static constexpr u32 kBufferSizeLog2 = 29;
  static constexpr u32 kBufferSize = 1 << kBufferSizeLog2;

  virtual ~SharedMemory();
  virtual void ClearCache();
  void SetSystemPageFlagsValidWithGPUDataWritten();
  void InvalidateAllPages();

  using GlobalWatchCallback = void (*)(void* context, u32 address_first, u32 address_last,
                                       bool invalidated_by_gpu);
  using GlobalWatchHandle = void*;
  GlobalWatchHandle RegisterGlobalWatch(GlobalWatchCallback callback, void* callback_context);
  void UnregisterGlobalWatch(GlobalWatchHandle handle);
  using WatchCallback = void (*)(void* context, void* data, u64 argument, bool invalidated_by_gpu);
  using WatchHandle = void*;
  WatchHandle WatchMemoryRange(const ScopeGuard& lock, u32 start, u32 length,
                               WatchCallback callback, void* callback_context, void* callback_data,
                               u64 callback_argument);

  ScopeGuard AcquireLock() const { return write_watch_.LockWriteWatches(); }
  void UnwatchMemoryRange(const ScopeGuard& lock, WatchHandle handle);

  bool RequestRanges(const std::pair<u32, u32>* ranges, size_t count);
  bool RequestRange(u32 start, u32 length);

  PhysicalRange OnPhysicalWrite(PhysicalRange range, bool exact_range) override;

  void SetExactWriteInvalidation(bool exact);

  u64 GetInvalidationGeneration() const {
    return invalidation_generation_.load(std::memory_order_acquire);
  }

  void RangeWrittenByGPU(u32 start, u32 length);

  void RangeWrittenByCommandProcessor(u32 start, u32 length);

  void ApplyCommandProcessorWrites();

  bool IsRangeValid(const ScopeGuard& lock, u32 start, u32 length) const;

  bool MayRangeDifferFromGuestMemory(u32 start, u32 length) const;

 protected:
  SharedMemory(IPhysicalMemory& memory, IPhysicalWriteWatch& watch);
  void InitializeCommon();
  void InitializeSparseHostGPUMemory(u32 granularity_log2);
  void ShutdownCommon();

  static constexpr u32 kHostGPUMemoryOptimalSparseAllocationLog2 = 22;
  static_assert(kHostGPUMemoryOptimalSparseAllocationLog2 <= kBufferSizeLog2);

  IPhysicalMemory& GetMemory() const { return physical_memory_; }

  u32 GetPageSizeLog2() const { return page_size_log2_; }

  u32 GetHostGPUMemorySparseGranularityLog2() const {
    return host_gpu_memory_sparse_granularity_log2_;
  }

  virtual bool AllocateSparseHostGPUMemoryRange(u32 offset_allocations, u32 length_allocations);

  void MarkRangeValid(u32 start, u32 length, bool written_by_gpu);

  virtual bool UploadRanges(const std::vector<std::pair<u32, u32>>& upload_page_ranges) = 0;

 private:
  IPhysicalMemory& physical_memory_;
  IPhysicalWriteWatch& write_watch_;

  u32 page_size_log2_;

  bool AllocateHostGPUMemory(u32 start, u32 length);

  bool AreAllPagesValidUnlocked(u32 start, u32 length);
  bool IsAnyPageValidUnlocked(u32 page_first, u32 page_last);

  bool UploadMergedRanges(const std::pair<u32, u32>* merged, size_t merged_count);
  u32 host_gpu_memory_sparse_granularity_log2_ = UINT32_MAX;
  std::vector<u64> host_gpu_memory_sparse_allocated_;
  u32 host_gpu_memory_sparse_allocations_ = 0;
  u32 host_gpu_memory_sparse_used_bytes_ = 0;

  ScopeGuard write_listener_;
  bool write_listener_registered_ = false;
  bool exact_write_invalidation_ = false;
  std::atomic<u64> invalidation_generation_{0};

  std::vector<std::pair<u32, u32>> upload_ranges_;
  std::vector<std::pair<u32, u32>> merged_ranges_;

  static constexpr size_t kMaxCommandProcessorWrites = 64;
  std::vector<std::pair<u32, u32>> command_processor_writes_;

  std::vector<u64> system_page_flags_valid_;
  std::vector<u64> system_page_flags_valid_and_gpu_written_;
  u32 num_system_page_flags_ = 0;

  struct GlobalWatch {
    GlobalWatchCallback callback;
    void* callback_context;
  };
  std::vector<std::unique_ptr<GlobalWatch>> global_watches_;
  struct WatchNode;
  struct WatchRange {
    union {
      struct {
        WatchCallback callback;
        void* callback_context;
        void* callback_data;
        u64 callback_argument;
        WatchNode* node_first;
        u32 page_first;
        u32 page_last;
      };
      WatchRange* next_free;
    };
  };
  struct WatchNode {
    union {
      struct {
        WatchRange* range;
        WatchNode* range_node_next;
        WatchNode* bucket_node_previous;
        WatchNode* bucket_node_next;
      };
      WatchNode* next_free;
    };
  };
  static constexpr u32 kWatchBucketSizeLog2 = 22;
  static constexpr u32 kWatchBucketCount = 1 << (kBufferSizeLog2 - kWatchBucketSizeLog2);
  WatchNode* watch_buckets_[kWatchBucketCount] = {};
  static constexpr u32 kWatchRangePoolSize = 8192;
  static constexpr u32 kWatchNodePoolSize = 8192;
  static constexpr u32 kMinPagesLimitingWidening = 16;
  std::vector<std::unique_ptr<WatchRange[]>> watch_range_pools_;
  std::vector<std::unique_ptr<WatchNode[]>> watch_node_pools_;
  u32 watch_range_current_pool_allocated_ = 0;
  u32 watch_node_current_pool_allocated_ = 0;
  WatchRange* watch_range_first_free_ = nullptr;
  WatchNode* watch_node_first_free_ = nullptr;
  void FireWatches(u32 page_first, u32 page_last, bool invalidated_by_gpu);
  void FireWatchesLocked(u32 page_first, u32 page_last, bool invalidated_by_gpu);
  void UnlinkWatchRange(WatchRange* range);
};

}  // namespace rex::gpu
