# perf/vk-async-pipelines

Covers #8 and #32 of the phase 2 plan. Goal: stop Vulkan stalling the command processor thread while pipelines are created in the background.

## What it does

With async shader compilation on, `VulkanPipelineCache::EndSubmission` created every queued pipeline on the command processor thread. Then it waited for the creation threads. This ran at every submission end, including every guest occlusion query end.

`CanEndSubmissionImmediately` also held submissions back while pipelines were being created.

The branch removes both, as D3D12 already does with async on.

One place still needs the wait: the cache clear. With dynamic rendering off, creation threads may hold render passes the clear destroys. So the cache clear gets an explicit wait.

Two race fixes land first. The last two commits stop creating the `discard` placeholder pipeline, because draws that use it are skipped anyway.

## Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

| Item | Edge commit | What was taken |
|---|---|---|
| #8, commits 1-3 | none (new here) | Race fixes and the cache-clear wait |
| #8, commit 4 | [3cd04f8e2](https://github.com/has207/xenia-edge/commit/3cd04f8e2) [Vulkan] Fix replaced placeholder pipelines leaking until shutdown | Second half only: `EndSubmission` stops waiting for pipeline creation. rexglue already called it at every submission end. Edge then only wakes the creation threads; rexglue drops that too, since each queue push already notifies |
| #8, commits 4-5 | [06fb359de](https://github.com/has207/xenia-edge/commit/06fb359de) [GPU] Stop waiting for pipeline creation before ending a submission | Vulkan part only: no `IsCreatingPipelines` hold (commit 5), no drain on query waits (commit 4) |
| #32, commits 6-7 | [85e4f325d](https://github.com/has207/xenia-edge/commit/85e4f325d) [D3D12/Vulkan] Render placeholder draws on the FSI/ROV path | Context only, not ported. Opposite direction: edge draws placeholders, this branch removes the unused one |

The query-wait half of 06fb359de is in commit 4. rexglue has no separate drain on query waits; it reached the same drain through `EndSubmission(false)`, which commit 4 removes.

## Commits

| # | SHA | Subject |
|---|---|---|
| 1 | 4ea18fc8 | fix(gpu): read the Vulkan placeholder flag before the pipeline it guards |
| 2 | 462f3d7c | fix(gpu): stamp replaced Vulkan placeholder pipelines on the command processor thread |
| 3 | bf42bf6d | refactor(gpu): wait for Vulkan pipeline creation before a cache clear |
| 4 | bea07679 | perf(gpu): stop waiting for Vulkan pipeline creation at submission end |
| 5 | c1118d81 | perf(gpu): end Vulkan submissions while pipelines are being created |
| 6 | 15009675 | perf(gpu): create no Vulkan placeholder pipeline for draws that skip it |
| 7 | bb187505 | refactor(gpu): remove the unused Vulkan placeholder pixel shader |

Base is `bench/gpu-measurement` at 9c4591aa. That bench work is not merged yet.

Tip diff: 6 files, +76 / -271.

## Differs from the plan

- Commit 6 also changes the `last_pipeline_` fast path. It reads the flag first and returns the pending entry. Without this, every draw of a pending pipeline would do a hash lookup and count a cache hit.
- Commit 6 also cleans up the miss path in `ConfigurePipeline`:
  - it is one `if (use_async)` / `else`;
  - `queued_async_creation` is gone, and the final return uses `use_async`;
  - the dead `is_placeholder.store(false)` on the sync path is gone.
- Commit 6 rewords the two comments that still described the placeholder pipeline:
  - IssueDraw: "Reload the handle state to see creation that finished or failed since configuration."
  - Miss path: "Draws are skipped until a creation thread creates the pipeline."
- Commit 7 does more than planned:
  - it updates the `cvars.md` row to match the new help text;
  - it rewords the one-time IssueSwap warning the same way;
  - it deletes `shaders/placeholder.ps.glsl`, an unreferenced copy of the same shader.
- Commit 7 also simplifies the start and end of `CreatePipeline`: plain stores instead of the exchange. The write order commit 1's read order relies on (pipeline, layout, then flag) is kept.
- #32 is two commits (6 and 7), not one, to keep one change per commit.
- Nothing was skipped.

## Tests

