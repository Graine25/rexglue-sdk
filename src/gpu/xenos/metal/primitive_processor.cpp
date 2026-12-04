/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "gpu/xenos/metal/primitive_processor.h"
#include <rex/platform/perf.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <utility>

#include <rex/assert.h>
#include <rex/logging/log_category.h>

#include "gpu/xenos/metal/command_processor.h"

namespace rex::gpu::metal {

MetalPrimitiveProcessor::MetalPrimitiveProcessor(MetalCommandProcessor& command_processor,
                                                 const xenos::RegisterFile& register_file,
                                                 const XenosSettings& settings,
                                                 IPhysicalMemory& memory,
                                                 IPhysicalWriteWatch& watch,
                                                 SharedMemory& shared_memory)
    : PrimitiveProcessor(register_file, settings, memory, watch, shared_memory),
      command_processor_(command_processor) {}

MetalPrimitiveProcessor::~MetalPrimitiveProcessor() {
  Shutdown(true);
}

bool MetalPrimitiveProcessor::Initialize() {
  // Metal has no geometry shaders, so point sprites and rectangle lists are
  // expanded in the vertex shader. The SPIRVShaderTranslator has built-in
  // support for kPointListAsTriangleStrip and kRectangleListAsTriangleStrip
  // host vertex shader types.
  if (!InitializeCommon(true,   // full_32bit_vertex_indices_supported
                        false,  // triangle_fans_supported (will convert)
                        false,  // line_loops_supported (will convert)
                        false,  // quad_lists_supported (will convert)
                        false,  // point_sprites_without_expansion
                        false)) {
    Shutdown();
    return false;
  }

  REXGPU_INFO("MetalPrimitiveProcessor initialized");

  frame_index_buffer_pool_ = std::make_unique<metal::MetalUploadBufferPool>(
      command_processor_.GetMetalDevice(), "Xenia Converted Index Buffer",
      std::max(size_t(kMinRequiredConvertedIndexBufferSize),
               GraphicsUploadBufferPool::kDefaultPageSize));

  {
    // The generic primitive processor emits restart-separated triangle strips
    // for VS expansion. Keep a no-restart triangle-list fallback for Metal
    // draws in case strip restart semantics diverge.
    constexpr u32 kMaxExpandedPrimitiveCount = UINT16_MAX;
    constexpr u32 kIndicesPerExpandedPrimitive = 6;
    size_t index_count = size_t(kMaxExpandedPrimitiveCount) * kIndicesPerExpandedPrimitive;
    size_t buffer_size_bytes = index_count * sizeof(u32);
    MTL::Device* device = command_processor_.GetMetalDevice();
    expansion_triangle_list_index_buffer_ =
        device->newBuffer(buffer_size_bytes, MTL::ResourceStorageModeShared);
    if (!expansion_triangle_list_index_buffer_) {
      REXGPU_ERROR(
          "Failed to create Metal expansion triangle-list fallback index "
          "buffer");
      Shutdown();
      return false;
    }
    expansion_triangle_list_index_buffer_->setLabel(
        NS::String::string("Xenia Expansion Triangle List Index Buffer", NS::UTF8StringEncoding));
    u32* indices = reinterpret_cast<u32*>(expansion_triangle_list_index_buffer_->contents());
    for (u32 i = 0; i < kMaxExpandedPrimitiveCount; ++i) {
      u32 base = i << 2;
      size_t index = size_t(i) * kIndicesPerExpandedPrimitive;
      indices[index + 0] = base + 0;
      indices[index + 1] = base + 1;
      indices[index + 2] = base + 2;
      indices[index + 3] = base + 2;
      indices[index + 4] = base + 1;
      indices[index + 5] = base + 3;
    }
  }
  return true;
}

void MetalPrimitiveProcessor::Shutdown(bool from_destructor) {
  converted_index_buffers_.clear();
  frame_index_buffer_pool_.reset();

  // Release built-in index buffer
  if (builtin_index_buffer_) {
    builtin_index_buffer_->release();
    builtin_index_buffer_ = nullptr;
    builtin_index_buffer_gpu_address_ = 0;
    builtin_index_buffer_size_ = 0;
  }
  if (expansion_triangle_list_index_buffer_) {
    expansion_triangle_list_index_buffer_->release();
    expansion_triangle_list_index_buffer_ = nullptr;
  }

  if (!from_destructor) {
    ShutdownCommon();
  }
}

void MetalPrimitiveProcessor::CompletedSubmissionUpdated() {
  REX_PROFILE_SCOPE("gpu");
  // Nothing to do for Metal
}

void MetalPrimitiveProcessor::BeginSubmission() {
  REX_PROFILE_SCOPE("gpu");
  // Nothing to do for Metal
}

void MetalPrimitiveProcessor::BeginFrame() {
  REX_PROFILE_SCOPE("gpu");
  frame_index_buffer_pool_->Reclaim(command_processor_.GetCompletedFrame());
}

void MetalPrimitiveProcessor::EndFrame() {
  REX_PROFILE_SCOPE("gpu");
  ClearPerFrameCache();
  converted_index_buffers_.clear();
}

MTL::Buffer* MetalPrimitiveProcessor::GetConvertedIndexBuffer(size_t handle,
                                                              u64& offset_bytes_out) const {
  if (handle >= converted_index_buffers_.size()) {
    REXGPU_ERROR("Converted index buffer handle {} is out of range {}", handle,
                 converted_index_buffers_.size());
    offset_bytes_out = 0;
    return nullptr;
  }

  const ConvertedIndexBufferBinding& binding = converted_index_buffers_[handle];
  offset_bytes_out = binding.offset_bytes;
  return binding.buffer;
}

bool MetalPrimitiveProcessor::InitializeBuiltinIndexBuffer(
    size_t size_bytes, std::function<void(void*)> fill_callback) {
  REX_ASSERT(size_bytes);
  REX_ASSERT(builtin_index_buffer_ == nullptr);

  MTL::Device* device = command_processor_.GetMetalDevice();

  // Create buffer with shared storage so we can write to it
  builtin_index_buffer_ = device->newBuffer(size_bytes, MTL::ResourceStorageModeShared);
  if (!builtin_index_buffer_) {
    REXGPU_ERROR("Failed to create Metal built-in index buffer");
    return false;
  }
  builtin_index_buffer_size_ = size_bytes;

  builtin_index_buffer_->setLabel(
      NS::String::string("Xenia Built-in Index Buffer", NS::UTF8StringEncoding));

  // Fill the buffer with built-in indices
  void* buffer_data = builtin_index_buffer_->contents();
  fill_callback(buffer_data);

  // Get GPU address for binding
  builtin_index_buffer_gpu_address_ = builtin_index_buffer_->gpuAddress();

  REXGPU_INFO("Created Metal built-in index buffer ({} bytes)", size_bytes);
  return true;
}

void* MetalPrimitiveProcessor::RequestHostConvertedIndexBufferForCurrentFrame(
    xenos::IndexFormat format, u32 index_count, bool coalign_for_simd,
    u32 coalignment_original_address, size_t& driver_handle_out) {
  REX_PROFILE_SCOPE("gpu");
  size_t index_size = format == xenos::IndexFormat::kInt16 ? sizeof(u16) : sizeof(u32);
  MTL::Buffer* buffer;
  size_t offset;
  u8* mapping = frame_index_buffer_pool_->Request(
      command_processor_.GetCurrentFrame(),
      index_size * index_count + (coalign_for_simd ? REXGPU_PRIMITIVE_PROCESSOR_SIMD_SIZE : 0),
      index_size, buffer, offset);
  if (!mapping) {
    return nullptr;
  }
  if (coalign_for_simd) {
    ptrdiff_t coalignment_offset = GetSIMDCoalignmentOffset(mapping, coalignment_original_address);
    mapping += coalignment_offset;
    offset += coalignment_offset;
  }
  driver_handle_out = converted_index_buffers_.size();
  converted_index_buffers_.push_back({buffer, u64(offset)});
  return mapping;
}

}  // namespace rex::gpu::metal
