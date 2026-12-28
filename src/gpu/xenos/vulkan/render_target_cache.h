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

#ifndef XXH_INLINE_ALL
#define XXH_INLINE_ALL
#endif
#include <xxhash.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <type_traits>
#include <unordered_map>
#include <utility>

#include "gpu/xenos/pipeline/render_target/cache.h"
#include "gpu/xenos/pipeline/render_target/edram_dump_shader.h"
#include "gpu/xenos/vulkan/interlock_render_passes.h"
#include "gpu/xenos/vulkan/shared_memory.h"
#include "gpu/xenos/vulkan/texture_cache.h"
#include <rex/xenos/format.h>
#include <rex/xenos/state.h>
#include <rex/hash.h>
#include "gpu/xenos/host/vulkan/single_layout_descriptor_set_pool.h"
#include "gpu/xenos/host/vulkan/vulkan_upload_buffer_pool.h"

namespace rex::gpu::vulkan {

class VulkanCommandProcessor;

class VulkanRenderTargetCache final : public RenderTargetCache {
 public:
  union RenderPassKey {
    struct {
      xenos::MSAASamples msaa_samples : xenos::kMSAASamplesBits;
      u32 depth_and_color_used : 1 + xenos::kMaxColorRenderTargets;
      xenos::DepthRenderTargetFormat depth_format : xenos::kDepthRenderTargetFormatBits;
      xenos::ColorRenderTargetFormat color_0_view_format : xenos::kColorRenderTargetFormatBits;
      xenos::ColorRenderTargetFormat color_1_view_format : xenos::kColorRenderTargetFormatBits;
      xenos::ColorRenderTargetFormat color_2_view_format : xenos::kColorRenderTargetFormatBits;
      xenos::ColorRenderTargetFormat color_3_view_format : xenos::kColorRenderTargetFormatBits;
      u32 color_rts_use_transfer_formats : 1;
      u32 padding : 7;
    };
    u32 key = 0;
    using Hasher = rex::KeyHasher<RenderPassKey>;
    bool operator==(const RenderPassKey& other_key) const { return key == other_key.key; }
    bool operator!=(const RenderPassKey& other_key) const { return !(*this == other_key); }
    bool operator<(const RenderPassKey& other_key) const { return key < other_key.key; }
  };
  static_assert(std::is_trivially_copyable_v<RenderPassKey> &&
                std::has_unique_object_representations_v<RenderPassKey>);
  REX_STATIC_ASSERT_SIZE(RenderPassKey, sizeof(u32));

  struct Framebuffer {
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkExtent2D host_extent{};
    Framebuffer() = default;
    Framebuffer(VkFramebuffer framebuffer, const VkExtent2D& host_extent)
        : framebuffer(framebuffer), host_extent(host_extent) {}
  };

  VulkanRenderTargetCache(const xenos::RegisterFile& register_file, const XenosSettings& settings,
                          IPhysicalMemory& memory, const SharedMemory& shared_memory,
                          u32 draw_resolution_scale_x, u32 draw_resolution_scale_y,
                          VulkanCommandProcessor& command_processor);
  ~VulkanRenderTargetCache();

  bool Initialize(u32 shared_memory_binding_count);
  void Shutdown(bool from_destructor = false);
  void ClearCache() override;

  void CompletedSubmissionUpdated();
  void EndSubmission();

  Path GetPath() const override { return path_; }

  VkBuffer GetEDRAMBuffer() const { return edram_buffer_; }

  bool Resolve(IPhysicalMemory& memory, VulkanSharedMemory& shared_memory,
               VulkanTextureCache& texture_cache, u32& written_address_out,
               u32& written_length_out);

  bool Update(bool is_rasterization_done, xenos::reg::RB_DEPTHCONTROL normalized_depth_control,
              u32 normalized_color_mask, const Shader& vertex_shader,
              const Shader* pixel_shader) override;
  RenderPassKey GetLastUpdateRenderPassKey() const { return last_update_render_pass_key_; }
  VkRenderPass GetLastUpdateRenderPass() const { return last_update_render_pass_; }
  const Framebuffer* GetLastUpdateFramebuffer() const { return last_update_framebuffer_; }
  void GetLastUpdateRenderingAttachments(VkRenderingAttachmentInfo* color_attachments,
                                         u32* color_attachment_count_out,
                                         VkRenderingAttachmentInfo* depth_attachment,
                                         VkRenderingAttachmentInfo* stencil_attachment) const;

