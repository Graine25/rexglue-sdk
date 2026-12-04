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

#include "gpu/xenos/vulkan/shared_memory.h"

#include <cstring>

#include <rex/assert.h>

#include <rex/logging/log_category.h>
#include <rex/platform/perf.h>
#include <rex/math.h>

#include "gpu/xenos/vulkan/deferred_command_buffer.h"
#include "gpu/xenos/vulkan/command_processor.h"
#include "gpu/xenos/host/vulkan/vulkan_objects.h"
#include <algorithm>
#include <utility>
#include <vector>
#include "gpu/xenos/physical_memory.h"
#include <rex/bit.h>

namespace rex::gpu::vulkan {

VulkanSharedMemory::VulkanSharedMemory(VulkanCommandProcessor& command_processor,
                                       IPhysicalMemory& memory, IPhysicalWriteWatch& watch,
                                       VkPipelineStageFlags guest_shader_pipeline_stages)
    : SharedMemory(memory, watch),
      command_processor_(command_processor),
      guest_shader_pipeline_stages_(guest_shader_pipeline_stages) {}

VulkanSharedMemory::~VulkanSharedMemory() {
  Shutdown(true);
}

bool VulkanSharedMemory::Initialize() {
  InitializeCommon();

  const vulkan::VulkanDevice* const vulkan_device = command_processor_.GetVulkanDevice();
  const vulkan::VulkanDevice::Functions& dfn = vulkan_device->GetFunctions();
  const VkDevice device = vulkan_device->GetDevice();

  // Zero-copy: alias guest RAM as the buffer. On success the buffer is a single
  // fully-resident non-sparse allocation backed by guest RAM, so the normal
  // sparse/device-local paths below are skipped.
  if (command_processor_.GetXenosSettings().shared_memory_zero_copy.Get() &&
      TryInitializeZeroCopy()) {
    last_usage_ = Usage::kTransferDestination;
    last_written_range_ = std::make_pair<u32, u32>(0, 0);
    upload_buffer_pool_ = std::make_unique<vulkan::VulkanUploadBufferPool>(
        vulkan_device, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        rex::RoundUpPow2(vulkan::VulkanUploadBufferPool::kDefaultPageSize,
                         size_t(1) << GetPageSizeLog2()));
    return true;
  }

  // Zero-copy has no uploads to order.
  TrackSubmissionUsedPages();

  const VkBufferCreateFlags sparse_flags =
      VK_BUFFER_CREATE_SPARSE_BINDING_BIT | VK_BUFFER_CREATE_SPARSE_RESIDENCY_BIT;

  // When a dedicated transfer queue is used for resolve readback, the buffer is
  // read from both the graphics/compute and transfer families, so it must be
  // shared concurrently between them (no compression penalty for a buffer).
  const u32 transfer_family = vulkan_device->GetQueueFamilyTransfer();
  const u32 concurrent_queue_families[2] = {vulkan_device->GetQueueFamilyGraphicsCompute(),
                                            transfer_family};

  // Try to create a sparse buffer.
  VkBufferCreateInfo buffer_create_info;
  buffer_create_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  buffer_create_info.pNext = nullptr;
  buffer_create_info.flags = sparse_flags;
  buffer_create_info.size = kBufferSize;
  buffer_create_info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                             VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
  if (transfer_family != UINT32_MAX) {
    buffer_create_info.sharingMode = VK_SHARING_MODE_CONCURRENT;
    buffer_create_info.queueFamilyIndexCount = 2;
    buffer_create_info.pQueueFamilyIndices = concurrent_queue_families;
  } else {
    buffer_create_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    buffer_create_info.queueFamilyIndexCount = 0;
    buffer_create_info.pQueueFamilyIndices = nullptr;
  }
  if (command_processor_.GetVulkanSettings().sparse_shared_memory.Get() &&
      vulkan_device->GetProperties().sparseResidencyBuffer) {
    if (dfn.vkCreateBuffer(device, &buffer_create_info, nullptr, &buffer_) == VK_SUCCESS) {
      VkMemoryRequirements buffer_memory_requirements;
      dfn.vkGetBufferMemoryRequirements(device, buffer_, &buffer_memory_requirements);
      if (rex::bit_scan_forward(buffer_memory_requirements.memoryTypeBits &
                                    vulkan_device->GetMemoryTypes().device_local,
                                &buffer_memory_type_)) {
        u32 allocation_size_log2;
        rex::bit_scan_forward(std::max(u64(buffer_memory_requirements.alignment), u64(1)),
                              &allocation_size_log2);
        if (allocation_size_log2 < kBufferSizeLog2) {
          // Maximum of 1024 allocations in the worst case for all of the
          // buffer because of the overall 4096 allocation count limit on
          // Windows drivers.
          InitializeSparseHostGPUMemory(std::max(
              allocation_size_log2,
              std::max(kHostGPUMemoryOptimalSparseAllocationLog2, kBufferSizeLog2 - u32(10))));
        } else {
          // Shouldn't happen on any real platform, but no point allocating the
          // buffer sparsely.
          dfn.vkDestroyBuffer(device, buffer_, nullptr);
          buffer_ = VK_NULL_HANDLE;
        }
      } else {
        REXGPU_ERROR(
            "Shared memory: Failed to get a device-local Vulkan memory type "
            "for the sparse buffer");
        dfn.vkDestroyBuffer(device, buffer_, nullptr);
        buffer_ = VK_NULL_HANDLE;
      }
    } else {
      REXGPU_ERROR("Shared memory: Failed to create the {} MB Vulkan sparse buffer",
                   kBufferSize >> 20);
    }
  }

  // Create a non-sparse buffer if there were issues with the sparse buffer.
  if (buffer_ == VK_NULL_HANDLE) {
    REXGPU_DEBUG(
        "Vulkan sparse binding is not used for shared memory emulation - video "
        "memory usage may increase significantly because a full {} MB buffer "
        "will be created",
        kBufferSize >> 20);
    buffer_create_info.flags &= ~sparse_flags;
    if (dfn.vkCreateBuffer(device, &buffer_create_info, nullptr, &buffer_) != VK_SUCCESS) {
      REXGPU_ERROR("Shared memory: Failed to create the {} MB Vulkan buffer", kBufferSize >> 20);
      Shutdown();
      return false;
    }
    VkMemoryRequirements buffer_memory_requirements;
    dfn.vkGetBufferMemoryRequirements(device, buffer_, &buffer_memory_requirements);
    if (!rex::bit_scan_forward(buffer_memory_requirements.memoryTypeBits &
                                   vulkan_device->GetMemoryTypes().device_local,
                               &buffer_memory_type_)) {
      REXGPU_ERROR(
          "Shared memory: Failed to get a device-local Vulkan memory type for "
          "the buffer");
      Shutdown();
      return false;
    }
    VkMemoryAllocateInfo buffer_memory_allocate_info;
    VkMemoryAllocateInfo* buffer_memory_allocate_info_last = &buffer_memory_allocate_info;
    buffer_memory_allocate_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    buffer_memory_allocate_info.pNext = nullptr;
    buffer_memory_allocate_info.allocationSize = buffer_memory_requirements.size;
    buffer_memory_allocate_info.memoryTypeIndex = buffer_memory_type_;
    VkMemoryDedicatedAllocateInfo buffer_memory_dedicated_allocate_info;
    if (vulkan_device->GetExtensions().ext_1_1_KHR_dedicated_allocation) {
      buffer_memory_allocate_info_last->pNext = &buffer_memory_dedicated_allocate_info;
      buffer_memory_allocate_info_last =
          reinterpret_cast<VkMemoryAllocateInfo*>(&buffer_memory_dedicated_allocate_info);
      buffer_memory_dedicated_allocate_info.sType =
          VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
      buffer_memory_dedicated_allocate_info.pNext = nullptr;
      buffer_memory_dedicated_allocate_info.image = VK_NULL_HANDLE;
      buffer_memory_dedicated_allocate_info.buffer = buffer_;
    }
    VkDeviceMemory buffer_memory;
    if (dfn.vkAllocateMemory(device, &buffer_memory_allocate_info, nullptr, &buffer_memory) !=
        VK_SUCCESS) {
      REXGPU_ERROR(
          "Shared memory: Failed to allocate {} MB of memory for the Vulkan "
          "buffer",
          kBufferSize >> 20);
      Shutdown();
      return false;
    }
    buffer_memory_.push_back(buffer_memory);
    if (dfn.vkBindBufferMemory(device, buffer_, buffer_memory, 0) != VK_SUCCESS) {
      REXGPU_ERROR("Shared memory: Failed to bind memory to the Vulkan buffer");
      Shutdown();
      return false;
    }
  }

  // The first usage will likely be uploading.
  last_usage_ = Usage::kTransferDestination;
  last_written_range_ = std::make_pair<u32, u32>(0, 0);

  upload_buffer_pool_ = std::make_unique<vulkan::VulkanUploadBufferPool>(
      vulkan_device, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
      rex::RoundUpPow2(vulkan::VulkanUploadBufferPool::kDefaultPageSize, size_t(1)
                                                                             << GetPageSizeLog2()));

  // Second (host-imported) buffer for memexport-touching draws and resolve
  // readback on the device-local path, so their output stays coherent with the
  // CPU.
  TryInitializeHostBuffer();

  return true;
}

bool VulkanSharedMemory::CreateImportedGuestRamBuffer(VkBuffer& out_buffer,
                                                      VkDeviceMemory& out_memory) {
  const vulkan::VulkanDevice* const vulkan_device = command_processor_.GetVulkanDevice();
  const vulkan::VulkanDevice::Functions& dfn = vulkan_device->GetFunctions();
  const VkDevice device = vulkan_device->GetDevice();

  PFN_vkGetMemoryHostPointerPropertiesEXT get_host_pointer_properties =
      vulkan_device->vkGetMemoryHostPointerPropertiesEXT();
  if (!vulkan_device->GetExtensions().ext_EXT_external_memory_host ||
      !get_host_pointer_properties) {
    REXGPU_INFO("Shared memory host import: VK_EXT_external_memory_host not available");
    return false;
  }

  void* const guest_ram = GetPhysicalToEndForWrite<u8>(GetMemory(), 0);
  if (!guest_ram) {
    REXGPU_ERROR("Shared memory host import: guest RAM is null");
    return false;
  }

  // The host pointer and the imported size must both be aligned to the import
  // granularity.
  VkDeviceSize import_alignment = vulkan_device->GetProperties().minImportedHostPointerAlignment;
  if (import_alignment == 0) {
    import_alignment = 1;
  }
  if ((reinterpret_cast<uintptr_t>(guest_ram) % import_alignment) != 0 ||
      (VkDeviceSize(kBufferSize) % import_alignment) != 0) {
    REXGPU_INFO(
        "Shared memory host import: guest RAM 0x{:X} not aligned to import "
        "granularity {}",
        reinterpret_cast<uintptr_t>(guest_ram), import_alignment);
    return false;
  }

  // Which memory types can back this exact host pointer.
  auto host_pointer_properties = vulkan::objects::BuildStructure<VkMemoryHostPointerPropertiesEXT>(
      VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT);
  if (get_host_pointer_properties(device, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT,
                                  guest_ram, &host_pointer_properties) != VK_SUCCESS) {
    REXGPU_INFO(
        "Shared memory host import: vkGetMemoryHostPointerPropertiesEXT "
        "failed");
    return false;
  }

  // A plain non-sparse buffer to bind the imported memory to. It must declare
  // the external handle type it will be bound to, or vkBindBufferMemory is
  // invalid (VUID-vkBindBufferMemory-memory-02985).
  const u32 transfer_family = vulkan_device->GetQueueFamilyTransfer();
  const u32 concurrent_queue_families[2] = {vulkan_device->GetQueueFamilyGraphicsCompute(),
                                            transfer_family};
  VkExternalMemoryBufferCreateInfo external_memory_buffer_create_info;
  external_memory_buffer_create_info.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO;
  external_memory_buffer_create_info.pNext = nullptr;
  external_memory_buffer_create_info.handleTypes =
      VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
  VkBufferCreateInfo buffer_create_info;
  buffer_create_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  buffer_create_info.pNext = &external_memory_buffer_create_info;
  buffer_create_info.flags = 0;
  buffer_create_info.size = kBufferSize;
  buffer_create_info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                             VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
  if (transfer_family != UINT32_MAX) {
    buffer_create_info.sharingMode = VK_SHARING_MODE_CONCURRENT;
    buffer_create_info.queueFamilyIndexCount = 2;
    buffer_create_info.pQueueFamilyIndices = concurrent_queue_families;
  } else {
    buffer_create_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    buffer_create_info.queueFamilyIndexCount = 0;
    buffer_create_info.pQueueFamilyIndices = nullptr;
  }
  VkBuffer buffer;
  if (dfn.vkCreateBuffer(device, &buffer_create_info, nullptr, &buffer) != VK_SUCCESS) {
    REXGPU_ERROR("Shared memory host import: failed to create the buffer");
    return false;
  }

  VkMemoryRequirements buffer_memory_requirements;
  dfn.vkGetBufferMemoryRequirements(device, buffer, &buffer_memory_requirements);

  // The memory type must satisfy the buffer, accept the host pointer, and be
  // host-visible + host-coherent so guest and GPU observe the same bytes.
  const u32 memory_type_bits =
      buffer_memory_requirements.memoryTypeBits & host_pointer_properties.memoryTypeBits &
      vulkan_device->GetMemoryTypes().host_visible & vulkan_device->GetMemoryTypes().host_coherent;
  u32 memory_type;
  if (!rex::bit_scan_forward(memory_type_bits, &memory_type)) {
    REXGPU_INFO(
        "Shared memory host import: no host-visible coherent memory type "
        "accepts the guest RAM pointer");
    dfn.vkDestroyBuffer(device, buffer, nullptr);
    return false;
  }

  VkImportMemoryHostPointerInfoEXT import_info;
  import_info.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT;
  import_info.pNext = nullptr;
  import_info.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
  import_info.pHostPointer = guest_ram;

  VkMemoryAllocateInfo memory_allocate_info;
  memory_allocate_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  memory_allocate_info.pNext = &import_info;
  memory_allocate_info.allocationSize = kBufferSize;
  memory_allocate_info.memoryTypeIndex = memory_type;

  VkDeviceMemory imported_memory;
  if (dfn.vkAllocateMemory(device, &memory_allocate_info, nullptr, &imported_memory) !=
      VK_SUCCESS) {
    REXGPU_ERROR("Shared memory host import: failed to import {} MB of guest RAM",
                 kBufferSize >> 20);
    dfn.vkDestroyBuffer(device, buffer, nullptr);
    return false;
  }

  if (dfn.vkBindBufferMemory(device, buffer, imported_memory, 0) != VK_SUCCESS) {
    REXGPU_ERROR("Shared memory host import: failed to bind imported memory");
    dfn.vkFreeMemory(device, imported_memory, nullptr);
    dfn.vkDestroyBuffer(device, buffer, nullptr);
    return false;
  }

  // The import pins guest RAM, which an mprotect of it would unpin and fail the next submit with
  // EFAULT. The runtime commits the raw physical view read write once and never protects it again.
  out_buffer = buffer;
  out_memory = imported_memory;
  return true;
}

bool VulkanSharedMemory::TryInitializeZeroCopy() {
  VkDeviceMemory buffer_memory;
  if (!CreateImportedGuestRamBuffer(buffer_, buffer_memory)) {
    buffer_ = VK_NULL_HANDLE;
    return false;
  }
  buffer_memory_.push_back(buffer_memory);
  zero_copy_ = true;
  REXGPU_INFO("Shared memory: using zero-copy guest RAM aliasing");
  return true;
}

void VulkanSharedMemory::TryInitializeHostBuffer() {
  if (!command_processor_.GetXenosSettings().enable_host_buffer.Get()) {
    return;
  }
  // A second, host-imported (guest RAM) buffer written by memexport-touching
  // draws and resolve readback while the main buffer stays fast device-local.
  // Non-sparse, so it can accept host memory where the sparse buffer can't.
  if (!CreateImportedGuestRamBuffer(host_buffer_, host_buffer_memory_)) {
    // Without it memexport and resolve output stays device-local, so both fall
    // back to reading back through a staging buffer.
    REXGPU_WARN(
        "Shared memory: guest RAM import failed - memexport and resolve "
        "readback fall back to staging copies");
    host_buffer_ = VK_NULL_HANDLE;
    host_buffer_memory_ = VK_NULL_HANDLE;
    return;
  }
  REXGPU_INFO("Shared memory: guest RAM host buffer ready");
}

void VulkanSharedMemory::Shutdown(bool from_destructor) {
  upload_buffer_pool_.reset();

  const vulkan::VulkanDevice* const vulkan_device = command_processor_.GetVulkanDevice();
  const vulkan::VulkanDevice::Functions& dfn = vulkan_device->GetFunctions();
  const VkDevice device = vulkan_device->GetDevice();

  vulkan::objects::DestroyAndNullHandle(dfn.vkDestroyBuffer, device, buffer_);
  for (VkDeviceMemory memory : buffer_memory_) {
    dfn.vkFreeMemory(device, memory, nullptr);
  }
  buffer_memory_.clear();
  zero_copy_ = false;
  vulkan::objects::DestroyAndNullHandle(dfn.vkDestroyBuffer, device, host_buffer_);
  vulkan::objects::DestroyAndNullHandle(dfn.vkFreeMemory, device, host_buffer_memory_);

  // If calling from the destructor, the SharedMemory destructor will call
  // ShutdownCommon.
  if (!from_destructor) {
    ShutdownCommon();
  }
}

void VulkanSharedMemory::ClearCache() {
  SharedMemory::ClearCache();

  upload_buffer_pool_->ClearCache();
}

void VulkanSharedMemory::CompletedSubmissionUpdated() {
  REX_PROFILE_SCOPE("gpu");
  upload_buffer_pool_->Reclaim(command_processor_.GetCompletedSubmission());
}

void VulkanSharedMemory::EndSubmission() {
  if (early_uploads_recorded_) {
    early_uploads_recorded_ = false;
    RecordEarlyUploadBarrier(Usage::kTransferDestination, submission_start_usage_);
  }
  submission_start_usage_ = last_usage_;
  upload_buffer_pool_->FlushWrites();
  ClearSubmissionUsedPages();
}

void VulkanSharedMemory::RecordEarlyUploadBarrier(Usage old_usage, Usage new_usage) {
  VkPipelineStageFlags src_stage_mask, dst_stage_mask;
  VkBufferMemoryBarrier barrier;
  barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
  barrier.pNext = nullptr;
  GetUsageMasks(old_usage, src_stage_mask, barrier.srcAccessMask);
  GetUsageMasks(new_usage, dst_stage_mask, barrier.dstAccessMask);
  barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.buffer = buffer_;
  barrier.offset = 0;
  barrier.size = VK_WHOLE_SIZE;
  command_processor_.GetEarlyUploadCommandBuffer().CmdVkPipelineBarrier(
      src_stage_mask, dst_stage_mask, 0, 0, nullptr, 1, &barrier, 0, nullptr);
}

void VulkanSharedMemory::Use(Usage usage, std::pair<u32, u32> written_range) {
  written_range.first = std::min(written_range.first, kBufferSize);
  written_range.second = std::min(written_range.second, kBufferSize - written_range.first);
  REX_ASSERT(usage != Usage::kRead || !written_range.second);
  if (last_usage_ != usage || last_written_range_.second) {
    VkPipelineStageFlags src_stage_mask, dst_stage_mask;
    VkAccessFlags src_access_mask, dst_access_mask;
    GetUsageMasks(last_usage_, src_stage_mask, src_access_mask);
    GetUsageMasks(usage, dst_stage_mask, dst_access_mask);
    VkDeviceSize offset, size;
    if (last_usage_ == usage) {
      // Committing the previous write, while not changing the access mask
      // (passing false as whether to skip the barrier if no masks are changed
      // for this reason).
      offset = VkDeviceSize(last_written_range_.first);
      size = VkDeviceSize(last_written_range_.second);
    } else {
      // Changing the stage and access mask - all preceding writes must be
      // available not only to the source stage, but to the destination as well.
      offset = 0;
      size = VK_WHOLE_SIZE;
      last_usage_ = usage;
    }
    command_processor_.PushBufferMemoryBarrier(
        buffer_, offset, size, src_stage_mask, dst_stage_mask, src_access_mask, dst_access_mask,
        VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, false);
    // Memexport-touching draws are routed to the host-imported buffer, so their
    // writes and the reads that consume them go through host_buffer_, not
    // buffer_. Mirror the same ordering barrier onto it so those GPU
    // write->read dependencies are synchronized too.
    if (host_buffer_ != VK_NULL_HANDLE) {
      command_processor_.PushBufferMemoryBarrier(
          host_buffer_, offset, size, src_stage_mask, dst_stage_mask, src_access_mask,
          dst_access_mask, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, false);
    }
  }
  last_written_range_ = written_range;
}

bool VulkanSharedMemory::AllocateSparseHostGPUMemoryRange(u32 offset_allocations,
                                                          u32 length_allocations) {
  if (!length_allocations) {
    return true;
  }

  const vulkan::VulkanDevice* const vulkan_device = command_processor_.GetVulkanDevice();
  const vulkan::VulkanDevice::Functions& dfn = vulkan_device->GetFunctions();
  const VkDevice device = vulkan_device->GetDevice();

  VkMemoryAllocateInfo memory_allocate_info;
  memory_allocate_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  memory_allocate_info.pNext = nullptr;
  memory_allocate_info.allocationSize = length_allocations
                                        << GetHostGPUMemorySparseGranularityLog2();
  memory_allocate_info.memoryTypeIndex = buffer_memory_type_;
  VkDeviceMemory memory;
  if (dfn.vkAllocateMemory(device, &memory_allocate_info, nullptr, &memory) != VK_SUCCESS) {
    REXGPU_ERROR("Shared memory: Failed to allocate sparse buffer memory");
    return false;
  }
  buffer_memory_.push_back(memory);

  VkSparseMemoryBind bind;
  bind.resourceOffset = offset_allocations << GetHostGPUMemorySparseGranularityLog2();
  bind.size = memory_allocate_info.allocationSize;
  bind.memory = memory;
  bind.memoryOffset = 0;
  bind.flags = 0;
  VkPipelineStageFlags bind_wait_stage_mask =
      VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
      VK_PIPELINE_STAGE_TRANSFER_BIT;
  if (vulkan_device->GetProperties().tessellationShader) {
    bind_wait_stage_mask |= VK_PIPELINE_STAGE_TESSELLATION_EVALUATION_SHADER_BIT;
  }
  command_processor_.SparseBindBuffer(buffer_, 1, &bind, bind_wait_stage_mask);

  return true;
}

bool VulkanSharedMemory::UploadRanges(const std::vector<std::pair<u32, u32>>& upload_page_ranges) {
  REX_PROFILE_SCOPE("gpu");
  if (upload_page_ranges.empty()) {
    return true;
  }

  if (zero_copy_) {
    // The buffer aliases guest RAM - nothing to copy, just mark the pages valid
    // so RequestRange stops asking to upload them.
    for (const std::pair<u32, u32>& upload_page_range : upload_page_ranges) {
      MarkRangeValid(upload_page_range.first << GetPageSizeLog2(),
                     upload_page_range.second << GetPageSizeLog2(), false);
    }
    return true;
  }

  // Ranges holding memexport output live in host_buffer_ (guest RAM) and may
  // still be being written by the GPU, so reading them with the CPU below races
  // those writes. Refresh those on the GPU and upload only what is left.
  cpu_upload_ranges_.clear();
  for (const std::pair<u32, u32>& upload_page_range : upload_page_ranges) {
    u32 range_base = upload_page_range.first << GetPageSizeLog2();
    u32 range_size = upload_page_range.second << GetPageSizeLog2();
    if (command_processor_.EnsureMemexportRangeInDeviceBuffer(range_base, range_size, true)) {
      MarkRangeValid(range_base, range_size, false);
      continue;
    }
    cpu_upload_ranges_.push_back(upload_page_range);
  }
  if (cpu_upload_ranges_.empty()) {
    return true;
  }
  // Ranges refreshed from memexport output were copied in order. What is left
  // has to follow them.
  const bool early =
      !IsUploadUsedInSubmission() && cpu_upload_ranges_.size() == upload_page_ranges.size();
  const u32 num_upload_ranges = u32(cpu_upload_ranges_.size());

  const std::pair<u32, u32>& range_front = cpu_upload_ranges_.front();
  const std::pair<u32, u32>& range_back = cpu_upload_ranges_.back();

  if (early) {
    if (!early_uploads_recorded_) {
      early_uploads_recorded_ = true;
      RecordEarlyUploadBarrier(submission_start_usage_, Usage::kTransferDestination);
    }
  } else {
    // upload_page_ranges are sorted, use them to determine the range for the
    // ordering barrier.
    Use(Usage::kTransferDestination,
        std::make_pair(range_front.first << GetPageSizeLog2(),
                       (range_back.first + range_back.second - range_front.first)
                           << GetPageSizeLog2()));
    // Submit barriers (may end render pass) before pushing debug marker so
    // EndRenderPass is not inside the SharedMem Upload marker.
    command_processor_.SubmitBarriers(true);

    // Calculate total upload size for debug marker.
    u32 total_upload_bytes = (range_back.first + range_back.second - range_front.first)
                             << GetPageSizeLog2();
    command_processor_.PushDebugMarker("UploadRanges (SharedMem): 0x%08X-0x%08X (%u KB, %u ranges)",
                                       range_front.first << GetPageSizeLog2(),
                                       (range_back.first + range_back.second) << GetPageSizeLog2(),
                                       total_upload_bytes / 1024, num_upload_ranges);
  }
  DeferredCommandBuffer& command_buffer = early ? command_processor_.GetEarlyUploadCommandBuffer()
                                                : command_processor_.GetDeferredCommandBuffer();
  u64 submission_current = command_processor_.GetCurrentSubmission();
  bool successful = true;
  upload_regions_.clear();
  VkBuffer upload_buffer_previous = VK_NULL_HANDLE;

  for (const std::pair<u32, u32>& upload_range : cpu_upload_ranges_) {
    u32 upload_range_start = upload_range.first;
    u32 upload_range_length = upload_range.second;
    while (upload_range_length) {
      VkBuffer upload_buffer;
      VkDeviceSize upload_buffer_offset, upload_buffer_size;
      u8* upload_buffer_mapping = upload_buffer_pool_->RequestPartial(
          submission_current, upload_range_length << GetPageSizeLog2(),
          size_t(1) << GetPageSizeLog2(), upload_buffer, upload_buffer_offset, upload_buffer_size);
      if (upload_buffer_mapping == nullptr) {
        REXGPU_ERROR("Shared memory: Failed to get a Vulkan upload buffer");
        successful = false;
        break;
      }
      MarkRangeValid(upload_range_start << GetPageSizeLog2(), u32(upload_buffer_size), false);

      const u8* upload_source = GetPhysicalForRead(
          GetMemory(), upload_range_start << GetPageSizeLog2(), u32(upload_buffer_size));
      if (!upload_source) {
        successful = false;
        break;
      }
      std::memcpy(upload_buffer_mapping, upload_source, upload_buffer_size);
      if (upload_buffer_previous != upload_buffer && !upload_regions_.empty()) {
        REX_ASSERT(upload_buffer_previous != VK_NULL_HANDLE);
        command_buffer.CmdVkCopyBuffer(upload_buffer_previous, buffer_, u32(upload_regions_.size()),
                                       upload_regions_.data());
        upload_regions_.clear();
      }
      upload_buffer_previous = upload_buffer;
      VkBufferCopy& upload_region = upload_regions_.emplace_back();
      upload_region.srcOffset = upload_buffer_offset;
      upload_region.dstOffset = VkDeviceSize(upload_range_start << GetPageSizeLog2());
      upload_region.size = upload_buffer_size;
      u32 upload_buffer_pages = u32(upload_buffer_size >> GetPageSizeLog2());
      upload_range_start += upload_buffer_pages;
      upload_range_length -= upload_buffer_pages;
    }
    if (!successful) {
      break;
    }
  }
  if (!upload_regions_.empty()) {
    REX_ASSERT(upload_buffer_previous != VK_NULL_HANDLE);
    command_buffer.CmdVkCopyBuffer(upload_buffer_previous, buffer_, u32(upload_regions_.size()),
                                   upload_regions_.data());
    upload_regions_.clear();
  }
  if (!early) {
    command_processor_.PopDebugMarker();
  }
  return successful;
}

void VulkanSharedMemory::GetUsageMasks(Usage usage, VkPipelineStageFlags& stage_mask,
                                       VkAccessFlags& access_mask) const {
  switch (usage) {
    case Usage::kComputeWrite:
      stage_mask = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
      access_mask = VK_ACCESS_SHADER_WRITE_BIT;
      return;
    case Usage::kTransferDestination:
      stage_mask = VK_PIPELINE_STAGE_TRANSFER_BIT;
      access_mask = VK_ACCESS_TRANSFER_WRITE_BIT;
      return;
    default:
      break;
  }
  stage_mask = VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | guest_shader_pipeline_stages_;
  access_mask = VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
  switch (usage) {
    case Usage::kRead:
      stage_mask |= VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
      access_mask |= VK_ACCESS_TRANSFER_READ_BIT;
      break;
    case Usage::kGuestDrawReadWrite:
      access_mask |= VK_ACCESS_SHADER_WRITE_BIT;
      break;
    default:
      REX_UNHANDLED_CASE(usage);
  }
}

}  // namespace rex::gpu::vulkan
