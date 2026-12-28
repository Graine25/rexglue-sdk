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

#include <cstdint>

#include "gpu/xenos/host/d3d12/d3d12_provider.h"

namespace rex::gpu::d3d12 {

class D3D12DescriptorHeapPool {
 public:
  static constexpr u64 kHeapIndexInvalid = UINT64_MAX;

  D3D12DescriptorHeapPool(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type, u32 page_size);
  ~D3D12DescriptorHeapPool();

  void Reclaim(u64 completed_submission_index);
  void ChangeSubmissionTimeline();
  void ClearCache();

  u64 Request(u64 submission_index, u64 previous_heap_index, u32 count_for_partial_update,
              u32 count_for_full_update, u32& index_out);

  ID3D12DescriptorHeap* GetLastRequestHeap() const { return writable_first_->heap.Get(); }
  D3D12_CPU_DESCRIPTOR_HANDLE GetLastRequestHeapCPUStart() const {
    return writable_first_->cpu_start;
  }
  D3D12_GPU_DESCRIPTOR_HANDLE GetLastRequestHeapGPUStart() const {
    return writable_first_->gpu_start;
  }

 private:
  ID3D12Device* device_;
  D3D12_DESCRIPTOR_HEAP_TYPE type_;
  u32 page_size_;

  struct Page {
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> heap;
    D3D12_CPU_DESCRIPTOR_HANDLE cpu_start;
    D3D12_GPU_DESCRIPTOR_HANDLE gpu_start;
    u64 last_submission_index;
    Page* next;
  };

  Page* writable_first_ = nullptr;
  Page* writable_last_ = nullptr;
  Page* submitted_first_ = nullptr;
  Page* submitted_last_ = nullptr;
  u64 current_heap_index_ = 0;
  u32 current_page_used_ = 0;
};

}  // namespace rex::gpu::d3d12