  bool IsFixedRG16TruncatedToMinus1To1() const;
  bool IsFixedRGBA16TruncatedToMinus1To1() const;
  bool IsGammaRenderTargetAsUnorm16() const { return gamma_render_target_as_unorm16_; }

  bool IsDepthUnorm24VulkanFormatSupported() const {
    return depth_unorm24_vulkan_format_supported_;
  }
  bool IsDepthFloat24Rounded() const { return depth_float24_round_; }
  bool IsDepthFloat24ConvertedInPixelShader() const {
    return depth_float24_convert_in_pixel_shader_;
  }

  bool IsMSAA2xAttachmentsSupported() const { return msaa_2x_attachments_supported_; }
  bool IsMSAA2xNoAttachmentsSupported() const { return msaa_2x_no_attachments_supported_; }
  bool IsMSAA2xSupported(bool subpass_has_attachments) const {
    return subpass_has_attachments ? msaa_2x_attachments_supported_
                                   : msaa_2x_no_attachments_supported_;
  }

  bool IsPixelShaderInterlockQuadSwapUsed() const { return fsi_quad_swaps_; }

  VkRenderPass GetHostRenderTargetsRenderPass(RenderPassKey key);
  VkRenderPass GetPixelShaderInterlockRenderPass(xenos::MSAASamples msaa_samples) const {
    REX_ASSERT(GetPath() == Path::kPixelShaderInterlock);
    return fsi_render_passes_[gpu::vulkan::GetInterlockRenderPassIndex(
        fsi_variable_multisample_rate_, msaa_samples)];
  }

  VkFormat GetDepthVulkanFormat(xenos::DepthRenderTargetFormat format) const;
  VkFormat GetColorVulkanFormat(xenos::ColorRenderTargetFormat format) const;
  VkFormat GetColorOwnershipTransferVulkanFormat(
      xenos::ColorRenderTargetFormat format,
      xenos::MSAASamples msaa_samples = xenos::MSAASamples::k1X,
      bool* is_integer_out = nullptr) const;

 protected:
  u32 GetMaxRenderTargetWidth() const override;
  u32 GetMaxRenderTargetHeight() const override;

  std::unique_ptr<RenderTarget> CreateRenderTarget(RenderTargetKey key) override;
  u64 GetRenderTargetUseFrame() const override;
  void RenderTargetReused(RenderTarget& render_target, RenderTargetKey old_key) override;

  bool IsHostDepthEncodingDifferent(xenos::DepthRenderTargetFormat format) const override;

  bool IsStencilTransferredByBitDraws() const override;

  bool IsGammaFormatHostStorageSeparate() const override;

  void RequestPixelShaderInterlockBarrier() override;

 private:
  enum class EDRAMBufferUsage : u8 {
    kFragmentRead,
    kFragmentReadWrite,
    kComputeRead,
    kComputeWrite,
    kTransferRead,
    kTransferWrite,
  };

  enum class EDRAMBufferModificationStatus : u8 {
    kUnmodified,
    kViaFragmentShaderInterlock,
    kViaUnordered,
  };

  enum ResolveCopyDescriptorSet : u8 {
    kResolveCopyDescriptorSetEDRAM,
    kResolveCopyDescriptorSetDest,

    kResolveCopyDescriptorSetCount,
  };

  struct ResolveCopyShaderCode {
    const u32* unscaled;
    size_t unscaled_size_bytes;
    const u32* scaled;
    size_t scaled_size_bytes;
  };

  static void GetEDRAMBufferUsageMasks(EDRAMBufferUsage usage, VkPipelineStageFlags& stage_mask_out,
                                       VkAccessFlags& access_mask_out);
  bool IsColor16FormatFloatLike(xenos::ColorRenderTargetFormat format) const;
  void UseEDRAMBuffer(EDRAMBufferUsage new_usage);
  void MarkEDRAMBufferModified(EDRAMBufferModificationStatus modification_status =
                                   EDRAMBufferModificationStatus::kViaUnordered);
  void CommitEDRAMBufferShaderWrites(
      EDRAMBufferModificationStatus commit_status =
          EDRAMBufferModificationStatus::kViaFragmentShaderInterlock);

  VulkanCommandProcessor& command_processor_;

  Path path_ = Path::kHostRenderTargets;

