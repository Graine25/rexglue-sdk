/**
 * @file        tests/unit/gpu/dxbc_translator_test.cpp
 * @brief       The DXBC translator builds in unit_tests and its shader code walks whole.
 *
 * @copyright   Copyright (c) 2026 Rien Gupta <rgupta9@scu.edu>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include "rex_test.h"

#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

#include <rex/settings_registry.h>
#include <rex/types.h>
#include <rex/xenos/state.h>

#include "dxbc_translate_helpers.h"
#include "gpu/xenos/format/dxbc.h"
#include "gpu/xenos/xenos_settings.h"
#include "ucode_corpus.h"

namespace {

using rex::u32;
using rex::u8;

struct XenosOwner : rex::gpu::XenosSettings {
  XenosOwner() { REQUIRE(REX_SETTINGS().Register(*this)); }
  ~XenosOwner() { REX_SETTINGS().Unregister(*this); }
};

bool StartsWithDXBC(const std::vector<u8>& bytes) {
  return bytes.size() >= 4 && std::memcmp(bytes.data(), "DXBC", 4) == 0;
}

/** A container of one SHEX chunk: custom data of one dword, then ret. */
std::vector<u8> HandBuiltContainer() {
  namespace dxbc = rex::gpu::dxbc;
  const u32 code[] = {
      dxbc::VersionToken(dxbc::ProgramType::kPixelShader, 5, 1),
      6,
      u32{std::to_underlying(dxbc::Opcode::kCustomData)} |
          (u32{std::to_underlying(dxbc::CustomDataClass::kComment)} << 11),
      3,
      0x12345678,
      dxbc::OpcodeToken(dxbc::Opcode::kRet, 0),
  };
  std::vector<u32> words(sizeof(dxbc::ContainerHeader) / sizeof(u32) + 1);
  auto& header = *reinterpret_cast<dxbc::ContainerHeader*>(words.data());
  header.InitializeIdentification();
  header.blob_count = 1;
  words.back() = static_cast<u32>(words.size() * sizeof(u32));
  words.push_back(std::to_underlying(dxbc::BlobHeader::FourCC::kShaderEx));
  words.push_back(sizeof(code));
  words.insert(words.end(), std::begin(code), std::end(code));
  reinterpret_cast<dxbc::ContainerHeader*>(words.data())->size_bytes =
      static_cast<u32>(words.size() * sizeof(u32));
  std::vector<u8> bytes(words.size() * sizeof(u32));
  std::memcpy(bytes.data(), words.data(), bytes.size());
  return bytes;
}

}  // namespace

REX_TEST_CASE("A trivial pixel shader translates to DXBC in RTV and ROV modes",
              "[gpu][shader][dxbc]") {
  XenosOwner settings;
  const std::vector<u32> ucode = rex::test::BuildTrivialPixelUcode();
  const std::vector<u8> rtv =
      rex::test::TranslateDXBC(ucode, rex::xenos::ShaderType::kPixel, false, settings);
  const std::vector<u8> rov =
      rex::test::TranslateDXBC(ucode, rex::xenos::ShaderType::kPixel, true, settings);
  CHECK(StartsWithDXBC(rtv));
  CHECK(StartsWithDXBC(rov));

  const rex::test::DXBCShaderStats rtv_stats = rex::test::WalkDXBCShader(rtv);
  const rex::test::DXBCShaderStats rov_stats = rex::test::WalkDXBCShader(rov);
  REQUIRE(rtv_stats.found);
  REQUIRE(rov_stats.found);
  CHECK(rtv_stats.instruction_count >= 1);
  CHECK(rov_stats.instruction_count > rtv_stats.instruction_count);
}

