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

#include "gpu/xenos/vulkan/pipeline_cache.h"

#include <chrono>
#include <cstdint>
#include <cstring>
#include <set>

#include <format>
#include <rex/assert.h>
#include <rex/types.h>
#include <filesystem>
#include <rex/logging/log_category.h>
#include <rex/math.h>

#include <rex/hash.h>
#include "gpu/xenos/draw_state.h"

#include <rex/xenos/register.h>
#include "gpu/xenos/pipeline/shader/spirv_builder.h"
#include "gpu/xenos/pipeline/shader/spirv_builtin_geometry_shader.h"
#include "gpu/xenos/pipeline/shader/spirv_compatibility.h"
#include "gpu/xenos/pipeline/shader/spirv_translator.h"
#include "gpu/xenos/vulkan/command_processor.h"
#include "gpu/xenos/vulkan/shader.h"
#include "gpu/xenos/vulkan/shared_memory.h"
#include <rex/xenos/state.h>
#include "gpu/xenos/host/vulkan/vulkan_objects.h"
#include <algorithm>
#include <xxhash.h>
#include <array>
#include <atomic>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#include <rex/platform/perf.h>
#include <rex/platform/file.h>
#include <rex/bit.h>
#include <rex/platform/thread.h>
#include <rex/platform/sync.h>
#include <rex/memory.h>
#include "gpu/xenos/pipeline_priority.h"
#include <rex/string/text.h>
#include <rex/xenos/format.h>
#include <rex/xenos/packet.h>

// Shader bytecode.
namespace shaders {
#include "gpu/xenos/shaders/bytecode/vulkan_spirv/adaptive_quad_hs.h"
#include "gpu/xenos/shaders/bytecode/vulkan_spirv/adaptive_triangle_hs.h"
#include "gpu/xenos/shaders/bytecode/vulkan_spirv/continuous_quad_1cp_hs.h"
#include "gpu/xenos/shaders/bytecode/vulkan_spirv/continuous_quad_4cp_hs.h"
#include "gpu/xenos/shaders/bytecode/vulkan_spirv/continuous_triangle_1cp_hs.h"
#include "gpu/xenos/shaders/bytecode/vulkan_spirv/continuous_triangle_3cp_hs.h"
#include "gpu/xenos/shaders/bytecode/vulkan_spirv/discrete_quad_1cp_hs.h"
#include "gpu/xenos/shaders/bytecode/vulkan_spirv/discrete_quad_4cp_hs.h"
#include "gpu/xenos/shaders/bytecode/vulkan_spirv/discrete_triangle_1cp_hs.h"
#include "gpu/xenos/shaders/bytecode/vulkan_spirv/discrete_triangle_3cp_hs.h"
#include "gpu/xenos/shaders/bytecode/vulkan_spirv/tessellation_adaptive_vs.h"
#include "gpu/xenos/shaders/bytecode/vulkan_spirv/tessellation_indexed_vs.h"
// Placeholder pixel shader for pipeline hot-swap.
#include "gpu/xenos/shaders/bytecode/vulkan_spirv/placeholder_ps.h"
// Ucode interpreter VS placeholder + its debug color pixel shader.
#include "gpu/xenos/shaders/bytecode/vulkan_spirv/placeholder_color_ps.h"
#include "gpu/xenos/shaders/bytecode/vulkan_spirv/ucode_interpreter_vs.h"
}  // namespace shaders

