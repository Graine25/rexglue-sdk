/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include <rex/assert.h>
#include <rex/xenos/register.h>
#include "gpu/xenos/pipeline/shader/shader.h"
#include <rex/xenos/state.h>

// Modifications cross this interface as raw uint64_t (not
// SpirvShaderTranslator::Modification) to keep glslang, pulled in by
// spirv_shader_translator.h, out of backend headers that include this one.

namespace rex::gpu {

class RenderTargetCache;
class SPIRVShaderTranslator;

// Built-in geometry shader that expands a guest primitive type the host can't
// draw directly. Values are part of the pipeline storage layout, so both
// backends share this exact enum.
enum class PipelineGeometryShader : u32 {
  kNone,
  kPointList,
  kRectangleList,
  kQuadList,
  // Lines expanded to 1 guest pixel wide for resolution-scaled draws.
  kLineList,
};

// Guest shader logic shared by the D3D12 (spirv_to_dxil) and Vulkan backends:
// the SpirvShaderTranslator (built per backend via the Host seam), the
// SpirvShaderTranslator::Modification derivation and the built-in geometry
// shader key. The shader object cache stays per-backend (their SpirvShader
// subclasses differ). The host-specific tail (DXIL/VkPipeline bytecode,
// pipeline state and storage) stays in each backend behind the Host seam
// below.
class GuestSpirvShaderCache {
 public:
  // Implemented by each backend to supply the host-specific pieces the shared
  // logic needs.
  class Host {
   public:
    virtual ~Host() = default;

    // Builds a translator configured for this backend (Vulkan derives Features
    // from the device, D3D12 enables all and overrides a few). Called once for
    // the cache's main-thread translator and once per worker translator.
    virtual std::unique_ptr<SPIRVShaderTranslator> CreateTranslator() const = 0;

    // Depth float24 policy, which lives on the backend's RenderTargetCache
    // subclass (not the shared base, so it can't be read through the base ref).
    virtual bool IsDepthFloat24Rounded() const = 0;
    virtual bool depth_float24_convert_in_pixel_shader() const = 0;

    // Whether the host can clip the raw vertex shader position with clip
    // distances and clamp the depth (see
    // draw_state::IsZClippedWithClipDistances).
    virtual bool raw_clipping_supported() const = 0;
    // Whether the host has cull distances (see
    // draw_state::IsDiscardBandCulledWithCullDistances).
    virtual bool cull_distances_supported() const = 0;
  };

  GuestSpirvShaderCache(Host& host, const xenos::RegisterFile& register_file,
                        const RenderTargetCache& render_target_cache);
  ~GuestSpirvShaderCache();

  // Creates the main-thread translator. Call once after construction, on the
  // thread that will own draw-time translation. Returns false if the translator
  // could not be created.
  bool Initialize();
  void Shutdown();

  // The shared translator owned by this cache, for main-thread translation.
  SPIRVShaderTranslator& translator() const { return *translator_; }
  // A fresh translator for a worker thread (the translator is not thread safe).
  std::unique_ptr<SPIRVShaderTranslator> CreateWorkerTranslator() const;

  // SPIR-V modification derivation (returns SpirvShaderTranslator::Modification
  // values as raw uint64_t to keep glslang out of backend headers). These read
  // the register file and render target cache policy. ps_param_gen_used only
  // affects kPointListAsTriangleStrip host vertex shaders (D3D12 passes false
  // since it expands points with the built-in geometry shader instead).
  u64 GetVertexShaderModification(const Shader& shader,
                                  Shader::HostVertexShaderType host_vertex_shader_type,
                                  u32 interpolator_mask, bool ps_param_gen_used) const;
  u64 GetPixelShaderModification(const Shader& shader, u32 interpolator_mask, u32 param_gen_pos,
                                 xenos::reg::RB_DEPTHCONTROL normalized_depth_control,
                                 u32 normalized_color_mask,
                                 bool apply_polygon_offset_in_shader) const;

  // Built-in primitive-expansion geometry shader key (point/rect/quad). Derived
  // from SPIR-V modifications. Each backend builds the SPIR-V and converts it
  // to its own bytecode.
  union GeometryShaderKey {
    u32 key;
    struct {
      PipelineGeometryShader type : 3;
      u32 interpolator_count : 5;
      // Enabled count (0-6).
      u32 user_clip_plane_count : 3;
      u32 user_clip_plane_cull : 1;
      u32 has_vertex_kill_and : 1;
      u32 has_point_size : 1;
      u32 has_point_coordinates : 1;
      u32 z_clip_distances : 1;
      u32 guard_band_clip_distances : 1;
      u32 discard_band_cull_distances : 1;
    };
    GeometryShaderKey() : key(0) { REX_STATIC_ASSERT_SIZE(*this, sizeof(key)); }
    struct Hasher {
      size_t operator()(const GeometryShaderKey& hashed_key) const {
        return std::hash<u32>{}(hashed_key.key);
      }
    };
    bool operator==(const GeometryShaderKey& other) const { return key == other.key; }
    bool operator!=(const GeometryShaderKey& other) const { return !(*this == other); }
  };
  // Returns false (no geometry shader) for kNone and for the *AsTriangleStrip
  // fallback host vertex shader types. Takes SPIR-V modification values.
  static bool GetGeometryShaderKey(PipelineGeometryShader geometry_shader_type,
                                   u64 vertex_shader_modification, u64 pixel_shader_modification,
                                   GeometryShaderKey& key_out);
  // Each backend selects the host tessellation vertex/hull shaders itself. That
  // selection references the generated vulkan_spirv blobs, whose generation
  // links xenia-gpu, and this base-library component cannot depend on xenia-gpu
  // without a dependency cycle.

 private:
  Host& host_;
  const xenos::RegisterFile& register_file_;
  const RenderTargetCache& render_target_cache_;

  std::unique_ptr<SPIRVShaderTranslator> translator_;
};

}  // namespace rex::gpu
