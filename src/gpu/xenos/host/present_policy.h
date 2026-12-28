/**
 * @file        gpu/xenos/host/present_policy.h
 * @brief       Present timing and aspect decisions that need no GPU
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <algorithm>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string_view>

#include <rex/types.h>
#include <rex/xenos/format.h>

namespace rex::gpu {

inline constexpr std::chrono::nanoseconds kOverlayPaintInterval{16'666'667};

struct PresentSync {
  u32 sync_interval;
  bool allow_tearing;
};

constexpr PresentSync ChoosePresentSync(bool vsync, bool tearing_supported) {
  return vsync ? PresentSync{1, false} : PresentSync{0, tearing_supported};
}

constexpr bool IsVsyncImplicit(const PresentSync& sync) {
  return sync.sync_interval != 0;
}

constexpr bool IsPaintConnectionVsyncStale(bool connected_vsync, bool requested_vsync) {
  return connected_vsync != requested_vsync;
}

enum class VulkanPresentMode : u8 {
  kImmediate,
  kMailbox,
  kFifoRelaxed,
  kFifo,
};

struct VulkanPresentModeSupport {
  bool immediate;
  bool mailbox;
  bool fifo_relaxed;
};

constexpr VulkanPresentMode ChooseVulkanPresentMode(bool vsync,
                                                    const VulkanPresentModeSupport& support) {
  if (vsync) {
    if (support.mailbox) {
      return VulkanPresentMode::kMailbox;
    }
    if (support.immediate) {
      return VulkanPresentMode::kImmediate;
    }
    return VulkanPresentMode::kFifo;
  }
  if (support.immediate) {
    return VulkanPresentMode::kImmediate;
  }
  if (support.mailbox) {
    return VulkanPresentMode::kMailbox;
  }
  if (support.fifo_relaxed) {
    return VulkanPresentMode::kFifoRelaxed;
  }
  return VulkanPresentMode::kFifo;
}

inline constexpr u32 kMaxPresentAspectTerm = 0x0FFF;

inline constexpr u32 kMaxPresentAspectSkew = 16;

inline bool TryParsePresentAspect(std::string_view aspect, u32& width_out, u32& height_out) {
  const size_t colon = aspect.find(':');
  if (colon == std::string_view::npos) {
    return false;
  }
  const char* begin = aspect.data();
  const char* end = begin + aspect.size();
  u32 x = 0;
  u32 y = 0;
  const auto x_result = std::from_chars(begin, begin + colon, x);
  const auto y_result = std::from_chars(begin + colon + 1, end, y);
  if (x_result.ec != std::errc() || x_result.ptr != begin + colon || y_result.ec != std::errc() ||
      y_result.ptr != end) {
    return false;
  }
  if (x < 1 || x > kMaxPresentAspectTerm || y < 1 || y > kMaxPresentAspectTerm ||
      x > y * kMaxPresentAspectSkew || y > x * kMaxPresentAspectSkew) {
    return false;
  }
  width_out = x;
  height_out = y;
  return true;
}

struct PresentRect {
  i32 x;
  i32 y;
  u32 width;
  u32 height;
};

constexpr u32 RescaleUnsigned(u32 value, u32 new_scale, u32 old_scale) {
  return static_cast<u32>((static_cast<u64>(value) * new_scale + (old_scale >> 1)) / old_scale);
}

constexpr i32 RescaleSigned(i32 value, u32 new_scale, u32 old_scale) {
  return static_cast<i32>((static_cast<i64>(value) * new_scale +
                           static_cast<i64>(old_scale >> 1) * (value < 0 ? -1 : 1)) /
                          old_scale);
}

constexpr PresentRect ComputePresentRect(u32 surface_width, u32 surface_height, u32 aspect_x,
                                         u32 aspect_y, u32 safe_area_x, u32 safe_area_y,
                                         bool allow_overscan_cutoff, bool letterbox) {
  PresentRect rect{};
  if (static_cast<u64>(surface_width) * aspect_y > static_cast<u64>(surface_height) * aspect_x) {
    u32 safe_area = 100;
    if (allow_overscan_cutoff && safe_area_y > 0 && safe_area_y < 100) {
      safe_area = safe_area_y;
    }
    rect.height = RescaleUnsigned(surface_width, aspect_y, aspect_x);
    bool bars = false;
    if (rect.height * safe_area > surface_height * 100) {
      rect.height = RescaleUnsigned(surface_height, 100, safe_area);
      bars = true;
    }
    if (bars && letterbox) {
      rect.width = RescaleUnsigned(surface_height * 100, aspect_x, aspect_y * safe_area);
      rect.x = (static_cast<i32>(surface_width) - static_cast<i32>(rect.width)) / 2;
    } else {
      rect.width = surface_width;
    }
    rect.y = (static_cast<i32>(surface_height) - static_cast<i32>(rect.height)) / 2;
  } else {
    u32 safe_area = 100;
    if (allow_overscan_cutoff && safe_area_x > 0 && safe_area_x < 100) {
      safe_area = safe_area_x;
    }
    rect.width = RescaleUnsigned(surface_height, aspect_x, aspect_y);
    bool bars = false;
    if (rect.width * safe_area > surface_width * 100) {
      rect.width = RescaleUnsigned(surface_width, 100, safe_area);
      bars = true;
    }
    if (bars && letterbox) {
      rect.height = RescaleUnsigned(surface_width * 100, aspect_y, aspect_x * safe_area);
      rect.y = (static_cast<i32>(surface_height) - static_cast<i32>(rect.height)) / 2;
    } else {
      rect.height = surface_height;
    }
    rect.x = (static_cast<i32>(surface_width) - static_cast<i32>(rect.width)) / 2;
  }
  return rect;
}

struct SwapTexture {
  u32 width;
  u32 height;
  u32 scaled_width;
  u32 scaled_height;
  xenos::TextureFormat format;
};

struct GuestOutputFrame {
  u32 width;
  u32 height;
  u32 display_width;
  u32 display_height;
  bool source_scaled;
  bool pwl_gamma_ramp;
};

inline GuestOutputFrame GetGuestOutputFrame(u32 packet_width, u32 packet_height,
                                            const SwapTexture& source, u32 video_mode_width,
                                            u32 video_mode_height,
                                            std::string_view present_aspect) {
  auto get_size = [](u32 packet, u32 unscaled, u32 scaled) -> u32 {
    u32 active = 0;
    if (scaled) {
      active = packet ? packet : unscaled;
      if (!active) {
        active = scaled;
      } else if (unscaled) {
        active = static_cast<u32>(std::clamp<u64>(
            RescaleUnsigned(std::min(active, unscaled), scaled, unscaled), 1, scaled));
      } else {
        active = std::min(active, scaled);
      }
    }
    if (active) {
      return active;
    }
    return scaled ? scaled : (packet ? packet : unscaled);
  };
  GuestOutputFrame frame{};
  frame.width = get_size(packet_width, source.width, source.scaled_width);
  frame.height = get_size(packet_height, source.height, source.scaled_height);
  frame.display_width = std::max(u32{1}, video_mode_width);
  frame.display_height = std::max(u32{1}, video_mode_height);
  TryParsePresentAspect(present_aspect, frame.display_width, frame.display_height);
  frame.source_scaled =
      source.width && source.height &&
      (source.scaled_width != source.width || source.scaled_height != source.height);
  frame.pwl_gamma_ramp = source.format == xenos::TextureFormat::k_2_10_10_10 ||
                         source.format == xenos::TextureFormat::k_2_10_10_10_AS_16_16_16_16;
  return frame;
}

constexpr std::chrono::nanoseconds GetOverlayPaintDelay(
    std::chrono::steady_clock::time_point now, std::chrono::steady_clock::time_point last_paint) {
  const auto elapsed = now - last_paint;
  return elapsed >= kOverlayPaintInterval ? std::chrono::nanoseconds{0}
                                          : std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                kOverlayPaintInterval - elapsed);
}

class OverlayPaintPacer {
 public:
  explicit OverlayPaintPacer(std::chrono::nanoseconds interval = kOverlayPaintInterval)
      : interval_(interval) {}

  void SignalGuestOutput() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      guest_output_pending_ = true;
    }
    condition_.notify_all();
  }

  bool Wait(std::chrono::steady_clock::time_point last_paint, bool force) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (!force && !guest_output_pending_) {
      const auto elapsed = std::chrono::steady_clock::now() - last_paint;
      if (elapsed < interval_) {
        condition_.wait_for(lock, interval_ - elapsed, [this] { return guest_output_pending_; });
      }
    }
    const bool pending = guest_output_pending_;
    guest_output_pending_ = false;
    return pending;
  }

 private:
  std::chrono::nanoseconds interval_;
  std::mutex mutex_;
  std::condition_variable condition_;
  bool guest_output_pending_ = false;
};

}  // namespace rex::gpu
