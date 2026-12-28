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

#include <algorithm>
#include <array>
#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <rex/assert.h>
#include "gpu/xenos/command_processor.h"
#include "gpu/xenos/d3d12/deferred_command_list.h"
#include "gpu/xenos/d3d12/d3d12_xenos_graphics_driver.h"
#include "gpu/xenos/d3d12/pipeline_cache.h"
#include "gpu/xenos/d3d12/primitive_processor.h"
#include "gpu/xenos/d3d12/render_target_cache.h"
#include "gpu/xenos/d3d12/shared_memory.h"
#include "gpu/xenos/d3d12/texture_cache.h"
#include "gpu/xenos/pipeline/shader/dxbc.h"
#include "gpu/xenos/pipeline/shader/dxbc_translator.h"
#include <rex/xenos/register.h>
#include "gpu/xenos/draw_state.h"
#include <rex/xenos/format.h>
#include <rex/xenos/state.h>
#include "gpu/xenos/host/d3d12/d3d12_descriptor_heap_pool.h"
#include "gpu/xenos/host/d3d12/d3d12_provider.h"
#include "gpu/xenos/host/d3d12/d3d12_settings.h"
#include "gpu/xenos/host/d3d12/d3d12_upload_buffer_pool.h"
#include "gpu/xenos/host/d3d12/d3d12_objects.h"
#include "gpu/xenos/host/d3d12/d3d12_profile_zones.h"
#ifdef REXGLUE_ENABLE_PERF_COUNTERS
#include "gpu/xenos/xenos_counters.h"
#endif

namespace rex::gpu::d3d12 {

class D3D12CommandProcessor : public CommandProcessor {
 public:
  explicit D3D12CommandProcessor(D3D12XenosGraphicsDriver* graphics_system, const TitleInfo& info,
                                 IPhysicalMemory& memory, IPhysicalWriteWatch& watch,
                                 IGuestInterrupts& interrupts);
  ~D3D12CommandProcessor();

  void ClearCaches() override;
  void InvalidateGPUMemory() override;

  void InitializeShaderStorage(const std::filesystem::path& cache_root, u32 title_id,
                               bool blocking) override;

  const D3D12Settings& GetD3D12Settings() const;

  gpu::d3d12::D3D12Provider& GetD3D12Provider() const {
    return *static_cast<gpu::d3d12::D3D12Provider*>(graphics_system_->GetProvider());
  }

#ifdef REXGLUE_ENABLE_PROFILING
  gpu::d3d12::D3D12ProfileZones& GetGPUProfileZones() const { return *gpu_profile_zones_; }
#endif

  DeferredCommandList& GetDeferredCommandList() {
    REX_ASSERT(submission_open_);
    return deferred_command_list_;
  }

  u64 GetCurrentSubmission() const { return submission_current_; }
  u64 GetCompletedSubmission() const { return submission_completed_; }

  void NotifyQueueOperationsDoneDirectly() {
    queue_operations_done_since_submission_signal_ = true;
  }

  u64 GetCurrentFrame() const { return frame_current_; }
  u64 GetCompletedFrame() const { return frame_completed_; }

  bool PushTransitionBarrier(ID3D12Resource* resource, D3D12_RESOURCE_STATES old_state,
                             D3D12_RESOURCE_STATES new_state,
                             UINT subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES);
  void PushAliasingBarrier(ID3D12Resource* old_resource, ID3D12Resource* new_resource);
  void PushUAVBarrier(ID3D12Resource* resource);
  void SubmitBarriers();

  ID3D12RootSignature* GetRootSignature(const DXBCShader* vertex_shader,
                                        const DXBCShader* pixel_shader, bool tessellated);

  gpu::d3d12::D3D12UploadBufferPool& GetConstantBufferPool() const {
    return *constant_buffer_pool_;
  }

