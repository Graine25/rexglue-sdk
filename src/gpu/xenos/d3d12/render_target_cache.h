/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2021 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

#include <rex/hash.h>
#include <rex/assert.h>
#include "gpu/xenos/d3d12/shared_memory.h"
#include "gpu/xenos/d3d12/texture_cache.h"
#include "gpu/xenos/pipeline/render_target/cache.h"
#include "gpu/xenos/pipeline/render_target/edram_dump_shader.h"
#include "gpu/xenos/pipeline/render_target/edram_dump_shader_dxbc.h"
#include "gpu/xenos/draw_state.h"
#include <rex/xenos/format.h>
#include <rex/xenos/state.h>
#include <rex/memory.h>
#include "gpu/xenos/host/d3d12/d3d12_cpu_descriptor_pool.h"
#include "gpu/xenos/host/d3d12/d3d12_provider.h"
#include "gpu/xenos/host/d3d12/d3d12_upload_buffer_pool.h"
#include "gpu/xenos/host/d3d12/d3d12_objects.h"
namespace rex::gpu::d3d12 {

class D3D12CommandProcessor;

class D3D12RenderTargetCache final : public RenderTargetCache {
 public:
  D3D12RenderTargetCache(const xenos::RegisterFile& register_file, const XenosSettings& settings,
                         IPhysicalMemory& memory, const SharedMemory& shared_memory,
                         u32 draw_resolution_scale_x, u32 draw_resolution_scale_y,
                         D3D12CommandProcessor& command_processor, bool bindless_resources_used)
      : RenderTargetCache(register_file, settings, memory, shared_memory, draw_resolution_scale_x,
                          draw_resolution_scale_y),
        command_processor_(command_processor),
        bindless_resources_used_(bindless_resources_used) {}
  ~D3D12RenderTargetCache() override;

  bool Initialize();
  void Shutdown(bool from_destructor = false);

  void CompletedSubmissionUpdated();
  void BeginSubmission();

  Path GetPath() const override { return path_; }

  bool Update(bool is_rasterization_done, xenos::reg::RB_DEPTHCONTROL normalized_depth_control,
              u32 normalized_color_mask, const Shader& vertex_shader,
              const Shader* pixel_shader) override;

  void InvalidateCommandListRenderTargets() {
    are_current_command_list_render_targets_valid_ = false;
  }

  bool IsMSAA2xSupported() const { return msaa_2x_supported_; }

  void WriteEDRAMRawSRVDescriptor(D3D12_CPU_DESCRIPTOR_HANDLE handle);
  void WriteEDRAMRawUAVDescriptor(D3D12_CPU_DESCRIPTOR_HANDLE handle);
  void WriteEDRAMUintPow2SRVDescriptor(D3D12_CPU_DESCRIPTOR_HANDLE handle,
                                       u32 element_size_bytes_pow2);
  void WriteEDRAMUintPow2UAVDescriptor(D3D12_CPU_DESCRIPTOR_HANDLE handle,
                                       u32 element_size_bytes_pow2);

  bool Resolve(IPhysicalMemory& memory, D3D12SharedMemory& shared_memory,
               D3D12TextureCache& texture_cache, u32& written_address_out, u32& written_length_out);

  bool IsGammaRenderTargetAsUnorm16() const { return gamma_render_target_as_unorm16_; }

  bool IsFixed16TruncatedToMinus1To1() const;

  bool IsDepthFloat24Rounded() const { return depth_float24_round_; }
  bool IsDepthFloat24ConvertedInPixelShader() const {
    return depth_float24_convert_in_pixel_shader_;
  }

