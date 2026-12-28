/**
 * @file        codegen/tool_runtime.h
 * @brief       A loaded TitleRuntime for the tools that read a title and never run it
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <rex/app/app.h>
#include <rex/result.h>
#include <rex/types.h>
#include <rex/utility.h>

namespace rex {
namespace kernel {
class TitleRuntime;
}  // namespace kernel
}  // namespace rex

namespace rex::codegen {

class ToolApp;

class ToolRuntime : public MoveOnly {
 public:
  ToolRuntime(ToolRuntime&& other) noexcept;
  ToolRuntime& operator=(ToolRuntime&& other) noexcept;
  ~ToolRuntime();

  [[nodiscard]] rex::kernel::TitleRuntime& GetRuntime() const { return *runtime_; }

 private:
  friend class ToolApp;

  ToolRuntime(std::unique_ptr<rex::kernel::TitleRuntime> runtime, ScopeGuard restore_paths);

  std::unique_ptr<rex::kernel::TitleRuntime> runtime_;
  ScopeGuard restore_paths_;
};

class ToolApp : public rex::app::App {
 public:
  explicit ToolApp(std::string_view app_name, std::filesystem::path app_root = {});
  ~ToolApp() override;

  [[nodiscard]] Result<void> Start();

  [[nodiscard]] Result<ToolRuntime> Open(const std::filesystem::path& game_root,
                                         std::string_view entry = {},
                                         std::span<const std::string> imports = {});

 protected:
  Result<void> OnConfigure(SettingsRegistry& settings) override;

 private:
  std::filesystem::path app_root_;
  bool started_ = false;
};

}  // namespace rex::codegen
