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
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <rex/platform.h>
#include <rex/types.h>
#include <rex/assert.h>
#include "gpu/xenos/xenos_export.h"
#include "xenos/shader/shader.h"
#include "gpu/xenos/xenos_settings.h"
#include <rex/xenos/register.h>
#include <rex/xenos/fetch.h>
#include <rex/xenos/format.h>
#include <rex/xenos/state.h>
#include <rex/memory.h>
#include <rex/guest.h>

namespace rex::gpu {
class TextureCache;
}  // namespace rex::gpu

namespace rex::gpu::draw_state {

constexpr bool IsPrimitiveLine(bool vgt_output_path_is_tessellation_enable,
                               xenos::PrimitiveType type) {
  if (vgt_output_path_is_tessellation_enable && type == xenos::PrimitiveType::kLinePatch) {
    return true;
  }
  switch (type) {
    case xenos::PrimitiveType::kLineList:
    case xenos::PrimitiveType::kLineStrip:
    case xenos::PrimitiveType::kLineLoop:
    case xenos::PrimitiveType::k2DLineStrip:
      return true;
    default:
      break;
  }
  return false;
}

inline bool IsPrimitiveLine(const xenos::RegisterFile& regs) {
  return IsPrimitiveLine(regs.Get<xenos::reg::VGT_OUTPUT_PATH_CNTL>().path_select ==
                             xenos::VGTOutputPath::kTessellationEnable,
                         regs.Get<xenos::reg::VGT_DRAW_INITIATOR>().prim_type);
}

constexpr bool IsPrimitivePolygonal(bool vgt_output_path_is_tessellation_enable,
                                    xenos::PrimitiveType type) {
  if (vgt_output_path_is_tessellation_enable &&
      (type == xenos::PrimitiveType::kTrianglePatch || type == xenos::PrimitiveType::kQuadPatch)) {
    return true;
  }
  switch (type) {
    case xenos::PrimitiveType::kTriangleList:
    case xenos::PrimitiveType::kTriangleFan:
    case xenos::PrimitiveType::kTriangleStrip:
    case xenos::PrimitiveType::kTriangleWithWFlags:
    case xenos::PrimitiveType::kQuadList:
    case xenos::PrimitiveType::kQuadStrip:
    case xenos::PrimitiveType::kPolygon:
      return true;
    default:
      break;
  }
  return false;
}

inline bool IsPrimitivePolygonal(const xenos::RegisterFile& regs) {
  return IsPrimitivePolygonal(regs.Get<xenos::reg::VGT_OUTPUT_PATH_CNTL>().path_select ==
                                  xenos::VGTOutputPath::kTessellationEnable,
                              regs.Get<xenos::reg::VGT_DRAW_INITIATOR>().prim_type);
}

inline bool IsClippedByPlanes(const xenos::RegisterFile& regs) {
  return !regs.Get<xenos::reg::PA_CL_CLIP_CNTL>().clip_disable &&
         regs.Get<xenos::reg::VGT_DRAW_INITIATOR>().prim_type !=
             xenos::PrimitiveType::kRectangleList;
}

inline u32 GetUserClipPlanes(const xenos::RegisterFile& regs) {
  return IsClippedByPlanes(regs) ? regs.Get<xenos::reg::PA_CL_CLIP_CNTL>().ucp_ena : 0;
}

constexpr std::array<u32, 4> GetQuadStripOrder(bool provoking_vertex_last) {
  return provoking_vertex_last ? std::array<u32, 4>{0, 1, 3, 2} : std::array<u32, 4>{1, 2, 0, 3};
}

inline u32 GetFlatInterpolators(const xenos::RegisterFile& regs, u32 interpolator_mask) {
  if (regs.Get<xenos::reg::VGT_DRAW_INITIATOR>().prim_type == xenos::PrimitiveType::kPointList) {
    return 0;
  }
  return interpolator_mask &
         ~static_cast<u32>(regs.Get<xenos::reg::SQ_INTERPOLATOR_CNTL>().param_shade);
}

inline bool IsHostProvokingVertexLast(const xenos::RegisterFile& regs, bool interpolators_flat,
                                      bool geometry_shader, bool host_provoking_vertex_last) {
  if (!regs.Get<xenos::reg::PA_SU_SC_MODE_CNTL>().provoking_vtx_last) {
    return false;
  }
  const xenos::PrimitiveType type = regs.Get<xenos::reg::VGT_DRAW_INITIATOR>().prim_type;
  if (type == xenos::PrimitiveType::kQuadList) {
    return geometry_shader;
  }
  if (!interpolators_flat || !(geometry_shader || host_provoking_vertex_last)) {
    return false;
  }
  switch (type) {
    case xenos::PrimitiveType::kTriangleFan:
    case xenos::PrimitiveType::kPolygon:
    case xenos::PrimitiveType::kQuadStrip:
      return false;
    case xenos::PrimitiveType::kRectangleList:
      return geometry_shader;
    default:
      return true;
  }
}

inline bool IsVertexGenIndexWritten(const xenos::RegisterFile& regs,
                                    Shader::HostVertexShaderType host_vertex_shader_type) {
  return regs.Get<xenos::reg::SQ_PROGRAM_CNTL>().gen_index_vtx &&
         !Shader::IsHostVertexShaderTypeDomain(host_vertex_shader_type);
}

inline bool IsPerspectiveCorrectionDisabled(const xenos::RegisterFile& regs,
                                            u32 interpolator_mask) {
  return interpolator_mask && regs.Get<xenos::reg::PA_SU_SC_MODE_CNTL>().persp_corr_dis;
}

REX_GPU_XENOS_API bool IsRasterizationPotentiallyDone(const xenos::RegisterFile& regs,
                                                      bool primitive_polygonal);

REX_GPU_XENOS_API bool IsDepthTestNeverPassing(const xenos::RegisterFile& regs);

REX_GPU_XENOS_API bool IsRasterizationDone(const xenos::RegisterFile& regs,
                                           bool primitive_polygonal, bool pixel_shader_memexports);

REX_GPU_XENOS_API extern const i8 kD3D10StandardSamplePositions2x[2][2];
REX_GPU_XENOS_API extern const i8 kD3D10StandardSamplePositions4x[4][2];

struct RasterizerState {
  bool cull_front;
  bool cull_back;
  bool front_face_clockwise;
  xenos::PolygonType front_polygon_type;
  xenos::PolygonType back_polygon_type;
};

REX_GPU_XENOS_API RasterizerState GetRasterizerState(const xenos::RegisterFile& regs,
                                                     bool primitive_polygonal);

REX_GPU_XENOS_API xenos::reg::RB_DEPTHCONTROL GetNormalizedDepthControl(
    const xenos::RegisterFile& regs);

struct StencilOpState {
  xenos::CompareFunction func;
  xenos::StencilOp fail_op;
  xenos::StencilOp depth_fail_op;
  xenos::StencilOp pass_op;
};

struct DepthStencilState {
  xenos::CompareFunction depth_func;
  bool depth_write;
  bool stencil_enable;
  StencilOpState front;
  StencilOpState back;
};

REX_GPU_XENOS_API DepthStencilState GetDepthStencilState(
    xenos::reg::RB_DEPTHCONTROL normalized_depth_control, bool primitive_polygonal);

struct StencilReferenceMasks {
  xenos::reg::RB_STENCILREFMASK front;
  xenos::reg::RB_STENCILREFMASK back;
};

REX_GPU_XENOS_API StencilReferenceMasks GetStencilReferenceMasks(
    const xenos::RegisterFile& regs, bool primitive_polygonal,
    xenos::reg::RB_DEPTHCONTROL normalized_depth_control, bool separate_back_face);

constexpr f32 kD3D10PolygonOffsetFactorUnorm24 = static_cast<f32>((UINT32_C(1) << 24) - 1);

constexpr f32 kD3D10PolygonOffsetFactorFloat24 = static_cast<f32>(UINT32_C(1) << (21 + 3));

constexpr f32 GetD3D10PolygonOffsetFactor(xenos::DepthRenderTargetFormat depth_format,
                                          bool constant_unit, bool full_float24_in_0_to_1) {
  if (depth_format != xenos::DepthRenderTargetFormat::kD24FS8) {
    return kD3D10PolygonOffsetFactorUnorm24;
  }
  return constant_unit && full_float24_in_0_to_1 ? kD3D10PolygonOffsetFactorFloat24 * 0.5f
                                                 : kD3D10PolygonOffsetFactorFloat24;
}

inline i32 GetD3D10IntegerPolygonOffset(xenos::DepthRenderTargetFormat depth_format,
                                        f32 polygon_offset) {
  bool is_float24 = depth_format == xenos::DepthRenderTargetFormat::kD24FS8;
  i32 polygon_offset_int = static_cast<i32>(std::ceil(
      std::abs(polygon_offset) * (is_float24 ? kD3D10PolygonOffsetFactorFloat24 * (1.0f / 8.0f)
                                             : kD3D10PolygonOffsetFactorUnorm24)));
  if (is_float24) {
    polygon_offset_int <<= 3;
  }
  return polygon_offset < 0 ? -polygon_offset_int : polygon_offset_int;
}

REX_GPU_XENOS_API void GetPreferredFacePolygonOffset(const xenos::RegisterFile& regs,
                                                     bool primitive_polygonal, f32& scale_out,
                                                     f32& offset_out);

struct D3D10DepthBias {
  i32 constant = 0;
  f32 slope_scaled = 0.0f;
};

REX_GPU_XENOS_API f32 GetFloat24ViewportPolygonOffset(
    const xenos::RegisterFile& regs, bool primitive_polygonal,
    xenos::reg::RB_DEPTHCONTROL normalized_depth_control, bool pixel_shader_writes_depth);

REX_GPU_XENOS_API D3D10DepthBias GetD3D10DepthBias(
    const xenos::RegisterFile& regs, bool primitive_polygonal,
    xenos::reg::RB_DEPTHCONTROL normalized_depth_control, bool pixel_shader_writes_depth);

inline bool IsCoverageAlphaDependent(xenos::reg::RB_COLORCONTROL rb_colorcontrol) {
  return (rb_colorcontrol.alpha_test_enable &&
          rb_colorcontrol.alpha_func != xenos::CompareFunction::kAlways) ||
         rb_colorcontrol.alpha_to_mask_enable;
}

// NOLINTNEXTLINE(performance-enum-size): packed key bit field, MSVC packs per type
enum class PixelShaderDepthStencilMode : u32 {
  kNoModifiers,
  kEarlyHint,
  kFloat24Truncating,
  kFloat24Rounding,
};

inline PixelShaderDepthStencilMode GetPixelShaderDepthStencilMode(
    const xenos::RegisterFile& regs, const Shader& shader,
    xenos::reg::RB_DEPTHCONTROL normalized_depth_control, bool float24_converted_in_pixel_shader,
    bool float24_rounded) {
  if (float24_converted_in_pixel_shader && normalized_depth_control.z_enable &&
      regs.Get<xenos::reg::RB_DEPTH_INFO>().depth_format ==
          xenos::DepthRenderTargetFormat::kD24FS8) {
    return float24_rounded ? PixelShaderDepthStencilMode::kFloat24Rounding
                           : PixelShaderDepthStencilMode::kFloat24Truncating;
  }
  if (shader.IsImplicitEarlyZWriteAllowed() &&
      (!shader.IsColorTargetWritten(0) ||
       !IsCoverageAlphaDependent(regs.Get<xenos::reg::RB_COLORCONTROL>()))) {
    return PixelShaderDepthStencilMode::kEarlyHint;
  }
  return PixelShaderDepthStencilMode::kNoModifiers;
}

REX_GPU_XENOS_API bool IsPixelShaderNeededWithRasterization(const Shader& shader,
                                                            const xenos::RegisterFile& regs,
                                                            bool include_memory_export = true);

struct REX_GPU_XENOS_API HostViewport {
  i32 xy_offset[2];
  u32 xy_extent[2];
  f32 z_min;
  f32 z_max;
  f32 ndc_scale[3];
  f32 ndc_offset[3];
};

REX_GPU_XENOS_API void GetHostViewport(const XenosSettings& settings,
                                       const xenos::RegisterFile& regs, u32 draw_resolution_scale_x,
                                       u32 draw_resolution_scale_y, bool origin_bottom_left,
                                       u32 x_max, u32 y_max, bool allow_reverse_z,
                                       xenos::reg::RB_DEPTHCONTROL normalized_depth_control,
                                       bool convert_z_to_float24, bool full_float24_in_0_to_1,
                                       bool pixel_shader_writes_depth,
                                       HostViewport& viewport_info_out);

REX_GPU_XENOS_API void OffsetFloat24ViewportDepth(f32 polygon_offset, bool convert_z_to_float24,
                                                  HostViewport& viewport);

struct REX_GPU_XENOS_API HostViewportKey {
  static constexpr u32 kHalfPixelOffset = 1u << 0;
  static constexpr u32 kOriginBottomLeft = 1u << 1;
  static constexpr u32 kAllowReverseZ = 1u << 2;
  static constexpr u32 kConvertZToFloat24 = 1u << 3;
  static constexpr u32 kFullFloat24In0To1 = 1u << 4;
  static constexpr u32 kPixelShaderWritesDepth = 1u << 5;
  static constexpr u32 kZEnable = 1u << 6;

