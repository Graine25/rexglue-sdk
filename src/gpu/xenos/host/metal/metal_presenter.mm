/**
 * @file        gpu/xenos/host/metal/metal_presenter.mm
 * @brief       Presents the guest output and the overlays to a CAMetalLayer
 *
 * @copyright   Copyright (c) 2026 Rien Gupta <rgupta9@scu.edu>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include "gpu/xenos/host/metal/metal_presenter.h"

#include <algorithm>
#include <memory>
#include <mutex>
#include <utility>

#include <rex/assert.h>
#include <rex/logging/log_category.h>

#include "gpu/xenos/host/metal/metal_host_shader.h"
#include "gpu/xenos/host/shaders/bytecode/metal/guest_output_bilinear_dither_ps.h"
#include "gpu/xenos/host/shaders/bytecode/metal/guest_output_bilinear_ps.h"
#include "gpu/xenos/host/shaders/bytecode/metal/guest_output_triangle_strip_rect_vs.h"

namespace rex::gpu::metal {

static_assert(MetalPresenter::kGuestOutputFormat ==
              static_cast<MTLPixelFormat>(kGuestOutputFormat));

namespace {

id<MTLRenderPipelineState> CreatePaintPipeline(id<MTLDevice> device,
                                               id<MTLFunction> vertex_function,
                                               const uint8_t* fragment_metallib,
                                               size_t fragment_metallib_size,
                                               const char* fragment_name) {
  id<MTLFunction> fragment_function =
      LoadHostShader(device, fragment_metallib, fragment_metallib_size, fragment_name);
  if (!vertex_function || !fragment_function) {
    return nil;
  }
  MTLRenderPipelineDescriptor* desc = [[MTLRenderPipelineDescriptor alloc] init];
  desc.label = [NSString stringWithUTF8String:fragment_name];
  desc.vertexFunction = vertex_function;
  desc.fragmentFunction = fragment_function;
  desc.colorAttachments[0].pixelFormat = MetalPresenter::kDrawableFormat;
  NSError* error = nil;
  id<MTLRenderPipelineState> pipeline = [device newRenderPipelineStateWithDescriptor:desc
                                                                               error:&error];
  if (!pipeline) {
    REXGPU_ERROR("MetalPresenter: Failed to create the {} pipeline: {}", fragment_name,
                 error ? [error.localizedDescription UTF8String] : "unknown error");
  }
  return pipeline;
}

}  // namespace

std::unique_ptr<MetalPresenter> MetalPresenter::Create(HostGPULossCallback host_gpu_loss_callback,
                                                       const XenosGraphicsDriverBase& driver,
                                                       const MetalProvider& provider) {
  auto presenter =
      std::make_unique<MetalPresenter>(Key{}, std::move(host_gpu_loss_callback), driver, provider);
  if (!presenter->InitializeSurfaceIndependent()) {
    return nullptr;
  }
  return presenter;
}

MetalPresenter::~MetalPresenter() {
  // A paint in flight holds its drawable and textures, and the layer stays with the window.
  layer_ = nil;
}

gpu::Surface::TypeFlags MetalPresenter::GetSupportedSurfaceTypes() const {
  return gpu::Surface::kTypeFlagCAMetalLayer;
}

bool MetalPresenter::InitializeSurfaceIndependent() {
  id<MTLDevice> device = (__bridge id<MTLDevice>)provider_.GetDevice();
  @autoreleasepool {
    id<MTLFunction> vertex_function =
        LoadHostShader(device, guest_output_triangle_strip_rect_vs_metallib,
                       sizeof(guest_output_triangle_strip_rect_vs_metallib),
                       "guest_output_triangle_strip_rect_vs");
    guest_output_paint_pipelines_[static_cast<size_t>(GuestOutputPaintEffect::kBilinear)] =
        CreatePaintPipeline(device, vertex_function, guest_output_bilinear_ps_metallib,
                            sizeof(guest_output_bilinear_ps_metallib), "guest_output_bilinear_ps");
    guest_output_paint_pipelines_[static_cast<size_t>(GuestOutputPaintEffect::kBilinearDither)] =
        CreatePaintPipeline(device, vertex_function, guest_output_bilinear_dither_ps_metallib,
                            sizeof(guest_output_bilinear_dither_ps_metallib),
                            "guest_output_bilinear_dither_ps");
    for (id<MTLRenderPipelineState> pipeline : guest_output_paint_pipelines_) {
      if (!pipeline) {
        return false;
      }
    }

    MTLSamplerDescriptor* sampler_desc = [[MTLSamplerDescriptor alloc] init];
    sampler_desc.minFilter = MTLSamplerMinMagFilterLinear;
    sampler_desc.magFilter = MTLSamplerMinMagFilterLinear;
    sampler_desc.sAddressMode = MTLSamplerAddressModeClampToEdge;
    sampler_desc.tAddressMode = MTLSamplerAddressModeClampToEdge;
    guest_output_sampler_ = [device newSamplerStateWithDescriptor:sampler_desc];
    if (!guest_output_sampler_) {
      REXGPU_ERROR("MetalPresenter: Failed to create the guest output sampler");
      return false;
    }
  }
  return InitializeCommonSurfaceIndependent();
}

Presenter::SurfacePaintConnectResult
MetalPresenter::ConnectOrReconnectPaintingToSurfaceFromUIThread(gpu::Surface& new_surface,
                                                                u32 new_surface_width,
                                                                u32 new_surface_height,
                                                                bool was_paintable,
                                                                bool& is_vsync_implicit_out) {
  if (new_surface.GetType() != gpu::Surface::kTypeIndexCAMetalLayer) {
    REXGPU_ERROR("MetalPresenter: The surface is not a CAMetalLayer");
    return SurfacePaintConnectResult::kFailureSurfaceUnusable;
  }
  CAMetalLayer* layer =
      (__bridge CAMetalLayer*)static_cast<const gpu::NativeSurface&>(new_surface).GetLayer();
  if (!layer) {
    REXGPU_ERROR("MetalPresenter: The surface has no CAMetalLayer");
    return SurfacePaintConnectResult::kFailureSurfaceUnusable;
  }
  const u32 width = std::min(new_surface_width, kMaxTextureSize);
  const u32 height = std::min(new_surface_height, kMaxTextureSize);
  const bool vsync = GetPaintConnectionVsync();
  if (was_paintable && layer_ == layer && drawable_width_ == width && drawable_height_ == height &&
      layer.displaySyncEnabled == vsync) {
    is_vsync_implicit_out = vsync;
    return SurfacePaintConnectResult::kSuccessUnchanged;
  }
  layer.device = (__bridge id<MTLDevice>)provider_.GetDevice();
  layer.pixelFormat = kDrawableFormat;
  layer.framebufferOnly = YES;
  layer.maximumDrawableCount = 3;
  layer.drawableSize = CGSizeMake(static_cast<CGFloat>(width), static_cast<CGFloat>(height));
  // The window server waits for the display refresh only while vsync is on.
  layer.displaySyncEnabled = vsync ? YES : NO;
  layer_ = layer;
  drawable_width_ = width;
  drawable_height_ = height;
  is_vsync_implicit_out = vsync;
  return SurfacePaintConnectResult::kSuccess;
}

void MetalPresenter::DriverDisconnectPaintingFromSurface() {
  layer_ = nil;
  drawable_width_ = 0;
  drawable_height_ = 0;
}

bool MetalPresenter::DriverRefreshGuestOutput(
    u32 mailbox_index, u32 frontbuffer_width, u32 frontbuffer_height,
    rex::MoveOnlyFunction<bool(GuestOutputRefreshContext& context)> refresher,
    bool& is_8bpc_out_ref) {
  REX_ASSERT(frontbuffer_width != 0);
  REX_ASSERT(frontbuffer_height != 0);
  __strong id<MTLTexture>& texture = guest_output_textures_[mailbox_index];
  if (texture && (texture.width != frontbuffer_width || texture.height != frontbuffer_height)) {
    texture = nil;
  }
  if (!texture) {
    MTLTextureDescriptor* desc =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:kGuestOutputFormat
                                                           width:frontbuffer_width
                                                          height:frontbuffer_height
                                                       mipmapped:NO];
    desc.usage =
        MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite | MTLTextureUsageRenderTarget;
    desc.storageMode = MTLStorageModePrivate;
    texture = [(__bridge id<MTLDevice>)provider_.GetDevice() newTextureWithDescriptor:desc];
    if (!texture) {
      REXGPU_FAIL(false, "MetalPresenter: Failed to create the guest output {}x{} texture",
                  frontbuffer_width, frontbuffer_height);
    }
    texture.label = @"Guest output";
  }
  MetalGuestOutputRefreshContext context(is_8bpc_out_ref, (__bridge MTL::Texture*)texture);
  return refresher(context);
}

Presenter::PaintResult MetalPresenter::DriverPaintAndPresent(bool execute_ui_drawers) {
  if (!layer_) {
    return PaintResult::kNotPresentedConnectionOutdated;
  }
  @autoreleasepool {
    id<CAMetalDrawable> drawable = [layer_ nextDrawable];
    if (!drawable) {
      return PaintResult::kNotPresented;
    }
    id<MTLCommandBuffer> command_buffer =
        [(__bridge id<MTLCommandQueue>)provider_.GetCommandQueue() commandBuffer];
    command_buffer.label = @"Present";

    MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = drawable.texture;
    // Clearing the whole drawable costs nothing on a tile based GPU and blacks the letterbox.
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].clearColor = MTLClearColorMake(0.0, 0.0, 0.0, 1.0);
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> encoder = [command_buffer renderCommandEncoderWithDescriptor:pass];
    encoder.label = @"Present";

    GuestOutputProperties properties;
    GuestOutputPaintConfig paint_config;
    id<MTLTexture> guest_output = nil;
    {
      u32 mailbox_index;
      std::unique_lock<std::mutex> consumer_lock(
          ConsumeGuestOutput(mailbox_index, &properties, &paint_config));
      if (mailbox_index != UINT32_MAX) {
        guest_output = guest_output_textures_[mailbox_index];
      }
    }
    if (guest_output) {
      GuestOutputPaintFlow flow =
          GetGuestOutputPaintFlow(properties, drawable_width_, drawable_height_, kMaxTextureSize,
                                  kMaxTextureSize, paint_config);
      id<MTLRenderPipelineState> pipeline =
          flow.has_effect ? guest_output_paint_pipelines_[static_cast<size_t>(flow.effect)] : nil;
      if (pipeline) {
        MTLViewport viewport = {
            0.0, 0.0, static_cast<double>(drawable_width_), static_cast<double>(drawable_height_),
            0.0, 1.0};
        [encoder setViewport:viewport];
        [encoder setRenderPipelineState:pipeline];
        const f32 x_to_ndc = 2.0f / static_cast<f32>(drawable_width_);
        const f32 y_to_ndc = 2.0f / static_cast<f32>(drawable_height_);
        GuestOutputPaintRectangleConstants rect;
        rect.offset[0] = -1.0f + static_cast<f32>(flow.output_x) * x_to_ndc;
        rect.offset[1] = 1.0f - static_cast<f32>(flow.output_y) * y_to_ndc;
        rect.size[0] = static_cast<f32>(flow.effect_output_size.first) * x_to_ndc;
        rect.size[1] = -static_cast<f32>(flow.effect_output_size.second) * y_to_ndc;
        [encoder setVertexBytes:&rect length:sizeof(rect) atIndex:0];
        BilinearConstants bilinear;
        bilinear.Initialize(flow);
        [encoder setFragmentBytes:&bilinear length:sizeof(bilinear) atIndex:0];
        [encoder setFragmentTexture:guest_output atIndex:0];
        [encoder setFragmentSamplerState:guest_output_sampler_ atIndex:0];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
      }
    }

    if (execute_ui_drawers) {
      MetalOverlayDrawContext ui_draw_context(*this, drawable_width_, drawable_height_, encoder);
      ExecuteOverlayLayersFromUIThread(ui_draw_context);
    }

    [encoder endEncoding];
    [command_buffer presentDrawable:drawable];
    [command_buffer commit];
  }
  return PaintResult::kPresented;
}

}  // namespace rex::gpu::metal
