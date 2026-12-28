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
#include <bit>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "gpu/xenos/draw_state.h"
#include "gpu/xenos/pipeline/shader/spirv_builder.h"
#include "xenos/shader/translator.h"
#include <rex/xenos/fetch.h>
#include <rex/xenos/format.h>
#include <rex/xenos/state.h>
#include <rex/bit.h>
#include "gpu/xenos/host/vulkan/vulkan_device.h"

namespace rex::gpu {

class SPIRVShaderTranslator : public ShaderTranslator {
 public:
  union Modification {
    static constexpr u32 kVersion = 20;

    using DepthStencilMode = draw_state::PixelShaderDepthStencilMode;

    struct {
      u32 interpolator_mask : xenos::kMaxInterpolators;
      u32 output_point_parameters : 1;
      u32 dynamic_addressable_register_count : 8;
      u32 user_clip_plane_count : 3;
      u32 user_clip_plane_cull : 1;
      u32 vertex_kill_and : 1;
      u32 point_ps_ucp_mode : 2;
      Shader::HostVertexShaderType host_vertex_shader_type : Shader::kHostVertexShaderTypeBitCount;
      u32 tessellation_mode : 2;
      u32 cull_distances_as_clip : 1;
      u32 flat_interpolator_copies : 1;
      u32 gen_index_vtx : 1;
      u32 persp_corr_dis : 1;
    } vertex;
    struct PixelShaderModification {
      u32 interpolator_mask : xenos::kMaxInterpolators;
      u32 interpolators_centroid : xenos::kMaxInterpolators;
      u32 dynamic_addressable_register_count : 7;
      u32 alpha_2bit_is_cut : 1;
      u32 param_gen_enable : 1;
      u32 param_gen_interpolator : 4;
      u32 param_gen_point : 1;
      DepthStencilMode depth_stencil_mode : 3;
      u32 premultiply_color_by_source_alpha : xenos::kMaxColorRenderTargets;
      u32 premultiply_alpha_by_source_alpha : xenos::kMaxColorRenderTargets;
      draw_state::RT0DualSource rt0_dual_source : 2;
      u32 premultiply_source_alpha_fixed16_scaled : xenos::kMaxColorRenderTargets;
      u32 interpolators_flat : 1;
    } pixel;
    struct PixelShaderInterlockModification {
      u32 interpolator_mask : xenos::kMaxInterpolators;
      u32 interpolators_centroid : xenos::kMaxInterpolators;
      u32 dynamic_addressable_register_count : 7;
      u32 alpha_2bit : 1;
      u32 param_gen_enable : 1;
      u32 param_gen_interpolator : 4;
      u32 param_gen_point : 1;
      u32 depth_stencil_off : 1;
      u32 msaa_samples : 2;
      u32 no_rt_blending : 1;
      u32 rt_formats_baked : 1;
      u32 rt0_format : xenos::kColorRenderTargetFormatBits;
      u32 rt1_format : xenos::kColorRenderTargetFormatBits;
      u32 rt2_format : xenos::kColorRenderTargetFormatBits;
      u32 interpolators_flat : 1;
    } pixel_interlock;
    u64 value = 0;

    explicit Modification(u64 modification_value = 0) : value(modification_value) {
      REX_STATIC_ASSERT_SIZE(*this, sizeof(value));
    }

    u32 GetAlpha2BitTargets() const {
      return pixel.premultiply_source_alpha_fixed16_scaled &
             ~(pixel.premultiply_color_by_source_alpha | pixel.premultiply_alpha_by_source_alpha);
    }
    void SetAlpha2BitOutputs(const draw_state::Alpha2BitOutputs& outputs) {
      pixel.premultiply_source_alpha_fixed16_scaled |=
          outputs.targets &
          ~(pixel.premultiply_color_by_source_alpha | pixel.premultiply_alpha_by_source_alpha);
      pixel.alpha_2bit_is_cut = static_cast<u32>(outputs.is_cut);
      if (outputs.rt0_dual_source != draw_state::RT0DualSource::kNone) {
        pixel.rt0_dual_source = outputs.rt0_dual_source;
      }
    }

    u32 GetVertexClippingDistanceCount() const {
      return vertex.user_clip_plane_cull ? 0 : vertex.user_clip_plane_count;
    }
    u32 GetVertexCullingDistanceCount() const {
      return (vertex.user_clip_plane_cull ? vertex.user_clip_plane_count : 0) +
             vertex.vertex_kill_and;
    }
    u32 GetVertexClipDistanceCount() const {
      return GetVertexClippingDistanceCount() +
             (vertex.cull_distances_as_clip ? GetVertexCullingDistanceCount() : 0);
    }
    u32 GetVertexCullDistanceCount() const {
      return vertex.cull_distances_as_clip ? 0 : GetVertexCullingDistanceCount();
    }
  };

  static constexpr f32 kCullAsClipDistanceOutside = -1.0f;
  static constexpr f32 kCullAsClipDistanceInside = 16777216.0f;

  enum : u32 {
    kSysFlagVertexIndexLoadShift,
    kSysFlagComputeOrPrimitiveVertexIndexLoadShift,
    kSysFlagComputeOrPrimitiveVertexIndexLoad32BitShift,
    kSysFlagComputeOrPrimitiveVertexIndexResetShift,
    kSysFlagComputeMemExportPatchIndexFromInvocationShift,
    kSysFlagComputeMemExportPatchIndexInRegister1Shift,
    kSysFlagComputeMemExportTriangleCPIndexedShift,
    kSysFlagComputeMemExportQuadCPIndexedShift,
    kSysFlagXYDividedByWShift,
    kSysFlagZDividedByWShift,
    kSysFlagWNotReciprocalShift,
    kSysFlagPrimitivePolygonalShift,
    kSysFlagPrimitiveLineShift,
    kSysFlagMSAASamplesShift,
    kSysFlagDepthFloat24Shift = kSysFlagMSAASamplesShift + xenos::kMSAASamplesBits,
    kSysFlagAlphaPassIfLessShift,
    kSysFlagAlphaPassIfEqualShift,
    kSysFlagAlphaPassIfGreaterShift,
    kSysFlagConvertColor0ToGammaShift,
    kSysFlagConvertColor1ToGammaShift,
    kSysFlagConvertColor2ToGammaShift,
    kSysFlagConvertColor3ToGammaShift,