  u32 pa_cl_clip_cntl;
  u32 pa_cl_vte_cntl;
  u32 pa_su_sc_mode_cntl;
  u32 pa_su_vtx_cntl;
  u32 pa_sc_window_offset;
  u32 vport[6];
  u32 depth_format;
  u32 draw_resolution_scale_x;
  u32 draw_resolution_scale_y;
  u32 x_max;
  u32 y_max;
  u32 flags;

  bool operator==(const HostViewportKey&) const = default;
};

REX_GPU_XENOS_API HostViewportKey MakeHostViewportKey(
    bool half_pixel_offset, const xenos::RegisterFile& regs, u32 draw_resolution_scale_x,
    u32 draw_resolution_scale_y, bool origin_bottom_left, u32 x_max, u32 y_max,
    bool allow_reverse_z, xenos::reg::RB_DEPTHCONTROL normalized_depth_control,
    bool convert_z_to_float24, bool full_float24_in_0_to_1, bool pixel_shader_writes_depth);

class REX_GPU_XENOS_API HostViewportCache {
 public:
  bool Get(const XenosSettings& settings, const xenos::RegisterFile& regs,
           u32 draw_resolution_scale_x, u32 draw_resolution_scale_y, bool origin_bottom_left,
           u32 x_max, u32 y_max, bool allow_reverse_z,
           xenos::reg::RB_DEPTHCONTROL normalized_depth_control, bool convert_z_to_float24,
           bool full_float24_in_0_to_1, bool pixel_shader_writes_depth, HostViewport& viewport_out);

