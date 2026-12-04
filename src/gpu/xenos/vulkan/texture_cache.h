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

#include <array>
#include <memory>
#include <unordered_map>
#include <utility>

#include <rex/hash.h>
#include "gpu/xenos/pipeline/texture/cache.h"
#include "gpu/xenos/vulkan/shader.h"
#include "gpu/xenos/vulkan/shared_memory.h"
#include "gpu/xenos/host/vulkan/vulkan_mem_alloc.h"
#include <vector>

namespace rex::gpu::vulkan {

class VulkanCommandProcessor;

class VulkanTextureCache final : public TextureCache {
 public:
  // Sampler parameters that can be directly converted to a host sampler or used
  // for checking whether samplers bindings are up to date.
  union SamplerParameters {
    u32 value;
    struct {
      xenos::ClampMode clamp_x : 3;         // 3
      xenos::ClampMode clamp_y : 3;         // 6
      xenos::ClampMode clamp_z : 3;         // 9
      xenos::BorderColor border_color : 2;  // 11
      u32 mag_linear : 1;                   // 12
      u32 min_linear : 1;                   // 13
      u32 mip_linear : 1;                   // 14
      xenos::AnisoFilter aniso_filter : 3;  // 17
      u32 mip_min_level : 4;                // 21
      u32 mip_base_map : 1;                 // 22
      // Force the border color alpha to 1.0 (only meaningful with a border
      // clamp mode).
      u32 force_bc_w_to_max : 1;  // 23
      // Maximum mip level is in the texture resource itself, but mip_base_map
      // limits fetching to mip_min_level (level 0 when the base is available).
    };

    SamplerParameters() : value(0) { REX_STATIC_ASSERT_SIZE(*this, sizeof(value)); }
    struct Hasher {
      size_t operator()(const SamplerParameters& parameters) const {
        return std::hash<u32>{}(parameters.value);
      }
    };
    bool operator==(const SamplerParameters& parameters) const { return value == parameters.value; }
    bool operator!=(const SamplerParameters& parameters) const { return value != parameters.value; }
  };

  // Transient descriptor set layouts must be initialized in the command
  // processor.
  static std::unique_ptr<VulkanTextureCache> Create(
      const xenos::RegisterFile& register_file, VulkanSharedMemory& shared_memory,
      u32 draw_resolution_scale_x, u32 draw_resolution_scale_y,
      VulkanCommandProcessor& command_processor,
      VkPipelineStageFlags guest_shader_pipeline_stages) {
    std::unique_ptr<VulkanTextureCache> texture_cache(new VulkanTextureCache(
        register_file, shared_memory, draw_resolution_scale_x, draw_resolution_scale_y,
        command_processor, guest_shader_pipeline_stages));
    if (!texture_cache->Initialize()) {
      return nullptr;
    }
    return texture_cache;
  }

  ~VulkanTextureCache();

  void BeginSubmission(u64 new_submission_index) override;

  // Must be called within a frame - creates and untiles textures needed by
  // shaders, and enqueues transitioning them into the sampled usage. This may
  // bind compute pipelines (notifying the command processor about that), and
  // also since it may insert deferred barriers, before flushing the barriers
  // preceding host GPU work.
  void RequestTextures(u32 used_texture_mask) override;

  VkImageView GetActiveBindingOrNullImageView(u32 fetch_constant_index,
                                              xenos::FetchOpDimension dimension, bool is_signed);

  // Descriptor set (kStorageBuffer layout) binding the whole shared
  // memory buffer for compute load/store, or VK_NULL_HANDLE if the buffer
  // doesn't fit in maxStorageBufferRange. When valid, the byte offset into the
  // buffer must be supplied via push constants. Shared with resolve.
  VkDescriptorSet shared_memory_persistent_descriptor_set() const {
    return shared_memory_persistent_descriptor_set_;
  }

