// From Xenia, https://github.com/xenia-canary/xenia-canary
// src/xenia/gpu/shaders/texture_load_32bpb.xesli
// src/xenia/gpu/shaders/texture_load_64bpb.xesli
// src/xenia/gpu/shaders/texture_load_128bpb.xesli
// src/xenia/gpu/shaders/texture_load_32bpb_64bpb.xesli
// src/xenia/gpu/shaders/pixel_formats.xesli
// Copyright 2022 Ben Vanik, BSD license in LICENSE

#define XE_TEXTURE_LOAD_VECTORS
#if XE_TEXTURE_LOAD_SCALED
#define XE_TEXTURE_LOAD_ALWAYS_TILED
#endif
#include "texture_load.hlsli"

#ifdef XE_TEXTURE_LOAD_HALF_VECTORS
#define XE_VECTOR_BYTES_LOG2 3u
#else
#define XE_VECTOR_BYTES_LOG2 4u
#endif

uint4 XeDepthFloatToFloat32(uint4 texels) {
  uint4 zero = uint4(0u, 0u, 0u, 0u);
  uint4 value = texels >> 8u;
  uint4 mantissa = value & 0xFFFFFu;
  uint4 exponent = value >> 20u;
  bool4 is_denormal = XE_EQUAL(exponent, zero);
  uint4 shift = 20u - uint4(firstbithigh(mantissa));
  exponent = XE_SELECT(is_denormal, 1u - shift, exponent);
  mantissa = XE_SELECT(is_denormal, (mantissa << shift) & 0xFFFFFu, mantissa);
  return XE_SELECT(XE_EQUAL(value, zero), zero, ((exponent + 112u) << 23u) | (mantissa << 3u));
}

uint4 XeGBGRToGRGB(uint4 texels) {
  return (texels & 0x00FF00FFu) | ((texels & 0x0000FF00u) << 16u) | ((texels & 0xFF000000u) >> 16u);
}

uint4 XeBGRGToRGBG(uint4 texels) {
  return (texels & 0xFF00FF00u) | ((texels & 0x000000FFu) << 16u) | ((texels & 0x00FF0000u) >> 16u);
}

uint4 XeGBGRToRGBB(uint2 texels) {
  uint2 red_blue = (texels >> 24u) | (((texels & 0x0000FF00u) << 8u) * 0x101u);
  uint4 green = uint4((texels & 0x000000FFu) << 8u, (texels & 0x00FF0000u) >> 8u).xzyw;
  return red_blue.xxyy | green;
}
uint4 XeBGRGToRGBB(uint2 texels) {
  uint2 red_blue = ((texels & 0x00FF0000u) >> 16u) | (((texels & 0x000000FFu) << 16u) * 0x101u);
  uint4 green = uint4(texels & 0x0000FF00u, (texels & 0xFF000000u) >> 16u).xzyw;
  return red_blue.xxyy | green;
}

XE_TEXTURE_LOAD_VECTOR XeLoadBlocks(uint source) {
#ifdef XE_TEXTURE_LOAD_HALF_VECTORS
  uint4 blocks = uint4(XE_AT(xe_texture_load_source, source), 0u, 0u);
  return XeEndianSwap32(blocks, XeTextureLoadEndian()).xy;
#else
  return XeEndianSwap32(XE_AT(xe_texture_load_source, source), XeTextureLoadEndian());
#endif
}

XE_TEXTURE_LOAD_MAIN {
  uint3 block = uint3(XE_TEXTURE_LOAD_THREAD.x << min(4u, 5u - XE_BYTES_PER_BLOCK_LOG2),
                      XE_TEXTURE_LOAD_THREAD.yz);
  XE_BRANCH if (!XeTextureLoadIsInBounds(block)) {
    return;
  }
  uint source =
      XeTextureLoadSourceDword(block, XE_BYTES_PER_BLOCK_LOG2) >> (XE_VECTOR_BYTES_LOG2 - 2u);
#if XE_TEXTURE_LOAD_SCALED
  uint next = XeTiledNextRun(block.x, XE_BYTES_PER_BLOCK_LOG2, XeTextureLoadScale()) >>
              XE_VECTOR_BYTES_LOG2;
#else
  uint next = XeTextureLoadIsTiled()
                  ? XeTiledNextRun(0u, XE_BYTES_PER_BLOCK_LOG2, uint2(1u, 1u)) >>
                        XE_VECTOR_BYTES_LOG2
                  : 1u;
#endif
  XE_TEXTURE_LOAD_VECTOR blocks_0 = XeLoadBlocks(source);
  XE_TEXTURE_LOAD_VECTOR blocks_1 = XeLoadBlocks(source + next);
#ifdef XE_CONVERT_TO_64BPP
  uint dest = XeTextureLoadDestDword(block, 2u << XE_BYTES_PER_BLOCK_LOG2,
                                     xe_texture_load_size_blocks.y) >> 2u;
  XE_AT(xe_texture_load_dest, dest) = XE_CONVERT_TO_64BPP(blocks_0.xy);
  XE_AT(xe_texture_load_dest, dest + 1u) = XE_CONVERT_TO_64BPP(blocks_0.zw);
  XE_AT(xe_texture_load_dest, dest + 2u) = XE_CONVERT_TO_64BPP(blocks_1.xy);
  XE_AT(xe_texture_load_dest, dest + 3u) = XE_CONVERT_TO_64BPP(blocks_1.zw);
#else
  uint dest = XeTextureLoadDestDword(block, 1u << XE_BYTES_PER_BLOCK_LOG2,
                                     xe_texture_load_size_blocks.y) >>
              (XE_VECTOR_BYTES_LOG2 - 2u);
  XE_AT(xe_texture_load_dest, dest) = XE_CONVERT(blocks_0);
  XE_AT(xe_texture_load_dest, dest + 1u) = XE_CONVERT(blocks_1);
#endif
}
