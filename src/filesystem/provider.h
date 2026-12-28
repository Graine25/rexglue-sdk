/**
 * @file        filesystem/provider.h
 * @brief       The backing of a mount
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 *
 * @remarks     Derived from Xenia's xenia/vfs/device.h (Ben Vanik, 2020).
 */

#pragma once

#include <condition_variable>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

#include <rex/filesystem/file_stat.h>
#include <rex/filesystem/mount.h>
#include <rex/result.h>
#include <rex/types.h>
#include <rex/utility.h>

#include "filesystem/layer.h"
#include "filesystem/node.h"

namespace rex::filesystem {

class Provider final : public NonCopyable, public std::enable_shared_from_this<Provider> {
  struct Key {};

 public:
  static constexpr u32 kNoLayer = ~u32{0};

  Provider(Key key, MountEntry entry);

  ~Provider();

  [[nodiscard]] static Result<std::unique_ptr<Provider>> Create(
      const MountEntry& entry, const std::filesystem::path& scratch_root);

  [[nodiscard]] static Result<std::unique_ptr<Provider>> CreateWithLayer(
      const MountEntry& entry, std::unique_ptr<Layer> base);

  [[nodiscard]] const MountEntry& GetEntry() const { return entry_; }

  [[nodiscard]] const std::string& GetMountPath() const { return entry_.path; }

  [[nodiscard]] bool IsReadOnly() const { return write_layer_ == kNoLayer; }

  [[nodiscard]] VolumeStat GetVolume() const;

  [[nodiscard]] Node* Resolve(std::string_view path);

  [[nodiscard]] Node& GetRoot() const { return *root_; }

  [[nodiscard]] Layer& GetLayer(u32 index) const { return *layers_[index]; }

  [[nodiscard]] Result<void> AddVFSOverlay(MountSource source);

  [[nodiscard]] Result<void> RemoveVFSOverlay(const MountSource& source);

  [[nodiscard]] bool HasWriteOverlay() const {
    return write_layer_ != kNoLayer && write_layer_ + 1 != layers_.size();
  }

  [[nodiscard]] Result<void> CopyUp(Node& node);

  [[nodiscard]] Result<u64> CopyUpTree(Node& node);

  [[nodiscard]] u32 GetWriteLayer() const { return write_layer_; }

  void AddWhiteout(std::string_view path);

  [[nodiscard]] bool IsWhiteout(std::string_view path) const;

  [[nodiscard]] std::recursive_mutex& GetMutex() const { return mutex_; }

  void Detach(std::unique_ptr<Node> node);

  void ReleaseDetached();

  void lock_shared();

  void unlock_shared();

  [[nodiscard]] bool LockExclusive();

  bool UnlockExclusive();

  void ReleaseLocks();

 private:
  using HostIDs = std::vector<std::pair<u64, u64>>;

  [[nodiscard]] Result<void> Build();
  [[nodiscard]] Result<void> BuildChildren(Node& folder, HostIDs& ancestors, u32 depth,
                                           u32 only_layer = kNoLayer);
  void Retire(Node& node, u32 removed);
  void SaveWhiteouts();
  [[nodiscard]] Result<void> CopyUpNode(Node& node, bool may_wait);
  [[nodiscard]] Result<void> AddWriteFolder(const std::filesystem::path& folder, bool scratch);
  [[nodiscard]] Node* LookupMissing(Node& folder, std::string_view name);

  MountEntry entry_;
  mutable std::recursive_mutex mutex_;
  std::vector<std::unique_ptr<Layer>> layers_;
  u32 write_layer_ = kNoLayer;
  u32 first_overlay_ = 0;
  std::unordered_set<std::string> whiteouts_;
  std::mutex copy_mutex_;
  std::filesystem::path write_root_;
  bool discard_writes_ = false;
  bool persist_whiteouts_ = false;
  std::unique_ptr<Node> root_;
  std::vector<std::unique_ptr<Node>> detached_;
  std::mutex lock_mutex_;
  std::condition_variable lock_changed_;
  std::thread::id lock_owner_;
  u32 lock_depth_ = 0;
  u32 operations_ = 0;
  bool locks_released_ = false;
};

}  // namespace rex::filesystem