  D3D12_CPU_DESCRIPTOR_HANDLE GetViewBindlessHeapCPUStart() const {
    REX_ASSERT(bindless_resources_used_);
    return view_bindless_heap_cpu_start_;
  }
  u32 RequestPersistentViewBindlessDescriptor();
  void ReleaseViewBindlessDescriptorImmediately(u32 descriptor_index) noexcept;
  bool RequestOneUseSingleViewDescriptors(
      u32 count, gpu::d3d12::objects::DescriptorCPUGPUHandlePair* handles_out);
  enum class SystemBindlessView : u8 {
    kSharedMemoryRawSRVAndNullRawUAVStart,
    kSharedMemoryRawSRV = kSharedMemoryRawSRVAndNullRawUAVStart,
    kNullRawUAV,

    kNullRawSRVAndSharedMemoryRawUAVStart,
    kNullRawSRV = kNullRawSRVAndSharedMemoryRawUAVStart,
    kSharedMemoryRawUAV,

    kSharedMemoryR32UintSRV,
    kSharedMemoryR32G32UintSRV,
    kSharedMemoryR32G32B32A32UintSRV,
    kSharedMemoryR32UintUAV,
    kSharedMemoryR32G32UintUAV,
    kSharedMemoryR32G32B32A32UintUAV,

    kEDRAMRawSRV,
    kEDRAMR32UintSRV,
    kEDRAMR32G32UintSRV,
    kEDRAMR32G32B32A32UintSRV,
    kEDRAMRawUAV,
    kEDRAMR32UintUAV,
    kEDRAMR32G32UintUAV,
    kEDRAMR32G32B32A32UintUAV,

    kGammaRampTableSRV,
    kGammaRampPWLSRV,

    kUnboundedSRVsStart,
    kNullTexture2DArray = kUnboundedSRVsStart,
    kNullTexture3D,

    kCount,
  };
  gpu::d3d12::objects::DescriptorCPUGPUHandlePair GetSystemBindlessViewHandlePair(
      SystemBindlessView view) const;
  gpu::d3d12::objects::DescriptorCPUGPUHandlePair GetSharedMemoryUintPow2BindlessSRVHandlePair(
      u32 element_size_bytes_pow2) const;
  gpu::d3d12::objects::DescriptorCPUGPUHandlePair GetSharedMemoryUintPow2BindlessUAVHandlePair(
      u32 element_size_bytes_pow2) const;
  gpu::d3d12::objects::DescriptorCPUGPUHandlePair GetEDRAMUintPow2BindlessSRVHandlePair(
      u32 element_size_bytes_pow2) const;
  gpu::d3d12::objects::DescriptorCPUGPUHandlePair GetEDRAMUintPow2BindlessUAVHandlePair(
      u32 element_size_bytes_pow2) const;

  ID3D12Resource* RequestScratchGPUBuffer(u32 size, D3D12_RESOURCE_STATES state);
  void ReleaseScratchGPUBuffer(ID3D12Resource* buffer, D3D12_RESOURCE_STATES new_state);

  ID3D12PipelineState* GetD3D12PipelineByHandle(void* handle) const {
    return pipeline_cache_->GetD3D12PipelineByHandle(handle);
  }

  void SetExternalPipeline(ID3D12PipelineState* pipeline);
  void SetExternalGraphicsRootSignature(ID3D12RootSignature* root_signature);
  void SetViewport(const D3D12_VIEWPORT& viewport);
  void SetScissorRect(const D3D12_RECT& scissor_rect);
  void SetStencilReference(u32 stencil_ref);
  void SetPrimitiveTopology(D3D12_PRIMITIVE_TOPOLOGY primitive_topology);

  std::string GetWindowTitleText() const;

 protected:
  bool SetupContext() override;
  void ShutdownContext() override;

  bool ExecutePacketType3_EVENT_WRITE_ZPD(memory::RingBuffer* reader, u32 packet,
                                          u32 count) override;