  VkDescriptorSetLayout descriptor_set_layout_storage_buffer_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout descriptor_set_layout_sampled_image_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout descriptor_set_layout_sampled_image_x2_ = VK_NULL_HANDLE;

  std::unique_ptr<gpu::vulkan::SingleLayoutDescriptorSetPool> descriptor_set_pool_sampled_image_;
  std::unique_ptr<gpu::vulkan::SingleLayoutDescriptorSetPool> descriptor_set_pool_sampled_image_x2_;

  VkDeviceMemory edram_buffer_memory_ = VK_NULL_HANDLE;
  VkBuffer edram_buffer_ = VK_NULL_HANDLE;
  EDRAMBufferUsage edram_buffer_usage_;
  EDRAMBufferModificationStatus edram_buffer_modification_status_ =
      EDRAMBufferModificationStatus::kUnmodified;
  VkDescriptorPool edram_storage_buffer_descriptor_pool_ = VK_NULL_HANDLE;
  VkDescriptorSet edram_storage_buffer_descriptor_set_;

  VkPipelineLayout resolve_copy_pipeline_layout_ = VK_NULL_HANDLE;
  static const ResolveCopyShaderCode
      kResolveCopyShaders[static_cast<size_t>(draw_state::ResolveCopyShaderIndex::kCount)];
  std::array<VkPipeline, static_cast<size_t>(draw_state::ResolveCopyShaderIndex::kCount)>
      resolve_copy_pipelines_{};

  RenderPassKey last_update_render_pass_key_;
  VkRenderPass last_update_render_pass_ = VK_NULL_HANDLE;
  u32 last_update_framebuffer_pitch_tiles_at_32bpp_ = 0;
  const RenderTarget* last_update_framebuffer_attachments_[1 + xenos::kMaxColorRenderTargets] = {};
  const Framebuffer* last_update_framebuffer_ = VK_NULL_HANDLE;

  class VulkanRenderTarget final : public RenderTarget {
   public:
    static constexpr VkPipelineStageFlags kColorDrawStageMask =
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    static constexpr VkAccessFlags kColorDrawAccessMask =
        VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    static constexpr VkImageLayout kColorDrawLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    static constexpr VkPipelineStageFlags kDepthDrawStageMask =
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    static constexpr VkAccessFlags kDepthDrawAccessMask =
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    static constexpr VkImageLayout kDepthDrawLayout =
        VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VulkanRenderTarget(RenderTargetKey key, VulkanRenderTargetCache& render_target_cache,
                       VkImage image, VkDeviceMemory memory, VkImageView view_depth_color,
                       VkImageView view_depth_stencil, VkImageView view_stencil,
                       VkImageView view_srgb, VkImageView view_color_transfer_separate,
                       size_t descriptor_set_index_transfer_source)
        : RenderTarget(key),
          render_target_cache_(render_target_cache),
          image_(image),
          memory_(memory),
          view_depth_color_(view_depth_color),
          view_depth_stencil_(view_depth_stencil),
          view_stencil_(view_stencil),
          view_srgb_(view_srgb),
          view_color_transfer_separate_(view_color_transfer_separate),
          descriptor_set_index_transfer_source_(descriptor_set_index_transfer_source) {}
    ~VulkanRenderTarget();

    VkImage GetImage() const { return image_; }

    VkImageView GetViewDepthColor() const { return view_depth_color_; }
    VkImageView GetViewDepthStencil() const { return view_depth_stencil_; }
    VkImageView GetViewColorTransferSeparate() const { return view_color_transfer_separate_; }
    VkImageView GetViewColorTransfer() const {
      return view_color_transfer_separate_ != VK_NULL_HANDLE ? view_color_transfer_separate_
                                                             : view_depth_color_;
    }
    VkDescriptorSet GetDescriptorSetTransferSource() const {
      gpu::vulkan::SingleLayoutDescriptorSetPool& descriptor_set_pool =
          GetKey().is_depth ? *render_target_cache_.descriptor_set_pool_sampled_image_x2_
                            : *render_target_cache_.descriptor_set_pool_sampled_image_;
      return descriptor_set_pool.GetDescriptorSet(descriptor_set_index_transfer_source_);
    }

