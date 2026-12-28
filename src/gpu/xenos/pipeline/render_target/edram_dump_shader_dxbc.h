/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 *
 * @modified    Rien Gupta, 2026 - Moved the DXBC EDRAM dump emitter out of the render target cache
 */

#pragma once

#include <vector>

#include <rex/types.h>

#include "gpu/xenos/pipeline/render_target/edram_dump_shader.h"

namespace rex::gpu {

enum EDRAMDumpShaderDXBCCbuffer : u8 {
  kEDRAMDumpShaderDXBCCbufferOffsets,
  kEDRAMDumpShaderDXBCCbufferPitches,
  kEDRAMDumpShaderDXBCCbufferCount,
  kEDRAMDumpShaderDXBCCbufferDirectResolve = kEDRAMDumpShaderDXBCCbufferCount,
};

struct EDRAMDumpShaderDXBCOptions {
  u32 resolution_scale_x = 1;
  u32 resolution_scale_y = 1;
  bool msaa_2x_supported = true;
  bool depth_float24_round = false;
  bool source_is_uint = false;
};

bool BuildEDRAMDumpShaderDXBC(EDRAMDumpShaderKey key, const EDRAMDumpShaderDXBCOptions& options,
                              std::vector<u32>& shader_out);

}  // namespace rex::gpu
