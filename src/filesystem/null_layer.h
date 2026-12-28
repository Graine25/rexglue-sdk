/**
 * @file        filesystem/null_layer.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 *
 * @remarks     Derived from Xenia's xenia/vfs/devices/null_device.h (Ben Vanik, 2020).
 */

#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "filesystem/layer.h"

namespace rex::filesystem {

class NullLayer final : public Layer {
 public:
  NullLayer(const std::vector<std::string>& paths, bool writable);

  [[nodiscard]] bool IsWritable() const override { return writable_; }

  [[nodiscard]] VolumeStat GetVolume() const override;
  [[nodiscard]] Result<LayerEntry> Stat(std::string_view path) override;
  [[nodiscard]] Result<std::vector<LayerEntry>> List(std::string_view path) override;
  [[nodiscard]] Result<std::unique_ptr<NodeStream>> Open(std::string_view path,
                                                         Access access) override;

 private:
  std::vector<std::string> names_;
  bool writable_;
};

}  // namespace rex::filesystem
