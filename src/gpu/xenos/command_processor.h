/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <unordered_map>
#include <vector>

#include <rex/math.h>
#include <rex/memory/stream.h>
#include <rex/xenos/register.h>

#include <rex/xenos/state.h>
#include "gpu/xenos/xenos_zpd_report.h"

#include <rex/memory.h>
#include "gpu/xenos/host/presenter.h"
#include <bit>
#include <thread>
#include <rex/logging/log_category.h>
#include <rex/setting.h>
#include <rex/types.h>
#include <rex/xenos/format.h>
#include <rex/xenos/packet.h>
#include <rex/guest.h>
#include <rex/title.h>
#include <rex/platform/thread.h>
#include <rex/utility.h>
#include <rex/platform/sync.h>
#include "gpu/xenos/physical_memory.h"
#include "gpu/xenos/xenos_export.h"

namespace rex::gpu {

// Occlusion queries - ZPD report mode.
enum class ZPDMode {
  kFake,     // Fake counter walk, no real GPU queries (fake)
  kFast,     // Real queries, speculative writes biased visible (fast)
  kFastAlt,  // Fast, but replays cached zero deltas too (fast-alt)
  kStrict,   // Real queries, waits before writeback (strict)
};

// Shared pool capacity for D3D12 and Vulkan.
constexpr u32 kQueryPoolCapacity = 8192;

// Contiguous range of query indices for batched resolve/copy operations.
struct ResolveRange {
  u32 start;
  u32 count;
};

// Clock backstop for strict retire, triggered on the first failed guest wait.
constexpr u64 kStrictZPDRetireDeadlineMs = 2;
// The fast modes only need to keep queue growth in check.
constexpr u64 kFastZPDRetireDeadlineMs = 250;

// Cap for the fast-mode cached delta map.  Games reuse a small set of report
// addresses so this should never be hit, but prevents unbounded growth if a
// title cycles through unique addresses.  Clearing the cache has no
// correctness impact — it only removes speculative writeback hints.
constexpr size_t kFastZPDCacheMaxEntries = 1024;

class GraphicsSettings;
class Shader;
class XenosGraphicsDriverBase;
class XenosSettings;

struct SwapState {
  // Lock must be held when changing data in this structure.
  std::mutex mutex;
  // Dimensions of the framebuffer textures. Should match window size.
  u32 width = 0;
  u32 height = 0;
  // Current front buffer, being drawn to the screen.
  uintptr_t front_buffer_texture = 0;
  // Current back buffer, being updated by the CP.
  uintptr_t back_buffer_texture = 0;
  // Backend data
  void* backend_data = nullptr;
  // Whether the back buffer is dirty and a swap is pending.
  bool pending = false;
};

enum class SwapMode {
  kNormal,
  kIgnored,
};

enum class GammaRampType {
  kUnknown = 0,
  kTable,
  kPWL,
};

class REX_GPU_XENOS_API CommandProcessor : public rex::NonCopyable {
 public:
  using ReportHandle = u32;
  static constexpr ReportHandle kInvalidReportHandle = 0;

 protected:
  memory::RingBuffer reader_;  // chrispy: instead of having ringbuffer on stack, have it near
                               // the start of the class so we can access it via rel8. This
                               // also reduces the number of params we need to pass
  // Converts the reader's host pointer (+ offset) to a guest physical address.
  u32 GuestReadPtrOffset(i32 offset = 0) const;

 public:
  enum class SwapPostEffect {
    kNone,
    kFXAA,
    kFXAAExtreme,
  };

  CommandProcessor(XenosGraphicsDriverBase* graphics_system, const TitleInfo& info,
                   IPhysicalMemory& memory, IPhysicalWriteWatch& watch,
                   IGuestInterrupts& interrupts);
  virtual ~CommandProcessor();

  const XenosSettings& GetXenosSettings() const;
  /** The gpu settings, from the graphics system the driver is connected to. */
  const GraphicsSettings& GetGraphicsSettings() const;
  XenosGraphicsDriverBase& GetGraphicsDriver() const { return *graphics_system_; }

  u32 counter() const { return counter_; }
  void IncrementCounter() {
    CallInThread([this] { counter_++; });
  }

