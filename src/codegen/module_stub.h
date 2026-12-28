/**
 * @file        codegen/module_stub.h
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
#include <map>
#include <string>
#include <string_view>

#include <rex/kernel/module.h>

namespace rex::codegen {

class StubModule : public kernel::GuestModule {
 public:
  StubModule();
  ~StubModule() override = default;

  void Load(u32 base_address, const u8* data, size_t size);

  const std::string& GetName() const override { return name_; }
  void SetName(const std::string& name) { name_ = name; }
  bool IsExecutable() const override { return true; }
  u32 GetBaseAddress() const override { return base_address_; }
  u32 GetImageSize() const override { return size_; }
  u32 GetEntryPoint() const override { return base_address_; }
  std::array<u8, 0x14> GetSectionDigest() const override { return section_digest_; }
  void SetSectionDigest(const std::array<u8, 0x14>& digest) { section_digest_ = digest; }

 private:
  std::string name_{"test"};
  u32 base_address_ = 0;
  u32 size_ = 0;
  std::array<u8, 0x14> section_digest_{};
};

class CodegenContext;

void AnalyzeTestBinary(CodegenContext& ctx, std::string_view test_name,
                       const std::map<size_t, std::string>& symbols, u32 base_address,
                       const u8* data, size_t data_size);

}  // namespace rex::codegen
