/**
 * @file        kernel/physical_heap_observer.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

namespace rex::kernel {

using PhysicalHeapObserver = void (*)();

void SetPhysicalHeapObserverForTest(PhysicalHeapObserver observer);

}  // namespace rex::kernel
