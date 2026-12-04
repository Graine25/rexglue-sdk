/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_METAL_METAL_COMMAND_PROCESSOR_H_
#define XENIA_GPU_METAL_METAL_COMMAND_PROCESSOR_H_

#include <dispatch/dispatch.h>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <queue>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <xxhash.h>

#include <rex/platform.h>
#include <rex/string/text.h>
#include "gpu/xenos/command_processor.h"
#include "gpu/xenos/draw_state.h"
#include "gpu/xenos/metal/argument_binder.h"
#include "gpu/xenos/metal/primitive_processor.h"
#include "gpu/xenos/metal/render_target_cache.h"
#include "gpu/xenos/metal/shader.h"
#include "gpu/xenos/metal/shared_memory.h"
#include "gpu/xenos/metal/texture_cache.h"
#include "gpu/xenos/metal/zpd_visibility_pool.h"
#include "gpu/xenos/host/shader_storage.h"
#include "gpu/xenos/pipeline/shader/spirv_translator.h"
#include "gpu/xenos/host/metal/metal_api.h"
#include "gpu/xenos/host/metal/metal_provider.h"
#include <rex/types.h>
#include "gpu/xenos/metal/metal_xenos_graphics_driver.h"
#include "gpu/xenos/pipeline/shader/shader.h"

namespace MTL {
class Heap;
class SharedEvent;
}  // namespace MTL

namespace rex::gpu::metal {

class MetalXenosGraphicsDriver;

class MetalCommandProcessor : public CommandProcessor {
 protected:
#define OVERRIDING_BASE_CMDPROCESSOR
#include "../pm4_command_processor_declare.h"
#undef OVERRIDING_BASE_CMDPROCESSOR

 public:
  MetalCommandProcessor(MetalXenosGraphicsDriver* graphics_system, const TitleInfo& info,
                        IPhysicalMemory& memory, IPhysicalWriteWatch& watch,
                        IGuestInterrupts& interrupts);
  ~MetalCommandProcessor();

  const MetalSettings& GetMetalSettings() const;

  void ClearCaches() override;
  void InvalidateGPUMemory() override;
  void ClearReadbackBuffers() override;

  // Guest memory a resolve or memexport draw wrote from the still-open command
  // buffer. Cleared once a split puts the writes behind a queue boundary.
  void MarkResolvedMemory(u32 base_ptr, u32 length);
  bool IsResolvedMemory(u32 base_ptr, u32 length) const;
  void ClearResolvedMemory();

  metal::MetalProvider& GetMetalProvider() const;

  // Get the Metal device and command queue
  MTL::Device* GetMetalDevice() const { return device_; }
  MTL::CommandQueue* GetMetalCommandQueue() const { return command_queue_; }
  MTL::CommandBuffer* GetCurrentCommandBuffer() const { return current_command_buffer_; }
  bool HasActiveRenderEncoder() const { return current_render_encoder_ != nullptr; }
  u32 current_draw_index() const { return current_draw_index_; }
  u64 GetCurrentSubmission() const;
  u64 GetCompletedSubmission() const override;
  // The frame being recorded, or the next one between frames.
  u64 GetCurrentFrame() const { return frame_current_; }
  u64 GetCompletedFrame() const { return frame_completed_; }
  // What a command buffer was created for, to attribute the per-frame count.
  // Submission kinds name what ended the previous one, since that is what
  // forced a new submission to be started.
  enum class CommandBufferKind : u32 {
    kSubmissionOther,
    kSubmissionCopyToDrawSync,
    kSubmissionZpdQuery,
    kSubmissionUniformsRollover,
    kSubmissionPrimaryBufferEnd,
    kSubmissionWait,
    kTextureUploadBatch,
    kTextureUploadPrivate,
    kTextureOther,
    kRenderTargetResolve,
    kRenderTargetDump,
    kRenderTargetOther,
    kCount,
  };

  MTL::CommandBuffer* EnsureCommandBuffer();
  // Creates a command buffer with GPU time accounting attached. Every command
  // buffer the backend commits outside the submission one has to come from
  // here, or its work is missing from gpu_busy_us_per_frame.
  MTL::CommandBuffer* CreateAccountedCommandBuffer(CommandBufferKind kind);
  // For one released without ever being committed - its completion handler
  // will never run, so the accounting has to be released by hand.
  void DiscardAccountedCommandBuffer(MTL::CommandBuffer* command_buffer, CommandBufferKind kind);
  void EndRenderEncoder();
  void ResetRenderEncoderResourceUsage();
  void UseRenderEncoderResource(MTL::Resource* resource, MTL::ResourceUsage usage);
  void EnsureCommandBufferAutoreleasePool();
  void DrainCommandBufferAutoreleasePool();
  // Sub-allocates from a command-buffer scoped pool, recycled once the GPU is
  // done with it.
  bool AcquireSpirvArgumentBufferSlice(u32 bytes, u32 alignment, MTL::Buffer** buffer_out,
                                       NS::UInteger* offset_out);
  MTL::SamplerState* GetNullSampler() const { return null_sampler_; }

