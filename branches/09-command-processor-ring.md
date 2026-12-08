# perf/command-processor-ring

Plan items #17 and #19. The goal is to make register runs cheaper and to publish the PM4 read pointer more often while a burst drains.

## What it does

`WriteRegistersFromMem` used to make one virtual `WriteRegister` call per register. Type 0 and SET_CONSTANT runs all went that way. The branch now copies plain registers in bulk with `copy_and_swap`. It calls `WriteRegister` only for registers with side effects (scratch, COHER_STATUS_HOST, DC_LUT) and for shader constants, which backends hook one register at a time. Extended registers past the register file still go one by one. Word scans over two lazily built bitmaps find the per-register entries and the unknown ones. Unknown registers in a bulk segment are copied and still warn, with the same key and text as before.

On the ring side, the read pointer was stored once per burst, and `read_ptr_update_freq_` used the wrong unit and was never read. The branch now publishes the read pointer at packet boundaries every RB_BLKSZ block, with a stride of `(1 << min(log2, 19)) * 2` dwords. It also publishes before a WAIT_REG_MEM starts to wait, so a guest that waits for ring space cannot deadlock against the wait. Two new counters track write-backs and burst dwords.

## Commits

| # | SHA | Subject |
|---|---|---|
| C1 | a87a87b1 | test(gpu): add register run tests on a test command processor |
| C2 | 4f51c3f7 | perf(gpu): write register runs in bulk between registers with side effects |
| C3 | f85fc963 | feat(gpu): count PM4 read pointer write-backs and burst dwords |
| C4 | fe2f9d25 | fix(gpu): publish the PM4 read pointer every RB_BLKSZ block |
| C5 | 76e5c887 | fix(gpu): publish the PM4 read pointer before a WAIT_REG_MEM waits |

## Differs from the plan

- A WAIT_REG_MEM inside an indirect buffer publishes the start of the INDIRECT_BUFFER packet, not the primary reader offset. By then the primary reader is past that packet, but the list still runs from guest memory, so the guest must not reuse it yet. A review caught this.
- The tail-WAIT test (the write-back equals the write pointer while the CP is blocked) was added now. Drop it if the maintainer rejects publishing before a wait.
- The C4 re-init test calls only `InitializeRingBuffer`. A call to Enable would store the pointer itself and hide a missing reset of `read_ptr_published_`.
- The ring-wrap test checks one exact list of write-back values instead of separate property checks.
- The fixed-run test also checks that the handlers ran: gamma table and PWL callbacks, and the scratch stores.
- The `pm4_burst_dwords` docs row says it counts primary ring dwords only.
- Tests that check stores in the first burst wait for Enable's own store before they set the write pointer. Without this, a burst could run with write-back still off.
- Nothing was skipped.

## Tests

- `register_run_test.cpp`: bulk writes must match a one-register-at-a-time reference loop. It runs fixed cases (context, scratch, COHER, DC_LUT, constant edges, the end of the register file) and 2000 seeded random runs. It compares the register file, extended registers, gamma tables, scratch stores and constant dirty bits.
- The same file checks the `WriteRegister` call counts for runs 0x2300-0x2326, 0x0570-0x058F and 0x47FC-0x4803. They are 0, 8 and 8. Before C2 they were 39, 32 and 8. It also has a `[register_run][benchmark]` case.
- `xenos_base_test.cpp`, C4: write-back steps at block log2 4, across the ring end, and after a ring re-init. These three failed before the fix. A fourth case checks that a burst shorter than a block (log2 6) still gives one write-back, as before.
- `xenos_base_test.cpp`, C5: a deadlock repro, a WAIT at the ring tail, and a WAIT inside an indirect buffer. Each test failed before its fix.

## Review focus

- `command_processor.cpp`, `WriteRegistersFromMem`: run order is kept, and the split at `kRegisterCount` sends extended registers one by one. The copy is no longer volatile. The reason given is that the WAIT_REG_MEM poll rereads after out-of-line calls, and guest MMIO access was never ordered anyway. Check that you agree.
- The per-register set in `GetRegisterRunMasks`: this is now a contract. A backend that hooks any other register in `WriteRegister` must add it there, or its hook stops firing for runs.
- `ExecutePrimaryBuffer`: the boundary check `((index - read_ptr_published_) & ring_mask) >= read_ptr_update_freq_` assumes a power-of-two ring. Also check the reset of `read_ptr_published_` in `InitializeRingBuffer`.
- `ExecutePacketType3_WAIT_REG_MEM`: the publish on the first failed poll, the `primary_reader_` and `primary_packet_start_` choice, and the guest-visible effect. At a tail WAIT, the read pointer equals the write pointer while the CP is still blocked.
- `EnableReadPointerWriteBack`: the new stride unit (RB_BLKSZ is log2 of quadwords, capped at 19).

## Still open

- Measurements: none of the real A/B runs are done yet.
  - #17: a Release rextest A/B (A = a87a87b1, B = 4f51c3f7).
  - #17: a RelWithDebInfo counters A/B on the XDK samples, on Vulkan and D3D12, for `frame_time_us` and `cp_idle_us`.
  - #19: a counters A/B for `pm4_read_ptr_writebacks` and frame time (A = f85fc963, B = 76e5c887).
- The only numbers so far are a RelWithDebInfo smoke run of the rextest benchmark with 5 samples:

| Run | Before | After |
|---|---|---|
| 0x2300-0x2326 | 95 ns | 10.6 ns |
| 0x2000-0x203F | 342 ns | 298 ns |
| 0x2000-0x23FF | 6.0 us | 5.0 us |
| Scratch run | 130 ns | 134 ns |

- The full-context-block gain is small. 853 of its 1024 registers are unknown, and `OncePerKey::IsFirst` does an atomic fetch_or for each one. A relaxed load first would help, but that is a separate change.
- Maintainer decisions:
  - Whether command processor edits are accepted at all.
  - Whether #19 goes in a later phase or a fix PR. C3-C5 cherry-pick cleanly.
  - Whether to keep publishing before a wait, including the tail-wait and indirect-buffer behavior.
  - Whether the inline warning for bulk-copied unknown registers is acceptable.
  - Whether to split mixed runs at constant-range edges so backends take the constants in bulk.
- Mac: no runs yet.
- Unverified:
  - Whether D3D context runs come as whole blocks or sparse. This needs a local check on the samples.
  - Whether Xenia edge uses the same stride formula.
- Your call: add a `pm4_bursts` counter?
- Full suite at the tip: 2724 cases, 2707 passed, 15 skipped, 2 failed. The test notes call the 2 failures expected but do not name them. They look like the known `counter_test.cpp` flake, but that is my guess. Two cases there need a free counter slot and fail when random order runs the full-table case first. This branch raises counter slot use to 44 of 64.
