# perf/rt-reuse-on-base-change

Covers plan item #28. Goal: stop host render targets from piling up when a title draws the same surface at a new EDRAM base.

## What it does

A host render target is keyed by `RenderTargetKey`, and that key includes `base_tiles`. Before this branch, a surface drawn at a new EDRAM base always got a new EDRAM-tall target. Old targets were freed only by `ClearCache`. So VRAM grew, and each new base also cost an allocation.

On a miss, the cache now takes an idle target of the same shape (same key with base 0) and gives it the new key. A target counts as idle when it has gone 4 frames unused, is not bound by the last update and owns no EDRAM range. If several targets qualify, the one unused the longest wins.

The base cache keeps reuse off. The Vulkan and D3D12 caches turn it on by returning the current frame.

## Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

| Item | Edge commit | What was taken |
|---|---|---|
| #28 | [fb9638172](https://github.com/has207/xenia-edge/commit/fb9638172) [GPU] Fix render targets piling up for surfaces moved around the EDRAM | The reuse logic, adapted. Edge tags it a fix. |
| #28 | [a5a18f5c7](https://github.com/has207/xenia-edge/commit/a5a18f5c7) [Misc] Random optimizations. | Not ported. Its `emplace_hint` part was considered and dropped. |

## Commits

| SHA | Subject |
|---|---|
| ce0bd973 | feat(gpu): count the host memory of the render targets |
| 43632af0 | refactor(gpu): gather the EDRAM owner keys of the render target cache in one helper |
| 162cece3 | feat(gpu): reuse an idle host render target when a surface moves its EDRAM base |
| 00fd90d9 | feat(gpu): reuse idle host render targets on Vulkan |
| 36d5764a | feat(gpu): reuse idle host render targets on D3D12 |

The branch sits on bench/gpu-measurement (9c4591aa).

## Differs from the plan

- The optional `emplace_hint` change from Xenia edge a5a18f5c7 was skipped. It is unrelated to reuse, has no benchmark, and the ownership map is small.
- Test frames start at 1, not 0. Both command processors start the frame count at 1, and 0 now means "not tracked".
- Reuse sits in an `else if` in front of the unchanged create branch. So a reuse skips the create log, the created counter and the live and memory gauges. Live count and memory do not change on a reuse anyway.
- Memory is added to the total only when a create succeeds.
- Vulkan calls `EndRenderPass()` only when a submission is open, because that function asserts one. Draws and copies open one first, so this is a defensive guard.
- The docs row for `render_targets_reused` says "both drivers" from commit 3 on. No backend turns reuse on until commits 4 and 5.

## Tests

New `tests/unit/gpu/render_target_cache_test.cpp`, tag `[gpu][render_target]`. It has 9 cases with a fake cache that sets `clip_disable`, so the draw extent equals the scissor.

- Memory: the total follows creation and `ClearCache`.
- A surface moving every frame: 33 creates with frame tracking off, 5 with it on.
- An EDRAM owner is never reused.
- Alternating bases keep a target each.
- Two MRTs moving together never get the same target.
- Tracking off turns reuse off.
- A reused target takes the new key.
- A hit refreshes the last-use frame.
- The target idle the longest goes first.

Mutants with no refresh, a reversed LRU rule or no owner rule each fail a case.

The full unit suite passes on Windows in declaration order and in a random order, apart from 2 known, expected failures. clang-format and lint are clean.

## Review focus

- `pipeline/render_target/cache.cpp`, `ReuseRenderTarget`: the candidate rules, the LRU tie-break and the re-key through `unordered_map::extract`. Check that a target fetched earlier in the same `Update` cannot be picked. It is protected only because its last-use frame was just set.
- `vulkan/render_target_cache.cpp`, `RenderTargetReused`: `FramebufferKey` holds the render pass, the pitch and the EDRAM bases, not the images. So every cached framebuffer is dropped on each reuse. The dropped framebuffers wait in a queue tagged with the current submission. Check the submission numbers and the `UINT64_MAX` flush in `Shutdown` and `ClearCache`.
- `d3d12/render_target_cache.cpp`, `RenderTargetReused`: it renames the resource, invalidates the bound targets, transitions and clears to zero. Clearing a D24S8 target to 0.0 should raise the debug-layer clear-value mismatch warning, since its optimized clear value is 1.0.
- `cache.h`: the new `= {}` on the two last-update arrays. Reuse reads them before the first update.
- Memory accounting: D3D12 uses `GetResourceAllocationInfo`, Vulkan uses the dedicated allocation size. Check that both match what the driver really allocates.

## Benchmark on Mac and Linux

There is no rextest benchmark case. The gain is VRAM and fewer allocations, not CPU time. So it is measured end to end with the counters CSV. A Release rextest run shows nothing here.

