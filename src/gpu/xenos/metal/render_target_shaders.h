/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_METAL_RENDER_TARGET_SHADERS_H_
#define XENIA_GPU_METAL_RENDER_TARGET_SHADERS_H_

#include <cstdint>
#include <string>
#include <vector>

#include "gpu/xenos/host/metal/metal_api.h"

namespace rex::gpu::metal {

// The render target cache's own shaders: the ownership transfer fragment
// shaders and the EDRAM dump compute shaders, compiled with spirv2air from the
// SPIR-V of the shared emitters. Their textures, buffers and push constants are
// bound directly, not through an argument buffer and a descriptor heap.

// The transfer emitter numbers its descriptor sets densely and puts at most two
// textures in each.
constexpr u32 kTransferDescriptorSetCount = 2;
constexpr u32 kTransferBindingsPerSet = 2;

// Fragment binding slots of the transfer shaders.
constexpr u32 kTransferPushConstantBufferIndex = 0;
constexpr u32 kTransferHostDepthBufferIndex = 1;
constexpr u32 kTransferTextureCount = kTransferDescriptorSetCount * kTransferBindingsPerSet;
constexpr u32 TransferTextureIndex(u32 set, u32 binding) {
  return set * kTransferBindingsPerSet + binding;
}

// Compute binding slots of the EDRAM dump shaders. The destination is the EDRAM
// buffer, or the resolve destination for a direct resolve.
constexpr u32 kEdramDumpDestBufferIndex = 0;
constexpr u32 kEdramDumpPushConstantBufferIndex = 1;
constexpr u32 kEdramDumpSourceTextureIndex = 0;
constexpr u32 kEdramDumpStencilTextureIndex = 1;

// Each returns null and fills error_out on failure.
MTL::Function* CompileTransferFragmentFunction(MTL::Device* device, const std::vector<u32>& spirv,
                                               std::string* error_out);
// dest_set and source_set are the descriptor sets the dump shader was emitted
// with.
MTL::Function* CompileEdramDumpFunction(MTL::Device* device, const std::vector<u32>& spirv,
                                        u32 dest_set, u32 source_set, std::string* error_out);

}  // namespace rex::gpu::metal

#endif  // XENIA_GPU_METAL_RENDER_TARGET_SHADERS_H_
