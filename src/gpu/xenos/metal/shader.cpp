/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "gpu/xenos/metal/shader.h"

#include <cstddef>
#include <vector>

#include <spirv2air.h>

#include <rex/logging/log_category.h>

namespace rex::gpu::metal {

MetalShader::MetalShader(xenos::ShaderType shader_type, u64 ucode_data_hash,
                         const u32* ucode_dwords, size_t ucode_dword_count,
                         std::endian ucode_source_endian)
    : SPIRVShader(shader_type, ucode_data_hash, ucode_dwords, ucode_dword_count,
                  ucode_source_endian) {}

Shader::Translation* MetalShader::CreateTranslationInstance(u64 modification) {
  return new MetalTranslation(*this, modification);
}

MetalShader::MetalTranslation::~MetalTranslation() {
  if (metal_function_) {
    metal_function_->release();
    metal_function_ = nullptr;
  }
  if (metal_library_) {
    metal_library_->release();
    metal_library_ = nullptr;
  }
}

bool MetalShader::MetalTranslation::CompileToAir(MTL::Device* device) {
  if (metal_function_) {
    return true;
  }
  if (!device) {
    return false;
  }

  const std::vector<u8>& spirv = GetTranslatedBinary();
  if (spirv.empty() || (spirv.size() % sizeof(u32)) != 0) {
    REXGPU_ERROR("MetalShader: shader {:016X} has no usable SPIR-V",
                 GetShader().GetUcodeDataHash());
    return false;
  }

  const char* stage_name = GetShader().GetType() == xenos::ShaderType::kVertex ? "vertex" : "pixel";
  spirv2air::Options options;
  // Halves pack by truncation, finite overflow saturating at the largest finite
  // half, as XeniOS packs them.
  options.halfPackingRounding = spirv2air::HalfPackingRounding::TowardZero;
  spirv2air::Result result = spirv2air::translate(reinterpret_cast<const u32*>(spirv.data()),
                                                  spirv.size() / sizeof(u32), options);
  if (!result.ok()) {
    REXGPU_ERROR(
        "MetalShader: spirv2air can't translate {} shader {:016X} modification {:016X}: {}",
        stage_name, GetShader().GetUcodeDataHash(), GetModification(), result.error);
    return false;
  }

  NS::Error* error = nullptr;
  dispatch_data_t metallib_data = dispatch_data_create(
      result.metallib.data(), result.metallib.size(), nullptr, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
  metal_library_ = device->newLibrary(metallib_data, &error);
  dispatch_release(metallib_data);
  if (!metal_library_) {
    REXGPU_ERROR("MetalShader: could not create the Metal library for shader {:016X}: {}",
                 GetShader().GetUcodeDataHash(),
                 error ? error->localizedDescription()->utf8String() : "unknown");
    return false;
  }

  // spirv2air names every entry point main.
  metal_function_ = metal_library_->newFunction(NS::String::string("main", NS::UTF8StringEncoding));
  if (!metal_function_) {
    REXGPU_ERROR("MetalShader: shader {:016X} has no main function in its library",
                 GetShader().GetUcodeDataHash());
    metal_library_->release();
    metal_library_ = nullptr;
    return false;
  }

  REXGPU_DEBUG("MetalShader: compiled {} shader {:016X} ({}B SPIR-V, {}B AIR)", stage_name,
               GetShader().GetUcodeDataHash(), spirv.size(), result.metallib.size());
  return true;
}

}  // namespace rex::gpu::metal