  Shader* GetActiveVertexShader() const { return active_vertex_shader_; }
  Shader* GetActivePixelShader() const { return active_pixel_shader_; }
  u32 active_vertex_shader_ucode_address() const { return active_vertex_shader_ucode_address_; }

  virtual bool Initialize();
  virtual void Shutdown();

  XenosGraphicsDriverBase* GetGraphicsSystem() const { return graphics_system_; }

  // Safe from any thread, even while the context is being torn down.
  std::string GetTitleStateSuffix() const;

  // Runs fn on the worker thread, right away if already on it with nothing
  // queued. Callable from any thread.
  void CallInThread(std::function<void()> fn);
  /**
   * Runs a function on the worker and waits for it. It runs on the calling thread when that is the
   * worker or the worker is not running.
   */
  void CallInThreadAndWait(std::function<void()> fn);

  // Dumps the EDRAM contents to a raw file.
  virtual bool DumpEdramSnapshotToFile([[maybe_unused]] const std::filesystem::path& path) {
    return false;
  }

  virtual void ClearCaches();
  virtual void InvalidateGPUMemory();
  virtual void ClearReadbackBuffers();

  // Whether resolve output reaches guest RAM when the CPU accesses it.
  virtual bool IsReadbackResolveEnabled() const { return false; }

  // Whether fences, interrupts and coherency requests wait for memory export from
  // these shader stages. Other output holds back fences and interrupts where the
  // backend can hold them.
  bool IsMemexportAwaited(bool used_vertex, bool used_pixel) const;

  // Get cached ZPD mode (avoids string parsing every frame).
  ZPDMode GetZPDMode() const { return cached_zpd_mode_; }
  // Set ZPD mode (updates both cvar and cached value). Callable from any
  // thread, the query state switches over on the command processor thread.
  void SetZPDMode(ZPDMode mode);

  // "Desired" is for the external thread managing the post-processing effect.
  SwapPostEffect GetDesiredSwapPostEffect() const { return swap_post_effect_desired_; }
  void SetDesiredSwapPostEffect(SwapPostEffect swap_post_effect);
  // Implementations must not make assumptions that the front buffer will
  // necessarily be a resolve destination - it may be a texture generated by any
  // means like written to by the CPU or loaded from a file (the disclaimer
  // screen right in the beginning of 4D530AA4 is not a resolved render target,
  // for instance).
  virtual void IssueSwap([[maybe_unused]] u32 frontbuffer_ptr,
                         [[maybe_unused]] u32 frontbuffer_width,
                         [[maybe_unused]] u32 frontbuffer_height) {}

  // May be called not only from the command processor thread when the command
  // processor is paused, and the termination of this function may be explicitly
  // awaited.
  virtual void InitializeShaderStorage(const std::filesystem::path& cache_root, u32 title_id,
                                       bool blocking,
                                       std::function<void()> completion_callback = nullptr);

  // Shadowed by backends that route memory export through guest RAM (see
  // command_processor_memexport.inc). A no-op where export output never
  // reaches the CPU.
  void AwaitMemexportForCoherency([[maybe_unused]] u32 base_bytes,
                                  [[maybe_unused]] u32 size_bytes) {}
  // Called before the command processor lets the guest see that the GPU got
  // past earlier commands - a fence, memory write, interrupt or scratch
  // register write-back - by backends that must have submitted what the guest
  // may then touch (see command_processor_resolve_readwatch.inc).
  virtual void SubmitResolvesForGuestSync() {}

  void InitializeRingBuffer(u32 ptr, u32 size_log2);
  void EnableReadPointerWriteBack(u32 ptr, u32 block_size_log2);

  void UpdateWritePointer(u32 value);

  void LogRegisterSet(u32 register_index, u32 value);
  void LogRegisterSets(u32 base_register_index, const u32* values, u32 n_values);

 protected:
  // EnableReadPointerWriteBack on the worker.
  void ApplyReadPointerWriteBack(u32 ptr, u32 block_size_log2);

  struct IndexBuffer {
    xenos::IndexFormat format = xenos::IndexFormat::kInt16;
    xenos::Endian endianness = xenos::Endian::kNone;
    u32 count = 0;
    u32 guest_base = 0;
    size_t length = 0;
  };

