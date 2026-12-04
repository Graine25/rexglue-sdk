/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_METAL_METAL_TEXTURE_CACHE_H_
#define XENIA_GPU_METAL_METAL_TEXTURE_CACHE_H_

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <rex/xenos/register.h>
#include "gpu/xenos/pipeline/shader/spirv.h"
#include "gpu/xenos/pipeline/texture/cache.h"
#include <rex/xenos/texture.h>
#include <rex/xenos/state.h>
#include <rex/memory.h>

#include <Metal/Metal.hpp>

namespace rex::gpu::metal {

class MetalCommandProcessor;
class MetalSharedMemory;
class MetalHeapPool;

class MetalTextureCache : public TextureCache {
 public:
  MetalTextureCache(MetalCommandProcessor* command_processor,
                    const xenos::RegisterFile& register_file, MetalSharedMemory& shared_memory,
                    u32 draw_resolution_scale_x, u32 draw_resolution_scale_y);
  ~MetalTextureCache();

  bool Initialize();
  void Shutdown();
  void ClearCache() override;
  void CompletedSubmissionUpdated(u64 completed_submission_index) override;

  bool UploadTexture2D(const xenos::TextureInfo& texture_info);
  bool UploadTextureCube(const xenos::TextureInfo& texture_info);

  // Pixel format conversion
  MTL::PixelFormat ConvertXenosFormat(xenos::TextureFormat format,
                                      xenos::Endian endian = xenos::Endian::k8in32);

  // Null texture accessors for invalid bindings (following D3D12/Vulkan
  // pattern)
  MTL::Texture* GetNullTexture2D() const { return null_texture_2d_; }
  MTL::Texture* GetNullTexture3D() const { return null_texture_3d_; }
  MTL::Texture* GetNullTextureCube() const { return null_texture_cube_; }

  MTL::Texture* GetTextureForBinding(u32 fetch_constant, xenos::FetchOpDimension dimension,
                                     bool is_signed);

  MTL::Texture* RequestSwapTexture(u32& width_scaled_out, u32& height_scaled_out,
                                   xenos::TextureFormat& format_out);

  union SamplerParameters {
    u32 value;
    struct {
      xenos::ClampMode clamp_x : 3;
      xenos::ClampMode clamp_y : 3;
      xenos::ClampMode clamp_z : 3;
      xenos::BorderColor border_color : 2;
      u32 mag_linear : 1;
      u32 min_linear : 1;
      u32 mip_linear : 1;
      xenos::AnisoFilter aniso_filter : 3;
      u32 mip_min_level : 4;
      u32 mip_base_map : 1;
    };

    SamplerParameters() : value(0) { REX_STATIC_ASSERT_SIZE(*this, sizeof(value)); }
    bool operator==(const SamplerParameters& other) const { return value == other.value; }
    bool operator!=(const SamplerParameters& other) const { return value != other.value; }
  };

  SamplerParameters GetSamplerParameters(const SPIRVShader::SamplerBinding& binding) const;
  MTL::SamplerState* GetOrCreateSampler(SamplerParameters parameters);

  // TextureCache virtual method overrides
  void RequestTextures(u32 used_texture_mask) override;

  bool IsSignedVersionSeparateForFormat(TextureKey key) const override;
  bool IsScaledResolveSupportedForFormat(TextureKey key) const override;
  bool EnsureScaledResolveMemoryCommitted(u32 start_unscaled, u32 length_unscaled,
                                          u32 length_scaled_alignment_log2 = 0) override;
  bool MakeScaledResolveRangeCurrent(u32 start_unscaled, u32 length_unscaled,
                                     u32 length_scaled_alignment_log2 = 0);
  bool GetCurrentScaledResolveBuffer(MTL::Buffer*& buffer_out, size_t& buffer_offset_out,
                                     size_t& buffer_length_out) const;
  u64 GetCurrentScaledResolveRangeStartScaled() const {
    return scaled_resolve_current_range_start_scaled_;
  }
  u64 GetCurrentScaledResolveRangeLengthScaled() const {
    return scaled_resolve_current_range_length_scaled_;
  }
  u32 GetHostFormatSwizzle(TextureKey key) const override;
  u32 GetMaxHostTextureWidthHeight(xenos::DataDimension dimension) const override;
  u32 GetMaxHostTextureDepthOrArraySize(xenos::DataDimension dimension) const override;
  std::unique_ptr<Texture> CreateTexture(TextureKey key) override;
  bool LoadHostTextureDataFromResidentMemory(Texture& texture, bool load_base,
                                             bool load_mips) override;

 private:
  // GPU-based texture loading entry point. Returns true on success.
  bool TryGpuLoadTexture(Texture& texture, bool load_base, bool load_mips);
  MTL::StorageMode GetCacheTextureStorageMode() const;
  bool ShouldUploadViaBlit() const;
  void BeginUploadCommandBufferBatch();
  // Creates the batch command buffer on the first upload that wants it, so a
  // request that uploads nothing costs none.
  MTL::CommandBuffer* EnsureUploadCommandBufferBatch();
  void EndUploadCommandBufferBatch();
  void AbortUploadCommandBufferBatch(bool commit_if_has_work = true);