- Commit 2 adds `submission_release_queue_test.cpp` (5 cases): held until stamped, released at its submission, in order, release-all, and 4 threads adding 1000 each. They fail before commit 2 and pass at it.
- Commit 7 deletes that header and test again, because no placeholder is replaced any more. The tip has no new unit test.
- All other changes are in Vulkan device code that no unit test exercises.
- At the tip, `unit_tests` matches the base (same expected failures). clang-format and lint are clean.
- Every commit builds on Windows x64.

## Review focus

- **Pending entries.** In `vulkan/pipeline_cache.cpp` `ConfigurePipeline`, the hit, miss and fast paths now return true with a null pipeline while an entry is pending. Check that every caller handles that.
- **Memory order.** `GetPipelineAndLayoutByHandle` loads the flag first (acquire). `CreatePipeline` stores pipeline, layout, then flag (release).
- **Creation failure.** `CreationThread` stores null, then clears the flag. If the flag clears between `ConfigurePipeline` and the handle reload in IssueDraw, IssueDraw's null check fails that one draw. It does not bind null.
- **Cache clear wait.** `AwaitPipelineCreation` is called in the cache-clear block of `vulkan/command_processor.cpp`. After commit 4 it is the only guard for borrowed render passes (dynamic rendering off). It uses `notify_all`, and the last thread to go idle sets the event.
- **Submission end.** `CanEndSubmissionImmediately` is now `!submission_open_ || !scratch_buffer_used_`.
- **Skips.** The draw skip and the present skip no longer check `async_shader_compilation`. So a run-time toggle cannot bind a pending null pipeline.
- **Wake-ups.** No wake-up is lost once the drain is gone. Each push notifies, and workers check the queue under the lock.

## Benchmark on Mac and Linux

1. **Scope.** All 7 commits are Vulkan code. Measure them on macOS (MoltenVK, host RT only) and Linux (host RT, plus FSI if the device has fragment shader interlock). No rextest `[benchmark]` case touches this code, so skip the rextest A/B. Run ctest at each commit you build.
2. **Commits.** Commits 1, 2, 3 and 7 should not change speed.

| Label | SHA | Change |
|---|---|---|
| base | 9c4591aa | bench base |
| c1 | 4ea18fc8 | flag read order |
| c2 | 462f3d7c | release queue |
| c3 | bf42bf6d | wait before cache clear |
| c4 | bea07679 | no drain at submission end |
| c5 | c1118d81 | end submissions while creating |
| c6 | 15009675 | no placeholder pipeline |
| c7 | bb187505 | cleanup, tip |

3. **Build.** Use RelWithDebInfo; Release writes no counters. One worktree per commit. Run `cmake --fresh --preset mac-arm64` (or `linux-amd64`) after each checkout, then `cmake --build out/build/<preset> --config RelWithDebInfo`.
4. **Once per machine,** do "Check the Measurement on a New Machine" from the docs.
5. **Settings for every run:** the docs launch line, plus:
   - `--gpu.driver=vulkan`
   - `--gpu.vulkan.render_target_path=fbo` (`fsi` for an FSI set on Linux)
   - `--perf.wait_timing=true`
   - `--app.cache_root=<new empty folder per run>`
   - On Linux, the same `--ui.sdl.video_driver` in every run.
6. **Clear the driver shader cache before every run.**
   - Linux Mesa: `MESA_SHADER_CACHE_DIR=<new empty dir>`.
   - Linux NVIDIA: `__GL_SHADER_DISK_CACHE_PATH=<new empty dir>`.
   - macOS: delete the program's folder under `$(getconf DARWIN_USER_CACHE_DIR)com.apple.metal`.
   - Check once: runs 1 and 2 of the same build should show similar early frame-time spikes.
7. **Runs.** 5 of A and 5 of B, alternating A, B, A, B. 15 s idle between launches. Tracy off. On a Mac laptop: plugged in, Low Power Mode off, cooled down, and `pmset -g therm` shows no warning.
8. **Compare each pair:**