namespace rex::gpu::vulkan {

VulkanPipelineCache::VulkanPipelineCache(VulkanCommandProcessor& command_processor,
                                         const xenos::RegisterFile& register_file,
                                         VulkanRenderTargetCache& render_target_cache,
                                         VkShaderStageFlags guest_shader_vertex_stages,
                                         bool zpd_hybrid_supported)
    : command_processor_(command_processor),
      register_file_(register_file),
      render_target_cache_(render_target_cache),
      guest_shader_vertex_stages_(guest_shader_vertex_stages),
      zpd_hybrid_supported_(zpd_hybrid_supported),
      guest_shader_cache_(*this, register_file, render_target_cache) {}

bool VulkanPipelineCache::IsAsyncCreationAvailable() const {
  return command_processor_.GetXenosSettings().async_shader_compilation.Get() &&
         creation_queue_.has_threads() && placeholder_pixel_shader_ != VK_NULL_HANDLE;
}

void VulkanPipelineCache::AnalyzeShaderUCode(Shader& shader) {
  shader.AnalyzeUcode(ucode_disasm_buffer_,
                      command_processor_.GetXenosSettings().dump_shaders.Get());
}

VulkanPipelineCache::~VulkanPipelineCache() {
  Shutdown();
}

std::unique_ptr<SPIRVShaderTranslator> VulkanPipelineCache::CreateTranslator() const {
  const vulkan::VulkanDevice* const vulkan_device = command_processor_.GetVulkanDevice();
  bool edram_fragment_shader_interlock =
      render_target_cache_.GetPath() == RenderTargetCache::Path::kPixelShaderInterlock;
  const XenosSettings& settings = command_processor_.GetXenosSettings();
  return std::make_unique<SPIRVShaderTranslator>(
      settings, SPIRVShaderTranslator::Features(vulkan_device, settings),
      render_target_cache_.msaa_2x_attachments_supported(),
      render_target_cache_.msaa_2x_no_attachments_supported(), edram_fragment_shader_interlock,
      precise_interpolation_supported(), render_target_cache_.GetDrawResolutionScaleX(),
      render_target_cache_.GetDrawResolutionScaleY());
}

bool VulkanPipelineCache::precise_interpolation_supported() const {
  // The translator gates emission on the device barycentric feature, so the
  // cvar is the only extra control here.
  return command_processor_.GetVulkanSettings().precise_interpolation.Get();
}

bool VulkanPipelineCache::raw_clipping_supported() const {
  const vulkan::VulkanDevice::Properties& device_properties =
      command_processor_.GetVulkanDevice()->GetProperties();
  return device_properties.depthClamp && device_properties.shaderClipDistance;
}

bool VulkanPipelineCache::cull_distances_supported() const {
  return command_processor_.GetVulkanDevice()->GetProperties().shaderCullDistance;
}

bool VulkanPipelineCache::Initialize() {
  const vulkan::VulkanDevice* const vulkan_device = command_processor_.GetVulkanDevice();

  // Cache device features for geometry shader creation.
  const SPIRVShaderTranslator::Features features(vulkan_device);
  spirv_version_ = features.spirv_version;
  signed_zero_inf_nan_preserve_float32_ = features.signed_zero_inf_nan_preserve_float32;
  denorm_flush_to_zero_float32_ = features.denorm_flush_to_zero_float32;
  rounding_mode_rte_float32_ =
      features.rounding_mode_rte_float32 &&
      !command_processor_.GetXenosSettings().spirv_disable_rounding_mode_rte.Get();

  bool edram_fragment_shader_interlock =
      render_target_cache_.GetPath() == RenderTargetCache::Path::kPixelShaderInterlock;

  if (!guest_shader_cache_.Initialize()) {
    return false;
  }

  {
    std::vector<u8> depth_only_fragment_shader_code =
        guest_shader_cache_.translator().CreateDepthOnlyFragmentShader();
    depth_only_fragment_shader_ = vulkan::objects::CreateShaderModule(
        vulkan_device, reinterpret_cast<const u32*>(depth_only_fragment_shader_code.data()),
        depth_only_fragment_shader_code.size());
    if (depth_only_fragment_shader_ == VK_NULL_HANDLE) {
      REXGPU_ERROR(
          "VulkanPipelineCache: Failed to create the depth/stencil-only "
          "fragment shader");
      return false;
    }
  }

  if (edram_fragment_shader_interlock) {
    for (size_t i = 0; i < rex::CountOf(depth_only_fragment_shaders_); ++i) {
      std::vector<u8> depth_only_fragment_shader_code =
          guest_shader_cache_.translator().CreateDepthOnlyFragmentShader(xenos::MSAASamples(i));
      depth_only_fragment_shaders_[i] = vulkan::objects::CreateShaderModule(
          vulkan_device, reinterpret_cast<const u32*>(depth_only_fragment_shader_code.data()),
          depth_only_fragment_shader_code.size());
      if (depth_only_fragment_shaders_[i] == VK_NULL_HANDLE) {
        REXGPU_ERROR(
            "VulkanPipelineCache: Failed to create the {}-sample "
            "depth/stencil-only fragment shader for the fragment shader "
            "interlock render backend implementation",
            UINT32_C(1) << i);
        return false;
      }
      std::vector<u8> viz_survey_fragment_shader_code =
          guest_shader_cache_.translator().CreateDepthOnlyFragmentShader(xenos::MSAASamples(i),
                                                                         true);
      viz_survey_fragment_shaders_[i] = vulkan::objects::CreateShaderModule(
          vulkan_device, reinterpret_cast<const u32*>(viz_survey_fragment_shader_code.data()),
          viz_survey_fragment_shader_code.size());
      if (viz_survey_fragment_shaders_[i] == VK_NULL_HANDLE) {
        REXGPU_ERROR(
            "VulkanPipelineCache: Failed to create the {}-sample VIZ survey "
            "depth-only fragment shader",
            UINT32_C(1) << i);
        return false;
      }
    }
  }

  if (zpd_hybrid_supported_) {
    using DepthStencilMode = SPIRVShaderTranslator::Modification::DepthStencilMode;
    auto build = [&](DepthStencilMode mode, VkShaderModule& out) -> bool {
      std::vector<u8> code =
          guest_shader_cache_.translator().CreateDepthOnlyFragmentShader(mode, true);
      out = vulkan::objects::CreateShaderModule(
          vulkan_device, reinterpret_cast<const u32*>(code.data()), code.size());
      return out != VK_NULL_HANDLE;
    };
    if (!build(DepthStencilMode::kNoModifiers, zpd_total_depth_only_fragment_shader_) ||
        (render_target_cache_.depth_float24_convert_in_pixel_shader() &&
         (!build(DepthStencilMode::kFloat24Truncating,
                 zpd_total_float24_truncate_fragment_shader_) ||
          !build(DepthStencilMode::kFloat24Rounding, zpd_total_float24_round_fragment_shader_)))) {
      REXGPU_ERROR(
          "VulkanPipelineCache: Failed to create a ZPD Total depth-only "
          "fragment shader");
      return false;
    }
  }

  // Substitute fragment shaders for guest depth-only draws when in-PS float24
  // conversion is active - keep the depth buffer's encoding consistent with
  // PS-converted draws (matches the DXBC backend's
  // float24_{truncate,round}_ps).
  // Not on the FSI path - it converts the depth in the EDRAM ROP itself, and
  // the modification keeps the sample count where the mode would be.
  if (!edram_fragment_shader_interlock &&
      render_target_cache_.depth_float24_convert_in_pixel_shader()) {
    using DepthStencilMode = SPIRVShaderTranslator::Modification::DepthStencilMode;
    auto build = [&](DepthStencilMode mode, VkShaderModule& out) -> bool {
      std::vector<u8> code = guest_shader_cache_.translator().CreateDepthOnlyFragmentShader(mode);
      out = vulkan::objects::CreateShaderModule(
          vulkan_device, reinterpret_cast<const u32*>(code.data()), code.size());
      return out != VK_NULL_HANDLE;
    };
    if (!build(DepthStencilMode::kFloat24Truncating, float24_truncate_fragment_shader_) ||
        !build(DepthStencilMode::kFloat24Rounding, float24_round_fragment_shader_)) {
      REXGPU_ERROR(
          "VulkanPipelineCache: Failed to create the float24 substitute "
          "depth-only fragment shaders");
      return false;
    }
  }

  // Create tessellation shaders if tessellation is supported.
  if (vulkan_device->GetProperties().tessellationShader) {
    // Vertex shaders for tessellation.
    tessellation_indexed_vs_ = vulkan::objects::CreateShaderModule(
        vulkan_device, shaders::tessellation_indexed_vs, sizeof(shaders::tessellation_indexed_vs));
    tessellation_adaptive_vs_ =
        vulkan::objects::CreateShaderModule(vulkan_device, shaders::tessellation_adaptive_vs,
                                            sizeof(shaders::tessellation_adaptive_vs));
    // Discrete mode hull shaders.
    discrete_triangle_1cp_hs_ =
        vulkan::objects::CreateShaderModule(vulkan_device, shaders::discrete_triangle_1cp_hs,
                                            sizeof(shaders::discrete_triangle_1cp_hs));
    discrete_triangle_3cp_hs_ =
        vulkan::objects::CreateShaderModule(vulkan_device, shaders::discrete_triangle_3cp_hs,
                                            sizeof(shaders::discrete_triangle_3cp_hs));
    discrete_quad_1cp_hs_ = vulkan::objects::CreateShaderModule(
        vulkan_device, shaders::discrete_quad_1cp_hs, sizeof(shaders::discrete_quad_1cp_hs));
    discrete_quad_4cp_hs_ = vulkan::objects::CreateShaderModule(
        vulkan_device, shaders::discrete_quad_4cp_hs, sizeof(shaders::discrete_quad_4cp_hs));
    // Continuous mode hull shaders.
    continuous_triangle_1cp_hs_ =
        vulkan::objects::CreateShaderModule(vulkan_device, shaders::continuous_triangle_1cp_hs,
                                            sizeof(shaders::continuous_triangle_1cp_hs));
    continuous_triangle_3cp_hs_ =
        vulkan::objects::CreateShaderModule(vulkan_device, shaders::continuous_triangle_3cp_hs,
                                            sizeof(shaders::continuous_triangle_3cp_hs));
    continuous_quad_1cp_hs_ = vulkan::objects::CreateShaderModule(
        vulkan_device, shaders::continuous_quad_1cp_hs, sizeof(shaders::continuous_quad_1cp_hs));
    continuous_quad_4cp_hs_ = vulkan::objects::CreateShaderModule(
        vulkan_device, shaders::continuous_quad_4cp_hs, sizeof(shaders::continuous_quad_4cp_hs));
    // Adaptive mode hull shaders.
    adaptive_triangle_hs_ = vulkan::objects::CreateShaderModule(
        vulkan_device, shaders::adaptive_triangle_hs, sizeof(shaders::adaptive_triangle_hs));
    adaptive_quad_hs_ = vulkan::objects::CreateShaderModule(
        vulkan_device, shaders::adaptive_quad_hs, sizeof(shaders::adaptive_quad_hs));

    // Verify all tessellation shaders were created successfully.
    if (tessellation_indexed_vs_ == VK_NULL_HANDLE || tessellation_adaptive_vs_ == VK_NULL_HANDLE ||
        discrete_triangle_1cp_hs_ == VK_NULL_HANDLE ||
        discrete_triangle_3cp_hs_ == VK_NULL_HANDLE || discrete_quad_1cp_hs_ == VK_NULL_HANDLE ||
        discrete_quad_4cp_hs_ == VK_NULL_HANDLE || continuous_triangle_1cp_hs_ == VK_NULL_HANDLE ||
        continuous_triangle_3cp_hs_ == VK_NULL_HANDLE ||
        continuous_quad_1cp_hs_ == VK_NULL_HANDLE || continuous_quad_4cp_hs_ == VK_NULL_HANDLE ||
        adaptive_triangle_hs_ == VK_NULL_HANDLE || adaptive_quad_hs_ == VK_NULL_HANDLE) {
      REXGPU_WARN(
          "VulkanPipelineCache: Failed to create one or more tessellation "
          "shaders - tessellation will not be available");
    }
  }

  // Create placeholder pixel shader for pipeline hot-swap (stutter reduction).
  placeholder_pixel_shader_ = vulkan::objects::CreateShaderModule(
      vulkan_device, shaders::placeholder_ps, sizeof(shaders::placeholder_ps));
  if (placeholder_pixel_shader_ == VK_NULL_HANDLE) {
    REXGPU_WARN(
        "VulkanPipelineCache: Failed to create placeholder pixel shader - "
        "pipeline hot-swap will not be available");
  }

  // Create the ucode interpreter VS placeholder (and its debug color PS). If it
  // fails, the interpreter is simply not used - the normal placeholder path
  // still applies.
  ucode_interpreter_vs_ = vulkan::objects::CreateShaderModule(
      vulkan_device, shaders::ucode_interpreter_vs, sizeof(shaders::ucode_interpreter_vs));
  if (ucode_interpreter_vs_ == VK_NULL_HANDLE) {
    REXGPU_WARN(
        "VulkanPipelineCache: Failed to create the ucode interpreter vertex "
        "shader - the VS interpreter placeholder will not be available");
  }
  placeholder_color_pixel_shader_ = vulkan::objects::CreateShaderModule(
      vulkan_device, shaders::placeholder_color_ps, sizeof(shaders::placeholder_color_ps));

  // Create Vulkan pipeline cache for faster pipeline creation.
  VkPipelineCacheCreateInfo pipeline_cache_create_info = {};
  pipeline_cache_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
  if (vulkan_device->GetFunctions().vkCreatePipelineCache(vulkan_device->GetDevice(),
                                                          &pipeline_cache_create_info, nullptr,
                                                          &vk_pipeline_cache_) != VK_SUCCESS) {
    REXGPU_WARN("VulkanPipelineCache: Failed to create pipeline cache");
    vk_pipeline_cache_ = VK_NULL_HANDLE;
  }

  u32 logical_processor_count = std::thread::hardware_concurrency();
  if (!logical_processor_count) {
    // Pick some reasonable amount if couldn't determine the number of cores.
    logical_processor_count = 6;
  }
  creation_queue_.Initialize(
      "Vulkan Pipelines",
      [this](const PipelineCreationArguments& creation_arguments,
             SPIRVShaderTranslator* worker_translator) {
        return CreateQueuedPipeline(creation_arguments, worker_translator);
      },
      [this](const PipelineCreationArguments& creation_arguments, VkPipeline pipeline) {
        StoreCreatedPipeline(creation_arguments, pipeline, false);
      },
      [this]() { return guest_shader_cache_.CreateWorkerTranslator(); },
      []([[maybe_unused]] bool busy) {});
  if (command_processor_.GetVulkanSettings().pipeline_creation_threads.Get() != 0) {
    size_t creation_thread_count;
    if (command_processor_.GetVulkanSettings().pipeline_creation_threads.Get() < 0) {
      creation_thread_count = std::max(logical_processor_count * 3 / 4, u32(1));
    } else {
      creation_thread_count =
          std::min(u32(command_processor_.GetVulkanSettings().pipeline_creation_threads.Get()),
                   logical_processor_count);
    }
    creation_queue_.SetThreadCount(creation_thread_count);
  }

  return true;
}

void VulkanPipelineCache::Shutdown() {
  // Shut down shader storage first.
  ShutdownShaderStorage();

  // Shut down all threads, before destroying the pipelines since they may be
  // creating them. Also drops the pending completion callback.
  std::vector<std::pair<PipelineCreationArguments, VkPipeline>> parked = creation_queue_.Shutdown();

  const vulkan::VulkanDevice* const vulkan_device = command_processor_.GetVulkanDevice();
  const vulkan::VulkanDevice::Functions& dfn = vulkan_device->GetFunctions();
  const VkDevice device = vulkan_device->GetDevice();

  // Process any remaining deferred destructions (force destroy all since
  // device should be idle at shutdown).
  {
    std::lock_guard<std::mutex> lock(deferred_destroy_mutex_);
    for (const auto& pipeline_pair : deferred_destroy_pipelines_) {
      if (pipeline_pair.first != VK_NULL_HANDLE) {
        dfn.vkDestroyPipeline(device, pipeline_pair.first, nullptr);
      }
    }
    deferred_destroy_pipelines_.clear();
  }

  // Nothing will publish what the creation threads held back, so destroy it.
  for (const auto& publication : parked) {
    if (publication.second != VK_NULL_HANDLE) {
      dfn.vkDestroyPipeline(device, publication.second, nullptr);
    }
  }

  // Destroy all pipelines.
  last_pipeline_ = nullptr;
  for (const auto& pipeline_pair : pipelines_) {
    if (pipeline_pair.second.pipeline != VK_NULL_HANDLE) {
      dfn.vkDestroyPipeline(device, pipeline_pair.second.pipeline, nullptr);
    }
  }
  pipelines_.clear();

  // Destroy the pipeline cache.
  if (vk_pipeline_cache_ != VK_NULL_HANDLE) {
    dfn.vkDestroyPipelineCache(device, vk_pipeline_cache_, nullptr);
    vk_pipeline_cache_ = VK_NULL_HANDLE;
  }

  // Destroy all internal shaders.
  for (VkShaderModule& depth_only_fragment_shader : depth_only_fragment_shaders_) {
    vulkan::objects::DestroyAndNullHandle(dfn.vkDestroyShaderModule, device,
                                          depth_only_fragment_shader);
  }
  for (VkShaderModule& viz_survey_fragment_shader : viz_survey_fragment_shaders_) {
    vulkan::objects::DestroyAndNullHandle(dfn.vkDestroyShaderModule, device,
                                          viz_survey_fragment_shader);
  }
  vulkan::objects::DestroyAndNullHandle(dfn.vkDestroyShaderModule, device,
                                        depth_only_fragment_shader_);
  vulkan::objects::DestroyAndNullHandle(dfn.vkDestroyShaderModule, device,
                                        zpd_total_depth_only_fragment_shader_);
  vulkan::objects::DestroyAndNullHandle(dfn.vkDestroyShaderModule, device,
                                        zpd_total_float24_truncate_fragment_shader_);
  vulkan::objects::DestroyAndNullHandle(dfn.vkDestroyShaderModule, device,
                                        zpd_total_float24_round_fragment_shader_);
  vulkan::objects::DestroyAndNullHandle(dfn.vkDestroyShaderModule, device,
                                        float24_truncate_fragment_shader_);
  vulkan::objects::DestroyAndNullHandle(dfn.vkDestroyShaderModule, device,
                                        float24_round_fragment_shader_);
  vulkan::objects::DestroyAndNullHandle(dfn.vkDestroyShaderModule, device,
                                        placeholder_pixel_shader_);
  vulkan::objects::DestroyAndNullHandle(dfn.vkDestroyShaderModule, device, ucode_interpreter_vs_);
  vulkan::objects::DestroyAndNullHandle(dfn.vkDestroyShaderModule, device,
                                        placeholder_color_pixel_shader_);
  // Destroy tessellation shaders.
  vulkan::objects::DestroyAndNullHandle(dfn.vkDestroyShaderModule, device,
                                        tessellation_indexed_vs_);
  vulkan::objects::DestroyAndNullHandle(dfn.vkDestroyShaderModule, device,
                                        tessellation_adaptive_vs_);
  vulkan::objects::DestroyAndNullHandle(dfn.vkDestroyShaderModule, device,
                                        discrete_triangle_1cp_hs_);
  vulkan::objects::DestroyAndNullHandle(dfn.vkDestroyShaderModule, device,
                                        discrete_triangle_3cp_hs_);
  vulkan::objects::DestroyAndNullHandle(dfn.vkDestroyShaderModule, device, discrete_quad_1cp_hs_);
  vulkan::objects::DestroyAndNullHandle(dfn.vkDestroyShaderModule, device, discrete_quad_4cp_hs_);
  vulkan::objects::DestroyAndNullHandle(dfn.vkDestroyShaderModule, device,
                                        continuous_triangle_1cp_hs_);
  vulkan::objects::DestroyAndNullHandle(dfn.vkDestroyShaderModule, device,
                                        continuous_triangle_3cp_hs_);
  vulkan::objects::DestroyAndNullHandle(dfn.vkDestroyShaderModule, device, continuous_quad_1cp_hs_);
  vulkan::objects::DestroyAndNullHandle(dfn.vkDestroyShaderModule, device, continuous_quad_4cp_hs_);
  vulkan::objects::DestroyAndNullHandle(dfn.vkDestroyShaderModule, device, adaptive_triangle_hs_);
  vulkan::objects::DestroyAndNullHandle(dfn.vkDestroyShaderModule, device, adaptive_quad_hs_);
  for (const auto& geometry_shader_pair : geometry_shaders_) {
    if (geometry_shader_pair.second != VK_NULL_HANDLE) {
      dfn.vkDestroyShaderModule(device, geometry_shader_pair.second, nullptr);
    }
  }
  geometry_shaders_.clear();

  // Destroy all translated shaders.
  for (auto it : shaders_) {
    delete it.second;
  }
  shaders_.clear();
  texture_binding_layout_map_.clear();
  texture_binding_layouts_.clear();

  // Shut down shader translation.
  guest_shader_cache_.Shutdown();
}

VulkanShader* VulkanPipelineCache::LoadShader(xenos::ShaderType shader_type,
                                              const u32* host_address, u32 dword_count) {
  // Hash the input memory and lookup the shader.
  return LoadShader(shader_type, host_address, dword_count,
                    XXH3_64bits(host_address, dword_count * sizeof(u32)));
}

VulkanShader* VulkanPipelineCache::LoadShader(xenos::ShaderType shader_type,
                                              const u32* host_address, u32 dword_count,
                                              u64 data_hash) {
  auto it = shaders_.find(data_hash);
  if (it != shaders_.end()) {
    // Shader has been previously loaded.
    return it->second;
  }
  // Always create the shader and stash it away.
  // We need to track it even if it fails translation so we know not to try
  // again.
  VulkanShader* shader = new VulkanShader(command_processor_.GetVulkanDevice(), shader_type,
                                          data_hash, host_address, dword_count);
  shaders_.emplace(data_hash, shader);
  return shader;
}

SPIRVShaderTranslator::Modification VulkanPipelineCache::GetCurrentVertexShaderModification(
    const Shader& shader, Shader::HostVertexShaderType host_vertex_shader_type,
    u32 interpolator_mask, bool ps_param_gen_used) const {
  return SPIRVShaderTranslator::Modification(guest_shader_cache_.GetVertexShaderModification(
      shader, host_vertex_shader_type, interpolator_mask, ps_param_gen_used));
}

SPIRVShaderTranslator::Modification VulkanPipelineCache::GetCurrentPixelShaderModification(
    const Shader& shader, u32 interpolator_mask, u32 param_gen_pos,
    xenos::reg::RB_DEPTHCONTROL normalized_depth_control, u32 normalized_color_mask,
    bool apply_polygon_offset_in_shader) const {
  return SPIRVShaderTranslator::Modification(guest_shader_cache_.GetPixelShaderModification(
      shader, interpolator_mask, param_gen_pos, normalized_depth_control, normalized_color_mask,
      apply_polygon_offset_in_shader));
}

bool VulkanPipelineCache::EnsureShadersTranslated(VulkanShader::VulkanTranslation* vertex_shader,
                                                  VulkanShader::VulkanTranslation* pixel_shader,
                                                  SPIRVShaderTranslator* translator) {
  // Edge flags are not supported yet (because polygon primitives are not).
  REX_ASSERT(register_file_.Get<xenos::reg::SQ_PROGRAM_CNTL>().vs_export_mode !=
                 xenos::VertexShaderExportMode::kPosition2VectorsEdge &&
             register_file_.Get<xenos::reg::SQ_PROGRAM_CNTL>().vs_export_mode !=
                 xenos::VertexShaderExportMode::kPosition2VectorsEdgeKill);
  REX_ASSERT(!(register_file_.Get<xenos::reg::SQ_PROGRAM_CNTL>().gen_index_vtx));
  // The shared translator is single-threaded, so background (creation-thread)
  // callers pass their own worker translator. Runtime translation always claims
  // the translation so it happens once even if draw and creation threads race
  // the same modification. The ucode interpreter defers translation entirely by
  // not calling this on the draw thread - the creation thread does it here.
  SPIRVShaderTranslator& used_translator =
      translator ? *translator : guest_shader_cache_.translator();
  if (!vertex_shader->IsTranslated()) {
    vertex_shader->GetShader().AnalyzeUcode(
        ucode_disasm_buffer_, command_processor_.GetXenosSettings().dump_shaders.Get());
    if (!TranslateAnalyzedShader(used_translator, *vertex_shader,
                                 /*use_try_claim=*/true)) {
      REXGPU_ERROR("Failed to translate the vertex shader!");
      return false;
    }
  }
  if (!vertex_shader->IsValid()) {
    // Translation attempted previously, but not valid.
    return false;
  }
  if (pixel_shader != nullptr) {
    if (!pixel_shader->IsTranslated()) {
      pixel_shader->GetShader().AnalyzeUcode(
          ucode_disasm_buffer_, command_processor_.GetXenosSettings().dump_shaders.Get());
      if (!TranslateAnalyzedShader(used_translator, *pixel_shader,
                                   /*use_try_claim=*/true)) {
        REXGPU_ERROR("Failed to translate the pixel shader!");
        return false;
      }
    }
    if (!pixel_shader->IsValid()) {
      // Translation attempted previously, but not valid.
      return false;
    }
  }
  return true;
}

const VulkanPipelineCache::IPipelineLayoutProvider*
VulkanPipelineCache::GetGuestGraphicsPipelineLayout(
    const VulkanShader::VulkanTranslation* vertex_shader,
    const VulkanShader::VulkanTranslation* pixel_shader) {
  // Binding counts come from translation. A shader whose bindings aren't ready
  // yet (being translated on a creation thread) reports 0 - reading its binding
  // vectors here would race the creation thread populating them. That yields
  // the minimal layout; the creation thread recomputes the real one once ready.
  auto texture_count = [](const VulkanShader::VulkanTranslation* translation) -> size_t {
    const VulkanShader& shader = static_cast<const VulkanShader&>(translation->GetShader());
    return shader.bindings_ready() ? shader.GetTextureBindingsAfterTranslation().size() : 0;
  };
  auto sampler_count = [](const VulkanShader::VulkanTranslation* translation) -> size_t {
    const VulkanShader& shader = static_cast<const VulkanShader&>(translation->GetShader());
    return shader.bindings_ready() ? shader.GetSamplerBindingsAfterTranslation().size() : 0;
  };
  return command_processor_.GetPipelineLayout(pixel_shader ? texture_count(pixel_shader) : 0,
                                              pixel_shader ? sampler_count(pixel_shader) : 0,
                                              texture_count(vertex_shader),
                                              sampler_count(vertex_shader));
}

bool VulkanPipelineCache::ConfigurePipeline(
    VulkanShader::VulkanTranslation* vertex_shader, VulkanShader::VulkanTranslation* pixel_shader,
    const PrimitiveProcessor::ProcessingResult& primitive_processing_result,
    xenos::reg::RB_DEPTHCONTROL normalized_depth_control, u32 normalized_color_mask,
    VulkanRenderTargetCache::RenderPassKey render_pass_key, bool zpd_total, bool viz_survey,
    const AsyncPipelinePlan& async_plan, VulkanPipelineCache::Pipeline** pipeline_out) {
#if XE_GPU_FINE_GRAINED_DRAW_SCOPES
  REX_PROFILE_SCOPE("gpu");
#endif  // XE_GPU_FINE_GRAINED_DRAW_SCOPES

  PipelineDescription description;
  if (!GetCurrentStateDescription(vertex_shader, pixel_shader, primitive_processing_result,
                                  normalized_depth_control, normalized_color_mask, render_pass_key,
                                  zpd_total, viz_survey, description)) {
    return false;
  }
  if (last_pipeline_ && last_pipeline_->first == description) {
    *pipeline_out = &last_pipeline_->second;
    return true;
  }
  auto it = pipelines_.find(description);
  if (it != pipelines_.end()) {
    last_pipeline_ = &*it;
    *pipeline_out = &it->second;
    return true;
  }

  // Create the pipeline if not the latest and not already existing. For an
  // interpreter placeholder the shaders aren't translated yet, so their binding
  // counts read as 0 and this yields the minimal (no-texture) layout - the
  // creation thread upgrades it to the real layout after translation.
  // Translation state is read before the layout as a creation thread may
  // finish a shader in between. A shader taken as translated then has its
  // bindings in the layout.
  bool vertex_shader_translated = vertex_shader->IsTranslated();
  bool pixel_shader_translated = pixel_shader && pixel_shader->IsTranslated();
  const IPipelineLayoutProvider* pipeline_layout =
      GetGuestGraphicsPipelineLayout(vertex_shader, pixel_shader);
  if (!pipeline_layout) {
    return false;
  }

  VkShaderModule geometry_shader = VK_NULL_HANDLE;
  if (description.geometry_shader != PipelineGeometryShader::kNone) {
    GeometryShaderKey geometry_shader_key;
    GuestSpirvShaderCache::GetGeometryShaderKey(
        description.geometry_shader, vertex_shader->GetModification(),
        pixel_shader ? pixel_shader->GetModification() : 0, geometry_shader_key);
    geometry_shader = GetGeometryShader(geometry_shader_key);
    if (geometry_shader == VK_NULL_HANDLE) {
      return false;
    }
  }

  VkRenderPass render_pass =
      render_target_cache_.GetPath() == RenderTargetCache::Path::kPixelShaderInterlock
          ? render_target_cache_.GetFragmentShaderInterlockRenderPass()
          : render_target_cache_.GetHostRenderTargetsRenderPass(render_pass_key);
  if (render_pass == VK_NULL_HANDLE) {
    return false;
  }

  auto& pipeline_pair = *pipelines_.emplace(description, Pipeline(pipeline_layout)).first;

  if (storage_writer_.is_active()) {
    VulkanShader& vs = static_cast<VulkanShader&>(vertex_shader->GetShader());
    if (vs.try_set_ucode_storage_index(storage_writer_.storage_index())) {
      shader_storage_file_flush_needed_ = true;
      storage_writer_.QueueShaderWrite(&vs);
    }
    if (pixel_shader) {
      VulkanShader& ps = static_cast<VulkanShader&>(pixel_shader->GetShader());
      if (ps.try_set_ucode_storage_index(storage_writer_.storage_index())) {
        shader_storage_file_flush_needed_ = true;
        storage_writer_.QueueShaderWrite(&ps);
      }
    }

    pipeline_storage_file_flush_needed_ = true;
    PipelineStoredDescription stored_description;
    stored_description.description_hash = description.GetHash();
    std::memcpy(static_cast<void*>(&stored_description.description), &description,
                sizeof(description));
    storage_writer_.QueuePipelineWrite(stored_description);
  }

  // Get tessellation shaders if needed.
  VkShaderModule tessellation_vertex_shader = VK_NULL_HANDLE;
  VkShaderModule tessellation_control_shader = VK_NULL_HANDLE;
  REXGPU_DEBUG("VulkanPipelineCache: ConfigurePipeline tessellation_mode={} patch={}",
               static_cast<u32>(description.tessellation_mode),
               static_cast<u32>(description.tessellation_patch));
  if (description.tessellation_mode != PipelineTessellationMode::kNone) {
    tessellation_vertex_shader = GetTessellationVertexShader(description.tessellation_mode);
    // Determine if we should use multi-control-point hull shaders.
    // For adaptive mode, we always use multi-control-point (per-edge factors).
    // For discrete/continuous, the host vertex shader type determines this.
    bool use_control_point_count =
        (description.tessellation_mode == PipelineTessellationMode::kAdaptive);
    tessellation_control_shader = GetTessellationControlShader(
        description.tessellation_mode, description.tessellation_patch, use_control_point_count);
    if (tessellation_vertex_shader == VK_NULL_HANDLE ||
        tessellation_control_shader == VK_NULL_HANDLE) {
      REXGPU_ERROR(
          "VulkanPipelineCache: Failed to get tessellation shaders for mode {} "
          "patch {}",
          static_cast<u32>(description.tessellation_mode),
          static_cast<u32>(description.tessellation_patch));
      return false;
    }
  }

  // A pipeline that doesn't exist yet follows the plan.
  if (async_plan.async) {
    // Create the stand-in placeholder now and queue the real pipeline
    // (translate + create) on a creation thread. Without a placeholder the
    // caller skips the draw until the real pipeline is ready. The pipeline
    // layout starts minimal (0 texture counts from untranslated shaders) and is
    // upgraded to the real one on the creation thread.
    bool use_interpreter = async_plan.stand_in == AsyncPipelinePlan::StandIn::kInterpreter;
    pipeline_pair.second.uses_interpreter.store(use_interpreter, std::memory_order_release);
    // The real vertex shader stands in only if it was translated before the
    // layout was picked.
    bool make_placeholder =
        use_interpreter || (async_plan.stand_in == AsyncPipelinePlan::StandIn::kRealVertexShader &&
                            vertex_shader_translated);
    if (make_placeholder) {
      // Set is_placeholder BEFORE creating the pipeline to avoid a race with
      // the creation thread checking this flag.
      pipeline_pair.second.is_placeholder.store(true, std::memory_order_release);
      PipelineCreationArguments placeholder_args;
      placeholder_args.pipeline = &pipeline_pair;
      placeholder_args.vertex_shader = vertex_shader;
      placeholder_args.pixel_shader = nullptr;  // Will use placeholder PS
      placeholder_args.geometry_shader = geometry_shader;
      placeholder_args.tessellation_vertex_shader = tessellation_vertex_shader;
      placeholder_args.tessellation_control_shader = tessellation_control_shader;
      placeholder_args.render_pass = render_pass;
      placeholder_args.render_pass_key = render_pass_key;
      bool placeholder_created =
          use_interpreter ? EnsurePipelineCreatedWithInterpreterPlaceholder(placeholder_args)
                          : EnsurePipelineCreatedWithPlaceholder(placeholder_args);
      if (placeholder_created) {
        if (use_interpreter) {
          REXGPU_INFO(
              "VS interpreter placeholder created (interpreter VS + no-op PS): "
              "VS {:016X}, PS {:016X}",
              vertex_shader->GetShader().GetUcodeDataHash(),
              pixel_shader ? pixel_shader->GetShader().GetUcodeDataHash() : 0);
        }
      } else {
        REXGPU_WARN(
            "VS {} placeholder FAILED to create - dropping draws until the "
            "real "
            "pipeline is ready: VS {:016X}, PS {:016X}",
            use_interpreter ? "interpreter" : "real-VS",
            vertex_shader->GetShader().GetUcodeDataHash(),
            pixel_shader ? pixel_shader->GetShader().GetUcodeDataHash() : 0);
        // No placeholder - fall through to queue-only (drop until ready).
        pipeline_pair.second.is_placeholder.store(false, std::memory_order_release);
        pipeline_pair.second.uses_interpreter.store(false, std::memory_order_release);
      }
    }

    // Queue the real pipeline creation in the background.
    PipelineCreationArguments creation_arguments;
    creation_arguments.pipeline = &pipeline_pair;
    creation_arguments.vertex_shader = vertex_shader;
    creation_arguments.pixel_shader = pixel_shader;
    creation_arguments.geometry_shader = geometry_shader;
    creation_arguments.tessellation_vertex_shader = tessellation_vertex_shader;
    creation_arguments.tessellation_control_shader = tessellation_control_shader;
    creation_arguments.render_pass = render_pass;
    creation_arguments.render_pass_key = render_pass_key;
    pipeline_pair.second.creation_pending.store(true, std::memory_order_relaxed);
    creation_queue_.Push(creation_arguments);
  } else {
    // Sync mode (no creation threads / async off / no pixel shader without
    // async_shader_skip_draws / storage warm-up / no stand-in allowed):
    // translate on this thread and create the pipeline immediately.
    if (!vertex_shader_translated || (pixel_shader && !pixel_shader_translated)) {
      if (!EnsureShadersTranslated(vertex_shader, pixel_shader)) {
        return false;
      }
      const IPipelineLayoutProvider* real_layout =
          GetGuestGraphicsPipelineLayout(vertex_shader, pixel_shader);
      if (!real_layout) {
        return false;
      }
      pipeline_pair.second.pipeline_layout.store(real_layout, std::memory_order_release);
    }
    PipelineCreationArguments creation_arguments;
    creation_arguments.pipeline = &pipeline_pair;
    creation_arguments.vertex_shader = vertex_shader;
    creation_arguments.pixel_shader = pixel_shader;
    creation_arguments.geometry_shader = geometry_shader;
    creation_arguments.tessellation_vertex_shader = tessellation_vertex_shader;
    creation_arguments.tessellation_control_shader = tessellation_control_shader;
    creation_arguments.render_pass = render_pass;
    creation_arguments.render_pass_key = render_pass_key;
    if (!EnsurePipelineCreated(creation_arguments)) {
      return false;
    }
  }

  last_pipeline_ = &pipeline_pair;
  *pipeline_out = &pipeline_pair.second;
  return true;
}

void VulkanPipelineCache::EndSubmission() {
  if (shader_storage_file_flush_needed_ || pipeline_storage_file_flush_needed_) {
    storage_writer_.RequestFlush(shader_storage_file_flush_needed_,
                                 pipeline_storage_file_flush_needed_);
    shader_storage_file_flush_needed_ = false;
    pipeline_storage_file_flush_needed_ = false;
  }

  // Release placeholder pipelines the GPU is now done with.
  ProcessDeferredDestructions();
  // Pipeline creation isn't awaited. Draws use a placeholder or skip until it's
  // done.
  creation_queue_.Notify();
}

void VulkanPipelineCache::ExpeditePipeline(Pipeline* pipeline) {
  creation_queue_.Expedite(
      [pipeline](const PipelineCreationArguments& request) {
        return &request.pipeline->second == pipeline;
      },
      &guest_shader_cache_.translator());
}

VkPipeline VulkanPipelineCache::CreateQueuedPipeline(
    const PipelineCreationArguments& creation_arguments, SPIRVShaderTranslator* worker_translator) {
  VkPipeline created_pipeline = VK_NULL_HANDLE;
  const char* failed_stage = nullptr;
  if (!EnsureShadersTranslated(creation_arguments.vertex_shader, creation_arguments.pixel_shader,
                               worker_translator)) {
    failed_stage = "shader translation";
  } else {
    // An async pipeline's layout was picked on the draw thread from the
    // shaders translated by then, which may not be all of them. Now that they
    // are, compute the real layout before creating the real pipeline.
    const IPipelineLayoutProvider* real_layout = GetGuestGraphicsPipelineLayout(
        creation_arguments.vertex_shader, creation_arguments.pixel_shader);
    if (real_layout) {
      creation_arguments.pipeline->second.pipeline_layout.store(real_layout,
                                                                std::memory_order_release);
    }
    if (!EnsurePipelineCreated(creation_arguments, VK_NULL_HANDLE, VK_NULL_HANDLE,
                               &created_pipeline)) {
      failed_stage = "pipeline creation";
    }
  }
  if (failed_stage) {
    // Many of EnsurePipelineCreated's failure paths log nothing, so this is
    // the only trace of what went wrong for most of them.
    REXGPU_ERROR("Queued {} failed (VS {:016X}, PS {:016X})", failed_stage,
                 creation_arguments.vertex_shader->GetShader().GetUcodeDataHash(),
                 creation_arguments.pixel_shader
                     ? creation_arguments.pixel_shader->GetShader().GetUcodeDataHash()
                     : 0);
  }
  return created_pipeline;
}

bool VulkanPipelineCache::TranslateAnalyzedShader(SPIRVShaderTranslator& translator,
                                                  VulkanShader::VulkanTranslation& translation,
                                                  bool use_try_claim) {
  VulkanShader& shader = static_cast<VulkanShader&>(translation.GetShader());

  // Perform translation (optimization is already disabled in translator
  // constructor). If this fails the shader will be marked as invalid and
  // ignored later. The translation object is not thread-safe, so when draw and
  // creation threads can both reach the same modification, claim it so it's
  // translated exactly once and the loser waits for the winner.
  if (!translation.IsTranslated()) {
    bool should_translate = true;
    if (use_try_claim) {
      should_translate = translation.TryClaimTranslation();
      if (!should_translate) {
        while (!translation.IsTranslated()) {
          rex::platform::MaybeYield();
        }
      }
    }
    if (should_translate) {
      CreationQueue::BusyScope busy_scope(creation_queue_);
      bool profile = command_processor_.GetXenosSettings().shader_profiling.Get();
      std::chrono::steady_clock::time_point spirv_gen_start;
      if (profile) {
        spirv_gen_start = std::chrono::steady_clock::now();
      }
      if (!translator.TranslateAnalyzedShader(translation)) {
        REXGPU_ERROR("Shader {:016X} translation failed; marking as ignored",
                     shader.GetUcodeDataHash());
        return false;
      }
      if (profile) {
        REXGPU_INFO("shader_profiling: {} {:016X} ucode->SPIR-V {:.3f} ms {} B SPIR-V",
                    shader.GetType() == xenos::ShaderType::kVertex ? "vertex" : "pixel",
                    shader.GetUcodeDataHash(),
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                              spirv_gen_start)
                        .count(),
                    translation.GetTranslatedBinary().size());
      }
    }
  }