  static constexpr u32 kReadbackBufferSizeIncrement = 16 * 1024 * 1024;

  // A staging buffer unused for this many frames is released.
  static constexpr u64 kReadbackBufferEvictionAgeFrames = 60;

  // Progressive alignment for readback buffers to avoid wasting memory
  static inline u32 AlignReadbackBufferSize(u32 size) {
    if (size < 1 * 1024 * 1024) {
      return rex::RoundUpPow2(size, 256u * 1024u);  // 256KB for < 1MB
    } else if (size < 4 * 1024 * 1024) {
      return rex::RoundUpPow2(size, 1u * 1024u * 1024u);  // 1MB for < 4MB
    } else {
      return rex::RoundUpPow2(size, kReadbackBufferSizeIncrement);  // 16MB for >= 4MB
    }
  }

  // Generate a cache key for a specific resolve operation
  static inline u64 MakeReadbackResolveKey(u32 address, u32 length) {
    return (u64(address) << 32) | u64(length);
  }

  // Constants for the shared resolve-downscale compute shader (used by the
  // D3D12 and Vulkan backends to downscale a scaled resolve back to 1x).
  struct ResolveDownscaleConstants {
    u32 scale_x;          // 1 to kMaxDrawResolutionScaleAlongAxis
    u32 scale_y;          // 1 to kMaxDrawResolutionScaleAlongAxis
    u32 pixel_size_log2;  // 0=8bit, 1=16bit, 2=32bit, 3=64bit
    u32 tile_count;       // Number of 32x32 tiles to process
    // Byte offset into the source buffer. On D3D12 this is 0 (the offset is
    // baked into the source SRV); on Vulkan it is the real byte offset.
    u32 source_offset_bytes;
    // When non-zero, apply half-pixel offset correction by sampling from
    // (scale/2, scale/2) within each scaled block instead of (0, 0).
    u32 half_pixel_offset;
  };

  void WorkerThreadMain();
  bool HasPendingFunctions() const;
  void RunPendingFunctions();
  virtual bool SetupContext() = 0;
  virtual void ShutdownContext() = 0;
  // Built once the context is set up, and kept until it shuts down.
  virtual std::string MakeTitleStateSuffix() const { return {}; }
  // rarely needed, most register writes have no special logic here
  REX_NOINLINE
  void HandleSpecialRegisterWrite(u32 index, u32 value);

  virtual void WriteRegister(u32 index, u32 value);
  /**
   * Reads a register for a packet, including an index past the register file, which keeps the last
   * value written to it.
   */
  u32 ReadRegisterValue(u32 index) const;

  // mem has big-endian register values. Backends override both with force inlined versions from
  // register_write_command_processor_implement.h.
  virtual void WriteRegistersFromMem(u32 start_index, u32* base, u32 num_registers);

  virtual void WriteRegisterRangeFromRing(memory::RingBuffer* ring, u32 base, u32 num_registers);

  REX_NOINLINE
  void WriteOneRegisterFromRing(
      u32 base,
      u32 num_registers);  // repeatedly write a value to one register, presumably a
                           // register with special handling for writes

  void WriteALURangeFromRing(memory::RingBuffer* ring, u32 base, u32 num_registers);

  void WriteFetchRangeFromRing(memory::RingBuffer* ring, u32 base, u32 num_registers);

  void WriteBoolRangeFromRing(memory::RingBuffer* ring, u32 base, u32 num_registers);

  void WriteLoopRangeFromRing(memory::RingBuffer* ring, u32 base, u32 num_registers);

  void WriteREGISTERSRangeFromRing(memory::RingBuffer* ring, u32 base, u32 num_registers);

  void WriteALURangeFromMem(u32 start_index, u32* base, u32 num_registers);

  void WriteFetchRangeFromMem(u32 start_index, u32* base, u32 num_registers);

  void WriteBoolRangeFromMem(u32 start_index, u32* base, u32 num_registers);

  void WriteLoopRangeFromMem(u32 start_index, u32* base, u32 num_registers);

  void WriteREGISTERSRangeFromMem(u32 start_index, u32* base, u32 num_registers);