  // Fetch constants whose host image views have changed since the bits were
  // last reset, for reusing texture descriptor sets across draws when bindings
  // are unchanged. Accumulated whenever UpdateTextureBindingsImpl rewrites
  // bindings.
  u32 texture_bindings_changed() const { return texture_bindings_changed_; }
  void ResetTextureBindingsChanged(u32 mask) { texture_bindings_changed_ &= ~mask; }

  SamplerParameters GetSamplerParameters(const VulkanShader::SamplerBinding& binding) const;

  // Must be called for every used sampler at least once in a single submission,
  // and a submission must be open for this to be callable.
  // Returns:
  // - The sampler, if obtained successfully - and increases its last usage
  //   submission index - and has_overflown_out = false.
  // - VK_NULL_HANDLE and has_overflown_out = true if there's a total sampler
  //   count overflow in a submission that potentially hasn't completed yet.
  // - VK_NULL_HANDLE and has_overflown_out = false in case of a general failure
  //   to create a sampler.
  VkSampler UseSampler(SamplerParameters parameters, bool& has_overflown_out);
  // Returns the submission index to await (may be the current submission in
  // case of an overflow within a single submission - in this case, it must be
  // ended, and a new one must be started) in case of sampler count overflow, so
  // samplers may be freed, and UseSamplers may take their slots.
  u64 GetSubmissionToAwaitOnSamplerOverflow(u32 overflowed_sampler_count) const;

  // Returns the 2D view of the front buffer texture (for fragment shader
  // reading - the barrier will be pushed in the command processor if needed),
  // or VK_NULL_HANDLE in case of failure. May call LoadTextureData.
  VkImageView RequestSwapTexture(u32& width_scaled_out, u32& height_scaled_out,
                                 xenos::TextureFormat& format_out);

  // Scaled resolve buffer management (for use by VulkanRenderTargetCache)
  // Simple non-overlapping buffer (fallback when sparse binding unavailable)
  struct ScaledResolveBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    u64 size = 0;
    u64 range_start_scaled = 0;
    u64 range_length_scaled = 0;
  };

  // Sparse buffer wrapper for overlapping 2GB windows
  class ScaledResolveSparseBuffer {
   public:
    explicit ScaledResolveSparseBuffer(VkBuffer buffer) : buffer_(buffer) {}

    VkBuffer GetBuffer() const { return buffer_; }

   private:
    VkBuffer buffer_ = VK_NULL_HANDLE;
  };

  // Constants for sparse scaled resolve
  static constexpr u32 kScaledResolveHeapSizeLog2 = 24;  // 16MB heaps
  static constexpr u32 kScaledResolveHeapSize = u32(1) << kScaledResolveHeapSizeLog2;
  static constexpr u64 kScaledResolveSparseBufferSize = u64(2) << 30;  // 2GB per buffer

  // Public scaled resolve buffer methods for use by VulkanRenderTargetCache
  bool EnsureScaledResolveMemoryCommittedPublic(u32 start_unscaled, u32 length_unscaled,
                                                u32 length_scaled_alignment_log2 = 0) {
    return EnsureScaledResolveMemoryCommitted(start_unscaled, length_unscaled,
                                              length_scaled_alignment_log2);
  }

  bool MakeScaledResolveRangeCurrent(u32 start_unscaled, u32 length_unscaled,
                                     u32 length_scaled_alignment_log2 = 0);

  VkBuffer GetCurrentScaledResolveBuffer() const;

  // Returns the base scaled address that the current buffer starts at.
  // For sparse buffers: buffer N starts at N GB (N << 30)
  // For simple buffers: returns the buffer's range_start_scaled
  u64 GetCurrentScaledResolveBufferBaseOffset() const {
    if (sparse_scaled_resolve_supported_) {
      return u64(scaled_resolve_current_buffer_index_) << 30;
    }
    if (scaled_resolve_current_buffer_index_ < scaled_resolve_buffers_.size()) {
      return scaled_resolve_buffers_[scaled_resolve_current_buffer_index_].range_start_scaled;
    }
    return 0;
  }

  size_t GetScaledResolveCurrentBufferIndex() const { return scaled_resolve_current_buffer_index_; }

