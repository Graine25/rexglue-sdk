/**
 * @file        shadergen/shader_binding_layout.h
 * @brief       Where the generated HLSL finds every input
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 *
 * @remarks     The reference layout and header follow the output shape of XenosRecomp
 *              (hedge-dev and contributors, 2025, MIT license).
 */

#pragma once

#include <array>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <rex/result.h>
#include <rex/types.h>
#include <rex/xenos/format.h>

#include "xenos/shader/shader_container.h"

namespace rex::xenos {

inline constexpr std::string_view kReferenceShaderHeaderName = "rexglue_shader.hlsli";
inline constexpr std::string_view kReferenceShaderArithmeticName =
    "rexglue_shader_arithmetic.hlsli";
inline constexpr std::string_view kReferenceShaderTextureName = "rexglue_shader_texture.hlsli";
inline constexpr std::string_view kReferenceShaderExactTextureName =
    "rexglue_shader_exact_texture.hlsli";

inline constexpr std::string_view kSharedConstantsShaderName = "shared_constants.hlsli";

inline constexpr std::string_view kTextureFetchConstantsName = "g_TextureFetchConstants";

inline constexpr std::string_view kExactTextureIndexesName = "g_ExactTextureIndexes";

inline constexpr std::string_view kVertexElementsName = "g_VertexElements";

enum class SharedConstantType : u8 {
  kFloat,
  kFloat2,
  kFloat3,
  kFloat4,
  kUint,
  kUint2,
  kUint3,
  kUint4,
  kInt,
  kInt2,
  kInt3,
  kInt4,
};

struct SharedConstant {
  std::string name;
  SharedConstantType type = SharedConstantType::kFloat;
  u32 offset = 0;
  u32 count = 0;

  bool operator==(const SharedConstant&) const = default;
};

[[nodiscard]] std::string_view GetSharedConstantTypeName(SharedConstantType type);

[[nodiscard]] bool FindSharedConstantType(std::string_view name, SharedConstantType& type);

[[nodiscard]] u32 GetSharedConstantWidth(SharedConstantType type);

[[nodiscard]] u32 GetSharedConstantSize(const SharedConstant& constant);

struct VertexInputBinding {
  ShaderUsage usage = ShaderUsage::kPosition;
  u8 usage_index = 0;
  VertexFormat format = VertexFormat::k_32_32_32_32_FLOAT;
  bool is_signed = false;
  bool is_integer = false;
  std::string swizzle = "xyzw";
  Endian128 endian = Endian128::k8in32;
  u32 location = 0;
  std::string wrapper;

  bool operator==(const VertexInputBinding&) const = default;
};

enum class VertexInputClass : u8 {
  kFloat,
  kUnsignedInteger,
  kSignedInteger,
  kUnsignedNormalized,
  kSignedNormalized,
};

[[nodiscard]] bool FindVertexFormat(std::string_view name, VertexFormat& format);

[[nodiscard]] std::string_view GetVertexFormatName(VertexFormat format);

[[nodiscard]] std::string GetVertexFormatNames();

[[nodiscard]] VertexInputClass GetVertexInputClass(const VertexInputBinding& input);

[[nodiscard]] u32 GetVertexInputComponentCount(const VertexInputBinding& input);

[[nodiscard]] u32 GetVertexInputComponentBits(const VertexInputBinding& input);

[[nodiscard]] bool IsVertexInputPacked(const VertexInputBinding& input);

[[nodiscard]] std::string GetVertexInputType(const VertexInputBinding& input);

[[nodiscard]] u32 GetVertexInputDXGIFormat(const VertexInputBinding& input);

[[nodiscard]] u32 GetVertexInputVulkanFormat(const VertexInputBinding& input);

struct TextureViewFormat {
  u32 dxgi_format = 0;
  u32 vulkan_format = 0;
  u8 unit_width = 1;
  u8 unit_height = 1;
  u8 stored_bytes = 0;
  u8 view_bytes = 0;
};

[[nodiscard]] TextureViewFormat GetTextureViewFormat(TextureFormat format);

[[nodiscard]] Result<void> CheckVertexInput(const VertexInputBinding& input);

[[nodiscard]] std::string GetVertexInputSelectors(const VertexInputBinding& input);

struct VertexInputOverride {
  u64 shader_hash = 0;
  std::vector<VertexInputBinding> inputs;

  bool operator==(const VertexInputOverride&) const = default;
};

struct InterpolatorSignature {
  ShaderUsage usage = ShaderUsage::kTexCoord;
  u8 usage_index = 0;
  bool centroid = false;

