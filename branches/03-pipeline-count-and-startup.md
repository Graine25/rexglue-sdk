# perf/pipeline-count-and-startup

Covers #16, #18 and #29. Goal: create fewer pipelines and load stored shaders faster at startup.

## What it does

**#16.** Vulkan used one blend factor table for both the color and the alpha slots. So alpha-slot pairs that blend the same, such as SRC_COLOR and SRC_ALPHA, made different pipeline keys. The table now lives in a device-free header, and the alpha slots get their own map. In that map, SRC_ALPHA_SATURATE maps to ONE.

**#18.** Vulkan translated stored shaders one at a time on one thread. Now they are grouped per shader (ucode hash) and translated on several threads, as D3D12 already does.

**#29.** D3D12 baked the depth bias into every PSO. On devices with OPTIONS16 dynamic depth bias, the key now keeps zero bias, PSOs get the dynamic flag, and the command processor sets the bias for each draw.

## Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

**#16**
- Edge: [e9a5c8328](https://github.com/has207/xenia-edge/commit/e9a5c8328), re-committed as [53061c63f](https://github.com/has207/xenia-edge/commit/53061c63f), "[Vulkan] Use dedicated alpha blend factor map for alpha srcb/dest blend".
- Taken as a reference only. The map is written fresh here, in a device-free header.

**#18**
- Edge: [1b242658e](https://github.com/has207/xenia-edge/commit/1b242658e), "[Vulkan] Lock the binding layout tables during parallel shader translation".
  - Adapted as the layout lock in 1dddf732.
- Edge: [462a1ac85](https://github.com/has207/xenia-edge/commit/462a1ac85), "[GPU] Publish a shader translation's validity before is_translated()".
  - Checked, not ported. The threads are joined before the translation flags are read.
- Unconfirmed: which edge commit first added the parallel storage translation. It is one of:
  - [64e51c544](https://github.com/has207/xenia-edge/commit/64e51c544) "[GPU] Add vulkan shader disk storage / startup loading"
  - [f1aa4ea24](https://github.com/has207/xenia-edge/commit/f1aa4ea24) "[Vulkan] Add shader disk storage / startup loading"
  - [f2442d6e9](https://github.com/has207/xenia-edge/commit/f2442d6e9) "[macOS/Metal/Vulkan] Compile shaders and pipelines asynchronously"
  - The helper here follows the D3D12 driver, not edge.

**#29**
- Edge: [1b1002ca4](https://github.com/has207/xenia-edge/commit/1b1002ca4), "[D3D12] Set depth bias dynamically when the device supports it".
- Taken as a reference only.

## Commits

| SHA | Subject |
|---|---|
| 3b4498ad | refactor(gpu): move the Vulkan blend factor map into a device-free header |
| 86c63e58 | perf(gpu): give the Vulkan alpha blend factors their own map |
| 78448112 | test(gpu): add a multithreaded row to the SPIR-V corpus benchmark |
| 1dddf732 | refactor(gpu): lock the Vulkan texture binding layout map |
| 74a5f43a | feat(gpu): add a helper that runs shader translation groups on several threads |
| 3b1e1d59 | perf(gpu): translate the Vulkan pipeline storage shaders on several threads |
| d140dca3 | refactor(gpu): compute the D3D12 depth bias of a draw in draw_state |
| 6f5e2144 | feat(gpu): detect D3D12 dynamic depth bias support |
| fae8e0de | feat(gpu): record RSSetDepthBias in the D3D12 deferred command list |
| 1d09484d | perf(gpu): set the D3D12 depth bias per draw instead of in the pipeline |

### Changes since the first push

Commits 3-10 have new SHAs. Commits 1-2 are unchanged.

- **Commit 3, benchmark.** The N-thread row now schedules work as `RunTranslationGroups` does.
  - Each thread has its own translator and takes the next shader from a shared atomic index, reset before each round. The fixed `j % threads` split is gone.
  - Thread creation stays outside the timed region. The threads come from `ThreadPool`, as contributing.md requires.
  - `PreparedSPIRV` gains `Translate(SPIRVShaderTranslator&)` and a static `MakeTranslator(options)`.
  - A clang-tidy `performance-inefficient-vector-operation` finding on the new loop was fixed with `reserve()`.
- **Commit 3, docs.** In running-benchmarks.md, the `SPIR-V translation of the synthetic corpus` cell names the 1-thread and N-thread rows and the idle-thread baseline.
  - A new paragraph says N is the logical processor count minus one (at least 1), and the case prints it.
  - It says `bench_compare.py` cannot pair the two rows. The speedup is the 1-thread median divided by the N-thread median of the same build. That ratio is an upper bound for the startup gain.
- **Commit 6, docs.** thread-list.md: the `Shader Translation` row now says the Direct3D 12 or Vulkan driver.
- **Commit 6, docs.** running-benchmarks.md has a new section, "Translation of the Stored Shaders at Startup".
  - No counter holds this time, so `bench_compare.py` gives no verdict. The log line is the figure.
  - Warm one folder once with B and freeze it.
  - A and B need the same pipeline storage version, the larger of `PipelineDescription::kVersion` and `Modification::kVersion`. Otherwise the storage is discarded and no line prints.
  - Copy the warm folder to a new cache_root before every run, because runs add to the storage.
  - Do 5 alternating runs, check the shader count is equal in every run, and compare the median milliseconds.

## Differs from the plan

No item was skipped.

- Vulkan `kVersion` is set to 0x20261208, the branch date. It needs another bump if the merge lands later.
- The benchmark commit also adds a baseline row: N idle threads released and joined, with no shaders.
- If every `Thread::Create` fails, the caller runs the work itself, so no group is dropped. A debug assert fires.
- `dump_shaders` is read once on the caller. `TranslateAnalyzedShader` still reads it on the worker, as D3D12 does.
- At D3D12 storage load, every stored description is normalized and rehashed, not only ones with a nonzero bias. A stored -0.0f slope then still matches.
- Under ROV, the PSO flag and the per-draw set are both skipped.

## Tests

- `vulkan_blend_factor_test.cpp` pins the color map and checks that alpha-slot pairs map equal. With the old shared map, 14 assertions fail.
- `translation_threads_test.cpp`: each group runs exactly once. One thread runs them in order on the caller. A synthetic corpus gives the same SPIR-V on 1 and 8 threads.
- `draw_state_test.cpp`: D24S8 and D24FS8 rounding, the sign, the back-face fallback, and non-polygonal draws.
- The full unit suite passes on Windows in declared and random order. D3D12 was built in RelWithDebInfo after every commit.

## Review focus

- `d3d12/pipeline_cache.cpp`, storage load. The normalized copy and its new hash must reach the duplicate check, the runtime copy, the creation and the emplace. Otherwise the runtime lookup misses.
- `d3d12/command_processor.cpp`, `UpdateFixedFunctionState`.
  - Dirty tracking: the bias is marked dirty at submission start and in `SetExternalPipeline`.
  - The set must always come after a flagged guest PSO is bound.
  - The slope must match what the PSO used to bake.
- `vulkan/pipeline_cache.cpp` storage loop, and `translation_threads.h`. Is `TranslateAnalyzedShader` safe on several threads? `layouts_mutex_` is now taken around the layout map lookup. Check for any other shared member.
- `vulkan/blend_factor_map.h`. The alpha map, and how it interacts with the `constantAlphaColorBlendFactors` fallback on portability devices.
- `d3d12/deferred_command_list.cpp`. List9 is queried lazily. Without it, the bias call silently does nothing.

## Benchmark on Mac and Linux

**Setup**

1. Presets: `mac-arm64` on the M2, `linux-amd64` on Linux. Use one worktree per commit. Run `cmake --fresh --preset <p>` after each checkout.
2. First, on both platforms, check that ctest passes. The new cases are:
   - "The Vulkan color blend factor map matches the guest factors"
   - "Alpha slot factors that read the same alpha map to one host factor"
   - "Every translation group runs exactly once"
   - "One thread runs the groups in order on the caller"
   - "The corpus translates to the same SPIR-V on 1 and 8 threads"
   - "The D3D10 depth bias rounds the offset and converts the slope to pixels"
3. Catch2: build Release, configured with `-DREXTEST_BENCHMARK_FILTER="[spirv][benchmark]"`.
   - This runs only "SPIR-V translation of the synthetic corpus".
   - Run `cmake --build out/build/<p> --config Release --target rextest_benchmark_all` five times, alternating A and B.
4. Title runs: build RelWithDebInfo, which the counters CSV needs.
   - Use the launch settings from the docs plus `--gpu.driver=vulkan --gpu.vulkan.render_target_path=fbo`.
   - The Mac has the host RT path only. On Linux, also run fsi if RADV offers it.
   - Do 5 runs of A and 5 of B, alternating, with 15 s idle between them.
   - On the M2: AC power, Low Power Mode off, let it cool, and check `pmset -g therm` before each run.

**#16 Vulkan alpha blend factor map (Mac and Linux)**

5. A = 3b4498ad, B = 86c63e58. Give each run a new empty `--app.cache_root`. Never share it between A and B: the kVersion bump in B discards the storage of A.
6. Compare:
   `bench_compare.py counters --a <A>/*/counters.csv --b <B>/*/counters.csv --metric total:pipeline_cache_misses --metric total:pipelines_created_on_gpu_thread`
7. Expected:
   - `draw_calls` and `vertices_processed` equal.
   - Misses equal or lower, about zero change on simple scenes.
   - No frame time regression.
   - No Catch2 case covers this item.

**#18 Parallel Vulkan storage translation (Mac and Linux)**

8. Catch2 upper bound, one build, B = 3b1e1d59.
   - From the 5 CSVs, take the median `mean_ns` of "corpus of 64 shaders, host RT, 1 thread".
   - Divide it by the median of "corpus of 64 shaders, host RT, N threads".
   - The WARN line prints N, the logical cores minus 1 (7 on an M2).
   - `bench_compare.py` cannot pair these two rows. A Catch2 A/B from 74a5f43a to 3b1e1d59 would show no change, because the benchmark does not run the driver code.
9. Startup A/B: A = 74a5f43a, B = 3b1e1d59. Both use Vulkan kVersion 0x20261208, so they read the same storage.
10. Warm once with B on the fbo path for 41 s, with its own cache_root. Then freeze that folder. Do not warm with any commit before 86c63e58: its storage is discarded.
11. Start each A and B run from a fresh copy of the frozen folder.
    - Read the log line "Translated N shaders from the Vulkan storage in M milliseconds".
    - N must be equal in all runs. Compare the median of M over the 5 runs of each build.
    - Also run `bench_compare.py` with `--metric total:pipelines_created_on_gpu_thread`. It should show no regression.
12. 1dddf732 (layout lock) and 74a5f43a (helper only) have no separate figure. They are folded into step 11.

**#29 D3D12 dynamic depth bias (Windows only)**

13. d140dca3, 6f5e2144, fae8e0de and 1d09484d change only D3D12, apart from one helper in shared code (`draw_state`) and its unit test. They cannot be measured on Mac or Linux.
14. Optional Vulkan check on Mac or Linux: A = 3b1e1d59, B = 1d09484d, with an empty cache_root. The counters must match, with no frame time regression.
15. On Windows: D3D12 RTV, A = fae8e0de, B = 1d09484d, an empty cache_root per run, `--metric total:pipeline_cache_misses`. Also check that storage written by A gives hits in B.

## Still open

- **No measurements yet.**
  - #16: `total:pipeline_cache_misses` on Vulkan fbo.
  - #18: the storage log line by the new docs procedure, plus the Catch2 1-thread / N-thread ratio (Release, 5 runs).
  - #29: `total:pipeline_cache_misses` on D3D12 RTV, with A = fae8e0de.
  - These also need an A/B on real scenes. Expect about zero gain from #16 and #29 there. The synthetic corpus smoke run only showed that threading works. It is not a measurement.
- **Mac and Linux.**
  - macOS arm64 (Apple clang, libc++) and Linux x64 (clang, libstdc++) must confirm that unit_tests compiles and passes with the changed `shader_translate_helpers.h` and `spirv_translation_benchmark_test.cpp`.
  - The code uses only standard headers (`<memory>`, `<atomic>`, `<vector>`) and existing rex APIs. None of it is platform-specific.
  - #16 and #18 also touch the Vulkan path that MoltenVK uses.
- **Windows, commits 8-10.**
  - No Release build of `rexgpu-xenos-d3d12` yet.
  - Not yet checked on the RTX 3050 laptop: the OPTIONS16 log line, a debug layer run, and frame captures with the per-draw bias.
  - Not yet checked: biased storage from A (fae8e0de) gives hits on B (1d09484d).
  - PR CI builds only Linux, so it will not compile the D3D12 changes.
- **A/B for #18 and #29.**
  - Commits: for #18, A = 74a5f43a and B = 3b1e1d59. For #29, A = fae8e0de.
  - Procedure: warm the cache once with B, then give each run a fresh copy of that frozen folder. Check the shader count is equal in every run. Compare the median milliseconds over 5 alternating runs.
  - The Catch2 #18 figure is the 1-thread median divided by the N-thread median within one build, not a `bench_compare.py` verdict.
- **The maintainer.**
  - Commit 10 edits the D3D12 command processor and needs the maintainer's agreement.
  - The open questions from the plan, 1-8, still need the maintainer's answers.
  - Commits 1-6 can merge alone if needed. Commits 1-9 can too.
  - Also for the maintainer: the Vulkan bump with no D3D12 bump, and whether the nightly SDK has OPTIONS16 and List9.
- **Known limit.** Shareable storage written on a dynamic-bias device stores zero bias.
  - On a device without support, those pipelines preload with the wrong bias and miss at draw time.
  - This is documented in a code comment. The alternative is to store the real bias separately.
- **Spec question.** Does the dynamic bias survive PSO changes, and what is its initial value? The code marks it dirty conservatively.
- **Optional follow-ups.** Map D3D12 alpha factor 16 to ONE as well. Normalize factors for MIN/MAX in the key.
- **Separate fixes.**
  - Vulkan constant-alpha replication on MoltenVK.
  - The MIN/MAX premultiply check misses SrcColor in the alpha slot.
