/**
 * @file        gpu/xenos/vulkan/tessellation_glsl.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <string>

#include "gpu/xenos/draw_state.h"
#include "xenos/shader/shader.h"
#include <rex/xenos/state.h>

namespace rex::gpu::vulkan {

constexpr bool IsLineDomainHostVertexShaderType(
    Shader::HostVertexShaderType host_vertex_shader_type) {
  return host_vertex_shader_type == Shader::HostVertexShaderType::kLineDomainCPIndexed ||
         host_vertex_shader_type == Shader::HostVertexShaderType::kLineDomainPatchIndexed;
}

constexpr bool IsTriangleDomainHostVertexShaderType(
    Shader::HostVertexShaderType host_vertex_shader_type) {
  return host_vertex_shader_type == Shader::HostVertexShaderType::kTriangleDomainCPIndexed ||
         host_vertex_shader_type == Shader::HostVertexShaderType::kTriangleDomainPatchIndexed;
}

constexpr bool IsQuadDomainHostVertexShaderType(
    Shader::HostVertexShaderType host_vertex_shader_type) {
  return host_vertex_shader_type == Shader::HostVertexShaderType::kQuadDomainCPIndexed ||
         host_vertex_shader_type == Shader::HostVertexShaderType::kQuadDomainPatchIndexed;
}

constexpr bool IsPatchIndexedHostVertexShaderType(
    Shader::HostVertexShaderType host_vertex_shader_type) {
  return host_vertex_shader_type == Shader::HostVertexShaderType::kLineDomainPatchIndexed ||
         host_vertex_shader_type == Shader::HostVertexShaderType::kTriangleDomainPatchIndexed ||
         host_vertex_shader_type == Shader::HostVertexShaderType::kQuadDomainPatchIndexed;
}

constexpr u32 GetTessellationOutputControlPointCount(
    Shader::HostVertexShaderType host_vertex_shader_type,
    xenos::TessellationMode tessellation_mode) {
  u32 input_control_points =
      draw_state::GetTessellationInputControlPointCount(host_vertex_shader_type, tessellation_mode);
  if (!input_control_points) {
    return 0;
  }
  if (tessellation_mode == xenos::TessellationMode::kAdaptive ||
      IsPatchIndexedHostVertexShaderType(host_vertex_shader_type)) {
    return 1;
  }
  return input_control_points;
}

#define REXGPU_TESSELLATION_ENDIAN_SWAP_32_BODY                            \
  if (endian == 1u || endian == 2u) {                                      \
    value = ((value << 8u) & 0xFF00FF00u) | ((value >> 8u) & 0x00FF00FFu); \
  }                                                                        \
  if (endian == 2u || endian == 3u) {                                      \
    value = (value << 16u) | (value >> 16u);                               \
  }                                                                        \
  return value;

// clang-format off
constexpr u32 TessellationEndianSwap32(u32 value, u32 endian) {
  REXGPU_TESSELLATION_ENDIAN_SWAP_32_BODY
}
// clang-format on

std::string GetTessellationEndianSwapGLSL();

std::string GetTessellationSystemConstantsBlockGLSL();

std::string GetTessellationIndexedVertexShaderGLSL();

std::string GetTessellationAdaptiveVertexShaderGLSL();

std::string GetTessellationControlShaderGLSL(Shader::HostVertexShaderType host_vertex_shader_type,
                                             xenos::TessellationMode tessellation_mode,
                                             u32 input_control_points, u32 output_control_points);

}  // namespace rex::gpu::vulkan
