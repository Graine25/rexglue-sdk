/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @file        gpu/xenos/pipeline/geometry_shader.h
 * @brief       Keys and clip and cull distances of the built-in geometry shaders.
 *
 * @copyright   Copyright (c) 2026 Rien Gupta <rgupta9@scu.edu>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */
#pragma once

#include <rex/assert.h>
#include <rex/bit.h>
#include <rex/hash.h>
#include <rex/math.h>
#include <rex/types.h>
#include <rex/xenos/state.h>

namespace rex::gpu {

// NOLINTNEXTLINE(performance-enum-size): packed key bit field, MSVC packs per type
enum class PipelineGeometryShader : u32 {
  kNone,
  kPointList,
  kRectangleList,
  kQuadList,
};

union GeometryShaderKey {
  u64 key;
  struct {
    PipelineGeometryShader type : 2;
    u32 interpolator_count : 5;
    u32 user_clip_plane_count : 3;
    u32 user_clip_plane_cull : 1;
    u32 has_vertex_kill_and : 1;
    u32 has_point_size : 1;
    u32 has_point_coordinates : 1;
    u32 point_ps_ucp_mode : 2;
    u32 provoking_vertex_last : 1;
    u32 interpolators_flat : 16;
    u32 cull_distances_as_clip : 1;
    u32 flat_interpolator_copies : 1;
  };

  GeometryShaderKey() : key(0) { REX_STATIC_ASSERT_SIZE(*this, sizeof(key)); }

  using Hasher = rex::KeyHasher<GeometryShaderKey>;
  bool operator==(const GeometryShaderKey& other_key) const { return key == other_key.key; }
  bool operator!=(const GeometryShaderKey& other_key) const { return !(*this == other_key); }
};

constexpr PipelineGeometryShader GetGeometryShaderType(xenos::PrimitiveType host_primitive_type) {
  switch (host_primitive_type) {
    case xenos::PrimitiveType::kPointList:
      return PipelineGeometryShader::kPointList;
    case xenos::PrimitiveType::kRectangleList:
      return PipelineGeometryShader::kRectangleList;
    case xenos::PrimitiveType::kQuadList:
      return PipelineGeometryShader::kQuadList;
    default:
      return PipelineGeometryShader::kNone;
  }
}

template <typename Modification>
GeometryShaderKey GetCommonGeometryShaderKey(PipelineGeometryShader type,
                                             bool provoking_vertex_last, bool has_point_size,
                                             const Modification& vertex_shader_modification,
                                             const Modification& pixel_shader_modification) {
  GeometryShaderKey key;
  key.type = type;
  key.interpolator_count = rex::BitCount(vertex_shader_modification.vertex.interpolator_mask);
  key.user_clip_plane_count = vertex_shader_modification.vertex.user_clip_plane_count;
  key.user_clip_plane_cull = vertex_shader_modification.vertex.user_clip_plane_cull;
  key.has_vertex_kill_and = vertex_shader_modification.vertex.vertex_kill_and;
  key.has_point_size = static_cast<u32>(has_point_size);
  key.has_point_coordinates = pixel_shader_modification.pixel.param_gen_point;
  key.point_ps_ucp_mode = vertex_shader_modification.vertex.point_ps_ucp_mode;
  key.provoking_vertex_last = static_cast<u32>(provoking_vertex_last);
  return key;
}

struct VertexDistanceModes {
  u32 user_clip_planes;
  bool user_clip_plane_cull;
  bool vertex_kill_and;
  bool cull_distances_as_clip;
};

constexpr VertexDistanceModes GetVertexDistanceModes(u32 user_clip_planes, bool ucp_cull_only,
                                                     bool vertex_kill_written, bool vtx_kill_or,
                                                     bool host_clip_distance,
                                                     bool host_cull_distance) {
  VertexDistanceModes modes = {};
  bool emulate = host_clip_distance && !host_cull_distance;
  bool cull_distance = host_cull_distance || emulate;
  if (user_clip_planes) {
    if (cull_distance && (ucp_cull_only || !host_clip_distance)) {
      modes.user_clip_plane_cull = true;
    } else if (!host_clip_distance) {
      user_clip_planes = 0;
    }
  }
  modes.user_clip_planes = user_clip_planes;
  modes.vertex_kill_and = cull_distance && vertex_kill_written && !vtx_kill_or;
  modes.cull_distances_as_clip =
      emulate && ((user_clip_planes && modes.user_clip_plane_cull) || modes.vertex_kill_and);
  return modes;
}

struct GeometryShaderDistanceCounts {
  u32 clip_distance_count;
  u32 user_cull_distance_count;
  u32 cull_distance_count;
  u32 input_clip_distance_count;
  u32 input_cull_distance_count;
  u32 input_cull_distance_first;
  bool point_recalculate_clip_distances;
  bool point_recalculate_cull_distances;
};

constexpr GeometryShaderDistanceCounts GetGeometryShaderDistanceCounts(
    bool point_list, u32 user_clip_plane_count, bool user_clip_plane_cull, bool vertex_kill_and,
    u32 point_ps_ucp_mode, bool cull_distances_as_clip) {
  GeometryShaderDistanceCounts counts = {};
  counts.clip_distance_count = user_clip_plane_cull ? 0 : user_clip_plane_count;
  counts.user_cull_distance_count = user_clip_plane_cull ? user_clip_plane_count : 0;
  counts.cull_distance_count = counts.user_cull_distance_count + u32(vertex_kill_and);
  if (cull_distances_as_clip) {
    counts.input_clip_distance_count = counts.clip_distance_count + counts.cull_distance_count;
    counts.input_cull_distance_count = 0;
    counts.input_cull_distance_first = counts.clip_distance_count;
  } else {
    counts.input_clip_distance_count = counts.clip_distance_count;
    counts.input_cull_distance_count = counts.cull_distance_count;
    counts.input_cull_distance_first = 0;
  }
  counts.point_recalculate_clip_distances =
      point_list && counts.clip_distance_count && point_ps_ucp_mode >= 2;
  counts.point_recalculate_cull_distances =
      point_list && counts.user_cull_distance_count && point_ps_ucp_mode >= 3;
  return counts;
}

}  // namespace rex::gpu
