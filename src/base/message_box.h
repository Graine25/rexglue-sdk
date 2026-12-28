/**
 * @file        base/message_box.h
 * @brief       The native message box behind rex::ShowMessageBox
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <string_view>

#include <rex/platform/process.h>

namespace rex::detail {

void ShowNativeMessageBox(MessageType type, std::string_view message);

}  // namespace rex::detail
