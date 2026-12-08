# perf/texture-bindings

Items #21 and #22. Goal: stop rebinding every texture when one texture becomes outdated, and take the heap out of `RequestTextures`.

## What it does

`RequestTextures` runs once per draw. On the base code, when a watch callback or `UpdateAndWatch` sets `texture_became_outdated_`, the next request calls `ResetTextureBindings`. That throws away every binding, so every used slot is re-keyed, looked up again, load-checked and rebound. On D3D12 that means one descriptor lookup per slot component.

#21 marks all bindings for a recheck instead. A pre-pass clears the in-sync bit only for used bindings whose texture is outdated or missing. Those slots then find their textures again. An outdated texture no longer forces a host rebind on its own. A slot is rebound when its key, swizzle or signs change, as before, or when its `Texture*` changes. `BeginFrame`, `CompletedSubmissionUpdated` and `DestroyAllTextures` still do the full reset.

#22 replaces the per-call vectors with fixed stack arrays (2 x 32 loads, 4 x 32 ranges) plus counts and capacity asserts. The pair array for `RequestRanges` is also a fixed array, built only when there are ranges. This follows the no-heap rule in `contributing.md`.

## Commits

Oldest first.

| SHA | Subject |
|---|---|
| a72fa7ff | test(gpu): share the texture fetch helpers of the texture cache test |
| 7af458f0 | test(gpu): count the host binding slots of the texture cache double |
| 55ca1e0c | test(gpu): add a benchmark of texture requests after bound textures are written |
| 29a876e1 | test(gpu): check texture reloads and the scaled toggle across texture requests |
| 77b10e98 | perf(gpu): recheck only the used texture bindings when a texture becomes outdated |
| 0a9ea7e5 | perf(gpu): keep the pending texture loads of a request in fixed arrays |

## Differs from the plan

- Nothing was skipped. Both items are done.
- `BoundTexture` in the test double returns `const Texture*`, not `const void*`. This lets the scaled toggle case check `scaled_resolve` on the key, not just that the pointer changed.
- CPU writes in the tests use `OnPhysicalWrite` with an exact range. A write then does not spread to the 64-page block and invalidate nearby textures.
- Case (e) also checks that a failed creation is not retried while no texture is outdated. Base and branch already behave this way.
- In #22, `PrepareTextureLoad` writes straight into the next free array slot. The count goes up only on success. The result is the same as the planned "dedupe, assert, store".
- `<iterator>` is added to `cache.cpp` for `std::size`.
- The `texture_binding_resets` row in `running-benchmarks.md` was reworded. The counter counts requests that found the flag set, not textures.

## Tests

- `texture_cache_test.cpp`: cases (a) to (f) pass on the base code. They cover reloads after CPU writes, failed creation, and the scaled toggle in both directions (a new host binding must be recorded each way).
- Case (f) binds 8 textures, writes one, then rewrites the fetch constants with unchanged values. It checks for exactly one extra load and unchanged pointers. From commit 5 on, it also checks that no binding slots are added. This is the common game path, where only the loop's outdated check triggers the reload.
- A new case in commit 5 fails before the change (24 binding slots, not 8) and passes after it.
- Two mutation checks were run. Each fails a test, as expected.
- `texture_cache_benchmark_test.cpp` has one `[benchmark]` case with 16 bound textures. In a smoke run of the "one of 16 written" row, binding slots per call went from 32 to 0, loads stayed at 1, and locks at scale 2 dropped from 21 to 6.

## Review focus

- `cache.cpp` `RequestTextures`, pre-pass and loop. A slot whose fetch constant was rewritten is not in sync, so the pre-pass skips it. Only the outdated check in the loop reloads it. Check that nothing slips between the two.
- `cache.cpp` `IsTextureBindingOutdated`. A needed null texture counts as outdated, so failed creations are retried after any outdated event. Is that wanted?
- The new `bindings_changed` rule (the `Texture*` changed). It is now the only thing that rebinds on the scaled/unscaled toggle. It also relies on host views and descriptors being per `Texture*` and swizzle on both backends.
- `cache.h` `PendingTextureLoad` and `PendingSharedMemoryRange` are now trivial, with no default member values. Confirm `PrepareTextureLoad` sets every field on success. `LoadTextureData` now value-initialises its copies.
- Stack use: about 3 KB of arrays per call, including the pair array for `RequestRanges`. That should be fine, but it is worth a look.

## Still open

- No end-to-end numbers yet. The #21 A/B (29a876e1 vs 77b10e98) needs Windows. The gate is D3D12 `texture_cache_hits` 'faster' on at least one sample, frame time 'no regression', and equal captures at scales 1 and 2. It needs an A/B on the XDK samples.
- The Release micro A/B for #21 and #22 has not been run. Only a smoke run exists.
- There is no baseline yet for `texture_binding_resets`, `frame_time_us` and `texture_cache_hits` per frame. Without it, the expected gain E cannot be computed.
- `BeginFrame` already resets bindings once per frame, so a measurable frame-time gain is unlikely. #21 may stand on counters alone.
- No Vulkan or Mac runs yet. They need the `--workload` counter set, including `texture_descriptor_sets_written`.
- The pre-existing F6 issue still needs its Windows check.
- This may overlap with the #6 branch. Check this before both are opened.
- Questions for the maintainer:
  - Accept #21 if E is under 2% of frame time?
  - Keep the null retry?
  - Keep the counter name?
  - Take #22 alone on 'no regression'?
  - Fix F6 separately?
  - Keep the test helpers in the shared header?