  // Get current render pass descriptor (for render target binding)
  MTL::RenderPassDescriptor* GetCurrentRenderPassDescriptor();

  // Force issue a swap to push render target to presenter (for trace dumps)
  void ForceIssueSwap();
  bool HasSeenSwap() const { return saw_swap_; }

 protected:
  bool SetupContext() override;
  void ShutdownContext() override;
  std::string MakeTitleStateSuffix() const override;
  void InitializeShaderStorage(const std::filesystem::path& cache_root, u32 title_id, bool blocking,
                               std::function<void()> completion_callback = nullptr) override;

  // Flush pending GPU work before entering wait state.
  // This ensures Metal command buffers are submitted and completed before
  // the autorelease pool is drained, preventing hangs from deferred
  // deallocation.
  void PrepareForWait(bool is_memory = false, u32 address = 0, u32 attempt = 0) override;
  void PollCompletedSubmission() override;

  // ZPD occlusion query backend overrides. Metal has no query pool object:
  // visibility counting is a render encoder mode writing into an offset of the
  // pass descriptor's visibility result buffer, so the buffer must be attached
  // before the encoder is created and a segment can't outlive its encoder.
  void EnsureQueryResources() override;
  void ShutdownQueryResources() override;
  bool IsQueryPoolReady() const override;
  bool CanOpenQuery() const override;
  QueryOpenResult OpenQuery(bool can_close_submission) override;
  bool CloseQuery(ReportHandle report_handle, const VIZQueryHandle& viz,
                  u64& out_submission) override;
  void PumpQueryResolves() override;
  bool AwaitQueryResolve(ReportHandle report_handle, u64 wait_for_submission) override;

  // Use base class WriteRegister - don't override with empty implementation!
  // The base class stores values in register_file_->values[] which we need.
  void OnPrimaryBufferEnd() override;
  void OnGammaRamp256EntryTableValueWritten() override;
  void OnGammaRampPWLValueWritten() override;

  void IssueSwap(u32 frontbuffer_ptr, u32 frontbuffer_width, u32 frontbuffer_height) override;

  Shader* LoadShader(xenos::ShaderType shader_type, const u32* host_address,
                     u32 dword_count) override;

  bool IssueDraw(xenos::PrimitiveType primitive_type, u32 index_count,
                 IndexBuffer* index_buffer_info, bool major_mode_explicit) override;
  // The guest draw path. Resources go through the argument buffer that
  // MetalArgumentBinder builds instead of Metal slots.
  bool EncodeDraw(Shader* vertex_shader, Shader* pixel_shader,
                  const PrimitiveProcessor::ProcessingResult& primitive_processing_result,
                  bool primitive_polygonal, bool memexport_used, u32 normalized_color_mask,
                  const xenos::RegisterFile& regs);
  bool IssueCopy() override;
  void WriteRegister(u32 index, u32 value) override;

 private:
  // Initialize shader translation pipeline
  bool InitializeShaderTranslation();

  // Command buffer management
  void BeginCommandBuffer();
  // next_kind attributes the submission this forces to be started.
  void EndCommandBuffer(CommandBufferKind next_kind = CommandBufferKind::kSubmissionOther);
  // Forgets the bindings and state cached for the current render encoder. Safe
  // to call when no render encoder is active.
  void ResetRenderEncoderStateCache();
  // Drops the cached bindings and states the render target cache's transfer
  // draws overwrote while sharing the guest's render encoder.
  void InvalidateRenderEncoderStateAfterDrawPassTransfers(
      MetalRenderTargetCache::DrawPassTransferEncoderMutationMask mutations);
  // Blocks until the compile threads have drained. For work that needs the
  // guest's exact shaders rather than a placeholder or a skipped draw.
  void AwaitAsyncCompiles();
  // Wait for one compile a draw needs exactly, after moving it to the front
  // of its queue, instead of for every queued compile.
  void AwaitShaderCompile(Shader::Translation* translation);
  void AwaitPendingPipeline();
  // Blocks until the given submission's command buffer has completed. The
  // submission must already be committed.
  void AwaitSubmissionCompletion(u64 submission);
  // Commits the open submission, then blocks until every submission completes.
  void AwaitAllQueueOperationsCompletion();
  void AddGpuTimeHandler(MTL::CommandBuffer* command_buffer);
  void WaitForPendingCompletionHandlers();
  void ProcessCompletedSubmissions();
  bool EnsureDrawRingCapacity();
  void ScheduleSpirvArgumentBufferRelease(MTL::CommandBuffer* command_buffer);