  void Invalidate() { valid_ = false; }

 private:
  HostViewportKey key_{};
  HostViewport viewport_{};
  bool valid_ = false;
};

struct REX_GPU_XENOS_API Scissor {
  u32 offset[2];
  u32 extent[2];
};

REX_GPU_XENOS_API void GetScissor(const xenos::RegisterFile& regs, Scissor& scissor_out,
                                  bool clamp_to_surface_pitch = true);

REX_GPU_XENOS_API u32 GetNormalizedColorMask(const xenos::RegisterFile& regs,
                                             u32 pixel_shader_writes_color_targets);

struct MinMaxSourceAlphaPremultiply {
  bool color = false;
  bool alpha = false;
};

REX_GPU_XENOS_API MinMaxSourceAlphaPremultiply
GetMinMaxSourceAlphaPremultiply(const xenos::RegisterFile& regs, u32 rt_index);

struct MinMaxSourceAlphaPremultiplyMasks {
  u32 color = 0;
  u32 alpha = 0;
  u32 fixed16_scaled = 0;
};

REX_GPU_XENOS_API MinMaxSourceAlphaPremultiplyMasks
GetMinMaxSourceAlphaPremultiplyMasks(const xenos::RegisterFile& regs, u32 normalized_color_mask,
                                     bool rg16_remapped = false, bool rgba16_remapped = false);

constexpr bool IsSourceBlendFactor(xenos::BlendFactor factor) {
  return factor == xenos::BlendFactor::kSrcColor ||
         factor == xenos::BlendFactor::kOneMinusSrcColor ||
         factor == xenos::BlendFactor::kSrcAlpha || factor == xenos::BlendFactor::kOneMinusSrcAlpha;
}

constexpr bool IsBlendMinMax(xenos::BlendOp op) {
  return op == xenos::BlendOp::kMin || op == xenos::BlendOp::kMax;
}

constexpr xenos::BlendFactor GetAlphaSlotFactor(xenos::BlendFactor factor) {
  switch (factor) {
    case xenos::BlendFactor::kSrcColor:
      return xenos::BlendFactor::kSrcAlpha;
    case xenos::BlendFactor::kOneMinusSrcColor:
      return xenos::BlendFactor::kOneMinusSrcAlpha;
    case xenos::BlendFactor::kDstColor:
      return xenos::BlendFactor::kDstAlpha;
    case xenos::BlendFactor::kOneMinusDstColor:
      return xenos::BlendFactor::kOneMinusDstAlpha;
    case xenos::BlendFactor::kConstantAlpha:
      return xenos::BlendFactor::kConstantColor;
    case xenos::BlendFactor::kOneMinusConstantAlpha:
      return xenos::BlendFactor::kOneMinusConstantColor;
    default:
      return factor;
  }
}

REX_GPU_XENOS_API bool IsRT0DualSourceBlendNeeded(const xenos::RegisterFile& regs,
                                                  u32 pixel_shader_writes_color_targets,
                                                  bool rg16_remapped, bool rgba16_remapped);

// NOLINTNEXTLINE(performance-enum-size): packed key bit field, MSVC packs per type
enum class RT0DualSource : u32 {
  kNone,
  kTimes32,
  kAlphaSquare,
  kAlphaOne,
};

constexpr bool IsAlphaDualSource(RT0DualSource source) {
  return source == RT0DualSource::kAlphaSquare || source == RT0DualSource::kAlphaOne;
}

constexpr bool IsAlpha2BitFormat(xenos::ColorRenderTargetFormat format) {
  return format == xenos::ColorRenderTargetFormat::k_2_10_10_10 ||
         format == xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT ||
         format == xenos::ColorRenderTargetFormat::k_2_10_10_10_AS_10_10_10_10 ||
         format == xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT_AS_16_16_16_16;
}

constexpr bool IsAlphaCutFrom10Bit(xenos::ColorRenderTargetFormat format) {
  return format == xenos::ColorRenderTargetFormat::k_2_10_10_10_AS_10_10_10_10 ||
         format == xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT_AS_16_16_16_16;
}

struct Alpha2BitOutputs {
  u32 targets = 0;
  bool is_cut = false;
  RT0DualSource rt0_dual_source = RT0DualSource::kNone;
};

REX_GPU_XENOS_API Alpha2BitOutputs GetAlpha2BitOutputs(const xenos::RegisterFile& regs,
                                                       u32 pixel_shader_writes_color_targets,
                                                       bool dual_source_supported);

constexpr f32 GetAlpha2Bit(bool is_cut, f32 source_alpha) {
  const f32 alpha = source_alpha > 0.0f ? std::min(source_alpha, 1.0f) : 0.0f;
  const u32 code =
      static_cast<u32>(is_cut ? alpha * (1023.0f / 256.0f) + (0.5f / 256.0f) : alpha * 3.0f + 0.5f);
  return static_cast<f32>(code) * (1.0f / 3.0f);
}

constexpr f32 GetAlphaSquare2Bit(bool is_cut, f32 source_alpha) {
  if (is_cut) {
    const f32 alpha = source_alpha > 0.0f ? std::min(source_alpha, 1.0f) : 0.0f;
    const u32 code = static_cast<u32>(alpha * alpha * (1023.0f / 256.0f));
    return static_cast<f32>(code) * (1.0f / 3.0f);
  }
  const f32 code = source_alpha * 3.0f + 0.5f;
  return code >= 3.0f ? 1.0f : (code >= 2.0f ? 1.0f / 3.0f : 0.0f);
}

struct Alpha2BitBlendFactors {
  std::optional<xenos::BlendFactor> source;
  std::optional<xenos::BlendFactor> dest;
};

constexpr Alpha2BitBlendFactors GetAlpha2BitBlendFactors(RT0DualSource rt0_dual_source,
                                                         bool is_alpha_2bit,
                                                         xenos::ColorRenderTargetFormat format,
                                                         bool dest_inverse_source_alpha) {
  Alpha2BitBlendFactors factors;
  const bool is_clamped =
      xenos::GetStorageColorFormat(format) == xenos::ColorRenderTargetFormat::k_2_10_10_10;
  if (IsAlphaDualSource(rt0_dual_source)) {
    factors.source = xenos::BlendFactor::kOne;
    if (dest_inverse_source_alpha) {
      factors.dest = rt0_dual_source == RT0DualSource::kAlphaOne && is_clamped
                         ? xenos::BlendFactor::kOne
                         : xenos::BlendFactor::kOneMinusSrcAlpha;
    }
  } else if (is_alpha_2bit && dest_inverse_source_alpha && is_clamped) {
    factors.dest = xenos::BlendFactor::kOne;
  }
  return factors;
}

constexpr bool IsRT0DualSourceBlendBindable(u32 bound_color_rts) {
  return !(bound_color_rts & ~UINT32_C(0b1));
}

REX_GPU_XENOS_API bool IsBlendConstantAlphaReplicated(const xenos::RegisterFile& regs,
                                                      u32 normalized_color_mask,
                                                      u32 bound_depth_and_color_render_target_bits);

REX_GPU_XENOS_API void GetHostBlendConstant(const xenos::RegisterFile& regs,
                                            u32 normalized_color_mask,
                                            u32 bound_depth_and_color_render_target_bits,
                                            bool constant_alpha_color_factors, f32 constant_out[4]);

constexpr u32 GetTessellationInputControlPointCount(
    Shader::HostVertexShaderType host_vertex_shader_type,
    xenos::TessellationMode tessellation_mode) {
  switch (tessellation_mode) {
    case xenos::TessellationMode::kDiscrete:
    case xenos::TessellationMode::kContinuous:
      switch (host_vertex_shader_type) {
        case Shader::HostVertexShaderType::kLineDomainCPIndexed:
          return 2;
        case Shader::HostVertexShaderType::kLineDomainPatchIndexed:
          return 1;
        case Shader::HostVertexShaderType::kTriangleDomainCPIndexed:
          return 3;
        case Shader::HostVertexShaderType::kTriangleDomainPatchIndexed:
          return 1;
        case Shader::HostVertexShaderType::kQuadDomainCPIndexed:
          return 4;
        case Shader::HostVertexShaderType::kQuadDomainPatchIndexed:
          return 1;
        default:
          return 0;
      }
    case xenos::TessellationMode::kAdaptive:
      switch (host_vertex_shader_type) {
        case Shader::HostVertexShaderType::kLineDomainPatchIndexed:
          return 1;
        case Shader::HostVertexShaderType::kTriangleDomainPatchIndexed:
          return 3;
        case Shader::HostVertexShaderType::kQuadDomainPatchIndexed:
          return 4;
        default:
          return 0;
      }
    default:
      return 0;
  }
}

struct HostTessellationFactorRange {
  f32 min;
  f32 max;
};

REX_GPU_XENOS_API HostTessellationFactorRange
GetHostTessellationFactorRange(const xenos::RegisterFile& regs);

constexpr u32 kBlendControlFactorsOpsMask = 0x1FFF1FFF;
constexpr u32 kBlendControlNoBlend = 0x00010001;

constexpr u32 GetInterlockBlendFactorsOps(u32 rb_blendcontrol) {
  u32 value = rb_blendcontrol & kBlendControlFactorsOpsMask;
  for (u32 shift = 5; shift <= 21; shift += 16) {
    if (((value >> shift) & 0b111) > u32{std::to_underlying(xenos::BlendOp::kRevSubtract)}) {
      value &= ~(u32{0b111} << shift);
    }
  }
  return value;
}

struct AlphaStoreScale {
  f32 scale = 3.0f;
  f32 offset = 0.5f;
};

constexpr AlphaStoreScale GetAlphaStoreScale(xenos::ColorRenderTargetFormat format,
                                             bool is_blended) {
  if (!is_blended) {
    return IsAlphaCutFrom10Bit(format) ? AlphaStoreScale{1023.0f / 256.0f, 0.5f / 256.0f}
                                       : AlphaStoreScale{};
  }
  return format == xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT_AS_16_16_16_16
             ? AlphaStoreScale{3.9995f, 0.0004f}
             : AlphaStoreScale{1023.0f / 256.0f, 0.0f};
}

constexpr u32 kInterlockSpecializedRenderTargets = 3;

struct InterlockPixelShaderSpecialization {
  bool depth_stencil_disabled = false;
  std::optional<xenos::MSAASamples> msaa_samples;
  std::array<std::optional<xenos::ColorRenderTargetFormat>, xenos::kMaxColorRenderTargets>
      color_formats;
  bool no_blend = true;
  bool alpha_2bit = false;
};

REX_GPU_XENOS_API InterlockPixelShaderSpecialization GetInterlockPixelShaderSpecialization(
    const xenos::RegisterFile& regs, xenos::reg::RB_DEPTHCONTROL normalized_depth_control,
    u32 normalized_color_mask);

inline u32 GetD3D10SampleIndexForGuest2xMSAA(u32 guest_sample_index,
                                             bool native_2x_msaa_supported) {
  assert(guest_sample_index <= 1);
  if (native_2x_msaa_supported) {
    return guest_sample_index ? 0 : 1;
  }
  return guest_sample_index ? 3 : 0;
}

struct REX_GPU_XENOS_API MemExportRange {
  u32 base_address_dwords;
  u32 size_bytes;

