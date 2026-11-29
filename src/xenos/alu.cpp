/**
 * @file        xenos/alu.cpp
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 *
 * @remarks     Derived from Xenia's xenia/gpu/xenos.cc (Ben Vanik, 2020).
 */

#include <cstring>

#include <rex/bit.h>
#include <rex/xenos/state.h>

namespace rex::xenos {

// Fitted to every mantissa of each function on two binades on the console.
const ScalarEstimate kRcpEstimate = {
    4,
    14,
    4,
    9,
    9,
    true,
    {
        {33554433, 1048569, 32731, 962}, {32537632, 985983, 29846, 852},
        {31580642, 928836, 27292, 758},  {30678338, 876519, 25019, 676},
        {29826162, 828500, 22993, 605},  {29020050, 784321, 21180, 543},
        {28256364, 743585, 19552, 488},  {27531842, 705941, 18088, 441},
        {26843546, 671085, 16765, 399},  {26188825, 638748, 15569, 362},
        {25565282, 608695, 14483, 329},  {24970741, 580713, 13496, 299},
        {24403224, 554617, 12597, 273},  {23860930, 530241, 11776, 250},
        {23342214, 507438, 11025, 229},  {22845571, 486073, 10336, 210},
        {22369622, 466032, 9704, 194},   {21913099, 447205, 9122, 178},
        {21474837, 429495, 8585, 165},   {21053762, 412818, 8090, 152},
        {20648882, 397092, 7633, 141},   {20259280, 382249, 7210, 131},
        {19884108, 368223, 6816, 121},   {19522579, 354955, 6451, 113},
        {19173962, 342390, 6111, 105},   {18837576, 330482, 5796, 98},
        {18512791, 319185, 5501, 91},    {18199014, 308457, 5226, 85},
        {17895698, 298261, 4969, 80},    {17602325, 288561, 4730, 75},
        {17318417, 279328, 4504, 70},    {17043522, 270530, 4292, 66},
    },
};
const ScalarEstimate kRsqEstimate = {
    4,
    15,
    3,
    8,
    11,
    true,
    {
        {33554433, 1048548, 48997, 2300}, {32552581, 957406, 42120, 1872},
        {31635422, 878744, 36523, 1541},  {30791659, 810293, 31913, 1281},
        {30011997, 750289, 28078, 1075},  {29288710, 697341, 24858, 910},
        {28615316, 650341, 22133, 776},   {27986331, 608392, 19807, 666},
        {27397080, 570767, 17810, 576},   {26843546, 536866, 16085, 501},
        {26322263, 506194, 14583, 437},   {25830214, 478333, 13272, 384},
        {25364767, 452938, 12119, 339},   {24923607, 429714, 11102, 300},
        {24504693, 408409, 10200, 267},   {24106216, 388807, 9399, 239},
        {23726567, 741435, 34646, 1626},  {23018151, 676989, 29784, 1323},
        {22369622, 621366, 25825, 1089},  {21772991, 572963, 22566, 906},
        {21221687, 530534, 19854, 760},   {20710246, 493095, 17577, 643},
        {20234084, 459859, 15651, 549},   {19789325, 430197, 14006, 471},
        {19372661, 403593, 12594, 407},   {18981254, 379622, 11373, 354},
        {18612651, 357933, 10312, 309},   {18264720, 338233, 9384, 272},
        {17935599, 320275, 8569, 240},    {17623652, 303854, 7850, 212},
        {17327435, 288788, 7212, 189},    {17045669, 274928, 6646, 169},
    },
};
const ScalarEstimate kSqrtEstimate = {
    5,
    14,
    4,
    10,
    9,
    false,
    {
        {33554432, 524286, 16360, 475}, {34587116, 508633, 14940, 410},
        {35589849, 494303, 13714, 357}, {36565094, 481119, 12647, 313},
        {37514995, 468936, 11712, 275}, {38441431, 457636, 10886, 245},
        {39346059, 447114, 10153, 219}, {40230350, 437286, 9498, 196},
        {41095618, 428079, 8911, 177},  {41943040, 419430, 8382, 160},
        {42773675, 411285, 7904, 146},  {43588485, 403597, 7469, 133},
        {44388341, 396325, 7072, 121},  {45174036, 389432, 6710, 111},
        {45946298, 382886, 6377, 103},  {46705792, 376660, 6071, 95},
        {47453132, 741453, 23137, 671}, {48913569, 719315, 21129, 579},
        {50331648, 699049, 19395, 504}, {51710852, 680405, 17886, 442},
        {53054215, 663177, 16563, 390}, {54364393, 647195, 15395, 346},
        {55643730, 632315, 14359, 309}, {56894307, 618416, 13433, 278},
        {58117981, 605395, 12603, 250}, {59316416, 593164, 11855, 226},
        {60491112, 581645, 11178, 206}, {61643427, 570773, 10563, 187},
        {62774594, 560487, 10004, 171}, {63885735, 550739, 9490, 157},
        {64977878, 541482, 9020, 145},  {66051965, 532677, 8587, 134},
    },
};
const ScalarEstimate kExpEstimate = {
    5,
    13,
    6,
    12,
    6,
    false,
    {
        {33554432, 363410, 7872, 58},   {34289178, 371367, 8045, 60},
        {35040013, 379499, 8221, 61},   {35807290, 387809, 8401, 62},
        {36591367, 396301, 8585, 64},   {37392614, 404979, 8773, 65},
        {38211405, 413847, 8965, 66},   {39048126, 422909, 9161, 68},
        {39903169, 432169, 9362, 69},   {40776934, 441633, 9567, 71},
        {41669833, 451303, 9776, 72},   {42582284, 461185, 9990, 74},
        {43514714, 471284, 10209, 76},  {44467562, 481604, 10432, 77},
        {45441275, 492149, 10661, 79},  {46436310, 502926, 10894, 81},
        {47453132, 513939, 11133, 82},  {48492221, 525192, 11377, 84},
        {49554062, 536693, 11626, 85},  {50639155, 548445, 11880, 87},
        {51748008, 560454, 12140, 90},  {52881142, 572726, 12406, 92},
        {54039088, 585267, 12678, 94},  {55222390, 598083, 12955, 96},
        {56431603, 611179, 13239, 98},  {57667294, 624562, 13529, 100},
        {58930043, 638238, 13825, 102}, {60220443, 652214, 14128, 104},
        {61539099, 666496, 14437, 106}, {62886630, 681090, 14753, 109},
        {64263668, 696004, 15076, 111}, {65670859, 711244, 15406, 113},
    },
};
const ScalarEstimate kLogEstimate = {
    4,
    14,
    5,
    10,
    8,
    false,
    {
        {0, 756386, 23623, 470},        {1489619, 733466, 22213, 430},
        {2934765, 711894, 20926, 394},  {4338018, 691554, 19748, 361},
        {5701736, 672344, 18666, 332},  {7028088, 654173, 17671, 307},
        {8319066, 636958, 16754, 283},  {9576509, 620626, 15906, 262},
        {10802114, 605110, 15121, 243}, {11997454, 590351, 14392, 226},
        {13163988, 576295, 13715, 211}, {14303071, 562893, 13085, 197},
        {15415967, 550100, 12497, 184}, {16503851, 537876, 11948, 172},
        {17567824, 526183, 11434, 161}, {18608913, 514988, 10953, 151},
        {19628084, 504259, 10501, 142}, {20626239, 493967, 10078, 133},
        {21604228, 484088, 9678, 126},  {22562850, 474596, 9303, 118},
        {23502856, 465469, 8949, 111},  {24424957, 456686, 8614, 105},
        {25329821, 448230, 8297, 100},  {26218081, 440080, 7998, 95},
        {27090335, 432222, 7715, 90},   {27947151, 424639, 7447, 85},
        {28789064, 417318, 7192, 81},   {29616586, 410245, 6951, 77},
        {30430198, 403407, 6721, 73},   {31230362, 396794, 6502, 70},
        {32017515, 390393, 6295, 66},   {32792072, 384197, 6096, 64},
    },
};

// Drops a bit, ORing it into the new lowest bit.
static u32 RoundToOdd1(u32 value) {
  return (value >> 1) | (value & 1);
}

// Shifts right, appending a bit set if any bit shifted out was.
static u32 ShiftRightSticky(u32 value, u32 shift) {
  return ((value >> shift) << 1) | u32((value & ((u32(1) << shift) - 1)) != 0);
}

namespace {
// The square, its coarser copy and the cubic coefficient for an offset within a
// segment. Every intermediate here and in the functions below fits in 32 bits,
// the same steps as the shader translators.
struct EstimateTerms {
  u32 square;
  u32 square_coarse;
  u32 cubic;
};
EstimateTerms GetEstimateTerms(const ScalarEstimate& estimate, const u32* coefficients,
                               u32 offset) {
  EstimateTerms terms;
  u32 square_input = ShiftRightSticky(offset, estimate.square_input_shift);
  terms.square = RoundToOdd1((square_input * square_input) >> estimate.square_shift);
  terms.square_coarse = RoundToOdd1(terms.square >> estimate.square_coarse_shift)
                        << (estimate.square_coarse_shift + 1);
  u32 cubic = coefficients[3] * ShiftRightSticky(offset, estimate.block_shift);
  if (estimate.cubic_rounds_up) {
    cubic += (u32(1) << estimate.cubic_shift) - 1;
  }
  terms.cubic = RoundToOdd1(cubic >> estimate.cubic_shift);
  return terms;
}
}  // namespace

// The 24-bit mantissa of RCP or RSQ in [2^23, 2^24] for a result in [0.5, 1].
static u32 ReciprocalMantissa(const ScalarEstimate& estimate, u32 offset_bits, u32 segment,
                              u32 offset) {
  const u32* coefficients = estimate.coefficients[segment];
  EstimateTerms terms = GetEstimateTerms(estimate, coefficients, offset);
  u32 higher_order =
      coefficients[0] +
      ((coefficients[2] * terms.square - terms.cubic * terms.square_coarse) >> (offset_bits - 3));
  // floor(-C1 * offset / 2^offset_bits), the offset split to stay in 32 bits.
  u32 linear = (coefficients[1] * (offset >> 12) + ((coefficients[1] * (offset & 0xFFF)) >> 12)) >>
               (offset_bits - 12);
  // The linear term is subtracted in ones' complement.
  return (higher_order - (linear + 1)) >> 1;
}

float Rcp(float value) {
  u32 bits = rex::Reinterpret<u32>(value);
  u32 sign = bits & UINT32_C(0x80000000);
  u32 exponent = (bits >> 23) & 0xFF;
  u32 result;
  if ((bits & UINT32_C(0x7FFFFFFF)) > UINT32_C(0x7F800000)) {
    result = bits;
  } else if (!exponent) {
    // Denormals are zero.
    result = sign | UINT32_C(0x7F800000);
  } else if (exponent == 0xFF) {
    result = sign;
  } else {
    i32 magnitude = (i32(252) - i32(exponent)) * (1 << 23) +
                    i32(ReciprocalMantissa(kRcpEstimate, 18, (bits >> 18) & 0x1F, bits & 0x3FFFF));
    // Results below the normal range are +0 whatever the sign.
    result = magnitude >= (1 << 23) ? sign | u32(magnitude) : 0;
  }
  return rex::Reinterpret<float>(result);
}

float Rsq(float value) {
  u32 bits = rex::Reinterpret<u32>(value);
  u32 sign = bits & UINT32_C(0x80000000);
  u32 exponent = (bits >> 23) & 0xFF;
  u32 result;
  if ((bits & UINT32_C(0x7FFFFFFF)) > UINT32_C(0x7F800000)) {
    result = bits;
  } else if (!exponent) {
    // Denormals are zero.
    result = sign | UINT32_C(0x7F800000);
  } else if (sign) {
    result = UINT32_C(0xFFC00000);
  } else if (exponent == 0xFF) {
    result = 0;
  } else {
    // Segments 16-31 are for an odd unbiased exponent, an even biased one.
    result = ((189 - ((exponent + 1) >> 1)) << 23) +
             ReciprocalMantissa(kRsqEstimate, 19, ((bits >> 19) & 0x1F) ^ 0x10, bits & 0x7FFFF);
  }
  return rex::Reinterpret<float>(result);
}

float Sqrt(float value) {
  u32 bits = rex::Reinterpret<u32>(value);
  u32 exponent = (bits >> 23) & 0xFF;
  u32 result;
  if ((bits & UINT32_C(0x7FFFFFFF)) > UINT32_C(0x7F800000)) {
    result = bits;
  } else if (!exponent) {
    // Denormals are zero.
    result = bits & UINT32_C(0x80000000);
  } else if (bits & UINT32_C(0x80000000)) {
    result = UINT32_C(0xFFC00000);
  } else if (exponent == 0xFF) {
    result = bits;
  } else {
    // Segments 16-31 are for an odd unbiased exponent, an even biased one.
    const u32* coefficients = kSqrtEstimate.coefficients[((bits >> 19) & 0x1F) ^ 0x10];
    u32 offset = bits & 0x7FFFF;
    EstimateTerms terms = GetEstimateTerms(kSqrtEstimate, coefficients, offset);
    u32 higher_order =
        coefficients[0] -
        ((coefficients[2] * terms.square - terms.cubic * terms.square_coarse + 0x7FFF) >> 15);
    u32 linear =
        (coefficients[1] * (offset >> 12) + ((coefficients[1] * (offset & 0xFFF)) >> 12)) >> 6;
    // The mantissa of a result in [1, 2).
    result = (((exponent + 127) >> 1) << 23) | (((linear + higher_order) >> 2) & 0x7FFFFF);
  }
  return rex::Reinterpret<float>(result);
}

// The mantissa of 2^(fraction / 2^23) for a result in [1, 2).
static u32 ExpMantissa(u32 fraction) {
  const u32* coefficients = kExpEstimate.coefficients[fraction >> 18];
  u32 offset = fraction & 0x3FFFF;
  EstimateTerms terms = GetEstimateTerms(kExpEstimate, coefficients, offset);
  u32 higher_order = coefficients[0] +
                     ((coefficients[2] * terms.square + terms.cubic * terms.square_coarse) >> 14);
  // floor((C1 * offset + higher_order * 2^17) / 2^19) in 32 bits.
  u32 linear_low = coefficients[1] * (offset & 0x1FF) + ((higher_order & 3) << 17);
  u32 linear_high = coefficients[1] * (offset >> 9) + (linear_low >> 9);
  return ((higher_order >> 2) + (linear_high >> 10)) & 0x7FFFFF;
}

float Exp(float value) {
  u32 bits = rex::Reinterpret<u32>(value);
  bool negative = (bits & UINT32_C(0x80000000)) != 0;
  u32 exponent = (bits >> 23) & 0xFF;
  u32 result;
  if ((bits & UINT32_C(0x7FFFFFFF)) > UINT32_C(0x7F800000)) {
    result = bits;
  } else if (!exponent) {
    // Denormals are zero.
    result = UINT32_C(0x3F800000);
  } else if (exponent >= 127 + 7) {
    result = negative ? 0 : UINT32_C(0x7F800000);
  } else {
    // |x| truncated to fixed point with 23 fraction bits.
    u32 significand = (bits & 0x7FFFFF) | 0x800000;
    u32 fixed = exponent >= 127       ? significand << (exponent - 127)
                : 127 - exponent < 24 ? significand >> (127 - exponent)
                                      : 0;
    u32 integer = fixed >> 23;
    u32 fraction = fixed & 0x7FFFFF;
    if (!negative) {
      result = ((127 + integer) << 23) | ExpMantissa(fraction);
    } else if (!fraction) {
      result = integer < 127 ? (127 - integer) << 23 : 0;
    } else if (integer >= 126) {
      // Results below the normal range are +0.
      result = 0;
    } else {
      // 2^-(i + f) = 2^-(i + 1) * 2^(1 - f), with 1 - f in ones' complement.
      result = ((126 - integer) << 23) | ExpMantissa(0x7FFFFF - fraction);
    }
  }
  return rex::Reinterpret<float>(result);
}

float Log(float value) {
  u32 bits = rex::Reinterpret<u32>(value);
  u32 exponent = (bits >> 23) & 0xFF;
  u32 result;
  if ((bits & UINT32_C(0x7FFFFFFF)) > UINT32_C(0x7F800000)) {
    result = bits;
  } else if (!exponent) {
    // Denormals are zero, and the sign of a zero doesn't matter.
    result = UINT32_C(0xFF800000);
  } else if (bits & UINT32_C(0x80000000)) {
    result = UINT32_C(0xFFC00000);
  } else if (exponent == 0xFF) {
    result = bits;
  } else {
    const u32* coefficients = kLogEstimate.coefficients[(bits >> 18) & 0x1F];
    u32 offset = bits & 0x3FFFF;
    EstimateTerms terms = GetEstimateTerms(kLogEstimate, coefficients, offset);
    u32 linear =
        (coefficients[1] * (offset >> 9) + ((coefficients[1] * (offset & 0x1FF)) >> 9)) >> 8;
    // log2 of the mantissa with 25 fraction bits.
    u32 mantissa_log =
        coefficients[0] + linear -
        ((coefficients[2] * terms.square - terms.cubic * terms.square_coarse + 0x7FFF) >> 15);
    // The exponent added, negative sums negated in ones' complement.
    u32 magnitude;
    u32 sign;
    if (exponent >= 127) {
      magnitude = ((exponent - 127) << 25) | mantissa_log;
      sign = 0;
    } else {
      magnitude = ((126 - exponent) << 25) | (mantissa_log ^ 0x1FFFFFF);
      sign = UINT32_C(0x80000000);
    }
    if (!magnitude) {
      result = 0;
    } else {
      // Normalized with the low bits truncated.
      u32 msb = 31 - rex::lzcnt(magnitude);
      u32 significand = msb >= 23 ? magnitude >> (msb - 23) : magnitude << (23 - msb);
      result = sign | ((msb + 102) << 23) | (significand & 0x7FFFFF);
    }
  }
  return rex::Reinterpret<float>(result);
}

const char* GetPrimitiveTypeEnglishDescription(PrimitiveType prim_type) {
  static const char* const kNames[] = {"none",
                                       "point list",
                                       "line list",
                                       "line strip",
                                       "triangle list",
                                       "triangle fan",
                                       "triangle strip",
                                       "triangle with flags",
                                       "rectangle list",
                                       "unused1",
                                       "unused2",
                                       "unused3",
                                       "line loop",
                                       "quad list",
                                       "quad strip",
                                       "polygon",
                                       "2D copy rect list v0",
                                       "2D copy rect list v1",
                                       "2D copy rect list v2",
                                       "2D copy rect list v3",
                                       "2D fillrect list",
                                       "2D line strip",
                                       "2D triangle strip"};

  return kNames[static_cast<u32>(prim_type)];
}

}  // namespace rex::xenos
