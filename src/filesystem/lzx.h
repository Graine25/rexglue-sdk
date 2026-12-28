/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#pragma once

#include <span>

#include <rex/types.h>

namespace rex::filesystem::detail {

int LZXDecompress(std::span<const u8> input, std::span<u8> output, u32 window_size,
                  std::span<const u8> window_data);

int LZXApplyDelta(std::span<const u8> patch, u32 window_size, std::span<u8> image);

}  // namespace rex::filesystem::detail