  const ScaledResolveBuffer* GetScaledResolveBufferInfo(size_t index) const {
    if (index < scaled_resolve_buffers_.size()) {
      return &scaled_resolve_buffers_[index];
    }
    return nullptr;
  }

  // Get the current scaled resolve range (set by MakeScaledResolveRangeCurrent)
  u64 GetCurrentScaledResolveRangeStartScaled() const {
    return scaled_resolve_current_range_start_scaled_;
  }
  u64 GetCurrentScaledResolveRangeLengthScaled() const {
    return scaled_resolve_current_range_length_scaled_;
  }

 protected:
  bool IsScaledResolveSupportedForFormat(TextureKey key) const override;
  bool IsSignedVersionSeparateForFormat(TextureKey key) const override;
  u32 GetHostFormatSwizzle(TextureKey key) const override;

  u32 GetMaxHostTextureWidthHeight(xenos::DataDimension dimension) const override;
  u32 GetMaxHostTextureDepthOrArraySize(xenos::DataDimension dimension) const override;

  std::unique_ptr<Texture> CreateTexture(TextureKey key) override;

  bool LoadHostTextureDataFromResidentMemory(Texture& texture, bool load_base,
                                             bool load_mips) override;

  bool EnsureScaledResolveMemoryCommitted(u32 start_unscaled, u32 length_unscaled,
                                          u32 length_scaled_alignment_log2 = 0) override;

  void UpdateHostTextureBindings(u32 fetch_constant_mask) override;

 private:
  enum LoadDescriptorSetIndex {
    kLoadDescriptorSetIndexDestination,
    kLoadDescriptorSetIndexSource,
    kLoadDescriptorSetCount,
  };

  struct HostFormat {
    LoadShaderIndex load_shader;
    // Do NOT add integer formats to this - they are not filterable, can only be
    // read with ImageFetch, not ImageSample! Games that fetch fixed-point
    // formats are handled after sampling by scaling the normalized host value
    // back to the guest integer range (see GetIntegerScaleBits). Keep these as
    // sampled float/normalized views.
    VkFormat format = VK_FORMAT_UNDEFINED;
    // Whether the format is block-compressed on the host (the host block size
    // matches the guest format block size in this case), and isn't decompressed
    // on load.
    bool block_compressed = false;

    // Set up dynamically based on what's supported by the device.
    bool linear_filterable = false;
  };

  struct HostFormatPair {
    HostFormat format_unsigned;
    HostFormat format_signed;
    // Mapping of Xenos swizzle components to Vulkan format components.
    u32 swizzle = 0;
    // Whether the unsigned and the signed formats are compatible for one image
    // and the same image data (on a portability subset device, this should also
    // take imageViewFormatReinterpretation into account).
    bool unsigned_signed_compatible = false;
  };

  class VulkanTexture final : public Texture {
   public:
    enum class Usage {
      kUndefined,
      kTransferDestination,
      kGuestShaderSampled,
      kSwapSampled,
    };

    // Takes ownership of the image and its memory.
    // track_usage: if false, texture won't participate in LRU cache eviction.
    explicit VulkanTexture(VulkanTextureCache& texture_cache, const TextureKey& key, VkImage image,
                           VmaAllocation allocation, bool track_usage = true);
    ~VulkanTexture();

    VkImage GetImage() const { return image_; }

    // Doesn't transition (the caller must insert the barrier).
    Usage SetUsage(Usage new_usage) {
      Usage old_usage = usage_;
      usage_ = new_usage;
      return old_usage;
    }

    VkImageView GetView(bool is_signed, u32 host_swizzle, bool is_array = true);

    // For 3D textures sampled as 2D - creates a 2D copy of slice 0.
    VkImageView GetOrCreate3DAs2DImageView(bool is_signed, u32 host_swizzle);

   private:
    union ViewKey {
      u32 key;
      struct {
        u32 is_signed_separate_view : 1;
        u32 host_swizzle : 12;
        u32 is_array : 1;
      };