REX_TEST_CASE("The DXBC walker counts every instruction of the chunk", "[gpu][shader][dxbc]") {
  SECTION("a hand-built chunk with custom data") {
    const rex::test::DXBCShaderStats stats = rex::test::WalkDXBCShader(HandBuiltContainer());
    REQUIRE(stats.found);
    CHECK(stats.instruction_count == 2);
    CHECK(stats.length_dwords == 6);
    CHECK(stats.walked_dwords == 6);
    CHECK(stats.opcodes.at(u32{std::to_underlying(rex::gpu::dxbc::Opcode::kCustomData)}) == 1);
    CHECK(stats.opcodes.at(u32{std::to_underlying(rex::gpu::dxbc::Opcode::kRet)}) == 1);
    CHECK(stats.sequence ==
          std::vector<u32>{u32{std::to_underlying(rex::gpu::dxbc::Opcode::kCustomData)},
                           u32{std::to_underlying(rex::gpu::dxbc::Opcode::kRet)}});
    CHECK(rex::test::CountOpcode(stats, rex::gpu::dxbc::Opcode::kRet) == 1);
    CHECK(rex::test::CountOpcode(stats, rex::gpu::dxbc::Opcode::kMul) == 0);
    CHECK(rex::test::FirstIndexOf(
              stats, {rex::gpu::dxbc::Opcode::kRet, rex::gpu::dxbc::Opcode::kCustomData}) == 0);
    CHECK(rex::test::LastIndexOf(
              stats, {rex::gpu::dxbc::Opcode::kRet, rex::gpu::dxbc::Opcode::kCustomData}) == 1);
    CHECK(rex::test::FirstIndexOf(stats, {rex::gpu::dxbc::Opcode::kMul}) == SIZE_MAX);
    CHECK(rex::test::LastIndexOf(stats, {rex::gpu::dxbc::Opcode::kMul}) == SIZE_MAX);
  }

  SECTION("translated shaders") {
    XenosOwner settings;
    const std::vector<u32> vertex = rex::test::BuildVertexUcode(16, 4);
    const std::vector<u32> pixel = rex::test::BuildPixelUcode(4, 32);
    const std::vector<u32> loop = rex::test::BuildLoopPixelUcode();
    const struct {
      const std::vector<u32>& ucode;
      rex::xenos::ShaderType type;
      bool rov;
    } shaders[] = {
        {vertex, rex::xenos::ShaderType::kVertex, false},
        {pixel, rex::xenos::ShaderType::kPixel, false},
        {pixel, rex::xenos::ShaderType::kPixel, true},
        {loop, rex::xenos::ShaderType::kPixel, true},
    };
    for (const auto& shader : shaders) {
      const rex::test::DXBCShaderStats stats = rex::test::WalkDXBCShader(
          rex::test::TranslateDXBC(shader.ucode, shader.type, shader.rov, settings));
      REQUIRE(stats.found);
      CHECK(stats.length_dwords > 2);
      CHECK(stats.walked_dwords == stats.length_dwords);
      u32 counted = 0;
      for (const auto& [opcode, count] : stats.opcodes) {
        counted += count;
      }
      CHECK(counted == stats.instruction_count);
    }
  }

  SECTION("a cut chunk stops short") {
    std::vector<u8> bytes = HandBuiltContainer();
    // The custom data claims 9 dwords, past the end of the chunk.
    const size_t custom_length = bytes.size() - 3 * sizeof(u32);
    const u32 length = 9;
    std::memcpy(bytes.data() + custom_length, &length, sizeof(length));
    const rex::test::DXBCShaderStats stats = rex::test::WalkDXBCShader(bytes);
    REQUIRE(stats.found);
    CHECK(stats.instruction_count == 0);
    CHECK(stats.walked_dwords < stats.length_dwords);
  }
}

REX_TEST_CASE("A pixel shader modification edit reaches the DXBC translation",
              "[gpu][shader][dxbc]") {
  XenosOwner settings;
  const std::vector<u32> ucode = rex::test::BuildTrivialPixelUcode();
  const rex::test::DXBCShaderStats generic = rex::test::WalkDXBCShader(
      rex::test::TranslateDXBC(ucode, rex::xenos::ShaderType::kPixel, false, settings));
  const rex::test::DXBCShaderStats premultiplied = rex::test::WalkDXBCShader(
      rex::test::TranslateDXBC(ucode, rex::xenos::ShaderType::kPixel, false, settings,
                               rex::gpu::GraphicsProvider::GPUVendorID::kNvidia,
                               [](rex::gpu::DXBCShaderTranslator::Modification& modification) {
                                 modification.pixel_rtv.premultiply_color_by_source_alpha = 1;
                               }));
  REQUIRE(generic.found);
  REQUIRE(premultiplied.found);
  CHECK(rex::test::CountOpcode(premultiplied, rex::gpu::dxbc::Opcode::kMul) ==
        rex::test::CountOpcode(generic, rex::gpu::dxbc::Opcode::kMul) + 1);
}

