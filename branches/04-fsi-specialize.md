# perf/fsi-specialize

Items #10, #11 and #12: build draw state into Vulkan FSI pixel shaders so they stop choosing it at run time.

## What it does

On the fragment shader interlock (FSI) path, every pixel shader decides at run time whether depth and stencil are on, how many MSAA samples there are, which color formats RT0-RT3 use and whether to blend. That makes the modules large. Depth-off draws also run the whole guest shader inside the interlock.

The branch adds a second view of the pixel modification, `pixel_interlock`. It reuses the host-RT-only bits (`depth_stencil_mode` and the two premultiply bits) and the free bits. They hold depth/stencil off, the sample count, a no-blending flag, a formats-baked flag and the RT0-RT2 formats. A zero field selects today's generic code.

The pipeline cache only calls `draw_state::GetInterlockPixelShaderState` and `SPIRVShaderTranslator::SetInterlockPixelModification`, so the register-to-bit mapping can be unit-tested. No command processor file changes.

## Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

| Item | Edge commit | What was taken |
|---|---|---|
| #10 | none (new here) | - |
| #11 | [830e60518](https://github.com/has207/xenia-edge/commit/830e60518) "[GPU] Specialize FSI pixel shaders for the guest MSAA sample count" | Idea only, adapted: here a zero count keeps the generic path, so no per-count depth-only shader is needed. |
| #12 | [8d75a1779](https://github.com/has207/xenia-edge/commit/8d75a1779) "[GPU] Specialize FSI pixel shaders for render target formats & blending" | Its encoding was not portable as is, so it was re-done. |

## Commits

Base 9c4591aa, head 27fd4757.

| SHA | Subject |
|---|---|
| ce6334b2 | refactor(gpu): decide Vulkan sample rate shading from the depth mode on host render targets only |
| 7030c674 | feat(gpu): add the draw state that interlock pixel shaders specialize for |
| d9e2974a | perf(gpu): begin the FSI interlock after the shader for draws without depth and stencil |
| 98326dce | perf(gpu): build the guest MSAA sample count into FSI pixel shaders |
| 7187de83 | perf(gpu): build the RT0 to RT2 formats into FSI pixel shaders |
| dbecede0 | perf(gpu): leave the blending out of FSI pixel shaders when no render target blends |
| 81d4f7ea | docs(bench): list the FSI specialization translation benchmark |
| 05fb64a3 | fix(gpu): rewrite the Vulkan pipeline storage with the kept descriptions after skipping unsupported ones |
| 27fd4757 | perf(gpu): drop stored FSI pipelines with a generic pixel shader that draws no longer ask for |

## Differs from the plan

- Commits 8 and 9 were not in the plan. Old generic FSI entries in a pre-branch `.fsi.vk.xpso` would be built at every startup and never used. Commit 9 drops them on load.
- Commit 8 fixes an older bug that commit 9 would have made worse. After skipping unsupported entries, the load truncated the file to the kept count. That kept skipped entries on disk and dropped kept ones at the end. Now the file is rewritten with the kept entries.
- Neither `PipelineDescription::kVersion` nor `Modification::kVersion` is bumped. Commit 9 takes the place of a bump, for the FSI file only. The host-RT `.fbo.vk.xpso` file is unchanged.
- RT3 keeps the run-time format switch. Four baked formats do not fit in the bits.
- `IsSampleRateShading` is public, because the pipeline cache calls it.
- The baked-count and baked-format helpers return empty outside FSI pixel shaders, so host-RT alpha to coverage keeps its switch.
- Sample mask, A2C, pack and unpack became per-count or per-format lambdas shared by the switch and baked paths. The generic module size is unchanged (32714 words).
- The MSAA flags in the depth test and EDRAM offsets become bool constants. The selects stay; they are not folded in C++.
- Nothing was skipped.

## Tests

- `draw_state_test.cpp`: 6 cases for the register rules (z or stencil on, over-4x, only written RTs, empty mask, RT3 blending, bits outside `0x1FFF1FFF`).
- `spirv_translator_test.cpp`:
  - bit layout and encoders; the sample-rate guard
  - depth-off draws sample textures before the interlock
  - no sample-count, format or blend-factor switch when baked
  - each of 12 baked formats emits that format's pack and unpack code; RT3 keeps its switch
  - a 2 x 3 x 13 x 2 x 2 matrix (demote, count, format or generic, depth off, blend) checks phis and interlock dominance
  - late-path shaders writing depth stay valid
  - only modifications with a sample count are kept from storage (the commit 9 check)