      ViewKey() : key(0) { REX_STATIC_ASSERT_SIZE(*this, sizeof(key)); }

      using Hasher = rex::KeyHasher<ViewKey>;
      bool operator==(const ViewKey& other_key) const { return key == other_key.key; }
      bool operator!=(const ViewKey& other_key) const { return !(*this == other_key); }
    };

    static constexpr VkComponentSwizzle GetComponentSwizzle(u32 texture_swizzle,
                                                            u32 component_index) {
      xenos::TextureSwizzle texture_component_swizzle =
          xenos::TextureSwizzle((texture_swizzle >> (3 * component_index)) & 0b111);
      if (texture_component_swizzle == xenos::TextureSwizzle(component_index)) {
        // The portability subset requires all swizzles to be IDENTITY, return
        // IDENTITY specifically, not R, G, B, A.
        return VK_COMPONENT_SWIZZLE_IDENTITY;
      }
      switch (texture_component_swizzle) {
        case xenos::REXGPU_SWIZZLE_R:
          return VK_COMPONENT_SWIZZLE_R;
        case xenos::REXGPU_SWIZZLE_G:
          return VK_COMPONENT_SWIZZLE_G;
        case xenos::REXGPU_SWIZZLE_B:
          return VK_COMPONENT_SWIZZLE_B;
        case xenos::REXGPU_SWIZZLE_A:
          return VK_COMPONENT_SWIZZLE_A;
        case xenos::REXGPU_SWIZZLE_0:
          return VK_COMPONENT_SWIZZLE_ZERO;
        case xenos::REXGPU_SWIZZLE_1:
          return VK_COMPONENT_SWIZZLE_ONE;
        default:
          // An invalid value.
          return VK_COMPONENT_SWIZZLE_IDENTITY;
      }
    }

    VkImage image_;
    VmaAllocation allocation_;

    Usage usage_ = Usage::kUndefined;

    std::unordered_map<ViewKey, VkImageView, ViewKey::Hasher> views_;

    // For 3D textures sampled as 2D - cached 2D texture loaded from slice 0.
    // Uses a modified key (depth=1) with 3D tiling to read from guest memory.
    std::unique_ptr<VulkanTexture> texture_3d_as_2d_;
    VkImageView image_view_3d_as_2d_unsigned_ = VK_NULL_HANDLE;
    VkImageView image_view_3d_as_2d_signed_ = VK_NULL_HANDLE;
  };

  struct VulkanTextureBinding {
    VkImageView image_view_unsigned;
    VkImageView image_view_signed;

    VulkanTextureBinding() { Reset(); }

    void Reset() {
      image_view_unsigned = VK_NULL_HANDLE;
      image_view_signed = VK_NULL_HANDLE;
    }
  };

  struct Sampler {
    VkSampler sampler;
    u64 last_usage_submission;
    std::pair<const SamplerParameters, Sampler>* used_previous;
    std::pair<const SamplerParameters, Sampler>* used_next;
  };

  static constexpr bool AreDimensionsCompatible(xenos::FetchOpDimension binding_dimension,
                                                xenos::DataDimension resource_dimension) {
    switch (binding_dimension) {
      case xenos::FetchOpDimension::k1D:
      case xenos::FetchOpDimension::k2D:
        return resource_dimension == xenos::DataDimension::k1D ||
               resource_dimension == xenos::DataDimension::k2DOrStacked ||
               resource_dimension == xenos::DataDimension::k3D;
      case xenos::FetchOpDimension::k3DOrStacked:
        return resource_dimension == xenos::DataDimension::k3D;
      case xenos::FetchOpDimension::kCube:
        return resource_dimension == xenos::DataDimension::kCube;
      default:
        return false;
    }
  }

  explicit VulkanTextureCache(const xenos::RegisterFile& register_file,
                              VulkanSharedMemory& shared_memory, u32 draw_resolution_scale_x,
                              u32 draw_resolution_scale_y,
                              VulkanCommandProcessor& command_processor,
                              VkPipelineStageFlags guest_shader_pipeline_stages);

  bool Initialize();

