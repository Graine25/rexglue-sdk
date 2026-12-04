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

#include "gpu/xenos/command_processor.h"
#include <rex/gpu/graphics_system.h>

#include <algorithm>
#include <chrono>
#include <fstream>

#include <format>
#include <rex/chrono.h>

#include <rex/logging/log_category.h>

#include <rex/platform/thread.h>

#include "gpu/xenos/xenos_graphics_driver_base.h"

#include "gpu/xenos/sampler_info.h"
#include <rex/xenos/texture.h>
#include "gpu/xenos/xenos_zpd_report.h"

#include "gpu/xenos/host/presenter.h"
#include <bit>
#include <bitset>
#include <cinttypes>
#include <cmath>
#include <cstring>
#include <string_view>
#include <rex/bit.h>
#include <rex/platform/perf.h>
#include "gpu/xenos/physical_memory.h"
#include <rex/xenos/fetch.h>
#include <rex/xenos/format.h>
#include <rex/xenos/packet.h>
#include <rex/xenos/state.h>
#include <rex/assert.h>
#include <rex/math.h>
#include <rex/memory.h>
#include <rex/memory/stream.h>
#include <rex/utility.h>
#include <rex/platform/sync.h>

namespace rex::gpu {

bool CommandProcessor::IsMemexportAwaited(bool used_vertex, bool used_pixel) const {
  return (used_pixel && GetXenosSettings().memexport_await_pixel_exports.Get()) ||
         (used_vertex && GetXenosSettings().memexport_await_vertex_exports.Get());
}

static ZPDMode ParseZPDMode(const XenosSettings& settings) {
  const std::string& mode = settings.occlusion_query.Get();
  if (mode == "strict") {
    return ZPDMode::kStrict;
  } else if (mode == "fast") {
    return ZPDMode::kFast;
  } else if (mode == "fast-alt") {
    return ZPDMode::kFastAlt;
  } else {
    // Default to "fake" for any unrecognized value.
    return ZPDMode::kFake;
  }
}

using namespace rex::xenos;

CommandProcessor::CommandProcessor(XenosGraphicsDriverBase* graphics_system, const TitleInfo& info,
                                   IPhysicalMemory& memory, IPhysicalWriteWatch& watch,
                                   IGuestInterrupts& interrupts)
    : reader_(nullptr, 0),
      title_info_(info),
      memory_(&memory),
      write_watch_(watch),
      guest_interrupts_(interrupts),
      graphics_system_(graphics_system),
      register_file_(graphics_system_->GetRegisterFile()),
      physical_membase_(GetPhysicalForWrite<u8>(memory, 0, kPhysicalAddressMask + 1)),
      worker_running_(true),
      write_ptr_index_event_(rex::platform::Event::CreateAutoResetEvent(false)),
      write_ptr_index_(0) {
  REX_ASSERT(write_ptr_index_event_);
  // Parse and cache ZPD mode once.
  cached_zpd_mode_ = ParseZPDMode(GetXenosSettings());
}

CommandProcessor::~CommandProcessor() = default;

bool CommandProcessor::Initialize() {
  // Initialize the gamma ramps to their default (linear) values - taken from
  // what games set when starting with the sRGB (return value 1)
  // VdGetCurrentDisplayGamma.
  for (u32 i = 0; i < 256; ++i) {
    u32 value = i * 0x3FF / 0xFF;
    xenos::reg::DC_LUT_30_COLOR& gamma_ramp_entry = gamma_ramp_256_entry_table_[i];
    gamma_ramp_entry.color_10_blue = value;
    gamma_ramp_entry.color_10_green = value;
    gamma_ramp_entry.color_10_red = value;
  }
  for (u32 i = 0; i < 128; ++i) {
    xenos::reg::DC_LUT_PWL_DATA gamma_ramp_entry = {};
    gamma_ramp_entry.base = (i * 0xFFFF / 0x7F) & ~UINT32_C(0x3F);
    gamma_ramp_entry.delta = i < 0x7F ? 0x200 : 0;
    for (u32 j = 0; j < 3; ++j) {
      gamma_ramp_pwl_rgb_[i][j] = gamma_ramp_entry;
    }
  }

  worker_running_ = true;
  auto thread = guest_interrupts_.StartHostThread("GPU Commands", [this](const std::stop_token&) {
    worker_thread_id_ = std::this_thread::get_id();
    WorkerThreadMain();
  });
  if (!thread) {
    REXGPU_ERROR("Unable to start the command processor thread, {}", thread.error().message);
    return false;
  }
  worker_thread_ = std::move(*thread);

  return true;
}

void CommandProcessor::Shutdown() {
  // Already stopped if drained early during relaunch (stopped again at
  // teardown).
  worker_running_ = false;
  write_ptr_index_event_->Set();
  worker_thread_ = ScopeGuard();
}

void CommandProcessor::InitializeShaderStorage(
    [[maybe_unused]] const std::filesystem::path& cache_root, [[maybe_unused]] u32 title_id,
    [[maybe_unused]] bool blocking, std::function<void()> completion_callback) {
  if (completion_callback) {
    completion_callback();
  }
}

void CommandProcessor::CallInThread(std::function<void()> fn) {
  {
    std::lock_guard<std::mutex> lock(pending_fns_mutex_);
    if (!pending_fns_.empty() || worker_thread_id_.load() != std::this_thread::get_id()) {
      pending_fns_.push(std::move(fn));
      return;
    }
  }
  // Outside the lock, fn may call in the thread again.
  fn();
}

void CommandProcessor::CallInThreadAndWait(std::function<void()> fn) {
  if (!worker_running_ || worker_thread_id_.load() == std::this_thread::get_id()) {
    fn();
    return;
  }
  platform::Fence fence;
  CallInThread([&fn, &fence]() {
    fn();
    fence.Signal();
  });
  fence.Wait();
}

const XenosSettings& CommandProcessor::GetXenosSettings() const {
  return *graphics_system_;
}

const GraphicsSettings& CommandProcessor::GetGraphicsSettings() const {
  return graphics_system_->GetGraphicsSettings();
}

bool CommandProcessor::HasPendingFunctions() const {
  std::lock_guard<std::mutex> lock(pending_fns_mutex_);
  return !pending_fns_.empty();
}

void CommandProcessor::RunPendingFunctions() {
  while (true) {
    std::function<void()> fn;
    {
      std::lock_guard<std::mutex> lock(pending_fns_mutex_);
      if (pending_fns_.empty()) {
        return;
      }
      fn = std::move(pending_fns_.front());
      pending_fns_.pop();
    }
    fn();
  }
}

void CommandProcessor::ClearCaches() {}

void CommandProcessor::InvalidateGPUMemory() {}

void CommandProcessor::ClearReadbackBuffers() {}

void CommandProcessor::SetZPDMode(ZPDMode mode) {
  if (cached_zpd_mode_ == mode) {
    return;
  }
  cached_zpd_mode_ = mode;
  // The query state and the command list it records into belong to the
  // command processor thread, while this is called from the UI.
  CallInThread([this, mode]() {
    if (zpd_mode_ == mode) {
      return;
    }
    // Close any active query segment before the mode changes so that a
    // BeginQuery recorded under the old mode gets a matching EndQuery.
    // Without this, switching to kFake mid-frame would make Metal's
    // EndRenderEncoder skip CloseQuerySegment, leaving the query dangling.
    if (active_segment_.segment_active) {
      CloseQuerySegment();
    }
    zpd_mode_ = mode;
  });
}

void CommandProcessor::SetDesiredSwapPostEffect(SwapPostEffect swap_post_effect) {
  if (swap_post_effect_desired_ == swap_post_effect) {
    return;
  }
  swap_post_effect_desired_ = swap_post_effect;
  CallInThread([this, swap_post_effect]() { swap_post_effect_actual_ = swap_post_effect; });
}

std::string CommandProcessor::GetTitleStateSuffix() const {
  std::lock_guard<std::mutex> lock(title_state_suffix_mutex_);
  return title_state_suffix_;
}

void CommandProcessor::SetTitleStateSuffix(std::string suffix) {
  std::lock_guard<std::mutex> lock(title_state_suffix_mutex_);
  title_state_suffix_ = std::move(suffix);
}

void CommandProcessor::WorkerThreadMain() {
  if (!SetupContext()) {
    REXGPU_FATAL("Unable to setup command processor internal state");
    return;
  }
  SetTitleStateSuffix(MakeTitleStateSuffix());

  while (worker_running_) {
    RunPendingFunctions();

    u32 write_ptr_index = write_ptr_index_.load();
    if (write_ptr_index == 0xBAADF00D || read_ptr_index_ == write_ptr_index) {
      REX_PROFILE_SCOPE("rex::gpu::CommandProcessor::Stall");
      // We've run out of commands to execute.
      // We spin here waiting for new ones, as the overhead of waiting on our
      // event is too high.
      PrepareForWait();
      u32 loop_count = 0;
      do {
        // If we spin around too much, revert to a "low-power" state.
        if (loop_count > 500) {
          constexpr int wait_time_ms = 2;
          rex::platform::Wait(write_ptr_index_event_.get(), false,
                              std::chrono::milliseconds(wait_time_ms));
          // Strict ZPD may still owe the guest a report it's spinning on with
          // nothing left in the ring.
          if (zpd_mode_ == ZPDMode::kStrict && zpd_awaited_report_count_) {
            PrepareForWait();
          }
        } else {
          rex::platform::MaybeYield();
        }
        loop_count++;
        // The guest may be spinning on a held-back signal.
        SubmitHeldSignals();
        write_ptr_index = write_ptr_index_.load();
      } while (worker_running_ && !HasPendingFunctions() &&
               (write_ptr_index == 0xBAADF00D || read_ptr_index_ == write_ptr_index));
      ReturnFromWait();
      if (!worker_running_ || HasPendingFunctions()) {
        continue;
      }
    }
    REX_ASSERT(read_ptr_index_ != write_ptr_index);

    // Execute. Note that we handle wraparound transparently.
    read_ptr_index_ = ExecutePrimaryBuffer(read_ptr_index_, write_ptr_index);
    PerformCompletedHeldSignals();

    // ExecutePrimaryBuffer republishes this every read_ptr_update_freq_ dwords
    // as it drains, this is the final position for the burst.
    // Keep in mind that the gpu also updates the cpu-side copy if the write
    // pointer and read pointer would be equal
    if (read_ptr_writeback_ptr_) {
      StoreReleaseHost(*memory_, read_ptr_writeback_ptr_, read_ptr_index_);
    }

    // FIXME: We're supposed to process the WAIT_UNTIL register at this point,
    // but no games seem to actually use it.
  }

  SetTitleStateSuffix({});
  // The guest they are for is going away.
  held_guest_signals_.clear();
  ShutdownContext();
}

bool CommandProcessor::SetupContext() {
  ResetVIZState();
  viz_enabled_ = GetXenosSettings().occlusion_query_viz.Get();
  ResetZPDState();
  return true;
}

void CommandProcessor::ShutdownContext() {
  ResetVIZState();
  ResetZPDState();
}

u32 CommandProcessor::GuestReadPtrOffset(i32 offset) const {
  return u32(reader_.GetReadPtr() - reinterpret_cast<uintptr_t>(physical_membase_) + offset);
}

void CommandProcessor::InitializeRingBuffer(u32 ptr, u32 size_log2) {
  // Applied by the worker before it reads the next packet. The ring keeps its contents, so packets
  // the title wrote before setting it up still run.
  CallInThread([this, ptr, size_log2]() {
    read_ptr_index_ = 0;
    primary_buffer_ptr_ = ptr;
    primary_buffer_size_ = u32(1) << (size_log2 + 3);
  });
}

void CommandProcessor::EnableReadPointerWriteBack(u32 ptr, u32 block_size_log2) {
  CallInThread([this, ptr, block_size_log2]() { ApplyReadPointerWriteBack(ptr, block_size_log2); });
}

void CommandProcessor::ApplyReadPointerWriteBack(u32 ptr, u32 block_size_log2) {
  // CP_RB_RPTR_ADDR Ring Buffer Read Pointer Address 0x70C
  // ptr = RB_RPTR_ADDR, pointer to write back the address to.
  read_ptr_writeback_ptr_ = ptr;
  // CP_RB_CNTL Ring Buffer Control 0x704
  // block_size = RB_BLKSZ, log2 of the number of quadwords read between
  // updates of the read pointer. Kept in dwords, the unit read_ptr_index_ and
  // the write-back use. Usually 6, so 128 dwords.
  read_ptr_update_freq_ = (u32(1) << std::min(block_size_log2, 19u)) * 2;
  // The title may poll the write-back before the first packet.
  if (read_ptr_writeback_ptr_) {
    StoreReleaseHost(*memory_, read_ptr_writeback_ptr_, read_ptr_index_);
  }
}

void CommandProcessor::UpdateWritePointer(u32 value) {
  write_ptr_index_ = value;
  write_ptr_index_event_->Set();
}

void CommandProcessor::LogRegisterSet(u32 register_index, u32 value) {
  if (!GetXenosSettings().log_guest_driven_gpu_register_written_values.Get()) {
    return;
  }
  const xenos::RegisterInfo* reginfo = xenos::RegisterFile::GetRegisterInfo(register_index);
  if (!reginfo) {
    REXGPU_DEBUG("Unknown_Reg{:04X} <- {:08X}", register_index, value);
  } else {
    REXGPU_DEBUG("{} <- {:08X}", reginfo->name, value);
  }
}

void CommandProcessor::LogRegisterSets(u32 base_register_index, const u32* values, u32 n_values) {
  if (!GetXenosSettings().log_guest_driven_gpu_register_written_values.Get()) {
    return;
  }
  for (u32 i = 0; i < n_values; ++i) {
    LogRegisterSet(base_register_index + i, memory::load_and_swap<u32>(&values[i]));
  }
}

void CommandProcessor::WriteGuestFence(u8* destination, u32 physical_address, u32 value) {
  HeldGuestSignal signal;
  signal.destination = destination;
  signal.physical_address = physical_address;
  signal.value = value;
  HoldOrPerformGuestSignal(signal);
}

void CommandProcessor::DispatchGuestInterrupt(u32 cpu_mask) {
  HeldGuestSignal signal;
  signal.value = cpu_mask;
  HoldOrPerformGuestSignal(signal);
}

void CommandProcessor::HoldOrPerformGuestSignal(const HeldGuestSignal& signal) {
  u64 submission = TakeMemexportSignalSubmission();
  PerformCompletedHeldSignals();
  if (held_guest_signals_.empty() && submission <= GetCompletedSubmission()) {
    PerformGuestSignal(signal);
    return;
  }
  HeldGuestSignal& held = held_guest_signals_.emplace_back(signal);
  held.submission = submission;
  held.held_since = std::chrono::steady_clock::now();
  held_guest_signals_submission_ = std::max(held_guest_signals_submission_, submission);
  // A trace records the write right after and has to see it.
}

void CommandProcessor::PerformGuestSignal(const HeldGuestSignal& signal) {
  if (signal.destination) {
    StoreRelease(*memory_, signal.physical_address, signal.value);
    return;
  }
  for (int n = 0; n < 6; n++) {
    if (signal.value & (1 << n)) {
      graphics_system_->DispatchInterruptCallback(1, n);
    }
  }
}

void CommandProcessor::PerformCompletedHeldSignals() {
  if (!held_guest_signals_.empty()) {
    PerformHeldSignals(0);
  }
}

void CommandProcessor::SubmitHeldSignals() {
  if (!held_guest_signals_.empty()) {
    EndSubmissionForHeldSignals(held_guest_signals_submission_);
    PerformHeldSignals(0);
  }
}

void CommandProcessor::AwaitHeldSignalsWriting(u32 physical_address) {
  size_t await_count = held_guest_signals_.size();
  for (; await_count; --await_count) {
    const HeldGuestSignal& signal = held_guest_signals_[await_count - 1];
    // Masked as TranslatePhysical does.
    if (signal.destination && !((signal.physical_address ^ physical_address) & 0x1FFFFFFF)) {
      break;
    }
  }
  PerformHeldSignals(await_count);
}

void CommandProcessor::AwaitHeldSignalsAndMemexport() {
  u64 submission = TakeMemexportSignalSubmission();
  if (submission) {
    AwaitSubmissionForHeldSignals(submission);
  }
  PerformHeldSignals(held_guest_signals_.size());
}

void CommandProcessor::PerformHeldSignals(size_t await_count) {
  // A held-back signal is awaited after this long so a lost device that stops
  // anything from completing doesn't leave the guest waiting for it forever.
  constexpr auto kMaxHold = std::chrono::seconds(1);
  while (!held_guest_signals_.empty()) {
    const HeldGuestSignal& signal = held_guest_signals_.front();
    if (signal.submission > GetCompletedSubmission()) {
      PollCompletedSubmission();
      if (signal.submission > GetCompletedSubmission()) {
        if (!await_count && std::chrono::steady_clock::now() - signal.held_since < kMaxHold) {
          return;
        }
        AwaitSubmissionForHeldSignals(signal.submission);
        if (signal.submission > GetCompletedSubmission()) {
          REXGPU_ERROR(
              "A guest signal was held back for submission {}, which didn't "
              "complete",
              signal.submission);
        }
      }
    }
    PerformGuestSignal(signal);
    held_guest_signals_.pop_front();
    if (await_count) {
      --await_count;
    }
  }
}

void CommandProcessor::HandleSpecialRegisterWrite(u32 index, u32 value) {
  RegisterFile& regs = *register_file_;
  // Scratch register writeback.
  if (index >= std::to_underlying(xenos::Register::SCRATCH_REG0) &&
      index <= std::to_underlying(xenos::Register::SCRATCH_REG7)) {
    u32 scratch_reg = index - std::to_underlying(xenos::Register::SCRATCH_REG0);
    if ((1 << scratch_reg) & regs.values[std::to_underlying(xenos::Register::SCRATCH_UMSK)]) {
      // Enabled - write to address.
      SubmitResolvesForGuestSync();
      u32 scratch_addr = regs.values[std::to_underlying(xenos::Register::SCRATCH_ADDR)];
      u32 mem_addr = scratch_addr + (scratch_reg * 4);
      StoreReleaseHost(*memory_, mem_addr, value);
    }
  } else {
    switch (index) {
      // If this is a COHER register, set the dirty flag.
      // This will block the command processor the next time it WAIT_MEM_REGs
      // and allow us to synchronize the memory.
      case std::to_underlying(xenos::Register::COHER_STATUS_HOST): {
        regs.values[index] |= UINT32_C(0x80000000);
      } break;

      case std::to_underlying(xenos::Register::DC_LUT_RW_INDEX): {
        // Reset the sequential read / write component index (see the M56
        // DC_LUT_SEQ_COLOR documentation).
        gamma_ramp_rw_component_ = 0;
      } break;

      case std::to_underlying(xenos::Register::DC_LUT_SEQ_COLOR): {
        // Should be in the 256-entry table writing mode.
        REX_ASSERT(!(regs[std::to_underlying(xenos::Register::DC_LUT_RW_MODE)] & 0b1));
        auto gamma_ramp_rw_index = regs.Get<xenos::reg::DC_LUT_RW_INDEX>();
        // DC_LUT_SEQ_COLOR is in the red, green, blue order, but the write
        // enable mask is blue, green, red.
        bool write_gamma_ramp_component =
            (regs[std::to_underlying(xenos::Register::DC_LUT_WRITE_EN_MASK)] &
             (UINT32_C(1) << (2 - gamma_ramp_rw_component_))) != 0;
        if (write_gamma_ramp_component) {
          xenos::reg::DC_LUT_30_COLOR& gamma_ramp_entry =
              gamma_ramp_256_entry_table_[gamma_ramp_rw_index.rw_index];
          // Bits 0:5 are hardwired to zero.
          u32 gamma_ramp_seq_color = regs.Get<xenos::reg::DC_LUT_SEQ_COLOR>().seq_color >> 6;
          switch (gamma_ramp_rw_component_) {
            case 0:
              gamma_ramp_entry.color_10_red = gamma_ramp_seq_color;
              break;
            case 1:
              gamma_ramp_entry.color_10_green = gamma_ramp_seq_color;
              break;
            case 2:
              gamma_ramp_entry.color_10_blue = gamma_ramp_seq_color;
              break;
          }
        }
        if (++gamma_ramp_rw_component_ >= 3) {
          gamma_ramp_rw_component_ = 0;
          xenos::reg::DC_LUT_RW_INDEX new_gamma_ramp_rw_index = gamma_ramp_rw_index;
          ++new_gamma_ramp_rw_index.rw_index;
          WriteRegister(std::to_underlying(xenos::Register::DC_LUT_RW_INDEX),
                        rex::Reinterpret<u32>(new_gamma_ramp_rw_index));
        }
        if (write_gamma_ramp_component) {
          OnGammaRamp256EntryTableValueWritten();
        }
      } break;

      case std::to_underlying(xenos::Register::DC_LUT_PWL_DATA): {
        // Should be in the PWL writing mode.
        REX_ASSERT(regs[std::to_underlying(xenos::Register::DC_LUT_RW_MODE)] & 0b1);
        auto gamma_ramp_rw_index = regs.Get<xenos::reg::DC_LUT_RW_INDEX>();
        // Bit 7 of the index is ignored for PWL.
        u32 gamma_ramp_rw_index_pwl = gamma_ramp_rw_index.rw_index & 0x7F;
        // DC_LUT_PWL_DATA is likely in the red, green, blue order because
        // DC_LUT_SEQ_COLOR is, but the write enable mask is blue, green, red.
        bool write_gamma_ramp_component =
            (regs[std::to_underlying(xenos::Register::DC_LUT_WRITE_EN_MASK)] &
             (UINT32_C(1) << (2 - gamma_ramp_rw_component_))) != 0;
        if (write_gamma_ramp_component) {
          xenos::reg::DC_LUT_PWL_DATA& gamma_ramp_entry =
              gamma_ramp_pwl_rgb_[gamma_ramp_rw_index_pwl][gamma_ramp_rw_component_];
          auto gamma_ramp_value = regs.Get<xenos::reg::DC_LUT_PWL_DATA>();
          // Bits 0:5 are hardwired to zero.
          gamma_ramp_entry.base = gamma_ramp_value.base & ~UINT32_C(0x3F);
          gamma_ramp_entry.delta = gamma_ramp_value.delta & ~UINT32_C(0x3F);
        }
        if (++gamma_ramp_rw_component_ >= 3) {
          gamma_ramp_rw_component_ = 0;
          xenos::reg::DC_LUT_RW_INDEX new_gamma_ramp_rw_index = gamma_ramp_rw_index;
          // TODO(Triang3l): Should this increase beyond 7 bits for PWL?
          // Direct3D 9 explicitly sets rw_index to 0x80 after writing the last
          // PWL entry. However, the DC_LUT_RW_INDEX documentation says that for
          // PWL, the bit 7 is ignored.
          new_gamma_ramp_rw_index.rw_index = (gamma_ramp_rw_index.rw_index & ~UINT32_C(0x7F)) |
                                             ((gamma_ramp_rw_index_pwl + 1) & 0x7F);
          WriteRegister(std::to_underlying(xenos::Register::DC_LUT_RW_INDEX),
                        rex::Reinterpret<u32>(new_gamma_ramp_rw_index));
        }
        if (write_gamma_ramp_component) {
          OnGammaRampPWLValueWritten();
        }
      } break;

      case std::to_underlying(xenos::Register::DC_LUT_30_COLOR): {
        // Should be in the 256-entry table writing mode.
        REX_ASSERT(!(regs[std::to_underlying(xenos::Register::DC_LUT_RW_MODE)] & 0b1));
        auto gamma_ramp_rw_index = regs.Get<xenos::reg::DC_LUT_RW_INDEX>();
        u32 gamma_ramp_write_enable_mask =
            regs[std::to_underlying(xenos::Register::DC_LUT_WRITE_EN_MASK)] & 0b111;
        if (gamma_ramp_write_enable_mask) {
          xenos::reg::DC_LUT_30_COLOR& gamma_ramp_entry =
              gamma_ramp_256_entry_table_[gamma_ramp_rw_index.rw_index];
          auto gamma_ramp_value = regs.Get<xenos::reg::DC_LUT_30_COLOR>();
          if (gamma_ramp_write_enable_mask & 0b001) {
            gamma_ramp_entry.color_10_blue = gamma_ramp_value.color_10_blue;
          }
          if (gamma_ramp_write_enable_mask & 0b010) {
            gamma_ramp_entry.color_10_green = gamma_ramp_value.color_10_green;
          }
          if (gamma_ramp_write_enable_mask & 0b100) {
            gamma_ramp_entry.color_10_red = gamma_ramp_value.color_10_red;
          }
        }
        // TODO(Triang3l): Should this reset the component write index? If this
        // increase is assumed to behave like a full DC_LUT_RW_INDEX write, it
        // probably should. Currently this also calls WriteRegister for
        // DC_LUT_RW_INDEX, which resets gamma_ramp_rw_component_ as well.
        gamma_ramp_rw_component_ = 0;
        xenos::reg::DC_LUT_RW_INDEX new_gamma_ramp_rw_index = gamma_ramp_rw_index;
        ++new_gamma_ramp_rw_index.rw_index;
        WriteRegister(std::to_underlying(xenos::Register::DC_LUT_RW_INDEX),
                      rex::Reinterpret<u32>(new_gamma_ramp_rw_index));
        if (gamma_ramp_write_enable_mask) {
          OnGammaRamp256EntryTableValueWritten();
        }
      } break;
    }
  }
}
void CommandProcessor::WriteRegister(u32 index, u32 value) {
  // chrispy: rearrange check order, place set after checks

  if (REX_LIKELY(index < RegisterFile::kRegisterCount)) {
    register_file_->values[index] = value;

    // quick pre-test
    // todo: figure out just how unlikely this is. if very (it ought to be,
    // theres a ton of registers other than these) make this predicate
    // branchless and mark with unlikely, then make HandleSpecialRegisterWrite
    // noinline yep, its very unlikely. these ORS here are meant to be bitwise
    // ors, so that we do not do branching evaluation of the conditions (we will
    // almost always take all of the branches)

    unsigned expr = unsigned(index - std::to_underlying(xenos::Register::SCRATCH_REG0) < 8) |
                    unsigned(index == std::to_underlying(xenos::Register::COHER_STATUS_HOST)) |
                    unsigned((index - std::to_underlying(xenos::Register::DC_LUT_RW_INDEX)) <=
                             (std::to_underlying(xenos::Register::DC_LUT_30_COLOR) -
                              std::to_underlying(xenos::Register::DC_LUT_RW_INDEX)));
    // chrispy: reordered for msvc branch probability (assumes if is taken and
    // else is not)
    if (REX_LIKELY(expr == 0)) {
    } else {
      HandleSpecialRegisterWrite(index, value);
    }
  } else {
    auto [it, inserted] = extended_register_values_.insert_or_assign(index, value);
    (void)it;
    if (inserted) {
      REXGPU_WARN("register index {} is out of bounds and stored as an extended register", index);
    }
  }
}

u32 CommandProcessor::ReadRegisterValue(u32 index) const {
  if (index < xenos::RegisterFile::kRegisterCount) {
    return register_file_->values[index];
  }
  auto it = extended_register_values_.find(index);
  return it != extended_register_values_.end() ? it->second : 0;
}
void CommandProcessor::WriteRegistersFromMem(u32 start_index, u32* base, u32 num_registers) {
  for (u32 i = 0; i < num_registers; ++i) {
    u32 data = memory::load_and_swap<u32>(base + i);
    this->WriteRegister(start_index + i, data);
  }
}

void CommandProcessor::WriteRegisterRangeFromRing(memory::RingBuffer* ring, u32 base,
                                                  u32 num_registers) {
  for (u32 i = 0; i < num_registers; ++i) {
    u32 data = ring->ReadAndSwap<u32>();
    WriteRegister(base + i, data);
  }
}

void CommandProcessor::WriteALURangeFromRing(memory::RingBuffer* ring, u32 base,
                                             u32 num_registers) {
  WriteRegisterRangeFromRing(ring, base + 0x4000, num_registers);
}

void CommandProcessor::WriteFetchRangeFromRing(memory::RingBuffer* ring, u32 base,
                                               u32 num_registers) {
  WriteRegisterRangeFromRing(ring, base + 0x4800, num_registers);
}

void CommandProcessor::WriteBoolRangeFromRing(memory::RingBuffer* ring, u32 base,
                                              u32 num_registers) {
  WriteRegisterRangeFromRing(ring, base + 0x4900, num_registers);
}

void CommandProcessor::WriteLoopRangeFromRing(memory::RingBuffer* ring, u32 base,
                                              u32 num_registers) {
  WriteRegisterRangeFromRing(ring, base + 0x4908, num_registers);
}

void CommandProcessor::WriteREGISTERSRangeFromRing(memory::RingBuffer* ring, u32 base,
                                                   u32 num_registers) {
  WriteRegisterRangeFromRing(ring, base + 0x2000, num_registers);
}

void CommandProcessor::WriteALURangeFromMem(u32 start_index, u32* base, u32 num_registers) {
  WriteRegistersFromMem(start_index + 0x4000, base, num_registers);
}

void CommandProcessor::WriteFetchRangeFromMem(u32 start_index, u32* base, u32 num_registers) {
  WriteRegistersFromMem(start_index + 0x4800, base, num_registers);
}

void CommandProcessor::WriteBoolRangeFromMem(u32 start_index, u32* base, u32 num_registers) {
  WriteRegistersFromMem(start_index + 0x4900, base, num_registers);
}

void CommandProcessor::WriteLoopRangeFromMem(u32 start_index, u32* base, u32 num_registers) {
  WriteRegistersFromMem(start_index + 0x4908, base, num_registers);
}

void CommandProcessor::WriteREGISTERSRangeFromMem(u32 start_index, u32* base, u32 num_registers) {
  WriteRegistersFromMem(start_index + 0x2000, base, num_registers);
}
REX_NOINLINE
void CommandProcessor::WriteOneRegisterFromRing(u32 base, u32 num_registers) {
  for (u32 m = 0; m < num_registers; m++) {
    u32 reg_data = reader_.ReadAndSwap<u32>();
    u32 target_index = base;
    WriteRegister(target_index, reg_data);
  }
}
void CommandProcessor::MakeCoherent() {
  REX_PROFILE_SCOPE("gpu");

  // Status host often has 0x01000000 or 0x03000000.
  // This is likely toggling VC (vertex cache) or TC (texture cache).
  // Or, it also has a direction in here maybe - there is probably
  // some way to check for dest coherency (what all the COHER_DEST_BASE_*
  // registers are for).
  // Best docs I've found on this are here:
  // https://web.archive.org/web/20160711162346/https://amd-dev.wpengine.netdna-cdn.com/wordpress/media/2013/10/R6xx_R7xx_3D.pdf
  // https://cgit.freedesktop.org/xorg/driver/xf86-video-radeonhd/tree/src/r6xx_accel.c?id=3f8b6eccd9dba116cc4801e7f80ce21a879c67d2#n454

  volatile u32* regs_volatile = register_file_->values;
  auto status_host = rex::Reinterpret<xenos::reg::COHER_STATUS_HOST>(
      u32(regs_volatile[std::to_underlying(xenos::Register::COHER_STATUS_HOST)]));
  u32 base_host = regs_volatile[std::to_underlying(xenos::Register::COHER_BASE_HOST)];
  u32 size_host = regs_volatile[std::to_underlying(xenos::Register::COHER_SIZE_HOST)];

  if (!status_host.status) {
    return;
  }

  const char* action = "N/A";
  if (status_host.vc_action_ena && status_host.tc_action_ena) {
    action = "VC | TC";
  } else if (status_host.tc_action_ena) {
    action = "TC";
  } else if (status_host.vc_action_ena) {
    action = "VC";
  }

  // TODO(benvanik): notify resource cache of base->size and type.
  REXGPU_DEBUG("Make {:08X} -> {:08X} ({}b) coherent, action = {}", base_host,
               base_host + size_host, size_host, action);

  // Mark coherent.
  regs_volatile[std::to_underlying(xenos::Register::COHER_STATUS_HOST)] = 0;
}

void CommandProcessor::PrepareForWait([[maybe_unused]] bool is_memory, [[maybe_unused]] u32 address,
                                      [[maybe_unused]] u32 attempt) {
  if (zpd_mode_ == ZPDMode::kStrict && zpd_awaited_report_count_) {
    PrepareZPDForWait();
  }
  if (viz_pending_resolves_) {
    PollCompletedSubmission();
  }
}

void CommandProcessor::ReturnFromWait([[maybe_unused]] bool is_memory, [[maybe_unused]] u32 address,
                                      [[maybe_unused]] u32 attempt) {}

void CommandProcessor::BeginVIZQuery(u32 id) {
  if (active_segment_.viz.generation != kInvalidVIZGeneration) {
    CloseQuerySegment();
    active_segment_.viz = {};
  }

  VIZQuery& query = viz_queries_[id];

  const u64 generation = query.generation + 1;
  query = {};
  query.generation = generation;
  query.resolved = false;
  query.active = true;
}

void CommandProcessor::EndVIZQuery(u32 id) {
  VIZQuery& query = viz_queries_[id];

  if (active_segment_.viz.id == id && active_segment_.viz.generation == query.generation) {
    CloseQuerySegment();
    active_segment_.viz = {};
  }
  query.active = false;

  if (query.resolved) {
    return;
  }

  if (!query.surveyed) {
    // No survey draw ever reached the backend, a real not-visible.
    query.resolved = true;
    query.visible = false;
  } else if (query.fallback || !query.pending_segments) {
    // Fallbacks are visible, no matter what pending segments say.
    query.resolved = true;
    query.visible = query.fallback || query.accumulated_visible;
  }
}

void CommandProcessor::OnVIZSurveyDraw(bool measured) {
  const xenos::reg::PA_SC_VIZ_QUERY viz_query = register_file_->Get<xenos::reg::PA_SC_VIZ_QUERY>();
  if (!viz_query.viz_query_ena) {
    return;
  }
  VIZQuery& query = viz_queries_[viz_query.viz_query_id];
  if (!query.active) {
    return;
  }
  query.surveyed = true;
  if (measured && active_segment_.segment_active &&
      active_segment_.viz.id == viz_query.viz_query_id &&
      active_segment_.viz.generation == query.generation) {
    return;
  }
  query.fallback = true;
}

void CommandProcessor::OnVIZQueryResolved(u32 id, u64 generation, bool visible) {
  if (viz_pending_resolves_) {
    --viz_pending_resolves_;
  }

  VIZQuery& query = viz_queries_[id];
  if (query.generation != generation) {
    return;
  }

  if (query.pending_segments) {
    --query.pending_segments;
  }

  query.accumulated_visible |= visible;
  // Retire the answer once the query is closed and all segments have resolved.
  if (!query.resolved && !query.active && !query.pending_segments) {
    query.resolved = true;
    query.visible = query.fallback || query.accumulated_visible;
  }
}

void CommandProcessor::SyncVIZEnabled() {
  if (viz_enabled_ == GetXenosSettings().occlusion_query_viz.Get()) {
    return;
  }
  viz_enabled_ = GetXenosSettings().occlusion_query_viz.Get();
  if (active_segment_.viz.generation != kInvalidVIZGeneration) {
    CloseQuerySegment();
    active_segment_.viz = {};
  }
  viz_draw_predicate_ = {};
  // Generations carry on, so resolves still in flight don't match anything.
  for (VIZQuery& query : viz_queries_) {
    const u64 generation = query.generation;
    query = {};
    query.generation = generation;
  }
}

bool CommandProcessor::PrepareVIZDraw(u32 token) {
  viz_draw_predicate_ = {};
  SyncVIZEnabled();
  if (!viz_enabled_ || !(token & 0x100)) {
    return true;
  }

  const u32 id = token & 0x3F;
  VIZQuery& query = viz_queries_[id];

  if (!query.resolved) {
    // Pick up resolves that already completed.
    PumpQueryResolves();
  }

  if (!query.resolved && query.pending_segments) {
    // The predicate stands in for the answer only while it covers the whole
    // query, so not after a fallback or with a segment still open on the ID.
    if (query.predicate_armed && !query.fallback &&
        !(active_segment_.viz.generation != kInvalidVIZGeneration &&
          active_segment_.viz.id == id)) {
      viz_draw_predicate_.id = id;
      viz_draw_predicate_.generation = query.generation;
      // Don't wait on an open query.
    } else if (!query.active) {
      // Segments resolve in submission order, so the newest is the answer.
      AwaitVIZQueryResolve(query.last_segment_end_submission);
    }
  }

  const bool draw =
      viz_draw_predicate_.generation != kInvalidVIZGeneration || !query.resolved || query.visible;
  if (draw && viz_draw_predicate_.generation == kInvalidVIZGeneration) {
    return true;
  }

  // Only culled or predicated draws pay for the memexport and copy checks.
  // Any unanalyzed memexport shader might export.
  const bool memexport_used_vertex =
      active_vertex_shader_ &&
      (!active_vertex_shader_->IsUcodeAnalyzed() || active_vertex_shader_->GetMemExportEMWritten());
  const bool memexport_used_pixel =
      active_pixel_shader_ &&
      (!active_pixel_shader_->IsUcodeAnalyzed() || active_pixel_shader_->GetMemExportEMWritten());
  if (!memexport_used_vertex && !memexport_used_pixel &&
      register_file_->Get<xenos::reg::RB_MODECONTROL>().edram_mode != xenos::EDRAMMode::kCopy) {
    return draw;
  }

  viz_draw_predicate_ = {};
  return true;
}

// Only called by EVENT_WRITE_ZPD. This closes the report's segment since the
// last event and queues its counter snapshot.
void CommandProcessor::QueueZPDReport(u32 report_address) {
  if (active_segment_.report) {
    CloseQuerySegment();
  }

  ZPDReport& report = zpd_current_report_;
  report.address = report_address;
  if (zpd_mode_ == ZPDMode::kStrict) {
    // See EVENT_WRITE_ZPD for additional information on the pending sentinel.
    const u32 kPendingSentinel = rex::byte_swap(0xFFFFFEEDu);
    const auto* guest = GetPhysicalForWrite<xenos::DepthSampleCounts>(
        *memory_, report_address, sizeof(xenos::DepthSampleCounts));
    report.awaited = guest->ZPass_A == kPendingSentinel || guest->ZFail_A == kPendingSentinel;
  } else {
    // Fast modes write a guess now and correct it when the real delta lands.
    // Unknown still means visible. Replaying the last real delta for the same
    // report is usually a better guess than one fake sample. fast-alt is the
    // same as fast, but can replay zeroes, which often improves correctness
    // (545107FC, 454108D4, 4D5307D2), but stale zeroes tend to break occlusion
    // culling tests, resulting in popping primitives (4D5308AB, 4D530805).
    auto cache_it = fast_zpd_report_cached_deltas_.find(report_address);
    if (cache_it != fast_zpd_report_cached_deltas_.end() &&
        (cache_it->second.z_pass || zpd_mode_ == ZPDMode::kFastAlt)) {
      report.speculative_delta = cache_it->second;
    } else {
      report.speculative_delta = XenosZPDReport::FromNativeQuery(1);
    }
    zpd_speculative_sample_counter_ += report.speculative_delta;
    report.speculative_value = zpd_speculative_sample_counter_;
    report.speculative = true;
    WriteZPDReport(report_address, report.speculative_value);
  }
  zpd_awaited_report_count_ += report.awaited;
  zpd_reports_.push_back(report);
  zpd_stats_.reports_queued++;

  // The next report's segment opens at its first draw.
  // Report runs without draws between them never use any pool slots.
  zpd_current_report_ = {};
  zpd_current_report_.handle = zpd_next_report_handle_++;
  active_segment_.segment_pending_begin = true;
}

void CommandProcessor::OpenQuerySegment(bool can_close_submission) {
  ActiveQuerySegment& segment = active_segment_;
  if (segment.segment_active || query_segment_opening_ || !CanOpenQuery()) {
    return;
  }
  const bool report = zpd_current_report_.handle != kInvalidReportHandle &&
                      segment.segment_pending_begin && !segment.survey;
  const bool viz = segment.viz.generation != kInvalidVIZGeneration;
  if (!report && !viz) {
    return;
  }

  EnsureQueryResources();
  if (!IsQueryPoolReady()) {
    if (viz) {
      viz_queries_[segment.viz.id].fallback = true;
    }
    if (report) {
      // Fall back to fake results for the rest of the session.
      zpd_stats_.failed++;
      zpd_force_fake_fallback_ = true;
      zpd_current_report_ = {};
      segment = {};
    } else {
      segment.viz = {};
    }
    return;
  }

  // Frees any slots from completed submissions before asking for new ones.
  PumpQueryResolves();

  segment.report = report;
  query_segment_opening_ = true;
  QueryOpenResult result = OpenQuery(can_close_submission);
  query_segment_opening_ = false;
  if (result == QueryOpenResult::kPoolExhausted) {
    zpd_stats_.pool_exhausted++;
  }
  if (result == QueryOpenResult::kPoolExhausted && zpd_mode_ != ZPDMode::kStrict) {
    // Fast modes favor forward progress over accuracy. Report at least one
    // passing sample instead of waiting for a slot to become available.
    if (report) {
      zpd_current_report_.delta.z_pass = std::max<u64>(zpd_current_report_.delta.z_pass, 1);
      segment.segment_pending_begin = false;
    }
    if (viz) {
      viz_queries_[segment.viz.id].fallback = true;
    }
    segment.report = false;
    segment.viz = {};
    return;
  }
  if (result != QueryOpenResult::kOpened) {
    segment.report = false;
    if (result != QueryOpenResult::kDeferred) {
      zpd_stats_.failed++;
      if (viz) {
        viz_queries_[segment.viz.id].fallback = true;
        segment.viz = {};
      }
    }
    // A deferred segment opens at the next opportunity with these consumers.
    return;
  }
  segment.segment_active = true;
  if (report) {
    segment.segment_pending_begin = false;
  }
  zpd_stats_.segments_begun++;
}

// Closes the active host segment without ending the report.
// BeginQuery/EndQuery can't cross D3D12 command list or Vulkan render pass
// boundaries. The result accumulates across all pieces.
void CommandProcessor::CloseQuerySegment() {
  ActiveQuerySegment& segment = active_segment_;
  if (!segment.segment_active) {
    return;
  }
  u64 submission = 0;
  const bool closed = CloseQuery(segment.report ? zpd_current_report_.handle : kInvalidReportHandle,
                                 segment.viz, submission);
  if (closed) {
    zpd_stats_.segments_ended++;
  } else {
    zpd_stats_.failed++;
  }
  if (segment.report && closed) {
    zpd_current_report_.pending_segments++;
    zpd_current_report_.last_segment_end_submission = submission;
  }
  if (segment.viz.generation != kInvalidVIZGeneration) {
    VIZQuery& query = viz_queries_[segment.viz.id];
    if (closed) {
      ++query.pending_segments;
      query.last_segment_end_submission = submission;
      ++viz_pending_resolves_;
    } else {
      // The segment is lost but its draws ran, so the query stays visible.
      query.fallback = true;
    }
  }
  // The report resumes at the next opportunity if this segment counted for
  // it, or if it was still waiting for one around a survey.
  const bool pending_begin = segment.report || segment.segment_pending_begin;
  segment = {};
  segment.segment_pending_begin = pending_begin;
}

void CommandProcessor::UpdateQuerySegment(u32 scale_area, bool count_total, bool survey) {
  ActiveQuerySegment& segment = active_segment_;
  const xenos::reg::PA_SC_VIZ_QUERY viz_query = register_file_->Get<xenos::reg::PA_SC_VIZ_QUERY>();
  const VIZQuery& viz_active = viz_queries_[viz_query.viz_query_id];
  const bool viz =
      GetXenosSettings().occlusion_query_viz.Get() && viz_query.viz_query_ena && viz_active.active;
  // Surveys are killed after hi-Z on hardware, so no report counts them.
  const bool report = !survey && segment.IsReportMeasuring();
  if (!segment.report && !report && !viz) {
    return;
  }
  count_total &= report;

  // Close the segment and start a fresh one for this draw when the draw scale
  // or hybrid Total counting changed in the middle of a report, when a report
  // would share a segment with surveys, or when a new ID would inherit earlier
  // draws. Later draws without the ID only err towards visible.
  if (segment.segment_active &&
      ((segment.report && ((segment.scale_area && segment.scale_area != scale_area) ||
                           segment.count_total != count_total)) ||
       segment.report != report ||
       (viz && !(segment.viz.id == viz_query.viz_query_id &&
                 segment.viz.generation == viz_active.generation)))) {
    CloseQuerySegment();
  }

  segment.scale_area = scale_area;
  segment.count_total = count_total;

  if (segment.segment_active) {
    return;
  }
  segment.survey = survey;
  segment.viz = {};
  if (viz) {
    segment.viz.id = viz_query.viz_query_id;
    segment.viz.generation = viz_active.generation;
  }
  OpenQuerySegment(false);
}

void CommandProcessor::OnZPDQueryResolved(ReportHandle report_handle,
                                          const XenosZPDReport& raw_counts, u32 scale_area) {
  ZPDReport* report = FindZPDReport(report_handle);
  if (!report) {
    return;
  }
  REX_ASSERT(report->pending_segments);
  --report->pending_segments;
  report->delta += raw_counts.Normalized(scale_area);
}

CommandProcessor::ZPDReport* CommandProcessor::FindZPDReport(ReportHandle report_handle) {
  if (report_handle == kInvalidReportHandle) {
    return nullptr;
  }
  if (zpd_current_report_.handle == report_handle) {
    return &zpd_current_report_;
  }
  if (!zpd_reports_.empty() && report_handle >= zpd_reports_.front().handle) {
    size_t index = size_t(report_handle - zpd_reports_.front().handle);
    if (index < zpd_reports_.size()) {
      REX_ASSERT(zpd_reports_[index].handle == report_handle);
      return &zpd_reports_[index];
    }
  }
  return nullptr;
}

void CommandProcessor::PrepareZPDForWait() {
  ReportHandle awaited_handle = kInvalidReportHandle;
  for (const ZPDReport& report : zpd_reports_) {
    if (report.awaited) {
      awaited_handle = report.handle;
      break;
    }
  }
  if (awaited_handle == kInvalidReportHandle) {
    return;
  }

  PollCompletedSubmission();
  PumpPendingRetire();

  // Draw-less queries still can't be written until the reports ahead resolve.
  ZPDReport* wait_report = FindZPDReport(awaited_handle);
  if (wait_report && !wait_report->pending_segments && zpd_reports_.front().pending_segments) {
    wait_report = &zpd_reports_.front();
  }
  if (!wait_report || !wait_report->pending_segments) {
    return;
  }
  // Only a GPU wait on an empty ring can hold back commands the guest writes
  // during it. Waits from WAIT_REG_MEM are mid-buffer and excluded.
  const u32 write_ptr_index = write_ptr_index_.load();
  const bool log_wait = GetXenosSettings().occlusion_query_log.Get() &&
                        write_ptr_index == read_ptr_index_ &&
                        wait_report->last_segment_end_submission > GetCompletedSubmission();
  std::chrono::steady_clock::time_point wait_start;
  if (log_wait) {
    wait_start = std::chrono::steady_clock::now();
  }
  const bool resolved =
      AwaitQueryResolve(wait_report->handle, wait_report->last_segment_end_submission);
  if (log_wait && write_ptr_index_.load() != write_ptr_index) {
    zpd_stats_.strict_waits_delaying++;
    zpd_stats_.strict_waits_delaying_us += std::chrono::duration_cast<std::chrono::microseconds>(
                                               std::chrono::steady_clock::now() - wait_start)
                                               .count();
  }
  if (resolved) {
    PumpPendingRetire();
    return;
  }

  u64 now_ms = Clock::QueryHostUptimeMillis();
  if (!zpd_pending_retire_start_ms_) {
    zpd_pending_retire_start_ms_ = now_ms;
    return;
  }
  if (now_ms - zpd_pending_retire_start_ms_ < kStrictZPDRetireDeadlineMs) {
    return;
  }

  ZPDReport& front = zpd_reports_.front();
  // Keep what resolved, with a floor of one so culling doesn't flash occluded.
  front.delta.z_pass = std::max<u64>(front.delta.z_pass, 1);
  front.pending_segments = 0;
  zpd_stats_.retires_abandoned++;
  PumpPendingRetire();
}

void CommandProcessor::PumpPendingRetire() {
  bool rebase_needed = false;
  while (!zpd_reports_.empty()) {
    ZPDReport& front = zpd_reports_.front();
    if (front.pending_segments) {
      if (zpd_mode_ == ZPDMode::kStrict) {
        break;
      }
      // A stuck front report would block everything behind it.
      u64 now_ms = Clock::QueryHostUptimeMillis();
      if (!zpd_pending_retire_start_ms_) {
        zpd_pending_retire_start_ms_ = now_ms;
        break;
      }
      if (now_ms - zpd_pending_retire_start_ms_ < kFastZPDRetireDeadlineMs) {
        break;
      }
      front.delta.z_pass = std::max<u64>(front.delta.z_pass, 1);
      front.pending_segments = 0;
      zpd_stats_.retires_abandoned++;
    }
    zpd_pending_retire_start_ms_ = 0;

    zpd_sample_counter_ += front.delta;
    if (front.speculative) {
      if (fast_zpd_report_cached_deltas_.size() >= kFastZPDCacheMaxEntries &&
          !fast_zpd_report_cached_deltas_.count(front.address)) {
        fast_zpd_report_cached_deltas_.clear();
      }
      fast_zpd_report_cached_deltas_[front.address] = front.delta;
    }
    if (!front.speculative) {
      WriteZPDReport(front.address, zpd_sample_counter_);
    } else if (front.speculative_value != zpd_sample_counter_) {
      WriteZPDReport(front.address, zpd_sample_counter_);
      zpd_stats_.speculative_corrections++;
      rebase_needed = true;
    }
    if (front.awaited) {
      REX_ASSERT(zpd_awaited_report_count_);
      --zpd_awaited_report_count_;
    }
    zpd_reports_.pop_front();
    zpd_stats_.reports_retired++;
  }

  if (rebase_needed) {
    XenosZPDReport running = zpd_sample_counter_;
    for (ZPDReport& report : zpd_reports_) {
      REX_ASSERT(report.speculative);
      running += report.speculative_delta;
      if (report.speculative_value != running) {
        WriteZPDReport(report.address, running);
        report.speculative_value = running;
      }
    }
    zpd_speculative_sample_counter_ = running;
  } else if (zpd_reports_.empty()) {
    zpd_speculative_sample_counter_ = zpd_sample_counter_;
  }
}

#define COMMAND_PROCESSOR CommandProcessor
#include "pm4_command_processor_implement.h"
}  // namespace rex::gpu
