/**
 * @file        gpu/xenos/d3d12/tessellation.h
 * @brief       Host vertex shaders, hull shaders and patch topologies of tessellated draws.
 *
 * @copyright   Copyright (c) 2026 Rien Gupta <rgupta9@scu.edu>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <d3d12.h>

#include <rex/xenos/state.h>

#include "xenos/shader/shader.h"

namespace rex::gpu::d3d12 {

D3D12_SHADER_BYTECODE GetTessellationVertexShader(xenos::TessellationMode tessellation_mode);

D3D12_SHADER_BYTECODE GetTessellationHullShader(
    xenos::TessellationMode tessellation_mode,
    Shader::HostVertexShaderType host_vertex_shader_type);

D3D_PRIMITIVE_TOPOLOGY GetTessellationPatchTopology(
    Shader::HostVertexShaderType host_vertex_shader_type,
    xenos::TessellationMode tessellation_mode);

}  // namespace rex::gpu::d3d12