    kSysFlagFSIDepthStencilShift,
    kSysFlagFSIDepthPassIfLessShift,
    kSysFlagFSIDepthPassIfEqualShift,
    kSysFlagFSIDepthPassIfGreaterShift,
    kSysFlagFSIDepthWriteShift,
    kSysFlagFSIStencilTestShift,
    kSysFlagFSIDepthStencilEarlyWriteShift,
    kSysFlagTessellationFactors24BitShift,

    kSysFlagCount,

    kSysFlagVertexIndexLoad = 1u << kSysFlagVertexIndexLoadShift,
    kSysFlagComputeOrPrimitiveVertexIndexLoad = 1u
                                                << kSysFlagComputeOrPrimitiveVertexIndexLoadShift,
    kSysFlagComputeOrPrimitiveVertexIndexLoad32Bit =
        1u << kSysFlagComputeOrPrimitiveVertexIndexLoad32BitShift,
    kSysFlagComputeOrPrimitiveVertexIndexReset = 1u
                                                 << kSysFlagComputeOrPrimitiveVertexIndexResetShift,
    kSysFlagComputeMemExportPatchIndexFromInvocation =
        1u << kSysFlagComputeMemExportPatchIndexFromInvocationShift,
    kSysFlagComputeMemExportPatchIndexInRegister1 =
        1u << kSysFlagComputeMemExportPatchIndexInRegister1Shift,
    kSysFlagComputeMemExportTriangleCPIndexed = 1u
                                                << kSysFlagComputeMemExportTriangleCPIndexedShift,
    kSysFlagComputeMemExportQuadCPIndexed = 1u << kSysFlagComputeMemExportQuadCPIndexedShift,
    kSysFlagXYDividedByW = 1u << kSysFlagXYDividedByWShift,
    kSysFlagZDividedByW = 1u << kSysFlagZDividedByWShift,
    kSysFlagWNotReciprocal = 1u << kSysFlagWNotReciprocalShift,
    kSysFlagPrimitivePolygonal = 1u << kSysFlagPrimitivePolygonalShift,
    kSysFlagPrimitiveLine = 1u << kSysFlagPrimitiveLineShift,
    kSysFlagDepthFloat24 = 1u << kSysFlagDepthFloat24Shift,
    kSysFlagAlphaPassIfLess = 1u << kSysFlagAlphaPassIfLessShift,
    kSysFlagAlphaPassIfEqual = 1u << kSysFlagAlphaPassIfEqualShift,
    kSysFlagAlphaPassIfGreater = 1u << kSysFlagAlphaPassIfGreaterShift,
    kSysFlagConvertColor0ToGamma = 1u << kSysFlagConvertColor0ToGammaShift,
    kSysFlagConvertColor1ToGamma = 1u << kSysFlagConvertColor1ToGammaShift,
    kSysFlagConvertColor2ToGamma = 1u << kSysFlagConvertColor2ToGammaShift,
    kSysFlagConvertColor3ToGamma = 1u << kSysFlagConvertColor3ToGammaShift,
    kSysFlagFSIDepthStencil = 1u << kSysFlagFSIDepthStencilShift,
    kSysFlagFSIDepthPassIfLess = 1u << kSysFlagFSIDepthPassIfLessShift,
    kSysFlagFSIDepthPassIfEqual = 1u << kSysFlagFSIDepthPassIfEqualShift,
    kSysFlagFSIDepthPassIfGreater = 1u << kSysFlagFSIDepthPassIfGreaterShift,
    kSysFlagFSIDepthWrite = 1u << kSysFlagFSIDepthWriteShift,
    kSysFlagFSIStencilTest = 1u << kSysFlagFSIStencilTestShift,
    kSysFlagFSIDepthStencilEarlyWrite = 1u << kSysFlagFSIDepthStencilEarlyWriteShift,
    kSysFlagTessellationFactors24Bit = 1u << kSysFlagTessellationFactors24BitShift,
  };
  static_assert(kSysFlagCount <= 32, "Too many flags in the system constants");

  static constexpr u32 kMemExportComputeDispatchX = 65535;
  static constexpr u32 kMemExportComputeDispatchY = 65535;

  struct SystemConstants {
    u32 flags;
    u32 vertex_index_load_address;
    xenos::Endian vertex_index_endian;
    u32 line_loop_closing_index;
    i32 vertex_base_index;
    u32 vertex_index_reset;
    u32 compute_memexport_vertex_count;
    alignas(16) f32 user_clip_planes[6][4];

    f32 ndc_scale[3];
    f32 point_vertex_diameter_min;

    f32 ndc_offset[3];
    f32 point_vertex_diameter_max;

    f32 point_constant_diameter[2];
    f32 point_screen_diameter_to_ndc_radius[2];
    u32 textures_resolution_scaled;
    u32 interpolators_flat;

    alignas(16) u32 texture_swizzled_signs[8];

    u32 texture_swizzles[16];

    f32 alpha_test_reference;
    u32 alpha_to_mask;
    u32 edram_32bpp_tile_pitch_dwords_scaled;
    u32 edram_depth_base_dwords_scaled;

    f32 color_exp_bias[4];

    f32 edram_poly_offset_front_scale;
    f32 edram_poly_offset_back_scale;
    f32 edram_poly_offset_front_offset;
    f32 edram_poly_offset_back_offset;

