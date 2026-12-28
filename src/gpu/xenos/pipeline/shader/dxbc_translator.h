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

#include <cstddef>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#include <rex/assert.h>
#include "gpu/xenos/draw_state.h"
#include "gpu/xenos/format/dxbc.h"
#include <rex/xenos/format.h>
#include <rex/xenos/state.h>
#include <rex/xenos/ucode.h>
#include "xenos/shader/translator.h"
#include <rex/math.h>
#include <rex/string/text.h>
#include "gpu/xenos/host/graphics_provider.h"
#include "gpu/xenos/xenos_settings.h"

namespace rex::gpu {

struct DXBCOptions {
  bool source_map = false;
  bool use_switch = true;
  bool fuzzy_alpha_epsilon = false;
  bool scaled_texture_offsets = true;
  MathAccuracy vertex_math = MathAccuracy::kFast;
  MathAccuracy pixel_math = MathAccuracy::kFast;
  MathAccuracy texture_fetch = MathAccuracy::kFast;
};

class DXBCShaderTranslator : public ShaderTranslator {
 public:
  DXBCShaderTranslator(const XenosSettings& settings, const DXBCOptions& options,
                       gpu::GraphicsProvider::GPUVendorID vendor_id, bool bindless_resources_used,
                       bool edram_rov_used, bool gamma_render_target_as_unorm8 = false,
                       bool msaa_2x_supported = true, u32 draw_resolution_scale_x = 1,
                       u32 draw_resolution_scale_y = 1, bool force_emit_source_map = false);
  ~DXBCShaderTranslator() override;

  void SetOptions(const DXBCOptions& options);

  union Modification {
    static constexpr u32 kVersion = 0x20261227;

    using DepthStencilMode = draw_state::PixelShaderDepthStencilMode;

    u64 value;
    struct VertexShaderModification {
      u32 interpolator_mask : xenos::kMaxInterpolators;
      u32 user_clip_plane_count : 3;
      u32 user_clip_plane_cull : 1;
      u32 vertex_kill_and : 1;
      u32 output_point_size : 1;
      u32 dynamic_addressable_register_count : 8;
      u32 point_ps_ucp_mode : 2;
      Shader::HostVertexShaderType host_vertex_shader_type : Shader::kHostVertexShaderTypeBitCount;
      u32 gen_index_vtx : 1;
      u32 persp_corr_dis : 1;
    } vertex;
    struct PixelShaderModification {
      u32 interpolator_mask : xenos::kMaxInterpolators;
      u32 interpolators_centroid : xenos::kMaxInterpolators;
      u32 param_gen_enable : 1;
      u32 param_gen_interpolator : 4;
      u32 param_gen_point : 1;
      u32 dynamic_addressable_register_count : 7;
      u32 rov_alpha_2bit : 1;
      DepthStencilMode depth_stencil_mode : 2;
      u32 rov_depth_stencil_disabled : 1;
      u32 rov_rt0_format : 4;
      u32 rov_rt1_format : 4;
      u32 rov_rt2_format : 4;
      u32 rov_no_blend : 1;
      u32 interpolators_flat : 1;
      u32 interpolators_smooth_centroid : 1;
    } pixel;
    struct PixelShaderRTVModification {
      u32 interpolator_mask : xenos::kMaxInterpolators;
      u32 interpolators_centroid : xenos::kMaxInterpolators;
      u32 param_gen_enable : 1;
      u32 param_gen_interpolator : 4;
      u32 param_gen_point : 1;
      u32 dynamic_addressable_register_count : 7;
      u32 alpha_2bit_is_cut : 1;
      DepthStencilMode depth_stencil_mode : 2;
      u32 premultiply_color_by_source_alpha : xenos::kMaxColorRenderTargets;
      u32 premultiply_alpha_by_source_alpha : xenos::kMaxColorRenderTargets;
      draw_state::RT0DualSource rt0_dual_source : 2;
      u32 premultiply_source_alpha_fixed16_scaled : xenos::kMaxColorRenderTargets;
      u32 interpolators_flat : 1;
      u32 interpolators_smooth_centroid : 1;
    } pixel_rtv;

    u32 GetAlpha2BitTargets() const {
      return pixel_rtv.premultiply_source_alpha_fixed16_scaled &
             ~(pixel_rtv.premultiply_color_by_source_alpha |
               pixel_rtv.premultiply_alpha_by_source_alpha);
    }
    void SetAlpha2BitOutputs(const draw_state::Alpha2BitOutputs& outputs) {
      pixel_rtv.premultiply_source_alpha_fixed16_scaled |=
          outputs.targets & ~(pixel_rtv.premultiply_color_by_source_alpha |
                              pixel_rtv.premultiply_alpha_by_source_alpha);
      pixel_rtv.alpha_2bit_is_cut = static_cast<u32>(outputs.is_cut);
      if (outputs.rt0_dual_source != draw_state::RT0DualSource::kNone) {
        pixel_rtv.rt0_dual_source = outputs.rt0_dual_source;
      }
    }

