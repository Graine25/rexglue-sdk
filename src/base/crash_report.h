/**
 * @file        base/crash_report.h
 * @brief       Report writer and platform hooks shared by the crash reporter sources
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

#include <rex/platform/exception_handler.h>
#include <rex/platform.h>
#include <rex/result.h>
#include <rex/types.h>

#if !REX_PLATFORM_WIN32
#include <signal.h>
#endif

namespace rex::platform::detail {

struct FaultReport {
  std::string_view kind;
  u64 code = 0;
  u64 pc = 0;
  std::optional<u64> fault_address;
  std::string_view access;
  const HostThreadContext* context = nullptr;
};

bool BeginReport();

void WaitForOtherReport();

bool IsReadingException();

bool IsCrashReporterInstalled();

void ReportFault(const FaultReport& fault);

void ReportMessage(std::string_view message);

void EndReport();

std::string_view DescribeCode(u64 address, std::span<char> out);

bool IsReadable(u64 address, u64 size);

void LogBacktrace();

void WriteBacktraceFrame(u32 index, u64 address);

[[nodiscard]] Result<void> InstallPlatform();

void UninstallPlatform();

#if !REX_PLATFORM_WIN32
void UseRawOutput();

void WriteRaw(std::string_view text);
#endif

}  // namespace rex::platform::detail
