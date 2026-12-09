# perf/memory-invalidation

Items #20 and #25: make CPU write invalidation of shared memory exact as an option, and stop the kernel from missing writes to physical pages that were never armed.

## What it does

On a CPU write fault, `SharedMemory::OnPhysicalWrite` widens the range to the nearest GPU-written pages in its 64-page block. Every watch in that window fires, and every page in it is uploaded again when next used.

A new setting, `gpu.xenos.exact_write_invalidation`, makes a fault invalidate only the pages it wrote. It is off by default and needs a restart.

A new counter, `shared_memory_write_faults`, counts the CPU write faults that reach shared memory, so the cost can be measured.

The kernel half is a correctness fix that applies at default settings. Before this branch, a page that was read only when it became valid had no watch. If that page was later made writable, decommitted or released and then rewritten, the listeners never ran. Textures and index conversions then stayed stale, and the frame-end refresh does not fix them.

- Decommit and Release now call the listeners even for unwatched pages.
- Protect to writable now arms pages that were watched while not writable, so GPU-written data in them stays valid until a real CPU write.
- CopyToPhysical calls the listeners for those pages too.
- Protect to Read|WriteCombine now counts as writable.

## Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

**#20**
- [dc137beae](https://github.com/has207/xenia-edge/commit/dc137beae) [GPU] Invalidate only written pages on a CPU write to shared memory
- Adapted: ported as the opt-in `gpu.xenos.exact_write_invalidation` setting. Edge deletes the widening block outright.

**#25**
- [aed81ca93](https://github.com/has207/xenia-edge/commit/aed81ca93) [Memory] Rework guest access resolution and unwatched invalidation
  - Unwatched invalidation part only: the `invalidate_unwatched` parameter and the writable check for write-combine.
  - The writable check is written as `ToPageAccess(protect) == kReadWrite`, not edge's `IsWritableProtect`, so write-combine without Read does not count.
  - Not ported: read watches, data providers, system-page access resolution and the access violation change.
- [48718c13c](https://github.com/has207/xenia-edge/commit/48718c13c) [GPU/Memory] Remove watch-blind page refresh
  - Reference only, not ported. The per-frame refresh stays behind `clear_memory_page_state`.
- [54f63c6f3](https://github.com/has207/xenia-edge/commit/54f63c6f3) [GPU/UI] Default clear_memory_page_state to false and update UI
  - Default flip, not ported. It is a maintainer decision.
- New here, no edge commit:
  - 9f2c6bed, arming pages watched while not writable.
  - 750fd031, the host page protect change.
  - d5af7f41, the CopyToPhysical fix.

## Commits

| SHA | Subject |
|---|---|
| cacefa3c | feat(gpu): count the CPU write faults that reach shared memory |
| d3413994 | perf(gpu): let shared memory invalidate only the pages a CPU write touches |
| 95e8d0d8 | test(gpu): time a watched block write with exact invalidation |
| 184623cd | feat(gpu): add the gpu.xenos.exact_write_invalidation setting |
| e4b392fd | test(kernel): time physical heap protect, decommit and release with an invalidation callback |
| d4e7c808 | fix(kernel): invalidate a physical range protected to write-combine |
| 3dd11108 | fix(kernel): invalidate unwatched pages on a physical decommit and release |
| 750fd031 | fix(kernel): keep watched host pages read only when a protect makes their page writable |
| 9f2c6bed | fix(kernel): arm a page watched while not writable when a protect makes it writable |
| d5af7f41 | fix(kernel): call the write listeners for a copy to physical pages watched while not writable |

The base is 9c4591aa, the tip of `bench/gpu-measurement`.

A cleanup changed only comments and docs, in `heap.h`, `memory.cpp` and the driver context page. It moved four SHAs:

- 3dd11108 was 30ffa3ed
- 750fd031 was 92ec6375
- 9f2c6bed was fd91c3d0
- d5af7f41 was e2b2e51f

The other SHAs are unchanged.

## Differs from the plan

- The write-combine condition is `ToPageAccess(protect) == kReadWrite`, not a bit test. WriteCombine without Read maps to no access, so it does not invalidate.
- Decommit and Release invalidate unwatched pages, but Protect does not. In the first version, Protect invalidated unwatched pages, and that dropped resolve and memexport output in read-only ranges. Protect now arms those pages instead (9f2c6bed).
- 750fd031 was not in the plan. It makes `ProtectLocked` keep watched host pages read only, so a page armed by 9f2c6bed is never host RW, not even for a moment. It also fixes an older bug: the other watched host pages of a 64 KiB guest page, outside the protected bytes, became RW.
- d5af7f41 was not in the plan. CopyToPhysical was a blind spot.
- The title context tests use a 64 KiB block in the 0xA0000000 view. The planned system heap block lands in the 0xE0000000 view, whose 0x1000 host offset breaks host page alignment on 16 KiB hosts.
- Nothing was skipped.

## Tests

- GPU: a fault widens to GPU-written pages unless exact invalidation is on. GPU-written data in a read-only range stays valid after a protect to RW and is dropped on the next CPU write.
- Heap: write-combine protect with and without Read, decommit and release of unwatched ranges, other watched host pages staying read only, and arming on protect to RW.
- Title context: protect arming through the real kernel, and a copy that calls the listeners once and then calls nothing on a second copy.
- Benchmarks: an exact-invalidation row for shared memory and three heap callback rows.
- The new tests for 750fd031, 9f2c6bed and d5af7f41 were confirmed to fail on each parent commit.
- Full unit_tests pass on Windows x64 at the tip, in declared and random order. Format and lint checks are clean.

## Review focus

- `src/kernel/memory.cpp`, `BaseHeap::ProtectLocked`:
  - The large-page path now protects per host page and merges runs. It applies to every heap whose pages are at least a host page.
  - A protect to RW makes one virtual `IsHostPageWriteWatched` call per host page.
  - `old_protect` comes from the first run only.
- `src/kernel/memory.cpp`, `PhysicalHeap::Protect` and `ArmPendingWatchesLocked`: arming before the host protect is what keeps armed pages read only. Check the lock order against the fault handler.
- `src/kernel/memory.cpp`, `EnableAccessCallbacks`:
  - The new `notify_on_write_enable` bit is set here, on all hosts, for committed pages that are read only or no access.
  - Small-page views now read `GetHostPageGuestAccess`. That switch only matters on 16 KiB hosts.
- `src/kernel/memory.cpp`, `TriggerCallbacksLocked`:
  - The early return now depends on `invalidate_unwatched` and on a listener being registered.
  - Unprotect runs only when something is watched.
  - The pending bit is cleared with the watch.
  - It returns `any_watched`.
- `include/rex/kernel/heap.h` and `include/rex/guest.h`: these are public header changes, and the listener doc contract changes.

## Benchmark on Mac and Linux

Build one worktree per commit, with `cmake --fresh --preset mac-arm64` or `linux-amd64`:

| Commit | Role |
|---|---|
| 9c4591aa | Base |
| cacefa3c | Counter only |
| 95e8d0d8 | #20 code plus the exact-invalidation row |
| e4b392fd | All of #20 with the setting, plus the heap callback rows. Same runtime as 184623cd. |
| d5af7f41 | Tip |
| d4e7c808, 3dd11108, 750fd031, 9f2c6bed | Optional, to isolate each #25 commit |

1. **Unit test gate.** Debug, at d5af7f41, on each OS.
   - Run unit_tests with `[kernel][physical]`, `[kernel][title_context]`, `[kernel][heap]` and `[gpu][xenos]`, then the full suite.
   - On the Mac this is the first run of the arming path on 16 KiB host pages, so do it before any timing.
2. **#20 Catch2.** Release, configured with `-DREXTEST_BENCHMARK_FILTER="[shared_memory][benchmark]"`.
   - A = 9c4591aa, B = 95e8d0d8. Do 5 alternating runs each, then run `bench_compare.py rextest`.
   - Expect "no regression" on every existing row. The fault path gains one flag test.
   - The row "64 one-page watches in one block, exact invalidation, then a write to page 0" exists only in B. It shows "rerun (0 vs 5)" and a missing warning. That is expected.
   - Instead, compare its mean_ns in the B CSVs with "64 one-page watches in one block, no GPU-written page, then a write to page 0". Exact invalidation fires 1 watch, widening fires 64.
3. **#25 Catch2.** Release, filter `[kernel][heap][benchmark]` (the case "heap lock cost").
   - A = e4b392fd, B = d5af7f41, 5 alternating runs each.
   - "PhysicalHeap::Protect of one 64KB range to read write with a callback, 10000 calls" times the per-host-page check from 750fd031 and the arming scan from 9f2c6bed. That is 16 host pages on Linux and 4 on the Mac.
   - "PhysicalHeap::Decommit of one 64KB range with a callback, 10000 calls" and "PhysicalHeap Alloc and Release of one 64KB range with a callback, 10000 pairs" are slower by design from 3dd11108 on. The callback now runs for unwatched ranges.
   - Read the WARN line "invalidation callbacks per call" in the console or the .xml. Protect stays at 0. Decommit and Release go from 0 at A to 1 at B.
   - The rows without a callback should show "no regression".
   - To isolate commits: A = 3dd11108, B = 750fd031 for the Protect row. A = e4b392fd, B = 3dd11108 for Decommit and Release.
4. **Counter smoke run.** RelWithDebInfo at d5af7f41, Vulkan, with the launch settings from the docs.
   - The CSV has the column shared_memory_write_faults.
   - It is above 0 once the title writes memory the GPU uses.
   - It is never above shared_memory_write_invalidations.
   - With `--gpu.xenos.exact_write_invalidation=true`, the .info file has the row setting.gpu.xenos.exact_write_invalidation.
5. **#20 end to end.** RelWithDebInfo, one build (e4b392fd or d5af7f41).
   - A = default settings, B = `--gpu.xenos.exact_write_invalidation=true`.
   - Run `bench_compare.py counters --vary gpu.xenos.exact_write_invalidation --metric total:shared_memory_write_faults --metric total:shared_memory_upload_bytes --metric total:texture_load_bytes --metric total:textures_loaded`.
   - Also read shared_memory_upload_ranges, shared_memory_write_invalidations, texture_binding_resets, and the median and p99 of frame_time_us.
   - Expect more faults, and fewer upload and texture load bytes.
   - Do this twice: with `--gpu.xenos.clear_memory_page_state=true` (refresh on), and with `=false` on both sides (refresh off).
6. **Counter cost (optional).** RelWithDebInfo, default settings, A = 9c4591aa, B = cacefa3c.
   - Expect "no regression".
   - A has no shared_memory_write_faults column, and the script leaves it out with a warning.
7. **#25 end to end.** RelWithDebInfo, default settings, A = e4b392fd, B = d5af7f41.
   - Use `--metric total:shared_memory_write_invalidations --metric total:shared_memory_upload_bytes --metric total:texture_load_bytes --metric total:textures_loaded`.
   - draw_calls and vertices_processed must be equal on both sides.
   - Invalidations and uploads may go up by design, since this is a correctness fix. Frame time should show "no regression".
   - Check by eye that no textures or index buffers are stale.
8. **Paths and limits.**
   - The Mac has Vulkan host render targets only, through MoltenVK. Linux has host render targets, and FSI if the driver offers it.
   - Never compare figures across machines. Fault counts differ by design: the Mac listeners get 16 KiB host pages, Linux gets 4 KiB.
   - Windows only: the D3D12 Initialize line in 184623cd. Its Vulkan twin is measured in step 5.
   - d5af7f41 cannot be timed, because nothing in the SDK calls CopyToPhysical yet. Its unit test is the only check.
   - d4e7c808 (a protect to read with write-combine) has no timing row of its own. It shows up only in the step 7 counters.

## Still open

- No measurements yet: the #20 A/B (refresh on and off), the Catch2 comparisons, and the #25 correctness and no-regression gates on Windows, macOS arm64 and Linux x64. The heap benchmark rows have not been rerun since 750fd031.
- macOS arm64 (16 KiB host pages, libc++) and Linux x64 (libstdc++) still have to confirm that unit_tests build and pass. The small-page arming path in `EnableAccessCallbacks` and `ProtectLocked` has only been tested on 4 KiB hosts. The comment and doc cleanup adds no new portability risk.
- The `exact_write_invalidation` setting is not checked end to end. The new counter has no behaviour test, because perf counters compile out in unit tests, so it needs a counters CSV smoke run.
- A manual test app with texture, index buffer and GPU-written cases has not been built.
- Maintainer decisions:
  - Keep, cap or remove the setting, and its default.
  - Whether a kernel change belongs in this phase.
  - Who flips `clear_memory_page_state` (edge 54f63c6f3, not ported).
  - Whether #25 should go first as its own PR.
  - Whether Protect should arm watched pages too.
  - Whether an AllocFixed recommit should invalidate.
- Known limits:
  - Watched pages still drop GPU-written data on protect to RW.
  - A stale pending bit can remain when no listener is registered.
  - A failed host protect after arming can leave one spurious arm.
  - Remaining blind spots: XMA output through the physical membase, `GetWritablePhysicalSpan` writers, Alloc of pages watched while uncommitted, and AllocFixed recommit.
- The branch sits on `bench/gpu-measurement`, whose PR is still pending.
