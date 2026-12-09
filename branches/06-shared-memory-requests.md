# perf/shared-memory-requests

Items #9 and #23 (#24 skipped). Goal: make shared memory requests cheaper when the pages are already valid, and make fewer request calls per draw.

## What it does

`RequestRange` always went through `UploadMergedRanges`, which always took the write-watch lock. Guest write faults take that same lock. `RequestRanges` also built a local vector on every call.

The branch adds an unlocked check of the valid page bits. It runs after `AllocateHostGPUMemory`, because a scaled resolve can mark pages valid without allocating them. When every page is valid, both request paths return without the lock.

The valid bits are now written through `atomic_ref`. The merged ranges live in a member buffer. On both backends, a draw now gathers its vertex fetch and memexport ranges and requests them in one `RequestRanges` call.

## Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

| Item | Edge commit | What was taken |
|---|---|---|
| #9 | [d912a6ff8](https://github.com/has207/xenia-edge/commit/d912a6ff8) [GPU] SharedMemory lockless fast-path | Adapted. Edge reads the bits with plain loads, which is a data race. Here the bits go through `atomic_ref`. |
| #23 | [c2674b19d](https://github.com/has207/xenia-edge/commit/c2674b19d) [Vulkan] Drop vertex buffer residency cache, hoist global lock like D3D12 | The lock hoist part only. |
| #23 | [d912a6ff8](https://github.com/has207/xenia-edge/commit/d912a6ff8) | Reference for the batched request. |
| #23 | [8f7f7dc6a](https://github.com/has207/xenia-edge/commit/8f7f7dc6a) | Old Xenia commit. Its `IssueDraw` part builds the fetch ranges first, then takes the lock once. A lead only. |
| #24 | [f61c88877](https://github.com/has207/xenia-edge/commit/f61c88877) [Vulkan] Record uploads of unused pages ahead of the submission | Not implemented. Blocked. |
| Commit 1 (test), commit 6 (gatherer) | none (new here) | - |

## Commits

Base: `9c4591aa` (`bench/gpu-measurement`).

| # | SHA | Subject |
|---|---|---|
| 1 | d83deb87 | test(gpu): check that requests allocate sparse memory for pages a resolve made valid |
| 2 | 031c08bc | refactor(gpu): write the shared memory valid page bits through atomic_ref |
| 3 | 2816a168 | perf(gpu): skip the write-watch lock in RequestRange when every page is valid |
| 4 | 516b91be | perf(gpu): return from RequestRanges before merging when every page is valid |
| 5 | 08657096 | perf(gpu): keep the merged ranges of RequestRanges in a member buffer |
| 6 | 00d84eaf | refactor(gpu): add a device-free gatherer of the vertex fetch ranges of a draw |
| 7 | 2f172eff | perf(gpu): request the vertex fetch and memexport ranges of a Vulkan draw in one call |
| 8 | 7393754f | perf(gpu): request the vertex fetch and memexport ranges of a D3D12 draw in one call |

### Changes since the first push

Commits 2-8 were rewritten. Commit 1 is unchanged. The old tip was `655711e6`. Against it, the new tip differs only in comments, one header and where one profile zone opens.

| # | Old | New |
|---|---|---|
| 2 | 4bd58112 | 031c08bc |
| 3 | a67dcd0e | 2816a168 |
| 4 | 6f920790 | 516b91be |
| 5 | 0fb23dd6 | 08657096 |
| 6 | a42fd332 | 00d84eaf |
| 7 | 6d0be0dc | 2f172eff |
| 8 | 655711e6 | 7393754f |

- Commit 2 comments: the `StoreBits` doc now says it writes the valid page bits atomically so they can be read without the lock. The `system_page_flags_valid_` doc now says it is written under the lock through `atomic_ref`, so the GPU thread can also read it without the lock. Both are true at commit 2 and stay the same at the tip.
- Commit 4 profile zone: in `RequestRanges`, `REX_PROFILE_SCOPE("gpu")` now opens right after the `non_empty_count` early return, before the allocate and valid-check loop. Sparse allocation is back inside the gpu zone, as on the base and as in `RequestRange`. Commit 5 was rebased so it no longer re-adds the zone.
- Commit 6 header: `draw_range_gather.h` now carries the Xenia header of the `command_processor.cpp` files the code was moved from. It keeps the existing ReXGlue modified line and adds one for the move. Moved code keeps its file's header. The new test file `draw_range_gather_test.cpp` keeps its own new-file header.

## Differs from the plan

