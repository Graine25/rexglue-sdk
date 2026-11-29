/**
 * @file        math.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 *
 * @remarks     Derived from Xenia's xenia/base/math.h (Ben Vanik, 2019).
 */

#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <numeric>
#include <type_traits>
#include <utility>

#include <rex/assert.h>
#include <rex/platform.h>
#include <rex/types.h>

namespace rex {

template <typename T, size_t N>
constexpr size_t CountOf(T (&)[N]) noexcept {
  return std::extent<T[N]>::value;
}

/**
 * Rounds up to a power of 2 alignment. 0 stays 0.
 *
 * @param alignment Power of 2 alignment.
 */
template <typename T>
constexpr T RoundUpPow2(T value, T alignment) {
  return (value + alignment - 1) & ~(alignment - 1);
}

/**
 * Rounds up to any multiple. 0 stays 0, as with RoundUpPow2.
 *
 * @param multiple The multiple to round to, any positive value.
 */
template <typename T, typename V>
constexpr T RoundUp(T value, V multiple) {
  return (value + multiple - 1) / multiple * multiple;
}

/**
 * Rounds up to any multiple. 0 becomes one multiple, so a size of 0 takes space.
 *
 * @param multiple The multiple to round to, any positive value.
 * @return value rounded up to a multiple of multiple, never 0.
 */
template <typename T, typename V>
constexpr T RoundUpNonZero(T value, V multiple) {
  if (!value) {
    return multiple;
  }
  return RoundUp(value, multiple);
}

/**
 * Clamps a floating point value. NaN becomes min_value, or max_value when min_value is NaN too.
 * A result at a zero bound takes the sign of that bound.
 *
 * @tparam T Floating point type. The lower clamp narrows through f32.
 */
template <typename T>
T clamp_float(T value, T min_value, T max_value) {
  f32 clamped_to_min = std::isgreater(value, min_value) ? value : min_value;
  return std::isless(clamped_to_min, max_value) ? clamped_to_min : max_value;
}

/** Clamps to [0, 1] with shading language rules. NaN becomes +0. */
template <typename T>
T saturate(T value) {
  return clamp_float(value, static_cast<T>(0.0f), static_cast<T>(1.0f));
}

/**
 * Divides a fraction by the greatest common divisor of its terms.
 *
 * @param numerator The numerator, reduced in place.
 * @param denominator The denominator, reduced in place.
 */
template <typename T>
constexpr void reduce_fraction(T& numerator, T& denominator) {
  auto gcd = std::gcd(numerator, denominator);
  numerator /= gcd;
  denominator /= gcd;
}

/**
 * Divides a fraction by the greatest common divisor of its terms.
 *
 * @param fraction The numerator and denominator, reduced in place.
 */
template <typename T>
constexpr void reduce_fraction(std::pair<T, T>& fraction) {
  reduce_fraction<T>(fraction.first, fraction.second);
}

/**
 * Multiplies a value by a fraction using a 128 bit product.
 *
 * @param denominator The fraction denominator, not 0.
 * @return The floor of value * numerator / denominator, saturated at the u64 maximum. A 0
 *         denominator also returns the u64 maximum.
 */
constexpr u64 mul_div(u64 value, u64 numerator, u64 denominator) {
  REX_ASSERT(denominator != 0);
  constexpr u64 kMax = std::numeric_limits<u64>::max();
  constexpr u64 kHalfMask = 0xFFFFFFFF;
  if (denominator == 0) {
    return kMax;
  }
  const unsigned __int128 product = static_cast<unsigned __int128>(value) * numerator;
  u64 high = static_cast<u64>(product >> 64);
  u64 low = static_cast<u64>(product);
  if (high >= denominator) {
    return kMax;
  }
  if (high == 0) {
    return low / denominator;
  }

  const int shift = std::countl_zero(denominator);
  denominator <<= shift;
  high = (high << shift) | (shift == 0 ? 0 : low >> (64 - shift));
  low <<= shift;
  const u64 divisor_high = denominator >> 32;
  const u64 divisor_low = denominator & kHalfMask;

  const auto divide_step = [&](u64 dividend, u64 next_half) {
    u64 quotient = dividend / divisor_high;
    u64 remainder = dividend % divisor_high;
    while ((quotient >> 32) != 0 || quotient * divisor_low > ((remainder << 32) | next_half)) {
      --quotient;
      remainder += divisor_high;
      if ((remainder >> 32) != 0) {
        break;
      }
    }
    return quotient;
  };

  const u64 low_high = low >> 32;
  const u64 quotient_high = divide_step(high, low_high);
  const u64 partial = ((high << 32) | low_high) - quotient_high * denominator;
  const u64 quotient_low = divide_step(partial, low & kHalfMask);
  return (quotient_high << 32) | quotient_low;
}

/**
 * Saturating addition, from https://locklessinc.com/articles/sat_arithmetic/
 *
 * @return a + b clamped to the range of T.
 */
template <typename T>
inline T SatAdd(T a, T b) {
  using TU = std::make_unsigned<T>::type;
  TU result = static_cast<TU>(a) + static_cast<TU>(b);
  if (std::is_unsigned<T>::value) {
    result |= static_cast<TU>(-static_cast<std::make_signed<T>::type>(result < static_cast<TU>(a)));
  } else {
    TU overflowed = (static_cast<TU>(a) >> (sizeof(T) * 8 - 1)) + std::numeric_limits<T>::max();
    if (static_cast<T>((overflowed ^ static_cast<TU>(b)) | ~(static_cast<TU>(b) ^ result)) >= 0) {
      result = overflowed;
    }
  }
  return static_cast<T>(result);
}

/**
 * Saturating subtraction, from https://locklessinc.com/articles/sat_arithmetic/
 *
 * @return a - b clamped to the range of T.
 */
template <typename T>
inline T SatSub(T a, T b) {
  using TU = std::make_unsigned<T>::type;
  TU result = static_cast<TU>(a) - static_cast<TU>(b);
  if (std::is_unsigned<T>::value) {
    result &=
        static_cast<TU>(-static_cast<std::make_signed<T>::type>(result <= static_cast<TU>(a)));
  } else {
    TU overflowed = (static_cast<TU>(a) >> (sizeof(T) * 8 - 1)) + std::numeric_limits<T>::max();
    if (static_cast<T>((overflowed ^ static_cast<TU>(b)) & (overflowed ^ result)) < 0) {
      result = overflowed;
    }
  }
  return static_cast<T>(result);
}

/** A two component size or offset in pixels. */
struct Vec2 {
  f32 x = 0;
  f32 y = 0;

