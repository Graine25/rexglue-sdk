/**
 * @file        codegen/vtable_scanner.h
 * @brief       VTable scanner using RTTI based vtable discovery
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <rex/assert.h>
#include "binary_view.h"
#include <rex/types.h>

namespace rex::codegen {

struct RTTITypeDescriptor {
  be_u32 pVFTable;
  be_u32 spare;
};

struct RTTICompleteObjectLocator {
  be_u32 signature;
  be_u32 offset;
  be_u32 cd_offset;
  be_u32 pTypeDescriptor;
  be_u32 pClassHierarchy;
};
REX_STATIC_ASSERT_SIZE(RTTICompleteObjectLocator, 20);

struct VTable {
  u32 vtable_address;
  u32 col_address;
  std::string class_name;
  std::vector<u32> slots;
};

class VTableScanner {
 public:
  explicit VTableScanner(const BinaryView& binary);

  std::vector<VTable> Scan();

 private:
  const BinaryView& binary_;

  std::vector<u32> FindCompleteObjectLocators();

  std::optional<u32> FindVTableForCOL(u32 col_addr);

  std::vector<u32> ReadVTableSlots(u32 vtable_start);

  std::string ExtractClassName(u32 col_addr);

  bool IsExecutableAddress(u32 addr) const;

  std::optional<u32> ReadWord(u32 addr) const;

  std::string ReadString(u32 addr, size_t max_len = 256) const;
};

}  // namespace rex::codegen
