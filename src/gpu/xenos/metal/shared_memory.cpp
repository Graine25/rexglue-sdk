/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "gpu/xenos/metal/shared_memory.h"
#include <rex/platform/perf.h>

#include <rex/logging/log_category.h>
#include <rex/memory.h>

#include "gpu/xenos/metal/command_processor.h"

namespace rex::gpu::metal {

MetalSharedMemory::MetalSharedMemory(MetalCommandProcessor& command_processor,
                                     IPhysicalMemory& memory, IPhysicalWriteWatch& watch)
    : SharedMemory(memory, watch), command_processor_(command_processor) {}

MetalSharedMemory::~MetalSharedMemory() {
  Shutdown();
}

bool MetalSharedMemory::Initialize() {
  // Try to alias guest memory on unified-memory devices and fall back to a
  // dedicated shared buffer when not supported.
  // Initialize base class
  InitializeCommon();

  const metal::MetalProvider& provider = command_processor_.GetMetalProvider();
  MTL::Device* device = provider.GetDevice();

  if (!device) {
    REXGPU_ERROR("Metal device is null in MetalSharedMemory::Initialize");
    return false;
  }

  // Create Metal buffer - similar to D3D12's approach
  // On Apple Silicon, ResourceStorageModeShared gives CPU/GPU access
  void* xbox_ram = GetPhysicalToEndForWrite<u8>(GetMemory(), 0);
  if (!xbox_ram) {
    REXGPU_ERROR("Metal shared memory: Xbox RAM is null");
    return false;
  }

  if (command_processor_.GetXenosSettings().shared_memory_zero_copy.Get()) {
    size_t system_page_size = rex::memory::GetPageSize();
    if (reinterpret_cast<uintptr_t>(xbox_ram) % system_page_size == 0) {
      buffer_ = device->newBuffer(xbox_ram, kBufferSize, MTL::ResourceStorageModeShared, nullptr);
      if (buffer_) {
        use_zero_copy_ = true;
        REXGPU_DEBUG("Metal shared memory: using bytes-no-copy buffer");
      } else {
        REXGPU_WARN("Metal shared memory: bytes-no-copy buffer creation failed");
      }
    } else {
      REXGPU_WARN("Metal shared memory: Xbox RAM not page-aligned for bytes-no-copy");
    }
  }

  if (!buffer_) {
    buffer_ = device->newBuffer(kBufferSize, MTL::ResourceStorageModeShared);
  }
  if (!buffer_) {
    REXGPU_ERROR("Failed to create Metal shared memory buffer");
    return false;
  }

  // For trace dump, do initial full copy; UploadRanges handles incremental
  // updates for normal runs.
  if (!use_zero_copy_) {
    if (xbox_ram) {
      memcpy(buffer_->contents(), xbox_ram, kBufferSize);
    }
  } else {
    REXGPU_DEBUG("Metal shared memory: skipping initial copy (zero-copy)");
  }

  return true;
}

void MetalSharedMemory::ClearCache() {
  SharedMemory::ClearCache();
}

bool MetalSharedMemory::UploadRanges(const std::vector<std::pair<u32, u32>>& upload_page_ranges) {
  REX_PROFILE_SCOPE("gpu");
  // Copy modified ranges from Xbox memory to Metal buffer when not using
  // bytes-no-copy shared memory.
  if (!buffer_ || upload_page_ranges.empty()) {
    return true;
  }

  u8* buffer_data = nullptr;
  u8* xbox_data = nullptr;
  if (!use_zero_copy_) {
    void* xbox_ram = GetPhysicalToEndForWrite<u8>(GetMemory(), 0);
    if (!xbox_ram) {
      REXGPU_ERROR("MetalSharedMemory::UploadRanges: Xbox RAM is null");
      return false;
    }
    buffer_data = static_cast<u8*>(buffer_->contents());
    xbox_data = static_cast<u8*>(xbox_ram);
  }

  const u32 page_size = 1u << GetPageSizeLog2();

  u32 merged_start = 0;
  u32 merged_end = 0;
  bool have_merged = false;

  auto flush_merged_range = [&](u32 start, u32 end) {
    if (end <= start) {
      return;
    }
    u32 length = end - start;
    MarkRangeValid(start, length, false);
    if (!use_zero_copy_) {
      memcpy(buffer_data + start, xbox_data + start, length);
    }
  };

  for (const std::pair<u32, u32>& range : upload_page_ranges) {
    u32 start = range.first * page_size;
    u32 end = start + range.second * page_size;
    if (start >= kBufferSize) {
      continue;
    }
    if (end > kBufferSize) {
      end = kBufferSize;
    }

    if (!have_merged) {
      merged_start = start;
      merged_end = end;
      have_merged = true;
      continue;
    }

    // Merge overlapping/adjacent ranges.
    if (start <= merged_end) {
      if (end > merged_end) {
        merged_end = end;
      }
    } else {
      flush_merged_range(merged_start, merged_end);
      merged_start = start;
      merged_end = end;
    }
  }

  if (have_merged) {
    flush_merged_range(merged_start, merged_end);
  }

  return true;
}

void MetalSharedMemory::Shutdown() {
  if (buffer_) {
    buffer_->release();
    buffer_ = nullptr;
  }
  use_zero_copy_ = false;

  ShutdownCommon();  // Base class cleanup
}

}  // namespace rex::gpu::metal