  explicit MemExportRange(u32 base_address_dwords, u32 size_bytes)
      : base_address_dwords(base_address_dwords), size_bytes(size_bytes) {}
};

constexpr u32 GetHostFloatConstantBase(xenos::ShaderType type) {
  return type == xenos::ShaderType::kVertex ? 0 : 256;
}

REX_GPU_XENOS_API bool IsMemExportStreamWritten(const xenos::MemExportStream& stream);

REX_GPU_XENOS_API void AddMemExportRanges(const xenos::RegisterFile& regs, const Shader& shader,
                                          std::vector<MemExportRange>& ranges_out);

REX_GPU_XENOS_API bool AreMemExportRangesComplete(const xenos::RegisterFile& regs,
                                                  const Shader& shader);

enum class MemExportDestinations : u8 {
  kNone,
  kKnown,
  kUnknown,
};

inline MemExportDestinations ClassifyMemExportDestinations(bool unknown_stream_written,
                                                           size_t range_count,
                                                           bool ranges_complete) {
  if (unknown_stream_written || !ranges_complete) {
    return MemExportDestinations::kUnknown;
  }
  return range_count ? MemExportDestinations::kKnown : MemExportDestinations::kNone;
}

inline bool IsMemExportWholeMemory(MemExportDestinations destinations) {
  return destinations == MemExportDestinations::kUnknown;
}

inline bool IsAsyncPipelineCreationAllowed(const Shader& vertex_shader, const Shader* pixel_shader,
                                           bool transfer_skipped) {
  return !transfer_skipped && !vertex_shader.GetMemExportEMWritten() &&
         !(pixel_shader && pixel_shader->GetMemExportEMWritten());
}

constexpr bool DoWrappedByteRangesOverlap(u32 a_base, u32 a_size, u32 b_base, u32 b_size,
                                          u32 buffer_size) {
  if (!a_size || !b_size) {
    return false;
  }
  if (a_size >= buffer_size || b_size >= buffer_size) {
    return true;
  }
  const u32 mask = buffer_size - 1;
  const u64 a_start = a_base & mask, a_end = a_start + a_size;
  const u64 b_start = b_base & mask, b_end = b_start + b_size;
  const auto intersect = [](u64 start_0, u64 end_0, u64 start_1, u64 end_1) {
    return start_0 < end_1 && start_1 < end_0;
  };
  return intersect(a_start, a_end, b_start, b_end) ||
         intersect(a_start + buffer_size, a_end + buffer_size, b_start, b_end) ||
         intersect(a_start, a_end, b_start + buffer_size, b_end + buffer_size);
}

inline bool IsMemExportIndexSnapshotNeeded(u32 index_base_bytes, u32 index_size_bytes,
                                           bool whole_memory,
                                           std::span<const MemExportRange> ranges,
                                           u32 buffer_size) {
  if (!index_size_bytes) {
    return false;
  }
  if (whole_memory) {
    return true;
  }
  return std::ranges::any_of(ranges, [&](const MemExportRange& range) {
    return DoWrappedByteRangesOverlap(index_base_bytes, index_size_bytes,
                                      range.base_address_dwords << 2, range.size_bytes,
                                      buffer_size);
  });
}

REX_GPU_XENOS_API xenos::CopySampleSelect SanitizeCopySampleSelect(
    xenos::CopySampleSelect copy_sample_select, xenos::MSAASamples msaa_samples, bool is_depth);

union ResolveEDRAMLayout {
  u32 packed;
  struct {
    u32 pitch_tiles : xenos::kEDRAMPitchTilesBits;
    xenos::MSAASamples msaa_samples : xenos::kMSAASamplesBits;
    u32 is_depth : 1;
    u32 base_tiles : xenos::kEDRAMBaseTilesBits;
    u32 format : xenos::kRenderTargetFormatBits;
    u32 format_is_64bpp : 1;
    u32 fill_half_pixel_offset : 1;
  };
  ResolveEDRAMLayout() : packed(0) { REX_STATIC_ASSERT_SIZE(*this, sizeof(packed)); }
};

union ResolveCoordinates {
  u32 packed;
  struct {
    u32 edram_offset_x_div_8 : 4;
    u32 edram_offset_y_div_8 : 1;

