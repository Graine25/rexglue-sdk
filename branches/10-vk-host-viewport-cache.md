# perf/vk-host-viewport-cache

Plan item #15. Goal: stop Vulkan from computing the host viewport on every draw, and close two gaps in the D3D12 viewport cache key.

## What it does

Vulkan calls `draw_state::GetHostViewport` on every draw with no cache. D3D12 already caches the result, but its key leaves out two inputs:

- F2: `RB_DEPTH_INFO.depth_format`.
- F2b: the `half_pixel_offset` setting.

So on D3D12 a D24S8 to D24FS8 switch, or a toggle of the setting, can reuse a stale viewport until the next submission.

The branch adds a device-free `HostViewportKey` and `HostViewportCache` in `draw_state`. The key holds every input `GetHostViewport` reads:

- the clip, VTE, SC mode, VTX and window offset registers;
- the six VPORT registers;
- the depth format;
- the scales and the maxima;
- the five bool arguments, the setting and the `z_enable` bit, packed as 7 flag bits.

The cache reads the setting once and passes that value to both the key and the compute. Vulkan uses it with no invalidation. D3D12 switches to the shared cache and invalidates it when a submission opens.

A new counter, `host_viewport_recomputed`, counts misses. Vulkan counts from 23b63c0f. D3D12 counts from f965ab7c.

## Xenia edge origin

Edge commits are listed for reference only. They are not credited in the commit messages.

| Item | Edge commit | What was taken |
|---|---|---|
| #15 | [b308af27c](https://github.com/has207/xenia-edge/commit/b308af27c) [Vulkan] Cache host viewport info across draws | The idea only (adapted). Edge compares canary's `GetViewportInfoArgs`. rexglue has no args struct, so the key is built from what `GetHostViewport` reads. |

The D3D12 key fix (F2/F2b) has no edge commit. It is new here.

## Commits

Base: 9c4591aa.

| SHA | Subject |
|---|---|
| 5847522c | test(gpu): benchmark computing the host viewport of a draw |
| 23b63c0f | feat(gpu): count host viewport recomputations |
| 7e6fe84c | feat(gpu): add a host viewport key with every input GetHostViewport reads |
| b4189a0f | feat(gpu): reuse the previous host viewport when its key is unchanged |
| b3a5d35c | perf(gpu): reuse the host viewport between Vulkan draws |
| f965ab7c | fix(gpu): key the D3D12 host viewport cache on every input of the viewport |

## Differs from the plan

- The plan made the D3D12 commit (f965ab7c) optional. It was built anyway and kept last, so it can be dropped cleanly. If it is dropped, the docs row goes back to "GPU, Vulkan".
- The test compares outputs with `std::bit_cast` to a 48-byte array, not `memcmp`. clang-tidy flags `memcmp` on a float struct. The comparison is still byte-exact.
- The "every field matters" check covers every key word and all 7 flag bits.
- The randomized test changes at most one input per iteration, so keys repeat. It checks for more than 100 key changes, so it cannot pass trivially.
- The fixed test seed has a NOLINT with a reason.
- Nothing was skipped.

## Tests

All new tests are in `tests/unit/gpu/draw_state_test.cpp`.

- Key sweep from three bases (D24S8; D24FS8 with non-float24-exact Z; reversed Z). It flips every bit of each keyed register, of RB_DEPTH_INFO and of the depth control argument, plus each bool, the setting, the scales and the maxima. Any change in the output bytes must change the key.
- Named guards for F2 (depth format), F2b (half pixel offset), the two float24 bools and allow_reverse_z.
- A depth base change, or a depth control bit other than z_enable, must keep the key.
- Randomized test (fixed seed, 2000 iterations): a cache hit is bit-identical to a direct `GetHostViewport`. Recomputes equal key changes + 1.
- A separate case checks that `Invalidate()` forces a recompute.

Benchmarks are in `tests/unit/gpu/draw_path_benchmark_test.cpp`, case "Computing the host viewport of a draw": a baseline, per-draw compute, a cache hit and alternating keys.

Mutation checks were done:

- Dropping the depth format and the half pixel offset flag from the key fails the sweep and guard tests.
- Passing a constant setting value to the compute fails the randomized test.

Windows unit_tests pass in declaration order and with seed 1. clang-format and clang-tidy are clean.

## Review focus

- `draw_state.cpp`, `MakeHostViewportKey`: correctness rests on the key being complete, because Vulkan never invalidates. Any future read added to `ComputeHostViewport` must extend the key. The sweep should catch a missed one, but only for inputs the three bases exercise.
- `draw_state.cpp`, `HostViewportCache::Get`: the setting is read once and shared by the key and the compute. Check that no path still reads it twice.
- `vulkan/command_processor.cpp`, `IssueDraw`: the arguments must match the old call exactly. Also confirm no input outside the key can change between draws. The render target path, float24 mode and scale are fixed at init, and they are keyed anyway.
- `d3d12/command_processor.cpp/.h`: the old key is removed. The key now holds only `z_enable`, not the full depth control, so depth func and stencil changes no longer cause misses. Depth format and setting changes now do miss, which fixes F2/F2b. This is a behavior change on D3D12.
- `running-benchmarks.md`: the counter row says "both drivers", which is only true with the last commit.

