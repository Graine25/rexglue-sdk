/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// Declarations for register_write_command_processor_implement.h, included into
// the class body of each command processor that uses it. No include guard.

// Whole-file and range formatting disagree on the indent of a class-body
// fragment.
// clang-format off
virtual void WriteRegistersFromMem(u32 start_index, u32* base,
                                   u32 num_registers) override;

void WritePossiblySpecialRegistersFromMem(u32 start_index, u32* base,
                                          u32 num_registers);
template <u32 register_lower_bound, u32 register_upper_bound>
REX_FORCEINLINE void WriteRegisterRangeFromMem_WithKnownBound(
    u32 start_index, u32* base, u32 num_registers);
REX_FORCEINLINE
virtual void WriteRegisterRangeFromRing(rex::memory::RingBuffer* ring, u32 base,
                                        u32 num_registers) override;
template <u32 register_lower_bound, u32 register_upper_bound>
REX_FORCEINLINE void WriteRegisterRangeFromRing_WithKnownBound(
    rex::memory::RingBuffer* ring, u32 base, u32 num_registers);

REX_NOINLINE
void WriteRegisterRangeFromRing_WraparoundCase(rex::memory::RingBuffer* ring,
                                               u32 base,
                                               u32 num_registers);
REX_NOINLINE
void WriteOneRegisterFromRing(u32 base, u32 num_registers);

REX_FORCEINLINE
void WriteALURangeFromRing(rex::memory::RingBuffer* ring, u32 base,
                           u32 num_registers);

REX_FORCEINLINE
void WriteFetchRangeFromRing(rex::memory::RingBuffer* ring, u32 base,
                             u32 num_registers);

REX_FORCEINLINE
void WriteBoolRangeFromRing(rex::memory::RingBuffer* ring, u32 base,
                            u32 num_registers);

REX_FORCEINLINE
void WriteLoopRangeFromRing(rex::memory::RingBuffer* ring, u32 base,
                            u32 num_registers);

REX_FORCEINLINE
void WriteREGISTERSRangeFromRing(rex::memory::RingBuffer* ring, u32 base,
                                 u32 num_registers);

REX_FORCEINLINE
void WriteALURangeFromMem(u32 start_index, u32* base,
                          u32 num_registers);

REX_FORCEINLINE
void WriteFetchRangeFromMem(u32 start_index, u32* base,
                            u32 num_registers);

REX_FORCEINLINE
void WriteBoolRangeFromMem(u32 start_index, u32* base,
                           u32 num_registers);

REX_FORCEINLINE
void WriteLoopRangeFromMem(u32 start_index, u32* base,
                           u32 num_registers);

REX_FORCEINLINE
void WriteREGISTERSRangeFromMem(u32 start_index, u32* base,
                                u32 num_registers);

// Defined by the backend. Each records what a write to its range makes
// outdated and copies the big-endian values into the register file. A range
// never crosses into another one and is never empty.
// Float constants.
REX_FORCEINLINE
void WriteShaderConstantsFromMem(u32 start_index, u32* base,
                                 u32 num_registers);
// Bool and loop constants.
REX_FORCEINLINE
void WriteBoolLoopFromMem(u32 start_index, u32* base,
                          u32 num_registers);
// Fetch constants.
REX_FORCEINLINE
void WriteFetchFromMem(u32 start_index, u32* base,
                       u32 num_registers);
// Everything else that has no special write handling in the base class.
REX_FORCEINLINE
void WriteRegularRegistersFromMem(u32 start_index, u32* base,
                                  u32 num_registers);
// clang-format on