- `pipeline_storage_test.cpp` (new): the rewrite keeps the header and the kept descriptions in order, and leaves only the header when none are kept.
- Benchmark case "SPIR-V translation of specialized FSI pixel shaders" CHECKs that each variant is smaller than generic.

Smoke run words (each row adds to the one before it):

| Variant | Words |
|---|---|
| generic | 32714 |
| depth off | 29806 |
| + 1x | 18308 |
| + 4x (instead of 1x) | 29628 |
| + 1x, RT0 8_8_8_8 | 15189 |
| + no blending | 13291 |

## Review focus

- `spirv_translator_rb.cpp`: `CompleteFragmentShaderInMain` and the pack/unpack refactor. About 1050 changed lines, the bulk of the non-test change. A wrong baked path corrupts EDRAM silently. Check that the lambda split did not change the generic path.
- `SetInterlockPixelModification` and `FSIBakedRTFormat`. Formats are baked from the draw's color mask, but the baked path is chosen per RT the shader writes. A shader-written RT with a zero draw mask gets format 0 (8_8_8_8) baked. Confirm the run-time mask always skips that RT.
- `vulkan/pipeline_cache.cpp` storage load. The skip and rewrite logic is outside unit_tests. Check the mix of unsupported, generic and corrupted entries, and the later truncate after pipeline creation.
- `IsSampleRateShading` and the bit aliasing in `spirv_translator.h`. Any future host-field reader that does not check the path would misread FSI bits.
- Commit 3's change to `FSIIsDepthStencilEarly`. It changes every early/late call site at once.

## Benchmark on Mac and Linux

Everything is Vulkan/SPIR-V. No commit is D3D12-only or Windows-only. The `[spirv][benchmark]` cases are CPU only and build on every platform. The Vulkan backend picks FSI from device features, with no Apple exclusion.

1. **Unit tests.** Build unit_tests and run `"[gpu]"`. The new draw_state, spirv_translator and pipeline_storage cases must pass.
2. **CPU benchmark setup.** Release, preset `linux-amd64` or `mac-arm64`, configure with `-DREXTEST_BENCHMARK_FILTER="[spirv][benchmark]"` (runs both SPIR-V cases). Per A/B, take 5 alternated runs per build, then run `tools/bench_compare.py rextest`.
3. **Generic FSI no-regression.**
   - A=9c4591aa, B=27fd4757. Case "SPIR-V translation of the synthetic corpus", rows "PS FSI, 4 tfetch and 32 ALU" and "loop PS FSI". Expect "no regression". The host-RT rows must not move either.
   - Also A=d9e2974a vs B=98326dce, and A=98326dce vs B=7187de83. Case "SPIR-V translation of specialized FSI pixel shaders", row "old: PS FSI generic, 4 tfetch and 32 ALU". Those two commits refactor the shared pack, unpack and sample-mask code.
4. **Per-item gain**, within one build (B=27fd4757, the same 5 CSVs). Case "SPIR-V translation of specialized FSI pixel shaders". Compare median `mean_ns` of the rows by hand. bench_compare only pairs rows with the same name, and each row first appears at its own commit, so a commit A/B only prints "missing" warnings.

   | Item | Commit | Row | Compare with |
   |---|---|---|---|
   | #10 | d9e2974a | new: PS FSI, depth and stencil off | old: PS FSI generic, 4 tfetch and 32 ALU |
   | #11 | 98326dce | new: PS FSI, depth and stencil off, 1x MSAA (and 4x MSAA) | the depth-off row |
   | #12a | 7187de83 | new: PS FSI, depth off, 1x, RT0 8_8_8_8 | the 1x row |
   | #12b | dbecede0 | new: PS FSI, depth off, 1x, RT0 8_8_8_8, no blending | the RT0 row |

   Word counts are only in the console and the XML (WARN lines). They should match on every OS: 32714 / 29806 / 18308 / 29628 / 15189 / 13291.
