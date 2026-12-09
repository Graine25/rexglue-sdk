# perf/shader-cpu-work

Items #31 and #30: cut CPU work spent on shaders. Disassemble ucode only when someone will read it, and run the CPU vertex shader once per distinct index.

## What it does

`Shader::AnalyzeUcode` always built the full ucode disassembly, even though only two places read it: the shader dump (`gpu.xenos.dump_shaders`) and one D3D12 dev log line. Now the 2-argument overload builds it only when a dump path is set or the `gpu` log category is enabled at `kDev`. A new 3-argument overload can force it on. The disassembly buffer is now passed to the Gather helpers as a pointer, and every write is guarded with a null check.

For #30, `DrawExtentEstimator::EstimateVertexMaxY` interpreted the VS once per index. Indexed meshes repeat each vertex many times. The result depends only on the clamped index, so a 2^24-bit bitmap (2 MiB, allocated on first use) now skips repeats. A list of the set indices is used to clear the bitmap after each draw.

## Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

- **#31**: none (new here). No edge commit covers it.
- **#30**: none (new here). No edge commit covers it.
- **#30, context only**: [c47487a9b](https://github.com/has207/xenia-edge/commit/c47487a9b) "[GPU] Clip X and Y at the guard band and cull past the discard band". Not ported. It is in the edge history of `draw_extent_estimator.cc`.
- **#30, context only**: [e1f4a0d00](https://github.com/has207/xenia-edge/commit/e1f4a0d00) "[GPU] Put tiling window offsets in EDRAM bases". Not ported. It is in the edge history of `draw_extent_estimator.cc`.

A later port of c47487a9b or e1f4a0d00 must keep the once-per-distinct-index loop and the bitmap cleanup.

## Commits

| SHA | Subject |
|---|---|
| 127ca20f | test(gpu): add an AnalyzeUcode benchmark on fresh corpus shaders |
| 255e0abe | perf(gpu): format the ucode disassembly only for a shader dump or the GPU dev log |
| 207e9bc5 | test(gpu): add CPU vertex shader extent estimate tests and benchmarks |
| add6d806 | perf(gpu): run the CPU vertex shader once per distinct index in the extent estimator |

Base: 9c4591aa, the tip of `bench/gpu-measurement`. The branch changes 11 files (1 new), +756/-50.

## Differs from the plan