    static constexpr u32 kROVColorFormatRenderTargets =
        draw_state::kInterlockSpecializedRenderTargets;

    static constexpr u32 EncodeROVColorFormat(xenos::ColorRenderTargetFormat format) {
      REX_ASSERT(xenos::IsColorRenderTargetFormatValid(format));
      return static_cast<u32>(format) ^ 8;
    }
    static constexpr std::optional<xenos::ColorRenderTargetFormat> DecodeROVColorFormat(u32 code) {
      if (!code) {
        return std::nullopt;
      }
      return static_cast<xenos::ColorRenderTargetFormat>(code ^ 8);
    }

    explicit Modification(u64 modification_value = 0) : value(modification_value) {
      REX_STATIC_ASSERT_SIZE(*this, sizeof(value));
    }

    u32 GetCentroidInterpolators() const {
      if (pixel.interpolators_flat) {
        return pixel.interpolators_smooth_centroid
                   ? pixel.interpolator_mask & ~u32{pixel.interpolators_centroid}
                   : 0;
      }
      return pixel.interpolators_centroid & pixel.interpolator_mask;
    }
    u32 GetFlatInterpolators() const {
      return pixel.interpolators_flat ? pixel.interpolators_centroid & pixel.interpolator_mask : 0;
    }
    void SetFlatInterpolators(u32 interpolators) {
      interpolators &= pixel.interpolator_mask;
      if (!interpolators) {
        return;
      }
      const u32 smooth = pixel.interpolator_mask & ~interpolators;
      pixel.interpolators_smooth_centroid =
          static_cast<u32>(smooth && (GetCentroidInterpolators() & smooth) == smooth);
      pixel.interpolators_centroid =
          (pixel.interpolators_centroid & ~u32{pixel.interpolator_mask}) | interpolators;
      pixel.interpolators_flat = 1;
    }
    std::optional<xenos::MSAASamples> GetROVMSAASamples() const {
      const u32 mode = static_cast<u32>(pixel.depth_stencil_mode);
      if (!mode) {
        return std::nullopt;
      }
      return static_cast<xenos::MSAASamples>(mode - 1);
    }
    void SetROVMSAASamples(xenos::MSAASamples samples) {
      REX_ASSERT(samples <= xenos::MSAASamples::k4X);
      pixel.depth_stencil_mode = static_cast<DepthStencilMode>(static_cast<u32>(samples) + 1);
    }

    std::optional<xenos::ColorRenderTargetFormat> GetROVColorFormat(u32 rt_index) const {
      switch (rt_index) {
        case 0:
          return DecodeROVColorFormat(pixel.rov_rt0_format);
        case 1:
          return DecodeROVColorFormat(pixel.rov_rt1_format);
        case 2:
          return DecodeROVColorFormat(pixel.rov_rt2_format);
        default:
          return std::nullopt;
      }
    }
    void SetROVColorFormat(u32 rt_index, xenos::ColorRenderTargetFormat format) {
      REX_ASSERT(rt_index < kROVColorFormatRenderTargets);
      const u32 code = EncodeROVColorFormat(format);
      switch (rt_index) {
        case 0:
          pixel.rov_rt0_format = code;
          break;
        case 1:
          pixel.rov_rt1_format = code;
          break;
        case 2:
          pixel.rov_rt2_format = code;
          break;
        default:
          break;
      }
    }

    u32 GetVertexClipDistanceCount() const {
      return vertex.user_clip_plane_cull ? 0 : vertex.user_clip_plane_count;
    }
    u32 GetVertexCullDistanceCount() const {
      return (vertex.user_clip_plane_cull ? vertex.user_clip_plane_count : 0) +
             vertex.vertex_kill_and;
    }
  };

  enum class CbufferRegister : u8 {
    kSystemConstants,
    kFloatConstants,
    kBoolLoopConstants,
    kFetchConstants,
    kDescriptorIndices,
  };

  enum : u32 {
    kSysFlagSharedMemoryIsUAVShift,
    kSysFlagXYDividedByWShift,
    kSysFlagZDividedByWShift,
    kSysFlagWNotReciprocalShift,
    kSysFlagPrimitivePolygonalShift,
    kSysFlagPrimitiveLineShift,
    kSysFlagDepthFloat24Shift,
    kSysFlagAlphaPassIfLessShift,
    kSysFlagAlphaPassIfEqualShift,
    kSysFlagAlphaPassIfGreaterShift,
    kSysFlagConvertColor0ToGammaShift,
    kSysFlagConvertColor1ToGammaShift,
    kSysFlagConvertColor2ToGammaShift,
    kSysFlagConvertColor3ToGammaShift,