  if (translation.GetOrCreateShaderModule() == VK_NULL_HANDLE) {
    return false;
  }

  // Dump shader files if desired.
  if (!command_processor_.GetXenosSettings().dump_shaders.Get().empty()) {
    translation.DumpTranslation(command_processor_.GetXenosSettings().dump_shaders.Get(), "vulkan");
  }

  // Set up the texture binding layout.
  if (shader.EnterBindingLayoutUserUIDSetup()) {
    // texture_binding_layout_map_ / texture_binding_layouts_ are shared and may
    // be mutated concurrently now that pixel shaders (which can have textures)
    // are translated on multiple creation threads for deferred interpreter
    // draws.
    std::lock_guard<std::mutex> layout_lock(layouts_mutex_);
    // Obtain the unique IDs of the binding layout if there are any texture
    // bindings, for invalidation in the command processor.
    size_t texture_binding_layout_uid = kLayoutUIDEmpty;
    const std::vector<VulkanShader::TranslatedTextureBinding>& texture_bindings =
        shader.GetTextureBindingsAfterTranslation();
    size_t texture_binding_count = texture_bindings.size();
    if (texture_binding_count) {
      size_t texture_binding_layout_bytes =
          texture_binding_count * sizeof(*texture_bindings.data());
      u64 texture_binding_layout_hash =
          XXH3_64bits(texture_bindings.data(), texture_binding_layout_bytes);
      auto found_range = texture_binding_layout_map_.equal_range(texture_binding_layout_hash);
      for (auto it = found_range.first; it != found_range.second; ++it) {
        if (it->second.vector_span_length == texture_binding_count &&
            !std::memcmp(texture_binding_layouts_.data() + it->second.vector_span_offset,
                         texture_bindings.data(), texture_binding_layout_bytes)) {
          texture_binding_layout_uid = it->second.uid;
          break;
        }
      }
      if (texture_binding_layout_uid == kLayoutUIDEmpty) {
        static_assert(kLayoutUIDEmpty == 0,
                      "Layout UID is size + 1 because it's assumed that 0 is the UID for "
                      "an empty layout");
        texture_binding_layout_uid = texture_binding_layout_map_.size() + 1;
        LayoutUID new_uid;
        new_uid.uid = texture_binding_layout_uid;
        new_uid.vector_span_offset = texture_binding_layouts_.size();
        new_uid.vector_span_length = texture_binding_count;
        texture_binding_layouts_.resize(new_uid.vector_span_offset + texture_binding_count);
        std::memcpy(texture_binding_layouts_.data() + new_uid.vector_span_offset,
                    texture_bindings.data(), texture_binding_layout_bytes);
        texture_binding_layout_map_.emplace(texture_binding_layout_hash, new_uid);
      }
    }
    shader.SetTextureBindingLayoutUserUID(texture_binding_layout_uid);

    // Use the sampler count for samplers because it's the only thing that must
    // be the same for layouts to be compatible in this case
    // (instruction-specified parameters are used as overrides for creating
    // actual samplers).
    static_assert(kLayoutUIDEmpty == 0,
                  "Empty layout UID is assumed to be 0 because for bindful samplers, the "
                  "UID is their count");
    shader.SetSamplerBindingLayoutUserUID(shader.GetSamplerBindingsAfterTranslation().size());
  }

