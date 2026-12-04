/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "gpu/xenos/metal/render_target_shaders.h"

#include <dispatch/dispatch.h>

#include <utility>

#include <spirv2air.h>

namespace rex::gpu::metal {

namespace {

MTL::Function* CompileDirectFunction(MTL::Device* device, const std::vector<u32>& spirv,
                                     const spirv2air::Options& options, std::string* error_out) {
  spirv2air::Result result = spirv2air::translate(spirv.data(), spirv.size(), options);
  if (!result.ok()) {
    *error_out = "spirv2air: " + result.error;
    return nullptr;
  }
  NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
  dispatch_data_t data = dispatch_data_create(result.metallib.data(), result.metallib.size(),
                                              nullptr, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
  NS::Error* error = nullptr;
  MTL::Library* library = device->newLibrary(data, &error);
  dispatch_release(data);
  MTL::Function* function = nullptr;
  if (!library) {
    *error_out = error && error->localizedDescription()
                     ? error->localizedDescription()->utf8String()
                     : "unknown Metal library error";
  } else {
    function = library->newFunction(NS::String::string("main", NS::UTF8StringEncoding));
    if (!function) {
      *error_out = "no function named main";
    }
    library->release();
  }
  pool->release();
  return function;
}

}  // namespace

MTL::Function* CompileTransferFragmentFunction(MTL::Device* device, const std::vector<u32>& spirv,
                                               std::string* error_out) {
  spirv2air::Options options;
  options.directBindings = true;
  options.pushConstantBuffer = int(kTransferPushConstantBufferIndex);
  for (u32 set = 0; set < kTransferDescriptorSetCount; ++set) {
    for (u32 binding = 0; binding < kTransferBindingsPerSet; ++binding) {
      spirv2air::ResourceBinding resource_binding;
      resource_binding.set = set;
      resource_binding.binding = binding;
      // The host depth source is the only buffer, and it declares the lowest
      // descriptor set, so it is always set 0 binding 0.
      resource_binding.buffer = kTransferHostDepthBufferIndex;
      resource_binding.texture = TransferTextureIndex(set, binding);
      options.bindings.push_back(resource_binding);
    }
  }
  return CompileDirectFunction(device, spirv, options, error_out);
}

MTL::Function* CompileEdramDumpFunction(MTL::Device* device, const std::vector<u32>& spirv,
                                        u32 dest_set, u32 source_set, std::string* error_out) {
  spirv2air::Options options;
  options.pushConstantBuffer = int(kEdramDumpPushConstantBufferIndex);
  spirv2air::ResourceBinding dest;
  dest.set = dest_set;
  dest.binding = 0;
  dest.buffer = kEdramDumpDestBufferIndex;
  options.bindings.push_back(dest);
  spirv2air::ResourceBinding source;
  source.set = source_set;
  source.binding = 0;
  source.texture = kEdramDumpSourceTextureIndex;
  options.bindings.push_back(source);
  spirv2air::ResourceBinding stencil;
  stencil.set = source_set;
  stencil.binding = 1;
  stencil.texture = kEdramDumpStencilTextureIndex;
  options.bindings.push_back(stencil);
  return CompileDirectFunction(device, spirv, options, error_out);
}

}  // namespace rex::gpu::metal