  void OnGammaRamp256EntryTableValueWritten() override;
  void OnGammaRampPWLValueWritten() override;

  void IssueSwap(u32 frontbuffer_ptr, u32 frontbuffer_width, u32 frontbuffer_height) override;

  void OnPrimaryBufferEnd() override;
  void OnPacketMemoryWrite(u32 address, u32 length) override;
  void OnFetchCacheInvalidate() override;

  Shader* LoadShader(xenos::ShaderType shader_type, u32 guest_address, const u32* host_address,
                     u32 dword_count) override;

  bool IssueDraw(xenos::PrimitiveType primitive_type, u32 index_count, IndexBuffer* index_buffer,
                 bool major_mode_explicit) override;
  bool IssueCopy() override;

 private:
  static constexpr u32 kQueueFrames = 3;

  enum RootParameter : u8 {
    kRootParameterBindfulFetchConstants = 0,
    kRootParameterBindfulFloatConstantsVertex,
    kRootParameterBindfulFloatConstantsPixel,
    kRootParameterBindfulSystemConstants,
    kRootParameterBindfulBoolLoopConstants,
    kRootParameterBindfulSharedMemoryAndEDRAM,

    kRootParameterBindfulCountBase,

    kRootParameterBindfulCountMax = kRootParameterBindfulCountBase + 4,

    kRootParameterBindlessFetchConstants = 0,
    kRootParameterBindlessFloatConstantsVertex,
    kRootParameterBindlessFloatConstantsPixel,
    kRootParameterBindlessDescriptorIndicesPixel,
    kRootParameterBindlessDescriptorIndicesVertex,
    kRootParameterBindlessSystemConstants,
    kRootParameterBindlessBoolLoopConstants,
    kRootParameterBindlessSharedMemory,
    kRootParameterBindlessSamplerHeap,
    kRootParameterBindlessViewHeap,

    kRootParameterBindlessCount,
  };

  struct RootBindfulExtraParameterIndices {
    u32 textures_pixel;
    u32 samplers_pixel;
    u32 textures_vertex;
    u32 samplers_vertex;
    static constexpr u32 kUnavailable = UINT32_MAX;
  };
  static u32 GetRootBindfulExtraParameterIndices(const DXBCShader* vertex_shader,
                                                 const DXBCShader* pixel_shader,
                                                 RootBindfulExtraParameterIndices& indices_out);

  void CheckSubmissionFence(u64 await_submission);
  bool BeginSubmission(bool is_guest_command);
  bool EndSubmission(bool is_swap);
  bool AwaitAllQueueOperationsCompletion() {
    CheckSubmissionFence(submission_current_);
    return submission_completed_ + 1 >= submission_current_;
  }
  void LogDeviceRemovalDiagnostics(ID3D12Device* device, HRESULT reason);

  void UpdateDebugMarkersEnabled();
  void PushDebugMarker(const char* format, ...);
  void PopDebugMarker();
  void InsertDebugMarker(const char* format, ...);
  bool AreDebugMarkersEnabled() const { return debug_markers_enabled_; }

  void ClearCommandAllocatorCache();

  u64 RequestViewBindfulDescriptors(u64 previous_heap_index, u32 count_for_partial_update,
                                    u32 count_for_full_update,
                                    D3D12_CPU_DESCRIPTOR_HANDLE& cpu_handle_out,
                                    D3D12_GPU_DESCRIPTOR_HANDLE& gpu_handle_out);
  u64 RequestSamplerBindfulDescriptors(u64 previous_heap_index, u32 count_for_partial_update,
                                       u32 count_for_full_update,
                                       D3D12_CPU_DESCRIPTOR_HANDLE& cpu_handle_out,
                                       D3D12_GPU_DESCRIPTOR_HANDLE& gpu_handle_out);