  const xenos::reg::DC_LUT_30_COLOR* GetGammaRamp256EntryTable() const {
    return gamma_ramp_256_entry_table_;
  }
  const xenos::reg::DC_LUT_PWL_DATA* GetGammaRampPWLRGB() const { return gamma_ramp_pwl_rgb_[0]; }
  virtual void OnGammaRamp256EntryTableValueWritten() {}
  virtual void OnGammaRampPWLValueWritten() {}

  virtual void MakeCoherent();
  /**
   * Called whenever the command processor is about to wait for work to arrive, and for every
   * WAIT_REG_MEM poll that did not match, before the back-off.
   *
   * A memory wait polls guest RAM, so a value the GPU has not written yet, or whose work the
   * backend has not committed yet, stays invisible however long the poll runs. A backend that
   * defers command buffer submission uses this point to commit and converge the polled dword.
   *
   * @param is_memory True for a memory predicate, false for a register predicate, and false for the
   *                  ring stall, which polls no address.
   * @param address The polled address (physical, or a register index for a register wait).
   * @param attempt Back-off attempt counter for this packet.
   */
  virtual void PrepareForWait(bool is_memory = false, u32 address = 0, u32 attempt = 0);

  /**
   * Called after the back-off of a wait prepared by PrepareForWait, with the same details, so a
   * backend that opened a submission boundary can close it.
   *
   * @param is_memory True for a memory predicate, false for a register predicate or the ring stall.
   * @param address The polled address (physical, or a register index for a register wait).
   * @param attempt Back-off attempt counter for this packet, as passed to PrepareForWait.
   */
  virtual void ReturnFromWait(bool is_memory = false, u32 address = 0, u32 attempt = 0);

  virtual void PollCompletedSubmission() {}

  // Used by strict ZPD to distinguish normal in flight latency from a
  // genuinely stuck report.
  virtual u64 GetCompletedSubmission() const { return 0; }

  // At a fence, interrupt or wait for idle: the submission whose completion
  // puts the export output ahead of it in guest RAM, or 0 once it is there,
  // which may take a wait. See command_processor_memexport.inc.
  virtual u64 TakeMemexportSignalSubmission() { return 0; }
  // Ends a submission held-back signals wait for if it is still being
  // recorded.
  virtual void EndSubmissionForHeldSignals([[maybe_unused]] u64 submission) {}
  // Waits for a submission held-back signals wait for, ending it first if it is
  // still being recorded.
  virtual void AwaitSubmissionForHeldSignals([[maybe_unused]] u64 submission) {}

  // Fences and interrupts, which the guest takes as the GPU being past the
  // commands before them. One is held back until export output ahead of it is
  // in guest RAM. Later ones wait behind it so the guest sees them in order.
  // value is in guest byte order. physical_address is where the fence lands,
  // whichever view destination points through.
  void WriteGuestFence(u8* destination, u32 physical_address, u32 value);
  void DispatchGuestInterrupt(u32 cpu_mask);
  // Performs held-back signals whose submission has completed, awaiting any
  // held for too long.
  void PerformCompletedHeldSignals();
  // Same, first ending the submission they wait for if it is still being
  // recorded, for when something may be waiting for one.
  void SubmitHeldSignals();
  // Performs held-back signals up to the last one writing physical_address,
  // waiting for the GPU so the command processor can read it.
  void AwaitHeldSignalsWriting(u32 physical_address);
  // Waits for export output and performs all held-back signals.
  void AwaitHeldSignalsAndMemexport();

  virtual void OnPrimaryBufferEnd() {}

  // TODO(boma): Add tracking for VIZ & EXT queries.
  enum class QueryOpenResult {
    kOpened,
    kDeferred,
    kPoolExhausted,
    kFailed,
  };

  // One EVENT_WRITE_ZPD. Measures the host query segments since the previous
  // report and owes the guest one write of the running counter. Reports
  // retire strictly in stream order.
  struct ZPDReport {
    ReportHandle handle = kInvalidReportHandle;
    // Set by the event that ends the measurement.
    u32 address = 0;
    // Guest sample counts. Each segment is normalized by its own scale area
    // when it resolves.
    XenosZPDReport delta;
    // Submission containing the most recently closed segment's resolve.
    u64 last_segment_end_submission = 0;
    u32 pending_segments = 0;
    // Fast modes write a guess at event time and correct it on retire.
    // The guessed delta is kept so later guesses can be re-based.
    XenosZPDReport speculative_value;
    XenosZPDReport speculative_delta;
    bool speculative = false;
    // For strict, when a report holds the D3D sentinel.
    // Only these are worth blocking a wait for.
    bool awaited = false;
  };

