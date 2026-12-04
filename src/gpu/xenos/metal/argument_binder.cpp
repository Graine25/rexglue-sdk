/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "gpu/xenos/metal/argument_binder.h"

#include <algorithm>
#include <cstring>

#include <rex/logging/log_category.h>
#include <rex/platform/perf.h>

#include "gpu/xenos/metal/command_processor.h"
#include "gpu/xenos/metal/shared_memory.h"
#include "gpu/xenos/metal/texture_cache.h"

namespace rex::gpu::metal {

MetalArgumentBinder::MetalArgumentBinder(MetalCommandProcessor& command_processor)
    : command_processor_(command_processor) {}

bool MetalArgumentBinder::Upload(const void* data, u32 size, Slice& slice_out) {
  u32 bytes = std::max(size, u32(1));
  if (!command_processor_.AcquireSpirvArgumentBufferSlice(bytes, kSliceAlignment, &slice_out.buffer,
                                                          &slice_out.offset)) {
    return false;
  }
  u8* mapping = static_cast<u8*>(slice_out.buffer->contents()) + slice_out.offset;
  if (data && size) {
    std::memcpy(mapping, data, size);
  } else {
    std::memset(mapping, 0, bytes);
  }
  return true;
}

bool MetalArgumentBinder::GatherStage(const SPIRVShader* shader, StageRange& range_out) {
  range_out.texture_start = u32(texture_heap_entries_.size());
  range_out.sampler_start = u32(sampler_heap_entries_.size());
  if (!shader) {
    return true;
  }

  MetalTextureCache* texture_cache = command_processor_.GetTextureCache();
  for (const SPIRVShader::TranslatedTextureBinding& binding :
       shader->GetTextureBindingsAfterTranslation()) {
    MTL::Texture* texture = texture_cache->GetTextureForBinding(
        binding.fetch_constant, binding.dimension, binding.is_signed != 0);
    if (!texture) {
      switch (binding.dimension) {
        case xenos::FetchOpDimension::k3DOrStacked:
          texture = texture_cache->GetNullTexture3D();
          break;
        case xenos::FetchOpDimension::kCube:
          texture = texture_cache->GetNullTextureCube();
          break;
        default:
          texture = texture_cache->GetNullTexture2D();
          break;
      }
    }
    if (!texture) {
      REXGPU_ERROR("MetalArgumentBinder: no texture for fetch constant {}",
                   u32(binding.fetch_constant));
      return false;
    }
    DescriptorRecord record;
    record.texture_id = texture->gpuResourceID()._impl;
    texture_heap_entries_.push_back(record);
    resident_textures_.push_back(texture);
  }
  range_out.texture_count = u32(texture_heap_entries_.size()) - range_out.texture_start;

  for (const SPIRVShader::SamplerBinding& binding : shader->GetSamplerBindingsAfterTranslation()) {
    MTL::SamplerState* sampler =
        texture_cache->GetOrCreateSampler(texture_cache->GetSamplerParameters(binding));
    if (!sampler) {
      sampler = command_processor_.GetNullSampler();
    }
    if (!sampler) {
      REXGPU_ERROR("MetalArgumentBinder: no sampler for fetch constant {}",
                   u32(binding.fetch_constant));
      return false;
    }
    DescriptorRecord record;
    record.sampler_id = sampler->gpuResourceID()._impl;
    sampler_heap_entries_.push_back(record);
  }
  range_out.sampler_count = u32(sampler_heap_entries_.size()) - range_out.sampler_start;
  return true;
}

bool MetalArgumentBinder::Bind(MTL::RenderCommandEncoder* encoder, const SPIRVShader* vertex_shader,
                               const SPIRVShader* pixel_shader, const Constants& constants,
                               bool memexport_used) {
  REX_PROFILE_SCOPE("MetalArgumentBinder::Bind");
  if (!encoder) {
    return false;
  }
  MetalTextureCache* texture_cache = command_processor_.GetTextureCache();
  MetalSharedMemory* shared_memory = command_processor_.GetSharedMemory();
  MTL::Buffer* shared_memory_buffer = shared_memory ? shared_memory->GetBuffer() : nullptr;
  if (!texture_cache || !shared_memory_buffer) {
    return false;
  }

  texture_heap_entries_.clear();
  sampler_heap_entries_.clear();
  resident_textures_.clear();

  const SPIRVShader* stage_shaders[kStageCount] = {};
  stage_shaders[kStageVertex] = vertex_shader;
  stage_shaders[kStagePixel] = pixel_shader;
  StageRange stage_ranges[kStageCount];
  for (u32 stage = 0; stage < kStageCount; ++stage) {
    if (!GatherStage(stage_shaders[stage], stage_ranges[stage])) {
      return false;
    }
  }

  Slice texture_heap, sampler_heap;
  if (!Upload(texture_heap_entries_.data(),
              u32(texture_heap_entries_.size() * sizeof(DescriptorRecord)), texture_heap) ||
      !Upload(sampler_heap_entries_.data(),
              u32(sampler_heap_entries_.size() * sizeof(DescriptorRecord)), sampler_heap)) {
    REXGPU_ERROR("MetalArgumentBinder: failed to allocate the descriptor heaps");
    return false;
  }

  // One two-uint32 record per binding of the stage's descriptor set, textures
  // then samplers, holding the heap index in the first uint32 for a texture and
  // in the second for a sampler.
  Slice stage_index_buffers[kStageCount];
  for (u32 stage = 0; stage < kStageCount; ++stage) {
    const StageRange& range = stage_ranges[stage];
    size_t entry_count = std::max(size_t(range.texture_count + range.sampler_count), size_t(1));
    stage_indices_.assign(entry_count * 2, 0);
    for (u32 i = 0; i < range.texture_count; ++i) {
      stage_indices_[size_t(i) * 2] = range.texture_start + i;
    }
    for (u32 j = 0; j < range.sampler_count; ++j) {
      stage_indices_[(size_t(range.texture_count) + j) * 2 + 1] = range.sampler_start + j;
    }
    if (!Upload(stage_indices_.data(), u32(stage_indices_.size() * sizeof(u32)),
                stage_index_buffers[stage])) {
      REXGPU_ERROR("MetalArgumentBinder: failed to allocate a texture index buffer");
      return false;
    }
  }

  constexpr size_t kConstantCount = 5;
  const ConstantBlock* constant_blocks[kConstantCount] = {
      &constants.system,    &constants.float_vertex, &constants.float_pixel,
      &constants.bool_loop, &constants.fetch,
  };
  Slice constant_slices[kConstantCount];
  for (size_t i = 0; i < kConstantCount; ++i) {
    if (!Upload(constant_blocks[i]->data, constant_blocks[i]->size, constant_slices[i])) {
      REXGPU_ERROR("MetalArgumentBinder: failed to allocate a constant buffer");
      return false;
    }
  }

  // Zero filled, so the addresses spirv2air doesn't read stay zero.
  Slice argument_buffer;
  if (!Upload(nullptr, kArgumentBufferSize, argument_buffer)) {
    REXGPU_ERROR("MetalArgumentBinder: failed to allocate the argument buffer");
    return false;
  }
  u8* argument_buffer_mapping =
      static_cast<u8*>(argument_buffer.buffer->contents()) + argument_buffer.offset;
  auto slice_address = [](const Slice& layer) -> u64 {
    return u64(layer.buffer->gpuAddress()) + u64(layer.offset);
  };
  auto write_address = [&](u32 offset, u64 address) {
    std::memcpy(argument_buffer_mapping + offset, &address, sizeof(address));
  };
  for (size_t i = 0; i < kConstantCount; ++i) {
    write_address(kConstantBuffersOffset + u32(i * sizeof(u64)), slice_address(constant_slices[i]));
  }
  u64 shared_memory_address = u64(shared_memory_buffer->gpuAddress());
  write_address(kSharedMemoryReadOffset, shared_memory_address);
  write_address(kSharedMemoryWriteOffset, shared_memory_address);
  write_address(kTextureIndicesVertexOffset, slice_address(stage_index_buffers[kStageVertex]));
  write_address(kTextureIndicesPixelOffset, slice_address(stage_index_buffers[kStagePixel]));

  // A tessellated draw's domain shader is its vertex function, so every draw
  // binds the vertex and fragment stages alike.
  auto bind_all_stages = [&](const Slice& layer, u32 index) {
    encoder->setVertexBuffer(layer.buffer, layer.offset, NS::UInteger(index));
    encoder->setFragmentBuffer(layer.buffer, layer.offset, NS::UInteger(index));
  };
  bind_all_stages(texture_heap, kTextureHeapBufferIndex);
  bind_all_stages(sampler_heap, kSamplerHeapBufferIndex);
  bind_all_stages(argument_buffer, kArgumentBufferIndex);

  // Binding covers only the three buffers above; everything the shaders reach
  // through a GPU address has to be made resident explicitly.
  auto use_slice = [&](const Slice& layer) {
    command_processor_.UseRenderEncoderResource(layer.buffer, MTL::ResourceUsageRead);
  };
  use_slice(texture_heap);
  use_slice(sampler_heap);
  use_slice(argument_buffer);
  for (const Slice& layer : constant_slices) {
    use_slice(layer);
  }
  for (const Slice& layer : stage_index_buffers) {
    use_slice(layer);
  }
  MTL::ResourceUsage shared_memory_usage = MTL::ResourceUsageRead;
  if (memexport_used) {
    shared_memory_usage |= MTL::ResourceUsageWrite;
  }
  command_processor_.UseRenderEncoderResource(shared_memory_buffer, shared_memory_usage);
  for (MTL::Texture* texture : resident_textures_) {
    command_processor_.UseRenderEncoderResource(texture, MTL::ResourceUsageRead);
  }
  return true;
}

}  // namespace rex::gpu::metal
