/**
 * @file        kernel/stfs_device_registry.h
 * @brief       The STFS devices a title created over cache partitions
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include <rex/platform/lock_order.h>
#include <rex/types.h>
#include <rex/utility.h>

namespace rex::kernel {

class STFSDeviceRegistry : public NonCopyable {
 public:
  u64 RenewSerial(std::string_view volume_path);

  [[nodiscard]] u64 GetSerial(std::string_view volume_path) const;

  void SetDevice(std::string_view volume_path, u32 device_object);

  void SetDevicePath(std::string_view volume_path, std::string_view device_path);

  [[nodiscard]] std::string GetDevicePath(std::string_view volume_path) const;

  [[nodiscard]] std::optional<std::string> FindVolume(u32 device_object) const;

  void AddLock(std::string_view device_path);

  bool RemoveLock(std::string_view device_path);

  [[nodiscard]] std::vector<std::string> TakeLocks();

  void Reset();

 private:
  struct Volume {
    u64 serial = 0;
    u32 device_object = 0;
    std::string device_path;
  };

  mutable platform::RankedMutex mutex_{platform::LockRank::kLeaf};
  std::unordered_map<std::string, Volume> volumes_;
  std::vector<std::pair<std::thread::id, std::string>> locks_;
  u64 next_serial_ = 1;
};

}  // namespace rex::kernel