    u32 width_div_8 : xenos::kResolveSizeBits - xenos::kResolveAlignmentPixelsLog2;

    u32 draw_resolution_scale_x : 3;
    u32 draw_resolution_scale_y : 3;
  };
  ResolveCoordinates() : packed(0) { REX_STATIC_ASSERT_SIZE(*this, sizeof(packed)); }
};

REX_GPU_XENOS_API void GetResolveEDRAMTileSpan(ResolveEDRAMLayout edram_info,
                                               ResolveCoordinates coordinate_info, u32 height_div_8,
                                               u32& base_out, u32& row_length_used_out,
                                               u32& rows_out);

union ResolveCopyDestCoordinates {
  u32 packed;
  struct {
    u32 pitch_aligned_div_32 : xenos::kTexture2DCubeMaxWidthHeightLog2 + 2 -
                               xenos::kTextureTileWidthHeightLog2;
    u32 height_aligned_div_32 : xenos::kTexture2DCubeMaxWidthHeightLog2 + 2 -
                                xenos::kTextureTileWidthHeightLog2;

    u32 offset_x_div_8 : 7 - xenos::kResolveAlignmentPixelsLog2;
    u32 offset_y_div_8 : 7 - xenos::kResolveAlignmentPixelsLog2;

    xenos::CopySampleSelect copy_sample_select : 3;
    u32 is_copy_command_convert : 1;
  };
  ResolveCopyDestCoordinates() : packed(0) { REX_STATIC_ASSERT_SIZE(*this, sizeof(packed)); }
};

enum class ResolveCopyShaderIndex : u8 {
  kFast32bpp1x2xMSAA,
  kFast32bpp4xMSAA,
  kFast64bpp1x2xMSAA,
  kFast64bpp4xMSAA,

