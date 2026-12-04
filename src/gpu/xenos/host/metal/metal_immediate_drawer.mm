/**
 * @file        gpu/xenos/host/metal/metal_immediate_drawer.mm
 * @brief       Draws the overlays into the presenter's render pass
 *
 * @copyright   Copyright (c) 2026 Rien Gupta <rgupta9@scu.edu>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include "gpu/xenos/host/metal/metal_immediate_drawer.h"

#include <cstddef>
#include <format>
#include <memory>

#include <rex/assert.h>
#include <rex/logging/log_category.h>

#include "gpu/xenos/host/metal/metal_host_shader.h"
#include "gpu/xenos/host/metal/metal_presenter.h"
#include "gpu/xenos/host/shaders/bytecode/metal/immediate_ps.h"
#include "gpu/xenos/host/shaders/bytecode/metal/immediate_vs.h"

namespace rex::gpu::metal {

namespace {

constexpr NSUInteger kCoordinateSpaceBufferIndex = 0;
constexpr NSUInteger kVertexBufferIndex = 1;

}  // namespace

std::unique_ptr<MetalImmediateDrawer> MetalImmediateDrawer::Create(const MetalProvider& provider) {
  auto drawer = std::make_unique<MetalImmediateDrawer>(Key{}, provider);
  if (!drawer->Initialize()) {
    return nullptr;
  }
  return drawer;
}

bool MetalImmediateDrawer::Initialize() {
  id<MTLDevice> device = (__bridge id<MTLDevice>)provider_.GetDevice();
  @autoreleasepool {
    id<MTLFunction> vertex_function = LoadHostShader(device, immediate_vs_metallib,
                                                     sizeof(immediate_vs_metallib), "immediate_vs");
    id<MTLFunction> fragment_function = LoadHostShader(
        device, immediate_ps_metallib, sizeof(immediate_ps_metallib), "immediate_ps");
    if (!vertex_function || !fragment_function) {
      return false;
    }

    // OverlayVertex is {f32 x, y, u, v; u32 color} with red in the low byte, so the color unpacks
    // through the vertex format.
    MTLVertexDescriptor* vertex_desc = [[MTLVertexDescriptor alloc] init];
    vertex_desc.attributes[0].format = MTLVertexFormatFloat2;
    vertex_desc.attributes[0].offset = offsetof(OverlayVertex, x);
    vertex_desc.attributes[0].bufferIndex = kVertexBufferIndex;
    vertex_desc.attributes[1].format = MTLVertexFormatFloat2;
    vertex_desc.attributes[1].offset = offsetof(OverlayVertex, u);
    vertex_desc.attributes[1].bufferIndex = kVertexBufferIndex;
    vertex_desc.attributes[2].format = MTLVertexFormatUChar4Normalized;
    vertex_desc.attributes[2].offset = offsetof(OverlayVertex, color);
    vertex_desc.attributes[2].bufferIndex = kVertexBufferIndex;
    vertex_desc.layouts[kVertexBufferIndex].stride = sizeof(OverlayVertex);

    MTLRenderPipelineDescriptor* pipeline_desc = [[MTLRenderPipelineDescriptor alloc] init];
    pipeline_desc.label = @"Overlay";
    pipeline_desc.vertexFunction = vertex_function;
    pipeline_desc.fragmentFunction = fragment_function;
    pipeline_desc.vertexDescriptor = vertex_desc;
    MTLRenderPipelineColorAttachmentDescriptor* color = pipeline_desc.colorAttachments[0];
    color.pixelFormat = MetalPresenter::kDrawableFormat;
    // Straight alpha, as ImGui emits.
    color.blendingEnabled = YES;
    color.sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
    color.destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    color.sourceAlphaBlendFactor = MTLBlendFactorOne;
    color.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    NSError* error = nil;
    pipeline_ = [device newRenderPipelineStateWithDescriptor:pipeline_desc error:&error];
    if (!pipeline_) {
      REXGPU_ERROR("MetalImmediateDrawer: Failed to create the overlay pipeline: {}",
                   error ? [error.localizedDescription UTF8String] : "unknown error");
      return false;
    }

    for (u32 linear = 0; linear < 2; ++linear) {
      for (u32 repeat = 0; repeat < 2; ++repeat) {
        MTLSamplerDescriptor* sampler_desc = [[MTLSamplerDescriptor alloc] init];
        const MTLSamplerMinMagFilter filter =
            linear ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
        sampler_desc.minFilter = filter;
        sampler_desc.magFilter = filter;
        const MTLSamplerAddressMode address =
            repeat ? MTLSamplerAddressModeRepeat : MTLSamplerAddressModeClampToEdge;
        sampler_desc.sAddressMode = address;
        sampler_desc.tAddressMode = address;
        id<MTLSamplerState> sampler = [device newSamplerStateWithDescriptor:sampler_desc];
        if (!sampler) {
          REXGPU_ERROR("MetalImmediateDrawer: Failed to create a sampler");
          return false;
        }
        samplers_[GetSamplerIndex(
            linear ? OverlayTextureFilter::kLinear : OverlayTextureFilter::kNearest, repeat)] =
            sampler;
      }
    }

    // Untextured draws sample white, which leaves the vertex color unchanged.
    MTLTextureDescriptor* white_desc =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                           width:1
                                                          height:1
                                                       mipmapped:NO];
    white_desc.usage = MTLTextureUsageShaderRead;
    white_texture_ = [device newTextureWithDescriptor:white_desc];
    if (!white_texture_) {
      REXGPU_ERROR("MetalImmediateDrawer: Failed to create the white texture");
      return false;
    }
    const u32 white = 0xFFFFFFFFu;
    [white_texture_ replaceRegion:MTLRegionMake2D(0, 0, 1, 1)
                      mipmapLevel:0
                        withBytes:&white
                      bytesPerRow:sizeof(white)];
  }
  return true;
}

Result<std::unique_ptr<OverlayTexture>> MetalImmediateDrawer::CreateTexture(
    u32 width, u32 height, OverlayTextureFilter filter, bool repeat, std::span<const u8> rgba8) {
  if (!width || !height || rgba8.size() < static_cast<size_t>(width) * height * 4) {
    return Err<std::unique_ptr<OverlayTexture>>(
        ErrorCategory::kValidation,
        std::format("an overlay texture of {}x{} needs {} bytes, got {}", width, height,
                    static_cast<size_t>(width) * height * 4, rgba8.size()));
  }
  @autoreleasepool {
    MTLTextureDescriptor* desc =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                           width:width
                                                          height:height
                                                       mipmapped:NO];
    desc.usage = MTLTextureUsageShaderRead;
    id<MTLTexture> texture =
        [(__bridge id<MTLDevice>)provider_.GetDevice() newTextureWithDescriptor:desc];
    if (!texture) {
      return Err<std::unique_ptr<OverlayTexture>>(
          ErrorCategory::kRuntime,
          std::format("failed to create a {}x{} overlay texture", width, height));
    }
    [texture replaceRegion:MTLRegionMake2D(0, 0, width, height)
               mipmapLevel:0
                 withBytes:rgba8.data()
               bytesPerRow:static_cast<NSUInteger>(width) * 4];
    return std::unique_ptr<OverlayTexture>(std::make_unique<MetalOverlayTexture>(
        width, height, texture, samplers_[GetSamplerIndex(filter, repeat)]));
  }
}

void MetalImmediateDrawer::Begin(gpu::OverlayDrawContext& context, f32 width, f32 height) {
  OverlayDrawer::Begin(context, width, height);
  REX_ASSERT(!batch_open_);
  encoder_ = static_cast<MetalOverlayDrawContext&>(context).GetEncoder();
  MTLViewport viewport = {0.0,
                          0.0,
                          static_cast<double>(context.GetRenderTargetWidth()),
                          static_cast<double>(context.GetRenderTargetHeight()),
                          0.0,
                          1.0};
  [encoder_ setViewport:viewport];
  [encoder_ setRenderPipelineState:pipeline_];
  const f32 coordinate_space_size_inv[2] = {1.0f / GetCoordinateSpaceWidth(),
                                            1.0f / GetCoordinateSpaceHeight()};
  [encoder_ setVertexBytes:coordinate_space_size_inv
                    length:sizeof(coordinate_space_size_inv)
                   atIndex:kCoordinateSpaceBufferIndex];
}

void MetalImmediateDrawer::BeginBatch(const OverlayBatch& batch) {
  REX_ASSERT(!batch_open_);
  if (batch.vertices.empty()) {
    return;
  }
  const size_t vertices_size = batch.vertices.size_bytes();
  if (vertices_size <= kInlineBytesLimit) {
    [encoder_ setVertexBytes:batch.vertices.data() length:vertices_size atIndex:kVertexBufferIndex];
  } else {
    id<MTLBuffer> vertex_buffer = [(__bridge id<MTLDevice>)provider_.GetDevice()
        newBufferWithBytes:batch.vertices.data()
                    length:vertices_size
                   options:MTLResourceStorageModeShared | MTLResourceCPUCacheModeWriteCombined];
    if (!vertex_buffer) {
      REXGPU_ERROR("MetalImmediateDrawer: Failed to create a {} byte vertex buffer", vertices_size);
      return;
    }
    [encoder_ setVertexBuffer:vertex_buffer offset:0 atIndex:kVertexBufferIndex];
  }
  batch_indices_ = batch.indices;
  index_buffer_ = nil;
  if (!batch.indices.empty()) {
    index_buffer_ = [(__bridge id<MTLDevice>)provider_.GetDevice()
        newBufferWithBytes:batch.indices.data()
                    length:batch.indices.size_bytes()
                   options:MTLResourceStorageModeShared | MTLResourceCPUCacheModeWriteCombined];
    if (!index_buffer_) {
      REXGPU_ERROR("MetalImmediateDrawer: Failed to create a {} byte index buffer",
                   batch.indices.size_bytes());
      return;
    }
  }
  batch_open_ = true;
}

void MetalImmediateDrawer::Draw(const OverlayDraw& draw) {
  if (!batch_open_ || !draw.count) {
    return;
  }
  u32 scissor_left, scissor_top, scissor_width, scissor_height;
  if (!ScissorToRenderTarget(draw, scissor_left, scissor_top, scissor_width, scissor_height)) {
    return;
  }
  [encoder_
      setScissorRect:MTLScissorRect{scissor_left, scissor_top, scissor_width, scissor_height}];
  auto* texture = static_cast<MetalOverlayTexture*>(draw.texture);
  [encoder_ setFragmentTexture:texture ? texture->GetTexture() : white_texture_ atIndex:0];
  [encoder_ setFragmentSamplerState:texture ? texture->GetSampler()
                                            : samplers_[GetSamplerIndex(
                                                  OverlayTextureFilter::kNearest, false)]
                            atIndex:0];
  const MTLPrimitiveType primitive =
      draw.primitive == OverlayPrimitive::kLines ? MTLPrimitiveTypeLine : MTLPrimitiveTypeTriangle;
  if (index_buffer_) {
    [encoder_ drawIndexedPrimitives:primitive
                         indexCount:draw.count
                          indexType:MTLIndexTypeUInt16
                        indexBuffer:index_buffer_
                  indexBufferOffset:static_cast<NSUInteger>(draw.index_offset) * sizeof(u16)
                      instanceCount:1
                         baseVertex:draw.base_vertex
                       baseInstance:0];
  } else {
    [encoder_ drawPrimitives:primitive
                 vertexStart:static_cast<NSUInteger>(draw.base_vertex)
                 vertexCount:draw.count];
  }
}

void MetalImmediateDrawer::EndBatch() {
  index_buffer_ = nil;
  batch_indices_ = {};
  batch_open_ = false;
}

void MetalImmediateDrawer::End() {
  REX_ASSERT(!batch_open_);
  encoder_ = nil;
  OverlayDrawer::End();
}

}  // namespace rex::gpu::metal
