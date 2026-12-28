/**
 * @file        base/ui_thread.h
 * @brief       The IUIThread that every module gets
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <mutex>
#include <thread>

#include <rex/platform.h>
#include <rex/ui_thread.h>
#include <rex/utility.h>

namespace rex {

class REX_API HostUIThread final : public IUIThread {
 public:
  HostUIThread();

  bool IsUIThread() const override;
  void PostTask(MoveOnlyFunction<void()> fn) override;
  [[nodiscard]] bool RunSynchronous(MoveOnlyFunction<void()> fn) override;

  void SetUI(IUIThread* ui);

 private:
  IUIThread* GetUI() const;

  mutable std::mutex mutex_;
  IUIThread* ui_ = nullptr;
  std::thread::id init_thread_;
};

}  // namespace rex