    union {
      struct {
        u32 edram_stencil_front_reference_masks;
        u32 edram_stencil_front_func_ops;

        u32 edram_stencil_back_reference_masks;
        u32 edram_stencil_back_func_ops;
      };
      struct {
        u32 edram_stencil_front[2];
        u32 edram_stencil_back[2];
      };
    };

    u32 edram_rt_base_dwords_scaled[4];

    u32 edram_rt_format_flags[4];

    u32 edram_rt_blend_factors_ops[4];

    u32 edram_rt_keep_mask[4][2];

    f32 edram_rt_clamp[4][4];

    f32 edram_blend_constant[4];

    u32 vertex_index_min;
    u32 vertex_index_max;
    f32 tessellation_factor_range_min;
    f32 tessellation_factor_range_max;

    alignas(16) u32 texture_conversion_bits[32];

    f32 texture_layer_border_colors[32][4];
  };

  static constexpr size_t kSystemConstantsSizeBeforeLayerBorders =
      offsetof(SystemConstants, texture_layer_border_colors);

  enum ConstantBuffer : u8 {
    kConstantBufferSystem,
    kConstantBufferFloatVertex,
    kConstantBufferFloatPixel,
    kConstantBufferBoolLoop,
    kConstantBufferFetch,

    kConstantBufferCount,
  };

  enum DescriptorSet : u8 {

    kDescriptorSetSharedMemoryAndEDRAM,
    kDescriptorSetConstants,

    kDescriptorSetMutableLayoutsStart,

    kDescriptorSetTexturesVertex = kDescriptorSetMutableLayoutsStart,
    kDescriptorSetTexturesPixel,

    kDescriptorSetCount,
  };
  static_assert(kDescriptorSetCount <= 4,
                "The number of descriptor sets used by translated shaders must be within "
                "the minimum Vulkan maxBoundDescriptorSets requirement of 4, which is "
                "the limit on most GPUs used in Android devices - Arm Mali, Imagination "
                "PowerVR, Qualcomm Adreno 6xx and older, as well as on old PC Nvidia "
                "drivers");

  static constexpr u32 kSPIRVMagicToolID = 26;

  struct Features {
    explicit Features(const gpu::vulkan::VulkanDevice* vulkan_device);
    explicit Features(bool all = false);

    unsigned int spirv_version;

    u32 max_storage_buffer_range;

    u32 max_interpolator_locations;

    bool full_draw_index_uint32;

    bool vertex_pipeline_stores_and_atomics;
    bool fragment_stores_and_atomics;

    bool clip_distance;
    bool cull_distance;

    bool image_view_format_swizzle;

    bool signed_zero_inf_nan_preserve_float32;
    bool denorm_flush_to_zero_float32;
    bool rounding_mode_rte_float32;

    bool fragment_shader_sample_interlock;

    bool demote_to_helper_invocation;
    bool sample_rate_shading;

    bool interlock_quad_swaps;

    u32 GetFlatInterpolatorCopyMask(u32 interpolator_mask) const {
      const u32 count = static_cast<u32>(std::popcount(interpolator_mask));
      u32 copied = 0;
      for (u32 i = count; i < max_interpolator_locations && interpolator_mask; ++i) {
        copied |= interpolator_mask & (~interpolator_mask + 1);
        interpolator_mask &= interpolator_mask - 1;
      }
      return copied;
    }
  };

  SPIRVShaderTranslator(const Features& features, bool native_2x_msaa_with_attachments,
                        bool native_2x_msaa_no_attachments, bool edram_fragment_shader_interlock,
                        u32 draw_resolution_scale_x = 1, u32 draw_resolution_scale_y = 1)
      : features_(features),
        native_2x_msaa_with_attachments_(native_2x_msaa_with_attachments),
        native_2x_msaa_no_attachments_(native_2x_msaa_no_attachments),
        edram_fragment_shader_interlock_(edram_fragment_shader_interlock),
        draw_resolution_scale_x_(draw_resolution_scale_x ? draw_resolution_scale_x : 1),
        draw_resolution_scale_y_(draw_resolution_scale_y ? draw_resolution_scale_y : 1) {}

  const Features& GetFeatures() const { return features_; }

  u64 GetDefaultVertexShaderModification(u32 dynamic_addressable_register_count,
                                         Shader::HostVertexShaderType host_vertex_shader_type =
                                             Shader::HostVertexShaderType::kVertex) const override;
  u64 GetDefaultPixelShaderModification(u32 dynamic_addressable_register_count) const override;

  void SetScaledTextureOffsets(bool enabled) { scaled_texture_offsets_ = enabled; }
  bool IsScaledTextureOffsets() const { return scaled_texture_offsets_; }
  void SetVertexMath(MathAccuracy accuracy) { vertex_math_ = accuracy; }
  void SetPixelMath(MathAccuracy accuracy) { pixel_math_ = accuracy; }
  void SetTextureFetch(MathAccuracy accuracy) { texture_fetch_ = accuracy; }
  static constexpr u32 GetSharedMemoryStorageBufferCountLog2(u32 max_storage_buffer_range) {
    if (max_storage_buffer_range >= 512 * 1024 * 1024) {
      return 0;
    }
    if (max_storage_buffer_range >= 256 * 1024 * 1024) {
      return 1;
    }
    return 2;
  }
  u32 GetSharedMemoryStorageBufferCountLog2() const {
    return GetSharedMemoryStorageBufferCountLog2(features_.max_storage_buffer_range);
  }

  std::vector<u8> CreateDepthOnlyFragmentShader(Modification::DepthStencilMode depth_stencil_mode =
                                                    Modification::DepthStencilMode::kNoModifiers);