    kSysFlagROVDepthStencilShift,
    kSysFlagROVDepthPassIfLessShift,
    kSysFlagROVDepthPassIfEqualShift,
    kSysFlagROVDepthPassIfGreaterShift,
    kSysFlagROVDepthWriteShift,
    kSysFlagROVStencilTestShift,
    kSysFlagROVDepthStencilEarlyWriteShift,

    kSysFlagCount,

    kSysFlagSharedMemoryIsUAV = 1u << kSysFlagSharedMemoryIsUAVShift,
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
    kSysFlagROVDepthStencil = 1u << kSysFlagROVDepthStencilShift,
    kSysFlagROVDepthPassIfLess = 1u << kSysFlagROVDepthPassIfLessShift,
    kSysFlagROVDepthPassIfEqual = 1u << kSysFlagROVDepthPassIfEqualShift,
    kSysFlagROVDepthPassIfGreater = 1u << kSysFlagROVDepthPassIfGreaterShift,
    kSysFlagROVDepthWrite = 1u << kSysFlagROVDepthWriteShift,
    kSysFlagROVStencilTest = 1u << kSysFlagROVStencilTestShift,
    kSysFlagROVDepthStencilEarlyWrite = 1u << kSysFlagROVDepthStencilEarlyWriteShift,
  };
  static_assert(kSysFlagCount <= 32, "Too many flags in the system constants");

  struct SystemConstants {
    u32 flags;
    union {
      struct {
        f32 tessellation_factor_range_min;
        f32 tessellation_factor_range_max;
      };
      f32 tessellation_factor_range[2];
    };
    u32 line_loop_closing_index;

    xenos::Endian vertex_index_endian;
    u32 vertex_index_offset;
    union {
      struct {
        u32 vertex_index_min;
        u32 vertex_index_max;
      };
      u32 vertex_index_min_max[2];
    };

    f32 user_clip_planes[6][4];

    f32 ndc_scale[3];
    f32 point_vertex_diameter_min;

    f32 ndc_offset[3];
    f32 point_vertex_diameter_max;

    f32 point_constant_diameter[2];
    f32 point_screen_diameter_to_ndc_radius[2];

    u32 texture_swizzled_signs[8];

    u32 textures_resolution_scaled;
    u32 sample_count_log2[2];
    f32 alpha_test_reference;

    u32 alpha_to_mask;
    u32 edram_32bpp_tile_pitch_dwords_scaled;
    u32 edram_depth_base_dwords_scaled;
    u32 padding_edram_depth_base_dwords_scaled;

    f32 color_exp_bias[4];

    union {
      struct {
        f32 edram_poly_offset_front_scale;
        f32 edram_poly_offset_front_offset;
      };
      f32 edram_poly_offset_front[2];
    };
    union {
      struct {
        f32 edram_poly_offset_back_scale;
        f32 edram_poly_offset_back_offset;
      };
      f32 edram_poly_offset_back[2];
    };

    union {
      struct {
        u32 edram_stencil_front_reference;
        u32 edram_stencil_front_read_mask;
        u32 edram_stencil_front_write_mask;
        u32 edram_stencil_front_func_ops;

        u32 edram_stencil_back_reference;
        u32 edram_stencil_back_read_mask;
        u32 edram_stencil_back_write_mask;
        u32 edram_stencil_back_func_ops;
      };
      struct {
        u32 edram_stencil_front[4];
        u32 edram_stencil_back[4];
      };
      u32 edram_stencil[2][4];
    };

    u32 edram_rt_base_dwords_scaled[4];

    u32 edram_rt_format_flags[4];

    f32 edram_rt_clamp[4][4];

    u32 edram_rt_keep_mask[4][2];

    u32 edram_rt_blend_factors_ops[4];

    f32 edram_blend_constant[4];

    alignas(16) u32 texture_conversion_bits[32];

    f32 texture_layer_border_colors[32][4];

   private:
    friend class DXBCShaderTranslator;

    enum class Index : u8 {
      kFlags,
      kTessellationFactorRange,
      kLineLoopClosingIndex,

      kVertexIndexEndian,
      kVertexIndexOffset,
      kVertexIndexMinMax,

      kUserClipPlanes,

      kNDCScale,
      kPointVertexDiameterMin,

      kNDCOffset,
      kPointVertexDiameterMax,

      kPointConstantDiameter,
      kPointScreenDiameterToNDCRadius,

      kTextureSwizzledSigns,

      kTexturesResolutionScaled,
      kSampleCountLog2,
      kAlphaTestReference,

      kAlphaToMask,
      kEDRAM32bppTilePitchDwordsScaled,
      kEDRAMDepthBaseDwordsScaled,

      kColorExpBias,

      kEDRAMPolyOffsetFront,
      kEDRAMPolyOffsetBack,

      kEDRAMStencil,

      kEDRAMRTBaseDwordsScaled,

      kEDRAMRTFormatFlags,

      kEDRAMRTClamp,

      kEDRAMRTKeepMask,

      kEDRAMRTBlendFactorsOps,

      kEDRAMBlendConstant,

      kTextureConversionBits,

