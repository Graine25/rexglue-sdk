// From Xenia, https://github.com/has207/xenia-edge
// src/xenia/gpu/shaders/resolve_downscale.cs.slang
// Copyright 2025 Ben Vanik, BSD license in LICENSE
// Modified by Rien Gupta, 2026

#include "hlsl_glsl.hlsli"

#ifdef XESL_LANGUAGE_GLSL
layout(push_constant) uniform ResolveDownscaleConstants {
#else
cbuffer XeResolveDownscaleConstants : register(b0) {
#endif
  uint xe_downscale_scale_x;
  uint xe_downscale_scale_y;
  uint xe_downscale_pixel_size_log2;
  uint xe_downscale_tile_count;
#ifdef XESL_LANGUAGE_GLSL
  uint xe_downscale_source_offset_bytes;
#endif
  uint xe_downscale_half_pixel_offset;
};

XE_SOURCE_BUFFER(xe_resolve_source, 0, 0);
XE_DEST_BUFFER(xe_resolve_dest, 0, 1);

#ifdef XESL_LANGUAGE_GLSL
shared uint gs_tile_data[32 * 32];
#define XE_GROUP_BARRIER barrier()
#define XE_ATOMIC_OR(dest, value) atomicOr(dest, value)
#else
groupshared uint gs_tile_data[32 * 32];
#define XE_GROUP_BARRIER GroupMemoryBarrierWithGroupSync()
#define XE_ATOMIC_OR(dest, value) InterlockedOr(dest, value)
#endif

uint XeDownscaleSourceOffset(uint tile_rel_bytes, uint pixel_size_log2,
                             uint scale_x, uint scale_y, uint sample_x,
                             uint sample_y) {
  uint run_pixels_log2 = min(3u, 4u - pixel_size_log2);
  uint run_bytes_log2 = run_pixels_log2 + pixel_size_log2;
  uint run_offset = tile_rel_bytes & ~((1u << run_bytes_log2) - 1u);
  uint host_x =
      ((tile_rel_bytes - run_offset) >> pixel_size_log2) * scale_x + sample_x;
  uint host_run = (host_x >> run_pixels_log2) * scale_y + sample_y;
  return run_offset * scale_x * scale_y +
         (((host_run << run_pixels_log2) |
           (host_x & ((1u << run_pixels_log2) - 1u)))
          << pixel_size_log2);
}

#ifdef XESL_LANGUAGE_GLSL
layout(local_size_x = 32, local_size_y = 32, local_size_z = 1) in;
void main() {
  uint tile_index = gl_WorkGroupID.x;
  uint row = gl_LocalInvocationID.y;
  uint column = gl_LocalInvocationID.x;
#else
[numthreads(32, 32, 1)]
void main(uint3 xe_group_id : SV_GroupID, uint3 xe_thread_id_in_group : SV_GroupThreadID) {
  uint tile_index = xe_group_id.x;
  uint row = xe_thread_id_in_group.y;
  uint column = xe_thread_id_in_group.x;
#endif

  XE_BRANCH if (tile_index >= xe_downscale_tile_count) {
    return;
  }

  uint pixel_index = row * 32u + column;

  uint pixel_size = 1u << xe_downscale_pixel_size_log2;
  uint tile_size_1x = 32u * 32u * pixel_size;
  uint scale_xy = xe_downscale_scale_x * xe_downscale_scale_y;
  uint tile_size_scaled = tile_size_1x * scale_xy;

  uint sample_x = 0u;
  uint sample_y = 0u;
  XE_BRANCH if (xe_downscale_half_pixel_offset != 0u && scale_xy > 1u) {
    sample_x = xe_downscale_scale_x >> 1u;
    sample_y = xe_downscale_scale_y >> 1u;
  }

  uint src_offset =
      tile_index * tile_size_scaled +
      XeDownscaleSourceOffset(pixel_index * pixel_size,
                              xe_downscale_pixel_size_log2,
                              xe_downscale_scale_x, xe_downscale_scale_y,
                              sample_x, sample_y);
#ifdef XESL_LANGUAGE_GLSL
  src_offset += xe_downscale_source_offset_bytes;
#endif

  uint dst_offset = tile_index * tile_size_1x +
                    pixel_index * pixel_size;

  XE_BRANCH switch (xe_downscale_pixel_size_log2) {
    case 0u: {
      uint byte_val = (XE_LOAD(xe_resolve_source, src_offset >> 2u) >>
                       ((src_offset & 3u) * 8u)) & 0xFFu;

      uint pack_index = pixel_index >> 2u;
      uint byte_pos = pixel_index & 3u;

      uint contribution = byte_val << (byte_pos * 8u);
      if (byte_pos == 0u) {
        gs_tile_data[pack_index] = contribution;
      }
      XE_GROUP_BARRIER;
      if (byte_pos != 0u) {
        XE_ATOMIC_OR(gs_tile_data[pack_index], contribution);
      }
      XE_GROUP_BARRIER;

      if (byte_pos == 0u) {
        XE_STORE(xe_resolve_dest, tile_index * (32u * 32u / 4u) + pack_index,
                 gs_tile_data[pack_index]);
      }
      break;
    }
    case 1u: {
      uint short_val = (XE_LOAD(xe_resolve_source, src_offset >> 2u) >>
                        ((src_offset & 2u) * 8u)) & 0xFFFFu;

      uint pack_index = pixel_index >> 1u;
      uint short_pos = pixel_index & 1u;

      uint contribution = short_val << (short_pos * 16u);
      if (short_pos == 0u) {
        gs_tile_data[pack_index] = contribution;
      }
      XE_GROUP_BARRIER;
      if (short_pos != 0u) {
        XE_ATOMIC_OR(gs_tile_data[pack_index], contribution);
      }
      XE_GROUP_BARRIER;

      if (short_pos == 0u) {
        XE_STORE(xe_resolve_dest, tile_index * (32u * 32u * 2u / 4u) + pack_index,
                 gs_tile_data[pack_index]);
      }
      break;
    }
    case 2u: {
      XE_STORE(xe_resolve_dest, dst_offset >> 2u, XE_LOAD(xe_resolve_source, src_offset >> 2u));
      break;
    }
    case 3u: {
      XE_STORE2(xe_resolve_dest, dst_offset >> 2u, XE_LOAD2(xe_resolve_source, src_offset >> 2u));
      break;
    }
  }
}
