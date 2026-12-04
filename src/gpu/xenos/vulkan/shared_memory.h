/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#pragma once

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

#include "gpu/xenos/shared_memory.h"

#include <rex/memory.h>
#include "gpu/xenos/host/vulkan/vulkan_upload_buffer_pool.h"

namespace rex::gpu::vulkan {

class VulkanCommandProcessor;

class VulkanSharedMemory : public SharedMemory {
 public:
  VulkanSharedMemory(VulkanCommandProcessor& command_processor, IPhysicalMemory& memory,
                     IPhysicalWriteWatch& watch, VkPipelineStageFlags guest_shader_pipeline_stages);
  ~VulkanSharedMemory() override;

  bool Initialize();
  void Shutdown(bool from_destructor = false);
  void ClearCache() override;

  void CompletedSubmissionUpdated();
  void EndSubmission();

  enum class Usage {
    // Index buffer, vfetch, compute read, transfer source.
    kRead,
    // Index buffer, vfetch, memexport.
    kGuestDrawReadWrite,
    kComputeWrite,
    kTransferDestination,
  };
  // Inserts a pipeline barrier for the target usage, also ensuring consecutive
  // read-write accesses are ordered with each other.
  void Use(Usage usage, std::pair<u32, u32> written_range = {});

  VkBuffer GetBuffer() const { return buffer_; }

  // A host-imported (guest RAM) copy of the buffer, or VK_NULL_HANDLE if
  // unavailable. Bound instead of buffer() for memexport-touching draws, and
  // the destination of resolve readback, so their output is coherent with the
  // CPU (no clobber) - it aliases guest RAM.
  VkBuffer host_buffer() const { return host_buffer_; }

  // True when the buffer aliases guest RAM directly
  // (VK_EXT_external_memory_host import). Uploads and memexport readback copies
  // are then unnecessary.
  bool is_zero_copy() const { return zero_copy_; }

 protected:
  bool AllocateSparseHostGPUMemoryRange(u32 offset_allocations, u32 length_allocations) override;

  bool UploadRanges(const std::vector<std::pair<u32, u32>>& upload_page_ranges) override;

 private:
  void GetUsageMasks(Usage usage, VkPipelineStageFlags& stage_mask,
                     VkAccessFlags& access_mask) const;

  VulkanCommandProcessor& command_processor_;
  VkPipelineStageFlags guest_shader_pipeline_stages_;

  // Creates a non-sparse buffer bound to imported guest RAM
  // (VK_EXT_external_memory_host). Returns true and fills out_buffer/out_memory
  // on success; false (nothing to clean up) otherwise.
  bool CreateImportedGuestRamBuffer(VkBuffer& out_buffer, VkDeviceMemory& out_memory);
  // Attempts to alias guest RAM as the whole buffer (full zero-copy). Returns
  // true on success (buffer_/buffer_memory_ populated, zero_copy_ set); false
  // to fall back to the normal device-local path.
  bool TryInitializeZeroCopy();
  // Attempts to create host_buffer_ for the hybrid two-buffer path. No-op when
  // enable_host_buffer is off or on failure (host_buffer_ stays null and
  // memexport and resolve readback go through staging copies instead).
  void TryInitializeHostBuffer();

  VkBuffer buffer_ = VK_NULL_HANDLE;
  u32 buffer_memory_type_;
  // Single for non-sparse, every allocation so far for sparse.
  std::vector<VkDeviceMemory> buffer_memory_;
  // Buffer memory is imported guest RAM - no uploads or readback copies needed.
  bool zero_copy_ = false;

  // Second buffer aliasing guest RAM, bound for memexport-touching draws and
  // written by resolve readback.
  VkBuffer host_buffer_ = VK_NULL_HANDLE;
  VkDeviceMemory host_buffer_memory_ = VK_NULL_HANDLE;

  Usage last_usage_;
  std::pair<u32, u32> last_written_range_;

  // Uploads of pages nothing in the submission has used yet are recorded ahead
  // of its commands, between a barrier out of the usage the previous submission
  // ended in and one back into it.
  Usage submission_start_usage_ = Usage::kTransferDestination;
  bool early_uploads_recorded_ = false;
  void RecordEarlyUploadBarrier(Usage old_usage, Usage new_usage);

  std::unique_ptr<vulkan::VulkanUploadBufferPool> upload_buffer_pool_;
  std::vector<VkBufferCopy> upload_regions_;
  // Upload ranges left after the memexport ones are refreshed on the GPU.
  std::vector<std::pair<u32, u32>> cpu_upload_ranges_;

  // Created temporarily, only for downloading.
};

}  // namespace rex::gpu::vulkan