- #24 (early Vulkan uploads, planned as 4 more commits) is skipped. It is blocked on the maintainer, open related issue F4, a real-title test and a Mac run.
- The header doc changes in two steps. Commit 3 says only `RequestRange` skips the lock, and commit 4 widens that. Each commit's doc matches its code.
- The commit 3 threaded test uses a plain `std::thread` writer with exact-range writes, so the writes do not spread into the requested pages. It makes at least 10000 requests. It then keeps going until 100 writes land during the loop, with a 2 s cap. It checks that at least one write landed, so it should not flake or pass without overlap.
- Commit 5 keeps a `reserve(non_empty_count)` call. It costs nothing once the buffer is big enough.
- Commit 6: the gatherer returns the failing fetch constant, so the callers still print the same warnings.
- Commits 7-8: one error message per draw replaces the per-range messages, because one `RequestRanges` call cannot say which range failed. The message no longer gives the address or size.
- Commits 7-8: if a draw has a bad fetch constant after good ones, the good ones are no longer requested first. The next draw requests them.
- `vertex_fetch_range_requests` now goes up once per draw, by the range count.
- Commit 5 has no unit test, because the tests have no allocation hook. The existing `RequestRanges` cases cover its behavior.

## Tests

- Shared memory (`xenos_base_test.cpp`, 7 cases): both request paths allocate sparse memory for resolve-valid pages, even when an invalid range comes first. All-valid requests take no lock. One invalid page uploads only that page. Out-of-bounds input still fails after a valid range.
- One of those 7 is the threaded case. A neighbor page in the same 64-page word is invalidated. First on one thread: the all-valid `RequestRange` takes no lock and uploads nothing. Then a writer thread keeps invalidating the neighbor while requests run. No request fails and nothing is uploaded.
- Gatherer (`draw_range_gather_test.cpp`, 6 cases): skips in-sync constants, handles an empty bitmap, the invalid type with and without the setting, a texture fetch constant, the dword-to-byte shift, and the index 63/64/95 word edges.
- The two no-lock cases fail before their commit and pass after. The full unit suite passes in both declared and random order.
- Windows only so far. The test page offsets come from `PageSizeLog2()`, and the neighbor page stays in the same 64-page word at 16 KiB pages too.

## Review focus

- `src/gpu/xenos/shared_memory.cpp`, `AreAllPagesValidUnlocked`: the bit masks at block edges, and whether relaxed loads are enough. Only the GPU thread sets bits. Guest threads clear them under the lock.
- `shared_memory.cpp`, `RequestRanges`: it now allocates every non-empty range before the valid check, and keeps allocating after the first invalid range. The old code allocated after merging. Check the error paths, the empty-range handling, and where the profile zone opens.
- `shared_memory.cpp`, the `StoreBits` writers: every write to `system_page_flags_valid_` must go through it. A plain write left anywhere is a data race. TSan has not run yet.
- `vulkan/command_processor.cpp` and `d3d12/command_processor.cpp`, `IssueDraw`: the in-sync bits are set only after the combined request succeeds. On D3D12 the memexport gather moved before the vertex fetch gather.
- `src/gpu/xenos/draw_range_gather.h`: the bitfields are widened to u32 before the shift, and the function stops at the first bad constant.

## Benchmark on Mac and Linux

Mac: M2 with MoltenVK. Linux: x64 with Vulkan.

| SHA | What to time |
|---|---|
| d83deb87 | Test only |
| 031c08bc | Valid page bits written through `atomic_ref` |
| 2816a168 | #9, `RequestRange` skips the lock when every page is valid |
| 516b91be | #9, `RequestRanges` returns before merging when every page is valid |
| 08657096 | #23, merged ranges kept in a member buffer |
| 00d84eaf | Gatherer only, not on the draw path yet |
| 2f172eff | #23, a Vulkan draw makes one request call |
| 7393754f | D3D12 only. On Mac and Linux its binary is the same as 2f172eff, so skip it. |

1. Setup
   - Presets: `mac-arm64` on the M2, `linux-amd64` on Linux.
   - Use one worktree per commit. After a checkout, run `cmake --fresh --preset <p>`.
   - Use Release for rextest and RelWithDebInfo for the counters runs.
   - Before measuring, run `unit_tests "[gpu][xenos]"` at 7393754f on both machines. The M2 is the first weak-memory host for the relaxed valid-bit loads.
   - On Linux, also run the `linux-amd64-tsan` preset with `unit_tests "[shared_memory]"` at 2816a168 and at 7393754f.
2. rextest (Release)
   - Configure with `-DREXTEST_BENCHMARK_FILTER="[shared_memory][benchmark]"`. That selects 4 cases:
     - "Shared memory requests of valid ranges and one invalid page"
     - "Shared memory write invalidations with watched pages"
     - "Shared memory requests while other threads take write faults"
     - "RequestRange of valid and invalid ranges, with the work counted"
   - Build `rextest_benchmark_all`. Run A, B, A, B until each build has 5 runs.
   - Compare: `python tools/bench_compare.py rextest --a "...<A>-Release-*.csv" --b "...<B>-Release-*.csv"`
   - Locks per call are only in the Catch2 output and the .xml (the WARN lines), not in the CSV.