      kTextureLayerBorderColors,

      kCount,
    };
    static_assert(std::to_underlying(Index::kCount) <= 64,
                  "Too many system constants, can't use uint64_t for usage bits");
  };

  static constexpr size_t kSystemConstantsSizeBeforeLayerBorders =
      offsetof(SystemConstants, texture_layer_border_colors);

  enum class SRVSpace : u8 {
    kMain,
    kBindlessTextures2DArray,
    kBindlessTextures3D,
  };

  enum class SRVMainRegister : u8 {
    kSharedMemory,
    kBindfulTexturesStart,
  };

  static constexpr u32 kMaxTextureBindingIndexBits = 8;
  static constexpr u32 kMaxTextureBindings = (1 << kMaxTextureBindingIndexBits) - 1;
  struct TextureBinding {
    u32 bindful_srv_index;
    u32 bindful_srv_rdef_name_ptr;
    u32 bindless_descriptor_index;
    u32 fetch_constant;
    xenos::FetchOpDimension dimension;
    bool is_signed;
    std::string bindful_name;
  };

  static constexpr u32 kMaxSamplerBindingIndexBits = 7;
  static constexpr u32 kMaxSamplerBindings = (1 << kMaxSamplerBindingIndexBits) - 1;
  struct SamplerBinding {
    u32 bindless_descriptor_index;
    u32 fetch_constant;
    xenos::TextureFilter mag_filter;
    xenos::TextureFilter min_filter;
    xenos::TextureFilter mip_filter;
    xenos::AnisoFilter aniso_filter;
    std::string bindful_name;
  };

  enum class UAVRegister : u8 {
    kSharedMemory,
    kEDRAM,
  };

  u64 GetDefaultVertexShaderModification(u32 dynamic_addressable_register_count,
                                         Shader::HostVertexShaderType host_vertex_shader_type =
                                             Shader::HostVertexShaderType::kVertex) const override;
  u64 GetDefaultPixelShaderModification(u32 dynamic_addressable_register_count) const override;

  std::vector<u8> CreateDepthOnlyPixelShader();

  static void PreClampedFloat32To7e3(dxbc::Assembler& a, u32 f10_temp, u32 f10_temp_component,
                                     u32 f32_temp, u32 f32_temp_component, u32 temp_temp,
                                     u32 temp_temp_component);
  static void UnclampedFloat32To7e3(dxbc::Assembler& a, u32 f10_temp, u32 f10_temp_component,
                                    u32 f32_temp, u32 f32_temp_component, u32 temp_temp,
                                    u32 temp_temp_component);
  static void Float7e3To32(dxbc::Assembler& a, const dxbc::Dest& f32, u32 f10_temp,
                           u32 f10_temp_component, u32 f10_shift, u32 temp1_temp,
                           u32 temp1_temp_component, u32 temp2_temp, u32 temp2_temp_component);
  static void PreClampedDepthTo20e4(dxbc::Assembler& a, u32 f24_temp, u32 f24_temp_component,
                                    u32 f32_temp, u32 f32_temp_component, u32 temp_temp,
                                    u32 temp_temp_component, bool round_half_up,
                                    bool remap_from_0_to_0_5);
  static void Depth20e4To32(dxbc::Assembler& a, const dxbc::Dest& f32, u32 f24_temp,
                            u32 f24_temp_component, u32 f24_shift, u32 temp1_temp,
                            u32 temp1_temp_component, u32 temp2_temp, u32 temp2_temp_component,
                            bool remap_to_0_to_0_5);

  static void PWLGammaToLinear(dxbc::Assembler& a, u32 target_temp, u32 target_temp_component,
                               u32 source_temp, u32 source_temp_component,
                               bool source_pre_saturated, u32 temp1, u32 temp1_component, u32 temp2,
                               u32 temp2_component);
  static void PWLGammaByteToRoundTripLinear(dxbc::Assembler& a, u32 target_temp,
                                            u32 target_temp_component, u32 source_temp,
                                            u32 source_temp_component, u32 temp1,
                                            u32 temp1_component, u32 temp2, u32 temp2_component);
  static void PreSaturatedLinearToPWLGamma(dxbc::Assembler& a, u32 target_temp,
                                           u32 target_temp_component, u32 source_temp,
                                           u32 source_temp_component, u32 temp_or_target,
                                           u32 temp_or_target_component, u32 temp_non_target,
                                           u32 temp_non_target_component);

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
  void ProcessJumpInstruction(const ParsedJumpInstruction& instr) override;
  void ProcessAllocInstruction(const ParsedAllocInstruction& instr, u8 export_em) override;

  void ProcessVertexFetchInstruction(const ParsedVertexFetchInstruction& instr) override;
  void ProcessTextureFetchInstruction(const ParsedTextureFetchInstruction& instr) override;
  void ProcessALUInstruction(const ParsedALUInstruction& instr,
                             u8 memexport_em_potentially_written_before) override;

