# perf/shared-memory-requests

Items #9 and #23 (#24 skipped). Goal: make shared memory requests cheaper when the pages are already valid, and make fewer request calls per draw.

## What it does

`RequestRange` always went through `UploadMergedRanges`, which always took the write-watch lock. Guest write faults take that same lock. `RequestRanges` also built a local vector on every call.

The branch adds an unlocked check of the valid page bits. It runs after `AllocateHostGPUMemory`, because a scaled resolve can mark pages valid without allocating them. When every page is valid, both request paths return without the lock.

The valid bits are now written through `atomic_ref`. The merged ranges live in a member buffer. On both backends, a draw now gathers its vertex fetch and memexport ranges and requests them in one `RequestRanges` call.

## Commits

| SHA | Subject |
|---|---|
| d83deb87 | test(gpu): check that requests allocate sparse memory for pages a resolve made valid |
| 4bd58112 | refactor(gpu): write the shared memory valid page bits through atomic_ref |
| a67dcd0e | perf(gpu): skip the write-watch lock in RequestRange when every page is valid |
| 6f920790 | perf(gpu): return from RequestRanges before merging when every page is valid |
| 0fb23dd6 | perf(gpu): keep the merged ranges of RequestRanges in a member buffer |
| a42fd332 | refactor(gpu): add a device-free gatherer of the vertex fetch ranges of a draw |
| 6d0be0dc | perf(gpu): request the vertex fetch and memexport ranges of a Vulkan draw in one call |
| 655711e6 | perf(gpu): request the vertex fetch and memexport ranges of a D3D12 draw in one call |

## Differs from the plan

- #24 (early Vulkan uploads, planned as 4 more commits) is skipped. It is blocked on the maintainer, an open related finding (F4), a real-title test and a Mac run.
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

## Review focus

- `src/gpu/xenos/shared_memory.cpp`, `AreAllPagesValidUnlocked`: the bit masks at block edges, and whether relaxed loads are enough. Only the GPU thread sets bits. Guest threads clear them under the lock.
- `shared_memory.cpp`, `RequestRanges`: it now allocates every non-empty range before the valid check, and keeps allocating after the first invalid range. The old code allocated after merging. Check the error paths and the empty-range handling.
- `shared_memory.cpp`, the `StoreBits` writers: every write to `system_page_flags_valid_` must go through it. A plain write left anywhere is a data race. TSan has not run yet.
- `vulkan/command_processor.cpp` and `d3d12/command_processor.cpp`, `IssueDraw`: the in-sync bits are set only after the combined request succeeds. On D3D12 the memexport gather moved before the vertex fetch gather.
- `src/gpu/xenos/draw_range_gather.h`: the bitfields are widened to u32 before the shift, and the function stops at the first bad constant.

## Still open

- No Release A/B yet for commits 3-5. Only short smoke runs exist. On the valid `RequestRange` row they show locks per call going from 1 to 0. `contributing.md` asks for Release before and after numbers on hot-path changes, so the PR could be sent back without them.
- Commits 7-8 need their own Release A/B, plus an A/B on the XDK samples for request counts, upload counters and command processor idle time. The device code in 7-8 has not run end to end on either backend.
- Commits 6-8 are optional. Keep them only if the A/B shows a gain and the maintainer agrees. They can be dropped together.
- Maintainer decisions: the command processor edits in 7-8, and relaxed versus acquire/release loads.
- TSan run (Linux) for commits 2-3 is not done.
- No Mac (Vulkan) run of any commit.
- Known limits: Tracy plots are lost on all-valid calls. The texture cache's batched path still builds a vector in its caller. The #23 gain may be too small to keep.
- #24 is not started. It needs the maintainer, F4, a real-title test and a Mac run first.