  DXGI_FORMAT GetColorResourceDXGIFormat(xenos::ColorRenderTargetFormat format) const;
  DXGI_FORMAT GetColorDrawDXGIFormat(xenos::ColorRenderTargetFormat format) const;
  DXGI_FORMAT GetColorOwnershipTransferDXGIFormat(xenos::ColorRenderTargetFormat format,
                                                  bool* is_integer_out = nullptr) const;
  static DXGI_FORMAT GetDepthResourceDXGIFormat(xenos::DepthRenderTargetFormat format);
  static DXGI_FORMAT GetDepthDSVDXGIFormat(xenos::DepthRenderTargetFormat format);
  static DXGI_FORMAT GetDepthSRVDepthDXGIFormat(xenos::DepthRenderTargetFormat format);
  static DXGI_FORMAT GetDepthSRVStencilDXGIFormat(xenos::DepthRenderTargetFormat format);

 protected:
  u32 GetMaxRenderTargetWidth() const override { return D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION; }
  u32 GetMaxRenderTargetHeight() const override { return D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION; }

  std::unique_ptr<RenderTarget> CreateRenderTarget(RenderTargetKey key) override;
  u64 GetRenderTargetUseFrame() const override;
  void RenderTargetReused(RenderTarget& render_target, RenderTargetKey old_key) override;

  bool IsHostDepthEncodingDifferent(xenos::DepthRenderTargetFormat format) const override;

  bool IsStencilTransferredByBitDraws() const override { return !use_stencil_reference_output_; }

  bool IsGammaFormatHostStorageSeparate() const override;

  void RequestPixelShaderInterlockBarrier() override;

 private:
  enum class EDRAMBufferModificationStatus : u8 {
    kUnmodified,
    kAsROV,
    kAsUAV,
  };
  void TransitionEDRAMBuffer(D3D12_RESOURCE_STATES new_state);
  void MarkEDRAMBufferModified(
      EDRAMBufferModificationStatus modification_status = EDRAMBufferModificationStatus::kAsUAV);
  void CommitEDRAMBufferUAVWrites(
      EDRAMBufferModificationStatus commit_status = EDRAMBufferModificationStatus::kAsROV);

  D3D12CommandProcessor& command_processor_;
  bool bindless_resources_used_;

  Path path_ = Path::kHostRenderTargets;

  ID3D12Resource* edram_buffer_ = nullptr;
  D3D12_RESOURCE_STATES edram_buffer_state_;
  EDRAMBufferModificationStatus edram_buffer_modification_status_ =
      EDRAMBufferModificationStatus::kUnmodified;

  enum class EDRAMBufferDescriptorIndex : u8 {
    kRawSRV,
    kR32UintSRV,
    kR32G32UintSRV,
    kR32G32B32A32UintSRV,
    kRawUAV,
    kR32UintUAV,
    kR32G32UintUAV,
    kR32G32B32A32UintUAV,

    kCount,
  };
  ID3D12DescriptorHeap* edram_buffer_descriptor_heap_ = nullptr;
  D3D12_CPU_DESCRIPTOR_HANDLE edram_buffer_descriptor_heap_start_;

  ID3D12RootSignature* resolve_copy_root_signature_ = nullptr;
  struct ResolveCopyShaderCode {
    const void* unscaled;
    size_t unscaled_size;
    const void* scaled;
    size_t scaled_size;
  };
  static const ResolveCopyShaderCode
      kResolveCopyShaders[static_cast<size_t>(draw_state::ResolveCopyShaderIndex::kCount)];
  ID3D12PipelineState*
      resolve_copy_pipelines_[static_cast<size_t>(draw_state::ResolveCopyShaderIndex::kCount)] = {};

  class D3D12RenderTarget final : public RenderTarget {
   public:
    D3D12RenderTarget(RenderTargetKey key, ID3D12Resource* resource,
                      gpu::d3d12::D3D12CPUDescriptorPool::Descriptor&& descriptor_draw,
                      gpu::d3d12::D3D12CPUDescriptorPool::Descriptor&& descriptor_load_separate,
                      gpu::d3d12::D3D12CPUDescriptorPool::Descriptor&& descriptor_srv,
                      gpu::d3d12::D3D12CPUDescriptorPool::Descriptor&& descriptor_srv_stencil,
                      D3D12_RESOURCE_STATES resource_state)
        : RenderTarget(key),
          resource_(resource),
          descriptor_draw_(std::move(descriptor_draw)),
          descriptor_load_separate_(std::move(descriptor_load_separate)),
          descriptor_srv_(std::move(descriptor_srv)),
          descriptor_srv_stencil_(std::move(descriptor_srv_stencil)),
          resource_state_(resource_state) {}

