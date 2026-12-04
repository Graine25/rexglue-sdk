/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "gpu/xenos/metal/command_processor.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <limits>
#include <sstream>
#include <unordered_set>
#include <utility>
#include <vector>

#include <dispatch/dispatch.h>

#include <Foundation/NSProcessInfo.hpp>
#include <Foundation/NSURL.hpp>
#include <Metal/MTLEvent.hpp>

#include <rex/assert.h>
#include <rex/gpu/graphics_system.h>
#include <rex/hash.h>
#include <rex/logging/log_category.h>
#include <rex/math.h>
#include <rex/platform/perf.h>
#include <rex/platform/thread.h>
#include <rex/xenos/register.h>
#include <rex/xenos/state.h>
#include <rex/xenos/texture.h>

#include "gpu/xenos/draw_state.h"
#include "gpu/xenos/host/metal/metal_guest_output.h"
#include "gpu/xenos/host/present_policy.h"
#include "gpu/xenos/metal/metal_xenos_graphics_driver.h"
#include "gpu/xenos/shaders/bytecode/metal/apply_gamma_pwl_cs.h"
#include "gpu/xenos/shaders/bytecode/metal/apply_gamma_table_cs.h"
#include "gpu/xenos/xenos_graphics_driver_base.h"

#ifndef DISPATCH_DATA_DESTRUCTOR_NONE
#define DISPATCH_DATA_DESTRUCTOR_NONE DISPATCH_DATA_DESTRUCTOR_DEFAULT
#endif