  void UpdateFixedFunctionState(const draw_state::HostViewport& host_viewport,
                                const draw_state::Scissor& scissor, bool primitive_polygonal,
                                xenos::reg::RB_DEPTHCONTROL normalized_depth_control,
                                u32 normalized_color_mask,
                                u32 bound_depth_and_color_render_target_bits,
                                bool pixel_shader_writes_depth);
  void UpdateSystemConstantValues(bool shared_memory_is_uav, bool primitive_polygonal,
                                  u32 line_loop_closing_index, xenos::Endian index_endian,
                                  const draw_state::HostViewport& host_viewport,
                                  u32 used_texture_mask, u32 stacked_fetch_texture_mask,
                                  xenos::reg::RB_DEPTHCONTROL normalized_depth_control,
                                  u32 normalized_color_mask);
  bool UpdateBindings(const D3D12Shader* vertex_shader, const D3D12Shader* pixel_shader,
                      ID3D12RootSignature* root_signature, bool shared_memory_is_uav);
  bool IssueCopyReadbackResolvePath();
  bool IssueDrawMemexportReadbackFullPath(u32 total_size);
  bool IssueDrawMemexportReadbackFastPath(u32 total_size);

  ID3D12Resource* RequestReadbackBuffer(u32 size);
  struct ReadbackBuffer {
    ID3D12Resource* buffers[2] = {nullptr, nullptr};
    u32 sizes[2] = {0, 0};
    void* mapped_data[2] = {nullptr, nullptr};
    u64 submission_written[2] = {0, 0};
    u32 written_size[2] = {0, 0};
    u32 current_index = 0;
    u64 last_used_frame = 0;
  };
  void RetireReadbackSlot(ReadbackBuffer& readback, u32 index);
  void EvictOldReadbackBuffers(std::unordered_map<u64, ReadbackBuffer>& buffer_map);

  bool InitializeOcclusionQueryResources();
  void ShutdownOcclusionQueryResources();
#ifdef REXGLUE_ENABLE_PERF_COUNTERS
  void InitializeGPUTiming();
  void ShutdownGPUTiming();
  void CollectGPUTimestamps(u64 first_submission, u64 last_submission);
#endif
  bool BeginGuestOcclusionQuery(u32 sample_count_address);
  bool EndGuestOcclusionQuery(xenos::DepthSampleCounts* sample_counts);
  void DisableHostOcclusionQueries();
  u64 NormalizeOcclusionSamples(u64 samples) const;
  void WriteGuestOcclusionResult(xenos::DepthSampleCounts* sample_counts, u64 samples);

  void WriteGammaRampSRV(bool is_pwl, D3D12_CPU_DESCRIPTOR_HANDLE handle) const;

  bool device_removed_ = false;

  bool cache_clear_requested_ = false;

  HANDLE fence_completion_event_ = nullptr;

  bool submission_open_ = false;
  u64 submission_current_ = 1;
  u64 submission_completed_ = 0;
  ID3D12Fence* submission_fence_ = nullptr;

  ID3D12Fence* queue_operations_since_submission_fence_ = nullptr;
  u64 queue_operations_since_submission_fence_last_ = 0;
  bool queue_operations_done_since_submission_signal_ = false;

  u64 frame_current_ = 1;
  u64 frame_completed_ = 0;
  u64 closed_frame_submissions_[kQueueFrames] = {};

  struct CommandAllocator {
    ID3D12CommandAllocator* command_allocator;
    u64 last_usage_submission;
    CommandAllocator* next;
  };
  CommandAllocator* command_allocator_writable_first_ = nullptr;
  CommandAllocator* command_allocator_writable_last_ = nullptr;
  CommandAllocator* command_allocator_submitted_first_ = nullptr;
  CommandAllocator* command_allocator_submitted_last_ = nullptr;
  ID3D12GraphicsCommandList* command_list_ = nullptr;
  ID3D12GraphicsCommandList1* command_list_1_ = nullptr;
  DeferredCommandList deferred_command_list_;