```
python tools/bench_compare.py counters \
  --a "<A>/*/counters.csv" \
  --b "<B>/*/counters.csv" \
  --window 0:30 \
  --metric max:frame_time_us \
  --metric p99:frame_time_us \
  --metric total:pipelines_created_on_gpu_thread \
  --metric total:async_placeholder_draws_skipped \
  --metric total:frames_skipped_incomplete \
  --metric max:gpu_submissions \
  --metric total:gpu_submissions \
  --target async_placeholder_draws_skipped \
  --target frames_skipped_incomplete \
  --target gpu_submissions
```

   If the `draw_calls` warning fires (B skips more draws early, and `draw_calls` is counted after the skip), add `--target draw_calls --target vertices_processed` and compare the totals by hand.

9. **Pairs and what to expect:**

| Pair | A | B | Expect |
|---|---|---|---|
| c4 | bf42bf6d | bea07679 | max and p99 `frame_time_us` down; `pipelines_created_on_gpu_thread` total down; skipped draws and frames up (expected, the script calls it "slower") |
| c5 | bea07679 | c1118d81 | `gpu_submissions` total and max up; max and p99 not worse |
| c6 | c1118d81 | 15009675 | `pipelines_created_on_gpu_thread` total down by the async misses; frame times not worse |
| branch | 9c4591aa | bb187505 | the sum of the above |

10. **Steady-state guards.** Default window (10:40), no extra metrics. Each should say "no regression":
    - 9c4591aa vs bf42bf6d (c1-c3);
    - 15009675 vs bb187505 (c7).
11. **Extra sets on the branch pair** (same setting for A and B):
    - `--gpu.vulkan.async_skip_incomplete_frames=false`: separates the removed stall from the skipped presents.
    - `--gpu.vulkan.dynamic_rendering=false`: the render pass path that c3 guards.
    - `--gpu.xenos.async_shader_compilation=false`: control. Should say "no regression" with equal `draw_calls`.
12. **Checks outside the timing runs:**
    - Longest stretch without a present: sum `frame_time_us` over consecutive rows with `frames_skipped_incomplete > 0`. It should not be much longer in B.
    - One Tracy capture per build, never mixed into timing runs. The `EndSubmission` zone should be about 0 in B.
    - One run with the Khronos validation layer. It must stay clean.

## Still open

- **Mac and Linux builds:** not built yet on macOS arm64 (Apple clang, libc++, MoltenVK, 16 KiB pages) or Linux x64 (clang, libstdc++). The tip adds no `unit_tests` code, and the changes are in Vulkan device code that uses only standard headers. The Vulkan backend build on both still needs confirming.
- **Not run on a GPU yet:**
  - validation layers for commits 1 and 6;
  - a forced `ClearCaches` with `dynamic_rendering=false` for commit 3;
  - the hitch A/B.
- **Measurement:** no title A/B yet on any machine. Windows needs host RT and FSI sets, plus one with dynamic rendering off. Driver shader caches must be cleared first; how to do that on Windows is undecided. Mac and Steam Deck host-RT runs are not done.
- **Maintainer decisions:**
  - keep #32 (commits 6-7)? It conflicts with edge 85e4f325d / 1be1bd269, which draw placeholders. If declined, drop 6-7 from the top. That brings back commit 2's queue and test;
  - keep the race fixes here or split them out;
  - the wait in the cache-clear block, or a render pass lookup on the creation threads instead;
  - a test hook for `ClearCaches`, or a local forced run only;
  - may both skips ignore the live `async_shader_compilation` value;
  - accept the presentation pause during compile bursts;
  - how to credit the edge author in the PR text.
- **Credit:** commits 4-5 follow Xenia edge commits 3cd04f8e2 and 06fb359de (both checked against the edge repository).
- **Known limits:**
  - presents can pause longer during bursts;
  - render-to-texture draws go missing for longer;
  - occlusion queries undercount for more frames;
  - after #32, a pipeline that fails retries synchronously on each draw.
- **Naming:** `is_placeholder`, `frame_used_async_placeholder_pipeline_`, the local `skip_present_due_async_placeholder` and the counter `async_placeholder_draws_skipped` keep their names. They now mean "pending creation".
- **Leftovers:**
  - `<deque>` in `pipeline_cache.h` is no longer used by the header. It was left in place.
  - Both shaders are still translated on the command processor thread. Edge [1be1bd269](https://github.com/has207/xenia-edge/commit/1be1bd269) [GPU] Fix Vulkan translating pixel shaders on the draw thread moves pixel shader translation off it, and is the lead for a follow-up.
