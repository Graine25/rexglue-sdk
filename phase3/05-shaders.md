# Shader translation

The shaders track fixes and extends how guest microcode becomes SPIR-V (Vulkan) and DXBC (D3D12), plus the CPU shader interpreter.

- 10 items: 4 plain bug fixes, 2 parity fixes for the D3D12 path, 3 console-accuracy changes behind settings that default to off, and one open investigation (particle-plume).
- 28 commits, merged into `phase3/all` by [4d2ac2ed](https://github.com/Graine25/rexglue-sdk/commit/4d2ac2ed).
- One later review fix of the whole branch, [f0c2c4a5](https://github.com/Graine25/rexglue-sdk/commit/f0c2c4a5), also touches minmax-alpha-srccolor.

Whole branch diff: [phase2/complete...phase3/all](https://github.com/Graine25/rexglue-sdk/compare/phase2/complete...phase3/all)

| Item | What it fixes or adds | Setting (default) | Commits |
|---|---|---|---|
| spirv-fetch-invalid | Invalid SPIR-V for one-component vertex fetches | None | 1 |
| scalar-swizzle-3src | Scalar operand slot beside 3-source vector ops | `scalar_b_from_z_with_3src_vector` (off) | 1 |
| fsi-depth-slope-nonuniform | FSI depth slope taken in non-uniform flow | None | 1 |
| minmax-alpha-srccolor | MIN/MAX pre-multiply: SRC_COLOR in the alpha slot, RT1-RT3 | None | 5 |
| rov-minmax | D3D12 ROV MIN/MAX ignored the blend factors | None | 2 |
| dxbc-relative-index | Unbounded relative indices in DXBC | None | 3 |
| alu-precision | Console ALU estimates and toward-zero rounding | 3 settings (all off) | 7 |
| f16-extended-range | Xenos float16 with no infinity or NaN | 2 settings (both off) | 3 |
| force-bc-w-to-max | Border color W override was ignored | None | 5 |
| particle-plume | Candidate fix for the missing particle plume | None on the branch | 1 |

All settings above are in `gpu.xenos` and need a restart.

## spirv-fetch-invalid

**What it does**

- Normalized 32-bit vertex fetches are scaled after conversion. When only one component is used, the value is a scalar.
- The SPIR-V translator scaled it with `OpVectorTimesScalar`, which needs a vector result. The module was invalid, and a driver may reject it or crash on it.
- The exponent adjustment of any one-component fetch had the same problem.
- Both now use a plain scalar multiply (`OpFMul`) when the result is not a vector.
- Vulkan only. The DXBC path was already valid.

**Setting**

None: it is a bug fix at default settings.

**Commits**

- [9672aa38](https://github.com/Graine25/rexglue-sdk/commit/9672aa38) fix(gpu): scale one-component vertex fetches with a scalar multiply in SPIR-V

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [09d405f02](https://github.com/has207/xenia-edge/commit/09d405f02) [GPU] Fix invalid SPIR-V scaling one-component vertex fetches
  - Ported as is (both hunks).

**Tests**

- `tests/unit/gpu/spirv_translator_test.cpp`, `[gpu][shader]`: two cases count `OpVectorTimesScalar` with a non-vector result over the normalized and exponent-adjusted fetch formats. Both fail before the fix.
- The translated modules were also checked with `spirv-val`: 19 of 38 invalid before, all 38 valid after.

**Not verified**

- No GPU run. The driver crash this avoids was not reproduced.
- Not built or run on Mac or Linux.

**Still open**

- Nothing for the maintainer.

**Test on Mac and Linux**

- Runs everywhere (SPIR-V translator, no device needed).
- Run `unit_tests "[gpu][shader]"`. Both fetch cases must pass.
- With validation layers on, a title with one-component fetches should show no `VectorTimesScalar` error.

## scalar-swizzle-3src

**What it does**

- A two-component scalar op (`adds`, `muls`, `maxs`, `subs` and others) reads `a` from the W slot and `b` from the X slot of its source swizzle.
- When the co-issued vector op reads three sources (`mad`, `cndeq`, `cndge`, `cndgt`, `dp2add`), the scalar op shares the vector op's third source. The edge change says `b` then comes from Z.
- That could not be confirmed. The XDK headers show the shared source but not which slot `b` reads, and the XDK shader compiler does not emit this pairing.
- So the Z slot sits behind a setting. With it off, `b` is always X, as before.
- One shared parser feeds both translators and the shader analysis, and the CPU interpreter uses the same slot choice (`GetScalarOperandBSwizzleSlot`), so all of them follow the setting.

**Setting**

`gpu.xenos.scalar_b_from_z_with_3src_vector`, default `false` (today's behavior), requires restart.

**Commits**

- [bb79b87a](https://github.com/Graine25/rexglue-sdk/commit/bb79b87a) feat(gpu): add a setting to read the scalar b component from z beside three source vector ops

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [92ada8ebc](https://github.com/has207/xenia-edge/commit/92ada8ebc) [GPU] Fix scalar ALU swizzles with three-source vector ops
  - Adapted: same parser and interpreter change, but behind a setting. Edge applies it always.

**Tests**

- `tests/unit/gpu/shader_interpreter_test.cpp`, `[gpu][shader]` and `[gpu][shader][interpreter]`: the slot table, and co-issued `mad`/`dp2add`/`cnd*` plus scalar ops with the setting off and on, and beside two-source ops.

**Not verified**

- The hardware behavior itself. No console capture.
- The SPIR-V and DXBC output for this pairing is not tested directly. Only the shared parser is.
- No GPU run. Not built on Mac or Linux.

**Still open**

- Is `b` = Z beside a three-source vector op confirmed on hardware? If so, the setting can go and this can land as a plain fix.
- The flag is process-wide, set once in `CommandProcessor::Initialize`. Is that acceptable, or should it be passed through the shader and translators?

**Test on Mac and Linux**

- Runs everywhere (shared parser and interpreter).
- Run `unit_tests "[interpreter]"` and `unit_tests "[gpu][shader]"`.
- With the setting off, output must match the base. With it on, only shaders that co-issue a scalar op beside a three-source op change.

## fsi-depth-slope-nonuniform

**What it does**

- With fragment shader interlock (FSI), the depth test runs late when the shader writes depth, exports memory, or is depth-only.
- If the pixel can also be killed, the late test sat inside a branch on the sample mask. Its depth slope came from `OpDPdxCoarse`/`OpDPdyCoarse` there.
- Derivatives in non-uniform control flow are undefined, so the polygon offset and per-sample depths could be wrong.
- The depth and both derivatives are now taken at the start of `main`, in uniform flow, and the late test uses them.
- Vulkan FSI only. The D3D12 ROV path already did this.

**Setting**

None: it is a bug fix at default settings.

**Commits**

- [8a9ab6a3](https://github.com/Graine25/rexglue-sdk/commit/8a9ab6a3) fix(gpu): take the late fsi depth slope before the branch on a killed pixel

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [8f189544e](https://github.com/has207/xenia-edge/commit/8f189544e) [GPU] Take the FSI depth slope outside non-uniform control flow
  - Adapted: rexglue keeps a dedicated pair of FSI values. Edge shares members of a polygon offset path rexglue does not have, and also routes the early test through them, which rexglue does not need.

**Tests**

- `tests/unit/gpu/spirv_translator_test.cpp`, `[gpu]`: "The late interlock depth test takes the depth derivatives before any branch". It walks the SPIR-V control flow graph and checks every derivative lies on every path from entry. Fails before the fix.

**Not verified**

- No GPU run with FSI, and no before/after capture of a memory-export shader that kills pixels.
- FSI on MoltenVK is known to be unreliable. Not checked.
- Not built on Mac or Linux.

**Still open**

- Nothing for the maintainer.

**Test on Mac and Linux**

- The unit test runs everywhere. The real path runs only where the driver has fragment shader interlock: Linux, and the Mac only if MoltenVK takes the FSI path.
- Run `unit_tests "The late interlock*"`. The path needs `--gpu.vulkan.render_target_path=fsi`; the default is the framebuffer path.
- On an FSI device, compare depth-tested output of a killing, memory-exporting pixel shader before and after. Early-test and depth-writing shaders must produce the same SPIR-V as the base.

## minmax-alpha-srccolor

**What it does**

- Host render targets have no MIN/MAX blend factors. rexglue already emulates MIN/MAX with SRC_ALPHA, ONE by multiplying the shader output by the source alpha, on RT0 only.
- In the alpha slot, SRC_COLOR means the source alpha. The rule accepted only SRC_ALPHA, so SRC_COLOR, ONE kept the unscaled alpha. This is the usual shape when separate alpha blend is off. Now both are accepted in the alpha slot.
- Render targets 1 to 3 were never pre-multiplied, though each blends with its own blend control. Now every written target gets its own color and alpha bit.
- A review fix keys the bits on the targets and components the color mask really writes, so masked-off targets add no pipeline variants.
- A later review of the whole branch fixed 16-bit fixed host targets: the pre-multiply now uses the unscaled alpha there.
- Both backends. The modification layouts changed: SPIR-V and DXBC each got a version bump, and DXBC gained a non-ROV view `pixel_rtv` because `pixel` had no free bits.

**Setting**

None: it is a bug fix at default settings.

**Commits**

- [5a6a570a](https://github.com/Graine25/rexglue-sdk/commit/5a6a570a) fix(gpu): pre-multiply the min and max alpha for a source color factor in the alpha slot
- [24c70985](https://github.com/Graine25/rexglue-sdk/commit/24c70985) fix(gpu): pre-multiply the min and max blends of vulkan render targets 1 to 3 by the source alpha
- [8ff1649a](https://github.com/Graine25/rexglue-sdk/commit/8ff1649a) fix(gpu): pre-multiply the min and max blends of d3d12 render targets 1 to 3 by the source alpha
- [e030dee5](https://github.com/Graine25/rexglue-sdk/commit/e030dee5) fix(gpu): key the min and max pre-multiply only on render targets the color mask writes (review fix)
- [f0c2c4a5](https://github.com/Graine25/rexglue-sdk/commit/f0c2c4a5) fix(gpu): pre-multiply min and max blends by the unscaled alpha on 16-bit fixed host render targets (branch review fix)

The first commit stands alone. The RT1-RT3 commits can be split out or dropped.

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [3cf3a852e](https://github.com/has207/xenia-edge/commit/3cf3a852e) [GPU] fix min/max blending regression by only applying to kSrcAlpha
  - Not ported: it narrows the RT0 rule rexglue already has. No edge commit handles SRC_COLOR in the alpha slot or RT1-RT3; that part is new here.

**Tests**

- `tests/unit/gpu/draw_state_test.cpp`, `[gpu]`: the alpha-slot rule, per-target masks, color-mask keying, and the 16-bit fixed alpha.
- `tests/unit/gpu/spirv_translator_test.cpp` and `dxbc_translator_test.cpp`: each target is multiplied only with its own bit. The DXBC cases build on Windows only.

**Not verified**

- No GPU run. The shader changes are checked by instruction counts only. The 16-bit fixed emission has no CPU test.
- No title is known to use these blend states.
- Not built on Mac or Linux.

**Still open**

- Keep the RT1-RT3 extension (two commits, one layout change and version bump per backend), or land only the alpha-slot fix now?

**Test on Mac and Linux**

- The Vulkan host render target path runs on Linux and on the Mac through MoltenVK. The D3D12 half is Windows only.
- Run `unit_tests "MIN and MAX*,RT1 to RT3*"` (6 cases).
- On a device, a MIN/MAX blend with SRC_COLOR or SRC_ALPHA, ONE should now match the FSI path, on any render target.

## rov-minmax

**What it does**

- On the D3D12 ROV path, MIN and MAX took `min`/`max` of the raw source and destination and ignored the blend factors.
- The Vulkan FSI path already applies the factors first, and host targets approximate it.
- The ROV path now computes the factored source and destination terms once, then combines them with ADD, MIN or MAX, and clamps after MIN/MAX too.
- A review fix: blend operations 5 to 7 are invalid. The host now sends them to the interlock paths as ADD, as host blending already does. Before, an op of 6 or 7 reached MIN/MAX with a negated source.
- D3D12 only. No layout change, so no storage version bump.

**Setting**

None: it is a bug fix at default settings. It brings ROV in line with FSI, which already ships this rule without a setting.

**Commits**

- [10fa2c0f](https://github.com/Graine25/rexglue-sdk/commit/10fa2c0f) fix(gpu): apply the blend factors to min and max on the d3d12 rov path
- [0505ad01](https://github.com/Graine25/rexglue-sdk/commit/0505ad01) fix(gpu): treat the invalid blend operations as add for interlock blending (review fix)

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [067641668](https://github.com/has207/xenia-edge/commit/067641668) [GPU] Fix min/max blend operations to properly apply factors
- [78f53264a](https://github.com/has207/xenia-edge/commit/78f53264a) [GPU] Fix min/max blend operations to properly apply factors
  - Adapted (the same change twice): edge computes the factored terms again inside the MIN/MAX branch. Here they are computed once, before the branch, so the shader has no duplicated factor switches. Its host target part is already in rexglue.

**Tests**

- `tests/unit/gpu/dxbc_rov_specialization_test.cpp`, `[gpu][shader][dxbc]`: MIN and MAX read the same factored terms as the ADD path. Fails before the fix. Windows only.
- `tests/unit/gpu/draw_state_test.cpp`, `[gpu][draw_state][blend]`: all 64 operation pairs map invalid ops to ADD.

**Not verified**

- No GPU run. The DXBC is checked structurally, not executed.
- The factor rule for MIN/MAX rests on the FSI path and the edge change, not on a hardware capture.
- ADD blends with a ZERO destination factor cost slightly more ALU.

**Still open**

- Is parity with FSI enough, or should factored MIN/MAX on both FSI and ROV move behind a setting until a capture confirms it?

**Test on Mac and Linux**

- The shader change is D3D12 only. Nothing to run on the Mac or Linux, apart from the shared op mapping.
- Run `unit_tests "[draw_state]"`. The `[dxbc]` cases do not build there.

## dxbc-relative-index

**What it does**

- Guest shaders index registers and constants relative to `a0` or `aL`. `a0` can be -256 to 255, so the index can fall outside the array.
- DXBC used the index unbounded. That is undefined in D3D, and it is the likely cause of the AMD "graphics lost" crashes some forks hid by clamping `a0`.
- Now registers wrap to the 64 temporaries, an out-of-range read gives 0, and an out-of-range store goes to one spare register nobody reads.
- This matches the SPIR-V fix already upstream (#732) and the CPU interpreter.
- A review fix pops the new index temp in the right order, which saved one wasted temp.
- D3D12 only. Shaders without relative addressing are byte-identical.

**Setting**

None: it is a bug fix at default settings. In-range indices behave as before.

**Commits**

- [599c6eef](https://github.com/Graine25/rexglue-sdk/commit/599c6eef) fix(gpu): bound relative register and constant indices in DXBC
- [616283b4](https://github.com/Graine25/rexglue-sdk/commit/616283b4) test(gpu): check relative register and constant indices are bounded in DXBC
- [e481b65d](https://github.com/Graine25/rexglue-sdk/commit/e481b65d) fix(gpu): pop the relative index temp at the end of the dxbc main loop (review fix)

**Xenia edge origin**

New here, no edge commit.

**Tests**

- `tests/unit/gpu/dxbc_relative_index_test.cpp`, `[gpu][shader][dxbc]`: every relative access is bounded by a compare and select, loads read 0 out of range, stores go to the spare register. Fails before the fix. Windows only.

**Not verified**

- No D3D12 device run. The DXBC is not executed or validated by the runtime. The AMD crash was not reproduced.
- What the hardware does with an out-of-range index is not documented.
- Cost: 4-5 extra instructions per relative access, plus one temp and one register.

**Still open**

- The constant file is 512 entries shared by both stages. On hardware a vertex shader index past 255 may read pixel constants instead of 0. Is reading 0 (as SPIR-V and the interpreter do) acceptable until a capture shows otherwise?

**Test on Mac and Linux**

- D3D12 only. Nothing to run on the Mac or Linux.
- On Windows, run `unit_tests "[dxbc]"`.

## alu-precision

**What it does**

- The console computes `rcp`, `rsq`, `sqrt`, `exp` and `log` with its own estimates, and the edge changes say its vertex ALU rounds sums and products toward zero. rexglue used host results, rounded to nearest.
- New shared code holds the console estimate tables and toward-zero sums and products, used by the interpreter, SPIR-V and DXBC alike.
- A rounding-sensitivity analysis marks vertex results that can reach a fetch index, the address register, a memory export, a floor/trunc/frc, or the position's Z or W. By default the SPIR-V and DXBC translators change only those. The CPU draw extent interpreter changes every vertex result either way.
- Review fixes: infinite sums stay infinite, very large products still step, and SPIR-V no longer uses the hardware RTZ rounding mode, which also changed the translator's own host math. Every backend now steps each result in the shader.
- The DXBC version is new here.
- With all three settings off, output is unchanged and the analysis does not run.

**Setting**

- `gpu.xenos.alu_exact_scalar_estimates`, default `false`, requires restart.
- `gpu.xenos.alu_round_toward_zero`, default `false`, requires restart.
- `gpu.xenos.alu_precision_all_vertex_results`, default `false`, requires restart.

**Commits**

- [6547f6ab](https://github.com/Graine25/rexglue-sdk/commit/6547f6ab) feat(gpu): add console alu estimates and toward zero rounding to the shader interpreter
- [2ffed395](https://github.com/Graine25/rexglue-sdk/commit/2ffed395) feat(gpu): emit console alu estimates and toward zero rounding in spir-v vertex shaders
- [f23fdad4](https://github.com/Graine25/rexglue-sdk/commit/f23fdad4) feat(gpu): emit console alu estimates and toward zero rounding in dxbc vertex shaders
- [af9df3ba](https://github.com/Graine25/rexglue-sdk/commit/af9df3ba) fix(gpu): keep negative infinite toward zero sums infinite in the shader interpreter (review fix)
- [abfdc3b3](https://github.com/Graine25/rexglue-sdk/commit/abfdc3b3) fix(gpu): scale toward zero product operands so large ones still step (review fix)
- [9e46af61](https://github.com/Graine25/rexglue-sdk/commit/9e46af61) fix(gpu): step vertex sums and products toward zero in the shader instead of the spir-v rounding mode (review fix)
- [6ac02e5f](https://github.com/Graine25/rexglue-sdk/commit/6ac02e5f) docs(gpu): use the carved out file header form in the alu precision headers (review fix)

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [b13a0478d](https://github.com/has207/xenia-edge/commit/b13a0478d) [GPU] Fix RCP, RSQ, SQRT, EXP and LOG results differing from the Xenos
  - Ported: the estimate tables (copied verbatim) and the integer steps.
- [3a44f20c7](https://github.com/has207/xenia-edge/commit/3a44f20c7) (subject not quoted: it names a game; it replaces a ground hack with scalar approximation rounding)
  - Already in the base (21-bit transcendental rounding). Unchanged with the settings off.
- [0558d6242](https://github.com/has207/xenia-edge/commit/0558d6242) [GPU] Round vertex shader math reaching position Z and W toward zero
  - Ported into the sensitivity analysis.
- [043a7cb40](https://github.com/has207/xenia-edge/commit/043a7cb40) [GPU] Fix vertex shader sums and products rounding to nearest
  - Adapted: the two-sum, exact product split and saturation steps are ported. Its use of the SPIR-V RTZ rounding mode was dropped in review.
- [b0f7c0c2c](https://github.com/has207/xenia-edge/commit/b0f7c0c2c) [GPU] Limit exact VS ALU op calls
  - Ported: changes apply to sensitive results only, unless the all-results setting is on.

**Tests**

- `tests/unit/gpu/alu_precision_test.cpp`, `alu_precision_translation_test.cpp` and `alu_precision_dxbc_test.cpp` (DXBC on Windows only), tag `[alu_precision]`. They cover exact and inexact estimates, special values, toward-zero against a truncation reference, the emitted steps against the CPU functions bit for bit, the sensitivity analysis, and what SPIR-V and DXBC emit with each setting.

**Not verified**

- No console capture. The estimate tables are said upstream to be fitted to captures that are not public.
- No SPIR-V or DXBC was executed on a GPU. No title was run with the settings on. Hosts that flush denormals lose some tiny rounding errors.
- Cost: about 20-40 extra instructions per sensitive sum or product, 80-120 per estimate. Not measured.

**Still open**

- Stay off until there are console captures, or is the upstream fit enough to turn any of these on?
- Should exact estimates cover every vertex result by default, given their cost?
- The precision is a process-wide value set in `CommandProcessor::Initialize`. Is that the preferred place, or should the translators take it in their constructors?

**Test on Mac and Linux**

- The interpreter and SPIR-V parts run everywhere. DXBC is Windows only.
- Run `unit_tests "[alu_precision]"`. The `[dxbc]` cases do not build there.
- With all settings off, vertex shaders must match the base. With them on, check vertex positions and fetch indices on Vulkan for visible changes and note the shader cost.

## f16-extended-range

**What it does**

- Xenos float16 has no infinity or NaN: the top exponent holds finite values up to 131008. Host GPUs use IEEE float16.
- With the setting on, memory exports and vertex fetches of float16 formats convert with the extended range. NaN becomes 0 and larger values saturate to 131008.
- The vertex fetch part is not in the edge changes. It was added because the XDK's own CPU float16 conversions use the extended range.
- A review fix moved the interlock render target part (FSI and ROV pack, unpack and blend clamps) behind a second setting. Resolves still decode IEEE float16, so values above 65504 in a render target could resolve to infinity or NaN.
- Host render targets, resolves and textures keep the IEEE range.

**Setting**

- `gpu.xenos.float16_extended_range`, default `false`, requires restart.
- `gpu.xenos.float16_extended_range_render_targets`, default `false`, requires restart. Only works with the first one on. Documented as for testing only.

**Commits**

- [3e552afe](https://github.com/Graine25/rexglue-sdk/commit/3e552afe) feat(gpu): convert float16 with the xenos extended range in spir-v behind a setting
- [f504b3ee](https://github.com/Graine25/rexglue-sdk/commit/f504b3ee) feat(gpu): convert float16 with the xenos extended range in dxbc behind a setting
- [2e14390a](https://github.com/Graine25/rexglue-sdk/commit/2e14390a) fix(gpu): keep the ieee float16 range in interlock render targets unless their own setting is on (review fix)

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [7cb61949e](https://github.com/has207/xenia-edge/commit/7cb61949e) [D3D12] Implement extended range for f32 to f16 conversion in memexport (#899)
- [02c6bc6e6](https://github.com/has207/xenia-edge/commit/02c6bc6e6) [D3D12] Implement extended range for f32 to f16 conversion in memexport (#899)
- [dbfe21675](https://github.com/has207/xenia-edge/commit/dbfe21675) [Vulkan] Implement extended range for f32 to f16 conversion in memexport
  - Adapted: the memory export conversion, behind the setting. Edge applies it always.
- [953c37963](https://github.com/has207/xenia-edge/commit/953c37963) [Vulkan] Emulate extended-range float16 in render-target pack/unpack
- [3ff230d23](https://github.com/has207/xenia-edge/commit/3ff230d23) [GPU] Emulate extended-range float16 in render target pack/unpack
  - Adapted: behind the separate render target setting, because resolves cannot decode it yet.

**Tests**

- `tests/unit/gpu/float16_extended_range_test.cpp`, `[gpu][float16_extended_range]`: pack and unpack against the reference encoding (exhaustive sweeps, with an overflowing and a clamping host conversion), blend clamps, and SPIR-V off versus on.
- `float16_extended_range_dxbc_test.cpp`: DXBC memory export, vertex fetch and ROV. Windows only.

**Not verified**

- No console capture. The XDK evidence covers the CPU conversion, not the GPU's.
- NaN: the XDK CPU conversion saturates NaN to 131008; this change makes it 0. The GPU behavior is unknown.
- No SPIR-V or DXBC executed on a GPU.
- Not built on Mac or Linux.

**Still open**

- Should NaN become 0 (edge) or 131008 (the XDK CPU conversion)?
- Is the vertex fetch part wanted, given edge does not have it?
- Keep the render target setting, or drop it until the resolve shaders have sources in the repository and can decode the extended range?
- Process-wide value set in `CommandProcessor::Initialize`, or pass it to the translators?

**Test on Mac and Linux**

- Memory export and vertex fetch run on Vulkan on Linux and the Mac (MoltenVK). The render target part needs FSI. DXBC is Windows only.
- Run `unit_tests "[float16_extended_range]"`.
- With both settings off, shaders must match the base. With the main one on, float16 exports and fetches above 65504 should stay finite.

## force-bc-w-to-max

**What it does**

- The texture fetch constant has a bit that forces the border color's W to white (the XDK's white border W sampler state).
- rexglue decoded it but never used it, so the border was transparent where the title asked for opaque.
- Vulkan and D3D12 samplers now honor it. On Vulkan, black plus the bit is opaque black, and the fallback without custom border colors keeps the forced W.
- The stacked texture layer border, built in the shader, honors it too. That part is new here.
- Review fixes: a mistyped float4 build on every stacked 3D fetch, and Vulkan border color swizzle (`VK_EXT_border_color_swizzle`, enabled only when both features are supported) so opaque black and custom borders follow the view swizzle.

**Setting**

None: it is a bug fix at default settings. Titles that leave the bit clear get the same border as before.

**Commits**

- [9599bc6e](https://github.com/Graine25/rexglue-sdk/commit/9599bc6e) fix(gpu): force the vulkan sampler border w to white with force_bc_w_to_max
- [921ed65c](https://github.com/Graine25/rexglue-sdk/commit/921ed65c) fix(gpu): force the d3d12 sampler border w to white with force_bc_w_to_max
- [ca81c5c3](https://github.com/Graine25/rexglue-sdk/commit/ca81c5c3) fix(gpu): force the stacked texture layer border w to white with force_bc_w_to_max
- [deb12b0f](https://github.com/Graine25/rexglue-sdk/commit/deb12b0f) fix(gpu): load the stacked border w force bit before building the border color (review fix)
- [acb5a4ba](https://github.com/Graine25/rexglue-sdk/commit/acb5a4ba) fix(gpu): enable vulkan border color swizzle from the image view when supported (review fix)

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [d0dd98923](https://github.com/has207/xenia-edge/commit/d0dd98923) [GPU] Honor force_bc_w_to_max: force sampler border color alpha to 1.0
- [c0e1129d7](https://github.com/has207/xenia-edge/commit/c0e1129d7) [GPU] Honor force_bc_w_to_max: force sampler border color alpha to 1.0
  - Ported (the same change twice): the sampler bit and W = 1 on both backends, with the opaque black Vulkan fallback. The shader border and the swizzle fix are new here.

**Tests**

- `tests/unit/gpu/texture_border_color_test.cpp`, `[gpu][texture]`: border colors with and without the bit, built-in host border mapping, the YCbCr fallback, and the SPIR-V stacked layer border (including the float types).
- The DXBC half has no unit test.

**Not verified**

- No console capture. The meaning comes from the XDK header comment.
- Whether the override also applies to the YCbCr border colors is from the field's name, not hardware.
- On devices without `borderColorSwizzleFromImage`, opaque black and custom borders on swizzled views stay driver-defined.
- No GPU run. Not built on Mac or Linux.

**Still open**

- Should the override also apply to YCbCr border colors (done here, as edge does)?
- Does Xenos apply the fetch swizzle to the border, or replace the texel after the swizzle?

**Test on Mac and Linux**

- The Vulkan sampler and SPIR-V parts run on Linux and on the Mac. D3D12 is Windows only.
- Run `unit_tests "[texture]"`.
- Check in the device log whether MoltenVK and the Linux driver report border color swizzle. A texture clamped to a black border with the bit set should now be opaque.

## particle-plume

**What it does**

- An open bug since phase 1: an expected particle plume is not drawn. The stage that loses it is still not isolated.
- This item landed one candidate fix: on a physical allocation, drop the GPU's copy of pages the allocation newly commits.
- The gap: on 4 KB hosts an uncommitted physical page stays host read-write, so GPU uploads or resolves can mark it valid with no watch armed. A later allocation's CPU writes were then never seen by the GPU.
- At merge, the cp-async track had added the same invalidation, always on. That version was kept, and this item's setting was removed.
- It is not known whether this brings the plume back. A reading of the particle code suggests it may not.

**Setting**

None on the branch. This item added `runtime.invalidate_physical_on_alloc` (default `false`), but it was removed at merge. The always-on physical-commit invalidation from the cp-async track ([b0fbb62f](https://github.com/Graine25/rexglue-sdk/commit/b0fbb62f), [42f8c9eb](https://github.com/Graine25/rexglue-sdk/commit/42f8c9eb)) runs instead. That is a behavior change at default settings.

**Commits**

- [aa5258c0](https://github.com/Graine25/rexglue-sdk/commit/aa5258c0) fix(kernel): drop the gpu data of newly committed physical pages behind a setting
- Replaced at merge by [4d2ac2ed](https://github.com/Graine25/rexglue-sdk/commit/4d2ac2ed) chore(gpu): merge the shaders track (see Merge notes).

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [d1541a579](https://github.com/has207/xenia-edge/commit/d1541a579) [Memory] Invalidate physical pages on allocation
  - Adapted: only newly committed pages, behind a setting. Superseded at merge by the always-on version.
- [4106af98a](https://github.com/has207/xenia-edge/commit/4106af98a) [Memory] Scribble only the pages a commit newly commits
  - Used as the pattern for collecting the newly committed runs. Not ported itself.
- [beb52110e](https://github.com/has207/xenia-edge/commit/beb52110e) [Memory] Use randomized values for scribble_heap instead of hardcoded one
- [8c8cd07d0](https://github.com/has207/xenia-edge/commit/8c8cd07d0) [Kernel] Fill MEM_NOZERO commits with a nonzero pattern
  - Not ported: the particle code writes its own initial data, so fill patterns do not apply.

**Tests**

- `tests/unit/kernel/heap_allocation_test.cpp`, `[kernel][physical]`: "A physical allocation invalidates the pages it commits" and "A fixed commit over a decommitted page invalidates only that page", adapted at merge to the always-on behavior.

**Not verified**

- Nothing was run with XDK samples, so whether the plume comes back is unknown.
- The analysis points at the particle update pass (four 64 bpp float render targets resolved into textures), not the draw pass. Not confirmed.
- 16 KB hosts (Apple Silicon) were not run.

**Still open**

- Should an allocation drop GPU data the GPU validated while no allocation owned the pages (as now, always on), or should uncommitted pages be armed on commit instead, which avoids the watch lock in allocation?
- If a run with XDK samples shows no change, keep this here or move it out of the item until the stage is isolated?

**Test on Mac and Linux**

- Kernel code, runs everywhere. The Mac is the 16 KB host page path.
- Run `unit_tests "[kernel][physical]"`.
- Needs a run with XDK samples on each backend to see whether the plume appears. There is no setting to compare on and off.

## Merge notes

- Shaders merge ([4d2ac2ed](https://github.com/Graine25/rexglue-sdk/commit/4d2ac2ed)):
  - `runtime.invalidate_physical_on_alloc` was removed in favor of the cp-async track's always-on physical-commit invalidation. One particle-plume test ("keeps the GPU data of its pages by default") was dropped, and two were adapted. Restore the setting if an opt-out is wanted.
  - The RT0 pre-multiply fields became per-target masks. Older tests were updated, and the DXBC ones now use `pixel_rtv`.
  - The float16 extended range and the memory export console conversion were checked to coexist in both memory export translators.
- Raster merge ([3d76fb77](https://github.com/Graine25/rexglue-sdk/commit/3d76fb77)): dual-source blending meets the per-target pre-multiply masks.
  - DXBC `pixel_rtv` keeps the masks, and `rt0_dual_source_blend` moved to bit 56, over a ROV-only field. Stored D3D12 pipeline storage keyed on the old layout is invalidated.
  - SPIR-V `pixel` keeps the masks plus the dual-source bit. `precise_interpolation` stays at bit 63.
  - Both translators write the RT0 dual-source output first, then apply the masks per target.
- After the merges, the branch review fix [f0c2c4a5](https://github.com/Graine25/rexglue-sdk/commit/f0c2c4a5) put the 16-bit fixed flags in the spare bits (DXBC `pixel_rtv` bits 57-60, SPIR-V 4 of the 5 spare bits). Keys with them clear translate as before, so the modification versions did not change.
