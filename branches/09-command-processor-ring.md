# perf/command-processor-ring

Plan items #17 and #19. The goal is to make register runs cheaper and to publish the PM4 read pointer more often while a burst drains.

## What it does

`WriteRegistersFromMem` used to make one virtual `WriteRegister` call per register. Type 0 and SET_CONSTANT runs all went that way. The branch now copies plain registers in bulk with `copy_and_swap`. It calls `WriteRegister` only for registers with side effects (scratch, COHER_STATUS_HOST, DC_LUT) and for shader constants, which backends hook one register at a time. Extended registers past the register file still go one by one. Word scans over two lazily built bitmaps find the per-register entries and the unknown ones. Unknown registers in a bulk segment are copied and still warn, with the same key and text as before.

On the ring side, the read pointer was stored once per burst, and `read_ptr_update_freq_` used the wrong unit and was never read. The branch now publishes the read pointer at packet boundaries every RB_BLKSZ block, with a stride of `(1 << min(log2, 19)) * 2` dwords. It also publishes before a WAIT_REG_MEM starts to wait, so a guest that waits for ring space cannot deadlock against the wait. Two new counters track write-backs and burst dwords.

## Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

| Item | Edge commit | What was taken |
|---|---|---|
| #17 | [886a95ae0](https://github.com/has207/xenia-edge/commit/886a95ae0) [Vulkan] Write register runs in bulk | The idea, adapted. Here the bulk write lives in the shared base, not in one backend |
| #17 | [d2cdc9331](https://github.com/has207/xenia-edge/commit/d2cdc9331) [GPU] Move the D3D12 register run writes into shared includes | Reference only, not ported. The base does not split runs at constant-range edges |
| #17 | [e8059ed94](https://github.com/has207/xenia-edge/commit/e8059ed94) [D3D12] Bound the pieces of a split register run | Reference only. Its bug class does not arise here, but the `kRegisterCount` bound is kept |
| #19 | [29fcaeac3](https://github.com/has207/xenia-edge/commit/29fcaeac3) [GPU/PM4] Publish ring read pointer every RB_BLKSZ dwords not per burst | C4, adapted. Same stride formula as edge. Here the step counts from the last published pointer, which `InitializeRingBuffer` resets |
| #19 | none (new here) | C5, publish before a WAIT_REG_MEM waits, goes beyond edge |
| #19 | none (new here) | C3, the two pm4 counters |

## Commits

Base: 9c4591aa (bench/gpu-measurement).

| # | SHA | Subject |
|---|---|---|
| C1 | 14bcc0b5 | test(gpu): add register run tests on a test command processor |
| C2 | 3ebd0638 | perf(gpu): write register runs in bulk between registers with side effects |
| C3 | c01d0c6d | feat(gpu): count PM4 read pointer write-backs and burst dwords |
| C4 | 24c37f2b | fix(gpu): publish the PM4 read pointer every RB_BLKSZ block |
| C5 | a5e287a7 | fix(gpu): publish the PM4 read pointer before a WAIT_REG_MEM waits |

## Changes since the first push

All SHAs changed. Only C1 and C5 changed in content.

- C1: the GPU cases table in `running-benchmarks.md` has a new row for "register runs through WriteRegistersFromMem, one at a time and in bulk".
  - It says what each `old:` and `new:` row times (0x2300-0x2326, 0x2000-0x203F, 0x2000-0x23FF, 0x0570-0x058F).
  - It says the `old:` rows are a fixed reference, so only the `new:` rows should move.
  - It gives the filter `-DREXTEST_BENCHMARK_FILTER="[register_run][benchmark]"` and names the change it serves.
- C5: the WAIT_REG_MEM write-back test no longer starts a `std::thread` that it joins on the next line, and no longer uses a `std::atomic` flag. The wait now runs inline with `WaitFor`, then the two CHECKs run, then the gate is set.

## Differs from the plan

- A WAIT_REG_MEM inside an indirect buffer publishes the start of the INDIRECT_BUFFER packet, not the primary reader offset. By then the primary reader is past that packet, but the list still runs from guest memory, so the guest must not reuse it yet.
- The tail-WAIT test (the write-back equals the write pointer while the CP is blocked) was added now. Drop it if the maintainer rejects publishing before a wait.
- The C4 re-init test calls only `InitializeRingBuffer`. A call to Enable would store the pointer itself and hide a missing reset of `read_ptr_published_`.
- The ring-wrap test checks one exact list of write-back values instead of separate property checks.
- The fixed-run test also checks that the handlers ran: gamma table and PWL callbacks, and the scratch stores.
- The `pm4_burst_dwords` docs row says it counts primary ring dwords only.
- Tests that check stores in the first burst wait for Enable's own store before they set the write pointer. Without this, a burst could run with write-back still off.
- Nothing was skipped.

