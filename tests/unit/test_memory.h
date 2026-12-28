/**
 * @file        tests/unit/test_memory.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <rex/kernel/heap.h>

namespace rex::test {

rex::kernel::GuestAddressSpace& GetTestMemory();

void ReleaseTestMemory();

}  // namespace rex::test
