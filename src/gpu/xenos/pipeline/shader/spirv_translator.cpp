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

#include "gpu/xenos/pipeline/shader/spirv_translator.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <thread>

#include <format>
#include <SPIRV/GLSL.std.450.h>
#include <rex/assert.h>

#include <rex/logging/log_category.h>
#include <rex/math.h>
#include <rex/string/text.h>

#include "gpu/xenos/pipeline/shader/spirv_compatibility.h"
#include "gpu/xenos/pipeline/shader/spirv.h"
#include "gpu/xenos/host/vulkan/vulkan_device.h"

#include "gpu/xenos/xenos_zpd_report.h"
#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <rex/bit.h>

namespace rex::gpu {

namespace {
// Cache for auto-detected SPIR-V version to avoid re-testing on every
// Features construction.
static std::optional<spv::SpvVersion> g_cached_spirv_version;

// Tests if a SPIR-V version is supported by generating a minimal shader using
// the same SpirvBuilder used at runtime for game shaders
bool TestSpirvVersionSupport(const vulkan::VulkanDevice* vulkan_device,
                             spv::SpvVersion spv_version) {
  // Generate a minimal compute shader using SpirvBuilder, just like real
  // shaders. This is a "void main() {}" compute shader.
  SPIRVBuilder builder(spv_version, SPIRVShaderTranslator::kSPIRVMagicToolID, nullptr);

  builder.setSource(spv::SourceLanguage::Unknown, 0);
  builder.setMemoryModel(spv::AddressingModel::Logical, spv::MemoryModel::GLSL450);
  builder.addCapability(spv::Capability::Shader);

  // Create void main() function
  std::vector<spv::Id> param_types;
  spv::Block* entry_block = nullptr;
  spv::Function* main_function = builder.makeFunctionEntry(spv::NoPrecision, builder.makeVoidType(),
                                                           "main", param_types, {}, &entry_block);

  // Add entry point
  builder.addEntryPoint(spv::ExecutionModel::GLCompute, main_function, "main");
  builder.addExecutionMode(main_function, spv::ExecutionMode::LocalSize, 1, 1, 1);

  // Return from main
  builder.makeReturn(false);
  builder.leaveFunction();

  // Get the generated SPIR-V
  std::vector<u32> spirv_code;
  builder.dump(spirv_code);

  // Try to create a shader module with it
  VkShaderModuleCreateInfo create_info = {};
  create_info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
  create_info.pNext = nullptr;
  create_info.flags = 0;
  create_info.codeSize = spirv_code.size() * sizeof(u32);
  create_info.pCode = spirv_code.data();

  VkShaderModule test_module = VK_NULL_HANDLE;
  VkResult result = vulkan_device->GetFunctions().vkCreateShaderModule(
      vulkan_device->GetDevice(), &create_info, nullptr, &test_module);

  if (result == VK_SUCCESS) {
    vulkan_device->GetFunctions().vkDestroyShaderModule(vulkan_device->GetDevice(), test_module,
                                                        nullptr);
    return true;
  }

  return false;
}

}  // namespace

SPIRVShaderTranslator::Features::Features(bool all)
    : spirv_version(all ? spv::Spv_1_5 : spv::Spv_1_0),
      max_storage_buffer_range(all ? UINT32_MAX : (128 * 1024 * 1024)),
      full_draw_index_uint32(all),
      vertex_pipeline_stores_and_atomics(all),
      fragment_stores_and_atomics(all),
      clip_distance(all),
      cull_distance(all),
      image_view_format_swizzle(all),
      signed_zero_inf_nan_preserve_float32(all),
      denorm_flush_to_zero_float32(all),
      rounding_mode_rte_float32(all),
      fragment_shader_sample_interlock(all),
      demote_to_helper_invocation(all),
      fragment_shader_barycentric(all) {}

SPIRVShaderTranslator::Features::Features(const vulkan::VulkanDevice* const vulkan_device,
                                          const XenosSettings& settings)
    : max_storage_buffer_range(vulkan_device->GetProperties().maxStorageBufferRange),
      full_draw_index_uint32(vulkan_device->GetProperties().fullDrawIndexUint32),
      vertex_pipeline_stores_and_atomics(
          vulkan_device->GetProperties().vertexPipelineStoresAndAtomics),
      fragment_stores_and_atomics(vulkan_device->GetProperties().fragmentStoresAndAtomics),
      clip_distance(vulkan_device->GetProperties().shaderClipDistance),
      cull_distance(vulkan_device->GetProperties().shaderCullDistance),
      image_view_format_swizzle(vulkan_device->GetProperties().imageViewFormatSwizzle),
      signed_zero_inf_nan_preserve_float32(
          vulkan_device->GetProperties().shaderSignedZeroInfNanPreserveFloat32),
      denorm_flush_to_zero_float32(vulkan_device->GetProperties().shaderDenormFlushToZeroFloat32),
      rounding_mode_rte_float32(vulkan_device->GetProperties().shaderRoundingModeRTEFloat32),
      rounding_mode_rtz_float32(vulkan_device->GetProperties().shaderRoundingModeRTZFloat32),
      fragment_shader_sample_interlock(
          vulkan_device->GetProperties().fragmentShaderSampleInterlock),
      demote_to_helper_invocation(vulkan_device->GetProperties().shaderDemoteToHelperInvocation),
      fragment_shader_barycentric(vulkan_device->GetProperties().fragmentShaderBarycentric),
      allow_float_contraction(settings.spirv_moltenvk_allow_contraction.Get() &&
                              vulkan_device->GetProperties().driverID == VK_DRIVER_ID_MOLTENVK) {
  // Check for SPIR-V version override from CVAR.
  const std::string& override_version = settings.spirv_version_override.Get();
  if (override_version == "1.0") {
    spirv_version = spv::Spv_1_0;
    REXGPU_DEBUG("SPIR-V version override: 1.0");
  } else if (override_version == "1.3") {
    spirv_version = spv::Spv_1_3;
    REXGPU_DEBUG("SPIR-V version override: 1.3");
  } else if (override_version == "1.4") {
    spirv_version = spv::Spv_1_4;
    REXGPU_DEBUG("SPIR-V version override: 1.4");
  } else if (override_version == "1.5") {
    spirv_version = spv::Spv_1_5;
    REXGPU_DEBUG("SPIR-V version override: 1.5");
  } else if (override_version == "1.6") {
    spirv_version = spv::Spv_1_6;
    REXGPU_DEBUG("SPIR-V version override: 1.6");
  } else {
    // Auto-detect based on actual driver support testing.
    // Use cached result if already detected.
    if (g_cached_spirv_version.has_value()) {
      spirv_version = g_cached_spirv_version.value();
    } else {
      // Test SPIR-V 1.5, fall back to 1.0 if it fails.
      REXGPU_INFO("Testing SPIR-V 1.5 support...");

      if (TestSpirvVersionSupport(vulkan_device, spv::Spv_1_5)) {
        spirv_version = spv::Spv_1_5;
        REXGPU_INFO("SPIR-V 1.5 test: PASSED - using SPIR-V 1.5");
      } else {
        spirv_version = spv::Spv_1_0;
        REXGPU_WARN("SPIR-V 1.5 test: FAILED - falling back to SPIR-V 1.0");
      }

      // Cache the detected version
      g_cached_spirv_version = static_cast<spv::SpvVersion>(spirv_version);
    }
  }
}

u64 SPIRVShaderTranslator::GetDefaultVertexShaderModification(
    u32 dynamic_addressable_register_count,
    Shader::HostVertexShaderType host_vertex_shader_type) const {
  Modification shader_modification;
  shader_modification.vertex.dynamic_addressable_register_count =
      dynamic_addressable_register_count;
  shader_modification.vertex.host_vertex_shader_type = host_vertex_shader_type;
  return shader_modification.value;
}

u64 SPIRVShaderTranslator::GetDefaultPixelShaderModification(
    u32 dynamic_addressable_register_count) const {
  Modification shader_modification;
  shader_modification.pixel.dynamic_addressable_register_count = dynamic_addressable_register_count;
  return shader_modification.value;
}

std::vector<u8> SPIRVShaderTranslator::CreateDepthOnlyFragmentShader(
    Modification::DepthStencilMode depth_stencil_mode, bool zpd_total, bool viz_survey,
    u64 input_modification) {
  is_depth_only_fragment_shader_ = true;
  is_viz_survey_fragment_shader_ = viz_survey;
  // TODO(Triang3l): Handle in a nicer way (is_depth_only_fragment_shader_ is a
  // leftover from when a Shader object wasn't used during translation).
  Shader shader(xenos::ShaderType::kPixel, 0, nullptr, 0);
  string::StringBuffer instruction_disassembly_buffer;
  shader.AnalyzeUcode(instruction_disassembly_buffer, {});
  Modification modification(GetPixelShaderInputModification(input_modification));
  modification.pixel.depth_stencil_mode = depth_stencil_mode;
  modification.pixel.set_zpd_total(zpd_total);
  Shader::Translation& translation = *shader.GetOrCreateTranslation(modification.value);
  TranslateAnalyzedShader(translation);
  is_depth_only_fragment_shader_ = false;
  is_viz_survey_fragment_shader_ = false;
  return translation.GetTranslatedBinary();
}

std::vector<u8> SPIRVShaderTranslator::CreateDepthOnlyFragmentShader(
    xenos::MSAASamples fsi_msaa_samples, bool viz_survey, u64 input_modification) {
  // The sample count lives in depth_stencil_mode's bits on the FSI path.
  Modification modification(0);
  modification.pixel.set_fsi_msaa_samples(fsi_msaa_samples);
  return CreateDepthOnlyFragmentShader(modification.pixel.depth_stencil_mode, false, viz_survey,
                                       input_modification);
}

u64 SPIRVShaderTranslator::GetPixelShaderInputModification(u64 modification) {
  Modification pixel_modification(modification);
  Modification input_modification(0);
  // Interpolators take consecutive locations whichever ones are used.
  // Centroid sampling doesn't change the signature rows.
  u32 interpolator_count = rex::BitCount(pixel_modification.pixel.interpolator_mask);
  input_modification.pixel.interpolator_mask = (UINT32_C(1) << interpolator_count) - 1;
  input_modification.pixel.param_gen_point = pixel_modification.pixel.param_gen_point;
  return input_modification.value;
}

void SPIRVShaderTranslator::Reset() {
  ShaderTranslator::Reset();

  builder_.reset();

  uniform_float_constants_ = spv::NoResult;

  // Vertex shader inputs.
  input_vertex_index_ = spv::NoResult;
  // Tessellation evaluation shader inputs.
  input_control_point_index_ = spv::NoResult;
  input_tess_coord_ = spv::NoResult;
  // Pixel shader inputs.
  input_point_coordinates_ = spv::NoResult;
  input_fragment_coordinates_ = spv::NoResult;
  input_front_facing_ = spv::NoResult;
  input_sample_mask_ = spv::NoResult;
  // Barycentric interpolation inputs.
  input_barycentric_coord_ = spv::NoResult;
  input_barycentric_coord_no_persp_ = spv::NoResult;
  std::ranges::fill(input_interpolators_per_vertex_, spv::NoResult);
  std::ranges::fill(input_output_interpolators_, spv::NoResult);
  std::ranges::fill(var_main_rect_list_guest_interpolators_, spv::NoResult);
  output_point_coordinates_ = spv::NoResult;
  output_point_size_ = spv::NoResult;

  sampler_bindings_.clear();
  translated_texture_bindings_.clear();

  main_interface_.clear();
  bisect_instruction_index_ = 0;
  bisect_current_instruction_ = UINT32_MAX;
  bisect_snapshot_emitted_ = false;
  var_main_bisect_snapshot_ = spv::NoResult;
  var_main_estimate_coefficients_.fill(spv::NoResult);
  var_main_registers_ = spv::NoResult;
  main_interpolators_unmodified_ = 0;
  var_main_interpolator_guest_center_deltas_.fill(spv::NoResult);
  var_main_memexport_address_ = spv::NoResult;
  for (size_t memexport_em_index = 0; memexport_em_index < rex::CountOf(var_main_memexport_data_);
       ++memexport_em_index) {
    var_main_memexport_data_[memexport_em_index] = spv::NoResult;
  }
  var_main_memexport_data_written_ = spv::NoResult;
  main_memexport_allowed_ = spv::NoResult;
  var_main_point_size_edge_flag_kill_vertex_ = spv::NoResult;
  main_vertex_rect_list_as_triangle_strip_ = false;
  var_main_rect_list_strip_vertex_ = spv::NoResult;
  var_main_rect_list_guest_vertex_indices_ = spv::NoResult;
  var_main_rect_list_guest_positions_ = spv::NoResult;
  main_rect_list_loop_vertex_index_ = spv::NoResult;
  main_rect_list_loop_vertex_index_next_ = spv::NoResult;
  var_main_kill_pixel_ = spv::NoResult;
  var_main_fsi_color_written_ = spv::NoResult;
  var_main_fsi_zpd_samples_.fill(spv::NoResult);
  var_main_zpd_coverage_ = spv::NoResult;
  std::ranges::fill(output_fragment_data_, spv::NoResult);
  output_or_var_fragment_depth_ = spv::NoResult;
  output_fragment_depth_ = spv::NoResult;
  main_fbo_depth_unbiased_ = spv::NoResult;
  main_fbo_depth_derivatives_.fill(spv::NoResult);

  main_switch_op_.reset();
  main_switch_next_pc_phi_operands_.clear();
  main_rect_list_loop_header_ = nullptr;
  main_rect_list_loop_continue_ = nullptr;
  main_rect_list_loop_merge_ = nullptr;

  cf_exec_conditional_merge_ = nullptr;
  cf_instruction_predicate_merge_ = nullptr;
}

u32 SPIRVShaderTranslator::GetModificationRegisterCount() const {
  Modification modification = GetSPIRVShaderModification();
  return IsVertexShader() ? modification.vertex.dynamic_addressable_register_count
                          : modification.pixel.dynamic_addressable_register_count;
}

bool SPIRVShaderTranslator::BisectTargetsCurrentShader() const {
  if (settings_.shader_bisect_ps_hash.Get().empty()) {
    return false;
  }
  u64 hash = std::strtoull(settings_.shader_bisect_ps_hash.Get().c_str(), nullptr, 16);
  return hash && hash == GetCurrentShader().GetUcodeDataHash();
}

bool SPIRVShaderTranslator::BisectSkipsInstruction() {
  if (!BisectTargetsCurrentShader()) {
    return false;
  }
  bisect_current_instruction_ = bisect_instruction_index_++;
  return settings_.shader_bisect_cut.Get() && settings_.shader_bisect_instruction.Get() >= 0 &&
         bisect_current_instruction_ > u32(settings_.shader_bisect_instruction.Get());
}

void SPIRVShaderTranslator::BisectSnapshotAfterInstruction() {
  if (var_main_bisect_snapshot_ == spv::NoResult || settings_.shader_bisect_instruction.Get() < 0 ||
      bisect_current_instruction_ != u32(settings_.shader_bisect_instruction.Get())) {
    return;
  }
  BisectStoreSnapshot();
}

void SPIRVShaderTranslator::BisectStoreSnapshot() {
  StartNewBlockIfTerminated();
  id_vector_temp_.clear();
  id_vector_temp_.push_back(builder_->makeIntConstant(settings_.shader_bisect_register.Get()));
  builder_->createStore(
      builder_->createLoad(builder_->createAccessChain(spv::StorageClassFunction,
                                                       var_main_registers_, id_vector_temp_),
                           spv::NoPrecision),
      var_main_bisect_snapshot_);
  bisect_snapshot_emitted_ = true;
}

void SPIRVShaderTranslator::BisectOverrideColorOutput() {
  if (var_main_bisect_snapshot_ == spv::NoResult ||
      output_or_var_fragment_data_[0] == spv::NoResult) {
    return;
  }
  StartNewBlockIfTerminated();
  // Past the last instruction the snapshot is the register's final value.
  if (!bisect_snapshot_emitted_) {
    BisectStoreSnapshot();
  }
  spv::Id value = builder_->createLoad(var_main_bisect_snapshot_, spv::NoPrecision);
  spv::Id classified = spv::NoResult;
  switch (settings_.shader_bisect_probe.Get()) {
    case 1:
      classified = builder_->createUnaryOp(spv::OpIsNan, type_bool4, value);
      break;
    case 2:
      classified = builder_->createUnaryOp(spv::OpIsInf, type_bool4, value);
      break;
    case 3:
      classified =
          builder_->createBinOp(spv::OpFOrdGreaterThanEqual, type_bool4,
                                builder_->CreateUnaryBuiltinCall(
                                    type_float4, ext_inst_glsl_std_450_, GLSLstd450FAbs, value),
                                const_float4_1);
      break;
    default:
      break;
  }
  if (classified != spv::NoResult) {
    value = builder_->createTriOp(spv::OpSelect, type_float4, classified, const_float4_1,
                                  const_float4_0);
  }
  builder_->createStore(value, output_or_var_fragment_data_[0]);
  // The FSI path writes only the colors the shader marked as written.
  if (var_main_fsi_color_written_ != spv::NoResult) {
    builder_->createStore(
        builder_->createBinOp(spv::OpBitwiseOr, type_uint,
                              builder_->createLoad(var_main_fsi_color_written_, spv::NoPrecision),
                              builder_->makeUintConstant(u32(1))),
        var_main_fsi_color_written_);
  }
  REXGPU_INFO("shader_bisect: shader {:016X} {} instruction {} of {}, r{} to oC0",
              GetCurrentShader().GetUcodeDataHash(),
              settings_.shader_bisect_cut.Get() ? "cut after" : "snapshot after",
              settings_.shader_bisect_instruction.Get(), bisect_instruction_index_,
              settings_.shader_bisect_register.Get());
}

void SPIRVShaderTranslator::StartTranslation() {
  // TODO(Triang3l): Logger.
  builder_ = std::make_unique<SPIRVBuilder>(features_.spirv_version, (kSPIRVMagicToolID << 16) | 1,
                                            nullptr);
  builder_->SetAllowContraction(features_.allow_float_contraction);
  builder_->SetNoContractionAll(settings_.spirv_no_contraction_all.Get());

  builder_->addCapability(IsSpirvTessEvalShader() ? spv::CapabilityTessellation
                                                  : spv::CapabilityShader);
  if (features_.spirv_version < spv::Spv_1_4) {
    if (features_.signed_zero_inf_nan_preserve_float32 || features_.denorm_flush_to_zero_float32 ||
        features_.rounding_mode_rte_float32 || RoundsTowardZeroInHardware()) {
      builder_->addExtension("SPV_KHR_float_controls");
    }
  }
  ext_inst_glsl_std_450_ = builder_->import("GLSL.std.450");
  builder_->setMemoryModel(spv::AddressingModelLogical, spv::MemoryModelGLSL450);
  builder_->setSource(spv::SourceLanguageUnknown, 0);

  type_void_ = builder_->makeVoidType();
  type_bool = builder_->makeBoolType();
  type_bool2 = builder_->makeVectorType(type_bool, 2);
  type_bool3_ = builder_->makeVectorType(type_bool, 3);
  type_bool4 = builder_->makeVectorType(type_bool, 4);
  type_int = builder_->makeIntType(32);
  type_int2_ = builder_->makeVectorType(type_int, 2);
  type_int3_ = builder_->makeVectorType(type_int, 3);
  type_int4 = builder_->makeVectorType(type_int, 4);
  type_uint = builder_->makeUintType(32);
  type_uint2 = builder_->makeVectorType(type_uint, 2);
  type_uint3_ = builder_->makeVectorType(type_uint, 3);
  type_uint4 = builder_->makeVectorType(type_uint, 4);
  type_float = builder_->makeFloatType(32);
  type_float2 = builder_->makeVectorType(type_float, 2);
  type_float3 = builder_->makeVectorType(type_float, 3);
  type_float4 = builder_->makeVectorType(type_float, 4);

  const_int_0_ = builder_->makeIntConstant(0);
  id_vector_temp_.clear();
  for (u32 i = 0; i < 4; ++i) {
    id_vector_temp_.push_back(const_int_0_);
  }
  const_int4_0_ = builder_->makeCompositeConstant(type_int4, id_vector_temp_);
  const_uint_0_ = builder_->makeUintConstant(0);
  id_vector_temp_.clear();
  for (u32 i = 0; i < 4; ++i) {
    id_vector_temp_.push_back(const_uint_0_);
  }
  const_uint4_0_ = builder_->makeCompositeConstant(type_uint4, id_vector_temp_);
  const_float_0 = builder_->makeFloatConstant(0.0f);
  id_vector_temp_.clear();
  id_vector_temp_.push_back(const_float_0);
  for (u32 i = 1; i < 4; ++i) {
    id_vector_temp_.push_back(const_float_0);
    const_float_vectors_0[i] =
        builder_->makeCompositeConstant(type_float_vectors[i], id_vector_temp_);
  }
  const_float_1 = builder_->makeFloatConstant(1.0f);
  id_vector_temp_.clear();
  id_vector_temp_.push_back(const_float_1);
  for (u32 i = 1; i < 4; ++i) {
    id_vector_temp_.push_back(const_float_1);
    const_float_vectors_1[i] =
        builder_->makeCompositeConstant(type_float_vectors[i], id_vector_temp_);
  }
  id_vector_temp_.clear();
  id_vector_temp_.push_back(const_float_0);
  id_vector_temp_.push_back(const_float_1);
  const_float2_0_1_ = builder_->makeCompositeConstant(type_float2, id_vector_temp_);

  // Common uniform buffer - system constants.
  struct SystemConstant {
    const char* name;
    size_t offset;
    spv::Id type;
  };
  spv::Id type_float4_array_4 =
      builder_->makeArrayType(type_float4, builder_->makeUintConstant(4), sizeof(float) * 4);
  builder_->addDecoration(type_float4_array_4, spv::DecorationArrayStride, sizeof(float) * 4);
  spv::Id type_uint4_array_2 =
      builder_->makeArrayType(type_uint4, builder_->makeUintConstant(2), sizeof(u32) * 4);
  builder_->addDecoration(type_uint4_array_2, spv::DecorationArrayStride, sizeof(u32) * 4);
  spv::Id type_uint4_array_4 =
      builder_->makeArrayType(type_uint4, builder_->makeUintConstant(4), sizeof(u32) * 4);
  builder_->addDecoration(type_uint4_array_4, spv::DecorationArrayStride, sizeof(u32) * 4);
  spv::Id type_uint4_array_8 =
      builder_->makeArrayType(type_uint4, builder_->makeUintConstant(8), sizeof(u32) * 4);
  builder_->addDecoration(type_uint4_array_8, spv::DecorationArrayStride, sizeof(u32) * 4);
  spv::Id type_float4_array_6 =
      builder_->makeArrayType(type_float4, builder_->makeUintConstant(6), sizeof(float) * 4);
  builder_->addDecoration(type_float4_array_6, spv::DecorationArrayStride, sizeof(float) * 4);
  const SystemConstant system_constants[] = {
      {"flags", offsetof(SystemConstants, flags), type_uint},
      {"vertex_index_load_address", offsetof(SystemConstants, vertex_index_load_address),
       type_uint},
      {"vertex_index_count", offsetof(SystemConstants, vertex_index_count), type_uint},
      {"vertex_index_endian", offsetof(SystemConstants, vertex_index_endian), type_uint},
      {"vertex_base_index", offsetof(SystemConstants, vertex_base_index), type_int},
      {"guard_band_clip_adj", offsetof(SystemConstants, guard_band_clip_adj), type_float2},
      {"ndc_scale", offsetof(SystemConstants, ndc_scale), type_float3},
      {"point_vertex_diameter_min", offsetof(SystemConstants, point_vertex_diameter_min),
       type_float},
      {"ndc_offset", offsetof(SystemConstants, ndc_offset), type_float3},
      {"point_vertex_diameter_max", offsetof(SystemConstants, point_vertex_diameter_max),
       type_float},
      {"point_constant_diameter", offsetof(SystemConstants, point_constant_diameter), type_float2},
      {"point_screen_diameter_to_ndc_radius",
       offsetof(SystemConstants, point_screen_diameter_to_ndc_radius), type_float2},
      {"texture_swizzled_signs", offsetof(SystemConstants, texture_swizzled_signs),
       type_uint4_array_2},
      {"texture_swizzles", offsetof(SystemConstants, texture_swizzles), type_uint4_array_4},
      {"textures_resolved", offsetof(SystemConstants, textures_resolved), type_uint},
      {"alpha_test_reference", offsetof(SystemConstants, alpha_test_reference), type_float},
      {"alpha_to_mask", offsetof(SystemConstants, alpha_to_mask), type_uint},
      {"zpd_fsi_counter_index", offsetof(SystemConstants, zpd_fsi_counter_index), type_uint},
      {"edram_32bpp_tile_pitch_dwords_scaled",
       offsetof(SystemConstants, edram_32bpp_tile_pitch_dwords_scaled), type_uint},
      {"edram_depth_base_dwords_scaled", offsetof(SystemConstants, edram_depth_base_dwords_scaled),
       type_uint},
      {"guard_band_discard_adj", offsetof(SystemConstants, guard_band_discard_adj), type_float2},
      {"color_exp_bias", offsetof(SystemConstants, color_exp_bias), type_float4},
      {"edram_poly_offset_front_scale", offsetof(SystemConstants, edram_poly_offset_front_scale),
       type_float},
      {"edram_poly_offset_back_scale", offsetof(SystemConstants, edram_poly_offset_back_scale),
       type_float},
      {"edram_poly_offset_front_offset", offsetof(SystemConstants, edram_poly_offset_front_offset),
       type_float},
      {"edram_poly_offset_back_offset", offsetof(SystemConstants, edram_poly_offset_back_offset),
       type_float},
      {"edram_stencil_front", offsetof(SystemConstants, edram_stencil_front), type_uint2},
      {"edram_stencil_back", offsetof(SystemConstants, edram_stencil_back), type_uint2},
      {"edram_rt_base_dwords_scaled", offsetof(SystemConstants, edram_rt_base_dwords_scaled),
       type_uint4},
      {"edram_rt_blend_factors_ops", offsetof(SystemConstants, edram_rt_blend_factors_ops),
       type_uint4},
      {"edram_rt_keep_mask", offsetof(SystemConstants, edram_rt_keep_mask), type_uint4_array_2},
      {"edram_rt_clamp", offsetof(SystemConstants, edram_rt_clamp), type_float4_array_4},
      {"edram_blend_constant", offsetof(SystemConstants, edram_blend_constant), type_float4},
      {"user_clip_planes", offsetof(SystemConstants, user_clip_planes), type_float4_array_6},
      {"tessellation_factor_range", offsetof(SystemConstants, tessellation_factor_range),
       type_float2},
      {"tessellation_vertex_index_endian",
       offsetof(SystemConstants, tessellation_vertex_index_endian), type_uint},
      {"tessellation_vertex_index_offset",
       offsetof(SystemConstants, tessellation_vertex_index_offset), type_uint},
      {"tessellation_vertex_index_min_max",
       offsetof(SystemConstants, tessellation_vertex_index_min_max), type_uint2},
      {"interpreter_ucode_base_dwords", offsetof(SystemConstants, interpreter_ucode_base_dwords),
       type_uint},
      {"interpreter_cf_instr_count", offsetof(SystemConstants, interpreter_cf_instr_count),
       type_uint},
      {"texture_integer_scale_bits", offsetof(SystemConstants, texture_integer_scale_bits),
       type_uint4_array_8},
      {"param_gen_window_offset", offsetof(SystemConstants, param_gen_window_offset), type_float2},
  };
  id_vector_temp_.clear();
  id_vector_temp_.reserve(rex::CountOf(system_constants));
  for (size_t i = 0; i < rex::CountOf(system_constants); ++i) {
    id_vector_temp_.push_back(system_constants[i].type);
  }
  spv::Id type_system_constants = builder_->makeStructType(id_vector_temp_, "XeSystemConstants");
  for (size_t i = 0; i < rex::CountOf(system_constants); ++i) {
    const SystemConstant& system_constant = system_constants[i];
    builder_->addMemberName(type_system_constants, static_cast<unsigned int>(i),
                            system_constant.name);
    builder_->addMemberDecoration(type_system_constants, static_cast<unsigned int>(i),
                                  spv::DecorationOffset, int(system_constant.offset));
  }
  builder_->addDecoration(type_system_constants, spv::DecorationBlock);
  uniform_system_constants_ =
      builder_->createVariable(spv::NoPrecision, spv::StorageClassUniform, type_system_constants,
                               "xe_uniform_system_constants");
  builder_->addDecoration(uniform_system_constants_, spv::DecorationDescriptorSet,
                          int(kDescriptorSetConstants));
  builder_->addDecoration(uniform_system_constants_, spv::DecorationBinding,
                          int(kConstantBufferSystem));
  if (features_.spirv_version >= spv::Spv_1_4) {
    main_interface_.push_back(uniform_system_constants_);
  }

  bool memexport_used = IsMemoryExportUsed();

  if (!is_depth_only_fragment_shader_) {
    // Common uniform buffer - float constants.
    u32 float_constant_count = GetCurrentShader().GetConstantRegisterMap().float_count;
    if (float_constant_count) {
      id_vector_temp_.clear();
      id_vector_temp_.push_back(builder_->makeArrayType(
          type_float4, builder_->makeUintConstant(float_constant_count), sizeof(float) * 4));
      // Currently (as of October 24, 2020) makeArrayType only uses the stride
      // to check if deduplication can be done - the array stride decoration
      // needs to be applied explicitly.
      builder_->addDecoration(id_vector_temp_.back(), spv::DecorationArrayStride,
                              sizeof(float) * 4);
      spv::Id type_float_constants = builder_->makeStructType(id_vector_temp_, "XeFloatConstants");
      builder_->addMemberName(type_float_constants, 0, "float_constants");
      builder_->addMemberDecoration(type_float_constants, 0, spv::DecorationOffset, 0);
      builder_->addDecoration(type_float_constants, spv::DecorationBlock);
      uniform_float_constants_ =
          builder_->createVariable(spv::NoPrecision, spv::StorageClassUniform, type_float_constants,
                                   "xe_uniform_float_constants");
      builder_->addDecoration(uniform_float_constants_, spv::DecorationDescriptorSet,
                              int(kDescriptorSetConstants));
      builder_->addDecoration(
          uniform_float_constants_, spv::DecorationBinding,
          int(IsPixelShader() ? kConstantBufferFloatPixel : kConstantBufferFloatVertex));
      if (features_.spirv_version >= spv::Spv_1_4) {
        main_interface_.push_back(uniform_float_constants_);
      }
    }

    // Common uniform buffer - bool and loop constants.
    // Uniform buffers must have std140 packing, so using arrays of 4-component
    // vectors instead of scalar arrays because the latter would have padding to
    // 16 bytes in each element.
    id_vector_temp_.clear();
    // 256 bool constants.
    id_vector_temp_.push_back(
        builder_->makeArrayType(type_uint4, builder_->makeUintConstant(2), sizeof(u32) * 4));
    builder_->addDecoration(id_vector_temp_.back(), spv::DecorationArrayStride, sizeof(u32) * 4);
    // 32 loop constants.
    id_vector_temp_.push_back(
        builder_->makeArrayType(type_uint4, builder_->makeUintConstant(8), sizeof(u32) * 4));
    builder_->addDecoration(id_vector_temp_.back(), spv::DecorationArrayStride, sizeof(u32) * 4);
    spv::Id type_bool_loop_constants =
        builder_->makeStructType(id_vector_temp_, "XeBoolLoopConstants");
    builder_->addMemberName(type_bool_loop_constants, 0, "bool_constants");
    builder_->addMemberDecoration(type_bool_loop_constants, 0, spv::DecorationOffset, 0);
    builder_->addMemberName(type_bool_loop_constants, 1, "loop_constants");
    builder_->addMemberDecoration(type_bool_loop_constants, 1, spv::DecorationOffset,
                                  sizeof(u32) * 8);
    builder_->addDecoration(type_bool_loop_constants, spv::DecorationBlock);
    uniform_bool_loop_constants_ =
        builder_->createVariable(spv::NoPrecision, spv::StorageClassUniform,
                                 type_bool_loop_constants, "xe_uniform_bool_loop_constants");
    builder_->addDecoration(uniform_bool_loop_constants_, spv::DecorationDescriptorSet,
                            int(kDescriptorSetConstants));
    builder_->addDecoration(uniform_bool_loop_constants_, spv::DecorationBinding,
                            int(kConstantBufferBoolLoop));
    if (features_.spirv_version >= spv::Spv_1_4) {
      main_interface_.push_back(uniform_bool_loop_constants_);
    }

    // Common uniform buffer - fetch constants (32 x 6 uints packed in std140 as
    // 4-component vectors).
    id_vector_temp_.clear();
    id_vector_temp_.push_back(builder_->makeArrayType(
        type_uint4, builder_->makeUintConstant(32 * 6 / 4), sizeof(u32) * 4));
    builder_->addDecoration(id_vector_temp_.back(), spv::DecorationArrayStride, sizeof(u32) * 4);
    spv::Id type_fetch_constants = builder_->makeStructType(id_vector_temp_, "XeFetchConstants");
    builder_->addMemberName(type_fetch_constants, 0, "fetch_constants");
    builder_->addMemberDecoration(type_fetch_constants, 0, spv::DecorationOffset, 0);
    builder_->addDecoration(type_fetch_constants, spv::DecorationBlock);
    uniform_fetch_constants_ =
        builder_->createVariable(spv::NoPrecision, spv::StorageClassUniform, type_fetch_constants,
                                 "xe_uniform_fetch_constants");
    builder_->addDecoration(uniform_fetch_constants_, spv::DecorationDescriptorSet,
                            int(kDescriptorSetConstants));
    builder_->addDecoration(uniform_fetch_constants_, spv::DecorationBinding,
                            int(kConstantBufferFetch));
    if (features_.spirv_version >= spv::Spv_1_4) {
      main_interface_.push_back(uniform_fetch_constants_);
    }

    // Common storage buffers - shared memory uint[], each 128 MB or larger,
    // depending on what's possible on the device.
    id_vector_temp_.clear();
    id_vector_temp_.push_back(builder_->makeRuntimeArray(type_uint));
    // Storage buffers have std430 packing, no padding to 4-component vectors.
    builder_->addDecoration(id_vector_temp_.back(), spv::DecorationArrayStride, sizeof(u32));
    spv::Id type_shared_memory = builder_->makeStructType(id_vector_temp_, "XeSharedMemory");
    builder_->addMemberName(type_shared_memory, 0, "shared_memory");
    builder_->addMemberDecoration(type_shared_memory, 0, spv::DecorationRestrict);
    if (!memexport_used) {
      builder_->addMemberDecoration(type_shared_memory, 0, spv::DecorationNonWritable);
    }
    builder_->addMemberDecoration(type_shared_memory, 0, spv::DecorationOffset, 0);
    builder_->addDecoration(type_shared_memory, features_.spirv_version >= spv::Spv_1_3
                                                    ? spv::DecorationBlock
                                                    : spv::DecorationBufferBlock);
    unsigned int shared_memory_binding_count = 1 << GetSharedMemoryStorageBufferCountLog2();
    if (shared_memory_binding_count > 1) {
      type_shared_memory = builder_->makeArrayType(
          type_shared_memory, builder_->makeUintConstant(shared_memory_binding_count), 0);
    }
    buffers_shared_memory_ = builder_->createVariable(spv::NoPrecision,
                                                      features_.spirv_version >= spv::Spv_1_3
                                                          ? spv::StorageClassStorageBuffer
                                                          : spv::StorageClassUniform,
                                                      type_shared_memory, "xe_shared_memory");
    builder_->addDecoration(buffers_shared_memory_, spv::DecorationDescriptorSet,
                            int(kDescriptorSetSharedMemoryAndEDRAM));
    builder_->addDecoration(buffers_shared_memory_, spv::DecorationBinding, 0);
    if (features_.spirv_version >= spv::Spv_1_4) {
      main_interface_.push_back(buffers_shared_memory_);
    }
  }

  if (IsVertexShader()) {
    StartVertexOrTessEvalShaderBeforeMain();
  } else if (IsPixelShader()) {
    StartFragmentShaderBeforeMain();
  }

  // Begin the main function.
  std::vector<spv::Id> main_param_types;
  std::vector<std::vector<spv::Decoration>> main_precisions;
  spv::Block* function_main_entry;
  function_main_ =
      builder_->makeFunctionEntry(spv::NoPrecision, type_void_, "main", main_param_types,
                                  main_precisions, &function_main_entry);

  // Load the flags system constant since it may be used in many places.
  id_vector_temp_.clear();
  id_vector_temp_.push_back(builder_->makeIntConstant(kSystemConstantFlags));
  main_system_constant_flags_ =
      builder_->createLoad(builder_->createAccessChain(spv::StorageClassUniform,
                                                       uniform_system_constants_, id_vector_temp_),
                           spv::NoPrecision);

  if (!is_depth_only_fragment_shader_) {
    // Begin ucode translation. Initialize everything, even without defined
    // defaults, for safety.
    var_main_predicate_ =
        builder_->createVariable(spv::NoPrecision, spv::StorageClassFunction, type_bool,
                                 "xe_var_predicate", builder_->makeBoolConstant(false));
    var_main_loop_count_ =
        builder_->createVariable(spv::NoPrecision, spv::StorageClassFunction, type_uint4,
                                 "xe_var_loop_count", const_uint4_0_);
    var_main_address_register_ =
        builder_->createVariable(spv::NoPrecision, spv::StorageClassFunction, type_int,
                                 "xe_var_address_register", const_int_0_);
    var_main_loop_address_ =
        builder_->createVariable(spv::NoPrecision, spv::StorageClassFunction, type_int4,
                                 "xe_var_loop_address", const_int4_0_);
    var_main_previous_scalar_ =
        builder_->createVariable(spv::NoPrecision, spv::StorageClassFunction, type_float,
                                 "xe_var_previous_scalar", const_float_0);
    var_main_vfetch_address_ =
        builder_->createVariable(spv::NoPrecision, spv::StorageClassFunction, type_int,
                                 "xe_var_vfetch_address", const_int_0_);
    var_main_vfetch_bound_ = builder_->createVariable(
        spv::NoPrecision, spv::StorageClassFunction, type_int, "xe_var_vfetch_bound", const_int_0_);
    var_main_tfetch_lod_ = builder_->createVariable(spv::NoPrecision, spv::StorageClassFunction,
                                                    type_float, "xe_var_tfetch_lod", const_float_0);
    var_main_tfetch_gradients_h_ =
        builder_->createVariable(spv::NoPrecision, spv::StorageClassFunction, type_float3,
                                 "xe_var_tfetch_gradients_h", const_float3_0);
    var_main_tfetch_gradients_v_ =
        builder_->createVariable(spv::NoPrecision, spv::StorageClassFunction, type_float3,
                                 "xe_var_tfetch_gradients_v", const_float3_0);
    if (GetRegisterCount()) {
      // Pass stride -1 to force creation of a new type without decoration
      // to avoid reusing types with ArrayStride decorations
      spv::Id type_register_array =
          builder_->makeArrayType(type_float4, builder_->makeUintConstant(GetRegisterCount()), -1);
      var_main_registers_ = builder_->createVariable(spv::NoPrecision, spv::StorageClassFunction,
                                                     type_register_array, "xe_var_registers");
      if (IsPixelShader() && BisectTargetsCurrentShader() &&
          settings_.shader_bisect_register.Get() >= 0 &&
          u32(settings_.shader_bisect_register.Get()) < GetRegisterCount()) {
        var_main_bisect_snapshot_ =
            builder_->createVariable(spv::NoPrecision, spv::StorageClassFunction, type_float4,
                                     "xe_var_bisect_snapshot", const_float4_0);
      }
    }
    if (memexport_used) {
      var_main_memexport_address_ =
          builder_->createVariable(spv::NoPrecision, spv::StorageClassFunction, type_float4,
                                   "xe_var_memexport_address", const_float4_0);
      u8 memexport_em_remaining = GetCurrentShader().GetMemExportEMWritten();
      u32 memexport_em_index;
      while (rex::bit_scan_forward(memexport_em_remaining, &memexport_em_index)) {
        memexport_em_remaining &= ~(u8(1) << memexport_em_index);
        var_main_memexport_data_[memexport_em_index] = builder_->createVariable(
            spv::NoPrecision, spv::StorageClassFunction, type_float4,
            std::format("xe_var_memexport_data_{}", memexport_em_index).c_str(), const_float4_0);
      }
      var_main_memexport_data_written_ =
          builder_->createVariable(spv::NoPrecision, spv::StorageClassFunction, type_uint,
                                   "xe_var_memexport_data_written", const_uint_0_);
    }
  }

  // Write the execution model-specific prologue with access to variables in the
  // main function.
  if (IsVertexShader()) {
    StartVertexOrTessEvalShaderInMain();
  } else if (IsPixelShader()) {
    StartFragmentShaderInMain();
  }

  if (is_depth_only_fragment_shader_) {
    return;
  }

  if (main_vertex_rect_list_as_triangle_strip_) {
    REX_ASSERT(IsSpirvVertexShader());
    REX_ASSERT(var_main_rect_list_guest_vertex_indices_ != spv::NoResult);

    // Run the translated guest vertex shader 3 times for the rectangle
    // vertices, and store the results to build the triangle strip vertex in
    // CompleteVertexOrTessEvalShaderInMain. Only reachable on hosts without
    // geometry shaders (currently Metal; MoltenVK / GS-less Vulkan also land
    // here), selected by PrimitiveProcessor via kRectangleListAsTriangleStrip.
    // TODO(has207): Replace this 3x-VS hack with a Metal mesh shader once
    // Xenia has a mesh-shader authoring path. SPIRV-Cross supports MSL mesh
    // shaders (ExecutionModelMeshEXT) but not geometry shaders, so rect/point
    // expansion could be expressed cleanly as SPIR-V mesh shaders and
    // translated the same way the rest of the pipeline is. Same applies to
    // kPointListAsTriangleStrip.
    spv::Block& main_rect_list_loop_pre_header = *builder_->getBuildPoint();
    main_rect_list_loop_header_ = &builder_->makeNewBlock();
    spv::Block& main_rect_list_loop_body = builder_->makeNewBlock();
    main_rect_list_loop_continue_ = new spv::Block(builder_->getUniqueId(), *function_main_);
    main_rect_list_loop_merge_ = new spv::Block(builder_->getUniqueId(), *function_main_);
    builder_->createBranch(main_rect_list_loop_header_);

    builder_->setBuildPoint(main_rect_list_loop_header_);
    id_vector_temp_.clear();
    id_vector_temp_.push_back(const_int_0_);
    id_vector_temp_.push_back(main_rect_list_loop_pre_header.getId());
    main_rect_list_loop_vertex_index_next_ = builder_->getUniqueId();
    id_vector_temp_.push_back(main_rect_list_loop_vertex_index_next_);
    id_vector_temp_.push_back(main_rect_list_loop_continue_->getId());
    main_rect_list_loop_vertex_index_ = builder_->createOp(spv::OpPhi, type_int, id_vector_temp_);
    spv::Id main_rect_list_loop_condition =
        builder_->createBinOp(spv::OpSLessThan, type_bool, main_rect_list_loop_vertex_index_,
                              builder_->makeIntConstant(3));
    uint_vector_temp_.clear();
    builder_->createLoopMerge(main_rect_list_loop_merge_, main_rect_list_loop_continue_,
                              spv::LoopControlDontUnrollMask, uint_vector_temp_);
    builder_->createConditionalBranch(main_rect_list_loop_condition, &main_rect_list_loop_body,
                                      main_rect_list_loop_merge_);

    builder_->setBuildPoint(&main_rect_list_loop_body);
    ResetUcodeInvocationStateInMain();
    ResetVertexShaderInvocationStateInMain();
    id_vector_temp_.clear();
    id_vector_temp_.push_back(main_rect_list_loop_vertex_index_);
    WriteVertexIndexToRegister0(builder_->createLoad(
        builder_->createAccessChain(spv::StorageClassFunction,
                                    var_main_rect_list_guest_vertex_indices_, id_vector_temp_),
        spv::NoPrecision));
  }

  // Open the main loop.
  spv::Block& main_loop_pre_header = *builder_->getBuildPoint();
  main_loop_header_ = &builder_->makeNewBlock();
  spv::Block& main_loop_body = builder_->makeNewBlock();
  // Added later because the body has nested control flow, but according to the
  // specification:
  // "The order of blocks in a function must satisfy the rule that blocks appear
  //  before all blocks they dominate."
  main_loop_continue_ = new spv::Block(builder_->getUniqueId(), *function_main_);
  main_loop_merge_ = new spv::Block(builder_->getUniqueId(), *function_main_);
  builder_->createBranch(main_loop_header_);

  // If no jumps, don't create a switch, but still create a loop so exece can
  // break.
  bool has_main_switch = !GetCurrentShader().GetLabelAddresses().empty();

  // Main loop header - based on whether it's the first iteration (entered from
  // the function or from the continuation), choose the program counter.
  builder_->setBuildPoint(main_loop_header_);
  spv::Id main_loop_pc_current = spv::NoResult;
  if (has_main_switch) {
    // OpPhi must be the first in the block.
    id_vector_temp_.clear();
    id_vector_temp_.push_back(const_int_0_);
    id_vector_temp_.push_back(main_loop_pre_header.getId());
    main_loop_pc_next_ = builder_->getUniqueId();
    id_vector_temp_.push_back(main_loop_pc_next_);
    id_vector_temp_.push_back(main_loop_continue_->getId());
    main_loop_pc_current = builder_->createOp(spv::OpPhi, type_int, id_vector_temp_);
  }
  uint_vector_temp_.clear();
  builder_->createLoopMerge(main_loop_merge_, main_loop_continue_, spv::LoopControlDontUnrollMask,
                            uint_vector_temp_);
  builder_->createBranch(&main_loop_body);

  // Main loop body.
  builder_->setBuildPoint(&main_loop_body);
  if (has_main_switch) {
    // Create the program counter switch with cases for every label and for
    // label 0.
    main_switch_header_ = builder_->getBuildPoint();
    main_switch_merge_ = new spv::Block(builder_->getUniqueId(), *function_main_);
    builder_->createSelectionMerge(main_switch_merge_, spv::SelectionControlDontFlattenMask);
    main_switch_op_ = std::make_unique<spv::Instruction>(spv::OpSwitch);
    main_switch_op_->addIdOperand(main_loop_pc_current);
    main_switch_op_->addIdOperand(main_switch_merge_->getId());
    // The default case (the merge here) must have the header as a predecessor.
    main_switch_merge_->addPredecessor(main_switch_header_);
    // The instruction will be inserted later, when all cases are filled.
    // Insert and enter case 0.
    spv::Block* main_switch_case_0_block = new spv::Block(builder_->getUniqueId(), *function_main_);
    main_switch_op_->addImmediateOperand(0);
    main_switch_op_->addIdOperand(main_switch_case_0_block->getId());
    // Every switch case must have the OpSelectionMerge/OpSwitch block as a
    // predecessor.
    main_switch_case_0_block->addPredecessor(main_switch_header_);
    function_main_->addBlock(main_switch_case_0_block);
    builder_->setBuildPoint(main_switch_case_0_block);
  }
}

std::vector<u8> SPIRVShaderTranslator::CompleteTranslation() {
  if (!is_depth_only_fragment_shader_) {
    // Close flow control within the last switch case.
    CloseExecConditionals();
    bool has_main_switch = !GetCurrentShader().GetLabelAddresses().empty();
    // After the final exec (if it happened to be not exece, which would already
    // have a break branch), break from the switch if it exists, or from the
    // loop it doesn't.
    if (!builder_->getBuildPoint()->isTerminated()) {
      builder_->createBranch(has_main_switch ? main_switch_merge_ : main_loop_merge_);
    }
    if (has_main_switch) {
      // Insert the switch instruction with all cases added as operands.
      builder_->setBuildPoint(main_switch_header_);
      builder_->getBuildPoint()->addInstruction(std::move(main_switch_op_));
      // Build the main switch merge, breaking out of the loop after falling
      // through the end or breaking from exece (only continuing if a jump -
      // from a guest loop or from jmp/call - was made).
      function_main_->addBlock(main_switch_merge_);
      builder_->setBuildPoint(main_switch_merge_);
      builder_->createBranch(main_loop_merge_);
    }

    // Main loop continuation - choose the program counter based on the path
    // taken (-1 if not from a jump as a safe fallback, which would result in
    // not hitting any switch case and reaching the final break in the body).
    function_main_->addBlock(main_loop_continue_);
    builder_->setBuildPoint(main_loop_continue_);
    if (has_main_switch) {
      // OpPhi, if added, must be the first in the block.
      // If labels were added, but not jumps (for example, due to the call
      // instruction not being implemented as of October 18, 2020), send an
      // impossible program counter value (-1) to the OpPhi at the next
      // iteration.
      if (main_switch_next_pc_phi_operands_.empty()) {
        main_switch_next_pc_phi_operands_.push_back(builder_->makeIntConstant(-1));
      }
      std::unique_ptr<spv::Instruction> main_loop_pc_next_op = std::make_unique<spv::Instruction>(
          main_loop_pc_next_, type_int,
          main_switch_next_pc_phi_operands_.size() >= 2 ? spv::OpPhi : spv::OpCopyObject);
      for (spv::Id operand : main_switch_next_pc_phi_operands_) {
        main_loop_pc_next_op->addIdOperand(operand);
      }
      builder_->getBuildPoint()->addInstruction(std::move(main_loop_pc_next_op));
    }
    builder_->createBranch(main_loop_header_);

    // Add the main loop merge block and go back to the function.
    function_main_->addBlock(main_loop_merge_);
    builder_->setBuildPoint(main_loop_merge_);
    if (main_vertex_rect_list_as_triangle_strip_) {
      REX_ASSERT(main_rect_list_loop_vertex_index_ != spv::NoResult);
      REX_ASSERT(var_main_rect_list_guest_positions_ != spv::NoResult);

      // Store the current guest vertex shader outputs for this rectangle
      // vertex iteration.
      id_vector_temp_.clear();
      id_vector_temp_.push_back(builder_->makeIntConstant(kOutputPerVertexMemberPosition));
      spv::Id position = builder_->createLoad(
          builder_->createAccessChain(spv::StorageClassOutput, output_per_vertex_, id_vector_temp_),
          spv::NoPrecision);
      id_vector_temp_.clear();
      id_vector_temp_.push_back(main_rect_list_loop_vertex_index_);
      builder_->createStore(position, builder_->createAccessChain(
                                          spv::StorageClassFunction,
                                          var_main_rect_list_guest_positions_, id_vector_temp_));

      u32 interpolators_remaining = GetModificationInterpolatorMask();
      u32 interpolator_index;
      while (rex::bit_scan_forward(interpolators_remaining, &interpolator_index)) {
        interpolators_remaining &= ~(UINT32_C(1) << interpolator_index);
        spv::Id rect_list_interpolators =
            var_main_rect_list_guest_interpolators_[interpolator_index];
        REX_ASSERT(rect_list_interpolators != spv::NoResult);
        spv::Id interpolator =
            builder_->createLoad(input_output_interpolators_[interpolator_index], spv::NoPrecision);
        id_vector_temp_.clear();
        id_vector_temp_.push_back(main_rect_list_loop_vertex_index_);
        builder_->createStore(
            interpolator, builder_->createAccessChain(spv::StorageClassFunction,
                                                      rect_list_interpolators, id_vector_temp_));
      }

      // Finalize memexport for this guest vertex shader execution.
      ExportToMemory(GetCurrentShader().GetMemExportEMPotentiallyWrittenBeforeEnd());
      if (var_main_memexport_data_written_ != spv::NoResult) {
        builder_->createStore(const_uint_0_, var_main_memexport_data_written_);
      }

      builder_->createBranch(main_rect_list_loop_continue_);

      // Rectangle vertex loop continuation.
      function_main_->addBlock(main_rect_list_loop_continue_);
      builder_->setBuildPoint(main_rect_list_loop_continue_);
      std::unique_ptr<spv::Instruction> main_rect_list_vertex_index_next_op =
          std::make_unique<spv::Instruction>(main_rect_list_loop_vertex_index_next_, type_int,
                                             spv::OpIAdd);
      main_rect_list_vertex_index_next_op->addIdOperand(main_rect_list_loop_vertex_index_);
      main_rect_list_vertex_index_next_op->addIdOperand(builder_->makeIntConstant(1));
      builder_->getBuildPoint()->addInstruction(std::move(main_rect_list_vertex_index_next_op));
      builder_->createBranch(main_rect_list_loop_header_);

      // Rectangle vertex loop merge.
      function_main_->addBlock(main_rect_list_loop_merge_);
      builder_->setBuildPoint(main_rect_list_loop_merge_);
    }
  }

  // Write data for the last memexport.
  if (!main_vertex_rect_list_as_triangle_strip_) {
    ExportToMemory(GetCurrentShader().GetMemExportEMPotentiallyWrittenBeforeEnd());
  }

  if (IsVertexShader()) {
    CompleteVertexOrTessEvalShaderInMain();
  } else if (IsPixelShader()) {
    CompleteFragmentShaderInMain();
  }

  // End the main function.
  builder_->leaveFunction();

  // Make the main function the entry point.
  spv::ExecutionModel execution_model;
  if (IsPixelShader()) {
    execution_model = spv::ExecutionModelFragment;
    builder_->addExecutionMode(function_main_, spv::ExecutionModeOriginUpperLeft);
    if (IsExecutionModeEarlyFragmentTests()) {
      builder_->addExecutionMode(function_main_, spv::ExecutionModeEarlyFragmentTests);
    }
    // FSI handles depth manually.
    if (!edram_fragment_shader_interlock_ &&
        (GetCurrentShader().IsDepthWritten() || DSV_IsWritingFloat24Depth() ||
         DSV_IsApplyingPolygonOffset())) {
      builder_->addExecutionMode(function_main_, spv::ExecutionModeDepthReplacing);
      // Truncating float24 conversion of the rasterizer's own depth rounds
      // towards zero, so the output is always <= the original - announce that
      // to keep coarse early-Z culling possible. Matches SV_DepthLessEqual in
      // the DXBC backend.
      if (!GetCurrentShader().IsDepthWritten() && !DSV_IsApplyingPolygonOffset() &&
          GetHostRtShaderModification().pixel.depth_stencil_mode ==
              Modification::DepthStencilMode::kFloat24Truncating) {
        builder_->addExecutionMode(function_main_, spv::ExecutionModeDepthLess);
      }
    }
    if (edram_fragment_shader_interlock_) {
      // Accessing per-sample values, so interlocking just when there's common
      // coverage is enough if the device exposes that.
      if (features_.fragment_shader_sample_interlock &&
          !settings_.spirv_pixel_interlock_only.Get()) {
        builder_->addCapability(spv::CapabilityFragmentShaderSampleInterlockEXT);
        builder_->addExecutionMode(function_main_, spv::ExecutionModeSampleInterlockOrderedEXT);
      } else {
        builder_->addCapability(spv::CapabilityFragmentShaderPixelInterlockEXT);
        builder_->addExecutionMode(function_main_, spv::ExecutionModePixelInterlockOrderedEXT);
      }
    }
  } else {
    REX_ASSERT(IsVertexShader());
    if (IsSpirvTessEvalShader()) {
      execution_model = spv::ExecutionModelTessellationEvaluation;
      // Set tessellation execution modes based on the domain shader type.
      Modification shader_modification = GetSPIRVShaderModification();
      Shader::HostVertexShaderType host_type = shader_modification.vertex.host_vertex_shader_type;
      // Tessellation domain (triangles vs quads).
      switch (host_type) {
        case Shader::HostVertexShaderType::kTriangleDomainCPIndexed:
        case Shader::HostVertexShaderType::kTriangleDomainPatchIndexed:
          builder_->addExecutionMode(function_main_, spv::ExecutionModeTriangles);
          break;
        case Shader::HostVertexShaderType::kQuadDomainCPIndexed:
        case Shader::HostVertexShaderType::kQuadDomainPatchIndexed:
          builder_->addExecutionMode(function_main_, spv::ExecutionModeQuads);
          break;
        case Shader::HostVertexShaderType::kLineDomainCPIndexed:
        case Shader::HostVertexShaderType::kLineDomainPatchIndexed:
          builder_->addExecutionMode(function_main_, spv::ExecutionModeIsolines);
          break;
        default:
          REX_UNHANDLED_CASE(host_type);
          break;
      }
      // Tessellation spacing. In SPIR-V the spacing is part of the domain
      // shader rather than the hull shader. Match the Direct3D 12 hull shader
      // partitioning - integer (equal) for discrete, fractional even for
      // continuous and adaptive.
      builder_->addExecutionMode(function_main_, shader_modification.vertex.tessellation_mode ==
                                                         xenos::TessellationMode::kDiscrete
                                                     ? spv::ExecutionModeSpacingEqual
                                                     : spv::ExecutionModeSpacingFractionalEven);
      // Vertex ordering. Xenia does not flip the clip space Y on Vulkan
      // (origin_bottom_left is false, so ndc_scale.y keeps the guest sign), so
      // the tessellator must wind the same way as the Direct3D 12 hull shaders,
      // which use triangle_cw. Counter-clockwise here inverts the facing and
      // the guest backface culling removes the whole surface.
      builder_->addExecutionMode(function_main_, spv::ExecutionModeVertexOrderCw);
    } else {
      execution_model = spv::ExecutionModelVertex;
    }
  }
  if (features_.denorm_flush_to_zero_float32) {
    // Flush to zero, similar to the real hardware, also for things like Shader
    // Model 3 multiplication emulation.
    builder_->addCapability(spv::CapabilityDenormFlushToZero);
    builder_->addExecutionMode(function_main_, spv::ExecutionModeDenormFlushToZero, 32);
  }
  if (features_.signed_zero_inf_nan_preserve_float32 &&
      !settings_.spirv_disable_signed_zero_inf_nan_preserve.Get()) {
    // Signed zero used to get VFACE from ps_param_gen, also special behavior
    // for infinity in certain instructions (such as logarithm, reciprocal,
    // muls_prev2).
    builder_->addCapability(spv::CapabilitySignedZeroInfNanPreserve);
    builder_->addExecutionMode(function_main_, spv::ExecutionModeSignedZeroInfNanPreserve, 32);
  }
  if (RoundsTowardZeroInHardware()) {
    builder_->addCapability(spv::CapabilityRoundingModeRTZ);
    builder_->addExecutionMode(function_main_, spv::ExecutionModeRoundingModeRTZ, 32);
  } else if (features_.rounding_mode_rte_float32 &&
             !settings_.spirv_disable_rounding_mode_rte.Get()) {
    builder_->addCapability(spv::CapabilityRoundingModeRTE);
    builder_->addExecutionMode(function_main_, spv::ExecutionModeRoundingModeRTE, 32);
  }
  spv::Instruction* entry_point = builder_->addEntryPoint(execution_model, function_main_, "main");
  for (spv::Id interface_id : main_interface_) {
    entry_point->addIdOperand(interface_id);
  }

  if (!is_depth_only_fragment_shader_) {
    // Specify the binding indices for samplers when the number of textures is
    // known, as samplers are located after images in the texture descriptor
    // set.
    size_t texture_binding_count = translated_texture_bindings_.size();
    size_t sampler_binding_count = sampler_bindings_.size();
    for (size_t i = 0; i < sampler_binding_count; ++i) {
      builder_->addDecoration(sampler_bindings_[i].variable, spv::DecorationBinding,
                              int(texture_binding_count + i));
    }
  }

  // TODO(Triang3l): Avoid copy?
  std::vector<unsigned int> module_uints;
  builder_->dump(module_uints);

  std::vector<u8> module_bytes;
  module_bytes.reserve(sizeof(unsigned int) * module_uints.size());
  module_bytes.insert(module_bytes.cend(), reinterpret_cast<const u8*>(module_uints.data()),
                      reinterpret_cast<const u8*>(module_uints.data()) +
                          sizeof(unsigned int) * module_uints.size());
  return module_bytes;
}

void SPIRVShaderTranslator::PostTranslation() {
  Shader::Translation& translation = GetCurrentTranslation();
  if (!translation.IsValid()) {
    return;
  }
  SPIRVShader* spirv_shader = dynamic_cast<SPIRVShader*>(&translation.GetShader());
  if (spirv_shader &&
      !spirv_shader->bindings_setup_entered_.test_and_set(std::memory_order_relaxed)) {
    spirv_shader->spirv_texture_bindings_.clear();
    spirv_shader->spirv_texture_bindings_.reserve(translated_texture_bindings_.size());
    for (const TranslatedTextureBinding& translator_binding : translated_texture_bindings_) {
      SPIRVShader::TranslatedTextureBinding& shader_binding =
          spirv_shader->spirv_texture_bindings_.emplace_back();
      // For a stable hash.
      std::memset(&shader_binding, 0, sizeof(shader_binding));
      shader_binding.fetch_constant = translator_binding.fetch_constant;
      shader_binding.dimension = translator_binding.dimension;
      shader_binding.is_signed = translator_binding.is_signed;
      spirv_shader->used_texture_mask_ |= UINT32_C(1) << translator_binding.fetch_constant;
    }
    spirv_shader->sampler_bindings_.clear();
    spirv_shader->sampler_bindings_.reserve(sampler_bindings_.size());
    for (const SamplerBinding& translator_binding : sampler_bindings_) {
      SPIRVShader::SamplerBinding& shader_binding = spirv_shader->sampler_bindings_.emplace_back();
      shader_binding.fetch_constant = translator_binding.fetch_constant;
      shader_binding.mag_filter = translator_binding.mag_filter;
      shader_binding.min_filter = translator_binding.min_filter;
      shader_binding.mip_filter = translator_binding.mip_filter;
      shader_binding.aniso_filter = translator_binding.aniso_filter;
    }
    // Publish the bindings to draw-thread readers (GetGuestMesaSpirvShader)
    // after they are fully written, so a PS translated on a creation thread is
    // only consulted once its bindings are complete.
    spirv_shader->bindings_ready_.store(true, std::memory_order_release);
  } else if (spirv_shader) {
    // Wait for the translation still publishing the shader's bindings since
    // this one counts as done on return.
    while (!spirv_shader->bindings_ready()) {
      std::this_thread::yield();
    }
  }
}

void SPIRVShaderTranslator::ProcessLabel(u32 cf_index) {
  if (cf_index == 0) {
    // 0 already added in the beginning.
    return;
  }

  // Writes after a label may reach it by jumping back. Writes skipped by
  // jumping forward are already in main_interpolators_unmodified_.
  main_interpolators_unmodified_ &=
      ~GetCurrentShader().GetRegisterComponentsWrittenBeforeReentering(cf_index);

  REX_ASSERT(!(GetCurrentShader().GetLabelAddresses().empty()));

  // Close flow control within the previous switch case.
  CloseExecConditionals();

  spv::Function& function = builder_->getBuildPoint()->getParent();
  // Create the next switch case and fallthrough to it.
  spv::Block* new_case = new spv::Block(builder_->getUniqueId(), function);
  main_switch_op_->addImmediateOperand(cf_index);
  main_switch_op_->addIdOperand(new_case->getId());
  // Every switch case must have the OpSelectionMerge/OpSwitch block as a
  // predecessor.
  new_case->addPredecessor(main_switch_header_);
  // The previous block may have already been terminated if was exece.
  if (!builder_->getBuildPoint()->isTerminated()) {
    // Don't fall through directly into the next case block. An OpSwitch case
    // fall-through inside the main loop makes the NVIDIA shader compiler emit a
    // non-terminating loop. Instead re-enter the loop with this label as the
    // program counter, like an unconditional jump to it does.
    main_switch_next_pc_phi_operands_.push_back(builder_->makeIntConstant(int(cf_index)));
    main_switch_next_pc_phi_operands_.push_back(builder_->getBuildPoint()->getId());
    builder_->createBranch(main_loop_continue_);
  }
  function.addBlock(new_case);
  builder_->setBuildPoint(new_case);
}

void SPIRVShaderTranslator::ProcessExecInstructionBegin(const ParsedExecInstruction& instr) {
  UpdateExecConditionals(instr.type, instr.bool_constant_index, instr.condition);
}

void SPIRVShaderTranslator::ProcessExecInstructionEnd(const ParsedExecInstruction& instr) {
  if (instr.is_end) {
    // Break out of the main switch (if exists) and the main loop.
    CloseInstructionPredication();
    if (!builder_->getBuildPoint()->isTerminated()) {
      builder_->createBranch(GetCurrentShader().GetLabelAddresses().empty() ? main_loop_merge_
                                                                            : main_switch_merge_);
    }
  }
  UpdateExecConditionals(instr.type, instr.bool_constant_index, instr.condition);
}

void SPIRVShaderTranslator::ProcessLoopStartInstruction(const ParsedLoopStartInstruction& instr) {
  // loop il<idx>, L<idx> - loop with loop data il<idx>, end @ L<idx>

  // Loop control is outside execs - actually close the last exec.
  CloseExecConditionals();

  StartNewBlockIfTerminated();

  id_vector_temp_.clear();
  // Loop constants (member 1).
  id_vector_temp_.push_back(builder_->makeIntConstant(1));
  // 4-component vector.
  id_vector_temp_.push_back(builder_->makeIntConstant(int(instr.loop_constant_index >> 2)));
  // Scalar within the vector.
  id_vector_temp_.push_back(builder_->makeIntConstant(int(instr.loop_constant_index & 3)));
  // Count (unsigned) in bits 0:7 of the loop constant (struct member 1),
  // initial aL (unsigned) in 8:15.
  spv::Id loop_constant = builder_->createLoad(
      builder_->createAccessChain(spv::StorageClassUniform, uniform_bool_loop_constants_,
                                  id_vector_temp_),
      spv::NoPrecision);

  spv::Id const_int_8 = builder_->makeIntConstant(8);

  // Push the count to the loop count stack - move XYZ to YZW and set X to the
  // new iteration count (swizzling the way glslang does it for similar GLSL).
  spv::Id loop_count_stack_old = builder_->createLoad(var_main_loop_count_, spv::NoPrecision);
  spv::Id loop_count_new = builder_->createTriOp(spv::OpBitFieldUExtract, type_uint, loop_constant,
                                                 const_int_0_, const_int_8);
  id_vector_temp_.clear();
  id_vector_temp_.push_back(loop_count_new);
  for (unsigned int i = 0; i < 3; ++i) {
    id_vector_temp_.push_back(builder_->createCompositeExtract(loop_count_stack_old, type_uint, i));
  }
  builder_->createStore(builder_->createCompositeConstruct(type_uint4, id_vector_temp_),
                        var_main_loop_count_);

  // Push aL - keep the same value as in the previous loop if repeating, or the
  // new one otherwise.
  spv::Id address_relative_stack_old =
      builder_->createLoad(var_main_loop_address_, spv::NoPrecision);
  id_vector_temp_.clear();
  if (instr.is_repeat) {
    id_vector_temp_.emplace_back();
  } else {
    id_vector_temp_.push_back(
        builder_->createUnaryOp(spv::OpBitcast, type_int,
                                builder_->createTriOp(spv::OpBitFieldUExtract, type_uint,
                                                      loop_constant, const_int_8, const_int_8)));
  }
  for (unsigned int i = 0; i < 3; ++i) {
    id_vector_temp_.push_back(
        builder_->createCompositeExtract(address_relative_stack_old, type_int, i));
  }
  if (instr.is_repeat) {
    id_vector_temp_[0] = id_vector_temp_[1];
  }
  builder_->createStore(builder_->createCompositeConstruct(type_int4, id_vector_temp_),
                        var_main_loop_address_);

  // Break (jump to the skip label) if the loop counter is 0 (since the
  // condition is checked in the end).
  spv::Block& head_block = *builder_->getBuildPoint();
  spv::Id loop_count_zero =
      builder_->createBinOp(spv::OpIEqual, type_bool, loop_count_new, const_uint_0_);
  spv::Block& skip_block = builder_->makeNewBlock();
  spv::Block& body_block = builder_->makeNewBlock();
  builder_->createSelectionMerge(&body_block, spv::SelectionControlMaskNone);
  {
    std::unique_ptr<spv::Instruction> branch_conditional_op =
        std::make_unique<spv::Instruction>(spv::OpBranchConditional);
    branch_conditional_op->addIdOperand(loop_count_zero);
    branch_conditional_op->addIdOperand(skip_block.getId());
    branch_conditional_op->addIdOperand(body_block.getId());
    // More likely to enter than to skip.
    branch_conditional_op->addImmediateOperand(1);
    branch_conditional_op->addImmediateOperand(2);
    head_block.addInstruction(std::move(branch_conditional_op));
  }
  skip_block.addPredecessor(&head_block);
  body_block.addPredecessor(&head_block);
  builder_->setBuildPoint(&skip_block);
  main_switch_next_pc_phi_operands_.push_back(
      builder_->makeIntConstant(int(instr.loop_skip_address)));
  main_switch_next_pc_phi_operands_.push_back(builder_->getBuildPoint()->getId());
  builder_->createBranch(main_loop_continue_);
  builder_->setBuildPoint(&body_block);
}

void SPIRVShaderTranslator::ProcessLoopEndInstruction(const ParsedLoopEndInstruction& instr) {
  // endloop il<idx>, L<idx> - end loop w/ data il<idx>, head @ L<idx>

  // Loop control is outside execs - actually close the last exec.
  CloseExecConditionals();

  StartNewBlockIfTerminated();

  // Subtract 1 from the loop counter (will store later).
  spv::Id loop_count_stack_old = builder_->createLoad(var_main_loop_count_, spv::NoPrecision);
  spv::Id loop_count = builder_->createBinOp(
      spv::OpISub, type_uint, builder_->createCompositeExtract(loop_count_stack_old, type_uint, 0),
      builder_->makeUintConstant(1));
  spv::Id address_relative_stack_old =
      builder_->createLoad(var_main_loop_address_, spv::NoPrecision);

  // Predicated break works like break if (loop_count == 0 || [!]p0).
  // Three options, due to logical operations usage (so OpLogicalNot is not
  // required):
  // - Continue if (loop_count != 0).
  // - Continue if (loop_count != 0 && p0), if breaking if !p0.
  // - Break if (loop_count == 0 || p0), if breaking if p0.
  bool break_is_true = instr.is_predicated_break && instr.predicate_condition;
  spv::Id condition = builder_->createBinOp(break_is_true ? spv::OpIEqual : spv::OpINotEqual,
                                            type_bool, loop_count, const_uint_0_);
  if (instr.is_predicated_break) {
    condition = builder_->createBinOp(
        instr.predicate_condition ? spv::OpLogicalOr : spv::OpLogicalAnd, type_bool, condition,
        builder_->createLoad(var_main_predicate_, spv::NoPrecision));
  }

  spv::Block& body_block = *builder_->getBuildPoint();
  spv::Block& continue_block = builder_->makeNewBlock();
  spv::Block& break_block = builder_->makeNewBlock();
  builder_->createSelectionMerge(&break_block, spv::SelectionControlMaskNone);
  {
    std::unique_ptr<spv::Instruction> branch_conditional_op =
        std::make_unique<spv::Instruction>(spv::OpBranchConditional);
    branch_conditional_op->addIdOperand(condition);
    // More likely to continue than to break.
    if (break_is_true) {
      branch_conditional_op->addIdOperand(break_block.getId());
      branch_conditional_op->addIdOperand(continue_block.getId());
      branch_conditional_op->addImmediateOperand(1);
      branch_conditional_op->addImmediateOperand(2);
    } else {
      branch_conditional_op->addIdOperand(continue_block.getId());
      branch_conditional_op->addIdOperand(break_block.getId());
      branch_conditional_op->addImmediateOperand(2);
      branch_conditional_op->addImmediateOperand(1);
    }
    body_block.addInstruction(std::move(branch_conditional_op));
  }
  continue_block.addPredecessor(&body_block);
  break_block.addPredecessor(&body_block);

  // Continue case.
  builder_->setBuildPoint(&continue_block);
  // Store the loop count with 1 subtracted.
  builder_->createStore(
      builder_->createCompositeInsert(loop_count, loop_count_stack_old, type_uint4, 0),
      var_main_loop_count_);
  // Extract the value to add to aL (signed, in bits 16:23 of the loop
  // constant).
  id_vector_temp_.clear();
  // Loop constants (member 1).
  id_vector_temp_.push_back(builder_->makeIntConstant(1));
  // 4-component vector.
  id_vector_temp_.push_back(builder_->makeIntConstant(int(instr.loop_constant_index >> 2)));
  // Scalar within the vector.
  id_vector_temp_.push_back(builder_->makeIntConstant(int(instr.loop_constant_index & 3)));
  spv::Id loop_constant = builder_->createLoad(
      builder_->createAccessChain(spv::StorageClassUniform, uniform_bool_loop_constants_,
                                  id_vector_temp_),
      spv::NoPrecision);
  spv::Id address_relative_old =
      builder_->createCompositeExtract(address_relative_stack_old, type_int, 0);
  builder_->createStore(
      builder_->createCompositeInsert(
          builder_->createBinOp(
              spv::OpIAdd, type_int, address_relative_old,
              builder_->createTriOp(
                  spv::OpBitFieldSExtract, type_int,
                  builder_->createUnaryOp(spv::OpBitcast, type_int, loop_constant),
                  builder_->makeIntConstant(16), builder_->makeIntConstant(8))),
          address_relative_stack_old, type_int4, 0),
      var_main_loop_address_);
  // Jump back to the beginning of the loop body.
  main_switch_next_pc_phi_operands_.push_back(
      builder_->makeIntConstant(int(instr.loop_body_address)));
  main_switch_next_pc_phi_operands_.push_back(builder_->getBuildPoint()->getId());
  builder_->createBranch(main_loop_continue_);

  // Break case.
  builder_->setBuildPoint(&break_block);
  // Pop the current loop off the loop counter and the relative address stacks -
  // move YZW to XYZ and set W to 0.
  id_vector_temp_.clear();
  for (unsigned int i = 1; i < 4; ++i) {
    id_vector_temp_.push_back(builder_->createCompositeExtract(loop_count_stack_old, type_uint, i));
  }
  id_vector_temp_.push_back(const_uint_0_);
  builder_->createStore(builder_->createCompositeConstruct(type_uint4, id_vector_temp_),
                        var_main_loop_count_);
  id_vector_temp_.clear();
  for (unsigned int i = 1; i < 4; ++i) {
    id_vector_temp_.push_back(
        builder_->createCompositeExtract(address_relative_stack_old, type_int, i));
  }
  id_vector_temp_.push_back(const_int_0_);
  builder_->createStore(builder_->createCompositeConstruct(type_int4, id_vector_temp_),
                        var_main_loop_address_);
  // Now going to fall through to the next control flow instruction.
}

void SPIRVShaderTranslator::ProcessJumpInstruction(const ParsedJumpInstruction& instr) {
  // Treat like exec, merge with execs if possible, since it's an if too.
  ParsedExecInstruction::Type type;
  if (instr.type == ParsedJumpInstruction::Type::kConditional) {
    type = ParsedExecInstruction::Type::kConditional;
  } else if (instr.type == ParsedJumpInstruction::Type::kPredicated) {
    type = ParsedExecInstruction::Type::kPredicated;
  } else {
    type = ParsedExecInstruction::Type::kUnconditional;
  }
  UpdateExecConditionals(type, instr.bool_constant_index, instr.condition);

  // UpdateExecConditionals may not necessarily close the instruction-level
  // predicate check (it's not necessary if the execs are merged), but here the
  // instruction itself is on the control flow level, so the predicate check is
  // on the control flow level too.
  CloseInstructionPredication();

  if (builder_->getBuildPoint()->isTerminated()) {
    // Unreachable for some reason.
    return;
  }
  main_switch_next_pc_phi_operands_.push_back(builder_->makeIntConstant(int(instr.target_address)));
  main_switch_next_pc_phi_operands_.push_back(builder_->getBuildPoint()->getId());
  builder_->createBranch(main_loop_continue_);
}

void SPIRVShaderTranslator::ProcessAllocInstruction(const ParsedAllocInstruction& instr,
                                                    u8 export_em) {
  bool start_memexport =
      instr.type == xenos::ucode::AllocType::kMemory && GetCurrentShader().GetMemExportEMWritten();
  if (export_em || start_memexport) {
    CloseExecConditionals();
  }

  if (export_em) {
    ExportToMemory(export_em);
    // Reset which eM# elements have been written.
    builder_->createStore(const_uint_0_, var_main_memexport_data_written_);
    // Break dependencies from the previous memexport.
    u8 export_em_remaining = export_em;
    u32 em_index;
    while (rex::bit_scan_forward(export_em_remaining, &em_index)) {
      export_em_remaining &= ~(u8(1) << em_index);
      builder_->createStore(const_float4_0, var_main_memexport_data_[em_index]);
    }
  }

  if (start_memexport) {
    // Initialize eA to an invalid address.
    builder_->createStore(const_float4_0, var_main_memexport_address_);
  }
}

spv::Id SPIRVShaderTranslator::SPIRVSmearScalarResultOrConstant(spv::Id scalar,
                                                                spv::Id vector_type) {
  bool is_constant = builder_->isConstant(scalar);
  bool is_spec_constant = builder_->isSpecConstant(scalar);
  if (!is_constant && !is_spec_constant) {
    return builder_->smearScalar(spv::NoPrecision, scalar, vector_type);
  }
  REX_ASSERT(builder_->getTypeClass(builder_->getTypeId(scalar)) ==
             builder_->getTypeClass(builder_->getScalarTypeId(vector_type)));
  if (!builder_->isVectorType(vector_type)) {
    REX_ASSERT(builder_->isScalarType(vector_type));
    return scalar;
  }
  int num_components = builder_->getNumTypeComponents(vector_type);
  id_vector_inner_temp_.clear();
  for (int i = 0; i < num_components; ++i) {
    id_vector_inner_temp_.push_back(scalar);
  }
  return builder_->makeCompositeConstant(vector_type, id_vector_inner_temp_, is_spec_constant);
}

u32 SPIRVShaderTranslator::GetPsParamGenInterpolator() const {
  REX_ASSERT(IsPixelShader());
  Modification modification = GetSPIRVShaderModification();
  // param_gen_interpolator is already 4 bits, no need for an interpolator count
  // safety check.
  return (modification.pixel.param_gen_enable &&
          modification.pixel.param_gen_interpolator < GetRegisterCount())
             ? modification.pixel.param_gen_interpolator
             : UINT32_MAX;
}

void SPIRVShaderTranslator::StartNewBlockIfTerminated() {
  if (!builder_->getBuildPoint()->isTerminated()) {
    return;
  }
  spv::Block& new_block = builder_->makeNewBlock();
  new_block.setUnreachable();
  builder_->setBuildPoint(&new_block);
}

void SPIRVShaderTranslator::ResetUcodeInvocationStateInMain() {
  if (is_depth_only_fragment_shader_) {
    return;
  }

  builder_->createStore(builder_->makeBoolConstant(false), var_main_predicate_);
  builder_->createStore(const_uint4_0_, var_main_loop_count_);
  builder_->createStore(const_int_0_, var_main_address_register_);
  builder_->createStore(const_int4_0_, var_main_loop_address_);
  builder_->createStore(const_float_0, var_main_previous_scalar_);
  builder_->createStore(const_int_0_, var_main_vfetch_address_);
  builder_->createStore(const_int_0_, var_main_vfetch_bound_);
  builder_->createStore(const_float_0, var_main_tfetch_lod_);
  builder_->createStore(const_float3_0, var_main_tfetch_gradients_h_);
  builder_->createStore(const_float3_0, var_main_tfetch_gradients_v_);

  if (var_main_memexport_address_ != spv::NoResult) {
    builder_->createStore(const_float4_0, var_main_memexport_address_);
  }
  if (var_main_memexport_data_written_ != spv::NoResult) {
    builder_->createStore(const_uint_0_, var_main_memexport_data_written_);
  }
  for (spv::Id& memexport_data : var_main_memexport_data_) {
    if (memexport_data != spv::NoResult) {
      builder_->createStore(const_float4_0, memexport_data);
    }
  }
}

void SPIRVShaderTranslator::ResetVertexShaderInvocationStateInMain() {
  if (var_main_point_size_edge_flag_kill_vertex_ != spv::NoResult) {
    id_vector_temp_.clear();
    // Set the point size to a negative value to tell the point sprite expansion
    // that it should use the default point size if the vertex shader does not
    // override it.
    id_vector_temp_.push_back(builder_->makeFloatConstant(-1.0f));
    // The edge flag is ignored.
    id_vector_temp_.push_back(const_float_0);
    // Don't kill by default (zero bits 0:30).
    id_vector_temp_.push_back(const_float_0);
    builder_->createStore(builder_->makeCompositeConstant(type_float3, id_vector_temp_),
                          var_main_point_size_edge_flag_kill_vertex_);
  }

  // Zero general-purpose registers to prevent crashes when the game references
  // them after only initializing them conditionally.
  for (u32 i = 0; i < GetRegisterCount(); ++i) {
    id_vector_temp_.clear();
    id_vector_temp_.push_back(builder_->makeIntConstant(int(i)));
    builder_->createStore(
        const_float4_0, builder_->createAccessChain(spv::StorageClassFunction, var_main_registers_,
                                                    id_vector_temp_));
  }

  // Zero the interpolators.
  u32 interpolators_remaining = GetModificationInterpolatorMask();
  u32 interpolator_index;
  while (rex::bit_scan_forward(interpolators_remaining, &interpolator_index)) {
    interpolators_remaining &= ~(UINT32_C(1) << interpolator_index);
    builder_->createStore(const_float4_0, input_output_interpolators_[interpolator_index]);
  }
}

void SPIRVShaderTranslator::WriteVertexIndexToRegister0(spv::Id vertex_index) {
  if (!GetRegisterCount()) {
    return;
  }
  id_vector_temp_.clear();
  id_vector_temp_.push_back(const_int_0_);
  id_vector_temp_.push_back(const_int_0_);
  builder_->createStore(
      builder_->createUnaryOp(spv::OpConvertSToF, type_float, vertex_index),
      builder_->createAccessChain(spv::StorageClassFunction, var_main_registers_, id_vector_temp_));
}

void SPIRVShaderTranslator::StartVertexOrTessEvalShaderBeforeMain() {
  // Create the inputs.
  if (IsSpirvTessEvalShader()) {
    // Per-control-point index input from the hull shader, mirroring the control
    // point input read by the Direct3D 12 domain shader. The hull shader has
    // already applied the endian swap, the vertex index offset, the low 24-bit
    // wrap and the min/max clamp, so this is the index the guest expects rather
    // than the raw gl_PrimitiveID. The array size matches the hull shader's
    // output control point count for the domain type.
    u32 control_point_count = 1;
    switch (GetSPIRVShaderModification().vertex.host_vertex_shader_type) {
      case Shader::HostVertexShaderType::kTriangleDomainCPIndexed:
        control_point_count = 3;
        break;
      case Shader::HostVertexShaderType::kQuadDomainCPIndexed:
        control_point_count = 4;
        break;
      default:
        // Patch-indexed (and line) domains output a single control point.
        control_point_count = 1;
        break;
    }
    input_control_point_index_ = builder_->createVariable(
        spv::NoPrecision, spv::StorageClassInput,
        builder_->makeArrayType(type_float, builder_->makeUintConstant(control_point_count), 0),
        "xe_in_control_point_index");
    builder_->addDecoration(input_control_point_index_, spv::DecorationLocation, 0);
    main_interface_.push_back(input_control_point_index_);

    // Tessellation coordinates (barycentric coordinates for the tessellated
    // vertex within the patch).
    input_tess_coord_ = builder_->createVariable(spv::NoPrecision, spv::StorageClassInput,
                                                 type_float3, "gl_TessCoord");
    builder_->addDecoration(input_tess_coord_, spv::DecorationBuiltIn,
                            static_cast<int>(spv::BuiltIn::TessCoord));
    main_interface_.push_back(input_tess_coord_);
  } else {
    input_vertex_index_ = builder_->createVariable(spv::NoPrecision, spv::StorageClassInput,
                                                   type_int, "gl_VertexIndex");
    builder_->addDecoration(input_vertex_index_, spv::DecorationBuiltIn,
                            static_cast<int>(spv::BuiltIn::VertexIndex));
    main_interface_.push_back(input_vertex_index_);
  }

  u32 output_location = 0;

  // Create the interpolator outputs.
  {
    u32 interpolators_remaining = GetModificationInterpolatorMask();
    u32 interpolator_index;
    while (rex::bit_scan_forward(interpolators_remaining, &interpolator_index)) {
      interpolators_remaining &= ~(UINT32_C(1) << interpolator_index);
      spv::Id interpolator = builder_->createVariable(
          spv::NoPrecision, spv::StorageClassOutput, type_float4,
          std::format("xe_out_interpolator_{}", interpolator_index).c_str());
      input_output_interpolators_[interpolator_index] = interpolator;
      builder_->addDecoration(interpolator, spv::DecorationLocation, int(output_location));
      builder_->addDecoration(interpolator, spv::DecorationInvariant);
      main_interface_.push_back(interpolator);
      ++output_location;
    }
  }

  Modification shader_modification = GetSPIRVShaderModification();

  if (shader_modification.vertex.output_point_parameters) {
    if (shader_modification.vertex.host_vertex_shader_type ==
        Shader::HostVertexShaderType::kPointListAsTriangleStrip) {
      // Create the point coordinates output.
      output_point_coordinates_ = builder_->createVariable(
          spv::NoPrecision, spv::StorageClassOutput, type_float2, "xe_out_point_coordinates");
      builder_->addDecoration(output_point_coordinates_, spv::DecorationLocation,
                              int(output_location));
      builder_->addDecoration(output_point_coordinates_, spv::DecorationInvariant);
      main_interface_.push_back(output_point_coordinates_);
      ++output_location;
    } else {
      // Create the point size output. Not using gl_PointSize from gl_PerVertex
      // not to rely on the shaderTessellationAndGeometryPointSize feature, and
      // also because the value written to gl_PointSize must be greater than
      // zero.
      output_point_size_ = builder_->createVariable(spv::NoPrecision, spv::StorageClassOutput,
                                                    type_float, "xe_out_point_size");
      builder_->addDecoration(output_point_size_, spv::DecorationLocation, int(output_location));
      builder_->addDecoration(output_point_size_, spv::DecorationInvariant);
      main_interface_.push_back(output_point_size_);
      ++output_location;
    }
  }

  // Create the gl_PerVertex output for used system outputs.
  std::vector<spv::Id> struct_per_vertex_members;
  struct_per_vertex_members.reserve(kOutputPerVertexMemberCount);
  struct_per_vertex_members.push_back(type_float4);

  // Only allocate the ClipDistance and CullDistance arrays that are written.
  u32 user_clip_plane_count = shader_modification.vertex.user_clip_plane_count;
  u32 clip_distance_count = 0;
  u32 cull_distance_count = 0;
  if (shader_modification.vertex.user_clip_plane_cull) {
    cull_distance_count = user_clip_plane_count;
  } else {
    clip_distance_count = user_clip_plane_count;
  }
  // Vertex kill with the "and" operator writes a dedicated cull distance after
  // the user clip plane cull distances.
  if (shader_modification.vertex.vertex_kill_and) {
    ++cull_distance_count;
  }
  if (shader_modification.vertex.discard_band_cull_distances) {
    cull_distance_count += 4;
  }
  if (shader_modification.vertex.z_clip_distances) {
    clip_distance_count += 2;
  }
  if (shader_modification.vertex.guard_band_clip_distances) {
    clip_distance_count += 4;
  }
  output_per_vertex_clip_distance_member_index_ = 0;
  output_per_vertex_cull_distance_member_index_ = 0;
  if (clip_distance_count > 0) {
    builder_->addCapability(spv::CapabilityClipDistance);
    output_per_vertex_clip_distance_member_index_ =
        static_cast<unsigned int>(struct_per_vertex_members.size());
    struct_per_vertex_members.push_back(
        builder_->makeArrayType(type_float, builder_->makeUintConstant(clip_distance_count), 0));
  }
  if (cull_distance_count > 0) {
    builder_->addCapability(spv::CapabilityCullDistance);
    output_per_vertex_cull_distance_member_index_ =
        static_cast<unsigned int>(struct_per_vertex_members.size());
    struct_per_vertex_members.push_back(
        builder_->makeArrayType(type_float, builder_->makeUintConstant(cull_distance_count), 0));
  }

  spv::Id type_struct_per_vertex =
      builder_->makeStructType(struct_per_vertex_members, "gl_PerVertex");
  builder_->addMemberName(type_struct_per_vertex, kOutputPerVertexMemberPosition, "gl_Position");
  builder_->addMemberDecoration(type_struct_per_vertex, kOutputPerVertexMemberPosition,
                                spv::DecorationBuiltIn, static_cast<int>(spv::BuiltIn::Position));

  // Decorate clip/cull arrays only if allocated.
  if (clip_distance_count > 0) {
    builder_->addMemberName(type_struct_per_vertex, output_per_vertex_clip_distance_member_index_,
                            "gl_ClipDistance");
    builder_->addMemberDecoration(
        type_struct_per_vertex, output_per_vertex_clip_distance_member_index_,
        spv::DecorationBuiltIn, static_cast<int>(spv::BuiltIn::ClipDistance));
  }
  if (cull_distance_count > 0) {
    builder_->addMemberName(type_struct_per_vertex, output_per_vertex_cull_distance_member_index_,
                            "gl_CullDistance");
    builder_->addMemberDecoration(
        type_struct_per_vertex, output_per_vertex_cull_distance_member_index_,
        spv::DecorationBuiltIn, static_cast<int>(spv::BuiltIn::CullDistance));
  }

  builder_->addDecoration(type_struct_per_vertex, spv::DecorationBlock);
  output_per_vertex_ = builder_->createVariable(spv::NoPrecision, spv::StorageClassOutput,
                                                type_struct_per_vertex, "");
  builder_->addDecoration(output_per_vertex_, spv::DecorationInvariant);
  main_interface_.push_back(output_per_vertex_);
}

void SPIRVShaderTranslator::StartVertexOrTessEvalShaderInMain() {
  Modification shader_modification = GetSPIRVShaderModification();
  main_vertex_rect_list_as_triangle_strip_ = IsSpirvRectListAsTriangleStrip();

  // The edge flag isn't used for any purpose by the translator.
  if (GetCurrentShader().GetWritesPointSizeEdgeFlagKillVertex() & 0b101) {
    id_vector_temp_.clear();
    // Set the point size to a negative value to tell the point sprite expansion
    // that it should use the default point size if the vertex shader does not
    // override it.
    id_vector_temp_.push_back(builder_->makeFloatConstant(-1.0f));
    // The edge flag is ignored.
    id_vector_temp_.push_back(const_float_0);
    // Don't kill by default (zero bits 0:30).
    id_vector_temp_.push_back(const_float_0);
    var_main_point_size_edge_flag_kill_vertex_ =
        builder_->createVariable(spv::NoPrecision, spv::StorageClassFunction, type_float3,
                                 "xe_var_point_size_edge_flag_kill_vertex",
                                 builder_->makeCompositeConstant(type_float3, id_vector_temp_));
  }

  if (!main_vertex_rect_list_as_triangle_strip_) {
    ResetVertexShaderInvocationStateInMain();
  }

  // Check if memory export should be allowed for this host vertex of the guest
  // primitive to make sure export is done only once for each guest vertex.
  if (IsMemoryExportUsed()) {
    spv::Id memexport_allowed_for_host_vertex_of_guest_primitive = spv::NoResult;
    if (main_vertex_rect_list_as_triangle_strip_) {
      // Run memory export for all 3 guest rectangle vertices only in one host
      // invocation (when emitting strip vertex 0).
      memexport_allowed_for_host_vertex_of_guest_primitive = builder_->createBinOp(
          spv::OpIEqual, type_bool,
          builder_->createBinOp(
              spv::OpBitwiseAnd, type_uint,
              builder_->createUnaryOp(spv::OpBitcast, type_uint,
                                      builder_->createLoad(input_vertex_index_, spv::NoPrecision)),
              builder_->makeUintConstant(3)),
          const_uint_0_);
    } else if (shader_modification.vertex.host_vertex_shader_type ==
               Shader::HostVertexShaderType::kPointListAsTriangleStrip) {
      // Only for one host vertex for the point.
      memexport_allowed_for_host_vertex_of_guest_primitive = builder_->createBinOp(
          spv::OpIEqual, type_bool,
          builder_->createBinOp(
              spv::OpBitwiseAnd, type_uint,
              builder_->createUnaryOp(spv::OpBitcast, type_uint,
                                      builder_->createLoad(input_vertex_index_, spv::NoPrecision)),
              builder_->makeUintConstant(3)),
          const_uint_0_);
    }

    if (memexport_allowed_for_host_vertex_of_guest_primitive != spv::NoResult) {
      main_memexport_allowed_ =
          main_memexport_allowed_ != spv::NoResult
              ? builder_->createBinOp(spv::OpLogicalAnd, type_bool, main_memexport_allowed_,
                                      memexport_allowed_for_host_vertex_of_guest_primitive)
              : memexport_allowed_for_host_vertex_of_guest_primitive;
    }
  }

  if (main_vertex_rect_list_as_triangle_strip_) {
    // Expanded strip vertex index in [0, 3].
    spv::Id host_vertex_index = builder_->createUnaryOp(
        spv::OpBitcast, type_uint, builder_->createLoad(input_vertex_index_, spv::NoPrecision));
    var_main_rect_list_strip_vertex_ =
        builder_->createVariable(spv::NoPrecision, spv::StorageClassFunction, type_uint,
                                 "xe_var_rect_strip_vertex", const_uint_0_);
    builder_->createStore(builder_->createBinOp(spv::OpBitwiseAnd, type_uint, host_vertex_index,
                                                builder_->makeUintConstant(3)),
                          var_main_rect_list_strip_vertex_);

    spv::Id type_int_array_3 = builder_->makeArrayType(type_int, builder_->makeUintConstant(3), -1);
    var_main_rect_list_guest_vertex_indices_ =
        builder_->createVariable(spv::NoPrecision, spv::StorageClassFunction, type_int_array_3,
                                 "xe_var_rect_guest_vertex_indices");

    spv::Id type_float4_array_3 =
        builder_->makeArrayType(type_float4, builder_->makeUintConstant(3), -1);
    var_main_rect_list_guest_positions_ =
        builder_->createVariable(spv::NoPrecision, spv::StorageClassFunction, type_float4_array_3,
                                 "xe_var_rect_guest_positions");
    u32 interpolators_remaining = GetModificationInterpolatorMask();
    u32 interpolator_index;
    while (rex::bit_scan_forward(interpolators_remaining, &interpolator_index)) {
      interpolators_remaining &= ~(UINT32_C(1) << interpolator_index);
      var_main_rect_list_guest_interpolators_[interpolator_index] = builder_->createVariable(
          spv::NoPrecision, spv::StorageClassFunction, type_float4_array_3,
          std::format("xe_var_rect_guest_interpolators_{}", interpolator_index).c_str());
    }

    // Load the 3 guest rectangle vertex indices. For DMA draws, indices are
    // fetched from guest memory and endian-swapped, same as in the point list
    // fallback path.
    spv::Id rect_index = builder_->createBinOp(spv::OpShiftRightLogical, type_uint,
                                               host_vertex_index, builder_->makeUintConstant(2));
    spv::Id rect_vertex_base =
        builder_->createBinOp(spv::OpIMul, type_uint, rect_index, builder_->makeUintConstant(3));
    spv::Id const_uint_2 = builder_->makeUintConstant(2);

    spv::Id load_vertex_index = builder_->createBinOp(
        spv::OpINotEqual, type_bool,
        builder_->createBinOp(spv::OpBitwiseAnd, type_uint, main_system_constant_flags_,
                              builder_->makeUintConstant(static_cast<unsigned int>(
                                  kSysFlagComputeOrPrimitiveVertexIndexLoad))),
        const_uint_0_);
    spv::Id vertex_index_is_32bit = builder_->createBinOp(
        spv::OpINotEqual, type_bool,
        builder_->createBinOp(spv::OpBitwiseAnd, type_uint, main_system_constant_flags_,
                              builder_->makeUintConstant(static_cast<unsigned int>(
                                  kSysFlagComputeOrPrimitiveVertexIndexLoad32Bit))),
        const_uint_0_);

    id_vector_temp_.clear();
    id_vector_temp_.push_back(builder_->makeIntConstant(kSystemConstantVertexIndexLoadAddress));
    spv::Id vertex_index_load_address_base = builder_->createLoad(
        builder_->createAccessChain(spv::StorageClassUniform, uniform_system_constants_,
                                    id_vector_temp_),
        spv::NoPrecision);
    id_vector_temp_.clear();
    id_vector_temp_.push_back(builder_->makeIntConstant(kSystemConstantVertexIndexCount));
    spv::Id vertex_index_count = builder_->createLoad(
        builder_->createAccessChain(spv::StorageClassUniform, uniform_system_constants_,
                                    id_vector_temp_),
        spv::NoPrecision);
    id_vector_temp_.clear();
    id_vector_temp_.push_back(builder_->makeIntConstant(kSystemConstantVertexIndexEndian));
    spv::Id vertex_index_endian = builder_->createLoad(
        builder_->createAccessChain(spv::StorageClassUniform, uniform_system_constants_,
                                    id_vector_temp_),
        spv::NoPrecision);
    id_vector_temp_.clear();
    id_vector_temp_.push_back(builder_->makeIntConstant(kSystemConstantVertexBaseIndex));
    spv::Id vertex_base_index = builder_->createLoad(
        builder_->createAccessChain(spv::StorageClassUniform, uniform_system_constants_,
                                    id_vector_temp_),
        spv::NoPrecision);

    for (u32 i = 0; i < 3; ++i) {
      spv::Id vertex_index = builder_->createBinOp(spv::OpIAdd, type_uint, rect_vertex_base,
                                                   builder_->makeUintConstant(i));
      spv::Id vertex_index_in_bounds =
          builder_->createBinOp(spv::OpULessThan, type_bool, vertex_index, vertex_index_count);
      spv::Id load_vertex_index_safe = builder_->createBinOp(
          spv::OpLogicalAnd, type_bool, load_vertex_index, vertex_index_in_bounds);

      SPIRVBuilder::IfBuilder load_vertex_index_if(load_vertex_index_safe,
                                                   spv::SelectionControlDontFlattenMask, *builder_);
      spv::Id loaded_vertex_index = spv::NoResult;
      {
        spv::Id vertex_index_address = builder_->createBinOp(
            spv::OpIAdd, type_uint, vertex_index_load_address_base,
            builder_->createBinOp(
                spv::OpShiftLeftLogical, type_uint, vertex_index,
                builder_->createTriOp(spv::OpSelect, type_uint, vertex_index_is_32bit, const_uint_2,
                                      builder_->makeUintConstant(1))));
        loaded_vertex_index = LoadUint32FromSharedMemory(
            builder_->createUnaryOp(spv::OpBitcast, type_int,
                                    builder_->createBinOp(spv::OpShiftRightLogical, type_uint,
                                                          vertex_index_address, const_uint_2)));
        loaded_vertex_index = builder_->createTriOp(
            spv::OpSelect, type_uint, vertex_index_is_32bit, loaded_vertex_index,
            builder_->createTriOp(
                spv::OpBitFieldUExtract, type_uint, loaded_vertex_index,
                builder_->createBinOp(spv::OpShiftLeftLogical, type_uint,
                                      builder_->createBinOp(spv::OpBitwiseAnd, type_uint,
                                                            vertex_index_address, const_uint_2),
                                      builder_->makeUintConstant(4 - 1)),
                builder_->makeUintConstant(16)));
        loaded_vertex_index = EndianSwap32Uint(loaded_vertex_index, vertex_index_endian);
      }
      load_vertex_index_if.MakeEndIf();
      vertex_index = load_vertex_index_if.CreateMergePhi(loaded_vertex_index, vertex_index);
      vertex_index = builder_->createTriOp(spv::OpSelect, type_uint, vertex_index_in_bounds,
                                           vertex_index, const_uint_0_);

      spv::Id guest_vertex_index = builder_->createBinOp(
          spv::OpIAdd, type_int, builder_->createUnaryOp(spv::OpBitcast, type_int, vertex_index),
          vertex_base_index);
      id_vector_temp_.clear();
      id_vector_temp_.push_back(builder_->makeIntConstant(i));
      builder_->createStore(
          guest_vertex_index,
          builder_->createAccessChain(spv::StorageClassFunction,
                                      var_main_rect_list_guest_vertex_indices_, id_vector_temp_));
    }
  }

  // Load the vertex index or the tessellation parameters.
  if (GetRegisterCount()) {
    if (IsSpirvTessEvalShader()) {
      // Tessellation evaluation shader (domain shader).
      // Copy barycentric coordinates (gl_TessCoord) to r0 with appropriate
      // swizzle based on the domain type.
      Shader::HostVertexShaderType host_type = shader_modification.vertex.host_vertex_shader_type;

      spv::Id tess_coord = builder_->createLoad(input_tess_coord_, spv::NoPrecision);

      switch (host_type) {
        case Shader::HostVertexShaderType::kTriangleDomainCPIndexed:
        case Shader::HostVertexShaderType::kTriangleDomainPatchIndexed: {
          // Triangle domain requires at least 2 registers (r0 for barycentric,
          // r1 for control point indices or patch index).
          REX_ASSERT(GetRegisterCount() >= 2);
          // Triangle domain: gl_TessCoord.xyz -> r0.zyx
          // ZYX swizzle according to 415607E1 and 4D5307F2.
          uint_vector_temp_.clear();
          uint_vector_temp_.push_back(2);  // z -> r0.x
          uint_vector_temp_.push_back(1);  // y -> r0.y
          uint_vector_temp_.push_back(0);  // x -> r0.z
          spv::Id tess_coord_zyx = builder_->createRvalueSwizzle(spv::NoPrecision, type_float3,
                                                                 tess_coord, uint_vector_temp_);
          // Store to r0.xyz
          id_vector_temp_.clear();
          id_vector_temp_.push_back(const_int_0_);
          spv::Id r0_ptr = builder_->createAccessChain(spv::StorageClassFunction,
                                                       var_main_registers_, id_vector_temp_);
          // Build float4 from swizzled xyz and w=1.0
          id_vector_temp_.clear();
          id_vector_temp_.push_back(
              builder_->createCompositeExtract(tess_coord_zyx, type_float, 0));
          id_vector_temp_.push_back(
              builder_->createCompositeExtract(tess_coord_zyx, type_float, 1));
          id_vector_temp_.push_back(
              builder_->createCompositeExtract(tess_coord_zyx, type_float, 2));
          id_vector_temp_.push_back(const_float_1);
          builder_->createStore(builder_->createCompositeConstruct(type_float4, id_vector_temp_),
                                r0_ptr);
          break;
        }
        case Shader::HostVertexShaderType::kQuadDomainCPIndexed: {
          // Quad domain requires at least 2 registers (r0 for the domain
          // location and the first control point index, r1 for the other
          // three).
          REX_ASSERT(GetRegisterCount() >= 2);
          // Quad domain CP-indexed, matching the Direct3D 12 domain shader:
          // r0.xy = domain location, r0.z = control point index 0,
          // r1.xyz = control point indices 1, 2, 3 (already endian swapped and
          // converted to float by the host vertex and hull shaders).
          spv::Id tess_coord_x = builder_->createCompositeExtract(tess_coord, type_float, 0);
          spv::Id tess_coord_y = builder_->createCompositeExtract(tess_coord, type_float, 1);
          // Load control point index 0.
          id_vector_temp_.clear();
          id_vector_temp_.push_back(const_int_0_);
          spv::Id control_point_index_0 = builder_->createLoad(
              builder_->createAccessChain(spv::StorageClassInput, input_control_point_index_,
                                          id_vector_temp_),
              spv::NoPrecision);
          // Store r0 = (domain.x, domain.y, control point index 0, 0).
          id_vector_temp_.clear();
          id_vector_temp_.push_back(const_int_0_);
          spv::Id r0_ptr = builder_->createAccessChain(spv::StorageClassFunction,
                                                       var_main_registers_, id_vector_temp_);
          id_vector_temp_.clear();
          id_vector_temp_.push_back(tess_coord_x);
          id_vector_temp_.push_back(tess_coord_y);
          id_vector_temp_.push_back(control_point_index_0);
          id_vector_temp_.push_back(const_float_0);
          builder_->createStore(builder_->createCompositeConstruct(type_float4, id_vector_temp_),
                                r0_ptr);
          // Store r1.xyz = control point indices 1, 2, 3.
          for (u32 i = 1; i <= 3; ++i) {
            id_vector_temp_.clear();
            id_vector_temp_.push_back(builder_->makeIntConstant(int(i)));
            spv::Id control_point_index = builder_->createLoad(
                builder_->createAccessChain(spv::StorageClassInput, input_control_point_index_,
                                            id_vector_temp_),
                spv::NoPrecision);
            id_vector_temp_.clear();
            id_vector_temp_.push_back(builder_->makeIntConstant(1));
            id_vector_temp_.push_back(builder_->makeIntConstant(int(i - 1)));
            builder_->createStore(control_point_index, builder_->createAccessChain(
                                                           spv::StorageClassFunction,
                                                           var_main_registers_, id_vector_temp_));
          }
          break;
        }
        case Shader::HostVertexShaderType::kQuadDomainPatchIndexed: {
          // Quad domain requires at least 2 registers (r0 for domain location
          // and patch index, r1 for swizzle indicator).
          REX_ASSERT(GetRegisterCount() >= 2);
          // Quad domain patch-indexed: gl_TessCoord.xy -> r0.yz,
          // patch index -> r0.x, r0.w = 1
          // XY swizzle according to the ground shader in 4D5307F2.
          uint_vector_temp_.clear();
          uint_vector_temp_.push_back(0);  // x -> r0.y
          uint_vector_temp_.push_back(1);  // y -> r0.z
          spv::Id tess_coord_xy = builder_->createRvalueSwizzle(spv::NoPrecision, type_float2,
                                                                tess_coord, uint_vector_temp_);
          // Read the patch index from control point 0 (already endian swapped,
          // offset, wrapped and clamped by the host vertex and hull shaders),
          // matching the Direct3D 12 domain shader, rather than using the raw
          // gl_PrimitiveID.
          id_vector_temp_.clear();
          id_vector_temp_.push_back(const_int_0_);
          spv::Id patch_index_float = builder_->createLoad(
              builder_->createAccessChain(spv::StorageClassInput, input_control_point_index_,
                                          id_vector_temp_),
              spv::NoPrecision);
          // Store to r0: x = patch index, yz = tess coord, w = 1
          id_vector_temp_.clear();
          id_vector_temp_.push_back(const_int_0_);
          spv::Id r0_ptr = builder_->createAccessChain(spv::StorageClassFunction,
                                                       var_main_registers_, id_vector_temp_);
          id_vector_temp_.clear();
          id_vector_temp_.push_back(patch_index_float);
          id_vector_temp_.push_back(builder_->createCompositeExtract(tess_coord_xy, type_float, 0));
          id_vector_temp_.push_back(builder_->createCompositeExtract(tess_coord_xy, type_float, 1));
          id_vector_temp_.push_back(const_float_1);
          builder_->createStore(builder_->createCompositeConstruct(type_float4, id_vector_temp_),
                                r0_ptr);
          // Also set r1.x = 0.0f (swizzle indicator for identity swizzle).
          if (GetRegisterCount() >= 2) {
            id_vector_temp_.clear();
            id_vector_temp_.push_back(builder_->makeIntConstant(1));
            id_vector_temp_.push_back(const_int_0_);
            builder_->createStore(
                const_float_0, builder_->createAccessChain(spv::StorageClassFunction,
                                                           var_main_registers_, id_vector_temp_));
          }
          break;
        }
        case Shader::HostVertexShaderType::kLineDomainCPIndexed:
        case Shader::HostVertexShaderType::kLineDomainPatchIndexed:
          // Line domain tessellation is not yet implemented.
          REXGPU_ERROR(
              "SPIRV: Line domain tessellation not implemented for host type "
              "{}",
              static_cast<u32>(host_type));
          REX_UNHANDLED_CASE(host_type);
          break;
        default:
          break;
      }

      // For triangle patch-indexed mode, store patch index to r1.x and
      // swizzle indicator (0.0f) to r1.y.
      if (GetRegisterCount() >= 2) {
        if (host_type == Shader::HostVertexShaderType::kTriangleDomainPatchIndexed) {
          // Read the patch index from control point 0 (already endian swapped,
          // offset, wrapped and clamped by the host vertex and hull shaders),
          // matching the Direct3D 12 domain shader, rather than using the raw
          // gl_PrimitiveID.
          id_vector_temp_.clear();
          id_vector_temp_.push_back(const_int_0_);
          spv::Id patch_index_float = builder_->createLoad(
              builder_->createAccessChain(spv::StorageClassInput, input_control_point_index_,
                                          id_vector_temp_),
              spv::NoPrecision);
          // Store patch index to r1.x
          id_vector_temp_.clear();
          id_vector_temp_.push_back(builder_->makeIntConstant(1));
          id_vector_temp_.push_back(const_int_0_);
          builder_->createStore(patch_index_float,
                                builder_->createAccessChain(spv::StorageClassFunction,
                                                            var_main_registers_, id_vector_temp_));
          // Store swizzle indicator (0.0f = identity) to r1.y
          // According to D3D12 implementation and comments in
          // adaptive_triangle.hs.glsl, r1.y == 0 means identity swizzle.
          id_vector_temp_.clear();
          id_vector_temp_.push_back(builder_->makeIntConstant(1));
          id_vector_temp_.push_back(builder_->makeIntConstant(1));
          builder_->createStore(const_float_0,
                                builder_->createAccessChain(spv::StorageClassFunction,
                                                            var_main_registers_, id_vector_temp_));
        } else if (host_type == Shader::HostVertexShaderType::kTriangleDomainCPIndexed) {
          // Store the three control point indices (already endian swapped and
          // converted to float by the host vertex and hull shaders) to r1.xyz,
          // matching the Direct3D 12 domain shader.
          for (u32 i = 0; i < 3; ++i) {
            id_vector_temp_.clear();
            id_vector_temp_.push_back(builder_->makeIntConstant(int(i)));
            spv::Id control_point_index = builder_->createLoad(
                builder_->createAccessChain(spv::StorageClassInput, input_control_point_index_,
                                            id_vector_temp_),
                spv::NoPrecision);
            id_vector_temp_.clear();
            id_vector_temp_.push_back(builder_->makeIntConstant(1));
            id_vector_temp_.push_back(builder_->makeIntConstant(int(i)));
            builder_->createStore(control_point_index, builder_->createAccessChain(
                                                           spv::StorageClassFunction,
                                                           var_main_registers_, id_vector_temp_));
          }
        }
      }
    } else if (IsSpirvVertexShader()) {
      spv::Id vertex_index = builder_->createUnaryOp(
          spv::OpBitcast, type_uint, builder_->createLoad(input_vertex_index_, spv::NoPrecision));
      id_vector_temp_.clear();
      id_vector_temp_.push_back(builder_->makeIntConstant(kSystemConstantVertexIndexCount));
      spv::Id vertex_index_count = builder_->createLoad(
          builder_->createAccessChain(spv::StorageClassUniform, uniform_system_constants_,
                                      id_vector_temp_),
          spv::NoPrecision);
      if (main_vertex_rect_list_as_triangle_strip_) {
        // For rectangle list VS expansion, the translated guest shader is
        // executed 3 times in an outer loop, and r0.x is written there.
      } else if (shader_modification.vertex.host_vertex_shader_type ==
                 Shader::HostVertexShaderType::kPointListAsTriangleStrip) {
        // Load the point index, autogenerated or indirectly from the index
        // buffer.
        // Extract the primitive index from the two-triangle strip vertex index.
        spv::Id const_uint_2 = builder_->makeUintConstant(2);
        vertex_index =
            builder_->createBinOp(spv::OpShiftRightLogical, type_uint, vertex_index, const_uint_2);
        spv::Id vertex_index_in_bounds =
            builder_->createBinOp(spv::OpULessThan, type_bool, vertex_index, vertex_index_count);
        // Check if the index needs to be loaded from the index buffer.
        spv::Id load_vertex_index = builder_->createBinOp(
            spv::OpINotEqual, type_bool,
            builder_->createBinOp(spv::OpBitwiseAnd, type_uint, main_system_constant_flags_,
                                  builder_->makeUintConstant(static_cast<unsigned int>(
                                      kSysFlagComputeOrPrimitiveVertexIndexLoad))),
            const_uint_0_);
        spv::Id load_vertex_index_safe = builder_->createBinOp(
            spv::OpLogicalAnd, type_bool, load_vertex_index, vertex_index_in_bounds);
        SPIRVBuilder::IfBuilder load_vertex_index_if(
            load_vertex_index_safe, spv::SelectionControlDontFlattenMask, *builder_);
        spv::Id loaded_vertex_index;
        {
          // Check if the index is 32-bit.
          spv::Id vertex_index_is_32bit = builder_->createBinOp(
              spv::OpINotEqual, type_bool,
              builder_->createBinOp(spv::OpBitwiseAnd, type_uint, main_system_constant_flags_,
                                    builder_->makeUintConstant(static_cast<unsigned int>(
                                        kSysFlagComputeOrPrimitiveVertexIndexLoad32Bit))),
              const_uint_0_);
          // Calculate the vertex index address in the shared memory.
          id_vector_temp_.clear();
          id_vector_temp_.push_back(
              builder_->makeIntConstant(kSystemConstantVertexIndexLoadAddress));
          spv::Id vertex_index_address = builder_->createBinOp(
              spv::OpIAdd, type_uint,
              builder_->createLoad(
                  builder_->createAccessChain(spv::StorageClassUniform, uniform_system_constants_,
                                              id_vector_temp_),
                  spv::NoPrecision),
              builder_->createBinOp(
                  spv::OpShiftLeftLogical, type_uint, vertex_index,
                  builder_->createTriOp(spv::OpSelect, type_uint, vertex_index_is_32bit,
                                        const_uint_2, builder_->makeUintConstant(1))));
          // Load the 32 bits containing the whole vertex index or two 16-bit
          // vertex indices.
          // TODO(Triang3l): Bounds checking.
          loaded_vertex_index = LoadUint32FromSharedMemory(
              builder_->createUnaryOp(spv::OpBitcast, type_int,
                                      builder_->createBinOp(spv::OpShiftRightLogical, type_uint,
                                                            vertex_index_address, const_uint_2)));
          // Extract the 16-bit index from the loaded 32 bits if needed.
          loaded_vertex_index = builder_->createTriOp(
              spv::OpSelect, type_uint, vertex_index_is_32bit, loaded_vertex_index,
              builder_->createTriOp(
                  spv::OpBitFieldUExtract, type_uint, loaded_vertex_index,
                  builder_->createBinOp(spv::OpShiftLeftLogical, type_uint,
                                        builder_->createBinOp(spv::OpBitwiseAnd, type_uint,
                                                              vertex_index_address, const_uint_2),
                                        builder_->makeUintConstant(4 - 1)),
                  builder_->makeUintConstant(16)));
          // Endian-swap the loaded index.
          id_vector_temp_.clear();
          id_vector_temp_.push_back(builder_->makeIntConstant(kSystemConstantVertexIndexEndian));
          loaded_vertex_index = EndianSwap32Uint(
              loaded_vertex_index,
              builder_->createLoad(
                  builder_->createAccessChain(spv::StorageClassUniform, uniform_system_constants_,
                                              id_vector_temp_),
                  spv::NoPrecision));
        }
        load_vertex_index_if.MakeEndIf();
        // Select between the loaded index and the original index from Vulkan.
        vertex_index = load_vertex_index_if.CreateMergePhi(loaded_vertex_index, vertex_index);
        vertex_index = builder_->createTriOp(spv::OpSelect, type_uint, vertex_index_in_bounds,
                                             vertex_index, const_uint_0_);
      } else {
        // TODO(Triang3l): Close line loop primitive.
        // Load the unswapped index as uint for swapping, or for indirect
        // loading if needed.
        if (!features_.full_draw_index_uint32) {
          spv::Id vertex_index_in_bounds =
              builder_->createBinOp(spv::OpULessThan, type_bool, vertex_index, vertex_index_count);
          // Check if the full 32-bit index needs to be loaded indirectly.
          spv::Id load_vertex_index = builder_->createBinOp(
              spv::OpINotEqual, type_bool,
              builder_->createBinOp(
                  spv::OpBitwiseAnd, type_uint, main_system_constant_flags_,
                  builder_->makeUintConstant(static_cast<unsigned int>(kSysFlagVertexIndexLoad))),
              const_uint_0_);
          spv::Id load_vertex_index_safe = builder_->createBinOp(
              spv::OpLogicalAnd, type_bool, load_vertex_index, vertex_index_in_bounds);
          SPIRVBuilder::IfBuilder load_vertex_index_if(
              load_vertex_index_safe, spv::SelectionControlDontFlattenMask, *builder_);
          spv::Id loaded_vertex_index;
          {
            // Load the 32-bit index.
            // TODO(Triang3l): Bounds checking.
            id_vector_temp_.clear();
            id_vector_temp_.push_back(
                builder_->makeIntConstant(kSystemConstantVertexIndexLoadAddress));
            loaded_vertex_index = LoadUint32FromSharedMemory(builder_->createUnaryOp(
                spv::OpBitcast, type_int,
                builder_->createBinOp(
                    spv::OpIAdd, type_uint,
                    builder_->createBinOp(
                        spv::OpShiftRightLogical, type_uint,
                        builder_->createLoad(
                            builder_->createAccessChain(spv::StorageClassUniform,
                                                        uniform_system_constants_, id_vector_temp_),
                            spv::NoPrecision),
                        builder_->makeUintConstant(2)),
                    vertex_index)));
          }
          load_vertex_index_if.MakeEndIf();
          // Select between the loaded index and the original index from Vulkan.
          vertex_index = load_vertex_index_if.CreateMergePhi(loaded_vertex_index, vertex_index);
          // Clamp only the indirection index position used for shared-memory
          // loads. For regular indexed draws, input_vertex_index is already the
          // fetched vertex index value and must not be bounded by index count.
          spv::Id vertex_index_clamped = builder_->createTriOp(
              spv::OpSelect, type_uint, vertex_index_in_bounds, vertex_index, const_uint_0_);
          vertex_index = builder_->createTriOp(spv::OpSelect, type_uint, load_vertex_index,
                                               vertex_index_clamped, vertex_index);
        }
        // Endian-swap the index.
        id_vector_temp_.clear();
        id_vector_temp_.push_back(builder_->makeIntConstant(kSystemConstantVertexIndexEndian));
        vertex_index = EndianSwap32Uint(
            vertex_index, builder_->createLoad(builder_->createAccessChain(
                                                   spv::StorageClassUniform,
                                                   uniform_system_constants_, id_vector_temp_),
                                               spv::NoPrecision));
      }
      if (!main_vertex_rect_list_as_triangle_strip_) {
        // Convert the index to a signed integer.
        vertex_index = builder_->createUnaryOp(spv::OpBitcast, type_int, vertex_index);
        // Add the base to the index.
        id_vector_temp_.clear();
        id_vector_temp_.push_back(builder_->makeIntConstant(kSystemConstantVertexBaseIndex));
        vertex_index = builder_->createBinOp(
            spv::OpIAdd, type_int, vertex_index,
            builder_->createLoad(
                builder_->createAccessChain(spv::StorageClassUniform, uniform_system_constants_,
                                            id_vector_temp_),
                spv::NoPrecision));
        WriteVertexIndexToRegister0(vertex_index);
      }
    }
  }
}

void SPIRVShaderTranslator::CompleteVertexOrTessEvalShaderInMain() {
  Modification shader_modification = GetSPIRVShaderModification();

  id_vector_temp_.clear();
  id_vector_temp_.push_back(builder_->makeIntConstant(kOutputPerVertexMemberPosition));
  spv::Id position_ptr =
      builder_->createAccessChain(spv::StorageClassOutput, output_per_vertex_, id_vector_temp_);
  if (main_vertex_rect_list_as_triangle_strip_) {
    REX_ASSERT(var_main_rect_list_strip_vertex_ != spv::NoResult);
    REX_ASSERT(var_main_rect_list_guest_positions_ != spv::NoResult);

    auto load_rect_list_position = [&](spv::Id index) {
      id_vector_temp_.clear();
      id_vector_temp_.push_back(index);
      return builder_->createLoad(
          builder_->createAccessChain(spv::StorageClassFunction,
                                      var_main_rect_list_guest_positions_, id_vector_temp_),
          spv::NoPrecision);
    };

    spv::Id rect_strip_vertex =
        builder_->createLoad(var_main_rect_list_strip_vertex_, spv::NoPrecision);
    spv::Id rect_positions[3] = {
        load_rect_list_position(builder_->makeIntConstant(0)),
        load_rect_list_position(builder_->makeIntConstant(1)),
        load_rect_list_position(builder_->makeIntConstant(2)),
    };
    spv::Id rect_positions_have_nan = builder_->makeBoolConstant(false);
    for (u32 i = 0; i < 3; ++i) {
      rect_positions_have_nan = builder_->createBinOp(
          spv::OpLogicalOr, type_bool, rect_positions_have_nan,
          builder_->createUnaryOp(
              spv::OpAny, type_bool,
              builder_->createUnaryOp(spv::OpIsNan, type_bool4, rect_positions[i])));
    }

    // Choose the diagonal to build the strip from (matching the geometry shader
    // path using host-converted clip-space XY).
    spv::Id is_w_not_reciprocal = builder_->createBinOp(
        spv::OpINotEqual, type_bool,
        builder_->createBinOp(
            spv::OpBitwiseAnd, type_uint, main_system_constant_flags_,
            builder_->makeUintConstant(static_cast<unsigned int>(kSysFlag_WNotReciprocal))),
        const_uint_0_);
    spv::Id is_xy_divided_by_w = builder_->createBinOp(
        spv::OpINotEqual, type_bool,
        builder_->createBinOp(
            spv::OpBitwiseAnd, type_uint, main_system_constant_flags_,
            builder_->makeUintConstant(static_cast<unsigned int>(kSysFlag_XYDividedByW))),
        const_uint_0_);
    id_vector_temp_.clear();
    id_vector_temp_.push_back(builder_->makeIntConstant(kSystemConstantNdcScale));
    spv::Id ndc_scale = builder_->createLoad(
        builder_->createAccessChain(spv::StorageClassUniform, uniform_system_constants_,
                                    id_vector_temp_),
        spv::NoPrecision);
    id_vector_temp_.clear();
    id_vector_temp_.push_back(builder_->makeIntConstant(kSystemConstantNdcOffset));
    spv::Id ndc_offset = builder_->createLoad(
        builder_->createAccessChain(spv::StorageClassUniform, uniform_system_constants_,
                                    id_vector_temp_),
        spv::NoPrecision);
    uint_vector_temp_.clear();
    uint_vector_temp_.push_back(0);
    uint_vector_temp_.push_back(1);
    spv::Id ndc_scale_xy =
        builder_->createRvalueSwizzle(spv::NoPrecision, type_float2, ndc_scale, uint_vector_temp_);
    spv::Id ndc_offset_xy =
        builder_->createRvalueSwizzle(spv::NoPrecision, type_float2, ndc_offset, uint_vector_temp_);
    spv::Id rect_positions_xy_converted[3];
    for (u32 i = 0; i < 3; ++i) {
      spv::Id rect_position_w_raw =
          builder_->createCompositeExtract(rect_positions[i], type_float, 3);
      spv::Id rect_position_w =
          builder_->createTriOp(spv::OpSelect, type_float, is_w_not_reciprocal, rect_position_w_raw,
                                builder_->CreateNoContractionBinOp(
                                    spv::OpFDiv, type_float, const_float_1, rect_position_w_raw));
      spv::Id rect_position_xy = builder_->createRvalueSwizzle(
          spv::NoPrecision, type_float2, rect_positions[i], uint_vector_temp_);
      rect_position_xy = builder_->createTriOp(
          spv::OpSelect, type_float2,
          builder_->smearScalar(spv::NoPrecision, is_xy_divided_by_w, type_bool2),
          builder_->CreateNoContractionBinOp(spv::OpVectorTimesScalar, type_float2,
                                             rect_position_xy, rect_position_w),
          rect_position_xy);
      rect_positions_xy_converted[i] = builder_->CreateNoContractionBinOp(
          spv::OpFAdd, type_float2,
          builder_->CreateNoContractionBinOp(spv::OpFMul, type_float2, rect_position_xy,
                                             ndc_scale_xy),
          builder_->CreateNoContractionBinOp(spv::OpVectorTimesScalar, type_float2, ndc_offset_xy,
                                             rect_position_w));
    }

    spv::Id edge_lengths[3];
    for (u32 i = 0; i < 3; ++i) {
      spv::Id edge_0_xy = rect_positions_xy_converted[(1 + i) % 3];
      spv::Id edge_1_xy = rect_positions_xy_converted[(2 + i) % 3];
      spv::Id edge_xy = builder_->createBinOp(spv::OpFSub, type_float2, edge_1_xy, edge_0_xy);
      edge_lengths[i] = builder_->createBinOp(spv::OpDot, type_float, edge_xy, edge_xy);
    }

    spv::Id const_int_1 = builder_->makeIntConstant(1);
    spv::Id const_int_2 = builder_->makeIntConstant(2);
    spv::Id const_int_3 = builder_->makeIntConstant(3);
    spv::Id vertex_indices[3];
    vertex_indices[0] = builder_->createTriOp(
        spv::OpSelect, type_int,
        builder_->createBinOp(spv::OpLogicalAnd, type_bool,
                              builder_->createBinOp(spv::OpFOrdGreaterThan, type_bool,
                                                    edge_lengths[0], edge_lengths[1]),
                              builder_->createBinOp(spv::OpFOrdGreaterThan, type_bool,
                                                    edge_lengths[0], edge_lengths[2])),
        const_int_0_,
        builder_->createTriOp(spv::OpSelect, type_int,
                              builder_->createBinOp(spv::OpFOrdGreaterThan, type_bool,
                                                    edge_lengths[1], edge_lengths[2]),
                              const_int_1, const_int_2));
    for (u32 i = 1; i < 3; ++i) {
      spv::Id vertex_index_without_wrapping = builder_->createBinOp(
          spv::OpIAdd, type_int, vertex_indices[0], builder_->makeIntConstant(i32(i)));
      vertex_indices[i] = builder_->createTriOp(
          spv::OpSelect, type_int,
          builder_->createBinOp(spv::OpSLessThan, type_bool, vertex_index_without_wrapping,
                                const_int_3),
          vertex_index_without_wrapping,
          builder_->createBinOp(spv::OpISub, type_int, vertex_index_without_wrapping, const_int_3));
    }

    auto select_rect_list_value = [&](spv::Id value_0, spv::Id value_1, spv::Id value_2,
                                      spv::Id value_3, spv::Id value_type) {
      spv::Id value = builder_->createTriOp(
          spv::OpSelect, value_type,
          builder_->smearScalar(
              spv::NoPrecision,
              builder_->createBinOp(spv::OpIEqual, type_bool, rect_strip_vertex, const_uint_0_),
              type_bool_vectors[builder_->getNumTypeComponents(value_type) - 1]),
          value_0,
          builder_->createTriOp(
              spv::OpSelect, value_type,
              builder_->smearScalar(
                  spv::NoPrecision,
                  builder_->createBinOp(spv::OpIEqual, type_bool, rect_strip_vertex,
                                        builder_->makeUintConstant(1)),
                  type_bool_vectors[builder_->getNumTypeComponents(value_type) - 1]),
              value_1, value_2));
      return builder_->createTriOp(
          spv::OpSelect, value_type,
          builder_->smearScalar(spv::NoPrecision,
                                builder_->createBinOp(spv::OpIEqual, type_bool, rect_strip_vertex,
                                                      builder_->makeUintConstant(3)),
                                type_bool_vectors[builder_->getNumTypeComponents(value_type) - 1]),
          value_3, value);
    };

    auto load_rect_list_interpolator = [&](spv::Id interpolator_array, spv::Id index) {
      id_vector_temp_.clear();
      id_vector_temp_.push_back(index);
      return builder_->createLoad(builder_->createAccessChain(spv::StorageClassFunction,
                                                              interpolator_array, id_vector_temp_),
                                  spv::NoPrecision);
    };

    // Build and write the final guest position for this strip vertex.
    spv::Id position_v0 = load_rect_list_position(vertex_indices[0]);
    spv::Id position_v1 = load_rect_list_position(vertex_indices[1]);
    spv::Id position_v2 = load_rect_list_position(vertex_indices[2]);
    spv::Id position_v3 = builder_->CreateNoContractionBinOp(
        spv::OpFAdd, type_float4,
        builder_->CreateNoContractionBinOp(spv::OpFSub, type_float4, position_v1, position_v0),
        position_v2);
    spv::Id position_final =
        select_rect_list_value(position_v0, position_v1, position_v2, position_v3, type_float4);
    position_final = builder_->createTriOp(
        spv::OpSelect, type_float4,
        builder_->smearScalar(spv::NoPrecision, rect_positions_have_nan, type_bool4),
        builder_->smearScalar(spv::NoPrecision,
                              builder_->CreateNoContractionBinOp(spv::OpFDiv, type_float,
                                                                 const_float_0, const_float_0),
                              type_float4),
        position_final);
    builder_->createStore(position_final, position_ptr);

    // Build and write the final guest interpolators for this strip vertex.
    u32 interpolators_remaining = GetModificationInterpolatorMask();
    u32 interpolator_index;
    while (rex::bit_scan_forward(interpolators_remaining, &interpolator_index)) {
      interpolators_remaining &= ~(UINT32_C(1) << interpolator_index);
      spv::Id rect_list_interpolator_array =
          var_main_rect_list_guest_interpolators_[interpolator_index];
      REX_ASSERT(rect_list_interpolator_array != spv::NoResult);
      spv::Id interpolator_v0 =
          load_rect_list_interpolator(rect_list_interpolator_array, vertex_indices[0]);
      spv::Id interpolator_v1 =
          load_rect_list_interpolator(rect_list_interpolator_array, vertex_indices[1]);
      spv::Id interpolator_v2 =
          load_rect_list_interpolator(rect_list_interpolator_array, vertex_indices[2]);
      spv::Id interpolator_v3 = builder_->CreateNoContractionBinOp(
          spv::OpFAdd, type_float4,
          builder_->CreateNoContractionBinOp(spv::OpFSub, type_float4, interpolator_v1,
                                             interpolator_v0),
          interpolator_v2);
      builder_->createStore(select_rect_list_value(interpolator_v0, interpolator_v1,
                                                   interpolator_v2, interpolator_v3, type_float4),
                            input_output_interpolators_[interpolator_index]);
    }
  }
  spv::Id guest_position = builder_->createLoad(position_ptr, spv::NoPrecision);

  // Check if the shader already returns W, not 1/W, and if it doesn't, turn 1/W
  // into W.
  spv::Id position_w = builder_->createCompositeExtract(guest_position, type_float, 3);
  spv::Id is_w_not_reciprocal = builder_->createBinOp(
      spv::OpINotEqual, type_bool,
      builder_->createBinOp(
          spv::OpBitwiseAnd, type_uint, main_system_constant_flags_,
          builder_->makeUintConstant(static_cast<unsigned int>(kSysFlag_WNotReciprocal))),
      const_uint_0_);
  spv::Id guest_position_w_inv =
      builder_->CreateNoContractionBinOp(spv::OpFDiv, type_float, const_float_1, position_w);
  position_w = builder_->createTriOp(spv::OpSelect, type_float, is_w_not_reciprocal, position_w,
                                     guest_position_w_inv);

  spv::Id position_xyz;

  // Open a scope since position_xy and position_z won't be synchronized anymore
  // after position_xyz is built and modified later.
  {
    // Check if the shader returns XY/W rather than XY, and if it does, revert
    // that.
    uint_vector_temp_.clear();
    uint_vector_temp_.push_back(0);
    uint_vector_temp_.push_back(1);
    spv::Id position_xy = builder_->createRvalueSwizzle(spv::NoPrecision, type_float2,
                                                        guest_position, uint_vector_temp_);
    spv::Id is_xy_divided_by_w = builder_->createBinOp(
        spv::OpINotEqual, type_bool,
        builder_->createBinOp(
            spv::OpBitwiseAnd, type_uint, main_system_constant_flags_,
            builder_->makeUintConstant(static_cast<unsigned int>(kSysFlag_XYDividedByW))),
        const_uint_0_);
    spv::Id guest_position_xy_mul_w = builder_->CreateNoContractionBinOp(
        spv::OpVectorTimesScalar, type_float2, position_xy, position_w);
    position_xy = builder_->createTriOp(
        spv::OpSelect, type_float2,
        builder_->smearScalar(spv::NoPrecision, is_xy_divided_by_w, type_bool2),
        guest_position_xy_mul_w, position_xy);

    // Check if the shader returns Z/W rather than Z, and if it does, revert
    // that.
    spv::Id position_z = builder_->createCompositeExtract(guest_position, type_float, 2);
    spv::Id is_z_divided_by_w = builder_->createBinOp(
        spv::OpINotEqual, type_bool,
        builder_->createBinOp(
            spv::OpBitwiseAnd, type_uint, main_system_constant_flags_,
            builder_->makeUintConstant(static_cast<unsigned int>(kSysFlag_ZDividedByW))),
        const_uint_0_);
    spv::Id guest_position_z_mul_w =
        builder_->CreateNoContractionBinOp(spv::OpFMul, type_float, position_z, position_w);
    position_z = builder_->createTriOp(spv::OpSelect, type_float, is_z_divided_by_w,
                                       guest_position_z_mul_w, position_z);

    // Build XYZ of the position with W format handled.
    {
      std::unique_ptr<spv::Instruction> composite_construct_op = std::make_unique<spv::Instruction>(
          builder_->getUniqueId(), type_float3, spv::OpCompositeConstruct);
      composite_construct_op->addIdOperand(position_xy);
      composite_construct_op->addIdOperand(position_z);
      position_xyz = composite_construct_op->getResultId();
      builder_->getBuildPoint()->addInstruction(std::move(composite_construct_op));
    }
  }

  // Compute user clip/cull distances BEFORE NDC transform.
  // Clip planes must operate on the original clip-space position.
  u32 user_clip_plane_count = shader_modification.vertex.user_clip_plane_count;
  if (user_clip_plane_count > 0) {
    // Reconstruct the original clip-space position (x, y, z, w) for dot
    // product. Use the untransformed position_xyz and corrected position_w.
    spv::Id guest_position_formatted;
    {
      std::unique_ptr<spv::Instruction> composite_construct_op = std::make_unique<spv::Instruction>(
          builder_->getUniqueId(), type_float4, spv::OpCompositeConstruct);
      composite_construct_op->addIdOperand(position_xyz);
      composite_construct_op->addIdOperand(position_w);
      guest_position_formatted = composite_construct_op->getResultId();
      builder_->getBuildPoint()->addInstruction(std::move(composite_construct_op));
    }

    // Determine which member index to use based on whether we're using
    // ClipDistance or CullDistance.
    bool user_clip_plane_cull = shader_modification.vertex.user_clip_plane_cull;
    unsigned int clip_cull_distance_member_index =
        user_clip_plane_cull ? output_per_vertex_cull_distance_member_index_
                             : output_per_vertex_clip_distance_member_index_;

    // Compute distance to each enabled user clip plane via dot product.
    for (u32 i = 0; i < user_clip_plane_count; ++i) {
      // Load user clip plane from the system constants buffer.
      id_vector_temp_.clear();
      id_vector_temp_.push_back(builder_->makeIntConstant(kSystemConstantUserClipPlanes));
      id_vector_temp_.push_back(builder_->makeIntConstant(int(i)));  // Array index
      spv::Id clip_plane = builder_->createLoad(
          builder_->createAccessChain(spv::StorageClassUniform, uniform_system_constants_,
                                      id_vector_temp_),
          spv::NoPrecision);

      // Compute dot product: distance = dot(clip_space_position, clip_plane).
      spv::Id distance =
          builder_->createBinOp(spv::OpDot, type_float, guest_position_formatted, clip_plane);

      // Store to gl_ClipDistance[i] or gl_CullDistance[i].
      id_vector_temp_.clear();
      id_vector_temp_.push_back(builder_->makeIntConstant(clip_cull_distance_member_index));
      id_vector_temp_.push_back(builder_->makeIntConstant(int(i)));
      spv::Id distance_ptr =
          builder_->createAccessChain(spv::StorageClassOutput, output_per_vertex_, id_vector_temp_);
      builder_->createStore(distance, distance_ptr);
    }
  }

  // Clip and cull the raw position before the PA_CL_VTE_CNTL formats convert
  // it. At the near and far planes the host clamps the depth instead of
  // clipping the converted position. At the guard band the host viewport
  // doesn't clip X and Y.
  u32 raw_clip_distance_index =
      shader_modification.vertex.user_clip_plane_cull ? 0 : user_clip_plane_count;
  auto store_raw_clip_distance = [&](spv::Id distance) {
    id_vector_temp_.clear();
    id_vector_temp_.push_back(
        builder_->makeIntConstant(int(output_per_vertex_clip_distance_member_index_)));
    id_vector_temp_.push_back(builder_->makeIntConstant(int(raw_clip_distance_index++)));
    builder_->createStore(
        distance,
        builder_->createAccessChain(spv::StorageClassOutput, output_per_vertex_, id_vector_temp_));
  };
  if (shader_modification.vertex.z_clip_distances ||
      shader_modification.vertex.guard_band_clip_distances ||
      shader_modification.vertex.discard_band_cull_distances) {
    spv::Id guest_position_w = builder_->createCompositeExtract(guest_position, type_float, 3);
    if (shader_modification.vertex.z_clip_distances) {
      spv::Id guest_position_z = builder_->createCompositeExtract(guest_position, type_float, 2);
      store_raw_clip_distance(shader_modification.vertex.z_clip_near_at_minus_w
                                  ? builder_->CreateNoContractionBinOp(
                                        spv::OpFAdd, type_float, guest_position_z, guest_position_w)
                                  : guest_position_z);
      store_raw_clip_distance(builder_->CreateNoContractionBinOp(
          spv::OpFSub, type_float, guest_position_w, guest_position_z));
    }
    if (shader_modification.vertex.guard_band_clip_distances) {
      // -adj * W <= X, Y <= adj * W.
      id_vector_temp_.clear();
      id_vector_temp_.push_back(builder_->makeIntConstant(kSystemConstantGuardBandClipAdj));
      spv::Id guard_band_w = builder_->CreateNoContractionBinOp(
          spv::OpVectorTimesScalar, type_float2,
          builder_->createLoad(
              builder_->createAccessChain(spv::StorageClassUniform, uniform_system_constants_,
                                          id_vector_temp_),
              spv::NoPrecision),
          guest_position_w);
      for (u32 i = 0; i < 2; ++i) {
        spv::Id guest_position_axis =
            builder_->createCompositeExtract(guest_position, type_float, i);
        spv::Id guard_band_w_axis = builder_->createCompositeExtract(guard_band_w, type_float, i);
        store_raw_clip_distance(builder_->CreateNoContractionBinOp(
            spv::OpFAdd, type_float, guard_band_w_axis, guest_position_axis));
        store_raw_clip_distance(builder_->CreateNoContractionBinOp(
            spv::OpFSub, type_float, guard_band_w_axis, guest_position_axis));
      }
    }
    if (shader_modification.vertex.discard_band_cull_distances) {
      // Primitives wholly past -adj * W or adj * W in X or Y are culled.
      id_vector_temp_.clear();
      id_vector_temp_.push_back(builder_->makeIntConstant(kSystemConstantGuardBandDiscardAdj));
      spv::Id discard_band_w = builder_->CreateNoContractionBinOp(
          spv::OpVectorTimesScalar, type_float2,
          builder_->createLoad(
              builder_->createAccessChain(spv::StorageClassUniform, uniform_system_constants_,
                                          id_vector_temp_),
              spv::NoPrecision),
          guest_position_w);
      u32 cull_distance_index =
          (shader_modification.vertex.user_clip_plane_cull ? user_clip_plane_count : 0) +
          shader_modification.vertex.vertex_kill_and;
      for (u32 i = 0; i < 2; ++i) {
        spv::Id guest_position_axis =
            builder_->createCompositeExtract(guest_position, type_float, i);
        spv::Id discard_band_w_axis =
            builder_->createCompositeExtract(discard_band_w, type_float, i);
        for (spv::Op op : {spv::OpFAdd, spv::OpFSub}) {
          id_vector_temp_.clear();
          id_vector_temp_.push_back(
              builder_->makeIntConstant(int(output_per_vertex_cull_distance_member_index_)));
          id_vector_temp_.push_back(builder_->makeIntConstant(int(cull_distance_index++)));
          builder_->createStore(builder_->CreateNoContractionBinOp(
                                    op, type_float, discard_band_w_axis, guest_position_axis),
                                builder_->createAccessChain(spv::StorageClassOutput,
                                                            output_per_vertex_, id_vector_temp_));
        }
      }
    }
  }

  // Apply the NDC scale and offset for guest to host viewport transformation.
  id_vector_temp_.clear();
  id_vector_temp_.push_back(builder_->makeIntConstant(kSystemConstantNdcScale));
  spv::Id ndc_scale =
      builder_->createLoad(builder_->createAccessChain(spv::StorageClassUniform,
                                                       uniform_system_constants_, id_vector_temp_),
                           spv::NoPrecision);
  position_xyz =
      builder_->CreateNoContractionBinOp(spv::OpFMul, type_float3, position_xyz, ndc_scale);
  id_vector_temp_.clear();
  id_vector_temp_.push_back(builder_->makeIntConstant(kSystemConstantNdcOffset));
  spv::Id ndc_offset =
      builder_->createLoad(builder_->createAccessChain(spv::StorageClassUniform,
                                                       uniform_system_constants_, id_vector_temp_),
                           spv::NoPrecision);
  spv::Id ndc_offset_mul_w = builder_->CreateNoContractionBinOp(
      spv::OpVectorTimesScalar, type_float3, ndc_offset, position_w);
  position_xyz =
      builder_->CreateNoContractionBinOp(spv::OpFAdd, type_float3, position_xyz, ndc_offset_mul_w);

  // Apply vertex killing requested via the kill flag (oPts.z) - bits 0:30 of
  // the value being non-zero kills. Done after the NDC transform since the kill
  // cull distance is just a flag and the position is about to be written.
  if (GetCurrentShader().GetWritesPointSizeEdgeFlagKillVertex() & 0b100) {
    REX_ASSERT(var_main_point_size_edge_flag_kill_vertex_ != spv::NoResult);
    id_vector_temp_.clear();
    // Z vector component.
    id_vector_temp_.push_back(builder_->makeIntConstant(2));
    spv::Id kill_value = builder_->createLoad(
        builder_->createAccessChain(spv::StorageClassFunction,
                                    var_main_point_size_edge_flag_kill_vertex_, id_vector_temp_),
        spv::NoPrecision);
    // Test the integer bits 0:30 rather than comparing the float to avoid
    // denormal flushing affecting the result (matching the Direct3D 12 path).
    spv::Id vertex_killed = builder_->createBinOp(
        spv::OpINotEqual, type_bool,
        builder_->createBinOp(spv::OpBitwiseAnd, type_uint,
                              builder_->createUnaryOp(spv::OpBitcast, type_uint, kill_value),
                              builder_->makeUintConstant(UINT32_C(0x7FFFFFFF))),
        const_uint_0_);
    if (shader_modification.vertex.vertex_kill_and) {
      // "and" operator - write -1 to the dedicated cull distance when killed
      // (the primitive is culled only if it's negative for all the vertices).
      u32 vertex_kill_cull_distance_index =
          shader_modification.vertex.user_clip_plane_cull ? user_clip_plane_count : 0;
      id_vector_temp_.clear();
      id_vector_temp_.push_back(
          builder_->makeIntConstant(int(output_per_vertex_cull_distance_member_index_)));
      id_vector_temp_.push_back(builder_->makeIntConstant(int(vertex_kill_cull_distance_index)));
      builder_->createStore(
          builder_->createTriOp(spv::OpSelect, type_float, vertex_killed,
                                builder_->makeFloatConstant(-1.0f), const_float_0),
          builder_->createAccessChain(spv::StorageClassOutput, output_per_vertex_,
                                      id_vector_temp_));
    } else {
      // "or" operator - setting the position W to NaN kills the whole primitive
      // if any of its vertices requests the kill.
      position_w = builder_->createTriOp(
          spv::OpSelect, type_float, vertex_killed,
          builder_->createUnaryOp(spv::OpBitcast, type_float,
                                  builder_->makeUintConstant(UINT32_C(0x7FC00000))),
          position_w);
    }
  }

  // Write the point size.
  if (output_point_size_ != spv::NoResult) {
    spv::Id point_size;
    if (GetCurrentShader().GetWritesPointSizeEdgeFlagKillVertex() & 0b001) {
      REX_ASSERT(var_main_point_size_edge_flag_kill_vertex_ != spv::NoResult);
      id_vector_temp_.clear();
      // X vector component.
      id_vector_temp_.push_back(const_int_0_);
      point_size = builder_->createLoad(
          builder_->createAccessChain(spv::StorageClassFunction,
                                      var_main_point_size_edge_flag_kill_vertex_, id_vector_temp_),
          spv::NoPrecision);
    } else {
      // Not statically overridden - write a negative value.
      point_size = builder_->makeFloatConstant(-1.0f);
    }
    builder_->createStore(point_size, output_point_size_);
  }

  // Expand the point sprite.
  if (shader_modification.vertex.host_vertex_shader_type ==
      Shader::HostVertexShaderType::kPointListAsTriangleStrip) {
    // Top-left, bottom-left, top-right, bottom-right order (chosen arbitrarily,
    // simply based on counterclockwise meaning front with
    // frontFace = VkFrontFace(0), but faceness is ignored for non-polygon
    // primitive types).
    id_vector_temp_.clear();
    id_vector_temp_.push_back(builder_->makeUintConstant(0b10));
    id_vector_temp_.push_back(builder_->makeUintConstant(0b01));
    spv::Id point_vertex_positive = builder_->createBinOp(
        spv::OpINotEqual, type_bool2,
        builder_->createBinOp(
            spv::OpBitwiseAnd, type_uint2,
            builder_->smearScalar(spv::NoPrecision,
                                  builder_->createUnaryOp(
                                      spv::OpBitcast, type_uint,
                                      builder_->createLoad(input_vertex_index_, spv::NoPrecision)),
                                  type_uint2),
            builder_->createCompositeConstruct(type_uint2, id_vector_temp_)),
        SPIRVSmearScalarResultOrConstant(const_uint_0_, type_uint2));

    // Load the point diameter in guest pixels, with the override from the
    // vertex shader if provided.
    id_vector_temp_.clear();
    id_vector_temp_.push_back(builder_->makeIntConstant(kSystemConstantPointConstantDiameter));
    spv::Id point_guest_diameter = builder_->createLoad(
        builder_->createAccessChain(spv::StorageClassUniform, uniform_system_constants_,
                                    id_vector_temp_),
        spv::NoPrecision);
    if (GetCurrentShader().GetWritesPointSizeEdgeFlagKillVertex() & 0b001) {
      REX_ASSERT(var_main_point_size_edge_flag_kill_vertex_ != spv::NoResult);
      id_vector_temp_.clear();
      id_vector_temp_.push_back(const_int_0_);
      spv::Id point_vertex_diameter = builder_->createLoad(
          builder_->createAccessChain(spv::StorageClassFunction,
                                      var_main_point_size_edge_flag_kill_vertex_, id_vector_temp_),
          spv::NoPrecision);
      // The vertex shader's header writes -1.0 to point_size by default, so any
      // non-negative value means that it was overwritten by the translated
      // vertex shader, and needs to be used instead of the constant size. The
      // per-vertex diameter has already been clamped earlier in translation
      // (combined with making it non-negative).
      point_guest_diameter = builder_->createTriOp(
          spv::OpSelect, type_float2,
          builder_->smearScalar(spv::NoPrecision,
                                builder_->createBinOp(spv::OpFOrdGreaterThanEqual, type_bool,
                                                      point_vertex_diameter, const_float_0),
                                type_bool2),
          builder_->smearScalar(spv::NoPrecision, point_vertex_diameter, type_float2),
          point_guest_diameter);
    }
    // Transform the diameter in the guest screen coordinates to radius in the
    // normalized device coordinates.
    id_vector_temp_.clear();
    id_vector_temp_.push_back(
        builder_->makeIntConstant(kSystemConstantPointScreenDiameterToNdcRadius));
    spv::Id point_radius = builder_->CreateNoContractionBinOp(
        spv::OpFMul, type_float2, point_guest_diameter,
        builder_->createLoad(
            builder_->createAccessChain(spv::StorageClassUniform, uniform_system_constants_,
                                        id_vector_temp_),
            spv::NoPrecision));
    // Transform the radius from the normalized device coordinates to the clip
    // space.
    point_radius = builder_->CreateNoContractionBinOp(spv::OpVectorTimesScalar, type_float2,
                                                      point_radius, position_w);

    // Expand the point sprite in the direction for the current host vertex.
    uint_vector_temp_.clear();
    uint_vector_temp_.push_back(0);
    uint_vector_temp_.push_back(1);
    spv::Id point_position_xy = builder_->CreateNoContractionBinOp(
        spv::OpFAdd, type_float2,
        builder_->createRvalueSwizzle(spv::NoPrecision, type_float2, position_xyz,
                                      uint_vector_temp_),
        builder_->createTriOp(
            spv::OpSelect, type_float2, point_vertex_positive, point_radius,
            builder_->CreateNoContractionUnaryOp(spv::OpFNegate, type_float2, point_radius)));
    // Store the position.
    spv::Id position;
    {
      // Bypass the `getNumTypeConstituents(typeId) == (int)constituents.size()`
      // assertion in createCompositeConstruct, OpCompositeConstruct can
      // construct vectors not only from scalars, but also from other vectors.
      std::unique_ptr<spv::Instruction> composite_construct_op = std::make_unique<spv::Instruction>(
          builder_->getUniqueId(), type_float4, spv::OpCompositeConstruct);
      composite_construct_op->addIdOperand(point_position_xy);
      composite_construct_op->addIdOperand(
          builder_->createCompositeExtract(position_xyz, type_float, 2));
      composite_construct_op->addIdOperand(position_w);
      position = composite_construct_op->getResultId();
      builder_->getBuildPoint()->addInstruction(std::move(composite_construct_op));
    }
    builder_->createStore(position, position_ptr);

    // Write the point coordinates.
    if (output_point_coordinates_ != spv::NoResult) {
      builder_->createStore(builder_->createTriOp(spv::OpSelect, type_float2, point_vertex_positive,
                                                  const_float2_1, const_float2_0),
                            output_point_coordinates_);
    }

    // TODO(Triang3l): For points, handle ps_ucp_mode (take the guest clip space
    // coordinates instead of the host ones, calculate the distances to the user
    // clip planes, cull using the distance from the center for modes 0, 1 and
    // 2, cull and clip per-vertex for modes 2 and 3) in clip and cull
    // distances.
  } else {
    // Store the position converted to the host.
    spv::Id position;
    {
      // Bypass the `getNumTypeConstituents(typeId) == (int)constituents.size()`
      // assertion in createCompositeConstruct, OpCompositeConstruct can
      // construct vectors not only from scalars, but also from other vectors.
      std::unique_ptr<spv::Instruction> composite_construct_op = std::make_unique<spv::Instruction>(
          builder_->getUniqueId(), type_float4, spv::OpCompositeConstruct);
      composite_construct_op->addIdOperand(position_xyz);
      composite_construct_op->addIdOperand(position_w);
      position = composite_construct_op->getResultId();
      builder_->getBuildPoint()->addInstruction(std::move(composite_construct_op));
    }
    builder_->createStore(position, position_ptr);
  }
}

void SPIRVShaderTranslator::StartFragmentShaderBeforeMain() {
  Modification shader_modification = GetSPIRVShaderModification();

  if (edram_fragment_shader_interlock_) {
    builder_->addExtension("SPV_EXT_fragment_shader_interlock");

    // EDRAM buffer uint[].
    id_vector_temp_.clear();
    id_vector_temp_.push_back(builder_->makeRuntimeArray(type_uint));
    // Storage buffers have std430 packing, no padding to 4-component vectors.
    builder_->addDecoration(id_vector_temp_.back(), spv::DecorationArrayStride, sizeof(u32));
    spv::Id type_edram = builder_->makeStructType(id_vector_temp_, "XeEdram");
    builder_->addMemberName(type_edram, 0, "edram");
    builder_->addMemberDecoration(type_edram, 0, spv::DecorationCoherent);
    builder_->addMemberDecoration(type_edram, 0, spv::DecorationRestrict);
    builder_->addMemberDecoration(type_edram, 0, spv::DecorationOffset, 0);
    builder_->addDecoration(type_edram, features_.spirv_version >= spv::Spv_1_3
                                            ? spv::DecorationBlock
                                            : spv::DecorationBufferBlock);
    buffer_edram_ = builder_->createVariable(spv::NoPrecision,
                                             features_.spirv_version >= spv::Spv_1_3
                                                 ? spv::StorageClassStorageBuffer
                                                 : spv::StorageClassUniform,
                                             type_edram, "xe_edram");
    builder_->addDecoration(buffer_edram_, spv::DecorationDescriptorSet,
                            int(kDescriptorSetSharedMemoryAndEDRAM));
    builder_->addDecoration(buffer_edram_, spv::DecorationBinding, 2);
    if (features_.spirv_version >= spv::Spv_1_4) {
      main_interface_.push_back(buffer_edram_);
    }
  }

  if (edram_fragment_shader_interlock_ || IsZpdTotal()) {
    // ZPD counter buffer uint[], for FSI and hybrid queries.
    id_vector_temp_.clear();
    id_vector_temp_.push_back(builder_->makeRuntimeArray(type_uint));
    builder_->addDecoration(id_vector_temp_.back(), spv::DecorationArrayStride, sizeof(u32));
    spv::Id type_zpd_counter = builder_->makeStructType(id_vector_temp_, "XeZPDCounter");
    builder_->addMemberName(type_zpd_counter, 0, "counter");
    builder_->addMemberDecoration(type_zpd_counter, 0, spv::DecorationCoherent);
    builder_->addMemberDecoration(type_zpd_counter, 0, spv::DecorationRestrict);
    builder_->addMemberDecoration(type_zpd_counter, 0, spv::DecorationOffset, 0);
    builder_->addDecoration(type_zpd_counter, features_.spirv_version >= spv::Spv_1_3
                                                  ? spv::DecorationBlock
                                                  : spv::DecorationBufferBlock);
    buffer_zpd_counter_ = builder_->createVariable(spv::NoPrecision,
                                                   features_.spirv_version >= spv::Spv_1_3
                                                       ? spv::StorageClassStorageBuffer
                                                       : spv::StorageClassUniform,
                                                   type_zpd_counter, "xe_zpd_counter");
    builder_->addDecoration(buffer_zpd_counter_, spv::DecorationDescriptorSet,
                            int(kDescriptorSetSharedMemoryAndEDRAM));
    builder_->addDecoration(buffer_zpd_counter_, spv::DecorationBinding, 1);
    if (features_.spirv_version >= spv::Spv_1_4) {
      main_interface_.push_back(buffer_zpd_counter_);
    }
  }

  bool param_gen_needed =
      !is_depth_only_fragment_shader_ && GetPsParamGenInterpolator() != UINT32_MAX;

  // A depth-only shader standing in for a pixel shader declares its inputs
  // unread so its signature rows match the previous stage's outputs.
  u32 input_location = 0;

  // Interpolator inputs.
  // When fragment_shader_barycentric is enabled, create per-vertex
  // interpolator arrays (float4[3]) with PerVertexKHR decoration for manual
  // barycentric interpolation. This works around Nvidia driver differences
  // in hardware interpolation that can cause noise artifacts in games that
  // do exact equality comparisons in shaders (e.g., Perfect Dark, Tenchu Z).
  // Skip barycentric for point primitives - barycentric coordinates are only
  // meaningful for triangles. A depth-only shader reads no inputs and plain
  // inputs take the same signature rows.
  bool use_barycentric_interpolation =
      precise_interpolation_ && features_.fragment_shader_barycentric &&
      !shader_modification.pixel.param_gen_point && !is_depth_only_fragment_shader_;
  if (use_barycentric_interpolation) {
    // Add extension and capability for barycentric interpolation.
    builder_->addExtension("SPV_KHR_fragment_shader_barycentric");
    builder_->addCapability(spv::CapabilityFragmentBarycentricKHR);

    // Create gl_BaryCoordKHR builtin input (float3).
    input_barycentric_coord_ = builder_->createVariable(spv::NoPrecision, spv::StorageClassInput,
                                                        type_float3, "gl_BaryCoordKHR");
    builder_->addDecoration(input_barycentric_coord_, spv::DecorationBuiltIn,
                            static_cast<int>(spv::BuiltInBaryCoordKHR));
    main_interface_.push_back(input_barycentric_coord_);

    // Create per-vertex interpolator inputs as float4[3] arrays with
    // PerVertexKHR decoration.
    spv::Id type_float4_array_3 =
        builder_->makeArrayType(type_float4, builder_->makeUintConstant(3), 0);
    u32 interpolators_remaining = GetModificationInterpolatorMask();
    u32 interpolator_index;
    while (rex::bit_scan_forward(interpolators_remaining, &interpolator_index)) {
      interpolators_remaining &= ~(UINT32_C(1) << interpolator_index);
      spv::Id interpolator_per_vertex = builder_->createVariable(
          spv::NoPrecision, spv::StorageClassInput, type_float4_array_3,
          std::format("xe_in_interpolator_{}_per_vertex", interpolator_index).c_str());
      input_interpolators_per_vertex_[interpolator_index] = interpolator_per_vertex;
      builder_->addDecoration(interpolator_per_vertex, spv::DecorationLocation,
                              int(input_location));
      builder_->addDecoration(interpolator_per_vertex, spv::DecorationPerVertexKHR);
      // Centroid can't be decorated here, the barycentrics are clamped to the
      // triangle in main instead.
      main_interface_.push_back(interpolator_per_vertex);
      ++input_location;
    }
  } else {
    // Standard hardware interpolation path.
    u32 interpolators_remaining = GetModificationInterpolatorMask();
    u32 interpolator_index;
    while (rex::bit_scan_forward(interpolators_remaining, &interpolator_index)) {
      interpolators_remaining &= ~(UINT32_C(1) << interpolator_index);
      spv::Id interpolator = builder_->createVariable(
          spv::NoPrecision, spv::StorageClassInput, type_float4,
          std::format("xe_in_interpolator_{}", interpolator_index).c_str());
      input_output_interpolators_[interpolator_index] = interpolator;
      builder_->addDecoration(interpolator, spv::DecorationLocation, int(input_location));
      if (shader_modification.pixel.interpolators_centroid & (UINT32_C(1) << interpolator_index)) {
        builder_->addDecoration(interpolator, spv::DecorationCentroid);
      }
      main_interface_.push_back(interpolator);
      ++input_location;
    }
  }

  // Point coordinate input.
  if (shader_modification.pixel.param_gen_point) {
    if (param_gen_needed || is_depth_only_fragment_shader_) {
      input_point_coordinates_ = builder_->createVariable(spv::NoPrecision, spv::StorageClassInput,
                                                          type_float2, "xe_in_point_coordinates");
      builder_->addDecoration(input_point_coordinates_, spv::DecorationLocation,
                              int(input_location));
      main_interface_.push_back(input_point_coordinates_);
    }
    ++input_location;
  }

  // Fragment coordinates.
  // FSI: Always needed for EDRAM offset calculation and depth derivatives.
  // param_gen: Needed for PsParamGen calculation.
  // FBO alpha-to-coverage: Needed for dithering pattern, but only when
  // alpha-to-coverage can actually run (no early fragment tests).
  // FBO float24 in-PS conversion of the rasterizer's depth: reads
  // gl_FragCoord.z
  // - and must do so per-sample for MSAA antialiasing of intersections.
  bool need_frag_coord =
      edram_fragment_shader_interlock_ || param_gen_needed || IsSampleRate() ||
      DSV_IsApplyingPolygonOffset() || IsGuestPixelCenterFetchNeeded() ||
      (!edram_fragment_shader_interlock_ && !is_depth_only_fragment_shader_ &&
       GetCurrentShader().IsColorTargetWritten(0) && !IsExecutionModeEarlyFragmentTests());
  if (need_frag_coord) {
    input_fragment_coordinates_ = builder_->createVariable(spv::NoPrecision, spv::StorageClassInput,
                                                           type_float4, "gl_FragCoord");
    builder_->addDecoration(input_fragment_coordinates_, spv::DecorationBuiltIn,
                            static_cast<int>(spv::BuiltIn::FragCoord));
    if (IsSampleRate()) {
      // Per the Vulkan spec, a Sample-decorated fragment input forces
      // per-sample shader invocation - no explicit sampleShadingEnable needed.
      builder_->addCapability(spv::CapabilitySampleRateShading);
      builder_->addDecoration(input_fragment_coordinates_, spv::DecorationSample);
    }
    main_interface_.push_back(input_fragment_coordinates_);
  }

  // Is front facing.
  if (edram_fragment_shader_interlock_ || DSV_IsApplyingPolygonOffset() ||
      (param_gen_needed && !GetSPIRVShaderModification().pixel.param_gen_point)) {
    input_front_facing_ = builder_->createVariable(spv::NoPrecision, spv::StorageClassInput,
                                                   type_bool, "gl_FrontFacing");
    builder_->addDecoration(input_front_facing_, spv::DecorationBuiltIn,
                            static_cast<int>(spv::BuiltIn::FrontFacing));
    main_interface_.push_back(input_front_facing_);
  }

  // Sample mask input.
  if (edram_fragment_shader_interlock_ || IsZpdTotal()) {
    // SampleMask depends on SampleRateShading in some SPIR-V revisions.
    builder_->addCapability(spv::CapabilitySampleRateShading);
    input_sample_mask_ = builder_->createVariable(
        spv::NoPrecision, spv::StorageClassInput,
        builder_->makeArrayType(type_int, builder_->makeUintConstant(1), 0), "gl_SampleMaskIn");
    builder_->addDecoration(input_sample_mask_, spv::DecorationFlat);
    builder_->addDecoration(input_sample_mask_, spv::DecorationBuiltIn,
                            static_cast<int>(spv::BuiltIn::SampleMask));
    main_interface_.push_back(input_sample_mask_);
  }

  if (!is_depth_only_fragment_shader_) {
    // Framebuffer color attachment outputs (FBO path only).
    // For FBO, we create Output variables here and Function-scoped variables
    // in StartFragmentShaderInMain. The Function-scoped variables are used
    // throughout the shader (so we can read them for alpha test), and copied
    // to the Output variables at the end.
    if (!edram_fragment_shader_interlock_) {
      std::ranges::fill(output_fragment_data_, spv::NoResult);
      static const char* const kFragmentDataOutputNames[] = {
          "xe_out_fragment_data_0",
          "xe_out_fragment_data_1",
          "xe_out_fragment_data_2",
          "xe_out_fragment_data_3",
      };
      // Only create outputs for color targets that are both written by the
      // shader and actually bound in the render pass.
      Modification rt_shader_modification = GetHostRtShaderModification();
      u32 color_targets_remaining = GetCurrentShader().GetWritesColorTargets() &
                                    rt_shader_modification.pixel.color_targets_used;
      u32 color_target_index;
      while (rex::bit_scan_forward(color_targets_remaining, &color_target_index)) {
        color_targets_remaining &= ~(UINT32_C(1) << color_target_index);
        spv::Id output_fragment_data_rt =
            builder_->createVariable(spv::NoPrecision, spv::StorageClassOutput, type_float4,
                                     kFragmentDataOutputNames[color_target_index]);
        output_fragment_data_[color_target_index] = output_fragment_data_rt;
        builder_->addDecoration(output_fragment_data_rt, spv::DecorationLocation,
                                int(color_target_index));
        // Make invariant as pixel shaders may be used for various precise
        // computations.
        builder_->addDecoration(output_fragment_data_rt, spv::DecorationInvariant);
        main_interface_.push_back(output_fragment_data_rt);
      }
    }
  }

  // FBO fragment depth output. Used for guest oDepth, float24 conversion, and
  // the narrow host RT decal path. FSI manages depth in EDRAM instead.
  if (!edram_fragment_shader_interlock_ &&
      (GetCurrentShader().IsDepthWritten() || DSV_IsWritingFloat24Depth() ||
       DSV_IsApplyingPolygonOffset())) {
    output_fragment_depth_ = builder_->createVariable(spv::NoPrecision, spv::StorageClassOutput,
                                                      type_float, "gl_FragDepth");
    builder_->addDecoration(output_fragment_depth_, spv::DecorationBuiltIn,
                            static_cast<int>(spv::BuiltIn::FragDepth));
    builder_->addDecoration(output_fragment_depth_, spv::DecorationInvariant);
    main_interface_.push_back(output_fragment_depth_);
  }

  // Sample mask output for alpha-to-coverage.
  // Only needed for non-FSI mode. FSI uses main_fsi_sample_mask_ instead.
  output_fragment_sample_mask_ = spv::NoResult;
  if (!edram_fragment_shader_interlock_ && !is_depth_only_fragment_shader_) {
    // gl_SampleMask is an array of int in SPIR-V.
    spv::Id type_sample_mask_array =
        builder_->makeArrayType(type_int, builder_->makeUintConstant(1), 0);
    output_fragment_sample_mask_ = builder_->createVariable(
        spv::NoPrecision, spv::StorageClassOutput, type_sample_mask_array, "gl_SampleMask");
    builder_->addDecoration(output_fragment_sample_mask_, spv::DecorationBuiltIn,
                            static_cast<int>(spv::BuiltIn::SampleMask));
    main_interface_.push_back(output_fragment_sample_mask_);
  }
}

void SPIRVShaderTranslator::StartFragmentShaderInMain() {
  // TODO(Triang3l): With sample shading (for depth format conversion) only
  // for the bottom-right sample (unlike in Direct3D, the sample mask input
  // doesn't include covered samples of the primitive that correspond to other
  // invocations, so use the sample that's the most friendly to the half-pixel
  // offset).

  // The ZPD Total counter tracks coverage entering the shader until all
  // pre-depth/stencil tests finish dropping samples.
  var_main_zpd_coverage_ = spv::NoResult;
  if (IsZpdTotal()) {
    REX_ASSERT(input_sample_mask_ != spv::NoResult);
    if (features_.demote_to_helper_invocation) {
      builder_->addExtension("SPV_EXT_demote_to_helper_invocation");
      builder_->addCapability(spv::CapabilityDemoteToHelperInvocationEXT);
    }
    var_main_zpd_coverage_ = builder_->createVariable(spv::NoPrecision, spv::StorageClassFunction,
                                                      type_uint, "xe_var_zpd_coverage");
    id_vector_temp_.clear();
    id_vector_temp_.push_back(const_int_0_);
    spv::Id sample_mask_element =
        builder_->createAccessChain(spv::StorageClassInput, input_sample_mask_, id_vector_temp_);
    builder_->createStore(
        builder_->createUnaryOp(spv::OpBitcast, type_uint,
                                builder_->createLoad(sample_mask_element, spv::NoPrecision)),
        var_main_zpd_coverage_);
  }

  // Set up pixel killing from within the translated shader without affecting
  // the control flow (unlike with OpKill), similarly to how pixel killing works
  // on the Xenos, and also keeping a single critical section exit and return
  // for safety across different Vulkan implementations with fragment shader
  // interlock.
  if (GetCurrentShader().DoesKillPixels()) {
    if (features_.demote_to_helper_invocation) {
      // TODO(Triang3l): Promoted to SPIR-V 1.6 - don't add the extension there.
      builder_->addExtension("SPV_EXT_demote_to_helper_invocation");
      builder_->addCapability(spv::CapabilityDemoteToHelperInvocationEXT);
    } else {
      var_main_kill_pixel_ =
          builder_->createVariable(spv::NoPrecision, spv::StorageClassFunction, type_bool,
                                   "xe_var_kill_pixel", builder_->makeBoolConstant(false));
    }
    // For killing with fragment shader interlock when demotion is supported,
    // using OpIsHelperInvocationEXT to avoid allocating a variable in addition
    // to the execution mask GPUs naturally have.
  }

  // Initialize color output variables as Function-scoped for both FSI and FBO.
  // For FBO, this allows reading the color values back (e.g., for alpha test),
  // which isn't possible with Output storage class. The values are copied to
  // the actual Output variables at the end of the shader for FBO.
  std::ranges::fill(output_or_var_fragment_data_, spv::NoResult);
  var_main_fsi_color_written_ = spv::NoResult;
  u32 color_targets_written = GetCurrentShader().GetWritesColorTargets();
  if (color_targets_written && !is_depth_only_fragment_shader_) {
    static const char* const kFragmentDataVariableNames[] = {
        "xe_var_fragment_data_0",
        "xe_var_fragment_data_1",
        "xe_var_fragment_data_2",
        "xe_var_fragment_data_3",
    };
    u32 color_targets_remaining = color_targets_written;
    u32 color_target_index;
    while (rex::bit_scan_forward(color_targets_remaining, &color_target_index)) {
      color_targets_remaining &= ~(UINT32_C(1) << color_target_index);
      output_or_var_fragment_data_[color_target_index] =
          builder_->createVariable(spv::NoPrecision, spv::StorageClassFunction, type_float4,
                                   kFragmentDataVariableNames[color_target_index], const_float4_0);
    }
    // Color write tracking for both FSI and FBO paths.
    // This is used to conditionally skip alpha test / alpha-to-coverage if
    // render target 0 wasn't written on the execution path.
    var_main_fsi_color_written_ =
        builder_->createVariable(spv::NoPrecision, spv::StorageClassFunction, type_uint,
                                 "xe_var_color_written", const_uint_0_);
  }

  // Staging variable for guest oDepth writes.
  // Created whenever the shader uses oDepth:
  //   * FSI reads it during its EDRAM depth write inside the interlock.
  //   * FBO copies it to gl_FragDepth at the end of the shader.
  if (GetCurrentShader().IsDepthWritten()) {
    output_or_var_fragment_depth_ =
        builder_->createVariable(spv::NoPrecision, spv::StorageClassFunction, type_float,
                                 "xe_var_fragment_depth", const_float_0);
  }

  if (DSV_IsApplyingPolygonOffset() ||
      (edram_fragment_shader_interlock_ && !GetCurrentShader().IsDepthWritten())) {
    // The decal path needs the original triangle depth slope, not the slope of
    // whichever lanes survive guest control flow or kill. The late FSI depth /
    // stencil test may run in the branch on main_fsi_sample_mask_ != 0, where
    // the lanes outside the coverage are inactive, so take it here for FSI too.
    REX_ASSERT(input_fragment_coordinates_ != spv::NoResult);
    id_vector_temp_.clear();
    id_vector_temp_.push_back(builder_->makeIntConstant(2));
    main_fbo_depth_unbiased_ = builder_->createLoad(
        builder_->createAccessChain(spv::StorageClassInput, input_fragment_coordinates_,
                                    id_vector_temp_),
        spv::NoPrecision);
    builder_->addCapability(spv::CapabilityDerivativeControl);
    main_fbo_depth_derivatives_[0] =
        builder_->createUnaryOp(spv::OpDPdxCoarse, type_float, main_fbo_depth_unbiased_);
    main_fbo_depth_derivatives_[1] =
        builder_->createUnaryOp(spv::OpDPdyCoarse, type_float, main_fbo_depth_unbiased_);
  }

  if (edram_fragment_shader_interlock_ && FSIIsDepthStencilEarly()) {
    FSILoadSampleMask();
    FSILoadEDRAMOffsets();
    builder_->createNoResultOp(spv::OpBeginInvocationInterlockEXT);
    FSIDepthStencilTest(false);
    if (zpd_full_counters_) {
      // Failed samples never reach the end of an early-tested shader, so
      // they're counted here before the quad can be discarded. Not deferred,
      // as a guest kill may still demote the invocation to a helper, whose
      // atomics have no effect.
      FSI_AddMSAASamplesToZPD(false, true, false);
    }
    if (!is_depth_only_fragment_shader_) {
      // Skip the rest of the shader if the whole quad (due to derivatives) has
      // failed the depth / stencil test, and there are no depth and stencil
      // values to conditionally write after running the shader to check if
      // samples don't additionally need to be discarded.
      spv::Id quad_needs_execution =
          builder_->createBinOp(spv::OpINotEqual, type_bool, main_fsi_sample_mask_, const_uint_0_);
      // TODO(Triang3l): Use GroupNonUniformQuad operations where supported.
      // If none of the pixels in the quad passed the depth / stencil test, the
      // value of (any samples covered ? 1.0f : 0.0f) for the current pixel will
      // be 0.0f, and since it will be 0.0f in other pixels too, the derivatives
      // will be zero as well.
      builder_->addCapability(spv::CapabilityDerivativeControl);
      // Query the horizontally adjacent pixel.
      quad_needs_execution = builder_->createBinOp(
          spv::OpLogicalOr, type_bool, quad_needs_execution,
          builder_->createBinOp(
              spv::OpFOrdNotEqual, type_bool,
              builder_->createUnaryOp(
                  spv::OpDPdxFine, type_float,
                  builder_->createTriOp(spv::OpSelect, type_float, quad_needs_execution,
                                        const_float_1, const_float_0)),
              const_float_0));
      // Query the vertically adjacent pair of pixels.
      quad_needs_execution = builder_->createBinOp(
          spv::OpLogicalOr, type_bool, quad_needs_execution,
          builder_->createBinOp(
              spv::OpFOrdNotEqual, type_bool,
              builder_->createUnaryOp(
                  spv::OpDPdyCoarse, type_float,
                  builder_->createTriOp(spv::OpSelect, type_float, quad_needs_execution,
                                        const_float_1, const_float_0)),
              const_float_0));
      spv::Block& main_fsi_early_depth_stencil_execute_quad = builder_->makeNewBlock();
      main_fsi_early_depth_stencil_execute_quad_merge_ = &builder_->makeNewBlock();
      builder_->createSelectionMerge(main_fsi_early_depth_stencil_execute_quad_merge_,
                                     spv::SelectionControlDontFlattenMask);
      builder_->createConditionalBranch(quad_needs_execution,
                                        &main_fsi_early_depth_stencil_execute_quad,
                                        main_fsi_early_depth_stencil_execute_quad_merge_);
      builder_->setBuildPoint(&main_fsi_early_depth_stencil_execute_quad);
    }
  }

  if (is_depth_only_fragment_shader_) {
    return;
  }

  u32 param_gen_interpolator = GetPsParamGenInterpolator();

  // Zero general-purpose registers to prevent crashes when the game
  // references them after only initializing them conditionally, and copy
  // interpolants to GPRs.
  u32 interpolator_mask = GetModificationInterpolatorMask();

  // When barycentric interpolation is enabled, manually compute interpolated
  // values using barycentric coordinates to avoid Nvidia driver interpolation
  // differences. Skip for point primitives since barycentric coordinates are
  // only meaningful for triangles.
  Modification shader_modification = GetSPIRVShaderModification();
  bool use_barycentric_interpolation = precise_interpolation_ &&
                                       features_.fragment_shader_barycentric &&
                                       !shader_modification.pixel.param_gen_point;
  // Barycentric weights splatted to float4 for interpolation.
  // Using only bary.y and bary.z since we anchor on v0 (bary.x = 1 - y - z).
  spv::Id bary_y_vec4 = spv::NoResult;
  spv::Id bary_z_vec4 = spv::NoResult;
  spv::Id bary_centroid_y_vec4 = spv::NoResult;
  spv::Id bary_centroid_z_vec4 = spv::NoResult;
  if (use_barycentric_interpolation && interpolator_mask) {
    // Load barycentric coordinates once for all interpolators.
    spv::Id barycentric_coords = builder_->createLoad(input_barycentric_coord_, spv::NoPrecision);

    // Extract and smear bary.y and bary.z to float4 for vectorized ops.
    // We don't need bary.x since we use v0 as anchor (AMD-style interpolation).
    spv::Id bary_y = builder_->createCompositeExtract(barycentric_coords, type_float, 1);
    spv::Id bary_z = builder_->createCompositeExtract(barycentric_coords, type_float, 2);
    id_vector_inner_temp_.clear();
    id_vector_inner_temp_.push_back(bary_y);
    id_vector_inner_temp_.push_back(bary_y);
    id_vector_inner_temp_.push_back(bary_y);
    id_vector_inner_temp_.push_back(bary_y);
    bary_y_vec4 = builder_->createCompositeConstruct(type_float4, id_vector_inner_temp_);
    id_vector_inner_temp_.clear();
    id_vector_inner_temp_.push_back(bary_z);
    id_vector_inner_temp_.push_back(bary_z);
    id_vector_inner_temp_.push_back(bary_z);
    id_vector_inner_temp_.push_back(bary_z);
    bary_z_vec4 = builder_->createCompositeConstruct(type_float4, id_vector_inner_temp_);

    // A shader can only have one barycentric input, at the center here, so
    // centroid interpolators clamp the weights to the triangle rather than
    // extrapolate past its edges. Inside it, the weights are used as they are.
    if (shader_modification.pixel.interpolators_centroid & interpolator_mask) {
      std::array<spv::Id, 3> bary;
      std::array<spv::Id, 3> bary_clamped;
      spv::Id bary_outside = spv::NoResult;
      for (u32 i = 0; i < 3; ++i) {
        bary[i] = builder_->createCompositeExtract(barycentric_coords, type_float, i);
        bary_clamped[i] = builder_->CreateBinBuiltinCall(type_float, ext_inst_glsl_std_450_,
                                                         GLSLstd450FMax, bary[i], const_float_0);
        spv::Id bary_negative =
            builder_->createBinOp(spv::OpFOrdLessThan, type_bool, bary[i], const_float_0);
        bary_outside =
            bary_outside != spv::NoResult
                ? builder_->createBinOp(spv::OpLogicalOr, type_bool, bary_outside, bary_negative)
                : bary_negative;
      }
      spv::Id bary_clamped_sum = builder_->createBinOp(
          spv::OpFAdd, type_float,
          builder_->createBinOp(spv::OpFAdd, type_float, bary_clamped[0], bary_clamped[1]),
          bary_clamped[2]);
      std::array<spv::Id, 2> bary_centroid_vec4;
      for (u32 i = 0; i < 2; ++i) {
        id_vector_inner_temp_.clear();
        id_vector_inner_temp_.resize(
            4, builder_->createTriOp(spv::OpSelect, type_float, bary_outside,
                                     builder_->createBinOp(spv::OpFDiv, type_float,
                                                           bary_clamped[1 + i], bary_clamped_sum),
                                     bary[1 + i]));
        bary_centroid_vec4[i] =
            builder_->createCompositeConstruct(type_float4, id_vector_inner_temp_);
      }
      bary_centroid_y_vec4 = bary_centroid_vec4[0];
      bary_centroid_z_vec4 = bary_centroid_vec4[1];
    }
  }

  // The Xenos samples a pixel once, at its center. With resolution scaling, the
  // host pixels are up to (scale - 1) / (2 * scale) guest pixels away from it,
  // which with a coordinate bias the guest was fine with, such as the quarter
  // texel in 43430814's GPU animation passes, makes point sampled fetches read
  // the neighbor texel. Over at most (scale - 1) / 2 host pixels, interpolants
  // are close enough to affine for the derivatives to give their value at the
  // guest pixel center.
  spv::Id guest_pixel_center_offsets[2] = {};
  bool guest_pixel_center_fetch = IsGuestPixelCenterFetchNeeded();
  if (guest_pixel_center_fetch) {
    REX_ASSERT(input_fragment_coordinates_ != spv::NoResult);
    u32 pixel_scales[] = {GetCurrentDrawResolutionScaleX(), GetCurrentDrawResolutionScaleY()};
    for (u32 i = 0; i < 2; ++i) {
      if (pixel_scales[i] <= 1) {
        guest_pixel_center_offsets[i] = const_float_0;
        continue;
      }
      id_vector_temp_.clear();
      id_vector_temp_.push_back(builder_->makeIntConstant(int(i)));
      spv::Id host_position = builder_->createLoad(
          builder_->createAccessChain(spv::StorageClassInput, input_fragment_coordinates_,
                                      id_vector_temp_),
          spv::NoPrecision);
      spv::Id pixel_scale = builder_->makeFloatConstant(float(pixel_scales[i]));
      // (floor(position / scale) + 0.5) * scale - position.
      spv::Id guest_center = builder_->CreateNoContractionBinOp(
          spv::OpFMul, type_float,
          builder_->CreateNoContractionBinOp(
              spv::OpFAdd, type_float,
              builder_->CreateUnaryBuiltinCall(
                  type_float, ext_inst_glsl_std_450_, GLSLstd450Floor,
                  builder_->CreateNoContractionBinOp(spv::OpFDiv, type_float, host_position,
                                                     pixel_scale)),
              builder_->makeFloatConstant(0.5f)),
          pixel_scale);
      guest_pixel_center_offsets[i] =
          builder_->CreateNoContractionBinOp(spv::OpFSub, type_float, guest_center, host_position);
    }
  }

  for (u32 i = 0; i < GetRegisterCount(); ++i) {
    if (i == param_gen_interpolator) {
      continue;
    }
    id_vector_temp_.clear();
    id_vector_temp_.push_back(builder_->makeIntConstant(int(i)));

    spv::Id interpolated_value;
    if (i < xenos::kMaxInterpolators && (interpolator_mask & (UINT32_C(1) << i))) {
      if (use_barycentric_interpolation) {
        // AMD-style barycentric interpolation using v0 as anchor.
        // This matches real AMD GPU hardware (V_INTERP_P1_F32/V_INTERP_P2_F32):
        //   result = v0 + (v1 - v0) * bary.y + (v2 - v0) * bary.z
        //
        // Since bary.x + bary.y + bary.z = 1, this is equivalent to:
        //   result = v0 * bary.x + v1 * bary.y + v2 * bary.z
        //
        // When v0 = v1 = v2 = V:
        //   (v1 - v0) = 0, (v2 - v0) = 0, result = v0 = V (exact)
        //
        // This avoids floating-point precision issues that cause noise
        // artifacts on Nvidia GPUs when games do exact equality comparisons.
        spv::Id per_vertex_array = input_interpolators_per_vertex_[i];

        // Load per-vertex values (vertex 0, 1, 2).
        id_vector_inner_temp_.clear();
        id_vector_inner_temp_.push_back(builder_->makeIntConstant(0));
        spv::Id v0 = builder_->createLoad(
            builder_->createAccessChain(spv::StorageClassInput, per_vertex_array,
                                        id_vector_inner_temp_),
            spv::NoPrecision);
        id_vector_inner_temp_.clear();
        id_vector_inner_temp_.push_back(builder_->makeIntConstant(1));
        spv::Id v1 = builder_->createLoad(
            builder_->createAccessChain(spv::StorageClassInput, per_vertex_array,
                                        id_vector_inner_temp_),
            spv::NoPrecision);
        id_vector_inner_temp_.clear();
        id_vector_inner_temp_.push_back(builder_->makeIntConstant(2));
        spv::Id v2 = builder_->createLoad(
            builder_->createAccessChain(spv::StorageClassInput, per_vertex_array,
                                        id_vector_inner_temp_),
            spv::NoPrecision);

        // Compute deltas from v0 (anchor vertex).
        spv::Id d1 = builder_->createBinOp(spv::OpFSub, type_float4, v1, v0);
        spv::Id d2 = builder_->createBinOp(spv::OpFSub, type_float4, v2, v0);

        // Compute: v0 + d1*bary.y + d2*bary.z
        bool centroid =
            (shader_modification.pixel.interpolators_centroid & (UINT32_C(1) << i)) != 0;
        spv::Id term1 = builder_->createBinOp(spv::OpFMul, type_float4, d1,
                                              centroid ? bary_centroid_y_vec4 : bary_y_vec4);
        spv::Id term2 = builder_->createBinOp(spv::OpFMul, type_float4, d2,
                                              centroid ? bary_centroid_z_vec4 : bary_z_vec4);
        spv::Id sum_terms = builder_->createBinOp(spv::OpFAdd, type_float4, term1, term2);
        interpolated_value = builder_->createBinOp(spv::OpFAdd, type_float4, v0, sum_terms);
      } else {
        // Standard hardware interpolation path.
        interpolated_value = builder_->createLoad(input_output_interpolators_[i], spv::NoPrecision);
      }
      if (guest_pixel_center_fetch &&
          (GetCurrentShader().point_fetch_coordinate_registers() & (UINT32_C(1) << i))) {
        spv::Id guest_center_delta = builder_->CreateNoContractionBinOp(
            spv::OpFAdd, type_float4,
            builder_->CreateNoContractionBinOp(
                spv::OpVectorTimesScalar, type_float4,
                builder_->createUnaryOp(spv::OpDPdx, type_float4, interpolated_value),
                guest_pixel_center_offsets[0]),
            builder_->CreateNoContractionBinOp(
                spv::OpVectorTimesScalar, type_float4,
                builder_->createUnaryOp(spv::OpDPdy, type_float4, interpolated_value),
                guest_pixel_center_offsets[1]));
        var_main_interpolator_guest_center_deltas_[i] =
            builder_->createVariable(spv::NoPrecision, spv::StorageClassFunction, type_float4,
                                     "xe_var_interpolator_guest_center_delta");
        builder_->createStore(guest_center_delta, var_main_interpolator_guest_center_deltas_[i]);
        main_interpolators_unmodified_ |= UINT64_C(0b1111) << (i * 4);
      }
    } else {
      interpolated_value = const_float4_0;
    }

    builder_->createStore(interpolated_value,
                          builder_->createAccessChain(spv::StorageClassFunction,
                                                      var_main_registers_, id_vector_temp_));
  }

  // The beginning of the shader may be jumped back to.
  main_interpolators_unmodified_ &=
      ~GetCurrentShader().GetRegisterComponentsWrittenBeforeReentering(0);

  // Pixel parameters.
  if (param_gen_interpolator != UINT32_MAX) {
    Modification modification = GetSPIRVShaderModification();
    // Rounding the position down, and taking the absolute value, so in case the
    // host GPU for some reason has quads used for derivative calculation at odd
    // locations, the left and top edges will have correct derivative magnitude
    // and LODs.
    // Assuming that if PsParamGen is needed at all, param_gen_point is always
    // set for point primitives, and is always disabled for other primitive
    // types.
    // OpFNegate requires sign bit flipping even for 0.0 (in this case, the
    // first column or row of pixels) only since SPIR-V 1.5 revision 2 (not the
    // base 1.5).
    // TODO(Triang3l): When SPIR-V 1.6 is used in Xenia, see if OpFNegate can be
    // used there, should be cheaper because it may be implemented as a hardware
    // instruction modifier, though it respects the rule for subnormal numbers -
    // see the actual hardware instructions in both OpBitwiseXor and OpFNegate
    // cases.
    spv::Id const_sign_bit = builder_->makeUintConstant(UINT32_C(1) << 31);
    // Add the window offset back when it's carried in the EDRAM bases.
    // PsParamGen includes it.
    id_vector_temp_.clear();
    id_vector_temp_.push_back(builder_->makeIntConstant(kSystemConstantParamGenWindowOffset));
    spv::Id param_gen_window_offset = builder_->createLoad(
        builder_->createAccessChain(spv::StorageClassUniform, uniform_system_constants_,
                                    id_vector_temp_),
        spv::NoPrecision);
    // X - pixel X .0 in the magnitude, is back-facing in the sign bit.
    REX_ASSERT(input_fragment_coordinates_ != spv::NoResult);
    id_vector_temp_.clear();
    id_vector_temp_.push_back(const_int_0_);
    spv::Id param_gen_x = builder_->CreateUnaryBuiltinCall(
        type_float, ext_inst_glsl_std_450_, GLSLstd450FAbs,
        builder_->CreateUnaryBuiltinCall(
            type_float, ext_inst_glsl_std_450_, GLSLstd450Floor,
            builder_->createLoad(
                builder_->createAccessChain(spv::StorageClassInput, input_fragment_coordinates_,
                                            id_vector_temp_),
                spv::NoPrecision)));
    // Apply resolution scale inversion after truncating.
    if (GetCurrentDrawResolutionScaleX() > 1) {
      param_gen_x = builder_->createBinOp(
          spv::OpFMul, type_float, param_gen_x,
          builder_->makeFloatConstant(1.0f / float(GetCurrentDrawResolutionScaleX())));
    }
    param_gen_x = builder_->createBinOp(
        spv::OpFAdd, type_float, param_gen_x,
        builder_->createCompositeExtract(param_gen_window_offset, type_float, 0));
    if (!modification.pixel.param_gen_point) {
      REX_ASSERT(input_front_facing_ != spv::NoResult);
      param_gen_x = builder_->createTriOp(
          spv::OpSelect, type_float,
          builder_->createBinOp(
              spv::OpLogicalOr, type_bool,
              builder_->createBinOp(
                  spv::OpIEqual, type_bool,
                  builder_->createBinOp(spv::OpBitwiseAnd, type_uint, main_system_constant_flags_,
                                        builder_->makeUintConstant(kSysFlag_PrimitivePolygonal)),
                  const_uint_0_),
              builder_->createLoad(input_front_facing_, spv::NoPrecision)),
          param_gen_x,
          builder_->createUnaryOp(
              spv::OpBitcast, type_float,
              builder_->createBinOp(spv::OpBitwiseXor, type_uint,
                                    builder_->createUnaryOp(spv::OpBitcast, type_uint, param_gen_x),
                                    const_sign_bit)));
    }
    // Y - pixel Y .0 in the magnitude, is point in the sign bit.
    id_vector_temp_.clear();
    id_vector_temp_.push_back(builder_->makeIntConstant(1));
    spv::Id param_gen_y = builder_->CreateUnaryBuiltinCall(
        type_float, ext_inst_glsl_std_450_, GLSLstd450FAbs,
        builder_->CreateUnaryBuiltinCall(
            type_float, ext_inst_glsl_std_450_, GLSLstd450Floor,
            builder_->createLoad(
                builder_->createAccessChain(spv::StorageClassInput, input_fragment_coordinates_,
                                            id_vector_temp_),
                spv::NoPrecision)));
    // Apply resolution scale inversion after truncating.
    if (GetCurrentDrawResolutionScaleY() > 1) {
      param_gen_y = builder_->createBinOp(
          spv::OpFMul, type_float, param_gen_y,
          builder_->makeFloatConstant(1.0f / float(GetCurrentDrawResolutionScaleY())));
    }
    param_gen_y = builder_->createBinOp(
        spv::OpFAdd, type_float, param_gen_y,
        builder_->createCompositeExtract(param_gen_window_offset, type_float, 1));
    if (modification.pixel.param_gen_point) {
      param_gen_y = builder_->createUnaryOp(
          spv::OpBitcast, type_float,
          builder_->createBinOp(spv::OpBitwiseXor, type_uint,
                                builder_->createUnaryOp(spv::OpBitcast, type_uint, param_gen_y),
                                const_sign_bit));
    }
    // Z - point S in the magnitude, is line in the sign bit.
    // W - point T in the magnitude.
    spv::Id param_gen_z, param_gen_w;
    if (modification.pixel.param_gen_point) {
      REX_ASSERT(input_point_coordinates_ != spv::NoResult);
      // Saturate to avoid negative point coordinates if the center of the pixel
      // is not covered, and extrapolation is done.
      spv::Id param_gen_point_coordinates = builder_->CreateTriBuiltinCall(
          type_float2, ext_inst_glsl_std_450_, GLSLstd450NClamp,
          builder_->createLoad(input_point_coordinates_, spv::NoPrecision), const_float2_0,
          const_float2_1);
      param_gen_z = builder_->createCompositeExtract(param_gen_point_coordinates, type_float, 0);
      param_gen_w = builder_->createCompositeExtract(param_gen_point_coordinates, type_float, 1);
    } else {
      param_gen_z = builder_->createUnaryOp(
          spv::OpBitcast, type_float,
          builder_->createTriOp(
              spv::OpSelect, type_uint,
              builder_->createBinOp(
                  spv::OpINotEqual, type_bool,
                  builder_->createBinOp(spv::OpBitwiseAnd, type_uint, main_system_constant_flags_,
                                        builder_->makeUintConstant(kSysFlag_PrimitiveLine)),
                  const_uint_0_),
              const_sign_bit, const_uint_0_));
      param_gen_w = const_float_0;
    }
    // Store the pixel parameters.
    id_vector_temp_.clear();
    id_vector_temp_.push_back(param_gen_x);
    id_vector_temp_.push_back(param_gen_y);
    id_vector_temp_.push_back(param_gen_z);
    id_vector_temp_.push_back(param_gen_w);
    spv::Id param_gen = builder_->createCompositeConstruct(type_float4, id_vector_temp_);
    id_vector_temp_.clear();
    id_vector_temp_.push_back(builder_->makeIntConstant(int(param_gen_interpolator)));
    builder_->createStore(
        param_gen, builder_->createAccessChain(spv::StorageClassFunction, var_main_registers_,
                                               id_vector_temp_));
  }
}

void SPIRVShaderTranslator::UpdateExecConditionals(ParsedExecInstruction::Type type,
                                                   u32 bool_constant_index, bool condition) {
  // Check if we can merge the new exec with the previous one, or the jump with
  // the previous exec. The instruction-level predicate check is also merged in
  // this case.
  if (type == ParsedExecInstruction::Type::kConditional) {
    // Can merge conditional with conditional, as long as the bool constant and
    // the expected values are the same.
    if (cf_exec_conditional_merge_ && cf_exec_bool_constant_or_predicate_ == bool_constant_index &&
        cf_exec_condition_ == condition) {
      return;
    }
  } else if (type == ParsedExecInstruction::Type::kPredicated) {
    // Can merge predicated with predicated if the conditions are the same and
    // the previous exec hasn't modified the predicate register.
    if (!cf_exec_predicate_written_ && cf_exec_conditional_merge_ &&
        cf_exec_bool_constant_or_predicate_ == kCFExecBoolConstantPredicate &&
        cf_exec_condition_ == condition) {
      return;
    }
  } else {
    // Can merge unconditional with unconditional.
    REX_ASSERT(type == ParsedExecInstruction::Type::kUnconditional);
    if (!cf_exec_conditional_merge_) {
      return;
    }
  }

  CloseExecConditionals();

  if (type == ParsedExecInstruction::Type::kUnconditional) {
    return;
  }

  StartNewBlockIfTerminated();
  spv::Id condition_id;
  if (type == ParsedExecInstruction::Type::kConditional) {
    id_vector_temp_.clear();
    // Bool constants (member 0).
    id_vector_temp_.push_back(const_int_0_);
    // 128-bit vector.
    id_vector_temp_.push_back(builder_->makeIntConstant(int(bool_constant_index >> 7)));
    // 32-bit scalar of a 128-bit vector.
    id_vector_temp_.push_back(builder_->makeIntConstant(int((bool_constant_index >> 5) & 3)));
    spv::Id bool_constant_scalar = builder_->createLoad(
        builder_->createAccessChain(spv::StorageClassUniform, uniform_bool_loop_constants_,
                                    id_vector_temp_),
        spv::NoPrecision);
    condition_id = builder_->createBinOp(
        spv::OpINotEqual, type_bool,
        builder_->createBinOp(spv::OpBitwiseAnd, type_uint, bool_constant_scalar,
                              builder_->makeUintConstant(u32(1) << (bool_constant_index & 31))),
        const_uint_0_);
    cf_exec_bool_constant_or_predicate_ = bool_constant_index;
  } else if (type == ParsedExecInstruction::Type::kPredicated) {
    condition_id = builder_->createLoad(var_main_predicate_, spv::NoPrecision);
    cf_exec_bool_constant_or_predicate_ = kCFExecBoolConstantPredicate;
  } else {
    REX_UNHANDLED_CASE(type);
    return;
  }
  cf_exec_condition_ = condition;
  cf_exec_conditional_merge_ =
      new spv::Block(builder_->getUniqueId(), builder_->getBuildPoint()->getParent());
  builder_->createSelectionMerge(cf_exec_conditional_merge_, spv::SelectionControlDontFlattenMask);
  spv::Block& inner_block = builder_->makeNewBlock();
  builder_->createConditionalBranch(condition_id,
                                    condition ? &inner_block : cf_exec_conditional_merge_,
                                    condition ? cf_exec_conditional_merge_ : &inner_block);
  builder_->setBuildPoint(&inner_block);
}

void SPIRVShaderTranslator::UpdateInstructionPredication(bool predicated, bool condition) {
  if (!predicated) {
    CloseInstructionPredication();
    return;
  }

  if (cf_instruction_predicate_merge_) {
    if (cf_instruction_predicate_condition_ == condition) {
      // Already in the needed instruction-level conditional.
      return;
    }
    CloseInstructionPredication();
  }

  // If the instruction predicate condition is the same as the exec predicate
  // condition, no need to open a check. However, if there was a `setp` prior
  // to this instruction, the predicate value now may be different than it was
  // in the beginning of the exec.
  if (!cf_exec_predicate_written_ && cf_exec_conditional_merge_ &&
      cf_exec_bool_constant_or_predicate_ == kCFExecBoolConstantPredicate &&
      cf_exec_condition_ == condition) {
    return;
  }

  cf_instruction_predicate_condition_ = condition;
  StartNewBlockIfTerminated();
  spv::Id predicate_id = builder_->createLoad(var_main_predicate_, spv::NoPrecision);
  spv::Block& predicated_block = builder_->makeNewBlock();
  cf_instruction_predicate_merge_ =
      new spv::Block(builder_->getUniqueId(), builder_->getBuildPoint()->getParent());
  builder_->createSelectionMerge(cf_instruction_predicate_merge_, spv::SelectionControlMaskNone);
  builder_->createConditionalBranch(
      predicate_id, condition ? &predicated_block : cf_instruction_predicate_merge_,
      condition ? cf_instruction_predicate_merge_ : &predicated_block);
  builder_->setBuildPoint(&predicated_block);
}

void SPIRVShaderTranslator::CloseInstructionPredication() {
  if (!cf_instruction_predicate_merge_) {
    return;
  }
  spv::Block& inner_block = *builder_->getBuildPoint();
  if (!inner_block.isTerminated()) {
    builder_->createBranch(cf_instruction_predicate_merge_);
  }
  inner_block.getParent().addBlock(cf_instruction_predicate_merge_);
  builder_->setBuildPoint(cf_instruction_predicate_merge_);
  cf_instruction_predicate_merge_ = nullptr;
}

void SPIRVShaderTranslator::CloseExecConditionals() {
  // Within the exec - instruction-level predicate check.
  CloseInstructionPredication();
  // Exec level.
  if (cf_exec_conditional_merge_) {
    spv::Block& inner_block = *builder_->getBuildPoint();
    if (!inner_block.isTerminated()) {
      builder_->createBranch(cf_exec_conditional_merge_);
    }
    inner_block.getParent().addBlock(cf_exec_conditional_merge_);
    builder_->setBuildPoint(cf_exec_conditional_merge_);
    cf_exec_conditional_merge_ = nullptr;
  }
  // Nothing relies on the predicate value being unchanged now.
  cf_exec_predicate_written_ = false;
}

spv::Id SPIRVShaderTranslator::GetStorageAddressingIndex(
    InstructionStorageAddressingMode addressing_mode, u32 storage_index, bool is_float_constant) {
  const Shader::ConstantRegisterMap& constant_register_map =
      GetCurrentShader().GetConstantRegisterMap();
  StartNewBlockIfTerminated();
  spv::Id base_pointer = spv::NoResult;
  switch (addressing_mode) {
    case InstructionStorageAddressingMode::kAbsolute: {
      u32 static_storage_index = storage_index;
      if (is_float_constant) {
        static_storage_index = constant_register_map.GetPackedFloatConstantIndex(storage_index);
        REX_ASSERT(static_storage_index != UINT32_MAX);
        if (static_storage_index == UINT32_MAX) {
          static_storage_index = 0;
        }
      }
      return builder_->makeIntConstant(int(static_storage_index));
    }
    case InstructionStorageAddressingMode::kAddressRegisterRelative:
      base_pointer = var_main_address_register_;
      break;
    case InstructionStorageAddressingMode::kLoopRelative:
      // Load X component.
      id_vector_inner_temp_.clear();
      id_vector_inner_temp_.push_back(const_int_0_);
      base_pointer = builder_->createAccessChain(spv::StorageClassFunction, var_main_loop_address_,
                                                 id_vector_inner_temp_);
      break;
  }
  REX_ASSERT(!is_float_constant || constant_register_map.float_dynamic_addressing);
  REX_ASSERT(base_pointer != spv::NoResult);
  spv::Id index = builder_->createLoad(base_pointer, spv::NoPrecision);
  if (storage_index) {
    index = builder_->createBinOp(spv::OpIAdd, type_int, index,
                                  builder_->makeIntConstant(int(storage_index)));
  }
  // a0 and aL are whatever the guest put there, so clamp to the array. Direct3D
  // 12 binds the float constants as a root CBV, which carries no size to bound
  // the read, unlike a Vulkan uniform buffer under robust buffer access.
  u32 index_count = is_float_constant ? constant_register_map.float_count : GetRegisterCount();
  if (index_count) {
    index = builder_->CreateTriBuiltinCall(type_int, ext_inst_glsl_std_450_, GLSLstd450SClamp,
                                           index, const_int_0_,
                                           builder_->makeIntConstant(int(index_count - 1)));
  }
  return index;
}

spv::Id SPIRVShaderTranslator::LoadOperandStorage(const InstructionOperand& operand) {
  spv::Id index =
      GetStorageAddressingIndex(operand.storage_addressing_mode, operand.storage_index,
                                operand.storage_source == InstructionStorageSource::kConstantFloat);
  StartNewBlockIfTerminated();
  spv::Id vec4_pointer = spv::NoResult;
  switch (operand.storage_source) {
    case InstructionStorageSource::kRegister:
      REX_ASSERT(var_main_registers_ != spv::NoResult);
      id_vector_inner_temp_.clear();
      // Array element.
      id_vector_inner_temp_.push_back(index);
      vec4_pointer = builder_->createAccessChain(spv::StorageClassFunction, var_main_registers_,
                                                 id_vector_inner_temp_);
      break;
    case InstructionStorageSource::kConstantFloat:
      REX_ASSERT(uniform_float_constants_ != spv::NoResult);
      id_vector_inner_temp_.clear();
      // The first and the only structure member.
      id_vector_inner_temp_.push_back(const_int_0_);
      // Array element.
      id_vector_inner_temp_.push_back(index);
      vec4_pointer = builder_->createAccessChain(spv::StorageClassUniform, uniform_float_constants_,
                                                 id_vector_inner_temp_);
      break;
    default:
      REX_UNHANDLED_CASE(operand.storage_source);
  }
  REX_ASSERT(vec4_pointer != spv::NoResult);
  return builder_->createLoad(vec4_pointer, spv::NoPrecision);
}

spv::Id SPIRVShaderTranslator::ApplyOperandModifiers(spv::Id operand_value,
                                                     const InstructionOperand& original_operand,
                                                     bool invert_negate, bool force_absolute) {
  spv::Id type = builder_->getTypeId(operand_value);
  REX_ASSERT(type != spv::NoType);
  if (type == spv::NoType) {
    return operand_value;
  }
  if (original_operand.is_absolute_value || force_absolute) {
    StartNewBlockIfTerminated();
    operand_value = builder_->CreateUnaryBuiltinCall(type, ext_inst_glsl_std_450_, GLSLstd450FAbs,
                                                     operand_value);
  }
  if (original_operand.is_negated != invert_negate) {
    StartNewBlockIfTerminated();
    operand_value = builder_->CreateNoContractionUnaryOp(spv::OpFNegate, type, operand_value);
  }
  return operand_value;
}

spv::Id SPIRVShaderTranslator::GetUnmodifiedOperandComponents(
    spv::Id operand_storage, const InstructionOperand& original_operand, u32 components) {
  REX_ASSERT(components);
  if (!components) {
    return spv::NoResult;
  }
  REX_ASSERT(components <= 0b1111);
  if (components == 0b1111 && original_operand.IsStandardSwizzle()) {
    return operand_storage;
  }
  StartNewBlockIfTerminated();
  u32 component_count = rex::BitCount(components);
  if (component_count == 1) {
    u32 scalar_index;
    rex::bit_scan_forward(components, &scalar_index);
    return builder_->createCompositeExtract(
        operand_storage, type_float,
        static_cast<unsigned int>(original_operand.GetComponent(scalar_index)) -
            static_cast<unsigned int>(SwizzleSource::kX));
  }
  uint_vector_inner_temp_.clear();
  u32 components_remaining = components;
  u32 component_index;
  while (rex::bit_scan_forward(components_remaining, &component_index)) {
    components_remaining &= ~(u32(1) << component_index);
    uint_vector_inner_temp_.push_back(
        static_cast<unsigned int>(original_operand.GetComponent(component_index)) -
        static_cast<unsigned int>(SwizzleSource::kX));
  }
  return builder_->createRvalueSwizzle(spv::NoPrecision, type_float_vectors[component_count - 1],
                                       operand_storage, uint_vector_inner_temp_);
}

void SPIRVShaderTranslator::GetOperandScalarXY(spv::Id operand_storage,
                                               const InstructionOperand& original_operand,
                                               spv::Id& a_out, spv::Id& b_out, bool invert_negate,
                                               bool force_absolute) {
  spv::Id a = GetOperandComponents(operand_storage, original_operand, 0b0001, invert_negate,
                                   force_absolute);
  a_out = a;
  b_out = original_operand.GetComponent(0) != original_operand.GetComponent(1)
              ? GetOperandComponents(operand_storage, original_operand, 0b0010, invert_negate,
                                     force_absolute)
              : a;
}

spv::Id SPIRVShaderTranslator::GetAbsoluteOperand(spv::Id operand_storage,
                                                  const InstructionOperand& original_operand) {
  if (original_operand.is_absolute_value && !original_operand.is_negated) {
    return operand_storage;
  }
  StartNewBlockIfTerminated();
  return builder_->CreateUnaryBuiltinCall(builder_->getTypeId(operand_storage),
                                          ext_inst_glsl_std_450_, GLSLstd450FAbs, operand_storage);
}

void SPIRVShaderTranslator::StoreResult(const InstructionResult& result, spv::Id value) {
  u32 used_write_mask = result.GetUsedWriteMask();
  if (!used_write_mask) {
    return;
  }

  if (result.storage_target == InstructionStorageTarget::kRegister) {
    if (result.storage_addressing_mode == InstructionStorageAddressingMode::kAbsolute) {
      if (result.storage_index < xenos::kMaxInterpolators) {
        main_interpolators_unmodified_ &= ~(u64(used_write_mask) << (result.storage_index * 4));
      }
    } else {
      main_interpolators_unmodified_ = 0;
    }
  }

  StartNewBlockIfTerminated();

  spv::Id target_pointer = spv::NoResult;
  switch (result.storage_target) {
    case InstructionStorageTarget::kNone:
      break;
    case InstructionStorageTarget::kRegister: {
      REX_ASSERT(var_main_registers_ != spv::NoResult);
      // Must call GetStorageAddressingIndex first because of
      // id_vector_temp_util_ usage in it.
      spv::Id register_index =
          GetStorageAddressingIndex(result.storage_addressing_mode, result.storage_index);
      id_vector_inner_temp_.clear();
      // Array element.
      id_vector_inner_temp_.push_back(register_index);
      target_pointer = builder_->createAccessChain(spv::StorageClassFunction, var_main_registers_,
                                                   id_vector_inner_temp_);
    } break;
    case InstructionStorageTarget::kInterpolator: {
      REX_ASSERT(IsVertexShader());
      target_pointer = input_output_interpolators_[result.storage_index];
      // Unused interpolators are spv::NoResult in input_output_interpolators_.
    } break;
    case InstructionStorageTarget::kPosition: {
      REX_ASSERT(IsVertexShader());
      id_vector_inner_temp_.clear();
      id_vector_inner_temp_.push_back(builder_->makeIntConstant(kOutputPerVertexMemberPosition));
      target_pointer = builder_->createAccessChain(spv::StorageClassOutput, output_per_vertex_,
                                                   id_vector_inner_temp_);
    } break;
    case InstructionStorageTarget::kPointSizeEdgeFlagKillVertex: {
      REX_ASSERT(IsVertexShader());
      REX_ASSERT(!(used_write_mask & 0b1000));
      target_pointer = var_main_point_size_edge_flag_kill_vertex_;
    } break;
    case InstructionStorageTarget::kColor: {
      REX_ASSERT(IsPixelShader());
      REX_ASSERT(used_write_mask);
      REX_ASSERT(GetCurrentShader().IsColorTargetWritten(result.storage_index));
      target_pointer = output_or_var_fragment_data_[result.storage_index];
      if (var_main_fsi_color_written_ != spv::NoResult) {
        builder_->createStore(
            builder_->createBinOp(
                spv::OpBitwiseOr, type_uint,
                builder_->createLoad(var_main_fsi_color_written_, spv::NoPrecision),
                builder_->makeUintConstant(u32(1) << result.storage_index)),
            var_main_fsi_color_written_);
      }
    } break;
    case InstructionStorageTarget::kExportAddress: {
      // spv::NoResult if memory export usage is unsupported or invalid.
      target_pointer = var_main_memexport_address_;
    } break;
    case InstructionStorageTarget::kExportData: {
      // spv::NoResult if memory export usage is unsupported or invalid.
      target_pointer = var_main_memexport_data_[result.storage_index];
      if (target_pointer != spv::NoResult) {
        // Mark that the eM# has been written to and needs to be exported.
        REX_ASSERT(var_main_memexport_data_written_ != spv::NoResult);
        builder_->createStore(
            builder_->createBinOp(
                spv::OpBitwiseOr, type_uint,
                builder_->createLoad(var_main_memexport_data_written_, spv::NoPrecision),
                builder_->makeUintConstant(u32(1) << result.storage_index)),
            var_main_memexport_data_written_);
      }
    } break;
    case InstructionStorageTarget::kDepth: {
      // oDepth is scalar. The FBO path copies it to gl_FragDepth (in
      // CompleteFragmentShader_DSV_DepthTo24Bit), while FSI writes it to a
      // depth variable consumed by FSI_DepthStencilTest.
      REX_ASSERT(IsPixelShader());
      REX_ASSERT(used_write_mask == 0b0001);
      REX_ASSERT(GetCurrentShader().IsDepthWritten());
      REX_ASSERT(output_or_var_fragment_depth_ != spv::NoResult);
      target_pointer = output_or_var_fragment_depth_;
      // Depth outside [0, 1] needs to be clamped for safety, similar to D3D12.
      // Though 20e4 float depth can store values between 1 and 2, it's a very
      // unusual case. In Vulkan, gl_FragDepth can accept any values when the
      // depth buffer is floating-point, but we clamp for consistency.
      // Clamp the depth value to [0, 1] if not already saturated.
      if (value != spv::NoResult && !result.is_clamped) {
        value = builder_->CreateTriBuiltinCall(type_float, ext_inst_glsl_std_450_, GLSLstd450NClamp,
                                               value, const_float_0, const_float_1);
      }
    } break;
    default:
      // All storage targets should be handled above.
      REX_UNHANDLED_CASE(result.storage_target);
      break;
  }
  if (target_pointer == spv::NoResult) {
    return;
  }

  u32 constant_values;
  u32 constant_components = result.GetUsedConstantComponents(constant_values);
  if (value == spv::NoResult) {
    // The instruction processing function decided that nothing useful needs to
    // be stored for some reason, however, some components still need to be
    // written on the guest side - fill them with zeros.
    constant_components = used_write_mask;
  }
  u32 non_constant_components = used_write_mask & ~constant_components;

  unsigned int value_num_components =
      value != spv::NoResult ? static_cast<unsigned int>(builder_->getNumComponents(value)) : 0;

  if (result.is_clamped && non_constant_components) {
    // Apply the saturation modifier to the result.
    value = builder_->CreateTriBuiltinCall(type_float_vectors[value_num_components - 1],
                                           ext_inst_glsl_std_450_, GLSLstd450NClamp, value,
                                           const_float_vectors_0[value_num_components - 1],
                                           const_float_vectors_1[value_num_components - 1]);
  }

  // The value contains either result.GetUsedResultComponents() in a condensed
  // way, or a scalar to be replicated. Decompress them to create a mapping from
  // guest result components to the ones in the value vector.
  u32 used_result_components = result.GetUsedResultComponents();
  unsigned int result_unswizzled_value_components[4] = {};
  if (value_num_components > 1) {
    unsigned int value_component = 0;
    u32 used_result_components_remaining = used_result_components;
    u32 result_component;
    while (rex::bit_scan_forward(used_result_components_remaining, &result_component)) {
      used_result_components_remaining &= ~(u32(1) << result_component);
      result_unswizzled_value_components[result_component] =
          std::min(value_component++, value_num_components - 1);
    }
  }

  // Get swizzled mapping of non-constant components to the components of
  // `value`.
  unsigned int result_swizzled_value_components[4] = {};
  for (u32 i = 0; i < 4; ++i) {
    if (!(non_constant_components & (1 << i))) {
      continue;
    }
    SwizzleSource swizzle = result.components[i];
    REX_ASSERT(swizzle >= SwizzleSource::kX && swizzle <= SwizzleSource::kW);
    result_swizzled_value_components[i] =
        result_unswizzled_value_components[u32(swizzle) - u32(SwizzleSource::kX)];
  }

  spv::Id target_type = builder_->getDerefTypeId(target_pointer);
  unsigned int target_num_components = builder_->getNumTypeComponents(target_type);
  REX_ASSERT(target_num_components ==
             GetInstructionStorageTargetUsedComponentCount(result.storage_target));
  u32 target_component_mask = (1 << target_num_components) - 1;
  REX_ASSERT(!(used_write_mask & ~target_component_mask));

  spv::Id value_to_store;
  if (target_component_mask == used_write_mask) {
    // All components are overwritten - no need to load the original value.
    // Possible cases:
    // * Non-constants only.
    //   * Vector target.
    //     * Vector source.
    //       * Identity swizzle - store directly.
    //       * Non-identity swizzle - shuffle.
    //     * Scalar source - smear.
    //   * Scalar target.
    //     * Vector source - extract.
    //     * Scalar source - store directly.
    // * Constants only.
    //   * Vector target - make composite constant.
    //   * Scalar target - store directly.
    // * Mixed non-constants and constants (only for vector targets - scalar
    //   targets fully covered by the previous cases).
    //   * Vector source - shuffle with {0, 1} also applying swizzle.
    //   * Scalar source - construct composite.
    if (!constant_components) {
      if (target_num_components > 1) {
        if (value_num_components > 1) {
          // Non-constants only - vector target, vector source.
          bool is_identity_swizzle = target_num_components == value_num_components;
          for (u32 i = 0; is_identity_swizzle && i < target_num_components; ++i) {
            is_identity_swizzle &= result_swizzled_value_components[i] == i;
          }
          if (is_identity_swizzle) {
            value_to_store = value;
          } else {
            uint_vector_inner_temp_.clear();
            uint_vector_inner_temp_.insert(
                uint_vector_inner_temp_.cend(), result_swizzled_value_components,
                result_swizzled_value_components + target_num_components);
            value_to_store = builder_->createRvalueSwizzle(spv::NoPrecision, target_type, value,
                                                           uint_vector_inner_temp_);
          }
        } else {
          // Non-constants only - vector target, scalar source.
          value_to_store = builder_->smearScalar(spv::NoPrecision, value, target_type);
        }
      } else {
        if (value_num_components > 1) {
          // Non-constants only - scalar target, vector source.
          value_to_store = builder_->createCompositeExtract(value, type_float,
                                                            result_swizzled_value_components[0]);
        } else {
          // Non-constants only - scalar target, scalar source.
          value_to_store = value;
        }
      }
    } else if (!non_constant_components) {
      if (target_num_components > 1) {
        // Constants only - vector target.
        id_vector_inner_temp_.clear();
        for (u32 i = 0; i < target_num_components; ++i) {
          id_vector_inner_temp_.push_back((constant_values & (1 << i)) ? const_float_1
                                                                       : const_float_0);
        }
        value_to_store = builder_->makeCompositeConstant(target_type, id_vector_inner_temp_);
      } else {
        // Constants only - scalar target.
        value_to_store = (constant_values & 0b0001) ? const_float_1 : const_float_0;
      }
    } else {
      REX_ASSERT(target_num_components > 1);
      if (value_num_components > 1) {
        // Mixed non-constants and constants - vector source.
        std::unique_ptr<spv::Instruction> shuffle_op = std::make_unique<spv::Instruction>(
            builder_->getUniqueId(), target_type, spv::OpVectorShuffle);
        shuffle_op->addIdOperand(value);
        shuffle_op->addIdOperand(const_float2_0_1_);
        for (u32 i = 0; i < target_num_components; ++i) {
          shuffle_op->addImmediateOperand((constant_components & (1 << i))
                                              ? value_num_components + ((constant_values >> i) & 1)
                                              : result_swizzled_value_components[i]);
        }
        value_to_store = shuffle_op->getResultId();
        builder_->getBuildPoint()->addInstruction(std::move(shuffle_op));
      } else {
        // Mixed non-constants and constants - scalar source.
        id_vector_inner_temp_.clear();
        for (u32 i = 0; i < target_num_components; ++i) {
          if (constant_components & (1 << i)) {
            id_vector_inner_temp_.push_back((constant_values & (1 << i)) ? const_float_1
                                                                         : const_float_0);
          } else {
            id_vector_inner_temp_.push_back(value);
          }
        }
        value_to_store = builder_->createCompositeConstruct(target_type, id_vector_inner_temp_);
      }
    }
  } else {
    // Only certain components are overwritten.
    // Scalar targets are always overwritten fully, can't reach this case for
    // them.
    REX_ASSERT(target_num_components > 1);
    value_to_store = builder_->createLoad(target_pointer, spv::NoPrecision);
    // Two steps:
    // 1) Insert constants by shuffling (first so dependency chain of step 2 is
    //    simpler if constants are written first).
    // 2) Insert value components - via shuffling for vector source, via
    //    composite inserts for scalar value.
    if (constant_components) {
      std::unique_ptr<spv::Instruction> shuffle_op = std::make_unique<spv::Instruction>(
          builder_->getUniqueId(), target_type, spv::OpVectorShuffle);
      shuffle_op->addIdOperand(value_to_store);
      shuffle_op->addIdOperand(const_float2_0_1_);
      for (u32 i = 0; i < target_num_components; ++i) {
        shuffle_op->addImmediateOperand((constant_components & (1 << i))
                                            ? target_num_components + ((constant_values >> i) & 1)
                                            : i);
      }
      value_to_store = shuffle_op->getResultId();
      builder_->getBuildPoint()->addInstruction(std::move(shuffle_op));
    }
    if (non_constant_components) {
      if (value_num_components > 1) {
        std::unique_ptr<spv::Instruction> shuffle_op = std::make_unique<spv::Instruction>(
            builder_->getUniqueId(), target_type, spv::OpVectorShuffle);
        shuffle_op->addIdOperand(value_to_store);
        shuffle_op->addIdOperand(value);
        for (u32 i = 0; i < target_num_components; ++i) {
          shuffle_op->addImmediateOperand((non_constant_components & (1 << i))
                                              ? target_num_components +
                                                    result_swizzled_value_components[i]
                                              : i);
        }
        value_to_store = shuffle_op->getResultId();
        builder_->getBuildPoint()->addInstruction(std::move(shuffle_op));
      } else {
        for (u32 i = 0; i < target_num_components; ++i) {
          if (non_constant_components & (1 << i)) {
            value_to_store = builder_->createCompositeInsert(value, value_to_store, target_type, i);
          }
        }
      }
    }
  }

  if (result.storage_target == InstructionStorageTarget::kPointSizeEdgeFlagKillVertex &&
      used_write_mask & 0b001) {
    // Make the point size non-negative as negative is used to indicate that the
    // default size must be used, and also clamp it to the bounds the way the
    // R400 (Adreno 200, to be more precise) hardware clamps it (functionally
    // like a signed 32-bit integer, -NaN and -Infinity...-0 to the minimum,
    // +NaN to the maximum).
    spv::Id point_size = builder_->createUnaryOp(
        spv::OpBitcast, type_int, builder_->createCompositeExtract(value_to_store, type_float, 0));
    id_vector_inner_temp_.clear();
    id_vector_inner_temp_.push_back(
        builder_->makeIntConstant(kSystemConstantPointVertexDiameterMin));
    spv::Id point_vertex_diameter_min = builder_->createUnaryOp(
        spv::OpBitcast, type_int,
        builder_->createLoad(
            builder_->createAccessChain(spv::StorageClassUniform, uniform_system_constants_,
                                        id_vector_inner_temp_),
            spv::NoPrecision));
    point_size = builder_->CreateBinBuiltinCall(type_int, ext_inst_glsl_std_450_, GLSLstd450SMax,
                                                point_vertex_diameter_min, point_size);
    id_vector_inner_temp_.clear();
    id_vector_inner_temp_.push_back(
        builder_->makeIntConstant(kSystemConstantPointVertexDiameterMax));
    spv::Id point_vertex_diameter_max = builder_->createUnaryOp(
        spv::OpBitcast, type_int,
        builder_->createLoad(
            builder_->createAccessChain(spv::StorageClassUniform, uniform_system_constants_,
                                        id_vector_inner_temp_),
            spv::NoPrecision));
    point_size = builder_->CreateBinBuiltinCall(type_int, ext_inst_glsl_std_450_, GLSLstd450SMin,
                                                point_vertex_diameter_max, point_size);
    value_to_store = builder_->createCompositeInsert(
        builder_->createUnaryOp(spv::OpBitcast, type_float, point_size), value_to_store,
        type_float3, 0);
  }

  builder_->createStore(value_to_store, target_pointer);
}

spv::Id SPIRVShaderTranslator::EndianSwap32Uint(spv::Id value, spv::Id endian) {
  spv::Id type = builder_->getTypeId(value);
  spv::Id const_uint_8_scalar = builder_->makeUintConstant(8);
  spv::Id const_uint_00ff00ff_scalar = builder_->makeUintConstant(0x00FF00FF);
  spv::Id const_uint_16_scalar = builder_->makeUintConstant(16);
  spv::Id const_uint_8_typed, const_uint_00ff00ff_typed, const_uint_16_typed;
  int num_components = builder_->getNumTypeComponents(type);
  if (num_components > 1) {
    id_vector_temp_.clear();
    id_vector_temp_.insert(id_vector_temp_.cend(), num_components, const_uint_8_scalar);
    const_uint_8_typed = builder_->makeCompositeConstant(type, id_vector_temp_);
    id_vector_temp_.clear();
    id_vector_temp_.insert(id_vector_temp_.cend(), num_components, const_uint_00ff00ff_scalar);
    const_uint_00ff00ff_typed = builder_->makeCompositeConstant(type, id_vector_temp_);
    id_vector_temp_.clear();
    id_vector_temp_.insert(id_vector_temp_.cend(), num_components, const_uint_16_scalar);
    const_uint_16_typed = builder_->makeCompositeConstant(type, id_vector_temp_);
  } else {
    const_uint_8_typed = const_uint_8_scalar;
    const_uint_00ff00ff_typed = const_uint_00ff00ff_scalar;
    const_uint_16_typed = const_uint_16_scalar;
  }

  // 8-in-16 or one half of 8-in-32 (doing 8-in-16 swap).
  spv::Id is_8in16 = builder_->createBinOp(
      spv::OpIEqual, type_bool, endian,
      builder_->makeUintConstant(static_cast<unsigned int>(xenos::Endian::k8in16)));
  spv::Id is_8in32 = builder_->createBinOp(
      spv::OpIEqual, type_bool, endian,
      builder_->makeUintConstant(static_cast<unsigned int>(xenos::Endian::k8in32)));
  spv::Id is_8in16_or_8in32 =
      builder_->createBinOp(spv::OpLogicalOr, type_bool, is_8in16, is_8in32);
  SPIRVBuilder::IfBuilder if_8in16(is_8in16_or_8in32, spv::SelectionControlMaskNone, *builder_);
  spv::Id swapped_8in16;
  {
    swapped_8in16 = builder_->createBinOp(
        spv::OpBitwiseOr, type,
        builder_->createBinOp(
            spv::OpBitwiseAnd, type,
            builder_->createBinOp(spv::OpShiftRightLogical, type, value, const_uint_8_typed),
            const_uint_00ff00ff_typed),
        builder_->createBinOp(
            spv::OpShiftLeftLogical, type,
            builder_->createBinOp(spv::OpBitwiseAnd, type, value, const_uint_00ff00ff_typed),
            const_uint_8_typed));
  }
  if_8in16.MakeEndIf();
  value = if_8in16.CreateMergePhi(swapped_8in16, value);

  // 16-in-32 or another half of 8-in-32 (doing 16-in-32 swap).
  spv::Id is_16in32 = builder_->createBinOp(
      spv::OpIEqual, type_bool, endian,
      builder_->makeUintConstant(static_cast<unsigned int>(xenos::Endian::k16in32)));
  spv::Id is_8in32_or_16in32 =
      builder_->createBinOp(spv::OpLogicalOr, type_bool, is_8in32, is_16in32);
  SPIRVBuilder::IfBuilder if_16in32(is_8in32_or_16in32, spv::SelectionControlMaskNone, *builder_);
  spv::Id swapped_16in32;
  {
    swapped_16in32 = builder_->CreateQuadOp(
        spv::OpBitFieldInsert, type,
        builder_->createBinOp(spv::OpShiftRightLogical, type, value, const_uint_16_typed), value,
        builder_->makeIntConstant(16), builder_->makeIntConstant(16));
  }
  if_16in32.MakeEndIf();
  value = if_16in32.CreateMergePhi(swapped_16in32, value);

  return value;
}

spv::Id SPIRVShaderTranslator::EndianSwap128Uint4(spv::Id value, spv::Id endian) {
  // Change 8-in-64 and 8-in-128 to 8-in-32, and then swap within 32 bits.

  spv::Id is_8in64 = builder_->createBinOp(
      spv::OpIEqual, type_bool, endian,
      builder_->makeUintConstant(static_cast<unsigned int>(xenos::Endian128::k8in64)));
  uint_vector_temp_.clear();
  uint_vector_temp_.push_back(1);
  uint_vector_temp_.push_back(0);
  uint_vector_temp_.push_back(3);
  uint_vector_temp_.push_back(2);
  value = builder_->createTriOp(
      spv::OpSelect, type_uint4, builder_->smearScalar(spv::NoPrecision, is_8in64, type_bool4),
      builder_->createRvalueSwizzle(spv::NoPrecision, type_uint4, value, uint_vector_temp_), value);

  spv::Id is_8in128 = builder_->createBinOp(
      spv::OpIEqual, type_bool, endian,
      builder_->makeUintConstant(static_cast<unsigned int>(xenos::Endian128::k8in128)));
  uint_vector_temp_.clear();
  uint_vector_temp_.push_back(3);
  uint_vector_temp_.push_back(2);
  uint_vector_temp_.push_back(1);
  uint_vector_temp_.push_back(0);
  value = builder_->createTriOp(
      spv::OpSelect, type_uint4, builder_->smearScalar(spv::NoPrecision, is_8in128, type_bool4),
      builder_->createRvalueSwizzle(spv::NoPrecision, type_uint4, value, uint_vector_temp_), value);

  endian = builder_->createTriOp(
      spv::OpSelect, type_uint,
      builder_->createBinOp(spv::OpLogicalOr, type_bool, is_8in64, is_8in128),
      builder_->makeUintConstant(static_cast<unsigned int>(xenos::Endian128::k8in32)), endian);

  return EndianSwap32Uint(value, endian);
}

spv::Id SPIRVShaderTranslator::LoadUint32FromSharedMemory(spv::Id address_dwords_int) {
  spv::StorageClass storage_class = features_.spirv_version >= spv::Spv_1_3
                                        ? spv::StorageClassStorageBuffer
                                        : spv::StorageClassUniform;

  u32 binding_count_log2 = GetSharedMemoryStorageBufferCountLog2();

  if (!binding_count_log2) {
    // Single binding - load directly.
    id_vector_temp_.clear();
    // The only SSBO struct member.
    id_vector_temp_.push_back(const_int_0_);
    id_vector_temp_.push_back(address_dwords_int);
    return builder_->createLoad(
        builder_->createAccessChain(storage_class, buffers_shared_memory_, id_vector_temp_),
        spv::NoPrecision);
  }

  // The memory is split into multiple bindings - check which binding to load
  // from. 29 is log2(512 MB), but addressing in dwords (4 B). Not indexing the
  // array with the variable itself because it needs non-uniform storage buffer
  // indexing.

  u32 binding_address_bits = (29 - 2) - binding_count_log2;
  spv::Id binding_index =
      builder_->createBinOp(spv::OpShiftRightLogical, type_uint,
                            builder_->createUnaryOp(spv::OpBitcast, type_uint, address_dwords_int),
                            builder_->makeUintConstant(binding_address_bits));
  spv::Id binding_address =
      builder_->createBinOp(spv::OpBitwiseAnd, type_int, address_dwords_int,
                            builder_->makeIntConstant(int((u32(1) << binding_address_bits) - 1)));

  auto value_phi_op =
      std::make_unique<spv::Instruction>(builder_->getUniqueId(), type_uint, spv::OpPhi);
  // Zero if out of bounds.
  value_phi_op->addIdOperand(const_uint_0_);
  value_phi_op->addIdOperand(builder_->getBuildPoint()->getId());

  SPIRVBuilder::SwitchBuilder binding_switch(binding_index, spv::SelectionControlDontFlattenMask,
                                             *builder_);
  u32 binding_count = u32(1) << binding_count_log2;

  id_vector_temp_.clear();
  id_vector_temp_.push_back(spv::NoResult);
  // The only SSBO struct member.
  id_vector_temp_.push_back(const_int_0_);
  id_vector_temp_.push_back(binding_address);

  for (u32 i = 0; i < binding_count; ++i) {
    binding_switch.MakeBeginCase(i);
    id_vector_temp_[0] = builder_->makeIntConstant(int(i));
    value_phi_op->addIdOperand(builder_->createLoad(
        builder_->createAccessChain(storage_class, buffers_shared_memory_, id_vector_temp_),
        spv::NoPrecision));
    value_phi_op->addIdOperand(builder_->getBuildPoint()->getId());
  }

  binding_switch.MakeEndSwitch();

  spv::Id value_phi_result = value_phi_op->getResultId();
  builder_->getBuildPoint()->addInstruction(std::move(value_phi_op));
  return value_phi_result;
}

void SPIRVShaderTranslator::StoreUint32ToSharedMemory(spv::Id value, spv::Id address_dwords_int,
                                                      spv::Id replace_mask) {
  spv::StorageClass storage_class = features_.spirv_version >= spv::Spv_1_3
                                        ? spv::StorageClassStorageBuffer
                                        : spv::StorageClassUniform;

  spv::Id keep_mask = spv::NoResult;
  if (replace_mask != spv::NoResult) {
    keep_mask = builder_->createUnaryOp(spv::OpNot, type_uint, replace_mask);
    value = builder_->createBinOp(spv::OpBitwiseAnd, type_uint, value, replace_mask);
  }

  auto store = [&](spv::Id pointer) {
    if (replace_mask != spv::NoResult) {
      // Don't touch the other bits in the buffer, just modify the needed bits
      // in the most up to date uint32 at the address.
      spv::Id const_scope_device =
          builder_->makeUintConstant(static_cast<unsigned int>(spv::ScopeDevice));
      spv::Id const_semantics_relaxed = const_uint_0_;
      builder_->CreateQuadOp(spv::OpAtomicAnd, type_uint, pointer, const_scope_device,
                             const_semantics_relaxed, keep_mask);
      builder_->CreateQuadOp(spv::OpAtomicOr, type_uint, pointer, const_scope_device,
                             const_semantics_relaxed, value);
    } else {
      builder_->createStore(value, pointer);
    }
  };

  u32 binding_count_log2 = GetSharedMemoryStorageBufferCountLog2();

  if (!binding_count_log2) {
    // Single binding - store directly.
    id_vector_temp_.clear();
    // The only SSBO struct member.
    id_vector_temp_.push_back(const_int_0_);
    id_vector_temp_.push_back(address_dwords_int);
    store(builder_->createAccessChain(storage_class, buffers_shared_memory_, id_vector_temp_));
    return;
  }

  // The memory is split into multiple bindings - check which binding to store
  // to. 29 is log2(512 MB), but addressing in dwords (4 B). Not indexing the
  // array with the variable itself because it needs non-uniform storage buffer
  // indexing.

  u32 binding_address_bits = (29 - 2) - binding_count_log2;
  spv::Id binding_index =
      builder_->createBinOp(spv::OpShiftRightLogical, type_uint,
                            builder_->createUnaryOp(spv::OpBitcast, type_uint, address_dwords_int),
                            builder_->makeUintConstant(binding_address_bits));
  spv::Id binding_address =
      builder_->createBinOp(spv::OpBitwiseAnd, type_int, address_dwords_int,
                            builder_->makeIntConstant(int((u32(1) << binding_address_bits) - 1)));

  SPIRVBuilder::SwitchBuilder binding_switch(binding_index, spv::SelectionControlDontFlattenMask,
                                             *builder_);
  u32 binding_count = u32(1) << binding_count_log2;

  id_vector_temp_.clear();
  id_vector_temp_.push_back(spv::NoResult);
  // The only SSBO struct member.
  id_vector_temp_.push_back(const_int_0_);
  id_vector_temp_.push_back(binding_address);

  for (u32 i = 0; i < binding_count; ++i) {
    binding_switch.MakeBeginCase(i);
    id_vector_temp_[0] = builder_->makeIntConstant(int(i));
    store(builder_->createAccessChain(storage_class, buffers_shared_memory_, id_vector_temp_));
  }

  binding_switch.MakeEndSwitch();
}

spv::Id SPIRVShaderTranslator::PWLGammaToLinear(SPIRVBuilder* builder_, spv::Id gamma,
                                                bool pre_saturated,
                                                spv::Id ext_inst_glsl_std_450_) {
  spv::Id value_type = builder_->getTypeId(gamma);
  REX_ASSERT(builder_->isFloatType(builder_->getScalarTypeId(value_type)));
  bool is_vector = builder_->isVectorType(value_type);
  REX_ASSERT(is_vector || builder_->isFloatType(value_type));
  int num_components = builder_->getNumTypeComponents(value_type);
  REX_ASSERT(num_components < 4);
  spv::Id bool_type = is_vector ? builder_->makeVectorType(builder_->makeBoolType(), num_components)
                                : builder_->makeBoolType();

  spv::Id const_vector_0 = builder_->smearFloatConstant(0.0f, value_type);

  if (!pre_saturated) {
    // Saturate, flushing NaN to 0.
    gamma = builder_->CreateTriBuiltinCall(value_type, ext_inst_glsl_std_450_, GLSLstd450NClamp,
                                           gamma, const_vector_0,
                                           builder_->smearFloatConstant(1.0f, value_type));
  }

  spv::Id is_piece_at_least_3 =
      builder_->createBinOp(spv::OpFOrdGreaterThanEqual, bool_type, gamma,
                            builder_->smearFloatConstant(192.0f / 255.0f, value_type));
  spv::Id scale_3_or_2 =
      builder_->createTriOp(spv::OpSelect, value_type, is_piece_at_least_3,
                            builder_->smearFloatConstant(8.0f / 1024.0f, value_type),
                            builder_->smearFloatConstant(4.0f / 1024.0f, value_type));
  spv::Id offset_3_or_2 = builder_->createTriOp(spv::OpSelect, value_type, is_piece_at_least_3,
                                                builder_->smearFloatConstant(-1024.0f, value_type),
                                                builder_->smearFloatConstant(-256.0f, value_type));

  spv::Id is_piece_at_least_1 =
      builder_->createBinOp(spv::OpFOrdGreaterThanEqual, bool_type, gamma,
                            builder_->smearFloatConstant(64.0f / 255.0f, value_type));
  spv::Id scale_1_or_0 =
      builder_->createTriOp(spv::OpSelect, value_type, is_piece_at_least_1,
                            builder_->smearFloatConstant(2.0f / 1024.0f, value_type),
                            builder_->smearFloatConstant(1.0f / 1024.0f, value_type));
  spv::Id offset_1_or_0 =
      builder_->createTriOp(spv::OpSelect, value_type, is_piece_at_least_1,
                            builder_->smearFloatConstant(-64.0f, value_type), const_vector_0);

  spv::Id is_piece_at_least_2 =
      builder_->createBinOp(spv::OpFOrdGreaterThanEqual, bool_type, gamma,
                            builder_->smearFloatConstant(96.0f / 255.0f, value_type));
  spv::Id scale = builder_->createTriOp(spv::OpSelect, value_type, is_piece_at_least_2,
                                        scale_3_or_2, scale_1_or_0);
  spv::Id offset = builder_->createTriOp(spv::OpSelect, value_type, is_piece_at_least_2,
                                         offset_3_or_2, offset_1_or_0);

  spv::Op value_times_scalar_opcode = is_vector ? spv::OpVectorTimesScalar : spv::OpFMul;
  // linear = gamma * (255.0f * 1024.0f) * scale + offset
  spv::Id linear = builder_->CreateNoContractionBinOp(
      spv::OpFAdd, value_type,
      builder_->CreateNoContractionBinOp(
          spv::OpFMul, value_type,
          builder_->CreateNoContractionBinOp(value_times_scalar_opcode, value_type, gamma,
                                             builder_->makeFloatConstant(255.0f * 1024.0f)),
          scale),
      offset);
  // linear += trunc(linear * scale)
  linear = builder_->CreateNoContractionBinOp(
      spv::OpFAdd, value_type, linear,
      builder_->CreateUnaryBuiltinCall(
          value_type, ext_inst_glsl_std_450_, GLSLstd450Trunc,
          builder_->CreateNoContractionBinOp(spv::OpFMul, value_type, linear, scale)));
  // linear *= 1.0f / 1023.0f
  linear = builder_->CreateNoContractionBinOp(value_times_scalar_opcode, value_type, linear,
                                              builder_->makeFloatConstant(1.0f / 1023.0f));
  return linear;
}

spv::Id SPIRVShaderTranslator::LinearToPWLGamma(SPIRVBuilder* builder_, spv::Id linear,
                                                bool pre_saturated,
                                                spv::Id ext_inst_glsl_std_450_) {
  spv::Id value_type = builder_->getTypeId(linear);
  REX_ASSERT(builder_->isFloatType(builder_->getScalarTypeId(value_type)));
  bool is_vector = builder_->isVectorType(value_type);
  REX_ASSERT(is_vector || builder_->isFloatType(value_type));
  int num_components = builder_->getNumTypeComponents(value_type);
  REX_ASSERT(num_components < 4);
  spv::Id bool_type = is_vector ? builder_->makeVectorType(builder_->makeBoolType(), num_components)
                                : builder_->makeBoolType();

  spv::Id const_vector_0 = builder_->smearFloatConstant(0.0f, value_type);

  if (!pre_saturated) {
    // Saturate, flushing NaN to 0.
    linear = builder_->CreateTriBuiltinCall(value_type, ext_inst_glsl_std_450_, GLSLstd450NClamp,
                                            linear, const_vector_0,
                                            builder_->smearFloatConstant(1.0f, value_type));
  }

  spv::Id is_piece_at_least_3 =
      builder_->createBinOp(spv::OpFOrdGreaterThanEqual, bool_type, linear,
                            builder_->smearFloatConstant(512.0f / 1023.0f, value_type));
  spv::Id scale_3_or_2 =
      builder_->createTriOp(spv::OpSelect, value_type, is_piece_at_least_3,
                            builder_->smearFloatConstant(1023.0f / 8.0f, value_type),
                            builder_->smearFloatConstant(1023.0f / 4.0f, value_type));
  spv::Id offset_3_or_2 =
      builder_->createTriOp(spv::OpSelect, value_type, is_piece_at_least_3,
                            builder_->smearFloatConstant(128.0f / 255.0f, value_type),
                            builder_->smearFloatConstant(64.0f / 255.0f, value_type));

  spv::Id is_piece_at_least_1 =
      builder_->createBinOp(spv::OpFOrdGreaterThanEqual, bool_type, linear,
                            builder_->smearFloatConstant(64.0f / 1023.0f, value_type));
  spv::Id scale_1_or_0 =
      builder_->createTriOp(spv::OpSelect, value_type, is_piece_at_least_1,
                            builder_->smearFloatConstant(1023.0f / 2.0f, value_type),
                            builder_->smearFloatConstant(1023.0f, value_type));
  spv::Id offset_1_or_0 = builder_->createTriOp(
      spv::OpSelect, value_type, is_piece_at_least_1,
      builder_->smearFloatConstant(32.0f / 255.0f, value_type), const_vector_0);

  spv::Id is_piece_at_least_2 =
      builder_->createBinOp(spv::OpFOrdGreaterThanEqual, bool_type, linear,
                            builder_->smearFloatConstant(128.0f / 1023.0f, value_type));
  spv::Id scale = builder_->createTriOp(spv::OpSelect, value_type, is_piece_at_least_2,
                                        scale_3_or_2, scale_1_or_0);
  spv::Id offset = builder_->createTriOp(spv::OpSelect, value_type, is_piece_at_least_2,
                                         offset_3_or_2, offset_1_or_0);

  // gamma = trunc(linear * scale) * (1.0f / 255.0f) + offset
  return builder_->CreateNoContractionBinOp(
      spv::OpFAdd, value_type,
      builder_->CreateNoContractionBinOp(
          is_vector ? spv::OpVectorTimesScalar : spv::OpFMul, value_type,
          builder_->CreateUnaryBuiltinCall(
              value_type, ext_inst_glsl_std_450_, GLSLstd450Trunc,
              builder_->CreateNoContractionBinOp(spv::OpFMul, value_type, linear, scale)),
          builder_->makeFloatConstant(1.0f / 255.0f)),
      offset);
}

}  // namespace rex::gpu
