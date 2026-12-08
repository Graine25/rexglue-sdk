# Phase 2 notes

Notes on the phase 2 GPU work, written to read on a phone. Nothing here is code; this branch has no history in common with the SDK.

## Where things stand (2026-12-08)

- Phase 1 is done. Phase 2 starts with the benchmark branch, `bench/gpu-measurement`, which is PR #736 upstream. It is rebased on upstream `development` (47f1115b) and its tip is 9c4591aa.
- The 27 planned perf items are now 12 `perf/*` branches. Every branch starts at the benchmark tip 9c4591aa, so each one reads as a clean diff on top of the benchmark work.
- All 12 are pushed here, to the fork. There are no PRs and nothing upstream for them yet.

## The branches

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

## How the branches were checked

- Every one of the 83 commits builds on its own on Windows x64 (targets `all` and `unit_tests`, RelWithDebInfo).
- At every branch tip, the full `unit_tests` passes in declaration order and in random order (seed 1). The only non-passes are the usual 15 skipped cases and the 2 upstream cases that are expected to fail.
- clang-format is clean on all 122 changed C++ files, and `tools/check_cmake.py` is clean. clang-tidy finds nothing on the branch lines. Its one finding, `kBlendFactorMap` in `d3d12/pipeline_cache.cpp`, comes from upstream code.
- Commit messages are one subject line each, `type(scope): subject`, with no body.
- Each branch was reviewed several times for correctness, threading and regressions, and for whether its tests really fail before the change. Each finding was checked against the code before it was fixed. The fixes are folded into the commits they belong to.

## What is not done yet

- **Measurements.** No Release A/B has been run yet: benchmark cases, counters and XDK sample captures, five runs each way, compared with `tools/bench_compare.py`. The tests prove the branches are correct; they do not yet prove the branches are faster.
- **Mac.** Nothing has run on the M2 yet. That matters most for 07, whose 16 KiB host page path only runs there, and for anything Vulkan going through MoltenVK.
- **Maintainer decisions.** Branches 01-07, 09 and 10 each have open questions for the maintainer; they are listed in each note under "Still open".
- **Optional pieces.** Item #32 is the last two commits of 02, so it can be dropped without touching the rest.

## Suggested reading order

1. 07 memory-invalidation. It has the largest design change (arming watched pages when a protect makes them writable) and the one Mac-only path.
2. 09 command-processor-ring. It changes when the read pointer is published, and the wait inside an indirect buffer is subtle.
3. 04 and 05, the FSI and ROV specialization. They are the largest diffs and change shader output.
4. 01 and 02, the Vulkan descriptor and async pipeline work.
5. The rest are smaller and self-contained: 03, 06, 08, 10, 11, 12.

## Next steps

1. Run the Release A/B for each branch on Windows, then the Mac runs.
2. Take the open questions to the maintainer, branch by branch.
3. Open upstream PRs one branch at a time, only after the measurements and only when you say so.