  // Fixed-function depth/stencil state (mirrors Vulkan/D3D12 dynamic state).
  void ApplyDepthStencilState(bool primitive_polygonal,
                              xenos::reg::RB_DEPTHCONTROL normalized_depth_control);
  void ApplyRasterizerState(bool primitive_polygonal);

  // Draw setup shared by both guest shader paths.

  // Makes the vertex fetch and memexport ranges the draw touches resident in
  // shared memory.
  bool RequestDrawSharedMemoryRanges(const Shader& vertex_shader, const xenos::RegisterFile& regs);
  void ComputeDrawViewportInfo(const xenos::RegisterFile& regs, const Shader* pixel_shader,
                               xenos::reg::RB_DEPTHCONTROL normalized_depth_control,
                               draw_state::HostViewport& viewport_info_out);
  void ApplyViewportAndScissor(const xenos::RegisterFile& regs,
                               const draw_state::HostViewport& viewport_info);
  // Splits the command buffer when the draw samples memory a pending resolve
  // wrote, then requests the textures the draw uses. Returns false when the
  // draw has to be skipped.
  bool PrepareDrawTextures(u32 used_texture_mask, const xenos::RegisterFile& regs);
  // Refreshes the packed float / bool-loop / fetch constant blobs from the
  // guest registers, skipping any whose registers and used-constant layout are
  // unchanged.
  void UpdateGuestConstantCaches(const Shader* vertex_shader, const Shader* pixel_shader,
                                 const xenos::RegisterFile& regs);
  // What to feed the draw call: the host primitive type, and either an index
  // buffer or a plain vertex range.
  struct DrawIndexBuffer {
    MTL::PrimitiveType primitive_type = MTL::PrimitiveTypeTriangle;
    u32 index_count = 0;
    bool indexed = false;
    MTL::IndexType index_type = MTL::IndexTypeUInt16;
    MTL::Buffer* buffer = nullptr;
    u64 offset = 0;
  };
  bool ResolveDrawIndexBuffer(
      const PrimitiveProcessor::ProcessingResult& primitive_processing_result,
      Shader::HostVertexShaderType host_vertex_shader_type, bool tessellated,
      DrawIndexBuffer& index_buffer_out);

  static constexpr size_t kStageCount = 2;  // Vertex + pixel.
  static constexpr size_t kCbvSizeBytes = 4096;
  static constexpr size_t kUniformsBytesPerTable = 6 * kCbvSizeBytes;
  static constexpr size_t kBoolLoopConstantsSize = (8 + 32) * sizeof(u32);
  static constexpr size_t kFetchConstantsSize = xenos::kTextureFetchConstantCount * 6 * sizeof(u32);

  struct SpirvArgumentBufferPage {
    MTL::Buffer* buffer = nullptr;
    size_t bytes = 0;
    size_t offset = 0;

    ~SpirvArgumentBufferPage();
  };

  // System constants population (mirrors D3D12 implementation)
  void UpdateSystemConstantValues(bool shared_memory_is_uav, bool primitive_polygonal,
                                  u32 line_loop_closing_index, xenos::Endian index_endian,
                                  const draw_state::HostViewport& viewport_info,
                                  u32 used_texture_mask,
                                  xenos::reg::RB_DEPTHCONTROL normalized_depth_control,
                                  u32 normalized_color_mask);

  // Shader modification and pipeline helpers.
  SPIRVShaderTranslator::Modification GetCurrentSpirvVertexShaderModification(
      const Shader& shader, Shader::HostVertexShaderType host_vertex_shader_type,
      u32 interpolator_mask) const;
  SPIRVShaderTranslator::Modification GetCurrentSpirvPixelShaderModification(
      const Shader& shader, u32 interpolator_mask, u32 param_gen_pos,
      xenos::reg::RB_DEPTHCONTROL normalized_depth_control, u32 normalized_color_mask) const;
  void UpdateSpirvSystemConstantValues(
      const PrimitiveProcessor::ProcessingResult& primitive_processing_result,
      bool primitive_polygonal, u32 line_loop_closing_index, xenos::Endian index_endian,
      const draw_state::HostViewport& viewport_info, u32 used_texture_mask,
      xenos::reg::RB_DEPTHCONTROL normalized_depth_control, u32 normalized_color_mask);
  enum class ShaderCompileStatus {
    kReady,
    kPending,
    kFailed,
    kNotQueued,
  };
  enum class PipelineCompileStatus {
    kReady,
    kPending,
    kFailed,
  };
  struct PipelineCompileRequest;
  void InitializeAsyncCompilation();
  void ShutdownAsyncCompilation();
  ShaderCompileStatus GetShaderCompileStatus(Shader::Translation* translation);
  // For a translation the caller has just read as kNotQueued. False means there
  // is no worker pool, so the caller has to compile it itself.
  bool EnqueueShaderCompilation(Shader::Translation* translation, u8 priority);
  // Records a translation the draw thread could not translate to SPIR-V, so
  // the failure is reported once rather than retried by every later draw.
  void NoteShaderCompileFailed(Shader::Translation* translation);
  // Claimed so only one thread translates it. kPending means another holds the
  // claim and the caller should retry rather than wait.
  ShaderCompileStatus EnsureTranslationSpirv(Shader::Translation* translation,
                                             SPIRVShaderTranslator& translator);
  // Builds the Metal function of one translation with spirv2air.
  bool CompileHostShader(Shader::Translation* translation);
  std::unique_ptr<SPIRVShaderTranslator> CreateSpirvShaderTranslator() const;
  // The compiled function of a translation, null until CompileHostShader has
  // succeeded for it.
  MTL::Function* GetHostShaderFunction(const Shader::Translation* translation) const;