  bool operator==(const InterpolatorSignature&) const = default;
};

struct CompareFetchRule {
  std::vector<u64> shaders;
  u32 register_index = 0;
  std::string function;
  bool allow_unused = false;

  bool operator==(const CompareFetchRule&) const = default;
};

struct LiteralComponent {
  u32 register_index = 0;
  u32 component = 0;

  bool operator==(const LiteralComponent&) const = default;
};

struct LiteralRule {
  std::vector<u64> shaders;
  std::vector<LiteralComponent> literals;
  std::string expression;
  bool allow_unused = false;

  bool operator==(const LiteralRule&) const = default;
};

struct TextureClassRule {
  std::array<u32, 6> words = {};
  std::vector<u64> shaders;
  std::vector<u32> slots;
  bool allow_unused = false;

  bool operator==(const TextureClassRule&) const = default;
};

struct ExactTextureRule {
  std::vector<u64> shaders;
  std::vector<u32> slots;
  bool allow_unused = false;

  bool operator==(const ExactTextureRule&) const = default;
};

struct FetchConstantTextureRule {
  std::vector<u64> shaders;
  std::vector<u32> slots;
  bool allow_unused = false;

  bool operator==(const FetchConstantTextureRule&) const = default;
};

struct StageConstantBlock {
  std::string push_member;
  std::string block_name;
  std::string cbuffer_register;

  bool operator==(const StageConstantBlock&) const = default;
};

struct CompileArguments {
  std::vector<std::string> arguments;
  std::vector<std::string> vertex_arguments;
  std::vector<std::string> pixel_arguments;

  bool operator==(const CompileArguments&) const = default;
};

enum class Accuracy : u8 {
  kFast,
  kExact,
};

struct AccuracyConfig {
  Accuracy vertex_math = Accuracy::kFast;
  Accuracy pixel_math = Accuracy::kFast;
  Accuracy textures = Accuracy::kFast;

  bool operator==(const AccuracyConfig&) const = default;
};

struct ShaderBindingLayout {
  std::string header = std::string(kReferenceShaderHeaderName);

  AccuracyConfig accuracy;
  bool trim_output = true;

  StageConstantBlock vertex_constants;
  StageConstantBlock pixel_constants;

  std::string shared_push_member = "SharedConstants";
  std::string shared_block_name = "SharedConstants";
  std::string shared_cbuffer_register = "b2, space4";
  u32 descriptor_table_bytes = 64;

  std::string bool_macro = "BOOL_BIT";
  std::string loop_constant_expression;

  bool alpha_test = true;

  bool alpha_test_variants = false;

  bool half_pixel_offset = true;

  std::string pixel_position_expression =
      "float4((iPos.xy - 0.5) * float2(iFace ? 1.0 : -1.0, 1.0), 0.0, 0.0)";

  std::vector<SharedConstant> shared_constants;

  std::map<u64, std::string> shader_names;

  std::vector<CompareFetchRule> compare_fetch;

  std::vector<LiteralRule> literal_rules;

  std::vector<ExactTextureRule> exact_texture_rules;

  std::vector<FetchConstantTextureRule> fetch_constant_texture_rules;

  std::vector<TextureClassRule> texture_classes;
  u32 texture_class_limit = 4;

  std::vector<VertexInputBinding> vertex_inputs;
  bool declares_vertex_inputs = false;
  std::vector<VertexInputOverride> vertex_input_overrides;

  std::vector<InterpolatorSignature> interpolators;

  std::string vertex_profile = "vs_6_0";
  std::string pixel_profile = "ps_6_0";
  CompileArguments dxil;
  CompileArguments spirv;

  [[nodiscard]] const VertexInputBinding* FindVertexInput(u64 shader_hash, ShaderUsage usage,
                                                          u8 usage_index) const;

  [[nodiscard]] const SharedConstant* FindSharedConstant(std::string_view name) const;

  bool operator==(const ShaderBindingLayout&) const = default;
};

[[nodiscard]] Result<void> CheckSharedConstants(const ShaderBindingLayout& layout);

[[nodiscard]] u32 GetTextureFetchSlotCount(const ShaderBindingLayout& layout);

[[nodiscard]] ShaderBindingLayout MakeReferenceLayout();

struct ReferenceShaderFile {
  std::string_view name;
  std::string_view text;
};

[[nodiscard]] std::span<const ReferenceShaderFile> GetReferenceShaderFiles();

bool GetUsageNames(ShaderUsage usage, std::string_view& semantic, std::string_view& stem);

}  // namespace rex::xenos