  static bool IsSampleRateShading(Modification modification, bool edram_fragment_shader_interlock,
                                  bool depth_written) {
    if (edram_fragment_shader_interlock || depth_written) {
      return false;
    }
    Modification::DepthStencilMode depth_stencil_mode = modification.pixel.depth_stencil_mode;
    return depth_stencil_mode == Modification::DepthStencilMode::kFloat24Truncating ||
           depth_stencil_mode == Modification::DepthStencilMode::kFloat24Rounding;
  }

  static bool AreInterpolatorsFlat(Modification modification,
                                   bool edram_fragment_shader_interlock) {
    return edram_fragment_shader_interlock ? modification.pixel_interlock.interpolators_flat
                                           : modification.pixel.interpolators_flat;
  }

  static constexpr u32 EncodeInterlockMSAASamples(std::optional<xenos::MSAASamples> msaa_samples) {
    return msaa_samples ? std::to_underlying(*msaa_samples) + 1 : 0;
  }
  static constexpr std::optional<xenos::MSAASamples> DecodeInterlockMSAASamples(u32 field) {
    if (!field) {
      return std::nullopt;
    }
    return static_cast<xenos::MSAASamples>(field - 1);
  }

  static bool IsInterlockPixelModificationRequested(Modification modification) {
    return modification.pixel_interlock.msaa_samples != 0;
  }

  static void SetInterlockPixelModification(
      Modification& modification,
      const draw_state::InterlockPixelShaderSpecialization& specialization);

  static spv::Id LinearToPWLGamma(SPIRVBuilder& builder, spv::Id linear, bool linear_pre_saturated,
                                  spv::Id ext_inst_glsl_std_450, bool no_contraction);
  static spv::Id PreClampedFloat32To7e3(SPIRVBuilder& builder, spv::Id f32_scalar,
                                        spv::Id ext_inst_glsl_std_450);
  static spv::Id UnclampedFloat32To7e3(SPIRVBuilder& builder, spv::Id f32_scalar,
                                       spv::Id ext_inst_glsl_std_450);
  static spv::Id Float7e3To32(SPIRVBuilder& builder, spv::Id f10_uint_scalar, u32 f10_shift,
                              bool result_as_uint, spv::Id ext_inst_glsl_std_450);
  spv::Id Float16x2ExtendedRangeToFloat32x2(spv::Id packed_uint);
  static spv::Id PreClampedDepthTo20e4(SPIRVBuilder& builder, spv::Id f32_scalar,
                                       bool round_half_up, bool remap_from_0_to_0_5,
                                       spv::Id ext_inst_glsl_std_450);
  static spv::Id Depth20e4To32(SPIRVBuilder& builder, spv::Id f24_uint_scalar, u32 f24_shift,
                               bool remap_to_0_to_0_5, bool result_as_uint,
                               spv::Id ext_inst_glsl_std_450);

 protected:
  void Reset() override;

  u32 GetModificationRegisterCount() const override;

  void StartTranslation() override;

  std::vector<u8> CompleteTranslation() override;

  void PostTranslation() override;

  void ProcessLabel(u32 cf_index) override;

  void ProcessExecInstructionBegin(const ParsedExecInstruction& instr) override;
  void ProcessExecInstructionEnd(const ParsedExecInstruction& instr) override;
  void ProcessLoopStartInstruction(const ParsedLoopStartInstruction& instr) override;
  void ProcessLoopEndInstruction(const ParsedLoopEndInstruction& instr) override;
  void ProcessCallInstruction(const ParsedCallInstruction& instr) override;
  void ProcessReturnInstruction(const ParsedReturnInstruction& instr) override;
  void CreateCallStackVariables();
  void ProcessJumpInstruction(const ParsedJumpInstruction& instr) override;
  void ProcessAllocInstruction(const ParsedAllocInstruction& instr, u8 export_em) override;

  void ProcessVertexFetchInstruction(const ParsedVertexFetchInstruction& instr) override;
  void ProcessTextureFetchInstruction(const ParsedTextureFetchInstruction& instr) override;
  void ProcessALUInstruction(const ParsedALUInstruction& instr,
                             u8 memexport_em_potentially_written_before) override;

 private:
  spv::Id SelectBaseMapLevel(const ParsedTextureFetchInstruction& instr, spv::Id level);

  struct TextureBinding {
    u32 fetch_constant;
    xenos::FetchOpDimension dimension;
    bool is_signed;

    spv::Id variable;
  };

  struct SamplerBinding {
    u32 fetch_constant;
    xenos::TextureFilter mag_filter;
    xenos::TextureFilter min_filter;
    xenos::TextureFilter mip_filter;
    xenos::AnisoFilter aniso_filter;

    spv::Id variable;
  };

  static spv::Id SPIRVSmearScalarResultOrConstant(SPIRVBuilder& builder, spv::Id scalar,
                                                  spv::Id vector_type);

  Modification GetSPIRVShaderModification() const {
    return Modification(GetCurrentTranslation().GetModification());
  }

  bool IsSPIRVVertexShader() const {
    return IsVertexShader() && !Shader::IsHostVertexShaderTypeDomain(
                                   GetSPIRVShaderModification().vertex.host_vertex_shader_type);
  }
  bool IsSPIRVTessEvalShader() const {
    return IsVertexShader() && Shader::IsHostVertexShaderTypeDomain(
                                   GetSPIRVShaderModification().vertex.host_vertex_shader_type);
  }
  bool IsSPIRVComputeShader() const {
    return IsVertexShader() && GetSPIRVShaderModification().vertex.host_vertex_shader_type ==
                                   Shader::HostVertexShaderType::kMemExportCompute;
  }
  bool IsSPIRVRectangleListVertexLoopEnabled() const {
    return IsSPIRVVertexShader() && GetSPIRVShaderModification().vertex.host_vertex_shader_type ==
                                        Shader::HostVertexShaderType::kRectangleListAsTriangleStrip;
  }

