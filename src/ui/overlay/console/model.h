/**
 * @file        ui/overlay/console/model.h
 * @brief       Console state and command execution without a window
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <deque>
#include <filesystem>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <rex/platform.h>
#include <rex/logging/log_category.h>
#include <rex/logging/logger.h>
#include <rex/types.h>
#include <rex/utility.h>
#include <rex/settings_registry.h>

namespace rex {
class ISettingsRegistry;
}  // namespace rex

namespace rex::ui {

struct ConsoleLine {
  log::Level level = log::Level::kInfo;
  std::string category;
  std::string text;
  u64 sequence = 0;
  u64 id = 0;
};

struct Completion {
  std::string name;
  std::string scope;
  std::string description;
  bool command = false;
};

enum class ConsoleDock : u8 {
  kDocked,
  kMinimized,
  kUndocked,
};

class ConsoleModel : public NonCopyable {
 public:
  static constexpr size_t kMaxLines = 4096;
  static constexpr size_t kMaxHistory = 256;
  static constexpr size_t kMaxCompletions = 64;

  ConsoleModel(ISettingsRegistry& settings, log::LogCaptureSink& capture,
               std::filesystem::path history_path);

  void Poll();

  void Execute(std::string_view line);

  std::vector<Completion> Complete(std::string_view input) const;

  std::string HelpLine(std::string_view input) const;

  std::string_view StepHistoryBack();

  std::string_view StepHistoryForward();

  std::vector<const ConsoleLine*> GetVisibleLines() const;

  void Clear();

  const std::deque<ConsoleLine>& GetLines() const { return lines_; }
  const std::deque<std::string>& GetHistory() const { return history_; }
  std::string& GetInput() { return input_; }
  log::Level GetMinLevel() const { return min_level_; }
  void SetMinLevel(log::Level level) { min_level_ = level; }
  bool IsShown(std::string_view category) const;
  void SetShown(std::string_view category, bool shown);
  const std::set<std::string, std::less<>>& GetCategories() const { return categories_; }

  f32 GetWidthFraction() const { return width_fraction_; }

  f32 GetHeightFraction() const { return height_fraction_; }

  void SetSize(f32 width, f32 height);

  ConsoleDock GetDock() const { return dock_; }
  void SetDock(ConsoleDock dock) { dock_ = dock; }

 private:
  void Add(log::Level level, std::string_view text);
  void Append(log::Level level, std::string_view category, std::string_view text, u64 sequence);
  void AddHistory(std::string_view line);
  void LoadHistory();
  void SaveHistory() const;
  void ListCvars();

  ISettingsRegistry& settings_;
  log::LogCaptureSink& capture_;
  std::filesystem::path history_path_;
  std::deque<ConsoleLine> lines_;
  std::deque<std::string> history_;
  std::vector<log::CapturedMessage> poll_buffer_;
  std::set<std::string, std::less<>> categories_;
  std::set<std::string, std::less<>> hidden_;
  std::string input_;
  u64 last_sequence_ = 0;
  u64 next_id_ = 0;
  size_t history_pos_ = 0;
  log::Level min_level_ = log::Level::kTrace;
  f32 width_fraction_ = 1.0f;
  f32 height_fraction_ = 0.45f;
  ConsoleDock dock_ = ConsoleDock::kDocked;
};

}  // namespace rex::ui