 private:
  static constexpr u32 kInRegisterVSVertexIndex = 0;
  static constexpr u32 kInRegisterDSControlPointIndex = 0;

  void MarkSystemConstantUsed(SystemConstants::Index index) {
    system_constants_used_ |= static_cast<u64>(1) << static_cast<u32>(index);
  }
  dxbc::Src GetSystemConstantSrc(size_t offset, u32 swizzle) const {
    u32 first_component = static_cast<u32>((offset >> 2) & 3);
    return dxbc::Src::CB(
        cbuffer_index_system_constants_, std::to_underlying(CbufferRegister::kSystemConstants),
        static_cast<u32>(offset >> 4),
        std::min((swizzle & 3) + first_component, static_cast<u32>(3)) |
            std::min(((swizzle >> 2) & 3) + first_component, static_cast<u32>(3)) << 2 |
            std::min(((swizzle >> 4) & 3) + first_component, static_cast<u32>(3)) << 4 |
            std::min(((swizzle >> 6) & 3) + first_component, static_cast<u32>(3)) << 6);
  }
  dxbc::Src LoadSystemConstant(SystemConstants::Index index, size_t offset, u32 swizzle) {
    MarkSystemConstantUsed(index);
    return GetSystemConstantSrc(offset, swizzle);
  }
  dxbc::Src LoadFlagsSystemConstant() {
    return LoadSystemConstant(SystemConstants::Index::kFlags, offsetof(SystemConstants, flags),
                              dxbc::Src::kXXXX);
  }

  Modification GetDXBCShaderModification() const {
    return Modification(GetCurrentTranslation().GetModification());
  }

  bool IsDXBCVertexShader() const {
    return IsVertexShader() && !Shader::IsHostVertexShaderTypeDomain(
                                   GetDXBCShaderModification().vertex.host_vertex_shader_type);
  }
  bool IsDXBCDomainShader() const {
    return IsVertexShader() && Shader::IsHostVertexShaderTypeDomain(
                                   GetDXBCShaderModification().vertex.host_vertex_shader_type);
  }

  bool IsForceEarlyDepthStencilGlobalFlagEnabled() const {
    return IsPixelShader() &&
           GetDXBCShaderModification().pixel.depth_stencil_mode ==
               Modification::DepthStencilMode::kEarlyHint &&
           !edram_rov_used_ && GetCurrentShader().IsImplicitEarlyZWriteAllowed();
  }

  u32 GetModificationInterpolatorMask() const {
    Modification modification = GetDXBCShaderModification();
    return IsVertexShader() ? modification.vertex.interpolator_mask
                            : modification.pixel.interpolator_mask;
  }

  bool IsSwitchControlFlowUsed() const;

  bool TextureFetchUsesComputedLOD(const ParsedTextureFetchInstruction& instr) const {
    return instr.attributes.use_computed_lod &&
           (IsPixelShader() || instr.attributes.use_register_gradients);
  }
  void TextureFetchLOD(const ParsedTextureFetchInstruction& instr, const dxbc::Dest& lod_dest,
                       const dxbc::Src& lod_src);
  u32 GetBindlessTextureSRVIndex(xenos::FetchOpDimension dimension);
  dxbc::Src LoadTextureConversionBits(u32 tfetch_index);
  dxbc::Src LoadTextureLayerBorderColor(u32 tfetch_index);
  void DecodeTextureUnsignedBiasedComponent(u32 tfetch_index, u32 component, bool point_sampled);
  void ConvertTextureGammaComponent(u32 tfetch_index, u32 component, bool point_sampling_possible);
  void ConvertTextureFixedPoint(u32 tfetch_index, bool point_sampling_possible,
                                u32 result_components);
  void LoadTextureSize(xenos::FetchOpDimension dimension, u32 tfetch_index, u32 axes, u32 size_temp,
                       const dxbc::Src& is_3d);
  void LoadOffsetFaceCoordinate(const ParsedTextureFetchInstruction& instr, const dxbc::Src& coord,
                                f32 offset_x, f32 offset_y, u32 scaled_axes, u32 size_temp,
                                u32 size_axes, bool coordinate_snap, u32 face_temp);
  void ApplyOffsetFaceCoordinate(const ParsedTextureFetchInstruction& instr, u32 face_temp,
                                 u32 coord_temp);
  void LoadUnnormalizedCoordinateScale(u32 tfetch_index, u32 axes, u32 size_temp, u32 scale_temp);
  void LoadTextureWeights(const ParsedTextureFetchInstruction& instr, u32 axes, u32 size_temp,
                          u32 scaled_axes);
  static constexpr u32 kCubeFaceAxisSwizzles[] = {0b000110, 0b011000, 0b100100};
  void LoadCubeFace(u32 coord_temp, u32 face_temp, u32 face_axes_temp, u32 direction_temp);
  void ProjectCubeGradients(u32 face_temp, u32 face_axes_temp, u32 grad_h_temp, u32 grad_v_temp);
  void LoadVolumeFilter(const ParsedTextureFetchInstruction& instr, u32 size_and_is_3d_temp,
                        u32 grad_h_temp, u32 grad_v_temp, const dxbc::Src& lod, u32 volume_temp);
  void SelectBaseMapLevel(const ParsedTextureFetchInstruction& instr, const dxbc::Dest& level_dest,
                          const dxbc::Src& level_src);
  void SnapVolumeSlice(const ParsedTextureFetchInstruction& instr, u32 coord_temp,
                       u32 size_and_is_3d_temp, u32 volume_temp);
  void AddressTextureLayer(u32 tfetch_index, u32 volume_temp, u32 size_and_is_3d_temp,
                           u32 coord_temp);
  void SnapTextureCoordinates(const ParsedTextureFetchInstruction& instr, u32 coord_temp,
                              u32 size_and_is_3d_temp);
  void ClampTextureCoordinatesToBorder(const ParsedTextureFetchInstruction& instr, u32 coord_temp,
                                       u32 size_and_is_3d_temp, u32 size_axes);
  u32 PushSystemTemp(u32 zero_mask = 0, u32 count = 1);
  void PopSystemTemp(u32 count = 1);

