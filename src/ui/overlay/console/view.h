/**
 * @file        ui/overlay/console/view.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <string>
#include <vector>

#include <imgui.h>

#include <rex/platform.h>
#include <rex/types.h>
#include <rex/utility.h>
#include "ui/overlay/console/model.h"

struct ImGuiInputTextCallbackData;

namespace rex::ui {

struct ConsoleStyle;

class IConsoleHost : public NonCopyable {
 public:
  virtual ~IConsoleHost() = default;

  virtual bool CanUndock() const = 0;

  virtual void Undock() = 0;

  virtual void Dock() = 0;

  virtual void Hide() = 0;

  virtual void ToggleWindow() = 0;
};

class ConsoleView : public NonCopyable {
 public:
  ConsoleView(ConsoleModel& model, IConsoleHost& host);

  void Draw(const ConsoleStyle& style);

  void FocusInput() { focus_input_ = true; }

 private:
  static int InputCallback(ImGuiInputTextCallbackData* data);
  void DrawFilters();
  void DrawOutput(const ConsoleStyle& style);
  void DrawCompletions(const ConsoleStyle& style, ImVec2 input_min, f32 width);
  void CompleteInput(ImGuiInputTextCallbackData* data);
  void Navigate(ImGuiInputTextCallbackData* data);
  void AcceptSelected(const std::string& name);
  void CloseCompletions();
  std::string SelectedText(bool all) const;

  ConsoleModel& model_;
  IConsoleHost& host_;
  ImGuiSelectionBasicStorage selection_;
  std::vector<const ConsoleLine*> visible_;
  std::vector<Completion> completions_;
  i32 highlight_ = -1;
  bool edited_ = false;
  bool dismissed_ = false;
  bool focus_input_ = true;
  bool input_active_ = false;
  bool scroll_to_bottom_ = true;
};

}  // namespace rex::ui
