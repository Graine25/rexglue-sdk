/**
 * @file        hid/input_internal.h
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
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <rex/input_keys.h>
#include <rex/hid/binding.h>
#include <rex/hid/input_driver.h>
#include <rex/hid/pad.h>
#include <rex/hid/input_system.h>
#include <rex/setting.h>
#include <rex/types.h>

namespace rex::hid::detail {

inline constexpr u32 kMaxUsers = rex::hid::IInputSystem::kMaxUsers;
inline constexpr u32 kSyntheticOrdinal = UINT32_MAX;
inline constexpr i32 kThumbDeadzone = 7849;
inline constexpr u8 kTriggerThreshold = 30;
inline constexpr i32 kThumbKeyThreshold = 0x4E00;
inline constexpr u8 kTriggerKeyThreshold = 0x1F;
inline constexpr u32 kRepeatDelayMs = 400;
inline constexpr u32 kRepeatRateMs = 100;
inline constexpr u8 kSubtypeUSBKeyboard = 0x00;
inline constexpr u8 kSubtypeGamepad = 0x01;

inline constexpr u16 kKeystrokeKeyDown = 0x0001;
inline constexpr u16 kKeystrokeKeyUp = 0x0002;
inline constexpr u16 kKeystrokeRepeat = 0x0004;
inline constexpr u16 kKeystrokeShift = 0x0008;
inline constexpr u16 kKeystrokeCtrl = 0x0010;
inline constexpr u16 kKeystrokeAlt = 0x0020;
inline constexpr u16 kKeystrokeValidUnicode = 0x1000;

struct DeviceKey {
  u32 source = 0;
  rex::hid::PadDeviceID id = rex::hid::kInvalidPadDeviceID;
  friend bool operator==(const DeviceKey&, const DeviceKey&) = default;
};

struct Device {
  DeviceKey key;
  rex::hid::PadDevice pad;
  bool synthetic = false;
  bool counts = true;
  u16 seen_buttons = 0;
  u32 ordinal = 0;
};

void MergeInto(rex::hid::PadState& dst, const rex::hid::PadState& src);

u16 OppositeDirections(u16 buttons);

u16 CancelOppositeDirections(u16 buttons);

bool IsNeutral(const rex::hid::PadState& state);

void ApplyDeadzones(rex::hid::PadState& state, f64 left, f64 right);

bool IsSamePad(const rex::hid::PadIdentity& a, const rex::hid::PadIdentity& b);

class ActiveDeviceTracker {
 public:
  void Observe(u32 user, const DeviceKey& key, const rex::hid::PadState& state);
  bool GetActive(u32 user, DeviceKey& out) const;
  void Forget(const DeviceKey& key);
  void MoveSources(std::span<const std::optional<u32>> sources);

 private:
  std::array<DeviceKey, kMaxUsers> active_{};
  std::array<bool, kMaxUsers> has_{};
};

void AssignOrdinals(const std::vector<Device>& previous, std::vector<Device>& seen);

std::array<std::vector<DeviceKey>, kMaxUsers> AssignUsers(const std::vector<Device>& devices,
                                                          bool shared);

class KeystrokeSynth {
 public:
  Result<rex::hid::PadKeystroke> Next(const rex::hid::PadState& state, u32 now_ms);

 private:
  enum class Repeat : u8 { kIdle, kWaiting, kRepeating };
  u64 held_ = 0;
  Repeat repeat_ = Repeat::kIdle;
  u32 repeat_index_ = 0;
  u32 repeat_time_ = 0;
};

class IdlePad final : public rex::hid::IInputDriver {
 public:
  u64 GetDeviceRevision() const override { return 1; }
  void EnumerateDevices(std::vector<rex::hid::PadDevice>& out) override;
  Result<rex::hid::PadState> GetDeviceState(rex::hid::PadDeviceID id) override;
  Result<rex::hid::PadCapabilities> GetDeviceCapabilities(rex::hid::PadDeviceID id) override;
  Result<void> SetDeviceVibration(rex::hid::PadDeviceID id,
                                  const rex::hid::PadVibration& vibration) override;
};

rex::hid::PadCapabilities MakeFullPadCapabilities();

enum KeyBind : u8 {
  kBindA,
  kBindB,
  kBindX,
  kBindY,
  kBindLeftShoulder,
  kBindRightShoulder,
  kBindLeftTrigger,
  kBindRightTrigger,
  kBindLStickPress,
  kBindRStickPress,
  kBindBack,
  kBindStart,
  kBindDPadUp,
  kBindDPadDown,
  kBindDPadLeft,
  kBindDPadRight,
  kBindLStickUp,
  kBindLStickDown,
  kBindLStickLeft,
  kBindLStickRight,
  kBindRStickUp,
  kBindRStickDown,
  kBindRStickLeft,
  kBindRStickRight,
  kBindGuide,
  kBindCount,
};

inline constexpr std::array<hid::BindingConfig, kBindCount> kKeyBindDescs = {{
    {"keybind_a", "Semicolon,Space", "Keys for the A button", 0, PadAxes::kNone},
    {"keybind_b", "Quote,Backspace", "Keys for the B button", 0, PadAxes::kNone},
    {"keybind_x", "L", "Keys for the X button", 0, PadAxes::kNone},
    {"keybind_y", "P", "Keys for the Y button", 0, PadAxes::kNone},
    {"keybind_left_shoulder", "1", "Keys for the left shoulder", 0, PadAxes::kNone},
    {"keybind_right_shoulder", "3", "Keys for the right shoulder", 0, PadAxes::kNone},
    {"keybind_left_trigger", "Q,I", "Keys for the left trigger", 0, PadAxes::kNone},
    {"keybind_right_trigger", "E,O", "Keys for the right trigger", 0, PadAxes::kNone},
    {"keybind_lstick_press", "F", "Keys for the left stick press", 0, PadAxes::kNone},
    {"keybind_rstick_press", "K", "Keys for the right stick press", 0, PadAxes::kNone},
    {"keybind_back", "Z,Tab", "Keys for the back button", 0, PadAxes::kNone},
    {"keybind_start", "X,Return", "Keys for the start button", 0, PadAxes::kNone},
    {"keybind_dpad_up", "Shift+Up", "Keys for D pad up", 0, PadAxes::kNone},
    {"keybind_dpad_down", "Shift+Down", "Keys for D pad down", 0, PadAxes::kNone},
    {"keybind_dpad_left", "Shift+Left", "Keys for D pad left", 0, PadAxes::kNone},
    {"keybind_dpad_right", "Shift+Right", "Keys for D pad right", 0, PadAxes::kNone},
    {"keybind_lstick_up", "W", "Keys for the left stick up", 0, PadAxes::kNone},
    {"keybind_lstick_down", "S", "Keys for the left stick down", 0, PadAxes::kNone},
    {"keybind_lstick_left", "A", "Keys for the left stick left", 0, PadAxes::kNone},
    {"keybind_lstick_right", "D", "Keys for the left stick right", 0, PadAxes::kNone},
    {"keybind_rstick_up", "Up", "Keys for the right stick up", 0, PadAxes::kNone},
    {"keybind_rstick_down", "Down", "Keys for the right stick down", 0, PadAxes::kNone},
    {"keybind_rstick_left", "Left", "Keys for the right stick left", 0, PadAxes::kNone},
    {"keybind_rstick_right", "Right", "Keys for the right stick right", 0, PadAxes::kNone},
    {"keybind_guide", "", "Keys for the guide button", 0, PadAxes::kNone},
}};

class KeyboardMousePad final : public rex::hid::IInputDriver {
 public:
  KeyboardMousePad(rex::hid::InputSettings& settings, hid::IBindingSet& bindings,
                   const std::atomic<bool>& focused);
  ~KeyboardMousePad() override;

  u64 GetDeviceRevision() const override;
  void EnumerateDevices(std::vector<rex::hid::PadDevice>& out) override;
  Result<rex::hid::PadState> GetDeviceState(rex::hid::PadDeviceID id) override;
  Result<rex::hid::PadCapabilities> GetDeviceCapabilities(rex::hid::PadDeviceID id) override;
  Result<void> SetDeviceVibration(rex::hid::PadDeviceID id,
                                  const rex::hid::PadVibration& vibration) override;
  u16 TakeDevicePresses(rex::hid::PadDeviceID id) override;

  bool IsPassthrough() const;

  Result<rex::hid::PadKeystroke> TakeKeystroke();

  bool IsPointerLockWanted() const { return pointer_lock_.load(std::memory_order_relaxed); }

  void OnEvent(InputEvent& event);

  void RefreshBinds();

 private:
  bool IsEnabled() const;
  void OnKey(const InputEvent& event, bool down);
  void OnChar(const InputEvent& event);
  void OnButton(const InputEvent& event, bool down);
  void OnMotion(const InputEvent& event);
  void OnFocusLost();
  void SetKeyState(u16 key, bool down);
  void LatchPresses(u16 key);
  void PushKeystroke(const rex::hid::PadKeystroke& keystroke);
  bool IsPressed(size_t index) const;

  rex::hid::InputSettings& settings_;
  hid::IBindingSet& bindings_;
  const std::atomic<bool>& focused_;
  mutable std::mutex mutex_;
  std::array<std::vector<KeyChord>, kBindCount> binds_;
  KeyModifiers plain_modifiers_ = KeyModifiers::kNone;
  u32 bind_generation_ = 0;
  bool key_down_[256] = {};
  u16 pressed_ = 0;
  f32 mouse_dx_ = 0.0f;
  f32 mouse_dy_ = 0.0f;
  std::deque<rex::hid::PadKeystroke> queue_;
  std::atomic<bool> pointer_lock_{false};
  mutable std::atomic<u32> listed_mode_{0};
  mutable std::atomic<u64> revision_{1};
};

}  // namespace rex::hid::detail
