# perf/rov-specialize

Items #13 and #14: build the D3D12 ROV pixel shader for the draw's fixed-function state instead of reading that state at run time.

## What it does

The ROV (DXBC) pixel shader is very large. It reads depth/stencil enable, the guest MSAA sample count, the RT color formats and the blend state from system constants at run time. So every shader carries the depth test, 4 unrolled sample loops, format switches and the whole blend block, even when a draw uses none of them.

The branch lets the DXBC pixel shader modification carry four kinds of state: depth/stencil off, the sample count (1x/2x/4x), the RT0-RT2 formats and no blend. Depth off, the three RT formats and no blend are new bits. The sample count reuses the `depth_stencil_mode` field, which was RTV-only. When a value is set, the translator leaves out the matching code.

`PipelineCache::GetCurrentPixelShaderModification` fills these values on the interlock path only, through a new device-free helper, `draw_state::GetInterlockPixelShaderSpecialization`. There is no command processor change.

Every new value is 0 for today's behavior. The generic output is checked through the unchanged benchmark sizes (PS ROV 104024 bytes, 4227 instructions).

## Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

| Item | Edge commit | What was taken |
|---|---|---|
| #13 | none (new here) | The ROV counterpart of the FSI work. |
| #14 | none (new here) | Edge's FSI commits [830e60518](https://github.com/has207/xenia-edge/commit/830e60518) and [8d75a1779](https://github.com/has207/xenia-edge/commit/8d75a1779) were the model. |

