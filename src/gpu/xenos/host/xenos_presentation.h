/**
 * @file        gpu/xenos/host/xenos_presentation.h
 * @brief       Presents a Xenos driver into a UISystem window
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <memory>

#include "gpu/xenos/xenos_export.h"
#include <rex/platform/native_window.h>
#include "gpu/xenos/host/graphics_provider.h"
#include "gpu/xenos/host/imgui_overlay.h"
#include "gpu/xenos/host/presentation.h"
#include "gpu/xenos/host/presenter.h"
#include "gpu/xenos/host/surface.h"

struct ImDrawData;

namespace rex::gpu {

class XenosGraphicsDriverBase;

class REX_GPU_XENOS_API XenosPresentation final : public IPresentationHost, public IOverlayLayer {
 public:
  static std::unique_ptr<XenosPresentation> Create(const NativeWindow& window,
                                                   GraphicsProvider& provider,
                                                   const XenosGraphicsDriverBase& driver,
                                                   Presenter::HostGPULossCallback loss_callback);
  ~XenosPresentation() override;

  Presenter* GetPresenter() const { return presenter_.get(); }

  void Resize(u32 width, u32 height);

  bool ConnectToWindow();

  void SetWindow(const NativeWindow& window);

  void SetOverlays(ImDrawData& draw_data);

  void Present();

  void RequestPaint() override {}
  void OnPresenterDetached() override {}
  void Draw(OverlayDrawContext& context) override;

 private:
  XenosPresentation(const NativeWindow& window);

  NativeSurface surface_;
  std::unique_ptr<Presenter> presenter_;
  std::unique_ptr<OverlayDrawer> drawer_;
  std::unique_ptr<ImGuiOverlay> overlay_;
  ImDrawData* draw_data_ = nullptr;
  bool attached_ = false;
};

}  // namespace rex::gpu
