/**
 * @file        filesystem/layer.h
 * @brief       One source of files under a mount
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <memory>
#include <string_view>
#include <vector>

#include <rex/filesystem/file_open.h>
#include <rex/filesystem/file_stat.h>
#include <rex/filesystem/file_system_error.h>
#include <rex/result.h>
#include <rex/types.h>
#include <rex/utility.h>

#include "filesystem/node.h"

namespace rex::filesystem {

struct LayerEntry {
  FileStat info;
  u64 device = 0;
  u64 inode = 0;
};

class Layer : public NonCopyable {
 public:
  virtual ~Layer() = default;

  [[nodiscard]] virtual bool IsWritable() const { return false; }

  [[nodiscard]] virtual bool CanChange() const { return false; }

  [[nodiscard]] virtual VolumeStat GetVolume() const = 0;

  [[nodiscard]] virtual Result<LayerEntry> Stat(std::string_view path) = 0;
  [[nodiscard]] virtual Result<std::vector<LayerEntry>> List(std::string_view path) = 0;
  [[nodiscard]] virtual Result<std::unique_ptr<NodeStream>> Open(std::string_view path,
                                                                 Access access) = 0;

  [[nodiscard]] virtual Result<LayerEntry> Create(std::string_view path,
                                                  FileAttributes attributes) {
    (void)path;
    (void)attributes;
    return Err<LayerEntry>(BuildError(FileSystemError::kUnsupported, "the layer cannot create"));
  }

  [[nodiscard]] virtual Result<void> Remove(std::string_view path) {
    (void)path;
    return Err(BuildError(FileSystemError::kUnsupported, "the layer cannot remove"));
  }

  [[nodiscard]] virtual Result<void> Move(std::string_view from, std::string_view to,
                                          bool replace_existing) {
    (void)from;
    (void)to;
    (void)replace_existing;
    return Err(BuildError(FileSystemError::kUnsupported, "the layer cannot rename"));
  }

  [[nodiscard]] virtual Result<void> Truncate(std::string_view path) {
    (void)path;
    return Err(BuildError(FileSystemError::kUnsupported, "the layer cannot truncate"));
  }
};

}  // namespace rex::filesystem
