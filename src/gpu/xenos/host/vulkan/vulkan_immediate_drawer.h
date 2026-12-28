/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#pragma once

#include <cstddef>
#include <deque>
#include <memory>
#include <utility>
#include <vector>

#include "gpu/xenos/host/immediate_drawer.h"
#include "gpu/xenos/host/vulkan/ui_sampler.h"
#include "gpu/xenos/host/vulkan/vulkan_upload_buffer_pool.h"

namespace rex {
namespace gpu {
namespace vulkan {

class VulkanImmediateDrawer : public OverlayDrawer {
  struct Key {};

 public:
  explicit VulkanImmediateDrawer(Key, const VulkanDevice* vulkan_device,
                                 const UISamplerSet* ui_samplers);

  static std::unique_ptr<VulkanImmediateDrawer> Create(const VulkanDevice* vulkan_device,
                                                       const UISamplerSet* ui_samplers);

  ~VulkanImmediateDrawer();

  [[nodiscard]] Result<std::unique_ptr<gpu::OverlayTexture>> CreateTexture(
      u32 width, u32 height, gpu::OverlayTextureFilter filter, bool is_repeated,
      std::span<const u8> rgba8) override;

  void Begin(gpu::OverlayDrawContext& context, f32 width, f32 height) override;
  void BeginBatch(const gpu::OverlayBatch& batch) override;
  void Draw(const gpu::OverlayDraw& draw) override;
  void EndBatch() override;
  void End() override;

 protected:
  void OnLeavePresenter() override;

 private:
  struct PushConstants {
    struct Vertex {
      f32 coordinate_space_size_inv[2];
    } vertex;
  };

  class VulkanOverlayTexture : public gpu::OverlayTexture {
   public:
    struct Resource {
      VkImage image;
      VkDeviceMemory memory;
      VkImageView image_view;
      u32 descriptor_index;
    };

    VulkanOverlayTexture(u32 width, u32 height)
        : OverlayTexture(width, height), immediate_drawer(nullptr) {}
    ~VulkanOverlayTexture() override;

    VulkanImmediateDrawer* immediate_drawer;
    size_t immediate_drawer_index;
    Resource resource;
    size_t pending_upload_index;
    u64 last_usage_submission = 0;
  };

  struct TextureDescriptorPool {
    static constexpr u32 kDescriptorCount = 64;
    VkDescriptorPool pool;
    VkDescriptorSet sets[kDescriptorCount];
    u32 index;
    u32 unallocated_count;
    u64 recycled_bits;
    TextureDescriptorPool* unallocated_next;
    TextureDescriptorPool* recycled_next;
  };

  bool Initialize();

  bool CreatePipelinesForCurrentRenderPass();

  u32 AllocateTextureDescriptor();
  VkDescriptorSet GetTextureDescriptor(u32 descriptor_index) const;
  void FreeTextureDescriptor(u32 descriptor_index);

  bool CreateTextureResource(u32 width, u32 height, gpu::OverlayTextureFilter filter,
                             bool is_repeated, const u8* data,
                             VulkanOverlayTexture::Resource& resource_out,
                             size_t& pending_upload_index_out);
  void DestroyTextureResource(VulkanOverlayTexture::Resource& resource);
  void OnImmediateTextureDestroyed(VulkanOverlayTexture& texture);

  const VulkanDevice* vulkan_device_;
  const UISamplerSet* ui_samplers_;

  VkDescriptorSetLayout texture_descriptor_set_layout_;
  std::vector<TextureDescriptorPool*> texture_descriptor_pools_;
  TextureDescriptorPool* texture_descriptor_pool_unallocated_first_ = nullptr;
  TextureDescriptorPool* texture_descriptor_pool_recycled_first_ = nullptr;

  VulkanOverlayTexture::Resource white_texture_ = {};
  std::vector<VulkanOverlayTexture*> textures_;
  struct PendingTextureUpload {
    VulkanOverlayTexture* texture;
    VkBuffer buffer;
    VkDeviceMemory buffer_memory;
    VkImage image;
    u32 width;
    u32 height;
  };
  std::vector<PendingTextureUpload> texture_uploads_pending_;
  struct SubmittedTextureUploadBuffer {
    VkBuffer buffer;
    VkDeviceMemory buffer_memory;
    u64 submission_index;
  };
  std::deque<SubmittedTextureUploadBuffer> texture_upload_buffers_submitted_;
  std::vector<std::pair<VulkanOverlayTexture::Resource, u64>> textures_deleted_;

  std::unique_ptr<VulkanUploadBufferPool> vertex_buffer_pool_;

  VkPipelineLayout pipeline_layout_ = VK_NULL_HANDLE;

  VkFormat pipeline_framebuffer_format_ = VK_FORMAT_UNDEFINED;
  VkPipeline pipeline_triangle_ = VK_NULL_HANDLE;
  VkPipeline pipeline_line_ = VK_NULL_HANDLE;

  u64 last_paint_submission_index_ = 0;
  u64 last_completed_submission_index_ = 0;

  VkRect2D current_scissor_;
  VkPipeline current_pipeline_;
  u32 current_texture_descriptor_index_;
  bool batch_open_ = false;
  bool batch_has_index_buffer_;
};

}  // namespace vulkan
}  // namespace gpu
}  // namespace rex
