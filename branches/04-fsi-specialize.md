# perf/fsi-specialize

Items #10, #11 and #12: build draw state into Vulkan FSI pixel shaders so they stop choosing it at run time.

## What it does

On the fragment shader interlock (FSI) path, every pixel shader decides at run time whether depth and stencil are on, how many MSAA samples there are, which color formats RT0-RT3 use and whether to blend. That makes the modules large. Depth-off draws also run the whole guest shader inside the interlock.

The branch adds a second view of the pixel modification, `pixel_interlock`. It reuses the host-RT-only bits (`depth_stencil_mode` and the two premultiply bits) and the free bits. They hold depth/stencil off, the sample count, a no-blending flag, a formats-baked flag and the RT0-RT2 formats. A zero field selects today's generic code.

The pipeline cache only calls `draw_state::GetInterlockPixelShaderState` and `SPIRVShaderTranslator::SetInterlockPixelModification`, so the register-to-bit mapping can be unit-tested. No command processor file changes.

## Commits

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

- Commits 8 and 9 were not in the plan. Review found that old generic FSI entries in a pre-branch `.fsi.vk.xpso` would be built at every startup and never used. Commit 9 drops them on load.
- Commit 8 fixes an older bug that commit 9 would have made worse. After skipping unsupported entries, the load truncated the file to the kept count. That kept skipped entries on disk and dropped kept ones at the end. Now the file is rewritten with the kept entries.
- Neither `PipelineDescription::kVersion` nor `Modification::kVersion` is bumped. Commit 9 takes the place of a bump, for the FSI file only. The host-RT `.fbo` file is unchanged.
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

## Still open

- No end-to-end numbers yet. Needs a Windows Vulkan FSI A/B on the XDK samples: frame time, GPU busy time, pipeline cache misses after warm-up, and a release-mode benchmark A/B. Gains are estimates.
- Storage A/B on a warm FSI cache: skip counts, the rewrite, startup time and pipelines created on the first and second start.
- Output gate: specialized must match generic across formats, blend, mask, MSAA and depth on/off. Pending.
- Unverified preconditions: that the hot FSI draws have depth and stencil off and do not write RT3.
- spirv-val on dumped shaders of each variant, once by hand.
- Maintainer questions:
  - Is the permutation growth OK?
  - Is the aliased layout with RT3 left at run time OK?
  - Is dropping generic FSI entries on load OK in place of a version bump?
  - Is it OK that commit 8 removes unsupported entries from a cache folder shared between GPUs?
- Mac: nothing to run. MoltenVK has no FSI.
- Known limits: `depth_stencil_off` comes from the normalized depth control only. When the command processor turns depth off at run time (depth buffer aliasing a color RT), the draw stays on the generic path. It is correct but not specialized. The existing late-path derivative issue in non-uniform control flow is not touched.
- Unit tests at the head: 2737 cases, 2720 passed, 15 skipped, and 2 failures that were already expected.