  return true;
}

void VulkanPipelineCache::TranslateShadersForStorage(
    const std::set<std::pair<u64, u64>>& translations_needed, bool edram_fsi_used) {
  u64 translation_start = rex::Clock::GetHostTickCount();

  std::vector<std::pair<VulkanShader*, u64>> translations_to_do;
  translations_to_do.reserve(translations_needed.size());
  for (const auto& needed : translations_needed) {
    auto shader_it = shaders_.find(needed.first);
    if (shader_it == shaders_.end()) {
      continue;
    }
    VulkanShader* shader = shader_it->second;
    // Translation needs the ucode analyzed, which the storage load did only for
    // the shaders it read this time.
    if (!shader->IsUcodeAnalyzed()) {
      shader->AnalyzeUcode(ucode_disasm_buffer_,
                           command_processor_.GetXenosSettings().dump_shaders.Get());
    }
    VulkanShader::VulkanTranslation* translation = static_cast<VulkanShader::VulkanTranslation*>(
        shader->GetOrCreateTranslation(needed.second));
    if (translation && !translation->IsTranslated()) {
      translations_to_do.emplace_back(shader, needed.second);
    }
  }

  if (translations_to_do.empty()) {
    return;
  }

  std::atomic<size_t> translation_index{0};
  std::atomic<size_t> translations_completed{0};

  const vulkan::VulkanDevice* vulkan_device = command_processor_.GetVulkanDevice();
  bool msaa_2x_attachments = render_target_cache_.msaa_2x_attachments_supported();
  bool msaa_2x_no_attachments = render_target_cache_.msaa_2x_no_attachments_supported();
  u32 draw_res_x = render_target_cache_.GetDrawResolutionScaleX();
  u32 draw_res_y = render_target_cache_.GetDrawResolutionScaleY();
  bool precise_interpolation = precise_interpolation_supported();

  auto translate_function = [this, &translations_to_do, &translation_index, &translations_completed,
                             vulkan_device, msaa_2x_attachments, msaa_2x_no_attachments,
                             edram_fsi_used, precise_interpolation, draw_res_x, draw_res_y]() {
    // Each thread needs its own translator.
    const XenosSettings& settings = command_processor_.GetXenosSettings();
    SPIRVShaderTranslator translator(
        settings, SPIRVShaderTranslator::Features(vulkan_device, settings), msaa_2x_attachments,
        msaa_2x_no_attachments, edram_fsi_used, precise_interpolation, draw_res_x, draw_res_y);

    while (true) {
      size_t index = translation_index.fetch_add(1);
      if (index >= translations_to_do.size()) {
        break;
      }
      VulkanShader* shader = translations_to_do[index].first;
      u64 modification = translations_to_do[index].second;
      VulkanShader::VulkanTranslation* translation =
          static_cast<VulkanShader::VulkanTranslation*>(shader->GetTranslation(modification));
      if (translation && !translation->IsTranslated()) {
        if (TranslateAnalyzedShader(translator, *translation)) {
          translations_completed.fetch_add(1);
        }
      }
    }
  };

  size_t thread_count = 0;
  if (command_processor_.GetVulkanSettings().pipeline_creation_threads.Get() != 0) {
    u32 logical_processor_count = std::max(u32(1), std::thread::hardware_concurrency());
    if (command_processor_.GetVulkanSettings().pipeline_creation_threads.Get() < 0) {
      thread_count = std::max(logical_processor_count * 3 / 4, u32(1));
    } else {
      thread_count =
          std::min(u32(command_processor_.GetVulkanSettings().pipeline_creation_threads.Get()),
                   logical_processor_count);
    }
    thread_count = std::min(thread_count, translations_to_do.size());
  }

  std::vector<std::unique_ptr<rex::platform::Thread>> translation_threads;
  for (size_t i = 0; i < thread_count; ++i) {
    auto thread = rex::platform::Thread::Create({}, translate_function);
    if (thread) {
      thread->SetName("Shader Translation");
      translation_threads.push_back(std::move(thread));
    }
  }

  // Main thread also participates.
  translate_function();

  for (auto& thread : translation_threads) {
    rex::platform::Wait(thread.get(), false);
  }

  REXGPU_INFO("Translated {} shaders in {} ms", translations_completed.load(),
              (rex::Clock::GetHostTickCount() - translation_start) * 1000 /
                  rex::Clock::GetHostTickFrequency());
}

void VulkanPipelineCache::WritePipelineRenderTargetDescription(
    xenos::reg::RB_BLENDCONTROL blend_control, u32 write_mask,
    PipelineRenderTarget& render_target_out) const {
  if (write_mask) {
    REX_ASSERT(!(write_mask & ~u32(0b1111)));
    // 32 because of 0x1F mask, for safety (all unknown to zero).
    static constexpr PipelineBlendFactor kBlendFactorMap[32] = {
        /*  0 */ PipelineBlendFactor::kZero,
        /*  1 */ PipelineBlendFactor::kOne,
        /*  2 */ PipelineBlendFactor::kZero,  // ?
        /*  3 */ PipelineBlendFactor::kZero,  // ?
        /*  4 */ PipelineBlendFactor::kSrcColor,
        /*  5 */ PipelineBlendFactor::kOneMinusSrcColor,
        /*  6 */ PipelineBlendFactor::kSrcAlpha,
        /*  7 */ PipelineBlendFactor::kOneMinusSrcAlpha,
        /*  8 */ PipelineBlendFactor::kDstColor,
        /*  9 */ PipelineBlendFactor::kOneMinusDstColor,
        /* 10 */ PipelineBlendFactor::kDstAlpha,
        /* 11 */ PipelineBlendFactor::kOneMinusDstAlpha,
        /* 12 */ PipelineBlendFactor::kConstantColor,
        /* 13 */ PipelineBlendFactor::kOneMinusConstantColor,
        /* 14 */ PipelineBlendFactor::kConstantAlpha,
        /* 15 */ PipelineBlendFactor::kOneMinusConstantAlpha,
        /* 16 */ PipelineBlendFactor::kSrcAlphaSaturate,
    };
    // Like kBlendFactorMap, but with the color factors changed to their alpha
    // equivalents. Alpha is scalar, so hardware treats a _COLOR factor in the
    // alpha slot as the matching _ALPHA factor.
    static constexpr PipelineBlendFactor kBlendFactorAlphaMap[32] = {
        /*  0 */ PipelineBlendFactor::kZero,
        /*  1 */ PipelineBlendFactor::kOne,
        /*  2 */ PipelineBlendFactor::kZero,  // ?
        /*  3 */ PipelineBlendFactor::kZero,  // ?
        /*  4 */ PipelineBlendFactor::kSrcAlpha,
        /*  5 */ PipelineBlendFactor::kOneMinusSrcAlpha,
        /*  6 */ PipelineBlendFactor::kSrcAlpha,
        /*  7 */ PipelineBlendFactor::kOneMinusSrcAlpha,
        /*  8 */ PipelineBlendFactor::kDstAlpha,
        /*  9 */ PipelineBlendFactor::kOneMinusDstAlpha,
        /* 10 */ PipelineBlendFactor::kDstAlpha,
        /* 11 */ PipelineBlendFactor::kOneMinusDstAlpha,
        /* 12 */ PipelineBlendFactor::kConstantAlpha,
        /* 13 */ PipelineBlendFactor::kOneMinusConstantAlpha,
        /* 14 */ PipelineBlendFactor::kConstantAlpha,
        /* 15 */ PipelineBlendFactor::kOneMinusConstantAlpha,
        /* 16 */ PipelineBlendFactor::kSrcAlphaSaturate,
    };
    render_target_out.src_color_blend_factor = kBlendFactorMap[u32(blend_control.color_srcblend)];
    render_target_out.dst_color_blend_factor = kBlendFactorMap[u32(blend_control.color_destblend)];
    render_target_out.color_blend_op = blend_control.color_comb_fcn;
    render_target_out.src_alpha_blend_factor =
        kBlendFactorAlphaMap[u32(blend_control.alpha_srcblend)];
    render_target_out.dst_alpha_blend_factor =
        kBlendFactorAlphaMap[u32(blend_control.alpha_destblend)];
    render_target_out.alpha_blend_op = blend_control.alpha_comb_fcn;
    if (!command_processor_.GetVulkanDevice()->GetProperties().constantAlphaColorBlendFactors) {
      if (blend_control.color_srcblend == xenos::BlendFactor::kConstantAlpha) {
        render_target_out.src_color_blend_factor = PipelineBlendFactor::kConstantColor;
      } else if (blend_control.color_srcblend == xenos::BlendFactor::kOneMinusConstantAlpha) {
        render_target_out.src_color_blend_factor = PipelineBlendFactor::kOneMinusConstantColor;
      }
      if (blend_control.color_destblend == xenos::BlendFactor::kConstantAlpha) {
        render_target_out.dst_color_blend_factor = PipelineBlendFactor::kConstantColor;
      } else if (blend_control.color_destblend == xenos::BlendFactor::kOneMinusConstantAlpha) {
        render_target_out.dst_color_blend_factor = PipelineBlendFactor::kOneMinusConstantColor;
      }
    }
  } else {
    render_target_out.src_color_blend_factor = PipelineBlendFactor::kOne;
    render_target_out.dst_color_blend_factor = PipelineBlendFactor::kZero;
    render_target_out.color_blend_op = xenos::BlendOp::kAdd;
    render_target_out.src_alpha_blend_factor = PipelineBlendFactor::kOne;
    render_target_out.dst_alpha_blend_factor = PipelineBlendFactor::kZero;
    render_target_out.alpha_blend_op = xenos::BlendOp::kAdd;
  }
  render_target_out.color_write_mask = write_mask;
}

