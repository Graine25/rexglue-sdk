# perf/vk-async-pipelines

Covers #8 and #32 from the old plan. Goal: stop Vulkan stalling the command processor thread while pipelines are created in the background.

## What it does

With async shader compilation on, `VulkanPipelineCache::EndSubmission` created every queued pipeline on the command processor thread. Then it waited for the creation threads. This ran at every submission end, including every guest occlusion query end.

`CanEndSubmissionImmediately` also held submissions back while pipelines were being created.

The branch removes both, as D3D12 already does with async on.

One place still needs the wait: the cache clear. With dynamic rendering off, creation threads may hold render passes the clear destroys. So the cache clear gets an explicit wait.

Two race fixes land first. The last two commits stop creating the `discard` placeholder pipeline, because draws that use it are skipped anyway.

## Commits

| SHA | Subject |
|---|---|
| 4ea18fc8 | fix(gpu): read the Vulkan placeholder flag before the pipeline it guards |
| 462f3d7c | fix(gpu): stamp replaced Vulkan placeholder pipelines on the command processor thread |
| bf42bf6d | refactor(gpu): wait for Vulkan pipeline creation before a cache clear |
| bea07679 | perf(gpu): stop waiting for Vulkan pipeline creation at submission end |
| c1118d81 | perf(gpu): end Vulkan submissions while pipelines are being created |
| e6bb2abc | perf(gpu): create no Vulkan placeholder pipeline for draws that skip it |
| dd18952a | refactor(gpu): remove the unused Vulkan placeholder pixel shader |

Base is `bench/gpu-measurement` at 9c4591aa. That bench work is not merged yet.

Tip diff: 6 files, +72 / -261.

## Differs from the plan

- Commit 6 also changes the `last_pipeline_` fast path. It reads the flag first and returns the pending entry. Without this, every draw of a pending pipeline would do a hash lookup and count a cache hit.
- Commit 7 does more than planned:
  - it updates the `cvars.md` row to match the new help text;
  - it rewords the one-time IssueSwap warning the same way;
  - it deletes `shaders/placeholder.ps.glsl`, an unreferenced copy of the same shader.
- The warning and the file deletion came from review.
- Commit 7 also simplifies the start and end of `CreatePipeline`: plain stores instead of the exchange. Commit 1's write order (pipeline, layout, then flag) is kept.
- #32 is two commits (6 and 7), not one, to keep one change per commit.
- Nothing was skipped.

## Tests

- Commit 2 adds `submission_release_queue_test.cpp` (5 cases): held until stamped, released at its submission, in order, release-all, and 4 threads adding 1000 each. They fail before commit 2 and pass at it.
- Commit 7 deletes that header and test again, because no placeholder is replaced any more. The tip has no new unit test.
- All other changes are in device-only code that `unit_tests` does not build.
- At the tip, `unit_tests` matches the base (same expected failures). clang-format and lint are clean.

## Review focus

- **Pending entries.** In `vulkan/pipeline_cache.cpp` `ConfigurePipeline`, the hit, miss and fast paths now return true with a null pipeline while an entry is pending. Check that every caller handles that.
- **Memory order.** `GetPipelineAndLayoutByHandle` loads the flag first (acquire). `CreatePipeline` stores pipeline, layout, then flag (release).
- **Creation failure.** `CreationThread` stores null, then clears the flag. If the flag clears between `ConfigurePipeline` and the handle reload in IssueDraw, IssueDraw's null check fails that one draw. It does not bind null.
- **Cache clear wait.** `AwaitPipelineCreation` is called in the cache-clear block of `vulkan/command_processor.cpp`. After commit 4 it is the only guard for borrowed render passes (dynamic rendering off). It uses `notify_all`, and the last thread to go idle sets the event.
- **Submission end.** `CanEndSubmissionImmediately` is now `!submission_open_ || !scratch_buffer_used_`.
- **Skips.** The draw skip and the present skip no longer check `async_shader_compilation`. So a run-time toggle cannot bind a pending null pipeline.
- **Wake-ups.** No wake-up is lost once the drain is gone. Each push notifies, and workers check the queue under the lock.

## Still open

- **Not run on a GPU yet:**
  - validation layers for commits 1 and 6;
  - a forced `ClearCaches` with `dynamic_rendering=false` for commit 3;
  - the hitch A/B.
- **Measurement:** needs an A/B on the XDK samples on Windows (host RT and FSI). It also needs one run with dynamic rendering off. Driver shader caches must be cleared or disabled first. How to do that is still undecided.
- **Mac and Steam Deck:** the host-RT runs have not been done.
- **Maintainer decisions:**
  - commits 3, 5 and 6 edit `vulkan/command_processor.cpp`;
  - #32 (commits 6-7) conflicts with the upstream direction of drawing placeholders. If declined, drop 6-7 from the top. That brings back commit 2's queue and test;
  - keep the race fixes here or split them out;
  - the wait in the cache-clear block, or a render pass lookup on the creation threads instead;
  - a test hook for `ClearCaches`, or a local forced run only;
  - may both skips ignore the current `async_shader_compilation` value;
  - accept the presentation pause during compile bursts.
- **Credit:** this follows two upstream Xenia edge commits. Credit for their author is not decided.
- **Known limits:**
  - presents can pause longer during bursts;
  - render-to-texture draws go missing for longer;
  - occlusion queries undercount for more frames;
  - after #32, a pipeline that fails retries synchronously on each draw.
- **Builds:** commit 2 was amended for a clang-tidy fix in its test. After that, only commit 2 and the tip got full builds again. Commits 3-6 were built before the amend.
- **Naming:** `is_placeholder`, `frame_used_async_placeholder_pipeline_`, the local `skip_present_due_async_placeholder` and the counter `async_placeholder_draws_skipped` keep their names. They now mean "pending creation".
- **Leftovers:**
  - `<deque>` in `pipeline_cache.h` is no longer used by the header. It was left in place.
  - Both shaders are still translated on the command processor thread. Moving that off is a possible follow-up.
- The branch is not pushed yet.
