# Command processor and async pipelines

This track has 12 items. Five are small command processor and register fixes, one is a kernel fix for physical memory commits, and six make async shader translation and pipeline creation safer and more parallel on Vulkan and D3D12. It is 37 commits on `phase3/all`, merged as [ae7d94a1](https://github.com/Graine25/rexglue-sdk/commit/ae7d94a1) chore(gpu): merge the cp-async track. Whole-branch diff: [phase2/complete...phase3/all](https://github.com/Graine25/rexglue-sdk/compare/phase2/complete...phase3/all).

| Item | What it fixes or adds | Setting (default) | Commits |
|---|---|---|---|
| cp-unhandled-packets | Two PM4 packets no longer drop the rest of the ring | None | 3 |
| counter-double-increment | Swaps can stop advancing the CP counter | `gpu.xenos.cp_counter_vblank_only` (false) | 1 |
| v-counter | D1MODE_V_COUNTER can run through the frame | `gpu.xenos.v_counter_scanout` (false) | 3 |
| reset-defaults | Context registers can start at reset values | `gpu.xenos.register_reset_defaults` (false) | 2 |
| rb-hsio-register | RB_HSIO_INTERFACE_ALIGNER_VALUE reads its trained value | None | 2 |
| physical-pages-on-alloc | A physical commit invalidates GPU copies of new pages | None | 4 |
| d3d12-bindful-root-signature | Three D3D12 root signature races | None | 3 |
| vk-async-translation | Vulkan translates shaders on creation threads | `gpu.vulkan.async_shader_translation` (false) | 4 |
| async-bindings-ready | Shader bindings are ready before any translation returns | None | 3 |
| d3d12-parallel-translation | D3D12 translates shaders in parallel; submissions stop waiting | None | 5 |
| pipeline-storage-warmup | Stored pipelines are created in the background | `gpu.xenos.pipeline_storage_background_warmup` (false) | 4 |
| async-failed-state | A failed pipeline is not retried on every draw | None | 3 |

Every item was built and unit tested on Windows x64, with D3D12 and Vulkan compiled. None was run on a GPU, with XDK samples or with a game, and nothing was built on Mac or Linux. Claims about MoltenVK wait on the vulkaninfo check on the Mac.

## cp-unhandled-packets

**What it does**
- PM4_WAIT_IB_PFD_COMPLETE (0x5d) and PM4_EVENT_WRITE_CFL (0x59) fell to the unhandled branch. That branch fails the packet, and the caller then drops everything left in that ring or indirect buffer.
- WAIT_IB_PFD_COMPLETE is now skipped. Indirect buffers run in order inside the packet loop, so there is nothing to wait for.
- EVENT_WRITE_CFL now goes to the EVENT_WRITE_SHD handler. The XDK headers give it the same layout: initiator, use counter bit, endian-tagged address and data. It writes its fence the same way.
- Shared command processor code only. Both backends inherit it.

**Setting**
None: it is a bug fix at default settings.

**Commits**
- [2bce287c](https://github.com/Graine25/rexglue-sdk/commit/2bce287c) fix(gpu): skip WAIT_IB_PFD_COMPLETE instead of dropping the rest of the ring
- [8a4f9f41](https://github.com/Graine25/rexglue-sdk/commit/8a4f9f41) fix(gpu): handle EVENT_WRITE_CFL as a cache flush done fence write
- [ec6fc91b](https://github.com/Graine25/rexglue-sdk/commit/ec6fc91b) test(gpu): wait for the pm4 done marker with an acquire load (review fix: the test polled its done marker with a plain load)

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.
- [3e9d62ffc](https://github.com/has207/xenia-edge/commit/3e9d62ffc) [GPU] Handle PM4_WAIT_IB_PFD_COMPLETE. Ported.
- [28c265ed7](https://github.com/has207/xenia-edge/commit/28c265ed7) [GPU] Handle PM4_EVENT_WRITE_CFL as an EVENT_WRITE_SHD fence write. Ported. Its packet disassembler half has no rexglue counterpart.

**Tests**
- New `tests/unit/gpu/pm4_packet_test.cpp`, `[gpu][pm4]`, through the null command processor: WAIT_IB_PFD_COMPLETE followed by a marker that must land, and CFL fences in all four endian modes.
- The CFL test fails without the change.

**Not verified**
- No hardware trace, and nothing known to emit either packet was run.
- WAIT_IB_PFD_COMPLETE is not in the XDK headers. Its meaning comes from the existing opcode list, not from console evidence.
- The CFL use counter path is not asserted, because the counter moves with vblanks.

**Still open**
- Command processor edits need the maintainer's agreement. Both are new switch cases only.
- Should CFL also flush caches on the backends? Today it only latches the initiator, like EVENT_WRITE and SHD.
- About ten other opcodes still fall to the unhandled branch. Worth a follow-up item?

**Test on Mac and Linux**
- Shared code, so it runs everywhere: `unit_tests "[pm4]"`.
- No setting to compare.

## counter-double-increment

**What it does**
- Event writes with the use counter bit store the command processor counter.
- That counter moved twice: once on every vblank, and once on every swap packet.
- A new setting makes swaps leave it alone, so it counts vblanks only.
- The swap packet is an emulator packet, not a hardware one. But the XDK does not say what the hardware counter counts, so the fix is behind a setting.

**Setting**
`gpu.xenos.cp_counter_vblank_only`, default false (today's double count). No restart needed.

**Commits**
- [2b9a6851](https://github.com/Graine25/rexglue-sdk/commit/2b9a6851) fix(gpu): add a setting to stop swaps advancing the vblank counter

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.
- [39a65586c](https://github.com/has207/xenia-edge/commit/39a65586c) [GPU] Rework frame rate throttling and improve vblank timing. Adapted: only the removal of the swap increment was taken, behind a setting. Edge removes it outright. The throttling and vsync rework in the same commit was not ported.

**Tests**
- `tests/unit/gpu/pm4_packet_test.cpp`, `[gpu][pm4]`: 64 swaps between two counter reads. With the setting on, the counter moves less than 64. With it off, it moves at least 64.

**Not verified**
- What the hardware counter really counts. No hardware trace, and nothing that reads it back was run.
- The vblank-only test assumes the vsync thread keeps running. A host stall of about a second could make it flaky.

**Still open**
- Command processor edit: a one-line gate.
- Flip the default to true, as edge did, or drop the setting and make the fix plain?

**Test on Mac and Linux**
- Shared code: `unit_tests "[pm4]"` everywhere.
- With the setting on, a title that reads the counter should see it move once per vblank only.

## v-counter

**What it does**
- Every read of D1MODE_V_COUNTER returned the mode height, so a title always saw the first line of vblank. The counter never moved.
- With the new setting, the counter runs through the frame at the vblank rate in effect, blanking included. Line totals are the standard ones (525, 625, 750, 1125). The blank starts on the line past the last active one, so the value at the vblank is the same as today.
- A read that outruns the next vblank stays on the last active line until that vblank.
- The period is the vsync worker's interval, not the measured gap between vblanks, so a burst of late vblanks does not shrink the frame.
- Review fix: command processor register reads (WAIT_REG_MEM, COND_WRITE, REG_TO_MEM) now use the same counter when the setting is on. Before, a ring that waited on the line counter could stall.

**Setting**
`gpu.xenos.v_counter_scanout`, default false (the fixed first blank line, as today). No restart needed.

**Commits**
- [9d5f5e1a](https://github.com/Graine25/rexglue-sdk/commit/9d5f5e1a) feat(gpu): add display line counter helpers for the vblank timing
- [cba53088](https://github.com/Graine25/rexglue-sdk/commit/cba53088) fix(gpu): add a setting to run D1MODE_V_COUNTER through each frame
- [f18f1a93](https://github.com/Graine25/rexglue-sdk/commit/f18f1a93) fix(gpu): read D1MODE_V_COUNTER register waits from the scanout line counter (review fix)

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.
- [9d9377322](https://github.com/has207/xenia-edge/commit/9d9377322) [GPU] Synthesize D1MODE_V_COUNTER from measured vblank cadence. Adapted: behind a setting, uses the title's mode height instead of a fixed 720 lines, puts the blank after the active lines instead of line 0 at the vblank, and uses the scheduled interval instead of the measured one.

**Tests**
- `tests/unit/gpu/vblank_pacing_test.cpp`, `[gpu][vblank]`: line totals, the wrap at the frame end, and a counter that only moves forward within a frame.
- `tests/unit/gpu/xenos_base_test.cpp`, `[gpu][xenos][vblank]`: CPU reads with the setting off and on, and a WAIT_REG_MEM on the line counter that finishes with it on.

**Not verified**
- No console read of V_COUNTER, and nothing known to poll it was run.
- Where line 0 sits is a choice that keeps today's value at the vblank, not hardware evidence.
- 1080i is modeled as 1125 lines per vblank. D1MODE_VBLANK_VLINE_STATUS stays fixed at 1.
- The driver tests assume the vsync thread runs at 50 Hz for 250 ms.

**Still open**
- Is the shared driver register read the right place, instead of the fixed register table?
- Line 0 at the first active line (as here) or at the vblank (as edge)? Should VBLANK_VLINE_STATUS follow the counter?
- With the setting off, CPU reads see the first blank line but command processor reads see the register file (0). That split is older than this item and was left as is.
- Flip the default once a console trace confirms the cadence?

**Test on Mac and Linux**
- Shared code: `unit_tests "[vblank]"` everywhere.
- With the setting on, a title that polls the scan line should see it move. With it off, it should behave as today.

## reset-defaults

**What it does**
- The register file starts at 0. On the console, some context registers reset to non-zero values.
- With the new setting, 16 of them are set to their reset values when a title attaches: maximum vertex index, primitive reset index, screen scissor, back face stencil masks, point and line size, vertex reuse depth, dealloc distance, guard band adjust and AA mask.
- Tessellation levels are left at 0, because both backends add 1.0 to them.
- The seeding is in the shared driver base, so Vulkan, D3D12 and the null driver all get it. Nothing else is reset on attach.

**Setting**
`gpu.xenos.register_reset_defaults`, default false (registers start at 0). Requires restart: a review fix, since it is read only when a title attaches.

**Commits**
- [63975de0](https://github.com/Graine25/rexglue-sdk/commit/63975de0) fix(gpu): add a setting to start context registers at their reset values
- [cb258f66](https://github.com/Graine25/rexglue-sdk/commit/cb258f66) fix(gpu): mark register_reset_defaults as requiring a restart (review fix)

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.
- [e20f26963](https://github.com/has207/xenia-edge/commit/e20f26963) [GPU] Initialize GPU registers to hardware reset defaults. Adapted: same registers, values and tessellation exclusion, but behind a setting and applied when a title attaches instead of in the register file constructor.

**Tests**
- New `tests/unit/gpu/register_reset_defaults_test.cpp`, `[gpu][xenos][registers]`: each register listed once, the decoded values, every other register untouched, and the null driver with the setting off and on.

**Not verified**
- No console register dump. The values rest on edge's stated console read. The XDK confirms the field layouts and the two values D3D always programs (vertex reuse depth 14, dealloc distance 16), not reset values.
- Nothing was run with the setting on. D3D programs these registers itself, so most titles should see no change.
- The AA mask and guard band adjust registers are not read by rexglue today.

**Still open**
- Seed in the register file constructor (as edge) so test and trace copies start the same?
- Should a second title's attach zero the register file first?
- Seed tessellation levels at 1.0 and drop the + 1.0 in the backends?
- Flip the default once a console dump confirms the values?

**Test on Mac and Linux**
- Shared code: `unit_tests "[registers]"` everywhere.
- With the setting on, draws before the title writes the index clamp or the screen scissor are where output could differ.

## rb-hsio-register

**What it does**
- Register 0x0F2D, RB_HSIO_INTERFACE_ALIGNER_VALUE, had no entry. Reads returned 0, and every access logged "unknown register".
- It is now a known register that always reads 0x00BBBBBB, the trained value. CPU writes to it and to RB_BC_CONTROL are accepted without a warning.
- The XDK type records give its fields: six mux select overrides and values. 0x00BBBBBB is "every override set, value 3", a well-formed value.
- Second commit: command processor register reads (WAIT_REG_MEM, COND_WRITE, REG_TO_MEM) now return the constant registers like CPU reads do. That also changes RB_EDRAM_TIMING and RB_BC_CONTROL, which read 0 from the ring before.

**Setting**
None: it is a bug fix at default settings.

**Commits**
- [271c401b](https://github.com/Graine25/rexglue-sdk/commit/271c401b) fix(gpu): add RB_HSIO_INTERFACE_ALIGNER_VALUE and read it as the trained value
- [c3a1d197](https://github.com/Graine25/rexglue-sdk/commit/c3a1d197) fix(gpu): read constant registers in command processor register reads as the cpu does

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.
- [0b041cd2a](https://github.com/has207/xenia-edge/commit/0b041cd2a) [GPU] - Add RB_HSIO_INTERFACE_ALIGNER_VALUE register. Ported. The command processor read change is new here.

**Tests**
- `tests/unit/gpu/xenos_base_test.cpp`, `[gpu][xenos][registers]`: the register's name and value, the value after a write, and REG_TO_MEM plus WAIT_REG_MEM on the constant registers from the ring. The ring case fails without the second commit.

**Not verified**
- No console read of 0x0F2D. The index and value come from edge only.
- Nothing was run. The D3D HSIO training at device start is the likely reader.
- Whether hardware ignores writes to it is not known.

**Still open**
- Keep the command processor read change, or change only the CPU path (drop c3a1d197)?
- The display mode registers still read differently from the CPU and the ring. Extend the ring reads to all fixed registers later?
- Should a written value read back instead?

**Test on Mac and Linux**
- Shared code: `unit_tests "[registers]"` everywhere.
- No setting to compare.

## physical-pages-on-alloc

**What it does**
- An upload marks whole pages valid in the GPU copy of memory, including pages past the end of an allocation. A page that is not committed gets no write watch.
- When a later allocation committed those pages, nothing invalidated them, so title writes went unseen and textures stayed stale.
- Alloc, AllocFixed and AllocRange on a physical view now call the write listeners for the pages they commit, after the heap locks are released. A reserve alone does nothing.
- Review fixes: a commit over pages already committed keeps their watch (the host commit used to make them writable silently), a writable commit arms pages watched while read only, and a partly committed range invalidates only its new pages.
- At merge time this always-on version was kept, and the shaders track's opt-in setting for the same fix was removed. See the merge notes.

**Setting**
None: it is a bug fix at default settings. `runtime.invalidate_physical_on_alloc`, which came with the shaders track, is not on the branch.

**Commits**
- [b0fbb62f](https://github.com/Graine25/rexglue-sdk/commit/b0fbb62f) fix(kernel): invalidate physical pages when they are committed
- [e2bf2c28](https://github.com/Graine25/rexglue-sdk/commit/e2bf2c28) test(kernel): cover physical page invalidation on commit
- [42f8c9eb](https://github.com/Graine25/rexglue-sdk/commit/42f8c9eb) fix(kernel): keep physical page watches on a commit and invalidate only new pages (review fix)
- [9b70f1a9](https://github.com/Graine25/rexglue-sdk/commit/9b70f1a9) test(kernel): cover commits over watched and partly committed physical pages (review fix)
- Merge time: [aa5258c0](https://github.com/Graine25/rexglue-sdk/commit/aa5258c0) fix(kernel): drop the gpu data of newly committed physical pages behind a setting (shaders track) was superseded in [4d2ac2ed](https://github.com/Graine25/rexglue-sdk/commit/4d2ac2ed) chore(gpu): merge the shaders track, which removed its setting.

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.
- [d1541a579](https://github.com/has207/xenia-edge/commit/d1541a579) [Memory] Invalidate physical pages on allocation. Adapted: only commits invalidate, AllocFixed invalidates only pages not committed before (so resolve output in committed pages stays valid), and existing watches are kept.

**Tests**
- `tests/unit/kernel/heap_allocation_test.cpp`, `[kernel][physical]`: commit, range commit, reserve then commit, commit over committed or watched pages, a partly committed range, and the 0xE0000000 view. Two adapted shaders-track cases also check the always-on behavior.
- An older release-callback case changed: an Alloc now waits for a Release that is running its callbacks.

**Not verified**
- No title was run. The stale texture symptom is from code reading.
- Cost: every committed physical allocation now takes the watch lock and calls the listeners. Not measured.
- 16 KiB host pages widen the range to host pages. Only checked on a 4 KiB host.

**Still open**
- Is a kernel change welcome here?
- Is the changed release-callback test acceptable?
- Keep the narrower rule, or invalidate on every Alloc, AllocFixed and AllocRange as edge does?
- Restore an opt-out setting?

**Test on Mac and Linux**
- Kernel code, runs everywhere: `unit_tests "[kernel][physical]"`, then `"[kernel][heap]"`.
- The Mac is the first run on 16 KiB host pages. The release-callback case skips there, as before.

## d3d12-bindful-root-signature

**What it does**
- Three host races on D3D12 with async shader compilation on.
- DXBC bindings: a second translation of a shader could return while the first was still writing its texture and sampler bindings. Now every valid translation returns with them published.
- Root signature lookup: the lookup read binding counts of a shader a creation thread might be translating, and the root signature map had no lock. It now reads only published counts and takes a new mutex.
- Draw: a draw could bind a finished pipeline with the placeholder root signature. It now reads the root signature again once the pipeline is ready.

**Setting**
None: it is a bug fix at default settings.

**Commits**
- [f2be0c7a](https://github.com/Graine25/rexglue-sdk/commit/f2be0c7a) fix(gpu): publish dxbc shader bindings before any valid translation returns
- [e0ee784f](https://github.com/Graine25/rexglue-sdk/commit/e0ee784f) fix(gpu): make the d3d12 bindful root signature lookup safe from creation threads
- [50302ff5](https://github.com/Graine25/rexglue-sdk/commit/50302ff5) fix(gpu): read the d3d12 root signature again once an async pipeline is ready

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.
- [5845f3437](https://github.com/has207/xenia-edge/commit/5845f3437) [GPU] Async shader compilation for D3D12 and Vulkan. Ported: only the root signature re-read in IssueDraw. The rest of it is already in rexglue in its own form.
- New here, no edge commit: the bindings publish and the map mutex.

**Tests**
- New `tests/unit/gpu/dxbc_shader_bindings_test.cpp`, `[gpu][shader][dxbc]`, D3D12 builds only: bindings published by the first translation, and 4 threads translating one shader. The threaded case failed in 4 of 5 runs without the wait.
- The lookup and the re-read are in the D3D12 command processor, which unit_tests does not link.

**Not verified**
- No D3D12 debug layer run with async compilation on. The races are from code reading.

**Still open**
- Command processor edits: keep the mutex and the re-read there, or move the root signature cache into the pipeline cache?
- Is an empty-bindings placeholder root signature fine while the vertex shader is still translating?

**Test on Mac and Linux**
- Nothing. It is D3D12 only.

## vk-async-translation

**What it does**
- Vulkan translated both shaders on the draw thread. Only pipeline creation used the creation threads. D3D12 already translated there.
- With the new setting, a draw with an untranslated shader defers translation to a creation thread and is skipped until the pipeline exists, like any pending pipeline.
- New translation claims: one thread at a time per shader, different shaders in parallel, each creation thread with its own translator.
- The draw reads the translation state once, before it picks samplers and a layout. A pending pipeline may now have no layout yet.
- The pipeline layout maps get a mutex, since creation threads now pick layouts.
- Off keeps today's behavior. The only changes with it off are the claim around draw-thread translation and the layout mutex.

**Setting**
`gpu.vulkan.async_shader_translation`, default false. No restart needed. It needs `gpu.xenos.async_shader_compilation`, which defaults to true. Draws without a pixel shader still translate on the draw thread.

**Commits**
- [1745f61b](https://github.com/Graine25/rexglue-sdk/commit/1745f61b) feat(gpu): add shader translation claims
- [284e9d8c](https://github.com/Graine25/rexglue-sdk/commit/284e9d8c) test(gpu): cover shader translation claims and deferral
- [0b238726](https://github.com/Graine25/rexglue-sdk/commit/0b238726) fix(gpu): make the vulkan pipeline layout lookup safe from creation threads
- [0f57557e](https://github.com/Graine25/rexglue-sdk/commit/0f57557e) feat(gpu): translate vulkan shaders on the pipeline creation threads
- Merge time, [ae7d94a1](https://github.com/Graine25/rexglue-sdk/commit/ae7d94a1): a draw defers translation only when it may be skipped and async creation is allowed for its shaders (the memexport rule). An assert checks it.

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.
- [562e06ff9](https://github.com/has207/xenia-edge/commit/562e06ff9) [Vulkan] Choose the pipeline layout after reading translation state. Adapted: one snapshot of the translation state per draw, and a deferred draw stays skipped.
- [1be1bd269](https://github.com/has207/xenia-edge/commit/1be1bd269) [GPU] Fix Vulkan translating pixel shaders on the draw thread. Adapted: the shared deferral decision. Its stand-in pixel shaders do not apply, since rexglue skips pending draws.
- [f2442d6e9](https://github.com/has207/xenia-edge/commit/f2442d6e9) [macOS/Metal/Vulkan] Compile shaders and pipelines asynchronously. Not ported: its diff only touches Metal.
- [fe84ec77e](https://github.com/has207/xenia-edge/commit/fe84ec77e) [D3D12] Pin the placeholder pipeline for the draws that use it. Not ported: D3D12 placeholder only.
- [1b242658e](https://github.com/has207/xenia-edge/commit/1b242658e) [Vulkan] Lock the binding layout tables during parallel shader translation. Already in rexglue.

**Tests**
- New `tests/unit/gpu/translation_claims_test.cpp`, `[gpu][shader][claims]`: one run per translation under 8 threads, no overlap within a shader, overlap across shaders, failed translations, the deferral table, and real SPIR-V bindings published under claims.
- The draw and creation flow is Vulkan backend code, which unit_tests does not link.

**Not verified**
- No Vulkan run with the setting on, so hitches and skipped draws were not compared. No validation layer run.
- A draw without a pixel shader may wait on a creation thread holding that shader's claim.

**Still open**
- Keep the default off, or turn it on once measured?
- Keep the layout mutex in the command processor, or move layouts into the pipeline cache?

**Test on Mac and Linux**
- `unit_tests "[claims]"` everywhere.
- Vulkan on Linux and through MoltenVK on the Mac. With the setting on, expect fewer draw-thread stalls on new shaders and more `async_placeholder_draws_skipped`. Run with validation layers, and look for missing textures or wrong layouts.

## async-bindings-ready

**What it does**
- Shader-wide data (bindings, the used texture mask, binding layout identifiers) is written once, by the first translation of a shader to get there.
- A second translation of the same shader could return, marked translated, while that data was still half-written.
- A new shared helper, a once publication, lets one translation write and makes the others wait for it.
- SPIR-V now uses it for bindings, DXBC moves to it with the same behavior, and both backends use it for the binding layout identifiers that D3D12 reads to decide if bound descriptors are still valid.
- Today these races are mostly latent: claims or a lock serialize one shader's translations. They become live with parallel translation.

**Setting**
None: it is a bug fix at default settings.

**Commits**
- [013aea0e](https://github.com/Graine25/rexglue-sdk/commit/013aea0e) feat(gpu): add a once publication for shader wide translation data
- [e8de7874](https://github.com/Graine25/rexglue-sdk/commit/e8de7874) fix(gpu): publish spir-v shader bindings before any valid translation returns
- [d0814b3a](https://github.com/Graine25/rexglue-sdk/commit/d0814b3a) fix(gpu): publish binding layout identifiers before another translation of the shader returns

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.
- [462a1ac85](https://github.com/has207/xenia-edge/commit/462a1ac85) [GPU] Publish a shader translation's validity before is_translated(). Lead: its comment names this hole. Its validity half is already in the base, from the wave 1 publish-order fix.
- [81df401e4](https://github.com/has207/xenia-edge/commit/81df401e4) [Vulkan] Redo draws whose shaders finish after sampler gathering. Adapted: the bindings wait, as an atomic wait instead of a yield loop. Its redo-draws half does not apply, since a deferred draw is skipped.
- [006672b46](https://github.com/has207/xenia-edge/commit/006672b46) [Metal] Drop checks for shader bindings a translation already published. Reference only.
- New here, no edge commit: the binding layout identifier publish.

**Tests**
- New `tests/unit/gpu/once_publication_test.cpp` and `tests/unit/gpu/spirv_shader_bindings_test.cpp`, tag `[publication]`: one writer, 8 threads waiting, a waiter blocked until publish, and 4 threads translating one SPIR-V shader without claims.
- The SPIR-V race did not reproduce without the fix. The blocked-waiter case is the deterministic check.

**Not verified**
- No Vulkan or D3D12 run with async translation on.
- Vulkan's binding layout identifiers are not read anywhere yet. They are published for parity with D3D12.

**Still open**
- Should a translation's validity flag become atomic, as in edge?

**Test on Mac and Linux**
- `unit_tests "[publication]"` everywhere.
- Then Vulkan with `gpu.vulkan.async_shader_translation` on and off, looking for missing textures on first use.

## d3d12-parallel-translation

**What it does**
- D3D12 translated every shader under one global lock with the command processor's translator, so creation threads translated one shader at a time.
- It now uses the translation claims. Each creation thread has its own translator and DXIL interfaces, so different shaders translate in parallel.
- Shader storage writes moved to the command processor thread, and storage loads also go through the claims.
- With async compilation off, a draw now waits for (or creates) a pipeline still being created instead of skipping it.
- Submissions no longer wait for pipeline creation. `CanEndSubmissionImmediately` and the drain at submission end are gone.
- Review fix: a failed translation is logged only by the thread that ran it, not once per queued pipeline.

**Setting**
None: it is a bug fix at default settings. Parallel translation applies whenever creation threads translate. The await applies with async compilation off.

**Commits**
- [b51fbc08](https://github.com/Graine25/rexglue-sdk/commit/b51fbc08) feat(gpu): translate d3d12 shaders in parallel on the pipeline creation threads
- [24510d72](https://github.com/Graine25/rexglue-sdk/commit/24510d72) test(gpu): cover dxbc translation on threads with their own translators
- [b9a8889e](https://github.com/Graine25/rexglue-sdk/commit/b9a8889e) fix(gpu): wait for a d3d12 pipeline still being created when async compilation is off
- [9db4fef3](https://github.com/Graine25/rexglue-sdk/commit/9db4fef3) fix(gpu): end d3d12 submissions without waiting for pipeline creation
- [7df77687](https://github.com/Graine25/rexglue-sdk/commit/7df77687) fix(gpu): log a failed d3d12 shader translation only on the thread that ran it (review fix)
- Merge time, [ae7d94a1](https://github.com/Graine25/rexglue-sdk/commit/ae7d94a1): the per-thread translators also get the memexport translator settings.

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.
- [06fb359de](https://github.com/has207/xenia-edge/commit/06fb359de) [GPU] Stop waiting for pipeline creation before ending a submission. Ported, D3D12 part: the await with async off and the removals. The async-on half was already upstream as 55b0e8cc.
- New here, no edge commit: the parallel translation itself.

**Tests**
- New `tests/unit/gpu/dxbc_parallel_translation_test.cpp`, `[gpu][shader][dxbc]`, D3D12 builds only: 4 threads with their own translators give the same bytes as one translator, and a reused translator gives the same code as a fresh one.
- The pipeline cache, await and submission changes are D3D12 backend code, which unit_tests does not link.

**Not verified**
- No D3D12 run, async on or off. Startup time not measured. No debug layer run.
- No deadlock is from code reading: a waiting thread holds no lock the other thread needs.
- A shader whose translation fails is now stored and dropped on the next load.

**Still open**
- With async off, wait for a pending pipeline (as here and in edge) or skip it?
- Are the command processor edits fine as they are?

**Test on Mac and Linux**
- Nothing. It is D3D12 only.

## pipeline-storage-warmup

**What it does**
- Both backends load the pipeline storage on the command processor thread and create every stored pipeline before the first guest commands run. That is a startup stall.
- With the new setting, stored pipelines are queued and created by background threads while the title runs. On Vulkan the stored shaders are also translated there.
- While the warm-up runs, no draw is skipped. A draw waits for its stored pipeline or creates it itself, and new pipelines are created on the draw thread.
- Review fix: the warm-up counts as running until every stored pipeline is created, including ones a persistent creation thread took.
- With the setting off, one thing still changes on Vulkan: with async compilation off, a draw now waits for a pending pipeline instead of skipping it. This only happens when async was turned off at runtime with pipelines queued. It was committed inside 1f0afff0.

**Setting**
`gpu.xenos.pipeline_storage_background_warmup`, default false (the blocking load). Requires restart. The plan named it `pipeline_storage_warmup`. It was renamed because the blocking load is a warm-up too.

**Commits**
- [691d03c4](https://github.com/Graine25/rexglue-sdk/commit/691d03c4) feat(gpu): add a background warm-up helper for stored pipelines
- [1f0afff0](https://github.com/Graine25/rexglue-sdk/commit/1f0afff0) feat(gpu): create vulkan stored pipelines in the background
- [7b0b5b41](https://github.com/Graine25/rexglue-sdk/commit/7b0b5b41) feat(gpu): create d3d12 stored pipelines in the background
- [fb091c2b](https://github.com/Graine25/rexglue-sdk/commit/fb091c2b) fix(gpu): keep the storage warm-up running until every stored pipeline is created (review fix)
- Merge time, [ae7d94a1](https://github.com/Graine25/rexglue-sdk/commit/ae7d94a1): the Vulkan skip condition from this item is kept next to the queries and memexport rules.

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.
- [8a4d405af](https://github.com/has207/xenia-edge/commit/8a4d405af) [GPU] Decide async pipeline stand-ins in the render target cache. Reference only: its no-skip rule during the warm-up was adapted with rexglue's own warm-up threads. The stand-in parts do not apply. No dedicated edge warm-up commit was found.

**Tests**
- New `tests/unit/gpu/pipeline_storage_warmup_test.cpp`, `[gpu][storage]`: the skip rule, each pipeline created once by several threads, stop and join, draws taking or waiting for stored pipelines, and persistent threads racing the warm-up.
- The cache integration is backend code, which unit_tests does not link.

**Not verified**
- No run with the setting on, so startup time was not measured. Compare the "Queued N graphics pipelines" and "storage warm-up finished" log lines with the setting on against "Created N graphics pipelines" with it off.
- No validation or debug layer run.
- Draws during the warm-up can stall on pipelines it has not reached yet. They draw nothing wrong.

**Still open**
- No skipping during the warm-up (as here and in edge), or keep async skipping and only wait for stored pipelines?
- Keep the Vulkan async-off wait here, or split it out?
- Default on once measured? Shared setting or per backend?

**Test on Mac and Linux**
- `unit_tests "[storage]"` everywhere.
- Vulkan on Linux and through MoltenVK on the Mac, with a warm shader storage. Setting on: the first frames should come sooner and the log should show the warm-up finish. Setting off: the load blocks as before. No draws should be missing in either case.

## async-failed-state

**What it does**
- A failed pipeline was just "null and not pending", so it looked the same as one nobody had tried to create.
- Vulkan retried it on every draw, with an error log and a full compile each time. D3D12 never retried, not even stored pipelines.
- A new shared failed state: a pipeline a draw asked for stays failed for the session. A stored pipeline gets one rebuild from the first draw that needs it. A second failure is final.
- Vulkan keeps failed entries in the map instead of erasing them. D3D12 rebuilds a failed stored pipeline in place from the draw's description.

**Setting**
None: it is a bug fix at default settings. The draws of a failed pipeline are still dropped, as before. Only the repeated attempts go away.

**Commits**
- [6c01f168](https://github.com/Graine25/rexglue-sdk/commit/6c01f168) feat(gpu): add a failed state for cached pipelines
- [f58dba1f](https://github.com/Graine25/rexglue-sdk/commit/f58dba1f) fix(gpu): stop vulkan draws from retrying a failed pipeline creation
- [f07c8eea](https://github.com/Graine25/rexglue-sdk/commit/f07c8eea) fix(gpu): rebuild a failed stored d3d12 pipeline once on its first draw

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.
- [7ac465fd6](https://github.com/has207/xenia-edge/commit/7ac465fd6) [D3D12/Vulkan] Improve async shader compilation. Adapted: its failed state and the one rebuild for stored pipelines. Its creation order and publish reorder half was not ported, since rexglue has no stand-ins.
- [c8503efe6](https://github.com/has207/xenia-edge/commit/c8503efe6) [GPU] Create vertex-only pipelines asynchronously. Not ported: it adds no failed state.
- [8a4d405af](https://github.com/has207/xenia-edge/commit/8a4d405af) [GPU] Decide async pipeline stand-ins in the render target cache. Not ported: stand-in policy only.

**Tests**
- New `tests/unit/gpu/pipeline_creation_failure_test.cpp`, `[gpu][pipeline][failure]`: live and stored failures, copies, a 100-draw loop, and creation threads racing draws.
- The cache integration is backend code, which unit_tests does not link.

**Not verified**
- No forced pipeline failure on either backend, so the rebuild and fail-fast paths were not seen live.
- A transient failure, such as out of memory, now drops that pipeline's draws for the session on Vulkan, as D3D12 already did.

**Still open**
- Final failure (as edge) or a bounded retry behind a setting?
- Vulkan fails the draw with an error log per draw, D3D12 skips it quietly. Should Vulkan skip quietly too?
- Should the failed state move into a shared async pipeline mechanism with the queries track?

**Test on Mac and Linux**
- `unit_tests "[failure]"` everywhere.
- Vulkan on Linux and through MoltenVK on the Mac: a pipeline that fails should log once, not on every draw.

## Merge notes

- [ae7d94a1](https://github.com/Graine25/rexglue-sdk/commit/ae7d94a1), the cp-async merge: both pipeline caches were rebuilt from this track's version, and the queries and memexport behavior was added back on top.
  - Async creation is used only when the draw may be skipped (queries) and async creation is allowed for its shaders (memexport).
  - A queued pipeline is awaited by handle when the draw may not be skipped. A memexport draw without expedite drains the queue.
  - The queue is the memexport track's priority queue.
  - The queries and memexport claim helpers are no longer called by the backends. They are kept, with their tests, and could be removed later.
- EVENT_WRITE_CFL shares the EVENT_WRITE_SHD handler, so on this branch it also gets the queries wait before the guest write and the memexport fence sync.
- [4d2ac2ed](https://github.com/Graine25/rexglue-sdk/commit/4d2ac2ed), the shaders merge:
  - The always-on physical-commit invalidation from this track was kept. The shaders track's `runtime.invalidate_physical_on_alloc` setting was removed, two of its tests were adapted and one was dropped. Restore the setting if an opt-out is wanted.
  - A shader key field rename updated `translation_claims_test.cpp`, `spirv_shader_bindings_test.cpp` and `dxbc_shader_bindings_test.cpp`.
- The commit message rewrite after the merges left this track's commit hashes unchanged. Only the merge commit got a new hash.
