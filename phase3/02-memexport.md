# Memexport and readback

This track covers memory export (shaders that write straight to guest memory), the readback that copies GPU output back to guest memory, and the vertex fetch and async pipeline fixes that sit next to them. It has 13 items and 76 commits. It was merged into `phase3/all` by [c8aa2c8b](https://github.com/Graine25/rexglue-sdk/commit/c8aa2c8b). The whole branch diff is [phase2/complete...phase3/all](https://github.com/Graine25/rexglue-sdk/compare/phase2/complete...phase3/all).

Most items change backend code (the Vulkan and D3D12 command processors and pipeline caches), and unit_tests does not link those files. The unit tests cover the new policy helpers, the shader translators and the shared CPU code. Nothing in this track has run on a GPU yet.

| Item | What it fixes or adds | Setting (default) | Commits |
|---|---|---|---|
| readback-slots | Readback slot lifetime and ordering | None | 13 |
| memexport-unknown-streams | Exports with a dynamic address | `memexport_unknown_streams` (off) | 10 |
| memexport-changed-bytes | Write back only changed bytes | `readback_memexport_changed_bytes` (off) | 7 |
| memexport-await-at-sync | Write readback at guest sync points | `readback_memexport_await_at_sync` (off) | 9 |
| memexport-index-snapshot-skip | Skip a Vulkan index copy | None | 3 |
| memexport-ea-validation-d3d12 | Full 12-bit eA marker check | None | 3 |
| guest-address-mask | Mask GPU addresses to 512 MB | None | 3 |
| memexport-format-conversion | Export format fixes and console rules | `memexport_console_conversion` (off) | 7 |
| gpu-writeback-primitive-cache | Drop stale converted indices | None | 3 |
| vertex-buffers-in-sync-test | Re-request vertex buffers after CPU writes | `vertex_buffer_cpu_write_sync` (off) | 4 |
| index-range-requests | Request only fetched vertices | `index_range_requests` (off) | 5 |
| async-memexport-sync | Never skip a memexport draw | `async_memexport_sync` (off) | 4 |
| async-claim-expedite | Create the needed pipeline first | `async_expedite` (off) | 5 |

All settings are in the `gpu.xenos.` group. The track adds 3 perf counters: `memexport_whole_memory_draws`, `memexport_readback_changed_bytes` and `memexport_index_snapshots`.

## readback-slots

### What it does

- Readback copies resolve and memexport output from the GPU into a pair of slots, then into guest memory. Six host bugs in how those slots live and are reused.
- Eviction at the 256-slot cap could destroy a slot the GPU was still copying into. The destroy now waits for the slot's submission, and eviction drops the oldest and least recently used slots first.
- A grown D3D12 resolve slot was released while a copy into it might be in flight (use after free). Growing a slot or the Vulkan downscale buffer no longer waits for the whole queue either; the old buffer is retired the same way.
- `fast` resolve readback read the other slot without checking that its copy had finished. It now reads it only when complete, waits for that one submission when it is pending, or waits and reads the new slot when the copy is still in the open submission. The legacy `readback_resolve = true` bools map to `fast`, so they get this too.
- Vulkan: a barrier now orders a copy into a reused slot after the slot's earlier copy.
- Vulkan: the guest DMA index scratch buffer is released right after the draw, so the full memexport readback no longer hits an assert.

### Setting

None: it is a bug fix at default settings. `fast` resolve readback can now wait for one submission where it used to read data the GPU was still writing.

### Commits

- [edde39d3](https://github.com/Graine25/rexglue-sdk/commit/edde39d3) refactor(gpu): add a readback slot policy header and use it for the resolve mode
- [0d56ce71](https://github.com/Graine25/rexglue-sdk/commit/0d56ce71) fix(gpu): defer vulkan readback slot destruction on eviction until its copy completes
- [dcff87b6](https://github.com/Graine25/rexglue-sdk/commit/dcff87b6) fix(gpu): defer d3d12 readback slot release on eviction until its copy completes
- [ae6244cd](https://github.com/Graine25/rexglue-sdk/commit/ae6244cd) fix(gpu): keep a resized d3d12 resolve readback buffer alive until its last copy completes
- [1e2bfaf5](https://github.com/Graine25/rexglue-sdk/commit/1e2bfaf5) fix(gpu): defer the old vulkan resolve downscale buffer instead of awaiting the queue
- [ff339ad2](https://github.com/Graine25/rexglue-sdk/commit/ff339ad2) fix(gpu): retire a grown vulkan readback slot without awaiting the queue
- [f10b539e](https://github.com/Graine25/rexglue-sdk/commit/f10b539e) fix(gpu): retire a grown d3d12 memexport readback slot without awaiting the queue
- [1b34e300](https://github.com/Graine25/rexglue-sdk/commit/1b34e300) fix(gpu): never read a vulkan resolve readback slot whose copy is still in flight
- [4ea49535](https://github.com/Graine25/rexglue-sdk/commit/4ea49535) fix(gpu): never read a d3d12 resolve readback slot whose copy is still in flight
- [8513ba52](https://github.com/Graine25/rexglue-sdk/commit/8513ba52) fix(gpu): order a vulkan readback slot copy after the slot's previous copy
- [2e3b02f8](https://github.com/Graine25/rexglue-sdk/commit/2e3b02f8) fix(gpu): release the vulkan guest dma index scratch buffer before the memexport readback
- [a7e6d527](https://github.com/Graine25/rexglue-sdk/commit/a7e6d527) refactor(gpu): check memexport readback slot readiness through the slot policy
- [608dd24a](https://github.com/Graine25/rexglue-sdk/commit/608dd24a) docs(gpu): describe when fast resolve readback waits for the gpu

### Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

- [29b03f9ea](https://github.com/has207/xenia-edge/commit/29b03f9ea) [Vulkan] barrier readback buffer writes to avoid torn data on slot reuse
  - Adapted. The same barrier before memexport, resolve and scaled resolve copies, written as a new helper. For the scaled resolve it goes before the downscale dispatch.
- [a67157441](https://github.com/has207/xenia-edge/commit/a67157441) [Vulkan] Submit barriers before resolve readback copy
  - Not ported: rexglue already submits the barriers before that copy.

The edge redesign of readback into staging slots flushed at sync points was not ported. The other fixes are new here, with no edge commit.

### Tests

- New `tests/unit/gpu/readback_policy_test.cpp`, tag `[gpu][readback]`, 7 cases: the resolve mode choice, no destroy before the slot's submission completes, eviction order, every `fast` outcome (never a pending slot without a wait), memexport slot readiness and the reuse barrier rule.
- The backend call sites (retire queues, barriers, fence waits, scratch release) are not linked into unit_tests.

### Not verified

- Built and unit tested on Windows x64 only (D3D12 and Vulkan compiled). No Mac or Linux build, and neither backend was run.
- No GPU run, no Vulkan validation or synchronization validation run, no XDK sample run, no readback benchmark.
- The cost of the new `fast` wait is not measured.
- D3D12 slot reuse inside one command list has no barrier. Legacy D3D12 barriers have none for copy to copy, and it needs three same-key resolves in one submission.

### Still open

- The command processor edits were made before the maintainer agreed to them.
- `fast` with a pending slot waits for that one submission. Alternatives: skip the copy, or a ring of slots that always reads the newest finished one. Which is preferred?
- Eviction is now least recently used instead of hash order. OK?
- The memexport fast path still falls back to the full readback when the previous slot is not ready. Later commits on the branch narrow that wait to one submission ([1f504545](https://github.com/Graine25/rexglue-sdk/commit/1f504545), [da775710](https://github.com/Graine25/rexglue-sdk/commit/da775710), from the readback-fast-wait-submission item).

### Test on Mac and Linux

- Run `unit_tests "[readback]"` on both. The slot code is Vulkan on Linux and Vulkan through MoltenVK on the Mac. The D3D12 half is Windows only.
- On a GPU, with `gpu.xenos.readback_resolve=fast` and memexport readback on, look for torn or stale resolve data and for validation errors. There is no setting to compare against.

## memexport-unknown-streams

### What it does

- A shader writes its export address (eA) as a MAD with a stream constant addend. When the addend is not a plain constant (a relatively addressed constant, a register), the address is only known at run time.
- The plan expected under-invalidation. The code showed something else: both translators dropped those exports, so their writes were lost or landed in another stream's range.
- With the new setting on, both translators store the dynamic eA (vector and scalar), and the draw is treated as writing all of guest memory.
- The CPU check of which streams the shaders write now matches the shader checks, and each stream constant is read from the constant bank the host shaders use (pixel constants from c256).
- A draw whose streams are all invalid no longer requests and invalidates all of shared memory. This is a default behavior change: it writes nothing on the host anyway.
- The whole memory fallback is kept when an eA multiplier that is not the usual constant could reach a stream the CPU skipped. The counter `memexport_whole_memory_draws` counts whole memory draws.

### Setting

`gpu.xenos.memexport_unknown_streams`, default off, needs a restart. Off keeps today's translation: dynamic eA writes are dropped. The skip for draws with no valid stream has no setting.

### Commits

- [075edcd1](https://github.com/Graine25/rexglue-sdk/commit/075edcd1) feat(gpu): flag shaders that write eA without a stream constant addend
- [dc542ac5](https://github.com/Graine25/rexglue-sdk/commit/dc542ac5) fix(gpu): gather memexport streams by the address checks the host shaders make
- [63eae98a](https://github.com/Graine25/rexglue-sdk/commit/63eae98a) feat(gpu): write unknown vulkan memexport streams behind a setting and treat them as writing all memory
- [7b122745](https://github.com/Graine25/rexglue-sdk/commit/7b122745) feat(gpu): write unknown d3d12 memexport streams behind the setting and treat them as writing all memory
- [ffce7613](https://github.com/Graine25/rexglue-sdk/commit/ffce7613) perf(gpu): skip the whole memory memexport fallback when no stream is valid
- [e77210d9](https://github.com/Graine25/rexglue-sdk/commit/e77210d9) feat(gpu): count memexport draws that mark all memory as written
- [78d84d2a](https://github.com/Graine25/rexglue-sdk/commit/78d84d2a) docs(gpu): describe the memexport unknown streams setting

Review fixes:

- [e79c24ae](https://github.com/Graine25/rexglue-sdk/commit/e79c24ae) fix(gpu): read memexport stream constants from the float constant bank the host shaders use
- [8e424313](https://github.com/Graine25/rexglue-sdk/commit/8e424313) fix(gpu): keep the whole memory memexport fallback when an ea multiplier may reach a skipped stream
- [3636f6bb](https://github.com/Graine25/rexglue-sdk/commit/3636f6bb) fix(gpu): store scalar ea writes of unknown memexport streams behind the setting

The CPU check change in [dc542ac5](https://github.com/Graine25/rexglue-sdk/commit/dc542ac5) is reversed by [9b8d526f](https://github.com/Graine25/rexglue-sdk/commit/9b8d526f) in memexport-ea-validation-d3d12.

### Xenia edge origin

New here, no edge commit.

### Tests

- New `tests/unit/gpu/memexport_destinations_test.cpp`, tag `[gpu][memexport]`: stream checks, the three-way classification, the constant bank, the multiplier check, and the SPIR-V translator storing a dynamic or scalar eA only with the setting.
- `shader_translation_test.cpp` checks the new analysis flag. The DXBC case in `dxbc_translator_test.cpp` builds on Windows only.

### Not verified

- Built and unit tested on Windows x64 only (D3D12 and Vulkan compiled). No Mac or Linux build, and neither backend was run.
- No GPU run, no shader run with the setting on. The translated code was only checked to differ.
- No title is known to hit this case, and there is no hardware capture of dynamic stream constants.
- With the setting on, readback still copies back only the known ranges. Dynamic writes reach guest memory only through invalidation.
- The cost of whole memory draws is not measured.

### Still open

- Is storing dynamic eA writes behind a setting the right direction, or should the item stop at the analysis flag and the classification?
- Is the skip for draws with no valid stream OK as a plain perf fix, without a setting?
- With the setting on, should unknown streams turn readback off for the draw (today) or read back all memory?
- The command processor edits were made before the maintainer agreed to them.

### Test on Mac and Linux

- Run `unit_tests "[memexport]"`. The SPIR-V half runs on Linux and on the Mac through MoltenVK. The DXBC half is Windows only.
- On a GPU with memexport titles: with the setting on, `memexport_whole_memory_draws` should go up only for shaders with a dynamic eA. With it off, it should be 0 for draws with no valid stream.

## memexport-changed-bytes

### What it does

- Memexport readback copies each whole export range back to guest memory. Bytes the draw did not export still hold the GPU's older copy, so CPU writes to them after the draw were undone.
- With the setting on, each memexport draw first copies its export ranges on the GPU (a snapshot). After the draw, only bytes that differ from the snapshot are written to guest memory.
- The snapshot and the output share one slot, twice the size, under a separate key, so the setting can change at run time.
- Review fixes: the write no longer sits inside a perf counter macro, which compiled it out in Release. Pending changes are now written in draw order from one queue, each through the ranges its own draw exported.
- The counter `memexport_readback_changed_bytes` counts the bytes written.

### Setting

`gpu.xenos.readback_memexport_changed_bytes`, default off, no restart. Off keeps the whole range copy.

### Commits

- [5516e140](https://github.com/Graine25/rexglue-sdk/commit/5516e140) feat(gpu): add a changed bytes diff and read plan for memexport readback
- [d95117cf](https://github.com/Graine25/rexglue-sdk/commit/d95117cf) feat(gpu): write back only the bytes a vulkan memexport draw changed behind a setting
- [9eb39e0b](https://github.com/Graine25/rexglue-sdk/commit/9eb39e0b) feat(gpu): write back only the bytes a d3d12 memexport draw changed behind the setting
- [ff85262e](https://github.com/Graine25/rexglue-sdk/commit/ff85262e) docs(gpu): describe the memexport changed bytes readback setting and counter

Review fixes:

- [e619810a](https://github.com/Graine25/rexglue-sdk/commit/e619810a) fix(gpu): write memexport changed bytes to guest memory when perf counters are compiled out
- [f5074619](https://github.com/Graine25/rexglue-sdk/commit/f5074619) fix(gpu): write memexport changed bytes in draw order through the ranges each draw exported
- [b62c3f11](https://github.com/Graine25/rexglue-sdk/commit/b62c3f11) docs(gpu): describe when fast memexport changed bytes readback writes guest memory

### Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

- [bc6b2c62e](https://github.com/has207/xenia-edge/commit/bc6b2c62e) [GPU] Only write back memexport bytes the draw changed without the host buffer
  - Adapted. The snapshot and the byte diff with 8-byte skipping are kept. Edge's "first snapshot wins" rule is replaced by writing pending changes in draw order (the staged path of memexport-await-at-sync keeps the first snapshot instead). Edge builds on a staging design rexglue does not have, so this fits the two-slot fast path and the full path instead.
- [70ad7c527](https://github.com/has207/xenia-edge/commit/70ad7c527) [Vulkan] Replace memexport readback with two-buffer routing
  - Not ported. Host buffer routing is planned for phase 4.

### Tests

- `tests/unit/gpu/readback_policy_test.cpp`, tag `[gpu][readback][memexport]`: the byte diff against a per-byte reference, the size and key helpers, the apply plan, and a seeded simulation where no draw's changes are lost, repeated or written after newer data.
- The GPU copies, barriers and waits are backend code and are not linked into unit_tests.

### Not verified

- Built and unit tested on Windows x64 only (D3D12 and Vulkan compiled). No Mac or Linux build, and neither backend was run.
- No GPU run, no Release build run with perf counters compiled out, no benchmark. The extra GPU copy per draw and the byte compare are not measured.
- A byte the export writes with the value it already had is not written back, so a CPU write to that byte in between survives. The docs say so.
- No title is known to need it.

### Still open

- Should changed bytes become the default once hardware evidence confirms it?
- Changed bytes full mode reuses a slot pair. Should the whole copy full path do the same?
- Bit 63 of the key keeps the two kinds of slot apart. OK, or a per-slot flag?
- Resolve readback does not write pending changed bytes first. One more flush there would close that gap at the cost of a possible wait.
- A later commit on the branch narrows the wait of this path to the pending copies ([d3783da3](https://github.com/Graine25/rexglue-sdk/commit/d3783da3), readback-fast-wait-submission item).

### Test on Mac and Linux

- Run `unit_tests "[readback][memexport]"`. The Vulkan path runs on Linux and on the Mac through MoltenVK. The D3D12 path is Windows only.
- On a GPU: setting off vs on. Rendering should match. With it on, `memexport_readback_changed_bytes` should be above 0 and well below the whole range bytes.

## memexport-await-at-sync

### What it does

- Full readback waits for the GPU after every export draw. Fast readback writes the previous draw's output one draw late, so the last export before a fence can be missing when the guest reads it.
- With the setting on, each export draw records its copy, and guest memory is written at the next guest sync point: a fence, an interrupt, a coherency request or the frame end. One wait covers every export since the last one.
- The base command processor gained a sync hook, called before the fence value is stored, so a guest that sees the fence also sees the output.
- A resolve readback writes the staged output first. A draw also writes it first when its indices overlap a staged range, or when a CPU write made a staged range stale.
- Review fixes: a kept snapshot is dropped when a later staged range overlaps it, and the full path fallback writes staged output first.

### Setting

- `gpu.xenos.readback_memexport_await_at_sync`, default off, no restart. Off keeps the fast, full and changed bytes paths. The default path only gains an empty queue check at each sync point.
- `gpu.xenos.readback_memexport_sync_vertex_exports`, default on. It only matters when the first setting is on. Off leaves vertex-only exports for the frame end.

### Commits

- [69c1e43c](https://github.com/Graine25/rexglue-sdk/commit/69c1e43c) feat(gpu): add a staged memexport readback queue written at guest sync points
- [a707cfac](https://github.com/Graine25/rexglue-sdk/commit/a707cfac) feat(gpu): notify the backend at guest fences, interrupts and coherency requests
- [f863e6d9](https://github.com/Graine25/rexglue-sdk/commit/f863e6d9) feat(gpu): write vulkan memexport readback at guest sync points behind a setting
- [5a846e76](https://github.com/Graine25/rexglue-sdk/commit/5a846e76) feat(gpu): write d3d12 memexport readback at guest sync points behind the setting
- [85b10af7](https://github.com/Graine25/rexglue-sdk/commit/85b10af7) docs(gpu): describe the memexport readback await at sync settings

Review fixes:

- [a191cb8a](https://github.com/Graine25/rexglue-sdk/commit/a191cb8a) fix(gpu): keep a staged memexport snapshot only while no later staged range overlaps it
- [5ab9dcd4](https://github.com/Graine25/rexglue-sdk/commit/5ab9dcd4) fix(gpu): write staged memexport readback before a draw falls back to the full path
- [d8ca0b2d](https://github.com/Graine25/rexglue-sdk/commit/d8ca0b2d) fix(gpu): write staged memexport readback before a draw reads a stale or index range of it
- [db7b0270](https://github.com/Graine25/rexglue-sdk/commit/db7b0270) docs(gpu): describe when staged memexport readback is written before a draw

After the merges, [87d770f1](https://github.com/Graine25/rexglue-sdk/commit/87d770f1) made the D3D12 device removed branch reachable, so staged data is cleared when the device is lost.

### Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

- [a7c39fa7d](https://github.com/has207/xenia-edge/commit/a7c39fa7d) [GPU] Await only pixel shader memexport output by default
  - Adapted. The sync points, one wait as far as the newest awaited copy, and the pixel and vertex split are ported. Edge's host buffer routing is not; rexglue writes vertex output at the frame end instead of dropping it.
- [2860617cb](https://github.com/has207/xenia-edge/commit/2860617cb) [GPU] Fix zero-copy memexport output never being awaited
  - Not ported here. Rexglue had no zero copy memory when this item was written. The later zero copy fix [981c772b](https://github.com/Graine25/rexglue-sdk/commit/981c772b) covers that case.

### Tests

- `tests/unit/gpu/readback_policy_test.cpp`, tag `[gpu][readback][memexport]`: the flush policy, restaging order, the keys, the write helper, snapshot reuse with overlap, the flush-before-read rule, and a 64-seed simulation where guest memory equals GPU memory after every flush.
- The hook call sites run in packet handlers and the staging runs in the backends, so neither is linked into unit_tests.

### Not verified

- Built and unit tested on Windows x64 only (D3D12 and Vulkan compiled). No Mac or Linux build, and neither backend was run.
- No GPU run, no XDK sample run with and without the setting, no benchmark. The cost of one wait per sync point is not measured.
- CPU writes to an export range between the draw and the sync point are overwritten unless changed bytes is on.
- Coherency requests flush everything awaited without checking the requested range, because its units are not documented.
- A CPU write that races with the draw right after the stale check can still upload stale bytes.

### Still open

- Should scratch register writeback or MEM_WRITE also count as sync points?
- Should coherency requests check the requested range once the units are known?
- The frame end waits for the frame's last submission when anything is staged. Alternative: write only finished entries and wait at the next frame end.
- If hardware evidence agrees, should this replace fast mode as the default?

### Test on Mac and Linux

- Run `unit_tests "[readback][memexport]"`. Vulkan on Linux and on the Mac through MoltenVK. D3D12 Windows only.
- On a GPU: setting off vs on, also with changed bytes on. Rendering should match, with fewer GPU waits per frame with the setting on.

## memexport-index-snapshot-skip

### What it does

- Vulkan copied the guest indices of every memexporting draw into a scratch buffer, so the draw could not read indices its own exports were writing.
- The copy now runs only when an export range overlaps the index bytes (checked modulo 512 MB) or the draw writes all of memory. Otherwise the draw reads indices from shared memory, as other draws do.
- The counter `memexport_index_snapshots` counts the copies that remain.
- Review fix: two guest draws in a row, where the first wrote nothing, had no barrier between them. A memexport could then race the earlier draw's index and vertex reads. A barrier is now pushed over the new write range.
- D3D12 is not changed: there, shared memory is in the UAV state and cannot also be an index buffer.

### Setting

None: it is a perf fix at default settings, with no guest-visible change when the ranges do not overlap.

### Commits

- [c5e021d3](https://github.com/Graine25/rexglue-sdk/commit/c5e021d3) feat(gpu): add a policy for when a memexporting draw copies its guest indices
- [560e00b1](https://github.com/Graine25/rexglue-sdk/commit/560e00b1) perf(gpu): skip the vulkan memexport index copy when no export range overlaps the indices

Review fix:

- [4615bf12](https://github.com/Graine25/rexglue-sdk/commit/4615bf12) fix(gpu): order earlier vulkan guest draw reads before a memexport that follows a draw without writes

### Xenia edge origin

New here, no edge commit.

### Tests

- `tests/unit/gpu/memexport_destinations_test.cpp`, tag `[gpu][memexport]`: wrapped overlap and the copy decision (disjoint, touching, mirrors, whole memory).
- `tests/unit/gpu/vulkan_shared_memory_usage_test.cpp`, tag `[gpu][vulkan][memexport]`: the barrier decision after a draw that wrote nothing.

### Not verified

- Built and unit tested on Windows x64 only (D3D12 and Vulkan compiled). No Mac or Linux build, and neither backend was run.
- No GPU run, no synchronization validation run, no benchmark.
- Vertex fetches from a range the same draw exports to were never copied, before or after.

### Still open

- Keep the `memexport_index_snapshots` counter after the benchmark, or free the slot?
- Keep the conservative modulo 512 MB overlap, now that guest-address-mask masks the ranges?

### Test on Mac and Linux

- Run `unit_tests "[memexport]"` and `unit_tests "[vulkan]"`. Vulkan only: Linux and the Mac through MoltenVK.
- On a GPU, with synchronization validation on, `memexport_index_snapshots` should drop to the draws whose exports may hit their own indices.

## memexport-ea-validation-d3d12

### What it does

- A shader writes to memory only when eA looks like a stream constant. The XDK says the Z field of a stream constant must be 0x4B0 (12 bits).
- Both the DXBC and SPIR-V shaders checked only the top 9 of those bits. The CPU range gather checked all 12 at the phase 3 base, so the two disagreed. The plan said the Vulkan shader half was already in; only its command processor half was.
- All three now check the full 12-bit marker, from one shared table, so they cannot drift apart again.
- The shaders were tightened first, then the CPU, so the CPU ranges always cover what the shaders store.
- Constants built with the XDK macro always have 0x4B0 there, so they see no change.

### Setting

None: it is a bug fix at default settings.

### Commits

- [f00eee89](https://github.com/Graine25/rexglue-sdk/commit/f00eee89) fix(gpu): check all 12 bits of the memexport z marker in dxbc shaders
- [473b8ad0](https://github.com/Graine25/rexglue-sdk/commit/473b8ad0) fix(gpu): check all 12 bits of the memexport z marker in spir-v shaders
- [9b8d526f](https://github.com/Graine25/rexglue-sdk/commit/9b8d526f) fix(gpu): gather memexport ranges by the full z marker the shaders now check

### Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

- [2f2d6b89c](https://github.com/has207/xenia-edge/commit/2f2d6b89c) [GPU] Match memexport stream validation between draw_util and the shader
  - Ported: the shader half, now in both translators. Its command processor half was already in.

### Tests

- `dxbc_translator_test.cpp` (Windows only) and `spirv_translator_test.cpp`, tag `[gpu][shader][memexport]`: the new shift and value constants are in the shader, the old ones are gone.
- `memexport_destinations_test.cpp`, tag `[gpu][memexport]`: a stream constant plus an index passes; each of Z bits 20 to 22 set alone now fails.

### Not verified

- Built and unit tested on Windows x64 only (D3D12 and Vulkan compiled). No Mac or Linux build, and neither backend was run.
- No GPU run, no validation run.
- No hardware evidence that the GPU itself rejects an eA with those bits set. The XDK only says the field must be 0x4B0.

### Still open

- Should the SPIR-V half go in the same PR as the DXBC half?
- [dc542ac5](https://github.com/Graine25/rexglue-sdk/commit/dc542ac5) weakened the CPU check and [9b8d526f](https://github.com/Graine25/rexglue-sdk/commit/9b8d526f) makes it strict again. When the branch is split, squash them so the CPU check never changes, or drop that part of [dc542ac5](https://github.com/Graine25/rexglue-sdk/commit/dc542ac5)?

### Test on Mac and Linux

- Run `unit_tests "[memexport]"`. The SPIR-V check runs on Linux and on the Mac through MoltenVK. The DXBC check is Windows only.
- On a GPU, memexport output should be the same as before for XDK-built constants.

## guest-address-mask

### What it does

- The GPU sees physical memory mirrored every 512 MB. A vertex fetch base, an index base or a memexport stream base can be 512 MB or more, for example the locked L2 range at 0xC0100000.
- Before, such an address reached shared memory unmasked. The index path asserted, requests and export ranges pointed past the 512 MB buffer, the shaders read zeros or dropped writes, and the CPU shader interpreter read host memory out of bounds.
- Every site now masks to physical memory: the vertex fetch gather, both index base reads, the memexport range gather, the interpreter, and the SPIR-V and DXBC shaders.
- A stream and its mirror now merge into one range. Addresses below 512 MB are unchanged.
- The interpreter also wraps each read at the end of physical memory, a host memory safety fix.

### Setting

None: it is a bug fix at default settings.

### Commits

- [8a5cfa66](https://github.com/Graine25/rexglue-sdk/commit/8a5cfa66) fix(gpu): mask guest vertex fetch, index and memexport addresses to physical memory
- [a5d1005f](https://github.com/Graine25/rexglue-sdk/commit/a5d1005f) fix(gpu): mask vertex fetch and memexport base addresses to physical memory in spir-v shaders
- [9a48d60d](https://github.com/Graine25/rexglue-sdk/commit/9a48d60d) fix(gpu): mask vertex fetch and memexport base addresses to physical memory in dxbc shaders

### Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

- [2fce2d895](https://github.com/has207/xenia-edge/commit/2fce2d895) [GPU] Mask guest fetch addresses to physical
  - Ported: the vertex fetch, index and memexport range masks, and the SPIR-V shader masks. Adapted: here the vertex fetch mask sits in the shared gather helper, not in each command processor. The DXBC masks and the interpreter fix are new here.

### Tests

- `draw_range_gather_test.cpp` (`[gpu][xenos]`): the mirror helpers and the masked gather. `memexport_destinations_test.cpp` (`[gpu][memexport]`): masked and merged ranges.
- `primitive_processor_simd_test.cpp` (`[gpu][primitive_processor]`), `shader_interpreter_test.cpp` (`[gpu]`), and the SPIR-V and DXBC translator tests (`[gpu][shader]`, DXBC Windows only): mirrored indices, mirrored and wrapping fetches, and the shader masks.

### Not verified

- Built and unit tested on Windows x64 only (D3D12 and Vulkan compiled). No Mac or Linux build, and neither backend was run.
- No GPU run, no validation run, no run with a mirror or locked L2 address.
- Hardware behavior for an element that starts below 512 MB and runs past it is unknown. The base is masked and the offset added after it, so such a run is dropped by the backend bounds checks.
- A raw CPU address from the 0xE0000000 window would land 4 KB off after masking. No title is known to do that.

### Still open

- Is masking inside the shared helpers OK, rather than at each backend call site?
- Mask the memexport base (here) or base plus offset (edge's SPIR-V)? They differ only at the 512 MB end.
- Should the interpreter fix be its own PR?

### Test on Mac and Linux

- Run `unit_tests "[memexport]"`, `"[primitive_processor]"`, `"[shader]"` and `"[gpu][xenos]"`. The CPU and SPIR-V parts run on both. DXBC is Windows only.
- On a GPU there is no setting to compare. Look for draws that used to vanish or assert with addresses at 512 MB or above.

## memexport-format-conversion

### What it does

- A CPU reference of every memexport format, numeric type and endian swap was added to test the shaders against.
- DXBC bug: every signed export stored 0 on D3D12, because the round bias overwrote the value. Fixed.
- DXBC: a 1-bit signed normalized channel is now scaled by 0, as SPIR-V does.
- SPIR-V: integer channels are now clamped to their range before conversion, as DXBC does. Before, out of range values wrapped or were undefined.
- With the new setting, both backends follow the console rules from edge: NaN becomes an infinity of its sign, normalized channels go through 23-bit fixed point, integer channels round half up, and with swap_rb set `32_FLOAT` stores alpha and `32_32_FLOAT` red and alpha.
- The three fixes above apply always. The console rules apply only with the setting.

### Setting

`gpu.xenos.memexport_console_conversion`, default off, needs a restart. Off keeps today's Direct3D conversion, plus the three fixes.

### Commits

- [a0da141f](https://github.com/Graine25/rexglue-sdk/commit/a0da141f) feat(gpu): add a cpu reference for memexport format conversion
- [0f51ff62](https://github.com/Graine25/rexglue-sdk/commit/0f51ff62) fix(gpu): add the signed memexport round bias to the value in dxbc shaders
- [ce8b8df3](https://github.com/Graine25/rexglue-sdk/commit/ce8b8df3) fix(gpu): scale a one bit signed normalized memexport channel by zero in dxbc shaders
- [69a9fa56](https://github.com/Graine25/rexglue-sdk/commit/69a9fa56) fix(gpu): saturate integer memexport channels in spir-v shaders like dxbc
- [e080920c](https://github.com/Graine25/rexglue-sdk/commit/e080920c) feat(gpu): convert vulkan memexport data with the console model behind a setting
- [7b7a597f](https://github.com/Graine25/rexglue-sdk/commit/7b7a597f) feat(gpu): convert d3d12 memexport data with the console model behind the setting
- [50f1a024](https://github.com/Graine25/rexglue-sdk/commit/50f1a024) docs(gpu): describe the memexport console conversion setting

### Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

- [da47dfaac](https://github.com/has207/xenia-edge/commit/da47dfaac) [GPU/DXBC] Fix signed round bias breaking memexport
  - Ported as is (DXBC only).
- [16d0a9e10](https://github.com/has207/xenia-edge/commit/16d0a9e10) [GPU] Saturate memexport integer channels and fix float channel swaps
  - Adapted. Integer saturation ported to SPIR-V without a setting, since DXBC already did it. The float channel swap went behind the setting.
- [d8faca568](https://github.com/has207/xenia-edge/commit/d8faca568) [GPU] Saturate memexport NaNs by sign and round integer channels half up
  - Adapted. Ported behind the setting and added to DXBC.
- [6ce8a679e](https://github.com/has207/xenia-edge/commit/6ce8a679e) [GPU] Convert normalized memexport channels in fixed point
  - Adapted. Ported behind the setting and added to DXBC.
- [832265867](https://github.com/has207/xenia-edge/commit/832265867) [GPU] Answer the 8 bit format alias questions
  - Not ported. It only changes comments in these files.
- [707052a2f](https://github.com/has207/xenia-edge/commit/707052a2f) [Vulkan] Implement extended range for f32 to f16 conversion in memexport
- [7cb61949e](https://github.com/has207/xenia-edge/commit/7cb61949e) [D3D12] Implement extended range for f32 to f16 conversion in memexport (#899)
  - Not ported here. They belong to the f16 extended range item on another track.

### Tests

- New `tests/unit/gpu/memexport_format_test.cpp`, tag `[gpu][memexport]`, 10 cases: field layout, every format, rounding, saturation, packing, endian swaps and the console rules.
- `dxbc_translator_test.cpp` (Windows only) and `spirv_translator_test.cpp`, tag `[gpu][shader][memexport]`: the round bias fix, the 1-bit scale, the integer clamp, and the console code emitted only with the setting.

### Not verified

- Built and unit tested on Windows x64 only (D3D12 and Vulkan compiled). No Mac or Linux build, and neither backend was run.
- No GPU run, no DXIL conversion of the new DXBC, no all-formats capture on hardware.
- None of the console rules is confirmed on hardware. They come from edge commit messages only, which is why they are off by default.
- The DXBC round bias fix is certain from the code, but its effect has not been seen in a title.
- Unknown on hardware: 1-bit signed normalized, FLOAT on fixed formats, and sub-dword formats with an 8in32 swap.

### Still open

- One setting, or split the swap_rb channel choice from the numeric rules?
- The SPIR-V clamp and the DXBC 1-bit scale apply without a setting, following the other backend. OK, or wait for hardware evidence?
- The DXBC assembler gained an `ishr` opcode. Fine to extend it?
- Which formats should a hardware capture cover first?

### Test on Mac and Linux

- Run `unit_tests "[memexport]"` and `unit_tests "[shader]"`. SPIR-V on Linux and on the Mac through MoltenVK. DXBC Windows only.
- On a GPU: setting off vs on. Integer exports may differ by one step at half values, and NaN exports change from 0 to an infinity.

## gpu-writeback-primitive-cache

### What it does

- Resolve and memexport readback write guest memory through a raw span, which tells no listener.
- The primitive processor caches converted index buffers (fans, line loops, reset index) by guest address. A converted buffer that the GPU then overwrote was reused stale until the end of the frame.
- A new helper, `GetPhysicalForWriteback`, gets the span and tells the primitive processor the exact range written.
- Every guest write of GPU output now uses it, on both backends: full, fast, changed bytes and staged memexport readback, and resolve readback.
- Shared memory is deliberately not told: the GPU already holds that data.

### Setting

None: it is a bug fix at default settings. The cost is one cache scan per writeback range.

### Commits

- [6fef59fb](https://github.com/Graine25/rexglue-sdk/commit/6fef59fb) fix(gpu): add a guest writeback accessor that notifies a write listener
- [b264eb20](https://github.com/Graine25/rexglue-sdk/commit/b264eb20) fix(gpu): invalidate vulkan converted index buffers on resolve and memexport writeback
- [c5d3552b](https://github.com/Graine25/rexglue-sdk/commit/c5d3552b) fix(gpu): invalidate d3d12 converted index buffers on resolve and memexport writeback

A later commit on the branch does the same for zero copy output: [d7364f09](https://github.com/Graine25/rexglue-sdk/commit/d7364f09).

### Xenia edge origin

New here, no edge commit.

### Tests

- `primitive_processor_simd_test.cpp`, tag `[gpu][primitive_processor]`, 2 new cases: a writeback over a converted buffer converts it again (also through a mirror and partly overlapping), and a writeback next to it does not.
- The new case was checked to fail with the notification turned off.

### Not verified

- Built and unit tested on Windows x64 only (D3D12 and Vulkan compiled). No Mac or Linux build, and neither backend was run.
- No GPU run and no manual test app run with a resolve into an index buffer. That the staleness shows in a title is inferred from the code.

### Still open

- Is the free function the preferred shape, rather than calling the primitive processor at each site?
- Should GPU writebacks reach other write listeners later, skipping shared memory?

### Test on Mac and Linux

- Run `unit_tests "[primitive_processor]"`. The helper is shared. The Vulkan call sites run on Linux and on the Mac through MoltenVK. D3D12 Windows only.
- On a GPU there is no setting to compare. Look for broken fans or line loops drawn from GPU-written indices.

## vertex-buffers-in-sync-test

### What it does

- Once a vertex fetch constant's range is requested in a frame, it is skipped until a swap or a write to that constant. A CPU write between draws does not clear it.
- So a title that writes a vertex buffer between draws without resending its fetch constant draws the old data until the frame ends.
- The plan asked only for a test. The fix is in too, behind a setting.
- Shared memory now counts invalidations other than GPU writes (an atomic generation). With the setting on, each draw compares it with the last one and requests its vertex buffers again after a change.
- This answers the phase 2 question "drop the bits or add a generation" with a generation. It keeps the per-frame cache and costs one atomic load per draw.

### Setting

`gpu.xenos.vertex_buffer_cpu_write_sync`, default off, no restart. Off keeps today's behavior; the generation still counts but nothing reads it.

### Commits

- [ff2f323b](https://github.com/Graine25/rexglue-sdk/commit/ff2f323b) feat(gpu): count shared memory page invalidations other than gpu writes
- [e2b9afa3](https://github.com/Graine25/rexglue-sdk/commit/e2b9afa3) fix(gpu): request vulkan vertex buffers again after a cpu write behind a setting
- [a3bdabb1](https://github.com/Graine25/rexglue-sdk/commit/a3bdabb1) fix(gpu): request d3d12 vertex buffers again after a cpu write behind the setting
- [dfa39884](https://github.com/Graine25/rexglue-sdk/commit/dfa39884) docs(gpu): describe the vertex buffer cpu write sync setting

### Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

- [c2674b19d](https://github.com/has207/xenia-edge/commit/c2674b19d) [Vulkan] Drop vertex buffer residency cache, hoist global lock like D3D12
  - Not ported. Edge drops the Vulkan cache entirely. Rexglue keeps the cache and adds the generation instead.

### Tests

- New `tests/unit/gpu/vertex_buffer_sync_test.cpp`, tag `[gpu][xenos]`, 5 cases: the generation rules, and a CPU write under an in-sync buffer that is not uploaded without the fix and is uploaded at the next draw with it.
- The test is written as a passing check of today's behavior, not as an expected failure. The setting check and the backend call sites are not linked into unit_tests.

### Not verified

- Built and unit tested on Windows x64 only (D3D12 and Vulkan compiled). No Mac or Linux build, and neither backend was run.
- No GPU run with the setting on or off, and no manual test app run. The assumption that D3D does not resend an unchanged fetch constant after a CPU write is unconfirmed.
- The cost with the setting on is not measured.

### Still open

- Is the generation acceptable, rather than dropping the bits? Should the setting default on once the assumption is confirmed?
- Should GPU-side invalidations also bump the generation? Today it is CPU writes only.

### Test on Mac and Linux

- Run `unit_tests "[gpu][xenos]"`. Shared code, plus Vulkan on Linux and the Mac through MoltenVK. D3D12 Windows only.
- On a GPU: setting off vs on. Vertex data written between draws should show in the same frame with it on. Watch `vertex_fetch_range_requests` go up.

## index-range-requests

### What it does

- Each draw requests the whole vertex buffer of each fetch constant, even when its indices fetch only a few elements.
- Shader analysis now finds vertex fetches that read the vertex index the shader starts with, before anything could change it.
- With the setting on, a draw whose fetches from a buffer all use that index requests only the elements from its lowest to its highest vertex index.
- Buffers fetched any other way, also fetched by the pixel shader, or drawn through tessellation are still requested whole.
- A narrowed buffer is not marked as requested for the frame, so the next draw requests its own elements.
- Also fixed: a `vfetch_mini` was filed under its own fetch constant bits, which the hardware ignores. Nothing read that list before.

### Setting

`gpu.xenos.index_range_requests`, default off, no restart. Off requests whole buffers as before.

### Commits

- [f45a47a8](https://github.com/Graine25/rexglue-sdk/commit/f45a47a8) feat(gpu): find the vertex fetches that use the initial vertex index in shader analysis
- [77100fed](https://github.com/Graine25/rexglue-sdk/commit/77100fed) feat(gpu): narrow vertex fetch ranges to the indices a draw fetches behind a setting
- [e66d4124](https://github.com/Graine25/rexglue-sdk/commit/e66d4124) perf(gpu): request only the vulkan vertex buffer elements a draw fetches behind the setting
- [31d32c43](https://github.com/Graine25/rexglue-sdk/commit/31d32c43) perf(gpu): request only the d3d12 vertex buffer elements a draw fetches behind the setting
- [c3a1913f](https://github.com/Graine25/rexglue-sdk/commit/c3a1913f) docs(gpu): describe the index range requests setting

### Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

- [0f0f6c3a4](https://github.com/has207/xenia-edge/commit/0f0f6c3a4) [GPU] Limit vertex buffer requests to the indices a draw fetches
  - Adapted. Ported: the index range, the narrowing and the r0.x analysis. Different here: rexglue does not narrow when min is above max or the registers have upper bits set, does not narrow buffers the pixel shader also fetches, and keeps narrowed buffers out of the per-frame cache.
- [95524639f](https://github.com/has207/xenia-edge/commit/95524639f) [GPU] Clamp vertex indices to VGT_MIN/MAX_VTX_INDX
  - Not ported: the shader-side clamp it adds was already in.

### Tests

- New `tests/unit/gpu/index_range_requests_test.cpp`, tag `[gpu][xenos]`, 10 cases: the analysis rules (writes, jumps, minis), the index range, the narrowing, and a check that no word any index can fetch is left out.
- The two backend call sites are not linked into unit_tests.

### Not verified

- Built and unit tested on Windows x64 only (D3D12 and Vulkan compiled). No Mac or Linux build, and neither backend was run.
- No GPU run, no manual test app run, no benchmark.
- That every included host vertex shader type starts with the clamped index in r0.x was checked by reading the shader code, not by running it.
- The per-draw cost with the setting on is not measured.

### Still open

- Narrowed buffers are requested every draw. Worth remembering the requested span per constant?
- When min is above max, should the Vulkan clamp change to match D3D12, then narrow like edge?
- Land the `vfetch_mini` filing fix with this item, or on its own?

### Test on Mac and Linux

- Run `unit_tests "[gpu][xenos]"`. Shared code, plus Vulkan on Linux and the Mac through MoltenVK. D3D12 Windows only.
- On a GPU: setting off vs on. Rendering must match. With it on, expect fewer upload bytes and more `vertex_fetch_range_requests`. Missing vertices would mean the analysis is wrong.

## async-memexport-sync

### What it does

- With async compilation on (the default), a draw whose pipeline is not ready is skipped. A skipped memexport draw loses its writes to guest memory, and later frames may not redo them.
- With the setting on, a draw whose vertex or pixel shader exports to memory creates its pipeline at the draw.
- A draw that needs a pipeline already queued for a background thread waits for it.
- On `phase3/all` this sits on the cp-async track's async design: the merge rebuilt both pipeline caches. Without `async_expedite`, such a draw waits for the whole queue.

### Setting

`gpu.xenos.async_memexport_sync`, default off, no restart. Off changes nothing.

### Commits

- [30e4d160](https://github.com/Graine25/rexglue-sdk/commit/30e4d160) feat(gpu): add a setting to create memexport draw pipelines synchronously with async compilation
- [d2289a8d](https://github.com/Graine25/rexglue-sdk/commit/d2289a8d) feat(gpu): create vulkan memexport draw pipelines at the draw behind the setting
- [dcfd8571](https://github.com/Graine25/rexglue-sdk/commit/dcfd8571) feat(gpu): create d3d12 memexport draw pipelines at the draw behind the setting
- [ee00fc98](https://github.com/Graine25/rexglue-sdk/commit/ee00fc98) docs(gpu): describe the async memexport sync setting

The merge of the cp-async track, [ae7d94a1](https://github.com/Graine25/rexglue-sdk/commit/ae7d94a1), rebuilt both pipeline caches and replaced the D3D12 pending flag of [dcfd8571](https://github.com/Graine25/rexglue-sdk/commit/dcfd8571) with that track's own. See the merge notes below.

### Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

- [f9431eb95](https://github.com/has207/xenia-edge/commit/f9431eb95) [GPU] Wait for async pipelines on draws that may not be redone
  - Adapted. Edge waits at the draw for a pending pipeline. Rexglue creates a new pipeline at the draw and waits only for one already queued.
- [de8e60601](https://github.com/has207/xenia-edge/commit/de8e60601) [GPU] Wait for the real pipeline where an async stand-in would persist
  - Adapted. The per-pipeline pending flag and the memexport condition only. Small surfaces, recently unused render targets and the placeholder color mask were not ported.

### Tests

- `memexport_destinations_test.cpp`, tag `[gpu][memexport]`: the setting selects synchronous creation for exporting vertex or pixel shaders only.
- The pipeline cache changes are not linked into unit_tests.

### Not verified

- Built and unit tested on Windows x64 only (D3D12 and Vulkan compiled). No Mac or Linux build, and neither backend was run.
- No GPU run, no memexport count with async on, no hitch benchmark.
- Waiting for the whole queue can stall for long once, while the stored pipelines still load.

### Still open

- Is synchronous creation for memexport draws acceptable? Should it default on once the hitch is measured?
- Should it also cover edge's other cases (small surfaces, render targets not drawn recently)?

### Test on Mac and Linux

- Run `unit_tests "[memexport]"`. Vulkan on Linux and the Mac through MoltenVK. D3D12 Windows only.
- On a GPU with async on: setting off vs on. With it on, memexport draws should no longer show in `async_placeholder_draws_skipped`, and `pipelines_created_on_gpu_thread` goes up.

## async-claim-expedite

### What it does

- With `async_memexport_sync`, a draw that needs a queued pipeline waited for every queued pipeline.
- With `async_expedite` on, it creates that pipeline at the draw if no background thread took it yet, or waits only for the thread building it. The other queued pipelines keep building.
- The track added a creation queue that a draw can claim a request from. After the merge with the cp-async track, the backends use that track's create-or-wait per pipeline instead. The behavior is the same; the claim helpers are no longer called.
- The queue type is kept, with the same priority order.

### Setting

`gpu.xenos.async_expedite`, default off, no restart. It only applies to draws that `async_memexport_sync` keeps, so it does nothing unless that is on too.

### Commits

- [53e8b62b](https://github.com/Graine25/rexglue-sdk/commit/53e8b62b) feat(gpu): add a pipeline creation queue a draw can claim a request from and the async expedite setting
- [0c4dd046](https://github.com/Graine25/rexglue-sdk/commit/0c4dd046) feat(gpu): expedite the vulkan pipeline a draw waits for behind the setting
- [49f9e648](https://github.com/Graine25/rexglue-sdk/commit/49f9e648) feat(gpu): expedite the d3d12 pipeline a draw waits for behind the setting
- [a87ada04](https://github.com/Graine25/rexglue-sdk/commit/a87ada04) docs(gpu): describe the async expedite setting

Review fix:

- [121a2d94](https://github.com/Graine25/rexglue-sdk/commit/121a2d94) test(gpu): make the creation thread wait test deterministic with lock ordering

The merge of the cp-async track, [ae7d94a1](https://github.com/Graine25/rexglue-sdk/commit/ae7d94a1), replaced the backend expedite code. See the merge notes below.

### Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

- [e8c05cd05](https://github.com/has207/xenia-edge/commit/e8c05cd05) [GPU] Expedite the pipeline a draw waits for
  - Adapted. Create a still queued pipeline on the draw thread, or wait for the thread that took it. Edge's publish order part does not apply here.
- [13c8ebd78](https://github.com/has207/xenia-edge/commit/13c8ebd78) [GPU] Claim every guest shader translation
  - Not ported. Rexglue already lets only one thread translate a given shader.

### Tests

- New `tests/unit/gpu/pipeline_creation_queue_test.cpp`, tag `[gpu][async]`, 6 cases: claims keep the priority order, the draw claims or waits only for its own pipeline, and both settings are off by default.
- These test the claim helpers, which the backends no longer call after the merge. The backend create-or-wait path is not linked into unit_tests.

### Not verified

- Built and unit tested on Windows x64 only (D3D12 and Vulkan compiled). No Mac or Linux build, and neither backend was run.
- No GPU run, no hitch benchmark with and without expedite.
- Creating the pipeline on the draw thread has not been profiled.

### Still open

- Fold `async_expedite` into `async_memexport_sync`, since waiting for the whole queue is never better?
- Remove the unused claim helpers and their tests, or keep them?
- Draws that may not be skipped for a query already wait for their own pipeline since the merge. Should other must-run draws do the same?

### Test on Mac and Linux

- Run `unit_tests "[async]"` (the threaded case should pass repeated runs). Vulkan on Linux and the Mac through MoltenVK. D3D12 Windows only.
- On a GPU with async and `async_memexport_sync` on: expedite off vs on. With it on, the first memexport draws should hitch less while the queue is busy.

## Not verified, the whole track

- No GPU run, no XDK sample run, no game run, and no measurement for any item.
- No Mac or Linux build yet. Mac claims about MoltenVK wait on a vulkaninfo check on the Mac.
- Every item was built and unit tested on Windows x64, with D3D12 and Vulkan compiled. At the branch tip, 3382 unit test cases pass in declaration order and in random order (seed 1), apart from the usual 15 skipped and 2 expected failures.
- Each item was reviewed after it was written, and the confirmed findings were fixed in the commits listed above.

## Merge notes

- [c8aa2c8b](https://github.com/Graine25/rexglue-sdk/commit/c8aa2c8b) merged this track. At an interrupt and at a fence, the queries track's wait for pending GPU completions runs first, then the memexport sync hook, then the fence store. A second, duplicate fence store from this track was dropped.
- The queries and memexport tracks both added a "draw claims or waits for a queued pipeline" path. They were joined here, then replaced in the next merge.
- [ae7d94a1](https://github.com/Graine25/rexglue-sdk/commit/ae7d94a1) (cp-async) rebuilt both pipeline caches on that track's async design. Async creation is used only when the draw may be skipped (queries) and `IsAsyncPipelineCreationAllowed` agrees (memexport). A queued pipeline is waited for by handle when the draw may not be skipped, or with `async_expedite` on a memexport draw. Without expedite, a memexport draw drains the whole queue.
- The same merge made the shader translators of every thread take the memexport settings (`memexport_unknown_streams`, `memexport_console_conversion`). On Vulkan, a draw that must not be skipped never defers its shader translation.
- [4d2ac2ed](https://github.com/Graine25/rexglue-sdk/commit/4d2ac2ed) (shaders) was checked so that the float16 extended range and the memexport console conversion coexist in both translators.
- At the final check, the scopeless `docs:` subjects of this track became `docs(gpu):`, and an empty fixup commit was dropped. This changed the hashes of this track from [608dd24a](https://github.com/Graine25/rexglue-sdk/commit/608dd24a) on, and the merge hashes. The hashes on this page are the ones on `phase3/all`.