  bool IsExecutionModeEarlyFragmentTests() const {
    return IsPixelShader() &&
           GetSPIRVShaderModification().pixel.depth_stencil_mode ==
               Modification::DepthStencilMode::kEarlyHint &&
           !edram_fragment_shader_interlock_ && GetCurrentShader().IsImplicitEarlyZWriteAllowed();
  }
  bool IsWritingFloat24Depth() const {
    REX_ASSERT(IsPixelShader());
    if (edram_fragment_shader_interlock_) {
      return false;
    }
    Modification::DepthStencilMode depth_stencil_mode =
        GetSPIRVShaderModification().pixel.depth_stencil_mode;
    return depth_stencil_mode == Modification::DepthStencilMode::kFloat24Truncating ||
           depth_stencil_mode == Modification::DepthStencilMode::kFloat24Rounding;
  }
  bool IsSampleRate() const {
    REX_ASSERT(IsPixelShader());
    return IsSampleRateShading(GetSPIRVShaderModification(), edram_fragment_shader_interlock_,
                               GetCurrentShader().IsDepthWritten());
  }

  u32 GetModificationInterpolatorMask() const {
    Modification modification = GetSPIRVShaderModification();
    return IsVertexShader() ? modification.vertex.interpolator_mask
                            : modification.pixel.interpolator_mask;
  }

  u32 GetFlatInterpolatorCopyMask() const {
    Modification modification = GetSPIRVShaderModification();
    if (IsVertexShader()) {
      return (modification.vertex.flat_interpolator_copies && !IsSPIRVComputeShader())
                 ? features_.GetFlatInterpolatorCopyMask(modification.vertex.interpolator_mask)
                 : 0;
    }
    if (is_depth_only_fragment_shader_ ||
        !AreInterpolatorsFlat(modification, edram_fragment_shader_interlock_)) {
      return 0;
    }
    return features_.GetFlatInterpolatorCopyMask(modification.pixel.interpolator_mask);
  }

  u32 GetPSParamGenInterpolator() const;

  void StartNewBlockIfTerminated();

  void StartVertexOrTessEvalShaderBeforeMain();
  void StartVertexOrTessEvalShaderInMain();
  void CompleteVertexOrTessEvalShaderInMain();
  void StoreVertexGenIndex(spv::Id vertex_index);
  spv::Id MakeCullingDistanceAsClip(spv::Id is_outside);
  u32 GetOutputPerVertexMemberCullingDistance() const;
  u32 GetOutputCullingDistanceFirst() const;

  void StartFragmentShaderBeforeMain();
  void StartFragmentShaderInMain();
  void CompleteFragmentShaderInMain();
  spv::Id EmitAlpha2Bit(bool is_cut, spv::Id alpha);
  spv::Id EmitAlphaSquare2Bit(bool is_cut, spv::Id alpha);

  void UpdateExecConditionals(ParsedExecInstruction::Type type, u32 bool_constant_index,
                              bool condition);
  void UpdateInstructionPredication(bool predicated, bool condition);
  void CloseInstructionPredication();
  void CloseExecConditionals();

  spv::Id GetStorageAddressingIndex(InstructionStorageAddressingMode addressing_mode,
                                    u32 storage_index, bool is_float_constant = false);
  spv::Id LoadOperandStorage(const InstructionOperand& operand);
  spv::Id ApplyOperandModifiers(spv::Id operand_value, const InstructionOperand& original_operand,
                                bool invert_negate = false, bool force_absolute = false);
  spv::Id GetUnmodifiedOperandComponents(spv::Id operand_storage,
                                         const InstructionOperand& original_operand,
                                         u32 components);
  spv::Id GetOperandComponents(spv::Id operand_storage, const InstructionOperand& original_operand,
                               u32 components, bool invert_negate = false,
                               bool force_absolute = false) {
    return ApplyOperandModifiers(
        GetUnmodifiedOperandComponents(operand_storage, original_operand, components),
        original_operand, invert_negate, force_absolute);
  }
  void GetOperandScalarXY(spv::Id operand_storage, const InstructionOperand& original_operand,
                          spv::Id& a_out, spv::Id& b_out, bool invert_negate = false,
                          bool force_absolute = false);
  spv::Id GetAbsoluteOperand(spv::Id operand_storage, const InstructionOperand& original_operand);
  void StoreResult(const InstructionResult& result, spv::Id value,
                   bool can_store_memexport_address = false);

  spv::Id ZeroIfAnyOperandIsZero(spv::Id value, spv::Id operand_0_abs, spv::Id operand_1_abs);

  class ALUCodeEmitter;
  spv::Id ALUAdd(spv::Id a, spv::Id b);
  spv::Id ALUSubtract(spv::Id a, spv::Id b);
  spv::Id ALUMultiply(spv::Id a, spv::Id b);
  spv::Id ALUMultiplyAdd(spv::Id a, spv::Id b, spv::Id c);
  bool UsesExactMath() const {
    return (IsVertexShader() ? vertex_math_ : pixel_math_) == MathAccuracy::kExact;
  }
  spv::Id ALUFlushCompareOperand(spv::Id value);
  spv::Id ALUCompare(spv::Op op, spv::Id a, spv::Id b);
  void KillPixel(spv::Id condition, u8 memexport_em_potentially_written_before);
  spv::Id ProcessVectorALUOperation(const ParsedALUInstruction& instr,
                                    u8 memexport_em_potentially_written_before,
                                    bool& predicate_written);
  spv::Id ReduceFloatPrecision(spv::Id value, u32 mantissa_bits);
  spv::Id ProcessScalarALUOperation(const ParsedALUInstruction& instr,
                                    u8 memexport_em_potentially_written_before,
                                    bool& predicate_written);

  spv::Id EndianSwap32Uint(spv::Id value, spv::Id endian);
  spv::Id EndianSwap128Uint4(spv::Id value, spv::Id endian);