    static void GetDrawUsage(bool is_depth, VkPipelineStageFlags* stage_mask_out,
                             VkAccessFlags* access_mask_out, VkImageLayout* layout_out) {
      if (stage_mask_out) {
        *stage_mask_out = is_depth ? kDepthDrawStageMask : kColorDrawStageMask;
      }
      if (access_mask_out) {
        *access_mask_out = is_depth ? kDepthDrawAccessMask : kColorDrawAccessMask;
      }
      if (layout_out) {
        *layout_out = is_depth ? kDepthDrawLayout : kColorDrawLayout;
      }
    }
    void GetDrawUsage(VkPipelineStageFlags* stage_mask_out, VkAccessFlags* access_mask_out,
                      VkImageLayout* layout_out) const {
      GetDrawUsage(GetKey().is_depth, stage_mask_out, access_mask_out, layout_out);
    }
    VkPipelineStageFlags GetCurrentStageMask() const { return current_stage_mask_; }
    VkAccessFlags GetCurrentAccessMask() const { return current_access_mask_; }
    VkImageLayout GetCurrentLayout() const { return current_layout_; }
    void SetUsage(VkPipelineStageFlags stage_mask, VkAccessFlags access_mask,
                  VkImageLayout layout) {
      current_stage_mask_ = stage_mask;
      current_access_mask_ = access_mask;
      current_layout_ = layout;
    }

   private:
    VulkanRenderTargetCache& render_target_cache_;

    VkImage image_;
    VkDeviceMemory memory_;

    VkImageView view_depth_color_;
    VkImageView view_depth_stencil_;
    VkImageView view_stencil_;
    VkImageView view_srgb_;
    VkImageView view_color_transfer_separate_;

    size_t descriptor_set_index_transfer_source_;

    VkPipelineStageFlags current_stage_mask_ = 0;
    VkAccessFlags current_access_mask_ = 0;
    VkImageLayout current_layout_ = VK_IMAGE_LAYOUT_UNDEFINED;
  };

  struct FramebufferKey {
    RenderPassKey render_pass_key;

    u32 pitch_tiles_at_32bpp : 8;
    u32 depth_base_tiles : xenos::kEDRAMBaseTilesBits;
    u32 color_0_base_tiles : xenos::kEDRAMBaseTilesBits;
    u32 padding_0 : 2;

    u32 color_1_base_tiles : xenos::kEDRAMBaseTilesBits;
    u32 color_2_base_tiles : xenos::kEDRAMBaseTilesBits;
    u32 padding_1 : 10;

    u32 color_3_base_tiles : xenos::kEDRAMBaseTilesBits;
    u32 padding_2 : 21;

    FramebufferKey() { Reset(); }
    bool operator==(const FramebufferKey& key) const {
      return std::memcmp(this, &key, sizeof(*this)) == 0;
    }
    using Hasher = rex::XXHasher<FramebufferKey>;
    void Reset() { std::memset(this, 0, sizeof(*this)); }
  };
  static_assert(std::is_trivially_copyable_v<FramebufferKey> &&
                std::has_unique_object_representations_v<FramebufferKey>);

  enum TransferUsedDescriptorSet : u8 {
    kTransferUsedDescriptorSetHostDepthBuffer,
    kTransferUsedDescriptorSetHostDepthStencilTextures,
    kTransferUsedDescriptorSetDepthStencilTextures,
    kTransferUsedDescriptorSetColorTexture,

    kTransferUsedDescriptorSetCount,

    kTransferUsedDescriptorSetHostDepthBufferBit = static_cast<u32>(1)
                                                   << kTransferUsedDescriptorSetHostDepthBuffer,
    kTransferUsedDescriptorSetHostDepthStencilTexturesBit =
        static_cast<u32>(1) << kTransferUsedDescriptorSetHostDepthStencilTextures,
    kTransferUsedDescriptorSetDepthStencilTexturesBit =
        static_cast<u32>(1) << kTransferUsedDescriptorSetDepthStencilTextures,
    kTransferUsedDescriptorSetColorTextureBit = static_cast<u32>(1)
                                                << kTransferUsedDescriptorSetColorTexture,
  };

  enum TransferUsedPushConstantDword : u8 {
    kTransferUsedPushConstantDwordHostDepthAddress,
    kTransferUsedPushConstantDwordAddress,
    kTransferUsedPushConstantDwordStencilMask,

    kTransferUsedPushConstantDwordCount,

