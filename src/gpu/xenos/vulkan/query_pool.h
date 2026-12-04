/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#pragma once

#include <cstdint>
#include <vector>

#include "gpu/xenos/command_processor.h"
#include "gpu/xenos/host/vulkan/api.h"

namespace rex {
namespace gpu {
namespace vulkan {
class VulkanDevice;
}  // namespace vulkan
}  // namespace gpu

namespace gpu::vulkan {

class DeferredCommandBuffer;

// Vulkan occlusion query pool for ZPD reports and VIZ surveys. Queries live in
// VkQueryPool, results are copied to a persistent buffer via
// vkCmdCopyQueryPoolResults.
// vkCmdBeginQuery is only valid inside a render pass, queries get deferred
// when no pass is open and segments split at pass boundaries.
//
// Requires VK_EXT_host_query_reset (1.2 core) so slots can be reset on the
// CPU at release time, no paired vkCmdEndQuery needed.
//
// VK_QUERY_RESULT_WAIT_BIT in the copy removes the need for a separate
// availability check. Transfer barrier before InvalidateReadback covers non-
// coherent memory.
class VulkanQueryPool {
 public:
  VulkanQueryPool() = default;
  VulkanQueryPool(const VulkanQueryPool&) = delete;
  VulkanQueryPool& operator=(const VulkanQueryPool&) = delete;
  ~VulkanQueryPool() { Shutdown(); }

  bool EnsureInitialized(const vulkan::VulkanDevice* vulkan_device, u32 requested_capacity,
                         bool can_recreate, bool initialize_counter = false);
  void Shutdown();

  bool fbo_initialized() const {
    return query_pool_ != VK_NULL_HANDLE && readback_buffer_ != VK_NULL_HANDLE &&
           readback_mapping_ != nullptr && capacity_ != 0;
  }

  bool counter_initialized() const {
    return counter_buffer_ != VK_NULL_HANDLE && counter_memory_ != VK_NULL_HANDLE &&
           counter_readback_buffer_ != VK_NULL_HANDLE && counter_readback_mapping_ != nullptr &&
           capacity_ != 0;
  }

  u32 capacity() const { return capacity_; }

  VkQueryPool query_pool() const { return query_pool_; }

  bool has_pending_resolve_batch() const {
    return !resolve_batch_indices_.empty() || !counter_resolve_batch_indices_.empty();
  }

  VkBuffer counter_buffer() const { return counter_buffer_; }

  bool has_free_indices() const {
    return !free_indices_.empty() || !counter_dirty_indices_.empty();
  }

  bool AcquireQueryIndex(u32& query_index, u32& query_generation);
  void ReleaseQueryIndex(u32 query_index, u32 query_generation);
  bool GenerationMatches(u32 query_index, u32 query_generation) const;

  // ZPD needs precise sample counts, VIZ just needs a binary result.
  void BeginQuery(DeferredCommandBuffer& deferred_command_buffer, u32 query_index,
                  bool precise) const;
  void EndQuery(DeferredCommandBuffer& deferred_command_buffer, u32 query_index) const;
  void QueueQueryResolve(u32 query_index, bool counter = false);
  bool has_dirty_counters() const { return !counter_dirty_indices_.empty(); }
  bool IsCounterDirty(u32 query_index) const {
    return query_index < counter_dirty_.size() && counter_dirty_[query_index] != 0;
  }
  // Clears one acquired slot. Must be recorded outside a render pass.
  void ClearCounter(DeferredCommandBuffer& deferred_command_buffer, u32 query_index);
  // Clears every dirty free slot with as few fills as possible. Must be
  // recorded outside a render pass.
  void FlushCounterClears(DeferredCommandBuffer& deferred_command_buffer);
  void RecordResolveBatch(VkCommandBuffer command_buffer);

  void InvalidateReadback();

  XenosZPDReport GetQueryReadbackValue(u32 query_index, bool counter, bool hybrid) const;

 private:
  const vulkan::VulkanDevice* vulkan_device_ = nullptr;

  VkQueryPool query_pool_ = VK_NULL_HANDLE;

  VkBuffer readback_buffer_ = VK_NULL_HANDLE;
  VkDeviceMemory readback_memory_ = VK_NULL_HANDLE;
  u64* readback_mapping_ = nullptr;
  // If not HOST_COHERENT, call InvalidateReadback before reading.
  bool readback_is_coherent_ = true;

  VkBuffer counter_buffer_ = VK_NULL_HANDLE;
  VkDeviceMemory counter_memory_ = VK_NULL_HANDLE;

  VkBuffer counter_readback_buffer_ = VK_NULL_HANDLE;
  VkDeviceMemory counter_readback_memory_ = VK_NULL_HANDLE;
  u32* counter_readback_mapping_ = nullptr;
  bool counter_readback_is_coherent_ = true;
  // Slots that still hold counts from a previous occupant. Free dirty slots
  // are listed here rather than in free_indices_.
  std::vector<u8> counter_dirty_;
  std::vector<u32> counter_dirty_indices_;

  u32 capacity_ = 0;
  std::vector<u32> free_indices_;

  // Bumped on each acquire so stale copies from recycled slots get dropped.
  std::vector<u32> index_generations_;

  std::vector<u32> resolve_batch_indices_;
  std::vector<u32> counter_resolve_batch_indices_;
  // Reusable scratch for coalesced contiguous ranges during flush.
  std::vector<ResolveRange> resolve_batch_ranges_;
  // Reusable scratch for counter resolve barriers and copy regions.
  std::vector<VkBufferMemoryBarrier> counter_resolve_barrier_scratch_;
  std::vector<VkBufferCopy> counter_resolve_copy_scratch_;
};

}  // namespace gpu::vulkan
}  // namespace rex
