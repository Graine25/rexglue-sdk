/**
 * @file        gpu/xenos/host/overlay.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <memory>
#include <optional>
#include <span>

#include <rex/result.h>
#include <rex/types.h>
#include <rex/utility.h>

namespace rex::gpu {

class IPresenter;

enum class OverlayTextureFilter : u8 {
  kNearest,
  kLinear,
};

enum class OverlayPrimitive : u8 {
  kLines,
  kTriangles,
};

class OverlayTexture : public NonCopyable {
 public:
  virtual ~OverlayTexture() = default;

  u32 GetWidth() const { return width_; }

  u32 GetHeight() const { return height_; }

 protected:
  OverlayTexture(u32 width, u32 height) : width_(width), height_(height) {}

 private:
  u32 width_;
  u32 height_;
};

struct OverlayRect {
  f32 left = 0.0f;
  f32 top = 0.0f;
  f32 right = 0.0f;
  f32 bottom = 0.0f;
};

struct OverlayVertex {
  f32 x = 0.0f;
  f32 y = 0.0f;
  f32 u = 0.0f;
  f32 v = 0.0f;
  u32 color = 0;
};

struct OverlayBatch {
  std::span<const OverlayVertex> vertices;
  std::span<const u16> indices;
};

struct OverlayDraw {
  OverlayPrimitive primitive = OverlayPrimitive::kTriangles;
  u32 count = 0;
  u32 index_offset = 0;
  i32 base_vertex = 0;
  OverlayTexture* texture = nullptr;
  std::optional<OverlayRect> scissor;
};

class OverlayDrawContext : public NonCopyable {
 public:
  virtual ~OverlayDrawContext() = default;

  u32 GetRenderTargetWidth() const { return render_target_width_; }

  u32 GetRenderTargetHeight() const { return render_target_height_; }

  IPresenter* GetPresenter() const { return presenter_; }

 protected:
  OverlayDrawContext(IPresenter* presenter, u32 render_target_width, u32 render_target_height)
      : presenter_(presenter),
        render_target_width_(render_target_width),
        render_target_height_(render_target_height) {}

 private:
  IPresenter* presenter_;
  u32 render_target_width_;
  u32 render_target_height_;
};

class IOverlayDrawer : public NonCopyable {
 public:
  virtual ~IOverlayDrawer() = default;

  [[nodiscard]] virtual Result<std::unique_ptr<OverlayTexture>> CreateTexture(
      u32 width, u32 height, OverlayTextureFilter filter, bool repeat,
      std::span<const u8> rgba8) = 0;

  virtual void Begin(OverlayDrawContext& context, f32 width, f32 height) = 0;

  virtual void BeginBatch(const OverlayBatch& batch) = 0;

  virtual void Draw(const OverlayDraw& draw) = 0;

  virtual void EndBatch() = 0;
  virtual void End() = 0;
};

class IOverlayLayer : public NonCopyable {
 public:
  virtual ~IOverlayLayer() = default;

  virtual void Draw(OverlayDrawContext& context) = 0;
};

}  // namespace rex::gpu
