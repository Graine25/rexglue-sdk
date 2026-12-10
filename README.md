# GPU notes

Notes on the GPU work, written to read on a phone. Nothing here is code; this branch has no history in common with the SDK.

## Phase 3 (2026-12-09)

### Where things stand

- All of phase 3 is on one branch, `phase3/all`, pushed to the fork at [f0c2c4a5](https://github.com/Graine25/rexglue-sdk/commit/f0c2c4a5).
- Its base is [7eee7798](https://github.com/Graine25/rexglue-sdk/commit/7eee7798): `phase2/complete` (bd836e10) with the six wave 1 fix branches merged. The six `fix/*` branches were pushed to the fork on 2026-12-08.
- On top of the base are 321 commits: 315 item and fix commits, and 6 track merges (`chore(gpu): merge the <track> track`).
- It is one branch first. It will be split into per-item branches and PRs later. There are no PRs yet.
- Whole-branch diff: [phase2/complete...phase3/all](https://github.com/Graine25/rexglue-sdk/compare/phase2/complete...phase3/all).

### The pages

Each page has a table of its items, then one section per item: what it does, the setting, the commits, the Xenia edge origin, the tests, what is not verified, what is still open, and how to test it on Mac and Linux. Edge commits are listed for reference only. They are not credited in the commit messages.

| Page | Items | Scope | Merged in |
|---|---|---|---|
| [00 wave 1 and round 2](phase3/00-wave1-and-round2.md) | 9 | The six wave 1 fixes, zero copy shared memory and readback waits, and the final review fixes | [7eee7798](https://github.com/Graine25/rexglue-sdk/commit/7eee7798) (wave 1); round 2 written on the branch |
| [01 queries](phase3/01-queries.md) | 10 | Occlusion queries, visibility predication, screen extent, endian-aware guest stores | [3ba23ec6](https://github.com/Graine25/rexglue-sdk/commit/3ba23ec6) |
| [02 memexport](phase3/02-memexport.md) | 13 | Memory export, readback, vertex fetch requests, async memexport draws | [c8aa2c8b](https://github.com/Graine25/rexglue-sdk/commit/c8aa2c8b) |
| [03 cp-async](phase3/03-cp-async.md) | 12 | Command processor and register fixes, physical commits, async translation and pipelines | [ae7d94a1](https://github.com/Graine25/rexglue-sdk/commit/ae7d94a1) |
| [04 textures](phase3/04-textures.md) | 13 | Texture uploads and layout, scaled mips, direct resolves, gamma | [2305cb27](https://github.com/Graine25/rexglue-sdk/commit/2305cb27) |
| [05 shaders](phase3/05-shaders.md) | 10 | SPIR-V and DXBC translation fixes, console ALU and float16 rules, particle-plume | [4d2ac2ed](https://github.com/Graine25/rexglue-sdk/commit/4d2ac2ed) |
| [06 raster](phase3/06-raster.md) | 12 | New Vulkan features, tessellation, vertex kill, guard band, point size | [3d76fb77](https://github.com/Graine25/rexglue-sdk/commit/3d76fb77) |

That is 79 items. The other 3 planned items are wave 0 evidence, with no code.

### How phase 3 was checked

- Every item was built and unit tested on Windows x64, with D3D12 and Vulkan compiled.
- At the tip, `unit_tests` has 3382 cases (2856 before phase 3). They pass in declaration order and in random order (seed 1). The only non-passes are the usual 15 skipped cases and the 2 expected failures.
- clang-format 20.1.8 is clean on every changed C++ file.
- Every commit is one subject line, `type(scope): subject`.
- Each item was reviewed after it was written, once for correctness and once for platform and API use. Each finding was checked against the code, then fixed.
- The merged branch was reviewed again, by area. Five confirmed bugs were fixed:
  - D3D12 device removal retired every queued completion as if it had finished.
  - The resolve downscale read the wrong scaled layout.
  - Vulkan direct resolve dropped the depth sample locations.
  - Zero copy output was never awaited.
  - MIN/MAX premultiply on 16-bit fixed targets used the scaled alpha.
- The fixes are listed with their commits at the end of [page 00](phase3/00-wave1-and-round2.md).

Not done for any phase 3 item: no GPU run, no XDK sample run, no game run, no Mac or Linux build, and no measurement.

### What is left

1. **GPU runs.** Run every item on a GPU with XDK samples on Windows, on D3D12 and on Vulkan, with its setting off and on. Items with no setting need a before and after run. None of this is done yet.
2. **particle-plume.** This item is only a candidate fix. The plume is still missing until a run with XDK samples shows it.
3. **Wave 0 evidence.**
   - The vulkaninfo check on the M2 Mac. Every MoltenVK claim waits on it.
   - Whether the tessellation hardware captures exist. Until then, vk-tess-adaptive-factors and tess-spacing rest on the XDK sample source and documentation.
   - Re-run the particle check on every path.
4. **Mac and Linux.** Build phase 3 on Mac and Linux and run its tests and benchmarks. The phase 2 Mac and Linux benchmarks have not been run either. `unit_tests` will probably not link there until the DXBC dual-source blend cases move into the D3D12 block (see [page 06](phase3/06-raster.md)).
5. **Settings to measure, then decide the default.** Every new setting is off (or keeps today's behavior), so nothing changes until a default is decided.
   - Speed: `gpu.xenos.zero_copy_shared_memory`, `gpu.vulkan.async_shader_translation`, `gpu.xenos.pipeline_storage_background_warmup`, `gpu.xenos.zpd_async_retire`, `gpu.vulkan.zpd_in_pass_segments`, `gpu.xenos.readback_memexport_await_at_sync`, `gpu.xenos.readback_memexport_changed_bytes`, `gpu.xenos.index_range_requests`, `gpu.xenos.async_expedite`, `gpu.vulkan.compute_blit_upload`.
   - Resolves: `gpu.xenos.direct_host_resolve` is now false. The old true default ran a stub that only dumped, so false keeps today's output. Decide whether the real direct resolve, and `gpu.xenos.direct_host_resolve_scaled`, should be on.
   - Accuracy settings (ALU precision, float16 range, guard band, point size and the others) stay off until a run with XDK samples or console evidence backs them.
6. **Maintainer questions.** Every item has its own, in its page under "Still open". Items that edit a command processor need the maintainer's agreement first.
7. **The split.** Split `phase3/all` into per-item branches and PRs, only when asked. Settle the file header form of a few ported shader files (the compute blit upload shaders and the resolve downscale shader) at the split.
8. **Merge decisions to review.**
   - The particle setting (`runtime.invalidate_physical_on_alloc`) was dropped for the always-on physical-commit invalidation of the cp-async track. That is a change at default settings.
   - Two async helpers that the backends no longer use are kept, with their tests: the queries track's `async_pipeline_creation.h` and the memexport track's `ClaimOrAwaitPipelineCreation`.
   - A D3D12 and SPIR-V shader key bit move (`rt0_dual_source_blend` to bit 56 in DXBC, less SPIR-V padding). It invalidates stored shader and pipeline caches.
9. **Perf counters.** 58 of 64 are used: 49 before phase 3, 6 from queries, 3 from memexport. Only 6 are free.

### Suggested reading order

1. [00 wave 1 and round 2](phase3/00-wave1-and-round2.md). Zero copy imports guest memory as the GPU buffer and changes when readback waits. The page ends with all the final review fixes.
2. [03 cp-async](phase3/03-cp-async.md). It changes how shaders are translated and pipelines created on both backends, partly at default settings, and its physical-commit fix is always on.
3. [02 memexport](phase3/02-memexport.md). It changes readback ordering and slot lifetime, mostly in backend code the unit tests do not link.
4. [04 textures](phase3/04-textures.md). It changes an existing default and the resolve layouts, and three of the final fix commits belong to it.
5. [01 queries](phase3/01-queries.md). A new completion queue and query state machine, mostly behind settings that are off.
6. [05 shaders](phase3/05-shaders.md). It changes shader output and the shader key, and has the particle-plume candidate.
7. [06 raster](phase3/06-raster.md). Mostly new Vulkan features behind settings that are off. The tessellation items change behavior at default settings.

## Phase 2

### Where things stand (2026-12-08)

- Phase 1 is done. Phase 2 starts with the benchmark branch, `bench/gpu-measurement`, which is PR #736 upstream. It is rebased on upstream `development` (47f1115b) and its tip is 9c4591aa.
- The 27 planned perf items are now 12 `perf/*` branches. Every branch starts at the benchmark tip 9c4591aa, so each one reads as a clean diff on top of the benchmark work.
- All 12 are pushed here, to the fork. There are no PRs and nothing upstream for them yet.
- All 12 were completed on 2026-12-08. Each was reviewed for macOS arm64 and Linux portability and for leftovers, and the fixes were folded into the commits they belong to. Each note now has a "Xenia edge origin" table and a "Benchmark on Mac and Linux" section.

### The branches

Each row links to the branch's note in this folder and to its diff against the benchmark branch.

| # | Branch | Items | Commits | Note | Diff |
|---|---|---|---|---|---|
| 01 | perf/vk-descriptors | #6 #7 #26 #27 | 6 | [note](branches/01-vk-descriptors.md) | [diff](https://github.com/Graine25/rexglue-sdk/compare/bench/gpu-measurement...perf/vk-descriptors) |
| 02 | perf/vk-async-pipelines | #8 #32 | 7 | [note](branches/02-vk-async-pipelines.md) | [diff](https://github.com/Graine25/rexglue-sdk/compare/bench/gpu-measurement...perf/vk-async-pipelines) |
| 03 | perf/pipeline-count-and-startup | #16 #18 #29 | 10 | [note](branches/03-pipeline-count-and-startup.md) | [diff](https://github.com/Graine25/rexglue-sdk/compare/bench/gpu-measurement...perf/pipeline-count-and-startup) |
| 04 | perf/fsi-specialize | #10 #11 #12 | 9 | [note](branches/04-fsi-specialize.md) | [diff](https://github.com/Graine25/rexglue-sdk/compare/bench/gpu-measurement...perf/fsi-specialize) |
| 05 | perf/rov-specialize | #13 #14 | 7 | [note](branches/05-rov-specialize.md) | [diff](https://github.com/Graine25/rexglue-sdk/compare/bench/gpu-measurement...perf/rov-specialize) |
| 06 | perf/shared-memory-requests | #9 #23 | 8 | [note](branches/06-shared-memory-requests.md) | [diff](https://github.com/Graine25/rexglue-sdk/compare/bench/gpu-measurement...perf/shared-memory-requests) |
| 07 | perf/memory-invalidation | #20 #25 | 10 | [note](branches/07-memory-invalidation.md) | [diff](https://github.com/Graine25/rexglue-sdk/compare/bench/gpu-measurement...perf/memory-invalidation) |
| 08 | perf/texture-bindings | #21 #22 | 6 | [note](branches/08-texture-bindings.md) | [diff](https://github.com/Graine25/rexglue-sdk/compare/bench/gpu-measurement...perf/texture-bindings) |
| 09 | perf/command-processor-ring | #17 #19 | 5 | [note](branches/09-command-processor-ring.md) | [diff](https://github.com/Graine25/rexglue-sdk/compare/bench/gpu-measurement...perf/command-processor-ring) |
| 10 | perf/vk-host-viewport-cache | #15 | 6 | [note](branches/10-vk-host-viewport-cache.md) | [diff](https://github.com/Graine25/rexglue-sdk/compare/bench/gpu-measurement...perf/vk-host-viewport-cache) |
| 11 | perf/rt-reuse-on-base-change | #28 | 5 | [note](branches/11-rt-reuse-on-base-change.md) | [diff](https://github.com/Graine25/rexglue-sdk/compare/bench/gpu-measurement...perf/rt-reuse-on-base-change) |
| 12 | perf/shader-cpu-work | #30 #31 | 4 | [note](branches/12-shader-cpu-work.md) | [diff](https://github.com/Graine25/rexglue-sdk/compare/bench/gpu-measurement...perf/shader-cpu-work) |

Item #24 (early shared memory uploads) is not in any branch. It is blocked on the F4 decision.

### How the branches were checked

- Every one of the 83 commits builds on its own on Windows x64 (targets `all` and `unit_tests`, RelWithDebInfo).
- At every branch tip, the full `unit_tests` passes in declaration order and in random order (seed 1). The only non-passes are the usual 15 skipped cases and the 2 upstream cases that are expected to fail.
- clang-format 20.1.8 is clean on every changed C++ file (123 across the 12 branches), and `tools/check_cmake.py` is clean. clang-tidy finds nothing on the branch lines. Its one finding, `kBlendFactorMap` in `d3d12/pipeline_cache.cpp`, comes from upstream code.
- Commit messages are one subject line each, `type(scope): subject`, with no body.
- Each branch was reviewed several times, last for portability to macOS arm64 (Apple clang, libc++, MoltenVK, 16 KiB pages) and Linux (clang, libstdc++), and before that for correctness, threading and regressions, and for whether its tests really fail before the change. Each finding was checked against the code before it was fixed. The fixes are folded into the commits they belong to.

### What is not done yet

- **Measurements.** No Release A/B has been run yet: benchmark cases, counters and XDK sample captures, five runs each way, compared with `tools/bench_compare.py`. The tests prove the branches are correct; they do not yet prove the branches are faster.
- **Mac and Linux.** Nothing has been built or run on Mac or Linux yet. The branches were built and tested on Windows only. That matters most for 07, whose 16 KiB host page path only runs there, and for anything Vulkan going through MoltenVK.
- **Maintainer decisions.** All 12 branches have open questions for the maintainer; they are listed in each note under "Still open".
- **Optional pieces.** Item #32 is the last two commits of 02, so it can be dropped without touching the rest.

### Benchmarking on Mac and Linux

Each note's "Benchmark on Mac and Linux" section has the exact A and B commits, the benchmark filter, the counters and the bench_compare command for that branch. The common steps:

1. Make one worktree per commit you compare. Run `cmake --fresh --preset mac-arm64` (or `linux-amd64`) in each.
2. Correctness first: build `unit_tests` at the branch tip and run the test tags the note names.
3. Benchmark cases: Release builds, `-DREXTEST_BENCHMARK_FILTER="<filter from the note>"`, then `cmake --build out/build/<preset> --config Release --target rextest_benchmark_all`. Run five times each, alternating A, B, A, B.
4. End-to-end counters: RelWithDebInfo builds (Release writes no counters CSV), five runs each way, alternating, 15 s idle between runs, Tracy off, same scene for each pair. Compare with `tools/bench_compare.py`.
5. On the Mac: AC power, Low Power Mode off, and check `pmset -g therm` before each run.
6. Keep the rextest CSVs, each counters.csv with its .info file, and the bench_compare output.

What runs where:

| # | Mac and Linux |
|---|---|
| 01, 02, 08, 09, 12 | Everything |
| 03 | #16 and #18. #29 (commits 7-10) is D3D12 only |
| 04 | The `[spirv][benchmark]` cases everywhere. End to end only where the driver has fragment shader interlock: Linux, and the Mac only if MoltenVK takes the FSI path (not checked yet) |
| 05 | Nothing. It is D3D12 only |
| 06, 10, 11 | Everything but the last commit, which is D3D12 only |
| 07 | Everything but the D3D12 setting line of commit 4. The 16 KiB host page path runs only on the Mac |

### Suggested reading order

1. 07 memory-invalidation. It has the largest design change (arming watched pages when a protect makes them writable) and the one Mac-only path.
2. 09 command-processor-ring. It changes when the read pointer is published, and the wait inside an indirect buffer is subtle.
3. 04 and 05, the FSI and ROV specialization. They are the largest diffs and change shader output.
4. 01 and 02, the Vulkan descriptor and async pipeline work.
5. The rest are smaller and self-contained: 03, 06, 08, 10, 11, 12.

### Next steps

1. Run the Mac and Linux benchmarks from each note, then the Windows Release A/B (D3D12 parts included).
2. Take the open questions to the maintainer, branch by branch.
3. Open upstream PRs one branch at a time, only after the measurements and only when you say so.