  kFull8bpp,
  kFull16bpp,
  kFull32bpp,
  kFull64bpp,
  kFull128bpp,

  kCount,
  kUnknown = kCount,
};

struct REX_GPU_XENOS_API ResolveCopyShaderTraits {
  const char* debug_name;
  bool source_is_raw;
  u32 source_bpe_log2;
  u32 dest_bpe_log2;
  u32 group_size_x_log2, group_size_y_log2;
};

REX_GPU_XENOS_API extern const ResolveCopyShaderTraits
    kResolveCopyShaderInfo[static_cast<size_t>(ResolveCopyShaderIndex::kCount)];

struct REX_GPU_XENOS_API ResolveCopyShaderConstants {
  struct DestRelative {
    ResolveEDRAMLayout edram_info;
    ResolveCoordinates coordinate_info;
    xenos::reg::RB_COPY_DEST_INFO dest_info;
    ResolveCopyDestCoordinates dest_coordinate_info;
  };
  DestRelative dest_relative;
  u32 dest_base;
};

struct REX_GPU_XENOS_API ResolveClearShaderConstants {
  struct RenderTargetSpecific {
    u32 clear_value[2];
    ResolveEDRAMLayout edram_info;
  };
  RenderTargetSpecific rt_specific;
  ResolveCoordinates coordinate_info;
};

struct REX_GPU_XENOS_API ResolveRequest {
  xenos::reg::RB_COPY_CONTROL rb_copy_control;