  bool debug_markers_enabled_ = false;

  draw_state::HostViewportCache host_viewport_cache_;

  bool bindless_resources_used_ = false;

  std::unique_ptr<D3D12SharedMemory> shared_memory_;

  std::unique_ptr<D3D12RenderTargetCache> render_target_cache_;

  static constexpr u32 kWindowTitleStateValid = u32{1} << 31;
  std::atomic<u32> window_title_state_{0};

  std::unique_ptr<gpu::d3d12::D3D12UploadBufferPool> constant_buffer_pool_;

  static constexpr u32 kViewBindfulHeapSize = 32768;
  static_assert(kViewBindfulHeapSize <= D3D12_MAX_SHADER_VISIBLE_DESCRIPTOR_HEAP_SIZE_TIER_1);
  std::unique_ptr<gpu::d3d12::D3D12DescriptorHeapPool> view_bindful_heap_pool_;
  ID3D12DescriptorHeap* view_bindful_heap_current_;
  static constexpr u32 kViewBindlessHeapSize = 262144;
  static_assert(kViewBindlessHeapSize <= D3D12_MAX_SHADER_VISIBLE_DESCRIPTOR_HEAP_SIZE_TIER_2);
  ID3D12DescriptorHeap* view_bindless_heap_ = nullptr;
  D3D12_CPU_DESCRIPTOR_HANDLE view_bindless_heap_cpu_start_;
  D3D12_GPU_DESCRIPTOR_HANDLE view_bindless_heap_gpu_start_;
  u32 view_bindless_heap_allocated_ = 0;
  std::vector<u32> view_bindless_heap_free_;
  u32 view_bindless_heap_free_count_ = 0;
  std::deque<std::pair<u32, u64>> view_bindless_one_use_descriptors_;

  static constexpr u32 kSamplerHeapSize = 2000;
  static_assert(kSamplerHeapSize <= D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE);
  std::unique_ptr<gpu::d3d12::D3D12DescriptorHeapPool> sampler_bindful_heap_pool_;
  ID3D12DescriptorHeap* sampler_bindful_heap_current_;
  ID3D12DescriptorHeap* sampler_bindless_heap_current_ = nullptr;
  D3D12_CPU_DESCRIPTOR_HANDLE sampler_bindless_heap_cpu_start_;
  D3D12_GPU_DESCRIPTOR_HANDLE sampler_bindless_heap_gpu_start_;
  u32 sampler_bindless_heap_allocated_ = 0;
  std::deque<std::pair<ID3D12DescriptorHeap*, u64>> sampler_bindless_heaps_overflowed_;
  std::unordered_map<u64, u32> texture_cache_bindless_sampler_map_;

  std::mutex root_signatures_bindful_mutex_;
  std::unordered_map<u32, ID3D12RootSignature*> root_signatures_bindful_;
  ID3D12RootSignature* root_signature_bindless_vs_ = nullptr;
  ID3D12RootSignature* root_signature_bindless_ds_ = nullptr;

  std::unique_ptr<D3D12PrimitiveProcessor> primitive_processor_;

  std::unique_ptr<PipelineCache> pipeline_cache_;

  std::unique_ptr<D3D12TextureCache> texture_cache_;

  Microsoft::WRL::ComPtr<ID3D12Resource> gamma_ramp_buffer_;
  D3D12_RESOURCE_STATES gamma_ramp_buffer_state_;
  Microsoft::WRL::ComPtr<ID3D12Resource> gamma_ramp_upload_buffer_;
  u8* gamma_ramp_upload_buffer_mapping_ = nullptr;
  bool gamma_ramp_256_entry_table_up_to_date_ = false;
  bool gamma_ramp_pwl_up_to_date_ = false;

  struct ApplyGammaConstants {
    u32 size[2];
  };
  enum class ApplyGammaRootParameter : u8 {
    kConstants,
    kDestination,
    kSource,
    kRamp,