  spv::Id LoadUint32FromSharedMemory(spv::Id address_dwords_int);
  void StoreUint32ToSharedMemory(spv::Id value, spv::Id address_dwords_int,
                                 spv::Id replace_mask = spv::NoResult);

  bool IsMemExportSupported() const {
    if (IsPixelShader()) {
      return features_.fragment_stores_and_atomics;
    }
    return features_.vertex_pipeline_stores_and_atomics || IsSPIRVComputeShader();
  }

  bool IsMemoryExportUsed() const {
    return GetCurrentShader().GetMemExportEMWritten() && IsMemExportSupported();
  }

  void ExportToMemory(u8 export_em);

  spv::Id PWLGammaToLinear(spv::Id gamma, bool gamma_pre_saturated);

  size_t FindOrAddTextureBinding(u32 fetch_constant, xenos::FetchOpDimension dimension,
                                 bool is_signed);
  size_t FindOrAddSamplerBinding(u32 fetch_constant, xenos::TextureFilter mag_filter,
                                 xenos::TextureFilter min_filter, xenos::TextureFilter mip_filter,
                                 xenos::AnisoFilter aniso_filter);
  void SampleTexture(spv::Builder::TextureParameters& texture_parameters,
                     spv::ImageOperandsMask image_operands_mask, spv::Id image_unsigned,
                     spv::Id image_signed, spv::Id sampler, spv::Id is_any_unsigned,
                     spv::Id is_any_signed, spv::Id& result_unsigned_out,
                     spv::Id& result_signed_out);
  spv::Id QueryTextureLOD(spv::Builder::TextureParameters& texture_parameters,
                          spv::Id image_unsigned, spv::Id image_signed, spv::Id sampler,
                          spv::Id is_all_signed);
  struct CubeFace {
    spv::Id s_axis;
    spv::Id t_axis;
    spv::Id major_axis;
    spv::Id s;
    spv::Id t;
    spv::Id direction;
  };
  spv::Id GetOffsetFaceCoordinate(spv::Id face_coordinate, spv::Id offset,
                                  spv::Id offset_coordinate, spv::Id counts_texels,
                                  bool coordinate_snap);
  CubeFace GetCubeFace(const spv::Id (&coordinates)[3]);
  spv::Id GetCubeFaceGradient(const CubeFace& face, spv::Id direction_gradient);
  spv::Id GetIsotropicLOD(spv::Id type_gradient, spv::Id gradient_h, spv::Id gradient_v,
                          spv::Id texel_scale);
  spv::Id DecodeTextureUnsignedBiased(spv::Id value, spv::Id conversion_bits, u32 component,
                                      bool point_sampled);
  void LoadTextureWeights(const ParsedTextureFetchInstruction& instr, u32 axes,
                          spv::Id (&result)[4]);
  spv::Id ConvertTextureGamma(spv::Id value, spv::Id is_point_sampled);
  void ConvertTextureFixedPoint(spv::Id conversion_bits, spv::Id is_point_sampled,
                                bool point_sampling_possible, u32 result_components,
                                spv::Id (&result)[4]);

  spv::Id LoadMSAASamplesFromFlags();
  bool FSIIsDepthStencilOff() const {
    REX_ASSERT(edram_fragment_shader_interlock_);
    return GetSPIRVShaderModification().pixel_interlock.depth_stencil_off != 0;
  }
  std::optional<xenos::MSAASamples> FSIBakedMSAASamples() const {
    if (!edram_fragment_shader_interlock_ || !IsPixelShader()) {
      return std::nullopt;
    }
    return DecodeInterlockMSAASamples(GetSPIRVShaderModification().pixel_interlock.msaa_samples);
  }
  bool FSIIsRTBlendingOff() const {
    REX_ASSERT(edram_fragment_shader_interlock_);
    return GetSPIRVShaderModification().pixel_interlock.no_rt_blending != 0;
  }
  bool FSIIsAlpha2Bit(xenos::ColorRenderTargetFormat format) const {
    REX_ASSERT(edram_fragment_shader_interlock_);
    return draw_state::IsAlpha2BitFormat(format) &&
           GetSPIRVShaderModification().pixel_interlock.alpha_2bit != 0;
  }
  std::optional<xenos::ColorRenderTargetFormat> FSIBakedRTFormat(u32 rt) const {
    if (!edram_fragment_shader_interlock_ || !IsPixelShader() || rt >= 3 ||
        !(GetCurrentShader().GetWritesColorTargets() & (UINT32_C(1) << rt))) {
      return std::nullopt;
    }
    const Modification::PixelShaderInterlockModification modification =
        GetSPIRVShaderModification().pixel_interlock;
    if (!modification.rt_formats_baked) {
      return std::nullopt;
    }
    const u32 formats[] = {modification.rt0_format, modification.rt1_format,
                           modification.rt2_format};
    return static_cast<xenos::ColorRenderTargetFormat>(formats[rt]);
  }
  u32 FSISampleLoopCount() const {
    std::optional<xenos::MSAASamples> msaa_samples = FSIBakedMSAASamples();
    return msaa_samples ? UINT32_C(1) << std::to_underlying(*msaa_samples) : 4;
  }
  spv::Id FSIMSAASamples() {
    std::optional<xenos::MSAASamples> msaa_samples = FSIBakedMSAASamples();
    return msaa_samples ? builder_->makeUintConstant(std::to_underlying(*msaa_samples))
                        : LoadMSAASamplesFromFlags();
  }
  bool FSIIsDepthStencilEarly() const {
    REX_ASSERT(edram_fragment_shader_interlock_);
    return !is_depth_only_fragment_shader_ && !GetCurrentShader().IsDepthWritten() &&
           !GetCurrentShader().GetMemExportEMWritten() && !FSIIsDepthStencilOff();
  }
  spv::Id AlphaTest(spv::Id function, spv::Id alpha, spv::Id reference);