  bool InitializeGuestOutput();
  void ShutdownGuestOutput();
  // Writes the swap texture through the gamma ramp into the guest output texture.
  bool WriteGuestOutput(MTL::Texture* source, MTL::Texture* dest, u32 width, u32 height,
                        bool use_pwl_gamma_ramp);
  bool EnqueuePipelineCompilation(const PipelineCompileRequest& request);
  // Rate-limited "draw skipped, still compiling" logging, shared by both guest
  // shader paths.
  void LogShaderCompilePending(const Shader::Translation* translation, const char* stage_tag);
  void LogPipelineCompilePending(const Shader::Translation* vertex_translation,
                                 const Shader::Translation* pixel_translation);
  void LogPlaceholderDraw(const Shader::Translation* vertex_translation,
                          const Shader::Translation* pixel_translation);
  // Both require async_compile_mutex_ held.
  bool IsAsyncCompileIdleLocked() const;
  void FinishAsyncCompileTaskLocked();
  // Formats, write masks and blend state, shared by the render and mesh
  // pipeline descriptors.
  static void ApplyColorAttachmentState(
      MTL::RenderPipelineColorAttachmentDescriptorArray* attachments,
      const PipelineCompileRequest& request);
  MTL::RenderPipelineState* CreatePipelineState(const PipelineCompileRequest& request,
                                                std::string* error_out);
  void AsyncCompileThread(size_t thread_index);
  // Fills a request's attachment formats and blend state from the active render
  // pass and the registers, returning the pipeline cache key. The translations
  // only identify the shaders within that key.
  u64 PopulatePipelineCompileRequest(const xenos::RegisterFile& regs,
                                     const Shader::Translation* vertex_translation,
                                     const Shader::Translation* pixel_translation,
                                     PipelineCompileRequest& request);
  MTL::RenderPipelineState* GetOrCreatePipelineState(
      const Shader::Translation* vertex_translation, const Shader::Translation* pixel_translation,
      const xenos::RegisterFile& regs, PipelineCompileStatus* compile_status_out = nullptr);
  // Shared by every pipeline kind. A compile thread can reach neither the
  // register file nor the render pass, so the request must carry it all.
  MTL::RenderPipelineState* AcquirePipelineState(const PipelineCompileRequest& request,
                                                 bool allow_async,
                                                 PipelineCompileStatus* compile_status_out);
  // Stands in for a pipeline whose pixel shader isn't compiled yet: the vertex
  // shader alone, color writes off. Shared across that shader's pipelines.
  MTL::RenderPipelineState* GetOrCreatePlaceholderPipelineState(
      const Shader::Translation* vertex_translation, const xenos::RegisterFile& regs);

  // Never null - an unbuildable one reports kFailed, so later draws don't retry
  // it. allow_async false builds it here and waits for one already queued.
  // TODO(macos): translate the guest ucode to SPIR-V on the compile threads
  // too, instead of on the draw thread.
  Shader::Translation* GetOrCreateHostTranslation(SPIRVShader& shader, u64 modification,
                                                  bool allow_async,
                                                  ShaderCompileStatus* compile_status_out);

  // The per-draw buffers of a tessellated draw: the control point indices
  // that the domain shader reads at kTessellationControlPointBufferIndex, and
  // the tessellation factors.
  struct NativeTessellationDraw {
    MTL::Buffer* control_point_buffer = nullptr;
    NS::UInteger control_point_offset = 0;
    MTL::Buffer* factor_buffer = nullptr;
    NS::UInteger factor_offset = 0;
    u32 patch_count = 0;
    u32 control_points_per_patch = 0;
  };
  // spirv2air reads the control points of a domain shader from this vertex
  // buffer.
  static constexpr u32 kTessellationControlPointBufferIndex = 6;
  // Fills the buffers on the CPU from the guest index data, as the guest's
  // tessellator takes its control point indices and adaptive factors.
  bool PrepareNativeTessellationDraw(
      const PrimitiveProcessor::ProcessingResult& primitive_processing_result,
      const DrawIndexBuffer& draw_index_buffer, const xenos::RegisterFile& regs,
      NativeTessellationDraw& draw_out);

