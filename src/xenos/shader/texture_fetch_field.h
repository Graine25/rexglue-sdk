/**
 * @file        xenos/shader/texture_fetch_field.h
 * @brief       The bit positions of the fields of a Xenos texture fetch constant and the shader
 * code steps that read one, written once for the shader translators.
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <array>
#include <cstddef>
#include <span>
#include <utility>

#include <rex/types.h>
#include <rex/xenos/fetch.h>

#include "xenos/shader/alu_precision_code.h"

namespace rex::gpu::fetch {

struct TextureFetchField {
  u32 word;
  u32 offset;
  u32 width;
  bool is_signed = false;
};

inline constexpr std::array<TextureFetchField, 4> kTextureSignFields = {
    {{0, 2, 2}, {0, 4, 2}, {0, 6, 2}, {0, 8, 2}}};
inline constexpr std::array<TextureFetchField, 3> kTextureClampModeFields = {
    {{0, 10, 3}, {0, 13, 3}, {0, 16, 3}}};
inline constexpr TextureFetchField kTextureFormatField = {1, 0, 6};
inline constexpr TextureFetchField kTextureBasePageField = {1, 12, 17};
inline constexpr TextureFetchField kTextureStackedField = {1, 10, 1};
inline constexpr TextureFetchField kTextureSize1DField = {2, 0, 24};
inline constexpr std::array<TextureFetchField, 3> kTextureSize2DFields = {
    {{2, 0, 13}, {2, 13, 13}, {2, 26, 6}}};
inline constexpr std::array<TextureFetchField, 3> kTextureSize3DFields = {
    {{2, 0, 11}, {2, 11, 11}, {2, 22, 10}}};
inline constexpr TextureFetchField kTextureNumberModeField = {3, 0, 1};
inline constexpr std::array<TextureFetchField, 4> kTextureSwizzleFields = {
    {{3, 1, 3}, {3, 4, 3}, {3, 7, 3}, {3, 10, 3}}};
inline constexpr TextureFetchField kTextureExponentBiasField = {3, 13, 6, true};
inline constexpr std::array<TextureFetchField, 4> kTextureFilterFields = {
    {{3, 19, 2}, {3, 21, 2}, {3, 23, 2}, {3, 25, 3}}};
inline constexpr TextureFetchField kTextureBorderSizeField = {3, 31, 1};
inline constexpr std::array<TextureFetchField, 2> kTextureVolumeFilterFields = {
    {{4, 0, 1}, {4, 1, 1}}};
inline constexpr std::array<TextureFetchField, 2> kTextureMipLimitFields = {{{4, 2, 4}, {4, 6, 4}}};
inline constexpr std::array<TextureFetchField, 2> kTextureAnisoWalkFields = {
    {{4, 10, 1}, {4, 11, 1}}};
inline constexpr TextureFetchField kTextureLODBiasField = {4, 12, 10, true};
inline constexpr std::array<TextureFetchField, 2> kTextureGradientBiasFields = {
    {{4, 22, 5, true}, {4, 27, 5, true}}};
inline constexpr std::array<TextureFetchField, 2> kTextureBorderFields = {{{5, 0, 2}, {5, 2, 1}}};
inline constexpr TextureFetchField kTextureTrilinearThresholdField = {5, 3, 2};
inline constexpr TextureFetchField kTextureAnisoBiasField = {5, 5, 4};
inline constexpr TextureFetchField kTextureDimensionField = {5, 9, 2};

namespace detail {

constexpr std::array<u32, 6> GetFieldMasks(
    std::span<const std::span<const TextureFetchField>> groups) {
  std::array<u32, 6> masks = {};
  for (const std::span<const TextureFetchField> fields : groups) {
    for (const TextureFetchField& field : fields) {
      masks[field.word] |= ((u32{1} << field.width) - 1) << field.offset;
    }
  }
  return masks;
}

inline constexpr std::array<std::span<const TextureFetchField>, 13> kTextureClassFields = {{
    kTextureSignFields,
    kTextureClampModeFields,
    {&kTextureFormatField, 1},
    {&kTextureStackedField, 1},
    {&kTextureNumberModeField, 1},
    kTextureSwizzleFields,
    kTextureFilterFields,
    {&kTextureBorderSizeField, 1},
    kTextureVolumeFilterFields,
    kTextureAnisoWalkFields,
    {&kTextureTrilinearThresholdField, 1},
    {&kTextureAnisoBiasField, 1},
    {&kTextureDimensionField, 1},
}};

inline constexpr std::array<std::span<const TextureFetchField>, 9> kTextureDataFields = {{
    {&kTextureBasePageField, 1},
    {&kTextureSize1DField, 1},
    kTextureSize2DFields,
    kTextureSize3DFields,
    {&kTextureExponentBiasField, 1},
    kTextureMipLimitFields,
    {&kTextureLODBiasField, 1},
    kTextureGradientBiasFields,
    kTextureBorderFields,
}};

}  // namespace detail

inline constexpr std::array<u32, 6> kTextureClassMasks =
    detail::GetFieldMasks(detail::kTextureClassFields);
inline constexpr std::array<u32, 6> kTextureDataMasks =
    detail::GetFieldMasks(detail::kTextureDataFields);

static_assert(
    [] {
      for (size_t word = 0; word < kTextureClassMasks.size(); ++word) {
        if ((kTextureClassMasks[word] & kTextureDataMasks[word]) != 0) {
          return false;
        }
      }
      return true;
    }(),
    "a field is in the class or in the data");

constexpr bool IsTextureClassField(const TextureFetchField& field) {
  return ((kTextureClassMasks[field.word] >> field.offset) & 1) != 0;
}

constexpr u32 GetTextureCoordinateClampBits(u32 axis_count) {
  u32 bits = 0;
  for (u32 i = 0; i < axis_count; ++i) {
    bits |= static_cast<u32>(std::to_underlying(xenos::ClampMode::kClampToHalfway))
            << kTextureClampModeFields[i].offset;
  }
  return bits;
}

template <typename Emitter>
Emitter::Value EmitTextureFetchField(Emitter& e, typename Emitter::Value word,
                                     const TextureFetchField& field) {
  using Value = Emitter::Value;
  using alu::IntOp;
  if (field.is_signed) {
    const Value left_count = e.Constant(32 - field.offset - field.width);
    const Value at_top = e.Int(IntOp::kShiftLeft, word, left_count);
    const Value right_count = e.Constant(32 - field.width);
    return e.Int(IntOp::kSignedShiftRight, at_top, right_count);
  }
  const Value mask = e.Constant((u32{1} << field.width) - 1);
  if (field.offset == 0) {
    return e.Int(IntOp::kAnd, word, mask);
  }
  const Value count = e.Constant(field.offset);
  const Value shifted = e.Int(IntOp::kShiftRight, word, count);
  return e.Int(IntOp::kAnd, shifted, mask);
}

template <typename Emitter>
Emitter::Value EmitTextureFetchSize(Emitter& e, typename Emitter::Value word,
                                    const TextureFetchField& field) {
  using Value = Emitter::Value;
  const Value size_less_one = EmitTextureFetchField(e, word, field);
  const Value one = e.Constant(1);
  return e.Int(alu::IntOp::kAdd, size_less_one, one);
}

}  // namespace rex::gpu::fetch
