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

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <climits>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include <rex/assert.h>
#include <rex/math.h>
#include <rex/platform.h>
#include <rex/types.h>
#include "gpu/xenos/host/overlay.h"
#include "gpu/xenos/host/presentation.h"
#include "gpu/xenos/host/surface.h"
#include <rex/utility.h>

#include "gpu/xenos/host/present_policy.h"

#if REX_PLATFORM_WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <dxgi.h>
#include <windows.h>

#include <wrl/client.h>
#endif

#include "gpu/xenos/xenos_export.h"

namespace rex {
namespace gpu {

class Presenter;
class XenosGraphicsDriverBase;

class REX_GPU_XENOS_API Presenter : public gpu::IPresenter {
 public:
  using HostGPULossCallback =
      rex::MoveOnlyFunction<void(bool is_responsible, bool statically_from_ui_thread)>;
  static void FatalErrorHostGPULossCallback(bool is_responsible, bool statically_from_ui_thread);

  class GuestOutputRefreshContext : public rex::NonCopyable {
   public:
    virtual ~GuestOutputRefreshContext() = default;

    void SetIs8bpc(bool is_8bpc) { is_8bpc_out_ref_ = is_8bpc; }

   protected:
    GuestOutputRefreshContext(bool& is_8bpc_out_ref) : is_8bpc_out_ref_(is_8bpc_out_ref) {
      is_8bpc_out_ref = false;
    }

   private:
    bool& is_8bpc_out_ref_;
  };

  class GuestOutputPaintConfig {
   public:
    bool GetAllowOverscanCutoff() const { return allow_overscan_cutoff_; }
    void SetAllowOverscanCutoff(bool new_allow_overscan_cutoff) {
      allow_overscan_cutoff_ = new_allow_overscan_cutoff;
    }

    bool GetDither() const { return dither_; }
    void SetDither(bool new_dither) { dither_ = new_dither; }

   private:
    bool allow_overscan_cutoff_ = false;
    bool dither_ = false;
  };

  virtual ~Presenter();

  bool Attach(gpu::IPresentationHost* host, gpu::Surface* surface) override {
    SetWindowSurfaceFromUIThread(host, surface);
    return surface_ != nullptr;
  }
  void OnSurfaceMonitorUpdate(bool old_monitor_potentially_disconnected) override {
    OnSurfaceMonitorUpdateFromUIThread(old_monitor_potentially_disconnected);
  }
  void OnSurfaceResize() override { OnSurfaceResizeFromUIThread(); }
  void Paint(bool force) override { PaintFromUIThread(force); }

  bool RefreshGuestOutput(
      u32 frontbuffer_width, u32 frontbuffer_height, u32 display_aspect_ratio_x,
      u32 display_aspect_ratio_y,
      rex::MoveOnlyFunction<bool(GuestOutputRefreshContext& context)> refresher);

  void AddOverlayLayer(gpu::IOverlayLayer* layer, size_t z_order) override;
  void RemoveOverlayLayer(gpu::IOverlayLayer* layer) override;

  void RequestOverlayPaint() override;

 protected:
  void SetWindowSurfaceFromUIThread(gpu::IPresentationHost* new_host, gpu::Surface* new_surface);
  void OnSurfaceMonitorUpdateFromUIThread(bool old_monitor_potentially_disconnected);
  void OnSurfaceResizeFromUIThread();

  void PaintFromUIThread(bool force_paint = false);

  enum class PaintResult : u8 {
    kPresented,
    kPresentedSuboptimal,
    kNotPresented,
    kNotPresentedConnectionOutdated,
    kGPULostExternally,
    kGPULostResponsible,
  };

  enum class SurfacePaintConnectResult : u8 {
    kSuccessUnchanged,
    kSuccess,
    kFailure,
    kFailureSurfaceUnusable,
  };

  static constexpr u32 kGuestOutputMailboxSize = 3;

  struct GuestOutputProperties {
    u32 frontbuffer_width;
    u32 frontbuffer_height;
    u32 display_aspect_ratio_x;
    u32 display_aspect_ratio_y;
    bool is_8bpc;

    GuestOutputProperties() { SetToInactive(); }

    bool IsActive() const {
      return frontbuffer_width && frontbuffer_height && display_aspect_ratio_x &&
             display_aspect_ratio_y;
    }

