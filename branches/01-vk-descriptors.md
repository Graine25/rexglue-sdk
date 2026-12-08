# perf/vk-descriptors

Items #6, #7, #26 and #27. Goal: cut per-draw and per-load Vulkan descriptor set allocations and writes.

## What it does

Today the Vulkan backend writes a new texture descriptor set for every textured draw. It writes a new constants set whenever any constant buffer is dirty. Every texture load and every unscaled resolve also gets its own transient storage-buffer set.

This branch keeps texture sets while their views, samplers and layouts match, for the length of one submission. It binds the guest constant buffers as dynamic uniform buffers, so a new offset in the same page only needs a rebind. It adds one persistent descriptor over all of shared memory for unscaled loads and resolves. Last, it skips the `UseSampler` map lookup for slots whose parameters did not change in the current submission.

The branch is stacked on `bench/gpu-measurement` (PR #736), because the verdict counters exist only there.

## Commits

| SHA | Subject |
|---|---|
| d1b6f875 | perf(gpu): keep Vulkan texture descriptor sets while their views and samplers match |
| 3ebf3247 | refactor(gpu): allocate Vulkan single transient descriptors from the storage buffer allocator only |
| 7661a97c | perf(gpu): bind the Vulkan guest constant buffers as dynamic uniform buffers |
| 36e88629 | perf(gpu): read Vulkan texture loads through one descriptor over all of shared memory |
| 0d3d0717 | perf(gpu): write Vulkan resolves through the whole shared memory descriptor |
| f87ba699 | perf(gpu): skip the Vulkan sampler lookup for samplers unchanged within a submission |

## Differs from the plan

- Nothing was skipped. All six planned commits are in.
- #6: validity is scoped to the submission, not a texture-destruction generation counter. A counter would miss Vulkan sampler eviction, which can free a handle that a new sampler then reuses. So `pipeline/texture/cache.*` is untouched.
- #6: `current_graphics_descriptor_set_values_up_to_date_` is now initialized to 0. The new clear in `BeginSubmission` can run before the first frame open sets it.
- #7: there is no local "offset changed" flag. The `set_constant_buffer` lambda clears the bits at each update: the value bit on a rewrite, the bound bit on an offset change. With a flag, a later failed Request could lose a needed rebind.
- #7: the allocator keeps its old name. Only the pool size constant was renamed.
- #26: the whole-buffer load path repeats the existing range check against the shared memory size.
- #27: `GetSamplerParameters` still runs on every draw, because it reads registers. Only the `UseSampler` lookup is skipped.

## Tests

- New header-only helpers, each with a unit test file: texture set match and keep (5 cases), dynamic constant bindings (4), shared memory descriptor rules (2), sampler memo (2).
- Three new `[gpu][vulkan][benchmark]` cases, each with a row in `running-benchmarks.md`.
- The full unit run passes. The tests cover the helpers only. The driver changes are covered only by end-to-end runs, which have not happened yet.

## Review focus

- `vulkan/command_processor.cpp`, `UpdateBindings`: image infos are now built on every draw. The value and bound bits are cleared from the match result. A wrong bit order here means a stale set.
- `vulkan/command_processor.cpp`, `BeginSubmission`: the safety of #6 rests on clearing kept texture sets at every new submission, including the sampler-overflow retry path.
- `vulkan/command_processor.cpp`, the bind loop: dynamic offsets must be passed exactly when a bind run covers the constants set. A wrong count is a validation error or wrong constants.
- `vulkan/texture_cache.cpp` and `vulkan/render_target_cache.cpp`: `guest_offset` and `dest_base` are now absolute on the whole-buffer path. Reads past a texture's end now see guest memory, and resolve writes past their range now reach shared memory, as on D3D12.
- `IssueDraw` sampler loop: the vector is resized after the null-shader check, so its size must still equal the binding count that `UpdateBindings` uses.

## Still open

- No end-to-end measurements yet. Each commit needs an A/B on the XDK samples on the RTX 3050 and 5700 XT, under host RT and FSI, using the counters named in each commit.
- #27 stays only if its frame-time verdict is "faster". Otherwise drop it.
- No validation-layer run or A==B captures yet. These must check dynamic offset counts and alignment, no destroyed handle in a kept set, and vertex-only draws.
- Maintainer decisions: OK for the command processor edits (#6, #7, #27); submission-scoped validity; reads and writes past range for #26; the float-constant range policy for #7.
- The bench PR is not merged. Rebase onto development after it merges, then open the PR.
- No Mac or Deck runner yet. Linux and macOS builds are not validated.
- Devices with `maxStorageBufferRange` below 512 MB fall back to transient sets. That path is not tested on real hardware.
