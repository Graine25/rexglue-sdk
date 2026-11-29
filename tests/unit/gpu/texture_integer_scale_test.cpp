/**
 * @file        tests/unit/gpu/texture_integer_scale_test.cpp
 * @brief       Scale of texture fetches with an integer num_format
 *
 * @copyright   Copyright (c) 2026 Rien Gupta <rgupta9@scu.edu>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include "rex_test.h"

#include <rex/types.h>
#include <rex/xenos/fetch.h>
#include <rex/xenos/texture.h>

#include "gpu/xenos/pipeline/texture/cache.h"

namespace {

using rex::u32;
using rex::u8;
using rex::gpu::TextureCache;
using rex::xenos::TextureFormat;
using rex::xenos::TextureSign;

constexpr u32 kSwizzleXYZW = rex::xenos::REXGPU_SWIZZLE_RGBA;
constexpr u32 kIntegerNumFormat = 1;

constexpr u32 Swizzle(u32 x, u32 y, u32 z, u32 w) {
  return x | y << 3 | z << 6 | w << 9;
}

constexpr u8 Signs(TextureSign x, TextureSign y, TextureSign z, TextureSign w) {
  return static_cast<u8>(static_cast<u32>(x) | static_cast<u32>(y) << 2 | static_cast<u32>(z) << 4 |
                         static_cast<u32>(w) << 6);
}

constexpr u32 Packed(u32 x, u32 y, u32 z, u32 w) {
  return x | y << 5 | z << 10 | w << 15;
}

constexpr u8 kUnsigned = Signs(TextureSign::kUnsigned, TextureSign::kUnsigned,
                               TextureSign::kUnsigned, TextureSign::kUnsigned);

}  // namespace

REX_TEST_CASE("An integer fetch of an 8 bit unsigned texture scales every component by 255",
              "[gpu][texture]") {
  CHECK(TextureCache::GetIntegerScaleBits(TextureFormat::k_8_8_8_8, kIntegerNumFormat, kSwizzleXYZW,
                                          kUnsigned) == Packed(7, 7, 7, 7));
}

REX_TEST_CASE("A fraction fetch or a texture that is not fixed point is not scaled",
              "[gpu][texture]") {
  CHECK(TextureCache::GetIntegerScaleBits(TextureFormat::k_8_8_8_8, 0, kSwizzleXYZW, kUnsigned) ==
        0);
  CHECK(TextureCache::GetIntegerScaleBits(TextureFormat::k_16_16_FLOAT, kIntegerNumFormat,
                                          kSwizzleXYZW, kUnsigned) == 0);
  CHECK(TextureCache::GetIntegerScaleBits(TextureFormat::k_DXT1, kIntegerNumFormat, kSwizzleXYZW,
                                          kUnsigned) == 0);
}

REX_TEST_CASE("A signed component keeps its sign bit and a gamma component is not scaled",
              "[gpu][texture]") {
  const u8 signs = Signs(TextureSign::kSigned, TextureSign::kGamma, TextureSign::kUnsignedBiased,
                         TextureSign::kUnsigned);
  CHECK(TextureCache::GetIntegerScaleBits(TextureFormat::k_8_8_8_8, kIntegerNumFormat, kSwizzleXYZW,
                                          signs) == Packed(7 | 16, 0, 7, 7));
}

REX_TEST_CASE("A component takes the width of the guest component its swizzle reads",
              "[gpu][texture]") {
  // 5_6_5 has a 6 bit green, and the constant 0 and 1 swizzles have nothing to scale.
  const u32 swizzle = Swizzle(1, 0, rex::xenos::REXGPU_SWIZZLE_0, rex::xenos::REXGPU_SWIZZLE_1);
  CHECK(TextureCache::GetIntegerScaleBits(TextureFormat::k_5_6_5, kIntegerNumFormat, swizzle,
                                          kUnsigned) == Packed(5, 4, 0, 0));
  CHECK(TextureCache::GetIntegerScaleBits(TextureFormat::k_2_10_10_10, kIntegerNumFormat,
                                          kSwizzleXYZW, kUnsigned) == Packed(9, 9, 9, 1));
}

REX_TEST_CASE("A component that the format does not store takes the width of the last one",
              "[gpu][texture]") {
  // k_8_8 stores X and Y, so Z and W read the 8 bit Y.
  CHECK(TextureCache::GetIntegerScaleBits(TextureFormat::k_8_8, kIntegerNumFormat,
                                          Swizzle(2, 3, 0, 1), kUnsigned) == Packed(7, 7, 7, 7));
  // k_1_5_5_5 has a 1 bit W.
  CHECK(TextureCache::GetIntegerScaleBits(TextureFormat::k_1_5_5_5, kIntegerNumFormat,
                                          Swizzle(3, 0, 1, 2), kUnsigned) == Packed(0, 4, 4, 4));
}

REX_TEST_CASE("The format table gives the fixed point component widths", "[gpu][texture]") {
  const auto* info = rex::xenos::FormatInfo::Get(TextureFormat::k_1_5_5_5);
  CHECK(info->fixed);
  CHECK(info->component_bits[0] == 5);
  CHECK(info->component_bits[3] == 1);
  CHECK_FALSE(rex::xenos::FormatInfo::Get(TextureFormat::k_32_FLOAT)->fixed);
  CHECK(rex::xenos::FormatInfo::Get(TextureFormat::k_16_16_16_16)->component_bits[3] == 16);
}