    void SetToInactive() {
      frontbuffer_width = 0;
      frontbuffer_height = 0;
      display_aspect_ratio_x = 0;
      display_aspect_ratio_y = 0;
      is_8bpc = false;
    }
  };

  enum class GuestOutputPaintEffect : u8 {
    kBilinear,
    kBilinearDither,

    kCount,
  };

  struct GuestOutputPaintFlow {
    static constexpr size_t kMaxClearRectangles = 4;

    struct ClearRectangle {
      u32 x;
      u32 y;
      u32 width;
      u32 height;
    };

    GuestOutputProperties properties;

    bool has_effect;
    GuestOutputPaintEffect effect;
    std::pair<u32, u32> effect_output_size;

    i32 output_x;
    i32 output_y;

    size_t letterbox_clear_rectangle_count;
    std::array<ClearRectangle, kMaxClearRectangles> letterbox_clear_rectangles;
  };

  struct BilinearConstants {
    i32 output_offset[2];
    f32 output_size_inv[2];

    void Initialize(const GuestOutputPaintFlow& flow) {
      output_offset[0] = flow.output_x;
      output_offset[1] = flow.output_y;
      const std::pair<u32, u32>& output_size = flow.effect_output_size;
      output_size_inv[0] = 1.0f / static_cast<f32>(output_size.first);
      output_size_inv[1] = 1.0f / static_cast<f32>(output_size.second);
    }
  };

  explicit Presenter(HostGPULossCallback host_gpu_loss_callback,
                     const XenosGraphicsDriverBase& driver)
      : host_gpu_loss_callback_(std::move(host_gpu_loss_callback)), driver_(driver) {}

  bool InitializeCommonSurfaceIndependent();

  virtual SurfacePaintConnectResult ConnectOrReconnectPaintingToSurfaceFromUIThread(
      gpu::Surface& new_surface, u32 new_surface_width, u32 new_surface_height, bool was_paintable,
      bool& is_vsync_implicit_out) = 0;
  virtual void DriverDisconnectPaintingFromSurface() = 0;

  [[nodiscard]] std::unique_lock<std::mutex> ConsumeGuestOutput(
      u32& mailbox_index_or_max_if_inactive_out, GuestOutputProperties* properties_out,
      GuestOutputPaintConfig* paint_config_out);
  GuestOutputPaintFlow GetGuestOutputPaintFlow(const GuestOutputProperties& properties,
                                               u32 host_rt_width, u32 host_rt_height,
                                               u32 max_rt_width, u32 max_rt_height,
                                               const GuestOutputPaintConfig& config) const;
  virtual bool DriverRefreshGuestOutput(
      u32 mailbox_index, u32 frontbuffer_width, u32 frontbuffer_height,
      rex::MoveOnlyFunction<bool(GuestOutputRefreshContext& context)> refresher,
      bool& is_8bpc_out_ref) = 0;

  virtual PaintResult DriverPaintAndPresent(bool execute_ui_drawers) = 0;

  void ExecuteOverlayLayersFromUIThread(gpu::OverlayDrawContext& ui_draw_context);

  bool GetPaintConnectionVsync() const { return surface_paint_connection_vsync_; }

 private:
  enum class PaintMode : u8 {
    kNone,
    kUIThreadOnRequest,
    kGuestOutputThreadImmediately,
  };

  enum class SurfacePaintConnectionState : u8 {
    kUnconnectedRetryAtStateChange,
    kUnconnectedSurfaceReportedUnusable,
    kConnectedPaintable,
    kConnectedOutdated,
  };

  static constexpr bool IsConnectedSurfacePaintConnectionState(
      SurfacePaintConnectionState connection_state) {
    return connection_state == SurfacePaintConnectionState::kConnectedPaintable ||
           connection_state == SurfacePaintConnectionState::kConnectedOutdated;
  }

  struct OverlayLayerReference {
    gpu::IOverlayLayer* layer;
    u64 last_draw;

    explicit OverlayLayerReference(gpu::IOverlayLayer* layer, u64 last_draw = UINT64_MAX)
        : layer(layer), last_draw(last_draw) {}
  };

  void SetPaintModeFromUIThread(PaintMode new_mode);
  PaintMode GetDesiredPaintModeFromUIThread(bool is_paintable) const;

  void UpdateSurfacePaintConnectionFromUIThread(bool* repaint_needed_out,
                                                bool update_paint_mode_to_desired);

