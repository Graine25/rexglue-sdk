/**
 * @file        base/logger.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <ctime>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <spdlog/details/log_msg.h>
#include <spdlog/fwd.h>

#include <rex/logging/log_category.h>
#include <rex/logging/logger.h>

namespace rex::log {

inline constexpr size_t kReplayLines = 4096;

inline constexpr size_t kPreFileLines = 65536;

struct LogFileConfig {
  bool enabled = false;
  std::filesystem::path path;
  std::filesystem::path folder;
  std::string name;
  u64 folder_budget = 0;
};

class SinkLogger;

}  // namespace rex::log

namespace rex {

struct Logger::State {
  explicit State(Logger& logger);

  u16 Resolve(const log::LogCategory& category);

  log::Level GetSlotLevel(u16 slot) const {
    return log::detail::g_slot_levels[slot].level.load(std::memory_order_relaxed);
  }

  void Write(const log::Message& message) const;

  void Dispatch(const spdlog::details::log_msg& message, u64 message_sequence);

  void FlushSinks();

  bool TryWrite(const log::LogCategory& category, log::Level severity, std::string_view text,
                std::chrono::milliseconds timeout);

  bool TryFlush(std::chrono::milliseconds timeout);

  int GetCrashFD() const { return crash_fd.load(std::memory_order_acquire); }

  std::chrono::system_clock::time_point GetStartTime() const { return start_time; }

  [[nodiscard]] Result<void> AddCategories(std::span<const log::LogCategory* const> categories);
  void RemoveCategories(std::span<const log::LogCategory* const> categories);
  bool AddSink(log::ILogSink& sink);
  void RemoveSink(log::ILogSink& sink);
  void Flush() const;
  void ApplySettled();
  [[nodiscard]] Result<void> OpenFile(const std::filesystem::path& log_root,
                                      std::string_view app_name);
  void ApplyDefaultLevel(std::string_view text);
  void ApplyCategoryLevel(std::string_view category, std::string_view text);

  struct Consumer {
    log::ILogSink* target;
    std::shared_ptr<spdlog::sinks::sink> adapter;
  };

  struct SinkInputs {
    std::string flush_level;
    std::string pattern;
    bool console = false;
    bool debugger = false;
    bool color = false;

    bool operator==(const SinkInputs&) const = default;
  };

  struct Slot {
    std::string name;
    std::string description;
    std::optional<log::Level> explicit_level;
    bool registered = false;
    std::unique_ptr<SettingOwner> setting;
  };

  std::optional<u16> FindLocked(std::string_view name) const;
  u16 CreateLocked(std::string_view name, std::string_view description);
  void RecomputeLocked(u16 slot);
  void RecomputeAllLocked();
  void RebuildSinksLocked();
  void FlushLocked();
  bool LockSinks(std::unique_lock<std::mutex>& lock, std::chrono::milliseconds timeout);
  void StopFlusher();
  void StartFlusher(std::chrono::seconds interval) const;
  void SetCrashFile(const std::filesystem::path& path);
  void Keep(const log::Message& message);
  void Replay(spdlog::sinks::sink& sink, bool notice);
  bool HasFile() const;
  void EndSession();

  static State& Instance();

  Logger& owner;
  std::vector<Slot> slots;
  log::Level default_level = log::Level::kInfo;
  mutable std::mutex mutex;

  mutable std::mutex sinks_mutex;
  std::shared_ptr<log::SinkLogger> engine;
  std::vector<std::shared_ptr<spdlog::sinks::sink>> sinks;
  std::vector<Consumer> consumers;
  std::shared_ptr<spdlog::sinks::sink> debugger;
  std::shared_ptr<spdlog::sinks::sink> console;
  std::shared_ptr<spdlog::sinks::sink> file;
  std::string pattern;
  std::string rejected_pattern;
  u64 dispatch_sequence = 0;
  std::atomic<int> crash_fd{-1};
  std::deque<log::CapturedMessage> kept;
  bool keeping = true;
  bool file_resolved = false;
  u64 discarded = 0;
  log::Level flush_level = log::Level::kWarn;

  std::atomic<u64> sequence = 0;
  std::chrono::system_clock::time_point start_time;
  std::optional<SinkInputs> applied_sinks;
  ScopeGuard settled_watch;
};

}  // namespace rex

namespace rex::log {

Logger::State& GetLoggerInstance();

bool IsInSinks();

std::filesystem::path DefaultLogFolder();

std::filesystem::path ResolveLogFile(const LogFileConfig& config);

std::tm ToLocalTime(std::time_t time);

int OpenCrashFile(const std::filesystem::path& path);

void CloseCrashFile(int fd);

}  // namespace rex::log
