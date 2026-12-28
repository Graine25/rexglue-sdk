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
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include <rex/assert.h>
#include "gpu/xenos/async_pipeline_creation.h"
#include "gpu/xenos/d3d12/builtin_geometry_shader.h"
#include "gpu/xenos/d3d12/render_target_cache.h"
#include "gpu/xenos/d3d12/shader.h"
#include "gpu/xenos/pipeline/shader/dxbc_translator.h"
#include "gpu/xenos/primitive_processor.h"
#include <rex/xenos/register.h>
#include <rex/xenos/format.h>
#include <rex/xenos/packet.h>
#include <rex/xenos/state.h>
#include <rex/hash.h>
#include <rex/platform.h>
#include <rex/string/text.h>
#include <rex/platform/thread.h>
#include <rex/platform/sync.h>
#include "gpu/xenos/host/d3d12/d3d12_api.h"
#include "gpu/xenos/host/shader_storage.h"
#include "gpu/xenos/pipeline_creation_failure.h"

namespace rex::gpu::d3d12 {

class D3D12CommandProcessor;

class PipelineCache {
 public:
  static constexpr size_t kLayoutUIDEmpty = 0;

  PipelineCache(D3D12CommandProcessor& command_processor, const xenos::RegisterFile& register_file,
                const D3D12RenderTargetCache& render_target_cache, bool bindless_resources_used);
  ~PipelineCache();

  bool Initialize();
  void Shutdown();

  void InitializeShaderStorage(const std::filesystem::path& cache_root, u32 title_id,
                               bool blocking);
  void ShutdownShaderStorage();

  void EndSubmission();

  D3D12Shader* LoadShader(xenos::ShaderType shader_type, const u32* host_address, u32 dword_count);
  void AnalyzeShaderUCode(Shader& shader);

  DXBCShaderTranslator::Modification GetCurrentVertexShaderModification(
      const Shader& shader, Shader::HostVertexShaderType host_vertex_shader_type,
      u32 interpolator_mask) const;
  DXBCShaderTranslator::Modification GetCurrentPixelShaderModification(
      const Shader& shader, u32 interpolator_mask, u32 param_gen_pos,
      xenos::reg::RB_DEPTHCONTROL normalized_depth_control) const;

  bool ConfigurePipeline(D3D12Shader::D3D12Translation* vertex_shader,
                         D3D12Shader::D3D12Translation* pixel_shader,
                         const PrimitiveProcessor::ProcessingResult& primitive_processing_result,
                         xenos::reg::RB_DEPTHCONTROL normalized_depth_control,
                         u32 normalized_color_mask, u32 bound_depth_and_color_render_target_bits,
                         const u32* bound_depth_and_color_render_target_formats,
                         void** pipeline_handle_out, ID3D12RootSignature** root_signature_out,
                         bool transfer_skipped);

  ID3D12PipelineState* GetD3D12PipelineByHandle(void* handle,
                                                bool* is_pending_out = nullptr) const {
    const Pipeline* pipeline = reinterpret_cast<const Pipeline*>(handle);
    if (is_pending_out) {
      *is_pending_out = pipeline->creation.IsPending();
    }
    return pipeline->state.load(std::memory_order_acquire);
  }
  ID3D12RootSignature* GetRootSignatureByHandle(void* handle) const {
    return reinterpret_cast<const Pipeline*>(handle)->root_signature.load(
        std::memory_order_acquire);
  }

 private:
  // NOLINTNEXTLINE(performance-enum-size): packed key bit field, MSVC packs per type
  enum class PipelineStripCutIndex : u32 {
    kNone,
    kFFFF,
    kFFFFFFFF,
  };

  enum class PipelineTessellationMode : u8 {
    kNone,
    kDiscrete,
    kContinuous,
    kAdaptive,
  };

  enum class PipelinePatchType : u8 {
    kNone,
    kLine,
    kTriangle,
    kQuad,
  };

  enum class PipelinePrimitiveTopologyType : u8 {
    kPoint,
    kLine,
    kTriangle,
  };

  // NOLINTNEXTLINE(performance-enum-size): packed key bit field, MSVC packs per type
  enum class PipelineCullMode : u32 {
    kNone,
    kFront,
    kBack,
    kDisableRasterization,
  };

