/**
 * @file        filesystem/memory_layer.h
 * @brief       A mount source that holds its files in host memory
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <rex/types.h>

#include "filesystem/layer.h"

namespace rex::filesystem {

class MemoryFile;
struct MemoryBudget;

inline constexpr u64 kMemoryCapacity = 0x80000000;

inline constexpr u32 kMemoryClusterSize = 0x4000;

struct MemoryLayerOptions {
  u64 capacity = kMemoryCapacity;
  u32 cluster_size = kMemoryClusterSize;
  bool raw_root = false;
};

class MemoryLayer final : public Layer {
 public:
  explicit MemoryLayer(const MemoryLayerOptions& options);
  ~MemoryLayer() override;

  void AddFile(std::string_view name, u64 length);

  [[nodiscard]] bool IsWritable() const override { return true; }

  [[nodiscard]] VolumeStat GetVolume() const override;
  [[nodiscard]] Result<LayerEntry> Stat(std::string_view path) override;
  [[nodiscard]] Result<std::vector<LayerEntry>> List(std::string_view path) override;
  [[nodiscard]] Result<std::unique_ptr<NodeStream>> Open(std::string_view path,
                                                         Access access) override;
  [[nodiscard]] Result<LayerEntry> Create(std::string_view path,
                                          FileAttributes attributes) override;
  [[nodiscard]] Result<void> Remove(std::string_view path) override;
  [[nodiscard]] Result<void> Move(std::string_view from, std::string_view to,
                                  bool replace_existing) override;
  [[nodiscard]] Result<void> Truncate(std::string_view path) override;

 private:
  struct Entry {
    std::string name;
    std::shared_ptr<MemoryFile> file;
  };

  [[nodiscard]] static std::string Key(std::string_view path);
  [[nodiscard]] LayerEntry MakeEntry(const Entry& entry) const;

  MemoryLayerOptions options_;
  std::shared_ptr<MemoryBudget> budget_;
  std::shared_ptr<MemoryFile> raw_;
  mutable std::mutex mutex_;
  std::map<std::string, Entry> entries_;
};

}  // namespace rex::filesystem
