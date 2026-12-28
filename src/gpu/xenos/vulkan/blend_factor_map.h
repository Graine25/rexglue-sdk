/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 *
 * @modified    Rien Gupta, 2026 - Split out of vulkan/pipeline_cache
 */

#pragma once

#include <rex/types.h>
#include <rex/xenos/state.h>
#include "gpu/xenos/draw_state.h"

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#ifndef VK_ENABLE_BETA_EXTENSIONS
#define VK_ENABLE_BETA_EXTENSIONS
#endif
#include <vulkan/vulkan_core.h>

namespace rex::gpu::vulkan {

// NOLINTNEXTLINE(performance-enum-size): packed key bit field, MSVC packs per type
enum class PipelineBlendFactor : u32 {
  kZero,
  kOne,
  kSrcColor,
  kOneMinusSrcColor,
  kDstColor,
  kOneMinusDstColor,
  kSrcAlpha,
  kOneMinusSrcAlpha,
  kDstAlpha,
  kOneMinusDstAlpha,
  kConstantColor,
  kOneMinusConstantColor,
  kConstantAlpha,
  kOneMinusConstantAlpha,
  kSrcAlphaSaturate,
};

inline PipelineBlendFactor GetColorBlendFactor(xenos::BlendFactor factor) {
  static constexpr PipelineBlendFactor kMap[32] = {
      PipelineBlendFactor::kZero,
      PipelineBlendFactor::kOne,
      PipelineBlendFactor::kZero,
      PipelineBlendFactor::kZero,
      PipelineBlendFactor::kSrcColor,
      PipelineBlendFactor::kOneMinusSrcColor,
      PipelineBlendFactor::kSrcAlpha,
      PipelineBlendFactor::kOneMinusSrcAlpha,
      PipelineBlendFactor::kDstColor,
      PipelineBlendFactor::kOneMinusDstColor,
      PipelineBlendFactor::kDstAlpha,
      PipelineBlendFactor::kOneMinusDstAlpha,
      PipelineBlendFactor::kConstantColor,
      PipelineBlendFactor::kOneMinusConstantColor,
      PipelineBlendFactor::kConstantAlpha,
      PipelineBlendFactor::kOneMinusConstantAlpha,
      PipelineBlendFactor::kSrcAlphaSaturate,
  };
  return kMap[static_cast<u32>(factor) & 0x1F];
}

inline PipelineBlendFactor GetColorBlendFactor(xenos::BlendFactor factor,
                                               bool constant_alpha_color_factors) {
  PipelineBlendFactor host_factor = GetColorBlendFactor(factor);
  if (!constant_alpha_color_factors) {
    if (host_factor == PipelineBlendFactor::kConstantAlpha) {
      return PipelineBlendFactor::kConstantColor;
    }
    if (host_factor == PipelineBlendFactor::kOneMinusConstantAlpha) {
      return PipelineBlendFactor::kOneMinusConstantColor;
    }
  }
  return host_factor;
}

inline PipelineBlendFactor GetAlphaBlendFactor(xenos::BlendFactor factor) {
  static constexpr PipelineBlendFactor kMap[32] = {
      PipelineBlendFactor::kZero,          PipelineBlendFactor::kOne,
      PipelineBlendFactor::kZero,          PipelineBlendFactor::kZero,
      PipelineBlendFactor::kSrcAlpha,      PipelineBlendFactor::kOneMinusSrcAlpha,
      PipelineBlendFactor::kSrcAlpha,      PipelineBlendFactor::kOneMinusSrcAlpha,
      PipelineBlendFactor::kDstAlpha,      PipelineBlendFactor::kOneMinusDstAlpha,
      PipelineBlendFactor::kDstAlpha,      PipelineBlendFactor::kOneMinusDstAlpha,
      PipelineBlendFactor::kConstantAlpha, PipelineBlendFactor::kOneMinusConstantAlpha,
      PipelineBlendFactor::kConstantAlpha, PipelineBlendFactor::kOneMinusConstantAlpha,
      PipelineBlendFactor::kOne,
  };
  return kMap[static_cast<u32>(factor) & 0x1F];
}

constexpr VkBlendFactor GetDualSourceBlendFactor(VkBlendFactor factor) {
  switch (factor) {
    case VK_BLEND_FACTOR_SRC_COLOR:
      return VK_BLEND_FACTOR_SRC1_COLOR;
    case VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR:
      return VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR;
    case VK_BLEND_FACTOR_SRC_ALPHA:
      return VK_BLEND_FACTOR_SRC1_ALPHA;
    case VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA:
      return VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA;
    default:
      return factor;
  }
}

constexpr void SetFragmentShaderOutputFactors(VkPipelineColorBlendAttachmentState& attachment,
                                              draw_state::RT0DualSource rt0_dual_source,
                                              bool is_alpha_2bit,
                                              xenos::ColorRenderTargetFormat format) {
  const auto get_factor = [](xenos::BlendFactor factor) {
    return factor == xenos::BlendFactor::kOne ? VK_BLEND_FACTOR_ONE
                                              : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
  };
  const draw_state::Alpha2BitBlendFactors alpha_factors = draw_state::GetAlpha2BitBlendFactors(
      rt0_dual_source, is_alpha_2bit, format,
      attachment.dstAlphaBlendFactor == VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
  if (rt0_dual_source != draw_state::RT0DualSource::kNone) {
    for (VkBlendFactor* factor :
         {&attachment.srcColorBlendFactor, &attachment.dstColorBlendFactor,
          &attachment.srcAlphaBlendFactor, &attachment.dstAlphaBlendFactor}) {
      *factor = GetDualSourceBlendFactor(*factor);
    }
  }
  if (alpha_factors.source) {
    attachment.srcAlphaBlendFactor = get_factor(*alpha_factors.source);
  }
  if (alpha_factors.dest) {
    attachment.dstAlphaBlendFactor = get_factor(*alpha_factors.dest);
  }
}

}  // namespace rex::gpu::vulkan