  // Metal device and command queue (from provider)
  MTL::Device* device_ = nullptr;
  MTL::CommandQueue* command_queue_ = nullptr;
  MTL::SharedEvent* wait_shared_event_ = nullptr;
  u64 wait_shared_event_value_ = 0;

  // Render targets
  MTL::Texture* render_target_texture_ = nullptr;
  MTL::Texture* depth_stencil_texture_ = nullptr;
  MTL::RenderPassDescriptor* render_pass_descriptor_ = nullptr;
  u32 render_target_width_ = 1280;
  u32 render_target_height_ = 720;

  // Current command buffer and encoder
  MTL::CommandBuffer* current_command_buffer_ = nullptr;
  MTL::RenderCommandEncoder* current_render_encoder_ = nullptr;
  MTL::RenderPassDescriptor* current_render_pass_descriptor_ = nullptr;
  NS::AutoreleasePool* command_buffer_autorelease_pool_ = nullptr;
  // Whether the descriptor the current encoder was created from carried the
  // visibility result buffer, so a ZPD segment may be opened on it.
  bool render_encoder_has_zpd_visibility_ = false;

  // Tracks resources marked via useResource for the current render encoder
  // to avoid redundant driver calls across draws within the same encoder.
  std::unordered_map<MTL::Resource*, u32> render_encoder_resource_usage_;

  // Shared memory for Xbox 360 memory access
  std::unique_ptr<MetalSharedMemory> shared_memory_;
  std::unique_ptr<MetalPrimitiveProcessor> primitive_processor_;
  bool frame_open_ = false;
  u64 frame_current_ = 1;
  u64 frame_completed_ = 0;
  struct ClosedFrame {
    u64 frame;
    u64 last_submission;
  };
  // Closed frames not known to be completed yet, oldest first.
  std::deque<ClosedFrame> closed_frames_;

  bool saw_swap_ = false;
  u32 last_swap_ptr_ = 0;
  u32 last_swap_width_ = 0;
  u32 last_swap_height_ = 0;

 public:
  MetalSharedMemory* GetSharedMemory() const { return shared_memory_.get(); }
  MetalRenderTargetCache* GetRenderTargetCache() const { return render_target_cache_.get(); }
  MetalTextureCache* GetTextureCache() const { return texture_cache_.get(); }

 private:
  // Shader ucode disassembly buffer (used by AnalyzeUcode).
  string::StringBuffer ucode_disasm_buffer_;

  // The guest shaders derive from SPIRVShader and share this translator's
  // output. The translator is not thread safe, so each compile thread builds its
  // own.
  std::unique_ptr<SPIRVShaderTranslator> spirv_shader_translator_;
  SPIRVShaderTranslator::Features spirv_translator_features_{false};
  bool spirv_translator_native_2x_msaa_ = false;
  u32 spirv_translator_resolution_scale_x_ = 1;
  u32 spirv_translator_resolution_scale_y_ = 1;
  std::unordered_map<u64, std::unique_ptr<SPIRVShader>> guest_shader_cache_;
  // Fills the argument buffers the guest shaders read.
  MetalArgumentBinder argument_binder_;
  // The largest tessellation factor the device takes.
  u32 max_tessellation_factor_ = 16;
  // Includes user clip planes and tessellation constants.
  SPIRVShaderTranslator::SystemConstants spirv_system_constants_ = {};
  struct ShaderCompileRequest {
    Shader::Translation* translation = nullptr;
    u64 shader_hash = 0;
    u64 modification = 0;
    u8 priority = 0;
  };
  // What a queued pipeline request builds. Each kind reads a different subset
  // of the request, but all of them are captured on the draw thread.
  enum class PipelineKind : u32 {
    kRender,
    // A domain shader as the post-tessellation vertex function.
    kPatchTessellation,
  };
  static constexpr bool IsTessellationPipelineKind(PipelineKind kind) {
    return kind == PipelineKind::kPatchTessellation;
  }
  // Everything that distinguishes one pipeline, in a form that survives to
  // disk. Its hash is the cache key, so replay lands where a draw looks.
  // Update kVersion if anything here changes!
  REX_PACKED_STRUCT(PipelineDescription, {
    u64 vertex_shader_hash;
    u64 vertex_shader_modification;
    // 0 with no pixel shader - the depth-only and placeholder pipelines.
    u64 pixel_shader_hash;
    u64 pixel_shader_modification;

    u32 color_formats[4];  // MTL::PixelFormat
    u32 depth_format;
    u32 stencil_format;
    u32 blendcontrol[4];  // RB_BLENDCONTROL, zeroed for unwritten targets
    u32 normalized_color_mask;
    u32 sample_count;

    PipelineKind kind : 2;                          // 2
    u32 alpha_to_mask_enable : 1;                   // 3
    xenos::TessellationMode tessellation_mode : 2;  // 5
    Shader::HostVertexShaderType host_vertex_shader_type
        : Shader::kHostVertexShaderTypeBitCount;  // 9
    u32 padding : 23;                             // 32

    // Increment when the layout or its meaning changes.
    static constexpr u32 kVersion = 0x20261130;

    // Copied whole, padding included, because the hash covers every byte.
    PipelineDescription() {
      Reset();
    }
    PipelineDescription(const PipelineDescription& other) {
      std::memcpy(static_cast<void*>(this), &other, sizeof(*this));
    }
    PipelineDescription& operator=(const PipelineDescription& other) {
      std::memcpy(static_cast<void*>(this), &other, sizeof(*this));
      return *this;
    }
    void Reset() {
      std::memset(static_cast<void*>(this), 0, sizeof(*this));
    }
    u64 GetHash() const {
      return XXH3_64bits(this, sizeof(*this));
    }
    bool operator==(const PipelineDescription& other) const {
      return std::memcmp(this, &other, sizeof(*this)) == 0;
    }
  });
  REX_PACKED_STRUCT(PipelineStoredDescription, {
    u64 description_hash;
    PipelineDescription description;
  });
  static constexpr u32 kPipelineStorageAPIMagicMetal = 'MTLP';