## Benchmark on Mac and Linux

Base 9c4591aa. Commits:

- 5847522c bench case
- 23b63c0f counter (Vulkan)
- 7e6fe84c key
- b4189a0f cache
- b3a5d35c Vulkan uses the cache
- f965ab7c D3D12 (Windows only)

Presets: `mac-arm64` on Mac, `linux-amd64` on Linux.

1. **Correctness first** (head f965ab7c, both systems). Build unit_tests and run:
   `unit_tests "[draw_state]" --benchmark-samples 1 --benchmark-warmup-time 0`
   Expect the 5 new key/cache cases and the bench case to pass. Also run `unit_tests "[perf]" --order decl`. That covers the counter tests. Its base counter suite has a known order-dependent failure with some random seeds.

2. **Microbenchmark**, A = 5847522c, B = b3a5d35c. Use one worktree per commit. Configure each with:
   `cmake --fresh --preset <preset> -DREXTEST_BENCHMARK_FILTER="[draw_state][benchmark]"`
   This selects only "Computing the host viewport of a draw". Then build:
   `cmake --build out/build/<preset> --config Release --target rextest_benchmark_all`
   Run A, B, A, B... until each side has 5 runs.

3. **Compare**:
   `python tools/bench_compare.py rextest --a "<A>/out/build/<preset>/rextest/rextest-benchmark-5847522*-Release-*.csv" --b "<B>/out/build/<preset>/rextest/rextest-benchmark-b3a5d35*-Release-*.csv"`
   - "GetHostViewport on every draw" is on both sides and must say "no regression". At B it is a wrapper.
   - "HostViewportCache::Get with an unchanged key" and "HostViewportCache::Get with alternating keys" exist only at B. The script warns that A lacks them. Judge them inside B against "GetHostViewport on every draw":
     - unchanged key should be well under every-draw (Windows smoke run: about 8 ns vs 15 ns);
     - alternating keys is the miss cost (about 27 ns).
   - "baseline: an empty loop body" must stay flat.

4. **Hit rate end to end** (Vulkan: MoltenVK on Mac, native on Linux). A = 23b63c0f, where the counter counts every draw. B = b3a5d35c. Build both with `--config RelWithDebInfo`, because Release writes no counters CSV. Run the same title with the same settings on each build. Leave `half_pixel_offset` at its default. Flags:
   `--perf.counters_csv=<run dir>/counters.csv --perf.exit_after_seconds=60 --perf.exit_after_frames=<large>`
   Do 5 alternating runs per side.

5. **Compare**:
   `python tools/bench_compare.py counters --a "<A runs>/*/counters.csv" --b "<B runs>/*/counters.csv" --metric total:host_viewport_recomputed --metric median:host_viewport_recomputed`
   - At A, `host_viewport_recomputed` should match `draw_calls`. It can be slightly higher, because a draw that fails after the viewport step still counts.
   - At B it should be far lower. That is the hit rate.
   - Frame time should say "no regression". The gain is about (every-draw ns minus hit ns) x (draw_calls minus host_viewport_recomputed) per frame. That is a few microseconds, likely under noise.

6. Do not use 5847522c as A for counters. The counter does not exist there.

7. **Not measurable on Mac/Linux**: f965ab7c (D3D12 key fix, F2/F2b, D3D12 counting). On Mac/Linux it changes only D3D12 files and a docs row, so its Vulkan build equals b3a5d35c. Its A/B (A = b3a5d35c, B = f965ab7c, frame time only) is Windows only. 7e6fe84c and b4189a0f change no driver behavior. Step 1 and the B-side cache rows of step 3 cover them.

## Still open

- Measurements: no Release A/B yet. The only numbers are a RelWithDebInfo smoke run (about 15 ns computed, 8 ns hit, 27 ns alternating), which settles nothing.
  - Microbenchmark A/B: A = 5847522c, B = b3a5d35c.
  - Vulkan end to end: A = 23b63c0f, B = b3a5d35c, on a title.
  - D3D12 no-regression check: A = b3a5d35c, B = f965ab7c.
- macOS arm64 (Apple clang, libc++) and Linux x64 (clang, libstdc++): unit_tests and microbenchmarks have not been built or run. The new code uses only standard C++20: `std::bit_cast` from `<bit>`, defaulted `operator==`, `std::mt19937` and `std::array`, with no platform APIs. Both platforms still need to confirm it compiles, and that the byte-exact `bit_cast` of `HostViewport` to a 48-byte array holds under their ABIs.
- Maintainer decisions:
  - Agreement for the Vulkan and D3D12 command processor edits.
  - Whether F2/F2b land through f965ab7c or a separate fix PR.
  - Whether the Vulkan change is worth it if the gain is under about 0.05 ms per frame.
- PR credit: the PR text should credit Xenia edge b308af27c for the idea. The wording is the maintainer's call.
- Known base issue, not from this branch: two `tests/unit/base/counter_test.cpp` cases fail with some random seeds, because the outcome depends on test order.
