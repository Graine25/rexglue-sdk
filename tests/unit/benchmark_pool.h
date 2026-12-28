/**
 * @file        tests/unit/benchmark_pool.h
 * @brief       Threads that a benchmark starts once and releases together for each timed round
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <vector>

#include <rex/types.h>

namespace rex::test {

class Caller;

inline constexpr std::chrono::seconds kBenchmarkBodyTimeout{600};

class ThreadPool {
 public:
  using Body = std::function<void(int index, Caller* caller)>;

  ThreadPool(int count, Body body, Caller* guest = nullptr);

  ~ThreadPool();

  ThreadPool(const ThreadPool&) = delete;
  ThreadPool& operator=(const ThreadPool&) = delete;

  void Start();

  void Wait();

  void Run() {
    Start();
    Wait();
  }

  double GetOverlap() const;

 private:
  void RunThread(int index, Caller* caller);
  double MeasureOverlap() const;

  int count_;
  Body body_;
  Caller* guest_;
  std::atomic<u32> generation_{0};
  std::atomic<u32> arrived_{0};
  std::atomic<u32> finished_{0};
  std::atomic<bool> stop_{false};
  std::vector<std::chrono::steady_clock::time_point> starts_;
  std::vector<std::chrono::steady_clock::time_point> ends_;
  std::vector<std::function<void()>> joiners_;
  double overlap_sum_ = 0.0;
  u64 overlap_rounds_ = 0;
};

}  // namespace rex::test
