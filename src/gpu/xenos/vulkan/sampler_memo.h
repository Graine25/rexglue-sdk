/**
 * @file        gpu/xenos/vulkan/sampler_memo.h
 * @brief       When a Vulkan draw can keep the sampler of the previous draw for a sampler slot.
 *
 * @copyright   Copyright (c) 2026 Rien Gupta <rgupta9@scu.edu>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */
#pragma once

#include <rex/types.h>

namespace rex::gpu::vulkan {

template <typename Parameters, typename Sampler>
constexpr bool CanReuseSampler(const Parameters& kept, Sampler kept_sampler, u64 kept_submission,
                               const Parameters& wanted, u64 submission, u32 attempt) {
  return attempt == 0 && kept_sampler != Sampler{} && kept_submission == submission &&
         kept == wanted;
}

}  // namespace rex::gpu::vulkan