  static constexpr u64 kInvalidVIZGeneration = 0;
  struct VIZQueryHandle {
    u32 id = 0;
    u64 generation = kInvalidVIZGeneration;
  };

  // Host query segment open for the ZPD report and/or VIZ ID currently being
  // measured. Both read the same resolve.
  struct ActiveQuerySegment {
    u32 scale_area = 0;
    bool segment_active = false;
    bool segment_pending_begin = false;
    bool count_total = false;
    bool hybrid = false;
    bool report = false;
    VIZQueryHandle viz;
    bool survey = false;
    bool IsReportMeasuring() const { return segment_pending_begin || (segment_active && report); }
  };

  // Logged by the backend every 100 frames if ZPD logging cvar is true.
  struct ZPDStats {
    u64 reports_queued = 0;
    u64 reports_retired = 0;
    u64 segments_begun = 0;
    u64 segments_ended = 0;
    u64 pool_exhausted = 0;
    u64 failed = 0;
    // Speculative writes the real delta later disagreed with.
    u64 speculative_corrections = 0;
    // Reports force-retired on the backstop deadline with segments unresolved.
    u64 retires_abandoned = 0;
    // Strict GPU waits that the guest wrote new commands during, and their
    // total time.
    u64 strict_waits_delaying = 0;
    u64 strict_waits_delaying_us = 0;
    u64 last_log_frame = 0;

    void Reset(u64 current_frame) {
      *this = {};
      last_log_frame = current_frame;
    }
  };

  virtual void EnsureQueryResources() {}
  virtual void ShutdownQueryResources() {}

  virtual bool IsQueryPoolReady() const { return false; }
  virtual bool CanOpenQuery() const { return true; }

  // Backend acquires a pool slot for the consumers in active_segment_,
  // records BeginQuery, tracks it internally.
  virtual QueryOpenResult OpenQuery([[maybe_unused]] bool can_close_submission) {
    return QueryOpenResult::kFailed;
  }
  // Backend records EndQuery, queues a resolve for the active slot and the
  // VIZ predicate if there's a VIZ consumer. report_handle is invalid without
  // a report consumer.
  virtual bool CloseQuery([[maybe_unused]] ReportHandle report_handle,
                          [[maybe_unused]] const VIZQueryHandle& viz,
                          [[maybe_unused]] u64& out_submission) {
    return false;
  }
  // Backend drains completed resolves and calls OnZPDQueryResolved and
  // OnVIZQueryResolved for each.
  virtual void PumpQueryResolves() {}
  // Backend waits for all pending segments of report_handle to resolve.
  virtual bool AwaitQueryResolve([[maybe_unused]] ReportHandle report_handle,
                                 [[maybe_unused]] u64 wait_for_submission) {
    return false;
  }

  // Queues the current interval at report_address and starts the next one.
  void QueueZPDReport(u32 report_address);
  // Opens a new host query segment when CanOpenQuery is true.
  void OpenQuerySegment(bool can_close_submission);
  // Closes the current segment at a submission or render pass boundary.
  // The report and VIZ ID stay open and a new segment will open at the next
  // opportunity.
  void CloseQuerySegment();
  void EndZPDFrame() {
    CloseQuerySegment();
    active_segment_.segment_pending_begin = false;
  }
  // Splits the open segment when the draw scale or hybrid query Total counting
  // changes so each segment normalizes with one scale and counts one set of
  // draws, and when the VIZ ID or survey state changes. Also opens a pending
  // segment, once per draw.
  void UpdateQuerySegment(u32 scale_area, bool count_total, bool survey);

