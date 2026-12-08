# perf/rt-reuse-on-base-change

Covers plan item #28. Goal: stop host render targets from piling up when a title draws the same surface at a new EDRAM base.

## What it does

A host render target is keyed by `RenderTargetKey`, and that key includes `base_tiles`. Before this branch, a surface drawn at a new EDRAM base always got a new EDRAM-tall target. Old targets were freed only by `ClearCache`. So VRAM grew, and each new base also cost an allocation.

On a miss, the cache now takes an idle target of the same shape (same key with base 0) and gives it the new key. A target counts as idle when it has gone 4 frames unused, is not bound by the last update and owns no EDRAM range. If several targets qualify, the one unused the longest wins.

The logic follows Xenia edge fb9638172. The base cache keeps it off. The Vulkan and D3D12 caches turn it on by returning the current frame.

## Commits

| SHA | Subject |
|---|---|
| ce0bd973 | feat(gpu): count the host memory of the render targets |
| 43632af0 | refactor(gpu): gather the EDRAM owner keys of the render target cache in one helper |
| 5f6d094e | feat(gpu): reuse an idle host render target when a surface moves its EDRAM base |
| fdab24d4 | feat(gpu): reuse idle host render targets on Vulkan |
| d1c585f0 | feat(gpu): reuse idle host render targets on D3D12 |

## Differs from the plan

- The optional `emplace_hint` change from edge was skipped. It is unrelated to reuse, has no benchmark, and the ownership map is small.
- Test frames start at 1, not 0. Both command processors start the frame count at 1, and 0 now means "not tracked".
- Reuse sits in an `else if` in front of the unchanged create branch. So a reuse skips the create log, the created counter and the size gauges. Live count and memory do not change on a reuse anyway.
- Memory is added to the total only when a create succeeds.
- Vulkan calls `EndRenderPass()` only when a submission is open, because that function asserts one. Draws and copies open one first, so this is a defensive guard.
- The docs row for `render_targets_reused` says "both drivers" from commit 3 on. No backend turns reuse on until commits 4 and 5.
- Test cases 7 and 8 (added after review) differ from the suggested recipes. As first written, those recipes did not catch the bug they targeted.

## Tests

- New `tests/unit/gpu/render_target_cache_test.cpp`: 9 cases with a fake cache that sets `clip_disable` so the draw extent equals the scissor.
- Memory: the total follows creation and `ClearCache`.
- Reuse: a surface moving every frame (33 creates before, 5 after), an EDRAM owner is never reused, alternating bases, two MRTs moving together, tracking off, and re-keying.
- A hit refreshes the last-use frame, and the target idle the longest goes first.
- Mutants with no refresh, a reversed LRU rule or no owner rule each fail a case.
- The full unit suite passes in declaration order and in a random order, apart from 2 known, expected failures. clang-format and lint are clean.

## Review focus

- `pipeline/render_target/cache.cpp`, `ReuseRenderTarget`: the candidate rules, the LRU tie-break and the re-key through `unordered_map::extract`. Check that a target fetched earlier in the same `Update` cannot be picked. It is protected only because its last-use frame was just set.
- `vulkan/render_target_cache.cpp`, `RenderTargetReused`: `FramebufferKey` holds only bases and formats, so every cached framebuffer is dropped on each reuse. The framebuffers wait in a queue tagged with the current submission. Check the submission numbers and the `UINT64_MAX` flush in `Shutdown` and `ClearCache`.
- `d3d12/render_target_cache.cpp`, `RenderTargetReused`: it renames the resource, invalidates the bound targets, transitions and clears to zero. Clearing a D24S8 target to 0.0 should raise the debug-layer clear-value mismatch warning, since its clear value is 1.0.
- `cache.h`: the new `= {}` on the two last-update arrays. Reuse reads them before the first update.
- Memory accounting: D3D12 uses `GetResourceAllocationInfo`, Vulkan uses the dedicated allocation size. Check that both match what the driver really allocates.

## Still open

- **Gate not run.** Nothing yet shows that `render_targets_created` or `render_targets_live` keeps growing after warm-up on a real workload. If it does not, the branch has no benefit.
- **A/B not run.** It needs an A/B on the XDK samples with the counters (created, live, memory, reused) and frame time, on both drivers. Pass means lower live and memory, reused above 0, frame time no slower, and equal draw and vertex counts.
- **Manual checks not run.** These are a Vulkan validation run, a D3D12 debug-layer run and an A/B screenshot comparison.
- **Mac:** no runs. The base logic and tests are platform-neutral. A Mac run uses the Vulkan path, so it should be in the A/B and the validation runs.
- **Maintainer decisions:** should the gauge be process VRAM or render target host memory? Should D3D12 clear on reuse at all? The branch edits no command processor file, but a heads-up to the maintainer is still a good idea.
- **PR text:** credit Xenia edge fb9638172.
- **Order:** this branch sits on the bench/gpu-measurement branch, whose PR must merge first.
- **Known limit:** the benefit is VRAM and fewer allocation hitches, not frame time. Each reuse also rebuilds the Vulkan framebuffers.
