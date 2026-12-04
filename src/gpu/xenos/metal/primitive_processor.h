/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_METAL_METAL_PRIMITIVE_PROCESSOR_H_
#define XENIA_GPU_METAL_METAL_PRIMITIVE_PROCESSOR_H_

#include <memory>
#include <unordered_map>
#include <Metal/Metal.hpp>

#include "gpu/xenos/primitive_processor.h"
#include "gpu/xenos/host/metal/metal_upload_buffer_pool.h"

namespace rex::gpu::metal {

class MetalCommandProcessor;

class MetalPrimitiveProcessor : public PrimitiveProcessor {
 public:
  MetalPrimitiveProcessor(MetalCommandProcessor& command_processor,
                          const xenos::RegisterFile& register_file, const XenosSettings& settings,
                          IPhysicalMemory& memory, IPhysicalWriteWatch& watch,
                          SharedMemory& shared_memory);
  ~MetalPrimitiveProcessor();

  bool Initialize();
  void Shutdown(bool from_destructor = false);

  void CompletedSubmissionUpdated();
  void BeginSubmission();
  void BeginFrame();
  void EndFrame();

  MTL::Buffer* GetBuiltinIndexBuffer() const { return builtin_index_buffer_; }
  MTL::Buffer* GetExpansionTriangleListIndexBuffer() const {
    return expansion_triangle_list_index_buffer_;
  }
  MTL::Buffer* GetConvertedIndexBuffer(size_t handle, u64& offset_bytes_out) const;

 protected:
  bool InitializeBuiltinIndexBuffer(size_t size_bytes,
                                    std::function<void(void*)> fill_callback) override;

  void* RequestHostConvertedIndexBufferForCurrentFrame(xenos::IndexFormat format, u32 index_count,
                                                       bool coalign_for_simd,
                                                       u32 coalignment_original_address,
                                                       size_t& driver_handle_out) override;

 private:
  MetalCommandProcessor& command_processor_;

  struct ConvertedIndexBufferBinding {
    MTL::Buffer* buffer = nullptr;
    u64 offset_bytes = 0;
  };

  std::vector<ConvertedIndexBufferBinding> converted_index_buffers_;

  // Built-in index buffer for primitive type conversion
  MTL::Buffer* builtin_index_buffer_ = nullptr;
  u64 builtin_index_buffer_gpu_address_ = 0;
  size_t builtin_index_buffer_size_ = 0;
  // Fallback index buffer for point/rectangle VS expansion.
  // Uses triangle-list topology to avoid relying on primitive restart.
  MTL::Buffer* expansion_triangle_list_index_buffer_ = nullptr;

  // Pages are tagged with frame indices.
  std::unique_ptr<metal::MetalUploadBufferPool> frame_index_buffer_pool_;
};

}  // namespace rex::gpu::metal

#endif  // XENIA_GPU_METAL_METAL_PRIMITIVE_PROCESSOR_H_
