/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// Register range writes shared by the D3D12 and Vulkan command processors. A
// run of registers is split where the ranges a backend tracks begin and end.
// Each piece is byte-swapped into the register file in one copy.
//
// Included into each backend's source file inside its namespace, with
// COMMAND_PROCESSOR defined as the class and
// register_write_command_processor_declare.h included in the class body. The
// backend defines the four functions that header lists last. No include guard.

void COMMAND_PROCESSOR::WriteRegistersFromMem(u32 start_index, u32* base, u32 num_registers) {
  WriteRegisterRangeFromMem_WithKnownBound<0, 0xFFFF>(start_index, base, num_registers);
}

void COMMAND_PROCESSOR::WriteALURangeFromRing(rex::memory::RingBuffer* ring, u32 base,
                                              u32 num_registers) {
  WriteRegisterRangeFromRing_WithKnownBound<
      std::to_underlying(xenos::Register::SHADER_CONSTANT_000_X),
      std::to_underlying(xenos::Register::SHADER_CONSTANT_FETCH_00_0)>(
      ring, base + std::to_underlying(xenos::Register::SHADER_CONSTANT_000_X), num_registers);
}

void COMMAND_PROCESSOR::WriteFetchRangeFromRing(rex::memory::RingBuffer* ring, u32 base,
                                                u32 num_registers) {
  WriteRegisterRangeFromRing_WithKnownBound<0x4800, 0x5002>(ring, base + 0x4800, num_registers);
}

REX_FORCEINLINE
void COMMAND_PROCESSOR::WriteBoolRangeFromRing(rex::memory::RingBuffer* ring, u32 base,
                                               u32 num_registers) {
  WriteRegisterRangeFromRing_WithKnownBound<0x4900, 0x5002>(ring, base + 0x4900, num_registers);
}

REX_FORCEINLINE
void COMMAND_PROCESSOR::WriteLoopRangeFromRing(rex::memory::RingBuffer* ring, u32 base,
                                               u32 num_registers) {
  WriteRegisterRangeFromRing_WithKnownBound<0x4908, 0x5002>(ring, base + 0x4908, num_registers);
}

REX_FORCEINLINE
void COMMAND_PROCESSOR::WriteREGISTERSRangeFromRing(rex::memory::RingBuffer* ring, u32 base,
                                                    u32 num_registers) {
  WriteRegisterRangeFromRing_WithKnownBound<0x2000, 0x2000 + 0x800>(ring, base + 0x2000,
                                                                    num_registers);
}

REX_FORCEINLINE
void COMMAND_PROCESSOR::WriteALURangeFromMem(u32 start_index, u32* base, u32 num_registers) {
  WriteRegisterRangeFromMem_WithKnownBound<
      std::to_underlying(xenos::Register::SHADER_CONSTANT_000_X),
      std::to_underlying(xenos::Register::SHADER_CONSTANT_FETCH_00_0)>(start_index + 0x4000, base,
                                                                       num_registers);
}

REX_FORCEINLINE
void COMMAND_PROCESSOR::WriteFetchRangeFromMem(u32 start_index, u32* base, u32 num_registers) {
  WriteRegisterRangeFromMem_WithKnownBound<0x4800, 0x5002>(start_index + 0x4800, base,
                                                           num_registers);
}

REX_FORCEINLINE
void COMMAND_PROCESSOR::WriteBoolRangeFromMem(u32 start_index, u32* base, u32 num_registers) {
  WriteRegisterRangeFromMem_WithKnownBound<0x4900, 0x5002>(start_index + 0x4900, base,
                                                           num_registers);
}

REX_FORCEINLINE
void COMMAND_PROCESSOR::WriteLoopRangeFromMem(u32 start_index, u32* base, u32 num_registers) {
  WriteRegisterRangeFromMem_WithKnownBound<0x4908, 0x5002>(start_index + 0x4908, base,
                                                           num_registers);
}