    ID3D12Resource* GetResource() const { return resource_.Get(); }
    const gpu::d3d12::D3D12CPUDescriptorPool::Descriptor& GetDescriptorDraw() const {
      return descriptor_draw_;
    }
    const gpu::d3d12::D3D12CPUDescriptorPool::Descriptor& GetDescriptorSRV() const {
      return descriptor_srv_;
    }
    const gpu::d3d12::D3D12CPUDescriptorPool::Descriptor& GetDescriptorSRVStencil() const {
      return descriptor_srv_stencil_;
    }
    const gpu::d3d12::D3D12CPUDescriptorPool::Descriptor& GetDescriptorLoadSeparate() const {
      return descriptor_load_separate_;
    }

    D3D12_RESOURCE_STATES SetResourceState(D3D12_RESOURCE_STATES new_state) {
      D3D12_RESOURCE_STATES old_state = resource_state_;
      resource_state_ = new_state;
      return old_state;
    }

    u32 GetTemporarySRVDescriptorIndex() const { return temporary_srv_descriptor_index_; }
    void SetTemporarySRVDescriptorIndex(u32 index) { temporary_srv_descriptor_index_ = index; }
    u32 GetTemporarySRVDescriptorIndexStencil() const {
      return temporary_srv_descriptor_index_stencil_;
    }
    void SetTemporarySRVDescriptorIndexStencil(u32 index) {
      temporary_srv_descriptor_index_stencil_ = index;
    }

   private:
    Microsoft::WRL::ComPtr<ID3D12Resource> resource_;
    gpu::d3d12::D3D12CPUDescriptorPool::Descriptor descriptor_draw_;
    gpu::d3d12::D3D12CPUDescriptorPool::Descriptor descriptor_load_separate_;
    gpu::d3d12::D3D12CPUDescriptorPool::Descriptor descriptor_srv_;
    gpu::d3d12::D3D12CPUDescriptorPool::Descriptor descriptor_srv_stencil_;
    D3D12_RESOURCE_STATES resource_state_;
    u32 temporary_srv_descriptor_index_ = UINT32_MAX;
    u32 temporary_srv_descriptor_index_stencil_ = UINT32_MAX;
  };

  enum TransferCBVRegister : u8 {
    kTransferCBVRegisterStencilMask,
    kTransferCBVRegisterAddress,
    kTransferCBVRegisterHostDepthAddress,
  };
  enum TransferSRVRegister : u8 {
    kTransferSRVRegisterColor,
    kTransferSRVRegisterDepth,
    kTransferSRVRegisterStencil,
    kTransferSRVRegisterHostDepth,
    kTransferSRVRegisterCount,
  };
  enum TransferUsedRootParameter : u8 {
    kTransferUsedRootParameterStencilMaskConstant,
    kTransferUsedRootParameterColorSRV,
    kTransferUsedRootParameterDepthSRV,
    kTransferUsedRootParameterStencilSRV,
    kTransferUsedRootParameterAddressConstant,
    kTransferUsedRootParameterHostDepthSRV,
    kTransferUsedRootParameterHostDepthAddressConstant,
    kTransferUsedRootParameterCount,

