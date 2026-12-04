/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#pragma once

#include <cstdint>

#include <rex/xenos/register.h>
#include "gpu/xenos/pipeline/shader/spirv_translator.h"

namespace rex::gpu {

// Fills the fragment shader interlock (EDRAM ROP) subset of the SPIR-V system
// constants from the register file: the FSI-specific flag bits, the EDRAM tile
// pitch / render target / depth base / stencil / blend / polygon offset
// constants and the ZPD counter index. Shared by the Vulkan and the D3D12
// (Mesa spirv_to_dxil) command processors so the single EDRAM ROP encoding is
// not duplicated. Only call when the render target cache is in its pixel shader
// interlock path.
//
// flags is the in-progress system constant flags word. The FSI flag bits are
// OR'd into it (the caller owns the base bits and the final assignment). dirty
// is OR'd with true when any written constant changed, for the Vulkan caller's
// constant buffer invalidation. The D3D12 caller ignores it.
// zpd_fsi_counter_index is computed per backend (UINT32_MAX to disable, with
// XenosZPDReport::kCounterIndexFirstCopyOnly for VIZ segments) and passed in.
void WriteFragmentShaderInterlockSystemConstants(
    SPIRVShaderTranslator::SystemConstants& system_constants, u32& flags, bool& dirty,
    const xenos::RegisterFile& regs, bool primitive_polygonal,
    xenos::reg::RB_DEPTHCONTROL normalized_depth_control, u32 normalized_color_mask,
    u32 draw_resolution_scale_x, u32 draw_resolution_scale_y, u32 zpd_fsi_counter_index,
    i32 window_offset_tiles);

}  // namespace rex::gpu