REX_FORCEINLINE
void COMMAND_PROCESSOR::WriteREGISTERSRangeFromMem(u32 start_index, u32* base, u32 num_registers) {
  WriteRegisterRangeFromMem_WithKnownBound<0x2000, 0x2000 + 0x800>(start_index + 0x2000, base,
                                                                   num_registers);
}
/*
wraparound rarely happens, so its best to hoist this out of
writeregisterrangefromring, and structure the two functions so that this can be
tail called
*/
REX_NOINLINE
void COMMAND_PROCESSOR::WriteRegisterRangeFromRing_WraparoundCase(rex::memory::RingBuffer* ring,
                                                                  u32 base, u32 num_registers) {
  // we already brought it into L2 earlier
  memory::RingBuffer::ReadRange range =
      ring->BeginPrefetchedRead<swcache::PrefetchTag::Level1>(num_registers * sizeof(u32));

  u32 num_regs_firstrange = static_cast<u32>(range.first_length / sizeof(u32));

  COMMAND_PROCESSOR::WriteRegistersFromMem(
      base, reinterpret_cast<u32*>(const_cast<u8*>(range.first)), num_regs_firstrange);

  COMMAND_PROCESSOR::WriteRegistersFromMem(base + num_regs_firstrange,
                                           reinterpret_cast<u32*>(const_cast<u8*>(range.second)),
                                           num_registers - num_regs_firstrange);

  ring->EndRead(range);
}
void COMMAND_PROCESSOR::WriteRegisterRangeFromRing(rex::memory::RingBuffer* ring, u32 base,
                                                   u32 num_registers) {
  memory::RingBuffer::ReadRange range = ring->BeginRead(num_registers * sizeof(u32));

  REX_LIKELY_IF(!range.second) {
    WriteRegistersFromMem(base, reinterpret_cast<u32*>(const_cast<u8*>(range.first)),
                          num_registers);

    ring->EndRead(range);
  }
  else {
    return WriteRegisterRangeFromRing_WraparoundCase(ring, base, num_registers);
  }
}