  void FSILoadSampleMask(spv::Id msaa_samples);
  void FSILoadEDRAMOffsets(spv::Id msaa_samples);
  spv::Id FSIAddSampleOffset(spv::Id sample_0_address, u32 sample_index,
                             spv::Id is_64bpp = spv::NoResult);
  void FSIDepthStencilTest(spv::Id msaa_samples, bool sample_mask_potentially_narrowed_previously);
  void FSILoadLateDepthAndSlope();
  std::array<spv::Id, 2> FSIClampAndPackColor(spv::Id color_float4, spv::Id format_with_flags,
                                              std::optional<xenos::ColorRenderTargetFormat> format,
                                              bool is_blended);
  std::array<spv::Id, 4> FSIUnpackColor(
      std::array<spv::Id, 2> color_packed, spv::Id format_with_flags,
      std::optional<xenos::ColorRenderTargetFormat> format = std::nullopt);
  spv::Id FSIFlushNaNAndClampForBlending(spv::Id color_or_alpha, spv::Id is_fixed_point,
                                         spv::Id min_value, spv::Id max_value);
  spv::Id FSIApplyColorBlendFactor(spv::Id value, spv::Id is_fixed_point, spv::Id clamp_min_value,
                                   spv::Id clamp_max_value, spv::Id factor, spv::Id source_color,
                                   spv::Id source_alpha, spv::Id dest_color, spv::Id dest_alpha,
                                   spv::Id constant_color, spv::Id constant_alpha);
  spv::Id FSIApplyAlphaBlendFactor(spv::Id value, spv::Id is_fixed_point, spv::Id clamp_min_value,
                                   spv::Id clamp_max_value, spv::Id factor, spv::Id source_alpha,
                                   spv::Id dest_alpha, spv::Id constant_alpha);
  spv::Id FSIBlendColorOrAlphaWithUnclampedResult(
      spv::Id is_fixed_point, spv::Id clamp_min_value, spv::Id clamp_max_value,
      spv::Id source_color_clamped, spv::Id source_alpha_clamped, spv::Id dest_color,
      spv::Id dest_alpha, spv::Id constant_color_clamped, spv::Id constant_alpha_clamped,
      spv::Id equation, spv::Id source_factor, spv::Id dest_factor);

  Features features_;
  bool native_2x_msaa_with_attachments_;
  bool native_2x_msaa_no_attachments_;

  bool edram_fragment_shader_interlock_;
  u32 draw_resolution_scale_x_;
  u32 draw_resolution_scale_y_;

  bool is_depth_only_fragment_shader_ = false;

  std::unique_ptr<SPIRVBuilder> builder_;

  std::vector<spv::Id> id_vector_temp_;
  std::vector<spv::Id> id_vector_inner_temp_;
  std::vector<unsigned int> uint_vector_temp_;
  std::vector<unsigned int> uint_vector_inner_temp_;

  spv::Id ext_inst_glsl_std_450_;

  spv::Id type_void_;

  union {
    struct {
      spv::Id type_bool;
      spv::Id type_bool2;
      spv::Id type_bool3;
      spv::Id type_bool4;
    };
    spv::Id type_bool_vectors[4];
  };
  union {
    struct {
      spv::Id type_int;
      spv::Id type_int2;
      spv::Id type_int3;
      spv::Id type_int4;
    };
    spv::Id type_int_vectors[4];
  };
  union {
    struct {
      spv::Id type_uint;
      spv::Id type_uint2;
      spv::Id type_uint3;
      spv::Id type_uint4;
    };
    spv::Id type_uint_vectors[4];
  };
  union {
    struct {
      spv::Id type_float;
      spv::Id type_float2;
      spv::Id type_float3;
      spv::Id type_float4;
    };
    spv::Id type_float_vectors[4];
  };

  spv::Id const_int_0_;
  spv::Id const_int4_0_;
  spv::Id const_uint_0_;
  spv::Id const_uint4_0_;
  union {
    struct {
      spv::Id const_float_0;
      spv::Id const_float2_0;
      spv::Id const_float3_0;
      spv::Id const_float4_0;
    };
    spv::Id const_float_vectors_0[4];
  };
  union {
    struct {
      spv::Id const_float_1;
      spv::Id const_float2_1;
      spv::Id const_float3_1;
      spv::Id const_float4_1;
    };
    spv::Id const_float_vectors_1[4];
  };
  spv::Id const_float2_0_1_;

  enum SystemConstantIndex : u8 {
    kSystemConstantFlags,
    kSystemConstantVertexIndexLoadAddress,
    kSystemConstantVertexIndexEndian,
    kSystemConstantLineLoopClosingIndex,
    kSystemConstantVertexBaseIndex,
    kSystemConstantVertexIndexReset,
    kSystemConstantComputeMemExportVertexCount,
    kSystemConstantUserClipPlanes,
    kSystemConstantVertexIndexMin,
    kSystemConstantVertexIndexMax,
    kSystemConstantNDCScale,
    kSystemConstantPointVertexDiameterMin,
    kSystemConstantNDCOffset,
    kSystemConstantPointVertexDiameterMax,
    kSystemConstantPointConstantDiameter,
    kSystemConstantPointScreenDiameterToNDCRadius,
    kSystemConstantTexturesResolutionScaled,
    kSystemConstantInterpolatorsFlat,
    kSystemConstantTextureSwizzledSigns,
    kSystemConstantTextureSwizzles,
    kSystemConstantAlphaTestReference,
    kSystemConstantAlphaToMask,
    kSystemConstantEDRAM32bppTilePitchDwordsScaled,
    kSystemConstantEDRAMDepthBaseDwordsScaled,
    kSystemConstantColorExpBias,
    kSystemConstantEDRAMPolyOffsetFrontScale,
    kSystemConstantEDRAMPolyOffsetBackScale,
    kSystemConstantEDRAMPolyOffsetFrontOffset,
    kSystemConstantEDRAMPolyOffsetBackOffset,
    kSystemConstantEDRAMStencilFront,
    kSystemConstantEDRAMStencilBack,
    kSystemConstantEDRAMRTBaseDwordsScaled,
    kSystemConstantEDRAMRTFormatFlags,
    kSystemConstantEDRAMRTBlendFactorsOps,
    kSystemConstantEDRAMRTKeepMask,
    kSystemConstantEDRAMRTClamp,
    kSystemConstantEDRAMBlendConstant,
    kSystemConstantTextureConversionBits,
    kSystemConstantTextureLayerBorderColors,
  };
  spv::Id uniform_system_constants_;
  spv::Id uniform_float_constants_;
  spv::Id uniform_bool_loop_constants_;
  spv::Id uniform_fetch_constants_;

