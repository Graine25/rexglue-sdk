/**
 * @file        app/command_line.h
 * @brief       Reads the command line into the settings registry
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <span>
#include <string>
#include <vector>

#include <rex/cli.h>
#include <rex/platform.h>
#include <rex/result.h>

namespace rex::app::detail {

void ParseCommandLine(const CLIArgList& args, std::span<const CLIAction> actions = {},
                      std::vector<CLIActionHit>* hits = nullptr);

void ApplyEarlySettings(const CLIArgList& args);

[[nodiscard]] Result<void> ValidateCLIActions(std::span<const CLIAction> actions);

}  // namespace rex::app::detail
