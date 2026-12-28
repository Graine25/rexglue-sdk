/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2021 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#pragma once

#include <atomic>
#include <mutex>
#include <queue>
#include <thread>

#include "kernel/xma/context.h"
#include "kernel/xma/register_file.h"
#include <rex/logging/log_category.h>
#include <rex/platform.h>
#include <rex/types.h>
#include <rex/bit.h>
#include <rex/kernel/types/status.h>
#include <rex/kernel/heap.h>
#include <rex/platform/sync.h>

namespace rex::kernel {

class FunctionDispatcher;

struct XMA_CONTEXT_DATA;

class XMADecoder {
 public:
  explicit XMADecoder(FunctionDispatcher* function_dispatcher);
  ~XMADecoder();

  GuestAddressSpace* GetAddressSpace() const { return memory_; }
  FunctionDispatcher* GetFunctionDispatcher() const { return function_dispatcher_; }

  X_STATUS Setup();
  void Shutdown();

  u32 GetContextArrayAddress() const { return register_file_[XMARegister::kContextArrayAddress]; }

  u32 AllocateContext();

  void ReleaseContext(u32 context_ptr);

  bool BlockOnContext(u32 context_ptr, bool poll);

  bool SignalContext(u32 base_register, u32 context_physical_address);

  u32 ReadRegister(u32 addr);
  void WriteRegister(u32 addr, u32 value);

  bool IsPaused() const { return paused_; }
  void Pause();
  void Resume();

 protected:
  int GetContextID(u32 context_ptr) const;

 private:
  void WorkerThreadMain(const std::stop_token& stop);

  static u32 MMIOReadRegisterThunk(void* context, u32 addr) {
    return static_cast<XMADecoder*>(context)->ReadRegister(addr);
  }
  static void MMIOWriteRegisterThunk(void* context, u32 addr, u32 value) {
    static_cast<XMADecoder*>(context)->WriteRegister(addr, value);
  }

 protected:
  GuestAddressSpace* memory_ = nullptr;
  FunctionDispatcher* function_dispatcher_ = nullptr;

  std::unique_ptr<rex::platform::Event> work_event_ = nullptr;
  std::unique_ptr<rex::platform::Event> worker_exited_ = nullptr;
  std::jthread worker_;

  std::atomic<bool> paused_ = false;
  rex::platform::Fence pause_fence_;
  rex::platform::Fence resume_fence_;

  XMARegisterFile register_file_;
  rex::log::OncePerKey<XMARegisterFile::kRegisterCount> unhandled_read_once_;
  rex::log::OncePerKey<XMARegisterFile::kRegisterCount> unhandled_write_once_;

  static const u32 kContextCount = 320;
  XMAContext contexts_[kContextCount];
  BitMap context_bitmap_;

  u32 context_data_first_ptr_ = 0;
  u32 context_data_last_ptr_ = 0;
};

}  // namespace rex::kernel
