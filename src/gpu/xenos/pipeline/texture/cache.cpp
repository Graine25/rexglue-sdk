/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#include "gpu/xenos/pipeline/texture/cache.h"

#include <rex/chrono.h>

#include <rex/logging/log_category.h>
#include <rex/math.h>

#include "gpu/xenos/shared_memory.h"
#include <algorithm>
#include <cstdint>
#include <utility>
#include <rex/assert.h>
#include <rex/platform/perf.h>
#include <rex/xenos/texture.h>
#include <rex/xenos/register.h>
#include <rex/xenos/fetch.h>
#include <rex/xenos/format.h>
#include <rex/bit.h>

namespace rex::gpu {

const TextureCache::LoadShaderInfo TextureCache::kLoadShaderInfo[kLoadShaderCount] = {
    {1, 4},   // k8bpb
    {2, 4},   // k16bpb
    {4, 3},   // k32bpb
    {8, 2},   // k64bpb
    {16, 1},  // k128bpb
    {2, 4},   // kR5G5B5A1ToB5G5R5A1
    {2, 4},   // kR5G6B5ToB5G6R5
    {2, 4},   // kR5G5B6ToB5G6R5WithRBGASwizzle
    {2, 4},   // kRGBA4ToBGRA4
    {2, 4},   // kRGBA4ToARGB4
    {4, 3},   // kGBGR8ToGRGB8
    {8, 3},   // kGBGR8ToRGB8
    {4, 3},   // kBGRG8ToRGBG8
    {8, 3},   // kBGRG8ToRGB8
    {8, 3},   // kR10G11B11ToRGBA16
    {8, 3},   // kR10G11B11ToRGBA16SNorm
    {8, 3},   // kR11G11B10ToRGBA16
    {8, 3},   // kR11G11B10ToRGBA16SNorm
    {2, 4},   // kR16UNormToFloat
    {2, 4},   // kR16SNormToFloat
    {4, 3},   // kRG16UNormToFloat
    {4, 3},   // kRG16SNormToFloat
    {8, 2},   // kRGBA16UNormToFloat
    {8, 2},   // kRGBA16SNormToFloat
    {4, 2},   // kDXT1ToRGBA8
    {4, 1},   // kDXT3ToRGBA8
    {4, 1},   // kDXT5ToRGBA8
    {2, 1},   // kDXNToRG8
    {1, 2},   // kDXT3A
    {2, 2},   // kDXT3AAs1111ToBGRA4
    {2, 2},   // kDXT3AAs1111ToARGB4
    {1, 2},   // kDXT5AToR8
    {2, 2},   // kCTX1
    {4, 3},   // kDepthUnorm
    {4, 3},   // kDepthFloat
};

TextureCache::TextureCache(const xenos::RegisterFile& register_file, const XenosSettings& settings,
                           SharedMemory& shared_memory, u32 draw_resolution_scale_x,
                           u32 draw_resolution_scale_y)
    : register_file_(register_file),
      settings_(settings),
      shared_memory_(shared_memory),
      draw_resolution_scale_x_(draw_resolution_scale_x),
      draw_resolution_scale_y_(draw_resolution_scale_y),
      draw_resolution_scale_x_divisor_(draw_resolution_scale_x),
      draw_resolution_scale_y_divisor_(draw_resolution_scale_y) {
  REX_ASSERT(draw_resolution_scale_x >= 1);
  REX_ASSERT(draw_resolution_scale_x <= kMaxDrawResolutionScaleAlongAxis);
  REX_ASSERT(draw_resolution_scale_y >= 1);
  REX_ASSERT(draw_resolution_scale_y <= kMaxDrawResolutionScaleAlongAxis);

  if (draw_resolution_scale_x > 1 || draw_resolution_scale_y > 1) {
    constexpr u32 kScaledResolvePageDwordCount = SharedMemory::kBufferSize / 4096 / 32;
    scaled_resolve_pages_ = std::unique_ptr<u32[]>(new u32[kScaledResolvePageDwordCount]);
    std::memset(scaled_resolve_pages_.get(), 0, kScaledResolvePageDwordCount * sizeof(u32));
    std::memset(scaled_resolve_pages_l2_, 0, sizeof(scaled_resolve_pages_l2_));
    scaled_resolve_global_watch_handle_ =
        shared_memory.RegisterGlobalWatch(ScaledResolveGlobalWatchCallbackThunk, this);
  }
}

TextureCache::~TextureCache() {
  DestroyAllTextures(true);

  if (scaled_resolve_global_watch_handle_) {
    GetSharedMemory().UnregisterGlobalWatch(scaled_resolve_global_watch_handle_);
  }
}

bool TextureCache::GetConfigDrawResolutionScale(u32 requested_x, u32 requested_y, u32& x_out,
                                                u32& y_out) {
  u32 config_x = std::max(UINT32_C(1), requested_x);
  u32 config_y = std::max(UINT32_C(1), requested_y);

  u32 clamped_x = std::min(kMaxDrawResolutionScaleAlongAxis, config_x);
  u32 clamped_y = std::min(kMaxDrawResolutionScaleAlongAxis, config_y);
  x_out = clamped_x;
  y_out = clamped_y;
  return clamped_x == config_x && clamped_y == config_y;
}

bool TextureCache::ClampDrawResolutionScaleToMaxSupported(u32& scale_x, u32& scale_y,
                                                          bool sparse_bind_supported,
                                                          u32 virtual_address_bits_per_resource) {
  // Without sparse/tiled resource support, resolution scaling is not possible
  // because the scaled address space exceeds what simple buffers can handle.
  if (!sparse_bind_supported) {
    bool was_clamped = scale_x > 1 || scale_y > 1;
    scale_x = 1;
    scale_y = 1;
    return !was_clamped;
  }

  // With sparse binding, limit based on virtual address space if specified.
  bool was_clamped = false;
  if (virtual_address_bits_per_resource > 0) {
    while (scale_x > 1 || scale_y > 1) {
      u64 highest_scaled_address = u64(SharedMemory::kBufferSize) * (scale_x * scale_y) - 1;
      if (u32(64) - rex::lzcnt(highest_scaled_address) <= virtual_address_bits_per_resource) {
        break;
      }
      // When reducing from a square size, prefer decreasing the horizontal
      // resolution as vertical resolution difference is visible more clearly in
      // perspective.
      was_clamped = true;
      if (scale_x >= scale_y) {
        --scale_x;
      } else {
        --scale_y;
      }
    }
  }

  return !was_clamped;
}

void TextureCache::LogSamplerParameters(u32 fetch_constant, u32 packed) const {
  if (!settings_.log_samplers.Get()) {
    return;
  }
  REXGPU_INFO(
      "log_samplers: fetch {}, value 0x{:08X}, clamp {}/{}/{}, border {}, "
      "linear mag {} min {} mip {}, aniso {}, mip min level {}, base map {}",
      fetch_constant, packed, packed & 0x7, (packed >> 3) & 0x7, (packed >> 6) & 0x7,
      (packed >> 9) & 0x3, (packed >> 11) & 0x1, (packed >> 12) & 0x1, (packed >> 13) & 0x1,
      (packed >> 14) & 0x7, (packed >> 17) & 0xF, (packed >> 21) & 0x1);
}

void TextureCache::LogTextureLoad(const TextureKey& key, u32 load_shader, bool load_base,
                                  bool load_mips) const {
  if (!settings_.log_texture_loads.Get()) {
    return;
  }
  REXGPU_INFO(
      "log_texture_loads: base 0x{:08X} mips 0x{:08X}, {}x{}x{}, {} mips, "
      "{}, pitch {}, {}{}{}, load shader {}, loading {}{}",
      key.base_page << 12, key.mip_page << 12, key.width_minus_1 + 1, key.height_minus_1 + 1,
      key.depth_or_array_size_minus_1 + 1, key.mip_max_level + 1,
      xenos::FormatInfo::Get(key.format)->name, key.pitch, key.tiled ? "tiled" : "linear",
      key.packed_mips ? ", packed mips" : "", key.signed_separate ? ", signed" : "", load_shader,
      load_base ? "base" : "", load_mips ? " mips" : "");
}

void TextureCache::ClearCache() {
  DestroyAllTextures();
}

void TextureCache::CompletedSubmissionUpdated(u64 completed_submission_index) {
  // If memory usage is too high, destroy unused textures.
  u64 current_time = rex::Clock::QueryHostUptimeMillis();
  // texture_cache_memory_limit_render_to_texture is assumed to be included in
  // texture_cache_memory_limit_soft and texture_cache_memory_limit_hard, at 1x,
  // so subtracting 1 from the scale.
  u32 limit_scaled_resolve_add_mb = settings_.texture_cache_memory_limit_render_to_texture.Get() *
                                    (GetDrawResolutionScaleX() * GetDrawResolutionScaleY() - 1);
  u32 limit_soft_mb = settings_.texture_cache_memory_limit_soft.Get() + limit_scaled_resolve_add_mb;
  u32 limit_hard_mb = settings_.texture_cache_memory_limit_hard.Get() + limit_scaled_resolve_add_mb;
  u32 limit_soft_lifetime = settings_.texture_cache_memory_limit_soft_lifetime.Get() * 1000;
  bool destroyed_any = false;
  while (texture_used_first_ != nullptr) {
    u64 total_host_memory_usage_mb =
        (textures_total_host_memory_usage_ + ((UINT32_C(1) << 20) - 1)) >> 20;
    bool limit_hard_exceeded = total_host_memory_usage_mb > limit_hard_mb;
    if (total_host_memory_usage_mb <= limit_soft_mb && !limit_hard_exceeded) {
      break;
    }
    Texture* texture = texture_used_first_;
    if (texture->last_usage_submission_index() > completed_submission_index) {
      break;
    }
    if (!limit_hard_exceeded && (texture->last_usage_time() + limit_soft_lifetime) > current_time) {
      break;
    }
    if (!destroyed_any) {
      destroyed_any = true;
      // The texture being destroyed might have been bound in the previous
      // submissions, and nothing has overwritten the binding yet, so completion
      // of the submission where the texture was last actually used on the GPU
      // doesn't imply that it's not bound currently. Reset bindings if
      // any texture has been destroyed.
      ResetTextureBindings();
    }
    // Remove the texture from the map and destroy it via its unique_ptr.
    auto found_texture_it = textures_.find(texture->GetKey());
    REX_ASSERT(found_texture_it != textures_.end());
    if (found_texture_it != textures_.end()) {
      REX_ASSERT(found_texture_it->second.get() == texture);
      textures_.erase(found_texture_it);
      // `texture` is invalid now.
    }
  }
  if (destroyed_any) {
    REX_PROFILE_PLOT("gpu/texture_cache/textures", textures_.size());
  }
}

void TextureCache::BeginSubmission(u64 new_submission_index) {
  REX_ASSERT(new_submission_index > current_submission_index_);
  current_submission_index_ = new_submission_index;
  current_submission_time_ = rex::Clock::QueryHostUptimeMillis();
}

void TextureCache::BeginFrame() {
  // In case there was a failure to create something in the previous frame, make
  // sure bindings are reset so a new attempt will surely be made if the texture
  // is requested again.
  ResetTextureBindings();
}

void TextureCache::MarkRangeAsResolved(u32 start_unscaled, u32 length_unscaled,
                                       bool resolution_scaled) {
  if (length_unscaled == 0) {
    return;
  }
  start_unscaled &= 0x1FFFFFFF;
  length_unscaled = std::min(length_unscaled, 0x20000000 - start_unscaled);

  if (IsDrawResolutionScaled()) {
    u32 page_first = start_unscaled >> 12;
    u32 page_last = (start_unscaled + length_unscaled - 1) >> 12;
    u32 block_first = page_first >> 5;
    u32 block_last = page_last >> 5;
    auto global_lock = GetSharedMemory().AcquireLock();
    for (u32 i = block_first; i <= block_last; ++i) {
      u32 add_bits = UINT32_MAX;
      if (i == block_first) {
        add_bits &= ~((UINT32_C(1) << (page_first & 31)) - 1);
      }
      if (i == block_last && (page_last & 31) != 31) {
        add_bits &= (UINT32_C(1) << ((page_last & 31) + 1)) - 1;
      }
      if (resolution_scaled) {
        scaled_resolve_pages_[i] |= add_bits;
        scaled_resolve_pages_l2_[i >> 6] |= UINT64_C(1) << (i & 63);
      } else {
        // Native resolve data is in shared memory.
        // Clear the same way the CPU write watch does.
        scaled_resolve_pages_[i] &= ~add_bits;
        if (!scaled_resolve_pages_[i]) {
          scaled_resolve_pages_l2_[i >> 6] &= ~(UINT64_C(1) << (i & 63));
        }
      }
    }
    // What the shared memory buffer holds here isn't any earlier resolve's
    // output anymore. A scaled resolve mirrored there is recorded again after.
    for (auto it = scaled_resolve_extents_.begin();
         it != scaled_resolve_extents_.end() && it->first <= page_last;) {
      if (it->second >= page_first) {
        it = scaled_resolve_extents_.erase(it);
      } else {
        ++it;
      }
    }
  }

  // Invalidate textures. Toggling individual textures between scaled and
  // unscaled also relies on invalidation through shared memory.
  GetSharedMemory().RangeWrittenByGPU(start_unscaled, length_unscaled);
}

void TextureCache::MarkScaledResolveMirrored(u32 start_unscaled, u32 length_unscaled) {
  if (!IsDrawResolutionScaled() || !length_unscaled) {
    return;
  }
  start_unscaled &= 0x1FFFFFFF;
  length_unscaled = std::min(length_unscaled, 0x20000000 - start_unscaled);
  u32 page_first = start_unscaled >> 12;
  u32 page_last = (start_unscaled + length_unscaled - 1) >> 12;
  auto global_lock = GetSharedMemory().AcquireLock();
  // Past the limit, a CPU write unmarks only the pages it writes.
  if (scaled_resolve_extents_.size() >= kMaxScaledResolveExtents) {
    scaled_resolve_extents_.clear();
  }
  // Resolves at one base with different extents, like a downsampling chain,
  // keep the largest.
  auto extent = scaled_resolve_extents_.try_emplace(page_first, page_last);
  extent.first->second = std::max(extent.first->second, page_last);
}

u32 TextureCache::GuestToHostSwizzle(u32 guest_swizzle, u32 host_format_swizzle) {
  u32 host_swizzle = 0;
  for (u32 i = 0; i < 4; ++i) {
    u32 guest_swizzle_component = (guest_swizzle >> (3 * i)) & 0b111;
    u32 host_swizzle_component;
    if (guest_swizzle_component >= xenos::REXGPU_SWIZZLE_0) {
      // Get rid of 6 and 7 values (to prevent host GPU errors if the game has
      // something broken) the simple way - by changing them to 4 (0) and 5 (1).
      host_swizzle_component = guest_swizzle_component & 0b101;
    } else {
      host_swizzle_component = (host_format_swizzle >> (3 * guest_swizzle_component)) & 0b111;
    }
    host_swizzle |= host_swizzle_component << (3 * i);
  }
  return host_swizzle;
}

void TextureCache::RequestTextures(u32 used_texture_mask) {
  const auto& regs = GetRegisterFile();

  // Clear the aggregate flag, but invalidate only actually used outdated
  // bindings below to avoid resyncing all slots on unrelated texture updates.
  {
    REX_PROFILE_SCOPE("TextureCache::InvalidateOutdatedBindings");
    texture_became_outdated_.exchange(false, std::memory_order_acquire);
    InvalidateUsedOutdatedBindings(used_texture_mask);
  }

  // Update the texture keys and the textures.
  u32 bindings_changed = 0;
  u32 textures_remaining = used_texture_mask & ~texture_bindings_in_sync_;
  u32 index = 0;

  Texture* textures_to_load[64];  // max bits = 32, can be unsigned + signed
                                  // means max array size = 64
  u32 num_textures_to_load = 0;
  // Textures bound to multiple fetch constants are only loaded once.
  auto queue_texture_to_load = [&](Texture* texture) {
    for (u32 i = 0; i < num_textures_to_load; ++i) {
      if (textures_to_load[i] == texture) {
        return;
      }
    }
    textures_to_load[num_textures_to_load++] = texture;
  };
  {
    REX_PROFILE_SCOPE("TextureCache::UpdateBindingKeys");
    while (rex::bit_scan_forward(textures_remaining, &index)) {
      u32 index_bit = UINT32_C(1) << index;
      textures_remaining = rex::clear_lowest_bit(textures_remaining);
      TranslatedTextureBinding& binding = translated_texture_bindings_[index];
      xenos::TextureFetch fetch = regs.GetTextureFetch(index);
      TextureKey old_key = binding.key;
      u32 old_integer_scale_bits = binding.integer_scale_bits;
      u8 old_swizzled_signs = binding.swizzled_signs;
      const bool binding_was_outdated = old_key.is_valid && IsBindingOutdatedForUse(binding);
      GetTextureKeyFromFetchConstant(settings_, fetch, binding.key, &binding.swizzled_signs);
      texture_bindings_in_sync_ |= index_bit;
      if (!binding.key.is_valid) {
        if (old_key.is_valid) {
          bindings_changed |= index_bit;
        }
        binding.Reset();
        continue;
      }
      u32 old_host_swizzle = binding.host_swizzle;
      binding.host_swizzle = GuestToHostSwizzle(fetch.swizzle, GetHostFormatSwizzle(binding.key));
      binding.integer_scale_bits = GetIntegerScaleBits(fetch, binding.swizzled_signs);

      // Check if need to load the unsigned and the signed versions of the
      // texture (if the format is emulated with different host bit
      // representations for signed and unsigned - otherwise only the unsigned
      // one is loaded).
      bool key_changed = binding.key != old_key;
      bool any_sign_was_not_signed = xenos::HasNonSignedComponent(old_swizzled_signs);
      bool any_sign_was_signed = xenos::HasSignedComponent(old_swizzled_signs);
      bool any_sign_is_not_signed = xenos::HasNonSignedComponent(binding.swizzled_signs);
      bool any_sign_is_signed = xenos::HasSignedComponent(binding.swizzled_signs);
      if (key_changed || binding.integer_scale_bits != old_integer_scale_bits ||
          binding.host_swizzle != old_host_swizzle ||
          any_sign_is_not_signed != any_sign_was_not_signed ||
          any_sign_is_signed != any_sign_was_signed) {
        bindings_changed |= index_bit;
      }
      bool load_unsigned_data = false, load_signed_data = false;
      if (IsSignedVersionSeparateForFormat(binding.key)) {
        // Can reuse previously loaded unsigned/signed versions if the key is
        // the same and the texture was previously bound as unsigned/signed
        // respectively (checking the previous values of signedness rather than
        // binding.texture != nullptr and binding.texture_signed != nullptr also
        // prevents repeated attempts to load the texture if it has failed to
        // load).
        if (any_sign_is_not_signed) {
          if (key_changed || !any_sign_was_not_signed) {
            binding.texture = FindOrCreateTexture(binding.key);
            load_unsigned_data = true;
          } else if (binding_was_outdated && binding.texture != nullptr) {
            // Fetch constants unchanged but watched guest memory changed -
            // force a data upload against the same Texture*.
            load_unsigned_data = true;
          }
        } else {
          binding.texture = nullptr;
        }
        if (any_sign_is_signed) {
          if (key_changed || !any_sign_was_signed) {
            TextureKey signed_key = binding.key;
            signed_key.signed_separate = 1;
            binding.texture_signed = FindOrCreateTexture(signed_key);
            load_signed_data = true;
          } else if (binding_was_outdated && binding.texture_signed != nullptr) {
            load_signed_data = true;
          }
        } else {
          binding.texture_signed = nullptr;
        }
      } else {
        // Same resource for both unsigned and signed, but descriptor formats
        // may be different.
        if (key_changed) {
          binding.texture = FindOrCreateTexture(binding.key);
          load_unsigned_data = true;
        } else if (binding_was_outdated && binding.texture != nullptr) {
          load_unsigned_data = true;
        }
        binding.texture_signed = nullptr;
      }
      if (load_unsigned_data && binding.texture != nullptr) {
        queue_texture_to_load(binding.texture);
      }
      if (load_signed_data && binding.texture_signed != nullptr) {
        queue_texture_to_load(binding.texture_signed);
      }
    }
  }

  LoadTexturesData(textures_to_load, num_textures_to_load);

  if (bindings_changed) {
    REX_PROFILE_SCOPE("TextureCache::UpdateTextureBindings");
    UpdateHostTextureBindings(bindings_changed);
  }
}

bool TextureCache::AnyUsedTextureRequestWorkPending(u32 used_texture_mask) const {
  if (!used_texture_mask) {
    return false;
  }
  // Any used slot that is out of sync needs work.
  if (used_texture_mask & ~texture_bindings_in_sync_) {
    return true;
  }
  // Any in-sync slot whose backing texture data is outdated also needs work.
  u32 used_in_sync = used_texture_mask & texture_bindings_in_sync_;
  u32 index = 0;
  while (rex::bit_scan_forward(used_in_sync, &index)) {
    used_in_sync = rex::clear_lowest_bit(used_in_sync);
    const TranslatedTextureBinding& binding = translated_texture_bindings_[index];
    if (binding.key.is_valid && IsBindingOutdatedForUse(binding)) {
      return true;
    }
  }
  return false;
}

bool TextureCache::IsBindingOutdatedForUse(const TranslatedTextureBinding& binding) const {
  auto is_texture_outdated = [](const Texture* texture) {
    return texture && (texture->base_outdated_lockless() || texture->mips_outdated_lockless());
  };
  return is_texture_outdated(binding.texture) || is_texture_outdated(binding.texture_signed);
}

// Clears the in-sync bit for used slots whose backing texture data is stale so
// the main RequestTextures loop reprocesses them (re-binding the same Texture*
// with fresh data uploaded via LoadTexturesData). Only used-and-outdated slots
// are touched; non-used and clean slots keep their cached state.
void TextureCache::InvalidateUsedOutdatedBindings(u32 used_texture_mask) {
  u32 used_in_sync = used_texture_mask & texture_bindings_in_sync_;
  u32 index = 0;
  while (rex::bit_scan_forward(used_in_sync, &index)) {
    u32 index_bit = UINT32_C(1) << index;
    used_in_sync = rex::clear_lowest_bit(used_in_sync);
    const TranslatedTextureBinding& binding = translated_texture_bindings_[index];
    if (IsBindingOutdatedForUse(binding)) {
      texture_bindings_in_sync_ &= ~index_bit;
    }
  }
}

const char* TextureCache::TextureKey::GetLogDimensionName(xenos::DataDimension dimension) {
  switch (dimension) {
    case xenos::DataDimension::k1D:
      return "1D";
    case xenos::DataDimension::k2DOrStacked:
      return "2D";
    case xenos::DataDimension::k3D:
      return "3D";
    case xenos::DataDimension::kCube:
      return "cube";
    default:
      REX_UNHANDLED_CASE(dimension);
      return "unknown";
  }
}

void TextureCache::TextureKey::LogAction(const char* action) const {
  REXGPU_DEBUG(
      "{} {} {}{}x{}x{} {} {} texture with {} {}packed mip level{}, "
      "base at 0x{:08X} (pitch {}), mips at 0x{:08X}",
      action, tiled ? "tiled" : "linear", scaled_resolve ? "scaled " : "", GetWidth(), GetHeight(),
      GetDepthOrArraySize(), GetLogDimensionName(), xenos::FormatInfo::Get(format)->name,
      mip_max_level + 1, packed_mips ? "" : "un", mip_max_level != 0 ? "s" : "", base_page << 12,
      pitch << 5, mip_page << 12);
}

void TextureCache::Texture::LogAction(const char* action) const {
  REXGPU_DEBUG(
      "{} {} {}{}x{}x{} {} {} texture with {} {}packed mip level{}, "
      "base at 0x{:08X} (pitch {}, size 0x{:08X}), mips at 0x{:08X} (size "
      "0x{:08X})",
      action, key_.tiled ? "tiled" : "linear", key_.scaled_resolve ? "scaled " : "",
      key_.GetWidth(), key_.GetHeight(), key_.GetDepthOrArraySize(), key_.GetLogDimensionName(),
      xenos::FormatInfo::Get(key_.format)->name, key_.mip_max_level + 1,
      key_.packed_mips ? "" : "un", key_.mip_max_level != 0 ? "s" : "", key_.base_page << 12,
      key_.pitch << 5, GetGuestBaseSize(), key_.mip_page << 12, GetGuestMipsSize());
}

// The texture must be in the recent usage list. Place it in front now because
// after creation, the texture will likely be used immediately, and it should
// not be destroyed immediately after creation if dropping of old textures is
// performed somehow. The list is maintained by the Texture, not the
// TextureCache itself (unlike the `textures_` container).
TextureCache::Texture::Texture(TextureCache& texture_cache, const TextureKey& key, bool track_usage)
    : texture_cache_(texture_cache),
      key_(key),
      guest_layout_(key.GetGuestLayout()),
      last_usage_submission_index_(texture_cache.current_submission_index_),
      last_usage_time_(texture_cache.current_submission_time_),
      used_previous_(track_usage ? texture_cache.texture_used_last_ : nullptr),
      used_next_(nullptr),
      in_usage_list_(track_usage) {
  if (track_usage) {
    if (texture_cache.texture_used_last_) {
      texture_cache.texture_used_last_->used_next_ = this;
    } else {
      texture_cache.texture_used_first_ = this;
    }
    texture_cache.texture_used_last_ = this;
  }

  // Never try to upload data that doesn't exist.
  base_outdated_ = GetGuestLayout().base.level_data_extent_bytes != 0;
  mips_outdated_ = GetGuestLayout().mips_total_extent_bytes != 0;
}

TextureCache::Texture::~Texture() {
  {
    // A watch fired by a guest thread unlinks its range and clears the handle
    // under the global lock, so check the handles under it too, or a stale
    // range would be unlinked twice, corrupting the watch free lists.
    auto global_lock = GetTextureCache().GetSharedMemory().AcquireLock();
    if (mips_watch_handle_) {
      GetTextureCache().GetSharedMemory().UnwatchMemoryRange(global_lock, mips_watch_handle_);
    }
    if (base_watch_handle_) {
      GetTextureCache().GetSharedMemory().UnwatchMemoryRange(global_lock, base_watch_handle_);
    }
  }

  // Only remove from usage list if we were added to it (track_usage=true).
  if (in_usage_list_) {
    if (used_previous_) {
      used_previous_->used_next_ = used_next_;
    } else {
      texture_cache_.texture_used_first_ = used_next_;
    }
    if (used_next_) {
      used_next_->used_previous_ = used_previous_;
    } else {
      texture_cache_.texture_used_last_ = used_previous_;
    }
  }

  texture_cache_.UpdateTexturesTotalHostMemoryUsage(0, host_memory_usage_);
}

bool TextureCache::Texture::MakeUpToDateAndWatch(const ScopeGuard& global_lock) {
  SharedMemory& shared_memory = GetTextureCache().GetSharedMemory();
  const bool watch_base = base_outdated_;
  const bool watch_mips = mips_outdated_;
  if (watch_base &&
      !shared_memory.IsRangeValid(global_lock, GetKey().base_page << 12,
                                  rex::RoundUpPow2(GetGuestBaseSize(), UINT32_C(16)))) {
    return false;
  }
  if (watch_mips &&
      !shared_memory.IsRangeValid(global_lock, GetKey().mip_page << 12,
                                  rex::RoundUpPow2(GetGuestMipsSize(), UINT32_C(16)))) {
    return false;
  }

  if (watch_base) {
    REX_ASSERT(GetGuestBaseSize());
    base_outdated_ = false;
    base_watch_handle_ =
        shared_memory.WatchMemoryRange(global_lock, GetKey().base_page << 12, GetGuestBaseSize(),
                                       TextureCache::WatchCallback, this, nullptr, 0);
  }
  if (watch_mips) {
    REX_ASSERT(GetGuestMipsSize());
    mips_outdated_ = false;
    mips_watch_handle_ =
        shared_memory.WatchMemoryRange(global_lock, GetKey().mip_page << 12, GetGuestMipsSize(),
                                       TextureCache::WatchCallback, this, nullptr, 1);
  }
  return true;
}

void TextureCache::Texture::MarkAsUsed() {
  // Textures not in usage tracking (track_usage=false) should not be linked.
  if (!in_usage_list_) {
    return;
  }
  REX_ASSERT(last_usage_submission_index_ <= texture_cache_.current_submission_index_);
  // This is called very frequently, don't relink unless needed for caching.
  if (last_usage_submission_index_ >= texture_cache_.current_submission_index_) {
    return;
  }
  last_usage_submission_index_ = texture_cache_.current_submission_index_;
  last_usage_time_ = texture_cache_.current_submission_time_;
  if (used_next_ == nullptr) {
    // Already the most recently used.
    return;
  }
  if (used_previous_ != nullptr) {
    used_previous_->used_next_ = used_next_;
  } else {
    texture_cache_.texture_used_first_ = used_next_;
  }
  used_next_->used_previous_ = used_previous_;
  used_previous_ = texture_cache_.texture_used_last_;
  used_next_ = nullptr;
  texture_cache_.texture_used_last_->used_next_ = this;
  texture_cache_.texture_used_last_ = this;
}

void TextureCache::Texture::WatchCallback(bool is_mip) {
  if (is_mip) {
    REX_ASSERT(GetGuestMipsSize());
    mips_outdated_ = true;
    mips_watch_handle_ = nullptr;
  } else {
    REX_ASSERT(GetGuestBaseSize());
    base_outdated_ = true;
    base_watch_handle_ = nullptr;
  }
}

void TextureCache::WatchCallback(void* context, [[maybe_unused]] void* data, u64 argument,
                                 [[maybe_unused]] bool invalidated_by_gpu) {
  Texture& texture = *static_cast<Texture*>(context);
  texture.WatchCallback(argument != 0);
  texture.GetTextureCache().texture_became_outdated_.store(true, std::memory_order_release);
}

void TextureCache::DestroyAllTextures(bool from_destructor) {
  ResetTextureBindings(from_destructor);
  textures_.clear();
  REX_PROFILE_PLOT("gpu/texture_cache/textures", 0);
}

TextureCache::Texture* TextureCache::FindOrCreateTexture(TextureKey key) {
  REX_PROFILE_SCOPE("gpu");
  // Check if the texture is a scaled resolve texture.
  if (IsDrawResolutionScaled() && key.tiled && IsScaledResolveSupportedForFormat(key)) {
    xenos::GuestTextureLayout scaled_resolve_guest_layout = key.GetGuestLayout();
    if ((scaled_resolve_guest_layout.base.level_data_extent_bytes &&
         IsRangeScaledResolved(key.base_page << 12,
                               scaled_resolve_guest_layout.base.level_data_extent_bytes)) ||
        (scaled_resolve_guest_layout.mips_total_extent_bytes &&
         IsRangeScaledResolved(key.mip_page << 12,
                               scaled_resolve_guest_layout.mips_total_extent_bytes))) {
      key.scaled_resolve = 1;
    }
  }

  u32 host_width = key.GetWidth();
  u32 host_height = key.GetHeight();
  if (key.scaled_resolve) {
    host_width *= GetDrawResolutionScaleX();
    host_height *= GetDrawResolutionScaleY();
  }
  // With 3x resolution scaling, a 2D texture may become bigger than the
  // Direct3D 11 limit, and with 2x, a 3D one as well.
  // TODO(Triang3l): Skip mips on Vulkan in this case - the minimum requirement
  // there is 4096, which is below the Xenos maximum texture size of 8192.
  u32 max_host_width_height = GetMaxHostTextureWidthHeight(key.dimension);
  u32 max_host_depth_or_array_size = GetMaxHostTextureDepthOrArraySize(key.dimension);
  if (host_width > max_host_width_height || host_height > max_host_width_height ||
      key.GetDepthOrArraySize() > max_host_depth_or_array_size) {
    return nullptr;
  }

  // Try to find an existing texture.
  // TODO(Triang3l): Reuse a texture with mip_page unchanged, but base_page
  // previously 0, now not 0, to save memory - common case in streaming.
  auto found_texture_it = textures_.find(key);
  if (found_texture_it != textures_.end()) {
    return found_texture_it->second.get();
  }

  // Create the texture and add it to the map.
  Texture* texture;
  {
    std::unique_ptr<Texture> new_texture = CreateTexture(key);
    if (!new_texture) {
      key.LogAction("Failed to create");
      return nullptr;
    }
    REX_ASSERT(new_texture->GetKey() == key);
    texture = textures_.emplace(key, std::move(new_texture)).first->second.get();
  }
  REX_PROFILE_PLOT("gpu/texture_cache/textures", textures_.size());
  texture->LogAction("Created");
  return texture;
}

u32 TextureCache::GetIntegerScaleBits(const xenos::TextureFetch& fetch, u8 swizzled_signs) {
  const xenos::FormatInfo& format_word = *xenos::FormatInfo::Get(fetch.format);
  bool point_sampled = fetch.mag_filter == xenos::TextureFilter::kPoint &&
                       fetch.min_filter == xenos::TextureFilter::kPoint &&
                       (fetch.mip_filter == xenos::TextureFilter::kPoint ||
                        fetch.mip_filter == xenos::TextureFilter::kBaseMap) &&
                       fetch.aniso_filter == xenos::AnisoFilter::kDisabled;
  u32 scale_bits = point_sampled ? UINT32_C(1) << 26 : 0;

  if (!format_word.fixed) {
    return scale_bits;
  }

  if (!fetch.num_format) {
    scale_bits |= UINT32_C(1) << 24;
  }

  u32 last_stored_component = 0;
  for (u32 i = 1; i < 4; ++i) {
    if (format_word.component_bits[i]) {
      last_stored_component = i;
    }
  }

  for (u32 i = 0; i < 4; ++i) {
    u32 source_component = (fetch.swizzle >> (i * 3)) & 0b111;
    if (source_component >= xenos::REXGPU_SWIZZLE_0) {
      continue;
    }
    source_component = std::min(source_component, last_stored_component);

    xenos::TextureSign sign = xenos::TextureSign((swizzled_signs >> (i * 2)) & 0b11);

    u8 width = format_word.component_bits[source_component];
    if (!width || width > 16) {
      continue;
    }

    bool carries_width = true;
    if (sign == xenos::TextureSign::kGamma) {
      if (fetch.num_format) {
        continue;
      }
      carries_width = false;
    } else if (!fetch.num_format && sign == xenos::TextureSign::kUnsigned) {
      carries_width = point_sampled && width >= 4 && width <= 6;
    }

    u32 component_scale = u32(sign) << 4;
    if (carries_width) {
      component_scale |= u32(width - 1);
    }

    scale_bits |= component_scale << (i * 6);
  }

  return scale_bits;
}

void TextureCache::LoadTexturesData(Texture** textures, u32 n_textures) {
  REX_PROFILE_SCOPE("gpu");
  REX_ASSERT(n_textures <= 64);
  if (n_textures < 2) {
    if (!n_textures) {
      return;
    } else {
      LoadTextureData(*textures[0]);
      return;
    }
  }

  // Lockless pre-check: count how many textures appear outdated.
  // If none appear outdated, skip the lock entirely.
  u32 likely_outdated = 0;
  for (u32 i = 0; i < n_textures; ++i) {
    Texture* current = textures[i];
    if (current->base_outdated_lockless() || current->mips_outdated_lockless()) {
      ++likely_outdated;
    }
  }
  if (likely_outdated == 0) {
    // All textures appear up-to-date, skip lock acquisition
    return;
  }

  u64 index_base_outdated = 0;
  u64 index_mips_outdated = 0;
  u32 nkept = 0;
  {
    REX_PROFILE_SCOPE("TextureCache::OutdatedScanUnderLock");
    auto global_lock = GetSharedMemory().AcquireLock();
    for (u32 i = 0; i < n_textures; ++i) {
      Texture* current = textures[i];

      auto base_outdated = current->base_outdated(global_lock);
      auto mips_outdated = current->mips_outdated(global_lock);

      index_base_outdated |= static_cast<u64>(base_outdated) << i;
      index_mips_outdated |= static_cast<u64>(mips_outdated) << i;
      if (!base_outdated && !mips_outdated) {
        textures[i] = nullptr;

      } else {
        nkept++;
      }
    }
  }

  if (nkept == 0) {
    return;
  }

  for (u32 i = 0; i < n_textures; ++i) {
    Texture* p_texture = textures[i];
    if (!p_texture) {
      continue;
    }
    textures[i] = nullptr;
    Texture& texture = *p_texture;

    TextureKey texture_key = texture.GetKey();
    // Implementation may load multiple blocks at once via accesses of up to 128
    // bits (R32G32B32A32_UINT), so aligning the size to this value to make sure
    // if the texture is small (especially if it's linear), the last blocks
    // won't be cut off (hosts may return 0, 0, 0, 0 for the whole
    // R32G32B32A32_UINT access for the non-16-aligned tail even if 1...15 bytes
    // are actually provided for it).

    // Request uploading of the texture data to the shared memory.
    // This is also necessary when resolution scaling is used - the texture
    // cache relies on shared memory for invalidation of both unscaled and
    // scaled textures. Plus a texture may be unscaled partially, when only a
    // portion of its pages is invalidated, in this case we'll need the texture
    // from the shared memory to load the unscaled parts.
    // TODO(Triang3l): Load unscaled parts.
    {
      REX_PROFILE_SCOPE("TextureCache::RequestGuestRanges");
      if (index_base_outdated & (1ULL << i)) {
        if (!GetSharedMemory().RequestRange(
                texture_key.base_page << 12,
                rex::RoundUpPow2(texture.GetGuestBaseSize(), UINT32_C(16)))) {
          continue;
        }
      }
      if (index_mips_outdated & (1ULL << i)) {
        if (!GetSharedMemory().RequestRange(
                texture_key.mip_page << 12,
                rex::RoundUpPow2(texture.GetGuestMipsSize(), UINT32_C(16)))) {
          continue;
        }
      }
    }
    if (texture_key.scaled_resolve) {
      // Make sure all the scaled resolve memory is resident and accessible from
      // the shader, including any possible padding that hasn't yet been touched
      // by an actual resolve, but is still included in the texture size, so the
      // GPU won't be trying to access unmapped memory.
      if (!EnsureScaledResolveMemoryCommitted(texture_key.base_page << 12,
                                              texture.GetGuestBaseSize(), 4)) {
        continue;
      }
      if (!EnsureScaledResolveMemoryCommitted(texture_key.mip_page << 12,
                                              texture.GetGuestMipsSize(), 4)) {
        continue;
      }
    }

    // Actually load the texture data.
    if (!LoadHostTextureDataFromResidentMemory(texture, (index_base_outdated & (1ULL << i)) != 0,
                                               (index_mips_outdated & (1ULL << i)) != 0)) {
      continue;
    }

    // reque for makeuptodatandwatch
    textures[i] = &texture;
  }
  {
    auto crit = GetSharedMemory().AcquireLock();

    for (u32 i = 0; i < n_textures; ++i) {
      auto texture = textures[i];
      if (!texture) {
        continue;
      }
      // Mark the ranges as uploaded and watch them. This is needed for scaled
      // resolves as well to detect when the CPU wants to reuse the memory for a
      // regular texture or a vertex buffer, and thus the scaled resolve version
      // is not up to date anymore.
      if (!texture->MakeUpToDateAndWatch(crit)) {
        continue;
      }

      texture->LogAction("Loaded");
    }
  }
}
bool TextureCache::LoadTextureData(Texture& texture) {
  REX_PROFILE_SCOPE("gpu");
  // Lockless pre-check: if texture appears up-to-date, skip the lock.
  // This is safe because worst case is a false positive (we acquire lock
  // unnecessarily), never a false negative.
  if (!texture.base_outdated_lockless() && !texture.mips_outdated_lockless()) {
    return true;
  }

  // Check what needs to be uploaded.
  bool base_outdated, mips_outdated;
  {
    auto global_lock = GetSharedMemory().AcquireLock();
    base_outdated = texture.base_outdated(global_lock);
    mips_outdated = texture.mips_outdated(global_lock);
  }
  if (!base_outdated && !mips_outdated) {
    return true;
  }

  TextureKey texture_key = texture.GetKey();

  // Implementation may load multiple blocks at once via accesses of up to 128
  // bits (R32G32B32A32_UINT), so aligning the size to this value to make sure
  // if the texture is small (especially if it's linear), the last blocks won't
  // be cut off (hosts may return 0, 0, 0, 0 for the whole R32G32B32A32_UINT
  // access for the non-16-aligned tail even if 1...15 bytes are actually
  // provided for it).

  // Request uploading of the texture data to the shared memory.
  // This is also necessary when resolution scaling is used - the texture cache
  // relies on shared memory for invalidation of both unscaled and scaled
  // textures. Plus a texture may be unscaled partially, when only a portion of
  // its pages is invalidated, in this case we'll need the texture from the
  // shared memory to load the unscaled parts.
  // TODO(Triang3l): Load unscaled parts.
  if (base_outdated) {
    if (!GetSharedMemory().RequestRange(
            texture_key.base_page << 12,
            rex::RoundUpPow2(texture.GetGuestBaseSize(), UINT32_C(16)))) {
      return false;
    }
  }
  if (mips_outdated) {
    if (!GetSharedMemory().RequestRange(
            texture_key.mip_page << 12,
            rex::RoundUpPow2(texture.GetGuestMipsSize(), UINT32_C(16)))) {
      return false;
    }
  }
  if (texture_key.scaled_resolve) {
    // Make sure all the scaled resolve memory is resident and accessible from
    // the shader, including any possible padding that hasn't yet been touched
    // by an actual resolve, but is still included in the texture size, so the
    // GPU won't be trying to access unmapped memory.
    if (!EnsureScaledResolveMemoryCommitted(texture_key.base_page << 12, texture.GetGuestBaseSize(),
                                            4)) {
      return false;
    }
    if (!EnsureScaledResolveMemoryCommitted(texture_key.mip_page << 12, texture.GetGuestMipsSize(),
                                            4)) {
      return false;
    }
  }

  // Actually load the texture data.
  if (!LoadHostTextureDataFromResidentMemory(texture, base_outdated, mips_outdated)) {
    return false;
  }

  // Mark the ranges as uploaded and watch them. This is needed for scaled
  // resolves as well to detect when the CPU wants to reuse the memory for a
  // regular texture or a vertex buffer, and thus the scaled resolve version is
  // not up to date anymore.
  if (!texture.MakeUpToDateAndWatch(GetSharedMemory().AcquireLock())) {
    return false;
  }

  texture.LogAction("Loaded");

  return true;
}

void TextureCache::GetTextureKeyFromFetchConstant(const XenosSettings& settings,
                                                  const xenos::TextureFetch& fetch,
                                                  TextureKey& key_out, u8* swizzled_signs_out) {
  // Reset the key and the signedness.
  key_out.Invalidate();
  if (swizzled_signs_out != nullptr) {
    *swizzled_signs_out = u8(xenos::TextureSign::kUnsigned) * u8(0b01010101);
  }

  switch (fetch.type) {
    case xenos::FetchConstantType::kTexture:
      break;
    case xenos::FetchConstantType::kInvalidTexture: {
      if (settings.allow_invalid_fetch_constants.Get()) {
        break;
      }
      REXGPU_WARN_FIRST(8,
                        "Texture fetch constant ({:08X} {:08X} {:08X} {:08X} {:08X} {:08X}) "
                        "has \"invalid\" type! This is incorrect behavior, but you can try "
                        "bypassing this by launching Xenia with "
                        "--gpu_allow_invalid_fetch_constants=true.",
                        fetch.dword_0, fetch.dword_1, fetch.dword_2, fetch.dword_3, fetch.dword_4,
                        fetch.dword_5);
      return;
    }
    default:
      REXGPU_WARN_FIRST(8,
                        "Texture fetch constant ({:08X} {:08X} {:08X} {:08X} {:08X} {:08X}) "
                        "is completely invalid!",
                        fetch.dword_0, fetch.dword_1, fetch.dword_2, fetch.dword_3, fetch.dword_4,
                        fetch.dword_5);
      return;
  }

  u32 width_minus_1, height_minus_1, depth_or_array_size_minus_1;
  u32 base_page, mip_page, mip_max_level;
  xenos::GetSubresourcesFromFetchConstant(fetch, &width_minus_1, &height_minus_1,
                                          &depth_or_array_size_minus_1, &base_page, &mip_page,
                                          nullptr, &mip_max_level);
  if (base_page == 0 && mip_page == 0 && (fetch.swizzle & 0b110110110110) != 0b100100100100) {
    // No texture data at all. Any header taking every swizzle component from
    // literal 0s or 1s may still be valid. 4D530919 binds one as the dummy
    // alpha plane of Bink movies. Such examples get a texture with their
    // dimensions for LOD queries. Zero extents skip the upload and watches.
    return;
  }
  u32 pitch = fetch.pitch;
  if (fetch.dimension == xenos::DataDimension::k1D) {
    bool is_invalid_1d = false;
    // Handle wide 1D textures (> 8192 wide) by mapping them to a 2D grid.
    // The shader will convert 1D coordinates to 2D using the original width
    // from the fetch constant.
    if (width_minus_1 >= xenos::kTexture2DCubeMaxWidthHeight) {
      u32 total_width = width_minus_1 + 1;
      u32 row_width = xenos::kTexture2DCubeMaxWidthHeight;
      u32 num_rows = (total_width + row_width - 1) / row_width;
      // Cap the materialized rows - huge widths are index-space declarations
      // with little real data behind them, and the full extent may run past
      // the 512 MB physical space (making the load fail entirely). Kept in
      // sync with the shader-side row cap.
      num_rows = std::min(num_rows, xenos::kTexture1DWideMaxRows);
      width_minus_1 = row_width - 1;
      height_minus_1 = num_rows - 1;
      // Disable mipmaps for wide 1D textures. The shader's coordinate remapping
      // assumes base-level dimensions (num_rows), but at mip level N, the 2D
      // texture becomes (8192 >> N) x (num_rows >> N), which breaks the mapping
      // when num_rows >> N becomes 1 while the shader still expects multiple
      // rows. Mipmaps are rarely used with 1D lookup textures anyway.
      mip_max_level = 0;
      // The guest pitch is meaningless for a texture the guest believes is 1D
      // (the 9 bit field couldn't even express the line width).
      pitch = xenos::kTexture2DCubeMaxWidthHeight >> 5;
    }
    REX_ASSERT(!fetch.tiled);
    if (fetch.tiled) {
      REXGPU_ERROR(
          "1D texture has tiling enabled in the fetch constant, but this "
          "appears to be completely wrong - ignoring! Report the game to Xenia "
          "developers");
      is_invalid_1d = true;
    }
    REX_ASSERT(!fetch.packed_mips);
    if (fetch.packed_mips) {
      REXGPU_ERROR(
          "1D texture has packed mips enabled in the fetch constant, but this "
          "appears to be completely wrong - ignoring! Report the game to Xenia "
          "developers");
      is_invalid_1d = true;
    }
    if (is_invalid_1d) {
      return;
    }
  }

  xenos::TextureFormat format = GetBaseFormat(fetch.format);

  key_out.base_page = base_page;
  key_out.mip_page = mip_page;
  key_out.dimension = fetch.dimension;
  key_out.width_minus_1 = width_minus_1;
  key_out.height_minus_1 = height_minus_1;
  key_out.depth_or_array_size_minus_1 = depth_or_array_size_minus_1;
  key_out.pitch = pitch;
  key_out.mip_max_level = mip_max_level;
  key_out.tiled = fetch.tiled;
  key_out.packed_mips = fetch.packed_mips;
  key_out.format = format;
  key_out.endianness = fetch.endianness;

  key_out.is_valid = 1;

  if (swizzled_signs_out != nullptr) {
    *swizzled_signs_out = xenos::SwizzleSigns(fetch);
  }
}

void TextureCache::ResetTextureBindings(bool from_destructor) {
  u32 bindings_reset = 0;
  for (size_t i = 0; i < translated_texture_bindings_.size(); ++i) {
    TranslatedTextureBinding& binding = translated_texture_bindings_[i];
    if (!binding.key.is_valid) {
      continue;
    }
    binding.Reset();
    bindings_reset |= UINT32_C(1) << i;
  }
  texture_bindings_in_sync_ &= ~bindings_reset;
  if (!from_destructor && bindings_reset) {
    UpdateHostTextureBindings(bindings_reset);
  }
}

void TextureCache::UpdateTexturesTotalHostMemoryUsage(u64 add, u64 subtract) {
  textures_total_host_memory_usage_ = textures_total_host_memory_usage_ - subtract + add;
  REX_PROFILE_PLOT("gpu/texture_cache/total_host_memory_usage_mb",
                   u32((textures_total_host_memory_usage_ + ((UINT32_C(1) << 20) - 1)) >> 20));
}

bool TextureCache::IsRangeScaledResolved(u32 start_unscaled, u32 length_unscaled) {
  if (!IsDrawResolutionScaled()) {
    return false;
  }

  start_unscaled = std::min(start_unscaled, SharedMemory::kBufferSize);
  length_unscaled = std::min(length_unscaled, SharedMemory::kBufferSize - start_unscaled);
  if (!length_unscaled) {
    return false;
  }

  // Two-level check for faster rejection since resolve targets are usually
  // placed in relatively small and localized memory portions (confirmed by
  // testing - pretty much all times the deeper level was entered, the texture
  // was a resolve target).
  u32 page_first = start_unscaled >> 12;
  u32 page_last = (start_unscaled + length_unscaled - 1) >> 12;
  u32 block_first = page_first >> 5;
  u32 block_last = page_last >> 5;
  u32 l2_block_first = block_first >> 6;
  u32 l2_block_last = block_last >> 6;
  auto global_lock = GetSharedMemory().AcquireLock();
  for (u32 i = l2_block_first; i <= l2_block_last; ++i) {
    u64 l2_block = scaled_resolve_pages_l2_[i];
    if (i == l2_block_first) {
      l2_block &= ~((UINT64_C(1) << (block_first & 63)) - 1);
    }
    if (i == l2_block_last && (block_last & 63) != 63) {
      l2_block &= (UINT64_C(1) << ((block_last & 63) + 1)) - 1;
    }
    u32 block_relative_index;
    while (rex::bit_scan_forward(l2_block, &block_relative_index)) {
      l2_block &= ~(UINT64_C(1) << block_relative_index);
      u32 block_index = (i << 6) + block_relative_index;
      u32 check_bits = UINT32_MAX;
      if (block_index == block_first) {
        check_bits &= ~((UINT32_C(1) << (page_first & 31)) - 1);
      }
      if (block_index == block_last && (page_last & 31) != 31) {
        check_bits &= (UINT32_C(1) << ((page_last & 31) + 1)) - 1;
      }
      if (scaled_resolve_pages_[block_index] & check_bits) {
        return true;
      }
    }
  }
  return false;
}

void TextureCache::ScaledResolveGlobalWatchCallbackThunk(void* context, u32 address_first,
                                                         u32 address_last,
                                                         bool invalidated_by_gpu) {
  TextureCache* texture_cache = reinterpret_cast<TextureCache*>(context);
  texture_cache->ScaledResolveGlobalWatchCallback(address_first, address_last, invalidated_by_gpu);
}

void TextureCache::ScaledResolveGlobalWatchCallback(u32 address_first, u32 address_last,
                                                    bool invalidated_by_gpu) {
  REX_ASSERT(IsDrawResolutionScaled());
  if (invalidated_by_gpu) {
    // Resolves themselves do exactly the opposite of what this should do.
    return;
  }
  // Mark scaled resolve ranges as non-scaled. Textures themselves will be
  // invalidated by their shared memory watches.
  u32 page_first = address_first >> 12;
  u32 page_last = address_last >> 12;
  if (!UnmarkScaledResolvePages(page_first, page_last)) {
    return;
  }
  // The rest of any resolve the write lands in too. A texture over it would
  // otherwise still load from the scaled data, as a range counts as scaled if
  // any page of it is, and miss what the CPU wrote.
  for (auto it = scaled_resolve_extents_.begin();
       it != scaled_resolve_extents_.end() && it->first <= page_last;) {
    if (it->second < page_first) {
      ++it;
      continue;
    }
    UnmarkScaledResolvePages(it->first, it->second);
    it = scaled_resolve_extents_.erase(it);
  }
}

bool TextureCache::UnmarkScaledResolvePages(u32 resolve_page_first, u32 resolve_page_last) {
  bool unmarked = false;
  u32 resolve_block_first = resolve_page_first >> 5;
  u32 resolve_block_last = resolve_page_last >> 5;
  u32 resolve_l2_block_first = resolve_block_first >> 6;
  u32 resolve_l2_block_last = resolve_block_last >> 6;
  for (u32 i = resolve_l2_block_first; i <= resolve_l2_block_last; ++i) {
    u64 resolve_l2_block = scaled_resolve_pages_l2_[i];
    // Pre-mask to only process blocks within the write range.
    if (i == resolve_l2_block_first) {
      resolve_l2_block &= ~((UINT64_C(1) << (resolve_block_first & 63)) - 1);
    }
    if (i == resolve_l2_block_last && (resolve_block_last & 63) != 63) {
      resolve_l2_block &= (UINT64_C(1) << ((resolve_block_last & 63) + 1)) - 1;
    }
    u32 resolve_block_relative_index;
    while (rex::bit_scan_forward(resolve_l2_block, &resolve_block_relative_index)) {
      resolve_l2_block &= ~(UINT64_C(1) << resolve_block_relative_index);
      u32 resolve_block_index = (i << 6) + resolve_block_relative_index;
      u32 resolve_keep_bits = 0;
      if (resolve_block_index == resolve_block_first) {
        resolve_keep_bits |= (UINT32_C(1) << (resolve_page_first & 31)) - 1;
      }
      if (resolve_block_index == resolve_block_last && (resolve_page_last & 31) != 31) {
        resolve_keep_bits |= ~((UINT32_C(1) << ((resolve_page_last & 31) + 1)) - 1);
      }
      if (scaled_resolve_pages_[resolve_block_index] & ~resolve_keep_bits) {
        unmarked = true;
      }
      scaled_resolve_pages_[resolve_block_index] &= resolve_keep_bits;
      if (scaled_resolve_pages_[resolve_block_index] == 0) {
        scaled_resolve_pages_l2_[i] &= ~(UINT64_C(1) << resolve_block_relative_index);
      }
    }
  }
  return unmarked;
}

}  // namespace rex::gpu
