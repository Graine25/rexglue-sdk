/**
 * @file        tests/unit/gpu/point_size_records.h
 * @brief       The point size cases that the CPU and the emitted HLSL are checked with.
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <array>
#include <span>

#include <rex/types.h>

namespace rex::test {

struct PointSizeCase {
  u32 bits = 0;
  u32 minimum = 0;
  u32 maximum = 0;
  u32 eighths = 0;
};

inline constexpr std::array<PointSizeCase, 24> kPointSizeCases = {{
    {0x40800000, 9, 79, 32},         {0x40880000, 9, 79, 34},
    {0x40810000, 9, 79, 32},         {0x40830000, 9, 79, 33},
    {0x40850000, 9, 79, 33},         {0x3F900000, 9, 79, 9},
    {0x3F8FFFFF, 9, 79, 9},          {0x411E0000, 9, 79, 79},
    {0x411FFFFF, 9, 79, 79},         {0x41200000, 9, 79, 79},
    {0x00000000, 9, 79, 9},          {0x00000001, 0, 79, 0},
    {0x3D800000, 0, 79, 1},          {0x80000000, 9, 79, 9},
    {0xC0800000, 0, 79, 0},          {0xFF800000, 9, 79, 9},
    {0x7F800000, 9, 79, 79},         {0x7FC00000, 9, 79, 79},
    {0x45FFFFFF, 0, 0xFFFF, 0xFFFF}, {0x46000000, 0, 0xFFFF, 0xFFFF},
    {0x45FFFE00, 0, 0xFFFF, 0xFFFE}, {0x40000000, 40, 20, 40},
    {0x40200000, 40, 20, 40},        {0x40800000, 40, 20, 20},
}};

inline bool IsPointRecordLit(std::span<const u32> record, u32 eighths) {
  std::array<u32, 2> masks = {};
  for (u32 axis = 0; axis < 2; ++axis) {
    const i32 position = static_cast<i32>(record[axis]);
    const i32 first = position / 256 * 16;
    const i32 half = static_cast<i32>(eighths);
    for (i32 pixel = 0; pixel < 16; ++pixel) {
      const i32 center = (first + pixel) * 16 + 8;
      if (center >= position - half && center < position + half) {
        masks[axis] |= u32{1} << pixel;
      }
    }
  }
  const bool is_dark = !masks[0] || !masks[1];
  return record[4] == (is_dark ? 0 : masks[0]) && record[5] == (is_dark ? 0 : masks[1]);
}

}  // namespace rex::test
