/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2021 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#pragma once

#include <atomic>
#include <cstdint>

#include <rex/assert.h>
#include <rex/types.h>
#include <rex/bit.h>
#include <rex/platform/native_window.h>
#include <rex/utility.h>

namespace rex {
namespace gpu {

class Surface : public rex::NonCopyable {
 public:
  enum TypeIndex : u8 {
    kTypeIndexWaylandSurface,
    kTypeIndexXCBWindow,
    kTypeIndexWin32HWND,
    kTypeIndexCAMetalLayer,
    kTypeIndexAndroidNativeWindow,
  };
  using TypeFlags = u32;
  enum : u8 {
    kTypeFlagWaylandSurface = static_cast<TypeFlags>(1) << kTypeIndexWaylandSurface,
    kTypeFlagXCBWindow = static_cast<TypeFlags>(1) << kTypeIndexXCBWindow,
    kTypeFlagWin32HWND = static_cast<TypeFlags>(1) << kTypeIndexWin32HWND,
    kTypeFlagCAMetalLayer = static_cast<TypeFlags>(1) << kTypeIndexCAMetalLayer,
    kTypeFlagAndroidNativeWindow = static_cast<TypeFlags>(1) << kTypeIndexAndroidNativeWindow,
  };

  virtual ~Surface() = default;

  virtual TypeIndex GetType() const = 0;

  bool GetSize(u32& width_out, u32& height_out) {
    u32 width, height;
    if (!ReadSize(width, height) || !width || !height) {
      width_out = 0;
      height_out = 0;
      return false;
    }
    width_out = width;
    height_out = height;
    return true;
  }

 protected:
  Surface() = default;

  virtual bool ReadSize(u32& width_out, u32& height_out) const = 0;
};

class NativeSurface final : public Surface {
 public:
  explicit NativeSurface(const NativeWindow& window);

  TypeIndex GetType() const override;

  void SetSize(u32 width, u32 height) {
    size_.store((static_cast<u64>(width) << 32) | height, std::memory_order_release);
  }

  void* GetHWND() const { return window_.window; }

  void* GetHINSTANCE() const;

  void* GetLayer() const { return window_.layer; }

  void* GetDisplay() const { return window_.display; }

  u32 GetWindowID() const {
    return static_cast<u32>(reinterpret_cast<std::uintptr_t>(window_.window));
  }

  const NativeWindow& GetWindow() const { return window_; }

  void SetWindow(const NativeWindow& window) { window_ = window; }

 protected:
  bool ReadSize(u32& width_out, u32& height_out) const override {
    const u64 size = size_.load(std::memory_order_acquire);
    width_out = static_cast<u32>(size >> 32);
    height_out = static_cast<u32>(size);
    return true;
  }

 private:
  NativeWindow window_;
  std::atomic<u64> size_{0};
};

}  // namespace gpu
}  // namespace rex
