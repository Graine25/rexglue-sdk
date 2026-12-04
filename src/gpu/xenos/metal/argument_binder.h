/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_METAL_ARGUMENT_BINDER_H_
#define XENIA_GPU_METAL_ARGUMENT_BINDER_H_

#include <cstdint>
#include <vector>

#include "gpu/xenos/pipeline/shader/spirv.h"
#include "gpu/xenos/host/metal/metal_api.h"

namespace rex::gpu::metal {

class MetalCommandProcessor;

// Binds one draw's resources in the default graphics layout of spirv2air
// (thirdparty/spirv2air/docs/bindings.md). The guest shaders take every buffer
// address from a top-level argument buffer and reach textures and samplers by
// indexing two descriptor heaps, so nothing lands in a Metal texture or sampler
// slot.
class MetalArgumentBinder {
 public:
  // Buffer slots, the same in every stage.
  static constexpr u32 kTextureHeapBufferIndex = 0;
  static constexpr u32 kSamplerHeapBufferIndex = 1;
  static constexpr u32 kArgumentBufferIndex = 2;

  // Byte offsets of the 64-bit GPU addresses in the top-level argument buffer.
  // The five constant buffers of the translator's constants descriptor set
  // follow each other from offset 0, in binding order.
  static constexpr u32 kConstantBuffersOffset = 0;
  static constexpr u32 kSharedMemoryReadOffset = 48;
  static constexpr u32 kSharedMemoryWriteOffset = 56;
  static constexpr u32 kTextureIndicesVertexOffset = 64;
  static constexpr u32 kTextureIndicesPixelOffset = 72;
  static constexpr u32 kArgumentBufferSize = 80;

  // A record of either descriptor heap. spirv2air reads a texture's resource ID
  // at byte 8 of a texture heap record and a sampler's at byte 0 of a sampler
  // heap record.
  struct DescriptorRecord {
    u64 sampler_id = 0;
    u64 texture_id = 0;
    u64 reserved = 0;
  };
  static_assert(sizeof(DescriptorRecord) == 24, "spirv2air reads 24-byte descriptor records");

  // One constant buffer's contents, copied into a transient slice whose GPU
  // address goes into the argument buffer.
  struct ConstantBlock {
    const void* data = nullptr;
    u32 size = 0;
  };
  // The guest constant buffers, in binding order.
  struct Constants {
    ConstantBlock system;
    ConstantBlock float_vertex;
    ConstantBlock float_pixel;
    ConstantBlock bool_loop;
    ConstantBlock fetch;
  };

  explicit MetalArgumentBinder(MetalCommandProcessor& command_processor);

  // Writes this draw's descriptor heaps, per-stage index buffers and top-level
  // argument buffer, binds them to the stages the pipeline runs and makes
  // everything they reference resident.
  // TODO(macos): reuse the previous draw's slices when nothing they hold
  // changed, instead of re-uploading roughly 10 KB per draw. Needs the reuse
  // cache dropped whenever the transient pool's pages can be recycled.
  bool Bind(MTL::RenderCommandEncoder* encoder, const SPIRVShader* vertex_shader,
            const SPIRVShader* pixel_shader, const Constants& constants, bool memexport_used);

 private:
  static constexpr u32 kStageVertex = 0;
  static constexpr u32 kStagePixel = 1;
  static constexpr u32 kStageCount = 2;
  // Slices are bound as buffer offsets and read back as constant buffer
  // addresses, so 256 covers both alignment requirements on every Mac.
  static constexpr u32 kSliceAlignment = 256;

  struct Slice {
    MTL::Buffer* buffer = nullptr;
    NS::UInteger offset = 0;
  };
  // Where a stage's descriptors start in the heaps both stages share.
  struct StageRange {
    u32 texture_start = 0;
    u32 texture_count = 0;
    u32 sampler_start = 0;
    u32 sampler_count = 0;
  };

  // Copies size bytes into a fresh transient slice, zero filling when there is
  // nothing to copy so the slot still points at readable memory.
  bool Upload(const void* data, u32 size, Slice& slice_out);
  // Appends a stage's textures and samplers to the heap entries.
  bool GatherStage(const SPIRVShader* shader, StageRange& range_out);

  MetalCommandProcessor& command_processor_;

  // Rebuilt per draw. Members rather than locals to keep the allocations.
  std::vector<DescriptorRecord> texture_heap_entries_;
  std::vector<DescriptorRecord> sampler_heap_entries_;
  std::vector<MTL::Texture*> resident_textures_;
  std::vector<u32> stage_indices_;
};

}  // namespace rex::gpu::metal

#endif  // XENIA_GPU_METAL_ARGUMENT_BINDER_H_