  struct PipelineCompileRequest {
    PipelineDescription description;
    // description.GetHash(), the key into async_pipeline_cache_.
    u64 pipeline_key = 0;
    MTL::Function* vertex_function = nullptr;
    MTL::Function* fragment_function = nullptr;
    u8 priority = 0;
  };
  struct ShaderCompileRequestCompare {
    bool operator()(const ShaderCompileRequest& a, const ShaderCompileRequest& b) const {
      return a.priority < b.priority;
    }
  };
  struct PipelineCompileRequestCompare {
    bool operator()(const PipelineCompileRequest& a, const PipelineCompileRequest& b) const {
      return a.priority < b.priority;
    }
  };
  std::priority_queue<ShaderCompileRequest, std::vector<ShaderCompileRequest>,
                      ShaderCompileRequestCompare>
      async_shader_queue_;
  std::priority_queue<PipelineCompileRequest, std::vector<PipelineCompileRequest>,
                      PipelineCompileRequestCompare>
      async_pipeline_queue_;
  std::unordered_set<Shader::Translation*> async_shader_pending_;
  std::unordered_set<Shader::Translation*> async_shader_failed_;
  std::unordered_set<u64> async_pipeline_pending_;
  std::unordered_set<u64> async_pipeline_failed_;
  // The key GetOrCreatePipelineState last reported pending, for
  // AwaitPendingPipeline. Draw thread only.
  u64 last_pending_pipeline_key_ = 0;
  std::mutex async_compile_mutex_;
  std::condition_variable async_compile_cv_;
  // Signalled when any task finishes, for AwaitAsyncCompiles and the waits
  // for one compile.
  std::condition_variable async_compile_idle_cv_;
  std::vector<std::thread> async_compile_threads_;
  size_t async_compile_busy_ = 0;
  bool async_compile_shutdown_ = false;
  std::atomic<i64> async_shader_failure_last_log_ns_{0};
  std::atomic<i64> async_pipeline_failure_last_log_ns_{0};
  std::atomic<i64> async_shader_pending_last_log_ns_{0};
  std::atomic<i64> async_pipeline_pending_last_log_ns_{0};
  std::atomic<i64> async_placeholder_last_log_ns_{0};
  std::atomic<i64> async_compile_drain_last_log_ns_{0};
  // Guest ucode (.xsh, shared with the other backends) and this backend's
  // pipeline descriptions (.metal.xpso), replayed at startup.
  ShaderStorageWriter<PipelineStoredDescription> storage_writer_;
  bool shader_storage_flush_needed_ = false;
  bool pipeline_storage_flush_needed_ = false;
  // Set while rebuilding from storage, so replay doesn't re-record what it
  // read.
  bool replaying_stored_pipelines_ = false;
  // Turns the stored (ucode hash, modification) pairs into compiled shaders.
  void TranslateShadersForStorage(const std::set<std::pair<u64, u64>>& translations_needed);
  // Rebuilds the stored pipelines.
  void CreateStoredPipelines(const std::vector<PipelineStoredDescription>& stored_descriptions);
  SPIRVShader* LoadShader(xenos::ShaderType shader_type, const u32* host_address, u32 dword_count,
                          u64 hash);
  // Queues the creation of a pipeline loaded from storage for
  // ReplayStoredPipelines. Returns nullptr with |vertex_shader_out| set, or why
  // it didn't.
  const char* QueueStoredPipeline(const PipelineStoredDescription& stored,
                                  Shader*& vertex_shader_out);
  std::unordered_map<u64, MTL::RenderPipelineState*> async_pipeline_cache_;