  // Called by backends when a host query resolve completes.
  // Accumulates the normalized sample counts into the report.
  void OnZPDQueryResolved(ReportHandle report_handle, const XenosZPDReport& raw_counts,
                          u32 scale_area);
  // Queued or current report, nullptr once retired. Handles are issued in
  // order, so the queue is indexed by the front handle.
  ZPDReport* FindZPDReport(ReportHandle report_handle);
  // Handles a strict report the guest is waiting on while the ring is empty.
  void PrepareZPDForWait();
  // Called from PrepareForWait and submission boundaries so retired reports
  // reach the guest before it loops again. Fast modes give up on a stuck front
  // report after kFastZPDRetireDeadlineMs.
  void PumpPendingRetire();
  // Guest writeback.
  void WriteZPDReport(u32 report_address, const XenosZPDReport& value) {
    value.WriteTo(GetPhysicalForWrite<xenos::DepthSampleCounts>(*memory_, report_address,
                                                                sizeof(xenos::DepthSampleCounts)));
  }
  void ResetZPDState() {
    zpd_mode_ = GetZPDMode();
    active_segment_ = {};
    zpd_next_report_handle_ = 1;
    zpd_current_report_ = {};
    zpd_reports_.clear();
    zpd_awaited_report_count_ = 0;
    fast_zpd_report_cached_deltas_.clear();
    zpd_sample_counter_ = {};
    zpd_speculative_sample_counter_ = {};
    fake_zpd_sample_count_ = 0;
    zpd_pending_retire_start_ms_ = 0;
    zpd_force_fake_fallback_ = false;
  }

  // VIZ_QUERY has the scan converter track 64 query IDs. An ID is visible when
  // its geometry is still potentially visible after hi-Z. Without any
  // hierarchical state, we get answers from the survey's query segment instead.
  // Draws carrying a VIZ token then get predicated on the GPU. Anything
  // unmeasured, for whatever reason, stays visible.
  struct VIZQuery {
    u64 generation = kInvalidVIZGeneration;
    u32 pending_segments = 0;
    bool resolved = true;
    bool visible = true;
    bool active = false;
    // Survey reached the backend during this generation.
    bool surveyed = false;
    // OR of the resolved segments for this generation.
    bool accumulated_visible = false;
    // Something went wrong while measuring; this doesn't mean not-visible.
    bool fallback = false;
    u64 last_segment_end_submission = 0;
    // The backend has a survey result ready to use for predication.
    bool predicate_armed = false;
    // Once the predicate no longer covers the full unresolved query,
    // later segments can't make it exact again.
    bool predicate_blocked = false;
  };

  // Surveys ride the query segments as a consumer, see ActiveQuerySegment.
  void BeginVIZQuery(u32 id);
  void EndVIZQuery(u32 id);
  // Backend calls this for every draw under an active ID. Measured only if it
  // ran inside a segment carrying the ID.
  void OnVIZSurveyDraw(bool measured);
  // Backend reports a resolved segment here.
  void OnVIZQueryResolved(u32 id, u64 generation, bool visible);
  // Whether a draw with a VIZ token runs. If it does, viz_draw_predicate_
  // is set when the backend has to predicate it. Memexport and copy draws
  // pass through untouched, since a cull or a predicate would lose their side
  // effects.
  bool PrepareVIZDraw(u32 token);
  // Drops every answer when occlusion_query_viz was switched since the last
  // call, since those from before the switch are stale either way.
  void SyncVIZEnabled();
  // Backend waits for the submission holding a VIZ segment's resolve.
  virtual void AwaitVIZQueryResolve([[maybe_unused]] u64 wait_for_submission) {}

  // The backend stages a survey's result into its predicate buffer while the
  // generation can still use it, and arms or blocks the ID accordingly.
  bool CanArmVIZPredicate(u32 id, u64 generation) const {
    const VIZQuery& query = viz_queries_[id];
    return query.generation == generation && !query.predicate_armed && !query.predicate_blocked;
  }
  void ArmVIZPredicate(u32 id, u64 generation) {
    VIZQuery& query = viz_queries_[id];
    REX_ASSERT(query.generation == generation);
    REX_ASSERT(!query.predicate_armed);
    REX_ASSERT(!query.predicate_blocked);
    query.predicate_armed = true;
  }
  void BlockVIZPredicate(u32 id, u64 generation) {
    VIZQuery& query = viz_queries_[id];
    REX_ASSERT(query.generation == generation);
    query.predicate_armed = false;
    query.predicate_blocked = true;
  }
  // Whether the draw being issued runs under an armed predicate.
  bool IsVIZPredicateArmed() const {
    return viz_draw_predicate_.generation != kInvalidVIZGeneration &&
           viz_queries_[viz_draw_predicate_.id].predicate_armed;
  }
  void ResetVIZState() {
    active_segment_.viz = {};
    viz_draw_predicate_ = {};
    viz_pending_resolves_ = 0;
    for (VIZQuery& query : viz_queries_) {
      query = {};
    }
  }

#include "pm4_command_processor_declare.h"

