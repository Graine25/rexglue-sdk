/**
 * @file        codegen/ppc/opcode.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <cstdint>

#include <rex/types.h>

struct ppc_insn;
struct powerpc_opcode;

namespace rex::codegen::detail {

enum class InstrFormat : u8 {
  kUnknown = 0,
  kI,
  kB,
  kXL,
};

enum class Opcode : u8 {
  kUnknown = 0,
  kOther,

  b,
  ba,
  bl,
  bla,
  bc,
  bca,
  bcl,
  bcla,
  bclr,
  bclrl,
  bcctr,
  bcctrl,
  sc,
  tw,
  twi,

  lbz,
  lbzx,
  lhz,
  lhzx,
  lwz,
  lwzx,
  stwu,
  add,
  addi,
  addis,
  subf,
  ori,
  and_,
  or_,
  xor_,
  slw,
  srw,
  sraw,
  srawi,
  rlwinm,
  cmpi,
  cmpli,
  li,
  lis,
  mr,
  nop,
  mfspr,
  mtspr,
  mflr,
  mtlr,
  mfctr,
  mtctr,
};

inline bool IsTerminatorInstruction(Opcode op) {
  switch (op) {
    case Opcode::b:
    case Opcode::ba:
    case Opcode::bl:
    case Opcode::bla:
    case Opcode::bc:
    case Opcode::bca:
    case Opcode::bcl:
    case Opcode::bcla:
    case Opcode::bclr:
    case Opcode::bclrl:
    case Opcode::bcctr:
    case Opcode::bcctrl:
    case Opcode::sc:
    case Opcode::tw:
    case Opcode::twi:
      return true;
    default:
      return false;
  }
}

bool IsInvalidOnXenon(int id);

void ExpandShortForm(ppc_insn& insn);

int ResolveID(const ppc_insn& insn);

Opcode OpcodeOf(const powerpc_opcode* entry);

int LookupID(u32 code);

Opcode LookupOpcode(u32 code);

}  // namespace rex::codegen::detail