void COMMAND_PROCESSOR::WritePossiblySpecialRegistersFromMem(u32 start_index, u32* base,
                                                             u32 numregs) {
  u32 end = numregs + start_index;
  for (u32 index = start_index; index < end; ++index, ++base) {
    u32 value = rex::memory::load_and_swap<u32>(base);

    register_file_->values[index] = value;

    unsigned expr = 0;

    expr |= (index - std::to_underlying(xenos::Register::SCRATCH_REG0) < 8);

    expr |= (index == std::to_underlying(xenos::Register::COHER_STATUS_HOST));

    expr |= ((index - std::to_underlying(xenos::Register::DC_LUT_RW_INDEX)) <=
             (std::to_underlying(xenos::Register::DC_LUT_30_COLOR) -
              std::to_underlying(xenos::Register::DC_LUT_RW_INDEX)));

    if (expr == 0) {
    } else {
      HandleSpecialRegisterWrite(index, value);
    }
  }
}
template <u32 register_lower_bound, u32 register_upper_bound>
REX_FORCEINLINE void COMMAND_PROCESSOR::WriteRegisterRangeFromMem_WithKnownBound(
    u32 start_index, u32* base, u32 num_registers) {
  LogRegisterSets(start_index, base, num_registers);
  // Registers past the end of the register file are dropped.
  u32 end = std::min(start_index + num_registers, u32(xenos::RegisterFile::kRegisterCount));
  if (start_index >= end) {
    return;
  }
  u32 current_index = start_index;

  auto get_end_before_qty = [&end, &current_index](u32 regnum) {
    return std::min<u32>(regnum, end) - current_index;
  };
#define REGULAR_WRITE_CALLBACK(s, e, i, b, n) WriteRegularRegistersFromMem(i, b, n)
#define WRITE_FETCH_CONSTANTS_CALLBACK(str, er, ind, b, n) WriteFetchFromMem(ind, b, n)
#define SPECIAL_REG_RANGE_CALLBACK(str, edr, ind, bs, n) \
  WritePossiblySpecialRegistersFromMem(ind, bs, n)
#define WRITE_SHADER_CONSTANTS_CALLBACK(start_range, end_range, index, base, n) \
  WriteShaderConstantsFromMem(index, base, n)
#define WRITE_BOOL_LOOP_CALLBACK(s, e, i, b, n) WriteBoolLoopFromMem(i, b, n)

#define DO_A_RANGE(start_range, end_range, cb)                                             \
  if constexpr (start_range >= register_lower_bound || end_range > register_lower_bound) { \
    if (current_index < (end_range)) {                                                     \
      u32 ntowrite = get_end_before_qty(end_range);                                        \
      cb((start_range), (end_range), current_index, base, ntowrite);                       \
      current_index += ntowrite;                                                           \
      base += ntowrite;                                                                    \
    }                                                                                      \
    if (current_index >= end) {                                                            \
      return;                                                                              \
    }                                                                                      \
  }

#define REFRESH_MSVC_RANGE()

  DO_A_RANGE(0, std::to_underlying(xenos::Register::SCRATCH_REG0), REGULAR_WRITE_CALLBACK);
  REFRESH_MSVC_RANGE();
  DO_A_RANGE(std::to_underlying(xenos::Register::SCRATCH_REG0),
             std::to_underlying(xenos::Register::DC_LUT_30_COLOR) + 1, SPECIAL_REG_RANGE_CALLBACK);
  REFRESH_MSVC_RANGE();
  DO_A_RANGE(std::to_underlying(xenos::Register::DC_LUT_30_COLOR) + 1,
             std::to_underlying(xenos::Register::SHADER_CONSTANT_000_X), REGULAR_WRITE_CALLBACK);
  REFRESH_MSVC_RANGE();
  DO_A_RANGE(std::to_underlying(xenos::Register::SHADER_CONSTANT_000_X),
             std::to_underlying(xenos::Register::SHADER_CONSTANT_FETCH_00_0),
             WRITE_SHADER_CONSTANTS_CALLBACK);
  REFRESH_MSVC_RANGE();
  DO_A_RANGE(std::to_underlying(xenos::Register::SHADER_CONSTANT_FETCH_00_0),
             std::to_underlying(xenos::Register::SHADER_CONSTANT_FETCH_31_5) + 1,
             WRITE_FETCH_CONSTANTS_CALLBACK);
  REFRESH_MSVC_RANGE();
  DO_A_RANGE(std::to_underlying(xenos::Register::SHADER_CONSTANT_BOOL_000_031),
             std::to_underlying(xenos::Register::SHADER_CONSTANT_LOOP_31) + 1,
             WRITE_BOOL_LOOP_CALLBACK);
  REFRESH_MSVC_RANGE();
  DO_A_RANGE(std::to_underlying(xenos::Register::SHADER_CONSTANT_LOOP_31) + 1, 65536,
             REGULAR_WRITE_CALLBACK);

#undef REFRESH_MSVC_RANGE
#undef DO_A_RANGE
#undef WRITE_BOOL_LOOP_CALLBACK
#undef WRITE_SHADER_CONSTANTS_CALLBACK
#undef SPECIAL_REG_RANGE_CALLBACK
#undef WRITE_FETCH_CONSTANTS_CALLBACK
#undef REGULAR_WRITE_CALLBACK
}
template <u32 register_lower_bound, u32 register_upper_bound>
REX_FORCEINLINE void COMMAND_PROCESSOR::WriteRegisterRangeFromRing_WithKnownBound(
    rex::memory::RingBuffer* ring, u32 base, u32 num_registers) {
  memory::RingBuffer::ReadRange range = ring->BeginRead(num_registers * sizeof(u32));

  REX_LIKELY_IF(!range.second) {
    WriteRegisterRangeFromMem_WithKnownBound<register_lower_bound, register_upper_bound>(
        base, reinterpret_cast<u32*>(const_cast<u8*>(range.first)), num_registers);

    ring->EndRead(range);
  }
  else {
    return WriteRegisterRangeFromRing_WraparoundCase(ring, base, num_registers);
  }
}
REX_NOINLINE
void COMMAND_PROCESSOR::WriteOneRegisterFromRing(u32 base, u32 num_registers) {
  auto read =
      reader_.BeginPrefetchedRead<swcache::PrefetchTag::Level1>(num_registers * sizeof(u32));

  u32 first_length = read.first_length / sizeof(u32);

  for (u32 i = 0; i < first_length; ++i) {
    COMMAND_PROCESSOR::WriteRegister(
        base, rex::memory::load_and_swap<u32>(read.first + (sizeof(u32) * i)));
  }

  REX_UNLIKELY_IF(read.second) {
    u32 second_length = read.second_length / sizeof(u32);

    for (u32 i = 0; i < second_length; ++i) {
      COMMAND_PROCESSOR::WriteRegister(
          base, rex::memory::load_and_swap<u32>(read.second + (sizeof(u32) * i)));
    }
  }
  reader_.EndRead(read);
}
