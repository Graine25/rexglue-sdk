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
#include <cstdint>
#include <mutex>

#include "gpu/xenos/pipeline/shader/spirv.h"
#include <rex/xenos/state.h>
#include "gpu/xenos/host/vulkan/vulkan_device.h"

namespace rex::gpu::vulkan {

class VulkanShader : public SPIRVShader {
 public:
  class VulkanTranslation : public SPIRVTranslation {
   public:
    explicit VulkanTranslation(VulkanShader& shader, u64 modification)
        : SPIRVTranslation(shader, modification) {}
    ~VulkanTranslation() override;

    VkShaderModule GetOrCreateShaderModule();
    VkShaderModule GetShaderModule() const { return shader_module_; }

    // Replace the translated binary with an optimized version.
    // Must be called before GetOrCreateShaderModule() creates the module.
    void SetOptimizedBinary(std::vector<u8>&& binary) { translated_binary_ = std::move(binary); }

   private:
    VkShaderModule shader_module_ = VK_NULL_HANDLE;
    std::mutex shader_module_mutex_;
  };

  explicit VulkanShader(const vulkan::VulkanDevice* vulkan_device, xenos::ShaderType shader_type,
                        u64 ucode_data_hash, const u32* ucode_dwords, size_t ucode_dword_count,
                        std::endian ucode_source_endian = std::endian::big);

  // For owning subsystem like the pipeline cache, accessors for unique
  // identifiers (used instead of hashes to make sure collisions can't happen)
  // of binding layouts used by the shader, for invalidation if a shader with an
  // incompatible layout has been bound.
  size_t GetTextureBindingLayoutUserUID() const { return texture_binding_layout_user_uid_; }
  size_t GetSamplerBindingLayoutUserUID() const { return sampler_binding_layout_user_uid_; }
  // Modifications of the same shader can be translated on different threads.
  // The "set" function must only be called if "enter" returned true - these are
  // set up only once.
  bool EnterBindingLayoutUserUIDSetup() { return !binding_layout_user_uids_set_up_.test_and_set(); }
  void SetTextureBindingLayoutUserUID(size_t uid) { texture_binding_layout_user_uid_ = uid; }
  void SetSamplerBindingLayoutUserUID(size_t uid) { sampler_binding_layout_user_uid_ = uid; }

 protected:
  Translation* CreateTranslationInstance(u64 modification) override;

 private:
  const vulkan::VulkanDevice* vulkan_device_;

  std::atomic_flag binding_layout_user_uids_set_up_ = ATOMIC_FLAG_INIT;
  size_t texture_binding_layout_user_uid_ = 0;
  size_t sampler_binding_layout_user_uid_ = 0;
};

}  // namespace rex::gpu::vulkan