bool VulkanPipelineCache::GetCurrentStateDescription(
    const VulkanShader::VulkanTranslation* vertex_shader,
    const VulkanShader::VulkanTranslation* pixel_shader,
    const PrimitiveProcessor::ProcessingResult& primitive_processing_result,
    xenos::reg::RB_DEPTHCONTROL normalized_depth_control, u32 normalized_color_mask,
    VulkanRenderTargetCache::RenderPassKey render_pass_key, bool zpd_total, bool viz_survey,
    PipelineDescription& description_out) const {
  description_out.Reset();

  const vulkan::VulkanDevice::Properties& device_properties =
      command_processor_.GetVulkanDevice()->GetProperties();

  const xenos::RegisterFile& regs = register_file_;
  auto pa_su_sc_mode_cntl = regs.Get<xenos::reg::PA_SU_SC_MODE_CNTL>();

  description_out.vertex_shader_hash = vertex_shader->GetShader().GetUcodeDataHash();
  description_out.vertex_shader_modification = vertex_shader->GetModification();
  if (pixel_shader) {
    description_out.pixel_shader_hash = pixel_shader->GetShader().GetUcodeDataHash();
    description_out.pixel_shader_modification = pixel_shader->GetModification();
  }
  description_out.render_pass_key = render_pass_key;
  description_out.zpd_total = u32(zpd_total);
  description_out.viz_survey =
      u32(viz_survey &&
          render_target_cache_.GetPath() == RenderTargetCache::Path::kPixelShaderInterlock);

  // TODO(Triang3l): Implement primitive types currently using geometry shaders
  // without them.
  PipelineGeometryShader geometry_shader = PipelineGeometryShader::kNone;
  PipelinePrimitiveTopology primitive_topology;

  // Handle tessellated and non-tessellated draws separately, like D3D12.
  if (primitive_processing_result.IsTessellated()) {
    // Tessellation is enabled - use patch list topology.
    primitive_topology = PipelinePrimitiveTopology::kPatchList;

    // Get tessellation mode from registers.
    auto vgt_hos_cntl = regs.Get<xenos::reg::VGT_HOS_CNTL>();
    switch (vgt_hos_cntl.tess_mode) {
      case xenos::TessellationMode::kDiscrete:
        description_out.tessellation_mode = PipelineTessellationMode::kDiscrete;
        break;
      case xenos::TessellationMode::kContinuous:
        description_out.tessellation_mode = PipelineTessellationMode::kContinuous;
        break;
      case xenos::TessellationMode::kAdaptive:
        description_out.tessellation_mode = PipelineTessellationMode::kAdaptive;
        break;
      default:
        // Unknown tessellation mode, fall back to discrete.
        description_out.tessellation_mode = PipelineTessellationMode::kDiscrete;
        break;
    }

    // Determine patch type based on primitive type.
    switch (primitive_processing_result.host_primitive_type) {
      case xenos::PrimitiveType::kTriangleList:
      case xenos::PrimitiveType::kTrianglePatch:
        description_out.tessellation_patch = PipelineTessellationPatchType::kTriangle;
        break;
      case xenos::PrimitiveType::kQuadList:
      case xenos::PrimitiveType::kQuadPatch:
        description_out.tessellation_patch = PipelineTessellationPatchType::kQuad;
        break;
      default:
        REXGPU_ERROR("VulkanPipelineCache: Unsupported tessellated primitive type {}",
                     u32(primitive_processing_result.host_primitive_type));
        return false;
    }
  } else {
    // Non-tessellated draw.
    switch (primitive_processing_result.host_primitive_type) {
      case xenos::PrimitiveType::kPointList:
        geometry_shader = PipelineGeometryShader::kPointList;
        primitive_topology = PipelinePrimitiveTopology::kPointList;
        break;
      case xenos::PrimitiveType::kLineList:
      case xenos::PrimitiveType::kLineStrip:
        // Host lines are 1 host pixel wide, expand them to 1 guest pixel when
        // the draw is resolution-scaled. Without geometry shaders, lines stay
        // thin rather than being dropped.
        if (device_properties.geometryShader && (render_target_cache_.GetDrawScaleX() > 1 ||
                                                 render_target_cache_.GetDrawScaleY() > 1)) {
          geometry_shader = PipelineGeometryShader::kLineList;
        }
        primitive_topology =
            primitive_processing_result.host_primitive_type == xenos::PrimitiveType::kLineList
                ? PipelinePrimitiveTopology::kLineList
                : PipelinePrimitiveTopology::kLineStrip;
        break;
      case xenos::PrimitiveType::kTriangleList:
        primitive_topology = PipelinePrimitiveTopology::kTriangleList;
        break;
      case xenos::PrimitiveType::kTriangleFan:
        // The check should be performed at primitive processing time.
        REX_ASSERT(device_properties.triangleFans);
        primitive_topology = PipelinePrimitiveTopology::kTriangleFan;
        break;
      case xenos::PrimitiveType::kTriangleStrip:
        primitive_topology = PipelinePrimitiveTopology::kTriangleStrip;
        break;
      case xenos::PrimitiveType::kRectangleList:
        // Only use geometry shader if not using the fallback AsTriangleStrip
        // vertex shader type (which is used when geometry shaders aren't
        // supported).
        if (primitive_processing_result.host_vertex_shader_type !=
            Shader::HostVertexShaderType::kRectangleListAsTriangleStrip) {
          geometry_shader = PipelineGeometryShader::kRectangleList;
        }
        primitive_topology = PipelinePrimitiveTopology::kTriangleList;
        break;
      case xenos::PrimitiveType::kQuadList:
        geometry_shader = PipelineGeometryShader::kQuadList;
        primitive_topology = PipelinePrimitiveTopology::kLineListWithAdjacency;
        break;
      default:
        // TODO(Triang3l): Remaining primitive types.
        return false;
    }
  }
  description_out.geometry_shader = geometry_shader;
  description_out.primitive_topology = primitive_topology;
  description_out.primitive_restart = primitive_processing_result.host_primitive_reset_enabled;

  description_out.depth_clamp_enable =
      device_properties.depthClamp &&
      draw_state::IsDepthClampedAtZPlanes(regs, raw_clipping_supported());

  // TODO(Triang3l): Tessellation.
  bool primitive_polygonal = draw_state::IsPrimitivePolygonal(regs);
  if (primitive_polygonal) {
    // Vulkan only allows the polygon mode to be set for both faces - pick the
    // most special one (more likely to represent the developer's deliberate
    // intentions - fill is very generic, wireframe is common in debug, points
    // are for pretty unusual things, but closer to debug purposes too - on the
    // Xenos, points have the lowest register value and triangles have the
    // highest) based on which faces are not culled.
    bool cull_front = pa_su_sc_mode_cntl.cull_front;
    bool cull_back = pa_su_sc_mode_cntl.cull_back;
    description_out.cull_front = cull_front;
    description_out.cull_back = cull_back;
    if (device_properties.fillModeNonSolid) {
      xenos::PolygonType polygon_type = xenos::PolygonType::kTriangles;
      if (!cull_front) {
        polygon_type = std::min(polygon_type, pa_su_sc_mode_cntl.polymode_front_ptype);
      }
      if (!cull_back) {
        polygon_type = std::min(polygon_type, pa_su_sc_mode_cntl.polymode_back_ptype);
      }
      if (pa_su_sc_mode_cntl.poly_mode != xenos::PolygonModeEnable::kDualMode) {
        polygon_type = xenos::PolygonType::kTriangles;
      }
      switch (polygon_type) {
        case xenos::PolygonType::kPoints:
          // When points are not supported, use lines instead, preserving
          // debug-like purpose.
          description_out.polygon_mode = device_properties.pointPolygons
                                             ? PipelinePolygonMode::kPoint
                                             : PipelinePolygonMode::kLine;
          break;
        case xenos::PolygonType::kLines:
          description_out.polygon_mode = PipelinePolygonMode::kLine;
          break;
        case xenos::PolygonType::kTriangles:
          description_out.polygon_mode = PipelinePolygonMode::kFill;
          break;
        default:
          REX_UNHANDLED_CASE(polygon_type);
          return false;
      }
    } else {
      description_out.polygon_mode = PipelinePolygonMode::kFill;
    }
    description_out.front_face_clockwise = pa_su_sc_mode_cntl.face != 0;
  } else {
    description_out.polygon_mode = PipelinePolygonMode::kFill;
  }

  if (render_target_cache_.GetPath() == RenderTargetCache::Path::kHostRenderTargets) {
    if (render_pass_key.depth_and_color_used & 1) {
      if (normalized_depth_control.z_enable) {
        description_out.depth_write_enable = normalized_depth_control.z_write_enable;
        description_out.depth_compare_op = normalized_depth_control.zfunc;
      } else {
        description_out.depth_compare_op = xenos::CompareFunction::kAlways;
      }
      if (normalized_depth_control.stencil_enable) {
        description_out.stencil_test_enable = 1;
        description_out.stencil_front_fail_op = normalized_depth_control.stencilfail;
        description_out.stencil_front_pass_op = normalized_depth_control.stencilzpass;
        description_out.stencil_front_depth_fail_op = normalized_depth_control.stencilzfail;
        description_out.stencil_front_compare_op = normalized_depth_control.stencilfunc;
        if (primitive_polygonal && normalized_depth_control.backface_enable) {
          description_out.stencil_back_fail_op = normalized_depth_control.stencilfail_bf;
          description_out.stencil_back_pass_op = normalized_depth_control.stencilzpass_bf;
          description_out.stencil_back_depth_fail_op = normalized_depth_control.stencilzfail_bf;
          description_out.stencil_back_compare_op = normalized_depth_control.stencilfunc_bf;
        } else {
          description_out.stencil_back_fail_op = description_out.stencil_front_fail_op;
          description_out.stencil_back_pass_op = description_out.stencil_front_pass_op;
          description_out.stencil_back_depth_fail_op = description_out.stencil_front_depth_fail_op;
          description_out.stencil_back_compare_op = description_out.stencil_front_compare_op;
        }
      }
    }

    // Color blending and write masks (filled only for the attachments present
    // in the render pass object).
    u32 render_pass_color_rts = render_pass_key.depth_and_color_used >> 1;
    REX_ASSERT(device_properties.independentBlend);
    u32 render_pass_color_rts_remaining = render_pass_color_rts;
    u32 color_rt_index;
    while (rex::bit_scan_forward(render_pass_color_rts_remaining, &color_rt_index)) {
      render_pass_color_rts_remaining &= ~(u32(1) << color_rt_index);
      WritePipelineRenderTargetDescription(
          regs.Get<xenos::reg::RB_BLENDCONTROL>(
              xenos::reg::RB_BLENDCONTROL::kRTRegisterIndices[color_rt_index]),
          (normalized_color_mask >> (color_rt_index * 4)) & 0b1111,
          description_out.render_targets[color_rt_index]);
    }
  }

  return true;
}

bool VulkanPipelineCache::ArePipelineRequirementsMet(const PipelineDescription& description) const {
  if (description.zpd_total && !zpd_hybrid_supported_) {
    return false;
  }
  if (description.viz_survey &&
      viz_survey_fragment_shaders_[size_t(description.render_pass_key.msaa_samples)] ==
          VK_NULL_HANDLE) {
    return false;
  }

  SPIRVShaderTranslator::Modification vertex_shader_modification(
      description.vertex_shader_modification);
  VkShaderStageFlags vertex_shader_stage =
      Shader::IsHostVertexShaderTypeDomain(
          vertex_shader_modification.vertex.host_vertex_shader_type)
          ? VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT
          : VK_SHADER_STAGE_VERTEX_BIT;
  if (!(guest_shader_vertex_stages_ & vertex_shader_stage)) {
    return false;
  }

  // Clip and cull distances from the raw position, possibly in pipeline
  // storage from another device.
  if (((vertex_shader_modification.vertex.z_clip_distances ||
        vertex_shader_modification.vertex.guard_band_clip_distances) &&
       !raw_clipping_supported()) ||
      (vertex_shader_modification.vertex.discard_band_cull_distances &&
       !cull_distances_supported())) {
    return false;
  }

  const vulkan::VulkanDevice::Properties& device_properties =
      command_processor_.GetVulkanDevice()->GetProperties();

  if (!device_properties.geometryShader &&
      description.geometry_shader != PipelineGeometryShader::kNone) {
    return false;
  }

  if (!device_properties.triangleFans &&
      description.primitive_topology == PipelinePrimitiveTopology::kTriangleFan) {
    return false;
  }

  if (!device_properties.depthClamp && description.depth_clamp_enable) {
    return false;
  }

  if (!device_properties.pointPolygons && description.polygon_mode == PipelinePolygonMode::kPoint) {
    return false;
  }

  if (!device_properties.fillModeNonSolid &&
      description.polygon_mode != PipelinePolygonMode::kFill) {
    return false;
  }

  REX_ASSERT(device_properties.independentBlend);

  if (!device_properties.constantAlphaColorBlendFactors) {
    u32 color_rts_remaining = description.render_pass_key.depth_and_color_used >> 1;
    u32 color_rt_index;
    while (rex::bit_scan_forward(color_rts_remaining, &color_rt_index)) {
      color_rts_remaining &= ~(u32(1) << color_rt_index);
      const PipelineRenderTarget& color_rt = description.render_targets[color_rt_index];
      if (color_rt.src_color_blend_factor == PipelineBlendFactor::kConstantAlpha ||
          color_rt.src_color_blend_factor == PipelineBlendFactor::kOneMinusConstantAlpha ||
          color_rt.dst_color_blend_factor == PipelineBlendFactor::kConstantAlpha ||
          color_rt.dst_color_blend_factor == PipelineBlendFactor::kOneMinusConstantAlpha) {
        return false;
      }
    }
  }

  return true;
}

VkShaderModule VulkanPipelineCache::GetGeometryShader(GeometryShaderKey key) {
  auto it = geometry_shaders_.find(key);
  if (it != geometry_shaders_.end()) {
    return it->second;
  }

  std::vector<unsigned int> shader_code = BuildGuestPrimitiveGeometryShaderSpirv(
      BuiltinGeometryShaderType(u32(key.type)), key.interpolator_count, key.user_clip_plane_count,
      bool(key.user_clip_plane_cull), bool(key.z_clip_distances),
      bool(key.guard_band_clip_distances), bool(key.discard_band_cull_distances),
      bool(key.has_vertex_kill_and), bool(key.has_point_size), bool(key.has_point_coordinates),
      spirv_version_, denorm_flush_to_zero_float32_, signed_zero_inf_nan_preserve_float32_,
      rounding_mode_rte_float32_);

  // With --dump_shaders, write the built-in GS SPIR-V for signature checks.
  if (!command_processor_.GetXenosSettings().dump_shaders.Get().empty() && !shader_code.empty()) {
    std::filesystem::path dir =
        std::filesystem::absolute(command_processor_.GetXenosSettings().dump_shaders.Get());
    std::filesystem::create_directories(dir);
    std::filesystem::path spirv_path =
        dir / std::format("shader_geometry_{:08X}.spirv.bin.geom", key.key);
    if (FILE* spirv_file = storage_file::Open(spirv_path, "wb")) {
      fwrite(shader_code.data(), sizeof(u32), shader_code.size(), spirv_file);
      fclose(spirv_file);
    }
  }

  // Create the shader module, and store the handle even if creation fails not
  // to try to create it again later.
  VkShaderModule shader_module = vulkan::objects::CreateShaderModule(
      command_processor_.GetVulkanDevice(), reinterpret_cast<const u32*>(shader_code.data()),
      sizeof(u32) * shader_code.size());
  if (shader_module == VK_NULL_HANDLE) {
    REXGPU_ERROR(
        "VulkanPipelineCache: Failed to create the primitive type geometry "
        "shader 0x{:08X}",
        key.key);
  }
  geometry_shaders_.emplace(key, shader_module);
  return shader_module;
}

VkShaderModule VulkanPipelineCache::GetTessellationControlShader(
    PipelineTessellationMode mode, PipelineTessellationPatchType patch_type,
    bool use_control_point_count) const {
  if (mode == PipelineTessellationMode::kNone ||
      patch_type == PipelineTessellationPatchType::kNone) {
    return VK_NULL_HANDLE;
  }

  switch (mode) {
    case PipelineTessellationMode::kDiscrete:
      if (patch_type == PipelineTessellationPatchType::kTriangle) {
        return use_control_point_count ? discrete_triangle_3cp_hs_ : discrete_triangle_1cp_hs_;
      } else {
        return use_control_point_count ? discrete_quad_4cp_hs_ : discrete_quad_1cp_hs_;
      }
    case PipelineTessellationMode::kContinuous:
      if (patch_type == PipelineTessellationPatchType::kTriangle) {
        return use_control_point_count ? continuous_triangle_3cp_hs_ : continuous_triangle_1cp_hs_;
      } else {
        return use_control_point_count ? continuous_quad_4cp_hs_ : continuous_quad_1cp_hs_;
      }
    case PipelineTessellationMode::kAdaptive:
      // Adaptive mode always uses per-corner control points.
      if (patch_type == PipelineTessellationPatchType::kTriangle) {
        return adaptive_triangle_hs_;
      } else {
        return adaptive_quad_hs_;
      }
    default:
      return VK_NULL_HANDLE;
  }
}

VkShaderModule VulkanPipelineCache::GetTessellationVertexShader(
    PipelineTessellationMode mode) const {
  if (mode == PipelineTessellationMode::kNone) {
    return VK_NULL_HANDLE;
  }
  // Adaptive mode reads edge factors from index buffer; other modes pass
  // vertex indices.
  return (mode == PipelineTessellationMode::kAdaptive) ? tessellation_adaptive_vs_
                                                       : tessellation_indexed_vs_;
}

VkShaderModule VulkanPipelineCache::GetPlaceholderFragmentShader(
    const PipelineCreationArguments& creation_arguments, bool allow_debug_color) const {
  if (render_target_cache_.GetPath() == RenderTargetCache::Path::kPixelShaderInterlock) {
    // Depth goes through the pixel shader here, so write it like a depth-only
    // draw rather than drawing nothing.
    VkShaderModule depth_only_fragment_shader = depth_only_fragment_shaders_[size_t(
        creation_arguments.pipeline->first.render_pass_key.msaa_samples)];
    if (depth_only_fragment_shader != VK_NULL_HANDLE) {
      return depth_only_fragment_shader;
    }
    // Not null - creating_placeholder is derived from this being non-null.
    return placeholder_pixel_shader_;
  }
  if (allow_debug_color &&
      command_processor_.GetXenosSettings().async_shader_vs_interpreter_debug_color.Get() &&
      placeholder_color_pixel_shader_ != VK_NULL_HANDLE) {
    return placeholder_color_pixel_shader_;
  }
  return placeholder_pixel_shader_;
}

bool VulkanPipelineCache::EnsurePipelineCreatedWithInterpreterPlaceholder(
    const PipelineCreationArguments& creation_arguments) {
  return EnsurePipelineCreated(creation_arguments,
                               GetPlaceholderFragmentShader(creation_arguments,
                                                            /*allow_debug_color=*/true),
                               ucode_interpreter_vs_);
}

