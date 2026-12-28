/**
 * @file        rexglue/command/shadergen_command.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <rex/result.h>

#include "../cli_context.h"
#include "shadergen/manifest_shaders.h"

namespace CLI {
class App;
}

namespace rexglue::cli {

void RegisterShadergen(CLI::App& parent, const CLIContext& ctx, DeferredAction& pending);

[[nodiscard]] rex::Result<void> BuildShaderCache(const ShaderBuildJob& job,
                                                 ShaderBuildReport& report);

}  // namespace rexglue::cli