    kTransferUsedRootParameterStencilMaskConstantBit =
        static_cast<u32>(1) << kTransferUsedRootParameterStencilMaskConstant,
    kTransferUsedRootParameterColorSRVBit = static_cast<u32>(1)
                                            << kTransferUsedRootParameterColorSRV,
    kTransferUsedRootParameterDepthSRVBit = static_cast<u32>(1)
                                            << kTransferUsedRootParameterDepthSRV,
    kTransferUsedRootParameterStencilSRVBit = static_cast<u32>(1)
                                              << kTransferUsedRootParameterStencilSRV,
    kTransferUsedRootParameterAddressConstantBit = static_cast<u32>(1)
                                                   << kTransferUsedRootParameterAddressConstant,
    kTransferUsedRootParameterHostDepthSRVBit = static_cast<u32>(1)
                                                << kTransferUsedRootParameterHostDepthSRV,
    kTransferUsedRootParameterHostDepthAddressConstantBit =
        static_cast<u32>(1) << kTransferUsedRootParameterHostDepthAddressConstant,

    kTransferUsedRootParametersDescriptorMask =
        kTransferUsedRootParameterColorSRVBit | kTransferUsedRootParameterDepthSRVBit |
        kTransferUsedRootParameterStencilSRVBit | kTransferUsedRootParameterHostDepthSRVBit,
  };
  enum class TransferRootSignatureIndex : u8 {
    kColor,
    kDepth,
    kDepthStencil,
    kColorToStencilBit,
    kStencilToStencilBit,
    kColorAndHostDepth,
    kDepthAndHostDepth,
    kDepthStencilAndHostDepth,
    kCount,
  };
  static const u32
      kTransferUsedRootParameters[static_cast<size_t>(TransferRootSignatureIndex::kCount)];
  struct TransferModeTraits {
    TransferOutput output;
    TransferRootSignatureIndex root_signature_no_stencil_ref;
    TransferRootSignatureIndex root_signature_with_stencil_reference;
  };
  static const TransferModeTraits kTransferModes[static_cast<size_t>(TransferMode::kCount)];

  enum : u8 {
    kHostDepthStoreRootParameterConstants,
    kHostDepthStoreRootParameterSource,
    kHostDepthStoreRootParameterDest,
    kHostDepthStoreRootParameterCount,
  };

  enum DumpCbuffer : u8 {
    kDumpCbufferOffsets = kEDRAMDumpShaderDXBCCbufferOffsets,
    kDumpCbufferPitches = kEDRAMDumpShaderDXBCCbufferPitches,
    kDumpCbufferCount = kEDRAMDumpShaderDXBCCbufferCount,
    kDumpCbufferDirectResolve = kEDRAMDumpShaderDXBCCbufferDirectResolve,
  };

  enum DumpRootParameter : u8 {
    kDumpRootParameterOffsets,
    kDumpRootParameterSource,

    kDumpRootParameterColorPitches = kDumpRootParameterSource + 1,
    kDumpRootParameterColorEDRAM,

    kDumpRootParameterColorCount,

    kDumpRootParameterDepthStencil = kDumpRootParameterSource + 1,
    kDumpRootParameterDepthPitches,
    kDumpRootParameterDepthEDRAM,

    kDumpRootParameterDepthCount,

    kDumpRootParameterColorDirectResolve = kDumpRootParameterColorCount,
    kDumpRootParameterColorDirectCount,
    kDumpRootParameterDepthDirectResolve = kDumpRootParameterDepthCount,
    kDumpRootParameterDepthDirectCount,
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

  ID3D12PipelineState* const* GetOrCreateTransferPipelines(TransferShaderKey key);

  void PerformStencilRestores();

  void PerformTransfersAndResolveClears(
      u32 render_target_count, RenderTarget* const* render_targets,
      const std::vector<Transfer>* render_target_transfers,
      const u64* render_target_resolve_clear_values = nullptr,
      const Transfer::Rectangle* resolve_clear_rectangle = nullptr);

  void SetCommandListRenderTargets(RenderTarget* const* depth_and_color_render_targets);

  ID3D12PipelineState* GetOrCreateDumpPipeline(EDRAMDumpShaderKey key);