There is no edge equivalent to port. Edge moved ROV to DXIL ([2b103a3fa](https://github.com/has207/xenia-edge/commit/2b103a3fa)) and removed DXBC ([7051ceb9a](https://github.com/has207/xenia-edge/commit/7051ceb9a)). [f88c7a231](https://github.com/has207/xenia-edge/commit/f88c7a231) (10-bit int blending of fixed-point formats in FSI/ROV) is a precision change and only a lead.

## Commits

Base 9c4591aa, head 1498574d.

| SHA | Subject |
|---|---|
| e4f84cb6 | test(gpu): share the trivial pixel shader ucode between the DXBC tests |
| c5dacf6b | test(gpu): record the opcode order and take a pixel shader modification in the DXBC test helpers |
| 1772abdc | feat(gpu): skip the ROV depth and stencil work of draws without depth and stencil |
| d8d713e7 | feat(gpu): emit the ROV sample work for the guest MSAA sample count only |
| 5e654ec4 | feat(gpu): emit the ROV color packing for the formats of render targets 0 to 2 only |
| fe5cebb3 | feat(gpu): leave the blending out of ROV pixel shaders of draws that do not blend |
| 1498574d | test(gpu): add specialized ROV rows to the DXBC translation benchmark |

Changes since the earlier head 842bfa7c:

- Commit 4: the depth test's sample step is now `if (i + 1 < sample_loop_count)`, the same as the deferred-store loop. The shader bytes did not change.
- Commit 3: removed a test section that compared a value with itself and could never fail, and the `using` it alone needed.
- The test helper `CountOpcodeWithImmediate` moved from commit 4 to commit 6, where it is first used.
- Sizes are unchanged: generic PS ROV 104024 bytes / 4227 instructions, specialized rows 34624/1117 and 64016/2617.

## Differs from the plan

Nothing planned was skipped.

- Added `xenos::IsColorRenderTargetFormatValid` to `format.h` (commit 5). The existing component-count helper aborts in Debug on invalid format values, so the helper and the encoder assert use the new check.
- MSAA re-base: the address steps only between samples, then one re-base returns it to sample 0 at 2x, 4x and generic. At 4x/generic the bytes match the base. The re-base is also emitted on the late path, where it costs 1 unused instruction at 2x.
- At 1x, sample 0's depth is a saturated mov of the center depth. At 2x/4x the saturate moves to the second MAd and the run-time movc is dropped.
- The per-format emitters are lambdas inside `ROVUnpackColor` / `ROVPackPreClampedColor`, not new member functions.
- `Modification::kVersion` is bumped once, to 0x20261208, in commit 3.
- New `kBlendControlFactorsOpsMask` / `kBlendControlNoBlend` constants in `draw_state.h` (commit 6). The old literals in `dxbc_translator_om.cpp` are unchanged.
- Tests were run in RelWithDebInfo, not in Debug ctest.

## Tests

- New `dxbc_rov_specialization_test.cpp`, 5 cases: depth off, sample count, RTV ignores the sample count, RT formats, and no blend.
- They count EDRAM loads/stores, derivatives, switches and no-blend compares per variant.
- With depth off, the first EDRAM access must come after the last texture op.
- Depth-on 2x, 4x and generic are checked against an exact list of EDRAM accesses with their offsets.
- The RTV case checks that the sample-count field does not change the shared alpha-to-mask code.
- Generic output is checked through the unchanged benchmark sizes.
- `draw_state_test.cpp`: 4 cases cover depth, sample count, formats (unwritten RT, mask 0, invalid format, kCopy) and the no-blend rules.
- Each new test was checked to fail with the change broken. The full unit suite matches the baseline in both declared and random order.

## Review focus

- `dxbc_translator_om.cpp`, the depth sample loop step and re-base. The deferred depth stores need the address back at its base.
- `dxbc_translator_om.cpp`, alpha-to-mask. It is shared with RTV, so the sample-count read must stay gated on ROV.
- `dxbc_translator.h`: `depth_stencil_mode` is reused on ROV for the sample count. This is safe only while every other reader of the field is RTV-only.
- `draw_state.cpp`: the helper must match the command processor's per-RT rules (normalized color mask, invalid formats, 0x1FFF1FFF blend mask).
- `pipeline_cache.cpp`: the pipeline cache computes the normalized color mask itself, before the command processor does.

## Benchmark on Mac and Linux

Nothing to benchmark. Leave this branch out of the Mac/Linux benchmark list.

- Every runtime change is in the D3D12 DXBC translator (ROV) and the D3D12 pipeline cache.
- The Vulkan code (MoltenVK, native Vulkan, FSI) and the SPIR-V benchmark are untouched.
- Shared code only gains things D3D12 calls: `draw_state::GetInterlockPixelShaderSpecialization`, two blend constants, `xenos::IsColorRenderTargetFormatValid` and a test-only ucode helper.
- The `[dxbc]` benchmark rows exist only in Windows builds.

On Mac and Linux, only check that it builds and passes:

1. Check out 1498574d. Configure with the mac-arm64 or linux-amd64 preset and build `unit_tests` in Release.
2. From `out/<preset>/Release`, run `unit_tests "An interlock pixel shader*"`. Expect 4 cases to pass: depth/stencil off, MSAA sample count, written RT formats, no blend.
3. Run the full `unit_tests` and check that it matches the base 9c4591aa.
4. Optional: `rextest_benchmark_all` with `REXTEST_BENCHMARK_FILTER="[gpu][benchmark]"` at A=9c4591aa and B=1498574d. It should be flat, since no case there runs the changed code.
5. Skip the Vulkan end-to-end counter runs. B behaves the same as A there.

The D3D12-only (Windows) commits:

| SHA | Change |
|---|---|
| 1772abdc | depth/stencil off (#13) |
| d8d713e7 | MSAA count |
| 5e654ec4 | RT0-RT2 formats |
| fe5cebb3 | no blend (#14) |
| 1498574d | benchmark rows |

e4f84cb6 and c5dacf6b are test-only.

Windows recipe, for reference:

1. Release, `REXTEST_BENCHMARK_FILTER="[dxbc][benchmark]"`, case "DXBC translation of the synthetic corpus", A=9c4591aa and B=1498574d.
   - The generic row "PS ROV, 4 tfetch and 32 ALU, vendor NVIDIA" should not get slower.
   - Within B, compare "PS ROV no depth, 1x, 8_8_8_8, no blend, vendor NVIDIA" and "PS ROV depth, 4x, 16_16_16_16_FLOAT, blend, vendor NVIDIA" with the generic ROV row.
2. End to end: RelWithDebInfo, `--gpu.driver=d3d12 --gpu.d3d12.render_target_path=rov --perf.gpu_timing=true --perf.wait_timing=true`, plus the standard run flags. Run each build 5 times, alternating, and compare with `tools/bench_compare.py` counters.
   - Pairs: A=c5dacf6b vs B=1772abdc (depth off), A=1772abdc vs B=d8d713e7 (MSAA), A=c5dacf6b vs B=1498574d (whole branch).
   - Read the median `gpu_busy_us` and `frame_time_us`, and `total:pipeline_cache_misses` and `total:pipelines_created_on_gpu_thread` for the extra permutations.
   - `draw_calls` and `vertices_processed` must be equal for A and B.

## Still open

- Measurements: an end-to-end `gpu_busy_us` A/B on Windows D3D12 ROV after commit 3, after commit 4 and at the head (RelWithDebInfo, `--perf.gpu_timing=true`). Also a Release A/B of the `[dxbc][benchmark]` rows.
- The depth-off gain is inferred so far. It depends on the driver.
- GPU output checks: final-frame A==B on ROV, an RTV alpha-to-coverage capture, and the format/blend/mask/MSAA/depth matrix. Depth-on 2x/4x and 64bpp blend are checked only by instruction structure.
- Mac/Linux: no benchmark runs needed, since the change is D3D12 only. The shared `unit_tests` changes (`draw_state_test.cpp`, the `format.h` helper) have not been compiled on macOS or Linux, so upstream CI should confirm them. The DXBC tests are Windows-only.
- The second 32-bit word of the pixel key is now full (32/32 bits). Any new DXBC pixel field needs a wider key.
- Questions for the maintainer:
  - A DXBC port now, or ROV through DXIL later? (see Xenia edge origin above)
  - Is the pipeline growth acceptable? Only RTs the draw writes are keyed.
  - RT0-RT2 (32/32 bits), or RT0-RT1 with 4 spare bits?
  - Should the pre-existing ROV MIN/MAX blend-factor fix land first?
  - Who owns the shared helper, this branch or the FSI branch?
  - Should the _AS_ formats map to their base format?
  - Keep commit 3 if it shows no gain?
