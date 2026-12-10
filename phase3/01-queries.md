# Queries and conditional rendering

This track covers occlusion queries (ZPD reports), visibility queries and conditional rendering, screen extent reports, and endian-aware guest memory stores. It has 10 items in 40 commits. The track merged into `phase3/all` with no conflicts in [3ba23ec6](https://github.com/Graine25/rexglue-sdk/commit/3ba23ec6). One later fix on the merged branch belongs to it as well. Every new setting is off by default, or does nothing unless a setting that is off is turned on.

Every item was built and unit tested on Windows x64 (D3D12 and Vulkan compiled), and reviewed. None was run on a GPU, with XDK samples or on Mac or Linux, and nothing was measured.

The branch is `phase3/all` at f0c2c4a5. [Whole-branch diff](https://github.com/Graine25/rexglue-sdk/compare/phase2/complete...phase3/all).

| Item | What it fixes or adds | Setting (default) | Commits |
|---|---|---|---|
| vk-occlusion-query | Vulkan query end, barrier, precise counts, small counts at a scale | None | 8 |
| zpd-query-lifecycle | One query from begin to end, across submissions | `gpu.xenos.zpd_query_lifecycle` (false) | 3 |
| gpu-completion-queue | Run work when a submission completes; async query results | `gpu.xenos.zpd_async_retire` (false) | 7 |
| zpd-async-placeholder-draws | Draws in a query wait for their pipeline | `gpu.xenos.zpd_await_pending_pipelines` (true, needs the lifecycle) | 3 |
| zpd-vk-in-pass-segments | Vulkan queries stop breaking render passes | `gpu.vulkan.zpd_in_pass_segments` (false) | 5 |
| zpd-running-counter | Overlapping queries each get their own count | `gpu.xenos.zpd_running_counter` (false) | 4 |
| viz-conditional-rendering-vk | Visibility predication on Vulkan | `gpu.xenos.viz_predication` (false) | 4 |
| viz-d3d12-predication | Visibility predication on D3D12 | `gpu.xenos.viz_predication` (false) | 1 |
| extent-init-empty | Empty screen extent after init | `gpu.xenos.screen_extent_init_empty` (false) | 2 |
| guest-endian-helpers | Endian-aware guest stores; screen extent endian | None | 4 |

The track adds 6 perf counters: `zpd_events`, `viz_query_events`, `extent_events`, `zpd_host_results`, `zpd_query_splits` and `viz_predicated_draws`. The branch now uses 58 of 64.

## vk-occlusion-query

**What it does**

- Xenos occlusion queries report sample counts, not yes or no, and titles read them as counts.
- Vulkan could end one host query twice, and could end it inside a render pass after beginning it outside one. Both break Vulkan rules. It now ends once, outside the render pass, as the earlier D3D12 fix [25f2501b](https://github.com/Graine25/rexglue-sdk/commit/25f2501b) does.
- The result copy had no barrier before the CPU read it. A transfer-to-host barrier now covers it.
- Vulkan asks for precise counts when the device has `occlusionQueryPrecise`. Without it, one warning at startup says counts may be inexact.
- At a resolution scale, a small host count could round to 0, so a barely visible object looked hidden. Both backends now share `NormalizeOcclusionSamples`: a nonzero count stays at least 1, and the result saturates at 32 bits.
- Four perf counters: `zpd_events`, `viz_query_events`, `extent_events` and `zpd_host_results`.

**Setting**

None: it is a bug fix at default settings. The precise bit is used whenever the device supports it, with no setting.

**Commits**

- [b56924fe](https://github.com/Graine25/rexglue-sdk/commit/b56924fe) fix(gpu): end the vulkan occlusion query once and outside a render pass
- [784522b2](https://github.com/Graine25/rexglue-sdk/commit/784522b2) fix(gpu): make the vulkan occlusion query result visible to the host
- [23c60e29](https://github.com/Graine25/rexglue-sdk/commit/23c60e29) fix(gpu): request precise vulkan occlusion query counts when supported
- [5712fa50](https://github.com/Graine25/rexglue-sdk/commit/5712fa50) fix(gpu): keep a nonzero vulkan occlusion sample count nonzero at a resolution scale
- [b071f9ba](https://github.com/Graine25/rexglue-sdk/commit/b071f9ba) fix(gpu): keep a nonzero d3d12 occlusion sample count nonzero at a resolution scale
- [fb7df99e](https://github.com/Graine25/rexglue-sdk/commit/fb7df99e) feat(gpu): count zpd, viz query and extent events
- [545e635c](https://github.com/Graine25/rexglue-sdk/commit/545e635c) feat(gpu): count vulkan occlusion results written from host queries
- [12db1aad](https://github.com/Graine25/rexglue-sdk/commit/12db1aad) feat(gpu): count d3d12 occlusion results written from host queries

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [fbd620c22](https://github.com/has207/xenia-edge/commit/fbd620c22) [GPU] Implement ZPD occlusion queries
  - Adapted: only two ideas were taken, the precise bit and rounding instead of truncating. The bit depends on the device feature, as in later edge code. Edge's report lifecycle, saturation and fast or strict modes are not part of this item.
- The single end, the barrier and the nonzero rule are new here.

**Tests**

- `occlusion_samples_test.cpp`, `[gpu][occlusion]`, 5 cases: rounding at several scales, nonzero stays nonzero (fails on the old formula), saturation, a scale of 0.
- `query_events_test.cpp`, `[gpu][occlusion]`: ZPD, VIZ_QUERY and EVENT_WRITE_EXT through the null driver, with the counter deltas in a perf counter build.

**Not verified**

- No GPU run and no validation layer run. The end path, barrier and precise bit are backend code that unit tests do not reach.
- `zpd_host_results` has no test on either backend.
- Whether MoltenVK reports `occlusionQueryPrecise`, and whether its non-precise results are yes or no.
- Count behavior on the console.
- Titles see little of this alone: a query that spans a submission still falls back to the fake count until zpd-query-lifecycle is on.

**Still open**

- The contributing guide asks to agree on command processor edits first. This item edits both backend command processors and the shared one.
- Should the precise bit have a setting? Precise queries can cost GPU time on some drivers.
- Should a nonzero host count always give at least 1 sample, or may tiny counts at high scales round to 0 as before?

**Test on Mac and Linux**

- Unit tests run everywhere: `unit_tests "[occlusion]"`.
- Linux Vulkan and Mac MoltenVK: run with validation layers on, with something that uses occlusion queries. Look for no `vkCmdEndQuery` errors and no host-read hazard warnings.
- On the Mac, check the startup log for the inexact-count warning. It tells you whether MoltenVK has `occlusionQueryPrecise`.
- The D3D12 normalization commit is Windows only.

## zpd-query-lifecycle

**What it does**

- Direct3D gives a query separate begin and end report blocks, and the guest takes end minus begin.
- Before, rexglue ran one host query per report address. The first end at a different address from its begin turned host queries off for the session, and that is every Direct3D query. A query that spanned a submission end also fell back to the fake count.
- A shared state machine, `ZpdQueryLifecycle`, now follows one guest query from begin to end, whatever the addresses. The begin report gets zeros and the end report gets the host count.
- A query that spans submissions is measured in segments, one per submission. The end sums them and normalizes once. Past 64 segments the end gets the fake count.
- Guest misuse (an end with no begin, a begin during a query) falls back for that query only. Only host failures turn host queries off for the session.
- A change to `occlusion_query_enable` or to this setting takes effect at the next ZPD event. The open query is closed first, so no host query is left open.
- New counter `zpd_query_splits`.

**Setting**

`gpu.xenos.zpd_query_lifecycle`, default false, no restart. Off keeps today's per-address model.

**Commits**

- [25163a9e](https://github.com/Graine25/rexglue-sdk/commit/25163a9e) feat(gpu): add a zpd query lifecycle that spans submissions
- [5ccf370d](https://github.com/Graine25/rexglue-sdk/commit/5ccf370d) feat(gpu): run vulkan zpd queries through the lifecycle behind a setting
- [f4002404](https://github.com/Graine25/rexglue-sdk/commit/f4002404) feat(gpu): run d3d12 zpd queries through the lifecycle behind a setting

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [d55670e40](https://github.com/has207/xenia-edge/commit/d55670e40) [GPU] Rolls back ZPD cache erasure on guest BEGIN. Only affects kFast.
  - Not ported: it is about edge's fast-mode cache of guessed counts. rexglue writes real counts only.
- [90241fd1d](https://github.com/has207/xenia-edge/commit/90241fd1d) [GPU] Fix occlusion mode switches racing the command processor
  - Adapted, idea only: switches take effect at the next ZPD event on the command processor thread. rexglue has no UI-thread switch, so no lock was needed.
- [95efc4cf6](https://github.com/has207/xenia-edge/commit/95efc4cf6) [GPU/ZPD] Default occlusion_query to fast
  - Not followed: the setting here defaults off.

**Tests**

- `zpd_query_lifecycle_test.cpp`, `[gpu][occlusion]`, 14 cases, with a fake host that flags misuse: different addresses, a query over three submissions, unpaired ends, restarts, failures, the segment limit and end marker detection.

**Not verified**

- No GPU run with the setting on, on either backend.
- That Direct3D always uses separate begin and end blocks, and that the begin address is never stale, is inferred from the existing fake path. It has not been checked on the console.
- Overlapping queries are treated as a restart, so the first query's end gets the second one's partial count. zpd-running-counter handles that.
- Host draws inside a query that are not guest draws (EDRAM transfers, resolves) are counted, as before.
- Each end still ends the submission and waits for the GPU. gpu-completion-queue removes that wait.

**Still open**

- Command processor edit: the shared one and both backends.
- Behind a setting (done), or only together with async retire?
- Is a session-wide disable only for host failures acceptable?
- Restart on a begin during a query (done), or keep the first query and ignore the second begin?
- Should the lifecycle become the default once console captures confirm the block layout?

**Test on Mac and Linux**

- Unit tests: `unit_tests "[occlusion]"`.
- Linux Vulkan and Mac MoltenVK, validation on, with occlusion queries in use. With the setting off, the log shows host queries turning off at the first mismatched end. With it on, they stay on and `zpd_query_splits` rises when queries span a submission.
- The D3D12 half is Windows only.

## gpu-completion-queue

**What it does**

- Adds a shared completion API: `GpuCompletionQueue`, plus hooks on `CommandProcessor` that run work once the GPU finishes a submission. It builds on each backend's existing submission tracker.
- The command processor polls for completions when it is idle or waiting on a register, so queued work runs without new commands.
- First user: with the setting on, a query end no longer ends the submission and waits. The end marker stays in the report until the GPU finishes, then the result is written, as on hardware.
- A result that is still pending lands before any later guest-visible write or interrupt (fences, memory writes, scratch register write-backs). Titles keep the same order of writes as with the setting off.
- A query slot whose result is pending is reused only once that result has landed. A later immediate write to the same report replaces a pending one.
- Vulkan detects host query reset (core in 1.2, `VK_EXT_host_query_reset` below). Finished slots are then reset on the CPU.
- On device loss or removal, pending results get the fake count, so the guest never waits forever. The D3D12 removal path was added in a later fix on the merged branch.

**Setting**

`gpu.xenos.zpd_async_retire`, default false, no restart. It works only with `gpu.xenos.zpd_query_lifecycle`. Off keeps the wait at each end. While nothing is queued, nothing else changes.

**Commits**

- [01736931](https://github.com/Graine25/rexglue-sdk/commit/01736931) feat(gpu): detect vulkan host query reset
- [0e8bcdb3](https://github.com/Graine25/rexglue-sdk/commit/0e8bcdb3) feat(gpu): retire vulkan zpd results when their submission completes behind a setting
- [eb006e32](https://github.com/Graine25/rexglue-sdk/commit/eb006e32) feat(gpu): retire d3d12 zpd results when their submission completes behind a setting
- [e8363632](https://github.com/Graine25/rexglue-sdk/commit/e8363632) fix(gpu): land pending zpd results before later guest memory writes and interrupts (review fix)
- [5ebcea0c](https://github.com/Graine25/rexglue-sdk/commit/5ebcea0c) fix(gpu): retire a pending zpd result before reading its report as an end marker (review fix)
- [7d31673e](https://github.com/Graine25/rexglue-sdk/commit/7d31673e) fix(gpu): land deferred zpd results before the per-address model writes reports (review fix)
- [87d770f1](https://github.com/Graine25/rexglue-sdk/commit/87d770f1) fix(gpu): cancel queued direct3d 12 gpu completions when the device is removed (fix from the review of the merged branch)

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [fe1fd3613](https://github.com/has207/xenia-edge/commit/fe1fd3613) [D3D12/Vulkan] Simplify host GPU fence management
  - Not ported: read for the shape of the API only. Fence unification is left for a later phase.
- [2d07d228e](https://github.com/has207/xenia-edge/commit/2d07d228e) [GPU] ZPD occlusion query fixes and performance improvements
  - Not ported: it has no completion API.
- [9c00ce936](https://github.com/has207/xenia-edge/commit/9c00ce936) [GPU] EVENT_WRITE_ZPD batched sample accumulation cvar
  - Not ported: it has no completion API.
- The queue, the slot states and the ordering rules are new here.

**Tests**

- `gpu_completion_queue_test.cpp`, `[gpu][completion]` and `[gpu][occlusion]`, 15 cases: queue order, cancel and clear, waits that never touch the open submission, slot reuse, and results landing before a later fence.
- 2 more cases in `zpd_query_lifecycle_test.cpp`, and 1 in `vulkan_device_request_test.cpp` (`[gpu][vulkan]`) for host query reset.

**Not verified**

- No GPU run with the lifecycle and async retire on, and no A/B timing with many queries.
- How often titles put a fence right after a query end, which removes most of the gain.
- Deciding whether a report at a pending address is a begin or an end is a heuristic.
- Host query reset on MoltenVK and mobile drivers. The D3D12 removal fix has no unit test (backend code).

**Still open**

- Command processor edit: the shared one and both backends.
- Is it fine for the idle loop to end the open submission when queued work waits on it?
- Should a slot pending in the open submission fall back (done), or end the submission and wait?
- Keep the API on `CommandProcessor` until fences are unified, or move it into the submission trackers now? Wait before guest-visible writes (done), or defer those writes too?
- Should async retire become the lifecycle default once console checks confirm how guests poll?

**Test on Mac and Linux**

- Unit tests: `unit_tests "[completion]"`, `"[occlusion]"` and `"[vulkan]"`.
- Linux Vulkan and Mac MoltenVK, validation on, lifecycle on, this setting off then on. With it on, look for no validation errors on `vkResetQueryPool` and query results that match the off run. On the Mac, host query reset depends on what vulkaninfo reports.
- D3D12 is Windows only.

## zpd-async-placeholder-draws

**What it does**

- With `async_shader_compilation` (on by default), a draw whose pipeline is still being built is skipped. Inside an occlusion query, a skipped draw adds nothing, so the guest sees the object as hidden while shaders build.
- rexglue has no stand-in pipelines to draw with. So a draw that a query is measuring now waits for its own pipeline, or creates it on the command processor thread if no creation thread has taken it. The count is exact, at the cost of a stall.
- Draws outside queries are still skipped as before.
- At merge time, the pipeline cache parts were rebuilt on the async pipeline design of the command processor track. The behavior is the same; the waiting now goes through that track's queued-creation primitives.

**Setting**

`gpu.xenos.zpd_await_pending_pipelines`, default **true**, no restart. It does nothing unless `gpu.xenos.zpd_query_lifecycle` (default false) is on, so today's behavior is unchanged by default.

**Commits**

- [5e65b3e5](https://github.com/Graine25/rexglue-sdk/commit/5e65b3e5) feat(gpu): let a draw claim a pipeline queued for async creation
- [1423e408](https://github.com/Graine25/rexglue-sdk/commit/1423e408) feat(gpu): count vulkan draws inside zpd queries while their pipelines build behind a setting
- [7b259f11](https://github.com/Graine25/rexglue-sdk/commit/7b259f11) feat(gpu): count d3d12 draws inside zpd queries while their pipelines build behind a setting
- Changed at merge time by [c8aa2c8b](https://github.com/Graine25/rexglue-sdk/commit/c8aa2c8b) (memexport track) and [ae7d94a1](https://github.com/Graine25/rexglue-sdk/commit/ae7d94a1) (command processor async track). See the merge notes.

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [eec245698](https://github.com/has207/xenia-edge/commit/eec245698) [GPU] Let occlusion query draws use pipeline placeholders
  - Adapted: the skip rule and the wait-for-the-real-pipeline branch were taken. Drawing with a placeholder was not, since rexglue has no placeholder pipelines.
- [08c0cf5ad](https://github.com/has207/xenia-edge/commit/08c0cf5ad) [GPU] Improved fake ZPD for QueryBatch titles
  - Not ported: it is about the fake count, not skipped draws.

**Tests**

- `async_pipeline_creation_test.cpp`, `[gpu][async]` (three also `[occlusion]`), 7 cases: one side creates each pipeline, a 2000-pipeline race, the skip rule, and a skipped draw adding nothing versus an awaited draw counting.
- The claim helper and its tests stay on the branch, but no backend calls the helper since the merge.

**Not verified**

- No GPU run with the lifecycle on and a cold pipeline cache, and no stall measurement.
- The first draw of each new pipeline inside a query blocks the command processor once. Titles with many queries and cold caches will hitch more.
- Draws skipped for other reasons (a failed pipeline) still add nothing.

**Still open**

- Command processor edit: both backend draw paths and pipeline caches.
- Wait for the real pipeline (done: exact, stalls), or add stand-in pipelines first and overcount without a stall?
- Should this default on under the lifecycle (done) or off like `zpd_async_retire`?
- Remove the now unused claim helper, or keep it for later use?

**Test on Mac and Linux**

- Unit tests: `unit_tests "[async]"`.
- Linux Vulkan and Mac MoltenVK: clear the shader storage, turn the lifecycle on, and compare this setting on and off. With it on, objects behind occlusion tests should not flicker hidden while shaders build, and short hitches are expected.
- D3D12 is Windows only.

## zpd-vk-in-pass-segments

**What it does**

- On Vulkan, a lifecycle query began and ended outside render passes, so each begin and end ended the render pass. That is costly on tile-based GPUs, the Mac included.
- With the setting on, a query's host segments live inside render passes. Slots are reset in batches before a guest render pass, and results are copied when the submission ends.
- A begin outside a pass opens its segment with the next guest pass. A query that sees no guest pass reports 0 samples, not the fake count.
- EDRAM transfer passes are not counted in this mode.
- Every render pass end inside a query closes one host query. After 192 of them, the rest of the query runs outside render passes, as with the setting off.
- D3D12 has no render pass objects, so it gets no change.

**Setting**

`gpu.vulkan.zpd_in_pass_segments`, default false, no restart. It is taken per query at its begin and works only with `gpu.xenos.zpd_query_lifecycle`. Off leaves the command stream unchanged.

**Commits**

- [80033aee](https://github.com/Graine25/rexglue-sdk/commit/80033aee) feat(gpu): let zpd query segments follow render passes
- [94796f8c](https://github.com/Graine25/rexglue-sdk/commit/94796f8c) feat(gpu): keep vulkan zpd queries inside render passes behind a setting
- [392f96df](https://github.com/Graine25/rexglue-sdk/commit/392f96df) fix(gpu): begin a guest render pass after a transfer pass with the same target when zpd segments stay in passes (review fix)
- [3ee8f8c8](https://github.com/Graine25/rexglue-sdk/commit/3ee8f8c8) fix(gpu): keep the 64 segment limit for zpd queries that do not stay in render passes (review fix)
- [b6aa76dd](https://github.com/Graine25/rexglue-sdk/commit/b6aa76dd) fix(gpu): let a vulkan zpd query past its render pass budget span the remaining passes (review fix)

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [6b865de90](https://github.com/has207/xenia-edge/commit/6b865de90) [Vulkan] Shrink the ZPD counter sink to one slot
  - Not ported: it only touches edge's counter sink.
- No edge commit is a direct lead. Edge's current code was read for the shape: segments opened after a pass begins and closed before it ends. Edge resets slots only on the CPU, which needs host query reset. rexglue resets a pool of slots in the command stream instead, so it also works without it.

**Tests**

- `zpd_pass_segments_test.cpp`, `[gpu][occlusion]`, 13 cases, with a fake command stream that enforces the Vulkan rules: 12 queries per frame in one render pass, splits across submissions, pool growth, slots pinned by pending results, and the 192-segment fallback.
- 1 more case in `zpd_query_lifecycle_test.cpp` for the per-query segment limit.

**Not verified**

- No GPU run, no validation layer run, no MoltenVK run and no render pass count A/B. The Mac is the reason for this item.
- The gain needs `zpd_async_retire`. Without it, each end still ends the submission and its render pass.
- Changes a title could notice in this mode: transfer draws are not counted, and an empty query reports 0.
- The behavior of the precise bit inside dynamic rendering on tile-based drivers.

**Still open**

- Command processor edit: the Vulkan one.
- A pool of slots reset in the stream (done), or reset on the CPU only, which needs host query reset?
- Skip EDRAM transfer passes in queries (done), or keep counting them?
- Is 0 for a query with no guest pass acceptable?
- Should this setting imply `gpu.xenos.zpd_async_retire`?

**Test on Mac and Linux**

- Unit tests: `unit_tests "[occlusion]"`.
- Mac MoltenVK first, then Linux Vulkan: turn on the lifecycle and async retire, then compare this setting off and on. Read `render_passes_begun` in the counters. It should drop with the setting on, with no validation errors and the same query results.
- Try with `gpu.vulkan.dynamic_rendering` on and off.
- Not on D3D12.

## zpd-running-counter

**What it does**

- With overlapping queries (begin A, begin B, end A, end B), the lifecycle restarted on the second begin. A got B's partial count and B got the fake count.
- The running counter models Xenos sample counting as one counter that every report dumps. Host queries measure the samples between one report and the next while any guest query is open. Every report gets the running sum, written in report order. End minus begin is then right for each query.
- The sum restarts at 0 whenever no query is open. A query that overlaps no other gets the same values as before.
- Open queries are tracked by count. A begin again while only that query is open is a restart.
- When host queries stop or fail with queries open, later reports keep the running sum and add the fake count for each end and each interval not measured.
- Turning the setting off takes effect once the open queries end, or at the next begin.

**Setting**

`gpu.xenos.zpd_running_counter`, default false, no restart. It works only with `gpu.xenos.zpd_query_lifecycle`. Without `zpd_async_retire`, a begin during an open query now waits for the GPU like an end.

**Commits**

- [f7d0d1e5](https://github.com/Graine25/rexglue-sdk/commit/f7d0d1e5) feat(gpu): add a running sample counter mode to the zpd query lifecycle
- [b19fce8b](https://github.com/Graine25/rexglue-sdk/commit/b19fce8b) feat(gpu): run vulkan zpd reports as a running sample counter behind a setting
- [7aab8dfa](https://github.com/Graine25/rexglue-sdk/commit/7aab8dfa) feat(gpu): run d3d12 zpd reports as a running sample counter behind a setting
- [cb456657](https://github.com/Graine25/rexglue-sdk/commit/cb456657) fix(gpu): count open zpd queries and keep the running sum when the running counter falls back (review fix)

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [3d233a5b2](https://github.com/has207/xenia-edge/commit/3d233a5b2) [GPU] Rewrite ZPD as a running sample counter
  - Adapted: the model was taken, intervals closed at each report and written in order as a running sum. Different here: intervals are measured only while a guest query is open, and the sum restarts at 0 when none is. Not ported: the fast modes that guess counts, the strict-mode wait, the in-shader counters and the removal of settings.
- [7d8ad77b6](https://github.com/has207/xenia-edge/commit/7d8ad77b6) [GPU] Reduce FSI ZPD counter atomic contention
  - Not ported: rexglue has no in-shader ZPD counters.

**Tests**

- `zpd_running_counter_test.cpp`, `[gpu][occlusion]`, 19 cases: a lone query, overlaps (A 15, B 12), 72 overlapping queries, out-of-order completion, restarts, failures, fallbacks that keep the sum, the delayed switch-off and 32-bit wrap.

**Not verified**

- No GPU run with the setting on.
- That Direct3D computes end minus begin is not confirmed here. The restart at 0 keeps lone queries the same either way, but overlaps rely on it.
- The sample count reset and copy bits of `RB_SAMPLE_COUNT_CTL` are not modeled.

**Still open**

- Command processor edit: both backends.
- A mode of the lifecycle (done), or its own class?
- Restart the sum at 0 when no query is open (done), or a counter that never resets, like hardware and edge?
- Measure only while a query is open (done), or always after the first report?
- Should this replace the restart rule as the lifecycle default once console captures confirm end minus begin?

**Test on Mac and Linux**

- Unit tests: `unit_tests "[occlusion]"`.
- Linux Vulkan and Mac MoltenVK, validation on, lifecycle on: compare this setting off and on with something that overlaps queries. With it on, the second query should no longer get the fake count. Lone queries should read the same.
- D3D12 is Windows only.

## viz-conditional-rendering-vk

**What it does**

- Xenos visibility queries let a title survey some draws for an ID, then draw later geometry only if that ID was visible. rexglue marked every ID visible and drew everything.
- With the setting on, each survey runs in a host occlusion query whose result stays on the GPU. Later draws that name the ID are predicated with `VK_EXT_conditional_rendering`, so nothing waits for the GPU.
- The draw's ID and its "use" bit are decoded from the draw packet: bit 8 with DMA indices, bit 6 with auto indices, as the XDK headers lay them out.
- Survey draws that kill their pixels after hierarchical Z are drawn depth-only with no writes. Before, they were dropped.
- An ID stays visible whenever its survey was not measured exactly: a ZPD query was open, a submission ended inside it, a survey draw was skipped or dropped, or the end named another ID.
- Draws that export to memory are never predicated. `PA_SC_VIZ_QUERY_STATUS` still reads visible.
- New counter `viz_predicated_draws`.

**Setting**

`gpu.xenos.viz_predication`, default false, no restart. On Vulkan it needs `VK_EXT_conditional_rendering`; without it there is a warning and no predication. Off draws everything, as today.

**Commits**

- [045fd353](https://github.com/Graine25/rexglue-sdk/commit/045fd353) feat(gpu): detect vulkan conditional rendering
- [2678188d](https://github.com/Graine25/rexglue-sdk/commit/2678188d) feat(gpu): track visibility query surveys for draw predication
- [16250b14](https://github.com/Graine25/rexglue-sdk/commit/16250b14) feat(gpu): predicate vulkan draws on visibility query surveys behind a setting
- [d8f7c3fb](https://github.com/Graine25/rexglue-sdk/commit/d8f7c3fb) fix(gpu): keep a visibility survey visible when one of its draws is dropped (review fix)

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [692cd59cf](https://github.com/has207/xenia-edge/commit/692cd59cf) [GPU] Implement VIZ_QUERY
  - Adapted: the ideas were taken (surveys, depth-only kill draws, a predicate buffer, unmeasured means visible, no predication for memory export). Different here: no sharing of host queries with ZPD reports, no CPU fallback, no shader or pipeline key changes (a register override instead), and bit 6 for auto-index draws where edge reads bit 8.

**Tests**

- `viz_query_test.cpp`, `[gpu][viz]`, 10 cases: bit decode per layout, the survey-only registers, arming, every way an ID stays visible, and a dropped draw.
- 1 case in `vulkan_device_request_test.cpp`, `[gpu][vulkan]`, for the extension request.

**Not verified**

- No GPU run with the setting on and no console check. Three points are not confirmed: bit 6 for auto-index draws (from the XDK header layout only), the cull flag mapping to the kill bit (inferred, with no D3D source), and whether a new begin resets an ID or adds to it.
- Survey-only draws ignore pixel shader kills, so they may overcount. That keeps IDs visible, never hides too much.
- A survey that overlaps a ZPD host query is left unmeasured.
- Whether MoltenVK has conditional rendering.

**Still open**

- Command processor edit: the shared one and both backends.
- Override the depth registers around the draw (done), or pass a flag to the backends?
- Bit 6 for auto-index draws (done) or bit 8 for all, as edge does?
- Should surveys share host queries with ZPD reports instead of going unmeasured?
- Should `PA_SC_VIZ_QUERY_STATUS` report the real result? That needs a wait.
- Default off until console captures run (done).

**Test on Mac and Linux**

- Unit tests: `unit_tests "[viz]"` and `"[vulkan]"`.
- Check vulkaninfo for `VK_EXT_conditional_rendering` first, on the Mac above all.
- Linux Vulkan and Mac MoltenVK, validation on: compare the setting off and on. With it on, `viz_predicated_draws` rises and nothing visible should go missing. Off, the counter stays at 0.

## viz-d3d12-predication

**What it does**

- The D3D12 half of visibility predication, on the shared survey tracker from the Vulkan item.
- Surveys use binary occlusion queries. Results are resolved into a predicate buffer, and only the conditional draw itself is wrapped in `SetPredication`.
- Surveys end at a submission end and at a ZPD event, so a survey and a ZPD host query never overlap, as on Vulkan.
- Memory export draws are never predicated.

**Setting**

`gpu.xenos.viz_predication`, shared with the Vulkan half: default false, no restart. Off keeps today's behavior.

**Commits**

- [0943b944](https://github.com/Graine25/rexglue-sdk/commit/0943b944) feat(gpu): predicate d3d12 draws on visibility query surveys behind a setting
- [cb456657](https://github.com/Graine25/rexglue-sdk/commit/cb456657) (zpd-running-counter) changes one line here: a survey is blocked only while a ZPD host interval is measured. If the items are split, that line goes with whichever lands second.

**Xenia edge origin**

New here, no edge commit. It follows the Vulkan half.

**Tests**

- No tests of its own: this is D3D12 backend code. The shared logic it drives is covered by `viz_query_test.cpp`, `[gpu][viz]`.

**Not verified**

- No D3D12 GPU run with the setting on and no debug layer run. The console questions of the Vulkan half apply here too.
- With ROV, survey-only draws have no host depth test, so IDs stay visible. That is safe but does nothing.
- The predicate buffer state is tracked by hand across command lists.

**Still open**

- Command processor edit: the D3D12 one and its deferred command list.
- D3D12 allows a survey to overlap a ZPD query. Allow it here, or keep the Vulkan rule (done)?
- One PR with the Vulkan half, or its own PR after it?

**Test on Mac and Linux**

- Nothing to run on the GPU: D3D12 is Windows only.
- `unit_tests "[viz]"` covers the shared tracker on every OS.

## extent-init-empty

**What it does**

- A screen extent query reports the screen area that draws touched since its init event.
- rexglue always wrote the full screen with Z 0 to 1, even when nothing was drawn.
- With the setting on, a report with no draw since the last `SCREEN_EXT_INIT` gives the empty box: min above max on every axis. After a draw, it gives the whole screen and the whole Z range, as draw positions are not tracked yet.
- Any draw packet with indices counts as a draw, even one skipped later, so the report is never too small.
- Shared code only, for every backend.

**Setting**

`gpu.xenos.screen_extent_init_empty`, default false, no restart. It is read at each report. Off gives today's report exactly. The plan had no setting, but the empty box has not been checked on the console, so it sits behind one.

**Commits**

- [5791af89](https://github.com/Graine25/rexglue-sdk/commit/5791af89) feat(gpu): report an empty screen extent when nothing was drawn since its init behind a setting
- [5a49a818](https://github.com/Graine25/rexglue-sdk/commit/5a49a818) test(gpu): cover screen extent reports after init and draws

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [9c98e49d1](https://github.com/has207/xenia-edge/commit/9c98e49d1) [GPU] Read bin masks low dword first and report empty screen extents after INIT
  - Adapted: the drawn flag and the empty box were taken. Different here: the init on `EVENT_WRITE_SHD` also counts, any draw packet with indices counts, a full Z range after a draw, and drawn as the start state. Not ported: the bin mask order, with no evidence for it in the XDK headers. The endian-aware write went to guest-endian-helpers.

**Tests**

- `screen_extent_test.cpp`, `[gpu][extent]`, 4 cases: the tracker, the report values, and a PM4 run through the null driver with the setting off and on.

**Not verified**

- Not checked on the console: the empty box values, max tile 1023 or 1024, whether killed or zero-index draws count, the state before the first init, and how Direct3D reads an empty box.
- No title known to use screen extent queries has been run with it.
- Real per-draw extents are left for a later phase.

**Still open**

- Command processor edit: the shared one.
- After a draw, a full Z range (done), the old 0 to 1, or empty as in edge?
- Make it a plain fix with no setting once the console confirms the empty box?
- Count every draw packet with indices (done) or only draws the host issues?

**Test on Mac and Linux**

- Shared code, so `unit_tests "[extent]"` covers it on every OS.
- On the GPU, compare the setting off and on with something that uses screen extent queries. Look for empty reports between init and the first draw.

## guest-endian-helpers

**What it does**

- PM4 packets that write guest memory carry an endian mode in the low 2 bits of the address.
- New shared helpers in `guest_endian.h` split that operand and store or load with the right swap. They replace the repeated decode, swap and store code in the packet handlers, with the same bytes as before.
- First user: `EVENT_WRITE_EXT` (screen extent) ignored its endian field and always wrote 8-in-16. It now honors the field. 8-in-16, which Direct3D uses, gives the same bytes as before.
- A report that would run past the end of physical memory is not written at all, as with the old code. The first version of the helper wrapped its tail to address 0; the review fix stops that.

**Setting**

None: it is a bug fix at default settings.

**Commits**

- [f76f9643](https://github.com/Graine25/rexglue-sdk/commit/f76f9643) feat(gpu): add guest memory stores and loads that take the endian swap from the address
- [3a1cc678](https://github.com/Graine25/rexglue-sdk/commit/3a1cc678) fix(gpu): honor the endian field of EVENT_WRITE_EXT screen extent reports
- [3cdc2de0](https://github.com/Graine25/rexglue-sdk/commit/3cdc2de0) test(gpu): cover guest endian stores and EVENT_WRITE_EXT in every endian mode
- [20804079](https://github.com/Graine25/rexglue-sdk/commit/20804079) fix(gpu): write no screen extent report that runs past the end of physical memory (review fix)

**Xenia edge origin**

New here, no edge commit.

**Tests**

- `guest_endian_test.cpp`, `[gpu][endian]`, 5 cases: the operand split, stores and loads in all four modes against a table that does not use the swap code, word packing, a PM4 `EVENT_WRITE_EXT` run in every mode (also `[extent]`), and nothing written past the end of memory.
- The existing `fence_endianness_test.cpp` still passes for the other packets.

**Not verified**

- What the console writes for `EVENT_WRITE_EXT` in modes other than 8-in-16. No title is known to use them.

**Still open**

- Command processor edit: the shared packet handlers.
- Is `guest_endian.h` the right home, or should the helpers join `physical_memory.h`?
- Three release stores (done), or build the bytes and do one copy, which would also notify write watches?

**Test on Mac and Linux**

- Shared code: run `unit_tests "[endian]"` and `"[extent]"` on every OS. Byte order is the point, so it is worth running on the Mac (arm64) and Linux (x64).

## Merge notes

- Queries merge ([3ba23ec6](https://github.com/Graine25/rexglue-sdk/commit/3ba23ec6)): clean, no conflicts.
- Memexport merge ([c8aa2c8b](https://github.com/Graine25/rexglue-sdk/commit/c8aa2c8b)):
  - `INTERRUPT` keeps both tracks: the wait for pending query results runs first, then the memexport guest sync hook.
  - `EVENT_WRITE_SHD` keeps the endian-aware store from this track. The memexport track's own swap and store was dropped, because it wrote the same value a second time.
  - Both tracks had added a way for a draw to wait for a queued pipeline. They were joined, then replaced in the next merge. A ZPD pipeline wait is counted only when the draw may not be skipped.
- Command processor async merge ([ae7d94a1](https://github.com/Graine25/rexglue-sdk/commit/ae7d94a1)): both pipeline caches were rebuilt on that track's design, and the query and memexport behavior was added back on top. `skip_allowed` still comes from `MaySkipDrawForPendingPipeline`. On Vulkan, a draw that must not be skipped never defers its shader translation.
- Open from the merge: the claim helper `async_pipeline_creation.h` (zpd-async-placeholder-draws) is no longer called by either backend. It and its tests are kept and could be removed later.
- Raster merge ([3d76fb77](https://github.com/Graine25/rexglue-sdk/commit/3d76fb77)): all Vulkan extension requests are kept, host query reset and conditional rendering among them. On Vulkan device loss, pending completions are cancelled first, then the fault info is logged.
- Review of the merged branch: [87d770f1](https://github.com/Graine25/rexglue-sdk/commit/87d770f1) makes D3D12 device removal cancel every queued completion, so pending query results get the fake count instead of garbage.