bool VulkanPipelineCache::EnsurePipelineCreated(const PipelineCreationArguments& creation_arguments,
                                                VkShaderModule fragment_shader_override,
                                                VkShaderModule vertex_shader_override,
                                                VkPipeline* out_unpublished_pipeline) {
  if (out_unpublished_pipeline) {
    // Defined on every path below, including the early returns.
    *out_unpublished_pipeline = VK_NULL_HANDLE;
  }
  // Check if we already have a pipeline.
  // If it's a placeholder and we're not creating another placeholder,
  // we need to replace it with the real pipeline.
  VkPipeline existing_pipeline =
      creation_arguments.pipeline->second.pipeline.load(std::memory_order_acquire);
  bool is_placeholder =
      creation_arguments.pipeline->second.is_placeholder.load(std::memory_order_acquire);
  bool creating_placeholder = fragment_shader_override != VK_NULL_HANDLE;

  if (existing_pipeline != VK_NULL_HANDLE) {
    if (!is_placeholder || creating_placeholder) {
      // Already have a real pipeline, or trying to create another placeholder.
      return true;
    }
    // Have a placeholder, and we're creating the real pipeline to replace it.
  }

  // This function preferably should validate the description to prevent
  // unsupported behavior that may be dangerous/crashing because pipelines can
  // be created from the disk storage.

  if (creation_arguments.pixel_shader) {
    REXGPU_DEBUG("Creating graphics pipeline state with VS {:016X}, PS {:016X}",
                 creation_arguments.vertex_shader->GetShader().GetUcodeDataHash(),
                 creation_arguments.pixel_shader->GetShader().GetUcodeDataHash());
  } else {
    REXGPU_DEBUG("Creating graphics pipeline state with VS {:016X}",
                 creation_arguments.vertex_shader->GetShader().GetUcodeDataHash());
  }

  const PipelineDescription& description = creation_arguments.pipeline->first;
  if (!ArePipelineRequirementsMet(description)) {
    REX_ASSERT_ALWAYS(
        "When creating a new pipeline, the description must not require "
        "unsupported features, and when loading the pipeline storage, "
        "pipelines with unsupported features must be filtered out");
    return false;
  }

  const vulkan::VulkanDevice* const vulkan_device = command_processor_.GetVulkanDevice();

  bool edram_fragment_shader_interlock =
      render_target_cache_.GetPath() == RenderTargetCache::Path::kPixelShaderInterlock;

  bool tessellated = description.tessellation_mode != PipelineTessellationMode::kNone;

  // Up to 5 shader stages: VS, TCS, TES, GS, FS.
  std::array<VkPipelineShaderStageCreateInfo, 5> shader_stages;
  u32 shader_stage_count = 0;

  // Vertex shader or tessellation evaluation shader. The interpreter
  // placeholder substitutes its own fixed VS module, so the guest VS is
  // intentionally not translated yet in that case.
  if (vertex_shader_override == VK_NULL_HANDLE) {
    REX_ASSERT(creation_arguments.vertex_shader->IsTranslated());
    if (!creation_arguments.vertex_shader->IsValid()) {
      return false;
    }
  }

  if (tessellated) {
    // For tessellation: use our pre-compiled VS for passing data to TCS,
    // then TCS (hull shader), then the translated Xenos vertex shader as TES
    // (domain shader).

    // Tessellation vertex shader (passes indices to TCS).
    VkPipelineShaderStageCreateInfo& shader_stage_vertex = shader_stages[shader_stage_count++];
    shader_stage_vertex.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    shader_stage_vertex.pNext = nullptr;
    shader_stage_vertex.flags = 0;
    shader_stage_vertex.stage = VK_SHADER_STAGE_VERTEX_BIT;
    shader_stage_vertex.module = creation_arguments.tessellation_vertex_shader;
    shader_stage_vertex.pName = "main";
    shader_stage_vertex.pSpecializationInfo = nullptr;

    // Tessellation control shader (hull shader).
    VkPipelineShaderStageCreateInfo& shader_stage_tess_control =
        shader_stages[shader_stage_count++];
    shader_stage_tess_control.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    shader_stage_tess_control.pNext = nullptr;
    shader_stage_tess_control.flags = 0;
    shader_stage_tess_control.stage = VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT;
    shader_stage_tess_control.module = creation_arguments.tessellation_control_shader;
    shader_stage_tess_control.pName = "main";
    shader_stage_tess_control.pSpecializationInfo = nullptr;

    // Tessellation evaluation shader (domain shader) - the translated Xenos
    // vertex shader.
    VkPipelineShaderStageCreateInfo& shader_stage_tess_eval = shader_stages[shader_stage_count++];
    shader_stage_tess_eval.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    shader_stage_tess_eval.pNext = nullptr;
    shader_stage_tess_eval.flags = 0;
    shader_stage_tess_eval.stage = VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT;
    // GetOrCreateShaderModule, not shader_module(): the module is created
    // lazily after is_translated() is set, and another thread may have
    // translated the VS without creating the module yet, so shader_module()
    // could still be null.
    shader_stage_tess_eval.module = creation_arguments.vertex_shader->GetOrCreateShaderModule();
    if (shader_stage_tess_eval.module == VK_NULL_HANDLE) {
      return false;
    }
    shader_stage_tess_eval.pName = "main";
    shader_stage_tess_eval.pSpecializationInfo = nullptr;
  } else {
    // Non-tessellated: standard vertex shader.
    VkPipelineShaderStageCreateInfo& shader_stage_vertex = shader_stages[shader_stage_count++];
    shader_stage_vertex.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    shader_stage_vertex.pNext = nullptr;
    shader_stage_vertex.flags = 0;
    shader_stage_vertex.stage = VK_SHADER_STAGE_VERTEX_BIT;
    // GetOrCreateShaderModule, not shader_module() - see the TES note above.
    shader_stage_vertex.module = vertex_shader_override != VK_NULL_HANDLE
                                     ? vertex_shader_override
                                     : creation_arguments.vertex_shader->GetOrCreateShaderModule();
    if (shader_stage_vertex.module == VK_NULL_HANDLE) {
      return false;
    }
    shader_stage_vertex.pName = "main";
    shader_stage_vertex.pSpecializationInfo = nullptr;
  }

  // Geometry shader.
  if (creation_arguments.geometry_shader != VK_NULL_HANDLE) {
    VkPipelineShaderStageCreateInfo& shader_stage_geometry = shader_stages[shader_stage_count++];
    shader_stage_geometry.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    shader_stage_geometry.pNext = nullptr;
    shader_stage_geometry.flags = 0;
    shader_stage_geometry.stage = VK_SHADER_STAGE_GEOMETRY_BIT;
    shader_stage_geometry.module = creation_arguments.geometry_shader;
    shader_stage_geometry.pName = "main";
    shader_stage_geometry.pSpecializationInfo = nullptr;
  }
  // Fragment shader.
  VkPipelineShaderStageCreateInfo& shader_stage_fragment = shader_stages[shader_stage_count++];
  shader_stage_fragment.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  shader_stage_fragment.pNext = nullptr;
  shader_stage_fragment.flags = 0;
  shader_stage_fragment.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  shader_stage_fragment.module = VK_NULL_HANDLE;
  shader_stage_fragment.pName = "main";
  shader_stage_fragment.pSpecializationInfo = nullptr;
  if (fragment_shader_override != VK_NULL_HANDLE) {
    // Use the override shader (for placeholder pipelines).
    shader_stage_fragment.module = fragment_shader_override;
  } else if (creation_arguments.pixel_shader) {
    REX_ASSERT(creation_arguments.pixel_shader->IsTranslated());
    if (!creation_arguments.pixel_shader->IsValid()) {
      return false;
    }
    shader_stage_fragment.module = creation_arguments.pixel_shader->GetOrCreateShaderModule();
    if (shader_stage_fragment.module == VK_NULL_HANDLE) {
      return false;
    }
  } else {
    if (description.zpd_total) {
      // Native ZPD query without a guest pixel shader.
      // Coverage still has to be counted.
      shader_stage_fragment.module = zpd_total_depth_only_fragment_shader_;
      if (render_target_cache_.depth_float24_convert_in_pixel_shader() &&
          (description.depth_write_enable ||
           description.depth_compare_op != xenos::CompareFunction::kAlways) &&
          (description.render_pass_key.depth_and_color_used & 0b1) &&
          description.render_pass_key.depth_format == xenos::DepthRenderTargetFormat::kD24FS8) {
        shader_stage_fragment.module = render_target_cache_.IsDepthFloat24Rounded()
                                           ? zpd_total_float24_round_fragment_shader_
                                           : zpd_total_float24_truncate_fragment_shader_;
      }
    } else if (edram_fragment_shader_interlock) {
      // VIZ surveys only use the ZPass counter.
      shader_stage_fragment.module =
          (description.viz_survey
               ? viz_survey_fragment_shaders_
               : depth_only_fragment_shaders_)[size_t(description.render_pass_key.msaa_samples)];
    } else if (render_target_cache_.depth_float24_convert_in_pixel_shader() &&
               (description.depth_write_enable ||
                description.depth_compare_op != xenos::CompareFunction::kAlways) &&
               (description.render_pass_key.depth_and_color_used & 0b1) &&
               description.render_pass_key.depth_format ==
                   xenos::DepthRenderTargetFormat::kD24FS8) {
      // No guest pixel shader, but depth matters and the host buffer is
      // float24 - bind a substitute that converts gl_FragCoord.z so the
      // depth buffer encoding stays consistent with PS-converted draws.
      shader_stage_fragment.module = render_target_cache_.IsDepthFloat24Rounded()
                                         ? float24_round_fragment_shader_
                                         : float24_truncate_fragment_shader_;
    } else if (!description.depth_write_enable) {
      // Bind an empty PS to force rasterization.
      // D3D drops PS-less draws without depth/stencil writes,
      // breaking occlusion queries (4541096E, 5553083B).
      // Vulkan stencil write mask is dynamic state. Only check depth.
      shader_stage_fragment.module = depth_only_fragment_shader_;
    }
  }
  if (shader_stage_fragment.module == VK_NULL_HANDLE) {
    --shader_stage_count;
  }

  VkPipelineVertexInputStateCreateInfo vertex_input_state = {};
  vertex_input_state.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

  VkPipelineInputAssemblyStateCreateInfo input_assembly_state;
  input_assembly_state.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
  input_assembly_state.pNext = nullptr;
  input_assembly_state.flags = 0;
  switch (description.primitive_topology) {
    case PipelinePrimitiveTopology::kPointList:
      input_assembly_state.topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
      REX_ASSERT(!(description.primitive_restart));
      if (description.primitive_restart) {
        return false;
      }
      break;
    case PipelinePrimitiveTopology::kLineList:
      input_assembly_state.topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
      REX_ASSERT(!(description.primitive_restart));
      if (description.primitive_restart) {
        return false;
      }
      break;
    case PipelinePrimitiveTopology::kLineStrip:
      input_assembly_state.topology = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
      break;
    case PipelinePrimitiveTopology::kTriangleList:
      input_assembly_state.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
      REX_ASSERT(!(description.primitive_restart));
      if (description.primitive_restart) {
        return false;
      }
      break;
    case PipelinePrimitiveTopology::kTriangleStrip:
      input_assembly_state.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
      break;
    case PipelinePrimitiveTopology::kTriangleFan:
      input_assembly_state.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
      break;
    case PipelinePrimitiveTopology::kLineListWithAdjacency:
      input_assembly_state.topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY;
      REX_ASSERT(!(description.primitive_restart));
      if (description.primitive_restart) {
        return false;
      }
      break;
    case PipelinePrimitiveTopology::kPatchList:
      input_assembly_state.topology = VK_PRIMITIVE_TOPOLOGY_PATCH_LIST;
      REX_ASSERT(!(description.primitive_restart));
      if (description.primitive_restart) {
        return false;
      }
      break;
    default:
      REX_UNHANDLED_CASE(description.primitive_topology);
      return false;
  }
  input_assembly_state.primitiveRestartEnable = description.primitive_restart ? VK_TRUE : VK_FALSE;

  VkPipelineViewportStateCreateInfo viewport_state;
  viewport_state.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
  viewport_state.pNext = nullptr;
  viewport_state.flags = 0;
  viewport_state.viewportCount = 1;
  viewport_state.pViewports = nullptr;
  viewport_state.scissorCount = 1;
  viewport_state.pScissors = nullptr;

  VkPipelineRasterizationStateCreateInfo rasterization_state = {};
  rasterization_state.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
  rasterization_state.depthClampEnable = description.depth_clamp_enable ? VK_TRUE : VK_FALSE;
  switch (description.polygon_mode) {
    case PipelinePolygonMode::kFill:
      rasterization_state.polygonMode = VK_POLYGON_MODE_FILL;
      break;
    case PipelinePolygonMode::kLine:
      rasterization_state.polygonMode = VK_POLYGON_MODE_LINE;
      break;
    case PipelinePolygonMode::kPoint:
      rasterization_state.polygonMode = VK_POLYGON_MODE_POINT;
      break;
    default:
      REX_UNHANDLED_CASE(description.polygon_mode);
      return false;
  }
  rasterization_state.cullMode = VK_CULL_MODE_NONE;
  if (description.cull_front) {
    rasterization_state.cullMode |= VK_CULL_MODE_FRONT_BIT;
  }
  if (description.cull_back) {
    rasterization_state.cullMode |= VK_CULL_MODE_BACK_BIT;
  }
  rasterization_state.frontFace =
      description.front_face_clockwise ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
  // Depth bias is dynamic (even toggling - pipeline creation is expensive).
  // "If no depth attachment is present, r is undefined" in the depth bias
  // formula, though Z has no effect on anything if a depth attachment is not
  // used (the guest shader can't access Z), enabling only when there's a
  // depth / stencil attachment for correctness.
  rasterization_state.depthBiasEnable =
      (!edram_fragment_shader_interlock && (description.render_pass_key.depth_and_color_used & 0b1))
          ? VK_TRUE
          : VK_FALSE;
  // TODO(Triang3l): Wide lines.
  rasterization_state.lineWidth = 1.0f;

  VkSampleMask sample_mask = UINT32_MAX;
  VkPipelineMultisampleStateCreateInfo multisample_state = {};
  multisample_state.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
  bool subpass_has_attachments =
      !edram_fragment_shader_interlock && description.render_pass_key.depth_and_color_used != 0;
  if (description.render_pass_key.msaa_samples == xenos::MSAASamples::k2X &&
      !render_target_cache_.IsMSAA2xSupported(subpass_has_attachments)) {
    multisample_state.rasterizationSamples = VK_SAMPLE_COUNT_4_BIT;
    // Using samples 2 and 1 as 0 and 1 for 2x instead with interlock, 0 and 3
    // otherwise (see GetHostSampleXenosPositions).
    sample_mask = edram_fragment_shader_interlock ? 0b0110 : 0b1001;
    // TODO(Triang3l): Research sample mask behavior without attachments (in
    // Direct3D, it's completely ignored in this case).
    multisample_state.pSampleMask = &sample_mask;
  } else {
    multisample_state.rasterizationSamples =
        VkSampleCountFlagBits(u32(1) << u32(description.render_pass_key.msaa_samples));
  }

  VkPipelineSampleLocationsStateCreateInfoEXT sample_locations_state;
  const VkSampleLocationsInfoEXT* sample_locations_info =
      render_target_cache_.GetSampleLocationsInfo(description.render_pass_key.msaa_samples,
                                                  subpass_has_attachments);
  if (sample_locations_info) {
    sample_locations_state.sType =
        VK_STRUCTURE_TYPE_PIPELINE_SAMPLE_LOCATIONS_STATE_CREATE_INFO_EXT;
    sample_locations_state.pNext = nullptr;
    sample_locations_state.sampleLocationsEnable = VK_TRUE;
    sample_locations_state.sampleLocationsInfo = *sample_locations_info;
    multisample_state.pNext = &sample_locations_state;
  }

  VkPipelineDepthStencilStateCreateInfo depth_stencil_state = {};
  depth_stencil_state.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
  depth_stencil_state.pNext = nullptr;
  if (!edram_fragment_shader_interlock) {
    if (description.depth_write_enable ||
        description.depth_compare_op != xenos::CompareFunction::kAlways) {
      depth_stencil_state.depthTestEnable = VK_TRUE;
      depth_stencil_state.depthWriteEnable = description.depth_write_enable ? VK_TRUE : VK_FALSE;
      depth_stencil_state.depthCompareOp =
          VkCompareOp(u32(VK_COMPARE_OP_NEVER) + u32(description.depth_compare_op));
    }
    if (description.stencil_test_enable) {
      depth_stencil_state.stencilTestEnable = VK_TRUE;
      depth_stencil_state.front.failOp =
          VkStencilOp(u32(VK_STENCIL_OP_KEEP) + u32(description.stencil_front_fail_op));
      depth_stencil_state.front.passOp =
          VkStencilOp(u32(VK_STENCIL_OP_KEEP) + u32(description.stencil_front_pass_op));
      depth_stencil_state.front.depthFailOp =
          VkStencilOp(u32(VK_STENCIL_OP_KEEP) + u32(description.stencil_front_depth_fail_op));
      depth_stencil_state.front.compareOp =
          VkCompareOp(u32(VK_COMPARE_OP_NEVER) + u32(description.stencil_front_compare_op));
      depth_stencil_state.back.failOp =
          VkStencilOp(u32(VK_STENCIL_OP_KEEP) + u32(description.stencil_back_fail_op));
      depth_stencil_state.back.passOp =
          VkStencilOp(u32(VK_STENCIL_OP_KEEP) + u32(description.stencil_back_pass_op));
      depth_stencil_state.back.depthFailOp =
          VkStencilOp(u32(VK_STENCIL_OP_KEEP) + u32(description.stencil_back_depth_fail_op));
      depth_stencil_state.back.compareOp =
          VkCompareOp(u32(VK_COMPARE_OP_NEVER) + u32(description.stencil_back_compare_op));
    }
  }

  VkPipelineColorBlendStateCreateInfo color_blend_state = {};
  color_blend_state.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
  VkPipelineColorBlendAttachmentState color_blend_attachments[xenos::kMaxColorRenderTargets] = {};
  if (!edram_fragment_shader_interlock) {
    u32 color_rts_used = description.render_pass_key.depth_and_color_used >> 1;
    {
      static constexpr VkBlendFactor kBlendFactorMap[] = {
          VK_BLEND_FACTOR_ZERO,
          VK_BLEND_FACTOR_ONE,
          VK_BLEND_FACTOR_SRC_COLOR,
          VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR,
          VK_BLEND_FACTOR_DST_COLOR,
          VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR,
          VK_BLEND_FACTOR_SRC_ALPHA,
          VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
          VK_BLEND_FACTOR_DST_ALPHA,
          VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA,
          VK_BLEND_FACTOR_CONSTANT_COLOR,
          VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR,
          VK_BLEND_FACTOR_CONSTANT_ALPHA,
          VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA,
          VK_BLEND_FACTOR_SRC_ALPHA_SATURATE,
      };
      // 8 entries for safety since 3 bits from the guest are passed directly.
      static constexpr VkBlendOp kBlendOpMap[] = {VK_BLEND_OP_ADD,
                                                  VK_BLEND_OP_SUBTRACT,
                                                  VK_BLEND_OP_MIN,
                                                  VK_BLEND_OP_MAX,
                                                  VK_BLEND_OP_REVERSE_SUBTRACT,
                                                  VK_BLEND_OP_ADD,
                                                  VK_BLEND_OP_ADD,
                                                  VK_BLEND_OP_ADD};
      // Check if the shader pre-multiplies by blend factors for MIN/MAX.
      SPIRVShaderTranslator::Modification pixel_shader_modification(
          description.pixel_shader_modification);
      bool rt0_rgb_premult = pixel_shader_modification.pixel.rt0_blend_rgb_factor_for_premult !=
                             xenos::BlendFactor::kOne;
      bool rt0_a_premult = pixel_shader_modification.pixel.rt0_blend_a_factor_for_premult !=
                           xenos::BlendFactor::kOne;

      u32 color_rts_remaining = color_rts_used;
      u32 color_rt_index;
      while (rex::bit_scan_forward(color_rts_remaining, &color_rt_index)) {
        color_rts_remaining &= ~(u32(1) << color_rt_index);
        VkPipelineColorBlendAttachmentState& color_blend_attachment =
            color_blend_attachments[color_rt_index];
        const PipelineRenderTarget& color_rt = description.render_targets[color_rt_index];
        if (color_rt.src_color_blend_factor != PipelineBlendFactor::kOne ||
            color_rt.dst_color_blend_factor != PipelineBlendFactor::kZero ||
            color_rt.color_blend_op != xenos::BlendOp::kAdd ||
            color_rt.src_alpha_blend_factor != PipelineBlendFactor::kOne ||
            color_rt.dst_alpha_blend_factor != PipelineBlendFactor::kZero ||
            color_rt.alpha_blend_op != xenos::BlendOp::kAdd) {
          color_blend_attachment.blendEnable = VK_TRUE;
          color_blend_attachment.srcColorBlendFactor =
              kBlendFactorMap[u32(color_rt.src_color_blend_factor)];
          color_blend_attachment.dstColorBlendFactor =
              kBlendFactorMap[u32(color_rt.dst_color_blend_factor)];
          color_blend_attachment.colorBlendOp = kBlendOpMap[u32(color_rt.color_blend_op)];
          color_blend_attachment.srcAlphaBlendFactor =
              kBlendFactorMap[u32(color_rt.src_alpha_blend_factor)];
          color_blend_attachment.dstAlphaBlendFactor =
              kBlendFactorMap[u32(color_rt.dst_alpha_blend_factor)];
          color_blend_attachment.alphaBlendOp = kBlendOpMap[u32(color_rt.alpha_blend_op)];

          // If the shader pre-multiplies by the source blend factor for RT0
          // MIN/MAX, set the pipeline source factor to ONE since it's already
          // applied in the shader.
          if (color_rt_index == 0) {
            if (rt0_rgb_premult) {
              color_blend_attachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            }
            if (rt0_a_premult) {
              color_blend_attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            }
          }
        }
        // Not writing an output leaves the target undefined, not unchanged.
        color_blend_attachment.colorWriteMask =
            fragment_shader_override != VK_NULL_HANDLE &&
                    fragment_shader_override == placeholder_pixel_shader_
                ? 0
                : VkColorComponentFlags(color_rt.color_write_mask);
      }
    }
    color_blend_state.attachmentCount = 32 - rex::lzcnt(color_rts_used);
    color_blend_state.pAttachments = color_blend_attachments;
  }

  std::array<VkDynamicState, 7> dynamic_states;
  VkPipelineDynamicStateCreateInfo dynamic_state;
  dynamic_state.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
  dynamic_state.pNext = nullptr;
  dynamic_state.flags = 0;
  dynamic_state.dynamicStateCount = 0;
  dynamic_state.pDynamicStates = dynamic_states.data();
  // Regardless of whether some of this state actually has any effect on the
  // pipeline, marking all as dynamic because otherwise, binding any pipeline
  // with such state not marked as dynamic will cause the dynamic state to be
  // invalidated (again, even if it has no effect).
  dynamic_states[dynamic_state.dynamicStateCount++] = VK_DYNAMIC_STATE_VIEWPORT;
  dynamic_states[dynamic_state.dynamicStateCount++] = VK_DYNAMIC_STATE_SCISSOR;
  if (!edram_fragment_shader_interlock) {
    dynamic_states[dynamic_state.dynamicStateCount++] = VK_DYNAMIC_STATE_DEPTH_BIAS;
    dynamic_states[dynamic_state.dynamicStateCount++] = VK_DYNAMIC_STATE_BLEND_CONSTANTS;
    dynamic_states[dynamic_state.dynamicStateCount++] = VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK;
    dynamic_states[dynamic_state.dynamicStateCount++] = VK_DYNAMIC_STATE_STENCIL_WRITE_MASK;
    dynamic_states[dynamic_state.dynamicStateCount++] = VK_DYNAMIC_STATE_STENCIL_REFERENCE;
  }

  // Tessellation state (only used when tessellation is active).
  VkPipelineTessellationStateCreateInfo tessellation_state = {};
  tessellation_state.sType = VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO;
  if (tessellated) {
    // Determine patch control point count based on mode and patch type.
    // For adaptive mode, we use the actual patch corner count (3 for triangles,
    // 4 for quads) since each control point has its own edge factor.
    // For discrete/continuous modes, we use 1 control point (the Xenos vertex
    // shader receives the patch index and computes all corners internally).
    if (description.tessellation_mode == PipelineTessellationMode::kAdaptive) {
      tessellation_state.patchControlPoints =
          (description.tessellation_patch == PipelineTessellationPatchType::kTriangle) ? 3 : 4;
    } else {
      tessellation_state.patchControlPoints = 1;
    }
  }

  // Dynamic rendering support (VK_KHR_dynamic_rendering / Vulkan 1.3).
  VkPipelineRenderingCreateInfo pipeline_rendering_create_info = {};
  VkFormat color_attachment_formats[xenos::kMaxColorRenderTargets] = {};
  bool use_dynamic_rendering = command_processor_.GetVulkanSettings().dynamic_rendering.Get() &&
                               vulkan_device->GetProperties().dynamicRendering;

  if (use_dynamic_rendering) {
    pipeline_rendering_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    VulkanRenderTargetCache::RenderPassKey key = creation_arguments.render_pass_key;

    // Set up color attachment formats.
    xenos::ColorRenderTargetFormat color_formats[] = {
        key.color_0_view_format, key.color_1_view_format, key.color_2_view_format,
        key.color_3_view_format};
    u32 color_attachment_count = 0;
    for (u32 i = 0; i < xenos::kMaxColorRenderTargets; ++i) {
      if (key.depth_and_color_used & (1 << (1 + i))) {
        color_attachment_formats[i] = render_target_cache_.GetColorVulkanFormat(color_formats[i]);
        color_attachment_count = i + 1;
      }
    }
    pipeline_rendering_create_info.colorAttachmentCount = color_attachment_count;
    pipeline_rendering_create_info.pColorAttachmentFormats = color_attachment_formats;

    // Set up depth/stencil format.
    if (key.depth_and_color_used & 0b1) {
      VkFormat depth_format = render_target_cache_.GetDepthVulkanFormat(key.depth_format);
      pipeline_rendering_create_info.depthAttachmentFormat = depth_format;
      pipeline_rendering_create_info.stencilAttachmentFormat = depth_format;
    }
  }

  VkGraphicsPipelineCreateInfo pipeline_create_info;
  pipeline_create_info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
  pipeline_create_info.pNext = use_dynamic_rendering ? &pipeline_rendering_create_info : nullptr;
  pipeline_create_info.flags = 0;
  pipeline_create_info.stageCount = shader_stage_count;
  pipeline_create_info.pStages = shader_stages.data();
  pipeline_create_info.pVertexInputState = &vertex_input_state;
  pipeline_create_info.pInputAssemblyState = &input_assembly_state;
  pipeline_create_info.pTessellationState = tessellated ? &tessellation_state : nullptr;
  pipeline_create_info.pViewportState = &viewport_state;
  pipeline_create_info.pRasterizationState = &rasterization_state;
  pipeline_create_info.pMultisampleState = &multisample_state;
  pipeline_create_info.pDepthStencilState = &depth_stencil_state;
  pipeline_create_info.pColorBlendState = &color_blend_state;
  pipeline_create_info.pDynamicState = &dynamic_state;
  // A placeholder's layout covers only what its shaders access, so placeholders
  // of one vertex shader don't differ by the real pixel shader's bindings or by
  // whether it was translated yet. The draw binds the sets they use with the
  // entry's layout, which defines them the same.
  const IPipelineLayoutProvider* pipeline_layout;
  if (!creating_placeholder) {
    pipeline_layout =
        creation_arguments.pipeline->second.pipeline_layout.load(std::memory_order_acquire);
  } else if (vertex_shader_override != VK_NULL_HANDLE) {
    pipeline_layout = command_processor_.GetPipelineLayout(0, 0, 0, 0);
  } else {
    pipeline_layout = GetGuestGraphicsPipelineLayout(creation_arguments.vertex_shader, nullptr);
  }
  if (!pipeline_layout) {
    return false;
  }
  pipeline_create_info.layout = pipeline_layout->GetPipelineLayout();
  pipeline_create_info.renderPass =
      use_dynamic_rendering ? VK_NULL_HANDLE : creation_arguments.render_pass;
  pipeline_create_info.subpass = 0;
  pipeline_create_info.basePipelineHandle = VK_NULL_HANDLE;
  pipeline_create_info.basePipelineIndex = -1;

  const vulkan::VulkanDevice::Functions& dfn = vulkan_device->GetFunctions();
  const VkDevice device = vulkan_device->GetDevice();
  CreationQueue::BusyScope busy_scope(creation_queue_);
  bool profile = command_processor_.GetXenosSettings().shader_profiling.Get();
  std::chrono::steady_clock::time_point pso_create_start;
  if (profile) {
    pso_create_start = std::chrono::steady_clock::now();
  }
  VkPipeline pipeline;
  VkResult result = dfn.vkCreateGraphicsPipelines(device, vk_pipeline_cache_, 1,
                                                  &pipeline_create_info, nullptr, &pipeline);
  if (result == VK_SUCCESS && profile) {
    // Driver SPIR-V->ISA compile + link time.
    REXGPU_INFO(
        "shader_profiling: pipeline create ({}) VS {:016X} PS {:016X} {:.3f} "
        "ms",
        creating_placeholder ? "placeholder" : "real",
        creation_arguments.vertex_shader->GetShader().GetUcodeDataHash(),
        creation_arguments.pixel_shader
            ? creation_arguments.pixel_shader->GetShader().GetUcodeDataHash()
            : 0,
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                  pso_create_start)
            .count());
  }
  if (result != VK_SUCCESS) {
    if (creation_arguments.pixel_shader) {
      REXGPU_ERROR(
          "Failed to create graphics pipeline with VS {:016X}, PS {:016X} "
          "(tessellated={}, result={})",
          creation_arguments.vertex_shader->GetShader().GetUcodeDataHash(),
          creation_arguments.pixel_shader->GetShader().GetUcodeDataHash(), tessellated,
          static_cast<int>(result));
    } else {
      REXGPU_ERROR(
          "Failed to create graphics pipeline with VS {:016X} "
          "(tessellated={}, result={})",
          creation_arguments.vertex_shader->GetShader().GetUcodeDataHash(), tessellated,
          static_cast<int>(result));
    }
    return false;
  }

  if (out_unpublished_pipeline) {
    // The caller publishes it, in its turn.
    *out_unpublished_pipeline = pipeline;
    return true;
  }
  StoreCreatedPipeline(creation_arguments, pipeline, creating_placeholder);
  return true;
}