- Nothing was skipped. #30 (commits 3-4) is in the branch, but its gate has not been checked yet.
- New counter `extent_estimator_vs_indices`. After commit 4, `extent_estimator_vs_executions` counts distinct indices only. Without the new counter, a gate scan on the branch tip would read too low. The Xenos counter table grows from 31 to 32 entries.
- The test accessor is `GetVertexBindings()`, not `vertex_bindings()`, because clang-tidy wants CamelCase.
- The extent tests put the index buffer at 0x100000 and the vertex buffer at 0x200000. Lower addresses would make the 23814-index grid overlap the vertex buffer.
- The extent benchmark VS has all float constants at 0, so its estimate is 0. It still runs the full VS per index, so the timing holds.
- The undefined fetch opcode test (#727) in `shader_translation_test.cpp` now calls the forced overload, because it reads the buffer.

## Tests

- Analysis gives the same results with and without disassembly. This covers the corpus, a loop shader, a big-endian fetch program and a new hand-built control flow program (alloc, cond_exec with serialize, cond_exec_pred, cond_call, cond_jmp, exec, return). It compares bindings, vertex bindings, the constant register map field by field, labels and flags.
- The disassembly appears only with the dev log or a dump path (3 sections). Both shader tests fail on the old always-on code.
- Extent estimator: repeated vs distinct indices, reset indices, reads past the DMA size, and min/max clamping. Also a once-per-distinct-index test that fails on commit 3. In perf counter builds (not Release) it also checks counter deltas of 600 indices and 100 runs.
- A counter table check that runs in Release too. Full unit_tests, clang-format and clang-tidy are clean on the final tree.
- All of this ran on Windows only (clang-cl, MSVC STL).

## Review focus

- `translator.cpp`, `AnalyzeUcode` and the Gather helpers. A missed null guard would crash on real shaders. Check every `Disassemble`/`Append` site, including the label lookup and the "invalid fetch opcode" text.
- `translator.cpp`, the 2-argument overload. It reads `log::gpu.IsEnabled(kDev)` once per shader. If the dev log is turned on at run time, shaders analyzed earlier log an empty disassembly.
- `draw_extent_estimator.cpp`, the dedup loop. The `continue` sits after the past-DMA read, the reset skip and the clamp, and before the VS run. The bitmap is cleared from `executed_indices_` after the loop. Check that no early exit skips that cleanup.
- Exactness of the dedup. The interpreter keeps temp registers between runs. The skip is exact only if the VS writes a temp before reading it. Old code could, in theory, give an index-order-dependent result.
- `draw_extent_estimator_test.cpp`, the Catch2 listener. It registers the Xenos counters at run start, because `REX_PERF_ADD` caches its lookup on first call. Without it, results would depend on test order.

## Benchmark on Mac and Linux

Base 9c4591aa. All 4 commits should build and run unchanged on macOS arm64 and Linux x64. None of the code is D3D12-only.

1. **Pairs**
   - #31 (disassembly on demand): A = 127ca20f, B = 255e0abe
   - #30 (one CPU VS run per distinct index): A = 207e9bc5, B = add6d806

2. **Micro build** (Release, one worktree per commit)
   - Mac: `cmake --fresh --preset mac-arm64 -DREXTEST_BENCHMARK_FILTER="<case>"`
   - Linux: the same with `--preset linux-amd64`
   - Run: `cmake --build out/build/<preset> --config Release --target rextest_benchmark_all`
   - Order A, B, A, B until each has 5 CSVs.
   - Keep the machine plugged in. On a Mac laptop, turn Low Power Mode off and check that `pmset -g therm` is clean. Keep the default 100 ms warm up.
   - Compare: `python tools/bench_compare.py rextest --a "<A>/out/build/<preset>/rextest/rextest-benchmark-<A sha>-Release-*.csv" --b "<B>/out/build/<preset>/rextest/rextest-benchmark-<B sha>-Release-*.csv"`

3. **#31 micro**: case "Analyzing the ucode of fresh corpus shaders"
   - Verdict row: "AnalyzeUcode on 64 fresh shaders". Expect faster. A Windows smoke run went from about 2.3 ms to 93 us.
   - "AnalyzeUcode on 64 fresh shaders with the disassembly" exists on B only. It shows as rerun (0 vs 5). Read it by hand. It should be close to A's figure.
   - The WARN line must say gpu dev log 0 and dump_shaders length 0. Do not set `log.categories.gpu=dev` or `gpu.xenos.dump_shaders`.

4. **#30 micro**: case "CPU vertex shader extent estimate"

   | Row | Expect |
   |---|---|
   | 64x64 grid, 23814 indices of 4096 vertices | Faster (about 8x on Windows) |
   | 4096 auto-indexed vertices | All distinct. No regression |
   | a 6-index quad | Faster or no regression |
   | baseline: an empty call | Unchanged |

5. **Shortcut**: `-DREXTEST_BENCHMARK_FILTER="[gpu][benchmark]"` runs both cases, and the other GPU cases. Add `--filter "<case>"` to bench_compare to read one case.

6. **#30 end to end** (RelWithDebInfo, since Release compiles the counters out)
   - A = 207e9bc5, B = add6d806, Vulkan driver.
   - Mac: `--gpu.vulkan.render_target_path=fbo` (host RT only).
   - Linux: `fbo`, and `fsi` if the driver offers it.
   - Use the launch settings in `running-benchmarks.md` (vsync off, 1280x720, `perf.exit_after_seconds=41`, `perf.exit_after_frames=400`). Keep `gpu.xenos.execute_unclipped_draw_vs_on_cpu=true` (the default).
   - Optional: `--gpu.xenos.execute_unclipped_draw_vs_on_cpu_with_scissor=true` on BOTH builds, or the script refuses the runs.
   - 5 vs 5, alternating, 15 s idle between launches.
   - Compare: `python tools/bench_compare.py counters --a "<A runs>/*/counters.csv" --b "<B runs>/*/counters.csv" --target extent_estimator_vs_executions`
   - Read by hand: A's `total:extent_estimator_vs_executions` should equal B's `total:extent_estimator_vs_indices`. The script drops `vs_indices` because A lacks it.
   - Gate: the max per frame of `vs_executions` on A (or `vs_indices` on B) must reach 1000. Near 0 means the scene never calls the estimator, and the frame time says nothing about #30.

7. **#31 end to end** (Vulkan, no counter)
   - Give each build its own `app.cache_root`. Warm it with one launch.
   - Then take 5 alternating launches per build. Read the log line "Translated N shaders from the Vulkan storage in X milliseconds".
   - N must match between A and B. The time includes SPIR-V translation, so expect a small change. bench_compare cannot read this.

8. **Not measurable on Mac/Linux**
   - The D3D12 RTV and ROV paths (half of the #30 gate scan)
   - The D3D12 dev log line that reads the disassembly
   - Vulkan FSI on MoltenVK

9. **Sanity check first**: `unit_tests "[gpu]"` in Debug or RelWithDebInfo also runs the counter delta check (600 indices, 100 runs). Release skips those deltas but keeps the execution count and counter table checks.

## Still open

- **#30 gate is not checked.** `extent_estimator_vs_executions` must reach 1000 per frame on some workload. Read it on the bench tip or 207e9bc5. On add6d806, read `extent_estimator_vs_indices`. Mac/Linux can cover the Vulkan paths. D3D12 RTV/ROV still needs Windows. If the gate fails, drop add6d806 and decide whether 207e9bc5 stays.
- **Release A/B, 5 vs 5, on Mac and Linux.** 127ca20f vs 255e0abe on "AnalyzeUcode on 64 fresh shaders". 207e9bc5 vs add6d806 on the four estimator rows plus `bench_compare counters`. The forced-disassembly row is B-only, so read it by hand. An end-to-end A/B on a real workload is also still needed.
- **Mac/Linux confirmation.** The branch has only been built and tested on Windows (clang-cl, MSVC STL). Still to confirm: the new tests and benchmarks compile and pass with Apple clang/libc++ and Linux clang/libstdc++, and the 2 MiB first-use bitmap behaves with 16 KiB pages.
- Smoke numbers only so far (RelWithDebInfo, 5 samples, synthetic shaders, not a verdict). AnalyzeUcode on 64 shaders went from about 2.3 ms to 93 us. The forced-disassembly row is about 1.05 ms. The estimator grid went from 21.2 ms to 2.46 ms. The quad went from 3.6 us to 2.35 us. Auto-index barely moved.
- The AnalyzeUcode case fails its after-measure check under `--skip-benchmarks`, like the existing case on the bench tip.
- **Open questions:**
  - Bitmap or sort-unique dedup?
  - A separate fix to zero interpreter temps per run?
  - Is the 3-argument `AnalyzeUcode` public or test-only?
  - Keep the B-only benchmark row?
  - Should the gate scan cover `_with_scissor=true`?
