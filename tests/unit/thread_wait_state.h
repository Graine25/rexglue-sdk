/**
 * @file        tests/unit/thread_wait_state.h
 * @brief       Reads from the host OS whether a thread sleeps in a wait on a sync object
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <rex/types.h>

namespace rex::test {

bool IsThreadWaitingOnObject(u32 system_thread_id);

bool WaitUntilThreadWaitsOnObject(u32 system_thread_id);

}  // namespace rex::test