void VulkanPipelineCache::StoreCreatedPipeline(const PipelineCreationArguments& creation_arguments,
                                               VkPipeline pipeline, bool creating_placeholder) {
  if (pipeline == VK_NULL_HANDLE) {
    // Nothing else will be created for this entry, so say what it is left as.
    // Clearing the flag also stops it reporting as "waiting for real" forever,
    // which would hang an occlusion-query await.
    const bool had_placeholder =
        creation_arguments.pipeline->second.is_placeholder.load(std::memory_order_acquire);
    REXGPU_ERROR("Pipeline stuck for the rest of the run, {} (VS {:016X}, PS {:016X})",
                 had_placeholder ? "drawing through its placeholder" : "its draws skipped",
                 creation_arguments.vertex_shader->GetShader().GetUcodeDataHash(),
                 creation_arguments.pixel_shader
                     ? creation_arguments.pixel_shader->GetShader().GetUcodeDataHash()
                     : 0);
    if (had_placeholder) {
      creation_arguments.pipeline->second.is_placeholder.store(false, std::memory_order_release);
    }
    creation_arguments.pipeline->second.creation_pending.store(false, std::memory_order_release);
    return;
  }
  // Record the placeholder handle before publishing it, so a draw that observes
  // this pipeline handle also observes it as the placeholder (see Pipeline::
  // placeholder_pipeline). Stored before the exchange so the release on the
  // exchange carries it.
  if (creating_placeholder) {
    creation_arguments.pipeline->second.placeholder_pipeline.store(pipeline,
                                                                   std::memory_order_release);
  }

  // Store the new pipeline, handling placeholder hot-swap.
  VkPipeline old_pipeline =
      creation_arguments.pipeline->second.pipeline.exchange(pipeline, std::memory_order_acq_rel);

  if (old_pipeline != VK_NULL_HANDLE) {
    // We're replacing a placeholder pipeline with the real one.
    // Queue the old placeholder for deferred destruction, recording the
    // current submission number so we only destroy after the GPU is done.
    u64 current_submission = command_processor_.GetCurrentSubmission();
    {
      std::lock_guard<std::mutex> lock(deferred_destroy_mutex_);
      deferred_destroy_pipelines_.emplace_back(old_pipeline, current_submission);
    }
  }

  // Mark as no longer a placeholder (for the case where we just created real).
  if (!creating_placeholder) {
    creation_arguments.pipeline->second.is_placeholder.store(false, std::memory_order_release);
    REXGPU_INFO("Pipeline created for VS {:016X}, PS {:016X}",
                creation_arguments.vertex_shader->GetShader().GetUcodeDataHash(),
                creation_arguments.pixel_shader
                    ? creation_arguments.pixel_shader->GetShader().GetUcodeDataHash()
                    : 0);
    creation_arguments.pipeline->second.creation_pending.store(false, std::memory_order_release);
  }
}

