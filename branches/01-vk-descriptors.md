# perf/vk-descriptors

Items #6, #7, #26 and #27. Goal: cut per-draw and per-load Vulkan descriptor set allocations and writes.

## What it does

On the base, the Vulkan backend writes a new texture descriptor set for every textured draw. It writes a new constants set whenever any constant buffer is dirty. Every texture load and every unscaled resolve also gets its own transient storage-buffer set.

This branch keeps texture sets while their views, samplers and layouts match, for the length of one submission. It binds the guest constant buffers as dynamic uniform buffers, so a new offset in the same page only needs a rebind. It adds one persistent descriptor over all of shared memory for unscaled loads and resolves. Last, it skips the `UseSampler` map lookup for slots whose parameters did not change in the current submission.

The branch is stacked on `bench/gpu-measurement` (PR #736), because the verdict counters exist only there.

## Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

| Item | Edge commit | What was taken |
|---|---|---|
| #6 (C1) | [e2da4c116](https://github.com/has207/xenia-edge/commit/e2da4c116112880e97b447d28477407f944e0036) [Vulkan] Reuse texture/sampler descriptor sets across draws | Same goal, not ported. Different design: validity is scoped to the submission here. |
| #7 (C3) | [bfca9b2d9](https://github.com/has207/xenia-edge/commit/bfca9b2d977f3914efc8a6a22b2abf5481e3b04d) [Vulkan] Bind the guest constant buffers as dynamic uniform buffers | Used as a lead, adapted. |
| #26 (C4, C5) | [ecdd3d4fb](https://github.com/has207/xenia-edge/commit/ecdd3d4fbbc824e735f08b90d70f319917601dbc) and its re-commit [710102115](https://github.com/has207/xenia-edge/commit/710102115028e4b51acb551655abd6b3a9042e29) [Vulkan] Bind shared memory persistently for texture loads and resolves | The approach, adapted. As there, the set lives in the texture cache. |
| #27 (C6) | none (new here) | - |

Details:

- #6: edge keeps a set while the shader is unchanged, the texture cache reports no changed fetch constant in use, and the samplers are equal. Its sets stay valid for the whole frame. This branch compares the image infos themselves, needs no texture cache hook, and keeps sets only within one submission.
- #7: taken were the constant buffer request lambda and the constants check in the bind loop, renamed to rexglue names. The `DynamicConstantBindings` helper and its test are new here.
- C2 (a prep refactor) has no edge counterpart.

## Commits

| Step | SHA | Subject |
|---|---|---|
| C1 | 971c2a2f | perf(gpu): keep Vulkan texture descriptor sets while their views and samplers match |
| C2 | 7bcb3586 | refactor(gpu): allocate Vulkan single transient descriptors from the storage buffer allocator only |
| C3 | df88a938 | perf(gpu): bind the Vulkan guest constant buffers as dynamic uniform buffers |
| C4 | 6bd602d3 | perf(gpu): read Vulkan texture loads through one descriptor over all of shared memory |
| C5 | 65d9598f | perf(gpu): write Vulkan resolves through the whole shared memory descriptor |
| C6 | b276bbcd | perf(gpu): skip the Vulkan sampler lookup for samplers unchanged within a submission |

The base is 9c4591aa, the tip of `bench/gpu-measurement`.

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
- Each case comes in the commit it serves. Its parent has no rows for it, so an A/B across that commit gives `rerun (0 vs 5)`.
- Read the cases within one build instead. C1 and C3: absolute ns against the case baseline. C6: `4 memo hits` against `4 unordered_map<u32> finds` in the same run.
- For a regression check, compare the commit that adds a case with the tip. Example: `971c2a2f` against `b276bbcd` with `--filter "Vulkan texture descriptor reuse"`.
- A paragraph after the GPU Cases table in `running-benchmarks.md` (added in 971c2a2f) says the same.
- On Windows, each commit builds and passes `[gpu][vulkan]` on its own, and the full unit run passes at the tip in both orders.
- The tests cover the helpers only. The driver changes are covered only by end-to-end runs, which have not happened yet.

## Review focus

- `vulkan/command_processor.cpp`, `UpdateBindings`: image infos are now built on every draw. The value and bound bits are cleared from the match result. A wrong bit order here means a stale set.
- `vulkan/command_processor.cpp`, `BeginSubmission`: the safety of #6 rests on clearing kept texture sets at every new submission, including the sampler-overflow retry path.
- `vulkan/command_processor.cpp`, the bind loop: dynamic offsets must be passed exactly when a bind run covers the constants set. A wrong count is a validation error or wrong constants.
- `vulkan/texture_cache.cpp` and `vulkan/render_target_cache.cpp`: `guest_offset` and `dest_base` are now absolute on the whole-buffer path. Reads past a texture's end now see guest memory, and resolve writes past their range now reach shared memory, as on D3D12.
- `IssueDraw` sampler loop: the vector is resized after the null-shader check, so its size must still equal the binding count that `UpdateBindings` uses.

## Benchmark on Mac and Linux

All six commits change only Vulkan code. None is D3D12-only or Windows-only, so every item can be measured on macOS (MoltenVK) and Linux. The Mac (M2) runs the host render target path only (`render_target_path=fbo`). On Linux, also run FSI if the driver offers fragment shader interlock.

| Step | A | B |
|---|---|---|
| C1 | 9c4591aa | 971c2a2f |
| C2 | 971c2a2f | 7bcb3586 |
| C3 | 7bcb3586 | df88a938 |
| C4 | df88a938 | 6bd602d3 |
| C5 | 6bd602d3 | 65d9598f |
| C6 | 65d9598f | b276bbcd |

1. Pre-check each machine:
   ```
   vulkaninfo | grep -E "maxStorageBufferRange|maxDescriptorSetUniformBuffersDynamic|minUniformBufferOffsetAlignment"
   ```
   `maxStorageBufferRange` must be at least 536870912. Below that, C4 and C5 silently fall back to transient sets, and their verdicts measure nothing. `maxDescriptorSetUniformBuffersDynamic` must be at least 5 (the spec minimum is 8, so this always holds).
2. Make one worktree per commit in the table, plus the base 9c4591aa. In each, run `cmake --fresh --preset mac-arm64` (or `linux-amd64`).
3. Correctness first, at the tip (b276bbcd). Build `unit_tests` in Release and run `unit_tests "[gpu][vulkan]"`. Expect 16 cases (13 unit, 3 benchmark) and 52 assertions to pass.
4. CPU cases, Release, tip only. Configure with `-DREXTEST_BENCHMARK_FILTER="[vulkan][benchmark]"`. Then run this 5 times:
   ```
   cmake --build out/build/<preset> --config Release --target rextest_benchmark_all
   ```
   - "Vulkan texture descriptor reuse check" (C1): rows "16 matching infos", "16 infos, last differs" and "Keep of 16 infos", against the baseline.
   - "Vulkan constant buffer binding update" (C3): "5 updates, new offsets only" and "5 updates, new page".
   - "Vulkan sampler reuse check" (C6): "4 memo hits" against "4 unordered_map<u32> finds".

   An A/B gives `rerun (0 vs 5)` here, because each case is new in its own commit. Read them inside one build and report the ns values. On the Mac, keep the 100 ms warmup.
5. End-to-end runs use RelWithDebInfo. A Release build writes no counters CSV.
   - Use the launch settings from the docs plus `--gpu.driver=vulkan --gpu.vulkan.render_target_path=fbo`.
   - Keep resolution scale at 1. C4 and C5 only cover unscaled work.
   - Run 5 A and 5 B, alternating, with 15 s idle between runs. Leave Tracy off.
   - Use the same scene for every pair.
   - On the Mac: plug in, turn Low Power Mode off, and check `pmset -g therm` before each run.
6. C1, on a textured scene:
   ```
   bench_compare.py counters --target texture_descriptor_sets_written --target descriptor_writes
   ```
   Expect both medians to drop, and a frame_time verdict of "no regression" or "faster".
7. C2: `--metric median:transient_descriptor_sets`. Expect no change and "no regression".
8. C3:
   ```
   --target constants_descriptor_sets_written --target descriptor_writes
   --metric total:constants_descriptor_sets_written --metric total:draw_calls
   ```
   For each run, divide the constants_descriptor_sets_written total by the draw_calls total by hand. The ratio must drop from A to B.
9. C4:
   ```
   --target transient_descriptor_sets
   --metric median:transient_descriptor_sets --metric total:transient_descriptor_sets
   --metric total:draw_calls --metric total:textures_loaded --metric total:texture_load_bytes
   ```
   Check by hand that total transient_descriptor_sets divided by total draw_calls drops. The textures_loaded and texture_load_bytes totals must be equal between A and B. If the windowed textures_loaded median is not 0, add `--workload textures_loaded --workload texture_load_bytes`.
10. C5, on a scene with resolves: `--target transient_descriptor_sets`, judged on the windowed median. The drop should equal the unscaled resolves per frame. There is no resolve counter. To check the size of the drop, count the Resolve zone in one separate Tracy capture, never mixed into the timed runs.
11. C6: use the same scene, preferably one with many textured draws, plus one scene with vertex-only draws. There is no counter, so judge frame_time_us only. Expect at most "no regression" on Mac and Linux: the skipped find is cheap with the libc++ and libstdc++ identity hash. Use the hit-against-find ratio from step 4 as the evidence.
12. Run the tip once with `VK_LAYER_KHRONOS_validation` (on the Mac, the Vulkan SDK layer over MoltenVK). There must be no errors about dynamic offset count or alignment, destroyed handles in a kept set, or vertex-only draws.
13. Send back the rextest CSVs, each counters.csv with its .info file, and the bench_compare output for each pair. Note any device where step 1 showed `maxStorageBufferRange` below 512 MiB.

## Still open

- **Mac and Linux:** the branch has only been built on Windows (clang-cl, MSVC STL). Besides project and Catch2 headers, the new helpers and tests use only `<cstddef>`, `<vector>`, `<array>`, `<unordered_map>` and `<utility>`, with no platform-specific APIs. macOS arm64 (Apple clang, libc++, MoltenVK) and Linux x64 (clang, libstdc++) still have to confirm that `unit_tests` and the Vulkan driver compile, and that `[gpu][vulkan]` passes.
- **Measurements:** there are no end-to-end runs yet, so every commit still needs its counter verdicts. C6 is dropped unless its frame time comes out "faster". The `[gpu][vulkan][benchmark]` cases are read within one build, not with an A/B across the commit that adds them.
- **Validation:** the validation layer run and the A==B captures have not been done. They must check dynamic offset counts and alignment, that no kept set holds a destroyed handle, and vertex-only draws.
- **Maintainer decisions:** the maintainer's OK for the command processor edits (C1, C2, C3, C6); submission-scoped validity; reads and writes past range for #26; the float-constant range policy; and how to credit the edge commit authors in the PR text.
- **Bench PR:** #736 is still not merged. After it merges, rebase onto development, then open the PR.
- **Small storage range:** devices with `maxStorageBufferRange` below 512 MiB use the transient-set fallback, which has not been tested on real hardware. This may matter on MoltenVK.