  void ExportToMemory(u8 export_em);

  bool IsSampleRate() const {
    REX_ASSERT(IsPixelShader());
    return IsDSVWritingFloat24Depth() && !GetCurrentShader().IsDepthWritten();
  }
  bool IsDepthStencilSystemTempUsed() const {
    if (edram_rov_used_ && IsROVDepthStencilUsed()) {
      return true;
    }
    if (GetCurrentShader().IsDepthWritten()) {
      return true;
    }
    return false;
  }
  bool IsDSVWritingFloat24Depth() const {
    if (edram_rov_used_) {
      return false;
    }
    Modification::DepthStencilMode depth_stencil_mode =
        GetDXBCShaderModification().pixel.depth_stencil_mode;
    return depth_stencil_mode == Modification::DepthStencilMode::kFloat24Truncating ||
           depth_stencil_mode == Modification::DepthStencilMode::kFloat24Rounding;
  }
  u32 GetROVSampleCount() const {
    if (!edram_rov_used_) {
      return 0;
    }
    const std::optional<xenos::MSAASamples> samples =
        GetDXBCShaderModification().GetROVMSAASamples();
    return samples ? u32{1} << static_cast<u32>(*samples) : 0;
  }
  std::optional<xenos::ColorRenderTargetFormat> GetROVColorFormat(u32 rt_index) const {
    if (!edram_rov_used_) {
      return std::nullopt;
    }
    return GetDXBCShaderModification().GetROVColorFormat(rt_index);
  }
  bool IsRT0DualSourceBlendOutput() const {
    return !edram_rov_used_ && IsPixelShader() && !is_depth_only_pixel_shader_ &&
           GetDXBCShaderModification().pixel_rtv.rt0_dual_source !=
               draw_state::RT0DualSource::kNone &&
           GetCurrentShader().GetWritesColorTargets() == 0b1;
  }
  u32 GetPixelShaderColorOutputs() const {
    return GetCurrentShader().GetWritesColorTargets() |
           (IsRT0DualSourceBlendOutput() ? UINT32_C(0b10) : 0);
  }
  bool IsROVNoBlend() const {
    REX_ASSERT(edram_rov_used_);
    return GetDXBCShaderModification().pixel.rov_no_blend != 0;
  }
  bool IsROVAlpha2Bit(xenos::ColorRenderTargetFormat format) const {
    REX_ASSERT(edram_rov_used_);
    return GetDXBCShaderModification().pixel.rov_alpha_2bit != 0 &&
           draw_state::IsAlpha2BitFormat(format);
  }
  bool IsROVDepthStencilUsed() const {
    REX_ASSERT(edram_rov_used_);
    return !GetDXBCShaderModification().pixel.rov_depth_stencil_disabled;
  }
  bool IsROVDepthStencilEarly() const {
    REX_ASSERT(edram_rov_used_);
    return IsROVDepthStencilUsed() && !is_depth_only_pixel_shader_ &&
           !GetCurrentShader().IsDepthWritten() && !GetCurrentShader().GetMemExportEMWritten();
  }
  void ROVDepthTo24Bit(u32 d24_temp, u32 d24_temp_component, u32 d32_temp, u32 d32_temp_component,
                       u32 temp_temp, u32 temp_temp_component);
  void ROVDepthStencilTest();
  void ROVUnpackColor(u32 rt_index, u32 packed_temp, u32 packed_temp_components, u32 color_temp,
                      u32 temp1, u32 temp1_component, u32 temp2, u32 temp2_component);
  void F16ExtendedRangeToFloat32(u32 dest_temp, u32 src_temp, u32 components);
  void ROVPackPreClampedColor(u32 rt_index, u32 color_temp, u32 packed_temp,
                              u32 packed_temp_components, u32 temp1, u32 temp1_component, u32 temp2,
                              u32 temp2_component, bool is_blended);
  void ROVHandleColorBlendFactorCases(u32 src_temp, u32 dst_temp, u32 factor_temp);
  void ROVHandleAlphaBlendFactorCases(u32 src_temp, u32 dst_temp, u32 factor_temp,
                                      u32 factor_component);

