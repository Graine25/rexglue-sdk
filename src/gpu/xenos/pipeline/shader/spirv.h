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

#include <atomic>
#include <vector>

#include "gpu/xenos/pipeline/shader/shader.h"
#include <rex/xenos/state.h>
#include "gpu/xenos/pipeline/shader/spirv_translator.h"
#include <rex/xenos/fetch.h>

namespace rex::gpu {

class SPIRVShaderTranslator;

class SPIRVShader : public Shader {
 public:
  class SPIRVTranslation : public Translation {
   public:
    explicit SPIRVTranslation(SPIRVShader& shader, u64 modification)
        : Translation(shader, modification) {}
  };

  explicit SPIRVShader(xenos::ShaderType shader_type, u64 ucode_data_hash, const u32* ucode_dwords,
                       size_t ucode_dword_count,
                       std::endian ucode_source_endian = std::endian::big);

  // Resource bindings are gathered after the successful translation of any
  // modification for simplicity of translation (and they don't depend on
  // modification bits).

  struct TranslatedTextureBinding {
    u32 fetch_constant : 5;
    // Stacked and 3D are separate TextureBindings.
    xenos::FetchOpDimension dimension : 2;
    u32 is_signed : 1;
  };
  // Safe to hash and compare with memcmp for layout hashing.
  const std::vector<TranslatedTextureBinding>& GetTextureBindingsAfterTranslation() const {
    return spirv_texture_bindings_;
  }
  u32 GetUsedTextureMaskAfterTranslation() const { return used_texture_mask_; }

  struct SamplerBinding {
    u32 fetch_constant : 5;
    xenos::TextureFilter mag_filter : 2;
    xenos::TextureFilter min_filter : 2;
    xenos::TextureFilter mip_filter : 2;
    xenos::AnisoFilter aniso_filter : 3;
  };
  const std::vector<SamplerBinding>& GetSamplerBindingsAfterTranslation() const {
    return sampler_bindings_;
  }

  // True once a translation has gathered the resource bindings above. Set with
  // release ordering after the binding vectors are filled (which may happen on
  // a pipeline creation thread), so a draw-thread reader that sees this true
  // (acquire) is guaranteed the bindings are fully written and immutable.
  bool bindings_ready() const { return bindings_ready_.load(std::memory_order_acquire); }

 protected:
  Translation* CreateTranslationInstance(u64 modification) override;

 private:
  friend class SPIRVShaderTranslator;

  std::atomic_flag bindings_setup_entered_ = ATOMIC_FLAG_INIT;
  std::atomic<bool> bindings_ready_{false};
  std::vector<TranslatedTextureBinding> spirv_texture_bindings_;
  std::vector<SamplerBinding> sampler_bindings_;
  u32 used_texture_mask_ = 0;
};

}  // namespace rex::gpu