  ResolveEDRAMLayout depth_edram_info;
  ResolveEDRAMLayout color_edram_info;
  u32 depth_original_base;
  u32 color_original_base;

  ResolveCoordinates coordinate_info;
  u32 height_div_8;

  xenos::reg::RB_COPY_DEST_INFO copy_dest_info;
  ResolveCopyDestCoordinates copy_dest_coordinate_info;

  u32 copy_dest_base;
  u32 copy_dest_extent_start;
  u32 copy_dest_extent_length;

  u32 rb_depth_clear;
  u32 rb_color_clear;
  u32 rb_color_clear_lo;

  bool IsCopyingDepth() const {
    return rb_copy_control.copy_src_select >= xenos::kMaxColorRenderTargets;
  }

  void GetCopyEDRAMTileSpan(u32& base_out, u32& row_length_used_out, u32& rows_out,
                            u32& pitch_out) const {
    ResolveEDRAMLayout edram_info = IsCopyingDepth() ? depth_edram_info : color_edram_info;
    GetResolveEDRAMTileSpan(edram_info, coordinate_info, height_div_8, base_out,
                            row_length_used_out, rows_out);
    pitch_out = edram_info.pitch_tiles;
  }

  ResolveCopyShaderIndex GetCopyShader(u32 draw_resolution_scale_x, u32 draw_resolution_scale_y,
                                       ResolveCopyShaderConstants& constants_out,
                                       u32& group_count_x_out, u32& group_count_y_out) const;