  virtual Shader* LoadShader([[maybe_unused]] xenos::ShaderType shader_type,
                             [[maybe_unused]] const u32* host_address,
                             [[maybe_unused]] u32 dword_count) {
    return nullptr;
  }

  virtual bool IssueDraw([[maybe_unused]] xenos::PrimitiveType prim_type,
                         [[maybe_unused]] u32 index_count,
                         [[maybe_unused]] IndexBuffer* index_buffer_info,
                         [[maybe_unused]] bool major_mode_explicit) {
    return false;
  }
  virtual bool IssueCopy() { return false; }

  // Debug marker stubs for base class (overridden by D3D12/Vulkan backends).
  bool AreDebugMarkersEnabled() const { return false; }
  void PushDebugMarker([[maybe_unused]] const char* format, ...) {}
  void PopDebugMarker() {}
  void InsertDebugMarker([[maybe_unused]] const char* format, ...) {}

  // "Actual" is for the command processor thread, to be read by the
  // implementations.
  SwapPostEffect GetActualSwapPostEffect() const { return swap_post_effect_actual_; }

  TitleInfo title_info_;
  IPhysicalMemory* memory_ = nullptr;
  IPhysicalWriteWatch& write_watch_;
  IGuestInterrupts& guest_interrupts_;
  XenosGraphicsDriverBase* graphics_system_ = nullptr;
  xenos::RegisterFile* REX_RESTRICT_VAR register_file_ = nullptr;
  // Writes past the register file, which titles read back with REG_TO_MEM or wait on.
  std::unordered_map<u32, u32> extended_register_values_;
  // Host address of guest physical address 0, for turning ring buffer pointers back into guest
  // addresses.
  u8* physical_membase_ = nullptr;

  struct HeldGuestSignal {
    // Has to complete before this is performed.
    u64 submission = 0;
    // Null for an interrupt.
    u8* destination = nullptr;
    u32 physical_address = UINT32_MAX;
    // In guest byte order, or the CPU mask of an interrupt.
    u32 value = 0;
    std::chrono::steady_clock::time_point held_since;
  };
  std::deque<HeldGuestSignal> held_guest_signals_;
  // The latest submission a held-back signal waits for.
  u64 held_guest_signals_submission_ = 0;
  void HoldOrPerformGuestSignal(const HeldGuestSignal& signal);
  void PerformGuestSignal(const HeldGuestSignal& signal);
  // Performs the first await_count held-back signals, waiting for the GPU, and
  // any after them whose submission has completed or that were held for too
  // long, awaiting those.
  void PerformHeldSignals(size_t await_count);

  ZPDMode zpd_mode_ = ZPDMode::kFast;

  ReportHandle zpd_next_report_handle_ = 1;
  // The report the next event will end. No handle means nothing is measuring.
  ZPDReport zpd_current_report_;
  ActiveQuerySegment active_segment_{};
  bool query_segment_opening_ = false;
  // Reports owed to the guest, in stream order.
  std::deque<ZPDReport> zpd_reports_;
  // Strict reports containing the D3D sentinel the guest polls.
  u32 zpd_awaited_report_count_ = 0;

  // The retired counter advances as intervals retire. The speculative counter
  // tracks the latest queued report so fast modes can monotonically write
  // increasing values at EVENT_WRITE_ZPD, using each report's last retired
  // delta as its next speculative prediction.
  XenosZPDReport zpd_sample_counter_;
  XenosZPDReport zpd_speculative_sample_counter_;
  std::unordered_map<u32, XenosZPDReport> fast_zpd_report_cached_deltas_;

  // Sticky after host pool init failure. Forces EVENT_WRITE_ZPD onto the fake
  // path so guests don't stall waiting on a pending sentinel that will never
  // be written. Cleared by ResetZPDState.
  bool zpd_force_fake_fallback_ = false;
  u32 fake_zpd_sample_count_ = 0;