5. **End-to-end setup** (Linux native Vulkan; Mac only if FSI comes up). RelWithDebInfo app builds at A and B, same settings on both: `--gpu.vulkan.render_target_path=fsi`, `--perf.counters_csv=<run>/counters.csv`, `--perf.gpu_timing=true`, `--perf.exit_after_seconds=60`. Give each build its own `--app.cache_root`. 1 warm-up run per build, then 5 alternated runs.
   - In every `.info`, check `render_path=fsi`. If it says `host_rt`, the GPU refused FSI and this step does not apply. Check `gpu_timing=on`; if unavailable, use `frame_time_us` only.
   - Whole branch: A=9c4591aa, B=27fd4757.
   - Per item: 7030c674 vs d9e2974a, d9e2974a vs 98326dce, 98326dce vs 7187de83, 7187de83 vs dbecede0.
   - Compare: `bench_compare.py counters --metric median:gpu_busy_us --metric total:pipeline_cache_misses --metric total:pipelines_created_on_gpu_thread`.
   - Expect lower `frame_time_us` and `gpu_busy_us`. `pipeline_cache_misses` may rise from the extra permutations. `draw_calls` and `vertices_processed` must match.
   - The gain needs FSI draws with depth and stencil off and RT0-RT2 only. Check with `--gpu.xenos.dump_shaders` (modification bits 46-62).
6. **Storage, Vulkan FSI.**
   - A=05fb64a3, B=27fd4757. Fill a fresh cache_root by running 9c4591aa once on the FSI path. Copy the folder. Start each build twice on its own copy.
   - On B's first start, the line "Pipeline storage filtering kept N descriptions (skipped U unsupported, G generic interlock, C corrupted)" must show G>0. On the second start G=0.
   - On the second start, compare the "Translated N shaders ... milliseconds" and "Created N graphics pipelines from Vulkan storage ... milliseconds" lines and `total:pipelines_created_on_gpu_thread`.
   - A=81d4f7ea, B=05fb64a3: only visible when the file holds unsupported entries, such as a cache taken from another GPU. Check the kept count and the file size after load.
7. **Nothing to measure:** ce6334b2 (sample-rate guard refactor), 7030c674 (draw-state helper, not yet used), 81d4f7ea (docs). The default host-RT path is unchanged; an optional A/B of 9c4591aa vs 27fd4757 without `render_target_path` should give "no regression".

## Still open

- No end-to-end numbers yet. Needs a Vulkan FSI A/B on a title (frame time, GPU busy time, pipeline cache misses after warm-up) and a release-mode benchmark A/B. Gains are estimates.
- Storage A/B on a warm FSI cache_root: skip counts, the rewrite, startup time and pipelines created on the first and second start.
- Output gate: specialized must match generic across formats, blend, mask, MSAA and depth on/off. Pending. spirv-val on dumped shaders of each variant, once by hand, is pending too.
- Unverified preconditions: that the hot FSI draws have depth and stencil off and do not write RT3.
- Mac (M2, Apple clang, libc++, MoltenVK) and Linux x64 (clang, libstdc++): unit_tests, including `pipeline_storage_test.cpp` and the new `[spirv][benchmark]` case, still has to be built and run. The new code uses only standard headers and the `rex::platform` file helpers. Steps are in "Benchmark on Mac and Linux" above.
- End-to-end FSI on Mac and Linux applies only where vulkaninfo reports pixel or sample interlock plus `fragmentStoresAndAtomics`, `sampleRateShading` and `standardSampleLocations`, with enough per-stage storage buffers, and only with `--gpu.vulkan.render_target_path=fsi`. With `host_rt` the branch only changes how storage drops unsupported entries (commit 8). Whether MoltenVK takes the FSI path is not checked yet.
- The base branch's `docs/site/pages/running-benchmarks.md` still says the FSI path does not work on the M2 with MoltenVK. That is unverified and should be fixed on the base branch.
- Questions for the maintainer:
  - Is the permutation growth OK?
  - Is the aliased layout with RT3 left at run time OK?
  - Is dropping generic FSI entries on load OK in place of a version bump?
  - Is it OK that commit 8 removes unsupported entries from a cache_root shared between GPUs?
- Known limits: `depth_stencil_off` comes from the normalized depth control only. When the command processor turns depth off at run time (depth buffer aliasing a color RT), the draw stays on the generic path. It is correct but not specialized. The existing late-path derivative issue in non-uniform control flow is not touched.
- Unit tests at the head (Windows): 2737 cases, 2720 passed, 15 skipped, and 2 failures that were already expected.
