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

#include <rex/xenos/register.h>
#include "gpu/xenos/pipeline/shader/shader.h"
#include "gpu/xenos/pipeline/shader/interpreter.h"

#include <rex/memory.h>
#include "gpu/xenos/xenos_settings.h"
#include <rex/guest.h>

namespace rex::gpu {

class DrawExtentEstimator {
 public:
  DrawExtentEstimator(const xenos::RegisterFile& register_file, const XenosSettings& settings,
                      IPhysicalMemory& memory)
      : register_file_(register_file),
        settings_(settings),
        memory_(memory),
        shader_interpreter_(register_file, settings, memory) {}

  // The shader must have its ucode analyzed.
  u32 EstimateVertexMaxY(const Shader& vertex_shader, bool window_offset_in_edram);
  u32 EstimateMaxY(bool try_to_estimate_vertex_max_y, const Shader& vertex_shader,
                   bool window_offset_in_edram);

 private:
  class PositionYExportSink : public ShaderInterpreter::ExportSink {
   public:
    void Export(xenos::ucode::ExportRegister export_register, const float* value,
                u32 value_mask) override;

    void Reset() {
      position_y_.reset();
      position_w_.reset();
      point_size_.reset();
      vertex_kill_.reset();
    }

    const std::optional<float>& GetPositionY() const { return position_y_; }
    const std::optional<float>& GetPositionW() const { return position_w_; }
    const std::optional<float>& GetPointSize() const { return point_size_; }
    const std::optional<u32>& vertex_kill() const { return vertex_kill_; }

   private:
    std::optional<float> position_y_;
    std::optional<float> position_w_;
    std::optional<float> point_size_;
    std::optional<u32> vertex_kill_;
  };

  const xenos::RegisterFile& register_file_;
  const XenosSettings& settings_;
  IPhysicalMemory& memory_;

  ShaderInterpreter shader_interpreter_;
};

}  // namespace rex::gpu