  // NOLINTNEXTLINE(performance-enum-size): packed key bit field, MSVC packs per type
  enum class PipelineBlendFactor : u32 {
    kZero,
    kOne,
    kSrcColor,
    kInvSrcColor,
    kSrcAlpha,
    kInvSrcAlpha,
    kDestColor,
    kInvDestColor,
    kDestAlpha,
    kInvDestAlpha,
    kBlendFactor,
    kInvBlendFactor,
    kSrcAlphaSat,
    kAlphaFactor,
    kInvAlphaFactor,
  };

  REX_PACKED_STRUCT(PipelineRenderTarget, {
    u32 used : 1;
    xenos::ColorRenderTargetFormat format : 4;
    PipelineBlendFactor src_blend : 4;
    PipelineBlendFactor dest_blend : 4;
    xenos::BlendOp blend_op : 3;
    PipelineBlendFactor src_blend_alpha : 4;
    PipelineBlendFactor dest_blend_alpha : 4;
    xenos::BlendOp blend_op_alpha : 3;
    u32 write_mask : 4;

    bool operator==(const PipelineRenderTarget&) const = default;
  });

  REX_PACKED_STRUCT(PipelineDescription, {
    u64 vertex_shader_hash;
    u64 vertex_shader_modification;
    u64 pixel_shader_hash;
    u64 pixel_shader_modification;

    i32 depth_bias;
    f32 depth_bias_slope_scaled;

    PipelineStripCutIndex strip_cut_index : 2;
    u32 primitive_topology_type_or_tessellation_mode : 2;
    PipelineGeometryShader geometry_shader : 2;
    u32 provoking_vertex_last : 1;
    u32 fill_mode_wireframe : 1;
    PipelineCullMode cull_mode : 2;
    u32 front_counter_clockwise : 1;
    u32 depth_clip : 1;
    xenos::MSAASamples host_msaa_samples : 2;
    xenos::DepthRenderTargetFormat depth_format : 1;
    xenos::CompareFunction depth_func : 3;
    u32 depth_write : 1;
    u32 stencil_enable : 1;
    u32 stencil_read_mask : 8;

    u32 stencil_write_mask : 8;
    xenos::StencilOp stencil_front_fail_op : 3;
    xenos::StencilOp stencil_front_depth_fail_op : 3;
    xenos::StencilOp stencil_front_pass_op : 3;
    xenos::CompareFunction stencil_front_func : 3;
    xenos::StencilOp stencil_back_fail_op : 3;
    xenos::StencilOp stencil_back_depth_fail_op : 3;
    xenos::StencilOp stencil_back_pass_op : 3;
    xenos::CompareFunction stencil_back_func : 3;

    u32 stencil_back_read_mask : 8;
    u32 stencil_back_write_mask : 8;

    PipelineRenderTarget render_targets[xenos::kMaxColorRenderTargets];

    bool operator==(const PipelineDescription&) const = default;

    static constexpr u32 kVersion = 0x20261222;
  });

  REX_PACKED_STRUCT(PipelineStoredDescription, {
    u64 description_hash;
    PipelineDescription description;
  });

  struct PipelineRuntimeDescription {
    ID3D12RootSignature* root_signature;
    D3D12Shader::D3D12Translation* vertex_shader;
    D3D12Shader::D3D12Translation* pixel_shader;
    const std::vector<u32>* geometry_shader;
    PipelineDescription description;
  };

  struct Pipeline;

  DXBCOptions GetDXBCOptions() const;

  D3D12Shader* LoadShader(xenos::ShaderType shader_type, const u32* host_address, u32 dword_count,
                          u64 data_hash);

  bool TranslateAnalyzedShader(DXBCShaderTranslator& translator,
                               D3D12Shader::D3D12Translation& translation,
                               IDxbcConverter* dxbc_converter = nullptr,
                               IDxcUtils* dxc_utils = nullptr,
                               IDxcCompiler* dxc_compiler = nullptr);

  bool GetCurrentStateDescription(
      D3D12Shader::D3D12Translation* vertex_shader, D3D12Shader::D3D12Translation* pixel_shader,
      const PrimitiveProcessor::ProcessingResult& primitive_processing_result,
      xenos::reg::RB_DEPTHCONTROL normalized_depth_control, u32 normalized_color_mask,
      u32 bound_depth_and_color_render_target_bits,
      const u32* bound_depth_and_color_render_target_formats,
      PipelineRuntimeDescription& runtime_description_out, bool for_placeholder = false);

