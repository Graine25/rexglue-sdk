/**
 * @file        gpu/xenos/host/vulkan/vulkan_profile_zones.h
 * @brief       GPU zones of a Vulkan queue in the Tracy profiler.
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include "gpu/xenos/host/gpu_profile_zones.h"

#ifdef REXGLUE_ENABLE_PROFILING

#include <optional>
#include <span>

#include <rex/types.h>
#include "gpu/xenos/host/vulkan/vulkan_device.h"

namespace rex::gpu::vulkan {

class VulkanProfileTimestamps {
 public:
  using CommandList = VkCommandBuffer;
  static constexpr auto kContextType = tracy::GpuContextType::Vulkan;

  bool Initialize(u32 query_count, const VulkanDevice* device) {
    device_ = device;
    valid_bits_ =
        device->GetQueueFamilies()[device->GetQueueFamilyGraphicsCompute()].timestamp_valid_bits;
    if (valid_bits_ == 0 || !(device->GetProperties().timestampPeriod > 0.0f)) {
      return false;
    }
    VkQueryPoolCreateInfo pool_info = {};
    pool_info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    pool_info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    pool_info.queryCount = query_count;
    if (device->GetFunctions().vkCreateQueryPool(device->GetDevice(), &pool_info, nullptr,
                                                 &pool_) != VK_SUCCESS) {
      pool_ = VK_NULL_HANDLE;
      return false;
    }
    return true;
  }

  void Shutdown() {
    if (pool_ != VK_NULL_HANDLE) {
      device_->GetFunctions().vkDestroyQueryPool(device_->GetDevice(), pool_, nullptr);
      pool_ = VK_NULL_HANDLE;
    }
  }

  f64 GetNsPerTick() const { return device_->GetProperties().timestampPeriod; }

  u32 GetValidBits() const { return valid_bits_; }

  std::optional<u64> ReadClock() const {
    const auto get_timestamps = device_->GetFunctions().vkGetCalibratedTimestampsEXT;
    if (!get_timestamps) {
      return std::nullopt;
    }
    VkCalibratedTimestampInfoEXT info = {};
    info.sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_EXT;
    info.timeDomain = VK_TIME_DOMAIN_DEVICE_EXT;
    u64 ticks = 0;
    u64 deviation = 0;
    if (get_timestamps(device_->GetDevice(), 1, &info, &ticks, &deviation) != VK_SUCCESS) {
      return std::nullopt;
    }
    return ticks;
  }

  void Reset(CommandList list, u32 first, u32 count) const {
    device_->GetFunctions().vkCmdResetQueryPool(list, pool_, first, count);
  }

  void Write(CommandList list, u32 query) const {
    device_->GetFunctions().vkCmdWriteTimestamp(list, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool_,
                                                query);
  }

  static void Resolve(CommandList, u32, u32) {}

  bool Read(u32 first, std::span<u64> ticks) const {
    return device_->GetFunctions().vkGetQueryPoolResults(
               device_->GetDevice(), pool_, first, static_cast<u32>(ticks.size()),
               ticks.size_bytes(), ticks.data(), sizeof(u64), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS;
  }

 private:
  const VulkanDevice* device_ = nullptr;
  VkQueryPool pool_ = VK_NULL_HANDLE;
  u32 valid_bits_ = 0;
};

using VulkanProfileZones = GPUProfileZones<VulkanProfileTimestamps>;

}  // namespace rex::gpu::vulkan

#endif