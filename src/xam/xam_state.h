/**
 * @file        xam/xam_state.h
 * @brief       What the XAM services own for one running title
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
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <rex/hid/input_system.h>
#include <rex/kernel/types/content.h>
#include <rex/kernel/title_runtime.h>
#include <rex/xam/app_manager.h>
#include <rex/xam/title_lifecycle.h>
#include "xam/xam_title.h"
#include <rex/xam/user_profile.h>
#include <rex/kernel/heap.h>
#include <rex/types.h>
#include <rex/utility.h>

#include "xam/achievement_manager.h"
#include "xam/content_manager.h"

namespace rex::ui {
class IUISystem;
}  // namespace rex::ui

namespace rex::xam {

struct XAMLoaderState {
  bool launch_data_present = false;
  std::vector<u8> launch_data;
  u32 launch_flags = 0;
  std::string launch_path;
};

class XAMState;

XAMState* FindCurrentXAM();

XAMState& CurrentXAM();

const XAMTitle& CurrentTitle();

class XAMState : public rex::NonCopyable {
 public:
  explicit XAMState(const XAMKernelInterfaces& title);

  ~XAMState();

  ContentManager& GetContentManager() { return *content_manager_; }

  AchievementManager& GetAchievementManager() { return *achievement_manager_; }

  rex::xam::UserProfile& GetUserProfile() { return *user_profile_; }

  rex::xam::AppManager& GetAppManager() { return *app_manager_; }

  u32 GetTitleID() const;

  std::unique_ptr<rex::filesystem::IXDBFTitleData> OpenTitleXDBF() const;

  void ReleaseApps();

  u32 AllocHeap(u32 size);

  bool FreeHeap(u32 address);

  void AttachInput(rex::hid::IInputSystem* input);

  void DetachInput();

  rex::hid::IInputSystem* GetInput() const { return input_; }

  u32 GetOnlineSchemaAddress() const { return online_schema_address_; }

  void SetOnlineSchemaAddress(u32 address) { online_schema_address_ = address; }

  std::array<u8, 13>& GetNetStartupParams() { return net_startup_params_; }

  void IncrementShownPrompts() { ++shown_prompts_; }

  void DecrementShownPrompts() { --shown_prompts_; }

  int GetShownPrompts() const { return shown_prompts_; }

  void SetUI(rex::ui::IUISystem* ui) { ui_ = ui; }

  rex::ui::IUISystem* GetUI() const { return ui_; }

  void SetVideoMode(const VideoMode& mode) { video_mode_ = mode; }

  const VideoMode& GetVideoMode() const { return video_mode_; }

  void SetUserLanguage(rex::kernel::XLanguage language) { user_language_ = language; }

  rex::kernel::XLanguage GetUserLanguage() const { return user_language_; }

  const XAMTitle& GetTitle() const { return title_; }

  XAMLoaderState& GetLoaderState() { return loader_state_; }

  int CountInputStateCall() { return ++input_state_calls_; }

  bool IsDiscSwapInProgress() const {
    std::lock_guard lock(disc_swap_mutex_);
    return disc_swap_in_progress_;
  }

  bool BeginDiscSwap(u32 completion_event) {
    std::lock_guard lock(disc_swap_mutex_);
    if (disc_swap_in_progress_) {
      return false;
    }
    disc_swap_in_progress_ = true;
    disc_swap_event_ = completion_event;
    return true;
  }

  std::optional<u32> EndDiscSwap() {
    std::lock_guard lock(disc_swap_mutex_);
    if (!disc_swap_in_progress_) {
      return std::nullopt;
    }
    disc_swap_in_progress_ = false;
    return std::exchange(disc_swap_event_, 0);
  }

 private:
  XAMTitle title_;
  std::unique_ptr<rex::xam::AppManager> app_manager_;
  std::unique_ptr<rex::xam::UserProfile> user_profile_;
  std::unique_ptr<ContentManager> content_manager_;
  std::unique_ptr<AchievementManager> achievement_manager_;
  std::mutex heap_mutex_;
  std::unordered_map<u32, u32> heap_blocks_;
  rex::hid::IInputSystem* input_ = nullptr;
  u32 online_schema_address_ = 0;
  rex::ui::IUISystem* ui_ = nullptr;
  VideoMode video_mode_;
  rex::kernel::XLanguage user_language_ = rex::kernel::XLanguage::kEnglish;
  XAMLoaderState loader_state_;
  std::array<u8, 13> net_startup_params_{};
  std::atomic<int> shown_prompts_{0};
  std::atomic<int> input_state_calls_{0};
  mutable std::mutex disc_swap_mutex_;
  bool disc_swap_in_progress_ = false;
  u32 disc_swap_event_ = 0;
  ScopeGuard pad_watch_;
};

}  // namespace rex::xam
