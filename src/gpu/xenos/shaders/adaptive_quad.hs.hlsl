// From Xenia, https://github.com/xenia-canary/xenia-canary
// src/xenia/gpu/shaders/adaptive_quad.hs.hlsl
// Copyright 2022 Ben Vanik, BSD license in LICENSE

#include "tessellation.hlsli"

struct XeQuadFactors {
  float edges[4] : SV_TessFactor;
  float inside[2] : SV_InsideTessFactor;
};

XeQuadFactors XePatchConstant(InputPatch<XeAdaptiveControlPoint, 4> xe_input_patch) {
  XeQuadFactors factors = (XeQuadFactors)0;
  [unroll] for (uint i = 0u; i < 4u; ++i) {
    factors.edges[i] = xe_input_patch[(i + 3u) & 3u].tessellation_factor;
  }
  factors.inside[0u] = min(factors.edges[1u], factors.edges[3u]);
  factors.inside[1u] = min(factors.edges[0u], factors.edges[2u]);
  return factors;
}

[domain("quad")]
[partitioning("fractional_even")]
[outputtopology("triangle_cw")]
[outputcontrolpoints(1)]
[patchconstantfunc("XePatchConstant")]
XeControlPoint main(InputPatch<XeAdaptiveControlPoint, 4> xe_input_patch,
                    uint xe_primitive_id : SV_PrimitiveID) {
  XeControlPoint output;
  uint patch_index = (xe_primitive_id + xe_vertex_index_offset) & 0xFFFFFFu;
  output.index = float(clamp(patch_index, xe_vertex_index_min_max.x, xe_vertex_index_min_max.y));
  return output;
}
