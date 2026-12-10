# Wave 1 fixes and the cross-track items

This page covers nine items. Six are the wave 1 fixes. Each was its own `fix/*` branch from `phase2/complete` (bd836e10), pushed to the fork on 2026-12-08, and merged into the base of `phase3/all` (7eee7798). The other three are round 2: they were written on `phase3/all` after the six track merges, because each one needs code from several tracks. The page ends with the final review fixes on the whole branch.

Whole branch diff: [phase2/complete...phase3/all](https://github.com/Graine25/rexglue-sdk/compare/phase2/complete...phase3/all). `phase3/all` is at f0c2c4a5. It is not split into per-item branches yet, and there are no PRs.

| Item | What it fixes or adds | Setting (default) | Commits |
|---|---|---|---|
| vk-compute-write-access | Vulkan 1x resolves into shared memory get a write access in their barriers | None | 2: [ca29d224](https://github.com/Graine25/rexglue-sdk/commit/ca29d224)..[73fa8a49](https://github.com/Graine25/rexglue-sdk/commit/73fa8a49) |
| pipeline-storage-version-sum | Pipeline storage version is a sum, so every layout bump takes effect | None | 5: [54552861](https://github.com/Graine25/rexglue-sdk/commit/54552861)..[65ec87c7](https://github.com/Graine25/rexglue-sdk/commit/65ec87c7) |
| vk-device-request | Dynamic rendering request, API clamp for VMA, missing extension log | None | 4: [8d009b11](https://github.com/Graine25/rexglue-sdk/commit/8d009b11)..[d04b6f0a](https://github.com/Graine25/rexglue-sdk/commit/d04b6f0a) |
| primitive-conversion-race | Index conversions written while they run are not cached | None | 2: [35833720](https://github.com/Graine25/rexglue-sdk/commit/35833720)..[a47311db](https://github.com/Graine25/rexglue-sdk/commit/a47311db) |
| vk-gs-cull-distances | Vulkan geometry shader cull distances for every primitive type | None | 5: [b113f8a7](https://github.com/Graine25/rexglue-sdk/commit/b113f8a7)..[1e6119bd](https://github.com/Graine25/rexglue-sdk/commit/1e6119bd) |
| shader-translation-publish-order | A translation is published only when the backend is done | None | 4: [ec868452](https://github.com/Graine25/rexglue-sdk/commit/ec868452)..[8f956cd0](https://github.com/Graine25/rexglue-sdk/commit/8f956cd0) |
| zero-copy-host-view | Kernel host view of guest physical memory for GPU imports | None | 3: [57b3454e](https://github.com/Graine25/rexglue-sdk/commit/57b3454e)..[ab7e8f8d](https://github.com/Graine25/rexglue-sdk/commit/ab7e8f8d) |
| vk-zero-copy-shared-memory | Import guest memory as the GPU shared memory buffer | `gpu.xenos.zero_copy_shared_memory` (false) | 10: [dd2a3d5e](https://github.com/Graine25/rexglue-sdk/commit/dd2a3d5e)..[981c772b](https://github.com/Graine25/rexglue-sdk/commit/981c772b) |
| readback-fast-wait-submission | Fast memexport readback waits only on the submission it reads | None | 3: [d3783da3](https://github.com/Graine25/rexglue-sdk/commit/d3783da3)..[da775710](https://github.com/Graine25/rexglue-sdk/commit/da775710) |

How all nine were checked: every commit built on Windows x64 (D3D12 and Vulkan compiled), except [57b3454e](https://github.com/Graine25/rexglue-sdk/commit/57b3454e), which differs from the built [c7050c7f](https://github.com/Graine25/rexglue-sdk/commit/c7050c7f) only by the commit-skip condition. `unit_tests` passed in declaration order and in random order (seed 1) at each wave 1 tip and at the tip of `phase3/all` (3382 cases). Each item was reviewed after it was written, once for correctness and once for platform and API use, and the confirmed findings were fixed. None of them has had a GPU run, an XDK sample run, a game run, a Mac or Linux build, or a measurement.

# Wave 1

All six branches start at bd836e10. Each new test was shown to fail before its fix and pass after. Review fixes were folded into the commits they belong to before the push. The six branches merged onto bd836e10 without conflicts, and the merged tree gave 2856 unit test cases (21 new).

## vk-compute-write-access

Branch diff: [phase2/complete...fix/vk-compute-write-access](https://github.com/Graine25/rexglue-sdk/compare/phase2/complete...fix/vk-compute-write-access)

**What it does**

- A 1x resolve writes guest memory through the Vulkan shared memory buffer with a compute shader.
- Its barrier usage, `kComputeWrite`, gave the access `SHADER_READ`. A read access in a barrier's source scope makes no writes available.
- So the resolve's writes were never made visible to the next texture load, readback copy, upload or resolve. Per the spec the result is undefined. Many desktop drivers flush broadly, so no corruption has been seen.
- The usage masks move to a header-only function, and `kComputeWrite` now gives `SHADER_WRITE` alone. All the unscaled resolve shaders write their destination and never read it.
- Scaled resolves and D3D12 were never affected.

**Setting**

None: it is a bug fix at default settings.

**Commits**

- [ca29d224](https://github.com/Graine25/rexglue-sdk/commit/ca29d224) refactor(gpu): move the vulkan shared memory usage masks to a free function
- [73fa8a49](https://github.com/Graine25/rexglue-sdk/commit/73fa8a49) fix(gpu): use shader write access for vulkan resolves into shared memory

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [a716dc6fa](https://github.com/has207/xenia-edge/commit/a716dc6fa) [Vulkan] Fix kComputeWrite access mask
  - Ported: the same one-line access change. Moving the masks into a testable header is new here.

**Tests**

- `tests/unit/gpu/vulkan_shared_memory_usage_test.cpp`, `[gpu][vulkan]`, 3 cases: the resolve usage is a compute write, every writing usage carries a write access, and the other usages keep their masks.

**Not verified**

- No validation layer run with synchronization validation on a 1x resolve, before and after.
- No GPU run on any backend.

**Still open**

- Nothing blocking. For review: the helper is in a new `shared_memory_usage.h`, and its test includes `vulkan_core.h` directly instead of using fakes.

**Test on Mac and Linux**

- Vulkan on Linux, and Vulkan through MoltenVK on the Mac. D3D12 is not involved.
- Run `unit_tests "[gpu][vulkan]"`.
- On a GPU run, turn on the validation layer with synchronization validation and do a 1x resolve. Expect no hazard on the shared memory buffer. There is no setting to compare against: the old behavior needs the parent commit.

## pipeline-storage-version-sum

Branch diff: [phase2/complete...fix/pipeline-storage-version-sum](https://github.com/Graine25/rexglue-sdk/compare/phase2/complete...fix/pipeline-storage-version-sum)

**What it does**

- Each backend stamps its stored pipeline file with a version, and drops the file on load when the version differs.
- The version was the max of two constants: the pipeline description version and the shader modification version.
- With the max, a bump of the smaller one changed nothing. On Vulkan the modification counter is always below the description date, so a modification bump could never invalidate storage. On D3D12 a same-day bump was masked.
- This had already happened three times in the project's history. Old descriptions were then read with the new layout, which costs startup time and lets the file grow.
- Both backends now use one helper, `CombineVersions`, which returns the sum. Two dates cannot wrap a 32-bit value.
- Stored pipelines on both backends are dropped once, at the first start after this change.

**Setting**

None: it is a bug fix at default settings.

**Commits**

- [54552861](https://github.com/Graine25/rexglue-sdk/commit/54552861) refactor(gpu): compute the Vulkan pipeline storage version in pipeline_storage.h
- [1fd352cc](https://github.com/Graine25/rexglue-sdk/commit/1fd352cc) refactor(gpu): compute the D3D12 pipeline storage version in pipeline_storage.h
- [4e510e31](https://github.com/Graine25/rexglue-sdk/commit/4e510e31) fix(gpu): sum the pipeline description and shader modification storage versions
- [b3d3959f](https://github.com/Graine25/rexglue-sdk/commit/b3d3959f) docs(bench): describe the pipeline storage version as the sum of its two versions
- [65ec87c7](https://github.com/Graine25/rexglue-sdk/commit/65ec87c7) docs(gpu): describe the DXBC modification version as added to the description version

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [30a2ef6fc](https://github.com/has207/xenia-edge/commit/30a2ef6fc) [GPU] Sum the pipeline storage versions instead of taking the max
  - Adapted: edge sums at each call site. Here the sum is in one shared helper. On edge every site is a date plus a counter; here D3D12 is a date plus a date, and the same reasoning holds.

**Tests**

- `tests/unit/gpu/pipeline_storage_test.cpp`, `[gpu]`, 4 new cases: a modification bump, a description bump and a modification bump up to the other date each change the version, and two dates do not wrap.
- The D3D12 call site is not linked into `unit_tests`. It is checked by the Windows build only.

**Not verified**

- The one-time invalidation was not seen on a GPU run on either backend.
- A sum is not unique across branches: two branches that bump different constants can land on the same value and read each other's files from one shared cache folder.
- On Vulkan, the sum reads as a date a few days after the description date. A build that still uses the max and bumps its date to exactly that value would match.

**Still open**

- Land the sum now, or store both versions in a 16-byte header so branches cannot collide?
- If the sum stays, should the Vulkan magic change too, so files from the max era never match?
- The PR has to follow the phase 2 branch that adds `pipeline_storage.h`.

**Test on Mac and Linux**

- The helper is shared. The Vulkan stamp runs on Linux and on the Mac. The D3D12 stamp is Windows only.
- Run `unit_tests "*pipeline storage version*"`.
- On a GPU run: the first start rebuilds the Vulkan `.xpso` file once. The second start should reuse it. There is no setting.

## vk-device-request

Branch diff: [phase2/complete...fix/vk-device-request](https://github.com/Graine25/rexglue-sdk/compare/phase2/complete...fix/vk-device-request)

**What it does**

- `VK_KHR_dynamic_rendering` had two request rows. The second one was silently dropped, so the extension, its feature struct and its function pointers did not agree:
  - on API 1.2 the feature was never chained, so dynamic rendering stayed off even with the setting on;
  - on 1.1 the extension was enabled without the extensions it depends on, which is invalid usage;
  - on a 1.0 instance the feature could be on while `vkCmdBeginRendering` was never loaded.
- The request table moves into a header-only resolver. Dynamic rendering is now requested once, only from API 1.2. On 1.3 and later the core feature is used, as before.
- The device API version is clamped to the highest version the code uses (1.3), keeping the driver's patch number. VMA documents that the version it is given must be no higher than the instance's, which is 1.3 here, and today's drivers report 1.4. A 1.5 driver would also trip VMA's assert in Debug builds.
- The device log line shows both, for example `API 1.4.329 (1.3 used)`. The perf run info keeps the driver's version, so benchmark comparisons across the change still match.
- The created device logs each requested optional extension it lacks.

**Setting**

None: it is a bug fix at default settings. `gpu.vulkan.dynamic_rendering` stays true, so a device whose used API is 1.2 now gets dynamic rendering.

**Commits**

- [8d009b11](https://github.com/Graine25/rexglue-sdk/commit/8d009b11) refactor(gpu): move the vulkan device extension requests to a header-only resolver
- [a93d162b](https://github.com/Graine25/rexglue-sdk/commit/a93d162b) fix(gpu): request vulkan dynamic rendering once and only from api 1.2
- [f85f7fb1](https://github.com/Graine25/rexglue-sdk/commit/f85f7fb1) fix(gpu): clamp the vulkan device api version to the highest used version
- [d04b6f0a](https://github.com/Graine25/rexglue-sdk/commit/d04b6f0a) feat(gpu): log the requested vulkan device extensions the device lacks

The log commit can be dropped without touching the other three.

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [dfa1b3fae](https://github.com/has207/xenia-edge/commit/dfa1b3fae) [Vulkan] Clamp device API version to one Xenia was tested on
  - Ported: the same clamp rule and the same log shape. Keeping the driver's version in the run info is new here.
- [3ea5e4212](https://github.com/has207/xenia-edge/commit/3ea5e4212) [Vulkan] Log the requested device extensions the device lacks
  - Adapted: the list is built in the resolver so it can be tested, it skips `VK_KHR_portability_subset`, and each line names the device. It is logged only for the device actually created.
- [dac6b653f](https://github.com/has207/xenia-edge/commit/dac6b653f) [Vulkan] Use dynamic rendering when available
  - Not ported. This is where the two request rows come from, and edge still has them. The dynamic rendering fix is new here.

**Tests**

- `tests/unit/gpu/vulkan_device_request_test.cpp`, `[gpu][vulkan]`, 6 cases: no request below 1.2, one request and a chained feature at 1.2, core only at 1.3, the rest of the table unchanged, the API clamp, and the missing extension list.

**Not verified**

- The 1.2 dynamic rendering path is covered by the unit test only. Both test GPUs report 1.4.
- The new log lines have not been seen on a GPU run. They are in code that `unit_tests` does not link.
- The API version MoltenVK reports is not known yet. It waits on the Mac vulkaninfo check.

**Still open**

- Is dynamic rendering at API 1.2 fine without a test on a 1.2 device?
- Should the run info `api_version` be the driver's version (as now) or the used version?
- Should the missing extension log be INFO (as now) or DEBUG?

**Test on Mac and Linux**

- Vulkan on Linux, and Vulkan through MoltenVK on the Mac. D3D12 is not involved.
- Run `unit_tests "[gpu][vulkan]"`.
- On a GPU run, read the first `Vulkan device '<name>': API x.y.z (a.b used)` line and the `lacks extension` lines after it.
- If the Mac reports API 1.2, dynamic rendering turns on there for the first time. Compare with `--gpu.vulkan.dynamic_rendering=false` if anything draws wrong.

## primitive-conversion-race

Branch diff: [phase2/complete...fix/primitive-conversion-race](https://github.com/Graine25/rexglue-sdk/compare/phase2/complete...fix/primitive-conversion-race)

**What it does**

- The primitive processor converts some index buffers (fans, line loops, quad lists, 32-bit or reset indices) and caches the result for the rest of the frame.
- A guest write to those indices while the GPU thread was converting them did not stop the result from being cached. The write watch fires only once, so a later rewrite raised no fault, and a draw with the same key reused stale indices.
- No guest bug is needed: a title that fills a dynamic index buffer while the GPU thread converts the previous draw can hit it.
- Now a write that overlaps the pending conversion (widened to its 256 KB cache bucket) marks it, and the conversion is used for the current draw but not cached.
- A second commit closes the same hole on 16 KiB and 64 KiB page hosts. There the kernel could unwatch pages in other buckets. An inexact write now returns its bucket range even when nothing was dropped. Nothing changes on 4 KiB pages.
- Both backends share this code.

**Setting**

None: it is a bug fix at default settings.

**Commits**

- [35833720](https://github.com/Graine25/rexglue-sdk/commit/35833720) fix(gpu): do not cache an index conversion written while it runs
- [a47311db](https://github.com/Graine25/rexglue-sdk/commit/a47311db) fix(gpu): limit an inexact write's unwatch range to its index cache buckets

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [1b0e9d00e](https://github.com/has207/xenia-edge/commit/1b0e9d00e) [GPU] Drop cached primitive conversions a guest write overlaps
  - Ported: the pending size check in the write callback and the check before inserting the entry. The overlap test fix in the same edge commit was already in.
- a47311db is new here, no edge commit. Edge still returns "no restriction" when nothing was dropped.

**Tests**

- `tests/unit/gpu/primitive_processor_simd_test.cpp`, `[gpu][primitive_processor]`, 3 cases: a write during the conversion (at the indices and elsewhere in the bucket) forces a new conversion, no overlapping write keeps the cached one, and a write in another bucket does not unwatch a pending conversion.

**Not verified**

- The 16 KiB page path of a47311db has not run end to end. The test checks the listener's return value, not the kernel's page flags.
- On 16 KiB hosts a47311db can add write faults, since the kernel now unwatches 256 KB around a fault instead of up to 1 MB.
- No GPU run.

**Still open**

- No maintainer question for this item.

**Test on Mac and Linux**

- Shared code, so it runs on every backend. The Mac is the only place with 16 KiB host pages.
- Run `unit_tests "[gpu][primitive_processor]"`, then `"[kernel]"`.
- On the Mac, a GPU run with converted index buffers that the title rewrites each frame should show no stale geometry. There is no setting.

## vk-gs-cull-distances

Branch diff: [phase2/complete...fix/vk-gs-cull-distances](https://github.com/Graine25/rexglue-sdk/compare/phase2/complete...fix/vk-gs-cull-distances)

**What it does**

- With user clip planes in cull-only mode, the vertex shader writes one cull distance per plane, then the vertex kill distance.
- The Vulkan geometry shader for rectangle and quad lists counted the user cull distances only for point lists. So those primitives lost user plane culling, and with vertex kill on they read plane 0 as the kill distance. This was a regression in this project's own history. D3D12 was right.
- The geometry shader also culled only when every distance was negative at every vertex. The rule is: cull when any one distance is negative at all vertices.
- The fixes land in that order: the any-one rule first, then the count, so no commit in between makes culling worse.
- It needs a rectangle or quad list, cull-only user planes (or a host with cull distances but no clip distances), and a host with geometry shaders.

**Setting**

None: it is a bug fix at default settings.

**Commits**

- [b113f8a7](https://github.com/Graine25/rexglue-sdk/commit/b113f8a7) refactor(gpu): build the vulkan geometry shader cull condition in a helper
- [ba9cf671](https://github.com/Graine25/rexglue-sdk/commit/ba9cf671) fix(gpu): cull a vulkan geometry shader primitive on any one cull distance
- [e05b4e66](https://github.com/Graine25/rexglue-sdk/commit/e05b4e66) refactor(gpu): compute the vulkan geometry shader distance counts in a helper
- [28fac434](https://github.com/Graine25/rexglue-sdk/commit/28fac434) refactor(gpu): rename the vulkan geometry shader user cull distance count
- [1e6119bd](https://github.com/Graine25/rexglue-sdk/commit/1e6119bd) fix(gpu): count user cull distances in vulkan rectangle and quad geometry shaders

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [a5627bacb](https://github.com/has207/xenia-edge/commit/a5627bacb) [GPU] Fix built-in GS culling only when all cull distances are negative
  - Ported, through the new helper, as ba9cf671.
- [b151c6ede](https://github.com/has207/xenia-edge/commit/b151c6ede) [GPU] Extract shared guest SPIR-V shader cache, FSI constants, GS
  - Not ported. It confirms the count for every primitive type. The larger move it makes is left for a later phase.
- The count fix itself is new here: edge never had the regression.

**Tests**

- `tests/unit/gpu/geometry_shader_distances_test.cpp`, `[gpu][vulkan]`, 3 cases: the cull condition is evaluated from the emitted SPIR-V for each row, the geometry shader counts match the vertex shader layout over a full sweep, and the point list recalculation by `ps_ucp_mode`.

**Not verified**

- No runtime check. MoltenVK has no geometry shaders, so the Mac never takes this path.
- No hardware capture of cull-only user planes on rectangle and quad lists.
- Rectangle lists are culled on their 3 input vertices, not the derived fourth one, on both backends. A rectangle partly inside a plane can be culled.

**Still open**

- Should a rectangle be culled per expanded triangle, testing the fourth vertex too? That would change both backends together.

**Test on Mac and Linux**

- Vulkan on Linux only, on a GPU with geometry shaders. The Mac draws rectangles without a geometry shader.
- Run `unit_tests "[gpu][vulkan]"`.
- A runtime check needs a test with cull-only user planes on rectangle or quad lists. There is no setting.

## shader-translation-publish-order

Branch diff: [phase2/complete...fix/shader-translation-publish-order](https://github.com/Graine25/rexglue-sdk/compare/phase2/complete...fix/shader-translation-publish-order)

**What it does**

- The shared translator marked a translation as done in the middle of its work: before its validity, its texture and sampler bindings, and everything the backend does after it (layout IDs, the Vulkan shader module).
- On D3D12, pipeline creation threads read that flag without a lock. That runs at default settings. Another thread could see "translated" with "not valid" and store a null pipeline, so that pipeline never draws again in the session. It could also read bindings while they were written.
- Vulkan had no reader on another thread yet. The change prepares it for async translation.
- The flag is now atomic, with a release store and acquire loads. Each backend publishes it at the end of its own translation, on every return path, failures included, so a failed shader is not translated again on every draw.

**Setting**

None: it is a bug fix at default settings.

**Commits**

- [ec868452](https://github.com/Graine25/rexglue-sdk/commit/ec868452) refactor(gpu): make the shader translation published flag atomic
- [a5d1674f](https://github.com/Graine25/rexglue-sdk/commit/a5d1674f) refactor(gpu): mark D3D12 shader translations translated when the backend finishes them
- [80393742](https://github.com/Graine25/rexglue-sdk/commit/80393742) refactor(gpu): mark Vulkan shader translations translated when the backend finishes them
- [8f956cd0](https://github.com/Graine25/rexglue-sdk/commit/8f956cd0) fix(gpu): leave publishing a shader translation to the backend that finishes it

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [462a1ac85](https://github.com/has207/xenia-edge/commit/462a1ac85) [GPU] Publish a shader translation's validity before is_translated()
  - Adapted: the atomic flag and the release and acquire pair were taken. Edge publishes at the end of the shared translator. Here each backend publishes when it is done, which also covers the D3D12 layout IDs and the Vulkan module. The validity flag stays a plain bool: every write to it now comes before the publish.

**Tests**

- `tests/unit/gpu/spirv_translator_test.cpp`, `[gpu][shader]`, 2 cases: a translation is not published until the backend marks it, and a failed translation is not published by the shared translator.
- The race itself cannot be reproduced in `unit_tests`, and the backend publish sites are not linked there.

**Not verified**

- The backend publish sites are checked by the Windows build only.
- No GPU run on either backend.
- Bindings of a sibling modification of the same shader can still be read half written. That is a later item.

**Still open**

- Should the validity flag be atomic too, as on edge? It is not needed under the rule written in `shader.h`, and it would cost a load on every check in the draw path.

**Test on Mac and Linux**

- The shared part runs everywhere. The Vulkan publish runs on Linux and on the Mac. The D3D12 publish, where the race was live, is Windows only.
- Run `unit_tests "A SPIR-V translation is published*,A failed translation is not published*"`, then `"[gpu][shader]"`.
- On a GPU run, shaders should translate once each, and no draw should stay missing. There is no setting.

# Round 2

These three items were written on `phase3/all` after the six track merges. The zero copy pair needs the completion queue, the readback slots and the device request resolver. The readback item needs the memexport readback slots and the completion queue.

## zero-copy-host-view

**What it does**

- Groundwork for zero copy: a host view of guest physical memory that a GPU can import.
- `GuestAddressSpace` gets `PhysicalHostView`, `GetPhysicalHostView()` (the raw view) and `MapPhysicalHostView()` / `UnmapPhysicalHostView()`.
- The mapped view is a separate view of the same memory at an address the system picks. It starts its own host allocation, as D3D12 needs, and no guest protect or write watch ever touches it.
- Physical allocations no longer make a host commit on the raw physical view. That view is committed read and write once at startup. On POSIX the extra commit would break a GPU import of the view. On Windows and Linux x64 it was a redundant host call per allocation. The Mac never took that branch.
- Unmapping the raw view only clears it. It never unmaps the guest's own physical view.

**Setting**

None. The view does nothing until a GPU backend calls it, and the commit skip only drops a redundant host call.

**Commits**

- [57b3454e](https://github.com/Graine25/rexglue-sdk/commit/57b3454e) feat(kernel): map host views of guest physical memory for gpu imports
- [c7050c7f](https://github.com/Graine25/rexglue-sdk/commit/c7050c7f) fix(kernel): skip host commits on the raw physical view
- [ab7e8f8d](https://github.com/Graine25/rexglue-sdk/commit/ab7e8f8d) fix(kernel): leave the raw physical view mapped when a host view is unmapped (review fix)

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [2aa8b9c2d](https://github.com/has207/xenia-edge/commit/2aa8b9c2d) [Memory] Fix mprotect invalidating the GPU's guest RAM import
  - Adapted: the commit skip was ported. Edge gates it on a runtime pin while an import exists. Here it is unconditional, because the raw view is never decommitted or protected. Protect and release were already skipped.
- [a9be0845b](https://github.com/has207/xenia-edge/commit/a9be0845b) [GPU] Hoist shared_memory_zero_copy to top level cvar and add to D3D12
  - Adapted: only the kernel part, a dedicated view of guest memory for import.
- [a281cc753](https://github.com/has207/xenia-edge/commit/a281cc753) [Vulkan] Add zero-copy shared memory via VK_EXT_external_memory_host
  - Lead only, for the alignment rule of `IsImportable`.

**Tests**

- `tests/unit/kernel/physical_host_view_test.cpp`, `[kernel][physical_host_view]`, 6 cases: the import alignment rule, the raw view's base and size, a mapped view sharing bytes with every guest view, views staying writable through guest protect, decommit and release, a commit over the raw heap keeping the bytes already written, and unmapping the raw view.

**Not verified**

- No GPU import was run on top of it, so nothing shows that the commit skip keeps a Vulkan import valid on Linux or the Mac.
- The tests check bytes and access only. They cannot see whether a host commit happened, so there is no fail-before check.
- D3D12 `OpenExistingHeapFromAddress` on a mapped view was not tried.

**Still open**

- Is a kernel change for GPU import welcome? It is a new public `GuestAddressSpace` API.
- Is the unconditional commit skip fine, or should it wait on a pin while an import exists, as on edge?
- Per the plan, this lands in the same PR as vk-zero-copy-shared-memory.

**Test on Mac and Linux**

- Kernel code: it runs on all three. The commit skip matters on Linux. The Mac has 16 KiB host pages.
- Run `unit_tests "[kernel][physical_host_view]"`. `"[kernel]"` is the whole kernel suite (about 1000 cases), so run it only as a wider check.
- There is no setting. The real check is a zero copy GPU run (next item).

## vk-zero-copy-shared-memory

**What it does**

- With the setting on, the GPU uses guest memory itself as the shared memory buffer, so nothing is uploaded.
- Vulkan: `VK_EXT_external_memory_host` is requested only with the setting on, from API 1.1. The guest memory view is imported as the 512 MiB buffer after checking alignment, memory type and import support.
- D3D12: the buffer is placed on a heap opened from the guest memory view. This is its own commit, Windows only.
- Any failure logs a line and falls back to the copied buffer.
- Resolve and memexport output now land in guest memory by themselves, so readback becomes a wait instead of a copy. `readback_resolve` `full` waits at the command. The other modes, `fast` and `none` included, wait at the next fence, interrupt, coherency request or other command processor write to guest memory.
- Output that changes converted index buffers now drops those conversions, when it is recorded and again when it lands.
- With the setting off, nothing changes: the extension is not requested and no code path differs.

**Setting**

- `gpu.xenos.zero_copy_shared_memory`, default false, needs a restart. One setting for both backends.
- `gpu.xenos.zero_copy_await_gpu_reads`, default false. Fences, interrupts and coherency requests also wait for all recorded GPU work.
- `gpu.xenos.zero_copy_unordered_output`, default false. Opts out of the sync point wait for readback `none` and `fast`. Added by a final review fix.

**Commits**

- [dd2a3d5e](https://github.com/Graine25/rexglue-sdk/commit/dd2a3d5e) feat(kernel): map a host view of guest physical memory through the physical memory interface
- [c8a64831](https://github.com/Graine25/rexglue-sdk/commit/c8a64831) feat(gpu): request vulkan external memory host for importing guest memory
- [412d47e0](https://github.com/Graine25/rexglue-sdk/commit/412d47e0) refactor(gpu): move the vulkan scaled resolve downscale into helpers
- [bc01015b](https://github.com/Graine25/rexglue-sdk/commit/bc01015b) refactor(gpu): move the d3d12 scaled resolve downscale into helpers
- [1ba692a4](https://github.com/Graine25/rexglue-sdk/commit/1ba692a4) feat(gpu): add the zero copy shared memory import and await policy
- [cfed5297](https://github.com/Graine25/rexglue-sdk/commit/cfed5297) feat(gpu): import guest memory as the vulkan shared memory buffer behind a setting
- [4d9d249a](https://github.com/Graine25/rexglue-sdk/commit/4d9d249a) feat(gpu): place the d3d12 shared memory buffer on guest memory behind the zero copy setting
- [d7364f09](https://github.com/Graine25/rexglue-sdk/commit/d7364f09) fix(gpu): drop converted indices that zero copy resolves and memexports overwrite (review fix)
- [8a7dcf6a](https://github.com/Graine25/rexglue-sdk/commit/8a7dcf6a) fix(gpu): check that the vulkan shared memory buffer can import host memory before importing it (review fix)
- [981c772b](https://github.com/Graine25/rexglue-sdk/commit/981c772b) fix(gpu): await zero copy resolve and memexport output at the next sync point with readback none or fast (final review fix)

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [a281cc753](https://github.com/has207/xenia-edge/commit/a281cc753) [Vulkan] Add zero-copy shared memory via VK_EXT_external_memory_host
  - Adapted: the Vulkan import with the import alignment and a host visible memory type. The request goes through the device request resolver, and the import checks buffer support first.
- [e3ada1462](https://github.com/has207/xenia-edge/commit/e3ada1462) [Vulkan] Declare external handle type on imported guest RAM buffer
  - Ported: the buffer declares the host allocation handle type it imports.
- [a9be0845b](https://github.com/has207/xenia-edge/commit/a9be0845b) [GPU] Hoist shared_memory_zero_copy to top level cvar and add to D3D12
  - Adapted: the D3D12 heap opened from a dedicated view, with a placed cross-adapter buffer.
- [2860617cb](https://github.com/has207/xenia-edge/commit/2860617cb) [GPU] Fix zero-copy memexport output never being awaited
  - Adapted: output is ordered before guest-visible writes through the existing completion queue. Edge's held-signal redesign was not ported.

**Tests**

- `tests/unit/gpu/zero_copy_policy_test.cpp`, `[gpu][zero_copy]`, 11 cases: import range and memory type rules, the binding decision, readback modes mapped to waits, a fake command processor timeline with the real completion queue, and dropping converted indices on recorded and completed writes.
- `tests/unit/gpu/vulkan_device_request_test.cpp`, 1 new case: the extension is requested only for zero copy from API 1.1.

**Not verified**

- Nothing ran on a GPU. The import, the host visibility barrier and the waits were only compiled and tested through the policy header.
- No Mac or Linux run, and no measurement of the gain on unified memory or the cost on a discrete GPU.
- Drivers may refuse to import the file-backed view on Windows. The code would log and fall back, but this was not tried.
- D3D12 relies on fence completion to make writes to the opened heap visible to the CPU. Not checked on hardware.
- Whether MoltenVK exposes `VK_EXT_external_memory_host` is not checked. It waits on the Mac vulkaninfo check.

**Still open**

- Both command processors gain a zero copy resolve path, a memexport wait, sync point waits and a memory wait submit. Is that shape fine, or should it go behind shared memory hooks?
- Should the readback mode keep choosing the wait strength under zero copy, or should zero copy always wait at the sync point?
- One shared `gpu.xenos` setting, or one per backend?
- Should `zero_copy_await_gpu_reads` default to on when zero copy is on?
- Is one submit on memory waits fine, or should it be limited to waits on known GPU-written ranges?
- Should the coherency request wait also apply to the copied path?
- Is the defaulted extra argument on `VulkanProvider::Create` fine, or should the request go through `VulkanSettings`?
- The plan put D3D12 zero copy in a later phase. It is here as its own commit and can be dropped.

**Test on Mac and Linux**

- Vulkan on Linux, and Vulkan through MoltenVK on the Mac, where the gain is expected. D3D12 is Windows only.
- Run `unit_tests "[zero_copy]"`, `"[gpu][vulkan]"` and `"[physical_host_view]"`.
- Run once with `--gpu.xenos.zero_copy_shared_memory=true`. The log should say `Shared memory: the buffer is imported guest memory`. Any other `Shared memory:` line means it fell back.
- With it on vs off: the same image, and with readback on, no missing resolve or memexport output. Then try `--gpu.xenos.zero_copy_await_gpu_reads=true` if anything flickers.

## readback-fast-wait-submission

**What it does**

- Fast memexport readback reads the previous slot's copy. When that copy was not finished, it fell back to the full path: a new readback buffer, a second copy, and a wait on the whole queue, which also ended the open submission.
- Now it waits only on the submission that holds the slot it reads. When that copy is in the open submission, it reads the slot this draw just wrote after its own submission completes. No new buffer and no second copy.
- Changed bytes readback and its flush also wait only as far as the newest pending copy, not the whole queue.
- The bytes written to guest memory are the same. Only the waits shrink.

**Setting**

None: it changes only waits, and fast memexport readback is on by default.

**Commits**

- [d3783da3](https://github.com/Graine25/rexglue-sdk/commit/d3783da3) fix(gpu): await only as far as the pending changed bytes copies a memexport readback writes
- [1f504545](https://github.com/Graine25/rexglue-sdk/commit/1f504545) fix(gpu): await only the submission of the slot a fast vulkan memexport readback reads
- [da775710](https://github.com/Graine25/rexglue-sdk/commit/da775710) fix(gpu): await only the submission of the slot a fast direct3d 12 memexport readback reads

**Xenia edge origin**

Edge commits are listed for reference only. They are not credited in the commit messages.

- [1222c23f7](https://github.com/has207/xenia-edge/commit/1222c23f7) [GPU] Wait for memexport output only as far as last export's submission
  - Adapted: the principle (wait on the export's submission, end the open one only when needed) was applied to the fast and changed bytes paths. Edge's structure does not exist here.

**Tests**

- `tests/unit/gpu/readback_policy_test.cpp`, `[gpu][readback][memexport]`, 2 new cases: the fast read plan for each slot state, and changed bytes waiting only as far as its pending copies. Existing cases were updated for the new parameter.
- The waits in the backend command processors are not linked into `unit_tests`.

**Not verified**

- No GPU run, no validation layer run, and no readback-heavy A/B measurement.
- The D3D12 commit is checked by the Windows build only.
- No fail-before run: the tests use helpers that did not exist before.

**Still open**

- It edits both command processors.
- Is it fine for the fast fallback to read the slot it just wrote, instead of copying into a new buffer?

**Test on Mac and Linux**

- Vulkan on Linux and through MoltenVK on the Mac. D3D12 is Windows only.
- Run `unit_tests "[readback]"` and `"[memexport]"`.
- On a GPU run with memexport readback at its defaults: the same output, and fewer ended submissions where draws export back to back. There is no setting to compare; compare with the commit before d3783da3.

# Final review fixes

After the merges, the whole branch was reviewed again by area. Five confirmed bugs were fixed, one commit each (the downscale fix has a Vulkan and a D3D12 half):

- [87d770f1](https://github.com/Graine25/rexglue-sdk/commit/87d770f1) fix(gpu): cancel queued direct3d 12 gpu completions when the device is removed. A removed device no longer retires every queued completion as if it had finished.
- [6fd949fc](https://github.com/Graine25/rexglue-sdk/commit/6fd949fc) fix(gpu): read the column-major scaled runs the scaled resolves write in the vulkan resolve downscale. The downscale read the wrong scaled layout.
- [fdbfe0bd](https://github.com/Graine25/rexglue-sdk/commit/fdbfe0bd) fix(gpu): read the column-major scaled runs the scaled resolves write in the d3d12 resolve downscale. The D3D12 half of the same fix.
- [857639bb](https://github.com/Graine25/rexglue-sdk/commit/857639bb) fix(gpu): keep the depth sample locations when a vulkan direct resolve reads its render targets. The direct resolve dropped them.
- [981c772b](https://github.com/Graine25/rexglue-sdk/commit/981c772b) fix(gpu): await zero copy resolve and memexport output at the next sync point with readback none or fast. Zero copy output was never awaited with those modes.
- [f0c2c4a5](https://github.com/Graine25/rexglue-sdk/commit/f0c2c4a5) fix(gpu): pre-multiply min and max blends by the unscaled alpha on 16-bit fixed host render targets. MIN and MAX premultiply used the scaled alpha there.

Commit messages: every commit after the base is now one subject line, `type(scope): subject`. The memexport docs commits got the `gpu` scope, and the six merges became `chore(gpu): merge the <track> track`. Only messages changed; every tree is the same.

# Merge notes

- vk-device-request: the raster merge kept every extension row the queries and raster tracks added to the request resolver and its test. Round 2 then added the external memory host row.
- The message rewrite gave new hashes to the memexport track, the merges and everything after them, round 2 included. The hashes on this page are the ones on `phase3/all` now. The wave 1 hashes did not change.