  bool DirectResolveRenderTargets(
      const draw_state::ResolveRequest& resolve_info,
      const draw_state::ResolveCopyShaderConstants& copy_shader_constants, u32 dump_base,
      u32 dump_row_length_used, u32 dump_pitch, D3D12SharedMemory& shared_memory);

  bool DumpRenderTargets(u32 dump_base, u32 dump_row_length_used, u32 dump_rows, u32 dump_pitch);

  bool use_stencil_reference_output_ = false;

  bool gamma_render_target_as_unorm16_ = false;

  bool depth_float24_round_ = false;
  bool depth_float24_convert_in_pixel_shader_ = false;

  bool msaa_2x_supported_ = false;

  std::shared_ptr<gpu::d3d12::D3D12CPUDescriptorPool> descriptor_pool_color_;
  std::shared_ptr<gpu::d3d12::D3D12CPUDescriptorPool> descriptor_pool_depth_;
  std::shared_ptr<gpu::d3d12::D3D12CPUDescriptorPool> descriptor_pool_srv_;
  gpu::d3d12::D3D12CPUDescriptorPool::Descriptor null_rtv_descriptor_ss_;
  gpu::d3d12::D3D12CPUDescriptorPool::Descriptor null_rtv_descriptor_ms_;

  const RenderTarget* current_command_list_render_targets_[1 + xenos::kMaxColorRenderTargets] = {};
  bool are_current_command_list_render_targets_valid_ = false;

  std::vector<D3D12_CPU_DESCRIPTOR_HANDLE> current_temporary_descriptors_cpu_;
  std::vector<gpu::d3d12::objects::DescriptorCPUGPUHandlePair> current_temporary_descriptors_gpu_;

  ID3D12RootSignature* host_depth_store_root_signature_ = nullptr;
  ID3D12PipelineState*
      host_depth_store_pipelines_[static_cast<size_t>(xenos::MSAASamples::k4X) + 1] = {};

  std::unique_ptr<gpu::d3d12::D3D12UploadBufferPool> transfer_vertex_buffer_pool_;

  ID3D12RootSignature*
      transfer_root_signatures_[static_cast<size_t>(TransferRootSignatureIndex::kCount)] = {};
  std::unordered_map<TransferShaderKey, ID3D12PipelineState*, TransferShaderKey::Hasher>
      transfer_pipelines_;
  std::unordered_map<TransferShaderKey, std::array<ID3D12PipelineState*, 8>,
                     TransferShaderKey::Hasher>
      transfer_stencil_bit_pipelines_;

  std::vector<TransferInvocation> current_transfer_invocations_;

  std::vector<ResolveCopyDumpRectangle> dump_rectangles_;
  std::vector<DumpInvocation> dump_invocations_;

  ID3D12RootSignature* dump_root_signature_color_ = nullptr;
  ID3D12RootSignature* dump_root_signature_depth_ = nullptr;
  std::unordered_map<EDRAMDumpShaderKey, ID3D12PipelineState*, EDRAMDumpShaderKey::Hasher>
      dump_pipelines_;
  ID3D12RootSignature* direct_resolve_root_signature_color_ = nullptr;
  ID3D12RootSignature* direct_resolve_root_signature_depth_ = nullptr;

  ID3D12RootSignature* uint32_rtv_clear_root_signature_ = nullptr;
  ID3D12PipelineState*
      uint32_rtv_clear_pipelines_[2][static_cast<size_t>(xenos::MSAASamples::k4X) + 1] = {};

  std::vector<Transfer> clear_transfers_[2];

  std::vector<u32> built_shader_;

  ID3D12RootSignature* resolve_rov_clear_root_signature_ = nullptr;
  ID3D12PipelineState* resolve_rov_clear_32bpp_pipeline_ = nullptr;
  ID3D12PipelineState* resolve_rov_clear_64bpp_pipeline_ = nullptr;
};

}  // namespace rex::gpu::d3d12
