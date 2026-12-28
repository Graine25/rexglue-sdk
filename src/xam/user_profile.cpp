/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#include <sstream>

#include <format>
#include <system_error>

#include <rex/logging/log_category.h>
#include <rex/platform/file.h>
#include <rex/xam/content_manager.h>
#include <rex/xam/user_profile.h>

namespace rex::xam {

UserProfile::UserProfile() {
  xuid_ = 0xB13EBABEBABEBABE;
  name_ = "User";

  AddSetting(std::make_unique<Int32Setting>(0x10040002, 0));
  AddSetting(std::make_unique<Int32Setting>(0x10040003, 3));
  AddSetting(std::make_unique<Int32Setting>(0x10040004, 0));
  AddSetting(std::make_unique<Int32Setting>(0x10040005, 0));
  AddSetting(std::make_unique<Int32Setting>(0x10040006, 0xFA));
  AddSetting(std::make_unique<FloatSetting>(0x5004000B, 0.0f));
  AddSetting(std::make_unique<Int32Setting>(0x1004000C, 0));
  AddSetting(std::make_unique<Int32Setting>(0x1004000D, 0));
  AddSetting(std::make_unique<Int32Setting>(0x1004000E, 0x64));
  AddSetting(std::make_unique<UnicodeSetting>(0x402C0011, u""));
  AddSetting(std::make_unique<Int32Setting>(0x10040012, 1));
  AddSetting(std::make_unique<Int32Setting>(0x10040013, 0));
  AddSetting(std::make_unique<Int32Setting>(0x10040015, 0));
  AddSetting(std::make_unique<Int32Setting>(0x10040018, 0));
  AddSetting(std::make_unique<Int32Setting>(0x1004001D, 0xFFFF0000u));
  AddSetting(std::make_unique<Int32Setting>(0x1004001E, 0xFF00FF00u));
  AddSetting(std::make_unique<Int32Setting>(0x10040022, 1));
  AddSetting(std::make_unique<Int32Setting>(0x10040023, 0));
  AddSetting(std::make_unique<Int32Setting>(0x10040024, 0));
  AddSetting(std::make_unique<Int32Setting>(0x10040026, 0));
  AddSetting(std::make_unique<Int32Setting>(0x10040027, 0));
  AddSetting(std::make_unique<Int32Setting>(0x10040028, 0));
  AddSetting(std::make_unique<Int32Setting>(0x10040029, 0));
  AddSetting(std::make_unique<Int32Setting>(0x10040038, 0));
  AddSetting(std::make_unique<Int32Setting>(0x10040039, 0));

  AddSetting(std::make_unique<UnicodeSetting>(0x4064000F, u"gamercard_picture_key"));

  AddSetting(std::make_unique<BinarySetting>(0x63E83FFF));
  AddSetting(std::make_unique<BinarySetting>(0x63E83FFE));
  AddSetting(std::make_unique<BinarySetting>(0x63E83FFD));
}

void UserProfile::AddSetting(std::unique_ptr<Setting> setting) {
  Setting* previous_setting = setting.get();
  std::swap(settings_[setting->setting_id], previous_setting);

  if (setting->is_set && setting->IsTitleSpecific()) {
    SaveSetting(setting.get());
  }

  if (previous_setting) {
    for (auto vec_it = setting_list_.begin(); vec_it != setting_list_.end(); ++vec_it) {
      if (vec_it->get() == previous_setting) {
        vec_it->swap(setting);
        break;
      }
    }
  } else {
    setting_list_.push_back(std::move(setting));
  }
}

UserProfile::Setting* UserProfile::GetSetting(u32 setting_id) {
  const auto& it = settings_.find(setting_id);
  if (it == settings_.end()) {
    return nullptr;
  }
  UserProfile::Setting* setting = it->second;
  if (setting->IsTitleSpecific()) {
    if (title_id_() != setting->loaded_title_id) {
      LoadSetting(setting);
    }
  }
  return setting;
}

void UserProfile::LoadSetting(UserProfile::Setting* setting) {
  if (setting->IsTitleSpecific()) {
    auto content_dir = content_->ResolveGameUserContentPath();
    auto setting_id = std::format("{:08X}", setting->setting_id);
    auto file_path = content_dir / setting_id;
    if (auto serialized_data = rex::platform::ReadHostFile(file_path)) {
      setting->Deserialize(*serialized_data);
      setting->loaded_title_id = title_id_();
    }
  } else {
    REXSYS_WARN("Attempting to load unsupported profile setting from disk");
  }
}

void UserProfile::SaveSetting(UserProfile::Setting* setting) {
  if (setting->IsTitleSpecific()) {
    auto serialized_setting = setting->Serialize();
    auto content_dir = content_->ResolveGameUserContentPath();
    std::error_code ec;
    std::filesystem::create_directories(content_dir, ec);
    if (ec) {
      REXSYS_WARN("profile setting is not saved, {}", ec.message());
      return;
    }
    auto setting_id = std::format("{:08X}", setting->setting_id);
    auto file_path = content_dir / setting_id;
    if (auto written = rex::platform::WriteHostFile(file_path, serialized_setting); !written) {
      REXSYS_WARN("profile setting is not saved, {}", written.error().message);
    }
  } else {
    REXSYS_WARN("Attempting to save unsupported profile setting to disk");
  }
}

}  // namespace rex::xam