  const HostFormatPair& GetHostFormatPair(TextureKey key) const;

  void GetTextureUsageMasks(VulkanTexture::Usage usage, VkPipelineStageFlags& stage_mask,
                            VkAccessFlags& access_mask, VkImageLayout& layout);

  xenos::ClampMode NormalizeClampMode(xenos::ClampMode clamp_mode) const;

  // Sparse scaled resolve helper functions
  bool InitializeSparseScaledResolve();
  void ShutdownSparseScaledResolve();
  size_t GetScaledResolveSparseBufferCount() const;
  std::array<size_t, 2> GetPossibleScaledResolveBufferIndices(u64 address_scaled) const;
  bool EnsureScaledResolveMemoryCommittedSparse(u32 start_unscaled, u32 length_unscaled,
                                                u32 length_scaled_alignment_log2);
  bool MakeScaledResolveRangeCurrentSparse(u32 start_unscaled, u32 length_unscaled,
                                           u32 length_scaled_alignment_log2);
  void BindHeapToOverlappingBuffers(u32 heap_index, VkDeviceMemory heap);

  VulkanCommandProcessor& command_processor_;
  VkPipelineStageFlags guest_shader_pipeline_stages_;

  // Using the Vulkan Memory Allocator because texture count in games is
  // naturally pretty much unbounded, while Vulkan implementations, especially
  // on Windows versions before 10, may have an allocation count limit as low as
  // 4096.
  VmaAllocator vma_allocator_ = VK_NULL_HANDLE;

  static const HostFormatPair kBestHostFormats[64];
  static const HostFormatPair kHostFormatGBGRUnaligned;
  static const HostFormatPair kHostFormatBGRGUnaligned;
  HostFormatPair host_formats_[64];

  // Compute blit moving loaded levels out of the scratch buffer into the
  // image, in place of vkCmdCopyBufferToImage - NVIDIA runs that copy at about
  // an eighth of the rate a shader writing the same bytes reaches. Covers host
  // blocks of 4, 8 or 16 bytes, colour or block-compressed. 3D and depth keep
  // the copy. See texture_blit_scratch_*.cs.glsl.
  enum ScratchBlitShaderIndex {
    kScratchBlitShaderIndex32bpb,
    kScratchBlitShaderIndex64bpb,
    kScratchBlitShaderIndex128bpb,
    kScratchBlitShaderIndexCount,
  };
  struct ScratchBlitConstants {
    // Offset of the level within the scratch buffer, in host blocks.
    u32 offset_blocks;
    // Host blocks per row in the scratch buffer.
    u32 pitch_blocks;
    // Host blocks per array slice in the scratch buffer.
    u32 slice_blocks;
    // Row of the staging image this level starts at - levels are stacked so a
    // whole chain dispatches without barriers between them.
    u32 dest_offset_y;
    // Extent of this level in host blocks.
    u32 size_blocks[2];
  };
  // The shader writes an unsigned-integer staging image which is then copied
  // into the destination, so the destination stays a plain sampled image and
  // keeps its compression. Returns the staging format, or VK_FORMAT_UNDEFINED
  // if this texture has to use vkCmdCopyBufferToImage.
  VkFormat GetScratchBlitStagingFormat(const TextureKey& key) const;
  static u32 GetScratchBlitShaderIndex(u32 bytes_per_host_block);
  void InitializeScratchBlit();
  // Grown as needed and reused, like the command processor's scratch buffer.
  bool AcquireScratchBlitStagingImage(u32 shader_index, VkFormat format, u32 width, u32 height,
                                      u32 layers, VkImage& image_out, VkImageView& view_out);
  struct ScratchBlitStagingImage {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    u32 width = 0;
    u32 height = 0;
    u32 layers = 0;
    // UNDEFINED until the first upload, GENERAL for the rest of its life.
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    // Size of an allocation that already failed, so it is not retried on every
    // upload. Zero if none has.
    VkDeviceSize failed_bytes = 0;
  };
  std::array<ScratchBlitStagingImage, kScratchBlitShaderIndexCount> scratch_blit_staging_;
  VkPipelineLayout scratch_blit_pipeline_layout_ = VK_NULL_HANDLE;
  std::array<VkPipeline, kScratchBlitShaderIndexCount> scratch_blit_pipelines_{};