  void RemapAndConvertVertexIndices(u32 dest_temp, u32 dest_temp_components, const dxbc::Src& src);
  void StartVertexShaderLoadVertexIndex();
  void StartVertexOrDomainShader();
  void StartPixelShaderLoadROVParameters();
  void StartPixelShader();

  void CompleteVertexOrDomainShader();
  void CompletePixelShaderAlphaToMaskSample(bool initialize, u32 sample_index, f32 threshold_base,
                                            dxbc::Src threshold_offset, f32 threshold_offset_scale,
                                            u32 coverage_temp, u32 coverage_temp_component,
                                            u32 temp, u32 temp_component);
  void CompletePixelShaderAlphaToMask();
  void CompletePixelShaderWriteToRTVs();
  void CompletePixelShaderDSVDepthTo24Bit();
  void CompletePixelShaderWriteToROV();
  void CompletePixelShader();

  void CompleteShaderCode();

  void EmitInstructionDisassembly();

  dxbc::Src LoadOperand(const InstructionOperand& operand, u32 needed_components,
                        bool& temp_pushed_out);
  void LoadRelativeIndex(InstructionStorageAddressingMode addressing_mode, u32 offset);
  void BoundRelativeRegisterIndex(InstructionStorageAddressingMode addressing_mode, u32 offset,
                                  u32 out_of_range_index);
  void StoreResult(const InstructionResult& result, const dxbc::Src& src,
                   bool can_store_memexport_address = false);

  void UpdateExecConditionalsAndEmitDisassembly(ParsedExecInstruction::Type type,
                                                u32 bool_constant_index, bool condition);
  void CloseExecConditionals();
  void UpdateInstructionPredicationAndEmitDisassembly(bool predicated, bool condition);
  void CloseInstructionPredication();
  void JumpToLabel(u32 address);

  u32 FindOrAddTextureBinding(u32 fetch_constant, xenos::FetchOpDimension dimension,
                              bool is_signed);
  u32 FindOrAddSamplerBinding(u32 fetch_constant, xenos::TextureFilter mag_filter,
                              xenos::TextureFilter min_filter, xenos::TextureFilter mip_filter,
                              xenos::AnisoFilter aniso_filter);
  u32 GetBindlessResourceCount() const {
    return static_cast<u32>(texture_bindings_.size() + sampler_bindings_.size());
  }
  dxbc::Src RequestTextureFetchConstantWordPair(u32 fetch_constant_index, u32 pair_index) {
    if (cbuffer_index_fetch_constants_ == kBindingIndexUnallocated) {
      cbuffer_index_fetch_constants_ = cbuffer_count_++;
    }
    u32 total_pair_index = fetch_constant_index * 3 + pair_index;
    return dxbc::Src::CB(cbuffer_index_fetch_constants_,
                         std::to_underlying(CbufferRegister::kFetchConstants),
                         total_pair_index >> 1, (total_pair_index & 1) ? 0b10101110 : 0b00000100);
  }
  dxbc::Src RequestTextureFetchConstantWord(u32 fetch_constant_index, u32 word_index) {
    return RequestTextureFetchConstantWordPair(fetch_constant_index, word_index >> 1)
        .SelectFromSwizzled(word_index & 1);
  }

  void KillPixel(bool condition, const dxbc::Src& condition_src,
                 u8 memexport_em_potentially_written_before);

  void ProcessVectorAluOperation(const ParsedALUInstruction& instr,
                                 u8 memexport_em_potentially_written_before, u32& result_swizzle,
                                 bool& predicate_written);
  void ReduceFloatPrecision(const dxbc::Dest& dest, const dxbc::Src& value, u32 mantissa_bits);

  class ALUCodeEmitter;
  void EmitALUAdd(const dxbc::Dest& dest, const dxbc::Src& a, const dxbc::Src& b);
  void EmitALUMultiply(const dxbc::Dest& dest, const dxbc::Src& a, const dxbc::Src& b);
  bool UsesExactMath() const {
    return (IsVertexShader() ? options_.vertex_math : options_.pixel_math) == MathAccuracy::kExact;
  }
  dxbc::Src ALUFlushCompareOperand(ALUCodeEmitter& emitter, const dxbc::Src& operand);
  void ProcessScalarAluOperation(const ParsedALUInstruction& instr,
                                 u8 memexport_em_potentially_written_before,
                                 bool& predicate_written);

  void WriteResourceDefinition();
  void WriteInputSignature();
  void WritePatchConstantSignature();
  void WriteOutputSignature();
  void WriteShaderCode();