REX_TEST_CASE("Each RTV output is multiplied by the source alpha by its own DXBC mask bit",
              "[gpu][shader][dxbc]") {
  XenosOwner settings;
  using rex::gpu::DXBCShaderTranslator;
  for (u32 rt = 0; rt < rex::xenos::kMaxColorRenderTargets; ++rt) {
    CAPTURE(rt);
    const std::vector<u32> ucode =
        rex::test::ucode_corpus_detail::AssembleExecs({rex::test::ucode_corpus_detail::Export(
            std::to_underlying(rex::xenos::ucode::ExportRegister::kPSColor0) + rt, 0)});
    const auto count_muls = [&](u32 color_mask, u32 alpha_mask) {
      const rex::test::DXBCShaderStats stats = rex::test::WalkDXBCShader(rex::test::TranslateDXBC(
          ucode, rex::xenos::ShaderType::kPixel, false, settings,
          rex::gpu::GraphicsProvider::GPUVendorID::kNvidia,
          [color_mask, alpha_mask](DXBCShaderTranslator::Modification& modification) {
            modification.pixel_rtv.premultiply_color_by_source_alpha = color_mask;
            modification.pixel_rtv.premultiply_alpha_by_source_alpha = alpha_mask;
          }));
      REQUIRE(stats.found);
      return rex::test::CountOpcode(stats, rex::gpu::dxbc::Opcode::kMul);
    };
    const u32 bit = u32{1} << rt;
    const u32 plain = count_muls(0, 0);
    CHECK(count_muls(bit, 0) == plain + 1);
    CHECK(count_muls(0, bit) == plain + 1);
    CHECK(count_muls(bit, bit) == plain + 2);
    // Bits of other render targets leave this one alone.
    CHECK(count_muls(0b1111 & ~bit, 0b1111 & ~bit) == plain);
  }
}

REX_TEST_CASE("The DXBC RTV view of the pixel modification shares the common fields",
              "[gpu][shader][dxbc]") {
  using Modification = rex::gpu::DXBCShaderTranslator::Modification;
  Modification modification;
  modification.value = 0;
  modification.pixel.interpolator_mask = 0x8421;
  modification.pixel.interpolators_centroid = 0x0180;
  modification.pixel.param_gen_enable = 1;
  modification.pixel.param_gen_interpolator = 0b1010;
  modification.pixel.param_gen_point = 1;
  modification.pixel.dynamic_addressable_register_count = 0xA5;
  modification.pixel.depth_stencil_mode = Modification::DepthStencilMode::kFloat24Rounding;
  CHECK(modification.pixel_rtv.interpolator_mask == 0x8421);
  CHECK(modification.pixel_rtv.interpolators_centroid == 0x0180);
  CHECK(modification.pixel_rtv.param_gen_enable == 1);
  CHECK(modification.pixel_rtv.param_gen_interpolator == 0b1010);
  CHECK(modification.pixel_rtv.param_gen_point == 1);
  CHECK(modification.pixel_rtv.dynamic_addressable_register_count == 0xA5);
  CHECK(modification.pixel_rtv.depth_stencil_mode ==
        Modification::DepthStencilMode::kFloat24Rounding);
  CHECK(modification.pixel_rtv.premultiply_color_by_source_alpha == 0);
  CHECK(modification.pixel_rtv.premultiply_alpha_by_source_alpha == 0);
  // The masks end inside the 64 bits.
  modification.pixel_rtv.premultiply_color_by_source_alpha = 0b1111;
  modification.pixel_rtv.premultiply_alpha_by_source_alpha = 0b1111;
  CHECK(modification.pixel.interpolator_mask == 0x8421);
  CHECK(modification.pixel.dynamic_addressable_register_count == 0xA5);
  CHECK(modification.pixel.depth_stencil_mode == Modification::DepthStencilMode::kFloat24Rounding);
  CHECK(modification.pixel_rtv.premultiply_color_by_source_alpha == 0b1111);
  CHECK(modification.pixel_rtv.premultiply_alpha_by_source_alpha == 0b1111);
}
