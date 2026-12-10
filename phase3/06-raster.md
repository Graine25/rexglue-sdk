# Rasterization and Vulkan features

This track has 12 items in 42 commits on `phase3/all`, plus 2 fixes from the review of the merged branch.

- Five use Vulkan features rexglue did not use before: depth bias control, sample locations, dual-source blending, fragment barycentrics and device fault reports.
- One fixes the color slots of Vulkan dynamic rendering, and one fixes the blend constant on Vulkan devices without constant alpha factors.
- Five fix or add Xenos rasterization rules: adaptive tessellation factors, tessellation spacing, vertex kill without cull distances, the guard band and point sprite size.

Every new setting defaults to off. The items without a setting, and a few fixes inside the others (2ac9fc99, bf84bcd3, 37da5149, f0c2c4a5), change behavior at default settings.

All of it is on `phase3/all`. Whole-branch diff: [phase2/complete...phase3/all](https://github.com/Graine25/rexglue-sdk/compare/phase2/complete...phase3/all).

| Item | What it fixes or adds | Setting (default) | Commits |
|---|---|---|---|
| vk-dynamic-rendering-attachment-count | Valid attachment in every color slot | None | 2 |
| vk-depth-bias-control | Depth bias in constant units | `gpu.vulkan.depth_bias_control` (off) | 2 |
| vk-sample-locations | MSAA at the Xenos sample positions | `gpu.vulkan.sample_locations`, `gpu.d3d12.sample_positions` (off) | 6 |
| vk-dual-source-blend | Blend factors of 16-bit fixed RT0 | `gpu.vulkan.dual_source_blend`, `gpu.d3d12.dual_source_blend` (off) | 6 |
| vk-fragment-barycentric | Exact interpolation of equal inputs | `gpu.vulkan.fragment_barycentric` (off) | 3 |
| vk-device-fault | Driver fault report on device loss | `gpu.vulkan.device_fault` (off) | 2 |
| vk-constant-alpha | Blend constant alpha without the feature | None | 3 |
| vk-tess-adaptive-factors | Per-edge factors read as floats | None | 4 |
| tess-spacing | Discrete level truncated | None | 3 |
| vertex-kill-no-cull-distance | AND vertex kill without cull distances | `gpu.vulkan.cull_distance_emulation` (off) | 3 |
| guard-band | Guard band and discard band clipping | `gpu.xenos.guard_band` (off) | 9 |
| point-sprites | Point size by export mode | `gpu.xenos.point_size_by_export_mode` (off) | 1 |

Before testing on Mac or Linux: `tests/unit/gpu/dual_source_blend_test.cpp` is built on every platform, but its DXBC cases call the Direct3D 12 shader translator, which is built on Windows only. So `unit_tests` will probably not link on Mac or Linux until those cases move into the Direct3D 12 block of the test CMake file. This was noted in review and not fixed. The same problem in the clip distance test was fixed (cdc80a86).

## vk-dynamic-rendering-attachment-count

### What it does

- With Vulkan dynamic rendering, every color slot below the attachment count must hold a valid attachment.
- When a draw left a gap between used color targets (for example RT0 and RT2, with RT1 masked out), the gap slot was left zeroed. That breaks the Vulkan valid usage rules.
- Now every slot below the count is a valid attachment (a gap slot gets no image view), and the slots come from the render pass key, as pipeline creation does. The pipeline and the begin-rendering side share one count helper.
- Direct3D 12 was already right: it fills gaps with null render target views.

### Setting

None: it is a bug fix at default settings.

### Commits

- [1b75d2fa](https://github.com/Graine25/rexglue-sdk/commit/1b75d2fa) refactor(gpu): build the vulkan dynamic rendering attachments in a helper
- [e549e19d](https://github.com/Graine25/rexglue-sdk/commit/e549e19d) fix(gpu): give every declared vulkan dynamic rendering color slot a valid attachment

### Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

- [d1a4cf163](https://github.com/has207/xenia-edge/commit/d1a4cf163) [Vulkan] Emit dynamic-rendering attachment slots to match declared count
- Adapted: the slots follow the key, as in edge. This port also sets the structure type on gap slots, which edge leaves zeroed. The count mismatch edge fixed cannot happen in rexglue today, but the shared helper keeps both sides in step.

### Tests

- `tests/unit/gpu/vulkan_rendering_attachments_test.cpp` (`[gpu][vulkan]`, 5 cases): the count per key, every one of the 32 keys gives valid slots below the count, the RT0 and RT2 gap, key bits without views, and shared depth and stencil views.
- Three of these cases fail with the refactor alone and pass with the fix.

### Not verified

- No GPU run and no validation layer run.
- RADV and MoltenVK behavior with gap slots is not checked.

### Still open

- No questions for the maintainer.

### Test on Mac and Linux

- Vulkan on Linux and through MoltenVK on the Mac. No Direct3D 12 part.
- Run `unit_tests "[gpu][vulkan]"`.
- There is no setting. With the Vulkan validation layer on, a draw that masks a middle color target should give no attachment errors.

## vk-depth-bias-control

### What it does

- The guest depth bias is an absolute depth offset.
- On a float depth buffer, the host bias unit shrinks with depth, so decals can Z-fight far from the near plane, mostly with reversed depth.
- With `VK_EXT_depth_bias_control` (force UNORM representation and exact bias), the bias unit is a constant 2^-24 at every depth.
- The extension is requested whenever the device has it. It is only used with the setting on and all three features present. The bias factor for float24 depth is halved then, because the host stores guest depth 0 to 1 as 0 to 0.5.
- The setting can change at run time: the bias is set again when it flips.
- Direct3D 12 has no API for this, so nothing changes there.

### Setting

`gpu.vulkan.depth_bias_control`, default `false`, takes effect at run time (no restart). Off, the bias and its factor are bit-identical to before.

### Commits

- [ad37b833](https://github.com/Graine25/rexglue-sdk/commit/ad37b833) feat(gpu): detect VK_EXT_depth_bias_control on vulkan devices
- [1cf413d6](https://github.com/Graine25/rexglue-sdk/commit/1cf413d6) feat(gpu): apply the vulkan depth bias in constant units behind gpu.vulkan.depth_bias_control

### Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

- [a8d034c00](https://github.com/has207/xenia-edge/commit/a8d034c00) [Vulkan] Apply depth bias in constant units with VK_EXT_depth_bias_control
- Ported: detection, the deferred command and the halved float24 factor. Two differences: here it is off by default (edge turns it on), and a toggle at run time sets the bias again.

### Tests

- `tests/unit/gpu/vulkan_device_request_test.cpp` (`[gpu][vulkan]`): the extension is requested only with GPU emulation and properties2, and exact force UNORM needs all three features.
- `tests/unit/gpu/depth_bias_factor_test.cpp` (`[gpu][depth_bias]`, 4 cases): factors unchanged without constant units, and with them the modeled host bias equals the guest float24 offset at every depth from 2^-1 to 2^-20.

### Not verified

- No GPU run and no validation layer run with the setting on.
- Which drivers expose the extension was not checked here. Mesa and NVIDIA are expected to; AMD's own driver and MoltenVK are unknown.
- The slope term is unchanged.

### Still open

- Edge turns this on by default. Should the default flip to on after a hardware check?

### Test on Mac and Linux

- Vulkan on Linux and through MoltenVK on the Mac (only if MoltenVK exposes the extension, which waits on the Mac vulkaninfo check).
- Run `unit_tests "[depth_bias]"` and `unit_tests "[gpu][vulkan]"`.
- With the setting on, decals far from the near plane on float depth should stop Z-fighting. Off should look as before.

## vk-sample-locations

### What it does

- Xenos MSAA samples sit at other positions than the host's standard ones. Depth that a title resolves from one sample and tests again can then miss.
- Some titles shift the viewport by a quarter pixel at 2x (an eighth at 4x) under predicated tiling. That lands on sample 0 only at the Xenos positions.
- The 2x and 4x Xenos positions are now in shared code, with the mapping to host render target samples. With resolution scaling, a viewport shift onto a sample is kept unscaled.
- Vulkan, with `VK_EXT_sample_locations`: draw and transfer pipelines, depth images, depth barriers and render pass begin carry the Xenos positions. Without variable sample locations, dynamic rendering falls back to render passes.
- Direct3D 12, with programmable sample positions (tier 1): positions are set per command list, and multisampled depth is decompressed in place before it is read.
- Only host render targets change. The ROV and FSI half of the edge commit is not ported.

### Setting

- `gpu.vulkan.sample_locations`, default `false`, init only (restart needed).
- `gpu.d3d12.sample_positions`, default `false`, init only (restart needed).
- Off, pipelines, images, barriers and viewports are bit-identical to before. Only the extension request and its properties are new.

### Commits

- [85c0365f](https://github.com/Graine25/rexglue-sdk/commit/85c0365f) feat(gpu): detect VK_EXT_sample_locations on vulkan devices
- [da0df0c8](https://github.com/Graine25/rexglue-sdk/commit/da0df0c8) feat(gpu): add the xenos msaa sample positions and keep a viewport shift onto them unscaled
- [1c71e815](https://github.com/Graine25/rexglue-sdk/commit/1c71e815) feat(gpu): rasterize vulkan msaa render targets at the xenos sample positions behind gpu.vulkan.sample_locations
- [0fbd41fb](https://github.com/Graine25/rexglue-sdk/commit/0fbd41fb) feat(gpu): rasterize d3d12 msaa render target views at the xenos sample positions behind gpu.d3d12.sample_positions
- [23e41d5c](https://github.com/Graine25/rexglue-sdk/commit/23e41d5c) fix(gpu): clear a new d3d12 msaa depth render target under the xenos sample positions (review fix)
- [857639bb](https://github.com/Graine25/rexglue-sdk/commit/857639bb) fix(gpu): keep the depth sample locations when a vulkan direct resolve reads its render targets (fix from the review of the merged branch)

### Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

- [cc4981a46](https://github.com/has207/xenia-edge/commit/cc4981a46) [GPU] Rasterize at Xenos MSAA sample positions
- Adapted: ported for host render targets on both backends, behind settings that are off by default. Edge applies it always.
- Not ported: the ROV and FSI shader half. It would change every ROV and FSI title by default, and rexglue's FSI still numbers 4x samples the old way, so it needs its own item.

### Tests

- `tests/unit/gpu/xenos_sample_positions_test.cpp` (`[gpu][sample_positions]`, 5 cases): the positions, the host sample mapping, and the unscaled viewport shift under scaling.
- `tests/unit/gpu/vulkan_sample_locations_test.cpp` (`[gpu][vulkan][sample_positions]`, 3 cases), plus device request and viewport key cases in `vulkan_device_request_test.cpp` and `draw_state_test.cpp`. The backend plumbing has no CPU test.

### Not verified

- No GPU run, no validation layer or D3D12 debug layer run.
- Driver coverage of the sample counts and variable sample locations is unknown. RADV reports no variable locations, which forces render passes.
- The positions of samples other than 0 rest on an R6xx-derived inference. Nothing in the XDK confirms them.
- Whether the in-place D3D12 decompress also needs the resolve destination state is not checked.

### Still open

- Is the R6xx-derived pattern acceptable without console captures? Should the default flip to on after a hardware check?
- Should the ROV and FSI half land, and behind these settings or a shared `gpu.xenos` one?
- One setting per backend, as here, or one shared setting?

### Test on Mac and Linux

- Vulkan on Linux and through MoltenVK on the Mac (MoltenVK support waits on the Mac vulkaninfo check). The D3D12 setting is Windows only.
- Run `unit_tests "[sample_positions]"`.
- With the setting on and 2x or 4x MSAA, depth tested again after a one-sample resolve should stop missing. Off should look as before.

## vk-dual-source-blend

### What it does

- With host render targets and `gpu.xenos.snorm16_render_target_full_range` on (the default), 16-bit fixed targets (`k_16_16`, `k_16_16_16_16`) are stored divided by 32.
- The divide also reaches the source the blend factors read. So an alpha blend with a source alpha of 1 lets through 1/32 of the color.
- Now the pixel shader also writes its source times 32 as a second blend input, and RT0's source factors read it (the SRC1 factors).
- It applies only to draws that write RT0 alone and blend with a source color or source alpha factor. Other render targets bound by an earlier draw are unbound first; while others are bound, the plain factors are kept.
- Both backends: Vulkan where the device has dual-source blending, Direct3D 12 always.
- A later fix (f0c2c4a5) makes the MIN and MAX premultiply on these targets use the alpha times 32 too. That one applies at default settings.

### Setting

- `gpu.vulkan.dual_source_blend`, default `false`, takes effect at run time.
- `gpu.d3d12.dual_source_blend`, default `false`, takes effect at run time.
- Off, shaders, pipelines and PSOs are bit-identical to before.

### Commits

- [ee3c491f](https://github.com/Graine25/rexglue-sdk/commit/ee3c491f) feat(gpu): detect vulkan dual-source blending
- [a21f6de8](https://github.com/Graine25/rexglue-sdk/commit/a21f6de8) feat(gpu): output the rt0 blend source without the 16-bit fixed divide for dual-source blending
- [004b8bd7](https://github.com/Graine25/rexglue-sdk/commit/004b8bd7) feat(gpu): blend a vulkan 16-bit fixed rt0 with dual-source factors behind gpu.vulkan.dual_source_blend
- [64ef46f4](https://github.com/Graine25/rexglue-sdk/commit/64ef46f4) feat(gpu): blend a d3d12 16-bit fixed rt0 with dual-source factors behind gpu.d3d12.dual_source_blend
- [bcabf2dd](https://github.com/Graine25/rexglue-sdk/commit/bcabf2dd) fix(gpu): unbind render targets after rt0 for dual-source blending and keep the plain factors while others are bound (review fix)
- [f0c2c4a5](https://github.com/Graine25/rexglue-sdk/commit/f0c2c4a5) fix(gpu): pre-multiply min and max blends by the unscaled alpha on 16-bit fixed host render targets (fix from the review of the merged branch)

### Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

- [f5540028d](https://github.com/has207/xenia-edge/commit/f5540028d) [GPU] Blend remapped 16-bit fixed RT0 with dual-source factors
- Adapted: the RT0-only rule, the source factor set and the SRC1 remap are ported. The shader scale is 32 here (edge's remap differs). The Direct3D 12 DXBC path is new here; edge left D3D12 off. Edge has no setting.

### Tests

- `tests/unit/gpu/dual_source_blend_test.cpp` (`[dual_source_blend]`): the blend math, the per-format decision, the factor set, the Vulkan SRC1 map, the SPIR-V and DXBC outputs, and the modification bit layout.
- `tests/unit/gpu/render_target_cache_test.cpp` (`[render_target][dual_source_blend]`): earlier render targets stay bound until they are unbound after RT0. `draw_state_test.cpp` covers the premultiply masks of f0c2c4a5.

### Not verified

- No GPU run, no validation layer or D3D12 debug layer run.
- Driver coverage of dual-source blending on MoltenVK and mobile is unknown. Without it the Vulkan setting does nothing.
- Whether Xenos clamps the blend factors of these formats is unknown.
- Still divided: SRC_ALPHA_SATURATE, destination factors, and draws that write more than RT0.

### Still open

- One setting per backend or one shared `gpu.xenos` setting? Flip the default to on?
- The MIN and MAX premultiply now uses the alpha times 32 at default settings (f0c2c4a5). Confirm that is wanted without a setting.

### Test on Mac and Linux

- Vulkan on Linux and through MoltenVK on the Mac. The D3D12 setting is Windows only.
- Run `unit_tests "[dual_source_blend]"`. Its DXBC cases need the Windows-only translator (see the note at the top).
- With the setting on, alpha blends into 16-bit fixed targets should no longer look 32 times too weak.

## vk-fragment-barycentric

### What it does

- Some titles compare interpolated pixel shader inputs for equality. On some GPUs, fixed-function interpolation of a value that is equal at all three vertices does not return it exactly, which shows as noise.
- With `VK_KHR_fragment_shader_barycentric`, the shader now reads the three vertex values and interpolates them itself as `v0 + (v1 - v0) * b1 + (v2 - v0) * b2`. That form is exact for equal inputs.
- Only filled triangles use it. Lines, points, line or point polygon modes and wireframe tessellation keep fixed-function interpolation. Centroid inputs keep it too.
- It works on both the host render target and FSI paths.
- MoltenVK is excluded: it advertises the feature but cannot translate the shader inputs.
- Direct3D 12 is not applicable: DXBC has no barycentric access.

### Setting

`gpu.vulkan.fragment_barycentric`, default `false`, takes effect at run time. Off, shaders are bit-identical to before.

### Commits

- [aaa55da6](https://github.com/Graine25/rexglue-sdk/commit/aaa55da6) feat(gpu): detect VK_KHR_fragment_shader_barycentric on vulkan devices
- [18349a86](https://github.com/Graine25/rexglue-sdk/commit/18349a86) feat(gpu): interpolate spir-v pixel shader inputs from their vertex values with barycentric coordinates
- [7a376fb5](https://github.com/Graine25/rexglue-sdk/commit/7a376fb5) feat(gpu): interpolate vulkan triangle pixel shader inputs exactly behind gpu.vulkan.fragment_barycentric

### Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

- [155636834](https://github.com/has207/xenia-edge/commit/155636834) [Vulkan] Add support for precise pixel shader interpolation
- Adapted: detection, per-vertex inputs and manual interpolation are ported. The formula is different (edge's average-based form is not exact by construction). Centroid inputs, lines, points and polygon modes are handled separately. Only the KHR extension is requested. Off by default; edge turns it on.
- [86ba193bf](https://github.com/has207/xenia-edge/commit/86ba193bf) [Vulkan/MoltenVK] Disable barycentric shader path
- Ported: the feature stays off on MoltenVK.

### Tests

- `tests/unit/gpu/fragment_barycentric_test.cpp` (`[gpu][vulkan][barycentric]`, 6 cases): the filled-triangle decision, the modification bit, and the SPIR-V inputs on the host render target and FSI paths. Without the bit or the feature the SPIR-V is unchanged.
- `vulkan_device_request_test.cpp`: the extension request, and the feature off on MoltenVK.

### Not verified

- No GPU run and no validation run of a whole pipeline.
- Driver coverage was not checked here.
- Whether line or point polygon modes really break barycentrics is not checked; they are excluded to be safe.
- Centroid inputs can still show the noise. The cost per interpolator is not measured.

### Still open

- Edge turns this on by default. Flip after a hardware check?
- Should centroid inputs also be interpolated per vertex, or is fixed-function centroid interpolation acceptable?

### Test on Mac and Linux

- Vulkan on Linux only. On the Mac the setting has no effect (MoltenVK is excluded).
- Run `unit_tests "[barycentric]"`.
- With the setting on, surfaces that compare interpolated values should lose their noise.

## vk-device-fault

### What it does

- When a Vulkan device is lost, rexglue could not say why.
- With `VK_EXT_device_fault`, it now logs the driver's fault description, the faulting GPU addresses and the vendor fault codes, once per device.
- The report is read only after a device loss: in the fence wait, in queue submit, and in the presenter's acquire, submit and present.
- The query and formatting live in a small header, so they can be tested with a fake driver call.
- Direct3D 12 already has this: DRED output with `gpu.d3d12.debug`.

### Setting

`gpu.vulkan.device_fault`, default `false`, init only (restart needed). Off, the extension is not requested and device creation is unchanged.

### Commits

- [1441cbf3](https://github.com/Graine25/rexglue-sdk/commit/1441cbf3) feat(gpu): enable VK_EXT_device_fault on vulkan devices behind gpu.vulkan.device_fault
- [63a2c192](https://github.com/Graine25/rexglue-sdk/commit/63a2c192) feat(gpu): log the vulkan driver fault report once when the device is lost

### Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

- [bf2f984f7](https://github.com/has207/xenia-edge/commit/bf2f984f7) [Vulkan] Wire VK_EXT_device_fault to log driver fault description
- Adapted: behind an off-by-default setting (edge always requests it). The query accepts an incomplete result and keeps the counts in bounds. The call sites are rexglue's own device-lost points.

### Tests

- `tests/unit/gpu/vulkan_device_fault_test.cpp` (`[gpu][vulkan]`, 6 cases): the full report, a description only, entries added between the two calls, failed calls, and unterminated strings.
- `vulkan_device_request_test.cpp`: off by default, and requested only with the setting and properties2.

### Not verified

- No real device loss was provoked, so no real driver report was seen.
- Whether the feature costs anything at run time on some drivers is not measured.
- The promoted `VK_KHR_device_fault` is not requested.

### Still open

- Turn it on by default (it only logs after a loss), or keep it opt-in?
- Request `VK_KHR_device_fault` as well, or keep the EXT only?

### Test on Mac and Linux

- Vulkan on Linux and through MoltenVK on the Mac (MoltenVK support is unknown).
- Run `unit_tests "[gpu][vulkan]"`.
- With the setting on, a device loss should be followed by one fault report in the log, if the driver has the feature. Off should log as before.

## vk-constant-alpha

### What it does

- Guest blend factors 14 and 15 read only the alpha of the blend constant.
- Vulkan devices without `constantAlphaColorBlendFactors` (MoltenVK is the expected one) cannot use constant alpha as a color factor. rexglue already mapped it to constant color, but the constant stayed RGB, so the factor read R, G and B instead of A.
- Now the blend constant alpha is copied into all four channels when no written target also uses a constant color factor. This matches Direct3D 12, and the code is now one shared helper.
- On devices with the feature (every desktop driver), the constants are bit-identical to before.
- A draw that mixes constant color and constant alpha factors keeps the RGB constant, as on Direct3D 12.

### Setting

None: it is a bug fix at default settings. It is only active on devices without the feature.

### Commits

- [74408426](https://github.com/Graine25/rexglue-sdk/commit/74408426) refactor(gpu): build the host blend constant in a shared draw state helper
- [3e3614a9](https://github.com/Graine25/rexglue-sdk/commit/3e3614a9) refactor(gpu): map vulkan constant alpha color factors without the feature in the blend factor map
- [d9c9da81](https://github.com/Graine25/rexglue-sdk/commit/d9c9da81) fix(gpu): replicate the blend constant alpha on vulkan devices without constant alpha color factors

### Xenia edge origin

New here, no edge commit. It ports rexglue's own Direct3D 12 behavior to Vulkan.

### Tests

- `draw_state_test.cpp` (`[gpu]`): the host constant is raw with the feature and alpha four times without it, with masked, unbound and constant-color targets.
- `vulkan_blend_factor_test.cpp` (`[gpu][vulkan]`): all 32 guest factors through the map, and each source and destination pair of zero, one and the constant color and alpha factors (mixed constant color and alpha pairs skipped) checked against the guest result, with and without the feature.

### Not verified

- No device without the feature was available, so the fix is inactive on every device it was built for. No capture, no validation run.
- The mixed constant color and constant alpha case is still approximate.

### Still open

- No questions for the maintainer.

### Test on Mac and Linux

- Vulkan through MoltenVK on the Mac is the only expected device where this is active (waits on the Mac vulkaninfo check). On Linux desktop drivers nothing changes.
- Run `unit_tests "[gpu][vulkan],*constant alpha*,*blend constant*"`.
- There is no setting. On the Mac, blends with a constant alpha factor should match Windows.

## vk-tess-adaptive-factors

### What it does

- In adaptive (per-edge) tessellation, the guest index buffer holds 32-bit float edge factors.
- The Vulkan vertex shader converted them as integers, so every adaptive patch got the maximum factor. It now reads them as float bits, adds 1 and clamps, as Direct3D 12 does.
- Endian mode 3 (16-in-32) swapped all four bytes on Vulkan. It now swaps the 16-bit halves only. The swap is one shared macro that the CPU tests also run.
- On devices without full 32-bit indices, the 24-bit index conversion cut off the float exponent. Factors are now stored shifted by 8 bits, and a system flag tells the shader to shift them back.
- A NaN factor now clamps to the minimum, as on Direct3D 12.
- Direct3D 12 was already right.

### Setting

None: it is a bug fix at default settings.

### Commits

- [d6950885](https://github.com/Graine25/rexglue-sdk/commit/d6950885) fix(gpu): swap only the 16 bit halves for endian mode 3 in the vulkan tessellation vertex shaders
- [274e6d6b](https://github.com/Graine25/rexglue-sdk/commit/274e6d6b) fix(gpu): read vulkan adaptive tessellation edge factors as float bits
- [64413d80](https://github.com/Graine25/rexglue-sdk/commit/64413d80) fix(gpu): keep vulkan adaptive tessellation factors as float bits in 24 bit host indices (review fix)
- [754b55da](https://github.com/Graine25/rexglue-sdk/commit/754b55da) fix(gpu): clamp nan vulkan adaptive tessellation factors to the minimum like direct3d 12 (review fix)

### Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

- [68ca6429f](https://github.com/has207/xenia-edge/commit/68ca6429f) [Vulkan] Add tesselation support
- [ea383c15d](https://github.com/has207/xenia-edge/commit/ea383c15d) [Vulkan] Add tesselation support
- Adapted: the float-bits read and the halves-only swap are ported as semantics. rexglue keeps its own runtime GLSL strings.
- [66779fb87](https://github.com/has207/xenia-edge/commit/66779fb87) [Vulkan] Fix adaptive tessellation issues
- Not ported: its domain shader patch index and winding changes are outside this fix, as the plan said.

### Tests

- `tests/unit/gpu/tessellation_glsl_test.cpp` (`[gpu][tessellation]`): the swap matches the guest swap for all modes, mode 3 swaps halves only, both shaders use the shared helper, factors survive as float bits, the NaN branch, and the 24-bit flag.
- `primitive_processor_simd_test.cpp` (`[primitive_processor][tessellation]`): the 24-bit encoding keeps sign, exponent and NaN, and one buffer is converted apart for adaptive factors and patch indices.

### Not verified

- No adaptive tessellation run on any device. The tessellation hardware captures are not available.
- Not run on a device without full 32-bit indices.

### Still open

- Is dropping the low 8 mantissa bits acceptable on devices without full 32-bit indices, or should the shader fetch the factors from shared memory?
- Found while checking, not fixed: on those devices the Vulkan vertex index endian override can swap converted indices twice for the indexed tessellation shader. Should the override apply only to the paths that read guest memory?

### Test on Mac and Linux

- Vulkan on Linux only. MoltenVK has no tessellation, so nothing runs on the Mac.
- Run `unit_tests "[tessellation]"`.
- There is no setting. Adaptive tessellation should vary per edge instead of always using the maximum factor.

## tess-spacing

### What it does

- The spacing per mode was checked and was already right on both backends: discrete uses integer spacing, continuous and per-edge use fractional even.
- The bug was the discrete level. The XDK documents that discrete levels are truncated. rexglue passed level + 1 unrounded, and integer spacing rounds up, so level 3.5 gave 5 segments instead of 4.
- The discrete factor is now `trunc(level) + 1`, and 1 for levels below 0 or NaN. Levels at or below -1 and NaN used to give a host factor of 0 or less, which culled the patch. They now give 1 segment.
- One shared helper feeds both backends through the system constants, so no shader changed.
- Integer discrete levels and continuous and per-edge modes are unchanged.

### Setting

None: it is a bug fix at default settings. Only fractional discrete levels change.

### Commits

- [50a706d0](https://github.com/Graine25/rexglue-sdk/commit/50a706d0) refactor(gpu): compute the host tessellation factor range in a shared draw state helper
- [1238d384](https://github.com/Graine25/rexglue-sdk/commit/1238d384) fix(gpu): truncate the discrete tessellation level to whole inner points
- [088ffa80](https://github.com/Graine25/rexglue-sdk/commit/088ffa80) test(gpu): check the vulkan tessellation spacing and control shader factor per guest mode

### Xenia edge origin

New here, no edge commit. Edge has the same spacing and the same untruncated factor, so nothing was ported.

### Tests

- `draw_state_test.cpp` (`[gpu][draw_state][tessellation]`): the factor range, the discrete truncation from 1 to 14 in 0.1 steps, and the continuous segment counts.
- `tessellation_glsl_test.cpp` (`[gpu][tessellation]`): the Vulkan domain shader spacing per mode, and the control shader reading the factor range maximum.

### Not verified

- No tessellation hardware captures and no device run. The fix rests on the XDK documentation and its figures.
- Host tessellators do not draw the Xenos uniform triangle grid of discrete mode. Only the segment count per edge matches.
- The documented ranges are not clamped. Line patches are still unsupported on Vulkan.

### Still open

- Is the vendor documentation enough evidence for the truncation, or should it wait behind a setting until the captures exist?
- Should discrete levels be clamped to 1 to 14 and continuous to 1 to 15?

### Test on Mac and Linux

- Vulkan on Linux only. MoltenVK has no tessellation.
- Run `unit_tests "[tessellation]"`.
- There is no setting. A fractional discrete level such as 3.5 should give 4 segments per edge.

## vertex-kill-no-cull-distance

### What it does

- On Xenos, vertex kill in AND mode drops a primitive only when all its vertices are killed. Cull-only user clip planes cull, they do not clip.
- On Vulkan devices without cull distances (MoltenVK, some mobile drivers), rexglue fell back to killing a primitive when any vertex was killed, and turned cull-only planes into clip planes.
- With the new setting, those culling distances are written as clip distances, as -1 outside and 2^24 inside. A primitive outside at every vertex is clipped whole. Any other loses only a tiny sliver at the outside vertices.
- Stored pipelines that need clip or cull distances the device lacks are now refused.
- Found while testing: the rectangle-list vertex shader's local arrays could share a type with a strided array, which Vulkan forbids. That is fixed at default settings.

### Setting

`gpu.vulkan.cull_distance_emulation`, values `off`, `auto`, `always`, default `off`, takes effect at run time. `auto` applies on devices with clip but no cull distances. `always` applies on every device with clip distances, for testing on desktop. The other two commits apply at default settings.

### Commits

- [2ac9fc99](https://github.com/Graine25/rexglue-sdk/commit/2ac9fc99) fix(gpu): give the vulkan rectangle vertex shader local arrays types without an array stride
- [bf84bcd3](https://github.com/Graine25/rexglue-sdk/commit/bf84bcd3) fix(gpu): refuse stored vulkan pipelines whose vertex shader needs missing clip or cull distances
- [dfe85da7](https://github.com/Graine25/rexglue-sdk/commit/dfe85da7) feat(gpu): cull vulkan vertex kill and cull-only user clip planes with clip distances behind gpu.vulkan.cull_distance_emulation

### Xenia edge origin

New here, no edge commit.

### Tests

- `tests/unit/gpu/geometry_shader_distances_test.cpp` (`[gpu][vulkan]`, 6 new cases): the setting values, the distance mode table, the clipped-whole rule over all outside masks, the SPIR-V of vertex, rectangle and point shaders with the bit, and no strided local arrays.
- Geometry shaders are covered through their distance count helper, not by validating emitted code.

### Not verified

- No device run. Not run on MoltenVK or any device without cull distances, and `always` was not run on a desktop device.
- Which devices lack cull distances waits on the Mac vulkaninfo check (MoltenVK is assumed).
- The sliver size on very large primitives is not measured.

### Still open

- Should the default be `auto`? MoltenVK would then get AND vertex kill and real cull-only planes.
- Is the -1 / 2^24 encoding acceptable, or should such hosts use a separate cull pass?
- Should 2ac9fc99 go out as its own PR?

### Test on Mac and Linux

- Vulkan through MoltenVK on the Mac is the main target, with `auto`. On Linux use `always` to exercise it on a desktop driver.
- Run `unit_tests "[gpu][vulkan]"`.
- With the setting on, primitives with only some vertices killed should stay drawn, and cull-only planes should drop whole primitives instead of cutting them. Off should look as before.

## guard-band

### What it does

- Xenos clips X and Y at the guard band (`PA_CL_GB_*_CLIP_ADJ` times W), which is much larger than the viewport. It discards primitives wholly past the discard band, clips Z on the raw shader position, and does not clip rectangle lists.
- rexglue clipped X and Y at the viewport, clipped Z after the position format conversion, and clipped rectangle lists like other primitives.
- With the setting on, one shared helper decides per draw. Rectangle lists draw unclipped with depth clamped to 0 to 1. Z and the guard band use clip distances from the raw position, or the host viewport grows to the guard band. The discard band uses cull distances where the host has real ones.
- At most 8 clip and cull distances are used. The user planes and vertex kill are reserved first.
- With the setting on, the `PA_CL_GB_*` registers start at 2.0 and 1.0 instead of 0.
- Found while adding the distances: the Direct3D 12 cull distance signature mask was wrong. That is fixed at default settings.

### Setting

`gpu.xenos.guard_band`, default `false`, takes effect at run time. The register start values are written only when a title starts with it on. Off, the viewport and the pipeline keys are unchanged. The translated shaders still gain one unused system constant (`guard_band_adj`), so they are not bit-identical.

### Commits

- [2241e1ab](https://github.com/Graine25/rexglue-sdk/commit/2241e1ab) feat(gpu): decide the guard band clipping of a draw behind gpu.xenos.guard_band
- [37da5149](https://github.com/Graine25/rexglue-sdk/commit/37da5149) fix(gpu): give direct3d 12 vertex cull distances the signature components after the clip distances
- [627dc061](https://github.com/Graine25/rexglue-sdk/commit/627dc061) feat(gpu): clip x and y at the guard band and draw rectangle lists unclipped with clamped depth behind gpu.xenos.guard_band
- [f5b45d2a](https://github.com/Graine25/rexglue-sdk/commit/f5b45d2a) feat(gpu): clip vulkan draws at the raw position z and guard band and cull past the discard band with clip and cull distances
- [266e5bbe](https://github.com/Graine25/rexglue-sdk/commit/266e5bbe) feat(gpu): clip direct3d 12 draws at the raw position z and guard band and cull past the discard band with clip and cull distances
- [cdc80a86](https://github.com/Graine25/rexglue-sdk/commit/cdc80a86) test(gpu): build the dxbc clip distance test only with the direct3d 12 translator (review fix)
- [11ade0c6](https://github.com/Graine25/rexglue-sdk/commit/11ade0c6) fix(gpu): write the guard band adjust reset values only with gpu.xenos.guard_band (review fix)
- [216d6806](https://github.com/Graine25/rexglue-sdk/commit/216d6806) docs(gpu): note the guard band adjust reset values of gpu.xenos.guard_band (review fix)
- [b7fbf550](https://github.com/Graine25/rexglue-sdk/commit/b7fbf550) fix(gpu): keep a zero viewport scale out of the ndc scale of point sprites that clip at user planes per corner (review fix)

### Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

- [c47487a9b](https://github.com/has207/xenia-edge/commit/c47487a9b) [GPU] Clip X and Y at the guard band and cull past the discard band
- [9a37a36f9](https://github.com/has207/xenia-edge/commit/9a37a36f9) [GPU] Clip Z against the raw position for the Z/W and 1/W formats
- [62a3fc714](https://github.com/has207/xenia-edge/commit/62a3fc714) [GPU] Clamp rectangle list depth instead of clipping at the Z planes
- Adapted: the rules are ported behind an off-by-default setting. The Direct3D 12 half is new code, because rexglue uses its own DXBC translator. The distance budget is stricter than edge's, which could ask for more than 8.

### Tests

- `tests/unit/gpu/guard_band_test.cpp` (`[gpu][draw_state][guard_band]`, 17 cases): the per-draw decision, the 8-distance budget over all user plane masks, the guard band viewport, the register start values, and the extent estimate.
- `dxbc_clip_distances_test.cpp` (`[clip_distances]`, Windows only) and `geometry_shader_distances_test.cpp` (`[gpu][vulkan][guard_band]`): the signature masks and the clip and cull components the shaders write.

### Not verified

- No device run on Vulkan or Direct3D 12, and no hardware capture. The register start values are not checked against hardware.
- The DXBC point geometry shader with raw distances is not validated.
- A toggle in the middle of a draw can pair a guard band viewport with a shader without raw distances for that one draw.

### Still open

- Are the register start values (2.0 clip, 1.0 discard) right? Should the setting default to on once it has run on devices?
- Should the discard band also run on Vulkan hosts that emulate cull distances?
- Is the stricter 8-distance budget the intended fix for the edge overflow?
- Should 37da5149 go out as its own PR?

### Test on Mac and Linux

- Vulkan on Linux and through MoltenVK on the Mac. The Direct3D 12 half is Windows only. MoltenVK is expected to lack cull distances, so the discard band would be off there.
- Run `unit_tests "[guard_band]"`.
- With the setting on, geometry crossing the screen edge and rectangle lists should show no new holes or depth errors. Off should look as before.

## point-sprites

### What it does

- The XDK documents that the vertex shader's `oPts.x` sizes a point sprite only in the sprite and sprite-kill export modes. In the other modes the size comes from `PA_SU_POINT_SIZE`.
- rexglue used the shader size whenever the shader wrote `oPts.x`.
- With the setting on and a non-sprite export mode, the size clamp becomes -1 to -1. The shaders already treat a negative size as "use the constant size", so no shader, key or version changes.
- The point size constants now come from one shared helper for both backends and the extent estimate.
- The rest of the audit matched the XDK: the constant size, the min and max clamp, the register layout, the sprite coordinates, and center-only discard band culling.

### Setting

`gpu.xenos.point_size_by_export_mode`, default `false`, takes effect at run time. Off, the values are the same as before.

### Commits

- [538c9d1e](https://github.com/Graine25/rexglue-sdk/commit/538c9d1e) feat(gpu): size points from the vertex shader only in the sprite export modes behind gpu.xenos.point_size_by_export_mode

The guard-band review fix b7fbf550 also touches point sprites that clip at user planes.

### Xenia edge origin

New here, no edge commit. The older edge point sprite code is already in rexglue.

### Tests

- `tests/unit/gpu/point_sprite_test.cpp` (`[gpu][draw_state][point_sprite]`, 5 cases): the constants per export mode, the signed clamp model, only modes 2 and 5 keep the vertex size with the setting on, off by default, and the extent estimate.
- The shader side is unchanged, so there is no new translator test.

### Not verified

- No device run and no hardware capture. The rule comes from the XDK documentation.
- Still open for a capture: whether the vertex size is quantized to 12.4 fixed point, what the `PA_CL_POINT_*` registers do, what the sprite coordinates hold when sprites are not enabled, and whether 256 is a hardware size limit.

### Still open

- Is the system constant gate acceptable, rather than a shader modification bit?
- Should the setting default to on?
- `oPts.z` vertex kill has the same documented rule. Should it be gated the same way?
- With resolution scaling, sprite coordinates are taken at host pixel centers. Should there be an option to take them at the guest pixel center?

### Test on Mac and Linux

- Vulkan on Linux and through MoltenVK on the Mac. Direct3D 12 is Windows only.
- Run `unit_tests "[point_sprite]"`.
- With the setting on, points from shaders outside the sprite export modes should take the constant size. Off should look as before.

## Merge notes

The raster track was merged last, as merge commit 3d76fb77. Its own commit hashes did not change when the branch messages were rewritten.

- All Vulkan device extensions from the queries and raster tracks were kept side by side.
- On a Vulkan device loss, the queued GPU completions are cancelled first, then the fault report is logged.
- Dual-source blending meets the per-target premultiply masks from the shaders track:
  - In DXBC, the dual-source bit moved from bit 50 to bit 56, next to the masks. It overlaps a ROV-only field, which is unused without ROV. Stored D3D12 pipelines keyed on the old layout are no longer valid.
  - In SPIR-V the padding shrank, so the barycentric bit stays at bit 63.
  - Both translators write the dual-source output before the premultiply, then apply the masks per target.
- At startup, the shaders track setup runs first, then the guard band register start values.
- Two later fixes from the review of the merged branch touch this track: 857639bb (vk-sample-locations) and f0c2c4a5 (vk-dual-source-blend).
