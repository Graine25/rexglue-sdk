/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#pragma once

#include <cstdint>
#include <vector>

#include "gpu/xenos/host/vulkan/vulkan_device.h"

namespace rex {
namespace gpu {
namespace vulkan {

// A chain of descriptor pools that rotates based on submission index,
// avoiding mid-frame GPU stalls when pools are exhausted.
// Similar to D3D12DescriptorHeapPool but for Vulkan's descriptor model.
class VulkanDescriptorPoolChain {
 public:
  VulkanDescriptorPoolChain(const VulkanDevice* device, VkDescriptorPoolCreateFlags flags,
                            u32 max_sets_per_pool, const VkDescriptorPoolSize* pool_sizes,
                            u32 pool_size_count, VkDescriptorSetLayout set_layout);
  ~VulkanDescriptorPoolChain();

  // Reclaim pools that have been fully processed by the GPU.
  // Call this when submissions complete (e.g., after fence signaled).
  void Reclaim(u64 completed_submission_index);

  // Clear all pools. Must only be called when GPU is idle.
  void ClearCache();

  // Allocate a descriptor set from the chain.
  // Returns VK_NULL_HANDLE on failure.
  // The submission_index should be the current frame/submission being built.
  VkDescriptorSet Allocate(u64 submission_index);

  // Mark current pool as submitted and ready for reclaim after GPU completes.
  // Call this when submitting a command buffer.
  void EndSubmission(u64 submission_index);

 private:
  struct Pool {
    VkDescriptorPool pool;
    u64 last_submission_index;
    u32 allocated_sets;
    Pool* next;
  };

  Pool* CreatePool();
  void DestroyPool(Pool* pool);

  const VulkanDevice* device_;
  VkDescriptorPoolCreateFlags flags_;
  u32 max_sets_per_pool_;
  std::vector<VkDescriptorPoolSize> pool_sizes_;
  VkDescriptorSetLayout set_layout_;

  // Pools with free space, first is current.
  Pool* writable_first_ = nullptr;
  Pool* writable_last_ = nullptr;

  // Pools waiting for GPU to finish.
  Pool* submitted_first_ = nullptr;
  Pool* submitted_last_ = nullptr;
};

}  // namespace vulkan
}  // namespace gpu
}  // namespace rex