  static bool GetGeometryShaderKey(PipelineGeometryShader geometry_shader_type,
                                   bool provoking_vertex_last,
                                   DXBCShaderTranslator::Modification vertex_shader_modification,
                                   DXBCShaderTranslator::Modification pixel_shader_modification,
                                   GeometryShaderKey& key_out);
  const std::vector<u32>& GetGeometryShader(GeometryShaderKey key);

  ID3D12PipelineState* CreateD3D12Pipeline(const PipelineRuntimeDescription& runtime_description);
  bool PrepareRuntimeDescriptionForQueuedCreation(Pipeline* pipeline,
                                                  PipelineRuntimeDescription& runtime_description);
  ID3D12PipelineState* CreateQueuedPipeline(Pipeline* pipeline);
  void AwaitPendingPipeline(Pipeline* pipeline);

  D3D12CommandProcessor& command_processor_;
  const xenos::RegisterFile& register_file_;
  const D3D12RenderTargetCache& render_target_cache_;
  bool bindless_resources_used_;

  string::StringBuffer ucode_disasm_buffer_;
  std::unique_ptr<DXBCShaderTranslator> shader_translator_;
  std::mutex translation_request_lock_;

  IDxbcConverter* dxbc_converter_ = nullptr;
  IDxcUtils* dxc_utils_ = nullptr;
  IDxcCompiler* dxc_compiler_ = nullptr;

  std::unordered_map<u64, std::unique_ptr<D3D12Shader>, rex::IdentityHasher<u64>> shaders_;

  struct LayoutUID {
    size_t uid;
    size_t vector_span_offset;
    size_t vector_span_length;
  };
  std::mutex layouts_mutex_;
  std::vector<D3D12Shader::TextureBinding> texture_binding_layouts_;
  std::unordered_multimap<u64, LayoutUID, rex::IdentityHasher<u64>> texture_binding_layout_map_;
  std::vector<u32> bindless_sampler_layouts_;
  std::unordered_multimap<u64, LayoutUID, rex::IdentityHasher<u64>> bindless_sampler_layout_map_;

  std::unordered_map<GeometryShaderKey, std::vector<u32>, GeometryShaderKey::Hasher>
      geometry_shaders_;

  std::vector<u8> depth_only_pixel_shader_;

  struct Pipeline {
    std::atomic<ID3D12PipelineState*> state{nullptr};
    std::atomic<ID3D12RootSignature*> root_signature{nullptr};
    PipelineRuntimeDescription description;
    D3D12Shader::D3D12Translation* pending_vertex_shader = nullptr;
    D3D12Shader::D3D12Translation* pending_pixel_shader = nullptr;
    PipelineCreationFailure failure;
    u8 priority = 0;
    AsyncPipelineCreation creation;
  };
  struct PipelineCreationPriorityComparator {
    bool operator()(const Pipeline* a, const Pipeline* b) const {
      u8 priority_a = a ? a->priority : 0;
      u8 priority_b = b ? b->priority : 0;
      return priority_a < priority_b;
    }
  };
  std::unordered_multimap<u64, std::unique_ptr<Pipeline>, rex::IdentityHasher<u64>> pipelines_;

  Pipeline* current_pipeline_ = nullptr;

  void StorageWriteThread();
  gpu::ShaderStorage<Shader, PipelineStoredDescription> storage_;

  static bool TakeFailedPipelineRebuild(Pipeline& pipeline);

  void CreationThread(size_t thread_index);
  size_t CreateQueuedPipelinesOnProcessorThread();
  std::mutex creation_request_lock_;
  std::condition_variable creation_request_cond_;
  std::priority_queue<Pipeline*, std::vector<Pipeline*>, PipelineCreationPriorityComparator>
      creation_queue_;
  size_t creation_threads_busy_ = 0;
  std::condition_variable creation_done_cond_;
  std::unique_ptr<rex::platform::Event> creation_completion_event_;
  bool creation_completion_set_event_ = false;
  size_t creation_threads_shutdown_from_ = SIZE_MAX;
  std::vector<std::unique_ptr<rex::platform::Thread>> creation_threads_;
};

}  // namespace rex::gpu::d3d12
