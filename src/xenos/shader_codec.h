/**
 * @file        xenos/shader_codec.h
 * @brief       Decodes the smol-v modules of the shader cache
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <span>

#include <rex/types.h>

namespace rex::xenos {

[[nodiscard]] u64 GetModuleDecodedSize(std::span<const u8> module);

[[nodiscard]] bool DecodeModule(std::span<const u8> module, std::span<u8> out);

}  // namespace rex::xenos