namespace rex::gpu::metal {

namespace {

// The endian swap that the guest's index fetch applies, on a 32-bit value.
u32 SwapGuestIndex(u32 value, xenos::Endian endian) {
  if (endian == xenos::Endian::k8in16 || endian == xenos::Endian::k8in32) {
    value = ((value & 0x00FF00FFu) << 8) | ((value & 0xFF00FF00u) >> 8);
  }
  if (endian == xenos::Endian::k8in32 || endian == xenos::Endian::k16in32) {
    value = (value << 16) | (value >> 16);
  }
  return value;
}

u16 FloatToIeeeHalf(float value) {
  __fp16 half_value = static_cast<__fp16>(value);
  u16 bits;
  std::memcpy(&bits, &half_value, sizeof(bits));
  return bits;
}

void GetBoundRenderTargetSize(const MetalRenderTargetCache* render_target_cache, u32 fallback_width,
                              u32 fallback_height, u32& width_out, u32& height_out) {
  width_out = std::max(fallback_width, u32(1));
  height_out = std::max(fallback_height, u32(1));
  if (!render_target_cache) {
    return;
  }
  MTL::Texture* pass_size_texture = render_target_cache->GetColorTarget(0);
  if (!pass_size_texture) {
    pass_size_texture = render_target_cache->GetDepthTarget();
  }
  if (!pass_size_texture) {
    pass_size_texture = render_target_cache->GetDummyColorTarget();
  }
  if (!pass_size_texture) {
    return;
  }
  width_out = std::max(static_cast<u32>(pass_size_texture->width()), u32(1));
  height_out = std::max(static_cast<u32>(pass_size_texture->height()), u32(1));
}

void ClampScissorToBounds(draw_state::Scissor& scissor, u32 width, u32 height) {
  width = std::max(width, u32(1));
  height = std::max(height, u32(1));

  scissor.offset[0] = std::min(scissor.offset[0], width);
  scissor.offset[1] = std::min(scissor.offset[1], height);

  u32 max_scissor_width = width - scissor.offset[0];
  u32 max_scissor_height = height - scissor.offset[1];
  scissor.extent[0] = std::min(scissor.extent[0], max_scissor_width);
  scissor.extent[1] = std::min(scissor.extent[1], max_scissor_height);
}

constexpr i64 kAsyncCompileLogIntervalNs =
    i64(std::chrono::nanoseconds(std::chrono::seconds(1)).count());
constexpr size_t kResolvedMemoryRangesMax = 8192;

// Indexed by CommandBufferKind, for the shutdown summary. Submission kinds
// name what ended the previous submission.
const char* const kCommandBufferKindNames[] = {
    "submission_other",
    "submission_copy_draw_sync",
    "submission_zpd_query",
    "submission_uniforms_rollover",
    "submission_primary_end",
    "submission_wait",
    "texture_upload_batch",
    "texture_upload_private",
    "texture_other",
    "rt_resolve",
    "rt_dump",
    "rt_other",
};
static_assert(std::size(kCommandBufferKindNames) ==
                  size_t(MetalCommandProcessor::CommandBufferKind::kCount),
              "Command buffer kind names must match the enum");

i64 GetSteadyTimeNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

bool ShouldLogRateLimited(std::atomic<i64>& last_log_ns, i64 interval_ns) {
  const i64 now = GetSteadyTimeNs();
  i64 previous = last_log_ns.load(std::memory_order_relaxed);
  while (now - previous >= interval_ns) {
    if (last_log_ns.compare_exchange_weak(previous, now, std::memory_order_relaxed,
                                          std::memory_order_relaxed)) {
      return true;
    }
  }
  return false;
}
void PopulatePipelineFormatsFromRenderPassDescriptor(
    MTL::RenderPassDescriptor* pass_descriptor, MTL::PixelFormat* color_formats, u32 color_count,
    MTL::PixelFormat* depth_format, MTL::PixelFormat* stencil_format, u32* sample_count) {
  if (!pass_descriptor) {
    return;
  }

  auto update_sample_count = [&](MTL::Texture* texture) {
    if (!texture || !sample_count) {
      return;
    }
    NS::UInteger sc = texture->sampleCount();
    if (sc > 0) {
      *sample_count = std::max<u32>(*sample_count, static_cast<u32>(sc));
    }
  };

  if (color_formats) {
    auto* color_attachments = pass_descriptor->colorAttachments();
    for (u32 i = 0; i < color_count; ++i) {
      auto* attachment = color_attachments ? color_attachments->object(i) : nullptr;
      if (!attachment) {
        continue;
      }
      MTL::Texture* texture = attachment->texture();
      if (!texture) {
        continue;
      }
      color_formats[i] = texture->pixelFormat();
      update_sample_count(texture);
    }
  }

  if (depth_format) {
    if (auto* depth_attachment = pass_descriptor->depthAttachment()) {
      MTL::Texture* texture = depth_attachment->texture();
      if (texture) {
        *depth_format = texture->pixelFormat();
        update_sample_count(texture);
      }
    }
  }

  if (stencil_format) {
    if (auto* stencil_attachment = pass_descriptor->stencilAttachment()) {
      MTL::Texture* texture = stencil_attachment->texture();
      if (texture) {
        *stencil_format = texture->pixelFormat();
        update_sample_count(texture);
      }
    }
  }

  if (depth_format && stencil_format) {
    if (*depth_format != MTL::PixelFormatInvalid && *stencil_format == MTL::PixelFormatInvalid) {
      switch (*depth_format) {
        case MTL::PixelFormatDepth32Float_Stencil8:
        case MTL::PixelFormatDepth24Unorm_Stencil8:
        case MTL::PixelFormatX32_Stencil8:
          *stencil_format = *depth_format;
          break;
        default:
          break;
      }
    } else if (*stencil_format != MTL::PixelFormatInvalid &&
               *depth_format == MTL::PixelFormatInvalid) {
      switch (*stencil_format) {
        case MTL::PixelFormatDepth32Float_Stencil8:
        case MTL::PixelFormatDepth24Unorm_Stencil8:
        case MTL::PixelFormatX32_Stencil8:
          *depth_format = *stencil_format;
          break;
        default:
          break;
      }
    }
  }
}

void EnsureDepthFormatForDepthWritingFragment(const char* pipeline_name, bool fragment_writes_depth,
                                              MTL::PixelFormat* depth_format) {
  if (!fragment_writes_depth || !depth_format || *depth_format != MTL::PixelFormatInvalid) {
    return;
  }
  // Metal requires a valid depth attachment format if the fragment shader
  // writes depth even when the current render pass has no depth target bound.
  *depth_format = MTL::PixelFormatDepth32Float;
  static bool logged = false;
  if (!logged) {
    logged = true;
    REXGPU_WARN(
        "{}: fragment writes depth without a bound depth attachment; "
        "using Depth32Float pipeline fallback",
        pipeline_name);
  }
}

MTL::ComputePipelineState* CreateComputePipelineFromEmbeddedLibrary(MTL::Device* device,
                                                                    const void* metallib_data,
                                                                    size_t metallib_size,
                                                                    const char* debug_name) {
  if (!device || !metallib_data || !metallib_size) {
    return nullptr;
  }

  NS::Error* error = nullptr;
  dispatch_data_t data =
      dispatch_data_create(metallib_data, metallib_size, nullptr, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
  MTL::Library* lib = device->newLibrary(data, &error);
  dispatch_release(data);
  if (!lib) {
    REXGPU_ERROR("Metal: failed to create {} library: {}", debug_name,
                 error ? error->localizedDescription()->utf8String() : "unknown");
    return nullptr;
  }

  // XeSL compute entrypoint name used in the embedded metallibs.
  NS::String* fn_name = NS::String::string("entry_xe", NS::UTF8StringEncoding);
  MTL::Function* fn = lib->newFunction(fn_name);
  if (!fn) {
    REXGPU_ERROR("Metal: {} missing entry_xe", debug_name);
    lib->release();
    return nullptr;
  }

  MTL::ComputePipelineState* pipeline = device->newComputePipelineState(fn, &error);
  fn->release();
  lib->release();

  if (!pipeline) {
    REXGPU_ERROR("Metal: failed to create {} pipeline: {}", debug_name,
                 error ? error->localizedDescription()->utf8String() : "unknown");
    return nullptr;
  }

  return pipeline;
}

MTL::CompareFunction ToMetalCompareFunction(xenos::CompareFunction compare) {
  static const MTL::CompareFunction kCompareMap[8] = {
      MTL::CompareFunctionNever,         // 0
      MTL::CompareFunctionLess,          // 1
      MTL::CompareFunctionEqual,         // 2
      MTL::CompareFunctionLessEqual,     // 3
      MTL::CompareFunctionGreater,       // 4
      MTL::CompareFunctionNotEqual,      // 5
      MTL::CompareFunctionGreaterEqual,  // 6
      MTL::CompareFunctionAlways,        // 7
  };
  return kCompareMap[u32(compare) & 0x7];
}

MTL::StencilOperation ToMetalStencilOperation(xenos::StencilOp op) {
  static const MTL::StencilOperation kStencilOpMap[8] = {
      MTL::StencilOperationKeep,            // 0
      MTL::StencilOperationZero,            // 1
      MTL::StencilOperationReplace,         // 2
      MTL::StencilOperationIncrementClamp,  // 3
      MTL::StencilOperationDecrementClamp,  // 4
      MTL::StencilOperationInvert,          // 5
      MTL::StencilOperationIncrementWrap,   // 6
      MTL::StencilOperationDecrementWrap,   // 7
  };
  return kStencilOpMap[u32(op) & 0x7];
}

MTL::ColorWriteMask ToMetalColorWriteMask(u32 write_mask) {
  MTL::ColorWriteMask mtl_mask = MTL::ColorWriteMaskNone;
  if (write_mask & 0x1) {
    mtl_mask |= MTL::ColorWriteMaskRed;
  }
  if (write_mask & 0x2) {
    mtl_mask |= MTL::ColorWriteMaskGreen;
  }
  if (write_mask & 0x4) {
    mtl_mask |= MTL::ColorWriteMaskBlue;
  }
  if (write_mask & 0x8) {
    mtl_mask |= MTL::ColorWriteMaskAlpha;
  }
  return mtl_mask;
}

MTL::BlendOperation ToMetalBlendOperation(xenos::BlendOp blend_op) {
  // 8 entries for safety since 3 bits from the guest are passed directly.
  static const MTL::BlendOperation kBlendOpMap[8] = {
      MTL::BlendOperationAdd,              // 0
      MTL::BlendOperationSubtract,         // 1
      MTL::BlendOperationMin,              // 2
      MTL::BlendOperationMax,              // 3
      MTL::BlendOperationReverseSubtract,  // 4
      MTL::BlendOperationAdd,              // 5
      MTL::BlendOperationAdd,              // 6
      MTL::BlendOperationAdd,              // 7
  };
  return kBlendOpMap[u32(blend_op) & 0x7];
}

MTL::BlendFactor ToMetalBlendFactorRgb(xenos::BlendFactor blend_factor) {
  // 32 because of 0x1F mask, for safety (all unknown to zero).
  static const MTL::BlendFactor kBlendFactorMap[32] = {
      /*  0 */ MTL::BlendFactorZero,
      /*  1 */ MTL::BlendFactorOne,
      /*  2 */ MTL::BlendFactorZero,  // ?
      /*  3 */ MTL::BlendFactorZero,  // ?
      /*  4 */ MTL::BlendFactorSourceColor,
      /*  5 */ MTL::BlendFactorOneMinusSourceColor,
      /*  6 */ MTL::BlendFactorSourceAlpha,
      /*  7 */ MTL::BlendFactorOneMinusSourceAlpha,
      /*  8 */ MTL::BlendFactorDestinationColor,
      /*  9 */ MTL::BlendFactorOneMinusDestinationColor,
      /* 10 */ MTL::BlendFactorDestinationAlpha,
      /* 11 */ MTL::BlendFactorOneMinusDestinationAlpha,
      /* 12 */ MTL::BlendFactorBlendColor,  // CONSTANT_COLOR
      /* 13 */ MTL::BlendFactorOneMinusBlendColor,
      /* 14 */ MTL::BlendFactorBlendAlpha,  // CONSTANT_ALPHA
      /* 15 */ MTL::BlendFactorOneMinusBlendAlpha,
      /* 16 */ MTL::BlendFactorSourceAlphaSaturated,
  };
  return kBlendFactorMap[u32(blend_factor) & 0x1F];
}

MTL::BlendFactor ToMetalBlendFactorAlpha(xenos::BlendFactor blend_factor) {
  // Like the RGB map, but with color modes changed to alpha.
  static const MTL::BlendFactor kBlendFactorAlphaMap[32] = {
      /*  0 */ MTL::BlendFactorZero,
      /*  1 */ MTL::BlendFactorOne,
      /*  2 */ MTL::BlendFactorZero,  // ?
      /*  3 */ MTL::BlendFactorZero,  // ?
      /*  4 */ MTL::BlendFactorSourceAlpha,
      /*  5 */ MTL::BlendFactorOneMinusSourceAlpha,
      /*  6 */ MTL::BlendFactorSourceAlpha,
      /*  7 */ MTL::BlendFactorOneMinusSourceAlpha,
      /*  8 */ MTL::BlendFactorDestinationAlpha,
      /*  9 */ MTL::BlendFactorOneMinusDestinationAlpha,
      /* 10 */ MTL::BlendFactorDestinationAlpha,
      /* 11 */ MTL::BlendFactorOneMinusDestinationAlpha,
      /* 12 */ MTL::BlendFactorBlendAlpha,
      /* 13 */ MTL::BlendFactorOneMinusBlendAlpha,
      /* 14 */ MTL::BlendFactorBlendAlpha,
      /* 15 */ MTL::BlendFactorOneMinusBlendAlpha,
      /* 16 */ MTL::BlendFactorSourceAlphaSaturated,
  };
  return kBlendFactorAlphaMap[u32(blend_factor) & 0x1F];
}

}  // namespace

MetalCommandProcessor::MetalCommandProcessor(MetalXenosGraphicsDriver* graphics_system,
                                             const TitleInfo& info, IPhysicalMemory& memory,
                                             IPhysicalWriteWatch& watch,
                                             IGuestInterrupts& interrupts)
    : CommandProcessor(graphics_system, info, memory, watch, interrupts), argument_binder_(*this) {}

const MetalSettings& MetalCommandProcessor::GetMetalSettings() const {
  return static_cast<const MetalXenosGraphicsDriver*>(graphics_system_)->GetMetalSettings();
}

std::string MetalCommandProcessor::MakeTitleStateSuffix() const {
  if (!render_target_cache_) {
    return {};
  }
  std::ostringstream suffix;
  u32 draw_resolution_scale_x = texture_cache_ ? texture_cache_->GetDrawResolutionScaleX() : 1;
  u32 draw_resolution_scale_y = texture_cache_ ? texture_cache_->GetDrawResolutionScaleY() : 1;
  if (draw_resolution_scale_x > 1 || draw_resolution_scale_y > 1) {
    suffix << ' ' << draw_resolution_scale_x << 'x' << draw_resolution_scale_y;
  }
  return suffix.str();
}

MetalCommandProcessor::~MetalCommandProcessor() {
  // End any active render encoder before releasing
  // Note: Only call endEncoding if the encoder is still active
  // (not already ended by a committed command buffer)
  if (current_render_encoder_) {
    // The encoder may already be ended if the command buffer was committed
    // In that case, just release it
    current_render_encoder_->release();
    current_render_encoder_ = nullptr;
  }
  if (current_command_buffer_) {
    current_command_buffer_->release();
    current_command_buffer_ = nullptr;
  }
  WaitForPendingCompletionHandlers();
  ShutdownAsyncCompilation();
  if (render_pass_descriptor_) {
    render_pass_descriptor_->release();
    render_pass_descriptor_ = nullptr;
  }
  if (render_target_texture_) {
    render_target_texture_->release();
    render_target_texture_ = nullptr;
  }
  if (depth_stencil_texture_) {
    depth_stencil_texture_->release();
    depth_stencil_texture_ = nullptr;
  }

  for (auto& pair : depth_stencil_state_cache_) {
    if (pair.second) {
      pair.second->release();
    }
  }
  depth_stencil_state_cache_.clear();

  if (null_texture_) {
    null_texture_->release();
    null_texture_ = nullptr;
  }
  if (null_sampler_) {
    null_sampler_->release();
    null_sampler_ = nullptr;
  }
}

void MetalCommandProcessor::InitializeAsyncCompilation() {
  ShutdownAsyncCompilation();

  if (!GetXenosSettings().async_shader_compilation.Get()) {
    return;
  }

  u32 logical_processor_count = std::thread::hardware_concurrency();
  if (!logical_processor_count) {
    logical_processor_count = 6;
  }

  if (GetMetalSettings().pipeline_creation_threads.Get() == 0) {
    return;
  }

  size_t thread_count = 0;
  if (GetMetalSettings().pipeline_creation_threads.Get() < 0) {
    thread_count = std::max<u32>(logical_processor_count * 3 / 4, 1);
  } else {
    thread_count = std::min<u32>(u32(GetMetalSettings().pipeline_creation_threads.Get()),
                                 logical_processor_count);
  }
  if (!thread_count) {
    return;
  }

  {
    std::lock_guard<std::mutex> lock(async_compile_mutex_);
    async_compile_shutdown_ = false;
  }

  async_compile_threads_.reserve(thread_count);
  for (size_t i = 0; i < thread_count; ++i) {
    async_compile_threads_.emplace_back([this, i]() { AsyncCompileThread(i); });
  }

  REXGPU_INFO(
      "Metal: async shader and pipeline compilation enabled with {} worker "
      "thread(s)",
      thread_count);
}

void MetalCommandProcessor::ShutdownAsyncCompilation() {
  {
    std::lock_guard<std::mutex> lock(async_compile_mutex_);
    async_compile_shutdown_ = true;
  }
  async_compile_cv_.notify_all();

  for (std::thread& thread : async_compile_threads_) {
    if (thread.joinable()) {
      thread.join();
    }
  }
  async_compile_threads_.clear();

  std::lock_guard<std::mutex> lock(async_compile_mutex_);
  std::priority_queue<ShaderCompileRequest, std::vector<ShaderCompileRequest>,
                      ShaderCompileRequestCompare>
      empty_queue;
  std::swap(async_shader_queue_, empty_queue);
  while (!async_pipeline_queue_.empty()) {
    auto request = async_pipeline_queue_.top();
    async_pipeline_queue_.pop();
    if (request.vertex_function) {
      request.vertex_function->release();
      request.vertex_function = nullptr;
    }
    if (request.fragment_function) {
      request.fragment_function->release();
      request.fragment_function = nullptr;
    }
  }
  async_shader_pending_.clear();
  async_shader_failed_.clear();
  async_pipeline_pending_.clear();
  async_pipeline_failed_.clear();
  async_compile_busy_ = 0;
  async_compile_shutdown_ = false;
}

MTL::Function* MetalCommandProcessor::GetHostShaderFunction(
    const Shader::Translation* translation) const {
  if (!translation) {
    return nullptr;
  }
  return static_cast<const MetalShader::MetalTranslation*>(translation)->metal_function();
}

MetalCommandProcessor::ShaderCompileStatus MetalCommandProcessor::EnsureTranslationSpirv(
    Shader::Translation* translation, SPIRVShaderTranslator& translator) {
  if (translation->IsTranslated()) {
    return translation->IsValid() ? ShaderCompileStatus::kReady : ShaderCompileStatus::kFailed;
  }
  if (!translation->TryClaimTranslation()) {
    // Another thread is translating it.
    return ShaderCompileStatus::kPending;
  }
  if (!translator.TranslateAnalyzedShader(*translation)) {
    REXGPU_ERROR("Metal: failed to translate shader {:016X} mod {:016X} to SPIR-V",
                 translation->GetShader().GetUcodeDataHash(), translation->GetModification());
    return ShaderCompileStatus::kFailed;
  }
  if (const std::string& dump_shaders = GetXenosSettings().dump_shaders.Get();
      !dump_shaders.empty()) {
    translation->DumpTranslation(dump_shaders, "metal");
  }
  return ShaderCompileStatus::kReady;
}

bool MetalCommandProcessor::CompileHostShader(Shader::Translation* translation) {
  if (!translation) {
    return false;
  }
  return static_cast<MetalShader::MetalTranslation*>(translation)->CompileToAir(device_);
}

void MetalCommandProcessor::NoteShaderCompileFailed(Shader::Translation* translation) {
  if (!translation) {
    return;
  }
  std::lock_guard<std::mutex> lock(async_compile_mutex_);
  async_shader_failed_.insert(translation);
}

MetalCommandProcessor::ShaderCompileStatus MetalCommandProcessor::GetShaderCompileStatus(
    Shader::Translation* translation) {
  if (!translation) {
    return ShaderCompileStatus::kFailed;
  }

  std::lock_guard<std::mutex> lock(async_compile_mutex_);
  if (async_shader_failed_.find(translation) != async_shader_failed_.end()) {
    return ShaderCompileStatus::kFailed;
  }
  if (async_shader_pending_.find(translation) != async_shader_pending_.end()) {
    return ShaderCompileStatus::kPending;
  }
  return GetHostShaderFunction(translation) ? ShaderCompileStatus::kReady
                                            : ShaderCompileStatus::kNotQueued;
}

bool MetalCommandProcessor::EnqueueShaderCompilation(Shader::Translation* translation,
                                                     u8 priority) {
  if (!translation || !GetXenosSettings().async_shader_compilation.Get() ||
      async_compile_threads_.empty()) {
    return false;
  }

  {
    std::lock_guard<std::mutex> lock(async_compile_mutex_);
    ShaderCompileRequest request;
    request.translation = translation;
    request.shader_hash = translation->GetShader().GetUcodeDataHash();
    request.modification = translation->GetModification();
    request.priority = priority;
    async_shader_pending_.insert(translation);
    async_shader_queue_.push(request);
  }
  async_compile_cv_.notify_one();
  return true;
}

bool MetalCommandProcessor::EnqueuePipelineCompilation(const PipelineCompileRequest& request) {
  if (!GetXenosSettings().async_shader_compilation.Get() || async_compile_threads_.empty()) {
    return false;
  }
  if (!request.vertex_function) {
    return false;
  }

  PipelineCompileRequest queued_request = request;
  {
    std::lock_guard<std::mutex> lock(async_compile_mutex_);
    if (async_pipeline_cache_.find(request.pipeline_key) != async_pipeline_cache_.end()) {
      return true;
    }
    if (async_pipeline_failed_.find(request.pipeline_key) != async_pipeline_failed_.end()) {
      return false;
    }
    if (async_pipeline_pending_.find(request.pipeline_key) != async_pipeline_pending_.end()) {
      return true;
    }

    if (queued_request.vertex_function) {
      queued_request.vertex_function->retain();
    }
    if (queued_request.fragment_function) {
      queued_request.fragment_function->retain();
    }
    async_pipeline_pending_.insert(request.pipeline_key);
    async_pipeline_queue_.push(queued_request);
  }

  async_compile_cv_.notify_one();
  return true;
}

Shader::Translation* MetalCommandProcessor::GetOrCreateHostTranslation(
    SPIRVShader& shader, u64 modification, bool allow_async,
    ShaderCompileStatus* compile_status_out) {
  Shader::Translation* translation = shader.GetOrCreateTranslation(modification);
  ShaderCompileStatus status = GetShaderCompileStatus(translation);
  if (status == ShaderCompileStatus::kNotQueued) {
    // Vertex shaders go first: the placeholder a pending pixel shader draws
    // through needs one, so the draw stops being dropped sooner.
    if (allow_async && EnqueueShaderCompilation(
                           translation, shader.GetType() == xenos::ShaderType::kVertex ? 2 : 1)) {
      status = ShaderCompileStatus::kPending;
    } else {
      status = EnsureTranslationSpirv(translation, *spirv_shader_translator_);
      if (status == ShaderCompileStatus::kReady && !CompileHostShader(translation)) {
        status = ShaderCompileStatus::kFailed;
      }
      if (status == ShaderCompileStatus::kFailed) {
        NoteShaderCompileFailed(translation);
      }
    }
  }
  if (status == ShaderCompileStatus::kPending && !allow_async) {
    // An earlier draw that could wait for this queued it. This caller can't, so
    // it waits for this one compile.
    AwaitShaderCompile(translation);
    status = GetShaderCompileStatus(translation);
  }
  *compile_status_out = status;
  return translation;
}

void MetalCommandProcessor::LogShaderCompilePending(const Shader::Translation* translation,
                                                    const char* stage_tag) {
  if (!ShouldLogRateLimited(async_shader_pending_last_log_ns_, kAsyncCompileLogIntervalNs)) {
    return;
  }
  REXGPU_INFO(
      "Metal: skipping draw - {} shader compile pending (shader={:016X}, "
      "mod={:016X})",
      stage_tag, translation->GetShader().GetUcodeDataHash(), translation->GetModification());
}

void MetalCommandProcessor::LogPipelineCompilePending(
    const Shader::Translation* vertex_translation, const Shader::Translation* pixel_translation) {
  if (!ShouldLogRateLimited(async_pipeline_pending_last_log_ns_, kAsyncCompileLogIntervalNs)) {
    return;
  }
  REXGPU_INFO(
      "Metal: skipping draw - render pipeline compile pending "
      "(VS {:016X} mod {:016X}, PS {:016X} mod {:016X})",
      vertex_translation->GetShader().GetUcodeDataHash(), vertex_translation->GetModification(),
      pixel_translation ? pixel_translation->GetShader().GetUcodeDataHash() : 0,
      pixel_translation ? pixel_translation->GetModification() : 0);
}

void MetalCommandProcessor::LogPlaceholderDraw(const Shader::Translation* vertex_translation,
                                               const Shader::Translation* pixel_translation) {
  if (!ShouldLogRateLimited(async_placeholder_last_log_ns_, kAsyncCompileLogIntervalNs)) {
    return;
  }
  REXGPU_INFO(
      "Metal: drawing through the vertex-only placeholder while the pixel "
      "shader builds (VS {:016X} mod {:016X}, PS {:016X} mod {:016X})",
      vertex_translation->GetShader().GetUcodeDataHash(), vertex_translation->GetModification(),
      pixel_translation ? pixel_translation->GetShader().GetUcodeDataHash() : 0,
      pixel_translation ? pixel_translation->GetModification() : 0);
}

void MetalCommandProcessor::ApplyColorAttachmentState(
    MTL::RenderPipelineColorAttachmentDescriptorArray* attachments,
    const PipelineCompileRequest& request) {
  for (u32 i = 0; i < 4; ++i) {
    auto* color_attachment = attachments->object(i);
    MTL::PixelFormat color_format = MTL::PixelFormat(request.description.color_formats[i]);
    color_attachment->setPixelFormat(color_format);
    if (color_format == MTL::PixelFormatInvalid) {
      color_attachment->setWriteMask(MTL::ColorWriteMaskNone);
      color_attachment->setBlendingEnabled(false);
      continue;
    }

    u32 rt_write_mask = (request.description.normalized_color_mask >> (i * 4)) & 0xF;
    color_attachment->setWriteMask(ToMetalColorWriteMask(rt_write_mask));
    if (!rt_write_mask) {
      color_attachment->setBlendingEnabled(false);
      continue;
    }

    xenos::reg::RB_BLENDCONTROL blendcontrol;
    blendcontrol.value = request.description.blendcontrol[i];

    MTL::BlendFactor src_rgb = ToMetalBlendFactorRgb(blendcontrol.color_srcblend);
    MTL::BlendFactor dst_rgb = ToMetalBlendFactorRgb(blendcontrol.color_destblend);
    MTL::BlendOperation op_rgb = ToMetalBlendOperation(blendcontrol.color_comb_fcn);
    MTL::BlendFactor src_alpha = ToMetalBlendFactorAlpha(blendcontrol.alpha_srcblend);
    MTL::BlendFactor dst_alpha = ToMetalBlendFactorAlpha(blendcontrol.alpha_destblend);
    MTL::BlendOperation op_alpha = ToMetalBlendOperation(blendcontrol.alpha_comb_fcn);

    bool blending_enabled = src_rgb != MTL::BlendFactorOne || dst_rgb != MTL::BlendFactorZero ||
                            op_rgb != MTL::BlendOperationAdd || src_alpha != MTL::BlendFactorOne ||
                            dst_alpha != MTL::BlendFactorZero || op_alpha != MTL::BlendOperationAdd;
    color_attachment->setBlendingEnabled(blending_enabled);
    if (blending_enabled) {
      color_attachment->setSourceRGBBlendFactor(src_rgb);
      color_attachment->setDestinationRGBBlendFactor(dst_rgb);
      color_attachment->setRgbBlendOperation(op_rgb);
      color_attachment->setSourceAlphaBlendFactor(src_alpha);
      color_attachment->setDestinationAlphaBlendFactor(dst_alpha);
      color_attachment->setAlphaBlendOperation(op_alpha);
    }
  }
}

MTL::RenderPipelineState* MetalCommandProcessor::CreatePipelineState(
    const PipelineCompileRequest& request, std::string* error_out) {
  if (error_out) {
    error_out->clear();
  }
  switch (request.description.kind) {
    case PipelineKind::kPatchTessellation:
      return CreatePatchTessellationPipelineState(request, error_out);
    case PipelineKind::kRender:
      break;
  }
  if (!request.vertex_function) {
    if (error_out) {
      *error_out = "missing vertex shader function";
    }
    return nullptr;
  }

  MTL::RenderPipelineDescriptor* desc = MTL::RenderPipelineDescriptor::alloc()->init();
  desc->setVertexFunction(request.vertex_function);
  if (request.fragment_function) {
    desc->setFragmentFunction(request.fragment_function);
  }

  ApplyColorAttachmentState(desc->colorAttachments(), request);
  desc->setDepthAttachmentPixelFormat(MTL::PixelFormat(request.description.depth_format));
  desc->setStencilAttachmentPixelFormat(MTL::PixelFormat(request.description.stencil_format));
  desc->setSampleCount(request.description.sample_count);
  desc->setAlphaToCoverageEnabled(request.description.alpha_to_mask_enable != 0);

  NS::Error* error = nullptr;
  MTL::RenderPipelineState* pipeline = device_->newRenderPipelineState(desc, &error);
  desc->release();

  if (!pipeline && error_out && error) {
    NS::String* description = error->localizedDescription();
    if (description) {
      *error_out = description->utf8String();
    }
  }

  return pipeline;
}

MTL::RenderPipelineState* MetalCommandProcessor::CreatePatchTessellationPipelineState(
    const PipelineCompileRequest& request, std::string* error_out) {
  if (!request.vertex_function) {
    if (error_out) {
      *error_out = "missing domain shader function";
    }
    return nullptr;
  }
  MTL::RenderPipelineDescriptor* desc = MTL::RenderPipelineDescriptor::alloc()->init();
  // The post-tessellation vertex function IS the domain shader.
  desc->setVertexFunction(request.vertex_function);
  // Without a pixel shader, the draw only writes depth.
  if (request.fragment_function) {
    desc->setFragmentFunction(request.fragment_function);
  }

  desc->setMaxTessellationFactor(max_tessellation_factor_);
  // Adaptive factors come per patch from the guest, the others are one value
  // for the whole draw.
  desc->setTessellationFactorStepFunction(request.description.tessellation_mode ==
                                                  xenos::TessellationMode::kAdaptive
                                              ? MTL::TessellationFactorStepFunctionPerPatch
                                              : MTL::TessellationFactorStepFunctionConstant);
  desc->setTessellationPartitionMode(request.description.tessellation_mode ==
                                             xenos::TessellationMode::kDiscrete
                                         ? MTL::TessellationPartitionModeInteger
                                         : MTL::TessellationPartitionModeFractionalEven);
  // The domain shader reads its control point indices from a buffer.
  desc->setTessellationControlPointIndexType(MTL::TessellationControlPointIndexTypeNone);
  // Guest domain shaders are clockwise in the Direct3D and Vulkan tessellator
  // domain, where v points down. Metal's v points up, so the same winding is
  // counterclockwise in its terms, and the opposite one would flip the facing
  // that guest culling tests.
  desc->setTessellationOutputWindingOrder(MTL::WindingCounterClockwise);

  ApplyColorAttachmentState(desc->colorAttachments(), request);
  desc->setDepthAttachmentPixelFormat(MTL::PixelFormat(request.description.depth_format));
  desc->setStencilAttachmentPixelFormat(MTL::PixelFormat(request.description.stencil_format));
  desc->setSampleCount(request.description.sample_count);
  desc->setAlphaToCoverageEnabled(request.description.alpha_to_mask_enable != 0);

  NS::Error* error = nullptr;
  MTL::RenderPipelineState* pipeline = device_->newRenderPipelineState(desc, &error);
  desc->release();
  if (!pipeline && error_out && error) {
    NS::String* description = error->localizedDescription();
    if (description) {
      *error_out = description->utf8String();
    }
  }
  return pipeline;
}

void MetalCommandProcessor::AsyncCompileThread(size_t thread_index) {
  rex::platform::SetCurrentThreadName(std::format("Metal Shaders {}", thread_index));
  std::unique_ptr<SPIRVShaderTranslator> worker_translator = CreateSpirvShaderTranslator();
  while (true) {
    enum class RequestKind { kPipeline, kShader };
    RequestKind request_kind = RequestKind::kPipeline;
    ShaderCompileRequest shader_request;
    PipelineCompileRequest pipeline_request;
    {
      std::unique_lock<std::mutex> lock(async_compile_mutex_);
      async_compile_cv_.wait(lock, [this]() {
        return async_compile_shutdown_ || !async_shader_queue_.empty() ||
               !async_pipeline_queue_.empty();
      });
      if (async_compile_shutdown_) {
        return;
      }
      // Pipelines first: they are the nearly finished work, and everything
      // else exists to unblock one.
      if (!async_pipeline_queue_.empty()) {
        request_kind = RequestKind::kPipeline;
        pipeline_request = async_pipeline_queue_.top();
        async_pipeline_queue_.pop();
      } else {
        request_kind = RequestKind::kShader;
        shader_request = async_shader_queue_.top();
        async_shader_queue_.pop();
      }
      ++async_compile_busy_;
    }

    NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
    if (request_kind == RequestKind::kPipeline) {
      std::string pipeline_error;
      MTL::RenderPipelineState* pipeline = CreatePipelineState(pipeline_request, &pipeline_error);
      bool compiled = pipeline != nullptr;

      {
        std::lock_guard<std::mutex> lock(async_compile_mutex_);
        async_pipeline_pending_.erase(pipeline_request.pipeline_key);
        if (compiled) {
          auto insert_result =
              async_pipeline_cache_.emplace(pipeline_request.pipeline_key, pipeline);
          if (!insert_result.second && pipeline) {
            pipeline->release();
          }
          async_pipeline_failed_.erase(pipeline_request.pipeline_key);
        } else {
          async_pipeline_failed_.insert(pipeline_request.pipeline_key);
        }
        FinishAsyncCompileTaskLocked();
      }

      if (pipeline_request.vertex_function) {
        pipeline_request.vertex_function->release();
      }
      if (pipeline_request.fragment_function) {
        pipeline_request.fragment_function->release();
      }

      if (!compiled &&
          ShouldLogRateLimited(async_pipeline_failure_last_log_ns_, kAsyncCompileLogIntervalNs)) {
        if (!pipeline_error.empty()) {
          REXGPU_ERROR(
              "Metal: async pipeline compile failed on worker {} "
              "(VS {:016X} mod {:016X}, PS {:016X} mod {:016X}): {}",
              thread_index, pipeline_request.description.vertex_shader_hash,
              pipeline_request.description.vertex_shader_modification,
              pipeline_request.description.pixel_shader_hash,
              pipeline_request.description.pixel_shader_modification, pipeline_error);
        } else {
          REXGPU_ERROR(
              "Metal: async pipeline compile failed on worker {} "
              "(VS {:016X} mod {:016X}, PS {:016X} mod {:016X})",
              thread_index, pipeline_request.description.vertex_shader_hash,
              pipeline_request.description.vertex_shader_modification,
              pipeline_request.description.pixel_shader_hash,
              pipeline_request.description.pixel_shader_modification);
        }
      }
    } else {
      ShaderCompileStatus translation_status =
          shader_request.translation
              ? EnsureTranslationSpirv(shader_request.translation, *worker_translator)
              : ShaderCompileStatus::kFailed;
      bool compiled = translation_status == ShaderCompileStatus::kReady &&
                      CompileHostShader(shader_request.translation);
      // Nothing queues a translation twice and the draw thread only translates
      // one that is not queued, so losing the claim here shouldn't happen.
      // Leave it unqueued for a later draw to retry rather than fail it
      // forever, which would black out the shader for the whole run.
      bool contended = translation_status == ShaderCompileStatus::kPending;

      {
        std::lock_guard<std::mutex> lock(async_compile_mutex_);
        if (shader_request.translation) {
          async_shader_pending_.erase(shader_request.translation);
          if (!compiled && !contended) {
            async_shader_failed_.insert(shader_request.translation);
          }
        }
        FinishAsyncCompileTaskLocked();
      }

      if (!compiled && !contended &&
          ShouldLogRateLimited(async_shader_failure_last_log_ns_, kAsyncCompileLogIntervalNs)) {
        REXGPU_ERROR(
            "Metal: async shader compile failed on worker {} (shader "
            "{:016X}, mod {:016X})",
            thread_index, shader_request.shader_hash, shader_request.modification);
      }
    }
    pool->release();
  }
}

MetalCommandProcessor::SpirvArgumentBufferPage::~SpirvArgumentBufferPage() {
  if (buffer) {
    buffer->release();
    buffer = nullptr;
  }
}

void MetalCommandProcessor::ClearCaches() {
  CommandProcessor::ClearCaches();
  // TODO(wmarti): Add cache_clear_requested_ flag like D3D12 for deferred
  // clearing of pipeline caches, texture caches, etc.
}

void MetalCommandProcessor::InvalidateGPUMemory() {
  if (shared_memory_) {
    shared_memory_->InvalidateAllPages();
  }
}

void MetalCommandProcessor::ClearReadbackBuffers() {
  // TODO(wmarti): Implement readback buffer clearing when resolve readback
  // is added. See D3D12's readback_buffers_.
}

metal::MetalProvider& MetalCommandProcessor::GetMetalProvider() const {
  return *static_cast<metal::MetalProvider*>(graphics_system_->GetProvider());
}

u64 MetalCommandProcessor::GetCurrentSubmission() const {
  return submission_current_ ? submission_current_ : 1;
}

u64 MetalCommandProcessor::GetCompletedSubmission() const {
  return completed_command_buffers_.load(std::memory_order_acquire);
}

void MetalCommandProcessor::MarkResolvedMemory(u32 base_ptr, u32 length) {
  if (length == 0) {
    return;
  }
  constexpr u64 kAddressLimit = u64(std::numeric_limits<u32>::max()) + 1ull;
  u64 merged_base = base_ptr;
  u64 merged_end = std::min<u64>(merged_base + u64(length), kAddressLimit);
  if (merged_end <= merged_base) {
    return;
  }

  for (size_t i = 0; i < resolved_memory_ranges_.size();) {
    const auto& range = resolved_memory_ranges_[i];
    const u64 range_base = range.base;
    const u64 range_end = std::min<u64>(range_base + u64(range.length), kAddressLimit);
    // Merge overlapping or adjacent ranges.
    if (merged_end + 1 < range_base || range_end + 1 < merged_base) {
      ++i;
      continue;
    }
    merged_base = std::min(merged_base, range_base);
    merged_end = std::max(merged_end, range_end);
    resolved_memory_ranges_.erase(resolved_memory_ranges_.begin() + i);
  }

  const u64 merged_length_64 = std::min<u64>(merged_end - merged_base, kAddressLimit - merged_base);
  if (!merged_length_64) {
    return;
  }
  ResolvedRange merged_range = {u32(merged_base), u32(merged_length_64)};
  auto insert_it = std::lower_bound(
      resolved_memory_ranges_.begin(), resolved_memory_ranges_.end(), merged_range,
      [](const ResolvedRange& lhs, const ResolvedRange& rhs) { return lhs.base < rhs.base; });
  resolved_memory_ranges_.insert(insert_it, merged_range);

  if (resolved_memory_ranges_.size() <= kResolvedMemoryRangesMax) {
    return;
  }

  std::sort(resolved_memory_ranges_.begin(), resolved_memory_ranges_.end(),
            [](const ResolvedRange& lhs, const ResolvedRange& rhs) { return lhs.base < rhs.base; });
  while (resolved_memory_ranges_.size() > kResolvedMemoryRangesMax) {
    size_t best_index = std::numeric_limits<size_t>::max();
    u64 best_gap = std::numeric_limits<u64>::max();
    for (size_t i = 0; i + 1 < resolved_memory_ranges_.size(); ++i) {
      const auto& left = resolved_memory_ranges_[i];
      const auto& right = resolved_memory_ranges_[i + 1];
      const u64 left_end = u64(left.base) + u64(left.length);
      const u64 right_base = u64(right.base);
      const u64 gap = right_base > left_end ? right_base - left_end : 0;
      if (gap < best_gap) {
        best_gap = gap;
        best_index = i;
        if (!gap) {
          break;
        }
      }
    }
    if (best_index == std::numeric_limits<size_t>::max()) {
      break;
    }
    auto& left = resolved_memory_ranges_[best_index];
    const auto& right = resolved_memory_ranges_[best_index + 1];
    const u64 merged_base_64 = std::min<u64>(left.base, u64(right.base));
    const u64 merged_end_64 =
        std::max<u64>(u64(left.base) + u64(left.length), u64(right.base) + u64(right.length));
    const u64 merged_len_64 =
        std::min<u64>(merged_end_64 - merged_base_64, kAddressLimit - merged_base_64);
    left.base = u32(merged_base_64);
    left.length = u32(std::max<u64>(1, merged_len_64));
    resolved_memory_ranges_.erase(resolved_memory_ranges_.begin() + best_index + 1);
  }
}

bool MetalCommandProcessor::IsResolvedMemory(u32 base_ptr, u32 length) const {
  const u64 end_ptr = u64(base_ptr) + u64(length);
  for (const auto& range : resolved_memory_ranges_) {
    const u64 range_end = u64(range.base) + u64(range.length);
    // Check if ranges overlap
    if (u64(base_ptr) < range_end && end_ptr > u64(range.base)) {
      return true;
    }
  }
  return false;
}

void MetalCommandProcessor::ClearResolvedMemory() {
  resolved_memory_ranges_.clear();
}

void MetalCommandProcessor::NoteMemexportRangesWritten() {
  if (!shared_memory_ || memexport_ranges_.empty()) {
    return;
  }
  for (const draw_state::MemExportRange& memexport_range : memexport_ranges_) {
    u32 base_bytes = memexport_range.base_address_dwords << 2;
    shared_memory_->RangeWrittenByGPU(base_bytes, memexport_range.size_bytes);
    MarkMemexportPagesWritten(base_bytes, memexport_range.size_bytes, memexport_ranges_awaited_);
    // Written from the still-open command buffer, so a later draw sampling it
    // as a texture needs the same split a resolve gets.
    MarkResolvedMemory(base_bytes, memexport_range.size_bytes);
  }
  copy_resolve_writes_pending_ = true;
}

void MetalCommandProcessor::ForceIssueSwap() {
  // Force a swap to push any pending render target to presenter
  // This is used by trace dumps to capture output when there's no explicit swap
  if (saw_swap_) {
    return;
  }
  IssueSwap(0, render_target_width_, render_target_height_);
}

bool MetalCommandProcessor::SetupContext() {
  saw_swap_ = false;
  last_swap_ptr_ = 0;
  last_swap_width_ = 0;
  last_swap_height_ = 0;
  gamma_ramp_256_entry_table_up_to_date_ = false;
  gamma_ramp_pwl_up_to_date_ = false;
  if (!CommandProcessor::SetupContext()) {
    REXGPU_ERROR("Failed to initialize base command processor context");
    return false;
  }

  const metal::MetalProvider& provider = GetMetalProvider();
  device_ = provider.GetDevice();
  command_queue_ = provider.GetCommandQueue();

  if (!device_ || !command_queue_) {
    REXGPU_ERROR("MetalCommandProcessor: No Metal device or command queue available");
    return false;
  }

  wait_shared_event_ = device_->newSharedEvent();
  if (wait_shared_event_) {
    wait_shared_event_->setLabel(NS::String::string("XeniaWaitEvent", NS::UTF8StringEncoding));
    wait_shared_event_value_ = 0;
  } else {
    REXGPU_WARN(
        "MetalCommandProcessor: SharedEvent unavailable; falling back to "
        "waitUntilCompleted");
  }

  if (!InitializeGuestOutput()) {
    REXGPU_ERROR("MetalCommandProcessor: failed to initialize the guest output");
    return false;
  }

  max_tessellation_factor_ =
      device_->supportsFamily(MTL::GPUFamilyApple5) || device_->supportsFamily(MTL::GPUFamilyMac2)
          ? 64
          : 16;

  current_float_constant_map_vertex_.fill(0);
  current_float_constant_map_pixel_.fill(0);
  float_constants_dirty_vertex_ = true;
  float_constants_dirty_pixel_ = true;
  bool_loop_constants_dirty_ = true;
  fetch_constants_dirty_ = true;

  // Initialize shared memory
  shared_memory_ = std::make_unique<MetalSharedMemory>(*this, *memory_, write_watch_);
  if (!shared_memory_->Initialize()) {
    REXGPU_ERROR("Failed to initialize shared memory");
    return false;
  }

  // Initialize primitive processor (index/primitive conversion like D3D12).
  primitive_processor_ = std::make_unique<MetalPrimitiveProcessor>(
      *this, *register_file_, GetXenosSettings(), *memory_, write_watch_, *shared_memory_);
  if (!primitive_processor_->Initialize()) {
    REXGPU_ERROR("Failed to initialize Metal primitive processor");
    return false;
  }

  texture_cache_ =
      std::make_unique<MetalTextureCache>(this, *register_file_, *shared_memory_, 1, 1);
  if (!texture_cache_->Initialize()) {
    REXGPU_ERROR("Failed to initialize Metal texture cache");
    return false;
  }

  // Initialize render target cache
  render_target_cache_ =
      std::make_unique<MetalRenderTargetCache>(*register_file_, *memory_, 1, 1, *this);
  if (!render_target_cache_->Initialize()) {
    REXGPU_ERROR("Failed to initialize Metal render target cache");
    return false;
  }

  // Fallback for query segment normalization when no draw pinned a scale.
  zpd_draw_resolution_scale_x_ = texture_cache_->GetDrawResolutionScaleX();
  zpd_draw_resolution_scale_y_ = texture_cache_->GetDrawResolutionScaleY();

  zpd_visibility_pool_ = std::make_unique<MetalZPDVisibilityPool>();
  EnsureQueryResources();

  // Initialize shader translation pipeline
  if (!InitializeShaderTranslation()) {
    REXGPU_ERROR("Failed to initialize shader translation");
    return false;
  }
  // Create render target texture for offscreen rendering
  MTL::TextureDescriptor* color_desc = MTL::TextureDescriptor::alloc()->init();
  color_desc->setTextureType(MTL::TextureType2D);
  color_desc->setPixelFormat(MTL::PixelFormatBGRA8Unorm);
  color_desc->setWidth(render_target_width_);
  color_desc->setHeight(render_target_height_);
  color_desc->setStorageMode(MTL::StorageModePrivate);
  color_desc->setUsage(MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);

  render_target_texture_ = device_->newTexture(color_desc);
  color_desc->release();

  if (!render_target_texture_) {
    REXGPU_ERROR("Failed to create render target texture");
    return false;
  }
  render_target_texture_->setLabel(NS::String::string("XeniaRenderTarget", NS::UTF8StringEncoding));

  // Create depth/stencil texture
  MTL::TextureDescriptor* depth_desc = MTL::TextureDescriptor::alloc()->init();
  depth_desc->setTextureType(MTL::TextureType2D);
  depth_desc->setPixelFormat(MTL::PixelFormatDepth32Float_Stencil8);
  depth_desc->setWidth(render_target_width_);
  depth_desc->setHeight(render_target_height_);
#if REX_PLATFORM_IOS
  // This fallback depth/stencil target is transient (clear/dontcare only) and
  // never sampled, so memoryless is the most efficient iOS storage mode.
  depth_desc->setStorageMode(MTL::StorageModeMemoryless);
#else
  depth_desc->setStorageMode(MTL::StorageModePrivate);
#endif
  depth_desc->setUsage(MTL::TextureUsageRenderTarget);

  depth_stencil_texture_ = device_->newTexture(depth_desc);
  depth_desc->release();

  if (!depth_stencil_texture_) {
    REXGPU_ERROR("Failed to create depth/stencil texture");
    return false;
  }
  depth_stencil_texture_->setLabel(NS::String::string("XeniaDepthStencil", NS::UTF8StringEncoding));

  // Create render pass descriptor
  render_pass_descriptor_ = MTL::RenderPassDescriptor::alloc()->init();

  auto color_attachment = render_pass_descriptor_->colorAttachments()->object(0);
  color_attachment->setTexture(render_target_texture_);
  color_attachment->setLoadAction(MTL::LoadActionClear);
  color_attachment->setStoreAction(MTL::StoreActionStore);
  color_attachment->setClearColor(MTL::ClearColor(0.0, 0.0, 0.0, 1.0));

  auto depth_attachment = render_pass_descriptor_->depthAttachment();
  depth_attachment->setTexture(depth_stencil_texture_);
  depth_attachment->setLoadAction(MTL::LoadActionClear);
  depth_attachment->setStoreAction(MTL::StoreActionDontCare);
  depth_attachment->setClearDepth(1.0);

  auto stencil_attachment = render_pass_descriptor_->stencilAttachment();
  stencil_attachment->setTexture(depth_stencil_texture_);
  stencil_attachment->setLoadAction(MTL::LoadActionClear);
  stencil_attachment->setStoreAction(MTL::StoreActionDontCare);
  stencil_attachment->setClearStencil(0);

  // Create a 1x1x1 placeholder 2D array texture for unbound texture slots
  // Xbox 360 textures are typically 2D arrays (for texture atlases, cubemaps)
  // Using 2DArray prevents "Invalid texture type" validation errors
  MTL::TextureDescriptor* null_tex_desc = MTL::TextureDescriptor::alloc()->init();
  null_tex_desc->setTextureType(MTL::TextureType2DArray);
  null_tex_desc->setPixelFormat(MTL::PixelFormatRGBA8Unorm);
  null_tex_desc->setWidth(1);
  null_tex_desc->setHeight(1);
  null_tex_desc->setArrayLength(1);  // Single slice in the array
  null_tex_desc->setStorageMode(MTL::StorageModeShared);
  null_tex_desc->setUsage(MTL::TextureUsageShaderRead);

  null_texture_ = device_->newTexture(null_tex_desc);
  null_tex_desc->release();

  if (!null_texture_) {
    REXGPU_ERROR("Failed to create null texture");
    return false;
  }
  null_texture_->setLabel(NS::String::string("NullTexture2DArray", NS::UTF8StringEncoding));

  // Fill the 1x1x1 texture with opaque white (helps debug if sampled)
  u32 white_pixel = 0xFFFFFFFF;
  MTL::Region region = MTL::Region(0, 0, 0, 1, 1, 1);              // x,y,z origin, w,h,d size
  null_texture_->replaceRegion(region, 0, 0, &white_pixel, 4, 0);  // slice 0

  // Create a default sampler for unbound sampler slots
  // Must set supportsArgumentBuffers=YES for use in argument buffers
  MTL::SamplerDescriptor* null_smp_desc = MTL::SamplerDescriptor::alloc()->init();
  null_smp_desc->setMinFilter(MTL::SamplerMinMagFilterLinear);
  null_smp_desc->setMagFilter(MTL::SamplerMinMagFilterLinear);
  null_smp_desc->setMipFilter(MTL::SamplerMipFilterLinear);
  null_smp_desc->setSAddressMode(MTL::SamplerAddressModeClampToEdge);
  null_smp_desc->setTAddressMode(MTL::SamplerAddressModeClampToEdge);
  null_smp_desc->setRAddressMode(MTL::SamplerAddressModeClampToEdge);
  null_smp_desc->setSupportArgumentBuffers(true);

  null_sampler_ = device_->newSamplerState(null_smp_desc);
  null_smp_desc->release();

  if (!null_sampler_) {
    REXGPU_ERROR("Failed to create null sampler");
    return false;
  }

  InitializeAsyncCompilation();

  return true;
}

std::unique_ptr<SPIRVShaderTranslator> MetalCommandProcessor::CreateSpirvShaderTranslator() const {
  return std::make_unique<SPIRVShaderTranslator>(
      GetXenosSettings(), spirv_translator_features_,
      spirv_translator_native_2x_msaa_,  // native_2x_msaa_with_att
      false,                             // native_2x_msaa_no_att
      false,                             // edram_fragment_shader_interlock (host RT path)
      GetMetalSettings().precise_interpolation.Get(), spirv_translator_resolution_scale_x_,
      spirv_translator_resolution_scale_y_);
}

bool MetalCommandProcessor::InitializeShaderTranslation() {
  // The translator parameters come from the render target cache, which has no
  // rasterizer ordered view path on Metal.
  bool edram_rov_used = false;

  // gamma_render_target_as_unorm8: When true, shaders include code to convert
  // linear -> gamma for 8-bit gamma render targets. When false, we use 16-bit
  // UNORM format where hardware handles gamma implicitly.
  bool gamma_render_target_as_unorm8 =
      !(edram_rov_used || render_target_cache_->gamma_render_target_as_unorm16());

  REXGPU_INFO("Shader translator init: gamma_as_unorm8={}, msaa_2x={}, scale={}x{}",
              gamma_render_target_as_unorm8, render_target_cache_->msaa_2x_supported(),
              render_target_cache_->GetDrawResolutionScaleX(),
              render_target_cache_->GetDrawResolutionScaleY());

  // Both guest shader paths consume this translator's SPIR-V. Enable all
  // features as a baseline, then disable what Metal doesn't need.
  SPIRVShaderTranslator::Features spirv_features(true);
  // Not using fragment shader interlock — we use host render targets.
  spirv_features.fragment_shader_sample_interlock = false;
  // Barycentric interpolation not needed for current Metal path.
  spirv_features.fragment_shader_barycentric = false;
  // Metal fast-math doesn't guarantee IEEE NaN/Inf preservation.
  spirv_features.signed_zero_inf_nan_preserve_float32 = false;
  // Metal fast-math flushes denorms.
  spirv_features.denorm_flush_to_zero_float32 = true;
  // RTE rounding not guaranteed by Metal.
  spirv_features.rounding_mode_rte_float32 = false;

  // Snapshotted so a compile thread can build its own translator without
  // reading the render target cache from off the draw thread.
  spirv_translator_features_ = spirv_features;
  spirv_translator_native_2x_msaa_ = render_target_cache_->msaa_2x_supported();
  spirv_translator_resolution_scale_x_ = render_target_cache_->GetDrawResolutionScaleX();
  spirv_translator_resolution_scale_y_ = render_target_cache_->GetDrawResolutionScaleY();
  spirv_shader_translator_ = CreateSpirvShaderTranslator();

  REXGPU_INFO("SPIRVShaderTranslator init: msaa_2x={}, scale={}x{}",
              render_target_cache_->msaa_2x_supported(),
              render_target_cache_->GetDrawResolutionScaleX(),
              render_target_cache_->GetDrawResolutionScaleY());

  return true;
}

void MetalCommandProcessor::PrepareForWait(bool is_memory, u32 address, u32 attempt) {
  // Runs on every ring-empty stall, so it must not block on the GPU.
  EndCommandBuffer(CommandBufferKind::kSubmissionWait);

  CommandProcessor::PrepareForWait(is_memory, address, attempt);
}

void MetalCommandProcessor::PollCompletedSubmission() {
  ProcessCompletedSubmissions();
  PumpQueryResolves();
}

void MetalCommandProcessor::WaitForPendingCompletionHandlers() {
  constexpr auto kMaxWait = std::chrono::seconds(5);
  const auto wait_start = std::chrono::steady_clock::now();
  while (pending_completion_handlers_.load(std::memory_order_acquire) != 0) {
    if (std::chrono::steady_clock::now() - wait_start >= kMaxWait) {
      REXGPU_WARN(
          "MetalCommandProcessor: timed out waiting for {} completion "
          "handler(s) during shutdown",
          pending_completion_handlers_.load(std::memory_order_relaxed));
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}

void MetalCommandProcessor::ShutdownContext() {
  // End any active render encoder before shutdown
  if (current_render_encoder_) {
    current_render_encoder_->endEncoding();
    // Don't release yet - wait until command buffer completes
  }

  // Submit and wait for any pending command buffer
  if (current_command_buffer_) {
    u64 wait_value = 0;
    if (wait_shared_event_) {
      wait_value = ++wait_shared_event_value_;
      current_command_buffer_->encodeSignalEvent(wait_shared_event_, wait_value);
    }
    ScheduleSpirvArgumentBufferRelease(current_command_buffer_);
    current_command_buffer_->commit();
    if (wait_shared_event_) {
      wait_shared_event_->waitUntilSignaledValue(wait_value, std::numeric_limits<u64>::max());
    } else {
      current_command_buffer_->waitUntilCompleted();
    }
    current_command_buffer_->release();
    current_command_buffer_ = nullptr;
    current_draw_index_ = 0;
    copy_resolve_writes_pending_ = false;
  }

  // Even if we have no active command buffer at this point, there may be
  // previously committed command buffers still in flight. Submit and wait for
  // a dummy command buffer to ensure all GPU work on this queue has completed
  // before tearing down resources on thread exit.
  if (command_queue_) {
    NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
    MTL::CommandBuffer* sync_cmd = command_queue_->commandBuffer();
    if (sync_cmd) {
      u64 wait_value = 0;
      if (wait_shared_event_) {
        wait_value = ++wait_shared_event_value_;
        sync_cmd->encodeSignalEvent(wait_shared_event_, wait_value);
      }
      sync_cmd->commit();
      if (wait_shared_event_) {
        wait_shared_event_->waitUntilSignaledValue(wait_value, std::numeric_limits<u64>::max());
      } else {
        sync_cmd->waitUntilCompleted();
      }
    }
    pool->release();
  }

  WaitForPendingCompletionHandlers();
  ShutdownGuestOutput();

  // Deterministic for a given workload, so a single-frame trace replay can be
  // read from it - the 60-frame counter window never closes in one.
  std::string kind_breakdown;
  for (size_t i = 0; i < kCommandBufferKindCount; ++i) {
    if (!command_buffer_kind_counts_[i]) {
      continue;
    }
    kind_breakdown +=
        std::format(" {}={}", kCommandBufferKindNames[i], command_buffer_kind_counts_[i]);
  }
  REXGPU_INFO("Metal: {} command buffer(s) executed,{}",
              gpu_time_command_buffers_.load(std::memory_order_relaxed),
              kind_breakdown.empty() ? " none created" : kind_breakdown);

  // Now safe to release encoder and command buffer
  if (current_render_encoder_) {
    current_render_encoder_->release();
    current_render_encoder_ = nullptr;
  }
  if (current_command_buffer_) {
    current_command_buffer_->release();
    current_command_buffer_ = nullptr;
  }
  DrainCommandBufferAutoreleasePool();

  {
    std::lock_guard<std::mutex> lock(spirv_argbuf_mutex_);
    command_buffer_spirv_argbuf_pages_.clear();
    pending_spirv_argbuf_releases_.clear();
    spirv_argbuf_pool_.clear();
  }

  ShutdownQueryResources();
  zpd_visibility_pool_.reset();

  if (texture_cache_) {
    texture_cache_->Shutdown();
    texture_cache_.reset();
  }

  if (primitive_processor_) {
    primitive_processor_->Shutdown();
    primitive_processor_.reset();
  }
  frame_open_ = false;
  ClearResolvedMemory();
  ResetMemexportPages();

  ShutdownAsyncCompilation();
  storage_writer_.ShutdownShaderStorage();

  for (auto& [key, pso] : async_pipeline_cache_) {
    if (pso) {
      pso->release();
    }
  }
  async_pipeline_cache_.clear();
  guest_shader_cache_.clear();
  spirv_shader_translator_.reset();

  shared_memory_.reset();
  if (wait_shared_event_) {
    wait_shared_event_->release();
    wait_shared_event_ = nullptr;
  }

  CommandProcessor::ShutdownContext();
}

void MetalCommandProcessor::TranslateShadersForStorage(
    const std::set<std::pair<u64, u64>>& translations_needed) {
  // Queue every modification the stored pipelines reference. Falls back to this
  // thread when there is no pool.
  size_t queued = 0;
  for (const auto& [ucode_hash, modification] : translations_needed) {
    auto it = guest_shader_cache_.find(ucode_hash);
    if (it == guest_shader_cache_.end()) {
      continue;
    }
    // Translation needs the ucode analyzed, which the storage load did only for
    // the shaders it read this time.
    if (!it->second->IsUcodeAnalyzed()) {
      it->second->AnalyzeUcode(ucode_disasm_buffer_, GetXenosSettings().dump_shaders.Get());
    }
    ShaderCompileStatus status = ShaderCompileStatus::kReady;
    GetOrCreateHostTranslation(*it->second, modification, /*allow_async=*/true, &status);
    if (status == ShaderCompileStatus::kPending) {
      ++queued;
    }
  }
  if (queued) {
    // A pipeline can't be queued without its compiled functions, so the shader
    // half is finished here even when the caller asked for non-blocking init.
    AwaitAsyncCompiles();
  }
}

void MetalCommandProcessor::CreateStoredPipelines(
    const std::vector<PipelineStoredDescription>& stored_descriptions) {
  replaying_stored_pipelines_ = true;
  ReplayStoredPipelines(stored_descriptions, [this](const PipelineStoredDescription& stored,
                                                    Shader*& vertex_shader_out) {
    return QueueStoredPipeline(stored, vertex_shader_out);
  });
  replaying_stored_pipelines_ = false;
}

const char* MetalCommandProcessor::QueueStoredPipeline(const PipelineStoredDescription& stored,
                                                       Shader*& vertex_shader_out) {
  const PipelineDescription& description = stored.description;
  auto vertex_it = guest_shader_cache_.find(description.vertex_shader_hash);
  if (vertex_it == guest_shader_cache_.end()) {
    return "VS not found";
  }
  ShaderCompileStatus status = ShaderCompileStatus::kReady;
  Shader::Translation* pixel_translation = nullptr;
  if (description.pixel_shader_hash) {
    auto pixel_it = guest_shader_cache_.find(description.pixel_shader_hash);
    if (pixel_it == guest_shader_cache_.end()) {
      return "PS not found";
    }
    pixel_translation =
        GetOrCreateHostTranslation(*pixel_it->second, description.pixel_shader_modification,
                                   /*allow_async=*/false, &status);
    if (status != ShaderCompileStatus::kReady) {
      return "PS not buildable";
    }
  }

  // The description is the key, so a rebuilt pipeline lands exactly where the
  // draw that stored it will look for it.
  PipelineCompileRequest request = {};
  request.description = description;
  request.pipeline_key = description.GetHash();
  request.priority = pixel_translation ? 2 : 1;
  // A domain modification translates to the post-tessellation vertex
  // function of a patch pipeline.
  Shader::Translation* vertex_translation =
      GetOrCreateHostTranslation(*vertex_it->second, description.vertex_shader_modification,
                                 /*allow_async=*/false, &status);
  if (status != ShaderCompileStatus::kReady) {
    return "VS not buildable";
  }
  request.vertex_function = GetHostShaderFunction(vertex_translation);
  request.fragment_function = GetHostShaderFunction(pixel_translation);

  PipelineCompileStatus pipeline_status = PipelineCompileStatus::kFailed;
  AcquirePipelineState(request, /*allow_async=*/true, &pipeline_status);
  if (pipeline_status == PipelineCompileStatus::kFailed) {
    return "pipeline failed";
  }
  vertex_shader_out = vertex_it->second.get();
  return nullptr;
}

void MetalCommandProcessor::InitializeShaderStorage(const std::filesystem::path& cache_root,
                                                    u32 title_id, bool blocking,
                                                    std::function<void()> completion_callback) {
  CommandProcessor::InitializeShaderStorage(cache_root, title_id, blocking, nullptr);
  storage_writer_.ShutdownShaderStorage();

  if (!device_) {
    REXGPU_WARN("Metal shader storage init skipped (no device)");
    if (completion_callback) {
      completion_callback();
    }
    return;
  }

  // The descriptions are of SPIRVShaderTranslator modifications and Metal
  // pipeline state.
  ShaderStorageWriter<PipelineStoredDescription>::PipelineStorageConfig config;
  config.file_suffix = ".metal.xpso";
  config.api_magic = kPipelineStorageAPIMagicMetal;
  // Sum so a bump of either version invalidates - both only ever move up.
  config.version = PipelineDescription::kVersion + SPIRVShaderTranslator::Modification::kVersion;

  std::vector<PipelineStoredDescription> stored_descriptions;
  if (!storage_writer_.InitializeShaderStorage(
          cache_root, title_id, config,
          [this](xenos::ShaderType type, const u32* ucode_dwords, u32 ucode_dword_count,
                 u64 ucode_data_hash) {
            return LoadShader(type, ucode_dwords, ucode_dword_count, ucode_data_hash);
          },
          [this](const std::set<std::pair<u64, u64>>& translations_needed) {
            TranslateShadersForStorage(translations_needed);
          },
          stored_descriptions)) {
    REXGPU_WARN("Metal: persistent shader storage is disabled");
    if (completion_callback) {
      completion_callback();
    }
    return;
  }

  u64 start_ticks = rex::Clock::GetHostTickCount();
  CreateStoredPipelines(stored_descriptions);
  if (blocking) {
    // The caller is waiting on this, so finish rather than leaving the compile
    // threads to race the guest's first draws.
    AwaitAsyncCompiles();
  }
  REXGPU_INFO(
      "Metal pipeline storage: stored pipelines {} in {} ms",
      blocking ? "rebuilt" : "rebuilt or queued",
      (rex::Clock::GetHostTickCount() - start_ticks) * 1000 / rex::Clock::GetHostTickFrequency());

  if (completion_callback) {
    completion_callback();
  }
}

void MetalCommandProcessor::IssueSwap(u32 frontbuffer_ptr, u32 frontbuffer_width,
                                      u32 frontbuffer_height) {
  REX_PROFILE_SCOPE("gpu");
  EndZPDFrame();
  ProcessCompletedSubmissions();

  // Completion handlers land a frame or two behind, which a window this wide
  // absorbs.
  static constexpr u32 kGpuTimeWindowFrames = 60;
  if (++gpu_time_window_frames_ >= kGpuTimeWindowFrames) {
    u64 now_ns = completed_gpu_time_ns_.load(std::memory_order_relaxed);
    REX_PROFILE_PLOT("gpu/gpu_busy_us_per_frame", i64((now_ns - gpu_time_window_start_ns_) /
                                                      (u64(1000) * gpu_time_window_frames_)));
    gpu_time_window_start_ns_ = now_ns;

    u64 command_buffers_now = gpu_time_command_buffers_.load(std::memory_order_relaxed);
    REX_PROFILE_PLOT("gpu/command_buffers_per_frame",
                     i64((command_buffers_now - gpu_time_command_buffers_window_start_) /
                         gpu_time_window_frames_));
    gpu_time_command_buffers_window_start_ = command_buffers_now;

    // Unrolled: a plot caches its name in a function-local static, so a loop
    // would file every kind under the first name it saw. Unused when the
    // profiler is compiled out.
    [[maybe_unused]] auto kind_per_frame = [&](CommandBufferKind kind) {
      size_t i = size_t(kind);
      u64 now = command_buffer_kind_counts_[i];
      i64 per_frame = i64((now - command_buffer_kind_window_start_[i]) / gpu_time_window_frames_);
      command_buffer_kind_window_start_[i] = now;
      return per_frame;
    };
    REX_PROFILE_PLOT("gpu/cb_submission_other_per_frame",
                     kind_per_frame(CommandBufferKind::kSubmissionOther));
    REX_PROFILE_PLOT("gpu/cb_submission_copy_draw_sync_per_frame",
                     kind_per_frame(CommandBufferKind::kSubmissionCopyToDrawSync));
    REX_PROFILE_PLOT("gpu/cb_submission_zpd_query_per_frame",
                     kind_per_frame(CommandBufferKind::kSubmissionZpdQuery));
    REX_PROFILE_PLOT("gpu/cb_submission_uniforms_rollover_per_frame",
                     kind_per_frame(CommandBufferKind::kSubmissionUniformsRollover));
    REX_PROFILE_PLOT("gpu/cb_submission_primary_end_per_frame",
                     kind_per_frame(CommandBufferKind::kSubmissionPrimaryBufferEnd));
    REX_PROFILE_PLOT("gpu/cb_submission_wait_per_frame",
                     kind_per_frame(CommandBufferKind::kSubmissionWait));
    REX_PROFILE_PLOT("gpu/cb_texture_upload_batch_per_frame",
                     kind_per_frame(CommandBufferKind::kTextureUploadBatch));
    REX_PROFILE_PLOT("gpu/cb_texture_upload_private_per_frame",
                     kind_per_frame(CommandBufferKind::kTextureUploadPrivate));
    REX_PROFILE_PLOT("gpu/cb_texture_other_per_frame",
                     kind_per_frame(CommandBufferKind::kTextureOther));
    REX_PROFILE_PLOT("gpu/cb_rt_resolve_per_frame",
                     kind_per_frame(CommandBufferKind::kRenderTargetResolve));
    REX_PROFILE_PLOT("gpu/cb_rt_dump_per_frame",
                     kind_per_frame(CommandBufferKind::kRenderTargetDump));
    REX_PROFILE_PLOT("gpu/cb_rt_other_per_frame",
                     kind_per_frame(CommandBufferKind::kRenderTargetOther));

    REX_PROFILE_PLOT(
        "gpu/render_passes_per_frame",
        i64((render_passes_total_ - render_passes_window_start_) / gpu_time_window_frames_));
    render_passes_window_start_ = render_passes_total_;

    gpu_time_window_frames_ = 0;
  }

  saw_swap_ = true;
  last_swap_ptr_ = frontbuffer_ptr;
  last_swap_width_ = frontbuffer_width;
  last_swap_height_ = frontbuffer_height;

  // End any active render encoder
  EndRenderEncoder();

  // Submit and wait for command buffer
  if (current_command_buffer_) {
    ScheduleSpirvArgumentBufferRelease(current_command_buffer_);
    current_command_buffer_->commit();
    current_command_buffer_->release();
    current_command_buffer_ = nullptr;
    current_draw_index_ = 0;
    copy_resolve_writes_pending_ = false;
  }

  if (primitive_processor_ && frame_open_) {
    primitive_processor_->EndFrame();
    closed_frames_.push_back({frame_current_, submission_current_});
    ++frame_current_;
    frame_open_ = false;
  }
  // Frame boundary reached - resolved memory tracking is only needed within a
  // frame when trace playback writes memory.
  ClearResolvedMemory();
  if (shared_memory_ && GetXenosSettings().clear_memory_page_state.Get()) {
    shared_memory_->SetSystemPageFlagsValidWithGPUDataWritten();
  }

  gpu::Presenter* presenter = graphics_system_ ? graphics_system_->GetHostPresenter() : nullptr;
  if (!presenter || !texture_cache_) {
    return;
  }

  u32 frontbuffer_width_scaled = 0;
  u32 frontbuffer_height_scaled = 0;
  xenos::TextureFormat frontbuffer_format = xenos::TextureFormat::k_8_8_8_8;
  MTL::Texture* swap_texture = texture_cache_->RequestSwapTexture(
      frontbuffer_width_scaled, frontbuffer_height_scaled, frontbuffer_format);
  if (!swap_texture) {
    // Painting an inactive guest output is black rather than a stale frame.
    presenter->RefreshGuestOutput(0, 0, 0, 0,
                                  [](Presenter::GuestOutputRefreshContext&) { return false; });
    return;
  }
  // 10 bits per channel front buffers go through the PWL gamma ramp, 8 bits through the table.
  const bool use_pwl_gamma_ramp =
      frontbuffer_format == xenos::TextureFormat::k_2_10_10_10 ||
      frontbuffer_format == xenos::TextureFormat::k_2_10_10_10_AS_16_16_16_16;

  const VideoMode video_mode = title_info_.video_mode;
  u32 display_width = std::max(u32(1), video_mode.width);
  u32 display_height = std::max(u32(1), video_mode.height);
  TryParsePresentAspect(GetXenosSettings().present_aspect.Get(), display_width, display_height);

  presenter->RefreshGuestOutput(
      frontbuffer_width_scaled, frontbuffer_height_scaled, display_width, display_height,
      [&](Presenter::GuestOutputRefreshContext& context) -> bool {
        context.SetIs8bpc(!use_pwl_gamma_ramp);
        return WriteGuestOutput(
            swap_texture, static_cast<MetalGuestOutputRefreshContext&>(context).GetTexture(),
            frontbuffer_width_scaled, frontbuffer_height_scaled, use_pwl_gamma_ramp);
      });
}

void MetalCommandProcessor::OnPrimaryBufferEnd() {
  // Pump any completed resolves now since the guest is likely about to poll.
  PumpQueryResolves();
  PumpPendingRetire();

  if (!current_command_buffer_) {
    return;
  }

  // Keep command buffers open across primary-buffer boundaries unless a
  // copy->draw visibility boundary is pending.
  if (!copy_resolve_writes_pending_) {
    return;
  }

  if (!GetMetalSettings().submit_on_primary_buffer_end.Get()) {
    return;
  }
  EndCommandBuffer(CommandBufferKind::kSubmissionPrimaryBufferEnd);
}

bool MetalCommandProcessor::IsAsyncCompileIdleLocked() const {
  return async_compile_busy_ == 0 && async_shader_queue_.empty() && async_pipeline_queue_.empty() &&
         async_shader_pending_.empty() && async_pipeline_pending_.empty();
}

void MetalCommandProcessor::FinishAsyncCompileTaskLocked() {
  if (async_compile_busy_) {
    --async_compile_busy_;
  }
  // A draw may be waiting for this one task rather than for idle.
  async_compile_idle_cv_.notify_all();
}

namespace {

// Moves the first queued request that match accepts to the front of a
// priority queue, which has no way to change the priority of an element in
// place. Only an awaited compile is promoted, so the rebuild is rare.
template <typename Queue, typename Match>
void PromoteQueuedRequest(Queue& queue, const Match& match) {
  std::vector<typename Queue::value_type> requests;
  requests.reserve(queue.size());
  while (!queue.empty()) {
    requests.push_back(queue.top());
    queue.pop();
  }
  bool promoted = false;
  for (typename Queue::value_type& request : requests) {
    if (!promoted && match(request)) {
      request.priority = std::numeric_limits<u8>::max();
      promoted = true;
    }
    queue.push(std::move(request));
  }
}

}  // namespace

void MetalCommandProcessor::AwaitShaderCompile(Shader::Translation* translation) {
  if (async_compile_threads_.empty()) {
    return;
  }
  REX_PROFILE_SCOPE("MetalCommandProcessor::AwaitShaderCompile");
  {
    std::unique_lock<std::mutex> lock(async_compile_mutex_);
    auto done = [this, translation]() {
      return async_shader_pending_.find(translation) == async_shader_pending_.end();
    };
    if (done()) {
      return;
    }
    PromoteQueuedRequest(async_shader_queue_, [translation](const ShaderCompileRequest& request) {
      return request.translation == translation;
    });
    async_compile_idle_cv_.wait(lock, done);
  }
  if (ShouldLogRateLimited(async_compile_drain_last_log_ns_, kAsyncCompileLogIntervalNs)) {
    REXGPU_INFO(
        "Metal: blocked the draw thread on a shader compile - a draw needed the guest's "
        "exact shaders");
  }
}

void MetalCommandProcessor::AwaitPendingPipeline() {
  if (async_compile_threads_.empty()) {
    return;
  }
  REX_PROFILE_SCOPE("MetalCommandProcessor::AwaitPendingPipeline");
  const u64 key = last_pending_pipeline_key_;
  {
    std::unique_lock<std::mutex> lock(async_compile_mutex_);
    auto done = [this, key]() {
      return async_pipeline_pending_.find(key) == async_pipeline_pending_.end();
    };
    if (done()) {
      return;
    }
    PromoteQueuedRequest(async_pipeline_queue_, [key](const PipelineCompileRequest& request) {
      return request.pipeline_key == key;
    });
    async_compile_idle_cv_.wait(lock, done);
  }
  if (ShouldLogRateLimited(async_compile_drain_last_log_ns_, kAsyncCompileLogIntervalNs)) {
    REXGPU_INFO(
        "Metal: blocked the draw thread on a pipeline compile - a draw needed the guest's "
        "exact shaders");
  }
}

void MetalCommandProcessor::AwaitAsyncCompiles() {
  if (async_compile_threads_.empty()) {
    return;
  }
  REX_PROFILE_SCOPE("MetalCommandProcessor::AwaitAsyncCompiles");
  {
    std::unique_lock<std::mutex> lock(async_compile_mutex_);
    if (IsAsyncCompileIdleLocked()) {
      return;
    }
    async_compile_idle_cv_.wait(lock, [this]() { return IsAsyncCompileIdleLocked(); });
  }
  if (ShouldLogRateLimited(async_compile_drain_last_log_ns_, kAsyncCompileLogIntervalNs)) {
    REXGPU_INFO(
        "Metal: blocked the draw thread on async compilation - a draw needed "
        "the guest's exact shaders");
  }
}

MTL::CommandBuffer* MetalCommandProcessor::CreateAccountedCommandBuffer(CommandBufferKind kind) {
  REX_PROFILE_SCOPE("gpu");
  if (!command_queue_) {
    return nullptr;
  }
  MTL::CommandBuffer* command_buffer = nullptr;
  {
    // Blocks once the queue's in-flight command buffers are all outstanding,
    // so this reads as GPU backpressure rather than allocation cost.
    REX_PROFILE_SCOPE("MetalCommandProcessor::QueueCommandBuffer");
    command_buffer = command_queue_->commandBuffer();
  }
  if (command_buffer) {
    ++command_buffer_kind_counts_[size_t(kind)];
    REX_PROFILE_SCOPE("MetalCommandProcessor::AddGpuTimeHandler");
    AddGpuTimeHandler(command_buffer);
  }
  return command_buffer;
}

void MetalCommandProcessor::DiscardAccountedCommandBuffer(MTL::CommandBuffer* command_buffer,
                                                          CommandBufferKind kind) {
  if (command_buffer) {
    --command_buffer_kind_counts_[size_t(kind)];
    pending_completion_handlers_.fetch_sub(1, std::memory_order_release);
  }
}

void MetalCommandProcessor::AddGpuTimeHandler(MTL::CommandBuffer* command_buffer) {
  pending_completion_handlers_.fetch_add(1, std::memory_order_relaxed);
  command_buffer->addCompletedHandler([this](MTL::CommandBuffer* completed) {
    double gpu_seconds = completed->GPUEndTime() - completed->GPUStartTime();
    if (gpu_seconds > 0.0) {
      completed_gpu_time_ns_.fetch_add(u64(gpu_seconds * 1e9), std::memory_order_relaxed);
    }
    gpu_time_command_buffers_.fetch_add(1, std::memory_order_relaxed);
    pending_completion_handlers_.fetch_sub(1, std::memory_order_release);
  });
}

void MetalCommandProcessor::AwaitSubmissionCompletion(u64 submission) {
  std::unique_lock<std::mutex> lock(completion_mutex_);
  completion_cond_.wait(lock, [this, submission]() {
    return completed_command_buffers_.load(std::memory_order_acquire) >= submission;
  });
}

void MetalCommandProcessor::AwaitAllQueueOperationsCompletion() {
  // Ending first, so a memexport draw that is still only recorded gets
  // submitted rather than waited past.
  EndCommandBuffer(CommandBufferKind::kSubmissionWait);
  AwaitSubmissionCompletion(submission_current_);
}

// ============================================================================
// ZPD (occlusion query) backend overrides.
// ============================================================================

void MetalCommandProcessor::EnsureQueryResources() {
  if (zpd_mode_ == ZPDMode::kFake || !zpd_visibility_pool_) {
    return;
  }
  if (!zpd_visibility_pool_->EnsureInitialized(device_, kQueryPoolCapacity)) {
    // CanOpenQuery gates on the pool, so OpenQuerySegment returns before
    // reaching the base class's own pool-readiness check that arms this. Left
    // unset, every report would resolve to zero samples - fully occluded -
    // instead of falling back to fake counts.
    zpd_force_fake_fallback_ = true;
  }
}

void MetalCommandProcessor::ShutdownQueryResources() {
  if (!zpd_visibility_pool_) {
    return;
  }
  zpd_resolves_in_flight_.clear();
  zpd_active_query_.Reset();
  zpd_visibility_pool_->Shutdown();
}

bool MetalCommandProcessor::IsQueryPoolReady() const {
  return zpd_visibility_pool_ && zpd_visibility_pool_->is_initialized();
}

bool MetalCommandProcessor::CanOpenQuery() const {
  // Metal visibility queries can only be enabled on a render encoder whose
  // descriptor had visibilityResultBuffer set before the encoder was created.
  return current_command_buffer_ != nullptr && current_render_encoder_ != nullptr &&
         render_encoder_has_zpd_visibility_;
}

CommandProcessor::QueryOpenResult MetalCommandProcessor::OpenQuery(bool can_close_submission) {
  if (!IsQueryPoolReady()) {
    return QueryOpenResult::kFailed;
  }
  if (!CanOpenQuery()) {
    return QueryOpenResult::kDeferred;
  }

  bool is_pool_exhausted = !zpd_visibility_pool_->has_free_indices();
  if (is_pool_exhausted) {
    PumpQueryResolves();
    is_pool_exhausted = !zpd_visibility_pool_->has_free_indices();
  }

  bool waited_for_submission = false;

  if (is_pool_exhausted) {
    if (zpd_mode_ == ZPDMode::kFast || zpd_mode_ == ZPDMode::kFastAlt) {
      return QueryOpenResult::kPoolExhausted;
    }

    u64 wait_for = 0;
    if (!zpd_resolves_in_flight_.empty()) {
      wait_for = zpd_resolves_in_flight_.front().submission;
    }

    u64 submission_completed_ = GetCompletedSubmission();
    if (wait_for > submission_completed_) {
      if (wait_for >= GetCurrentSubmission()) {
        // The oldest slot is held by the submission being recorded. Commit it
        // so it can retire, and let the next draw retry the segment.
        if (can_close_submission) {
          EndRenderEncoder();
          EndCommandBuffer(CommandBufferKind::kSubmissionZpdQuery);
        }
        return QueryOpenResult::kDeferred;
      }

      if (GetXenosSettings().occlusion_query_log.Get()) {
        REXGPU_INFO("ZPD: Stall awaiting submission={} completed_before={}", wait_for,
                    submission_completed_);
      }
      AwaitSubmissionCompletion(wait_for);
      waited_for_submission = true;
      PumpQueryResolves();
      is_pool_exhausted = !zpd_visibility_pool_->has_free_indices();
    }
  }

  if (is_pool_exhausted) {
    return waited_for_submission ? QueryOpenResult::kPoolExhausted : QueryOpenResult::kDeferred;
  }

  MetalZPDActiveQuery active_query;
  if (!zpd_visibility_pool_->Acquire(active_query.index, active_query.generation,
                                     active_query.offset)) {
    return QueryOpenResult::kFailed;
  }

  current_render_encoder_->setVisibilityResultMode(MTL::VisibilityResultModeCounting,
                                                   active_query.offset);
  zpd_active_query_ = active_query;
  return QueryOpenResult::kOpened;
}

bool MetalCommandProcessor::CloseQuery(ReportHandle report_handle, const VIZQueryHandle& viz,
                                       u64& out_submission) {
  if (!current_render_encoder_ || !render_encoder_has_zpd_visibility_ ||
      !zpd_active_query_.is_open()) {
    return false;
  }

  // Disable at this segment's own offset. The offset passed alongside Disabled
  // is still touched by the pass, so a hardcoded 0 would zero pool slot 0 and
  // make whatever segment owns it resolve as fully occluded.
  current_render_encoder_->setVisibilityResultMode(MTL::VisibilityResultModeDisabled,
                                                   zpd_active_query_.offset);

  MetalZPDResolve resolve;
  resolve.submission = GetCurrentSubmission();
  resolve.index = zpd_active_query_.index;
  resolve.generation = zpd_active_query_.generation;
  resolve.scale_area = GetZPDScaleArea();
  resolve.report_handle = report_handle;
  resolve.viz = viz;
  zpd_resolves_in_flight_.push_back(resolve);

  out_submission = resolve.submission;

  zpd_active_query_.Reset();
  return true;
}

void MetalCommandProcessor::PumpQueryResolves() {
  if (!zpd_visibility_pool_) {
    return;
  }

  u64 completed = GetCompletedSubmission();
  if (completed == 0) {
    return;
  }

  while (!zpd_resolves_in_flight_.empty()) {
    if (zpd_resolves_in_flight_.front().submission > completed) {
      break;
    }
    MetalZPDResolve resolve = zpd_resolves_in_flight_.front();
    zpd_resolves_in_flight_.pop_front();

    if (!zpd_visibility_pool_->IsGenerationCurrent(resolve.index, resolve.generation)) {
      if (GetXenosSettings().occlusion_query_log.Get()) {
        REXGPU_INFO("ZPD/Metal: Dropping stale query index={} generation={} handle={}",
                    resolve.index, resolve.generation, resolve.report_handle);
      }
      continue;
    }

    u64 raw_samples = zpd_visibility_pool_->Read(resolve.index);
    zpd_visibility_pool_->Release(resolve.index, resolve.generation);
    if (resolve.report_handle != kInvalidReportHandle) {
      // Metal has no in-shader counter path, so only ZPass is ever counted.
      OnZPDQueryResolved(resolve.report_handle, XenosZPDReport::FromNativeQuery(raw_samples),
                         resolve.scale_area);
    }
    if (resolve.viz.generation != kInvalidVIZGeneration) {
      OnVIZQueryResolved(resolve.viz.id, resolve.viz.generation, raw_samples != 0);
    }
  }
}

bool MetalCommandProcessor::AwaitQueryResolve(ReportHandle report_handle, u64 wait_for_submission) {
  if (zpd_mode_ == ZPDMode::kFake) {
    return false;
  }

  PumpQueryResolves();

  const ZPDReport* report = FindZPDReport(report_handle);
  if (!report || !report->pending_segments) {
    return true;
  }
  if (wait_for_submission == 0) {
    return false;
  }

  // The segment may still be in the submission being recorded, which has to be
  // committed before it can ever complete. A closed command buffer needs no
  // flush: everything recorded so far is already on the queue.
  if (wait_for_submission >= GetCurrentSubmission() && current_command_buffer_) {
    // No wait on the compile threads: a counted draw already resolved its own
    // shaders, and Metal records concrete pipeline states, so a compile in
    // flight for some other draw has no bearing on committing this one.
    EndRenderEncoder();
    EndCommandBuffer(CommandBufferKind::kSubmissionZpdQuery);
  }

  if (wait_for_submission > GetCompletedSubmission()) {
    AwaitSubmissionCompletion(wait_for_submission);
  }

  PumpQueryResolves();

  report = FindZPDReport(report_handle);
  return !report || !report->pending_segments;
}

Shader* MetalCommandProcessor::LoadShader(xenos::ShaderType shader_type, const u32* host_address,
                                          u32 dword_count) {
  return LoadShader(shader_type, host_address, dword_count,
                    XXH3_64bits(host_address, dword_count * sizeof(u32)));
}

SPIRVShader* MetalCommandProcessor::LoadShader(xenos::ShaderType shader_type,
                                               const u32* host_address, u32 dword_count, u64 hash) {
  auto it = guest_shader_cache_.find(hash);
  if (it != guest_shader_cache_.end()) {
    return it->second.get();
  }
  std::unique_ptr<SPIRVShader> shader;
  shader = std::make_unique<MetalShader>(shader_type, hash, host_address, dword_count);
  SPIRVShader* result = shader.get();
  guest_shader_cache_[hash] = std::move(shader);
  return result;
}

bool MetalCommandProcessor::IssueDraw([[maybe_unused]] xenos::PrimitiveType primitive_type,
                                      [[maybe_unused]] u32 index_count,
                                      [[maybe_unused]] IndexBuffer* index_buffer_info,
                                      [[maybe_unused]] bool major_mode_explicit) {
  REX_PROFILE_SCOPE("gpu");
  const xenos::RegisterFile& regs = *register_file_;
  u32 normalized_color_mask = 0;

  // VIZ surveys aren't measured on Metal yet, so every ID stays visible.
  OnVIZSurveyDraw(false);

  // Check for copy mode
  xenos::EDRAMMode edram_mode = regs.Get<xenos::reg::RB_MODECONTROL>().edram_mode;
  if (edram_mode == xenos::EDRAMMode::kCopy) {
    if (draw_state::IsVIZSurveyDraw(GetXenosSettings(), regs)) {
      return true;
    }
    return IssueCopy();
  }

  // Vertex shader analysis — use Shader* base type so both draw paths share
  // this common code.
  Shader* vertex_shader = GetActiveVertexShader();
  if (!vertex_shader) {
    REXGPU_WARN("IssueDraw: No vertex shader");
    return false;
  }
  if (!vertex_shader->IsUcodeAnalyzed()) {
    vertex_shader->AnalyzeUcode(ucode_disasm_buffer_, GetXenosSettings().dump_shaders.Get());
  }
  bool memexport_used_vertex = vertex_shader->GetMemExportEMWritten() != 0;

  // Pixel shader analysis.
  bool primitive_polygonal = draw_state::IsPrimitivePolygonal(regs);
  bool is_rasterization_done =
      draw_state::IsRasterizationPotentiallyDone(GetXenosSettings(), regs, primitive_polygonal);
  Shader* pixel_shader = nullptr;
  if (is_rasterization_done) {
    if (edram_mode == xenos::EDRAMMode::kColorDepth) {
      pixel_shader = GetActivePixelShader();
      if (pixel_shader) {
        if (!pixel_shader->IsUcodeAnalyzed()) {
          pixel_shader->AnalyzeUcode(ucode_disasm_buffer_, GetXenosSettings().dump_shaders.Get());
        }
        if (!draw_state::IsPixelShaderNeededWithRasterization(GetXenosSettings(), *pixel_shader,
                                                              regs)) {
          pixel_shader = nullptr;
        }
      }
    }
  } else {
    if (!memexport_used_vertex) {
      return true;
    }
  }
  bool memexport_used_pixel = pixel_shader && (pixel_shader->GetMemExportEMWritten() != 0);
  bool memexport_used = memexport_used_vertex || memexport_used_pixel;
  memexport_ranges_.clear();
  if (memexport_used_vertex) {
    draw_state::AddMemExportRanges(regs, *vertex_shader, memexport_ranges_);
  }
  if (memexport_used_pixel) {
    draw_state::AddMemExportRanges(regs, *pixel_shader, memexport_ranges_);
  }
  memexport_ranges_awaited_ = IsMemexportAwaited(memexport_used_vertex, memexport_used_pixel);
  // Primitive/index processing (like D3D12/Vulkan).
  PrimitiveProcessor::ProcessingResult primitive_processing_result;
  if (!primitive_processor_) {
    REXGPU_ERROR("IssueDraw: primitive processor is not initialized");
    return false;
  }
  // Converted indices are tagged with the current frame, which must be open.
  if (!EnsureCommandBuffer()) {
    return true;
  }
  if (!primitive_processor_->Process(primitive_processing_result)) {
    REXGPU_ERROR("IssueDraw: primitive processing failed");
    return false;
  }
  if (!primitive_processing_result.host_draw_vertex_count) {
    return true;
  }
  if (primitive_processing_result.host_vertex_shader_type ==
      Shader::HostVertexShaderType::kMemExportCompute) {
    primitive_processing_result.host_vertex_shader_type = Shader::HostVertexShaderType::kVertex;
  }

  if (primitive_processing_result.IsTessellated()) {
    if (!pixel_shader) {
      static bool tess_no_ps_logged = false;
      if (!tess_no_ps_logged) {
        tess_no_ps_logged = true;
        REXGPU_WARN(
            "Metal: Tessellation emulation requested without a pixel shader; "
            "using depth-only PS fallback");
      }
    }
  }

  // Configure render targets via MetalRenderTargetCache, similar to D3D12.
  if (render_target_cache_) {
    auto normalized_depth_control = draw_state::GetNormalizedDepthControl(GetXenosSettings(), regs);
    u32 ps_writes_color_targets = pixel_shader ? pixel_shader->GetWritesColorTargets() : 0;
    normalized_color_mask = pixel_shader ? draw_state::GetNormalizedColorMask(
                                               GetXenosSettings(), regs, ps_writes_color_targets)
                                         : 0;
    // The window offset stays in the viewport on Metal.
    if (!render_target_cache_->Update(is_rasterization_done, normalized_depth_control,
                                      normalized_color_mask, *vertex_shader, 0)) {
      REXGPU_ERROR(
          "MetalCommandProcessor::IssueDraw - RenderTargetCache::Update "
          "failed");
      return false;
    }
  }

  // Begin command buffer if needed (will use cache-provided render targets).
  BeginCommandBuffer();
  if (!current_command_buffer_ || !current_render_encoder_) {
    static bool spirv_no_command_buffer_logged = false;
    if (!spirv_no_command_buffer_logged) {
      spirv_no_command_buffer_logged = true;
      REXGPU_ERROR(
          "IssueDraw: failed to begin Metal command buffer/render encoder; "
          "skipping draws until uniforms buffer allocation recovers");
    }
    return true;
  }

  return EncodeDraw(vertex_shader, pixel_shader, primitive_processing_result, primitive_polygonal,
                    memexport_used, normalized_color_mask, regs);
}

bool MetalCommandProcessor::RequestDrawSharedMemoryRanges(const Shader& vertex_shader,
                                                          const xenos::RegisterFile& regs) {
  REX_PROFILE_SCOPE("gpu");
  if (!shared_memory_) {
    return true;
  }
  const Shader::ConstantRegisterMap& constant_map_vertex = vertex_shader.GetConstantRegisterMap();
  for (u32 i = 0; i < rex::CountOf(constant_map_vertex.vertex_fetch_bitmap); ++i) {
    u32 vfetch_bits_remaining = constant_map_vertex.vertex_fetch_bitmap[i];
    u32 j;
    while (rex::bit_scan_forward(vfetch_bits_remaining, &j)) {
      vfetch_bits_remaining &= ~(u32(1) << j);
      u32 vfetch_index = i * 32 + j;
      xenos::VertexFetch vfetch = regs.GetVertexFetch(vfetch_index);
      switch (vfetch.type) {
        case xenos::FetchConstantType::kVertex:
          break;
        case xenos::FetchConstantType::kInvalidVertex:
          if (GetXenosSettings().allow_invalid_fetch_constants.Get()) {
            break;
          }
          REXGPU_WARN(
              "Metal: Vertex fetch constant {} ({:08X} {:08X}) has \"invalid\" "
              "type. Set gpu.xenos.allow_invalid_fetch_constants to bypass.",
              vfetch_index, vfetch.dword_0, vfetch.dword_1);
          return false;
        default:
          REXGPU_WARN("Metal: Vertex fetch constant {} ({:08X} {:08X}) is invalid.", vfetch_index,
                      vfetch.dword_0, vfetch.dword_1);
          return false;
      }
      // Mask to physical like the shader - the guest may use a mirror window.
      u32 buffer_offset = xenos::CPUToGPU(vfetch.address << 2);
      u32 buffer_length = vfetch.size << 2;
      if (buffer_offset > SharedMemory::kBufferSize ||
          SharedMemory::kBufferSize - buffer_offset < buffer_length) {
        REXGPU_WARN(
            "Metal: Vertex fetch constant {} out of range (offset=0x{:08X} "
            "size={})",
            vfetch_index, buffer_offset, buffer_length);
        return false;
      }
      if (!shared_memory_->RequestRange(buffer_offset, buffer_length)) {
        REXGPU_ERROR(
            "Metal: Failed to request vertex buffer at 0x{:08X} (size {}) in "
            "shared memory",
            buffer_offset, buffer_length);
        return false;
      }
    }
  }

  for (const draw_state::MemExportRange& memexport_range : memexport_ranges_) {
    u32 base_bytes = memexport_range.base_address_dwords << 2;
    if (!shared_memory_->RequestRange(base_bytes, memexport_range.size_bytes)) {
      REXGPU_ERROR(
          "Metal: Failed to request memexport stream at 0x{:08X} (size {}) in "
          "shared memory",
          base_bytes, memexport_range.size_bytes);
      return false;
    }
  }
  return true;
}

void MetalCommandProcessor::ComputeDrawViewportInfo(
    const xenos::RegisterFile& regs, const Shader* pixel_shader,
    xenos::reg::RB_DEPTHCONTROL normalized_depth_control,
    draw_state::HostViewport& viewport_info_out) {
  constexpr u32 kViewportBoundsMax = 32767;
  bool convert_z_to_float24 = GetXenosSettings().depth_float24_convert_in_pixel_shader.Get();
  // ZPD segments can't mix scales. The resolved sample count is divided by one
  // scale area per segment, so a change splits the segment.
  // Metal has no in-shader counter path, so a segment never counts Total.
  UpdateQuerySegment((texture_cache_ ? texture_cache_->GetDrawResolutionScaleX() : 1) *
                         (texture_cache_ ? texture_cache_->GetDrawResolutionScaleY() : 1),
                     false, draw_state::IsVIZSurveyDraw(GetXenosSettings(), regs));
  draw_state::GetViewportInfoArgs gviargs{};
  gviargs.Setup(
      texture_cache_ ? texture_cache_->GetDrawResolutionScaleX() : 1,
      texture_cache_ ? texture_cache_->GetDrawResolutionScaleY() : 1,
      texture_cache_ ? texture_cache_->draw_resolution_scale_x_divisor() : divisors::MagicDiv(1),
      texture_cache_ ? texture_cache_->draw_resolution_scale_y_divisor() : divisors::MagicDiv(1),
      true, kViewportBoundsMax, kViewportBoundsMax, false, normalized_depth_control,
      convert_z_to_float24, true, pixel_shader && pixel_shader->IsDepthWritten(), false);
  gviargs.SetupRegisterValues(regs, false,
                              /*raw_clipping_supported=*/true);
  if (gviargs == previous_viewport_info_args_) {
    viewport_info_out = previous_viewport_info_;
  } else {
    draw_state::GetHostViewportInfo(GetXenosSettings(), &gviargs, viewport_info_out);
    previous_viewport_info_args_ = gviargs;
    previous_viewport_info_ = viewport_info_out;
  }
}

void MetalCommandProcessor::ApplyViewportAndScissor(const xenos::RegisterFile& regs,
                                                    const draw_state::HostViewport& viewport_info) {
  REX_PROFILE_SCOPE("gpu");
  u32 draw_resolution_scale_x = texture_cache_ ? texture_cache_->GetDrawResolutionScaleX() : 1;
  u32 draw_resolution_scale_y = texture_cache_ ? texture_cache_->GetDrawResolutionScaleY() : 1;

  draw_state::Scissor scissor;
  draw_state::GetScissor(regs, scissor);
  scissor.offset[0] *= draw_resolution_scale_x;
  scissor.offset[1] *= draw_resolution_scale_y;
  scissor.extent[0] *= draw_resolution_scale_x;
  scissor.extent[1] *= draw_resolution_scale_y;

  // Clamp scissor to actual render target bounds (Metal requires this).
  u32 rt_width = 1;
  u32 rt_height = 1;
  GetBoundRenderTargetSize(render_target_cache_.get(), render_target_width_, render_target_height_,
                           rt_width, rt_height);
  ClampScissorToBounds(scissor, rt_width, rt_height);

  MTL::Viewport mtl_viewport;
  mtl_viewport.originX = static_cast<double>(viewport_info.xy_offset[0]);
  mtl_viewport.originY = static_cast<double>(viewport_info.xy_offset[1]);
  mtl_viewport.width = static_cast<double>(viewport_info.xy_extent[0]);
  mtl_viewport.height = static_cast<double>(viewport_info.xy_extent[1]);
  mtl_viewport.znear = viewport_info.z_min;
  mtl_viewport.zfar = viewport_info.z_max;
  if (!viewport_valid_ || std::memcmp(&viewport_, &mtl_viewport, sizeof(mtl_viewport)) != 0) {
    current_render_encoder_->setViewport(mtl_viewport);
    viewport_ = mtl_viewport;
    viewport_valid_ = true;
  }

  MTL::ScissorRect mtl_scissor;
  mtl_scissor.x = scissor.offset[0];
  mtl_scissor.y = scissor.offset[1];
  mtl_scissor.width = scissor.extent[0];
  mtl_scissor.height = scissor.extent[1];
  if (!scissor_valid_ || scissor_.x != mtl_scissor.x || scissor_.y != mtl_scissor.y ||
      scissor_.width != mtl_scissor.width || scissor_.height != mtl_scissor.height) {
    current_render_encoder_->setScissorRect(mtl_scissor);
    scissor_ = mtl_scissor;
    scissor_valid_ = true;
  }
}

bool MetalCommandProcessor::PrepareDrawTextures(u32 used_texture_mask,
                                                const xenos::RegisterFile& regs) {
  REX_PROFILE_SCOPE("gpu");
  if (copy_resolve_writes_pending_ && used_texture_mask) {
    auto overlaps_resolved_texture_ranges = [&](u32 texture_fetch_mask) {
      u32 remaining_fetch_bits = texture_fetch_mask;
      u32 fetch_index = 0;
      while (rex::bit_scan_forward(remaining_fetch_bits, &fetch_index)) {
        remaining_fetch_bits &= ~(u32(1) << fetch_index);
        xenos::TextureFetch fetch = regs.GetTextureFetch(fetch_index);
        u32 width_minus_1 = 0;
        u32 height_minus_1 = 0;
        u32 depth_or_array_size_minus_1 = 0;
        u32 base_page = 0;
        u32 mip_page = 0;
        u32 mip_max_level = 0;
        xenos::GetSubresourcesFromFetchConstant(fetch, &width_minus_1, &height_minus_1,
                                                &depth_or_array_size_minus_1, &base_page, &mip_page,
                                                nullptr, &mip_max_level);
        if (!base_page && !mip_page) {
          continue;
        }
        auto layout = xenos::GetGuestTextureLayout(
            fetch.dimension, fetch.pitch, width_minus_1 + 1, height_minus_1 + 1,
            depth_or_array_size_minus_1 + 1, fetch.tiled, fetch.format, fetch.packed_mips, true,
            mip_max_level);
        const u32 base_size = layout.base.level_data_extent_bytes;
        const u32 mip_size = layout.mips_total_extent_bytes;
        if (base_page && base_size && IsResolvedMemory(base_page << 12, base_size)) {
          return true;
        }
        if (mip_page && mip_size && IsResolvedMemory(mip_page << 12, mip_size)) {
          return true;
        }
      }
      return false;
    };
    if (overlaps_resolved_texture_ranges(used_texture_mask)) {
      EndCommandBuffer(CommandBufferKind::kSubmissionCopyToDrawSync);
      BeginCommandBuffer();
      // The split put every resolve behind a queue boundary, discharging all
      // of them - not just the range this draw hit.
      ClearResolvedMemory();
      if (!current_command_buffer_ || !current_render_encoder_) {
        REXGPU_ERROR(
            "Metal: failed to re-begin command buffer for copy->draw sync "
            "split");
        return false;
      }
    }
  }

  if (texture_cache_ && used_texture_mask &&
      texture_cache_->AnyUsedTextureRequestWorkPending(used_texture_mask)) {
    texture_cache_->RequestTextures(used_texture_mask);
  }
  return true;
}

void MetalCommandProcessor::UpdateGuestConstantCaches(const Shader* vertex_shader,
                                                      const Shader* pixel_shader,
                                                      const xenos::RegisterFile& regs) {
  REX_PROFILE_SCOPE("gpu");
  // SPIRVShaderTranslator uses packed float constants like Vulkan, so a change
  // in which constants a shader uses changes the packing.
  const Shader::ConstantRegisterMap& float_constant_map_vertex =
      vertex_shader->GetConstantRegisterMap();
  for (u32 i = 0; i < 4; ++i) {
    if (current_float_constant_map_vertex_[i] != float_constant_map_vertex.float_bitmap[i]) {
      current_float_constant_map_vertex_[i] = float_constant_map_vertex.float_bitmap[i];
      float_constants_dirty_vertex_ = true;
    }
  }
  if (pixel_shader) {
    const Shader::ConstantRegisterMap& float_constant_map_pixel =
        pixel_shader->GetConstantRegisterMap();
    for (u32 i = 0; i < 4; ++i) {
      if (current_float_constant_map_pixel_[i] != float_constant_map_pixel.float_bitmap[i]) {
        current_float_constant_map_pixel_[i] = float_constant_map_pixel.float_bitmap[i];
        float_constants_dirty_pixel_ = true;
      }
    }
  } else {
    for (u32 i = 0; i < 4; ++i) {
      if (current_float_constant_map_pixel_[i] != 0) {
        current_float_constant_map_pixel_[i] = 0;
        float_constants_dirty_pixel_ = true;
      }
    }
  }

  auto rebuild_packed_float_constants = [&](std::array<u8, kCbvSizeBytes>& dst,
                                            const Shader* shader, u32 regs_base) {
    std::memset(dst.data(), 0, kCbvSizeBytes);
    if (!shader) {
      return;
    }
    const Shader::ConstantRegisterMap& map = shader->GetConstantRegisterMap();
    if (!map.float_count) {
      return;
    }
    u8* out = dst.data();
    for (u32 i = 0; i < 4; ++i) {
      u64 bits = map.float_bitmap[i];
      u32 constant_index;
      while (rex::bit_scan_forward(bits, &constant_index)) {
        bits &= ~(u64(1) << constant_index);
        if (out + 4 * sizeof(u32) > dst.data() + kCbvSizeBytes) {
          return;
        }
        std::memcpy(out, &regs.values[regs_base + (i << 8) + (constant_index << 2)],
                    4 * sizeof(u32));
        out += 4 * sizeof(u32);
      }
    }
  };
  if (float_constants_dirty_vertex_) {
    rebuild_packed_float_constants(cached_float_constants_vertex_, vertex_shader,
                                   std::to_underlying(xenos::Register::SHADER_CONSTANT_000_X));
    float_constants_dirty_vertex_ = false;
  }
  if (float_constants_dirty_pixel_) {
    rebuild_packed_float_constants(cached_float_constants_pixel_, pixel_shader,
                                   std::to_underlying(xenos::Register::SHADER_CONSTANT_256_X));
    float_constants_dirty_pixel_ = false;
  }

  if (bool_loop_constants_dirty_) {
    std::memcpy(cached_bool_loop_constants_.data(),
                &regs.values[std::to_underlying(xenos::Register::SHADER_CONSTANT_BOOL_000_031)],
                kBoolLoopConstantsSize);
    bool_loop_constants_dirty_ = false;
  }
  if (fetch_constants_dirty_) {
    std::memcpy(cached_fetch_constants_.data(),
                &regs.values[std::to_underlying(xenos::Register::SHADER_CONSTANT_FETCH_00_0)],
                kFetchConstantsSize);
    fetch_constants_dirty_ = false;
  }
}

bool MetalCommandProcessor::ResolveDrawIndexBuffer(
    const PrimitiveProcessor::ProcessingResult& primitive_processing_result,
    Shader::HostVertexShaderType host_vertex_shader_type, bool tessellated,
    DrawIndexBuffer& index_buffer_out) {
  index_buffer_out = DrawIndexBuffer();
  // A tessellated draw feeds patches to the tessellator, so its host primitive
  // type is not one of the rasterizer topologies below.
  switch (tessellated ? xenos::PrimitiveType::kTriangleList
                      : primitive_processing_result.host_primitive_type) {
    case xenos::PrimitiveType::kPointList:
      index_buffer_out.primitive_type = MTL::PrimitiveTypePoint;
      break;
    case xenos::PrimitiveType::kLineList:
      index_buffer_out.primitive_type = MTL::PrimitiveTypeLine;
      break;
    case xenos::PrimitiveType::kLineStrip:
      index_buffer_out.primitive_type = MTL::PrimitiveTypeLineStrip;
      break;
    case xenos::PrimitiveType::kTriangleList:
    case xenos::PrimitiveType::kRectangleList:
      index_buffer_out.primitive_type = MTL::PrimitiveTypeTriangle;
      break;
    case xenos::PrimitiveType::kTriangleStrip:
      index_buffer_out.primitive_type = MTL::PrimitiveTypeTriangleStrip;
      break;
    default:
      REXGPU_ERROR("Metal: Unsupported host primitive type {}",
                   u32(primitive_processing_result.host_primitive_type));
      return false;
  }

  auto request_guest_index_range = [&](u64 index_base, u32 index_count,
                                       MTL::IndexType index_type) -> bool {
    if (!shared_memory_) {
      return false;
    }
    u32 index_stride = (index_type == MTL::IndexTypeUInt16) ? sizeof(u16) : sizeof(u32);
    u64 index_length = u64(index_count) * index_stride;
    if (index_base > SharedMemory::kBufferSize ||
        SharedMemory::kBufferSize - index_base < index_length) {
      return false;
    }
    return shared_memory_->RequestRange(static_cast<u32>(index_base),
                                        static_cast<u32>(index_length));
  };

  bool use_expansion_triangle_list_fallback = false;
  index_buffer_out.index_count = primitive_processing_result.host_draw_vertex_count;
  if ((host_vertex_shader_type == Shader::HostVertexShaderType::kPointListAsTriangleStrip ||
       host_vertex_shader_type == Shader::HostVertexShaderType::kRectangleListAsTriangleStrip) &&
      (primitive_processing_result.index_buffer_type ==
           PrimitiveProcessor::ProcessedIndexBufferType::kHostBuiltinForAuto ||
       primitive_processing_result.index_buffer_type ==
           PrimitiveProcessor::ProcessedIndexBufferType::kHostBuiltinForDMA)) {
    // Expansion strips normally rely on primitive restart separators. Keep a
    // Metal-local triangle-list fallback to avoid dependence on strip restart
    // behavior.
    u32 strip_index_count = index_buffer_out.index_count;
    u32 expanded_primitive_count = strip_index_count ? (strip_index_count + 1u) / 5u : 0u;
    index_buffer_out.index_count = expanded_primitive_count * 6u;
    index_buffer_out.primitive_type = MTL::PrimitiveTypeTriangle;
    use_expansion_triangle_list_fallback = true;
    static bool logged_expansion_triangle_list_fallback = false;
    if (!logged_expansion_triangle_list_fallback) {
      logged_expansion_triangle_list_fallback = true;
      REXGPU_WARN(
          "Metal: Using triangle-list fallback for VS primitive expansion "
          "draws to avoid strip-restart dependency");
    }
  }

  if (primitive_processing_result.index_buffer_type ==
      PrimitiveProcessor::ProcessedIndexBufferType::kNone) {
    return true;
  }

  index_buffer_out.indexed = true;
  index_buffer_out.index_type =
      (primitive_processing_result.host_index_format == xenos::IndexFormat::kInt16)
          ? MTL::IndexTypeUInt16
          : MTL::IndexTypeUInt32;
  switch (primitive_processing_result.index_buffer_type) {
    case PrimitiveProcessor::ProcessedIndexBufferType::kGuestDMA:
      index_buffer_out.buffer = shared_memory_ ? shared_memory_->GetBuffer() : nullptr;
      index_buffer_out.offset = primitive_processing_result.guest_index_base;
      if (!request_guest_index_range(index_buffer_out.offset, index_buffer_out.index_count,
                                     index_buffer_out.index_type)) {
        REXGPU_ERROR("Metal: Failed to validate guest index buffer range");
        return false;
      }
      break;
    case PrimitiveProcessor::ProcessedIndexBufferType::kHostConverted:
      if (primitive_processor_) {
        index_buffer_out.buffer = primitive_processor_->GetConvertedIndexBuffer(
            primitive_processing_result.host_index_buffer_handle, index_buffer_out.offset);
      }
      break;
    case PrimitiveProcessor::ProcessedIndexBufferType::kHostBuiltinForAuto:
    case PrimitiveProcessor::ProcessedIndexBufferType::kHostBuiltinForDMA:
      if (primitive_processor_) {
        if (use_expansion_triangle_list_fallback) {
          index_buffer_out.buffer = primitive_processor_->GetExpansionTriangleListIndexBuffer();
          index_buffer_out.offset = 0;
          index_buffer_out.index_type = MTL::IndexTypeUInt32;
        } else {
          index_buffer_out.buffer = primitive_processor_->GetBuiltinIndexBuffer();
          index_buffer_out.offset = primitive_processing_result.host_index_buffer_handle;
        }
      }
      break;
    default:
      REXGPU_ERROR("Metal: Unsupported index buffer type {}",
                   u32(primitive_processing_result.index_buffer_type));
      return false;
  }
  if (!index_buffer_out.buffer) {
    REXGPU_ERROR("Metal: Index buffer is null");
    return false;
  }
  return true;
}

// ==========================================================================
// Guest draw path
// ==========================================================================

bool MetalCommandProcessor::EncodeDraw(
    Shader* vertex_shader, Shader* pixel_shader,
    const PrimitiveProcessor::ProcessingResult& primitive_processing_result,
    bool primitive_polygonal, bool memexport_used, u32 normalized_color_mask,
    const xenos::RegisterFile& regs) {
  REX_PROFILE_SCOPE("gpu");
  REX_ASSERT(vertex_shader);
  auto* metal_vertex_shader = static_cast<MetalShader*>(vertex_shader);
  auto* metal_pixel_shader = static_cast<MetalShader*>(pixel_shader);

  Shader::HostVertexShaderType host_vertex_shader_type =
      primitive_processing_result.host_vertex_shader_type;

  u32 ps_param_gen_pos = UINT32_MAX;
  u32 interpolator_mask = 0;
  if (metal_pixel_shader) {
    interpolator_mask = metal_vertex_shader->GetWritesInterpolators() &
                        metal_pixel_shader->GetInterpolatorInputMask(
                            regs.Get<xenos::reg::SQ_PROGRAM_CNTL>(),
                            regs.Get<xenos::reg::SQ_CONTEXT_MISC>(), ps_param_gen_pos);
  }

  auto normalized_depth_control = draw_state::GetNormalizedDepthControl(GetXenosSettings(), regs);

  SPIRVShaderTranslator::Modification vertex_shader_modification =
      GetCurrentSpirvVertexShaderModification(*metal_vertex_shader, host_vertex_shader_type,
                                              interpolator_mask);
  SPIRVShaderTranslator::Modification pixel_shader_modification =
      metal_pixel_shader ? GetCurrentSpirvPixelShaderModification(
                               *metal_pixel_shader, interpolator_mask, ps_param_gen_pos,
                               normalized_depth_control, normalized_color_mask)
                         : SPIRVShaderTranslator::Modification(0);

  const bool tessellated = primitive_processing_result.IsTessellated();

  // A counted draw needs the guest's own shaders. The placeholder has no pixel
  // kills or alpha test and overcounts, and a skipped draw counts nothing.
  const bool exact_shaders_required = zpd_mode_ != ZPDMode::kFake && !zpd_force_fake_fallback_ &&
                                      zpd_current_report_.handle != kInvalidReportHandle;

  ShaderCompileStatus compile_status = ShaderCompileStatus::kReady;
  ShaderCompileStatus pixel_status = ShaderCompileStatus::kReady;
  MetalShader::MetalTranslation* pixel_translation = nullptr;
  if (metal_pixel_shader) {
    pixel_translation = static_cast<MetalShader::MetalTranslation*>(GetOrCreateHostTranslation(
        *metal_pixel_shader, pixel_shader_modification.value,
        !exact_shaders_required &&
            (!tessellated || GetXenosSettings().async_shader_skip_draws.Get()),
        &pixel_status));
    if (pixel_status == ShaderCompileStatus::kFailed) {
      return false;
    }
  }

  // The guest vertex shader of a tessellated draw is its domain shader, the
  // post-tessellation vertex function of a patch pipeline.
  MTL::RenderPipelineState* pipeline = nullptr;
  bool bound_placeholder = false;
  if (tessellated) {
    auto* domain_translation =
        static_cast<MetalShader::MetalTranslation*>(GetOrCreateHostTranslation(
            *metal_vertex_shader, vertex_shader_modification.value,
            !exact_shaders_required && GetXenosSettings().async_shader_skip_draws.Get(),
            &compile_status));
    if (compile_status == ShaderCompileStatus::kPending) {
      LogShaderCompilePending(domain_translation, "domain");
      return true;
    }
    if (compile_status != ShaderCompileStatus::kReady) {
      return false;
    }
    // Nothing stands in for the pixel shader of a patch pipeline.
    if (pixel_status != ShaderCompileStatus::kReady) {
      LogShaderCompilePending(pixel_translation, "pixel");
      return true;
    }
    PipelineCompileStatus tess_pipeline_status = PipelineCompileStatus::kReady;
    pipeline = GetOrCreatePatchTessellationPipelineState(domain_translation, pixel_translation,
                                                         host_vertex_shader_type, regs,
                                                         &tess_pipeline_status);
    if (!pipeline && exact_shaders_required &&
        tess_pipeline_status == PipelineCompileStatus::kPending) {
      AwaitPendingPipeline();
      pipeline = GetOrCreatePatchTessellationPipelineState(domain_translation, pixel_translation,
                                                           host_vertex_shader_type, regs,
                                                           &tess_pipeline_status);
    }
    if (!pipeline) {
      if (tess_pipeline_status == PipelineCompileStatus::kPending) {
        LogPipelineCompilePending(domain_translation, pixel_translation);
        return true;
      }
      return false;
    }
  } else {
    auto* vertex_translation =
        static_cast<MetalShader::MetalTranslation*>(GetOrCreateHostTranslation(
            *metal_vertex_shader, vertex_shader_modification.value,
            !exact_shaders_required && GetXenosSettings().async_shader_skip_draws.Get(),
            &compile_status));
    // Nothing can stand in for the vertex shader, so its draws wait.
    if (compile_status == ShaderCompileStatus::kPending) {
      LogShaderCompilePending(vertex_translation, "vertex");
      return true;
    }
    if (compile_status != ShaderCompileStatus::kReady) {
      return false;
    }
    PipelineCompileStatus pipeline_compile_status = PipelineCompileStatus::kReady;
    if (pixel_status == ShaderCompileStatus::kReady) {
      pipeline = GetOrCreatePipelineState(vertex_translation, pixel_translation, regs,
                                          &pipeline_compile_status);
      if (!pipeline && exact_shaders_required &&
          pipeline_compile_status == PipelineCompileStatus::kPending) {
        AwaitPendingPipeline();
        pipeline = GetOrCreatePipelineState(vertex_translation, pixel_translation, regs,
                                            &pipeline_compile_status);
      }
    }
    if (!pipeline && !exact_shaders_required &&
        (pixel_status != ShaderCompileStatus::kReady ||
         pipeline_compile_status == PipelineCompileStatus::kPending)) {
      pipeline = GetOrCreatePlaceholderPipelineState(vertex_translation, regs);
      bound_placeholder = pipeline != nullptr;
      if (bound_placeholder) {
        LogPlaceholderDraw(vertex_translation, pixel_translation);
      }
    }
    if (!pipeline) {
      if (pipeline_compile_status == PipelineCompileStatus::kPending ||
          pixel_status != ShaderCompileStatus::kReady) {
        LogPipelineCompilePending(vertex_translation, pixel_translation);
        return true;
      }
      return false;
    }
  }
  // The placeholder has no fragment function, so the pixel stage's resources
  // must not be bound to it.
  MetalShader* bind_pixel_shader = bound_placeholder ? nullptr : metal_pixel_shader;

  // A placeholder samples none of the pixel shader's textures, and their
  // binding list may still be being filled.
  u32 used_texture_mask = metal_vertex_shader->GetUsedTextureMaskAfterTranslation();
  if (bind_pixel_shader) {
    used_texture_mask |= bind_pixel_shader->GetUsedTextureMaskAfterTranslation();
  }
  if (!PrepareDrawTextures(used_texture_mask, regs)) {
    return true;
  }

  if (!RequestDrawSharedMemoryRanges(*metal_vertex_shader, regs)) {
    return false;
  }

  draw_state::HostViewport viewport_info;
  ComputeDrawViewportInfo(regs, metal_pixel_shader, normalized_depth_control, viewport_info);
  ApplyViewportAndScissor(regs, viewport_info);

  if (bound_pipeline_state_ != pipeline) {
    current_render_encoder_->setRenderPipelineState(pipeline);
    bound_pipeline_state_ = pipeline;
  }
  ApplyRasterizerState(primitive_polygonal);
  ApplyDepthStencilState(primitive_polygonal, normalized_depth_control);

  UpdateSpirvSystemConstantValues(primitive_processing_result, primitive_polygonal,
                                  primitive_processing_result.line_loop_closing_index,
                                  primitive_processing_result.host_shader_index_endian,
                                  viewport_info, used_texture_mask, normalized_depth_control,
                                  normalized_color_mask);

  float blend_constants[] = {
      regs.Get<float>(std::to_underlying(xenos::Register::RB_BLEND_RED)),
      regs.Get<float>(std::to_underlying(xenos::Register::RB_BLEND_GREEN)),
      regs.Get<float>(std::to_underlying(xenos::Register::RB_BLEND_BLUE)),
      regs.Get<float>(std::to_underlying(xenos::Register::RB_BLEND_ALPHA)),
  };
  if (!ff_blend_factor_valid_ ||
      std::memcmp(ff_blend_factor_, blend_constants, sizeof(float) * 4) != 0) {
    std::memcpy(ff_blend_factor_, blend_constants, sizeof(float) * 4);
    ff_blend_factor_valid_ = true;
    current_render_encoder_->setBlendColor(blend_constants[0], blend_constants[1],
                                           blend_constants[2], blend_constants[3]);
  }

  UpdateGuestConstantCaches(metal_vertex_shader, metal_pixel_shader, regs);
  MetalArgumentBinder::Constants constants;
  constants.system = {&spirv_system_constants_, u32(sizeof(spirv_system_constants_))};
  // The uniform block is declared as float_count vec4s (256 with
  // float_dynamic_addressing), so nothing past that is addressable.
  auto declared_float_bytes = [](const Shader* shader) -> u32 {
    if (!shader) {
      return 0;
    }
    return std::min(u32(shader->GetConstantRegisterMap().float_count) * 16u, u32(kCbvSizeBytes));
  };
  constants.float_vertex = {cached_float_constants_vertex_.data(),
                            declared_float_bytes(metal_vertex_shader)};
  // The placeholder binds no pixel stage, so it declares no float constants.
  constants.float_pixel = {cached_float_constants_pixel_.data(),
                           declared_float_bytes(bind_pixel_shader)};
  constants.bool_loop = {cached_bool_loop_constants_.data(), u32(kBoolLoopConstantsSize)};
  constants.fetch = {cached_fetch_constants_.data(), u32(kFetchConstantsSize)};
  if (!argument_binder_.Bind(current_render_encoder_, metal_vertex_shader, bind_pixel_shader,
                             constants, memexport_used)) {
    return false;
  }

  DrawIndexBuffer draw_index_buffer;
  if (!ResolveDrawIndexBuffer(primitive_processing_result, host_vertex_shader_type, tessellated,
                              draw_index_buffer)) {
    return false;
  }

  // Resume a ZPD segment waiting on a render encoder so this draw is counted.
  OpenQuerySegment(false);

  if (tessellated) {
    NativeTessellationDraw tessellation;
    if (!PrepareNativeTessellationDraw(primitive_processing_result, draw_index_buffer, regs,
                                       tessellation)) {
      return false;
    }
    if (tessellation.patch_count) {
      current_render_encoder_->setVertexBuffer(tessellation.control_point_buffer,
                                               tessellation.control_point_offset,
                                               kTessellationControlPointBufferIndex);
      current_render_encoder_->setTessellationFactorBuffer(tessellation.factor_buffer,
                                                           tessellation.factor_offset, 0);
      current_render_encoder_->drawPatches(tessellation.control_points_per_patch, 0,
                                           tessellation.patch_count, nullptr, 0, 1, 0);
    }
  } else if (draw_index_buffer.indexed) {
    UseRenderEncoderResource(draw_index_buffer.buffer, MTL::ResourceUsageRead);
    current_render_encoder_->drawIndexedPrimitives(
        draw_index_buffer.primitive_type, NS::UInteger(draw_index_buffer.index_count),
        draw_index_buffer.index_type, draw_index_buffer.buffer,
        NS::UInteger(draw_index_buffer.offset));
  } else {
    current_render_encoder_->drawPrimitives(draw_index_buffer.primitive_type, NS::UInteger(0),
                                            NS::UInteger(draw_index_buffer.index_count));
  }

  if (memexport_used) {
    NoteMemexportRangesWritten();
  }

  ++current_draw_index_;
  return true;
}

bool MetalCommandProcessor::PrepareNativeTessellationDraw(
    const PrimitiveProcessor::ProcessingResult& primitive_processing_result,
    const DrawIndexBuffer& draw_index_buffer, const xenos::RegisterFile& regs,
    NativeTessellationDraw& draw_out) {
  draw_out = {};
  using HostVertexShaderType = Shader::HostVertexShaderType;
  const HostVertexShaderType host_vertex_shader_type =
      primitive_processing_result.host_vertex_shader_type;
  const bool is_quad = host_vertex_shader_type == HostVertexShaderType::kQuadDomainCPIndexed ||
                       host_vertex_shader_type == HostVertexShaderType::kQuadDomainPatchIndexed;
  const bool is_control_point_indexed =
      host_vertex_shader_type == HostVertexShaderType::kTriangleDomainCPIndexed ||
      host_vertex_shader_type == HostVertexShaderType::kQuadDomainCPIndexed;
  const bool is_adaptive =
      primitive_processing_result.tessellation_mode == xenos::TessellationMode::kAdaptive;
  const u32 edge_count = is_quad ? 4 : 3;
  const u32 control_points_per_patch = is_control_point_indexed ? edge_count : 1;
  // An adaptive draw's index data holds the edge factors of its patches, one
  // float for each edge, and its patches are indexed by their number.
  const u32 elements_per_patch = is_adaptive ? edge_count : control_points_per_patch;
  const u32 patch_count = draw_index_buffer.index_count / elements_per_patch;
  if (!patch_count) {
    return true;
  }

  const u8* source = nullptr;
  if (draw_index_buffer.indexed) {
    source = draw_index_buffer.buffer ? static_cast<const u8*>(draw_index_buffer.buffer->contents())
                                      : nullptr;
    if (source) {
      source += draw_index_buffer.offset;
    }
  }
  if ((draw_index_buffer.indexed || is_adaptive) && !source) {
    static bool unreadable_logged = false;
    if (!unreadable_logged) {
      unreadable_logged = true;
      REXGPU_ERROR("Metal: the index data of a tessellated draw is not readable by the CPU");
    }
    return false;
  }

  const u32 control_point_count =
      is_adaptive ? patch_count : patch_count * control_points_per_patch;
  // MTLTriangleTessellationFactorsHalf and MTLQuadTessellationFactorsHalf.
  const u32 factors_per_patch = is_quad ? 6 : 4;
  const u32 factor_patch_count = is_adaptive ? patch_count : 1;
  if (!AcquireSpirvArgumentBufferSlice(control_point_count * u32(sizeof(float)), sizeof(float),
                                       &draw_out.control_point_buffer,
                                       &draw_out.control_point_offset) ||
      !AcquireSpirvArgumentBufferSlice(factor_patch_count * factors_per_patch * u32(sizeof(u16)),
                                       sizeof(u16), &draw_out.factor_buffer,
                                       &draw_out.factor_offset)) {
    REXGPU_ERROR("Metal: out of buffer space for the tessellation of {} patches", patch_count);
    return false;
  }
  auto* control_points = reinterpret_cast<float*>(
      static_cast<u8*>(draw_out.control_point_buffer->contents()) + draw_out.control_point_offset);
  auto* factors = reinterpret_cast<u16*>(static_cast<u8*>(draw_out.factor_buffer->contents()) +
                                         draw_out.factor_offset);

  const xenos::Endian endian = primitive_processing_result.host_shader_index_endian;
  const u32 index_offset = regs.Get<xenos::reg::VGT_INDX_OFFSET>().indx_offset;
  const u32 min_index = regs.Get<xenos::reg::VGT_MIN_VTX_INDX>().min_indx;
  const u32 max_index = regs.Get<xenos::reg::VGT_MAX_VTX_INDX>().max_indx;
  auto clamp_index = [&](u32 index) {
    return float(std::clamp((index + index_offset) & 0xFFFFFFu, min_index, max_index));
  };
  // Xenos tessellation levels are one less than the factors.
  const float factor_min =
      regs.Get<float>(std::to_underlying(xenos::Register::VGT_HOS_MIN_TESS_LEVEL)) + 1.0f;
  const float factor_max =
      std::min(regs.Get<float>(std::to_underlying(xenos::Register::VGT_HOS_MAX_TESS_LEVEL)) + 1.0f,
               float(max_tessellation_factor_));

  if (!is_adaptive) {
    for (u32 i = 0; i < control_point_count; ++i) {
      u32 raw_index = i;
      if (source) {
        if (draw_index_buffer.index_type == MTL::IndexTypeUInt16) {
          u16 index_16;
          std::memcpy(&index_16, source + size_t(i) * sizeof(u16), sizeof(index_16));
          raw_index = index_16;
        } else {
          std::memcpy(&raw_index, source + size_t(i) * sizeof(u32), sizeof(raw_index));
        }
      }
      control_points[i] = clamp_index(SwapGuestIndex(raw_index, endian));
    }
    // Discrete and continuous draws take one factor for every edge and the
    // inside of every patch.
    const u16 factor = FloatToIeeeHalf(factor_max);
    for (u32 i = 0; i < factors_per_patch; ++i) {
      factors[i] = factor;
    }
  } else {
    for (u32 patch = 0; patch < patch_count; ++patch) {
      control_points[patch] = clamp_index(patch);
      float guest_factors[4];
      for (u32 edge = 0; edge < edge_count; ++edge) {
        u32 bits;
        std::memcpy(&bits, source + (size_t(patch) * edge_count + edge) * sizeof(u32),
                    sizeof(bits));
        // fmax and fmin take a NaN to the bound, as Metal's clamp does.
        guest_factors[edge] = std::fmin(
            std::fmax(std::bit_cast<float>(SwapGuestIndex(bits, endian)) + 1.0f, factor_min),
            factor_max);
      }
      u16* patch_factors = factors + size_t(patch) * factors_per_patch;
      if (is_quad) {
        // As the adaptive quad hull shader orders them.
        const float edges[4] = {guest_factors[3], guest_factors[0], guest_factors[1],
                                guest_factors[2]};
        for (u32 edge = 0; edge < 4; ++edge) {
          patch_factors[edge] = FloatToIeeeHalf(edges[edge]);
        }
        patch_factors[4] = FloatToIeeeHalf(std::min(edges[1], edges[3]));
        patch_factors[5] = FloatToIeeeHalf(std::min(edges[0], edges[2]));
      } else {
        // As the adaptive triangle hull shader orders them.
        const float edges[3] = {guest_factors[1], guest_factors[2], guest_factors[0]};
        for (u32 edge = 0; edge < 3; ++edge) {
          patch_factors[edge] = FloatToIeeeHalf(edges[edge]);
        }
        patch_factors[3] = FloatToIeeeHalf(std::min({edges[0], edges[1], edges[2]}));
      }
    }
  }

  draw_out.patch_count = patch_count;
  draw_out.control_points_per_patch = control_points_per_patch;
  return true;
}

bool MetalCommandProcessor::IssueCopy() {
  REX_PROFILE_SCOPE("gpu");
  // Finish any in-flight rendering so render target contents are visible to
  // resolve logic.
  EndRenderEncoder();
  MTL::CommandBuffer* copy_command_buffer = EnsureCommandBuffer();
  if (!copy_command_buffer) {
    REXGPU_ERROR("MetalCommandProcessor::IssueCopy: failed to get command buffer");
    return false;
  }

  if (!render_target_cache_) {
    REXGPU_WARN("MetalCommandProcessor::IssueCopy - No render target cache");
    return true;
  }

  u32 written_address = 0;
  u32 written_length = 0;

  if (!render_target_cache_->Resolve(*memory_, written_address, written_length,
                                     copy_command_buffer)) {
    REXGPU_ERROR("MetalCommandProcessor::IssueCopy - Resolve failed");
    return false;
  }

  if (!written_length) {
    // Keep the submission open for no-op copies and let primary-buffer end,
    // swap, or explicit sync points choose the commit boundary.
    return true;
  }

  // Track this region so a later draw sampling it as a texture is split off the
  // command buffer that wrote it.
  MarkResolvedMemory(written_address, written_length);
  // The resolve overwrote any export output here, so no fence need await it.
  ClearMemexportPages(written_address, written_length);

  // Keep copy-only resolve bursts open so multiple resolves can be coalesced,
  // but commit draw-containing submissions so subsequent work observes the
  // resolved guest memory immediately.
  if (current_draw_index_ == 0) {
    copy_resolve_writes_pending_ = true;
    return true;
  }

  copy_command_buffer->commit();
  copy_command_buffer->release();
  current_command_buffer_ = nullptr;
  current_draw_index_ = 0;
  copy_resolve_writes_pending_ = false;

  return true;
}

void MetalCommandProcessor::OnGammaRamp256EntryTableValueWritten() {
  gamma_ramp_256_entry_table_up_to_date_ = false;
}

void MetalCommandProcessor::OnGammaRampPWLValueWritten() {
  gamma_ramp_pwl_up_to_date_ = false;
}

bool MetalCommandProcessor::InitializeGuestOutput() {
  apply_gamma_table_pipeline_ = CreateComputePipelineFromEmbeddedLibrary(
      device_, apply_gamma_table_cs_metallib, sizeof(apply_gamma_table_cs_metallib),
      "apply_gamma_table");
  apply_gamma_pwl_pipeline_ = CreateComputePipelineFromEmbeddedLibrary(
      device_, apply_gamma_pwl_cs_metallib, sizeof(apply_gamma_pwl_cs_metallib), "apply_gamma_pwl");
  if (!apply_gamma_table_pipeline_ || !apply_gamma_pwl_pipeline_) {
    return false;
  }

  // Both ramps share one buffer that the GPU copies new values into, so a ramp the guest
  // rewrites mid-frame never changes under a guest output write still in flight.
  gamma_ramp_buffer_ = device_->newBuffer(kGammaRampTableBytes + kGammaRampPWLBytes,
                                          MTL::ResourceStorageModePrivate);
  if (!gamma_ramp_buffer_) {
    REXGPU_ERROR("Metal: failed to create the gamma ramp buffer");
    return false;
  }
  gamma_ramp_buffer_->setLabel(NS::String::string("Gamma ramp", NS::UTF8StringEncoding));
  // DC_LUT_30_COLOR is 10:10:10 with blue in the low bits, and each PWL entry is a base and a
  // delta in 16 bits each.
  MTL::TextureDescriptor* table_descriptor = MTL::TextureDescriptor::textureBufferDescriptor(
      MTL::PixelFormatRGB10A2Unorm, 256, MTL::ResourceStorageModePrivate,
      MTL::TextureUsageShaderRead);
  gamma_ramp_table_texture_ =
      gamma_ramp_buffer_->newTexture(table_descriptor, 0, kGammaRampTableBytes);
  MTL::TextureDescriptor* pwl_descriptor = MTL::TextureDescriptor::textureBufferDescriptor(
      MTL::PixelFormatRG16Uint, 128 * 3, MTL::ResourceStorageModePrivate,
      MTL::TextureUsageShaderRead);
  gamma_ramp_pwl_texture_ =
      gamma_ramp_buffer_->newTexture(pwl_descriptor, kGammaRampTableBytes, kGammaRampPWLBytes);
  if (!gamma_ramp_table_texture_ || !gamma_ramp_pwl_texture_) {
    REXGPU_ERROR("Metal: failed to create the gamma ramp texture buffers");
    return false;
  }
  return true;
}

void MetalCommandProcessor::ShutdownGuestOutput() {
  auto release = [](auto*& object) {
    if (object) {
      object->release();
      object = nullptr;
    }
  };
  release(gamma_ramp_pwl_texture_);
  release(gamma_ramp_table_texture_);
  release(gamma_ramp_buffer_);
  release(apply_gamma_pwl_pipeline_);
  release(apply_gamma_table_pipeline_);
}

bool MetalCommandProcessor::WriteGuestOutput(MTL::Texture* source, MTL::Texture* dest, u32 width,
                                             u32 height, bool use_pwl_gamma_ramp) {
  MTL::ComputePipelineState* pipeline =
      use_pwl_gamma_ramp ? apply_gamma_pwl_pipeline_ : apply_gamma_table_pipeline_;
  MTL::Texture* ramp = use_pwl_gamma_ramp ? gamma_ramp_pwl_texture_ : gamma_ramp_table_texture_;
  if (!pipeline || !ramp || !dest) {
    return false;
  }
  width = std::min({width, u32(source->width()), u32(dest->width())});
  height = std::min({height, u32(source->height()), u32(dest->height())});
  if (!width || !height) {
    return false;
  }

  // The shader reads a 2D texture, so an array source is viewed as its first slice. The view is
  // made from the parent with the swizzle of the source, which doesn't depend on how Metal
  // stacks the swizzles of views. The resolve that wrote the front buffer has applied the red and
  // blue swap of the copy already.
  MTL::Texture* view = nullptr;
  if (source->textureType() != MTL::TextureType2D) {
    MTL::Texture* parent = source->parentTexture();
    view = (parent ? parent : source)
               ->newTextureView(source->pixelFormat(), MTL::TextureType2D,
                                NS::Range::Make(parent ? source->parentRelativeLevel() : 0, 1),
                                NS::Range::Make(parent ? source->parentRelativeSlice() : 0, 1),
                                source->swizzle());
    if (!view) {
      REXGPU_ERROR("Metal: failed to create a view of the {}x{} swap texture", width, height);
      return false;
    }
    source = view;
  }

  NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
  MTL::CommandBuffer* command_buffer = command_queue_->commandBuffer();
  if (!command_buffer) {
    pool->release();
    if (view) {
      view->release();
    }
    return false;
  }
  command_buffer->setLabel(NS::String::string("Guest output", NS::UTF8StringEncoding));

  if (!gamma_ramp_256_entry_table_up_to_date_ || !gamma_ramp_pwl_up_to_date_) {
    MTL::Buffer* upload = device_->newBuffer(kGammaRampTableBytes + kGammaRampPWLBytes,
                                             MTL::ResourceStorageModeShared);
    if (upload) {
      std::memcpy(upload->contents(), gamma_ramp_256_entry_table(), kGammaRampTableBytes);
      std::memcpy(static_cast<u8*>(upload->contents()) + kGammaRampTableBytes, GetGammaRampPWLRGB(),
                  kGammaRampPWLBytes);
      MTL::BlitCommandEncoder* blit = command_buffer->blitCommandEncoder();
      blit->copyFromBuffer(upload, 0, gamma_ramp_buffer_, 0,
                           kGammaRampTableBytes + kGammaRampPWLBytes);
      blit->endEncoding();
      // The command buffer retains the upload until the copy is done.
      upload->release();
      gamma_ramp_256_entry_table_up_to_date_ = true;
      gamma_ramp_pwl_up_to_date_ = true;
    } else {
      REXGPU_WARN("Metal: failed to create a gamma ramp upload buffer");
    }
  }

  // MSL rounds the uint2 and uint of the constants up to the alignment of the uint2.
  struct ApplyGammaConstants {
    u32 width;
    u32 height;
    u32 color_space;
    u32 padding;
  } constants = {width, height, swap_color_space_, 0};
  MTL::ComputeCommandEncoder* encoder = command_buffer->computeCommandEncoder();
  encoder->setComputePipelineState(pipeline);
  encoder->setBytes(&constants, sizeof(constants), 0);
  encoder->setTexture(ramp, 0);
  encoder->setTexture(source, 1);
  encoder->setTexture(dest, 2);
  encoder->dispatchThreads(MTL::Size::Make(width, height, 1), MTL::Size::Make(16, 8, 1));
  encoder->endEncoding();
  command_buffer->commit();
  pool->release();
  if (view) {
    view->release();
  }
  return true;
}

void MetalCommandProcessor::WriteRegister(u32 index, u32 value) {
  CommandProcessor::WriteRegister(index, value);

  if (index >= std::to_underlying(xenos::Register::SHADER_CONSTANT_000_X) &&
      index <= std::to_underlying(xenos::Register::SHADER_CONSTANT_511_W)) {
    const u32 float_constant_index =
        (index - std::to_underlying(xenos::Register::SHADER_CONSTANT_000_X)) >> 2;
    const u32 stage_constant_index = float_constant_index & 0xFF;
    const u32 map_index = stage_constant_index >> 6;
    const u64 map_bit = u64(1) << (stage_constant_index & 63);
    if (float_constant_index >= 256) {
      if (current_float_constant_map_pixel_[map_index] & map_bit) {
        float_constants_dirty_pixel_ = true;
      }
    } else {
      if (current_float_constant_map_vertex_[map_index] & map_bit) {
        float_constants_dirty_vertex_ = true;
      }
    }
  } else if (index >= std::to_underlying(xenos::Register::SHADER_CONSTANT_BOOL_000_031) &&
             index <= std::to_underlying(xenos::Register::SHADER_CONSTANT_LOOP_31)) {
    bool_loop_constants_dirty_ = true;
  } else if (index >= std::to_underlying(xenos::Register::SHADER_CONSTANT_FETCH_00_0) &&
             index <= std::to_underlying(xenos::Register::SHADER_CONSTANT_FETCH_31_5)) {
    fetch_constants_dirty_ = true;
    if (texture_cache_) {
      texture_cache_->TextureFetchConstantWritten(
          (index - std::to_underlying(xenos::Register::SHADER_CONSTANT_FETCH_00_0)) / 6);
    }
  }
}

MTL::CommandBuffer* MetalCommandProcessor::EnsureCommandBuffer() {
  REX_PROFILE_SCOPE("gpu");
  ProcessCompletedSubmissions();
  if (current_command_buffer_) {
    return current_command_buffer_;
  }
  if (!command_queue_) {
    REXGPU_ERROR("EnsureCommandBuffer: no command queue");
    return nullptr;
  }

  EnsureCommandBufferAutoreleasePool();

  // Note: commandBuffer() returns an autoreleased object, we must retain it.
  {
    REX_PROFILE_SCOPE("MetalCommandProcessor::QueueCommandBuffer");
    current_command_buffer_ = command_queue_->commandBuffer();
  }
  if (!current_command_buffer_) {
    REXGPU_ERROR("EnsureCommandBuffer: failed to create command buffer");
    DrainCommandBufferAutoreleasePool();
    return nullptr;
  }
  current_command_buffer_->retain();
  current_command_buffer_->setLabel(
      NS::String::string("XeniaCommandBuffer", NS::UTF8StringEncoding));

  ++submission_current_;
  ++command_buffer_kind_counts_[size_t(next_submission_kind_)];
  next_submission_kind_ = CommandBufferKind::kSubmissionOther;
  AddGpuTimeHandler(current_command_buffer_);
  pending_completion_handlers_.fetch_add(1, std::memory_order_relaxed);
  current_command_buffer_->addCompletedHandler(
      [this]([[maybe_unused]] MTL::CommandBuffer* command_buffer) {
        std::lock_guard<std::mutex> lock(completion_mutex_);
        completed_command_buffers_.fetch_add(1, std::memory_order_release);
        pending_completion_handlers_.fetch_sub(1, std::memory_order_release);
        // Notify under the lock: a waiter that evaluated the predicate before
        // the increment would otherwise miss the wakeup, and
        // WaitForPendingCompletionHandlers can see the counter reach zero and
        // let the object be destroyed out from under notify_all().
        completion_cond_.notify_all();
      });

  if (primitive_processor_) {
    primitive_processor_->BeginSubmission();
  }
  if (texture_cache_) {
    texture_cache_->BeginSubmission(submission_current_);
  }
  if (primitive_processor_ && !frame_open_) {
    primitive_processor_->BeginFrame();
    if (render_target_cache_) {
      render_target_cache_->BeginFrame();
      render_target_cache_->AdvanceRenderTargetUseFrame();
    }
    if (texture_cache_) {
      texture_cache_->BeginFrame();
    }
    frame_open_ = true;
  }

  return current_command_buffer_;
}

void MetalCommandProcessor::ProcessCompletedSubmissions() {
  const u64 completed = completed_command_buffers_.load(std::memory_order_relaxed);
  while (!closed_frames_.empty() && closed_frames_.front().last_submission <= completed) {
    frame_completed_ = closed_frames_.front().frame;
    closed_frames_.pop_front();
  }
  if (completed <= submission_completed_processed_) {
    return;
  }
  submission_completed_processed_ = completed;
  if (primitive_processor_) {
    primitive_processor_->CompletedSubmissionUpdated();
  }
  if (texture_cache_) {
    texture_cache_->CompletedSubmissionUpdated(completed);
  }
}

void MetalCommandProcessor::EnsureCommandBufferAutoreleasePool() {
  if (command_buffer_autorelease_pool_) {
    return;
  }
  command_buffer_autorelease_pool_ = NS::AutoreleasePool::alloc()->init();
}

void MetalCommandProcessor::DrainCommandBufferAutoreleasePool() {
  if (!command_buffer_autorelease_pool_) {
    return;
  }
  command_buffer_autorelease_pool_->release();
  command_buffer_autorelease_pool_ = nullptr;
}

void MetalCommandProcessor::ResetRenderEncoderStateCache() {
  bound_pipeline_state_ = nullptr;
  viewport_valid_ = false;
  scissor_valid_ = false;
  rasterizer_state_valid_ = false;
  depth_stencil_state_ = nullptr;
  stencil_reference_valid_ = false;
  stencil_reference_ = 0;
  ff_blend_factor_valid_ = false;
  ResetRenderEncoderResourceUsage();
}

void MetalCommandProcessor::InvalidateRenderEncoderStateAfterDrawPassTransfers(
    MetalRenderTargetCache::DrawPassTransferEncoderMutationMask mutations) {
  if (!mutations) {
    return;
  }
  using RTC = MetalRenderTargetCache;
  if (mutations & RTC::kDrawPassTransferEncoderMutationPipeline) {
    bound_pipeline_state_ = nullptr;
  }
  if (mutations & RTC::kDrawPassTransferEncoderMutationDepthStencil) {
    depth_stencil_state_ = nullptr;
  }
  if (mutations & RTC::kDrawPassTransferEncoderMutationStencilReference) {
    stencil_reference_valid_ = false;
  }
  if (mutations & RTC::kDrawPassTransferEncoderMutationViewport) {
    viewport_valid_ = false;
  }
  if (mutations & RTC::kDrawPassTransferEncoderMutationScissor) {
    scissor_valid_ = false;
  }
  if (mutations & RTC::kDrawPassTransferEncoderMutationRasterizer) {
    rasterizer_state_valid_ = false;
  }
  // The binder binds its buffers again on every draw, so the buffer and texture
  // slots the transfers used need nothing more.
}

void MetalCommandProcessor::EndRenderEncoder() {
  REX_PROFILE_SCOPE("gpu");
  if (!current_render_encoder_) {
    render_encoder_has_zpd_visibility_ = false;
    return;
  }
  // Visibility results are scoped to the render encoder and an offset can't be
  // selected again after it ends, so the segment closes here. The logical
  // report stays open and resumes on the next encoder.
  if (zpd_mode_ != ZPDMode::kFake) {
    CloseQuerySegment();
  }
  current_render_encoder_->endEncoding();
  current_render_encoder_->release();
  current_render_encoder_ = nullptr;
  current_render_pass_descriptor_ = nullptr;
  render_encoder_has_zpd_visibility_ = false;
  ResetRenderEncoderStateCache();
}

void MetalCommandProcessor::ResetRenderEncoderResourceUsage() {
  render_encoder_resource_usage_.clear();
}

void MetalCommandProcessor::UseRenderEncoderResource(MTL::Resource* resource,
                                                     MTL::ResourceUsage usage) {
  if (!current_render_encoder_ || !resource) {
    return;
  }
  // No useHeap: tracking on a tracked heap is heap-granular, so declaring the
  // heap would make this encoder depend on every write to anything in it.
  u32 usage_bits = static_cast<u32>(usage);
  auto it = render_encoder_resource_usage_.find(resource);
  if (it != render_encoder_resource_usage_.end()) {
    if ((it->second & usage_bits) == usage_bits) {
      return;
    }
    it->second |= usage_bits;
  } else {
    render_encoder_resource_usage_.emplace(resource, usage_bits);
  }
  current_render_encoder_->useResource(resource, usage);
}

void MetalCommandProcessor::BeginCommandBuffer() {
  REX_PROFILE_SCOPE("gpu");
  if (!EnsureCommandBuffer()) {
    return;
  }

  // The visibility result buffer has to be on the descriptor before the encoder
  // is created, so a segment waiting to open needs the pool allocated now.
  const bool zpd_segment_pending = zpd_mode_ != ZPDMode::kFake &&
                                   zpd_current_report_.handle != kInvalidReportHandle &&
                                   active_segment_.segment_pending_begin;
  if (zpd_segment_pending) {
    EnsureQueryResources();
  }

  if (!current_render_encoder_ && !render_encoder_resource_usage_.empty()) {
    ResetRenderEncoderResourceUsage();
  }

  // An encoder created before the pool existed can never host a query, so
  // restart it rather than leave the segment pending indefinitely.
  if (current_render_encoder_ && zpd_segment_pending && IsQueryPoolReady() &&
      !render_encoder_has_zpd_visibility_) {
    EndRenderEncoder();
  }

  // Obtain the render pass descriptor. Prefer the one provided by
  // MetalRenderTargetCache (host render-target path), falling back to the
  // legacy descriptor if needed.
  MTL::RenderPassDescriptor* pass_descriptor = render_pass_descriptor_;
  if (render_target_cache_) {
    if (MTL::RenderPassDescriptor* cache_desc =
            render_target_cache_->GetRenderPassDescriptor(1, !current_render_encoder_)) {
      pass_descriptor = cache_desc;
    }
  }
  if (!pass_descriptor) {
    REXGPU_ERROR("BeginCommandBuffer: No render pass descriptor available");
    return;
  }

  // Ownership transfers queued for this pass have to be encoded into it ahead
  // of the guest's draws. Resolve what it cannot take here, while no encoder
  // exists yet and the descriptor can still be rebuilt.
  if (render_target_cache_ && render_target_cache_->HasPendingDrawPassTransfers() &&
      !render_target_cache_->PreflightPendingDrawPassTransfers(pass_descriptor)) {
    if (!render_target_cache_->FlushPendingDrawPassTransfers()) {
      REXGPU_ERROR(
          "BeginCommandBuffer: failed to perform the queued render target "
          "ownership transfers");
    }
    if (MTL::RenderPassDescriptor* cache_desc =
            render_target_cache_->GetRenderPassDescriptor(1, !current_render_encoder_)) {
      pass_descriptor = cache_desc;
    }
  }

  // Only passes that host a query need the buffer. A segment pending later
  // restarts the encoder above to pick it up.
  if (zpd_segment_pending && IsQueryPoolReady()) {
    pass_descriptor->setVisibilityResultBuffer(zpd_visibility_pool_->visibility_buffer());
  } else {
    pass_descriptor->setVisibilityResultBuffer(nullptr);
  }

  // Detect Reverse-Z usage and update clear depth.
  if (register_file_) {
    auto depth_control = register_file_->Get<xenos::reg::RB_DEPTHCONTROL>();
    bool reverse_z =
        depth_control.z_enable && (depth_control.zfunc == xenos::CompareFunction::kGreater ||
                                   depth_control.zfunc == xenos::CompareFunction::kGreaterEqual);
    if (auto* da = pass_descriptor->depthAttachment()) {
      if (reverse_z) {
        da->setClearDepth(0.0);
      } else {
        da->setClearDepth(1.0);
      }
    }
  }

  // If the render pass configuration has changed since the current render
  // encoder was created (e.g. dummy RT0 -> real RTs, depth/stencil binding),
  // restart the render encoder with the updated descriptor.
  if (current_render_encoder_ && current_render_pass_descriptor_ != pass_descriptor) {
    EndRenderEncoder();
  }

  if (!current_render_encoder_) {
    // If some path cleared the encoder without going through EndRenderEncoder,
    // avoid leaking cached binding state into the new encoder.
    ResetRenderEncoderStateCache();
    // Note: renderCommandEncoder() returns an autoreleased object, we must
    // retain it.
    current_render_encoder_ = current_command_buffer_->renderCommandEncoder(pass_descriptor);
    if (!current_render_encoder_) {
      REXGPU_ERROR("Failed to create render command encoder");
      return;
    }
    current_render_encoder_->retain();
    ++render_passes_total_;
    current_render_encoder_->setLabel(
        NS::String::string("XeniaRenderEncoder", NS::UTF8StringEncoding));
    render_encoder_has_zpd_visibility_ =
        IsQueryPoolReady() &&
        (pass_descriptor->visibilityResultBuffer() == zpd_visibility_pool_->visibility_buffer());
    ff_blend_factor_valid_ = false;
    current_render_pass_descriptor_ = pass_descriptor;

    // Start the encoder off covering the whole bound render target rather than
    // a hard-coded 1280x720. Prefer color RT 0 from the MetalRenderTargetCache,
    // falling back to depth (depth-only passes) and then legacy
    // render_target_width_/height_ when needed. Every draw applies the guest's
    // own viewport and scissor over this before it runs.
    u32 rt_width = 1;
    u32 rt_height = 1;
    GetBoundRenderTargetSize(render_target_cache_.get(), render_target_width_,
                             render_target_height_, rt_width, rt_height);
    MTL::Viewport viewport = {
        0.0, 0.0, static_cast<double>(rt_width), static_cast<double>(rt_height), 0.0, 1.0};
    current_render_encoder_->setViewport(viewport);
    // Must not exceed the render pass dimensions.
    MTL::ScissorRect scissor = {0, 0, rt_width, rt_height};
    current_render_encoder_->setScissorRect(scissor);
  }

  if (render_target_cache_ && render_target_cache_->HasPendingDrawPassTransfers()) {
    // An occlusion query already counting on this encoder would count the
    // transfer draws too. Closing the segment makes the next draw reopen it on
    // a fresh pool slot, the only legal way to resume counting mid-encoder.
    CloseQuerySegment();
    MetalRenderTargetCache::DrawPassTransferEncoderMutationMask mutations =
        MetalRenderTargetCache::kDrawPassTransferEncoderMutationNone;
    bool transfers_encoded = render_target_cache_->EncodePendingDrawPassTransfers(
        current_render_encoder_, pass_descriptor, &mutations);
    InvalidateRenderEncoderStateAfterDrawPassTransfers(mutations);
    if (!transfers_encoded) {
      // Preflight passed, so this is a resource failure part way in. Drop the
      // pass and run the queue standalone: every attachment loaded DontCare is
      // one the transfers rewrite in full, so the flush restores it.
      static bool draw_pass_transfer_encode_failed_logged = false;
      if (!draw_pass_transfer_encode_failed_logged) {
        draw_pass_transfer_encode_failed_logged = true;
        REXGPU_ERROR(
            "BeginCommandBuffer: failed to encode the queued render target "
            "ownership transfers into the draw pass");
      }
      EndRenderEncoder();
      if (!render_target_cache_->FlushPendingDrawPassTransfers()) {
        REXGPU_ERROR(
            "BeginCommandBuffer: failed to perform the queued render target "
            "ownership transfers");
      }
      return;
    }
  }
}

bool MetalCommandProcessor::AcquireSpirvArgumentBufferSlice(u32 bytes, u32 alignment,
                                                            MTL::Buffer** buffer_out,
                                                            NS::UInteger* offset_out) {
  if (!buffer_out || !offset_out) {
    return false;
  }
  *buffer_out = nullptr;
  *offset_out = 0;
  if (!device_ || !current_command_buffer_ || bytes == 0) {
    return false;
  }

  const size_t effective_alignment = std::max<size_t>(1, size_t(alignment));
  auto align_up = [](size_t value, size_t alignment) -> size_t {
    return ((value + alignment - 1) / alignment) * alignment;
  };

  if (!command_buffer_spirv_argbuf_pages_.empty()) {
    auto& page = command_buffer_spirv_argbuf_pages_.back();
    const size_t aligned_offset = align_up(page->offset, effective_alignment);
    if (aligned_offset + bytes <= page->bytes) {
      page->offset = aligned_offset + bytes;
      *buffer_out = page->buffer;
      *offset_out = NS::UInteger(aligned_offset);
      return *buffer_out != nullptr;
    }
  }

  constexpr size_t kDefaultSpirvArgumentBufferPageBytes = 1024 * 1024;
  const size_t required_page_bytes = align_up(bytes, effective_alignment);
  const size_t page_bytes = std::max(kDefaultSpirvArgumentBufferPageBytes, required_page_bytes);

  std::shared_ptr<SpirvArgumentBufferPage> page;
  {
    std::lock_guard<std::mutex> lock(spirv_argbuf_mutex_);
    for (auto it = spirv_argbuf_pool_.begin(); it != spirv_argbuf_pool_.end(); ++it) {
      if ((*it) && (*it)->bytes >= page_bytes) {
        page = *it;
        spirv_argbuf_pool_.erase(it);
        break;
      }
    }
  }
  if (!page) {
    page = std::make_shared<SpirvArgumentBufferPage>();
    page->bytes = page_bytes;
    page->buffer = device_->newBuffer(page_bytes, MTL::ResourceStorageModeShared);
    if (!page->buffer) {
      return false;
    }
  }
  page->offset = 0;
  command_buffer_spirv_argbuf_pages_.push_back(page);

  const size_t aligned_offset = align_up(page->offset, effective_alignment);
  if (aligned_offset + bytes > page->bytes) {
    return false;
  }
  page->offset = aligned_offset + bytes;
  *buffer_out = page->buffer;
  *offset_out = NS::UInteger(aligned_offset);
  return *buffer_out != nullptr;
}

void MetalCommandProcessor::ScheduleSpirvArgumentBufferRelease(MTL::CommandBuffer* command_buffer) {
  if (!command_buffer || command_buffer_spirv_argbuf_pages_.empty()) {
    return;
  }

  std::vector<std::shared_ptr<SpirvArgumentBufferPage>> pages;
  pages.swap(command_buffer_spirv_argbuf_pages_);

  bool add_handler = false;
  {
    std::lock_guard<std::mutex> lock(spirv_argbuf_mutex_);
    auto& pending = pending_spirv_argbuf_releases_[command_buffer];
    add_handler = pending.empty();
    pending.reserve(pending.size() + pages.size());
    for (auto& page : pages) {
      pending.push_back(std::move(page));
    }
  }

  if (add_handler) {
    pending_completion_handlers_.fetch_add(1, std::memory_order_relaxed);
    command_buffer->addCompletedHandler([this](MTL::CommandBuffer* completed_cmd) {
      {
        std::lock_guard<std::mutex> lock(spirv_argbuf_mutex_);
        auto it = pending_spirv_argbuf_releases_.find(completed_cmd);
        if (it != pending_spirv_argbuf_releases_.end()) {
          for (auto& page : it->second) {
            if (page) {
              page->offset = 0;
              spirv_argbuf_pool_.push_back(std::move(page));
            }
          }
          pending_spirv_argbuf_releases_.erase(it);
        }
      }
      pending_completion_handlers_.fetch_sub(1, std::memory_order_relaxed);
    });
  }
}

void MetalCommandProcessor::EndCommandBuffer(CommandBufferKind next_kind) {
  if (shader_storage_flush_needed_ || pipeline_storage_flush_needed_) {
    storage_writer_.RequestFlush(shader_storage_flush_needed_, pipeline_storage_flush_needed_);
    shader_storage_flush_needed_ = false;
    pipeline_storage_flush_needed_ = false;
  }
  if (current_command_buffer_) {
    next_submission_kind_ = next_kind;
  }
  EndRenderEncoder();

  if (current_command_buffer_) {
    ScheduleSpirvArgumentBufferRelease(current_command_buffer_);
    current_command_buffer_->commit();
    current_command_buffer_->release();
    current_command_buffer_ = nullptr;
    current_draw_index_ = 0;
  }
  copy_resolve_writes_pending_ = false;
  DrainCommandBufferAutoreleasePool();
}

void MetalCommandProcessor::ApplyDepthStencilState(
    bool primitive_polygonal, xenos::reg::RB_DEPTHCONTROL normalized_depth_control) {
  REX_PROFILE_SCOPE("gpu");
  if (!current_render_encoder_ || !device_) {
    return;
  }

  const xenos::RegisterFile& regs = *register_file_;
  auto stencil_ref_mask_front = regs.Get<xenos::reg::RB_STENCILREFMASK>();
  auto stencil_ref_mask_back = regs.Get<xenos::reg::RB_STENCILREFMASK>(
      std::to_underlying(xenos::Register::RB_STENCILREFMASK_BF));
  auto depth_control = normalized_depth_control;

  bool has_stencil_attachment = false;
  if (current_render_pass_descriptor_) {
    if (auto* stencil_attachment = current_render_pass_descriptor_->stencilAttachment()) {
      has_stencil_attachment = stencil_attachment->texture() != nullptr;
    }
  }

  if (!has_stencil_attachment && depth_control.stencil_enable) {
    static bool no_stencil_logged = false;
    if (!no_stencil_logged) {
      no_stencil_logged = true;
      REXGPU_WARN(
          "Metal: stencil enabled but no stencil attachment bound; disabling "
          "stencil for this pass");
    }
    depth_control.stencil_enable = 0;
    depth_control.backface_enable = 0;
    depth_control.stencilfunc = xenos::CompareFunction::kAlways;
    depth_control.stencilfail = xenos::StencilOp::kKeep;
    depth_control.stencilzpass = xenos::StencilOp::kKeep;
    depth_control.stencilzfail = xenos::StencilOp::kKeep;
    depth_control.stencilfunc_bf = xenos::CompareFunction::kAlways;
    depth_control.stencilfail_bf = xenos::StencilOp::kKeep;
    depth_control.stencilzpass_bf = xenos::StencilOp::kKeep;
    depth_control.stencilzfail_bf = xenos::StencilOp::kKeep;
    stencil_ref_mask_front.value = 0;
    stencil_ref_mask_back.value = 0;
  }

  DepthStencilStateKey key;
  key.depth_control = depth_control.value;
  key.stencil_ref_mask_front = stencil_ref_mask_front.value;
  key.stencil_ref_mask_back = stencil_ref_mask_back.value;
  key.polygonal_and_backface =
      (primitive_polygonal ? 1u : 0u) | (depth_control.backface_enable ? 2u : 0u);

  MTL::DepthStencilState* state = nullptr;
  auto it = depth_stencil_state_cache_.find(key);
  if (it != depth_stencil_state_cache_.end()) {
    state = it->second;
  } else {
    MTL::DepthStencilDescriptor* ds_desc = MTL::DepthStencilDescriptor::alloc()->init();
    if (depth_control.z_enable) {
      ds_desc->setDepthCompareFunction(ToMetalCompareFunction(depth_control.zfunc));
      ds_desc->setDepthWriteEnabled(depth_control.z_write_enable != 0);
    } else {
      ds_desc->setDepthCompareFunction(MTL::CompareFunctionAlways);
      ds_desc->setDepthWriteEnabled(false);
    }

    if (depth_control.stencil_enable) {
      auto* front = MTL::StencilDescriptor::alloc()->init();
      front->setStencilCompareFunction(ToMetalCompareFunction(depth_control.stencilfunc));
      front->setStencilFailureOperation(ToMetalStencilOperation(depth_control.stencilfail));
      front->setDepthFailureOperation(ToMetalStencilOperation(depth_control.stencilzfail));
      front->setDepthStencilPassOperation(ToMetalStencilOperation(depth_control.stencilzpass));
      front->setReadMask(stencil_ref_mask_front.stencilmask);
      front->setWriteMask(stencil_ref_mask_front.stencilwritemask);

      ds_desc->setFrontFaceStencil(front);

      if (primitive_polygonal && depth_control.backface_enable) {
        auto* back = MTL::StencilDescriptor::alloc()->init();
        back->setStencilCompareFunction(ToMetalCompareFunction(depth_control.stencilfunc_bf));
        back->setStencilFailureOperation(ToMetalStencilOperation(depth_control.stencilfail_bf));
        back->setDepthFailureOperation(ToMetalStencilOperation(depth_control.stencilzfail_bf));
        back->setDepthStencilPassOperation(ToMetalStencilOperation(depth_control.stencilzpass_bf));
        back->setReadMask(stencil_ref_mask_back.stencilmask);
        back->setWriteMask(stencil_ref_mask_back.stencilwritemask);
        ds_desc->setBackFaceStencil(back);
        back->release();
      } else {
        ds_desc->setBackFaceStencil(front);
      }

      front->release();
    }

    state = device_->newDepthStencilState(ds_desc);
    ds_desc->release();

    if (!state) {
      REXGPU_ERROR("Failed to create Metal depth/stencil state");
      return;
    }
    depth_stencil_state_cache_.emplace(key, state);
  }

  current_render_encoder_->setDepthStencilState(state);

  if (depth_control.stencil_enable) {
    u32 ref_front = stencil_ref_mask_front.stencilref;
    u32 ref_back = stencil_ref_mask_back.stencilref;
    auto pa_su_sc_mode_cntl = regs.Get<xenos::reg::PA_SU_SC_MODE_CNTL>();
    u32 ref = ref_front;
    if (primitive_polygonal && depth_control.backface_enable && pa_su_sc_mode_cntl.cull_front &&
        !pa_su_sc_mode_cntl.cull_back) {
      ref = ref_back;
    } else if (primitive_polygonal && depth_control.backface_enable && ref_front != ref_back) {
      static bool mismatch_logged = false;
      if (!mismatch_logged) {
        mismatch_logged = true;
        REXGPU_WARN(
            "Metal: front/back stencil ref differ (front={}, back={}); using "
            "front for both",
            ref_front, ref_back);
      }
    }
    current_render_encoder_->setStencilReferenceValue(ref);
  }
}

void MetalCommandProcessor::ApplyRasterizerState(bool primitive_polygonal) {
  REX_PROFILE_SCOPE("gpu");
  if (!current_render_encoder_ || !render_target_cache_) {
    return;
  }

  const xenos::RegisterFile& regs = *register_file_;
  auto pa_su_sc_mode_cntl = regs.Get<xenos::reg::PA_SU_SC_MODE_CNTL>();

  MTL::CullMode cull_mode = MTL::CullModeNone;
  if (primitive_polygonal) {
    bool cull_front = pa_su_sc_mode_cntl.cull_front;
    bool cull_back = pa_su_sc_mode_cntl.cull_back;
    if (cull_front && !cull_back) {
      cull_mode = MTL::CullModeFront;
    } else if (cull_back && !cull_front) {
      cull_mode = MTL::CullModeBack;
    }
  }
  current_render_encoder_->setCullMode(cull_mode);

  current_render_encoder_->setFrontFacingWinding(
      pa_su_sc_mode_cntl.face ? MTL::WindingClockwise : MTL::WindingCounterClockwise);

  MTL::TriangleFillMode fill_mode = MTL::TriangleFillModeFill;
  if (primitive_polygonal && pa_su_sc_mode_cntl.poly_mode == xenos::PolygonModeEnable::kDualMode) {
    xenos::PolygonType polygon_type = xenos::PolygonType::kTriangles;
    if (!pa_su_sc_mode_cntl.cull_front) {
      polygon_type = std::min(polygon_type, pa_su_sc_mode_cntl.polymode_front_ptype);
    }
    if (!pa_su_sc_mode_cntl.cull_back) {
      polygon_type = std::min(polygon_type, pa_su_sc_mode_cntl.polymode_back_ptype);
    }
    if (polygon_type != xenos::PolygonType::kTriangles) {
      fill_mode = MTL::TriangleFillModeLines;
    }
  }
  current_render_encoder_->setTriangleFillMode(fill_mode);

  float polygon_offset_scale = 0.0f;
  float polygon_offset = 0.0f;
  draw_state::GetPreferredFacePolygonOffset(regs, primitive_polygonal, polygon_offset_scale,
                                            polygon_offset);
  float depth_bias_factor =
      regs.Get<xenos::reg::RB_DEPTH_INFO>().depth_format == xenos::DepthRenderTargetFormat::kD24S8
          ? draw_state::kD3D10PolygonOffsetFactorUnorm24
          : draw_state::kD3D10PolygonOffsetFactorFloat24;
  float depth_bias_constant = polygon_offset * depth_bias_factor;
  float depth_bias_slope = polygon_offset_scale * xenos::kPolygonOffsetScaleSubpixelUnit *
                           float(std::max(render_target_cache_->GetDrawResolutionScaleX(),
                                          render_target_cache_->GetDrawResolutionScaleY()));
  current_render_encoder_->setDepthBias(depth_bias_constant, depth_bias_slope, 0.0f);

  current_render_encoder_->setDepthClipMode(
      draw_state::IsDepthClampedAtZPlanes(regs,
                                          /*raw_clipping_supported=*/true)
          ? MTL::DepthClipModeClamp
          : MTL::DepthClipModeClip);
}

MTL::RenderPassDescriptor* MetalCommandProcessor::GetCurrentRenderPassDescriptor() {
  return render_pass_descriptor_;
}

// ==========================================================================
// Tessellation pipelines.
// ==========================================================================

MTL::RenderPipelineState* MetalCommandProcessor::GetOrCreatePatchTessellationPipelineState(
    Shader::Translation* domain_translation, Shader::Translation* pixel_translation,
    Shader::HostVertexShaderType host_vertex_shader_type, const xenos::RegisterFile& regs,
    PipelineCompileStatus* compile_status_out) {
  if (compile_status_out) {
    *compile_status_out = PipelineCompileStatus::kFailed;
  }
  MTL::Function* domain_function = GetHostShaderFunction(domain_translation);
  if (!domain_function) {
    REXGPU_ERROR("Metal: no domain shader function for a tessellated draw");
    return nullptr;
  }

  PipelineCompileRequest request = {};
  PopulatePipelineCompileRequest(regs, domain_translation, pixel_translation, request);
  request.description.kind = PipelineKind::kPatchTessellation;
  request.description.tessellation_mode = regs.Get<xenos::reg::VGT_HOS_CNTL>().tess_mode;
  request.description.host_vertex_shader_type = host_vertex_shader_type;
  request.vertex_function = domain_function;
  request.fragment_function = GetHostShaderFunction(pixel_translation);
  // A pixel shader that writes depth needs a pipeline depth format even in a
  // pass without a depth target.
  bool fragment_writes_depth = pixel_translation && pixel_translation->GetShader().IsDepthWritten();
  MTL::PixelFormat depth_format = MTL::PixelFormat(request.description.depth_format);
  EnsureDepthFormatForDepthWritingFragment("tessellation pipeline", fragment_writes_depth,
                                           &depth_format);
  request.description.depth_format = u32(depth_format);
  request.pipeline_key = request.description.GetHash();
  return AcquirePipelineState(request, /*allow_async=*/true, compile_status_out);
}

SPIRVShaderTranslator::Modification MetalCommandProcessor::GetCurrentSpirvVertexShaderModification(
    const Shader& shader, Shader::HostVertexShaderType host_vertex_shader_type,
    u32 interpolator_mask) const {
  const auto& regs = *register_file_;

  SPIRVShaderTranslator::Modification modification(
      spirv_shader_translator_->GetDefaultVertexShaderModification(
          shader.GetDynamicAddressableRegisterCount(
              regs.Get<xenos::reg::SQ_PROGRAM_CNTL>().vs_num_reg),
          host_vertex_shader_type));

  modification.vertex.interpolator_mask = interpolator_mask;

  auto pa_cl_clip_cntl = regs.Get<xenos::reg::PA_CL_CLIP_CNTL>();
  u32 user_clip_planes = pa_cl_clip_cntl.clip_disable ? 0 : pa_cl_clip_cntl.ucp_ena;
  modification.vertex.user_clip_plane_count = rex::BitCount(user_clip_planes);
  modification.vertex.user_clip_plane_cull =
      u32(user_clip_planes && pa_cl_clip_cntl.ucp_cull_only_ena);

  if (draw_state::IsZClippedWithClipDistances(regs,
                                              /*raw_clipping_supported=*/true)) {
    modification.vertex.z_clip_distances = 1;
    modification.vertex.z_clip_near_at_minus_w = u32(!pa_cl_clip_cntl.dx_clip_space_def);
  }
  modification.vertex.guard_band_clip_distances =
      u32(draw_state::IsGuardBandClippedWithClipDistances(regs, /*raw_clipping_supported=*/true));
  modification.vertex.discard_band_cull_distances = u32(
      draw_state::IsDiscardBandCulledWithCullDistances(regs, /*cull_distances_supported=*/false));

  modification.vertex.output_point_parameters =
      u32((shader.GetWritesPointSizeEdgeFlagKillVertex() & 0b001) &&
          regs.Get<xenos::reg::VGT_DRAW_INITIATOR>().prim_type == xenos::PrimitiveType::kPointList);

  return modification;
}

SPIRVShaderTranslator::Modification MetalCommandProcessor::GetCurrentSpirvPixelShaderModification(
    const Shader& shader, u32 interpolator_mask, u32 param_gen_pos,
    [[maybe_unused]] xenos::reg::RB_DEPTHCONTROL normalized_depth_control,
    u32 normalized_color_mask) const {
  const auto& regs = *register_file_;

  SPIRVShaderTranslator::Modification modification(
      spirv_shader_translator_->GetDefaultPixelShaderModification(
          shader.GetDynamicAddressableRegisterCount(
              regs.Get<xenos::reg::SQ_PROGRAM_CNTL>().ps_num_reg)));

  modification.pixel.interpolator_mask = interpolator_mask;
  modification.pixel.interpolators_centroid =
      interpolator_mask & ~xenos::GetInterpolatorSamplingPattern(
                              regs.Get<xenos::reg::RB_SURFACE_INFO>().msaa_samples,
                              regs.Get<xenos::reg::SQ_CONTEXT_MISC>().sc_sample_cntl,
                              regs.Get<xenos::reg::SQ_INTERPOLATOR_CNTL>().sampling_pattern);

  if (param_gen_pos < xenos::kMaxInterpolators) {
    modification.pixel.param_gen_enable = 1;
    modification.pixel.param_gen_interpolator = param_gen_pos;
    modification.pixel.param_gen_point = u32(regs.Get<xenos::reg::VGT_DRAW_INITIATOR>().prim_type ==
                                             xenos::PrimitiveType::kPointList);
  } else {
    modification.pixel.param_gen_enable = 0;
    modification.pixel.param_gen_interpolator = 0;
    modification.pixel.param_gen_point = 0;
  }

  using DepthStencilMode = SPIRVShaderTranslator::Modification::DepthStencilMode;
  if (shader.IsImplicitEarlyZWriteAllowed() &&
      (!shader.IsColorTargetWritten(0) ||
       !draw_state::IsCoverageAlphaDependent(regs.Get<xenos::reg::RB_COLORCONTROL>()))) {
    modification.pixel.depth_stencil_mode = DepthStencilMode::kEarlyHint;
  } else {
    modification.pixel.depth_stencil_mode = DepthStencilMode::kNoModifiers;
  }

  // Initialize MIN/MAX blend pre-multiply factors to kOne (no pre-multiply).
  modification.pixel.rt0_blend_rgb_factor_for_premult = xenos::BlendFactor::kOne;
  modification.pixel.rt0_blend_a_factor_for_premult = xenos::BlendFactor::kOne;

  bool rt0_minmax_premult_rgb_expected = false;
  bool rt0_minmax_premult_a_expected = false;
  if (shader.IsColorTargetWritten(0)) {
    auto blend_control =
        regs.Get<xenos::reg::RB_BLENDCONTROL>(xenos::reg::RB_BLENDCONTROL::kRTRegisterIndices[0]);
    rt0_minmax_premult_rgb_expected =
        (blend_control.color_comb_fcn == xenos::BlendOp::kMin ||
         blend_control.color_comb_fcn == xenos::BlendOp::kMax) &&
        blend_control.color_srcblend == xenos::BlendFactor::kSrcAlpha &&
        blend_control.color_destblend == xenos::BlendFactor::kOne;
    rt0_minmax_premult_a_expected = (blend_control.alpha_comb_fcn == xenos::BlendOp::kMin ||
                                     blend_control.alpha_comb_fcn == xenos::BlendOp::kMax) &&
                                    blend_control.alpha_srcblend == xenos::BlendFactor::kSrcAlpha &&
                                    blend_control.alpha_destblend == xenos::BlendFactor::kOne;
    if (rt0_minmax_premult_rgb_expected) {
      modification.pixel.rt0_blend_rgb_factor_for_premult = xenos::BlendFactor::kSrcAlpha;
    }
    if (rt0_minmax_premult_a_expected) {
      modification.pixel.rt0_blend_a_factor_for_premult = xenos::BlendFactor::kSrcAlpha;
    }
  }
  if (rt0_minmax_premult_rgb_expected || rt0_minmax_premult_a_expected) {
    REXGPU_DEBUG(
        "Metal PS modification diagnostic: shader={:016X} expected_premult(rgb={},"
        "a={}) selected(rgb={},a={})",
        shader.GetUcodeDataHash(), rt0_minmax_premult_rgb_expected ? 1 : 0,
        rt0_minmax_premult_a_expected ? 1 : 0,
        u32(modification.pixel.rt0_blend_rgb_factor_for_premult),
        u32(modification.pixel.rt0_blend_a_factor_for_premult));
  }

  // Extract 1 bit per RT from the 4-bits-per-RT normalized_color_mask.
  // Without this, color_targets_used defaults to 0 and the SPIR-V translator
  // declares NO fragment color outputs, producing black/transparent rendering.
  modification.pixel.color_targets_used = (((normalized_color_mask >> 0) & 0xF) ? 1 : 0) |
                                          (((normalized_color_mask >> 4) & 0xF) ? 2 : 0) |
                                          (((normalized_color_mask >> 8) & 0xF) ? 4 : 0) |
                                          (((normalized_color_mask >> 12) & 0xF) ? 8 : 0);

  return modification;
}

u64 MetalCommandProcessor::PopulatePipelineCompileRequest(
    const xenos::RegisterFile& regs, const Shader::Translation* vertex_translation,
    const Shader::Translation* pixel_translation, PipelineCompileRequest& request) {
  // Determine attachment formats from render target cache.
  u32 sample_count = 1;
  MTL::PixelFormat color_formats[4] = {MTL::PixelFormatInvalid, MTL::PixelFormatInvalid,
                                       MTL::PixelFormatInvalid, MTL::PixelFormatInvalid};
  MTL::PixelFormat depth_format = MTL::PixelFormatInvalid;
  MTL::PixelFormat stencil_format = MTL::PixelFormatInvalid;
  if (render_target_cache_) {
    for (u32 i = 0; i < 4; ++i) {
      if (MTL::Texture* rt = render_target_cache_->GetColorTargetForDraw(i)) {
        color_formats[i] = rt->pixelFormat();
        if (rt->sampleCount() > 0) {
          sample_count = std::max<u32>(sample_count, static_cast<u32>(rt->sampleCount()));
        }
      }
    }
    if (color_formats[0] == MTL::PixelFormatInvalid) {
      if (MTL::Texture* dummy = render_target_cache_->GetDummyColorTargetForDraw()) {
        color_formats[0] = dummy->pixelFormat();
        if (dummy->sampleCount() > 0) {
          sample_count = std::max<u32>(sample_count, static_cast<u32>(dummy->sampleCount()));
        }
      }
    }
    if (MTL::Texture* depth_tex = render_target_cache_->GetDepthTargetForDraw()) {
      depth_format = depth_tex->pixelFormat();
      switch (depth_format) {
        case MTL::PixelFormatDepth32Float_Stencil8:
        case MTL::PixelFormatDepth24Unorm_Stencil8:
        case MTL::PixelFormatX32_Stencil8:
          stencil_format = depth_format;
          break;
        default:
          stencil_format = MTL::PixelFormatInvalid;
          break;
      }
      if (depth_tex->sampleCount() > 0) {
        sample_count = std::max<u32>(sample_count, static_cast<u32>(depth_tex->sampleCount()));
      }
    }
  }

  // Match the active render pass attachments exactly to avoid
  // setRenderPipelineState validation failures when the pass descriptor differs
  // from the cache snapshot (for instance, after attachment reconfiguration).
  MTL::RenderPassDescriptor* pass_descriptor = current_render_pass_descriptor_;
  if (!pass_descriptor) {
    pass_descriptor = render_pass_descriptor_;
  }
  if (pass_descriptor) {
    sample_count = 1;
    for (u32 i = 0; i < 4; ++i) {
      color_formats[i] = MTL::PixelFormatInvalid;
    }
    depth_format = MTL::PixelFormatInvalid;
    stencil_format = MTL::PixelFormatInvalid;
    PopulatePipelineFormatsFromRenderPassDescriptor(pass_descriptor, color_formats, 4,
                                                    &depth_format, &stencil_format, &sample_count);
  }
  bool pixel_shader_writes_depth =
      pixel_translation && pixel_translation->GetShader().IsDepthWritten();
  EnsureDepthFormatForDepthWritingFragment("Metal pipeline", pixel_shader_writes_depth,
                                           &depth_format);

  // Record the guest ucode alongside the pipeline that uses it, so the next run
  // has something to rebuild from.
  if (storage_writer_.is_active()) {
    for (const Shader::Translation* translation : {vertex_translation, pixel_translation}) {
      if (!translation) {
        continue;
      }
      Shader& shader = translation->GetShader();
      if (shader.try_set_ucode_storage_index(storage_writer_.storage_index())) {
        storage_writer_.QueueShaderWrite(&shader);
        shader_storage_flush_needed_ = true;
      }
    }
  }

  PipelineDescription& description = request.description;
  if (vertex_translation) {
    description.vertex_shader_hash = vertex_translation->GetShader().GetUcodeDataHash();
    description.vertex_shader_modification = vertex_translation->GetModification();
  }
  if (pixel_translation) {
    description.pixel_shader_hash = pixel_translation->GetShader().GetUcodeDataHash();
    description.pixel_shader_modification = pixel_translation->GetModification();
  }
  description.sample_count = sample_count;
  description.depth_format = u32(depth_format);
  description.stencil_format = u32(stencil_format);
  for (u32 i = 0; i < 4; ++i) {
    description.color_formats[i] = u32(color_formats[i]);
  }
  u32 pixel_shader_writes_color_targets =
      pixel_translation ? pixel_translation->GetShader().GetWritesColorTargets() : 0;
  description.normalized_color_mask =
      pixel_shader_writes_color_targets
          ? draw_state::GetNormalizedColorMask(GetXenosSettings(), regs,
                                               pixel_shader_writes_color_targets)
          : 0;
  description.alpha_to_mask_enable =
      regs.Get<xenos::reg::RB_COLORCONTROL>().alpha_to_mask_enable ? 1 : 0;
  for (u32 i = 0; i < 4; ++i) {
    // ApplyColorAttachmentState only reads the blend register for a bound RT
    // with a non-zero write mask; zeroing it elsewhere lets those draws share
    // one pipeline.
    u32 rt_write_mask = (description.normalized_color_mask >> (i * 4)) & 0xF;
    description.blendcontrol[i] = (rt_write_mask && color_formats[i] != MTL::PixelFormatInvalid)
                                      ? regs.Get<xenos::reg::RB_BLENDCONTROL>(
                                                xenos::reg::RB_BLENDCONTROL::kRTRegisterIndices[i])
                                            .value
                                      : 0u;
  }
  request.priority = pixel_translation ? 2 : 1;
  request.pipeline_key = description.GetHash();
  return request.pipeline_key;
}

MTL::RenderPipelineState* MetalCommandProcessor::GetOrCreatePipelineState(
    const Shader::Translation* vertex_translation, const Shader::Translation* pixel_translation,
    const xenos::RegisterFile& regs, PipelineCompileStatus* compile_status_out) {
  if (compile_status_out) {
    *compile_status_out = PipelineCompileStatus::kFailed;
  }
  MTL::Function* vertex_function = GetHostShaderFunction(vertex_translation);
  if (!vertex_function) {
    REXGPU_ERROR("Metal: no valid vertex shader function");
    return nullptr;
  }

  PipelineCompileRequest request = {};
  PopulatePipelineCompileRequest(regs, vertex_translation, pixel_translation, request);
  request.vertex_function = vertex_function;
  request.fragment_function = GetHostShaderFunction(pixel_translation);
  // A pipeline with no pixel shader is quick to link and is what a placeholder
  // draw waits on, so it is built here rather than queued.
  return AcquirePipelineState(request, pixel_translation != nullptr, compile_status_out);
}

MTL::RenderPipelineState* MetalCommandProcessor::AcquirePipelineState(
    const PipelineCompileRequest& request, bool allow_async,
    PipelineCompileStatus* compile_status_out) {
  REX_PROFILE_SCOPE("gpu");
  if (compile_status_out) {
    *compile_status_out = PipelineCompileStatus::kFailed;
  }
  const u64 key = request.pipeline_key;

  {
    std::lock_guard<std::mutex> lock(async_compile_mutex_);
    auto it = async_pipeline_cache_.find(key);
    if (it == async_pipeline_cache_.end() && !replaying_stored_pipelines_ &&
        async_pipeline_pending_.find(key) == async_pipeline_pending_.end() &&
        async_pipeline_failed_.find(key) == async_pipeline_failed_.end() &&
        storage_writer_.is_active()) {
      // Recorded before creation, so one that fails on this driver is still
      // described for another. Replay would re-record what it just read.
      PipelineStoredDescription stored;
      stored.description = request.description;
      stored.description_hash = key;
      storage_writer_.QueuePipelineWrite(stored);
      pipeline_storage_flush_needed_ = true;
    }
    if (it != async_pipeline_cache_.end()) {
      if (compile_status_out) {
        *compile_status_out = PipelineCompileStatus::kReady;
      }
      return it->second;
    }
    if (async_pipeline_pending_.find(key) != async_pipeline_pending_.end()) {
      last_pending_pipeline_key_ = key;
      if (compile_status_out) {
        *compile_status_out = PipelineCompileStatus::kPending;
      }
      return nullptr;
    }
    if (async_pipeline_failed_.find(key) != async_pipeline_failed_.end()) {
      return nullptr;
    }
  }

  if (allow_async) {
    if (EnqueuePipelineCompilation(request)) {
      std::lock_guard<std::mutex> lock(async_compile_mutex_);
      auto it = async_pipeline_cache_.find(key);
      if (it != async_pipeline_cache_.end()) {
        if (compile_status_out) {
          *compile_status_out = PipelineCompileStatus::kReady;
        }
        return it->second;
      }
      if (async_pipeline_failed_.find(key) != async_pipeline_failed_.end()) {
        return nullptr;
      }
      last_pending_pipeline_key_ = key;
      if (compile_status_out) {
        *compile_status_out = PipelineCompileStatus::kPending;
      }
      return nullptr;
    }
    std::lock_guard<std::mutex> lock(async_compile_mutex_);
    if (async_pipeline_failed_.find(key) != async_pipeline_failed_.end()) {
      return nullptr;
    }
  }

  std::string error_message;
  MTL::RenderPipelineState* pipeline = CreatePipelineState(request, &error_message);
  if (!pipeline) {
    if (!error_message.empty()) {
      REXGPU_ERROR("Metal: failed to create pipeline: {}", error_message);
    } else {
      REXGPU_ERROR("Metal: failed to create pipeline (unknown error)");
    }
    std::lock_guard<std::mutex> lock(async_compile_mutex_);
    async_pipeline_failed_.insert(key);
    return nullptr;
  }

  {
    std::lock_guard<std::mutex> lock(async_compile_mutex_);
    auto [it, inserted] = async_pipeline_cache_.emplace(key, pipeline);
    if (!inserted) {
      pipeline->release();
      pipeline = it->second;
    }
    async_pipeline_failed_.erase(key);
  }
  if (compile_status_out) {
    *compile_status_out = PipelineCompileStatus::kReady;
  }
  return pipeline;
}

MTL::RenderPipelineState* MetalCommandProcessor::GetOrCreatePlaceholderPipelineState(
    const Shader::Translation* vertex_translation, const xenos::RegisterFile& regs) {
  // A null pixel translation yields no fragment function and a zero color mask,
  // which is both the placeholder and what a depth-only draw builds.
  return GetOrCreatePipelineState(vertex_translation, nullptr, regs);
}

void MetalCommandProcessor::UpdateSpirvSystemConstantValues(
    const PrimitiveProcessor::ProcessingResult& primitive_processing_result,
    bool primitive_polygonal, [[maybe_unused]] u32 line_loop_closing_index,
    xenos::Endian index_endian, const draw_state::HostViewport& viewport_info,
    u32 used_texture_mask, [[maybe_unused]] xenos::reg::RB_DEPTHCONTROL normalized_depth_control,
    [[maybe_unused]] u32 normalized_color_mask) {
  REX_PROFILE_SCOPE("gpu");

  const xenos::RegisterFile& regs = *register_file_;
  auto pa_cl_vte_cntl = regs.Get<xenos::reg::PA_CL_VTE_CNTL>();
  auto rb_alpha_ref = regs.Get<float>(std::to_underlying(xenos::Register::RB_ALPHA_REF));
  auto rb_colorcontrol = regs.Get<xenos::reg::RB_COLORCONTROL>();
  auto rb_depth_info = regs.Get<xenos::reg::RB_DEPTH_INFO>();
  auto rb_surface_info = regs.Get<xenos::reg::RB_SURFACE_INFO>();
  auto vgt_draw_initiator = regs.Get<xenos::reg::VGT_DRAW_INITIATOR>();

  auto& consts = spirv_system_constants_;
  std::memset(&consts, 0, sizeof(consts));

  // Build flags (matching Vulkan backend's SPIRVShaderTranslator kSysFlag_*).
  u32 flags = 0;

  // Coordinate format.
  if (pa_cl_vte_cntl.vtx_xy_fmt) {
    flags |= SPIRVShaderTranslator::kSysFlag_XYDividedByW;
  }
  if (pa_cl_vte_cntl.vtx_z_fmt) {
    flags |= SPIRVShaderTranslator::kSysFlag_ZDividedByW;
  }
  if (pa_cl_vte_cntl.vtx_w0_fmt) {
    flags |= SPIRVShaderTranslator::kSysFlag_WNotReciprocal;
  }

  // Primitive type.
  if (primitive_polygonal) {
    flags |= SPIRVShaderTranslator::kSysFlag_PrimitivePolygonal;
  }
  if (vgt_draw_initiator.prim_type == xenos::PrimitiveType::kLineList ||
      vgt_draw_initiator.prim_type == xenos::PrimitiveType::kLineStrip ||
      vgt_draw_initiator.prim_type == xenos::PrimitiveType::kLineLoop ||
      vgt_draw_initiator.prim_type == xenos::PrimitiveType::k2DLineStrip) {
    flags |= SPIRVShaderTranslator::kSysFlag_PrimitiveLine;
  }

  // MSAA sample count.
  flags |= u32(rb_surface_info.msaa_samples) << SPIRVShaderTranslator::kSysFlag_MsaaSamples_Shift;

  // Depth format.
  if (rb_depth_info.depth_format == xenos::DepthRenderTargetFormat::kD24FS8) {
    flags |= SPIRVShaderTranslator::kSysFlag_DepthFloat24;
  }

  // Alpha test — pack the CompareFunction value directly into the flag bits
  // (matching Vulkan backend behavior).
  xenos::CompareFunction alpha_test_function = rb_colorcontrol.alpha_test_enable
                                                   ? rb_colorcontrol.alpha_func
                                                   : xenos::CompareFunction::kAlways;
  flags |= u32(alpha_test_function) << SPIRVShaderTranslator::kSysFlag_AlphaPassIfLess_Shift;

  // Gamma correction for render targets.
  xenos::reg::RB_COLOR_INFO color_infos[4];
  for (u32 i = 0; i < 4; ++i) {
    color_infos[i] =
        regs.Get<xenos::reg::RB_COLOR_INFO>(xenos::reg::RB_COLOR_INFO::kRTRegisterIndices[i]);
  }
  for (u32 i = 0; i < 4; ++i) {
    if (color_infos[i].color_format == xenos::ColorRenderTargetFormat::k_8_8_8_8_GAMMA) {
      flags |= SPIRVShaderTranslator::kSysFlag_ConvertColor0ToGamma << i;
    }
  }

  // Vertex index loading for VS-based primitive expansion (point sprites,
  // rectangle lists).  When the primitive processor builds a host-side
  // index buffer for DMA-based VS expansion the shader must load the
  // original guest vertex index from shared memory.
  if (primitive_processing_result.index_buffer_type ==
      PrimitiveProcessor::ProcessedIndexBufferType::kHostBuiltinForDMA) {
    flags |= SPIRVShaderTranslator::kSysFlagComputeOrPrimitiveVertexIndexLoad;
    if (vgt_draw_initiator.index_size == xenos::IndexFormat::kInt32) {
      flags |= SPIRVShaderTranslator::kSysFlagComputeOrPrimitiveVertexIndexLoad32Bit;
    }
  }

  consts.flags = flags;

  // Vertex index.
  consts.vertex_index_endian = index_endian;
  consts.vertex_base_index = regs.Get<xenos::reg::VGT_INDX_OFFSET>().indx_offset;
  const bool is_vs_expansion_draw = primitive_processing_result.host_vertex_shader_type ==
                                        Shader::HostVertexShaderType::kPointListAsTriangleStrip ||
                                    primitive_processing_result.host_vertex_shader_type ==
                                        Shader::HostVertexShaderType::kRectangleListAsTriangleStrip;
  consts.vertex_index_count = is_vs_expansion_draw
                                  ? primitive_processing_result.guest_draw_vertex_count
                                  : primitive_processing_result.host_draw_vertex_count;

  // Vertex index load address (for VS-based primitive expansion).
  if (flags & (SPIRVShaderTranslator::kSysFlagVertexIndexLoad |
               SPIRVShaderTranslator::kSysFlagComputeOrPrimitiveVertexIndexLoad)) {
    consts.vertex_index_load_address = primitive_processing_result.guest_index_base;
  }

  // NDC scale/offset.
  for (u32 i = 0; i < 3; ++i) {
    consts.ndc_scale[i] = viewport_info.ndc_scale[i];
    consts.ndc_offset[i] = viewport_info.ndc_offset[i];
  }
  consts.guard_band_clip_adj[0] =
      regs.Get<float>(std::to_underlying(xenos::Register::PA_CL_GB_HORZ_CLIP_ADJ));
  consts.guard_band_clip_adj[1] =
      regs.Get<float>(std::to_underlying(xenos::Register::PA_CL_GB_VERT_CLIP_ADJ));
  consts.guard_band_discard_adj[0] =
      regs.Get<float>(std::to_underlying(xenos::Register::PA_CL_GB_HORZ_DISC_ADJ));
  consts.guard_band_discard_adj[1] =
      regs.Get<float>(std::to_underlying(xenos::Register::PA_CL_GB_VERT_DISC_ADJ));

  // Point rendering (matching Vulkan backend).
  auto pa_su_point_size = regs.Get<xenos::reg::PA_SU_POINT_SIZE>();
  auto pa_su_point_minmax = regs.Get<xenos::reg::PA_SU_POINT_MINMAX>();
  consts.point_vertex_diameter_min = float(pa_su_point_minmax.min_size) * (2.0f / 16.0f);
  consts.point_vertex_diameter_max = float(pa_su_point_minmax.max_size) * (2.0f / 16.0f);
  consts.point_constant_diameter[0] = float(pa_su_point_size.width) * (2.0f / 16.0f);
  consts.point_constant_diameter[1] = float(pa_su_point_size.height) * (2.0f / 16.0f);
  // 2 because 1 in the NDC is half of the viewport's axis, 0.5 for diameter
  // to radius conversion — matching the Vulkan backend formula.
  u32 draw_resolution_scale_x = texture_cache_ ? texture_cache_->GetDrawResolutionScaleX() : 1;
  u32 draw_resolution_scale_y = texture_cache_ ? texture_cache_->GetDrawResolutionScaleY() : 1;
  consts.point_screen_diameter_to_ndc_radius[0] =
      float(draw_resolution_scale_x) / float(std::max(viewport_info.xy_extent[0], u32(1)));
  consts.point_screen_diameter_to_ndc_radius[1] =
      float(draw_resolution_scale_y) / float(std::max(viewport_info.xy_extent[1], u32(1)));

  // Texture swizzled signs and swizzles — retrieved from the texture cache
  // (matching Vulkan backend behavior).
  if (texture_cache_) {
    for (u32 i = 0; i < 32; ++i) {
      if (!(used_texture_mask & (u32(1) << i))) {
        continue;
      }
      // Swizzled signs: 8 bits per texture, 4 textures per uint32.
      u8 texture_signs = texture_cache_->GetActiveTextureSwizzledSigns(i);
      u32 signs_shift = 8 * (i & 3);
      consts.texture_swizzled_signs[i >> 2] |= u32(texture_signs) << signs_shift;

      // Host swizzles: 12 bits per texture, 2 textures per uint32.
      u32 texture_swizzle = texture_cache_->GetActiveTextureHostSwizzle(i);
      u32 swizzle_shift = 12 * (i & 1);
      consts.texture_swizzles[i >> 1] |= (texture_swizzle & 0xFFF) << swizzle_shift;

      // Integer num_format scale, plus bit 24 for normalized rounding.
      consts.texture_integer_scale_bits[i] = texture_cache_->GetActiveIntegerScaleBits(i);
    }
  }

  // Textures resolved — which textures are from scaled resolve operations
  // (matching Vulkan backend).
  if (texture_cache_) {
    u32 textures_resolved = 0;
    u32 textures_remaining = used_texture_mask;
    u32 texture_index;
    while (rex::bit_scan_forward(textures_remaining, &texture_index)) {
      textures_remaining &= ~(UINT32_C(1) << texture_index);
      textures_resolved |= u32(texture_cache_->IsActiveTextureResolutionScaled(texture_index))
                           << texture_index;
    }
    consts.textures_resolved = textures_resolved;
  }

  // Alpha test reference.
  consts.alpha_test_reference = rb_alpha_ref;

  // Alpha to mask — if enabled, bits 0:7 are sample offsets, bit 8 = 1.
  // (matching the Vulkan backend).
  if (rb_colorcontrol.alpha_to_mask_enable) {
    consts.alpha_to_mask = (rb_colorcontrol.value >> 24) | (1 << 8);
  }

  // Color exponent bias (matching Vulkan backend).
  for (u32 i = 0; i < 4; ++i) {
    i32 color_exp_bias = color_infos[i].color_exp_bias;
    float color_exp_bias_scale;
    *reinterpret_cast<i32*>(&color_exp_bias_scale) = UINT32_C(0x3F800000) + (color_exp_bias << 23);
    if (render_target_cache_->GetPath() == RenderTargetCache::Path::kHostRenderTargets &&
        ((color_infos[i].color_format == xenos::ColorRenderTargetFormat::k_16_16 &&
          !render_target_cache_->IsFixedRG16TruncatedToMinus1To1()) ||
         (color_infos[i].color_format == xenos::ColorRenderTargetFormat::k_16_16_16_16 &&
          !render_target_cache_->IsFixedRGBA16TruncatedToMinus1To1()))) {
      // Remap to -1...1 by scaling the output values by 1024/32767, so the
      // SNORM bits are the EDRAM ones apart from -32.
      color_exp_bias_scale *= 1024.0f / 32767.0f;
    }
    consts.color_exp_bias[i] = color_exp_bias_scale;
  }

  // User clip planes and tessellation constants in the system constants.
  auto pa_cl_clip_cntl = regs.Get<xenos::reg::PA_CL_CLIP_CNTL>();
  std::memset(spirv_system_constants_.user_clip_planes, 0,
              sizeof(spirv_system_constants_.user_clip_planes));
  if (!pa_cl_clip_cntl.clip_disable && pa_cl_clip_cntl.ucp_ena) {
    float* clip_plane_write_ptr = spirv_system_constants_.user_clip_planes[0];
    u32 clip_planes_remaining = pa_cl_clip_cntl.ucp_ena;
    u32 clip_plane_index;
    while (rex::bit_scan_forward(clip_planes_remaining, &clip_plane_index)) {
      clip_planes_remaining &= ~(UINT32_C(1) << clip_plane_index);
      const float* clip_plane_regs = reinterpret_cast<const float*>(
          &regs.values[std::to_underlying(xenos::Register::PA_CL_UCP_0_X) + clip_plane_index * 4]);
      std::memcpy(clip_plane_write_ptr, clip_plane_regs, 4 * sizeof(float));
      clip_plane_write_ptr += 4;
    }
  }
  spirv_system_constants_.tessellation_factor_range[0] =
      regs.Get<float>(std::to_underlying(xenos::Register::VGT_HOS_MIN_TESS_LEVEL)) + 1.0f;
  spirv_system_constants_.tessellation_factor_range[1] =
      regs.Get<float>(std::to_underlying(xenos::Register::VGT_HOS_MAX_TESS_LEVEL)) + 1.0f;
  spirv_system_constants_.tessellation_vertex_index_endian = static_cast<u32>(index_endian);
  spirv_system_constants_.tessellation_vertex_index_offset =
      regs[std::to_underlying(xenos::Register::VGT_INDX_OFFSET)];
  spirv_system_constants_.tessellation_vertex_index_min_max[0] =
      regs[std::to_underlying(xenos::Register::VGT_MIN_VTX_INDX)];
  spirv_system_constants_.tessellation_vertex_index_min_max[1] =
      regs[std::to_underlying(xenos::Register::VGT_MAX_VTX_INDX)];
}

#define COMMAND_PROCESSOR MetalCommandProcessor
#include "../pm4_command_processor_implement.h"
#undef COMMAND_PROCESSOR

}  // namespace rex::gpu::metal
