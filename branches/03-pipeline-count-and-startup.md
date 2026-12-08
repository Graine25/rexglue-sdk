# perf/pipeline-count-and-startup

Covers #16, #18 and #29. Goal: create fewer pipelines and load stored shaders faster at startup.

## What it does

Vulkan used one blend factor table for both the color and the alpha slots. So alpha-slot pairs that blend the same, such as SRC_COLOR and SRC_ALPHA, made different pipeline keys (#16). The table now lives in a device-free header, and the alpha slots get their own map. In that map, SRC_ALPHA_SATURATE maps to ONE.

Vulkan translated stored shaders one at a time on one thread. Now they are grouped per ucode hash and translated on several threads, as D3D12 already does (#18).

D3D12 baked the depth bias into every PSO. On devices with OPTIONS16 dynamic depth bias, the key now keeps zero bias, PSOs get the dynamic flag, and the command processor sets the bias for each draw (#29).

## Commits

| SHA | Subject |
|---|---|
| 3b4498ad | refactor(gpu): move the Vulkan blend factor map into a device-free header |
| 86c63e58 | perf(gpu): give the Vulkan alpha blend factors their own map |
| 7c1e2082 | test(gpu): add a multithreaded row to the SPIR-V corpus benchmark |
| 9df670a8 | refactor(gpu): lock the Vulkan texture binding layout map |
| 813710a5 | feat(gpu): add a helper that runs shader translation groups on several threads |
| 48ee02bf | perf(gpu): translate the Vulkan pipeline storage shaders on several threads |
| bd34b92d | refactor(gpu): compute the D3D12 depth bias of a draw in draw_state |
| d50bd1d3 | feat(gpu): detect D3D12 dynamic depth bias support |
| 39c71aa3 | feat(gpu): record RSSetDepthBias in the D3D12 deferred command list |
| 17539458 | perf(gpu): set the D3D12 depth bias per draw instead of in the pipeline |

## Differs from the plan

No item was skipped.

- Vulkan `kVersion` is set to 0x20261208, the branch date. It needs another bump if the merge lands later.
- The benchmark commit also adds a baseline row: idle threads released and joined, with no shaders.
- If every `Thread::Create` fails, the caller runs the work itself, so no group is dropped. A debug assert fires.
- `dump_shaders` is read once on the caller. `TranslateAnalyzedShader` still reads it on the worker, as D3D12 does.
- At D3D12 storage load, every stored description is normalized and rehashed, not only ones with a nonzero bias. A stored -0.0f slope then still matches.
- Under ROV, the PSO flag and the per-draw set are both skipped.

## Tests

- `vulkan_blend_factor_test.cpp` pins the color map and checks that alpha-slot pairs map equal. With the old shared map, 14 assertions fail.
- `translation_threads_test.cpp`: each group runs exactly once. One thread runs them in order on the caller. A synthetic corpus gives the same SPIR-V on 1 and 8 threads.
- `draw_state_test.cpp`: D24S8 and D24FS8 rounding, the sign, the back-face fallback, and non-polygonal draws.
- The full unit suite passes in declared and random order. D3D12 was built locally in RelWithDebInfo after every commit.

## Review focus

- `d3d12/pipeline_cache.cpp`, storage load. The normalized copy and its new hash must reach the duplicate check, the runtime copy, the creation and the emplace. Otherwise the runtime lookup misses.
- `d3d12/command_processor.cpp`, `UpdateFixedFunctionState`. Check the dirty tracking: the bias is marked dirty at submission start and in `SetExternalPipeline`. The set must always come after a flagged guest PSO is bound. The slope must match what the PSO used to bake.
- `vulkan/pipeline_cache.cpp`, storage loop, and `translation_threads.h`. Is `TranslateAnalyzedShader` safe on several threads? `layouts_mutex_` now guards the layout map. Check for any other shared member.
- `vulkan/blend_factor_map.h`. The alpha map, and how it interacts with the `constantAlphaColorBlendFactors` fallback on portability devices.
- `d3d12/deferred_command_list.cpp`. List9 is queried lazily. Without it, the bias call silently does nothing.

## Still open

- **No measurements yet.**
  - #16 and #29: pipeline cache misses, A/B.
  - #18: the storage translation log with a warm cache, plus the Catch2 rows with 5 alternations.
  - All of these need an A/B on the XDK samples. Expect about zero gain from #16 and #29 on those samples. The synthetic corpus smoke run only showed that threading works. It is not a measurement.
- **Windows.**
  - No Release build of the D3D12 backend yet.
  - Not yet checked on the Windows test machine: the OPTIONS16 log line, a debug layer run, and frame captures with the per-draw bias.
  - Not yet checked: biased storage from commit 9 gives hits on commit 10.
  - PR CI builds only Linux, so it will not compile the D3D12 changes.
- **The maintainer.**
  - Commit 10 edits the D3D12 command processor and needs the maintainer's agreement.
  - Commits 1-6 can merge alone if needed. Commits 1-9 can too.
  - Also for the maintainer: the Vulkan bump with no D3D12 bump, and whether the nightly SDK has OPTIONS16 and List9.
- **Known limit.** Shareable storage written on a dynamic-bias device stores zero bias. On a device without support, those pipelines preload with the wrong bias and miss at draw time. This is documented in a code comment. The alternative is to store the real bias separately.
- **Spec question.** Does the dynamic bias survive PSO changes, and what is its initial value? The code marks it dirty conservatively.
- **Mac.** No runs. #16 and #18 touch the Vulkan path that MoltenVK uses.
- **Optional follow-ups.** Map D3D12 alpha 16 to ONE as well. Normalize factors for MIN/MAX in the key.
- **Separate fixes.** Vulkan constant-alpha replication on MoltenVK. The MIN/MAX premultiply check misses SrcColor in the alpha slot.
- **Pushed.** The branch is on the fork at 17539458.
