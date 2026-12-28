/**
 * @file        gpu/xenos/texture_fixed_conversion.h
 * @brief       Fixed-point texture fetch results converted to the values the console returns.
 *
 * @copyright   Copyright (c) 2026 Rien Gupta <rgupta9@scu.edu>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */
#pragma once

#include <algorithm>
#include <cmath>
#include <utility>

#include <rex/types.h>
#include <rex/xenos/fetch.h>
#include <rex/xenos/texture.h>

#include "xenos/shader/texture_host_coordinate_code.h"
#include "xenos/shader/texture_host_value_code.h"

namespace rex::gpu {

constexpr u32 kTextureConversionFractionBit = UINT32_C(1) << 24;
constexpr u32 kTextureConversionSnapBit = UINT32_C(1) << 25;
constexpr u32 kTextureConversionLoadedGammaBit = kTextureConversionSnapBit;
constexpr u32 kTextureConversionComponentFlagShift = 28;
constexpr u32 kTextureConversionComponentFlagMask = UINT32_C(0xF)
                                                    << kTextureConversionComponentFlagShift;
constexpr u32 kTextureConversionPointSampledBit = UINT32_C(1) << 26;
constexpr u32 kTextureConversionAddExponentBit = UINT32_C(1) << 27;
constexpr u32 kTextureConversionAddExponentMask =
    kTextureConversionAddExponentBit | kTextureConversionFractionBit;
constexpr u32 kTextureConversionFieldBits = 6;
constexpr u32 kTextureConversionFieldMask = (UINT32_C(1) << kTextureConversionFieldBits) - 1;
constexpr u32 kTextureConversionMinFieldShift = 27;
constexpr u32 kTextureConversionFilteredMinField = 7;
constexpr u32 kTextureConversionHighMinFieldMask = ~kTextureConversionFilteredMinField
                                                   << kTextureConversionMinFieldShift;
static_assert((kTextureConversionFilteredMinField & (kTextureConversionFilteredMinField + 1)) == 0);
constexpr u32 kTextureConversionExactMinField = 20;
constexpr u32 kTextureConversionWideField = 23;

constexpr bool IsTextureFetchPointSampled(const xenos::TextureFetch& fetch) {
  return fetch.mag_filter == xenos::TextureFilter::kPoint &&
         fetch.min_filter == xenos::TextureFilter::kPoint &&
         (fetch.mip_filter == xenos::TextureFilter::kPoint ||
          fetch.mip_filter == xenos::TextureFilter::kBaseMap) &&
         fetch.aniso_filter == xenos::AnisoFilter::kDisabled;
}

constexpr bool HasTextureGamma(const xenos::TextureFetch& fetch) {
  return fetch.sign_x == xenos::TextureSign::kGamma || fetch.sign_y == xenos::TextureSign::kGamma ||
         fetch.sign_z == xenos::TextureSign::kGamma || fetch.sign_w == xenos::TextureSign::kGamma;
}

constexpr bool HasTextureFractionalIntegers(const xenos::TextureFetch& fetch) {
  const bool has_gamma = HasTextureGamma(fetch);
  switch (fetch.format) {
    case xenos::TextureFormat::k_DXT5A:
    case xenos::TextureFormat::k_DXN:
    case xenos::TextureFormat::k_CTX1:
      return true;
    case xenos::TextureFormat::k_DXT3A:
    case xenos::TextureFormat::k_24_8:
    case xenos::TextureFormat::k_16:
    case xenos::TextureFormat::k_16_INTERLACED:
    case xenos::TextureFormat::k_16_MPEG:
    case xenos::TextureFormat::k_16_16_MPEG:
    case xenos::TextureFormat::k_16_MPEG_INTERLACED:
    case xenos::TextureFormat::k_16_16_MPEG_INTERLACED:
    case xenos::TextureFormat::k_16_16:
    case xenos::TextureFormat::k_16_16_16_16:
    case xenos::TextureFormat::k_32:
    case xenos::TextureFormat::k_32_32:
    case xenos::TextureFormat::k_32_32_32_32:
      return has_gamma;
    default:
      return has_gamma && xenos::IsExpandedTo16Format(fetch.format);
  }
}

inline u32 GetTextureConversionBits(const xenos::TextureFetch& fetch, u8 swizzled_signs,
                                    u32 unsigned_mask = 0) {
  const bool point_sampled = IsTextureFetchPointSampled(fetch);
  u32 bits =
      point_sampled && !HasTextureFractionalIntegers(fetch) ? kTextureConversionPointSampledBit : 0;
  const xenos::FormatInfo& format_info = *xenos::FormatInfo::Get(fetch.format);
  if (!format_info.fixed) {
    const bool is_32_bit_float = fetch.format == xenos::TextureFormat::k_32_FLOAT ||
                                 fetch.format == xenos::TextureFormat::k_32_32_FLOAT ||
                                 fetch.format == xenos::TextureFormat::k_32_32_32_FLOAT ||
                                 fetch.format == xenos::TextureFormat::k_32_32_32_32_FLOAT;
    if (is_32_bit_float && fetch.exp_adjust) {
      bits |= kTextureConversionAddExponentBit;
    }
    return bits;
  }
  u32 stored_components = 1;
  bool has_4_bits = false, has_5_or_6_bits = false, has_10_or_11_bits = false,
       has_over_8_bits = false;
  const bool is_expanded = xenos::IsExpandedTo16Format(fetch.format);
  for (u32 i = 0; i < 4; ++i) {
    const u32 width = format_info.component_bits[i];
    if (width) {
      stored_components = i + 1;
    }
    has_4_bits |= width == 4;
    has_5_or_6_bits |= width == 5 || width == 6;
    has_10_or_11_bits |= width == 10 || width == 11;
  }
  has_over_8_bits = has_10_or_11_bits && !is_expanded;
  const bool fraction = !fetch.num_format;
  for (u32 i = 0; i < 4; ++i) {
    const u32 source_component = (fetch.swizzle >> (i * 3)) & 0b111;
    u32 field;
    if (source_component >= xenos::REXGPU_SWIZZLE_0) {
      field = fraction ? kTextureConversionExactMinField : 1;
    } else {
      const u32 width = format_info.component_bits[source_component % stored_components];
      switch (static_cast<xenos::TextureSign>((swizzled_signs >> (i * 2)) & 0b11)) {
        case xenos::TextureSign::kSigned:
          field = width == 1 || (fraction && width == 4) ? 7 : width - 1;
          has_over_8_bits |= width == 16;
          if (!fraction && width <= 16 && ((unsigned_mask >> i) & 1)) {
            field = width;
            bits |= UINT32_C(1) << (kTextureConversionComponentFlagShift + i);
          }
          break;
        case xenos::TextureSign::kUnsignedBiased:
          field = width - 1;
          has_over_8_bits |= width == 16;
          break;
        case xenos::TextureSign::kGamma:
          field = fraction && !is_expanded && (width == 10 || width == 11) ? width : 8;
          if (!fraction && !is_expanded && (width == 10 || width == 11) &&
              ((unsigned_mask >> i) & 1)) {
            field = width;
            bits |= kTextureConversionLoadedGammaBit |
                    (UINT32_C(1) << (kTextureConversionComponentFlagShift + i));
          }
          break;
        default:
          if (!fraction || (point_sampled && (width == 5 || width == 6))) {
            field = width;
          } else if (is_expanded && width == 2) {
            field = 10;
          } else {
            field = std::max(width, 8u);
          }
          break;
      }
    }
    bits |= field << (i * kTextureConversionFieldBits);
  }
  if (fraction) {
    bits |= kTextureConversionFractionBit;
    if (point_sampled && (has_4_bits || has_5_or_6_bits ||
                          (has_10_or_11_bits && !(is_expanded && HasTextureGamma(fetch))))) {
      bits |= kTextureConversionSnapBit;
    }
    const u32 min_field = has_over_8_bits                    ? kTextureConversionExactMinField
                          : has_5_or_6_bits && point_sampled ? 0
                                                             : kTextureConversionFilteredMinField;
    bits |= min_field << kTextureConversionMinFieldShift;
  }
  return bits;
}

inline f32 RoundTextureConversionEven(f32 value) {
  return std::nearbyint(value);
}

inline f32 DecodeTextureUnsignedBiased(f32 unsigned_value, u32 width_minus_1, bool normalized,
                                       bool point_sampled) {
  fetch::CPUValueCodeEmitter emitter;
  fetch::HostValueCodeEmitter steps(emitter);
  if (!width_minus_1) {
    return steps.BiasedUnit(unsigned_value);
  }
  const f32 half = static_cast<f32>(UINT32_C(1) << width_minus_1);
  const f32 scaled = steps.BiasedStored(unsigned_value, half);
  const f32 stored = point_sampled ? RoundTextureConversionEven(scaled) : scaled;
  const f32 value = steps.BiasedOffsetBinary(stored, half);
  if (!normalized) {
    return value;
  }
  if (width_minus_1 != 7) {
    return steps.BiasedLimit(value);
  }
  return steps.BiasedRound(steps.BiasedLimit(value));
}

inline f32 ConvertTextureGamma(f32 value, bool point_sampled) {
  fetch::CPUValueCodeEmitter emitter;
  fetch::HostValueCodeEmitter steps(emitter);
  f32 linear = steps.GammaLinear(value);
  if (point_sampled) {
    linear = steps.GammaRound(linear);
  }
  return steps.GammaUnit(linear);
}

inline f32 ConvertTextureFraction(f32 value, u32 field, u32 min_field, bool snap) {
  if (snap && min_field <= kTextureConversionFilteredMinField) {
    const int k = static_cast<int>(std::max({field, min_field, u32{1}}));
    const f32 steps = std::ldexp(1.0f, k) - 1.0f;
    const f32 stored = RoundTextureConversionEven(value * steps);
    const f32 carry = std::trunc(std::ldexp(stored, 1 - k));
    const f32 inverse = std::ldexp(1.0f, -k);
    return std::max(((stored + carry) * inverse + stored) * inverse, -1.0f);
  }
  if (snap) {
    const u32 snap_field = std::max(field, std::min(min_field, kTextureConversionFilteredMinField));
    const f32 steps = std::max(std::ldexp(1.0f, static_cast<int>(snap_field)) - 1.0f, 1.0f);
    value = RoundTextureConversionEven(value * steps) / steps;
  }
  const f32 scale = std::ldexp(1.0f, static_cast<int>(2 * std::max(field, min_field)));
  return std::max(RoundTextureConversionEven(value * scale) / scale, -1.0f);
}

inline f32 ConvertTextureInteger(f32 value, u32 field, bool point_sampled,
                                 bool loaded_gamma = false, bool twos_complement = false) {
  const bool is_wide = field >= kTextureConversionWideField;
  f32 scale = std::ldexp(1.0f, static_cast<int>(field)) - (is_wide ? 0.0f : 1.0f);
  const f32 offset = std::min(scale, 0.5f) - 0.5f;
  scale = std::max(scale, 0.5f);
  const f32 scaled = value * scale;
  f32 result = scaled + offset;
  if (point_sampled) {
    result = is_wide ? std::trunc(result) : RoundTextureConversionEven(result);
  }
  result = std::min(result, is_wide ? std::trunc(std::nextafter(scale, 0.0f)) : scale);
  if (twos_complement) {
    const f32 range = std::ldexp(1.0f, static_cast<int>(field));
    return result >= range * 0.5f ? result - range : result;
  }
  return loaded_gamma ? result * std::ldexp(1.0f, 8 - static_cast<int>(field)) : result;
}

}  // namespace rex::gpu
