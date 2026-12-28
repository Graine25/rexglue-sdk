// Copyright (c) 2026 Rien Gupta <rgupta9@scu.edu>, BSD license in LICENSE

#include "texture_load.hlsli"

bool XeBitsAreReversed() { return (xe_texture_load_conversion & 1u) != 0u; }

uint4 XeExpandBits(uint bits) {
  uint4 nibbles = (uint4(bits, bits >> 4u, bits >> 8u, bits >> 12u)) & 15u;
  uint4 bytes = (nibbles | (nibbles << 7u) | (nibbles << 14u) | (nibbles << 21u)) & 0x01010101u;
  return bytes * 0xFFu;
}

XE_TEXTURE_LOAD_MAIN {
  uint3 block = XE_TEXTURE_LOAD_THREAD;
  if (!XeTextureLoadIsInBounds(block)) {
    return;
  }
  uint bits = XeEndianSwap32(
      uint4(XE_LOAD(xe_texture_load_source, XeTextureLoadSourceDword(block, 2u)), 0u, 0u, 0u),
      XeTextureLoadEndian()).x;
  if (XeBitsAreReversed()) {
    bits = ((bits & 0x55555555u) << 1u) | ((bits >> 1u) & 0x55555555u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits >> 2u) & 0x33333333u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits >> 4u) & 0x0F0F0F0Fu);
  }
  uint dest = XeTextureLoadDestDword(block, 32u, xe_texture_load_size_blocks.y);
  XE_STORE4(xe_texture_load_dest, dest, XeExpandBits(bits & 0xFFFFu));
  XE_STORE4(xe_texture_load_dest, dest + 4u, XeExpandBits(bits >> 16u));
}
