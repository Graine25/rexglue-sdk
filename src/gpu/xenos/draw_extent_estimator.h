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

#include <cstdint>
#include <optional>
#include <vector>

#include "xenos/shader/interpreter.h"
#include "xenos/shader/shader.h"
#include "gpu/xenos/xenos_settings.h"
#include <rex/xenos/register.h>
#include <rex/memory.h>
#include <rex/guest.h>

namespace rex::gpu {

class SharedMemory;

class DrawExtentEstimator {
 public:
  struct PixelRectangle {
    u32 x;
    u32 y;
    u32 width;
    u32 height;
  };

  DrawExtentEstimator(const xenos::RegisterFile& register_file, const XenosSettings& settings,
                      IPhysicalMemory& memory)
      : register_file_(register_file),
        settings_(settings),
        physical_memory_(memory),
        shader_interpreter_(register_file, memory) {}

  u32 EstimateVertexMaxY(const Shader& vertex_shader);

  u32 EstimateMaxY(bool try_to_estimate_vertex_max_y, const Shader& vertex_shader);

  std::optional<PixelRectangle> EstimateCoveredRectangle(const Shader& vertex_shader,
                                                         bool resolution_scaled,
                                                         const SharedMemory& shared_memory);

 private:
  class PositionExportSink : public ShaderInterpreter::ExportSink {
   public:
    void Export(xenos::ucode::ExportRegister export_register, const f32* value,
                u32 value_mask) override;

    void Reset() {
      for (std::optional<f32>& component : position_) {
        component.reset();
      }
      point_size_.reset();
      vertex_kill_.reset();
    }

    const std::optional<f32>& GetPositionX() const { return position_[0]; }
    const std::optional<f32>& GetPositionY() const { return position_[1]; }
    const std::optional<f32>& GetPositionZ() const { return position_[2]; }
    const std::optional<f32>& GetPositionW() const { return position_[3]; }
    const std::optional<f32>& GetPointSize() const { return point_size_; }
    const std::optional<u32>& GetVertexKill() const { return vertex_kill_; }

   private:
    std::optional<f32> position_[4];
    std::optional<f32> point_size_;
    std::optional<u32> vertex_kill_;
  };

  const xenos::RegisterFile& register_file_;
  const XenosSettings& settings_;
  IPhysicalMemory& physical_memory_;

  ShaderInterpreter shader_interpreter_;

  std::vector<u64> executed_index_bits_;
  std::vector<u32> executed_indices_;
};

}  // namespace rex::gpu