  spv::Id buffers_shared_memory_;
  spv::Id buffer_edram_;

  std::vector<TextureBinding> texture_bindings_;
  u32 forced_filtering_texture_mask_;
  u32 base_map_fetch_texture_mask_;
  std::vector<SamplerBinding> sampler_bindings_;

  spv::Id input_vertex_index_;
  spv::Id input_primitive_id_;
  spv::Id input_tess_coord_;
  spv::Id input_patch_control_point_indices_;
  spv::Id input_point_coordinates_;
  spv::Id input_fragment_coordinates_;
  spv::Id input_front_facing_;
  spv::Id input_sample_id_;
  spv::Id input_sample_mask_;

  std::array<spv::Id, xenos::kMaxInterpolators> input_output_interpolators_;
  std::array<spv::Id, xenos::kMaxInterpolators> input_output_interpolators_flat_;

  spv::Id output_point_coordinates_;
  spv::Id output_point_size_;

  enum OutputPerVertexMember : u8 {
    kOutputPerVertexMemberPosition,
    kOutputPerVertexMemberClipDistance,
    kOutputPerVertexMemberCullDistance,
    kOutputPerVertexMemberCountMax,
  };
  u32 output_per_vertex_member_count_;
  u32 output_per_vertex_member_clip_distance_;
  u32 output_per_vertex_member_cull_distance_;
  spv::Id type_output_per_vertex_;
  spv::Id output_per_vertex_;

  std::array<spv::Id, xenos::kMaxColorRenderTargets> output_or_var_fragment_data_;
  spv::Id output_fragment_data_rt0_blend_source_;
  spv::Id output_fragment_depth_;
  spv::Id output_fragment_sample_mask_;

  std::vector<spv::Id> main_interface_;
  spv::Function* function_main_;
  spv::Id main_system_constant_flags_;
  spv::Id var_main_predicate_;
  spv::Id var_main_loop_count_;
  spv::Id var_main_loop_address_;
  spv::Id var_main_call_return_addresses_;
  spv::Id var_main_call_depth_;
  spv::Id var_main_address_register_;
  spv::Id previous_address_register_ = spv::NoResult;
  spv::Id var_main_previous_scalar_;
  spv::Id var_main_vfetch_address_;
  spv::Id var_main_tfetch_lod_;
  spv::Id var_main_tfetch_gradients_h_;
  spv::Id var_main_tfetch_gradients_v_;
  spv::Id var_main_registers_;
  bool scaled_texture_offsets_ = true;
  MathAccuracy vertex_math_ = MathAccuracy::kFast;
  MathAccuracy pixel_math_ = MathAccuracy::kFast;
  MathAccuracy texture_fetch_ = MathAccuracy::kFast;
  spv::Id var_main_memexport_address_;
  spv::Id var_main_memexport_data_[xenos::ucode::kMaxMemExportElementCount];
  spv::Id var_main_memexport_data_written_;
  spv::Id main_memexport_allowed_;
  spv::Id var_main_rectangle_guest_vertex_index_;
  spv::Id var_main_rectangle_per_vertex_;
  static constexpr size_t kMaxRectanglePerVertexDistances = 8;
  std::array<spv::Id, kMaxRectanglePerVertexDistances> var_main_rectangle_clip_distances_;
  std::array<spv::Id, kMaxRectanglePerVertexDistances> var_main_rectangle_cull_distances_;
  std::array<spv::Id, xenos::kMaxInterpolators> var_main_rectangle_interpolators_;
  spv::Id var_main_point_size_edge_flag_kill_vertex_;
  spv::Id var_main_kill_pixel_;
  spv::Id var_main_fragment_depth_;
  spv::Id var_main_fsi_color_written_;
  spv::Id main_fsi_sample_mask_;
  spv::Id main_fsi_address_depth_;
  spv::Id main_fsi_offset_32bpp_;
  spv::Id main_fsi_offset_64bpp_;
  std::array<spv::Id, 4> main_fsi_late_write_depth_stencil_;
  spv::Id main_fsi_late_depth_unbiased_;
  std::array<spv::Id, 2> main_fsi_late_depth_dxy_;
  spv::Block* main_fsi_early_depth_stencil_execute_quad_merge_;
  spv::Block* main_loop_header_;
  spv::Block* main_loop_continue_;
  spv::Block* main_loop_merge_;
  spv::Block* main_loop_exit_;
  spv::Id main_loop_pc_next_;
  spv::Block* main_switch_header_;
  std::unique_ptr<spv::Instruction> main_switch_op_;
  spv::Block* main_switch_merge_;
  std::vector<spv::Id> main_switch_next_pc_phi_operands_;

  spv::Block* cf_exec_conditional_merge_;
  spv::Block* cf_instruction_predicate_merge_;
  u32 cf_exec_bool_constant_or_predicate_;
  static constexpr u32 kCFExecBoolConstantPredicate = UINT32_MAX;
  bool cf_exec_condition_;
  bool cf_instruction_predicate_condition_;
  bool cf_exec_predicate_written_;
};

}  // namespace rex::gpu
