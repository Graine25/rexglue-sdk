/**
 * @file        codegen/stack_forwarding.h
 * @brief       Tracks the stack slots a basic block has stored, so a reload can reuse the value
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <array>
#include <optional>

#include <rex/types.h>

struct ppc_insn;

namespace rex::codegen {

class StackForwarding {
 public:
  static constexpr size_t kSlots = 8;

  void Invalidate();

  void OnInstruction(const ppc_insn& insn, int id);

  u8 HoldSlot(i32 offset, u8 width);

  std::optional<u8> FindSlot(i32 offset, u8 width) const;

 private:
  struct Slot {
    i32 offset = 0;
    u8 width = 0;
    bool live = false;
  };

  std::array<Slot, kSlots> slots_{};
  u8 next_ = 0;
};

}  // namespace rex::codegen