  // A tessellated draw's pipeline, with the domain shader as its
  // post-tessellation vertex function.
  MTL::RenderPipelineState* GetOrCreatePatchTessellationPipelineState(
      Shader::Translation* domain_translation, Shader::Translation* pixel_translation,
      Shader::HostVertexShaderType host_vertex_shader_type, const xenos::RegisterFile& regs,
      PipelineCompileStatus* compile_status_out);
  MTL::RenderPipelineState* CreatePatchTessellationPipelineState(
      const PipelineCompileRequest& request, std::string* error_out);

  struct DepthStencilStateKey {
    u32 depth_control;
    u32 stencil_ref_mask_front;
    u32 stencil_ref_mask_back;
    u32 polygonal_and_backface;
    bool operator==(const DepthStencilStateKey& other) const {
      return depth_control == other.depth_control &&
             stencil_ref_mask_front == other.stencil_ref_mask_front &&
             stencil_ref_mask_back == other.stencil_ref_mask_back &&
             polygonal_and_backface == other.polygonal_and_backface;
    }
    struct Hasher {
      size_t operator()(const DepthStencilStateKey& key) const {
        size_t h = size_t(key.depth_control);
        h ^= size_t(key.stencil_ref_mask_front) << 1;
        h ^= size_t(key.stencil_ref_mask_back) << 2;
        h ^= size_t(key.polygonal_and_backface) << 3;
        return h;
      }
    };
  };

  std::unordered_map<DepthStencilStateKey, MTL::DepthStencilState*, DepthStencilStateKey::Hasher>
      depth_stencil_state_cache_;

  // Texture cache for guest texture uploads
  std::unique_ptr<MetalTextureCache> texture_cache_;

  // Render target cache for framebuffer management
  std::unique_ptr<MetalRenderTargetCache> render_target_cache_;

  // Null resources for unbound slots.
  MTL::Texture* null_texture_ = nullptr;
  MTL::SamplerState* null_sampler_ = nullptr;

  std::vector<std::shared_ptr<SpirvArgumentBufferPage>> spirv_argbuf_pool_;
  std::vector<std::shared_ptr<SpirvArgumentBufferPage>> command_buffer_spirv_argbuf_pages_;
  std::unordered_map<MTL::CommandBuffer*, std::vector<std::shared_ptr<SpirvArgumentBufferPage>>>
      pending_spirv_argbuf_releases_;
  std::mutex spirv_argbuf_mutex_;

  bool logged_missing_texture_warning_ = false;
  // D3D12-style SPIRV constant cache state.
  std::array<u64, 4> current_float_constant_map_vertex_{};
  std::array<u64, 4> current_float_constant_map_pixel_{};
  bool float_constants_dirty_vertex_ = true;
  bool float_constants_dirty_pixel_ = true;
  bool bool_loop_constants_dirty_ = true;
  bool fetch_constants_dirty_ = true;
  std::array<u8, kCbvSizeBytes> cached_float_constants_vertex_{};
  std::array<u8, kCbvSizeBytes> cached_float_constants_pixel_{};
  std::array<u8, kCbvSizeBytes> cached_bool_loop_constants_{};
  std::array<u8, kCbvSizeBytes> cached_fetch_constants_{};
  MTL::RenderPipelineState* bound_pipeline_state_ = nullptr;
  bool viewport_valid_ = false;
  MTL::Viewport viewport_ = {};
  bool scissor_valid_ = false;
  MTL::ScissorRect scissor_ = {};
  bool rasterizer_state_valid_ = false;
  MTL::CullMode cull_mode_ = MTL::CullModeNone;
  MTL::Winding winding_ = MTL::WindingClockwise;
  MTL::TriangleFillMode fill_mode_ = MTL::TriangleFillModeFill;
  float depth_bias_constant_ = 0.0f;
  float depth_bias_slope_ = 0.0f;
  float depth_bias_clamp_ = 0.0f;
  MTL::DepthClipMode depth_clip_mode_ = MTL::DepthClipModeClip;
  MTL::DepthStencilState* depth_stencil_state_ = nullptr;
  bool stencil_reference_valid_ = false;
  u32 stencil_reference_ = 0;

  // Fixed-function dynamic state cached per render encoder.
  float ff_blend_factor_[4] = {0.0f, 0.0f, 0.0f, 0.0f};
  bool ff_blend_factor_valid_ = false;

