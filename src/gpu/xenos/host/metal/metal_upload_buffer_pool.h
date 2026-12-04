/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_METAL_METAL_UPLOAD_BUFFER_POOL_H_
#define XENIA_UI_METAL_METAL_UPLOAD_BUFFER_POOL_H_

#include <memory>

#include "gpu/xenos/host/graphics_upload_buffer_pool.h"
#include "gpu/xenos/host/metal/metal_api.h"

namespace rex {
namespace gpu {
namespace metal {

class MetalUploadBufferPool : public GraphicsUploadBufferPool {
 public:
  // The label must outlive the pool.
  MetalUploadBufferPool(MTL::Device* device, const char* label,
                        size_t page_size = kDefaultPageSize);

  u8* Request(u64 submission_index, size_t size, size_t alignment, MTL::Buffer*& buffer_out,
              size_t& offset_out);

 protected:
  std::unique_ptr<Page> CreatePageImplementation() override;

 private:
  struct MetalPage : public Page {
    // Takes ownership of the buffer.
    explicit MetalPage(MTL::Buffer* buffer) : buffer_(buffer), mapping_(buffer->contents()) {}
    ~MetalPage() override;
    MTL::Buffer* buffer_;
    void* mapping_;
  };

  MTL::Device* device_;
  const char* label_;
};

}  // namespace metal
}  // namespace gpu
}  // namespace rex

#endif  // XENIA_UI_METAL_METAL_UPLOAD_BUFFER_POOL_H_
