/**
 * @file        app/lifecycle.h
 * @brief       Shutdown and restart requests, the exit code, relaunch and signal handlers (private)
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <rex/platform.h>
#include <rex/platform/process.h>
#include <rex/result.h>
#include <rex/types.h>
#include <rex/utility.h>

namespace rex::app::detail {

void ResetAppState();

std::optional<i32> GetRequestedExitCode();

[[nodiscard]] bool DecideReload(bool allowed);

[[nodiscard]] bool IsUnloaded();

[[nodiscard]] bool TakeUnloaded();

void ClearUnloaded();

[[nodiscard]] bool IsEntryRunning();

void SetEntryRunning(bool running);

std::optional<std::vector<std::string>> TakeRestartArgs();

using RelaunchFunction = Result<void> (*)(std::span<const std::string> args);

void SetRelaunchForTest(RelaunchFunction relaunch, bool can_relaunch);

[[nodiscard]] Result<void> RelaunchProcess(std::span<const std::string> args);

bool CanRelaunchProcess();

void SetInitOwner(const void* owner);

[[nodiscard]] bool ReleaseInitOwner(const void* owner);

void SetTitleRestart(const void* owner, rex::MoveOnlyFunction<bool()> restart);

void ClearTitleRestart(const void* owner);

[[nodiscard]] bool HasInitOwner();

void InstallSignalHandlers();

void RemoveSignalHandlers();

void FinishTeardown();

void SetShutdownWake(rex::MoveOnlyFunction<void()> wake);

}  // namespace rex::app::detail