## Tests

- `register_run_test.cpp`: bulk writes must match a one-register-at-a-time reference loop. It runs fixed cases (context, scratch, COHER, DC_LUT, constant edges, the end of the register file) and 2000 seeded random runs. It compares the register file, extended registers, gamma tables, scratch stores and constant dirty bits.
- C2 adds a case to the same file that checks the `WriteRegister` call counts for runs 0x2300-0x2326, 0x0570-0x058F and 0x47FC-0x4803. They are 0, 8 and 8. Before C2 they were 39, 32 and 8. C1 also adds the `[register_run][benchmark]` case.
- `xenos_base_test.cpp`, C4: write-back steps at block log2 4, across the ring end, and after a ring re-init. These three failed before the fix. A fourth case checks that a burst shorter than a block (log2 6) still gives one write-back, as before.
- `xenos_base_test.cpp`, C5: a deadlock repro, a WAIT at the ring tail, and a WAIT inside an indirect buffer. Each test failed before its fix.

## Review focus

- `command_processor.cpp`, `WriteRegistersFromMem`: run order is kept, and the split at `kRegisterCount` sends extended registers one by one. The copy is no longer volatile. The reason given is that the WAIT_REG_MEM poll rereads after out-of-line calls, and guest MMIO access was never ordered anyway. Check that you agree.
- The per-register set in `GetRegisterRunMasks`: this is now a contract. A backend that hooks any other register in `WriteRegister` must add it there, or its hook stops firing for runs.
- `ExecutePrimaryBuffer`: the boundary check `((index - read_ptr_published_) & ring_mask) >= read_ptr_update_freq_` assumes a power-of-two ring. Also check the reset of `read_ptr_published_` in `InitializeRingBuffer`.
- `ExecutePacketType3_WAIT_REG_MEM`: the publish on the first failed poll, the `primary_reader_` and `primary_packet_start_` choice, and the guest-visible effect. At a tail WAIT, the read pointer equals the write pointer while the CP is still blocked.
- `EnableReadPointerWriteBack`: the new stride unit (RB_BLKSZ is log2 of quadwords, capped at 19).

## Benchmark on Mac and Linux

Mac is mac-arm64 (MoltenVK). Linux is linux-amd64 (Vulkan).

| Step | Commit |
|---|---|
| base | 9c4591aa |
| C1 tests and benchmark case | 14bcc0b5 |
| C2 #17 bulk register runs | 3ebd0638 |
| C3 pm4 counters | c01d0c6d |
| C4 write-back every RB_BLKSZ | 24c37f2b |
| C5 write-back before WAIT_REG_MEM | a5e287a7 |

No commit is Windows-only or D3D12-only. C1 adds tests and docs only. C2 to C5 change shared command processor code. Vulkan sends non-constant runs to the base `WriteRegistersFromMem`, so #17 runs on both machines. D3D12 also falls back to it, but that can only be checked on Windows.

0. Tests first. At a5e287a7 on each machine, in Debug or RelWithDebInfo, run `unit_tests "[register_run]"` and `unit_tests "[gpu][xenos]"`. All cases should pass. Only the known `counter_test` random-order flake may fail.
1. #17 Release micro-benchmark (main figure).
   - A = 14bcc0b5, B = 3ebd0638, each in its own worktree.
   - Configure: `cmake --fresh --preset mac-arm64 -DREXTEST_BENCHMARK_FILTER="[register_run][benchmark]"` (or `linux-amd64`).
   - Run: `cmake --build out/build/<preset> --config Release --target rextest_benchmark_all`.
   - Take 5 runs each, alternating A, B, A, B. On the Mac, keep the default 100 ms warm-up, turn Low Power Mode off and stay on AC power.
   - Compare: `python tools/bench_compare.py rextest --a "<A>/out/build/<preset>/rextest/rextest-benchmark-14bcc0b*-Release-*.csv" --b "<B>/out/build/<preset>/rextest/rextest-benchmark-3ebd0638*-Release-*.csv" --filter "register runs"`.
   - The CSV name holds `git rev-parse --short`, which may be 7 or 8 characters, hence the `*` after the SHA.
   - The A/B rows are the four `new:` rows. At A they still run the old loop. Expect a large gain on 0x2300-0x2326, a small one on 0x2000-0x203F and 0x2000-0x23FF, and about no change on the scratch row.
   - The `old:` rows are a control and should say "no regression". The `baseline: an empty call` row is the busy-machine check.
