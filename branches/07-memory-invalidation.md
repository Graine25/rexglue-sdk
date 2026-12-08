# perf/memory-invalidation

Items #20 and #25: make CPU write invalidation of shared memory exact as an option, and stop the kernel from missing writes to physical pages that were never armed.

## What it does

On a CPU write fault, `SharedMemory::OnPhysicalWrite` widens the range to the nearest GPU-written pages in its 64-page block. Every watch in that window fires and every page in it re-uploads. A new setting, `gpu.xenos.exact_write_invalidation`, makes a fault invalidate only the pages it wrote. The setting is off by default and needs a restart. A new counter, `shared_memory_write_faults`, counts the CPU write faults that reach shared memory, so the cost can be measured.

The kernel half is a correctness fix that applies at default settings. Before this branch, a page that was read only when it became valid had no watch. If that page was later made writable, decommitted or released and then rewritten, the listeners never ran. Textures and index conversions then stayed stale, and the frame-end refresh does not fix them.

Decommit and Release now call the listeners even for unwatched pages. Protect to writable now arms pages that were watched while not writable, so GPU-written data in them stays valid until a real CPU write. CopyToPhysical calls the listeners for those pages too. Protect to Read|WriteCombine now counts as writable.

## Commits

| SHA | Subject |
|---|---|
| cacefa3c | feat(gpu): count the CPU write faults that reach shared memory |
| d3413994 | perf(gpu): let shared memory invalidate only the pages a CPU write touches |
| 95e8d0d8 | test(gpu): time a watched block write with exact invalidation |
| 184623cd | feat(gpu): add the gpu.xenos.exact_write_invalidation setting |
| e4b392fd | test(kernel): time physical heap protect, decommit and release with an invalidation callback |
| d4e7c808 | fix(kernel): invalidate a physical range protected to write-combine |
| 30ffa3ed | fix(kernel): invalidate unwatched pages on a physical decommit and release |
| 92ec6375 | fix(kernel): keep watched host pages read only when a protect makes their page writable |
| fd91c3d0 | fix(kernel): arm a page watched while not writable when a protect makes it writable |
| e2b2e51f | fix(kernel): call the write listeners for a copy to physical pages watched while not writable |

## Differs from the plan

- The write-combine condition is `ToPageAccess(protect) == kReadWrite`, not a bit test. WriteCombine without Read maps to no access, so it does not invalidate.
- Decommit and Release invalidate unwatched pages, but Protect does not. In the first version, Protect invalidated unwatched pages, and that dropped resolve and memexport output in read-only ranges. Protect now arms those pages instead (fd91c3d0).
- 92ec6375 was not in the plan. It makes `ProtectLocked` keep watched host pages read only, so a page armed by fd91c3d0 is never host RW, not even for a moment. It also fixes an older bug: the other watched host pages of a 64 KiB guest page, outside the protected bytes, became RW.
- e2b2e51f was not in the plan. CopyToPhysical was a blind spot found in review.
- The title context tests use a 64 KiB block in the 0xA0000000 view. The planned system heap block lands in the 0xE0000000 view, whose 0x1000 host offset breaks host page alignment on 16 KiB hosts.
- Nothing was skipped.

## Tests

- GPU: a fault widens to GPU-written pages unless exact invalidation is on. GPU-written data in a read-only range stays valid after a protect to RW and is dropped on the next CPU write.
- Heap: write-combine protect with and without Read, decommit and release of unwatched ranges, other watched host pages staying read only, and arming on protect to RW.
- Title context: protect arming through the real kernel, and a copy that calls the listeners once and then calls nothing on a second copy.
- Benchmarks: an exact-invalidation row for shared memory and three heap callback rows.
- The new tests for 92ec6375, fd91c3d0 and e2b2e51f were confirmed to fail on each parent commit.
- Full unit_tests pass on Windows x64 at e2b2e51f, in declared and random order. Format and lint checks are clean.

## Review focus

- `src/kernel/memory.cpp`, `BaseHeap::ProtectLocked`: the large-page path now protects per host page and merges runs. It applies to every heap whose pages are at least a host page. A protect to RW makes one virtual `IsHostPageWriteWatched` call per host page. `old_protect` comes from the first run only.
- `src/kernel/memory.cpp`, `PhysicalHeap::Protect` and `ArmPendingWatchesLocked`: arming before the host protect is what keeps armed pages read only. Check the lock order against the fault handler.
- `src/kernel/memory.cpp`, `EnableAccessCallbacks`: the new `notify_on_write_enable` bit is set here, on all hosts, for committed read-only or no-access pages. Small-page views now read `GetHostPageGuestAccess`. That switch only matters on 16 KiB hosts.
- `src/kernel/memory.cpp`, `TriggerCallbacksLocked`: the early return now depends on `invalidate_unwatched` and on a listener being registered. Unprotect runs only when something is watched, the pending bit is cleared with the watch, and it returns `any_watched`.
- `include/rex/kernel/heap.h` and `include/rex/guest.h`: these are public header changes, and the listener doc contract changes.

## Still open

- No measurements have been run. The #20 A/B (refresh on, then refresh off), the Catch2 comparisons, and the #25 correctness and no-regression gates still need an A/B on the XDK samples, on Windows and the Mac host.
- The setting wiring is not checked end to end. The new counter has no behaviour test because perf counters compile out in unit tests, so it needs a counters CSV smoke run.
- The heap benchmark rows were not rerun after 92ec6375, which adds the per-host-page call above.
- Mac: there has been no unit test run on a 16 KiB host. The whole small-page arming path is untested there.
- A manual test app with texture, index buffer and GPU-written cases has not been built.
- Maintainer decisions:
  - Setting, cap or removal, and the default.
  - Whether a kernel change belongs in this phase, and who flips the refresh default.
  - Whether #25 should go first as its own PR.
  - Whether Protect should arm watched pages too.
  - Whether AllocFixed recommit should invalidate.
- Known limits:
  - Watched pages still drop GPU-written data on protect to RW.
  - A stale pending bit can remain when no listener is registered.
  - A failed host protect after arming can leave one spurious arm.
  - Remaining blind spots: XMA output through the physical membase, `GetWritablePhysicalSpan` writers, Alloc of pages watched while uncommitted, and AllocFixed recommit.
- Nothing is pushed yet. The branch sits on the GPU measurement branch, whose PR is still pending.