  constexpr bool operator==(const Vec2& other) const = default;
};

/**
 * Unsigned 32 bit division by a divisor known ahead of time, as a multiply and a shift (Hacker's
 * Delight, 10-10), for divisions in hot loops where the divisor is not a compile time constant.
 */
namespace divisors {

/** The shift and the add flag of a magic division, packed in 32 bits. */
union MagicDivExtra {
  u32 value;
  struct {
    u32 shift : 31;
    u32 add : 1;
  } info;
};

/**
 * Computes the magic multiplier for a divisor.
 *
 * @param denominator The divisor, not 0.
 * @param extra_out Receives the packed shift and add flag.
 * @return The multiplier.
 */
constexpr u32 PregenerateUint32Div(u32 denominator, u32& extra_out) {
  MagicDivExtra extra{};
  u32 d = denominator;
  bool add = false;
  u32 nc = static_cast<u32>(-1) - static_cast<u32>(-static_cast<i32>(d)) % d;
  int p = 31;
  u32 q1 = 0x80000000u / nc;
  u32 r1 = 0x80000000u - q1 * nc;
  u32 q2 = 0x7FFFFFFFu / d;
  u32 r2 = 0x7FFFFFFFu - q2 * d;
  u32 delta = 0;
  do {
    p += 1;
    if (r1 >= nc - r1) {
      q1 = 2 * q1 + 1;
      r1 = 2 * r1 - nc;
    } else {
      q1 = 2 * q1;
      r1 = 2 * r1;
    }
    if (r2 + 1 >= d - r2) {
      if (q2 >= 0x7FFFFFFFu) {
        add = true;
      }
      q2 = 2 * q2 + 1;
      r2 = 2 * r2 + 1 - d;
    } else {
      if (q2 >= 0x80000000u) {
        add = true;
      }
      q2 = 2 * q2;
      r2 = 2 * r2 + 1;
    }
    delta = d - 1 - r2;
  } while (p < 64 && (q1 < delta || r1 == 0));
  extra.info.add = add ? 1 : 0;
  extra.info.shift = static_cast<u32>(p - 32);
  extra_out = extra.value;
  return q2 + 1;
}

/**
 * Divides by the divisor that a multiplier and its extra data were computed for.
 *
 * @param numerator The dividend.
 * @param multiplier The multiplier from PregenerateUint32Div.
 * @param extra_data The extra data from PregenerateUint32Div.
 */
constexpr u32 ApplyUint32Div(u32 numerator, u32 multiplier, u32 extra_data) {
  MagicDivExtra extra{};
  extra.value = extra_data;
  u32 result = static_cast<u32>((static_cast<u64>(numerator) * static_cast<u64>(multiplier)) >> 32);
  if (extra.info.add) {
    u32 addend = result + numerator;
    addend = (addend < result ? 0x80000000u : 0u) | addend;
    result = addend;
  }
  return result >> extra.info.shift;
}

/**
 * Takes the remainder of a division by the divisor that a multiplier was computed for.
 *
 * @param numerator The dividend.
 * @param multiplier The multiplier from PregenerateUint32Div.
 * @param extra_data The extra data from PregenerateUint32Div.
 * @param denominator The divisor itself.
 */
constexpr u32 ApplyUint32UMod(u32 numerator, u32 multiplier, u32 extra_data, u32 denominator) {
  return numerator - ApplyUint32Div(numerator, multiplier, extra_data) * denominator;
}

/** A divisor prepared for division as a multiply and a shift. */
struct MagicDiv {
  u32 multiplier_ = 0;
  u32 extradata_ = 0;

  constexpr MagicDiv() = default;
  /** @param denominator The divisor, not 0. */
  constexpr MagicDiv(u32 denominator) {
    multiplier_ = PregenerateUint32Div(denominator, extradata_);
  }

  constexpr u32 GetRightShift() const {
    MagicDivExtra extra{};
    extra.value = extradata_;
    return extra.info.shift;
  }
  constexpr bool AddFlag() const {
    MagicDivExtra extra{};
    extra.value = extradata_;
    return extra.info.add != 0;
  }
  constexpr u32 GetMultiplier() const { return multiplier_; }
  /** Divides a number by the divisor. */
  constexpr u32 Apply(u32 numerator) const {
    return ApplyUint32Div(numerator, multiplier_, extradata_);
  }
};

}  // namespace divisors

}  // namespace rex
