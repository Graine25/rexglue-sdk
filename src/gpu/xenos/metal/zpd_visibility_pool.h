/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_METAL_METAL_ZPD_VISIBILITY_POOL_H_
#define XENIA_GPU_METAL_METAL_ZPD_VISIBILITY_POOL_H_

#include <cstddef>
#include <cstdint>
#include <vector>

namespace MTL {
class Buffer;
class Device;
}  // namespace MTL

namespace rex::gpu::metal {

// Small virtual query pool over one Metal visibility result buffer. Each
// acquired slot maps to one 8-byte visibility-buffer offset and one physical
// ZPD query segment, never to a guest ZPD address.
class MetalZPDVisibilityPool {
 public:
  MetalZPDVisibilityPool() = default;
  MetalZPDVisibilityPool(const MetalZPDVisibilityPool&) = delete;
  MetalZPDVisibilityPool& operator=(const MetalZPDVisibilityPool&) = delete;
  ~MetalZPDVisibilityPool() { Shutdown(); }

  bool EnsureInitialized(MTL::Device* device, u32 requested_capacity);
  void Shutdown();

  bool is_initialized() const {
    return visibility_buffer_ != nullptr && visibility_mapping_ != nullptr && capacity_ != 0;
  }

  u32 capacity() const { return capacity_; }

  MTL::Buffer* visibility_buffer() const { return visibility_buffer_; }

  bool has_free_indices() const { return !free_indices_.empty(); }

  bool Acquire(u32& index, u32& generation, size_t& offset);
  void Release(u32 index, u32 generation);
  bool IsGenerationCurrent(u32 index, u32 generation) const;

  // Read the 64-bit sample count from the shared buffer at the given index.
  // The command buffer containing this slot's work must have completed before
  // calling this.
  u64 Read(u32 index) const;

 private:
  MTL::Buffer* visibility_buffer_ = nullptr;
  u64* visibility_mapping_ = nullptr;
  u32 capacity_ = 0;

  std::vector<u32> free_indices_;

  // Bumped on release so stale readbacks from a recycled slot get dropped.
  std::vector<u32> generations_;
};

}  // namespace rex::gpu::metal

#endif  // XENIA_GPU_METAL_METAL_ZPD_VISIBILITY_POOL_H_