    kTransferUsedPushConstantDwordHostDepthAddressBit =
        static_cast<u32>(1) << kTransferUsedPushConstantDwordHostDepthAddress,
    kTransferUsedPushConstantDwordAddressBit = static_cast<u32>(1)
                                               << kTransferUsedPushConstantDwordAddress,
    kTransferUsedPushConstantDwordStencilMaskBit = static_cast<u32>(1)
                                                   << kTransferUsedPushConstantDwordStencilMask,
  };

  enum class TransferPipelineLayoutIndex : u8 {
    kColor,
    kDepth,
    kColorToStencilBit,
    kDepthToStencilBit,
    kColorAndHostDepthTexture,
    kColorAndHostDepthBuffer,
    kDepthAndHostDepthTexture,
    kDepthAndHostDepthBuffer,

    kCount,
  };

  struct TransferPipelineLayoutInfo {
    u32 used_descriptor_sets;
    u32 used_push_constant_dwords;
  };

  static const TransferPipelineLayoutInfo
      kTransferPipelineLayoutInfos[static_cast<size_t>(TransferPipelineLayoutIndex::kCount)];

  // NOLINTNEXTLINE(performance-enum-size): packed key bit field, MSVC packs per type
  struct TransferModeInfo {
    TransferOutput output;
    TransferPipelineLayoutIndex pipeline_layout;
  };

  static const TransferModeInfo kTransferModes[static_cast<size_t>(TransferMode::kCount)];

  struct TransferPipelineKey {
    RenderPassKey render_pass_key;
    TransferShaderKey shader_key;

    TransferPipelineKey(RenderPassKey render_pass_key, TransferShaderKey shader_key)
        : render_pass_key(render_pass_key), shader_key(shader_key) {}

    struct Hasher {
      size_t operator()(const TransferPipelineKey& key) const {
        XXH3_state_t hash_state;
        XXH3_64bits_reset(&hash_state);
        XXH3_64bits_update(&hash_state, &key.render_pass_key, sizeof(key.render_pass_key));
        XXH3_64bits_update(&hash_state, &key.shader_key, sizeof(key.shader_key));
        return static_cast<size_t>(XXH3_64bits_digest(&hash_state));
      }
    };
    bool operator==(const TransferPipelineKey& other_key) const {
      return render_pass_key == other_key.render_pass_key && shader_key == other_key.shader_key;
    }
    bool operator!=(const TransferPipelineKey& other_key) const { return !(*this == other_key); }
    bool operator<(const TransferPipelineKey& other_key) const {
      if (render_pass_key != other_key.render_pass_key) {
        return render_pass_key < other_key.render_pass_key;
      }
      return shader_key < other_key.shader_key;
    }
  };

  enum DumpDescriptorSet : u8 {
    kDumpDescriptorSetEDRAM,
    kDumpDescriptorSetSource,

    kDumpDescriptorSetCount,
  };

  struct DumpInvocation {
    ResolveCopyDumpRectangle rectangle;
    EDRAMDumpShaderKey pipeline_key;
    DumpInvocation(const ResolveCopyDumpRectangle& rectangle,
                   const EDRAMDumpShaderKey& pipeline_key)
        : rectangle(rectangle), pipeline_key(pipeline_key) {}
    bool operator<(const DumpInvocation& other_invocation) const {
      if (pipeline_key != other_invocation.pipeline_key) {
        return pipeline_key < other_invocation.pipeline_key;
      }
      REX_ASSERT(rectangle.render_target != nullptr);
      u32 render_target_index = rectangle.render_target->GetTemporarySortIndex();
      const ResolveCopyDumpRectangle& other_rectangle = other_invocation.rectangle;
      u32 other_render_target_index = other_rectangle.render_target->GetTemporarySortIndex();
      if (render_target_index != other_render_target_index) {
        return render_target_index < other_render_target_index;
      }
      if (rectangle.row_first != other_rectangle.row_first) {
        return rectangle.row_first < other_rectangle.row_first;
      }
      return rectangle.row_first_start < other_rectangle.row_first_start;
    }
  };

  const Framebuffer* GetHostRenderTargetsFramebuffer(
      RenderPassKey render_pass_key, u32 pitch_tiles_at_32bpp,
      const RenderTarget* const* depth_and_color_render_targets);

  VkShaderModule GetTransferShader(TransferShaderKey key);
  static TransferPipelineLayoutIndex GetTransferPipelineLayoutIndex(TransferShaderKey key);
  VkPipeline const* GetTransferPipelines(TransferPipelineKey key);

