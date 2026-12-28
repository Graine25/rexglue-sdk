// Copyright (c) 2026 Rien Gupta <rgupta9@scu.edu>, BSD license in LICENSE

#include "tessellation.hlsli"

struct XeLineFactors {
  float edges[2] : SV_TessFactor;
};

XeLineFactors XeGetLineFactors(float tessellation_factor) {
  XeLineFactors factors;
  factors.edges[0] = 1.0f;
  factors.edges[1] = tessellation_factor;
  return factors;
}
