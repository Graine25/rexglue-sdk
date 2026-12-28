/**
 * @file        gpu/xenos/host/presentation.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <cstddef>

#include "gpu/xenos/host/surface.h"
#include <rex/utility.h>

namespace rex::gpu {

class IOverlayLayer;

class IPresentationHost : public NonCopyable {
 public:
  virtual ~IPresentationHost() = default;

  virtual void RequestPaint() = 0;

  virtual void OnPresenterDetached() = 0;
};

class IPresenter : public NonCopyable {
 public:
  virtual ~IPresenter() = default;

  virtual Surface::TypeFlags GetSupportedSurfaceTypes() const = 0;

  virtual bool Attach(IPresentationHost* host, Surface* surface) = 0;

  virtual void OnSurfaceMonitorUpdate(bool old_monitor_potentially_disconnected) = 0;

  virtual void OnSurfaceResize() = 0;

  virtual void Paint(bool force) = 0;

  virtual void RequestOverlayPaint() = 0;

  virtual void AddOverlayLayer(IOverlayLayer* layer, size_t z_order) = 0;

  virtual void RemoveOverlayLayer(IOverlayLayer* layer) = 0;
};

}  // namespace rex::gpu