  VkPipelineLayout load_pipeline_layout_ = VK_NULL_HANDLE;
  std::array<VkPipeline, kLoadShaderCount> load_pipelines_{};
  std::array<VkPipeline, kLoadShaderCount> load_pipelines_scaled_{};

  // Persistent descriptor binding the whole shared memory buffer
  // (kStorageBuffer layout) for compute load/store, so per-operation
  // transient descriptors don't need to be allocated and written. Only created
  // when the buffer fits in maxStorageBufferRange; the byte offset into the
  // buffer is passed via push constants instead. Used as the source of texture
  // loads here, and shared as the destination of resolves in the render target
  // cache.
  VkDescriptorPool shared_memory_persistent_descriptor_pool_ = VK_NULL_HANDLE;
  VkDescriptorSet shared_memory_persistent_descriptor_set_ = VK_NULL_HANDLE;

  // Accumulated mask of fetch constants whose host image views were rewritten,
  // consumed by the command processor to decide texture descriptor set reuse.
  u32 texture_bindings_changed_ = 0;

  // If both images can be placed in the same allocation, it's one allocation,
  // otherwise it's two separate.
  std::array<VkDeviceMemory, 2> null_images_memory_{};
  VkImage null_image_2d_array_cube_ = VK_NULL_HANDLE;
  VkImage null_image_3d_ = VK_NULL_HANDLE;
  VkImageView null_image_view_2d_array_ = VK_NULL_HANDLE;
  VkImageView null_image_view_cube_ = VK_NULL_HANDLE;
  VkImageView null_image_view_3d_ = VK_NULL_HANDLE;
  bool null_images_cleared_ = false;

  std::array<VulkanTextureBinding, xenos::kTextureFetchConstantCount> vulkan_texture_bindings_;

  u32 sampler_max_count_;

  xenos::AnisoFilter max_anisotropy_;

  std::unordered_map<SamplerParameters, Sampler, SamplerParameters::Hasher> samplers_;
  std::pair<const SamplerParameters, Sampler>* sampler_used_first_ = nullptr;
  std::pair<const SamplerParameters, Sampler>* sampler_used_last_ = nullptr;

  // Scaled resolve buffer storage (simple non-overlapping, fallback path)
  std::vector<ScaledResolveBuffer> scaled_resolve_buffers_;
  // Current scaled resolve range tracking
  u64 scaled_resolve_current_range_start_scaled_ = 0;
  u64 scaled_resolve_current_range_length_scaled_ = 0;
  size_t scaled_resolve_current_buffer_index_ = SIZE_MAX;

  // Sparse scaled resolve (overlapping 2GB windows)
  bool sparse_scaled_resolve_supported_ = false;
  // 2GB overlapping sparse buffers - buffer N covers [N GB ... (N+2) GB)
  // For 3x3 scale (4.5GB), need 4 buffers: 0:[0-2GB), 1:[1-3GB), 2:[2-4GB),
  // 3:[3-4.5GB)
  static constexpr size_t kMaxScaledResolveSparseBuffers =
      (u64(SharedMemory::kBufferSize) * kMaxDrawResolutionScaleAlongAxis *
           kMaxDrawResolutionScaleAlongAxis -
       1) >>
      30;
  std::array<std::unique_ptr<ScaledResolveSparseBuffer>, kMaxScaledResolveSparseBuffers>
      scaled_resolve_sparse_buffers_;
  // 16MB heaps that can be mapped to multiple buffer regions
  std::vector<VkDeviceMemory> scaled_resolve_heaps_;
  u32 scaled_resolve_heap_count_ = 0;
  // Memory type for sparse allocations
  u32 scaled_resolve_memory_type_ = UINT32_MAX;
};

}  // namespace rex::gpu::vulkan
