/**
 * @file        codegen/ppc/instruction.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include "opcode.h"

#include <bitset>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <rex/types.h>

namespace rex::codegen::detail {

struct Instruction {
  u32 address = 0;
  be_u32 code{0};
  Opcode opcode = Opcode::kUnknown;
  InstrFormat format = InstrFormat::kUnknown;

  struct FormatI {
    u32 LI : 24;
    u32 AA : 1;
    u32 LK : 1;
    u32 primary_opcode : 6;

    i32 GetOffset() const {
      i32 val = static_cast<i32>(LI << 8) >> 6;
      return val;
    }
  };

  struct FormatB {
    u32 BD : 14;
    u32 AA : 1;
    u32 LK : 1;
    u32 BI : 5;
    u32 BO : 5;
    u32 primary_opcode : 6;

    i32 GetOffset() const {
      i32 val = static_cast<i32>(BD << 18) >> 16;
      return val;
    }
  };

  struct FormatD {
    u32 d : 16;
    u32 RA : 5;
    u32 RT : 5;
    u32 primary_opcode : 6;

    i32 SIMM() const { return static_cast<i32>(static_cast<i16>(d)); }

    u32 UIMM() const { return static_cast<u32>(d); }

    u32 RS() const { return RT; }
  };

  struct FormatDS {
    u32 XO : 2;
    u32 DS : 14;
    u32 RA : 5;
    u32 RT : 5;
    u32 primary_opcode : 6;

    i32 GetDisplacement() const { return static_cast<i32>(static_cast<i16>(DS << 2)); }

    u32 RS() const { return RT; }
  };

  struct FormatX {
    u32 Rc : 1;
    u32 XO : 10;
    u32 RB : 5;
    u32 RA : 5;
    u32 RT : 5;
    u32 primary_opcode : 6;

    u32 RS() const { return RT; }
  };

  struct FormatXL {
    u32 LK : 1;
    u32 XO : 10;
    u32 unused : 5;
    u32 BI : 5;
    u32 BO : 5;
    u32 primary_opcode : 6;
  };

  struct FormatXFX {
    u32 unused : 1;
    u32 XO : 10;
    u32 SPR : 10;
    u32 RT : 5;
    u32 primary_opcode : 6;

    u32 GetSPRNum() const {
      u32 lower = (SPR >> 5) & 0x1F;
      u32 upper = SPR & 0x1F;
      return (upper << 5) | lower;
    }

    u32 RS() const { return RT; }
  };

  struct FormatXO {
    u32 Rc : 1;
    u32 XO : 9;
    u32 OE : 1;
    u32 RB : 5;
    u32 RA : 5;
    u32 RT : 5;
    u32 primary_opcode : 6;
  };

  struct FormatM {
    u32 Rc : 1;
    u32 ME : 5;
    u32 MB : 5;
    u32 SH : 5;
    u32 RA : 5;
    u32 RS : 5;
    u32 primary_opcode : 6;
  };

  struct FormatMD {
    u32 Rc : 1;
    u32 XO : 3;
    u32 mb : 6;
    u32 sh : 6;
    u32 RA : 5;
    u32 RS : 5;
    u32 primary_opcode : 6;
  };

  struct FormatA {
    u32 Rc : 1;
    u32 XO : 5;
    u32 FRC : 5;
    u32 FRB : 5;
    u32 FRA : 5;
    u32 FRT : 5;
    u32 primary_opcode : 6;
  };

  struct FormatVA {
    u32 XO : 6;
    u32 VRC : 5;
    u32 VRB : 5;
    u32 VRA : 5;
    u32 VRT : 5;
    u32 primary_opcode : 6;

    u32 VD() const { return VRT; }
  };

  struct FormatVX {
    u32 XO : 11;
    u32 VRB : 5;
    u32 VRA : 5;
    u32 VRT : 5;
    u32 primary_opcode : 6;

    u32 UIMM() const { return VRA; }
    i32 SIMM() const { return static_cast<i32>(static_cast<i8>(VRA << 3) >> 3); }
    u32 VD() const { return VRT; }
  };

  struct FormatVXR {
    u32 XO : 10;
    u32 Rc : 1;
    u32 VRB : 5;
    u32 VRA : 5;
    u32 VRT : 5;
    u32 primary_opcode : 6;

    u32 VD() const { return VRT; }
  };

  struct FormatVMX128 {
    u32 XO : 6;
    u32 VRC : 5;
    u32 VRB : 5;
    u32 VRA : 5;
    u32 VRT : 5;
    u32 primary_opcode : 6;

    u32 VD() const { return VRT; }
  };

  union {
    FormatI I;
    FormatB B;
    FormatD D;
    FormatDS DS;
    FormatX X;
    FormatXL XL;
    FormatXFX XFX;
    FormatXO XO;
    FormatM M;
    FormatMD MD;
    FormatA A;
    FormatVA VA;
    FormatVX VX;
    FormatVXR VXR;
    FormatVMX128 VMX128;
    u32 raw;
  };

  static i32 GetIOffset(u32 instr) {
    return static_cast<i32>(((instr & 0x3FFFFFC) ^ 0x2000000) - 0x2000000);
  }

  static i32 GetBOffset(u32 instr) {
    return static_cast<i32>(((instr & 0xFFFC) ^ 0x8000) - 0x8000);
  }

  std::optional<u32> branch_target;

  bool IsBranch() const;

  bool IsCall() const;

  bool IsReturn() const;

  bool IsConditional() const;

  bool IsTrapAlways() const;

  bool IsBranchAlways() const;
};

struct RegisterEffects {
  u32 gpr_use = 0;
  u32 gpr_def = 0;
  u32 fpr_use = 0;
  u32 fpr_def = 0;
  std::bitset<128> vr_use;
  std::bitset<128> vr_def;
  bool frame_store = false;
  bool frame_load = false;
  bool zeroes = false;
};

Instruction DecodeInstruction(u32 address, u32 code);

RegisterEffects GetRegisterEffects(const Instruction& instr);

bool IsFrameAllocation(const Instruction& instr);

bool IsCallerFrameSpill(const Instruction& instr);

}  // namespace rex::codegen::detail