| SHA | Role |
|---|---|
| ce0bd973 | Adds the `render_target_memory_bytes` gauge. Bookkeeping only. |
| 43632af0 | Refactor, no behaviour change. Not measured. |
| 162cece3 | **A.** Shared reuse logic, off until a driver turns it on. Adds `render_targets_reused`. |
| 00fd90d9 | **B** on macOS and Linux. Turns reuse on for Vulkan. |
| 36d5764a | D3D12 only, not built on macOS or Linux. Its Vulkan code equals 00fd90d9, so the head can be B. |

Do not use 9c4591aa as A. It lacks the `render_targets_reused` and `render_target_memory_bytes` columns. `bench_compare` leaves out any counter missing from a file, and refuses a `--metric` on one.

1. **Build check.** Use preset `mac-arm64` on the M2 and `linux-amd64` on Linux. Build `unit_tests` and run `unit_tests "[gpu][render_target]"`. Expect 9 cases to pass. They are not `[benchmark]` cases.
2. **Builds.** Build A and B in RelWithDebInfo, each in its own worktree. Run `cmake --fresh --preset <preset>` after each checkout, then `cmake --build out/build/<preset> --config RelWithDebInfo --target <program>`. A Release build writes no counters.
3. **Gate, on A first.**
   - Run the workload for about 120 s with `--perf.counters_csv`.
   - Go on only if `render_targets_created` keeps rising after the first 10 s and `render_targets_live` keeps growing.
   - If not, this workload shows nothing. Try another. Then retry with `--gpu.resolution_scale_x=2 --gpu.resolution_scale_y=2`. Memory grows with the square of the scale. Vulkan scaling is still experimental.
4. **Launch settings, same for A and B.**
   - The standard set from running-benchmarks.md: vsync off, `frame_limit` 0, scale 1, 1280x720 windowed, `clear_memory_page_state=true`, `perf.counters_csv` in a per-run folder, `exit_after_seconds=41`, `exit_after_frames=400`.
   - Plus `--gpu.driver=vulkan --gpu.vulkan.render_target_path=fbo`.
   - macOS through MoltenVK has the fbo path only.
   - The fsi path creates no host render targets, so reuse never runs there. Measure fbo only.
   - Optional: a second A/B set at scale 2x2 on both builds.
5. **Runs.** Five each, alternating A, B, A, B, with 15 s idle between launches. Tracy off. On the M2: AC power, Low Power Mode off, and `pmset -g therm` shows no warning before each run.
6. **Compare.**
   ```
   python tools/bench_compare.py counters \
     --a "<A runs>/*/counters.csv" \
     --b "<B runs>/*/counters.csv" \
     --target render_targets_created \
     --target render_targets_live \
     --target render_target_memory_bytes \
     --target render_targets_reused \
     --metric total:render_targets_created \
     --metric last:render_targets_live \
     --metric last:render_target_memory_bytes \
     --metric max:render_target_memory_bytes \
     --metric total:render_targets_reused
   ```
7. **Pass if all hold.**
   - B is lower on `total:render_targets_created`, `last:render_targets_live` and `last`/`max:render_target_memory_bytes`.
   - `total:render_targets_reused` is 0 in A and above 0 in B. That row prints "slower" because A is 0. That is the expected direction.
   - The frame time verdict is "no regression" or "faster".
   - `draw_calls` and `vertices_processed` are equal for A and B.
   - Each reuse ends the render pass and rebuilds the Vulkan framebuffers. On MoltenVK (a tile-based GPU), check that p99 frame time holds.
8. **Correctness, not timed.** Run one A and one B with `--gpu.vulkan.validation=true`. Expect no new validation errors. The A and B screenshots must match.

## Still open

- **Mac and Linux builds:** macOS arm64 (Apple clang, libc++, MoltenVK, 16 KiB pages) and Linux x64 (clang, libstdc++, native Vulkan) builds and `unit_tests` are not confirmed yet. The branch has only been built on Windows.
- **Measurements:** the benefit of reuse (`render_targets_reused` and memory) still has to be measured with the recipe above on Mac and Linux. The gate has not been run either. If created and live counts do not grow after warm-up, the branch has no benefit on that workload.
- **Manual checks:** a D3D12 debug-layer run and a D3D12 A/B are still to do on Windows.
- **emplace_hint:** the Xenia edge change (a5a18f5c7) is skipped on purpose. Whether to take it later is the maintainer's decision.
- **Maintainer decisions:** should the gauge be process VRAM or render target host memory? Should D3D12 clear on reuse at all? The branch edits no command processor file, but a heads-up to the maintainer is still a good idea.
- **Order:** this branch sits on the bench/gpu-measurement branch, whose PR must merge first.
- **Known limit:** the benefit is VRAM and fewer allocation hitches, not frame time. Each reuse also rebuilds the Vulkan framebuffers.
