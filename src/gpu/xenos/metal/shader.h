/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_METAL_SHADER_H_
#define XENIA_GPU_METAL_SHADER_H_

#include <cstdint>

#include "gpu/xenos/pipeline/shader/spirv.h"
#include "gpu/xenos/host/metal/metal_api.h"

namespace rex::gpu::metal {

// Metal guest shader. spirv2air compiles the SPIR-V of each translation to AIR,
// with resources in the argument buffer layout that MetalArgumentBinder fills.
class MetalShader : public SPIRVShader {
 public:
  MetalShader(xenos::ShaderType shader_type, u64 ucode_data_hash, const u32* ucode_dwords,
              size_t ucode_dword_count, std::endian ucode_source_endian = std::endian::big);

  class MetalTranslation : public SPIRVTranslation {
   public:
    MetalTranslation(MetalShader& shader, u64 modification)
        : SPIRVTranslation(shader, modification) {}
    ~MetalTranslation();

    // Compiles the SPIR-V binary (already in GetTranslatedBinary()) to a Metal
    // library with spirv2air and looks up its entry point. False, logged, for a
    // shader using something spirv2air doesn't support.
    bool CompileToAir(MTL::Device* device);

    MTL::Function* GetMetalFunction() const { return metal_function_; }

   private:
    MTL::Library* metal_library_ = nullptr;
    MTL::Function* metal_function_ = nullptr;
  };

 protected:
  Translation* CreateTranslationInstance(u64 modification) override;
};

}  // namespace rex::gpu::metal

#endif  // XENIA_GPU_METAL_SHADER_H_