    kCount,
  };
  Microsoft::WRL::ComPtr<ID3D12RootSignature> apply_gamma_root_signature_;
  Microsoft::WRL::ComPtr<ID3D12PipelineState> apply_gamma_table_pipeline_;
  Microsoft::WRL::ComPtr<ID3D12PipelineState> apply_gamma_table_fxaa_luma_pipeline_;
  Microsoft::WRL::ComPtr<ID3D12PipelineState> apply_gamma_pwl_pipeline_;
  Microsoft::WRL::ComPtr<ID3D12PipelineState> apply_gamma_pwl_fxaa_luma_pipeline_;

  struct FXAAConstants {
    u32 size[2];
    f32 size_inv[2];
  };
  enum class FXAARootParameter : u8 {
    kConstants,
    kDestination,
    kSource,

    kCount,
  };
  Microsoft::WRL::ComPtr<ID3D12RootSignature> fxaa_root_signature_;
  Microsoft::WRL::ComPtr<ID3D12PipelineState> fxaa_pipeline_;
  Microsoft::WRL::ComPtr<ID3D12PipelineState> fxaa_extreme_pipeline_;

  struct ResolveDownscaleConstants {
    u32 scale_x;
    u32 scale_y;
    u32 pixel_size_log2;
    u32 tile_count;
    u32 half_pixel_offset;
  };
  enum class ResolveDownscaleRootParameter : u8 {
    kConstants,
    kSource,
    kDestination,

    kCount,
  };
  Microsoft::WRL::ComPtr<ID3D12RootSignature> resolve_downscale_root_signature_;
  Microsoft::WRL::ComPtr<ID3D12PipelineState> resolve_downscale_pipeline_;
  Microsoft::WRL::ComPtr<ID3D12Resource> resolve_downscale_buffer_;
  u32 resolve_downscale_buffer_size_ = 0;

  static constexpr DXGI_FORMAT kFXAASourceTextureFormat = DXGI_FORMAT_R16G16B16A16_UNORM;
  Microsoft::WRL::ComPtr<ID3D12Resource> fxaa_source_texture_;
  u64 fxaa_source_texture_submission_ = 0;

  std::vector<D3D12_RESOURCE_BARRIER> barriers_;

  std::deque<std::pair<u64, ID3D12Resource*>> resources_for_deletion_;

  static constexpr u32 kScratchBufferSizeIncrement = 16 * 1024 * 1024;
  ID3D12Resource* scratch_buffer_ = nullptr;
  u32 scratch_buffer_size_ = 0;
  D3D12_RESOURCE_STATES scratch_buffer_state_;
  bool scratch_buffer_used_ = false;

  ID3D12Resource* readback_buffer_ = nullptr;
  u32 readback_buffer_size_ = 0;
  std::unordered_map<u64, ReadbackBuffer> readback_buffers_;
  std::unordered_map<u64, ReadbackBuffer> memexport_readback_buffers_;

  Microsoft::WRL::ComPtr<ID3D12QueryHeap> occlusion_query_heap_;
  Microsoft::WRL::ComPtr<ID3D12Resource> occlusion_query_readback_;
  u64* occlusion_query_readback_mapping_ = nullptr;
  bool occlusion_query_resources_available_ = false;
  struct ActiveOcclusionQuery {
    u32 sample_count_address = 0;
    u32 host_index = UINT32_MAX;
    bool valid = false;
  } active_occlusion_query_;

#ifdef REXGLUE_ENABLE_PROFILING
  std::unique_ptr<gpu::d3d12::D3D12ProfileZones> gpu_profile_zones_ =
      std::make_unique<gpu::d3d12::D3D12ProfileZones>();
#endif

#ifdef REXGLUE_ENABLE_PERF_COUNTERS
  bool gpu_timing_ = false;
  Microsoft::WRL::ComPtr<ID3D12QueryHeap> gpu_timestamp_heap_;
  Microsoft::WRL::ComPtr<ID3D12Resource> gpu_timestamp_readback_;
  GPUTimestampRing gpu_timestamp_ring_;
  GPUTimeCounters gpu_time_counters_;
#endif