  // Format / load shader mapping for Metal texture loading.
  bool IsDecompressionNeededForKey(TextureKey key) const;
  LoadShaderIndex GetLoadShaderIndexForKey(TextureKey key) const;
  MTL::PixelFormat GetPixelFormatForKey(TextureKey key) const;

  // Initialize GPU texture_load_* pipelines for Metal.
  bool InitializeLoadPipelines();

  struct Norm16Selection {
    bool unsigned_uses_float = false;
    bool signed_uses_float = false;
  };

  void InitializeNorm16Selection(MTL::Device* device);

  // Metal compute pipelines for texture_load_* shaders (unscaled and
  // resolution-scaled variants), indexed by TextureCache::LoadShaderIndex.
  MTL::ComputePipelineState* load_pipelines_[kLoadShaderCount] = {};
  MTL::ComputePipelineState* load_pipelines_scaled_[kLoadShaderCount] = {};

  // Metal-specific Texture implementation

  class MetalTexture : public Texture {
   public:
    MetalTexture(MetalTextureCache& texture_cache, const TextureKey& key,
                 MTL::Texture* metal_texture, bool track_usage = true);
    ~MetalTexture() override;

    MTL::Texture* GetMetalTexture() const { return metal_texture_; }
    MTL::Texture* GetOrCreateView(u32 host_swizzle, xenos::FetchOpDimension dimension,
                                  bool is_signed);
    MTL::Texture* GetOrCreate3DAs2DView(u32 host_swizzle, xenos::FetchOpDimension dimension,
                                        bool is_signed);
    void Invalidate3DAs2DView() { texture_3d_as_2d_.reset(); }

   private:
    MetalTextureCache& texture_cache_;
    MTL::Texture* metal_texture_;
    std::unique_ptr<MetalTexture> texture_3d_as_2d_;
    std::unordered_map<u64, MTL::Texture*> swizzled_view_cache_;
  };

 private:
  // Metal texture creation helpers
  MTL::Texture* CreateTexture2D(u32 width, u32 height, u32 array_length, MTL::PixelFormat format,
                                MTL::TextureSwizzleChannels swizzle, u32 mip_levels = 1);
  MTL::Texture* CreateTexture3D(u32 width, u32 height, u32 depth, MTL::PixelFormat format,
                                MTL::TextureSwizzleChannels swizzle, u32 mip_levels = 1);
  MTL::Texture* CreateTextureCube(u32 width, MTL::PixelFormat format,
                                  MTL::TextureSwizzleChannels swizzle, u32 mip_levels = 1,
                                  u32 cube_count = 1);

  struct ScaledResolveBuffer {
    MTL::Buffer* buffer = nullptr;
    u64 base_scaled = 0;
    u64 length_scaled = 0;
  };
  struct RetiredScaledResolveBuffer {
    MTL::Buffer* buffer = nullptr;
    u64 submission_id = 0;
    u64 length_scaled = 0;
  };

  bool GetScaledResolveRange(u32 start_unscaled, u32 length_unscaled,
                             u32 length_scaled_alignment_log2, u64& start_scaled_out,
                             u64& length_scaled_out) const;
  bool IsScaledResolveRangeResident(u32 start_unscaled, u32 length_unscaled,
                                    u32 length_scaled_alignment_log2) const;
  bool EnsureScaledResolveBufferRange(u64 start_scaled, u64 length_scaled);
  void ClearScaledResolveBuffers();

  // Null texture factory methods (following existing CreateTexture pattern)
  MTL::Texture* CreateNullTexture2D();
  MTL::Texture* CreateNullTexture3D();
  MTL::Texture* CreateNullTextureCube();

  xenos::ClampMode NormalizeClampMode(xenos::ClampMode clamp_mode) const;

  MetalCommandProcessor* command_processor_;

  // Pre-created null textures for invalid bindings (following existing
  // patterns)
  MTL::Texture* null_texture_2d_ = nullptr;
  MTL::Texture* null_texture_3d_ = nullptr;
  MTL::Texture* null_texture_cube_ = nullptr;

  Norm16Selection r16_selection_;
  Norm16Selection rg16_selection_;
  Norm16Selection rgba16_selection_;

  std::unordered_map<u32, MTL::SamplerState*> sampler_cache_;

  class UploadBufferPool;
  mutable std::mutex upload_buffer_pool_mutex_;
  std::shared_ptr<UploadBufferPool> upload_buffer_pool_;
  MTL::CommandBuffer* upload_batch_command_buffer_ = nullptr;
  bool upload_batch_command_buffer_has_work_ = false;
  u32 upload_batch_depth_ = 0;
  std::unique_ptr<MetalHeapPool> texture_heap_pool_;
  bool supports_bc_texture_compression_ = false;

  std::vector<ScaledResolveBuffer> scaled_resolve_buffers_;
  std::vector<RetiredScaledResolveBuffer> scaled_resolve_retired_buffers_;
  u64 scaled_resolve_retired_bytes_ = 0;
  size_t scaled_resolve_current_buffer_index_ = size_t(-1);
  u64 scaled_resolve_current_range_start_scaled_ = 0;
  u64 scaled_resolve_current_range_length_scaled_ = 0;
};

}  // namespace rex::gpu::metal

#endif  // XENIA_GPU_METAL_METAL_TEXTURE_CACHE_H_