  // Uptime in ms when the current retire backstop was armed.
  u64 zpd_pending_retire_start_ms_ = 0;

  // Set by the backend when resolution scale changes.
  u32 zpd_draw_resolution_scale_x_ = 1;
  u32 zpd_draw_resolution_scale_y_ = 1;

  // Scale area for the segment being closed.
  u32 GetZPDScaleArea() const {
    return active_segment_.scale_area ? active_segment_.scale_area
                                      : zpd_draw_resolution_scale_x_ * zpd_draw_resolution_scale_y_;
  }

  ZPDStats zpd_stats_;

  // Represents the 64 slots of SC_VIZ_QUERY_STATUS_0/1.
  std::array<VIZQuery, 64> viz_queries_{};
  // Predicate for the draw being issued, set by PM4.
  VIZQueryHandle viz_draw_predicate_{};
  // Segments with an unresolved VIZ consumer.
  u32 viz_pending_resolves_ = 0;
  // occlusion_query_viz as of the last SyncVIZEnabled.
  bool viz_enabled_ = false;

  // Front buffer region the display scaler scans out, 0 until set.
  u32 scaler_source_width_ = 0;
  u32 scaler_source_height_ = 0;
  // The last swap, presented again when a scaler change follows it before
  // anything is drawn.
  u32 swap_fetch_[6] = {};
  u32 swap_frontbuffer_ptr_ = 0;
  u32 swap_frontbuffer_width_ = 0;
  u32 swap_frontbuffer_height_ = 0;
  bool swap_representable_ = false;
  // VdSwap color space of the swap being issued, 0 for RGB.
  u32 swap_color_space_ = 0;

  std::atomic<bool> worker_running_;
  ScopeGuard worker_thread_;
  std::atomic<std::thread::id> worker_thread_id_;

  // Pushed from any thread, run on the worker thread.
  mutable std::mutex pending_fns_mutex_;
  std::queue<std::function<void()>> pending_fns_;

  // MicroEngine binary from PM4_ME_INIT
  std::vector<u32> me_bin_;

  u32 counter_ = 0;

  u32 primary_buffer_ptr_ = 0;
  u32 primary_buffer_size_ = 0;

  u32 read_ptr_index_ = 0;
  u32 read_ptr_update_freq_ = 0;
  u32 read_ptr_writeback_ptr_ = 0;

  std::unique_ptr<rex::platform::Event> write_ptr_index_event_;
  std::atomic<u32> write_ptr_index_;

  u64 bin_select_ = 0xFFFFFFFFull;
  u64 bin_mask_ = 0xFFFFFFFFull;

  Shader* active_vertex_shader_ = nullptr;
  Shader* active_pixel_shader_ = nullptr;
  // Guest physical address the active vertex shader's ucode was loaded from,
  // for reading it back from shared memory (the ucode interpreter placeholder).
  // 0 if unknown (loaded immediately, embedded in the command buffer).
  u32 active_vertex_shader_ucode_address_ = 0;

  // By default (such as for tools), post-processing is disabled.
  // "Desired" is for the external thread managing the post-processing effect.
  SwapPostEffect swap_post_effect_desired_ = SwapPostEffect::kNone;
  SwapPostEffect swap_post_effect_actual_ = SwapPostEffect::kNone;

  // Cached ZPD occlusion query mode (defaults to fake). Set from the UI
  // thread, zpd_mode_ follows it on the command processor thread.
  std::atomic<ZPDMode> cached_zpd_mode_{ZPDMode::kFake};

  // For host frame rate limiting at IssueSwap
  u64 last_swap_time_ = 0;

 private:
  void SetTitleStateSuffix(std::string suffix);

  xenos::reg::DC_LUT_30_COLOR gamma_ramp_256_entry_table_[256] = {};
  xenos::reg::DC_LUT_PWL_DATA gamma_ramp_pwl_rgb_[128][3] = {};
  u32 gamma_ramp_rw_component_ = 0;

  mutable std::mutex title_state_suffix_mutex_;
  std::string title_state_suffix_;
};

}  // namespace rex::gpu
