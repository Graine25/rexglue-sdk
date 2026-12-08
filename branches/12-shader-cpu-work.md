# perf/shader-cpu-work

Items #31 and #30: cut CPU work spent on shaders. Disassemble ucode only when someone will read it, and run the CPU vertex shader once per distinct index.

## What it does

`Shader::AnalyzeUcode` always built the full ucode disassembly, even though only two places read it: the shader dump (`gpu.xenos.dump_shaders`) and one D3D12 dev log line. Now the 2-argument overload builds it only when a dump path is set or the `gpu` log category is at `kDev`. A new 3-argument overload can force it on. The disassembly buffer is now passed to the Gather helpers as a pointer, and every write is guarded with a null check.

For #30, `DrawExtentEstimator::EstimateVertexMaxY` interpreted the VS once per index. Indexed meshes repeat each vertex many times. The result depends only on the clamped index, so a 2^24-bit bitmap (2 MiB, allocated on first use) now skips repeats. A list of the set indices is used to clear the bitmap after each draw.

## Commits

| SHA | Subject |
|---|---|
| 127ca20f | test(gpu): add an AnalyzeUcode benchmark on fresh corpus shaders |
| dce85087 | perf(gpu): format the ucode disassembly only for a shader dump or the GPU dev log |
| 8a31d08f | test(gpu): add CPU vertex shader extent estimate tests and benchmarks |
| 2c079148 | perf(gpu): run the CPU vertex shader once per distinct index in the extent estimator |

Base: 9c4591aa, the tip of `bench/gpu-measurement`.

## Differs from the plan

- Nothing was skipped. #30 (commits 3-4) is in the branch, but its gate has not been checked yet.
- New counter `extent_estimator_vs_indices`. After commit 4, `extent_estimator_vs_executions` counts distinct indices only. Without the new counter, a gate scan on the branch tip would read too low. The Xenos counter table grows from 31 to 32 entries.
- The test accessor is `GetVertexBindings()`, not `vertex_bindings()`, because clang-tidy wants CamelCase.
- The extent tests put the index buffer at 0x100000 and the vertex buffer at 0x200000. Lower addresses would make the 23814-index grid overlap the vertex buffer.
- The extent benchmark VS has all float constants at 0, so its estimate is 0. It still runs the full VS per index, so the timing holds.
- The #727 test in `shader_translation_test.cpp` now calls the forced overload, because it reads the buffer.

## Tests

- Analysis gives the same results with and without disassembly. This covers the corpus, a loop shader, a big-endian fetch program and a new hand-built control flow program (alloc, cond_exec with serialize, cond_exec_pred, cond_call, cond_jmp, exec, return). It compares bindings, vertex bindings, the constant register map field by field, labels and flags.
- The disassembly appears only with the dev log or a dump path (3 sections). Both shader tests fail on the old always-on code.
- Extent estimator: repeated vs distinct indices, reset indices, reads past the DMA size, and min/max clamping. Also a once-per-distinct-index test that fails on commit 3. In perf counter builds it checks counter deltas of 600 indices and 100 runs.
- A counter table check that runs in Release. Full unit_tests, clang-format and clang-tidy are clean on the final tree.

## Review focus

- `translator.cpp`, `AnalyzeUcode` and the Gather helpers. A missed null guard would crash on real shaders. Check every `Disassemble`/`Append` site, including the label lookup and the "invalid fetch opcode" text.
- `translator.cpp`, the 2-argument overload. It reads `log::gpu.IsEnabled(kDev)` once per shader. If the dev log is turned on at run time, shaders analyzed earlier log an empty disassembly.
- `draw_extent_estimator.cpp`, the dedup loop. The `continue` sits after the reset skip, the past-DMA read and the clamp, and before the VS run. The bitmap is cleared from `executed_indices_` after the loop. Check that no early exit skips that cleanup.
- Exactness of the dedup. The interpreter keeps temp registers between runs. The skip is exact only if the VS writes a temp before reading it. Old code could, in theory, give an index-order-dependent result.
- `draw_extent_estimator_test.cpp`, the Catch2 listener. It registers the Xenos counters at run start, because `REX_PERF_ADD` caches its lookup on first call. Without it, results would depend on test order.

## Still open

- **#30 gate.** Land commits 3-4 only if `extent_estimator_vs_executions` reaches 1000 per frame on some workload, on any of the 4 paths. Read it on the bench tip or 8a31d08f. On 2c079148, read `extent_estimator_vs_indices`. Counter data so far comes only from small smoke runs and is far below the gate. If the gate fails, drop commit 4, and decide whether commit 3 stays as coverage. Also decide if the scan should cover `_with_scissor=true`.
- **Release A/B runs** are still needed on the benchmark machines: commit 1 vs 2 on "AnalyzeUcode on 64 fresh shaders", and commit 3 vs 4 on the estimator rows plus `bench_compare counters`, 5 vs 5. An end-to-end A/B on the XDK samples is also needed.
- Smoke numbers only (RelWithDebInfo, 5 samples, synthetic shaders, not a verdict). AnalyzeUcode on 64 shaders went from about 2.3 ms to 93 us. The forced-disassembly row is about 1.05 ms. The estimator grid went from 21.2 ms to 2.46 ms. The quad went from 3.6 us to 2.35 us. Auto-index barely moved.
- The forced-disassembly row exists only on the B side, so `bench_compare` marks it as "rerun". Read it by hand.
- The benchmark cases fail their after-measure checks under `--skip-benchmarks`, like the existing ones on the bench tip.
- The counter value check runs only in non-Release test builds.
- The #30 gate needs Windows for the D3D12 paths. No Mac run is planned.
- Maintainer decisions: bitmap or sort-unique? A separate fix to zero interpreter temps per run? Should the 3-argument `AnalyzeUcode` be public or test-only? Keep or drop the B-only benchmark row?