  void PerformStencilRestores();

  void PerformTransfersAndResolveClears(
      u32 render_target_count, RenderTarget* const* render_targets,
      const std::vector<Transfer>* render_target_transfers,
      const u64* render_target_resolve_clear_values = nullptr,
      const Transfer::Rectangle* resolve_clear_rectangle = nullptr);

  VkPipeline GetDumpPipeline(EDRAMDumpShaderKey key);

  bool DirectResolveRenderTargets(
      const draw_state::ResolveRequest& resolve_info,
      const draw_state::ResolveCopyShaderConstants& copy_shader_constants, u32 dump_base,
      u32 dump_row_length_used, u32 dump_pitch, VulkanSharedMemory& shared_memory,
      VulkanTextureCache& texture_cache);

  bool DumpRenderTargets(u32 dump_base, u32 dump_row_length_used, u32 dump_rows, u32 dump_pitch);

  bool gamma_render_target_as_unorm16_ = false;

  bool depth_unorm24_vulkan_format_supported_ = false;
  bool depth_float24_round_ = false;
  bool depth_float24_convert_in_pixel_shader_ = false;

  bool msaa_2x_attachments_supported_ = false;
  bool msaa_2x_no_attachments_supported_ = false;
  bool color_16bit_transfer_uint_formats_supported_ = true;
  bool color_32bit_transfer_uint_formats_supported_ = true;
  bool color_rg16_draw_format_fallback_to_float_ = false;
  bool color_rgba16_draw_format_fallback_to_float_ = false;

  std::unordered_map<RenderPassKey, VkRenderPass, RenderPassKey::Hasher> render_passes_;

  std::unordered_map<FramebufferKey, Framebuffer, FramebufferKey::Hasher> framebuffers_;
  std::deque<std::pair<u64, VkFramebuffer>> framebuffers_to_destroy_;
  void DestroyQueuedFramebuffers(u64 completed_submission);

  VkPipelineLayout host_depth_store_pipeline_layout_ = VK_NULL_HANDLE;
  VkPipeline host_depth_store_pipelines_[static_cast<size_t>(xenos::MSAASamples::k4X) + 1] = {};

  std::unique_ptr<gpu::vulkan::VulkanUploadBufferPool> transfer_vertex_buffer_pool_;
  VkShaderModule transfer_passthrough_vertex_shader_ = VK_NULL_HANDLE;
  VkPipelineLayout
      transfer_pipeline_layouts_[static_cast<size_t>(TransferPipelineLayoutIndex::kCount)] = {};
  std::unordered_map<TransferShaderKey, VkShaderModule, TransferShaderKey::Hasher>
      transfer_shaders_;
  std::unordered_map<TransferPipelineKey, std::array<VkPipeline, 4>, TransferPipelineKey::Hasher>
      transfer_pipelines_;

  VkPipelineLayout dump_pipeline_layout_color_ = VK_NULL_HANDLE;
  VkPipelineLayout dump_pipeline_layout_depth_ = VK_NULL_HANDLE;
  std::unordered_map<EDRAMDumpShaderKey, VkPipeline, EDRAMDumpShaderKey::Hasher> dump_pipelines_;
  VkPipelineLayout direct_resolve_pipeline_layout_color_ = VK_NULL_HANDLE;
  VkPipelineLayout direct_resolve_pipeline_layout_depth_ = VK_NULL_HANDLE;

  std::vector<Transfer> clear_transfers_[2];

  std::vector<TransferInvocation> current_transfer_invocations_;

  std::vector<ResolveCopyDumpRectangle> dump_rectangles_;
  std::vector<DumpInvocation> dump_invocations_;

  std::array<VkRenderPass, 2> fsi_render_passes_ = {};
  std::array<Framebuffer, 2> fsi_framebuffers_;
  bool fsi_variable_multisample_rate_ = true;
  bool fsi_quad_swaps_ = false;

  VkPipelineLayout resolve_fsi_clear_pipeline_layout_ = VK_NULL_HANDLE;
  VkPipeline resolve_fsi_clear_32bpp_pipeline_ = VK_NULL_HANDLE;
  VkPipeline resolve_fsi_clear_64bpp_pipeline_ = VK_NULL_HANDLE;
};

}  // namespace rex::gpu::vulkan