  bool IsClearingDepth() const { return rb_copy_control.depth_clear_enable != 0; }

  bool IsClearingColor() const {
    return !IsCopyingDepth() && rb_copy_control.color_clear_enable != 0;
  }

  u64 GetColorClearValue() const {
    return color_edram_info.format_is_64bpp
               ? rb_color_clear_lo | (static_cast<u64>(rb_color_clear) << 32)
               : rb_color_clear;
  }

  void GetDepthClearShaderConstants(ResolveClearShaderConstants& constants_out) const {
    REX_ASSERT(IsClearingDepth());
    constants_out.rt_specific.clear_value[0] = rb_depth_clear;
    constants_out.rt_specific.clear_value[1] = rb_depth_clear;
    constants_out.rt_specific.edram_info = depth_edram_info;
    constants_out.coordinate_info = coordinate_info;
  }

  void GetColorClearShaderConstants(ResolveClearShaderConstants& constants_out) const {
    REX_ASSERT(IsClearingColor());
    if (color_edram_info.format_is_64bpp) {
      constants_out.rt_specific.clear_value[0] = rb_color_clear_lo;
      constants_out.rt_specific.clear_value[1] = rb_color_clear;
    } else {
      constants_out.rt_specific.clear_value[0] = rb_color_clear;
      constants_out.rt_specific.clear_value[1] = rb_color_clear;
    }
    constants_out.rt_specific.edram_info = color_edram_info;
    constants_out.coordinate_info = coordinate_info;
  }

  std::pair<u32, u32> GetClearShaderGroupCount(u32 draw_resolution_scale_x,
                                               u32 draw_resolution_scale_y) const {
    u32 width_samples_div_8 = coordinate_info.width_div_8;
    u32 height_samples_div_8 = height_div_8;
    xenos::MSAASamples samples =
        IsCopyingDepth() ? depth_edram_info.msaa_samples : color_edram_info.msaa_samples;
    if (samples >= xenos::MSAASamples::k2X) {
      height_samples_div_8 <<= 1;
      if (samples >= xenos::MSAASamples::k4X) {
        width_samples_div_8 <<= 1;
      }
    }
    width_samples_div_8 *= draw_resolution_scale_x;
    height_samples_div_8 *= draw_resolution_scale_y;
    return std::make_pair((width_samples_div_8 + static_cast<u32>(7)) >> 3, height_samples_div_8);
  }
};

enum class ClearComponentType : u8 { kUint, kFloat, kSnorm };

struct ResolveColorClearValue {
  std::array<u32, 4> bits;
  bool is_uint;
};

REX_GPU_XENOS_API ResolveColorClearValue GetResolveColorClearValue(
    xenos::ColorRenderTargetFormat format, u64 clear_value, ClearComponentType type);

struct ResolveDepthClearValue {
  f32 depth;
  u32 stencil;
};

REX_GPU_XENOS_API ResolveDepthClearValue
GetResolveDepthClearValue(xenos::DepthRenderTargetFormat format, u64 clear_value);

REX_GPU_XENOS_API bool GetResolveInfo(const XenosSettings& settings,
                                      const xenos::RegisterFile& regs, IPhysicalMemory& memory,
                                      u32 draw_resolution_scale_x, u32 draw_resolution_scale_y,
                                      bool fixed_rg16_truncated_to_minus_1_to_1,
                                      bool fixed_rgba16_truncated_to_minus_1_to_1,
                                      ResolveRequest& info_out);

REX_GPU_XENOS_API void CopyFloatConstants(const xenos::RegisterFile& regs,
                                          xenos::ShaderType shader_type,
                                          const u64 (&float_bitmap)[4], void* destination);

struct SystemConstantInputs {
  const HostViewport& viewport;
  xenos::reg::RB_DEPTHCONTROL normalized_depth_control;
  u32 normalized_color_mask;
  u32 used_texture_mask;
  u32 stacked_fetch_texture_mask;
  u32 line_loop_closing_index;
  bool primitive_polygonal;
  bool pixel_shader_interlock;
  bool gamma_render_target_as_unorm16;
  bool fixed_rg16_truncated;
  bool fixed_rgba16_truncated;
  bool swizzle_layer_borders_to_host;
  bool layer_borders_uploaded;
};

struct SystemConstantResult {
  u32 flags;
  bool dirty;
  bool depth_stencil_enabled;
  bool layer_borders_used;
};

template <typename SystemConstants>
REX_GPU_XENOS_API SystemConstantResult UpdateSystemConstants(const xenos::RegisterFile& regs,
                                                             const SystemConstantInputs& inputs,
                                                             const TextureCache& textures,
                                                             SystemConstants& constants);

}  // namespace rex::gpu::draw_state
