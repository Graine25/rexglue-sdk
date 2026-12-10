# Textures and resolves

This track covers texture uploads, the guest texture layout, the 8-bit alias formats, resolution-scaled mips and resolves, direct resolves from host render targets, and gamma precision in transfers and resolves. It has 13 items in 74 commits: the 71 commits of the track, merged into `phase3/all` in [2305cb27](https://github.com/Graine25/rexglue-sdk/commit/2305cb27), and 3 fixes from the review of the merged branch. Every new setting is off by default. One existing default changes: `gpu.xenos.direct_host_resolve` goes from true to false, which keeps today's output (see direct-resolve-stub-off). The track adds no perf counters.

The branch is `phase3/all` at f0c2c4a5. [Whole-branch diff](https://github.com/Graine25/rexglue-sdk/compare/phase2/complete...phase3/all).

| Item | What it fixes or adds | Setting (default) | Commits |
|---|---|---|---|
| direct-resolve-stub-off | The direct resolve stub stops counting a dump as a success | `gpu.xenos.direct_host_resolve` (now false) | 3 |
| vk-texture-uploads | Upload barrier, scaled mip copy size, 3D-as-2D wrapper size and reload | None | 8 |
| resolution-scaled-mips | Makes the scaled mips no resolve wrote; mirrors read back scaled resolves | `gpu.xenos.resolution_scale_mips` (false), `gpu.xenos.readback_resolve_mirror` (false) | 11 |
| compute-blit-upload | Vulkan texture upload through a compute blit | `gpu.vulkan.compute_blit_upload` (false) | 6 |
| texture-layout-mips | Six guest texture layout fixes, and a 2x1 mip tail option | `gpu.xenos.texture_packed_mip_2x1_along_x` (false) | 9 |
| vk-8bit-alias-formats | `k_8_B` and `k_8_8_8_8_A` get host formats; aliases share the base texture | None | 7 |
| resolve-downscale-layout | The readback downscale reads the layout scaled resolves write | None | 5 |
| resolve-emitter-hoist | The EDRAM dump shader emitter becomes shared code | None | 2 |
| vk-host-rt-direct-resolve | A real direct resolve on Vulkan and D3D12 | `gpu.xenos.direct_host_resolve` (false) | 6 |
| resolve-scaled-layout | Direct resolve with resolution scaling | `gpu.xenos.direct_host_resolve_scaled` (false) | 4 |
| gamma-transfer-midpoint | Every gamma byte survives UNORM16 transfers and clears | None | 4 |
| gamma-resolve | Gamma resolves average in linear | `gpu.xenos.resolve_pwl_gamma_decode` (false) | 5 |
| d3d12-srv-key-scaled | D3D12 descriptors follow a texture switch under one key | None | 4 |

## direct-resolve-stub-off

**What it does**

- `gpu.xenos.direct_host_resolve` was on by default, but the direct resolve behind it was a stub on both backends.
- The stub probed for pipelines, then did the plain EDRAM dump itself and reported a direct success. So the counters said "direct" for an ordinary dump.
- The stub now reports a fallback without dumping. The caller then does the same dump it always did, so the GPU work and output are unchanged.
- The default is now false, so the stub's probing no longer runs by default. The alias `xenos.direct_host_resolve` is kept.
- Later in this track, vk-host-rt-direct-resolve replaces the stub with a real direct resolve behind the same setting.

**Setting**

`gpu.xenos.direct_host_resolve`, existing, no restart. The default changes from true to false. This is the only default in the track that changes. Output at the new default is the same as before, because the old default only ran the stub.

**Commits**

- [89d90124](https://github.com/Graine25/rexglue-sdk/commit/89d90124) fix(gpu): report the direct resolve stub as a fallback instead of dumping
- [d7eb387c](https://github.com/Graine25/rexglue-sdk/commit/d7eb387c) fix(gpu): leave direct host resolve off by default
- [15231c43](https://github.com/Graine25/rexglue-sdk/commit/15231c43) test(gpu): cover the direct host resolve default

**Xenia edge origin**

New here, no edge commit.

**Tests**

- `render_target_cache_test.cpp`, `[gpu][render_target][settings]`: the default is false, a set value reads back, and a reset returns it to false.

**Not verified**

- No GPU run on either backend. That the output is unchanged rests on reading the code.
- Nothing reports the direct resolve counters yet, so the counter change is only visible in a debugger.
- No Mac or Linux build.

**Still open**

- OK to keep the default off? The real direct resolve on this branch has not run on a GPU yet.

**Test on Mac and Linux**

- `unit_tests "[render_target]"` on both.
- With the setting off, resolves take the dump plus copy path, as before. The "on" side is tested under vk-host-rt-direct-resolve.

## vk-texture-uploads

**What it does**

- Two uploads to the same Vulkan texture in one submission had no barrier between them (write after write). Now they do.
- With resolution scaling, a mip copy could be larger than the data loaded for it (Vulkan), or larger than the host mip when an axis reduces to 0 (D3D12). Both copies are now clamped. A review fix also boxes block-compressed D3D12 mips correctly above scale 4.
- The 3D-as-2D wrapper (`gpu.xenos.texture_3d_to_2d`) was created at the unscaled size while its load wrote scaled data. Edge reports a device lost there. It now uses the scaled host size.
- The wrapper was never reloaded after the title wrote its memory. It now reloads in place, through its own memory watch, when textures are requested.
- The size math lives in a new shared header, `pipeline/texture/host_extent.h`.

**Setting**

None: it is a bug fix at default settings. The fixes only show with resolution scaling, repeated uploads in one submission, or the 3D-as-2D wrapper after a guest write.

**Commits**

- [85db9beb](https://github.com/Graine25/rexglue-sdk/commit/85db9beb) fix(gpu): order consecutive vulkan uploads to the same texture
- [40915cff](https://github.com/Graine25/rexglue-sdk/commit/40915cff) fix(gpu): clamp scaled vulkan mip uploads to the loaded footprint
- [9374fc71](https://github.com/Graine25/rexglue-sdk/commit/9374fc71) fix(gpu): clamp scaled d3d12 mip uploads to the host mip
- [8d0b601c](https://github.com/Graine25/rexglue-sdk/commit/8d0b601c) fix(gpu): size the vulkan 3d-as-2d wrapper by the scaled host extent
- [50f32d71](https://github.com/Graine25/rexglue-sdk/commit/50f32d71) fix(gpu): size the d3d12 3d-as-2d wrapper by the scaled host extent
- [0c60b51b](https://github.com/Graine25/rexglue-sdk/commit/0c60b51b) fix(gpu): reload the vulkan 3d-as-2d wrapper when its guest memory changes
- [2f99475a](https://github.com/Graine25/rexglue-sdk/commit/2f99475a) fix(gpu): reload the d3d12 3d-as-2d wrapper when its guest memory changes
- [37257229](https://github.com/Graine25/rexglue-sdk/commit/37257229) fix(gpu): box block-compressed scaled d3d12 mip uploads above scale 4 (review fix)

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [3087c4c5d](https://github.com/has207/xenia-edge/commit/3087c4c5d) [Vulkan] Barrier consecutive uploads to the same image
- [1fdbe569e](https://github.com/has207/xenia-edge/commit/1fdbe569e) [Vulkan] Barrier consecutive uploads to the same image
- [c8f214e2a](https://github.com/has207/xenia-edge/commit/c8f214e2a) [Vulkan] Keep the barrier between two uploads to the same texture
  - Ported: the barrier, forced even when both sides match.
- [a9eaf85dc](https://github.com/has207/xenia-edge/commit/a9eaf85dc) [GPU] Clamp texture-upload copy to the host mip subresource
  - Ported through the shared helper. The block-compressed box above scale 4 is new here.
- [6f0515e98](https://github.com/has207/xenia-edge/commit/6f0515e98) [Vulkan] Fix device lost with resolution scaling in 3D-as-2D textures
- [160ad4d9a](https://github.com/has207/xenia-edge/commit/160ad4d9a) [D3D12] Fix device lost with resolution scaling in 3D-as-2D textures
- [48111e8fb](https://github.com/has207/xenia-edge/commit/48111e8fb) [D3D12] Fix device lost with resolution scaling in 3D-as-2D textures
  - Ported.
- [39820ee33](https://github.com/has207/xenia-edge/commit/39820ee33) [GPU/Metal] Invalidate the 3D-as-2D wrapper on base texture reload
- [9ae65c906](https://github.com/has207/xenia-edge/commit/9ae65c906) [GPU/Metal] Invalidate the 3D-as-2D wrapper on base texture reload
  - Adapted: edge drops the wrapper. Here it reloads in place, so D3D12 descriptors that point at it stay valid.

**Tests**

- `texture_host_extent_test.cpp` (new), `[gpu][texture_cache][resolution_scale]`: the host size is scaled only for scaled resolves, and sweeps (scales 1 to 7) show a copy is never empty and never leaves the footprint or the host mip, block-compressed boxes included.
- `texture_cache_test.cpp`: the host size through the test cache, and an untracked texture (like the wrapper) that reloads once through its own watch after a CPU write.

**Not verified**

- No GPU run and no validation layer run. The barrier, copies and wrapper are backend code that unit tests do not reach.
- The write-after-write hazard and the device lost come from edge reports. They were not reproduced here.
- No Mac or Linux build.

**Still open**

- The wrapper reloads only from the texture request loop, not from the descriptor-time creation paths, where a compute load would break the graphics state. OK?

**Test on Mac and Linux**

- `unit_tests "[resolution_scale]"` and `"[texture_cache]"` on both.
- The Vulkan half runs on Linux and on the Mac through MoltenVK. The D3D12 commits are Windows only.
- No setting: compare against the base. With a resolution scale of 2 or 3 and validation layers on, look for no copy-region errors, no device lost on 3D textures, and no stale 3D textures after the title rewrites them.

## resolution-scaled-mips

**What it does**

- With resolution scaling, a texture whose base was resolved at scale loaded every mip from scaled memory, even levels no resolve wrote. Those levels read stale or empty memory.
- With `gpu.xenos.resolution_scale_mips` on, levels the title resolved into still load from scaled memory. Every other level is made from the level above it: a blit on Vulkan, a new box filter compute shader on D3D12. This is decided per level.
- A texture that is also fetched signed through a shared view loads its mips instead, because generated mips are made in the unsigned view.
- Scaled resolves never write the GPU copy of guest memory, so it is stale after a readback. With `gpu.xenos.readback_resolve_mirror` on, the readback also copies the scaled-down result there and records it. A CPU write into part of it then unmarks all of it, so textures reload the 1x copy with the write.
- Two review fixes: a resolved mip below a generated one now loads instead of being regenerated, and a mirrored record survives a smaller mirrored resolve over it.

**Setting**

- `gpu.xenos.resolution_scale_mips`, default false, no restart. It only acts with draw resolution scaling, and only on formats the host can blit (Vulkan) or store through typed UAVs (D3D12).
- `gpu.xenos.readback_resolve_mirror`, default false, no restart. It only acts with draw resolution scaling and `gpu.xenos.readback_resolve` not `none`.
- Off, textures are created and loaded exactly as before.

**Commits**

- [4b4e0cbe](https://github.com/Graine25/rexglue-sdk/commit/4b4e0cbe) feat(gpu): find the scaled mips no resolve wrote behind a setting
- [f6e0eb58](https://github.com/Graine25/rexglue-sdk/commit/f6e0eb58) feat(gpu): record vulkan image blits in the deferred command buffer
- [b3378759](https://github.com/Graine25/rexglue-sdk/commit/b3378759) feat(gpu): blit the vulkan scaled mips no resolve wrote from the base
- [2e78528c](https://github.com/Graine25/rexglue-sdk/commit/2e78528c) feat(gpu): add box filter mip generation shaders for d3d12
- [1e218112](https://github.com/Graine25/rexglue-sdk/commit/1e218112) feat(gpu): make the d3d12 scaled mips no resolve wrote from the base
- [c42fdd75](https://github.com/Graine25/rexglue-sdk/commit/c42fdd75) fix(gpu): unmark a whole mirrored scaled resolve when the cpu writes into it
- [a298492e](https://github.com/Graine25/rexglue-sdk/commit/a298492e) feat(gpu): mirror read back vulkan scaled resolves into shared memory
- [11bd5e0f](https://github.com/Graine25/rexglue-sdk/commit/11bd5e0f) feat(gpu): mirror read back d3d12 scaled resolves into shared memory
- [0baf4b90](https://github.com/Graine25/rexglue-sdk/commit/0baf4b90) fix(gpu): load resolved scaled mips below a generated one (review fix)
- [785738c8](https://github.com/Graine25/rexglue-sdk/commit/785738c8) fix(gpu): load scaled mips of a texture fetched signed through a shared view (review fix)
- [827e5794](https://github.com/Graine25/rexglue-sdk/commit/827e5794) fix(gpu): keep a mirrored resolve record when a mirrored resolve lands over it (review fix)

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [0b7abf024](https://github.com/has207/xenia-edge/commit/0b7abf024) [Vulkan] Add resolution scaling mips support
- [f9cefd913](https://github.com/has207/xenia-edge/commit/f9cefd913) [Vulkan] Add resolution scaling mips support
  - Ported: blit generation and the deferred blit, with format feature checks edge lacks.
- [052d5656c](https://github.com/has207/xenia-edge/commit/052d5656c) [GPU] Load guest-resolved mips from scaled resolve memory
- [f25003c0e](https://github.com/has207/xenia-edge/commit/f25003c0e) [GPU] Load guest-resolved mips from scaled resolve memory
  - Adapted: per level instead of all or nothing per texture.
- [4ffd5b5e8](https://github.com/has207/xenia-edge/commit/4ffd5b5e8) [D3D12] Add resolution scaling mips generation
- [e988868f0](https://github.com/has207/xenia-edge/commit/e988868f0) [D3D12] Fix mips generation issues
- [a345250e1](https://github.com/has207/xenia-edge/commit/a345250e1) [D3D12] Skip scaled-resolve mip UAV flag for non-UAV formats
  - Adapted: rewritten as a box filter that reuses the texture load root signature, with no sampler.
- [776dda2e3](https://github.com/has207/xenia-edge/commit/776dda2e3) [GPU] Unmark a whole scaled resolve when the CPU writes into it
  - Ported. The mirror callers follow edge's later mirror function, without its own downscale, since the readback here already downscales.

**Tests**

- `texture_host_extent_test.cpp`, `[gpu][texture_cache][resolution_scale]`: each generated level halves the one above, the per-level mask on real packed layouts, and level runs.
- `texture_cache_test.cpp`, same tags: generation only when set, resolved mips below a generated one, the reload on a first signed fetch, mirrored records, and both settings off by default.

**Not verified**

- No GPU run. The D3D12 shaders were compiled but never executed.
- Generated mips replace mip data the title wrote with the CPU under a scaled base.
- Odd sizes drop the last row or column, and a Vulkan linear blit and the D3D12 box filter differ slightly there.
- In delayed readback modes the mirror and the guest copy can disagree until the next resolve.
- No Mac or Linux build.

**Still open**

- Generate the unresolved mips (edge's choice) or upscale the 1x data? Generation discards CPU-written mip data.
- The mirror edits the readback path of both backend command processors. OK, or should it be a cache hook?
- One setting or two? They are separate because the mirror changes CPU write behavior even without mips.

**Test on Mac and Linux**

- `unit_tests "[resolution_scale]"` and `"[texture_cache]"` on both.
- Vulkan blits run on Linux and the Mac. On MoltenVK, formats without blit support keep the old path silently.
- Run at resolution scale 2x2 with something that resolves level 0 and samples mips. Setting off: mips may look stale or garbled. On: mips look like a smaller copy of the base.
- Mirror: `gpu.xenos.readback_resolve` `fast` plus the mirror on. Look for no stale textures after the CPU writes into a resolved area.

## compute-blit-upload

**What it does**

- Vulkan only. Loaded texture data goes into the image with a buffer-to-image copy. Edge reports that copy as slow on some drivers (NVIDIA) for large uploads, which mostly matters with resolution scaling.
- With the setting on, a compute shader writes the data into a staging image, then one image copy moves it into the texture.
- The staging image grows and never shrinks, up to 256 MiB per block size.
- 3D textures, depth textures and mips that are not whole compressed blocks keep the buffer copy. Any failure falls back to the old path.
- Adds an image copy to the deferred command buffer, a transient storage buffer plus storage image set, deferred image destruction, and three SPIR-V shaders (32, 64 and 128 bits per block).
- There is no D3D12 half. Per the edge lead, the D3D12 copy already runs at full speed.

**Setting**

`gpu.vulkan.compute_blit_upload`, default false, no restart. Off is the old code path exactly. The plan proposed `gpu.xenos.compute_blit_upload`. It sits in the Vulkan scope because only Vulkan reads it.

**Commits**

- [3a4cff59](https://github.com/Graine25/rexglue-sdk/commit/3a4cff59) feat(gpu): record vulkan image copies in the deferred command buffer
- [318ad582](https://github.com/Graine25/rexglue-sdk/commit/318ad582) feat(gpu): add a vulkan transient set of a storage buffer and a storage image
- [57fc7bf5](https://github.com/Graine25/rexglue-sdk/commit/57fc7bf5) feat(gpu): add the vulkan texture upload blit shaders
- [778f16d5](https://github.com/Graine25/rexglue-sdk/commit/778f16d5) feat(gpu): plan texture upload blits through a staging image
- [8e2e2e66](https://github.com/Graine25/rexglue-sdk/commit/8e2e2e66) feat(gpu): upload vulkan textures with a compute blit behind a setting
- [9c0cb123](https://github.com/Graine25/rexglue-sdk/commit/9c0cb123) docs(gpu): keep the original notice on the texture upload blit shaders and planner (review fix)

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [a766c62c7](https://github.com/has207/xenia-edge/commit/a766c62c7) [Vulkan] Replace the texture upload copy with a compute blit
  - Adapted: the plan and staging choices are shared, tested helpers. Pipelines are made only while the setting is on. A failed set layout is not fatal. The block index is bounded to 32 bits.
- [d5845a494](https://github.com/has207/xenia-edge/commit/d5845a494) [Vulkan] Keep the texture blit staging image in GENERAL
  - Ported.
- [c8f214e2a](https://github.com/has207/xenia-edge/commit/c8f214e2a) [Vulkan] Keep the barrier between two uploads to the same texture
  - Already on the branch through vk-texture-uploads. It guards both copy paths.

**Tests**

- `texture_upload_blit_test.cpp` (new), `[gpu][texture_cache][upload_blit]`: shader choice, level stacking, and a CPU copy of the shader and image copy that moves the same texels as the buffer copy (scales 1 to 3).
- Same file: refused levels, staging growth within the cap, and the setting off by default.

**Not verified**

- No GPU run and no validation layer run. With the setting on, the path is untested on hardware.
- The speedup is edge's claim. It was not measured.
- The 2D array layer stride is tested only for levels one slice deep.
- No Mac or Linux build.

**Still open**

- Is this wanted at all? It adds a compute pass, up to three staging images of up to 256 MiB, a set layout and three shaders, for a gain only with resolution scaling on some drivers.
- Setting name: `gpu.vulkan.compute_blit_upload` or `gpu.xenos.compute_blit_upload`?
- The SPIR-V headers were made with the old build steps, which need `spirv-remap`. That tool is not in current Vulkan SDKs. Is it still the intended recipe?

**Test on Mac and Linux**

- `unit_tests "[upload_blit]"` on both.
- Runs on Linux Vulkan and on the Mac through MoltenVK. On the Mac, check that `r32ui`, `rgba16ui` and `rgba32ui` support storage images. If not, the path falls back silently.
- On vs off: textures must look identical. With resolution scaling, compare upload time, and look for no validation errors.

## texture-layout-mips

**What it does**

Shared code, so both backends take every fix.

- A texture whose level 0 is already in the packed mip tail now reads its mips from the base address, as the XDK's D3D code does. Before, it had no mips or read the wrong place.
- Linear mip rows of 96-bit formats align to whole blocks.
- Tiled 3D address bounds are now exact, upper and lower.
- Array mips advance by layers aligned to 4, volume mips halve the depth, and the packed volume Z offset is fixed.
- A packed level 0 strides by its power-of-two height and depth.
- Volume resolves space slices by `RB_COPY_SURFACE_SLICE`.
- A review fix bounds tiled 3D levels by their stored height.
- New option: place the packed tail of 2x1 textures along X. The XDK library places it along Y, which is today's behavior. The edge lead says hardware tests place it along X.

**Setting**

`gpu.xenos.texture_packed_mip_2x1_along_x`, default false, requires restart. Off matches the XDK library and today's behavior. The other fixes have no setting: they are bug fixes backed by XDK library code.

**Commits**

- [d123d284](https://github.com/Graine25/rexglue-sdk/commit/d123d284) fix(gpu): read the mips of a packed level 0 from the base address
- [4a114789](https://github.com/Graine25/rexglue-sdk/commit/4a114789) fix(gpu): align linear mip rows to whole 96 bpp blocks
- [0a3079e0](https://github.com/Graine25/rexglue-sdk/commit/0a3079e0) fix(gpu): find the exact tiled 3d address bounds
- [fcb957aa](https://github.com/Graine25/rexglue-sdk/commit/fcb957aa) fix(gpu): lay out array and volume mips with aligned layers and halved depth
- [59017c49](https://github.com/Graine25/rexglue-sdk/commit/59017c49) fix(gpu): stride a packed level 0 by its power of two height and depth
- [f77e3ac4](https://github.com/Graine25/rexglue-sdk/commit/f77e3ac4) fix(gpu): space volume resolve slices by RB_COPY_SURFACE_SLICE
- [0fa1e296](https://github.com/Graine25/rexglue-sdk/commit/0fa1e296) feat(gpu): place 2x1 packed mip tails along x behind a setting
- [398c4dd0](https://github.com/Graine25/rexglue-sdk/commit/398c4dd0) fix(gpu): bound tiled 3d levels by their stored height (review fix)
- [94db6710](https://github.com/Graine25/rexglue-sdk/commit/94db6710) test(gpu): restore the 2x1 packed mip placement when a test leaves early (review fix)

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [ace153cb8](https://github.com/has207/xenia-edge/commit/ace153cb8) [GPU] Use the base address for level 0 packed mip tails
- [344fca758](https://github.com/has207/xenia-edge/commit/344fca758) [GPU] Fix packed mip tail addressing and 2x1 offsets
  - Addressing ported. The 2x1 half went behind the setting, because the XDK library disagrees. Its backend comment edits were not needed.
- [19da17403](https://github.com/has207/xenia-edge/commit/19da17403) [GPU] Fix linear 96bpp mip row pitch
- [c9c8e483b](https://github.com/has207/xenia-edge/commit/c9c8e483b) [GPU] Fix tiled 3D address bounds
- [c332733af](https://github.com/has207/xenia-edge/commit/c332733af) [GPU] Find exact tiled 3D upper bounds
- [bc6b7a020](https://github.com/has207/xenia-edge/commit/bc6b7a020) [GPU] Fix array and volume mip layout
- [81e3deaee](https://github.com/has207/xenia-edge/commit/81e3deaee) [GPU] Use rounded dimensions for packed base slice strides
- [d8731edc9](https://github.com/has207/xenia-edge/commit/d8731edc9) [GPU] RB_COPY_SURFACE_SLICE for volume resolve slice spacing
  - Ported, each checked against the XDK headers and the XDK D3D library code.

**Tests**

- `texture_layout_test.cpp`, `[gpu][texture]`: 16 new cases, including tiled 3D offsets against a transcription of the XDK function, exhaustive bounds checks, and the 2x1 switch.
- `draw_state_test.cpp`, `[gpu][draw_state]`: the slice height. `texture_cache_test.cpp`, `[gpu][texture_cache][settings]`: the setting.

**Not verified**

- No capture of volume, array or packed textures.
- The XDK shows how D3D lays out memory, not how the GPU fetches it. The 2x1 case is the one place a lead says they differ.
- Past the pitch, the exact 3D upper bound scans every row, which can cost time for such textures.
- No Mac or Linux build.

**Still open**

- 2x1 tails: keep the setting, drop it, or flip the default if someone can test on a console?
- Should a one-layer stacked texture use a 4-layer mip stride, as the XDK does? That needs the stacked bit in the texture key.
- Is a process-wide flag OK for the 2x1 option, or should it be a parameter?

**Test on Mac and Linux**

- `unit_tests "[texture]"`, `"[draw_state]"` and `"[texture_cache]"` on both. This is shared code, so it runs the same everywhere.
- In a run, look at volume, array and small packed textures. With the setting on, only the small mips of 2x1 textures change.

## vk-8bit-alias-formats

**What it does**

- `k_8_B` and `k_8_8_8_8_A` had no host format on Vulkan or D3D12, so textures in them could not be created. `k_8_A` already worked.
- They now copy the rows of `k_8` and `k_8_8_8_8`.
- Texture keys of all three aliases (`k_8_A` too) use the aliased format, so an alias fetch shares the texture of the base format at the same address instead of loading a second copy.
- Resolves to an alias record the base format. The resolve and memexport warnings for these formats are gone; the memexport translators already treated the aliases as their base formats. The resolve output is unchanged with the current resolve shaders, checked by disassembly.
- The host format tables moved into headers so they can be tested.

**Setting**

None: it is a bug fix at default settings. The output equals the base format's.

**Commits**

- [cd720239](https://github.com/Graine25/rexglue-sdk/commit/cd720239) fix(gpu): give the vulkan 8-bit alias texture formats host formats
- [988b552e](https://github.com/Graine25/rexglue-sdk/commit/988b552e) fix(gpu): give the d3d12 8-bit alias texture formats host formats
- [4b6aaf86](https://github.com/Graine25/rexglue-sdk/commit/4b6aaf86) fix(gpu): key 8-bit alias textures by the format they alias
- [32dec749](https://github.com/Graine25/rexglue-sdk/commit/32dec749) fix(gpu): resolve and memexport 8-bit alias formats as the formats they alias
- [b42d46a4](https://github.com/Graine25/rexglue-sdk/commit/b42d46a4) refactor(gpu): move the vulkan host texture format table into a header
- [afeaf6de](https://github.com/Graine25/rexglue-sdk/commit/afeaf6de) refactor(gpu): move the d3d12 host texture format table into a header
- [b9e7d4b7](https://github.com/Graine25/rexglue-sdk/commit/b9e7d4b7) test(gpu): check the 8-bit alias rows of the host texture format tables

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [832265867](https://github.com/has207/xenia-edge/commit/832265867) [GPU] Answer the 8 bit format alias questions
  - Ported: table rows, base format mapping, resolve canonicalization and the removed warnings. Its message says hardware tests matched the base formats. That was not reproduced here.

**Tests**

- `texture_info_test.cpp`, `[gpu][texture_format]`: only these three formats map, sizes are kept.
- `texture_cache_test.cpp` and `draw_state_test.cpp`, `[texture_format]`: aliases share the base texture, and resolve to the base format.
- `texture_host_formats_test.cpp` (new): alias rows equal base rows, `[gpu][texture_format][vulkan]` everywhere and `[d3d12]` on Windows.

**Not verified**

- No GPU run. The equivalence rests on the edge hardware claim and the XDK bit widths.
- Swapped 8-bit resolves differ between our shaders and edge's newer one. That is outside this item, which neither fixes nor worsens it.
- No Mac or Linux build.

**Still open**

- OK to make `TextureCache::LoadShaderIndex` public so the tables can live in headers?
- Accept the edge hardware claim, or put the resolve and memexport canonicalization behind a setting until a console check?

**Test on Mac and Linux**

- `unit_tests "[texture_format]"` on both. The D3D12 table cases are Windows only.
- In a run, textures in these formats now appear on Vulkan instead of failing to create.

## resolve-downscale-layout

**What it does**

- With resolution scaling and `gpu.xenos.readback_resolve` on, the readback scales each resolve down before copying it to guest memory.
- The downscale shaders assumed a flat layout, with each texel's samples next to each other. Scaled resolves do not write that, so the CPU readback was garbled at any scale above 1.
- The first two commits ported edge's fix, which reads edge's group-packed layout.
- The review of the merged branch found that rexglue's scaled resolves and loads use another layout: each guest run of pixels along X becomes scale_x × scale_y host runs, column-major. [6fd949fc](https://github.com/Graine25/rexglue-sdk/commit/6fd949fc) and [fdbfe0bd](https://github.com/Graine25/rexglue-sdk/commit/fdbfe0bd) switch both shaders and the C++ helper to it. This was checked against the decompiled prebuilt scaled loads and resolves.
- A review fix also starts the D3D12 source view at the written range, not at the resolve base.
- Both shader headers were regenerated. The recipe is at the top of each shader source.

**Setting**

None: it is a bug fix in a path that is already opt-in (`readback_resolve` with resolution scaling).

**Commits**

- [0c8d61db](https://github.com/Graine25/rexglue-sdk/commit/0c8d61db) fix(gpu): read the group-packed scaled layout in the vulkan resolve downscale
- [72f127a1](https://github.com/Graine25/rexglue-sdk/commit/72f127a1) fix(gpu): read the group-packed scaled layout in the d3d12 resolve downscale
- [9aaca4bc](https://github.com/Graine25/rexglue-sdk/commit/9aaca4bc) fix(gpu): start the d3d12 resolve downscale source at the written range (review fix)
- [6fd949fc](https://github.com/Graine25/rexglue-sdk/commit/6fd949fc) fix(gpu): read the column-major scaled runs the scaled resolves write in the vulkan resolve downscale (merged-branch review fix)
- [fdbfe0bd](https://github.com/Graine25/rexglue-sdk/commit/fdbfe0bd) fix(gpu): read the column-major scaled runs the scaled resolves write in the d3d12 resolve downscale (merged-branch review fix)

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [c02060f22](https://github.com/has207/xenia-edge/commit/c02060f22) [GPU] Fix garbled readback resolve downscale
  - Ported at first, then replaced. Its group-packed addressing is not what rexglue's resolves write, so the branch tip reads the column-major layout instead. Its 128-thread restructure was not ported. The 32×32 shared-memory form stays.

**Tests**

- `resolve_downscale_test.cpp`, `[gpu][texture][resolve]`: every kept sample is read where the scaled resolve wrote it, against an independent reference of the scaled loads (8 to 64 bpp) and the direct resolve placement (16 bpp and up).
- Same file: each tile's scaled bytes are covered exactly once.

**Not verified**

- No capture with resolution scaling and readback on, on either backend.
- The layout comes from decompiling the prebuilt shaders, not from a run.
- A readback that is not a whole number of tiles still leaves its tail unwritten, as before.
- No Mac or Linux build.

**Still open**

- How should the prebuilt shader headers be regenerated? The recipes are at the top of each source. Should they become a script under `tools/`, and is `spirv-remap` still wanted?
- OK to keep the 32×32 shared-memory thread layout instead of edge's 128-thread form?

**Test on Mac and Linux**

- `unit_tests "[resolve]"` on both.
- Vulkan runs on Linux and on the Mac through MoltenVK. The D3D12 commits are Windows only.
- Run at resolution scale 2x2 with `gpu.xenos.readback_resolve` `fast`. Before: CPU-read resolves look scrambled. After: they match a 1x run.

## resolve-emitter-hoist

**What it does**

- Moves the SPIR-V EDRAM dump shader emitter out of the Vulkan render target cache into `pipeline/render_target/edram_dump_shader.{h,cpp}`. It can then be unit tested and reused by direct resolve.
- The dump key, pitches and offsets are now shared with D3D12, which drops its copies.
- The backend still makes its format choices and passes them in as options. The emitter body is a text move.
- Two hardenings that change nothing for today's callers: an invalid format gives an empty module, and an integer source view applies only to the 16 and 32-bit float formats.
- A one-off check passed every realistic emitted module through `spirv-val`.

**Setting**

None: it is a refactor with no guest-visible change.

**Commits**

- [f751f828](https://github.com/Graine25/rexglue-sdk/commit/f751f828) refactor(gpu): move the edram dump shader emitter out of the vulkan render target cache
- [4538ae7f](https://github.com/Graine25/rexglue-sdk/commit/4538ae7f) refactor(gpu): share the edram dump key, pitches and offsets with the d3d12 render target cache

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [97ed99bbb](https://github.com/has207/xenia-edge/commit/97ed99bbb) [GPU] Hoist the EDRAM dump shader emitter out of the Vulkan backend
  - Ported in shape. Its SPIR-V version option and Metal stage were not ported: rexglue has no Metal path.
- [74db632ab](https://github.com/has207/xenia-edge/commit/74db632ab) [GPU] draw_resolution_scale_threshold for host render targets
  - Reference only, not a prerequisite. It adds per-surface scale key bits that rexglue does not have.

**Tests**

- `edram_dump_shader_test.cpp` (new), `[gpu][edram_dump]`, 10 cases: entry point and group size, bindings, push constant offsets, tile constants per scale, and that each option changes only the keys it applies to.

**Not verified**

- No GPU run. Vulkan pipeline creation from the moved module was not exercised.
- No word-for-word comparison with the old emitter, which needs a device. That the output is the same rests on reading the diff.
- No Mac or Linux build.

**Still open**

- The plan said this should land with its first user. It is on the same branch as direct resolve. OK to ship them in one PR?

**Test on Mac and Linux**

- `unit_tests "[edram_dump]"` on both.
- No setting. Every resolve from host render targets uses the dump shader, so any Vulkan run with resolves on Linux or the Mac exercises it. Output should match the base.

## vk-host-rt-direct-resolve

**What it does**

- With host render targets, a resolve dumps the render targets into an EDRAM buffer, then a copy shader writes the guest texture. Direct resolve writes the guest texture into shared memory straight from the render targets, in one pass.
- It is taken only when host render targets are in use, the copy is one of the four bitwise fast copies (32 or 64 bpp), there is no scaling (see resolve-scaled-layout), and every source tile is owned by render targets with a matching sample layout. Anything else uses the old path, as does any failure.
- Vulkan uses a variant of the SPIR-V dump shader. D3D12 uses a hand-built DXBC variant, and its DXBC dump emitter moved next to the SPIR-V one.
- The stub is gone. No command processor change and no new counters.
- Checked on D3D12 WARP with a temporary test program: the DXBC and SPIR-V (through spirv-cross) outputs are bit-identical, and equal to dump plus copy in every case but 4x MSAA depth.
- 4x depth: the existing fast copy differs from the render target samples in pixel columns 20 to 23 of each tile. Direct resolve matches the samples. So with direct resolve on, 4x depth resolves change in those columns.
- A fix from the merged-branch review keeps the depth sample locations when the Vulkan direct resolve reads its render targets.

**Setting**

`gpu.xenos.direct_host_resolve`, default false (from direct-resolve-stub-off), no restart. Off keeps the dump plus copy.

**Commits**

- [9f0b868b](https://github.com/Graine25/rexglue-sdk/commit/9f0b868b) feat(gpu): resolve from vulkan host render targets straight into shared memory
- [bf8861f5](https://github.com/Graine25/rexglue-sdk/commit/bf8861f5) test(gpu): cover direct resolve eligibility, thread placement and addressing
- [ec7502c2](https://github.com/Graine25/rexglue-sdk/commit/ec7502c2) feat(gpu): resolve from d3d12 host render targets straight into shared memory
- [427ce1bb](https://github.com/Graine25/rexglue-sdk/commit/427ce1bb) refactor(gpu): move the dxbc edram dump shader emitter out of the d3d12 render target cache
- [24ef1819](https://github.com/Graine25/rexglue-sdk/commit/24ef1819) test(gpu): check the dxbc edram dump and direct resolve shader containers
- [857639bb](https://github.com/Graine25/rexglue-sdk/commit/857639bb) fix(gpu): keep the depth sample locations when a vulkan direct resolve reads its render targets (merged-branch review fix)

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [aa2efeafa](https://github.com/has207/xenia-edge/commit/aa2efeafa) [GPU/Vulkan] Resolve host render targets directly into shared memory
- [e1ba79529](https://github.com/has207/xenia-edge/commit/e1ba79529) [Vulkan/Metal] Resolve host render targets directly into shared memory
  - Ported in shape: eligibility, the dump variant, the push constant layout and the fallback.
- [b591ea3ff](https://github.com/has207/xenia-edge/commit/b591ea3ff) [D3D12] Resolve host render targets straight into shared memory
  - Reference only. Edge runs its SPIR-V through Mesa on D3D12. Here the DXBC is hand-built.

**Tests**

- `direct_resolve_test.cpp` (new), `[gpu][direct_resolve]`, plus `render_target_cache_test.cpp` and `edram_dump_shader_test.cpp`: eligibility per reason, destination offsets against the tiled address functions, every pixel written once from the sample the copy reads, swaps, and the SPIR-V modules.
- `edram_dump_shader_dxbc_test.cpp` (new, Windows only), `[gpu][edram_dump][dxbc]`: container checksum, group size, store and load counts.

**Not verified**

- No GPU run on either backend. The backend recording (Vulkan sets and barriers, D3D12 descriptors, shared memory range marking) was not exercised.
- The SPIR-V never ran on a Vulkan driver, only through spirv-cross on WARP.
- Speed against dump plus copy was not measured.
- No Mac or Linux build.

**Still open**

- 4x depth: keep the change, or leave 4x depth out of direct resolve until the fast copy is fixed?
- OK for the DXBC dump emitter to sit in `pipeline/render_target/` next to the SPIR-V one?
- No command processor edit was needed. Is that the expected shape?
- Should `gpu.xenos.direct_host_resolve` default to on once it has run on hardware?

**Test on Mac and Linux**

- `unit_tests "[direct_resolve]"` and `"[edram_dump]"` on both. The `[dxbc]` cases are Windows only.
- Linux Vulkan, and the Mac through MoltenVK (host render targets only), with validation layers on.
- Setting on vs off: resolved textures should look the same, except 4x MSAA depth in those columns. Look for no validation errors on the shared memory writes.

## resolve-scaled-layout

**What it does**

- Direct resolve now also works with draw resolution scaling.
- It writes the scaled layout that rexglue's prebuilt scaled copies write and its scaled loads read: each guest 16-byte block becomes scale_x × scale_y host blocks, column-major.
- The half pixel offset fill works as in the scaled copy.
- Odd scales make the tile height not a power of two. The shaders divide there.
- Both backends commit the scaled range, bind the scaled buffer and mark the write.
- Checked on D3D12 WARP over 90 cases: SPIR-V and DXBC are bit-identical, and equal to dump plus scaled copy except three 4x depth cases at odd scale_x, the same caveat as in vk-host-rt-direct-resolve.

**Setting**

`gpu.xenos.direct_host_resolve_scaled`, new, default false, no restart. It only matters with `gpu.xenos.direct_host_resolve` on and a resolution scale above 1. Off keeps scaled resolves on the dump plus scaled copy. The plan proposed the name `resolve_scaled_layout`.

**Commits**

- [4f6d0002](https://github.com/Graine25/rexglue-sdk/commit/4f6d0002) feat(gpu): build the direct resolve shaders for the resolution-scaled layout
- [32063842](https://github.com/Graine25/rexglue-sdk/commit/32063842) feat(gpu): resolve vulkan host render targets straight into scaled resolve memory
- [7c50a0d8](https://github.com/Graine25/rexglue-sdk/commit/7c50a0d8) feat(gpu): resolve d3d12 host render targets straight into scaled resolve memory
- [f38e8f33](https://github.com/Graine25/rexglue-sdk/commit/f38e8f33) test(gpu): cover direct resolve placement in the resolution-scaled layout

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [2d0f19746](https://github.com/has207/xenia-edge/commit/2d0f19746) [GPU] Resolve directly into the resolution-scaled destination layout
  - Adapted: the fill handling was ported. Its group-packed address math was not, because rexglue's scaled loads read the column-major block layout.
- [4eb111560](https://github.com/has207/xenia-edge/commit/4eb111560) [GPU] Place direct resolve runs with division on both axes
  - Ported.

**Tests**

- `direct_resolve_test.cpp`, `[gpu][direct_resolve][resolution_scale]`, 6 cases: classification, placement over 9 scales, two 16-byte stores per run, the fill band, and tile and group counts.
- The SPIR-V and DXBC (Windows only) shader tests now cover the scaled modules. `render_target_cache_test.cpp` covers the setting.

**Not verified**

- No GPU run on either backend. The scaled range commit, views and barriers were not exercised.
- Scales above 4x4 were checked only by CPU tests, not on WARP.
- Speed was not measured.
- No Mac or Linux build.

**Still open**

- Is the column-major block layout the one wanted going forward?
- OK with the name `gpu.xenos.direct_host_resolve_scaled`?
- 4x depth at odd scale_x: same question as vk-host-rt-direct-resolve.
- The item asked whether the readback downscale reads this layout. The merged-branch review answered it: the downscale now does (see resolve-downscale-layout).

**Test on Mac and Linux**

- `unit_tests "[direct_resolve]"` on both.
- Linux Vulkan and the Mac through MoltenVK, at 2x2 and 3x3 (odd scales take the division path), with `gpu.xenos.direct_host_resolve` on.
- Scaled setting on vs off: scaled resolves should look the same. Look for no validation errors.

## gamma-transfer-midpoint

**What it does**

- With `gpu.xenos.gamma_render_target_as_unorm16` (default true), gamma render targets are stored as linear UNORM16.
- Raw gamma bytes going into that storage (ownership transfers, 8888 to gamma copies, resolve clears) were decoded to the exact linear value. For 64 of the 256 bytes that value sits on the edge of its range, UNORM16 rounds it below, and the next encode writes the byte minus 1.
- They now decode to the exact value plus 1/8 of a 10-bit step, so every byte survives. White stays exactly 1.0.
- Changed in the Vulkan transfer shader, a new D3D12 DXBC helper, and the CPU clear.
- The encoders still truncate, as the guest does. Texture fetch and the ROV and FSI paths are unchanged.
- This differs from the plan, which said to port edge's range midpoint. The midpoint moves values up to 3.5 steps away from the hardware decode and makes white 1020/1023. Switching to it means changing three constants.

**Setting**

None: it is a bug fix at default settings.

**Commits**

- [15211219](https://github.com/Graine25/rexglue-sdk/commit/15211219) fix(gpu): keep every gamma byte through vulkan unorm16 transfers and clears
- [874e1d81](https://github.com/Graine25/rexglue-sdk/commit/874e1d81) test(gpu): cover gamma bytes through linear unorm16 storage
- [eb986ee5](https://github.com/Graine25/rexglue-sdk/commit/eb986ee5) fix(gpu): keep every gamma byte through d3d12 unorm16 transfers and clears
- [841768b6](https://github.com/Graine25/rexglue-sdk/commit/841768b6) test(gpu): run the dxbc gamma byte decode against the cpu reference

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [8f55b4abf](https://github.com/has207/xenia-edge/commit/8f55b4abf) [GPU] Store Vulkan gamma RTs as linear UNORM16
  - Adapted: the decode sites and the clear path came from it. The value is the exact decode plus 1/8 step, not the midpoint. Its SPIR-V builder helper was not ported.

**Tests**

- `pwl_gamma_test.cpp` (new), `[gpu][gamma]`: every byte round trips, also through UNORM16 off by up to 4 codes, and the old decode loses exactly 64 bytes.
- `dxbc_pwl_gamma_test.cpp` (new, Windows only), `[gpu][gamma][dxbc]`: a small DXBC evaluator runs the emitted helper for all 256 bytes. It matches the CPU bit for bit.

**Not verified**

- No GPU run. No driver was shown to keep its UNORM16 error within the 8-code margin.
- No hardware gamma capture, so the choice against the midpoint is not checked on hardware.
- The SPIR-V half is checked only by compiling.
- No Mac or Linux build.

**Still open**

- Decode value: exact plus 1/8 step (as built), or edge's midpoint?
- Gamma clears now store a value up to 1/8 step above the exact decode. OK for clears that are later blended?

**Test on Mac and Linux**

- `unit_tests "[gamma]"` on both. The `[dxbc]` case is Windows only.
- Vulkan on Linux and the Mac. No setting: compare against the base. Look for gamma render targets that no longer get one step darker each time they are transferred or reinterpreted.

## gamma-resolve

**What it does**

- The full resolve shaders treated `8_8_8_8_GAMMA` samples as plain bytes. MSAA averaging, exponent bias and format conversion all ran on gamma-encoded values. A black and white 2-sample edge resolves to 128. Averaged in linear it is 191.
- With the setting on, each sample's RGB becomes its 10-bit linear code, exactly. The codes are averaged and the exponent bias applied. Unsigned 8888 destinations are encoded back to gamma. Other destinations get linear values. Alpha is unchanged.
- Single-sample copies to unsigned 8888 without bias keep the fast copy, since decode then encode is the identity. A single-sample copy to signed 8888 now takes the full shader.
- All 10 full resolve shaders were rebuilt on both backends. With the setting off they compute exactly what they did before, checked bit for bit on WARP. They grew: the 32 bpp SPIR-V went from about 55 KB to 100 KB.
- The resolve shader sources are not in the repo. The D3D12 headers rebuild byte for byte from Xenia commit [04d5c40d0](https://github.com/has207/xenia-edge/commit/04d5c40d0). The Vulkan headers need that plus the 16-bit EDRAM unpack edits an earlier SDK fix made. The build scripts are kept outside the repo.

**Setting**

`gpu.xenos.resolve_pwl_gamma_decode`, new, default false, no restart. Off keeps today's shaders' behavior and shader choice.

**Commits**

- [9c095601](https://github.com/Graine25/rexglue-sdk/commit/9c095601) feat(gpu): add integer conversions between pwl gamma bytes and linear codes
- [f3d84315](https://github.com/Graine25/rexglue-sdk/commit/f3d84315) feat(gpu): add resolve_pwl_gamma_decode to average gamma resolves in linear
- [a2ffd9ac](https://github.com/Graine25/rexglue-sdk/commit/a2ffd9ac) feat(gpu): decode gamma samples to linear in the vulkan full resolve shaders
- [3d3c9923](https://github.com/Graine25/rexglue-sdk/commit/3d3c9923) feat(gpu): decode gamma samples to linear in the d3d12 full resolve shaders
- [7a2cc4ce](https://github.com/Graine25/rexglue-sdk/commit/7a2cc4ce) test(gpu): cover gamma resolve decoding, averaging and copy shader choice

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages. The plan listed none; these were read as leads.

- [d11950528](https://github.com/has207/xenia-edge/commit/d11950528) [GPU] Texture integer scaling fetches; 8_8_8_8_GAMMA resolve
  - Adapted: decode before averaging, re-encode for unsigned 8888, and the flag plumbing, ported in shape. Its fetch scaling changes were not ported.
- [2ddc5ef73](https://github.com/has207/xenia-edge/commit/2ddc5ef73) [GPU] 8_8_8_8_GAMMA resolve update; fix unsigned-biased fetch scaling
  - Not followed: it drops the re-encode, which the XDK gamma documentation argues against.
- [534aeb64e](https://github.com/has207/xenia-edge/commit/534aeb64e) [GPU] Gamma resolve quantizing after averaging
  - Partly ported: integer codes, averaging, alpha and exponent bias. Its requantization of linear destinations was not.

**Tests**

- `gamma_resolve_test.cpp` (new), `[gpu][gamma][resolve]`, 10 cases: integer decode and encode against the float curve for every value, averaging, exponent bias, destination formats, and the setting.
- Same file: which copy shader is chosen, and that only full copies get the decode flag.

**Not verified**

- No GPU run and no hardware gamma capture. The approach (decode, average, truncate, re-encode for unsigned 8888) rests on the XDK documentation. The hardware's averaging precision and rounding are assumptions.
- The SPIR-V ran only through spirv-cross on WARP, and the scaled variants only at scale 1.
- 16 bpp destinations were checked only for SPIR-V and DXBC parity.
- The cost of the larger shaders was not measured.
- No Mac or Linux build.

**Still open**

- Is "unsigned `8_8_8_8`, `8_8_8_8_A` and `8_8_8_8_AS_16_16_16_16` re-encode, the rest linear" the right list?
- Linear destinations: the exact averaged code (as built), or edge's requantization?
- Exponent bias before the re-encode (as built), or after, as edge does?
- Agree with not following edge's removal of the re-encode?
- Keep the default off until a hardware capture confirms it?
- Should the resolve shader sources and a build script go into the repo? Was it intended that the D3D12 headers never got the 16-bit EDRAM unpack fix?

**Test on Mac and Linux**

- `unit_tests "[gamma]"` on both.
- Vulkan on Linux and the Mac. Look at MSAA resolves of gamma render targets. On: edges are lighter and smoother. Off: the same as the base.
- The shaders are larger, so also check that MoltenVK compiles them and how long pipeline creation takes.

## d3d12-srv-key-scaled

**What it does**

- D3D12 decided whether to rewrite texture descriptors by comparing only the guest key, swizzle and signs.
- A scaled resolve over a bound texture, or a CPU write that undoes it, swaps the host texture under the same key. Within one submission the next draw then sampled the old texture, while the constants described the new one.
- The binding key now includes which textures are bound. A review fix uses a texture id that is never reused, not a pointer, because a texture can be evicted and recreated at the same address mid-frame.
- The helper sits in the shared texture cache. Vulkan was not affected: it looks up the views on every descriptor update.

**Setting**

None: it is a bug fix at default settings.

**Commits**

- [35f18169](https://github.com/Graine25/rexglue-sdk/commit/35f18169) fix(gpu): include the bound textures in active texture binding keys
- [8e7c28c3](https://github.com/Graine25/rexglue-sdk/commit/8e7c28c3) test(gpu): cover binding keys across a scaled resolve toggle
- [2aa959f6](https://github.com/Graine25/rexglue-sdk/commit/2aa959f6) fix(gpu): rewrite d3d12 texture descriptors when a scaled resolve switches the texture
- [89dcbb73](https://github.com/Graine25/rexglue-sdk/commit/89dcbb73) fix(gpu): key active texture bindings by texture uids that are never reused (review fix)

**Xenia edge origin**

New here, no edge commit. Edge still compares the same three fields.

**Tests**

- `texture_cache_test.cpp`, `[gpu][texture_cache][resolution_scale]`: the key goes stale when a scaled resolve swaps the texture, and current again after a CPU write swaps it back.
- Same file, `[gpu][texture_cache]`: the key goes stale when its texture is destroyed and recreated.

**Not verified**

- No D3D12 run at a resolution scale. The descriptor refresh runs in the D3D12 command processor, which unit tests do not reach.
- The cost of the extra compares per draw was not measured.

**Still open**

- Nothing required. Optional: keep the helper in the shared cache, or make it D3D12-only (its test would then go).

**Test on Mac and Linux**

- The fix is D3D12 only, so there is nothing to run on the Mac or Linux beyond `unit_tests "[texture_cache]"`, which builds everywhere.
- On Windows: D3D12 at resolution scale 2 with a render target texture that is CPU-written, then resolved, in one submission.

## Merge notes

- The merge [2305cb27](https://github.com/Graine25/rexglue-sdk/commit/2305cb27) conflicted only in `cvars.md`, `xenos_settings.h` and the tests `CMakeLists.txt`. Both sides were kept.
- Merging the shaders track lost the `kRequiresRestart` of `texture_packed_mip_2x1_along_x`. It was put back in that merge.
- The track's commits kept their hashes when the branch messages were cleaned up. Only the merge commit got a new hash.
- Two fixes from the merged-branch review belong to this track: the downscale layout ([6fd949fc](https://github.com/Graine25/rexglue-sdk/commit/6fd949fc), [fdbfe0bd](https://github.com/Graine25/rexglue-sdk/commit/fdbfe0bd)) and the Vulkan direct resolve sample locations ([857639bb](https://github.com/Graine25/rexglue-sdk/commit/857639bb)).
