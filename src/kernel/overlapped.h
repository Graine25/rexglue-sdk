/**
 * @file        kernel/overlapped.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <mutex>

namespace rex::kernel {

std::mutex& GetOverlappedMutex();

template <typename Publish>
void PublishOverlapped(Publish&& publish) {
  std::lock_guard lock(GetOverlappedMutex());
  publish();
}

template <typename Observe>
auto ObserveOverlapped(Observe&& observe) {
  std::lock_guard lock(GetOverlappedMutex());
  return observe();
}

}  // namespace rex::kernel