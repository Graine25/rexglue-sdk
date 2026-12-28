/**
 * @file        kernel/delay_observer.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <chrono>

#include <rex/platform.h>

namespace rex::kernel {

using DelayObserver = void (*)(std::chrono::microseconds duration, bool alertable);

void SetDelayObserverForTest(DelayObserver observer);

}  // namespace rex::kernel