  std::vector<u32> shader_code_;
  std::vector<u32> shader_object_;

  dxbc::ShaderFeatureInfo shader_feature_info_;
  dxbc::Statistics statistics_;

  dxbc::Assembler a_;
  dxbc::Assembler ao_;

  string::StringBuffer instruction_disassembly_buffer_;

  const XenosSettings& settings_;
  DXBCOptions options_;
  bool emit_source_map_;
  bool force_emit_source_map_;

  gpu::GraphicsProvider::GPUVendorID vendor_id_;

  bool bindless_resources_used_;

  bool edram_rov_used_;

  bool gamma_render_target_as_unorm8_;

  bool msaa_2x_supported_;

  u32 draw_resolution_scale_x_;
  u32 draw_resolution_scale_y_;

  bool is_depth_only_pixel_shader_ = false;

  enum class ShaderRDEFTypeIndex : u8 {
    kFloat,
    kFloat2,
    kFloat3,
    kFloat4,
    kUint,
    kUint2,
    kUint4,
    kFloat4Array4,
    kFloat4Array6,
    kFloat4Array32,
    kFloat4ConstantArray,
    kUint4Array2,
    kUint4Array8,
    kUint4Array48,
    kUint4DescriptorIndexArray,

    kCount,
    kUnknown = kCount
  };

  struct ShaderRDEFType {
    const char* name;
    dxbc::RDEFVariableClass variable_class;
    dxbc::RDEFVariableType variable_type;
    u16 row_count;
    u16 column_count;
    u16 element_count;
    ShaderRDEFTypeIndex array_element_type;
  };
  static const ShaderRDEFType kRDEFTypes[std::to_underlying(ShaderRDEFTypeIndex::kCount)];

  static constexpr u32 kBindingIndexUnallocated = UINT32_MAX;

  u32 cbuffer_count_;
  u32 cbuffer_index_system_constants_;
  u32 cbuffer_index_float_constants_;
  u32 cbuffer_index_bool_loop_constants_;
  u32 cbuffer_index_fetch_constants_;
  u32 cbuffer_index_descriptor_indices_;

  struct SystemConstantRDEF {
    const char* name;
    ShaderRDEFTypeIndex type;
    u32 size;
    u32 padding_after = 0;
  };
  static const SystemConstantRDEF
      kSystemConstantRDEF[std::to_underlying(SystemConstants::Index::kCount)];
  u64 system_constants_used_;

  u32 out_reg_vs_interpolators_;
  u32 out_reg_vs_position_;
  u32 out_reg_vs_clip_cull_distances_;
  u32 out_reg_vs_point_size_;
  u32 in_reg_ps_interpolators_;
  u32 in_reg_ps_point_coordinates_;
  u32 in_reg_ps_position_;
  u32 in_reg_ps_front_face_sample_index_;

  u32 in_domain_location_used_;
  bool in_control_point_index_used_;
  u32 in_position_used_;
  bool in_front_face_used_;

  u32 system_temp_count_current_;
  u32 system_temp_count_max_;

  u32 system_temp_position_;
  u32 system_temp_point_size_edge_flag_kill_vertex_;
  u32 system_temp_rov_params_;
  u32 system_temp_depth_stencil_;
  u32 system_temps_color_[4];

  u32 system_temp_memexport_enabled_and_em_written_;
  u32 system_temp_memexport_address_;
  u32 system_temps_memexport_data_[xenos::ucode::kMaxMemExportElementCount];

  u32 system_temp_result_;
  u32 system_temp_ps_pc_p0_a0_;
  u32 system_temp_al_;
  u32 system_temp_loop_count_;
  u32 system_temp_return_addresses_ = UINT32_MAX;
  u32 system_temp_grad_h_lod_;
  u32 system_temp_grad_v_vfetch_address_;
  u32 system_temp_relative_index_;
  std::optional<u32> system_temp_previous_a0_;

  u32 cf_exec_bool_constant_;
  static constexpr u32 kCfExecBoolConstantNone = UINT32_MAX;
  bool cf_exec_bool_constant_condition_;
  bool cf_exec_predicated_;
  bool cf_exec_predicate_condition_;
  bool cf_instruction_predicate_if_open_;
  bool cf_instruction_predicate_condition_;
  bool cf_exec_predicate_written_;

  u32 srv_count_;
  u32 srv_index_shared_memory_;
  u32 srv_index_bindless_textures_2d_;
  u32 srv_index_bindless_textures_3d_;

  std::vector<TextureBinding> texture_bindings_;
  u32 forced_filtering_texture_mask_;
  u32 base_map_fetch_texture_mask_;
  std::unordered_map<u32, u32> texture_bindings_for_bindful_srv_indices_;

  u32 uav_count_;
  u32 uav_index_shared_memory_;
  u32 uav_index_edram_;

  std::vector<SamplerBinding> sampler_bindings_;
};

}  // namespace rex::gpu