  std::atomic<u64> completed_command_buffers_{0};
  std::atomic<u32> pending_completion_handlers_{0};
  // Summed GPU busy time of the completed command buffers, from Metal's own
  // timestamps rather than the wall clock, so it isn't confounded by whatever
  // the CPU is doing. Published as a rolling per-frame mean by IssueSwap.
  std::atomic<u64> completed_gpu_time_ns_{0};
  u64 gpu_time_window_start_ns_ = 0;
  u32 gpu_time_window_frames_ = 0;
  // Completed command buffers, published per frame beside the busy time - a
  // sum of per-command-buffer intervals is not readable without it.
  std::atomic<u64> gpu_time_command_buffers_{0};
  u64 gpu_time_command_buffers_window_start_ = 0;
  // Created command buffers by kind, to attribute that per-frame count.
  static constexpr size_t kCommandBufferKindCount = size_t(CommandBufferKind::kCount);
  u64 command_buffer_kind_counts_[kCommandBufferKindCount] = {};
  u64 command_buffer_kind_window_start_[kCommandBufferKindCount] = {};
  CommandBufferKind next_submission_kind_ = CommandBufferKind::kSubmissionOther;
  // Each render encoder is a tile store plus an attachment reload on a TBDR
  // GPU, so the count per frame is comparable against Vulkan's render passes.
  u64 render_passes_total_ = 0;
  u64 render_passes_window_start_ = 0;
  u64 submission_current_ = 0;
  u64 submission_completed_processed_ = 0;
  // Signaled by the submission completion handler so waits for a specific
  // submission don't have to poll.
  std::mutex completion_mutex_;
  std::condition_variable completion_cond_;

  // ZPD visibility query state. Metal has no query pool object; each physical
  // query segment gets one fresh 8-byte offset in the visibility buffer.
  struct MetalZPDResolve {
    u64 submission = 0;
    u32 index = UINT32_MAX;
    u32 generation = 0;
    u32 scale_area = 1;
    ReportHandle report_handle = kInvalidReportHandle;
    VIZQueryHandle viz;
  };
  struct MetalZPDActiveQuery {
    u32 index = UINT32_MAX;
    u32 generation = 0;
    size_t offset = 0;

    bool IsOpen() const { return index != UINT32_MAX; }
    void Reset() { *this = {}; }
  };
  std::unique_ptr<MetalZPDVisibilityPool> zpd_visibility_pool_;
  MetalZPDActiveQuery zpd_active_query_;
  std::deque<MetalZPDResolve> zpd_resolves_in_flight_;

  // Draw counter for ring-buffer descriptor heap allocation
  // Each draw uses a different region of the descriptor heap to avoid
  // overwriting previous draws' descriptors before GPU execution
  u32 current_draw_index_ = 0;
  bool copy_resolve_writes_pending_ = false;

  // Host viewport of the previous draw, reused while the inputs it was derived
  // from stay the same.
  draw_state::GetViewportInfoArgs previous_viewport_info_args_{};
  draw_state::HostViewport previous_viewport_info_{};

  // Memexport tracking for shared memory invalidation.
  std::vector<draw_state::MemExportRange> memexport_ranges_;
  // Whether coherency requests await memexport_ranges_' output.
  bool memexport_ranges_awaited_ = false;
  // Export output lands in guest RAM through the shared buffer, so nothing is
  // ever staged for readback.
  void FlushMemexportStagingReadback() {}
  void AwaitMemexportSubmission([[maybe_unused]] u64 submission) {
    AwaitAllQueueOperationsCompletion();
  }
  // Fences wait for export output.
  // TODO(has207): hold them back as D3D12 and Vulkan do, as waiting stalls at
  // every fence after a vertex shader export. submission_current_ is the
  // command buffer being recorded and completions arrive in order. Missing are
  // EndSubmissionForMemexport ending that command buffer and telling an ended
  // submission apart from one still being recorded.
  bool CanHoldSignalsForMemexport() const { return false; }
  void EndSubmissionForMemexport() {}
  // Page tracking so a fence the guest reads can await export output. The
  // fragment's host/device routing half is unused - Metal has one buffer.
#include "../command_processor_memexport.inc"
  void NoteMemexportRangesWritten();

  bool gamma_ramp_256_entry_table_up_to_date_ = false;
  bool gamma_ramp_pwl_up_to_date_ = false;
  // The swap texture is written through the gamma ramp into the guest output of the presenter.
  static constexpr size_t kGammaRampTableBytes = sizeof(xenos::reg::DC_LUT_30_COLOR) * 256;
  static constexpr size_t kGammaRampPWLBytes = sizeof(xenos::reg::DC_LUT_PWL_DATA) * 128 * 3;
  MTL::ComputePipelineState* apply_gamma_table_pipeline_ = nullptr;
  MTL::ComputePipelineState* apply_gamma_pwl_pipeline_ = nullptr;
  MTL::Buffer* gamma_ramp_buffer_ = nullptr;
  MTL::Texture* gamma_ramp_table_texture_ = nullptr;
  MTL::Texture* gamma_ramp_pwl_texture_ = nullptr;

  struct ResolvedRange {
    u32 base;
    u32 length;
  };
  std::vector<ResolvedRange> resolved_memory_ranges_;
};

}  // namespace rex::gpu::metal

#endif  // XENIA_GPU_METAL_METAL_COMMAND_PROCESSOR_H_