2. #17 end to end (counters, optional).
   - A = 14bcc0b5, B = 3ebd0638, both RelWithDebInfo.
   - Driver: `--gpu.driver=vulkan --gpu.vulkan.render_target_path=fbo`. MoltenVK has only fbo. On Linux, add fsi if the driver offers it.
   - Settings: the docs launch settings, plus `--perf.wait_timing=true` on both A and B.
   - Counters: `frame_time_us` (median and p99), `cp_idle_us` and `gpu_wait_us`. CP work per frame is about `frame_time_us - cp_idle_us - gpu_wait_us`. `draw_calls` and `vertices_processed` must be equal.
   - Compare: `python tools/bench_compare.py counters --a ... --b ...`.
   - Expect only a small effect, and none on a GPU-bound scene.
3. #19 read pointer write-back (counters only, no rextest case).
   - A = c01d0c6d, B = a5e287a7, both RelWithDebInfo. Do not use an A older than c01d0c6d: it lacks the pm4 counters.
   - To split the two fixes: C4 is 24c37f2b against c01d0c6d, and C5 is a5e287a7 against 24c37f2b.
   - Same driver and settings as step 2, including `--perf.wait_timing=true`.
   - `pm4_read_ptr_writebacks`: about 1 per burst at A, higher at B by design.
   - `pm4_burst_dwords`: about the same for A and B.
   - `frame_time_us` and `cp_idle_us`: no regression at B.
   - Compare: `bench_compare.py counters --a ... --b ... --target pm4_read_ptr_writebacks --metric total:pm4_read_ptr_writebacks`.
   - A "slower" verdict on that counter is expected, because it rises by design. The frame-time verdict decides.
   - If `pm4_read_ptr_writebacks` stays 0, the title never enabled write-back. Pick another scene.
4. Report B/A ratios and verdicts per machine. Never compare absolute figures across machines.

## Still open

- Platforms: built and tested only on Windows x64 (clang-cl, MSVC STL). `unit_tests` (`register_run_test.cpp`, `xenos_base_test.cpp`) and the shared command processor code still need to compile and pass on macOS arm64 (Apple clang, libc++, 16 KiB pages) and Linux x64 (clang, libstdc++). The changes since the first push only removed test code and edited docs, so it adds no new portability risk.
- Measurements: the `[register_run][benchmark]` `old:`/`new:` figures for C1 against C2, and the `pm4_read_ptr_writebacks` and `pm4_burst_dwords` counters, still need to be recorded on Mac and Linux. The #17 end-to-end counter A/B on Vulkan and D3D12 is also still to do.
- The only numbers so far are a Windows RelWithDebInfo smoke run of the rextest benchmark with 5 samples:

| Run | Before | After |
|---|---|---|
| 0x2300-0x2326 | 95 ns | 10.6 ns |
| 0x2000-0x203F | 342 ns | 298 ns |
| 0x2000-0x23FF | 6.0 us | 5.0 us |
| Scratch run | 130 ns | 134 ns |

- The full-context-block gain is small. 853 of its 1024 registers are unknown, and `OncePerKey::IsFirst` does an atomic fetch_or for each one. A relaxed load first would help, but that is a separate change.
- The C5 test now waits inline on the main thread, for up to 2 s. On a slow CI runner it depends on the `WaitFor` timeout, as before.
- Maintainer decisions:
  - Whether command processor edits are accepted at all.
  - Whether #19 goes in a later phase or a fix PR. C3-C5 cherry-pick cleanly.
  - Whether to keep publishing before a wait, including the tail-wait and indirect-buffer behavior.
  - Whether the inline warning for bulk-copied unknown registers is acceptable.
  - Whether to split mixed runs at constant-range edges so backends take the constants in bulk.
  - Whether a docs row that gives a per-case filter is wanted upstream, or only the table row.
- Unverified: whether D3D context runs come as whole blocks or sparse. This needs a local check.
- Open question: add a `pm4_bursts` counter?
- Counter slots: this branch raises counter slot use to 44 of 64.
