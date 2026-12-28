/**
 * @file        shadergen/hlsl_texture_fetch.h
 * @brief       The HLSL functions that read the fields of a texture fetch constant
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <array>
#include <string>

#include "shadergen/hlsl_alu_code_emitter.h"
#include "shadergen/texture_fetch_code.h"
#include "xenos/shader/texture_fetch_field.h"

namespace rex::gpu {

std::string RenderTextureFetchFunctions();

inline constexpr std::array<HLSLShaderTranslator::ALUCodeEmitter::Value, 6> kHLSLFetchWords = {
    "fetch.words[0]", "fetch.words[1]", "fetch.words[2]",
    "fetch.words[3]", "fetch.words[4]", "fetch.words[5]"};

inline constexpr fetch::TextureFetchWords<HLSLShaderTranslator::ALUCodeEmitter::Value>
    kHLSLTextureFetch = {kHLSLFetchWords, kHLSLFetchWords};

HLSLShaderTranslator::ALUCodeEmitter::Value EmitHLSLFetchField(
    HLSLShaderTranslator::ALUCodeEmitter& e, const fetch::TextureFetchField& field);

HLSLShaderTranslator::ALUCodeEmitter::Value EmitHLSLFetchSize(
    HLSLShaderTranslator::ALUCodeEmitter& e, const fetch::TextureFetchField& field);

}  // namespace rex::gpu