  D3D12_VIEWPORT ff_viewport_;
  D3D12_RECT ff_scissor_;
  f32 ff_blend_factor_[4];
  u32 ff_stencil_ref_;
  u32 ff_stencil_ref_back_ = 0;
  f32 ff_depth_bias_ = 0.0f;
  f32 ff_depth_bias_slope_scaled_ = 0.0f;
  bool ff_viewport_update_needed_;
  bool ff_scissor_update_needed_;
  bool ff_blend_factor_update_needed_;
  bool ff_stencil_ref_update_needed_;
  bool ff_depth_bias_update_needed_ = true;

  void* current_guest_pipeline_;
  ID3D12PipelineState* current_external_pipeline_;

  ID3D12RootSignature* current_graphics_root_signature_;
  RootBindfulExtraParameterIndices current_graphics_root_bindful_extras_;
  u32 current_graphics_root_up_to_date_;

  DXBCShaderTranslator::SystemConstants system_constants_;
  bool system_constants_layer_borders_used_ = false;
  bool system_constants_layer_borders_uploaded_ = false;

  struct ConstantBufferBinding {
    D3D12_GPU_VIRTUAL_ADDRESS address;
    bool up_to_date;
  };
  ConstantBufferBinding cbuffer_binding_system_;
  ConstantBufferBinding cbuffer_binding_float_vertex_;
  ConstantBufferBinding cbuffer_binding_float_pixel_;
  ConstantBufferBinding cbuffer_binding_bool_loop_;
  ConstantBufferBinding cbuffer_binding_fetch_;
  ConstantBufferBinding cbuffer_binding_descriptor_indices_vertex_;
  ConstantBufferBinding cbuffer_binding_descriptor_indices_pixel_;

  std::optional<bool> current_shared_memory_binding_is_uav_;

  u64 draw_view_bindful_heap_index_;
  u64 draw_sampler_bindful_heap_index_;

  bool bindful_textures_written_vertex_;
  bool bindful_textures_written_pixel_;
  bool bindful_samplers_written_vertex_;
  bool bindful_samplers_written_pixel_;
  size_t current_texture_layout_uid_vertex_;
  size_t current_texture_layout_uid_pixel_;
  size_t current_sampler_layout_uid_vertex_;
  size_t current_sampler_layout_uid_pixel_;
  std::vector<D3D12TextureCache::TextureSRVKey> current_texture_srv_keys_vertex_;
  std::vector<D3D12TextureCache::TextureSRVKey> current_texture_srv_keys_pixel_;
  std::vector<D3D12TextureCache::SamplerParameters> current_samplers_vertex_;
  std::vector<D3D12TextureCache::SamplerParameters> current_samplers_pixel_;
  std::vector<u32> current_sampler_bindless_indices_vertex_;
  std::vector<u32> current_sampler_bindless_indices_pixel_;

  D3D12_GPU_DESCRIPTOR_HANDLE gpu_handle_shared_memory_srv_and_edram_;
  D3D12_GPU_DESCRIPTOR_HANDLE gpu_handle_shared_memory_uav_and_edram_;
  D3D12_GPU_DESCRIPTOR_HANDLE gpu_handle_textures_vertex_;
  D3D12_GPU_DESCRIPTOR_HANDLE gpu_handle_textures_pixel_;
  D3D12_GPU_DESCRIPTOR_HANDLE gpu_handle_samplers_vertex_;
  D3D12_GPU_DESCRIPTOR_HANDLE gpu_handle_samplers_pixel_;

  D3D_PRIMITIVE_TOPOLOGY primitive_topology_;
};

}  // namespace rex::gpu::d3d12