void VulkanPipelineCache::ProcessDeferredDestructions() {
  std::vector<VkPipeline> pipelines_to_destroy;

  u64 submission_completed_ = command_processor_.GetCompletedSubmission();

  {
    std::lock_guard<std::mutex> lock(deferred_destroy_mutex_);
    if (deferred_destroy_pipelines_.empty()) {
      return;
    }

    // Only destroy pipelines whose submission has completed on the GPU.
    // Keep pipelines that are still potentially in-flight.
    auto it = deferred_destroy_pipelines_.begin();
    while (it != deferred_destroy_pipelines_.end()) {
      if (it->second <= submission_completed_) {
        // This submission has completed, safe to destroy.
        pipelines_to_destroy.push_back(it->first);
        it = deferred_destroy_pipelines_.erase(it);
      } else {
        ++it;
      }
    }
  }

  if (pipelines_to_destroy.empty()) {
    return;
  }

  // Destroy pipelines now that we know GPU is done with them.
  const vulkan::VulkanDevice* vulkan_device = command_processor_.GetVulkanDevice();
  const vulkan::VulkanDevice::Functions& dfn = vulkan_device->GetFunctions();
  VkDevice device = vulkan_device->GetDevice();

  for (VkPipeline pipeline : pipelines_to_destroy) {
    if (pipeline != VK_NULL_HANDLE) {
      dfn.vkDestroyPipeline(device, pipeline, nullptr);
    }
  }
}

void VulkanPipelineCache::InitializeShaderStorage(const std::filesystem::path& cache_root,
                                                  u32 title_id, bool blocking,
                                                  std::function<void()> completion_callback) {
  ShutdownShaderStorage();

  shader_storage_title_id_ = title_id;

  bool edram_fsi_used =
      render_target_cache_.GetPath() == RenderTargetCache::Path::kPixelShaderInterlock;

  ShaderStorageWriter<PipelineStoredDescription>::PipelineStorageConfig pipeline_config;
  // Full ZPD counters change every FSI fragment shader, so they get their own
  // storage.
  pipeline_config.file_suffix = std::format(
      ".{}{}.vk.xpso", edram_fsi_used ? "fsi" : "fbo",
      edram_fsi_used && command_processor_.GetXenosSettings().occlusion_query_full_counters.Get()
          ? "-fc"
          : "");
  pipeline_config.api_magic = kPipelineStorageAPIMagicVulkan;
  // Sum so a bump of either version invalidates - both only ever move up.
  pipeline_config.version =
      PipelineDescription::kVersion + SPIRVShaderTranslator::Modification::kVersion;

  std::vector<PipelineStoredDescription> pipeline_stored_descriptions;
  if (!storage_writer_.InitializeShaderStorage(
          cache_root, title_id, pipeline_config,
          [this](xenos::ShaderType type, const u32* ucode_dwords, u32 ucode_dword_count,
                 u64 ucode_data_hash) {
            return LoadShader(type, ucode_dwords, ucode_dword_count, ucode_data_hash);
          },
          // Shader translate callback - handles parallel translation.
          [this, edram_fsi_used](const std::set<std::pair<u64, u64>>& translations_needed) {
            TranslateShadersForStorage(translations_needed, edram_fsi_used);
          },
          pipeline_stored_descriptions)) {
    if (completion_callback) {
      completion_callback();
    }
    return;
  }
  shader_storage_file_flush_needed_ = false;
  pipeline_storage_file_flush_needed_ = false;

  // Load VkPipelineCache from disk if available.
  auto shader_storage_local_root = GetShaderStorageLocalRoot(cache_root);
  if (!std::filesystem::exists(shader_storage_local_root)) {
    std::error_code ec;
    std::filesystem::create_directories(shader_storage_local_root, ec);
  }
  vk_pipeline_cache_path_ =
      shader_storage_local_root / std::format("{:08X}.vk.bin", shader_storage_title_id_);

  const vulkan::VulkanDevice* const vulkan_device = command_processor_.GetVulkanDevice();
  const vulkan::VulkanDevice::Functions& dfn = vulkan_device->GetFunctions();
  const VkDevice device = vulkan_device->GetDevice();

  // Try to load existing VkPipelineCache data.
  std::vector<u8> pipeline_cache_data;
  if (FILE* cache_file = storage_file::Open(vk_pipeline_cache_path_, "rb")) {
    storage_file::Seek(cache_file, 0, SEEK_END);
    i64 cache_size = storage_file::Tell(cache_file);
    if (cache_size > 0) {
      pipeline_cache_data.resize(size_t(cache_size));
      storage_file::Seek(cache_file, 0, SEEK_SET);
      pipeline_cache_data.resize(
          fread(pipeline_cache_data.data(), 1, pipeline_cache_data.size(), cache_file));
    }
    fclose(cache_file);
    REXGPU_INFO("Loaded {} bytes of VkPipelineCache data", pipeline_cache_data.size());
  }

  // Recreate the VkPipelineCache with the loaded data.
  if (vk_pipeline_cache_ != VK_NULL_HANDLE) {
    dfn.vkDestroyPipelineCache(device, vk_pipeline_cache_, nullptr);
    vk_pipeline_cache_ = VK_NULL_HANDLE;
  }
  VkPipelineCacheCreateInfo pipeline_cache_create_info = {};
  pipeline_cache_create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
  pipeline_cache_create_info.initialDataSize = pipeline_cache_data.size();
  pipeline_cache_create_info.pInitialData =
      pipeline_cache_data.empty() ? nullptr : pipeline_cache_data.data();
  if (dfn.vkCreatePipelineCache(device, &pipeline_cache_create_info, nullptr,
                                &vk_pipeline_cache_) != VK_SUCCESS) {
    REXGPU_WARN(
        "VulkanPipelineCache: Failed to create pipeline cache with "
        "initial data, creating empty cache");
    vk_pipeline_cache_ = VK_NULL_HANDLE;
    pipeline_cache_create_info.initialDataSize = 0;
    pipeline_cache_create_info.pInitialData = nullptr;
    dfn.vkCreatePipelineCache(device, &pipeline_cache_create_info, nullptr, &vk_pipeline_cache_);
  }

  if (ReplayStoredPipelines(pipeline_stored_descriptions,
                            [this](const PipelineStoredDescription& pipeline_stored_description,
                                   Shader*& vertex_shader) {
                              return QueueStoredPipeline(pipeline_stored_description,
                                                         vertex_shader);
                            })) {
    creation_queue_.FinishWarmUp(blocking, &guest_shader_cache_.translator(), completion_callback);
  }

  // Invoke completion callback if no async work was queued.
  if (completion_callback) {
    completion_callback();
  }
}

const char* VulkanPipelineCache::QueueStoredPipeline(
    const PipelineStoredDescription& pipeline_stored_description, Shader*& vertex_shader_out) {
  const PipelineDescription& pipeline_description = pipeline_stored_description.description;

  // Skip pipelines not supported by this device.
  if (!ArePipelineRequirementsMet(pipeline_description)) {
    return "requirements not met";
  }

  // Skip already known pipelines.
  if (pipelines_.find(pipeline_description) != pipelines_.end()) {
    return "already exist";
  }

  // Look up vertex shader.
  auto vertex_shader_it = shaders_.find(pipeline_description.vertex_shader_hash);
  if (vertex_shader_it == shaders_.end()) {
    return "VS not found";
  }
  VulkanShader* vertex_shader = vertex_shader_it->second;
  VulkanShader::VulkanTranslation* vertex_translation =
      static_cast<VulkanShader::VulkanTranslation*>(
          vertex_shader->GetTranslation(pipeline_description.vertex_shader_modification));
  if (!vertex_translation || !vertex_translation->IsTranslated() ||
      !vertex_translation->IsValid()) {
    return "VS translation missing";
  }

  // Look up pixel shader if present.
  VulkanShader* pixel_shader = nullptr;
  VulkanShader::VulkanTranslation* pixel_translation = nullptr;
  if (pipeline_description.pixel_shader_hash) {
    auto pixel_shader_it = shaders_.find(pipeline_description.pixel_shader_hash);
    if (pixel_shader_it == shaders_.end()) {
      return "PS not found";
    }
    pixel_shader = pixel_shader_it->second;
    pixel_translation = static_cast<VulkanShader::VulkanTranslation*>(
        pixel_shader->GetTranslation(pipeline_description.pixel_shader_modification));
    if (!pixel_translation || !pixel_translation->IsTranslated() || !pixel_translation->IsValid()) {
      return "PS translation missing";
    }
  }

  // Get render pass.
  VkRenderPass render_pass =
      render_target_cache_.GetPath() == RenderTargetCache::Path::kPixelShaderInterlock
          ? render_target_cache_.GetFragmentShaderInterlockRenderPass()
          : render_target_cache_.GetHostRenderTargetsRenderPass(
                pipeline_description.render_pass_key);
  if (render_pass == VK_NULL_HANDLE) {
    return "render pass failed";
  }

  // Get pipeline layout.
  const IPipelineLayoutProvider* pipeline_layout = command_processor_.GetPipelineLayout(
      pixel_shader ? pixel_shader->GetTextureBindingsAfterTranslation().size() : 0,
      pixel_shader ? pixel_shader->GetSamplerBindingsAfterTranslation().size() : 0,
      vertex_shader->GetTextureBindingsAfterTranslation().size(),
      vertex_shader->GetSamplerBindingsAfterTranslation().size());
  if (!pipeline_layout) {
    return "layout failed";
  }

  // Get geometry shader if needed.
  VkShaderModule geometry_shader = VK_NULL_HANDLE;
  if (pipeline_description.geometry_shader != PipelineGeometryShader::kNone) {
    GeometryShaderKey geometry_shader_key;
    GuestSpirvShaderCache::GetGeometryShaderKey(
        pipeline_description.geometry_shader, vertex_translation->GetModification(),
        pixel_translation ? pixel_translation->GetModification() : 0, geometry_shader_key);
    geometry_shader = GetGeometryShader(geometry_shader_key);
    if (geometry_shader == VK_NULL_HANDLE) {
      return "geometry shader failed";
    }
  }

  // Get tessellation shaders if needed.
  VkShaderModule tessellation_vertex_shader = VK_NULL_HANDLE;
  VkShaderModule tessellation_control_shader = VK_NULL_HANDLE;
  if (pipeline_description.tessellation_mode != PipelineTessellationMode::kNone) {
    tessellation_vertex_shader =
        GetTessellationVertexShader(pipeline_description.tessellation_mode);
    bool use_control_point_count =
        (pipeline_description.tessellation_mode == PipelineTessellationMode::kAdaptive);
    tessellation_control_shader = GetTessellationControlShader(
        pipeline_description.tessellation_mode, pipeline_description.tessellation_patch,
        use_control_point_count);
    if (tessellation_vertex_shader == VK_NULL_HANDLE ||
        tessellation_control_shader == VK_NULL_HANDLE) {
      return "tessellation shaders failed";
    }
  }

  // Create the pipeline entry.
  auto& pipeline_pair = *pipelines_.emplace(pipeline_description, Pipeline(pipeline_layout)).first;

  PipelineCreationArguments creation_arguments;
  creation_arguments.pipeline = &pipeline_pair;
  creation_arguments.vertex_shader = vertex_translation;
  creation_arguments.pixel_shader = pixel_translation;
  creation_arguments.geometry_shader = geometry_shader;
  creation_arguments.tessellation_vertex_shader = tessellation_vertex_shader;
  creation_arguments.tessellation_control_shader = tessellation_control_shader;
  creation_arguments.render_pass = render_pass;
  creation_arguments.render_pass_key = pipeline_description.render_pass_key;
  // Nothing is drawing these yet, so they publish as they are built.
  pipeline_pair.second.creation_pending.store(true, std::memory_order_relaxed);
  creation_queue_.PushUnordered(creation_arguments);
  vertex_shader_out = vertex_shader;
  return nullptr;
}

void VulkanPipelineCache::ShutdownShaderStorage() {
  // Save VkPipelineCache to disk before shutting down storage.
  if (vk_pipeline_cache_ != VK_NULL_HANDLE && !vk_pipeline_cache_path_.empty()) {
    const vulkan::VulkanDevice* const vulkan_device = command_processor_.GetVulkanDevice();
    const vulkan::VulkanDevice::Functions& dfn = vulkan_device->GetFunctions();
    const VkDevice device = vulkan_device->GetDevice();

    size_t cache_size = 0;
    if (dfn.vkGetPipelineCacheData(device, vk_pipeline_cache_, &cache_size, nullptr) ==
            VK_SUCCESS &&
        cache_size > 0) {
      std::vector<u8> cache_data(cache_size);
      if (dfn.vkGetPipelineCacheData(device, vk_pipeline_cache_, &cache_size, cache_data.data()) ==
          VK_SUCCESS) {
        if (FILE* cache_file = storage_file::Open(vk_pipeline_cache_path_, "wb")) {
          fwrite(cache_data.data(), 1, cache_size, cache_file);
          fclose(cache_file);
          REXGPU_INFO("Saved {} bytes of VkPipelineCache data", cache_size);
        }
      }
    }
  }
  vk_pipeline_cache_path_.clear();

  // Shut down the storage writer (closes files, stops write thread).
  storage_writer_.ShutdownShaderStorage();
  shader_storage_file_flush_needed_ = false;
  pipeline_storage_file_flush_needed_ = false;
  shader_storage_title_id_ = 0;
}

}  // namespace rex::gpu::vulkan
