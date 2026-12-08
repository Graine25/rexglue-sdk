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

The cache reads the setting once and passes that value to both the key and the compute. Vulkan uses it with no invalidation. D3D12 switches to the shared cache and invalidates it when a submission opens. A new counter, `host_viewport_recomputed`, counts misses. It counts on Vulkan from its own commit, and on D3D12 from the last commit.

## Commits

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

Benchmarks are in `draw_path_benchmark_test.cpp`: a baseline, per-draw compute, a cache hit and alternating keys.

Mutation checks were done. Dropping the depth format and the half pixel offset flag from the key fails the sweep and guard tests. Passing a constant setting value to the compute fails the randomized test.

## Review focus

- `draw_state.cpp`, `MakeHostViewportKey`: correctness rests on the key being complete, because Vulkan never invalidates. Any future read added to `ComputeHostViewport` must extend the key. The sweep should catch a missed one, but only for inputs the three bases exercise.
- `draw_state.cpp`, `HostViewportCache::Get`: the setting is read once and shared by the key and the compute. Check that no path still reads it twice.
- `vulkan/command_processor.cpp`, `IssueDraw`: the arguments must match the old call exactly. Also confirm no input outside the key can change between draws. The render target path, float24 mode and scale are fixed at init, and they are keyed anyway.
- `d3d12/command_processor.cpp/.h`: the old key is removed. The key now holds only `z_enable`, not the full depth control, so depth func and stencil changes no longer cause misses. Depth format and setting changes now do miss, which fixes F2/F2b. This is a behavior change on D3D12.
- `running-benchmarks.md`: the counter row says "both drivers", which is only true with the last commit.

## Still open

- No Release A/B has been run yet. Only a RelWithDebInfo smoke run of the microbenchmarks exists: about 15 ns per draw computed, 8 ns per cache hit, 27 ns with alternating keys. These are not a verdict.
- Microbenchmark A/B: A = 5847522c, B = b3a5d35c. The cache cases do not exist at A, so their verdict is the ratio to "GetHostViewport on every draw" inside the B run.
- End to end on Vulkan host RT: A = 23b63c0f, B = b3a5d35c. Needs an A/B on the XDK samples on the Windows measurement machine. The Steam Deck run is optional.
- D3D12: A = b3a5d35c, B = f965ab7c, checking for no regression. D3D12 has no counter values at A, so only frame time compares.
- Expected gain is small, roughly (per-draw minus hit) times draw calls. It may sit under frame-time noise.
- Maintainer decisions:
  - Agreement for the Vulkan command processor edits (counter and cache).
  - Agreement for the D3D12 edits.
  - Whether F2/F2b land through the last commit here or through a separate fix PR (that PR could not have a unit test).
  - Whether the Vulkan change is worth it if the gain is under about 0.05 ms per frame.
- Linux and macOS: unit tests and microbenchmarks have not been run. Windows unit_tests pass in declaration order and with seed 1. clang-format and clang-tidy are clean.
- Known base issue, not from this branch: with some random seeds, two cases in `tests/unit/base/counter_test.cpp` fail. They run after a case that fills the 64-slot counter table, so the failure depends on test order.
