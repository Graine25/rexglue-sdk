/**
 * @file        codegen/binary_view.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <rex/types.h>
#include <rex/utility.h>

namespace rex::kernel {
class GuestModule;
}

namespace rex::codegen {

struct SectionView {
  std::string_view name;
  u32 base_address;
  u32 size;
  const u8* data;
  bool executable;

  bool Contains(u32 addr) const { return addr >= base_address && addr < base_address + size; }

  const u8* Translate(u32 addr) const {
    if (!Contains(addr))
      return nullptr;
    return data + (addr - base_address);
  }

  u32 GetEnd() const { return base_address + size; }
};

struct ImportSymbol {
  u32 address;
  std::string name;
};

class BinaryView : public rex::MoveOnly {
 public:
  static BinaryView FromModule(const kernel::GuestModule& module);

  const u8* Translate(u32 addr) const;
  bool IsExecutable(u32 addr) const;
  const SectionView* FindSection(u32 addr) const;
  const SectionView* FindSectionByName(std::string_view name) const;
  std::span<const SectionView> GetSections() const { return sections_; }

  u32 GetBaseAddress() const { return base_address_; }
  u32 GetImageSize() const { return image_size_; }
  u32 GetEntryPoint() const { return entry_point_; }
  u32 GetExceptionDirectoryAddress() const { return exception_directory_addr_; }
  u32 GetExceptionDirectorySize() const { return exception_directory_size_; }
  u32 GetExportTableAddress() const { return export_table_addr_; }
  std::array<u8, 0x14> GetSectionDigest() const { return section_digest_; }

  u32 GetImportThunkTableStart() const { return import_thunk_table_start_; }

  bool IsInImportExportRange(u32 addr) const {
    return import_thunk_table_start_ != 0 && addr >= import_thunk_table_start_ &&
           addr < import_export_range_end_;
  }

  std::span<const ImportSymbol> GetImportSymbols() const { return import_symbols_; }

  BinaryView() = default;

 private:
  std::vector<SectionView> sections_;
  std::vector<std::string> section_names_;
  std::vector<std::vector<u8>> section_data_;

  u32 base_address_ = 0;
  u32 image_size_ = 0;
  u32 entry_point_ = 0;
  u32 exception_directory_addr_ = 0;
  u32 exception_directory_size_ = 0;
  u32 export_table_addr_ = 0;
  std::array<u8, 0x14> section_digest_{};
  u32 import_thunk_table_start_ = 0;
  u32 import_export_range_end_ = 0;

  std::vector<ImportSymbol> import_symbols_;
};

}  // namespace rex::codegen
