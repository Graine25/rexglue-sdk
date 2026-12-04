/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "gpu/xenos/pipeline/shader/guest_spirv_shader_cache.h"

#include <rex/assert.h>
#include <rex/logging/log_category.h>
#include <rex/math.h>
#include "gpu/xenos/draw_state.h"
#include <rex/xenos/register.h>
#include "gpu/xenos/pipeline/render_target/cache.h"
#include "gpu/xenos/pipeline/shader/spirv_translator.h"

namespace rex::gpu {

GuestSpirvShaderCache::GuestSpirvShaderCache(Host& host, const xenos::RegisterFile& register_file,
                                             const RenderTargetCache& render_target_cache)
    : host_(host), register_file_(register_file), render_target_cache_(render_target_cache) {}

GuestSpirvShaderCache::~GuestSpirvShaderCache() {
  Shutdown();
}

bool GuestSpirvShaderCache::Initialize() {
  translator_ = host_.CreateTranslator();
  return translator_ != nullptr;
}

void GuestSpirvShaderCache::Shutdown() {
  translator_.reset();
}

std::unique_ptr<SPIRVShaderTranslator> GuestSpirvShaderCache::CreateWorkerTranslator() const {
  return host_.CreateTranslator();
}

u64 GuestSpirvShaderCache::GetVertexShaderModification(
    const Shader& shader, Shader::HostVertexShaderType host_vertex_shader_type,
    u32 interpolator_mask, bool ps_param_gen_used) const {
  REX_ASSERT(shader.GetType() == xenos::ShaderType::kVertex);
  REX_ASSERT(shader.IsUcodeAnalyzed());
  const auto& regs = register_file_;

  SPIRVShaderTranslator::Modification modification(translator_->GetDefaultVertexShaderModification(
      shader.GetDynamicAddressableRegisterCount(regs.Get<xenos::reg::SQ_PROGRAM_CNTL>().vs_num_reg),
      host_vertex_shader_type));

  modification.vertex.interpolator_mask = interpolator_mask;

  // Tessellation mode selects the domain shader spacing.
  if (Shader::IsHostVertexShaderTypeDomain(host_vertex_shader_type)) {
    modification.vertex.tessellation_mode = regs.Get<xenos::reg::VGT_HOS_CNTL>().tess_mode;
  }

  // User clip planes.
  auto pa_cl_clip_cntl = regs.Get<xenos::reg::PA_CL_CLIP_CNTL>();
  u32 user_clip_planes = pa_cl_clip_cntl.clip_disable ? 0 : pa_cl_clip_cntl.ucp_ena;
  modification.vertex.user_clip_plane_count = rex::BitCount(user_clip_planes);
  modification.vertex.user_clip_plane_cull =
      u32(user_clip_planes && pa_cl_clip_cntl.ucp_cull_only_ena);

  // Vertex kill via the kill flag (oPts.z). The "and" operator (kill only when
  // all vertices of the primitive request it) is emulated with a cull distance.
  // The "or" operator sets the position to NaN in the translator.
  modification.vertex.vertex_kill_and =
      u32((shader.GetWritesPointSizeEdgeFlagKillVertex() & 0b100) && !pa_cl_clip_cntl.vtx_kill_or);

  if (draw_state::IsZClippedWithClipDistances(regs, host_.raw_clipping_supported())) {
    modification.vertex.z_clip_distances = 1;
    modification.vertex.z_clip_near_at_minus_w = u32(!pa_cl_clip_cntl.dx_clip_space_def);
  }
  modification.vertex.guard_band_clip_distances =
      u32(draw_state::IsGuardBandClippedWithClipDistances(regs, host_.raw_clipping_supported()));
  modification.vertex.discard_band_cull_distances =
      u32(draw_state::IsDiscardBandCulledWithCullDistances(regs, host_.cull_distances_supported()));

  // For kPointListAsTriangleStrip the bit means output coordinates (only the
  // Vulkan fallback uses that host type). Otherwise it means output point size.
  if (host_vertex_shader_type == Shader::HostVertexShaderType::kPointListAsTriangleStrip) {
    modification.vertex.output_point_parameters = u32(ps_param_gen_used);
  } else {
    modification.vertex.output_point_parameters = u32(
        (shader.GetWritesPointSizeEdgeFlagKillVertex() & 0b001) &&
        regs.Get<xenos::reg::VGT_DRAW_INITIATOR>().prim_type == xenos::PrimitiveType::kPointList);
  }

  return modification.value;
}

u64 GuestSpirvShaderCache::GetPixelShaderModification(
    const Shader& shader, u32 interpolator_mask, u32 param_gen_pos,
    xenos::reg::RB_DEPTHCONTROL normalized_depth_control, u32 normalized_color_mask,
    bool apply_polygon_offset_in_shader) const {
  REX_ASSERT(shader.GetType() == xenos::ShaderType::kPixel);
  REX_ASSERT(shader.IsUcodeAnalyzed());
  const auto& regs = register_file_;

  SPIRVShaderTranslator::Modification modification(
      translator_->GetDefaultPixelShaderModification(shader.GetDynamicAddressableRegisterCount(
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

  // Depth/stencil mode, blend pre-multiply and the color target mask are host
  // render target path state, left at their defaults on the FSI path.
  if (render_target_cache_.GetPath() == RenderTargetCache::Path::kHostRenderTargets) {
    // Whether this draw is native res due to a scale threshold.
    modification.pixel.resolution_scale_native = u32(render_target_cache_.IsDrawScaleNative());

    using DepthStencilMode = SPIRVShaderTranslator::Modification::DepthStencilMode;
    if (host_.depth_float24_convert_in_pixel_shader() && normalized_depth_control.z_enable &&
        regs.Get<xenos::reg::RB_DEPTH_INFO>().depth_format ==
            xenos::DepthRenderTargetFormat::kD24FS8) {
      modification.pixel.depth_stencil_mode =
          apply_polygon_offset_in_shader
              ? (host_.IsDepthFloat24Rounded() ? DepthStencilMode::kFloat24RoundingPolygonOffset
                                               : DepthStencilMode::kFloat24TruncatingPolygonOffset)
              : (host_.IsDepthFloat24Rounded() ? DepthStencilMode::kFloat24Rounding
                                               : DepthStencilMode::kFloat24Truncating);
    } else {
      if (apply_polygon_offset_in_shader) {
        modification.pixel.depth_stencil_mode = DepthStencilMode::kPolygonOffset;
      } else {
        // kEarlyHint triggers a GPU fault on nvidia (Alan Wake gameplay), so
        // use the safe alternative.
        modification.pixel.depth_stencil_mode = DepthStencilMode::kNoModifiers;
      }
    }

    // MIN/MAX blend ignores fixed-function factors on the host, but the Xbox
    // 360 applies them. When the destination factor is ONE we pre-multiply the
    // shader output by the source factor. Only RT0 is supported for now.
    modification.pixel.rt0_blend_rgb_factor_for_premult = xenos::BlendFactor::kOne;
    modification.pixel.rt0_blend_a_factor_for_premult = xenos::BlendFactor::kOne;

    if (shader.IsColorTargetWritten(0)) {
      auto blend_control =
          regs.Get<xenos::reg::RB_BLENDCONTROL>(xenos::reg::RB_BLENDCONTROL::kRTRegisterIndices[0]);
      if ((blend_control.color_comb_fcn == xenos::BlendOp::kMin ||
           blend_control.color_comb_fcn == xenos::BlendOp::kMax) &&
          blend_control.color_srcblend == xenos::BlendFactor::kSrcAlpha &&
          blend_control.color_destblend == xenos::BlendFactor::kOne) {
        modification.pixel.rt0_blend_rgb_factor_for_premult = xenos::BlendFactor::kSrcAlpha;
      }
      if ((blend_control.alpha_comb_fcn == xenos::BlendOp::kMin ||
           blend_control.alpha_comb_fcn == xenos::BlendOp::kMax) &&
          blend_control.alpha_srcblend == xenos::BlendFactor::kSrcAlpha &&
          blend_control.alpha_destblend == xenos::BlendFactor::kOne) {
        modification.pixel.rt0_blend_a_factor_for_premult = xenos::BlendFactor::kSrcAlpha;
      }
    }

    modification.pixel.color_targets_used = (((normalized_color_mask >> 0) & 0xF) ? 1 : 0) |
                                            (((normalized_color_mask >> 4) & 0xF) ? 2 : 0) |
                                            (((normalized_color_mask >> 8) & 0xF) ? 4 : 0) |
                                            (((normalized_color_mask >> 12) & 0xF) ? 8 : 0);
  } else {
    // The FSI shader runs the EDRAM ROP itself, so specialize it for the
    // sample count. No new pipeline permutations, they already vary by it.
    modification.pixel.set_fsi_msaa_samples(regs.Get<xenos::reg::RB_SURFACE_INFO>().msaa_samples);
    // Per render target, the format that drives the pack and unpack trees
    // and whether it blends. Unlike the sample count these add pipeline
    // permutations - the FSI render pass has no attachments to vary by - so
    // skip render targets the draw masks off, which the shader skips anyway.
    bool any_blending = false;
    for (u32 i = 0; i < xenos::kMaxColorRenderTargets; ++i) {
      if (!shader.IsColorTargetWritten(i) || !((normalized_color_mask >> (i * 4)) & 0xF)) {
        continue;
      }
      modification.pixel.set_fsi_rt_format(
          i, regs.Get<xenos::reg::RB_COLOR_INFO>(xenos::reg::RB_COLOR_INFO::kRTRegisterIndices[i])
                 .color_format);
      // The shader treats 1 * source + 0 * destination as no blending.
      if ((regs.Get<xenos::reg::RB_BLENDCONTROL>(xenos::reg::RB_BLENDCONTROL::kRTRegisterIndices[i])
               .value &
           0x1FFF1FFF) != 0x00010001) {
        any_blending = true;
      }
    }
    // With no blending anywhere, the whole blending path can be left out.
    modification.pixel.set_fsi_no_blending(!any_blending);
  }

  return modification.value;
}

bool GuestSpirvShaderCache::GetGeometryShaderKey(PipelineGeometryShader geometry_shader_type,
                                                 u64 vertex_shader_modification,
                                                 u64 pixel_shader_modification,
                                                 GeometryShaderKey& key_out) {
  if (geometry_shader_type == PipelineGeometryShader::kNone) {
    return false;
  }
  SPIRVShaderTranslator::Modification vertex_mod(vertex_shader_modification);
  SPIRVShaderTranslator::Modification pixel_mod(pixel_shader_modification);
  // The *AsTriangleStrip host vertex shader types are the fallback for when
  // geometry shaders are unsupported. There geometry_shader_type is kNone and
  // this is not called. output_point_parameters means coordinates, not size,
  // for those, so reject them.
  if (vertex_mod.vertex.host_vertex_shader_type ==
          Shader::HostVertexShaderType::kPointListAsTriangleStrip ||
      vertex_mod.vertex.host_vertex_shader_type ==
          Shader::HostVertexShaderType::kRectangleListAsTriangleStrip) {
    REXGPU_ERROR(
        "GetGeometryShaderKey: AsTriangleStrip vertex shader types should not "
        "be used with geometry shaders");
    return false;
  }
  GeometryShaderKey key;
  key.type = geometry_shader_type;
  key.interpolator_count = rex::BitCount(vertex_mod.vertex.interpolator_mask);
  key.user_clip_plane_count = vertex_mod.vertex.user_clip_plane_count;
  key.user_clip_plane_cull = vertex_mod.vertex.user_clip_plane_cull;
  key.has_vertex_kill_and = vertex_mod.vertex.vertex_kill_and;
  key.has_point_size = vertex_mod.vertex.output_point_parameters;
  key.has_point_coordinates = pixel_mod.pixel.param_gen_point;
  key.z_clip_distances = vertex_mod.vertex.z_clip_distances;
  key.guard_band_clip_distances = vertex_mod.vertex.guard_band_clip_distances;
  key.discard_band_cull_distances = vertex_mod.vertex.discard_band_cull_distances;
  key_out = key;
  return true;
}

}  // namespace rex::gpu
