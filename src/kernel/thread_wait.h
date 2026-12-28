/**
 * @file        kernel/thread_wait.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <algorithm>
#include <chrono>
#include <ranges>
#include <span>

#include <rex/platform/socket.h>
#include <rex/platform/thread.h>
#include <rex/platform/sync.h>

#include <rex/platform.h>

namespace rex::kernel {

bool ServeUI(std::chrono::milliseconds timeout);

void MeasureWaitSpinBound();

std::chrono::nanoseconds GetWaitSpinBound();

void SetWaitSpinBoundForTest(std::chrono::nanoseconds bound);

rex::platform::WaitResult WaitHostObject(rex::platform::WaitHandle* handle,
                                         std::chrono::milliseconds timeout);

rex::platform::WaitResult WaitHostSockets(std::span<const rex::platform::SocketWait> sockets,
                                          std::chrono::milliseconds timeout);

inline rex::platform::WaitResult WaitThreadServingUI(rex::platform::WaitHandle* handle,
                                                     std::chrono::milliseconds timeout) {
  constexpr std::chrono::milliseconds kWaitStep{2};
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  for (;;) {
    const auto result = rex::platform::Wait(handle, false, std::chrono::milliseconds{0});
    if (result != rex::platform::WaitResult::kTimeout) {
      return result;
    }
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline - std::chrono::steady_clock::now());
    if (left.count() <= 0) {
      return rex::platform::WaitResult::kTimeout;
    }
    if (!ServeUI(std::min(kWaitStep, left))) {
      return rex::platform::Wait(handle, false, left);
    }
  }
}

template <std::ranges::range Range, typename Report>
void WaitForThreadsToStop(const Range& threads, std::chrono::milliseconds timeout, Report report) {
  constexpr std::chrono::milliseconds kForceStopInterval{5};
  for (const auto& thread : threads) {
    auto wait = timeout;
    std::chrono::milliseconds waited{0};
    while (thread->GetThread() &&
           WaitThreadServingUI(thread->GetThread(), wait) == rex::platform::WaitResult::kTimeout) {
      waited += wait;
      if (waited >= timeout) {
        report(thread);
        waited = {};
      }
      thread->ForceStop();
      wait = kForceStopInterval;
    }
  }
}

}  // namespace rex::kernel
