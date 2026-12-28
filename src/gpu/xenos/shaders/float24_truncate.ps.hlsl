// From Xenia, https://github.com/xenia-canary/xenia-canary
// src/xenia/gpu/shaders/float24_truncate.ps.hlsl
// Copyright 2022 Ben Vanik, BSD license in LICENSE

#include "float24.hlsli"

precise float main(XeFloat24Input xe_input) : SV_DepthLessEqual {
  precise uint depth = XE_GUEST_DEPTH(xe_input);
  if (depth >= 0x2E800000u) {
    uint exponent = (depth >> 23u) & 0xFFu;
    uint shift = asuint(max(116 - asint(exponent), 3));
    depth = depth >> shift << shift;
  } else {
    depth = 0u;
  }
  return asfloat(depth) * 0.5f;
}
