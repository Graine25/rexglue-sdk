/**
 * @file        xenos/shader/shader_container.h
 * @brief       Parser for the compiled shader container
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 *
 * @remarks     Container layout derived from XenosRecomp's shader.h and constant_table.h
 *              (hedge-dev and contributors, 2025, MIT license).
 */

#pragma once

#include <span>
#include <string_view>
#include <vector>

#include <rex/result.h>
#include <rex/types.h>

namespace rex::xenos {

enum class ShaderContainerType : u8 {
  kVertex,
  kPixel,
};

enum class ConstantRegisterSet : u8 {
  kBool,
  kInt,
  kFloat,
  kSampler,
};

enum class ShaderUsage : u8 {
  kPosition,
  kBlendWeight,
  kBlendIndices,
  kNormal,
  kPointSize,
  kTexCoord,
  kTangent,
  kBinormal,
  kTessFactor,
  kPositionT,
  kColor,
  kFog,
  kDepth,
  kSample,
};

inline constexpr u32 kPixelOutputColor0 = 0x1;
inline constexpr u32 kPixelOutputColor1 = 0x2;
inline constexpr u32 kPixelOutputColor2 = 0x4;
inline constexpr u32 kPixelOutputColor3 = 0x8;
inline constexpr u32 kPixelOutputDepth = 0x10;

struct ShaderConstant {
  std::string_view name;
  ConstantRegisterSet register_set = ConstantRegisterSet::kFloat;
  u16 register_index = 0;
  u16 register_count = 0;
};

struct ShaderFloatLiteral {
  u16 register_index = 0;
  u16 float_count = 0;
  std::vector<u32> values;
};

struct ShaderIntLiteral {
  u16 register_index = 0;
  std::vector<u32> values;
};

struct ShaderVertexElement {
  ShaderUsage usage = ShaderUsage::kPosition;
  u8 usage_index = 0;
  u16 address = 0;
};

struct ShaderInterpolator {
  ShaderUsage usage = ShaderUsage::kPosition;
  u8 usage_index = 0;
  u8 register_index = 0;
};

class ShaderContainer {
 public:
  [[nodiscard]] static Result<ShaderContainer> Parse(std::span<const u8> bytes);

  [[nodiscard]] static Result<u64> GetDeclaredSize(std::span<const u8> bytes);

  [[nodiscard]] static bool HasContainerFlags(std::span<const u8> bytes);

  [[nodiscard]] ShaderContainerType GetType() const { return type_; }

  [[nodiscard]] u32 GetSize() const { return static_cast<u32>(bytes_.size()); }

  [[nodiscard]] u64 GetHash() const;

  [[nodiscard]] std::span<const u32> GetMicrocode() const { return microcode_; }

  [[nodiscard]] std::span<const ShaderConstant> GetConstants() const { return constants_; }

  [[nodiscard]] std::span<const ShaderFloatLiteral> GetFloatLiterals() const {
    return float_literals_;
  }

  [[nodiscard]] i32 GetFloatLiteralRegister(const ShaderFloatLiteral& literal) const {
    return i32{literal.register_index} - (type_ == ShaderContainerType::kPixel ? 256 : 0);
  }

  [[nodiscard]] static i32 GetIntLiteralRegister(const ShaderIntLiteral& literal) {
    return (i32{literal.register_index} - 8992) / 4;
  }

  [[nodiscard]] bool CoversFloatRegister(u32 index) const;

  [[nodiscard]] std::span<const ShaderIntLiteral> GetIntLiterals() const { return int_literals_; }

  [[nodiscard]] std::span<const u8> GetBoolLiteralWords() const { return bool_literal_words_; }

  [[nodiscard]] u32 GetBoolLiteralWordCount() const {
    return static_cast<u32>(bool_literal_words_.size() / 4);
  }

  [[nodiscard]] std::span<const ShaderVertexElement> GetVertexElements() const {
    return vertex_elements_;
  }

  [[nodiscard]] std::span<const ShaderInterpolator> GetInterpolators() const {
    return interpolators_;
  }

  [[nodiscard]] u8 GetPixelPositionRegister() const { return pixel_position_register_; }

  [[nodiscard]] u32 GetPixelOutputs() const { return pixel_outputs_; }

 private:
  ShaderContainerType type_ = ShaderContainerType::kVertex;
  std::span<const u8> bytes_;
  std::vector<u32> microcode_;
  std::vector<ShaderConstant> constants_;
  std::vector<ShaderFloatLiteral> float_literals_;
  std::vector<ShaderIntLiteral> int_literals_;
  std::span<const u8> bool_literal_words_;
  std::vector<ShaderVertexElement> vertex_elements_;
  std::vector<ShaderInterpolator> interpolators_;
  u32 pixel_outputs_ = 0;
  u8 pixel_position_register_ = 0;
};

}  // namespace rex::xenos
