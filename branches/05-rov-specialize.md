# perf/rov-specialize

Items #13 and #14: build the D3D12 ROV pixel shader for the draw's fixed-function state instead of reading that state at run time.

## What it does

The ROV (DXBC) pixel shader is very large. It reads depth/stencil enable, the guest MSAA sample count, the RT color formats and the blend state from system constants at run time. So every shader carries the depth test, 4 unrolled sample loops, format switches and the whole blend block, even when a draw uses none of them.

The branch lets the DXBC pixel shader modification carry four kinds of state: depth/stencil off, the sample count (1x/2x/4x), the RT0-RT2 formats and no blend. Depth off, the three RT formats and no blend are new bits. The sample count reuses the `depth_stencil_mode` field, which was RTV-only. When a value is set, the translator leaves out the matching code.

`PipelineCache::GetCurrentPixelShaderModification` fills these values on the interlock path only, through a new device-free helper, `draw_state::GetInterlockPixelShaderSpecialization`. There is no command processor change.

Every new value is 0 for today's behavior. With the depth bit clear, a test checks the output is byte-identical. The generic benchmark rows keep the same size.

## Commits

| SHA | Subject |
|---|---|
| e4f84cb6 | test(gpu): share the trivial pixel shader ucode between the DXBC tests |
| c5dacf6b | test(gpu): record the opcode order and take a pixel shader modification in the DXBC test helpers |
| 034d1486 | feat(gpu): skip the ROV depth and stencil work of draws without depth and stencil |
| fcad9fcb | feat(gpu): emit the ROV sample work for the guest MSAA sample count only |
| 0dacfdd6 | feat(gpu): emit the ROV color packing for the formats of render targets 0 to 2 only |
| 6737b8ac | feat(gpu): leave the blending out of ROV pixel shaders of draws that do not blend |
| 842bfa7c | test(gpu): add specialized ROV rows to the DXBC translation benchmark |

## Differs from the plan

Nothing planned was skipped.

- Added `xenos::IsColorRenderTargetFormatValid` to `format.h` (commit 5). The existing component-count helper aborts in Debug on invalid format values, so the helper and the encoder assert use the new check.
- MSAA re-base: 4x keeps all 4 address steps (net 0) and needs no re-base. Only 2x re-bases. The re-base is also emitted on the late path, where it costs 1 unused instruction at 2x.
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
- `draw_state_test.cpp`: 4 cases cover depth, sample count, formats (unwritten RT, mask 0, invalid format, kCopy) and the no-blend rules.
- Each new test was checked to fail with the change broken. The full unit suite matches the baseline in both declared and random order.

## Review focus

- `dxbc_translator_om.cpp`, the depth sample loop step and re-base. The deferred depth stores need the address back at its base. A test does not guard the step condition alone.
- `dxbc_translator_om.cpp`, alpha-to-mask. It is shared with RTV, so the sample-count read must stay gated on ROV.
- `dxbc_translator.h`: `depth_stencil_mode` is reused on ROV for the sample count. This is safe only while every other reader of the field is RTV-only.
- `draw_state.cpp`: the helper must match the command processor's per-RT rules (normalized color mask, invalid formats, 0x1FFF1FFF blend mask).
- `pipeline_cache.cpp`: the pipeline cache computes the normalized color mask itself, before the command processor does.

## Still open

- No GPU numbers yet. An end-to-end `gpu_busy_us` A/B on D3D12 ROV is needed after commit 3, after commit 4 and at the head.
- That A/B needs RelWithDebInfo and `--perf.gpu_timing=true`. It needs an A/B on the XDK samples plus a synthetic overdraw test.
- Does a synthetic overdraw test exist that runs here? If not, is A==B on the samples enough?
- Release A/B of the `[dxbc][benchmark]` rows. Shader size so far: the "no depth, 1x, 8_8_8_8, no blend" row is about 1/3 of the generic shader (34.6 KB against 104 KB, 1117 against 4227 instructions).
- GPU output checks are still to do: final-frame A==B on ROV, an RTV alpha-to-coverage capture, and a matrix of formats, blend, mask, MSAA and depth.
- Depth-on 2x/4x and 64bpp blend are checked only by instruction structure.
- The depth-off gain is inferred. It depends on the driver.
- The second 32-bit word of the pixel key is now full (32/32 bits). Any new DXBC pixel field needs a wider key.
- More permutations can mean more compile stutter. Only RTs the draw writes are keyed.
- The ROV MIN/MAX blend-factor gap is pre-existing. It is kept as is.
- Questions for the maintainer:
  - A DXBC port now, or ROV through DXIL later?
  - Is the pipeline growth acceptable?
  - RT0-RT2 (32/32), or RT0-RT1 with 4 spare bits?
  - Should the MIN/MAX fix land first?
  - Who owns the shared helper, this branch or the FSI branch?
  - Should the _AS_ formats map to their base format?
  - Keep commit 3 if it shows no gain?
- Mac: no runs needed. The change is Windows only.
- The branch is on the fork on GitHub at 842bfa7c.
