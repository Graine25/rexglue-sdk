/**
 * @file        gpu/xenos/host/metal/metal_host_shader.h
 * @brief       Loads the host shaders that scripts/compile_shaders.py --metal compiles to headers
 *
 * @copyright   Copyright (c) 2026 Rien Gupta <rgupta9@scu.edu>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 *
 * @remarks     Only Objective-C++ files include this header.
 */

#pragma once

#import <Metal/Metal.h>

#include <dispatch/dispatch.h>

#include <cstddef>
#include <cstdint>

#include <rex/logging/log_category.h>

namespace rex::gpu::metal {

/**
 * Returns the entry point of a Metal library from a bytecode header, or nil after logging why
 * there is none.
 *
 * @param metallib The library bytes, such as immediate_vs_metallib.
 * @param name The shader name for the log.
 */
inline id<MTLFunction> LoadHostShader(id<MTLDevice> device, const uint8_t* metallib, size_t size,
                                      const char* name) {
  dispatch_data_t data =
      dispatch_data_create(metallib, size, nullptr, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
  NSError* error = nil;
  id<MTLLibrary> library = [device newLibraryWithData:data error:&error];
  if (!library) {
    REXGPU_ERROR("Metal: Failed to load the {} shader: {}", name,
                 error ? [error.localizedDescription UTF8String] : "unknown error");
    return nil;
  }
  // compile_shaders.py names the entry point of every library entry_xe.
  id<MTLFunction> function = [library newFunctionWithName:@"entry_xe"];
  if (!function) {
    REXGPU_ERROR("Metal: The {} shader has no entry_xe function", name);
  }
  return function;
}

}  // namespace rex::gpu::metal