3. rextest pairs
   - a. Commit 2: A d83deb87, B 031c08bc. Case "Shared memory write invalidations with watched pages", all rows. Expect no regression, since a relaxed store is a plain store on x64 and arm64.
   - b. Commit 3: A 031c08bc, B 2816a168. Expect faster on these rows, with locks per call going to 0:
     - "RequestRange, valid 64 KiB range, no faulting threads" (from 1)
     - "4 x RequestRange, the same ranges" (from 4)
     - "16 x RequestRange, the same ranges" (from 16)
     - "RequestRange, valid 64 KiB range, 3 faulting threads". This row prints no lock count, since the fault threads also take the lock.
     - "RequestRange, valid 64 KiB range" in the work-counted case uses a non-locking context, so it measures the scan only. Invalid rows: expect no regression.
   - c. Commit 4: A 2816a168, B 516b91be. Expect faster, with locks going from 1 to 0, on "RequestRanges, 4 valid 64 KiB ranges" and "RequestRanges, 16 valid 64 KiB ranges". Expect no regression on "RequestRanges, 4 valid ranges and one invalid page" and the 16-range row. These rows now check every range before taking the lock.
   - d. Commit 5: A 516b91be, B 08657096. The same two "... and one invalid page" rows. Expect faster or no regression, since the vector is no longer allocated on each call.
   - e. Whole shared memory part: A 9c4591aa, B 08657096, all 4 cases.
   - f. Commits 6-7: no rextest case runs the draw path yet. For now, at 2f172eff, compare within one run "RequestRanges, 4 valid 64 KiB ranges" against "4 x RequestRange, the same ranges", and the 16-range pair.
4. End to end (RelWithDebInfo, Vulkan, Tracy off)
   - Program: any program built on the SDK that draws a fixed scene with vertex fetches.
   - Paths: Mac uses host render targets only (`--gpu.vulkan.render_target_path=fbo`). Linux uses fbo, plus fsi if the driver offers it.
   - Settings: the launch settings from the docs, plus `--gpu.driver=vulkan --perf.wait_timing=true --gpu.xenos.clear_memory_page_state=true`.
   - On Linux, pin `--gpu.vulkan.sparse_shared_memory` to the same value for A and B. Since commit 4, `RequestRanges` allocates each range before merging, even when every page is valid. That work exists only with sparse memory. MoltenVK has no sparse memory.
   - Run A, B, A, B until each has 5 runs, with 15 s idle between launches. On the M2, check `pmset -g therm` before each run.
   - Pairs: #9 is A 031c08bc, B 08657096. The #23 draw is A 00d84eaf, B 2f172eff.
   - Compare: `python tools/bench_compare.py counters --a "..." --b "..." --workload vertex_fetch_range_requests --workload shared_memory_upload_bytes`. For 2f172eff, add `--target shared_memory_upload_ranges`, since merged ranges can lower it.
   - `frame_time_us` gives the verdict.
   - `cp_idle_us` goes up if the command processor thread was the bottleneck. Do not add a `--metric` for it; lower is not better here.
   - `draw_calls` and `vertices_processed` must be equal. `shared_memory_write_invalidations` should be equal.
   - No counter shows request calls or locks yet.
5. Cannot be measured on Mac or Linux
   - 7393754f (D3D12 `IssueDraw`). Measure it on Windows D3D12 RTV, with A 2f172eff and B 7393754f.
   - d83deb87 and 00d84eaf have nothing to time on their own.

## Still open

- Mac and Linux: built and tested on Windows only. The additions use standard headers and `std::atomic_ref`, which the repo already uses elsewhere. The tests should hold on the M2 (16 KiB pages, libc++) and on Linux (libstdc++). Confirm by running `unit_tests "[gpu][xenos]"` on both.
- Measurements: no Release A/B yet for commits 3-5 or commits 7-8. Only short smoke runs exist. On the valid `RequestRange` row they show locks per call going from 1 to 0. `contributing.md` asks for Release before and after numbers on hot-path changes, so the PR could be sent back without them.
- Also needed: the per-app counters (`vertex_fetch_range_requests`, `shared_memory_upload_*`, `cp_idle_us`) and an end-to-end A/B on a real program. The device code in commits 7-8 has not run end to end on either backend.
- Commits 6-8 are optional. Keep them only if the A/B shows a gain and the maintainer agrees. They can be dropped together.
- TSan run (`linux-amd64-tsan`) for commits 2-3 is not done. It is not available on Windows.
- Maintainer decisions: the command processor edits in commits 7-8, relaxed loads versus acquire/release, Tracy plots lost on all-valid calls, and the #23 keep threshold.
- Known limits: the texture cache's batched path still builds a vector in its caller (`perf/texture-bindings` #22 removes it; see 08-texture-bindings.md). The #23 gain may be too small to keep.
- #24 (planned as commits 9-12) is not started. It needs the maintainer, issue F4, a real-title test and a Mac run first.
