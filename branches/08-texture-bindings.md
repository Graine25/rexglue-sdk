# perf/texture-bindings

Items #21 and #22. Goal: stop rebinding every texture when one texture becomes outdated, and take the heap out of `RequestTextures`.

## What it does

`RequestTextures` runs once per draw. On the base code, when a watch callback or `UpdateAndWatch` sets `texture_became_outdated_`, the next request calls `ResetTextureBindings`. That throws away every binding, so every used slot is re-keyed, looked up again, load-checked and rebound. On D3D12 a rebind means one descriptor lookup for each texture of the slot (unsigned and signed).

#21 marks all bindings for a recheck instead. A pre-pass clears the in-sync bit only for used bindings whose texture is outdated or missing. Those slots then find their textures again. An outdated texture no longer forces a host rebind on its own. A slot is rebound when its key, swizzle or signs change, as before, or when its `Texture*` changes. `BeginFrame`, `CompletedSubmissionUpdated` and `DestroyAllTextures` still do the full reset.

#22 replaces the per-call vectors with fixed stack arrays (2 x 32 loads, 4 x 32 ranges) plus counts and capacity asserts. The pair array for `RequestRanges` is also a fixed array, built only when there are ranges. This follows the no-heap rule in `contributing.md`.

## Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

| Item | Edge commit | What was taken |
|---|---|---|
| #21 | [7fcb7666e](https://github.com/has207/xenia-edge/commit/7fcb7666e029883960967830bbb66f85eedf2009) [GPU] Invalidate only used outdated texture bindings per draw | The idea, adapted (see below) |
| #21 | [5290a3d55](https://github.com/has207/xenia-edge/commit/5290a3d5538d0121fcf0951a1a50d079ab2f9796) [Metal] Add SPIRV-Cross based GPU backend | Reference only: origin of `IsBindingOutdatedForUse` |
| #22 | none (new here) | - |

How #21 differs from 7fcb7666e:

- It checks only after `texture_became_outdated_` is set, not on every draw.
- It re-runs `FindOrCreateTexture` for an outdated slot. Edge keeps the same `Texture*` and only forces a reload.
- It retries null textures: a needed null texture counts as outdated. Edge skips null textures.
- It also rebinds a slot whose `Texture*` changed. Edge has no such rule, since it keeps the same `Texture*`.

Two related edge commits are already in the base, so there is nothing to port:

- [40cee11ab](https://github.com/has207/xenia-edge/commit/40cee11ab14cb9ad4286232dabfe3c69fc32b806) [GPU] Avoid duplicate texture loads (load dedupe in `RequestTextures`)
- [9781a75a2](https://github.com/has207/xenia-edge/commit/9781a75a22ba789124d7f34c6bdb4a85c78b2532) [GPU] Avoid stale texture state after invalidation (`UpdateAndWatch` checks `IsRangeValid`)

## Commits

Oldest first.

| SHA | Subject |
|---|---|
| a72fa7ff | test(gpu): share the texture fetch helpers of the texture cache test |
| 7af458f0 | test(gpu): count the host binding slots of the texture cache double |
| 1c00dde3 | test(gpu): add a benchmark of texture requests after bound textures are written |
| f5bb4a07 | test(gpu): check texture reloads and the scaled toggle across texture requests |
| 8d85ee87 | perf(gpu): recheck only the used texture bindings when a texture becomes outdated |
| 7fa74786 | perf(gpu): keep the pending texture loads of a request in fixed arrays |

A/B pairs: #21 is f5bb4a07 vs 8d85ee87. #22 is 8d85ee87 vs 7fa74786.

Commit 3 also adds the benchmark's row to the GPU Cases table of `running-benchmarks.md`.

## Differs from the plan

- Nothing was skipped. Both items are done.
- `BoundTexture` in the test double returns `const Texture*`, not `const void*`. This lets the scaled toggle test check `scaled_resolve` on the key, not just that the pointer changed.
- CPU writes in the tests use `OnPhysicalWrite` with an exact range. A write then does not spread to the 64-page block and invalidate nearby textures.
- The failed-creation test also checks that a failed creation is not retried while no texture is outdated. Base and branch already behave this way.
- In #22, `PrepareTextureLoad` writes straight into the next free array slot. The count goes up only on success. The result is the same as the planned "dedupe, assert, store".
- `<iterator>` is added to `cache.cpp` for `std::size`.
- The `texture_binding_resets` row in `running-benchmarks.md` was reworded. The counter counts requests that found the flag set, not textures.

## Tests

All in `texture_cache_test.cpp`, tag `[texture_cache]`.

- Commit 4 adds six tests. All pass on the base code:
  - "A write to one of 8 bound textures reloads only it"
  - "A write to a bound texture reloads it after its fetch constant is rewritten"
  - "An outdated unused binding reloads at its next use"
  - "A scaled resolve over a bound texture toggles it scaled and a CPU write toggles it back" (a new host binding must be recorded each way)
  - "Two bindings of one texture load it once"
  - "A texture that failed to be created is retried at the next outdated texture"
- The fetch-constant test binds 8 textures, writes one, then rewrites the fetch constants with unchanged values. It checks for exactly one extra load and unchanged pointers. From commit 5 on, it also checks that no binding slots are added. This is the common game path, where only the loop's outdated check triggers the reload.
- Commit 5 adds "A write to one of 8 bound textures updates no host texture bindings". It fails before the change (24 binding slots in total, not 8) and passes after it.
- Two mutation checks were run. Each fails a test, as expected.
- `texture_cache_benchmark_test.cpp` has one `[benchmark]` case with 16 bound textures. Its row in the GPU Cases table names what it times and the changes it serves. `-DREXTEST_BENCHMARK_FILTER="[texture_cache][benchmark]"` runs it alone; `[gpu][benchmark]` includes it.
- Smoke run of the "one of 16 written" row: binding slots per call went from 32 to 0, loads stayed at 1, and write-watch locks at scale 2 dropped from 21 to 6.

## Review focus

- `cache.cpp` `RequestTextures`, pre-pass and loop. A slot whose fetch constant was rewritten is not in sync, so the pre-pass skips it. Only the outdated check in the loop reloads it. Check that nothing slips between the two.
- `cache.cpp` `IsTextureBindingOutdated`. A needed null texture counts as outdated, so failed creations are retried after any outdated event. Is that wanted?
- The new `bindings_changed` rule (the `Texture*` changed). It is now the only thing that rebinds on the scaled/unscaled toggle. It also relies on host views and descriptors being per `Texture*` and swizzle on both backends.
- `cache.h` `PendingTextureLoad` and `PendingSharedMemoryRange` are now trivial, with no default member values. Confirm `PrepareTextureLoad` sets every field on success. `LoadTextureData` now value-initialises its copies.
- Stack use: about 3 KB of arrays per call, including the pair array for `RequestRanges`. That should be fine, but it is worth a look.

## Overlap with #6 (closed)

`perf/shared-memory-requests` (7393754f) does not touch `texture/cache.{h,cpp}`. It keeps the `RequestRanges(const std::pair<u32, u32>*, size_t)` signature that commit 6 calls. Its hunks in `tests/unit/CMakeLists.txt` and `gpu_test_doubles.h` are apart from this branch's, and `git merge-tree` of the two tips merges cleanly. Commit 6 removes the caller-side vector that the #6 note lists as a known limit. Nothing needs coordinating.

## Benchmark on Mac and Linux

macOS arm64 (MoltenVK) and Linux x64 (Vulkan).

| Compare | A | B |
|---|---|---|
| #21 (recheck only used bindings) | f5bb4a07 | 8d85ee87 |
| #22 (fixed arrays of pending loads) | 8d85ee87 | 7fa74786 |
| Both | f5bb4a07 | 7fa74786 |

a72fa7ff, 7af458f0, 1c00dde3 and f5bb4a07 change tests and docs only. Nothing to measure.

0. Smoke check at 7fa74786 on each machine. Build the tests and run `unit_tests "[texture_cache]"`. Expect 9 test cases (8 tests plus the benchmark case), all passing.

1. Micro A/B (Release). This is the main Mac/Linux measurement.
   1. Make one worktree per commit. Configure with `cmake --fresh --preset mac-arm64` (or `linux-amd64`) `-DREXTEST_BENCHMARK_FILTER="[texture_cache][benchmark]"`.
   2. Build and run with `cmake --build out/build/<preset> --config Release --target rextest_benchmark_all`. Do 5 runs per build, alternating A, B, A, B. On the M2, keep the 100 ms warm up and use AC power. On Linux, let the run raise its priority (nice -10), so the `priority` column matches on A and B.
   3. Case: "Texture requests of 16 bound textures after one or all are written". Rows: `baseline: an empty call`, then for each of `scale 1: ` and `scale 2: `:
      - `RequestTextures, 16 bound textures in sync`
      - `one of 16 bound textures written, then RequestTextures`
      - `all 16 bound textures written, then RequestTextures`
   4. Compare with `python tools/bench_compare.py rextest --a "<A>/out/build/<preset>/rextest/rextest-benchmark-<A sha>-Release-*.csv" --b "<B ...>"`.
   5. Read the WARN lines (console or `.xml`). They give loads, binding slots and write-watch locks per call.
   - #21: the one-written rows should be faster, with binding slots per call going from 32 to 0. Loads per call stay at 1 (one written) and 16 (all written). The in-sync rows should not change.
   - #22: the written rows should be faster or 'no regression'. The in-sync rows should not change, since they queue no loads.

2. End-to-end #21 on Vulkan (RelWithDebInfo, Tracy off).
   1. A = f5bb4a07, B = 8d85ee87. Run 5 of each, alternating, with 15 s idle between launches.
   2. Use the Launch Settings of `running-benchmarks.md` plus `--gpu.driver=vulkan --gpu.vulkan.render_target_path=fbo`. On the Mac use fbo only. On Linux, add fsi as a second set if the driver offers it. Use scale 1. Scale 2 on Vulkan is experimental: run it only as an extra set, with the same scale on A and B.
   3. Compare with `python tools/bench_compare.py counters --a ... --b ... --workload textures_loaded --workload texture_load_bytes --workload texture_binding_resets --workload texture_descriptor_sets_written`.
   4. Expect equal workload counters, and `frame_time_us` median and p99 'no regression'. Vulkan has no target counter for #21. The D3D12-only `texture_cache_hits` column stays 0.

3. End-to-end #22 (optional). A = 8d85ee87, B = 7fa74786, same settings as step 2. The gate is frame time 'no regression' only. No counter covers #22.

4. Needs Windows and D3D12, so not on Mac or Linux:
   - the #21 D3D12 gate (`texture_cache_hits` and `texture_cache_misses` with `--target`)
   - equal D3D12 captures at scales 1 and 2
   - the F6 check (see Still open)
   - the pre-branch baseline of `texture_cache_hits` per frame

On Vulkan, the pre-branch baseline is `texture_binding_resets` and `frame_time_us` per frame, taken from the A runs of step 2.

## Still open

- Mac and Linux are not confirmed. The branch was built and tested on Windows only. The new code uses standard headers only (`<bit>` `std::popcount` in the test double, `<iterator>` `std::size` of a local array as an array bound, and `std::to_underlying`, which the base already uses). It still needs a build and a run of `unit_tests "[texture_cache]"` with Apple clang and libc++ on the M2, and with clang and libstdc++ on Linux x64.
- The tests use 4 KiB guest pages and 16 KiB textures spaced 64 KiB apart, so 16 KiB host pages should not matter. That is untested.
- The Release micro A/B has not been run, for #21 (f5bb4a07 vs 8d85ee87) or #22 (8d85ee87 vs 7fa74786). Only a smoke run exists.
- The end-to-end #21 A/B is still to do. On Windows: D3D12 `texture_cache_hits` with `--target`, frame time 'no regression', and equal captures at scales 1 and 2, on the Windows workloads. On Vulkan and Mac: runs with `--workload`, including `texture_descriptor_sets_written`.
- There is no baseline from before any perf branch yet (`texture_binding_resets`, `frame_time_us` and `texture_cache_hits` per frame), so the expected frame-time gain cannot be computed.
- `BeginFrame` already resets bindings once per frame, so a measurable frame-time gain is unlikely. #21 may stand on counters alone.
- F6, a pre-existing issue, still needs its Windows check. D3D12 compares descriptor (SRV) keys, not `Texture*`, so a scaled/unscaled toggle under the same key may leave a stale descriptor.
- Questions for the maintainer:
  - Accept #21 if the expected gain is under 2% of frame time?
  - Keep the null retry?
  - Keep the counter name?
  - Take #22 alone on 'no regression'?
  - Fix F6 separately?
  - Keep the test helpers in the shared header?
  - How to credit edge 7fcb7666e in the PR text?
