/**
 * @file        rexglue/command/test_recompiler.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <string_view>

#include "../cli_context.h"

namespace CLI {
class App;
}

namespace rexglue::cli {

bool RecompileTests(std::string_view bin_dir, std::string_view asm_dir, std::string_view out_dir,
                    size_t case_files = 1);

void RegisterRecompileTests(CLI::App& parent, const CLIContext& ctx, DeferredAction& pending);

}  // namespace rexglue::cli
