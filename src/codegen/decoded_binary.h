/**
 * @file        codegen/decoded_binary.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include "ppc/instruction.h"

#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

#include "binary_view.h"
#include "function_scanner.h"
#include <rex/types.h>
#include <rex/utility.h>

namespace rex::codegen {

using DecodedInsn = rex::codegen::detail::Instruction;

class InsnRange {
 public:
  class Iterator {
   public:
    using iterator_category = std::forward_iterator_tag;
    using value_type = DecodedInsn*;
    using difference_type = std::ptrdiff_t;
    using pointer = DecodedInsn**;
    using reference = DecodedInsn*&;

    explicit Iterator(DecodedInsn* ptr) : ptr_(ptr) {}

    DecodedInsn* operator*() const { return ptr_; }
    Iterator& operator++() {
      ++ptr_;
      return *this;
    }
    Iterator operator++(int) {
      Iterator tmp = *this;
      ++ptr_;
      return tmp;
    }
    bool operator==(const Iterator& other) const { return ptr_ == other.ptr_; }
    bool operator!=(const Iterator& other) const { return ptr_ != other.ptr_; }

   private:
    DecodedInsn* ptr_;
  };

  InsnRange(DecodedInsn* begin, DecodedInsn* end) : begin_(begin), end_(end) {}

  Iterator begin() const { return Iterator(begin_); }
  Iterator end() const { return Iterator(end_); }
  size_t size() const { return end_ - begin_; }
  bool empty() const { return begin_ == end_; }

  DecodedInsn* data() const { return begin_; }

 private:
  DecodedInsn* begin_;
  DecodedInsn* end_;
};

class DecodedBinary : public rex::NonCopyable {
 public:
  explicit DecodedBinary(const BinaryView& binary);

  void Decode();

  DecodedInsn* FindInsn(u32 addr);
  const DecodedInsn* FindInsn(u32 addr) const;

  InsnRange GetRange(u32 start, u32 end);

  const u8* GetRawData(u32 addr, size_t len) const;

  template <typename T>
  std::optional<T> Read(u32 addr) const;

  const std::vector<CodeRegion>& GetCodeRegions() const { return code_regions_; }

  const CodeRegion* FindRegionContaining(u32 addr) const;

  size_t GetInstructionCount() const;

 private:
  struct Section {
    u32 base;
    u32 size;
    std::vector<DecodedInsn> instructions;
    std::vector<u8> data;

    bool Contains(u32 addr) const { return addr >= base && addr < base + size; }

    DecodedInsn* FindInsn(u32 addr) {
      if (!Contains(addr))
        return nullptr;
      u32 idx = (addr - base) / 4;
      if (idx >= instructions.size())
        return nullptr;
      return &instructions[idx];
    }

    const DecodedInsn* FindInsn(u32 addr) const {
      if (!Contains(addr))
        return nullptr;
      u32 idx = (addr - base) / 4;
      if (idx >= instructions.size())
        return nullptr;
      return &instructions[idx];
    }
  };

  const BinaryView& binary_;
  std::vector<Section> sections_;
  std::vector<CodeRegion> code_regions_;

  void ComputeCodeRegions();

  Section* FindSection(u32 addr);
  const Section* FindSection(u32 addr) const;
};

template <typename T>
std::optional<T> DecodedBinary::Read(u32 addr) const {
  const u8* data = GetRawData(addr, sizeof(T));
  if (!data)
    return std::nullopt;

  T value;
  std::memcpy(&value, data, sizeof(T));

  return rex::byte_swap(value);
}

inline bool IsBranch(const DecodedInsn& insn) {
  return insn.IsBranch();
}

inline bool IsCall(const DecodedInsn& insn) {
  return insn.IsCall();
}

inline bool IsReturn(const DecodedInsn& insn) {
  return insn.IsReturn();
}

inline bool IsTerminator(const DecodedInsn& insn) {
  return rex::codegen::detail::IsTerminatorInstruction(insn.opcode);
}

inline bool IsConditional(const DecodedInsn& insn) {
  return insn.IsConditional();
}

inline std::optional<u32> GetBranchTarget(const DecodedInsn& insn) {
  return insn.branch_target;
}

inline bool IsInvalid(const DecodedInsn& insn) {
  u32 raw = static_cast<u32>(insn.code);
  return raw == 0x00000000 || raw == 0xFFFFFFFF ||
         insn.opcode == rex::codegen::detail::Opcode::kUnknown;
}

}  // namespace rex::codegen