  void DisconnectPaintingFromSurfaceFromUIThread(SurfacePaintConnectionState new_state);

  bool RequestPaintOrConnectionRecoveryViaWindow(bool force_ui_thread_paint_tick);

  void UpdateSurfaceMonitorFromUIThread(bool old_monitor_potentially_disconnected);

  bool IsSurfaceOnMonitorFromUIThread() const;

  PaintResult PaintAndPresent(bool execute_ui_drawers);

  void HandleUIDrawersChangeFromUIThread(bool drawers_were_empty);

  bool IsUITickNeededFromUIThread() const {
    return !overlay_layers_.empty() && paint_mode_ != PaintMode::kNone &&
           !surface_paint_connection_has_implicit_vsync_;
  }
  void UpdateUITicksNeededFromUIThread();
  void WaitForUITickFromUIThread();
  void ForceUIThreadPaintTick();

  HostGPULossCallback host_gpu_loss_callback_;

  const XenosGraphicsDriverBase& driver_;

  gpu::IPresentationHost* host_ = nullptr;

  gpu::Surface* surface_ = nullptr;

  std::mutex paint_mode_mutex_;
  PaintMode paint_mode_ = PaintMode::kNone;

  SurfacePaintConnectionState surface_paint_connection_state_ =
      SurfacePaintConnectionState::kUnconnectedRetryAtStateChange;
  bool surface_paint_connection_was_optimal_at_successful_paint_ = false;

  bool surface_paint_connection_has_implicit_vsync_ = false;
  u32 surface_width_in_paint_connection_ = 0;
  u32 surface_height_in_paint_connection_ = 0;

  std::atomic<bool> ui_thread_paint_requested_{false};

  OverlayPaintPacer overlay_paint_pacer_;

  bool surface_paint_connection_vsync_ = true;

  std::chrono::steady_clock::time_point last_ui_thread_paint_start_;

  std::mutex guest_output_paint_config_mutex_;
  GuestOutputPaintConfig guest_output_paint_config_;

  static_assert(kGuestOutputMailboxSize == 3);
  std::atomic<u32> guest_output_mailbox_acquired_and_ready_{0};
  u32 guest_output_mailbox_writable_ = 1;
  std::mutex guest_output_mailbox_consumer_mutex_;

  std::array<GuestOutputProperties, kGuestOutputMailboxSize> guest_output_properties_;
  bool guest_output_active_last_refresh_ = false;

  std::multimap<size_t, OverlayLayerReference> overlay_layers_;

  size_t ui_draw_current_ = 0;
  size_t ui_draw_current_z_order_;
  std::multimap<size_t, OverlayLayerReference>::iterator ui_draw_next_iterator_;
  bool is_executing_ui_drawers_ = false;

  bool is_in_ui_thread_paint_ = false;
  bool request_guest_output_paint_after_current_ui_thread_paint_;
  bool request_ui_paint_after_current_ui_thread_paint_;

#if REX_PLATFORM_WIN32
  static Microsoft::WRL::ComPtr<IDXGIOutput> GetDXGIOutputForMonitor(IDXGIFactory1* factory,
                                                                     HMONITOR monitor);
  bool IsDXGIUITickWaitable(
      [[maybe_unused]] const std::unique_lock<std::mutex>& dxgi_ui_tick_lock) {
    return dxgi_ui_ticks_needed_ && !dxgi_ui_tick_thread_shutdown_ && dxgi_ui_tick_output_;
  }
  void DXGIUITickThread();

  HMONITOR surface_win32_monitor_ = nullptr;

  Microsoft::WRL::ComPtr<IDXGIFactory1> dxgi_ui_tick_factory_;

  u64 dxgi_ui_tick_last_draw_ = 0;

  std::mutex dxgi_ui_tick_mutex_;
  u64 dxgi_ui_tick_last_vblank_ = 1;
  Microsoft::WRL::ComPtr<IDXGIOutput> dxgi_ui_tick_output_;
  bool dxgi_ui_ticks_needed_ = false;
  bool dxgi_ui_tick_thread_shutdown_ = false;
  bool dxgi_ui_tick_force_requested_ = false;

  std::condition_variable dxgi_ui_tick_control_condition_;
  std::condition_variable dxgi_ui_tick_signal_condition_;

  std::jthread dxgi_ui_tick_thread_;
#endif
};

}  // namespace gpu
}  // namespace rex
